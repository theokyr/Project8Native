#include "native_renderer/same_input_replay.h"
#include <array>
#include <cstdlib>
#include <iostream>

using namespace thps::native_renderer;
namespace {
int failures=0;
void check(bool condition,const char* message) {
    if(!condition){std::cerr<<"FAIL "<<message<<'\n';++failures;}
}
template<class Action> void rejects(Action action,const char* message) {
    try {action();check(false,message);}catch(const Error&){}
}
DrawPacket packet() {
    DrawPacket p;
    p.abi=DrawPacket::Abi::scene_material_v1;p.frame_id=1789;p.draw_id=1573;
    p.width=1040;p.height=584;p.samples=2;p.blend=true;
    p.vertex_shader.source_hash=0xF660E2C6F8C25B8Cull;
    p.pixel_shader.source_hash=0x633E98AB4B7DC314ull;
    p.textures.resize(4);
    return p;
}
}
int main() {
    std::array<DrawPacket,2> scene={packet(),packet()};scene[1].draw_id=1600;
    auto& selected=same_input_scene_draw(scene,1573);
    check(&selected==&scene[0],"selection preserves exact captured packet");
    check(selected.blend&&selected.textures.size()==4,"selection preserves raster and texture state");
    check(same_input_attachment_bytes(selected)==9717760,"two-sample RGBA8/D32 extent");
    rejects([&]{same_input_scene_draw(scene,0);},"zero order");
    rejects([&]{same_input_scene_draw(scene,999);},"missing order");
    scene[1].draw_id=1573;
    rejects([&]{same_input_scene_draw(scene,1573);},"ambiguous order");
    for(int kind=0;kind<8;++kind) {
        auto p=packet();
        switch(kind) {
        case 0:p.native_texture_mask=1;break;
        case 1:p.depth_resolve_order=1572;break;
        case 2:p.postfx_source_draws=std::array<uint64_t,2>{};break;
        case 3:p.postfx_graph.emplace();break;
        case 4:p.exposure_history=DrawPacket::ExposureHistory{};break;
        case 5:p.stencil_equal=0;break;
        case 6:p.abi=DrawPacket::Abi::postfx_downsample_v1;break;
        case 7:p.abi=DrawPacket::Abi::scene_fog_v1;break;
        }
        rejects([&]{same_input_attachment_bytes(p);},"inherited resource cannot be reconstructed");
    }
    for(int kind=0;kind<5;++kind) {
        auto p=packet();
        switch(kind) {
        case 0:p.frame_id=0;break;
        case 1:p.width=0;break;
        case 2:p.height=4097;break;
        case 3:p.samples=4;break;
        case 4:p.width=p.height=4096;break;
        }
        rejects([&]{same_input_attachment_bytes(p);},"invalid or excessive attachment extent");
    }
    return failures?EXIT_FAILURE:EXIT_SUCCESS;
}
