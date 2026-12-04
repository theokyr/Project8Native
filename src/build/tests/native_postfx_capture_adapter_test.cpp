#include "native_renderer/postfx_capture_adapter.h"
#include "native_renderer/capture_loader.h"
#include "native_renderer/renderer.h"

#include <bit>
#include <cstring>
#include <iostream>
#include <chrono>
#include <filesystem>
#include <tuple>

using namespace thps::native_renderer;
namespace {
TexturePacket texture(std::uint32_t width,std::uint32_t height,TexturePacket::Format format=TexturePacket::Format::rgba8) {
    TexturePacket result;result.width=width;result.height=height;result.row_bytes=width*4;result.format=format;
    result.rgba.resize(std::size_t(result.row_bytes)*height,127);return result;
}
void put_be_float(std::uint8_t* out,float value) {
    const auto bits=std::bit_cast<std::uint32_t>(value);
    out[0]=bits>>24;out[1]=bits>>16;out[2]=bits>>8;out[3]=bits;
}
PostfxCapture capture(std::uint64_t order,std::uint64_t hash,std::uint32_t width,std::uint32_t height,
                      std::vector<TexturePacket> textures) {
    PostfxCapture result;result.frame=9;result.order=order;result.vertex_shader_hash=0x11215C54F02E6FF6ull;
    result.pixel_shader_hash=hash;result.textures=std::move(textures);result.raster.color_mask=15;
    result.raster.blend_control=order==1694?0x07060706u:(order==181 || order==182 || order==184)?0x01040104u:0x00010001u;
    const float vertices[3][6]={{-.5f,-.5f,1,1,0,0},{float(width)-.5f,-.5f,1,1,1,0},{-.5f,float(height)-.5f,1,1,0,1}};
    for(std::size_t v=0;v<3;++v) for(std::size_t word=0;word<6;++word)
        put_be_float(result.guest_vertices.data()+v*24+word*4,vertices[v][word]);
    const std::uint32_t weights[]={0x3b91431b,0x3d5d34f6,0x3e77d859,0x3ecc5052,0x3e77d859,0x3d5d34f6,0x3b91431b};
    for(std::size_t i=0;i<std::size(weights);++i) result.pixel_constants[i]=std::array<std::uint32_t,4>{weights[i],0,0,0};
    result.pixel_constants[53]=std::array<std::uint32_t,4>{0x3f169697,0x3f169697,0x3f169697,0x3f800000};
    result.pixel_constants[54]=std::array<std::uint32_t,4>{0,0,0xc1200000,0x41200000};
    result.pixel_constants[52]=std::array<std::uint32_t,4>{0x3f800000,0x3f800000,0x3f800000,0};
    result.pixel_constants[128]=std::array<std::uint32_t,4>{order==181?0x3e4ccccdu:order==182?0x3f666666u:0x3f169697u,0x3f169697,0x3f169697,0x3f800000};
    result.pixel_constants[254]=std::array<std::uint32_t,4>{0x3f000000,0xbf000000,0x3f800000,0x3e800000};
    result.pixel_constants[255]=std::array<std::uint32_t,4>{order==184?0x3f800000u:0x3de147aeu,order==184?0u:0x3e99999au,order==184?0u:0x3f170a3du,order==184?0u:0x3fb8aa3bu};
    return result;
}
ShaderArtifact shader() {ShaderArtifact value;value.spirv={0x07230203,0x10000,0,1,0};return value;}
}
int main() {
    int failures=0;
    const auto path=std::filesystem::temp_directory_path()/
        ("thp8-postfx-adapter-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Cleanup {std::filesystem::path path;~Cleanup(){std::filesystem::remove(path);}} cleanup{path};
    struct Case {std::uint64_t order,hash;std::uint32_t width,height;std::vector<TexturePacket> textures;bool blend;};
    std::vector<Case> cases;
    cases.push_back({156,0xB483156AEF85FDEAull,1,1,{texture(2,2),texture(1,1)},false});
    cases.push_back({158,0x1044AFD5C9BF3823ull,1040,584,{texture(1040,584),texture(1040,584,TexturePacket::Format::r32_float)},false});
    cases.push_back({160,0xFE4C9B95A407AD0Aull,260,146,{texture(1040,584)},false});
    for(auto [order,hash,width,height]:std::array<std::array<std::uint64_t,4>,8>{{
        {162,0x6EA4B85B45D0E13Cull,260,146},{164,0x56C9906C9805B191ull,260,146},
        {166,0x6EA4B85B45D0E13Cull,260,146},{168,0x56C9906C9805B191ull,260,146},
        {172,0x6EA4B85B45D0E13Cull,65,36},{174,0x56C9906C9805B191ull,65,36},
        {176,0x6EA4B85B45D0E13Cull,65,36},{178,0x56C9906C9805B191ull,65,36}}})
        cases.push_back({order,hash,std::uint32_t(width),std::uint32_t(height),{texture(width,height)},false});
    cases.push_back({170,0xFE4C9B95A407AD0Aull,65,36,{texture(260,146)},false});
    cases.push_back({180,0x9214AF3A8F5F1948ull,260,146,{texture(65,36)},false});
    cases.push_back({181,0x9214AF3A8F5F1948ull,260,146,{texture(260,146)},true});
    cases.push_back({182,0x9214AF3A8F5F1948ull,260,146,{texture(65,36)},true});
    cases.push_back({184,0x1B890C65197D3C74ull,1040,584,{texture(260,146),texture(1,1)},true});
    cases.push_back({186,0x946979CF1B08E7E3ull,1040,584,{texture(1040,584)},false});
    // The single-pass DoF composite (0x1A446F06C114E88C, frame2257 order1694):
    // resolved depth R32F (tex0) + blurred 260x146 (tex1), source-alpha blend.
    cases.push_back({1694,0x1A446F06C114E88Cull,1040,584,
                     {texture(1040,584,TexturePacket::Format::r32_float),texture(260,146)},true});
    // The DoF chain's alpha-tested draws reuse the bloom programs with the
    // captured DoF state (0x8700000c / 0x708574). Adapter cases exercise the
    // downsample and brightpass instances from orders 1647 and 1645.
    cases.push_back({1647,0xFE4C9B95A407AD0Aull,260,146,{texture(1040,584)},false});
    cases.push_back({1645,0x1044AFD5C9BF3823ull,1040,584,
                     {texture(1040,584),texture(1040,584,TexturePacket::Format::r32_float)},false});
    // The captured DoF-chain state words (frame2257): alpha test GREATER with
    // reference zero (color_control 0x8700000c) and depth writes on
    // (depth_control 0x708574). The three DoF cases above carry them.
    constexpr std::uint32_t dof_color_control=0x8700000cu,dof_depth_control=0x708574u;
    // Composite params: the captured c53 (inv-projection row z/w lanes) and
    // c54 (0xb75131e0,1.0,80300.0,100.0 - strength/range/offset).
    constexpr std::array<std::uint32_t,4> dof_depth_row{2147483648u,0u,3240099425u,1092616190u};
    constexpr std::array<std::uint32_t,4> dof_params{3075551712u,1065353216u,1201460736u,1120403456u};
    // The colour transform consumes the captured m_ColorTransform0..2 words
    // (frame2357 order1644): three vec4s, one matrix row plus its translation
    // offset per lane 3.
    constexpr std::array<std::uint32_t,4> color_row0{1064632472u,1046613410u,1022580441u,3181463468u};
    constexpr std::array<std::uint32_t,4> color_row1{1037842832u,1065566248u,1021972919u,3181060815u};
    constexpr std::array<std::uint32_t,4> color_row2{1031367583u,1045202494u,1062532555u,3180456836u};
    for(auto& item:cases) {
        try {
            auto source=capture(item.order,item.hash,item.width,item.height,std::move(item.textures));
            if(item.hash==0x946979CF1B08E7E3ull) {
                source.pixel_constants[128]=color_row0;source.pixel_constants[129]=color_row1;
                source.pixel_constants[130]=color_row2;
            }
            if(item.order==1694 || item.order==1647 || item.order==1645) {
                source.raster.color_control=dof_color_control;
                source.raster.depth_control=dof_depth_control;
                // The DoF chain reaches the adapter on the CPU-geometry route
                // (its per-frame target resolves change the render-target
                // cache, so the draws surface there).
                source.cpu_geometry=true;
            }
            if(item.order==1694) {
                source.pixel_constants[53]=dof_depth_row;
                source.pixel_constants[54]=dof_params;
            }
            auto packet=adapt_postfx_capture(std::move(source),shader(),shader());
            if(item.hash==0x946979CF1B08E7E3ull &&
               (packet.pixel_constants.size()!=3 || packet.pixel_constants[0]!=color_row0 ||
                packet.pixel_constants[1]!=color_row1 || packet.pixel_constants[2]!=color_row2))
                throw Error(ErrorCode::invalid_input,"Colour transform constants differ from captured rows");
            if(item.order==1694 && (packet.pixel_constants.size()!=2 ||
               packet.pixel_constants[0]!=dof_depth_row || packet.pixel_constants[1]!=dof_params ||
               !packet.blend))
                throw Error(ErrorCode::invalid_input,"DoF composite constants/blend differ from captured words");
            if(item.order==1694 && packet.alpha_test)
                throw Error(ErrorCode::invalid_input,"DoF composite must drop the alpha test");
            if(packet.frame_id!=9 || packet.draw_id!=item.order || packet.width!=item.width || packet.height!=item.height ||
               packet.indices!=std::vector<std::uint32_t>({0,1,2,2,1,3}) || packet.blend!=item.blend) ++failures;
            save_postfx_capture(packet,path);auto roundtrip=load_draw_capture(path);
            if(roundtrip.vertices!=packet.vertices || roundtrip.indices!=packet.indices ||
               roundtrip.pixel_constants!=packet.pixel_constants || roundtrip.blend!=packet.blend ||
               roundtrip.textures.size()!=packet.textures.size()) {std::cerr<<"roundtrip fail order="<<item.order<<'\n';++failures;}
        } catch(const std::exception& error) {std::cerr<<item.order<<": "<<error.what()<<'\n';++failures;}
    }
    auto bad=capture(160,0xFE4C9B95A407AD0Aull,260,146,{texture(1040,584)});bad.guest_vertices[0]^=1;
    try {adapt_postfx_capture(std::move(bad),shader(),shader());++failures;} catch(const Error&) {}
    // The colour transform rejects a missing matrix row, blending and a
    // second texture: the captured domain is exactly one RGBA8 texture and
    // three per-frame constant rows.
    for(unsigned mutation=0;mutation<3;++mutation) {
        auto graded=capture(186,0x946979CF1B08E7E3ull,1040,584,{texture(1040,584)});
        graded.pixel_constants[128]=color_row0;graded.pixel_constants[129]=color_row1;
        graded.pixel_constants[130]=color_row2;
        if(mutation==0)graded.pixel_constants[129].reset();
        else if(mutation==1)graded.raster.blend_control=0x01040104u;
        else graded.textures.push_back(texture(1040,584));
        try {adapt_postfx_capture(std::move(graded),shader(),shader());std::cerr<<"mutation accepted="<<mutation<<'\n';++failures;}
        catch(const Error&) {}
    }
    try {
        auto shifted=capture(452,0xFE4C9B95A407AD0Aull,260,146,{texture(1040,584)});
        shifted.graph_index=2;
        const auto packet=adapt_postfx_capture(std::move(shifted),shader(),shader());
        if(packet.draw_id!=452 || packet.width!=260 || packet.height!=146) ++failures;
    } catch(const std::exception& error) {std::cerr<<"shifted: "<<error.what()<<'\n';++failures;}
    for(const auto [graph_index,input_width,input_height,output_width,output_height]:
        {std::tuple{13u,65u,36u,260u,146u},std::tuple{14u,260u,146u,1040u,584u}}) try {
        auto late=capture(500+graph_index,0x9214AF3A8F5F1948ull,output_width,output_height,
                          {texture(input_width,input_height)});
        late.graph_index=graph_index;late.material_leading=true;
        const auto packet=adapt_postfx_capture(std::move(late),shader(),shader());
        if(packet.width!=output_width || packet.height!=output_height) ++failures;
    } catch(const std::exception& error) {std::cerr<<"late modulate: "<<error.what()<<'\n';++failures;}
    constexpr std::uint32_t prefix[][4]={{1040,584,260,146},{260,146,65,36},
        {65,36,32,32},{32,32,8,8},{8,8,2,2}};
    for(std::uint32_t i=0;i<5;++i) {
        const auto& s=prefix[i];auto input=capture(900+i*2,0xFE4C9B95A407AD0Aull,s[2],s[3],{texture(s[0],s[1])});
        input.exposure_prefix_index=i;input.pixel_constants[255]=std::array<std::uint32_t,4>{0x3d000000,0,0,0};
        try {
            const auto packet=adapt_postfx_capture(input,shader(),shader());
            if(packet.width!=s[2] || packet.height!=s[3] || packet.pixel_constants.size()!=1 ||
               packet.pixel_constants[0]!=*input.pixel_constants[255])++failures;
        } catch(const Error&) {++failures;}
        for(unsigned mutation=0;mutation<7;++mutation) {
            auto bad=input;
            switch(mutation) {
            case 0:bad.exposure_prefix_index=5;break;
            case 1:bad.textures[0].width++;break;
            case 2:bad.graph_index=0;break;
            case 3:bad.material_leading=true;break;
            case 4:bad.pixel_constants[255].reset();break;
            case 5:(*bad.pixel_constants[255])[0]=0x7fc00000;break;
            case 6:bad.textures.push_back(texture(1,1));break;
            }
            try {adapt_postfx_capture(std::move(bad),shader(),shader());++failures;} catch(const Error&) {}
        }
    }
    for(bool blend:{false,true}) {
        auto cpu=capture(731,0x9214AF3A8F5F1948ull,1040,584,{texture(260,146)});
        cpu.cpu_geometry=true;cpu.raster.blend_control=blend?0x01060106u:0x00010001u;
        auto p=adapt_postfx_capture(cpu,shader(),shader());
        if(p.draw_id!=731 || p.width!=1040 || p.height!=584 || p.blend!=blend)++failures;
        if(!p.initial_clear || !p.initial_color.empty() || !p.initial_depth.empty())++failures;
        auto native=cpu;native.native_texture_mask=1;native.textures[0].rgba.clear();
        const auto owned=adapt_postfx_capture(native,shader(),shader());
        if(owned.native_texture_mask!=1 || !owned.textures[0].bytes().empty() || !owned.initial_clear)++failures;
        native.textures[0]=cpu.textures[0];
        try{adapt_postfx_capture(std::move(native),shader(),shader());++failures;}catch(const Error&){}
        for(unsigned change=0;change<4;++change) {
            auto bad=cpu;
            if(change==0)bad.graph_index=14;
            if(change==1)put_be_float(bad.guest_vertices.data()+24,1038.5f);
            if(change==2)bad.raster.color_control|=8;
            if(change==3)bad.textures.push_back(texture(1,1));
            try{adapt_postfx_capture(std::move(bad),shader(),shader());++failures;}catch(const Error&){}
        }
    }
    try {
        auto cpu=capture(1629,0xC2E9B6D9E8798D7Bull,1040,584,
                         {texture(1040,584,TexturePacket::Format::r32_float),texture(1040,584)});
        cpu.cpu_geometry=true;
        const auto packet=adapt_postfx_capture(cpu,shader(),shader());
        if(packet.width!=1040 || packet.height!=584 || packet.textures.size()!=2 ||
           packet.pixel_constants!=std::vector<std::array<std::uint32_t,4>>{
               *cpu.pixel_constants[52],*cpu.pixel_constants[53],*cpu.pixel_constants[54]})++failures;
    } catch(const std::exception& error) {std::cerr<<"depth blend: "<<error.what()<<'\n';++failures;}
    std::cout<<"native postfx capture adapter failures="<<failures<<'\n';return failures?1:0;
}
