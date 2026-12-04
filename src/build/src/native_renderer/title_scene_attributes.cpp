#include "title_scene_attributes.h"
#include "title_scene_fingerprint.h"
#include "renderer.h"
#include <algorithm>
#include <bit>
#include <cmath>

namespace thps::native_renderer {
namespace {
uint32_t word(const uint8_t* p,uint32_t endian) {
    uint32_t v=uint32_t(p[0])|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24;
    if(endian==1)return ((v&0x00ff00ffu)<<8)|((v&0xff00ff00u)>>8);
    if(endian==2)return std::byteswap(v);
    if(endian==3)return (v<<16)|(v>>16);
    return v;
}
float half_value(uint32_t bits) {
    // Xenos uses exponent31 for finite extended range and flushes exponent0
    // to signed zero. See the pinned interpreter/math provenance in dependencies.json.
    const uint32_t sign=(bits&0x8000)<<16,exponent=(bits>>10)&31,mantissa=bits&1023;
    return std::bit_cast<float>(sign|(exponent?((exponent+112)<<23)|(mantissa<<13):0));
}

std::array<float,4> unpack(uint32_t v,uint32_t format) {
    if(format==31)return {half_value(v&65535),half_value(v>>16),0,0};
    if(format==6)return {float(v&255)/255.f,float((v>>8)&255)/255.f,float((v>>16)&255)/255.f,float(v>>24)/255.f};
    const auto component=[&](uint32_t shift,uint32_t bits) {
        const uint32_t raw=(v>>shift)&((1u<<bits)-1);
        const int32_t signed_value=int32_t(raw)-int32_t((raw>>(bits-1))<<bits);
        return std::max(-1.f,float(signed_value)/float((1u<<(bits-1))-1));
    };
    return {component(0,11),component(11,11),component(22,10),0};
}
}
size_t TitleSceneAttributes::byte_size() const {
    size_t bytes=sizeof(*this)+fields.size()*sizeof(TitleSceneAttribute);
    for(const auto& f:fields)bytes+=f.values.size()*sizeof(f.values[0]);
    return bytes;
}
std::shared_ptr<const TitleSceneAttributes> prepare_title_scene_attributes(
    const TitleShaderResources& resources,const std::array<std::span<const uint8_t>,2>& sources,
    const std::array<uint32_t,2>& endian) {
    auto next=std::make_shared<TitleSceneAttributes>();
    size_t budget=0;
    for(const auto& d:resources.fetches) {
        if(d.fetch<94 || d.fetch>95 || !d.stride_words || d.stride_words>255)
            throw Error(ErrorCode::unsupported,"Scene attribute stream declaration");
        const auto stream=d.fetch-94,stride=d.stride_words*4;
        if(endian[stream]>3 || sources[stream].empty() || sources[stream].size()>4*1024*1024 || sources[stream].size()%stride)
            throw Error(ErrorCode::invalid_input,"Scene attribute stream shape");
        if(next->strides[stream] && next->strides[stream]!=stride)
            throw Error(ErrorCode::unsupported,"Scene attribute stream stride conflict");
        next->strides[stream]=stride;next->counts[stream]=uint32_t(sources[stream].size()/stride);
        if(d.format==57)continue; // Position preparation owns this format.
        if(d.source_register || d.source_component || d.source_relative || d.destination_relative ||
           d.index_rounded || d.predicated || d.exponent || d.signed_rf ||
           (d.format!=6 && d.format!=16 && d.format!=31 && d.format!=37) ||
           (d.format==6?d.is_signed:!d.is_signed) || d.is_normalized!=(d.format!=31&&d.format!=37) ||
           d.offset_words<0 || uint32_t(d.offset_words)+(d.format==37?1u:0u)>=d.stride_words)
            throw Error(ErrorCode::unsupported,"Scene packed attribute conversion outside authored scope");
        for(const auto& f:next->fields)if(f.declaration.fetch==d.fetch && f.declaration.offset_words==d.offset_words)
            throw Error(ErrorCode::unsupported,"Ambiguous scene packed attribute declaration");
        const size_t size=size_t(next->counts[stream])*sizeof(std::array<float,4>);
        if(size>8*1024*1024-budget)throw Error(ErrorCode::backpressure,"Scene attribute decode budget");
        budget+=size;
        TitleSceneAttribute field;field.declaration=d;field.endian=endian[stream];field.values.reserve(next->counts[stream]);
        for(size_t vertex=0;vertex<next->counts[stream];++vertex) {
            const auto* p=sources[stream].data()+vertex*stride+d.offset_words*4;
            if(d.format==37)field.values.push_back({std::bit_cast<float>(word(p,endian[stream])),std::bit_cast<float>(word(p+4,endian[stream])),0,0});
            else field.values.push_back(unpack(word(p,endian[stream]),d.format));
        }
        next->fields.push_back(std::move(field));
    }
    if(title_scene_fingerprints().load(std::memory_order_relaxed)) {   // see title_scene_fingerprint.h: only the archive verifier reads it
        next->fingerprint=1469598103934665603ull;
        for(const auto& f:next->fields)for(const auto& v:f.values)for(float component:v) {
            auto bits=std::bit_cast<uint32_t>(component);
            for(unsigned i=0;i<4;++i){next->fingerprint=(next->fingerprint^uint8_t(bits))*1099511628211ull;bits>>=8;}
        }
    }
    return next;
}
SceneAttributeReader::SceneAttributeReader(std::shared_ptr<const TitleSceneAttributes> owned,
    std::span<const uint8_t> positions,std::span<const uint8_t> attributes)
    :owned_(std::move(owned)),sources_{attributes,positions} {
    if(owned_)for(size_t i=0;i<2;++i)if(!sources_[i].empty() &&
        sources_[i].size()!=size_t(owned_->strides[i])*owned_->counts[i])
        throw Error(ErrorCode::invalid_input,"Scene adapter attribute stream size differs from CPU declaration");
}
const uint8_t* SceneAttributeReader::checked(const uint8_t* p,std::size_t bytes) const {
    const auto address=reinterpret_cast<uintptr_t>(p);
    for(const auto source:sources_) {
        const auto begin=reinterpret_cast<uintptr_t>(source.data());
        if(address<begin || address-begin>=source.size())continue;
        if(source.size()-(address-begin)>=bytes)return p;
        throw Error(ErrorCode::invalid_input,("Scene attribute read of "+std::to_string(bytes)+
            " bytes at "+std::to_string(address-begin)+" of a "+std::to_string(source.size())+
            "-byte stream").c_str());
    }
    throw Error(ErrorCode::invalid_input,("Scene attribute read of "+std::to_string(bytes)+
        " bytes outside owned streams of "+std::to_string(sources_[0].size())+" and "+
        std::to_string(sources_[1].size())+" bytes").c_str());
}
const std::array<float,4>& SceneAttributeReader::value(const uint8_t* p,uint32_t format) const {
    const auto address=reinterpret_cast<uintptr_t>(p);
    for(size_t i=0;i<2;++i) {
        const auto begin=reinterpret_cast<uintptr_t>(sources_[i].data());
        if(address<begin || address-begin>=sources_[i].size())continue;
        const size_t relative=address-begin,stride=owned_->strides[i];
        // A capture may hold one buffer where another holds two - guest_vertices is the
        // interleaved position+attribute stream and serves both - so the address alone does
        // not say which stream a read belongs to. The declaration does: a stream it never
        // named cannot be the owner, so keep looking rather than refusing. Refusing here is
        // what four cases hit, all of them a format 6 read at relative 20 landing in the
        // position slot of a buffer whose stream 94 stride is zero.
        if(!stride) continue;
        if((relative%4) || sources_[i].size()-relative<4)
            throw Error(ErrorCode::invalid_input,("Scene adapter attribute address/alignment"
                " stream="+std::to_string(94+i)+" stride="+std::to_string(stride)+
                " relative="+std::to_string(relative)+" of="+std::to_string(sources_[i].size())+
                " format="+std::to_string(format)).c_str());
        for(const auto& f:owned_->fields)if(f.declaration.fetch==94+i && f.declaration.format==format &&
            size_t(f.declaration.offset_words)*4==relative%stride)
            return f.values.at(relative/stride);
        // The terms, named. This fires when the adapter asks for a format at an offset
        // the declaration does not carry, and it is the only way to tell which side is
        // wrong: the three numbers identify the request, and the declaration is right
        // there to compare against.
        // Which formats the declaration does carry, at which offsets, in the message. The
        // first version of this named the request and not the alternatives, which is enough
        // to see that a read missed but not enough to see why - the two numbers here are the
        // request and everything it could have matched.
        std::string declared;
        // Every declared stream, and which stream each field belongs to. The buffers alias - a
        // capture holds one interleaved position+attribute stream and serves both fetch slots
        // from it - so a read that lands in stream 95's bytes may be a field the declaration
        // carries under fetch 94. Printing only the owning stream's fields cannot tell those
        // apart, which is the difference between a thin declaration and a wrong request.
        for(const auto& f:owned_->fields)if(f.declaration.fetch>=94 && f.declaration.fetch<=95) {
            if(!declared.empty())declared+=",";
            declared+=std::to_string(f.declaration.fetch)+":"+
                      std::to_string(f.declaration.format)+"@"+
                      std::to_string(size_t(f.declaration.offset_words)*4);
        }
        throw Error(ErrorCode::unsupported,("Scene adapter reads undeclared packed attribute"
            " stream="+std::to_string(94+i)+" format="+std::to_string(format)+
            " offset="+std::to_string(relative%stride)+" stride="+std::to_string(stride)+
            " declared=["+declared+"]").c_str());
    }
    throw Error(ErrorCode::invalid_input,"Scene adapter attribute pointer outside owned stream");
}
float SceneAttributeReader::half(const uint8_t* p) const {
    if(!owned_){const auto* q=checked(p,2);return half_value(uint32_t(q[0])<<8|q[1]);}
    // Adapters name half lanes in their existing high/low order. Destination
    // writes, kept components, and subsequent shader swizzles remain separate.
    const auto address=reinterpret_cast<uintptr_t>(p);
    for(const auto source:sources_) {
        const auto begin=reinterpret_cast<uintptr_t>(source.data());
        if(address<begin || address-begin>=source.size())continue;
        const auto lane=(address-begin)%4;
        if(lane!=0 && lane!=2)throw Error(ErrorCode::invalid_input,"Scene half attribute alignment");
        return value(p-lane,31)[lane?0:1];
    }
    throw Error(ErrorCode::invalid_input,"Scene half attribute outside owned stream");
}
std::array<float,3> SceneAttributeReader::direction(const uint8_t* p) const {
    const auto v=owned_?value(p,16):unpack(word(checked(p,4),2),16);return {v[0],v[1],v[2]};
}
std::array<float,4> SceneAttributeReader::color(const uint8_t* p) const {
    const auto v=owned_?value(p,6):unpack(word(checked(p,4),2),6);return {v[2],v[1],v[0],v[3]};
}
std::array<float,2> SceneAttributeReader::float2(const uint8_t* p) const {
    if(owned_){const auto& v=value(p,37);return {v[0],v[1]};}
    const auto* q=checked(p,8);
    return {std::bit_cast<float>(word(q,2)),std::bit_cast<float>(word(q+4,2))};
}
void SceneAttributeReader::color(const uint8_t* p,float* out) const {
    const auto v=color(p);std::copy(v.begin(),v.end(),out);
}
uint32_t SceneAttributeReader::rgba8(const uint8_t* p) const {
    const auto v=color(p);uint32_t result=0;
    for(unsigned i=0;i<4;++i)result|=uint32_t(std::lround(v[i]*255.f))<<(8*i);
    return result;
}
}
