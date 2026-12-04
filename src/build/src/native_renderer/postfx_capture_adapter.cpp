#include "postfx_capture_adapter.h"
#include "renderer.h"
#include "scene_color_capture_adapter.h"

#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace thps::native_renderer {
namespace {
constexpr std::uint64_t kVertex = 0x11215C54F02E6FF6ull;
constexpr std::uint64_t kDownsample = 0xFE4C9B95A407AD0Aull;
constexpr std::uint64_t kBlurH = 0x6EA4B85B45D0E13Cull;
constexpr std::uint64_t kBlurV = 0x56C9906C9805B191ull;
constexpr std::uint64_t kModulate = 0x9214AF3A8F5F1948ull;
constexpr std::uint64_t kExposure = 0xB483156AEF85FDEAull;
constexpr std::uint64_t kBrightpass = 0x1044AFD5C9BF3823ull;
constexpr std::uint64_t kCutoff = 0x1B890C65197D3C74ull;
constexpr std::uint64_t kColor = 0x946979CF1B08E7E3ull;
constexpr std::uint64_t kDepthBlend = 0xC2E9B6D9E8798D7Bull;
constexpr std::uint64_t kDofComposite = 0x1A446F06C114E88Cull;
// The DoF chain's captured state words (frame2257): alpha test GREATER with
// reference zero and depth writes on. Admitted only as an exact pair.
constexpr std::uint32_t kDofColorControl = 0x8700000cu;
// The alpha-test bit is the one bit of this word the adapter discards rather than
// reproduces - the comment below says so: dropping the test is byte-equal because the
// alpha==0 pixels discard exactly where the blend keeps the destination. Requiring it to be
// *set* therefore required something this adapter ignores, and that rejected 388 draws whose
// state is the DoF depth write with the alpha test off: 0x87000004 against 0x8700000c, one
// bit apart. What has to match is everything except the bit that is thrown away.
// (RB_COLORCONTROL: bit 3 is the alpha test, bits 0-2 the alpha function - the same reading
// the scene adapters use as `color_control&8` and `color_control&7`.)
constexpr std::uint32_t kAlphaTestBit = 0x8u;
constexpr bool dof_color_control(std::uint32_t value) {
    return (value&~kAlphaTestBit)==(kDofColorControl&~kAlphaTestBit);
}
constexpr std::uint32_t kDofDepthControl = 0x708574u;

// Twenty-two guards share this refusal and it named none of them, so a sweep reporting 391
// of them said only that something in here said no. Naming the calling line costs one line
// and no call-site changes, and it is the difference between a class and a place. The text
// before the line is unchanged so the reason still keys the same way.
[[noreturn]] void reject_line(int line) {
    throw Error(ErrorCode::unsupported,("Unsupported native postfx capture line="+
        std::to_string(line)).c_str());
}
#define reject() reject_line(__LINE__)
// A hex word for the refusals. The first version of these wrote "0x" before
// std::to_string, which prints decimal: depth_control 0x708574 came out as
// "0x7374196" and the colour word "0x2264924164", so two numbers that differed by a single
// bit read as two numbers that agreed. I read the pair as different states on the strength
// of it. printf with %x is the honest formatter.
std::string hex_word(std::uint32_t value) {
    char buffer[16];std::snprintf(buffer,sizeof buffer,"0x%x",value);return buffer;
}
float be_float(const std::uint8_t* bytes) {
    const auto bits=std::uint32_t(bytes[0])<<24|std::uint32_t(bytes[1])<<16|
                    std::uint32_t(bytes[2])<<8|bytes[3];
    return std::bit_cast<float>(bits);
}
const std::array<std::uint32_t,4>& constant(const PostfxCapture& capture,std::size_t index) {
    if(index>=capture.pixel_constants.size() || !capture.pixel_constants[index]) reject();
    return *capture.pixel_constants[index];
}
DrawPacket::BlendFactor factor(std::uint32_t raw) {
    switch(raw) {case 0:return DrawPacket::BlendFactor::zero;case 1:return DrawPacket::BlendFactor::one;
    case 4:return DrawPacket::BlendFactor::source_color;case 5:return DrawPacket::BlendFactor::inverse_source_color;
    case 6:return DrawPacket::BlendFactor::source_alpha;case 7:return DrawPacket::BlendFactor::inverse_source_alpha;
    case 8:return DrawPacket::BlendFactor::destination_color;case 9:return DrawPacket::BlendFactor::inverse_destination_color;
    case 10:return DrawPacket::BlendFactor::destination_alpha;case 11:return DrawPacket::BlendFactor::inverse_destination_alpha;
    case 16:return DrawPacket::BlendFactor::source_alpha_saturate;default:reject();}
}
DrawPacket::BlendOperation operation(std::uint32_t raw) {
    switch(raw) {case 0:return DrawPacket::BlendOperation::add;case 1:return DrawPacket::BlendOperation::subtract;
    case 4:return DrawPacket::BlendOperation::reverse_subtract;case 2:return DrawPacket::BlendOperation::minimum;
    case 3:return DrawPacket::BlendOperation::maximum;default:reject();}
}
void bind_blend(DrawPacket& packet,const PostfxRasterCapture& raster) {
    const auto raw=raster.blend_control;
    packet.color_blend={factor(raw&31),factor(raw>>8&31),operation(raw>>5&7)};
    packet.alpha_blend={factor(raw>>16&31),factor(raw>>24&31),operation(raw>>21&7)};
}
void require_texture(const TexturePacket& texture,std::uint32_t width,std::uint32_t height,
                     TexturePacket::Format format,bool native=false) {
    if(texture.width!=width || texture.height!=height || texture.format!=format ||
       (native?!texture.bytes().empty():texture.bytes().empty())) reject();
}
}

