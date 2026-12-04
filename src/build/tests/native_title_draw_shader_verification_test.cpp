#include "native_renderer/title_draw_shader_verification.h"
#include <array>
#include <iostream>

using namespace thps::native_renderer;
int main() {
    unsigned cases=0,failures=0;
    const auto check=[&](bool value,const char* label){++cases;if(!value){++failures;std::cerr<<label<<'\n';}};
    const auto reject=[&](auto call,const char* label){bool caught=false;try{call();}catch(const Error&){caught=true;}check(caught,label);};
    const std::vector<uint32_t> vertex={0x07230203,0x10000,11,1,0};
    const std::vector<uint32_t> pixel={0x07230203,0x10000,22,1,0};
    DrawPacket draw;draw.frame_id=1789;draw.draw_id=1573;
    draw.vertex_shader.source_hash=0xF660E2C6F8C25B8Cull;
    draw.pixel_shader.source_hash=0x633E98AB4B7DC314ull;
    draw.vertex_shader.spirv=vertex;draw.pixel_shader.spirv=pixel;
    std::array scene={draw};
    auto proof=verify_title_draw_shaders(scene,1573,vertex,pixel);
    check(proof.frame==1789 && proof.order==1573 && proof.vertex_source==draw.vertex_shader.source_hash &&
          proof.pixel_source==draw.pixel_shader.source_hash && proof.vertex_bytes==20 && proof.pixel_bytes==20,
          "exact artifacts bind frame, order, source labels and full byte extents");
    scene[0].pixel_shader.spirv.edit()[2]^=1;
    reject([&]{verify_title_draw_shaders(scene,1573,vertex,pixel);},
        "stale pixel bytes reject even with unchanged correct source hashes and size");
    scene[0]=draw;scene[0].vertex_shader.spirv.edit().back()^=1;
    reject([&]{verify_title_draw_shaders(scene,1573,vertex,pixel);},
        "vertex comparison includes final word");
    scene[0]=draw;scene[0].pixel_shader.spirv.edit().push_back(0);
    reject([&]{verify_title_draw_shaders(scene,1573,vertex,pixel);},"matching prefix cannot hide extra embedded words");
    scene[0]=draw;scene[0].pixel_shader.spirv.edit().pop_back();
    reject([&]{verify_title_draw_shaders(scene,1573,vertex,pixel);},"truncated embedded shader rejects");
    scene[0]=draw;
    reject([&]{verify_title_draw_shaders(scene,1573,pixel,vertex);},"vertex and pixel artifacts cannot be swapped");
    reject([&]{verify_title_draw_shaders(scene,1574,vertex,pixel);},"absent draw cannot borrow another order");
    reject([&]{verify_title_draw_shaders(scene,0,vertex,pixel);},"zero order rejects");
    const std::array duplicate={draw,draw};
    reject([&]{verify_title_draw_shaders(duplicate,1573,vertex,pixel);},"duplicate matching orders reject");
    scene[0].frame_id=0;
    reject([&]{verify_title_draw_shaders(scene,1573,vertex,pixel);},"missing frame rejects");
    scene[0]=draw;
    reject([&]{verify_title_draw_shaders(scene,1573,{},pixel);},"missing expected artifact rejects");
    auto invalid=vertex;invalid[0]=0;
    reject([&]{verify_title_draw_shaders(scene,1573,invalid,pixel);},"invalid expected SPIR-V rejects");
    auto diagnostic=pixel;diagnostic[2]=99;scene[0].pixel_shader.spirv=diagnostic;
    proof=verify_title_draw_shaders(scene,1573,vertex,diagnostic);
    check(proof.pixel_source==draw.pixel_shader.source_hash && proof.pixel_bytes==20,
        "an explicitly supplied diagnostic replacement can be verified without changing archive loading");
    std::cout<<"title draw shader verification cases="<<cases<<" failures="<<failures<<'\n';
    return failures?1:0;
}
