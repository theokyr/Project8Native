#include "title_scene_positions.h"
#include "title_scene_fingerprint.h"
#include "renderer.h"
#include <bit>
#include <sstream>

namespace thps::native_renderer {
namespace {
uint32_t decode(const uint8_t* bytes,uint32_t endian) {
    uint32_t word=uint32_t(bytes[0])|uint32_t(bytes[1])<<8|uint32_t(bytes[2])<<16|uint32_t(bytes[3])<<24;
    if(endian==1)return ((word&0x00ff00ffu)<<8)|((word&0xff00ff00u)>>8);
    if(endian==2)return std::byteswap(word);
    if(endian==3)return (word<<16)|(word>>16);
    return word;
}
}
std::shared_ptr<const TitleScenePositions> prepare_title_scene_positions(
    const TitleShaderResources& resources,std::span<const uint8_t> bytes,uint32_t endian) {
    const TitleVertexFetch* selected=nullptr;
    for(const auto& fetch:resources.fetches)if(fetch.fetch==95 && fetch.offset_words==0 && fetch.format==57) {
        if(selected)throw Error(ErrorCode::unsupported,"Ambiguous scene position declaration");
        selected=&fetch;
    }
    if(!selected || selected->mini || selected->source_register || selected->source_component ||
       selected->source_relative || selected->destination_relative || selected->index_rounded ||
       selected->predicated || selected->exponent || !selected->is_signed || selected->is_normalized ||
       selected->signed_rf ||
       (selected->swizzle!=std::array<uint32_t,4>{0,1,2,7} &&
        selected->swizzle!=std::array<uint32_t,4>{7,0,2,1}) ||
       selected->stride_words<3 || selected->stride_words>255) {
        // The declaration is named, so a refused pair says which field left the scope (the DoF composite's pair refused here, run pad-fmvchain1).
        std::ostringstream detail;
        detail<<"Scene position declaration outside authored adapter scope";
        if(!selected) {
            detail<<": no fetch 95 offset 0 format 57 among "<<resources.fetches.size()<<" fetches:";
            for(const auto& fetch:resources.fetches)
                detail<<" ("<<fetch.fetch<<" off="<<fetch.offset_words<<" fmt="<<fetch.format<<" stride="<<fetch.stride_words<<")";
        } else {
            detail<<": stride="<<selected->stride_words<<" swizzle="<<selected->swizzle[0]<<selected->swizzle[1]<<selected->swizzle[2]
                  <<selected->swizzle[3]<<" mini="<<selected->mini<<" src="<<selected->source_register<<"."<<selected->source_component
                  <<" rel="<<selected->source_relative<<selected->destination_relative<<" rounded="<<selected->index_rounded
                  <<" pred="<<selected->predicated<<" exp="<<selected->exponent<<" signed="<<selected->is_signed
                  <<" norm="<<selected->is_normalized<<" signed_rf="<<selected->signed_rf;
        }
        throw Error(ErrorCode::unsupported,detail.str());
    }
    // Both admitted destination layouts are lowered by their source-specific
    // adapters. This buffer stores xyz before register writes, not GPR lanes.
    const auto stride=selected->stride_words*4;
    if(endian>3 || bytes.empty() || bytes.size()>4*1024*1024 || bytes.size()%stride) {
        std::ostringstream detail;
        detail<<"Scene position source shape bytes="<<bytes.size()<<" declared_words="<<selected->stride_words
              <<" stride="<<stride<<" endian="<<endian
              <<" fetch="<<selected->fetch<<" offset="<<selected->offset_words
              <<" format="<<selected->format<<" mini="<<(selected->mini?1:0);
        throw Error(ErrorCode::invalid_input,detail.str());
    }
    auto next=std::make_shared<TitleScenePositions>();next->declaration=*selected;next->endian=endian;next->stride=stride;
    next->values.resize(bytes.size()/stride);
    for(size_t vertex=0;vertex<next->values.size();++vertex)for(size_t component=0;component<3;++component)
        next->values[vertex][component]=std::bit_cast<float>(decode(bytes.data()+vertex*stride+component*4,endian));
    if(title_scene_fingerprints().load(std::memory_order_relaxed)) {   // see title_scene_fingerprint.h: only the archive verifier reads it
        next->fingerprint=1469598103934665603ull;
        for(const auto& value:next->values)for(float component:value) {
            auto word=std::bit_cast<uint32_t>(component);
            for(unsigned byte=0;byte<4;++byte){next->fingerprint=(next->fingerprint^uint8_t(word))*1099511628211ull;word>>=8;}
        }
    }
    return next;
}
std::array<float,4> scene_position(const std::shared_ptr<const TitleScenePositions>& owned,
    const uint8_t* legacy,uint32_t stride,size_t vertex) {
    if(owned) {
        if(stride!=owned->stride || vertex>=owned->values.size())
            throw Error(ErrorCode::invalid_input,"Scene adapter position layout differs from CPU declaration");
        const auto& value=owned->values[vertex];return {value[0],value[1],value[2],1.f};
    }
    if(!legacy)throw Error(ErrorCode::invalid_input,"Scene legacy position pointer");
    return {std::bit_cast<float>(decode(legacy,2)),std::bit_cast<float>(decode(legacy+4,2)),
            std::bit_cast<float>(decode(legacy+8,2)),1.f};
}
}
