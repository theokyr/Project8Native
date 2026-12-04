#include "native_renderer/title_scene_archive.h"
#include "native_renderer/renderer.h"
#include <bit>
#include <fstream>
#include <iostream>
#include <unistd.h>
using namespace thps::native_renderer;
namespace {
struct Temporary {
    std::filesystem::path path;
    Temporary() {
        auto pattern=(std::filesystem::temp_directory_path()/"thp8-scene-archive-XXXXXX").string();
        if(!mkdtemp(pattern.data()))throw std::runtime_error("fixture temporary directory");
        path=pattern;
    }
    ~Temporary() {std::error_code e;std::filesystem::remove_all(path,e);}
};
TitleSceneInputs fixture() {
    TitleSceneInputs in;in.frame={0x1234,19};in.operation=TitleOperationIdentity{in.frame,317,3,0x823B4710,0};
    in.primitive=6;in.index_element=4;in.index_endian=2;in.index_count=4;in.vertex_variant=1;
    in.shader_state.vertex_variant=0;in.shader_state.vertex_shader=0x1234;in.shader_state.pixel_shader=0x5678;
    in.shader_state.vertex_defaults=true;in.shader_state.pixel_defaults=false;in.shader_state.incompatible=true;
    // Partial ALU vector ownership and sparse control bits are intentional.
    auto constants=in.shader_state.constants.snapshot();constants[1]=0x80000000;constants[1027]=0x7fc00123;
    constants[2048]=0x80;constants[2087]=0xdeadbeef;in.shader_state.constants=TitleShaderConstants::restore(constants);
    in.raster.set(TitleRasterState::color_mask,0);in.raster.set(TitleRasterState::index_reset,0xffff);
    in.viewport.viewport={1,2,60,30,0,1};in.viewport.ndc_offset={.25f,-.5f,0};in.viewport.depth_export_independent=true;
    in.fetch_words[191]=0x12345678;in.anisotropic_override=4;in.unavailable_textures=7;
    in.indices={0x3000,{1,2,3,4}};in.vertices[1]={0x4000,std::vector<uint8_t>(4096,17)};
    auto indices=std::make_shared<TitleSceneIndices>();indices->element_bytes=4;indices->endian=2;indices->reset_register=65535;
    indices->index_offset=91;indices->min_index=4;indices->max_index=7;indices->restart_count=1;
    indices->source=in.indices.bytes;indices->triangles={{{6,5,4}}};indices->fingerprint=82;in.index_sequence=indices;
    auto positions=std::make_shared<TitleScenePositions>();positions->endian=3;positions->stride=20;positions->fingerprint=81;
    positions->values={{{2,3,4}},{{1,0,std::bit_cast<float>(0x80000000u)}}};in.positions=positions;
    auto attributes=std::make_shared<TitleSceneAttributes>();attributes->strides={24,20};attributes->counts={2,3};attributes->fingerprint=80;
    TitleSceneAttribute field;field.declaration.fetch=94;field.declaration.offset_words=-1;field.declaration.exponent=-4;
    field.declaration.swizzle={3,2,1,0};field.declaration.mini=true;field.declaration.predicated=true;field.endian=2;
    field.values={{{1,2,3,4}}};attributes->fields.push_back(field);in.attributes=attributes;
    in.vertex_resources.edit().vertices={{94,6},{95,5}};in.vertex_resources.edit().fetches.push_back(field.declaration);
    TitleTextureFetch fetch;fetch.fetch=13;fetch.lod_bias_sixteenths=-3;fetch.register_gradients=true;
    in.pixel_resources.edit().textures.push_back(fetch);in.pixel_resources.edit().texture_mask=1u<<13;
    auto shaders=std::make_shared<TitleSceneShaderPair>();shaders->vertex_file="owned.vert.spv";shaders->pixel_file="owned.frag.spv";
    shaders->vertex.source_hash=123;shaders->vertex.source_words={1,2,3};shaders->vertex.spirv={5,6,7};
    shaders->pixel_fetch0_unsigned.specialization.push_back({4,99});shaders->asset_mask=0x2001;shaders->optional_asset_mask=4;in.shaders=shaders;
    auto texture=std::make_shared<TitleTextureSnapshot>();texture->fetch[5]=0x321;
    texture->layout.texture.width=8;texture->layout.texture.height=4;texture->layout.texture.dimension=TexturePacket::Dimension::cube;
    texture->layout.texture.format=TexturePacket::Format::bc3_rgba;texture->layout.tiled=true;texture->layout.bgra=true;
    texture->layout.mip_source_bytes=4;texture->layout.mips.push_back({4,2,2,1,2,16,32});
    texture->source.resize(8192,37);texture->mip_source={1,4,9,16};texture->fingerprint=92;
    texture->texture.shared_rgba=std::make_shared<const std::vector<uint8_t>>(8192,53);
    texture->texture.mips.push_back({4,2,16,128});texture->texture.max_anisotropy=8;in.textures[0]=texture;in.textures[13]=texture;
    in.preceding_resolve.emplace();in.preceding_resolve->operation={in.frame,312,1,0x823B52A0,0};
    in.preceding_resolve->color1_info=0x312;in.preceding_resolve->bounds={1,2,3,4};
    in.preceding_clear.emplace();in.preceding_clear->clear.operation={in.frame,314,2,0x823BA7D8,0};
    in.preceding_clear->clear.input.target=-1;in.preceding_clear->clear.input.depth=.25f;
    in.preceding_clear->no_ops.push_back({{in.frame,313,1,0x823B4710,0},TitleSceneNoOpReason::fully_clipped_material});
    in.vertex_code={17,31};in.pixel_code={52,61};in.packet_preparations=1;in.vertex_finalizations=2;
    in.vertex_producer_selections=3;in.packet_rejection="owned rejection";in.vertex_finalization_failed=true;
    in.no_op=TitleSceneNoOpReason::fully_clipped_environment;return in;
}
}
int main() {try {
    Temporary tmp;unsigned checks=0,failures=0;
    auto check=[&](bool ok,const char* label){++checks;if(!ok){++failures;std::cerr<<label<<'\n';}};
    auto rejects=[&](auto action,const char* label){bool rejected=false;try{action();}catch(const std::exception&){rejected=true;}check(rejected,label);};
    auto in=fixture();TitleSceneArchiveWriter writer(tmp.path/"archive",4*1024*1024);
    const auto first=writer.save(in,77,20,931);const auto charged=writer.charged_bytes();
    auto out=load_title_scene_archive_entry(first);const auto& copy=out.inputs;
    check(out.gpu_frame==77 && out.gpu_order==20 && out.token==931 && !out.had_packet,"GPU join identity preserved independently of present count");
    check(copy.frame==in.frame && copy.operation==in.operation,"exact CPU operation identity");
    check(!copy.packet && copy.no_op==in.no_op && copy.packet_rejection==in.packet_rejection,"no-op retains inputs, no stale prepared output");
    check(!copy.shader_state.constants.first_difference(in.shader_state.constants),"partial constants and control ownership survive");
    rejects([&]{copy.shader_state.constants.vertex(0);},"partial vector remains unreadable");
    rejects([&]{copy.raster.get(TitleRasterState::surface);},"unowned raster remains unreadable");
    check(copy.raster.get(TitleRasterState::color_mask)==0 && copy.raster.get(TitleRasterState::index_reset)==65535,"owned zero and index reset survive");
    check(copy.indices.bytes==in.indices.bytes && copy.vertices[1].bytes==in.vertices[1].bytes,"raw source streams retained");
    check(copy.index_sequence->triangles==in.index_sequence->triangles && copy.index_sequence->index_offset==91,"decoded index interpretation retained");
    check(copy.positions->values==in.positions->values && std::bit_cast<uint32_t>(copy.positions->values[1][2])==0x80000000,"decoded position bits survive");
    check(copy.attributes->fields[0].declaration==in.attributes->fields[0].declaration && copy.attributes->fields[0].values==in.attributes->fields[0].values,"attribute fetch interpretation retained");
    check(copy.vertex_resources==in.vertex_resources && copy.pixel_resources==in.pixel_resources,"resource plans retained");
    check(copy.shaders->vertex.source_words==in.shaders->vertex.source_words && copy.shaders->pixel_fetch0_unsigned.specialization[0].value==99,"source shader and specialization provenance retained");
    check(copy.textures[13]->texture.rgba==*in.textures[13]->texture.shared_rgba && copy.textures[0]->source==in.textures[0]->source,"normalized shared and tiled source texture bytes retained");
    check(copy.textures[0]==copy.textures[13],"repeated texture bindings share one decoded allocation");
    check(copy.textures[0]->layout.mips[0].source_offset==16 && copy.textures[0]->texture.mips==in.textures[0]->texture.mips && copy.anisotropic_override==4,"mip layout and sampling policy retained");
    check(copy.preceding_clear->no_ops[0].operation==in.preceding_clear->no_ops[0].operation && copy.preceding_resolve->color1_info==in.preceding_resolve->color1_info,"clear/no-op and resolve dependencies retained");
    const auto second=writer.save(in,78,20,932);check(second!=first && writer.records()==2,"same draw order in next frame cannot overwrite");
    check(writer.charged_bytes()-charged<20000,"immutable shared blobs intern across records");
    rejects([&]{writer.save(in,77,20,999);},"different token cannot overwrite existing frame/draw");
    rejects([&]{writer.save(in,79,20,999);},"writer remains failed after publication rejection");
    check(load_title_scene_archive_entry(first).token==931,"rejection leaves prior record intact");
    rejects([&]{TitleSceneArchiveWriter other(tmp.path/"archive");},"writer cannot reuse another execution's directory");
    auto changed=first;changed.replace_filename("frame-80-draw-20.nsi");std::filesystem::copy_file(first,changed);
    rejects([&]{load_title_scene_archive_entry(changed);},"filename is checked against embedded identity");
    {std::ofstream f(changed,std::ios::binary|std::ios::trunc);uint64_t huge=UINT64_MAX,zero=0;f.write(reinterpret_cast<char*>(&huge),8);f.write(reinterpret_cast<char*>(&zero),8);}
    rejects([&]{load_title_scene_archive_entry(changed);},"oversized expansion rejected before allocation");
    auto blob=std::find_if(std::filesystem::directory_iterator(tmp.path/"archive"),std::filesystem::directory_iterator{},[](const auto& f){return f.path().extension()==".blob";})->path();
    {std::ofstream f(blob,std::ios::binary|std::ios::app);f.put('x');}
    rejects([&]{load_title_scene_archive_entry(first);},"corrupt/trailing referenced blob rejected");
    TitleSceneArchiveWriter small(tmp.path/"small",65536);
    rejects([&]{small.save(in,77,20,931);},"disk budget reserved before writing blobs");
    check(std::filesystem::is_empty(tmp.path/"small"),"budget failure leaves no partial entry/blob");
    TitleSceneArchiveWriter invalid(tmp.path/"invalid",1024*1024);in.operation->frame.present_count++;
    rejects([&]{invalid.save(in,77,20,931);},"cross-frame CPU join rejected");
    check(std::filesystem::is_empty(tmp.path/"invalid"),"invalid join writes nothing");
    auto constants=fixture().shader_state.constants;constants.reset();
    check(constants.snapshot()==TitleShaderConstants{}.snapshot(),"reset storage never enters diagnostic archive");
    std::cout<<"scene archive checks="<<checks<<" failures="<<failures<<'\n';return failures?1:0;
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}}
