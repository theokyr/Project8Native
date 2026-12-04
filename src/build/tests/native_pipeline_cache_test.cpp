#include "native_renderer/renderer.h"
#include <array>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string_view>
using namespace thps::native_renderer;
namespace {
constexpr std::array<uint8_t,4> background{31,79,151,173};
ShaderArtifact shader(const std::filesystem::path& dir,const char* name) {
    std::ifstream in(dir/name,std::ios::binary|std::ios::ate);const auto size=in.tellg();
    if(!in || size<20 || size>1048576 || size%4)throw Error(ErrorCode::invalid_input,"Cache fixture shader size");
    ShaderArtifact result;result.spirv.edit().resize(size/4);in.seekg(0);
    in.read(reinterpret_cast<char*>(result.spirv.edit().data()),size);
    if(!in)throw Error(ErrorCode::invalid_input,"Cache fixture shader read");return result;
}
bool equal(const Image& a,const Image& b) {
    return a.width==b.width && a.height==b.height && a.samples==b.samples && a.rgba==b.rgba &&
        a.sample_rgba==b.sample_rgba && a.depth.size()==b.depth.size() &&
        !std::memcmp(a.depth.data(),b.depth.data(),a.depth.size()*sizeof(float));
}
void require_shape(const Image& image) {
    if(image.width!=8 || image.height!=8 || image.rgba.size()!=256 ||
       image.depth.size()!=64*image.samples || (image.samples==2 && image.sample_rgba.size()!=512))
        throw Error(ErrorCode::readback,"Cache fixture readback shape");
}
void expect(const Image& image,const std::array<uint8_t,4>& color,float depth) {
    require_shape(image);
    const auto& bytes=image.samples==2?image.sample_rgba:image.rgba;
    for(size_t i=0;i<image.depth.size();++i) {
        if(image.depth[i]!=depth)throw Error(ErrorCode::readback,"Cache fixture literal depth witness");
        for(size_t c=0;c<4;++c)if(std::abs(int(bytes[i*4+c])-int(color[c]))>1)
            throw Error(ErrorCode::readback,"Cache fixture literal color witness");
    }
}
DrawPacket color(const std::filesystem::path& dir,uint32_t stride=28) {
    DrawPacket p;p.abi=DrawPacket::Abi::scene_color_v1;p.frame_id=p.draw_id=p.resource_generation=1;
    p.width=p.height=8;p.samples=2;p.stride=stride;p.viewport={0,0,8,8,0,1};p.scissor={0,0,8,8};
    p.initial_clear=DrawPacket::AttachmentClear{background,.75f,173};
    p.depth_test=p.depth_write=true;p.depth_compare=DrawPacket::Compare::less_equal;
    p.vertex_shader=shader(dir,"bringup.vert.spv");p.pixel_shader=shader(dir,"bringup.frag.spv");
    for(unsigned i=0;i<4;++i) {
        std::vector<float> v{i&1?1.f:-1.f,i&2?1.f:-1.f,.5f};
        if(stride==32)v.push_back(1.f);
        v.insert(v.end(),{1.f,0.f,0.f,.5f});
        const auto size=p.vertices.size();p.vertices.resize(size+stride);std::memcpy(p.vertices.data()+size,v.data(),stride);
    }
    p.indices={0,1,2,2,1,3};return p;
}
DrawPacket textured(const std::filesystem::path& dir) {
    auto p=color(dir);p.abi=DrawPacket::Abi::scene_textured_v1;p.vertices.clear();
    p.vertex_shader=shader(dir,"scene_textured.vert.spv");p.vertex_shader.source_hash=0xDE49B6743186CEB8ull;
    p.pixel_shader=shader(dir,"scene_world_textured.frag.spv");p.pixel_shader.source_hash=0x15941A9C1062510Full;
    for(unsigned i=0;i<4;++i) {
        const std::array<float,7> v{i&1?1.f:-1.f,i&2?1.f:-1.f,.5f,1.f,std::bit_cast<float>(0xffffffffu),.5f,.5f};
        const auto size=p.vertices.size();p.vertices.resize(size+sizeof(v));std::memcpy(p.vertices.data()+size,v.data(),sizeof(v));
    }
    p.pixel_constants.push_back(std::bit_cast<std::array<uint32_t,4>>(std::array<float,4>{1,1,1,1}));
    TexturePacket t;t.width=t.height=1;t.row_bytes=4;t.rgba={61,89,113,64};p.textures.push_back(t);return p;
}
struct Case {const char* name;DrawPacket packet;bool same_pipeline_as_previous=false;};
}
int main(int argc,char** argv) {try {
    const char* enabled=std::getenv("THPS_NATIVE_VULKAN_TESTS");
    if(!enabled || std::string_view(enabled)!="1")return 77;
    if(argc!=2)throw Error(ErrorCode::invalid_input,"Expected shader directory");
    std::vector<Case> cases;
    auto add=[&](const char* name,const DrawPacket& p,bool same=false){cases.push_back({name,p,same});};
    auto p=color(argv[1]);add("color28",p);
    p=color(argv[1],32);add("same shaders stride32",p);
    p.stencil_equal=172;add("stencil fail",p);
    p.stencil_equal=173;add("stencil pass",p);
    p.stencil_equal.reset();p.depth_compare=DrawPacket::Compare::greater;add("depth reject",p);
    p.depth_compare=DrawPacket::Compare::less_equal;p.depth_write=false;add("depth read only",p);
    p=color(argv[1]);p.abi=DrawPacket::Abi::authored_color_v1;p.samples=1;p.blend=true;
    p.color_blend=p.alpha_blend={DrawPacket::BlendFactor::source_alpha,DrawPacket::BlendFactor::inverse_source_alpha,DrawPacket::BlendOperation::add};
    add("blend",p);p.color_write_mask=1;add("write mask",p);
    p=color(argv[1]);p.alpha_test=true;p.alpha_compare=DrawPacket::Compare::greater;p.alpha_reference=.75f;
    add("shader ignores alpha",p);
    p.pixel_shader=shader(argv[1],"scene_color.frag.spv");add("same source hash changed shader",p);
    p.alpha_reference=.25f;add("changed push constants",p,true);
    p=textured(argv[1]);add("textured alpha off",p);
    p.alpha_test=true;p.alpha_compare=DrawPacket::Compare::greater;p.alpha_reference=.5f;add("alpha specialization rejects",p);
    p.alpha_reference=.1f;add("alpha push accepts",p,true);
    p.textures[0].rgba={211,29,7,255};add("changed texture on hit",p,true);
    p.pixel_constants[0]=std::bit_cast<std::array<uint32_t,4>>(std::array<float,4>{.5f,1,1,1});
    add("changed material on hit",p,true);
    p=color(argv[1]);p.abi=DrawPacket::Abi::authored_color_v1;p.samples=1;add("single sample",p);
    p.samples=2;p.abi=DrawPacket::Abi::scene_color_v1;add("two samples again",p);
    std::vector<Image> oracle;Image combined_oracle{};uint64_t cached_pipelines=0,uncached_pipelines=0;
    // Sessions are sequential: Plume dispatch has exclusive process ownership.
    for(bool cached:{false,true}) {
        RenderSession session({.profile=true,.pipeline_cache=cached});
        uint64_t warm_creations=0;
        for(unsigned round=0;round<3;++round)for(size_t i=0;i<cases.size();++i) {
            auto draw=cases[i].packet;draw.frame_id=1+round*cases.size()+i;
            const auto before=session.performance().pipeline_creations;
            auto image=session.render_pass(std::span(&draw,1));session.retire_frame();
            require_shape(image);
            const auto after=session.performance().pipeline_creations;
            if(cached && ((round>0 || cases[i].same_pipeline_as_previous) && after!=before))
                throw Error(ErrorCode::creation,std::string("Expected cache hit: ")+cases[i].name);
            if(!cached && after!=before+1)throw Error(ErrorCode::creation,"Disabled cache reused a pipeline");
            if(!cached && !round)oracle.push_back(image);
            else if(!equal(image,oracle[i]))throw Error(ErrorCode::readback,std::string("Cache RGBA/depth mismatch: ")+cases[i].name);
            if(!round && i+1==cases.size())warm_creations=after;
        }
        // Several leases coexist until a single submission completes.
        std::array<DrawPacket,3> combined{cases[0].packet,cases[1].packet,cases[0].packet};
        for(size_t i=0;i<combined.size();++i) {
            combined[i].draw_id=i+1;
            combined[i].scissor={int(i*3),0,int(i==2?8:(i+1)*3),8};
            std::array<float,4> rgba{0,0,0,1};rgba[i]=1;
            for(size_t offset=combined[i].stride-16;offset<combined[i].vertices.size();offset+=combined[i].stride)
                std::memcpy(combined[i].vertices.data()+offset,rgba.data(),16);
            if(i)combined[i].initial_clear.reset();
        }
        auto image=session.render_pass(combined);
        require_shape(image);
        if(!cached)combined_oracle=image;
        else if(!equal(image,combined_oracle))throw Error(ErrorCode::readback,"Concurrent pipeline leases changed output");
        for(size_t y=0;y<8;++y)for(size_t x=0;x<8;++x) {
            std::array<uint8_t,4> expected{0,0,0,255};expected[x/3]=255;
            if(std::memcmp(image.rgba.data()+(y*8+x)*4,expected.data(),4))
                throw Error(ErrorCode::readback,"Concurrent pipeline lease color witness");
        }
        const auto stats=session.performance();
        if(stats.pipeline_cache_hits+stats.pipeline_cache_misses+stats.pipeline_cache_bypasses!=stats.draws)
            throw Error(ErrorCode::creation,"Pipeline cache outcome census");
        if(cached) {
            cached_pipelines=stats.pipeline_creations;
            if(cached_pipelines!=warm_creations || stats.shader_creations!=2*cached_pipelines || stats.layout_creations!=cached_pipelines)
                throw Error(ErrorCode::creation,"Warm cache recreated shader, layout or pipeline");
            if(stats.pipeline_cache_bypasses || stats.pipeline_cache_misses!=cached_pipelines ||
               stats.pipeline_cache_entries!=cached_pipelines || !stats.pipeline_cache_key_bytes ||
               stats.pipeline_cache_entries>256 || stats.pipeline_cache_key_bytes>16*1024*1024)
                throw Error(ErrorCode::creation,"Cached fixture census or bounds");
        } else {
            uncached_pipelines=stats.pipeline_creations;
            if(stats.pipeline_cache_hits || stats.pipeline_cache_misses || stats.pipeline_cache_bypasses!=stats.draws ||
               stats.pipeline_cache_entries || stats.pipeline_cache_key_bytes)
                throw Error(ErrorCode::creation,"Disabled cache fixture census");
        }
    }
    // Independent witnesses ensure the differential cases actually exercise state.
    expect(oracle[0],{255,0,0,128},.5f);
    expect(oracle[2],background,.75f);expect(oracle[4],background,.75f);
    expect(oracle[5],{255,0,0,128},.75f);
    expect(oracle[9],background,.75f);expect(oracle[12],background,.75f);
    expect(oracle[13],{61,89,113,64},.5f);
    if(!equal(oracle[0],oracle[1]) || !equal(oracle[1],oracle[3]) ||
       equal(oracle[2],oracle[3]) || equal(oracle[8],oracle[9]) || equal(oracle[9],oracle[10]) ||
       equal(oracle[12],oracle[13]) || equal(oracle[13],oracle[14]) || equal(oracle[14],oracle[15]))
        throw Error(ErrorCode::readback,"Pipeline cache state witnesses are vacuous");
    if(!cached_pipelines || cached_pipelines>=uncached_pipelines)throw Error(ErrorCode::creation,"Cache did not reduce creations");
    {
        // Fill the retained-entry budget with distinct baked stencil references.
        // Overflow must remain correct, uncached, and must not evict warm keys.
        RenderSession session({.profile=true,.pipeline_cache=true});
        auto draw=color(argv[1]);
        for(unsigned reference=0;reference<256;++reference) {
            draw.stencil_equal=uint8_t(reference);
            const auto image=session.render_pass(std::span(&draw,1));session.retire_frame();
            expect(image,reference==173?std::array<uint8_t,4>{255,0,0,128}:background,reference==173?.5f:.75f);
        }
        draw.stencil_equal.reset();
        for(unsigned i=0;i<2;++i) {
            expect(session.render_pass(std::span(&draw,1)),{255,0,0,128},.5f);session.retire_frame();
        }
        draw.stencil_equal=173;
        expect(session.render_pass(std::span(&draw,1)),{255,0,0,128},.5f);
        const auto stats=session.performance();
        if(stats.pipeline_cache_entries!=256 || stats.pipeline_cache_misses!=256 || stats.pipeline_creations!=258 ||
           stats.pipeline_cache_bypasses!=2 || stats.pipeline_cache_hits!=1 || stats.pipeline_cache_key_bytes>16*1024*1024)
            throw Error(ErrorCode::creation,"Pipeline cache full-budget fallback or retained hit");
    }
    std::cout<<"pipeline cache GPU cases="<<cases.size()<<" rounds=3 rgba_depth_exact=true leases=true retire_reuse=true cached_pipelines="
             <<cached_pipelines<<" uncached_pipelines="<<uncached_pipelines<<" bounded_fallback_cases=259 real_vulkan=true\n";
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
