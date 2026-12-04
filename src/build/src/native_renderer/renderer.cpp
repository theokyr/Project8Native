#include "renderer.h"
#include "title_ui_geometry.h"
#include "title_texture.h"
#include "title_shader_constants.h"
#include "plume_backend.h"
#include <cstring>
#include <bit>
#include <algorithm>
#include <cmath>
namespace thps::native_renderer {
Image render_packet(const DrawPacket& packet) {
    return render_pass(std::span(&packet,1));
}
Image render_pass(std::span<const DrawPacket> packets) {
    validate_pass(packets);
    return plume_render_pass(packets);
}
static DrawPacket bringup_packet(std::span<const uint32_t> vs, std::span<const uint32_t> ps) {
    DrawPacket p;
    p.vertex_shader.spirv.assign(vs.begin(),vs.end());
    p.pixel_shader.spirv.assign(ps.begin(),ps.end());
    p.width=p.height=128; p.stride=28;
    p.viewport={0,0,128,128,0,1}; p.scissor={0,0,128,128};
    p.initial_color.resize(128*128*4);
    for(size_t i=3;i<p.initial_color.size();i+=4) p.initial_color[i]=255;
    p.initial_depth.assign(128*128,1);
    const float vertices[]={0,-.75f,.5f,1,0,0,1, -.75f,.75f,.5f,0,1,0,1, .75f,.75f,.5f,0,0,1,1};
    p.vertices.resize(sizeof(vertices));
    std::memcpy(p.vertices.data(),vertices,sizeof(vertices));
    p.indices={0,1,2};
    return p;
}
Image render_bringup(std::span<const uint32_t> vs,std::span<const uint32_t> ps) {
    return render_packet(bringup_packet(vs,ps));
}
Image render_attachment_fixture(std::span<const uint32_t> vs,std::span<const uint32_t> ps) {
    auto p=bringup_packet(vs,ps);
    p.scissor={24,24,104,104};
    for(size_t offset=0;offset<p.vertices.size();offset+=28) {
        const float red[]={1,0,0,1}; std::memcpy(p.vertices.data()+offset+12,red,16);
    }
    for(uint32_t y=0;y<128;++y) for(uint32_t x=0;x<128;++x) {
        auto i=y*128+x;
        p.initial_color[i*4]=uint8_t(x); p.initial_color[i*4+1]=uint8_t(y);
        p.initial_color[i*4+2]=64; p.initial_color[i*4+3]=255;
        p.initial_depth[i]=.25f*(1+(x/16)%3);
    }
    struct Case { bool test,write; DrawPacket::Compare compare; };
    const Case cases[]={{true,true,DrawPacket::Compare::always},
        {true,true,DrawPacket::Compare::less_equal},{true,true,DrawPacket::Compare::greater},
        {false,true,DrawPacket::Compare::less},{true,false,DrawPacket::Compare::less},
        {true,true,DrawPacket::Compare::less}};
    Image image;
    for(const auto& test:cases) {
        p.depth_test=test.test; p.depth_write=test.write; p.depth_compare=test.compare;
        image=render_packet(p);
        if(image.depth.size()!=128*128) throw Error(ErrorCode::readback,"Missing attachment depth readback");
        // Analytic coverage uses only pixels safely away from triangle edges.
        // Check untouched/scissored background, comparison equality, depth
        // rejection, writes disabled and write-only (ALWAYS) behavior.
        for(uint32_t y=0;y<128;++y) for(uint32_t x=0;x<128;++x) {
            const float px=x+.5f,py=y+.5f, half=(py-16)*.5f;
            const bool scissored=x<24 || x>=104 || y<24 || y>=104;
            const bool inside=!scissored && py>18 && py<110 && px>64-half+2 && px<64+half-2;
            const bool outside=scissored || py<14 || py>114 || px<64-half-2 || px>64+half+2;
            if(!inside && !outside) continue;
            const auto i=y*128+x; const float initial=p.initial_depth[i];
            const bool passes=!test.test || test.compare==DrawPacket::Compare::always ||
                (test.compare==DrawPacket::Compare::less && .5f<initial) ||
                (test.compare==DrawPacket::Compare::less_equal && .5f<=initial) ||
                (test.compare==DrawPacket::Compare::greater && .5f>initial);
            const bool drawn=inside && passes;
            const uint8_t red[]={255,0,0,255};
            const auto* expected=drawn?red:p.initial_color.data()+i*4;
            if(std::memcmp(image.rgba.data()+i*4,expected,4) ||
               image.depth[i]!=(drawn && test.write?.5f:initial))
                throw Error(ErrorCode::readback,"Attachment preservation/depth comparison failed");
        }
    }
    return image;
}
Image render_blend_fixture(std::span<const uint32_t> vs,std::span<const uint32_t> ps) {
    auto p=bringup_packet(vs,ps);
    const float source[]={.75f,.5f,.25f,.5f};
    for(size_t offset=0;offset<p.vertices.size();offset+=28)
        std::memcpy(p.vertices.data()+offset+12,source,16);
    for(uint32_t y=0;y<128;++y) for(uint32_t x=0;x<128;++x) {
        const auto i=(y*128+x)*4;
        p.initial_color[i]=uint8_t(x); p.initial_color[i+1]=uint8_t(y);
        p.initial_color[i+2]=64; p.initial_color[i+3]=128;
    }
    p.blend=true;
    Image image;
    // Independently evaluated blend equations: the captured DD alpha equation,
    // separate RGB/alpha factors, subtract/reverse subtract, min/max and write masks.
    for(uint32_t test=0;test<7;++test) {
        using F=DrawPacket::BlendFactor; using O=DrawPacket::BlendOperation;
        p.color_blend={F::source_alpha,F::inverse_source_alpha,O::add};
        p.alpha_blend=p.color_blend; p.color_write_mask=test==6?5:15;
        if(test==1) p.alpha_blend.source=F::one;
        if(test>=2 && test<=5) {
            const O operations[]={O::subtract,O::reverse_subtract,O::minimum,O::maximum};
            p.color_blend={F::one,F::one,operations[test-2]}; p.alpha_blend=p.color_blend;
        }
        image=render_packet(p);
        for(uint32_t y=0;y<128;++y) for(uint32_t x=0;x<128;++x) {
            const float px=x+.5f,py=y+.5f,half=(py-16)*.5f;
            const bool inside=py>18 && py<110 && px>64-half+2 && px<64+half-2;
            const bool outside=py<14 || py>114 || px<64-half-2 || px>64+half+2;
            if(!inside && !outside) continue;
            const auto pixel=y*128+x;
            for(uint32_t channel=0;channel<4;++channel) {
                const auto i=pixel*4+channel; const float dst=p.initial_color[i]/255.f;
                const bool writes=inside && (p.color_write_mask&(1u<<channel));
                float expected=dst;
                if(writes) switch(test) {
                    case 0: case 6: expected=source[channel]*.5f+dst*.5f; break;
                    case 1: expected=source[channel]*(channel==3?1.f:.5f)+dst*.5f; break;
                    case 2: expected=source[channel]-dst; break;
                    case 3: expected=dst-source[channel]; break;
                    case 4: expected=std::min(source[channel],dst); break;
                    case 5: expected=std::max(source[channel],dst); break;
                }
                const int quantized=int(std::lround(std::clamp(expected,0.f,1.f)*255));
                // UNORM conversion/blend precision permits a one-code error;
                // preserved channels must remain byte exact.
                if(std::abs(int(image.rgba[i])-quantized)>(writes?1:0))
                    throw Error(ErrorCode::readback,"Blend equation or write-mask comparison failed");
            }
            if(image.depth[pixel]!=1.f) throw Error(ErrorCode::readback,"Blend changed disabled depth attachment");
        }
    }
    return image;
}
static DrawPacket ui_packet(std::span<const uint32_t> vs,std::span<const uint32_t> ps,uint32_t samples) {
    DrawPacket p;
    p.abi=DrawPacket::Abi::ui_dd_fixture_v1;
    p.vertex_shader.spirv.assign(vs.begin(),vs.end()); p.pixel_shader.spirv.assign(ps.begin(),ps.end());
    p.width=p.height=128; p.stride=28; p.samples=samples;
    p.viewport={0,0,128,128,0,1}; p.scissor={0,0,128,128};
    p.initial_color.resize(128*128*4*samples);
    for(size_t i=3;i<p.initial_color.size();i+=4) p.initial_color[i]=255;
    p.initial_depth.assign(128*128*samples,1);
    struct Vertex { float x,y,z,w; uint32_t color; float u,v; };
    static_assert(sizeof(Vertex)==28);
    const Vertex vertices[]={{16,16,0,1,0x80808080,0,0},{112,16,0,1,0x80808080,1,0},
                             {112,112,0,1,0x80808080,1,1},{16,112,0,1,0x80808080,0,1}};
    std::vector<uint8_t> title_bytes(sizeof(vertices));
    std::memcpy(title_bytes.data(),vertices,sizeof(vertices));
    for(size_t i=0;i<title_bytes.size();i+=4) {
        std::swap(title_bytes[i],title_bytes[i+3]);std::swap(title_bytes[i+1],title_bytes[i+2]);
    }
    const auto reader=[](void* context,uint32_t address,void* destination,size_t size) {
        const auto& bytes=*static_cast<const std::vector<uint8_t>*>(context);
        if(address!=0x82803ac8 || size!=bytes.size()) return false;
        std::memcpy(destination,bytes.data(),size);return true;
    };
    bind_ui_geometry(p,copy_title_ui_geometry({0x82372fe4,13,4,0x82803ac8,28},reader,&title_bytes));
    TitleShaderConstants constants;
    const std::array<uint32_t,4> dimensions{std::bit_cast<uint32_t>(128.f),std::bit_cast<uint32_t>(128.f),
        std::bit_cast<uint32_t>(2.f/128),std::bit_cast<uint32_t>(2.f/128)};
    constants.write(154*4,dimensions);
    const std::array<uint8_t,12> default_records{0,255,0,4,0,0,0,0,0,0,0,0};
    const auto read_defaults=[](void*,uint32_t address,void* destination,size_t size) {
        const uint8_t data[]={0x3f,0x80,0,0,0xbf,0x80,0,0,0,0,0,0,0,0,0,0};
        if(address!=0 || size!=sizeof(data)) return false;
        std::memcpy(destination,data,size);return true;
    };
    constants.load_defaults(default_records,0,read_defaults,nullptr);
    bind_ui_constants(p,constants);
    p.ndc_scale={1,-1,1,0}; p.ndc_offset={1.f/128,1.f/128,0,0};
    // Authored guest BC1: four solid blocks in a tiled, packed mip-zero tail.
    std::vector<uint8_t> texture_bytes(288);
    const uint16_t colors[]={0xf800,0x07e0,0x001f,0xffff};
    for(size_t i=0;i<4;++i) for(size_t endpoint=0;endpoint<2;++endpoint) {
        texture_bytes[256+i*8+endpoint*2]=uint8_t(colors[i]>>8);
        texture_bytes[257+i*8+endpoint*2]=uint8_t(colors[i]);
    }
    const auto texture_read=[](void* context,uint32_t address,void* destination,size_t size) {
        const auto& bytes=*static_cast<const std::vector<uint8_t>*>(context);
        if(address!=0x1000 || size!=bytes.size()) return false;
        std::memcpy(destination,bytes.data(),size);return true;
    };
    p.textures.push_back(copy_title_texture({0x81024802,0x1052,(7u<<13)|7,1672u<<1,3,0xa00},
                                           texture_read,&texture_bytes));
    return p;
}

Image render_ui_fixture(std::span<const uint32_t> vs,std::span<const uint32_t> ps,uint32_t samples) {
    return render_packet(ui_packet(vs,ps,samples));
}
Image render_msaa_attachment_fixture(std::span<const uint32_t> vs,std::span<const uint32_t> ps) {
    auto p=ui_packet(vs,ps,2);
    for(size_t offset=0;offset<p.vertices.size();offset+=28) {
        const float z=.5f; std::memcpy(p.vertices.data()+offset+8,&z,4);
    }
    p.scissor={24,24,104,104};
    p.textures[0].format=TexturePacket::Format::rgba8;
    p.textures[0].width=p.textures[0].height=1; p.textures[0].row_bytes=4;
    p.textures[0].rgba={255,0,0,255};
    for(uint32_t y=0;y<128;++y) for(uint32_t x=0;x<128;++x) for(uint32_t sample=0;sample<2;++sample) {
        const auto i=(y*128+x)*2+sample;
        p.initial_color[i*4]=sample?255-x:x; p.initial_color[i*4+1]=y;
        p.initial_color[i*4+2]=sample?192:64; p.initial_color[i*4+3]=255;
        p.initial_depth[i]=sample?.75f:.25f;
    }
    // First retain every initial sample exactly; then write only samples that
    // pass depth. A resolved image alone cannot distinguish this behavior.
    p.color_write_mask=0;
    auto untouched=render_packet(p);
    if(untouched.sample_rgba!=p.initial_color || untouched.depth!=p.initial_depth)
        throw Error(ErrorCode::readback,"MSAA initial sample roundtrip failed");
    p.color_write_mask=15; p.depth_test=p.depth_write=true; p.depth_compare=DrawPacket::Compare::less;
    auto image=render_packet(p);
    if(image.sample_rgba.size()!=p.initial_color.size() || image.depth.size()!=p.initial_depth.size())
        throw Error(ErrorCode::readback,"Missing MSAA per-sample output");
    for(uint32_t y=0;y<128;++y) for(uint32_t x=0;x<128;++x) for(uint32_t sample=0;sample<2;++sample) {
        const auto i=(y*128+x)*2+sample;
        const bool drawn=sample==1 && x>=24 && x<104 && y>=24 && y<104;
        const uint8_t red[]={255,0,0,255};
        if(std::memcmp(image.sample_rgba.data()+i*4,drawn?red:p.initial_color.data()+i*4,4) ||
           image.depth[i]!=(drawn?.5f:p.initial_depth[i]))
            throw Error(ErrorCode::readback,"MSAA sample depth/write comparison failed");
    }
    for(size_t pixel=0;pixel<128*128;++pixel) for(size_t channel=0;channel<4;++channel) {
        const int sum=image.sample_rgba[pixel*8+channel]+image.sample_rgba[pixel*8+4+channel];
        if(std::abs(int(image.rgba[pixel*4+channel])*2-sum)>1)
            throw Error(ErrorCode::readback,"MSAA resolve differs from captured samples");
    }
    return image;
}

Image render_pass_fixture(std::span<const uint32_t> vs,std::span<const uint32_t> ps) {
    Image result;
    for(uint32_t samples:{1u,2u}) {
        std::vector<DrawPacket> packets;
        for(uint32_t i=0;i<3;++i) {
            auto p=ui_packet(vs,ps,samples);
            p.frame_id=17; p.draw_id=i+1; p.resource_generation=i+1;
            p.depth_test=p.depth_write=true; p.depth_compare=DrawPacket::Compare::less;
            const float z[]={.75f,.25f,.5f};
            for(size_t offset=0;offset<p.vertices.size();offset+=28)
                std::memcpy(p.vertices.data()+offset+8,&z[i],4);
            p.scissor={int32_t(24+i*8),24,int32_t(104-i*8),104};
            auto& t=p.textures[0]; t.format=TexturePacket::Format::rgba8; t.width=t.height=1; t.row_bytes=4;
            t.rgba={uint8_t(i==0?255:0),uint8_t(i==1?255:0),uint8_t(i==2?255:0),128};
            p.blend=true;
            p.color_blend={DrawPacket::BlendFactor::source_alpha,DrawPacket::BlendFactor::inverse_source_alpha,DrawPacket::BlendOperation::add};
            p.alpha_blend=p.color_blend;
            if(i) {p.initial_color.clear();p.initial_depth.clear();}
            packets.push_back(std::move(p));
        }
        // Independent submission boundaries serve as an attachment-continuity
        // oracle. The pass must produce identical samples without CPU roundtrips.
        Image sequential;
        for(size_t i=0;i<packets.size();++i) {
            auto p=packets[i];
            if(i) {p.initial_color=samples==1?sequential.rgba:sequential.sample_rgba;p.initial_depth=sequential.depth;}
            sequential=render_packet(p);
        }
        result=render_pass(packets);
        if(result.rgba!=sequential.rgba || result.sample_rgba!=sequential.sample_rgba || result.depth!=sequential.depth)
            throw Error(ErrorCode::readback,"Ordered pass differs from sequential draws");
        const auto& colors=samples==1?result.rgba:result.sample_rgba;
        for(uint32_t sample=0;sample<samples;++sample) {
            const auto center=(64*128+64)*samples+sample;
            if(result.depth[center]!=.25f || colors[center*4]<60 || colors[center*4]>66 ||
               colors[center*4+1]<126 || colors[center*4+1]>130 || colors[center*4+2]!=0)
                throw Error(ErrorCode::readback,"Pass blend/depth order analytic check failed");
        }
        auto initial_color=packets.front().initial_color;
        auto initial_depth=packets.front().initial_depth;
        packets.front().initial_color.clear();packets.front().initial_depth.clear();
        std::reverse(packets.begin(),packets.end());
        packets.front().initial_color=std::move(initial_color);packets.front().initial_depth=std::move(initial_depth);
        for(size_t i=0;i<packets.size();++i) packets[i].draw_id=i+1;
        auto reversed=render_pass(packets);
        if(reversed.rgba==result.rgba) throw Error(ErrorCode::readback,"Pass order control was vacuous");
    }
    return result;
}

}

