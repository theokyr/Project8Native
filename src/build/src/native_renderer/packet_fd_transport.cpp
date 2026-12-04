#include "packet_fd_transport.h"
#include "texture_key_memo.h"
#include "renderer.h"
#include "title_frame_archive.h"
#include "archive_packet_codec.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <system_error>
#include <vector>
#include <map>
#include <set>
#include <mutex>
#include <fstream>
#if defined(__linux__)
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace thps::native_renderer {
namespace {
constexpr uint64_t legacy_wire_magic=0x33444638504854ull; // THP8FD3
constexpr uint64_t fog_wire_magic=0x34444638504854ull; // THP8FD4
constexpr uint64_t target_wire_magic=0x35444638504854ull; // THP8FD5
constexpr uint64_t source_wire_magic=0x36444638504854ull; // THP8FD6
constexpr uint64_t history_wire_magic=0x37444638504854ull; // THP8FD7
constexpr uint64_t graph_wire_magic=0x38444638504854ull; // THP8FD8
constexpr uint64_t native_wire_magic=0x39444638504854ull; // THP8FD9: native-only sampled attachments
constexpr uint64_t startup_wire_magic=0x3031444638504854ull; // THP8FD10: native exposure startup policy
constexpr uint64_t dimension_wire_magic=0x3131444638504854ull; // THP8FD11: explicit texture dimensions
constexpr uint64_t wire_magic=0x3231444638504854ull; // THP8FD12: owned shader controls
constexpr uint64_t mip_wire_magic=0x3331444638504854ull; // THP8FD13: owned mip chains
constexpr uint64_t bias_wire_magic=0x3431444638504854ull; // THP8FD14: depth bias
constexpr uint64_t sampling_wire_magic=0x3531444638504854ull; // THP8FD15: texture anisotropy
constexpr uint64_t resolve_control_wire_magic=0x3631444638504854ull; // THP8FD16: optional raw resolve controls
constexpr uint64_t close_magic=0x32434638504854ull; // THP8FC2: matching reply required
constexpr uint64_t reply_magic=0x31524638504854ull; // THP8FR1
constexpr size_t maximum_packet_bytes=128*1024*1024;
class ProfileTimer {
public:
    explicit ProfileTimer(uint64_t* elapsed):elapsed_(elapsed) {
        if(elapsed_)started_=std::chrono::steady_clock::now();
    }
    ~ProfileTimer(){finish();}
    void finish() noexcept {
        if(!elapsed_)return;
        *elapsed_+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now()-started_).count());
        elapsed_=nullptr;
    }
private:
    uint64_t* elapsed_;
    std::chrono::steady_clock::time_point started_{};
};
struct Writer {
    std::vector<uint8_t> bytes;
    template<class T> void scalar(const T& value) {
        static_assert(std::is_trivially_copyable_v<T>);
        const auto* p=reinterpret_cast<const uint8_t*>(&value);bytes.insert(bytes.end(),p,p+sizeof(T));
    }
    template<class T> void vector(const std::vector<T>& value) {
        scalar(uint64_t(value.size()));
        const auto* p=reinterpret_cast<const uint8_t*>(value.data());
        if(!value.empty())bytes.insert(bytes.end(),p,p+value.size()*sizeof(T));
    }
};
struct Reader {
    std::vector<uint8_t> bytes;size_t offset=0;
    void read(void* out,size_t size){if(size>bytes.size()-offset)throw Error(ErrorCode::invalid_input,"Truncated fd packet");if(size)std::memcpy(out,bytes.data()+offset,size);offset+=size;}
    template<class T>T scalar(){T value{};read(&value,sizeof(value));return value;}
    template<class T>std::vector<T> vector(size_t maximum){const auto count=scalar<uint64_t>();if(count>maximum||count>(bytes.size()-offset)/sizeof(T))throw Error(ErrorCode::invalid_input,"Fd packet vector bounds");std::vector<T> value(static_cast<size_t>(count));read(value.data(),value.size()*sizeof(T));return value;}
};
void encode_close(Writer& w,const TitleFrameClose& value) {
    w.scalar(value.frame);w.scalar(value.last_order);w.scalar(value.packet_count);w.scalar(value.packet_hash);
    w.scalar(value.title_frame.device);w.scalar(value.title_frame.present_count);
    w.scalar(value.present_caller);w.scalar(value.present_count_after);
}
TitleFrameClose decode_close(Reader& r) {
    TitleFrameClose value;value.frame=r.scalar<uint64_t>();value.last_order=r.scalar<uint64_t>();
    value.packet_count=r.scalar<uint64_t>();value.packet_hash=r.scalar<uint64_t>();
    value.title_frame={r.scalar<uint32_t>(),r.scalar<uint32_t>()};
    value.present_caller=r.scalar<uint32_t>();value.present_count_after=r.scalar<uint32_t>();
    validate_title_frame_close(value);return value;
}
using TextureKey=std::pair<uint64_t,uint64_t>;
TextureKey texture_key(const TexturePacket& texture,PacketTransportProfile* profile) {
    ProfileTimer timer(profile?&profile->texture_key_ns:nullptr);
    if(profile){++profile->texture_keys;profile->texture_key_bytes+=texture.bytes().size();}
    uint64_t a=1469598103934665603ull,b=1099511628211ull;
    const auto mix=[&](const void* data,size_t size){for(uint8_t value:std::span(static_cast<const uint8_t*>(data),size)){a=(a^value)*1099511628211ull;b=(b+value+0x9e3779b97f4a7c15ull)*(b|1);}};
    mix(&texture.width,sizeof(texture.width));mix(&texture.height,sizeof(texture.height));mix(&texture.row_bytes,sizeof(texture.row_bytes));mix(&texture.format,sizeof(texture.format));mix(&texture.min_filter,sizeof(texture.min_filter));mix(&texture.mag_filter,sizeof(texture.mag_filter));mix(&texture.mip_filter,sizeof(texture.mip_filter));mix(&texture.max_anisotropy,sizeof(texture.max_anisotropy));mix(&texture.address_u,sizeof(texture.address_u));mix(&texture.address_v,sizeof(texture.address_v));mix(&texture.dimension,sizeof(texture.dimension));mix(texture.mips.data(),texture.mips.size()*sizeof(TexturePacket::MipLevel));const auto payload=texture.bytes();mix(payload.data(),payload.size());return {a,b};
}
TextureKey memoized_texture_key(const TexturePacket& texture,TextureKeyMemo* memo,PacketTransportProfile* profile) {
    if(!memo)return texture_key(texture,profile);
    if(!TextureKeyMemo::eligible(texture)) {
        if(profile)++profile->texture_key_memo_bypasses;
        return texture_key(texture,profile);
    }
    std::optional<TextureKey> cached;
    {
        ProfileTimer timer(profile?&profile->texture_key_memo_lookup_ns:nullptr);
        cached=memo->lookup(texture);
    }
    if(cached) {
        if(profile)++profile->texture_key_memo_hits;
        return *cached;
    }
    if(profile)++profile->texture_key_memo_misses;
    const auto key=texture_key(texture,profile);
    // Remembering a content key never introduces a wire resource. A failed
    // send may retain this weak memo, but the sent dictionary changes only
    // after successful publication, so the retry still includes its payload.
    const bool retained=memo->remember(texture,key);
    if(profile && !retained)++profile->texture_key_memo_full;
    return key;
}
std::vector<uint8_t> encode(const DrawPacket& p,const std::set<TextureKey>& sent,std::set<TextureKey>& introduced,
                          PacketTransportProfile* profile=nullptr,TextureKeyMemo* memo=nullptr) {
    ProfileTimer timer(profile?&profile->encode_ns:nullptr);
    static_assert(std::endian::native==std::endian::little);validate_packet(p,p.initial_clear.has_value()||!p.initial_color.empty());Writer w;
    w.scalar(resolve_control_wire_magic);w.scalar(uint32_t(p.abi));w.scalar(p.frame_id);w.scalar(p.draw_id);w.scalar(p.resource_generation);
    w.scalar(p.width);w.scalar(p.height);w.scalar(p.samples);w.scalar(p.stride);w.scalar(p.viewport);w.scalar(p.scissor);w.scalar(p.ndc_scale);w.scalar(p.ndc_offset);w.scalar(p.gamma_ramp_256.value());
    uint32_t flags=uint32_t(p.depth_test)|(uint32_t(p.depth_write)<<1)|(uint32_t(p.alpha_test)<<2)|(uint32_t(p.blend)<<3);w.scalar(flags);
    w.scalar(uint32_t(p.depth_compare));w.scalar(uint32_t(p.alpha_compare));w.scalar(p.alpha_reference);w.scalar(p.color_write_mask);
    for(const auto& channel:{p.color_blend,p.alpha_blend}){w.scalar(uint32_t(channel.source));w.scalar(uint32_t(channel.destination));w.scalar(uint32_t(channel.operation));}
    w.scalar(uint32_t(p.stencil_equal.has_value()));w.scalar(uint32_t(p.stencil_equal.value_or(0)));
    w.scalar(uint32_t(p.initial_clear.has_value()));if(p.initial_clear) {
        // Keep the existing 12-byte wire layout, but never serialize host
        // struct padding: identical captures otherwise get different hashes.
        static_assert(sizeof(DrawPacket::AttachmentClear)==12);
        w.scalar(p.initial_clear->color);w.scalar(p.initial_clear->depth);
        w.scalar(p.initial_clear->stencil);w.scalar(std::array<uint8_t,3>{});
    }
    w.vector(vertex_bytes_copy(p));w.vector(p.indices);w.vector(p.vertex_constants);w.vector(p.pixel_constants);w.vector(p.initial_color);w.vector(p.initial_depth);
    for(const auto* shader:{&p.vertex_shader,&p.pixel_shader}){w.scalar(shader->source_hash);w.vector(shader->source_words.value());w.vector(shader->spirv.value());w.vector(shader->specialization);}
    w.scalar(uint32_t(p.textures.size()));for(const auto& texture:p.textures){w.scalar(texture.width);w.scalar(texture.height);w.scalar(texture.row_bytes);w.scalar(uint32_t(texture.format));w.scalar(uint32_t(texture.min_filter));w.scalar(uint32_t(texture.mag_filter));w.scalar(uint32_t(texture.address_u));w.scalar(uint32_t(texture.address_v));const auto key=memoized_texture_key(texture,memo,profile);w.scalar(key.first);w.scalar(key.second);const bool payload=sent.find(key)==sent.end()&&introduced.insert(key).second;w.scalar(uint32_t(payload));if(payload){const auto bytes=texture.bytes();w.scalar(uint64_t(bytes.size()));w.bytes.insert(w.bytes.end(),bytes.begin(),bytes.end());}}
    w.scalar(p.depth_resolve_order);
    w.scalar(uint32_t(p.attachment_target.has_value()));
    const auto target=p.attachment_target.value_or(DrawPacket::AttachmentTarget{});
    w.scalar(target.surface);w.scalar(target.color);w.scalar(target.depth);w.scalar(p.initial_clear_order);
    w.scalar(uint32_t(p.postfx_source_draws.has_value()));
    for(auto source:p.postfx_source_draws.value_or(std::array<uint64_t,2>{}))w.scalar(source);
    const auto history=p.exposure_history.value_or(DrawPacket::ExposureHistory{});
    const auto operation=[&](const DrawPacket::PostfxOperationIdentity& op) {
        w.scalar(op.device);w.scalar(op.present_count);w.scalar(op.call);w.scalar(op.order);
    };
    w.scalar(uint32_t(p.exposure_history.has_value()));operation(history.output);
    w.scalar(uint32_t(history.input.has_value()));operation(history.input.value_or(DrawPacket::PostfxOperationIdentity{}));
    const auto graph=p.postfx_graph.value_or(DrawPacket::PostfxGraph{});
    const auto graph_target=[&](const DrawPacket::AttachmentTarget& target) {
        w.scalar(target.surface);w.scalar(target.color);w.scalar(target.depth);
    };
    w.scalar(uint32_t(p.postfx_graph.has_value()));graph_target(graph.target);
    for(const auto& source:graph.sources) {
        w.scalar(uint32_t(source.has_value()));const auto resolve=source.value_or(DrawPacket::PostfxResolve{});
        graph_target(resolve.target);w.scalar(resolve.order);
    }
    w.scalar(p.native_texture_mask);w.scalar(uint32_t(history.native_startup));
    for(const auto& t:p.textures)w.scalar(uint32_t(t.dimension));
    w.scalar(uint32_t(p.shader_controls.has_value()));
    if(p.shader_controls)w.scalar(*p.shader_controls);
    for(const auto& t:p.textures) {
        w.scalar(uint32_t(t.mip_filter));w.scalar(uint32_t(t.mips.size()));
        for(const auto& mip:t.mips)w.scalar(mip);
    }
    w.scalar(p.depth_bias_constant_factor);w.scalar(p.depth_bias_slope_factor);
    for(const auto& t:p.textures)w.scalar(t.max_anisotropy);
    for(const auto& source:graph.sources) {
        const auto control=source?source->control:std::nullopt;
        w.scalar(uint32_t(control.has_value()));w.scalar(control.value_or(0));
    }
    if(w.bytes.size()>maximum_packet_bytes)throw Error(ErrorCode::backpressure,"Fd packet byte budget");return w.bytes;
}
DrawPacket decode(std::vector<uint8_t> bytes,std::map<TextureKey,std::shared_ptr<const std::vector<uint8_t>>>& cache) {
    Reader r{std::move(bytes)};const auto magic=r.scalar<uint64_t>();
    if(magic!=resolve_control_wire_magic && magic!=sampling_wire_magic && magic!=bias_wire_magic && magic!=mip_wire_magic && magic!=wire_magic && magic!=dimension_wire_magic && magic!=startup_wire_magic && magic!=native_wire_magic && magic!=graph_wire_magic && magic!=history_wire_magic && magic!=source_wire_magic && magic!=target_wire_magic && magic!=fog_wire_magic && magic!=legacy_wire_magic)throw Error(ErrorCode::invalid_input,"Fd packet magic");DrawPacket p;
    const auto abi=r.scalar<uint32_t>();if(abi<uint32_t(DrawPacket::Abi::authored_color_v1)||abi>uint32_t(DrawPacket::Abi::scene_fog_v1))throw Error(ErrorCode::invalid_input,"Fd packet ABI");p.abi=DrawPacket::Abi(abi);
    p.frame_id=r.scalar<uint64_t>();p.draw_id=r.scalar<uint64_t>();p.resource_generation=r.scalar<uint64_t>();p.width=r.scalar<uint32_t>();p.height=r.scalar<uint32_t>();p.samples=r.scalar<uint32_t>();p.stride=r.scalar<uint32_t>();
    p.viewport=r.scalar<decltype(p.viewport)>();p.scissor=r.scalar<decltype(p.scissor)>();p.ndc_scale=r.scalar<decltype(p.ndc_scale)>();p.ndc_offset=r.scalar<decltype(p.ndc_offset)>();p.gamma_ramp_256=r.scalar<GammaRamp::Table>();
    const auto flags=r.scalar<uint32_t>();if(flags>15)throw Error(ErrorCode::invalid_input,"Fd packet flags");p.depth_test=flags&1;p.depth_write=flags&2;p.alpha_test=flags&4;p.blend=flags&8;
    p.depth_compare=DrawPacket::Compare(r.scalar<uint32_t>());p.alpha_compare=DrawPacket::Compare(r.scalar<uint32_t>());p.alpha_reference=r.scalar<float>();p.color_write_mask=r.scalar<uint32_t>();
    for(auto* channel:{&p.color_blend,&p.alpha_blend}){channel->source=DrawPacket::BlendFactor(r.scalar<uint32_t>());channel->destination=DrawPacket::BlendFactor(r.scalar<uint32_t>());channel->operation=DrawPacket::BlendOperation(r.scalar<uint32_t>());}
    const auto has_stencil=r.scalar<uint32_t>(),stencil=r.scalar<uint32_t>();if(has_stencil>1||stencil>255)throw Error(ErrorCode::invalid_input,"Fd packet stencil");if(has_stencil)p.stencil_equal=uint8_t(stencil);
    const auto has_clear=r.scalar<uint32_t>();if(has_clear>1)throw Error(ErrorCode::invalid_input,"Fd packet clear");if(has_clear)p.initial_clear=r.scalar<DrawPacket::AttachmentClear>();
    p.vertices=r.vector<uint8_t>(64*1024*1024);p.indices=r.vector<uint32_t>(4*1024*1024);p.vertex_constants=r.vector<std::array<uint32_t,4>>(256);p.pixel_constants=r.vector<std::array<uint32_t,4>>(256);p.initial_color=r.vector<uint8_t>(64*1024*1024);p.initial_depth=r.vector<float>(16*1024*1024);
    for(auto* shader:{&p.vertex_shader,&p.pixel_shader}){shader->source_hash=r.scalar<uint64_t>();shader->source_words=r.vector<uint32_t>(65536);shader->spirv=r.vector<uint32_t>(262144);shader->specialization=r.vector<ShaderArtifact::Specialization>(64);}
    const auto textures=r.scalar<uint32_t>();if(textures>DrawPacket::maximum_textures)throw Error(ErrorCode::invalid_input,"Fd packet textures");for(uint32_t i=0;i<textures;++i){TexturePacket t;t.width=r.scalar<uint32_t>();t.height=r.scalar<uint32_t>();t.row_bytes=r.scalar<uint32_t>();t.format=TexturePacket::Format(r.scalar<uint32_t>());t.min_filter=TexturePacket::Filter(r.scalar<uint32_t>());t.mag_filter=TexturePacket::Filter(r.scalar<uint32_t>());t.address_u=TexturePacket::Address(r.scalar<uint32_t>());t.address_v=TexturePacket::Address(r.scalar<uint32_t>());const TextureKey key{r.scalar<uint64_t>(),r.scalar<uint64_t>()};const auto has_payload=r.scalar<uint32_t>();if(has_payload>1)throw Error(ErrorCode::invalid_input,"Fd texture payload flag");if(has_payload){auto payload=std::make_shared<const std::vector<uint8_t>>(r.vector<uint8_t>(64*1024*1024));if(!cache.emplace(key,payload).second)throw Error(ErrorCode::invalid_input,"Fd texture resource redefinition");t.shared_rgba=std::move(payload);}else{const auto found=cache.find(key);if(found==cache.end())throw Error(ErrorCode::invalid_input,"Fd texture resource missing");t.shared_rgba=found->second;}p.textures.push_back(std::move(t));}
    if(magic!=legacy_wire_magic)p.depth_resolve_order=r.scalar<uint64_t>();
    if(magic==resolve_control_wire_magic || magic==sampling_wire_magic || magic==bias_wire_magic || magic==mip_wire_magic || magic==wire_magic || magic==dimension_wire_magic || magic==startup_wire_magic || magic==native_wire_magic || magic==graph_wire_magic || magic==history_wire_magic || magic==source_wire_magic || magic==target_wire_magic) {
        const auto present=r.scalar<uint32_t>();
        const DrawPacket::AttachmentTarget target{r.scalar<uint32_t>(),r.scalar<uint32_t>(),r.scalar<uint32_t>()};
        p.initial_clear_order=r.scalar<uint64_t>();
        if(present>1 || (!present && (target!=DrawPacket::AttachmentTarget{} || p.initial_clear_order)))
            throw Error(ErrorCode::invalid_input,"Fd packet target provenance");
        if(present)p.attachment_target=target;
    }
    if(magic==resolve_control_wire_magic || magic==sampling_wire_magic || magic==bias_wire_magic || magic==mip_wire_magic || magic==wire_magic || magic==dimension_wire_magic || magic==startup_wire_magic || magic==native_wire_magic || magic==graph_wire_magic || magic==history_wire_magic || magic==source_wire_magic) {
        const auto present=r.scalar<uint32_t>();
        const std::array<uint64_t,2> sources={r.scalar<uint64_t>(),r.scalar<uint64_t>()};
        if(present>1 || (!present && sources!=std::array<uint64_t,2>{}))
            throw Error(ErrorCode::invalid_input,"Fd postfx source provenance");
        if(present)p.postfx_source_draws=sources;
    }
    if(magic==resolve_control_wire_magic || magic==sampling_wire_magic || magic==bias_wire_magic || magic==mip_wire_magic || magic==wire_magic || magic==dimension_wire_magic || magic==startup_wire_magic || magic==native_wire_magic || magic==graph_wire_magic || magic==history_wire_magic) {
        const auto operation=[&]() {
            return DrawPacket::PostfxOperationIdentity{r.scalar<uint32_t>(),r.scalar<uint64_t>(),r.scalar<uint64_t>(),r.scalar<uint64_t>()};
        };
        const auto present=r.scalar<uint32_t>();const auto output=operation();
        const auto has_input=r.scalar<uint32_t>();const auto input=operation();
        if(present>1 || has_input>1 || (!present && (output!=DrawPacket::PostfxOperationIdentity{} || has_input)) ||
           (!has_input && input!=DrawPacket::PostfxOperationIdentity{}))
            throw Error(ErrorCode::invalid_input,"Fd exposure history provenance");
        if(present)p.exposure_history=DrawPacket::ExposureHistory{output,has_input?std::optional(input):std::nullopt};
    }
    if(magic==resolve_control_wire_magic || magic==sampling_wire_magic || magic==bias_wire_magic || magic==mip_wire_magic || magic==wire_magic || magic==dimension_wire_magic || magic==startup_wire_magic || magic==native_wire_magic || magic==graph_wire_magic) {
        const auto target=[&]() {
            return DrawPacket::AttachmentTarget{r.scalar<uint32_t>(),r.scalar<uint32_t>(),r.scalar<uint32_t>()};
        };
        const auto present=r.scalar<uint32_t>();DrawPacket::PostfxGraph graph{target(),{}};
        for(auto& source:graph.sources) {
            const auto has_source=r.scalar<uint32_t>();const DrawPacket::PostfxResolve resolve{target(),r.scalar<uint64_t>()};
            if(has_source>1 || (!has_source && resolve!=DrawPacket::PostfxResolve{}))
                throw Error(ErrorCode::invalid_input,"Fd postfx graph source provenance");
            if(has_source)source=resolve;
        }
        if(present>1 || (!present && graph!=DrawPacket::PostfxGraph{}))
            throw Error(ErrorCode::invalid_input,"Fd postfx graph provenance");
        if(present)p.postfx_graph=graph;
    }
    if(magic==resolve_control_wire_magic || magic==sampling_wire_magic || magic==bias_wire_magic || magic==mip_wire_magic || magic==wire_magic || magic==dimension_wire_magic || magic==startup_wire_magic || magic==native_wire_magic)p.native_texture_mask=r.scalar<uint32_t>();
    if(magic==resolve_control_wire_magic || magic==sampling_wire_magic || magic==bias_wire_magic || magic==mip_wire_magic || magic==wire_magic || magic==dimension_wire_magic || magic==startup_wire_magic) {
        const auto startup=r.scalar<uint32_t>();
        if(startup>1 || (startup && !p.exposure_history))
            throw Error(ErrorCode::invalid_input,"Fd exposure startup policy");
        if(p.exposure_history)p.exposure_history->native_startup=startup;
    }
    if(magic==resolve_control_wire_magic || magic==sampling_wire_magic || magic==bias_wire_magic || magic==mip_wire_magic || magic==wire_magic || magic==dimension_wire_magic)for(auto& t:p.textures)t.dimension=TexturePacket::Dimension(r.scalar<uint32_t>());
    if(magic==resolve_control_wire_magic || magic==sampling_wire_magic || magic==bias_wire_magic || magic==mip_wire_magic || magic==wire_magic) {
        const auto present=r.scalar<uint32_t>();
        if(present>1)throw Error(ErrorCode::invalid_input,"Fd shader control presence");
        if(present)p.shader_controls=r.scalar<std::array<uint32_t,40>>();
    }
    if(magic==resolve_control_wire_magic || magic==sampling_wire_magic || magic==bias_wire_magic || magic==mip_wire_magic)for(auto& t:p.textures) {
        t.mip_filter=TexturePacket::Filter(r.scalar<uint32_t>());
        const auto count=r.scalar<uint32_t>();if(count>12)throw Error(ErrorCode::invalid_input,"Fd texture mip count");
        t.mips.reserve(count);for(uint32_t i=0;i<count;++i)t.mips.push_back(r.scalar<TexturePacket::MipLevel>());
    }
    if(magic==resolve_control_wire_magic || magic==sampling_wire_magic || magic==bias_wire_magic) {p.depth_bias_constant_factor=r.scalar<float>();p.depth_bias_slope_factor=r.scalar<float>();}
    if(magic==resolve_control_wire_magic || magic==sampling_wire_magic)for(auto& t:p.textures)t.max_anisotropy=r.scalar<uint32_t>();
    if(magic==resolve_control_wire_magic)for(size_t i=0;i<2;++i) {
        const auto present=r.scalar<uint32_t>(),control=r.scalar<uint32_t>();
        if(present>1 || (!present && control) ||
           (present && (!p.postfx_graph || !p.postfx_graph->sources[i])))
            throw Error(ErrorCode::invalid_input,"Fd postfx resolve control provenance");
        if(present)p.postfx_graph->sources[i]->control=control;
    }
    if(r.offset!=r.bytes.size())throw Error(ErrorCode::invalid_input,"Fd packet trailing bytes");validate_packet(p,p.initial_clear.has_value()||!p.initial_color.empty());return p;
}
#if defined(__linux__)
sockaddr_un address(const std::filesystem::path& path){sockaddr_un value{};value.sun_family=AF_UNIX;const auto text=path.string();if(text.empty()||text.size()>=sizeof(value.sun_path))throw Error(ErrorCode::invalid_input,"Packet socket path");std::memcpy(value.sun_path,text.c_str(),text.size()+1);return value;}
void write_all(int fd,const std::vector<uint8_t>& bytes){size_t offset=0;while(offset<bytes.size()){const auto count=::write(fd,bytes.data()+offset,bytes.size()-offset);if(count<0&&errno==EINTR)continue;if(count<=0)throw Error(ErrorCode::submit,"Fd packet write");offset+=size_t(count);}}
std::vector<uint8_t> read_all(int fd){struct stat state{};if(fstat(fd,&state)||state.st_size<=0||uint64_t(state.st_size)>maximum_packet_bytes)throw Error(ErrorCode::invalid_input,"Fd packet size");std::vector<uint8_t> bytes(size_t(state.st_size));size_t offset=0;while(offset<bytes.size()){const auto count=pread(fd,bytes.data()+offset,bytes.size()-offset,off_t(offset));if(count<0&&errno==EINTR)continue;if(count<=0)throw Error(ErrorCode::invalid_input,"Fd packet read");offset+=size_t(count);}return bytes;}
#endif
}
// The archive uses the same complete packet codec as the live transport, with
// one texture dictionary across all phases. Legacy .ntp/.ndraw writers omit
// fields needed to reproduce a complete frame received through memfds.
namespace {
constexpr uint64_t legacy_archive_magic=0x31414638504854ull; // THP8FA1
constexpr uint64_t archive_magic=0x32414638504854ull; // THP8FA2
constexpr uint64_t maximum_archive_bytes=2ull*1024*1024*1024;
constexpr uint64_t minimum_archive_bytes=2*sizeof(uint64_t)+6*sizeof(uint32_t);
// A dense 871-draw capture has about 8.5 GB of repeated initial attachments.
// Bound expansion separately from stored bytes; never admit 4096 independently
// maximal packets just because their clear buffers compress well.
constexpr uint64_t maximum_expanded_archive_bytes=12ull*1024*1024*1024;
constexpr uint32_t maximum_archive_packets=4096;
struct ArchiveWriter {
    std::ofstream& out;
    uint64_t budget,written=0;
    void require_bytes(uint64_t size) const {
        if(size>budget-written)throw Error(ErrorCode::backpressure,"Title frame archive byte budget");
    }
    void bytes(const void* data,uint64_t size) {
        require_bytes(size);
        if(size)out.write(static_cast<const char*>(data),size);
        if(!out)throw Error(ErrorCode::invalid_input,"Title frame archive write failed");
        written+=size;
    }
    template<class T> void scalar(const T& value) {
        static_assert(std::is_trivially_copyable_v<T>);
        bytes(&value,sizeof(value));
    }
};
template<class T> T archive_read(std::ifstream& in) {
    T value{};in.read(reinterpret_cast<char*>(&value),sizeof(value));
    if(!in)throw Error(ErrorCode::invalid_input,"Truncated title frame archive");
    return value;
}
}
void save_title_frame_archive(const PreparedTitleFrame& frame,const std::filesystem::path& path,uint64_t byte_budget) {
    if(byte_budget<minimum_archive_bytes || byte_budget>maximum_archive_bytes)
        throw Error(ErrorCode::invalid_input,"Title frame archive configured byte budget");
    const auto count=frame.scene.size()+frame.postfx.size()+frame.ui.size();
    if(frame.scene.empty()||count>maximum_archive_packets)
        throw Error(ErrorCode::invalid_input,"Title frame archive packet count");
    const auto frame_id=frame.scene.front().frame_id;
    if(!frame_id)throw Error(ErrorCode::invalid_input,"Title frame archive identity");
    uint64_t header_bytes=minimum_archive_bytes;
    for(const auto* shader:{&frame.copy_pixel_spirv,&frame.gamma_pixel_spirv,&frame.gamma_vertex_spirv}) {
        if(shader->size()>262144)throw Error(ErrorCode::invalid_input,"Title frame archive shader bounds");
        header_bytes+=shader->size()*sizeof(uint32_t);
    }
    if(header_bytes>byte_budget)throw Error(ErrorCode::backpressure,"Title frame archive byte budget");
    auto pending=path;pending+=".pending";
    if(std::filesystem::exists(path)||std::filesystem::exists(pending))
        throw Error(ErrorCode::invalid_input,"Title frame archive already exists");
    const auto available=std::filesystem::space(path.parent_path().empty()?".":path.parent_path()).available;
    constexpr uint64_t headroom=64*1024*1024;
    if(available<=headroom)throw Error(ErrorCode::backpressure,"Title frame archive free space");
    const auto budget=std::min(byte_budget,available-headroom);
    if(header_bytes>budget)throw Error(ErrorCode::backpressure,"Title frame archive byte budget");
    std::ofstream out(pending,std::ios::binary|std::ios::trunc);
    try {
        ArchiveWriter writer{out,budget};
        writer.scalar(archive_magic);writer.scalar(frame_id);
        for(const auto* phase:{&frame.scene,&frame.postfx,&frame.ui})writer.scalar(uint32_t(phase->size()));
        for(const auto* shader:{&frame.copy_pixel_spirv,&frame.gamma_pixel_spirv,&frame.gamma_vertex_spirv}) {
            writer.scalar(uint32_t(shader->size()));
            writer.bytes(shader->data(),shader->size()*sizeof(uint32_t));
        }
        std::set<TextureKey> sent;uint64_t expanded=0;
        for(const auto* phase:{&frame.scene,&frame.postfx,&frame.ui})for(const auto& packet:*phase) {
            if(packet.frame_id!=frame_id)throw Error(ErrorCode::invalid_input,"Title frame archive mixes frames");
            std::set<TextureKey> introduced;const auto bytes=encode(packet,sent,introduced);
            if(bytes.size()>maximum_expanded_archive_bytes-expanded)
                throw Error(ErrorCode::backpressure,"Title frame archive expanded byte budget");
            expanded+=bytes.size();
            const auto packed=pack_archive_words(bytes);
            const bool compressed=packed.size()<bytes.size();
            const auto& stored=compressed?packed:bytes;
            writer.require_bytes(sizeof(uint32_t)+2*sizeof(uint64_t)+stored.size());
            writer.scalar(uint32_t(compressed));writer.scalar(uint64_t(bytes.size()));
            writer.scalar(uint64_t(stored.size()));
            writer.bytes(stored.data(),stored.size());
            sent.insert(introduced.begin(),introduced.end());
        }
        out.close();if(!out)throw Error(ErrorCode::invalid_input,"Title frame archive write failed");
        std::filesystem::rename(pending,path);
    } catch(...) {
        out.close();std::error_code ignored;std::filesystem::remove(pending,ignored);throw;
    }
}
PreparedTitleFrame load_title_frame_archive(const std::filesystem::path& path) {
    const auto file_bytes=std::filesystem::file_size(path);
    if(file_bytes<40||file_bytes>maximum_archive_bytes)
        throw Error(ErrorCode::invalid_input,"Title frame archive file bounds");
    std::ifstream in(path,std::ios::binary);
    const auto magic=archive_read<uint64_t>(in);
    if(magic!=archive_magic && magic!=legacy_archive_magic)
        throw Error(ErrorCode::invalid_input,"Title frame archive magic");
    const auto frame_id=archive_read<uint64_t>(in);
    std::array<uint32_t,3> counts{};uint64_t total=0;
    for(auto& count:counts){count=archive_read<uint32_t>(in);total+=count;}
    if(!frame_id||!counts[0]||total>maximum_archive_packets)
        throw Error(ErrorCode::invalid_input,"Title frame archive identity/count");
    const auto read_bytes=[&](void* output,uint64_t size) {
        if(!in||in.tellg()<0||size>file_bytes-uint64_t(in.tellg()))
            throw Error(ErrorCode::invalid_input,"Title frame archive payload bounds");
        in.read(static_cast<char*>(output),size);
        if(!in)throw Error(ErrorCode::invalid_input,"Title frame archive read failed");
    };
    PreparedTitleFrame frame;
    for(auto* shader:{&frame.copy_pixel_spirv,&frame.gamma_pixel_spirv,&frame.gamma_vertex_spirv}) {
        const auto words=archive_read<uint32_t>(in);
        if(words>262144)throw Error(ErrorCode::invalid_input,"Title frame archive shader bounds");
        shader->resize(words);read_bytes(shader->data(),uint64_t(words)*sizeof(uint32_t));
    }
    std::map<TextureKey,std::shared_ptr<const std::vector<uint8_t>>> cache;
    size_t phase_index=0;uint64_t expanded=0;
    for(auto* phase:{&frame.scene,&frame.postfx,&frame.ui}) {
        phase->reserve(counts[phase_index]);
        for(uint32_t i=0;i<counts[phase_index];++i) {
            const auto encoding=magic==archive_magic?archive_read<uint32_t>(in):0;
            const auto size=archive_read<uint64_t>(in);
            const auto stored=magic==archive_magic?archive_read<uint64_t>(in):size;
            if(encoding>1||!size||size>maximum_packet_bytes||!stored||stored>maximum_packet_bytes||
               stored>file_bytes-uint64_t(in.tellg())||(encoding==0&&stored!=size))
                throw Error(ErrorCode::invalid_input,"Title frame archive packet bounds");
            if(size>maximum_expanded_archive_bytes-expanded)
                throw Error(ErrorCode::invalid_input,"Title frame archive expanded byte budget");
            expanded+=size;
            std::vector<uint8_t> bytes(stored);read_bytes(bytes.data(),stored);
            if(encoding==1)bytes=unpack_archive_words(bytes,size);
            auto packet=decode(std::move(bytes),cache);
            if(packet.frame_id!=frame_id)throw Error(ErrorCode::invalid_input,"Title frame archive mixes frames");
            phase->push_back(std::move(packet));
        }
        ++phase_index;
    }
    if(uint64_t(in.tellg())!=file_bytes)
        throw Error(ErrorCode::invalid_input,"Title frame archive trailing bytes");
    return frame;
}
bool packet_fd_transport_available(const std::filesystem::path& socket_path) noexcept {
#if defined(__linux__)
    struct stat state{};return !lstat(socket_path.c_str(),&state)&&S_ISSOCK(state.st_mode);
#else
    (void)socket_path;return false;
#endif
}
void publish_packet_fd(const DrawPacket& packet,const std::filesystem::path& socket_path,
                       PacketTransportProfile* profile,bool texture_key_memo) {
#if defined(__linux__)
    static std::mutex mutex;static std::filesystem::path active_path;static std::set<TextureKey> sent;
    static TextureKeyMemo memo;
    ProfileTimer lock_timer(profile?&profile->lock_wait_ns:nullptr);
    std::lock_guard lock(mutex);lock_timer.finish();
    if(active_path!=socket_path){active_path=socket_path;sent.clear();memo.clear();}
    std::set<TextureKey> introduced;const auto bytes=encode(packet,sent,introduced,profile,texture_key_memo?&memo:nullptr);
    if(profile) {
        profile->texture_key_memo_entries=memo.size();
        profile->texture_key_memo_capacity_bytes=memo.capacity_bytes();
    }
    ProfileTimer write_timer(profile?&profile->memfd_write_ns:nullptr);
    const int memory=memfd_create("thps-p8-packet",MFD_CLOEXEC);
    if(memory<0)throw Error(ErrorCode::submit,"Packet memfd create");
    try {
        write_all(memory,bytes);write_timer.finish();
        {
            ProfileTimer io_timer(profile?&profile->send_io_ns:nullptr);
            const int socket=::socket(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0);
            if(socket<0)throw Error(ErrorCode::submit,"Packet socket create");
            try{const auto target=address(socket_path);if(connect(socket,reinterpret_cast<const sockaddr*>(&target),sizeof(target)))throw Error(ErrorCode::closed,"Packet socket connect");
                struct {uint64_t magic,frame,order;uint32_t abi,reserved;} header{resolve_control_wire_magic,packet.frame_id,packet.draw_id,uint32_t(packet.abi),0};
                std::array<char,CMSG_SPACE(sizeof(int))> control{};iovec iov{&header,sizeof(header)};msghdr message{};message.msg_iov=&iov;message.msg_iovlen=1;message.msg_control=control.data();message.msg_controllen=control.size();
                auto* cmsg=CMSG_FIRSTHDR(&message);cmsg->cmsg_level=SOL_SOCKET;cmsg->cmsg_type=SCM_RIGHTS;cmsg->cmsg_len=CMSG_LEN(sizeof(int));std::memcpy(CMSG_DATA(cmsg),&memory,sizeof(memory));
                if(sendmsg(socket,&message,MSG_NOSIGNAL)!=ssize_t(sizeof(header)))throw Error(ErrorCode::submit,"Packet fd send");close(socket);
            }catch(...){close(socket);throw;}
        }
        close(memory);sent.insert(introduced.begin(),introduced.end());
        if(profile){++profile->send_packets;profile->send_wire_bytes+=bytes.size();}
    }catch(...){close(memory);throw;}
#else
    (void)packet;(void)socket_path;(void)profile;(void)texture_key_memo;throw Error(ErrorCode::unsupported,"Packet fd transport requires Linux");
#endif
}
TitleFrameReply publish_frame_close_fd(const TitleFrameClose& value,const std::filesystem::path& socket_path,
    std::chrono::steady_clock::time_point deadline,bool (*canceled)() noexcept) {
#if defined(__linux__)
    validate_title_frame_close(value);Writer w;
    w.scalar(close_magic);encode_close(w,value);
    int memory=memfd_create("thps-p8-frame-close",MFD_CLOEXEC),socket=-1;
    if(memory<0)throw Error(ErrorCode::submit,"Frame close memfd create");
    try {
        // A full listener backlog must not strand the publisher before its
        // reply deadline/cancellation loop. This control connection carries
        // one small request; inability to enqueue it is terminal backpressure.
        write_all(memory,w.bytes);socket=::socket(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC|SOCK_NONBLOCK,0);
        if(socket<0)throw Error(ErrorCode::submit,"Frame close socket create");
        const auto target=address(socket_path);
        if(connect(socket,reinterpret_cast<const sockaddr*>(&target),sizeof(target)))
            throw Error(errno==EAGAIN || errno==EINPROGRESS?ErrorCode::backpressure:ErrorCode::closed,"Frame close socket connect");
        struct {uint64_t magic,frame,order;uint32_t abi,reserved;} header{close_magic,value.frame,value.last_order,0,0};
        std::array<char,CMSG_SPACE(sizeof(int))> control{};iovec iov{&header,sizeof(header)};
        msghdr message{};message.msg_iov=&iov;message.msg_iovlen=1;message.msg_control=control.data();message.msg_controllen=control.size();
        auto* cmsg=CMSG_FIRSTHDR(&message);cmsg->cmsg_level=SOL_SOCKET;cmsg->cmsg_type=SCM_RIGHTS;cmsg->cmsg_len=CMSG_LEN(sizeof(int));
        std::memcpy(CMSG_DATA(cmsg),&memory,sizeof(memory));
        if(sendmsg(socket,&message,MSG_NOSIGNAL)!=ssize_t(sizeof(header)))throw Error(ErrorCode::submit,"Frame close fd send");
        close(memory);memory=-1;
        for(;;) {
            if(canceled && canceled())throw Error(ErrorCode::closed,"Frame close wait canceled");
            const auto remaining=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-std::chrono::steady_clock::now()).count();
            if(remaining<=0)throw Error(ErrorCode::timeout,"Frame close reply deadline");
            pollfd item{socket,POLLIN,0};const auto ready=poll(&item,1,int(std::min<int64_t>(remaining,100)));
            if(ready<0 && errno==EINTR)continue;
            if(ready<0)throw Error(ErrorCode::closed,"Frame close reply poll");
            if(!ready)continue;
            Reader r{std::vector<uint8_t>(72)};
            const auto received=recv(socket,r.bytes.data(),r.bytes.size(),MSG_TRUNC);
            if(received==0)throw Error(ErrorCode::closed,"Frame close receiver exited without reply");
            if(received!=ssize_t(r.bytes.size()) || r.scalar<uint64_t>()!=reply_magic)
                throw Error(ErrorCode::invalid_input,"Frame close reply schema");
            TitleFrameReply reply;reply.close=decode_close(r);reply.disposition=TitleFrameDisposition(r.scalar<uint32_t>());
            if(r.scalar<uint32_t>())throw Error(ErrorCode::invalid_input,"Frame close reply reserved");
            reply.completed_submission=r.scalar<uint64_t>();validate_title_frame_reply(reply);
            if(reply.close!=value)throw Error(ErrorCode::invalid_input,"Frame close reply identity");
            close(socket);return reply;
        }
    } catch(...) {if(socket>=0)close(socket);if(memory>=0)close(memory);throw;}
