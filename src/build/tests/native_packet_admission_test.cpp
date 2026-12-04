#include "native_renderer/packet_admission.h"
#include <cstring>
#include <iostream>
using namespace thps::native_renderer;

int main() {
    DrawPacket original;original.frame_id=1050;original.draw_id=1329;original.resource_generation=513;
    original.width=original.height=1;original.stride=28;
    original.viewport={0,0,1,1,0,1};original.scissor={0,0,1,1};
    original.vertices.resize(84);original.indices={0,1,2};
    original.vertex_constants={{{1,2,3,4}}};original.pixel_constants={{{5,6,7,8}}};
    original.initial_color={1,2,3,255};original.initial_depth={1};
    for(auto* shader:{&original.vertex_shader,&original.pixel_shader}) {
        shader->source_hash=17;shader->source_words={1,2};
        shader->spirv={0x07230203,0x10000,0,1,0};shader->specialization={{7,9}};
    }
    TexturePacket texture;texture.width=texture.height=1;texture.row_bytes=4;texture.rgba={1,2,3,4};
    original.textures.push_back(texture);
    unsigned failed=0,cases=0;
    const auto check=[&](bool ok,const char* name){++cases;if(!ok){++failed;std::cerr<<name<<'\n';}};
    const auto different=[&](const char* name,auto change){auto p=original;change(p);
        check(!same_draw_packet(original,p) && !same_draw_packet(p,original),name);};
    check(same_draw_packet(original,original),"identity");
    // Every input category can change while frame/order and geometry remain
    // the same. The previous admission hash silently accepted these changes.
#define CHANGE(field,value) different(#field,[](auto& p){p.field=value;})
    CHANGE(abi,DrawPacket::Abi::scene_color_v1);CHANGE(frame_id,1051);CHANGE(draw_id,1330);
    CHANGE(resource_generation,524);CHANGE(stride,36);CHANGE(width,2);CHANGE(height,2);CHANGE(samples,2);
    CHANGE(viewport[0],-.0f);CHANGE(scissor[0],1);CHANGE(ndc_scale[0],1);CHANGE(ndc_offset[0],1);
    CHANGE(depth_test,true);CHANGE(depth_write,true);CHANGE(alpha_test,true);CHANGE(blend,true);
    CHANGE(stencil_equal,0);CHANGE(color_write_mask,7);CHANGE(alpha_reference,-.0f);
    CHANGE(depth_compare,DrawPacket::Compare::less);CHANGE(alpha_compare,DrawPacket::Compare::greater);
    CHANGE(color_blend.source,DrawPacket::BlendFactor::zero);
    CHANGE(color_blend.destination,DrawPacket::BlendFactor::one);
    CHANGE(color_blend.operation,DrawPacket::BlendOperation::subtract);
    CHANGE(alpha_blend.source,DrawPacket::BlendFactor::zero);
    CHANGE(alpha_blend.destination,DrawPacket::BlendFactor::one);
    CHANGE(alpha_blend.operation,DrawPacket::BlendOperation::subtract);
    CHANGE(gamma_ramp_256[255],1);CHANGE(vertices[2],1);CHANGE(indices[2],1);
    CHANGE(vertex_constants[0][3],9);CHANGE(pixel_constants[0][3],9);
    CHANGE(initial_color[2],9);CHANGE(initial_depth[0],.5f);
    CHANGE(vertex_shader.source_hash,18);CHANGE(vertex_shader.source_words.edit()[0],9);
    CHANGE(vertex_shader.spirv.edit()[2],9);CHANGE(vertex_shader.specialization[0].id,9);
    CHANGE(vertex_shader.specialization[0].value,8);
    CHANGE(pixel_shader.source_hash,18);CHANGE(pixel_shader.source_words.edit()[0],9);
    CHANGE(pixel_shader.spirv.edit()[2],9);CHANGE(pixel_shader.specialization[0].id,9);
    CHANGE(pixel_shader.specialization[0].value,8);
    CHANGE(textures[0].width,2);CHANGE(textures[0].height,2);CHANGE(textures[0].row_bytes,8);
    CHANGE(textures[0].format,TexturePacket::Format::bc1_rgba);
    CHANGE(textures[0].min_filter,TexturePacket::Filter::linear);
    CHANGE(textures[0].mag_filter,TexturePacket::Filter::linear);
    CHANGE(textures[0].address_u,TexturePacket::Address::repeat);
    CHANGE(textures[0].address_v,TexturePacket::Address::repeat);CHANGE(textures[0].rgba[3],9);
#undef CHANGE
    different("additional texture",[](auto& p){p.textures.push_back(p.textures.front());});
    different("additional specialization",[](auto& p){p.pixel_shader.specialization.push_back({8,10});});
    different("explicit clear",[](auto& p){p.initial_clear=DrawPacket::AttachmentClear{};});
    auto a=original,b=original;
    a.initial_clear=DrawPacket::AttachmentClear{};b.initial_clear=DrawPacket::AttachmentClear{};
    std::memset(&*a.initial_clear,0x11,sizeof(*a.initial_clear));
    std::memset(&*b.initial_clear,0x22,sizeof(*b.initial_clear));
    a.initial_clear->color=b.initial_clear->color={1,2,3,4};
    a.initial_clear->depth=b.initial_clear->depth=0;
    a.initial_clear->stencil=b.initial_clear->stencil=5;
    check(same_draw_packet(a,b),"clear padding is not identity");
    b.initial_clear->color[0]=9;check(!same_draw_packet(a,b),"clear color");b=a;
    b.initial_clear->depth=-.0f;check(!same_draw_packet(a,b),"clear depth bits");b=a;
    b.initial_clear->stencil=6;check(!same_draw_packet(a,b),"clear stencil");
    auto interned=original;
    interned.textures[0].shared_rgba=std::make_shared<const std::vector<uint8_t>>(texture.rgba);
    interned.textures[0].rgba={99}; // Inactive storage must not change identity.
    check(same_draw_packet(original,interned),"inline and interned payload identity");
    std::map<uint64_t,DrawPacket> accepted;auto incoming=original;
    check(admit_frame_packet(accepted,incoming) && incoming.vertices.empty(),"new admission transfers storage");
    check(!admit_frame_packet(accepted,interned,true) && !interned.vertices.empty(),"identical retry retains caller storage");
    const auto rejected=[&](DrawPacket p,bool retry,const char* name){const auto before=p;bool caught=false;
        try{admit_frame_packet(accepted,p,retry);}catch(const Error& e){caught=e.code==ErrorCode::invalid_input;}
        check(caught && accepted.size()==1 && same_draw_packet(accepted.begin()->second,original) && same_draw_packet(p,before),name);};
    incoming=original;incoming.resource_generation=524;rejected(incoming,true,"V1060 conflicting producer generations");
    incoming=original;incoming.pixel_shader.spirv.edit()[2]=1;rejected(incoming,true,"changed shader at same order");
    incoming=original;incoming.blend=true;rejected(incoming,true,"changed raster at same order");
    rejected(original,false,"scene and postfx reject all duplicates");
    incoming=original;incoming.frame_id=1051;incoming.draw_id=1330;rejected(incoming,true,"mixed frame admission");
    incoming=original;incoming.resource_generation=0;rejected(incoming,true,"missing allocation generation");
    std::cout<<"packet admission cases="<<cases<<" failed="<<failed<<'\n';return failed?1:0;
}
