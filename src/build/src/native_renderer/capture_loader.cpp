#include "capture_loader.h"
#include "title_ui_geometry.h"
#include "renderer.h"
#include <bit>
#include <cstring>
#include <fstream>
namespace thps::native_renderer {
namespace {
void validate_legacy_capture(const DrawPacket& p) {
    validate_packet(p);
    for(const auto& t:p.textures)if(t.dimension!=TexturePacket::Dimension::image_2d)
        throw Error(ErrorCode::unsupported,"Cube inputs require the complete memfd/title-archive codec");
}
struct Reader {
    std::vector<uint8_t> data;
    size_t offset=0;
    explicit Reader(const std::filesystem::path& path) {
        std::ifstream file(path,std::ios::binary|std::ios::ate);
        const auto length=file.tellg();
        if(!file || length<256 || length>64*1024*1024) throw Error(ErrorCode::invalid_input,"Invalid native capture size");
        data.resize(size_t(length)); file.seekg(0); file.read(reinterpret_cast<char*>(data.data()),length);
        if(!file) throw Error(ErrorCode::invalid_input,"Native capture read failed");
    }
    void copy(void* destination,size_t bytes) {
        if(bytes>data.size()-offset) throw Error(ErrorCode::invalid_input,"Truncated native capture");
        if(bytes) std::memcpy(destination,data.data()+offset,bytes);
        offset+=bytes;
    }
    template<class T> T get() { T value; copy(&value,sizeof(value)); return value; }
    uint32_t count(uint32_t maximum) {
        auto value=get<uint32_t>();
        if(value>maximum) throw Error(ErrorCode::invalid_input,"Native capture count exceeds budget");
        return value;
    }
    std::vector<uint8_t> bytes(uint32_t count) { std::vector<uint8_t> result(count); copy(result.data(),count); return result; }
    std::vector<uint32_t> words(uint32_t bytes) {
        if(bytes%4) throw Error(ErrorCode::invalid_input,"Unaligned capture shader");
        std::vector<uint32_t> result(bytes/4); copy(result.data(),bytes); return result;
    }
};
}
DrawPacket load_draw_capture(const std::filesystem::path& path) {
    static_assert(std::endian::native==std::endian::little);
    Reader r(path); char magic[8]; r.copy(magic,8);
    const bool material_v6=!std::memcmp(magic,"THP8NMTA",8);
    const bool material_v5=material_v6 || !std::memcmp(magic,"THP8NMT9",8);
    const bool material_v4=material_v5 || !std::memcmp(magic,"THP8NMT8",8);
    const bool material_v3=material_v4 || !std::memcmp(magic,"THP8NMT7",8);
    const bool material_v2=material_v3 || !std::memcmp(magic,"THP8NMT6",8);
    const bool material_v1=material_v2 || !std::memcmp(magic,"THP8NMT5",8);
    const bool textured_v2=!std::memcmp(magic,"THP8NST2",8);
    const bool sky_v2=!std::memcmp(magic,"THP8NSK2",8);
    const bool sky_v1=sky_v2 || !std::memcmp(magic,"THP8NSK1",8);
    const bool atmosphere_v2=!std::memcmp(magic,"THP8NAT2",8);
    const bool atmosphere_v1=atmosphere_v2 || !std::memcmp(magic,"THP8NAT1",8);
    const bool postfx_v5=!std::memcmp(magic,"THP8NPF5",8);
    const bool postfx_v4=postfx_v5 || !std::memcmp(magic,"THP8NPF4",8);
    const bool postfx_v3=postfx_v4 || !std::memcmp(magic,"THP8NPF3",8);
    const bool postfx_v2=postfx_v3 || !std::memcmp(magic,"THP8NPF2",8);
    const bool postfx_v1=postfx_v2 || !std::memcmp(magic,"THP8NPF1",8);
    // NPF4/NPF5 carry the colour transform's three per-frame matrix rows
    // (m_ColorTransform0..2); NPF5 also stores a second texture for the
    // depth-blend shape.
    if(material_v1 || textured_v2 || sky_v1 || atmosphere_v1 || postfx_v1 || !std::memcmp(magic,"THP8NST1",8)) {
        DrawPacket p;p.abi=material_v1?DrawPacket::Abi::scene_material_v1:
            (atmosphere_v1?DrawPacket::Abi::scene_atmosphere_v1:(postfx_v1?DrawPacket::Abi::postfx_downsample_v1:DrawPacket::Abi::scene_textured_v1));
        p.width=r.count(4096);p.height=r.count(4096);p.samples=r.count(2);
        p.frame_id=r.get<uint64_t>();p.draw_id=r.get<uint64_t>();p.resource_generation=r.get<uint64_t>();
        const auto vertex_count=r.count(1024*1024),index_count=r.count(1024*1024);
        const auto vertex_shader_bytes=r.count(1048576),pixel_shader_bytes=r.count(1048576);
        const uint32_t material_texture_count=material_v3?r.count(9):6;
        const uint32_t material_stride=material_v4?r.count(material_v5?148:84):(material_v2?68:(material_v1?44:0));
        uint32_t material_flags=0,material_depth_compare=0,material_alpha_compare=0,material_color_source=0,
                 material_color_destination=0,material_color_operation=0,material_alpha_source=0,
                 material_alpha_destination=0,material_alpha_operation=0,material_color_mask=0;
        float material_alpha_reference=0;
        if(material_v6) {
            material_flags=r.count(15);material_depth_compare=r.count(3);material_alpha_compare=r.count(3);material_alpha_reference=r.get<float>();
            material_color_source=r.count(10);material_color_destination=r.count(10);material_color_operation=r.count(4);
            material_alpha_source=r.count(10);material_alpha_destination=r.count(10);material_alpha_operation=r.count(4);material_color_mask=r.count(15);
        }
        std::vector<uint32_t> texture_bytes;
        const uint32_t postfx_texture_count=postfx_v3?(postfx_v4&&!postfx_v5?1u:2u):1u;
        for(uint32_t index=0;index<(material_v1?material_texture_count:(postfx_v1?postfx_texture_count:(atmosphere_v1?2u:1u)));++index) {
            TexturePacket texture;texture.width=r.count(4096);texture.height=r.count(4096);texture.row_bytes=r.count(16384);
            texture.format=TexturePacket::Format(r.count((material_v1 || postfx_v3)?5:((sky_v1 || atmosphere_v1)?5:2)));texture.min_filter=TexturePacket::Filter(r.count(1));
            texture.mag_filter=TexturePacket::Filter(r.count(1));texture.address_u=TexturePacket::Address(r.count(1));
            texture.address_v=TexturePacket::Address(r.count(1));
            if(atmosphere_v2){texture.mip_filter=TexturePacket::Filter(r.count(1));texture.max_anisotropy=r.count(16);}
            texture_bytes.push_back(r.count(64*1024*1024));
            p.textures.push_back(std::move(texture));
        }
        uint32_t sky_flags=0,sky_depth_compare=0,sky_alpha_compare=0,sky_color_source=0,sky_color_destination=0,
                 sky_color_operation=0,sky_alpha_source=0,sky_alpha_destination=0,sky_alpha_operation=0,sky_color_mask=0;
        float sky_alpha_reference=0;
        if(sky_v1 || atmosphere_v1) {
            sky_flags=r.count(15);sky_depth_compare=r.count(3);sky_alpha_compare=r.count(3);sky_alpha_reference=r.get<float>();
            sky_color_source=r.count(10);sky_color_destination=r.count(10);sky_color_operation=r.count(4);
            sky_alpha_source=r.count(10);sky_alpha_destination=r.count(10);sky_alpha_operation=r.count(4);sky_color_mask=r.count(15);
        }
        if(!p.width || !p.height || p.samples!=((textured_v2 || material_v1 || sky_v1 || atmosphere_v1)?2u:1u) || !p.frame_id || !p.draw_id || !p.resource_generation ||
           !vertex_count || !index_count || index_count%3) throw Error(ErrorCode::invalid_input,"Invalid textured scene capture identity/shape");
        p.stride=material_v1?material_stride:(atmosphere_v1?36:(postfx_v1?24:(sky_v2?48:28)));p.viewport={0,0,float(p.width),float(p.height),0,1};p.scissor={0,0,int32_t(p.width),int32_t(p.height)};
        p.vertices=r.bytes(vertex_count*p.stride);p.indices.resize(index_count);r.copy(p.indices.data(),index_count*4);
        p.vertex_shader.spirv=r.words(vertex_shader_bytes);p.pixel_shader.spirv=r.words(pixel_shader_bytes);
        if(material_v1) {
            if(material_v5) {p.vertex_constants.resize(256);r.copy(p.vertex_constants.data(),p.vertex_constants.size()*16);}
            p.pixel_constants.resize(256);r.copy(p.pixel_constants.data(),p.pixel_constants.size()*16);
        }
        if(postfx_v2) {
            p.pixel_constants.resize(postfx_v4?3:postfx_v3?2:1);r.copy(p.pixel_constants.data(),p.pixel_constants.size()*16);
            p.blend=bool(r.count(1));
            p.color_blend={DrawPacket::BlendFactor(r.count(10)),DrawPacket::BlendFactor(r.count(10)),DrawPacket::BlendOperation(r.count(4))};
            p.alpha_blend={DrawPacket::BlendFactor(r.count(10)),DrawPacket::BlendFactor(r.count(10)),DrawPacket::BlendOperation(r.count(4))};
        }
        for(size_t index=0;index<p.textures.size();++index) p.textures[index].rgba=r.bytes(texture_bytes[index]);
        p.initial_color.assign(size_t(p.width)*p.height*4,0);p.initial_depth.assign(size_t(p.width)*p.height,1.f);
        if(textured_v2 || material_v1 || sky_v1 || atmosphere_v1) {
            p.initial_color.resize(size_t(p.width)*p.height*p.samples*4);
            p.initial_depth.resize(size_t(p.width)*p.height*p.samples,1.f);
            p.blend=true;
            p.color_blend={DrawPacket::BlendFactor::source_alpha,DrawPacket::BlendFactor::inverse_source_alpha,DrawPacket::BlendOperation::add};
            p.alpha_blend=p.color_blend;
        }
        p.depth_test=true;p.depth_write=true;p.depth_compare=DrawPacket::Compare::less_equal;
        if(postfx_v1) {p.depth_test=false;p.depth_write=false;if(!postfx_v2)p.blend=false;}
        if(sky_v1 || atmosphere_v1) {
            p.depth_test=sky_flags&1;p.depth_write=sky_flags&2;p.alpha_test=sky_flags&4;p.blend=sky_flags&8;
            p.depth_compare=DrawPacket::Compare(sky_depth_compare);p.alpha_compare=DrawPacket::Compare(sky_alpha_compare);
            p.alpha_reference=sky_alpha_reference;p.color_write_mask=sky_color_mask;
            p.color_blend={DrawPacket::BlendFactor(sky_color_source),DrawPacket::BlendFactor(sky_color_destination),DrawPacket::BlendOperation(sky_color_operation)};
            p.alpha_blend={DrawPacket::BlendFactor(sky_alpha_source),DrawPacket::BlendFactor(sky_alpha_destination),DrawPacket::BlendOperation(sky_alpha_operation)};
        }
        if(material_v6) {
            p.depth_test=material_flags&1;p.depth_write=material_flags&2;p.alpha_test=material_flags&4;p.blend=material_flags&8;
            p.depth_compare=DrawPacket::Compare(material_depth_compare);p.alpha_compare=DrawPacket::Compare(material_alpha_compare);
            p.alpha_reference=material_alpha_reference;p.color_write_mask=material_color_mask;
            p.color_blend={DrawPacket::BlendFactor(material_color_source),DrawPacket::BlendFactor(material_color_destination),DrawPacket::BlendOperation(material_color_operation)};
            p.alpha_blend={DrawPacket::BlendFactor(material_alpha_source),DrawPacket::BlendFactor(material_alpha_destination),DrawPacket::BlendOperation(material_alpha_operation)};
        }
        if(r.offset!=r.data.size()) throw Error(ErrorCode::invalid_input,"Trailing textured scene capture data");
        validate_packet(p);return p;
    }
    const bool scene_v2=!std::memcmp(magic,"THP8NSC2",8);
    const bool scene_depth_v2=!std::memcmp(magic,"THP8NDP2",8);
    const bool scene_depth=scene_depth_v2 || !std::memcmp(magic,"THP8NDP1",8);
    const bool scene_depth_textured=!std::memcmp(magic,"THP8NDA1",8);
    const bool scene_depth_textured_v3=!std::memcmp(magic,"THP8NDA3",8);
    const bool scene_depth_textured_v2=scene_depth_textured_v3 || !std::memcmp(magic,"THP8NDA2",8);
    const bool any_depth_textured=scene_depth_textured || scene_depth_textured_v2;
    if(any_depth_textured || scene_depth || scene_v2 || !std::memcmp(magic,"THP8NSC1",8)) {
        DrawPacket p;p.abi=scene_depth_textured_v2?DrawPacket::Abi::scene_depth_textured_v2:(scene_depth_textured?DrawPacket::Abi::scene_depth_textured_v1:(scene_depth?DrawPacket::Abi::scene_depth_v1:(scene_v2?DrawPacket::Abi::scene_color_v1:DrawPacket::Abi::authored_color_v1)));
        p.width=r.count(4096);p.height=r.count(4096);p.samples=r.count(2);
        p.frame_id=r.get<uint64_t>();p.draw_id=r.get<uint64_t>();p.resource_generation=r.get<uint64_t>();
        const auto vertex_count=r.count(1024*1024),index_count=r.count(1024*1024);
        const auto vertex_shader_bytes=r.count(1048576),pixel_shader_bytes=r.count(1048576);
        uint32_t texture_bytes=0;
        if(any_depth_textured) {
            TexturePacket texture;texture.width=r.count(4096);texture.height=r.count(4096);texture.row_bytes=r.count(16384);
            texture.format=TexturePacket::Format(r.count(2));texture.min_filter=TexturePacket::Filter(r.count(1));
            texture.mag_filter=TexturePacket::Filter(r.count(1));texture.address_u=TexturePacket::Address(r.count(1));
            texture.address_v=TexturePacket::Address(r.count(1));texture_bytes=r.count(64*1024*1024);p.textures.push_back(std::move(texture));
            if(scene_depth_textured_v2) p.alpha_reference=r.get<float>();
        }
        if(scene_depth_v2 || scene_depth_textured_v3) {
            p.depth_bias_constant_factor=r.get<float>();p.depth_bias_slope_factor=r.get<float>();
        }
        const bool samples_valid=(scene_depth || any_depth_textured)?(p.samples==1 || p.samples==2):p.samples==(scene_v2?2u:1u);
        if(!p.width || !p.height || !samples_valid || !p.frame_id || !p.draw_id || !p.resource_generation ||
           !vertex_count || !index_count || index_count%3) throw Error(ErrorCode::invalid_input,"Invalid scene capture identity/shape");
        p.stride=any_depth_textured?20:28;p.viewport={0,0,float(p.width),float(p.height),0,1};p.scissor={0,0,int32_t(p.width),int32_t(p.height)};
        p.vertices=r.bytes(vertex_count*p.stride);p.indices.resize(index_count);r.copy(p.indices.data(),index_count*4);
        p.vertex_shader.spirv=r.words(vertex_shader_bytes);p.pixel_shader.spirv=r.words(pixel_shader_bytes);
        if(any_depth_textured) p.textures[0].rgba=r.bytes(texture_bytes);
        p.initial_color.assign(size_t(p.width)*p.height*4,0);p.initial_depth.assign(size_t(p.width)*p.height,1.f);
        if(scene_v2 || scene_depth || any_depth_textured) {
            p.initial_color.resize(size_t(p.width)*p.height*p.samples*4);
            p.initial_depth.resize(size_t(p.width)*p.height*p.samples,1.f);
        }
        p.depth_test=true;p.depth_write=true;p.depth_compare=DrawPacket::Compare::less_equal;
        if(scene_depth_textured_v2) {p.alpha_test=true;p.alpha_compare=DrawPacket::Compare::greater;}
        if(scene_depth || any_depth_textured) p.color_write_mask=0;
        if(r.offset!=r.data.size()) throw Error(ErrorCode::invalid_input,"Trailing scene capture data");
        validate_packet(p);return p;
    }
    const bool dual=!std::memcmp(magic,"THP8NDU1",8);
    if(!dual && std::memcmp(magic,"THP8NDD1",8)) throw Error(ErrorCode::invalid_input,"Unknown native capture schema");
    DrawPacket p; p.abi=DrawPacket::Abi::retail_ui_v1;
    p.width=r.count(4096); p.height=r.count(4096); p.samples=r.count(2);
    if(!p.width || !p.height || !p.samples || uint64_t(p.width)*p.height*p.samples>4*1024*1024)
        throw Error(ErrorCode::invalid_input,"Invalid native capture dimensions");
    p.frame_id=r.get<uint64_t>(); p.draw_id=r.get<uint64_t>(); p.resource_generation=r.get<uint64_t>();
    if(!p.draw_id || !p.resource_generation) throw Error(ErrorCode::invalid_input,"Missing capture identity");
    p.stride=dual?36:28;
    r.copy(p.viewport.data(),24); r.copy(p.scissor.data(),16);
    r.copy(p.ndc_scale.data(),16); r.copy(p.ndc_offset.data(),16);
    p.vertex_constants.resize(256);
    r.copy(p.vertex_constants[154].data(),16); r.copy(p.vertex_constants[255].data(),16);
    if(dual) {p.pixel_constants.resize(256);r.copy(p.pixel_constants[255].data(),16);}
    const auto flags=r.count(15);
    p.depth_test=flags&1; p.depth_write=flags&2; p.alpha_test=flags&4; p.blend=flags&8;
    p.depth_compare=DrawPacket::Compare(r.count(3)); p.alpha_compare=DrawPacket::Compare(r.count(3));
    p.alpha_reference=r.get<float>();
    for(auto* channel:{&p.color_blend,&p.alpha_blend}) {
        channel->source=DrawPacket::BlendFactor(r.count(10)); channel->destination=DrawPacket::BlendFactor(r.count(10));
        channel->operation=DrawPacket::BlendOperation(r.count(4));
    }
    p.color_write_mask=r.count(15);
    std::vector<uint32_t> texture_sizes;
    for(unsigned index=0;index<(dual?2u:1u);++index) {
        TexturePacket t; t.format=TexturePacket::Format(r.count(2));
        t.width=r.count(4096); t.height=r.count(4096); t.row_bytes=r.count(16384);
        t.min_filter=TexturePacket::Filter(r.count(1)); t.mag_filter=TexturePacket::Filter(r.count(1));
        t.address_u=TexturePacket::Address(r.count(1)); t.address_v=TexturePacket::Address(r.count(1));
        texture_sizes.push_back(r.count(16*1024*1024));
        p.textures.push_back(std::move(t));
    }
    const auto vertex_source_bytes=r.count(65536), pixel_source_bytes=r.count(65536);
    const auto vertex_shader_bytes=r.count(1048576), pixel_shader_bytes=r.count(1048576);
    // NDD1 retains native-endian geometry for backwards compatibility. Route
    // both captured and title-produced quads through the same owned expansion.
    bind_ui_geometry(p,decode_ui_quads(r.bytes(dual?144:112),p.stride,UiByteOrder::little_endian));
    p.vertex_shader.source_hash=dual?0x8AD8A17EC2D63185ull:0xDD3D2FB34BD5D585ull;
    p.pixel_shader.source_hash=dual?0xC58F737150D97311ull:0x9567C79307ACC6F5ull;
    p.vertex_shader.source_words=r.words(vertex_source_bytes); p.pixel_shader.source_words=r.words(pixel_source_bytes);
    p.vertex_shader.spirv=r.words(vertex_shader_bytes); p.pixel_shader.spirv=r.words(pixel_shader_bytes);
    for(size_t i=0;i<p.textures.size();++i) p.textures[i].rgba=r.bytes(texture_sizes[i]);
    const size_t samples=size_t(p.width)*p.height*p.samples;
    p.initial_color.resize(samples*4); p.initial_depth.resize(samples);
    for(size_t i=0;i<samples;++i) {
        r.copy(p.initial_color.data()+i*4,4); p.initial_depth[i]=r.get<float>();
    }
    if(r.offset!=r.data.size()) throw Error(ErrorCode::invalid_input,"Trailing native capture data");
    validate_packet(p);
    return p;
}
void save_scene_color_capture(const DrawPacket& p,const std::filesystem::path& path) {
    static_assert(std::endian::native==std::endian::little);
    validate_legacy_capture(p);
    if(p.abi!=DrawPacket::Abi::scene_color_v1 || p.stride!=28 ||
       p.vertices.empty() || p.vertices.size()%p.stride || p.indices.empty() ||
       p.indices.size()%3 || !p.textures.empty() ||
       p.vertex_shader.spirv.empty() || p.pixel_shader.spirv.empty())
        throw Error(ErrorCode::invalid_input,"Scene color capture packet shape");
    std::vector<uint8_t> bytes;
    auto put=[&]<class T>(const T& value) {
        static_assert(std::is_trivially_copyable_v<T>);
        const auto* first=reinterpret_cast<const uint8_t*>(&value);
        bytes.insert(bytes.end(),first,first+sizeof(T));
    };
    auto append=[&](const void* data,size_t size) {
        const auto* first=static_cast<const uint8_t*>(data);
        if(size) bytes.insert(bytes.end(),first,first+size);
    };
    append("THP8NSC2",8);put(p.width);put(p.height);put(p.samples);put(p.frame_id);put(p.draw_id);put(p.resource_generation);
    put(uint32_t(p.vertices.size()/p.stride));put(uint32_t(p.indices.size()));
    put(uint32_t(p.vertex_shader.spirv.size()*4));put(uint32_t(p.pixel_shader.spirv.size()*4));
    append(p.vertices.data(),p.vertices.size());append(p.indices.data(),p.indices.size()*4);
    append(p.vertex_shader.spirv.data(),p.vertex_shader.spirv.size()*4);
    append(p.pixel_shader.spirv.data(),p.pixel_shader.spirv.size()*4);
    const auto parent=path.parent_path().empty()?std::filesystem::path("."):path.parent_path();
    if(std::filesystem::space(parent).available<bytes.size()+64*1024*1024)
        throw Error(ErrorCode::backpressure,"Insufficient scene color capture space");
    auto pending=path;pending+=".pending";std::ofstream out(pending,std::ios::binary|std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());out.close();
    if(!out) throw Error(ErrorCode::invalid_input,"Scene color capture write");
    std::filesystem::rename(pending,path);
}
void save_scene_sky_capture(const DrawPacket& p,const std::filesystem::path& path) {
    static_assert(std::endian::native==std::endian::little);
    validate_legacy_capture(p);
    if(p.abi==DrawPacket::Abi::scene_fog_v1)throw Error(ErrorCode::unsupported,
        "Native fog inputs require the complete memfd/title-archive codec");
    if(p.abi!=DrawPacket::Abi::scene_textured_v1 || (p.stride!=28 && p.stride!=48) || p.vertices.empty() ||
       p.vertices.size()%p.stride || p.indices.empty() || p.indices.size()%3 || p.textures.size()!=1 ||
       p.vertex_shader.spirv.empty() || p.pixel_shader.spirv.empty())
        throw Error(ErrorCode::invalid_input,"Scene sky capture packet shape");
    std::vector<uint8_t> bytes;auto put=[&]<class T>(const T& value){const auto* first=reinterpret_cast<const uint8_t*>(&value);bytes.insert(bytes.end(),first,first+sizeof(T));};
    auto append=[&](const void* data,size_t size){const auto* first=static_cast<const uint8_t*>(data);if(size)bytes.insert(bytes.end(),first,first+size);};
    append(p.stride==48?"THP8NSK2":"THP8NSK1",8);put(p.width);put(p.height);put(p.samples);put(p.frame_id);put(p.draw_id);put(p.resource_generation);
    put(uint32_t(p.vertices.size()/p.stride));put(uint32_t(p.indices.size()));put(uint32_t(p.vertex_shader.spirv.size()*4));put(uint32_t(p.pixel_shader.spirv.size()*4));
    const auto& texture=p.textures[0];put(texture.width);put(texture.height);put(texture.row_bytes);put(uint32_t(texture.format));
    put(uint32_t(texture.min_filter));put(uint32_t(texture.mag_filter));put(uint32_t(texture.address_u));put(uint32_t(texture.address_v));put(uint32_t(texture.rgba.size()));
    put(uint32_t(p.depth_test)|(uint32_t(p.depth_write)<<1)|(uint32_t(p.alpha_test)<<2)|(uint32_t(p.blend)<<3));
    put(uint32_t(p.depth_compare));put(uint32_t(p.alpha_compare));put(p.alpha_reference);
    for(const auto& channel:{p.color_blend,p.alpha_blend}){put(uint32_t(channel.source));put(uint32_t(channel.destination));put(uint32_t(channel.operation));}
    put(p.color_write_mask);append(p.vertices.data(),p.vertices.size());append(p.indices.data(),p.indices.size()*4);
    append(p.vertex_shader.spirv.data(),p.vertex_shader.spirv.size()*4);append(p.pixel_shader.spirv.data(),p.pixel_shader.spirv.size()*4);
    append(texture.rgba.data(),texture.rgba.size());const auto parent=path.parent_path().empty()?std::filesystem::path("."):path.parent_path();
    if(std::filesystem::space(parent).available<bytes.size()+64*1024*1024)throw Error(ErrorCode::backpressure,"Insufficient scene sky capture space");
    auto pending=path;pending+=".pending";std::ofstream out(pending,std::ios::binary|std::ios::trunc);out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());out.close();
    if(!out)throw Error(ErrorCode::invalid_input,"Scene sky capture write");std::filesystem::rename(pending,path);
}
void save_scene_textured_capture(const DrawPacket& p,const std::filesystem::path& path) {
    static_assert(std::endian::native==std::endian::little);validate_legacy_capture(p);
    if(!p.pixel_constants.empty())throw Error(ErrorCode::unsupported,
        "World textured pixel constants require the complete memfd/title-archive codec");
    if(p.abi!=DrawPacket::Abi::scene_textured_v1||p.stride!=28||p.vertices.empty()||p.vertices.size()%p.stride||
       p.indices.empty()||p.indices.size()%3||p.textures.size()!=1||p.vertex_shader.spirv.empty()||p.pixel_shader.spirv.empty())
        throw Error(ErrorCode::invalid_input,"Scene textured capture packet shape");
    std::vector<uint8_t> bytes;auto put=[&]<class T>(const T& value){const auto* first=reinterpret_cast<const uint8_t*>(&value);bytes.insert(bytes.end(),first,first+sizeof(T));};
    auto append=[&](const void* data,size_t size){const auto* first=static_cast<const uint8_t*>(data);if(size)bytes.insert(bytes.end(),first,first+size);};
    append("THP8NST2",8);put(p.width);put(p.height);put(p.samples);put(p.frame_id);put(p.draw_id);put(p.resource_generation);
    put(uint32_t(p.vertices.size()/p.stride));put(uint32_t(p.indices.size()));put(uint32_t(p.vertex_shader.spirv.size()*4));put(uint32_t(p.pixel_shader.spirv.size()*4));
    const auto& texture=p.textures[0];put(texture.width);put(texture.height);put(texture.row_bytes);put(uint32_t(texture.format));
    put(uint32_t(texture.min_filter));put(uint32_t(texture.mag_filter));put(uint32_t(texture.address_u));put(uint32_t(texture.address_v));put(uint32_t(texture.rgba.size()));
    append(p.vertices.data(),p.vertices.size());append(p.indices.data(),p.indices.size()*4);append(p.vertex_shader.spirv.data(),p.vertex_shader.spirv.size()*4);
    append(p.pixel_shader.spirv.data(),p.pixel_shader.spirv.size()*4);append(texture.rgba.data(),texture.rgba.size());
    const auto parent=path.parent_path().empty()?std::filesystem::path("."):path.parent_path();if(std::filesystem::space(parent).available<bytes.size()+64*1024*1024)
        throw Error(ErrorCode::backpressure,"Insufficient scene textured capture space");auto pending=path;pending+=".pending";
    std::ofstream out(pending,std::ios::binary|std::ios::trunc);out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());out.close();
    if(!out)throw Error(ErrorCode::invalid_input,"Scene textured capture write");std::filesystem::rename(pending,path);
}
void save_scene_depth_capture(const DrawPacket& p,const std::filesystem::path& path) {
    static_assert(std::endian::native==std::endian::little);validate_legacy_capture(p);
    const bool textured=p.abi==DrawPacket::Abi::scene_depth_textured_v2;
    if((!textured&&p.abi!=DrawPacket::Abi::scene_depth_v1)||p.stride!=(textured?20u:28u)||p.vertices.empty()||p.vertices.size()%p.stride||
       p.indices.empty()||p.indices.size()%3||p.textures.size()!=(textured?1u:0u)||p.vertex_shader.spirv.empty()||p.pixel_shader.spirv.empty())
        throw Error(ErrorCode::invalid_input,"Scene depth capture packet shape");
    std::vector<uint8_t> bytes;auto put=[&]<class T>(const T& value){const auto* first=reinterpret_cast<const uint8_t*>(&value);bytes.insert(bytes.end(),first,first+sizeof(T));};
    auto append=[&](const void* data,size_t size){const auto* first=static_cast<const uint8_t*>(data);if(size)bytes.insert(bytes.end(),first,first+size);};
    append(textured?"THP8NDA3":"THP8NDP2",8);put(p.width);put(p.height);put(p.samples);put(p.frame_id);put(p.draw_id);put(p.resource_generation);
    put(uint32_t(p.vertices.size()/p.stride));put(uint32_t(p.indices.size()));put(uint32_t(p.vertex_shader.spirv.size()*4));put(uint32_t(p.pixel_shader.spirv.size()*4));
    if(textured){const auto& texture=p.textures[0];put(texture.width);put(texture.height);put(texture.row_bytes);put(uint32_t(texture.format));put(uint32_t(texture.min_filter));
        put(uint32_t(texture.mag_filter));put(uint32_t(texture.address_u));put(uint32_t(texture.address_v));put(uint32_t(texture.rgba.size()));put(p.alpha_reference);}
    put(p.depth_bias_constant_factor);put(p.depth_bias_slope_factor);
    append(p.vertices.data(),p.vertices.size());append(p.indices.data(),p.indices.size()*4);append(p.vertex_shader.spirv.data(),p.vertex_shader.spirv.size()*4);
    append(p.pixel_shader.spirv.data(),p.pixel_shader.spirv.size()*4);if(textured)append(p.textures[0].rgba.data(),p.textures[0].rgba.size());
    const auto parent=path.parent_path().empty()?std::filesystem::path("."):path.parent_path();if(std::filesystem::space(parent).available<bytes.size()+64*1024*1024)
        throw Error(ErrorCode::backpressure,"Insufficient scene depth capture space");auto pending=path;pending+=".pending";
    std::ofstream out(pending,std::ios::binary|std::ios::trunc);out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());out.close();
    if(!out)throw Error(ErrorCode::invalid_input,"Scene depth capture write");std::filesystem::rename(pending,path);
}
void save_scene_atmosphere_capture(const DrawPacket& p,const std::filesystem::path& path) {
    static_assert(std::endian::native==std::endian::little);validate_legacy_capture(p);
    if(p.abi!=DrawPacket::Abi::scene_atmosphere_v1||p.stride!=36||p.vertices.empty()||p.vertices.size()%p.stride||p.indices.empty()||
       p.indices.size()%3||p.textures.size()!=2||p.vertex_shader.spirv.empty()||p.pixel_shader.spirv.empty())
        throw Error(ErrorCode::invalid_input,"Scene atmosphere capture packet shape");
    std::vector<uint8_t> bytes;auto put=[&]<class T>(const T& value){const auto* first=reinterpret_cast<const uint8_t*>(&value);bytes.insert(bytes.end(),first,first+sizeof(T));};
    auto append=[&](const void* data,size_t size){const auto* first=static_cast<const uint8_t*>(data);if(size)bytes.insert(bytes.end(),first,first+size);};
    append("THP8NAT2",8);put(p.width);put(p.height);put(p.samples);put(p.frame_id);put(p.draw_id);put(p.resource_generation);
    put(uint32_t(p.vertices.size()/p.stride));put(uint32_t(p.indices.size()));put(uint32_t(p.vertex_shader.spirv.size()*4));put(uint32_t(p.pixel_shader.spirv.size()*4));
    for(const auto& texture:p.textures){put(texture.width);put(texture.height);put(texture.row_bytes);put(uint32_t(texture.format));put(uint32_t(texture.min_filter));
        put(uint32_t(texture.mag_filter));put(uint32_t(texture.address_u));put(uint32_t(texture.address_v));put(uint32_t(texture.mip_filter));
        put(texture.max_anisotropy);put(uint32_t(texture.rgba.size()));}
    put(uint32_t(p.depth_test)|(uint32_t(p.depth_write)<<1)|(uint32_t(p.alpha_test)<<2)|(uint32_t(p.blend)<<3));put(uint32_t(p.depth_compare));
    put(uint32_t(p.alpha_compare));put(p.alpha_reference);for(const auto& channel:{p.color_blend,p.alpha_blend}){put(uint32_t(channel.source));
        put(uint32_t(channel.destination));put(uint32_t(channel.operation));}put(p.color_write_mask);
    append(p.vertices.data(),p.vertices.size());append(p.indices.data(),p.indices.size()*4);append(p.vertex_shader.spirv.data(),p.vertex_shader.spirv.size()*4);
    append(p.pixel_shader.spirv.data(),p.pixel_shader.spirv.size()*4);for(const auto& texture:p.textures)append(texture.rgba.data(),texture.rgba.size());
    const auto parent=path.parent_path().empty()?std::filesystem::path("."):path.parent_path();if(std::filesystem::space(parent).available<bytes.size()+64*1024*1024)
        throw Error(ErrorCode::backpressure,"Insufficient scene atmosphere capture space");auto pending=path;pending+=".pending";
    std::ofstream out(pending,std::ios::binary|std::ios::trunc);out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());out.close();
    if(!out)throw Error(ErrorCode::invalid_input,"Scene atmosphere capture write");std::filesystem::rename(pending,path);
}
void save_scene_material_capture(const DrawPacket& p,const std::filesystem::path& path) {
    static_assert(std::endian::native==std::endian::little);validate_legacy_capture(p);
    if(p.abi!=DrawPacket::Abi::scene_material_v1||p.stride!=148||p.vertices.empty()||p.vertices.size()%p.stride||p.indices.empty()||
       p.indices.size()%3||p.textures.size()<6||p.textures.size()>9||p.vertex_constants.size()!=256||p.pixel_constants.size()!=256||p.vertex_shader.spirv.empty()||p.pixel_shader.spirv.empty())
        throw Error(ErrorCode::invalid_input,"Scene material capture packet shape");
    std::vector<uint8_t> bytes;auto put=[&]<class T>(const T& value){const auto* first=reinterpret_cast<const uint8_t*>(&value);bytes.insert(bytes.end(),first,first+sizeof(T));};
    auto append=[&](const void* data,size_t size){const auto* first=static_cast<const uint8_t*>(data);if(size)bytes.insert(bytes.end(),first,first+size);};
    append("THP8NMTA",8);put(p.width);put(p.height);put(p.samples);put(p.frame_id);put(p.draw_id);put(p.resource_generation);
    put(uint32_t(p.vertices.size()/p.stride));put(uint32_t(p.indices.size()));put(uint32_t(p.vertex_shader.spirv.size()*4));put(uint32_t(p.pixel_shader.spirv.size()*4));
    put(uint32_t(p.textures.size()));put(p.stride);
    put(uint32_t(p.depth_test)|(uint32_t(p.depth_write)<<1)|(uint32_t(p.alpha_test)<<2)|(uint32_t(p.blend)<<3));put(uint32_t(p.depth_compare));
    put(uint32_t(p.alpha_compare));put(p.alpha_reference);for(const auto& channel:{p.color_blend,p.alpha_blend}){put(uint32_t(channel.source));
        put(uint32_t(channel.destination));put(uint32_t(channel.operation));}put(p.color_write_mask);
    for(const auto& texture:p.textures){put(texture.width);put(texture.height);put(texture.row_bytes);put(uint32_t(texture.format));put(uint32_t(texture.min_filter));
        put(uint32_t(texture.mag_filter));put(uint32_t(texture.address_u));put(uint32_t(texture.address_v));put(uint32_t(texture.rgba.size()));}
    append(p.vertices.data(),p.vertices.size());append(p.indices.data(),p.indices.size()*4);append(p.vertex_shader.spirv.data(),p.vertex_shader.spirv.size()*4);
    append(p.pixel_shader.spirv.data(),p.pixel_shader.spirv.size()*4);append(p.vertex_constants.data(),p.vertex_constants.size()*sizeof(p.vertex_constants[0]));
    append(p.pixel_constants.data(),p.pixel_constants.size()*sizeof(p.pixel_constants[0]));
    for(const auto& texture:p.textures)append(texture.rgba.data(),texture.rgba.size());
    const auto parent=path.parent_path().empty()?std::filesystem::path("."):path.parent_path();if(std::filesystem::space(parent).available<bytes.size()+64*1024*1024)
        throw Error(ErrorCode::backpressure,"Insufficient scene material capture space");auto pending=path;pending+=".pending";
    std::ofstream out(pending,std::ios::binary|std::ios::trunc);out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());out.close();
    if(!out)throw Error(ErrorCode::invalid_input,"Scene material capture write");std::filesystem::rename(pending,path);
}
void save_postfx_capture(const DrawPacket& p,const std::filesystem::path& path) {
    static_assert(std::endian::native==std::endian::little);
    validate_legacy_capture(p);
    if(p.native_texture_mask || p.abi!=DrawPacket::Abi::postfx_downsample_v1 || !p.stride ||
       p.vertices.size()%p.stride || p.indices.size()%3 || p.textures.empty() ||
       p.textures.size()>2 || p.pixel_constants.size()>3 ||
       p.vertex_shader.spirv.empty() || p.pixel_shader.spirv.empty())
        throw Error(ErrorCode::invalid_input,"Postfx capture packet shape");
    std::vector<uint8_t> bytes;
    auto put=[&]<class T>(const T& value) {
        static_assert(std::is_trivially_copyable_v<T>);
        const auto* first=reinterpret_cast<const uint8_t*>(&value);
        bytes.insert(bytes.end(),first,first+sizeof(T));
    };
    auto append=[&](const void* data,size_t size) {
        const auto* first=static_cast<const uint8_t*>(data);
        if(size) bytes.insert(bytes.end(),first,first+size);
    };
    const char* magic=p.pixel_constants.size()==3?(p.textures.size()==2?"THP8NPF5":"THP8NPF4"):
        p.pixel_constants.size()==2?"THP8NPF3":p.pixel_constants.size()==1?"THP8NPF2":"THP8NPF1";
    append(magic,8);put(p.width);put(p.height);put(p.samples);put(p.frame_id);put(p.draw_id);put(p.resource_generation);
    put(uint32_t(p.vertices.size()/p.stride));put(uint32_t(p.indices.size()));
    put(uint32_t(p.vertex_shader.spirv.size()*4));put(uint32_t(p.pixel_shader.spirv.size()*4));
    for(const auto& texture:p.textures) {
        put(texture.width);put(texture.height);put(texture.row_bytes);put(uint32_t(texture.format));
        put(uint32_t(texture.min_filter));put(uint32_t(texture.mag_filter));
        put(uint32_t(texture.address_u));put(uint32_t(texture.address_v));put(uint32_t(texture.rgba.size()));
    }
    append(p.vertices.data(),p.vertices.size());append(p.indices.data(),p.indices.size()*4);
    append(p.vertex_shader.spirv.data(),p.vertex_shader.spirv.size()*4);
    append(p.pixel_shader.spirv.data(),p.pixel_shader.spirv.size()*4);
    append(p.pixel_constants.data(),p.pixel_constants.size()*sizeof(p.pixel_constants[0]));
    if(!p.pixel_constants.empty()) {
        put(uint32_t(p.blend));
        for(const auto& channel:{p.color_blend,p.alpha_blend}) {
            put(uint32_t(channel.source));put(uint32_t(channel.destination));put(uint32_t(channel.operation));
        }
    }
    for(const auto& texture:p.textures) append(texture.rgba.data(),texture.rgba.size());
    if(bytes.size()>64*1024*1024) throw Error(ErrorCode::invalid_input,"Postfx capture byte budget");
    const auto parent=path.parent_path().empty()?std::filesystem::path("."):path.parent_path();
    if(std::filesystem::space(parent).available<bytes.size()+64*1024*1024)
        throw Error(ErrorCode::backpressure,"Insufficient postfx capture space");
    auto pending=path;pending+=".pending";std::ofstream out(pending,std::ios::binary|std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());out.close();
    if(!out) throw Error(ErrorCode::invalid_input,"Postfx capture write");
    std::filesystem::rename(pending,path);
}
}
