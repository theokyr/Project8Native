#include "title_scene_indices.h"
#include "title_scene_fingerprint.h"
#include "renderer.h"
#include "draw_packet.h"
#include <optional>
#include <utility>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>

namespace thps::native_renderer {
std::atomic<bool>& title_scene_fingerprints() {
    static std::atomic<bool> enabled{true};
    return enabled;
}
namespace {
void require(bool valid,const char* message) {if(!valid)throw Error(ErrorCode::invalid_input,message);}
constexpr uint32_t mask=0xffffff;
}
namespace {
// native_index_heap / native_block_heap: size classes in 256-byte units (1..16 units exactly, then ~1.25x steps to 1 MB), a free list per
// class, and a bump pointer for a class whose list is empty. Freed blocks wait in `freed` until the presenter takes them (take_freed) and
// hands them to its newest submission; they come back to the free lists when that submission's owners go (its fence, or now when nothing
// runs). Two instances: the decodes' index copies, and the packets' guest blocks.
struct IndexHeap {
    std::mutex mutex;
    uint8_t* mapped=nullptr;
    uint64_t base=0,size=0,top=0;
    uint32_t generation=0,next_generation=1;
    std::vector<uint32_t> classes;   // each class's size in units, ascending
    std::vector<std::vector<uint64_t>> free;   // offsets in the heap, by class
    struct Freed {uint64_t offset;uint32_t units,generation;};
    std::vector<Freed> freed;
    IndexHeapStats stats;
    std::atomic<bool> live{false};   // a cheap test for the writers while no session holds the heap
    std::atomic<uint32_t> writers{0};   // native_block_heap: blocks being written outside the lock (deactivation waits for them)
    IndexHeap() {
        for(uint32_t u=1;u<=16;++u)classes.push_back(u);
        while(classes.back()<4096)classes.push_back(classes.back()+std::max<uint32_t>(1,classes.back()/4));
        free.resize(classes.size());
    }
    size_t class_of(uint32_t units) const {return size_t(std::lower_bound(classes.begin(),classes.end(),units)-classes.begin());}
    void release(uint64_t offset,uint32_t bytes,uint32_t gen) {
        std::lock_guard lock(mutex);
        if(gen==generation && mapped) {
            freed.push_back({offset-base,uint32_t((uint64_t(bytes)+255)/256),gen});
            ++stats.freed;
        }
    }
    // A block of `bytes`: its heap offset, or nullopt (refused). Under the lock.
    std::optional<uint64_t> allocate(size_t bytes,uint64_t& units_out) {
        const uint64_t want=(uint64_t(bytes)+255)/256;
        const size_t k=class_of(uint32_t(std::min<uint64_t>(want,UINT32_MAX)));
        if(k>=classes.size()) {++stats.refused;return std::nullopt;}
        const uint64_t units=classes[k];
        uint64_t at=0;
        if(!free[k].empty()) {at=free[k].back();free[k].pop_back();}
        else if(top+units*256<=size) {at=top;top+=units*256;stats.top=top;}
        else {++stats.refused;return std::nullopt;}
        ++stats.placed;stats.live_bytes+=units*256;
        units_out=units;
        return at;
    }
    uint32_t activate(uint8_t* m,uint64_t b,uint64_t s) {
        std::lock_guard lock(mutex);
        if(mapped || !m || s<256)return 0;
        mapped=m;base=b;size=s&~uint64_t(255);top=0;
        generation=next_generation++;
        for(auto& list:free)list.clear();
        freed.clear();
        stats=IndexHeapStats{};stats.size=size;
        live.store(true,std::memory_order_relaxed);
        return generation;
    }
    void deactivate(uint32_t gen) {
        {
            std::lock_guard lock(mutex);
            if(!gen || generation!=gen)return;
            live.store(false,std::memory_order_relaxed);
            mapped=nullptr;generation=0;
            for(auto& list:free)list.clear();
            freed.clear();
        }
        while(writers.load(std::memory_order_acquire)!=0)__builtin_ia32_pause();   // a writer that took a block before the lock: its bytes land first
    }
    std::shared_ptr<void> take_freed() {
        std::vector<Freed> taken;
        {
            std::lock_guard lock(mutex);
            if(freed.empty())return nullptr;
            taken.swap(freed);
        }
        auto* owned=new std::vector<Freed>(std::move(taken));
        return std::shared_ptr<void>(owned,[this](void* pointer) {
            auto* blocks=static_cast<std::vector<Freed>*>(pointer);
            {
                std::lock_guard lock(mutex);
                for(const auto& f:*blocks) {
                    if(f.generation!=generation)continue;   // a session that has gone: its heap was forgotten
                    free[class_of(f.units)].push_back(f.offset);
                    ++stats.returned;stats.live_bytes-=uint64_t(f.units)*256;
                }
            }
            delete blocks;
        });
    }
    IndexHeapStats snapshot() {
        std::lock_guard lock(mutex);
        return stats;
    }
};
IndexHeap& index_heap() {static auto* heap=new IndexHeap();return *heap;}   // never destroyed: decodes may outlive every session
IndexHeap& block_heap() {static auto* heap=new IndexHeap();return *heap;}   // never destroyed: packets may outlive every session
}
void IndexHeapBlock::release() noexcept {
    if(!bytes)return;
    index_heap().release(offset,bytes,generation);
    bytes=0;offset=0;generation=0;
}
bool index_heap_place(IndexHeapBlock& block,const void* data,size_t bytes) noexcept {
    auto& heap=index_heap();
    if(!bytes || !heap.live.load(std::memory_order_relaxed))return false;
    std::lock_guard lock(heap.mutex);
    if(!heap.mapped)return false;
    uint64_t units=0;
    const auto at=heap.allocate(bytes,units);
    if(!at)return false;
    // Written under the lock: the session's deactivation takes it before its buffer goes. A decode is ~1-2 KB and made once.
    std::memcpy(heap.mapped+*at,data,bytes);
    __builtin_ia32_sfence();   // write-combined stores drained before the decode is published
    block.offset=heap.base+*at;block.bytes=uint32_t(units*256);block.generation=heap.generation;
    return true;
}
uint32_t index_heap_activate(uint8_t* mapped,uint64_t base,uint64_t size) noexcept {return index_heap().activate(mapped,base,size);}
void index_heap_deactivate(uint32_t generation) noexcept {index_heap().deactivate(generation);}
std::shared_ptr<void> index_heap_take_freed() {return index_heap().take_freed();}
IndexHeapStats index_heap_stats() noexcept {return index_heap().snapshot();}
// native_block_heap: the same heap for the packets' guest blocks. The bytes are written outside the lock (a packet's are ~2-4 KB and made
// every frame, by four converting threads and the render worker).
//
// Converter-side cost round (2026-11-01, round 4): with native_block_heap_cache (the default) a thread takes its blocks from a cache of its
// own, carved from the heap kRefill at a time under the lock, and gives freed blocks back kFlush at a time; so there is no lock and no shared
// line written a draw (dv456 took the heap mutex twice a conversion - the release, then the allocation - and a writers count every thread
// wrote). The reuse rule is unchanged: a freed block reaches the heap's `freed` list (later than before, never earlier), the presenter's
// pass start hands that list to its newest submission, and only that submission's completion returns it to the free lists the caches refill
// from. A cache's blocks are its generation's: a new session's heap starts every cache over, and the blocks of the old one are forgotten.
// Teardown: each cache has a `writing` flag of its own; a writer sets it and then reads the heap's live generation, and the deactivation
// clears the generation and then waits for every flag (both sequentially consistent: one of the two sees the other).
namespace {
constexpr size_t kRefill=32,kFlush=64;
struct alignas(64) BlockCache {
    std::atomic<uint32_t> writing{0};
    uint32_t generation=0;
    uint8_t* mapped=nullptr;
    uint64_t base=0;
    std::vector<std::vector<uint64_t>> free;   // heap offsets by class: this thread's, never handed out to another
    std::vector<IndexHeap::Freed> freed;       // released here, not yet in the heap's `freed`
    uint64_t placed=0,refused=0,freed_count=0,walk_placed=0,walk_ticks=0,other_placed=0,other_ticks=0,walk_skipped=0;
};
struct BlockThreads {
    std::atomic<uint32_t> live_generation{0};   // the heap's generation while active, else 0 (the writers' test)
    std::vector<BlockCache*> caches;            // under block_heap().mutex
    std::atomic<bool> cached{true},walk{true};  // set at activation (no block of the new generation exists yet)
};
BlockThreads& block_threads() {static auto* threads=new BlockThreads();return *threads;}
// Under the heap lock: the cache's freed blocks and counts into the heap.
void flush_locked(IndexHeap& heap,BlockCache& c) {
    for(const auto& f:c.freed)
        if(f.generation==heap.generation && heap.mapped) {heap.freed.push_back(f);++heap.stats.freed;}
    c.freed.clear();
    auto& st=heap.stats;
    st.placed+=std::exchange(c.placed,0);st.refused+=std::exchange(c.refused,0);
    st.walk_placed+=std::exchange(c.walk_placed,0);st.walk_ticks+=std::exchange(c.walk_ticks,0);
    st.other_placed+=std::exchange(c.other_placed,0);st.other_ticks+=std::exchange(c.other_ticks,0);
    st.walk_skipped+=std::exchange(c.walk_skipped,0);
}
// The thread's cache: a plain pointer (readable to the thread's very end) and a holder whose destructor gives the cache's freed blocks to
// the heap and unregisters it. After that the thread uses the locked path.
thread_local BlockCache* t_block_cache=nullptr;
thread_local bool t_block_cache_gone=false;
struct BlockCacheHolder {
    ~BlockCacheHolder() {
        BlockCache* c=t_block_cache;
        t_block_cache=nullptr;t_block_cache_gone=true;
        if(!c)return;
        auto& heap=block_heap();
        auto& threads=block_threads();
        {
            std::lock_guard lock(heap.mutex);
            flush_locked(heap,*c);
            if(heap.mapped && c->generation==heap.generation)   // its unused blocks back to the heap's free lists
                for(size_t k=0;k<c->free.size();++k)
                    for(uint64_t at:c->free[k]) {heap.free[k].push_back(at);heap.stats.live_bytes-=uint64_t(heap.classes[k])*256;}
            std::erase(threads.caches,c);
        }
        delete c;
    }
};
thread_local BlockCacheHolder t_block_cache_holder;
BlockCache* my_block_cache() {
    if(t_block_cache || t_block_cache_gone)return t_block_cache;
    auto* c=new BlockCache();
    auto& heap=block_heap();
    c->free.resize(heap.classes.size());
    {
        std::lock_guard lock(heap.mutex);
        block_threads().caches.push_back(c);
    }
    (void)&t_block_cache_holder;   // odr-use: its destructor runs at this thread's exit
    t_block_cache=c;
    return c;
}
// The cache on generation `gen`: if it is behind, it starts over (its blocks and frees of an earlier heap are forgotten) and takes the heap's
// mapping under the lock. False: the heap is not that generation's any more.
bool sync_cache(BlockCache& c,uint32_t gen) {
    if(c.generation==gen && c.mapped)return true;
    for(auto& list:c.free)list.clear();
    c.freed.clear();
    auto& heap=block_heap();
    std::lock_guard lock(heap.mutex);
    if(!heap.mapped || heap.generation!=gen) {c.generation=0;c.mapped=nullptr;c.base=0;return false;}
    c.generation=gen;c.mapped=heap.mapped;c.base=heap.base;
    return true;
}
// Under no lock: kRefill blocks of class k from the heap's free list, then its bump pointer. False: the heap is full (or gone).
bool refill(BlockCache& c,size_t k) {
    auto& heap=block_heap();
    std::lock_guard lock(heap.mutex);
    if(!heap.mapped || heap.generation!=c.generation)return false;
    flush_locked(heap,c);
    ++heap.stats.refills;
    const uint64_t units=heap.classes[k];
    auto& from=heap.free[k];
    auto& to=c.free[k];
    while(to.size()<kRefill && !from.empty()) {to.push_back(from.back());from.pop_back();}
    while(to.size()<kRefill && heap.top+units*256<=heap.size) {to.push_back(heap.top);heap.top+=units*256;}
    heap.stats.top=heap.top;
    heap.stats.live_bytes+=uint64_t(to.size())*units*256;   // live counts the caches' blocks from here
    if(to.empty()) {++heap.stats.refused;return false;}
    return true;
}
}
LeanHeapSettings& lean_heap_settings() {
    static LeanHeapSettings settings;
    return settings;
}
void LeanHeapBlock::release() noexcept {
    if(!bytes)return;
    auto& threads=block_threads();
    BlockCache* c=threads.cached.load(std::memory_order_relaxed)?my_block_cache():nullptr;
    if(!c)block_heap().release(offset,bytes,generation);
    else if(generation==threads.live_generation.load(std::memory_order_relaxed) && sync_cache(*c,generation)) {
        c->freed.push_back({offset-c->base,uint32_t((uint64_t(bytes)+255)/256),generation});
        if(c->freed.size()>=kFlush) {
            auto& heap=block_heap();
            std::lock_guard lock(heap.mutex);
            flush_locked(heap,*c);
            ++heap.stats.flushes;
        }
    }   // else: a block of a heap that has gone (forgotten with it)
    bytes=0;offset=0;generation=0;parts_changed=true;
}
bool lean_heap_live() noexcept {return block_threads().live_generation.load(std::memory_order_relaxed)!=0;}
uint32_t lean_heap_generation() noexcept {return block_threads().live_generation.load(std::memory_order_relaxed);}
uint8_t* lean_heap_begin(LeanHeapBlock& block,size_t bytes) noexcept {
    auto& heap=block_heap();
    auto& threads=block_threads();
    block.release();
    const uint32_t gen=threads.live_generation.load(std::memory_order_relaxed);
    if(!bytes || !gen)return nullptr;
    BlockCache* c=threads.cached.load(std::memory_order_relaxed)?my_block_cache():nullptr;
    if(!c) {
        // native_block_heap_cache=0 (dv456's path): the allocation under the heap lock, a shared writers count.
        std::lock_guard lock(heap.mutex);
        if(!heap.mapped)return nullptr;
        uint64_t units=0;
        const auto at=heap.allocate(bytes,units);
        if(!at)return nullptr;
        heap.writers.fetch_add(1,std::memory_order_relaxed);   // under the lock: a deactivation after it waits for this writer
        block.offset=heap.base+*at;block.bytes=uint32_t(units*256);block.generation=heap.generation;
        return heap.mapped+*at;
    }
    if(!sync_cache(*c,gen))return nullptr;
    const uint64_t want=(uint64_t(bytes)+255)/256;
    const size_t k=heap.class_of(uint32_t(std::min<uint64_t>(want,UINT32_MAX)));
    if(k>=heap.classes.size()) {++c->refused;return nullptr;}
    if(c->free[k].empty() && !refill(*c,k))return nullptr;
    // The flag, then the generation (seq_cst both, as the deactivation's store then loads): either this sees the heap gone, or the
    // deactivation sees the flag and waits for lean_heap_end.
    c->writing.store(1,std::memory_order_seq_cst);
    if(threads.live_generation.load(std::memory_order_seq_cst)!=gen) {
        c->writing.store(0,std::memory_order_release);
        return nullptr;
    }
    const uint64_t at=c->free[k].back();
    c->free[k].pop_back();
    ++c->placed;
    block.offset=c->base+at;block.bytes=uint32_t(heap.classes[k]*256);block.generation=gen;
    return c->mapped+at;
}
void lean_heap_end() noexcept {
    __builtin_ia32_sfence();   // write-combined stores drained before the packet is published
    BlockCache* c=block_threads().cached.load(std::memory_order_relaxed)?t_block_cache:nullptr;
    if(c)c->writing.store(0,std::memory_order_release);
    else block_heap().writers.fetch_sub(1,std::memory_order_release);
}
void lean_heap_note(bool walk,uint64_t ticks,bool skipped) noexcept {
    BlockCache* c=block_threads().cached.load(std::memory_order_relaxed)?my_block_cache():nullptr;
    if(!c)return;
    if(skipped)++c->walk_skipped;
    else if(walk) {++c->walk_placed;c->walk_ticks+=ticks;}
    else {++c->other_placed;c->other_ticks+=ticks;}
}
uint32_t lean_heap_activate(uint8_t* mapped,uint64_t base,uint64_t size) noexcept {
    auto& threads=block_threads();
    const auto& settings=lean_heap_settings();
    {
        std::lock_guard lock(block_heap().mutex);
        threads.cached.store(settings.cached,std::memory_order_relaxed);threads.walk.store(settings.walk,std::memory_order_relaxed);
    }
    const uint32_t gen=block_heap().activate(mapped,base,size);
    if(gen)threads.live_generation.store(gen,std::memory_order_seq_cst);
    return gen;
}
void lean_heap_deactivate(uint32_t generation) noexcept {
    auto& heap=block_heap();
    auto& threads=block_threads();
    {
        std::lock_guard lock(heap.mutex);
        if(!generation || heap.generation!=generation)return;
        threads.live_generation.store(0,std::memory_order_seq_cst);
        // A cache writer that saw the generation before this store: its flag is up (it cannot take this lock while it is).
        for(BlockCache* c:threads.caches)
            while(c->writing.load(std::memory_order_seq_cst)!=0)__builtin_ia32_pause();
    }
    heap.deactivate(generation);   // and the locked path's writers count
}
std::shared_ptr<void> lean_heap_take_freed() {
    auto& heap=block_heap();
    if(block_threads().cached.load(std::memory_order_relaxed))
        if(BlockCache* c=t_block_cache; c && !c->freed.empty()) {   // the presenter's own frees go with this pass's
            std::lock_guard lock(heap.mutex);
            flush_locked(heap,*c);
        }
    return heap.take_freed();
}
bool lean_heap_walk() noexcept {return block_threads().walk.load(std::memory_order_relaxed);}
IndexHeapStats lean_heap_stats() noexcept {return block_heap().snapshot();}
size_t TitleSceneIndices::byte_size() const {
    return sizeof(*this)+source.size()+triangles.size()*sizeof(triangles[0]);
}
std::shared_ptr<const TitleSceneIndices> prepare_title_scene_indices(
    std::span<const uint8_t> source,uint32_t primitive,uint32_t element_bytes,
    uint32_t endian,uint32_t reset_register,uint32_t raster_control,
    uint32_t index_offset,uint32_t min_index,uint32_t max_index) {
    require((element_bytes==2 || element_bytes==4) && endian<4 && !source.empty() &&
        source.size()%element_bytes==0 && source.size()/element_bytes<=65536,"Scene index source bounds");
    if(element_bytes==2 && endian>=2)
        throw Error(ErrorCode::unsupported,"Scene 32-bit swap mode on 16-bit indices is unqualified");
    require(primitive==4 || primitive==6 || primitive==13,"Scene index primitive");
    const size_t count=source.size()/element_bytes;
    require((primitive!=4 || count%3==0) && (primitive!=13 || count%4==0),"Scene incomplete indexed primitive");
    min_index&=mask;max_index&=mask;require(min_index<=max_index,"Scene index clamp bounds");
    auto result=std::make_shared<TitleSceneIndices>();
    result->primitive=primitive;result->element_bytes=element_bytes;result->endian=endian;
    result->reset_register=reset_register;result->raster_control=raster_control;
    result->index_offset=index_offset;result->min_index=min_index;result->max_index=max_index;
    result->source.assign(source.begin(),source.end());
    const auto values=decode_title_index_values(source,0,uint32_t(count),element_bytes,endian);
    const uint32_t restart=reset_register&mask;
    const bool reset=primitive==6 && (raster_control&(1u<<21)) && (element_bytes==4 || restart<=65535);
    // At most one triangle per list triple, two per quad, one per strip index: reserved, so the push below never regrows (it did, a draw at a time,
    // on the guest's own thread).
    result->triangles.reserve(primitive==4?count/3:primitive==13?count/2:count);
    const auto remap=[&](uint32_t value){return std::clamp((value+index_offset)&mask,min_index,max_index);};
    uint32_t highest=0;
    const auto triangle=[&](uint32_t a,uint32_t b,uint32_t c) {
        a=remap(a);b=remap(b);c=remap(c);
        if(a!=b && a!=c && b!=c) {
            result->triangles.push_back({a,b,c});
            highest=std::max({highest,a,b,c});
        }
    };
    if(primitive==4)for(size_t i=0;i<count;i+=3)triangle(values[i],values[i+1],values[i+2]);
    else if(primitive==13)for(size_t i=0;i<count;i+=4) {
        triangle(values[i],values[i+1],values[i+3]);triangle(values[i+3],values[i+1],values[i+2]);
    } else {
        uint32_t a=0,b=0,n=0;
        for(uint32_t value:values) {
            if(reset && (value&mask)==restart){n=0;++result->restart_count;continue;}
            if(n>=2)triangle(n&1?b:a,n&1?a:b,value);
            a=b;b=value;++n;
        }
    }
    result->span=result->triangles.empty()?0u:highest+1u;
    // native_index_heap: the GPU copy, while the triangles are hot (nothing when no session holds the heap).
    if(!result->triangles.empty())index_heap_place(result->heap,result->triangles.data(),result->triangles.size()*sizeof(result->triangles[0]));
    if(title_scene_fingerprints().load(std::memory_order_relaxed)) {   // see title_scene_fingerprint.h: only the archive verifier reads it
        uint64_t hash=1469598103934665603ull;
        for(const auto& triangle:result->triangles)for(auto value:triangle)
            for(unsigned byte=0;byte<4;++byte){hash=(hash^uint8_t(value))*1099511628211ull;value>>=8;}
        result->fingerprint=hash;
    }
    return result;
}
std::vector<std::array<uint32_t,3>> scene_index_triangles(
    const std::shared_ptr<const TitleSceneIndices>& input,std::span<const uint8_t> legacy,
    size_t vertex_count,int32_t legacy_offset) {
    require(vertex_count && vertex_count<=UINT32_MAX,"Scene index vertex count");
    if(input) return checked_scene_index_triangles(*input,legacy,vertex_count);
    require(!legacy.empty() && legacy.size()%2==0,"Legacy scene index source bounds");
    std::vector<std::array<uint32_t,3>> result;uint32_t a=0,b=0,n=0;
    for(size_t i=0;i<legacy.size();i+=2) {
        uint32_t value=uint32_t(legacy[i])<<8|legacy[i+1];
        if(value==0x7fff){n=0;continue;}
        const int64_t adjusted=int64_t(value)+legacy_offset;
        require(adjusted>=0 && uint64_t(adjusted)<vertex_count,"Legacy scene index range");value=uint32_t(adjusted);
        if(n>=2) {
            const std::array<uint32_t,3> triangle{n&1?b:a,n&1?a:b,value};
            if(a!=b && a!=value && b!=value)result.push_back(triangle);
        }
        a=b;b=value;++n;
    }
    return result;
}
const std::vector<std::array<uint32_t,3>>& checked_scene_index_triangles(
    const TitleSceneIndices& input,std::span<const uint8_t> legacy,size_t vertex_count) {
    require(vertex_count && vertex_count<=UINT32_MAX,"Scene index vertex count");
    require(input.source.size()==legacy.size() && std::equal(legacy.begin(),legacy.end(),input.source.begin()),
        "Scene adapter index source differs from CPU snapshot");
    // A triangle naming a vertex the capture does not hold is a refusal, not a dropped
    // triangle, and the test states why: "vertex range must be checked". Reading a vertex
    // the stream does not hold is out of bounds, and the adapter must not paper over one.
    // The numbers the message carries are what say which side is wrong - the guest's own
    // clamp, its index offset, and how many elements it submitted.
    // The span the indices name, which is how the capture's extent is compared against what
    // the draw reads. It is the same number the position-stride widener logs, so a run's two
    // records of one draw can be matched instead of argued about.
    // One pass finds the highest index. The message below used to be built for every index of every triangle (strings, to_string, operator+) whether or
    // not the check held: 44% of the conversion pool's CPU in a level. It is built now only when the check fails, with the same text for the first
    // offending index.
    uint32_t span=input.span;
    if(!span)for(const auto& triangle:input.triangles)for(auto index:triangle)span=std::max(span,index+1);
    if(span>vertex_count) {
        for(const auto& triangle:input.triangles)for(auto index:triangle)
            if(index>=vertex_count)
                require(false,("Scene CPU triangle exceeds vertex stream: index="+
                    std::to_string(index)+" vertices="+std::to_string(vertex_count)+
                    " span="+std::to_string(span)+
                    " clamp=["+std::to_string(input.min_index)+","+std::to_string(input.max_index)+
                    "] offset="+std::to_string(input.index_offset)+
                    " elements="+std::to_string(input.element_bytes?input.source.size()/input.element_bytes:0)
                    ).c_str());
    }
    return input.triangles;
}
}
