#include "native_renderer/title_scene_attributes.h"
#include "native_renderer/scene_color_capture_adapter.h"
#include "native_renderer/title_scene_outcome.h"
#include "native_renderer/capture_loader.h"
#include "native_renderer/title_scene_shaders.h"
#include "native_renderer/shader_descriptors.h"
#include "native_renderer/renderer.h"
#include "native_renderer/title_frame_archive.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace thps::native_renderer;
namespace {
void put_be(std::vector<std::uint8_t>& bytes,float value) {
    const auto bits=std::bit_cast<std::uint32_t>(value);
    bytes.insert(bytes.end(),{std::uint8_t(bits>>24),std::uint8_t(bits>>16),std::uint8_t(bits>>8),std::uint8_t(bits)});
}
void put_be(std::vector<std::uint8_t>& bytes,std::uint32_t value) {
    bytes.insert(bytes.end(),{std::uint8_t(value>>24),std::uint8_t(value>>16),std::uint8_t(value>>8),std::uint8_t(value)});
}
std::uint32_t packed_10_11_11(int x,int y,int z) {
    return (std::uint32_t(x)&0x7ffu)|((std::uint32_t(y)&0x7ffu)<<11)|((std::uint32_t(z)&0x3ffu)<<22);
}
ShaderArtifact shader() {ShaderArtifact value;value.spirv={0x07230203,0x10000,0,1,0};return value;}

// The stub above has no descriptors, and the wide-material dimension check now reads
// them. So the cases that exercise it need the pair's real artifact: with the stub the
// check skips, and every assertion about a dimension becomes an assertion about nothing.
// This is the first place in this file where an artifact's *contents* matter rather than
// its presence - and until it existed, the dimension cases were testing a check that
// could not fire.
std::filesystem::path artifact_directory;
ShaderArtifact shader_for(std::uint64_t vertex, std::uint64_t pixel) {
    ShaderArtifact value;
    for(const auto& recipe:title_scene_shader_recipes()) {
        if(recipe.vertex_hash!=vertex || recipe.pixel_hash!=pixel) continue;
        std::ifstream file(artifact_directory/recipe.pixel_file, std::ios::binary);
        if(!file) break;
        std::vector<char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        if(bytes.size()%4) break;
        value.spirv.edit().resize(bytes.size()/4);
        for(std::size_t i=0;i<value.spirv.size();++i) {
            const auto* q=reinterpret_cast<const unsigned char*>(bytes.data()+i*4);
            value.spirv.edit()[i]=std::uint32_t(q[0])|(std::uint32_t(q[1])<<8)|
                           (std::uint32_t(q[2])<<16)|(std::uint32_t(q[3])<<24);
        }
        break;
    }
    if(value.spirv.empty()) value.spirv={0x07230203,0x10000,0,1,0};
    value.source_hash=pixel;
    return value;
}

// Every environment conversion here goes through the pair's real artifact.
DrawPacket adapt_environment(SceneEnvironmentCapture capture) {
    const auto vertex=capture.vertex_shader_hash, pixel=capture.pixel_shader_hash;
    return adapt_scene_environment_capture(std::move(capture),shader(),shader_for(vertex,pixel));
}

// A dimension mismatch is repaired, not refused: to a zero null view of the dimension the
// fragment declares, which is the SDK behaviour the two originally-observed pairs were
// repaired with, now generalised. This flips the dimension the artifact does *not* want
// and asserts the repair restored the one it does - reading the expectation from the
// artifact, because writing it down per pair is what the adapter was doing and what this
// replaced.
void expect_dimension_repair(SceneEnvironmentCapture capture,std::size_t slot,int& failures) {
    const auto vertex=capture.vertex_shader_hash,pixel=capture.pixel_shader_hash;
    const bool wants_cube=shader_descriptors(shader_for(vertex,pixel).spirv).cube_at_binding(uint32_t(slot*2));
    capture.textures[slot].dimension=wants_cube?TexturePacket::Dimension::image_2d
                                               :TexturePacket::Dimension::cube;
    capture.textures[slot].rgba.resize(wants_cube?4u:24u,255);
    const auto packet=adapt_environment(std::move(capture));
    const auto expected=wants_cube?TexturePacket::Dimension::cube:TexturePacket::Dimension::image_2d;
    if(packet.textures[slot].dimension!=expected) {
        std::cerr<<"slot "<<slot<<" was not repaired to the declared dimension\n";++failures;}
    if(packet.textures[slot].width!=1||packet.textures[slot].height!=1) {
        std::cerr<<"slot "<<slot<<" was not repaired to a one-pixel null view\n";++failures;}
}
std::array<std::uint32_t,4> constant_bits(std::array<float,4> words) {
    std::array<std::uint32_t,4> out{};for(std::size_t i=0;i<4;++i)out[i]=std::bit_cast<std::uint32_t>(words[i]);return out;
}
SceneColorCapture capture() {
    SceneColorCapture value;value.frame=41;value.order=100;value.vertex_shader_hash=1;value.pixel_shader_hash=2;
    value.primitive=6;value.index_element_size=2;value.vertex_fetch=95;value.viewport={0,0,1040,584,0,1};
    value.color_mask=15;value.depth_control=0x700736;value.color_control=0x87000004;
    value.mode_control=4;value.blend_control=0x00010001;
    value.guest_indices={0,0,0,1,0,2,0,3};
    for(const auto& vertex:std::array<std::array<float,3>,4>{{{{-.5f,-.5f,.5f}},{{.5f,-.5f,.5f}},{{-.5f,.5f,.5f}},{{.5f,.5f,.5f}}}}) {
        for(float word:vertex) put_be(value.guest_vertices,word);
        value.guest_vertices.insert(value.guest_vertices.end(),8,0);
    }
    value.vertex_constants[0]={std::bit_cast<std::uint32_t>(.25f),std::bit_cast<std::uint32_t>(.5f),
                               std::bit_cast<std::uint32_t>(.75f),std::bit_cast<std::uint32_t>(1.f)};
    for(std::uint32_t row=0;row<4;++row) for(std::uint32_t column=0;column<4;++column)
        value.vertex_constants[224+row][column]=std::bit_cast<std::uint32_t>(row==column?1.f:0.f);
    return value;
}
SceneSkyCapture sky_capture() {
    SceneSkyCapture value;value.frame=41;value.order=142;value.vertex_shader_hash=3;value.pixel_shader_hash=4;
    value.primitive=6;value.index_element_size=2;value.vertex_fetch=95;value.viewport={0,0,1040,584,0,1};
    value.color_mask=15;value.depth_control=0x70;value.color_control=0xc;value.blend_control=6|(7<<8)|(6<<16)|(7u<<24);
    value.guest_indices={0,0,0,1,0,2,0,3};
    for(const auto& vertex:std::array<std::array<float,3>,4>{{{{-1.f,-1.f,1.f}},{{1.f,-1.f,1.f}},{{-1.f,1.f,1.f}},{{1.f,1.f,1.f}}}}) {
        for(float word:vertex) put_be(value.guest_vertices,word);value.guest_vertices.insert(value.guest_vertices.end(),8,0);
    }
    for(std::uint32_t row=0;row<4;++row)for(std::uint32_t column=0;column<4;++column)
        value.vertex_constants[224+row][column]=std::bit_cast<std::uint32_t>(row==column?1.f:0.f);
    const auto bits=[](std::array<float,4> words){std::array<std::uint32_t,4> out{};
        for(std::size_t i=0;i<4;++i)out[i]=std::bit_cast<std::uint32_t>(words[i]);return out;};
    value.vertex_constants[0]=bits({.086f,.145f,.478f,1.f});
    value.vertex_constants[1]=bits({.808f,.380f,.2f,1.f});
    value.vertex_constants[2]=bits({1.03f,-1.f,1.f,1.f});
    value.vertex_constants[3]=bits({70.f,1.f,0.f,.808f});
    value.vertex_constants[4]=bits({1.f,0.f,.808f,0.f});
    value.vertex_constants[177]=bits({.3535535f,-.7071068f,-.6123724f,0.f});
    value.vertex_constants[178]=bits({1.f,.827f,.647f,1.f});
    value.vertex_constants[254]=bits({1.f,.05968315f,1.5f,1.442695f});
    value.vertex_constants[255]=bits({.079577535f,0.f,0.f,0.f});
    value.pixel_constants[0]={1055286887u,1065353216u,1065353216u,2188640256u};
    value.pixel_constants[152]={2147483648u,0u,3240099426u,1092616192u};
    value.pixel_constants[153]={1036831949u,1137180672u,981209025u,987787320u};
    value.pixel_constants[255]={0u,1056964608u,0u,0u};
    value.texture.width=2;value.texture.height=2;value.texture.row_bytes=8;value.texture.rgba.resize(16,127);
    value.texture.min_filter=value.texture.mag_filter=TexturePacket::Filter::linear;return value;
}
SceneTexturedCapture textured_capture(float offset=0) {
    SceneTexturedCapture value;value.frame=41;value.order=101;value.vertex_shader_hash=5;value.pixel_shader_hash=6;
    value.primitive=6;value.index_element_size=2;value.vertex_fetch=95;value.viewport={0,0,1040,584,0,1};
    value.color_mask=15;value.depth_control=0x700736;value.color_control=0x8700000c;value.mode_control=4;value.blend_control=0x07060706;
    value.guest_indices={0,0,0,1,0,2,0,3};
    for(const auto& vertex:std::array<std::array<float,3>,4>{{{{-.5f+offset,-.5f,.5f}},{{.5f+offset,-.5f,.5f}},{{-.5f+offset,.5f,.5f}},{{.5f+offset,.5f,.5f}}}}) {
        for(float word:vertex) put_be(value.guest_vertices,word);value.guest_vertices.insert(value.guest_vertices.end(),4,0);
        value.guest_vertices.insert(value.guest_vertices.end(),{255,255,255,255,0x38,0,0x38,0});
    }
    value.vertex_constants[0]={std::bit_cast<std::uint32_t>(1.f),std::bit_cast<std::uint32_t>(1.f),std::bit_cast<std::uint32_t>(1.f),std::bit_cast<std::uint32_t>(1.f)};
    for(std::uint32_t row=0;row<4;++row)for(std::uint32_t column=0;column<4;++column)
        value.vertex_constants[224+row][column]=std::bit_cast<std::uint32_t>(row==column?1.f:0.f);
    value.texture.width=2;value.texture.height=2;value.texture.row_bytes=8;value.texture.rgba.resize(16,255);return value;
}
SceneDepthCapture depth_capture(bool textured) {
    SceneDepthCapture value;value.samples=2;value.frame=42;value.order=textured?29:26;value.vertex_shader_hash=7;value.pixel_shader_hash=8;
    value.primitive=6;value.index_element_size=2;value.position_fetch=95;value.viewport={0,0,1024,1024,0,1};
    value.color_mask=0;value.depth_control=0x700736;value.color_control=textured?0x8700000c:0;value.textured=textured;
    value.guest_indices={0,0,0,1,0,2,0,3};
    for(const auto& vertex:std::array<std::array<float,3>,4>{{{{-.5f,-.5f,.5f}},{{.5f,-.5f,.5f}},{{-.5f,.5f,.5f}},{{.5f,.5f,.5f}}}}) {
        for(float word:vertex) put_be(value.guest_positions,word);value.guest_positions.insert(value.guest_positions.end(),12,0);
        if(textured)value.guest_attributes.insert(value.guest_attributes.end(),{0,0,0,0,0,0,0,0,0x38,0,0x38,0,0,0,0,0});
    }
    for(std::uint32_t row=0;row<4;++row)for(std::uint32_t column=0;column<4;++column)
        value.vertex_constants[224+row][column]=std::bit_cast<std::uint32_t>(row==column?1.f:0.f);
    if(textured){value.attribute_fetch=94;value.attribute_stride=16;value.alpha_reference_bits=std::bit_cast<std::uint32_t>(.5f);
        value.texture.width=2;value.texture.height=2;value.texture.row_bytes=8;value.texture.rgba.resize(16,255);}
    return value;
}
SceneAtmosphereCapture atmosphere_capture() {
    SceneAtmosphereCapture value;value.frame=43;value.order=140;value.vertex_shader_hash=0xBAFD836703B3EE5Aull;value.pixel_shader_hash=0xB1D8A40AFFC1CE16ull;
    value.primitive=6;value.index_element_size=2;value.vertex_fetch=95;value.viewport={0,0,1040,584,0,1};
    value.color_mask=15;value.depth_control=0x700736;value.color_control=0x8700000c;value.blend_control=0x07060706;
    for(std::uint32_t index=0;index<8;++index)
        value.vertex_constants[index]=constant_bits({std::array<float,8>{3,5,7,11,13,17,19,23}[index],0.f,0.f,0.f});
    value.vertex_constants[155]=constant_bits({2.f,2.f,0.f,0.f});
    value.vertex_constants[253]=constant_bits({.5f,-.5f,0.f,8.f});
    value.vertex_constants[254]=constant_bits({.1f,.2f,.3f,.4f});
    value.vertex_constants[255]=constant_bits({.25f,0.f,0.f,0.f});
    value.guest_indices={0,0,0,1,0,2,0,3};
    for(const auto& vertex:std::array<std::array<float,3>,4>{{{{-.5f,-.5f,.5f}},{{.5f,-.5f,.5f}},{{-.5f,.5f,.5f}},{{.5f,.5f,.5f}}}}) {
        for(float word:vertex)put_be(value.guest_vertices,word);value.guest_vertices.insert(value.guest_vertices.end(),12,0);
        auto* color=value.guest_vertices.data()+value.guest_vertices.size()-4;color[0]=10;color[1]=20;color[2]=30;color[3]=40;
        value.guest_vertices.insert(value.guest_vertices.end(),{0x38,0,0x38,0,0x38,0,0x38,0});value.guest_vertices.insert(value.guest_vertices.end(),8,0);
    }
    for(std::uint32_t row=0;row<4;++row)for(std::uint32_t column=0;column<4;++column)
        value.vertex_constants[224+row][column]=std::bit_cast<std::uint32_t>(row==column?1.f:0.f);
    for(auto& texture:value.textures){texture.width=2;texture.height=2;texture.row_bytes=8;texture.rgba.resize(16,127);}
    return value;
}
SceneMaterialCapture material_capture() {
    SceneMaterialCapture value;value.frame=44;value.order=102;value.vertex_shader_hash=0xA6C61FE21ED264EEull;value.pixel_shader_hash=0x737360EDE3DFF6C4ull;
    value.primitive=6;value.index_element_size=2;value.attribute_fetch=94;value.position_fetch=95;value.attribute_stride=16;value.viewport={0,0,1040,584,0,1};
    value.color_mask=15;value.depth_control=0x700736;value.color_control=0x87000000;value.mode_control=4;value.blend_control=0x00010001;
    value.guest_indices={0,0,0,1,0,2,0,3};
    for(const auto& vertex:std::array<std::array<float,3>,4>{{{{-.5f,-.5f,.5f}},{{.5f,-.5f,.5f}},{{-.5f,.5f,.5f}},{{.5f,.5f,.5f}}}}) {
        for(float word:vertex)put_be(value.guest_positions,word);value.guest_positions.insert(value.guest_positions.end(),12,0);
        value.guest_attributes.insert(value.guest_attributes.end(),{0,0,0,0,0x38,0,0x38,0,0x38,0,0x38,0,0x38,0,0x38,0});
    }
    for(std::size_t vertex=0;vertex<4;++vertex) {
        auto* packed=value.guest_positions.data()+vertex*24+12;
        std::vector<std::uint8_t> vectors;
        put_be(vectors,packed_10_11_11(1,-2,3));put_be(vectors,packed_10_11_11(-4,5,-6));put_be(vectors,packed_10_11_11(7,-8,9));
        std::copy(vectors.begin(),vectors.end(),packed);
    }
    for(const auto base:{144u,148u,220u,224u})for(std::uint32_t row=0;row<4;++row)for(std::uint32_t column=0;column<4;++column)
        value.vertex_constants[base+row][column]=std::bit_cast<std::uint32_t>(row==column?1.f:0.f);
    for(std::uint32_t row=0;row<3;++row)for(std::uint32_t column=0;column<3;++column)
        value.vertex_constants[216+row][column]=std::bit_cast<std::uint32_t>(row==column?1.f:0.f);
    for(std::uint32_t i=0;i<4;++i){TexturePacket texture;texture.width=texture.height=4;texture.format=i?TexturePacket::Format::bc1_rgba:TexturePacket::Format::bc5_unorm;
        texture.row_bytes=i?8:16;texture.rgba.resize(texture.row_bytes,127);value.textures.push_back(std::move(texture));}
    return value;
}
SceneEnvironmentCapture interleaved_capture(std::uint64_t vs,std::uint64_t ps,std::size_t texture_count) {
    SceneEnvironmentCapture value;value.frame=44;value.order=130;
    value.vertex_shader_hash=vs;value.pixel_shader_hash=ps;value.primitive=6;
    if((vs==0xF11494320624E15Cull && ps==0xC81B64DF30BCF07Dull) ||
       (vs==0xF660E2C6F8C25B8Cull && ps==0x633E98AB4B7DC314ull) ||
       (vs==0x0C9C861F0B07F49Bull && (ps==0x31D59E40C95A7A55ull || ps==0xB6CE960981B58CC2ull || ps==0xDD13F86BD7D13E4Cull)) ||
       (vs==0xACF273A52EE8AC9Aull && ps==0x103EE3B9F99A45FEull) ||
       (vs==0xEF0E19B166E9EA75ull && ps==0xAA31CCA7AFF6A6C5ull) ||
       (vs==0x117ED964325D72C4ull && ps==0x289AC59C92E69231ull) ||
       (vs==0x8066E5BA7C82AB10ull && ps==0x6F1D519B2934E7E7ull) ||
       (vs==0x24A752FF1236C93Eull && (ps==0x3BE16D6DAB38EC59ull || ps==0xC3C0321FEDC0B225ull || ps==0x883D66ED23BD21ECull)))
        value.raster_control=0x218000;
    value.index_element_size=2;value.vertex_fetch=95;value.viewport={0,0,1040,584,0,1};
    value.color_mask=15;value.depth_control=0x700736;value.guest_indices={0,0,0,1,0,2};
    const bool environment=vs==0x0C9C861F0B07F49Bull;
    const bool compact=vs==0x5271E66C354355CEull||vs==0xC269FEE5D056F6EDull;
    const bool compact_reflection=vs==0x5271E66C354355CEull;
    if(compact)value.primitive=4;
    const bool flat=vs==0xEF0E19B166E9EA75ull||vs==0x65D8783091AD4366ull||vs==0x73FCB3D9A8812F27ull||vs==0x5EF7D3976A2B9F53ull||vs==0x8ACF7AAA9CA51833ull;
    const bool acf=vs==0xACF273A52EE8AC9Aull||vs==0xF660E2C6F8C25B8Cull;
    const auto stride=environment?48:vs==0xCF63C4DAC689BAE8ull?32:compact?24:gameplay_lit_vertex_stride(vs);
    const std::uint16_t uv[]{0x3c00,0x4000,0x4200,0x4400,0x4500,0x4600,0x4700,
                             0x4800,0x4880,0x4900,0x4980,0x4a00,0x4a80,0x4b00};
    for(const auto& p:std::array<std::array<float,3>,3>{{{{-.5f,-.5f,.5f}},{{.5f,-.5f,.5f}},{{-.5f,.5f,.5f}}}}) {
        const auto start=value.guest_vertices.size();for(float x:p)put_be(value.guest_vertices,x);
        if(compact) {
            value.guest_vertices.insert(value.guest_vertices.end(),{0x20,0x40,0x60,0x80});
            put_be(value.guest_vertices,.25f);put_be(value.guest_vertices,.75f);
            continue;
        }
        put_be(value.guest_vertices,packed_10_11_11(0,0,511));
        if(!flat&&!environment)put_be(value.guest_vertices,packed_10_11_11(1023,0,0));
        if(acf||vs==0x24A752FF1236C93Eull||vs==0xA67094102B3B810Aull||vs==0x1B0C072A3A86CE60ull||vs==0xEEB60DC788FC7901ull||vs==0x7490944DBC3D4B62ull||vs==0xF11494320624E15Cull)
            put_be(value.guest_vertices,packed_10_11_11(0,1023,0));
        value.guest_vertices.insert(value.guest_vertices.end(),{0x80,0x20,0x40,0x60});
        for(std::size_t i=0;value.guest_vertices.size()<start+stride;++i)
            value.guest_vertices.insert(value.guest_vertices.end(),{std::uint8_t(uv[i]>>8),std::uint8_t(uv[i])});
    }
    value.vertex_constants[216]=constant_bits({2,1,0,0});
    value.vertex_constants[217]=constant_bits({0,3,1,0});
    value.vertex_constants[218]=constant_bits({1,0,4,0});
    value.vertex_constants[219]=constant_bits({5,7,11,1});
    if(compact_reflection)for(unsigned i=0;i<4;++i)value.vertex_constants[216+i]=constant_bits({i==0?1.f:0.f,i==1?1.f:0.f,i==2?1.f:0.f,i==3?1.f:0.f});
    for(unsigned i=0;i<4;++i)value.vertex_constants[224+i][i]=std::bit_cast<std::uint32_t>(1.f);
    TexturePacket texture;texture.width=texture.height=1;texture.row_bytes=4;texture.rgba={255,255,255,255};
    value.textures.assign(texture_count,texture);
    if(((vs==0x24A752FF1236C93Eull && ps!=0x2743EB1A2CE6DBD9ull &&
         ps!=0x318B598C9CCBAA80ull && ps!=0x7B9070D31E2EA9D3ull &&
         ps!=0x4F433AAB7C9B297Dull) ||
        (vs==0xE12F4482848FA2F0ull && ps==0x4485E858BBC173A8ull)) && texture_count>3) {
        value.textures[3].dimension=TexturePacket::Dimension::cube;
        value.textures[3].rgba.resize(24,255);
    }
    if(vs==0xCF63C4DAC689BAE8ull) {
        value.textures[0].format=value.textures[1].format=TexturePacket::Format::bc5_unorm;
        value.textures[0].row_bytes=value.textures[1].row_bytes=16;
        value.textures[0].rgba.resize(16);value.textures[1].rgba.resize(16);
        value.textures[2].format=TexturePacket::Format::bc1_rgba;value.textures[2].row_bytes=8;value.textures[2].rgba.resize(8);
        value.textures[3].dimension=TexturePacket::Dimension::cube;value.textures[3].rgba.resize(24,255);
    }
    if(compact_reflection) {
        value.textures[1].format=TexturePacket::Format::bc5_unorm;value.textures[1].row_bytes=16;value.textures[1].rgba.resize(16);
        value.textures[2].dimension=TexturePacket::Dimension::cube;value.textures[2].rgba.resize(24,255);
    }
    return value;
}
}
int main(int argc, char** argv) {
    if(argc < 2) {
        std::cerr << "usage: native_scene_color_capture_adapter <artifact directory of .spv>\n";
        return 2;
    }
    artifact_directory = argv[1];
    int failures=0;unsigned shape_color_offset_cases=0;
    const auto path=std::filesystem::temp_directory_path()/
        ("thp8-scene-color-adapter-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Cleanup {std::filesystem::path path;~Cleanup(){std::filesystem::remove(path);}} cleanup{path};
    const auto check_extended_uv=[&](SceneEnvironmentCapture c,size_t guest_offset,size_t native_offset) {
        c.guest_vertices[guest_offset]=0x7e;c.guest_vertices[guest_offset+1]=0;
        const auto packet=adapt_environment(c);
        float value=0;std::memcpy(&value,packet.vertices.data()+native_offset,4);
        if(value!=98304.f){++failures;std::cerr<<"Xenos extended UV offset="<<native_offset<<'\n';}
    };
    try {
        auto c=interleaved_capture(0xC269FEE5D056F6EDull,0x9567C79307ACC6F5ull,1);
        const auto p=adapt_environment(c);
        std::array<float,2> uv{};std::uint32_t color=0;
        std::memcpy(&color,p.vertices.data()+16,sizeof(color));
        std::memcpy(uv.data(),p.vertices.data()+20,sizeof(uv));
        if(p.stride!=148||p.textures.size()!=1||color!=0x20806040u||uv!=std::array<float,2>{.25f,.75f})++failures;
        c.textures[0].dimension=TexturePacket::Dimension::cube;c.textures[0].rgba.resize(24);
        try{adapt_environment(c);std::cerr<<"no refusal at line "<<__LINE__<<"\n";++failures;}catch(const Error&){}
    } catch(const std::exception& error){std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto c=interleaved_capture(0x5271E66C354355CEull,0x63A4C3C42DD46336ull,3);
        const auto p=adapt_environment(c);
        std::array<float,2> uv{};std::array<float,4> world{};
        std::memcpy(uv.data(),p.vertices.data()+20,sizeof(uv));
        std::memcpy(world.data(),p.vertices.data()+84,sizeof(world));
        if(p.stride!=148||p.textures.size()!=3||p.textures[2].dimension!=TexturePacket::Dimension::cube||
           uv!=std::array<float,2>{.25f,.75f}||world!=std::array<float,4>{-.5f,-.5f,.5f,1.f})++failures;
        c.textures[2].dimension=TexturePacket::Dimension::image_2d;c.textures[2].rgba.resize(4);
        try{adapt_environment(c);std::cerr<<"no refusal at line "<<__LINE__<<"\n";++failures;}catch(const Error&){}
    } catch(const std::exception& error){std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto c=interleaved_capture(0xCF63C4DAC689BAE8ull,0x1E237FE2F03436E4ull,4);
        c.color_control=0x8700000c;c.alpha_reference_bits=std::bit_cast<uint32_t>(.25f);
        const auto p=adapt_environment(c);
        std::array<float,4> uv{},source_o1{};
        std::memcpy(uv.data(),p.vertices.data()+20,sizeof(uv));
        std::memcpy(source_o1.data(),p.vertices.data()+84,sizeof(source_o1));
        if(p.stride!=148 || p.textures.size()!=4 || p.textures[3].dimension!=TexturePacket::Dimension::cube ||
           uv!=std::array<float,4>{1,2,3,4} || source_o1!=std::array<float,4>{-.5f,-.5f,.5f,1.f} ||
           !p.alpha_test || p.alpha_compare!=DrawPacket::Compare::greater || p.alpha_reference!=.25f)++failures;
        auto invalid=c;invalid.textures[3].dimension=TexturePacket::Dimension::image_2d;invalid.textures[3].rgba.resize(4);
        try{adapt_environment(invalid);std::cerr<<"no refusal at line "<<__LINE__<<"\n";++failures;}catch(const Error&){}
    } catch(const std::exception& error){std::cerr<<error.what()<<'\n';++failures;}
    for(const auto ps:{0xC3C0321FEDC0B225ull,0xEFA6F49617EB0165ull,
                       0x3BE16D6DAB38EC59ull,0x883D66ED23BD21ECull})try {
        auto c=interleaved_capture(0x24A752FF1236C93Eull,ps,wide_material_texture_count(0x24A752FF1236C93Eull,ps));
        const auto p=adapt_environment(c);
        if(p.textures[3].dimension!=TexturePacket::Dimension::cube || p.textures[3].rgba.size()!=24)++failures;
        auto mismatched_fetch4=c;mismatched_fetch4.textures[4]=c.textures[3];
        {
            const auto null_packet=adapt_environment(mismatched_fetch4);
            if(null_packet.textures[3].dimension!=TexturePacket::Dimension::cube ||
               null_packet.textures[4].dimension!=TexturePacket::Dimension::image_2d ||
               null_packet.textures[4].width!=1 || null_packet.textures[4].height!=1 ||
               null_packet.textures[4].rgba!=std::vector<uint8_t>{0,0,0,0})++failures;
        }
        c.textures[3].dimension=TexturePacket::Dimension::image_2d;c.textures[3].rgba.resize(4);
        {
            const auto null_packet=adapt_environment(c);
            if(null_packet.textures[3].dimension!=TexturePacket::Dimension::cube ||
               null_packet.textures[3].width!=1 || null_packet.textures[3].height!=1 ||
               null_packet.textures[3].rgba!=std::vector<uint8_t>(24,0))++failures;
        }
        // Slot 0 given a cube where the fragment declares 2D is repaired like any other
        // mismatch. Losing a texture is a different check and is still refused.
        c.textures=p.textures;
        expect_dimension_repair(c,0,failures);
        c.textures=p.textures;c.textures.pop_back();
        try{adapt_environment(c);std::cerr<<"a missing texture was accepted\n";++failures;}catch(const Error&){}
    } catch(const std::exception& e){std::cerr<<e.what()<<'\n';++failures;}
    try {
        constexpr auto vs=0x7201670929BE650Bull,ps=0xEE8699C6656551C5ull;
        auto c=interleaved_capture(vs,ps,4);
        c.vertex_constants[156]=constant_bits({1.f,2.f,3.f,0.f});
        c.vertex_constants[157]=constant_bits({4.f,5.f,6.f,0.f});
        c.vertex_constants[158]=constant_bits({7.f,8.f,9.f,0.f});
        c.vertex_constants[159]=constant_bits({10.f,11.f,12.f,1.f});
        const auto p=adapt_environment(c);
        if(gameplay_lit_vertex_stride(vs)!=36 || wide_material_source_texture_mask(vs,ps)!=0x2007u ||
           p.stride!=148 || p.textures.size()!=4 || p.vertices.empty() ||
           p.vertex_shader.source_hash!=vs || p.pixel_shader.source_hash!=ps)++failures;
        for(size_t at=0;at<p.vertices.size();at+=p.stride) {
            float wx=0,wy=0,wz=0,projected[3]{};
            std::memcpy(&wx,p.vertices.data()+at+96,4);
            std::memcpy(&wy,p.vertices.data()+at+112,4);
            std::memcpy(&wz,p.vertices.data()+at+128,4);
            std::memcpy(projected,p.vertices.data()+at+132,sizeof(projected));
            for(size_t component=0;component<3;++component)if(std::abs(projected[component]-
                (wx*(1.f+component)-wz*(4.f+component)+wy*(7.f+component)+(10.f+component)))>1e-4f)
                ++failures;
        }
        expect_dimension_repair(c,3,failures);
        auto invalid=c;invalid.guest_vertices.pop_back();
        try{adapt_environment(invalid);std::cerr<<"no refusal at line "<<__LINE__<<"\n";++failures;}catch(const Error&){}
    } catch(const std::exception& e){std::cerr<<"7201/EE86: "<<e.what()<<'\n';++failures;}
    try {
        auto c=interleaved_capture(0xA67094102B3B810Aull,0xD730066814D6E6F3ull,9);
        for(unsigned slot=0;slot<9;++slot)
            expect_dimension_repair(c,slot,failures);
        c.textures.pop_back();
        try{adapt_environment(c);std::cerr<<"no refusal at line "<<__LINE__<<"\n";++failures;}catch(const Error&){}
        if(wide_material_texture_count(0xA67094102B3B810Aull,0x2743EB1A2CE6DBD9ull) ||
           wide_material_texture_count(0x24A752FF1236C93Eull,0xD730066814D6E6F3ull))++failures;
    } catch(const std::exception& e){std::cerr<<e.what()<<'\n';++failures;}
    try {
        auto c=interleaved_capture(0x24A752FF1236C93Eull,0xEC224AEFF735B6D8ull,3);
        c.color_mask=0;c.color_control=0x8700000c;c.alpha_reference_bits=std::bit_cast<uint32_t>(.25f);
        const auto p=adapt_environment(c);
        if(p.samples!=1 || p.textures.size()!=3 || p.color_write_mask!=0 || !p.depth_test || !p.depth_write ||
           !p.alpha_test || p.alpha_compare!=DrawPacket::Compare::greater || p.alpha_reference!=.25f ||
           p.initial_depth.size()!=std::size_t(p.width)*p.height)++failures;
        c.textures.pop_back();try{adapt_environment(c);std::cerr<<"no refusal at line "<<__LINE__<<"\n";++failures;}catch(const Error&){}
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto c=interleaved_capture(0x24A752FF1236C93Eull,0x2743EB1A2CE6DBD9ull,11);
        const auto p=adapt_environment(c);
        std::array<float,12> uv{};std::memcpy(uv.data(),p.vertices.data()+20,sizeof(uv));
        std::array<float,3> tangent{};std::memcpy(tangent.data(),p.vertices.data()+68,sizeof(tangent));
        std::array<float,3> binormal{};std::memcpy(binormal.data(),p.vertices.data()+132,sizeof(binormal));
        // Transform maps the second tangent to (0,3,1), while the normal is
        // (1,0,4). Their normalized cross product is (-12,-1,3)/sqrt(154).
        if(p.stride!=148 || p.textures.size()!=11 || uv!=std::array<float,12>{1,2,3,4,5,6,7,8,9,10,11,12} ||
           tangent!=std::array<float,3>{0,3,1})++failures;
        for(unsigned k=0;k<3;++k)if(std::abs(binormal[k]-std::array<float,3>{-12,-1,3}[k]/std::sqrt(154.f))>1e-6f)++failures;
        c.textures.pop_back();try{adapt_environment(c);std::cerr<<"no refusal at line "<<__LINE__<<"\n";++failures;}catch(const Error&){}
        c.textures.push_back(p.textures.back());c.pixel_shader_hash=0xC3C0321FEDC0B225ull;
        try{adapt_environment(c);std::cerr<<"no refusal at line "<<__LINE__<<"\n";++failures;}catch(const Error&){}
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto c=interleaved_capture(0x24A752FF1236C93Eull,0x318B598C9CCBAA80ull,11);
        const auto packet=adapt_environment(c);
        if(wide_material_texture_count(c.vertex_shader_hash,c.pixel_shader_hash)!=11 ||
           wide_material_source_texture_mask(c.vertex_shader_hash,c.pixel_shader_hash)!=0x7ffu ||
           packet.stride!=148 || packet.textures.size()!=11 ||
           packet.textures[3].dimension!=TexturePacket::Dimension::image_2d)++failures;
        expect_dimension_repair(c,3,failures);
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    for(const auto& family:std::array{
            std::array<uint64_t,2>{0x7B9070D31E2EA9D3ull,10},
            std::array<uint64_t,2>{0x4F433AAB7C9B297Dull,6}}) {
        try {
            auto c=interleaved_capture(0x24A752FF1236C93Eull,family[0],size_t(family[1]));
            const auto packet=adapt_environment(c);
            if(wide_material_texture_count(c.vertex_shader_hash,c.pixel_shader_hash)!=family[1] ||
               packet.textures.size()!=family[1] || packet.stride!=148 ||
               packet.textures[3].dimension!=TexturePacket::Dimension::image_2d)++failures;
            expect_dimension_repair(c,3,failures);
        } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    }
    try {
        auto c=capture();c.vertex_shader_hash=0x0F30F0B79B26A1D5ull;c.pixel_shader_hash=0x2083547B9A88B49Cull;
        std::vector<uint8_t> wide;
        for(size_t i=0;i<c.guest_vertices.size();i+=20){wide.insert(wide.end(),c.guest_vertices.begin()+i,c.guest_vertices.begin()+i+20);wide.insert(wide.end(),8,0x7e);}
        c.guest_vertices=std::move(wide);
        try{adapt_scene_color_capture(c,shader(),shader());++failures;}catch(const Error&){}
        for(float red:{-.25f,.25f,2.f}) {
            c.pixel_constant255=constant_bits({red,17,19,23});
            const auto packet=adapt_scene_color_capture(c,shader(),shader());
            for(size_t i=0;i<packet.vertices.size();i+=28) {
                std::array<float,7> v;std::memcpy(v.data(),packet.vertices.data()+i,28);
                if(v[3]!=red || v[4]!=0 || v[5]!=1 || v[6]!=1)++failures;
            }
        }
        const auto copy=adapt_scene_color_capture(c,shader(),shader());c.blend_control=0x07060706;
        const auto blended=adapt_scene_color_capture(c,shader(),shader());
        if(blended.blend || blended.vertices!=copy.vertices || blended.indices!=copy.indices)++failures;
        c.blend_control=0x07060701;try{adapt_scene_color_capture(c,shader(),shader());++failures;}catch(const Error&){}
        c.blend_control=0x07060706;
        c.color_control=0x8700000c;
        for(float reference:{0.f,.25f,1.f}) {
            c.alpha_reference_bits=std::bit_cast<uint32_t>(reference);
            const auto alpha=adapt_scene_color_capture(c,shader(),shader());
            if(!alpha.alpha_test || alpha.alpha_compare!=DrawPacket::Compare::greater || alpha.alpha_reference!=reference ||
               alpha.vertices!=copy.vertices || alpha.indices!=copy.indices || !alpha.depth_write)++failures;
        }
        c.alpha_reference_bits=0x7fc00000;try{adapt_scene_color_capture(c,shader(),shader());++failures;}catch(const Error&){}
        c.alpha_reference_bits=0;c.color_control=0x8700000d;try{adapt_scene_color_capture(c,shader(),shader());++failures;}catch(const Error&){}
        c.color_control=0x87000004;
        c.vertex_shader_hash^=1;try{adapt_scene_color_capture(c,shader(),shader());++failures;}catch(const Error&){}
    } catch(const std::exception& error){std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto packet=adapt_scene_color_capture(capture(),shader(),shader());
        for(const auto depth:{0x708736u,0x708536u}) {
            auto inert=capture();inert.depth_control=depth;
            const auto same=adapt_scene_color_capture(inert,shader(),shader());
            if(same.vertices!=packet.vertices || same.indices!=packet.indices ||
               same.depth_test!=packet.depth_test || same.depth_write!=packet.depth_write ||
               same.depth_compare!=packet.depth_compare)++failures;
            inert.depth_control|=1;
            try{adapt_scene_color_capture(inert,shader(),shader());++failures;}catch(const Error&){}
        }
        auto different_depth=capture();different_depth.depth_control^=0x10;
        try{adapt_scene_color_capture(different_depth,shader(),shader());++failures;}catch(const Error&){}
        auto owned=capture();TitleShaderResources resources;TitleVertexFetch declaration;
        declaration.fetch=95;declaration.stride_words=5;declaration.format=57;
        declaration.is_signed=true;declaration.swizzle={0,1,2,7};resources.fetches.push_back(declaration);
        owned.native_positions=prepare_title_scene_positions(resources,owned.guest_vertices,2);
        std::fill(owned.guest_vertices.begin(),owned.guest_vertices.end(),0);
        auto prepared=adapt_scene_color_capture(owned,shader(),shader());
        if(prepared.vertices!=packet.vertices || prepared.indices!=packet.indices)++failures;
        if(packet.frame_id!=41 || packet.draw_id!=100 || packet.width!=1040 || packet.height!=584 ||
           packet.indices.size()!=6 || packet.vertices.size()!=6*28) ++failures;
        save_scene_color_capture(packet,path);auto roundtrip=load_draw_capture(path);
        if(roundtrip.vertices!=packet.vertices || roundtrip.indices!=packet.indices ||
           roundtrip.vertex_shader.spirv!=packet.vertex_shader.spirv || roundtrip.pixel_shader.spirv!=packet.pixel_shader.spirv)
            ++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto fog=sky_capture();fog.native_depth=true;fog.texture={};
        fog.vertex_shader_hash=0xD29F793A3627368Full;fog.pixel_shader_hash=0x871053C761F556B8ull;
        fog.vertex_constants[227][3]=std::bit_cast<uint32_t>(2.f);
        fog.pixel_constants[0][0]=std::bit_cast<uint32_t>(.4f);
        fog.pixel_constants[0][1]=0x7fc00001; // Unconsumed bits must stay owned, not constrain admission.
        fog.pixel_constants[152][2]=3240099425u;fog.pixel_constants[152][3]=1092616190u;
        fog.pixel_constants[153][1]=std::bit_cast<uint32_t>(221.f);
        auto packet=adapt_scene_sky_capture(fog,shader(),shader());
        if(packet.abi!=DrawPacket::Abi::scene_fog_v1 || !packet.textures.empty() || packet.indices.size()!=6 ||
           packet.vertices.size()!=6*48 || packet.pixel_constants.size()!=4 ||
           packet.pixel_constants[0]!=fog.pixel_constants[0] || packet.pixel_constants[1]!=fog.pixel_constants[152] ||
           packet.pixel_constants[2]!=fog.pixel_constants[153] || packet.pixel_constants[3]!=fog.pixel_constants[255])++failures;
        float x,y,w;std::memcpy(&x,packet.vertices.data(),4);std::memcpy(&y,packet.vertices.data()+4,4);
        std::memcpy(&w,packet.vertices.data()+12,4);
        if(w!=2.f || std::abs(x-(-1.f+2.f/1040.f))>1e-7f || std::abs(y-(-1.f-2.f/584.f))>1e-7f)++failures;
        // D29F's Mie phase denominator is 1 + g^2 - 2g*cos(theta).
        // Pin it independently because replacing g^2 with 2g made the native
        // sky substantially darker while still producing plausible values.
        {
            const float inverse_radius=1.f/std::sqrt(3.f);
            const float incidence=(1.f*.3535535f+1.f*-.7071068f+-1.f*-.6123724f)*inverse_radius;
            const float g=1.03f;
            const float phase=(1.f-g)*(1.f-g)/std::pow(std::abs(1.f+g*g-2.f*g*incidence),1.5f);
            const float total=.086f+.808f;
            const float extinction=1.f-std::exp2(-total*1.4426950216f);
            const float scatter=(70.f*.05968315f*.086f*(incidence*incidence+1.f)+
                                 1.f*.079577535f*.808f*phase)/total;
            const float expected=scatter*extinction;
            float actual;std::memcpy(&actual,packet.vertices.data()+16,4);
            if(std::abs(actual-expected)>2e-5f)++failures;
            // Instructions 29--31 compose to ordinary RGBA order even though
            // each individual instruction permutes Y and W.
            const float total_y=.145f+.380f;
            const float extinction_y=1.f-std::exp2(-(.145f+.380f)*1.4426950216f);
            const float scatter_y=(70.f*.05968315f*.145f*(incidence*incidence+1.f)+
                                   1.f*.079577535f*.380f*phase)/total_y;
            const float expected_y=scatter_y*.827f*extinction_y;
            std::memcpy(&actual,packet.vertices.data()+20,4);
            if(std::abs(actual-expected_y)>2e-5f)++failures;
        }
        fog.pixel_constants[153][1]=std::bit_cast<uint32_t>(220.f);
        auto next=adapt_scene_sky_capture(fog,shader(),shader());
        if(next.pixel_constants==packet.pixel_constants)++failures;
        for(auto invalid:{0u,0x7fc00000u,0xbf800000u}) {
            fog.pixel_constants[153][1]=invalid;
            try{adapt_scene_sky_capture(fog,shader(),shader());++failures;}catch(const Error&){}
        }
    } catch(const std::exception& error){std::cerr<<"native fog: "<<error.what()<<'\n';++failures;}
    auto bad=capture();bad.guest_indices[1]=9;
    try {adapt_scene_color_capture(std::move(bad),shader(),shader());++failures;} catch(const Error&) {}
    try {
        auto packet=adapt_scene_sky_capture(sky_capture(),shader(),shader());
        if(packet.frame_id!=41 || packet.draw_id!=142 || packet.indices.size()!=6 || packet.textures.size()!=1 ||
           !packet.blend || !packet.alpha_test || packet.color_blend.source!=DrawPacket::BlendFactor::source_alpha) ++failures;
        save_scene_sky_capture(packet,path);auto roundtrip=load_draw_capture(path);
        if(roundtrip.vertices!=packet.vertices || roundtrip.indices!=packet.indices || roundtrip.textures[0].rgba!=packet.textures[0].rgba ||
           roundtrip.color_blend.source!=packet.color_blend.source || roundtrip.alpha_compare!=packet.alpha_compare) ++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto depth_sky=sky_capture();
        depth_sky.pixel_shader_hash=0x871053C761F556B8ull;
        depth_sky.texture.format=TexturePacket::Format::r32_float;
        auto packet=adapt_scene_sky_capture(std::move(depth_sky),shader(),shader());
        if(packet.color_write_mask!=15 || packet.stride!=48 || packet.vertices.size()!=6*48) ++failures;
        save_scene_sky_capture(packet,path);auto roundtrip=load_draw_capture(path);
        if(roundtrip.stride!=48 || roundtrip.vertices!=packet.vertices) ++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto packet=adapt_scene_textured_capture(textured_capture(),shader(),shader());
        if(!packet || packet->draw_id!=101 || packet->indices.size()!=6 || packet->textures.size()!=1) ++failures;
        else {save_scene_textured_capture(*packet,path);auto roundtrip=load_draw_capture(path);
            if(roundtrip.vertices!=packet->vertices||roundtrip.indices!=packet->indices||roundtrip.textures[0].rgba!=packet->textures[0].rgba)++failures;}
        if(adapt_scene_textured_capture(textured_capture(4.f),shader(),shader())) ++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto world=textured_capture();world.vertex_shader_hash=0xDE49B6743186CEB8ull;world.pixel_shader_hash=0x15941A9C1062510Full;
        world.pixel_color=constant_bits({.75f,.5f,1.25f,1.f});world.vertex_constants[0]=constant_bits({0.f,0.f,0.f,0.f});
        world.vertex_constants[227][3]=std::bit_cast<uint32_t>(3.f);
        world.scissor=std::array<int32_t,4>{16,8,1000,550};world.blend_control=0x00010001;
        world.alpha_reference_bits=0x3f2fafb0; // Actual V1015 threshold, distinct from zero.
        world.guest_vertices[16]=128;world.guest_vertices[17]=17;world.guest_vertices[18]=31;world.guest_vertices[19]=63;
        auto packet=adapt_scene_world_textured_capture(world,shader(),shader());
        for(const auto depth:{0x708736u,0x708536u}) {
            auto inert=world;inert.depth_control=depth;
            const auto same=adapt_scene_world_textured_capture(inert,shader(),shader());
            if(!same || !packet || same->vertices!=packet->vertices || same->indices!=packet->indices ||
               same->depth_test!=packet->depth_test || same->depth_write!=packet->depth_write ||
               same->depth_compare!=packet->depth_compare)++failures;
            inert.depth_control|=1;
            try{adapt_scene_world_textured_capture(inert,shader(),shader());++failures;}catch(const Error&){}
        }
        auto read_only=world;
        for(const auto depth:{0x708732u,0x700732u}) {
            read_only.depth_control=depth;
            const auto no_depth_write=adapt_scene_world_textured_capture(read_only,shader(),shader());
            if(!packet || !no_depth_write || no_depth_write->vertices!=packet->vertices ||
               no_depth_write->indices!=packet->indices || !no_depth_write->depth_test ||
               no_depth_write->depth_write || no_depth_write->depth_compare!=packet->depth_compare)++failures;
        }
        read_only.depth_control=0x708532u;
        try{adapt_scene_world_textured_capture(read_only,shader(),shader());++failures;}catch(const Error&){}
        read_only.depth_control=0x708733u;
        try{adapt_scene_world_textured_capture(read_only,shader(),shader());++failures;}catch(const Error&){}
        auto different_depth=world;different_depth.depth_control^=0x10;
        try{adapt_scene_world_textured_capture(different_depth,shader(),shader());++failures;}catch(const Error&){}
        auto shifted_world=world;shifted_world.ndc_offset={1.f/1040.f,1.f/584.f,0.f};
        const auto shifted=adapt_scene_world_textured_capture(shifted_world,shader(),shader());
        if(!packet || !shifted)++failures;
        else {
            std::array<float,4> a{},b{};
            std::memcpy(a.data(),packet->vertices.data(),sizeof(a));
            std::memcpy(b.data(),shifted->vertices.data(),sizeof(b));
            if(std::abs(b[0]-(a[0]+a[3]/1040.f))>1e-6f ||
               std::abs(b[1]-(a[1]-a[3]/584.f))>1e-6f ||
               b[2]!=a[2] || b[3]!=a[3] || shifted->indices!=packet->indices)++failures;
        }
        auto owned=world;TitleShaderResources layout;TitleVertexFetch d;
        d.fetch=95;d.stride_words=6;d.format=57;d.is_signed=true;d.swizzle={0,1,2,7};layout.fetches.push_back(d);
        owned.native_positions=prepare_title_scene_positions(layout,owned.guest_vertices,2);
        d.offset_words=4;d.format=6;d.is_signed=false;d.is_normalized=true;layout.fetches.push_back(d);
        d.offset_words=5;d.format=31;d.is_signed=true;d.is_normalized=false;layout.fetches.push_back(d);
        owned.native_attributes=prepare_title_scene_attributes(layout,{std::span<const uint8_t>{},owned.guest_vertices},{0,2});
        std::fill(owned.guest_vertices.begin(),owned.guest_vertices.end(),0);
        const auto decoded=adapt_scene_world_textured_capture(owned,shader(),shader());
        if(!packet || !decoded || decoded->vertices!=packet->vertices || decoded->indices!=packet->indices)++failures;
        auto little=world;
        little.guest_indices={0,0,1,0,2,0,3,0};
        little.native_indices=prepare_title_scene_indices(little.guest_indices,6,2,0,99,0,0,0,3);
        const auto little_packet=adapt_scene_world_textured_capture(little,shader(),shader());
        if(!packet || !little_packet || little_packet->indices!=packet->indices || little_packet->vertices!=packet->vertices)++failures;
        little.guest_indices={0,0,1,0,2,0,99,0,3,0,2,0,1,0};
        little.native_indices=prepare_title_scene_indices(little.guest_indices,6,2,0,99,1u<<21,0,0,3);
        const auto restarted=adapt_scene_world_textured_capture(little,shader(),shader());
        if(!restarted || restarted->indices!=std::vector<uint32_t>{0,1,2,3,2,1})++failures;
        little.guest_indices[0]=1;
        try {adapt_scene_world_textured_capture(little,shader(),shader());++failures;}catch(const Error&){}
        if(!packet || !is_world_textured_packet(*packet) || packet->vertices.size()!=4*28 ||
           packet->indices!=std::vector<uint32_t>{0,1,2,2,1,3} || packet->pixel_constants[0]!=*world.pixel_color ||
           packet->scissor!=*world.scissor || !packet->alpha_test ||
           std::bit_cast<uint32_t>(packet->alpha_reference)!=world.alpha_reference_bits ||
           packet->color_blend.source!=DrawPacket::BlendFactor::one || packet->color_blend.destination!=DrawPacket::BlendFactor::zero)++failures;
        if(packet) {
            float position[4];uint32_t color;std::memcpy(position,packet->vertices.data(),16);std::memcpy(&color,packet->vertices.data()+16,4);
            if(position[0]!=-.5f || position[1]!=-.5f || position[2]!=.5f || position[3]!=3.f || color!=0x803f1f11)++failures;
            try {save_scene_textured_capture(*packet,path);++failures;}catch(const Error&) {}
        }
        world.color_control=0x87000004;
        if(adapt_scene_world_textured_capture(world,shader(),shader())->alpha_test)++failures;
        world.pixel_color.reset();
        try {adapt_scene_world_textured_capture(world,shader(),shader());++failures;}catch(const Error&) {}
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    for(const bool textured:{false,true})for(const uint32_t samples:{1u,2u})try {
        auto input=depth_capture(textured);input.samples=samples;input.depth_bias_constant_factor=1200.f;
        auto packet=adapt_scene_depth_capture(input,shader(),shader());
        for(const auto depth:{0x708736u,0x708536u}) {
            auto inert=input;inert.depth_control=depth;
            const auto same=adapt_scene_depth_capture(inert,shader(),shader());
            if(same.vertices!=packet.vertices || same.indices!=packet.indices ||
               same.depth_test!=packet.depth_test || same.depth_write!=packet.depth_write ||
               same.depth_compare!=packet.depth_compare)++failures;
            inert.depth_control|=1;
            try{adapt_scene_depth_capture(inert,shader(),shader());++failures;}catch(const Error&){}
        }
        auto different_depth=input;different_depth.depth_control^=0x10;
        try{adapt_scene_depth_capture(different_depth,shader(),shader());++failures;}catch(const Error&){}
        if(packet.samples!=samples || packet.initial_depth.size()!=size_t(1024)*1024*samples || packet.initial_color.size()!=packet.initial_depth.size()*4 ||
           packet.depth_bias_constant_factor!=1200.f || packet.depth_bias_slope_factor!=0.f)++failures;
        input.samples=0;try{adapt_scene_depth_capture(input,shader(),shader());++failures;}catch(const Error&){}
        if(packet.indices.size()!=6||packet.stride!=(textured?20u:28u)||packet.textures.size()!=(textured?1u:0u))++failures;
        save_scene_depth_capture(packet,path);auto roundtrip=load_draw_capture(path);
        if(roundtrip.samples!=samples||roundtrip.abi!=packet.abi||roundtrip.vertices!=packet.vertices||roundtrip.indices!=packet.indices||roundtrip.alpha_reference!=packet.alpha_reference||
           roundtrip.depth_bias_constant_factor!=1200.f||roundtrip.depth_bias_slope_factor!=0.f)++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto input=depth_capture(false);input.samples=1;
        const auto baseline=adapt_scene_depth_capture(input,shader(),shader());
        std::vector<std::uint8_t> padded;
        for(std::size_t offset=0;offset<input.guest_positions.size();offset+=24) {
            padded.insert(padded.end(),input.guest_positions.begin()+offset,input.guest_positions.begin()+offset+24);
            padded.insert(padded.end(),12,0xa5);
        }
        input.guest_positions=std::move(padded);input.position_stride=36;
        input.vertex_shader_hash=0x42FB43A9CF72C756ull;input.pixel_shader_hash=0;
        input.depth_control=0x708536;
        const auto packet=adapt_scene_depth_capture(input,shader(),shader());
        if(packet.vertices!=baseline.vertices || packet.indices!=baseline.indices ||
           packet.vertex_shader.source_hash!=input.vertex_shader_hash || packet.pixel_shader.source_hash!=0)++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    for(const bool textured:{false,true})try {
        auto input=depth_capture(textured);input.samples=1;
        const auto unshifted=adapt_scene_depth_capture(input,shader(),shader());
        input.ndc_offset={1.f/1024.f,1.f/1024.f};
        const auto shifted=adapt_scene_depth_capture(input,shader(),shader());
        if(shifted.indices!=unshifted.indices||shifted.vertices.size()!=unshifted.vertices.size())++failures;
        for(size_t at=0;at<unshifted.vertices.size();at+=unshifted.stride) {
            std::array<float,3> before{},after{};
            std::memcpy(before.data(),unshifted.vertices.data()+at,12);
            std::memcpy(after.data(),shifted.vertices.data()+at,12);
            if(std::abs(after[0]-before[0]-1.f/1024.f)>1e-7f||
               std::abs(after[1]-before[1]+1.f/1024.f)>1e-7f||after[2]!=before[2])++failures;
        }
        input.ndc_offset={};
        input.raster_control=0x219800;
        if(adapt_scene_depth_capture(input,shader(),shader()).indices.size()!=6)++failures;
        input.raster_control=0x219806; // Clockwise front; cull positive-area back faces.
        if(adapt_scene_depth_capture(input,shader(),shader()).indices.size()!=3)++failures;
        input.vertex_constants[224][0]=std::bit_cast<uint32_t>(-1.f);
        if(adapt_scene_depth_capture(input,shader(),shader()).indices.size()!=6)++failures;
        input.raster_control=0x219802; // Counterclockwise front; cull negative-area back faces.
        if(adapt_scene_depth_capture(input,shader(),shader()).indices.size()!=3)++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        // A shape refusal names the pair it refused. Without it a run can only
        // report the reason, and attributing that reason to a shader needs a join
        // against the draw inventory - which is best-effort, and which already
        // produced a pair that could not have reached the branch that reported it.
        SceneEnvironmentCapture empty;
        empty.vertex_shader_hash=0x1234ABCDull;empty.pixel_shader_hash=0x5678EF01ull;
        bool threw=false;std::string what;
        try {(void)prepare_scene_environment_capture(std::move(empty),shader(),shader());}
        catch(const std::exception& error) {threw=true;what=error.what();}
        if(!threw)++failures;
        // Padded to sixteen digits. A hash whose leading digit is zero is one
        // character short otherwise, which reads as a different number and does not
        // match the registry by text - 0x05442FE55CB8DF37 printed as
        // 0x5442FE55CB8DF37 and cost a detour hunting a malformed row that was not
        // there.
        if(what.find("vertex=0x000000001234abcd")==std::string::npos)++failures;
        if(what.find("pixel=0x000000005678ef01")==std::string::npos)++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        // A fully clipped atmosphere polygon is a no-op, not a refusal. Its three
        // sibling families already had a reason for that case and it did not, so it
        // threw - which made the frame unprepared rather than admitting a draw the
        // audited clip removed entirely. 538 such draws in the sweep.
        //
        // What is checked here is the reason qualifying, which is the load-bearing
        // half: an unqualified reason is rejected by publication rather than
        // admitted, so adding one without this would change nothing. The adapter's
        // own nullopt path is not covered, because I could not make this fixture's
        // geometry clip - neither an ndc_offset (which multiplies w, and this
        // fixture's w appears to be zero) nor a huge ndc_scale removed it, and a
        // test I cannot explain is worse than a recorded gap. Reproducing it needs
        // a capture known to clip, and the recorded one is outschool.
        if(!qualified_title_scene_no_op(TitleSceneNoOpReason::fully_clipped_atmosphere))++failures;
        if(qualified_title_scene_no_op(TitleSceneNoOpReason::none))++failures;
        if(!prepare_scene_atmosphere_capture(atmosphere_capture(),shader(),shader()))++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto capture=atmosphere_capture();
        capture.vertex_constants[224][3]=std::bit_cast<uint32_t>(1.f);
        auto packet=adapt_scene_atmosphere_capture(capture,shader(),shader());
        std::uint32_t color=0;float u0=0,v0=0;if(packet.vertices.size()>=28){std::memcpy(&color,packet.vertices.data()+16,sizeof(color));std::memcpy(&u0,packet.vertices.data()+20,sizeof(u0));std::memcpy(&v0,packet.vertices.data()+24,sizeof(v0));}
        if(packet.draw_id!=140||packet.indices.size()!=6||packet.textures.size()!=2||packet.stride!=36||color!=0x0a281e14u||
           std::abs(u0-6.779775f)>1e-5f||std::abs(v0-8.158525f)>1e-5f)++failures;
        bool low_w=false,high_w=false;
        for(std::size_t offset=0;offset<packet.vertices.size();offset+=packet.stride) {
            float w=0;std::memcpy(&w,packet.vertices.data()+offset+12,sizeof(w));
            low_w|=w<.75f;high_w|=w>1.25f;
        }
        if(!low_w||!high_w)++failures;
        save_scene_atmosphere_capture(packet,path);auto roundtrip=load_draw_capture(path);
        if(roundtrip.abi!=packet.abi||roundtrip.vertices!=packet.vertices||roundtrip.indices!=packet.indices||roundtrip.textures[1].rgba!=packet.textures[1].rgba||
           roundtrip.color_blend.source!=packet.color_blend.source)++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto baseline=adapt_scene_atmosphere_capture(atmosphere_capture(),shader(),shader());
        auto asymmetric_capture=atmosphere_capture();
        const std::uint8_t asymmetric_uv[]{0x3c,0,0x40,0,0x42,0,0x44,0};
        std::memcpy(asymmetric_capture.guest_vertices.data()+24,asymmetric_uv,sizeof(asymmetric_uv));
        auto asymmetric=adapt_scene_atmosphere_capture(std::move(asymmetric_capture),shader(),shader());
        std::array<float,4> base_uv{},asymmetric_result{};
        std::memcpy(base_uv.data(),baseline.vertices.data()+20,16);std::memcpy(asymmetric_result.data(),asymmetric.vertices.data()+20,16);
        if(std::abs(asymmetric_result[0]-base_uv[0]-.5f)>1e-6f || std::abs(asymmetric_result[1]-base_uv[1]-1.5f)>1e-6f ||
           asymmetric_result[2]!=3.f || asymmetric_result[3]!=4.f)++failures;
        auto back_culled_capture=atmosphere_capture();back_culled_capture.raster_control=2;
        auto back_culled=adapt_scene_atmosphere_capture(std::move(back_culled_capture),shader(),shader());
        if(back_culled.vertices!=baseline.vertices || back_culled.indices!=baseline.indices)++failures;
        auto front_culled_capture=atmosphere_capture();front_culled_capture.raster_control=1;
        try{adapt_scene_atmosphere_capture(std::move(front_culled_capture),shader(),shader());++failures;}catch(const Error&){}
        auto shifted_capture=atmosphere_capture();shifted_capture.ndc_offset={.125f,.25f,.0625f};
        auto shifted=adapt_scene_atmosphere_capture(std::move(shifted_capture),shader(),shader());
        if(baseline.vertices.size()!=shifted.vertices.size())++failures;
        for(std::size_t offset=0;offset+16<=baseline.vertices.size();offset+=baseline.stride) {
            std::array<float,4> a{},b{};std::memcpy(a.data(),baseline.vertices.data()+offset,16);std::memcpy(b.data(),shifted.vertices.data()+offset,16);
            if(std::abs(b[0]-(a[0]+.125f*a[3]))>1e-6f || std::abs(b[1]-(a[1]-.25f*a[3]))>1e-6f ||
               std::abs(b[2]-(a[2]+.0625f*a[3]))>1e-6f || b[3]!=a[3])++failures;
        }
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto capture=atmosphere_capture();capture.vertex_shader_hash=0x59F026591AE87B4Bull;
        capture.vertex_constants[0]=constant_bits({.002f,0.f,0.f,0.f});
        capture.vertex_constants[254]=constant_bits({-3.1415927f,.125f,8.f,0.f});
        capture.vertex_constants[253]=constant_bits({0.f,0.f,0.f,0.f});
        capture.vertex_constants[255]=constant_bits({0.f,.5f,.15915494f,6.2831855f});
        auto packet=adapt_scene_atmosphere_capture(std::move(capture),shader(),shader());float u0=0;
        if(packet.vertices.size()>=24)std::memcpy(&u0,packet.vertices.data()+20,sizeof(u0));
        if(std::abs(u0-.502f)>1e-5f)++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        SceneEnvironmentCapture capture;capture.frame=44;capture.order=125;
        capture.vertex_shader_hash=0x0C9C861F0B07F49Bull;capture.pixel_shader_hash=0xB6CE960981B58CC2ull;
        capture.raster_control=0x218000;
        capture.primitive=6;capture.index_element_size=2;capture.vertex_fetch=95;capture.viewport={0,0,1040,584,0,1};
        capture.color_mask=15;capture.depth_control=0x700736;capture.guest_indices={0,0,0,1,0,2,0,3};
        for(const auto& vertex:std::array<std::array<float,3>,4>{{{{-.5f,-.5f,.5f}},{{.5f,-.5f,.5f}},{{-.5f,.5f,.5f}},{{.5f,.5f,.5f}}}}) {
            for(float word:vertex)put_be(capture.guest_vertices,word);capture.guest_vertices.resize(capture.guest_vertices.size()+36);
            auto* bytes=capture.guest_vertices.data()+capture.guest_vertices.size()-48;
            bytes[16]=bytes[17]=bytes[18]=bytes[19]=255;
            const std::uint8_t uv[]{0x3c,0,0x40,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0x42,0,0x44,0,0x38,0,0x34,0};
            std::memcpy(bytes+20,uv,sizeof(uv));
        }
        for(std::uint32_t row=0;row<4;++row)for(std::uint32_t column=0;column<4;++column)
            capture.vertex_constants[224+row][column]=std::bit_cast<std::uint32_t>(row==column?1.f:0.f);
        capture.pixel_constants[0]=constant_bits({1,1,1,1});
        for(unsigned i=0;i<3;++i){TexturePacket texture;texture.width=texture.height=4;texture.row_bytes=8;
            texture.format=TexturePacket::Format::bc1_rgba;texture.rgba.resize(8,127);capture.textures.push_back(std::move(texture));}
        auto packet=adapt_environment(std::move(capture));
        std::array<float,14> uv{};std::memcpy(uv.data(),packet.vertices.data()+20,sizeof(uv));
        if(packet.indices.size()!=6||uv!=std::array<float,14>{1,2,0,0,0,0,0,0,0,0,3,4,.5f,.25f})++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        SceneEnvironmentCapture capture;capture.frame=44;capture.order=127;
        capture.vertex_shader_hash=0xEF0E19B166E9EA75ull;capture.pixel_shader_hash=0xAA31CCA7AFF6A6C5ull;
        capture.raster_control=0x218000;
        capture.primitive=6;capture.index_element_size=2;capture.vertex_fetch=95;capture.viewport={0,0,1040,584,0,1};
        capture.color_mask=15;capture.depth_control=0x700736;capture.guest_indices={0,0,0,1,0,2,0,3};
        for(const auto& vertex:std::array<std::array<float,3>,4>{{{{-.5f,-.5f,.5f}},{{.5f,-.5f,.5f}},{{-.5f,.5f,.5f}},{{.5f,.5f,.5f}}}}) {
            for(float word:vertex)put_be(capture.guest_vertices,word);capture.guest_vertices.resize(capture.guest_vertices.size()+4);
            capture.guest_vertices.insert(capture.guest_vertices.end(),{255,128,64,32,0x3c,0,0x40,0,0x42,0,0x44,0,0x45,0,0x46,0});
        }
        for(const auto base:{216u,224u})for(std::uint32_t row=0;row<4;++row)for(std::uint32_t column=0;column<4;++column)
            capture.vertex_constants[base+row][column]=std::bit_cast<std::uint32_t>(row==column?1.f:0.f);
        for(unsigned i=0;i<4;++i){TexturePacket texture;texture.width=texture.height=1;texture.row_bytes=4;
            texture.rgba={255,255,255,255};capture.textures.push_back(std::move(texture));}
        auto packet=adapt_environment(std::move(capture));
        std::array<float,6> uv{};std::memcpy(uv.data(),packet.vertices.data()+20,sizeof(uv));
        uint32_t color=0;std::memcpy(&color,packet.vertices.data()+16,sizeof(color));
        if(packet.indices.size()!=6||packet.textures.size()!=4||uv!=std::array<float,6>{1,2,3,4,5,6}||color!=0xff204080u)++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        SceneEnvironmentCapture capture;capture.frame=44;capture.order=126;
        capture.vertex_shader_hash=0x0C9C861F0B07F49Bull;capture.pixel_shader_hash=0x1E9F04DCBABD7AE5ull;
        capture.primitive=6;capture.index_element_size=2;capture.vertex_fetch=95;capture.viewport={0,0,1040,584,0,1};
        capture.color_mask=15;capture.depth_control=0x700736;capture.guest_indices={0,0,0,1,0,2,0,3};
        for(const auto& vertex:std::array<std::array<float,3>,4>{{{{-.5f,-.5f,.5f}},{{.5f,-.5f,.5f}},{{-.5f,.5f,.5f}},{{.5f,.5f,.5f}}}}) {
            for(float word:vertex)put_be(capture.guest_vertices,word);capture.guest_vertices.resize(capture.guest_vertices.size()+36);
            auto* bytes=capture.guest_vertices.data()+capture.guest_vertices.size()-48;
            bytes[16]=bytes[17]=bytes[18]=bytes[19]=255;
            const std::uint8_t uv[]{0x3c,0,0x40,0,0x42,0,0x44,0,0x45,0,0x46,0,0x47,0,0x48,0,0x48,0x80,0x49,0};
            std::memcpy(bytes+20,uv,sizeof(uv));
        }
        for(const auto base:{216u,224u})for(std::uint32_t row=0;row<4;++row)for(std::uint32_t column=0;column<4;++column)
            capture.vertex_constants[base+row][column]=std::bit_cast<std::uint32_t>(row==column?1.f:0.f);
        for(unsigned i=0;i<5;++i){TexturePacket texture;texture.width=texture.height=1;texture.row_bytes=4;
            texture.rgba={255,255,255,255};capture.textures.push_back(std::move(texture));}
        auto packet=adapt_environment(std::move(capture));
        std::array<float,10> uv{};std::memcpy(uv.data(),packet.vertices.data()+20,sizeof(uv));
        if(packet.indices.size()!=6||packet.textures.size()!=5||uv!=std::array<float,10>{1,2,3,4,5,6,0,0,0,0})++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        SceneEnvironmentCapture capture;capture.frame=44;capture.order=127;
        capture.vertex_shader_hash=0x0C9C861F0B07F49Bull;capture.pixel_shader_hash=0x0D4F6E005F24DA71ull;
        capture.primitive=6;capture.index_element_size=2;capture.vertex_fetch=95;capture.viewport={0,0,1040,584,0,1};
        capture.color_mask=15;capture.depth_control=0x700736;capture.guest_indices={0,0,0,1,0,2,0,3};
        for(const auto& vertex:std::array<std::array<float,3>,4>{{{{-.5f,-.5f,.5f}},{{.5f,-.5f,.5f}},{{-.5f,.5f,.5f}},{{.5f,.5f,.5f}}}}) {
            for(float word:vertex)put_be(capture.guest_vertices,word);capture.guest_vertices.resize(capture.guest_vertices.size()+36);
            auto* bytes=capture.guest_vertices.data()+capture.guest_vertices.size()-48;
            bytes[16]=bytes[17]=bytes[18]=bytes[19]=255;
            const std::uint8_t uv[]{0x3c,0,0x40,0,0x42,0,0x44,0,0x45,0,0x46,0,0x47,0,0x48,0,
                                    0x48,0x80,0x49,0,0x49,0x80,0x4a,0,0x4a,0x80,0x4b,0};
            std::memcpy(bytes+20,uv,sizeof(uv));
        }
        for(const auto base:{216u,224u})for(std::uint32_t row=0;row<4;++row)for(std::uint32_t column=0;column<4;++column)
            capture.vertex_constants[base+row][column]=std::bit_cast<std::uint32_t>(row==column?1.f:0.f);
        for(unsigned i=0;i<7;++i){TexturePacket texture;texture.width=texture.height=1;texture.row_bytes=4;
            texture.rgba={255,255,255,255};capture.textures.push_back(std::move(texture));}
        auto packet=adapt_environment(std::move(capture));
        std::array<float,14> uv{};std::memcpy(uv.data(),packet.vertices.data()+20,sizeof(uv));
        if(packet.indices.size()!=6||packet.textures.size()!=7||uv!=std::array<float,14>{1,2,3,4,5,6,7,8,9,10,11,12,13,14})++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        SceneEnvironmentCapture capture;capture.frame=44;capture.order=129;
        capture.vertex_shader_hash=0x4A2FFBEDD50E200Dull;capture.pixel_shader_hash=0x09B6799C6C48E5E8ull;
        capture.primitive=6;capture.index_element_size=2;capture.vertex_fetch=95;capture.viewport={0,0,1040,584,0,1};
        capture.color_mask=15;capture.depth_control=0x700736;capture.guest_indices={0,0,0,1,0,2,0,3};
        for(const auto& vertex:std::array<std::array<float,3>,4>{{{{-.5f,-.5f,.5f}},{{.5f,-.5f,.5f}},{{-.5f,.5f,.5f}},{{.5f,.5f,.5f}}}}) {
            for(float word:vertex)put_be(capture.guest_vertices,word);capture.guest_vertices.resize(capture.guest_vertices.size()+28);
            auto* bytes=capture.guest_vertices.data()+capture.guest_vertices.size()-40;
            bytes[20]=255;bytes[21]=128;bytes[22]=64;bytes[23]=32;
            const std::uint8_t uv[]{0x3c,0,0x40,0,0x42,0,0x44,0,0x45,0,0x46,0,0x47,0,0x48,0};
            std::memcpy(bytes+24,uv,sizeof(uv));
        }
        for(const auto base:{216u,224u})for(std::uint32_t row=0;row<4;++row)for(std::uint32_t column=0;column<4;++column)
            capture.vertex_constants[base+row][column]=std::bit_cast<std::uint32_t>(row==column?1.f:0.f);
        for(unsigned i=0;i<7;++i){TexturePacket texture;texture.width=texture.height=1;texture.row_bytes=4;
            texture.rgba={255,255,255,255};capture.textures.push_back(std::move(texture));}
        auto packet=adapt_environment(std::move(capture));
        std::array<float,8> uv{};std::memcpy(uv.data(),packet.vertices.data()+20,sizeof(uv));
        uint32_t color=0;std::memcpy(&color,packet.vertices.data()+16,sizeof(color));
        if(packet.indices.size()!=6||packet.textures.size()!=7||uv!=std::array<float,8>{1,2,3,4,5,6,7,8}||color!=0xff204080u)++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        SceneEnvironmentCapture capture;capture.frame=44;capture.order=129;
        capture.vertex_shader_hash=0x73FCB3D9A8812F27ull;capture.pixel_shader_hash=0x37786BDB18089489ull;
        capture.primitive=6;capture.index_element_size=2;capture.vertex_fetch=95;capture.viewport={0,0,1040,584,0,1};
        capture.color_mask=15;capture.depth_control=0x700736;capture.guest_indices={0,0,0,1,0,2,0,3};
        for(const auto& vertex:std::array<std::array<float,3>,4>{{{{-.5f,-.5f,.5f}},{{.5f,-.5f,.5f}},{{-.5f,.5f,.5f}},{{.5f,.5f,.5f}}}}) {
            for(float word:vertex)put_be(capture.guest_vertices,word);capture.guest_vertices.resize(capture.guest_vertices.size()+28);
            auto* bytes=capture.guest_vertices.data()+capture.guest_vertices.size()-40;
            bytes[16]=255;bytes[17]=128;bytes[18]=64;bytes[19]=32;
            const std::uint8_t uv[]{0x3c,0,0x40,0,0x42,0,0x44,0,0x45,0,0x46,0,0x47,0,0x48,0,0x48,0x80,0x49,0};
            std::memcpy(bytes+20,uv,sizeof(uv));
        }
        for(const auto base:{216u,224u})for(std::uint32_t row=0;row<4;++row)for(std::uint32_t column=0;column<4;++column)
            capture.vertex_constants[base+row][column]=std::bit_cast<std::uint32_t>(row==column?1.f:0.f);
        for(unsigned i=0;i<7;++i){TexturePacket texture;texture.width=texture.height=1;texture.row_bytes=4;
            texture.rgba={255,255,255,255};capture.textures.push_back(std::move(texture));}
        auto packet=adapt_environment(std::move(capture));
        std::array<float,10> uv{};std::memcpy(uv.data(),packet.vertices.data()+20,sizeof(uv));
        uint32_t color=0;std::memcpy(&color,packet.vertices.data()+16,sizeof(color));
        if(packet.indices.size()!=6||packet.textures.size()!=7||uv!=std::array<float,10>{1,2,3,4,5,6,7,8,9,10}||color!=0xff204080u)++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        SceneEnvironmentCapture capture;capture.frame=44;capture.order=130;
        capture.vertex_shader_hash=0x408CA39199C01041ull;capture.pixel_shader_hash=0x9E393E5674A00503ull;
        capture.primitive=6;capture.index_element_size=2;capture.vertex_fetch=95;capture.viewport={0,0,1040,584,0,1};
        capture.color_mask=15;capture.depth_control=0x700736;capture.guest_indices={0,0,0,1,0,2,0,3};
        for(const auto& vertex:std::array<std::array<float,3>,4>{{{{-.5f,-.5f,.5f}},{{.5f,-.5f,.5f}},{{-.5f,.5f,.5f}},{{.5f,.5f,.5f}}}}) {
            for(float word:vertex)put_be(capture.guest_vertices,word);capture.guest_vertices.resize(capture.guest_vertices.size()+32);
            auto* bytes=capture.guest_vertices.data()+capture.guest_vertices.size()-44;
            bytes[20]=255;bytes[21]=128;bytes[22]=64;bytes[23]=32;
            const std::uint8_t uv[]{0x3c,0,0x40,0,0x42,0,0x44,0,0x45,0,0x46,0,0x47,0,0x48,0,0x48,0x80,0x49,0};
            std::memcpy(bytes+24,uv,sizeof(uv));
        }
        for(const auto base:{216u,224u})for(std::uint32_t row=0;row<4;++row)for(std::uint32_t column=0;column<4;++column)
            capture.vertex_constants[base+row][column]=std::bit_cast<std::uint32_t>(row==column?1.f:0.f);
        for(unsigned i=0;i<9;++i){TexturePacket texture;texture.width=texture.height=1;texture.row_bytes=4;
            texture.rgba={255,255,255,255};capture.textures.push_back(std::move(texture));}
        auto packet=adapt_environment(std::move(capture));
        std::array<float,10> uv{};std::memcpy(uv.data(),packet.vertices.data()+20,sizeof(uv));
        uint32_t color=0;std::memcpy(&color,packet.vertices.data()+16,sizeof(color));
        if(packet.indices.size()!=6||packet.textures.size()!=9||uv!=std::array<float,10>{1,2,3,4,5,6,7,8,9,10}||color!=0xff204080u)++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        SceneEnvironmentCapture capture;capture.frame=44;capture.order=128;
        capture.vertex_shader_hash=0x8066E5BA7C82AB10ull;capture.pixel_shader_hash=0x6F1D519B2934E7E7ull;
        capture.raster_control=0x218000;
        capture.primitive=6;capture.index_element_size=2;capture.vertex_fetch=95;capture.viewport={0,0,1040,584,0,1};
        capture.color_mask=15;capture.depth_control=0x700736;capture.guest_indices={0,0,0,1,0,2,0,3};
        for(const auto& vertex:std::array<std::array<float,3>,4>{{{{-.5f,-.5f,.5f}},{{.5f,-.5f,.5f}},{{-.5f,.5f,.5f}},{{.5f,.5f,.5f}}}}) {
            for(float word:vertex)put_be(capture.guest_vertices,word);capture.guest_vertices.resize(capture.guest_vertices.size()+24);
            auto* bytes=capture.guest_vertices.data()+capture.guest_vertices.size()-36;
            bytes[20]=255;bytes[21]=128;bytes[22]=64;bytes[23]=32;
            const std::uint8_t uv[]{0x3c,0,0x40,0,0x42,0,0x44,0,0x45,0,0x46,0};
            std::memcpy(bytes+24,uv,sizeof(uv));
        }
        for(const auto base:{216u,224u})for(std::uint32_t row=0;row<4;++row)for(std::uint32_t column=0;column<4;++column)
            capture.vertex_constants[base+row][column]=std::bit_cast<std::uint32_t>(row==column?1.f:0.f);
        for(unsigned i=0;i<5;++i){TexturePacket texture;texture.width=texture.height=1;texture.row_bytes=4;
            texture.rgba={255,255,255,255};capture.textures.push_back(std::move(texture));}
        auto packet=adapt_environment(std::move(capture));
        std::array<float,6> uv{};std::memcpy(uv.data(),packet.vertices.data()+20,sizeof(uv));
        uint32_t color=0;std::memcpy(&color,packet.vertices.data()+16,sizeof(color));
        if(packet.indices.size()!=6||packet.textures.size()!=5||uv!=std::array<float,6>{1,2,3,4,5,6}||color!=0xff204080u)++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        SceneEnvironmentCapture capture;capture.frame=44;capture.order=126;
        capture.vertex_shader_hash=0xACF273A52EE8AC9Aull;capture.pixel_shader_hash=0x103EE3B9F99A45FEull;
        capture.raster_control=0x218000;
        capture.primitive=6;capture.index_element_size=2;capture.vertex_fetch=95;capture.viewport={0,0,1040,584,0,1};
        capture.color_mask=15;capture.depth_control=0x700736;capture.guest_indices={0,0,0,1,0,2,0,3};
        for(const auto& vertex:std::array<std::array<float,3>,4>{{{{-.5f,-.5f,.5f}},{{.5f,-.5f,.5f}},{{-.5f,.5f,.5f}},{{.5f,.5f,.5f}}}}) {
            for(float word:vertex)put_be(capture.guest_vertices,word);capture.guest_vertices.resize(capture.guest_vertices.size()+12);
            capture.guest_vertices.insert(capture.guest_vertices.end(),{255,255,255,255,0x3c,0,0x40,0,0x42,0,0x44,0,0x38,0,0x34,0});
        }
        for(const auto base:{216u,224u})for(std::uint32_t row=0;row<4;++row)for(std::uint32_t column=0;column<4;++column)
            capture.vertex_constants[base+row][column]=std::bit_cast<std::uint32_t>(row==column?1.f:0.f);
        for(unsigned i=0;i<5;++i){TexturePacket texture;texture.width=texture.height=1;texture.row_bytes=4;
            texture.rgba={255,255,255,255};capture.textures.push_back(std::move(texture));}
        auto packet=adapt_environment(std::move(capture));
        std::array<float,6> uv{};std::memcpy(uv.data(),packet.vertices.data()+20,sizeof(uv));
        if(packet.indices.size()!=6||uv!=std::array<float,6>{1.f,2.f,3.f,4.f,.5f,.25f})++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        SceneEnvironmentCapture capture;capture.frame=1050;capture.order=314;
        capture.vertex_shader_hash=0x73FCB3D9A8812F27ull;capture.pixel_shader_hash=0x37786BDB18089489ull;
        capture.primitive=6;capture.index_element_size=2;capture.vertex_fetch=95;capture.viewport={0,0,1040,584,0,1};
        capture.color_mask=15;capture.depth_control=0x700736;capture.guest_indices={0,0,0,1,0,2,0,3};
        for(const auto& vertex:std::array<std::array<float,3>,4>{{{{-.5f,-.5f,.5f}},{{.5f,-.5f,.5f}},{{-.5f,.5f,.5f}},{{.5f,.5f,.5f}}}}) {
            for(float word:vertex)put_be(capture.guest_vertices,word);
            capture.guest_vertices.insert(capture.guest_vertices.end(),{0,0,0,0,255,255,255,255});
            const std::uint8_t uv[]{0x3c,0,0x40,0,0x42,0,0x44,0,0x45,0,0x46,0,0x47,0,0x48,0,0x48,0x80,0x49,0};
            capture.guest_vertices.insert(capture.guest_vertices.end(),std::begin(uv),std::end(uv));
        }
        // 160 bytes is a complete four-vertex stride-40 draw, but not stride 48.
        const auto stride=gameplay_lit_vertex_stride(capture.vertex_shader_hash);
        if(stride!=40 || capture.guest_vertices.size()%stride)++failures;
        for(const auto base:{216u,224u})for(std::uint32_t row=0;row<4;++row)for(std::uint32_t column=0;column<4;++column)
            capture.vertex_constants[base+row][column]=std::bit_cast<std::uint32_t>(row==column?1.f:0.f);
        for(unsigned i=0;i<7;++i){TexturePacket texture;texture.width=texture.height=1;texture.row_bytes=4;
            texture.rgba={255,255,255,255};capture.textures.push_back(std::move(texture));}
        auto packet=adapt_environment(std::move(capture));
        std::array<float,10> uv{};std::memcpy(uv.data(),packet.vertices.data()+20,sizeof(uv));
        if(packet.indices.size()!=6 || packet.textures.size()!=7 || uv!=std::array<float,10>{1,2,3,4,5,6,7,8,9,10})++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto capture=material_capture();
        capture.vertex_constants[140]=constant_bits({0.f,0.f,1.f,0.f});
        capture.vertex_constants[255]=constant_bits({0.f,0.f,0.f,0.f});
        auto packet=adapt_scene_material_capture(std::move(capture),shader(),shader());
        if(packet.draw_id!=102||packet.indices.size()!=6||packet.textures.size()!=8||packet.textures[4].rgba!=packet.textures[3].rgba||
           packet.textures[5].rgba!=packet.textures[3].rgba||packet.vertex_constants.size()!=256||packet.pixel_constants.size()!=256||packet.stride!=148)++failures;
        auto five=material_capture();five.textures.push_back(five.textures.back());five.textures.back().rgba[0]=19;
        auto five_packet=adapt_scene_material_capture(std::move(five),shader(),shader());
        if(five_packet.textures.size()!=8||five_packet.textures[4].rgba[0]!=19||
           five_packet.textures[5].rgba!=five_packet.textures[3].rgba)++failures;
        if(packet.alpha_test||packet.color_blend.source!=DrawPacket::BlendFactor::one||packet.color_blend.destination!=DrawPacket::BlendFactor::zero)++failures;
        std::array<float,12> retail{};std::memcpy(retail.data(),packet.vertices.data()+84,sizeof(retail));
        // The retail fetches are signed normalized, with 11/11/10-bit
        // components. The final component has a different denominator.
        if(retail[0]!=7.f/1023||retail[1]!=-8.f/1023||retail[2]!=9.f/511||
           retail[4]!=-4.f/1023||retail[5]!=5.f/1023||retail[6]!=-6.f/511||
           retail[8]!=1.f/1023||retail[9]!=-2.f/1023||retail[10]!=3.f/511)++failures;
        float shadow_normal_dot{};std::memcpy(&shadow_normal_dot,packet.vertices.data()+144,sizeof(shadow_normal_dot));
        if(shadow_normal_dot!=3.f/511)++failures;
        save_scene_material_capture(packet,path);auto roundtrip=load_draw_capture(path);
        if(roundtrip.abi!=packet.abi||roundtrip.vertices!=packet.vertices||roundtrip.indices!=packet.indices||roundtrip.textures[0].rgba!=packet.textures[0].rgba||
           roundtrip.vertex_constants!=packet.vertex_constants||roundtrip.pixel_constants!=packet.pixel_constants||roundtrip.alpha_test!=packet.alpha_test||
           roundtrip.color_blend.source!=packet.color_blend.source||roundtrip.color_blend.destination!=packet.color_blend.destination)++failures;
        auto shifted=material_capture();
        shifted.ndc_offset={1.f/1040.f,1.f/584.f,0.f};
        const auto shifted_packet=adapt_scene_material_capture(std::move(shifted),shader(),shader());
        std::array<float,4> original_position{},shifted_position{};
        std::memcpy(original_position.data(),packet.vertices.data(),16);
        std::memcpy(shifted_position.data(),shifted_packet.vertices.data(),16);
        if(shifted_position[0]!=original_position[0]+1.f/1040.f ||
           shifted_position[1]!=original_position[1]-1.f/584.f ||
           shifted_position[2]!=original_position[2] || shifted_position[3]!=original_position[3])++failures;
        auto scaled=material_capture();
        scaled.ndc_scale={1.5f,-.75f,.5f};
        scaled.ndc_offset={.125f,-.25f,.375f};
        const auto scaled_packet=adapt_scene_material_capture(std::move(scaled),shader(),shader());
        std::array<float,4> scaled_position{};
        std::memcpy(scaled_position.data(),scaled_packet.vertices.data(),16);
        if(std::fabs(scaled_position[0]-(original_position[0]*1.5f+original_position[3]*.125f))>1e-6f ||
           std::fabs(scaled_position[1]-(original_position[1]*.75f+original_position[3]*.25f))>1e-6f ||
           std::fabs(scaled_position[2]-(original_position[2]*.5f+original_position[3]*.375f))>1e-6f ||
           scaled_position[3]!=original_position[3])++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto capture=material_capture();
        capture.vertex_shader_hash=0x0A56446023493031ull;
        capture.pixel_shader_hash=0x83EDDE918C18FD73ull;
        const std::array<std::uint8_t,4> guest_color{10,20,30,40};
        for(std::size_t vertex=0;vertex<4;++vertex) {
            auto* color=capture.guest_attributes.data()+vertex*capture.attribute_stride;
            std::copy(guest_color.begin(),guest_color.end(),color);
        }
        // The A564 pair swaps captured diffuse/normal slots. Its shadow
        // factor comes from the first packed direction, whose Z is 3/511.
        std::swap(capture.textures[0],capture.textures[1]);
        capture.vertex_constants[140]=constant_bits({0.f,0.f,2.f,0.f});
        capture.vertex_constants[255]=constant_bits({0.f,0.f,.01f,0.f});
        const auto packet=adapt_scene_material_capture(std::move(capture),shader(),shader());
        std::uint32_t color{};float shadow_factor{};std::array<float,12> basis{};
        std::memcpy(&color,packet.vertices.data()+16,sizeof(color));
        std::memcpy(basis.data(),packet.vertices.data()+84,sizeof(basis));
        std::memcpy(&shadow_factor,packet.vertices.data()+144,sizeof(shadow_factor));
        if(packet.textures[0].format!=TexturePacket::Format::bc5_unorm||
           packet.textures[1].format!=TexturePacket::Format::bc1_rgba||
           color!=0x0a281e14u||shadow_factor!=6.f/511||
           basis[0]!=7.f/1023||basis[4]!=-4.f/1023||basis[8]!=1.f/1023||
           basis[3]!=-.5f||basis[7]!=-.5f||basis[11]!=.5f)++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto capture=material_capture();
        capture.vertex_shader_hash=0x1A1DAC5EAE5A0774ull;
        capture.pixel_shader_hash=0x66CEEE9EC0308680ull;
        capture.vertex_constants[140]=constant_bits({0.f,0.f,2.f,0.f});
        capture.vertex_constants[255]=constant_bits({0.f,0.f,.01f,0.f});
        auto packet=adapt_scene_material_capture(std::move(capture),shader(),shader());
        float shadow_normal_dot{};std::memcpy(&shadow_normal_dot,packet.vertices.data()+144,sizeof(shadow_normal_dot));
        if(shadow_normal_dot!=6.f/511)++failures;
        auto floored=material_capture();
        floored.vertex_shader_hash=0x1A1DAC5EAE5A0774ull;
        floored.pixel_shader_hash=0x66CEEE9EC0308680ull;
        floored.vertex_constants[140]=constant_bits({0.f,0.f,-1.f,0.f});
        floored.vertex_constants[255]=constant_bits({0.f,0.f,.125f,0.f});
        packet=adapt_scene_material_capture(std::move(floored),shader(),shader());
        std::memcpy(&shadow_normal_dot,packet.vertices.data()+144,sizeof(shadow_normal_dot));
        if(shadow_normal_dot!=.125f)++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto capture=material_capture();
        capture.vertex_shader_hash=0x71C205B096F13FA5ull;
        capture.pixel_shader_hash=0xADEE3761092EE0BBull;
        capture.vertex_constants[140]=constant_bits({0.f,0.f,2.f,0.f});
        capture.vertex_constants[255]=constant_bits({0.f,0.f,.01f,0.f});
        auto packet=adapt_scene_material_capture(std::move(capture),shader(),shader());
        float shadow_normal_dot{};std::memcpy(&shadow_normal_dot,packet.vertices.data()+144,sizeof(shadow_normal_dot));
        if(shadow_normal_dot!=6.f/511)++failures;
        auto floored=material_capture();
        floored.vertex_shader_hash=0x71C205B096F13FA5ull;
        floored.pixel_shader_hash=0xADEE3761092EE0BBull;
        floored.vertex_constants[140]=constant_bits({0.f,0.f,-1.f,0.f});
        floored.vertex_constants[255]=constant_bits({0.f,0.f,.125f,0.f});
        packet=adapt_scene_material_capture(std::move(floored),shader(),shader());
        std::memcpy(&shadow_normal_dot,packet.vertices.data()+144,sizeof(shadow_normal_dot));
        if(shadow_normal_dot!=.125f)++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto capture=material_capture();
        capture.vertex_constants[216]=constant_bits({2.f,0.f,0.f,0.f});
        capture.vertex_constants[217]=constant_bits({0.f,3.f,0.f,0.f});
        capture.vertex_constants[218]=constant_bits({0.f,0.f,4.f,0.f});
        auto packet=adapt_scene_material_capture(std::move(capture),shader(),shader());
        std::array<float,12> retail{};std::memcpy(retail.data(),packet.vertices.data()+84,sizeof(retail));
        // 71C builds o3.w/o4.w/o5.w from the c216-c218 material-space
        // position, not the separate c220-c223 position used for shadows.
        if(retail[3]!=-1.f||retail[7]!=-1.5f||retail[11]!=2.f)++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto capture=material_capture();
        std::vector<std::uint8_t> vectors;
        put_be(vectors,packed_10_11_11(-1024,-1023,-512));
        put_be(vectors,packed_10_11_11(1023,1023,511));
        put_be(vectors,packed_10_11_11(0,0,-511));
        for(std::size_t vertex=0;vertex<4;++vertex)
            std::copy(vectors.begin(),vectors.end(),capture.guest_positions.begin()+vertex*24+12);
        auto packet=adapt_scene_material_capture(std::move(capture),shader(),shader());
        std::array<float,12> basis{};std::memcpy(basis.data(),packet.vertices.data()+84,sizeof(basis));
        if(basis[0]!=0||basis[1]!=0||basis[2]!=-1||basis[4]!=1||basis[5]!=1||basis[6]!=1||
           basis[8]!=-1||basis[9]!=-1||basis[10]!=-1)++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        // The compact material uses a separate attribute stream. Non-opaque
        // ARGB bytes make both the endian transform and alpha independently
        // observable instead of letting all-white fixture colors hide them.
        auto capture=material_capture();capture.vertex_shader_hash=0x1A807CB5CAF9350Eull;
        capture.pixel_shader_hash=0xB6CE960981B58CC2ull;capture.textures.resize(3);
        for(std::size_t vertex=0;vertex<4;++vertex) {
            const std::uint8_t argb[]{0x40,0x80,0x20,0x10};
            std::memcpy(capture.guest_attributes.data()+vertex*16,argb,sizeof(argb));
        }
        auto packet=adapt_scene_material_capture(std::move(capture),shader(),shader());
        std::uint32_t color=0;std::memcpy(&color,packet.vertices.data()+16,sizeof(color));
        if(color!=0x40102080u)++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto capture=material_capture();capture.color_control=0x8700000c;capture.alpha_reference_bits=std::bit_cast<std::uint32_t>(.5f);
        capture.blend_control=0x07060706;auto packet=adapt_scene_material_capture(std::move(capture),shader(),shader());
        if(!packet.alpha_test||packet.alpha_reference!=.5f||packet.color_blend.source!=DrawPacket::BlendFactor::source_alpha||
           packet.color_blend.destination!=DrawPacket::BlendFactor::inverse_source_alpha)++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto mixed=material_capture();
        mixed.guest_indices={0,0,0,1,0,2,0x7f,0xff,0,0,0,2,0,1};
        const auto both=adapt_scene_material_capture(mixed,shader(),shader());
        mixed.raster_control=0x218002;
        const auto back_culled=adapt_scene_material_capture(mixed,shader(),shader());
        mixed.raster_control=0x218001;
        const auto front_culled=adapt_scene_material_capture(mixed,shader(),shader());
        mixed.raster_control=0x218006;
        const auto flipped=adapt_scene_material_capture(mixed,shader(),shader());
        float back_second_x=0,front_second_x=0,flipped_second_x=0;
        std::memcpy(&back_second_x,back_culled.vertices.data()+back_culled.stride,4);
        std::memcpy(&front_second_x,front_culled.vertices.data()+front_culled.stride,4);
        std::memcpy(&flipped_second_x,flipped.vertices.data()+flipped.stride,4);
        if(both.indices.size()!=6||back_culled.indices.size()!=3||front_culled.indices.size()!=3||flipped.indices.size()!=3||
           back_second_x!=.5f||front_second_x!=-.5f||flipped_second_x!=-.5f) {
            std::cerr<<"Scene material guest face culling/winding\n";++failures;
        }
        auto all_back=material_capture();all_back.raster_control=0x218001;
        try {adapt_scene_material_capture(std::move(all_back),shader(),shader());
             std::cerr<<"Scene material fully culled no-op\n";++failures;
        } catch(const Error& error) {
            if(std::string_view(error.what())!="Scene material fully clipped")++failures;
        }
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto capture=material_capture();capture.index_offset=1;
        capture.guest_indices={0,0,0,1,0,2,0x7f,0xff};
        auto packet=adapt_scene_material_capture(std::move(capture),shader(),shader());
        float first_x=0.f;std::memcpy(&first_x,packet.vertices.data(),sizeof(first_x));
        if(packet.indices.size()!=3||first_x!=.5f)++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto capture=material_capture();capture.vertex_shader_hash=0xA302D8E66E30062Cull;
        capture.pixel_shader_hash=0xB866EEB4542EC5FCull;
        // Give the quad varying clip W. Flattening this to one makes Vulkan
        // interpolate the UVs affinely instead of with retail perspective.
        capture.vertex_constants[224][3]=std::bit_cast<std::uint32_t>(1.f);
        for(std::size_t vertex=0;vertex<4;++vertex) {
            auto* uv=capture.guest_attributes.data()+vertex*16+4;
            const std::uint8_t distinct_pairs[]{0x3c,0x00,0x40,0x00, 0x42,0x00,0x44,0x00, 0x38,0x00,0x34,0x00};
            std::memcpy(uv,distinct_pairs,sizeof(distinct_pairs));
        }
        auto packet=adapt_scene_material_capture(std::move(capture),shader(),shader());
        float clip_w=0.f;std::memcpy(&clip_w,packet.vertices.data()+12,sizeof(clip_w));
        std::array<float,6> uv{};std::memcpy(uv.data(),packet.vertices.data()+20,sizeof(uv));
        // The 8-in-32 endian fetch reverses each packed pair before A302's yx
        // destination reverses it back: authored UV order reaches o0/o1.
        if(clip_w!=.5f||uv!=std::array<float,6>{1.f,2.f,3.f,4.f,.5f,.25f})++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto capture=material_capture();capture.vertex_shader_hash=0x96F25390C28C87E3ull;
        capture.pixel_shader_hash=0x575A9FD6956A075Dull;capture.attribute_stride=24;
        std::vector<std::uint8_t> attributes(4*24);
        for(std::size_t vertex=0;vertex<4;++vertex) {
            std::memcpy(attributes.data()+vertex*24,capture.guest_attributes.data()+vertex*16,16);
            const std::uint8_t uv3_uv4[]{0x3c,0,0x38,0,0x40,0,0x42,0};
            std::memcpy(attributes.data()+vertex*24+16,uv3_uv4,sizeof(uv3_uv4));
        }
        capture.guest_attributes=std::move(attributes);
        capture.vertex_constants[0]={std::bit_cast<std::uint32_t>(2.f),std::bit_cast<std::uint32_t>(3.f),0,std::bit_cast<std::uint32_t>(5.f)};
        capture.vertex_constants[1]={std::bit_cast<std::uint32_t>(7.f),std::bit_cast<std::uint32_t>(11.f),0,std::bit_cast<std::uint32_t>(13.f)};
        capture.vertex_constants[2]={std::bit_cast<std::uint32_t>(2.f),std::bit_cast<std::uint32_t>(3.f),0,std::bit_cast<std::uint32_t>(5.f)};
        capture.vertex_constants[3]={std::bit_cast<std::uint32_t>(7.f),std::bit_cast<std::uint32_t>(11.f),0,std::bit_cast<std::uint32_t>(13.f)};
        auto packet=adapt_scene_material_capture(std::move(capture),shader(),shader());
        std::array<float,4> transformed{};std::memcpy(transformed.data(),packet.vertices.data()+44,sizeof(transformed));
        if(transformed!=std::array<float,4>{8.5f,25.5f,18.f,60.f})++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto capture=material_capture();
        for(unsigned i=0;i<2;++i) {
            TexturePacket texture;texture.width=texture.height=4;texture.row_bytes=8;
            texture.format=TexturePacket::Format::bc1_rgba;texture.rgba.resize(8,uint8_t(32+i));
            capture.textures.push_back(std::move(texture));
        }
        auto packet=adapt_scene_material_capture(std::move(capture),shader(),shader());
        if(packet.textures.size()!=8)++failures;
        save_scene_material_capture(packet,path);auto roundtrip=load_draw_capture(path);
        if(roundtrip.textures.size()!=8||roundtrip.textures[4].rgba!=packet.textures[4].rgba||
           roundtrip.textures[5].rgba!=packet.textures[5].rgba)++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto baseline=interleaved_capture(0x0C9C861F0B07F49Bull,0xB6CE960981B58CC2ull,3);
        const auto original=adapt_environment(baseline);
        baseline.ndc_offset={1.f/1040.f,1.f/584.f,0.f};
        const auto shifted=adapt_environment(baseline);
        std::array<float,4> a{},b{};
        std::memcpy(a.data(),original.vertices.data(),sizeof(a));
        std::memcpy(b.data(),shifted.vertices.data(),sizeof(b));
        if(std::abs(b[0]-(a[0]+a[3]/1040.f))>1e-6f ||
           std::abs(b[1]-(a[1]-a[3]/584.f))>1e-6f ||
           b[2]!=a[2] || b[3]!=a[3] || shifted.indices!=original.indices)++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    // Source-program cases use distinct directions, nonuniform transforms,
    // nonzero translation and seven distinct UV pairs. Identity-only inputs
    // cannot expose repeated translation or the wrong tangent basis.
    for(const auto& family:std::array<std::array<std::uint64_t,3>,46>{{
        {0xACF273A52EE8AC9Aull,0x103EE3B9F99A45FEull,5},
        {0xF660E2C6F8C25B8Cull,0x633E98AB4B7DC314ull,4},
        {0x8066E5BA7C82AB10ull,0x6F1D519B2934E7E7ull,5},
        {0x117ED964325D72C4ull,0xF287432F20C05BE2ull,5},
        {0x117ED964325D72C4ull,0xB6CC68F1C11CCFBEull,3},
        {0x117ED964325D72C4ull,0x289AC59C92E69231ull,4},
        {0x117ED964325D72C4ull,0x227EEA26D1AC808Dull,4},
        {0xEF0E19B166E9EA75ull,0xAA31CCA7AFF6A6C5ull,4},
        {0x73FCB3D9A8812F27ull,0x37786BDB18089489ull,7},
        {0x73FCB3D9A8812F27ull,0x3F8DC5BC2BA7E98Eull,7},
        {0x4A2FFBEDD50E200Dull,0x09B6799C6C48E5E8ull,7},
        {0x4A2FFBEDD50E200Dull,0x5C3966D3540ABBE1ull,7},
        {0x4A2FFBEDD50E200Dull,0x1B6E79F1C32CC803ull,7},
        {0x36C3ED13036078EDull,0x52ECE84344BDA164ull,7},
        {0x7490944DBC3D4B62ull,0xDA4E09731CBC894Cull,7},
        {0xF11494320624E15Cull,0xC81B64DF30BCF07Dull,6},
        {0x65D8783091AD4366ull,0x0AF2B9D7B734C549ull,6},
        {0xEEB60DC788FC7901ull,0xD2C19D940F98E81Dull,8},
        {0x206488F3A45E6EB8ull,0x140A63F3E0C4F255ull,11},
        {0xE12F4482848FA2F0ull,0x14893C4D08619BECull,11},
        {0xE12F4482848FA2F0ull,0x4485E858BBC173A8ull,9},
        {0xEF0E19B166E9EA75ull,0xD58BE2A06833FAE1ull,4},
        {0xBBD9FF1CA5D2A49Eull,0x1A2B2C548832C4A5ull,7},
        {0x408CA39199C01041ull,0x9E393E5674A00503ull,9},
        {0x1F67CCE34252F110ull,0x461C8AC9F1FADEF7ull,9},
        {0x6B01094797BCB01Bull,0x3D0D3D2C9F8527BEull,9},
        {0xA6FF39AD88F92E30ull,0x7FF246710EB90E30ull,4},
        {0x408CA39199C01041ull,0x5C0F5EA40AFEE6CCull,10},
        {0x24A752FF1236C93Eull,0x2743EB1A2CE6DBD9ull,11},
        {0x24A752FF1236C93Eull,0x318B598C9CCBAA80ull,11},
        {0x24A752FF1236C93Eull,0x7B9070D31E2EA9D3ull,10},
        {0x24A752FF1236C93Eull,0x4F433AAB7C9B297Dull,6},
        {0x24A752FF1236C93Eull,0xC3C0321FEDC0B225ull,7},
        {0x24A752FF1236C93Eull,0xEFA6F49617EB0165ull,7},
        {0x24A752FF1236C93Eull,0x3BE16D6DAB38EC59ull,8},
        {0x24A752FF1236C93Eull,0x883D66ED23BD21ECull,11},
        {0x24A752FF1236C93Eull,0x54B895ACC5673694ull,10},
        {0x8ACF7AAA9CA51833ull,0xB994B31B816FDB77ull,1},
        {0x5EF7D3976A2B9F53ull,0x3A940D06F158F99Full,9},
        {0xA67094102B3B810Aull,0xD730066814D6E6F3ull,9},
        {0xA67094102B3B810Aull,0x9F781E6360A65514ull,9},
        {0x1B0C072A3A86CE60ull,0xBAD1922EB0997980ull,8},
        {0x0C9C861F0B07F49Bull,0xB3FCD145CDF460C1ull,5},
        {0x0C9C861F0B07F49Bull,0x1E9F04DCBABD7AE5ull,5},
        {0x0C9C861F0B07F49Bull,0x0D4F6E005F24DA71ull,7},
        {0x0C9C861F0B07F49Bull,0xDD13F86BD7D13E4Cull,6}}}) {
        try {
            auto capture=interleaved_capture(family[0],family[1],family[2]);
            if(is_refractive_material(family[0],family[1]))capture.shader_controls.emplace();
            auto packet=adapt_environment(std::move(capture));
            const auto check=[&](std::size_t offset,std::initializer_list<float> expected) {
                for(float x:expected) {float actual=0;std::memcpy(&actual,packet.vertices.data()+offset,4);offset+=4;
                    if(std::abs(actual-x)>1e-6f||!std::isfinite(actual))++failures;}
            };
            check(0,{-.5f,-.5f,.5f,1});
            if(family[0]==0x5EF7D3976A2B9F53ull){check(20,{1,2,3,4,5,6,7,8,9,10,11,12});check(68,{0,0,0,0});}
            if(family[0]==0xA67094102B3B810Aull||family[0]==0x1B0C072A3A86CE60ull)check(20,{1,2,3,4,5,6,7,8,9,10,0,0});
            if(family[0]==0x7490944DBC3D4B62ull||family[0]==0xF11494320624E15Cull||family[0]==0x65D8783091AD4366ull)check(20,{1,2,3,4,5,6,7,8});
            if(family[0]==0x8ACF7AAA9CA51833ull) {
                check(20,{1,2});check(84,{0,0,0,0});check(100,{0,0,0,0});
            } else if(family[0]==0x0C9C861F0B07F49Bull) {
                if(family[1]==0x0D4F6E005F24DA71ull)check(20,{1,2,3,4,5,6,7,8,9,10,11,12,13,14});
                else if(family[1]==0xDD13F86BD7D13E4Cull)check(20,{0,0,3,4,5,6,7,8,9,10,11,12,13,14});
                else if(family[1]==0xB3FCD145CDF460C1ull)check(20,{1,2,0,0,0,0,7,8,9,10,11,12,13,14});
                else check(20,{1,2,3,4,5,6,0,0,0,0,11,12,13,14});
                check(76,{1/std::sqrt(17.f),0,4/std::sqrt(17.f)});check(88,{4.5f,5,12.5f});
            } else if(family[0]==0xEF0E19B166E9EA75ull||family[0]==0x65D8783091AD4366ull||family[0]==0x73FCB3D9A8812F27ull||family[0]==0x5EF7D3976A2B9F53ull) {
                check(84,{1,0,4,0});check(100,{4.5f,5,12.5f,0});
            } else {
                check(84,{-4.f/9,8.f/9,1.f/9,4.5f});check(100,{2,1,0,5});check(116,{1,0,4,12.5f});
                if(family[0]==0xF11494320624E15Cull) {
                    check(60,{0,3,1});check(132,{-12/std::sqrt(154.f),-1/std::sqrt(154.f),3/std::sqrt(154.f),0});
                } else if(family[0]==0xACF273A52EE8AC9Aull || family[0]==0xF660E2C6F8C25B8Cull || (wide_material_texture_count(family[0],family[1])!=0&&family[0]!=0x206488F3A45E6EB8ull&&family[0]!=0xE12F4482848FA2F0ull)) {
                    check((family[0]==0xACF273A52EE8AC9Aull||family[0]==0xF660E2C6F8C25B8Cull)?44:68,{0,3,1});check(132,{-12/std::sqrt(154.f),-1/std::sqrt(154.f),3/std::sqrt(154.f),0});
                } else check(132,{0,0,0,0});
            }
        } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    }
    for(const auto family:std::array<std::array<std::uint64_t,3>,6>{{
        {{0xF660E2C6F8C25B8Cull,0x633E98AB4B7DC314ull,4}},
        {{0x24A752FF1236C93Eull,0x3BE16D6DAB38EC59ull,8}},
        {{0x24A752FF1236C93Eull,0xC3C0321FEDC0B225ull,7}},
        {{0x24A752FF1236C93Eull,0x883D66ED23BD21ECull,11}},
        {{0x0C9C861F0B07F49Bull,0x31D59E40C95A7A55ull,4}},
        {{0xACF273A52EE8AC9Aull,0x103EE3B9F99A45FEull,5}},
    }}) try {
        auto capture=interleaved_capture(family[0],family[1],family[2]);
        capture.blend_control=0x00010001;
        const auto opaque=adapt_environment(capture);
        if(opaque.blend || opaque.color_blend.source!=DrawPacket::BlendFactor::one ||
           opaque.color_blend.destination!=DrawPacket::BlendFactor::zero ||
           opaque.alpha_blend.source!=DrawPacket::BlendFactor::one ||
           opaque.alpha_blend.destination!=DrawPacket::BlendFactor::zero)++failures;
        capture.blend_control=0x07060706;
        const auto transparent=adapt_environment(capture);
        if(!transparent.blend || transparent.color_blend.source!=DrawPacket::BlendFactor::source_alpha ||
           transparent.color_blend.destination!=DrawPacket::BlendFactor::inverse_source_alpha ||
           transparent.alpha_blend.source!=DrawPacket::BlendFactor::source_alpha ||
           transparent.alpha_blend.destination!=DrawPacket::BlendFactor::inverse_source_alpha ||
           transparent.color_blend.operation!=DrawPacket::BlendOperation::add ||
           transparent.alpha_blend.operation!=DrawPacket::BlendOperation::add ||
           transparent.vertices!=opaque.vertices || transparent.indices!=opaque.indices ||
           transparent.depth_test!=opaque.depth_test || transparent.depth_write!=opaque.depth_write ||
           transparent.depth_compare!=opaque.depth_compare || transparent.alpha_test!=opaque.alpha_test)++failures;
        // Separate RGB/alpha channels and operations must come from the word,
        // not from a hardcoded source-alpha mode inferred from one capture.
        capture.blend_control=4u|(1u<<5)|(5u<<8)|(1u<<16)|(4u<<21)|(10u<<24);
        const auto separate=adapt_environment(capture);
        if(!separate.blend || separate.color_blend.source!=DrawPacket::BlendFactor::source_color ||
           separate.color_blend.destination!=DrawPacket::BlendFactor::inverse_source_color ||
           separate.color_blend.operation!=DrawPacket::BlendOperation::subtract ||
           separate.alpha_blend.source!=DrawPacket::BlendFactor::one ||
           separate.alpha_blend.destination!=DrawPacket::BlendFactor::destination_alpha ||
           separate.alpha_blend.operation!=DrawPacket::BlendOperation::reverse_subtract)++failures;
        for(uint32_t invalid:{0x07060702u,0x070607A6u}) {
            capture.blend_control=invalid;
            try {adapt_environment(capture);++failures;}
            catch(const Error&) {}
        }
        auto neighbor=interleaved_capture(0xACF273A52EE8AC9Aull,0x19F010CFC32DF232ull,5);
        neighbor.blend_control=0x07060706;
        if(adapt_environment(neighbor).blend)++failures;
    } catch(const std::exception& error) {std::cerr<<"F660/3BE1/C3C0/883D/31D5/103E blend state: "<<error.what()<<'\n';++failures;}
    for(const auto family:std::array<std::array<std::uint64_t,3>,6>{{
        {{0xF660E2C6F8C25B8Cull,0x633E98AB4B7DC314ull,4}},
        {{0x24A752FF1236C93Eull,0x3BE16D6DAB38EC59ull,8}},
        {{0x24A752FF1236C93Eull,0xC3C0321FEDC0B225ull,7}},
        {{0x24A752FF1236C93Eull,0x883D66ED23BD21ECull,11}},
        {{0x0C9C861F0B07F49Bull,0x31D59E40C95A7A55ull,4}},
        {{0xACF273A52EE8AC9Aull,0x103EE3B9F99A45FEull,5}},
    }}) try {
        // V2000/V2002 source state: CCW front/back cull, alpha>0, writable LE depth.
        // Opposite source windings must not both survive native preparation.
        auto capture=interleaved_capture(family[0],family[1],family[2]);
        capture.guest_indices={0,0,0,1,0,2,0x7f,0xff,0,0,0,2,0,1};
        capture.color_control=0x8700000c;
        capture.depth_control=0x708736;
        capture.alpha_reference_bits=0;
        capture.blend_control=0x07060706;
        const auto both=adapt_environment(capture);
        capture.raster_control=0x218002;
        const auto back_culled=adapt_environment(capture);
        if(!back_culled.alpha_test || back_culled.alpha_compare!=DrawPacket::Compare::greater ||
           back_culled.alpha_reference!=0 || !back_culled.depth_test || !back_culled.depth_write ||
           back_culled.depth_compare!=DrawPacket::Compare::less_equal || !back_culled.blend ||
           both.indices.size()!=6 || back_culled.indices.size()!=3 ||
           !std::equal(back_culled.vertices.begin(),back_culled.vertices.end(),both.vertices.begin()))++failures;
        capture.raster_control=0x218001;
        const auto front_culled=adapt_environment(capture);
        capture.raster_control=0x218006;
        const auto reversed_front=adapt_environment(capture);
        if(front_culled.indices.size()!=3 || reversed_front.vertices!=front_culled.vertices ||
           !std::equal(front_culled.vertices.begin(),front_culled.vertices.end(),both.vertices.begin()+3*148))++failures;
        capture.raster_control=0x218000;
        capture.alpha_reference_bits=std::bit_cast<uint32_t>(.375f);
        if(adapt_environment(capture).alpha_reference!=.375f)++failures;
        capture.alpha_reference_bits=0x3b808081; // Retained 3BE1 alpha reference, 1/255.
        if(std::bit_cast<uint32_t>(adapt_environment(capture).alpha_reference)!=0x3b808081)++failures;
        capture.alpha_reference_bits=0x3e949495; // C3C0 frame2100/order1418 threshold.
        if(std::bit_cast<uint32_t>(adapt_environment(capture).alpha_reference)!=0x3e949495)++failures;
        capture.alpha_reference_bits=0x3e48c8ca; // 883D frame2100/order1430 threshold.
        if(std::bit_cast<uint32_t>(adapt_environment(capture).alpha_reference)!=0x3e48c8ca)++failures;
        capture.color_control=0x87000004;
        if(adapt_environment(capture).alpha_test)++failures;
        for(const auto [function,expected]:std::array<std::pair<uint32_t,DrawPacket::Compare>,4>{{
                {1,DrawPacket::Compare::less},{3,DrawPacket::Compare::less_equal},
                {4,DrawPacket::Compare::greater},{7,DrawPacket::Compare::always}}}) {
            capture.depth_control=(0x708736u&~0x70u)|(function<<4);
            if(adapt_environment(capture).depth_compare!=expected)++failures;
        }
        capture.depth_control=0x708730;
        const auto depth_disabled=adapt_environment(capture);
        if(depth_disabled.depth_test || depth_disabled.depth_write)++failures;
        for(unsigned invalid=0;invalid<5;++invalid) {
            auto rejected=capture;
            if(invalid==0)rejected.raster_control=0x218100;
            if(invalid==1)rejected.color_control=0x8700000b; // Unsupported alpha <=.
            if(invalid==2)rejected.color_control=0x8700001c; // Alpha-to-coverage absent from ABI.
            if(invalid==3)rejected.depth_control|=1; // Stencil is not transported.
            if(invalid==4)rejected.depth_control=(rejected.depth_control&~0x70u)|0x20u;
            try {adapt_environment(rejected);++failures;}
            catch(const Error&) {}
        }
        capture.raster_control=0x218003;
        capture.mode_control=4;capture.clip_control=0x80000;capture.vte_control=0x43f;
        if(prepare_scene_environment_capture(capture,shader(),shader()))++failures;
        {
            // The left clip plane duplicates the first on-plane endpoint.
            // The first emitted fan triangle has zero area; the second is
            // a visible CCW triangle and must determine the polygon's facing.
            auto boundary=interleaved_capture(family[0],family[1],family[2]);
            boundary.mode_control=4;boundary.clip_control=0x80000;boundary.vte_control=0x43f;
            boundary.color_control=0x87000004;boundary.blend_control=0x00010001;
            constexpr std::array<std::array<float,3>,3> positions{{
                {{-1.f,0.f,.5f}},{{-2.f,-.5f,.5f}},{{0.f,-.5f,.5f}},
            }};
            const auto stride=family[0]==0x0C9C861F0B07F49Bull?48:gameplay_lit_vertex_stride(family[0]);
            for(size_t vertex=0;vertex<positions.size();++vertex) {
                std::vector<uint8_t> bytes;
                for(float value:positions[vertex])put_be(bytes,value);
                std::copy(bytes.begin(),bytes.end(),boundary.guest_vertices.begin()+vertex*stride);
            }
            const auto unculled_boundary=adapt_environment(boundary);
            boundary.raster_control=0x218002;
            const auto kept_boundary=prepare_scene_environment_capture(boundary,shader(),shader());
            if(!kept_boundary || kept_boundary->indices.size()!=6 || kept_boundary->vertices.size()!=6*148 ||
               kept_boundary->vertices!=unculled_boundary.vertices ||
               kept_boundary->indices!=unculled_boundary.indices)++failures;
            if(kept_boundary && kept_boundary->vertices.size()>=6*148) {
                constexpr std::array<std::array<float,4>,3> expected{{
                    {{-1.f,0.f,.5f,1.f}},{{-1.f,-.5f,.5f,1.f}},{{0.f,-.5f,.5f,1.f}},
                }};
                for(size_t vertex=0;vertex<expected.size();++vertex) {
                    std::array<float,4> actual{};
                    std::memcpy(actual.data(),kept_boundary->vertices.data()+(vertex+3)*148,sizeof(actual));
                    if(actual!=expected[vertex])++failures;
                }
            }
            for(const auto raster:{0x218001u,0x218006u}) {
                boundary.raster_control=raster;
                if(prepare_scene_environment_capture(boundary,shader(),shader()))++failures;
            }
            boundary.raster_control=0x218005;
            const auto reversed_kept=prepare_scene_environment_capture(boundary,shader(),shader());
            if(!reversed_kept || reversed_kept->vertices!=unculled_boundary.vertices ||
               reversed_kept->indices!=unculled_boundary.indices)++failures;
        }
        if(family[1]==0x3BE16D6DAB38EC59ull) {
            auto adjacent=interleaved_capture(0x24A752FF1236C93Eull,0xEFA6F49617EB0165ull,
                wide_material_texture_count(0x24A752FF1236C93Eull,0xEFA6F49617EB0165ull));
            const auto before=adapt_environment(adjacent);
            adjacent.raster_control=0x218003;adjacent.color_control=0x8700000c;
            adjacent.alpha_reference_bits=std::bit_cast<uint32_t>(.5f);
            adjacent.depth_control=0x700776;
            const auto after=adapt_environment(adjacent);
            if(after.alpha_test!=before.alpha_test || after.alpha_reference!=before.alpha_reference ||
               after.depth_compare!=before.depth_compare || after.vertices!=before.vertices ||
               after.indices!=before.indices)++failures;
        }
    } catch(const std::exception& error) {std::cerr<<"F660/3BE1/C3C0/883D/31D5/103E captured raster state: "<<error.what()<<'\n';++failures;}
    try {
        auto capture=interleaved_capture(0xACF273A52EE8AC9Aull,0x103EE3B9F99A45FEull,5);
        capture.frame=2100;capture.depth_control=0x708736;capture.raster_control=0x218002;
        capture.mode_control=4;capture.clip_control=0x80000;capture.vte_control=0x43f;
        // Exact source cohorts independently vary alpha/ref, blending and cull.
        for(const auto& cohort:std::array<std::array<uint32_t,5>,5>{{
                {{606,0x87000004,0,0x218002,0x00010001}},
                {{117,0x8700000c,0,0x218002,0x00010001}},
                {{912,0x8700000c,0x3f48c8ca,0x218002,0x00010001}},
                {{1483,0x8700000c,0x3ec8c8ca,0x218000,0x07060706}},
                {{1550,0x8700000c,0x3c40c0c2,0x218000,0x07060706}},
            }}) {
            capture.order=cohort[0];capture.color_control=cohort[1];capture.alpha_reference_bits=cohort[2];
            capture.raster_control=cohort[3];capture.blend_control=cohort[4];
            const auto packet=adapt_environment(capture);
            if(packet.frame_id!=2100 || packet.draw_id!=cohort[0] ||
               packet.alpha_test!=bool(cohort[1]&8) || packet.alpha_compare!=DrawPacket::Compare::greater ||
               std::bit_cast<uint32_t>(packet.alpha_reference)!=cohort[2] ||
               packet.blend!=(cohort[4]!=0x00010001) || !packet.depth_test || !packet.depth_write ||
               packet.depth_compare!=DrawPacket::Compare::less_equal)++failures;
        }
        // Source winding is decided before the native NDC tail, even when an
        // axis reflection in that tail reverses the stored packet's winding.
        capture.color_control=0x87000004;capture.blend_control=0x00010001;
        capture.guest_indices={0,0,0,1,0,2,0x7f,0xff,0,0,0,2,0,1};
        capture.ndc_scale={-.5f,2.f,.75f};capture.ndc_offset={.125f,-.25f,.125f};
        capture.raster_control=0x218000;
        const auto both=adapt_environment(capture);
        for(unsigned bits=0;bits<8;++bits) {
            capture.raster_control=0x218000|bits;
            const auto packet=prepare_scene_environment_capture(capture,shader(),shader());
            const auto cull=bits&3u;
            if(cull==3) {if(packet)++failures;continue;}
            if(!packet) {++failures;continue;}
            if(cull==0) {
                if(packet->vertices!=both.vertices || packet->indices!=both.indices)++failures;
            } else {
                const bool keep_ccw=(bits&4u)?cull==1:cull==2;
                if(packet->vertices.size()!=3*148 || packet->indices!=std::vector<uint32_t>{0,1,2} ||
                   !std::equal(packet->vertices.begin(),packet->vertices.end(),
                       both.vertices.begin()+(keep_ccw?0:3*148)))++failures;
            }
        }
        // An entirely back-facing draw yields a qualified no-op. Its owned
        // texture may still be used by later draws: archive interning must
        // introduce the payload at the first packet actually serialized.
        capture.order=1700;capture.raster_control=0x218002;capture.guest_indices={0,0,0,2,0,1};
        capture.viewport={0,0,4,4,0,1};
        const auto payload=std::make_shared<const std::vector<uint8_t>>(
            std::initializer_list<uint8_t>{17,31,127,255});
        for(auto& texture:capture.textures){texture.rgba.clear();texture.shared_rgba=payload;}
        PreparedTitleFrame frame;
        if(auto packet=prepare_scene_environment_capture(capture,shader(),shader())) {
            ++failures;frame.scene.push_back(std::move(*packet));
        }
        for(unsigned invalid=0;invalid<3;++invalid) {
            auto rejected=capture;
            if(invalid==0)rejected.mode_control=5;
            if(invalid==1)rejected.clip_control^=1;
            if(invalid==2)rejected.vte_control^=1;
            try {prepare_scene_environment_capture(rejected,shader(),shader());++failures;}
            catch(const Error&) {}
        }
        for(uint64_t order:{1701u,1702u}) {
            capture.order=order;capture.raster_control=0x218000;
            frame.scene.push_back(adapt_environment(capture));
        }
        const auto archive=std::filesystem::path(path.string()+"-103e.ntf");
        Cleanup archive_cleanup{archive};
        save_title_frame_archive(frame,archive);
        const auto restored=load_title_frame_archive(archive);
        if(restored.scene.size()!=2)++failures;
        else {
            const auto& first=restored.scene[0];const auto& second=restored.scene[1];
            if(first.draw_id!=1701 || second.draw_id!=1702 ||
               !first.textures[0].shared_rgba || first.textures[0].shared_rgba!=second.textures[0].shared_rgba ||
               !std::ranges::equal(first.textures[0].bytes(),*payload) ||
               first.vertices!=frame.scene[0].vertices || second.vertices!=frame.scene[1].vertices)++failures;
        }
        // 19F0 shares ACF's vertex layout, but has no new state qualification.
        auto neighbor=interleaved_capture(0xACF273A52EE8AC9Aull,0x19F010CFC32DF232ull,5);
        const auto before=adapt_environment(neighbor);
        neighbor.raster_control=0x218003;neighbor.color_control=0x8700000c;
        neighbor.alpha_reference_bits=0x3f48c8ca;neighbor.depth_control=0x700776;
        neighbor.blend_control=0x07060706;
        const auto after=adapt_environment(neighbor);
        if(after.alpha_test!=before.alpha_test || after.alpha_reference!=before.alpha_reference ||
           after.depth_compare!=before.depth_compare || after.blend!=before.blend ||
           after.vertices!=before.vertices || after.indices!=before.indices)++failures;
    } catch(const std::exception& error) {std::cerr<<"103E captured cohorts and cull ownership: "<<error.what()<<'\n';++failures;}
    try {
        auto capture=interleaved_capture(0x0C9C861F0B07F49Bull,0x31D59E40C95A7A55ull,4);
        capture.frame=2100;capture.depth_control=0x708736;capture.color_control=0x8700000c;
        capture.blend_control=0x00010001;
        const auto front=adapt_environment(capture);
        // Clean frame2100 has four state cohorts. Order1026 is explicitly
        // unculled and opaque; the other cohorts retain source-alpha blending.
        for(const auto& cohort:std::array<std::array<uint32_t,4>,4>{{
                {{1026,0x3f169697,0x218000,0x00010001}},
                {{1420,0x3b808081,0x218002,0x07060706}},
                {{1436,0x3ea0a0a1,0x218002,0x07060706}},
                {{1475,0,0x218002,0x07060706}},
            }}) {
            capture.order=cohort[0];capture.alpha_reference_bits=cohort[1];
            capture.raster_control=cohort[2];capture.blend_control=cohort[3];
            const auto packet=adapt_environment(capture);
            if(packet.frame_id!=2100 || packet.draw_id!=cohort[0] || !packet.alpha_test ||
               packet.alpha_compare!=DrawPacket::Compare::greater ||
               std::bit_cast<uint32_t>(packet.alpha_reference)!=cohort[1] ||
               packet.blend!=(cohort[3]!=0x00010001) ||
               packet.vertices!=front.vertices || packet.indices!=front.indices ||
               !packet.depth_test || !packet.depth_write ||
               packet.depth_compare!=DrawPacket::Compare::less_equal)++failures;
        }
        // Order1457 has only back-facing source triangles: ordinary back cull
        // must yield a qualified no-op even without the cull-both bit pattern.
        capture.order=1457;capture.mode_control=4;capture.clip_control=0x80000;capture.vte_control=0x43f;
        capture.guest_indices={0,0,0,2,0,1};
        if(prepare_scene_environment_capture(capture,shader(),shader()))++failures;
        for(unsigned invalid=0;invalid<3;++invalid) {
            auto rejected=capture;
            if(invalid==0)rejected.mode_control=5;
            if(invalid==1)rejected.clip_control^=1;
            if(invalid==2)rejected.vte_control^=1;
            try {prepare_scene_environment_capture(rejected,shader(),shader());++failures;}
            catch(const Error&) {}
        }
        capture.raster_control=0x218000;
        if(!prepare_scene_environment_capture(capture,shader(),shader()))++failures;
        // The other pixel programs sharing this vertex source retain their
        // prior state contract and geometry; this is not a vertex-family gate.
        auto neighbor=interleaved_capture(0x0C9C861F0B07F49Bull,0x1E9F04DCBABD7AE5ull,5);
        const auto before=adapt_environment(neighbor);
        neighbor.raster_control=0x218003;neighbor.color_control=0x8700000c;
        neighbor.alpha_reference_bits=0x3ea0a0a1;neighbor.depth_control=0x700776;
        const auto after=adapt_environment(neighbor);
        if(after.alpha_test!=before.alpha_test || after.alpha_reference!=before.alpha_reference ||
           after.depth_compare!=before.depth_compare || after.blend!=before.blend ||
           after.vertices!=before.vertices || after.indices!=before.indices)++failures;
    } catch(const std::exception& error) {std::cerr<<"31D5 captured cohorts: "<<error.what()<<'\n';++failures;}
    try {
        auto capture=interleaved_capture(0x8066E5BA7C82AB10ull,0x6F1D519B2934E7E7ull,5);
        capture.mode_control=4;capture.clip_control=0x80000;capture.vte_control=0x43f;
        capture.depth_control=0x708736;capture.color_control=0x87000004;capture.blend_control=0x00010001;
        capture.guest_indices={0,0,0,1,0,2,0x7f,0xff,0,0,0,2,0,1};
        const auto both=adapt_environment(capture);
        if(both.indices.size()!=6 || both.vertices.size()!=6*148)++failures;
        // Every source cull/winding combination is independent of the native
        // Y flip. The first source triangle is CCW, the second is CW.
        for(unsigned bits=0;bits<8;++bits) {
            capture.raster_control=0x218000|bits;
            const auto packet=prepare_scene_environment_capture(capture,shader(),shader());
            const unsigned cull=bits&3u;
            if(cull==3) {if(packet)++failures;continue;}
            if(!packet) {++failures;continue;}
            if(packet->alpha_test || packet->blend || !packet->depth_test || !packet->depth_write ||
               packet->depth_compare!=DrawPacket::Compare::less_equal)++failures;
            if(cull==0) {
                if(packet->vertices!=both.vertices || packet->indices!=both.indices)++failures;
            } else {
                const bool keep_ccw=(bits&4u)?cull==1:cull==2;
                if(packet->indices!=std::vector<uint32_t>{0,1,2} || packet->vertices.size()!=3*148 ||
                   !std::equal(packet->vertices.begin(),packet->vertices.end(),
                       both.vertices.begin()+(keep_ccw?0:3*148)))++failures;
            }
        }
        for(uint32_t raster:{0u,0x218008u,0x218100u}) {
            auto rejected=capture;rejected.raster_control=raster;
            try {prepare_scene_environment_capture(rejected,shader(),shader());++failures;}
            catch(const Error&) {}
        }
        auto back_only=capture;back_only.guest_indices={0,0,0,2,0,1};back_only.raster_control=0x218002;
        if(prepare_scene_environment_capture(back_only,shader(),shader()))++failures;
        back_only.mode_control=5;
        try {prepare_scene_environment_capture(back_only,shader(),shader());++failures;}
        catch(const Error&) {} // A whole-draw cull still needs the qualified convention.
        back_only.mode_control=4;back_only.raster_control=0x218000;
        const auto retained_back=prepare_scene_environment_capture(back_only,shader(),shader());
        if(!retained_back || retained_back->indices.size()!=3)++failures;
        // The correction does not broaden alpha, blend, or depth admission.
        capture.raster_control=0x218000;capture.color_control=0x8700000c;
        capture.alpha_reference_bits=std::bit_cast<uint32_t>(.5f);
        capture.blend_control=0x07060706;capture.depth_control=0x700776;
        const auto same_state=adapt_environment(capture);
        if(same_state.alpha_test!=both.alpha_test || same_state.alpha_reference!=both.alpha_reference ||
           same_state.blend!=both.blend || same_state.depth_compare!=both.depth_compare ||
           same_state.vertices!=both.vertices || same_state.indices!=both.indices)++failures;
        // Clipping duplicates the first left-plane endpoint. The second fan
        // triangle has positive source area and must keep the entire polygon.
        auto boundary=interleaved_capture(0x8066E5BA7C82AB10ull,0x6F1D519B2934E7E7ull,5);
        boundary.mode_control=4;boundary.clip_control=0x80000;boundary.vte_control=0x43f;
        constexpr std::array<std::array<float,3>,3> positions{{
            {{-1.f,0.f,.5f}},{{-2.f,-.5f,.5f}},{{0.f,-.5f,.5f}},
        }};
        for(size_t vertex=0;vertex<positions.size();++vertex) {
            std::vector<uint8_t> bytes;
            for(float value:positions[vertex])put_be(bytes,value);
            std::copy(bytes.begin(),bytes.end(),boundary.guest_vertices.begin()+vertex*36);
        }
        const auto unculled=adapt_environment(boundary);
        for(uint32_t raster:{0x218002u,0x218005u}) {
            boundary.raster_control=raster;
            const auto kept=prepare_scene_environment_capture(boundary,shader(),shader());
            if(!kept || kept->vertices.size()!=6*148 || kept->indices.size()!=6 ||
               kept->vertices!=unculled.vertices || kept->indices!=unculled.indices)++failures;
            if(kept && kept->vertices.size()>=6*148) {
                constexpr std::array<std::array<float,4>,3> expected{{
                    {{-1.f,0.f,.5f,1.f}},{{-1.f,-.5f,.5f,1.f}},{{0.f,-.5f,.5f,1.f}},
                }};
                for(size_t vertex=0;vertex<expected.size();++vertex) {
                    std::array<float,4> actual{};
                    std::memcpy(actual.data(),kept->vertices.data()+(vertex+3)*148,sizeof(actual));
                    if(actual!=expected[vertex])++failures;
                }
            }
        }
        for(uint32_t raster:{0x218001u,0x218003u,0x218006u,0x218007u}) {
            boundary.raster_control=raster;
            if(prepare_scene_environment_capture(boundary,shader(),shader()))++failures;
        }
        // F287 shares the cross-lit path but has no new raster qualification.
        auto neighbor=interleaved_capture(0x117ED964325D72C4ull,0xF287432F20C05BE2ull,5);
        const auto before=adapt_environment(neighbor);
        for(uint32_t raster:{0x218003u,0x218100u}) {
            neighbor.raster_control=raster;
            const auto after=adapt_environment(neighbor);
            if(after.vertices!=before.vertices || after.indices!=before.indices ||
               after.alpha_test!=before.alpha_test || after.blend!=before.blend ||
               after.depth_compare!=before.depth_compare)++failures;
        }
    } catch(const std::exception& error) {std::cerr<<"6F1D source culling: "<<error.what()<<'\n';++failures;}
    try {
        auto capture=interleaved_capture(0xF11494320624E15Cull,0xC81B64DF30BCF07Dull,6);
        capture.raster_control=0x218000;
        capture.color_control=0x8700000c;
        capture.alpha_reference_bits=std::bit_cast<std::uint32_t>(0.3921569f);
        capture.blend_control=0x00010001;
        const auto packet=adapt_environment(capture);
        if(!packet.alpha_test || packet.alpha_compare!=DrawPacket::Compare::greater ||
           std::bit_cast<std::uint32_t>(packet.alpha_reference)!=capture.alpha_reference_bits || packet.blend)
            ++failures;
        capture.color_control=0x87000004;
        if(adapt_environment(capture).alpha_test)++failures;
        capture.color_control=0x8700000b;
        try {adapt_environment(capture);++failures;}
        catch(const Error&) {}
        auto mixed=interleaved_capture(0xF11494320624E15Cull,0xC81B64DF30BCF07Dull,6);
        mixed.raster_control=0x218000;
        mixed.guest_indices={0,0,0,1,0,2,0x7f,0xff,0,0,0,2,0,1};
        const auto both=adapt_environment(mixed);
        mixed.raster_control=0x218002;
        const auto back_culled=adapt_environment(mixed);
        mixed.raster_control=0x218001;
        const auto front_culled=adapt_environment(mixed);
        if(both.indices.size()!=6 || back_culled.indices.size()!=3 || front_culled.indices.size()!=3 ||
           both.vertices.size()!=6*148 || back_culled.vertices.size()!=3*148 ||
           front_culled.vertices.size()!=3*148 ||
           !std::equal(back_culled.vertices.begin(),back_culled.vertices.end(),both.vertices.begin()) ||
           !std::equal(front_culled.vertices.begin(),front_culled.vertices.end(),both.vertices.begin()+3*148))++failures;
        mixed.raster_control=0x218100;
        try {adapt_environment(mixed);++failures;}
        catch(const Error&) {}
    } catch(const std::exception& error) {std::cerr<<"F114 foliage state: "<<error.what()<<'\n';++failures;}
    try {
        auto capture=interleaved_capture(0x117ED964325D72C4ull,0xB6CC68F1C11CCFBEull,3);
        const auto expected=adapt_environment(capture);
        TitleShaderResources layout;TitleVertexFetch d;d.fetch=95;d.stride_words=11;
        d.format=57;d.is_signed=true;d.swizzle={0,1,2,7};layout.fetches.push_back(d);
        for(const auto [offset,format]:std::array<std::pair<int32_t,uint32_t>,8>{{
            {3,16},{4,16},{5,6},{6,31},{7,31},{8,31},{9,31},{10,31}}}) {
            d.offset_words=offset;d.format=format;d.is_signed=format!=6;d.is_normalized=format!=31;
            layout.fetches.push_back(d);
        }
        capture.native_positions=prepare_title_scene_positions(layout,capture.guest_vertices,2);
        capture.native_attributes=prepare_title_scene_attributes(layout,
            {std::span<const uint8_t>{},capture.guest_vertices},{0,2});
        std::fill(capture.guest_vertices.begin(),capture.guest_vertices.end(),0);
        const auto owned=adapt_environment(capture);
        if(owned.vertices!=expected.vertices || owned.indices!=expected.indices)++failures;
    } catch(const std::exception& error) {std::cerr<<"owned 117E/B6CC: "<<error.what()<<'\n';++failures;}
    try {
        auto capture=interleaved_capture(0x65D8783091AD4366ull,0x0AF2B9D7B734C549ull,6);
        const auto expected=adapt_environment(capture);
        TitleShaderResources layout;TitleVertexFetch d;d.fetch=95;d.stride_words=9;
        d.format=57;d.is_signed=true;d.swizzle={0,1,2,7};layout.fetches.push_back(d);
        for(const auto [offset,format]:std::array<std::pair<int32_t,uint32_t>,6>{{
            {3,16},{4,6},{5,31},{6,31},{7,31},{8,31}}}) {
            d.offset_words=offset;d.format=format;d.is_signed=format!=6;d.is_normalized=format!=31;
            layout.fetches.push_back(d);
        }
        capture.native_positions=prepare_title_scene_positions(layout,capture.guest_vertices,2);
        capture.native_attributes=prepare_title_scene_attributes(layout,
            {std::span<const uint8_t>{},capture.guest_vertices},{0,2});
        std::fill(capture.guest_vertices.begin(),capture.guest_vertices.end(),0);
        const auto owned=adapt_environment(capture);
        if(owned.vertices!=expected.vertices || owned.indices!=expected.indices)++failures;
    } catch(const std::exception& error) {std::cerr<<"owned 65D8/0AF2: "<<error.what()<<'\n';++failures;}
    try {
        auto capture=interleaved_capture(0x1B0C072A3A86CE60ull,0xBAD1922EB0997980ull,8);
        const auto expected=adapt_environment(capture);
        TitleShaderResources layout;TitleVertexFetch d;d.fetch=95;d.stride_words=12;
        d.format=57;d.is_signed=true;d.swizzle={0,1,2,7};layout.fetches.push_back(d);
        for(const auto [offset,format]:std::array<std::pair<int32_t,uint32_t>,9>{{
            {3,16},{4,16},{5,16},{6,6},{7,31},{8,31},{9,31},{10,31},{11,31}}}) {
            d.offset_words=offset;d.format=format;d.is_signed=format!=6;d.is_normalized=format!=31;
            layout.fetches.push_back(d);
        }
        capture.native_positions=prepare_title_scene_positions(layout,capture.guest_vertices,2);
        capture.native_attributes=prepare_title_scene_attributes(layout,
            {std::span<const uint8_t>{},capture.guest_vertices},{0,2});
        std::fill(capture.guest_vertices.begin(),capture.guest_vertices.end(),0);
        const auto owned=adapt_environment(capture);
        if(owned.vertices!=expected.vertices || owned.indices!=expected.indices)++failures;
    } catch(const std::exception& error) {std::cerr<<"owned 1B0C/BAD1: "<<error.what()<<'\n';++failures;}
    try {
        // The colour offset is the format-6 fetch's offset. The block's comment has said so
        // for a while and the code did not: only format 31 was derived, so shape_color_offset
        // kept its initialiser and the whole family read the colour at byte 0, where the
        // position fetch sits. The reader refuses a location no field declares, so this
        // fixture refused rather than returning the wrong colour - 806 times in factory for
        // this stride and 27 for 96b14afd's 48, whose colour is at 16 instead of 20.
        //
        // The fixture writes position at 0, two packed words, the colour at 20 and the uv
        // pairs from 24, which is this vertex's real declaration, so the refusal it produces
        // without the fix is the live one and not a fixture artefact.
        //
        // Both sides of the comparison carry the declaration. They cannot both be the
        // no-declaration adapt: that path has no field to read, so shape_color_offset is 0
        // there and the two would differ by exactly the bug under test. The claim is instead
        // that zeroing the captured stream changes nothing - the vertices can then only come
        // from the declaration, so a reader that consults the raw bytes and a block that
        // never reaches the reader both fail here.
        auto capture=interleaved_capture(0x9D204F4DF91FAB64ull,0xE7C940809440D31Full,7);
        TitleShaderResources layout;TitleVertexFetch d;d.fetch=95;d.stride_words=10;
        d.format=57;d.is_signed=true;d.swizzle={0,1,2,7};layout.fetches.push_back(d);
        for(const auto [offset,format]:std::array<std::pair<int32_t,uint32_t>,7>{{
            {3,16},{4,16},{5,6},{6,31},{7,31},{8,31},{9,31}}}) {
            d.offset_words=offset;d.format=format;d.is_signed=format!=6;d.is_normalized=format!=31;
            layout.fetches.push_back(d);
        }
        capture.native_positions=prepare_title_scene_positions(layout,capture.guest_vertices,2);
        capture.native_attributes=prepare_title_scene_attributes(layout,
            {std::span<const uint8_t>{},capture.guest_vertices},{0,2});
        const auto expected=adapt_environment(capture);
        std::fill(capture.guest_vertices.begin(),capture.guest_vertices.end(),0);
        const auto owned=adapt_environment(capture);
        if(owned.vertices!=expected.vertices || owned.indices!=expected.indices)++failures;
        shape_color_offset_cases+=1;
    } catch(const std::exception& error) {std::cerr<<"owned 9D20/E7C9: "<<error.what()<<'\n';++failures;}
    try {
        auto capture=interleaved_capture(0x0C9C861F0B07F49Bull,0xB6CE960981B58CC2ull,3);
        for(std::size_t vertex=0;vertex<3;++vertex)for(std::size_t offset=24;offset<40;offset+=2) {
            capture.guest_vertices[vertex*48+offset]=0x7e;capture.guest_vertices[vertex*48+offset+1]=0;
        }
        auto packet=adapt_environment(capture);
        for(std::size_t offset=28;offset<60;offset+=4) {float value=1;std::memcpy(&value,packet.vertices.data()+offset,4);if(value!=0)++failures;}
        check_extended_uv(capture,20,20);
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto capture=interleaved_capture(0x0C9C861F0B07F49Bull,0xB3FCD145CDF460C1ull,5);
        capture.color_control=0xc;capture.alpha_reference_bits=std::bit_cast<uint32_t>(.5f);
        for(size_t vertex=0;vertex<3;++vertex)for(size_t offset=24;offset<32;offset+=2) {
            capture.guest_vertices[vertex*48+offset]=0x7e;capture.guest_vertices[vertex*48+offset+1]=0;
        }
        const auto packet=adapt_environment(capture);
        if(!packet.alpha_test || packet.alpha_compare!=DrawPacket::Compare::greater || packet.alpha_reference!=.5f)++failures;
        for(size_t offset=28;offset<44;offset+=4){float value=1;std::memcpy(&value,packet.vertices.data()+offset,4);if(value!=0)++failures;}
        for(unsigned variant=0;variant<7;++variant) {
            auto invalid=capture;
            if(variant<5){invalid.textures[variant].dimension=TexturePacket::Dimension::cube;invalid.textures[variant].rgba.resize(24);}
            else if(variant==5)invalid.color_control=0xb;
            else {check_extended_uv(capture,32,44);continue;}
            try{adapt_environment(invalid);std::cerr<<"no refusal at line "<<__LINE__<<"\n";++failures;}catch(const Error&){}
        }
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    for(const auto& family:std::array{std::pair{0xB6CE960981B58CC2ull,3u},std::pair{0xDD13F86BD7D13E4Cull,6u}}) try {
        auto capture=interleaved_capture(0x0C9C861F0B07F49Bull,family.first,family.second);
        const auto baseline=adapt_environment(capture);
        for(bool enabled:{false,true})for(float reference:{0.f,50.f/255.f,100.f/255.f,210.f/255.f,1.f}) {
            capture.color_control=enabled?0x8700000c:0x87000004;
            capture.alpha_reference_bits=std::bit_cast<uint32_t>(reference);
            const auto packet=adapt_environment(capture);
            if(packet.alpha_test!=enabled || packet.alpha_reference!=reference ||
               packet.alpha_compare!=(enabled?DrawPacket::Compare::greater:DrawPacket::Compare::always) ||
               packet.vertices!=baseline.vertices || packet.indices!=baseline.indices ||
               packet.depth_compare!=baseline.depth_compare || packet.blend!=baseline.blend)++failures;
        }
        for(uint32_t comparison:{0u,1u,2u,3u,5u,6u,7u}) {
            capture.color_control=0x87000008|comparison;
            try {adapt_environment(capture);++failures;}catch(const Error&) {}
        }
    } catch(const std::exception& error) {std::cerr<<"Gameplay alpha state: "<<error.what()<<'\n';++failures;}
    for(const auto& family:std::array{std::pair{0xB6CE960981B58CC2ull,3u},std::pair{0xDD13F86BD7D13E4Cull,6u},
                                    std::pair{0xAA31CCA7AFF6A6C5ull,4u},std::pair{0x289AC59C92E69231ull,4u}}) try {
        const bool aa31=family.first==0xAA31CCA7AFF6A6C5ull;
        const bool material_289a=family.first==0x289AC59C92E69231ull;
        const uint64_t vertex=aa31?0xEF0E19B166E9EA75ull:material_289a?0x117ED964325D72C4ull:0x0C9C861F0B07F49Bull;
        auto capture=interleaved_capture(vertex,family.first,family.second);
        capture.mode_control=4;capture.clip_control=0x80000;capture.vte_control=0x43f;
        capture.guest_indices={0,0,0,1,0,2,0x7f,0xff,0,0,0,2,0,1};
        for(float x_scale:{1.f,-1.f}) {
            capture.ndc_scale[0]=x_scale;capture.raster_control=0x218000;
            const auto both=adapt_environment(capture);
            if(both.vertices.size()!=6*148 || both.indices.size()!=6)++failures;
            for(unsigned bits=0;bits<8;++bits) {
                capture.raster_control=0x218000|bits;
                const auto packet=prepare_scene_environment_capture(capture,shader(),shader());
                const auto cull=bits&3u;
                if(cull==3) {if(packet)++failures;continue;}
                if(!packet){++failures;continue;}
                if(packet->alpha_test!=both.alpha_test || packet->alpha_reference!=both.alpha_reference ||
                   packet->depth_compare!=both.depth_compare || packet->blend!=both.blend)++failures;
                if(!cull) {
                    if(packet->vertices!=both.vertices || packet->indices!=both.indices)++failures;
                } else {
                    const bool keep_ccw=(bits&4u)?cull==1:cull==2;
                    if(packet->indices!=std::vector<uint32_t>{0,1,2} || packet->vertices.size()!=3*148 ||
                       !std::equal(packet->vertices.begin(),packet->vertices.end(),both.vertices.begin()+(keep_ccw?0:3*148)))++failures;
                }
            }
        }
        for(uint32_t raster:{0u,0x218008u,0x218100u}) {
            auto invalid=capture;invalid.raster_control=raster;
            try{prepare_scene_environment_capture(invalid,shader(),shader());++failures;}catch(const Error&){}
        }
        auto back=capture;back.raster_control=0x218002;back.guest_indices={0,0,0,2,0,1};
        if(prepare_scene_environment_capture(back,shader(),shader()))++failures;
        back.mode_control=5;
        try{prepare_scene_environment_capture(back,shader(),shader());++failures;}catch(const Error&){}
        auto boundary=interleaved_capture(vertex,family.first,family.second);
        boundary.mode_control=4;boundary.clip_control=0x80000;boundary.vte_control=0x43f;
        const std::array<std::array<float,3>,3> positions{{{{-1,0,.5f}},{{-2,-.5f,.5f}},{{0,-.5f,.5f}}}};
        for(size_t vertex=0;vertex<3;++vertex) {
            std::vector<uint8_t> bytes;for(float value:positions[vertex])put_be(bytes,value);
            std::copy(bytes.begin(),bytes.end(),boundary.guest_vertices.begin()+vertex*(aa31?32:material_289a?44:48));
        }
        const auto unclipped=adapt_environment(boundary);
        for(uint32_t raster:{0x218002u,0x218005u}) {
            boundary.raster_control=raster;const auto kept=prepare_scene_environment_capture(boundary,shader(),shader());
            if(!kept || kept->indices.size()!=6 || kept->vertices!=unclipped.vertices || kept->indices!=unclipped.indices)++failures;
        }
        for(uint32_t raster:{0x218001u,0x218003u,0x218006u,0x218007u}) {
            boundary.raster_control=raster;if(prepare_scene_environment_capture(boundary,shader(),shader()))++failures;
        }
        if(aa31) {
            // D58B shares the vertex path but has no new raster qualification.
            auto neighbor=interleaved_capture(vertex,0xD58BE2A06833FAE1ull,4);
            const auto before=adapt_environment(neighbor);
            for(uint32_t raster:{0x218003u,0x218100u}) {
                neighbor.raster_control=raster;
                const auto after=adapt_environment(neighbor);
                if(after.vertices!=before.vertices || after.indices!=before.indices)++failures;
            }
        }
        if(material_289a) {
            // The shared 117E vertex path does not qualify these other pairs.
            for(const auto& neighbor_family:std::array{std::pair{0x227EEA26D1AC808Dull,4u},
                    std::pair{0xB6CC68F1C11CCFBEull,3u},std::pair{0xF287432F20C05BE2ull,5u}}) {
                auto neighbor=interleaved_capture(vertex,neighbor_family.first,neighbor_family.second);
                const auto before=adapt_environment(neighbor);
                for(uint32_t raster:{0x218003u,0x218100u}) {
                    neighbor.raster_control=raster;
                    const auto after=adapt_environment(neighbor);
                    if(after.vertices!=before.vertices || after.indices!=before.indices)++failures;
                }
            }
        }
    } catch(const std::exception& error) {std::cerr<<"Gameplay source culling: "<<error.what()<<'\n';++failures;}
    try {
        auto capture=interleaved_capture(0x0C9C861F0B07F49Bull,0xDD13F86BD7D13E4Cull,6);
        capture.depth_control=0x708736;capture.color_control=0x8700000c;capture.blend_control=0x07060706;
        for(size_t vertex=0;vertex<3;++vertex)for(size_t offset=20;offset<24;offset+=2) {
            capture.guest_vertices[vertex*48+offset]=0x7e;capture.guest_vertices[vertex*48+offset+1]=0;
        }
        const auto packet=adapt_environment(capture);
        if(packet.textures.size()!=6 || !packet.blend || !packet.alpha_test ||
           packet.alpha_compare!=DrawPacket::Compare::greater || packet.alpha_reference!=0 ||
           packet.depth_compare!=DrawPacket::Compare::less_equal)++failures;
        for(size_t offset=20;offset<28;offset+=4) {
            float value=1;std::memcpy(&value,packet.vertices.data()+offset,4);if(value!=0)++failures;
        }
        for(size_t slot=0;slot<6;++slot) {
            auto invalid=capture;invalid.textures[slot].dimension=TexturePacket::Dimension::cube;
            invalid.textures[slot].rgba.resize(24);
            try{adapt_environment(invalid);std::cerr<<"no refusal at line "<<__LINE__<<"\n";++failures;}catch(const Error&){}
        }
        auto missing=capture;missing.textures.pop_back();
        try{adapt_environment(missing);std::cerr<<"no refusal at line "<<__LINE__<<"\n";++failures;}catch(const Error&){}
    } catch(const std::exception& error) {std::cerr<<"DD13 six-layer: "<<error.what()<<'\n';++failures;}
    try {
        auto capture=interleaved_capture(0xE12F4482848FA2F0ull,0x4485E858BBC173A8ull,9);
        capture.depth_control=0x708736;
        const auto packet=adapt_environment(capture);
        if(packet.textures.size()!=9 || packet.textures[3].dimension!=TexturePacket::Dimension::cube ||
           packet.depth_compare!=DrawPacket::Compare::less_equal ||
           wide_material_texture_count(capture.vertex_shader_hash,capture.pixel_shader_hash)!=9 ||
           wide_material_source_texture_mask(capture.vertex_shader_hash,capture.pixel_shader_hash)!=0x01ffu)++failures;
        for(size_t slot=0;slot<9;++slot)
            expect_dimension_repair(capture,slot,failures);
        auto missing=capture;missing.textures.pop_back();
        try{adapt_environment(missing);std::cerr<<"no refusal at line "<<__LINE__<<"\n";++failures;}catch(const Error&){}
    } catch(const std::exception& error) {std::cerr<<"4485 cube material: "<<error.what()<<'\n';++failures;}
    try {
        auto capture=interleaved_capture(0x5EF7D3976A2B9F53ull,0x3A940D06F158F99Full,9);
        capture.color_control=0xc;capture.alpha_reference_bits=std::bit_cast<uint32_t>(.5f);
        capture.blend_control=0x07060706;capture.depth_control=(capture.depth_control&~0x70u)|0x10u;
        const auto packet=adapt_environment(capture);
        if(!packet.alpha_test || packet.alpha_compare!=DrawPacket::Compare::greater || packet.alpha_reference!=.5f ||
           packet.depth_compare!=DrawPacket::Compare::less || !packet.blend ||
           packet.color_blend.source!=DrawPacket::BlendFactor::source_alpha)++failures;
        for(unsigned variant=0;variant<16;++variant) {
            auto invalid=capture;
            if(variant<9){expect_dimension_repair(capture,variant,failures);continue;}
            if(variant==9)invalid.color_control=0xb;
            else {check_extended_uv(capture,20+(variant-10)*4,20+(variant-10)*8);continue;}
            try{adapt_environment(invalid);std::cerr<<"expected a refusal for variant "<<variant<<"\n";++failures;}catch(const Error&){}
        }
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto capture=interleaved_capture(0x8ACF7AAA9CA51833ull,0xB994B31B816FDB77ull,1);
        capture.color_control=0xc;capture.alpha_reference_bits=std::bit_cast<uint32_t>(.5f);capture.blend_control=0x07060706;
        for(unsigned row=216;row<220;++row)capture.vertex_constants[row].fill(0x7fc00000);
        capture.vertex_constants[0][0]=std::bit_cast<uint32_t>(2.f);
        capture.vertex_constants[255][0]=std::bit_cast<uint32_t>(-.125f);
        auto packet=adapt_environment(capture);float z=0;std::memcpy(&z,packet.vertices.data()+8,4);
        if(z!=.25f || !packet.alpha_test || packet.alpha_reference!=.5f || !packet.blend)++failures;
        for(const auto& pair:std::array<std::array<uint32_t,2>,4>{{{0,0x7fc00000},{0x7f800000,0},{1,0x7f800000},{0x7fc00000,0x80000000}}}) {
            capture.vertex_constants[0][0]=pair[0];capture.vertex_constants[255][0]=pair[1];
            packet=adapt_environment(capture);std::memcpy(&z,packet.vertices.data()+8,4);if(z!=.5f)++failures;
        }
        capture.vertex_constants[0][0]=0x3f800000;capture.vertex_constants[255][0]=0;
        for(unsigned variant=0;variant<4;++variant) {
            auto invalid=capture;
            if(variant==0){expect_dimension_repair(capture,0,failures);continue;}
            if(variant==1)invalid.color_control=0xb;
            if(variant==2){check_extended_uv(capture,20,20);continue;}
            if(variant==3)invalid.vertex_constants[255][0]=0x7fc00000;
            try{adapt_environment(invalid);std::cerr<<"no refusal at line "<<__LINE__<<"\n";++failures;}catch(const Error&){}
        }
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto capture=interleaved_capture(0x408CA39199C01041ull,0x5C0F5EA40AFEE6CCull,10);
        capture.color_control=0xc;capture.alpha_reference_bits=std::bit_cast<uint32_t>(.5f);
        capture.blend_control=0x07060706;capture.depth_control=(capture.depth_control&~0x70u)|0x10u;
        const auto packet=adapt_environment(capture);
        if(!packet.alpha_test || packet.alpha_compare!=DrawPacket::Compare::greater || packet.alpha_reference!=.5f ||
           packet.depth_compare!=DrawPacket::Compare::less || !packet.blend || packet.textures.size()!=10 ||
           packet.color_blend.source!=DrawPacket::BlendFactor::source_alpha)++failures;
        for(unsigned variant=0;variant<14;++variant) {
            auto invalid=capture;
            if(variant<10){invalid.textures[variant].dimension=TexturePacket::Dimension::cube;invalid.textures[variant].rgba.resize(24);}
            else if(variant==10)invalid.color_control=0xb;
            else if(variant==11)invalid.textures.pop_back();
            else if(variant==12){check_extended_uv(capture,40,52);continue;}
            else invalid.guest_vertices.pop_back();
            try{adapt_environment(invalid);std::cerr<<"no refusal at line "<<__LINE__<<"\n";++failures;}catch(const Error&){}
        }
        if(five_uv_material_texture_count(0x24A752FF1236C93Eull,0x5C0F5EA40AFEE6CCull) ||
           wide_material_texture_count(0x408CA39199C01041ull,0x5C0F5EA40AFEE6CCull))++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto capture=interleaved_capture(0xBBD9FF1CA5D2A49Eull,0x1A2B2C548832C4A5ull,7);
        capture.color_control=0xc;capture.alpha_reference_bits=std::bit_cast<uint32_t>(.5f);
        capture.blend_control=0x07060706;capture.depth_control=(capture.depth_control&~0x70u)|0x10u;
        const auto packet=adapt_environment(capture);
        if(!packet.alpha_test || packet.alpha_reference!=.5f || packet.depth_compare!=DrawPacket::Compare::less ||
           !packet.blend || packet.textures.size()!=7 || packet.color_blend.source!=DrawPacket::BlendFactor::source_alpha)++failures;
        for(unsigned variant=0;variant<10;++variant) {
            auto invalid=capture;
            if(variant<7){invalid.textures[variant].dimension=TexturePacket::Dimension::cube;invalid.textures[variant].rgba.resize(24);}
            else if(variant==7)invalid.color_control=0xb;
            else if(variant==8)invalid.textures.pop_back();
            else invalid.guest_vertices.pop_back();
            try{adapt_environment(invalid);std::cerr<<"no refusal at line "<<__LINE__<<"\n";++failures;}catch(const Error&){}
        }
        for(size_t pair=0;pair<4;++pair)check_extended_uv(capture,24+pair*4,20+pair*8);
        if(four_uv_material_texture_count(0xBBD9FF1CA5D2A49Eull,0x09B6799C6C48E5E8ull) ||
           four_uv_material_texture_count(0x4A2FFBEDD50E200Dull,0x1A2B2C548832C4A5ull))++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    try {
        auto capture=interleaved_capture(0x7868734BBC76C399ull,0xC68C9E4EC1B2B76Cull,4);
        capture.shader_controls.emplace();
        for(uint32_t i=0;i<capture.shader_controls->size();++i)(*capture.shader_controls)[i]=0x100u+i;
        capture.color_control=0xc;capture.alpha_reference_bits=std::bit_cast<uint32_t>(.5f);
        const auto controls=*capture.shader_controls;
        const auto packet=adapt_environment(capture);
        if(packet.shader_controls!=controls || packet.textures.size()!=4 ||
           packet.textures[3].dimension!=TexturePacket::Dimension::cube ||
           packet.textures[3].width!=1 || packet.textures[3].height!=1 ||
           packet.textures[3].bytes().size()!=24 ||
           !std::all_of(packet.textures[3].bytes().begin(),packet.textures[3].bytes().end(),[](uint8_t value){return value==0;}))++failures;
        auto missing=capture;missing.shader_controls.reset();
        try{adapt_environment(missing);std::cerr<<"no refusal at line "<<__LINE__<<"\n";++failures;}catch(const Error&){}
        auto bad=capture;bad.textures[0].dimension=TexturePacket::Dimension::cube;bad.textures[0].rgba.resize(24);
        try{adapt_environment(bad);std::cerr<<"no refusal at line "<<__LINE__<<"\n";++failures;}catch(const Error&){}
        auto cube=capture;cube.textures[3].dimension=TexturePacket::Dimension::cube;cube.textures[3].rgba.resize(24,7);
        const auto cube_packet=adapt_environment(cube);
        if(!std::equal(cube_packet.textures[3].bytes().begin(),cube_packet.textures[3].bytes().end(),
                       cube.textures[3].bytes().begin(),cube.textures[3].bytes().end()))++failures;
    } catch(const std::exception& error) {std::cerr<<error.what()<<'\n';++failures;}
    unsigned clipped_cases=0,ndc_clipped_cases=0;
    for(const auto& family:std::array<std::array<uint64_t,3>,51>{{
        {0xACF273A52EE8AC9Aull,0x103EE3B9F99A45FEull,5},
        {0xF660E2C6F8C25B8Cull,0x633E98AB4B7DC314ull,4},
        {0x8066E5BA7C82AB10ull,0x6F1D519B2934E7E7ull,5},
        {0x117ED964325D72C4ull,0xF287432F20C05BE2ull,5},
        {0x117ED964325D72C4ull,0xB6CC68F1C11CCFBEull,3},
        {0x117ED964325D72C4ull,0x289AC59C92E69231ull,4},
        {0x117ED964325D72C4ull,0x227EEA26D1AC808Dull,4},
        {0xEF0E19B166E9EA75ull,0xAA31CCA7AFF6A6C5ull,4},
        {0x73FCB3D9A8812F27ull,0x37786BDB18089489ull,7},
        {0x73FCB3D9A8812F27ull,0x3F8DC5BC2BA7E98Eull,7},
        {0x4A2FFBEDD50E200Dull,0x09B6799C6C48E5E8ull,7},
        {0x4A2FFBEDD50E200Dull,0x5C3966D3540ABBE1ull,7},
        {0x4A2FFBEDD50E200Dull,0x1B6E79F1C32CC803ull,7},
        {0x36C3ED13036078EDull,0x52ECE84344BDA164ull,7},
        {0x7490944DBC3D4B62ull,0xDA4E09731CBC894Cull,7},
        {0xF11494320624E15Cull,0xC81B64DF30BCF07Dull,6},
        {0x65D8783091AD4366ull,0x0AF2B9D7B734C549ull,6},
        {0xEEB60DC788FC7901ull,0xD2C19D940F98E81Dull,8},
        {0x206488F3A45E6EB8ull,0x140A63F3E0C4F255ull,11},
        {0xE12F4482848FA2F0ull,0x14893C4D08619BECull,11},
        {0xE12F4482848FA2F0ull,0x4485E858BBC173A8ull,9},
        {0xEF0E19B166E9EA75ull,0xD58BE2A06833FAE1ull,4},
        {0xBBD9FF1CA5D2A49Eull,0x1A2B2C548832C4A5ull,7},
        {0x408CA39199C01041ull,0x9E393E5674A00503ull,9},
        {0x1F67CCE34252F110ull,0x461C8AC9F1FADEF7ull,9},
        {0x6B01094797BCB01Bull,0x3D0D3D2C9F8527BEull,9},
        {0xA6FF39AD88F92E30ull,0x7FF246710EB90E30ull,4},
        {0x408CA39199C01041ull,0x5C0F5EA40AFEE6CCull,10},
        {0x24A752FF1236C93Eull,0x2743EB1A2CE6DBD9ull,11},
        {0x24A752FF1236C93Eull,0x318B598C9CCBAA80ull,11},
        {0x24A752FF1236C93Eull,0x7B9070D31E2EA9D3ull,10},
        {0x24A752FF1236C93Eull,0x4F433AAB7C9B297Dull,6},
        {0x24A752FF1236C93Eull,0xC3C0321FEDC0B225ull,7},
        {0x24A752FF1236C93Eull,0xEFA6F49617EB0165ull,7},
        {0x24A752FF1236C93Eull,0x3BE16D6DAB38EC59ull,8},
        {0x24A752FF1236C93Eull,0x883D66ED23BD21ECull,11},
        {0x24A752FF1236C93Eull,0x54B895ACC5673694ull,10},
        {0x24A752FF1236C93Eull,0xEC224AEFF735B6D8ull,3},
        {0x8ACF7AAA9CA51833ull,0xB994B31B816FDB77ull,1},
        {0x5EF7D3976A2B9F53ull,0x3A940D06F158F99Full,9},
        {0xA67094102B3B810Aull,0xD730066814D6E6F3ull,9},
        {0xA67094102B3B810Aull,0x9F781E6360A65514ull,9},
        {0x1B0C072A3A86CE60ull,0xBAD1922EB0997980ull,8},
        {0x408CA39199C01041ull,0x640ED488BF674924ull,9},
        {0x0C9C861F0B07F49Bull,0xB6CE960981B58CC2ull,3},
        {0x0C9C861F0B07F49Bull,0xB3FCD145CDF460C1ull,5},
        {0x0C9C861F0B07F49Bull,0x1E9F04DCBABD7AE5ull,5},
        {0x0C9C861F0B07F49Bull,0x0D4F6E005F24DA71ull,7},
        {0x0C9C861F0B07F49Bull,0xDD13F86BD7D13E4Cull,6},
        {0xCF63C4DAC689BAE8ull,0x1E237FE2F03436E4ull,4},
        {0x0C9C861F0B07F49Bull,0x31D59E40C95A7A55ull,4}}}) {
        auto base=interleaved_capture(family[0],family[1],family[2]);base.mode_control=4;
        if(is_refractive_material(family[0],family[1]))base.shader_controls.emplace();
        base.clip_control=0x80000;base.vte_control=0x43f;
        base.raster_control=is_wide_shadow_depth(family[0],family[1])?0x219800:0x218000;
        base.viewport={0,0,8,8,0,1};
        for(unsigned plane=0;plane<6;++plane)for(unsigned cull=0;cull<8;++cull) {
            auto c=base;c.raster_control|=cull;c.vertex_constants[227][plane/2]=std::bit_cast<uint32_t>(plane%2?2.f:-2.f);
            try {if(prepare_scene_environment_capture(c,shader(),shader()))++failures;}
            catch(const std::exception& e){std::cerr<<e.what()<<'\n';++failures;}
            ++clipped_cases;
        }
        // Moving a triangle outside the original volume, then moving it back
        // with the post-transform tail, must preserve its geometry/attributes.
        // Conversely the tail can remove a triangle which was initially inside.
        for(unsigned plane=0;plane<6;++plane)for(float w:{1.f,2.f})for(float scale:{.5f,1.f}) {
            auto inside=base;inside.vertex_constants[227][3]=std::bit_cast<uint32_t>(w);
            inside.ndc_scale={scale,-scale,scale};
            const unsigned axis=plane/2;const float shift=plane%2?4.f:-4.f;
            try {
                auto expected=prepare_scene_environment_capture(inside,shader(),shader());
                auto restored=inside;restored.vertex_constants[227][axis]=std::bit_cast<uint32_t>(shift);
                restored.ndc_offset[axis]=-shift*inside.ndc_scale[axis]/w;
                const auto actual=prepare_scene_environment_capture(restored,shader(),shader());
                // CF63 also exports the original clip position as a varying;
                // that source value changes even though final position agrees.
                if(expected && family[0]==0xCF63C4DAC689BAE8ull)
                    for(size_t offset=0;offset<expected->vertices.size();offset+=expected->stride) {
                        const size_t lane=offset+84+axis*4;float value;
                        std::memcpy(&value,expected->vertices.data()+lane,4);value+=shift;
                        std::memcpy(expected->vertices.data()+lane,&value,4);
                    }
                if(!expected || !actual || expected->vertices!=actual->vertices || expected->indices!=actual->indices) {
                    ++failures;std::cerr<<"NDC restored family="<<std::hex<<family[1]<<std::dec
                        <<" plane="<<plane<<" w="<<w<<" scale="<<scale<<'\n';
                }
                auto removed=inside;removed.ndc_offset[axis]=shift;
                if(prepare_scene_environment_capture(removed,shader(),shader()))++failures;
            } catch(const std::exception& e){std::cerr<<e.what()<<'\n';++failures;}
            ndc_clipped_cases+=2;
        }
        // A partly visible triangle must survive rather than being classified
        // from its center, bounds, or a single outside vertex.
        auto partial=base;partial.vertex_constants[227][0]=std::bit_cast<uint32_t>(.75f);
        try {if(!prepare_scene_environment_capture(partial,shader(),shader()))++failures;}
        catch(const std::exception& e){std::cerr<<e.what()<<'\n';++failures;}
        ++clipped_cases;
        for(unsigned invalid=0;invalid<9;++invalid) {
            auto c=base;c.vertex_constants[227][0]=std::bit_cast<uint32_t>(2.f);
            switch(invalid) {
            case 0:c.mode_control=5;break;case 1:c.clip_control^=1;break;
            case 2:c.vte_control^=1;break;case 3:c.raster_control^=8;break;
            case 4:c.vertex_constants[227][0]=0x7fc00000;break;
            case 5:c.vertex_constants[227][0]=0x7f800000;break;
            case 6:c.vertex_constants[227][0]=c.vertex_constants[227][3]=0x7f7fffff;break;
            case 7:c.guest_indices={0,0,0,0,0,0};break;
            case 8:c.vertex_shader_hash=1;break;
            }
            try {prepare_scene_environment_capture(c,shader(),shader());++failures;}
            catch(const Error&) {}
            ++clipped_cases;
        }
    }
    try {
        auto c=interleaved_capture(0xACF273A52EE8AC9Aull,0x103EE3B9F99A45FEull,5);
        c.ndc_offset[0]=1.f;
        // U is 0 at x=-.5 and 1 at x=.5. After shifting and clipping at
        // final x=1, intersection U must be .5, not the old endpoint's 1.
        for(unsigned vertex=0;vertex<3;++vertex) {
            const size_t uv=vertex*40+28;
            c.guest_vertices[uv]=vertex==1?0x3c:0;c.guest_vertices[uv+1]=0;
        }
        const auto p=adapt_environment(c);unsigned intersections=0;
        for(size_t offset=0;offset<p.vertices.size();offset+=p.stride) {
            float x,u;std::memcpy(&x,p.vertices.data()+offset,4);
            std::memcpy(&u,p.vertices.data()+offset+20,4);
            if(x<.5f || x>1.f || u!=x-.5f)++failures;
            intersections+=x==1.f && u==.5f;
        }
        if(!intersections)++failures;
        ++ndc_clipped_cases;
    } catch(const std::exception& e){std::cerr<<e.what()<<'\n';++failures;}
    unsigned split_ndc_cases=0,environment_identity_cases=0,texture_shortfall_cases=0;
    for(const auto& family:std::array<std::array<uint64_t,2>,13>{{
        {0xA6C61FE21ED264EEull,0x737360EDE3DFF6C4ull},
        {0x0A56446023493031ull,0x83EDDE918C18FD73ull},
        {0x71C205B096F13FA5ull,0xADEE3761092EE0BBull},
        {0x1A1DAC5EAE5A0774ull,0x66CEEE9EC0308680ull},
        {0xA302D8E66E30062Cull,0xB866EEB4542EC5FCull},
        {0x7AA3E7438F0570A9ull,0x2F3A906149E98635ull},
        {0x7E9C57C0BC4E0556ull,0xA4EEA080BDF23326ull},
        {0x96F25390C28C87E3ull,0x575A9FD6956A075Dull},
        {0x1A807CB5CAF9350Eull,0xB6CE960981B58CC2ull},
        {0x7AA3E7438F0570A9ull,0xC7D3012D35182136ull},
        {0x7AA3E7438F0570A9ull,0xDB8B041AD72C44A9ull},
        {0xBAB3EAA3371DBD7Bull,0xA2300AF1AA66DC54ull},
        {0x1CBFF704987E8BC9ull,0xFBB69C4CC944E9F2ull}}}) {
        auto base=material_capture();base.vertex_shader_hash=family[0];base.pixel_shader_hash=family[1];
        if(family[1]==0x83EDDE918C18FD73ull || family[1]==0x2F3A906149E98635ull)
            std::swap(base.textures[0],base.textures[1]);
        if(family[1]==0xFBB69C4CC944E9F2ull)base.textures.resize(6,base.textures.back());
        for(unsigned plane=0;plane<6;++plane)for(float w:{1.f,2.f})for(float scale:{.5f,1.f}) {
            auto inside=base;inside.viewport={0,0,8,8,0,1};inside.ndc_scale={scale,-scale,scale};
            inside.vertex_constants[227][3]=std::bit_cast<uint32_t>(w);
            const unsigned axis=plane/2;const float shift=plane%2?4.f:-4.f;
            try {
                const auto expected=adapt_scene_material_capture(inside,shader(),shader());
                auto restored=inside;restored.vertex_constants[227][axis]=std::bit_cast<uint32_t>(shift);
                restored.ndc_offset[axis]=-shift*inside.ndc_scale[axis]/w;
                const auto actual=adapt_scene_material_capture(restored,shader(),shader());
                if(actual.vertices!=expected.vertices || actual.indices!=expected.indices)++failures;
                auto removed=inside;removed.ndc_offset[axis]=shift;
                try{adapt_scene_material_capture(removed,shader(),shader());++failures;}
                catch(const Error& e){if(std::string_view(e.what())!="Scene material fully clipped")throw;}
            } catch(const std::exception& e){std::cerr<<"Split NDC family="<<std::hex<<family[1]<<std::dec<<" "<<e.what()<<'\n';++failures;}
            split_ndc_cases+=2;
        }
    }
    unsigned depth_ndc_cases=0;
    for(bool textured:{false,true})for(unsigned axis=0;axis<2;++axis)
        for(float shift:{-4.f,4.f})for(float w:{1.f,2.f}) {
        auto inside=depth_capture(textured);inside.viewport={0,0,8,8,0,1};
        inside.vertex_constants[227][3]=std::bit_cast<uint32_t>(w);
        try {
            const auto expected=adapt_scene_depth_capture(inside,shader(),shader());
            auto restored=inside;restored.vertex_constants[227][axis]=std::bit_cast<uint32_t>(shift);
            restored.ndc_offset[axis]=(axis?shift:-shift)/w;
            const auto actual=adapt_scene_depth_capture(restored,shader(),shader());
            if(actual.vertices!=expected.vertices || actual.indices!=expected.indices)++failures;
            auto removed=inside;removed.ndc_offset[axis]=shift;
            const auto outside=adapt_scene_depth_capture(removed,shader(),shader());
            if(outside.indices!=std::vector<uint32_t>{0,0,0})++failures;
        } catch(const std::exception& e){std::cerr<<e.what()<<'\n';++failures;}
        depth_ndc_cases+=2;
    }
    std::cout<<"split NDC clipping cases="<<split_ndc_cases<<" depth NDC clipping cases="<<depth_ndc_cases<<'\n';
    std::cout<<"material clipping outcome cases="<<clipped_cases<<" ndc clipping outcome cases="<<ndc_clipped_cases<<'\n';
    // The environment dispatch, which now keys on the vertex rather than the pair.
    //
    // The fixture is a shape the branch converts. Three things must hold: the handled
    // pair converts; the *same vertex* with a pixel the adapter has never been told
    // about also converts, and to the same geometry, which is the whole point of the
    // change (43% of sweep 5's refusals reaching this branch were exactly that); and a
    // vertex no branch owns is still refused, with a message that names the pair and does
    // not call itself a shape. The hash is deliberately one from no table at all:
    // 0xE12F4482848FA2F0 was the original example and stopped being valid when the
    // gameplay-lit guard became shape-driven, since it *is* a gameplay-lit vertex and is
    // now admitted - which is the change working, not the test breaking.
    {
        const auto build=[&](std::uint64_t vertex,std::uint64_t pixel) {
            SceneEnvironmentCapture capture;capture.frame=44;capture.order=125;
            capture.vertex_shader_hash=vertex;capture.pixel_shader_hash=pixel;
            capture.raster_control=0x218000;
            capture.primitive=6;capture.index_element_size=2;capture.vertex_fetch=95;capture.viewport={0,0,1040,584,0,1};
            capture.color_mask=15;capture.depth_control=0x700736;capture.guest_indices={0,0,0,1,0,2,0,3};
            for(const auto& vertex:std::array<std::array<float,3>,4>{{{{-.5f,-.5f,.5f}},{{.5f,-.5f,.5f}},{{-.5f,.5f,.5f}},{{.5f,.5f,.5f}}}}) {
                for(float word:vertex)put_be(capture.guest_vertices,word);capture.guest_vertices.resize(capture.guest_vertices.size()+36);
                auto* bytes=capture.guest_vertices.data()+capture.guest_vertices.size()-48;
                bytes[16]=bytes[17]=bytes[18]=bytes[19]=255;
                const std::uint8_t uv[]{0x3c,0,0x40,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0x42,0,0x44,0,0x38,0,0x34,0};
                std::memcpy(bytes+20,uv,sizeof(uv));
            }
            for(std::uint32_t row=0;row<4;++row)for(std::uint32_t column=0;column<4;++column)
                capture.vertex_constants[224+row][column]=std::bit_cast<std::uint32_t>(row==column?1.f:0.f);
            capture.pixel_constants[0]=constant_bits({1,1,1,1});
            for(unsigned i=0;i<3;++i){TexturePacket texture;texture.width=texture.height=4;texture.row_bytes=8;
                texture.format=TexturePacket::Format::bc1_rgba;texture.rgba.resize(8,127);capture.textures.push_back(std::move(texture));}
            return capture;
        };
        constexpr std::uint64_t environment_vertex=0x0C9C861F0B07F49Bull;
        // The pair that actually reaches this branch. Note that 0xB6CE960981B58CC2
        // shares this vertex and is NOT the same family - it is gameplay_environment,
        // handled by the block at 1391 with a 148-byte output vertex against this
        // branch's 44. Family here means which branch a pair belongs to, and for this
        // vertex the pixel is what decides. What this change makes vertex-keyed is the
        // *layout within* the environment branch.
        constexpr std::uint64_t handled_pixel=0x2E359DDF8C8FB2F0ull;
        // Deliberately not a hash from any gate: the case sweep 5 kept producing was a
        // pixel the adapter had never been told about.
        constexpr std::uint64_t fresh_pixel=0xDEADBEEFCAFEF00Dull;
        try {
            const auto known=adapt_environment(build(environment_vertex,handled_pixel));
            const auto fresh=adapt_environment(build(environment_vertex,fresh_pixel));
            // Same vertex, so the same layout, so the geometry must be identical.
            // Only the pixel artifact differs.
            if(fresh.vertices!=known.vertices||fresh.indices!=known.indices) {
                std::cerr<<"a new pixel on a known environment vertex changed the geometry: v "
                         <<known.vertices.size()<<" vs "<<fresh.vertices.size()<<" i "
                         <<known.indices.size()<<" vs "<<fresh.indices.size()<<"\n";++failures;}
            if(fresh.stride!=known.stride) {
                std::cerr<<"stride differs: "<<known.stride<<" vs "<<fresh.stride<<"\n";++failures;}
            if(known.indices.empty()) {
                std::cerr<<"the handled environment pair converted to no triangles\n";++failures;}
            environment_identity_cases+=1;
        } catch(const std::exception& e){std::cerr<<"environment convert failed: "<<e.what()<<'\n';++failures;}
        try {
            // A registered pair - the environment vertex with 0x4362B8F093F9DA17, whose
            // registry mask is 5 assets - stops at the texture count. The refusal has to
            // say how many it got, because otherwise it is indistinguishable from a
            // shape failure, which is how 197 of them were read in one sweep.
            // The registry's own count. `scene_material_4362.frag` reads exactly five
            // textures at bindings 0,2,4,6,8 - the popcount of this pair's mask - so a
            // draw carrying five must be converted, and the packet must carry all five.
            auto five=build(environment_vertex,0x4362B8F093F9DA17ull);
            TexturePacket extra;extra.width=extra.height=4;extra.row_bytes=8;
            extra.format=TexturePacket::Format::bc1_rgba;extra.rgba.resize(8,127);
            five.textures.push_back(extra);            // 4
            five.textures.push_back(extra);            // 5, matching the registry mask
            const auto wide=adapt_environment(std::move(five));
            if(wide.textures.size()!=5) {
                std::cerr<<"a five-texture environment draw lost textures: "
                         <<wide.textures.size()<<'\n';++failures;}
            if(wide.indices.empty())++failures;
            environment_identity_cases+=1;
        } catch(const std::exception& error) {
            std::cerr<<"a five-texture environment draw was refused: "<<error.what()<<'\n';++failures;
        }
        try {
            // Past ten is past what the compact layout binds, so it is refused - and the
            // refusal names the number and the bound it broke, rather than a "shape".
            auto many=build(environment_vertex,handled_pixel);
            TexturePacket extra;extra.width=extra.height=4;extra.row_bytes=8;
            extra.format=TexturePacket::Format::bc1_rgba;extra.rgba.resize(8,127);
            while(many.textures.size()<=10)many.textures.push_back(extra);
            adapt_environment(std::move(many));
            std::cerr<<"an eleven-texture environment draw was converted\n";++failures;
        } catch(const std::exception& error) {
            const std::string message=error.what();
            if(message.find("textures=11")==std::string::npos||
               message.find("ten slots")==std::string::npos) {
                std::cerr<<"the slot-bound refusal did not name its number: "<<message<<'\n';++failures;}
            environment_identity_cases+=1;
        }
        try {
            adapt_environment(build(0xDEADBEEFCAFEF00Dull,handled_pixel));
            std::cerr<<"a gameplay-lit vertex was admitted to the environment path\n";++failures;
        } catch(const std::exception& error) {
            const std::string message=error.what();
            // Padded to 16, so a hash whose leading digit is zero still matches the
            // registry textually.
            if(message.find("0xdeadbeefcafef00d")==std::string::npos) {
                std::cerr<<"environment refusal did not name the pair: "<<message<<'\n';++failures;}
            if(message.find("shape")!=std::string::npos) {
                std::cerr<<"an identity refusal claimed a shape: "<<message<<'\n';++failures;}
            environment_identity_cases+=1;
        }
    }
    // A draw may supply fewer textures than its fragment reads. 9d204f4d's registry mask is
    // 0x007f - seven assets, which is what its draws carry - and its regenerated fragment
    // declares nine image bindings, which is what the guest program reads. Both numbers are
    // right, so the count check could only refuse; the absent slots are bound to nulls of
    // the dimension the declaration gives them.
    {
        constexpr std::uint64_t vs=0x9D204F4DF91FAB64ull, ps=0xE7C940809440D31Full;
        auto c=interleaved_capture(vs,ps,7);
        const auto packet=adapt_environment(std::move(c));
        if(packet.textures.size()!=9) {
            std::cerr<<"a seven-texture draw for a nine-binding fragment gave "
                     <<packet.textures.size()<<" textures\n";++failures;}
        else for(std::size_t i=7;i<9;++i) {
            const auto& t=packet.textures[i];
            if(t.width!=1||t.height!=1||t.dimension!=TexturePacket::Dimension::image_2d||
               t.rgba!=std::vector<std::uint8_t>(4,0)) {
                std::cerr<<"padded slot "<<i<<" is not a null 2D binding\n";++failures;}
        }
        // The slots the draw did supply must be untouched by the padding.
        if(packet.textures.size()==9) for(std::size_t i=0;i<7;++i)
            if(packet.textures[i].width==1&&packet.textures[i].height==1&&
               packet.textures[i].rgba==std::vector<std::uint8_t>(4,0)) {
                std::cerr<<"padding reached slot "<<i<<", which the draw supplied\n";++failures;}
        texture_shortfall_cases+=1;
    }
    // An optional slot carrying a format the three family loops above already admit. The
    // optional loop admitted only bc1 and bc3, so a sampled authored map carrying rgba8
    // refused here: scene_material_83ed.frag.spv declares an image at binding 6, which is
    // fetch 3, and the capture appends that fetch at index 4. The fixture carries four
    // textures, so the optional slot is appended the way the bridge appends it, with bytes
    // that match the format it declares.
    {
        bool rgba_admitted=false,other_format_refused=false;
        try {
            auto capture=material_capture();
            TexturePacket optional;optional.width=optional.height=4;optional.format=TexturePacket::Format::rgba8;
            optional.row_bytes=16;optional.rgba.resize(64,127);capture.textures.push_back(std::move(optional));
            adapt_scene_material_capture(std::move(capture),shader(),shader());
            rgba_admitted=true;
        } catch(const std::exception& error) {std::cerr<<"rgba8 at an optional slot: "<<error.what()<<'\n';}
        // Admitting rgba8 must not have made the loop unconditional: d24fs8_bits is a depth
        // format, not one a sampler reads, so an optional slot carrying it still refuses.
        try {
            auto capture=material_capture();
            TexturePacket optional;optional.width=optional.height=4;optional.format=TexturePacket::Format::d24fs8_bits;
            optional.row_bytes=16;optional.rgba.resize(64,127);capture.textures.push_back(std::move(optional));
            adapt_scene_material_capture(std::move(capture),shader(),shader());
        } catch(const std::exception&) {other_format_refused=true;}
        if(!rgba_admitted)++failures;
        if(!other_format_refused)++failures;
    }
    // A material whose fourth common slot is bc3_rgba. Indices 1 and 2 beside it have always
    // taken bc1 or bc3; index 3 took only bc1, so a guest that compressed that layer with BC3
    // refused as a family violation when the two are the same kind of colour map. The live
    // staging is what made it visible: once the capture stages the fetches the recipe mask
    // names rather than a literal, slot 0 reports bc5_unorm - the normal map, where the family
    // says it belongs - and slot 3 reports bc3_rgba. This case fails against the old term.
    {
        bool bc3_admitted=false,missing_normal_refused=false;
        try {
            auto capture=material_capture();
            capture.textures[3].format=TexturePacket::Format::bc3_rgba;
            capture.textures[3].row_bytes=16;capture.textures[3].rgba.resize(16,127);
            adapt_scene_material_capture(std::move(capture),shader(),shader());
            bc3_admitted=true;
        } catch(const std::exception& error) {std::cerr<<"bc3 at the fourth common slot: "<<error.what()<<'\n';}
        // A normal map stored as bc1. The four positional slots were checked as "bc5 first,
        // colour after", which is a claim about which map is a normal read off its compression.
        // scene_material_7410's material binds seven maps and every one of them is bc1 - the
        // guest stored its normal in DXT1 - so that claim refused it for a format the renderer
        // decodes and the shader samples. This case fails against the old terms.
        bool bc1_normal_admitted=false;
        try {
            auto capture=material_capture();
            capture.textures[0].format=TexturePacket::Format::bc1_rgba;
            capture.textures[0].row_bytes=8;capture.textures[0].rgba.resize(8,127);
            adapt_scene_material_capture(std::move(capture),shader(),shader());
            bc1_normal_admitted=true;
        } catch(const std::exception& error) {std::cerr<<"bc1 at the first common slot: "<<error.what()<<'\n';}
        // And the position is still checked: a format nothing samples through must refuse, so
        // widening the terms cannot have disabled the guard.
        bool undecodable_refused=false;
        try {
            auto capture=material_capture();
            capture.textures[0].format=TexturePacket::Format::d24fs8_bits;
            capture.textures[0].row_bytes=16;capture.textures[0].rgba.resize(64,127);
            adapt_scene_material_capture(std::move(capture),shader(),shader());
        } catch(const std::exception&) {undecodable_refused=true;}
        if(!bc3_admitted)++failures;
        if(!bc1_normal_admitted)++failures;
        if(!undecodable_refused)++failures;
    }
    // Seven material maps. The staging admits as many as the recipe declares, and
    // scene_material_7410's declaration is seven - the seven maps its fragment samples at
    // bindings 0..12 - so a seven-map capture is a material draw rather than a shape
    // failure. The historical six still stands for a capture that declares nothing, and
    // both halves are asserted so that the derivation cannot have disabled the check.
    {
        bool seven_admitted=false,undeclared_refused=false;
        const auto seven=[](std::uint32_t declared){
            auto capture=material_capture();
            while(capture.textures.size()<7u) {
                TexturePacket optional;optional.width=optional.height=4;
                optional.format=TexturePacket::Format::bc1_rgba;
                optional.row_bytes=8;optional.rgba.resize(8,127);
                capture.textures.push_back(std::move(optional));
            }
            capture.declared_textures=declared;
            return capture;
        };
        try {adapt_scene_material_capture(seven(7u),shader(),shader());seven_admitted=true;}
        catch(const std::exception& error) {std::cerr<<"seven declared maps: "<<error.what()<<'\n';}
        try {adapt_scene_material_capture(seven(0u),shader(),shader());}
        catch(const std::exception&) {undeclared_refused=true;}
        if(!seven_admitted)++failures;
        if(!undeclared_refused)++failures;
    }
    std::cout<<"texture shortfall cases="<<texture_shortfall_cases<<'\n';
    std::cout<<"shape color offset cases="<<shape_color_offset_cases<<'\n';
    std::cout<<"environment identity cases="<<environment_identity_cases<<'\n';
    std::cout<<"native scene color capture adapter failures="<<failures<<'\n';return failures?1:0;
}