namespace thps::native_renderer {
Image render_dual_ui_fixture(std::span<const uint32_t> vs,std::span<const uint32_t> ps) {
    Image result;
    for(uint32_t samples:{1u,2u}) {
        auto p=ui_packet(vs,ps,samples);
        p.abi=DrawPacket::Abi::ui_dual_fixture_v1;
        std::vector<uint8_t> vertices(4*36);
        for(size_t i=0;i<4;++i) {
            std::memcpy(vertices.data()+i*36,p.vertices.data()+i*28,28);
            const uint32_t color=0x40404040;
            std::memcpy(vertices.data()+i*36+16,&color,4);
            const float uv1[]={i<2?1.f:0.f,0.f};
            std::memcpy(vertices.data()+i*36+28,uv1,8);
        }
        bind_ui_geometry(p,decode_ui_quads(vertices,36,UiByteOrder::little_endian));
        p.pixel_constants.resize(256);
        p.pixel_constants[255][0]=std::bit_cast<uint32_t>(.125f);
        TexturePacket alpha;alpha.width=2;alpha.height=1;alpha.row_bytes=8;
        alpha.rgba={255,255,255,64, 17,23,49,192};
        TexturePacket rgb;rgb.width=2;rgb.height=1;rgb.row_bytes=8;
        rgb.rgba={128,0,0,0, 0,128,0,0};
        p.textures={alpha,rgb};
        p.alpha_test=true;p.alpha_compare=DrawPacket::Compare::greater;p.alpha_reference=.4f;
        result=render_packet(p);
        auto check_pixel=[&](uint32_t x,uint32_t y,std::array<int,4> expected) {
            for(size_t channel=0;channel<4;++channel)
                if(std::abs(int(result.rgba[(y*128+x)*4+channel])-expected[channel])>1)
                    throw Error(ErrorCode::readback,"Dual UI independent UV/alpha/pixel constant mismatch");
        };
        check_pixel(32,32,{0,0,0,255}); // Texture0 alpha discards the left half.
        check_pixel(32,96,{0,0,0,255});
        check_pixel(96,32,{32,96,32,128}); // UV1 reverses vertical into horizontal.
        check_pixel(96,96,{96,32,32,128});
        check_pixel(4,4,{0,0,0,255});
    }
    return result;
}
}
