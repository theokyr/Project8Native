#include "native_renderer/scene_color_capture_adapter.h"
#include "native_renderer/renderer.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <iostream>
#include <string_view>

using namespace thps::native_renderer;
namespace {
void put_be(std::vector<uint8_t>& bytes,float value) {
    const auto bits=std::bit_cast<uint32_t>(value);
    bytes.insert(bytes.end(),{uint8_t(bits>>24),uint8_t(bits>>16),uint8_t(bits>>8),uint8_t(bits)});
}
void constant(SceneAtmosphereCapture& capture,unsigned index,std::array<float,4> value) {
    capture.vertex_constants[index]=std::bit_cast<std::array<uint32_t,4>>(value);
}
void scalar(SceneAtmosphereCapture& capture,unsigned index,float value) {
    constant(capture,index,{value,0,0,0});
}
ShaderArtifact shader() {
    ShaderArtifact result;result.spirv={0x07230203,0x10000,0,1,0};return result;
}
SceneAtmosphereCapture capture() {
    SceneAtmosphereCapture c;c.frame=1;c.order=1;
    c.vertex_shader_hash=0xBAFD836703B3EE5Aull;c.pixel_shader_hash=0xB1D8A40AFFC1CE16ull;
    c.primitive=6;c.index_element_size=2;c.vertex_fetch=95;c.viewport={0,0,8,8,0,1};
    c.color_mask=15;c.depth_control=0x708736;c.color_control=0x8700000c;c.blend_control=0x07060706;
    c.guest_indices={0,0,0,1,0,2};
    for(const auto& position:std::array<std::array<float,3>,3>{{
            {-.5f,-.5f,.5f},{.5f,-.5f,.5f},{-.5f,.5f,.5f}}}) {
        for(float word:position)put_be(c.guest_vertices,word);
        c.guest_vertices.insert(c.guest_vertices.end(),8,0);
        c.guest_vertices.insert(c.guest_vertices.end(),4,255);
        // Independent source half2 pairs: UV0=(.5,.5), UV1=(1,2).
        c.guest_vertices.insert(c.guest_vertices.end(),{0x38,0,0x38,0,0x3c,0,0x40,0});
        c.guest_vertices.insert(c.guest_vertices.end(),8,0);
    }
    for(unsigned i=0;i<8;++i)scalar(c,i,0);
    for(unsigned row=0;row<4;++row)for(unsigned column=0;column<4;++column)
        c.vertex_constants[224+row][column]=std::bit_cast<uint32_t>(row==column?1.f:0.f);
    scalar(c,155,0);constant(c,253,{0,0,0,1});constant(c,254,{0,0,1,1});scalar(c,255,1);
    for(auto& texture:c.textures) {
        texture.width=texture.height=1;texture.row_bytes=4;texture.rgba={255,255,255,255};
    }
    return c;
}
}
int main() {
    unsigned cases=0,checks=0,failures=0;
    const auto check=[&](bool good,std::string_view name) {
        ++checks;if(!good){++failures;std::cerr<<name<<'\n';}
    };
    const auto verify=[&](SceneAtmosphereCapture c,float u,float v,std::string_view name,bool exact=false) {
        ++cases;
        try {
            const auto p=adapt_scene_atmosphere_capture(std::move(c),shader(),shader());
            const bool shape=p.stride==36&&p.indices.size()==3&&p.vertices.size()==108;
            check(shape,name);if(!shape)return;
            for(size_t offset=0;offset+36<=p.vertices.size();offset+=p.stride) {
                std::array<float,4> uv{};std::memcpy(uv.data(),p.vertices.data()+offset+20,sizeof(uv));
                check(exact?uv[0]==u:std::abs(uv[0]-u)<1e-6f,name);
                check(exact?uv[1]==v:std::abs(uv[1]-v)<1e-6f,name);
                check(uv[2]==1.f&&uv[3]==2.f,name);
            }
        } catch(const std::exception& e) {check(false,name);std::cerr<<e.what()<<'\n';}
    };
    // BAFD instruction37 is scalar FRAC, x-floor(x), without an absolute
    // operand. Explicit phase pairs keep the oracle independent of the CPU
    // adapter's fractional helper. Nonperiodic authored sine constants make
    // choosing the wrong phase visible in the exported coordinate.
    struct Phase {float input,fraction;};
    constexpr std::array<Phase,12> phases{{
        {-2.75f,.25f},{-1.25f,.75f},{-1.f,0},{-.75f,.25f},{-.25f,.75f},{-0.f,0},
        {0,0},{.25f,.25f},{.75f,.75f},{1.f,0},{1.25f,.25f},{2.75f,.75f}
    }};
    for(const auto phase:phases) {
        auto c=capture();scalar(c,5,1);scalar(c,7,phase.input);
        verify(std::move(c),.5f,.5f+std::sin(phase.fraction),"scalar fractional phase");
    }
    struct Affine {float rate,time,bias,scale,offset,fraction;};
    constexpr std::array<Affine,3> affine{{
        {-1,2,.25f,.5f,.125f,.25f}, // ((-1*2)+.25)*.5+.125 = -.75
        {.5f,3,.5f,.5f,-.25f,.75f}, // ((.5*3)+.5)*.5-.25 = .75
        {-1,2,0,.5f,0,0}           // ((-1*2)+0)*.5+0 = -1
    }};
    for(const auto a:affine) {
        auto c=capture();scalar(c,5,1);scalar(c,6,a.rate);scalar(c,7,a.bias);scalar(c,155,a.time);
        constant(c,254,{a.offset,0,1,a.scale});
        verify(std::move(c),.5f,.5f+std::sin(a.fraction),"fraction after both affine instructions");
    }
    // Instructions72/73 deliberately implement signed fractions via
    // abs+frc+cndge, unlike instruction37. Preserve both final UV signs.
    struct Wrap {float u,v,expected_u,expected_v;};
    constexpr std::array<Wrap,3> wraps{{
        {-1.25f,-1.75f,.25f,-.25f},{1.25f,1.75f,.75f,1.25f},{-1,-2,.5f,.5f}
    }};
    for(const auto w:wraps) {
        auto c=capture();scalar(c,155,1);scalar(c,0,w.u);scalar(c,4,w.v);
        verify(std::move(c),w.expected_u,w.expected_v,"signed final UV wrapping",true);
    }
    auto negative_scale=capture();scalar(negative_scale,5,1);scalar(negative_scale,7,-.75f);
    scalar(negative_scale,255,-1);
    verify(std::move(negative_scale),.5f,.5f-std::sin(.25f),"negative final scale preserves signed fraction");
    // Exact retained frame2355 rates/time: c1..7 are zero, so its three
    // atmosphere draws do not exercise the corrected negative phase.
    for(const auto rate:std::array<std::array<uint32_t,2>,2>{{
            {0x3b03126f,0x3f3afbc2},{0x3b83126f,0x3f75f784}}}) {
        auto c=capture();scalar(c,0,std::bit_cast<float>(rate[0]));
        scalar(c,155,std::bit_cast<float>(0x42e6676du));
        c.vertex_constants[253]={0x3f000000,0xbf000000,0,0x41000000};
        c.vertex_constants[254]={0x3f000000,0xc0490fdb,0x40c90fdb,0x3e22f983};
        c.vertex_constants[255]={0x3e000000,0,0,0};
        verify(std::move(c),std::bit_cast<float>(rate[1]),.5f,"retained ordinary phase unchanged",true);
    }
    std::cout<<"atmosphere_phase_cases="<<cases<<" checks="<<checks<<" failures="<<failures<<'\n';
    return failures?1:0;
}
