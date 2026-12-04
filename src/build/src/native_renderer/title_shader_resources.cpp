// Xenos instruction layouts and static binding rules from ReXGlue/Xenia
// format/ucode.h and pipeline/shader/translator.cpp. BSD-3-Clause;
// see licenses/ReXGlue-Xenia.txt and dependencies.json.
#include "title_shader_resources.h"
#include "renderer.h"
#include <algorithm>
#include <array>
#include <optional>

namespace thps::native_renderer {
TitleShaderResources analyze_title_shader_resources(std::span<const uint32_t> words) {
    const auto require=[](bool valid,const char* message) {
        if(!valid)throw Error(ErrorCode::invalid_input,message);
    };
    require(!words.empty() && words.size()<=16384 && words.size()%3==0,"Shader resource source size");
    const uint32_t blocks=uint32_t(words.size()/3);
    const auto control=[&](uint32_t pair) {
        const auto a=words[pair*3],b=words[pair*3+1],c=words[pair*3+2];
        return std::array<uint64_t,2>{uint64_t(a)|(uint64_t(b&65535)<<32),uint64_t(b>>16)|(uint64_t(c)<<16)};
    };
    const auto exec=[](uint64_t cf) {
        const auto opcode=cf>>44;
        return (opcode>=1 && opcode<=6) || opcode==13 || opcode==14;
    };
    uint32_t bound=blocks;bool found_exec=false;
    // The earliest exec address bounds the packed control-flow region. Do not
    // scan ALU/fetch payloads as control flow or stop at a conditional end.
    for(uint32_t i=0;i<bound;++i)for(const auto cf:control(i))if(exec(cf)) {
        found_exec=true;bound=std::min(bound,uint32_t(cf&4095));
    }
    require(found_exec && bound,"Shader resource control-flow region");
    std::array<std::optional<uint32_t>,96> strides{};
    std::optional<TitleVertexFetch> full;
    TitleShaderResources result;
    for(uint32_t i=0;i<bound;++i)for(const auto cf:control(i))if(exec(cf)) {
        const uint32_t address=cf&4095,count=(cf>>12)&7,sequence=(cf>>16)&4095;
        require(count<=6 && address>=bound && uint64_t(address)+count<=blocks,"Shader resource exec range");
        for(uint32_t n=0;n<count;++n) {
            if(!((sequence>>(n*2))&1))continue;
            const auto a=words[(address+n)*3],b=words[(address+n)*3+1],c=words[(address+n)*3+2];
            const auto opcode=a&31;
            if(opcode==0) {
                if(!((b>>30)&1)) {
                    full=TitleVertexFetch{};
                    full->fetch=((a>>20)&31)*3+((a>>25)&3);full->stride_words=c&255;
                    full->source_register=(a>>5)&63;full->source_component=a>>30;
                    full->source_relative=(a>>11)&1;full->index_rounded=(b>>15)&1;
                    require(full->fetch<strides.size(),"Shader vertex fetch index");
                }
                require(full.has_value(),"Shader mini fetch without full addressing");
                bool consumed=false;
                for(unsigned component=0;component<4;++component) {
                    const auto swizzle=(b>>(component*3))&7;
                    require(swizzle!=6,"Shader vertex fetch reserved swizzle");
                    consumed|=swizzle<4;
                }
                // A full fetch with only constants/keep still establishes the
                // address for a following mini fetch, but needs no binding yet.
                if(!consumed)continue;
                auto declaration=*full;
                declaration.instruction=address+n;declaration.destination_register=(a>>12)&63;
                declaration.destination_relative=(a>>18)&1;declaration.format=(b>>16)&63;
                const auto offset=(c>>8)&0x7fffffu,exponent=(b>>24)&63;
                declaration.offset_words=int32_t(offset&0x3fffffu)-int32_t(offset&0x400000u);
                declaration.exponent=int32_t(exponent&31)-int32_t(exponent&32);
                for(unsigned component=0;component<4;++component)declaration.swizzle[component]=(b>>(component*3))&7;
                declaration.is_signed=(b>>12)&1;declaration.is_normalized=!((b>>13)&1);
                declaration.signed_rf=(b>>14)&1;declaration.mini=(b>>30)&1;declaration.predicated=b>>31;
                require(result.fetches.size()<16384,"Shader vertex declaration budget");
                result.fetches.push_back(declaration);
                // Preserve zero as source metadata too. Retail declaration
                // preparation can replace a placeholder before shader upload.
                auto& old=strides[full->fetch];
                require(!old || *old==full->stride_words,"Shader vertex fetch conflicting strides");
                old=full->stride_words;
            } else if(opcode==1 || (opcode>=16 && opcode<=19)) {
                result.texture_mask|=1u<<((a>>20)&31);
                const auto signed_bits=[](uint32_t value,uint32_t bits) {
                    const uint32_t sign=1u<<(bits-1);
                    return value&sign?int32_t(value)-int32_t(1u<<bits):int32_t(value);
                };
                TitleTextureFetch texture;
                texture.instruction=address+n;texture.fetch=(a>>20)&31;texture.opcode=opcode;
                texture.mag_filter=(b>>12)&3;texture.min_filter=(b>>14)&3;
                texture.mip_filter=(b>>16)&3;texture.aniso_filter=(b>>18)&7;
                texture.computed_lod=(b>>28)&1;texture.register_lod=(b>>29)&1;
                texture.register_gradients=c&1;
                texture.lod_bias_sixteenths=signed_bits((c>>2)&127,7);
                texture.offset_x_halves=signed_bits((c>>16)&31,5);
                texture.offset_y_halves=signed_bits((c>>21)&31,5);
                texture.offset_z_halves=signed_bits((c>>26)&31,5);
                require(result.textures.size()<16384,"Shader texture declaration budget");
                result.textures.push_back(texture);
            } else if(opcode!=24 && opcode!=25 && opcode!=26) {
                throw Error(ErrorCode::unsupported,"Unknown shader resource fetch opcode");
            }
        }
    }
    for(uint32_t i=0;i<strides.size();++i)if(strides[i])result.vertices.push_back({i,*strides[i]});
    return result;
}
}
