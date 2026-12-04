#include "native_renderer/title_frame_archive.h"
#include "native_renderer/archive_packet_codec.h"
#include "native_renderer/capture_loader.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace thps::native_renderer;
namespace {
DrawPacket packet(DrawPacket::Abi abi,uint32_t stride,uint64_t order) {
    DrawPacket p;p.abi=abi;p.frame_id=1050;p.draw_id=order;p.resource_generation=7;
    p.width=p.height=1;p.stride=stride;p.vertices.resize(stride*3);p.indices={0,1,2};
    const float one=1.f;
    for(size_t i=0;i<p.vertices.size();i+=stride)std::memcpy(p.vertices.data()+i+12,&one,4);
    p.viewport={0,0,1,1,0,1};p.scissor={0,0,1,1};p.ndc_scale={1,-1,1,0};
    p.vertex_shader.source_hash=1;p.pixel_shader.source_hash=2;
    p.vertex_shader.source_words={13};p.pixel_shader.source_words={31};
    p.vertex_shader.spirv=p.pixel_shader.spirv={0x07230203,0x10000,0,1,0};
    p.pixel_shader.specialization={{4,17}};p.vertex_constants.resize(256);p.pixel_constants.resize(256);
    p.pixel_constants[215]={1,2,3,4};
    TexturePacket t;t.width=t.height=1;t.row_bytes=4;
    t.shared_rgba=std::make_shared<const std::vector<uint8_t>>(std::initializer_list<uint8_t>{17,31,127,255});
    p.textures.push_back(t);return p;
}
template<class Rewrite> void rewrite_packets(const std::filesystem::path& source,
    const std::filesystem::path& destination,Rewrite rewrite) {
    std::ifstream in(source,std::ios::binary);std::ofstream out(destination,std::ios::binary);
    auto read=[&]<class T>(){T value;in.read(reinterpret_cast<char*>(&value),sizeof(T));return value;};
    auto put=[&](auto value){out.write(reinterpret_cast<const char*>(&value),sizeof(value));};
    put(read.template operator()<uint64_t>());put(read.template operator()<uint64_t>());
    uint32_t count=0;for(unsigned i=0;i<3;++i){auto n=read.template operator()<uint32_t>();count+=n;put(n);}
    for(unsigned i=0;i<3;++i){auto n=read.template operator()<uint32_t>();put(n);for(uint32_t j=0;j<n;++j)put(read.template operator()<uint32_t>());}
    for(uint32_t i=0;i<count;++i) {
        auto compressed=read.template operator()<uint32_t>();auto expanded=read.template operator()<uint64_t>();auto size=read.template operator()<uint64_t>();
        std::vector<uint8_t> value(size);in.read(reinterpret_cast<char*>(value.data()),size);
        if(compressed)value=unpack_archive_words(value,expanded);
        rewrite(value,i);
        put(uint32_t(0));put(uint64_t(value.size()));put(uint64_t(value.size()));out.write(reinterpret_cast<const char*>(value.data()),value.size());
    }
    if(!in || !out)throw std::runtime_error("Archive fixture rewrite failed");
}
}
int main() {
    int failures=0;
    const auto root=std::filesystem::temp_directory_path()/("thp8-frame-archive-"+
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directory(root);
    const auto path=root/"frame.ntf";
    PreparedTitleFrame frame;
    frame.scene.push_back(packet(DrawPacket::Abi::scene_material_v1,148,102));
    frame.scene[0].textures.resize(9,frame.scene[0].textures[0]);
    frame.scene[0].initial_clear=DrawPacket::AttachmentClear{{1,2,3,4},.75f,19};
    frame.scene[0].stencil_equal=19;
    frame.scene[0].attachment_target=DrawPacket::AttachmentTarget{1,4,8};frame.scene[0].initial_clear_order=101;
    auto world=packet(DrawPacket::Abi::scene_textured_v1,28,103);
    world.vertex_shader.source_hash=0xDE49B6743186CEB8ull;world.pixel_shader.source_hash=0x15941A9C1062510Full;
    world.vertex_constants.clear();world.pixel_constants={std::array<uint32_t,4>{0x3f400000,0x3f000000,0x3fa00000,0x3f800000}};
    world.pixel_shader.specialization.clear();world.initial_clear=DrawPacket::AttachmentClear{};
    world.textures[0].max_anisotropy=4;
    world.alpha_test=true;world.alpha_compare=DrawPacket::Compare::greater;world.alpha_reference=std::bit_cast<float>(0x3f2fafb0u);
    const float clip_w=3.f;std::memcpy(world.vertices.data()+12,&clip_w,4);
    frame.scene.push_back(world);
    auto fog=packet(DrawPacket::Abi::scene_fog_v1,48,105);fog.depth_resolve_order=104;fog.samples=2;
    fog.textures.clear();fog.vertex_constants.clear();fog.pixel_shader.specialization.clear();
    fog.vertex_shader.source_hash=0xD29F793A3627368Full;fog.pixel_shader.source_hash=0x871053C761F556B8ull;
    fog.pixel_constants={{0x3f800000,0,0,0},{0,0,0xbf800000,0x40000000},
        {0,0x3f800000,0x3f800000,0x3f800000},{0,0,0,0}};
    frame.scene.push_back(fog);
    frame.postfx.push_back(packet(DrawPacket::Abi::postfx_downsample_v1,24,200));
    frame.postfx.back().postfx_source_draws=std::array<uint64_t,2>{103,0};
    frame.postfx.back().pixel_shader.source_hash=0xB483156AEF85FDEAull;
    frame.postfx.back().textures.resize(2,frame.postfx.back().textures[0]);
    frame.postfx.back().exposure_history=DrawPacket::ExposureHistory{{0x40005000,49,1000,200},
        DrawPacket::PostfxOperationIdentity{0x40005000,48,750,218}};
    frame.postfx[0].postfx_graph=DrawPacket::PostfxGraph{{0x810050,0,949},
        {DrawPacket::PostfxResolve{{0x810050,989,949},104,0x100040},{}}};
    frame.postfx[0].initial_color={1,2,3,4};frame.postfx[0].initial_depth={.25f};
    frame.ui.push_back(packet(DrawPacket::Abi::retail_ui_v1,28,300));
    for(uint32_t i=0;i<256;++i)frame.ui[0].gamma_ramp_256[i]=i*1024;
    frame.copy_pixel_spirv=frame.gamma_pixel_spirv=frame.gamma_vertex_spirv=frame.scene[0].pixel_shader.spirv;
    // Equal draw state must serialize identically even when the host object's
    // unused clear padding differs. This also exercises the live FD encoder.
    static_assert(sizeof(DrawPacket::AttachmentClear)==12 &&
                  offsetof(DrawPacket::AttachmentClear,stencil)==8);
    auto* clear_bytes=reinterpret_cast<uint8_t*>(&*frame.scene[0].initial_clear);
    std::fill(clear_bytes+9,clear_bytes+12,0xa5);
    save_title_frame_archive(frame,path);const auto copy=load_title_frame_archive(path);
    std::fill(clear_bytes+9,clear_bytes+12,0x5a);
    const auto repadded=root/"repadded.ntf";save_title_frame_archive(frame,repadded);
    const auto bytes=[](const auto& file) {
        std::ifstream in(file,std::ios::binary);
        return std::vector<char>((std::istreambuf_iterator<char>(in)),{});
    };
    if(bytes(path)!=bytes(repadded)) {
        std::cerr<<"Host clear padding changed the serialized archive\n";++failures;
    }
    if(!same_draw_packet(copy.scene[0],frame.scene[0]) ||
       !same_draw_packet(load_title_frame_archive(repadded).scene[0],frame.scene[0]))++failures;
    if(copy.scene.size()!=3||copy.postfx.size()!=1||copy.ui.size()!=1)++failures;
    if(!same_draw_packet(fog,copy.scene.at(2)))++failures;
    const auto& world_copy=copy.scene.at(1);
    if(!is_world_textured_packet(world_copy) || world_copy.vertices!=world.vertices ||
       world_copy.pixel_constants!=world.pixel_constants || !world_copy.alpha_test ||
       world_copy.alpha_compare!=DrawPacket::Compare::greater || world_copy.alpha_reference!=world.alpha_reference ||
       world_copy.textures[0].max_anisotropy!=4)++failures;
    if(copy.postfx.at(0).postfx_source_draws!=frame.postfx.at(0).postfx_source_draws)++failures;
    if(!same_draw_packet(copy.postfx.at(0),frame.postfx.at(0)))++failures;
    auto changed_history=copy.postfx.at(0);++changed_history.exposure_history->input->call;
    if(same_draw_packet(changed_history,copy.postfx.at(0)))++failures;
    const auto& material=copy.scene.at(0);
    if(material.attachment_target!=frame.scene[0].attachment_target || material.initial_clear_order!=101 ||
       material.abi!=DrawPacket::Abi::scene_material_v1||material.vertices!=frame.scene[0].vertices||
       material.pixel_constants!=frame.scene[0].pixel_constants||material.stencil_equal!=19||
       !material.initial_clear||material.initial_clear->depth!=.75f||material.initial_clear->stencil!=19||
       material.textures.size()!=9||material.pixel_shader.specialization.at(0).value!=17||
       copy.postfx[0].initial_depth!=frame.postfx[0].initial_depth||
       copy.postfx[0].initial_color!=frame.postfx[0].initial_color||
       copy.ui[0].gamma_ramp_256!=frame.ui[0].gamma_ramp_256||
       copy.gamma_pixel_spirv!=frame.gamma_pixel_spirv||copy.gamma_vertex_spirv!=frame.gamma_vertex_spirv||
       copy.copy_pixel_spirv!=frame.copy_pixel_spirv)++failures;
    const auto payload=material.textures.at(0).shared_rgba;
    if(!payload||!std::ranges::equal(*payload,frame.scene[0].textures[0].bytes())||
       material.textures.at(8).shared_rgba!=payload||copy.ui[0].textures.at(0).shared_rgba!=payload)++failures;
    // Rewrite framing to the historical FD3 layout. Its missing CPU field
    // must remain absent, never reconstructed from a nearby draw ordinal.
    const auto legacy=root/"legacy.ntf";
    {
        std::vector<size_t> texture_counts,mip_tail_bytes;
        for(const auto* phase:{&frame.scene,&frame.postfx,&frame.ui})for(const auto& p:*phase) {
            texture_counts.push_back(p.textures.size());size_t mip_bytes=0;
            for(const auto& texture:p.textures)mip_bytes+=8+texture.mips.size()*sizeof(TexturePacket::MipLevel);
            mip_tail_bytes.push_back(mip_bytes);
        }
        rewrite_packets(path,legacy,[&](auto& bytes,uint32_t i) {
            // Remove FD4 through FD12's fixed tail, FD11 dimensions, and
            // FD13's filter/count/level records, FD14's two bias factors and
            // FD15's per-texture anisotropy values and FD16's two optional
            // resolve-control presence/value pairs
            // before relabeling as FD3.
            bytes.resize(bytes.size()-216-8*texture_counts.at(i)-mip_tail_bytes.at(i));const uint64_t magic=0x33444638504854ull;std::memcpy(bytes.data(),&magic,8);
        });
    }
    auto legacy_copy=load_title_frame_archive(legacy);auto legacy_fog=fog;legacy_fog.depth_resolve_order=0;
    if(!same_draw_packet(legacy_fog,legacy_copy.scene.at(2)) || same_draw_packet(fog,legacy_copy.scene.at(2)))++failures;
    if(legacy_copy.postfx.at(0).exposure_history || legacy_copy.postfx.at(0).postfx_graph)++failures;
    auto reject=[&](auto action){try{action();++failures;}catch(const Error&) {}};
    // Budget selection changes admission only, never FA2 bytes. Both the
    // legacy maximum and an exact measured boundary must preserve the default
    // archive, including texture interning and lossless packet compression.
    constexpr uint64_t maximum_budget=2ull*1024*1024*1024;
    const auto default_bytes=bytes(path);
    const auto exact=root/"exact-budget.ntf",explicit_max=root/"maximum-budget.ntf";
    save_title_frame_archive(frame,exact,default_bytes.size());
    save_title_frame_archive(frame,explicit_max,maximum_budget);
    if(bytes(exact)!=default_bytes || bytes(explicit_max)!=default_bytes) {
        std::cerr<<"Explicit archive budget changed serialized bytes\n";++failures;
    }
    const auto reject_budget=[&](const auto& destination,uint64_t budget,ErrorCode expected) {
        try {save_title_frame_archive(frame,destination,budget);++failures;}
        catch(const Error& error) {if(error.code!=expected)++failures;}
        auto pending=destination;pending+=".pending";
        if(std::filesystem::exists(destination)||std::filesystem::exists(pending)) {
            std::cerr<<"Rejected archive budget left a final or pending file\n";++failures;
        }
    };
    // A nonexistent parent ensures invalid budgets and an unaffordable shader
    // header are rejected before even querying/opening the destination path.
    const auto absent=root/"never-created";
    for(const uint64_t budget:{uint64_t(0),uint64_t(39),maximum_budget+1,~uint64_t(0)})
        reject_budget(absent/"invalid.ntf",budget,ErrorCode::invalid_input);
    reject_budget(absent/"minimum.ntf",40,ErrorCode::backpressure); // Valid limit, insufficient shader payload budget.
    reject_budget(absent/"header.ntf",99,ErrorCode::backpressure); // Header40 + three five-word shaders60.
    if(std::filesystem::exists(absent))++failures;
    // This admits every header and all preceding packets, then refuses the
    // last record. Failure must remove the partially written pending archive.
    reject_budget(root/"one-byte-short.ntf",default_bytes.size()-1,ErrorCode::backpressure);
    // Refuse the first packet even when the complete shader header fits.
    reject_budget(root/"header-only.ntf",100,ErrorCode::backpressure);
    // FD15 has the graph but no raw controls. Decoder compatibility must not
    // invent no-clear evidence, and all other packet fields must survive.
    const auto fd15=root/"fd15.ntf";
    rewrite_packets(path,fd15,[&](auto& value,uint32_t) {
        const uint64_t magic=0x3531444638504854ull;
        value.resize(value.size()-16);std::memcpy(value.data(),&magic,8);
    });
    const auto fd15_copy=load_title_frame_archive(fd15);
    auto fd15_expected=frame.postfx[0];fd15_expected.postfx_graph->sources[0]->control.reset();
    if(!same_draw_packet(fd15_expected,fd15_copy.postfx[0]) ||
       same_draw_packet_inputs(frame.postfx[0],fd15_copy.postfx[0]))++failures;
    for(size_t i=0;i<frame.scene.size();++i)if(!same_draw_packet(frame.scene[i],fd15_copy.scene[i]))++failures;
    if(!same_draw_packet(frame.ui[0],fd15_copy.ui[0]))++failures;
    for(const auto control:{std::optional<uint32_t>{},std::optional<uint32_t>{0},
        std::optional<uint32_t>{4},std::optional<uint32_t>{0x100040},
        std::optional<uint32_t>{0x100140},std::optional<uint32_t>{0x100240},
        std::optional<uint32_t>{0xffffffff}}) {
        auto raw=frame;raw.postfx[0].postfx_graph->sources[0]->control=control;
        const auto raw_path=root/("control-"+(control?std::to_string(*control):"unknown")+".ntf");
        save_title_frame_archive(raw,raw_path);
        const auto restored=load_title_frame_archive(raw_path);
        if(!same_draw_packet(raw.postfx[0],restored.postfx[0]) ||
           restored.postfx[0].postfx_graph->sources[0]->control!=control)++failures;
    }
    // Mutate the literal FD16 tail through the real archive decoder. This
    // includes an orphan control on a packet without any postfx graph.
    for(unsigned mutation=0;mutation<5;++mutation) {
        const auto malformed=root/("control-malformed-"+std::to_string(mutation)+".ntf");
        rewrite_packets(path,malformed,[&](auto& value,uint32_t index) {
            if(index!=(mutation==3?0u:uint32_t(frame.scene.size())))return;
            const size_t tail=value.size()-16;
            auto set=[&](size_t offset,uint32_t word){std::memcpy(value.data()+tail+offset,&word,4);};
            switch(mutation) {
            case 0:set(0,2);break; // Invalid presence value.
            case 1:set(0,0);break; // Nonzero raw value with absent presence.
            case 2:set(8,1);set(12,4);break; // Source slot is absent.
            case 3:set(0,1);set(4,4);break; // Entire graph is absent.
            case 4:value.resize(value.size()-1);break;
            }
        });
        reject([&]{load_title_frame_archive(malformed);});
    }
    auto cube_frame=frame;auto& cube=cube_frame.scene[0].textures[0];
    cube.dimension=TexturePacket::Dimension::cube;cube.shared_rgba.reset();cube.rgba.resize(24);
    for(unsigned i=0;i<24;++i)cube.rgba[i]=uint8_t(i*7);
    cube_frame.scene[0].textures[1]=cube;
    save_title_frame_archive(cube_frame,root/"cube.ntf");
    const auto cube_copy=load_title_frame_archive(root/"cube.ntf");
    if(!same_draw_packet(cube_frame.scene[0],cube_copy.scene[0]) ||
       cube_copy.scene[0].textures[0].shared_rgba!=cube_copy.scene[0].textures[1].shared_rgba)++failures;
    // Partial legacy formats cannot describe six faces. They must reject
    // before opening a file, even though the complete archive accepts it.
    unsigned exporter=0;
    for(auto save:{save_scene_color_capture,save_scene_sky_capture,save_scene_textured_capture,
                  save_scene_depth_capture,save_scene_atmosphere_capture,save_scene_material_capture,save_postfx_capture}) {
        const auto path=root/("legacy-cube-"+std::to_string(exporter++));
        bool unsupported=false;
        try{save(cube_frame.scene[0],path);}catch(const Error& e){unsupported=e.code==ErrorCode::unsupported;}
        if(!unsupported || std::filesystem::exists(path) || std::filesystem::exists(path.string()+".pending"))++failures;
    }
    auto native_frame=frame;auto& native=native_frame.postfx[0];native.native_texture_mask=1;
    native.textures[0].rgba.clear();native.textures[0].shared_rgba.reset();
    save_title_frame_archive(native_frame,root/"native-input.ntf");
    const auto native_copy=load_title_frame_archive(root/"native-input.ntf");
    if(!same_draw_packet(native_copy.postfx[0],native) || !native_copy.postfx[0].textures[0].bytes().empty())++failures;
    auto startup_frame=native_frame;auto& startup=startup_frame.postfx[0];
    startup.exposure_history->native_startup=true;startup.pixel_constants.resize(2);
    startup.textures[1].shared_rgba.reset();startup.textures[1].rgba.assign(4,0);
    save_title_frame_archive(startup_frame,root/"native-startup.ntf");
    const auto startup_copy=load_title_frame_archive(root/"native-startup.ntf");
    if(!same_draw_packet(startup_copy.postfx[0],startup))++failures;
    auto legacy_policy=startup;legacy_policy.exposure_history->native_startup=false;
    if(same_draw_packet_inputs(legacy_policy,startup))++failures;
    for(unsigned change=0;change<5;++change) {
        auto invalid=startup;
        switch(change) {
        case 0:invalid.textures[1].rgba[0]=1;break;
        case 1:invalid.blend=true;break;
        case 2:invalid.color_write_mask=7;break;
        case 3:invalid.pixel_constants.pop_back();break;
        case 4:invalid.pixel_constants[0][0]=0x7f800000;break;
        }
        reject([&]{validate_packet(invalid);});
    }
    auto captured=native;captured.native_texture_mask=0;
    if(same_draw_packet_inputs(captured,native))++failures;
    reject([&]{validate_packet(captured);});
    auto conflict=native;conflict.textures[0].rgba.assign(4,255);
    reject([&]{validate_packet(conflict);});
    conflict=native;conflict.native_texture_mask=4;reject([&]{validate_packet(conflict);});
    auto bad_history=frame.postfx.at(0);bad_history.draw_id=0;
    bad_history.exposure_history->output.order=0;(*bad_history.postfx_source_draws)[0]=0;
    reject([&]{validate_packet(bad_history);});
    bad_history=frame.postfx.at(0);bad_history.exposure_history->input.reset();
    (*bad_history.postfx_source_draws)[1]=199;
    reject([&]{validate_packet(bad_history);});
    // Hand-authored framing exercises literal/run boundaries and a byte tail;
    // this expectation is independent of the compressor's output.
    const std::vector<uint8_t> source={1,2,3,4,5,6,7,8,9,10,11,12,9,10,11,12,9,10,11,12,13,14};
    const std::vector<uint8_t> packed={2,0,0,0,1,2,3,4,5,6,7,8,3,0,0,128,9,10,11,12,13,14};
    if(pack_archive_words(source)!=packed || unpack_archive_words(packed,source.size())!=source)++failures;
    for(size_t length=0;length<300;++length) {
        std::vector<uint8_t> value(length);
        for(size_t i=0;i<length;++i)value[i]=uint8_t(i*71+length);
        if(unpack_archive_words(pack_archive_words(value),length)!=value)++failures;
    }
    reject([&]{unpack_archive_words(std::vector<uint8_t>{0,0,0,0},4);});
    reject([&]{unpack_archive_words(std::vector<uint8_t>{2,0,0,128,0,0,0,0},4);});
    reject([&]{unpack_archive_words(std::vector<uint8_t>{1,0,0,128},4);});
    reject([&]{unpack_archive_words(std::vector<uint8_t>{1,0,0,0,0},4);});
    reject([&]{unpack_archive_words(std::vector<uint8_t>{0},0);});
    PreparedTitleFrame dense;
    auto snapshot=packet(DrawPacket::Abi::scene_material_v1,148,1);
    snapshot.width=1040;snapshot.height=584;snapshot.samples=2;
    snapshot.viewport={0,0,1040,584,0,1};snapshot.scissor={0,0,1040,584};
    snapshot.initial_color.resize(size_t(1040)*584*2*4);
    for(size_t i=0;i<snapshot.initial_color.size();++i)snapshot.initial_color[i]=uint8_t(17+(i%4)*31);
    snapshot.initial_depth.assign(size_t(1040)*584*2,-0.f);
    snapshot.initial_depth.back()=.75f;
    dense.scene.push_back(std::move(snapshot));
    const auto compact=root/"dense.ntf";save_title_frame_archive(dense,compact);
    const auto restored=load_title_frame_archive(compact);
    if(std::filesystem::file_size(compact)>100000 || restored.scene[0].initial_clear ||
       restored.scene[0].initial_color!=dense.scene[0].initial_color ||
       std::memcmp(restored.scene[0].initial_depth.data(),dense.scene[0].initial_depth.data(),dense.scene[0].initial_depth.size()*4))++failures;
    reject([&]{save_title_frame_archive(frame,path);});
    auto mixed=frame;mixed.ui[0].frame_id++;
    reject([&]{save_title_frame_archive(mixed,root/"mixed.ntf");});
    if(std::filesystem::exists(root/"mixed.ntf")||std::filesystem::exists(root/"mixed.ntf.pending"))++failures;
    const auto bad=root/"bad.ntf";
    const auto reset=[&]{std::filesystem::copy_file(path,bad,std::filesystem::copy_options::overwrite_existing);};
    reset();std::filesystem::resize_file(bad,std::filesystem::file_size(bad)-1);
    reject([&]{load_title_frame_archive(bad);});
    reset();{std::ofstream out(bad,std::ios::binary|std::ios::app);out.put(0);}
    reject([&]{load_title_frame_archive(bad);});
    reset();{std::fstream out(bad,std::ios::binary|std::ios::in|std::ios::out);
        out.seekp(16);const uint32_t excessive=4097;out.write(reinterpret_cast<const char*>(&excessive),4);}
    reject([&]{load_title_frame_archive(bad);});
    reset();{std::fstream out(bad,std::ios::binary|std::ios::in|std::ios::out);
        out.seekp(28);const uint32_t excessive=262145;out.write(reinterpret_cast<const char*>(&excessive),4);}
    reject([&]{load_title_frame_archive(bad);});
    std::ifstream layout(path,std::ios::binary);layout.seekg(28);
    for(unsigned i=0;i<3;++i){uint32_t words=0;layout.read(reinterpret_cast<char*>(&words),4);layout.seekg(words*4,std::ios::cur);}
    const auto packet_offset=layout.tellg();
    const auto corrupt=[&](std::streamoff offset,const auto& value) {
        reset();std::fstream out(bad,std::ios::binary|std::ios::in|std::ios::out);
        out.seekp(packet_offset+offset);out.write(reinterpret_cast<const char*>(&value),sizeof(value));out.close();
        reject([&]{load_title_frame_archive(bad);});
    };
    corrupt(0,uint32_t(2)); // Unknown packet encoding.
    corrupt(4,uint64_t(128*1024*1024+1)); // Reject expansion before allocation.
    corrupt(12,uint64_t(128*1024*1024+1)); // Stored bytes also remain bounded.
    corrupt(20,uint32_t(0)); // A zero-length word block cannot make progress.
    std::filesystem::remove_all(root);
    std::cout<<"native title frame archive failures="<<failures<<'\n';return failures?1:0;
}
