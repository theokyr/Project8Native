// Viewport/scissor conventions derived from ReXGlue/Xenia's draw utility.
// Copyright 2023 Ben Vanik and Xenia contributors; modifications by Tom Clay,
// 2026. BSD-3-Clause terms are retained in licenses/ReXGlue-Xenia.txt.
#include "title_viewport.h"
#include "../scene_clip_switch.h"
#include "renderer.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace thps::native_renderer {
namespace {
int32_t signed15(uint32_t word) {return int32_t((word&0x7fff)^0x4000)-0x4000;}
float finite(float value) {
    if(!std::isfinite(value))throw Error(ErrorCode::invalid_input,"Nonfinite title viewport");
    return value;
}
float round20e4(float value) {
    // Unsigned 20-bit fraction, bias 15, denormal quantum 2^-34.
    if(!(value>0))return 0;
    const double maximum=2.0-std::ldexp(1.0,-20);
    if(value>=maximum)return float(maximum);
    int exponent=0;std::frexp(value,&exponent);
    const double quantum=std::ldexp(1.0,std::max(-14,exponent-1)-20);
    // Match the retained SDK conversion's intermediate precision before its
    // final tie decision, including denormals with discarded low bits.
    const double scaled=std::floor((value/quantum)*8)/8;
    const double integer=std::floor(scaled),fraction=scaled-integer;
    uint32_t rounded=uint32_t(integer);
    if(fraction>.5 || (fraction==.5 && (rounded&1)))++rounded;
    return float(std::min(double(rounded)*quantum,maximum));
}
bool same(float a,float b) {return std::bit_cast<uint32_t>(a)==std::bit_cast<uint32_t>(b);}
}
TitleViewportState derive_title_viewport(const TitleRasterState& state,const TitleViewportPolicy& policy,
    std::optional<bool> pixel_writes_depth) {
    using R=TitleRasterState;
    for(unsigned axis=0;axis<2;++axis)
        if(!policy.resolution_scale[axis] || policy.resolution_scale[axis]>16 ||
           policy.maximum_extent[axis]<policy.resolution_scale[axis] || policy.maximum_extent[axis]>32768)
            throw Error(ErrorCode::unsupported,"Title viewport policy bounds");
    const auto vte=state.get(R::vte_control),clip=state.get(R::clip_control);
    const auto window=state.get(R::window_offset);
    const std::array<int32_t,2> window_offset={signed15(window),signed15(window>>16)};
    const bool use_window=state.get(R::raster_control)&0x10000;
    const bool half=policy.half_pixel_offset && !(state.get(R::vertex_control)&1);
    std::array<float,3> scale{},offset{};
    for(unsigned axis=0;axis<3;++axis) {
        scale[axis]=(vte&(1u<<(axis*2)))?finite(std::bit_cast<float>(state.get(R::Field(R::xscale+axis*2)))):1;
        offset[axis]=(vte&(2u<<(axis*2)))?finite(std::bit_cast<float>(state.get(R::Field(R::xoffset+axis*2)))):0;
    }
    TitleViewportState result;
    const bool no_clip=clip&0x10000;
    for(unsigned axis=0;axis<2;++axis) {
        const auto resolution=policy.resolution_scale[axis];
        const uint32_t maximum=policy.maximum_extent[axis]/resolution;
        const float extra=(use_window?float(window_offset[axis]):0)+(half?.5f:0);
        if(no_clip) {
            const uint32_t extent=std::min(8192u,maximum);
            result.viewport_extent[axis]=extent*resolution;
            const float factor=2.f/float(extent);
            result.ndc_scale[axis]=finite(scale[axis]*factor);
            result.ndc_offset[axis]=finite((offset[axis]-float(extent)*.5f+extra)*factor);
        } else {
            const float center=finite(offset[axis]+extra),radius=std::abs(scale[axis]);
            const uint32_t low=uint32_t(std::clamp(finite(center-radius),0.f,float(maximum)));
            const uint32_t high=uint32_t(std::clamp(finite(center+radius),0.f,float(maximum)));
            const uint32_t extent=high-low;
            result.viewport_offset[axis]=low*resolution;result.viewport_extent[axis]=extent*resolution;
            result.ndc_scale[axis]=extent?finite(scale[axis]*2.f/float(extent)):1.f;
            result.ndc_offset[axis]=extent?finite((center-(float(low)+float(extent)*.5f))*2.f/float(extent)):0.f;
        }
    }
    const auto depth=[&](bool writes_depth) {
        std::array<float,4> values; // min, max, NDC scale, NDC offset
        if(no_clip)values={0,1,scale[2],offset[2]};
        else {
            const bool d3d=clip&0x80000;
            const float base=d3d?offset[2]:finite(offset[2]-scale[2]);
            const float span=d3d?scale[2]:finite(scale[2]*2.f);
            values={writes_depth?0.f:std::clamp(base,0.f,1.f),
                writes_depth?1.f:std::clamp(finite(base+span),0.f,1.f),d3d?1.f:.5f,d3d?0.f:.5f};
            if(!policy.allow_reverse_depth && values[0]>values[1]) {
                std::swap(values[0],values[1]);values[2]=-values[2];values[3]=1.f-values[3];
            }
        }
        const auto mode=state.get(R::mode_control)&7,control=state.get(R::depth_control);
        const bool enabled=(mode==4 || mode==5) && (control&2) &&
            ((control&4) || ((control>>4)&7)!=7);
        if(enabled && (state.get(R::depth_target)&0x10000)) {
            if(policy.round_float24)for(unsigned i=0;i<2;++i)values[i]=round20e4(values[i]);
            if(policy.pack_float24 && thps::scene_clip::DepthPackFloat24())for(unsigned i=0;i<2;++i)values[i]*=.5f;
        }
        return values;
    };
    auto z=depth(pixel_writes_depth.value_or(false));
    if(!pixel_writes_depth) {
        const auto alternative=depth(true);
        for(unsigned i=0;i<z.size();++i)
            if(!same(z[i],alternative[i]))throw Error(ErrorCode::unsupported,"Title viewport needs pixel depth-export ownership");
        result.depth_export_independent=true;
    }
    result.viewport[4]=z[0];result.viewport[5]=z[1];result.ndc_scale[2]=z[2];result.ndc_offset[2]=z[3];
    if(policy.origin_bottom_left){result.ndc_scale[1]=-result.ndc_scale[1];result.ndc_offset[1]=-result.ndc_offset[1];}
    if(result.viewport_extent[0] && result.viewport_extent[1]) {
        for(unsigned axis=0;axis<2;++axis) {
            result.viewport[axis]=float(result.viewport_offset[axis]);
            result.viewport[axis+2]=float(result.viewport_extent[axis]);
        }
    } else {result.viewport[0]=result.viewport[1]=-1;result.viewport[2]=result.viewport[3]=1;}
    const auto tl=state.get(R::scissor_tl),br=state.get(R::scissor_br);
    const auto screen_tl=state.get(R::screen_tl),screen_br=state.get(R::screen_br);
    const int32_t pitch=state.get(R::surface)&0x3fff;
    for(unsigned axis=0;axis<2;++axis) {
        const unsigned shift=axis*16;
        const int32_t add=(tl&0x80000000)?0:window_offset[axis];
        int32_t low=std::max(int32_t((tl>>shift)&0x3fff)+add,signed15(screen_tl>>shift));
        int32_t high=std::min(int32_t((br>>shift)&0x3fff)+add,signed15(screen_br>>shift));
        if(!axis){low=std::min(low,pitch);high=std::min(high,pitch);}
        low=std::max(low,0);high=std::max(high,low);
        result.scissor_offset[axis]=uint32_t(low)*policy.resolution_scale[axis];
        result.scissor_extent[axis]=uint32_t(high-low)*policy.resolution_scale[axis];
    }
    return result;
}
}