DrawPacket adapt_postfx_capture(PostfxCapture capture,ShaderArtifact vertex_shader,
                                ShaderArtifact pixel_shader) {
    if(!capture.frame || capture.vertex_shader_hash!=kVertex || capture.textures.empty() ||
       capture.textures.size()>2 || vertex_shader.spirv.empty() || pixel_shader.spirv.empty() ||
       (capture.native_texture_mask && !capture.cpu_geometry)) reject();
    std::uint32_t width=0,height=0;
    constexpr std::uint64_t graph_orders[]={156,158,160,162,164,166,168,170,172,174,176,178,180,181,182,184,186};
    const auto order=capture.order;
    const auto stage_order=capture.graph_index<std::size(graph_orders)?graph_orders[capture.graph_index]:order;
    const auto hash=capture.pixel_shader_hash;
    if(capture.cpu_geometry) {
        if(capture.graph_index!=UINT32_MAX || capture.exposure_prefix_index!=UINT32_MAX || capture.material_leading) reject();
        const float w=be_float(capture.guest_vertices.data()+24)+.5f;
        const float h=be_float(capture.guest_vertices.data()+48+4)+.5f;
        if(!std::isfinite(w) || !std::isfinite(h) || w<1 || h<1 || w>4096 || h>4096 ||
           std::floor(w)!=w || std::floor(h)!=h) reject();
        width=uint32_t(w);height=uint32_t(h);
        const auto shape=[&](uint32_t iw,uint32_t ih,uint32_t ow,uint32_t oh) {
            return capture.textures[0].width==iw && capture.textures[0].height==ih && width==ow && height==oh;
        };
        bool supported=false;
        if(hash==kDownsample) {
            for(const auto& dims:std::array<std::array<uint32_t,4>,5>{{
                {1040,584,260,146},{260,146,65,36},{65,36,32,32},{32,32,8,8},{8,8,2,2}}})
                supported|=shape(dims[0],dims[1],dims[2],dims[3]);
        } else if(hash==kBlurH || hash==kBlurV) supported=shape(260,146,260,146)||shape(65,36,65,36);
        else if(hash==kModulate) supported=shape(65,36,260,146)||shape(260,146,260,146)||shape(260,146,1040,584);
        else if(hash==kExposure) supported=shape(2,2,1,1);
        else if(hash==kBrightpass || hash==kColor || hash==kDepthBlend || hash==kDofComposite) supported=shape(1040,584,1040,584);
        else if(hash==kCutoff) supported=shape(260,146,1040,584);
        const auto first_format=hash==kDepthBlend||hash==kDofComposite?TexturePacket::Format::r32_float:TexturePacket::Format::rgba8;
        if(!supported || capture.textures[0].format!=first_format) reject();
        const bool dual=hash==kExposure || hash==kBrightpass || hash==kCutoff || hash==kDepthBlend || hash==kDofComposite;
        if(capture.textures.size()!=(dual?2u:1u)) reject();
        if(hash==kDofComposite) {
            // The single-pass composite reads the resolved depth (tex0, R32F
            // full size) and the blurred low-res copy (tex1, 260x146 RGBA8).
            require_texture(capture.textures[1],260,146,TexturePacket::Format::rgba8,capture.native_texture_mask&2);
        } else if(dual)require_texture(capture.textures[1],hash==kBrightpass||hash==kDepthBlend?1040:1,
            hash==kBrightpass||hash==kDepthBlend?584:1,
            hash==kBrightpass?TexturePacket::Format::r32_float:TexturePacket::Format::rgba8,capture.native_texture_mask&2);
        // This route is the observed full-coverage domain. Identity blend
        // factors need no destination contents. The bloom chain runs with the
        // alpha test disabled and depth writes off; the DoF chain (same
        // programs, different state) runs alpha-tested GREATER with reference
        // zero and depth writes on (captured 0x8700000c / 0x708574). Its
        // alpha==0 pixels discard exactly where the blend would keep the
        // destination, so dropping the alpha test is byte-equal, and the
        // depth writes land in a surface the next frame's scene redraws
        // fully; both deviations are recorded rather than reproduced.
        const bool dof_state=dof_color_control(capture.raster.color_control) &&
            capture.raster.depth_control==kDofDepthControl;
        if(capture.raster.color_control&24u && !dof_state) reject();
        // kExposure and kCutoff belong on this list. The comment above says the DoF chain
        // runs the *same programs* as the bloom chain with different state, and the chain
        // below already handles both of these - they were simply left off the list of
        // programs DoF state is allowed on, so 68 draws refused before their shapes were
        // ever tested. The shape check that follows is the evidence, and it names both
        // sides when it disagrees.
        if(dof_state && hash!=kDownsample && hash!=kBlurH && hash!=kBlurV &&
           hash!=kModulate && hash!=kBrightpass && hash!=kDofComposite &&
           hash!=kExposure && hash!=kCutoff)
            throw Error(ErrorCode::unsupported,("Unsupported native postfx DoF program hash="+
                hex_word(std::uint32_t(hash>>32))+hex_word(std::uint32_t(hash))+" stage_order="+
                std::to_string(stage_order)+" "+refused_pair(capture.vertex_shader_hash,
                capture.pixel_shader_hash)).c_str());
    }
    else if(capture.exposure_prefix_index!=UINT32_MAX) {
        constexpr std::uint32_t shapes[][4]={{1040,584,260,146},{260,146,65,36},
            {65,36,32,32},{32,32,8,8},{8,8,2,2}};
        if(capture.exposure_prefix_index>=std::size(shapes) || hash!=kDownsample ||
           capture.graph_index!=UINT32_MAX || capture.material_leading || capture.textures.size()!=1) reject();
        const auto& shape=shapes[capture.exposure_prefix_index];width=shape[2];height=shape[3];
        require_texture(capture.textures[0],shape[0],shape[1],TexturePacket::Format::rgba8);
    }
    else if(hash==kDownsample && stage_order==160) {width=260;height=146;require_texture(capture.textures[0],1040,584,TexturePacket::Format::rgba8);}
    else if(hash==kDownsample && stage_order==170) {width=65;height=36;require_texture(capture.textures[0],260,146,TexturePacket::Format::rgba8);}
    else if((hash==kBlurH && (stage_order==162 || stage_order==166)) || (hash==kBlurV && (stage_order==164 || stage_order==168))) {
        width=260;height=146;require_texture(capture.textures[0],260,146,TexturePacket::Format::rgba8);
    } else if((hash==kBlurH && (stage_order==172 || stage_order==176)) || (hash==kBlurV && (stage_order==174 || stage_order==178))) {
        width=65;height=36;require_texture(capture.textures[0],65,36,TexturePacket::Format::rgba8);
    } else if(hash==kModulate && (stage_order==180 || stage_order==181 || stage_order==182)) {
        const bool late_terminal=capture.material_leading && stage_order==182;
        width=late_terminal?1040:260;height=late_terminal?584:146;
        const auto wide=capture.material_leading?stage_order==182:stage_order==181;
        const auto shape=wide?std::pair{260u,146u}:std::pair{65u,36u};
        require_texture(capture.textures[0],shape.first,shape.second,TexturePacket::Format::rgba8);
    } else if(hash==kExposure && stage_order==156) {
        width=height=1;if(capture.textures.size()!=2) reject();
        require_texture(capture.textures[0],2,2,TexturePacket::Format::rgba8);
        require_texture(capture.textures[1],1,1,TexturePacket::Format::rgba8);
    } else if(hash==kBrightpass && stage_order==158) {
        width=1040;height=584;if(capture.textures.size()!=2) reject();
        require_texture(capture.textures[0],1040,584,TexturePacket::Format::rgba8);
        require_texture(capture.textures[1],1040,584,TexturePacket::Format::r32_float);
    } else if(hash==kCutoff && stage_order==184) {
        width=1040;height=584;if(capture.textures.size()!=2) reject();
        require_texture(capture.textures[0],260,146,TexturePacket::Format::rgba8);
        require_texture(capture.textures[1],1,1,TexturePacket::Format::rgba8);
    } else if(hash==kColor && stage_order==186) {
        width=1040;height=584;require_texture(capture.textures[0],1040,584,TexturePacket::Format::rgba8);
    } else throw Error(ErrorCode::unsupported,("Unsupported native postfx stage"+
        std::string(" stage_order=")+std::to_string(stage_order)+" textures="+
        std::to_string(capture.textures.size())+" "+
        refused_pair(capture.vertex_shader_hash,capture.pixel_shader_hash)).c_str());
    // The DoF-chain depth writes (depth_control bit 2) are skipped, not
    // reproduced — see the domain comment in the CPU-geometry route. The
    // widened word is admitted only there, with the paired color_control
    // word proving the DoF state.
    // Two conditions in one refusal, and they are different problems. The colour mask is
    // about what the stage writes; the depth word is about whether it is the DoF pair this
    // adapter knows. A sweep reporting 382 of these could not say which, so it now does.
    if(capture.raster.color_mask!=15)
        throw Error(ErrorCode::unsupported,("Unsupported native postfx color mask mask="+
            std::to_string(capture.raster.color_mask)+" stage_order="+
            std::to_string(stage_order)+" "+
            refused_pair(capture.vertex_shader_hash,capture.pixel_shader_hash)).c_str());
    if(capture.raster.depth_control&7) {
        const bool dof=capture.cpu_geometry &&
            capture.raster.depth_control==kDofDepthControl &&
            dof_color_control(capture.raster.color_control);
        if(!dof) throw Error(ErrorCode::unsupported,("Unsupported native postfx depth write"+
            std::string(" depth_control=")+hex_word(capture.raster.depth_control)+
            " color_control="+hex_word(capture.raster.color_control)+
            " cpu_geometry="+std::to_string(capture.cpu_geometry?1:0)+" stage_order="+
            std::to_string(stage_order)+" "+
            refused_pair(capture.vertex_shader_hash,capture.pixel_shader_hash)).c_str());
    }
    const float expected[3][4]={{-.5f,-.5f,0,0},{float(width)-.5f,-.5f,1,0},{-.5f,float(height)-.5f,0,1}};
    for(std::size_t vertex=0;vertex<3;++vertex) {
        const auto* source=capture.guest_vertices.data()+vertex*24;
        // Six components and three vertices, and the refusal named none of them. The uv pair
        // is checked here too, so "the geometry is wrong" was two different failures wearing
        // one message: a position that is not the fullscreen triangle, and a uv that is not
        // the triangle's. This names the component, both numbers, and the vertex.
        const float got[6]={be_float(source),be_float(source+4),be_float(source+8),
            be_float(source+12),be_float(source+16),be_float(source+20)};
        const float want[6]={expected[vertex][0],expected[vertex][1],1,1,
            expected[vertex][2],expected[vertex][3]};
        for(std::size_t component=0;component<6;++component)
            if(got[component]!=want[component])
                throw Error(ErrorCode::unsupported,("Unsupported native postfx vertex"+
                    std::string(" vertex=")+std::to_string(vertex)+" component="+
                    std::to_string(component)+" got="+std::to_string(got[component])+
                    " want="+std::to_string(want[component])+" stage_order="+
                    std::to_string(stage_order)+" "+
                    refused_pair(capture.vertex_shader_hash,capture.pixel_shader_hash)).c_str());
    }
    DrawPacket packet;packet.abi=DrawPacket::Abi::postfx_downsample_v1;
    packet.frame_id=capture.frame;packet.draw_id=order;packet.resource_generation=1;
    packet.width=width;packet.height=height;packet.samples=1;packet.stride=24;
    packet.viewport={0,0,float(width),float(height),0,1};packet.scissor={0,0,int32_t(width),int32_t(height)};
    constexpr float vertices[]={-1,-1,1,1,0,0, 1,-1,1,1,1,0, -1,1,1,1,0,1, 1,1,1,1,1,1};
    packet.vertices.resize(sizeof(vertices));std::memcpy(packet.vertices.data(),vertices,sizeof(vertices));
    packet.indices={0,1,2,2,1,3};packet.vertex_shader=std::move(vertex_shader);packet.pixel_shader=std::move(pixel_shader);
    packet.textures=std::move(capture.textures);packet.native_texture_mask=capture.native_texture_mask;
    if(capture.cpu_geometry)packet.initial_clear=DrawPacket::AttachmentClear{};
    else {packet.initial_color.assign(std::size_t(width)*height*4,0);packet.initial_depth.assign(std::size_t(width)*height,1.f);}
    packet.color_write_mask=15;
    if(hash==kDownsample) {
        const auto& weight=constant(capture,255);
        if(packet.textures.size()!=1 || !std::isfinite(std::bit_cast<float>(weight[0]))) reject();
        packet.pixel_constants={weight};
    }
    else if(hash==kBlurH || hash==kBlurV) {
        // The guest's own kernel (translated offline, title_blur_kernel): its seven taps are the constants c0..c6, as the guest set
        // them. The horizontal op's taps are offsets and the vertical op's are weights; the program reads both from the same bank.
        for(std::size_t i=0;i<7;++i) packet.pixel_constants.push_back(constant(capture,i));
    }
    else if(hash==kModulate) {packet.pixel_constants={constant(capture,128)};packet.blend=stage_order!=180;bind_blend(packet,capture.raster);}
    else if(hash==kExposure) {packet.pixel_constants={constant(capture,254),constant(capture,255)};bind_blend(packet,capture.raster);}
    else if(hash==kBrightpass) {packet.pixel_constants={constant(capture,53),constant(capture,54)};bind_blend(packet,capture.raster);}
    else if(hash==kCutoff) {packet.pixel_constants={constant(capture,128),constant(capture,255)};packet.blend=true;bind_blend(packet,capture.raster);}
    else if(hash==kDepthBlend) {packet.pixel_constants={constant(capture,52),constant(capture,53),constant(capture,54)};}
    else if(hash==kDofComposite) {
        // Push layout {c53, c54}: inv-projection row (z/w lanes) then the DoF
        // params (y=strength, z=range divisor, w=offset), per the ucode in
        // decomp-transfer-plan.md T7. The blend/alpha-test handling is the
        // common CPU-geometry tail below.
        packet.pixel_constants={constant(capture,53),constant(capture,54)};
    }
    else if(hash==kColor) {
        // The guest colour-correction pass runs with blending disabled
        // (decomp 0x8233F880 sets the engine blend off around its draw) and
        // consumes m_ColorTransform0..2, three vec4s holding one matrix row
        // each plus that row's translation offset in the fourth lane
        // (decomp 0x8233F880 builds tint·brightness·contrast·saturation·hue
        // and uploads the columns every frame). They are per-frame state,
        // never constants of the program.
        if(capture.raster.blend_control!=0x00010001u || packet.textures.size()!=1) reject();
        packet.pixel_constants={constant(capture,128),constant(capture,129),constant(capture,130)};
    }
    if(capture.cpu_geometry) {
        bind_blend(packet,capture.raster);
        packet.blend=capture.raster.blend_control!=0x00010001u;
    }
    validate_packet(packet);return packet;
}

}
