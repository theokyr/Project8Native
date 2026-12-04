#include "title_scene_archive_verify.h"
#include "capture_transport_cleanup.h"
#include "title_postfx_graph.h"
#include "renderer.h"
#include "live_title_renderer.h"
#include "pass_queue.h"
#include "title_packet_io.h"
#include "title_indexed_geometry.h"
#include <algorithm>
#include <array>
#include <future>
#include <cstdlib>
#include "capture_loader.h"
#include "title_constants_capture.h"
#include "packet_fd_transport.h"
#include "title_frame_archive.h"
#include "title_draw_shader_verification.h"
#include "title_shader_resources.h"
#include "title_scene_passes.h"
#include "title_scene_shaders.h"
#include "title_postfx_sources.h"
#include "suppression_frame.h"
#include "stream_measurement.h"
#include "packet_admission.h"
#include "scene_color_capture_adapter.h"
#include "ground_material_capture.h"
#include "same_input_replay.h"
#include "title_texture.h"
#include <bit>
#include <charconv>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <string_view>
#if !defined(_WIN32)
#include <signal.h>
#include <unistd.h>
#endif
using namespace thps::native_renderer;
static Image render_postfx_graph(const char* list_path,const char* initial,
                                  RenderSession* existing=nullptr,uint64_t scene_source=0,
                                  bool final_readback=true,bool retain_final=false);
static Image render_postfx_graph_packets(std::vector<DrawPacket> packets,
                                         RenderSession* existing,uint64_t scene_source,
                                         bool final_readback,bool retain_final);
static std::vector<uint32_t> load(const char* path) {
    std::ifstream file(path,std::ios::binary|std::ios::ate);
    auto size=file.tellg();
    if(!file || size<20 || size>1048576 || size%4) throw Error(ErrorCode::invalid_input,"Invalid shader file size");
    std::vector<uint32_t> bytes(size/4);
    file.seekg(0); file.read(reinterpret_cast<char*>(bytes.data()),size);
    if(!file || bytes.front()!=0x07230203)
        throw Error(ErrorCode::invalid_input,"Shader read failed or invalid SPIR-V header");
    return bytes;
}

// On-disk shape written by the SDK sky-layer diagnostic. Keep this local to
// the importer so the standalone replay build has no SDK dependency.
struct SkyLayerVertexState {
    uint32_t sq_vs_const=0,constant_count=0,constant_used_mask=0;
    uint32_t constant_indices[8]{},constant_bits[8][4]{};
    uint32_t pa_cl_vte_cntl=0,pa_cl_clip_cntl=0,pa_su_vtx_cntl=0,pa_su_sc_mode_cntl=0,pa_sc_window_offset=0;
    uint32_t guest_viewport_bits[6]{};bool half_pixel_offset=false;
    uint32_t resolution_scale[2]{},host_viewport_offset[2]{},host_viewport_extent[2]{};
    float host_z_min=0,host_z_max=0,ndc_scale[3]{},ndc_offset[3]{};
    uint32_t scissor_offset[2]{},scissor_extent[2]{};float dynamic_viewport[6]{};
    int32_t dynamic_scissor_offset[2]{};uint32_t dynamic_scissor_extent[2]{};
    uint32_t host_primitive_type=0,host_vertex_shader_type=0,processed_index_buffer_type=0;
    uint32_t vgt_indx_offset=0,vgt_min_vtx_indx=0,vgt_max_vtx_indx=0;
    uint32_t vertex_fetch_count=0,captured_vertex_fetch_count=0;
    uint32_t vertex_fetch_indices[4]{},vertex_fetch_words[4][2]{};
    uint32_t render_target_path=0,rb_surface_info=0,rb_color_info[4]{},rb_depth_info=0;
    uint32_t rb_colorcontrol=0,rb_alpha_ref_bits=0,rb_depthcontrol=0,rb_color_mask=0;
    uint32_t rb_modecontrol=0,rb_blendcontrol[4]{},rb_stencilrefmask=0;bool unconditional=false;
};
static_assert(sizeof(SkyLayerVertexState)==484);

struct FogVertexState {
    uint32_t sq_vs_const=0,constant_count=0,constant_used_mask=0;
    uint32_t constant_indices[8]{},constant_bits[8][4]{};
    uint32_t pa_cl_vte_cntl=0,pa_cl_clip_cntl=0,pa_su_vtx_cntl=0,pa_su_sc_mode_cntl=0;
    uint32_t poly_front_scale=0,poly_front_offset=0,poly_back_scale=0,poly_back_offset=0;
    uint32_t pa_sc_window_offset=0,guest_viewport_bits[6]{};bool half_pixel_offset=false;
    uint32_t resolution_scale[2]{},host_viewport_offset[2]{},host_viewport_extent[2]{};
    float host_z_min=0,host_z_max=0,ndc_scale[3]{},ndc_offset[3]{};
    uint32_t scissor_offset[2]{},scissor_extent[2]{};float dynamic_viewport[6]{};
    int32_t dynamic_scissor_offset[2]{};uint32_t dynamic_scissor_extent[2]{};
    uint32_t host_primitive_type=0,host_vertex_shader_type=0,processed_index_buffer_type=0;
    uint32_t vgt_indx_offset=0,vgt_min_vtx_indx=0,vgt_max_vtx_indx=0;
    uint32_t vertex_fetch_count=0,captured_vertex_fetch_count=0;
    uint32_t vertex_fetch_indices[4]{},vertex_fetch_words[4][2]{};
    uint32_t render_target_path=0,rb_surface_info=0,rb_color_info[4]{},rb_depth_info=0;
    uint32_t rb_colorcontrol=0,rb_alpha_ref_bits=0,rb_depthcontrol=0,rb_color_mask=0;
    uint32_t rb_modecontrol=0,rb_blendcontrol[4]{},rb_stencilrefmask=0;bool unconditional=false;
};
static_assert(sizeof(FogVertexState)==500);
struct FogPixelState {
    uint32_t constant_count=0,constant_used_mask=0,constant_indices[8]{},constant_bits[8][4]{};
};
static_assert(sizeof(FogPixelState)==168);

static std::vector<uint8_t> load_bytes(const std::filesystem::path& path,size_t maximum) {
    std::ifstream file(path,std::ios::binary|std::ios::ate);const auto end=file.tellg();
    if(!file || end<0 || uint64_t(end)>maximum)throw Error(ErrorCode::invalid_input,"Sky-layer input size");
    std::vector<uint8_t> bytes(static_cast<size_t>(end));file.seekg(0);file.read(reinterpret_cast<char*>(bytes.data()),end);
    if(!file)throw Error(ErrorCode::invalid_input,"Sky-layer input read");return bytes;
}
template<class T> static T load_object(const std::filesystem::path& path) {
    const auto bytes=load_bytes(path,sizeof(T));if(bytes.size()!=sizeof(T))throw Error(ErrorCode::invalid_input,"Sky-layer object size");
    T value{};std::memcpy(&value,bytes.data(),sizeof(value));return value;
}
static void import_sky_layer(const std::filesystem::path& prefix,const std::filesystem::path& shaders,
                             const std::filesystem::path& output,uint64_t frame,uint64_t order) {
    const auto named=[&](std::string_view suffix){return std::filesystem::path(prefix.string()+std::string(suffix));};
    const auto low=load_object<SkyLayerVertexState>(named(".sky.vertex-state-low.bin"));
    const auto mid=load_object<SkyLayerVertexState>(named(".sky.vertex-state-mid.bin"));
    const auto high=load_object<SkyLayerVertexState>(named(".sky.vertex-state-high.bin"));
    const auto fetch_bytes=load_bytes(named(".sky.fetches.bin"),32*6*sizeof(uint32_t));
    if(fetch_bytes.size()!=32*6*sizeof(uint32_t))throw Error(ErrorCode::invalid_input,"Sky-layer fetch table size");
    std::array<std::array<uint32_t,6>,32> fetches{};std::memcpy(fetches.data(),fetch_bytes.data(),fetch_bytes.size());
    SceneAtmosphereCapture capture;capture.frame=frame;capture.order=order;
    capture.vertex_shader_hash=0xBAFD836703B3EE5Aull;capture.pixel_shader_hash=0xB1D8A40AFFC1CE16ull;
    capture.guest_indices=load_bytes(named(".sky.indices.bin"),1<<20);
    capture.guest_vertices=load_bytes(named(".sky.vertices.bin"),4<<20);
    for(const auto* state:{&low,&mid,&high}) {
        if(state->constant_count>8)throw Error(ErrorCode::invalid_input,"Sky-layer constant count");
        for(uint32_t i=0;i<state->constant_count;++i){std::array<uint32_t,4> value{};
            std::copy_n(state->constant_bits[i],4,value.begin());capture.vertex_constants[state->constant_indices[i]]=value;}
    }
    for(uint32_t slot=0;slot<2;++slot) {
        capture.textures[slot]=decode_title_texture(fetches[slot]).texture;
        capture.textures[slot].rgba=load_bytes(named(slot?".texture1.bin":".texture.bin"),1<<20);
        capture.textures[slot].mips.clear();capture.textures[slot].row_bytes=slot?1024:2048;
        if(capture.textures[slot].width!=512 || capture.textures[slot].height!=256 ||
           capture.textures[slot].format!=(slot?TexturePacket::Format::bc1_rgba:TexturePacket::Format::bc3_rgba) ||
           capture.textures[slot].rgba.size()!=(slot?65536u:131072u))
            throw Error(ErrorCode::invalid_input,"Sky-layer texture descriptor mismatch");
    }
    std::copy_n(low.dynamic_viewport,6,capture.viewport.begin());capture.primitive=6;capture.index_element_size=2;capture.vertex_fetch=95;
    std::copy_n(low.ndc_scale,3,capture.ndc_scale.begin());std::copy_n(low.ndc_offset,3,capture.ndc_offset.begin());
    capture.color_mask=low.rb_color_mask;capture.depth_control=low.rb_depthcontrol;capture.color_control=low.rb_colorcontrol;
    capture.alpha_reference_bits=low.rb_alpha_ref_bits;capture.blend_control=low.rb_blendcontrol[0];capture.raster_control=low.pa_su_sc_mode_cntl;
    ShaderArtifact vertex,pixel;vertex.spirv=load((shaders/"scene_atmosphere.vert.spv").c_str());
    pixel.spirv=load((shaders/"scene_atmosphere.frag.spv").c_str());
    save_scene_atmosphere_capture(adapt_scene_atmosphere_capture(std::move(capture),std::move(vertex),std::move(pixel)),output);
}
static DrawPacket import_fog(const std::filesystem::path& prefix,const std::filesystem::path& shaders) {
    const auto named=[&](std::string_view suffix){return std::filesystem::path(prefix.string()+std::string(suffix));};
    const auto low=load_object<FogVertexState>(named(".fog.vertex-state-low.bin"));
    const auto mid=load_object<FogVertexState>(named(".fog.vertex-state-mid.bin"));
    const auto high=load_object<FogVertexState>(named(".fog.vertex-state-high.bin"));
    const auto pixel_state=load_object<FogPixelState>(named(".fog.pixel-state.bin"));
    SceneSkyCapture capture;capture.native_depth=true;capture.frame=1;capture.order=2;capture.depth_resolve_order=1;
    capture.vertex_shader_hash=0xD29F793A3627368Full;capture.pixel_shader_hash=0x871053C761F556B8ull;
    capture.guest_indices=load_bytes(named(".fog.indices.bin"),1<<20);
    capture.guest_vertices=load_bytes(named(".fog.vertices.bin"),4<<20);
    for(const auto* state:{&low,&mid,&high}) {
        if(state->constant_count>8)throw Error(ErrorCode::invalid_input,"Fog constant count");
        for(uint32_t i=0;i<state->constant_count;++i){std::array<uint32_t,4> value{};
            std::copy_n(state->constant_bits[i],4,value.begin());
            if(!capture.vertex_constants.emplace(state->constant_indices[i],value).second)
                throw Error(ErrorCode::invalid_input,"Fog duplicate vertex constant");}
    }
    if(pixel_state.constant_count!=4)throw Error(ErrorCode::invalid_input,"Fog pixel constant count");
    for(uint32_t i=0;i<pixel_state.constant_count;++i){std::array<uint32_t,4> value{};
        std::copy_n(pixel_state.constant_bits[i],4,value.begin());
        capture.pixel_constants.emplace(pixel_state.constant_indices[i],value);}
    if(low.dynamic_viewport[0]!=0 || low.dynamic_viewport[1]!=0 || low.dynamic_viewport[2]!=1040 ||
       low.dynamic_viewport[3]!=584 || !low.unconditional || low.captured_vertex_fetch_count!=1 ||
       low.vertex_fetch_indices[0]!=95 || low.rb_depthcontrol!=mid.rb_depthcontrol ||
       low.rb_depthcontrol!=high.rb_depthcontrol || low.rb_colorcontrol!=high.rb_colorcontrol)
        throw Error(ErrorCode::invalid_input,"Fog state identity");
    std::copy_n(low.dynamic_viewport,6,capture.viewport.begin());capture.primitive=6;
    capture.index_element_size=2;capture.vertex_fetch=95;capture.color_mask=low.rb_color_mask;
    capture.depth_control=low.rb_depthcontrol;capture.color_control=low.rb_colorcontrol;
    capture.alpha_reference_bits=low.rb_alpha_ref_bits;capture.blend_control=low.rb_blendcontrol[0];
    ShaderArtifact vertex,pixel;vertex.spirv=load((shaders/"scene_fog.vert.spv").c_str());
    pixel.spirv=load((shaders/"scene_fog_native.frag.spv").c_str());
    return adapt_scene_sky_capture(std::move(capture),std::move(vertex),std::move(pixel));
}
static void write_ppm(const std::filesystem::path& path,const Image& image) {
    if(image.rgba.size()!=size_t(image.width)*image.height*4)
        throw Error(ErrorCode::readback,"Native proof frame pixels missing");
    std::vector<uint8_t> rgb(size_t(image.width)*image.height*3);
    for(size_t source=0,destination=0;source<image.rgba.size();source+=4,destination+=3)
        std::copy_n(image.rgba.data()+source,3,rgb.data()+destination);
    auto pending=path;pending+=".pending";std::ofstream out(pending,std::ios::binary|std::ios::trunc);
    out<<"P6\n"<<image.width<<' '<<image.height<<"\n255\n";
    out.write(reinterpret_cast<const char*>(rgb.data()),rgb.size());
    out.close();if(!out)throw Error(ErrorCode::readback,"Native proof frame write");std::filesystem::rename(pending,path);
}

