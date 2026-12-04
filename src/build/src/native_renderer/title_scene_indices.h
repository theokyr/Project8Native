#pragma once
#include "title_indexed_geometry.h"
#include <array>
#include <memory>

namespace thps::native_renderer {
// native_index_heap (presenter serial-work round 2, 2026-10-31): a GPU-readable copy of a decode's triangles, written once by the thread that
// decodes them (the triangles are hot there) into a region of the presenter's translated ring buffer, so a lean draw that names its triangles
// in the decode (native_indices_by_reference) binds that copy as its index buffer and the presenter copies nothing. The block belongs to the
// decode for its whole life; when the decode goes, the block is quarantined until every pass that could have bound it has completed (the
// presenter hands the freed blocks to its newest submission at each pass start) and only then reused. A copy of a decode owns no block.
struct IndexHeapBlock {
    uint64_t offset=0;        // the copy's byte offset in the ring buffer; meaningful when bytes != 0
    uint32_t bytes=0,generation=0;
    IndexHeapBlock()=default;
    IndexHeapBlock(const IndexHeapBlock&) {}
    IndexHeapBlock& operator=(const IndexHeapBlock&) {release();return *this;}
    ~IndexHeapBlock() {release();}
    void release() noexcept;
};
// The heap (one per process; the presenter's session activates it over its ring buffer). place copies `bytes` of `data` into a new block and
// fills `block`; false (block left empty) when the heap is inactive or full.
bool index_heap_place(IndexHeapBlock& block,const void* data,size_t bytes) noexcept;
// The presenter's side. activate: the heap is `size` bytes at `mapped` (ring buffer offset `base`); returns its generation (0 when another
// session holds it). deactivate: blocks of this generation are forgotten (the session is idle). take_freed: the blocks freed since the last
// call, as an owner whose destruction returns them to the heap (hand it to the newest submission). stats: one line for the log.
uint32_t index_heap_activate(uint8_t* mapped,uint64_t base,uint64_t size) noexcept;
void index_heap_deactivate(uint32_t generation) noexcept;
std::shared_ptr<void> index_heap_take_freed();
struct IndexHeapStats {
    uint64_t placed=0,refused=0,freed=0,returned=0,live_bytes=0,top=0,size=0;
    // native_block_heap's thread caches (native_block_heap_cache): refills and flushes under the lock, and the converter-side census
    // (lean_heap_note): blocks written on the render worker while it helps the stream (walk) and on every other thread, their TSC ticks,
    // and the render worker's conversions left unplaced by native_block_heap_walk=0. Counted per thread, added at a refill or flush.
    uint64_t refills=0,flushes=0,walk_placed=0,walk_ticks=0,other_placed=0,other_ticks=0,walk_skipped=0;
};
IndexHeapStats index_heap_stats() noexcept;
IndexHeapStats lean_heap_stats() noexcept;   // native_block_heap's (draw_packet.h: LeanHeapBlock)
struct TitleSceneIndices {
    uint32_t primitive=0,element_bytes=0,endian=0,reset_register=0;
    uint32_t raster_control=0,index_offset=0,min_index=0,max_index=0;
    uint32_t restart_count=0;
    std::vector<uint8_t> source;
    std::vector<std::array<uint32_t,3>> triangles;
    // native_index_heap: the triangles' GPU copy (on the triangles' line: the converters read both together). Written before the decode is
    // published, never after.
    IndexHeapBlock heap;
    // native_index_resident_slot: the presenter's resident copy of `triangles` in the ring buffer (offset, and the resident half's drop epoch it
    // was placed under; 0 = none). Only the presenter thread reads or writes these, after the packet that names this decode reached it.
    // A copy starts without one: a copy may edit `triangles`.
    struct ResidentSlot {
        uint64_t offset=0,epoch=0;
        ResidentSlot()=default;
        ResidentSlot(const ResidentSlot&) {}
        ResidentSlot& operator=(const ResidentSlot&) {offset=epoch=0;return *this;}
    };
    mutable ResidentSlot resident;
    // The highest index the triangles name, plus one, recorded at decode (the triangles are hot there); 0 when unknown (a copy that edits
    // `triangles` resets it) or empty. checked_scene_index_triangles and the capture's trim read it instead of scanning every triangle a draw.
    uint32_t span=0;
    uint64_t fingerprint=0;
    size_t byte_size() const;
};
// CPU-owned Xenos index preparation: reset comparison precedes 24-bit offset
// and clamp. 32-bit swap modes on 16-bit elements are not hardware-qualified.
// Empty strips remain valid input snapshots, but cannot make a scene packet.
std::shared_ptr<const TitleSceneIndices> prepare_title_scene_indices(
    std::span<const uint8_t> source,uint32_t primitive,uint32_t element_bytes,
    uint32_t endian,uint32_t reset_register,uint32_t raster_control,
    uint32_t index_offset,uint32_t min_index,uint32_t max_index);
// Live adapters consume the already-prepared triangle IDs. Legacy capture
// files lack this input and retain their original BE16/0x7fff convention.
std::vector<std::array<uint32_t,3>> scene_index_triangles(
    const std::shared_ptr<const TitleSceneIndices>&,std::span<const uint8_t> legacy,
    size_t vertex_count,int32_t legacy_offset=0);
// The same checks over prepared triangles, without the copy: the live adapters' form (the input is required).
const std::vector<std::array<uint32_t,3>>& checked_scene_index_triangles(
    const TitleSceneIndices& input,std::span<const uint8_t> legacy,size_t vertex_count);
}
