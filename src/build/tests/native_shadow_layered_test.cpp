#include "native_renderer/scene_shadow_layered_capture.h"
#include "native_renderer/renderer.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <iostream>
using namespace thps::native_renderer;
namespace {
void word(std::vector<uint8_t>& bytes,size_t offset,uint32_t v) {
    for(size_t i=0;i<4;++i)bytes[offset+i]=uint8_t(v>>(24-8*i));
}
ShaderArtifact shader(){ShaderArtifact s;s.spirv={0x07230203,0x10000,0,1,0};return s;}
SceneShadowLayeredCapture fixture(bool specular=false) {
    SceneShadowLayeredCapture c;c.frame=9;c.order=12;
    c.vertex_shader_hash=0x96B14AFDAFF78D48ull;c.pixel_shader_hash=0xDDB0F0623C18C5D3ull;
    c.primitive=6;c.index_element_size=2;c.vertex_fetch=95;
    c.raster_control=0x218000;c.mode_control=4;c.depth_control=0x700736;c.color_control=0x87000004;c.blend_control=0x10001;c.color_mask=15;
    c.viewport={0,0,16,12,0,1};c.scissor={1,2,15,11};
    for(unsigned base:{144u,148u,216u,220u,224u})for(unsigned i=0;i<4;++i)
        c.vertex_constants[base+i][i]=std::bit_cast<uint32_t>(1.f);
    c.vertex_constants[219]={std::bit_cast<uint32_t>(2.f),std::bit_cast<uint32_t>(3.f),std::bit_cast<uint32_t>(4.f),std::bit_cast<uint32_t>(1.f)};
    c.vertex_constants[255][0]=std::bit_cast<uint32_t>(.5f);c.vertex_constants[255][1]=std::bit_cast<uint32_t>(-.5f);
    if(specular) {
        c.vertex_shader_hash=0x835D5FD9597702F5ull;c.pixel_shader_hash=0x89330BA267C186F0ull;
        c.vertex_constants[218][2]=std::bit_cast<uint32_t>(2.f);
    }
    const size_t stride=specular?32:48;
    c.guest_vertices.resize(4*stride);
    for(size_t i=0;i<4;++i) {
        word(c.guest_vertices,i*stride,std::bit_cast<uint32_t>(float(i&1)));
        word(c.guest_vertices,i*stride+4,std::bit_cast<uint32_t>(float(i>>1)));
        word(c.guest_vertices,i*stride+8,std::bit_cast<uint32_t>(.25f));
        word(c.guest_vertices,i*stride+12,511u<<22);
        word(c.guest_vertices,i*stride+16,0x80402010);
        for(size_t k=0;k<(specular?3:7);++k)
            word(c.guest_vertices,i*stride+20+4*k,specular?std::array<uint32_t,3>{0x34003800,0x38003c00,0x3c004000}[k]:0x34003800);
    }
    c.guest_indices={0,0,0,1,0,2,0,3};
    for(size_t i=0;i<(specular?4:5);++i){TexturePacket t;t.width=t.height=1;t.row_bytes=4;t.rgba={32,64,96,128};c.textures.push_back(t);}
    return c;
}
SceneShadowLayeredCapture normal_fixture() {
    auto c=fixture();c.vertex_shader_hash=0xF32F76C4903921CAull;c.pixel_shader_hash=0xF96977A860B352F2ull;
    c.vertex_constants[216]=std::bit_cast<std::array<uint32_t,4>>(std::array<float,4>{2,1,0,0});
    c.vertex_constants[217]=std::bit_cast<std::array<uint32_t,4>>(std::array<float,4>{0,3,1,0});
    c.vertex_constants[218]=std::bit_cast<std::array<uint32_t,4>>(std::array<float,4>{1,0,4,0});
    c.guest_vertices.assign(160,0);
    for(size_t i=0;i<4;++i) {
        word(c.guest_vertices,i*40,std::bit_cast<uint32_t>(float(i&1)));
        word(c.guest_vertices,i*40+4,std::bit_cast<uint32_t>(float(i>>1)));
        word(c.guest_vertices,i*40+8,std::bit_cast<uint32_t>(.25f));
        word(c.guest_vertices,i*40+12,511u<<22);word(c.guest_vertices,i*40+16,1023u);
        word(c.guest_vertices,i*40+20,0xdeadc0de);word(c.guest_vertices,i*40+24,0x80402010);
        for(size_t k=0;k<3;++k)word(c.guest_vertices,i*40+28+4*k,std::array<uint32_t,3>{0x34003800,0x38003c00,0x3c004000}[k]);
    }
    return c;
}
}
int main(){try {
    unsigned failed=0,cases=0;
    const auto check=[&](bool ok,const char* name){++cases;if(!ok){++failed;std::cerr<<name<<'\n';}};
    const auto rejects=[&](auto c){bool rejected=false;try{adapt_scene_shadow_layered_capture(c,shader(),shader());}catch(const Error&){rejected=true;}check(rejected,"invalid capture admitted");};
    const auto extended_uv=[&](auto c,size_t pair){
        const auto p=adapt_scene_shadow_layered_capture(c,shader(),shader());ShadowLayeredVertex first;
        std::memcpy(&first,p.vertices.data(),sizeof(first));
        check(first.uv[pair][0]==98304.f && first.uv[pair][1]==.5f,"Xenos exponent31 UV remains finite and unbounded");
    };
    auto c=fixture();const auto p=adapt_scene_shadow_layered_capture(c,shader(),shader());
    for(const auto depth:{0x708736u,0x708536u}) {
        auto inert_stencil=c;inert_stencil.depth_control=depth;
        const auto same=adapt_scene_shadow_layered_capture(inert_stencil,shader(),shader());
        check(same.vertices==p.vertices&&same.indices==p.indices&&same.depth_test==p.depth_test&&
              same.depth_write==p.depth_write&&same.depth_compare==p.depth_compare&&
              same.stencil_equal==p.stencil_equal&&same.color_write_mask==p.color_write_mask,
              "disabled stencil fields preserve layered packet");
        inert_stencil.depth_control|=1;rejects(inert_stencil);
    }
    ShadowLayeredVertex v;std::memcpy(&v,p.vertices.data()+3*sizeof(v),sizeof(v));
    auto ndc=c;ndc.ndc_offset={1.f/16,1.f/12,0.f};
    const auto ndc_packet=adapt_scene_shadow_layered_capture(ndc,shader(),shader());ShadowLayeredVertex shifted_vertex{};
    std::memcpy(&shifted_vertex,ndc_packet.vertices.data()+3*sizeof(v),sizeof(v));
    check(shifted_vertex.position[0]==v.position[0]+1.f/16 &&
          std::abs(shifted_vertex.position[1]-(v.position[1]-1.f/12))<1e-6f &&
          shifted_vertex.position[2]==v.position[2] && shifted_vertex.uv==v.uv &&
          shifted_vertex.shadow==v.shadow && ndc_packet.indices==p.indices,
          "96B1 guest NDC tail moves only clip position");
    check(v.position==std::array<float,4>{1,1,.25f,1} && v.world==std::array<float,3>{3,4,4.25f},"clip and translated world positions");
    check(v.normal==std::array<float,3>{0,0,1} && v.shadow[0]==std::array<float,3>{1,0,.25f} && v.shadow[1]==v.shadow[0],"normal and independent shadow transforms");
    check(v.color==0x80102040,"ARGB source to RGBA packet");
    for(auto uv:v.uv)check(uv==std::array<float,2>{.25f,.5f},"seven UV pairs");
    check(p.indices==std::vector<uint32_t>{0,1,2,2,1,3} && p.scissor==c.scissor && p.depth_test && p.depth_write && !p.blend && !p.alpha_test,"indices and raster state");
    check(p.textures.size()==8 && p.textures[5].format==TexturePacket::Format::rgba8 && p.textures[6].format==TexturePacket::Format::d24fs8_bits && p.textures[7].format==TexturePacket::Format::d24fs8_bits,"explicit shadow binding markers");
    auto shifted=c;shifted.pixel_shader_hash=0x5FD2AB7C058BE27Full;
    const auto five_shifted=adapt_scene_shadow_layered_capture(shifted,shader(),shader());
    check(is_shadow_layered_packet(five_shifted) && five_shifted.vertices==p.vertices && five_shifted.indices==p.indices && five_shifted.textures.size()==8,
        "5FD2 five-asset material retains shared vertex and shadow interfaces");
    auto compact=c;compact.vertex_shader_hash=0x62687D71C1822AA9ull;compact.pixel_shader_hash=0x526C73593E1D3EE6ull;
    compact.textures.resize(1);compact.guest_vertices.assign(4*24,0);
    for(size_t i=0;i<4;++i) {
        word(compact.guest_vertices,i*24,std::bit_cast<uint32_t>(float(i&1)));
        word(compact.guest_vertices,i*24+4,std::bit_cast<uint32_t>(float(i>>1)));
        word(compact.guest_vertices,i*24+8,std::bit_cast<uint32_t>(.25f));
        word(compact.guest_vertices,i*24+12,511u<<22);word(compact.guest_vertices,i*24+16,0x80402010);
        word(compact.guest_vertices,i*24+20,0x34003800);
    }
    const auto one=adapt_scene_shadow_layered_capture(compact,shader(),shader());
    std::memcpy(&v,one.vertices.data()+3*sizeof(v),sizeof(v));
    check(is_shadow_layered_packet(one) && v.position==std::array<float,4>{1,1,.25f,1} &&
        v.normal==std::array<float,3>{0,0,1} && v.uv[0]==std::array<float,2>{.25f,.5f} && one.textures.size()==8,
        "526C compact receiver retains position, normalized normal, UV and shadow slots");
    compact.textures[0].dimension=TexturePacket::Dimension::cube;compact.textures[0].rgba.resize(24);rejects(compact);
    auto five_uv=c;five_uv.vertex_shader_hash=0xF81044A00FE830A7ull;five_uv.pixel_shader_hash=0x6F69939770F9256Eull;
    five_uv.textures.resize(4);five_uv.guest_vertices.assign(4*44,0);
    for(size_t i=0;i<4;++i) {
        word(five_uv.guest_vertices,i*44,std::bit_cast<uint32_t>(float(i&1)));
        word(five_uv.guest_vertices,i*44+4,std::bit_cast<uint32_t>(float(i>>1)));
        word(five_uv.guest_vertices,i*44+8,std::bit_cast<uint32_t>(.25f));
        word(five_uv.guest_vertices,i*44+12,511u<<22);word(five_uv.guest_vertices,i*44+16,1023u);
        word(five_uv.guest_vertices,i*44+20,0x80402010);
        for(size_t k=0;k<5;++k)word(five_uv.guest_vertices,i*44+24+4*k,0x34003800);
    }
    const auto four_five_uv=adapt_scene_shadow_layered_capture(five_uv,shader(),shader());
    std::memcpy(&v,four_five_uv.vertices.data()+3*sizeof(v),sizeof(v));
    check(is_shadow_layered_packet(four_five_uv) && v.position==std::array<float,4>{1,1,.25f,1} &&
        v.normal==std::array<float,3>{0,0,1} && v.tangent==std::array<float,3>{1,0,0} &&
        v.binormal==std::array<float,3>{0,1,0} && v.uv[4]==std::array<float,2>{.25f,.5f} &&
        four_five_uv.textures.size()==8,"6F69 five-UV normal material retains basis, UV and shadow interfaces");
    auto five_asset=five_uv;five_asset.pixel_shader_hash=0x25568CBCFDAEFC96ull;
    five_asset.textures.push_back(c.textures.back());
    const auto five_asset_packet=adapt_scene_shadow_layered_capture(five_asset,shader(),shader());
    check(is_shadow_layered_packet(five_asset_packet) && five_asset_packet.vertices==four_five_uv.vertices &&
        five_asset_packet.indices==four_five_uv.indices && five_asset_packet.textures.size()==8 &&
        five_asset_packet.textures[4].rgba==five_asset.textures[4].rgba,
        "2556 five-asset variant retains shared geometry and fifth material texture");
    auto simple=c;simple.pixel_shader_hash=0x58263FD92B58CFD7ull;simple.textures.resize(3);
    const auto three=adapt_scene_shadow_layered_capture(simple,shader(),shader());
    check(is_shadow_layered_packet(three) && three.vertices==p.vertices && three.indices==p.indices && three.textures.size()==8,"three-asset material retains vertex and shadow interfaces");
    check(three.textures[3].rgba==std::vector<uint8_t>(4) && three.textures[6].format==TexturePacket::Format::d24fs8_bits,"unused asset slots and required shadow markers");
    auto distant=simple;distant.pixel_shader_hash=0x47A1169829F2BB5Aull;distant.depth_control=0x708736;
    const auto three_distant=adapt_scene_shadow_layered_capture(distant,shader(),shader());
    check(is_shadow_layered_packet(three_distant) && three_distant.vertices==three.vertices &&
          three_distant.indices==three.indices && three_distant.textures.size()==8 &&
          three_distant.textures[6].format==TexturePacket::Format::d24fs8_bits,
          "47A1 three-asset inert-stencil receiver retains source geometry and native shadow slots");
    auto four_asset=simple;four_asset.pixel_shader_hash=0x3CB30A72FBDCFF12ull;
    four_asset.textures.push_back(c.textures.back());
    const auto four_asset_packet=adapt_scene_shadow_layered_capture(four_asset,shader(),shader());
    check(is_shadow_layered_packet(four_asset_packet) && four_asset_packet.vertices==p.vertices &&
        four_asset_packet.indices==p.indices && four_asset_packet.textures.size()==8 &&
        four_asset_packet.textures[3].rgba==four_asset.textures[3].rgba,
        "3CB3 four-asset variant retains shared geometry and fourth material texture");
    simple.color_control=0x8700000C;simple.alpha_reference_bits=0x3e800000;
    const auto cutout=adapt_scene_shadow_layered_capture(simple,shader(),shader());
    check(cutout.alpha_test && cutout.alpha_compare==DrawPacket::Compare::greater && cutout.alpha_reference==.25f,
        "three-asset material retains enabled GREATER alpha comparison and reference");
    simple.alpha_reference_bits=0x7fc00000;rejects(simple);simple.alpha_reference_bits=0;
    simple.textures.push_back(c.textures.back());rejects(simple);
    TitleShaderResources resources;TitleVertexFetch d;d.fetch=95;d.stride_words=12;d.format=57;d.is_signed=true;d.swizzle={7,0,2,1};resources.fetches.push_back(d);
    c.native_positions=prepare_title_scene_positions(resources,c.guest_vertices,2);
    const auto field=[&](int offset,uint32_t format){auto a=d;a.offset_words=offset;a.format=format;a.is_signed=format!=6;a.is_normalized=format!=31;resources.fetches.push_back(a);};
    field(3,16);field(4,6);for(int k=5;k<12;++k)field(k,31);
    c.native_attributes=prepare_title_scene_attributes(resources,{std::span<const uint8_t>{},c.guest_vertices},{0,2});
    c.native_indices=prepare_title_scene_indices(c.guest_indices,6,2,1,32767,0,0,0,3);
    std::fill(c.guest_vertices.begin(),c.guest_vertices.end(),0);
    const auto owned=adapt_scene_shadow_layered_capture(c,shader(),shader());
    check(owned.vertices==p.vertices && owned.indices==p.indices,"CPU ownership survives raw vertex mutation");
    {
        auto specular=fixture(true);auto four=adapt_scene_shadow_layered_capture(specular,shader(),shader());
        std::memcpy(&v,four.vertices.data()+3*sizeof(v),sizeof(v));
        check(is_shadow_layered_packet(four) && v.normal==std::array<float,3>{0,0,2},"835D retains non-unit transformed normal");
        check(v.position==std::array<float,4>{1,1,.25f,1} && v.world==std::array<float,3>{3,4,4.5f},"835D clip and world transforms");
        check(v.uv[0]==std::array<float,2>{.25f,.5f} && v.uv[1]==std::array<float,2>{.5f,1} && v.uv[2]==std::array<float,2>{1,2},"835D three distinct UV pairs");
        for(size_t k=3;k<7;++k)check(v.uv[k]==std::array<float,2>{},"835D unused UV padding");
        check(four.textures.size()==8 && four.textures[3].rgba==specular.textures[3].rgba && four.textures[4].rgba==std::vector<uint8_t>(4) && four.textures[6].format==TexturePacket::Format::d24fs8_bits,"8933 fourth asset and shadow binding padding");
        auto dual=specular;dual.pixel_shader_hash=0xD5C9F298D804D1DAull;dual.depth_control=0x708736;
        const auto dual_packet=adapt_scene_shadow_layered_capture(dual,shader(),shader());
        check(is_shadow_layered_packet(dual_packet) && dual_packet.vertices==four.vertices &&
              dual_packet.indices==four.indices && dual_packet.textures.size()==8 &&
              dual_packet.textures[6].format==TexturePacket::Format::d24fs8_bits,
              "D5C9 four-asset inert-stencil receiver retains the 835D layout and shadow slots");
        TitleShaderResources spec_resources=resources;spec_resources.fetches.resize(6);
        for(auto& fetch:spec_resources.fetches)fetch.stride_words=8;
        specular.native_positions=prepare_title_scene_positions(spec_resources,specular.guest_vertices,2);
        specular.native_attributes=prepare_title_scene_attributes(spec_resources,{std::span<const uint8_t>{},specular.guest_vertices},{0,2});
        specular.native_indices=prepare_title_scene_indices(specular.guest_indices,6,2,1,32767,0,0,0,3);
        std::fill(specular.guest_vertices.begin(),specular.guest_vertices.end(),0);
        const auto spec_owned=adapt_scene_shadow_layered_capture(specular,shader(),shader());
        check(spec_owned.vertices==four.vertices && spec_owned.indices==four.indices,"835D owned positions, three UVs and normal survive raw mutation");
        specular=fixture(true);specular.color_control|=8;specular.alpha_reference_bits=0x3e800000;
        const auto alpha=adapt_scene_shadow_layered_capture(specular,shader(),shader());
        check(alpha.alpha_test && alpha.alpha_compare==DrawPacket::Compare::greater && alpha.alpha_reference==.25f,"8933 owns GREATER alpha state");
        specular.alpha_reference_bits=0x7fc00000;rejects(specular);
        specular=fixture(true);specular.textures.pop_back();rejects(specular);
        specular=fixture(true);specular.textures.push_back(specular.textures.back());rejects(specular);
        specular=fixture(true);specular.guest_vertices.pop_back();rejects(specular);
        specular=fixture(true);specular.pixel_shader_hash=0x58263FD92B58CFD7ull;rejects(specular);
        specular=fixture(true);specular.color_control=0x8700000D;rejects(specular);
        specular=fixture(true);specular.blend_control^=1;rejects(specular);
        specular=fixture(true);specular.vertex_constants[151][3]=0;rejects(specular);
    }
    {
        auto normal=normal_fixture();auto packet=adapt_scene_shadow_layered_capture(normal,shader(),shader());
        std::memcpy(&v,packet.vertices.data()+3*sizeof(v),sizeof(v));
        check(v.position==std::array<float,4>{1,1,.25f,1} && v.world==std::array<float,3>{4.25f,7,6},"F32F independent clip/world transforms");
        check(v.normal==std::array<float,3>{1,0,4} && v.tangent==std::array<float,3>{2,1,0},"F32F preserves transformed basis lengths");
        for(size_t k=0;k<3;++k)check(std::abs(v.binormal[k]-std::array<float,3>{-4.f/9,8.f/9,1.f/9}[k])<1e-6f,"F32F normalized cross product");
        check(v.shadow[0]==std::array<float,3>{1,0,.25f} && v.shadow[1]==v.shadow[0],"F32F independent shadow projections");
        check(v.color==0x80102040 && v.uv[0]==std::array<float,2>{.25f,.5f} && v.uv[1]==std::array<float,2>{.5f,1} && v.uv[2]==std::array<float,2>{1,2},"F32F color and all three UV pairs");
        for(size_t k=3;k<7;++k)check(v.uv[k]==std::array<float,2>{},"F32F unused UV padding remains zero");
        check(packet.textures.size()==8 && packet.textures[5].rgba==std::vector<uint8_t>(4) && packet.textures[6].format==TexturePacket::Format::d24fs8_bits,"F969 five assets and native shadow markers");
        auto dual=normal;dual.pixel_shader_hash=0xC9661314B76C117Bull;dual.depth_control=0x708736;
        const auto dual_packet=adapt_scene_shadow_layered_capture(dual,shader(),shader());
        check(is_shadow_layered_packet(dual_packet) && dual_packet.vertices==packet.vertices &&
              dual_packet.indices==packet.indices && dual_packet.textures.size()==8 &&
              dual_packet.textures[6].format==TexturePacket::Format::d24fs8_bits,
              "C966 five-asset inert-stencil receiver retains F32F basis and shadow slots");
        auto changed=normal;for(size_t i=0;i<4;++i)word(changed.guest_vertices,i*40+20,0xffffffff);
        check(adapt_scene_shadow_layered_capture(changed,shader(),shader()).vertices==packet.vertices,"F969 does not consume second tangent");
        TitleShaderResources resources;TitleVertexFetch d;d.fetch=95;d.stride_words=10;d.format=57;d.is_signed=true;d.swizzle={0,1,2,7};resources.fetches.push_back(d);
        const auto field=[&](int offset,uint32_t format){auto a=d;a.offset_words=offset;a.format=format;a.is_signed=format!=6;a.is_normalized=format!=31;resources.fetches.push_back(a);};
        for(int k=3;k<6;++k)field(k,16);field(6,6);for(int k=7;k<10;++k)field(k,31);
        normal.native_positions=prepare_title_scene_positions(resources,normal.guest_vertices,2);
        normal.native_attributes=prepare_title_scene_attributes(resources,{std::span<const uint8_t>{},normal.guest_vertices},{0,2});
        normal.native_indices=prepare_title_scene_indices(normal.guest_indices,6,2,1,32767,0,0,0,3);
        std::fill(normal.guest_vertices.begin(),normal.guest_vertices.end(),0);
        const auto owned=adapt_scene_shadow_layered_capture(normal,shader(),shader());
        check(owned.vertices==packet.vertices && owned.indices==packet.indices,"F32F owned attributes survive raw mutation");
        normal=normal_fixture();word(normal.guest_vertices,12,0);const auto zero=adapt_scene_shadow_layered_capture(normal,shader(),shader());std::memcpy(&v,zero.vertices.data(),sizeof(v));
        check(v.normal==std::array<float,3>{} && v.binormal==std::array<float,3>{},"F32F zero normal and cross product stay zero");
        for(size_t slot=0;slot<5;++slot){auto wrong=normal_fixture();wrong.textures[slot].dimension=TexturePacket::Dimension::cube;wrong.textures[slot].rgba.resize(24);rejects(wrong);}
        normal=normal_fixture();normal.textures.pop_back();rejects(normal);
        normal=normal_fixture();normal.guest_vertices.pop_back();rejects(normal);
        normal=normal_fixture();normal.vertex_constants[147][3]=0;rejects(normal);
        normal=normal_fixture();normal.pixel_shader_hash=0xDDB0F0623C18C5D3ull;rejects(normal);
        normal=normal_fixture();word(normal.guest_vertices,28,0x7e003800);extended_uv(normal,0);
    }
    {
        auto opacity=normal_fixture();opacity.vertex_shader_hash=0x43569E53C6F172F7ull;opacity.pixel_shader_hash=0x226AECBB7585FBC9ull;
        const auto original=opacity.guest_vertices;opacity.guest_vertices.assign(176,0);
        for(size_t i=0;i<4;++i) {
            std::copy_n(original.data()+i*40,40,opacity.guest_vertices.data()+i*44);
            word(opacity.guest_vertices,i*44+20,1023u<<11);word(opacity.guest_vertices,i*44+40,0x40004200);
        }
        opacity.textures.push_back(opacity.textures.back());
        const auto packet=adapt_scene_shadow_layered_capture(opacity,shader(),shader());std::memcpy(&v,packet.vertices.data()+3*sizeof(v),sizeof(v));
        check(v.normal==std::array<float,3>{1,0,4} && v.tangent==std::array<float,3>{0,3,1},"4356 consumes the second transformed tangent");
        for(size_t k=0;k<3;++k)check(std::abs(v.binormal[k]-std::array<float,3>{-12,-1,3}[k]/std::sqrt(154.f))<1e-6f,"4356 normalized second cross product");
        check(v.uv[3]==std::array<float,2>{2,3} && packet.textures[5].rgba==opacity.textures[5].rgba && packet.textures.size()==8,"226A fourth UV pair and sixth asset precede native shadow markers");
        for(size_t k=4;k<7;++k)check(v.uv[k]==std::array<float,2>{},"4356 unused UV padding remains zero");
        auto unused=opacity;for(size_t i=0;i<4;++i)word(unused.guest_vertices,i*44+16,0);
        check(adapt_scene_shadow_layered_capture(unused,shader(),shader()).vertices==packet.vertices,"unused first tangent cannot affect 226A inputs");
        TitleShaderResources resources;TitleVertexFetch d;d.fetch=95;d.stride_words=11;d.format=57;d.is_signed=true;d.swizzle={0,1,2,7};resources.fetches.push_back(d);
        const auto field=[&](int offset,uint32_t format){auto a=d;a.offset_words=offset;a.format=format;a.is_signed=format!=6;a.is_normalized=format!=31;resources.fetches.push_back(a);};
        for(int k=3;k<6;++k)field(k,16);field(6,6);for(int k=7;k<11;++k)field(k,31);
        opacity.native_positions=prepare_title_scene_positions(resources,opacity.guest_vertices,2);
        opacity.native_attributes=prepare_title_scene_attributes(resources,{std::span<const uint8_t>{},opacity.guest_vertices},{0,2});
        opacity.native_indices=prepare_title_scene_indices(opacity.guest_indices,6,2,1,32767,0,0,0,3);
        std::fill(opacity.guest_vertices.begin(),opacity.guest_vertices.end(),0);
        const auto owned=adapt_scene_shadow_layered_capture(opacity,shader(),shader());
        check(owned.vertices==packet.vertices && owned.indices==packet.indices,"4356 CPU-owned attributes survive raw mutation");
        for(size_t slot=0;slot<6;++slot){auto wrong=unused;wrong.textures[slot].dimension=TexturePacket::Dimension::cube;wrong.textures[slot].rgba.resize(24);rejects(wrong);}
        auto wrong=unused;wrong.textures.pop_back();rejects(wrong);wrong=unused;wrong.guest_vertices.pop_back();rejects(wrong);
        wrong=unused;word(wrong.guest_vertices,40,0x7e003800);extended_uv(wrong,3);
    }
    {
        auto opacity=normal_fixture();opacity.vertex_shader_hash=0x12302B5403455E79ull;opacity.pixel_shader_hash=0xDEDA5BD9E1D0DE98ull;opacity.textures.resize(4);
        const auto packet=adapt_scene_shadow_layered_capture(opacity,shader(),shader());std::memcpy(&v,packet.vertices.data()+3*sizeof(v),sizeof(v));
        check(v.normal==std::array<float,3>{1,0,4} && v.world==std::array<float,3>{4.25f,7,6},"1230 retains the unnormalized source normal and translated world position");
        check(v.binormal==std::array<float,3>{} && v.tangent==std::array<float,3>{},"DEDA does not consume either tangent basis");
        check(v.color==0x80102040 && v.uv[0]==std::array<float,2>{.25f,.5f} && v.uv[1]==std::array<float,2>{.5f,1} && v.uv[2]==std::array<float,2>{1,2},"1230 color offset and three UV pairs");
        check(packet.textures.size()==8 && packet.textures[3].rgba==opacity.textures[3].rgba && packet.textures[4].rgba==std::vector<uint8_t>(4) && packet.textures[5].rgba==std::vector<uint8_t>(4),"DEDA four assets and two explicit padding slots");
        auto unused=opacity;for(size_t i=0;i<4;++i){word(unused.guest_vertices,i*40+16,0);word(unused.guest_vertices,i*40+20,0);}
        unused.vertex_constants[140].fill(0x7fc00000);unused.vertex_constants[255][2]=0x7fc00000;
        check(adapt_scene_shadow_layered_capture(unused,shader(),shader()).vertices==packet.vertices,"unused tangent and shadow-bias exports cannot affect DEDA");
        TitleShaderResources resources;TitleVertexFetch d;d.fetch=95;d.stride_words=10;d.format=57;d.is_signed=true;d.swizzle={0,1,2,7};resources.fetches.push_back(d);
        const auto field=[&](int offset,uint32_t format){auto a=d;a.offset_words=offset;a.format=format;a.is_signed=format!=6;a.is_normalized=format!=31;resources.fetches.push_back(a);};
        for(int k=3;k<6;++k)field(k,16);field(6,6);for(int k=7;k<10;++k)field(k,31);
        opacity.native_positions=prepare_title_scene_positions(resources,opacity.guest_vertices,2);
        opacity.native_attributes=prepare_title_scene_attributes(resources,{std::span<const uint8_t>{},opacity.guest_vertices},{0,2});
        opacity.native_indices=prepare_title_scene_indices(opacity.guest_indices,6,2,1,32767,0,0,0,3);
        std::fill(opacity.guest_vertices.begin(),opacity.guest_vertices.end(),0);
        const auto owned=adapt_scene_shadow_layered_capture(opacity,shader(),shader());
        check(owned.vertices==packet.vertices && owned.indices==packet.indices,"1230 CPU-owned geometry survives raw mutation");
        for(size_t slot=0;slot<4;++slot){auto wrong=unused;wrong.textures[slot].dimension=TexturePacket::Dimension::cube;wrong.textures[slot].rgba.resize(24);rejects(wrong);}
        auto wrong=unused;wrong.textures.pop_back();rejects(wrong);wrong=unused;wrong.guest_vertices.pop_back();rejects(wrong);
        wrong=unused;word(wrong.guest_vertices,36,0x7e003800);extended_uv(wrong,2);
    }
    {
        auto opacity=normal_fixture();opacity.vertex_shader_hash=0x9D204F4DF91FAB64ull;opacity.pixel_shader_hash=0xA596D292460FE279ull;opacity.textures.resize(7,opacity.textures.back());
        for(size_t i=0;i<4;++i){word(opacity.guest_vertices,i*40+20,0x80402010);
            for(size_t k=0;k<4;++k)word(opacity.guest_vertices,i*40+24+4*k,std::array<uint32_t,4>{0x34003800,0x38003c00,0x3c004000,0x40003400}[k]);}
        const auto packet=adapt_scene_shadow_layered_capture(opacity,shader(),shader());std::memcpy(&v,packet.vertices.data()+3*sizeof(v),sizeof(v));
        check(v.normal==std::array<float,3>{1,0,4} && v.world==std::array<float,3>{4.25f,7,6},"9D20 retains the unnormalized source normal and translated world position");
        check(v.tangent==std::array<float,3>{2,1,0} && std::abs(v.binormal[0]+4/std::sqrt(81.f))<1e-6f && std::abs(v.binormal[1]-8/std::sqrt(81.f))<1e-6f && std::abs(v.binormal[2]-1/std::sqrt(81.f))<1e-6f,"A596 consumes the transformed tangent and normalized cross product");
        check(v.color==0x80102040 && v.uv[0]==std::array<float,2>{.25f,.5f} && v.uv[1]==std::array<float,2>{.5f,1} && v.uv[2]==std::array<float,2>{1,2} && v.uv[3]==std::array<float,2>{2,.25f},"9D20 color offset and four UV pairs");
        check(packet.textures.size()==9 && packet.textures[6].rgba==opacity.textures[6].rgba && packet.textures[7].format==TexturePacket::Format::d24fs8_bits && packet.textures[8].format==TexturePacket::Format::d24fs8_bits,"A596 preserves asset6 and places native shadows in slots7/8");
        check(shadow_layered_layout(opacity.vertex_shader_hash,opacity.pixel_shader_hash).shadow_offset()==7,"A596 native shadow offset");
        auto unused=opacity;
        unused.vertex_constants[140].fill(0x7fc00000);unused.vertex_constants[255][2]=0x7fc00000;
        check(adapt_scene_shadow_layered_capture(unused,shader(),shader()).vertices==packet.vertices,"unused shadow-bias export cannot affect A596");
        TitleShaderResources resources;TitleVertexFetch d;d.fetch=95;d.stride_words=10;d.format=57;d.is_signed=true;d.swizzle={0,1,2,7};resources.fetches.push_back(d);
        const auto field=[&](int offset,uint32_t format){auto a=d;a.offset_words=offset;a.format=format;a.is_signed=format!=6;a.is_normalized=format!=31;resources.fetches.push_back(a);};
        for(int k=3;k<5;++k)field(k,16);field(5,6);for(int k=6;k<10;++k)field(k,31);
        opacity.native_positions=prepare_title_scene_positions(resources,opacity.guest_vertices,2);
        opacity.native_attributes=prepare_title_scene_attributes(resources,{std::span<const uint8_t>{},opacity.guest_vertices},{0,2});
        opacity.native_indices=prepare_title_scene_indices(opacity.guest_indices,6,2,1,32767,0,0,0,3);
        std::fill(opacity.guest_vertices.begin(),opacity.guest_vertices.end(),0);
        const auto owned=adapt_scene_shadow_layered_capture(opacity,shader(),shader());
        check(owned.vertices==packet.vertices && owned.indices==packet.indices,"9D20 CPU-owned geometry survives raw mutation");
        for(size_t slot=0;slot<7;++slot){auto wrong=unused;wrong.textures[slot].dimension=TexturePacket::Dimension::cube;wrong.textures[slot].rgba.resize(24);rejects(wrong);}
        auto wrong=unused;wrong.textures.pop_back();rejects(wrong);wrong=unused;wrong.guest_vertices.pop_back();rejects(wrong);
        wrong=unused;word(wrong.guest_vertices,36,0x7e003800);extended_uv(wrong,3);
    }
    c=fixture();word(c.guest_vertices,12,0);auto zero=adapt_scene_shadow_layered_capture(c,shader(),shader());std::memcpy(&v,zero.vertices.data(),sizeof(v));
    check(v.normal==std::array<float,3>{},"zero normal remains finite zero");
    const auto layout_is=[](ShadowLayeredLayout a,ShadowLayeredLayout b){return a.stride==b.stride&&a.assets==b.assets&&a.uv_pairs==b.uv_pairs&&a.normalize_normal==b.normalize_normal&&a.tangent_normal==b.tangent_normal&&a.tangent_offset==b.tangent_offset&&a.color_offset==b.color_offset;};
    check(layout_is(shadow_layered_layout(0x5A70D05F9714FC09ull,0x410E4B17C9AEF04Eull),{40,7,4,false,true,16,20}),"5A70/410E seven-asset tangent layout");
    check(layout_is(shadow_layered_layout(0x7B15B2A22B8B974Bull,0x741074DBB9C3F50Dull),{40,7,5,false,false,16,16}),"7B15/7410 five-UV shadow layout");
    check(layout_is(shadow_layered_layout(0xBDD3990484DDB872ull,0x04E22EC4DD5BBE4Aull),{44,9,6,false,false,16,16}),"BDD3/04E2 six-UV shadow layout");
    check(layout_is(shadow_layered_layout(0x96B14AFDAFF78D48ull,0xEA9B993AD6CFC0A8ull),{48,7,7,true}),"96B1/EA9B seven-asset layered layout");
    for(auto pixel:{0xDDB0F0623C18C5D3ull,0x5FD2AB7C058BE27Full,0x58263FD92B58CFD7ull,0x89330BA267C186F0ull}) {
        auto blend=fixture(pixel==0x89330BA267C186F0ull);blend.pixel_shader_hash=pixel;
        blend.textures.resize(shadow_layered_layout(blend.vertex_shader_hash,pixel).assets);
        blend.color_control=0x8700000C;blend.alpha_reference_bits=0x3e48c8ca;blend.blend_control=0x07060706;
        const auto packet=adapt_scene_shadow_layered_capture(blend,shader(),shader());
        auto inert_blend=blend;inert_blend.depth_control=0x708736;
        const auto same_blend=adapt_scene_shadow_layered_capture(inert_blend,shader(),shader());
        check(same_blend.vertices==packet.vertices&&same_blend.indices==packet.indices&&
              same_blend.blend==packet.blend&&same_blend.alpha_test==packet.alpha_test&&
              same_blend.depth_compare==packet.depth_compare&&same_blend.stencil_equal==packet.stencil_equal,
              "disabled stencil pass operation preserves blended layered packet");
        check(packet.blend && packet.alpha_test && packet.depth_write && packet.alpha_reference==std::bit_cast<float>(blend.alpha_reference_bits),"all materials retain blend, alpha and depth-write state");
        for(auto channel:{packet.color_blend,packet.alpha_blend})
            check(channel.source==DrawPacket::BlendFactor::source_alpha && channel.destination==DrawPacket::BlendFactor::inverse_source_alpha && channel.operation==DrawPacket::BlendOperation::add,"both color and alpha use source-alpha interpolation");
        blend.blend_control=0x07060701;rejects(blend);
        blend.color_control=0x8700000D;rejects(blend);
    }
    // Facing is measured in homogeneous source coordinates, including
    // triangles crossing W=0. The third W of -3 faces backward, -2 is
    // degenerate, and -1 or 1 faces forward; reversed indices flip facing.
    for(bool opacity:{false,true})for(float w:{-3.f,-2.f,-1.f,1.f})for(bool reverse:{false,true})
        for(float x_scale:{-1.f,1.f})for(uint32_t faces=0;faces<8;++faces) {
            auto cull=opacity?normal_fixture():fixture();
            cull.vertex_shader_hash=opacity?0x12302B5403455E79ull:0x96B14AFDAFF78D48ull;
            cull.pixel_shader_hash=opacity?0xDEDA5BD9E1D0DE98ull:0x58263FD92B58CFD7ull;
            cull.textures.resize(opacity?4:3);const size_t stride=opacity?40:48;
            cull.raster_control=0x218000|faces;cull.ndc_scale[0]=x_scale;
            cull.guest_vertices.resize(3*stride);cull.guest_indices=reverse?
                std::vector<uint8_t>{0,0,0,2,0,1}:std::vector<uint8_t>{0,0,0,1,0,2};
            const std::array<std::array<float,3>,3> xyz{{{-.5f,-.5f,1.f},{.5f,-.5f,1.f},{0,1.f,w}}};
            for(size_t v=0;v<3;++v)for(size_t k=0;k<3;++k)
                word(cull.guest_vertices,v*stride+k*4,std::bit_cast<uint32_t>(xyz[v][k]));
            for(unsigned row=224;row<228;++row)cull.vertex_constants[row]={};
            cull.vertex_constants[224][0]=cull.vertex_constants[225][1]=0x3f800000;
            cull.vertex_constants[226][2]=0x3e800000;cull.vertex_constants[226][3]=0x3f800000;
            const bool positive=(w!=-3.f)!=reverse;
            const bool front=(faces&4)?!positive:positive;
            const bool kept=!(faces&3) || (w!=-2.f && !(front?(faces&1):(faces&2)));
            auto packet=prepare_scene_shadow_layered_capture(cull,shader(),shader());
            check(bool(packet)==kept,opacity?"DEDA source culling across camera plane and NDC reflection":
                "5826 source culling across camera plane and NDC reflection");
            if(packet)check(packet->indices==(reverse?std::vector<uint32_t>{0,2,1}:std::vector<uint32_t>{0,1,2}),
                "source culling preserves original vertex indices");
        }
    auto unqualified=fixture();unqualified.pixel_shader_hash=0x58263FD92B58CFD7ull;unqualified.textures.resize(3);
    unqualified.raster_control^=8;rejects(unqualified);
    unqualified=normal_fixture();unqualified.vertex_shader_hash=0x12302B5403455E79ull;
    unqualified.pixel_shader_hash=0xDEDA5BD9E1D0DE98ull;unqualified.textures.resize(4);
    unqualified.raster_control^=8;rejects(unqualified);
    c=fixture();c.mode_control=5;rejects(c);c=fixture();c.color_control=0x8700000D;rejects(c);
    try {
        c=fixture();c.mode_control=5;
        adapt_scene_shadow_layered_capture(c,shader(),shader());
        check(false,"raster diagnostic refused unsupported mode");
    } catch(const Error& error) {
        check(error.code==ErrorCode::unsupported &&
              std::string(error.what()).find("mode=0x5 depth=0x700736 color=0x87000004 blend=0x10001 mask=0xf")!=std::string::npos,
              "raster diagnostic includes refused state");
    }
    c=fixture();c.guest_vertices.pop_back();rejects(c);c=fixture();c.guest_indices[1]=4;rejects(c);
    c=fixture();c.vertex_constants[147][3]=0;rejects(c);c=fixture();c.textures.pop_back();rejects(c);
    c=fixture();c.pixel_shader_hash^=1;rejects(c);c=fixture();c.scissor[3]=13;rejects(c);
    std::cout<<"shadow layered cases="<<cases<<" failed="<<failed<<'\n';return failed?1:0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
