#include "native_renderer/renderer.h"
#include <iostream>
using namespace thps::native_renderer;
DrawPacket valid() {
    DrawPacket p;
    p.width=p.height=1; p.stride=28;
    p.vertices.resize(84); p.indices={0,1,2};
    p.initial_color={0,0,0,255}; p.initial_depth={1};
    p.viewport={0,0,1,1,0,1}; p.scissor={0,0,1,1};
    p.vertex_shader.spirv=p.pixel_shader.spirv={0x07230203,0x10000,0,1,0};
    return p;
}
int main() {
    validate_packet(valid());
    auto cleared=valid();cleared.initial_color.clear();cleared.initial_depth.clear();
    cleared.initial_clear=DrawPacket::AttachmentClear{{17,31,127,255},0.75f};
    validate_packet(cleared);
    int failures=0;
    try {validate_packet(cleared,false);++failures;} catch(const Error&) {}
    cleared.initial_clear->depth=-1.f;
    try {validate_packet(cleared);++failures;} catch(const Error&) {}
    auto reject=[&](auto edit) {
        auto p=valid(); edit(p);
        try { validate_packet(p); ++failures; }
        catch(const Error& e) { if(e.code!=ErrorCode::invalid_input) ++failures; }
    };
    reject([](auto& p){p.initial_clear=DrawPacket::AttachmentClear{};});
    reject([](auto& p){p.indices[2]=3;});
    reject([](auto& p){p.vertices.pop_back();});
    reject([](auto& p){p.initial_color.clear();});
    reject([](auto& p){p.samples=2;}); // Missing second sample must not silently become 1x.
    reject([](auto& p){p.width=UINT32_MAX;});
    reject([](auto& p){p.viewport[2]=0;});
    reject([](auto& p){p.scissor[2]=2;});
    reject([](auto& p){p.abi=DrawPacket::Abi::retail_ui_v1;});
    reject([](auto& p){p.pixel_shader.specialization={{1,2},{1,3}};});
    reject([](auto& p){TexturePacket t;t.width=t.height=1;t.row_bytes=4;p.textures.push_back(t);});
    reject([](auto& p){p.color_write_mask=16;});
    reject([](auto& p){p.color_blend.source=DrawPacket::BlendFactor(11);});
    reject([](auto& p){p.alpha_blend.operation=DrawPacket::BlendOperation(5);});
    reject([](auto& p){TexturePacket t;t.format=TexturePacket::Format::bc1_rgba;t.width=t.height=4;t.row_bytes=8;t.rgba.resize(7);p.textures.push_back(t);});
    reject([](auto& p){TexturePacket t;t.format=TexturePacket::Format(6);t.width=t.height=1;t.row_bytes=4;t.rgba.resize(4);p.textures.push_back(t);});
    // Unsupported admission must happen before any device/queue creation.
    auto p=valid(); p.samples=2; p.initial_color.resize(8); p.initial_depth.resize(2,1);
    try { render_packet(p); ++failures; }
    catch(const Error& e) { if(e.code!=ErrorCode::unsupported) ++failures; }
    std::vector<DrawPacket> pass{valid(),valid()};
    pass[0].draw_id=1; pass[1].draw_id=2;
    pass[0].resource_generation=pass[1].resource_generation=1;
    pass[1].initial_color.clear();pass[1].initial_depth.clear();
    validate_pass(pass);
    validate_pass(std::span(&pass[1],1),false);
    for(unsigned fault=0;fault<3;++fault) {
        auto continuation=pass[1];
        if(fault==0) continuation.initial_depth={1};
        if(fault==1) continuation.draw_id=0;
        if(fault==2) continuation.resource_generation=0;
        try {validate_pass(std::span(&continuation,1),false);++failures;}
        catch(const Error& e) {if(e.code!=ErrorCode::invalid_input) ++failures;}
    }
    auto reject_pass=[&](auto edit) {
        auto changed=pass;edit(changed);
        try {render_pass(changed);++failures;}
        catch(const Error& e) {if(e.code!=ErrorCode::invalid_input) ++failures;}
    };
    reject_pass([](auto& p){p.clear();});
    reject_pass([](auto& p){p[1].draw_id=1;});
    reject_pass([](auto& p){p[1].resource_generation=0;});
    reject_pass([](auto& p){p[1].frame_id=2;});
    reject_pass([](auto& p){p[1].width=2;});
    reject_pass([](auto& p){p[1].initial_color={0,0,0,255};});
    // All draws must be admitted before constructing the Vulkan interface.
    pass[1].pixel_shader.specialization={{0,1}};
    try {render_pass(pass);++failures;}
    catch(const Error& e) {if(e.code!=ErrorCode::unsupported) ++failures;}
    std::cout<<"packet failures="<<failures<<'\n';
    return failures?1:0;
}
