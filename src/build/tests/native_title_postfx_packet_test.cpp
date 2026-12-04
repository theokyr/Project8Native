#include "native_renderer/title_postfx_packet.h"
#include "native_renderer/title_texture.h"
#include <bit>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string_view>
using namespace thps::native_renderer;
int main(int argc,char** argv) {try {
    if(argc==4 && std::string_view(argv[1])=="--validate-inventory") {
        TitleSceneShaderLibrary library(argv[2],argv[3],title_postfx_shader_recipes());
        std::cout<<"postfx shader inventory recipes="<<title_postfx_shader_recipes().size()<<" valid=true\n";
        return 0;
    }
    if(argc!=1) {
        std::cerr<<"usage: native_title_postfx_packet_test [--validate-inventory sources artifacts]\n";
        return 2;
    }
    unsigned cases=0,failed=0;
    const auto check=[&](bool ok,const char* label){++cases;if(!ok){++failed;std::cerr<<label<<'\n';}};
    const auto rejects=[&](auto fn,const char* label){bool caught=false;try{fn();}catch(const Error&){caught=true;}check(caught,label);};
    const auto root=std::filesystem::temp_directory_path()/("thp8-postfx-packet-test-"+
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if(!std::filesystem::create_directory(root))return 1;
    struct Cleanup {std::filesystem::path root;~Cleanup(){std::filesystem::remove_all(root);}} cleanup{root};
    const auto save=[&](const std::string& name,const std::vector<uint32_t>& words) {
        std::ofstream out(root/name,std::ios::binary);
        for(auto word:words)for(unsigned i=0;i<4;++i)out.put(char(word>>(i*8)));
        if(!out)throw std::runtime_error("fixture write");
    };
    const auto source=[](uint64_t hash,const char* stage) {
        std::ostringstream name;name<<std::hex<<std::setw(16)<<std::setfill('0')<<hash<<stage<<".source";return name.str();
    };
    // Authored synthetic source identities and SPIR-V headers, never executed.
    const std::vector<uint32_t> vs={1,2,3},spv={0x07230203,0x10000,0,1,0};
    const auto recipes=title_postfx_shader_recipes();
    for(size_t i=0;i<recipes.size();++i) {
        const auto& r=recipes[i];save(source(r.vertex_hash,".vert"),vs);
        save(source(r.pixel_hash,".frag"),{4,5,uint32_t(i)});save(r.vertex_file,spv);save(r.pixel_file,spv);
    }
    TitleSceneShaderLibrary library(root,root,recipes);
    for(size_t i=0;i<recipes.size();++i) {
        const auto pair=library.select(vs,std::vector<uint32_t>{4,5,uint32_t(i)},4);
        check(pair && pair->pixel.source_hash==recipes[i].pixel_hash && pair->asset_mask==recipes[i].asset_mask,
            "each postfx recipe selected by complete synthetic source");
    }
    TitlePostfxInputs input;input.operation={{0x40005000,41},7,7,0x823B3DF8,0};
    input.vertex_code=vs;input.pixel_code={4,5,1};input.texture_mask=3;
    input.raster={15,0,0,0,65537,0,64,32};
    input.pixel[7]={0x3f800000,2,3,4};input.pixel[13]={0x3f000000,6,7,8};
    const float triangle[]={-.5f,-.5f,1,1,0,0, .5f,-.5f,1,1,1,0, -.5f,.5f,1,1,0,1};
    for(size_t i=0;i<std::size(triangle);++i) {
        auto word=std::bit_cast<uint32_t>(triangle[i]);
        for(unsigned j=0;j<4;++j)input.vertices[i*4+j]=uint8_t(word>>(24-8*j));
    }
    input.fetch[0]={0x80424802,0x100086,0x2001,0x880c14,1,512};
    input.fetch[1]={0x00804802,0x1006,0,1672u<<1,3,0x200};
    TitleResolveInputs resolve;resolve.operation={input.operation.frame,6,6,0x823BC4B8,0};
    resolve.words[TitleResolveInputs::surface]=32;resolve.words[TitleResolveInputs::depth]=64;
    resolve.words[TitleResolveInputs::control]=0x100040;
    input.sources[0]=TitlePostfxInputs::Source{resolve,TitleOperationIdentity{input.operation.frame,5,5,0x823B3DF8,0}};
    const auto prepared=prepare_title_postfx_packet(input,library);
    const auto& p=prepared.packet;
    check(p.frame_id==1 && p.draw_id==7 && p.width==1 && p.height==1 && p.initial_clear &&
        p.initial_color.empty() && p.initial_depth.empty(),"CPU allocation builds complete compact exposure packet");
    check(p.native_texture_mask==1 && p.textures[0].bytes().empty() &&
        p.textures[1].rgba==std::vector<uint8_t>(4,0) && p.exposure_history->native_startup,"authored zero bootstrap requires native priming");
    check(p.vertex_shader.source_words==vs && p.pixel_shader.source_words==input.pixel_code &&
        p.pixel_constants==std::vector<std::array<uint32_t,4>>{input.pixel[13],input.pixel[7]},
        "CPU packet owns full sources and source-derived constant mapping");
    check(p.postfx_source_draws==std::array<uint64_t,2>{5,0} &&
        p.postfx_graph->sources[0]==DrawPacket::PostfxResolve{{32,0,64},6,0x100040} &&
        p.exposure_history->output==DrawPacket::PostfxOperationIdentity{0x40005000,41,7,7},
        "CPU packet owns producer, resolve and history identities");
    auto oracle=p;oracle.frame_id=1060;
    check(same_draw_packet(bind_title_postfx_packet(prepared,oracle),oracle),"binding only GPU frame alias preserves exact packet");
    for(unsigned change=0;change<13;++change) {
        auto bad=oracle;
        switch(change) {
        case 0:++bad.draw_id;break;case 1:bad.frame_id=0;break;
        case 2:bad.textures[1].rgba[0]^=1;break;case 3:bad.pixel_shader.source_words.edit().back()^=1;break;
        case 4:bad.pixel_shader.spirv.edit()[2]^=1;break;case 5:bad.pixel_constants[0][0]^=1;break;
        case 6:bad.postfx_graph->sources[0]->order++;break;case 7:bad.native_texture_mask=0;break;
        case 8:bad.initial_clear.reset();break;case 9:bad.exposure_history->output.call++;break;
        case 10:bad.vertices[0]^=1;break;
        case 11:bad.postfx_graph->sources[0]->control.reset();break;
        case 12:bad.postfx_graph->sources[0]->control=0x100140;break;
        }
        rejects([&]{bind_title_postfx_packet(prepared,bad);},"late packet mutation rejects instead of replacing CPU input");
    }
    auto changed_policy=oracle;changed_policy.exposure_history->native_startup=false;
    rejects([&]{bind_title_postfx_packet(prepared,changed_policy);},"late policy mutation rejects");
    check(p.textures[1].rgba==std::vector<uint8_t>(4,0),"bootstrap does not need a physical memory reader");
    for(unsigned change=0;change<7;++change) {
        auto bad=input;
        switch(change) {
        case 0:bad.operation.call=0;break;case 1:bad.operation.entry=0;break;
        case 2:bad.pixel_code.back()=99;break;case 3:bad.vertex_code.pop_back();break;
        case 4:bad.texture_mask=1;break;case 5:bad.sources[0].reset();break;case 6:bad.vertices[0]^=1;break;
        }
        rejects([&]{prepare_title_postfx_packet(bad,library);},"incomplete or changed CPU input cannot prepare a fallback");
    }
    std::cout<<"CPU postfx packet cases="<<cases<<" failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
