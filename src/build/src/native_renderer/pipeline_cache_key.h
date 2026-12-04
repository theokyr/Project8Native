#pragma once
#include <plume_render_interface_types.h>
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <deque>
#include <optional>
#include <string>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace thps::native_renderer {
struct PipelineShaderCode {
    std::span<const uint32_t> words;
    std::string_view entry="main";
    plume::RenderShaderFormat format=plume::RenderShaderFormat::SPIRV;
    // The words' digest (ShaderArtifact::spirv_digest), 0 when unset. A set digest stands for the words in the key: the key was every word, pushed a byte
    // at a time, per draw.
    uint64_t digest=0;
};
struct PipelineCacheKey {
    std::vector<uint8_t> bytes;
    bool operator==(const PipelineCacheKey&) const=default;
};

// Own the complete creation inputs, rather than Plume object addresses or C++
// structure padding. Shader/layout pointers are represented by the supplied
// code and layout descriptions. Unsupported layouts use the uncached path.
//
// fill_pipeline_cache_key writes the key into `key`, reusing its storage: the pass keeps one scratch key, so a draw whose pipeline is cached
// allocates nothing (a fresh vector a draw, appended four bytes at a time, was a quarter of the pass's CPU on a 1,640-draw frame). Returns
// false for an uncacheable description (the key is then meaningless).
inline bool fill_pipeline_cache_key(
    const plume::RenderGraphicsPipelineDesc& p,
    const plume::RenderPipelineLayoutDesc& layout,
    PipelineShaderCode vertex,PipelineShaderCode pixel,PipelineCacheKey& key) {
    auto valid_array=[](const auto* data,uint32_t count,uint32_t limit) {
        return count<=limit && (!count || data);
    };
    auto valid_shader=[](PipelineShaderCode code) {
        return !code.words.empty() && code.words.size()<=262144 &&
            !code.entry.empty() && code.entry.size()<=256 &&
            code.entry.find('\0')==std::string_view::npos;
    };
    if(p.geometryShader || layout.isLocal || layout.rootDescriptorDescsCount ||
       !valid_shader(vertex) || !valid_shader(pixel) ||
       p.renderTargetCount>plume::RenderGraphicsPipelineDesc::MaxRenderTargets ||
       !valid_array(p.inputSlots,p.inputSlotsCount,64) ||
       !valid_array(p.inputElements,p.inputElementsCount,128) ||
       !valid_array(p.specConstants,p.specConstantsCount,128) ||
       !valid_array(layout.pushConstantRanges,layout.pushConstantRangesCount,64) ||
       !valid_array(layout.descriptorSetDescs,layout.descriptorSetDescsCount,32)) return false;
    for(uint32_t i=0;i<layout.descriptorSetDescsCount;++i) {
        const auto& set=layout.descriptorSetDescs[i];
        if(set.lastRangeIsBoundless || set.boundlessRangeSize ||
           !valid_array(set.descriptorRanges,set.descriptorRangesCount,128)) return false;
        for(uint32_t j=0;j<set.descriptorRangesCount;++j)
            if(set.descriptorRanges[j].immutableSampler) return false;
    }
    // A key is about a kilobyte of 32-bit words, least significant byte first (the host's order on every target this builds for). Written through a
    // cursor into storage sized ahead, grown only when a key outgrows it, and trimmed to its length at the end (which keeps the capacity).
    static_assert(std::endian::native==std::endian::little);
    size_t cursor=0;
    if(key.bytes.size()<4096)key.bytes.resize(4096);
    auto room=[&](size_t bytes) {
        if(cursor+bytes>key.bytes.size())key.bytes.resize(std::max(key.bytes.size()*2,cursor+bytes));
    };
    auto u32=[&](auto value) {
        const uint32_t bits=static_cast<uint32_t>(value);
        room(4);std::memcpy(key.bytes.data()+cursor,&bits,4);cursor+=4;
    };
    auto string=[&](std::string_view value) {
        u32(value.size());room(value.size());
        if(!value.empty())std::memcpy(key.bytes.data()+cursor,value.data(),value.size());
        cursor+=value.size();
    };
    auto shader=[&](PipelineShaderCode code) {
        u32(code.format);string(code.entry);u32(code.words.size());
        if(code.digest) {u32(0xD16E5701u);u32(uint32_t(code.digest));u32(uint32_t(code.digest>>32));return;}
        for(auto word:code.words)u32(word);
    };
    u32(2); // Canonical key schema (2: render targets up to the count, sample locations only when enabled).
    shader(vertex);shader(pixel);
    u32(p.depthFunction);u32(p.depthClipEnabled);u32(p.depthBias);
    u32(std::bit_cast<uint32_t>(p.depthBiasClamp));
    u32(std::bit_cast<uint32_t>(p.slopeScaledDepthBias));
    u32(p.dynamicDepthBiasEnabled);u32(p.depthEnabled);u32(p.depthWriteEnabled);
    u32(p.stencilEnabled);u32(p.stencilReadMask);u32(p.stencilWriteMask);u32(p.stencilReference);
    auto stencil=[&](const plume::RenderStencilFaceDesc& face) {
        u32(face.passOp);u32(face.failOp);u32(face.depthFailOp);u32(face.compareFunction);
    };
    stencil(p.stencilFrontFace);stencil(p.stencilBackFace);
    u32(p.multisampling.sampleCount);u32(p.multisampling.sampleLocationsEnabled);
    // The locations only when they are in effect, and the targets only up to the count (both counts are in the key): every draw wrote all of
    // them, most of a kilobyte key, rebuilt and hashed a draw (fill_pipeline_cache_key 9% of the presenter, cpuprof158-1).
    if(p.multisampling.sampleLocationsEnabled)for(const auto& xy:p.multisampling.sampleLocations) {u32(xy.x);u32(xy.y);}
    u32(p.alphaToCoverageEnabled);u32(p.primitiveTopology);u32(p.cullMode);u32(p.fillMode);u32(p.frontFace);
    u32(p.renderTargetCount);
    for(uint32_t i=0;i<p.renderTargetCount;++i) {
        u32(p.renderTargetFormat[i]);const auto& blend=p.renderTargetBlend[i];
        u32(blend.blendEnabled);u32(blend.srcBlend);u32(blend.dstBlend);u32(blend.blendOp);
        u32(blend.srcBlendAlpha);u32(blend.dstBlendAlpha);u32(blend.blendOpAlpha);u32(blend.renderTargetWriteMask);
    }
    u32(p.logicOpEnabled);u32(p.logicOp);u32(p.depthTargetFormat);
    u32(p.inputSlotsCount);
    for(uint32_t i=0;i<p.inputSlotsCount;++i) {
        const auto& slot=p.inputSlots[i];u32(slot.index);u32(slot.stride);u32(slot.classification);
    }
    u32(p.inputElementsCount);
    for(uint32_t i=0;i<p.inputElementsCount;++i) {
        const auto& element=p.inputElements[i];u32(element.semanticName!=nullptr);
        if(element.semanticName) {
            size_t length=0;
            while(length<256 && element.semanticName[length])++length;
            if(length==256)return false;
            string({element.semanticName,length});
        }
        u32(element.semanticIndex);u32(element.location);u32(element.format);
        u32(element.slotIndex);u32(element.alignedByteOffset);
    }
    u32(p.specConstantsCount);
    for(uint32_t i=0;i<p.specConstantsCount;++i) {u32(p.specConstants[i].index);u32(p.specConstants[i].value);}
    u32(layout.isLocal);u32(layout.allowInputLayout);u32(layout.rootDescriptorDescsCount);
    u32(layout.pushConstantRangesCount);
    for(uint32_t i=0;i<layout.pushConstantRangesCount;++i) {
        const auto& push=layout.pushConstantRanges[i];
        u32(push.binding);u32(push.set);u32(push.offset);u32(push.size);u32(push.stageFlags);
    }
    u32(layout.descriptorSetDescsCount);
    for(uint32_t i=0;i<layout.descriptorSetDescsCount;++i) {
        const auto& set=layout.descriptorSetDescs[i];
        u32(set.lastRangeIsBoundless);u32(set.boundlessRangeSize);u32(set.descriptorRangesCount);
        for(uint32_t j=0;j<set.descriptorRangesCount;++j) {
            const auto& range=set.descriptorRanges[j];u32(range.type);u32(range.binding);u32(range.count);
        }
    }
    key.bytes.resize(cursor);
    return true;
}
inline std::optional<PipelineCacheKey> make_pipeline_cache_key(
    const plume::RenderGraphicsPipelineDesc& p,
    const plume::RenderPipelineLayoutDesc& layout,
    PipelineShaderCode vertex,PipelineShaderCode pixel) {
    PipelineCacheKey key;
    if(!fill_pipeline_cache_key(p,layout,vertex,pixel,key))return {};
    return key;
}

