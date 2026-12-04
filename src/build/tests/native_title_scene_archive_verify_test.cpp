#include "native_renderer/title_scene_archive_verify.h"
#include "native_renderer/title_scene_packet.h"
#include "native_renderer/title_frame_archive.h"
#include <fstream>
#include <iostream>
#include <unistd.h>
using namespace thps::native_renderer;
namespace {
struct Temporary {
    std::filesystem::path path;
    Temporary() {auto name=(std::filesystem::temp_directory_path()/"thp8-scene-verify-XXXXXX").string();if(!mkdtemp(name.data()))throw std::runtime_error("temporary fixture");path=name;}
    ~Temporary() {std::error_code e;std::filesystem::remove_all(path,e);}
};
TitleSceneInputs input(uint64_t order,bool clipped) {
    TitleSceneInputs in;in.frame={0x1234,41};in.operation=TitleOperationIdentity{in.frame,order+10,order,0x823B4710,0};
    in.primitive=6;in.index_element=2;in.index_endian=1;in.index_count=4;
    in.viewport.viewport={0,0,64,32,0,1};in.viewport.ndc_scale={1,-1,1};
    using R=TitleRasterState;
    for(auto [field,word]:{std::pair{R::surface,0x10040u},{R::color_target,0u},{R::depth_target,64u},
        {R::color_mask,15u},{R::depth_control,0x700736u},{R::color_control,0x87000004u},{R::mode_control,4u},
        {R::blend_control,0x10001u},{R::alpha_reference,0u},{R::clip_control,0x80000u},{R::vte_control,0x43fu},{R::raster_control,0x218006u}})in.raster.set(field,word);
    in.indices.bytes={0,0,0,1,0,2,0,3};in.index_sequence=prepare_title_scene_indices(in.indices.bytes,6,2,1,0x7fff,0,0,0,65535);
    in.vertices[1].bytes.resize(112);
    auto positions=std::make_shared<TitleScenePositions>();positions->stride=28;positions->fingerprint=391;
    positions->values={{{-.5f,-.5f,.5f}},{{.5f,-.5f,.5f}},{{-.5f,.5f,.5f}},{{.5f,.5f,.5f}}};
    if(clipped)for(auto& v:positions->values)v[0]+=3;in.positions=positions;
    auto attributes=std::make_shared<TitleSceneAttributes>();attributes->strides[1]=28;attributes->counts[1]=4;attributes->fingerprint=92;in.attributes=attributes;
    auto shaders=std::make_shared<TitleSceneShaderPair>();shaders->vertex_file="scene_color.vert.spv";shaders->pixel_file="scene_color.frag.spv";
    shaders->vertex.source_hash=0x0F30F0B79B26A1D5ull;shaders->pixel.source_hash=0x2083547B9A88B49Cull;shaders->vertex.spirv=shaders->pixel.spirv={0x07230203,0x10000,0,1,0};in.shaders=shaders;
    in.shader_state.constants.write(0,std::array<uint32_t,4>{0x3e800000,0x3f000000,0x3f400000,0x3f800000});
    for(uint32_t row=0;row<4;++row) {std::array<uint32_t,4> v{};v[row]=0x3f800000;in.shader_state.constants.write((224+row)*4,v);}
    in.shader_state.constants.write((256+255)*4,std::array<uint32_t,4>{0x3e000000,0,0,0});
    const auto prepared=prepare_title_scene_packet(in);in.no_op=prepared.no_op;
    if(prepared.packet)in.packet=std::make_shared<const DrawPacket>(*prepared.packet);in.packet_preparations=1;return in;
}
TitleSceneArchiveWitness witness(const TitleSceneInputs& in,uint32_t token) {
    return {in.operation->order,token,in.frame,in.operation->call,in.operation->order,in.shaders->vertex.source_hash,in.shaders->pixel.source_hash,
        uint32_t(in.no_op),uint32_t(bool(in.packet)),in.primitive,in.index_count,in.index_element,in.index_endian,
        title_shader_word_fingerprint(in.vertex_code),title_shader_word_fingerprint(in.pixel_code),in.index_sequence->fingerprint,in.positions->fingerprint,in.attributes->fingerprint};
}
}
int main(int argc,char** argv) {try {
    Temporary tmp;unsigned checks=0,failures=0;
    auto check=[&](bool ok,const char* label){++checks;if(!ok){++failures;std::cerr<<label<<'\n';}};
    auto rejects=[&](auto fn,const char* label){bool rejected=false;try{fn();}catch(const std::exception&){rejected=true;}check(rejected,label);};
    auto visible=input(1,false),clipped=input(2,true);TitleSceneArchiveWriter writer(tmp.path/"inputs",4*1024*1024);
    writer.save(visible,109,1,7);writer.save(clipped,109,2,8);
    PreparedTitleFrame frame;frame.scene.push_back(*visible.packet);frame.scene[0].frame_id=109;
    std::vector<TitleSceneArchiveWitness> witnesses={witness(visible,7),witness(clipped,8)};
    const auto run=[&](const auto& f,const auto& w){return verify_title_scene_archive_frame(tmp.path/"inputs",f,109,w);};
    const auto verified=run(frame,witnesses);check(verified.records==2 && verified.packets==1 && verified.no_ops==1,"all writing and clipped source inputs reconstructed");
    for(size_t field=0;field<10;++field) {
        auto w=witnesses;
        switch(field) {case 0:w[0].token++;break;case 1:w[0].cpu_frame.present_count++;break;case 2:w[0].cpu_call++;break;
        case 3:w[0].cpu_order++;break;case 4:w[0].vertex_source++;break;case 5:w[0].pixel_source++;break;
        case 6:w[0].index_count++;break;case 7:w[0].position_fingerprint++;break;case 8:w[1].had_packet=1;break;
        case 9:w[1].no_op=2;break;}
        rejects([&]{run(frame,w);},"changed independent join cannot be accepted");
    }
    for(size_t field=0;field<8;++field) {
        auto f=frame;auto& p=f.scene[0];
        switch(field) {case 0:p.vertices[0]^=1;break;case 1:p.pixel_shader.spirv.edit()[1]++;break;case 2:p.resource_generation++;break;
        case 3:p.initial_clear->depth=.5f;break;case 4:p.depth_bias_constant_factor=1;break;case 5:p.scissor[0]++;break;
        case 6:p.frame_id++;break;case 7:p.draw_id++;break;}
        rejects([&]{run(f,witnesses);},"changed packet/clear/non-depth bias cannot be copied from oracle");
    }
    auto fewer=witnesses;fewer.pop_back();rejects([&]{run(frame,fewer);},"omitted no-op rejected by retained record census");
    auto extra=frame;extra.scene.push_back(extra.scene[0]);extra.scene.back().draw_id=3;rejects([&]{run(extra,witnesses);},"unwitnessed prepared draw rejected");
    auto duplicate=witnesses;duplicate.push_back(duplicate.back());rejects([&]{run(frame,duplicate);},"duplicate/reordered witness rejected");
    std::filesystem::rename(tmp.path/"inputs/frame-109-draw-2.nsi",tmp.path/"missing.nsi");
    rejects([&]{run(frame,witnesses);},"missing original no-op cannot be ignored");
    std::filesystem::rename(tmp.path/"missing.nsi",tmp.path/"inputs/frame-109-draw-2.nsi");
    save_title_frame_archive(frame,tmp.path/"frame.ntf");
    const auto table=tmp.path/"witnesses.txt";
    {std::ofstream out(table);out<<"THP8SCENE1 109 2\n";
     for(const auto& w:witnesses)out<<w.order<<' '<<w.token<<' '<<w.cpu_frame.device<<' '<<w.cpu_frame.present_count<<' '<<w.cpu_call<<' '<<w.cpu_order<<' '
       <<w.vertex_source<<' '<<w.pixel_source<<' '<<w.no_op<<' '<<w.had_packet<<' '<<w.primitive<<' '<<w.index_count<<' '<<w.index_element<<' '<<w.index_endian<<' '
       <<w.vertex_fingerprint<<' '<<w.pixel_fingerprint<<' '<<w.index_fingerprint<<' '<<w.position_fingerprint<<' '<<w.attribute_fingerprint<<'\n';}
    check(verify_title_scene_archive_files(tmp.path/"frame.ntf",tmp.path/"inputs",table).records==2,"native codec and strict witness-file entry point");
    if(argc==2) {
        if(std::filesystem::exists(argv[1]))throw std::runtime_error("fixture destination already exists");
        std::filesystem::copy(tmp.path,argv[1],std::filesystem::copy_options::recursive);
    }
    {std::ofstream out(table,std::ios::app);out<<"extra\n";}
    rejects([&]{verify_title_scene_archive_files(tmp.path/"frame.ntf",tmp.path/"inputs",table);},"trailing witness rows rejected");
    std::cout<<"scene archive verification checks="<<checks<<" failures="<<failures<<'\n';return failures?1:0;
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}}
