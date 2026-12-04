#include "native_renderer/title_shader_resources.h"
#include "native_renderer/renderer.h"
#include <array>
#include <fstream>
#include <iostream>
using namespace thps::native_renderer;
namespace {
using Instruction=std::array<uint32_t,3>;
uint64_t exec(uint32_t address,uint32_t count,uint32_t sequence,uint32_t opcode=2) {
    return address|(uint64_t(count)<<12)|(uint64_t(sequence)<<16)|(uint64_t(opcode)<<44);
}
std::vector<uint32_t> program(std::initializer_list<Instruction> instructions,uint64_t a=0,uint64_t b=0) {
    if(!a){uint32_t sequence=0;for(size_t i=0;i<instructions.size();++i)sequence|=1u<<(i*2);a=exec(1,instructions.size(),sequence);}
    std::vector<uint32_t> words={uint32_t(a),uint32_t(a>>32)|(uint32_t(b)<<16),uint32_t(b>>16)};
    for(auto instruction:instructions)words.insert(words.end(),instruction.begin(),instruction.end());return words;
}
Instruction vertex(uint32_t fetch,uint32_t stride,bool mini=false,uint32_t swizzle=0x688) {
    return {(fetch/3)<<20|(fetch%3)<<25,swizzle|(uint32_t(mini)<<30),stride};
}
Instruction texture(uint32_t fetch,uint32_t filters,uint32_t c=0,uint32_t opcode=1) {
    return {opcode|(fetch<<20),filters,c};
}
}
int main(int argc,char** argv) {try {
    // Private owner-source verification emits metadata only, never code words.
    if(argc==2) {
        std::ifstream in(argv[1],std::ios::binary|std::ios::ate);const auto size=in.tellg();
        if(!in || size<=0 || size>65536 || size%4)throw Error(ErrorCode::invalid_input,"Resource test source file");
        std::vector<uint8_t> data(size);in.seekg(0);in.read(reinterpret_cast<char*>(data.data()),size);
        if(!in)throw Error(ErrorCode::invalid_input,"Resource test source read");
        std::vector<uint32_t> words(data.size()/4);
        for(size_t i=0;i<words.size();++i)for(unsigned b=0;b<4;++b)words[i]|=uint32_t(data[i*4+b])<<(b*8);
        const auto resources=analyze_title_shader_resources(words);
        std::cout<<"{\"texture_mask\":"<<resources.texture_mask<<",\"bindings\":[";
        for(size_t i=0;i<resources.vertices.size();++i) {if(i)std::cout<<',';const auto& v=resources.vertices[i];std::cout<<'['<<v.fetch<<','<<v.stride_words<<']';}
        std::cout<<"]}\n";return 0;
    }
    unsigned count=0,failed=0;
    const auto check=[&](bool ok,const char* message){++count;if(!ok){++failed;std::cerr<<message<<'\n';}};
    const auto reject=[&](std::vector<uint32_t> words,const char* message) {
        bool caught=false;try{analyze_title_shader_resources(words);}catch(const Error&){caught=true;}check(caught,message);
    };
    auto words=program({vertex(95,6),vertex(0,0,true),vertex(94,4)});
    auto resources=analyze_title_shader_resources(words);
    check(resources.vertices==std::vector<TitleVertexResource>{{94,4},{95,6}} && !resources.texture_mask,"sorted unique bindings and inherited mini addressing");
    auto full=vertex(95,6);full[0]|=(3u<<5)|(1u<<11)|(2u<<30);full[1]|=1u<<15;
    auto mini=vertex(0,0,true);mini[0]|=(9u<<12)|(1u<<18);
    mini[1]|=(16u<<16)|(3u<<12)|(1u<<14)|(59u<<24)|(1u<<31);
    mini[2]=(0x7ffff9u<<8);
    const auto declarations=analyze_title_shader_resources(program({full,mini}));
    const auto& d=declarations.fetches.at(1);
    check(d.fetch==95 && d.stride_words==6 && d.source_register==3 && d.source_component==2 && d.source_relative && d.index_rounded,
        "mini fetch inherits full source addressing and stride");
    check(d.destination_register==9 && d.destination_relative && d.format==16 && d.offset_words==-7 && d.exponent==-5 &&
          d.is_signed && !d.is_normalized && d.signed_rf && d.mini && d.predicated && d.instruction==2,
        "mini fetch retains its own destination, signed offset and conversion fields");
    check(resources.fetches.size()==3 && resources.fetches[0].fetch==95 && resources.fetches[2].fetch==94,
        "declarations retain encounter order separately from sorted bindings");
    words.assign(words.size(),0);
    check(resources.vertices==std::vector<TitleVertexResource>{{94,4},{95,6}},"resource plan owns values after source overwrite");
    resources=analyze_title_shader_resources(program({vertex(95,6,false,0xfff),vertex(0,0,true)}));
    check(resources.vertices==std::vector<TitleVertexResource>{{95,6}},"unused full fetch still sets mini address");
    resources=analyze_title_shader_resources(program({vertex(95,0,false,0xb6c)}));
    check(resources.vertices.empty(),"constant-only vertex fetch requires no binding");
    resources=analyze_title_shader_resources(program({texture(0,0),texture(13,0),texture(13,0,0,19),{24u|(7u<<20),0,0}}));
    check(resources.texture_mask==0x2001 && resources.vertices.empty(),"texture bindings deduplicate and exclude LOD setup");
    resources=analyze_title_shader_resources(program({texture(13,(1u<<12)|(2u<<14)|(3u<<16)|(5u<<18)|(1u<<28)|(1u<<29),
        1u|(0x7du<<2)|(0x1du<<16)|(3u<<21)|(0x10u<<26))}));
    const auto& texture_fetch=resources.textures.at(0);
    check(texture_fetch.instruction==1 && texture_fetch.fetch==13 && texture_fetch.opcode==1 &&
          texture_fetch.mag_filter==1 && texture_fetch.min_filter==2 && texture_fetch.mip_filter==3 && texture_fetch.aniso_filter==5 &&
          texture_fetch.computed_lod && texture_fetch.register_lod && texture_fetch.register_gradients &&
          texture_fetch.lod_bias_sixteenths==-3 && texture_fetch.offset_x_halves==-3 &&
          texture_fetch.offset_y_halves==3 && texture_fetch.offset_z_halves==-16,
        "texture fetch retains exact sampler overrides and signed offsets");
    resources=analyze_title_shader_resources(program({vertex(95,6),vertex(94,4)},exec(1,1,1,4),exec(2,1,1)));
    check(resources.vertices==std::vector<TitleVertexResource>{{94,4},{95,6}},"conditional end does not hide a later clause");
    resources=analyze_title_shader_resources(program({vertex(95,6)},exec(1,1,0)));
    check(resources.vertices.empty(),"ALU words are not decoded as fetches");
    reject({},"empty source");reject({1,2},"partial instruction block");
    reject(std::vector<uint32_t>(16386),"source budget");reject(std::vector<uint32_t>(3),"missing exec clause");
    reject(program({vertex(95,6)},exec(0,1,1)),"exec overlaps control region");
    reject(program({vertex(95,6)},exec(1,2,5)),"exec crosses source end");
    reject(program({vertex(95,6)},exec(1,7,0)),"exec sequence exceeds six instructions");
    reject(program({vertex(95,6,true)}),"mini fetch without prior addressing");
    reject(program({{(31u<<20)|(3u<<25),0x688,6}}),"vertex fetch outside 96 slots");
    reject(program({vertex(95,6,false,6)}),"reserved destination swizzle");
    check(analyze_title_shader_resources(program({vertex(95,0)})).vertices==std::vector<TitleVertexResource>{{95,0}},"zero stride is preserved as source metadata");
    reject(program({vertex(95,6),vertex(95,4)}),"conflicting strides for one binding");
    reject(program({{2,0,0}}),"unknown fetch opcode");
    std::cout<<"shader resource cases="<<count<<" failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