// A lookup prefilter only. Full key equality decides reuse even on a collision. Eight bytes a step (the byte-at-a-time FNV it replaces was a serial multiply
// chain over about a kilobyte per draw).
inline uint64_t pipeline_cache_key_hash(const PipelineCacheKey& key) noexcept {
    constexpr uint64_t multiplier=0x9E3779B97F4A7C15ull;
    uint64_t hash=14695981039346656037ull^uint64_t(key.bytes.size());
    const uint8_t* data=key.bytes.data();
    size_t remaining=key.bytes.size();
    for(;remaining>=8;data+=8,remaining-=8) {
        uint64_t word;std::memcpy(&word,data,8);
        hash=(hash^word)*multiplier;hash^=hash>>29;
    }
    uint64_t tail=0;if(remaining)std::memcpy(&tail,data,remaining);
    hash=(hash^tail)*multiplier;hash^=hash>>32;
    return hash;
}

// native_pipeline_prewarm (losing-frames-2026-10-30.md section 9): a key read back into the descriptors it spells out, so a pipeline seen in an
// earlier session can be created again before a draw asks for it. Schema 2 only, and only keys whose shader code is named by its digest (the
// words themselves come from the prewarm file, looked up by that digest). The arrays the descriptors point at live in this object: it moves (every
// container keeps its storage on a move) but does not copy. decode_pipeline_cache_key returns false for anything it cannot read; a caller re-encodes
// the result with fill_pipeline_cache_key and keeps it only when that gives the same bytes back, so a decoded description is the description of
// the key it came from, field for field.
struct DecodedPipelineKey {
    struct Shader {
        plume::RenderShaderFormat format=plume::RenderShaderFormat::SPIRV;
        std::string entry;
        uint32_t words=0;
        uint64_t digest=0;
    };
    plume::RenderGraphicsPipelineDesc pipeline;
    plume::RenderPipelineLayoutDesc layout;
    Shader vertex,pixel;
    std::vector<plume::RenderInputSlot> slots;
    std::vector<plume::RenderInputElement> elements;
    std::deque<std::string> semantics;   // a deque: the elements point at these strings, which must not move as more are added
    std::vector<plume::RenderSpecConstant> specs;
    std::vector<plume::RenderPushConstantRange> pushes;
    std::vector<plume::RenderDescriptorSetDesc> sets;
    std::vector<std::vector<plume::RenderDescriptorRange>> ranges;
    DecodedPipelineKey()=default;
    DecodedPipelineKey(DecodedPipelineKey&&)=default;
    DecodedPipelineKey& operator=(DecodedPipelineKey&&)=default;
    DecodedPipelineKey(const DecodedPipelineKey&)=delete;
    DecodedPipelineKey& operator=(const DecodedPipelineKey&)=delete;
    // The TEXTURE ranges' bindings in order: a translated draw's texture_bindings, which name its translated set layout.
    std::vector<uint32_t> texture_bindings() const {
        std::vector<uint32_t> bindings;
        for(const auto& set:ranges)
            for(const auto& range:set)if(range.type==plume::RenderDescriptorRangeType::TEXTURE)bindings.push_back(range.binding);
        return bindings;
    }
};
inline bool decode_pipeline_cache_key(const PipelineCacheKey& key,DecodedPipelineKey& out) {
    out=DecodedPipelineKey{};
    const uint8_t* data=key.bytes.data();
    const size_t size=key.bytes.size();
    size_t at=0;bool ok=true;
    auto u32=[&]() -> uint32_t {
        if(!ok || at+4>size) {ok=false;return 0;}
        uint32_t value;std::memcpy(&value,data+at,4);at+=4;return value;
    };
    auto flag=[&]() -> bool {
        const uint32_t value=u32();
        if(value>1)ok=false;
        return value!=0;
    };
    auto string=[&](std::string& value,size_t limit) {
        const uint32_t length=u32();
        if(!ok || length>limit || at+length>size) {ok=false;return;}
        value.assign(reinterpret_cast<const char*>(data+at),length);at+=length;
    };
    auto shader=[&](DecodedPipelineKey::Shader& code) {
        code.format=plume::RenderShaderFormat(u32());
        string(code.entry,256);
        code.words=u32();
        if(u32()!=0xD16E5701u) {ok=false;return;}   // words spelled out in the key: not a prewarm key
        const uint64_t low=u32(),high=u32();
        code.digest=low|(high<<32);
        if(!code.digest)ok=false;
    };
    auto count=[&](uint32_t limit) -> uint32_t {
        const uint32_t value=u32();
        if(value>limit)ok=false;
        return ok?value:0;
    };
    if(u32()!=2)return false;
    shader(out.vertex);shader(out.pixel);
    auto& p=out.pipeline;
    p.depthFunction=plume::RenderComparisonFunction(u32());p.depthClipEnabled=flag();p.depthBias=int32_t(u32());
    p.depthBiasClamp=std::bit_cast<float>(u32());p.slopeScaledDepthBias=std::bit_cast<float>(u32());
    p.dynamicDepthBiasEnabled=flag();p.depthEnabled=flag();p.depthWriteEnabled=flag();
    p.stencilEnabled=flag();p.stencilReadMask=u32();p.stencilWriteMask=u32();p.stencilReference=u32();
    auto stencil=[&](plume::RenderStencilFaceDesc& face) {
        face.passOp=plume::RenderStencilOp(u32());face.failOp=plume::RenderStencilOp(u32());
        face.depthFailOp=plume::RenderStencilOp(u32());face.compareFunction=plume::RenderComparisonFunction(u32());
    };
    stencil(p.stencilFrontFace);stencil(p.stencilBackFace);
    p.multisampling.sampleCount=u32();p.multisampling.sampleLocationsEnabled=flag();
    if(p.multisampling.sampleLocationsEnabled)
        for(auto& xy:p.multisampling.sampleLocations) {xy.x=int8_t(u32());xy.y=int8_t(u32());}
    p.alphaToCoverageEnabled=flag();p.primitiveTopology=plume::RenderPrimitiveTopology(u32());
    p.cullMode=plume::RenderCullMode(u32());p.fillMode=plume::RenderFillMode(u32());p.frontFace=plume::RenderFrontFace(u32());
    p.renderTargetCount=count(plume::RenderGraphicsPipelineDesc::MaxRenderTargets);
    for(uint32_t i=0;i<p.renderTargetCount;++i) {
        p.renderTargetFormat[i]=plume::RenderFormat(u32());auto& blend=p.renderTargetBlend[i];
        blend.blendEnabled=flag();blend.srcBlend=plume::RenderBlend(u32());blend.dstBlend=plume::RenderBlend(u32());
        blend.blendOp=plume::RenderBlendOperation(u32());blend.srcBlendAlpha=plume::RenderBlend(u32());
        blend.dstBlendAlpha=plume::RenderBlend(u32());blend.blendOpAlpha=plume::RenderBlendOperation(u32());
        blend.renderTargetWriteMask=uint8_t(u32());
    }
    p.logicOpEnabled=flag();p.logicOp=plume::RenderLogicOperation(u32());p.depthTargetFormat=plume::RenderFormat(u32());
    out.slots.resize(count(64));
    for(auto& slot:out.slots) {
        slot.index=u32();slot.stride=u32();slot.classification=plume::RenderInputSlotClassification(u32());
    }
    out.elements.resize(count(128));
    for(auto& element:out.elements) {
        if(flag()) {
            auto& name=out.semantics.emplace_back();
            string(name,255);
            element.semanticName=name.c_str();
        }
        element.semanticIndex=u32();element.location=u32();element.format=plume::RenderFormat(u32());
        element.slotIndex=u32();element.alignedByteOffset=u32();
    }
    out.specs.resize(count(128));
    for(auto& spec:out.specs) {spec.index=u32();spec.value=u32();}
    auto& l=out.layout;
    l.isLocal=flag();l.allowInputLayout=flag();
    if(u32()!=0)ok=false;   // root descriptors: never in a cacheable key
    out.pushes.resize(count(64));
    for(auto& push:out.pushes) {push.binding=u32();push.set=u32();push.offset=u32();push.size=u32();push.stageFlags=u32();}
    const uint32_t set_count=count(32);
    out.sets.resize(set_count);out.ranges.resize(set_count);
    for(uint32_t i=0;i<set_count;++i) {
        auto& set=out.sets[i];
        set.lastRangeIsBoundless=flag();set.boundlessRangeSize=u32();
        out.ranges[i].resize(count(128));
        for(auto& range:out.ranges[i]) {
            range.type=plume::RenderDescriptorRangeType(u32());range.binding=u32();range.count=u32();
        }
    }
    if(!ok || at!=size)return false;
    p.inputSlots=out.slots.empty()?nullptr:out.slots.data();p.inputSlotsCount=uint32_t(out.slots.size());
    p.inputElements=out.elements.empty()?nullptr:out.elements.data();p.inputElementsCount=uint32_t(out.elements.size());
    p.specConstants=out.specs.empty()?nullptr:out.specs.data();p.specConstantsCount=uint32_t(out.specs.size());
    for(uint32_t i=0;i<set_count;++i) {
        out.sets[i].descriptorRanges=out.ranges[i].empty()?nullptr:out.ranges[i].data();
        out.sets[i].descriptorRangesCount=uint32_t(out.ranges[i].size());
    }
    l.pushConstantRanges=out.pushes.empty()?nullptr:out.pushes.data();l.pushConstantRangesCount=uint32_t(out.pushes.size());
    l.descriptorSetDescs=out.sets.empty()?nullptr:out.sets.data();l.descriptorSetDescsCount=set_count;
    return true;
}
}
