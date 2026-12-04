#include "native_renderer/pipeline_cache_key.h"
#include <array>
#include <bit>
#include <cstdint>
#include <iostream>
#include <string>
#include <unordered_map>
#include <utility>

using namespace thps::native_renderer;
using namespace plume;

namespace {
// Only authored descriptor values and SPIR-V-shaped words are needed here.
// This checks the cache contract without constructing a device or compiling
// shaders; GPU tests separately qualify the resulting pipelines.
struct Fixture {
    RenderGraphicsPipelineDesc pipeline;
    RenderPipelineLayoutDesc layout;
    std::array<RenderInputSlot,2> slots{{{0,28},{1,16}}};
    std::array<std::string,2> semantics{{"POSITION","COLOR"}};
    std::array<RenderInputElement,2> elements{{
        {nullptr,0,0,RenderFormat::R32G32B32_FLOAT,0,0},
        {nullptr,0,1,RenderFormat::R32G32B32A32_FLOAT,0,12}}};
    std::array<RenderSpecConstant,2> specs{{{0,1},{7,23}}};
    std::array<RenderPushConstantRange,2> pushes{{
        {0,0,0,20,RenderShaderStageFlag::VERTEX|RenderShaderStageFlag::PIXEL},
        {1,0,20,4,RenderShaderStageFlag::PIXEL}}};
    std::array<RenderDescriptorRange,2> ranges{{
        {RenderDescriptorRangeType::TEXTURE,0,1},
        {RenderDescriptorRangeType::SAMPLER,1,1}}};
    std::array<RenderDescriptorSetDesc,2> sets{};
    std::vector<uint32_t> vertex{0x07230203,0x00010000,0,5,0,0x00010000};
    std::vector<uint32_t> pixel{0x07230203,0x00010000,0,9,0,0x00010000};
    std::string vertex_entry="main",pixel_entry="main";
    RenderShaderFormat vertex_format=RenderShaderFormat::SPIRV;
    RenderShaderFormat pixel_format=RenderShaderFormat::SPIRV;

    Fixture() {
        pipeline.depthClipEnabled=true;
        pipeline.depthFunction=RenderComparisonFunction::LESS_EQUAL;
        pipeline.depthEnabled=pipeline.depthWriteEnabled=true;
        pipeline.depthTargetFormat=RenderFormat::D32_FLOAT_S8_UINT;
        pipeline.renderTargetCount=1;
        pipeline.renderTargetFormat[0]=RenderFormat::R8G8B8A8_UNORM;
        for(auto& blend:pipeline.renderTargetBlend)blend=RenderBlendDesc::Copy();
        pipeline.inputSlotsCount=1;pipeline.inputElementsCount=2;
        pipeline.specConstantsCount=2;
        layout.allowInputLayout=true;
        layout.pushConstantRangesCount=1;layout.descriptorSetDescsCount=1;
        sets[0].descriptorRangesCount=2;
        sets[1].descriptorRangesCount=1;
    }

    template<class Change>
    std::optional<PipelineCacheKey> key(Change change) const {
        auto pd=pipeline;auto ld=layout;
        auto inputs=elements;auto descriptor_sets=sets;
        for(size_t i=0;i<inputs.size();++i)inputs[i].semanticName=semantics[i].c_str();
        for(auto& set:descriptor_sets)set.descriptorRanges=ranges.data();
        pd.inputSlots=slots.data();pd.inputElements=inputs.data();pd.specConstants=specs.data();
        ld.pushConstantRanges=pushes.data();ld.descriptorSetDescs=descriptor_sets.data();
        change(pd,ld);
        return make_pipeline_cache_key(pd,ld,{vertex,vertex_entry,vertex_format},
                                            {pixel,pixel_entry,pixel_format});
    }
    std::optional<PipelineCacheKey> key() const {
        return key([](auto&,auto&){});
    }
};
struct DeliberateCollision {
    size_t operator()(const PipelineCacheKey&) const noexcept {return 0;}
};
}

