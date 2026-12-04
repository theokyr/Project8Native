#include "title_scene_vertex_feed.h"
#include "renderer.h"
#include <bit>
#include <sstream>
#include <cmath>

namespace thps::native_renderer {
uint32_t scene_stream_word(const uint8_t* bytes,uint32_t endian) {
    uint32_t word=uint32_t(bytes[0])|uint32_t(bytes[1])<<8|uint32_t(bytes[2])<<16|uint32_t(bytes[3])<<24;
    if(endian==1)return ((word&0x00ff00ffu)<<8)|((word&0xff00ff00u)>>8);
    if(endian==2)return std::byteswap(word);
    if(endian==3)return (word<<16)|(word>>16);
    return word;
}
float scene_stream_half(uint32_t bits) {
    const uint32_t sign=(bits&0x8000)<<16,exponent=(bits>>10)&31,mantissa=bits&1023;
    return std::bit_cast<float>(sign|(exponent?((exponent+112)<<23)|(mantissa<<13):0));
}
namespace {
// Normalized 10_11_11. The sign is read from each field's own top bit, and the
// result is clamped at -1 for the asymmetric 10-bit field.
float signed_normalized(uint32_t value,uint32_t bits) {
    const int32_t signed_value=int32_t(value)-int32_t((value>>(bits-1))<<bits);
    const float scale=float((1u<<(bits-1))-1);
    return std::max(-1.f,float(signed_value)/scale);
}
}
std::array<float,4> scene_stream_decode(const uint8_t* bytes,uint32_t format,uint32_t endian) {
    switch(format) {
    case 6: {
        const uint32_t v=scene_stream_word(bytes,endian);
        return {float(v&255u)/255.f,float((v>>8)&255u)/255.f,
                float((v>>16)&255u)/255.f,float((v>>24)&255u)/255.f};
    }
    case 16: {
        const uint32_t v=scene_stream_word(bytes,endian);
        return {signed_normalized(v&0x7ffu,11),signed_normalized((v>>11)&0x7ffu,11),
                signed_normalized((v>>22)&0x3ffu,10),0.f};
    }
    case 31: {
        const uint32_t v=scene_stream_word(bytes,endian);
        return {scene_stream_half(v&65535u),scene_stream_half(v>>16),0.f,0.f};
    }
    case 37:
        return {std::bit_cast<float>(scene_stream_word(bytes,endian)),
                std::bit_cast<float>(scene_stream_word(bytes+4,endian)),0.f,0.f};
    case 57:
        return {std::bit_cast<float>(scene_stream_word(bytes,endian)),
                std::bit_cast<float>(scene_stream_word(bytes+4,endian)),
                std::bit_cast<float>(scene_stream_word(bytes+8,endian)),0.f};
    default:
        throw Error(ErrorCode::unsupported,"Vertex feed format outside the recovered scope");
    }
}
size_t TitleVertexFeed::byte_size() const {
    return sizeof(*this)+values.size()*sizeof(values[0]);
}
std::shared_ptr<const TitleVertexFeed> prepare_title_vertex_feed(
    const TitleShaderResources& resources,const std::array<std::span<const uint8_t>,2>& sources,
    const std::array<uint32_t,2>& endian) {
    if(resources.fetches.empty())
        throw Error(ErrorCode::unsupported,"Vertex feed without a fetch declaration");
    auto next=std::make_shared<TitleVertexFeed>();
    uint32_t registers=0;
    for(const auto& d:resources.fetches) {
        if(d.fetch<94 || d.fetch>95)
            throw Error(ErrorCode::unsupported,"Vertex feed stream outside the captured pair");
        if(d.destination_register>=64)
            throw Error(ErrorCode::unsupported,"Vertex feed destination register");
        registers=std::max(registers,d.destination_register+1);
    }
    // A row count comes from a declaration's own stride, so the streams are
    // measured in declarations rather than in bytes: the same buffer is read
    // at different offsets by different declarations, but only ever one row
    // per vertex.
    std::array<uint32_t,2> counts{};
    for(const auto& d:resources.fetches) {
        const uint32_t stream=d.fetch-94;
        if(!d.stride_words || d.stride_words>255)
            throw Error(ErrorCode::unsupported,"Vertex feed stream stride");
        const size_t stride=size_t(d.stride_words)*4;
        if(sources[stream].empty())
            throw Error(ErrorCode::invalid_input,"Vertex feed missing stream");
        if(endian[stream]>3)
            throw Error(ErrorCode::invalid_input,"Vertex feed stream endian");
        if(sources[stream].size()%stride)
            throw Error(ErrorCode::invalid_input,"Vertex feed stream shape");
        const uint32_t count=uint32_t(sources[stream].size()/stride);
        if(counts[stream] && counts[stream]!=count)
            throw Error(ErrorCode::unsupported,"Vertex feed stream stride conflict");
        counts[stream]=count;
    }
    size_t vertices=0;
    for(uint32_t stream=0;stream<2;++stream)
        if(counts[stream]) {
            if(vertices && size_t(counts[stream])!=vertices)
                throw Error(ErrorCode::invalid_input,"Vertex feed streams differ in length");
            vertices=counts[stream];
        }
    if(!vertices)
        throw Error(ErrorCode::invalid_input,"Vertex feed without a source stream");
    next->registers=registers;
    next->stride=registers*16;
    next->vertices=vertices;
    next->values.assign(size_t(vertices)*registers*4,0.f);
    for(const auto& d:resources.fetches) {
        const uint32_t stream=d.fetch-94;
        const size_t stride=size_t(d.stride_words)*4;
        if(d.source_register || d.source_component || d.source_relative ||
           d.destination_relative || d.index_rounded || d.predicated || d.exponent ||
           d.signed_rf)
            throw Error(ErrorCode::unsupported,"Vertex feed addressing outside authored scope");
        // The declaration's own sign and normalization flags have to agree with
        // the format, by the same rule the verified attribute decoder applies
        // and the same rule the captured declarations follow: only 8_8_8_8 is
        // unsigned, and only the whole-word float formats carry the normalized
        // flag clear. The flags never change the decode - it is driven by the
        // format - so a disagreement means the declaration was misread.
        const bool expect_signed=d.format!=6;
        const bool expect_normalized=!(d.format==31 || d.format==37 || d.format==57);
        if(d.is_signed!=expect_signed || d.is_normalized!=expect_normalized) {
            std::ostringstream detail;
            detail<<"Vertex feed signedness outside authored scope fetch="<<d.fetch
                  <<" format="<<d.format<<" offset="<<d.offset_words
                  <<" signed="<<(d.is_signed?1:0)<<" normalized="<<(d.is_normalized?1:0)
                  <<" mini="<<(d.mini?1:0);
            throw Error(ErrorCode::unsupported,detail.str());
        }
        const uint32_t words=d.format==57?3u:(d.format==37?2u:1u);
        if(d.offset_words<0 || uint32_t(d.offset_words)+words>d.stride_words)
            throw Error(ErrorCode::unsupported,"Vertex feed declaration offset");
        for(uint32_t component=0;component<4;++component) {
            const uint32_t swizzle=d.swizzle[component];
            if(swizzle>7 || swizzle==6)
                throw Error(ErrorCode::unsupported,"Vertex feed destination swizzle");
            // 7 keeps the lane, which a fetch leaves at its initial zero.
            if(swizzle==7)continue;
            if(swizzle>5)
                throw Error(ErrorCode::unsupported,"Vertex feed destination swizzle");
        }
        for(uint32_t vertex=0;vertex<vertices;++vertex) {
            const auto decoded=scene_stream_decode(
                sources[stream].data()+size_t(vertex)*stride+size_t(d.offset_words)*4,
                d.format,endian[stream]);
            float* row=next->values.data()+(size_t(vertex)*registers+d.destination_register)*4;
            for(uint32_t component=0;component<4;++component) {
                const uint32_t swizzle=d.swizzle[component];
                if(swizzle==7)continue;
                row[component]=swizzle<=3?decoded[swizzle]:(swizzle==4?0.f:1.f);
            }
        }
    }
    next->fingerprint=1469598103934665603ull;
    for(float component:next->values) {
        auto word=std::bit_cast<uint32_t>(component);
        for(unsigned byte=0;byte<4;++byte){next->fingerprint=(next->fingerprint^uint8_t(word))*1099511628211ull;word>>=8;}
    }
    return next;
}
}