#else
    (void)value;(void)socket_path;(void)deadline;(void)canceled;throw Error(ErrorCode::unsupported,"Frame close fd transport requires Linux");
#endif
}
PacketFdReceiver::PacketFdReceiver(const std::filesystem::path& socket_path,PacketTransportProfile* profile)
    :path_(socket_path),profile_(profile) {
#if defined(__linux__)
    std::filesystem::remove(path_);socket_=::socket(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0);if(socket_<0)throw Error(ErrorCode::submit,"Packet receiver socket");
    try{const auto target=address(path_);if(bind(socket_,reinterpret_cast<const sockaddr*>(&target),sizeof(target)))throw std::system_error(errno,std::generic_category(),"Packet receiver bind");if(listen(socket_,16))throw std::system_error(errno,std::generic_category(),"Packet receiver listen");}
    catch(...){close(socket_);socket_=-1;throw;}
#else
    throw Error(ErrorCode::unsupported,"Packet fd receiver requires Linux");
#endif
}
PacketFdReceiver::~PacketFdReceiver(){
    abandon_close();
#if defined(__linux__)
    if(socket_>=0)close(socket_);std::error_code ignored;std::filesystem::remove(path_,ignored);
#endif
}
void PacketFdReceiver::abandon_close() noexcept {
#if defined(__linux__)
    if(close_peer_>=0)close(close_peer_);
#endif
    close_peer_=-1;pending_close_.reset();
}
void PacketFdReceiver::reply_frame_close(const TitleFrameReply& reply) {
    validate_title_frame_reply(reply);
    if(!pending_close_ || *pending_close_!=reply.close || close_peer_<0)
        throw Error(ErrorCode::invalid_input,"Frame close reply has no matching request");
#if defined(__linux__)
    Writer w;w.scalar(reply_magic);encode_close(w,reply.close);w.scalar(uint32_t(reply.disposition));
    w.scalar(uint32_t(0));w.scalar(reply.completed_submission);
    const auto sent=send(close_peer_,w.bytes.data(),w.bytes.size(),MSG_NOSIGNAL);
    abandon_close();
    if(sent!=ssize_t(w.bytes.size()))throw Error(ErrorCode::closed,"Frame close reply send");
#endif
}
std::optional<TitleStreamEvent> PacketFdReceiver::receive_event(std::chrono::steady_clock::time_point deadline) {
#if defined(__linux__)
    if(pending_close_)throw Error(ErrorCode::invalid_input,"Previous frame close has no reply");
    {
        ProfileTimer timer(profile_?&profile_->receive_wait_ns:nullptr);
        for(;;){const auto remaining=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-std::chrono::steady_clock::now()).count();if(remaining<=0)return std::nullopt;pollfd item{socket_,POLLIN,0};const auto ready=poll(&item,1,int(std::min<int64_t>(remaining,1000)));if(ready<0&&errno==EINTR)continue;if(ready<0)throw Error(ErrorCode::closed,"Packet receiver poll");if(!ready)continue;break;}
    }
    ProfileTimer read_timer(profile_?&profile_->receive_read_ns:nullptr);
    int peer=accept4(socket_,nullptr,nullptr,SOCK_CLOEXEC);if(peer<0)throw Error(ErrorCode::closed,"Packet receiver accept");int memory=-1;
    try{struct {uint64_t magic,frame,order;uint32_t abi,reserved;} header{};std::array<char,CMSG_SPACE(sizeof(int))> control{};iovec iov{&header,sizeof(header)};msghdr message{};message.msg_iov=&iov;message.msg_iovlen=1;message.msg_control=control.data();message.msg_controllen=control.size();
        const auto received=recvmsg(peer,&message,0);
        const auto* cmsg=CMSG_FIRSTHDR(&message);
        if(!cmsg||cmsg->cmsg_level!=SOL_SOCKET||cmsg->cmsg_type!=SCM_RIGHTS||cmsg->cmsg_len!=CMSG_LEN(sizeof(int)))throw Error(ErrorCode::invalid_input,"Packet fd rights");
        std::memcpy(&memory,CMSG_DATA(cmsg),sizeof(memory));
        if(received!=ssize_t(sizeof(header))||message.msg_flags&(MSG_TRUNC|MSG_CTRUNC)||
           (header.magic!=resolve_control_wire_magic && header.magic!=sampling_wire_magic && header.magic!=bias_wire_magic && header.magic!=mip_wire_magic && header.magic!=wire_magic && header.magic!=close_magic)||header.reserved)throw Error(ErrorCode::invalid_input,"Packet fd header");
        auto bytes=read_all(memory);close(memory);memory=-1;read_timer.finish();
        if(header.magic==close_magic) {
            Reader r{std::move(bytes)};if(r.scalar<uint64_t>()!=close_magic || header.abi)throw Error(ErrorCode::invalid_input,"Frame close fd schema");
            const auto value=decode_close(r);
            if(r.offset!=r.bytes.size() || value.frame!=header.frame || value.last_order!=header.order)
                throw Error(ErrorCode::invalid_input,"Frame close fd identity/trailing bytes");
            pending_close_=value;close_peer_=peer;peer=-1;return value;
        }
        const auto wire_bytes=bytes.size();
        ProfileTimer decode_timer(profile_?&profile_->decode_ns:nullptr);
        auto packet=decode(std::move(bytes),texture_cache_);
        if(packet.frame_id!=header.frame||packet.draw_id!=header.order||uint32_t(packet.abi)!=header.abi)throw Error(ErrorCode::invalid_input,"Packet fd identity");
        decode_timer.finish();close(peer);peer=-1;
        if(profile_){++profile_->receive_packets;profile_->receive_wire_bytes+=wire_bytes;}
        return packet;
    }catch(...){if(peer>=0)close(peer);if(memory>=0)close(memory);throw;}
#else
    (void)deadline;return std::nullopt;
#endif
}
std::optional<DrawPacket> PacketFdReceiver::receive(std::chrono::steady_clock::time_point deadline) {
    auto event=receive_event(deadline);if(!event)return {};
    if(auto* packet=std::get_if<DrawPacket>(&*event))return std::move(*packet);
    abandon_close();
    throw Error(ErrorCode::invalid_input,"Draw-only receiver received frame close");
}
}
