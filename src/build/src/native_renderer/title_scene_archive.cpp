#include "title_scene_archive.h"
#include "archive_packet_codec.h"
#include "renderer.h"
#include <bit>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <type_traits>
#include <typeindex>

namespace thps::native_renderer {
namespace {
constexpr uint64_t magic=0x31495338504854ull; // THP8SI1, explicit LE scalar fields
constexpr size_t expansion_limit=256ull*1024*1024;
constexpr size_t vector_limit=64ull*1024*1024;
constexpr size_t record_limit=16384;
[[noreturn]] void invalid(const char* why) {throw Error(ErrorCode::invalid_input,why);}
uint64_t checksum(std::span<const uint8_t> bytes) {
    uint64_t result=1469598103934665603ull;
    for(auto b:bytes)result=(result^b)*1099511628211ull;
    return result;
}
struct Blob {uint64_t size=0,hash=0;};
std::string blob_name(Blob b) {
    std::ostringstream name;name<<std::hex<<b.hash<<'-'<<b.size<<".blob";return name.str();
}
std::string entry_name(uint64_t frame,uint64_t order) {
    return "frame-"+std::to_string(frame)+"-draw-"+std::to_string(order)+".nsi";
}
std::vector<uint8_t> read_file(const std::filesystem::path& path,size_t maximum) {
    if(!std::filesystem::is_regular_file(std::filesystem::symlink_status(path)))invalid("Scene archive file is not regular");
    const auto size=std::filesystem::file_size(path);
    if(size>maximum)invalid("Scene archive file byte bound");
    std::ifstream f(path,std::ios::binary);std::vector<uint8_t> bytes(size);
    if(size)f.read(reinterpret_cast<char*>(bytes.data()),size);
    if(!f || f.peek()!=std::char_traits<char>::eof())invalid("Scene archive read changed/truncated");
    return bytes;
}
std::vector<uint8_t> unpack_file(const std::filesystem::path& path,size_t maximum=expansion_limit) {
    if(maximum>expansion_limit)invalid("Scene archive expansion bound");
    const auto packed=read_file(path,maximum+maximum/4+24);
    if(packed.size()<16)invalid("Scene archive header truncated");
    Blob b;std::memcpy(&b.size,packed.data(),8);std::memcpy(&b.hash,packed.data()+8,8);
    if(b.size>maximum)invalid("Scene archive expansion bound");
    auto raw=unpack_archive_words(std::span(packed).subspan(16),b.size);
    if(checksum(raw)!=b.hash)invalid("Scene archive checksum differs");
    return raw;
}
struct Store {
    std::filesystem::path root;
    uint64_t budget=0,charged=65536,records=0;
    bool failed=false;
    std::set<std::pair<uint64_t,uint64_t>> identities;
    struct Shared {std::weak_ptr<const void> owner;Blob blob;};
    std::map<const void*,Shared> shared;
    void publish(const std::filesystem::path& path,std::span<const uint8_t> raw) {
        // Bound packed bytes and allocation BEFORE creating even the pending
        // file. Reserve an extra block per file and 64KiB for directory growth.
        auto packed=pack_archive_words(raw);
        const uint64_t charge=((16+packed.size()+4095)/4096+1)*4096;
        if(charge>budget-charged || std::filesystem::space(root).available<charge+64*1024*1024)
            throw Error(ErrorCode::backpressure,"Scene archive disk reservation exhausted");
        auto pending=path;pending+=".pending";
        if(std::filesystem::exists(path))invalid("Scene archive refuses replacement");
        std::ofstream file(pending,std::ios::binary|std::ios::out|std::ios::noreplace);
        if(!file)invalid("Scene archive exclusive temporary create");
        const Blob b{raw.size(),checksum(raw)};
        file.write(reinterpret_cast<const char*>(&b.size),8);file.write(reinterpret_cast<const char*>(&b.hash),8);
        file.write(reinterpret_cast<const char*>(packed.data()),packed.size());file.close();
        if(!file) {std::filesystem::remove(pending);invalid("Scene archive write failed");}
        try {std::filesystem::create_hard_link(pending,path);}
        catch(...) {std::filesystem::remove(pending);throw;}
        std::filesystem::remove(pending);charged+=charge;
    }
    Blob put(std::span<const uint8_t> raw) {
        Blob b{raw.size(),checksum(raw)};const auto path=root/blob_name(b);
        if(std::filesystem::exists(path)) {
            // This checksum is an interning index, not cryptographic identity.
            // A collision is always an error, never permission to substitute.
            if(unpack_file(path)!=std::vector<uint8_t>(raw.begin(),raw.end()))invalid("Scene archive blob collision/change");
        } else publish(path,raw);
        return b;
    }
};
struct ReadBudget {
    size_t remaining=expansion_limit;
    std::map<std::tuple<std::type_index,uint64_t,uint64_t>,std::shared_ptr<const void>> shared;
    void take(size_t n) {if(n>remaining)invalid("Scene archive aggregate allocation bound");remaining-=n;}
};
struct Writer;
struct Reader;
// The same named-field visitors drive both directions. No C++ object padding,
// host pointer, enum representation, bitset layout or optional ABI is stored.
#define FIELDS(Type, ...) \
    template<class A,class T> requires std::is_same_v<std::remove_const_t<T>,Type> \
    void fields(A& a,T& v) {a(__VA_ARGS__);}
FIELDS(Blob,v.size,v.hash)
FIELDS(TitleFrameIdentity,v.device,v.present_count)
FIELDS(TitleOperationIdentity,v.frame,v.call,v.order,v.entry,v.segment)
FIELDS(TitleViewportState,v.viewport_offset,v.viewport_extent,v.scissor_offset,v.scissor_extent,
    v.viewport,v.ndc_scale,v.ndc_offset,v.depth_export_independent)
FIELDS(TitleResolveInputs,v.operation,v.bounds,v.words,v.color1_info)
FIELDS(TitleClearInput,v.flags,v.stencil,v.target,v.bounds,v.color,v.depth,v.bias)
FIELDS(TitleClearInputs,v.operation,v.input,v.words,v.vertex_code,v.pixel_code,v.viewport)
FIELDS(TitleSceneNoOp,v.operation,v.reason)
FIELDS(TitleSceneClearDependency,v.clear,v.no_ops)
FIELDS(TitleIndexedConstants,v.constants,v.vertex_shader,v.pixel_shader,v.vertex_variant,v.vertex_defaults,v.pixel_defaults,v.incompatible)
FIELDS(TitleVertexResource,v.fetch,v.stride_words)
FIELDS(TitleVertexFetch,v.fetch,v.stride_words,v.source_register,v.source_component,v.instruction,
    v.destination_register,v.format,v.offset_words,v.exponent,v.swizzle,v.source_relative,
    v.destination_relative,v.index_rounded,v.is_signed,v.is_normalized,v.signed_rf,v.mini,v.predicated)
FIELDS(TitleTextureFetch,v.instruction,v.fetch,v.opcode,v.mag_filter,v.min_filter,v.mip_filter,v.aniso_filter,
    v.lod_bias_sixteenths,v.offset_x_halves,v.offset_y_halves,v.offset_z_halves,v.computed_lod,v.register_lod,v.register_gradients)
FIELDS(TitleShaderResources,v.vertices,v.fetches,v.textures,v.texture_mask)
FIELDS(ShaderArtifact::Specialization,v.id,v.value)
FIELDS(ShaderArtifact,v.source_hash,v.spirv,v.source_words,v.specialization)
FIELDS(TitleSceneShaderPair,v.vertex_file,v.pixel_file,v.vertex,v.pixel,v.pixel_fetch0_unsigned,v.asset_mask,v.optional_asset_mask)
FIELDS(TexturePacket::MipLevel,v.width,v.height,v.row_bytes,v.offset)
FIELDS(TitleTextureLayout::MipLevel,v.width,v.height,v.pitch_blocks,v.offset_x,v.offset_y,v.source_offset,v.source_bytes)
FIELDS(TitleTextureLayout,v.texture,v.address,v.mip_address,v.pitch_blocks,v.block_width,v.block_bytes,
    v.offset_x,v.offset_y,v.endian,v.tiled,v.bgra,v.opaque_alpha,v.source_bytes,v.face_stride_bytes,v.mip_source_bytes,v.mips)
FIELDS(TitleTextureSnapshot,v.fetch,v.layout,v.source,v.mip_source,v.texture,v.fingerprint)
FIELDS(TitleSceneRange,v.address,v.bytes)
FIELDS(TitleSceneIndices,v.primitive,v.element_bytes,v.endian,v.reset_register,v.raster_control,v.index_offset,
    v.min_index,v.max_index,v.restart_count,v.source,v.triangles,v.fingerprint)
FIELDS(TitleScenePositions,v.declaration,v.endian,v.stride,v.fingerprint,v.values)
FIELDS(TitleSceneAttribute,v.declaration,v.endian,v.values)
FIELDS(TitleSceneAttributes,v.strides,v.counts,v.fields,v.fingerprint)
FIELDS(TitleSceneInputs,v.frame,v.operation,v.preceding_resolve,v.preceding_clear,v.primitive,v.index_count,
    v.index_element,v.index_endian,v.vertex_variant,v.shader_state,v.raster,v.viewport,v.shaders,v.textures,
    v.anisotropic_override,v.unavailable_textures,v.no_op,v.packet_preparations,v.packet_rejection,
    v.vertex_code,v.pixel_code,v.vertex_resources,v.pixel_resources,v.vertex_finalizations,
    v.vertex_producer_selections,v.vertex_finalization_failed,v.fetch_words,v.indices,v.index_sequence,
    v.positions,v.attributes,v.vertices)
FIELDS(TitleSceneArchiveEntry,v.gpu_frame,v.gpu_order,v.token,v.had_packet,v.inputs)
#undef FIELDS

template<class A,class T> void texture_fields(A& a,T& v) {
    a(v.width,v.height,v.row_bytes,v.format,v.dimension,v.min_filter,v.mag_filter,
        v.mip_filter,v.max_anisotropy,v.mips,v.address_u,v.address_v);
}
struct Writer {
    Store& store;
    std::vector<uint8_t> bytes;
    explicit Writer(Store& owner):store(owner) {}
    void append(std::span<const uint8_t> b) {
        if(b.size()>expansion_limit-bytes.size())invalid("Scene archive serialization bound");
        bytes.insert(bytes.end(),b.begin(),b.end());
    }
    template<class... T> void operator()(const T&... v) {(value(v),...);}
    template<class T> void value(const T& v) {
        if constexpr(std::is_same_v<T,bool>)value(uint8_t(v));
        else if constexpr(std::is_enum_v<T>)value(uint32_t(v));
        else if constexpr(std::is_arithmetic_v<T>)append({reinterpret_cast<const uint8_t*>(&v),sizeof(T)});
        else fields(*this,v);
    }
    template<class T,size_t N> void value(const std::array<T,N>& v) {for(const auto& x:v)value(x);}
    template<class T> void value(const std::optional<T>& v) {value(bool(v));if(v)value(*v);}
    template<class T> void value(const std::vector<T>& v) {
        if(v.size()>vector_limit/sizeof(T))invalid("Scene archive vector bound");
        value(uint32_t(v.size()));for(const auto& x:v)value(x);
    }
    void value(const std::vector<uint8_t>& v) {
        if(v.size()>vector_limit)invalid("Scene archive byte-vector bound");
        value(uint32_t(v.size()));append(v);
    }
    void value(const GuestBytes& v) {value(v.vector());}   // the same bytes on disk as a byte vector
    void value(const SharedWords& v) {value(v.value());}   // the same words on disk as a vector
    template<class T> void value(const SharedVector<T>& v) {value(v.value());}   // the same list on disk as a vector
    void value(const SharedResources& v) {value(v.value());}   // the same plan on disk as a value
    void value(const std::string& v) {
        if(v.size()>4096)invalid("Scene archive string bound");
        value(uint32_t(v.size()));append({reinterpret_cast<const uint8_t*>(v.data()),v.size()});
    }
    template<class T> void value(const std::shared_ptr<const T>& v) {
        value(bool(v));if(!v)return;
        auto found=store.shared.find(v.get());
        if(found!=store.shared.end() && !found->second.owner.expired()) {value(found->second.blob);return;}
        Writer nested{store};nested.value(*v);const auto blob=store.put(nested.bytes);
        store.shared[v.get()]={v,blob};value(blob);
    }
    void value(const TitleShaderConstants& v) {value(v.snapshot());}
    void value(const TitleRasterState& v) {
        for(uint32_t i=0;i<TitleRasterState::count;++i)value(v.owned(TitleRasterState::Field(i)));
    }
    void value(const TexturePacket& v) {
        texture_fields(*this,v);
        const auto payload=v.bytes();if(payload.size()>vector_limit)invalid("Scene archive texture bound");
        value(uint32_t(payload.size()));append(payload);
    }
};
struct Reader {
    std::filesystem::path root;
    std::span<const uint8_t> bytes;
    ReadBudget& budget;
    size_t offset=0;
    void read(void* out,size_t size) {
        if(size>bytes.size()-offset)invalid("Scene archive truncated");
        if(size)std::memcpy(out,bytes.data()+offset,size);
        offset+=size;
    }
    template<class... T> void operator()(T&... v) {(value(v),...);}
    template<class T> void value(T& v) {
        if constexpr(std::is_same_v<T,bool>) {uint8_t b;value(b);if(b>1)invalid("Scene archive boolean");v=b;}
        else if constexpr(std::is_enum_v<T>) {uint32_t b;value(b);v=T(b);}
        else if constexpr(std::is_arithmetic_v<T>)read(&v,sizeof(T));
        else fields(*this,v);
    }
    template<class T,size_t N> void value(std::array<T,N>& v) {for(auto& x:v)value(x);}
    template<class T> void value(std::optional<T>& v) {bool present;value(present);if(present) {v.emplace();value(*v);}else v.reset();}
    template<class T> void value(std::vector<T>& v) {
        uint32_t n;value(n);
        if(n>vector_limit/sizeof(T) || n>bytes.size()-offset)invalid("Scene archive vector count");
        budget.take(size_t(n)*sizeof(T));v.resize(n);for(auto& x:v)value(x);
    }
    void value(std::vector<uint8_t>& v) {
        uint32_t n;value(n);if(n>vector_limit || n>bytes.size()-offset)invalid("Scene archive byte-vector count");
        budget.take(n);v.resize(n);read(v.data(),n);
    }
    void value(GuestBytes& v) {std::vector<uint8_t> loaded;value(loaded);v=std::move(loaded);}
    void value(SharedWords& v) {SharedWords::Words loaded;value(loaded);v=std::move(loaded);}
    template<class T> void value(SharedVector<T>& v) {std::vector<T> loaded;value(loaded);v=std::move(loaded);}
    void value(SharedResources& v) {TitleShaderResources loaded;value(loaded);v=std::move(loaded);}
    void value(std::string& v) {
        uint32_t n;value(n);if(n>4096 || n>bytes.size()-offset)invalid("Scene archive string count");
        budget.take(n);v.resize(n);read(v.data(),n);
    }
    template<class T> void value(std::shared_ptr<const T>& v) {
        bool present;value(present);if(!present) {v.reset();return;}
        Blob b;value(b);
        const auto key=std::tuple{std::type_index(typeid(T)),b.size,b.hash};
        if(auto found=budget.shared.find(key);found!=budget.shared.end()) {
            v=std::static_pointer_cast<const T>(found->second);return;
        }
        budget.take(b.size);
        auto raw=unpack_file(root/blob_name(b),b.size);
        if(raw.size()!=b.size || checksum(raw)!=b.hash)invalid("Scene archive blob identity differs");
        budget.take(sizeof(T));auto next=std::make_shared<T>();Reader nested{root,raw,budget};nested.value(*next);nested.end();v=next;
        budget.shared.emplace(key,v);
    }
    void value(TitleShaderConstants& v) {TitleShaderConstants::Snapshot s;value(s);v=TitleShaderConstants::restore(s);}
    void value(TitleRasterState& v) {
        v.reset();for(uint32_t i=0;i<TitleRasterState::count;++i) {std::optional<uint32_t> word;value(word);if(word)v.set(TitleRasterState::Field(i),*word);}
    }
    void value(TexturePacket& v) {texture_fields(*this,v);value(v.rgba);v.shared_rgba.reset();}
    void end() {if(offset!=bytes.size())invalid("Scene archive trailing data");}
};
void validate_identity(const TitleSceneInputs& in,uint64_t frame,uint64_t order,uint32_t token) {
    if(!frame || !order || !token || !in.frame.device || !in.operation ||
       in.operation->frame!=in.frame || !in.operation->call || !in.operation->order ||
       in.operation->entry!=0x823B4710 || in.operation->segment)
        invalid("Scene archive requires an exact indexed input join");
}
} // namespace
struct TitleSceneArchiveWriter::Impl {Store store;};
TitleSceneArchiveWriter::TitleSceneArchiveWriter(const std::filesystem::path& root,uint64_t budget):impl_(std::make_unique<Impl>()) {
    static_assert(std::endian::native==std::endian::little);
    if(budget<65536 || budget>maximum_budget)invalid("Scene archive disk budget");
    if(std::filesystem::space(root.parent_path().empty()?".":root.parent_path()).available<budget+64*1024*1024)
        throw Error(ErrorCode::backpressure,"Scene archive startup reservation unavailable");
    if(!std::filesystem::create_directory(root))invalid("Scene archive requires a fresh directory");
    impl_->store.root=root;impl_->store.budget=budget;
}
TitleSceneArchiveWriter::~TitleSceneArchiveWriter()=default;
uint64_t TitleSceneArchiveWriter::charged_bytes() const {return impl_->store.charged;}
uint64_t TitleSceneArchiveWriter::records() const {return impl_->store.records;}
std::filesystem::path TitleSceneArchiveWriter::save(const TitleSceneInputs& in,uint64_t frame,uint64_t order,uint32_t token) {
    auto& store=impl_->store;
    if(store.failed)invalid("Scene archive writer already failed");
    try {
        validate_identity(in,frame,order,token);
        if(store.records==record_limit || !store.identities.emplace(frame,order).second)
            invalid("Scene archive duplicate identity/record limit");
        Writer w{store};w.value(magic);w(frame,order,token,bool(in.packet),in);
        const auto path=store.root/entry_name(frame,order);store.publish(path,w.bytes);++store.records;return path;
    } catch(...) {store.failed=true;throw;}
}
TitleSceneArchiveEntry load_title_scene_archive_entry(const std::filesystem::path& path) {
    static_assert(std::endian::native==std::endian::little);
    const auto bytes=unpack_file(path);ReadBudget budget;budget.take(bytes.size());
    Reader r{path.parent_path(),bytes,budget};uint64_t schema;r.value(schema);
    if(schema!=magic)invalid("Scene archive schema");
    TitleSceneArchiveEntry out;r.value(out);r.end();validate_identity(out.inputs,out.gpu_frame,out.gpu_order,out.token);
    if(path.filename()!=entry_name(out.gpu_frame,out.gpu_order))invalid("Scene archive filename identity differs");
    return out;
}
}
