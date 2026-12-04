#include "title_packet_io.h"
#include "renderer.h"
#include <bit>
#include <cstring>
#include <fstream>
#include <cmath>
namespace thps::native_renderer {
namespace {
struct Writer {
    std::vector<uint8_t> bytes;
    template<class T> void scalar(T value) {
        static_assert(std::is_trivially_copyable_v<T>);
        const auto* p=reinterpret_cast<const uint8_t*>(&value);bytes.insert(bytes.end(),p,p+sizeof(T));
    }
    template<class T> void vector(const std::vector<T>& value) {
        scalar(uint32_t(value.size()));
        const auto* p=reinterpret_cast<const uint8_t*>(value.data());
        if(!value.empty()) bytes.insert(bytes.end(),p,p+value.size()*sizeof(T));
    }
};
struct Reader {
    std::vector<uint8_t> bytes;size_t offset=0;
    void read(void* out,size_t size) {
        if(size>bytes.size()-offset) throw Error(ErrorCode::invalid_input,"Truncated title packet");
        if(size) std::memcpy(out,bytes.data()+offset,size);offset+=size;
    }
    template<class T> T scalar() {T value;read(&value,sizeof(value));return value;}
    template<class T> std::vector<T> vector(size_t maximum) {
        const auto count=scalar<uint32_t>();
        if(count>maximum || count>(bytes.size()-offset)/sizeof(T)) throw Error(ErrorCode::invalid_input,"Title packet vector bounds");
        std::vector<T> result(count);read(result.data(),count*sizeof(T));return result;
    }
};
void write_packet_file(const std::filesystem::path& path,const std::vector<uint8_t>& bytes) {
    // Leave headroom even if the bounded live consumer exits unexpectedly.
    if(std::filesystem::space(path.parent_path().empty()?".":path.parent_path()).available<bytes.size()+64*1024*1024)
        throw Error(ErrorCode::backpressure,"Insufficient free space for native title packet");
    auto temporary=path;temporary+=".pending";
    std::ofstream file(temporary,std::ios::binary|std::ios::trunc);
    file.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());file.close();
    if(!file) throw Error(ErrorCode::invalid_input,"Title packet write");
    std::filesystem::rename(temporary,path);
}
}
void save_title_packet(const DrawPacket& p,const std::filesystem::path& path) {
    static_assert(std::endian::native==std::endian::little);
    validate_packet(p,false);
    if(p.shader_controls)throw Error(ErrorCode::unsupported,"Legacy title packet cannot encode shader controls");
    if(p.stencil_equal) throw Error(ErrorCode::unsupported,"Title packet ABI does not encode stencil testing");
    if(p.abi!=DrawPacket::Abi::retail_ui_v1 || !p.frame_id || !p.draw_id || !p.resource_generation)
        throw Error(ErrorCode::invalid_input,"Title packet identity missing");
    Writer w;w.scalar(uint64_t(0x32504c38504854)); // THP8LP2, NUL
    w.scalar(p.frame_id);w.scalar(p.draw_id);w.scalar(p.resource_generation);
    w.scalar(p.width);w.scalar(p.height);w.scalar(p.samples);w.scalar(p.stride);
    w.scalar(p.viewport);w.scalar(p.scissor);w.scalar(p.ndc_scale);w.scalar(p.ndc_offset);w.scalar(p.gamma_ramp_256.value());
    for(bool value:{p.depth_test,p.depth_write,p.alpha_test,p.blend}) w.scalar(uint32_t(value));
    w.scalar(uint32_t(p.depth_compare));w.scalar(uint32_t(p.alpha_compare));w.scalar(p.alpha_reference);w.scalar(p.color_write_mask);
    for(const auto& channel:{p.color_blend,p.alpha_blend}) {
        w.scalar(uint32_t(channel.source));w.scalar(uint32_t(channel.destination));w.scalar(uint32_t(channel.operation));
    }
    w.vector(vertex_bytes_copy(p));w.vector(p.indices);w.vector(p.vertex_constants);w.vector(p.pixel_constants);
    for(const auto* shader:{&p.vertex_shader,&p.pixel_shader}) {
        if(!shader->specialization.empty()) throw Error(ErrorCode::unsupported,"Title packet specialization");
        w.scalar(shader->source_hash);w.vector(shader->source_words.value());w.vector(shader->spirv.value());
    }
    w.scalar(uint32_t(p.textures.size()));
    for(const auto& texture:p.textures) {
        if(texture.dimension!=TexturePacket::Dimension::image_2d)throw Error(ErrorCode::unsupported,"Legacy title packet does not encode cubes");
        w.scalar(texture.width);w.scalar(texture.height);w.scalar(texture.row_bytes);w.scalar(uint32_t(texture.format));
        w.scalar(uint32_t(texture.min_filter));w.scalar(uint32_t(texture.mag_filter));
        w.scalar(uint32_t(texture.address_u));w.scalar(uint32_t(texture.address_v));w.vector(texture.rgba);
    }
    if(w.bytes.size()>64*1024*1024) throw Error(ErrorCode::invalid_input,"Title packet byte budget");
    write_packet_file(path,w.bytes);
}
static void validate_clear(const TitleFrameClear& clear) {
    if(!clear.frame_id || !clear.draw_id || !clear.resource_generation ||
       !clear.width || !clear.height || clear.width>4096 || clear.height>4096 ||
       (clear.samples!=1 && clear.samples!=2) ||
       !std::isfinite(clear.value.depth) || clear.value.depth<0 || clear.value.depth>1)
        throw Error(ErrorCode::invalid_input,"Title clear identity/shape/value");
}
void save_title_clear(const TitleFrameClear& clear,const std::filesystem::path& path) {
    static_assert(std::endian::native==std::endian::little);
    validate_clear(clear);Writer w;
    w.scalar(uint64_t(0x31434c38504854)); // THP8LC1, NUL
    w.scalar(clear.frame_id);w.scalar(clear.draw_id);w.scalar(clear.resource_generation);
    w.scalar(clear.width);w.scalar(clear.height);w.scalar(clear.samples);
    w.scalar(clear.value.color);w.scalar(clear.value.depth);w.scalar(uint32_t(clear.value.stencil));
    write_packet_file(path,w.bytes);
}
TitleFrameClear load_title_clear(const std::filesystem::path& path) {
    static_assert(std::endian::native==std::endian::little);
    std::ifstream file(path,std::ios::binary|std::ios::ate);
    if(!file || file.tellg()!=56) throw Error(ErrorCode::invalid_input,"Title clear file bounds");
    Reader r;r.bytes.resize(56);file.seekg(0);file.read(reinterpret_cast<char*>(r.bytes.data()),56);
    if(!file || r.scalar<uint64_t>()!=0x31434c38504854) throw Error(ErrorCode::invalid_input,"Title clear read/magic");
    TitleFrameClear clear;clear.frame_id=r.scalar<uint64_t>();clear.draw_id=r.scalar<uint64_t>();
    clear.resource_generation=r.scalar<uint64_t>();clear.width=r.scalar<uint32_t>();
    clear.height=r.scalar<uint32_t>();clear.samples=r.scalar<uint32_t>();
    clear.value.color=r.scalar<std::array<uint8_t,4>>();clear.value.depth=r.scalar<float>();
    const auto stencil=r.scalar<uint32_t>();
    if(stencil>255) throw Error(ErrorCode::invalid_input,"Title clear stencil value");
    clear.value.stencil=uint8_t(stencil);validate_clear(clear);return clear;
}
void bind_title_clear(DrawPacket& packet,const TitleFrameClear& clear) {
    validate_clear(clear);
    if(packet.frame_id!=clear.frame_id || packet.draw_id<=clear.draw_id ||
       packet.width!=clear.width || packet.height!=clear.height || packet.samples!=clear.samples ||
       packet.initial_clear || !packet.initial_color.empty() || !packet.initial_depth.empty())
        throw Error(ErrorCode::invalid_input,"Title clear frame/order/target/initial-state mismatch");
    packet.initial_clear=clear.value;
}
DrawPacket load_title_packet(const std::filesystem::path& path) {
    static_assert(std::endian::native==std::endian::little);
    std::ifstream file(path,std::ios::binary|std::ios::ate);auto size=file.tellg();
    if(!file || size<128 || size>64*1024*1024) throw Error(ErrorCode::invalid_input,"Title packet file bounds");
    Reader r;r.bytes.resize(size);file.seekg(0);file.read(reinterpret_cast<char*>(r.bytes.data()),size);
    if(!file || r.scalar<uint64_t>()!=0x32504c38504854) throw Error(ErrorCode::invalid_input,"Title packet schema");
    DrawPacket p;p.abi=DrawPacket::Abi::retail_ui_v1;
    p.frame_id=r.scalar<uint64_t>();p.draw_id=r.scalar<uint64_t>();p.resource_generation=r.scalar<uint64_t>();
    p.width=r.scalar<uint32_t>();p.height=r.scalar<uint32_t>();p.samples=r.scalar<uint32_t>();p.stride=r.scalar<uint32_t>();
    p.viewport=r.scalar<decltype(p.viewport)>();p.scissor=r.scalar<decltype(p.scissor)>();
    p.ndc_scale=r.scalar<decltype(p.ndc_scale)>();p.ndc_offset=r.scalar<decltype(p.ndc_offset)>();
    p.gamma_ramp_256=r.scalar<GammaRamp::Table>();
    for(auto* value:{&p.depth_test,&p.depth_write,&p.alpha_test,&p.blend}) {
        auto bits=r.scalar<uint32_t>();if(bits>1) throw Error(ErrorCode::invalid_input,"Title packet boolean");*value=bits;
    }
    p.depth_compare=DrawPacket::Compare(r.scalar<uint32_t>());p.alpha_compare=DrawPacket::Compare(r.scalar<uint32_t>());
    p.alpha_reference=r.scalar<float>();p.color_write_mask=r.scalar<uint32_t>();
    for(auto* channel:{&p.color_blend,&p.alpha_blend}) {
        channel->source=DrawPacket::BlendFactor(r.scalar<uint32_t>());channel->destination=DrawPacket::BlendFactor(r.scalar<uint32_t>());
        channel->operation=DrawPacket::BlendOperation(r.scalar<uint32_t>());
    }
    p.vertices=r.vector<uint8_t>(4*1024*1024);p.indices=r.vector<uint32_t>(1024*1024);
    p.vertex_constants=r.vector<std::array<uint32_t,4>>(256);p.pixel_constants=r.vector<std::array<uint32_t,4>>(256);
    for(auto* shader:{&p.vertex_shader,&p.pixel_shader}) {
        shader->source_hash=r.scalar<uint64_t>();shader->source_words=r.vector<uint32_t>(16384);shader->spirv=r.vector<uint32_t>(262144);
    }
    auto count=r.scalar<uint32_t>();if(count>2) throw Error(ErrorCode::invalid_input,"Title packet textures");
    for(uint32_t i=0;i<count;++i) {
        TexturePacket t;t.width=r.scalar<uint32_t>();t.height=r.scalar<uint32_t>();t.row_bytes=r.scalar<uint32_t>();
        t.format=TexturePacket::Format(r.scalar<uint32_t>());t.min_filter=TexturePacket::Filter(r.scalar<uint32_t>());
        t.mag_filter=TexturePacket::Filter(r.scalar<uint32_t>());t.address_u=TexturePacket::Address(r.scalar<uint32_t>());
        t.address_v=TexturePacket::Address(r.scalar<uint32_t>());t.rgba=r.vector<uint8_t>(16*1024*1024);p.textures.push_back(std::move(t));
    }
    if(r.offset!=r.bytes.size() || !p.frame_id || !p.draw_id || !p.resource_generation)
        throw Error(ErrorCode::invalid_input,"Title packet trailing bytes/identity");
    validate_packet(p,false);return p;
}
}