static void write_attachment_samples(const std::filesystem::path& path,const Image& image) {
    const uint64_t count=uint64_t(image.width)*image.height*image.samples;
    if(!image.width || !image.height || !image.samples || image.sample_rgba.size()!=count*4 ||
       image.depth.size()!=count) throw Error(ErrorCode::readback,"Native attachment samples missing");
    std::ofstream out(path,std::ios::binary|std::ios::trunc);
    if(!out) throw Error(ErrorCode::readback,"Native attachment sample open");
    for(uint64_t i=0;i<count;++i) {
        out.write(reinterpret_cast<const char*>(image.sample_rgba.data()+i*4),4);
        const uint32_t depth=std::bit_cast<uint32_t>(image.depth[i]);
        out.write(reinterpret_cast<const char*>(&depth),4);
    }
    out.close();if(!out)throw Error(ErrorCode::readback,"Native attachment sample write");
}
static void load_attachment_samples(const std::filesystem::path& path,DrawPacket& packet) {
    const size_t samples=size_t(packet.width)*packet.height*packet.samples;
    const auto bytes=load_bytes(path,samples*8);
    if(bytes.size()!=samples*8)throw Error(ErrorCode::invalid_input,"Fog attachment size");
    packet.initial_color.resize(samples*4);packet.initial_depth.resize(samples);
    for(size_t i=0;i<samples;++i) {
        std::memcpy(packet.initial_color.data()+i*4,bytes.data()+i*8,4);
        std::memcpy(packet.initial_depth.data()+i,bytes.data()+i*8+4,4);
    }
}
static bool replay_fog_inputs(const std::filesystem::path& prefix,const std::filesystem::path& shaders,
                              const std::filesystem::path& before,const std::filesystem::path& expected,
                              const std::filesystem::path& output) {
    auto packet=import_fog(prefix,shaders);load_attachment_samples(before,packet);
    std::cout<<"native fog geometry: vertices="<<packet.vertices.size()/packet.stride
        <<" indices="<<packet.indices.size()<<" stride="<<packet.stride<<'\n';
    const auto initial=packet.initial_color;
    DrawPacket bootstrap;bootstrap.abi=DrawPacket::Abi::scene_color_v1;
    bootstrap.frame_id=packet.frame_id;bootstrap.draw_id=0;
    bootstrap.width=packet.width;bootstrap.height=packet.height;bootstrap.samples=packet.samples;
    bootstrap.stride=28;bootstrap.viewport=packet.viewport;bootstrap.scissor=packet.scissor;
    bootstrap.initial_color=packet.initial_color;bootstrap.initial_depth=packet.initial_depth;
    bootstrap.vertex_shader.spirv=load((shaders/"bringup.vert.spv").c_str());
    bootstrap.pixel_shader.spirv=load((shaders/"bringup.frag.spv").c_str());
    const float vertices[]={2.f,2.f,.5f,1.f,0.f,0.f,0.f, 3.f,2.f,.5f,1.f,0.f,0.f,0.f,
                            2.f,3.f,.5f,1.f,0.f,0.f,0.f};
    bootstrap.vertices.resize(sizeof(vertices));std::memcpy(bootstrap.vertices.data(),vertices,sizeof(vertices));
    bootstrap.indices={0,1,2};
    packet.initial_color.clear();packet.initial_depth.clear();RenderSession session;
    session.render_pass_for_fog(std::span(&bootstrap,1),packet.draw_id,packet.depth_resolve_order,false);
    auto image=session.render_pass(std::span(&packet,1),true);write_ppm(output,image);
    write_attachment_samples(std::filesystem::path(output.string()+".samples.bin"),image);
    const size_t samples=size_t(packet.width)*packet.height*packet.samples;
    const auto reference=load_bytes(expected,samples*8);
    if(reference.size()!=samples*8)throw Error(ErrorCode::invalid_input,"Fog reference attachment size");
    const auto& color=image.sample_rgba;size_t changed=0,mismatch=0,color_mismatch=0,depth_mismatch=0;
    for(size_t i=0;i<samples;++i) {
        changed+=std::memcmp(color.data()+i*4,initial.data()+i*4,4)!=0;
        const bool color_diff=std::memcmp(color.data()+i*4,reference.data()+i*8,4)!=0;
        const bool depth_diff=std::memcmp(image.depth.data()+i,reference.data()+i*8+4,4)!=0;
        color_mismatch+=color_diff;depth_mismatch+=depth_diff;mismatch+=color_diff||depth_diff;
    }
    if(!changed)throw Error(ErrorCode::readback,"Fog replay had no color effect");
    std::cout<<"native fog same-input: changed_color_samples="<<changed
        <<" mismatch_samples="<<mismatch<<" color_mismatch_samples="<<color_mismatch
        <<" depth_mismatch_samples="<<depth_mismatch<<" reference_exact="<<(mismatch==0)
        <<" submissions="<<session.completed_submissions()<<" real_vulkan=true\n";
    return mismatch==0;
}
static Image replay_indexed_geometry(const DrawPacket& packet) {
    if(packet.vertices.size()!=size_t(packet.stride)*4 ||
       packet.indices!=std::vector<uint32_t>({0,1,3,3,1,2}))
        throw Error(ErrorCode::invalid_input,"Indexed adapter regression needs the qualified four-vertex packet");
    struct Memory {std::vector<uint8_t> indices,vertices;};
    auto read=[](void* context,uint32_t address,void* out,size_t size) {
        auto& memory=*static_cast<Memory*>(context);
        const auto& bytes=address>=0x2000?memory.vertices:memory.indices;
        const uint32_t base=address>=0x2000?0x2000:0x1000;
        if(address<base || uint64_t(address-base)+size>bytes.size()) return false;
        std::memcpy(out,bytes.data()+address-base,size);return true;
    };
    RenderSession session;const auto expected=session.render_pass(std::span(&packet,1));
    const auto& expected_colors=expected.samples>1?expected.sample_rgba:expected.rgba;
    if(expected_colors==packet.initial_color) throw Error(ErrorCode::readback,"Indexed adapter draw is vacuous");
    for(uint32_t primitive:{4u,6u,13u}) for(uint32_t element:{2u,4u}) for(uint32_t endian=0;endian<4;++endian) {
        const std::vector<uint32_t> source=primitive==4?std::vector<uint32_t>{0,1,3,3,1,2}:
            primitive==6?std::vector<uint32_t>{0,1,3,2}:std::vector<uint32_t>{0,1,2,3};
        const uint32_t swap[]={0,1,3,2};Memory memory;
        memory.indices.resize(((source.size()+2)*element+3)&~size_t(3));
        // A nonzero first index exercises aligned endian groups at a subrange.
        for(size_t i=0;i<source.size();++i) for(uint32_t b=0;b<element;++b)
            memory.indices[((i+1)*element+b)^swap[endian]]=uint8_t(source[i]>>(b*8));
        memory.vertices.resize(packet.vertices.size());
        for(size_t i=0;i<packet.vertices.size();++i) memory.vertices[i^swap[endian]]=packet.vertices[i];
        const TitleIndexRange index{0x1000,uint32_t(memory.indices.size()),1,uint32_t(source.size()),element,endian,primitive};
        const std::array<TitleVertexRange,1> streams={{{0x2000,uint32_t(memory.vertices.size()),packet.stride,endian}}};
        auto geometry=copy_title_indexed_geometry(index,streams,read,&memory);
        // Destroy source storage before submission; the renderer consumes only
        // the completed owned adapter result.
        memory={};auto draw=packet;draw.vertices=std::move(geometry.streams[0].bytes);draw.indices=std::move(geometry.indices);
        const auto actual=session.render_pass(std::span(&draw,1));
        if(actual.rgba!=expected.rgba || actual.sample_rgba!=expected.sample_rgba || actual.depth!=expected.depth)
            throw Error(ErrorCode::readback,"Indexed topology/endian adapter changed the native draw");
    }
    std::cout<<"native indexed adapter: triangles_strips_quads=true index16_and_32=true all_four_endian_modes=true source_destroyed_before_submit=true sample_exact=true submissions="<<session.completed_submissions()<<'\n';
    return expected;
}
static Image render_live_scene(const DrawPacket& packet) {
    if((packet.abi!=DrawPacket::Abi::authored_color_v1 && packet.abi!=DrawPacket::Abi::scene_color_v1 &&
        packet.abi!=DrawPacket::Abi::scene_textured_v1) || !packet.frame_id || !packet.draw_id)
        throw Error(ErrorCode::invalid_input,"Live scene packet identity/ABI missing");
    RenderSession session;
    auto image=session.render_pass(std::span(&packet,1));
    session.present_window();
    std::cout<<"live native scene: frame="<<packet.frame_id<<" order="<<packet.draw_id
        <<" triangles="<<packet.indices.size()/3<<" submissions="<<session.completed_submissions()
        <<" real_vulkan=true\n";
    return image;
}
static Image render_live_scene_pair(DrawPacket first,DrawPacket second) {
    if(first.abi!=DrawPacket::Abi::scene_color_v1 ||
       second.abi!=DrawPacket::Abi::scene_textured_v1 ||
       !first.frame_id || first.frame_id!=second.frame_id || first.draw_id>=second.draw_id)
        throw Error(ErrorCode::invalid_input,"Live scene pair identity/order missing");
    second.initial_color.clear();second.initial_depth.clear();second.initial_clear.reset();
    const std::array<DrawPacket,2> pass={std::move(first),std::move(second)};
    RenderSession session;
    auto image=session.render_pass(pass);
    session.present_window();
    std::cout<<"live native scene pair: frame="<<pass[0].frame_id<<" orders="<<pass[0].draw_id<<","<<pass[1].draw_id
        <<" triangles="<<(pass[0].indices.size()+pass[1].indices.size())/3
        <<" submissions="<<session.completed_submissions()<<" real_vulkan=true\n";
    return image;
}
static Image render_live_scene_triple(DrawPacket first,DrawPacket second,DrawPacket third) {
    if(first.abi!=DrawPacket::Abi::scene_color_v1 ||
       second.abi!=DrawPacket::Abi::scene_textured_v1 || third.abi!=DrawPacket::Abi::scene_material_v1 ||
       !first.frame_id || first.frame_id!=second.frame_id || first.frame_id!=third.frame_id ||
       first.draw_id>=second.draw_id || second.draw_id>=third.draw_id)
        throw Error(ErrorCode::invalid_input,"Live scene triple identity/order missing");
    for(auto* packet:{&second,&third}) {
        packet->initial_color.clear();packet->initial_depth.clear();packet->initial_clear.reset();
    }
    const std::array<DrawPacket,3> pass={std::move(first),std::move(second),std::move(third)};
    RenderSession session;auto image=session.render_pass(pass);session.present_window();
    std::cout<<"live native scene triple: frame="<<pass[0].frame_id<<" orders="<<pass[0].draw_id<<","<<pass[1].draw_id<<","<<pass[2].draw_id
        <<" triangles="<<(pass[0].indices.size()+pass[1].indices.size()+pass[2].indices.size())/3
        <<" submissions="<<session.completed_submissions()<<" real_vulkan=true\n";
    return image;
}
static Image render_live_scene_quad(DrawPacket first,DrawPacket second,DrawPacket third,DrawPacket fourth) {
    if(first.abi!=DrawPacket::Abi::scene_color_v1 || second.abi!=DrawPacket::Abi::scene_textured_v1 ||
       third.abi!=DrawPacket::Abi::scene_material_v1 || fourth.abi!=DrawPacket::Abi::scene_material_v1 ||
       !first.frame_id || first.frame_id!=second.frame_id || first.frame_id!=third.frame_id || first.frame_id!=fourth.frame_id ||
       first.draw_id>=second.draw_id || second.draw_id>=third.draw_id || third.draw_id>=fourth.draw_id)
        throw Error(ErrorCode::invalid_input,"Live scene quad identity/order missing");
    for(auto* packet:{&second,&third,&fourth}) {packet->initial_color.clear();packet->initial_depth.clear();packet->initial_clear.reset();}
    const std::array<DrawPacket,4> pass={std::move(first),std::move(second),std::move(third),std::move(fourth)};
    RenderSession session;auto image=session.render_pass(pass);session.present_window();
    std::cout<<"live native scene quad: frame="<<pass[0].frame_id<<" orders="<<pass[0].draw_id<<","<<pass[1].draw_id<<","<<pass[2].draw_id<<","<<pass[3].draw_id
        <<" triangles="<<(pass[0].indices.size()+pass[1].indices.size()+pass[2].indices.size()+pass[3].indices.size())/3
        <<" submissions="<<session.completed_submissions()<<" real_vulkan=true\n";
    return image;
}
static bool is_depth_scene_packet(const DrawPacket& packet) {
    return packet.abi==DrawPacket::Abi::scene_depth_v1 ||
        packet.abi==DrawPacket::Abi::scene_depth_textured_v1 ||
        packet.abi==DrawPacket::Abi::scene_depth_textured_v2;
}
std::size_t thps::native_renderer::validate_live_scene_packet_order(std::span<const DrawPacket> pass) {
    size_t lead_index=0;
    while(lead_index<pass.size() && is_depth_scene_packet(pass[lead_index])) ++lead_index;
    if(lead_index>=pass.size())
        throw Error(ErrorCode::invalid_input,"Live scene pass list/leading ABIs missing");
    const auto leading_color=[](const DrawPacket& packet) {
        return packet.abi==DrawPacket::Abi::scene_color_v1 &&
            packet.vertex_shader.source_hash==0x0F30F0B79B26A1D5ull &&
            packet.pixel_shader.source_hash==0x2083547B9A88B49Cull;
    };
    // The recovered main-pass prelude precedes the legacy color/textured
    // anchor. It must not reinterpret the later textured world draw as sky.
    auto color_it=std::find_if(pass.begin()+lead_index,pass.end(),[&](const DrawPacket& packet) {
        return packet.abi==DrawPacket::Abi::scene_color_v1 && !leading_color(packet);
    });
    const bool has_color=color_it!=pass.end();
    const size_t color_index=has_color?size_t(color_it-pass.begin()):lead_index;
    const bool material_leading=!has_color&&pass[lead_index].abi==DrawPacket::Abi::scene_material_v1;
    if(!has_color && !material_leading)
        throw Error(ErrorCode::invalid_input,"Live scene pass list/leading ABIs missing");
    const bool has_textured=has_color && color_index+1<pass.size() &&
        pass[color_index+1].abi==DrawPacket::Abi::scene_textured_v1;
    size_t material_index=color_index+(has_color?1:0)+(has_textured?1:0);
    // V1086 frame1052 has color114, DE49 world draws123/126/127, then
    // material129. World geometry does not start the sky phase and need not
    // be followed immediately by a material after its first textured draw.
    while(material_index<pass.size() && is_world_textured_packet(pass[material_index]))++material_index;
    const bool has_material=material_index<pass.size() && pass[material_index].abi==DrawPacket::Abi::scene_material_v1;
    if(!has_material && (material_index>=pass.size() || pass[material_index].abi!=DrawPacket::Abi::scene_textured_v1))
        throw Error(ErrorCode::invalid_input,"Live scene material phase missing");
    const size_t phase_boundary=has_material?material_index:material_index-1;
    const auto frame=pass.front().frame_id;uint64_t previous=0;size_t triangles=0;bool ui_started=false;
    for(size_t i=0;i<pass.size();++i) {
        const auto& packet=pass[i];
        const bool world_textured=is_world_textured_packet(packet);
        if(i>phase_boundary && packet.abi==DrawPacket::Abi::retail_ui_v1) ui_started=true;
        // The complete Funpark stream interleaves atmosphere, fog and material
        // packets after the leading world phase. Preserve their retail order;
        // the former three-atmosphere capture sample was not a phase boundary.
        const bool ordered_scene_tail=packet.abi==DrawPacket::Abi::scene_material_v1 ||
            packet.abi==DrawPacket::Abi::scene_atmosphere_v1 ||
            packet.abi==DrawPacket::Abi::scene_fog_v1 ||
            packet.abi==DrawPacket::Abi::scene_textured_v1;
        const bool expected_abi=ui_started?packet.abi==DrawPacket::Abi::retail_ui_v1:
            material_leading && i==color_index?packet.abi==DrawPacket::Abi::scene_material_v1:
            i<color_index?(is_depth_scene_packet(packet)||packet.abi==DrawPacket::Abi::scene_material_v1||leading_color(packet)||world_textured):
            i==color_index?packet.abi==DrawPacket::Abi::scene_color_v1:
            has_textured && i==color_index+1?packet.abi==DrawPacket::Abi::scene_textured_v1:
            has_material && ordered_scene_tail;
        if(!frame || packet.frame_id!=frame || packet.draw_id<=previous || !expected_abi) {
            std::cerr<<"live scene validation: index="<<i<<" abi="<<uint32_t(packet.abi)
                <<" frame="<<packet.frame_id<<" expected_frame="<<frame<<" order="<<packet.draw_id
                <<" previous="<<previous<<" expected_abi="<<expected_abi<<'\n';
            throw Error(ErrorCode::invalid_input,"Live scene pass identity/order missing");
        }
        previous=packet.draw_id;triangles+=packet.indices.size()/3;
    }
    return triangles;
}
static Image render_cpu_postfx_graph(std::span<const DrawPacket> packets,RenderSession& session,
                                      const DrawPacket& scene,bool final_readback) {
    // The only live caller; validate_live_title_phase_order ran before the
    // scene-to-postfx route selected this path, so the chain's unrepresented
    // ordinals are proven non-draws.
    const auto nodes=compile_title_postfx_graph(packets,scene,true);Image image;
    const bool diagnostics=std::getenv("THPS_NATIVE_POSTFX_STAGE_DIAGNOSTICS")!=nullptr;
    size_t native_links=0,captured_links=0,bootstrap_links=0,target_loads=0,host_readbacks=0;
    for(size_t i=0;i<packets.size();++i) {
        const auto& p=packets[i];const auto& node=nodes[i];
        const bool readback=diagnostics || (final_readback && i+1==packets.size());
        if(p.exposure_history) {
            auto result=session.render_exposure_stage(p,node.sources[0],readback);
            image=std::move(result.image);native_links+=1+result.native_history;captured_links+=!result.native_history && !result.priming;bootstrap_links+=result.priming;
            std::cout<<"native exposure history: frame="<<p.frame_id<<" order="<<p.draw_id
                <<" input="<<(result.native_history?"native":result.priming?"authored_priming_seed":result.discontinuity_seed?"captured_discontinuity_seed":"captured_first_seed")
                <<" gpu_resident="<<(result.native_history?"true":"false")<<'\n';
        } else {
            image=session.render_postfx_node(p,node.sources,node.target_load,readback,node.target_overlays);
            native_links+=p.textures.size();
        }
        target_loads+=bool(node.target_load);
        std::cout<<"native CPU postfx node: frame="<<p.frame_id<<" order="<<p.draw_id
            <<" sources="<<node.sources[0]<<','<<node.sources[1]<<" target_load="<<node.target_load
            <<" immutable_resolves=true alias_copies="<<node.target_overlays.size()<<'\n';
        for(const auto& copy:node.target_overlays)
            std::cout<<"native CPU postfx alias: frame="<<p.frame_id<<" order="<<p.draw_id
                <<" producer="<<copy.source<<" source="<<copy.source_rect[0]<<','<<copy.source_rect[1]
                <<','<<copy.source_rect[2]<<','<<copy.source_rect[3]<<" destination="
                <<copy.destination[0]<<','<<copy.destination[1]<<'\n';
        host_readbacks+=readback;
        if(diagnostics) {
            if(image.width!=p.width || image.height!=p.height ||
               image.rgba.size()!=size_t(p.width)*p.height*4 || image.rgba.empty())
                throw Error(ErrorCode::readback,"Native CPU postfx diagnostic readback shape");
            std::cout<<"native CPU postfx readback: frame="<<p.frame_id<<" order="<<p.draw_id
                <<" width="<<image.width<<" height="<<image.height<<" rgba_first=";
            for(size_t channel=0;channel<4;++channel)
                std::cout<<(channel?",":"")<<uint32_t(image.rgba[channel]);
            std::cout<<'\n';
        }
    }
    std::cout<<"native postfx graph: frame="<<scene.frame_id<<" draws="<<packets.size()
        <<" submissions="<<session.completed_submissions()<<" retained_targets="<<packets.size()+2
        <<" gpu_resident_texture_links="<<native_links<<" captured_texture_links="<<captured_links
        <<" authored_bootstrap_links="<<bootstrap_links
        <<" host_readbacks="<<host_readbacks<<" real_vulkan=true cpu_graph=true target_load_copies="<<target_loads<<'\n';
    return image;
}
static Image render_live_scene_packets(std::vector<DrawPacket> pass,
                                       std::vector<DrawPacket> postfx,
                                       std::vector<DrawPacket> ui,
                                       std::vector<uint32_t> copy_pixel_spirv,
                                       std::vector<uint32_t> gamma_pixel_spirv,
                                       std::vector<uint32_t> gamma_vertex_spirv,
                                       RenderSession* existing=nullptr,
                                       WindowPresenter* presenter=nullptr,bool defer_present=false,
                                       bool final_readback=true) {
    if(const char* value=std::getenv("THPS_NATIVE_SKIP_SHADER_FAMILY");value&&*value) {
        char* split=nullptr;const auto vertex=std::strtoull(value,&split,16);
        if(!split||split==value||*split!='/')throw Error(ErrorCode::invalid_input,"Native skip shader family syntax");
        char* end=nullptr;const auto pixel=std::strtoull(split+1,&end,16);
        if(!end||end==split+1||*end)throw Error(ErrorCode::invalid_input,"Native skip shader family syntax");
        uint64_t preserve_through=0;
        if(const char* first=std::getenv("THPS_NATIVE_SKIP_SHADER_FAMILY_PRESERVE_THROUGH");first&&*first) {
            char* stop=nullptr;preserve_through=std::strtoull(first,&stop,10);
            if(!preserve_through||stop==first||*stop||preserve_through>=pass.back().draw_id)
                throw Error(ErrorCode::invalid_input,"Native skip shader family preserve order");
        }
        const auto before=pass.size();
        std::erase_if(pass,[&](const DrawPacket& packet){
            return (packet.abi==DrawPacket::Abi::scene_material_v1||
                    packet.abi==DrawPacket::Abi::scene_textured_v1) &&
                packet.vertex_shader.source_hash==vertex && packet.pixel_shader.source_hash==pixel &&
                packet.draw_id>preserve_through;
        });
        if(pass.size()==before)throw Error(ErrorCode::invalid_input,"Native skip shader family absent");
        std::cout<<"native skipped shader family: vertex="<<std::hex<<vertex<<" pixel="<<pixel
            <<std::dec<<" draws="<<(before-pass.size())
            <<" preserve_through="<<preserve_through<<'\n'<<std::flush;
    }
    if(const char* value=std::getenv("THPS_NATIVE_SKIP_DRAW_ORDER");value&&*value) {
        char* end=nullptr;const auto order=std::strtoull(value,&end,10);
        if(!order||!end||*end)throw Error(ErrorCode::invalid_input,"Native skip draw order syntax");
        const auto before=pass.size();
        std::erase_if(pass,[&](const DrawPacket& packet){return packet.draw_id==order;});
        if(pass.size()==before)throw Error(ErrorCode::invalid_input,"Native skip draw order absent");
        std::cout<<"native skipped draw order: order="<<order<<'\n'<<std::flush;
    }
    const auto disable_order_state=[&](const char* variable,bool DrawPacket::*member,const char* label) {
        const char* value=std::getenv(variable);if(!value||!*value)return;
        char* end=nullptr;const auto order=std::strtoull(value,&end,10);
        if(!order||!end||*end)throw Error(ErrorCode::invalid_input,"Native draw-state order syntax");
        const auto packet=std::find_if(pass.begin(),pass.end(),[&](const DrawPacket& draw){return draw.draw_id==order;});
        if(packet==pass.end()||!((*packet).*member))throw Error(ErrorCode::invalid_input,"Native draw-state order absent/inactive");
        (*packet).*member=false;
        std::cout<<"native disabled draw state: order="<<order<<" state="<<label<<'\n'<<std::flush;
    };
    disable_order_state("THPS_NATIVE_DISABLE_BLEND_ORDER",&DrawPacket::blend,"blend");
    disable_order_state("THPS_NATIVE_DISABLE_ALPHA_TEST_ORDER",&DrawPacket::alpha_test,"alpha_test");
    if(const char* value=std::getenv("THPS_NATIVE_FORCE_UNSHADOWED_ORDER");value&&*value) {
        char* end=nullptr;const auto order=std::strtoull(value,&end,10);
        if(!order||!end||*end)throw Error(ErrorCode::invalid_input,"Native unshadowed draw order syntax");
        const auto packet=std::find_if(pass.begin(),pass.end(),[&](const DrawPacket& draw){return draw.draw_id==order;});
        if(packet==pass.end()||packet->abi!=DrawPacket::Abi::scene_material_v1||packet->stride<84)
            throw Error(ErrorCode::invalid_input,"Native unshadowed draw order absent/incompatible");
        const float outside=-1.0f;
        for(size_t offset=0;offset<packet->vertices.size();offset+=packet->stride) {
            std::memcpy(packet->vertices.data()+offset+60,&outside,sizeof(outside));
            std::memcpy(packet->vertices.data()+offset+72,&outside,sizeof(outside));
        }
        std::cout<<"native forced unshadowed draw: order="<<order<<'\n'<<std::flush;
    }
    if(const char* value=std::getenv("THPS_NATIVE_SHIFT_PRIMARY_UV_ORDER");value&&*value) {
        char* split_x=nullptr;const auto order=std::strtoull(value,&split_x,10);
        if(!order||!split_x||*split_x!='/')throw Error(ErrorCode::invalid_input,"Native UV shift syntax");
        char* split_y=nullptr;const auto dx=std::strtol(split_x+1,&split_y,10);
        if(!split_y||split_y==split_x+1||*split_y!='/')throw Error(ErrorCode::invalid_input,"Native UV shift syntax");
        char* end=nullptr;const auto dy=std::strtol(split_y+1,&end,10);
        if(!end||end==split_y+1||*end||dx<-1||dx>1||dy<-1||dy>1||(!dx&&!dy))
            throw Error(ErrorCode::invalid_input,"Native UV shift syntax");
        const auto packet=std::find_if(pass.begin(),pass.end(),[&](const DrawPacket& draw){return draw.draw_id==order;});
        if(packet==pass.end()||packet->abi!=DrawPacket::Abi::scene_material_v1||packet->stride<44||packet->textures.size()<3||
           !packet->textures[0].width||!packet->textures[0].height||
           packet->textures[1].width!=packet->textures[0].width||packet->textures[2].width!=packet->textures[0].width||
           packet->textures[1].height!=packet->textures[0].height||packet->textures[2].height!=packet->textures[0].height)
            throw Error(ErrorCode::invalid_input,"Native UV shift order absent/incompatible");
        const float shift_x=float(dx)/(2.0f*packet->textures[0].width);
        const float shift_y=float(dy)/(2.0f*packet->textures[0].height);
        for(size_t offset=0;offset<packet->vertices.size();offset+=packet->stride) for(size_t uv:{20u,28u,36u}) {
            float x,y;std::memcpy(&x,packet->vertices.data()+offset+uv,sizeof(x));
            std::memcpy(&y,packet->vertices.data()+offset+uv+4,sizeof(y));x+=shift_x;y+=shift_y;
            std::memcpy(packet->vertices.data()+offset+uv,&x,sizeof(x));
            std::memcpy(packet->vertices.data()+offset+uv+4,&y,sizeof(y));
        }
        std::cout<<"native shifted primary UVs: order="<<order<<" half_texels="<<dx<<','<<dy<<'\n'<<std::flush;
    }
    if(const char* value=std::getenv("THPS_NATIVE_SHIFT_PRIMARY_UV_FAMILY");value&&*value) {
        char* split_pixel=nullptr;const auto vertex=std::strtoull(value,&split_pixel,16);
        if(!split_pixel||split_pixel==value||*split_pixel!='/')throw Error(ErrorCode::invalid_input,"Native family UV shift syntax");
        char* split_x=nullptr;const auto pixel=std::strtoull(split_pixel+1,&split_x,16);
        if(!split_x||split_x==split_pixel+1||*split_x!='/')throw Error(ErrorCode::invalid_input,"Native family UV shift syntax");
        char* split_y=nullptr;const auto dx=std::strtol(split_x+1,&split_y,10);
        if(!split_y||split_y==split_x+1||*split_y!='/')throw Error(ErrorCode::invalid_input,"Native family UV shift syntax");
        char* end=nullptr;const auto dy=std::strtol(split_y+1,&end,10);
        if(!end||end==split_y+1||*end||dx<-1||dx>1||dy<-1||dy>1||(!dx&&!dy))
            throw Error(ErrorCode::invalid_input,"Native family UV shift syntax");
        size_t shifted=0;
        for(auto& packet:pass) if(packet.abi==DrawPacket::Abi::scene_material_v1&&
            packet.vertex_shader.source_hash==vertex&&packet.pixel_shader.source_hash==pixel) {
            if(packet.stride<44||packet.textures.size()<3||
               std::any_of(packet.textures.begin(),packet.textures.begin()+3,[](const auto& texture){return !texture.width||!texture.height;}))
                throw Error(ErrorCode::invalid_input,"Native family UV shift incompatible");
            for(size_t offset=0;offset<packet.vertices.size();offset+=packet.stride) for(size_t index=0;index<3;++index) {
                const size_t uv=20+index*8;
                const float shift_x=float(dx)/(2.0f*packet.textures[index].width);
                const float shift_y=float(dy)/(2.0f*packet.textures[index].height);
                float x,y;std::memcpy(&x,packet.vertices.data()+offset+uv,sizeof(x));
                std::memcpy(&y,packet.vertices.data()+offset+uv+4,sizeof(y));x+=shift_x;y+=shift_y;
                std::memcpy(packet.vertices.data()+offset+uv,&x,sizeof(x));
                std::memcpy(packet.vertices.data()+offset+uv+4,&y,sizeof(y));
            }
            ++shifted;
        }
        if(!shifted)throw Error(ErrorCode::invalid_input,"Native family UV shift absent");
        std::cout<<"native shifted primary UV family: vertex="<<std::hex<<vertex<<" pixel="<<pixel<<std::dec
            <<" draws="<<shifted<<" half_texels="<<dx<<','<<dy<<'\n'<<std::flush;
    }
    const size_t triangles=validate_live_scene_packet_order(pass);
    validate_live_title_phase_order(pass,postfx,ui);
    const auto frame=pass.front().frame_id;
    const auto previous=pass.back().draw_id;
    const bool ui_started=pass.back().abi==DrawPacket::Abi::retail_ui_v1;
    if(std::getenv("THPS_NATIVE_SHADER_FAMILY_DIAGNOSTICS")) {
        std::map<std::pair<uint64_t,uint64_t>,std::vector<uint64_t>> families;
        for(const auto& packet:pass) if(packet.abi==DrawPacket::Abi::scene_material_v1)
            families[{packet.vertex_shader.source_hash,packet.pixel_shader.source_hash}].push_back(packet.draw_id);
        for(const auto& [shaders,orders]:families)
            std::cout<<"native material shader family: vertex="<<std::hex<<shaders.first
                <<" pixel="<<shaders.second<<std::dec<<" draws="<<orders.size()
                <<" first="<<orders.front()<<" last="<<orders.back()<<'\n';
        std::cout<<std::flush;
    }
    if(std::getenv("THPS_NATIVE_DRAW_SHAPE_DIAGNOSTICS")) {
        for(const auto& packet:pass) if(packet.abi==DrawPacket::Abi::scene_material_v1)
            std::cout<<"native material draw shape: order="<<packet.draw_id
                <<" vertex="<<std::hex<<packet.vertex_shader.source_hash
                <<" pixel="<<packet.pixel_shader.source_hash<<std::dec
                <<" vertices="<<(packet.vertices.size()/packet.stride)
                <<" indices="<<packet.indices.size()<<" stride="<<packet.stride<<'\n';
        std::cout<<std::flush;
    }
    const auto groups=prepare_title_scene_passes(pass);
    std::unique_ptr<RenderSession> owned_session;
    if(!existing) owned_session=std::make_unique<RenderSession>();
    auto& session=existing?*existing:*owned_session;Image image;
    session.begin_title_execution(pass,postfx,ui);
    size_t shadow_passes=0,fog_prefixes=0;
    for(size_t group_index=0;group_index<groups.size();++group_index) {
        const auto [first,end]=groups[group_index];
        if(!is_depth_scene_packet(pass[first]) && shadow_passes) {
            if(shadow_passes!=1&&shadow_passes!=2) throw Error(ErrorCode::invalid_input,"Live scene shadow pass count mismatch");
            std::cout<<"live native shadow inputs linked: targets="<<shadow_passes
                <<" gpu_resident=true resolve=shader_min_sample\n"<<std::flush;
        }
        std::cout<<"live native pass begin: first="<<pass[first].draw_id<<" last="<<pass[end-1].draw_id
            <<" width="<<pass[first].width<<" height="<<pass[first].height<<" draws="<<(end-first)<<"\n"<<std::flush;
        if(const auto& target=pass[first].attachment_target;target)
            std::cout<<"native CPU pass target: frame="<<frame<<" first="<<pass[first].draw_id
                <<" surface="<<target->surface<<" color="<<target->color<<" depth="<<target->depth
                <<" clear_order="<<pass[first].initial_clear_order<<"\n"<<std::flush;
        const char* scene_proof=std::getenv("THPS_NATIVE_SCENE_PROOF");
        const char* scene_samples=std::getenv("THPS_NATIVE_SCENE_SAMPLES_PATH");
        const char* sky_tail=std::getenv("THPS_NATIVE_SKY_TAIL_SAMPLES_PREFIX");
        const char* shadow_depth=std::getenv("THPS_NATIVE_SHADOW_DEPTH_PREFIX");
        const bool read_shadow_depth=shadow_depth && *shadow_depth && is_depth_scene_packet(pass[first]);
        const bool read_scene=scene_proof && *scene_proof && !postfx.empty() && group_index+1==groups.size();
        const bool read_scene_samples=scene_samples && *scene_samples && !postfx.empty() && group_index+1==groups.size();
        const bool read_scene_output=read_scene||read_scene_samples;
        const bool read_sky_tail=sky_tail && *sky_tail && !postfx.empty() && group_index+1==groups.size();
        const auto group=std::span(pass).subspan(first,end-first);
        const auto fog=std::find_if(group.begin(),group.end(),[](const auto& p){return p.abi==DrawPacket::Abi::scene_fog_v1;});
        uint64_t sky_before_order=0,sky_fog_order=0;
        const bool final_postfx=!postfx.empty() && group_index+1==groups.size();
        if(fog!=group.end()) {
            const size_t prefix=size_t(fog-group.begin());
            if(!prefix || fog_prefixes || is_depth_scene_packet(group.front()))
                throw Error(ErrorCode::invalid_input,"Native fog scene prefix missing/repeated");
            auto before=session.render_pass_for_fog(group.first(prefix),fog->draw_id,
                fog->depth_resolve_order,read_sky_tail);++fog_prefixes;
            if(read_sky_tail) {
                sky_before_order=group[prefix-1].draw_id;
                sky_fog_order=fog->draw_id;
                write_attachment_samples(std::string(sky_tail)+".before.samples.bin",before);
            }
            std::cout<<"native fog depth input: frame="<<frame<<" order="<<fog->draw_id
                <<" producer_last_draw="<<group[prefix-1].draw_id
                <<" resolve=vulkan_sample1_d24 gpu_resident=true immutable=true host_upload=false"
                <<" cpu_resolve_order="<<fog->depth_resolve_order<<"\n"<<std::flush;
            if(final_postfx && read_sky_tail) {
                if(prefix+1>=group.size()) throw Error(ErrorCode::invalid_input,"Native sky-tail atmosphere boundary missing");
                auto after_fog=session.render_pass(group.subspan(prefix,1),true);
                write_attachment_samples(std::string(sky_tail)+".after-fog.samples.bin",after_fog);
                for(size_t i=prefix+1;i<group.size();++i) {
                    const bool last=i+1==group.size();
                    image=last?session.render_pass_for_postfx(group.subspan(i,1),pass[end-1].draw_id+1,
                            read_scene_output||read_sky_tail,true)
                        :session.render_pass(group.subspan(i,1),true);
                    write_attachment_samples(std::string(sky_tail)+".after-order-"+
                        std::to_string(group[i].draw_id)+".samples.bin",image);
                }
            } else image=final_postfx?session.render_pass_for_postfx(group.subspan(prefix),pass[end-1].draw_id+1,
                    read_scene_output,true)
                :session.render_pass(group.subspan(prefix),true);
        } else image=final_postfx?session.render_pass_for_postfx(group,pass[end-1].draw_id+1,read_scene_output)
            :read_shadow_depth?session.render_shadow_pass_with_depth_readback(group):session.render_pass(group);
        if(read_scene) write_ppm(scene_proof,image);
        if(read_scene_samples) write_attachment_samples(scene_samples,image);
        if(read_sky_tail) {
            if(!sky_before_order || !sky_fog_order) throw Error(ErrorCode::invalid_input,"Native sky-tail fog boundary missing");
            write_attachment_samples(std::string(sky_tail)+".after.samples.bin",image);
            std::ofstream metadata(std::string(sky_tail)+".attachments.json",std::ios::trunc);
            const uint64_t bytes=uint64_t(image.width)*image.height*image.samples*8;
            metadata<<"{\"schema\":1,\"width\":"<<image.width<<",\"height\":"<<image.height
                <<",\"samples\":"<<image.samples<<",\"bytes_per_snapshot\":"<<bytes
                <<",\"layout\":\"pixel_sample_rgba8_d32_le\",\"before_last_order\":"
                <<sky_before_order<<",\"after_fog_order\":"<<sky_fog_order
                <<",\"after_last_order\":"<<pass[end-1].draw_id<<"}\n";
            metadata.close();if(!metadata)throw Error(ErrorCode::readback,"Native attachment metadata write");
        }
        if(is_depth_scene_packet(pass[first])) {
            if(read_shadow_depth) {
                const uint64_t pixels=uint64_t(image.width)*image.height;
                if(image.samples!=1 || image.depth.size()!=pixels || !image.rgba.empty())
                    throw Error(ErrorCode::readback,"Native shadow depth readback shape");
                const std::string path=std::string(shadow_depth)+".order-"+std::to_string(pass[first].draw_id)+".depth.f32";
                std::ofstream out(path,std::ios::binary|std::ios::trunc);
                out.write(reinterpret_cast<const char*>(image.depth.data()),pixels*sizeof(float));
                out.close();if(!out)throw Error(ErrorCode::readback,"Native shadow depth write");
                std::cout<<"live native shadow depth readback: path="<<path<<" pixels="<<pixels<<'\n'<<std::flush;
            } else if(!image.rgba.empty() || !image.depth.empty())
                throw Error(ErrorCode::readback,"GPU-resident shadow pass unexpectedly returned host pixels");
            std::cout<<"live native shadow target: gpu_resident=true host_readback="<<read_shadow_depth<<"\n"<<std::flush;
            ++shadow_passes;
        }
        std::cout<<"live native pass complete: first="<<pass[first].draw_id<<" submissions="<<session.completed_submissions()<<"\n"<<std::flush;
    }
    const bool cpu_postfx_graph=!postfx.empty() && postfx.front().postfx_graph.has_value();
    if(cpu_postfx_graph || postfx.size()==22 || postfx.size()==17 || postfx.size()==15) {
        if(ui_started) throw Error(ErrorCode::invalid_input,"Scene-to-postfx graph received scene UI");
        const auto scene_source=previous+1;
        image=cpu_postfx_graph?render_cpu_postfx_graph(postfx,session,pass.back(),ui.empty())
            :render_postfx_graph_packets(postfx,&session,scene_source,ui.empty(),!ui.empty());
        std::cout<<"live native scene-to-postfx graph: source_order="<<previous
            <<" native_scene_consumer_order="<<postfx[cpu_postfx_graph?0:postfx.size()==22?6:postfx.size()==17?1:0].draw_id
            <<" gpu_resident_color=true gpu_resident_depth=true depth_resolve="<<(fog_prefixes?"sample0_d24":"shader_min_sample")
            <<" host_readback_links=0 host_upload=false\n";
        if(!ui.empty()) {
            if(ui.size()>256)
                throw Error(ErrorCode::invalid_input,"Native UI pass list missing or oversized");
            const auto ui_frame=ui.front().frame_id;uint64_t ui_previous=0;
            for(auto& packet:ui) {
                const bool fullscreen_color=packet.draw_id==200 && packet.abi==DrawPacket::Abi::authored_color_v1;
                if((packet.abi!=DrawPacket::Abi::retail_ui_v1 && !fullscreen_color) || packet.frame_id!=ui_frame ||
                   packet.draw_id<=ui_previous || packet.width!=1040 || packet.height!=584 || packet.samples!=2)
                    throw Error(ErrorCode::invalid_input,"Native UI pass identity/order/target mismatch");
                packet.initial_color.clear();packet.initial_depth.clear();packet.initial_clear.reset();
                ui_previous=packet.draw_id;
            }
            if(copy_pixel_spirv.empty() || ui.front().draw_id<2)
                throw Error(ErrorCode::invalid_input,"Native UI copy inputs missing");
            auto copy=postfx.back();copy.postfx_source_draws.reset();copy.exposure_history.reset();copy.postfx_graph.reset();
            copy.frame_id=ui_frame;copy.draw_id=ui.front().draw_id-1;
            copy.resource_generation=ui.front().resource_generation;
            copy.samples=2;copy.pixel_shader.spirv=std::move(copy_pixel_spirv);
            copy.pixel_shader.source_hash=0;copy.pixel_shader.source_words.clear();copy.pixel_shader.specialization.clear();
            copy.vertex_constants.clear();copy.pixel_constants.clear();copy.blend=false;copy.alpha_test=false;copy.depth_test=false;copy.depth_write=false;
            copy.color_write_mask=15;copy.initial_clear=DrawPacket::AttachmentClear{};
            copy.initial_color.clear();copy.initial_depth.clear();copy.native_texture_mask=1;
            copy.textures.resize(1);copy.textures[0].width=copy.width;copy.textures[0].height=copy.height;
            copy.textures[0].row_bytes=copy.width*4;copy.textures[0].format=TexturePacket::Format::rgba8;
            copy.textures[0].shared_rgba.reset();copy.textures[0].rgba.clear();
            session.derive_title_execution(copy,ExecutionRole::ui_copy);
            std::vector<DrawPacket> composed;composed.reserve(ui.size()+1);
            composed.push_back(std::move(copy));
            for(auto& packet:ui) composed.push_back(std::move(packet));
            std::cout<<"live native ui copy packet: samples="<<composed[0].samples<<" stride="<<composed[0].stride
                <<" textures="<<composed[0].textures.size()<<" vertex_constants="<<composed[0].vertex_constants.size()
                <<" pixel_constants="<<composed[0].pixel_constants.size()<<" alpha_test="<<composed[0].alpha_test
                <<" blend="<<composed[0].blend<<" depth_test="<<composed[0].depth_test<<" depth_write="<<composed[0].depth_write
                <<" color_mask="<<uint32_t(composed[0].color_write_mask)<<" target="<<composed[0].width<<'x'<<composed[0].height
                <<" texture="<<composed[0].textures[0].width<<'x'<<composed[0].textures[0].height<<'\n'<<std::flush;
            const auto gamma_ramp=composed.back().gamma_ramp_256;
            if(gamma_pixel_spirv.empty() || gamma_vertex_spirv.empty() ||
               std::all_of(gamma_ramp.begin(),gamma_ramp.end(),[](uint32_t value){return value==0;}))
                throw Error(ErrorCode::invalid_input,"Native presentation gamma ramp missing");
            const auto postfx_source=postfx.back().draw_id;
            image=session.render_pass_from_postfx(composed,postfx_source,false);
            const auto ui_target=composed.back().draw_id;
            session.retain_resolved_target(ui_target);
            auto gamma=postfx.back();gamma.postfx_source_draws.reset();gamma.exposure_history.reset();gamma.postfx_graph.reset();gamma.frame_id=ui_frame;gamma.draw_id=ui_target+1;gamma.resource_generation=composed.back().resource_generation;
            gamma.vertex_shader.spirv=std::move(gamma_vertex_spirv);gamma.vertex_shader.source_hash=0;
            gamma.vertex_shader.source_words.clear();gamma.vertex_shader.specialization.clear();gamma.vertex_constants.clear();
            gamma.samples=1;gamma.pixel_shader.spirv=std::move(gamma_pixel_spirv);gamma.pixel_shader.source_hash=0;
            gamma.pixel_shader.source_words.clear();gamma.pixel_shader.specialization.clear();gamma.pixel_constants.clear();
            gamma.blend=false;gamma.alpha_test=false;gamma.depth_test=false;gamma.depth_write=false;gamma.color_write_mask=15;
            gamma.initial_clear=DrawPacket::AttachmentClear{{0,0,0,255},1.f,0};
            gamma.initial_color.clear();gamma.initial_depth.clear();
            // Gamma samples the resolved UI target. The terminal postfx may
            // upscale a smaller input, so its sampler extent is not the source.
            gamma.native_texture_mask=1;gamma.textures.resize(2);gamma.textures[0]=composed.front().textures[0];
            auto& lut=gamma.textures[1];lut.width=256;lut.height=1;lut.row_bytes=1024;
            lut.format=TexturePacket::Format::rgba8;lut.min_filter=lut.mag_filter=TexturePacket::Filter::nearest;
            lut.address_u=lut.address_v=TexturePacket::Address::clamp;lut.rgba.resize(1024);
            for(uint32_t i=0;i<256;++i) {
                const uint32_t packed=gamma_ramp[i];
                const auto byte=[](uint32_t value){return uint8_t((value*255+511)/1023);};
                lut.rgba[i*4+0]=byte((packed>>20)&1023);lut.rgba[i*4+1]=byte((packed>>10)&1023);
                lut.rgba[i*4+2]=byte(packed&1023);lut.rgba[i*4+3]=255;
            }
            session.derive_title_execution(gamma,ExecutionRole::presentation_gamma);
            image=session.render_postfx_stage_from(gamma,ui_target,final_readback);
            session.complete_title_graph(frame,pass.front().draw_id,ui_target,gamma.draw_id);
            std::cout<<"live native postfx-to-ui pass: source_order="<<postfx_source<<" copy_order="<<composed[0].draw_id
                <<" ui_draws="<<(composed.size()-1)<<" last_order="<<composed.back().draw_id
                <<" gamma_order="<<gamma.draw_id<<" gpu_resident_source=true host_upload=false host_readbacks="<<(final_readback?1:0)<<"\n";
        } else {
            session.promote_postfx_target(postfx.back().draw_id);
            session.complete_postfx_graph(frame,pass.front().draw_id,postfx.back().draw_id);
        }
    } else if(postfx.size()==1) {
        auto packet=std::move(postfx.front());
        if(ui_started || previous!=142 || packet.frame_id!=frame ||
           (packet.draw_id!=146 && packet.draw_id!=160) ||
           packet.abi!=DrawPacket::Abi::postfx_downsample_v1 || packet.textures.size()!=1 ||
           packet.textures[0].width!=image.width || packet.textures[0].height!=image.height)
            throw Error(ErrorCode::invalid_input,"Scene-to-postfx identity/order/source mismatch");
        image=session.render_postfx_stage_from(packet,143,true);
        std::cout<<"live native scene-to-postfx: source_order=142 postfx_order="<<packet.draw_id
            <<" gpu_resident_resolve=true host_readback_links=0 host_upload=false\n";
    }
    if(!defer_present && !session.exposure_priming_required() && !std::getenv("THPS_NATIVE_SKIP_PRESENT")) {
        if(presenter) presenter->present(); else session.present_window();
    }
    std::cout<<"live native scene pass: frame="<<frame<<" draws="<<pass.size()<<" last_order="<<previous
        <<" triangles="<<triangles<<" passes="<<(groups.size()+fog_prefixes)<<" submissions="<<session.completed_submissions()<<" real_vulkan=true\n";
    return image;
}
void thps::native_renderer::validate_live_title_phase_order(
    std::span<const DrawPacket> scene,std::span<const DrawPacket> postfx,
    std::span<const DrawPacket> ui) {
    if(scene.empty()) throw Error(ErrorCode::invalid_input,"Native title scene missing");
    const auto id=scene.front().frame_id;
    auto previous=scene.back().draw_id;
    for(const auto phase:{postfx,ui}) for(const auto& packet:phase) {
        if(packet.frame_id!=id || packet.draw_id<=previous)
            throw Error(ErrorCode::invalid_input,"Native title phase frame/order mismatch");
        previous=packet.draw_id;
    }
}
static void write_title_execution(RenderSession& session,uint64_t frame_id) {
    if(const char* directory=std::getenv("THPS_NATIVE_EXECUTION_DIRECTORY");directory && *directory) {
        std::filesystem::create_directories(directory);
        const auto path=std::filesystem::path(directory)/("frame-"+std::to_string(frame_id)+".json");
        if(std::filesystem::exists(path))throw Error(ErrorCode::invalid_input,"Execution manifest already exists");
        auto pending=path;pending+=".pending";
        {std::ofstream out(pending,std::ios::trunc);out<<session.completed_title_execution();
         out.close();if(!out)throw Error(ErrorCode::invalid_input,"Execution manifest write failed");}
        std::filesystem::rename(pending,path);
    }
}
Image thps::native_renderer::render_live_title_frame(PreparedTitleFrame frame,
                                                      RenderSession& session,
                                                      WindowPresenter* presenter,
                                                      bool defer_present,
                                                      bool final_readback) {
    if((!frame.postfx.empty() && !frame.postfx.front().postfx_graph && frame.postfx.size()!=22 && frame.postfx.size()!=17 && frame.postfx.size()!=15) ||
       (((!frame.postfx.empty() && frame.postfx.front().postfx_graph) || frame.postfx.size()==22 || frame.postfx.size()==17) && frame.ui.empty() && !std::getenv("THPS_NATIVE_ALLOW_MISSING_UI")))
        throw Error(ErrorCode::invalid_input,"Prepared native title frame phases missing");
    return render_live_scene_packets(std::move(frame.scene),std::move(frame.postfx),
                                     std::move(frame.ui),std::move(frame.copy_pixel_spirv),std::move(frame.gamma_pixel_spirv),
                                     std::move(frame.gamma_vertex_spirv),
                                     &session,presenter,defer_present,final_readback);
}
static std::vector<DrawPacket> load_packet_list(const std::filesystem::path& list_path,
                                                bool allow_title_packets) {
    std::ifstream list(list_path);std::vector<DrawPacket> packets;std::string path;
    while(std::getline(list,path)) if(!path.empty())
        packets.push_back(allow_title_packets && std::filesystem::path(path).extension()==".ntp"
            ?load_title_packet(path):load_draw_capture(path));
    if(!list.eof()) throw Error(ErrorCode::invalid_input,"Native packet list read failed");
    return packets;
}
static Image render_live_scene_pass(const std::filesystem::path& list_path,const char* postfx_path=nullptr,
                                    const char* graph_initial=nullptr,const char* ui_path=nullptr,
                                    const char* copy_shader_path=nullptr,RenderSession* existing=nullptr,
                                    WindowPresenter* presenter=nullptr,bool defer_present=false,
                                    bool final_readback=true) {
    auto scene=load_packet_list(list_path,true);std::vector<DrawPacket> postfx,ui;
    if(postfx_path) {
        if(graph_initial) postfx=load_packet_list(postfx_path,false);
        else postfx.push_back(load_draw_capture(postfx_path));
    }
    if(ui_path) ui=load_packet_list(ui_path,true);
    auto copy=copy_shader_path?load(copy_shader_path):std::vector<uint32_t>{};
    return render_live_scene_packets(std::move(scene),std::move(postfx),std::move(ui),
                                     std::move(copy),{},{},existing,presenter,defer_present,final_readback);
}
struct LiveTitleFrameFiles {
    std::string scene,postfx,initial,ui,copy;
};
static LiveTitleFrameFiles load_live_title_frame_files(const char* descriptor) {
    std::ifstream input(descriptor);LiveTitleFrameFiles files;
    for(auto* value:{&files.scene,&files.postfx,&files.initial,&files.ui,&files.copy})
        if(!std::getline(input,*value) || value->empty())
            throw Error(ErrorCode::invalid_input,"Live title frame descriptor is incomplete");
    std::string extra;
    if(std::getline(input,extra) || !input.eof())
        throw Error(ErrorCode::invalid_input,"Live title frame descriptor has trailing data");
    return files;
}
static uint64_t live_title_frame_id(const LiveTitleFrameFiles& files) {
    std::ifstream list(files.scene);std::string packet_path;
    if(!std::getline(list,packet_path) || packet_path.empty())
        throw Error(ErrorCode::invalid_input,"Live title sequence scene list is empty");
    return load_draw_capture(packet_path).frame_id;
}
static PreparedTitleFrame load_prepared_title_frame(const LiveTitleFrameFiles& files) {
    PreparedTitleFrame frame;
    frame.scene=load_packet_list(files.scene,true);
    frame.postfx=load_packet_list(files.postfx,false);
    frame.ui=load_packet_list(files.ui,true);
    frame.copy_pixel_spirv=load(files.copy.c_str());
    return frame;
}
static Image render_live_title_sequence(const char* first_path,const char* second_path) {
    const auto first=load_live_title_frame_files(first_path),second=load_live_title_frame_files(second_path);
    const auto first_frame=live_title_frame_id(first),second_frame=live_title_frame_id(second);
    if(!first_frame || second_frame<=first_frame)
        throw Error(ErrorCode::invalid_input,"Live title sequence frame identity did not advance");
    RenderSession session;
    auto image=render_live_title_frame(load_prepared_title_frame(first),session,nullptr,true);
    WindowPresenter presenter(session);presenter.present();
    const auto first_submissions=session.completed_submissions();
    session.retire_frame();
    image=render_live_title_frame(load_prepared_title_frame(second),session,&presenter);
    if(session.completed_submissions()<=first_submissions)
        throw Error(ErrorCode::submit,"Live title sequence did not advance submissions");
    std::cout<<"live native title sequence: first_frame="<<first_frame<<" second_frame="<<second_frame
        <<" frames=2 presentations=2 first_submissions="<<first_submissions
        <<" total_submissions="<<session.completed_submissions()
        <<" persistent_session=true persistent_swapchain=true real_vulkan=true\n";
    return image;
}
Image thps::native_renderer::render_live_title_stream(const std::filesystem::path& root) {
    uint32_t frame_limit=4;
    if(const char* value=std::getenv("THPS_NATIVE_STREAM_FRAMES");value && *value) {
        char* end=nullptr;const auto parsed=std::strtoul(value,&end,10);
        if(!end || *end || parsed>64 || parsed==1)
            throw Error(ErrorCode::invalid_input,"Live title stream frame count bounds");
        frame_limit=uint32_t(parsed);
    }
    const bool continuous=frame_limit==0;
    RenderSession session;std::unique_ptr<WindowPresenter> presenter;Image image;
    uint64_t previous_frame=0;uint32_t rendered_frames=0;
    for(uint32_t sequence=0;continuous || sequence<frame_limit;++sequence) {
        const auto stem="frame-"+std::to_string(sequence);
        const auto ready=root/(stem+".ready");
        const auto stop=root/"stop";
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(40);
        while(!std::filesystem::exists(ready) && !std::filesystem::exists(stop) &&
              std::chrono::steady_clock::now()<deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if(continuous && std::filesystem::exists(stop) && !std::filesystem::exists(ready)) break;
        if(!std::filesystem::exists(ready))
            throw Error(ErrorCode::closed,"Live title stream next-frame deadline");
        const auto descriptor=root/(stem+".frame");
        const auto files=load_live_title_frame_files(descriptor.c_str());
        const auto frame=live_title_frame_id(files);
        if(!frame || frame<=previous_frame)
            throw Error(ErrorCode::invalid_input,"Live title stream frame identity did not advance");
        if(sequence) session.retire_frame();
        image=render_live_title_frame(load_prepared_title_frame(files),session,
                                      presenter.get(),sequence==0,
                                      !continuous && sequence+1==frame_limit);
        if(!presenter) {presenter=std::make_unique<WindowPresenter>(session);presenter->present();}
        previous_frame=frame;++rendered_frames;
        auto pending=root/(stem+".consumed.pending");
        {std::ofstream out(pending,std::ios::trunc);out<<frame<<'\n';if(!out) throw Error(ErrorCode::submit,"Live title stream retirement write");}
        std::filesystem::rename(pending,root/(stem+".consumed"));
    }
    if(rendered_frames<2) throw Error(ErrorCode::closed,"Live title stream ended before two frames");
    std::cout<<"live native title stream: frames="<<rendered_frames<<" last_frame="<<previous_frame
        <<" presentations="<<rendered_frames<<" submissions="<<session.completed_submissions()
        <<" max_outstanding=1 persistent_session=true persistent_swapchain=true continuous="
        <<(continuous?"true":"false")<<" real_vulkan=true\n";
    return image;
}
namespace {
void atomic_text(const std::filesystem::path& path,const std::string& value) {
    auto pending=path;pending+=".pending";{std::ofstream out(pending,std::ios::trunc);out<<value;if(!out)throw Error(ErrorCode::submit,"Native coordinator marker write");}
    std::filesystem::rename(pending,path);
}
bool wait_path(const std::filesystem::path& path,std::chrono::steady_clock::time_point deadline) {
    while(!std::filesystem::exists(path)&&std::chrono::steady_clock::now()<deadline)std::this_thread::sleep_for(std::chrono::milliseconds(2));
    return std::filesystem::exists(path);
}
uint64_t marker_frame(const std::filesystem::path& path) {
    std::ifstream in(path);std::string value((std::istreambuf_iterator<char>(in)),{});const auto key=value.find("\"frame\":");
    if(!in||key==std::string::npos)throw Error(ErrorCode::invalid_input,"Native coordinator frame marker");
    const char* first=value.c_str()+key+8;char* end=nullptr;const auto frame=std::strtoull(first,&end,10);
    if(!frame||end==first)throw Error(ErrorCode::invalid_input,"Native coordinator frame identity");return frame;
}
uint64_t packet_frame(const std::filesystem::path& path) {
    std::ifstream in(path,std::ios::binary);std::array<char,28> header{};in.read(header.data(),header.size());uint64_t frame=0;
    if(!in)throw Error(ErrorCode::invalid_input,"Native coordinator packet header");std::memcpy(&frame,header.data()+20,8);return frame;
}
void remove_capture_inputs(const std::filesystem::path& root) {
    const std::array<std::string_view,8> prefixes={"first-scene.","first-textured-scene.","depth-scene-order-","material-scene-order-",
        "sky-scene-order-","atmosphere-scene-order-","postfx-scene-order-","material-capture-frame.json"};
    for(const auto& entry:std::filesystem::directory_iterator(root))if(entry.is_regular_file())for(const auto prefix:prefixes)
        if(entry.path().filename().string().starts_with(prefix)){std::filesystem::remove(entry.path());break;}
}
uint64_t packet_payload_fingerprint(const DrawPacket& packet) {
    // Compact diagnostics only. Admission uses same_draw_packet over every
    // owned field, never this deliberately partial, collision-prone hash.
    uint64_t hash=1469598103934665603ull;
    const auto bytes=[&](const void* data,size_t size){for(const auto value:std::span(static_cast<const uint8_t*>(data),size)){hash^=value;hash*=1099511628211ull;}};
    const auto vector=[&](const auto& values){bytes(values.data(),values.size()*sizeof(values[0]));};
    bytes(&packet.draw_id,sizeof(packet.draw_id));vector(packet.vertices);vector(packet.indices);
    vector(packet.vertex_constants);vector(packet.pixel_constants);vector(packet.initial_color);vector(packet.initial_depth);
    for(const auto& texture:packet.textures){bytes(&texture.width,sizeof(texture.width));bytes(&texture.height,sizeof(texture.height));bytes(&texture.format,sizeof(texture.format));const auto payload=texture.bytes();bytes(payload.data(),payload.size());}
    return hash;
}
uint64_t packet_set_fingerprint(const std::map<uint64_t,DrawPacket>& packets) {
    uint64_t hash=1469598103934665603ull;
    for(const auto& [order,packet]:packets){hash^=packet_payload_fingerprint(packet);hash*=1099511628211ull;}
    return hash;
}
std::vector<std::filesystem::path> native_frame_paths(const std::filesystem::path& root,uint64_t frame) {
    std::vector<std::filesystem::path> paths;
    for(uint64_t order=26;order<=60;++order)paths.push_back(root/("live-scene-depth-order-"+std::to_string(order)+".ndraw"));
    for(uint64_t order=63;order<=97;++order)paths.push_back(root/("live-scene-depth-order-"+std::to_string(order)+".ndraw"));
    paths.push_back(root/"live-scene-color.ndraw");const auto textured=root/"live-scene.ndraw";
    if(std::filesystem::exists(textured)&&packet_frame(textured)==frame)paths.push_back(textured);
    for(uint64_t order=102;order<=136;++order)paths.push_back(root/("live-scene-material-order-"+std::to_string(order)+".ndraw"));
    paths.push_back(root/"live-scene-sky.ndraw");for(uint64_t order=140;order<=142;++order)paths.push_back(root/("live-scene-atmosphere-order-"+std::to_string(order)+".ndraw"));
    return paths;
}
std::vector<std::filesystem::path> postfx_frame_paths(const std::filesystem::path& root) {
    std::vector<std::filesystem::path> paths;for(uint64_t order=156;order<=180;order+=2)paths.push_back(root/("live-postfx-"+std::to_string(order)+".ndraw"));
    for(const uint64_t order:{181,182,184,186})paths.push_back(root/("live-postfx-"+std::to_string(order)+".ndraw"));return paths;
}
std::vector<std::filesystem::path> ui_frame_paths(const std::filesystem::path& root,uint64_t frame) {
    std::vector<std::filesystem::path> paths;for(uint64_t order=188;order<=199;++order)
        paths.push_back(root/"packets"/("frame-"+std::to_string(frame)+"-draw-"+std::to_string(order)+".ntp"));
    paths.push_back(root/"packets"/("frame-"+std::to_string(frame)+"-draw-201.ntp"));return paths;
}
struct StreamFrameRecord {
    TitleFrameClose close;
    FramePacketSequence received;
    std::array<uint64_t,3> counts{};
    uint64_t sequence=0,submission=0;
    bool priming=false,sampled=false;
    // Same-process monotonic host observations, not GPU timestamps or scanout.
    enum Stage { request,first_packet,closed,archive_begin,archive_end,render_begin,render_end,
                 proof_begin,proof_end,present_begin,present_end,execution_begin,execution_end,reply_sent };
    std::array<uint64_t,14> ns{};
};
void write_stream_frame(const std::filesystem::path& root,const StreamFrameRecord& row) {
    const auto& c=row.close;
    std::ofstream out(root/"native-stream-frames.jsonl",std::ios::app);
    out<<"{\"schema\":1,\"sequence\":"<<row.sequence<<",\"frame\":"<<c.frame
       <<",\"close\":{\"frame\":"<<c.frame<<",\"last_order\":"<<c.last_order
       <<",\"packet_count\":"<<c.packet_count<<",\"packet_hash\":"<<c.packet_hash
       <<",\"device\":"<<c.title_frame.device<<",\"present_count\":"<<c.title_frame.present_count
       <<",\"present_caller\":"<<c.present_caller<<",\"present_count_after\":"<<c.present_count_after<<'}'
       <<",\"received\":{\"packet_count\":"<<row.received.count<<",\"packet_hash\":"<<row.received.hash<<'}'
       <<",\"counts\":{\"scene\":"<<row.counts[0]<<",\"postfx\":"<<row.counts[1]<<",\"ui\":"<<row.counts[2]<<'}'
       <<",\"disposition\":"<<(row.priming?4:1)<<",\"completed_submission\":"<<row.submission
       <<",\"sampled\":"<<(row.sampled?"true":"false")<<",\"timing_ns\":{";
    constexpr const char* stages[]={"request","first_packet","close","archive_begin","archive_end",
        "render_begin","render_end","proof_begin","proof_end","present_begin","present_end",
        "execution_begin","execution_end","reply_sent"};
    for(size_t i=0;i<row.ns.size();++i) {
        if(i)out<<',';out<<'"'<<stages[i]<<"\":";
        if(row.priming&&(i==StreamFrameRecord::present_begin||i==StreamFrameRecord::present_end))out<<"null";
        else out<<row.ns[i];
    }
    out<<"}}\n";out.close();
    if(!out)throw Error(ErrorCode::submit,"Native stream timing receipt write");
}
int coordinate_live_title(const std::filesystem::path& root,const std::filesystem::path& receipt,
    const std::filesystem::path& shader_directory,const std::filesystem::path& fallback_shaders={}) {
    const bool reference_output=native_reference_output_requested(std::getenv("THPS_NATIVE_REFERENCE_OUTPUT"));
    const auto coordinator_started=StreamMeasurement::Clock::now();
    const auto elapsed_ns=[&](StreamMeasurement::Time time) {
        return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(time-coordinator_started).count());
    };
    const auto stamp=[&] {return elapsed_ns(StreamMeasurement::Clock::now());};
    const char* measure_value=std::getenv("THPS_NATIVE_MEASURE_STREAM");
    const bool measure=measure_value!=nullptr;
    if(measure && (std::string_view(measure_value)!="1" || reference_output))
        throw Error(ErrorCode::invalid_input,"Native measurement requires explicit takeover mode");
    std::filesystem::create_directories(root/"packets");
    PacketFdReceiver receiver(root/"native-packets.sock");atomic_text(root/"native-packet-socket-ready","memfd-scm-rights\n");
    uint32_t acquire_seconds=100;
    if(const char* value=std::getenv("THPS_NATIVE_ACQUIRE_SECONDS");value&&*value) {
        char* end=nullptr;const auto parsed=std::strtoul(value,&end,10);
        // Full moving-scene frames can take over twenty seconds on the Deck;
        // keep the diagnostic bounded while allowing the later draw window.
        if(!end||*end||parsed<1||parsed>600)throw Error(ErrorCode::invalid_input,"Native acquire duration bounds");
        acquire_seconds=uint32_t(parsed);
    }
    const auto acquire_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(acquire_seconds);std::vector<uint64_t> frames;uint32_t sequence=0;
    bool last_presented_had_ui=false;
    uint64_t last_presented_last_order=0;
    std::array<uint64_t,3> last_presented_packet_counts{};
    auto duration_deadline=std::chrono::steady_clock::time_point::max();
    auto next_frame_deadline=std::chrono::steady_clock::time_point::max();RenderSession session;std::unique_ptr<WindowPresenter> presenter;
    const char* proof_value=std::getenv("THPS_NATIVE_PROOF_FRAME_PATH");
    const std::filesystem::path proof_path=proof_value?proof_value:"";bool proof_written=false;
    uint32_t proof_sequence=0;
    if(const char* value=std::getenv("THPS_NATIVE_PROOF_FRAME_INDEX");value&&*value) {
        char* end=nullptr;const auto parsed=std::strtoul(value,&end,10);
        if(!end||*end||parsed>63)throw Error(ErrorCode::invalid_input,"Native proof frame index bounds");
        proof_sequence=uint32_t(parsed);
    }
    uint32_t stream_seconds=30;
    if(const char* value=std::getenv("THPS_NATIVE_STREAM_SECONDS");value&&*value) {
        char* end=nullptr;const auto parsed=std::strtoul(value,&end,10);
        if(!end||*end||parsed<1||parsed>600)throw Error(ErrorCode::invalid_input,"Native stream duration bounds");
        stream_seconds=uint32_t(parsed);
    }
    uint32_t stream_frames=0;
    if(const char* value=std::getenv("THPS_NATIVE_STREAM_FRAMES");value&&*value) {
        char* end=nullptr;const auto parsed=std::strtoul(value,&end,10);
        if(!end||*end||parsed>64)throw Error(ErrorCode::invalid_input,"Native stream frame count bounds");
        stream_frames=uint32_t(parsed);
    }
    uint32_t completion_grace_seconds=30;
    if(const char* value=std::getenv("THPS_NATIVE_STREAM_DRAIN_SECONDS")) {
        char* end=nullptr;const auto parsed=std::strtoul(value,&end,10);
        if(!*value||!end||*end||parsed<1||parsed>120)
            throw Error(ErrorCode::invalid_input,"Native stream completion grace bounds");
        completion_grace_seconds=uint32_t(parsed);
    }
    std::optional<uint32_t> artifact_samples;
    if(const char* value=std::getenv("THPS_NATIVE_ARTIFACT_SAMPLE_FRAMES")) {
        char* end=nullptr;const auto parsed=std::strtoul(value,&end,10);
        if(!*value||!end||*end||parsed<1||parsed>64)
            throw Error(ErrorCode::invalid_input,"Native artifact sample count bounds");
        artifact_samples=uint32_t(parsed);
    }
    const StreamArtifactPolicy artifacts(artifact_samples,std::getenv("THPS_NATIVE_FRAME_ARCHIVE_ALL")!=nullptr,measure);
    std::optional<StreamMeasurement> measurement;
    std::vector<StreamFrameRecord> measured_frames;
    uint64_t request_ns=stamp(),candidate_first_ns=0,candidate_close_ns=0;
    if(measure) {
        const char* run=std::getenv("THPS_NATIVE_CAPTURE_RUN_ID");
        const char* archive=std::getenv("THPS_NATIVE_FRAME_ARCHIVE");
        const char* execution=std::getenv("THPS_NATIVE_EXECUTION_DIRECTORY");
        if(stream_frames || proof_sequence!=1 || proof_path.empty() || !run ||
           std::string_view(run).size()!=32 || std::string_view(run).find_first_not_of("0123456789abcdef")!=std::string_view::npos ||
           !archive || !*archive || !execution || !*execution)
            throw Error(ErrorCode::invalid_input,"Native measurement needs duration, run identity and initial proof artifacts");
        measurement.emplace(std::chrono::seconds(stream_seconds),std::chrono::seconds(acquire_seconds),
                            std::chrono::seconds(completion_grace_seconds));
        const auto requested=StreamMeasurement::Clock::now();
        measurement->begin_frame(requested);request_ns=elapsed_ns(requested);
    }
    uint64_t proof_frame=0,proof_bytes=0;uint32_t proof_width=0,proof_height=0;
    uint64_t candidate=0;std::map<uint64_t,DrawPacket> scene,postfx,ui;
    FramePacketSequence candidate_sequence;
    std::optional<TitleFrameClose> candidate_close;
    uint64_t last_answered_close_frame=0;
    const auto verify_close_order=[&](const TitleFrameClose& close) {
        if(measure && close.frame<=last_answered_close_frame)
            throw Error(ErrorCode::invalid_input,"Native measurement repeated or regressed frame close");
    };
    // One description of what a candidate holds, used by the periodic status,
    // the rejection path and the terminal failure. A frame the coordinator
    // refuses is refused for a reason the coordinator alone can see, and a run
    // that rejected every frame for ten minutes used to report nothing but
    // "incomplete" - the status file was only ever written while a candidate
    // was live, and a rejection clears it before the next idle poll.
    const auto family_counts=[&] {
        std::array<size_t,5> counts{};
        for(const auto& [packet_order,packet]:scene)switch(packet.abi) {
        case DrawPacket::Abi::scene_depth_v1:
        case DrawPacket::Abi::scene_depth_textured_v1:
        case DrawPacket::Abi::scene_depth_textured_v2:++counts[0];break;
        case DrawPacket::Abi::scene_color_v1:++counts[1];break;
        case DrawPacket::Abi::scene_fog_v1:
        case DrawPacket::Abi::scene_textured_v1:++counts[2];break;
        case DrawPacket::Abi::scene_material_v1:++counts[3];break;
        case DrawPacket::Abi::scene_atmosphere_v1:++counts[4];break;
        default:break;
        }
        return counts;
    };
    const auto describe_families=[&](const std::array<size_t,5>& counts) {
        return "depth="+std::to_string(counts[0])+" color="+std::to_string(counts[1])+
            " textured="+std::to_string(counts[2])+" material="+std::to_string(counts[3])+
            " atmosphere="+std::to_string(counts[4])+" postfx="+std::to_string(postfx.size())+
            " ui="+std::to_string(ui.size());
    };
    const auto write_candidate_status=[&](uint64_t frame,const std::array<size_t,5>& counts) {
        atomic_text(root/"native-candidate-status.json","{\"frame\":"+std::to_string(frame)+
            ",\"depth\":"+std::to_string(counts[0])+",\"color\":"+std::to_string(counts[1])+
            ",\"textured\":"+std::to_string(counts[2])+",\"material\":"+std::to_string(counts[3])+
            ",\"atmosphere\":"+std::to_string(counts[4])+",\"postfx\":"+std::to_string(postfx.size())+
            ",\"ui\":"+std::to_string(ui.size())+"}\n");
    };
    const auto reply_close=[&](const TitleFrameClose& close,TitleFrameDisposition disposition,uint64_t submission=0) {
        // Keep answered identities after the transport releases its peer. A
        // second connection must not replay a completed logical frame, even
        // while draining after the final presentation.
        verify_close_order(close);
        std::ofstream receipt(root/"native-frame-replies.log",std::ios::app);
        receipt<<close.frame<<' '<<close.title_frame.device<<' '<<close.title_frame.present_count<<' '
            <<uint32_t(disposition)<<' '<<submission<<'\n';
        receipt.close();if(!receipt)throw Error(ErrorCode::submit,"Native frame reply receipt write");
        receiver.reply_frame_close({close,disposition,submission});
        if(measure)last_answered_close_frame=close.frame;
    };
    const auto drain_event=[&](std::chrono::steady_clock::time_point deadline) {
        auto event=receiver.receive_event(deadline);
        if(event)if(const auto* close=std::get_if<TitleFrameClose>(&*event))
            reply_close(*close,TitleFrameDisposition::not_requested);
    };
    auto next_candidate_status=std::chrono::steady_clock::time_point::min();
    const bool allow_missing_ui=std::getenv("THPS_NATIVE_ALLOW_MISSING_UI")!=nullptr;
    const bool allow_scene_only=std::getenv("THPS_NATIVE_ALLOW_SCENE_ONLY")!=nullptr;
    if((reference_output || measure) && (allow_missing_ui || allow_scene_only))
        throw Error(ErrorCode::invalid_input,"Reference output and measurement require complete scene/postfx/UI");
    auto missing_ui_grace=std::chrono::steady_clock::time_point::max();
    const auto marked_material_frame=[&] {
        std::ifstream in(root/"material-capture-frame.json");std::string text;
        if(!std::getline(in,text))return uint64_t{};
        const auto first=text.find_first_of("0123456789");
        if(first==std::string::npos)return uint64_t{};
        char* end=nullptr;const auto value=std::strtoull(text.c_str()+first,&end,10);
        return end&&end!=text.c_str()+first?uint64_t(value):uint64_t{};
    };
    const auto complete=[&] {
        size_t depth=0,color=0,textured=0,material=0,atmosphere=0;
        for(const auto& [packet_order,packet]:scene) switch(packet.abi) {
        case DrawPacket::Abi::scene_depth_v1:
        case DrawPacket::Abi::scene_depth_textured_v1:
        case DrawPacket::Abi::scene_depth_textured_v2:++depth;break;
        case DrawPacket::Abi::scene_color_v1:++color;break;
        case DrawPacket::Abi::scene_fog_v1:
        case DrawPacket::Abi::scene_textured_v1:++textured;break;
        case DrawPacket::Abi::scene_material_v1:++material;break;
        case DrawPacket::Abi::scene_atmosphere_v1:++atmosphere;break;
        default:break;
        }
        const bool classic_lead=color==1 && depth>=2 && textured>=2;
        const bool material_lead=color==0 && depth==0 && textured>=1;
        const bool gameplay_lead=depth>2 && (textured>=1 || material>=1);
        const bool world_only=color==1 && depth==0 && textured>=2 && material==0;
        const bool exposure_prefix=!postfx.empty() && postfx.begin()->second.pixel_shader.source_hash==0xFE4C9B95A407AD0Aull;
        const auto expected_postfx=exposure_prefix?22u:gameplay_lead&&color==0?15u:17u;
        const bool title_frame_finished=candidate_close.has_value();
        if(allow_missing_ui&&title_frame_finished&&ui.empty()&&
           missing_ui_grace==std::chrono::steady_clock::time_point::max())
            missing_ui_grace=std::chrono::steady_clock::now()+std::chrono::seconds(20);
        const bool ui_ready=!ui.empty() || allow_scene_only || (allow_missing_ui&&title_frame_finished);
        const bool postfx_ready=(!postfx.empty() && postfx.begin()->second.postfx_graph) || postfx.size()==expected_postfx || (allow_scene_only&&postfx.empty());
        const bool atmosphere_ready=(gameplay_lead||material_lead)?
            (atmosphere==0||atmosphere>=3):atmosphere>=3;
        return (classic_lead || material_lead || gameplay_lead || world_only) && (material>=1 || world_only) && atmosphere_ready &&
            postfx_ready && ui_ready && title_frame_finished;
    };
    const auto render_candidate=[&] {
        if(!complete())return false;
        const bool frame_has_ui=!ui.empty();
        StreamFrameRecord row;
        row.sequence=sequence;row.close=*candidate_close;row.received=candidate_sequence;
        row.counts={scene.size(),postfx.size(),ui.size()};row.sampled=artifacts.archive(sequence);
        row.ns[StreamFrameRecord::request]=request_ns;
        row.ns[StreamFrameRecord::first_packet]=candidate_first_ns;
        row.ns[StreamFrameRecord::closed]=candidate_close_ns;
        if(!measure) {
        std::cout<<"native packet fingerprints: sequence="<<sequence<<" frame="<<candidate<<" scene="<<packet_set_fingerprint(scene)
            <<" postfx="<<packet_set_fingerprint(postfx)<<" ui="<<packet_set_fingerprint(ui)<<'\n'<<std::flush;
        std::map<std::pair<uint64_t,uint64_t>,size_t> material_shaders;
        for(const auto& [packet_order,packet]:scene)if(packet.abi==DrawPacket::Abi::scene_material_v1)
            ++material_shaders[{packet.vertex_shader.source_hash,packet.pixel_shader.source_hash}];
        for(const auto& [shaders,count]:material_shaders)
            std::cout<<"native material shader family: vertex="<<std::hex<<shaders.first
                <<" pixel="<<shaders.second<<std::dec<<" draws="<<count<<'\n';
        std::cout<<std::flush;
        }
        PreparedTitleFrame prepared;for(auto& [packet_order,value]:scene)prepared.scene.push_back(std::move(value));
        for(auto& [packet_order,value]:postfx)prepared.postfx.push_back(std::move(value));
        for(auto& [packet_order,value]:ui)prepared.ui.push_back(std::move(value));
        prepared.copy_pixel_spirv=load(resolve_title_shader_artifact(shader_directory,fallback_shaders,"postfx_copy.frag.spv").c_str());
        prepared.gamma_pixel_spirv=load(resolve_title_shader_artifact(shader_directory,fallback_shaders,"presentation_gamma.frag.spv").c_str());
        prepared.gamma_vertex_spirv=load(resolve_title_shader_artifact(shader_directory,fallback_shaders,"postfx_downsample.vert.spv").c_str());
        row.ns[StreamFrameRecord::archive_begin]=stamp();
        if(artifacts.archive(sequence))if(const char* archive=std::getenv("THPS_NATIVE_FRAME_ARCHIVE");archive&&*archive) {
            std::filesystem::path path=archive;
            if(sequence)path=path.parent_path()/(path.stem().string()+"-"+std::to_string(candidate)+path.extension().string());
            // The measured run reserves two samples; refuse an unexpectedly
            // large frame synchronously, before its bytes exhaust that reserve.
            save_title_frame_archive(prepared,path,measure?80ull*1024*1024:2ull*1024*1024*1024);
            std::cout<<"native frame archive: frame="<<candidate<<" bytes="<<std::filesystem::file_size(path)<<'\n'<<std::flush;
        }
        row.ns[StreamFrameRecord::archive_end]=stamp();
        row.ns[StreamFrameRecord::render_begin]=stamp();
        if(sequence)session.retire_frame();
        const bool proof_readback=!proof_path.empty()&&!proof_written&&sequence==proof_sequence;
        auto image=render_live_title_frame(std::move(prepared),session,presenter.get(),true,proof_readback);
        row.ns[StreamFrameRecord::render_end]=stamp();
        const bool priming=session.exposure_priming_required();
        row.priming=priming;
        if(measure && priming!=(sequence==0))
            throw Error(ErrorCode::invalid_input,"Native measurement needs one initial exposure primer");
        row.ns[StreamFrameRecord::proof_begin]=stamp();
        if(proof_readback){write_ppm(proof_path,image);proof_written=true;proof_frame=candidate;proof_width=image.width;proof_height=image.height;proof_bytes=image.rgba.size();}
        row.ns[StreamFrameRecord::proof_end]=stamp();
        if(!priming) {
            row.ns[StreamFrameRecord::present_begin]=stamp();
            if(!presenter)presenter=std::make_unique<WindowPresenter>(session);
            presenter->present();
            const auto presented=StreamMeasurement::Clock::now();
            row.ns[StreamFrameRecord::present_end]=elapsed_ns(presented);
            if(measurement)measurement->presented(presented);
            if(frames.empty())duration_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(stream_seconds);
            frames.push_back(candidate);last_presented_had_ui=frame_has_ui;
            last_presented_last_order=candidate_close->last_order;
            last_presented_packet_counts={scene.size(),postfx.size(),ui.size()};
        }
        row.ns[StreamFrameRecord::execution_begin]=stamp();
        if(artifacts.execution(sequence))write_title_execution(session,candidate);
        row.ns[StreamFrameRecord::execution_end]=stamp();
        const bool done=measurement?measurement->complete_frame(StreamMeasurement::Clock::now(),priming):
            stream_frames?frames.size()>=stream_frames:
                frames.size()>=2&&std::chrono::steady_clock::now()>=duration_deadline;
        if(done)atomic_text(root/"native-frame-requests-complete","THP8END1 "+std::to_string(candidate)+" "+
            std::to_string(candidate_close->title_frame.device)+" "+std::to_string(candidate_close->title_frame.present_count)+"\n");
        if(!done){
            if(measurement) {
                const auto requested=StreamMeasurement::Clock::now();
                measurement->begin_frame(requested);request_ns=elapsed_ns(requested);
            }
            remove_capture_inputs(root);atomic_text(root/"native-next-frame",std::to_string(candidate)+"\n");
            next_frame_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(acquire_seconds);++sequence;
        }
        // Arm the next capture after GPU completion and before releasing its
        // producer. Priming releases the original present without a native window.
        row.submission=priming?session.primed_title_submission(candidate):session.presented_title_submission(candidate);
        reply_close(*candidate_close,priming?TitleFrameDisposition::primed:TitleFrameDisposition::presented,row.submission);
        row.ns[StreamFrameRecord::reply_sent]=stamp();
        if(measurement) {
            if(measured_frames.size()>=65536)
                throw Error(ErrorCode::backpressure,"Native measurement compact frame capacity");
            write_stream_frame(root,row);measured_frames.push_back(std::move(row));
        }
        candidate=0;candidate_sequence={};candidate_close.reset();scene.clear();postfx.clear();ui.clear();return done;
    };
    for(;;){const auto deadline=measurement?measurement->frame_deadline():sequence?next_frame_deadline:acquire_deadline;
        auto incoming=receiver.receive_event(std::min(deadline,std::chrono::steady_clock::now()+std::chrono::milliseconds(50)));
        if(!incoming){
            if(candidate && std::filesystem::exists(root/"packets"/("frame-"+std::to_string(candidate)+".json"))) {
                if(render_candidate())break;
                if(std::chrono::steady_clock::now()>=next_candidate_status) {
                    write_candidate_status(candidate,family_counts());
                    next_candidate_status=std::chrono::steady_clock::now()+std::chrono::seconds(1);
                }
            }
            if(std::chrono::steady_clock::now()<deadline)continue;
            std::cerr<<"native coordinator incomplete: frame="<<candidate<<' '<<describe_families(family_counts())<<'\n';
            throw Error(ErrorCode::closed,"Native coordinator fd packet deadline");
        }
        if(const auto* close=std::get_if<TitleFrameClose>(&*incoming)) {
            verify_close_order(*close);
            if(close->frame!=candidate){reply_close(*close,TitleFrameDisposition::not_requested);continue;}
            if(candidate_close)throw Error(ErrorCode::invalid_input,"Duplicate native stream frame close");
            try {candidate_sequence.verify(*close);}
            catch(...) {
                std::cerr<<"native stream close mismatch: frame="<<candidate<<" received_packets="<<candidate_sequence.count
                    <<" expected_packets="<<close->packet_count<<" received_hash="<<candidate_sequence.hash
                    <<" expected_hash="<<close->packet_hash<<'\n';throw;
            }
            candidate_close=*close;
            const auto verified=StreamMeasurement::Clock::now();
            candidate_close_ns=elapsed_ns(verified);
            if(measurement)measurement->close_frame(verified);
            std::ofstream receipt(root/"native-frame-closes.log",std::ios::app);
            receipt<<close->frame<<' '<<close->last_order<<' '<<close->packet_count<<' '<<close->packet_hash<<' '
                <<close->title_frame.device<<' '<<close->title_frame.present_count<<' '<<close->present_caller<<' '
                <<close->present_count_after<<'\n';
            receipt.close();if(!receipt)throw Error(ErrorCode::submit,"Native frame close receipt write");
            std::cout<<"native stream frame close: frame="<<candidate<<" packets="<<close->packet_count
                <<" hash="<<close->packet_hash<<" cpu_present="<<close->title_frame.present_count
                <<" sequence_verified=true\n"<<std::flush;
            const auto closed_frame=candidate;
            if(render_candidate())break;
            if(candidate==closed_frame) {
                // Record why before dropping it: this is the only moment the
                // refused frame's composition is still known, and it survives
                // the clear below for anyone reading the run afterwards.
                const auto counts=family_counts();
                write_candidate_status(closed_frame,counts);
                std::cerr<<"native coordinator rejected: frame="<<closed_frame<<' '
                    <<describe_families(counts)<<'\n'<<std::flush;
                if(measurement)throw Error(ErrorCode::invalid_input,"Native measurement closed frame is incomplete");
                reply_close(*candidate_close,TitleFrameDisposition::incomplete);
                // A rejected close is terminal for this candidate. Keeping
                // it until a later filesystem change could reply twice or
                // pretend the admitted stream had gained a missing phase.
                candidate=0;candidate_sequence={};candidate_close.reset();scene.clear();postfx.clear();ui.clear();
            }
            continue;
        }
        auto packet=std::move(std::get<DrawPacket>(*incoming));const auto frame=packet.frame_id;
        if(candidate && frame>candidate) {
            if(measurement)throw Error(ErrorCode::invalid_input,"Native measurement frame advanced without verified close");
            const auto marked_frame=marked_material_frame();
            const bool substantive_scene=std::any_of(scene.begin(),scene.end(),[](const auto& value) {
                return value.second.abi!=DrawPacket::Abi::authored_color_v1;
            });
            // A closed incomplete candidate cannot acquire another tail.
            // Advance on the very first packet of the next frame, including
            // depth packets emitted before its material marker is written.
            if(candidate_close || (marked_frame>candidate&&frame>=marked_frame)||(!substantive_scene&&postfx.empty())) {
                candidate=frame;ui.clear();missing_ui_grace=std::chrono::steady_clock::time_point::max();
                candidate_first_ns=stamp();
                candidate_sequence={};candidate_close.reset();
                scene.clear();postfx.clear();
            } else {
                if(render_candidate())break;
                // Scene adaptation and memfd publication run on the GPU capture
                // path while UI may arrive from another title producer. A newer
                // UI frame must not evict an incomplete target whose post-FX tail
                // is still being published.
                continue;
            }
        }
        if(!candidate){candidate=frame;candidate_first_ns=stamp();}if(frame!=candidate)continue;
        if(candidate_close)throw Error(ErrorCode::invalid_input,"Native packet after stream frame close");
        candidate_sequence.append(packet);
        if(packet.abi==DrawPacket::Abi::postfx_downsample_v1) {
            admit_frame_packet(postfx,packet);
        } else if(packet.abi==DrawPacket::Abi::retail_ui_v1 ||
                  (packet.abi==DrawPacket::Abi::authored_color_v1 &&
                   std::any_of(scene.begin(),scene.end(),[](const auto& value){return value.second.abi==DrawPacket::Abi::scene_color_v1;}))) {
            admit_frame_packet(ui,packet,true);
        } else admit_frame_packet(scene,packet);
    }
    // Suppression is authorized per callback only after its independently
    // prepared CPU packet (or no-op) matches. Join that completed ledger to
    // the exact frame which this coordinator has already rendered and
    // presented; a later marker frame cannot stand in for this evidence.
    // Ordinary-reference mode instead requires those eligible roles to have
    // executed without suppression, and cannot produce a takeover receipt.
    SuppressionFrameReader suppression_reader;std::optional<SuppressionFrame> suppression_proof;
    const auto completion_deadline=[&](uint32_t seconds) {
        const auto normal=StreamMeasurement::Clock::now()+std::chrono::seconds(seconds);
        return measurement?std::min(normal,measurement->end_time()+std::chrono::seconds(completion_grace_seconds)):normal;
    };
    size_t suppression_verified_frames=0;
    const auto suppression_deadline=completion_deadline(45);
    while(!suppression_proof && std::chrono::steady_clock::now()<suppression_deadline) {
        drain_event(std::min(suppression_deadline,
            std::chrono::steady_clock::now()+std::chrono::milliseconds(50)));
        std::ifstream ledger(root/"suppression-frames.log",std::ios::binary);
        while(auto completed=suppression_reader.next(ledger)) {
            if(measurement) {
                if(suppression_verified_frames>=measured_frames.size())
                    throw Error(ErrorCode::invalid_input,"Unexpected native measurement suppression frame");
                const auto& expected=measured_frames[suppression_verified_frames];
                if(!completed->covered_exact_frame(expected.close.frame,expected.counts[2]!=0) ||
                   completed->last_order!=expected.close.last_order || completed->eligible[0]>expected.counts[0] ||
                   completed->eligible[1]!=expected.counts[1] || completed->eligible[2]!=expected.counts[2])
                    throw Error(ErrorCode::invalid_input,"Native measurement exact-frame suppression mismatch");
                ++suppression_verified_frames;
            }
            if(completed->frame!=frames.back())continue;
            atomic_text(root/"native-suppression-observed-frame.txt",format_suppression_frame(*completed));
            std::cout<<(reference_output?"native completed reference: frame=":"native completed suppression: frame=")<<completed->frame
                <<" presented="<<completed->presented_frame;
            const char* roles[]={"scene","postfx","ui","clear"};
            for(unsigned i=0;i<4;++i)std::cout<<' '<<roles[i]<<'='
                <<completed->suppressed[i]<<'/'<<completed->eligible[i];
            std::cout<<'\n'<<std::flush;
            if(reference_output && !completed->reference_exact_frame(frames.back(),last_presented_last_order,
                                                                      last_presented_packet_counts))
                throw Error(ErrorCode::invalid_input,"Native coordinator incomplete exact-frame reference coverage");
            if(!reference_output && !completed->covered_exact_frame(frames.back(),last_presented_had_ui))
                throw Error(ErrorCode::invalid_input,"Native coordinator incomplete exact-frame suppression coverage");
            suppression_proof=*completed;break;
        }
    }
    if(!suppression_proof)throw Error(ErrorCode::closed,reference_output?
        "Native coordinator completed reference frame deadline":"Native coordinator completed suppression frame deadline");
    const auto suppression_count=suppression_proof->count();
    if(measurement && suppression_verified_frames!=measured_frames.size())
        throw Error(ErrorCode::invalid_input,"Native measurement suppression history incomplete");
    atomic_text(root/"live-stop.json","{\"reason\":\"native coordinator complete\"}\n");
    const auto stop_deadline=completion_deadline(10);
    while(!std::filesystem::exists(root/"native-capture-stopped")&&std::chrono::steady_clock::now()<stop_deadline)
        drain_event(std::min(stop_deadline,std::chrono::steady_clock::now()+std::chrono::milliseconds(100)));
    if(!std::filesystem::exists(root/"native-capture-stopped"))throw Error(ErrorCode::closed,"Native coordinator capture stop deadline");
    if(!proof_path.empty()&&!proof_written)throw Error(ErrorCode::closed,"Native coordinator proof frame was not reached");
    const auto transport_summary=root/"native-packet-transport-summary";
    if(!wait_path(transport_summary,completion_deadline(2)))throw Error(ErrorCode::closed,"Native packet transport summary deadline");
    uint64_t memfd_packets=0,file_fallbacks=0;{std::ifstream in(transport_summary);std::string first,second;in>>first>>second;
        const auto parse=[](const std::string& value,std::string_view prefix){if(!value.starts_with(prefix))throw Error(ErrorCode::invalid_input,"Native packet transport summary key");char* end=nullptr;const auto result=std::strtoull(value.c_str()+prefix.size(),&end,10);if(!end||*end)throw Error(ErrorCode::invalid_input,"Native packet transport summary value");return uint64_t(result);};
        if(!in)throw Error(ErrorCode::invalid_input,"Native packet transport summary");memfd_packets=parse(first,"memfd_packets=");file_fallbacks=parse(second,"file_fallbacks=");if(file_fallbacks)throw Error(ErrorCode::invalid_input,"Native packet file fallback");}
    remove_capture_inputs(root);remove_title_transport_files(root);
#if !defined(_WIN32)
    if(kill(getppid(),0))throw Error(ErrorCode::closed,"Native coordinator title ended");
#endif
    std::string frame_json;for(size_t i=0;i<frames.size();++i){if(i)frame_json+=',';frame_json+=std::to_string(frames[i]);}
    if(measurement) {
        const auto completed=StreamMeasurement::Clock::now();
        if(!measurement->finished() || measured_frames.size()!=frames.size()+1 ||
           measured_frames.size()<3 || completed>measurement->end_time()+std::chrono::seconds(completion_grace_seconds))
            throw Error(ErrorCode::closed,"Native measurement completion grace or frame census");
        uint64_t received=0;for(const auto& row:measured_frames)received+=row.received.count;
        if(received!=memfd_packets)throw Error(ErrorCode::invalid_input,"Native measurement transport census");
        std::ostringstream summary;
        summary<<"{\"schema\":1,\"mode\":\"serialized_native\",\"clock\":\"steady_clock_nanoseconds\",\"run_id\":\""
            <<std::getenv("THPS_NATIVE_CAPTURE_RUN_ID")<<"\",\"stop_reason\":\"duration\",\"duration_ns\":"
            <<uint64_t(stream_seconds)*1000000000ull<<",\"completion_grace_ns\":"<<uint64_t(completion_grace_seconds)*1000000000ull
            <<",\"acquisition_timeout_ns\":"<<uint64_t(acquire_seconds)*1000000000ull
            <<",\"frame_limit\":0,\"sample_frames\":2,\"completed_frames\":"<<measured_frames.size()
            <<",\"presentations\":"<<frames.size()<<",\"measurement_start_ns\":"<<elapsed_ns(measurement->start_time())
            <<",\"measurement_end_ns\":"<<measured_frames.back().ns[StreamFrameRecord::present_end]
            <<",\"measurement_deadline_ns\":"<<elapsed_ns(measurement->end_time())
            <<",\"completion_ns\":"<<elapsed_ns(completed)<<",\"suppression_verified_frames\":"<<suppression_verified_frames<<"}\n";
        atomic_text(root/"native-stream-summary.json",summary.str());
    }
    atomic_text(receipt,"{\n  \"live\": true,\n  \"native_coordinator\": true,\n  \"direct_native_renderer\": true,\n  \"coordinator_renderer_file_hops\": 0,\n  \"title_packet_transport\": \"memfd_scm_rights\",\n  \"memfd_packets\": "+std::to_string(memfd_packets)+",\n  \"packet_file_fallbacks\": 0,\n  \"python_processes\": 0,\n  \"renderer_processes\": 1,\n  \"proof_frame_readback\": "+std::string(proof_written?"true":"false")+",\n  \"proof_frame_index\": "+std::to_string(proof_sequence)+",\n  \"proof_frame\": "+std::to_string(proof_frame)+",\n  \"proof_width\": "+std::to_string(proof_width)+",\n  \"proof_height\": "+std::to_string(proof_height)+",\n  \"proof_rgba_bytes\": "+std::to_string(proof_bytes)+",\n  \"stream_seconds\": "+std::to_string(stream_seconds)+",\n  \"frames\": ["+frame_json+"],\n  \"frame_count\": "+std::to_string(frames.size())+
        ",\n  \"presentations\": "+std::to_string(frames.size())+",\n  \"persistent_renderer_session\": true,\n  \"persistent_swapchain\": true,\n  \"final_readback\": false,\n  \"suppression_completed_frame\": "+std::to_string(suppression_proof->frame)+
        (reference_output?",\n  \"reference_output\": true,\n  \"reference_role_coverage\": true":"")+
        ",\n  \"suppression_role_coverage\": "+std::string(reference_output?"false":"true")+",\n  \"suppression_count\": "+std::to_string(suppression_count)+"\n}\n");
    std::cout<<"native title coordinator-renderer: frames="<<frames.size()<<" submissions="<<session.completed_submissions()
        <<" packet_transport=memfd_scm_rights packet_files_created=0 python_processes=0 renderer_processes=1 suppression_count="<<suppression_count<<" real_vulkan=true\n";return 0;
}
}
static Image render_postfx_chain(const std::filesystem::path& list_path) {
    std::ifstream list(list_path);std::vector<DrawPacket> packets;std::string path;
    while(std::getline(list,path)) if(!path.empty()) packets.push_back(load_draw_capture(path));
    if(!list.eof() || packets.size()<2 || packets.size()>32)
        throw Error(ErrorCode::invalid_input,"Invalid postfx chain list");
    const auto frame=packets.front().frame_id;uint64_t previous_order=0;
    RenderSession session;Image image;
    for(size_t i=0;i<packets.size();++i) {
        auto& packet=packets[i];
        if(packet.abi!=DrawPacket::Abi::postfx_downsample_v1 || packet.frame_id!=frame ||
           packet.draw_id<=previous_order || packet.textures.size()!=1)
            throw Error(ErrorCode::invalid_input,"Postfx chain identity/order/ABI mismatch");
        if(i) {
            auto& texture=packet.textures[0];
            if(texture.format!=TexturePacket::Format::rgba8 || texture.width!=image.width ||
               texture.height!=image.height)
                throw Error(ErrorCode::invalid_input,"Postfx chain target-to-texture shape mismatch");
        }
        image=session.render_postfx_stage(packet,i!=0,i+1==packets.size());previous_order=packet.draw_id;
        std::cout<<"native postfx stage: order="<<packet.draw_id<<" width="<<image.width<<" height="<<image.height
            <<" submission="<<session.completed_submissions()<<"\n"<<std::flush;
    }
    std::cout<<"native postfx chain: frame="<<frame<<" draws="<<packets.size()
        <<" submissions="<<session.completed_submissions()<<" real_vulkan=true gpu_resident_links="<<(packets.size()-1)
        <<" host_readbacks=1"
        <<"\n";
    return image;
}
static Image render_postfx_compose(const std::filesystem::path& list_path) {
    std::ifstream list(list_path);std::vector<DrawPacket> packets;std::string path;
    while(std::getline(list,path)) if(!path.empty()) packets.push_back(load_draw_capture(path));
    if(!list.eof() || packets.size()!=3 || packets[0].draw_id!=180 || packets[1].draw_id!=181 || packets[2].draw_id!=182)
        throw Error(ErrorCode::invalid_input,"Invalid postfx compose list");
    const auto frame=packets.front().frame_id;RenderSession session;Image image;
    for(size_t i=0;i<packets.size();++i) {
        auto& packet=packets[i];
        if(packet.frame_id!=frame || packet.width!=260 || packet.height!=146 || packet.pixel_constants.size()!=1)
            throw Error(ErrorCode::invalid_input,"Postfx compose identity/shape mismatch");
        if(i) {packet.initial_color.clear();packet.initial_depth.clear();}
        image=session.render_postfx_stage(packet,false,i+1==packets.size(),i!=0);
        std::cout<<"native postfx compose stage: order="<<packet.draw_id
            <<" submission="<<session.completed_submissions()<<"\n"<<std::flush;
    }
    std::cout<<"native postfx compose: frame="<<frame
        <<" draws=3 submissions=3 real_vulkan=true gpu_resident_target=true host_readbacks=1\n";
    return image;
}
static Image replay_session(const DrawPacket& packet) {
    RenderSession session;
    // A competing interface would overwrite Plume's process-global dispatch.
    bool exclusive=false;
    try {RenderSession competing;} catch(const Error& e) {exclusive=e.code==ErrorCode::unsupported;}
    if(!exclusive) throw Error(ErrorCode::creation,"Session dispatch ownership failed");
    auto first=session.render_pass(std::span(&packet,1));
    auto invalid=packet;invalid.indices.front()=UINT32_MAX;
    bool rejected=false;
    try {session.render_pass(std::span(&invalid,1));}
    catch(const Error& e) {rejected=e.code==ErrorCode::invalid_input;}
    if(!rejected || session.completed_submissions()!=1)
        throw Error(ErrorCode::submit,"Invalid pass changed session progress");
    auto second=session.render_pass(std::span(&packet,1));
    if(first.rgba!=second.rgba || first.sample_rgba!=second.sample_rgba ||
       first.depth.size()!=second.depth.size() ||
       std::memcmp(first.depth.data(),second.depth.data(),first.depth.size()*sizeof(float)))
        throw Error(ErrorCode::readback,"Persistent session replay differs");
    if(session.completed_submissions()!=2) throw Error(ErrorCode::submit,"Wrong session submission count");
    auto check_continuation=[&](const DrawPacket& input,const Image& before) {
        auto continuation=input;
        continuation.draw_id=input.draw_id+1;
        continuation.initial_color.clear();continuation.initial_depth.clear();
        continuation.depth_test=false;continuation.depth_write=false;continuation.blend=false;
        for(size_t offset=16;offset<continuation.vertices.size();offset+=continuation.stride) {
            uint32_t color;std::memcpy(&color,continuation.vertices.data()+offset,4);
            color^=0x003f3f3f;std::memcpy(continuation.vertices.data()+offset,&color,4);
        }
        for(unsigned fault=0;fault<3;++fault) {
            auto bad=continuation;
            if(fault==0) bad.frame_id++;
            if(fault==1) bad.draw_id=input.draw_id;
            if(fault==2) bad.initial_color={0,0,0,0};
            bool rejected=false;
            try {session.render_pass(std::span(&bad,1),true);}
            catch(const Error& e) {rejected=e.code==ErrorCode::invalid_input;}
            if(!rejected) throw Error(ErrorCode::invalid_input,"Invalid continuation accepted");
        }
        auto split=session.render_pass(std::span(&continuation,1),true);
        std::array<DrawPacket,2> combined={input,continuation};
        auto together=session.render_pass(combined);
        if(split.rgba!=together.rgba || split.sample_rgba!=together.sample_rgba ||
           split.depth.size()!=together.depth.size() ||
           std::memcmp(split.depth.data(),together.depth.data(),split.depth.size()*sizeof(float)) ||
           split.rgba==before.rgba)
            throw Error(ErrorCode::readback,"GPU attachment continuation differs from combined pass or is vacuous");
    };
    check_continuation(packet,second);
    // Exercise target replacement from captured 2x to authored 1x on this device.
    auto single=packet;single.samples=1;
    single.initial_color.resize(size_t(packet.width)*packet.height*4);
    single.initial_depth.resize(size_t(packet.width)*packet.height);
    for(size_t i=0;i<single.initial_depth.size();++i) {
        std::memcpy(single.initial_color.data()+i*4,packet.initial_color.data()+i*packet.samples*4,4);
        single.initial_depth[i]=packet.initial_depth[i*packet.samples];
    }
    auto single_before=session.render_pass(std::span(&single,1));
    check_continuation(single,single_before);
    if(session.completed_submissions()!=7) throw Error(ErrorCode::submit,"Wrong continuation submission count");
    std::cout<<"persistent session: completed=7 repeat_exact=true invalid_pass_rejected=true exclusive=true continuation_exact=true continuation_changed=true samples_1_and_2=true\n";
    return second;
}
static Image replay_queue(const DrawPacket& packet) {
    if(packet.frame_id==UINT64_MAX || packet.draw_id>UINT64_MAX-2)
        throw Error(ErrorCode::invalid_input,"Queue fixture identity overflow");
    OwnedPassQueue queue(3);
    auto continuation=packet;
    continuation.draw_id++;
    continuation.initial_color.clear();continuation.initial_depth.clear();
    continuation.depth_test=false;continuation.depth_write=false;continuation.blend=false;
    for(size_t offset=16;offset<continuation.vertices.size();offset+=continuation.stride) {
        uint32_t color;std::memcpy(&color,continuation.vertices.data()+offset,4);
        color^=0x003f3f3f;std::memcpy(continuation.vertices.data()+offset,&color,4);
    }
    std::vector<DrawPacket> first{packet},next{continuation},repeat{packet};
    repeat[0].frame_id++;
    queue.enqueue(first);queue.enqueue(next,true);queue.enqueue(repeat);
    auto blocked=std::vector<DrawPacket>{packet};blocked[0].frame_id+=1;blocked[0].draw_id+=2;
    bool rejected=false;
    try {queue.enqueue(blocked);} catch(const Error& e) {rejected=e.code==ErrorCode::backpressure;}
    if(!rejected || blocked.empty() || !first.empty() || !next.empty() || !repeat.empty())
        throw Error(ErrorCode::invalid_input,"Queue ownership/backpressure failed");
    queue.close();
    // Native interface, device, queue and teardown stay on this render thread.
    auto worker=std::async(std::launch::async,[&] {
        RenderSession session;
        auto before=queue.render_next(session);
        auto split=queue.render_next(session);
        std::array<DrawPacket,2> combined={packet,continuation};
        auto together=session.render_pass(combined);
        auto exact=[](const Image& a,const Image& b) {
            return a.rgba==b.rgba && a.sample_rgba==b.sample_rgba && a.depth.size()==b.depth.size() &&
                !std::memcmp(a.depth.data(),b.depth.data(),a.depth.size()*sizeof(float));
        };
        if(!before || !split || !exact(*split,together) || split->rgba==before->rgba)
            throw Error(ErrorCode::readback,"Queued continuation differs or is vacuous");
        auto repeated=queue.render_next(session);
        if(!repeated || !exact(*before,*repeated) || queue.render_next(session) ||
           queue.status().completed!=3 || queue.status().bytes || session.completed_submissions()!=4 || session.target_generations()!=1)
            throw Error(ErrorCode::readback,"Queued repeat/retirement failed");
        return std::move(*repeated);
    });
    auto result=worker.get();
    std::cout<<"owned queue: completed=3 gpu_submissions=4 render_thread=true target_generations=1 backpressure=true repeat_exact=true continuation_exact=true continuation_changed=true drained=true\n";
    return result;
}
static Image replay_clear(const DrawPacket& packet) {
    RenderSession session;
    for(uint32_t count:{1u,2u}) {
        auto snapshot=packet;snapshot.samples=count;
        const size_t samples=size_t(snapshot.width)*snapshot.height*count;
        snapshot.initial_color.resize(samples*4);snapshot.initial_depth.assign(samples,0.75f);
        const std::array<uint8_t,4> color={17,31,127,255};
        for(size_t i=0;i<samples;++i) std::memcpy(snapshot.initial_color.data()+i*4,color.data(),4);
        auto expected=session.render_pass(std::span(&snapshot,1));
        auto uninitialized=snapshot;uninitialized.stencil_equal=0;
        const auto completed=session.completed_submissions();bool rejected=false;
        try {session.render_pass(std::span(&uninitialized,1));}
        catch(const Error& e) {rejected=e.code==ErrorCode::invalid_input;}
        if(!rejected || session.completed_submissions()!=completed)
            throw Error(ErrorCode::readback,"Uninitialized stencil test was not rejected before submission");
        auto clear=snapshot;clear.initial_color.clear();clear.initial_depth.clear();
        clear.initial_clear=DrawPacket::AttachmentClear{color,0.75f};
        auto actual=session.render_pass(std::span(&clear,1));
        if(actual.rgba!=expected.rgba || actual.sample_rgba!=expected.sample_rgba ||
           actual.depth.size()!=expected.depth.size() || std::memcmp(actual.depth.data(),expected.depth.data(),actual.depth.size()*4))
            throw Error(ErrorCode::readback,"Native clear differs from explicit snapshot initialization");
        const auto& colors=count==1?actual.rgba:actual.sample_rgba;
        size_t changed=0,untouched=0;
        for(size_t i=0;i<samples;++i) {
            if(std::memcmp(colors.data()+i*4,color.data(),4)) ++changed;
            else if(actual.depth[i]==0.75f) ++untouched;
        }
        if(!changed || !untouched) throw Error(ErrorCode::readback,"Native clear/draw comparison is vacuous");
        // Prove stencil clear values through both passing and failing draws.
        clear.initial_clear->stencil=173;clear.stencil_equal=172;
        auto blocked=session.render_pass(std::span(&clear,1));
        const auto& blocked_colors=count==1?blocked.rgba:blocked.sample_rgba;
        for(size_t i=0;i<samples;++i)
            if(std::memcmp(blocked_colors.data()+i*4,color.data(),4) || blocked.depth[i]!=0.75f)
                throw Error(ErrorCode::readback,"Mismatching cleared stencil did not reject the draw");
        clear.stencil_equal=173;
        auto allowed=session.render_pass(std::span(&clear,1));
        if(allowed.rgba!=actual.rgba || allowed.sample_rgba!=actual.sample_rgba ||
           std::memcmp(allowed.depth.data(),actual.depth.data(),samples*4))
            throw Error(ErrorCode::readback,"Matching cleared stencil changed the draw");
        auto next=clear;next.initial_clear.reset();next.stencil_equal.reset();++next.draw_id;
        next.depth_test=false;next.depth_write=false;next.blend=false;
        for(size_t offset=16;offset<next.vertices.size();offset+=next.stride) {
            uint32_t packed;std::memcpy(&packed,next.vertices.data()+offset,4);
            packed^=0x003f3f3f;std::memcpy(next.vertices.data()+offset,&packed,4);
        }
        auto continued=session.render_pass(std::span(&next,1),true);
        const std::array<DrawPacket,2> combined={snapshot,next};
        auto together=session.render_pass(combined);
        if(continued.rgba!=together.rgba || continued.sample_rgba!=together.sample_rgba ||
           continued.depth.size()!=together.depth.size() || std::memcmp(continued.depth.data(),together.depth.data(),continued.depth.size()*4) ||
           continued.rgba==actual.rgba)
            throw Error(ErrorCode::readback,"Continuation after native clear differs or is vacuous");
    }
    auto original=session.render_pass(std::span(&packet,1));
    std::cout<<"native GPU clear: samples_1_and_2=true snapshot_exact=true color_and_depth=true no_initial_upload=true draw_changed=true untouched_clear=true stencil_pass_and_fail=true uninitialized_stencil_rejected=true continuation_exact=true continuation_changed=true\n";
    return original;
}
static std::vector<DrawPacket> load_live_pass(const char* input,const char* initial,bool full_pass,bool clear_pass) {
    std::vector<DrawPacket> draws;
    if(full_pass) {
        std::ifstream list(input);std::string name;uint64_t bytes=0;
        if(!list) throw Error(ErrorCode::invalid_input,"Live pass list missing");
        while(std::getline(list,name)) {
            if(draws.size()>=512 || name.empty() || std::filesystem::path(name).filename()!=name)
                throw Error(ErrorCode::invalid_input,"Live pass list bounds/path");
            const auto path=std::filesystem::path(input).parent_path()/name;
            const auto size=std::filesystem::file_size(path);
            if(size>256*1024*1024-bytes) throw Error(ErrorCode::invalid_input,"Live pass byte budget");
            bytes+=size;draws.push_back(load_title_packet(path));
        }
    } else draws.push_back(load_title_packet(input));
    if(draws.empty()) throw Error(ErrorCode::invalid_input,"Live pass is empty");
    auto& packet=draws.front();
    const size_t samples=size_t(packet.width)*packet.height*packet.samples;
    if(clear_pass) {
        bind_title_clear(packet,load_title_clear(initial));
    } else if(initial) {
    std::ifstream file(initial,std::ios::binary|std::ios::ate);
    if(!file || file.tellg()!=std::streamoff(samples*8)) throw Error(ErrorCode::invalid_input,"Live initial attachment size");
    file.seekg(0);packet.initial_color.resize(samples*4);packet.initial_depth.resize(samples);
    for(size_t i=0;i<samples;++i) {
        file.read(reinterpret_cast<char*>(packet.initial_color.data()+i*4),4);
        file.read(reinterpret_cast<char*>(&packet.initial_depth[i]),4);
    }
    if(!file) throw Error(ErrorCode::invalid_input,"Live initial attachment read");
    }
    return draws;
}
static Image render_live_stream(const char* directory) {
    const auto root=std::filesystem::path(directory);
    auto draws=load_live_pass((root/"selected.list").c_str(),(root/"selected.ntc").c_str(),true,true);
    const auto first_frame=draws.front().frame_id;
    uint64_t last_frame=first_frame;
    uint32_t frame_count=2;
    if(const char* value=std::getenv("THPS_NATIVE_STREAM_FRAMES");value && *value) {
        char* end=nullptr;const auto parsed=std::strtoul(value,&end,10);
        if(!end || *end || parsed<2 || parsed>64) throw Error(ErrorCode::invalid_input,"Live stream frame count bounds");
        frame_count=uint32_t(parsed);
    }
    RenderSession session;
    auto result=session.render_pass(draws);
    WindowPresenter presenter(session);
    presenter.present();
    for(uint32_t sequence=1;sequence<frame_count;++sequence) {
        const auto stem="stream-"+std::to_string(sequence);
        const auto ready=root/(stem+".ready");
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
        while(!std::filesystem::exists(ready) && std::chrono::steady_clock::now()<deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if(!std::filesystem::exists(ready)) throw Error(ErrorCode::closed,"Live stream next-frame deadline");
        const auto clear_path=root/(stem+".ntc");
        const bool has_clear=std::filesystem::exists(clear_path);
        auto next=has_clear?load_live_pass((root/(stem+".list")).c_str(),clear_path.c_str(),true,true):
            load_live_pass((root/(stem+".list")).c_str(),nullptr,true,false);
        if(next.front().frame_id<=last_frame) throw Error(ErrorCode::invalid_input,"Live stream frame identity did not advance");
        last_frame=next.front().frame_id;
        result=session.render_pass(next,!has_clear);
        presenter.present();
        auto pending=root/(stem+".consumed.pending");
        {std::ofstream out(pending,std::ios::trunc);out<<last_frame<<'\n';if(!out) throw Error(ErrorCode::submit,"Live stream retirement write");}
        std::filesystem::rename(pending,root/(stem+".consumed"));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    std::cout<<"live native stream: first_frame="<<first_frame<<" last_frame="<<last_frame
        <<" submissions="<<session.completed_submissions()<<" max_outstanding=1 persistent_session=true persistent_swapchain=true\n";
    return result;
}
static Image render_live_packet(const char* input,const char* initial,bool full_pass=false,bool clear_pass=false,bool legacy_capture=false) {
    std::vector<DrawPacket> draws;
    if(legacy_capture) {
        draws.push_back(load_draw_capture(input));auto& packet=draws.front();
        const size_t samples=size_t(packet.width)*packet.height*packet.samples;
        std::ifstream file(initial,std::ios::binary|std::ios::ate);
        if(!file || file.tellg()!=std::streamoff(samples*8))throw Error(ErrorCode::invalid_input,"Live initial attachment size");
        file.seekg(0);packet.initial_color.resize(samples*4);packet.initial_depth.resize(samples);
        for(size_t i=0;i<samples;++i){file.read(reinterpret_cast<char*>(packet.initial_color.data()+i*4),4);
            file.read(reinterpret_cast<char*>(&packet.initial_depth[i]),4);}
        if(!file)throw Error(ErrorCode::invalid_input,"Live initial attachment read");
    } else draws=load_live_pass(input,initial,full_pass,clear_pass);
    auto& packet=draws.front();
    const size_t samples=size_t(packet.width)*packet.height*packet.samples;
    std::vector<uint8_t> initial_color(samples*4);
    if(packet.initial_clear)
        for(size_t i=0;i<samples;++i) std::memcpy(initial_color.data()+i*4,packet.initial_clear->color.data(),4);
    else initial_color=packet.initial_color;
    const auto frame=packet.frame_id,serial=packet.draw_id,generation=packet.resource_generation;
    const auto draw_count=draws.size();
    OwnedPassQueue queue(1);
    queue.enqueue(draws);queue.close();
    RenderSession session;auto result=queue.render_next(session);
    if(!result || queue.status().completed!=1 || session.completed_submissions()!=1)
        throw Error(ErrorCode::submit,"Live native queue completion missing");
    const auto& colors=result->samples>1?result->sample_rgba:result->rgba;
    size_t changed=0;for(size_t i=0;i<samples;++i) changed+=bool(std::memcmp(colors.data()+i*4,initial_color.data()+i*4,4));
    std::cout<<"live native Vulkan: frame="<<frame<<" serial="<<serial<<" generation="<<generation
        <<" completed=1 draws="<<draw_count<<" changed_color_samples="<<changed<<" owned_title_packet=true title_clear="<<clear_pass<<"\n";
    if(!changed) throw Error(ErrorCode::readback,"Live native draw had no color effect");
    if(std::getenv("THPS_NATIVE_PRESENT")) {
        session.present_window();
    }
    return std::move(*result);
}
static Image render_postfx_initial(const char* input,const char* initial) {
    auto packet=load_draw_capture(input);
    const size_t pixels=size_t(packet.width)*packet.height;
    std::ifstream file(initial,std::ios::binary|std::ios::ate);
    if(!file || file.tellg()!=std::streamoff(pixels*8))
        throw Error(ErrorCode::invalid_input,"Postfx initial attachment size");
    file.seekg(0);packet.initial_color.resize(pixels*4);packet.initial_depth.resize(pixels);
    for(size_t i=0;i<pixels;++i) {
        file.read(reinterpret_cast<char*>(packet.initial_color.data()+i*4),4);
        file.read(reinterpret_cast<char*>(&packet.initial_depth[i]),4);
    }
    if(!file) throw Error(ErrorCode::invalid_input,"Postfx initial attachment read");
    RenderSession session;auto image=session.render_postfx_stage(packet,false,true);
    std::cout<<"native postfx initial: order="<<packet.draw_id<<" submissions=1 real_vulkan=true\n";
    return image;
}
static Image render_postfx_finish(const char* cutoff_path,const char* final_path,const char* initial) {
    auto cutoff=load_draw_capture(cutoff_path);auto final=load_draw_capture(final_path);
    const size_t pixels=size_t(cutoff.width)*cutoff.height;
    std::ifstream file(initial,std::ios::binary|std::ios::ate);
    if(!file || file.tellg()!=std::streamoff(pixels*8))
        throw Error(ErrorCode::invalid_input,"Postfx finish initial attachment size");
    file.seekg(0);cutoff.initial_color.resize(pixels*4);cutoff.initial_depth.resize(pixels);
    for(size_t i=0;i<pixels;++i) {
        file.read(reinterpret_cast<char*>(cutoff.initial_color.data()+i*4),4);
        file.read(reinterpret_cast<char*>(&cutoff.initial_depth[i]),4);
    }
    if(!file || cutoff.draw_id!=184 || final.draw_id!=186 || cutoff.frame_id!=final.frame_id)
        throw Error(ErrorCode::invalid_input,"Postfx finish identity/input mismatch");
    RenderSession session;session.render_postfx_stage(cutoff,false,false);
    auto image=session.render_postfx_stage(final,true,true);
    std::cout<<"native postfx finish: frame="<<cutoff.frame_id
        <<" draws=2 submissions=2 gpu_resident_links=1 host_readbacks=1 real_vulkan=true\n";
    return image;
}
static Image render_postfx_graph(const char* list_path,const char* initial,
                                  RenderSession* existing,uint64_t scene_source,
                                  bool final_readback,bool retain_final) {
    std::ifstream list(list_path);std::vector<DrawPacket> packets;std::string path;
    while(std::getline(list,path)) if(!path.empty()) packets.push_back(load_draw_capture(path));
    constexpr uint64_t orders[]={156,158,160,162,164,166,168,170,172,174,176,178,180,181,182,184,186};
    if(!list.eof() || packets.size()!=std::size(orders))
        throw Error(ErrorCode::invalid_input,"Invalid postfx graph list");
    const auto frame=packets.front().frame_id;
    for(size_t i=0;i<packets.size();++i)
        if(packets[i].draw_id!=orders[i] || packets[i].frame_id!=frame)
            throw Error(ErrorCode::invalid_input,"Postfx graph identity/order mismatch");
    if(!scene_source) {
        const size_t pixels=size_t(packets[15].width)*packets[15].height;
        std::ifstream file(initial,std::ios::binary|std::ios::ate);
        if(!file || file.tellg()!=std::streamoff(pixels*8))
            throw Error(ErrorCode::invalid_input,"Postfx graph initial attachment size");
        file.seekg(0);packets[15].initial_color.resize(pixels*4);packets[15].initial_depth.resize(pixels);
        for(size_t i=0;i<pixels;++i) {
            file.read(reinterpret_cast<char*>(packets[15].initial_color.data()+i*4),4);
            file.read(reinterpret_cast<char*>(&packets[15].initial_depth[i]),4);
        }
        if(!file) throw Error(ErrorCode::invalid_input,"Postfx graph initial attachment read");
    }
    return render_postfx_graph_packets(std::move(packets),existing,scene_source,
                                       final_readback,retain_final);
}
static Image render_postfx_graph_packets(std::vector<DrawPacket> packets,
                                         RenderSession* existing,uint64_t scene_source,
                                         bool final_readback,bool retain_final) {
    if(packets.size()!=22 && packets.size()!=17 && packets.size()!=15)
        throw Error(ErrorCode::invalid_input,"Invalid postfx graph packet count");
    const auto frame=packets.front().frame_id;
    for(size_t i=0;i<packets.size();++i)
        if((i && packets[i].draw_id<=packets[i-1].draw_id) || packets[i].frame_id!=frame)
            throw Error(ErrorCode::invalid_input,"Postfx graph identity/order mismatch");
    const bool cpu_sources=packets.front().postfx_source_draws.has_value();
    for(const auto& p:packets)if(p.postfx_source_draws.has_value()!=cpu_sources)
        throw Error(ErrorCode::invalid_input,"Mixed postfx source provenance");
    std::vector<DrawPacket> exposure_prefix;
    if(packets.size()==22) {
        if(!cpu_sources)throw Error(ErrorCode::invalid_input,"Exposure prefix requires CPU source identities");
        constexpr uint32_t shapes[][4]={{1040,584,260,146},{260,146,65,36},
            {65,36,32,32},{32,32,8,8},{8,8,2,2}};
        for(size_t i=0;i<5;++i) {
            const auto& p=packets[i];const auto& shape=shapes[i];
            if(p.pixel_shader.source_hash!=0xFE4C9B95A407AD0Aull ||
               p.textures.size()!=1 || p.textures[0].width!=shape[0] || p.textures[0].height!=shape[1] ||
               p.width!=shape[2] || p.height!=shape[3] || p.pixel_constants.size()!=1 ||
               (!i && (*p.postfx_source_draws)[0]))
                throw Error(ErrorCode::invalid_input,"Exposure prefix shape/source mismatch");
            title_postfx_source_key(packets[i+1],0,p.draw_id);
        }
        if(packets[5].pixel_shader.source_hash!=0xB483156AEF85FDEAull)
            throw Error(ErrorCode::invalid_input,"Exposure prefix consumer mismatch");
        for(size_t i=0;i<5;++i)exposure_prefix.push_back(std::move(packets[i]));
        packets.erase(packets.begin(),packets.begin()+5);
    }
    const auto source=[&](size_t consumer,size_t producer,size_t slot=0) {
        return title_postfx_source_key(packets.at(consumer),slot,packets.at(producer).draw_id);
    };
    if(cpu_sources) {
        const size_t offset=packets.size()==17?1:0;
        for(size_t i=1;i<=10;++i)source(i+offset,i-1+offset);
        source(11+offset,10+offset);
        source(12+offset,packets.size()==17?6:10);
        if(packets.size()==17){source(14,11);source(15,14);source(15,0,1);source(16,15);}
        else {source(13,12);source(14,13);}
    }
    std::unique_ptr<RenderSession> owned_session;
    if(!existing) owned_session=std::make_unique<RenderSession>();
    auto& session=existing?*existing:*owned_session;Image image;
    const bool diagnostics=std::getenv("THPS_NATIVE_POSTFX_STAGE_DIAGNOSTICS")!=nullptr;
    const auto readback=[&](size_t index,bool requested=false) {return requested || diagnostics;};
    const auto diagnose=[&](size_t index,const Image& result) {
        if(!diagnostics) return;
        std::array<uint8_t,3> low{255,255,255},high{};std::array<uint64_t,3> sum{};
        for(size_t pixel=0;pixel+3<result.rgba.size();pixel+=4) for(size_t channel=0;channel<3;++channel) {
            low[channel]=std::min(low[channel],result.rgba[pixel+channel]);
            high[channel]=std::max(high[channel],result.rgba[pixel+channel]);sum[channel]+=result.rgba[pixel+channel];
        }
        const auto count=result.rgba.size()/4;
        std::cout<<"native postfx stage: index="<<index<<" order="<<packets[index].draw_id
            <<" rgb_min="<<uint32_t(low[0])<<','<<uint32_t(low[1])<<','<<uint32_t(low[2])
            <<" rgb_max="<<uint32_t(high[0])<<','<<uint32_t(high[1])<<','<<uint32_t(high[2])
            <<" rgb_mean="<<(count?sum[0]/count:0)<<','<<(count?sum[1]/count:0)<<','<<(count?sum[2]/count:0)<<'\n';
    };
    if(packets.size()==15) {
        constexpr auto cutoff_hash=0x1B890C65197D3C74ull;
        const bool gameplay_graph=packets[13].pixel_shader.source_hash==cutoff_hash;
        image=scene_source?session.render_postfx_stage_from_two(packets[0],scene_source,scene_source+1,readback(0))
                          :session.render_postfx_stage(packets[0],false,readback(0));diagnose(0,image);
        session.retain_postfx_target(packets[0].draw_id);
        image=scene_source?session.render_postfx_stage_from(packets[1],packets[0].draw_id,readback(1))
                          :session.render_postfx_stage(packets[1],true,readback(1));diagnose(1,image);
        for(size_t i=2;i<6;++i) {image=session.render_postfx_stage(packets[i],true,readback(i));diagnose(i,image);}
        session.retain_postfx_target(packets[5].draw_id);
        for(size_t i=6;i<11;++i) {
            image=i==6 && cpu_sources?session.render_postfx_stage_from(packets[i],source(i,5),readback(i))
                :session.render_postfx_stage(packets[i],i!=6,readback(i));diagnose(i,image);
        }
        session.retain_postfx_target(packets[10].draw_id);
        image=session.render_postfx_stage_from(packets[11],packets[10].draw_id,readback(11));diagnose(11,image);
        packets[12].initial_color.clear();packets[12].initial_depth.clear();
        image=session.render_postfx_stage_from(packets[12],packets[10].draw_id,readback(12),true);diagnose(12,image);
        if(scene_source && gameplay_graph) {
            session.retain_postfx_target(packets[12].draw_id);
            packets[13].initial_color.clear();packets[13].initial_depth.clear();
            image=session.render_postfx_stage_from_on(packets[13],packets[12].draw_id,scene_source,readback(13));
        } else if(scene_source) {
            session.retain_postfx_target(packets[12].draw_id);
            packets[13].initial_color.clear();packets[13].initial_depth.clear();
            image=session.render_postfx_stage_from_two_on(packets[13],packets[12].draw_id,
                packets[0].draw_id,scene_source,readback(13));
        } else image=session.render_postfx_stage(packets[13],true,readback(13));
        diagnose(13,image);
        session.retain_postfx_target(packets[13].draw_id);
        image=session.render_postfx_stage_from(packets[14],packets[13].draw_id,readback(14,final_readback));diagnose(14,image);
        if(retain_final) session.retain_postfx_target(packets[14].draw_id);
        std::cout<<"native postfx graph: frame="<<frame<<" draws=15 submissions="<<session.completed_submissions()
            <<" retained_targets="<<(scene_source?8:7)<<" gpu_resident_texture_links="<<(scene_source?15:13)+cpu_sources
            <<" captured_texture_links="<<(scene_source?1:3)-cpu_sources+(gameplay_graph?1:0)
            <<" host_readbacks="<<(final_readback?1:0)<<" real_vulkan=true\n";
        return image;
    }
    for(size_t i=0;i<exposure_prefix.size();++i) {
        const auto& p=exposure_prefix[i];
        image=!i && scene_source?session.render_postfx_stage_from(p,scene_source,false)
            :session.render_postfx_stage(p,i!=0,false);
    }
    if(!exposure_prefix.empty())session.retain_postfx_target(exposure_prefix.back().draw_id);
    bool native_exposure_history=false;
    if(packets[0].exposure_history) {
        auto result=session.render_exposure_stage(packets[0],exposure_prefix.empty()?0:
            title_postfx_source_key(packets[0],0,exposure_prefix.back().draw_id),readback(0));
        image=std::move(result.image);native_exposure_history=result.native_history;
        std::cout<<"native exposure history: frame="<<frame<<" order="<<packets[0].draw_id
            <<" input="<<(result.native_history?"native":result.priming?"authored_priming_seed":result.discontinuity_seed?"captured_discontinuity_seed":"captured_first_seed")
            <<" gpu_resident="<<(result.native_history?"true":"false")<<'\n';
    } else {
        image=exposure_prefix.empty()?session.render_postfx_stage(packets[0],false,readback(0))
            :session.render_postfx_stage_from(packets[0],title_postfx_source_key(packets[0],0,exposure_prefix.back().draw_id),readback(0));
        session.retain_postfx_target(packets[0].draw_id);
    }
    diagnose(0,image);
    image=scene_source?session.render_postfx_stage_from_two(packets[1],scene_source,scene_source+1,readback(1))
                      :session.render_postfx_stage(packets[1],false,readback(1));diagnose(1,image);
    if(scene_source) session.retain_postfx_target(packets[1].draw_id);
    image=scene_source?session.render_postfx_stage_from(packets[2],packets[1].draw_id,readback(2))
                      :session.render_postfx_stage(packets[2],true,readback(2));diagnose(2,image);
    for(size_t i=3;i<7;++i) {image=session.render_postfx_stage(packets[i],true,readback(i));diagnose(i,image);}
    session.retain_postfx_target(packets[6].draw_id);
    for(size_t i=7;i<12;++i) {
        image=i==7 && cpu_sources?session.render_postfx_stage_from(packets[i],source(i,6),readback(i))
            :session.render_postfx_stage(packets[i],i!=7,readback(i));diagnose(i,image);
    }
    if(cpu_sources)std::cout<<"native CPU postfx source: frame="<<frame<<" consumer="<<packets[7].draw_id
        <<" producer="<<source(7,6)<<" gpu_resident=true host_upload=false\n";
    session.retain_postfx_target(packets[11].draw_id);
    image=session.render_postfx_stage_from(packets[12],packets[11].draw_id,readback(12));diagnose(12,image);
    packets[13].initial_color.clear();packets[13].initial_depth.clear();
    image=session.render_postfx_stage_from(packets[13],packets[6].draw_id,readback(13),true);diagnose(13,image);
    packets[14].initial_color.clear();packets[14].initial_depth.clear();
    image=session.render_postfx_stage_from(packets[14],packets[11].draw_id,readback(14),true);diagnose(14,image);
    session.retain_postfx_target(packets[14].draw_id);
    if(scene_source) {
        packets[15].initial_color.clear();packets[15].initial_depth.clear();
        image=session.render_postfx_stage_from_two_on(packets[15],packets[14].draw_id,
            packets[0].draw_id,scene_source,readback(15));
    } else image=session.render_postfx_stage_from_two(packets[15],packets[14].draw_id,packets[0].draw_id,readback(15));
    diagnose(15,image);
    image=session.render_postfx_stage(packets[16],true,readback(16,final_readback));diagnose(16,image);
    if(retain_final) session.retain_postfx_target(packets[16].draw_id);
    std::cout<<"native postfx graph: frame="<<frame<<" draws="<<17+exposure_prefix.size()<<" submissions="<<session.completed_submissions()
        <<" retained_targets="<<(scene_source?7:4)+!exposure_prefix.empty()
        <<" gpu_resident_texture_links="<<(scene_source?17:15)+cpu_sources+(exposure_prefix.empty()?0:scene_source?6:5)+native_exposure_history
        <<" captured_texture_links="<<(scene_source?3:5)-cpu_sources-(!exposure_prefix.empty() && scene_source)-native_exposure_history
        <<" host_readbacks="<<(final_readback?1:0)<<" real_vulkan=true\n";
    return image;
}
static void apply_ndc_position_control(PreparedTitleFrame& frame) {
    // Offline-only control for the guest vertex translator's NDC tail.
    // Archived material positions predate that tail for most VS families.
    const char* selected=std::getenv("THPS_NATIVE_REPLAY_NDC_VS");
    if(!selected)return;
    char* end=nullptr;
    const bool all=std::string_view(selected)=="all";
    const auto hash=all?0ull:std::strtoull(selected,&end,16);
    if(!all&&(!hash||end==selected||*end))throw Error(ErrorCode::invalid_input,"NDC control vertex hash");
    size_t shifted=0;
    for(auto& packet:frame.scene) {
        const bool material=packet.abi==DrawPacket::Abi::scene_material_v1&&
            (all?packet.vertex_shader.source_hash!=0xA6C61FE21ED264EEull:packet.vertex_shader.source_hash==hash);
        const bool textured=!all&&packet.abi==DrawPacket::Abi::scene_textured_v1&&
            packet.vertex_shader.source_hash==0xDE49B6743186CEB8ull&&packet.vertex_shader.source_hash==hash;
        if(!material&&!textured)continue;
        if(packet.stride<16||packet.vertices.size()%packet.stride||!packet.width||!packet.height)
            throw Error(ErrorCode::invalid_input,"NDC control material vertices");
        for(size_t offset=0;offset<packet.vertices.size();offset+=packet.stride) {
            std::array<float,4> position{};
            std::memcpy(position.data(),packet.vertices.data()+offset,sizeof(position));
            position[0]+=position[3]/float(packet.width);
            position[1]-=position[3]/float(packet.height);
            std::memcpy(packet.vertices.data()+offset,position.data(),sizeof(position));
        }
        ++shifted;
    }
    if(!shifted)throw Error(ErrorCode::invalid_input,"NDC control vertex family absent");
    std::cout<<"native archive NDC position control: hash="<<std::hex<<hash<<std::dec
             <<" draws="<<shifted<<'\n';
}
int thps::native_renderer::native_replay_main(int argc,char** argv) {
    if(argc==7 && std::string_view(argv[1])=="--replay-fog-inputs") {
        try {replay_fog_inputs(argv[2],argv[3],argv[4],argv[5],argv[6]);return 0;}
        catch(const Error& error){std::cerr<<"native fog replay error "<<int(error.code)<<": "<<error.what()<<'\n';return 1;}
        catch(const std::exception& error){std::cerr<<"native fog replay error: "<<error.what()<<'\n';return 1;}
    }
    if(argc==7 && std::string_view(argv[1])=="--import-sky-layer") {
        try {import_sky_layer(argv[2],argv[3],argv[4],std::stoull(argv[5]),std::stoull(argv[6]));return 0;}
        catch(const Error& error){std::cerr<<"native import error "<<int(error.code)<<": "<<error.what()<<'\n';return 1;}
        catch(const std::exception& error){std::cerr<<"native import error: "<<error.what()<<'\n';return 1;}
    }
    if(argc==4 && std::string_view(argv[1])=="--replay-title-frame-isotropic") {
        try {
            auto frame=load_title_frame_archive(argv[2]);size_t changed=0;
            for(auto* phase:{&frame.scene,&frame.postfx,&frame.ui})for(auto& packet:*phase)for(auto& texture:packet.textures) {
                if(texture.max_anisotropy==1)continue;
                texture.max_anisotropy=1;++changed;
            }
            RenderSession session;write_ppm(argv[3],render_live_title_frame(std::move(frame),session,nullptr,true,true));
            std::cout<<"native title isotropic replay: changed_textures="<<changed<<'\n';return 0;
        } catch(const std::exception& e) {std::cerr<<"native title isotropic replay error: "<<e.what()<<'\n';return 1;}
    }
    if(argc==4 && std::string_view(argv[1])=="--replay-title-frame-base-levels") {
        try {
            auto frame=load_title_frame_archive(argv[2]);size_t stripped=0;
            for(auto* phase:{&frame.scene,&frame.postfx,&frame.ui})for(auto& packet:*phase)for(auto& texture:packet.textures) {
                if(texture.mips.empty())continue;
                const auto payload=texture.bytes();const auto base_bytes=texture.mips.front().offset;
                if(!base_bytes || base_bytes>payload.size())throw Error(ErrorCode::invalid_input,"Replay base-level texture bounds");
                texture.rgba.assign(payload.begin(),payload.begin()+base_bytes);texture.shared_rgba.reset();
                texture.mips.clear();texture.mip_filter=TexturePacket::Filter::nearest;++stripped;
            }
            RenderSession session;write_ppm(argv[3],render_live_title_frame(std::move(frame),session,nullptr,true,true));
            std::cout<<"native title base-level replay: stripped_textures="<<stripped<<'\n';return 0;
        } catch(const std::exception& e) {std::cerr<<"native title base-level replay error: "<<e.what()<<'\n';return 1;}
    }
    if(argc>=5 && argc<=11 && std::string_view(argv[1])=="--replay-title-frame-sequence") {
        try {
            const char* profile_path=std::getenv("THPS_NATIVE_RENDER_PROFILE");
            if(profile_path && (!*profile_path || std::filesystem::exists(profile_path)))
                throw Error(ErrorCode::invalid_input,"Native render profile requires a new output file");
            bool pipeline_cache=true;
            if(const char* value=std::getenv("THPS_NATIVE_PIPELINE_CACHE")) {
                if(std::string_view(value)!="0" && std::string_view(value)!="1")
                    throw Error(ErrorCode::invalid_input,"Native pipeline cache override must be 0 or 1");
                pipeline_cache=std::string_view(value)=="1";
            }
            RenderSession session({.profile=profile_path!=nullptr,.pipeline_cache=pipeline_cache});uint64_t previous=0;
            for(int i=2;i<argc-1;++i) {
                const auto load_started=std::chrono::steady_clock::now();
                auto input=load_title_frame_archive(argv[i]);const auto frame=input.scene.at(0).frame_id;
                const auto load_finished=std::chrono::steady_clock::now();
                if(frame<=previous)throw Error(ErrorCode::invalid_input,"Archive sequence frame order");
                if(previous)session.retire_frame();
                const auto render_started=std::chrono::steady_clock::now();
                auto image=render_live_title_frame(std::move(input),session,nullptr,true,i==argc-2);
                const auto render_finished=std::chrono::steady_clock::now();
                if(i==argc-2)write_ppm(argv[argc-1],image);
                write_title_execution(session,frame);previous=frame;
                if(profile_path) {
                    const auto ns=[](auto duration) {return std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count();};
                    const auto stats=session.performance();
                    std::ofstream out(profile_path,std::ios::app);
                    out<<"{\"schema\":1,\"scope\":\"host_render_cost\",\"frame\":"<<frame
                       <<",\"archive_load_ns\":"<<ns(load_finished-load_started)
                       <<",\"render_wall_ns\":"<<ns(render_finished-render_started)<<",\"cumulative\":{";
                    out<<"\"passes\":"<<stats.passes<<",\"draws\":"<<stats.draws
                       <<",\"shader_creations\":"<<stats.shader_creations<<",\"layout_creations\":"<<stats.layout_creations
                       <<",\"pipeline_creations\":"<<stats.pipeline_creations<<",\"fence_waits\":"<<stats.fence_waits
                       <<",\"pipeline_cache_hits\":"<<stats.pipeline_cache_hits
                       <<",\"pipeline_cache_misses\":"<<stats.pipeline_cache_misses
                       <<",\"pipeline_cache_bypasses\":"<<stats.pipeline_cache_bypasses
                       <<",\"pipeline_cache_entries\":"<<stats.pipeline_cache_entries
                       <<",\"pipeline_cache_key_bytes\":"<<stats.pipeline_cache_key_bytes
                       <<",\"pass_ns\":"<<stats.pass_ns<<",\"shader_creation_ns\":"<<stats.shader_creation_ns
                       <<",\"layout_creation_ns\":"<<stats.layout_creation_ns<<",\"pipeline_creation_ns\":"<<stats.pipeline_creation_ns
                       <<",\"fence_wait_ns\":"<<stats.fence_wait_ns<<"}}\n";
                    out.close();if(!out)throw Error(ErrorCode::submit,"Native render profile write");
                }
            }
            return 0;
        } catch(const std::exception& error) {
            std::cerr<<"native archive sequence error: "<<error.what()<<'\n';return 1;
        }
    }
    if(argc==5 && std::string_view(argv[1])=="--verify-title-scene-inputs") {
        try {
            const auto result=verify_title_scene_archive_files(argv[2],argv[3],argv[4]);
            std::cout<<"scene_input_verification=1 frame="<<result.frame<<" records="<<result.records
                <<" packets="<<result.packets<<" no_ops="<<result.no_ops<<'\n';return 0;
        } catch(const std::exception& error) {
            std::cerr<<"original scene input verification error: "<<error.what()<<'\n';return 1;
        }
    }
    if(argc==4 && std::string_view(argv[1])=="--repack-title-frame") {
        try {
            auto frame=load_title_frame_archive(argv[2]);
            if(const char* scale_text=std::getenv("THPS_NATIVE_SHADOW_BIAS_SCALE")) {
                char* end=nullptr;
                const float scale=std::strtof(scale_text,&end);
                if(end==scale_text||*end||!std::isfinite(scale)||scale<0.f||scale>4.f)
                    throw Error(ErrorCode::invalid_input,"Shadow bias scale must be in [0,4]");
                size_t changed=0;
                for(auto& packet:frame.scene)if(is_depth_scene_packet(packet) &&
                    (packet.depth_bias_constant_factor||packet.depth_bias_slope_factor)) {
                    const float constant=packet.depth_bias_constant_factor*scale;
                    if(std::trunc(constant)!=constant)
                        throw Error(ErrorCode::invalid_input,"Scaled shadow bias must be integral");
                    packet.depth_bias_constant_factor=constant;
                    packet.depth_bias_slope_factor*=scale;
                    ++changed;
                }
                if(!changed)throw Error(ErrorCode::invalid_input,"No shadow bias packets in archive");
                std::cout<<"native archive shadow bias scale: factor="<<scale
                    <<" packets="<<changed<<'\n';
            }
            apply_ndc_position_control(frame);
            save_title_frame_archive(frame,argv[3]);
            std::cout<<"native archive repacked: scene="<<frame.scene.size()<<" postfx="<<frame.postfx.size()
                <<" ui="<<frame.ui.size()<<" bytes="<<std::filesystem::file_size(argv[3])<<'\n';
            return 0;
        } catch(const std::exception& error) {
            std::cerr<<"native archive repack error: "<<error.what()<<'\n';return 1;
        }
    }
    if(argc==7 && std::string_view(argv[1])=="--repack-title-frame-f114-cull") {
        try {
            char* end=nullptr;
            const auto order=std::strtoull(argv[4],&end,10);
            if(!order||end==argv[4]||*end)throw Error(ErrorCode::invalid_input,"F114 cull draw order");
            end=nullptr;const auto raster=std::strtoul(argv[5],&end,16);
            if(end==argv[5]||*end||(raster&~7u)!=0x218000u||!(raster&3u))
                throw Error(ErrorCode::invalid_input,"F114 cull raster word");
            auto frame=load_title_frame_archive(argv[2]);size_t matched=0,kept=0,removed=0;
            for(auto& packet:frame.scene)if(packet.draw_id==order) {
                if(packet.abi!=DrawPacket::Abi::scene_material_v1||packet.stride!=148||
                   packet.vertex_shader.source_hash!=0xF11494320624E15Cull||
                   packet.pixel_shader.source_hash!=0xC81B64DF30BCF07Dull||
                   packet.indices.empty()||packet.indices.size()%3||
                   packet.vertices.size()%packet.stride)
                    throw Error(ErrorCode::invalid_input,"F114 cull packet shape");
                const auto position=[&](uint32_t index) {
                    if(index>=packet.vertices.size()/packet.stride)
                        throw Error(ErrorCode::invalid_input,"F114 cull vertex index");
                    std::array<float,4> p{};
                    std::memcpy(p.data(),packet.vertices.data()+size_t(index)*packet.stride,sizeof(p));
                    if(!std::isfinite(p[0])||!std::isfinite(p[1])||!std::isfinite(p[3])||p[3]==0.f)
                        throw Error(ErrorCode::invalid_input,"F114 cull vertex position");
                    return std::array<float,2>{p[0]/p[3],p[1]/p[3]};
                };
                std::vector<uint32_t> indices;
                for(size_t i=0;i<packet.indices.size();i+=3) {
                    const auto a=position(packet.indices[i]),b=position(packet.indices[i+1]),c=position(packet.indices[i+2]);
                    const float area=(b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0]);
                    if(!std::isfinite(area))throw Error(ErrorCode::invalid_input,"F114 cull triangle area");
                    // On this captured viewport the negative guest Y scale
                    // cancels the adapter's Y inversion.
                    const bool front=(raster&4u)?area<0.f:area>0.f;
                    if(area==0.f||(front?(raster&1u):(raster&2u))) {++removed;continue;}
                    indices.insert(indices.end(),packet.indices.begin()+i,packet.indices.begin()+i+3);++kept;
                }
                if(indices.empty())throw Error(ErrorCode::invalid_input,"F114 cull removed every triangle");
                packet.indices=std::move(indices);
                packet.pixel_shader.spirv=load(argv[6]);++matched;
            }
            if(matched!=1)throw Error(ErrorCode::invalid_input,"F114 cull draw absent or ambiguous");
            save_title_frame_archive(frame,argv[3]);
            std::cout<<"native archive F114 cull: order="<<order<<" raster=0x"<<std::hex<<raster<<std::dec
                     <<" kept="<<kept<<" removed="<<removed<<'\n';return 0;
        } catch(const std::exception& error) {
            std::cerr<<"native archive F114 cull error: "<<error.what()<<'\n';return 1;
        }
    }
    if(argc==7 && std::string_view(argv[1])=="--extract-title-texture") {
        try {
            const auto parse=[](const char* argument) {
                uint64_t value=0;
                const auto end=argument+std::strlen(argument);
                const auto result=std::from_chars(argument,end,value);
                if(result.ec!=std::errc{} || result.ptr!=end)
                    throw Error(ErrorCode::invalid_input,"Invalid texture selector");
                return value;
            };
            const uint64_t order=parse(argv[3]),index=parse(argv[4]),level=parse(argv[5]);
            const auto frame=load_title_frame_archive(argv[2]);
            const auto draw=std::find_if(frame.scene.begin(),frame.scene.end(),
                [order](const DrawPacket& packet){return packet.draw_id==order;});
            if(draw==frame.scene.end() || index>=draw->textures.size())
                throw Error(ErrorCode::invalid_input,"Scene texture selector outside frame");
            const auto& texture=draw->textures[size_t(index)];
            if(level>texture.mips.size())
                throw Error(ErrorCode::invalid_input,"Texture mip outside packet");
            const bool compressed=texture.format==TexturePacket::Format::bc1_rgba ||
                texture.format==TexturePacket::Format::bc3_rgba ||
                texture.format==TexturePacket::Format::bc5_unorm;
            const uint32_t block_height=compressed?4u:1u;
            const uint32_t width=level?texture.mips[size_t(level-1)].width:texture.width;
            const uint32_t height=level?texture.mips[size_t(level-1)].height:texture.height;
            const uint32_t row_bytes=level?texture.mips[size_t(level-1)].row_bytes:texture.row_bytes;
            const uint64_t offset=level?texture.mips[size_t(level-1)].offset:0u;
            const uint64_t count=uint64_t(row_bytes)*((height+block_height-1)/block_height)*texture.array_layers();
            const auto bytes=texture.bytes();
            if(!width || !height || !row_bytes || offset>bytes.size() || count>bytes.size()-offset)
                throw Error(ErrorCode::invalid_input,"Texture mip outside owned bytes");
            if(std::filesystem::exists(argv[6]))
                throw Error(ErrorCode::invalid_input,"Texture mip output already exists");
            std::ofstream out(argv[6],std::ios::binary|std::ios::trunc);
            out.write(reinterpret_cast<const char*>(bytes.data()+offset),count);
            out.close();
            if(!out)throw Error(ErrorCode::invalid_input,"Texture mip write failed");
            std::cout<<"order="<<order<<" texture="<<index<<" mip="<<level
                     <<" width="<<width<<" height="<<height<<" row_bytes="<<row_bytes
                     <<" format="<<uint32_t(texture.format)<<" bytes="<<count
                     <<" fingerprint="<<std::hex<<title_texture_fingerprint(bytes)<<std::dec<<'\n';
            return 0;
        } catch(const std::exception& error) {
            std::cerr<<"native texture extraction error: "<<error.what()<<'\n';return 1;
        }
    }
    if(argc==6 && std::string_view(argv[1])=="--verify-title-draw-shaders") {
        try {
            uint64_t order=0;
            const std::string_view value(argv[3]);
            const auto parsed=std::from_chars(value.data(),value.data()+value.size(),order);
            if(parsed.ec!=std::errc{} || parsed.ptr!=value.data()+value.size() || !order)
                throw Error(ErrorCode::invalid_input,"Shader verification draw order");
            const auto frame=load_title_frame_archive(argv[2]);
            const auto vertex=load(argv[4]),pixel=load(argv[5]);
            const auto proof=verify_title_draw_shaders(frame.scene,order,vertex,pixel);
            std::cout<<"shader_verification=1 frame="<<proof.frame<<" order="<<proof.order
                <<" vs="<<std::hex<<proof.vertex_source<<" ps="<<proof.pixel_source<<std::dec
                <<" vs_bytes="<<proof.vertex_bytes<<" ps_bytes="<<proof.pixel_bytes<<'\n';
            return 0;
        } catch(const std::exception& error) {
            std::cerr<<"native embedded shader verification error: "<<error.what()<<'\n';return 1;
        }
    }
    if(argc==3 && std::string_view(argv[1])=="--validate-title-postfx-graph") {
        try {
            const auto frame=load_title_frame_archive(argv[2]);
            if(frame.scene.empty())throw Error(ErrorCode::invalid_input,"Postfx graph has no scene");
            const bool phase_proven=!frame.postfx.empty() && frame.postfx.front().postfx_graph.has_value();
            if(phase_proven)validate_live_title_phase_order(frame.scene,frame.postfx,frame.ui);
            const auto nodes=compile_title_postfx_graph(frame.postfx,frame.scene.back(),phase_proven);
            size_t copies=0;
            for(size_t i=0;i<nodes.size();++i) {
                copies+=nodes[i].target_overlays.size();
                std::cout<<"postfx graph preflight: frame="<<frame.postfx[i].frame_id
                    <<" order="<<frame.postfx[i].draw_id<<" target_load="<<nodes[i].target_load
                    <<" alias_copies="<<nodes[i].target_overlays.size()<<'\n';
            }
            std::cout<<"postfx graph preflight passed: nodes="<<nodes.size()<<" alias_copies="<<copies<<" gpu_used=false\n";
            return 0;
        } catch(const std::exception& error) {
            std::cerr<<"postfx graph preflight error: "<<error.what()<<'\n';return 1;
        }
    }
    if(argc==3 && std::string_view(argv[1])=="--inspect-title-frame") {
        try {
            const auto frame=load_title_frame_archive(argv[2]);
            for(const auto& packet:frame.scene) {
                float minimum=1.f,maximum=0.f;size_t positions=0;
                std::array<float,2> xy_min{
                    std::numeric_limits<float>::infinity(),std::numeric_limits<float>::infinity()};
                std::array<float,2> xy_max{
                    -std::numeric_limits<float>::infinity(),-std::numeric_limits<float>::infinity()};
                size_t projected=0;
                if(packet.stride>=16 && packet.vertices.size()%packet.stride==0) {
                    minimum=std::numeric_limits<float>::infinity();
                    maximum=-std::numeric_limits<float>::infinity();
                    for(size_t offset=0;offset<packet.vertices.size();offset+=packet.stride) {
                        std::array<float,4> position{};
                        std::memcpy(position.data(),packet.vertices.data()+offset,sizeof(position));
                        if(std::isfinite(position[2]) && std::isfinite(position[3]) && position[3]!=0.f) {
                            const float depth=position[2]/position[3];
                            minimum=std::min(minimum,depth);maximum=std::max(maximum,depth);++positions;
                        }
                        if(std::isfinite(position[0]) && std::isfinite(position[1]) &&
                           std::isfinite(position[3]) && position[3]!=0.f) {
                            const float x=position[0]/position[3],y=position[1]/position[3];
                            if(std::isfinite(x) && std::isfinite(y)) {
                                xy_min[0]=std::min(xy_min[0],x);xy_max[0]=std::max(xy_max[0],x);
                                xy_min[1]=std::min(xy_min[1],y);xy_max[1]=std::max(xy_max[1],y);
                                ++projected;
                            }
                        }
                    }
                }
                std::cout<<"order="<<packet.draw_id<<" abi="<<uint32_t(packet.abi)
                    <<" vs="<<std::hex<<packet.vertex_shader.source_hash<<" ps="<<packet.pixel_shader.source_hash<<std::dec
                    <<" samples="<<packet.samples<<" stride="<<packet.stride
                    <<" textures="<<packet.textures.size()
                    <<" vertex_constants="<<packet.vertex_constants.size()
                    <<" pixel_constants="<<packet.pixel_constants.size()
                    <<" alpha_test="<<packet.alpha_test
                    <<" alpha_compare="<<uint32_t(packet.alpha_compare)
                    <<" alpha_reference="<<packet.alpha_reference
                    <<" depth_test="<<packet.depth_test<<" depth_write="<<packet.depth_write
                    <<" depth_compare="<<uint32_t(packet.depth_compare)
                    <<" depth_bias="<<packet.depth_bias_constant_factor<<','<<packet.depth_bias_slope_factor
                    <<" blend="<<packet.blend
                    <<" color_blend="<<uint32_t(packet.color_blend.source)<<','
                    <<uint32_t(packet.color_blend.destination)<<','
                    <<uint32_t(packet.color_blend.operation)
                    <<" alpha_blend="<<uint32_t(packet.alpha_blend.source)<<','
                    <<uint32_t(packet.alpha_blend.destination)<<','
                    <<uint32_t(packet.alpha_blend.operation)
                    <<" positions="<<positions<<" indices="<<packet.indices.size();
                if(!packet.pixel_shader.source_words.empty()) {
                    const auto resources=analyze_title_shader_resources(packet.pixel_shader.source_words);
                    std::cout<<" sampler_fetches=";
                    for(size_t index=0;index<resources.textures.size();++index) {
                        const auto& fetch=resources.textures[index];
                        if(index)std::cout<<',';
                        std::cout<<fetch.instruction<<':'<<fetch.fetch<<':'<<fetch.mag_filter<<fetch.min_filter
                            <<fetch.mip_filter<<':'<<fetch.aniso_filter<<':'<<fetch.lod_bias_sixteenths
                            <<':'<<fetch.offset_x_halves<<':'<<fetch.offset_y_halves<<':'<<fetch.offset_z_halves
                            <<':'<<fetch.computed_lod<<fetch.register_lod<<fetch.register_gradients;
                    }
                }
                if(positions)std::cout<<" depth_ndc="<<minimum<<".."<<maximum;
                if(projected)std::cout<<" xy_ndc="<<xy_min[0]<<".."<<xy_max[0]
                    <<','<<xy_min[1]<<".."<<xy_max[1];
                if(packet.abi==DrawPacket::Abi::scene_material_v1 && packet.stride==148 &&
                   packet.vertex_shader.source_hash==0x24A752FF1236C93Eull &&
                   packet.pixel_shader.source_hash==0xEFA6F49617EB0165ull) {
                    // This wide-material lowering stores interpolated world x/y/z
                    // in o2.w/o3.w/o4.w (byte offsets 96/112/128).
                    std::array<float,3> world_min,world_max;
                    world_min.fill(std::numeric_limits<float>::infinity());
                    world_max.fill(-std::numeric_limits<float>::infinity());
                    size_t world_positions=0;
                    for(size_t offset=0;offset+packet.stride<=packet.vertices.size();offset+=packet.stride) {
                        std::array<float,3> world{};
                        for(size_t axis=0;axis<3;++axis)
                            std::memcpy(&world[axis],packet.vertices.data()+offset+96+axis*16,sizeof(float));
                        if(!std::isfinite(world[0]) || !std::isfinite(world[1]) || !std::isfinite(world[2]))
                            continue;
                        for(size_t axis=0;axis<3;++axis) {
                            world_min[axis]=std::min(world_min[axis],world[axis]);
                            world_max[axis]=std::max(world_max[axis],world[axis]);
                        }
                        ++world_positions;
                    }
                    if(world_positions)std::cout<<" world_xyz="<<world_min[0]<<".."<<world_max[0]
                        <<','<<world_min[1]<<".."<<world_max[1]
                        <<','<<world_min[2]<<".."<<world_max[2];
                }
                if(packet.abi==DrawPacket::Abi::scene_atmosphere_v1 && packet.stride>=20) {
                    uint32_t minimum_alpha=255,maximum_alpha=0;
                    std::array<float,4> uv_min,uv_max;
                    uv_min.fill(std::numeric_limits<float>::infinity());
                    uv_max.fill(-std::numeric_limits<float>::infinity());
                    for(size_t offset=0;offset<packet.vertices.size();offset+=packet.stride) {
                        uint32_t color=0;std::memcpy(&color,packet.vertices.data()+offset+16,sizeof(color));
                        const uint32_t alpha=color>>24;
                        minimum_alpha=std::min(minimum_alpha,alpha);maximum_alpha=std::max(maximum_alpha,alpha);
                        if(packet.stride>=36) {
                            std::array<float,4> uv{};std::memcpy(uv.data(),packet.vertices.data()+offset+20,sizeof(uv));
                            for(size_t lane=0;lane<uv.size();++lane)if(std::isfinite(uv[lane])) {
                                uv_min[lane]=std::min(uv_min[lane],uv[lane]);uv_max[lane]=std::max(uv_max[lane],uv[lane]);
                            }
                        }
                    }
                    std::cout<<" vertex_alpha="<<minimum_alpha<<".."<<maximum_alpha;
                    if(packet.stride>=36)std::cout<<" uv0="<<uv_min[0]<<".."<<uv_max[0]<<','<<uv_min[1]<<".."<<uv_max[1]
                        <<" uv1="<<uv_min[2]<<".."<<uv_max[2]<<','<<uv_min[3]<<".."<<uv_max[3];
                    for(const auto& texture:packet.textures)
                        std::cout<<" texture="<<texture.width<<'x'<<texture.height
                            <<':'<<uint32_t(texture.format)<<':'<<texture.bytes().size()
                            <<":hash"<<std::hex<<title_texture_fingerprint(texture.bytes())<<std::dec
                            <<":mips"<<texture.mips.size()
                            <<":filter"<<uint32_t(texture.mag_filter)<<uint32_t(texture.min_filter)
                            <<uint32_t(texture.mip_filter)<<":address"<<uint32_t(texture.address_u)
                            <<uint32_t(texture.address_v)<<":aniso"<<texture.max_anisotropy;
                }
                if(ground_material_spec(packet)) {
                    std::cout<<" ground_textures=";
                    for(size_t index=0;index<packet.textures.size();++index) {
                        const auto& texture=packet.textures[index];if(index)std::cout<<',';
                        std::cout<<texture.width<<'x'<<texture.height<<':'<<uint32_t(texture.format)
                            <<":mips"<<texture.mips.size()<<":filter"<<uint32_t(texture.mag_filter)
                            <<uint32_t(texture.min_filter)<<uint32_t(texture.mip_filter)
                            <<":aniso"<<texture.max_anisotropy;
                    }
                }
                if(packet.abi==DrawPacket::Abi::scene_fog_v1 && packet.stride==48) {
                    std::array<float,8> fog_min{},fog_max{};
                    fog_min.fill(std::numeric_limits<float>::infinity());
                    fog_max.fill(-std::numeric_limits<float>::infinity());
                    for(size_t offset=0;offset<packet.vertices.size();offset+=packet.stride) {
                        std::array<float,8> varyings{};
                        std::memcpy(varyings.data(),packet.vertices.data()+offset+16,sizeof(varyings));
                        for(size_t lane=0;lane<varyings.size();++lane)if(std::isfinite(varyings[lane])) {
                            fog_min[lane]=std::min(fog_min[lane],varyings[lane]);
                            fog_max[lane]=std::max(fog_max[lane],varyings[lane]);
                        }
                    }
                    for(size_t varying=0;varying<2;++varying) {
                        std::cout<<" o"<<varying<<'=';
                        for(size_t lane=0;lane<4;++lane) {
                            if(lane)std::cout<<',';
                            const auto index=varying*4+lane;
                            std::cout<<fog_min[index]<<".."<<fog_max[index];
                        }
                    }
                    static constexpr std::array<uint32_t,4> fog_constant_indices{0,152,153,255};
                    for(size_t index=0;index<packet.pixel_constants.size();++index) {
                        std::cout<<" c"<<(index<fog_constant_indices.size()?fog_constant_indices[index]:uint32_t(index))<<'=';
                        for(size_t lane=0;lane<4;++lane) {
                            if(lane)std::cout<<',';
                            std::cout<<std::bit_cast<float>(packet.pixel_constants[index][lane]);
                        }
                    }
                }
                if(packet.abi==DrawPacket::Abi::scene_material_v1) {
                    if(const char* selected=std::getenv("THPS_NATIVE_INSPECT_DRAW_CONSTANTS");selected&&*selected) {
                        char* end=nullptr;const auto order=std::strtoull(selected,&end,10);
                        if(!order||end==selected||*end)
                            throw Error(ErrorCode::invalid_input,"Native inspect draw constants order");
                        if(packet.draw_id==order) {
                            // The selected draw also carries the material basis used by
                            // skater and reflection shaders; keep this inspection local.
                            if(packet.stride==148 && packet.vertices.size()%packet.stride==0) {
                                uint32_t minimum_alpha=255,maximum_alpha=0;
                                for(size_t offset=0;offset<packet.vertices.size();offset+=packet.stride) {
                                    uint32_t color=0;
                                    std::memcpy(&color,packet.vertices.data()+offset+16,sizeof(color));
                                    minimum_alpha=std::min(minimum_alpha,color>>24);
                                    maximum_alpha=std::max(maximum_alpha,color>>24);
                                }
                                std::cout<<" vertex_alpha="<<minimum_alpha<<".."<<maximum_alpha;
                            }
                            if(packet.vertex_constants.size()>219) {
                                for(uint32_t index=216;index<=219;++index) {
                                    std::cout<<" vc"<<index<<'=';
                                    for(size_t lane=0;lane<4;++lane) {
                                        if(lane)std::cout<<',';
                                        std::cout<<std::bit_cast<float>(packet.vertex_constants[index][lane]);
                                    }
                                }
                            }
                            // Bound pixel output to the lighting and view rows.
                            static constexpr std::array<uint32_t,18> indices{
                                0,1,2,3,177,178,207,208,209,210,211,212,213,214,215,243,254,255};
                            for(const auto index:indices) {
                                if(index>=packet.pixel_constants.size())continue;
                                std::cout<<" c"<<index<<'=';
                                for(size_t lane=0;lane<4;++lane) {
                                    if(lane)std::cout<<',';
                                    std::cout<<std::bit_cast<float>(packet.pixel_constants[index][lane]);
                                }
                            }
                        }
                    }
                    std::cout<<" textures=";
                    for(size_t index=0;index<packet.textures.size();++index) {
                        const auto& texture=packet.textures[index];
                        std::cout<<(index?",":"")<<texture.width<<'x'<<texture.height<<':'
                            <<uint32_t(texture.format)<<':'<<texture.bytes().size()
                            <<":mips"<<texture.mips.size()
                            <<":filter"<<uint32_t(texture.mag_filter)<<uint32_t(texture.min_filter)
                            <<uint32_t(texture.mip_filter)<<":address"<<uint32_t(texture.address_u)
                            <<uint32_t(texture.address_v)<<":aniso"<<texture.max_anisotropy;
                    }
                    if(packet.stride==148 && packet.vertices.size()%packet.stride==0) {
                        for(size_t pair=0;pair<5;++pair) {
                            std::array<float,2> uv_min{std::numeric_limits<float>::infinity(),std::numeric_limits<float>::infinity()};
                            std::array<float,2> uv_max{-std::numeric_limits<float>::infinity(),-std::numeric_limits<float>::infinity()};
                            for(size_t offset=0;offset<packet.vertices.size();offset+=packet.stride) {
                                std::array<float,2> uv{};std::memcpy(uv.data(),packet.vertices.data()+offset+20+pair*8,sizeof(uv));
                                for(size_t lane=0;lane<2;++lane)if(std::isfinite(uv[lane])) {
                                    uv_min[lane]=std::min(uv_min[lane],uv[lane]);uv_max[lane]=std::max(uv_max[lane],uv[lane]);
                                }
                            }
                            std::cout<<" uv"<<pair<<'='<<uv_min[0]<<".."<<uv_max[0]<<','<<uv_min[1]<<".."<<uv_max[1];
                        }
                    }
                    if(packet.vertex_shader.source_hash==0x1A1DAC5EAE5A0774ull && packet.vertex_constants.size()>=2) {
                        for(size_t index=0;index<2;++index) {
                            std::cout<<" vc"<<index<<'=';
                            for(size_t lane=0;lane<4;++lane) {
                                if(lane)std::cout<<',';
                                std::cout<<std::bit_cast<float>(packet.vertex_constants[index][lane]);
                            }
                        }
                        std::cout<<" vc219=";
                        for(size_t lane=0;lane<4;++lane) {
                            if(lane)std::cout<<',';
                            std::cout<<std::bit_cast<float>(packet.vertex_constants[219][lane]);
                        }
                        if(packet.stride==148 && packet.vertices.size()%packet.stride==0) {
                            std::array<float,3> length_min{INFINITY,INFINITY,INFINITY},length_max{};
                            std::array<float,3> dot_min{INFINITY,INFINITY,INFINITY},dot_max{-INFINITY,-INFINITY,-INFINITY};
                            for(size_t offset=0;offset<packet.vertices.size();offset+=packet.stride) {
                                std::array<std::array<float,4>,3> basis{};
                                std::memcpy(basis.data(),packet.vertices.data()+offset+84,sizeof(basis));
                                for(size_t vector=0;vector<3;++vector) {
                                    const float length=std::sqrt(basis[vector][0]*basis[vector][0]+basis[vector][1]*basis[vector][1]+basis[vector][2]*basis[vector][2]);
                                    length_min[vector]=std::min(length_min[vector],length);length_max[vector]=std::max(length_max[vector],length);
                                }
                                for(size_t pair=0;pair<3;++pair) {
                                    const size_t first=pair?0:1,second=pair==2?1:2;
                                    const float dot=basis[first][0]*basis[second][0]+basis[first][1]*basis[second][1]+basis[first][2]*basis[second][2];
                                    dot_min[pair]=std::min(dot_min[pair],dot);dot_max[pair]=std::max(dot_max[pair],dot);
                                }
                            }
                            std::cout<<" basis_length="<<length_min[0]<<".."<<length_max[0]<<','<<length_min[1]<<".."<<length_max[1]<<','<<length_min[2]<<".."<<length_max[2]
                                <<" basis_dot="<<dot_min[0]<<".."<<dot_max[0]<<','<<dot_min[1]<<".."<<dot_max[1]<<','<<dot_min[2]<<".."<<dot_max[2];
                        }
                    }
                    if(packet.pixel_shader.source_hash==0x66CEEE9EC0308680ull && packet.pixel_constants.size()==256) {
                        static constexpr std::array<uint32_t,17> lighting_constant_indices{4,7,8,178,185,186,188,189,207,208,209,210,211,212,213,214,215};
                        for(const auto index:lighting_constant_indices) {
                            std::cout<<" pc"<<index<<'=';
                            for(size_t lane=0;lane<4;++lane) {
                                if(lane)std::cout<<',';
                                std::cout<<std::bit_cast<float>(packet.pixel_constants[index][lane]);
                            }
                        }
                    }
                }
                std::cout<<'\n';
            }
            for(const auto& packet:frame.postfx) {
                std::cout<<"phase=postfx order="<<packet.draw_id
                    <<" vs="<<std::hex<<packet.vertex_shader.source_hash
                    <<" ps="<<packet.pixel_shader.source_hash<<std::dec
                    <<" textures="<<packet.textures.size()
                    <<" constants="<<packet.pixel_constants.size()
                    <<" target="<<packet.width<<'x'<<packet.height;
                for(const auto& constant:packet.pixel_constants) {
                    std::cout<<" c="<<std::hex<<constant[0]<<','<<constant[1]<<','
                        <<constant[2]<<','<<constant[3]<<std::dec;
                }
                std::cout<<'\n';
            }
            return 0;
        } catch(const std::exception& error) {
            std::cerr<<"native archive inspect error: "<<error.what()<<'\n';return 1;
        }
    }
    if(argc==7 && std::string_view(argv[1])=="--replay-title-frame-face") {
        try {
            auto frame=load_title_frame_archive(argv[2]);char* end=nullptr;
            const auto first=std::strtoull(argv[4],&end,10);
            if(!first||end==argv[4]||*end)throw Error(ErrorCode::invalid_input,"Face-filter first draw order");
            end=nullptr;const auto last=std::strtoull(argv[5],&end,10);
            if(last<first||end==argv[5]||*end)throw Error(ErrorCode::invalid_input,"Face-filter last draw order");
            const std::string_view side=argv[6];
            if(side!="positive" && side!="negative")
                throw Error(ErrorCode::invalid_input,"Face-filter side must be positive or negative");
            size_t draws=0,kept=0,removed=0,degenerate=0;
            for(auto& packet:frame.scene)if(packet.draw_id>=first&&packet.draw_id<=last) {
                const bool plain=packet.abi==DrawPacket::Abi::scene_depth_v1&&packet.stride==28;
                const bool textured=packet.abi==DrawPacket::Abi::scene_depth_textured_v2&&packet.stride==20;
                if((!plain&&!textured) ||
                   packet.indices.size()%3 || packet.vertices.size()%packet.stride)
                    throw Error(ErrorCode::invalid_input,"Face-filter requires depth packets");
                auto position=[&](uint32_t index) {
                    if(index>=packet.vertices.size()/packet.stride)
                        throw Error(ErrorCode::invalid_input,"Face-filter vertex index");
                    std::array<float,2> xy{};
                    std::memcpy(xy.data(),packet.vertices.data()+size_t(index)*packet.stride,8);
                    return xy;
                };
                std::vector<uint32_t> indices;
                for(size_t at=0;at<packet.indices.size();at+=3) {
                    const auto a=position(packet.indices[at]);
                    const auto b=position(packet.indices[at+1]);
                    const auto c=position(packet.indices[at+2]);
                    const float area=(b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0]);
                    if(!std::isfinite(area))throw Error(ErrorCode::invalid_input,"Face-filter nonfinite area");
                    if(area==0.f) {++degenerate;++removed;continue;}
                    if((area>0)==(side=="positive")) {
                        indices.insert(indices.end(),packet.indices.begin()+at,packet.indices.begin()+at+3);
                        ++kept;
                    } else ++removed;
                }
                if(indices.empty())indices={0,0,0};
                packet.indices=std::move(indices);++draws;
            }
            if(!draws)throw Error(ErrorCode::invalid_input,"Face-filter draw range absent");
            RenderSession session;const auto frame_id=frame.scene.at(0).frame_id;
            write_ppm(argv[3],render_live_title_frame(std::move(frame),session,nullptr,true,true));
            write_title_execution(session,frame_id);
            std::cout<<"native archive face filter: first="<<first<<" last="<<last
                     <<" side="<<side<<" draws="<<draws<<" kept="<<kept
                     <<" removed="<<removed<<" degenerate="<<degenerate<<'\n';
            return 0;
        } catch(const std::exception& error) {
            std::cerr<<"native archive face filter error: "<<error.what()<<'\n';return 1;
        }
    }
    if(argc==7 && std::string_view(argv[1])=="--replay-title-frame-depth-bias") {
        try {
            auto frame=load_title_frame_archive(argv[2]);char* end=nullptr;
            const auto first=std::strtoull(argv[4],&end,10);
            if(!first||end==argv[4]||*end)throw Error(ErrorCode::invalid_input,"Depth-bias first draw order");
            end=nullptr;const auto last=std::strtoull(argv[5],&end,10);
            if(last<first||end==argv[5]||*end)throw Error(ErrorCode::invalid_input,"Depth-bias last draw order");
            end=nullptr;const float scale=std::strtof(argv[6],&end);
            if(end==argv[6]||*end||!std::isfinite(scale)||scale<0.f||scale>4.f)
                throw Error(ErrorCode::invalid_input,"Depth-bias scale");
            size_t draws=0;
            for(auto& packet:frame.scene)if(packet.draw_id>=first&&packet.draw_id<=last) {
                if(packet.abi!=DrawPacket::Abi::scene_depth_v1 && packet.abi!=DrawPacket::Abi::scene_depth_textured_v2)
                    throw Error(ErrorCode::invalid_input,"Depth-bias requires depth packets");
                packet.depth_bias_constant_factor*=scale;
                packet.depth_bias_slope_factor*=scale;
                ++draws;
            }
            if(!draws)throw Error(ErrorCode::invalid_input,"Depth-bias draw range absent");
            RenderSession session;const auto frame_id=frame.scene.at(0).frame_id;
            write_ppm(argv[3],render_live_title_frame(std::move(frame),session,nullptr,true,true));
            write_title_execution(session,frame_id);
            std::cout<<"native archive depth bias: first="<<first<<" last="<<last
                     <<" scale="<<scale<<" draws="<<draws<<'\n';
            return 0;
        } catch(const std::exception& error) {
            std::cerr<<"native archive depth bias error: "<<error.what()<<'\n';return 1;
        }
    }
    if(argc==8 && std::string_view(argv[1])=="--replay-title-frame-depth-shift") {
        try {
            auto frame=load_title_frame_archive(argv[2]);char* end=nullptr;
            const auto first=std::strtoull(argv[4],&end,10);
            if(!first||end==argv[4]||*end)throw Error(ErrorCode::invalid_input,"Depth-shift first draw order");
            end=nullptr;const auto last=std::strtoull(argv[5],&end,10);
            if(last<first||end==argv[5]||*end)throw Error(ErrorCode::invalid_input,"Depth-shift last draw order");
            end=nullptr;const float dx=std::strtof(argv[6],&end);
            if(end==argv[6]||*end||!std::isfinite(dx)||std::abs(dx)>1.f)
                throw Error(ErrorCode::invalid_input,"Depth-shift X pixels");
            end=nullptr;const float dy=std::strtof(argv[7],&end);
            if(end==argv[7]||*end||!std::isfinite(dy)||std::abs(dy)>1.f)
                throw Error(ErrorCode::invalid_input,"Depth-shift Y pixels");
            size_t draws=0,vertices=0;
            for(auto& packet:frame.scene)if(packet.draw_id>=first&&packet.draw_id<=last) {
                const bool plain=packet.abi==DrawPacket::Abi::scene_depth_v1&&packet.stride==28;
                const bool textured=packet.abi==DrawPacket::Abi::scene_depth_textured_v2&&packet.stride==20;
                if((!plain&&!textured)||!packet.width||!packet.height||packet.vertices.size()%packet.stride)
                    throw Error(ErrorCode::invalid_input,"Depth-shift requires depth packets");
                for(size_t at=0;at<packet.vertices.size();at+=packet.stride) {
                    std::array<float,2> xy{};std::memcpy(xy.data(),packet.vertices.data()+at,8);
                    xy[0]+=dx*2.f/float(packet.width);xy[1]+=dy*2.f/float(packet.height);
                    std::memcpy(packet.vertices.data()+at,xy.data(),8);++vertices;
                }
                ++draws;
            }
            if(!draws)throw Error(ErrorCode::invalid_input,"Depth-shift draw range absent");
            RenderSession session;const auto frame_id=frame.scene.at(0).frame_id;
            write_ppm(argv[3],render_live_title_frame(std::move(frame),session,nullptr,true,true));
            write_title_execution(session,frame_id);
            std::cout<<"native archive depth shift: first="<<first<<" last="<<last
                     <<" dx="<<dx<<" dy="<<dy<<" draws="<<draws<<" vertices="<<vertices<<'\n';
            return 0;
        } catch(const std::exception& error) {
            std::cerr<<"native archive depth shift error: "<<error.what()<<'\n';return 1;
        }
    }
    if((argc==6 || argc==8) && std::string_view(argv[1])=="--replay-title-frame-without") {
        try {
            auto frame=load_title_frame_archive(argv[2]);char* end=nullptr;
            const auto first=std::strtoull(argv[4],&end,10);
            if(!first||end==argv[4]||*end)throw Error(ErrorCode::invalid_input,"Omitted first draw order");
            end=nullptr;const auto last=std::strtoull(argv[5],&end,10);
            if(last<first||end==argv[5]||*end)throw Error(ErrorCode::invalid_input,"Omitted last draw order");
            uint64_t second_first=0,second_last=0;
            if(argc==8) {
                end=nullptr;second_first=std::strtoull(argv[6],&end,10);
                if(!second_first||end==argv[6]||*end)throw Error(ErrorCode::invalid_input,"Second omitted first draw order");
                end=nullptr;second_last=std::strtoull(argv[7],&end,10);
                if(second_last<second_first||end==argv[7]||*end)throw Error(ErrorCode::invalid_input,"Second omitted last draw order");
            }
            const auto before=frame.scene.size();
            std::erase_if(frame.scene,[&](const auto& packet) {
                return packet.draw_id>=first&&packet.draw_id<=last;
            });
            const auto omitted=before-frame.scene.size();
            if(!omitted)throw Error(ErrorCode::invalid_input,"Omitted draw range absent");
            size_t muted=0;
            for(auto& packet:frame.scene)if(second_first&&packet.draw_id>=second_first&&packet.draw_id<=second_last) {
                packet.color_write_mask=0;packet.depth_write=false;++muted;
            }
            if(second_first&&!muted)throw Error(ErrorCode::invalid_input,"Muted draw range absent");
            RenderSession session;const auto frame_id=frame.scene.at(0).frame_id;
            write_ppm(argv[3],render_live_title_frame(std::move(frame),session,nullptr,true,true));
            write_title_execution(session,frame_id);
            std::cout<<"native archive draw omission: first="<<first<<" last="<<last;
            if(second_first)std::cout<<" mute_first="<<second_first<<" mute_last="<<second_last<<" muted="<<muted;
            std::cout<<" draws="<<omitted<<'\n';
            return 0;
        } catch(const std::exception& error) {
            std::cerr<<"native archive omission error: "<<error.what()<<'\n';return 1;
        }
    }
    if((argc==5||argc==7) && std::string_view(argv[1])=="--replay-title-shadow-through") {
        try {
            auto frame=load_title_frame_archive(argv[2]);char* end=nullptr;
            const auto last=std::strtoull(argv[4],&end,10);
            if(!last||end==argv[4]||*end)throw Error(ErrorCode::invalid_input,"Shadow prefix last draw order");
            std::erase_if(frame.scene,[&](const auto& packet) {return packet.draw_id>last;});
            if(frame.scene.empty()||frame.scene.back().draw_id!=last ||
               !std::all_of(frame.scene.begin(),frame.scene.end(),is_depth_scene_packet))
                throw Error(ErrorCode::invalid_input,"Shadow prefix must end within the first depth pass");
            const auto groups=prepare_title_scene_passes(frame.scene);
            if(groups.size()!=1 || groups.front().first!=0 || groups.front().second!=frame.scene.size())
                throw Error(ErrorCode::invalid_input,"Shadow prefix crosses a target boundary");
            if(argc==7) {
                end=nullptr;const auto hash=std::strtoull(argv[5],&end,16);
                if(!hash||end==argv[5]||*end)
                    throw Error(ErrorCode::invalid_input,"Shadow prefix replacement pixel source hash");
                const auto spirv=load(argv[6]);size_t replaced=0;
                for(auto& packet:frame.scene)if(packet.pixel_shader.source_hash==hash) {
                    packet.pixel_shader.spirv=spirv;++replaced;
                }
                if(!replaced)throw Error(ErrorCode::invalid_input,"Shadow prefix replacement pixel source absent");
                std::cout<<"native shadow prefix pixel replacement: source="<<std::hex<<hash
                         <<std::dec<<" draws="<<replaced<<'\n';
            }
            RenderSession session;
            const auto image=session.render_shadow_pass_with_depth_readback(frame.scene);
            const uint64_t pixels=uint64_t(image.width)*image.height;
            if(image.samples!=1 || image.depth.size()!=pixels || !image.rgba.empty())
                throw Error(ErrorCode::readback,"Shadow prefix depth readback shape");
            std::ofstream out(argv[3],std::ios::binary|std::ios::trunc);
            out.write(reinterpret_cast<const char*>(image.depth.data()),pixels*sizeof(float));
            out.close();if(!out)throw Error(ErrorCode::readback,"Shadow prefix depth write");
            std::cout<<"native shadow prefix: last="<<last<<" draws="<<frame.scene.size()
                     <<" pixels="<<pixels<<" submissions="<<session.completed_submissions()<<'\n';
            return 0;
        } catch(const std::exception& error) {
            std::cerr<<"native shadow prefix error: "<<error.what()<<'\n';return 1;
        }
    }
    // Keep every already-qualified family fixed while testing one more. The
    // optional replacements are complete source-hash/SPIR-V path pairs.
    if((argc==6||(argc>=5 && argc%2==1)) && std::string_view(argv[1])=="--replay-title-frame-through") {
        try {
            auto frame=load_title_frame_archive(argv[2]);char* end=nullptr;
            const auto last=std::strtoull(argv[4],&end,10);
            if(!last||end==argv[4]||*end)throw Error(ErrorCode::invalid_input,"Last retained draw order");
            const auto before=frame.scene.size();
            std::erase_if(frame.scene,[&](const auto& packet) {return packet.draw_id>last;});
            const auto removed=before-frame.scene.size();
            if(frame.scene.empty()||frame.scene.back().draw_id!=last)
                throw Error(ErrorCode::invalid_input,"Last retained draw order absent or not terminal");
            if(argc==6) {
                if(std::string_view(argv[5])!="depth-off" || !frame.scene.back().depth_test)
                    throw Error(ErrorCode::invalid_input,"Prefix terminal depth-off requires a depth-tested draw");
                frame.scene.back().depth_test=false;
                std::cout<<"native archive draw prefix depth override: order="<<last
                         <<" depth_test=false\n";
            }
            if(argc>=7) {
                for(int argument=5;argument<argc;argument+=2) {
                    end=nullptr;const auto hash=std::strtoull(argv[argument],&end,16);
                    if(!hash||end==argv[argument]||*end)
                        throw Error(ErrorCode::invalid_input,"Prefix replacement pixel source hash");
                    const auto spirv=load(argv[argument+1]);size_t replaced=0;
                    for(auto& packet:frame.scene)if(packet.pixel_shader.source_hash==hash) {
                        packet.pixel_shader.spirv=spirv;++replaced;
                    }
                    if(!replaced)throw Error(ErrorCode::invalid_input,"Prefix replacement pixel source absent");
                    std::cout<<"native archive draw prefix pixel replacement: last="<<last
                             <<" source="<<std::hex<<hash<<std::dec<<" draws="<<replaced<<'\n';
                }
            }
            RenderSession session;const auto frame_id=frame.scene.at(0).frame_id;
            write_ppm(argv[3],render_live_title_frame(std::move(frame),session,nullptr,true,true));
            write_title_execution(session,frame_id);
            std::cout<<"native archive draw prefix: last="<<last<<" removed="<<removed<<'\n';return 0;
        } catch(const std::exception& error) {
            std::cerr<<"native archive prefix error: "<<error.what()<<'\n';return 1;
        }
    }
    if(argc==6 && std::string_view(argv[1])=="--replay-title-frame-atmosphere-probe") {
        try {
            auto frame=load_title_frame_archive(argv[2]);char* end=nullptr;
            const auto order=std::strtoull(argv[4],&end,10);
            if(!order||end==argv[4]||*end)throw Error(ErrorCode::invalid_input,"Atmosphere probe draw order");
            const std::string_view mode=argv[5];size_t matched=0,modified=0;
            for(auto& packet:frame.scene)if(packet.draw_id==order) {
                if(packet.abi!=DrawPacket::Abi::scene_atmosphere_v1 || packet.stride!=36 ||
                   packet.vertices.empty() || packet.vertices.size()%packet.stride || packet.textures.size()!=2)
                    throw Error(ErrorCode::invalid_input,"Atmosphere probe packet shape");
                if(mode=="opaque-vertex-alpha") {
                    for(size_t offset=0;offset<packet.vertices.size();offset+=packet.stride) {
                        modified+=packet.vertices[offset+19]!=255;packet.vertices[offset+19]=255;
                    }
                } else if(mode=="white-vertex-rgb") {
                    for(size_t offset=0;offset<packet.vertices.size();offset+=packet.stride)for(size_t channel=0;channel<3;++channel) {
                        modified+=packet.vertices[offset+16+channel]!=255;packet.vertices[offset+16+channel]=255;
                    }
                } else if(mode=="white-color-texture" || mode=="white-alpha-texture") {
                    const size_t index=mode=="white-color-texture"?0:1;auto& texture=packet.textures[index];
                    modified=std::count_if(texture.bytes().begin(),texture.bytes().end(),[](uint8_t value){return value!=255;});
                    texture.format=TexturePacket::Format::rgba8;texture.row_bytes=texture.width*4;
                    texture.rgba.assign(size_t(texture.row_bytes)*texture.height,255);texture.shared_rgba.reset();
                    texture.mips.clear();texture.mip_filter=TexturePacket::Filter::nearest;
                } else throw Error(ErrorCode::invalid_input,"Unknown atmosphere probe mode");
                ++matched;
            }
            if(matched!=1)throw Error(ErrorCode::invalid_input,"Atmosphere probe draw absent/repeated");
            RenderSession session;const auto frame_id=frame.scene.at(0).frame_id;
            write_ppm(argv[3],render_live_title_frame(std::move(frame),session,nullptr,true,true));
            write_title_execution(session,frame_id);
            std::cout<<"native atmosphere probe: order="<<order<<" mode="<<mode
                <<" modified_source_values="<<modified<<'\n';return 0;
        } catch(const std::exception& error) {
            std::cerr<<"native atmosphere probe error: "<<error.what()<<'\n';return 1;
        }
    }
    if(argc==6 && std::string_view(argv[1])=="--replay-title-draw-same-input") {
        try {
            uint64_t order=0;const std::string_view text=argv[3];
            const auto [end,error]=std::from_chars(text.data(),text.data()+text.size(),order);
            if(error!=std::errc()||end!=text.data()+text.size()||!order)
                throw Error(ErrorCode::invalid_input,"Same-input draw order must be a positive integer");
            auto frame=load_title_frame_archive(argv[2]);
            auto& packet=same_input_scene_draw(frame.scene,order);
            const auto expected_bytes=same_input_attachment_bytes(packet);
            if(std::filesystem::file_size(argv[4])!=expected_bytes)
                throw Error(ErrorCode::invalid_input,"Same-input attachment byte extent differs from captured draw");
            const std::filesystem::path output=argv[5];
            const std::filesystem::path samples=output.string()+".samples.bin";
            if(std::filesystem::exists(output)||std::filesystem::exists(samples))
                throw Error(ErrorCode::invalid_input,"Same-input replay output already exists");
            // Only initialization changes. Keep the archive's complete draw
            // state, shader controls, mip chains and texture bytes untouched.
            packet.initial_clear.reset();packet.initial_clear_order=0;
            load_attachment_samples(argv[4],packet);
            validate_packet(packet,true);
            RenderSession session;
            const auto image=session.render_pass(std::span(&packet,1));
            write_ppm(output,image);write_attachment_samples(samples,image);
            std::cout<<"native same-input draw: mode=archive_draw_with_external_attachments frame="
                <<packet.frame_id<<" order="<<packet.draw_id<<" vs="<<std::hex
                <<packet.vertex_shader.source_hash<<" ps="<<packet.pixel_shader.source_hash<<std::dec
                <<" width="<<packet.width<<" height="<<packet.height<<" samples="<<packet.samples
                <<" input_bytes="<<expected_bytes<<" output_bytes="<<std::filesystem::file_size(samples)
                <<" captured_draw_state=true synthetic_clear=false blend="<<packet.blend
                <<" real_vulkan=true\n";
            return 0;
        } catch(const std::exception& error) {
            std::cerr<<"native same-input draw error: "<<error.what()<<'\n';return 1;
        }
    }
    if(argc==4 && std::string_view(argv[1])=="--replay-title-frame-isolated") {
        try {
            auto frame=load_title_frame_archive(argv[2]);
            if(frame.scene.size()!=1 || !frame.postfx.empty() || !frame.ui.empty())
                throw Error(ErrorCode::invalid_input,"Isolated replay requires one scene draw");
            auto& packet=frame.scene.front();
            if(packet.draw_id<=1 || packet.initial_clear_order || !packet.initial_clear ||
               packet.initial_clear->color!=std::array<uint8_t,4>{} ||
               packet.initial_clear->depth!=1.f || packet.initial_clear->stencil ||
               !packet.initial_color.empty() || !packet.initial_depth.empty())
                throw Error(ErrorCode::invalid_input,"Isolated replay requires an uninitialized scene draw");
            // This synthetic initialization tests shader/packet execution; it
            // does not represent the source frame's preceding color or depth.
            packet.initial_clear_order=packet.draw_id-1;
            packet.initial_clear=DrawPacket::AttachmentClear{};
            RenderSession session;
            write_ppm(argv[3],render_live_title_frame(std::move(frame),session,nullptr,true,true));
            std::cout<<"native isolated scene replay: synthetic default clear\n";
            return 0;
        } catch(const std::exception& error) {
            std::cerr<<"native isolated scene replay error: "<<error.what()<<'\n';return 1;
        }
    }
    if((argc==4||argc==6||argc==7||argc==8) && std::string_view(argv[1])=="--replay-title-frame") {
        try {
            auto frame=load_title_frame_archive(argv[2]);
            apply_ndc_position_control(frame);
            // Optional exact source-hash replacements change one or two shader
            // families; geometry, constants and textures stay frozen.
            if(argc>=6) {
                uint64_t order=0;
                if(argc==7) {
                    char* end=nullptr;order=std::strtoull(argv[6],&end,10);
                    if(!order||end==argv[6]||*end)throw Error(ErrorCode::invalid_input,"Replacement draw order");
                }
                const unsigned replacement_count=argc==8?2:1;
                for(unsigned replacement=0;replacement<replacement_count;++replacement) {
                    const unsigned argument=4+replacement*2;char* end=nullptr;
                    const auto hash=std::strtoull(argv[argument],&end,16);
                    if(!hash||end==argv[argument]||*end)throw Error(ErrorCode::invalid_input,"Replacement shader hash");
                    const auto spirv=load(argv[argument+1]);size_t vertex_replaced=0,pixel_replaced=0;
                    for(auto* phase:{&frame.scene,&frame.postfx,&frame.ui})for(auto& packet:*phase) {
                        if(packet.vertex_shader.source_hash==hash && (!order||packet.draw_id==order)) {
                            packet.vertex_shader.spirv=spirv;++vertex_replaced;
                        }
                        if(packet.pixel_shader.source_hash==hash && (!order||packet.draw_id==order)) {
                            packet.pixel_shader.spirv=spirv;++pixel_replaced;
                        }
                    }
                    if(!vertex_replaced&&!pixel_replaced)throw Error(ErrorCode::invalid_input,"Replacement shader family absent");
                    std::cout<<"native archive shader replacement: vertex_draws="<<vertex_replaced
                        <<" pixel_draws="<<pixel_replaced;
                    if(order)std::cout<<" order="<<order;
                    std::cout<<'\n';
                }
            }
            RenderSession session;
            const auto frame_id=frame.scene.at(0).frame_id;
            write_ppm(argv[3],render_live_title_frame(std::move(frame),session,nullptr,true,true));
            write_title_execution(session,frame_id);
            return 0;
        } catch(const std::exception& error) {
            std::cerr<<"native archive replay error: "<<error.what()<<'\n';return 1;
        }
    }
    if((argc==5 || argc==6) && std::string_view(argv[1])=="--coordinate-live-title") {
        const auto stop_capture=[&] {
            try {atomic_text(std::filesystem::path(argv[2])/"live-stop.json",
                "{\"reason\":\"native coordinator failed\"}\n");}
            catch(const std::exception& error) {std::cerr<<"native coordinator stop request: "<<error.what()<<'\n';}
        };
        try {return coordinate_live_title(argv[2],argv[3],argv[4],argc==6?argv[5]:"");}
        catch(const Error& error) {stop_capture();std::cerr<<"native coordinator error "<<int(error.code)<<": "<<error.what()<<'\n';return 1;}
        catch(const std::exception& error) {stop_capture();std::cerr<<"native coordinator error: "<<error.what()<<'\n';return 1;}
    }
    if(argc==3 && std::string_view(argv[1])=="--title-defaults") {
        try {
            const auto state=load_title_constants_capture(argv[2]);
            for(uint32_t index:{154u,255u}) {
                std::cout<<"c"<<std::dec<<index<<":";
                for(auto word:state.vertex(index)) std::cout<<" "<<std::hex<<word;
                std::cout<<"\n";
            }
            return 0;
        } catch(const Error& error) {std::cerr<<error.what()<<"\n";return 1;}
    }
    const bool dual_fixture=argc==5 && std::string_view(argv[1])=="--dual-ui-fixture";
    const bool pass_fixture=argc==5 && std::string_view(argv[1])=="--pass-fixture";
    const bool live_clear_pass=argc==5 && std::string_view(argv[1])=="--live-clear-pass";
    const bool live_clear_stream=argc==4 && std::string_view(argv[1])=="--live-clear-stream";
    const bool live_pass=live_clear_pass || (argc==5 && std::string_view(argv[1])=="--live-pass");
    const bool live_capture=argc==5 && std::string_view(argv[1])=="--live-capture";
    const bool live_mode=live_pass || live_capture || (argc==5 && std::string_view(argv[1])=="--live-packet");
    const bool clear_mode=argc==4 && std::string_view(argv[1])=="--packet-clear";
    const bool indexed_mode=argc==4 && std::string_view(argv[1])=="--packet-indexed";
    const bool scene_live=argc==4 && std::string_view(argv[1])=="--live-scene";
    const bool scene_pair=argc==5 && std::string_view(argv[1])=="--live-scene-pair";
    const bool scene_triple=argc==6 && std::string_view(argv[1])=="--live-scene-triple";
    const bool scene_quad=argc==7 && std::string_view(argv[1])=="--live-scene-quad";
    const bool scene_pass=argc==4 && std::string_view(argv[1])=="--live-scene-pass";
    const bool scene_postfx=argc==5 && std::string_view(argv[1])=="--scene-postfx";
    const bool scene_postfx_graph=argc==6 && std::string_view(argv[1])=="--scene-postfx-graph";
    const bool scene_postfx_ui=argc==8 && std::string_view(argv[1])=="--scene-postfx-ui";
    const bool live_title_sequence=argc==5 && std::string_view(argv[1])=="--live-title-sequence";
    const bool live_title_stream=argc==4 && std::string_view(argv[1])=="--live-title-stream";
    const bool queue_mode=argc==4 && std::string_view(argv[1])=="--packet-queue";
    const bool session_mode=argc==4 && std::string_view(argv[1])=="--packet-session";
    const bool postfx_chain=argc==4 && std::string_view(argv[1])=="--postfx-chain";
    const bool postfx_compose=argc==4 && std::string_view(argv[1])=="--postfx-compose";
    const bool postfx_initial=argc==5 && std::string_view(argv[1])=="--postfx-initial";
    const bool postfx_finish=argc==6 && std::string_view(argv[1])=="--postfx-finish";
    const bool postfx_graph=argc==5 && std::string_view(argv[1])=="--postfx-graph";
    const bool packet_mode=indexed_mode || scene_live || scene_pair || scene_triple || scene_quad || scene_pass || scene_postfx || scene_postfx_graph || scene_postfx_ui || live_title_sequence || live_title_stream || postfx_chain || postfx_compose || postfx_initial || postfx_finish || postfx_graph || clear_mode || live_mode || live_clear_stream || queue_mode || session_mode || (argc==4 && std::string_view(argv[1])=="--packet");
    const bool sample_attachments=argc==5 && std::string_view(argv[1])=="--msaa-attachment-fixture";
    const bool blending=argc==5 && std::string_view(argv[1])=="--blend-fixture";
    const bool attachments=argc==5 && std::string_view(argv[1])=="--attachment-fixture";
    const bool msaa2=argc==5 && std::string_view(argv[1])=="--ui-fixture-msaa2";
    const bool ui=msaa2 || (argc==5 && std::string_view(argv[1])=="--ui-fixture");
    if(argc!=4 && !scene_pair && !scene_triple && !scene_quad && !scene_postfx && !scene_postfx_graph && !scene_postfx_ui && !live_title_sequence && !live_mode && !postfx_initial && !postfx_finish && !postfx_graph && !ui && !attachments && !blending && !sample_attachments && !pass_fixture && !dual_fixture) { std::cerr<<"usage: thps_p8_native_replay [--dual-ui-fixture|--ui-fixture|--ui-fixture-msaa2|--attachment-fixture|--blend-fixture|--msaa-attachment-fixture|--pass-fixture] vertex.spv fragment.spv output.ppm\n       thps_p8_native_replay [--packet|--packet-session|--packet-queue|--packet-clear|--packet-indexed|--live-scene] draw.ndraw output.ppm\n       thps_p8_native_replay [--postfx-chain|--postfx-compose] input.list output.ppm\n       thps_p8_native_replay --scene-postfx scene.list order146.ndraw output.ppm\n       thps_p8_native_replay --scene-postfx-graph scene.list graph.list initial.samples.bin output.ppm\n       thps_p8_native_replay --scene-postfx-ui scene.list graph.list initial.samples.bin ui.list copy.frag.spv output.ppm\n       thps_p8_native_replay --repack-title-frame input.ntf output.ntf\n       thps_p8_native_replay --repack-title-frame-f114-cull input.ntf output.ntf order raster-word corrected.spv\n       thps_p8_native_replay --inspect-title-frame frame.ntf\n       thps_p8_native_replay --verify-title-draw-shaders frame.ntf order expected-vertex.spv expected-pixel.spv\n       thps_p8_native_replay --extract-title-texture frame.ntf order texture-index mip-level output.bin\n       thps_p8_native_replay --replay-title-draw-same-input frame.ntf order before.samples.bin output.ppm\n       thps_p8_native_replay --replay-title-frame-isolated draw.ntf output.ppm\n       thps_p8_native_replay --replay-title-frame frame.ntf output.ppm [shader-source-hash replacement.spv [second-shader-source-hash second-replacement.spv]]\n       thps_p8_native_replay --replay-title-frame-isotropic frame.ntf output.ppm\n       thps_p8_native_replay --replay-title-frame-without frame.ntf output.ppm first-order last-order [mute-first-order mute-last-order]\n       thps_p8_native_replay --replay-title-frame-face frame.ntf output.ppm first-order last-order positive|negative\n       thps_p8_native_replay --replay-title-frame-depth-bias frame.ntf output.ppm first-order last-order scale\n       thps_p8_native_replay --replay-title-frame-depth-shift frame.ntf output.ppm first-order last-order x-pixels y-pixels\n       thps_p8_native_replay --replay-title-frame-through frame.ntf output.ppm last-order [depth-off|pixel-source-hash replacement.spv [pixel-source-hash replacement.spv ...]]\n       thps_p8_native_replay --replay-title-frame-sequence first.ntf second.ntf [later.ntf ...] output.ppm\n       thps_p8_native_replay --live-title-sequence first.frame second.frame output.ppm\n       thps_p8_native_replay --live-title-stream directory output.ppm\n       thps_p8_native_replay --live-scene-pair first.ndraw second.ndraw output.ppm\n       thps_p8_native_replay [--live-packet|--live-capture|--live-pass] input before.samples.bin output.ppm\n       thps_p8_native_replay --live-clear-pass input.list initial.ntc output.ppm\n       thps_p8_native_replay --live-clear-stream directory output.ppm\n       thps_p8_native_replay --title-defaults capture.bin\n"; return 2; }
    try {
        const int offset=scene_postfx_ui?4:scene_quad?3:(scene_triple || postfx_finish || scene_postfx_graph)?2:(scene_pair || scene_postfx || live_title_sequence || live_mode || postfx_initial || postfx_graph || ui || attachments || blending || sample_attachments || pass_fixture || dual_fixture)?1:0;
        std::vector<uint32_t> vs,ps;
        if(!packet_mode) { vs=load(argv[1+offset]); ps=load(argv[2+offset]); }
        auto image=live_title_sequence?render_live_title_sequence(argv[2],argv[3]):live_title_stream?render_live_title_stream(argv[2]):live_clear_stream?render_live_stream(argv[2]):postfx_chain?render_postfx_chain(argv[2]):postfx_compose?render_postfx_compose(argv[2]):postfx_initial?render_postfx_initial(argv[2],argv[3]):postfx_finish?render_postfx_finish(argv[2],argv[3],argv[4]):postfx_graph?render_postfx_graph(argv[2],argv[3]):scene_postfx_ui?render_live_scene_pass(argv[2],argv[3],argv[4],argv[5],argv[6]):scene_postfx_graph?render_live_scene_pass(argv[2],argv[3],argv[4]):scene_postfx?render_live_scene_pass(argv[2],argv[3]):scene_pass?render_live_scene_pass(argv[2]):scene_quad?render_live_scene_quad(load_draw_capture(argv[2]),load_draw_capture(argv[3]),load_draw_capture(argv[4]),load_draw_capture(argv[5])):scene_triple?render_live_scene_triple(load_draw_capture(argv[2]),load_draw_capture(argv[3]),load_draw_capture(argv[4])):scene_pair?render_live_scene_pair(load_draw_capture(argv[2]),load_draw_capture(argv[3])):live_mode?render_live_packet(argv[2],argv[3],live_pass,live_clear_pass,live_capture):dual_fixture?render_dual_ui_fixture(vs,ps):pass_fixture?render_pass_fixture(vs,ps):packet_mode?(scene_live?render_live_scene(load_draw_capture(argv[2])):indexed_mode?replay_indexed_geometry(load_draw_capture(argv[2])):clear_mode?replay_clear(load_draw_capture(argv[2])):queue_mode?replay_queue(load_draw_capture(argv[2])):session_mode?replay_session(load_draw_capture(argv[2])):render_packet(load_draw_capture(argv[2]))):sample_attachments?render_msaa_attachment_fixture(vs,ps):blending?render_blend_fixture(vs,ps):attachments?render_attachment_fixture(vs,ps):ui?render_ui_fixture(vs,ps,msaa2?2:1):render_bringup(vs,ps);
        std::ofstream out(argv[3+offset],std::ios::binary);
        out<<"P6\n"<<image.width<<' '<<image.height<<"\n255\n";
        size_t colored=0;
        for(size_t i=0;i<image.rgba.size();i+=4) {
            out.write(reinterpret_cast<const char*>(image.rgba.data()+i),3);
            colored+=bool(image.rgba[i] || image.rgba[i+1] || image.rgba[i+2]);
        }
        out.close();
        if(!out || (!packet_mode && colored==0)) throw Error(ErrorCode::readback,"Empty draw or output write failed");
        if(packet_mode) {
            std::ofstream samples(std::string(argv[3+offset])+".samples.bin",std::ios::binary);
            const auto& colors=image.samples>1?image.sample_rgba:image.rgba;
            if(colors.size()!=image.depth.size()*4) throw Error(ErrorCode::readback,"Missing packet sample output");
            for(size_t i=0;i<image.depth.size();++i) {
                samples.write(reinterpret_cast<const char*>(colors.data()+i*4),4);
                samples.write(reinterpret_cast<const char*>(image.depth.data()+i),4);
            }
            samples.close(); if(!samples) throw Error(ErrorCode::readback,"Sample output write failed");
        }
        std::cout<<"owned indexed submission complete; colored_pixels="<<colored<<'\n';
    } catch(const Error& error) { std::cerr<<"native error "<<int(error.code)<<": "<<error.what()<<'\n'; return 1; }
    return 0;
}
