#include "native_renderer/title_viewport.h"
#include "native_renderer/renderer.h"
#include <bit>
#include <cmath>
#include <iostream>
#include <limits>
#include "../src/scene_clip_switch.h"
// The emulator's float24 packing is behind native_depth_pack_float24 since 34755beb (off in the player: passes write guest-scale depth).
// These cases check that packing, so this binary answers the switch on (the library's default is weak).
namespace thps::scene_clip {
bool DepthPackFloat24() noexcept { return true; }
}  // namespace thps::scene_clip
using namespace thps::native_renderer;
using R=TitleRasterState;
namespace {
void real(R& state,R::Field field,float value){state.set(field,std::bit_cast<uint32_t>(value));}
R baseline() {
    R state;for(unsigned i=0;i<R::count;++i)state.set(R::Field(i),0);
    state.set(R::surface,1040);state.set(R::mode_control,4);state.set(R::vte_control,0x3f);
    state.set(R::clip_control,0x80000);state.set(R::raster_control,0x10000);state.set(R::vertex_control,4);
    real(state,R::xscale,520);real(state,R::xoffset,520);real(state,R::yscale,-292);real(state,R::yoffset,292);
    real(state,R::zscale,1);state.window({0,0,1040,584},true);state.set(R::screen_br,0x20002000);
    return state;
}
uint32_t pair15(int x,int y){return (uint32_t(x)&0x7fff)|((uint32_t(y)&0x7fff)<<16);}
}
int main() {
    unsigned cases=0,failures=0;
    const auto check=[&](bool ok,const char* label){++cases;if(!ok){++failures;std::cerr<<label<<'\n';}};
    const auto reject=[&](auto fn,const char* label){bool caught=false;try{fn();}catch(const Error&){caught=true;}check(caught,label);};
    auto state=baseline();TitleViewportPolicy policy;
    const auto derive=[&](std::optional<bool> depth=std::nullopt){return derive_title_viewport(state,policy,depth);};
    auto v=derive();
    check(v.viewport==std::array<float,6>{0,0,1040,584,0,1},"ordinary viewport");
    check(v.scissor_offset==std::array<uint32_t,2>{0,0} && v.scissor_extent==std::array<uint32_t,2>{1040,584},"ordinary scissor");
    check(v.ndc_scale==std::array<float,3>{1,-1,1} && v.ndc_offset==std::array<float,3>{1.f/1040,1.f/584,0},"D3D pixel center adjustment");
    check(v.depth_export_independent,"unknown depth export accepted only with equal outcomes");
    policy.half_pixel_offset=false;v=derive();check(v.ndc_offset[0]==0 && v.ndc_offset[1]==0,"half-pixel policy is explicit");
    policy.half_pixel_offset=true;state.set(R::vertex_control,1);v=derive();check(v.ndc_offset[0]==0,"OpenGL pixel center does not get half-pixel addition");
    state=baseline();policy.resolution_scale={2,3};v=derive();
    check(v.viewport[2]==2080 && v.viewport[3]==1752 && v.scissor_extent==std::array<uint32_t,2>{2080,1752},"resolution scales viewport and scissor");
    check(v.ndc_offset[0]==1.f/1040,"resolution keeps guest pixel correction");
    policy={};policy.origin_bottom_left=true;v=derive();check(v.ndc_scale[1]==1 && v.ndc_offset[1]==-1.f/584,"origin convention");
    policy={};state.set(R::window_offset,pair15(-8,10));v=derive();
    check(v.viewport_offset==std::array<uint32_t,2>{0,10} && v.viewport_extent==std::array<uint32_t,2>{1032,584},"signed window and clipped viewport");
    check(v.scissor_offset==std::array<uint32_t,2>{0,10} && v.scissor_extent==std::array<uint32_t,2>{1032,584},"signed window scissor");
    state.set(R::scissor_tl,0x80000000);v=derive();check(v.scissor_offset==std::array<uint32_t,2>{0,0} && v.scissor_extent[0]==1040,"window offset disabled for scissor only");
    state=baseline();state.set(R::screen_tl,pair15(12,23));state.set(R::screen_br,pair15(900,500));v=derive();
    check(v.scissor_offset==std::array<uint32_t,2>{12,23} && v.scissor_extent==std::array<uint32_t,2>{888,477},"screen scissor intersection");
    state.set(R::screen_br,pair15(-1,-1));v=derive();check(v.scissor_extent==std::array<uint32_t,2>{0,0},"negative/reversed screen scissor collapses");
    state=baseline();state.set(R::surface,800);v=derive();check(v.scissor_extent[0]==800 && v.viewport_extent[0]==1040,"pitch clamps scissor independently");
    state=baseline();real(state,R::xoffset,-1000);v=derive();check(v.viewport==std::array<float,6>{-1,-1,1,1,0,1},"empty viewport fallback");
    state=baseline();policy.maximum_extent={512,256};v=derive();check(v.viewport_extent==std::array<uint32_t,2>{512,256} && v.ndc_scale[0]==1040.f/512,"explicit viewport bounds");
    state=baseline();policy={};state.set(R::clip_control,0x90000);v=derive();
    check(v.viewport_extent==std::array<uint32_t,2>{8192,8192} && v.ndc_scale[0]==1040.f/8192,"disabled clipping uses native maximum plane");
    real(state,R::zscale,.4f);real(state,R::zoffset,.3f);v=derive();check(v.viewport[4]==0 && v.viewport[5]==1 && v.ndc_scale[2]==.4f && v.ndc_offset[2]==.3f,"disabled clip depth transform");
    state=baseline();state.set(R::vte_control,0);v=derive();check(v.viewport_extent==std::array<uint32_t,2>{1,1},"disabled viewport components use identity");
    state=baseline();real(state,R::zscale,.4f);real(state,R::zoffset,.3f);
    reject([&]{derive();},"unknown depth export cannot choose a changed depth range");
    v=derive(false);check(v.viewport[4]==.3f && v.viewport[5]==.3f+.4f,"known no-depth-export range");
    v=derive(true);check(v.viewport[4]==0 && v.viewport[5]==1,"known depth export expands range");
    state=baseline();state.set(R::clip_control,0);real(state,R::zscale,.5f);real(state,R::zoffset,.5f);v=derive();
    check(v.viewport[4]==0 && v.viewport[5]==1 && v.ndc_scale[2]==.5f && v.ndc_offset[2]==.5f,"GL clip-space conversion");
    state=baseline();real(state,R::zscale,-1);real(state,R::zoffset,1);v=derive(false);check(v.viewport[4]==1 && v.viewport[5]==0,"reverse depth preserved when supported");
    policy.allow_reverse_depth=false;v=derive(false);check(v.viewport[4]==0 && v.viewport[5]==1 && v.ndc_scale[2]==-1 && v.ndc_offset[2]==1,"reverse depth emulation");
    state=baseline();policy={};state.set(R::depth_target,0x10000);state.set(R::depth_control,0x12);v=derive();
    check(v.viewport[5]==.5f,"float24 normalized depth range packing");
    state.set(R::depth_control,0x72);v=derive();check(v.viewport[5]==1,"always/no-write depth is inactive");
    state.set(R::depth_control,0x76);v=derive();check(v.viewport[5]==.5f,"always/write depth remains active");
    policy.pack_float24=false;policy.round_float24=true;real(state,R::zoffset,.5f+std::ldexp(1.f,-22));real(state,R::zscale,.25f);v=derive(false);
    check(v.viewport[4]==.5f && v.viewport[5]==.75f,"20e4 ties round to even");
    real(state,R::zoffset,.5f+3*std::ldexp(1.f,-22));v=derive(false);check(v.viewport[4]==.5f+std::ldexp(1.f,-20),"20e4 odd tie rounds upward");
    real(state,R::zoffset,std::ldexp(1.f,-35));v=derive(false);check(v.viewport[4]==0,"20e4 denormal half-quantum rounds to zero");
    real(state,R::zoffset,3*std::ldexp(1.f,-35));v=derive(false);check(v.viewport[4]==std::ldexp(1.f,-33),"20e4 denormal odd tie");
    real(state,R::zoffset,std::bit_cast<float>(0x38000009u));v=derive(false);check(v.viewport[4]==std::bit_cast<float>(0x38000000u),"20e4 denormal intermediate precision matches retained conversion");
    state=baseline();policy={};real(state,R::xscale,std::numeric_limits<float>::quiet_NaN());reject([&]{derive();},"nonfinite enabled viewport input");
    state.set(R::vte_control,0);check(derive().viewport_extent[0]==1,"disabled nonfinite input is not consumed");
    state=baseline();policy.resolution_scale[0]=0;reject([&]{derive();},"zero scale policy");
    policy={};policy.maximum_extent[0]=32769;reject([&]{derive();},"native extent bound");
    policy={};R unknown;reject([&]{derive_title_viewport(unknown,policy,false);},"unknown raster input");
    std::cout<<"title viewport cases="<<cases<<" failures="<<failures<<'\n';return failures?1:0;
}
