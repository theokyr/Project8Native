// CPU feed for a translated vertex program.
//
// The feed is the only side holding both the guest bytes and the fetch
// declaration, so it owns addressing, the format decode and the destination
// swizzle. The generated program then only has to place each result in the
// register its instruction names.
#include "native_renderer/title_scene_vertex_feed.h"
#include "native_renderer/renderer.h"
#include <bit>
#include <cmath>
#include <functional>
#include <vector>
#include <iostream>
using namespace thps::native_renderer;
namespace {
uint32_t failed=0,cases=0;
void check(bool ok,const char* label) {
    ++cases;
    if(!ok){++failed;std::cerr<<"FAIL "<<label<<'\n';}
}
void rejects(const std::function<void()>& body,const char* label) {
    ++cases;
    try{body();++failed;std::cerr<<"FAIL "<<label<<" (accepted)\n";}
    catch(const Error&){}
}
void le(std::vector<uint8_t>& bytes,size_t offset,uint32_t word) {
    for(unsigned i=0;i<4;++i)bytes[offset+i]=uint8_t(word>>(8*i));
}
bool same(float a,float b) { return std::bit_cast<uint32_t>(a)==std::bit_cast<uint32_t>(b); }
// One fetch10_11_11 word: 11-bit x, 11-bit y, 10-bit z, each signed normalized.
uint32_t pack_10_11_11(int x,int y,int z) {
    return uint32_t(x&0x7ff)|uint32_t(y&0x7ff)<<11|uint32_t(z&0x3ff)<<22;
}
uint32_t pack_16_16(uint32_t low,uint32_t high) { return low&0xffffu|high<<16; }
uint32_t pack_8_8_8_8(uint32_t r,uint32_t g,uint32_t b,uint32_t a) {
    return r&255u|(g&255u)<<8|(b&255u)<<16|(a&255u)<<24;
}
// The cretepark ground declaration set: a full 32_32_32 position fetch followed
// by five minis that share its addressing, laid out exactly as the guest does.
TitleShaderResources ground_resource() {
    auto declaration=[](uint32_t destination,uint32_t offset,uint32_t format,
                        std::array<uint32_t,4> swizzle,bool mini) {
        TitleVertexFetch d;d.fetch=95;d.stride_words=8;d.offset_words=int32_t(offset);
        d.format=format;d.destination_register=destination;d.swizzle=swizzle;d.mini=mini;
        d.is_signed=format!=6;d.is_normalized=!(format==31||format==37||format==57);
        return d;
    };
    TitleShaderResources r;
    r.fetches.push_back(declaration(8,0,57,{0,1,2,7},false));
    r.fetches.push_back(declaration(0,3,16,{7,0,2,1},true));
    r.fetches.push_back(declaration(10,4,16,{0,1,2,7},true));
    r.fetches.push_back(declaration(2,5,6,{2,1,0,3},true));
    r.fetches.push_back(declaration(1,6,31,{1,0,4,4},true));
    r.fetches.push_back(declaration(3,7,31,{1,0,7,7},true));
    return r;
}
// Two vertices of one 32-byte row each.
std::vector<uint8_t> ground_stream() {
    std::vector<uint8_t> bytes(64,0);
    for(size_t vertex=0;vertex<2;++vertex) {
        const size_t base=vertex*32;
        const float x=vertex?4.f:1.f,y=vertex?5.f:2.f,z=vertex?6.f:3.f;
        le(bytes,base+0,std::bit_cast<uint32_t>(x));
        le(bytes,base+4,std::bit_cast<uint32_t>(y));
        le(bytes,base+8,std::bit_cast<uint32_t>(z));
        // Vertex 0: x=1.0 y=-1.0 z=0.0. Vertex 1: x=0.5 y=0.25 z=-0.5.
        le(bytes,base+12,vertex?pack_10_11_11(512,256,-256):pack_10_11_11(1023,1025,0));
        le(bytes,base+16,pack_10_11_11(1023,0,1023));
        le(bytes,base+20,vertex?pack_8_8_8_8(10,20,30,40):pack_8_8_8_8(255,128,0,64));
        le(bytes,base+24,vertex?pack_16_16(0x4000,0x3C00):pack_16_16(0x3C00,0x4000));
        le(bytes,base+28,pack_16_16(0x3800,0x3400));
    }
    return bytes;
}
}
int main() {
    try {
        const auto resource=ground_resource();
        const auto stream=ground_stream();
        const std::array<std::span<const uint8_t>,2> sources{std::span<const uint8_t>{},stream};
        const auto feed=prepare_title_vertex_feed(resource,sources,{0,0});
        check(feed->vertices==2,"two vertices");
        check(feed->registers==11,"highest fetched register plus one");
        check(feed->stride==176,"stride covers the register image");
        check(feed->byte_size()>=feed->values.size()*sizeof(float),"byte size covers the image");
        const auto at=[&](size_t vertex,size_t reg,size_t lane) {
            return feed->values[(vertex*feed->registers+reg)*4+lane];
        };
        const auto leaves_other_registers_zero=[&] {
            for(size_t vertex=0;vertex<2;++vertex)for(size_t reg=0;reg<feed->registers;++reg) {
                if(reg==0||reg==1||reg==2||reg==3||reg==8||reg==10)continue;
                for(size_t lane=0;lane<4;++lane)if(at(vertex,reg,lane)!=0.f)return false;
            }
            return true;
        };
        check(leaves_other_registers_zero(),"the image carries only the registers the program fetches");

        // 32_32_32 leaves lane 3 on its initial zero; the other three are the
        // guest's own floats.
        check(same(at(0,8,0),1.f)&&same(at(0,8,1),2.f)&&same(at(0,8,2),3.f)&&at(0,8,3)==0.f,
              "32_32_32 position decodes into xyz and keeps w zero");
        check(same(at(1,8,0),4.f)&&same(at(1,8,1),5.f)&&same(at(1,8,2),6.f),
              "the second vertex reads its own row");

        // The mini's destination swizzle is (keep, x, z, y) - the rotated
        // layout the guest registers hold.
        check(at(0,0,0)==0.f&&same(at(0,0,1),1.f)&&same(at(0,0,2),0.f)&&same(at(0,0,3),-1.f),
              "10_11_11 rotated into the guest lane order");
        // 0.5 and 0.25 are not representable in 10_11_11, so the expected
        // values are the decoder's own scale rather than a round number.
        const auto norm=[](int value,int bits) { return float(value)/float((1u<<(bits-1))-1); };
        check(same(at(1,0,1),norm(512,11))&&same(at(1,0,3),norm(256,11))&&
              same(at(1,0,2),norm(-256,10)),
              "10_11_11 signs and normalization");

        // Destination swizzle (2,1,0,3): ARGB bytes become RGBA lanes.
        check(same(at(0,2,0),0.f)&&same(at(0,2,1),128.f/255.f)&&
              same(at(0,2,2),1.f)&&same(at(0,2,3),64.f/255.f),
              "8_8_8_8 swaps to RGBA lanes");

        // 16_16_FLOAT with swizzle (1,0,4,4): the pair is swapped and the upper
        // lanes take the constant zero.
        check(same(at(0,1,0),2.f)&&same(at(0,1,1),1.f)&&at(0,1,2)==0.f&&at(0,1,3)==0.f,
              "16_16_FLOAT pair with constant-zero lanes");
        // Swizzle (1,0,7,7) keeps the upper lanes at their initial zero.
        check(same(at(0,3,0),0.25f)&&same(at(0,3,1),0.5f)&&at(0,3,2)==0.f&&at(0,3,3)==0.f,
              "16_16_FLOAT pair with kept lanes");

        const auto repeat=prepare_title_vertex_feed(resource,sources,{0,0});
        check(repeat->fingerprint==feed->fingerprint,"fingerprint is stable");

        // Fail closed rather than producing a plausible wrong vertex.
        auto reject=[&](auto change,const char* label) {
            auto copy=resource;change(copy.fetches[0]);
            rejects([&]{prepare_title_vertex_feed(copy,sources,{0,0});},label);
        };
        reject([](auto& d){d.format=7;},"unknown format");
        reject([](auto& d){d.fetch=93;},"stream outside the captured pair");
        reject([](auto& d){d.offset_words=6;},"declaration past the stride");
        reject([](auto& d){d.offset_words=-1;},"negative declaration offset");
        reject([](auto& d){d.source_register=1;},"computed source index");
        reject([](auto& d){d.index_rounded=true;},"rounded index");
        reject([](auto& d){d.predicated=true;},"predicated fetch");
        reject([](auto& d){d.exponent=1;},"exponent adjustment");
        reject([](auto& d){d.signed_rf=true;},"signed repeating fraction");
        reject([](auto& d){d.swizzle[0]=6;},"reserved destination swizzle");
        reject([](auto& d){d.destination_register=64;},"destination register past the file");
        reject([](auto& d){d.is_normalized=true;},"position claimed normalized");
        auto empty=ground_resource();empty.fetches.clear();
        rejects([&]{prepare_title_vertex_feed(empty,sources,{0,0});},"no declaration");
        rejects([&]{prepare_title_vertex_feed(resource,{std::span<const uint8_t>{},std::span<const uint8_t>{}},{0,0});},
                "no source stream");
        std::cout<<"vertex feed cases="<<cases<<" failed="<<failed<<'\n';
        return failed?1:0;
    } catch(const std::exception& e) {
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
