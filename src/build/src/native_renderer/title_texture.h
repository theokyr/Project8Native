#pragma once
#include <atomic>
#include "title_ui_geometry.h"
#include <list>
#include <mutex>
#include <unordered_map>
namespace thps::native_renderer {
// Normalized 2D/cube storage. Coordinates and pitch are in format blocks.
struct TitleTextureLayout {
    struct MipLevel {
        uint32_t width=0,height=0,pitch_blocks=0,offset_x=0,offset_y=0;
        uint64_t source_offset=0,source_bytes=0;
    };
    TexturePacket texture;
    uint32_t address=0,mip_address=0,pitch_blocks=0,block_width=0,block_bytes=0;
    uint32_t offset_x=0,offset_y=0,endian=0;
    bool tiled=false,bgra=false,opaque_alpha=false;
    uint64_t source_bytes=0,face_stride_bytes=0;
    uint64_t mip_source_bytes=0;
    std::vector<MipLevel> mips;
};
TitleTextureLayout decode_title_texture(const std::array<uint32_t,6>& fetch);
// The matched SDK applies its hot-reload GPU anisotropy override after the
// fetch descriptor for eligible mipmapped samplers. Call only for shader pairs
// whose texture instructions use the fetch-constant filter controls.
void apply_title_texture_anisotropy_override(TexturePacket&,const std::array<uint32_t,6>& fetch,
    int32_t anisotropic_override);
TexturePacket convert_title_texture(const TitleTextureLayout&,std::span<const uint8_t> source,
    std::span<const uint8_t> mip_source={});
TexturePacket copy_title_texture(const std::array<uint32_t,6>& fetch,ReadUiBytes physical_read,void* context);
struct TitleTextureSnapshot {
    std::array<uint32_t,6> fetch;
    TitleTextureLayout layout;
    std::vector<uint8_t> source,mip_source;
    TexturePacket texture;
    uint64_t fingerprint=0;
    // The sources' hashes by title_texture_source_hash(), taken when the entry was made; `hashed` false when no hash function was set then.
    uint64_t source_hash=0,mip_source_hash=0;
    bool hashed=false;
    // native_texture_watch: the watch stamp the sources were last known unchanged under (title_texture_source_watch); 0 when not watched.
    // Copyable (the tests copy snapshots): a copy holds the same sources, so it starts from the same stamp.
    struct WatchStamp {
        std::atomic<uint64_t> value{0};
        WatchStamp()=default;
        WatchStamp(const WatchStamp& other):value(other.value.load(std::memory_order_relaxed)) {}
        WatchStamp& operator=(const WatchStamp& other) {value.store(other.value.load(std::memory_order_relaxed),std::memory_order_relaxed);return *this;}
        uint64_t load(std::memory_order order) const {return value.load(order);}
        void store(uint64_t stamp,std::memory_order order) {value.store(stamp,order);}
    };
    mutable WatchStamp watch_stamp;
    // native_engine_mesh_carry & 4 (native_scene_draw): the frame epoch a carried hit last proved this snapshot under the kept map's rule
    // and touched its recency; later carried hits of the frame take it without the proof (the frame texture table's once-a-frame answer).
    mutable WatchStamp carry_checked;
    // native_engine_mesh_carry & 4, section 32: the kept map's state for this snapshot, mirrored on it so a carried hit proves the kept
    // rule without the kept shard's lock. kept_prepared: the verification epoch of the kept entry that names this snapshot (0: no kept entry
    // names it), written under that shard's lock wherever the entry is set, replaced or erased; kept_used: the frame epoch a carried hit last
    // used it in (the kept entry's `used`, which Take expires by, is the larger of the two).
    mutable WatchStamp kept_prepared,kept_used;
    // TitleTextureCache::mark_used (section 32): the cache's recency as a stamp. recency_marked is stored without the cache's lock (relaxed);
    // recency_placed is the cache's placement count when it last put the entry at the most recent end (under its mutex). An eviction that
    // reaches an entry marked after its placement moves it to the most recent end instead of evicting it.
    mutable WatchStamp recency_marked;
    mutable uint64_t recency_placed=0;
    // native_texture_source_free: what the cache charges for the entry (0: byte_size()). Mode 1 keeps no source copy, so it charges the
    // normalized texels alone; mode 2 keeps the copy (to verify against) uncharged, so its eviction follows mode 1's.
    size_t charged=0;
    size_t byte_size() const {return source.size()+mip_source.size()+texture.bytes().size();}
    size_t charged_size() const {return charged?charged:byte_size();}
    // The guest source's size (source.size() when the copy is kept): the layout's, which every entry prepare() makes was read with.
    uint64_t source_size() const {return layout.source_bytes+layout.mip_source_bytes;}
};
// The hash TitleTextureCache::prepare checks a candidate's sources with, when guest memory can be viewed in place: the guest's bytes are hashed
// once and compared with each candidate's stored hash, instead of compared byte for byte with each stored copy (that read the cold copy as well,
// twice the memory traffic: 17% of the conversion pool's CPU on the Deck, dk174-cpu). Unset (the tests, tools), every check compares the bytes.
using TextureSourceHash=uint64_t(*)(const uint8_t* bytes,size_t size);
inline std::atomic<TextureSourceHash>& title_texture_source_hash() {static std::atomic<TextureSourceHash> hash{nullptr};return hash;}
// native_texture_watch: write notifications over a texture's physical source, so an unchanged texture is found without reading it. `arm` watches
// the range and returns the stamp it is watched under (0: cannot be watched); `unwritten` answers whether no byte of the range has been written
// since that stamp. Armed before the sources are hashed, so a write after the hash is always seen and one before it is in the hash.
struct TextureSourceWatch {
    uint64_t (*arm)(uint32_t address,uint32_t bytes)=nullptr;
    bool (*unwritten)(uint32_t address,uint32_t bytes,uint64_t stamp)=nullptr;
};
inline std::atomic<const TextureSourceWatch*>& title_texture_source_watch() {static std::atomic<const TextureSourceWatch*> watch{nullptr};return watch;}
// Consumers retain immutable versions. Every lookup reads and compares all
// source bytes, including padding. No address/generation guess. Live snapshots
// remain charged even when superseded; only unreferenced entries can be evicted.
// Temporary read/conversion buffers have the decoder's 64MiB bound.
// prepare() may be called from several threads (the conversion pool prepares a
// frame's distinct textures in parallel): the entry list, its index and the
// counters change under a mutex, and the slow work (comparing guest memory with
// an entry, reading and converting a new texture) runs outside it, on entries
// the caller holds a reference to, which the eviction (unreferenced entries only)
// cannot take.
class TitleTextureCache {
public:
    explicit TitleTextureCache(size_t budget=128*1024*1024,size_t entries=8192);
    // `view`, when given, maps guest bytes in place (null when it cannot): a lookup then compares a cached entry with guest memory directly instead of
    // copying it through `read` first. The copy was half of every hit's cost (8% of the conversion pool's CPU on the centre roam, ctr-prof2).
    using ViewBytes=const uint8_t* (*)(void*,uint32_t,size_t);
    std::shared_ptr<const TitleTextureSnapshot> prepare(const std::array<uint32_t,6>&,
        ReadUiBytes,void*,ViewBytes view=nullptr);
    size_t bytes() const {return bytes_;}
    // native_engine_mesh_carry & 4: the recency a hit gives an entry (most recently used, in the list and in its descriptor's vector) without
    // the lookup, for a snapshot a caller proved unchanged by other means (the kept map's rule). False when the entry is not cached.
    bool touch(const std::array<uint32_t,6>& fetch,const TitleTextureSnapshot* snapshot);
    // native_engine_mesh_carry & 4 (scoping note section 32): touch() without the lock - a relaxed store of the cache's placement count into
    // the entry. The eviction reads it: an unreferenced entry marked since it was last placed goes to the most recent end (as touch() would
    // have put it) and is passed over, so a marked entry outlives every entry that was neither used nor marked since its own placement.
    void mark_used(const TitleTextureSnapshot& snapshot) const {
        snapshot.recency_marked.store(placements_seen_.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);
    }
    // native_engine_mesh_carry & 4 (section 32): prepare()'s watch hit for `snapshot`, without the lookup's candidate copies. True when
    // prepare(fetch,...,view) would answer `snapshot` from its watch loop at this instant (it is the newest of the descriptor's entries whose
    // sizes match and whose sources are unwritten since its stamp; mode 0 / 1 only) - with that hit's effects (the recency, the counters).
    // False changes nothing: the caller takes prepare().
    bool rehit(const std::array<uint32_t,6>& fetch,const TitleTextureSnapshot* snapshot,bool view);
    uint64_t marked_promotions() const {return marked_promotions_.load(std::memory_order_relaxed);}
    // native_texture_preconvert: whether this thread's last prepare() converted (a miss) rather than found an entry.
    static inline thread_local bool last_prepare_missed=false;
    uint64_t hits() const {return hits_;}
    uint64_t misses() const {return misses_;}
    // native_texture_source_free (losing-frames-2026-10-30.md section 8), set once before the first prepare(); 0 = today's entries.
    //  1: an entry keeps no copy of its guest source. Hits are found as today's live path finds them (the watch, or the XXH3 of the guest
    //     bytes against the entry's stored hash); only the byte-compare fallback (no hash or no in-place view) needs the copy, and a
    //     source-free entry is then skipped (the lookup converts afresh). The cache charges the normalized texels alone, so the same budget
    //     keeps about twice the converted textures: a texture that comes back after the cache would have evicted it is a hit, not a second
    //     conversion. A miss whose source can be watched converts straight from guest memory (no copy) and keeps the result only when no
    //     byte of the source was written between the watch's arm and the end of the conversion; otherwise it converts from a copy.
    //  2: as 1 (the same charge, so the same evictions), and each entry keeps its source copy uncharged: every hit compares the guest bytes
    //     with it (1 in 256 also re-converts and compares the texels), and every miss converts in place as well and compares; a difference is
    //     counted, the first 8 logged, and the candidate skipped (converted afresh, as without the cvar).
    void set_source_free(uint32_t mode) {source_free_=mode;}
    void log_source_free() {std::lock_guard lock(mutex_);source_free_log("periodic");}
private:
    uint32_t source_free_=0;
    struct SourceFreeCounters {
        uint64_t hits=0,misses=0,evicted=0,evicted_bytes=0,inplace=0,inplace_written=0,copied=0,unverifiable=0,refused=0;
        uint64_t verified=0,verify_differ=0,reconverted=0,reconvert_differ=0,inplace_checked=0,inplace_differ=0;
    } free_counters_;   // under mutex_
    void source_free_log(const char* why);   // under mutex_
    using Snapshots=std::list<std::shared_ptr<const TitleTextureSnapshot>>;
    struct FetchHash {
        size_t operator()(const std::array<uint32_t,6>& key) const {
            uint64_t hash=1469598103934665603ull;
            for(const uint32_t word:key)hash=(hash^word)*1099511628211ull;
            return size_t(hash^(hash>>32));
        }
    };
    size_t budget_,entries_,bytes_=0;   // bytes_ includes the entries being converted (reserved_)
    size_t reserved_=0;
    uint64_t hits_=0,misses_=0;
    std::mutex mutex_;
    // mark_used (section 32): placements_ counts every move of an entry to the most recent end (insert, hit, touch, promotion; under mutex_),
    // stamped into the entry's recency_placed; placements_seen_ mirrors it for the lock-free mark.
    uint64_t placements_=0;
    std::atomic<uint64_t> marked_promotions_{0};   // read by the carry's log without the lock
    std::atomic<uint64_t> placements_seen_{0};
    void placed_locked(const TitleTextureSnapshot& snapshot) {
        snapshot.recency_placed=++placements_;
        placements_seen_.store(placements_,std::memory_order_relaxed);
    }
    // The eviction's test (under mutex_): an unreferenced entry marked since its placement is moved to the most recent end (true) instead.
    bool promote_marked_locked(Snapshots::iterator at);
    // Least recently used first. A lookup used to walk this whole list twice comparing fetch descriptors (up to 8192 entries, a pointer chase each: about
    // 20% of the conversion pool's CPU, under the lock that serialises the texture phase); index_ finds a descriptor's entries directly. Each vector holds
    // the iterators of one descriptor's entries, most recently used last. List iterators survive splice, so a hit only reorders the vector.
    Snapshots cache_;
    std::unordered_map<std::array<uint32_t,6>,std::vector<Snapshots::iterator>,FetchHash> index_;
};
uint64_t title_texture_fingerprint(std::span<const uint8_t> bytes);
// Diagnostic equality to current guest memory, not the GPU staging allocation.
// The returned texture is always copied from the immutable CPU snapshot.
TexturePacket consume_title_texture(const TitleTextureSnapshot&,const std::array<uint32_t,6>&,
    ReadUiBytes,void*);
}
