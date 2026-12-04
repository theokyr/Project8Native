#include "native_renderer/renderer.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <string_view>
using namespace thps::native_renderer;
static std::vector<uint32_t> shader(const char* path) {
    std::ifstream in(path,std::ios::binary|std::ios::ate);const auto n=in.tellg();
    if(!in || n<20 || n>1048576 || n%4)throw Error(ErrorCode::invalid_input,"Target load shader size");
    std::vector<uint32_t> out(n/4);in.seekg(0);in.read(reinterpret_cast<char*>(out.data()),n);
    if(!in)throw Error(ErrorCode::invalid_input,"Target load shader read");return out;
}
int main(int argc,char** argv) {try {
    const char* run=std::getenv("THPS_NATIVE_VULKAN_TESTS");if(!run || std::string_view(run)!="1")return 77;
    if(argc!=3)throw Error(ErrorCode::invalid_input,"Expected modulate shader pair");
    const auto vs=shader(argv[1]),ps=shader(argv[2]);unsigned cases=0,failed=0;
    const auto check=[&](bool ok,const char* name){++cases;failed+=!ok;std::cout<<name<<" passed="<<ok<<'\n';};
    const auto packet=[&](uint64_t order,uint8_t captured,bool blend) {
        DrawPacket p;p.abi=DrawPacket::Abi::postfx_downsample_v1;p.frame_id=7;p.draw_id=order;p.resource_generation=1;
        p.width=p.height=1;p.stride=24;p.viewport={0,0,1,1,0,1};p.scissor={0,0,1,1};p.initial_clear=DrawPacket::AttachmentClear{{17,31,47,63},1,0};
        p.vertex_shader.spirv=vs;p.pixel_shader.spirv=ps;
        p.pixel_constants={{0x3f800000,0x3f800000,0x3f800000,0x3f800000}};
        const float quad[][6]={{-1,-1,1,1,0,0},{1,-1,1,1,1,0},{-1,1,1,1,0,1},{1,1,1,1,1,1}};
        p.vertices.resize(sizeof(quad));std::memcpy(p.vertices.data(),quad,sizeof(quad));p.indices={0,1,2,2,1,3};
        TexturePacket t;t.width=t.height=1;t.row_bytes=4;t.rgba.assign(4,captured);p.textures.push_back(t);
        p.blend=blend;p.color_blend={DrawPacket::BlendFactor::one,DrawPacket::BlendFactor::one,DrawPacket::BlendOperation::add};
        p.alpha_blend={DrawPacket::BlendFactor::one,DrawPacket::BlendFactor::zero,DrawPacket::BlendOperation::add};
        p.postfx_source_draws=std::array<uint64_t,2>{};p.postfx_graph=DrawPacket::PostfxGraph{{0x810050,0,949},{}};return p;
    };
    const auto color=[](const Image& image,uint8_t rgb,uint8_t alpha) {
        return image.rgba==std::vector<uint8_t>{rgb,rgb,rgb,alpha};
    };
    RenderSession session;auto first=packet(10,64,false);first.postfx_graph.reset();
    check(color(session.render_postfx_stage(first,false,true),64,64),"captured fixture establishes native source");session.retain_postfx_target(10);
    check(color(session.render_postfx_node(packet(20,255,true),{10,0},10,true),128,64),"GPU target copy can also be sampled without aliasing the output");
    check(color(session.render_postfx_node(packet(30,255,false),{10,0},0,true),64,64),"later sampler still sees immutable pre-blend source");
    bool rejected=false;try{session.render_postfx_node(packet(40,255,true),{20,0},999,true);}catch(const Error& e){rejected=e.code==ErrorCode::invalid_input;}
    check(rejected && session.completed_submissions()==3,"missing target rejected before submitting");
    check(color(session.render_postfx_node(packet(40,255,true),{20,0},30,true),192,64),"valid retry loads selected version and samples another producer");
    check(session.completed_submissions()==4,"target copies share each draw completion fence");
    auto native=packet(50,255,false);native.native_texture_mask=1;native.textures[0].rgba.clear();
    rejected=false;try{session.render_postfx_stage(native,false,true);}catch(const Error& e){rejected=e.code==ErrorCode::invalid_input;}
    check(rejected && session.completed_submissions()==4,"descriptor-only sampler cannot execute without a native source");
    check(color(session.render_postfx_node(native,{40,0},0,true),192,64),"descriptor-only sampler reads native producer after rejected fallback");
    auto conflict=packet(60,255,false);conflict.native_texture_mask=1;
    rejected=false;try{session.render_postfx_node(conflict,{50,0},0,true);}catch(const Error& e){rejected=e.code==ErrorCode::invalid_input;}
    check(rejected && session.completed_submissions()==5,"native sampler cannot carry conflicting captured texels");

    // These fixtures exercise copies between resolved RGBA8 images. They do
    // not establish the contents of individual samples in an unequal-2X target.
    session.retire_frame();
    constexpr uint32_t width=8,height=6;
    const auto patterned=[](uint32_t w,uint32_t h,unsigned kind) {
        std::vector<uint8_t> pixels(size_t(w)*h*4);
        for(uint32_t y=0;y<h;++y)for(uint32_t x=0;x<w;++x) {
            const bool padding=kind && (!x || !y || x+1==w || y+1==h);
            const std::array<uint8_t,4> value=padding?
                std::array<uint8_t,4>{uint8_t(240-kind),uint8_t(7+kind),uint8_t(220-kind),uint8_t(200+kind)}:
                std::array<uint8_t,4>{uint8_t(13+kind*61+x*3+y),uint8_t(29+kind*37+x+y*5),
                                      uint8_t(41+kind*43+x*2+y*3),uint8_t(101+kind*31+x+y*2)};
            std::copy(value.begin(),value.end(),pixels.begin()+(size_t(y)*w+x)*4);
        }
        return pixels;
    };
    const auto base=patterned(width,height,0),marker_a=patterned(7,5,1),marker_b=patterned(6,4,2);
    const auto image_packet=[&](uint64_t order,uint32_t w,uint32_t h,const std::vector<uint8_t>& pixels) {
        auto p=packet(order,0,false);p.frame_id=8;p.width=w;p.height=h;
        // Plume forwards a positive Vulkan viewport height here. In the
        // pass-through vertex shader, position.y=-1 / uv.y=0 is the top row.
        p.viewport={0,0,float(w),float(h),0,1};p.scissor={0,0,int32_t(w),int32_t(h)};
        auto& t=p.textures[0];t.width=w;t.height=h;t.row_bytes=w*4;t.rgba=pixels;
        return p;
    };
    const auto exact=[](const Image& image,uint32_t w,uint32_t h,const std::vector<uint8_t>& pixels) {
        return image.width==w && image.height==h && image.samples==1 && image.rgba==pixels;
    };
    const auto seed=[&](uint64_t order,uint32_t w,uint32_t h,const std::vector<uint8_t>& pixels,const char* name) {
        auto p=image_packet(order,w,h,pixels);p.postfx_graph.reset();
        const auto before=session.completed_submissions();
        check(exact(session.render_postfx_stage(p,false,true),w,h,pixels) &&
              session.completed_submissions()==before+1,name);
        session.retain_postfx_target(order);
    };
    seed(100,width,height,base,"nonzero patterned destination fixture is exact");
    seed(110,7,5,marker_a,"first marker and contrasting padding fixture is exact");
    seed(120,6,4,marker_b,"second marker and contrasting padding fixture is exact");
    const PostfxTargetCopy copy_a{110,{1,1,5,4},{0,0}},copy_b{120,{2,1,5,3},{2,1}};
    const std::array<PostfxTargetCopy,2> copies{copy_a,copy_b},reverse_copies{copy_b,copy_a};
    const auto overlay_packet=[&](uint64_t order) {
        auto p=image_packet(order,width,height,base);
        p.native_texture_mask=1;p.textures[0].rgba.clear();
        // This pixel lies inside the first copy. The draw must still sample
        // the original base, not the newly assembled destination attachment.
        p.scissor={0,0,1,1};return p;
    };
    const auto expected_overlay=[&](std::span<const PostfxTargetCopy> regions) {
        auto pixels=base;
        for(const auto& region:regions) {
            const auto& source=region.source==110?marker_a:marker_b;
            const uint32_t source_width=region.source==110?7:6;
            for(uint32_t y=region.source_rect[1];y<region.source_rect[3];++y)
                for(uint32_t x=region.source_rect[0];x<region.source_rect[2];++x) {
                    const size_t from=(size_t(y)*source_width+x)*4;
                    const size_t to=(size_t(region.destination[1]+y-region.source_rect[1])*width+
                                     region.destination[0]+x-region.source_rect[0])*4;
                    std::copy_n(source.begin()+from,4,pixels.begin()+to);
                }
        }
        std::copy_n(base.begin(),4,pixels.begin());
        return pixels;
    };
    const auto expected=expected_overlay(copies),reversed=expected_overlay(reverse_copies);
    check(expected!=reversed,"overlap fixture distinguishes copy order");
    uint64_t next_order=130;
    const auto successful_overlay=[&](std::span<const PostfxTargetCopy> regions,
                                      const std::vector<uint8_t>& pixels,const char* name) {
        const auto before=session.completed_submissions();
        const auto image=session.render_postfx_node(overlay_packet(next_order++),{100,0},100,true,regions);
        check(exact(image,width,height,pixels) && session.completed_submissions()==before+1,name);
    };
    successful_overlay(copies,expected,"offset overlapping copies preserve every copied and untouched pixel with one draw fence");
    successful_overlay(reverse_copies,reversed,"reversing overlapping copies reverses the winner with one draw fence");
    const auto read_source=[&](uint64_t source,uint32_t w,uint32_t h,const std::vector<uint8_t>& pixels,const char* name) {
        auto p=image_packet(next_order++,w,h,pixels);p.native_texture_mask=1;p.textures[0].rgba.clear();
        const auto before=session.completed_submissions();
        check(exact(session.render_postfx_node(p,{source,0},0,true),w,h,pixels) &&
              session.completed_submissions()==before+1,name);
    };
    read_source(100,width,height,base,"original sampled base remains immutable after overlay draws");
    read_source(110,7,5,marker_a,"first copy producer remains immutable including padding");
    read_source(120,6,4,marker_b,"second copy producer remains immutable including padding");
    const auto reject_and_retry=[&](std::span<const PostfxTargetCopy> regions,uint64_t load,const char* name) {
        const auto before=session.completed_submissions(),generations=session.target_generations();bool invalid=false;
        try {session.render_postfx_node(overlay_packet(next_order),{100,0},load,true,regions);}
        catch(const Error& error){invalid=error.code==ErrorCode::invalid_input;}
        check(invalid && session.completed_submissions()==before && session.target_generations()==generations,name);
        successful_overlay(copies,expected,"valid same-order retry after rejected overlay submits exactly once");
    };
    // A valid first entry precedes each bad one: preflight must finish before
    // any copy or draw can modify the destination or consume the draw order.
    const auto reject_copy=[&](PostfxTargetCopy bad,const char* name) {
        const std::array<PostfxTargetCopy,2> regions{copy_a,bad};reject_and_retry(regions,100,name);
    };
    reject_copy({0,{0,0,1,1},{3,3}},"zero overlay producer rejected before submission");
    reject_copy({999,{0,0,1,1},{3,3}},"missing overlay producer rejected before submission");
    reject_copy({50,{0,0,1,1},{3,3}},"retired previous-frame overlay producer rejected before submission");
    reject_copy({110,{1,1,8,4},{0,0}},"out-of-bounds source rectangle rejected before submission");
    reject_copy({110,{1,1,5,4},{5,0}},"out-of-bounds destination width rejected before submission");
    reject_copy({110,{1,1,5,4},{0,4}},"out-of-bounds destination height rejected before submission");
    reject_copy({110,{2,1,2,4},{0,0}},"empty source width rejected before submission");
    reject_copy({110,{1,2,5,2},{0,0}},"empty source height rejected before submission");
    reject_copy({110,{5,1,1,4},{0,0}},"reversed source rectangle rejected without unsigned underflow");
    const auto maximum=std::numeric_limits<uint32_t>::max();
    reject_copy({110,{1,1,5,4},{maximum,maximum}},"overflowing destination addition rejected before submission");
    reject_copy({110,{maximum,1,1,4},{0,0}},"overflowing source subtraction rejected before submission");
    reject_and_retry(copies,0,"overlays without a base target rejected before submission");
    std::vector<PostfxTargetCopy> budget(4097,PostfxTargetCopy{110,{1,1,2,2},{7,5}});
    reject_and_retry(budget,100,"overlay copy budget exceeded before submission");
    budget.pop_back();
    successful_overlay(budget,expected_overlay(budget),"exact 4096-copy budget preserves pixels and shares one draw fence");
    read_source(100,width,height,base,"original base remains immutable after rejected and budget-sized copies");
    read_source(110,7,5,marker_a,"first producer remains immutable after rejected and budget-sized copies");
    read_source(120,6,4,marker_b,"second producer remains immutable after rejected and budget-sized copies");

    // Do not retire: key 110 still exists, but its completed producer belongs
    // to frame 8. A frame 9 sampler/base isolates rejection to the stale copy.
    const auto new_base=patterned(width,height,3);
    auto new_seed=image_packet(200,width,height,new_base);new_seed.frame_id=9;new_seed.postfx_graph.reset();
    const auto before_seed=session.completed_submissions();
    check(exact(session.render_postfx_stage(new_seed,false,true),width,height,new_base) &&
          session.completed_submissions()==before_seed+1,"next-frame base established without retiring old marker");
    session.retain_postfx_target(200);
    auto current=overlay_packet(201);current.frame_id=9;
    const std::array<PostfxTargetCopy,1> stale_present{{{110,{1,1,5,4},{1,2}}}};
    const auto before_stale=session.completed_submissions(),generations=session.target_generations();
    rejected=false;
    try {session.render_postfx_node(current,{200,0},200,true,stale_present);}
    catch(const Error& error){rejected=error.code==ErrorCode::invalid_input;}
    check(rejected && session.completed_submissions()==before_stale && session.target_generations()==generations,
          "still-retained previous-frame producer rejected before target mutation or submission");
    const std::array<PostfxTargetCopy,1> fresh_copy{{{200,{2,1,6,4},{1,2}}}};
    auto fresh_expected=new_base;
    for(uint32_t y=0;y<3;++y)for(uint32_t x=0;x<4;++x)
        std::copy_n(new_base.begin()+(size_t(y+1)*width+x+2)*4,4,
                    fresh_expected.begin()+(size_t(y+2)*width+x+1)*4);
    check(exact(session.render_postfx_node(current,{200,0},200,true,fresh_copy),width,height,fresh_expected) &&
          session.completed_submissions()==before_stale+1,
          "same-order current-frame retry copies immutable base region with one draw fence");
    std::cout<<"postfx target load GPU cases="<<cases<<" failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
