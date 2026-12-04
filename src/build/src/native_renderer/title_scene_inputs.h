#pragma once
#include "title_indexed_constants.h"
#include "title_frame_identity.h"
#include "title_operation_stream.h"
#include "title_resolve_inputs.h"
#include "title_scene_raster.h"
#include "title_viewport.h"
#include "title_scene_shaders.h"
#include "title_texture.h"
#include "title_shader_resources.h"
#include "title_scene_indices.h"
#include <atomic>
#include <memory>
#include <thread>
#include <vector>
#include "title_scene_positions.h"
#include "title_scene_attributes.h"
#include "title_scene_outcome.h"
#include "title_scene_clear.h"

namespace thps::native_renderer {
// Guest bytes a draw copied, immutable once taken and shared between the copies of a record. A draw whose stream is unchanged since an
// earlier draw copied it shares that snapshot instead of copying it again (native_scene_stream_snapshots): heavy views copied ~23 MB of
// vertex streams a frame, 79% of it ranges already copied (census-heavy, 2026-10-23). Reads see a std::vector; a write replaces the whole
// buffer (assign), so a shared snapshot is never changed under another record.
// A vertex stream whose snapshot is still being taken off the guest thread (native_defer_streams, stage 3 of the GPU-resident design): its
// size is known at the draw, its bytes once `ready`. Immutable after `ready`, so any thread may read it then.
struct PendingBytes {
    std::atomic<bool> ready{false};
    std::shared_ptr<const std::vector<uint8_t>> bytes;
    size_t size=0;
    // Waits on a thread the deferral must not stall (the guest's) are counted: the capture should never need the bytes.
    static std::atomic<uint64_t>& guest_waits() {static std::atomic<uint64_t> waits{0};return waits;}
    static bool& on_guest_thread() {static thread_local bool guest=false;return guest;}
    static void report_guest_wait();   // measurement: the caller's backtrace, for the first few waits on the guest thread
    const std::vector<uint8_t>& wait() const {
        if(!ready.load(std::memory_order_acquire)) {
            if(on_guest_thread() && guest_waits().fetch_add(1,std::memory_order_relaxed)<3u)report_guest_wait();
            while(!ready.load(std::memory_order_acquire))std::this_thread::yield();
        }
        static const std::vector<uint8_t> empty;
        return bytes?*bytes:empty;
    }
};
// The deferred form of a stream copy, set by the draw hook for its own capture: when set, copy_title_scene_inputs hands the vertex streams to
// it instead of the snapshot provider (one thread, the guest's; cleared before the hook returns).
using PendingStreamProvider=std::shared_ptr<PendingBytes>(*)(void* context,uint32_t address,size_t bytes);
inline PendingStreamProvider& pending_stream_provider() {static thread_local PendingStreamProvider provider=nullptr;return provider;}
// The copier for the capture's plain byte copies (the index range, and the vertex streams when no snapshot provider is given): the guest's
// physical bytes as shared storage, or null when they cannot be read. Unset, the capture allocates a fresh vector. native_scene_draw sets
// one that recycles buffers across draws (each draw's index and stream copies were four allocations of kilobytes, freed on another thread:
// half the draw hook on the Deck).
using ByteCopyProvider=std::shared_ptr<const std::vector<uint8_t>>(*)(void* context,uint32_t address,size_t bytes);
inline ByteCopyProvider& byte_copy_provider() {static ByteCopyProvider provider=nullptr;return provider;}
// native_tail_index_memo: the index range's guest bytes in place (physical, read now; null to copy them as before). When set and it returns
// bytes, the capture looks the decode memo up with them (prepare_deferred_title_scene_indices' key and full compare, the shared memo only)
// and, on a hit, takes that decode and its own copy of the source as the draw's index bytes - the copy, its pooled buffer and its release
// are skipped; on a miss the range is copied as before (and decoded later).
using IndexViewProvider=const uint8_t*(*)(void* context,uint32_t address,size_t bytes);
inline IndexViewProvider& index_view_provider() {static IndexViewProvider provider=nullptr;return provider;}
class GuestBytes {
public:
    using Storage=std::vector<uint8_t>;
    GuestBytes()=default;
    GuestBytes(Storage bytes):bytes_(bytes.empty()?nullptr:std::make_shared<const Storage>(std::move(bytes))) {}
    GuestBytes(std::initializer_list<uint8_t> bytes):GuestBytes(Storage(bytes)) {}
    explicit GuestBytes(std::shared_ptr<const Storage> shared):bytes_(std::move(shared)) {}
    explicit GuestBytes(std::shared_ptr<PendingBytes> pending):pending_(std::move(pending)) {}
    GuestBytes& operator=(Storage&& bytes) {*this=GuestBytes(std::move(bytes));return *this;}
    GuestBytes& operator=(std::initializer_list<uint8_t> bytes) {*this=GuestBytes(Storage(bytes));return *this;}
    const Storage& vector() const {return pending_?pending_->wait():bytes_?*bytes_:empty_storage();}
    operator const Storage&() const {return vector();}
    operator std::span<const uint8_t>() const {return {data(),size()};}
    const std::shared_ptr<const Storage>& shared() const {if(pending_){pending_->wait();return pending_->bytes;}return bytes_;}
    const uint8_t* data() const {return pending_?pending_->wait().data():bytes_?bytes_->data():nullptr;}
    size_t size() const {return pending_?pending_->size:bytes_?bytes_->size():0;}
    bool empty() const {return size()==0;}
    Storage::const_iterator begin() const {return vector().begin();}
    Storage::const_iterator end() const {return vector().end();}
    uint8_t operator[](size_t index) const {return vector()[index];}
    uint8_t back() const {return vector().back();}
    // Writes (tests, loaders) replace the whole buffer, so a snapshot another record shares is never changed under it.
    void assign(size_t count,uint8_t value) {*this=Storage(count,value);}
    void resize(size_t count) {Storage bytes=vector();bytes.resize(count);*this=std::move(bytes);}
    bool operator==(const GuestBytes& other) const {return vector()==other.vector();}
private:
    static const Storage& empty_storage() {static const Storage empty;return empty;}
    std::shared_ptr<const Storage> bytes_;
    std::shared_ptr<PendingBytes> pending_;
};
struct TitleSceneRange {
    uint32_t address=0;
    GuestBytes bytes;
};
// The guest's vertex stream at a physical address as it stands now, or null when it cannot be read: a fresh copy, or an earlier draw's
// snapshot of the same unchanged bytes. The caller owns how it knows the bytes are unchanged (native_scene_draw: a page write watch).
using StreamSnapshotProvider=std::shared_ptr<const std::vector<uint8_t>>(*)(void* context,uint32_t address,size_t bytes);
// A shader program copied ahead of the capture (vertex: `object` and `variant`; pixel: `object` and its `expected_words`): true when it
// filled `out`, false to have the capture copy it itself.
// `out` is shared words: a provider that memoizes a program hands out the same words to every draw of it.
using ShaderCodeProvider=bool(*)(void* context,uint32_t object,uint32_t variant,bool pixel,uint32_t expected_words,SharedWords& out);
// native_layer_s1_constants: only the registers a translated pair reads, copied from the device's observed constants once the draw's program is
// known (native_scene_draw's FinishDraw), in the order of the pair's float_registers_vertex / float_registers_pixel. `abi` is the pair they were
// taken for; the conversion refuses the draw when it resolves another. The storage belongs to the draw's record.
struct TitleLeanConstants {
    const void* abi=nullptr;
    uint32_t vertex_count=0,pixel_count=0;
    std::array<std::array<uint32_t,4>,256> vertex,pixel;   // the first *_count are the draw's (fixed storage: no fill or allocation a draw)
    std::array<uint32_t,40> control{};
    bool control_known=false;
};
struct TitleSceneInputs {
    TitleFrameIdentity frame;
    std::optional<TitleOperationIdentity> operation;
    // Copied at indexed entry; unaffected by later GPU consumption or CPU calls.
    std::optional<TitleResolveInputs> preceding_resolve;
    std::optional<TitleSceneClearDependency> preceding_clear;
    uint32_t primitive=0,index_count=0,index_element=0,index_endian=0,vertex_variant=0;
    TitleIndexedConstants shader_state;
    // Set instead of shader_state.constants for a draw whose pair's registers were taken alone (TitleLeanConstants).
    const TitleLeanConstants* lean_constants=nullptr;
    TitleRasterState raster;
    TitleViewportState viewport;
    std::shared_ptr<const TitleSceneShaderPair> shaders;
    std::array<std::shared_ptr<const TitleTextureSnapshot>,14> textures;
    int32_t anisotropic_override=-1;
    uint32_t unavailable_textures=0;
    std::shared_ptr<const DrawPacket> packet;
    TitleSceneNoOpReason no_op=TitleSceneNoOpReason::none;
    uint32_t packet_preparations=0;
    std::string packet_rejection;
    SharedWords vertex_code,pixel_code;   // shared with the shader-code memo and every other draw of the program
    SharedResources vertex_resources,pixel_resources;   // shared with the resource cache and every other draw of the program
    // The program the GPU runs for this draw (the last declaration patch of the vertex object, read after the draw call) when it differs from
    // vertex_code. vertex_code stays the hook's copy: it is the family's identity, the key of the pair table and of every translation. The CPU-stream
    // families read their layout (fetch stride, offset, format) from these resources instead.
    bool has_bound_vertex=false;
    SharedWords bound_vertex_code;
    SharedResources bound_vertex_resources;
    uint32_t vertex_finalizations=0,vertex_producer_selections=0;
    bool vertex_finalization_failed=false;
    std::array<uint32_t,192> fetch_words{};
    TitleSceneRange indices;
    std::shared_ptr<const TitleSceneIndices> index_sequence;
    std::shared_ptr<const TitleScenePositions> positions;
    std::shared_ptr<const TitleSceneAttributes> attributes;
    // Audited retail streams only; the consuming draw must reject bindings
    // outside this set. These bytes retain their guest endian convention.
    std::array<TitleSceneRange,2> vertices; // physical fetch94, fetch95
    size_t byte_size() const;
};
// Snapshot before indexed entry, without commands, writes or retained pointers.
// Restrict to one unconditional draw of <=65535 indices and base vertex zero.
// Copied shader sources do not by themselves qualify later declaration patches.
// `synthetic_indices` is for a draw the title issued without an index buffer (DrawPrimitive): the caller supplies the index sequence and the
// guest's index-object registers are not read at all. The sequence is encoded as 16-bit little-endian values (element 2, endian 0), which is what
// decode_title_index_values expects for that pair.
TitleSceneInputs copy_title_scene_inputs(uint32_t device,uint32_t primitive,
    uint32_t base_vertex,uint32_t first_index,uint32_t index_count,
    TitleShaderConstants previous,const TitleRasterState& previous_raster,   // by value: a caller done with its copy moves it in
    ReadUiBytes virtual_read,
    ReadUiBytes physical_read,void* context,
    const std::vector<std::uint32_t>* synthetic_indices=nullptr,uint32_t pixel_fallback=0,bool defer_indices=false,
    StreamSnapshotProvider stream_snapshot=nullptr,ShaderCodeProvider code=nullptr);
// The same, into `out`, which must be default-constructed (a recycled draw record's inputs): the capture fills the record in place instead of
// building the inputs and moving them in (6% of the guest's draw hook). On a throw `out` holds what was read before it.
void copy_title_scene_inputs_into(TitleSceneInputs& out,uint32_t device,uint32_t primitive,
    uint32_t base_vertex,uint32_t first_index,uint32_t index_count,
    TitleShaderConstants previous,const TitleRasterState& previous_raster,
    ReadUiBytes virtual_read,
    ReadUiBytes physical_read,void* context,
    const std::vector<std::uint32_t>* synthetic_indices=nullptr,uint32_t pixel_fallback=0,bool defer_indices=false,
    StreamSnapshotProvider stream_snapshot=nullptr,ShaderCodeProvider code=nullptr);
// The same in two halves (copy_title_scene_inputs_into is the head then the tail). The head is what the guest's thread needs at the draw: its
// scope, primitive and count, the constants (the observed state adopts them) and the vertex program (the draw patches it afterwards). The tail
// is the rest - frame identity, raster, viewport, the pixel program, the fetch block, indices and streams - and may run later, on another
// thread, as long as `virtual_read` serves the device block as the draw left it and the shader objects, streams and indices are still as the
// draw left them (native_capture_replay_verify: equal at the render body's start but for 0.02% of vertex programs, which the head takes).
// `load_constants` false reads only the draw's shader objects (prepare_title_indexed_shaders): the constants are left to the title's own loads
// into the observed state, and `previous` is unused.
void copy_title_scene_inputs_head_into(TitleSceneInputs& out,uint32_t device,uint32_t primitive,uint32_t base_vertex,uint32_t index_count,
    TitleShaderConstants previous,ReadUiBytes virtual_read,ReadUiBytes physical_read,void* context,uint32_t pixel_fallback=0,
    ShaderCodeProvider code=nullptr,bool load_constants=true);
void copy_title_scene_inputs_tail(TitleSceneInputs& out,uint32_t device,uint32_t base_vertex,uint32_t first_index,
    const TitleRasterState& previous_raster,ReadUiBytes virtual_read,ReadUiBytes physical_read,void* context,
    const std::vector<std::uint32_t>* synthetic_indices=nullptr,bool defer_indices=false,StreamSnapshotProvider stream_snapshot=nullptr,
    ShaderCodeProvider code=nullptr,const TitleRasterState* committed_raster=nullptr);
// `committed_raster` (native_tail_raster_from_commit): the observed raster after the draw's own commit, taken instead of replaying the
// pending register runs onto `previous_raster` (only index_offset is set; the replay's one refusal, a bin-selected mode, is still checked).
// `defer_indices` leaves index_sequence empty: the copied index bytes are decoded later, off the guest's thread, by
// prepare_deferred_title_scene_indices (the decode was a quarter of the draw hook; it is a pure function of the copy). A no-op once decoded.
void prepare_deferred_title_scene_indices(TitleSceneInputs& inputs);
// native_index_memo_shared: the decode memo above is one process-wide table (sharded spin locks) instead of one per converting thread, so a
// draw that lands on another worker than last frame still finds its decode (converter-investigation-2026-10-28.md #4, the shared half).
bool& index_memo_shared_setting();
// native_index_memo_front: 1 puts a per-thread direct-mapped front (by index range) before the shared memo in the tail's in-place lookup
// (take_memoized_title_scene_indices): the same parameter check and full compare, without the bytes' hash and the shared slot's lock.
uint32_t& index_memo_front_setting();
// The vertex object's microcode as it stands now. The draw (823B4710 / 823B4308) patches it in place for the draw's vertex declaration in its
// shader binder (823C28D8 -> 823C1C98: fetch slot, format, stride, offset), after the native hook ran; read again after the guest call, it is
// the program the GPU executes for this draw rather than the previous declaration's (pad-absurd: stride 6 over a 32-byte mesh).
std::vector<uint32_t> copy_title_scene_vertex_code(uint32_t vertex_object,uint32_t variant,ReadUiBytes virtual_read,ReadUiBytes physical_read,
    void* context);
}
