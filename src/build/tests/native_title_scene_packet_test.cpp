#include "native_renderer/title_scene_packet.h"
#include "native_renderer/title_scene_archive.h"
#include <unistd.h>
#include "native_renderer/title_fog_input.h"
#include "native_renderer/title_scene_passes.h"
#include "native_renderer/scene_color_capture_adapter.h"
#include "native_renderer/renderer.h"
#include <bit>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <tuple>
using namespace thps::native_renderer;
namespace {
// Exercise original-input retention against every successful authored adapter
// fixture below. Reloading must regenerate the entire packet (or no-op), not
// merely reproduce a serialization round trip of already clipped geometry.
TitleSceneArchiveEntry archive_roundtrip(const TitleSceneInputs& in,const TitleScenePacketResult& expected) {
    struct Archive {
        std::filesystem::path root;
        std::unique_ptr<TitleSceneArchiveWriter> writer;
        uint32_t token=0;
        Archive() {
            auto pattern=(std::filesystem::temp_directory_path()/"thp8-scene-packet-XXXXXX").string();
            if(!mkdtemp(pattern.data()))throw std::runtime_error("archive fixture directory");
            root=pattern;writer=std::make_unique<TitleSceneArchiveWriter>(root/"inputs",16*1024*1024);
        }
        ~Archive() {
            std::cout<<"scene input reconstruction cases="<<token<<'\n';
            writer.reset();std::error_code e;std::filesystem::remove_all(root,e);
        }
    };
    static Archive archive;
    auto original=in;
    if(!original.frame.device)original.frame={0x1234,41};
    if(!original.operation)original.operation=TitleOperationIdentity{original.frame,1,1,0x823B4710,0};
    original.packet=expected.packet?std::make_shared<const DrawPacket>(*expected.packet):nullptr;
    original.no_op=expected.no_op;
    const auto token=++archive.token;
    return load_title_scene_archive_entry(archive.writer->save(original,109,token,token));
}
TitleScenePacketResult archive_checked_prepare(const TitleSceneInputs& in) {
    auto expected=prepare_title_scene_packet(in);
    auto loaded=archive_roundtrip(in,expected);
    auto rebuilt=prepare_title_scene_packet(loaded.inputs);
    if(loaded.had_packet!=bool(expected.packet) || rebuilt.no_op!=expected.no_op ||
       bool(rebuilt.packet)!=bool(expected.packet) ||
       (rebuilt.packet && !same_draw_packet(*rebuilt.packet,*expected.packet)))
        throw std::runtime_error("archived original inputs changed adapter output");
    return expected;
}
TitleSceneInputs input() {
    TitleSceneInputs in;in.primitive=6;in.index_element=2;in.index_count=4;
    in.viewport.viewport={0,0,64,32,0,1};
    in.viewport.ndc_scale={1,-1,1};
    in.raster.set(TitleRasterState::surface,0x10040);in.raster.set(TitleRasterState::color_target,0);in.raster.set(TitleRasterState::depth_target,64);
    in.raster.set(TitleRasterState::color_mask,15);in.raster.set(TitleRasterState::depth_control,0x700736);
    in.raster.set(TitleRasterState::color_control,0x87000004);in.raster.set(TitleRasterState::mode_control,4);
    in.raster.set(TitleRasterState::blend_control,0x10001);
    in.raster.set(TitleRasterState::alpha_reference,0);
    in.raster.set(TitleRasterState::clip_control,0x80000);in.raster.set(TitleRasterState::vte_control,0x43f);
    in.raster.set(TitleRasterState::raster_control,0x218006);
    in.indices.bytes={0,0,0,1,0,2,0,3};
    in.index_sequence=prepare_title_scene_indices(in.indices.bytes,6,2,1,0x7fff,0,0,0,65535);
    in.vertices[1].bytes.resize(80);
    auto positions=std::make_shared<TitleScenePositions>();positions->stride=20;
    positions->values={{{-.5f,-.5f,.5f}},{{.5f,-.5f,.5f}},{{-.5f,.5f,.5f}},{{.5f,.5f,.5f}}};in.positions=positions;
    auto attributes=std::make_shared<TitleSceneAttributes>();attributes->strides[1]=20;attributes->counts[1]=4;in.attributes=attributes;
    auto shaders=std::make_shared<TitleSceneShaderPair>();shaders->vertex_file="scene_color.vert.spv";shaders->pixel_file="scene_color.frag.spv";
    shaders->vertex.source_hash=1;shaders->pixel.source_hash=2;
    shaders->vertex.spirv=shaders->pixel.spirv={0x07230203,0x10000,0,1,0};in.shaders=shaders;
    std::array<uint32_t,4> color={0x3e800000,0x3f000000,0x3f400000,0x3f800000};in.shader_state.constants.write(0,color);
    for(uint32_t row=0;row<4;++row) {std::array<uint32_t,4> v{};v[row]=0x3f800000;in.shader_state.constants.write((224+row)*4,v);}
    return in;
}
SceneColorCapture oracle(const TitleSceneInputs& in) {
    SceneColorCapture c;c.frame=72;c.order=191;c.vertex_shader_hash=1;c.pixel_shader_hash=2;
    c.primitive=6;c.index_element_size=2;c.vertex_fetch=95;c.viewport={0,0,64,32,0,1};
    c.color_mask=15;c.depth_control=0x700736;c.color_control=0x87000004;c.mode_control=4;c.blend_control=0x10001;
    c.clip_control=0x80000;c.vte_control=0x43f;
    c.guest_indices={0,0,0,1,0,2,0,3};
    // Independent raw geometry path, without prepared positions or indices.
    for(const auto& p:in.positions->values) {
        for(auto f:p) {auto w=std::bit_cast<uint32_t>(f);for(int shift=24;shift>=0;shift-=8)c.guest_vertices.push_back(w>>shift);}
        c.guest_vertices.insert(c.guest_vertices.end(),8,0);
    }
    for(auto i:{0u,224u,225u,226u,227u})c.vertex_constants[i]=in.shader_state.constants.vertex(i);
    return c;
}
}
int main() {try {
    unsigned cases=0,failed=0;
    auto check=[&](bool v,const char* label){++cases;if(!v){++failed;std::cerr<<label<<'\n';}};
    auto rejects=[&](auto fn,const char* label){bool rejected=false;try{fn();}catch(const Error&){rejected=true;}check(rejected,label);};
    const auto limit=title_scene_queue_component_limit;
    check(title_scene_queue_fits(40*1024*1024,44*1024*1024,8*1024*1024,3*1024*1024),"measured CPU interval fits independent budgets");
    check(title_scene_queue_fits(56*1024*1024,67*1024*1024,10*1024*1024,5*1024*1024),"dense Funpark interval fits independent budgets");
    check(title_scene_queue_fits(limit,limit,0,0),"exact independent capacity");
    check(!title_scene_queue_fits(limit,0,1,0) && !title_scene_queue_fits(0,limit,0,1),"neither component may borrow the other budget");
    check(!title_scene_queue_fits(SIZE_MAX,0,1,0),"capacity arithmetic cannot underflow");
    auto in=input();auto early=*archive_checked_prepare(in).packet;
    auto late=adapt_scene_color_capture(oracle(in),in.shaders->vertex,in.shaders->pixel);
    late.attachment_target=DrawPacket::AttachmentTarget{0x10040,0,64};
    auto bound=bind_title_scene_packet(early,late);
    check(bound.frame_id==72 && bound.draw_id==191 && early.frame_id==1 && early.draw_id==1,"identity remains unbound until join");
    check(bound.initial_clear && bound.initial_color.capacity()==0 && bound.initial_depth.capacity()==0,"compact explicit attachments release memory");
    compact_title_scene_packet(late);check(same_draw_packet(bound,late),"CPU conversion matches independent legacy geometry oracle");
    {
        // The index alone has named three different slots for one disagreement.
        // A descriptor and a byte count per slot is what distinguishes "the two
        // sides hold different bytes" from "they hold the same bytes in
        // different slots", so pin that the detail carries both lists.
        DrawPacket a{},b{};
        b.textures.resize(2);b.textures[0].width=b.textures[0].height=4;
        b.textures[0].row_bytes=16;b.textures[0].rgba.assign(64,0x11);
        a.textures=b.textures;
        a.textures[0].width=a.textures[0].height=1;a.textures[0].row_bytes=4;
        a.textures[0].rgba.assign(4,0);
        const std::string detail=draw_packet_input_difference(a,b);
        check(detail.starts_with("texture[0]:width ") &&
            detail.find("prepared=[0:1x1/4/f0/d0/b4")!=std::string::npos &&
            detail.find("] oracle=[")!=std::string::npos,"texture difference names every slot on both sides");
    }
    {
        auto separate=late;separate.attachment_target.reset();
        check(same_draw_packet(bind_title_scene_packet(early,separate,0,late.attachment_target),bound),
            "separate GPU target oracle retains the same CPU packet without a legacy attachment copy");
        separate.vertices[0]^=1;
        rejects([&]{bind_title_scene_packet(early,separate,0,late.attachment_target);},"separate target proof cannot hide changed draw inputs");
        auto wrong=*late.attachment_target;wrong.depth++;
        rejects([&]{bind_title_scene_packet(early,late,0,wrong);},"conflicting target oracles cannot select a convenient value");
    }
    check(title_scene_packet_bytes(early)<8192,"bounded prepared fixture payload");
    {
        auto material=input();auto shaders=std::make_shared<TitleSceneShaderPair>(*material.shaders);
        shaders->vertex_file="scene_textured.vert.spv";shaders->pixel_file="scene_material_b994.frag.spv";
        shaders->vertex.source_hash=0x8ACF7AAA9CA51833ull;shaders->pixel.source_hash=0xB994B31B816FDB77ull;
        shaders->asset_mask=1;material.shaders=shaders;material.vertex_resources.edit().vertices={{95,6}};
        auto positions=std::make_shared<TitleScenePositions>(*material.positions);positions->stride=24;material.positions=positions;
        material.vertices[1].bytes.resize(96);
        auto attributes=std::make_shared<TitleSceneAttributes>();attributes->strides[1]=24;attributes->counts[1]=4;
        for(auto [offset,format,value]:{
            std::tuple{4,6,std::array<float,4>{.25f,.5f,.75f,0.f}},
            std::tuple{5,31,std::array<float,4>{.75f,.25f,0.f,0.f}}}) {
            TitleSceneAttribute field;field.declaration.fetch=95;field.declaration.offset_words=offset;
            field.declaration.format=format;field.values.assign(4,value);attributes->fields.push_back(std::move(field));
        }
        material.attributes=attributes;
        for(uint32_t row=0;row<512;++row)material.shader_state.constants.write(row*4,std::array<uint32_t,4>{});
        for(uint32_t row=0;row<4;++row) {std::array<uint32_t,4> v{};v[row]=0x3f800000;material.shader_state.constants.write((224+row)*4,v);}
        material.shader_state.constants.write(0,std::array<uint32_t,4>{0x3f000000,0,0,0});
        material.shader_state.constants.write(255*4,std::array<uint32_t,4>{0xbf000000,0,0,0});
        const std::array<uint32_t,4> tint={0x3e800000,0x3f000000,0x3f400000,0x3f800000};
        material.shader_state.constants.write(256*4,tint);
        material.raster.set(TitleRasterState::color_control,0x8700000c);
        material.raster.set(TitleRasterState::alpha_reference,0x3e000000);
        material.raster.set(TitleRasterState::blend_control,0x07060706);
        auto texture=std::make_shared<TitleTextureSnapshot>();texture->layout.texture.width=texture->layout.texture.height=1;
        texture->layout.texture.row_bytes=4;texture->texture.rgba={23,45,67,89};material.textures[0]=texture;
        auto packet=*archive_checked_prepare(material).packet;
        float z=0,u=0,v=0;std::memcpy(&z,packet.vertices.data()+8,4);
        std::memcpy(&u,packet.vertices.data()+20,4);std::memcpy(&v,packet.vertices.data()+24,4);
        check(packet.abi==DrawPacket::Abi::scene_material_v1 && packet.stride==148 && packet.indices.size()==6 && z==.25f && u==.25f && v==.75f,
            "shared textured vertex shader selects the source-pair material adapter and retains its clip depth bias");
        check(packet.textures.size()==1 && packet.textures[0].bytes()[0]==23 && packet.pixel_constants[0]==tint &&
            packet.alpha_test && packet.alpha_reference==.125f && packet.blend && packet.depth_test && packet.depth_write,
            "CPU biased material retains owned texture, tint, alpha, blend and depth state");
        {
            auto outside=material;
            auto shifted=std::make_shared<TitleScenePositions>(*material.positions);
            for(auto& vertex:shifted->values)vertex[0]+=3;
            outside.positions=shifted;
            const auto clipped=prepare_title_scene_packet(outside);
            auto retained=archive_roundtrip(outside,clipped);
            check(!clipped.packet && clipped.no_op==TitleSceneNoOpReason::fully_clipped_environment,
                "outside environment geometry qualifies as a clipped no-op");
            retained.inputs.viewport.ndc_offset[0]=-3;
            outside.viewport.ndc_offset[0]=-3;
            const auto restored=prepare_title_scene_packet(retained.inputs);
            const auto direct=prepare_title_scene_packet(outside);
            check(restored.packet && direct.packet && same_draw_packet(*restored.packet,*direct.packet),
                "original-input archive recovers discarded geometry after changing NDC clipping");
        }
        auto sampler_material=material;
        auto mip_texture=std::make_shared<TitleTextureSnapshot>(*texture);
        mip_texture->layout.texture.width=mip_texture->layout.texture.height=2;
        mip_texture->layout.texture.row_bytes=8;
        mip_texture->layout.texture.min_filter=TexturePacket::Filter::linear;
        mip_texture->layout.texture.mag_filter=TexturePacket::Filter::linear;
        mip_texture->texture.rgba.resize(20,23);
        mip_texture->texture.mips.push_back({1,1,4,16});
        sampler_material.textures[0]=mip_texture;
        sampler_material.fetch_words[3]=(1u<<19)|(1u<<21)|(1u<<23);
        sampler_material.anisotropic_override=3;
        const auto overridden=*archive_checked_prepare(sampler_material).packet;
        check(overridden.textures[0].max_anisotropy==4 &&
            overridden.textures[0].mip_filter==TexturePacket::Filter::linear,
            "ordinary scene material mirrors the SDK anisotropy override");
        sampler_material.anisotropic_override=0;
        const auto disabled=*archive_checked_prepare(sampler_material).packet;
        check(disabled.textures[0].max_anisotropy==1,
            "ordinary scene material honors the SDK isotropic override");
        auto clipped_material=material;
        auto clipped_shaders=std::make_shared<TitleSceneShaderPair>(*shaders);
        clipped_shaders->vertex_file="scene_material_a302.vert.spv";
        clipped_shaders->pixel_file="scene_material_b866.frag.spv";
        clipped_shaders->vertex.source_hash=0xA302D8E66E30062Cull;
        clipped_shaders->pixel.source_hash=0xB866EEB4542EC5FCull;
        clipped_material.shaders=clipped_shaders;
        clipped_material.raster.set(TitleRasterState::index_offset,0);
        clipped_material.vertex_resources.edit().vertices={{94,6},{95,6}};
        clipped_material.vertices[0].bytes.resize(96);
        auto clipped_attributes=std::make_shared<TitleSceneAttributes>();
        clipped_attributes->strides={24,24};
        clipped_attributes->counts={4,4};
        const auto add_field=[&](uint32_t fetch,int32_t offset,uint32_t format) {
            TitleSceneAttribute field;field.declaration.fetch=fetch;
            field.declaration.offset_words=offset;field.declaration.format=format;
            field.values.resize(4);clipped_attributes->fields.push_back(std::move(field));
        };
        add_field(94,0,6);
        for(int32_t offset=1;offset<=5;++offset)add_field(94,offset,31);
        for(int32_t offset=3;offset<=5;++offset)add_field(95,offset,16);
        clipped_material.attributes=clipped_attributes;
        for(uint32_t base:{144u,148u,220u})for(uint32_t row=0;row<4;++row) {
            std::array<uint32_t,4> v{};v[row]=0x3f800000;
            clipped_material.shader_state.constants.write((base+row)*4,v);
        }
        const auto material_texture=[](TexturePacket::Format format,uint32_t bytes) {
            auto snapshot=std::make_shared<TitleTextureSnapshot>();
            snapshot->layout.texture.width=snapshot->layout.texture.height=4;
            snapshot->layout.texture.row_bytes=bytes;
            snapshot->layout.texture.format=format;
            snapshot->texture.rgba.resize(bytes,23);
            return snapshot;
        };
        clipped_material.textures[0]=material_texture(TexturePacket::Format::bc5_unorm,16);
        for(uint32_t slot:{1u,2u,13u})
            clipped_material.textures[slot]=material_texture(TexturePacket::Format::bc1_rgba,8);
        // The authored material family stages the fetches its recipe mask names. The literal
        // {0,1,2,13} that stood here asked for fetch 13 whatever the recipe said, so a guest
        // that had bound something at 13 while no shader sampled it made asset() refuse and
        // name a missing asset for a slot the program never reads. scene_material_7410's mask
        // is 0x7f and its fragment declares fetches 0..6 with no mention of 13. Against the
        // literal this case refuses; against the mask it stages 0,1,2,3 and does not.
        {
            auto derived=clipped_material;
            auto derived_shaders=std::make_shared<TitleSceneShaderPair>(*clipped_material.shaders);
            derived_shaders->asset_mask=0x000fu;
            derived.shaders=derived_shaders;
            derived.textures[13]=nullptr;
            // The guest bound something at 13 even though nothing samples it. That single
            // fact is what turned a literal slot into an "unavailable asset" refusal.
            derived.fetch_words[13*6]=0x10000u;
            // These two are what archive_checked_prepare fills in; without them the packet
            // no-ops on the absent frame before any texture is considered.
            derived.frame={0x1234,41};
            derived.operation=TitleOperationIdentity{derived.frame,1,1,0x823B4710,0};
            bool refused=false;TitleScenePacketResult derived_packet;
            try {derived_packet=prepare_title_scene_packet(derived);}
            catch(const std::exception& error) {refused=true;std::cerr<<"mask-derived material: "<<error.what()<<'\n';}
            // The staging runs before the adapter, so the refusal this covers is the one
            // asset() throws while the packet is being built - not a clipping outcome. The
            // fixture's position bytes leave the polygon clipped, which is why this asserts
            // the absence of a refusal rather than the presence of a packet: against the old
            // literal the same fixture throws here, naming a missing asset for fetch 13.
            check(!refused,
                "authored material stages the recipe mask's fetches, not a literal naming one it omits");
        }
        auto outside=std::make_shared<TitleScenePositions>(*clipped_material.positions);
        for(auto& p:outside->values)p[0]+=4;
        clipped_material.positions=outside;
        const auto clipped=archive_checked_prepare(clipped_material);
        check(!clipped.packet && clipped.no_op==TitleSceneNoOpReason::fully_clipped_material,
            "finite fully clipped material has an explicit no-op outcome");
    }
    {
        auto layered=input();layered.viewport.scissor_extent={64,32};
        auto shaders=std::make_shared<TitleSceneShaderPair>(*layered.shaders);
        shaders->vertex_file="scene_material_96b1.vert.spv";shaders->pixel_file="scene_material_5826.frag.spv";
        shaders->vertex.source_hash=0x96B14AFDAFF78D48ull;shaders->pixel.source_hash=0x58263FD92B58CFD7ull;
        shaders->asset_mask=7;layered.shaders=shaders;layered.vertex_resources.edit().vertices={{95,12}};
        auto positions=std::make_shared<TitleScenePositions>(*layered.positions);positions->stride=48;layered.positions=positions;
        layered.vertices[1].bytes.resize(192);
        auto attrs=std::make_shared<TitleSceneAttributes>();attrs->strides[1]=48;attrs->counts[1]=4;
        for(int32_t offset=3;offset<12;++offset) {
            TitleSceneAttribute field;field.declaration.fetch=95;field.declaration.offset_words=offset;
            field.declaration.format=offset==3?16:offset==4?6:31;field.values.resize(4);attrs->fields.push_back(field);
        }
        layered.attributes=attrs;
        for(uint32_t row=0;row<512;++row)layered.shader_state.constants.write(row*4,std::array<uint32_t,4>{});
        for(uint32_t base:{144u,148u,216u,220u,224u})for(uint32_t row=0;row<4;++row) {
            std::array<uint32_t,4> v{};v[row]=0x3f800000;layered.shader_state.constants.write((base+row)*4,v);
        }
        for(unsigned slot=0;slot<3;++slot) {
            auto texture=std::make_shared<TitleTextureSnapshot>();texture->layout.texture.width=texture->layout.texture.height=1;
            texture->layout.texture.row_bytes=4;texture->texture.rgba={255,255,255,255};layered.textures[slot]=texture;
        }
        layered.raster.set(TitleRasterState::raster_control,0x218003);
        const auto culled=archive_checked_prepare(layered);
        check(!culled.packet && culled.no_op==TitleSceneNoOpReason::fully_clipped_environment,
            "5826 fully culled source inputs roundtrip with qualified no-op");
        layered.raster.set(TitleRasterState::raster_control,0x218000);
        check(archive_checked_prepare(layered).packet.has_value(),"5826 cull-disabled source inputs still prepare");
    }
    for(unsigned kind=0;kind<8;++kind) {
        auto bad=late;
        switch(kind) {
        case 0:bad.vertices[0]^=1;break;
        case 1:bad.indices[0]^=1;break;
        case 2:bad.pixel_shader.source_words.edit().push_back(1);break;
        case 3:bad.color_write_mask^=1;break;
        case 4:bad.viewport[0]=-0.f;break;
        case 5:bad.resource_generation++;break;
        case 6:bad.initial_clear->depth=0;break;
        case 7:bad.initial_clear.reset();break;
        }
        rejects([&]{bind_title_scene_packet(early,bad);},"changed oracle input rejected");
    }
    auto ordered=in;ordered.frame={0x40000000,10};
    ordered.operation=TitleOperationIdentity{ordered.frame,77,191,0x823B4710,0};
    auto cpu_ordered=*archive_checked_prepare(ordered).packet;
    auto cpu_bound=bind_title_scene_packet(cpu_ordered,late,ordered.operation->order);
    check(cpu_ordered.draw_id==191 && cpu_bound.draw_id==191 && cpu_bound.frame_id==72,"CPU ordinal survives preparation and binding");
    auto moved=late;++moved.draw_id;
    rejects([&]{bind_title_scene_packet(cpu_ordered,moved,191);},"oracle cannot replace an independently assigned CPU ordinal");
    rejects([&]{bind_title_scene_packet(cpu_ordered,late,192);},"CPU identity must match prepared packet");
    {
        auto initialized=ordered;initialized.preceding_clear=TitleSceneClearDependency{};
        auto& clear=initialized.preceding_clear->clear;
        clear.operation={ordered.frame,76,190,0x823BA7D8,0};
        clear.input.flags=63;clear.input.target=0;clear.input.bounds={0,0,64,32};
        clear.input.bias=.5f;clear.input.depth=0;clear.input.stencil=173;clear.input.color={0,1,0,1};
        clear.words[TitleClearInputs::surface]=0x10040;clear.words[TitleClearInputs::depth]=64;
        clear.viewport.scissor_extent={64,32};
        auto prepared=*archive_checked_prepare(initialized).packet;
        check(prepared.initial_clear_order==190 && prepared.initial_clear->depth==0 &&
            prepared.initial_clear->stencil==173 && prepared.initial_clear->color==std::array<uint8_t,4>{0,255,0,255},
            "CPU preparation owns nondefault color, depth, stencil and clear identity before late binding");
        auto independent=late;
        bind_title_clear_initialization(independent,clear,ordered.frame,0x10040,0,64);
        const auto joined=bind_title_scene_packet(prepared,independent,191);
        check(same_draw_packet(joined,independent),"independently initialized late oracle matches the CPU-owned packet");
        initialized.preceding_clear.reset();
        check(prepared.initial_clear_order==190 && prepared.initial_clear->stencil==173,"prepared clear does not borrow mutable CPU history");
        for(unsigned kind=0;kind<8;++kind) {
            auto bad=independent;
            switch(kind) {
            case 0:bad.initial_clear_order=0;break;case 1:bad.initial_clear_order--;break;
            case 2:bad.initial_clear->color[1]--;break;case 3:bad.initial_clear->stencil++;break;
            case 4:bad.initial_clear->depth=-0.f;break;case 5:bad.initial_clear.reset();break;
            case 6:bad.initial_color.push_back(0);break;case 7:bad.initial_depth.push_back(0);break;
            }
            rejects([&]{bind_title_scene_packet(prepared,bad,191);},"late oracle cannot drop or change CPU clear ownership");
        }
        rejects([&]{bind_title_scene_packet(cpu_ordered,independent,191);},"late clear cannot supply missing CPU initialization");
    }
    {
        auto clipped=ordered;auto shaders=std::make_shared<TitleSceneShaderPair>(*clipped.shaders);
        shaders->vertex.source_hash=0xD29F793A3627368Full;shaders->pixel.source_hash=0x12F19B8755C3166Eull;clipped.shaders=shaders;
        for(auto row:{0u,1u,2u,3u,4u,177u,178u,254u,255u})
            clipped.shader_state.constants.write(row*4,std::array<uint32_t,4>{0x3f000000,0x3f000000,0x3f000000,0x3f000000});
        clipped.shader_state.constants.write((256u+255u)*4,std::array<uint32_t,4>{0,0,0,0});
        auto d29f=archive_checked_prepare(clipped);
        check(d29f.packet && d29f.packet->abi==DrawPacket::Abi::scene_color_v1 && d29f.packet->stride==32,
            "D29F base color is prepared from the CPU-owned shader constants");
        if(d29f.packet && !d29f.packet->vertices.empty()) {
            std::array<float,4> position{};std::memcpy(position.data(),d29f.packet->vertices.data(),16);
            std::array<float,4> rgba{};std::memcpy(rgba.data(),d29f.packet->vertices.data()+16,16);
            check(position==std::array<float,4>{-.5f+1.f/64.f,-.5f-1.f/32.f,.5f,1.f},
                "D29F base color retains homogeneous W and applies the Xenos half-pixel offset");
            check(std::all_of(rgba.begin(),rgba.end(),[](float value){return std::isfinite(value);}) &&
                rgba!=std::array<float,4>{.5f,.5f,.5f,.5f},
                "D29F base color exports recovered scattering instead of c0 placeholder color");
        }
        clipped.raster.set(TitleRasterState::raster_control,0x218006);
        auto positions=std::make_shared<TitleScenePositions>(*clipped.positions);
        for(auto& p:positions->values)p[0]+=4;clipped.positions=positions;
        auto result=archive_checked_prepare(clipped);
        check(result.packet && result.packet->stride==32 && result.packet->indices.size()==clipped.index_sequence->triangles.size()*3,
            "D29F base color preserves original triangles for GPU clipping");
        auto late_input=oracle(clipped);late_input.vertex_shader_hash=shaders->vertex.source_hash;
        late_input.pixel_shader_hash=shaders->pixel.source_hash;late_input.raster_control=0x218006;
        for(auto row:{1u,2u,3u,4u,177u,178u,254u,255u})late_input.vertex_constants[row]=clipped.shader_state.constants.vertex(row);
        late_input.pixel_constant255=clipped.shader_state.constants.pixel(255);
        const auto late_packet=prepare_scene_color_capture(late_input,shaders->vertex,shaders->pixel);
        check(late_packet && late_packet->stride==32 && late_packet->indices==result.packet->indices,
            "independent raw geometry oracle agrees on D29F GPU clipping topology");
        auto changed=clipped;
        for(auto field:{TitleRasterState::color_control,TitleRasterState::clip_control,TitleRasterState::vte_control,TitleRasterState::raster_control}) {
            changed=clipped;changed.raster.set(field,clipped.raster.get(field)^8);
            rejects([&]{archive_checked_prepare(changed);},"unsupported D29F raster state remains rejected");
        }
        for(auto value:{std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity(),std::numeric_limits<float>::max()}) {
            changed=clipped;auto invalid=std::make_shared<TitleScenePositions>(*positions);
            for(auto& p:invalid->values)p={value,value,value};changed.positions=invalid;
            changed.shader_state.constants.write(224*4,std::array<uint32_t,4>{0x40000000,0,0,0});
            rejects([&]{archive_checked_prepare(changed);},"nonfinite or overflowing D29F transform remains rejected");
        }
        changed=clipped;changed.positions=ordered.positions;
        check(archive_checked_prepare(changed).packet.has_value(),"moving the same supported geometry inside still produces a writing draw");
    }
    {
        auto color=input();auto shaders=std::make_shared<TitleSceneShaderPair>(*color.shaders);
        shaders->vertex.source_hash=0x0F30F0B79B26A1D5ull;shaders->pixel.source_hash=0x2083547B9A88B49Cull;color.shaders=shaders;
        auto positions=std::make_shared<TitleScenePositions>(*color.positions);positions->stride=28;color.positions=positions;
        auto attributes=std::make_shared<TitleSceneAttributes>(*color.attributes);attributes->strides[1]=28;color.attributes=attributes;
        color.vertices[1].bytes.resize(112);color.raster.set(TitleRasterState::blend_control,0x07060706);
        rejects([&]{archive_checked_prepare(color);},"constant-color family requires owned pixel c255");
        color.shader_state.constants.write((256+255)*4,std::array<uint32_t,4>{0x3e000000,0,0,0});
        auto packet=*archive_checked_prepare(color).packet;
        float red=0;std::memcpy(&red,packet.vertices.data()+12,4);check(red==.125f,
            "CPU constant-color recipe consumes pixel c255 rather than vertex c0");
        color.raster.set(TitleRasterState::color_control,0x8700000c);
        color.raster.set(TitleRasterState::alpha_reference,0x3b808081);
        auto outside=std::make_shared<TitleScenePositions>(*positions);
        for(auto& p:outside->values)p[0]+=4;
        for(uint32_t faces=0;faces<8;++faces) {
            color.raster.set(TitleRasterState::raster_control,0x218000|faces);
            color.positions=outside;const auto clipped=archive_checked_prepare(color);
            check(!clipped.packet && clipped.no_op==TitleSceneNoOpReason::fully_clipped_color,
                "culling and winding cannot restore a fully clipped alpha-tested color draw");
            color.positions=positions;const auto visible=archive_checked_prepare(color);
            check(visible.packet && visible.no_op==TitleSceneNoOpReason::none && visible.packet->alpha_test &&
                visible.packet->alpha_reference==std::bit_cast<float>(0x3b808081u),
                "same state with visible geometry retains its alpha-tested writing packet");
        }
        color.positions=outside;color.raster.set(TitleRasterState::raster_control,0x218000);
        for(uint32_t bit=3;bit<32;++bit) {
            auto unsupported=color;unsupported.raster.set(TitleRasterState::raster_control,0x218000^(1u<<bit));
            rejects([&]{archive_checked_prepare(unsupported);},"other raster bits cannot qualify a clipped no-op");
        }
        color.raster.set(TitleRasterState::alpha_reference,0x7fc00000);
        rejects([&]{archive_checked_prepare(color);},"nonfinite alpha reference still rejects before clipping");
    }
    {
        auto fog=input();fog.frame={0x40000000,10};
        fog.operation=TitleOperationIdentity{fog.frame,30,8,0x823B4710,0};
        fog.preceding_resolve=TitleResolveInputs{};
        auto& resolve=*fog.preceding_resolve;resolve.operation={fog.frame,29,7,0x823BC4B8,0};
        resolve.bounds={0,0,64,32};
        fog.raster.set(TitleRasterState::surface,0x10040);fog.raster.set(TitleRasterState::depth_target,64);
        const std::array<uint32_t,6> fetch={0x80804802,0x100096,(31u<<13)|63u,(2888u<<1)|(1u<<19)|(1u<<21),3,512};
        std::copy(fetch.begin(),fetch.end(),fog.fetch_words.begin());
        resolve.words={0x10040,64,0,4,0x100000,770,(32u<<16)|64u,0,0,0,0,0,0,(32u<<16)|64u,0x10000,0x300};
        auto shaders=std::make_shared<TitleSceneShaderPair>(*fog.shaders);shaders->vertex_file="scene_fog.vert.spv";
        shaders->vertex.source_hash=0xD29F793A3627368Full;shaders->pixel.source_hash=0x871053C761F556B8ull;fog.shaders=shaders;
        for(auto row:{0u,1u,2u,3u,4u,177u,178u,254u,255u})
            fog.shader_state.constants.write(row*4,std::array<uint32_t,4>{0x3f000000,0x3f000000,0x3f000000,0x3f000000});
        for(auto row:{0u,152u,153u,255u})
            fog.shader_state.constants.write((256+row)*4,std::array<uint32_t,4>{0x3f000000,0x3f000000,0x3f000000,0x3f000000});
        auto packet=*archive_checked_prepare(fog).packet;
        check(packet.depth_resolve_order==7 && packet.draw_id==8 && packet.textures.empty(),"CPU fog links resolve before publication without guest depth bytes");
        auto late=packet;late.frame_id=72;
        check(bind_title_scene_packet(packet,late,8).depth_resolve_order==7,"CPU resolve dependency survives exact late binding");
        late.depth_resolve_order=0;
        rejects([&]{bind_title_scene_packet(packet,late,8);},"late adapter cannot drop CPU dependency");
        auto missing=fog;missing.preceding_resolve.reset();
        rejects([&]{archive_checked_prepare(missing);},"CPU fog cannot fall back to late resolve selection");
        for(unsigned kind=0;kind<9;++kind) {
            auto bad=fog;auto& producer=bad.preceding_resolve->operation;
            switch(kind) {
            case 0:producer.frame.present_count++;break;case 1:producer.frame.device++;break;
            case 2:producer.order--;break;case 3:producer.call=bad.operation->call;break;
            case 4:producer.entry=0x823B4710;break;case 5:producer.segment=1;break;
            case 6:bad.operation->segment=1;break;case 7:bad.operation->entry=0x823B4308;break;
            case 8:bad.frame.present_count++;break;
            }
            rejects([&]{prepare_title_fog_input(bad);},"CPU fog rejects stale, reordered or unrelated producer");
        }
        for(auto field:{TitleResolveInputs::surface,TitleResolveInputs::depth,TitleResolveInputs::control,
            TitleResolveInputs::destination,TitleResolveInputs::destination_info,TitleResolveInputs::pitch,
            TitleResolveInputs::window,TitleResolveInputs::scissor_tl,TitleResolveInputs::scissor_br}) {
            auto bad=fog;bad.preceding_resolve->words[field]^=1;
            rejects([&]{prepare_title_fog_input(bad);},"CPU fog rejects mismatched copy state before draw submission");
        }
        for(size_t i=0;i<4;++i) {
            auto bad=fog;bad.preceding_resolve->bounds[i]++;
            rejects([&]{prepare_title_fog_input(bad);},"CPU fog requires full resolve rectangle");
        }
        for(auto [word,bit]:{std::pair{0u,31u},{0u,11u},{1u,6u},{3u,19u},{3u,21u}}) {
            auto bad=fog;bad.fetch_words[word]^=1u<<bit;
            rejects([&]{prepare_title_fog_input(bad);},"CPU fog rejects changed tiling, sampler or endian");
        }
        auto independent=fog;fog.preceding_resolve.reset();fog.fetch_words.fill(0);
        check(prepare_title_fog_input(independent).address==0x100000 && packet.depth_resolve_order==7,
            "later producer changes cannot mutate already prepared fog inputs");
    }
    {
        std::vector<DrawPacket> draws(4,early);
        for(size_t i=0;i<draws.size();++i)draws[i].draw_id=i+2;
        draws[0].initial_clear_order=1;
        draws[2].draw_id=5;draws[2].initial_clear_order=4;draws[2].attachment_target->color=32;
        draws[3].draw_id=7;draws[3].initial_clear_order=6;draws[3].attachment_target=draws[2].attachment_target;
        draws[2].initial_clear->color={0,255,0,255};draws[3].initial_clear->color={0,0,255,255};
        const auto original=draws;const auto groups=prepare_title_scene_passes(draws);
        check(groups==std::vector<std::pair<size_t,size_t>>{{0,2},{2,3},{3,4}},
            "equal extents with different CPU targets and later same-target clears make distinct passes");
        check(!draws[1].initial_clear && draws[2].initial_clear->color[1]==255 && draws[3].initial_clear->color[2]==255,
            "only adapter defaults are discarded; real CPU clears survive grouping");
        for(unsigned kind=0;kind<6;++kind) {
            auto bad=original;
            switch(kind) {
            case 0:bad[2].initial_clear_order=0;break;
            case 1:bad[2].attachment_target.reset();break;
            case 2:bad[2].initial_clear_order=3;break;
            case 3:bad[1].initial_clear->color[0]=1;break;
            case 4:bad[1].attachment_target->surface^=1u<<16;break;
            case 5:bad[2].frame_id++;break;
            }
            const auto before=bad;
            rejects([&]{prepare_title_scene_passes(bad);},"unowned target transition, clear, sample count or frame cannot merge silently");
            check(std::equal(bad.begin(),bad.end(),before.begin(),same_draw_packet),"rejected assembly preserves all packet initialization");
        }
        auto legacy=original;
        for(auto& p:legacy){p.attachment_target.reset();p.initial_clear_order=0;}
        check(prepare_title_scene_passes(legacy)==std::vector<std::pair<size_t,size_t>>{{0,4}},"historical archives retain dimension-only provenance");
        auto changed=late;changed.attachment_target->color++;
        rejects([&]{bind_title_scene_packet(early,changed);},"late target cannot replace CPU packet identity");
        changed=late;changed.attachment_target.reset();
        rejects([&]{bind_title_scene_packet(early,changed);},"late adapter cannot drop CPU target identity");
    }
    auto snapshot=adapt_scene_color_capture(oracle(in),in.shaders->vertex,in.shaders->pixel);
    snapshot.initial_color.back()=1;rejects([&]{compact_title_scene_packet(snapshot);},"nonuniform clear rejected");
    snapshot.initial_color.back()=0;snapshot.initial_depth.pop_back();rejects([&]{compact_title_scene_packet(snapshot);},"incomplete snapshot rejected");
    auto copy=in;copy.shaders.reset();rejects([&]{archive_checked_prepare(copy);},"missing shader cannot fall back");
    copy=in;copy.positions.reset();rejects([&]{archive_checked_prepare(copy);},"missing positions cannot fall back");
    copy=in;copy.shader_state.constants={};rejects([&]{archive_checked_prepare(copy);},"unknown constants cannot become zero");
    in.vertices[1].bytes.assign(80,255);
    check(same_draw_packet(early,*archive_checked_prepare(in).packet),"prepared position data owns conversion");
    in.indices.bytes.assign(8,255);rejects([&]{archive_checked_prepare(in);},"index snapshot mismatch cannot fall back");
    std::cout<<"scene packet cases="<<cases<<" failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
