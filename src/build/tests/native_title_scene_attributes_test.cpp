#include "native_renderer/title_scene_attributes.h"
#include "native_renderer/renderer.h"
#include <bit>
#include <cmath>
#include <fstream>
#include <iostream>
using namespace thps::native_renderer;
namespace {
TitleVertexFetch field(uint32_t fetch,uint32_t stride,uint32_t offset,uint32_t format) {
    TitleVertexFetch d;d.fetch=fetch;d.stride_words=stride;d.offset_words=offset;d.format=format;
    d.is_signed=format!=6;d.is_normalized=format!=31&&format!=37;return d;
}
void be(std::vector<uint8_t>& bytes,size_t offset,uint32_t word) {
    for(unsigned i=0;i<4;++i)bytes[offset+i]=uint8_t(word>>(24-8*i));
}
std::vector<uint8_t> file(const char* path) {
    if(std::string_view(path)=="-")return {};
    std::ifstream in(path,std::ios::binary);if(!in)throw Error(ErrorCode::invalid_input,"attribute audit input");
    return {std::istreambuf_iterator<char>(in),{}};
}
}
int main(int argc,char** argv) {try {
    if(argc==2 && std::string_view(argv[1])=="--half-table") {
        std::vector<uint8_t> raw(65536*4);
        for(uint32_t h=0;h<65536;++h)be(raw,h*4,h<<16);
        SceneAttributeReader reader({},raw);
        for(uint32_t h=0;h<65536;++h){const auto value=reader.half(raw.data()+h*4);std::cout.write(reinterpret_cast<const char*>(&value),4);}
        return std::cout?0:1;
    }
    if(argc!=1) {
        if(argc!=6)throw Error(ErrorCode::invalid_input,"attribute audit needs shader, fetch94, fetch95 and two endian modes");
        const auto source=file(argv[1]),a=file(argv[2]),p=file(argv[3]);
        if(source.empty() || source.size()%4)throw Error(ErrorCode::invalid_input,"attribute audit shader words");
        std::vector<uint32_t> words;
        for(size_t i=0;i<source.size();i+=4)words.push_back(uint32_t(source[i])|uint32_t(source[i+1])<<8|uint32_t(source[i+2])<<16|uint32_t(source[i+3])<<24);
        auto v=prepare_title_scene_attributes(analyze_title_shader_resources(words),{a,p},{uint32_t(std::stoul(argv[4])),uint32_t(std::stoul(argv[5]))});
        std::cout<<"{\"fields\":"<<v->fields.size()<<",\"fingerprint\":"<<v->fingerprint<<",\"strides\":["<<v->strides[0]<<','<<v->strides[1]<<"],\"counts\":["<<v->counts[0]<<','<<v->counts[1]<<"]}\n";return 0;
    }
    unsigned cases=0,failed=0;
    auto check=[&](bool value,const char* label){++cases;if(!value){++failed;std::cerr<<label<<'\n';}};
    auto rejects=[&](auto fn,const char* label){bool caught=false;try{fn();}catch(const Error&){caught=true;}check(caught,label);};
    TitleShaderResources r;r.fetches={field(95,3,0,16),field(95,3,1,6),field(95,3,2,31),field(94,1,0,31)};
    std::vector<uint8_t> packed(24),other(8);
    be(packed,0,1023u|(1024u<<11)|(256u<<22));be(packed,4,0x80402010);be(packed,8,0x34003800);
    be(packed,12,2047u|(2047u<<11)|(512u<<22));be(packed,16,0xff010203);be(packed,20,0x80000001);
    be(other,0,0x7c003c00);be(other,4,0x7e350000);
    const auto original=packed,original_other=other;
    uint64_t fingerprint=0;
    for(uint32_t endian=0;endian<4;++endian) {
        packed=original;other=original_other;
        // Literal byte permutations convert the same big-endian fixture into
        // each descriptor representation; the decoder must undo them.
        for(auto* bytes:{&packed,&other})for(size_t i=0;i<bytes->size();i+=4) {
            auto* p=bytes->data()+i;
            if(endian==0){std::swap(p[0],p[3]);std::swap(p[1],p[2]);}
            if(endian==1){std::swap(p[0],p[2]);std::swap(p[1],p[3]);}
            if(endian==3){std::swap(p[0],p[1]);std::swap(p[2],p[3]);}
        }
        auto owned=prepare_title_scene_attributes(r,{other,packed},{endian,endian});
        SceneAttributeReader reader(owned,packed,other);
        std::fill(packed.begin(),packed.end(),0);std::fill(other.begin(),other.end(),0);
        const auto n=reader.direction(packed.data());
        check(n[0]==1.f && n[1]==-1.f && n[2]==256.f/511.f,"signed normalized lanes and negative endpoint");
        check(reader.rgba8(packed.data()+4)==0x80102040 && reader.rgba8(packed.data()+16)==0xff030201,"color channels from owned data");
        check(reader.half(packed.data()+8)==.25f && reader.half(packed.data()+10)==.5f,"half-pair ordering");
        check(std::bit_cast<uint32_t>(reader.half(packed.data()+20))==0x80000000 && std::bit_cast<uint32_t>(reader.half(packed.data()+22))==0,"signed zero and flushed half subnormal");
        check(reader.half(other.data())==65536.f && reader.half(other.data()+2)==1.f && reader.half(other.data()+4)==101696.f,"second stream and Xenos extended range");
        if(endian)check(owned->fingerprint==fingerprint,"descriptor endian preserves canonical fingerprint");fingerprint=owned->fingerprint;
        rejects([&]{reader.half(packed.data()+1);},"unaligned half");
        rejects([&]{reader.color(packed.data());},"wrong declared format");
        rejects([&]{reader.half(original.data());},"unbound pointer");
        rejects([&]{SceneAttributeReader bad(owned,std::span(packed).first(12),other);},"stream count mismatch");
    }
    TitleShaderResources float_pairs;float_pairs.fetches={field(95,2,0,37)};
    std::vector<uint8_t> float_pair(8);be(float_pair,0,std::bit_cast<uint32_t>(.25f));be(float_pair,4,std::bit_cast<uint32_t>(-.75f));
    std::array<std::span<const uint8_t>,2> float_sources{std::span<const uint8_t>{},std::span<const uint8_t>{float_pair}};
    auto float_owned=prepare_title_scene_attributes(float_pairs,float_sources,{0,2});
    SceneAttributeReader float_reader(float_owned,float_pair);
    std::fill(float_pair.begin(),float_pair.end(),0);
    check(float_reader.float2(float_pair.data())==std::array<float,2>{.25f,-.75f},"owned FMT_32_32_FLOAT pair");
    // An independent arithmetic oracle covers both lanes and streams under
    // every descriptor endian. Canonical owned values survive source mutation.
    TitleShaderResources halves;halves.fetches={field(94,1,0,31),field(95,1,0,31)};
    const auto expected=[](uint32_t h){
        const int exponent=int((h>>10)&31);const float fraction=float(h&1023)/1024.f;
        return std::copysign(exponent?std::ldexp(1.f+fraction,exponent-15):0.f,h&0x8000?-1.f:1.f);
    };
    uint64_t canonical=0;
    for(uint32_t endian=0;endian<4;++endian) {
        std::vector<uint8_t> a(65536*4),p(65536*4);
        for(uint32_t h=0;h<65536;++h){be(a,h*4,(h<<16)|(65535-h));be(p,h*4,((65535-h)<<16)|h);}
        const auto original_a=a,original_p=p;
        SceneAttributeReader fallback({},original_p,original_a);
        for(auto* raw:{&a,&p})for(size_t i=0;i<raw->size();i+=4){auto* b=raw->data()+i;
            if(endian==0){std::swap(b[0],b[3]);std::swap(b[1],b[2]);}
            if(endian==1){std::swap(b[0],b[2]);std::swap(b[1],b[3]);}
            if(endian==3){std::swap(b[0],b[1]);std::swap(b[2],b[3]);}
        }
        const auto owned=prepare_title_scene_attributes(halves,{a,p},{endian,endian});
        SceneAttributeReader reader(owned,p,a);
        std::fill(a.begin(),a.end(),0);std::fill(p.begin(),p.end(),0);
        bool exact=true;
        for(uint32_t h=0;h<65536;++h)for(unsigned lane=0;lane<2;++lane) {
            const auto first=expected(lane?65535-h:h),second=expected(lane?h:65535-h);
            const auto equal=[](float x,float y){return std::bit_cast<uint32_t>(x)==std::bit_cast<uint32_t>(y);};
            exact&=equal(reader.half(a.data()+h*4+lane*2),first) && equal(reader.half(p.data()+h*4+lane*2),second);
            exact&=equal(fallback.half(original_a.data()+h*4+lane*2),first) && equal(fallback.half(original_p.data()+h*4+lane*2),second);
        }
        check(exact,"all 65536 Xenos half encodings across owned/fallback lanes and streams");
        if(endian)check(owned->fingerprint==canonical,"exhaustive half fingerprint is endian-independent");canonical=owned->fingerprint;
    }
    auto reject_plan=[&](auto change,const char* label){auto copy=r;change(copy.fetches[0]);rejects([&]{prepare_title_scene_attributes(copy,{original_other,original},{2,2});},label);};
    reject_plan([](auto& d){d.source_register=1;},"computed source index");
    reject_plan([](auto& d){d.source_relative=true;},"relative source index");
    reject_plan([](auto& d){d.predicated=true;},"predicated fetch");
    reject_plan([](auto& d){d.exponent=1;},"exponent adjustment");
    reject_plan([](auto& d){d.signed_rf=true;},"unsupported signed mapping");
    reject_plan([](auto& d){d.format=7;},"unknown format");
    reject_plan([](auto& d){d.offset_words=3;},"offset outside stride");
    reject_plan([](auto& d){d.offset_words=-1;},"negative offset");
    auto duplicate=r;duplicate.fetches.push_back(r.fetches[0]);rejects([&]{prepare_title_scene_attributes(duplicate,{original_other,original},{2,2});},"ambiguous attribute");
    rejects([&]{prepare_title_scene_attributes(r,{std::span<const uint8_t>{},original},{2,2});},"missing second stream");
    std::cout<<"scene attribute cases="<<cases<<" failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
