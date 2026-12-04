#include "title_scene_inputs.h"
#include "title_shader_source.h"
#include "title_scene_packet.h"

#include <execinfo.h>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
namespace thps::native_renderer {
void PendingBytes::report_guest_wait() {
    void* frames[24];
    const int count=backtrace(frames,24);
    std::fprintf(stderr,"native defer streams: a guest-thread wait for stream bytes, from:\n");
    backtrace_symbols_fd(frames,count,2);
}
size_t TitleSceneInputs::byte_size() const {
    return sizeof(*this)+(preceding_clear?preceding_clear->no_ops.capacity()*sizeof(TitleSceneNoOp):0)+(packet?title_scene_packet_bytes(*packet):0)+packet_rejection.capacity()+(vertex_code.size()+pixel_code.size()+bound_vertex_code.size())*4+indices.bytes.size()+
        vertices[0].bytes.size()+vertices[1].bytes.size()+
        (vertex_resources->vertices.size()+pixel_resources->vertices.size())*sizeof(TitleVertexResource)+
        (vertex_resources->fetches.size()+pixel_resources->fetches.size())*sizeof(TitleVertexFetch)+
        (index_sequence?index_sequence->byte_size():0)+(positions?positions->byte_size():0)+(attributes?attributes->byte_size():0);
}
TitleSceneInputs copy_title_scene_inputs(uint32_t device,uint32_t primitive,
    uint32_t base_vertex,uint32_t first_index,uint32_t index_count,
    TitleShaderConstants previous,const TitleRasterState& previous_raster,
    ReadUiBytes virtual_read,
    ReadUiBytes physical_read,void* context,
    const std::vector<std::uint32_t>* synthetic_indices,uint32_t pixel_fallback,bool defer_indices,
    StreamSnapshotProvider stream_snapshot,ShaderCodeProvider code) {
    TitleSceneInputs next;
    copy_title_scene_inputs_into(next,device,primitive,base_vertex,first_index,index_count,std::move(previous),previous_raster,virtual_read,
        physical_read,context,synthetic_indices,pixel_fallback,defer_indices,stream_snapshot,code);
    return next;
}
namespace {
// The guest-thread half of a draw's inputs: what the observed state's chain and the post-draw checks need at the draw (its scope, the
// constants the title's own bank loads adopt, the vertex program the draw patches afterwards). copy_title_scene_inputs_tail is the rest.
void copy_title_scene_inputs_head(TitleSceneInputs& next,uint32_t device,uint32_t primitive,
    uint32_t base_vertex,uint32_t index_count,TitleShaderConstants previous,
    ReadUiBytes virtual_read,ReadUiBytes physical_read,void* context,uint32_t pixel_fallback,ShaderCodeProvider code,bool load_constants=true) {
    if(base_vertex || !index_count || index_count>65535 ||
       (primitive!=4 && primitive!=6 && primitive!=13) || !physical_read)
        throw Error(ErrorCode::unsupported,"Scene indexed submission outside single-draw scope");
    const auto read=[&](uint64_t address,void* out,size_t size) {
        if(address>UINT32_MAX || size>uint64_t(UINT32_MAX)+1-address ||
           !virtual_read(context,uint32_t(address),out,size))
            throw Error(ErrorCode::invalid_input,"Scene CPU metadata read bounds");
    };
    const auto word=[&](uint64_t address) {
        uint8_t b[4];read(address,b,4);
        return uint32_t(b[0])<<24|uint32_t(b[1])<<16|uint32_t(b[2])<<8|b[3];
    };
    uint8_t query=0,flags=0;read(uint64_t(device)+11915,&query,1);read(uint64_t(device)+10808,&flags,1);
    if(query || (flags&2))throw Error(ErrorCode::unsupported,"Scene conditional indexed submission");
    next.primitive=primitive;next.index_count=index_count;
    if(load_constants)next.shader_state=prepare_title_indexed_constants(device,std::move(previous),virtual_read,physical_read,context,pixel_fallback);
    else set_title_indexed_shaders(next.shader_state,device,virtual_read,context,pixel_fallback);   // a fresh record's: its constants stay empty
    const uint64_t vs=next.shader_state.vertex_shader,ps=next.shader_state.pixel_shader;
    if(!vs)throw Error(ErrorCode::unsupported,"Scene vertex shader missing");
    next.vertex_variant=!ps && (word(vs+872)&0x20)?1:0;
    // `code`: a copy of the program made ahead (the draw hook's helper thread), taken when it is the same object, variant and size.
    if(!(code && code(context,uint32_t(vs),next.vertex_variant,false,0,next.vertex_code)))
        next.vertex_code=copy_title_scene_vertex_code(uint32_t(vs),next.vertex_variant,virtual_read,physical_read,context);
}
}  // namespace
bool take_memoized_title_scene_indices(TitleSceneInputs& inputs,const uint8_t* bytes,size_t size);
void copy_title_scene_inputs_tail(TitleSceneInputs& next,uint32_t device,uint32_t base_vertex,uint32_t first_index,
    const TitleRasterState& previous_raster,ReadUiBytes virtual_read,ReadUiBytes physical_read,void* context,
    const std::vector<std::uint32_t>* synthetic_indices,bool defer_indices,StreamSnapshotProvider stream_snapshot,ShaderCodeProvider code,
    const TitleRasterState* committed_raster) try {
    const uint32_t index_count=next.index_count;
    next.frame=copy_title_frame_identity(device,virtual_read,context);
    const auto read=[&](uint64_t address,void* out,size_t size) {
        if(address>UINT32_MAX || size>uint64_t(UINT32_MAX)+1-address ||
           !virtual_read(context,uint32_t(address),out,size))
            throw Error(ErrorCode::invalid_input,"Scene CPU metadata read bounds");
    };
    const auto word=[&](uint64_t address) {
        uint8_t b[4];read(address,b,4);
        return uint32_t(b[0])<<24|uint32_t(b[1])<<16|uint32_t(b[2])<<8|b[3];
    };
    if(committed_raster) {
        // The replay's refusal: 823C28D8's bin-selected mode writes (title_scene_raster.cpp).
        if((uint64_t(word(uint64_t(device)+16))<<32|word(uint64_t(device)+20))&(uint64_t(15)<<49) && (word(uint64_t(device)+10808)&0x40000000u))
            throw Error(ErrorCode::unsupported,"Scene raster bin-selected shader mode");
        next.raster=*committed_raster;
        next.raster.set(TitleRasterState::index_offset,base_vertex);
    } else next.raster=prepare_title_scene_raster(device,base_vertex,previous_raster,virtual_read,context);
    next.viewport=derive_title_viewport(next.raster,TitleViewportPolicy{},
        (next.raster.get(TitleRasterState::mode_control)&7)==5?std::optional<bool>(false):std::nullopt);
    const uint64_t ps=next.shader_state.pixel_shader;
    const auto size=[&](uint64_t object,uint32_t common,uint32_t table) {
        const uint32_t offset=word(object+table);
        if(offset>65536 || (offset&3))throw Error(ErrorCode::invalid_input,"Scene shader metadata bounds");
        const auto bytes=word(object+common+offset+4);
        if(!bytes || bytes>65536 || (bytes&3))throw Error(ErrorCode::invalid_input,"Scene shader size bounds");
        return bytes/4;
    };
    // A pixel program taken already (native_layer_s1_constants takes it on the guest's thread, where the memo hands out the words its lean
    // plans are keyed by) is kept.
    if(ps && next.pixel_code.empty()) {
        const uint32_t expected=size(ps,40,64);
        if(!(code && code(context,uint32_t(ps),0,true,expected,next.pixel_code)))
            next.pixel_code=copy_title_pixel_shader_source(uint32_t(ps),expected,virtual_read,physical_read,context);
    }
    {
        // The whole fetch-constant block in one read: it was one guest-memory read (a heap range query under a lock) for each of its 192 words, about a
        // third of the draw hook.
        std::array<uint8_t,sizeof(next.fetch_words)> block;
        read(uint64_t(device)+1024,block.data(),block.size());
        for(size_t i=0;i<next.fetch_words.size();++i)
            next.fetch_words[i]=uint32_t(block[i*4])<<24|uint32_t(block[i*4+1])<<16|uint32_t(block[i*4+2])<<8|block[i*4+3];
    }
    size_t total=0;
    // `snapshot`: the stream snapshot provider (vertex streams only), which may hand back an earlier draw's copy of unchanged bytes.
    const auto copy=[&](TitleSceneRange& range,size_t bytes,StreamSnapshotProvider snapshot=nullptr) {
        if(!bytes || uint64_t(range.address)+bytes>0x20000000 || bytes>4*1024*1024-total)
            throw Error(ErrorCode::invalid_input,"Scene geometry range/budget");
        total+=bytes;
        if(snapshot && pending_stream_provider()) {
            auto pending=pending_stream_provider()(context,range.address,bytes);
            if(!pending || pending->size!=bytes)throw Error(ErrorCode::invalid_input,"Scene geometry deferral failed");
            range.bytes=GuestBytes(std::move(pending));
            return;
        }
        if(snapshot) {
            auto shared=snapshot(context,range.address,bytes);
            if(!shared || shared->size()!=bytes)throw Error(ErrorCode::invalid_input,"Scene geometry copy failed");
            range.bytes=GuestBytes(std::move(shared));
            return;
        }
        if(const auto copier=byte_copy_provider()) {
            auto shared=copier(context,range.address,bytes);
            if(!shared || shared->size()!=bytes)throw Error(ErrorCode::invalid_input,"Scene geometry copy failed");
            range.bytes=GuestBytes(std::move(shared));
            return;
        }
        GuestBytes::Storage copied(bytes);
        if(!physical_read(context,range.address,copied.data(),bytes))
            throw Error(ErrorCode::invalid_input,"Scene geometry copy failed");
        range.bytes=std::move(copied);
    };
    if(synthetic_indices!=nullptr) {
        // A draw the title issued with no index buffer (DrawPrimitive): the sequence is supplied here, so the guest's index object is not read at all.
        // 16-bit little-endian is element 2 with endian 0, the pair decode_title_index_values reads as plain bytes; the count is the sequence's own.
        if(synthetic_indices->empty() || synthetic_indices->size()>65535)
            throw Error(ErrorCode::invalid_input,"Scene synthetic index count");
        next.index_element=2;next.index_endian=0;next.index_count=uint32_t(synthetic_indices->size());
        next.indices.address=0;
        GuestBytes::Storage sequence(synthetic_indices->size()*2);
        for(size_t i=0;i<synthetic_indices->size();++i) {
            const uint32_t value=(*synthetic_indices)[i];
            if(value>0xFFFFu)throw Error(ErrorCode::invalid_input,"Scene synthetic index value");
            sequence[i*2]=uint8_t(value&0xFFu);sequence[i*2+1]=uint8_t((value>>8)&0xFFu);
        }
        next.indices.bytes=std::move(sequence);
    } else {
    const uint64_t index_object=word(uint64_t(device)+12164);
    if(!index_object)throw Error(ErrorCode::invalid_input,"Scene index object missing");
    const uint32_t header=word(index_object);
    next.index_element=header&0x80000000u?4:2;next.index_endian=(header>>29)&3;
    const uint64_t offset=uint64_t(first_index)*next.index_element;
    const uint64_t bytes=uint64_t(index_count)*next.index_element;
    if(offset+bytes>(word(index_object+28)&0x0fffffffu))
        throw Error(ErrorCode::invalid_input,"Scene index subrange bounds");
    const uint64_t source=uint64_t(word(index_object+24))+offset;
    if(source>UINT32_MAX || source%next.index_element)
        throw Error(ErrorCode::invalid_input,"Scene index source overflow/alignment");
    const uint32_t raw=uint32_t(source);
    // Translate after first-index addition: carries can change the alias bank.
    next.indices.address=(raw&0x1fffffffu)+(((raw>>20)+512)&0x1000);
    const auto viewer=index_view_provider();
    const uint8_t* view=nullptr;
    if(viewer && bytes && uint64_t(next.indices.address)+bytes<=0x20000000 && bytes<=4*1024*1024-total)
        view=viewer(context,next.indices.address,size_t(bytes));
    if(view && take_memoized_title_scene_indices(next,view,size_t(bytes))) total+=size_t(bytes);   // native_tail_index_memo
    else copy(next.indices,size_t(bytes));
    }
    if(!defer_indices)prepare_deferred_title_scene_indices(next);
    for(uint32_t i=0;i<2;++i) {
        const auto first=next.fetch_words[(94+i)*2],second=next.fetch_words[(94+i)*2+1];
        if((first&3)!=3)continue;
        next.vertices[i].address=first&~3u;
        copy(next.vertices[i],((second>>2)&0xffffffu)*4u,stream_snapshot);
    }
    if(next.vertices[1].bytes.empty())throw Error(ErrorCode::unsupported,"Scene stream zero missing");
    if(next.frame!=copy_title_frame_identity(device,virtual_read,context))
        throw Error(ErrorCode::invalid_input,"Scene CPU interval changed during snapshot");
} catch(const Error&) {throw;}
catch(...) {throw Error(ErrorCode::invalid_input,"Scene input reader threw");}
void copy_title_scene_inputs_into(TitleSceneInputs& next,uint32_t device,uint32_t primitive,
    uint32_t base_vertex,uint32_t first_index,uint32_t index_count,
    TitleShaderConstants previous,const TitleRasterState& previous_raster,
    ReadUiBytes virtual_read,
    ReadUiBytes physical_read,void* context,
    const std::vector<std::uint32_t>* synthetic_indices,uint32_t pixel_fallback,bool defer_indices,
    StreamSnapshotProvider stream_snapshot,ShaderCodeProvider code) try {
    // The whole copy sits in one CPU interval: the tail brackets its own reads, and this the head's (it reads the programs first).
    const auto frame=copy_title_frame_identity(device,virtual_read,context);
    copy_title_scene_inputs_head(next,device,primitive,base_vertex,index_count,std::move(previous),virtual_read,physical_read,context,
        pixel_fallback,code);
    copy_title_scene_inputs_tail(next,device,base_vertex,first_index,previous_raster,virtual_read,physical_read,context,synthetic_indices,
        defer_indices,stream_snapshot,code);
    if(next.frame!=frame)throw Error(ErrorCode::invalid_input,"Scene CPU interval changed during snapshot");
} catch(const Error&) {throw;}
catch(...) {throw Error(ErrorCode::invalid_input,"Scene input reader threw");}
void copy_title_scene_inputs_head_into(TitleSceneInputs& next,uint32_t device,uint32_t primitive,uint32_t base_vertex,uint32_t index_count,
    TitleShaderConstants previous,ReadUiBytes virtual_read,ReadUiBytes physical_read,void* context,uint32_t pixel_fallback,
    ShaderCodeProvider code,bool load_constants) try {
    copy_title_scene_inputs_head(next,device,primitive,base_vertex,index_count,std::move(previous),virtual_read,physical_read,context,
        pixel_fallback,code,load_constants);
} catch(const Error&) {throw;}
catch(...) {throw Error(ErrorCode::invalid_input,"Scene input reader threw");}
bool& index_memo_shared_setting() {static bool on=false;return on;}
uint32_t& index_memo_front_setting() {static uint32_t mode=0;return mode;}
namespace {
struct IndexMemoSlot {uint64_t key=0;std::shared_ptr<const TitleSceneIndices> decoded;};
struct SharedIndexMemo {
    static constexpr size_t kSlots=16384,kShards=64;
    std::array<IndexMemoSlot,kSlots> slots;
    std::array<std::atomic_flag,kShards> locks{};
    struct Guard {
        std::atomic_flag& flag;
        explicit Guard(std::atomic_flag& f):flag(f) {while(flag.test_and_set(std::memory_order_acquire))__builtin_ia32_pause();}
        ~Guard() {flag.clear(std::memory_order_release);}
    };
};
SharedIndexMemo& shared_index_memo() {static auto* memo=new SharedIndexMemo();return *memo;}
}
namespace {
uint64_t index_memo_key(uint64_t hash,uint32_t primitive,uint32_t element,uint32_t endian,uint32_t reset,uint32_t control,uint32_t offset,
    uint32_t low,uint32_t high) {
    uint64_t key=hash;
    for(const uint64_t value:{uint64_t(primitive),uint64_t(element)<<8|endian,uint64_t(reset),uint64_t(control),uint64_t(offset),
                              uint64_t(low)<<32|high})
        key=(key^value)*0xFF51AFD7ED558CCDull;
    return key;
}
}  // namespace
// native_tail_index_memo: the shared memo's lookup on the guest's bytes in place, before any copy (the same key, slot and full compare as
// prepare_deferred_title_scene_indices). On a hit the draw takes the decode and, as its index bytes, the decode's own copy of the source
// (equal to the guest's bytes by the compare). False (nothing changed) on a miss, with no hash function, or with the per-thread memo.
namespace {
// native_index_memo_front: per converting thread, the decode this thread last took for an index range (guest address and byte count),
// direct-mapped. A hit is proved as the shared memo's is - the decode parameters equal and its own copy of the source compared with the
// guest's bytes now - so it skips only the XXH3 of the bytes and the shared slot's lock (a line every converter writes). A slot holds its
// decode alive until the range's next miss on this thread replaces it.
struct IndexFrontSlot {uint32_t address=0,size=0;std::shared_ptr<const TitleSceneIndices> decoded;};
constexpr size_t kIndexFrontSlots=2048;
struct IndexFrontCounts {std::atomic<uint64_t> hits{0},misses{0},filled{0};};
IndexFrontCounts& index_front_counts() {static auto* counts=new IndexFrontCounts();return *counts;}
IndexFrontSlot& index_front_slot(uint32_t address,size_t size) {
    thread_local std::unique_ptr<std::array<IndexFrontSlot,kIndexFrontSlots>> slots;
    if(!slots)slots=std::make_unique<std::array<IndexFrontSlot,kIndexFrontSlots>>();
    const uint64_t key=uint64_t(address)<<32|uint32_t(size);
    return (*slots)[size_t((key^(key>>29))*0x9E3779B97F4A7C15ull>>53)];   // 11 bits
}
// Counted per thread and folded into the shared counters every 4,096 lookups (a shared add a lookup would be the line this saves).
struct IndexFrontLocal {uint64_t hits=0,misses=0,filled=0;};
thread_local IndexFrontLocal t_index_front_counts;
void note_index_front(bool hit) {
    auto& l=t_index_front_counts;
    ++(hit?l.hits:l.misses);
    if(((l.hits+l.misses)&4095u)!=0)return;
    auto& c=index_front_counts();
    const uint64_t before=c.hits.fetch_add(l.hits,std::memory_order_relaxed);
    c.misses.fetch_add(l.misses,std::memory_order_relaxed);c.filled.fetch_add(l.filled,std::memory_order_relaxed);
    const uint64_t now=before+l.hits;
    l=IndexFrontLocal{};
    if((before>>20)!=(now>>20))
        std::fprintf(stderr,"native index memo front: hits=%llu misses=%llu filled=%llu\n",(unsigned long long)now,
                     (unsigned long long)c.misses.load(std::memory_order_relaxed),(unsigned long long)c.filled.load(std::memory_order_relaxed));
}
}  // namespace
bool take_memoized_title_scene_indices(TitleSceneInputs& inputs,const uint8_t* bytes,size_t size) {
    if(inputs.index_sequence || !index_memo_shared_setting() || !bytes || !size)return false;
    const TextureSourceHash hash=title_texture_source_hash().load(std::memory_order_relaxed);
    if(!hash)return false;
    using R=TitleRasterState;
    const uint32_t reset=inputs.raster.get(R::index_reset),control=inputs.raster.get(R::raster_control),offset=inputs.raster.get(R::index_offset),
                   low=inputs.raster.get(R::min_index),high=inputs.raster.get(R::max_index);
    const auto same=[&](const TitleSceneIndices& d) {
        return d.primitive==inputs.primitive && d.element_bytes==inputs.index_element && d.endian==inputs.index_endian && d.reset_register==reset &&
               d.raster_control==control && d.index_offset==offset && d.min_index==low && d.max_index==high && d.source.size()==size &&
               std::memcmp(d.source.data(),bytes,size)==0;
    };
    IndexFrontSlot* front=nullptr;
    if(index_memo_front_setting()!=0u) {
        front=&index_front_slot(inputs.indices.address,size);
        if(front->decoded && front->address==inputs.indices.address && front->size==size && same(*front->decoded)) {
            note_index_front(true);
            inputs.indices.bytes=GuestBytes(std::shared_ptr<const std::vector<uint8_t>>(front->decoded,&front->decoded->source));
            inputs.index_sequence=front->decoded;
            return true;
        }
        note_index_front(false);
    }
    const uint64_t key=index_memo_key(hash(bytes,size),inputs.primitive,inputs.index_element,inputs.index_endian,reset,control,offset,low,high);
    auto& memo=shared_index_memo();
    const size_t at=size_t((key^(key>>31))*0x9E3779B97F4A7C15ull>>50);   // 14 bits
    std::shared_ptr<const TitleSceneIndices> found;
    {
        SharedIndexMemo::Guard guard(memo.locks[at%SharedIndexMemo::kShards]);
        if(memo.slots[at].key==key)found=memo.slots[at].decoded;
    }
    if(!found)return false;
    if(!same(*found))return false;
    inputs.indices.bytes=GuestBytes(std::shared_ptr<const std::vector<uint8_t>>(found,&found->source));
    if(front) {
        front->address=inputs.indices.address;front->size=uint32_t(size);
        front->decoded=found;   // the slot's previous decode is released here, on this thread, as the shared memo's replaced one is
        ++t_index_front_counts.filled;
    }
    inputs.index_sequence=std::move(found);
    return true;
}
void prepare_deferred_title_scene_indices(TitleSceneInputs& inputs) {
    if(inputs.index_sequence)return;
    using R=TitleRasterState;
    const uint32_t reset=inputs.raster.get(R::index_reset),control=inputs.raster.get(R::raster_control),offset=inputs.raster.get(R::index_offset),
                   low=inputs.raster.get(R::min_index),high=inputs.raster.get(R::max_index);
    const auto decode=[&] {
        return prepare_title_scene_indices(inputs.indices.bytes,inputs.primitive,inputs.index_element,inputs.index_endian,reset,control,offset,low,
            high);
    };
    // A draw's indices are mostly the same bytes every frame (a level's static meshes), and the decode is ~3 us a draw of the conversion
    // workers on the Deck. A decode is kept per thread by the bytes' hash and the decode parameters and handed out again when its own copy of
    // the source equals these bytes - a compare, so a hash collision costs a decode, never a wrong result.
    const TextureSourceHash hash=title_texture_source_hash().load(std::memory_order_relaxed);
    const std::span<const uint8_t> bytes=inputs.indices.bytes;
    if(!hash || bytes.empty()) {inputs.index_sequence=decode();return;}
    const uint64_t key=index_memo_key(hash(bytes.data(),bytes.size()),inputs.primitive,inputs.index_element,inputs.index_endian,reset,control,
        offset,low,high);
    const auto matches=[&](const TitleSceneIndices& d) {
        return d.primitive==inputs.primitive && d.element_bytes==inputs.index_element && d.endian==inputs.index_endian && d.reset_register==reset &&
               d.raster_control==control && d.index_offset==offset && d.min_index==low && d.max_index==high && d.source.size()==bytes.size() &&
               std::memcmp(d.source.data(),bytes.data(),bytes.size())==0;
    };
    if(index_memo_shared_setting()) {
        auto& memo=shared_index_memo();
        const size_t at=size_t((key^(key>>31))*0x9E3779B97F4A7C15ull>>50);   // 14 bits
        auto& lock=memo.locks[at%SharedIndexMemo::kShards];
        std::shared_ptr<const TitleSceneIndices> found;
        {
            SharedIndexMemo::Guard guard(lock);
            if(memo.slots[at].key==key)found=memo.slots[at].decoded;
        }
        if(found && matches(*found)) {inputs.index_sequence=std::move(found);return;}   // compared outside the lock: the entry is immutable
        inputs.index_sequence=decode();
        std::shared_ptr<const TitleSceneIndices> old;
        {
            SharedIndexMemo::Guard guard(lock);
            old=std::move(memo.slots[at].decoded);   // released after the lock
            memo.slots[at].key=key;memo.slots[at].decoded=inputs.index_sequence;
        }
        return;
    }
    struct Slot {uint64_t key=0;std::shared_ptr<const TitleSceneIndices> decoded;};
    thread_local std::array<Slot,4096> slots;
    auto& slot=slots[(key^(key>>31))*0x9E3779B97F4A7C15ull>>52];
    if(slot.key==key && slot.decoded) {
        const auto& d=*slot.decoded;
        if(d.primitive==inputs.primitive && d.element_bytes==inputs.index_element && d.endian==inputs.index_endian && d.reset_register==reset &&
           d.raster_control==control && d.index_offset==offset && d.min_index==low && d.max_index==high && d.source.size()==bytes.size() &&
           std::memcmp(d.source.data(),bytes.data(),bytes.size())==0) {
            inputs.index_sequence=slot.decoded;
            return;
        }
    }
    inputs.index_sequence=decode();
    slot.key=key;slot.decoded=inputs.index_sequence;
}
std::vector<uint32_t> copy_title_scene_vertex_code(uint32_t vertex_object,uint32_t variant,ReadUiBytes virtual_read,ReadUiBytes physical_read,
    void* context) {
    const auto word=[&](uint64_t address) {
        uint8_t b[4];
        if(address>UINT32_MAX-3 || !virtual_read(context,uint32_t(address),b,4))
            throw Error(ErrorCode::invalid_input,"Scene CPU metadata read bounds");
        return uint32_t(b[0])<<24|uint32_t(b[1])<<16|uint32_t(b[2])<<8|b[3];
    };
    const uint32_t offset=word(uint64_t(vertex_object)+896+variant*8);
    if(offset>65536 || (offset&3))throw Error(ErrorCode::invalid_input,"Scene shader metadata bounds");
    const auto bytes=word(uint64_t(vertex_object)+872+offset+4);
    if(!bytes || bytes>65536 || (bytes&3))throw Error(ErrorCode::invalid_input,"Scene shader size bounds");
    return copy_title_vertex_shader_variant(vertex_object,variant,bytes/4,virtual_read,physical_read,context);
}
}