int main() {
    unsigned cases=0,failed=0;
    const auto check=[&](bool ok,const char* name) {
        ++cases;
        if(!ok){++failed;std::cerr<<"pipeline cache key: "<<name<<'\n';}
    };
    const Fixture original;
    const auto baseline=original.key();
    if(!baseline){std::cerr<<"pipeline cache key: baseline rejected\n";return 1;}
    const auto different=[&](const char* name,auto change) {
        auto fixture=original;change(fixture);const auto key=fixture.key();
        check(key && *key!=*baseline,name);
    };
    const auto reject=[&](const char* name,auto change) {
        auto fixture=original;change(fixture);check(!fixture.key(),name);
    };
    const auto reject_descriptors=[&](const char* name,auto change) {
        check(!original.key(change),name);
    };

    // Distinct backing arrays/strings with identical values must reuse the key.
    const auto copied=Fixture(original).key();
    check(copied && *copied==*baseline,"equivalent independent allocations");
    check(copied && pipeline_cache_key_hash(*copied)==pipeline_cache_key_hash(*baseline),
          "equal keys have equal hashes");
    const auto handles=original.key([](auto& pd,auto&) {
        pd.pipelineLayout=reinterpret_cast<const RenderPipelineLayout*>(uintptr_t(1));
        pd.vertexShader=reinterpret_cast<const RenderShader*>(uintptr_t(2));
        pd.pixelShader=reinterpret_cast<const RenderShader*>(uintptr_t(3));
    });
    check(handles && *handles==*baseline,"device object addresses excluded");
    auto mutable_fixture=original;
    const auto owned=mutable_fixture.key();
    mutable_fixture.vertex[3]^=1;mutable_fixture.pixel[3]^=1;
    mutable_fixture.semantics[0]="changed";mutable_fixture.ranges[0].binding=17;
    check(owned && *owned==*baseline,"key owns pointed-to shader/layout/input contents");

#define DIFFERENT(field,value) different(#field,[](auto& f){f.field=value;})
    DIFFERENT(vertex[3],7);DIFFERENT(pixel[3],11);
    different("vertex code length",[](auto& f){f.vertex.push_back(0);});
    different("pixel code length",[](auto& f){f.pixel.push_back(0);});
    DIFFERENT(vertex_entry,"alternate_vertex");DIFFERENT(pixel_entry,"alternate_pixel");
    DIFFERENT(vertex_format,RenderShaderFormat::DXIL);
    DIFFERENT(pixel_format,RenderShaderFormat::DXIL);
    different("shader stage ordering",[](auto& f){std::swap(f.vertex,f.pixel);});
    DIFFERENT(specs[0].index,1);DIFFERENT(specs[0].value,0);
    DIFFERENT(specs[1].index,8);DIFFERENT(specs[1].value,24);
    DIFFERENT(pipeline.specConstantsCount,1);
    different("specialization ordering",[](auto& f){std::swap(f.specs[0],f.specs[1]);});

    DIFFERENT(pipeline.inputSlotsCount,2);DIFFERENT(slots[0].index,3);
    DIFFERENT(slots[0].stride,32);
    DIFFERENT(slots[0].classification,RenderInputSlotClassification::PER_INSTANCE_DATA);
    DIFFERENT(pipeline.inputElementsCount,1);
    DIFFERENT(semantics[0],"OTHER");DIFFERENT(elements[0].semanticIndex,1);
    DIFFERENT(elements[0].location,7);DIFFERENT(elements[0].slotIndex,1);
    DIFFERENT(elements[0].format,RenderFormat::R32G32B32A32_FLOAT);
    DIFFERENT(elements[1].alignedByteOffset,16);
    different("input element ordering",[](auto& f){std::swap(f.elements[0],f.elements[1]);});

    DIFFERENT(pipeline.depthFunction,RenderComparisonFunction::GREATER);
    DIFFERENT(pipeline.depthClipEnabled,false);DIFFERENT(pipeline.depthBias,1200);
    DIFFERENT(pipeline.depthBiasClamp,1.f);DIFFERENT(pipeline.slopeScaledDepthBias,2.f);
    DIFFERENT(pipeline.dynamicDepthBiasEnabled,true);
    DIFFERENT(pipeline.depthEnabled,false);DIFFERENT(pipeline.depthWriteEnabled,false);
    DIFFERENT(pipeline.depthBiasClamp,-0.f);DIFFERENT(pipeline.slopeScaledDepthBias,-0.f);
    DIFFERENT(pipeline.stencilEnabled,true);DIFFERENT(pipeline.stencilReadMask,255);
    DIFFERENT(pipeline.stencilWriteMask,0);DIFFERENT(pipeline.stencilReference,173);
    DIFFERENT(pipeline.stencilFrontFace.passOp,RenderStencilOp::REPLACE);
    DIFFERENT(pipeline.stencilFrontFace.failOp,RenderStencilOp::ZERO);
    DIFFERENT(pipeline.stencilFrontFace.depthFailOp,RenderStencilOp::INVERT);
    DIFFERENT(pipeline.stencilFrontFace.compareFunction,RenderComparisonFunction::EQUAL);
    DIFFERENT(pipeline.stencilBackFace.passOp,RenderStencilOp::REPLACE);
    DIFFERENT(pipeline.stencilBackFace.failOp,RenderStencilOp::ZERO);
    DIFFERENT(pipeline.stencilBackFace.depthFailOp,RenderStencilOp::INVERT);
    DIFFERENT(pipeline.stencilBackFace.compareFunction,RenderComparisonFunction::EQUAL);
    DIFFERENT(pipeline.multisampling.sampleCount,2);
    DIFFERENT(pipeline.multisampling.sampleLocationsEnabled,true);
    // Schema 2: the locations are in the key only while they are enabled, and only the targets up to the count.
    {
        auto enabled=original;enabled.pipeline.multisampling.sampleLocationsEnabled=true;
        const auto with=enabled.key();
        const auto location=[&](auto change,const char* what) {
            auto changed=enabled;change(changed.pipeline.multisampling);
            const auto key=changed.key();check(key && with && !(*key==*with),what);
        };
        location([](auto& m){m.sampleLocations[0].x=-3;},"enabled sample location 0 x is part of the key");
        location([](auto& m){m.sampleLocations[0].y=5;},"enabled sample location 0 y is part of the key");
        location([](auto& m){m.sampleLocations[15].x=7;},"enabled sample location 15 x is part of the key");
        location([](auto& m){m.sampleLocations[15].y=-8;},"enabled sample location 15 y is part of the key");
        auto disabled=original;disabled.pipeline.multisampling.sampleLocations[0].x=-3;
        const auto ignored=disabled.key();
        check(ignored && *ignored==*baseline,"disabled sample locations are not part of the key");
    }
    DIFFERENT(pipeline.alphaToCoverageEnabled,true);
    DIFFERENT(pipeline.primitiveTopology,RenderPrimitiveTopology::TRIANGLE_STRIP);
    DIFFERENT(pipeline.cullMode,RenderCullMode::BACK);
    DIFFERENT(pipeline.fillMode,RenderFillMode::WIREFRAME);
    DIFFERENT(pipeline.frontFace,RenderFrontFace::COUNTER_CLOCKWISE);
    DIFFERENT(pipeline.renderTargetCount,2);
    DIFFERENT(pipeline.renderTargetFormat[0],RenderFormat::R32_FLOAT);
    {
        auto eight=original;eight.pipeline.renderTargetCount=8;
        const auto with=eight.key();
        auto changed=eight;changed.pipeline.renderTargetFormat[7]=RenderFormat::R32_FLOAT;
        const auto key=changed.key();
        check(key && with && !(*key==*with),"render target 7's format is part of an 8-target key");
        auto beyond=original;beyond.pipeline.renderTargetFormat[7]=RenderFormat::R32_FLOAT;
        const auto ignored=beyond.key();
        check(ignored && *ignored==*baseline,"a target past the count is not part of the key");
    }
    DIFFERENT(pipeline.renderTargetBlend[0].blendEnabled,true);
    DIFFERENT(pipeline.renderTargetBlend[0].srcBlend,RenderBlend::SRC_ALPHA);
    DIFFERENT(pipeline.renderTargetBlend[0].dstBlend,RenderBlend::INV_SRC_ALPHA);
    DIFFERENT(pipeline.renderTargetBlend[0].blendOp,RenderBlendOperation::SUBTRACT);
    DIFFERENT(pipeline.renderTargetBlend[0].srcBlendAlpha,RenderBlend::SRC_ALPHA);
    DIFFERENT(pipeline.renderTargetBlend[0].dstBlendAlpha,RenderBlend::INV_SRC_ALPHA);
    DIFFERENT(pipeline.renderTargetBlend[0].blendOpAlpha,RenderBlendOperation::MAX);
    DIFFERENT(pipeline.renderTargetBlend[0].renderTargetWriteMask,7);
    different("target 7's write mask in an 8-target key",[](auto& f){f.pipeline.renderTargetCount=8;f.pipeline.renderTargetBlend[7].renderTargetWriteMask=0;});
    {
        auto beyond=original;beyond.pipeline.renderTargetBlend[7].renderTargetWriteMask=0;
        const auto ignored=beyond.key();
        check(ignored && *ignored==*baseline,"a blend past the target count is not part of the key");
    }
    DIFFERENT(pipeline.logicOpEnabled,true);DIFFERENT(pipeline.logicOp,RenderLogicOperation::XOR);
    DIFFERENT(pipeline.depthTargetFormat,RenderFormat::UNKNOWN);

    DIFFERENT(layout.allowInputLayout,false);
    DIFFERENT(layout.pushConstantRangesCount,2);
    DIFFERENT(pushes[0].binding,1);DIFFERENT(pushes[0].set,1);
    DIFFERENT(pushes[0].offset,4);DIFFERENT(pushes[0].size,24);
    DIFFERENT(pushes[0].stageFlags,RenderShaderStageFlag::PIXEL);
    DIFFERENT(layout.descriptorSetDescsCount,2);
    DIFFERENT(sets[0].descriptorRangesCount,1);
    DIFFERENT(ranges[0].type,RenderDescriptorRangeType::STRUCTURED_BUFFER);
    DIFFERENT(ranges[0].binding,32);DIFFERENT(ranges[0].count,2);
    different("descriptor range ordering",[](auto& f){std::swap(f.ranges[0],f.ranges[1]);});
#undef DIFFERENT

    // Absent lists must not acquire pointer identity. Their zero count, rather
    // than a stale stack address, determines whether they participate.
    auto empty=original;
    empty.pipeline.inputSlotsCount=empty.pipeline.inputElementsCount=empty.pipeline.specConstantsCount=0;
    empty.layout.pushConstantRangesCount=empty.layout.descriptorSetDescsCount=0;
    const auto empty_key=empty.key();
    const auto empty_null=empty.key([](auto& pd,auto& ld) {
        pd.inputSlots=nullptr;pd.inputElements=nullptr;pd.specConstants=nullptr;
        ld.pushConstantRanges=nullptr;ld.descriptorSetDescs=nullptr;
    });
    check(empty_key && empty_null && *empty_key==*empty_null,"zero-count lists ignore pointer values");

    // Reject states whose ownership/interpretation is deliberately unsupported.
    reject("empty vertex code",[](auto& f){f.vertex.clear();});
    reject("empty pixel code",[](auto& f){f.pixel.clear();});
    reject("empty vertex entry",[](auto& f){f.vertex_entry.clear();});
    reject("empty pixel entry",[](auto& f){f.pixel_entry.clear();});
    reject("embedded NUL vertex entry",[](auto& f){f.vertex_entry=std::string("main\0other",10);});
    reject("embedded NUL pixel entry",[](auto& f){f.pixel_entry=std::string("main\0other",10);});
    reject("oversized vertex entry",[](auto& f){f.vertex_entry.assign(257,'v');});
    reject("oversized pixel entry",[](auto& f){f.pixel_entry.assign(257,'p');});
    reject("oversized input semantic",[](auto& f){f.semantics[0].assign(256,'s');});
    reject("local layout",[](auto& f){f.layout.isLocal=true;});
    reject("boundless layout",[](auto& f){f.sets[0].lastRangeIsBoundless=true;f.sets[0].boundlessRangeSize=16;});
    reject("boundless size without flag",[](auto& f){f.sets[0].boundlessRangeSize=16;});
    reject_descriptors("geometry shader",[](auto& pd,auto&) {
        pd.geometryShader=reinterpret_cast<const RenderShader*>(uintptr_t(1));
    });
    const RenderRootDescriptorDesc root(0,0,RenderRootDescriptorType::CONSTANT_BUFFER);
    reject_descriptors("root descriptor",[&](auto&,auto& ld) {
        ld.rootDescriptorDescs=&root;ld.rootDescriptorDescsCount=1;
    });
    const RenderSampler* immutable=nullptr;
    reject("immutable sampler array",[&](auto& f){f.ranges[1].immutableSampler=&immutable;});

    reject_descriptors("missing input slots",[](auto& pd,auto&){pd.inputSlots=nullptr;});
    reject_descriptors("missing input elements",[](auto& pd,auto&){pd.inputElements=nullptr;});
    reject_descriptors("missing specs",[](auto& pd,auto&){pd.specConstants=nullptr;});
    reject_descriptors("missing push ranges",[](auto&,auto& ld){ld.pushConstantRanges=nullptr;});
    reject_descriptors("missing descriptor sets",[](auto&,auto& ld){ld.descriptorSetDescs=nullptr;});
    const RenderDescriptorSetDesc missing_ranges(nullptr,1);
    reject_descriptors("missing nested descriptor ranges",[&](auto&,auto& ld) {
        ld.descriptorSetDescs=&missing_ranges;
    });
    reject("slot count bound",[](auto& f){f.pipeline.inputSlotsCount=65;});
    reject("element count bound",[](auto& f){f.pipeline.inputElementsCount=129;});
    reject("spec count bound",[](auto& f){f.pipeline.specConstantsCount=129;});
    reject("push range count bound",[](auto& f){f.layout.pushConstantRangesCount=65;});
    reject("set count bound",[](auto& f){f.layout.descriptorSetDescsCount=33;});
    reject("range count bound",[](auto& f){f.sets[0].descriptorRangesCount=129;});
    reject("render target count bound",[](auto& f){f.pipeline.renderTargetCount=9;});
    reject("vertex byte bound",[](auto& f){f.vertex.resize(262145);});
    reject("pixel byte bound",[](auto& f){f.pixel.resize(262145);});

    auto partition_a=original,partition_b=original;
    // Preserve concatenated shader words while moving the stage boundary.
    // Complete shader content includes its length and stage, not just a blob.
    partition_b.vertex.push_back(partition_b.pixel.front());
    partition_b.pixel.erase(partition_b.pixel.begin());
    const auto key_a=partition_a.key(),key_b=partition_b.key();
    check(key_a && key_b && *key_a!=*key_b,"shader stage boundaries are unambiguous");

    // Hashes are never equality. This deliberately puts unequal complete keys
    // in the same bucket, and confirms that value equality keeps both entries.
    auto alternate=original;alternate.pipeline.stencilReference=173;
    const auto alternate_key=alternate.key();
    std::unordered_map<PipelineCacheKey,unsigned,DeliberateCollision> collisions;
    collisions.emplace(*baseline,11);
    if(alternate_key)collisions.emplace(*alternate_key,29);
    check(alternate_key && collisions.size()==2 && collisions.at(*baseline)==11 &&
          collisions.at(*alternate_key)==29,"forced hash collision preserves distinct keys");
    // native_pipeline_prewarm: a digest key decodes into descriptors that encode back to the same bytes, and anything else is refused.
    {
        const uint64_t vertex_digest=0x1122334455667788ull,pixel_digest=0x99AABBCCDDEEFF01ull;
        const auto digest_key=[&](const Fixture& f,auto change) {
            auto pd=f.pipeline;auto ld=f.layout;
            auto inputs=f.elements;auto descriptor_sets=f.sets;
            for(size_t i=0;i<inputs.size();++i)inputs[i].semanticName=f.semantics[i].c_str();
            for(auto& set:descriptor_sets)set.descriptorRanges=f.ranges.data();
            pd.inputSlots=f.slots.data();pd.inputElements=inputs.data();pd.specConstants=f.specs.data();
            ld.pushConstantRanges=f.pushes.data();ld.descriptorSetDescs=descriptor_sets.data();
            change(pd,ld);
            return make_pipeline_cache_key(pd,ld,{f.vertex,f.vertex_entry,f.vertex_format,vertex_digest},
                                           {f.pixel,f.pixel_entry,f.pixel_format,pixel_digest});
        };
        const auto round_trip=[&](const char* name,const Fixture& f,auto change) {
            const auto key=digest_key(f,change);
            DecodedPipelineKey decoded;
            const bool read=key && decode_pipeline_cache_key(*key,decoded);
            check(read,name);
            if(!read)return;
            check(decoded.vertex.digest==vertex_digest && decoded.pixel.digest==pixel_digest &&
                  decoded.vertex.words==f.vertex.size() && decoded.pixel.words==f.pixel.size(),name);
            // The words are what the prewarm file holds for the digest; any words of the right count stand for them in the key.
            const std::vector<uint32_t> vertex_words(decoded.vertex.words,0x07230203u),pixel_words(decoded.pixel.words,0x07230203u);
            DecodedPipelineKey moved=std::move(decoded);   // the prewarm keeps decoded keys in a vector: pointers must survive a move
            const auto again=make_pipeline_cache_key(moved.pipeline,moved.layout,
                {vertex_words,moved.vertex.entry,moved.vertex.format,moved.vertex.digest},
                {pixel_words,moved.pixel.entry,moved.pixel.format,moved.pixel.digest});
            check(again && *again==*key,name);
        };
        round_trip("prewarm round trip: baseline",original,[](auto&,auto&){});
        round_trip("prewarm round trip: no lists",original,[](auto& pd,auto& ld) {
            pd.inputSlotsCount=pd.inputElementsCount=pd.specConstantsCount=0;ld.pushConstantRangesCount=ld.descriptorSetDescsCount=0;
        });
        round_trip("prewarm round trip: every field set",original,[](auto& pd,auto& ld) {
            pd.depthBias=-1200;pd.depthBiasClamp=-0.f;pd.slopeScaledDepthBias=2.5f;pd.dynamicDepthBiasEnabled=true;
            pd.stencilEnabled=true;pd.stencilReadMask=0x7F;pd.stencilWriteMask=3;pd.stencilReference=173;
            pd.stencilFrontFace.passOp=RenderStencilOp::REPLACE;pd.stencilBackFace.compareFunction=RenderComparisonFunction::EQUAL;
            pd.multisampling.sampleCount=4;pd.multisampling.sampleLocationsEnabled=true;
            pd.multisampling.sampleLocations[0].x=-8;pd.multisampling.sampleLocations[15].y=7;
            pd.alphaToCoverageEnabled=true;pd.primitiveTopology=RenderPrimitiveTopology::TRIANGLE_STRIP;
            pd.cullMode=RenderCullMode::BACK;pd.frontFace=RenderFrontFace::COUNTER_CLOCKWISE;
            pd.renderTargetCount=8;pd.renderTargetFormat[7]=RenderFormat::R32_FLOAT;pd.renderTargetBlend[7]=RenderBlendDesc::AlphaBlend();
            pd.renderTargetBlend[7].renderTargetWriteMask=5;pd.logicOpEnabled=true;pd.logicOp=RenderLogicOperation::XOR;
            pd.inputElementsCount=2;ld.pushConstantRangesCount=2;ld.descriptorSetDescsCount=2;
        });
        {
            auto unnamed=original;
            const auto key=[&] {
                auto f=unnamed;
                return digest_key(f,[](auto& pd,auto&) {
                    static RenderInputElement element{nullptr,3,4,RenderFormat::R32G32_FLOAT,0,8};
                    pd.inputElements=&element;pd.inputElementsCount=1;
                });
            }();
            DecodedPipelineKey decoded;
            check(key && decode_pipeline_cache_key(*key,decoded) && decoded.elements.size()==1 && decoded.elements[0].semanticName==nullptr,
                  "prewarm round trip: an element without a semantic name");
        }
        {
            const auto key=digest_key(original,[](auto&,auto&){});
            DecodedPipelineKey decoded;
            check(key && decode_pipeline_cache_key(*key,decoded) && decoded.texture_bindings()==std::vector<uint32_t>{0},
                  "prewarm: the texture ranges' bindings");
            auto truncated=*key;truncated.bytes.pop_back();
            check(!decode_pipeline_cache_key(truncated,decoded),"prewarm: a truncated key is refused");
            auto trailing=*key;trailing.bytes.push_back(0);
            check(!decode_pipeline_cache_key(trailing,decoded),"prewarm: trailing bytes are refused");
            auto schema=*key;schema.bytes[0]=3;
            check(!decode_pipeline_cache_key(schema,decoded),"prewarm: another key schema is refused");
            check(!decode_pipeline_cache_key(*baseline,decoded),"prewarm: a key that spells out its words is refused");
            // A flag that is not 0 or 1 cannot be told from its re-encoding: refused. depthClipEnabled follows the two shaders and depthFunction.
            auto bad_flag=*key;
            const size_t vertex_bytes=4+4+original.vertex_entry.size()+4+12,pixel_bytes=4+4+original.pixel_entry.size()+4+12;
            const size_t clip=4+vertex_bytes+pixel_bytes+4;
            bad_flag.bytes[clip]=2;
            check(!decode_pipeline_cache_key(bad_flag,decoded),"prewarm: a flag other than 0 or 1 is refused");
        }
    }
    std::cout<<"pipeline cache key cases="<<cases<<" failed="<<failed<<" cpu_only=true\n";
    return failed?1:0;
}
