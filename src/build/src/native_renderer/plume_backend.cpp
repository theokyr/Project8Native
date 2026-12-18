#if defined(__linux__)
#include <X11/Xutil.h>
#elif defined(_WIN32)
#include <pthread.h>  // Windows port: thread names through compat/windows-posix (glibc's headers bring these in implicitly)
#endif
#include "plume_backend.h"
#include "scene_translated_capture.h"
#include "title_scene_indices.h"
#include "ground_material_capture.h"
#include "scene_shadow_layered_capture.h"
#include "scene_constants_binding.h"
#include <cmath>
#include "title_graph_completion.h"
#include "execution_ledger.h"
#include "pipeline_cache_key.h"
#include <plume_vulkan.h>
#include "ui_dd_abi.h"
#include "ui_dual_abi.h"
#include "msaa_attachments.h"
#include "attachment_shaders.h"
#include "spirv_image_binding.h"
#include "title_texture.h"   // title_texture_source_hash (native_texture_dormant mode 2)
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#if defined(__APPLE__)
#include <dlfcn.h>
#include <mach-o/dyld.h>
#endif
#include <condition_variable>
#include <functional>
#include <atomic>
#include <algorithm>
#include <bit>
#include <thread>
#include <sys/resource.h>   // native_pipeline_prewarm: the prewarm thread at nice 19
#include <sys/syscall.h>
#include <unistd.h>
#include <chrono>
#include "../host_arch_compat.h"
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <unordered_map>
#include <set>
#include <map>
#include <deque>
namespace thps::native_renderer {
DescriptorTrace& descriptor_trace() {static DescriptorTrace trace;return trace;}
bool& descriptor_trace_setting() {static bool on=false;return on;}
bool& corun_zero_draws_setting() {static bool on=false;return on;}
uint32_t& present_mode_setting() {static uint32_t mode=0;return mode;}
PresentationLineSink& presentation_line_sink() {static PresentationLineSink sink=nullptr;return sink;}
namespace {
// native_descriptor_trace: one part's time, minor faults (only while the trace is on: a getrusage per call) and call count.
struct DsScope {
    DescriptorTrace::Part part;
    std::chrono::steady_clock::time_point t0;
    long f0=0;
    bool on;
    static long faults() {struct rusage u{};getrusage(RUSAGE_THREAD,&u);return u.ru_minflt;}
    explicit DsScope(DescriptorTrace::Part p):part(p),on(descriptor_trace_setting()) {
        if(!on)return;
        f0=faults();t0=std::chrono::steady_clock::now();
    }
    ~DsScope() {
        if(!on)return;
        auto& t=descriptor_trace();
        t.ns[part].fetch_add(uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-t0).count()),std::memory_order_relaxed);
        t.faults[part].fetch_add(uint64_t(std::max(0L,faults()-f0)),std::memory_order_relaxed);
        t.calls[part].fetch_add(1,std::memory_order_relaxed);
    }
};
}  // namespace
}  // namespace thps::native_renderer
namespace thps::native_renderer {
namespace {
using namespace plume;
// Every scene and cascade depth attachment, its pipelines and views share one format (depth_unorm24(), set at session creation).
RenderFormat scene_depth_format() {
    return depth_unorm24().load(std::memory_order_relaxed) ? RenderFormat::D24_UNORM_S8_UINT : RenderFormat::D32_FLOAT_S8_UINT;
}
// A submit that never returns does not reach the fence wait below, so a hung GPU used to look like a presenter thread that stopped logging with the process
// alive and nothing in the log to say why (an Xid 109 CTX SWITCH TIMEOUT: `thps-present` spun inside vkQueueSubmit for minutes). The
// watch records when a pass starts submitting and a detached thread names it if the submit or its fence has not returned after eight seconds.
struct GpuSubmitWatch {
    std::atomic<std::uint64_t> started_ns{0};
    std::atomic<std::uint32_t> packets{0}, width{0}, height{0}, lines{0};
    std::atomic<std::uint64_t> logged_started{0};
    std::atomic<bool> watching{false};
    static std::uint64_t Now() {
        return std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    }
    void Begin(std::size_t packet_count, std::uint32_t w, std::uint32_t h) {
        packets.store(std::uint32_t(packet_count), std::memory_order_relaxed);
        width.store(w, std::memory_order_relaxed);
        height.store(h, std::memory_order_relaxed);
        started_ns.store(Now(), std::memory_order_release);
        if (watching.exchange(true, std::memory_order_acq_rel)) return;
        // Detached on purpose: the thread that would join it is the one that is stuck.
        std::thread([this] {
            for (;;) {
                std::this_thread::sleep_for(std::chrono::seconds(2));
                const std::uint64_t started = started_ns.load(std::memory_order_acquire);
                if (started == 0) continue;
                const std::uint64_t elapsed_ns = Now() - started;
                if (elapsed_ns < 8'000'000'000ull) continue;
                // One line per stuck submit, and a hard cap: a device that is gone would otherwise be named once a second for the rest of the run.
                if (logged_started.load(std::memory_order_relaxed) == started) continue;
                logged_started.store(started, std::memory_order_relaxed);
                if (lines.fetch_add(1, std::memory_order_relaxed) >= 8u) continue;
                // stderr, like the terminal-timeout line below: this translation unit is the backend and has no logging dependency, and the runner keeps
                // stderr in stdio.log beside run.log.
                std::fprintf(stderr, "native renderer: GPU submit/fence has not returned for %.1f s (%u packets, %ux%u) - the device is likely lost; a "
                                     "blocked vkQueueSubmit never reaches the fence timeout\n",
                             double(elapsed_ns) / 1e9, packets.load(std::memory_order_relaxed), width.load(std::memory_order_relaxed),
                             height.load(std::memory_order_relaxed));
                std::fflush(stderr);
            }
        }).detach();
    }
    void End() { started_ns.store(0, std::memory_order_release); }
};
GpuSubmitWatch& SubmitWatch() {
    static GpuSubmitWatch watch;
    return watch;
}
struct MaterialPush {
    std::array<uint32_t,4> c0,c1,c3,c4,c142;
    uint32_t alpha_enabled=0,alpha_compare=0,alpha_reference=0;
};
// Set the first time Vulkan reports VK_ERROR_DEVICE_LOST. Nothing clears it: the GPU does not come back inside a run, and rebuilding the session only
// turned one loss into a refusal on every present for the rest of the run (`session recovered`, then `queue submit` forever).
std::atomic<bool> g_device_lost{false};
// native_clothing_draw_log (request_clothing_draw_log): one line per skater-clothing receiver draw (pixel program 737360ED) as recorded.
std::atomic<bool> g_clothing_draw_log{false};
std::atomic<uint64_t> g_composing_present{0};
std::mutex g_clothing_dump_mutex;
std::string g_clothing_dump_dir;          // native_clothing_vertex_dump: where a burst's clothing draws' vertex bytes go (empty: none)
std::atomic<bool> g_clothing_dump_window{false};   // set by the presenter while a report-pack burst is being taken
uint64_t fnv_bytes(const void* data,size_t bytes,uint64_t h=1469598103934665603ull) {
    const auto* p=static_cast<const uint8_t*>(data);
    for(size_t i=0;i<bytes;++i)h=(h^p[i])*1099511628211ull;
    return h;
}
// native_clothing_bind_log (request_clothing_bind_log, set_clothing_bind_window): the GPU side of the skater-clothing receiver draws (pixel
// 737360ED) during a report-pack burst. Per draw as recorded: the path that bound it, the descriptor set it binds and what that set holds as
// last written (every vkUpdateDescriptorSets is mirrored while the log is on), the images the draw meant to bind, and where its blocks went.
// RenderSession::check_clothing_binds then compares, once the present's passes completed, the ring bytes the GPU read with the packet's own
// and each bound image's GPU bytes with its payload (the CPU-side logs saw identical inputs in dark and normal frames).
std::atomic<bool> g_clothing_bind_log{false},g_clothing_bind_window{false};
struct ClothingBindTexture {
    uint32_t index=0,binding=0;
    RenderTexture* texture=nullptr;       // nullptr: a cascade (or a slot bound from elsewhere)
    uint64_t view=0,sampler=0,serial=0;   // the view and sampler handles the draw meant to bind
    int32_t cascade=-1;
    uint32_t width=0,height=0,row_bytes=0,format=0,layers=1;
    std::vector<TexturePacket::MipLevel> mips;
    std::shared_ptr<const std::vector<uint8_t>> payload;
};
struct ClothingBindRecord {
    uint64_t present=0,frame=0,draw=0,pass=0,identity=0,ihash=0;
    uint32_t pixel=0;
    const char* path="";
    bool memo_hit=false;
    VkDescriptorSet set=VK_NULL_HANDLE;
    std::map<uint32_t,uint64_t> set_seen;   // the set's image/sampler bindings as last written when the draw was recorded
    std::array<uint32_t,7> offsets{};
    bool offsets_known=false,blocks_in_ring=false,memory_resident=false;
    std::vector<uint8_t> system,vconst,pconst,fetch,vbytes;
    std::vector<ClothingBindTexture> textures;
};
std::mutex g_clothing_bind_mutex;
std::vector<ClothingBindRecord> g_clothing_bind_records;
std::unordered_map<VkDescriptorSet,std::map<uint32_t,uint64_t>> g_clothing_set_contents;
std::string g_clothing_bind_dump_dir;   // set_clothing_bind_dump: where the burst's caster and receiver vertex bytes go (empty: none)
void note_descriptor_writes(const VkWriteDescriptorSet* writes,size_t count) {
    if(!g_clothing_bind_log.load(std::memory_order_relaxed) || count==0)return;
    std::lock_guard lock(g_clothing_bind_mutex);
    for(size_t i=0;i<count;++i) {
        const auto& w=writes[i];
        if(w.descriptorType==VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE && w.pImageInfo)
            g_clothing_set_contents[w.dstSet][w.dstBinding]=uint64_t(reinterpret_cast<uintptr_t>(w.pImageInfo->imageView));
        else if(w.descriptorType==VK_DESCRIPTOR_TYPE_SAMPLER && w.pImageInfo)
            g_clothing_set_contents[w.dstSet][w.dstBinding]=uint64_t(reinterpret_cast<uintptr_t>(w.pImageInfo->sampler));
    }
}
// The skater's clothing receivers: 737360ED (the October list) and 66CEEE9E, the alpha-blended pair (1A1DAC5E/66CEEE9E) that actually covers the
// shirt (~118k samples at 2x; the 737360ED draw first taken for the shirt covers ~16k).
bool clothing_pixel(uint64_t hash) {return hash==0x737360EDE3DFF6C4ull || hash==0x66CEEE9EC0308680ull;}
bool clothing_bind_wanted(const DrawPacket& packet) {
    return clothing_pixel(packet.pixel_shader.source_hash) && g_clothing_bind_window.load(std::memory_order_relaxed) &&
           g_clothing_bind_log.load(std::memory_order_relaxed);
}
// The record's CPU side: the packet's blocks and vertex bytes, and its textures' shapes and payloads (the images are filled by the caller).
ClothingBindRecord clothing_bind_record(const DrawPacket& packet,const char* path,uint64_t pass);
void note_clothing_bind(ClothingBindRecord&& record) {
    std::lock_guard lock(g_clothing_bind_mutex);
    if(const auto found=g_clothing_set_contents.find(record.set);found!=g_clothing_set_contents.end())record.set_seen=found->second;
    std::string textures;
    for(const auto& t:record.textures) {
        const auto seen=record.set_seen.find(t.binding);
        const auto seen_sampler=record.set_seen.find(t.binding+1);
        const uint64_t in_set=seen==record.set_seen.end()?0:seen->second,sampler_in_set=seen_sampler==record.set_seen.end()?0:seen_sampler->second;
        char one[256];
        std::snprintf(one,sizeof one," b%u:%s%ux%u/f%u/l%zu img=%llx view=%llx%s smp=%llx%s s%llu",t.binding,t.cascade>=0?"cascade:":"",t.width,t.height,
                      t.format,t.mips.size()+1,(unsigned long long)(t.texture?uint64_t(reinterpret_cast<uintptr_t>(static_cast<const VulkanTexture*>(t.texture)->vk)):0ull),
                      (unsigned long long)t.view,in_set==t.view?"":(in_set?"!SET":"!UNSET"),(unsigned long long)t.sampler,
                      !t.sampler||sampler_in_set==t.sampler?"":"!SET",(unsigned long long)t.serial);
        textures+=one;
    }
    std::fprintf(stderr,"native clothing bind: present=%llu frame=%llu draw=%llu pass=%llu path=%s memo=%d set=%llx offsets=%x,%x,%x,%x,%x,%x,%x known=%d "
                        "ring=%d resident_memory=%d vhash=%016llX identity=%016llX ihash=%016llX vbytes=%zu ps=%08X sys=%016llX vc=%016llX pc=%016llX fetch=%016llX%s\n",
                 (unsigned long long)record.present,(unsigned long long)record.frame,(unsigned long long)record.draw,(unsigned long long)record.pass,
                 record.path,int(record.memo_hit),(unsigned long long)uint64_t(reinterpret_cast<uintptr_t>(record.set)),record.offsets[0],
                 record.offsets[1],record.offsets[2],record.offsets[3],record.offsets[4],record.offsets[5],record.offsets[6],int(record.offsets_known),
                 int(record.blocks_in_ring),int(record.memory_resident),(unsigned long long)fnv_bytes(record.vbytes.data(),record.vbytes.size()),
                 (unsigned long long)record.identity,(unsigned long long)record.ihash,record.vbytes.size(),record.pixel,
                 (unsigned long long)fnv_bytes(record.system.data(),record.system.size()),(unsigned long long)fnv_bytes(record.vconst.data(),record.vconst.size()),
                 (unsigned long long)fnv_bytes(record.pconst.data(),record.pconst.size()),(unsigned long long)fnv_bytes(record.fetch.data(),record.fetch.size()),
                 textures.c_str());
    if(!g_clothing_bind_dump_dir.empty()) {
        const std::string base=g_clothing_bind_dump_dir+"/receiver-p"+std::to_string(record.present)+"-d"+std::to_string(record.draw);
        std::ofstream(base+".bin",std::ios::binary).write(reinterpret_cast<const char*>(record.vbytes.data()),std::streamsize(record.vbytes.size()));
        std::ofstream(base+".vc",std::ios::binary).write(reinterpret_cast<const char*>(record.vconst.data()),std::streamsize(record.vconst.size()));
        std::ofstream(base+".pc",std::ios::binary).write(reinterpret_cast<const char*>(record.pconst.data()),std::streamsize(record.pconst.size()));
        std::ofstream(base+".fetch",std::ios::binary).write(reinterpret_cast<const char*>(record.fetch.data()),std::streamsize(record.fetch.size()));
    }
    g_clothing_bind_records.push_back(std::move(record));
}
ClothingBindRecord clothing_bind_record(const DrawPacket& packet,const char* path,uint64_t pass) {
    ClothingBindRecord r;
    r.present=g_composing_present.load(std::memory_order_relaxed);r.frame=packet.frame_id;r.draw=packet.draw_id;r.pass=pass;r.path=path;
    r.pixel=uint32_t(packet.pixel_shader.source_hash>>32);r.identity=packet.vertices_identity;r.ihash=fnv_bytes(packet.indices_data(),packet.indices_size()*4);
    const auto bytes=[](const void* data,size_t n) {const auto* p=static_cast<const uint8_t*>(data);return std::vector<uint8_t>(p,p+n);};
    r.system=bytes(packet.system_constants.data(),packet.system_constants.size()*4);
    r.vconst=bytes(packet.vertex_constants.data(),packet.vertex_constants.size()*16);
    r.pconst=bytes(packet.pixel_constants.data(),packet.pixel_constants.size()*16);
    r.fetch=bytes(packet.fetch_data(),packet.fetch_size()*4);
    r.vbytes=vertex_bytes_copy(packet);
    for(size_t i=0;i<packet.textures.size();++i) {
        const auto& t=packet.textures[i];
        ClothingBindTexture c;
        c.index=uint32_t(i);c.binding=i<packet.texture_bindings.size()?packet.texture_bindings[i]:0u;
        c.width=t.width;c.height=t.height;c.row_bytes=t.row_bytes;c.format=uint32_t(t.format);c.layers=t.array_layers();
        for(size_t m=0;m<t.mips.size();++m)c.mips.push_back(t.mips[m]);
        c.payload=t.shared_rgba;
        r.textures.push_back(std::move(c));
    }
    return r;
}
void check(VkResult r, ErrorCode code, const char* operation) {
    if (r == VK_ERROR_DEVICE_LOST) g_device_lost.store(true, std::memory_order_relaxed);
    if (r != VK_SUCCESS) throw Error(r == VK_ERROR_DEVICE_LOST ? ErrorCode::device_lost : code, operation);
}
template<class T, class U, class D> T* checked(const std::unique_ptr<U,D>& p) {
    auto* v = dynamic_cast<T*>(p.get());
    if (!v || !v->vk) throw Error(ErrorCode::creation, "Plume returned an invalid native object");
    return v;
}
using ProfileClock=std::chrono::steady_clock;
uint64_t profile_nanoseconds(ProfileClock::duration duration) {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count());
}
// The optional profile measures host wall time, including CPU construction and
// waiting. It does not infer device execution time from these nested intervals.
struct PassProfileScope {
    RenderPerformance* performance;
    ProfileClock::time_point begin{};
    bool complete=false;
    explicit PassProfileScope(RenderPerformance* value):performance(value) {
        if(performance)begin=ProfileClock::now();
    }
    ~PassProfileScope() {
        if(performance && complete) {
            ++performance->passes;
            performance->pass_ns+=profile_nanoseconds(ProfileClock::now()-begin);
        }
    }
};
// Sequential phase timing inside one pass: mark(counter) adds the time since the previous mark (or reset) to the counter. Off unless profiling.
struct PhaseLap {
    bool on;
    ProfileClock::time_point last{};
    explicit PhaseLap(bool enabled):on(enabled) {if(on)last=ProfileClock::now();}
    void reset() {if(on)last=ProfileClock::now();}
    void mark(uint64_t& counter) {
        if(!on)return;
        const auto now=ProfileClock::now();
        counter+=profile_nanoseconds(now-last);last=now;
    }
};
// A few helper threads for a pass's per-packet work that is independent between packets (native_parallel_validate). parallel_for hands out
// chunks of [0,count) to the helpers and to the calling thread and returns when every chunk is done; the body must not throw. One caller at a
// time (the presenter). Each helper runs every job once (busy counts them down), so a job's state is never read by a late helper.
class PassHelpers {
public:
    // Named apart from the presenter, whose name they would inherit (native_presenter_core places threads by name).
    explicit PassHelpers(unsigned count) {
        for(unsigned i=0;i<count;++i)threads_.emplace_back([this] {
            pthread_setname_np(pthread_self(),"thps-passhelp");
            if(const auto start=RenderSession::helper_thread_start_setting())start();
            run();
        });
    }
    ~PassHelpers() {
        join();
        {std::lock_guard lock(mutex_);stop_=true;}
        wake_.notify_all();
        for(auto& thread:threads_)thread.join();
    }
    PassHelpers(const PassHelpers&)=delete;
    PassHelpers& operator=(const PassHelpers&)=delete;
    // native_arena_overlap: hand a job to the helpers and return at once; join() runs the chunks no helper
    // claimed and waits for the ones in progress. The claim scheme of native_helpers_claim_join, so a late helper never touches a closed job.
    // At most one job is open: parallel_for joins an open one first.
    template<class Body> void start(size_t count,size_t grain,Body&& body) {
        join();
        async_=std::function<void(size_t,size_t)>(std::forward<Body>(body));
        if(threads_.empty() || count<=grain) {async_(size_t(0),count);async_=nullptr;return;}
        {
            std::lock_guard lock(mutex_);
            job_=&async_;count_=count;grain_=grain;++generation_;
            claim_mode_=true;
            async_gen_=uint32_t(generation_);
            claim_.store(uint64_t(async_gen_)<<32,std::memory_order_seq_cst);
        }
        async_open_=true;
        wake_.notify_all();
    }
    void join() {
        if(!async_open_)return;
        claim_work(async_gen_);
        claim_.store(uint64_t(async_gen_)<<32|kClosed,std::memory_order_seq_cst);
        while(in_progress_.load(std::memory_order_seq_cst)!=0)std::this_thread::yield();
        job_=nullptr;
        async_=nullptr;
        async_open_=false;
    }
    template<class Body> void parallel_for(size_t count,size_t grain,Body&& body) {
        join();
        if(threads_.empty() || count<=grain) {body(size_t(0),count);return;}
        const std::function<void(size_t,size_t)> job=std::ref(body);
        const bool claim=RenderSession::helpers_claim_join_setting();
        uint32_t gen=0;
        {
            std::lock_guard lock(mutex_);
            job_=&job;count_=count;grain_=grain;next_.store(0,std::memory_order_relaxed);
            busy_.store(claim ? 0u : uint32_t(threads_.size()),std::memory_order_relaxed);++generation_;
            claim_mode_=claim;
            gen=uint32_t(generation_);
            if(claim)claim_.store(uint64_t(gen)<<32,std::memory_order_seq_cst);
        }
        wake_.notify_all();
        if(claim) {
            // native_helpers_claim_join: the caller waits only for the chunks being run, not for every helper to
            // wake. Closing the job (its generation's claim set to kClosed) before reading in_progress_, against a helper's increment before it
            // reads the claim (both seq_cst): either the caller sees the helper and waits, or the helper sees the job closed and leaves it.
            claim_work(gen);
            claim_.store(uint64_t(gen)<<32|kClosed,std::memory_order_seq_cst);
            while(in_progress_.load(std::memory_order_seq_cst)!=0)std::this_thread::yield();
            job_=nullptr;
            return;
        }
        work();
        while(busy_.load(std::memory_order_acquire)!=0)std::this_thread::yield();
        job_=nullptr;
    }
private:
    static constexpr uint32_t kClosed=0xFFFFFFFFu;
    void claim_work(uint32_t gen) {
        for(;;) {
            in_progress_.fetch_add(1,std::memory_order_seq_cst);
            uint64_t c=claim_.load(std::memory_order_seq_cst);
            for(;;) {
                if(uint32_t(c>>32)!=gen || uint32_t(c)==kClosed) {in_progress_.fetch_sub(1,std::memory_order_release);return;}
                if(claim_.compare_exchange_weak(c,c+1,std::memory_order_seq_cst))break;
            }
            const size_t begin=size_t(uint32_t(c))*grain_;
            if(begin>=count_) {in_progress_.fetch_sub(1,std::memory_order_release);return;}
            (*job_)(begin,std::min(count_,begin+grain_));
            in_progress_.fetch_sub(1,std::memory_order_release);
        }
    }
    void work() {
        for(;;) {
            const size_t begin=next_.fetch_add(grain_,std::memory_order_relaxed);
            if(begin>=count_)return;
            (*job_)(begin,std::min(count_,begin+grain_));
        }
    }
    void run() {
        uint64_t seen=0;
        bool claim=false;
        for(;;) {
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock,[&] {return stop_ || generation_!=seen;});
                if(stop_)return;
                seen=generation_;
                claim=claim_mode_;
            }
            if(claim) {claim_work(uint32_t(seen));continue;}
            work();
            busy_.fetch_sub(1,std::memory_order_acq_rel);
        }
    }
    std::vector<std::thread> threads_;
    std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_=false;
    uint64_t generation_=0;
    const std::function<void(size_t,size_t)>* job_=nullptr;
    size_t count_=0,grain_=1;
    std::atomic<size_t> next_{0};
    std::atomic<uint32_t> busy_{0};
    bool claim_mode_=false;   // the current job's mode, read under mutex_ with its generation
    std::atomic<uint64_t> claim_{0};   // native_helpers_claim_join: generation << 32 | next chunk (kClosed once the caller is done)
    std::atomic<uint32_t> in_progress_{0};
    std::function<void(size_t,size_t)> async_;   // start()'s job, open until join()
    uint32_t async_gen_=0;
    bool async_open_=false;
public:
    size_t size() const noexcept {return threads_.size();}   // native_parallel_record's chunk count
    bool open() const noexcept {return async_open_;}   // a start()ed job not joined yet (native_record_defer_join's census)
};
// native_parallel_record: a pass's draws recorded into Vulkan secondary command buffers in contiguous
// chunks on the pass helpers, executed in draw order from the primary. RecordCanon is the canonical form of what a recording leaves bound at
// each draw (the Vulkan-level arguments of every bind, push constant bytes hashed), which mode 2 compares between today's loop and the chunks.
struct RecordCanonDraw {
    enum : uint8_t {kViewport=1,kScissor=2,kPipeline=4,kIndex=8,kVertex=16,kSet=32,kPush=64};
    VkPipeline pipeline=VK_NULL_HANDLE;
    VkViewport viewport{};
    VkRect2D scissor{};
    VkBuffer index_buffer=VK_NULL_HANDLE;VkDeviceSize index_offset=0;VkIndexType index_type=VK_INDEX_TYPE_UINT16;
    VkBuffer vertex_buffer=VK_NULL_HANDLE;VkDeviceSize vertex_offset=0;
    VkPipelineLayout set_layout=VK_NULL_HANDLE;VkDescriptorSet set=VK_NULL_HANDLE;uint64_t set_offsets=0;
    VkPipelineLayout push_layout=VK_NULL_HANDLE;uint64_t push=0;
    uint32_t index_count=0,first_index=0;
    uint8_t valid=0;   // which of the state above was bound in this recording before the draw
    uint8_t reads=0;   // kSet / kPush: the draw's layout has descriptor sets / push ranges; kVertex: it binds a vertex buffer
};
inline uint64_t record_canon_hash(uint64_t h,const void* data,size_t size) {
    const auto* p=static_cast<const uint8_t*>(data);
    for(size_t i=0;i<size;++i) {h^=p[i];h*=0x100000001B3ull;}
    return h;
}
class RecordCanon {
public:
    std::vector<RecordCanonDraw> draws;
    void reset() {state_={};draws.clear();}
    void viewport(const VkViewport& v) {state_.viewport=v;state_.valid|=RecordCanonDraw::kViewport;}
    void scissor(const VkRect2D& r) {state_.scissor=r;state_.valid|=RecordCanonDraw::kScissor;}
    void pipeline(VkPipeline p) {state_.pipeline=p;state_.valid|=RecordCanonDraw::kPipeline;}
    void index(VkBuffer b,VkDeviceSize offset,VkIndexType type) {
        state_.index_buffer=b;state_.index_offset=offset;state_.index_type=type;state_.valid|=RecordCanonDraw::kIndex;
    }
    void vertex(VkBuffer b,VkDeviceSize offset) {state_.vertex_buffer=b;state_.vertex_offset=offset;state_.valid|=RecordCanonDraw::kVertex;}
    void set(VkPipelineLayout layout,VkDescriptorSet s,uint32_t count,const uint32_t* offsets) {
        state_.set_layout=layout;state_.set=s;
        state_.set_offsets=record_canon_hash(record_canon_hash(0xCBF29CE484222325ull,&count,sizeof count),offsets,size_t(count)*4);
        state_.valid|=RecordCanonDraw::kSet;
    }
    void push(VkPipelineLayout layout,VkShaderStageFlags stages,uint32_t offset,uint32_t size,const void* data) {
        uint64_t h=0xCBF29CE484222325ull;
        h=record_canon_hash(h,&stages,sizeof stages);h=record_canon_hash(h,&offset,sizeof offset);h=record_canon_hash(h,&size,sizeof size);
        state_.push_layout=layout;state_.push=record_canon_hash(h,data,size);state_.valid|=RecordCanonDraw::kPush;
    }
    void draw(uint32_t count,uint32_t first,uint8_t reads) {
        auto d=state_;d.index_count=count;d.first_index=first;d.reads=reads;draws.push_back(d);
    }
private:
    RecordCanonDraw state_;
};
// Null when the draw sees the same state in both recordings, else the first field that differs. Viewport, scissor, pipeline, index binding and
// the draw's own arguments always count; the set, the push constants and the vertex binding only where the draw reads them.
inline const char* record_canon_differs(const RecordCanonDraw& a,const RecordCanonDraw& b) {
    using D=RecordCanonDraw;
    const auto both=[&](uint8_t bit) {return (a.valid&bit)==(b.valid&bit);};
    if(a.index_count!=b.index_count || a.first_index!=b.first_index)return "draw";
    if(!both(D::kPipeline) || a.pipeline!=b.pipeline)return "pipeline";
    if(!both(D::kViewport) || std::memcmp(&a.viewport,&b.viewport,sizeof a.viewport)!=0)return "viewport";
    if(!both(D::kScissor) || std::memcmp(&a.scissor,&b.scissor,sizeof a.scissor)!=0)return "scissor";
    if(!both(D::kIndex) || a.index_buffer!=b.index_buffer || a.index_offset!=b.index_offset || a.index_type!=b.index_type)return "index";
    if(a.reads!=b.reads)return "reads";
    if((a.reads&D::kVertex) && (!both(D::kVertex) || a.vertex_buffer!=b.vertex_buffer || a.vertex_offset!=b.vertex_offset))return "vertex";
    if((a.reads&D::kSet) && (!both(D::kSet) || a.set_layout!=b.set_layout || a.set!=b.set || a.set_offsets!=b.set_offsets))return "set";
    if((a.reads&D::kPush) && (!both(D::kPush) || a.push_layout!=b.push_layout || a.push!=b.push))return "push";
    return nullptr;
}
// The Vulkan form of the Plume calls the record loop makes (plume_vulkan.cpp: setViewports / setScissors' single-element paths, setPipeline's
// graphics case, setIndexBuffer, setVertexBuffers, setGraphicsPushConstants with range 0 whole, drawIndexedInstanced with one instance).
inline VkViewport record_viewport(const std::array<float,6>& v) {return VkViewport{v[0],v[1],v[2],v[3],v[4],v[5]};}
inline VkRect2D record_scissor(const std::array<int32_t,4>& s) {
    return VkRect2D{VkOffset2D{s[0],s[1]},VkExtent2D{uint32_t(s[2]-s[0]),uint32_t(s[3]-s[1])}};
}
inline VkIndexType record_index_type(RenderFormat format) {return format==RenderFormat::R16_UINT?VK_INDEX_TYPE_UINT16:VK_INDEX_TYPE_UINT32;}
// A chunk's sink: the Vulkan calls into its secondary buffer, and (mode 2) their canonical form.
struct RecordSink {
    VkCommandBuffer cb=VK_NULL_HANDLE;
    RecordCanon* canon=nullptr;
    void viewport(const std::array<float,6>& v) {const auto vp=record_viewport(v);vkCmdSetViewport(cb,0,1,&vp);if(canon)canon->viewport(vp);}
    void scissor(const std::array<int32_t,4>& s) {const auto r=record_scissor(s);vkCmdSetScissor(cb,0,1,&r);if(canon)canon->scissor(r);}
    void pipeline(VkPipeline p) {vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,p);if(canon)canon->pipeline(p);}
    void set(VkPipelineLayout layout,VkDescriptorSet s,uint32_t count,const uint32_t* offsets) {
        vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,1,&s,count,offsets);if(canon)canon->set(layout,s,count,offsets);
    }
    void push(const VulkanPipelineLayout* layout,const void* data) {
        const VkPushConstantRange& range=layout->pushConstantRanges[0];
        const VkShaderStageFlags stages=range.stageFlags&VK_SHADER_STAGE_ALL_GRAPHICS;
        vkCmdPushConstants(cb,layout->vk,stages,range.offset,range.size,data);if(canon)canon->push(layout->vk,stages,range.offset,range.size,data);
    }
    void index(VkBuffer b,VkDeviceSize offset,VkIndexType type) {vkCmdBindIndexBuffer(cb,b,offset,type);if(canon)canon->index(b,offset,type);}
    void vertex(VkBuffer b,VkDeviceSize offset) {vkCmdBindVertexBuffers(cb,0,1,&b,&offset);if(canon)canon->vertex(b,offset);}
    void draw(uint32_t count,uint32_t first,uint8_t reads) {
        vkCmdDrawIndexed(cb,corun_zero_draws_setting()?0u:count,1,first,0,0);if(canon)canon->draw(count,first,reads);   // native_corun_idle bit 4: diagnostic
    }
};
// Passes below this many packets record inline (the helpers' wake and join, ~0.1-0.25 ms co-run, would eat what a split saves); a chunk is at
// least kParallelRecordMinChunk packets.
constexpr uint32_t kParallelRecordMinDraws=512,kParallelRecordMinChunk=192;
// The secondary buffers: one command pool and buffer per chunk (a pool is used by one thread at a time), a set of them per pass. A set goes
// to the pass's (or the batch's) keep list and comes back when that fence is reaped; a chunk's pool is reset only when the set is taken
// again, by the thread that records it.
class ParallelRecord {
public:
    struct Chunk {VkCommandPool pool=VK_NULL_HANDLE;VkCommandBuffer buffer=VK_NULL_HANDLE;};
    struct Set {std::vector<Chunk> chunks;};
    struct Result {
        size_t begin=0,end=0;
        uint32_t draws=0,compact=0;
        bool inherit=false,error=false;   // a draw read a set / push constants this chunk never bound; a Vulkan call failed
        size_t inherit_at=0;
        uint64_t ns=0;
        RecordCanon canon;
    };
    ParallelRecord(VkDevice device,uint32_t family,uint32_t mode):mode(mode),device_(device),family_(family) {}
    ~ParallelRecord() {
        if(made_)vkDeviceWaitIdle(device_);   // nothing of a set may still run (a pass that left by an exception after its submit)
        for(auto& set:spare_)destroy(*set);
    }
    ParallelRecord(const ParallelRecord&)=delete;
    ParallelRecord& operator=(const ParallelRecord&)=delete;
    std::unique_ptr<Set> take(size_t chunks) {
        std::unique_ptr<Set> set;
        if(!spare_.empty()) {set=std::move(spare_.back());spare_.pop_back();}
        else {set=std::make_unique<Set>();++sets;}
        while(set->chunks.size()<chunks) {
            Chunk chunk;
            VkCommandPoolCreateInfo info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
            info.flags=VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;info.queueFamilyIndex=family_;
            if(vkCreateCommandPool(device_,&info,nullptr,&chunk.pool)!=VK_SUCCESS) {give(std::move(set));return nullptr;}
            made_=true;
            VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            allocate.commandPool=chunk.pool;allocate.level=VK_COMMAND_BUFFER_LEVEL_SECONDARY;allocate.commandBufferCount=1;
            if(vkAllocateCommandBuffers(device_,&allocate,&chunk.buffer)!=VK_SUCCESS) {
                vkDestroyCommandPool(device_,chunk.pool,nullptr);give(std::move(set));return nullptr;
            }
            set->chunks.push_back(chunk);
        }
        return set;
    }
    // Back once the fence of the pass (or batch) that holds it is reaped, on the presenter thread.
    std::shared_ptr<void> owner(std::unique_ptr<Set> set) {
        return std::shared_ptr<void>(nullptr,[this,raw=set.release()](void*) {give(std::unique_ptr<Set>(raw));});
    }
    VkDevice device() const noexcept {return device_;}
    const uint32_t mode;
    std::vector<Result> results;   // the current pass's chunks (kept for their storage)
    RecordCanon serial;            // mode 2: today's loop, canonical
    uint64_t considered=0,split=0,split_draws=0,chunks_recorded=0,sets=0;
    uint64_t declined_small=0,declined_msaa=0,declined_state=0,declined_boundary=0,declined_setup=0;
    uint64_t fallback_inherit=0,fallback_error=0;
    uint64_t helper_ns=0,wait_ns=0,wait_max_ns=0;
    uint64_t verify_passes=0,verify_draws=0,verify_differ=0,verify_skipped=0;
private:
    void give(std::unique_ptr<Set> set) {
        if(!set)return;
        if(spare_.size()<16)spare_.push_back(std::move(set));
        else destroy(*set);
    }
    void destroy(Set& set) {for(auto& chunk:set.chunks)if(chunk.pool)vkDestroyCommandPool(device_,chunk.pool,nullptr);set.chunks.clear();}
    VkDevice device_;
    uint32_t family_;
    bool made_=false;
    std::vector<std::unique_ptr<Set>> spare_;
};
template<class Native,class Create>
auto profile_create(RenderPerformance* performance,uint64_t RenderPerformance::*count,
                    uint64_t RenderPerformance::*elapsed,Create&& create) {
    if(!performance)return create();
    const auto begin=ProfileClock::now();
    auto resource=create();
    const auto duration=ProfileClock::now()-begin;
    checked<Native>(resource);
    ++(performance->*count);
    performance->*elapsed+=profile_nanoseconds(duration);
    return resource;
}
void upload(VulkanBuffer* buffer, const void* data, size_t size) {
    void* mapped = nullptr;
    check(vmaMapMemory(buffer->device->allocator, buffer->allocation, &mapped), ErrorCode::creation, "upload map");
    std::memcpy(mapped, data, size);
    auto result = vmaFlushAllocation(buffer->device->allocator, buffer->allocation, 0, size);
    vmaUnmapMemory(buffer->device->allocator, buffer->allocation);
    check(result, ErrorCode::creation, "upload flush");
}
// native_vk_pipeline_cache. Without a VkPipelineCache every pipeline creation that misses RADV's in-memory
// cache looks in Mesa's on-disk shader cache; with the Deck's page cache evicted under the running game that read() sits in D state
// (a cold read), so a single new pipeline mid-route costs tens of ms of the present and
// two vblanks. This cache is one file read once at session start: hits come from memory. A nice-19 thread saves it back when it grew.
class PipelineCacheStore {
public:
    PipelineCacheStore(VulkanDevice* device,std::string path,std::string seed_path):device_(device),path_(std::move(path)) {
        std::vector<char> data;
        const auto begin=std::chrono::steady_clock::now();
        const auto read_file=[](const std::string& file,std::vector<char>& out) {
            out.clear();
            if(std::ifstream in{file,std::ios::binary}) {
                in.seekg(0,std::ios::end);const auto size=in.tellg();in.seekg(0);
                if(size>0) {out.resize(size_t(size));in.read(out.data(),size);if(!in)out.clear();}
            }
        };
        read_file(path_,data);
        // A fresh player has no file yet: take the stage's seed, when its header names this device and driver. (The driver would ignore a
        // foreign one anyway; checking here makes the miss visible, e.g. after a SteamOS Mesa update changes pipelineCacheUUID.)
        bool from_seed=false;
        if(data.empty() && !seed_path.empty()) {
            std::vector<char> seed;
            read_file(seed_path,seed);
            if(!seed.empty()) {
                const auto& props=device_->physicalDeviceProperties;
                uint32_t header[4]={};
                const bool sized=seed.size()>=16+VK_UUID_SIZE;
                if(sized)std::memcpy(header,seed.data(),sizeof(header));
                const bool ok=sized && header[0]>=16+VK_UUID_SIZE && header[1]==VK_PIPELINE_CACHE_HEADER_VERSION_ONE &&
                              header[2]==props.vendorID && header[3]==props.deviceID &&
                              std::memcmp(seed.data()+16,props.pipelineCacheUUID,VK_UUID_SIZE)==0;
                if(ok) {data=std::move(seed);from_seed=true;}
                else std::fprintf(stderr,"native vk pipeline cache: seed %s ignored (header %s this device / driver: vendor %04x device %04x)\n",
                                  seed_path.c_str(),sized?"does not match":"too short for",props.vendorID,props.deviceID);
            }
        }
        VkPipelineCacheCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
        info.initialDataSize=data.size();info.pInitialData=data.empty()?nullptr:data.data();
        VkResult result=vkCreatePipelineCache(device_->vk,&info,nullptr,&cache_);
        if(result!=VK_SUCCESS && !data.empty()) {   // a file the driver refuses outright: start empty
            info.initialDataSize=0;info.pInitialData=nullptr;
            result=vkCreatePipelineCache(device_->vk,&info,nullptr,&cache_);
        }
        check(result,ErrorCode::creation,"native_vk_pipeline_cache");
        saved_size_=from_seed?0:data.size();   // a seed is saved to the player's own file at the first save
        device_->pipelineCache=cache_;
        const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();
        std::fprintf(stderr,"native vk pipeline cache: file=%s loaded=%zu bytes%s in %.1f ms\n",path_.c_str(),data.size(),
                     from_seed?" (from the stage's seed)":"",ms);
        saver_=std::thread([this] {
            setpriority(PRIO_PROCESS,0,19);
            std::unique_lock lock(mutex_);
            while(!stop_) {
                wake_.wait_for(lock,std::chrono::seconds(10),[this] {return stop_;});
                if(stop_)break;
                lock.unlock();save();lock.lock();
            }
        });
    }
    ~PipelineCacheStore() {
        {std::lock_guard lock(mutex_);stop_=true;}
        wake_.notify_all();
        if(saver_.joinable())saver_.join();
        save();
        device_->pipelineCache=VK_NULL_HANDLE;
        vkDestroyPipelineCache(device_->vk,cache_,nullptr);
    }
private:
    // vkGetPipelineCacheData is internally synchronised against creations through the cache; the file is replaced by a rename, so a run
    // killed mid-write keeps the previous one.
    void save() {
        size_t size=0;
        if(vkGetPipelineCacheData(device_->vk,cache_,&size,nullptr)!=VK_SUCCESS || size==0 || size==saved_size_)return;
        std::vector<char> data(size);
        if(vkGetPipelineCacheData(device_->vk,cache_,&size,data.data())!=VK_SUCCESS)return;
        const std::string temp=path_+".tmp";
        {
            std::ofstream out{temp,std::ios::binary|std::ios::trunc};
            if(!out)return;
            out.write(data.data(),std::streamsize(size));
            if(!out)return;
        }
        std::error_code error;
        std::filesystem::rename(temp,path_,error);
        if(error)return;
        std::fprintf(stderr,"native vk pipeline cache: saved %zu bytes (was %zu)\n",size,saved_size_);
        saved_size_=size;
    }
    VulkanDevice* device_;
    std::string path_;
    VkPipelineCache cache_=VK_NULL_HANDLE;
    size_t saved_size_=0;
    std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_=false;
    std::thread saver_;
};
// native_pipeline_slow_log_us (measurement): what a slow pipeline creation waited on - its thread's CPU time, major faults, block reads and
// context switches across the call.
struct ThreadUsage {
    double cpu_ms=0;long majflt=0,inblock=0,nvcsw=0,nivcsw=0;
    static ThreadUsage now() {
        ThreadUsage u;rusage r{};
        if(getrusage(RUSAGE_THREAD,&r)==0) {
            u.cpu_ms=(r.ru_utime.tv_sec+r.ru_stime.tv_sec)*1e3+(r.ru_utime.tv_usec+r.ru_stime.tv_usec)/1e3;
            u.majflt=r.ru_majflt;u.inblock=r.ru_inblock;u.nvcsw=r.ru_nvcsw;u.nivcsw=r.ru_nivcsw;
        }
        return u;
    }
};
// native_texture_upload_helper. A new texture image cost the presenter, in a burst present, a staging memcpy and
// copy recording each (RADV records a buffer-to-image copy as a meta
// operation per region, and native_texture_upload_batch's grouping did not move it). The bind still creates the
// image (its view goes into the draw's descriptors) and rents the staging buffer, then hands the rest here: this thread copies the payload
// into the staging buffer and records the barrier, copy and barrier into its own command buffer while the presenter binds the pass's other
// draws. At the copy point the presenter takes the ended buffer and submits it at once, on its own, with the helper's own fence - before the
// pass's commands are submitted (alone or in the batch / shared recording, which go later on the same queue), so the copies and their
// barrier to SHADER_READ precede every draw that samples the images in submission order. The helper's submissions are tracked by their own
// fences (a buffer is re-begun only after its fence), apart from the pass / batch bookkeeping: handing the buffer to the batch instead
// hit a terminal GPU timeout at the first batched scene.
// Mode 2 hashes the payload at the bind and again just before the helper copies it, and counts a difference.
uint64_t upload_helper_hash(const uint8_t* bytes,size_t size) {
    if(const auto hash=title_texture_source_hash().load(std::memory_order_relaxed))return hash(bytes,size)^size;
    uint64_t h=1469598103934665603ull;
    size_t i=0;
    for(;i+8<=size;i+=8){uint64_t w;std::memcpy(&w,bytes+i,8);h=(h^w)*1099511628211ull;}
    for(;i<size;++i)h=(h^bytes[i])*1099511628211ull;
    return h^size;
}
class UploadHelper {
public:
    struct Job {
        VkImage image=VK_NULL_HANDLE;
        VulkanBuffer* staging=nullptr;
        const TexturePacket* texture=nullptr;   // the pass's packet: alive until the presenter takes the ended buffer
        const uint8_t* data=nullptr;
        size_t size=0;
        uint32_t block=1,levels=1,layers=1;
        uint64_t hash=0;   // mode 2: the payload's hash at the bind
    };
    UploadHelper(VkDevice device,VkQueue queue,std::mutex* queue_mutex,uint32_t family,uint32_t mode,bool geometry)
        :device_(device),queue_(queue),queue_mutex_(queue_mutex),mode_(mode) {
        graphics_stages_=VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT|VK_PIPELINE_STAGE_VERTEX_INPUT_BIT|VK_PIPELINE_STAGE_VERTEX_SHADER_BIT|
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT|
                         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT|(geometry?VK_PIPELINE_STAGE_GEOMETRY_SHADER_BIT:0u);
        VkCommandPoolCreateInfo info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        info.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;info.queueFamilyIndex=family;
        check(vkCreateCommandPool(device_,&info,nullptr,&pool_),ErrorCode::creation,"texture upload helper command pool");
        thread_=std::thread([this] {
            pthread_setname_np(pthread_self(),"thps-upload");   // named apart from the presenter (native_presenter_core places threads by name)
            if(const auto start=RenderSession::helper_thread_start_setting())start();
            run();
        });
    }
    ~UploadHelper() {
        {std::lock_guard lock(mutex_);stop_=true;}
        wake_.notify_all();
        thread_.join();
        // ~Impl has waited for the device when anything was in flight; wait for the helper's own submissions too (bounded, as elsewhere).
        for(const auto& s:submitted_)vkWaitForFences(device_,1,&s.fence,VK_TRUE,5'000'000'000ULL);
        for(const auto& s:submitted_)vkDestroyFence(device_,s.fence,nullptr);
        for(const VkFence fence:free_fences_)vkDestroyFence(device_,fence,nullptr);
        if(pool_)vkDestroyCommandPool(device_,pool_,nullptr);
    }
    UploadHelper(const UploadHelper&)=delete;
    UploadHelper& operator=(const UploadHelper&)=delete;
    // Presenter: one new image of this pass. Mode 2 hashes the payload here, at the bind, where the inline upload would have copied it.
    void add(Job job) {
        if(mode_==2)job.hash=upload_helper_hash(job.data,job.size);
        {std::lock_guard lock(mutex_);pending_.push_back(job);}
        ++pass_jobs_;pass_bytes_+=job.size;
        wake_.notify_one();
    }
    // Presenter, at the copy point (before anything of this pass is submitted): waits for the helper to end the pass's recording and submits
    // it on its own with a helper fence. Nothing when nothing was added. Throws on a recording or submit failure (the buffer goes back
    // unsubmitted). pool_bytes / pool_entries: the presenter's staging pool, for the log only.
    void finish(uint64_t pool_bytes,size_t pool_entries) {take(true,pool_bytes,pool_entries);}
    // Presenter, leaving a pass by an exception before the copy point: the recording is ended and its buffer goes back unsubmitted.
    void abandon() noexcept {try {if(pass_jobs_)take(false,0,0);} catch(...) {}}
private:
    struct Submitted {VkCommandBuffer buffer=VK_NULL_HANDLE;VkFence fence=VK_NULL_HANDLE;uint64_t bytes=0;};
    void take(bool submit,uint64_t pool_bytes,size_t pool_entries) {
        if(!pass_jobs_)return;
        const auto begin=std::chrono::steady_clock::now();
        VkCommandBuffer done=VK_NULL_HANDLE;
        std::string error;
        {
            std::unique_lock lock(mutex_);
            end_requested_=true;
            wake_.notify_one();
            done_.wait(lock,[&] {return ended_;});
            ended_=false;end_requested_=false;
            done=ended_buffer_;ended_buffer_=VK_NULL_HANDLE;
            error.swap(error_);
        }
        const uint64_t ns=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-begin).count());
        wait_ns_+=ns;max_wait_ns_=std::max(max_wait_ns_,ns);images_+=pass_jobs_;++passes_;
        const uint64_t bytes=pass_bytes_;
        pass_jobs_=0;pass_bytes_=0;
        if(!error.empty() || !submit || !done) {
            if(done) {std::lock_guard lock(state_mutex_);free_buffers_.push_back(done);}   // executable or reset: its next begin resets it
            if(!error.empty())throw Error(ErrorCode::recording,"native_texture_upload_helper: "+error);
            return;
        }
        VkFence fence=VK_NULL_HANDLE;
        {
            std::lock_guard lock(state_mutex_);
            if(!free_fences_.empty()) {fence=free_fences_.back();free_fences_.pop_back();}
        }
        if(!fence) {
            VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            if(vkCreateFence(device_,&info,nullptr,&fence)!=VK_SUCCESS) {
                std::lock_guard lock(state_mutex_);free_buffers_.push_back(done);
                throw Error(ErrorCode::creation,"native_texture_upload_helper: fence");
            }
            ++fences_;
        }
        VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        info.commandBufferCount=1;info.pCommandBuffers=&done;
        VkResult result;
        {std::lock_guard queue_lock(*queue_mutex_);result=vkQueueSubmit(queue_,1,&info,fence);}
        if(result!=VK_SUCCESS) {
            std::lock_guard lock(state_mutex_);free_buffers_.push_back(done);free_fences_.push_back(fence);
            check(result,ErrorCode::submit,"native_texture_upload_helper submit");
        }
        size_t outstanding;uint64_t outstanding_bytes;
        {
            std::lock_guard lock(state_mutex_);
            submitted_.push_back({done,fence,bytes});
            outstanding_bytes_+=bytes;
            outstanding=submitted_.size();outstanding_bytes=outstanding_bytes_;
        }
        // A leak shows early: the line is printed every 600 passes and whenever the outstanding submissions reach a new power of two past 8.
        const bool grew=outstanding>=8 && outstanding>=2*logged_outstanding_;
        if(grew)logged_outstanding_=outstanding;
        if(grew || passes_>=logged_passes_+600) {
            logged_passes_=passes_;
            std::fprintf(stderr,"native texture upload helper: mode=%u passes=%llu images=%llu (%llu MB, %llu regions) helper_ms=%.1f (%.1f us an image) "
                         "presenter_wait_ms=%.1f (max %.2f) outstanding=%zu (%.1f MB staged) buffers=%u fences=%u staging_pool=%.1f MB in %zu "
                         "verified=%llu mismatches=%llu\n",mode_,(unsigned long long)passes_,(unsigned long long)images_,
                         (unsigned long long)(bytes_.load(std::memory_order_relaxed)>>20),(unsigned long long)regions_.load(std::memory_order_relaxed),
                         double(record_ns_.load(std::memory_order_relaxed))/1e6,
                         images_?double(record_ns_.load(std::memory_order_relaxed))/1e3/double(images_):0.0,double(wait_ns_)/1e6,
                         double(max_wait_ns_)/1e6,outstanding,double(outstanding_bytes)/1048576.0,allocated_.load(std::memory_order_relaxed),fences_,
                         double(pool_bytes)/1048576.0,pool_entries,(unsigned long long)verified_.load(std::memory_order_relaxed),
                         (unsigned long long)mismatches_.load(std::memory_order_relaxed));
        }
    }
    // Helper: a buffer to begin - one whose submission's fence has signalled, one handed back unsubmitted, or a new one.
    VkCommandBuffer take_buffer() {
        {
            std::lock_guard lock(state_mutex_);
            for(size_t i=0;i<submitted_.size();) {
                if(vkGetFenceStatus(device_,submitted_[i].fence)==VK_SUCCESS) {
                    vkResetFences(device_,1,&submitted_[i].fence);
                    free_buffers_.push_back(submitted_[i].buffer);free_fences_.push_back(submitted_[i].fence);
                    outstanding_bytes_-=submitted_[i].bytes;
                    submitted_[i]=submitted_.back();submitted_.pop_back();
                } else ++i;
            }
            if(!free_buffers_.empty()) {const VkCommandBuffer b=free_buffers_.back();free_buffers_.pop_back();return b;}
        }
        VkCommandBufferAllocateInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        info.commandPool=pool_;info.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;info.commandBufferCount=1;
        VkCommandBuffer b=VK_NULL_HANDLE;
        check(vkAllocateCommandBuffers(device_,&info,&b),ErrorCode::creation,"texture upload helper command buffer");
        allocated_.fetch_add(1,std::memory_order_relaxed);
        return b;
    }
    // The inline loop's commands for one image: Plume's barrier to COPY_DEST (the image is new: UNDEFINED, stages NONE), the copy with
    // copyTextureRegion's regions (one per level and face), Plume's barrier to SHADER_READ for the graphics stages.
    void record(VkCommandBuffer cb,const Job& job) {
        if(mode_==2) {
            verified_.fetch_add(1,std::memory_order_relaxed);
            if(upload_helper_hash(job.data,job.size)!=job.hash) {
                const uint64_t n=mismatches_.fetch_add(1,std::memory_order_relaxed)+1;
                if(n<=8)std::fprintf(stderr,"native texture upload helper: verify MISMATCH %ux%u format=%u bytes=%zu (the payload changed between the bind "
                                     "and the helper's copy)\n",job.texture->width,job.texture->height,uint32_t(job.texture->format),job.size);
            }
        }
        upload(job.staging,job.data,job.size);
        const auto& t=*job.texture;
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcAccessMask=barrier.dstAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        barrier.image=job.image;
        barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,job.levels,0,job.layers};
        barrier.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_HOST_BIT,
                             0,0,nullptr,0,nullptr,1,&barrier);
        const bool compressed=t.format==TexturePacket::Format::bc1_rgba || t.format==TexturePacket::Format::bc3_rgba || t.format==TexturePacket::Format::bc5_unorm;
        const uint32_t block=job.block;
        regions_scratch_.clear();
        for(uint32_t level=0;level<=t.mips.size();++level) {
            const uint32_t level_width=level?t.mips[level-1].width:t.width;
            const uint32_t level_height=level?t.mips[level-1].height:t.height;
            const uint32_t level_row=level?t.mips[level-1].row_bytes:t.row_bytes;
            const uint64_t level_offset=level?t.mips[level-1].offset:0;
            const uint64_t face_bytes=uint64_t(level_row)*(compressed?(level_height+3)/4:level_height);
            const uint32_t row_width=compressed?(level_width+3)&~3u:level_width;
            for(uint32_t face=0;face<t.array_layers();++face) {
                VkBufferImageCopy region{};
                region.bufferOffset=level_offset+face*face_bytes;
                region.bufferRowLength=((row_width+block-1)/block)*block;
                region.bufferImageHeight=((level_height+block-1)/block)*block;
                region.imageSubresource.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT;   // sampled colour images only (created with NONE or CUBE)
                region.imageSubresource.baseArrayLayer=face;
                region.imageSubresource.layerCount=1;
                region.imageSubresource.mipLevel=level;
                region.imageExtent={level_width,level_height,1};
                regions_scratch_.push_back(region);
            }
        }
        vkCmdCopyBufferToImage(cb,job.staging->vk,job.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,uint32_t(regions_scratch_.size()),regions_scratch_.data());
        barrier.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;barrier.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_HOST_BIT,
                             VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT|graphics_stages_,0,0,nullptr,0,nullptr,1,&barrier);
        regions_.fetch_add(regions_scratch_.size(),std::memory_order_relaxed);
        bytes_.fetch_add(job.size,std::memory_order_relaxed);
    }
    void run() {
        VkCommandBuffer cb=VK_NULL_HANDLE;   // the pass's recording, begun at its first job
        std::string failure;                 // the pass's first recording failure (later jobs of the pass are dropped; the pass throws)
        std::vector<Job> jobs;
        for(;;) {
            bool end=false;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock,[&] {return stop_ || !pending_.empty() || (end_requested_ && !ended_);});
                if(stop_ && pending_.empty() && !(end_requested_ && !ended_))break;
                jobs.swap(pending_);
                end=end_requested_ && !ended_;   // every job the presenter added before asking is in `jobs` (same lock)
            }
            const auto begin=std::chrono::steady_clock::now();
            for(const auto& job:jobs) {
                if(!failure.empty())break;
                try {
                    if(!cb) {
                        cb=take_buffer();
                        VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
                        info.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                        check(vkBeginCommandBuffer(cb,&info),ErrorCode::recording,"texture upload helper begin");
                    }
                    record(cb,job);
                } catch(const std::exception& e) {failure=e.what();}
            }
            jobs.clear();
            VkCommandBuffer ended=VK_NULL_HANDLE;
            if(end && cb) {
                if(failure.empty() && vkEndCommandBuffer(cb)!=VK_SUCCESS)failure="end command buffer";
                if(!failure.empty())vkResetCommandBuffer(cb,0);   // handed back unsubmitted: initial state for its next begin
                ended=cb;cb=VK_NULL_HANDLE;
            }
            record_ns_.fetch_add(uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-begin).count()),
                                 std::memory_order_relaxed);
            if(end) {
                std::lock_guard lock(mutex_);
                ended_buffer_=ended;ended_=true;error_.swap(failure);failure.clear();
                done_.notify_one();
            }
        }
        if(cb)vkEndCommandBuffer(cb);
    }
    VkDevice device_=VK_NULL_HANDLE;
    VkQueue queue_=VK_NULL_HANDLE;
    std::mutex* queue_mutex_=nullptr;   // Plume's queue mutex: every vkQueueSubmit on the queue takes it
    VkCommandPool pool_=VK_NULL_HANDLE;
    uint32_t mode_=1;
    VkPipelineStageFlags graphics_stages_=0;
    std::thread thread_;
    std::mutex mutex_;                  // the job hand-off
    std::condition_variable wake_,done_;
    std::vector<Job> pending_;
    bool stop_=false,end_requested_=false,ended_=false;
    VkCommandBuffer ended_buffer_=VK_NULL_HANDLE;
    std::string error_;
    std::vector<VkBufferImageCopy> regions_scratch_;   // the helper's
    std::mutex state_mutex_;            // the buffers and fences: submitted (presenter) and recycled (helper)
    std::vector<Submitted> submitted_;
    std::vector<VkCommandBuffer> free_buffers_;
    std::vector<VkFence> free_fences_;
    uint64_t outstanding_bytes_=0;
    // presenter-side
    uint64_t pass_jobs_=0,pass_bytes_=0,passes_=0,images_=0,wait_ns_=0,max_wait_ns_=0,logged_passes_=0;
    size_t logged_outstanding_=4;
    uint32_t fences_=0;
    // either side
    std::atomic<uint64_t> record_ns_{0},regions_{0},bytes_{0},verified_{0},mismatches_{0};
    std::atomic<uint32_t> allocated_{0};
};
}
static bool native_raster_material_packet(const DrawPacket& packet) {
    return packet.abi==DrawPacket::Abi::scene_material_v1 &&
        ((packet.vertex_shader.source_hash==0x0C9C861F0B07F49Bull && packet.pixel_shader.source_hash==0xB3FCD145CDF460C1ull) ||
         (packet.vertex_shader.source_hash==0x5EF7D3976A2B9F53ull && packet.pixel_shader.source_hash==0x3A940D06F158F99Full) ||
         (packet.vertex_shader.source_hash==0x8ACF7AAA9CA51833ull && packet.pixel_shader.source_hash==0xB994B31B816FDB77ull) ||
         (packet.vertex_shader.source_hash==0x408CA39199C01041ull && packet.pixel_shader.source_hash==0x5C0F5EA40AFEE6CCull) ||
         (packet.vertex_shader.source_hash==0xBBD9FF1CA5D2A49Eull && packet.pixel_shader.source_hash==0x1A2B2C548832C4A5ull) ||
         is_refractive_material(packet));
}
// Whether a descriptor set layout has a range of this type at this shader binding. Plume's setters take the binding and look the slot up in the layout, and only assert that
// it is there (compiled out): a write into a slot of another type, or past the layout, reaches vkUpdateDescriptorSets as a descriptor write the driver dereferences through a
// null info pointer. The buffer writes check first, so a mismatch refuses the pass with a message instead of faulting the process.
static bool set_has_range(const RenderDescriptorSetDesc& desc,RenderDescriptorRangeType type,uint32_t binding) {
    for(uint32_t i=0;i<desc.descriptorRangesCount;++i)
        if(desc.descriptorRanges[i].binding==binding && desc.descriptorRanges[i].type==type)return true;
    return false;
}
static void admit_draw(const DrawPacket& packet) {
    for(const auto& texture:packet.textures)
        if(uint32_t(texture.format)>uint32_t(TexturePacket::Format::r32_float))
            throw Error(ErrorCode::unsupported,"Texture format storage is captured but native sampling is not implemented");
    // A missing-material checker packet has no material to admit: its family's texture rules (count, slot formats, constants shape) describe a material it
    // deliberately does not use, and refusing it here is what kept the checker off the very families that make a zone read as holes. validate_packet has
    // already checked its own shape (geometry, vertex buffer, both programs, no blend/alpha).
    if(packet.missing_material_checker) return;
    const bool scene_textured=packet.abi==DrawPacket::Abi::scene_textured_v1;
    const bool scene_world_textured=is_world_textured_packet(packet);
    const bool native_fog=packet.abi==DrawPacket::Abi::scene_fog_v1;
    const bool scene_fog=native_fog || (scene_textured && packet.stride==48);
    const bool scene_material=packet.abi==DrawPacket::Abi::scene_material_v1;
    const auto* ground=ground_material_spec(packet);
    const bool shadow_layered=is_shadow_layered_packet(packet);
    const auto shadow_offset=shadow_layered_layout(packet.vertex_shader.source_hash,packet.pixel_shader.source_hash).shadow_offset();
    const bool wide_material=is_wide_material_packet(packet);
    const bool wide_shadow_depth=is_wide_shadow_depth(packet.vertex_shader.source_hash,packet.pixel_shader.source_hash);
    // The translated vertex program's register bank is bound at the compact layout's binding 21. Under the wide layout (ground, wide materials, a shadow layer with nine or
    // more textures) index 21 is a sampler slot and the wide layout's own second bank, 33, is never written: the pass wrote a buffer descriptor into a sampler slot, and the
    // driver, handed a sampler write with no image info, faulted at address 0 (NVIDIA after eleven minutes of skating the center zone on the host, RADV after 28 seconds on the
    // Deck: runs soak-host-roam and soak-deck-roam; the sync build 98baea45 faults the same way, so it is older than the async presenter). Refused until the wide layout binds its bank.
    if(packet.vertex_register_image && (ground || wide_material || (shadow_layered && shadow_offset>=9)))
        throw Error(ErrorCode::unsupported,"Vertex register image under the wide descriptor layout");
    const bool scene_environment=scene_material && ((packet.vertex_shader.source_hash==0x0C9C861F0B07F49Bull &&
        (packet.pixel_shader.source_hash==0x2E359DDF8C8FB2F0ull||packet.pixel_shader.source_hash==0xB6CE960981B58CC2ull||(packet.pixel_shader.source_hash==0x1E9F04DCBABD7AE5ull||packet.pixel_shader.source_hash==0xB3FCD145CDF460C1ull)||packet.pixel_shader.source_hash==0x0D4F6E005F24DA71ull||packet.pixel_shader.source_hash==0xDD13F86BD7D13E4Cull)) || (packet.vertex_shader.source_hash==0x117ED964325D72C4ull &&
        packet.pixel_shader.source_hash==0x3ECAC3FBB31C94FAull) || (packet.vertex_shader.source_hash==0xACF273A52EE8AC9Aull &&
        (packet.pixel_shader.source_hash==0x103EE3B9F99A45FEull||packet.pixel_shader.source_hash==0x19F010CFC32DF232ull)) ||
        (packet.vertex_shader.source_hash==0xF660E2C6F8C25B8Cull&&packet.pixel_shader.source_hash==0x633E98AB4B7DC314ull) ||
        (packet.vertex_shader.source_hash==0x117ED964325D72C4ull&&packet.pixel_shader.source_hash==0xB6CC68F1C11CCFBEull) ||
        (packet.vertex_shader.source_hash==0x117ED964325D72C4ull&&(packet.pixel_shader.source_hash==0x289AC59C92E69231ull||packet.pixel_shader.source_hash==0x227EEA26D1AC808Dull)) ||
        is_cross_lit_material(packet.vertex_shader.source_hash,packet.pixel_shader.source_hash) || (four_uv_material_texture_count(packet.vertex_shader.source_hash,packet.pixel_shader.source_hash)!=0) || (five_uv_material_texture_count(packet.vertex_shader.source_hash,packet.pixel_shader.source_hash)!=0) ||
        (packet.vertex_shader.source_hash==0xEF0E19B166E9EA75ull&&(packet.pixel_shader.source_hash==0xAA31CCA7AFF6A6C5ull||packet.pixel_shader.source_hash==0xD58BE2A06833FAE1ull)) ||
        (packet.vertex_shader.source_hash==0x73FCB3D9A8812F27ull&&(packet.pixel_shader.source_hash==0x37786BDB18089489ull||packet.pixel_shader.source_hash==0x3F8DC5BC2BA7E98Eull)) || is_refractive_material(packet) || wide_material ||
        (packet.vertex_shader.source_hash==0xDF1F771CD4F2F5B3ull&&packet.pixel_shader.source_hash==0x9BF00102BA5646B6ull));
    const bool gameplay_lit=scene_material && packet.vertex_shader.source_hash==0xACF273A52EE8AC9Aull &&
        (packet.pixel_shader.source_hash==0x103EE3B9F99A45FEull||packet.pixel_shader.source_hash==0x19F010CFC32DF232ull);
    const bool late_material=scene_material && packet.vertex_shader.source_hash==0x163FF9EE2835ADADull &&
        packet.pixel_shader.source_hash==0x61C1D654D2652D28ull;
    const bool late_environment=scene_material && packet.vertex_shader.source_hash==0x0C9C861F0B07F49Bull &&
        packet.pixel_shader.source_hash==0x31D59E40C95A7A55ull;
    const bool shadow_composite=scene_material && packet.vertex_shader.source_hash==0x12BC3257E2AF3736ull &&
        packet.pixel_shader.source_hash==0x326FD5E95C5B994Dull;
    const bool compact_lit=scene_material && packet.vertex_shader.source_hash==0x1A807CB5CAF9350Eull &&
        packet.pixel_shader.source_hash==0xB6CE960981B58CC2ull;
    const bool simple_lit=scene_material && packet.vertex_shader.source_hash==0x7AA3E7438F0570A9ull &&
        (packet.pixel_shader.source_hash==0xC7D3012D35182136ull||packet.pixel_shader.source_hash==0xDB8B041AD72C44A9ull);
    const bool scene_atmosphere=packet.abi==DrawPacket::Abi::scene_atmosphere_v1;
    // A translated pair admitted on its own form: guest memory, guest constants
    // and the program's own texture list, with no vertex layout to validate.
    const bool translated=packet.abi==DrawPacket::Abi::scene_translated_v1;
    const bool postfx=packet.abi==DrawPacket::Abi::postfx_downsample_v1;
    const bool presentation_gamma=postfx && packet.draw_id>=188 && packet.draw_id<=4096 && packet.samples==1 &&
        packet.stride==24 && packet.textures.size()==2 && packet.pixel_constants.empty();
    const bool scene_color=packet.abi==DrawPacket::Abi::scene_color_v1;
    const bool scene_depth=packet.abi==DrawPacket::Abi::scene_depth_v1;
    const bool scene_depth_textured_v2=packet.abi==DrawPacket::Abi::scene_depth_textured_v2;
    const bool scene_depth_textured=packet.abi==DrawPacket::Abi::scene_depth_textured_v1 || scene_depth_textured_v2;
    const bool dual_ui=packet.abi==DrawPacket::Abi::ui_dual_fixture_v1 ||
        (packet.abi==DrawPacket::Abi::retail_ui_v1 && packet.vertex_shader.source_hash==0x8AD8A17EC2D63185ull);
    const bool ui=dual_ui || packet.abi==DrawPacket::Abi::ui_dd_fixture_v1 || packet.abi==DrawPacket::Abi::retail_ui_v1;
    const bool fullscreen_color=packet.abi==DrawPacket::Abi::authored_color_v1 && packet.samples==2 && packet.draw_id==200 &&
        packet.stride==28 && packet.vertex_shader.source_hash==0x0A6D1DD7767FDF27ull &&
        packet.pixel_shader.source_hash==0x2E372EA28CC404B7ull;
    if(packet.abi==DrawPacket::Abi::retail_ui_v1 &&
       (packet.vertex_shader.source_hash!=(dual_ui?0x8AD8A17EC2D63185ull:0xDD3D2FB34BD5D585ull) ||
        packet.pixel_shader.source_hash!=(dual_ui?0xC58F737150D97311ull:0x9567C79307ACC6F5ull) ||
        packet.vertex_shader.source_words.size()!=(dual_ui?45u:39u) || packet.pixel_shader.source_words.size()!=(dual_ui?27u:15u)))
        throw Error(ErrorCode::unsupported,"Retail packet is outside the audited UI shader pairs");
    if((!ui && !translated && !scene_textured && !native_fog && !scene_material && !scene_atmosphere && !postfx && !scene_color && !scene_depth && !scene_depth_textured && packet.samples!=1 && !fullscreen_color) ||
       (dual_ui?packet.pixel_constants.size()!=256:(!scene_material && !translated && !postfx && !scene_world_textured && !native_fog && !packet.pixel_constants.empty())) || !packet.vertex_shader.specialization.empty() ||
       !packet.pixel_shader.specialization.empty() ||
       (!ui && !translated && !scene_textured && !native_fog && !scene_material && !scene_atmosphere && !postfx && !scene_color && !scene_depth && !scene_depth_textured && (!packet.textures.empty() || !packet.vertex_constants.empty() || packet.alpha_test)))
        throw Error(ErrorCode::unsupported,"Packet operation is not implemented by the native backend");
    // A program with no texture fetch is a translated pair too: the sky's scattering (D29F793A3627368F/12F19B8755C3166E) draws from constants
    // alone, and requiring a texture refused it on every frame (15684 on tour9), leaving the sky to the fog's colour.
    if(translated && (packet.vertex_constants.empty() || packet.pixel_constants.empty() ||
       packet.fetch_size()!=192 || packet.system_constants.size()!=128 ||
       packet.stride!=0 || !packet.guest_vertices || packet.texture_bindings.size()!=packet.textures.size()))
        throw Error(ErrorCode::unsupported,"Unsupported translated scene packet");
    if(native_fog && packet.alpha_test && packet.alpha_compare!=DrawPacket::Compare::greater)
        throw Error(ErrorCode::unsupported,"Native fog alpha comparison");
    if(scene_color && (packet.samples!=2 || (packet.stride!=28 && packet.stride!=32) || !packet.textures.empty() ||
       !packet.vertex_constants.empty() || !packet.pixel_constants.empty() ||
       (packet.alpha_test && packet.alpha_compare!=DrawPacket::Compare::greater) || packet.blend))
        throw Error(ErrorCode::unsupported,"Unsupported color scene packet");
    if(scene_depth && ((packet.samples!=1 && packet.samples!=2) || packet.stride!=28 || !packet.textures.empty() ||
       !packet.vertex_constants.empty() || !packet.pixel_constants.empty() || packet.alpha_test || packet.blend ||
       packet.color_write_mask!=0 || !packet.depth_test || !packet.depth_write))
        throw Error(ErrorCode::unsupported,"Unsupported depth scene packet");
    if(scene_depth_textured && ((packet.samples!=1 && packet.samples!=2) || packet.stride!=20 || packet.textures.size()!=1 ||
       !packet.vertex_constants.empty() || !packet.pixel_constants.empty() || packet.blend ||
       packet.color_write_mask!=0 || !packet.depth_test || !packet.depth_write))
        throw Error(ErrorCode::unsupported,"Unsupported textured depth scene packet");
    if(scene_depth_textured_v2 && (!packet.alpha_test || packet.alpha_compare!=DrawPacket::Compare::greater))
        throw Error(ErrorCode::unsupported,"Textured depth alpha comparison is not the captured GREATER operation");
    if(packet.abi==DrawPacket::Abi::scene_depth_textured_v1 && packet.alpha_test)
        throw Error(ErrorCode::unsupported,"Legacy textured depth packet unexpectedly enables alpha state");
    if(scene_textured && ((packet.samples!=1 && packet.samples!=2) || packet.stride!=(scene_fog?48u:28u) || packet.textures.size()!=1 ||
       !packet.vertex_constants.empty() || packet.pixel_constants.size()!=(scene_world_textured?1u:0u) ||
       (packet.alpha_test && packet.alpha_compare!=DrawPacket::Compare::greater)))
        throw Error(ErrorCode::unsupported,"Unsupported textured scene packet");
    if(scene_atmosphere && (packet.samples!=2 || packet.stride!=36 || packet.textures.size()!=2 ||
       !packet.vertex_constants.empty() || !packet.pixel_constants.empty() ||
       (packet.alpha_test && packet.alpha_compare!=DrawPacket::Compare::greater)))
        throw Error(ErrorCode::unsupported,"Unsupported atmosphere scene packet");
    const bool postfx_modulate=postfx && !packet.pixel_constants.empty();
    // The colour-correction program consumes three vec4 constants
    // (m_ColorTransform0..2, decomp 0x8233F880). Its captured domain is one
    // RGBA8 texture and no blending; every other three-constant shape stays
    // outside the admitted packet domain.
    const bool postfx_color_grade=postfx && packet.pixel_shader.source_hash==0x946979CF1B08E7E3ull &&
        packet.pixel_constants.size()==3 && packet.textures.size()==1 && !packet.blend;
    if(postfx && ((packet.samples!=1 && packet.samples!=2) || packet.stride!=24 || packet.textures.empty() || packet.textures.size()>2 ||
       !packet.vertex_constants.empty() || (packet.pixel_constants.size()>2 && !postfx_color_grade) || packet.alpha_test ||
       (packet.textures.size()==2 && packet.pixel_constants.size()!=2 && !presentation_gamma) ||
       (packet.samples==2 && (packet.textures.size()!=1 || !packet.pixel_constants.empty() || packet.blend ||
                             packet.textures[0].width!=packet.width || packet.textures[0].height!=packet.height)) ||
       (packet.blend && !postfx_modulate) ||
       packet.depth_test || packet.depth_write || packet.color_write_mask!=15)) {
        // Diagnostic detail is temporary until the live shape is confirmed.
        const bool shader_color=packet.pixel_shader.source_hash==0x946979CF1B08E7E3ull;
        std::cerr<<"postfx admission: frame="<<packet.frame_id<<" order="<<packet.draw_id
            <<" samples="<<packet.samples<<" stride="<<packet.stride
            <<" textures="<<packet.textures.size()
            <<" vconst="<<packet.vertex_constants.size()
            <<" pconst="<<packet.pixel_constants.size()
            <<" blend="<<(packet.blend?1:0)<<" alpha="<<(packet.alpha_test?1:0)
            <<" depth="<<(packet.depth_test?1:0)<<(packet.depth_write?"w":"")
            <<" mask="<<packet.color_write_mask
            <<" hash="<<std::hex<<packet.pixel_shader.source_hash<<std::dec
            <<" color_grade="<<(postfx_color_grade?1:0)<<'\n';
        throw Error(ErrorCode::unsupported,"Unsupported postfx downsample packet");
    }
    // The register-image form carries no CPU clip position and no hand-authored
    // vertex layout, so it is checked as its own shape rather than against the
    // families below: a whole number of vec4s, a full guest register bank on
    // both sides, and at least one bound texture.
    if(packet.vertex_register_image && (packet.samples!=2 || packet.stride%16 || packet.stride<16 || packet.stride>64*16 ||
       packet.vertex_constants.size()!=256 || packet.pixel_constants.size()!=256 || packet.textures.empty() ||
       packet.vertex_shader.spirv.empty() || packet.pixel_shader.spirv.empty() ||
       (packet.alpha_test && packet.alpha_compare!=DrawPacket::Compare::greater))) {
        std::ostringstream message;
        message<<"Unsupported vertex register image packet: order="<<packet.draw_id
            <<" vs="<<std::hex<<std::setw(16)<<std::setfill('0')<<packet.vertex_shader.source_hash
            <<" ps="<<std::setw(16)<<packet.pixel_shader.source_hash<<std::dec
            <<" stride="<<packet.stride<<" textures="<<packet.textures.size()
            <<" samples="<<packet.samples;
        throw Error(ErrorCode::unsupported,message.str());
    }
    if(scene_material && !packet.vertex_register_image && ((wide_shadow_depth?packet.samples!=1:packet.samples!=2) || (ground?packet.stride!=sizeof(GroundVertex):wide_material?packet.stride!=148:shadow_layered?packet.stride!=sizeof(ShadowLayeredVertex):(packet.stride!=44 && packet.stride!=68 && packet.stride!=84 && packet.stride!=148)) ||
       (ground?packet.textures.size()!=ground->asset_textures+2:shadow_layered ? (packet.textures.size()!=shadow_offset+2 || packet.textures[shadow_offset].format!=TexturePacket::Format::d24fs8_bits || packet.textures[shadow_offset+1].format!=TexturePacket::Format::d24fs8_bits) :scene_environment ? packet.textures.size()!=((packet.pixel_shader.source_hash==0x633E98AB4B7DC314ull||(packet.pixel_shader.source_hash==0x289AC59C92E69231ull||packet.pixel_shader.source_hash==0x227EEA26D1AC808Dull)||is_refractive_material(packet))?4u:wide_material?wide_material_texture_count(packet.vertex_shader.source_hash,packet.pixel_shader.source_hash):five_uv_material_texture_count(packet.vertex_shader.source_hash,packet.pixel_shader.source_hash)?five_uv_material_texture_count(packet.vertex_shader.source_hash,packet.pixel_shader.source_hash):four_uv_material_texture_count(packet.vertex_shader.source_hash,packet.pixel_shader.source_hash)?four_uv_material_texture_count(packet.vertex_shader.source_hash,packet.pixel_shader.source_hash):(packet.pixel_shader.source_hash==0x0D4F6E005F24DA71ull||(packet.pixel_shader.source_hash==0x37786BDB18089489ull||packet.pixel_shader.source_hash==0x3F8DC5BC2BA7E98Eull))?7u:(packet.pixel_shader.source_hash==0xAA31CCA7AFF6A6C5ull||packet.pixel_shader.source_hash==0xD58BE2A06833FAE1ull)?4u:packet.pixel_shader.source_hash==0xDD13F86BD7D13E4Cull?6u:(gameplay_lit||(packet.pixel_shader.source_hash==0x1E9F04DCBABD7AE5ull||packet.pixel_shader.source_hash==0xB3FCD145CDF460C1ull)||is_cross_lit_material(packet.vertex_shader.source_hash,packet.pixel_shader.source_hash))?5u:(packet.vertex_shader.source_hash==0xDF1F771CD4F2F5B3ull&&packet.pixel_shader.source_hash==0x9BF00102BA5646B6ull)?1u:3u) : shadow_composite ? packet.textures.size()!=2 : (late_material||late_environment) ? packet.textures.size()!=8 : (compact_lit||simple_lit) ? (
       packet.textures.size()!=8 ||
       (packet.textures[0].format!=TexturePacket::Format::bc1_rgba && packet.textures[0].format!=TexturePacket::Format::bc3_rgba) ||
       (packet.textures[1].format!=TexturePacket::Format::bc1_rgba && packet.textures[1].format!=TexturePacket::Format::bc3_rgba) ||
       (packet.textures[2].format!=TexturePacket::Format::bc1_rgba && packet.textures[2].format!=TexturePacket::Format::bc3_rgba) ||
       (simple_lit && packet.textures[3].format!=TexturePacket::Format::bc1_rgba && packet.textures[3].format!=TexturePacket::Format::bc3_rgba) ||
       packet.textures[6].format!=TexturePacket::Format::d24fs8_bits ||
       packet.textures[7].format!=TexturePacket::Format::d24fs8_bits) : (
       packet.textures.size()<6 || packet.textures.size()>8 ||
       packet.textures[0].format!=TexturePacket::Format::bc5_unorm ||
       (packet.textures[1].format!=TexturePacket::Format::bc1_rgba &&
        packet.textures[1].format!=TexturePacket::Format::bc3_rgba) ||
       (packet.textures[2].format!=TexturePacket::Format::bc1_rgba &&
        packet.textures[2].format!=TexturePacket::Format::bc3_rgba) ||
       // Index 3 took only bc1 while indices 1 and 2 beside it take bc1 or bc3, and the
       // materials that reach here bind bc3 there - `formats=[3,1,1,2,1,2,4,4]` is one of them.
       // The same kind of colour map, and the same odd-one-out the adapter's positional check
       // had before it was widened: the narrow term reads the guest's choice of block
       // compression as a family violation.
       (packet.textures[3].format!=TexturePacket::Format::bc1_rgba &&
        packet.textures[3].format!=TexturePacket::Format::bc3_rgba) ||
       packet.textures[packet.textures.size()-2].format!=TexturePacket::Format::d24fs8_bits ||
       packet.textures.back().format!=TexturePacket::Format::d24fs8_bits)) ||
       packet.vertex_constants.size()!=256 || packet.pixel_constants.size()!=256 ||
       (packet.alpha_test && packet.alpha_compare!=DrawPacket::Compare::greater)))
    {
        std::ostringstream message;
        message<<"Unsupported material scene packet: order="<<packet.draw_id
            <<" vs="<<std::hex<<std::setw(16)<<std::setfill('0')<<packet.vertex_shader.source_hash
            <<" ps="<<std::setw(16)<<packet.pixel_shader.source_hash<<std::dec
            <<" samples="<<packet.samples<<" stride="<<packet.stride
            <<" textures="<<packet.textures.size()
            <<" vertex_constants="<<packet.vertex_constants.size()
            <<" pixel_constants="<<packet.pixel_constants.size()
            <<" alpha_test="<<packet.alpha_test
            <<" alpha_compare="<<uint32_t(packet.alpha_compare)
            // The formats, in order. The condition above is positional - slot 3 must be a bc1
            // colour map and the last two must be the cascades - and a message that names only
            // the count cannot say which slot carried what.
            <<" formats=[";
        for(size_t index=0;index<packet.textures.size();++index)
            message<<(index?",":"")<<uint32_t(packet.textures[index].format);
        message<<"]";
        throw Error(ErrorCode::unsupported,message.str());
    }
    if(ground) for(size_t index=0;index<packet.textures.size();++index) {
        const auto format=packet.textures[index].format;
        const bool normal=ground->normal_asset_mask&(1u<<index);
        const bool cube=ground->cube_asset_mask&(1u<<index);
        // The dual-layer blend weight is sampled from only the red channel.
        // Retail assets use both BC1 and BC5 storage for that slot.
        const bool dual_layer_weight=packet.vertex_shader.source_hash==0xD8A7C6C9422B5728ull &&
            (packet.pixel_shader.source_hash==0xCA7AD8EAB515B691ull ||
             packet.pixel_shader.source_hash==0xD9F534C4C36B03E2ull) && index==6;
        // Exact hillside CA58 and D9F5 packets bind a 512x512 RGBA8 lightmap
        // at their respective tf9/tf7 slots. Other assets retain their rules.
        const bool rgba8_lightmap=
            (packet.vertex_shader.source_hash==0x59529EEA22EB82BEull &&
             packet.pixel_shader.source_hash==0xCA585AB18310A237ull && index==9) ||
            (packet.vertex_shader.source_hash==0xD8A7C6C9422B5728ull &&
             packet.pixel_shader.source_hash==0xD9F534C4C36B03E2ull && index==7);
        if(index<ground->asset_textures && (packet.textures[index].dimension==TexturePacket::Dimension::cube)!=cube)
            throw Error(ErrorCode::unsupported,"Ground material texture dimension");
        if(index>=ground->asset_textures?format!=TexturePacket::Format::d24fs8_bits:
           normal?format!=TexturePacket::Format::bc5_unorm:
            (format!=TexturePacket::Format::bc1_rgba && format!=TexturePacket::Format::bc3_rgba &&
            !(cube && format==TexturePacket::Format::rgba8) &&
            !(dual_layer_weight && format==TexturePacket::Format::bc5_unorm) &&
            !(rgba8_lightmap && format==TexturePacket::Format::rgba8))) {
            std::ostringstream message;
            message<<"Ground material texture format: order="<<packet.draw_id
                <<" vs="<<std::hex<<std::setw(16)<<std::setfill('0')<<packet.vertex_shader.source_hash
                <<" ps="<<std::setw(16)<<packet.pixel_shader.source_hash<<std::dec
                <<" texture="<<index<<" format="<<uint32_t(format)
                <<" normal="<<normal<<" assets="<<ground->asset_textures;
            throw Error(ErrorCode::unsupported,message.str());
        }
    }
    if(scene_material && !scene_environment && !ground && !shadow_layered) for(size_t index=4;index+2<packet.textures.size();++index)
        if(packet.textures[index].format!=TexturePacket::Format::bc1_rgba &&
           packet.textures[index].format!=TexturePacket::Format::bc3_rgba)
            throw Error(ErrorCode::unsupported,"Unsupported optional material texture format");
    if(ui && (packet.stride!=(dual_ui?36u:28u) ||
              packet.textures.size()!=(dual_ui?2u:1u) || packet.vertex_constants.size()!=256 ||
              (packet.alpha_test && packet.alpha_compare!=DrawPacket::Compare::greater)))
        throw Error(ErrorCode::unsupported,"Unsupported UI shader pair, constants, texture count or alpha comparison");
}
// Upload buffers, descriptor sets and samplers are recycled rather than created per draw: each creation is a driver allocation, and a
// pass creates on the order of a hundred of them. A recycled buffer or set returns to its pool when its draw resources are destroyed,
// which is after the pass's completion fence (render_pass waits on it before the draws go). Samplers are immutable and keyed by their
// state, so they live for the session.
// A number naming one owner of a GPU resource for the whole session (a resident texture entry, a pooled buffer): never reused, so a cache
// keyed by serials cannot match a later object at a recycled address or handle (native_translated_sets_persistent).
inline uint64_t new_resource_serial() {static std::atomic<uint64_t> next{1};return next.fetch_add(1,std::memory_order_relaxed);}
struct BufferPool {
    struct Entry {uint32_t kind=0; uint64_t capacity=0; std::unique_ptr<RenderBuffer> buffer; uint64_t serial=0;};
    std::vector<Entry> entries;
    uint64_t bytes=0;
};
struct BufferRecycler {
    BufferPool* pool=nullptr;
    uint32_t kind=0;
    uint64_t capacity=0;
    uint64_t serial=0;   // the buffer's, kept while it is pooled and rented again
    void operator()(RenderBuffer* buffer) const {
        constexpr size_t max_entries=1024;
        // 64 MB. Raised to 384 MB (so the Deck's ~20 MB pass arenas would be reused and keep their identity), the Deck title faulted at its
        // zone load every run (guest read of 0x0000000C at 0x82359E90): the pooled buffers count against its memory cap.
        constexpr uint64_t max_bytes=64ull<<20;
        if(pool && pool->entries.size()<max_entries && pool->bytes+capacity<=max_bytes) {
            pool->entries.push_back({kind,capacity,std::unique_ptr<RenderBuffer>(buffer),serial});
            pool->bytes+=capacity;
        } else delete buffer;
    }
};
using RecycledBuffer=std::unique_ptr<RenderBuffer,BufferRecycler>;
using SetLayout=std::vector<std::array<uint32_t,4>>;
// Free descriptor sets by the hash of the layout they serve. A set is expensive to make: Plume gives each one its own layout object and its own descriptor pool, three
// driver objects. The pool was a 1,024-entry vector scanned and erased from the middle on every rent, so a pass of a couple of thousand draws (a heavy zone) made a
// thousand fresh sets each pass and a rent was a scan of a thousand layouts: the descriptor phase grew much faster than the draw count on the Deck.
// Now a rent is a bucket lookup and a pop, and the pool keeps enough sets for the biggest pass.
struct SetPool {
    struct Entry {SetLayout layout; std::unique_ptr<RenderDescriptorSet> set;};
    std::unordered_map<uint64_t,std::vector<Entry>> free_sets;
    size_t count=0;
    static constexpr size_t max_sets=6144;
};
inline uint64_t set_layout_hash(const SetLayout& layout) {
    uint64_t hash=14695981039346656037ull^uint64_t(layout.size());
    for(const auto& range:layout) {
        uint64_t word;std::memcpy(&word,range.data(),8);hash=(hash^word)*0x9E3779B97F4A7C15ull;hash^=hash>>29;
        std::memcpy(&word,range.data()+2,8);hash=(hash^word)*0x9E3779B97F4A7C15ull;hash^=hash>>29;
    }
    return hash;
}
struct SetRecycler {
    SetPool* pool=nullptr;
    SetLayout layout;
    uint64_t hash=0;
    void operator()(RenderDescriptorSet* set) const {
        if(pool && pool->count<SetPool::max_sets) {
            pool->free_sets[hash].push_back({layout,std::unique_ptr<RenderDescriptorSet>(set)});
            ++pool->count;
        } else delete set;
    }
};
using RecycledSet=std::unique_ptr<RenderDescriptorSet,SetRecycler>;
// The layout a set serves: each range's type, binding, count and immutable sampler, then the boundless flags.
SetLayout set_layout(const RenderDescriptorSetDesc& desc) {
    SetLayout layout;
    for(uint32_t i=0;i<desc.descriptorRangesCount;++i) {
        const auto& range=desc.descriptorRanges[i];
        layout.push_back({uint32_t(range.type),range.binding,range.count,range.immutableSampler?1u:0u});
    }
    layout.push_back({desc.lastRangeIsBoundless?1u:0u,desc.boundlessRangeSize,0u,0u});
    return layout;
}
// native_arena_host_memory: Plume asks VMA for an UPLOAD buffer as AUTO + sequential write, and for a buffer the GPU reads VMA then prefers
// device-local host-visible memory - the 256 MB BAR window, so every byte the presenter writes into the pass arena crosses PCIe as it is
// written. This rebuilds the buffer in host memory (write-combined system RAM) under the same Plume object: the CPU writes at memory speed and
// the GPU reads it over PCIe when it draws. Plume's destructor frees whatever vk/allocation hold, so the swap needs nothing else.
void place_in_host_memory(RenderBuffer* buffer,VkBufferUsageFlags usage) {
    auto* vulkan=static_cast<VulkanBuffer*>(buffer);
    if(!vulkan || vulkan->vk==VK_NULL_HANDLE)return;
    if(vulkan->device->capabilities.bufferDeviceAddress)usage|=VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    VkBufferCreateInfo info{};
    info.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;info.size=vulkan->desc.size;info.usage=usage;info.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
    VmaAllocationCreateInfo create{};
    create.usage=VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
    create.flags=VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
    create.requiredFlags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    VkBuffer vk=VK_NULL_HANDLE;VmaAllocation allocation=VK_NULL_HANDLE;VmaAllocationInfo allocation_info{};
    if(vmaCreateBuffer(vulkan->device->allocator,&info,&create,&vk,&allocation,&allocation_info)!=VK_SUCCESS)return;   // keeps Plume's own
    vmaDestroyBuffer(vulkan->device->allocator,vulkan->vk,vulkan->allocation);
    vulkan->vk=vk;vulkan->allocation=allocation;vulkan->allocationInfo=allocation_info;
}
template<class Create> RecycledBuffer rent_buffer(BufferPool& pool,uint32_t kind,uint64_t bytes,Create&& create) {
    for(auto it=pool.entries.begin();it!=pool.entries.end();++it) {
        if(it->kind==kind && it->capacity>=bytes && it->capacity<=2*bytes+16384) {
            const uint64_t capacity=it->capacity,serial=it->serial;
            auto buffer=std::move(it->buffer);
            pool.bytes-=capacity;
            pool.entries.erase(it);
            return RecycledBuffer(buffer.release(),BufferRecycler{&pool,kind,capacity,serial});
        }
    }
    return RecycledBuffer(create().release(),BufferRecycler{&pool,kind,bytes,new_resource_serial()});
}
template<class Create> RecycledSet rent_set(SetPool& pool,const RenderDescriptorSetDesc& desc,Create&& create) {
    auto layout=set_layout(desc);
    const uint64_t hash=set_layout_hash(layout);
    if(const auto bucket=pool.free_sets.find(hash);bucket!=pool.free_sets.end()) {
        auto& entries=bucket->second;
        for(size_t k=entries.size();k-- >0;) {
            if(entries[k].layout!=layout)continue;
            auto set=std::move(entries[k].set);
            if(k+1!=entries.size())entries[k]=std::move(entries.back());
            entries.pop_back();
            --pool.count;
            return RecycledSet(set.release(),SetRecycler{&pool,std::move(layout),hash});
        }
    }
    return RecycledSet(create().release(),SetRecycler{&pool,std::move(layout),hash});
}
constexpr uint64_t align_up(uint64_t value,uint64_t alignment) {return (value+alignment-1)&~(alignment-1);}
// A resident half's drop epoch, unique in the process: a slot stamped by one session (on a decode or fetch block a converter memo keeps)
// can never match a half of another session, whose epochs would otherwise restart at the same numbers.
uint64_t fresh_resident_epoch() {static std::atomic<uint64_t> next{1};return next.fetch_add(1,std::memory_order_relaxed);}
// native_template_presenter_state: what the presenter resolved for a draw
// template's persistent packets (DrawPacket::template_state names it) - the binding memo, the pipeline bundle and where the template's system
// block is resident - so a frame-to-frame hit takes them without memo_by_binding's and pipeline_by_id's lookups and without the system block's
// ring copy. Every entry is used only while the stamps it was made under still hold, and those are the id path's own: the session, the memo
// table's generation and the packet's interned binding id and generation (then the memo's own staleness, resolve epoch, set and summary, as
// the id path checks them); the pipeline cache's generation, the packet's pipeline id and generation and the composer's live words; the
// resident half's epoch and the block's param-gen words. `owner` keeps the entries to the template that holds the index.
// Read and written by the presenter thread only (the pass helpers read it while the presenter waits for them); the converters only take and
// return indices, moving `owners` as an index changes hands. Weak only: a raw memo pointer, a weak bundle reference and a ring
// offset - never a texture, stream or index snapshot.
struct alignas(64) TemplatePresenterState {
    // Line 0: the lean plan's lookups.
    void* memo=nullptr;                 // Impl::BindingMemo
    uint64_t session=0;                 // Impl::session_serial the entries were made in (0: none)
    uint64_t memo_generation=0;         // binding_memo_generation when `memo` was taken
    uint32_t owner=0;                   // `owners` when the entries were made
    uint32_t binding_id=0,binding_generation=0;
    uint32_t pipeline_id=0,pipeline_generation=0;
    std::weak_ptr<void> bundle;         // Impl::PipelineBundle
    // Line 1: the pipeline's live words and the resident system block.
    uint64_t pipeline_cache_generation=0;   // translated_pipeline_generation when `bundle` was taken
    std::array<uint32_t,4> live{};
    uint64_t system_offset=0,system_epoch=0;    // the resident copy (epoch 0: none)
    std::array<uint32_t,2> system_param_gen{};  // the param-gen words that copy holds
    uint32_t system_bytes=0;
    std::atomic<uint32_t> owners{0};    // moved by acquire_template_presenter_state each time the index changes hands
};
namespace {
// The state table: chunks made on first need and never freed (a stale index names valid memory); indices recycled through a free list.
// 0 is "none". Bounded well past native_template_bodies' slot cap (a template takes an index only with its first slot).
constexpr uint32_t kTemplateStateChunk=1024,kTemplateStateChunks=64;
struct TemplateStateTable {
    std::mutex mutex;
    std::vector<uint32_t> free;
    uint32_t next=1;
    std::array<std::atomic<TemplatePresenterState*>,kTemplateStateChunks> chunks{};
};
TemplateStateTable& template_state_table() {static auto* table=new TemplateStateTable();return *table;}   // never destroyed
inline TemplatePresenterState* template_presenter_state(uint32_t index) {
    return template_state_table().chunks[index/kTemplateStateChunk].load(std::memory_order_acquire)+index%kTemplateStateChunk;
}
}
uint32_t acquire_template_presenter_state() noexcept {
    try {
        auto& table=template_state_table();
        std::lock_guard lock(table.mutex);
        uint32_t index=0;
        if(!table.free.empty()) {index=table.free.back();table.free.pop_back();}
        else {
            if(table.next>=kTemplateStateChunk*kTemplateStateChunks)return 0;
            index=table.next;
            auto& chunk=table.chunks[index/kTemplateStateChunk];
            if(!chunk.load(std::memory_order_relaxed))chunk.store(new TemplatePresenterState[kTemplateStateChunk],std::memory_order_release);
            ++table.next;
        }
        // A new owner: the entries the last one left are never used (their `owner` no longer matches). The template's packets reach the
        // presenter through the frame's hand-off, after this.
        template_presenter_state(index)->owners.fetch_add(1,std::memory_order_relaxed);
        return index;
    } catch(...) {
        return 0;
    }
}
void release_template_presenter_state(uint32_t index) noexcept {
    if(index==0)return;
    try {
        auto& table=template_state_table();
        std::lock_guard lock(table.mutex);
        table.free.push_back(index);
    } catch(...) {}   // lost to the table: one fewer index
}
// native_texture_preupload: the textures native_texture_preconvert's replay prepared during a load screen,
// offered to the presenter (any thread), which makes and uploads their images in load-screen passes (RenderSession::Impl::preupload_pass).
namespace {
struct PreuploadOffers {
    struct Offer {
        std::chrono::steady_clock::time_point at;
        TexturePacket meta;   // without its payload reference: an offer never pins the CPU cache's snapshot
        std::weak_ptr<const std::vector<uint8_t>> payload;
    };
    std::mutex mutex;
    std::deque<Offer> queue;
    std::atomic<bool> wanted{false};   // a session with the lever on is open
    std::atomic<uint64_t> offered{0},overflow{0};
};
PreuploadOffers& preupload_offers() {static auto* offers=new PreuploadOffers();return *offers;}   // never destroyed
}
bool texture_preupload_wanted() noexcept {return preupload_offers().wanted.load(std::memory_order_relaxed);}
void offer_texture_preupload(std::vector<TexturePacket> textures) {
    auto& offers=preupload_offers();
    if(!offers.wanted.load(std::memory_order_relaxed) || textures.empty())return;
    const auto now=std::chrono::steady_clock::now();
    std::lock_guard lock(offers.mutex);
    for(auto& t:textures) {
        if(!t.shared_rgba)continue;
        if(offers.queue.size()>=8192u) {offers.queue.pop_front();offers.overflow.fetch_add(1,std::memory_order_relaxed);}
        PreuploadOffers::Offer offer;
        offer.at=now;offer.payload=t.shared_rgba;
        t.shared_rgba.reset();t.rgba.clear();
        offer.meta=std::move(t);
        offers.queue.push_back(std::move(offer));
    }
    offers.offered.fetch_add(textures.size(),std::memory_order_relaxed);
}
// native_lean_pipeline_ids: the words the composer may still rewrite in a translated packet after its pipeline id was interned (cull, depth bias,
// samples), which the presenter adds to the id as it finds the bundle (pipeline_by_id's key, and native_template_presenter_state's stamp).
inline std::array<uint32_t,4> lean_live_words(const DrawPacket& p) {
    return {uint32_t(p.cull_back)<<1|uint32_t(p.cull_front)<<2,std::bit_cast<uint32_t>(p.depth_bias_constant_factor),
            std::bit_cast<uint32_t>(p.depth_bias_slope_factor),p.samples};
}
// The sampler state the bind loop derives from a texture (native_translated_binding_memo's key): filters, address modes, anisotropy.
inline std::array<uint32_t,6> memo_sampler_state(const TexturePacket& t) {
    return {uint32_t(t.min_filter),uint32_t(t.mag_filter),uint32_t(t.mip_filter),uint32_t(t.address_u),uint32_t(t.address_v),uint32_t(t.max_anisotropy)};
}
// native_translated_lean_path: what a translated draw's pipeline is made from, read straight off the packet. The full preparation builds the
// pipeline description from exactly these (the target format is the pass's constant R8G8B8A8, the depth format the session's, there are no
// vertex inputs or specialization constants, and the layout is the one set of the pair's texture bindings), so equal states name one pipeline.
struct TranslatedPipelineState {
    uint64_t vs=0,ps=0;
    size_t vs_words=0,ps_words=0;
    std::vector<uint32_t> bindings;
    std::array<uint32_t,12> words{};
    bool operator==(const TranslatedPipelineState&) const=default;
};
inline std::array<uint32_t,12> translated_pipeline_words(const DrawPacket& p) {
    const auto& st=p.stencil;
    return {uint32_t(p.blend)|uint32_t(p.cull_back)<<1|uint32_t(p.cull_front)<<2|uint32_t(p.front_face_clockwise)<<3|uint32_t(p.depth_test)<<4|
                 uint32_t(p.depth_write)<<5|uint32_t(p.depth_clamp)<<6|uint32_t(st.enabled)<<7|uint32_t(p.stencil_equal.has_value())<<8|
                 uint32_t(depth_unorm24().load(std::memory_order_relaxed))<<9,
             uint32_t(p.color_blend.source)|uint32_t(p.color_blend.destination)<<8|uint32_t(p.color_blend.operation)<<16,
             uint32_t(p.alpha_blend.source)|uint32_t(p.alpha_blend.destination)<<8|uint32_t(p.alpha_blend.operation)<<16,
             p.color_write_mask,uint32_t(p.depth_compare),std::bit_cast<uint32_t>(p.depth_bias_constant_factor),
             std::bit_cast<uint32_t>(p.depth_bias_slope_factor),p.samples,
             uint32_t(st.reference)|uint32_t(st.read_mask)<<8|uint32_t(st.write_mask)<<16|uint32_t(p.stencil_equal.value_or(0))<<24,
             uint32_t(st.front.compare)|uint32_t(st.front.fail)<<8|uint32_t(st.front.depth_fail)<<16|uint32_t(st.front.pass)<<24,
             uint32_t(st.back.compare)|uint32_t(st.back.fail)<<8|uint32_t(st.back.depth_fail)<<16|uint32_t(st.back.pass)<<24,0u};
}
inline uint64_t translated_pipeline_hash(const DrawPacket& p,const std::array<uint32_t,12>& words) {
    uint64_t h=(p.vertex_shader.spirv_digest*0x9E3779B97F4A7C15ull)^p.pixel_shader.spirv_digest^(uint64_t(p.vertex_shader.spirv.size())<<32)^
               p.pixel_shader.spirv.size();
    const auto mix=[&](uint64_t v) {h=(h^v)*0xFF51AFD7ED558CCDull;h^=h>>32;};
    for(const uint32_t b:p.texture_bindings)mix(b);
    for(const uint32_t w:words)mix(w);
    return h;
}
// Whether a kept state is this packet's, compared field by field (the lean path's lookup: no state is built for it).
inline bool translated_pipeline_matches(const TranslatedPipelineState& s,const DrawPacket& p,const std::array<uint32_t,12>& words) {
    return s.vs==p.vertex_shader.spirv_digest && s.ps==p.pixel_shader.spirv_digest && s.vs_words==p.vertex_shader.spirv.size() &&
           s.ps_words==p.pixel_shader.spirv.size() && s.words==words &&
           std::equal(s.bindings.begin(),s.bindings.end(),p.texture_bindings.begin(),p.texture_bindings.end());
}
inline uint64_t translated_pipeline_state(const DrawPacket& p,TranslatedPipelineState& s) {
    s.vs=p.vertex_shader.spirv_digest;s.ps=p.pixel_shader.spirv_digest;
    s.vs_words=p.vertex_shader.spirv.size();s.ps_words=p.pixel_shader.spirv.size();
    s.bindings.assign(p.texture_bindings.begin(),p.texture_bindings.end());
    s.words=translated_pipeline_words(p);
    return translated_pipeline_hash(p,s.words);
}
// One upload buffer for a whole pass: every draw's vertices, indices and constants are suballocated from it, and it is mapped, filled and flushed once. Each draw
// used to rent three buffers from the pool and map, copy, flush and unmap each (vkMapMemory and vkUnmapMemory through VMA, a mutex and a pool scan a time: about
// a quarter of the pass's CPU). Vertex and index views bind it at an offset; structured storage views take the offset as their first element, so constants sit at
// a multiple of 256 bytes (the most any device asks of a storage buffer offset). It is rented from the pool by size class and returns to it with the pass, after the
// completion fence like every other per-pass buffer.
struct UploadArena {
    RecycledBuffer buffer;
    VulkanBuffer* vulkan=nullptr;
    uint8_t* mapped=nullptr;
    uint64_t capacity=0,used=0;
    UploadArena()=default;
    UploadArena(const UploadArena&)=delete;
    UploadArena& operator=(const UploadArena&)=delete;
    ~UploadArena() {unmap();}
    void map() {
        void* pointer=nullptr;
        check(vmaMapMemory(vulkan->device->allocator,vulkan->allocation,&pointer),ErrorCode::creation,"upload arena map");
        mapped=static_cast<uint8_t*>(pointer);
    }
    void unmap() noexcept {
        if(!mapped)return;
        vmaUnmapMemory(vulkan->device->allocator,vulkan->allocation);
        mapped=nullptr;
    }
    // The byte offset of a new block, after copying `bytes` of `data` into it.
    uint64_t add(const void* data,uint64_t bytes,uint64_t alignment) {
        const uint64_t offset=align_up(used,alignment);
        if(!mapped || offset+bytes>capacity)throw Error(ErrorCode::creation,"upload arena exhausted");
        if(bytes)std::memcpy(mapped+offset,data,size_t(bytes));
        used=offset+bytes;
        return offset;
    }
    // A new block of `bytes` for the caller to write (a deferred guest memory composite, built in place): its offset, and where to write.
    uint8_t* claim(uint64_t bytes,uint64_t alignment,uint64_t& offset) {
        offset=align_up(used,alignment);
        if(!mapped || offset+bytes>capacity)throw Error(ErrorCode::creation,"upload arena exhausted");
        used=offset+bytes;
        return mapped+offset;
    }
    // 32-bit indices written as 16-bit (the caller checked they fit), straight into the mapped arena.
    uint64_t add_u16(const uint32_t* indices,size_t count,uint64_t alignment) {
        const uint64_t offset=align_up(used,alignment),bytes=uint64_t(count)*2;
        if(!mapped || offset+bytes>capacity)throw Error(ErrorCode::creation,"upload arena exhausted");
        auto* out=reinterpret_cast<uint16_t*>(mapped+offset);
        for(size_t i=0;i<count;++i)out[i]=uint16_t(indices[i]);
        used=offset+bytes;
        return offset;
    }
    // native_parallel_arena: a copy whose source is the pass's own packet bytes (alive until render_pass_impl returns) need not happen in
    // the draw's iteration. add_owned reserves the block and records the copy; run_deferred does the recorded copies - split over the pass
    // helpers - before finish flushes. Small copies (under 1 KB) are not worth the record and go straight in.
    // A recorded copy names its destination outright, so the same list carries the translated ring's copies (the ring is mapped for the session).
    struct Copy {uint8_t* destination;const void* data;uint64_t bytes;};
    std::vector<Copy> deferred;
    bool defer=false;
    uint64_t add_owned(const void* data,uint64_t bytes,uint64_t alignment) {
        if(!defer || bytes<1024)return add(data,bytes,alignment);
        const uint64_t offset=align_up(used,alignment);
        if(!mapped || offset+bytes>capacity)throw Error(ErrorCode::creation,"upload arena exhausted");
        deferred.push_back({mapped+offset,data,bytes});
        used=offset+bytes;
        return offset;
    }
    // A copy into memory outside the arena (the ring), deferred on the same terms as add_owned's.
    void copy_owned(uint8_t* destination,const void* data,uint64_t bytes) {
        if(!defer || bytes<1024) {if(bytes)std::memcpy(destination,data,size_t(bytes));return;}
        deferred.push_back({destination,data,bytes});
    }
    void copy_deferred(size_t begin,size_t end) {
        for(size_t i=begin;i<end;++i)std::memcpy(deferred[i].destination,deferred[i].data,size_t(deferred[i].bytes));
    }
    // (Sharing equal blocks within a pass costs more in the key's reads of cold packet bytes and the map than it saves in copies.)
    void finish() {
        copy_deferred(0,deferred.size());deferred.clear();   // whatever run_deferred has not done (none when it ran); ring copies need no arena
        if(!mapped)return;
        const auto flushed=vmaFlushAllocation(vulkan->device->allocator,vulkan->allocation,0,used);
        unmap();
        check(flushed,ErrorCode::creation,"upload arena flush");
    }
};
// native_resident_table: the lean resident regions' identity -> offset lookup as one flat open-addressed table (linear probing, 16-byte slots,
// at most half full) instead of std::unordered_map. The map's find was a measurable share of a heavy Deck frame (_M_find_before_node and its
// key compare inlined at lean_resident_offset's find): the bucket, the node before the bucket's first and that node are three
// dependent cold loads, and each step of a chain hashes the next key modulo the bucket count. Here a lookup is one line, at an address the
// draw loop can prefetch two packets ahead (slot_address). The keys are the identities the map is keyed by (odd, never 0, which marks an
// empty slot), so a hit names the same entry. The sources the map's entries kept (the snapshots the identity is made of: they cannot be
// reused while held) are kept in a parallel array. A half's drop rebuilds the table without the dropped half's entries (the map erased them).
struct ResidentTable {
    struct Slot {uint64_t key=0,offset=0;};
    using Sources=std::array<std::shared_ptr<const void>,2>;
    std::vector<Slot> slots,spare_slots;
    std::vector<Sources> sources,spare_sources;
    size_t count=0;
    uint32_t shift=64;
    uint64_t rebuilds=0;
    size_t home(uint64_t key) const {return size_t((key*0x9E3779B97F4A7C15ull)>>shift);}
    // Where a lookup of `key` starts (a hint for the draw loop's look-ahead; stale after a rebuild, which a prefetch does not mind).
    const void* slot_address(uint64_t key) const {return slots.empty()?nullptr:&slots[home(key)];}
    const Slot* find(uint64_t key) const {
        if(slots.empty())return nullptr;
        const size_t mask=slots.size()-1;
        for(size_t at=home(key);;at=(at+1)&mask) {
            const auto& slot=slots[at];
            if(slot.key==key)return &slot;
            if(!slot.key)return nullptr;
        }
    }
    void insert(uint64_t key,uint64_t offset,Sources held) {   // `key` is not in the table
        if((count+1)*2>slots.size())resize(slots.empty()?16384:slots.size()*2,nullptr);
        place(slots,sources,key,offset,std::move(held));
        ++count;
    }
    // Keeps only the entries `keep(offset)` accepts (a half's drop).
    template<class Keep> void retain(Keep&& keep) {resize(slots.size(),[&](const Slot& slot){return keep(slot.offset);});++rebuilds;}
    size_t capacity() const {return slots.size();}
private:
    void place(std::vector<Slot>& into,std::vector<Sources>& held_into,uint64_t key,uint64_t offset,Sources held) const {
        const size_t mask=into.size()-1;
        size_t at=size_t((key*0x9E3779B97F4A7C15ull)>>(64-std::countr_zero(into.size())));
        while(into[at].key)at=(at+1)&mask;
        into[at]={key,offset};held_into[at]=std::move(held);
    }
    // Moves the kept entries into a table of `size` slots (the spare arrays: no allocation once both have grown).
    template<class Keep> void resize(size_t size,Keep&& keep) {
        spare_slots.assign(size,Slot{});
        spare_sources.resize(size);
        size_t kept=0;
        for(size_t i=0;i<slots.size();++i) {
            if(!slots[i].key)continue;
            if constexpr(!std::is_same_v<std::decay_t<Keep>,std::nullptr_t>) if(!keep(slots[i])) {sources[i]={};continue;}
            place(spare_slots,spare_sources,slots[i].key,slots[i].offset,std::move(sources[i]));
            ++kept;
        }
        slots.swap(spare_slots);sources.swap(spare_sources);   // the old sources are all moved from or reset
        count=kept;shift=uint32_t(64-std::countr_zero(slots.size()));
    }
};
// The range a cached translated set gives each guest constant block (bindings 40-45): the largest is a 256-register bank (4 KB), and the
// fixed range must cover every block a set is bound with at its dynamic offset.
constexpr uint64_t kTranslatedBlockRange=16384;
// A draw's descriptor writes, sent in one vkUpdateDescriptorSets. Plume's setters write one descriptor per call (a driver round trip each, about
// fifteen a translated draw: 5 ms of a 1,640-draw frame on the host). These mirror VulkanDescriptorSet::setBuffer/setTexture/setSampler/
// setDescriptor exactly - the same index-to-binding mapping, offsets and layouts - and flush when the draw's scope ends (or when full).
struct DescriptorWrites {
    static constexpr size_t capacity=64;
    // Plume's toImageLayout (file-local there), for the layouts a sampled binding is given.
    static VkImageLayout image_layout(RenderTextureLayout layout) {
        switch(layout) {
        case RenderTextureLayout::SHADER_READ: return VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        case RenderTextureLayout::DEPTH_READ: return VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        case RenderTextureLayout::GENERAL: return VK_IMAGE_LAYOUT_GENERAL;
        default: throw Error(ErrorCode::unsupported,"Descriptor write with a non-sampling texture layout");
        }
    }
    VulkanDescriptorSet* set=nullptr;
    // Capture mode (native_translated_set_cache): no set yet. Writes are kept against the layout's ranges (one descriptor each, dense), with
    // the buffers as dynamic descriptors; the caller keys a cached set on the images and turns the buffer offsets into dynamic offsets.
    const RenderDescriptorRange* ranges=nullptr;
    // Not zero-filled: next() builds every write it hands out and each setter assigns its info whole, and one of these is made for every draw
    // (7 KB of clearing a draw, ~14 MB a heavy frame).
    std::array<VkWriteDescriptorSet,capacity> writes;
    std::array<VkDescriptorBufferInfo,capacity> buffers;
    std::array<VkDescriptorImageInfo,capacity> images;
    size_t count=0;
    explicit DescriptorWrites(RenderDescriptorSet* target):set(static_cast<VulkanDescriptorSet*>(target)) {}
    explicit DescriptorWrites(const RenderDescriptorRange* layout_ranges):ranges(layout_ranges) {}
    DescriptorWrites(const DescriptorWrites&)=delete;
    DescriptorWrites& operator=(const DescriptorWrites&)=delete;
    ~DescriptorWrites() {flush();}
    void flush() noexcept {
        if(set && count) {DsScope ds(DescriptorTrace::update);vkUpdateDescriptorSets(set->device->vk,uint32_t(count),writes.data(),0,nullptr);note_descriptor_writes(writes.data(),count);}
        if(set)count=0;
    }
    // The write at `count`; a setter makes room first (flush when full), so its info and its write share one index.
    VkWriteDescriptorSet& next(uint32_t descriptor_index) {
        auto& write=writes[count];
        write=VkWriteDescriptorSet{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.descriptorCount=1;
        if(ranges) {
            const auto& range=ranges[descriptor_index];
            write.dstBinding=range.binding;
            write.descriptorType=range.type==RenderDescriptorRangeType::CONSTANT_BUFFER?VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
                range.type==RenderDescriptorRangeType::STRUCTURED_BUFFER?VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
                range.type==RenderDescriptorRangeType::SAMPLER?VK_DESCRIPTOR_TYPE_SAMPLER:VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            return write;
        }
        const auto* layout=set->setLayout;
        const uint32_t base=layout->descriptorIndexBases[descriptor_index];
        const auto& binding=layout->setBindings[layout->descriptorBindingIndices[descriptor_index]];
        write.dstSet=set->vk;write.dstBinding=binding.binding;write.dstArrayElement=descriptor_index-base;
        write.descriptorType=binding.descriptorType;
        return write;
    }
    void make_room() {
        if(count<capacity)return;
        if(ranges)throw Error(ErrorCode::unsupported,"Translated descriptor capture is full");
        flush();
    }
    void setBuffer(uint32_t index,const RenderBuffer* buffer,uint64_t size,const RenderBufferStructuredView* view=nullptr) {
        if(!buffer)return;
        make_room();
        const auto* vulkan=static_cast<const VulkanBuffer*>(buffer);
        auto& info=buffers[count];
        info={vulkan->vk,view?view->firstElement*view->structureByteStride:0,size>0?size:vulkan->desc.size};
        next(index).pBufferInfo=&info;   // not &buffers[count++]: the right side of = is sequenced first, so the write landed one slot late
        ++count;
    }
    void setTexture(uint32_t index,const RenderTexture* texture,RenderTextureLayout layout,const RenderTextureView* view=nullptr) {
        if(!texture)return;
        make_room();
        auto& info=images[count];
        info={VK_NULL_HANDLE,view?static_cast<const VulkanTextureView*>(view)->vk:static_cast<const VulkanTexture*>(texture)->imageView,image_layout(layout)};
        next(index).pImageInfo=&info;
        ++count;
    }
    void setSampler(uint32_t index,const RenderSampler* sampler) {
        if(!sampler)return;
        make_room();
        auto& info=images[count];
        info={static_cast<const VulkanSampler*>(sampler)->vk,VK_NULL_HANDLE,VK_IMAGE_LAYOUT_UNDEFINED};
        next(index).pImageInfo=&info;
        ++count;
    }
};
using SamplerKey=std::array<uint32_t,16>;
SamplerKey sampler_key(const RenderSamplerDesc& sd) {
    const auto bits=[](float value) {return std::bit_cast<uint32_t>(value);};
    return {uint32_t(sd.minFilter),uint32_t(sd.magFilter),uint32_t(sd.mipmapMode),uint32_t(sd.addressU),uint32_t(sd.addressV),
            uint32_t(sd.addressW),bits(sd.mipLODBias),sd.maxAnisotropy,uint32_t(sd.anisotropyEnabled),uint32_t(sd.comparisonFunc),
            uint32_t(sd.comparisonEnabled),uint32_t(sd.borderColor),bits(sd.minLOD),bits(sd.maxLOD),uint32_t(sd.shaderVisibility),0u};
}
// The translated set layout's bindings for a draw's texture bindings: each texture's image and sampler, the guest constant blocks 40..45 as
// dynamic uniform buffers and the guest memory 46 as a dynamic storage buffer. Shared by the presenter's layout cache and the pipeline prewarm,
// so a prewarmed pipeline's layout is defined identically to the one the presenter's sets are allocated with (Vulkan's layout compatibility).
std::vector<VkDescriptorSetLayoutBinding> translated_set_layout_bindings(const std::vector<uint32_t>& texture_bindings) {
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    const auto add=[&](uint32_t binding,VkDescriptorType type) {
        VkDescriptorSetLayoutBinding entry{};
        entry.binding=binding;entry.descriptorCount=1;entry.descriptorType=type;entry.stageFlags=VK_SHADER_STAGE_ALL;   // Plume's stages
        bindings.push_back(entry);
    };
    for(const uint32_t binding:texture_bindings) {add(binding,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);add(binding+1,VK_DESCRIPTOR_TYPE_SAMPLER);}
    for(uint32_t binding=40;binding<=45;++binding)add(binding,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC);
    add(46,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC);
    return bindings;
}

#if defined(__APPLE__)
// macOS: the archive carries the Vulkan loader and MoltenVK (libvulkan.1.dylib, libMoltenVK.dylib, MoltenVK_icd.json) beside the player,
// and the pipeline cook runs from translator/ one level below. A Finder / launcher start has no Vulkan environment, so before Plume's
// volkInitialize: point the loader at the bundled ICD unless the environment already names one, and load the bundled loader by path,
// so volk's leaf-name dlopen("libvulkan.1.dylib") resolves to it (dyld matches an image already loaded) from either directory.
static void prepare_apple_vulkan_loader() {
    static std::once_flag once;
    std::call_once(once,[] {
        char raw[4096];uint32_t size=sizeof raw;
        if(_NSGetExecutablePath(raw,&size)!=0)return;
        std::error_code ec;
        const std::filesystem::path exe=std::filesystem::weakly_canonical(raw,ec);
        for(const auto& dir:{exe.parent_path(),exe.parent_path().parent_path()}) {
            const auto icd=dir/"MoltenVK_icd.json";
            if(!std::filesystem::is_regular_file(icd,ec))continue;
            if(!std::getenv("VK_DRIVER_FILES") && !std::getenv("VK_ICD_FILENAMES")) {
                ::setenv("VK_DRIVER_FILES",icd.c_str(),0);
                ::setenv("VK_ICD_FILENAMES",icd.c_str(),0);
            }
            const auto loader=dir/"libvulkan.1.dylib";
            if(std::filesystem::is_regular_file(loader,ec) && !dlopen(loader.c_str(),RTLD_NOW|RTLD_GLOBAL))
                std::fprintf(stderr,"native renderer: bundled Vulkan loader %s: %s\n",loader.c_str(),dlerror());
            std::fprintf(stderr,"native renderer: Vulkan ICD %s\n",std::getenv("VK_DRIVER_FILES")?std::getenv("VK_DRIVER_FILES"):"(environment)");
            return;
        }
    });
}
#endif
#if defined(__APPLE__)
// macOS: the translated fragment shaders mark their arithmetic NoContraction (the title's no-FMA rounding). SPIRV-Cross turns every such
// operation into a call to an [[clang::optnone]] helper (spvFMul / spvFAdd: fma(a, b, 0) behind a non-inlinable call), and MoltenVK
// also turns Metal fast math off for the whole shader: on an M1 that made the in-level frame take hundreds of ms of GPU time
// (a few fps). The decorations are dropped from FRAGMENT shaders on Apple only
// (vertex shaders keep them: positions must stay invariant between passes). Words are copied; the translated set is unchanged.
static std::vector<uint32_t> apple_fragment_spirv(const uint32_t* words,size_t bytes) {
    const size_t n=bytes/4;
    std::vector<uint32_t> out;
    if(n<5 || words[0]!=0x07230203u) return std::vector<uint32_t>(words,words+n);
    out.reserve(n);
    out.insert(out.end(),words,words+5);
    for(size_t i=5;i<n;) {
        const uint32_t count=words[i]>>16,op=words[i]&0xFFFFu;
        if(count==0 || i+count>n) {out.insert(out.end(),words+i,words+n);break;}
        const bool no_contraction=(op==71u && count==3u && words[i+2]==42u) || (op==72u && count==4u && words[i+3]==42u);   // OpDecorate / OpMemberDecorate NoContraction
        if(!no_contraction) out.insert(out.end(),words+i,words+i+count);
        i+=count;
    }
    return out;
}
#endif
struct RenderSession::Impl {
    struct PipelineBundle {
        // Reverse destruction keeps the layout and shader modules alive until
        // their pipeline has been destroyed.
        std::unique_ptr<RenderShader> vertex,pixel;
        std::unique_ptr<RenderPipelineLayout> layout;
        std::unique_ptr<RenderPipeline> pipeline;
    };
    struct CachedPipeline {
        uint64_t hash;
        PipelineCacheKey key;
        std::shared_ptr<PipelineBundle> bundle;
    };
    static constexpr size_t max_cached_pipelines=1024;
    static constexpr size_t max_pipeline_key_bytes=16*1024*1024;
    // native_pipeline_prewarm. Every pipeline the presenter
    // creates for a cacheable key is appended to a file: the key (which spells out every creation input, the shader code by its digest), whether
    // its layout is the translated set layout, and each shader's SPIR-V once. A later session reads the file on this thread at session start
    // (nice 19), decodes each key back into its descriptors, keeps it only if the descriptors encode back to the same key bytes and the stored
    // words have the key's digest and count, and creates the pipeline exactly as the presenter would (the same calls on the same inputs). The
    // presenter consults it only on a miss of its own cache: a ready pipeline whose key and layout kind are equal is taken (mode 1) as the
    // presenter's own would have been made, then retained the same way; a pipeline still being made, or a key never seen, takes today's path
    // and nothing waits. Mode 2 never takes one: today's path creates it and the prewarmed shaders' words are compared with the draw's.
    struct PipelinePrewarm {
        struct Shader {
            RenderShaderFormat format=RenderShaderFormat::SPIRV;
            std::string entry;
            std::vector<uint32_t> words;
        };
        enum class State:uint8_t {none,pending,ready,failed,recorded};
        struct Entry {
            uint64_t hash=0;
            PipelineCacheKey key;
            bool cached_set=false;
            State state=State::pending;
            std::shared_ptr<PipelineBundle> bundle;
            std::shared_ptr<const Shader> vertex,pixel;
        };
        struct Found {
            State state=State::none;
            std::shared_ptr<PipelineBundle> bundle;
            std::shared_ptr<const Shader> vertex,pixel;
        };
        struct Job {
            PipelineCacheKey key;
            bool cached_set=false;
            uint64_t vertex_digest=0,pixel_digest=0;
            std::shared_ptr<const Shader> vertex,pixel;   // set when this job writes the shader's record
        };
        static constexpr char magic[8]={'T','H','P','8','P','P','L','\0'};
        static constexpr uint32_t file_version=1,tag_shader=0x52444853u /* SHDR */,tag_pipeline=0x45504950u /* PIPE */;
        static constexpr size_t max_entries=4096,max_file_bytes=size_t(256)<<20;

        uint32_t mode=0;
        uint32_t threads=1;   // creating threads at session start (the pipeline cook's option; a game session keeps 1)
        std::filesystem::path path;
        RenderDevice* device=nullptr;
        VkDevice vk=VK_NULL_HANDLE;
        std::mutex mutex;   // entries, index, shaders, jobs, stop
        std::condition_variable wake;
        std::deque<Entry> entries;   // a deque: the index points at entries
        std::unordered_multimap<uint64_t,Entry*> index;
        std::unordered_map<uint64_t,std::shared_ptr<const Shader>> shaders;   // by digest: loaded, or recorded this session
        std::deque<Job> jobs;
        bool stop=false,closed=false;   // closed: the file cannot be appended to (set once it is read); recording stops
        bool writable=false;   // the prewarm thread's only
        std::FILE* out=nullptr;   // the prewarm thread's only
        std::map<std::vector<uint32_t>,VkDescriptorSetLayout> set_layouts;   // the prewarm threads' only (set_layout_mutex)
        std::mutex set_layout_mutex;
        std::atomic<uint64_t> loaded{0},rejected{0},created{0},failed_creates{0},adopted{0},late{0},unknown{0},recorded{0},unrecordable{0},
            write_failed{0},checked{0},differ{0},misses{0};
        std::atomic<uint64_t> load_ms{0},create_ms{0};
        std::atomic<bool> replay_done{false};
        std::thread thread;

        PipelinePrewarm(uint32_t mode_,std::filesystem::path path_,RenderDevice* device_,uint32_t threads_=1)
            :mode(mode_),threads(std::clamp<uint32_t>(threads_,1u,16u)),path(std::move(path_)),device(device_),vk(dynamic_cast<VulkanDevice&>(*device_).vk) {
            thread=std::thread([this] {run();});
        }
        ~PipelinePrewarm() {
            {std::lock_guard lock(mutex);stop=true;}
            wake.notify_all();
            if(thread.joinable())thread.join();
            log("end");
            if(out)std::fclose(out);
            // The bundles go first (adopted ones live on in the presenter's cache); a set layout is not used by a pipeline layout past its creation.
            entries.clear();index.clear();
            for(const auto& [bindings,layout]:set_layouts)vkDestroyDescriptorSetLayout(vk,layout,nullptr);
        }
        static uint64_t check_bytes(const uint8_t* data,size_t size) noexcept {
            uint64_t hash=0x84222325CBF29CE4ull^uint64_t(size);
            for(size_t i=0;i<size;++i) {hash=(hash^data[i])*0x100000001B3ull;}
            return hash^(hash>>31);
        }
        void log(const char* when) {
            std::fprintf(stderr,"native pipeline prewarm: %s mode=%u file=%s loaded=%llu rejected=%llu created=%llu failed=%llu load_ms=%llu "
                                "create_ms=%llu done=%d | misses=%llu adopted=%llu late=%llu unknown=%llu recorded=%llu unrecordable=%llu "
                                "write_failed=%llu | verify checked=%llu differ=%llu\n",
                         when,mode,path.string().c_str(),(unsigned long long)loaded.load(),(unsigned long long)rejected.load(),
                         (unsigned long long)created.load(),(unsigned long long)failed_creates.load(),(unsigned long long)load_ms.load(),
                         (unsigned long long)create_ms.load(),int(replay_done.load()),(unsigned long long)misses.load(),
                         (unsigned long long)adopted.load(),(unsigned long long)late.load(),(unsigned long long)unknown.load(),
                         (unsigned long long)recorded.load(),(unsigned long long)unrecordable.load(),(unsigned long long)write_failed.load(),
                         (unsigned long long)checked.load(),(unsigned long long)differ.load());
        }
        // The presenter, on a miss of its own cache.
        Found find(uint64_t hash,const PipelineCacheKey& key,bool cached_set) {
            std::lock_guard lock(mutex);
            const auto range=index.equal_range(hash);
            for(auto found=range.first;found!=range.second;++found) {
                const Entry& entry=*found->second;
                if(entry.cached_set==cached_set && entry.key==key)return {entry.state,entry.bundle,entry.vertex,entry.pixel};
            }
            return {};
        }
        // The presenter, after it created a pipeline itself (any mode): the counts, mode 2's comparison, and a key never seen goes to the file.
        void after_live(const Found& warm,uint64_t hash,const PipelineCacheKey* key,bool cached_set,const std::vector<uint32_t>& vs,uint64_t vs_digest,
                        const std::vector<uint32_t>& ps,uint64_t ps_digest,uint64_t vs_source,uint64_t ps_source) {
            const uint64_t miss=misses.fetch_add(1,std::memory_order_relaxed)+1;
            if(warm.state==State::pending)late.fetch_add(1,std::memory_order_relaxed);
            if(mode==2 && warm.state==State::ready) {
                checked.fetch_add(1,std::memory_order_relaxed);
                const bool same=warm.bundle && warm.vertex && warm.pixel && warm.vertex->words==vs && warm.pixel->words==ps;
                if(!same && differ.fetch_add(1,std::memory_order_relaxed)<8)
                    std::fprintf(stderr,"native pipeline prewarm: MISMATCH vs=%016llX ps=%016llX (prewarmed shader words differ from the draw's)\n",
                                 (unsigned long long)vs_source,(unsigned long long)ps_source);
            }
            if(warm.state==State::none) {
                unknown.fetch_add(1,std::memory_order_relaxed);
                if(!key || !vs_digest || !ps_digest)unrecordable.fetch_add(1,std::memory_order_relaxed);
                else record(hash,*key,cached_set,vs,vs_digest,ps,ps_digest);
            }
            if(miss<=4 || miss%64==0)log("miss");
        }
        void record(uint64_t hash,const PipelineCacheKey& key,bool cached_set,const std::vector<uint32_t>& vs,uint64_t vs_digest,
                    const std::vector<uint32_t>& ps,uint64_t ps_digest) {
            std::lock_guard lock(mutex);
            if(closed || entries.size()>=max_entries)return;   // before the file is read, jobs wait for it
            const auto range=index.equal_range(hash);
            for(auto found=range.first;found!=range.second;++found)
                if(found->second->cached_set==cached_set && found->second->key==key)return;
            auto& entry=entries.emplace_back();
            entry.hash=hash;entry.key.bytes.assign(key.bytes.begin(),key.bytes.end());entry.cached_set=cached_set;entry.state=State::recorded;
            index.emplace(hash,&entry);
            Job job;
            job.key=entry.key;job.cached_set=cached_set;job.vertex_digest=vs_digest;job.pixel_digest=ps_digest;
            const auto stage=[&](uint64_t digest,const std::vector<uint32_t>& words) -> std::shared_ptr<const Shader> {
                if(shaders.count(digest))return {};
                auto shader=std::make_shared<Shader>();
                shader->words=words;shader->entry="main";shader->format=RenderShaderFormat::SPIRV;
                shaders.emplace(digest,shader);
                return shader;
            };
            job.vertex=stage(vs_digest,vs);
            job.pixel=stage(ps_digest,ps);
            jobs.push_back(std::move(job));
            recorded.fetch_add(1,std::memory_order_relaxed);
            wake.notify_one();
        }

     private:
        bool write_record(uint32_t tag,const std::vector<uint8_t>& payload) {
            if(!out)return false;
            const uint32_t head[2]={tag,uint32_t(payload.size())};
            const uint64_t sum=check_bytes(payload.data(),payload.size());
            return std::fwrite(head,sizeof head,1,out)==1 && (payload.empty() || std::fwrite(payload.data(),payload.size(),1,out)==1) &&
                   std::fwrite(&sum,sizeof sum,1,out)==1;
        }
        static void put32(std::vector<uint8_t>& bytes,uint32_t value) {
            const size_t at=bytes.size();bytes.resize(at+4);std::memcpy(bytes.data()+at,&value,4);
        }
        void write_job(const Job& job) {
            bool ok=true;
            const auto shader_record=[&](uint64_t digest,const Shader& shader) {
                std::vector<uint8_t> payload;
                payload.reserve(24+shader.entry.size()+shader.words.size()*4);
                put32(payload,uint32_t(digest));put32(payload,uint32_t(digest>>32));put32(payload,uint32_t(shader.format));
                put32(payload,uint32_t(shader.entry.size()));payload.insert(payload.end(),shader.entry.begin(),shader.entry.end());
                put32(payload,uint32_t(shader.words.size()));
                const size_t at=payload.size();payload.resize(at+shader.words.size()*4);
                if(!shader.words.empty())std::memcpy(payload.data()+at,shader.words.data(),shader.words.size()*4);
                ok=ok && write_record(tag_shader,payload);
            };
            if(job.vertex)shader_record(job.vertex_digest,*job.vertex);
            if(job.pixel)shader_record(job.pixel_digest,*job.pixel);
            std::vector<uint8_t> payload;
            put32(payload,job.cached_set?1u:0u);
            payload.insert(payload.end(),job.key.bytes.begin(),job.key.bytes.end());
            ok=ok && write_record(tag_pipeline,payload);
            if(!ok)write_failed.fetch_add(1,std::memory_order_relaxed);
        }
        // Reads the file: the shaders by digest, then every pipeline record that decodes, round-trips and finds both its shaders. A torn tail (a
        // session killed mid-append) is cut off so later appends follow the last whole record.
        std::vector<DecodedPipelineKey> load(std::deque<Entry>& loaded_entries) {
            std::vector<DecodedPipelineKey> decoded_keys;
            std::error_code error;
            const bool exists=std::filesystem::exists(path,error);
            if(!exists) {
                std::filesystem::create_directories(path.parent_path(),error);
                out=std::fopen(path.c_str(),"wb");
                if(out) {
                    const uint32_t head[2]={file_version,2u};
                    writable=std::fwrite(magic,sizeof magic,1,out)==1 && std::fwrite(head,sizeof head,1,out)==1 && std::fflush(out)==0;
                }
                if(!writable)std::fprintf(stderr,"native pipeline prewarm: cannot create %s; nothing is recorded\n",path.string().c_str());
                return decoded_keys;
            }
            std::vector<uint8_t> bytes;
            {
                std::ifstream in(path,std::ios::binary);
                const auto size=std::filesystem::file_size(path,error);
                if(!in || error || size>max_file_bytes) {
                    std::fprintf(stderr,"native pipeline prewarm: %s unreadable or over %zu MB; not used\n",path.string().c_str(),max_file_bytes>>20);
                    return decoded_keys;
                }
                bytes.resize(size_t(size));
                if(size && !in.read(reinterpret_cast<char*>(bytes.data()),std::streamsize(size))) {
                    std::fprintf(stderr,"native pipeline prewarm: %s read failed; not used\n",path.string().c_str());
                    return decoded_keys;
                }
            }
            uint32_t head[2]={};
            if(bytes.size()<16 || std::memcmp(bytes.data(),magic,8)!=0 || (std::memcpy(head,bytes.data()+8,8),head[0]!=file_version || head[1]!=2u)) {
                std::fprintf(stderr,"native pipeline prewarm: %s is not a version-%u prewarm file; not used, nothing is recorded\n",
                             path.string().c_str(),file_version);
                return decoded_keys;
            }
            struct Record {uint32_t tag;const uint8_t* data;size_t size;};
            std::vector<Record> records;
            size_t at=16;
            while(at+8<=bytes.size()) {
                uint32_t tag,size;std::memcpy(&tag,bytes.data()+at,4);std::memcpy(&size,bytes.data()+at+4,4);
                if(at+8+size_t(size)+8>bytes.size())break;
                uint64_t sum;std::memcpy(&sum,bytes.data()+at+8+size,8);
                if(sum!=check_bytes(bytes.data()+at+8,size))break;
                records.push_back({tag,bytes.data()+at+8,size});
                at+=8+size_t(size)+8;
            }
            if(at!=bytes.size()) {
                std::fprintf(stderr,"native pipeline prewarm: %s has %zu bytes past its last whole record; cut off\n",path.string().c_str(),
                             bytes.size()-at);
                std::filesystem::resize_file(path,at,error);
                if(error)return decoded_keys;   // not appended to: the next load would stop at the same place
            }
            std::unordered_map<uint64_t,std::shared_ptr<const Shader>> read_shaders;
            for(const auto& record:records) {
                if(record.tag!=tag_shader)continue;
                const auto u32=[&](size_t offset) {uint32_t value=0;if(offset+4<=record.size)std::memcpy(&value,record.data+offset,4);return value;};
                if(record.size<16)continue;
                const uint64_t digest=uint64_t(u32(0))|(uint64_t(u32(4))<<32);
                auto shader=std::make_shared<Shader>();
                shader->format=RenderShaderFormat(u32(8));
                const uint32_t entry_size=u32(12);
                if(16+size_t(entry_size)+4>record.size)continue;
                shader->entry.assign(reinterpret_cast<const char*>(record.data+16),entry_size);
                const uint32_t words=u32(16+entry_size);
                if(20+size_t(entry_size)+size_t(words)*4!=record.size)continue;
                shader->words.resize(words);
                if(words)std::memcpy(shader->words.data(),record.data+20+entry_size,size_t(words)*4);
                if(digest_spirv(shader->words)!=digest) {rejected.fetch_add(1,std::memory_order_relaxed);continue;}
                read_shaders.emplace(digest,std::move(shader));
            }
            std::set<std::pair<std::vector<uint8_t>,bool>> seen;
            PipelineCacheKey again;
            for(const auto& record:records) {
                if(record.tag!=tag_pipeline || record.size<4)continue;
                if(loaded_entries.size()>=max_entries)break;
                uint32_t flags;std::memcpy(&flags,record.data,4);
                Entry entry;
                entry.cached_set=(flags&1u)!=0;
                entry.key.bytes.assign(record.data+4,record.data+record.size);
                DecodedPipelineKey decoded;
                bool ok=flags<=1u && decode_pipeline_cache_key(entry.key,decoded);
                const auto vertex=ok?read_shaders.find(decoded.vertex.digest):read_shaders.end();
                const auto pixel=ok?read_shaders.find(decoded.pixel.digest):read_shaders.end();
                ok=ok && vertex!=read_shaders.end() && pixel!=read_shaders.end();
                const auto same_code=[](const DecodedPipelineKey::Shader& wanted,const Shader& stored) {
                    return stored.words.size()==wanted.words && stored.entry==wanted.entry && stored.format==wanted.format;
                };
                ok=ok && same_code(decoded.vertex,*vertex->second) && same_code(decoded.pixel,*pixel->second);
                // The descriptors must encode back to the very bytes read: then they are the description of this key, field for field.
                ok=ok && fill_pipeline_cache_key(decoded.pipeline,decoded.layout,
                    {vertex->second->words,vertex->second->entry,vertex->second->format,decoded.vertex.digest},
                    {pixel->second->words,pixel->second->entry,pixel->second->format,decoded.pixel.digest},again) && again==entry.key;
                if(!ok) {rejected.fetch_add(1,std::memory_order_relaxed);continue;}
                if(!seen.emplace(entry.key.bytes,entry.cached_set).second)continue;
                entry.hash=pipeline_cache_key_hash(entry.key);
                entry.vertex=vertex->second;entry.pixel=pixel->second;
                loaded_entries.push_back(std::move(entry));
                decoded_keys.push_back(std::move(decoded));
            }
            {
                std::lock_guard lock(mutex);
                for(auto& [digest,shader]:read_shaders)shaders.emplace(digest,shader);
            }
            out=std::fopen(path.c_str(),"ab");
            writable=out!=nullptr;
            return decoded_keys;
        }
        VkDescriptorSetLayout set_layout(const std::vector<uint32_t>& texture_bindings) {
            std::lock_guard layout_lock(set_layout_mutex);
            if(const auto found=set_layouts.find(texture_bindings);found!=set_layouts.end())return found->second;
            const std::vector<VkDescriptorSetLayoutBinding> bindings=translated_set_layout_bindings(texture_bindings);
            VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            info.bindingCount=uint32_t(bindings.size());info.pBindings=bindings.data();
            VkDescriptorSetLayout layout=VK_NULL_HANDLE;
            if(vkCreateDescriptorSetLayout(vk,&info,nullptr,&layout)!=VK_SUCCESS)return VK_NULL_HANDLE;
            set_layouts.emplace(texture_bindings,layout);
            return layout;
        }
        // The presenter's miss path, call for call: both shader modules, the layout (with the translated set layout swapped in when the draw's
        // layout is that one), then the pipeline over the decoded descriptors.
        std::shared_ptr<PipelineBundle> make(const Entry& entry,const DecodedPipelineKey& decoded) {
            auto bundle=std::make_shared<PipelineBundle>();
            const Shader& vs=*entry.vertex;const Shader& ps=*entry.pixel;
            bundle->vertex=device->createShader(vs.words.data(),vs.words.size()*4,vs.entry.c_str(),vs.format);
#if defined(__APPLE__)
            const std::vector<uint32_t> ps_words=ps.format==RenderShaderFormat::SPIRV?apple_fragment_spirv(ps.words.data(),ps.words.size()*4):ps.words;
            bundle->pixel=device->createShader(ps_words.data(),ps_words.size()*4,ps.entry.c_str(),ps.format);
#else
            bundle->pixel=device->createShader(ps.words.data(),ps.words.size()*4,ps.entry.c_str(),ps.format);
#endif
            if(!dynamic_cast<VulkanShader*>(bundle->vertex.get()) || !dynamic_cast<VulkanShader*>(bundle->pixel.get()))return {};
            bundle->layout=device->createPipelineLayout(decoded.layout);
            auto* plume_layout=dynamic_cast<VulkanPipelineLayout*>(bundle->layout.get());
            if(!plume_layout)return {};
            if(entry.cached_set) {
                const VkDescriptorSetLayout translated=set_layout(decoded.texture_bindings());
                if(translated==VK_NULL_HANDLE)return {};
                VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
                info.setLayoutCount=1;info.pSetLayouts=&translated;
                VkPipelineLayout ours=VK_NULL_HANDLE;
                if(vkCreatePipelineLayout(vk,&info,nullptr,&ours)!=VK_SUCCESS)return {};
                vkDestroyPipelineLayout(vk,plume_layout->vk,nullptr);
                plume_layout->vk=ours;
            }
            RenderGraphicsPipelineDesc pd=decoded.pipeline;
            pd.pipelineLayout=bundle->layout.get();pd.vertexShader=bundle->vertex.get();pd.pixelShader=bundle->pixel.get();
            bundle->pipeline=device->createGraphicsPipeline(pd);
            if(!dynamic_cast<VulkanGraphicsPipeline*>(bundle->pipeline.get()))return {};
            return bundle;
        }
        void run() {
            pthread_setname_np(pthread_self(),"thps-pipewarm");
            setpriority(PRIO_PROCESS,pid_t(::gettid()),19);   // behind every game thread: it only takes work off later presents
            const auto started=std::chrono::steady_clock::now();
            std::deque<Entry> read_entries;
            std::vector<DecodedPipelineKey> decoded;
            try {decoded=load(read_entries);} catch(const std::exception& error) {
                std::fprintf(stderr,"native pipeline prewarm: load failed: %s\n",error.what());
                read_entries.clear();decoded.clear();
            }
            std::vector<Entry*> order;
            {
                std::lock_guard lock(mutex);
                if(!writable) {closed=true;jobs.clear();}
                for(auto& entry:read_entries) {
                    // A key the presenter already recorded this session (it missed before the file was read) keeps that entry.
                    bool known=false;
                    const auto range=index.equal_range(entry.hash);
                    for(auto found=range.first;found!=range.second && !known;++found)
                        known=found->second->cached_set==entry.cached_set && found->second->key==entry.key;
                    if(known) {order.push_back(nullptr);continue;}
                    entries.push_back(std::move(entry));
                    index.emplace(entries.back().hash,&entries.back());
                    order.push_back(&entries.back());
                }
            }
            loaded.store(read_entries.size(),std::memory_order_relaxed);
            const auto loaded_at=std::chrono::steady_clock::now();
            load_ms.store(uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(loaded_at-started).count()),std::memory_order_relaxed);
            // One creation at a time in a game session; the pipeline cook asks for more threads (Vulkan creation calls and the pipeline
            // cache are internally synchronised; the set layouts are shared under their mutex). Each thread takes the next entry in order.
            std::atomic<size_t> next{0};
            const auto work=[&] {
                for(;;) {
                    const size_t i=next.fetch_add(1,std::memory_order_relaxed);
                    if(i>=order.size())return;
                    {
                        std::lock_guard lock(mutex);
                        if(stop)return;
                    }
                    if(!order[i])continue;
                    std::shared_ptr<PipelineBundle> bundle;
                    try {bundle=make(*order[i],decoded[i]);} catch(...) {bundle.reset();}
                    {
                        std::lock_guard lock(mutex);
                        order[i]->state=bundle?State::ready:State::failed;
                        order[i]->bundle=std::move(bundle);
                        (order[i]->state==State::ready?created:failed_creates).fetch_add(1,std::memory_order_relaxed);
                    }
                    decoded[i]=DecodedPipelineKey{};   // its arrays are not needed past the creation
                }
            };
            std::vector<std::thread> helpers;
            for(uint32_t t=1;t<threads;++t)helpers.emplace_back([&] {
                pthread_setname_np(pthread_self(),"thps-pipewarm");
                setpriority(PRIO_PROCESS,pid_t(::gettid()),19);
                work();
            });
            work();
            for(auto& helper:helpers)helper.join();
            decoded.clear();decoded.shrink_to_fit();
            create_ms.store(uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-loaded_at).count()),
                            std::memory_order_relaxed);
            replay_done.store(true,std::memory_order_relaxed);
            log("replayed");
            // Then the writer: the presenter's new pipelines, appended as they come (and the ones queued while the file was read and replayed).
            for(;;) {
                std::deque<Job> batch;
                {
                    std::unique_lock lock(mutex);
                    wake.wait(lock,[&] {return stop || !jobs.empty();});
                    batch.swap(jobs);
                    if(batch.empty() && stop)break;
                }
                for(const auto& job:batch)write_job(job);
                if(out)std::fflush(out);
            }
        }
    };
    struct RetainedTarget {std::unique_ptr<RenderTexture> texture;uint32_t width=0,height=0;uint64_t attachment=0;};
    struct DispatchLease {
        static std::atomic_flag occupied;
        DispatchLease() {
            if(occupied.test_and_set(std::memory_order_acquire))
                throw Error(ErrorCode::unsupported,"Another native renderer session owns Vulkan dispatch");
        }
        ~DispatchLease() {occupied.clear(std::memory_order_release);}
    };
    // Destruction reverses this order: queue, device, interface, dispatch lease.
    DispatchLease execution_lease;
    std::unique_ptr<VulkanInterface> interface;
    std::unique_ptr<RenderDevice> device;
    std::unique_ptr<RenderCommandQueue> queue;
    std::unique_ptr<RenderPool> render_target_pool;   // native_target_pool (see create_target)
    std::unique_ptr<RenderPool> scene_texture_pool;   // native_texture_block_pool (see create_scene_texture); dies after every image below
    // Session-owned, survives frame retirement, and dies before the device.
    // No eviction: a draw's shared lease also protects uncached fallbacks.
    std::vector<CachedPipeline> pipeline_bundles;
    // Position in pipeline_bundles by key hash (the vector only grows, so positions are stable): a lookup used to scan up to 1024 entries a draw.
    std::unordered_multimap<uint64_t,size_t> pipeline_index;
    // native_vk_pipeline_cache: declared before prewarm, so the prewarm thread (which creates pipelines through it) is joined first.
    std::unique_ptr<PipelineCacheStore> vk_cache;
    uint32_t pipeline_slow_log_us=0;   // native_pipeline_slow_log_us
    // native_pipeline_prewarm: its thread is joined and its unadopted pipelines destroyed before the device (declared after it).
    std::unique_ptr<PipelinePrewarm> prewarm;
    BufferPool buffers;
    SetPool sets;
    // The completion fence a pass or a present borrows and hands back after its wait and reset. Creating and destroying one per pass and per present
    // was two driver round trips each (slow with the GPU at its idle clocks): a large share of the presenter thread's CPU in a level. Declared after
    // the device, so it dies before it. It is dropped on a failure (recover) and whenever a pass or present leaves by an exception.
    std::unique_ptr<RenderCommandFence> spare_fence;
    // native_pass_overlap: a pass that reads nothing back is submitted and left running; its owners (command list, framebuffer, arena,
    // descriptor sets, textures, upload buffers) and any retained object the next pass replaces wait here for its fence. The next pass is
    // recorded while the GPU runs it and waits for it only after its own submit - a scene's four passes used to block the presenter four
    // times. Every entry point that may destroy or replace
    // what a pass uses retires them first (retire_in_flight).
    struct InFlight {
        std::unique_ptr<RenderCommandFence> fence;
        std::vector<std::shared_ptr<void>> keep;
    };
    bool pass_overlap=false;
    // native_translated_set_cache: translated draws bind a set from a per-pass cache keyed by their images and samplers, with the seven
    // guest blocks (40-46) as dynamic buffers whose offsets go with the bind. Plume has no dynamic descriptors and writes a fresh set per
    // draw (~15 descriptor writes a translated draw). The set layouts are ours, one per texture-binding list;
    // a translated pipeline's layout is ours too (swapped into the Plume layout object, which then owns and destroys it).
    bool translated_set_cache=false;
    // native_resident_guest_memory: one GPU copy of each translated packet's composite guest memory that carries an identity (built from
    // stream snapshots the draw hook found unchanged), in a persistently mapped buffer, so an unchanged mesh is not copied into the pass
    // arena every draw of every frame (~10 MB a heavy frame, the pass's "buffers" phase). Two halves: new copies fill the active one;
    // when it is full, the other half's entries are dropped (drawn again, they are copied into the new half) and its space is reused
    // once kResidentSafePasses passes have gone by since - a pass in flight is at most a few passes old. (A single ring reused oldest
    // first stalled: the oldest entries are the level's static geometry, drawn every frame.)
    struct ResidentGuestMemory {
        // The upload heap is the GPU's 256 MB BAR window when resizable BAR is off (a 260 MB buffer exceeds it), shared with
        // the pass arenas: two 32 MB halves. slack: the cached set's fixed range past an entry's offset.
        static constexpr uint64_t half=32ull<<20,slack=4ull<<20;
        static constexpr uint64_t kResidentSafePasses=64;
        std::unique_ptr<RenderBuffer> buffer;
        VkBuffer vk=VK_NULL_HANDLE;
        VmaAllocation allocation=nullptr;
        uint8_t* mapped=nullptr;
        uint32_t active=0;
        uint64_t head=0;   // within the active half
        std::array<uint64_t,2> dropped_at{0,0};   // the pass a half's entries were dropped; 0: never held any
        // Half 0 is the active one from the start, so it holds entries (not dropped); half 1 holds none yet. With {true,true} the second
        // switch (back to half 0) skipped the drop: half 0's first entries stayed listed while new copies overwrote their bytes.
        std::array<bool,2> dropped{false,true};
        struct Entry {uint64_t offset=0,size=0;std::array<std::shared_ptr<const void>,2> sources;};
        std::unordered_map<uint64_t,Entry> entries;
        uint64_t hits=0,uploads=0,refusals=0,switches=0;
    };
    bool resident_guest_memory=false;
    // The sampled and block bindings a shader pair declares, merged across both stages, per pair of artifact digests. A pair without both digests
    // is answered into scratch, valid for that one draw.
    struct DeclaredPair {std::vector<uint32_t> sampled,buffers;};
    struct DeclaredPairKey {
        uint64_t vs,ps;size_t vs_size,ps_size;
        bool operator==(const DeclaredPairKey& other) const {return vs==other.vs && ps==other.ps && vs_size==other.vs_size && ps_size==other.ps_size;}
    };
    struct DeclaredPairKeyHash {
        size_t operator()(const DeclaredPairKey& key) const {return size_t((key.vs*0x9E3779B97F4A7C15ull)^key.ps^(uint64_t(key.vs_size)<<32)^key.ps_size);}
    };
    std::unordered_map<DeclaredPairKey,DeclaredPair,DeclaredPairKeyHash> declared_pairs;
    DeclaredPair declared_scratch;
    const DeclaredPair& declared_pair_for(const DrawPacket& packet) {
        const auto& vs=packet.vertex_shader;const auto& ps=packet.pixel_shader;
        const DeclaredPairKey key{vs.spirv_digest,ps.spirv_digest,vs.spirv.size(),ps.spirv.size()};
        const bool keyed=vs.spirv_digest!=0u && ps.spirv_digest!=0u;
        if(keyed)
            if(const auto found=declared_pairs.find(key);found!=declared_pairs.end())return found->second;
        const auto merge=[](std::vector<uint32_t> all,const std::vector<uint32_t>& more) {
            all.insert(all.end(),more.begin(),more.end());
            std::sort(all.begin(),all.end());all.erase(std::unique(all.begin(),all.end()),all.end());
            return all;
        };
        DeclaredPair pair{merge(spirv_sampled_bindings(ps.spirv,0u,ps.spirv_digest),spirv_sampled_bindings(vs.spirv,0u,vs.spirv_digest)),
                          merge(spirv_buffer_bindings(ps.spirv,0u,ps.spirv_digest),spirv_buffer_bindings(vs.spirv,0u,vs.spirv_digest))};
        if(!keyed) {declared_scratch=std::move(pair);return declared_scratch;}
        if(declared_pairs.size()>=8192u)declared_pairs.clear();
        return declared_pairs.emplace(key,std::move(pair)).first->second;
    }
    std::unique_ptr<PassHelpers> pass_helpers;           // helper threads for a pass's independent per-packet work (validation, arena copies)
    std::unique_ptr<UploadHelper> upload_helper;         // native_texture_upload_helper: a pass's new images' staging copies and copy recording
    // native_parallel_record: the secondary buffers and the counters. Declared after the device and before in_flight / batch, so the sets their
    // keep lists hold come back to it before it is destroyed.
    std::unique_ptr<ParallelRecord> parallel_record;
    bool parallel_validate=false;                        // native_parallel_validate
    std::vector<std::exception_ptr> validate_checked;     // what each packet's validation threw, reused between passes
    bool parallel_arena=false;   // native_parallel_arena: the pass's packet-owned arena copies run on the pass helpers after recording
    bool experiment=true;   // set_experiment: the A/B switch for the code under measurement
    bool arena_host_memory=false;   // native_arena_host_memory: the pass arena lives in system memory, not the BAR window
    bool index16=false;   // native_index16: indices that fit 16 bits are uploaded and bound as 16-bit
    ResidentGuestMemory resident_memory;
    // The resident copy's offset for this identity, uploading it on first sight; nullopt when the ring cannot take it now (the caller
    // falls back to the pass arena).
    std::optional<uint64_t> resident_offset(const DrawPacket& packet,uint64_t pass) {
        auto& r=resident_memory;
        if(!r.buffer) {
            r.buffer=device->createBuffer(RenderBufferDesc::UploadBuffer(2*r.half+r.slack,RenderBufferFlag::STORAGE));
            auto* vulkan=checked<VulkanBuffer>(r.buffer);
            r.vk=vulkan->vk;r.allocation=vulkan->allocation;
            void* pointer=nullptr;
            check(vmaMapMemory(vulkan->device->allocator,r.allocation,&pointer),ErrorCode::creation,"resident guest memory map");
            r.mapped=static_cast<uint8_t*>(pointer);
        }
        if((r.hits+r.uploads+r.refusals)%100000==99999)
            std::fprintf(stderr,"native resident guest memory: hits=%llu uploads=%llu refusals=%llu entries=%zu head=%llu MB\n",
                         (unsigned long long)r.hits,(unsigned long long)r.uploads,(unsigned long long)r.refusals,r.entries.size(),
                         (unsigned long long)(r.head>>20));
        if(const auto found=r.entries.find(packet.vertices_identity);found!=r.entries.end()) {
            ++r.hits;
            return found->second.offset;
        }
        const uint64_t size=align_up(vertex_bytes(packet),256);
        if(size==0 || size>r.half/8)return std::nullopt;
        if(r.head+size>r.half) {
            const uint32_t other=1-r.active;
            if(!r.dropped[other]) {
                // The other half's entries go now; its space is reused once no pass in flight can still read it.
                for(auto entry=r.entries.begin();entry!=r.entries.end();)
                    entry=entry->second.offset/r.half==other?r.entries.erase(entry):std::next(entry);
                r.dropped[other]=true;r.dropped_at[other]=pass;
            }
            if(r.dropped_at[other]!=0 && pass-r.dropped_at[other]<r.kResidentSafePasses) {++r.refusals;return std::nullopt;}
            r.active=other;r.head=0;r.dropped[r.active]=false;++r.switches;
        }
        const uint64_t first=uint64_t(r.active)*r.half+r.head;
        write_vertices(packet,r.mapped+first);
        auto* vulkan=checked<VulkanBuffer>(r.buffer);
        check(vmaFlushAllocation(vulkan->device->allocator,r.allocation,first,vertex_bytes(packet)),ErrorCode::creation,"resident guest memory flush");
        r.entries[packet.vertices_identity]={first,size,packet.vertices_sources};
        r.head+=size;
        ++r.uploads;
        return first;
    }
    std::map<std::vector<uint32_t>,VkDescriptorSetLayout> translated_set_layouts;
    VkDescriptorSetLayout translated_set_layout(const std::vector<uint32_t>& texture_bindings) {
        if(const auto found=translated_set_layouts.find(texture_bindings);found!=translated_set_layouts.end())return found->second;
        const std::vector<VkDescriptorSetLayoutBinding> bindings=translated_set_layout_bindings(texture_bindings);
        VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        info.bindingCount=uint32_t(bindings.size());info.pBindings=bindings.data();
        VkDescriptorSetLayout layout=VK_NULL_HANDLE;
        check(vkCreateDescriptorSetLayout(checked<VulkanDevice>(device)->vk,&info,nullptr,&layout),ErrorCode::creation,"translated set layout");
        translated_set_layouts.emplace(texture_bindings,layout);
        return layout;
    }
    std::deque<InFlight> in_flight;   // reaped from the front: a vector shifted every remaining entry (and its keep list) per reap
    // Command lists of completed passes, kept for the next pass: Plume makes a command pool and a buffer for every list, and the main pass made
    // and destroyed one four times a frame (a few percent of the presenter on the Deck). A list goes back here when its pass's fence is reaped.
    std::vector<std::unique_ptr<RenderCommandList>> spare_commands;
    std::unique_ptr<RenderCommandList> take_command_list() {
        if(spare_commands.empty())return queue->createCommandList();
        auto list=std::move(spare_commands.back());
        spare_commands.pop_back();
        // As constructed: begin() resets only the buffer (its pool allows that), and nothing of the last pass's recording state may carry over.
        auto* c=checked<VulkanCommandList>(list);
        c->targetFramebuffer=nullptr;c->activeComputePipelineLayout=nullptr;c->activeGraphicsPipelineLayout=nullptr;
        c->activeRaytracingPipelineLayout=nullptr;c->activeRenderPass=VK_NULL_HANDLE;
        return list;
    }
    void give_back_command_list(std::unique_ptr<RenderCommandList> list) {
        // 64: the ordered postfx chain renders ~22 passes a frame, most of them in flight together; with 8 kept the rest were destroyed
        // and made again every frame (their command pools cost the presenter measurably on the Deck).
        if(list && spare_commands.size()<64)spare_commands.push_back(std::move(list));
    }
    std::shared_ptr<void> command_list_return(std::unique_ptr<RenderCommandList> list) {
        return std::shared_ptr<void>(nullptr,[this,raw=list.release()](void*) {give_back_command_list(std::unique_ptr<RenderCommandList>(raw));});
    }
    std::vector<std::unique_ptr<RenderCommandFence>> spare_fences;
    // The translated sets' per-pass descriptor pools, reset and kept for the next pass instead of destroyed (a pool made and destroyed per
    // pass cost the presenter measurably with the postfx chain's passes). maxSets with each: a pass takes one at least as large.
    std::vector<std::pair<VkDescriptorPool,uint32_t>> spare_translated_pools;
    // native_translated_pool_reserve: a level entry can make many of these pools inside one present
    // (each costly in minor faults): the menus' and load screen's passes leave only small spares, and the entry's heavy passes each need
    // one sized to their 2,000+ packets. In load-screen passes (under 64 packets) up to 4 pools a pass are made, by the same call, until the
    // spares hold N of at least the session's largest pass (or the floor) - so the entry takes them instead of creating them.
    uint32_t translated_pool_reserve=0,translated_pool_reserve_sets=0,translated_sets_max=0;
    uint64_t translated_reserve_made=0,translated_reserve_taken=0,translated_pools_made_in_heavy=0;
    VkDescriptorPool create_translated_pool(VkDevice device_vk,uint32_t capacity) {
        const VkDescriptorPoolSize sizes[]={{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,32*capacity},{VK_DESCRIPTOR_TYPE_SAMPLER,32*capacity},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,6*capacity},{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC,capacity}};
        VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        info.maxSets=capacity;info.poolSizeCount=4;info.pPoolSizes=sizes;
        VkDescriptorPool pool=VK_NULL_HANDLE;
        {DsScope ds(DescriptorTrace::pool);check(vkCreateDescriptorPool(device_vk,&info,nullptr,&pool),ErrorCode::creation,"translated descriptor pool");}
        return pool;
    }
    std::chrono::steady_clock::time_point translated_last_heavy{};
    void fill_translated_pool_reserve(VkDevice device_vk,size_t packets) {
        // A load screen, as preupload reads it: this pass under 64 packets and no pass of 64+ for 250 ms (a gameplay frame's small postfx
        // passes are not one: treating them so made 3072-set pools inside heavy presents). Sized as the miss path makes them (256 sets):
        // only passes of <=5 packets take a translated pool; the entry runs out of spares by count, not by size.
        const auto now=std::chrono::steady_clock::now();
        if(packets>=64) {translated_last_heavy=now;return;}
        if(!translated_pool_reserve || now-translated_last_heavy<std::chrono::milliseconds(250))return;
        const uint32_t want=std::max({translated_sets_max,translated_pool_reserve_sets,256u});
        size_t big=0;
        for(const auto& [pool,capacity]:spare_translated_pools)big+=capacity>=want;
        for(int made=0;made<1 && big<translated_pool_reserve && spare_translated_pools.size()<64;++made,++big) {
            spare_translated_pools.emplace_back(create_translated_pool(device_vk,want),want);
            ++translated_reserve_made;
        }
        if(translated_reserve_made && (translated_reserve_made&15u)==0u && big>=translated_pool_reserve)
            std::fprintf(stderr,"native translated pool reserve: made=%llu taken=%llu made_in_present=%llu max_sets=%u spare=%zu\n",
                         (unsigned long long)translated_reserve_made,(unsigned long long)translated_reserve_taken,
                         (unsigned long long)translated_pools_made_in_heavy,translated_sets_max,spare_translated_pools.size());
    }
    VkDescriptorPool take_translated_pool(VkDevice device_vk,uint32_t sets,uint32_t& capacity) {
        translated_sets_max=std::max(translated_sets_max,sets);
        for(auto it=spare_translated_pools.begin();it!=spare_translated_pools.end();++it)
            if(it->second>=sets) {
                const VkDescriptorPool pool=it->first;capacity=it->second;spare_translated_pools.erase(it);
                if(translated_pool_reserve)++translated_reserve_taken;
                return pool;
            }
        // Made inside a present (none spare): with the reserve on these are what it failed to cover.
        if(translated_pool_reserve && ((++translated_pools_made_in_heavy)&3u)==1u)
            std::fprintf(stderr,"native translated pool reserve: made=%llu taken=%llu made_in_present=%llu max_sets=%u spare=%zu\n",
                         (unsigned long long)translated_reserve_made,(unsigned long long)translated_reserve_taken,
                         (unsigned long long)translated_pools_made_in_heavy,translated_sets_max,spare_translated_pools.size());
        capacity=std::max<uint32_t>(sets,256u);
        const VkDescriptorPoolSize sizes[]={{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,32*capacity},{VK_DESCRIPTOR_TYPE_SAMPLER,32*capacity},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,6*capacity},{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC,capacity}};
        VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        info.maxSets=capacity;info.poolSizeCount=4;info.pPoolSizes=sizes;
        VkDescriptorPool pool=VK_NULL_HANDLE;
        {DsScope ds(DescriptorTrace::pool);check(vkCreateDescriptorPool(device_vk,&info,nullptr,&pool),ErrorCode::creation,"translated descriptor pool");}
        return pool;
    }
    void give_back_translated_pool(VkDevice device_vk,VkDescriptorPool pool,uint32_t capacity) {
        if(spare_translated_pools.size()<64) {
            vkResetDescriptorPool(device_vk,pool,0);
            spare_translated_pools.emplace_back(pool,capacity);
        } else vkDestroyDescriptorPool(device_vk,pool,nullptr);
    }
    // Holds `owner` until the newest in-flight pass completes, or destroys it now when nothing is in flight.
    template<class T> void keep_alive(T& owner) {
        if(!owner)return;
        // In a submission batch the newest work is the batch's, not yet submitted: what it may use is held with it (freeing it with the
        // newest in-flight pass, or now, lost the GPU on the Deck: device lost at the third present of the chain).
        if(batching) {batch.keep.push_back(std::make_shared<T>(std::move(owner)));return;}
        if(in_flight.empty()) {owner.reset();return;}
        in_flight.back().keep.push_back(std::make_shared<T>(std::move(owner)));
    }
    // native_translated_sets_persistent: translated sets kept across passes. An entry's key carries the serials of every owner its descriptors
    // name (texture entries, the pass arena), so a set is only ever matched while those owners are the live ones it was written with; a set
    // whose owners are gone is never matched again (unused, it stays valid to hold) and is retired by age. Sets come from pools that allow
    // freeing one set; a retired set is freed after the newest in-flight pass completes, since a pass in flight may still bind it.
    bool translated_sets_persistent=false;
    struct PersistentTranslatedSet {
        VkDescriptorSetLayout layout=VK_NULL_HANDLE;
        std::vector<std::array<uint64_t,3>> images;
        VkDescriptorSet set=VK_NULL_HANDLE;
        VkDescriptorPool pool=VK_NULL_HANDLE;
        std::shared_ptr<uint64_t> last_use;   // shared with the binding memo entry that hands this set out without a lookup
    };
    std::unordered_map<uint64_t,std::vector<PersistentTranslatedSet>> persistent_sets;
    uint64_t persistent_set_epoch=1;   // bumped when sets are retired: a memo entry's set is used only from the epoch it was taken in
    size_t persistent_set_count=0;
    std::vector<VkDescriptorPool> persistent_pools;   // every pool persistent sets come from (destroyed with the session)
    std::vector<VkDescriptorPool> persistent_free_pools;   // the FREE_DESCRIPTOR_SET pools of today's path (a subset of persistent_pools)
    // native_descriptor_pool_reset: persistent sets come from pools without FREE_DESCRIPTOR_SET, which RADV
    // allocates from by bumping an offset, instead of FREE pools, where once a pool's bump end is reached every allocation searches the
    // pool's sorted set list for a hole and inserts into it (and every free searches and removes): O(sets in the pool) per call at a level
    // entry, when the last level's sets have been retired into holes and ~600 new sets are made in one present. A retired set is not freed:
    // its pool counts its live sets, and a pool that is no longer the one allocated from (sealed) is reset as a whole once its count is 0,
    // after every pass that could bind any of its sets completed (the same release point today's free uses), and reused. Past
    // kResetPoolMax pools with none spare (long-lived sets pinning old pools), new sets take today's FREE pools.
    uint32_t descriptor_pool_reset=0;
    // native_descriptor_pool_reserve (diagnostic): FREE persistent pools made ahead in load-screen passes and
    // taken when the current one is full. A pool made inside an entry present costs milliseconds (minor faults in
    // vkCreateDescriptorPool); made in the load screen the same call costs the entry nothing. The pool is created exactly as the miss path
    // creates it.
    uint32_t descriptor_pool_reserve=0;
    std::vector<VkDescriptorPool> persistent_spare_pools;
    uint64_t reserve_made=0,reserve_taken=0;
    VkDescriptorPool create_free_persistent_pool(VkDevice vk) {
        const uint32_t sets=kPersistentPoolSets;
        const VkDescriptorPoolSize sizes[]={{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,16*sets},{VK_DESCRIPTOR_TYPE_SAMPLER,16*sets},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,6*sets},{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC,sets}};
        VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        info.flags=VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
        info.maxSets=sets;info.poolSizeCount=4;info.pPoolSizes=sizes;
        VkDescriptorPool pool=VK_NULL_HANDLE;
        {DsScope ds(DescriptorTrace::pool);check(vkCreateDescriptorPool(vk,&info,nullptr,&pool),ErrorCode::creation,"persistent translated descriptor pool");}
        persistent_pools.push_back(pool);   // destroyed with the session, used or not
        return pool;
    }
    // At a load-screen pass (fewer than 64 packets): one spare pool made if the reserve is short.
    void fill_pool_reserve(size_t packets) {
        if(!descriptor_pool_reserve || packets>=64 || persistent_spare_pools.size()>=descriptor_pool_reserve)return;
        persistent_spare_pools.push_back(create_free_persistent_pool(checked<VulkanDevice>(device)->vk));
        if((++reserve_made&7u)==1u)
            std::fprintf(stderr,"native descriptor pool reserve: made=%llu taken=%llu spare=%zu\n",(unsigned long long)reserve_made,
                         (unsigned long long)reserve_taken,persistent_spare_pools.size());
    }
    struct ResetPoolState {uint32_t live=0;bool sealed=false;};
    std::unordered_map<VkDescriptorPool,ResetPoolState> reset_pools;
    std::vector<VkDescriptorPool> reset_spare;
    VkDescriptorPool reset_current=VK_NULL_HANDLE;
    uint64_t reset_made=0,reset_resets=0,reset_fallbacks=0,reset_allocs=0,reset_logged=0;
    std::shared_ptr<bool> reset_alive=std::make_shared<bool>(true);
    static constexpr size_t kResetPoolMax=24;
    static constexpr uint32_t kPersistentPoolSets=2048;
    static constexpr uint64_t kPersistentSetAge=480;   // passes unused before a set is retired (about two seconds at four passes a frame)
    static constexpr size_t kPersistentSetLimit=12288;
    // The translated blocks (bindings 40-46) of a draw whose set is kept across passes: one ring for the session, so the buffer a cached
    // set names is the same every pass (the pass arenas are pooled buffers whose identity does not repeat on the Deck, and the pool cannot
    // grow there). A pass's span of the ring is released when its fence is reaped; an allocation that would overrun unreleased space
    // waits for the oldest pass in flight, and falls back to the pass arena when nothing is left to wait for. The fixed ranges a cached set
    // binds (16 KB of uniform block, kRingMemoryRange of guest memory) always fit past an allocation: the ring keeps that much at its end.
    struct TranslatedRing {
        static constexpr uint64_t size=64ull<<20;
        std::unique_ptr<RenderBuffer> buffer;
        VmaAllocation allocation=nullptr;
        uint8_t* mapped=nullptr;
        uint64_t head=0,written=0,released=0,serial=0;
    } ring;
    static constexpr uint64_t kRingMemoryRange=1ull<<20;
    // native_translated_binding_memo: a translated draw's texture bindings kept across frames. In a steady view a draw binds the same resident
    // textures with the same samplers every frame, and the bind loop (lookups, metadata checks, sampler keys) was most of the presenter's
    // descriptor phase. An entry is the loop's result for one binding signature (pixel program, slots, each texture's snapshot and sampler
    // state); it names resident entries by pointer, which stay valid until an entry is erased, so it is used only while no resident texture has
    // been erased since it was made (resident_epoch) and no resolve target has appeared or changed (resolve_epoch: a resolve target at a
    // texture's address replaces it in the bind loop).
    uint64_t resident_epoch=1,resolve_epoch=1;
    struct BindingMemo {
        struct Texture {
            const void* snapshot=nullptr;
            uint32_t width=0,height=0,row_bytes=0,format=0,dimension=0,guest_address=0;
            std::vector<TexturePacket::MipLevel> mips;
            std::array<uint32_t,6> sampler_state{};   // min, mag, mip filter, address u, v, anisotropy
            uint32_t binding=0;
            RenderTexture* bound=nullptr;
            RenderTextureView* view=nullptr;
            RenderSampler* sampler=nullptr;
            void* entry=nullptr;     // the Impl::ResidentTexture it binds
            uint64_t serial=0;
            bool shared=false;       // a plain (not arrayed) image the pass's shared map lists
            int32_t cascade=-1;      // native_persistent_cascades: a shadow cascade's slot (0 or 1; its image is the session's, by serial)
            bool resolved=false;     // the cascade is bound through its resolved image
        };
        uint64_t digest=0;size_t spirv_size=0;
        std::vector<uint32_t> texture_bindings;
        std::vector<Texture> textures;
        uint64_t resident_epoch=0,resolve_epoch=0,last_use=0;
        uint64_t textures_refreshed=0;   // native_lean_lazy_last_use: the pass its resident textures' last use was last set by a lean draw
        // The persistent set this signature's draws bind when their blocks are in the translated ring (then the set's every input is fixed by
        // the signature), with the epoch it was taken in and the set entry's last-use cell.
        VkDescriptorSet set=VK_NULL_HANDLE;
        uint64_t set_epoch=0;
        std::shared_ptr<uint64_t> set_use;
        bool set_resident=false;   // whether that set binds the guest memory from the resident ring (the draw must make the same choice)
        bool dead=false;   // native_memo_precise_invalidation: a texture it binds was evicted
        // native_lean_memo_summary: `textures`' size and how many of them are cascades, set when the memo is made (its textures never change
        // after). In the struct's tail padding, on the line memo_stale's `dead` is read from: a lean draw learns them without touching
        // `textures` (the vector's line and each entry's).
        uint16_t summary_textures=0;
        uint8_t summary_cascades=0;
        bool summarized=false;
    };
    bool memo_precise=false;
    // Whether a memo no longer describes resident images: one of its textures evicted (precise), or any eviction since it was made.
    bool memo_stale(const BindingMemo& memo) const {return memo_precise?memo.dead:memo.resident_epoch!=resident_epoch;}
    // Whether a memo's persistent set is still allocated: its own last-use cell not marked retired (precise), or no set retired since.
    static constexpr uint64_t kRetiredSet=UINT64_MAX;
    bool memo_set_live(const BindingMemo& memo) const {
        if(!memo.set)return false;
        return memo_precise?memo.set_use && *memo.set_use!=kRetiredSet:memo.set_epoch==persistent_set_epoch;
    }
    // A deque per bucket: an entry's address survives later entries (native_parallel_lean plans keep pointers across the pass); the
    // generation moves when every entry goes (the clear at the count limit).
    std::unordered_map<uint64_t,std::deque<BindingMemo>> binding_memos;
    // native_lean_binding_ids: the memo each interned binding id last found or made (with the id's and the memos' generations).
    struct MemoById {BindingMemo* memo=nullptr;uint32_t id_generation=0;uint64_t memo_generation=0;};
    std::unordered_map<uint32_t,MemoById> memo_by_binding;
    std::atomic<uint64_t> lean_id_hits{0},lean_id_misses{0},lean_id_checked{0},lean_id_differ{0};
    uint64_t binding_memo_generation=1;
    uint64_t binding_memo_hits=0,binding_memo_misses=0;
    size_t binding_memo_count=0;
    bool translated_binding_memo=false;
    // native_translated_lean_path: translated pipelines by their state (TranslatedPipelineState), filled by the full preparation.
    bool translated_lean_path=false;
    bool lean_block_reuse=false;
    std::unordered_map<uint64_t,std::vector<std::pair<TranslatedPipelineState,std::shared_ptr<PipelineBundle>>>> translated_pipelines;
    // native_lean_pipeline_ids: the bundle a pipeline id (with the composer's live words) last named, valid while the id's table generation and
    // translated_pipeline_generation (moved when translated_pipelines is cleared) are the ones recorded.
    struct PipelineById {std::shared_ptr<PipelineBundle> bundle;uint32_t id_generation=0;uint64_t cache_generation=0;std::array<uint32_t,4> live{};};
    std::unordered_map<uint64_t,PipelineById> pipeline_by_id;
    uint64_t translated_pipeline_generation=1;
    std::atomic<uint64_t> lean_pipeline_hits{0},lean_pipeline_misses{0},lean_pipeline_differ{0};
    // native_template_presenter_state: 0 off, 1 on, 2 verify, 3 the lookups only; template_system: modes 1-2 with the resident
    // ring (the template's system block is copied once into a pair of halves of its own and bound there). session_serial stamps the states
    // with this session (a memo pointer of another session names nothing).
    uint32_t template_state=0;
    bool template_system=false;
    const uint64_t session_serial=new_resource_serial();
    // Counts (the presenter thread's commits), and mode 2's compares (made by the plans too, so atomic).
    uint64_t tstate_commits=0,tstate_memo_hits=0,tstate_memo_fills=0,tstate_bundle_hits=0,tstate_bundle_fills=0;
    uint64_t tstate_system_hits=0,tstate_system_placed=0,tstate_system_refused=0;
    std::atomic<uint64_t> tstate_checked{0},tstate_differ{0};
    uint64_t lean_records_drawn=0,lean_records_checked=0,lean_records_differ=0;   // native_lean_records: compact entries recorded; mode 2's compares
    size_t translated_pipeline_count=0;
    uint64_t lean_draws=0,lean_declined=0;
    // Why plan_lean declined (measurement): 0 native depth texture, 1 no texture, 2 guest memory too big, 3 a cascade, 4 an unshared image,
    // 5 a block too big, 6 too many textures, 7 no memo bucket, 8 no memo entry, 9 memo without a set, 10 set resident or stale, 11 no
    // pipeline bucket, 12 no pipeline. Counted by the helpers that plan in parallel too.
    std::array<std::atomic<uint64_t>,13> lean_decline_reasons{};
    bool parallel_lean=false;   // native_parallel_lean: the lean plans are made on the pass helpers before the preparation loop
    // native_pass_scratch_reuse: render_pass_impl's per-draw tables (its own PassScratch type), kept across passes.
    bool pass_scratch_reuse=false;
    std::shared_ptr<void> pass_scratch;
    static constexpr uint64_t kRingSlack=kRingMemoryRange+(16ull<<10);
    // native_lean_resident_memory: a lean draw's composite guest memory that has an identity (every placed stream an unchanged snapshot, ~83%
    // of stream uses on the centre nodes) is copied once into a region of the ring's own buffer past the ring (so the persistent sets, which
    // bind the ring buffer at 46 with a dynamic offset, need no change) and bound there while it stays. Two halves: new copies fill the active
    // one; when it is full the other half's entries are dropped and its space is reused once the ring has released everything written before
    // the drop (every pass that could read the dropped copies has been reaped). A draw the region cannot take now copies into the ring as before.
    // The indices have two halves of their own past the guest memory's (native_lean_resident_indices): sharing the guest memory's halves
    // doubled what they hold, so they switched (dropping a half) twice as often and refused several times the draws.
    // native_fetch_resident: the shared fetch blocks (native_shared_fetch_block) get a third pair, past the others, of 4 MB halves (768-byte
    // blocks at 256-byte alignment: ~5,000 a half, against ~2,000 draws a heavy frame), and one 256-byte zero block after it (the bool/loop
    // block of every draw without shader_controls). Their slots are on the blocks (SharedFetchBlock::resident), so the pair keeps no map.
    struct LeanResident {
        static constexpr uint64_t half=32ull<<20,fetch_half=4ull<<20;
        struct Halves {
            uint64_t base=0;   // the first half's offset in the ring buffer
            uint64_t half_bytes=LeanResident::half;
            uint32_t active=0;
            uint64_t head=0;
            std::array<uint64_t,2> dropped_written{0,0};   // ring.written (+1) when a half's entries were dropped
            // Half 0 is active from the start and holds entries; half 1 holds none yet. With {true,true} the second switch (back to half 0)
            // neither erased half 0's entries nor moved its epoch, so its first fill's entries and slots named bytes the new copies overwrote
            // and no pass in flight was waited for (native_index_resident_slot=2 reports the differences, all in the index halves' half 0).
            std::array<bool,2> dropped{false,true};
            std::array<uint64_t,2> epoch{fresh_resident_epoch(),fresh_resident_epoch()};   // a new one when a half's entries are dropped (the slots
                                                                                          // of native_index_resident_slot / native_fetch_resident go stale with it)
            uint64_t refusals=0,switches=0;
        };
        Halves memory{TranslatedRing::size},indices{TranslatedRing::size+2*half},fetch;   // fetch: base and half_bytes set by the session
        struct Entry {uint64_t offset=0;std::array<std::shared_ptr<const void>,2> sources;};
        std::unordered_map<uint64_t,Entry> entries;
        std::unordered_map<uint64_t,Entry> index_entries;   // the expanded indices, by DrawPacket::indices_identity (bound as the index buffer)
        std::unordered_map<uint64_t,Entry> fetch_entries;   // always empty (lean_resident_place's map for the fetch pair)
        // native_template_presenter_state: the templates' system blocks (512 bytes at 256-byte alignment, ~8,000 a half), past the fetch
        // pair's region; their slots are on the template states. base and half_bytes set by the session.
        Halves system;
        std::unordered_map<uint64_t,Entry> system_entries;   // always empty (lean_resident_place's map for the system pair)
        ResidentTable table,index_table;   // native_resident_table: `entries` and `index_entries` as flat tables (mode 2 keeps both and compares)
        uint64_t hits=0,uploads=0,index_hits=0,index_uploads=0,fetch_hits=0,fetch_uploads=0,zero_binds=0;
        uint64_t table_lookups=0,table_checked=0,table_differ=0;
    } lean_resident_memory;
    bool lean_resident=false,lean_resident_indices=false,lean_untextured=false;
    uint32_t index_resident_slot=0;   // native_index_resident_slot: 1 on, 2 on with a byte compare of every hit
    uint64_t index_slot_checked=0,index_slot_differ=0;
    uint32_t fetch_resident=0;   // native_fetch_resident: 1 on, 2 on with a byte compare of every hit (and of the zero block at each bind)
    uint64_t fetch_checked=0,fetch_differ=0;
    // native_template_fetch_blocks: the draw templates' shared fetch blocks bound from the fetch pair (1), or placed there and compared while
    // today's ring copy draws (2). It uses native_fetch_resident's pair and slots, not its zero bool/loop block.
    uint32_t template_fetch=0;
    uint64_t template_fetch_checked=0,template_fetch_differ=0;
    bool fetch_pair() const {return fetch_resident || template_fetch;}
    uint32_t resident_table=0;   // native_resident_table: 1 the flat tables, 2 both the tables and the maps, each lookup compared (the maps answer)
    uint32_t block_prefetch=0;   // native_block_prefetch: how many packets ahead the draw loop fetches the blocks a translated draw copies (0 off)
    uint64_t block_prefetch_packets=0,block_prefetch_lines=0,block_prefetch_slots=0;
    // native_lean_memo_summary: 1 a memo's counts stand in for its texture walks where it binds no cascade, 2 the same with every use's walk
    // compared against the counts. The lean commit's walk was a measurable share of a heavy Deck frame (the counter loop's cascade
    // test and the look-ahead's entry prefetches - a cold line per texture, for an entry the commit writes once in 16 passes),
    // and the plan's validity loop more on the presenter plus the helpers' share.
    uint32_t lean_memo_summary=0;
    bool lean_prefetch_fit=false;   // native_lean_prefetch_fit (hints only)
    std::atomic<uint64_t> memo_summary_checked{0},memo_summary_differ{0};   // mode 2's compares (the helpers' plans compare too)
    uint64_t memo_summary_skips=0;   // lean commits that took the counts instead of the walk (presenter thread only)
    // native_lean_memo_summary: the counts of a memo just made (its textures are final once it is in its bucket).
    void summarize_memo(BindingMemo& memo) const {
        if(!lean_memo_summary || memo.textures.size()>UINT16_MAX)return;
        size_t cascades=0;
        for(const auto& t:memo.textures)cascades+=t.cascade>=0;
        if(cascades>UINT8_MAX)return;
        memo.summary_textures=uint16_t(memo.textures.size());memo.summary_cascades=uint8_t(cascades);memo.summarized=true;
    }
    // Whether the counts may stand in for a walk of this memo's textures (a summarized memo that binds no cascade); mode 2 walks it anyway
    // and counts a memo whose walk disagrees with its counts.
    bool memo_summary_usable(const BindingMemo& memo) {
        if(!lean_memo_summary || !memo.summarized)return false;
        if(lean_memo_summary>=2) {
            size_t cascades=0;
            for(const auto& t:memo.textures)cascades+=t.cascade>=0;
            const uint64_t checked=memo_summary_checked.fetch_add(1,std::memory_order_relaxed)+1;
            if((memo.textures.size()!=memo.summary_textures || cascades!=memo.summary_cascades) &&
               memo_summary_differ.fetch_add(1,std::memory_order_relaxed)<8u)
                std::fprintf(stderr,"native lean memo summary: differ (textures %zu against %u, cascades %zu against %u), checked=%llu\n",
                             memo.textures.size(),unsigned(memo.summary_textures),cascades,unsigned(memo.summary_cascades),(unsigned long long)checked);
        }
        return memo.summary_cascades==0;
    }
    // native_resident_table: one lookup in `table` (the flat form of `map`), as mode 1 answers it or (mode 2) compared against the map's
    // answer, which is the one returned; the entry's offset or nullopt.
    std::optional<uint64_t> resident_lookup(ResidentTable& table,const std::unordered_map<uint64_t,LeanResident::Entry>& map,uint64_t key,
                                            const char* what) {
        auto& r=lean_resident_memory;
        const auto* slot=table.find(key);
        const std::optional<uint64_t> flat=slot?std::optional<uint64_t>(slot->offset):std::nullopt;
        if((++r.table_lookups&0x3FFFFu)==0)
            std::fprintf(stderr,"native resident table: lookups=%llu memory size=%zu capacity=%zu rebuilds=%llu indices size=%zu capacity=%zu "
                                "rebuilds=%llu checked=%llu differ=%llu\n",
                         (unsigned long long)r.table_lookups,r.table.count,r.table.capacity(),(unsigned long long)r.table.rebuilds,
                         r.index_table.count,r.index_table.capacity(),(unsigned long long)r.index_table.rebuilds,
                         (unsigned long long)r.table_checked,(unsigned long long)r.table_differ);
        if(resident_table<2)return flat;
        const auto found=map.find(key);
        const std::optional<uint64_t> mapped=found!=map.end()?std::optional<uint64_t>(found->second.offset):std::nullopt;
        ++r.table_checked;
        if(flat!=mapped && (++r.table_differ<=8u))
            std::fprintf(stderr,"native resident table: %s %016llx differs: table %lld map %lld, checked=%llu\n",what,(unsigned long long)key,
                         flat?(long long)*flat:-1ll,mapped?(long long)*mapped:-1ll,(unsigned long long)r.table_checked);
        return mapped;
    }
    // The resident entry's insertion: into the table (modes 1, 2) and the map (off, or mode 2).
    void resident_insert(ResidentTable& table,std::unordered_map<uint64_t,LeanResident::Entry>& map,uint64_t key,uint64_t offset,
                         const std::array<std::shared_ptr<const void>,2>& sources) {
        if(resident_table)table.insert(key,offset,sources);
        if(resident_table!=1)map[key]={offset,sources};
    }
    uint64_t ring_buffer_size() const {return block_heap_base()+(block_heap_bytes?block_heap_bytes+kTranslatedBlockRange:0);}
    // native_block_heap: after the index heap; a block is bound with the fixed range (kTranslatedBlockRange), so that much stays past its end.
    uint64_t block_heap_base() const {return index_heap_base()+index_heap_bytes;}
    uint64_t block_heap_bytes=0;   // native_block_heap (MB << 20; 0 off)
    uint32_t block_heap_generation=0,block_heap_verify=0;
    bool block_heap_tried=false;
    uint64_t block_heap_draws=0,block_heap_system_copied=0,block_heap_unplaced=0,block_heap_checked=0,block_heap_differ=0,
             block_heap_bytes_bound=0;
    uint64_t block_heap_tsc0=0;   // the census's TSC rate: ticks against steady_clock since the activation
    std::chrono::steady_clock::time_point block_heap_clock0{};
    // native_index_heap: the heap is the ring buffer's last region, past the ring and the resident regions.
    uint64_t index_heap_base() const {
        return TranslatedRing::size+(lean_resident?2*LeanResident::half*(lean_resident_indices?2:1)+(fetch_pair()?2*LeanResident::fetch_half+256:0)+
                                     (template_system?2*LeanResident::fetch_half:0)+kRingSlack:0);
    }
    uint64_t index_heap_bytes=0;   // native_index_heap (MB << 20; 0 off)
    uint32_t index_heap_generation=0,index_heap_verify=0;
    bool index_heap_tried=false;
    uint64_t index_heap_draws=0,index_heap_bytes_bound=0,index_heap_copied=0,index_heap_copied_bytes=0,index_heap_unviewed=0,
             index_heap_checked=0,index_heap_differ=0;
    uint64_t fetch_zero_offset() const {return lean_resident_memory.fetch.base+2*LeanResident::fetch_half;}
    // native_fetch_resident: the resident copy's offset for a shared fetch block, copying it in on first sight (and again once its half has been
    // dropped); nullopt when the region cannot take it now (the draw copies the block into the ring as before).
    std::optional<uint64_t> lean_resident_fetch_offset(const SharedFetchBlock& block) {
        auto& r=lean_resident_memory;
        constexpr uint64_t bytes=sizeof(block.words);
        if(block.resident.epoch!=0) {
            const uint64_t at_half=(block.resident.offset-r.fetch.base)/r.fetch.half_bytes;
            if(block.resident.offset>=r.fetch.base && at_half<2 && block.resident.epoch==r.fetch.epoch[at_half]) {
                ++r.fetch_hits;
                if(fetch_resident>=2) {   // verify: the resident bytes are the block's
                    ++fetch_checked;
                    if(std::memcmp(ring.mapped+block.resident.offset,block.words.data(),bytes)!=0 && (++fetch_differ<=8u))
                        std::fprintf(stderr,"native fetch resident: differ at %llx, checked=%llu\n",(unsigned long long)block.resident.offset,
                                     (unsigned long long)fetch_checked);
                }
                if((r.fetch_hits&0x3FFFFu)==0)
                    std::fprintf(stderr,"native fetch resident: hits=%llu uploads=%llu refusals=%llu switches=%llu zero=%llu checked=%llu differ=%llu\n",
                                 (unsigned long long)r.fetch_hits,(unsigned long long)r.fetch_uploads,(unsigned long long)r.fetch.refusals,
                                 (unsigned long long)r.fetch.switches,(unsigned long long)r.zero_binds,(unsigned long long)fetch_checked,
                                 (unsigned long long)fetch_differ);
                return block.resident.offset;
            }
        }
        const auto first=lean_resident_place(r.fetch,r.fetch_entries,bytes);
        if(!first)return std::nullopt;
        std::memcpy(ring.mapped+*first,block.words.data(),bytes);   // 768 bytes: straight in (a deferred copy would leave a same-pass hit unwritten)
        block.resident.offset=*first;
        block.resident.epoch=r.fetch.epoch[(*first-r.fetch.base)/r.fetch.half_bytes];
        ++r.fetch_uploads;
        return first;
    }
    // The resident copy's offset in the ring buffer for this packet's guest memory, copying it in on first sight (copy(at));
    // nullopt when the region cannot take it now.
    template<class Copy> std::optional<uint64_t> lean_resident_offset(const DrawPacket& packet,Copy&& copy) {
        auto& r=lean_resident_memory;
        if((r.hits+r.uploads+r.memory.refusals)%200000==199999)
            std::fprintf(stderr,"native lean resident memory: hits=%llu uploads=%llu refusals=%llu switches=%llu entries=%zu index hits=%llu uploads=%llu "
                                "entries=%zu slot checked=%llu differ=%llu\n",
                         (unsigned long long)r.hits,(unsigned long long)r.uploads,(unsigned long long)(r.memory.refusals+r.indices.refusals),
                         (unsigned long long)(r.memory.switches+r.indices.switches),r.entries.size(),(unsigned long long)r.index_hits,(unsigned long long)r.index_uploads,
                         r.index_entries.size(),(unsigned long long)index_slot_checked,(unsigned long long)index_slot_differ);
        if(resident_table) {
            if(const auto offset=resident_lookup(r.table,r.entries,packet.vertices_identity,"memory")) {++r.hits;return offset;}
        } else if(const auto found=r.entries.find(packet.vertices_identity);found!=r.entries.end()) {++r.hits;return found->second.offset;}
        const auto first=lean_resident_place(lean_resident_memory.memory,lean_resident_memory.entries,vertex_bytes(packet),&r.table);
        if(!first)return std::nullopt;
        copy(*first);
        resident_insert(r.table,r.entries,packet.vertices_identity,*first,packet.vertices_sources);
        ++r.uploads;
        return first;
    }
    // native_lean_pre: a hit lean_resident_offset would return, found before the loop (the table's offset for the identity, with neither half
    // of the region dropped since): the same counters and logs as that call's hit, nothing else.
    void lean_resident_hit_counted() {
        auto& r=lean_resident_memory;
        if((r.hits+r.uploads+r.memory.refusals)%200000==199999)
            std::fprintf(stderr,"native lean resident memory: hits=%llu uploads=%llu refusals=%llu switches=%llu entries=%zu index hits=%llu uploads=%llu "
                                "entries=%zu slot checked=%llu differ=%llu\n",
                         (unsigned long long)r.hits,(unsigned long long)r.uploads,(unsigned long long)(r.memory.refusals+r.indices.refusals),
                         (unsigned long long)(r.memory.switches+r.indices.switches),r.entries.size(),(unsigned long long)r.index_hits,(unsigned long long)r.index_uploads,
                         r.index_entries.size(),(unsigned long long)index_slot_checked,(unsigned long long)index_slot_differ);
        if((++r.table_lookups&0x3FFFFu)==0)
            std::fprintf(stderr,"native resident table: lookups=%llu memory size=%zu capacity=%zu rebuilds=%llu indices size=%zu capacity=%zu "
                                "rebuilds=%llu checked=%llu differ=%llu\n",
                         (unsigned long long)r.table_lookups,r.table.count,r.table.capacity(),(unsigned long long)r.table.rebuilds,
                         r.index_table.count,r.index_table.capacity(),(unsigned long long)r.index_table.rebuilds,
                         (unsigned long long)r.table_checked,(unsigned long long)r.table_differ);
        ++r.hits;
    }
    // The same for the packet's expanded 32-bit indices (DrawPacket::indices_identity).
    template<class Copy> std::optional<uint64_t> lean_resident_index_offset(const DrawPacket& packet,Copy&& copy) {
        auto& r=lean_resident_memory;
        if(index_resident_slot && packet.indices_view && packet.indices_source) {
            // native_index_resident_slot: a packet whose indices are a view of a shared decode finds its resident copy on the decode itself -
            // no map. The slot holds while the half it was placed in has not been dropped since (the half's epoch).
            const auto* decode=static_cast<const TitleSceneIndices*>(packet.indices_source.get());
            const uint64_t bytes=packet.indices_size()*4;
            if(decode->resident.epoch!=0) {
                const uint32_t at_half=uint32_t((decode->resident.offset-r.indices.base)/LeanResident::half);
                if(at_half<2 && decode->resident.epoch==r.indices.epoch[at_half]) {
                    ++r.index_hits;
                    if(index_resident_slot>=2) {   // verify: the resident bytes are the decode's
                        ++index_slot_checked;
                        if(std::memcmp(ring.mapped+decode->resident.offset,packet.indices_data(),size_t(bytes))!=0 &&
                           (++index_slot_differ<=8u))
                            std::fprintf(stderr,"native index resident slot: differ at %llx (%llu bytes), checked=%llu\n",
                                         (unsigned long long)decode->resident.offset,(unsigned long long)bytes,(unsigned long long)index_slot_checked);
                    }
                    return decode->resident.offset;
                }
            }
            // The map is still the halves' own: packets that are not views (a rebased base vertex) keep their entries there.
            const auto first=lean_resident_place(lean_resident_memory.indices,lean_resident_memory.index_entries,bytes,&r.index_table);
            if(!first)return std::nullopt;
            copy(packet.indices_data(),bytes,*first);
            const uint32_t at_half=uint32_t((*first-r.indices.base)/LeanResident::half);
            decode->resident.offset=*first;
            decode->resident.epoch=r.indices.epoch[at_half];
            ++r.index_uploads;
            return first;
        }
        if(resident_table) {
            if(const auto offset=resident_lookup(r.index_table,r.index_entries,packet.indices_identity,"indices")) {++r.index_hits;return offset;}
        } else if(const auto found=r.index_entries.find(packet.indices_identity);found!=r.index_entries.end()) {++r.index_hits;return found->second.offset;}
        const uint64_t bytes=packet.indices_size()*4;
        const auto first=lean_resident_place(lean_resident_memory.indices,lean_resident_memory.index_entries,bytes,&r.index_table);
        if(!first)return std::nullopt;
        copy(packet.indices_data(),bytes,*first);
        resident_insert(r.index_table,r.index_entries,packet.indices_identity,*first,{packet.indices_source,nullptr});
        ++r.index_uploads;
        return first;
    }
    // Space for `bytes` in the active half (switching halves when it is full, once the other's dropped entries can no longer be read).
    // `table`: the map's flat form (native_resident_table), dropped from with it.
    std::optional<uint64_t> lean_resident_place(LeanResident::Halves& r,std::unordered_map<uint64_t,LeanResident::Entry>& map,uint64_t bytes,
                                                ResidentTable* table=nullptr) {
        const uint64_t half=r.half_bytes;
        const uint64_t size=align_up(bytes,256);
        if(size==0 || size>kRingMemoryRange)return std::nullopt;
        if(r.head+size>half) {
            const uint32_t other=1-r.active;
            if(!r.dropped[other]) {
                for(auto entry=map.begin();entry!=map.end();)
                    entry=(entry->second.offset-r.base)/half==other?map.erase(entry):std::next(entry);
                if(table && table->count)table->retain([&](uint64_t offset){return (offset-r.base)/half!=other;});
                r.epoch[other]=fresh_resident_epoch();
                r.dropped[other]=true;r.dropped_written[other]=ring.written+1;
            }
            if(ring.released<r.dropped_written[other]) {++r.refusals;return std::nullopt;}
            r.active=other;r.head=0;r.dropped[other]=false;++r.switches;
        }
        const uint64_t first=r.base+uint64_t(r.active)*half+r.head;
        r.head+=size;
        return first;
    }
    // Waits for the oldest pass in flight and reaps it (its owners, its ring span); false when nothing is in flight.
    bool wait_oldest_in_flight() {
        if(in_flight.empty())return false;
        auto* d=checked<VulkanDevice>(device);
        auto* f=checked<VulkanCommandFence>(in_flight.front().fence);
        const auto wait=vkWaitForFences(d->vk,1,&f->vk,VK_TRUE,5'000'000'000ULL);
        if(wait==VK_TIMEOUT) {std::fputs("native replay: terminal GPU timeout (translated ring)\n",stderr);std::_Exit(124);}
        check(wait,ErrorCode::submit,"translated ring wait");
        check(vkResetFences(d->vk,1,&f->vk),ErrorCode::submit,"translated ring fence reset");
        spare_fences.push_back(std::move(in_flight.front().fence));
        in_flight.pop_front();
        return true;
    }
    // `bytes` at a 256-byte boundary in the ring, copied from `data`; nullopt when the ring cannot take it now.
    void ensure_ring() {
        auto& r=ring;
        if(r.buffer)return;
        r.buffer=device->createBuffer(RenderBufferDesc::UploadBuffer(ring_buffer_size(),
            RenderBufferFlag::STORAGE|RenderBufferFlag::CONSTANT|RenderBufferFlag::INDEX));   // INDEX: resident indices (native_lean_resident_memory)
        auto* vulkan=checked<VulkanBuffer>(r.buffer);
        r.allocation=vulkan->allocation;
        void* pointer=nullptr;
        check(vmaMapMemory(vulkan->device->allocator,r.allocation,&pointer),ErrorCode::creation,"translated ring map");
        r.mapped=static_cast<uint8_t*>(pointer);
        r.serial=new_resource_serial();
        if(fetch_resident)std::memset(r.mapped+fetch_zero_offset(),0,256);   // native_fetch_resident's zero bool/loop block, written once
    }
    // native_index_heap: at a pass's start, before it binds anything. The heap is activated over the ring buffer's last region once (the decoders
    // then place their triangles there), and the blocks freed since the last pass go to the newest submission: they are reused only when it
    // completes, and every pass that could have bound them was recorded before they were freed (a pass holds the decodes its packets name).
    void index_heap_pass_start() {
        block_heap_pass_start();
        if(!index_heap_bytes)return;
        if(!index_heap_generation && !index_heap_tried) {
            index_heap_tried=true;
            ensure_ring();
            index_heap_generation=index_heap_activate(ring.mapped+index_heap_base(),index_heap_base(),index_heap_bytes);
            std::fprintf(stderr,"native index heap: %s, %.0f MB at ring buffer offset %.0f MB (generation %u), verify every %u\n",
                         index_heap_generation?"active":"refused (another session holds it)",double(index_heap_bytes)/1048576.0,
                         double(index_heap_base())/1048576.0,index_heap_generation,index_heap_verify);
        }
        if(!index_heap_generation)return;
        if(auto freed=index_heap_take_freed())keep_alive(freed);
    }
    // native_block_heap: the same, for the packets' guest blocks (the converters place them once it is active).
    void block_heap_pass_start() {
        if(!block_heap_bytes)return;
        if(!block_heap_generation && !block_heap_tried) {
            block_heap_tried=true;
            ensure_ring();
            block_heap_generation=lean_heap_activate(ring.mapped+block_heap_base(),block_heap_base(),block_heap_bytes);
            block_heap_tsc0=__rdtsc();block_heap_clock0=std::chrono::steady_clock::now();
            std::fprintf(stderr,"native block heap: %s, %.0f MB at ring buffer offset %.0f MB (generation %u), verify every %u\n",
                         block_heap_generation?"active":"refused (another session holds it)",double(block_heap_bytes)/1048576.0,
                         double(block_heap_base())/1048576.0,block_heap_generation,block_heap_verify);
        }
        if(!block_heap_generation)return;
        if(auto freed=lean_heap_take_freed())keep_alive(freed);
    }
    std::optional<uint64_t> ring_reserve(uint64_t bytes) {
        auto& r=ring;
        ensure_ring();
        if(bytes+kRingSlack>r.size)return std::nullopt;
        uint64_t offset=align_up(r.head,256),take=offset-r.head+bytes;
        if(offset+bytes+kRingSlack>r.size) {offset=0;take=r.size-r.head+bytes;}   // wrap: the rest of the ring is skipped
        while(r.size-(r.written-r.released)<take)
            if(!wait_oldest_in_flight())return std::nullopt;
        r.written+=take;r.head=offset+bytes;
        return offset;
    }
    // The ring span this pass wrote, released with the pass: held by its in-flight entry, or released now when the pass was waited for.
    std::shared_ptr<void> ring_release() {
        const uint64_t end=ring.written;
        return std::shared_ptr<void>(nullptr,[this,end](void*) {ring.released=std::max(ring.released,end);});
    }
    VkDescriptorPool make_persistent_pool(VkDevice vk,bool free_sets) {
        const uint32_t sets=kPersistentPoolSets;
        const VkDescriptorPoolSize sizes[]={{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,16*sets},{VK_DESCRIPTOR_TYPE_SAMPLER,16*sets},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,6*sets},{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC,sets}};
        VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        info.flags=free_sets?VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT:0u;
        info.maxSets=sets;info.poolSizeCount=4;info.pPoolSizes=sizes;
        VkDescriptorPool pool=VK_NULL_HANDLE;
        {DsScope ds(DescriptorTrace::pool);check(vkCreateDescriptorPool(vk,&info,nullptr,&pool),ErrorCode::creation,"persistent translated descriptor pool");}
        persistent_pools.push_back(pool);
        return pool;
    }
    void log_reset_pools(const char* when) {
        std::fprintf(stderr,"native descriptor pool reset: %s pools=%zu spare=%zu made=%llu resets=%llu allocs=%llu fallbacks=%llu sets=%zu\n",when,
                     reset_pools.size(),reset_spare.size(),(unsigned long long)reset_made,(unsigned long long)reset_resets,
                     (unsigned long long)reset_allocs,(unsigned long long)reset_fallbacks,persistent_set_count);
    }
    // native_descriptor_pool_reset: a set from the current reset pool (sealed and replaced when full), or VK_NULL_HANDLE (take today's path).
    VkDescriptorSet allocate_reset_set(VkDevice vk,VkDescriptorSetLayout layout,VkDescriptorPool& pool_out) {
        for(int attempt=0;attempt<2;++attempt) {
            if(!reset_current) {
                if(!reset_spare.empty()) {reset_current=reset_spare.back();reset_spare.pop_back();}
                else if(reset_pools.size()<kResetPoolMax) {reset_current=make_persistent_pool(vk,false);++reset_made;}
                else return VK_NULL_HANDLE;
                reset_pools[reset_current]=ResetPoolState{};
            }
            VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            allocate.descriptorPool=reset_current;allocate.descriptorSetCount=1;allocate.pSetLayouts=&layout;
            VkDescriptorSet set=VK_NULL_HANDLE;
            VkResult result;
            {DsScope ds(DescriptorTrace::alloc);result=vkAllocateDescriptorSets(vk,&allocate,&set);}
            if(result==VK_SUCCESS) {++reset_pools[reset_current].live;++reset_allocs;pool_out=reset_current;return set;}
            if(result!=VK_ERROR_OUT_OF_POOL_MEMORY && result!=VK_ERROR_FRAGMENTED_POOL)check(result,ErrorCode::creation,"persistent translated descriptor set");
            // Full: sealed (reset once its last set is released), the next allocation takes another pool.
            auto& state=reset_pools[reset_current];
            state.sealed=true;
            if(state.live==0) {check(vkResetDescriptorPool(vk,reset_current,0),ErrorCode::creation,"reset descriptor pool");++reset_resets;
                               reset_pools.erase(reset_current);reset_spare.push_back(reset_current);}
            reset_current=VK_NULL_HANDLE;
        }
        return VK_NULL_HANDLE;
    }
    // The release of retired sets (after every pass that could bind them completed): a reset pool's set is counted off, a FREE pool's freed.
    void release_persistent_sets(VkDevice vk,const std::vector<std::pair<VkDescriptorPool,VkDescriptorSet>>& retired) {
        for(const auto& [pool,set]:retired) {
            const auto found=reset_pools.find(pool);
            if(found==reset_pools.end()) {vkFreeDescriptorSets(vk,pool,1,&set);continue;}
            auto& state=found->second;
            if(state.live)--state.live;
            if(state.live==0 && state.sealed) {
                check(vkResetDescriptorPool(vk,pool,0),ErrorCode::creation,"reset descriptor pool");
                ++reset_resets;reset_pools.erase(found);reset_spare.push_back(pool);
            }
        }
        if(reset_resets>=reset_logged+8) {reset_logged=reset_resets;log_reset_pools("reset");}
    }
    VkDescriptorSet allocate_persistent_set(VkDescriptorSetLayout layout,VkDescriptorPool& pool_out) {
        auto* d=checked<VulkanDevice>(device);
        if(descriptor_pool_reset) {
            if(const VkDescriptorSet set=allocate_reset_set(d->vk,layout,pool_out))return set;
            ++reset_fallbacks;
            if((reset_fallbacks&1023u)==1u)log_reset_pools("fallback");
        }
        for(int attempt=0;attempt<2;++attempt) {
            if(attempt==1 || persistent_free_pools.empty()) {
                VkDescriptorPool pool=VK_NULL_HANDLE;
                if(!persistent_spare_pools.empty()) {   // native_descriptor_pool_reserve: made in a load-screen pass
                    pool=persistent_spare_pools.back();persistent_spare_pools.pop_back();++reserve_taken;
                } else pool=create_free_persistent_pool(d->vk);
                persistent_free_pools.push_back(pool);
            }
            VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            allocate.descriptorPool=persistent_free_pools.back();allocate.descriptorSetCount=1;allocate.pSetLayouts=&layout;
            VkDescriptorSet set=VK_NULL_HANDLE;
            VkResult result;
            {DsScope ds(DescriptorTrace::alloc);result=vkAllocateDescriptorSets(d->vk,&allocate,&set);}
            if(result==VK_SUCCESS) {pool_out=persistent_free_pools.back();return set;}
            if(attempt==1 || (result!=VK_ERROR_OUT_OF_POOL_MEMORY && result!=VK_ERROR_FRAGMENTED_POOL))
                check(result,ErrorCode::creation,"persistent translated descriptor set");
        }
        throw Error(ErrorCode::creation,"persistent translated descriptor set");
    }
    // At a pass's start, before anything of the pass is bound: sets unused for kPersistentSetAge passes (all of them past the limit's
    // oldest half when over it) leave the cache and are freed once every pass that could have bound them has completed.
    void retire_persistent_sets() {
        if(persistent_sets.empty())return;
        if(persistent_set_count<=kPersistentSetLimit && (pass_serial&63u)!=0)return;
        if(sweep_candidates && persistent_set_count<=kPersistentSetLimit) {retire_persistent_set_candidates();return;}
        set_candidates_valid=false;   // native_sweep_candidates: the over-limit retirement changes the cutoff; the next sweep scans in full
        uint64_t cutoff=pass_serial>kPersistentSetAge?pass_serial-kPersistentSetAge:0;
        if(persistent_set_count>kPersistentSetLimit) {
            std::vector<uint64_t> ages;ages.reserve(persistent_set_count);
            for(const auto& [key,bucket]:persistent_sets)for(const auto& entry:bucket)ages.push_back(*entry.last_use);
            std::nth_element(ages.begin(),ages.begin()+ages.size()/2,ages.end());
            cutoff=std::max(cutoff,ages[ages.size()/2]);
        }
        std::vector<std::pair<VkDescriptorPool,VkDescriptorSet>> retired;
        for(auto it=persistent_sets.begin();it!=persistent_sets.end();) {
            auto& bucket=it->second;
            for(size_t k=bucket.size();k-- >0;)
                if(*bucket[k].last_use<cutoff) {
                    retired.push_back({bucket[k].pool,bucket[k].set});
                    *bucket[k].last_use=kRetiredSet;   // a memo naming this set sees it gone (native_memo_precise_invalidation)
                    if(k+1!=bucket.size())bucket[k]=std::move(bucket.back());
                    bucket.pop_back();
                }
            it=bucket.empty()?persistent_sets.erase(it):std::next(it);
        }
        if(retired.empty())return;
        ++persistent_set_epoch;
        persistent_set_count-=retired.size();
        VkDevice device_vk=checked<VulkanDevice>(device)->vk;
        std::shared_ptr<void> release;
        if(descriptor_pool_reset)   // native_descriptor_pool_reset: reset pools count their sets off (alive: false once the session is torn down)
            release=std::shared_ptr<void>(nullptr,[this,alive=reset_alive,device_vk,retired=std::move(retired)](void*) {
                if(*alive)release_persistent_sets(device_vk,retired);   // else the pools are destroyed with the session (their sets with them)
            });
        else release=std::shared_ptr<void>(nullptr,[device_vk,retired=std::move(retired)](void*) {
            for(const auto& [pool,set]:retired)vkFreeDescriptorSets(device_vk,pool,1,&set);
        });
        keep_alive(release);
    }
    // The same for a value (a container, a retained-target record): moved into the newest in-flight pass, or destroyed now.
    template<class T> void hold(T&& value) {
        using V=std::decay_t<T>;
        if(batching) {batch.keep.push_back(std::make_shared<V>(std::move(value)));return;}   // see keep_alive
        if(in_flight.empty()) {V discarded(std::move(value));return;}
        in_flight.back().keep.push_back(std::make_shared<V>(std::move(value)));
    }
    // Render targets kept by shape for the next pass that wants that shape. Each pass of a scene changes shape (1024, 512, 1280x720, ...), so
    // every pass created its colour and depth targets and destroyed the last pass's: measurable image creation every frame. A target
    // given back may still be read by a pass in flight; the pass that takes it renders after it on the one queue, behind the layout barrier
    // Plume records from the texture's tracked layout.
    enum class TargetKind:uint32_t {color,depth,resolved_color,resolved_depth};
    using TargetKey=std::tuple<TargetKind,uint32_t,uint32_t,uint32_t>;   // kind, width, height, samples
    std::map<TargetKey,std::vector<std::unique_ptr<RenderTexture>>> target_pool;
    bool pool_retained_targets=false;
    std::unique_ptr<RenderTexture> take_target(TargetKind kind,uint32_t width,uint32_t height,uint32_t samples) {
        const auto found=target_pool.find({kind,width,height,samples});
        if(found==target_pool.end() || found->second.empty())return nullptr;
        auto texture=std::move(found->second.back());
        found->second.pop_back();
        return texture;
    }
    void give_target(TargetKind kind,uint32_t width,uint32_t height,uint32_t samples,std::unique_ptr<RenderTexture>& texture) {
        if(!texture)return;
        auto& kept=target_pool[{kind,width,height,samples}];
        // Two of a shape, or six when retained targets come back too: the postfx chain retains up to six resolves of one size a frame.
        if(width && height && kept.size()<(pool_retained_targets?6u:2u))kept.push_back(std::move(texture));
        else keep_alive(texture);
    }
    // The passes (and presents) whose fences have signalled, oldest first; one queue completes in submission order. Waits only when more
    // than max_in_flight are outstanding, which bounds how far the CPU runs ahead of the GPU (about two frames of four passes and a present).
    static constexpr size_t max_in_flight=8;
    // begin_submit_batch / end_submit_batch: command buffers recorded but not submitted yet, in order, and the owners that go with them.
    bool batching=false;
    std::vector<VkCommandBuffer> batch_buffers;
    InFlight batch;
    // native_chain_one_recording: the batch's passes and resolves are recorded into one command buffer, begun by
    // the first and ended at the flush, instead of a command list, a reset, a begin and an end each (~45 a chain frame). The buffer goes into
    // batch_buffers when it is closed, and anything else pushed there closes it first, so queue order is the recording order. A pass or resolve
    // that holds it and leaves by an exception takes it with it: its earlier steps never run, the session is failed, and recover() drops the
    // resident textures those steps uploaded (unsubmitted_from). A submission while a step holds it (nothing in a pass submits) refuses.
    bool one_recording=false;
    std::unique_ptr<RenderCommandList> open_recording;
    bool recording_held=false;   // a step holds open_recording with earlier steps' commands in it
    uint64_t open_recording_first=0,open_recording_steps=0;   // the pass serial it was begun at; the steps recorded into it
    uint64_t unsubmitted_from=UINT64_MAX;
    struct OneRecordingCounts {uint64_t batches=0,steps=0,abandoned=0,refused=0;} one_recording_counts,one_recording_logged;
    bool shares_recording() const {return one_recording && batching && pass_overlap && !failed && gpu_profile.every==0;}
    // The open recording for one more step (begun now when there is none), with the recording state a fresh list starts with.
    std::unique_ptr<RenderCommandList> take_open_recording() {
        if(open_recording) {
            auto list=std::move(open_recording);
            auto* c=checked<VulkanCommandList>(list);
            c->targetFramebuffer=nullptr;c->activeComputePipelineLayout=nullptr;c->activeGraphicsPipelineLayout=nullptr;
            c->activeRaytracingPipelineLayout=nullptr;c->activeRenderPass=VK_NULL_HANDLE;
            recording_held=true;
            ++open_recording_steps;
            return list;
        }
        auto list=take_command_list();
        auto* c=checked<VulkanCommandList>(list);
        check(vkResetCommandBuffer(c->vk,0),ErrorCode::recording,"reset shared command buffer");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(c->vk,&begin),ErrorCode::recording,"begin shared command buffer");
        open_recording_first=pass_serial;open_recording_steps=1;
        return list;
    }
    void give_open_recording(std::unique_ptr<RenderCommandList> list) {
        open_recording=std::move(list);recording_held=false;
        ++one_recording_counts.steps;
    }
    // A step that held the open recording left by an exception: the recording went with it.
    void abandon_open_recording() {
        open_recording.reset();recording_held=false;
        unsubmitted_from=std::min(unsubmitted_from,open_recording_first);
        failed=true;
        ++one_recording_counts.abandoned;
    }
    // Ends the open recording and puts it in the batch, after every buffer pushed before it was begun.
    void close_open_recording() {
        if(!open_recording)return;
        auto list=std::move(open_recording);
        auto* c=checked<VulkanCommandList>(list);
        const VkResult ended=vkEndCommandBuffer(c->vk);
        if(ended!=VK_SUCCESS) {
            unsubmitted_from=std::min(unsubmitted_from,open_recording_first);failed=true;++one_recording_counts.abandoned;
            check(ended,ErrorCode::recording,"end shared command buffer");
        }
        batch_buffers.push_back(c->vk);
        label_batch("one recording steps="+std::to_string(open_recording_steps));
        batch.keep.push_back(command_list_return(std::move(list)));
        ++one_recording_counts.batches;
        if(one_recording_counts.batches%600u==0u) {
            // The Deck run's evidence that it engaged: steps per batch ~ the chain's passes and resolves, abandoned and refused 0.
            const auto& n=one_recording_counts;const auto& l=one_recording_logged;
            std::fprintf(stderr,"native chain one recording: batches=%llu steps=%llu (%.1f a batch) abandoned=%llu refused=%llu (last 600 batches)\n",
                         (unsigned long long)(n.batches-l.batches),(unsigned long long)(n.steps-l.steps),
                         double(n.steps-l.steps)/double(std::max<uint64_t>(n.batches-l.batches,1)),(unsigned long long)(n.abandoned-l.abandoned),
                         (unsigned long long)(n.refused-l.refused));
            one_recording_logged=one_recording_counts;
        }
    }
    // native_batch_gpu_time_file (measurement): a timestamp before the batch and after each of its command buffers, in a ring of
    // kBatchRing batches (more than can be in flight), labelled by what each buffer is.
    static constexpr uint32_t kBatchRing=16,kBatchSlots=96;
    std::string batch_time_path;
    std::vector<std::string> batch_labels;   // parallel to batch_buffers while the measurement is on
    VkQueryPool batch_time_pool=VK_NULL_HANDLE;
    std::FILE* batch_time_out=nullptr;
    uint64_t batch_time_seq=0;
    void label_batch(std::string label) {if(!batch_time_path.empty())batch_labels.push_back(std::move(label));}
    void stamp_batch() {
        auto* d=checked<VulkanDevice>(device);
        if(!batch_time_pool) {
            VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            info.queryType=VK_QUERY_TYPE_TIMESTAMP;info.queryCount=kBatchRing*kBatchSlots;
            check(vkCreateQueryPool(d->vk,&info,nullptr,&batch_time_pool),ErrorCode::creation,"batch timestamp pool");
            batch_time_out=std::fopen(batch_time_path.c_str(),"w");
            if(batch_time_out)std::fputs("# batch index gpu_us label (index -1: the whole batch; submit_ms in its label)\n",batch_time_out);
        }
        const uint64_t seq=batch_time_seq++;
        const uint32_t base=uint32_t(seq%kBatchRing)*kBatchSlots;
        const size_t buffers=batch_buffers.size();
        // Boundaries stamped: before the first buffer, after each of the first kBatchSlots-2, and after the last.
        const size_t stamped=std::min<size_t>(buffers,kBatchSlots-2);
        const auto stamp=[&](uint32_t query,bool reset) {
            auto list=take_command_list();
            auto* c=checked<VulkanCommandList>(list);
            VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            check(vkBeginCommandBuffer(c->vk,&begin),ErrorCode::recording,"batch timestamp begin");
            if(reset)vkCmdResetQueryPool(c->vk,batch_time_pool,base,kBatchSlots);
            vkCmdWriteTimestamp(c->vk,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,batch_time_pool,base+query);
            check(vkEndCommandBuffer(c->vk),ErrorCode::recording,"batch timestamp end");
            const VkCommandBuffer vk=c->vk;
            batch.keep.push_back(command_list_return(std::move(list)));
            return vk;
        };
        std::vector<VkCommandBuffer> stamped_buffers;
        stamped_buffers.reserve(buffers*2+2);
        stamped_buffers.push_back(stamp(0,true));
        for(size_t k=0;k<buffers;++k) {
            stamped_buffers.push_back(batch_buffers[k]);
            if(k<stamped)stamped_buffers.push_back(stamp(uint32_t(k+1),false));
        }
        const uint32_t last=uint32_t(stamped+1);
        if(stamped<buffers)stamped_buffers.push_back(stamp(last,false));
        const uint32_t queries=stamped<buffers?last+1:last;
        batch_buffers=std::move(stamped_buffers);
        std::vector<std::string> labels=std::move(batch_labels);batch_labels.clear();
        if(labels.size()!=buffers)labels.assign(buffers,"?");
        const double period=d->physicalDeviceProperties.limits.timestampPeriod;
        const double submit_ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
        // Read when the batch's owners go, after its fence (a failed session's clear reads NOT_READY and writes nothing).
        batch.keep.push_back(std::shared_ptr<void>(nullptr,[this,device_vk=d->vk,base,queries,stamped,buffers,seq,period,submit_ms,
                                                           labels=std::move(labels)](void*) {
            std::vector<uint64_t> t(queries);
            if(!batch_time_out || vkGetQueryPoolResults(device_vk,batch_time_pool,base,queries,t.size()*8,t.data(),8,VK_QUERY_RESULT_64_BIT)!=VK_SUCCESS)
                return;
            const auto us=[&](uint64_t a,uint64_t b){return double(b-a)*period/1000.0;};
            std::fprintf(batch_time_out,"%llu -1 %.1f batch buffers=%zu submit_ms=%.3f\n",(unsigned long long)seq,us(t[0],t[queries-1]),buffers,submit_ms);
            for(size_t k=0;k<stamped;++k)
                std::fprintf(batch_time_out,"%llu %zu %.1f %s\n",(unsigned long long)seq,k,us(t[k],t[k+1]),labels[k].c_str());
        }));
    }
    // native_record_defer_join: a parallel-recorded pass in the shared batch recording leaves its chunks
    // running. Its recording is split where the render pass would begin: the head (earlier steps and this pass's uploads, clears and barriers)
    // is ended into the batch, then a primary for the render pass (begin for secondary contents, the chunks executed in order, end) that is
    // recorded here at the flush once the chunks are joined, and the pass goes on in a fresh primary that stays the shared recording. One
    // submission, in that order: the same commands as the inline split, only in three buffers. Every object the chunks bind is in the batch's
    // owners (the pass's keep), so it lives to the batch's fence; the chunks' own inputs are in `inputs` and the pass's moved entries.
    bool record_defer_join=false;
    // native_ring_copy_async: the lean commit's ring copies on the pass helpers; the counts are
    // logged every 1,024th deferred pass.
    uint32_t ring_copy_async=0,ring_copy_batch=128;
    uint64_t ring_copy_passes=0,ring_copy_copies=0,ring_copy_bytes=0,ring_copy_batches=0,ring_copy_join_ns=0,ring_copy_checked=0,
             ring_copy_differ=0;
    std::atomic<uint64_t> ring_copy_helped{0};   // copies a pass helper (not the presenter) made
    // native_lean_pre: commits that used a pre-made result, those whose plan was remade in the loop, the
    // resident hits taken from it, and (mode 2) the compares.
    uint32_t lean_pre=0;
    uint64_t lean_pre_used=0,lean_pre_resident_hits=0,lean_pre_resident_stale=0,lean_pre_not_ready=0,lean_pre_checked=0,lean_pre_differ=0,lean_pre_resident_checked=0,
             lean_pre_resident_differ=0;
    std::atomic<uint64_t> lean_pre_made{0},lean_pre_refused{0};
    struct DeferredRecord {
        VkCommandBuffer head=VK_NULL_HANDLE,list=VK_NULL_HANDLE;   // the split's two buffers in the batch (their lists are in batch.keep)
        VkRenderPass render_pass=VK_NULL_HANDLE;
        VkFramebuffer framebuffer=VK_NULL_HANDLE;
        uint32_t width=0,height=0;
        std::vector<VkCommandBuffer> chunks;
        std::vector<ParallelRecord::Result> results;
        std::shared_ptr<void> inputs;
        const void* draws_data=nullptr;
        bool complete=false;   // the pass reached its end (its owners are in the batch); else the split was taken out again
    };
    std::vector<std::shared_ptr<DeferredRecord>> deferred_records;
    std::shared_ptr<void> defer_spare_inputs;   // a finished pass's inputs, kept for their storage
    uint64_t defer_passes=0,defer_flushes=0,defer_open_at_flush=0,defer_wait_ns=0,defer_wait_max_ns=0,defer_failed=0,defer_abandoned=0;
    // The split (render_pass_impl, at its record point): returns the primary the pass continues in.
    std::unique_ptr<RenderCommandList> split_for_deferred_record(std::unique_ptr<RenderCommandList> head,const std::shared_ptr<DeferredRecord>& d) {
        auto tail=take_command_list();
        auto* t=checked<VulkanCommandList>(tail);
        check(vkResetCommandBuffer(t->vk,0),ErrorCode::recording,"reset deferred-record tail");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(t->vk,&begin),ErrorCode::recording,"begin deferred-record tail");
        auto pass_list=take_command_list();
        auto* h=checked<VulkanCommandList>(head);
        check(vkEndCommandBuffer(h->vk),ErrorCode::recording,"end deferred-record head");
        d->head=h->vk;d->list=checked<VulkanCommandList>(pass_list)->vk;
        batch_buffers.push_back(d->head);label_batch("one recording head (deferred record)");
        batch.keep.push_back(command_list_return(std::move(head)));
        batch_buffers.push_back(d->list);label_batch("deferred render pass");
        batch.keep.push_back(command_list_return(std::move(pass_list)));
        deferred_records.push_back(d);
        return tail;
    }
    // The pass left by an exception after its split: both buffers out of the batch (the head held the earlier steps too, which never run, as
    // when a shared recording is abandoned), and the session failed.
    void abandon_deferred_split(const std::shared_ptr<DeferredRecord>& d) noexcept {
        const auto drop=[&](VkCommandBuffer buffer) {
            for(size_t k=batch_buffers.size();k-- >0;)
                if(batch_buffers[k]==buffer) {
                    batch_buffers.erase(batch_buffers.begin()+ptrdiff_t(k));
                    if(batch_labels.size()>k)batch_labels.erase(batch_labels.begin()+ptrdiff_t(k));
                    return;
                }
        };
        if(d) {
            drop(d->list);drop(d->head);
            std::erase(deferred_records,d);
        }
        unsubmitted_from=std::min(unsubmitted_from,open_recording_first);
        failed=true;
        ++defer_abandoned;
    }
    // At the flush, before the submit: the chunks joined (normally long done) and each deferred render pass recorded.
    void finish_deferred_records() {
        if(deferred_records.empty())return;
        const auto started=std::chrono::steady_clock::now();
        const bool open=pass_helpers && pass_helpers->open();
        if(pass_helpers)pass_helpers->join();
        const uint64_t waited=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-started).count());
        ++defer_flushes;defer_open_at_flush+=open;defer_wait_ns+=waited;defer_wait_max_ns=std::max(defer_wait_max_ns,waited);
        auto records=std::move(deferred_records);
        deferred_records.clear();
        for(auto& d:records) {
            bool inherit=false,error=false;
            uint64_t drawn=0,compact=0,ns=0;
            for(const auto& r:d->results) {inherit|=r.inherit;error|=r.error;drawn+=r.draws;compact+=r.compact;ns+=r.ns;}
            check(vkResetCommandBuffer(d->list,0),ErrorCode::recording,"reset deferred render pass");
            VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            check(vkBeginCommandBuffer(d->list,&begin),ErrorCode::recording,"begin deferred render pass");
            if(d->complete && !inherit && !error) {
                VkRenderPassBeginInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
                info.renderPass=d->render_pass;info.framebuffer=d->framebuffer;
                info.renderArea.extent.width=d->width;info.renderArea.extent.height=d->height;
                vkCmdBeginRenderPass(d->list,&info,VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
                vkCmdExecuteCommands(d->list,uint32_t(d->chunks.size()),d->chunks.data());
                vkCmdEndRenderPass(d->list);
                if(parallel_record) {
                    ++parallel_record->split;parallel_record->split_draws+=drawn;parallel_record->chunks_recorded+=d->chunks.size();
                    parallel_record->helper_ns+=ns;
                }
                lean_records_drawn+=compact;
            } else if(d->complete) {
                // A chunk read state it did not bind, or a Vulkan call failed: the inline fallback is gone with the pass, so the render pass
                // is left out and the session failed (this frame is refused; never seen in mode 1: inherit=0 error=0 in every run).
                failed=true;++defer_failed;
                if(parallel_record) {parallel_record->fallback_inherit+=inherit;parallel_record->fallback_error+=error && !inherit;}
                if(defer_failed<=8u)std::fprintf(stderr,"native record defer join: a deferred pass's chunks %s; its render pass left out, session failed\n",
                                                 inherit?"read state they did not bind":"failed");
            }
            check(vkEndCommandBuffer(d->list),ErrorCode::recording,"end deferred render pass");
            if(!defer_spare_inputs && d->inputs)defer_spare_inputs=std::move(d->inputs);
        }
        if((defer_flushes&1023u)==1u)
            std::fprintf(stderr,"native record defer join: passes=%llu flushes=%llu open at flush=%llu wait_ms=%.1f (max %.2f) failed=%llu abandoned=%llu\n",
                         (unsigned long long)defer_passes,(unsigned long long)defer_flushes,(unsigned long long)defer_open_at_flush,
                         double(defer_wait_ns)/1e6,double(defer_wait_max_ns)/1e6,(unsigned long long)defer_failed,(unsigned long long)defer_abandoned);
    }
    void flush_batch() {
        if(recording_held) {
            // Nothing in a pass submits; if something does, the steps in the held recording would be left out of what it submits and waits for.
            ++one_recording_counts.refused;failed=true;
            throw Error(ErrorCode::submit,"native_chain_one_recording: a submission while a step holds the shared recording");
        }
        finish_deferred_records();   // native_record_defer_join: the deferred render passes recorded before anything is submitted
        close_open_recording();
        if(batch_buffers.empty()) {
            // Nothing recorded: what was held during the batch goes with the newest pass in flight, or now.
            if(!in_flight.empty())for(auto& owner:batch.keep)in_flight.back().keep.push_back(std::move(owner));
            batch=InFlight{};
            return;
        }
        std::unique_ptr<RenderCommandFence> fence;
        if(!spare_fences.empty()) {fence=std::move(spare_fences.back());spare_fences.pop_back();}
        if(!fence)fence=device->createCommandFence();
        auto* f=checked<VulkanCommandFence>(fence);
        auto* q=dynamic_cast<VulkanCommandQueue*>(queue.get());
        if(!q)throw Error(ErrorCode::submit,"batched submit: no Vulkan queue");
        if(!batch_time_path.empty())stamp_batch();
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount=uint32_t(batch_buffers.size());submit.pCommandBuffers=batch_buffers.data();
        {std::lock_guard lock(*q->queue->mutex);check(vkQueueSubmit(q->queue->vk,1,&submit,f->vk),ErrorCode::submit,"batched submit");}
        batch.fence=std::move(fence);
        in_flight.push_back(std::move(batch));
        batch=InFlight{};
        batch_buffers.clear();
    }
    void reap_in_flight() {
        auto* d=checked<VulkanDevice>(device);
        while(!in_flight.empty()) {
            auto* f=checked<VulkanCommandFence>(in_flight.front().fence);
            const auto status=vkGetFenceStatus(d->vk,f->vk);
            if(status==VK_NOT_READY) {
                if(in_flight.size()<=max_in_flight)return;
                const auto wait=vkWaitForFences(d->vk,1,&f->vk,VK_TRUE,5'000'000'000ULL);
                if(wait==VK_TIMEOUT) {std::fputs("native replay: terminal GPU timeout (in-flight pass)\n",stderr);std::_Exit(124);}
                check(wait,ErrorCode::submit,"in-flight pass fence");
            } else check(status,ErrorCode::submit,"in-flight pass fence status");
            check(vkResetFences(d->vk,1,&f->vk),ErrorCode::submit,"in-flight pass fence reset");
            spare_fences.push_back(std::move(in_flight.front().fence));
            in_flight.pop_front();
        }
    }
    // The semaphores of the last presents: the presentation engine's wait on `ready` is not fenced, so they outlive their submit by a few
    // presents (by then the swapchain has handed the image back at least once).
    std::deque<std::pair<std::unique_ptr<RenderCommandSemaphore>,std::unique_ptr<RenderCommandSemaphore>>> present_semaphores;
    // Pairs past present_semaphores' four presents, reused instead of destroyed and made again (two semaphores a present: part of the window
    // present's cost): reusing one is as safe as destroying it then, the same four presents later.
    std::vector<std::pair<std::unique_ptr<RenderCommandSemaphore>,std::unique_ptr<RenderCommandSemaphore>>> spare_present_semaphores;
    // native_present_ready_per_image: the semaphore a present waits on (signalled by its blit), one per swapchain image, indexed by the image
    // the acquire returned. The present engine is done with the previous present of an image (its wait included) once that image is acquired
    // again, so this is the only reuse point the spec guarantees; a ring of four presents is not (with mailbox an image's present may still be
    // pending four presents later: VUID-vkQueueSubmit-pSignalSemaphores-00067). Cleared with the swapchain.
    std::vector<std::unique_ptr<RenderCommandSemaphore>> present_ready_by_image;
    // The ordered postfx chain's steps (its passes, resolves and retains) only need the in-flight window kept, not the GPU idle: with frames
    // in flight they reap, and a full window waits for its oldest entry only. Waiting for idle at each of ~45 steps a frame was 250 ms a frame.
    void settle_in_flight() {
        if(pass_overlap)reap_in_flight();
        else retire_in_flight();
    }
    void retire_in_flight() {
        if(batching)flush_batch();   // a wait for everything includes the batch being recorded: submitted first, then waited for
        if(in_flight.empty())return;
        auto* d=checked<VulkanDevice>(device);
        for(auto& pass:in_flight) {
            auto* f=checked<VulkanCommandFence>(pass.fence);
            const auto wait=vkWaitForFences(d->vk,1,&f->vk,VK_TRUE,5'000'000'000ULL);
            if(wait==VK_TIMEOUT) {std::fputs("native replay: terminal GPU timeout (in-flight pass)\n",stderr);std::_Exit(124);}
            check(wait,ErrorCode::submit,"in-flight pass fence");
            check(vkResetFences(d->vk,1,&f->vk),ErrorCode::submit,"in-flight pass fence reset");
        }
        for(auto& pass:in_flight)spare_fences.push_back(std::move(pass.fence));
        in_flight.clear();
    }
    // native_gpu_draw_profile: a timestamp after each draw (plus one before the first) and an occlusion query around each, for one pass at a
    // time. Created on the first profiled pass; declared after the device, so the pools are destroyed before it.
    struct GpuDrawProfile {
        static constexpr uint32_t capacity=4096;
        VkDevice device=VK_NULL_HANDLE;
        VkQueryPool timestamps=VK_NULL_HANDLE,samples=VK_NULL_HANDLE;
        double period_ns=1.0;
        uint32_t every=0;
        uint64_t scene=0;
        std::string path;
        std::FILE* out=nullptr;
        ~GpuDrawProfile() {
            if(timestamps)vkDestroyQueryPool(device,timestamps,nullptr);
            if(samples)vkDestroyQueryPool(device,samples,nullptr);
            if(out)std::fclose(out);
        }
    } gpu_profile;
    struct SamplerKeyHash {
        size_t operator()(const SamplerKey& key) const {uint64_t h=1469598103934665603ull;for(const uint32_t w:key)h=(h^w)*1099511628211ull;return size_t(h);}
    };
    std::unordered_map<SamplerKey,std::unique_ptr<RenderSampler>,SamplerKeyHash> samplers;   // hashed: asked ~4 times a draw
    RenderSampler* sampler_for(const RenderSamplerDesc& sd) {
        const auto key=sampler_key(sd);
        if(const auto found=samplers.find(key); found!=samplers.end()) return found->second.get();
        auto created=device->createSampler(sd);
        checked<VulkanSampler>(created);
        auto* raw=created.get();
        samplers.emplace(key,std::move(created));
        return raw;
    }
    size_t pipeline_key_bytes=0;
    std::unique_ptr<RenderTexture> color,depth,resolved,resolved_depth;
    std::unique_ptr<RenderTexture> postfx_source;
    std::unordered_map<uint64_t,RetainedTarget> retained_postfx;
    // The textures the title resolves render-target regions into, keyed by the destination's guest address (masked to the physical window). A packet whose
    // texture carries that address samples the native texture here - written by RenderSession::resolve_region, not uploaded from guest memory, which our path
    // never writes. This is the picture-in-picture inset: the title resolves its 520x292 pass into a texture and its UI batch composites that texture.
    // array_view: the one-layer 2D-array view a translated program samples it through (the ordered postfx chain), made on first use.
    struct ResolveTarget {std::unique_ptr<RenderTexture> texture;std::unique_ptr<RenderTextureView> view,array_view,alpha_one_view;uint32_t width=0,height=0;uint64_t last_use=0;
                        uint64_t pass_written=0;   // the pass serial of the last resolve into it: a composite older than a few passes is stale, not just unpainted
                        uint64_t stale_drops=0;};
    std::unordered_map<uint32_t,ResolveTarget> resolve_targets;
    // The native texture for a resolve destination at this size: made (or remade, holding the old image for passes in flight) on demand.
    ResolveTarget& resolve_target_for(std::uint32_t guest_address,std::uint32_t width,std::uint32_t height) {
        auto& target=resolve_targets[guest_address&0x1FFFFFFFu];
        if(!target.texture || target.width!=width || target.height!=height) {
            ++resolve_epoch;   // a texture at this address now binds the resolve target (native_translated_binding_memo)
            hold(std::move(target.alpha_one_view));hold(std::move(target.array_view));hold(std::move(target.view));hold(std::move(target.texture));
            target.texture=create_target(*device,
                RenderTextureDesc::Texture2D(width,height,1,RenderFormat::R8G8B8A8_UNORM,RenderTextureFlag::RENDER_TARGET));
            if(!target.texture)throw Error(ErrorCode::creation,"Native resolve target texture");
            target.width=width;target.height=height;
        }
        target.last_use=pass_serial;target.pass_written=pass_serial;
        return target;
    }
    // Resolves out of the next pass's own output, recorded at the end of its command list (RenderSession::queue_resolve): the ordered postfx
    // chain's ~25 resolves a frame without a submission each.
    struct QueuedResolve {std::uint32_t guest_address,width,height;std::array<std::int32_t,4> rect;bool scale;};
    std::vector<QueuedResolve> queued_resolves;
    // The 1x1 stand-ins a declared-but-unwritten sampled slot is bound to. A shader that reads a slot the bind code did not write is an invalid-descriptor
    // draw: validation reports it (VUID-vkCmdDrawIndexed-None-08114) and on NVIDIA it can hang the GPU. Binding a black texel instead is honest - the draw
    // samples nothing visible - and it is counted, so a family that keeps landing here is named rather than silently papered over.
    std::unique_ptr<RenderTexture> dummy_texture;
    bool dummy_transitioned=false;
    RenderTexture* DummyTexture(RenderDevice* device) {
        if (!dummy_texture)
            dummy_texture = device->createTexture(RenderTextureDesc::Texture2D(1u, 1u, 1u, RenderFormat::R8G8B8A8_UNORM, RenderTextureFlag::NONE));
        return dummy_texture.get();
    }
    RetainedTarget* selected_postfx_source=nullptr;
    RetainedTarget* selected_postfx_second_source=nullptr;
    RetainedTarget* selected_postfx_load_source=nullptr;
    struct SelectedPostfxCopy {RetainedTarget* source;PostfxTargetCopy region;};
    std::vector<SelectedPostfxCopy> selected_postfx_copies;
    // array_view/resolved_array_view: the one-layer 2D-array views a translated program samples a cascade through, made once per cascade
    // and frame (they were made and destroyed per draw: a few percent of a heavy pass plus the driver's share).
    struct ShadowTarget {std::unique_ptr<RenderTexture> texture,resolved;uint32_t width,height,samples;uint64_t frame,attachment,resolved_attachment;
                         std::unique_ptr<RenderTextureView> array_view={},resolved_array_view={};
                         uint64_t serial=0,resolved_serial=0;};   // native_persistent_cascades: the images' session serials (0: frame images)
    std::vector<ShadowTarget> shadow_depth;
    // native_persistent_cascades: each cascade's images between frames, with their views and serials. A shadow pass takes its cascade's slot
    // when the shape matches (else new images and serials; the old ones are held for passes in flight), and the frame's end gives them back.
    // A pass in flight may still sample last frame's image while the next shadow pass writes it: the one queue and the layout barrier Plume
    // records order the two, as for any pooled target.
    struct CascadeSlot {
        std::unique_ptr<RenderTexture> texture,resolved;
        std::unique_ptr<RenderTextureView> array_view,resolved_array_view;
        uint32_t width=0,height=0,samples=0;
        uint64_t serial=0,resolved_serial=0;
    };
    std::array<CascadeSlot,2> cascade_slots;
    bool persistent_cascades=false;
    bool lean_lazy_last_use=false;
    bool arena_lean_reserve=false;
    // native_target_pool: render targets created in a pool that keeps one block (made on first use; null: the default heap). The pool is
    // declared right after the queue: it is destroyed after every texture member below and before the device.
    bool target_pool_enabled=false;
    std::unique_ptr<RenderTexture> create_target(RenderDevice& device,const RenderTextureDesc& desc) {
        if(target_pool_enabled && !render_target_pool) {
            RenderPoolDesc pool_desc;
            pool_desc.heapType=RenderHeapType::DEFAULT;
            pool_desc.minBlockCount=2;   // a frame's targets can span two blocks: a second one handed back when it empties was asked for again
            render_target_pool=device.createPool(pool_desc);
        }
        return render_target_pool?render_target_pool->createTexture(desc):device.createTexture(desc);
    }
    // native_texture_block_pool. A level entry's first presents create ~800 images; in the default heap VMA
    // makes a new 128 MB device-local block for them when the previous level's blocks were freed as they emptied (vmaCreateImage ->
    // VmaBlockVector::CreateBlock, milliseconds in the kernel inside the entry's first present). The pool's blocks are made once, at the session's
    // start, and kept. The image is the same image (same create info, other memory); one the pool cannot place comes from the default heap.
    uint64_t texture_pool_images=0,texture_pool_fallbacks=0;
    std::unique_ptr<RenderTexture> create_scene_texture(RenderDevice& device,const RenderTextureDesc& desc) {
        if(scene_texture_pool) {
            auto texture=scene_texture_pool->createTexture(desc);
            const auto* vulkan=dynamic_cast<const VulkanTexture*>(texture.get());
            if(vulkan && vulkan->vk!=VK_NULL_HANDLE && vulkan->allocation) {++texture_pool_images;return texture;}
            if(++texture_pool_fallbacks<=8)
                std::fprintf(stderr,"native texture block pool: %ux%u format=%u could not be placed in the pool; default heap (%llu so far)\n",
                             desc.width,desc.height,uint32_t(desc.format),(unsigned long long)texture_pool_fallbacks);
        }
        return device.createTexture(desc);
    }
    // native_memo_preclear. The binding memo table is cleared when it reaches 16,384 memos, inside the pass that
    // made the last one: that can be a level entry's first present, many ms of BindingMemo destructors on
    // top of the entry's own work. With the cvar the table is cleared during a load screen (no pass of 64+ packets for >= 1 s) once it holds memo_preclear memos (a level's new
    // textures make new memos anyway: the old level's are stale), and every clear's old table is destroyed on a nice-19 thread. A clear is
    // what the cap already does (the same generation bump, the same id table and resident back-references dropped), so the binds after it are
    // the cap's binds; destroying elsewhere only frees memory that nothing names (the stamps stop every use of a cleared memo).
    uint32_t memo_preclear=0;
    std::chrono::steady_clock::time_point memo_last_heavy{};
    bool memo_heavy_seen=false;
    uint64_t memo_preclears=0,memo_cap_clears=0;
    struct MemoGraveyard {
        std::unordered_map<uint64_t,std::deque<BindingMemo>> memos;
        std::unordered_map<uint32_t,MemoById> ids;
    };
    std::mutex memo_reaper_mutex;
    std::condition_variable memo_reaper_wake;
    std::deque<std::unique_ptr<MemoGraveyard>> memo_graves;
    bool memo_reaper_stop=false;
    std::thread memo_reaper;
    void bury_memos() {
        auto grave=std::make_unique<MemoGraveyard>();
        grave->memos.swap(binding_memos);grave->ids.swap(memo_by_binding);
        binding_memo_count=0;++binding_memo_generation;
        for(auto* resident:{&resident_textures,&resident_array_textures})
            for(auto& [key,entry]:*resident)entry.memos.clear();   // the memos they named are gone
        if(!memo_reaper.joinable())
            memo_reaper=std::thread([this] {
                setpriority(PRIO_PROCESS,pid_t(::gettid()),19);
                std::unique_lock lock(memo_reaper_mutex);
                for(;;) {
                    memo_reaper_wake.wait(lock,[this]{return memo_reaper_stop || !memo_graves.empty();});
                    if(memo_graves.empty())return;
                    auto grave=std::move(memo_graves.front());memo_graves.pop_front();
                    lock.unlock();
                    grave.reset();   // the destructors the presenter used to run
                    lock.lock();
                }
            });
        {std::lock_guard lock(memo_reaper_mutex);memo_graves.push_back(std::move(grave));}
        memo_reaper_wake.notify_one();
    }
    void stop_memo_reaper() {
        {std::lock_guard lock(memo_reaper_mutex);memo_reaper_stop=true;}
        memo_reaper_wake.notify_one();
        if(memo_reaper.joinable())memo_reaper.join();
        memo_graves.clear();
    }
    // At a pass's start: a pass of 64+ packets is a level (its main pass has hundreds every present, light views and warps included); a
    // pass under 64 after >= 1 s without one is a load screen or a menu (a 500 / 100 split also cleared after in-level light views
    // and warps).
    void preclear_memos_at_pass_start(size_t packets) {
        const auto now=std::chrono::steady_clock::now();
        if(packets>=64) {memo_last_heavy=now;memo_heavy_seen=true;return;}
        if(!memo_heavy_seen || binding_memo_count<memo_preclear || now-memo_last_heavy<std::chrono::seconds(1))return;
        memo_heavy_seen=false;   // once per light stretch
        const size_t count=binding_memo_count;
        if(pass_helpers)pass_helpers->join();   // nothing of an earlier pass still reads a memo
        bury_memos();
        ++memo_preclears;
        std::fprintf(stderr,"native memo preclear: cleared %zu memos in a light pass (%zu packets); preclears=%llu cap clears=%llu pass=%llu\n",
                     count,packets,(unsigned long long)memo_preclears,(unsigned long long)memo_cap_clears,(unsigned long long)pass_serial);
    }
    CascadeSlot taken_cascade;   // the slot the current shadow pass took (its views and serials), until the pass's depth goes to shadow_depth
    // A translated draw's cascade slot (the capture's marker: d24fs8, four bytes) and the cascade its binding names (fetch 14 -> 0, 15 -> 1).
    static bool cascade_texture(const TexturePacket& t) {return t.format==TexturePacket::Format::d24fs8_bits && t.rgba.size()==4;}
    static int32_t cascade_of_binding(uint32_t binding) {return binding==28u?0:binding==30u?1:-1;}
    // This frame's session cascade a translated binding samples, or null (no persistent cascades, not this frame's, a frame image).
    const ShadowTarget* session_cascade(const DrawPacket& packet,uint32_t binding) const {
        const int32_t cascade=cascade_of_binding(binding);
        if(!persistent_cascades || cascade<0 || shadow_depth.size()!=2)return nullptr;
        const auto& shadow=shadow_depth[size_t(cascade)];
        return shadow.serial && shadow.frame==packet.frame_id?&shadow:nullptr;
    }
    // The memo key's part for a cascade slot: the cascade's images' serials.
    static uint64_t cascade_key(const ShadowTarget& shadow) {return shadow.serial*0x9E3779B97F4A7C15ull^shadow.resolved_serial;}
    // Whether a memo's cascade entry still describes this draw's binding: the same session images, sampled the same way.
    bool memo_cascade_matches(const BindingMemo::Texture& m,const DrawPacket& packet,const TexturePacket& t) const {
        const auto* shadow=cascade_texture(t)?session_cascade(packet,m.binding):nullptr;
        if(!shadow || m.cascade!=cascade_of_binding(m.binding) || m.sampler_state!=memo_sampler_state(t))return false;
        if(!m.bound)return true;   // the program does not declare that slot: nothing bound, as before
        return m.resolved?(shadow->resolved_serial==m.serial && shadow->resolved.get()==m.bound):(shadow->serial==m.serial && shadow->texture.get()==m.bound);
    }
    // Texture images that stay resident across passes, keyed by the address of the immutable payload that is their content (a texture snapshot's
    // bytes). The entry pins the payload, so the address cannot be reused for other content while the image lives; changed content is a new
    // snapshot, so a new key. Creating, uploading and destroying ~500 images a present was a large share of the present. Unused entries go after a while,
    // and the oldest go past the budget; a pass completes (fence) before the next begins, so the GPU never holds an image that is destroyed here.
    struct ResidentTexture {
        std::shared_ptr<const std::vector<uint8_t>> pin;
        std::unique_ptr<RenderTexture> texture;
        std::unique_ptr<RenderTextureView> view;
        TexturePacket::Dimension dimension=TexturePacket::Dimension::image_2d;
        uint32_t width=0,height=0,row_bytes=0;
        TexturePacket::Format format=TexturePacket::Format::rgba8;
        std::vector<TexturePacket::MipLevel> mips;
        uint64_t last_use=0,bytes=0;
        uint64_t serial=new_resource_serial();   // names this entry's image and view for the session (native_translated_sets_persistent)
        std::vector<BindingMemo*> memos;   // native_memo_precise_invalidation: the memos that bind this image (marked dead when it goes)
    };
    // An entry leaving a resident map: every memo that binds it stops being valid.
    void retire_resident(ResidentTexture& entry) {
        ++resident_epoch;
        for(auto* memo:entry.memos)memo->dead=true;
        entry.memos.clear();
    }
    std::unordered_map<const void*,ResidentTexture> resident_textures;
    // The same, for images a translated program samples as 2D arrays: their view is a 2D-array view, which a bridge draw of the same snapshot cannot
    // use, so they are kept apart under the same key. Before this they were per-draw images: every translated draw created, uploaded and destroyed its
    // textures every present - over a thousand images and ~1 GB a present in the factory, with hundreds of ms of upload and teardown.
    std::unordered_map<const void*,ResidentTexture> resident_array_textures;
    // Textures a packet carries without a shared snapshot (the 1x1 placeholders among them): the resident map keys by the snapshot's pointer, which these do not have, so they were
    // created and uploaded again on every bind - ~64 a frame, measured (native_texture_create_trace: 1x1 row_bytes=4 payload=4 shared=0 creates=89,088 for one identity).
    // They are keyed by their content instead, so the image is made once and bound from then on.
    std::unordered_map<uint64_t,ResidentTexture> payload_textures;
    // payload_bytes is the content-keyed map's own account. Its images were charged to resident_bytes and never evicted, so once they passed the
    // budget, every 32 passes the budget loop evicted every snapshot-keyed texture trying to get under it: the centre's views recreated 150-600
    // textures a frame and compose rose by tens of ms.
    uint64_t resident_bytes=0,payload_bytes=0,pass_serial=0;
    uint64_t trace_idle_evicted=0,trace_budget_evicted=0,trace_array_hits=0,trace_array_inserts=0,trace_array_insert_fails=0;   // native_texture_create_trace
    static constexpr uint64_t payload_budget_bytes=128ull<<20;
    static constexpr uint64_t resident_idle_passes=360,resident_budget_bytes=768ull<<20;
    // native_texture_dormant. A present is ~25 passes (shadow cascades, the scene splits, the postfx
    // chain), so the idle limit above is ~14 presents, a quarter of a second: an image its view stopped sampling that long is destroyed while
    // the CPU cache still holds its snapshot, and the next view that samples it creates, uploads and copies it again (the warps back to
    // Restart_00 re-created ~1,000 images in one present). With the cvar on,
    // the idle sweep moves such an entry here instead: its pin becomes a weak reference, so the snapshot - and the CPU cache's live budget -
    // is not held (a pinned cache once refused draws). The same payload bound again while its snapshot lives is the same immutable bytes
    // (the weak reference shares the snapshot's ownership, so the address cannot have been reused): the image is moved back to the resident
    // map with its serial and view. Expired entries go at the sweep; past the byte budget the longest-dormant go. Mode 2 hashes the payload
    // when the entry goes dormant and again at revival, and refuses (creates afresh, counted) on a difference.
    struct DormantTexture {
        std::weak_ptr<const std::vector<uint8_t>> payload;
        ResidentTexture entry;
        uint64_t since=0,hash=0;
    };
    std::unordered_map<const void*,DormantTexture> dormant_textures,dormant_array_textures;
    // native_texture_preupload (RenderSessionOptions::texture_preupload). A level entry's first presents
    // create ~650-800 images each, milliseconds of image
    // creation and staging a burst on the presenter plus the helper's copy recording, all inside an entry present - while the
    // load screen just before ran 3-draw passes with the textures already prepared (native_texture_preconvert's replay ends shortly before
    // the entry). In load-screen passes the presenter makes the offered textures' images exactly as a bind's miss makes them (the same
    // description, the same pool, the helper's staging copy and copy commands, submitted ahead of that pass) and holds each under its payload
    // pointer with a weak reference (as a dormant image: the CPU cache is not pinned, and a live reference proves the address names the same
    // immutable bytes). A bind that finds no resident image for its payload takes the held one - after its metadata compares equal - into the
    // resident map it would have created into (with the view the bind needs), uploading nothing. What no draw binds within the keep time goes.
    struct Preuploaded {
        std::weak_ptr<const std::vector<uint8_t>> payload;
        std::unique_ptr<TexturePacket> meta;   // the image's metadata (its payload reference is dropped once the upload is submitted)
        std::unique_ptr<RenderTexture> texture;
        std::unique_ptr<RenderTextureView> view;   // native_first_sight_lean bit 4: made with the image (2D array, or cube); never bound until taken
        uint64_t bytes=0;
    };
    struct PreuploadPass {   // one pass's uploads: declared before the pass's helper guard, so they outlive an abandoned recording
        std::vector<RecycledBuffer> staging;                       // to the pass's fence
        std::vector<std::pair<const void*,Preuploaded>> pending;   // committed once the helper's buffer is submitted
        uint64_t bytes=0;
    };
    uint32_t preupload=0;
    uint64_t preupload_budget=128ull<<20,preupload_bytes=0;
    std::chrono::milliseconds preupload_keep{5000};
    std::unordered_map<const void*,Preuploaded> preuploaded;
    std::chrono::steady_clock::time_point preupload_last_heavy{},preupload_last_upload{};
    uint64_t preupload_uploaded=0,preupload_uploaded_bytes=0,preupload_skipped=0,preupload_stale=0,preupload_over_budget=0,preupload_unfit=0,
             preupload_failed=0,preupload_taken=0,preupload_taken_bytes=0,preupload_mismatch=0,preupload_dead=0,preupload_expired=0,
             preupload_passes=0,preupload_ns=0,preupload_logged_passes=0;
    void log_preupload(const char* when) {
        auto& offers=preupload_offers();
        std::fprintf(stderr,"native texture preupload: %s offered=%llu overflow=%llu skipped=%llu stale=%llu uploaded=%llu (%llu MB) unfit=%llu "
                     "over_budget=%llu failed=%llu passes=%llu ms=%.1f | taken=%llu (%llu MB) mismatch=%llu dead=%llu expired=%llu held=%zu (%llu MB)\n",
                     when,(unsigned long long)offers.offered.load(std::memory_order_relaxed),(unsigned long long)offers.overflow.load(std::memory_order_relaxed),
                     (unsigned long long)preupload_skipped,(unsigned long long)preupload_stale,(unsigned long long)preupload_uploaded,
                     (unsigned long long)(preupload_uploaded_bytes>>20),(unsigned long long)preupload_unfit,(unsigned long long)preupload_over_budget,
                     (unsigned long long)preupload_failed,(unsigned long long)preupload_passes,double(preupload_ns)/1e6,
                     (unsigned long long)preupload_taken,(unsigned long long)(preupload_taken_bytes>>20),(unsigned long long)preupload_mismatch,
                     (unsigned long long)preupload_dead,(unsigned long long)preupload_expired,preuploaded.size(),(unsigned long long)(preupload_bytes>>20));
    }
    void expire_preuploads() {
        for(auto& [key,entry]:preuploaded) {++preupload_expired;entry.view.reset();hold(std::move(entry.texture));}   // a pass in flight may still copy into it
        preuploaded.clear();preupload_bytes=0;
        log_preupload("expired");
    }
    // At a pass's start (render_pass_impl, once its helper is known): the expiry, and in a load-screen pass up to `preupload` new images.
    void preupload_pass(size_t packets,UploadHelper* helper,std::vector<VulkanTexture*>& helper_images,PreuploadPass& pass) {
        const auto now=std::chrono::steady_clock::now();
        if(!preuploaded.empty() && now-preupload_last_upload>preupload_keep)expire_preuploads();
        if(packets>=64) {preupload_last_heavy=now;return;}
        if(!helper || now-preupload_last_heavy<std::chrono::milliseconds(250))return;
        auto& offers=preupload_offers();
        std::vector<TexturePacket> batch;
        {
            std::lock_guard lock(offers.mutex);
            if(offers.queue.empty())return;
            for(size_t examined=0;!offers.queue.empty() && batch.size()<preupload && examined<4u*preupload;++examined) {
                auto& offer=offers.queue.front();
                auto live=offer.payload.lock();   // held strongly from here to the copy point (commit_preuploads drops it)
                const void* key=live.get();
                if(!key || now-offer.at>preupload_keep) ++preupload_stale;
                else if(resident_textures.count(key) || resident_array_textures.count(key) || dormant_textures.count(key) ||
                        dormant_array_textures.count(key) || preuploaded.count(key))
                    ++preupload_skipped;
                else {offer.meta.shared_rgba=std::move(live);batch.push_back(std::move(offer.meta));}
                offers.queue.pop_front();
            }
        }
        const auto begin=std::chrono::steady_clock::now();
        for(auto& t:batch) {
            RenderFormat format;
            switch(t.format) {   // the bind's texture_formats; the depth / float marker formats are never offered images
                case TexturePacket::Format::rgba8: format=RenderFormat::R8G8B8A8_UNORM;break;
                case TexturePacket::Format::bc1_rgba: format=RenderFormat::BC1_UNORM;break;
                case TexturePacket::Format::bc3_rgba: format=RenderFormat::BC3_UNORM;break;
                case TexturePacket::Format::bc5_unorm: format=RenderFormat::BC5_UNORM;break;
                default: ++preupload_unfit;continue;
            }
            const auto payload=t.bytes();
            if(payload.empty() || !t.width || !t.height) {++preupload_unfit;continue;}
            if(preupload_bytes+pass.bytes+payload.size()>preupload_budget) {++preupload_over_budget;continue;}
            try {
                const bool cube=t.dimension==TexturePacket::Dimension::cube;
                const auto desc=RenderTextureDesc::Texture(RenderTextureDimension::TEXTURE_2D,t.width,t.height,1,uint32_t(t.mips.size()+1),
                    t.array_layers(),format,cube?RenderTextureFlag::CUBE:RenderTextureFlag::NONE);
                auto created=create_scene_texture(*device,desc);
                auto* tex=dynamic_cast<VulkanTexture*>(created.get());
                if(!tex || !tex->imageView || !tex->allocation) {++preupload_failed;continue;}
                std::unique_ptr<RenderTextureView> premade;
                if(preupload_views_setting()) {   // native_first_sight_lean bit 4: the view a translated bind makes (see the bind's preupload take)
                    premade=created->createTextureView(cube?RenderTextureViewDesc::TextureCube(format):RenderTextureViewDesc::Texture2DArray(format));
                    if(!premade) {++preupload_failed;continue;}
                }
                auto meta=std::make_unique<TexturePacket>(std::move(t));
                pass.staging.push_back(rent_buffer(buffers,3,payload.size(),[&] {return device->createBuffer(RenderBufferDesc::UploadBuffer(payload.size()));}));
                UploadHelper::Job job;
                job.image=tex->vk;job.staging=checked<VulkanBuffer>(pass.staging.back());job.texture=meta.get();
                job.data=payload.data();job.size=payload.size();
                job.block=RenderFormatBlockWidth(tex->desc.format);job.levels=tex->desc.mipLevels;job.layers=tex->desc.arraySize;
                helper->add(job);
                helper_images.push_back(tex);
                const void* key=meta->shared_rgba.get();
                Preuploaded entry;
                entry.payload=meta->shared_rgba;entry.meta=std::move(meta);entry.view=std::move(premade);entry.texture=std::move(created);entry.bytes=payload.size();
                pass.bytes+=payload.size();
                pass.pending.emplace_back(key,std::move(entry));
            } catch(...) {++preupload_failed;break;}
        }
        if(!pass.pending.empty())preupload_last_upload=now;
        ++preupload_passes;
        preupload_ns+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-begin).count());
    }
    // After the helper's buffer is submitted (the copy point): the pass's images are held for the binds.
    void commit_preuploads(PreuploadPass& pass) {
        if(pass.pending.empty())return;
        for(auto& [key,entry]:pass.pending) {
            entry.meta->shared_rgba.reset();   // the CPU cache keeps the payload alive, or nothing does (then the entry is dead)
            const uint64_t bytes=entry.bytes;
            if(preuploaded.emplace(key,std::move(entry)).second) {preupload_bytes+=bytes;++preupload_uploaded;preupload_uploaded_bytes+=bytes;}
            else {entry.view.reset();hold(std::move(entry.texture));}
        }
        pass.pending.clear();
        if(preupload_passes>=preupload_logged_passes+16) {preupload_logged_passes=preupload_passes;log_preupload("pass");}
    }
    // A bind's miss: the held image of this payload when its metadata is the bind's, else null (a stale or different entry goes).
    std::unique_ptr<RenderTexture> take_preuploaded(const TexturePacket& t,std::unique_ptr<RenderTextureView>* premade_view=nullptr) {
        const auto found=preuploaded.find(t.shared_rgba.get());
        if(found==preuploaded.end())return nullptr;
        Preuploaded entry=std::move(found->second);
        preuploaded.erase(found);
        preupload_bytes-=entry.bytes;
        const auto& m=*entry.meta;
        if(entry.payload.expired()) {++preupload_dead;entry.view.reset();hold(std::move(entry.texture));return nullptr;}
        if(m.width!=t.width || m.height!=t.height || m.row_bytes!=t.row_bytes || m.format!=t.format || m.dimension!=t.dimension || !(m.mips==t.mips) ||
           entry.bytes!=t.bytes().size()) {++preupload_mismatch;entry.view.reset();hold(std::move(entry.texture));return nullptr;}
        ++preupload_taken;preupload_taken_bytes+=entry.bytes;
        if(premade_view)*premade_view=std::move(entry.view);
        return std::move(entry.texture);
    }
    // native_texture_upload_batch: the pass's upload list, its barriers and one image's regions (kept, cleared per pass).
    bool texture_upload_batch=false;
    struct UploadTarget {RenderTexture* target;const TexturePacket* texture;RenderBuffer* buffer;};
    std::vector<UploadTarget> upload_batch_targets;
    std::vector<RenderTextureBarrier> upload_batch_barriers;
    std::vector<VkBufferImageCopy> upload_batch_regions;
    uint32_t texture_dormant=0;
    bool payload_array_cache=false;   // native_payload_array_cache
    uint64_t dormant_budget_bytes=256ull<<20,dormant_bytes=0;
    uint64_t dormant_entered=0,dormant_revived=0,dormant_revived_bytes=0,dormant_expired=0,dormant_budget_evicted=0,dormant_verify_mismatch=0,
             dormant_verified=0,dormant_logged_pass=0;
    static uint64_t dormant_payload_hash(const std::vector<uint8_t>& bytes) {
        if(const auto hash=title_texture_source_hash().load(std::memory_order_relaxed))return hash(bytes.data(),bytes.size())^bytes.size();
        uint64_t h=1469598103934665603ull;
        size_t i=0;
        for(;i+8<=bytes.size();i+=8){uint64_t w;std::memcpy(&w,bytes.data()+i,8);h=(h^w)*1099511628211ull;}
        for(;i<bytes.size();++i)h=(h^bytes[i])*1099511628211ull;
        return h^bytes.size();
    }
    // An idle resident entry (already retired: memos dead, bytes off resident_bytes) goes dormant, or is held for destruction as before.
    void enter_dormant(bool arrayed,const void* key,ResidentTexture&& entry) {
        if(!texture_dormant || !entry.pin) {hold(std::move(entry));return;}
        DormantTexture d;
        d.payload=entry.pin;
        if(texture_dormant==2)d.hash=dormant_payload_hash(*entry.pin);
        entry.pin.reset();
        d.since=pass_serial;
        d.entry=std::move(entry);
        auto& map=arrayed?dormant_array_textures:dormant_textures;
        if(const auto found=map.find(key);found!=map.end()) {dormant_bytes-=found->second.entry.bytes;hold(std::move(found->second.entry));map.erase(found);}
        dormant_bytes+=d.entry.bytes;++dormant_entered;
        map.emplace(key,std::move(d));
    }
    // The 32-pass sweep: dormant entries whose snapshot died go; past the budget the longest-dormant go. Every ~4,096 passes, a log line.
    void sweep_dormant() {
        if(!texture_dormant)return;
        // native_sweep_candidates: the expiry scan every kDormantExpiryEvery sweeps, and whenever the budget is exceeded (so the budget pass
        // below sees the entries it would have seen). An expired entry is never revived (revive_dormant checks), so leaving it changes no bind.
        const bool expiry=!sweep_candidates || dormant_bytes>dormant_budget_bytes || dormant_sweep_phase++%kDormantExpiryEvery==0;
        if(sweep_candidates)++(expiry?sweep_stats.dormant_full:sweep_stats.dormant_skipped);
        if(!expiry && sweep_candidates>=2)
            for(const auto* map:{&dormant_textures,&dormant_array_textures})
                for(const auto& [key,d]:*map)sweep_stats.dormant_deferred+=d.payload.expired();
        if(expiry) {
        for(auto* map:{&dormant_textures,&dormant_array_textures})
            for(auto it=map->begin();it!=map->end();)
                if(it->second.payload.expired()) {dormant_bytes-=it->second.entry.bytes;++dormant_expired;hold(std::move(it->second.entry));it=map->erase(it);}
                else ++it;
        }
        if(dormant_bytes>dormant_budget_bytes) {
            std::vector<std::pair<uint64_t,std::pair<bool,const void*>>> order;
            for(const bool arrayed:{false,true})
                for(const auto& [key,d]:arrayed?dormant_array_textures:dormant_textures)order.push_back({d.since,{arrayed,key}});
            std::sort(order.begin(),order.end(),[](const auto& a,const auto& b){return a.first<b.first;});
            for(const auto& [since,which]:order) {
                if(dormant_bytes<=dormant_budget_bytes)break;
                auto& map=which.first?dormant_array_textures:dormant_textures;
                const auto found=map.find(which.second);
                if(found==map.end())continue;
                dormant_bytes-=found->second.entry.bytes;++dormant_budget_evicted;hold(std::move(found->second.entry));map.erase(found);
            }
        }
        if(pass_serial>=dormant_logged_pass+4096) {
            dormant_logged_pass=pass_serial;
            std::fprintf(stderr,"native texture dormant: mode=%u entered=%llu revived=%llu (%llu MB) expired=%llu budget_evicted=%llu entries=%zu+%zu "
                         "dormant_MB=%llu resident=%zu+%zu resident_MB=%llu verified=%llu mismatches=%llu pass=%llu\n",texture_dormant,
                         (unsigned long long)dormant_entered,(unsigned long long)dormant_revived,(unsigned long long)(dormant_revived_bytes>>20),
                         (unsigned long long)dormant_expired,(unsigned long long)dormant_budget_evicted,dormant_textures.size(),
                         dormant_array_textures.size(),(unsigned long long)(dormant_bytes>>20),resident_textures.size(),resident_array_textures.size(),
                         (unsigned long long)(resident_bytes>>20),(unsigned long long)dormant_verified,(unsigned long long)dormant_verify_mismatch,
                         (unsigned long long)pass_serial);
        }
    }
    // native_sweep_candidates. The idle sweep (every 32 passes) evicts an entry whose last use is more than
    // resident_idle_passes old; the set sweep (every 64) retires a set unused for kPersistentSetAge. Both walked every entry - cold node
    // chases, a measurable cost a present on heavy stretches. An entry's last use only grows (binds and the lazy refresh write the
    // current pass) and a new entry starts at the current pass, so an entry a full scan at pass F finds used at or after
    // F + interval * sweeps - limit cannot go at any of the next `sweeps` sweeps: the full scan lists only the others, and the sweeps between
    // walk that list (dropping entries used since). The same entries go at the same sweeps; only the order of a sweep's evictions follows
    // the list instead of the map (eviction order changes no image, set or memo outcome). Mode 2 runs today's full scan after each sweep and
    // counts, logs and removes anything left that it would have removed.
    uint32_t sweep_candidates=0;
    static constexpr uint64_t kIdleCandidateSweeps=7;   // 32 * 7 = 224 passes, under resident_idle_passes (360)
    static constexpr uint64_t kSetCandidateSweeps=4;    // 64 * 4 = 256 passes, under kPersistentSetAge (480)
    static constexpr uint32_t kDormantExpiryEvery=4;
    std::vector<const void*> idle_list_resident,idle_list_array;
    std::vector<uint64_t> idle_list_payload;
    bool idle_candidates_valid=false,idle_full_now=false;
    uint64_t idle_full_serial=0;
    struct SetCandidate {uint64_t key;const uint64_t* use;};   // use: the set's shared last-use cell, compared as an address before it is read
    std::vector<SetCandidate> set_candidates;
    bool set_candidates_valid=false;
    uint64_t set_full_serial=0;
    uint32_t dormant_sweep_phase=0;
    struct SweepStats {
        uint64_t idle_full=0,idle_partial=0,idle_examined=0,idle_listed=0,idle_evicted=0,idle_missed=0;
        uint64_t set_full=0,set_partial=0,set_examined=0,set_listed=0,set_retired=0,set_missed=0;
        uint64_t dormant_full=0,dormant_skipped=0,dormant_deferred=0,logged_pass=0;
    } sweep_stats;
    // One map's idle pass: a full scan (listing the entries that may go before the next one) or a walk of the list.
    template<class Map,class Key,class Evict> void idle_candidate_pass(Map& map,std::vector<Key>& list,Evict&& evict) {
        const uint64_t horizon=idle_full_serial+32*kIdleCandidateSweeps;
        const uint64_t keep_below=horizon>resident_idle_passes?horizon-resident_idle_passes:0;
        const auto idle=[this](uint64_t last_use){return pass_serial-last_use>resident_idle_passes;};
        if(idle_full_now) {
            list.clear();
            for(auto it=map.begin();it!=map.end();) {
                ++sweep_stats.idle_examined;
                if(idle(it->second.last_use)) {++sweep_stats.idle_evicted;it=evict(it);continue;}
                if(it->second.last_use<keep_below)list.push_back(it->first);
                ++it;
            }
        } else {
            size_t kept=0;
            for(size_t i=0;i<list.size();++i) {
                ++sweep_stats.idle_examined;
                const auto found=map.find(list[i]);
                if(found==map.end())continue;
                if(idle(found->second.last_use)) {++sweep_stats.idle_evicted;evict(found);continue;}
                if(found->second.last_use<keep_below)list[kept++]=list[i];
            }
            list.resize(kept);
        }
        sweep_stats.idle_listed+=list.size();
        if(sweep_candidates>=2)
            for(auto it=map.begin();it!=map.end();) {
                if(!idle(it->second.last_use)) {++it;continue;}
                if(++sweep_stats.idle_missed<=8)
                    std::fprintf(stderr,"native sweep candidates: MISSED idle entry last_use=%llu pass=%llu full=%llu list=%zu\n",
                                 (unsigned long long)it->second.last_use,(unsigned long long)pass_serial,(unsigned long long)idle_full_serial,
                                 list.size());
                it=evict(it);
            }
    }
    // The idle sweep's resident maps (payload=false, where today's loop over both resident maps ran) or its payload map (payload=true).
    void sweep_idle_candidates(bool payload) {
        if(!payload) {
            idle_full_now=!idle_candidates_valid || pass_serial>idle_full_serial+32*kIdleCandidateSweeps;
            if(idle_full_now) {idle_full_serial=pass_serial;idle_candidates_valid=true;++sweep_stats.idle_full;}
            else ++sweep_stats.idle_partial;
            for(const bool arrayed:{false,true}) {
                auto& map=arrayed?resident_array_textures:resident_textures;
                idle_candidate_pass(map,arrayed?idle_list_array:idle_list_resident,[&](auto it) {
                    ++trace_idle_evicted;retire_resident(it->second);
                    resident_bytes-=it->second.bytes;enter_dormant(arrayed,it->first,std::move(it->second));
                    return map.erase(it);
                });
            }
            return;
        }
        idle_candidate_pass(payload_textures,idle_list_payload,[&](auto it) {
            payload_bytes-=it->second.bytes;hold(std::move(it->second));return payload_textures.erase(it);
        });
        if(pass_serial>=sweep_stats.logged_pass+8192) {
            sweep_stats.logged_pass=pass_serial;
            const auto& t=sweep_stats;
            std::fprintf(stderr,"native sweep candidates: mode=%u idle full=%llu partial=%llu examined=%llu listed=%llu evicted=%llu missed=%llu | "
                         "sets full=%llu partial=%llu examined=%llu listed=%llu retired=%llu missed=%llu | dormant full=%llu skipped=%llu "
                         "deferred=%llu | resident=%zu+%zu payload=%zu sets=%zu pass=%llu\n",sweep_candidates,
                         (unsigned long long)t.idle_full,(unsigned long long)t.idle_partial,(unsigned long long)t.idle_examined,
                         (unsigned long long)t.idle_listed,(unsigned long long)t.idle_evicted,(unsigned long long)t.idle_missed,
                         (unsigned long long)t.set_full,(unsigned long long)t.set_partial,(unsigned long long)t.set_examined,
                         (unsigned long long)t.set_listed,(unsigned long long)t.set_retired,(unsigned long long)t.set_missed,
                         (unsigned long long)t.dormant_full,(unsigned long long)t.dormant_skipped,(unsigned long long)t.dormant_deferred,
                         resident_textures.size(),resident_array_textures.size(),payload_textures.size(),persistent_set_count,
                         (unsigned long long)pass_serial);
        }
    }
    // retire_persistent_sets under native_sweep_candidates, at or under the set limit (the over-limit median pass stays today's).
    void retire_persistent_set_candidates() {
        const uint64_t cutoff=pass_serial>kPersistentSetAge?pass_serial-kPersistentSetAge:0;
        const bool full=!set_candidates_valid || pass_serial>set_full_serial+64*kSetCandidateSweeps;
        if(full) {set_full_serial=pass_serial;set_candidates_valid=true;set_candidates.clear();++sweep_stats.set_full;}
        else ++sweep_stats.set_partial;
        const uint64_t horizon=set_full_serial+64*kSetCandidateSweeps;
        const uint64_t keep_below=horizon>kPersistentSetAge?horizon-kPersistentSetAge:0;
        std::vector<std::pair<VkDescriptorPool,VkDescriptorSet>> retired;
        const auto retire_at=[&](std::vector<PersistentTranslatedSet>& bucket,size_t k) {
            retired.push_back({bucket[k].pool,bucket[k].set});
            *bucket[k].last_use=kRetiredSet;   // a memo naming this set sees it gone (native_memo_precise_invalidation)
            if(k+1!=bucket.size())bucket[k]=std::move(bucket.back());
            bucket.pop_back();
        };
        if(full) {
            for(auto it=persistent_sets.begin();it!=persistent_sets.end();) {
                auto& bucket=it->second;
                for(size_t k=bucket.size();k-- >0;) {
                    ++sweep_stats.set_examined;
                    const uint64_t use=*bucket[k].last_use;
                    if(use<cutoff)retire_at(bucket,k);
                    else if(use<keep_below)set_candidates.push_back({it->first,bucket[k].last_use.get()});
                }
                it=bucket.empty()?persistent_sets.erase(it):std::next(it);
            }
        } else {
            size_t kept=0;
            for(size_t i=0;i<set_candidates.size();++i) {
                ++sweep_stats.set_examined;
                const auto candidate=set_candidates[i];
                const auto found=persistent_sets.find(candidate.key);
                if(found==persistent_sets.end())continue;
                auto& bucket=found->second;
                size_t k=0;
                while(k<bucket.size() && bucket[k].last_use.get()!=candidate.use)++k;
                if(k==bucket.size())continue;   // retired since (its cell may be gone: never read unless found in the bucket)
                const uint64_t use=*candidate.use;
                if(use<cutoff) {retire_at(bucket,k);if(bucket.empty())persistent_sets.erase(found);continue;}
                if(use<keep_below)set_candidates[kept++]=candidate;
            }
            set_candidates.resize(kept);
        }
        sweep_stats.set_listed+=set_candidates.size();
        if(sweep_candidates>=2)
            for(auto it=persistent_sets.begin();it!=persistent_sets.end();) {
                auto& bucket=it->second;
                for(size_t k=bucket.size();k-- >0;)
                    if(*bucket[k].last_use<cutoff) {
                        if(++sweep_stats.set_missed<=8)
                            std::fprintf(stderr,"native sweep candidates: MISSED set last_use=%llu pass=%llu full=%llu list=%zu\n",
                                         (unsigned long long)*bucket[k].last_use,(unsigned long long)pass_serial,
                                         (unsigned long long)set_full_serial,set_candidates.size());
                        retire_at(bucket,k);
                    }
                it=bucket.empty()?persistent_sets.erase(it):std::next(it);
            }
        sweep_stats.set_retired+=retired.size();
        if(retired.empty())return;
        ++persistent_set_epoch;
        persistent_set_count-=retired.size();
        VkDevice device_vk=checked<VulkanDevice>(device)->vk;
        std::shared_ptr<void> release;
        if(descriptor_pool_reset)   // native_descriptor_pool_reset: reset pools count their sets off (alive: false once the session is torn down)
            release=std::shared_ptr<void>(nullptr,[this,alive=reset_alive,device_vk,retired=std::move(retired)](void*) {
                if(*alive)release_persistent_sets(device_vk,retired);   // else the pools are destroyed with the session (their sets with them)
            });
        else release=std::shared_ptr<void>(nullptr,[device_vk,retired=std::move(retired)](void*) {
            for(const auto& [pool,set]:retired)vkFreeDescriptorSets(device_vk,pool,1,&set);
        });
        keep_alive(release);
    }
    // A bind that found no resident image: the dormant one of this payload, moved back to the resident map (nullptr: none, or not usable).
    ResidentTexture* revive_dormant(bool arrayed,const TexturePacket& t) {
        if(!texture_dormant || !t.shared_rgba)return nullptr;
        auto& map=arrayed?dormant_array_textures:dormant_textures;
        const auto found=map.find(t.shared_rgba.get());
        if(found==map.end())return nullptr;
        auto& d=found->second;
        const auto& e=d.entry;
        bool usable=!d.payload.expired() && !d.payload.owner_before(t.shared_rgba) && !t.shared_rgba.owner_before(d.payload) &&
                    e.width==t.width && e.height==t.height && e.row_bytes==t.row_bytes && e.format==t.format && e.dimension==t.dimension &&
                    e.mips==t.mips && e.bytes==t.shared_rgba->size();
        if(usable && texture_dormant==2) {
            ++dormant_verified;
            if(dormant_payload_hash(*t.shared_rgba)!=d.hash) {
                usable=false;
                if(++dormant_verify_mismatch<=8)
                    std::fprintf(stderr,"native texture dormant: verify MISMATCH %ux%u format=%u bytes=%zu dormant for %llu passes\n",t.width,t.height,
                                 uint32_t(t.format),t.shared_rgba->size(),(unsigned long long)(pass_serial-d.since));
            }
        }
        dormant_bytes-=e.bytes;
        if(!usable) {hold(std::move(d.entry));map.erase(found);return nullptr;}
        ResidentTexture entry=std::move(d.entry);
        map.erase(found);
        entry.pin=t.shared_rgba;entry.last_use=pass_serial;
        resident_bytes+=entry.bytes;++dormant_revived;dormant_revived_bytes+=entry.bytes;
        auto& resident=arrayed?resident_array_textures:resident_textures;
        const auto [placed,inserted]=resident.emplace(t.shared_rgba.get(),std::move(entry));
        if(!inserted)return nullptr;   // cannot happen (the caller found no resident entry); the moved-from value is destroyed with nothing in it
        return &placed->second;
    }
    std::vector<SkippedShadowDraw> skipped_last_pass;
    // array_view: the snapshot as the 2D-array image a translated program samples (made on first use).
    struct FogDepth {RetainedTarget target;uint64_t frame=0,order=0;bool consumed=false;std::unique_ptr<RenderTextureView> array_view;};
    std::optional<FogDepth> fog_depth;
    // native_depth_history: the last frame's fog snapshot, kept one frame past its own (retire_frame) for the draws that sample the depth before
    // this frame's snapshot exists. Only bound, never written; it goes back to the target pool when the next frame's snapshot replaces it.
    std::optional<FogDepth> previous_fog_depth;
    // native_inset_fog_depth: the frame's snapshot, set aside while a pass of another size (the ped-cam inset) makes and uses its own.
    std::optional<FogDepth> fog_depth_aside;
    // The snapshot a translated depth sampler reads: this frame's, else (native_depth_history) the previous frame's of the same size, else none.
    const FogDepth* depth_snapshot_for(const DrawPacket& packet) const {
        const bool sized_frame=!packet.chain_op;
        if(fog_depth && fog_depth->frame==packet.frame_id &&
           (!sized_frame || (fog_depth->target.width==packet.width && fog_depth->target.height==packet.height)))
            return &*fog_depth;
        // Kept by retire_frame, so it is an earlier frame's: the packets' frame_id does not tell frames apart (the presenter numbers every
        // composition's packets from 1), so the test is that this frame has made no snapshot yet.
        if(RenderSession::depth_history_setting() && sized_frame && !fog_depth && previous_fog_depth && previous_fog_depth->target.texture &&
           previous_fog_depth->target.width==packet.width && previous_fog_depth->target.height==packet.height)
            return &*previous_fog_depth;
        return nullptr;
    }
    struct ExposureProducer {DrawPacket::PostfxOperationIdentity operation;uint64_t frame=0,key=0;};
    struct ExposureHistory {RetainedTarget target;ExposureProducer producer;};
    std::optional<ExposureHistory> exposure_history;
    std::optional<ExposureProducer> exposure_candidate;
    bool selected_exposure_history=false,exposure_priming=false;
    std::optional<DrawPacket::AttachmentTarget> attachment_target;
    std::shared_ptr<MsaaShared> msaa_shared;   // before msaa: the passes' attachments hold it, and it dies before the device
    std::unique_ptr<MsaaAttachments> msaa;
    uint32_t width=0,height=0,samples=0;
    uint64_t frame=0,first_draw=0,last_draw=0;
    uint64_t completed=0,retired_submissions=0,target_generations=0;
    uint64_t color_id=0,depth_id=0,resolved_id=0,resolved_depth_id=0,postfx_source_id=0;
    ExecutionLedger execution;
    TitleGraphCompletion title_graph;
    bool profile=false,pipeline_cache=true,texture_create_trace=false,pair_texture_trace=false;void* native_window=nullptr;bool allow_own_window=false;
    void* wayland_display=nullptr;void* wayland_surface=nullptr;void (*window_size)(void*,uint32_t*,uint32_t*)=nullptr;void* window_size_context=nullptr;void* metal_layer=nullptr;
    uint32_t inject_failure_every=0;uint64_t injection_counter=0;
    RenderPerformance performance;
    bool failed=false,stencil_initialized=false,suppress_preceding_clear=false,current_is_shadow=false;
    uint64_t track(const std::unique_ptr<RenderTexture>& texture,uint32_t width,uint32_t height,uint32_t samples,const char* aspect) {
        checked<VulkanTexture>(texture);return execution.create_attachment(width,height,samples,aspect);
    }
    explicit Impl(RenderSessionOptions options):profile(options.profile),pipeline_cache(options.pipeline_cache),texture_create_trace(options.texture_create_trace),pair_texture_trace(options.pair_texture_trace),native_window(options.native_window),allow_own_window(options.allow_own_window),
        wayland_display(options.wayland_display),wayland_surface(options.wayland_surface),window_size(options.window_size),window_size_context(options.window_size_context),metal_layer(options.metal_layer),
        inject_failure_every(options.inject_failure_every) {
#if defined(__APPLE__)
        prepare_apple_vulkan_loader();
#endif
        interface=std::make_unique<VulkanInterface>();
        if(!interface->isValid()) throw Error(ErrorCode::creation,"Vulkan interface");
        device=interface->createDevice("");
        checked<VulkanDevice>(device);
        queue=device->createCommandQueue(RenderCommandListType::DIRECT);
        auto* q=dynamic_cast<VulkanCommandQueue*>(queue.get());
        if(!q || !q->queue || !q->queue->vk) throw Error(ErrorCode::creation,"graphics queue");
        gpu_profile.every=options.gpu_draw_profile_every;
        gpu_profile.path=options.gpu_draw_profile_file;
        batch_time_path=options.batch_gpu_time_file;
        pass_overlap=options.pass_overlap;
        one_recording=options.chain_one_recording;
        pool_retained_targets=options.pool_retained_targets;
        translated_set_cache=options.translated_set_cache;
        translated_sets_persistent=options.translated_set_cache && options.translated_sets_persistent;
        descriptor_pool_reset=translated_sets_persistent?options.descriptor_pool_reset:0u;   // native_descriptor_pool_reset
        descriptor_pool_reserve=std::min<uint32_t>(options.descriptor_pool_reserve,8u);   // native_descriptor_pool_reserve
        translated_pool_reserve=std::min<uint32_t>(options.translated_pool_reserve,48u);   // native_translated_pool_reserve
        translated_pool_reserve_sets=options.translated_pool_reserve_sets;
        translated_binding_memo=translated_sets_persistent && options.translated_binding_memo;
        translated_lean_path=translated_binding_memo && options.translated_lean_path;
        lean_block_reuse=options.lean_block_reuse;
        lean_resident=options.lean_resident_memory;
        lean_resident_indices=lean_resident && options.lean_resident_indices;
        index_resident_slot=lean_resident_indices?options.index_resident_slot:0u;
        fetch_resident=lean_resident?options.fetch_resident:0u;
        template_fetch=lean_resident?std::min<uint32_t>(options.template_fetch,2u):0u;
        if(options.template_fetch)
            std::fprintf(stderr,"native template fetch blocks: mode=%u (asked %u; needs native_lean_resident_memory)\n",template_fetch,options.template_fetch);
        resident_table=lean_resident?options.resident_table:0u;
        block_prefetch=std::min<uint32_t>(options.block_prefetch,3u);
        lean_memo_summary=translated_lean_path?std::min<uint32_t>(options.lean_memo_summary,2u):0u;
        lean_prefetch_fit=translated_lean_path && options.lean_prefetch_fit;
        lean_resident_memory.fetch.base=TranslatedRing::size+2*LeanResident::half*(lean_resident_indices?2:1);
        lean_resident_memory.fetch.half_bytes=LeanResident::fetch_half;
        // native_template_presenter_state: needs the lean path with binding and pipeline ids (its stamps are theirs); the resident system blocks
        // (modes 1, 2) also need the resident ring.
        template_state=std::min<uint32_t>(options.template_presenter_state,3u);
        if(template_state && !(translated_lean_path && lean_binding_ids_setting() && lean_pipeline_ids_setting())) {
            std::fprintf(stderr,"native template presenter state: %u asked, but it needs native_translated_lean_path, native_lean_binding_ids and "
                                "native_lean_pipeline_ids; off\n",template_state);
            template_state=0;
        }
        template_system=(template_state==1 || template_state==2) && lean_resident;
        lean_resident_memory.system.base=lean_resident_memory.fetch.base+(fetch_pair()?2*LeanResident::fetch_half+256:0);
        lean_resident_memory.system.half_bytes=LeanResident::fetch_half;
        if(template_state)
            std::fprintf(stderr,"native template presenter state: mode=%u resident system blocks=%d\n",template_state,int(template_system));
        lean_untextured=options.lean_untextured;
        memo_precise=options.memo_precise_invalidation;
        persistent_cascades=options.persistent_cascades;
        lean_lazy_last_use=options.lean_lazy_last_use;
        arena_lean_reserve=options.arena_lean_reserve;
        target_pool_enabled=options.target_pool;
        texture_dormant=std::min<uint32_t>(options.texture_dormant,2u);
        payload_array_cache=options.payload_array_cache;
        sweep_candidates=std::min<uint32_t>(options.sweep_candidates,2u);
        dormant_budget_bytes=uint64_t(options.texture_dormant_mb)<<20;
        texture_upload_batch=options.texture_upload_batch;
        memo_preclear=options.memo_preclear;
        preupload=std::min<uint32_t>(options.texture_preupload,1024u);   // native_texture_preupload (needs the upload helper: set below)
        preupload_budget=uint64_t(options.texture_preupload_mb)<<20;
        preupload_keep=std::chrono::milliseconds(options.texture_preupload_keep_ms);
        if(memo_preclear)std::fprintf(stderr,"native memo preclear: on, at %u memos in a load screen; every clear destroyed on a nice-19 thread\n",memo_preclear);
        if(options.texture_block_pool) {
            RenderPoolDesc pool_desc;
            pool_desc.heapType=RenderHeapType::DEFAULT;
            pool_desc.minBlockCount=std::min<uint32_t>(options.texture_block_pool,8u);
            scene_texture_pool=device->createPool(pool_desc);
            const auto* vulkan=dynamic_cast<const VulkanPool*>(scene_texture_pool.get());
            if(!vulkan || vulkan->vk==VK_NULL_HANDLE)scene_texture_pool.reset();
            std::fprintf(stderr,"native texture block pool: %s (%u blocks kept)\n",scene_texture_pool?"on":"pool creation failed; default heap",
                         pool_desc.minBlockCount);
        }
        resident_guest_memory=options.resident_guest_memory;
        index16=options.index16;
        arena_host_memory=options.arena_host_memory;
        parallel_arena=options.parallel_arena_helpers!=0;
        parallel_lean=options.parallel_lean_helpers!=0;
        pass_scratch_reuse=options.pass_scratch_reuse;
        execution.keep_draw_tables(options.pass_scratch_reuse);
        parallel_validate=options.parallel_validate_helpers!=0;
        if(const uint32_t helpers=std::max({options.parallel_validate_helpers,options.parallel_arena_helpers,options.parallel_lean_helpers}))
            pass_helpers=std::make_unique<PassHelpers>(helpers);
        index_heap_bytes=uint64_t(std::min<uint32_t>(options.index_heap_mb,1024u))<<20;
        index_heap_verify=options.index_heap_verify;
        block_heap_bytes=uint64_t(std::min<uint32_t>(options.block_heap_mb,1024u))<<20;
        block_heap_verify=options.block_heap_verify;
        record_defer_join=options.record_defer_join;
        ring_copy_async=std::min<uint32_t>(options.ring_copy_async,2u);
        ring_copy_batch=std::max<uint32_t>(options.ring_copy_batch,16u);
        lean_pre=std::min<uint32_t>(options.lean_pre,2u);
        if(lean_pre)std::fprintf(stderr,"native lean pre: mode=%u helpers=%zu\n",lean_pre,pass_helpers?pass_helpers->size():size_t(0));
        if(ring_copy_async)
            std::fprintf(stderr,"native ring copy async: mode=%u batch=%u helpers=%zu%s\n",ring_copy_async,ring_copy_batch,
                         pass_helpers?pass_helpers->size():size_t(0),!pass_helpers?" (no pass helpers: off)":parallel_arena?" (native_parallel_arena on: off)":"");
        if(options.parallel_record) {
            if(!pass_helpers || pass_helpers->size()==0)
                std::fprintf(stderr,"native parallel record: mode %u asked, but there are no pass helpers (native_parallel_lean / "
                                    "native_parallel_validate / native_parallel_arena all 0); off\n",options.parallel_record);
            else {
                auto* vulkan=checked<VulkanDevice>(device);
                auto* q=dynamic_cast<VulkanCommandQueue*>(queue.get());
                parallel_record=std::make_unique<ParallelRecord>(vulkan->vk,q->familyIndex,std::min<uint32_t>(options.parallel_record,2u));
                std::fprintf(stderr,"native parallel record: mode=%u helpers=%zu chunks up to %zu, passes of %u+ draws\n",parallel_record->mode,
                             pass_helpers->size(),2*(pass_helpers->size()+1),kParallelRecordMinDraws);
            }
        }
        if(options.texture_upload_helper) {
            auto* vulkan=checked<VulkanDevice>(device);
            auto* q=dynamic_cast<VulkanCommandQueue*>(queue.get());
            upload_helper=std::make_unique<UploadHelper>(vulkan->vk,q->queue->vk,q->queue->mutex.get(),q->familyIndex,
                                                         std::min<uint32_t>(options.texture_upload_helper,2u),
                                                         vulkan->capabilities.geometryShader);
        }
        if(preupload && !upload_helper)preupload=0;
        if(preupload) {
            preupload_offers().wanted.store(true,std::memory_order_relaxed);
            std::fprintf(stderr,"native texture preupload: on, up to %u images a load-screen pass, %u MB held, kept %u ms\n",preupload,
                         options.texture_preupload_mb,options.texture_preupload_keep_ms);
        }
        pipeline_slow_log_us=options.pipeline_slow_log_us;
        if(options.vk_pipeline_cache) {
            if(options.vk_pipeline_cache_file.empty())
                std::fprintf(stderr,"native vk pipeline cache: mode %u asked, but there is no file (no user data root and no "
                                    "native_vk_pipeline_cache_file); off\n",options.vk_pipeline_cache);
            else
                vk_cache=std::make_unique<PipelineCacheStore>(checked<VulkanDevice>(device),options.vk_pipeline_cache_file,
                                                               options.vk_pipeline_cache_seed_file);
        }
        if(options.pipeline_prewarm && pipeline_cache) {
            if(options.pipeline_prewarm_file.empty())
                std::fprintf(stderr,"native pipeline prewarm: mode %u asked, but there is no file (no user data root and no "
                                    "native_pipeline_prewarm_file); off\n",options.pipeline_prewarm);
            else
                prewarm=std::make_unique<PipelinePrewarm>(std::min<uint32_t>(options.pipeline_prewarm,3u),options.pipeline_prewarm_file,device.get(),
                                                          options.pipeline_prewarm_threads);
        }
    }
    // An in-flight pass may still be running: its owners must not be destroyed under it.
    ~Impl() {
        if(pass_helpers)pass_helpers->join();   // native_record_defer_join: chunks still running read owners the members below hold
        stop_memo_reaper();   // native_memo_preclear: the buried tables destroyed before anything they were made against
        auto* d=device?dynamic_cast<VulkanDevice*>(device.get()):nullptr;
        if(d && (!in_flight.empty() || !present_semaphores.empty() || !present_ready_by_image.empty() || !translated_set_layouts.empty() ||
                 !persistent_pools.empty()))vkDeviceWaitIdle(d->vk);
        // Retired persistent sets are freed by their in-flight owners: those run first, while the pools exist; the pools then free the rest.
        in_flight.clear();
        *reset_alive=false;   // native_descriptor_pool_reset: a release still held elsewhere no longer counts into reset_pools
        if(d)for(const VkDescriptorPool pool:persistent_pools)vkDestroyDescriptorPool(d->vk,pool,nullptr);
        if(d && batch_time_pool)vkDestroyQueryPool(d->vk,batch_time_pool,nullptr);   // after the batches' readers above
        if(batch_time_out)std::fclose(batch_time_out);
        if(d)for(const auto& [pool,capacity]:spare_translated_pools)vkDestroyDescriptorPool(d->vk,pool,nullptr);   // returned by the passes above
        // Pipelines and sets that use these layouts are gone or idle by now (the bundle cache holds pipelines; the layouts outliving their
        // pipelines' creation is enough for Vulkan).
        if(d)for(const auto& [bindings,layout]:translated_set_layouts)vkDestroyDescriptorSetLayout(d->vk,layout,nullptr);
        if(d && resident_memory.mapped)vmaUnmapMemory(d->allocator,resident_memory.allocation);
        index_heap_deactivate(index_heap_generation);   // idle (above): no pass reads it; the decoders stop placing before the unmap
        lean_heap_deactivate(block_heap_generation);   // native_block_heap: likewise; it waits for a converter still writing a block
        if(d && ring.mapped)vmaUnmapMemory(d->allocator,ring.allocation);
        // native_texture_upload_helper: joined, its own submissions waited for (their fences), then its fences and pool destroyed.
        upload_helper.reset();
        if(preupload) {   // native_texture_preupload: the offers (their payload references) and the held images, after every copy completed
            log_preupload("end");
            auto& offers=preupload_offers();
            offers.wanted.store(false,std::memory_order_relaxed);
            std::lock_guard lock(offers.mutex);
            offers.queue.clear();
        }
        preuploaded.clear();
    }
};
std::atomic_flag RenderSession::Impl::DispatchLease::occupied=ATOMIC_FLAG_INIT;
RenderSession::RenderSession(RenderSessionOptions options):impl_(std::make_unique<Impl>(options)) {}
RenderSession::~RenderSession()=default;
RenderPerformance RenderSession::performance() const {return impl_->performance;}
std::vector<std::array<uint32_t,2>> RenderSession::shadow_cascade_sizes() const {
    std::vector<std::array<uint32_t,2>> sizes;
    for(const auto& cascade:impl_->shadow_depth)sizes.push_back({cascade.width,cascade.height});
    return sizes;
}
std::vector<SkippedShadowDraw> RenderSession::last_pass_skipped_shadow_draws() const {return impl_->skipped_last_pass;}
// native_lean_binding_ids: binding signatures interned to ids, in 16 shards (the converters call this concurrently). A shard past its bound is
// cleared and the generation moves, so ids of the old generation name nothing.
namespace {
size_t intern_fast_hash(const std::string& key);
// The shard map's hash: the fast hash when native_intern_fast_hash is on (one function per run), so a miss does not hash the key a second
// way under the shard's lock.
struct InternKeyHash {
    size_t operator()(const std::string& key) const {
        static const bool fast=RenderSession::intern_fast_hash_setting();
        return fast?intern_fast_hash(key):std::hash<std::string>{}(key);
    }
};
struct LeanBindingShard {
    std::mutex mutex;
    std::unordered_map<std::string,uint32_t,InternKeyHash> ids;
};
std::array<LeanBindingShard,16>& lean_binding_shards() {static auto* shards=new std::array<LeanBindingShard,16>();return *shards;}
std::atomic<uint32_t> g_lean_binding_generation{1};
// A converting thread's recent interns, direct-mapped by the key's hash: a key met again (most packets, frame after frame) gets its id without
// the shard's lock and map (the interning was a measurable share of the Deck's stream workers). A hit compares the whole key, so an id is
// still only ever handed to equal bytes; the id keeps the generation it was given under, which the presenter checks.
struct InternMemo {size_t hash=0;std::string key;uint32_t id=0,generation=0;};
// native_intern_fast_hash: eight bytes a step, a multiply-xorshift mix (std::hash's Hash_bytes went a byte at a time through 150-400 bytes).
size_t intern_fast_hash(const std::string& key) {
    uint64_t h=0x9E3779B97F4A7C15ull^key.size();
    const char* p=key.data();
    size_t n=key.size();
    for(;n>=8;p+=8,n-=8) {uint64_t w;std::memcpy(&w,p,8);h=(h^w)*0xff51afd7ed558ccdull;h^=h>>32;}
    uint64_t tail=0;std::memcpy(&tail,p,n);
    h=(h^tail)*0xc4ceb9fe1a85ec53ull;
    h^=h>>29;h*=0xff51afd7ed558ccdull;h^=h>>32;
    return size_t(h);
}
// The per-thread memo's slots (native_intern_memo_slots, a power of two; read once).
std::vector<InternMemo> make_intern_memo() {
    uint32_t slots=std::clamp<uint32_t>(RenderSession::intern_memo_slots_setting(),256u,65536u);
    slots=std::bit_floor(slots);
    return std::vector<InternMemo>(slots);
}
std::pair<uint32_t,uint32_t> intern_key(std::array<LeanBindingShard,16>& shards,std::atomic<uint32_t>& generation,const std::string& key,
                                        std::vector<InternMemo>& memo) {
    static const bool fast=RenderSession::intern_fast_hash_setting();   // read once: one hash function per run, so ids and shards agree
    const size_t hash=fast ? intern_fast_hash(key) : std::hash<std::string>{}(key);
    auto& slot=memo[(hash^(hash>>29))&(memo.size()-1)];
    if(slot.id && slot.hash==hash && slot.key==key)return {slot.id,slot.generation};
    const uint32_t shard_index=uint32_t(hash>>60);
    auto& shard=shards[shard_index];
    uint32_t id=0,assigned=0;
    {
        std::lock_guard lock(shard.mutex);
        if(shard.ids.size()>=(1u<<16)) {shard.ids.clear();generation.fetch_add(1,std::memory_order_acq_rel);}
        const auto [it,inserted]=shard.ids.try_emplace(key,uint32_t(shard.ids.size()+1));
        id=shard_index<<27|it->second;
        assigned=generation.load(std::memory_order_acquire);
    }
    slot.hash=hash;slot.key=key;slot.id=id;slot.generation=assigned;
    return {id,assigned};
}
}
uint32_t& RenderSession::lean_binding_ids_setting() {static uint32_t mode=0;return mode;}
uint32_t& RenderSession::lean_pipeline_ids_setting() {static uint32_t mode=0;return mode;}
uint32_t& RenderSession::lean_records_setting() {static uint32_t mode=0;return mode;}
bool& RenderSession::shadow_preplan_skip_setting() {static bool on=false;return on;}
bool& RenderSession::depth_history_setting() {static bool on=false;return on;}
bool& RenderSession::lean_flags_setting() {static bool on=false;return on;}
bool& RenderSession::lean_intern_placeholders_setting() {static bool on=false;return on;}
namespace {
// native_lean_intern_placeholders: the interned payloads. Immortal (never erased), at most kPlaceholderSlots distinct contents of at most
// kPlaceholderBytes each; past either limit a payload stays inline (the packet is unchanged, so its draw takes the full path as before).
constexpr size_t kPlaceholderBytes=96,kPlaceholderSlots=64;
std::mutex g_placeholder_mutex;
std::map<std::vector<uint8_t>,std::shared_ptr<const std::vector<uint8_t>>> g_placeholders;
std::array<std::atomic<const void*>,kPlaceholderSlots> g_placeholder_ptrs{};
std::atomic<uint32_t> g_placeholder_count{0};
std::shared_ptr<const std::vector<uint8_t>> intern_placeholder(const std::vector<uint8_t>& bytes) {
    // One per converting thread in front of the table: the same few stand-ins recur on every draw.
    thread_local std::vector<std::pair<std::vector<uint8_t>,std::shared_ptr<const std::vector<uint8_t>>>> local;
    for(const auto& [k,v]:local)if(k==bytes)return v;
    std::shared_ptr<const std::vector<uint8_t>> out;
    {
        std::lock_guard lock(g_placeholder_mutex);
        if(auto it=g_placeholders.find(bytes);it!=g_placeholders.end())out=it->second;
        else {
            const uint32_t n=g_placeholder_count.load(std::memory_order_relaxed);
            if(n>=kPlaceholderSlots)return nullptr;
            out=std::make_shared<const std::vector<uint8_t>>(bytes);
            g_placeholders.emplace(bytes,out);
            g_placeholder_ptrs[n].store(out.get(),std::memory_order_release);
            g_placeholder_count.store(n+1,std::memory_order_release);
        }
    }
    if(local.size()<kPlaceholderSlots)local.emplace_back(bytes,out);
    return out;
}
}
bool RenderSession::is_interned_placeholder(const void* payload) noexcept {
    if(!payload)return false;
    const uint32_t n=g_placeholder_count.load(std::memory_order_acquire);
    for(uint32_t i=0;i<n;++i)if(g_placeholder_ptrs[i].load(std::memory_order_acquire)==payload)return true;
    return false;
}
bool& RenderSession::intern_fast_hash_setting() {static bool on=false;return on;}
bool& RenderSession::indices_by_reference_setting() {static bool on=false;return on;}
bool& RenderSession::helpers_claim_join_setting() {static bool on=false;return on;}
bool& RenderSession::arena_overlap_setting() {static bool on=false;return on;}
bool& RenderSession::shared_fetch_block_setting() {static bool on=false;return on;}
uint32_t& RenderSession::intern_memo_slots_setting() {static uint32_t slots=1024;return slots;}
void (*&RenderSession::helper_thread_start_setting())() {static void (*start)()=nullptr;return start;}
namespace {
// native_lean_pipeline_ids: the same tables for pipeline signatures.
std::array<LeanBindingShard,16>& lean_pipeline_shards() {static auto* shards=new std::array<LeanBindingShard,16>();return *shards;}
std::atomic<uint32_t> g_lean_pipeline_generation{1};
void intern_lean_pipeline(DrawPacket& packet) {
    packet.lean_pipeline_id=0;
    if(!RenderSession::lean_pipeline_ids_setting())return;
    auto words=translated_pipeline_words(packet);
    words[0]&=~(3u<<1);words[5]=words[6]=words[7]=0;   // cull, depth bias and samples: the composer's to change
    thread_local std::string key;
    key.clear();
    const auto put=[&](const void* data,size_t bytes) {key.append(static_cast<const char*>(data),bytes);};
    const std::array<uint64_t,4> programs{packet.vertex_shader.spirv_digest,packet.pixel_shader.spirv_digest,uint64_t(packet.vertex_shader.spirv.size()),
                                          uint64_t(packet.pixel_shader.spirv.size())};
    put(programs.data(),sizeof(programs));
    const uint64_t bindings=packet.texture_bindings.size();
    put(&bindings,8);put(packet.texture_bindings.data(),packet.texture_bindings.size()*4);
    put(words.data(),sizeof(words));
    thread_local std::vector<InternMemo> memo=make_intern_memo();
    std::tie(packet.lean_pipeline_id,packet.lean_pipeline_generation)=intern_key(lean_pipeline_shards(),g_lean_pipeline_generation,key,memo);
}
}
uint64_t RenderSession::lean_intern_generations() noexcept {
    return uint64_t(g_lean_binding_generation.load(std::memory_order_acquire))<<32 | g_lean_pipeline_generation.load(std::memory_order_acquire);
}
void RenderSession::intern_lean_binding(DrawPacket& packet) {
    packet.lean_binding_id=0;
    packet.lean_pipeline_id=0;
    packet.lean_checked=false;
    if(lean_flags_setting() && packet.abi==DrawPacket::Abi::scene_translated_v1) {
        // native_lean_flags: plan_lean's content checks, in its order (its reasons 0, 2, 3, 4, 5; 1 depends on the session and stays there).
        packet.lean_decline=0xFF;packet.lean_cascades=0;packet.lean_textured=!packet.textures.empty();
        const auto decline=[&](uint8_t reason) {if(packet.lean_decline==0xFF)packet.lean_decline=reason;};
        if(lean_intern_placeholders_setting())
            for(auto& t:packet.textures)
                if(!t.shared_rgba && t.format!=TexturePacket::Format::d24fs8_bits && !t.rgba.empty() && t.rgba.size()<=kPlaceholderBytes)
                    if(auto interned=intern_placeholder(t.rgba))t.shared_rgba=std::move(interned);   // same bytes; rgba kept as well
        if(packet.native_depth_texture>=0)decline(0);
        if(vertex_bytes(packet)>Impl::kRingMemoryRange)decline(2);
        for(size_t i=0;i<packet.textures.size() && i<16;++i) {
            const auto& t=packet.textures[i];
            if(t.format==TexturePacket::Format::d24fs8_bits) {
                if(!Impl::cascade_texture(t) || i>=packet.texture_bindings.size())decline(3);
                else packet.lean_cascades|=uint16_t(1u<<i);
                continue;
            }
            if(!t.shared_rgba)decline(4);
        }
        if(packet.textures.size()>16)decline(6);
        const size_t largest=std::max({packet.system_constants.size()*4,packet.vertex_constants.size()*16,packet.pixel_constants.size()*16,
                                       packet.fetch_size()*4});
        if(largest>kTranslatedBlockRange)decline(5);
        uint64_t bytes=vertex_bytes(packet)+packet.indices_size()*4+packet.initial_color.size()+packet.initial_depth.size()*4;
        bytes+=(packet.vertex_constants.size()+packet.pixel_constants.size())*16;
        for(const auto* shader:{&packet.vertex_shader,&packet.pixel_shader})
            bytes+=(shader->spirv.size()+shader->source_words.size())*4+shader->specialization.size()*8;
        packet.lean_budget_bytes=bytes;
        packet.lean_checked=true;
    }
    if(packet.abi==DrawPacket::Abi::scene_translated_v1 && packet.native_depth_texture<0)intern_lean_pipeline(packet);
    if(!lean_binding_ids_setting() || packet.abi!=DrawPacket::Abi::scene_translated_v1 || packet.native_depth_texture>=0)return;
    thread_local std::string key;
    key.clear();
    const auto put=[&](const void* data,size_t bytes) {key.append(static_cast<const char*>(data),bytes);};
    const auto put64=[&](uint64_t value) {put(&value,8);};
    put64(packet.pixel_shader.spirv_digest);put64(packet.pixel_shader.spirv.size());
    put64(packet.texture_bindings.size());put(packet.texture_bindings.data(),packet.texture_bindings.size()*4);
    put64(packet.textures.size());
    for(const auto& t:packet.textures) {
        const auto sampler=memo_sampler_state(t);
        if(t.format==TexturePacket::Format::d24fs8_bits) {
            if(t.rgba.size()!=4)return;   // not the capture's cascade marker
            put64(0xCA5CADEull);put(sampler.data(),sizeof(sampler));
            continue;
        }
        if(!t.shared_rgba)return;   // an unshared image: no memo, no id
        put64(uint64_t(reinterpret_cast<uintptr_t>(t.shared_rgba.get())));
        const std::array<uint32_t,7> shape{t.width,t.height,t.row_bytes,uint32_t(t.format),uint32_t(t.dimension),t.guest_address,uint32_t(t.mips.size())};
        put(shape.data(),sizeof(shape));put(sampler.data(),sizeof(sampler));
        for(const auto& mip:t.mips) {const std::array<uint32_t,4> m{mip.width,mip.height,mip.row_bytes,mip.offset};put(m.data(),sizeof(m));}
    }
    thread_local std::vector<InternMemo> memo=make_intern_memo();
    std::tie(packet.lean_binding_id,packet.lean_binding_generation)=intern_key(lean_binding_shards(),g_lean_binding_generation,key,memo);
}
bool RenderSession::admits(const DrawPacket& packet,std::string* reason,bool first_draw) {
    try {
        validate_packet(packet,first_draw);
        admit_draw(packet);
        // The bind loop refuses an owned texture whose dimension the pixel stage does not declare (a cube texture at a 2D image, or the reverse) by
        // throwing mid-pass, which refused the whole frame and presented UI only - black gameplay with a live HUD with translated
        // pairs ("Owned texture does not match shader image dimension"). The same test here refuses that one packet instead.
        // The binding is the bind loop's own; cascades and resolve-backed textures (no owned bytes) are bound by other paths and not tested.
        {
            const bool translated=packet.abi==DrawPacket::Abi::scene_translated_v1;
            const auto* ground=ground_material_spec(packet);
            for(size_t index=0;index<packet.textures.size();++index) {
                const auto& t=packet.textures[index];
                if(t.bytes().empty() || (translated && t.format==TexturePacket::Format::d24fs8_bits) ||
                   (translated && index>=packet.texture_bindings.size()))
                    continue;
                const uint32_t binding=translated?packet.texture_bindings[index]:ground?ground_material_fetch(*ground,uint32_t(index))*2:uint32_t(index)*2;
                const bool cube=t.dimension==TexturePacket::Dimension::cube;
                const auto image=spirv_sampled_image(packet.pixel_shader.spirv,0,binding,packet.pixel_shader.spirv_digest);
                if((image && (image->cube!=cube || image->multisampled)) || (!image && cube))
                    throw Error(ErrorCode::unsupported,("Texture dimension differs from the shader's image: texture="+std::to_string(index)+
                        " binding="+std::to_string(binding)+" texture_cube="+std::to_string(cube)+" shader_cube="+
                        std::to_string(image?image->cube:false)).c_str());
            }
        }
        return true;
    } catch(const std::exception& error) {
        if(reason)*reason=error.what();
        return false;
    }
}
uint64_t RenderSession::completed_submissions() const {return impl_->completed;}
uint64_t RenderSession::target_generations() const {return impl_->target_generations;}
void RenderSession::begin_title_execution(std::span<DrawPacket> scene,std::span<DrawPacket> postfx,std::span<DrawPacket> ui) {
    if(impl_->failed)throw Error(ErrorCode::device_lost,"Native renderer session is terminal");
    impl_->execution.admit_title(scene,postfx,ui);
}
void RenderSession::derive_title_execution(DrawPacket& packet,ExecutionRole role) {impl_->execution.derive(packet,role);}
std::string RenderSession::completed_title_execution() const {
    if(impl_->failed)throw Error(ErrorCode::device_lost,"Native renderer session is terminal");
    return impl_->execution.manifest();
}
uint64_t RenderSession::presented_title_submission(uint64_t frame) const {
    if(impl_->failed)throw Error(ErrorCode::device_lost,"Native renderer session is terminal");
    return impl_->execution.presented_submission(frame);
}
bool RenderSession::exposure_priming_required() const {return impl_->exposure_priming;}
uint64_t RenderSession::primed_title_submission(uint64_t frame) const {
    if(impl_->failed || !impl_->exposure_priming || impl_->frame!=frame ||
       !impl_->title_graph.matches(impl_->frame,impl_->first_draw,impl_->last_draw,
                                   impl_->completed,impl_->width,impl_->height))
        throw Error(ErrorCode::invalid_input,"Native priming requires the completed title graph");
    return impl_->completed;
}
void RenderSession::complete_title_graph(uint64_t frame,uint64_t first_scene,
                                        uint64_t last_ui,uint64_t gamma_order) {
    const TitleGraphCompletion graph{frame,first_scene,last_ui,gamma_order,impl_->completed};
    if(impl_->failed || impl_->completed<=impl_->retired_submissions ||
       !graph.matches(impl_->frame,impl_->first_draw,impl_->last_draw,
                      impl_->completed,impl_->width,impl_->height))
        throw Error(ErrorCode::invalid_input,"Native title graph completion does not match GPU target");
    impl_->execution.seal(frame,first_scene,last_ui,gamma_order,impl_->completed);
    impl_->title_graph=graph;
}
void RenderSession::complete_postfx_graph(uint64_t frame,uint64_t first_scene,uint64_t last_postfx) {
    const TitleGraphCompletion graph{frame,first_scene,last_postfx,last_postfx,impl_->completed,true};
    if(impl_->failed || impl_->completed<=impl_->retired_submissions ||
       !graph.matches(impl_->frame,impl_->first_draw,impl_->last_draw,
                      impl_->completed,impl_->width,impl_->height))
        throw Error(ErrorCode::invalid_input,"Native postfx graph completion does not match GPU target");
    impl_->execution.seal_postfx(frame,first_scene,last_postfx,impl_->completed);
    impl_->title_graph=graph;
}
void RenderSession::retire_frame() {
    // With native_pass_overlap the last frame may still be running (its tail pass and its present): what retirement releases below is held
    // by the newest in-flight entry instead of waited for, so the next frame's recording overlaps the last frame's GPU work.
    if(!impl_->pass_overlap) impl_->retire_in_flight();
    else impl_->reap_in_flight();
    if(impl_->failed || !impl_->completed || impl_->selected_postfx_source || impl_->selected_postfx_second_source ||
       impl_->selected_postfx_load_source || !impl_->selected_postfx_copies.empty())
        throw Error(ErrorCode::invalid_input,"Native frame retirement requires an idle completed session");
    if(impl_->exposure_candidate) {
        const auto found=impl_->retained_postfx.find(impl_->exposure_candidate->key);
        if(found==impl_->retained_postfx.end())
            throw Error(ErrorCode::invalid_input,"Completed exposure history target missing");
        impl_->execution.retire(found->second.attachment);
        impl_->hold(std::move(impl_->exposure_history));   // the history it replaces may be read by a pass in flight
        impl_->exposure_history=Impl::ExposureHistory{std::move(found->second),*impl_->exposure_candidate};
    } else {
        impl_->execution.retire();impl_->hold(std::move(impl_->exposure_history));impl_->exposure_history.reset();
    }
    impl_->exposure_candidate.reset();impl_->exposure_priming=false;
    // Held, not destroyed: with native_pass_overlap the last frame's passes and present may still be using them (hold destroys them now
    // when nothing is in flight, as before).
    // The frame's targets go back to the shape pool (Impl::target_pool) for the next frame's passes.
    using Kind=Impl::TargetKind;
    if(impl_->pool_retained_targets)
        for(auto& [key,retained]:impl_->retained_postfx) {
            if(!retained.texture)continue;
            const auto& desc=checked<VulkanTexture>(retained.texture)->desc;
            if(desc.multisampling.sampleCount>1 || desc.width!=retained.width || desc.height!=retained.height)continue;
            if(desc.format==RenderFormat::R32_FLOAT)impl_->give_target(Kind::resolved_depth,retained.width,retained.height,1,retained.texture);
            else if(desc.format==RenderFormat::R8G8B8A8_UNORM)impl_->give_target(Kind::resolved_color,retained.width,retained.height,1,retained.texture);
        }
    impl_->hold(std::move(impl_->retained_postfx));impl_->retained_postfx.clear();
    for(size_t i=0;i<impl_->shadow_depth.size();++i) {
        auto& shadow=impl_->shadow_depth[i];
        if(shadow.serial && i<impl_->cascade_slots.size()) {
            // native_persistent_cascades: back to the cascade's slot, views and serials with them (a set or memo naming them stays valid).
            auto& slot=impl_->cascade_slots[i];
            impl_->keep_alive(slot.texture);impl_->keep_alive(slot.resolved);   // none normally: the slot was taken this frame
            impl_->hold(std::move(slot.array_view));impl_->hold(std::move(slot.resolved_array_view));
            slot.texture=std::move(shadow.texture);slot.resolved=std::move(shadow.resolved);
            slot.array_view=std::move(shadow.array_view);slot.resolved_array_view=std::move(shadow.resolved_array_view);
            slot.width=shadow.width;slot.height=shadow.height;slot.samples=shadow.samples;
            slot.serial=shadow.serial;slot.resolved_serial=shadow.resolved?shadow.resolved_serial:0;
            continue;
        }
        impl_->hold(std::move(shadow.array_view));impl_->hold(std::move(shadow.resolved_array_view));   // possibly bound by a pass in flight
        impl_->give_target(Kind::depth,shadow.width,shadow.height,shadow.samples,shadow.texture);
        impl_->give_target(Kind::resolved_depth,shadow.width,shadow.height,1,shadow.resolved);
    }
    impl_->shadow_depth.clear();
    // A shadow pass whose depth never reached shadow_depth (the frame ended on it) leaves its slot's views here: held, and its serials dropped.
    impl_->hold(std::move(impl_->taken_cascade.array_view));impl_->hold(std::move(impl_->taken_cascade.resolved_array_view));
    impl_->taken_cascade=Impl::CascadeSlot{};
    // native_depth_history: this frame's snapshot is kept for the next frame's early depth samplers; the one it replaces goes back to the pool
    // as before (held, as the view below: a pass in flight may still sample it). With no new snapshot the kept one stays: retire_frame runs
    // more than once a frame (the frame's start and the chain's), and the second call released the snapshot the first had just kept.
    if(RenderSession::depth_history_setting()) {
        static std::atomic<uint32_t> retire_logged{0};
        const uint32_t retires=retire_logged.fetch_add(1,std::memory_order_relaxed);
        if(retires<4u || retires%1200u==0u)
            std::fprintf(stderr,"native depth history: retire_frame: snapshot %s (frame %llu, texture %d), kept %s (frame %llu)\n",
                         impl_->fog_depth?"present":"absent",impl_->fog_depth?(unsigned long long)impl_->fog_depth->frame:0ull,
                         impl_->fog_depth && impl_->fog_depth->target.texture?1:0,impl_->previous_fog_depth?"present":"absent",
                         impl_->previous_fog_depth?(unsigned long long)impl_->previous_fog_depth->frame:0ull);
    }
    if(impl_->previous_fog_depth && (!RenderSession::depth_history_setting() || (impl_->fog_depth && impl_->fog_depth->target.texture))) {
        impl_->give_target(Kind::resolved_depth,impl_->previous_fog_depth->target.width,impl_->previous_fog_depth->target.height,1,
                           impl_->previous_fog_depth->target.texture);
        impl_->hold(std::move(impl_->previous_fog_depth->array_view));
        impl_->previous_fog_depth.reset();
    }
    if(impl_->fog_depth && RenderSession::depth_history_setting() && impl_->fog_depth->target.texture) {
        impl_->previous_fog_depth=std::move(impl_->fog_depth);
    } else if(impl_->fog_depth) {
        impl_->give_target(Kind::resolved_depth,impl_->fog_depth->target.width,impl_->fog_depth->target.height,1,impl_->fog_depth->target.texture);
        impl_->hold(std::move(impl_->fog_depth->array_view));   // a view of that image, possibly bound by a pass in flight
    }
    impl_->fog_depth.reset();
    impl_->give_target(Kind::color,impl_->width,impl_->height,impl_->samples,impl_->color);
    impl_->give_target(Kind::depth,impl_->width,impl_->height,impl_->samples,impl_->depth);
    impl_->give_target(Kind::resolved_color,impl_->width,impl_->height,1,impl_->resolved);
    impl_->give_target(Kind::resolved_depth,impl_->width,impl_->height,1,impl_->resolved_depth);
    impl_->keep_alive(impl_->postfx_source);
    impl_->color_id=impl_->depth_id=impl_->resolved_id=impl_->resolved_depth_id=impl_->postfx_source_id=0;
    impl_->width=impl_->height=0;impl_->samples=1;impl_->frame=impl_->first_draw=impl_->last_draw=0;
    impl_->current_is_shadow=false;impl_->suppress_preceding_clear=false;
    impl_->title_graph={};impl_->attachment_target.reset();
    impl_->retired_submissions=impl_->completed;
}
bool RenderSession::failed() const {return impl_->failed;}
void RenderSession::recover() {
    if(!impl_->failed)return;
    // Nothing of the failed pass may still be running when its objects go: an exception after the submit leaves the GPU with them.
    vkDeviceWaitIdle(checked<VulkanDevice>(impl_->device)->vk);
    impl_->spare_fence.reset();
    impl_->in_flight.clear();impl_->spare_fences.clear();   // idle now; their fences' state is unknown after a failure, so they go too
    impl_->ring.released=impl_->ring.written;   // idle: nothing reads the translated ring, including the failed pass's span
    impl_->target_pool.clear();   // a failed pass's recorded barriers may have moved a pooled target's tracked layout without running
    impl_->open_recording.reset();impl_->recording_held=false;   // native_chain_one_recording: never submitted after a failure
    impl_->failed=false;
    impl_->execution=ExecutionLedger{};
    impl_->execution.keep_draw_tables(impl_->pass_scratch_reuse);   // a new ledger starts without the session's setting
    impl_->exposure_candidate.reset();impl_->exposure_priming=false;impl_->exposure_history.reset();
    impl_->selected_postfx_source=nullptr;impl_->selected_postfx_second_source=nullptr;impl_->selected_postfx_load_source=nullptr;
    impl_->selected_postfx_copies.clear();
    impl_->retained_postfx.clear();impl_->shadow_depth.clear();impl_->fog_depth.reset();impl_->previous_fog_depth.reset();impl_->fog_depth_aside.reset();
    impl_->taken_cascade=Impl::CascadeSlot{};
    for(auto& slot:impl_->cascade_slots)slot=Impl::CascadeSlot{};   // recovered: the cascades are made again, with new serials
    impl_->msaa.reset();
    // A resident texture the failed pass created may never have been uploaded (its copy was recorded in a command buffer that did not run). Only
    // those go: an entry's last_use is the pass that created it or last bound it, so the failed pass's are the ones used in the last two passes.
    // Every pass before it completed (the wait above), so their uploads ran. Clearing all of them made every recovery re-create and re-upload the
    // whole working set, and the centre's views recover continually.
    uint64_t recent=impl_->pass_serial>2?impl_->pass_serial-2:0;
    // native_chain_one_recording: an abandoned shared recording held every step since it was begun, none of which ran.
    if(impl_->unsubmitted_from!=UINT64_MAX) {recent=std::min(recent,impl_->unsubmitted_from);impl_->unsubmitted_from=UINT64_MAX;}
    for(auto* resident:{&impl_->resident_textures,&impl_->resident_array_textures})
        for(auto it=resident->begin();it!=resident->end();)
            if(it->second.last_use>=recent) {impl_->retire_resident(it->second);impl_->resident_bytes-=it->second.bytes;it=resident->erase(it);} else ++it;
    for(auto it=impl_->payload_textures.begin();it!=impl_->payload_textures.end();)
        if(it->second.last_use>=recent) {impl_->payload_bytes-=it->second.bytes;it=impl_->payload_textures.erase(it);} else ++it;
    impl_->color.reset();impl_->depth.reset();impl_->resolved.reset();impl_->resolved_depth.reset();impl_->postfx_source.reset();
    impl_->color_id=impl_->depth_id=impl_->resolved_id=impl_->resolved_depth_id=impl_->postfx_source_id=0;
    impl_->width=impl_->height=0;impl_->samples=1;impl_->frame=impl_->first_draw=impl_->last_draw=0;
    impl_->current_is_shadow=false;impl_->suppress_preceding_clear=false;impl_->stencil_initialized=false;
    impl_->title_graph={};impl_->attachment_target.reset();
    impl_->completed=0;impl_->retired_submissions=0;
}
Image plume_render_pass(std::span<const DrawPacket> packets) {
    validate_pass(packets);
    for(const auto& draw:packets) admit_draw(draw);
    RenderSession session;
    return session.render_pass(packets);
}
Image RenderSession::render_pass(PacketRefs packets, bool continue_attachments) {
    const bool shadow=!packets.empty() && is_shadow_depth_packet(packets.front());
    return render_pass_impl(packets,continue_attachments,false,!shadow);
}
Image RenderSession::render_pass_gpu_only(PacketRefs packets, bool continue_attachments) {
    // The window presents the resolved target, so a GPU-only frame still resolves its multisample colour (no CPU readback). The
    // resolve only ran for readback and postfx passes before, so a window fed by GPU-only frames kept showing the last readback frame.
    return render_pass_impl(packets,continue_attachments,false,false,true);
}
Image RenderSession::render_shadow_pass_with_depth_readback(PacketRefs packets) {
    if(packets.empty() || packets.front().samples!=1 || !is_shadow_depth_packet(packets.front()))
        throw Error(ErrorCode::invalid_input,"Shadow depth readback requires a single-sample shadow pass");
    return render_pass_impl(packets,false,false,true);
}
Image RenderSession::render_pass_for_fog(PacketRefs packets,uint64_t fog_order,
                                         uint64_t resolve_order,bool readback) {
    const uint64_t key=resolve_order?resolve_order:fog_order;
    if(packets.empty() || packets.back().draw_id>=key || impl_->fog_depth ||
       (resolve_order && (resolve_order>=4096 || resolve_order+1!=fog_order)))
        throw Error(ErrorCode::invalid_input,"Native fog prefix identity/order");
    auto image=render_pass_impl(packets,false,false,readback,true,DepthResolveMode::fog_sample_one_d24);
    impl_->fog_depth.emplace(Impl::FogDepth{{std::move(impl_->resolved_depth),impl_->width,impl_->height,impl_->resolved_depth_id},impl_->frame,key,false});
    impl_->resolved_depth=impl_->take_target(Impl::TargetKind::resolved_depth,impl_->width,impl_->height,1);
    if(!impl_->resolved_depth)
        impl_->resolved_depth=impl_->create_target(*impl_->device,RenderTextureDesc::Texture2D(impl_->width,impl_->height,1,RenderFormat::R32_FLOAT,RenderTextureFlag::RENDER_TARGET));
    impl_->resolved_depth_id=impl_->track(impl_->resolved_depth,impl_->width,impl_->height,1,"resolved_depth_after_fog");
    return image;
}
void RenderSession::set_fog_depth_aside() {
    if(impl_->fog_depth_aside) throw Error(ErrorCode::invalid_input,"Native fog depth already set aside");
    impl_->fog_depth_aside=std::move(impl_->fog_depth);
    impl_->fog_depth.reset();
}
void RenderSession::release_fog_depth() {
    if(impl_->fog_depth) {
        if(impl_->fog_depth->target.texture)
            impl_->give_target(Impl::TargetKind::resolved_depth,impl_->fog_depth->target.width,impl_->fog_depth->target.height,1,
                               impl_->fog_depth->target.texture);
        impl_->hold(std::move(impl_->fog_depth->array_view));   // a view of that image, possibly bound by the pass in flight
        impl_->fog_depth.reset();
    }
    impl_->fog_depth=std::move(impl_->fog_depth_aside);   // the frame's own snapshot (if any) back where it was
    impl_->fog_depth_aside.reset();
}
Image RenderSession::render_pass_for_postfx(PacketRefs packets,uint64_t retained_key,bool readback,bool continue_attachments) {
    impl_->settle_in_flight();
    const auto depth_mode=continue_attachments && impl_->fog_depth.has_value()
        ?DepthResolveMode::sample_zero_d24:DepthResolveMode::minimum;
    auto image=render_pass_impl(packets,continue_attachments,false,readback,true,depth_mode);
    retain_resolved_target(retained_key);
    retain_resolved_depth(retained_key+1);
    return image;
}
Image RenderSession::render_postfx_stage(const DrawPacket& packet, bool link_previous, bool final_readback,
                                         bool continue_target) {
    impl_->retire_in_flight();
    if(packet.abi!=DrawPacket::Abi::postfx_downsample_v1)
        throw Error(ErrorCode::invalid_input,"Linked stage is not postfx");
    if(link_previous && continue_target)
        throw Error(ErrorCode::invalid_input,"Postfx stage cannot sample and write the same target");
    return render_pass_impl(std::span(&packet,1),continue_target,link_previous,final_readback);
}
bool RenderSession::resolve_region(std::uint32_t guest_address, std::uint32_t width, std::uint32_t height, std::array<std::int32_t, 4> source_rect,
                                   std::uint64_t pass_key, bool scale) {
    impl_->settle_in_flight();
    // A native resolve: the title copies a region of a render target into a texture named by a guest address. The pass was rendered natively and retained under
    // pass_key, so this blits its region into the native texture registered for that address, in frame order (the caller resolves before the pass that samples
    // it). A packet whose texture carries the address then samples this texture; see the resolve_targets branch in the descriptor loop.
    // Every way out of here is a resolve that did not land, and a composite that samples the address afterwards shows whatever the target held before (or
    // nothing, on its first use). They used to return false silently, so a permanently black inset had no line to read. Bounded per reason.
    const auto give_up=[&](const char* why) {
        static std::mutex mutex;
        static std::map<std::string,std::uint32_t> counts;
        std::lock_guard lock(mutex);
        const std::uint32_t n=++counts[why];
        if(n==1u||(n%1024u)==0u)
            std::fprintf(stderr,"native resolve refused: %s (guest=%08X %ux%u pass=%llu)\n",why,guest_address,width,height,
                         (unsigned long long)pass_key);
        return false;
    };
    const auto retained = impl_->retained_postfx.find(pass_key);
    if (retained == impl_->retained_postfx.end() || !retained->second.texture) return give_up("the pass it resolves from was not retained");
    if (width == 0u || height == 0u) return give_up("zero-sized destination");
    auto& target = impl_->resolve_target_for(guest_address, width, height);
    auto* source = dynamic_cast<VulkanTexture*>(retained->second.texture.get());
    auto* destination = dynamic_cast<VulkanTexture*>(target.texture.get());
    if (source == nullptr || destination == nullptr) return give_up("source or destination texture is not a Vulkan texture");
    auto* queue = dynamic_cast<VulkanCommandQueue*>(impl_->queue.get());
    if (queue == nullptr) return give_up("no command queue");
    // native_chain_one_recording: in a batch the resolve is one more step of the shared recording.
    const bool shared = impl_->shares_recording();
    auto commands = shared ? impl_->take_open_recording() : impl_->take_command_list();
    struct SharedRecordingGuard {
        Impl* impl;
        bool armed;
        ~SharedRecordingGuard() { if (armed) impl->abandon_open_recording(); }
    } shared_guard{impl_.get(), shared};
    auto* c = checked<VulkanCommandList>(commands);
    // With frames in flight the resolve is not waited for: it is one more in-flight entry (its fence and command list), and queue order plus
    // its closing barrier order it before the passes that sample it. Waiting here cost the ordered postfx chain ~25 GPU round trips a frame.
    const bool overlap = impl_->pass_overlap;
    std::unique_ptr<RenderCommandFence> fence;
    if (overlap && !impl_->spare_fences.empty()) {
        fence = std::move(impl_->spare_fences.back());
        impl_->spare_fences.pop_back();
    } else if (!overlap) {
        fence = std::move(impl_->spare_fence);
    }
    if (!fence) fence = impl_->device->createCommandFence();
    auto* f = dynamic_cast<VulkanCommandFence*>(fence.get());
    if (f == nullptr) return give_up("no command fence");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (!shared) check(vkBeginCommandBuffer(c->vk, &begin), ErrorCode::recording, "Native resolve begin");
    commands->barriers(RenderBarrierStage::COPY, RenderTextureBarrier(retained->second.texture.get(), RenderTextureLayout::COPY_SOURCE));
    commands->barriers(RenderBarrierStage::COPY, RenderTextureBarrier(target.texture.get(), RenderTextureLayout::COPY_DEST));
    // The region the title resolved: its source rectangle, in the pass's own pixels; a negative or empty rectangle is the whole target.
    std::int32_t x0 = source_rect[0], y0 = source_rect[1], x1 = source_rect[2], y1 = source_rect[3];
    if (x0 < 0 || y0 < 0 || x1 <= x0 || y1 <= y0) {
        x0 = 0;
        y0 = 0;
        x1 = std::int32_t(retained->second.width);
        y1 = std::int32_t(retained->second.height);
    }
    x1 = std::min<std::int32_t>(x1, std::int32_t(retained->second.width));
    y1 = std::min<std::int32_t>(y1, std::int32_t(retained->second.height));
    const std::int32_t region_w = scale ? x1 - x0 : std::min<std::int32_t>(x1 - x0, std::int32_t(width));
    const std::int32_t region_h = scale ? y1 - y0 : std::min<std::int32_t>(y1 - y0, std::int32_t(height));
    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.dstSubresource = blit.srcSubresource;
    blit.srcOffsets[0] = {x0, y0, 0};
    blit.srcOffsets[1] = {x0 + region_w, y0 + region_h, 1};
    blit.dstOffsets[0] = {0, 0, 0};
    blit.dstOffsets[1] = scale ? VkOffset3D{std::int32_t(width), std::int32_t(height), 1} : VkOffset3D{region_w, region_h, 1};
    vkCmdBlitImage(c->vk, source->vk, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, destination->vk, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                   scale ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
    commands->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(target.texture.get(), RenderTextureLayout::SHADER_READ));
    if (shared) {
        impl_->give_open_recording(std::move(commands));
        shared_guard.armed = false;
        impl_->spare_fences.push_back(std::move(fence));
        return true;
    }
    check(vkEndCommandBuffer(c->vk), ErrorCode::recording, "Native resolve end");
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &c->vk;
    auto* device = dynamic_cast<VulkanDevice*>(impl_->device.get());
    if (device == nullptr) return false;
    if (overlap && impl_->batching) {   // in the batch: submitted with it, its list back to the spares once the batch completes
        impl_->close_open_recording();   // after the shared recording's steps (native_chain_one_recording)
        impl_->batch_buffers.push_back(c->vk);
        impl_->label_batch("resolve "+std::to_string(width)+"x"+std::to_string(height));
        impl_->batch.keep.push_back(impl_->command_list_return(std::move(commands)));
        impl_->spare_fences.push_back(std::move(fence));
        return true;
    }
    if (impl_->batching) impl_->flush_batch();
    {
        std::lock_guard lock(*queue->queue->mutex);
        check(vkQueueSubmit(queue->queue->vk, 1, &submit, f->vk), ErrorCode::submit, "Native resolve submit");
    }
    if (overlap) {
        Impl::InFlight entry;
        entry.fence = std::move(fence);
        entry.keep.push_back(impl_->command_list_return(std::move(commands)));
        impl_->in_flight.push_back(std::move(entry));
        return true;
    }
    check(vkWaitForFences(device->vk, 1, &f->vk, VK_TRUE, 5'000'000'000ULL), ErrorCode::submit, "Native resolve fence");
    check(vkResetFences(device->vk, 1, &f->vk), ErrorCode::submit, "Native resolve fence reset");
    impl_->spare_fence = std::move(fence);
    impl_->give_back_command_list(std::move(commands));
    return true;
}

void RenderSession::queue_resolve(std::uint32_t guest_address,std::uint32_t width,std::uint32_t height,std::array<std::int32_t,4> source_rect,bool scale) {
    if(width==0u || height==0u)return;
    impl_->queued_resolves.push_back({guest_address,width,height,source_rect,scale});
}
void RenderSession::drop_queued_resolves() {impl_->queued_resolves.clear();}
void RenderSession::begin_submit_batch() {impl_->batching=true;}
void RenderSession::end_submit_batch() {impl_->flush_batch();impl_->batching=false;}
bool RenderSession::has_resolve_target(std::uint32_t guest_address) const {
    const auto found = impl_->resolve_targets.find(guest_address & 0x1FFFFFFFu);
    if (found == impl_->resolve_targets.end() || !found->second.texture) return false;
    // Only a resolve written within the last few passes counts. A target that was written once and then stopped being written kept compositing its last (or
    // never-written) content: the inset went black and stayed black while the title had long stopped resolving into it. With this window the
    // presenter drops such a composite and the inset comes back with the next valid resolve instead of freezing on a dead one.
    constexpr std::uint64_t kFreshPasses = 4u;
    if (impl_->pass_serial > found->second.pass_written && impl_->pass_serial - found->second.pass_written > kFreshPasses) {
        ++found->second.stale_drops;
        return false;
    }
    return true;
}

Image RenderSession::read_shadow_cascade(std::size_t index) {
    impl_->retire_in_flight();
    if (index >= impl_->shadow_depth.size()) return {};
    auto& shadow = impl_->shadow_depth[index];
    RenderTexture* source = shadow.samples == 2 && shadow.resolved ? shadow.resolved.get() : shadow.texture.get();
    auto* texture = dynamic_cast<VulkanTexture*>(source);
    auto* device = dynamic_cast<VulkanDevice*>(impl_->device.get());
    if (texture == nullptr || device == nullptr || (shadow.samples == 2 && !shadow.resolved)) return {};
    const std::uint32_t width = shadow.width, height = shadow.height;
    const std::uint64_t bytes = std::uint64_t(width) * height * 4u;   // the depth aspect of D24S8 and D32F_S8 copies out as 4 bytes a texel
    auto readback = device->createBuffer(RenderBufferDesc::ReadbackBuffer(bytes));
    if (!readback) return {};
    auto* rb = checked<VulkanBuffer>(readback);
    auto commands = impl_->queue->createCommandList();
    auto* c = checked<VulkanCommandList>(commands);
    std::unique_ptr<RenderCommandFence> fence = std::move(impl_->spare_fence);
    if (!fence) fence = impl_->device->createCommandFence();
    auto* f = dynamic_cast<VulkanCommandFence*>(fence.get());
    if (f == nullptr) return {};
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(c->vk, &begin), ErrorCode::recording, "Cascade readback begin");
    commands->barriers(RenderBarrierStage::COPY, RenderTextureBarrier(source, RenderTextureLayout::COPY_SOURCE));
    VkBufferImageCopy copy{};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent = {width, height, 1};
    vkCmdCopyImageToBuffer(c->vk, texture->vk, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb->vk, 1, &copy);
    commands->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(source, RenderTextureLayout::SHADER_READ));
    check(vkEndCommandBuffer(c->vk), ErrorCode::recording, "Cascade readback end");
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &c->vk;
    auto* queue = dynamic_cast<VulkanCommandQueue*>(impl_->queue.get());
    if (queue == nullptr) return {};
    {
        if(impl_->batching)impl_->flush_batch();   // queue order: the batch's passes come first
        std::lock_guard lock(*queue->queue->mutex);
        check(vkQueueSubmit(queue->queue->vk, 1, &submit, f->vk), ErrorCode::submit, "Cascade readback submit");
    }
    check(vkWaitForFences(device->vk, 1, &f->vk, VK_TRUE, 5'000'000'000ULL), ErrorCode::submit, "Cascade readback fence");
    check(vkResetFences(device->vk, 1, &f->vk), ErrorCode::submit, "Cascade readback fence reset");
    impl_->spare_fence = std::move(fence);
    std::vector<std::uint32_t> raw(std::size_t(width) * height);
    void* mapped = nullptr;
    check(vmaMapMemory(device->allocator, rb->allocation, &mapped), ErrorCode::readback, "Cascade readback map");
    const auto invalidate = vmaInvalidateAllocation(device->allocator, rb->allocation, 0, VK_WHOLE_SIZE);
    if (invalidate == VK_SUCCESS) std::memcpy(raw.data(), mapped, bytes);
    vmaUnmapMemory(device->allocator, rb->allocation);
    check(invalidate, ErrorCode::readback, "Cascade readback invalidate");
    const bool unorm = depth_unorm24().load(std::memory_order_relaxed);
    std::vector<float> depth(raw.size());
    float lo = 1e30f, hi = -1e30f;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        depth[i] = unorm ? float(raw[i] & 0x00FFFFFFu) / 16777215.f : std::bit_cast<float>(raw[i]);
        if (depth[i] < 0.9999999f) { lo = std::min(lo, depth[i]); hi = std::max(hi, depth[i]); }   // the clear value is left out of the range
    }
    Image image{width, height, std::vector<std::uint8_t>(bytes)};
    const float span = hi > lo ? hi - lo : 1.f;
    for (std::size_t i = 0; i < depth.size(); ++i) {
        const std::uint8_t v = depth[i] >= 0.9999999f ? 0u : std::uint8_t(255.f - std::clamp((depth[i] - lo) / span, 0.f, 1.f) * 223.f);
        image.rgba[i * 4] = image.rgba[i * 4 + 1] = image.rgba[i * 4 + 2] = v;
        image.rgba[i * 4 + 3] = 255;
    }
    image.depth = std::move(depth);
    return image;
}

void RenderSession::check_clothing_binds(const std::string& dir) {
    std::vector<ClothingBindRecord> records;
    std::unordered_map<VkDescriptorSet,std::map<uint32_t,uint64_t>> contents;
    {
        std::lock_guard lock(g_clothing_bind_mutex);
        records.swap(g_clothing_bind_records);
        for(const auto& r:records)
            if(const auto found=g_clothing_set_contents.find(r.set);found!=g_clothing_set_contents.end())contents[r.set]=found->second;
    }
    if(records.empty())return;
    impl_->retire_in_flight();   // every pass that read these bytes and images has completed
    auto* device=dynamic_cast<VulkanDevice*>(impl_->device.get());
    if(device==nullptr)return;
    // A block's bytes where the GPU read them, against the packet's: "ok", or the first differing byte and how many differ.
    const auto compare=[](const uint8_t* gpu,const std::vector<uint8_t>& cpu) {
        size_t first=SIZE_MAX,count=0;
        for(size_t i=0;i<cpu.size();++i)if(gpu[i]!=cpu[i]){if(first==SIZE_MAX)first=i;++count;}
        if(first==SIZE_MAX)return std::string("ok");
        char text[64];std::snprintf(text,sizeof text,"DIFF@%zu(%zu)",first,count);return std::string(text);
    };
    // Whether an image is still one the session owns (an evicted entry's image is gone: never read).
    const auto alive=[&](const RenderTexture* texture) {
        for(const auto* map:{&impl_->resident_textures,&impl_->resident_array_textures})
            for(const auto& [key,entry]:*map)if(entry.texture.get()==texture)return true;
        for(const auto& [key,entry]:impl_->payload_textures)if(entry.texture.get()==texture)return true;
        return false;
    };
    std::map<const RenderTexture*,std::string> image_results;   // each image read once
    for(const auto& r:records) {
        std::string blocks="nocheck";
        if(r.offsets_known && r.blocks_in_ring && impl_->ring.mapped) {
            const uint8_t* ring=impl_->ring.mapped;
            blocks="sys="+compare(ring+r.offsets[0],r.system)+" vc="+compare(ring+r.offsets[1],r.vconst)+" pc="+compare(ring+r.offsets[2],r.pconst)+
                   " fetch="+compare(ring+r.offsets[4],r.fetch);
            const uint8_t* memory=r.memory_resident?impl_->resident_memory.mapped:ring;
            if(memory)blocks+=" mem="+compare(memory+r.offsets[6],r.vbytes);
            if(blocks.find("DIFF")!=std::string::npos && !dir.empty()) {
                const std::string base=dir+"/clothing-p"+std::to_string(r.present)+"-d"+std::to_string(r.draw);
                std::ofstream(base+"-mem-gpu.bin",std::ios::binary).write(reinterpret_cast<const char*>(memory+r.offsets[6]),std::streamsize(r.vbytes.size()));
                std::ofstream(base+"-mem-cpu.bin",std::ios::binary).write(reinterpret_cast<const char*>(r.vbytes.data()),std::streamsize(r.vbytes.size()));
                std::ofstream(base+"-pc-gpu.bin",std::ios::binary).write(reinterpret_cast<const char*>(ring+r.offsets[2]),std::streamsize(r.pconst.size()));
                std::ofstream(base+"-pc-cpu.bin",std::ios::binary).write(reinterpret_cast<const char*>(r.pconst.data()),std::streamsize(r.pconst.size()));
            }
        }
        std::string set_state="set=same";
        if(const auto now=contents.find(r.set);now==contents.end() || now->second!=r.set_seen)set_state="set=REWRITTEN";
        std::string images;
        for(const auto& t:r.textures) {
            if(t.cascade>=0 || !t.texture || !t.payload) {images+=" b"+std::to_string(t.binding)+"=skip";continue;}
            auto found=image_results.find(t.texture);
            if(found==image_results.end()) {
                std::string result;
                const bool compressed=t.format==uint32_t(TexturePacket::Format::bc1_rgba) || t.format==uint32_t(TexturePacket::Format::bc3_rgba) ||
                                      t.format==uint32_t(TexturePacket::Format::bc5_unorm);
                const uint32_t block_bytes=t.format==uint32_t(TexturePacket::Format::bc1_rgba)?8u:compressed?16u:4u;
                if(!alive(t.texture))result="gone";
                else if(t.layers!=1)result="layers";
                else try {
                    // Every level, tightly packed, in one copy.
                    struct Level {uint32_t width,height,row,rows;uint64_t payload_offset,payload_row,at;};
                    std::vector<Level> levels;
                    uint64_t total=0;
                    for(size_t level=0;level<=t.mips.size();++level) {
                        Level l{};
                        l.width=level?t.mips[level-1].width:t.width;l.height=level?t.mips[level-1].height:t.height;
                        l.payload_row=level?t.mips[level-1].row_bytes:t.row_bytes;l.payload_offset=level?t.mips[level-1].offset:0;
                        l.row=compressed?((l.width+3)/4)*block_bytes:l.width*block_bytes;l.rows=compressed?(l.height+3)/4:l.height;
                        l.at=total;total+=uint64_t(l.row)*l.rows;total=(total+15)&~uint64_t(15);
                        levels.push_back(l);
                    }
                    auto readback=device->createBuffer(RenderBufferDesc::ReadbackBuffer(total));
                    auto* rb=checked<VulkanBuffer>(readback);
                    auto commands=impl_->queue->createCommandList();
                    auto* c=checked<VulkanCommandList>(commands);
                    std::unique_ptr<RenderCommandFence> fence=std::move(impl_->spare_fence);
                    if(!fence)fence=impl_->device->createCommandFence();
                    auto* f=dynamic_cast<VulkanCommandFence*>(fence.get());
                    auto* source=static_cast<const VulkanTexture*>(t.texture);
                    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
                    begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                    check(vkBeginCommandBuffer(c->vk,&begin),ErrorCode::recording,"Clothing image readback begin");
                    // The resident images sit in SHADER_READ_ONLY between passes (the upload's last barrier); back there after the copy.
                    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                    barrier.srcAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
                    barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;barrier.image=source->vk;
                    barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,uint32_t(levels.size()),0,1};
                    barrier.oldLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                    vkCmdPipelineBarrier(c->vk,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
                    std::vector<VkBufferImageCopy> regions;
                    for(size_t level=0;level<levels.size();++level) {
                        VkBufferImageCopy copy{};
                        copy.bufferOffset=levels[level].at;
                        copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,uint32_t(level),0,1};
                        copy.imageExtent={levels[level].width,levels[level].height,1};
                        regions.push_back(copy);
                    }
                    vkCmdCopyImageToBuffer(c->vk,source->vk,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,rb->vk,uint32_t(regions.size()),regions.data());
                    barrier.srcAccessMask=VK_ACCESS_TRANSFER_READ_BIT;barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
                    barrier.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;barrier.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                    vkCmdPipelineBarrier(c->vk,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,nullptr,0,nullptr,1,&barrier);
                    check(vkEndCommandBuffer(c->vk),ErrorCode::recording,"Clothing image readback end");
                    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
                    submit.commandBufferCount=1;submit.pCommandBuffers=&c->vk;
                    auto* queue=dynamic_cast<VulkanCommandQueue*>(impl_->queue.get());
                    {
                        if(impl_->batching)impl_->flush_batch();
                        std::lock_guard lock(*queue->queue->mutex);
                        check(vkQueueSubmit(queue->queue->vk,1,&submit,f->vk),ErrorCode::submit,"Clothing image readback submit");
                    }
                    check(vkWaitForFences(device->vk,1,&f->vk,VK_TRUE,5'000'000'000ULL),ErrorCode::submit,"Clothing image readback fence");
                    check(vkResetFences(device->vk,1,&f->vk),ErrorCode::submit,"Clothing image readback fence reset");
                    impl_->spare_fence=std::move(fence);
                    std::vector<uint8_t> gpu(total);
                    void* mapped=nullptr;
                    check(vmaMapMemory(device->allocator,rb->allocation,&mapped),ErrorCode::readback,"Clothing image readback map");
                    if(vmaInvalidateAllocation(device->allocator,rb->allocation,0,VK_WHOLE_SIZE)==VK_SUCCESS)std::memcpy(gpu.data(),mapped,total);
                    vmaUnmapMemory(device->allocator,rb->allocation);
                    const auto& payload=*t.payload;
                    std::vector<uint8_t> cpu(total,0);
                    size_t differing=0;int first_level=-1;
                    for(size_t level=0;level<levels.size();++level) {
                        const auto& l=levels[level];
                        for(uint32_t row=0;row<l.rows;++row) {
                            const uint64_t from=l.payload_offset+uint64_t(row)*l.payload_row;
                            if(from+l.row>payload.size())break;
                            std::memcpy(cpu.data()+l.at+uint64_t(row)*l.row,payload.data()+from,l.row);
                        }
                        for(uint64_t i=l.at;i<l.at+uint64_t(l.row)*l.rows;++i)
                            if(gpu[i]!=cpu[i]){++differing;if(first_level<0)first_level=int(level);}
                    }
                    if(!differing)result="ok";
                    else {
                        char text[64];std::snprintf(text,sizeof text,"DIFF(level %d, %zu bytes)",first_level,differing);result=text;
                        if(!dir.empty()) {
                            const std::string base=dir+"/clothing-img-p"+std::to_string(r.present)+"-b"+std::to_string(t.binding)+"-"+
                                std::to_string(t.width)+"x"+std::to_string(t.height)+"f"+std::to_string(t.format);
                            std::ofstream(base+"-gpu.bin",std::ios::binary).write(reinterpret_cast<const char*>(gpu.data()),std::streamsize(gpu.size()));
                            std::ofstream(base+"-cpu.bin",std::ios::binary).write(reinterpret_cast<const char*>(cpu.data()),std::streamsize(cpu.size()));
                        }
                    }
                } catch(const std::exception& error) {result=std::string("error:")+error.what();}
                found=image_results.emplace(t.texture,result).first;
            }
            images+=" b"+std::to_string(t.binding)+"="+found->second;
        }
        std::fprintf(stderr,"native clothing check: present=%llu draw=%llu path=%s %s %s images:%s\n",(unsigned long long)r.present,
                     (unsigned long long)r.draw,r.path,set_state.c_str(),blocks.c_str(),images.c_str());
    }
}
Image RenderSession::read_resolve_target(std::uint32_t guest_address) {
    impl_->retire_in_flight();
    // Read back the native texture a resolve wrote: the only way to tell a resolve that landed from one that silently copied nothing.
    const auto found = impl_->resolve_targets.find(guest_address & 0x1FFFFFFFu);
    if (found == impl_->resolve_targets.end() || !found->second.texture) return {};
    return read_back_rgba8(found->second.texture.get(), found->second.width, found->second.height);
}
Image RenderSession::read_exposure_history() {
    impl_->retire_in_flight();
    if (!impl_->exposure_history || !impl_->exposure_history->target.texture) return {};
    const auto& target = impl_->exposure_history->target;
    return read_back_rgba8(target.texture.get(), target.width, target.height);
}
Image RenderSession::read_back_rgba8(RenderTexture* source, std::uint32_t width, std::uint32_t height) {
    auto* texture = dynamic_cast<VulkanTexture*>(source);
    auto* device = dynamic_cast<VulkanDevice*>(impl_->device.get());
    if (texture == nullptr || device == nullptr) return {};
    const std::uint64_t bytes = std::uint64_t(width) * height * 4u;
    auto readback = device->createBuffer(RenderBufferDesc::ReadbackBuffer(bytes));
    if (!readback) return {};
    auto* rb = checked<VulkanBuffer>(readback);
    auto commands = impl_->queue->createCommandList();
    auto* c = checked<VulkanCommandList>(commands);
    std::unique_ptr<RenderCommandFence> fence = std::move(impl_->spare_fence);
    if (!fence) fence = impl_->device->createCommandFence();
    auto* f = dynamic_cast<VulkanCommandFence*>(fence.get());
    if (f == nullptr) return {};
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(c->vk, &begin), ErrorCode::recording, "Resolve target readback begin");
    commands->barriers(RenderBarrierStage::COPY, RenderTextureBarrier(source, RenderTextureLayout::COPY_SOURCE));
    VkBufferImageCopy copy{};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent = {width, height, 1};
    vkCmdCopyImageToBuffer(c->vk, texture->vk, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb->vk, 1, &copy);
    commands->barriers(RenderBarrierStage::GRAPHICS, RenderTextureBarrier(source, RenderTextureLayout::SHADER_READ));
    check(vkEndCommandBuffer(c->vk), ErrorCode::recording, "Resolve target readback end");
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &c->vk;
    auto* queue = dynamic_cast<VulkanCommandQueue*>(impl_->queue.get());
    if (queue == nullptr) return {};
    {
        if(impl_->batching)impl_->flush_batch();   // queue order: the batch's passes come first
        std::lock_guard lock(*queue->queue->mutex);
        check(vkQueueSubmit(queue->queue->vk, 1, &submit, f->vk), ErrorCode::submit, "Resolve target readback submit");
    }
    check(vkWaitForFences(device->vk, 1, &f->vk, VK_TRUE, 5'000'000'000ULL), ErrorCode::submit, "Resolve target readback fence");
    check(vkResetFences(device->vk, 1, &f->vk), ErrorCode::submit, "Resolve target readback fence reset");
    impl_->spare_fence = std::move(fence);
    Image image{width, height, std::vector<std::uint8_t>(bytes)};
    void* mapped = nullptr;
    check(vmaMapMemory(device->allocator, rb->allocation, &mapped), ErrorCode::readback, "Resolve target readback map");
    const auto invalidate = vmaInvalidateAllocation(device->allocator, rb->allocation, 0, VK_WHOLE_SIZE);
    if (invalidate == VK_SUCCESS) std::memcpy(image.rgba.data(), mapped, bytes);
    vmaUnmapMemory(device->allocator, rb->allocation);
    check(invalidate, ErrorCode::readback, "Resolve target readback invalidate");
    return image;
}

void RenderSession::retain_postfx_target(uint64_t key) {
    impl_->settle_in_flight();
    if(!key || !impl_->color || impl_->samples!=1 || impl_->retained_postfx.contains(key))
        throw Error(ErrorCode::invalid_input,"Invalid retained postfx target");
    impl_->execution.read_attachment(impl_->color_id,impl_->frame);
    impl_->retained_postfx.emplace(key,Impl::RetainedTarget{std::move(impl_->color),impl_->width,impl_->height,impl_->color_id});
    impl_->color_id=0;
}
void RenderSession::promote_postfx_target(uint64_t key) {
    impl_->retire_in_flight();
    auto found=impl_->retained_postfx.find(key);
    if(!key || found==impl_->retained_postfx.end() || impl_->color || impl_->resolved ||
       found->second.width!=impl_->width || found->second.height!=impl_->height)
        throw Error(ErrorCode::invalid_input,"Invalid postfx presentation target");
    impl_->color=std::move(found->second.texture);impl_->color_id=found->second.attachment;
    impl_->samples=1;impl_->retained_postfx.erase(found);
}
void RenderSession::retain_resolved_target(uint64_t key) {
    impl_->settle_in_flight();
    if(!key || !impl_->resolved || impl_->samples<=1 || impl_->retained_postfx.contains(key))
        throw Error(ErrorCode::invalid_input,"Invalid retained resolved target");
    impl_->execution.read_attachment(impl_->resolved_id,impl_->frame);
    impl_->retained_postfx.emplace(key,Impl::RetainedTarget{std::move(impl_->resolved),impl_->width,impl_->height,impl_->resolved_id});
    impl_->resolved_id=0;
}
void RenderSession::retain_resolved_depth(uint64_t key) {
    impl_->settle_in_flight();
    if(!key || !impl_->resolved_depth || impl_->samples<=1 || impl_->retained_postfx.contains(key))
        throw Error(ErrorCode::invalid_input,"Invalid retained resolved depth");
    impl_->execution.read_attachment(impl_->resolved_depth_id,impl_->frame);
    impl_->retained_postfx.emplace(key,Impl::RetainedTarget{std::move(impl_->resolved_depth),impl_->width,impl_->height,impl_->resolved_depth_id});
    impl_->resolved_depth_id=0;
}
Image RenderSession::render_postfx_stage_from(const DrawPacket& packet, uint64_t source_key,
                                              bool final_readback, bool continue_target) {
    impl_->retire_in_flight();
    auto found=impl_->retained_postfx.find(source_key);
    if(found==impl_->retained_postfx.end())
        throw Error(ErrorCode::invalid_input,"Retained postfx source missing");
    impl_->execution.read_attachment(found->second.attachment,packet.frame_id);
    impl_->selected_postfx_source=&found->second;
    try {
        auto image=render_pass_impl(std::span(&packet,1),continue_target,true,final_readback);
        impl_->selected_postfx_source=nullptr;return image;
    } catch(...) {impl_->selected_postfx_source=nullptr;throw;}
}
RenderSession::ExposureResult RenderSession::render_exposure_stage(const DrawPacket& packet,uint64_t source_key,bool readback) {
    impl_->retire_in_flight();
    validate_packet(packet);
    if(impl_->failed || !packet.exposure_history || impl_->exposure_candidate ||
       (*packet.postfx_source_draws)[0]!=source_key || impl_->retained_postfx.contains(packet.draw_id))
        throw Error(ErrorCode::invalid_input,"Exposure history submission state/source");
    const auto& current=*packet.exposure_history;bool native=false,discontinuity=false;
    if(impl_->exposure_history) {
        const auto& previous=impl_->exposure_history->producer;
        const bool same_device=current.output.device==previous.operation.device;
        if(same_device && (current.output.call<=previous.operation.call ||
           current.output.present_count<=previous.operation.present_count || packet.frame_id<=previous.frame))
            throw Error(ErrorCode::invalid_input,"Exposure history consumer is not newer");
        discontinuity=!same_device || current.output.present_count-previous.operation.present_count!=1 || packet.frame_id-previous.frame!=1;
        if(!discontinuity) {
            if(current.input!=previous.operation)
                throw Error(ErrorCode::invalid_input,"CPU exposure history producer differs from native history");
            impl_->execution.read_history(impl_->exposure_history->target.attachment,previous.frame,packet.frame_id,packet.draw_id,2);
            native=true;
        }
    }
    auto first=impl_->retained_postfx.end();
    if(source_key) {
        first=impl_->retained_postfx.find(source_key);
        if(first==impl_->retained_postfx.end())throw Error(ErrorCode::invalid_input,"Exposure color source missing");
        impl_->execution.read_attachment(first->second.attachment,packet.frame_id);
    }
    impl_->selected_postfx_source=source_key?&first->second:nullptr;
    impl_->selected_postfx_second_source=native?&impl_->exposure_history->target:nullptr;
    impl_->selected_exposure_history=native;
    try {
        auto image=render_pass_impl(std::span(&packet,1),false,source_key!=0,readback);
        impl_->selected_postfx_source=impl_->selected_postfx_second_source=nullptr;impl_->selected_exposure_history=false;
        retain_postfx_target(packet.draw_id);
        impl_->exposure_candidate=Impl::ExposureProducer{current.output,packet.frame_id,packet.draw_id};
        return {std::move(image),native,discontinuity,impl_->exposure_priming};
    } catch(...) {
        impl_->selected_postfx_source=impl_->selected_postfx_second_source=nullptr;impl_->selected_exposure_history=false;throw;
    }
}
Image RenderSession::render_pass_loaded(PacketRefs packets,uint64_t load_key,bool readback,uint64_t retain_key) {
    impl_->settle_in_flight();
    if(packets.empty())throw Error(ErrorCode::invalid_input,"Loaded pass without packets");
    const auto found=impl_->retained_postfx.find(load_key);
    if(!load_key || found==impl_->retained_postfx.end() || !found->second.texture)
        throw Error(ErrorCode::invalid_input,"Loaded pass: retained target missing");
    if(found->second.width!=packets.front().width || found->second.height!=packets.front().height)
        throw Error(ErrorCode::invalid_input,"Loaded pass: retained target shape differs from the pass");
    const auto* texture=checked<VulkanTexture>(found->second.texture);
    if(texture->desc.format!=RenderFormat::R8G8B8A8_UNORM || texture->desc.multisampling.sampleCount!=1 || packets.front().samples!=1)
        throw Error(ErrorCode::invalid_input,"Loaded pass: retained target format or sample count");
    impl_->execution.read_attachment(found->second.attachment,packets.front().frame_id);
    impl_->keep_alive(impl_->color);impl_->color_id=0;   // the last pass's target, which a pass in flight may still be drawing
    impl_->selected_postfx_load_source=&found->second;
    impl_->selected_postfx_copies={{&found->second,PostfxTargetCopy{load_key,{0,0,found->second.width,found->second.height},{0,0}}}};
    try {
        // Single-sampled (the copy writes a one-sample image): its colour is kept as it is, the way a postfx node's is, not a resolve.
        auto image=render_pass_impl(packets,false,false,readback,false);
        impl_->selected_postfx_load_source=nullptr;impl_->selected_postfx_copies.clear();
        if(retain_key)retain_postfx_target(retain_key);
        return image;
    } catch(...) {
        impl_->selected_postfx_load_source=nullptr;impl_->selected_postfx_copies.clear();throw;
    }
}
Image RenderSession::render_postfx_node(DrawPacket packet,std::array<uint64_t,2> sources,uint64_t target_load,bool readback,
                                       std::span<const PostfxTargetCopy> overlays) {
    impl_->retire_in_flight();
    validate_packet(packet);
    if(impl_->failed || packet.abi!=DrawPacket::Abi::postfx_downsample_v1 || packet.samples!=1 ||
       packet.exposure_history || !packet.postfx_graph || !sources[0] ||
       (packet.textures.size()==2)!=bool(sources[1]) || overlays.size()>4096 ||
       (!overlays.empty() && !target_load) || impl_->retained_postfx.contains(packet.draw_id))
        throw Error(ErrorCode::invalid_input,"CPU postfx node submission state");
    const auto retained=[&](uint64_t key) {
        const auto found=impl_->retained_postfx.find(key);
        if(!key || found==impl_->retained_postfx.end() || !found->second.texture)
            throw Error(ErrorCode::invalid_input,"CPU postfx node attachment key");
        impl_->execution.read_attachment(found->second.attachment,packet.frame_id);
        return &found->second;
    };
    const auto target=[&](uint64_t key,uint32_t width,uint32_t height) {
        auto* found=retained(key);
        if(found->width!=width || found->height!=height)
            throw Error(ErrorCode::invalid_input,"CPU postfx node attachment shape");
        return found;
    };
    auto* first=target(sources[0],packet.textures[0].width,packet.textures[0].height);
    auto* second=sources[1]?target(sources[1],packet.textures[1].width,packet.textures[1].height):nullptr;
    auto* prior=target_load?target(target_load,packet.width,packet.height):nullptr;
    std::vector<Impl::SelectedPostfxCopy> copies;
    copies.reserve(overlays.size()+bool(prior));
    const auto copy=[&](const PostfxTargetCopy& region,Impl::RetainedTarget* source) {
        const auto* texture=checked<VulkanTexture>(source->texture);
        const auto& rect=region.source_rect;const auto& xy=region.destination;
        if(texture->desc.format!=RenderFormat::R8G8B8A8_UNORM || texture->desc.multisampling.sampleCount!=1 ||
           !source->width || !source->height || source->width>4096 || source->height>4096 ||
           rect[0]>=rect[2] || rect[1]>=rect[3] || rect[2]>source->width || rect[3]>source->height ||
           xy[0]>packet.width || xy[1]>packet.height ||
           rect[2]-rect[0]>packet.width-xy[0] || rect[3]-rect[1]>packet.height-xy[1])
            throw Error(ErrorCode::invalid_input,"CPU postfx target copy format or bounds");
        copies.push_back({source,region});
    };
    if(prior)copy({target_load,{0,0,packet.width,packet.height},{0,0}},prior);
    for(const auto& region:overlays)copy(region,retained(region.source));
    // All producer/frame/shape/region checks precede target mutation. Retained
    // sources remain immutable; each copy writes a newly allocated color image.
    if(prior){packet.initial_clear.reset();packet.initial_color.clear();packet.initial_depth.clear();}
    impl_->color.reset();impl_->color_id=0;
    impl_->selected_postfx_source=first;impl_->selected_postfx_second_source=second;impl_->selected_postfx_load_source=prior;
    impl_->selected_postfx_copies=std::move(copies);
    try {
        auto image=render_pass_impl(std::span(&packet,1),false,true,readback);
        impl_->selected_postfx_source=impl_->selected_postfx_second_source=impl_->selected_postfx_load_source=nullptr;
        impl_->selected_postfx_copies.clear();
        retain_postfx_target(packet.draw_id);return image;
    } catch(...) {
        impl_->selected_postfx_source=impl_->selected_postfx_second_source=impl_->selected_postfx_load_source=nullptr;
        impl_->selected_postfx_copies.clear();throw;
    }
}
Image RenderSession::render_postfx_stage_from_on(const DrawPacket& packet, uint64_t source_key,
                                                 uint64_t target_key, bool final_readback) {
    impl_->retire_in_flight();
    auto source=impl_->retained_postfx.find(source_key),target=impl_->retained_postfx.find(target_key);
    if(source==impl_->retained_postfx.end() || target==impl_->retained_postfx.end() || source==target ||
       packet.width!=target->second.width || packet.height!=target->second.height)
        throw Error(ErrorCode::invalid_input,"Retained postfx source/target missing");
    impl_->execution.read_attachment(source->second.attachment,packet.frame_id);
    impl_->execution.read_attachment(target->second.attachment,packet.frame_id);
    impl_->color=std::move(target->second.texture);impl_->color_id=target->second.attachment;
    impl_->width=target->second.width;impl_->height=target->second.height;impl_->samples=1;
    impl_->retained_postfx.erase(target);
    impl_->msaa.reset();impl_->resolved.reset();impl_->resolved_depth.reset();
    impl_->depth=impl_->create_target(*impl_->device,RenderTextureDesc::Texture2D(
        impl_->width,impl_->height,1,scene_depth_format(),RenderTextureFlag::DEPTH_TARGET));
    checked<VulkanTexture>(impl_->depth);
    impl_->resolved_id=impl_->resolved_depth_id=0;
    impl_->depth_id=impl_->track(impl_->depth,impl_->width,impl_->height,1,"depth_stencil");
    impl_->selected_postfx_source=&source->second;
    try {
        auto image=render_pass_impl(std::span(&packet,1),true,true,final_readback);
        impl_->selected_postfx_source=nullptr;return image;
    } catch(...) {impl_->selected_postfx_source=nullptr;throw;}
}
Image RenderSession::render_postfx_stage_from_two(const DrawPacket& packet, uint64_t source_key,
                                                   uint64_t second_source_key, bool final_readback) {
    impl_->retire_in_flight();
    auto first=impl_->retained_postfx.find(source_key),second=impl_->retained_postfx.find(second_source_key);
    if(first==impl_->retained_postfx.end() || second==impl_->retained_postfx.end())
        throw Error(ErrorCode::invalid_input,"Retained postfx source missing");
    impl_->execution.read_attachment(first->second.attachment,packet.frame_id);
    impl_->execution.read_attachment(second->second.attachment,packet.frame_id);
    impl_->selected_postfx_source=&first->second;impl_->selected_postfx_second_source=&second->second;
    try {
        auto image=render_pass_impl(std::span(&packet,1),false,true,final_readback);
        impl_->selected_postfx_source=nullptr;impl_->selected_postfx_second_source=nullptr;return image;
    } catch(...) {
        impl_->selected_postfx_source=nullptr;impl_->selected_postfx_second_source=nullptr;throw;
    }
}
Image RenderSession::render_postfx_stage_from_two_on(const DrawPacket& packet, uint64_t source_key,
                                                      uint64_t second_source_key, uint64_t target_key,
                                                      bool final_readback) {
    impl_->retire_in_flight();
    auto first=impl_->retained_postfx.find(source_key),second=impl_->retained_postfx.find(second_source_key),
         target=impl_->retained_postfx.find(target_key);
    if(first==impl_->retained_postfx.end() || second==impl_->retained_postfx.end() ||
       target==impl_->retained_postfx.end() || target==first || target==second ||
       packet.width!=target->second.width || packet.height!=target->second.height)
        throw Error(ErrorCode::invalid_input,"Retained postfx source/target missing");
    impl_->execution.read_attachment(first->second.attachment,packet.frame_id);
    impl_->execution.read_attachment(second->second.attachment,packet.frame_id);
    impl_->execution.read_attachment(target->second.attachment,packet.frame_id);
    impl_->color=std::move(target->second.texture);impl_->color_id=target->second.attachment;
    impl_->width=target->second.width;impl_->height=target->second.height;impl_->samples=1;
    impl_->retained_postfx.erase(target);
    impl_->msaa.reset();impl_->resolved.reset();impl_->resolved_depth.reset();
    impl_->depth=impl_->create_target(*impl_->device,RenderTextureDesc::Texture2D(
        impl_->width,impl_->height,1,scene_depth_format(),RenderTextureFlag::DEPTH_TARGET));
    checked<VulkanTexture>(impl_->depth);
    impl_->selected_postfx_source=&first->second;impl_->selected_postfx_second_source=&second->second;
    impl_->resolved_id=impl_->resolved_depth_id=0;
    impl_->depth_id=impl_->track(impl_->depth,impl_->width,impl_->height,1,"depth_stencil");
    try {
        auto image=render_pass_impl(std::span(&packet,1),true,true,final_readback);
        impl_->selected_postfx_source=nullptr;impl_->selected_postfx_second_source=nullptr;return image;
    } catch(...) {
        impl_->selected_postfx_source=nullptr;impl_->selected_postfx_second_source=nullptr;throw;
    }
}
Image RenderSession::render_pass_from_postfx(PacketRefs packets,uint64_t source_key,
                                             bool final_readback,uint64_t retain_key) {
    impl_->retire_in_flight();
    if(packets.size()<2 || packets.front().abi!=DrawPacket::Abi::postfx_downsample_v1)
        throw Error(ErrorCode::invalid_input,"Postfx-seeded pass requires copy and later draws");
    auto found=impl_->retained_postfx.find(source_key);
    if(found==impl_->retained_postfx.end())
        throw Error(ErrorCode::invalid_input,"Retained postfx source missing");
    impl_->execution.read_attachment(found->second.attachment,packets.front().frame_id);
    impl_->selected_postfx_source=&found->second;
    try {
        auto image=render_pass_impl(packets,false,true,final_readback,!final_readback);
        impl_->selected_postfx_source=nullptr;
        if(retain_key)retain_resolved_target(retain_key);
        return image;
    } catch(...) {impl_->selected_postfx_source=nullptr;throw;}
}
void RenderSession::set_experiment(bool on) {impl_->experiment=on;}
RenderSession::PipelinePrewarmProgress RenderSession::pipeline_prewarm_progress() const {
    PipelinePrewarmProgress progress;
    const auto& prewarm=impl_->prewarm;
    if(!prewarm)return progress;
    progress.active=true;
    progress.done=prewarm->replay_done.load(std::memory_order_relaxed);
    progress.loaded=prewarm->loaded.load(std::memory_order_relaxed);
    progress.rejected=prewarm->rejected.load(std::memory_order_relaxed);
    progress.created=prewarm->created.load(std::memory_order_relaxed);
    progress.failed=prewarm->failed_creates.load(std::memory_order_relaxed);
    return progress;
}
RenderSession::DeviceIdentity RenderSession::device_identity() const {
    DeviceIdentity identity;
    const auto& props=checked<VulkanDevice>(impl_->device)->physicalDeviceProperties;
    identity.api_version=props.apiVersion;identity.driver_version=props.driverVersion;
    identity.vendor_id=props.vendorID;identity.device_id=props.deviceID;
    std::memcpy(identity.cache_uuid.data(),props.pipelineCacheUUID,identity.cache_uuid.size());
    identity.name=props.deviceName;
    return identity;
}
bool RenderSession::run_on_pass_helpers(const std::function<void(std::size_t)>& body) {
    if(!impl_->pass_helpers || impl_->pass_helpers->size()==0)return false;
    const size_t n=impl_->pass_helpers->size()+1;
    impl_->pass_helpers->parallel_for(n,1,[&](size_t begin,size_t end) {for(size_t i=begin;i<end;++i)body(i);});
    return true;
}
Image RenderSession::render_pass_impl(PacketRefs packets, bool continue_attachments,
                                      bool link_postfx, bool want_readback, bool resolve_for_postfx,
                                      DepthResolveMode depth_resolve_mode) {
    // A lost device refuses every pass at the door: submitting again is what produced one refusal per present for the rest of the run.
    if (g_device_lost.load(std::memory_order_relaxed)) throw Error(ErrorCode::device_lost, "device lost: the GPU is gone for this run");
    auto* performance=impl_->profile?&impl_->performance:nullptr;
    impl_->skipped_last_pass.clear();
    // Declared before every per-pass owner so the successful total includes
    // their destruction, after the completion fence has released them.
    PassProfileScope pass_profile(performance);
    RenderPerformance phase_scratch;
    RenderPerformance& perf=performance?*performance:phase_scratch;
    PhaseLap lap(performance!=nullptr);
    {
        const bool initialize=!continue_attachments && !impl_->selected_postfx_load_source;
        if(impl_->pass_helpers && impl_->parallel_validate && impl_->experiment && packets.size()>64) {
            // Each packet's own checks on the helpers, then the pass checks in order (an error surfaces as it would serially).
            auto& checked=impl_->validate_checked;
            checked.assign(packets.size(),nullptr);
            impl_->pass_helpers->parallel_for(packets.size(),32,[&](size_t begin,size_t end) {
                for(size_t i=begin;i<end;++i)
                    try {validate_packet(packets[i],initialize && i==0);} catch(...) {checked[i]=std::current_exception();}
            });
            validate_pass(packets,initialize,checked);
        } else validate_pass(packets,initialize);
    }
    impl_->retire_persistent_sets();   // before this pass binds anything (pass_serial still names the previous pass)
    impl_->index_heap_pass_start();   // native_index_heap: activation, and the freed blocks to the newest submission
    if(impl_->memo_preclear)impl_->preclear_memos_at_pass_start(packets.size());   // native_memo_preclear
    if((++impl_->pass_serial&31u)==0) {
        // Resident textures unused for a while go, and the oldest go past the budget (see Impl::ResidentTexture). An evicted texture may
        // still be bound by a pass in flight (native_pass_overlap): it is held until that pass completes.
        if(impl_->sweep_candidates)impl_->sweep_idle_candidates(false);   // native_sweep_candidates: the same evictions from a list
        else
        for(auto* resident:{&impl_->resident_textures,&impl_->resident_array_textures})
            for(auto it=resident->begin();it!=resident->end();) {
                if(impl_->pass_serial-it->second.last_use>Impl::resident_idle_passes) {
                    ++impl_->trace_idle_evicted;impl_->retire_resident(it->second);
                    // native_texture_dormant: kept unpinned for a revival (off: held for destruction, as before).
                    impl_->resident_bytes-=it->second.bytes;impl_->enter_dormant(resident==&impl_->resident_array_textures,it->first,std::move(it->second));
                    it=resident->erase(it);
                }
                else ++it;
            }
        impl_->sweep_dormant();
        // Past the budget the oldest entry of either map goes first.
        while(impl_->resident_bytes>Impl::resident_budget_bytes &&
              !(impl_->resident_textures.empty() && impl_->resident_array_textures.empty())) {
            std::unordered_map<const void*,Impl::ResidentTexture>* owner=nullptr;
            std::unordered_map<const void*,Impl::ResidentTexture>::iterator oldest;
            for(auto* resident:{&impl_->resident_textures,&impl_->resident_array_textures})
                for(auto it=resident->begin();it!=resident->end();++it)
                    if(!owner || it->second.last_use<oldest->second.last_use) {owner=resident;oldest=it;}
            ++impl_->trace_budget_evicted;impl_->retire_resident(oldest->second);
            impl_->resident_bytes-=oldest->second.bytes;impl_->hold(std::move(oldest->second));owner->erase(oldest);
        }
        // The content-keyed images: idle ones go, then the oldest past their own budget.
        if(impl_->sweep_candidates)impl_->sweep_idle_candidates(true);
        else
        for(auto it=impl_->payload_textures.begin();it!=impl_->payload_textures.end();) {
            if(impl_->pass_serial-it->second.last_use>Impl::resident_idle_passes) {
                impl_->payload_bytes-=it->second.bytes;impl_->hold(std::move(it->second));it=impl_->payload_textures.erase(it);
            }
            else ++it;
        }
        while(impl_->payload_bytes>Impl::payload_budget_bytes && !impl_->payload_textures.empty()) {
            auto oldest=impl_->payload_textures.begin();
            for(auto it=impl_->payload_textures.begin();it!=impl_->payload_textures.end();++it)
                if(it->second.last_use<oldest->second.last_use)oldest=it;
            impl_->payload_bytes-=oldest->second.bytes;impl_->hold(std::move(oldest->second));impl_->payload_textures.erase(oldest);
        }
    }
    // A packet admitted where it was converted (RenderSession::admits ran admit_draw on it) is not admitted again: nothing the composer changes
    // is read there (the texture formats and the families' shapes), and the family tests were a run of shader-hash compares on every cold
    // packet of every pass (a measurable share of the Deck's presenter).
    const bool trust_admitted=trust_admitted_packets_setting();
    for(const auto& draw:packets) if(!(trust_admitted && draw.admitted)) admit_draw(draw);
    if(impl_->failed) throw Error(ErrorCode::device_lost,"Native renderer session is terminal");
    lap.mark(perf.t_validate);
    // Measurement: where a pass's setup stalls (present.csv targets_ms: ~2.5% of presents spend ~30 ms here, off-CPU). Each segment over
    // 5 ms is logged with the pass's size (capped).
    auto stall_clock=std::chrono::steady_clock::now();
    const auto stall_mark=[&](const char* segment) {
        const auto now=std::chrono::steady_clock::now();
        const double ms=std::chrono::duration<double,std::milli>(now-stall_clock).count();
        stall_clock=now;
        static std::atomic<uint32_t> logged{0};
        if(ms>5.0 && logged.fetch_add(1,std::memory_order_relaxed)<300u)
            std::fprintf(stderr,"native pass stall: %s %.1f ms packets=%zu in_flight=%zu\n",segment,ms,packets.size(),impl_->in_flight.size());
    };
    const auto& packet=packets.front();
    for(const auto& draw:packets) {
        if(((draw.native_texture_mask&1) && !link_postfx) ||
           ((draw.native_texture_mask&2) && !impl_->selected_postfx_second_source))
            throw Error(ErrorCode::invalid_input,"Native sampler has no selected attachment producer");
    }
    // By the first packet, through the one predicate the presenter's grouping uses (the wide shadow-depth material can open a shadow pass).
    const bool pass_is_shadow=is_shadow_depth_packet(packet);
    if(continue_attachments && (!impl_->color || packet.width!=impl_->width ||
       packet.height!=impl_->height || packet.samples!=impl_->samples || packet.attachment_target!=impl_->attachment_target || packet.frame_id<impl_->frame ||
       (packet.frame_id==impl_->frame && packet.draw_id<=impl_->last_draw)))
        throw Error(ErrorCode::invalid_input,"Continuation target/frame/order mismatch");
    for(const auto& draw:packets)if(draw.abi==DrawPacket::Abi::scene_fog_v1 &&
        (!continue_attachments || !impl_->fog_depth || impl_->fog_depth->consumed ||
         impl_->fog_depth->frame!=draw.frame_id || impl_->fog_depth->order!=(draw.depth_resolve_order?draw.depth_resolve_order:draw.draw_id) ||
         impl_->fog_depth->target.width!=draw.width || impl_->fog_depth->target.height!=draw.height))
        throw Error(ErrorCode::invalid_input,"Native fog depth snapshot unavailable/mismatched");
    const bool stencil_initialized=continue_attachments?impl_->stencil_initialized:packet.initial_clear.has_value();
    for(const auto& draw:packets)
        if(draw.stencil_equal && !stencil_initialized)
            throw Error(ErrorCode::invalid_input,"Stencil test requires an initialized stencil plane");
    auto& device=impl_->device;
    auto& queue=impl_->queue;
    auto* d=checked<VulkanDevice>(device);
    auto* q=dynamic_cast<VulkanCommandQueue*>(queue.get());
    // Any GPU/resource failure retires this session. Invalid input above does
    // not poison a healthy device. Per-pass resources are never reused early.
    struct FailureGuard {bool& failed;bool complete=false;~FailureGuard(){if(!complete) failed=true;}} guard{impl_->failed};
    // native_translated_set_cache's pool: declared before the command list, so a pass that leaves by an exception destroys the command list
    // (which recorded binds of its sets) before the pool.
    std::shared_ptr<void> translated_pool_owner;
    // native_chain_one_recording: a pass that joins the batch (it reads nothing back) records into the batch's shared command buffer. Taken here,
    // after the failure guard, so any way out by an exception from now on fails the session as well as dropping the recording.
    const bool shared_recording=impl_->shares_recording() && !want_readback;
    auto commands = shared_recording?impl_->take_open_recording():impl_->take_command_list();
    struct SharedRecordingGuard {
        Impl* impl;
        bool armed;
        ~SharedRecordingGuard() {if(armed)impl->abandon_open_recording();}
    } shared_guard{impl_.get(),shared_recording};
    auto* c = checked<VulkanCommandList>(commands);
    // native_texture_upload_helper: this pass's new images are uploaded on the helper when the pass is submitted with its owners left in flight
    // (native_pass_overlap, nothing read back, not GPU-profiled: the staging buffers and images then live to the pass's or the batch's fence,
    // which is after the helper's own submission on the same queue).
    UploadHelper* const upload_helper=impl_->upload_helper && impl_->pass_overlap && !want_readback && impl_->gpu_profile.every==0
        ? impl_->upload_helper.get() : nullptr;
    Impl::PreuploadPass preupload_pass;   // native_texture_preupload: before the guard, so an abandoned recording never outlives what it reads
    struct UploadHelperGuard {
        UploadHelper* helper;
        ~UploadHelperGuard() {if(helper)helper->abandon();}   // left by an exception: the recording ends and its buffer goes back unsubmitted
    } upload_guard{upload_helper};
    std::vector<VulkanTexture*> helper_images;   // their Plume layout is set to what the helper's last barrier left
    if(impl_->preupload)impl_->preupload_pass(packets.size(),upload_helper,helper_images,preupload_pass);   // native_texture_preupload
    if(impl_->descriptor_pool_reserve && impl_->translated_sets_persistent)impl_->fill_pool_reserve(packets.size());   // native_descriptor_pool_reserve
    if(impl_->translated_pool_reserve)impl_->fill_translated_pool_reserve(checked<VulkanDevice>(device)->vk,packets.size());   // native_translated_pool_reserve
    std::unique_ptr<RenderCommandFence> fence=std::move(impl_->spare_fence);
    if(!fence && !impl_->spare_fences.empty()) {fence=std::move(impl_->spare_fences.back());impl_->spare_fences.pop_back();}
    if(!fence)fence=device->createCommandFence();
    auto* f = checked<VulkanCommandFence>(fence);
    stall_mark("checks+command list+fence");
    // Measurement: which target creation stalls (long setup stalls land in this segment, on small passes).
    const auto timed_create=[&](const RenderTextureDesc& desc) {
        const auto started=std::chrono::steady_clock::now();
        auto texture=impl_->create_target(*device,desc);
        const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
        static std::atomic<uint32_t> logged{0};
        if(ms>3.0 && logged.fetch_add(1,std::memory_order_relaxed)<200u)
            std::fprintf(stderr,"native target create: %.1f ms %ux%u samples=%u format=%u flags=%u\n",ms,desc.width,desc.height,
                         uint32_t(desc.multisampling.sampleCount),uint32_t(desc.format),uint32_t(desc.flags));
        return texture;
    };
    const uint32_t width = packet.width, height = packet.height;
    constexpr auto format = RenderFormat::R8G8B8A8_UNORM;
    if(!(device->getSampleCountsSupported(format)&packet.samples) ||
       !(device->getSampleCountsSupported(scene_depth_format())&packet.samples))
        throw Error(ErrorCode::unsupported,"Device does not support requested attachment sample count");
    if(link_postfx) {
        const auto source_width=impl_->selected_postfx_source?impl_->selected_postfx_source->width:impl_->width;
        const auto source_height=impl_->selected_postfx_source?impl_->selected_postfx_source->height:impl_->height;
        // The linked first source is usually the previous stage's RGBA8 color
        // output; the single-pass DoF composite links the retained resolved
        // scene depth (R32_FLOAT) instead. Match the packet's tex0 format to
        // the linked texture's real format.
        const auto linked_format=impl_->selected_postfx_source &&
            checked<VulkanTexture>(impl_->selected_postfx_source->texture)->desc.format==RenderFormat::R32_FLOAT
            ?TexturePacket::Format::r32_float:TexturePacket::Format::rgba8;
        if((!impl_->selected_postfx_source && (!impl_->color || impl_->samples!=1)) ||
           packet.textures[0].format!=linked_format ||
           packet.textures[0].width!=source_width || packet.textures[0].height!=source_height)
            throw Error(ErrorCode::invalid_input,"Linked postfx source shape mismatch");
        if(!impl_->selected_postfx_source) {
            impl_->execution.read_attachment(impl_->color_id,packet.frame_id);
            impl_->postfx_source=std::move(impl_->color);impl_->postfx_source_id=impl_->color_id;impl_->color_id=0;
        }
    } else {
        impl_->keep_alive(impl_->postfx_source);impl_->postfx_source_id=0;
    }
    // A multisampled pass needs its resolve images too: retaining the previous pass (retain_resolved_target/depth) moved them out, and a pass of
    // the same shape then declared their ids - both 0 - as outputs ("Duplicate execution attachment output", the ordered postfx chain's repeated
    // passes at one size).
    const bool resolves_taken=packet.samples>1 && impl_->color && (!impl_->resolved || !impl_->resolved_depth) && !continue_attachments;
    if(!impl_->color || width!=impl_->width || height!=impl_->height || packet.samples!=impl_->samples || resolves_taken) {
        // Reallocate only when target shape changes. The previous pass may still be running (native_pass_overlap): its targets are held
        // until it completes rather than destroyed here.
        using Kind=Impl::TargetKind;
        const uint32_t old_width=impl_->width,old_height=impl_->height,old_samples=impl_->samples;
        impl_->keep_alive(impl_->msaa);impl_->give_target(Kind::resolved_color,old_width,old_height,1,impl_->resolved);
        if(impl_->current_is_shadow && impl_->depth) {
            impl_->shadow_depth.push_back({std::move(impl_->depth),std::move(impl_->resolved_depth),
                impl_->width,impl_->height,impl_->samples,impl_->frame,impl_->depth_id,impl_->resolved_depth_id});
            auto& pushed=impl_->shadow_depth.back();
            pushed.serial=impl_->taken_cascade.serial;pushed.resolved_serial=impl_->taken_cascade.resolved_serial;
            pushed.array_view=std::move(impl_->taken_cascade.array_view);pushed.resolved_array_view=std::move(impl_->taken_cascade.resolved_array_view);
            impl_->taken_cascade=Impl::CascadeSlot{};
        }
        else impl_->give_target(Kind::depth,old_width,old_height,old_samples,impl_->depth);
        impl_->give_target(Kind::resolved_depth,old_width,old_height,1,impl_->resolved_depth);
        impl_->give_target(Kind::color,old_width,old_height,old_samples,impl_->color);
        impl_->color=impl_->take_target(Kind::color,width,height,packet.samples);
        if(!impl_->color) {
            auto color_desc=RenderTextureDesc::Texture2D(width,height,1,format,RenderTextureFlag::RENDER_TARGET);
            color_desc.multisampling.sampleCount=packet.samples;
            impl_->color=timed_create(color_desc);
        }
        // native_persistent_cascades: a shadow pass draws into its cascade's session image (the cascade is the order of the frame's shadow passes).
        const size_t cascade_index=impl_->shadow_depth.size();
        const bool cascade_slot=pass_is_shadow && impl_->persistent_cascades && cascade_index<impl_->cascade_slots.size();
        if(cascade_slot) {
            auto& slot=impl_->cascade_slots[cascade_index];
            if(slot.texture && slot.width==width && slot.height==height && slot.samples==packet.samples) {
                impl_->depth=std::move(slot.texture);
                impl_->taken_cascade.serial=slot.serial;
                impl_->taken_cascade.array_view=std::move(slot.array_view);
            } else {
                impl_->keep_alive(slot.texture);impl_->hold(std::move(slot.array_view));
                impl_->keep_alive(slot.resolved);impl_->hold(std::move(slot.resolved_array_view));
                slot.serial=slot.resolved_serial=0;
                auto depth_desc=RenderTextureDesc::Texture2D(width,height,1,scene_depth_format(),RenderTextureFlag::DEPTH_TARGET);
                depth_desc.multisampling.sampleCount=packet.samples;
                impl_->depth=timed_create(depth_desc);
                impl_->taken_cascade.serial=new_resource_serial();
            }
        } else
            impl_->depth=impl_->take_target(Kind::depth,width,height,packet.samples);
        if(!impl_->depth) {
            auto depth_desc=RenderTextureDesc::Texture2D(width,height,1,scene_depth_format(),RenderTextureFlag::DEPTH_TARGET);
            depth_desc.multisampling.sampleCount=packet.samples;
            impl_->depth=timed_create(depth_desc);
        }
        impl_->color_id=impl_->track(impl_->color,width,height,packet.samples,"color");
        impl_->depth_id=impl_->track(impl_->depth,width,height,packet.samples,"depth_stencil");
        impl_->resolved_id=impl_->resolved_depth_id=0;
        if(packet.samples>1) {
            impl_->resolved=impl_->take_target(Kind::resolved_color,width,height,1);
            if(!impl_->resolved)impl_->resolved=timed_create(RenderTextureDesc::Texture2D(width,height,1,format,RenderTextureFlag::RENDER_TARGET));
            auto* slot=cascade_slot?&impl_->cascade_slots[cascade_index]:nullptr;
            if(slot && slot->resolved && slot->width==width && slot->height==height && slot->samples==packet.samples) {
                impl_->resolved_depth=std::move(slot->resolved);
                impl_->taken_cascade.resolved_serial=slot->resolved_serial;
                impl_->taken_cascade.resolved_array_view=std::move(slot->resolved_array_view);
            } else {
                impl_->resolved_depth=cascade_slot?nullptr:impl_->take_target(Kind::resolved_depth,width,height,1);
                if(cascade_slot)impl_->taken_cascade.resolved_serial=new_resource_serial();
            }
            if(!impl_->resolved_depth)
                impl_->resolved_depth=timed_create(RenderTextureDesc::Texture2D(width,height,1,RenderFormat::R32_FLOAT,RenderTextureFlag::RENDER_TARGET));
            impl_->resolved_id=impl_->track(impl_->resolved,width,height,1,"resolved_color");
            impl_->resolved_depth_id=impl_->track(impl_->resolved_depth,width,height,1,"resolved_depth");
        }
        ++impl_->target_generations;
    }
    stall_mark("targets");
    auto& color=impl_->color;auto& depth=impl_->depth;auto& resolved=impl_->resolved;auto& resolved_depth=impl_->resolved_depth;
    // A continued pass reuses the targets in place; a target released by an earlier path must refuse the frame, not reach a barrier.
    if(!color || !depth) throw Error(ErrorCode::invalid_input,"Render target is not resident for this pass");
    auto* target=checked<VulkanTexture>(color);
    if(!target->imageView || !target->allocation) throw Error(ErrorCode::creation,"color allocation/view");
    checked<VulkanTexture>(depth);
    if(resolved) checked<VulkanTexture>(resolved);
    std::vector<ExecutionLedger::AttachmentUse> attachment_reads;
    std::vector<ExecutionLedger::AttachmentCopy> attachment_copies;
    const auto read_attachment=[&](uint64_t id,uint64_t order,uint32_t binding) {
        if(impl_->selected_exposure_history && id==impl_->exposure_history->target.attachment)
            attachment_reads.push_back(impl_->execution.read_history(id,impl_->exposure_history->producer.frame,packet.frame_id,order,binding));
        else attachment_reads.push_back(impl_->execution.read_attachment(id,packet.frame_id,order,binding));
    };
    const bool uses_depth=std::any_of(packets.begin(),packets.end(),[](const DrawPacket& p){return p.depth_test || p.depth_write || p.stencil_equal.has_value() || p.stencil.enabled;});
    if(continue_attachments) {
        read_attachment(impl_->color_id,packet.draw_id,ExecutionLedger::color_load);
        if(uses_depth)read_attachment(impl_->depth_id,packet.draw_id,ExecutionLedger::depth_load);
    }
    for(const auto& copy:impl_->selected_postfx_copies) {
        const auto source=impl_->execution.read_attachment(copy.source->attachment,packet.frame_id,packet.draw_id,ExecutionLedger::color_load);
        attachment_reads.push_back(source);
        attachment_copies.push_back({source,impl_->color_id,copy.region.source,copy.region.source_rect,copy.region.destination});
    }
    const uint64_t color_bytes=uint64_t(width)*height*4;
    std::unique_ptr<RenderBuffer> readback;
    if(want_readback)
        readback=device->createBuffer(RenderBufferDesc::ReadbackBuffer(
            pass_is_shadow?color_bytes:color_bytes*(packet.samples==1?2:1)));
    // Copy exact single-sample attachment contents before drawing. The staging
    // buffers stay owned through the same completion fence as the draw.
    stall_mark("readback buffer");
    std::unique_ptr<RenderBuffer> color_upload, depth_upload;
    if(packet.samples==1 && !continue_attachments && !impl_->selected_postfx_load_source && !packet.initial_clear) {
        color_upload=device->createBuffer(RenderBufferDesc::UploadBuffer(color_bytes));
        depth_upload=device->createBuffer(RenderBufferDesc::UploadBuffer(color_bytes));
        upload(checked<VulkanBuffer>(color_upload),packet.initial_color.data(),color_bytes);
        upload(checked<VulkanBuffer>(depth_upload),packet.initial_depth.data(),color_bytes);
    }
    auto* rb = readback?checked<VulkanBuffer>(readback):nullptr;
    struct DrawResources {
        std::shared_ptr<Impl::PipelineBundle> bundle;
        uint64_t vb_offset=0,ib_offset=0;   // where the draw's vertices and indices sit in the pass's upload arena
        std::vector<RecycledBuffer> texture_upload;
        std::vector<std::unique_ptr<RenderTexture>> texture;
        std::vector<std::unique_ptr<RenderTextureView>> texture_views;
        std::vector<RenderTexture*> bound_texture;
        std::vector<std::unique_ptr<RenderSampler>> sampler;
        RecycledSet descriptors;
        dual::UiDualPush push;
        MaterialPush material_push;
        float depth_alpha_reference=0;
        std::array<uint32_t,17> sampled_pixel_constants{};
        RenderInputSlot slot;
        // A packet the preparation skipped: its entry is kept so draws[i] stays the entry of packets[i].
        bool skipped=false;
        // This draw had a declared sampled slot with no texture, so it binds the 1x1 stand-in; the copy loop transitions that image once (a barrier may
        // only be recorded while the command buffer is recording, and the descriptor block runs where that is not guaranteed).
        bool needs_dummy=false;
        // native_translated_set_cache: the cached set this translated draw binds, and its blocks' offsets in the pass arena (bindings 40-46).
        VkDescriptorSet translated_set=VK_NULL_HANDLE;
        std::array<uint32_t,7> dynamic_offsets{};
        bool index16=false;   // the indices went up as 16-bit (native_index16)
        bool ib_in_ring=false;   // the indices are a resident copy in the translated ring's buffer (native_lean_resident_memory), not the arena
        // A lean draw's fields the record loop reads, taken by the lean commit while the packet's lines are hot: the loop then reads only this
        // entry, not the cold packet (its viewport, scissor, index count and ledger ids were a measurable share of a heavy frame).
        bool lean=false;
        std::array<float,6> viewport{};
        std::array<int32_t,4> scissor{};
        uint32_t index_count=0;
        uint64_t frame=0,order=0,generation=0,ticket=0;
    };
    struct SharedTexture {
        RenderTexture* texture=nullptr;
        RenderTextureView* view=nullptr;
        TexturePacket::Dimension dimension=TexturePacket::Dimension::image_2d;
        uint32_t width=0,height=0,row_bytes=0;
        TexturePacket::Format format=TexturePacket::Format::rgba8;
        std::vector<TexturePacket::MipLevel> mips;
        uint64_t serial=0;   // the resident entry's
        Impl::ResidentTexture* entry=nullptr;
    };
    std::unordered_map<const void*,SharedTexture> shared_textures;
    size_t texture_bindings=0,unique_texture_uploads=0,reused_texture_bindings=0;
    // native_translated_set_cache: this pass's pool and its sets, by the images and samplers they hold (Impl::translated_set_cache). The pool
    // is destroyed with the pass's other owners (after its fence).
    VkDescriptorPool translated_pool=VK_NULL_HANDLE;
    // The guest memory block's fixed range in a cached set (binding 46): the pass's largest block. A dynamic descriptor cannot use
    // VK_WHOLE_SIZE with a non-zero offset (VUID-vkCmdBindDescriptorSets-pDescriptorSets-06715); the arena keeps this much past its end.
    uint64_t translated_memory_range=256;   // summed with the arena's plan below: one sweep of the pass's packets, not three (N4)
    struct CachedTranslatedSet {VkDescriptorSetLayout layout;std::vector<std::array<uint64_t,3>> images;VkDescriptorSet set;};
    std::unordered_map<uint64_t,std::vector<CachedTranslatedSet>> translated_sets;
    std::vector<DrawResources> draws;
    // native_lean_records: a lean draw's whole record, ~130 B against DrawResources' ~400 B and its pipeline
    // reference (an atomic count up and down a draw, and the entries' teardown at the fence). The bundle is held by the plan it came from: the
    // helpers' plans go with the pass's owners, a plan made in the loop leaves its bundle in lean_holds.
    struct LeanDraw {
        const RenderPipelineLayout* layout=nullptr;
        const RenderPipeline* pipeline=nullptr;
        VkPipelineLayout vk_layout=VK_NULL_HANDLE;
        VkDescriptorSet set=VK_NULL_HANDLE;
        uint64_t ib_offset=0;
        std::array<uint32_t,7> dynamic_offsets{};
        uint32_t index_count=0;
        std::array<float,6> viewport{};
        std::array<int32_t,4> scissor{};
        bool ib_in_ring=false;
        uint64_t frame=0,order=0,generation=0,ticket=0;
    };
    // A lean draw's plan: everything the path checks and looks up, read-only (made on the pass helpers when native_parallel_lean is on, before
    // the loop below changes any of what it reads), and the ring bytes it needs.
    static constexpr uint8_t kPreNoList=0xFF;   // native_lean_pre: LeanPlan::Pre::cascades when the memo has more cascades than the list holds
    struct LeanPlan {
        bool ok=false;
        Impl::BindingMemo* memo=nullptr;
        uint64_t generation=0,total=0;
        std::shared_ptr<Impl::PipelineBundle> bundle;
        bool packed=false;   // the packet's lean_blocks hold its five blocks (native_lean_packed_blocks)
        // native_template_presenter_state: the memo / the bundle came from the template's presenter state (mode 1, 3)
        bool state_memo=false,state_bundle=false;
        uint64_t pipeline_generation=0;   // translated_pipeline_generation when the plan was made (the stamp the state takes for its bundle)
        // native_lean_pre: the packet-only part of the commit, made on the pass helpers (pre_ok), read by the commit instead of the packet. Every field is a function of the packet, the plan's memo / bundle (fixed while the plan holds) and pass constants, except
        // the resident lookup, which the commit uses only while the region's two half epochs are the ones it was made under.
        bool pre_ok=false;
        // Set with the plan (before the loop): this draw's Pre is being made (pre_ok is then written by its chunk, read once the chunk is
        // done) and Pre's resident_* and vertices_identity are filled.
        bool pre_planned=false;
        struct Pre {
            LeanDraw draw;   // layout, pipeline, vk_layout, viewport, scissor, index_count, frame, order, generation, ticket
            const void* system=nullptr;const void* vertex=nullptr;const void* pixel=nullptr;const void* fetch=nullptr;
            const void* vertices=nullptr;const void* indices=nullptr;
            const void* bool_loop=nullptr;   // the packet's shader_controls, or nullptr (a zero block)
            uint32_t system_bytes=0,vertex_bytes=0,pixel_bytes=0,fetch_bytes=0;
            uint64_t vbytes=0;   // vertex_bytes(packet)
            uint32_t deferred_vertices=0;
            uint64_t vertices_identity=0;
            uint64_t heap_index_offset=0;
            bool heap_index=false,indices_unviewed=false;
            bool resident_hit=false;   // the table held vertices_identity at resident_offset under resident_epochs
            uint64_t resident_offset=0;
            std::array<uint64_t,2> resident_epochs{};
            // The memo's textures, as the commit's walk reads them outside a refresh: the cascades (in order) and the count of the others;
            // cascades==kPreNoList when there are more than the list holds (the commit walks the memo).
            uint8_t cascades=kPreNoList;
            uint32_t plain=0;
            struct Cascade {int32_t cascade=0;uint32_t binding=0;bool bound=false,resolved=false;};
            std::array<Cascade,4> cascade{};
        } pre;
    };
    // native_pass_scratch_reuse: the pass's per-draw tables - the compact entries, entry_of, the lean plans and
    // the ledger's skip list - kept by the session from pass to pass, cleared rather than freed. A heavy pass's leans (~290 KB) and plans
    // (~100 KB) were allocated afresh every pass - large spans tcmalloc may return to the OS - and their first-touch stores were a co-run
    // cost (present.csv minflt says whether faults are why). The same contents; only the storage persists. One pass at a time is the presenter's rule;
    // a pass that finds the kept tables in use takes its own.
    struct PassScratch {
        std::vector<LeanDraw> leans;
        std::vector<uint32_t> entry_of;
        std::vector<LeanPlan> plans;
        std::vector<bool> skipped;
        std::vector<UploadArena::Copy> ring_copies;   // native_ring_copy_async: this pass's recorded ring copies
        size_t plans_used=0;   // plans [0, plans_used) are this pass's; their pipeline references go when the pass leaves
        bool busy=false;
    };
    PassScratch own;
    PassScratch* scratch=&own;
    if(impl_->pass_scratch_reuse) {
        if(!impl_->pass_scratch)impl_->pass_scratch=std::make_shared<PassScratch>();
        if(auto* kept=static_cast<PassScratch*>(impl_->pass_scratch.get());!kept->busy)scratch=kept;
    }
    // On every way out (an exception too): the kept plans drop their pipeline references (a fresh vector dropped them with itself) and the
    // tables are free for the next pass.
    struct ScratchRelease {
        PassScratch* scratch;
        ~ScratchRelease() {
            for(size_t i=0;i<std::min(scratch->plans_used,scratch->plans.size());++i)scratch->plans[i].bundle.reset();   // own's moved to the fence
            scratch->plans_used=0;scratch->leans.clear();scratch->ring_copies.clear();scratch->busy=false;
        }
    } scratch_release{scratch};
    scratch->busy=true;
    const uint32_t lean_records=RenderSession::lean_records_setting();
    constexpr uint32_t kLeanEntry=0x80000000u;
    std::vector<LeanDraw>& leans=scratch->leans;
    // lean_records: packet i's entry, kLeanEntry|its index in leans, or (mode 1) its index in draws, which then holds only the other draws.
    std::vector<uint32_t>& entry_of=scratch->entry_of;
    entry_of.assign(lean_records?packets.size():0,0);
    std::vector<std::shared_ptr<Impl::PipelineBundle>> lean_holds;
    if(lean_records!=1)draws.reserve(packets.size());
    if(lean_records)leans.reserve(packets.size());
    // The pass's upload arena: sized for every draw's vertices, indices and the constants of the families that bind them (a draw the shadow skip drops leaves its
    // share unused), rounded up so the pooled arena of this size class is reused as the scene grows a little.
    UploadArena arena;
    stall_mark("initial uploads+bookkeeping");
    uint64_t arena_reserved=0;   // measurement: the arena's capacity, logged against its use at the pass's end
    {
        uint64_t planned=0;
        // Translated packets carry guest memory, the fetch block and three
        // constant blocks per draw; each is small but there can be dozens a
        // frame, and the first run with three translated families filled the
        // arena ("upload arena exhausted"). Reserve them explicitly as well as
        // through the margin.
        uint64_t translated_extra=0,largest_lean=0;
        for(const auto& p:packets) {
            if(p.abi==DrawPacket::Abi::scene_translated_v1) {
                translated_memory_range=std::max<uint64_t>(translated_memory_range,align_up(vertex_bytes(p),256));
                const uint64_t whole=vertex_bytes(p)+p.indices_size()*4+p.fetch_size()*4+
                    p.system_constants.size()*4+(p.vertex_constants.size()+p.pixel_constants.size())*16;
                // native_arena_lean_reserve: a packet the converter cleared for the lean path puts only its indices in the arena; its blocks
                // fall back to the arena only when the translated ring cannot take them with nothing in flight to wait for (one pass past the
                // ring's 64 MB), and the largest such packet's whole payload stays reserved as margin.
                if(impl_->arena_lean_reserve && impl_->translated_lean_path && p.lean_checked && p.lean_decline==0xFF && p.lean_textured) {
                    translated_extra+=align_up(p.indices_size()*4,16);
                    largest_lean=std::max(largest_lean,whole);
                } else translated_extra+=whole;
            }
            // native_arena_lean_reserve: a lean-cleared translated packet is reserved above (its indices), not here.
            if(impl_->arena_lean_reserve && impl_->translated_lean_path && p.abi==DrawPacket::Abi::scene_translated_v1 && p.lean_checked &&
               p.lean_decline==0xFF && p.lean_textured)
                continue;
            planned=align_up(planned,16)+vertex_bytes(p);
            planned=align_up(planned,16)+p.indices_size()*4;
            if(p.abi==DrawPacket::Abi::scene_material_v1)
                planned=align_up(planned,256)+p.pixel_constants.size()*16+(p.shader_controls?p.shader_controls->size()*sizeof(uint32_t):0);
            if(p.vertex_register_image)planned=align_up(planned,256)+p.vertex_constants.size()*16;
            if(p.abi==DrawPacket::Abi::scene_translated_v1) {
                // The guest constant blocks and the fetch block; the guest
                // memory and indices are already counted above.
                planned=align_up(planned,256)+p.system_constants.size()*4+p.vertex_constants.size()*16+
                    p.pixel_constants.size()*16+p.fetch_size()*4;
            }
        }
        translated_extra+=largest_lean*2+(256u<<10);
        // native_translated_set_cache binds the constant blocks with a fixed range (kTranslatedBlockRange) at their dynamic offsets: the
        // arena keeps that much past its last block.
        const uint64_t wanted=align_up(planned+planned/4+translated_extra+kTranslatedBlockRange+translated_memory_range,1u<<20);
        // Measurement: a pass arena the pool could not supply is created (twice: Plume's buffer, then the host-memory placement), and a heavy
        // view's presents stall ~30 ms in this phase (present.csv targets_ms, ~2.5% of presents after the route's warp). Each miss is logged
        // with its size, its time and the pool's state; the arena's use is logged against its reservation at the pass's end.
        const auto rent_started=std::chrono::steady_clock::now();
        bool arena_miss=false;
        arena.buffer=rent_buffer(impl_->buffers,4,wanted,[&] {
            arena_miss=true;
            // CONSTANT usage is for the translated pairs' guest constant blocks,
            // which are uniform buffers; the arena is one pool for the pass.
            auto buffer=device->createBuffer(RenderBufferDesc::VertexBuffer(wanted,RenderHeapType::UPLOAD,
                RenderBufferFlag::INDEX|RenderBufferFlag::STORAGE|RenderBufferFlag::CONSTANT));
            if(impl_->arena_host_memory)
                place_in_host_memory(buffer.get(),VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|VK_BUFFER_USAGE_INDEX_BUFFER_BIT|
                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
            return buffer;});
        arena.vulkan=checked<VulkanBuffer>(arena.buffer);
        arena.capacity=arena.buffer.get_deleter().capacity;
        arena.map();
        if(arena_miss) {
            static std::atomic<uint32_t> logged{0};
            if(logged.fetch_add(1,std::memory_order_relaxed)<400u)
                std::fprintf(stderr,"native arena miss: wanted=%.1f MB took=%.2f ms pool entries=%zu pool=%.1f MB packets=%zu planned=%.1f extra=%.1f\n",
                             double(wanted)/1048576.0,std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-rent_started).count(),
                             impl_->buffers.entries.size(),double(impl_->buffers.bytes)/1048576.0,packets.size(),double(planned)/1048576.0,
                             double(translated_extra)/1048576.0);
        }
        arena_reserved=arena.capacity;
        arena.defer=impl_->parallel_arena && impl_->pass_helpers && impl_->experiment;
        if(arena.defer)arena.deferred.reserve(packets.size()*4);
    }
    stall_mark("arena");
    lap.mark(perf.t_targets);   // the command list, fence, targets and initial-attachment uploads before the first packet
    // native_ring_copy_async: the lean commit's copies into the draw's own ring reservation (its
    // blocks, the packed blocks, its placed guest memory) are recorded instead of made, and handed to the pass helpers every ring_copy_batch
    // packets while this thread goes on with the loop (start() joins the batch before; a helper normally finished it long ago); the last batch
    // is joined before the record chunks start, so before the ring flush and the submit. Exact: a reservation is the pass's own (released only
    // with the pass, so no two copies share a byte) and a source is the packet's bytes (alive and unchanged until the pass returns), so the
    // same bytes reach the same places before the GPU can read them; only the thread and the moment change. Not the resident regions' copies
    // (a slot outlives the pass) and not write_vertices (a composite built in place): those stay in the commit. The guard joins on every way out.
    struct RingCopyJobs {
        PassHelpers* helpers=nullptr;
        std::vector<UploadArena::Copy>* list=nullptr;
        std::atomic<uint64_t>* helped=nullptr;
        std::thread::id presenter;
        size_t started=0,batch=128;
        uint64_t batches=0;
        bool on=false,open=false;
        void add(uint8_t* destination,const void* data,uint64_t bytes) {
            if(!bytes)return;
            if(list->size()==list->capacity() && open) {helpers->join();open=false;}   // the open batch reads the list's storage
            list->push_back({destination,data,bytes});
        }
        void flush() {
            if(!on || list->size()==started)return;
            const UploadArena::Copy* base=list->data()+started;
            const size_t count=list->size()-started;
            started=list->size();
            ++batches;
            std::atomic<uint64_t>* const counter=helped;
            const std::thread::id self=presenter;
            helpers->start(count,16,[base,counter,self](size_t begin,size_t end) {
                for(size_t i=begin;i<end;++i) {
                    if(i+1<end) {   // the next copy's source lines (the converters wrote them on other cores): hints only
                        const auto& next=base[i+1];
                        const uintptr_t first=reinterpret_cast<uintptr_t>(next.data)&~uintptr_t(63);
                        const uintptr_t last=(reinterpret_cast<uintptr_t>(next.data)+std::min<uint64_t>(next.bytes,4096)-1)&~uintptr_t(63);
                        for(uintptr_t line=first;line<=last;line+=64)__builtin_prefetch(reinterpret_cast<const void*>(line));
                    }
                    std::memcpy(base[i].destination,base[i].data,size_t(base[i].bytes));
                }
                if(std::this_thread::get_id()!=self)counter->fetch_add(end-begin,std::memory_order_relaxed);
            });
            open=true;
        }
        void join() {if(open){helpers->join();open=false;}}
        ~RingCopyJobs() {join();}
    } ring_jobs;
    if(impl_->ring_copy_async && impl_->pass_helpers && impl_->pass_helpers->size() && impl_->experiment && !arena.defer &&
       packets.size()>=256 && impl_->translated_lean_path) {
        ring_jobs.on=true;
        ring_jobs.helpers=impl_->pass_helpers.get();
        ring_jobs.list=&scratch->ring_copies;
        ring_jobs.list->clear();
        ring_jobs.list->reserve(packets.size()*6);
        ring_jobs.helped=&impl_->ring_copy_helped;
        ring_jobs.presenter=std::this_thread::get_id();
        ring_jobs.batch=impl_->ring_copy_batch;
    }
    // Packets ahead, fetched while this one is prepared: the packets were built by the conversion threads on other cores and a heavy frame's do
    // not fit the Deck's 4 MB L3, so the preparation's first touch of each packet's fields, texture list, snapshots and blocks was a cache miss
    // chain (the presenter's hottest lines were plain loads of packet fields). Staged so that each level reads only memory
    // the level before brought in: the packet three ahead, the vectors of the one two ahead, the textures' own data of the next. Hints only.
    const bool hot_lines=packet_prefetch_hot_setting();   // native_packet_prefetch_hot: the presenter's per-draw lines only
    const auto prefetch_struct=[hot_lines](const DrawPacket& p) {prefetch_packet(p,hot_lines);};
    const bool skip_lean_textures=lean_texture_prefetch_skip_setting();
    // native_lean_prefetch_fit: a memo-planned lean draw never reads its texture-binding list (the plan was made from the memo), nor its guest
    // memory when that has an identity the resident region holds (most lean draws hit); a miss reads it on demand as before.
    const bool fit_children=impl_->lean_prefetch_fit,resident_vertices=impl_->lean_resident;
    // native_index_heap: a packet whose indices the heap copy will stand for (the commit's test): its index bytes are never read.
    const uint32_t heap_generation=impl_->index_heap_generation;
    const auto heap_bound=[heap_generation](const DrawPacket& p) {
        return heap_generation && p.indices_view && p.indices_view==p.indices_heap_view && p.indices_heap_generation==heap_generation;
    };
    // native_block_heap: a packet whose guest blocks the heap copy will stand for (the commit's test, less the size check): those blocks are
    // never read here, the system block only when a writer changed it after the copy.
    const uint32_t blocks_generation=impl_->block_heap_verify?0u:impl_->block_heap_generation;
    const auto blocks_bound=[blocks_generation](const DrawPacket& p) {
        return blocks_generation && p.lean_heap.bytes && p.lean_heap.generation==blocks_generation;
    };
    // copies_deferred (native_ring_copy_async): a draw planned for the lean path whose block copies the pass helpers make - this thread does
    // not read its blocks, nor its guest memory when that is placed (not resident, not built in place), so their lines are left to the helpers.
    const auto prefetch_children=[skip_lean_textures,fit_children,resident_vertices,heap_bound,blocks_bound](const DrawPacket& p,bool copies_deferred) {
        const char* textures=reinterpret_cast<const char*>(p.textures.data());
        const bool from_memo=lean_planned_from_memo(p);
        if(!(skip_lean_textures && from_memo))
            for(size_t line=0;line<p.textures.size()*sizeof(TexturePacket);line+=64)__builtin_prefetch(textures+line);
        const bool fit=fit_children && from_memo;
        if(!fit)__builtin_prefetch(p.texture_bindings.data());
        if(copies_deferred) {
            if(resident_vertices && p.vertices_identity) {if(!fit)__builtin_prefetch(p.vertices.data());}
            else if(p.deferred_vertices)__builtin_prefetch(p.vertices.data());
            if(!heap_bound(p))__builtin_prefetch(p.indices_data());
            return;
        }
        if(!blocks_bound(p)) {
            __builtin_prefetch(p.system_constants.data());
            __builtin_prefetch(p.vertex_constants.data());__builtin_prefetch(p.pixel_constants.data());
            __builtin_prefetch(p.fetch_data());
        } else if(p.lean_heap.system_writes!=p.system_writes)__builtin_prefetch(p.system_constants.data());
        if(!(fit && resident_vertices && p.vertices_identity))__builtin_prefetch(p.vertices.data());
        if(!heap_bound(p))__builtin_prefetch(p.indices_data());
    };
    // native_block_prefetch: every line of what a translated draw copies into the ring and the arena - its system, vertex, pixel and fetch
    // blocks (or the packed buffer), its indices when they are not resident, its guest memory when it has no identity - where
    // prefetch_children brings in only each block's first line. The copies' memmove was a large share of a heavy Deck frame (the ring
    // blocks and the arena's indices), mostly loads of lines the converters wrote on other cores and the L3 no longer holds. A resident index copy found through the decode (native_index_resident_slot) fetches the decode's slot line
    // instead. Hints only: nothing read or written changes.
    const auto prefetch_span=[](const void* data,size_t bytes) -> uint64_t {
        if(!data || !bytes)return 0;
        const uintptr_t first=reinterpret_cast<uintptr_t>(data)&~uintptr_t(63);
        const uintptr_t last=(reinterpret_cast<uintptr_t>(data)+std::min<size_t>(bytes,16384)-1)&~uintptr_t(63);   // a 16 KB cap a block
        uint64_t lines=0;
        for(uintptr_t line=first+64;line<=last;line+=64,++lines)__builtin_prefetch(reinterpret_cast<const void*>(line));   // line 0: prefetch_children's
        return lines;
    };
    const auto prefetch_blocks=[&](const DrawPacket& p,bool copies_deferred) {
        if(p.abi!=DrawPacket::Abi::scene_translated_v1)return;
        auto& counts=*impl_;
        uint64_t lines=0;
        if(copies_deferred) {}   // native_ring_copy_async: the blocks are the helpers' to read (prefetch_children's note)
        else if(blocks_bound(p)) {
            if(p.lean_heap.system_writes!=p.system_writes)lines+=prefetch_span(p.system_constants.data(),p.system_constants.size()*4);
        } else if(!p.lean_blocks.empty())lines+=prefetch_span(p.lean_blocks.data(),p.lean_blocks.size());
        else {
            // native_template_presenter_state=1: a template's draw mostly binds its resident system block and reads only the line(s) of
            // its param-gen words (the block's first line is prefetch_children's).
            if(counts.template_system && counts.template_state==1 && p.template_state.value && !p.chain_op) {
                const auto* block=reinterpret_cast<const char*>(p.system_constants.data());
                const size_t bytes=p.system_constants.size()*4;
                for(const int32_t offset:{p.param_gen_scale_offset_x,p.param_gen_scale_offset_y})
                    if(offset>=0 && size_t(offset)+4<=bytes)__builtin_prefetch(block+offset);
            } else
            lines+=prefetch_span(p.system_constants.data(),p.system_constants.size()*4);
            lines+=prefetch_span(p.vertex_constants.data(),p.vertex_constants.size()*16);
            lines+=prefetch_span(p.pixel_constants.data(),p.pixel_constants.size()*16);
            // native_template_fetch_blocks=1: a template's block is bound from its resident copy (mode 2 still copies it).
            if(!((counts.fetch_resident || counts.template_fetch==1) && p.fetch_block))lines+=prefetch_span(p.fetch_data(),p.fetch_size()*4);
        }
        if(heap_bound(p)) {}   // native_index_heap: bound from the decode's copy, never read here
        else if(!(counts.lean_resident_indices && p.indices_identity))lines+=prefetch_span(p.indices_data(),p.indices_size()*4);
        else if(counts.index_resident_slot && p.indices_view && p.indices_source) {
            __builtin_prefetch(&static_cast<const TitleSceneIndices*>(p.indices_source.get())->resident);
            ++counts.block_prefetch_slots;
        }
        if(!(counts.lean_resident && p.vertices_identity) && !p.deferred_vertices && !copies_deferred)lines+=prefetch_span(p.vertices.data(),p.vertices.size());
        counts.block_prefetch_lines+=lines;
        if((++counts.block_prefetch_packets&0x1FFFFu)==0)
            std::fprintf(stderr,"native block prefetch: ahead=%u packets=%llu lines=%llu (%.1f a packet) index slots=%llu\n",counts.block_prefetch,
                         (unsigned long long)counts.block_prefetch_packets,(unsigned long long)counts.block_prefetch_lines,
                         double(counts.block_prefetch_lines)/double(counts.block_prefetch_packets),(unsigned long long)counts.block_prefetch_slots);
    };
    const uint32_t blocks_ahead=impl_->block_prefetch;
    const auto prefetch_textures=[](const DrawPacket& p) {
        for(const auto& t:p.textures) {
            if(t.shared_rgba)__builtin_prefetch(t.shared_rgba.get());
            __builtin_prefetch(t.mips.data());
        }
    };
    for(size_t i=0;i<3 && i<packets.size();++i)prefetch_struct(packets[i]);
    for(size_t i=0;i<2 && i<packets.size();++i)prefetch_children(packets[i],false);
    for(size_t i=0;blocks_ahead && i<blocks_ahead && i<packets.size();++i)prefetch_blocks(packets[i],false);
    if(!packets.empty())prefetch_textures(packets[0]);
    // native_translated_lean_path: the preparation of a translated draw whose binding memo holds a valid persistent set and whose pipeline the
    // session already made - most of a heavy frame's scene draws. What the full preparation does for such a draw, and nothing
    // else: its indices into the pass arena, the memo hit's effects (resident use, the pass's shared-image list, counters), its seven guest
    // blocks into the translated ring in the same order and sizes, the memo's set with the blocks' dynamic offsets, and the pipeline its state
    // names. Every condition is checked before any of that, so a declined draw takes the full preparation exactly as before.
    // Measurement: why translated draws decline the lean path, by reason, logged with the binding memo's line.
    const auto decline=[&](uint32_t reason) {impl_->lean_decline_reasons[reason].fetch_add(1,std::memory_order_relaxed);return false;};
    bool registering_plans=true;   // false while the pass helpers make plans (they only read the session's maps)
    const auto plan_lean=[&](const DrawPacket& packet,LeanPlan& plan) -> bool {
        plan.ok=false;plan.pre_ok=false;plan.pre_planned=false;
        if(!impl_->translated_lean_path || packet.abi!=DrawPacket::Abi::scene_translated_v1 || !impl_->translated_set_cache ||
           impl_->resident_guest_memory || impl_->index16 || impl_->pair_texture_trace)
            return false;
        if(packet.lean_checked) {
            // native_lean_flags: the converter's checks; only the cascades' session images (per frame) are looked at here.
            if(packet.lean_decline==0)return decline(0);
            if(!packet.lean_textured && !impl_->lean_untextured)return decline(1);
            if(packet.lean_decline!=0xFF)return decline(packet.lean_decline);
            for(uint32_t mask=packet.lean_cascades;mask;mask&=mask-1) {
                const size_t i=size_t(std::countr_zero(mask));
                if(!impl_->session_cascade(packet,packet.texture_bindings[i]))return decline(3);
            }
        } else {
        if(packet.native_depth_texture>=0)return decline(0);
        if(packet.textures.empty() && !impl_->lean_untextured)return decline(1);
        if(vertex_bytes(packet)>Impl::kRingMemoryRange)return decline(2);
        for(size_t i=0;i<packet.textures.size();++i) {
            const auto& t=packet.textures[i];
            if(t.format==TexturePacket::Format::d24fs8_bits) {
                // A cascade only as a session image (native_persistent_cascades).
                if(!Impl::cascade_texture(t) || i>=packet.texture_bindings.size() || !impl_->session_cascade(packet,packet.texture_bindings[i]))
                    return decline(3);
                continue;
            }
            if(!t.shared_rgba)return decline(4);   // no frame-owned image
        }
        }
        const size_t system_bytes=packet.system_constants.size()*4,vertex_bytes=packet.vertex_constants.size()*16,
                     pixel_bytes=packet.pixel_constants.size()*16,fetch_bytes=packet.fetch_size()*4;
        if(!packet.lean_checked && std::max({system_bytes,vertex_bytes,pixel_bytes,fetch_bytes})>kTranslatedBlockRange)return decline(5);
        // native_lean_binding_ids: the memo the packet's interned binding id last named, if it is still valid for this draw (the id fixes every
        // field the search below compares, except the cascades' session images, checked here).
        const auto id_memo_valid=[&](Impl::BindingMemo* m) -> bool {
            // native_lean_memo_summary: a memo without cascades passes the loop below untouched, so its counts stand in for the walk
            // (the size and the textures' lines are not read).
            const bool summary=impl_->memo_summary_usable(*m);
            bool valid=!impl_->memo_stale(*m) && m->resolve_epoch==impl_->resolve_epoch &&
                (summary?size_t(m->summary_textures):m->textures.size())==packet.textures.size();
            if(!summary)
                for(size_t i=0;i<m->textures.size() && valid;++i)
                    if(m->textures[i].cascade>=0)valid=impl_->memo_cascade_matches(m->textures[i],packet,packet.textures[i]);
            return valid;
        };
        // native_template_presenter_state (B1): the template's state, if it was made for this template in this session; then its memo under
        // the id path's stamps (the same interned id and generation, the same memo table) and the id path's validity check, and its bundle
        // under pipeline_by_id's (the same pipeline id and generation, cache generation and live words).
        const TemplatePresenterState* tstate=nullptr;
        if(impl_->template_state && packet.template_state.value) {
            const auto* s=template_presenter_state(packet.template_state.value);
            if(s->session==impl_->session_serial && s->owner==s->owners.load(std::memory_order_relaxed))tstate=s;
        }
        const bool tstate_verify=impl_->template_state==2;
        Impl::BindingMemo* by_state=nullptr;
        if(tstate && tstate->memo && packet.lean_binding_id && tstate->binding_id==packet.lean_binding_id &&
           tstate->binding_generation==packet.lean_binding_generation && tstate->memo_generation==impl_->binding_memo_generation) {
            auto* m=static_cast<Impl::BindingMemo*>(tstate->memo);
            if(id_memo_valid(m))by_state=m;
        }
        const auto tstate_differs=[&](const char* part,const void* state_value,const void* today) {
            const uint64_t differ=impl_->tstate_differ.fetch_add(1,std::memory_order_relaxed);
            if(differ<8u)
                std::fprintf(stderr,"native template presenter state verify: differs part=%s draw=%llu state=%u binding=%08X/%u pipeline=%08X/%u "
                                    "state_value=%p today=%p checked=%llu\n",part,(unsigned long long)packet.draw_id,packet.template_state.value,
                             packet.lean_binding_id,packet.lean_binding_generation,packet.lean_pipeline_id,packet.lean_pipeline_generation,
                             state_value,today,(unsigned long long)impl_->tstate_checked.load(std::memory_order_relaxed));
        };
        // Mode 2: today's lookup declined where the state had an answer.
        const auto tstate_declined=[&](const char* part,const void* state_value) {
            if(!tstate_verify || !state_value)return;
            impl_->tstate_checked.fetch_add(1,std::memory_order_relaxed);
            tstate_differs(part,state_value,nullptr);
        };
        Impl::BindingMemo* memo=nullptr;
        const uint32_t id_mode=RenderSession::lean_binding_ids_setting();
        if(by_state && !tstate_verify)memo=by_state;
        else {
        if(id_mode && packet.lean_binding_id) {
            const auto found=impl_->memo_by_binding.find(packet.lean_binding_id);
            if(found!=impl_->memo_by_binding.end() && found->second.id_generation==packet.lean_binding_generation &&
               found->second.memo_generation==impl_->binding_memo_generation) {
                auto* m=found->second.memo;
                if(id_memo_valid(m))memo=m;
            }
            (memo?impl_->lean_id_hits:impl_->lean_id_misses).fetch_add(1,std::memory_order_relaxed);
        }
        Impl::BindingMemo* const by_id=memo;
        if(!memo || id_mode==2) {
        memo=nullptr;
        // The memo, found exactly as the full preparation finds it.
        uint64_t memo_key=packet.pixel_shader.spirv_digest*0x9E3779B97F4A7C15ull^packet.pixel_shader.spirv.size();
        const auto mix=[&](uint64_t value) {memo_key=(memo_key^value)*0xFF51AFD7ED558CCDull;memo_key^=memo_key>>32;};
        for(const uint32_t binding:packet.texture_bindings)mix(binding);
        std::array<std::array<uint32_t,6>,32> sampler_states;
        if(packet.textures.size()>sampler_states.size()) {tstate_declined("memo",by_state);return decline(6);}
        for(size_t i=0;i<packet.textures.size();++i) {
            const auto& t=packet.textures[i];
            sampler_states[i]=memo_sampler_state(t);
            if(Impl::cascade_texture(t))mix(Impl::cascade_key(*impl_->session_cascade(packet,packet.texture_bindings[i])));
            else mix(uint64_t(reinterpret_cast<uintptr_t>(t.shared_rgba.get())));
            for(const uint32_t value:sampler_states[i])mix(value);
        }
        const auto bucket=impl_->binding_memos.find(memo_key);
        if(bucket==impl_->binding_memos.end()) {tstate_declined("memo",by_state);return decline(7);}
        for(auto& m:bucket->second) {
            if(impl_->memo_stale(m) || m.resolve_epoch!=impl_->resolve_epoch)continue;
            if(m.digest!=packet.pixel_shader.spirv_digest || m.spirv_size!=packet.pixel_shader.spirv.size() ||
               m.texture_bindings!=packet.texture_bindings || m.textures.size()!=packet.textures.size())continue;
            bool same=true;
            for(size_t i=0;i<m.textures.size() && same;++i) {
                const auto& e=m.textures[i];const auto& t=packet.textures[i];
                if(e.cascade>=0) {same=impl_->memo_cascade_matches(e,packet,t);continue;}
                same=e.snapshot==t.shared_rgba.get() && e.width==t.width && e.height==t.height && e.row_bytes==t.row_bytes &&
                     e.format==uint32_t(t.format) && e.dimension==uint32_t(t.dimension) && e.guest_address==t.guest_address &&
                     e.sampler_state==sampler_states[i] && e.mips==t.mips;
            }
            if(same) {memo=&m;break;}
        }
        if(id_mode==2 && by_id) {
            // native_lean_binding_ids=2: the id's memo against the full search's.
            impl_->lean_id_checked.fetch_add(1,std::memory_order_relaxed);
            if(memo!=by_id && impl_->lean_id_differ.fetch_add(1,std::memory_order_relaxed)<8u)
                std::fprintf(stderr,"native lean binding id: id %08X named another memo than the search found (%p against %p)\n",
                             packet.lean_binding_id,static_cast<void*>(by_id),static_cast<void*>(memo));
        }
        }
        if(tstate_verify && by_state) {
            // native_template_presenter_state=2: the state's memo against today's (which is the one used; its set follows from it).
            impl_->tstate_checked.fetch_add(1,std::memory_order_relaxed);
            if(memo!=by_state)tstate_differs(memo && memo->set==by_state->set?"memo (same set)":"memo and set",by_state,memo);
        }
        }
        if(!memo)return decline(8);
        if(!memo->set)return decline(9);
        if(memo->set_resident || !impl_->memo_set_live(*memo))return decline(10);
        // native_lean_pipeline_ids: the bundle the packet's pipeline id and the composer's live words last named; otherwise the full lookup,
        // whose result is recorded under the id (not from the pass helpers: plans made there only read).
        std::shared_ptr<Impl::PipelineBundle> bundle;
        const uint32_t pipeline_mode=RenderSession::lean_pipeline_ids_setting();
        const bool pipeline_id=pipeline_mode && packet.lean_pipeline_id;
        std::array<uint32_t,4> live{};
        uint64_t pipeline_key=0;
        // native_template_presenter_state: the state's bundle, under pipeline_by_id's stamps.
        std::shared_ptr<Impl::PipelineBundle> bundle_by_state;
        if(tstate && packet.lean_pipeline_id && tstate->pipeline_id==packet.lean_pipeline_id &&
           tstate->pipeline_generation==packet.lean_pipeline_generation &&
           tstate->pipeline_cache_generation==impl_->translated_pipeline_generation && tstate->live==lean_live_words(packet))
            bundle_by_state=std::static_pointer_cast<Impl::PipelineBundle>(tstate->bundle.lock());
        if(bundle_by_state && !tstate_verify)bundle=bundle_by_state;
        else {
        if(pipeline_id) {
            live=lean_live_words(packet);
            pipeline_key=uint64_t(packet.lean_pipeline_id)<<32|uint32_t((uint64_t(live[0])*0x9E3779B1u)^live[1]^(uint64_t(live[2])<<7)^(uint64_t(live[3])<<13));
            if(const auto found=impl_->pipeline_by_id.find(pipeline_key);found!=impl_->pipeline_by_id.end() &&
               found->second.id_generation==packet.lean_pipeline_generation &&
               found->second.cache_generation==impl_->translated_pipeline_generation && found->second.live==live)
                bundle=found->second.bundle;
            (bundle?impl_->lean_pipeline_hits:impl_->lean_pipeline_misses).fetch_add(1,std::memory_order_relaxed);
        }
        if(!bundle || pipeline_mode==2) {
            const auto by_id=bundle;
            bundle.reset();
            const auto words=translated_pipeline_words(packet);
            const auto pipelines=impl_->translated_pipelines.find(translated_pipeline_hash(packet,words));
            if(pipelines==impl_->translated_pipelines.end()) {tstate_declined("bundle",bundle_by_state.get());return decline(11);}
            for(const auto& [known,cached]:pipelines->second)
                if(translated_pipeline_matches(known,packet,words)) {bundle=cached;break;}
            if(!bundle) {tstate_declined("bundle",bundle_by_state.get());return decline(12);}
            if(by_id && by_id!=bundle && impl_->lean_pipeline_differ.fetch_add(1,std::memory_order_relaxed)<8u)
                std::fprintf(stderr,"native lean pipeline id: id %08X named another pipeline than the lookup found\n",packet.lean_pipeline_id);
            if(pipeline_id && !by_id && registering_plans)
                impl_->pipeline_by_id[pipeline_key]={bundle,packet.lean_pipeline_generation,impl_->translated_pipeline_generation,live};
        }
        if(tstate_verify && bundle_by_state) {
            // native_template_presenter_state=2: the state's bundle against today's lookup (which is the one used).
            impl_->tstate_checked.fetch_add(1,std::memory_order_relaxed);
            if(bundle!=bundle_by_state)tstate_differs("bundle",bundle_by_state.get(),bundle.get());
        }
        }
        plan.total=align_up(system_bytes,256)+align_up(vertex_bytes,256)+align_up(pixel_bytes,256)+256+align_up(fetch_bytes,256)+
            align_up(::thps::native_renderer::vertex_bytes(packet),256);
        // native_lean_packed_blocks: the converter's packed buffer, used only when its layout is the one these block sizes give (the same total).
        plan.packed=!packet.lean_blocks.empty() &&
            packet.lean_blocks.size()==lean_block_layout(system_bytes,vertex_bytes,pixel_bytes,fetch_bytes).total;
        plan.state_memo=memo==by_state && by_state && !tstate_verify;
        plan.state_bundle=bundle_by_state && bundle==bundle_by_state && !tstate_verify;
        plan.pipeline_generation=impl_->translated_pipeline_generation;
        plan.memo=memo;plan.bundle=std::move(bundle);plan.generation=impl_->binding_memo_generation;
        plan.ok=true;
        return true;
    };
    // native_lean_pre: the packet-only part of a planned lean draw's commit (LeanPlan::Pre), made on the pass
    // helpers while the loop runs (PrepJob), or remade in the commit (mode 2's reference). Reads only what the loop does not change: the
    // packet, the plan's memo (its textures and summary are final once made; the memo table's clear at its limit finishes the job first) and
    // bundle, and the pass's index heap generation. Never throws (a helper body must not): a bundle whose layout is not Vulkan's leaves pre_ok
    // false. The resident lookup is prep_resident's, with the plans.
    const uint32_t lean_pre_mode=(impl_->lean_pre && impl_->experiment)?impl_->lean_pre:0u;
    const uint32_t pre_index_heap_generation=impl_->index_heap_generation;
    const auto prep_lean=[&](const DrawPacket& packet,LeanPlan& plan,LeanPlan::Pre& pre) -> bool {
        auto* vk_layout=dynamic_cast<VulkanPipelineLayout*>(plan.bundle->layout.get());
        if(!vk_layout || !vk_layout->vk)return false;
        pre.draw=LeanDraw{};
        pre.draw.layout=plan.bundle->layout.get();pre.draw.pipeline=plan.bundle->pipeline.get();pre.draw.vk_layout=vk_layout->vk;
        pre.draw.viewport=packet.viewport;pre.draw.scissor=packet.scissor;pre.draw.index_count=uint32_t(packet.indices_size());
        pre.draw.frame=packet.frame_id;pre.draw.order=packet.draw_id;pre.draw.generation=packet.resource_generation;
        pre.draw.ticket=ExecutionLedger::ticket_id(packet);
        pre.system=packet.system_constants.data();pre.vertex=packet.vertex_constants.data();pre.pixel=packet.pixel_constants.data();
        pre.fetch=packet.fetch_data();pre.vertices=packet.vertices.data();pre.indices=packet.indices_data();
        pre.bool_loop=packet.shader_controls?static_cast<const void*>(packet.shader_controls->data()):nullptr;
        pre.system_bytes=uint32_t(packet.system_constants.size()*4);pre.vertex_bytes=uint32_t(packet.vertex_constants.size()*16);
        pre.pixel_bytes=uint32_t(packet.pixel_constants.size()*16);pre.fetch_bytes=uint32_t(packet.fetch_size()*4);
        pre.vbytes=::thps::native_renderer::vertex_bytes(packet);
        pre.deferred_vertices=packet.deferred_vertices;
        pre.heap_index=pre_index_heap_generation && packet.indices_view && packet.indices_view==packet.indices_heap_view &&
            packet.indices_heap_generation==pre_index_heap_generation;
        pre.heap_index_offset=pre.heap_index?packet.indices_heap_offset:0;
        pre.indices_unviewed=packet.indices_view==nullptr;
        pre.cascades=0;pre.plain=0;pre.cascade={};
        // A summarized memo without cascades: its counts are what the walk below would find.
        if(plan.memo->summarized && plan.memo->summary_cascades==0) {pre.plain=plan.memo->summary_textures;return true;}
        const auto& textures=plan.memo->textures;
        for(const auto& m:textures) {
            if(m.cascade<0) {++pre.plain;continue;}
            if(pre.cascades==pre.cascade.size()) {pre.cascades=kPreNoList;break;}
            pre.cascade[pre.cascades++]={m.cascade,m.binding,m.bound!=nullptr,m.resolved};
        }
        return true;
    };
    // The resident lookup, with the plan (the loop changes the table, so it is not read while the loop runs).
    const auto prep_resident=[&](const DrawPacket& packet,LeanPlan::Pre& pre) {
        pre.vertices_identity=packet.vertices_identity;
        pre.resident_hit=false;pre.resident_offset=0;pre.resident_epochs={};
        if(impl_->lean_resident && impl_->resident_table==1 && packet.vertices_identity) {
            auto& r=impl_->lean_resident_memory;
            pre.resident_epochs=r.memory.epoch;
            if(const auto* slot=r.table.find(packet.vertices_identity)) {pre.resident_hit=true;pre.resident_offset=slot->offset;}
        }
    };
    // Mode 2: the fields of two results that differ (null when none).
    const auto pre_differs=[](const LeanPlan::Pre& a,const LeanPlan::Pre& b) -> const char* {
        const auto& x=a.draw;const auto& y=b.draw;
        if(x.layout!=y.layout || x.pipeline!=y.pipeline || x.vk_layout!=y.vk_layout)return "pipeline";
        if(x.viewport!=y.viewport || x.scissor!=y.scissor || x.index_count!=y.index_count)return "viewport/scissor/count";
        if(x.frame!=y.frame || x.order!=y.order || x.generation!=y.generation || x.ticket!=y.ticket)return "ids";
        if(a.system!=b.system || a.vertex!=b.vertex || a.pixel!=b.pixel || a.fetch!=b.fetch || a.vertices!=b.vertices || a.indices!=b.indices ||
           a.bool_loop!=b.bool_loop)return "sources";
        if(a.system_bytes!=b.system_bytes || a.vertex_bytes!=b.vertex_bytes || a.pixel_bytes!=b.pixel_bytes || a.fetch_bytes!=b.fetch_bytes ||
           a.vbytes!=b.vbytes || a.deferred_vertices!=b.deferred_vertices)return "sizes";
        if(a.vertices_identity!=b.vertices_identity || a.heap_index!=b.heap_index || a.heap_index_offset!=b.heap_index_offset ||
           a.indices_unviewed!=b.indices_unviewed)return "identity/index heap";
        if(a.cascades!=b.cascades || a.plain!=b.plain)return "memo counts";
        for(size_t i=0;a.cascades!=kPreNoList && i<a.cascades;++i) {
            const auto& c=a.cascade[i];const auto& d=b.cascade[i];
            if(c.cascade!=d.cascade || c.binding!=d.binding || c.bound!=d.bound || c.resolved!=d.resolved)return "cascades";
        }
        return nullptr;
    };
    // The pass's plans: a view of the scratch's (native_pass_scratch_reuse: kept from earlier passes, so the view is this pass's length - a kept
    // plan's stale fields are never read, as plan_lean clears ok first and sets every other field before it sets ok).
    std::span<LeanPlan> lean_plans;
    if(impl_->translated_lean_path && impl_->parallel_lean && impl_->pass_helpers && impl_->experiment && packets.size()>64 &&
       !(pass_is_shadow && RenderSession::shadow_preplan_skip_setting())) {
        if(scratch->plans.size()<packets.size())scratch->plans.resize(packets.size());
        scratch->plans_used=packets.size();
        lean_plans=std::span<LeanPlan>(scratch->plans.data(),packets.size());
        registering_plans=false;
        impl_->pass_helpers->parallel_for(packets.size(),32,[&](size_t begin,size_t end) {
            for(size_t i=begin;i<end;++i)
                if(plan_lean(packets[i],lean_plans[i]) && lean_pre_mode) {   // native_lean_pre: the resident lookup here, the rest in PrepJob
                    auto& plan=lean_plans[i];
                    plan.pre_planned=true;plan.pre_ok=false;
                    prep_resident(packets[i],plan.pre);
                }
        });
        registering_plans=true;
    }
    // native_lean_pre: the packet-only parts are made on the pass helpers while the loop runs, in chunks of kPrepGrain packets claimed in
    // order from one counter. The loop needs a draw's chunk done before its commit reads it: it waits for it, running unclaimed chunks itself
    // meanwhile, so a descheduled helper costs it no more than the work. The helpers are released (joined) before anything else is handed
    // to them - the ring copies' batches wait until every chunk is done - and on every way out.
    static constexpr size_t kPrepGrain=32;   // native_lean_pre: packets a chunk
    struct PrepJob {
        PassHelpers* helpers=nullptr;
        std::function<void(size_t)> run;
        size_t chunks=0;
        std::unique_ptr<std::atomic<uint8_t>[]> done;
        std::atomic<size_t> next{0},finished{0};
        bool open=false;
        void work() {
            for(;;) {
                const size_t c=next.fetch_add(1,std::memory_order_relaxed);
                if(c>=chunks)return;
                run(c);
                done[c].store(1,std::memory_order_release);
                finished.fetch_add(1,std::memory_order_acq_rel);
            }
        }
        // Whether the chunk of packet `at` is done, running unclaimed chunks (in order) until it is or none is left to claim; false when a
        // helper still has it (descheduled, say): the commit then reads the packet as without native_lean_pre, never waiting on a helper.
        bool ready(size_t at) {
            const size_t c=at/kPrepGrain;
            if(c>=chunks)return false;
            while(!done[c].load(std::memory_order_acquire)) {
                if(next.load(std::memory_order_relaxed)>=chunks)return done[c].load(std::memory_order_acquire)!=0;
                const size_t mine=next.fetch_add(1,std::memory_order_relaxed);
                if(mine>=chunks)continue;
                run(mine);done[mine].store(1,std::memory_order_release);finished.fetch_add(1,std::memory_order_acq_rel);
            }
            return true;
        }
        uint64_t not_ready=0;   // commits that found their chunk still on a helper
        // Whether the helpers are free for another job: joined once every chunk is done.
        bool release() {
            if(!open)return true;
            if(finished.load(std::memory_order_acquire)!=chunks)return false;
            helpers->join();open=false;
            return true;
        }
        void finish() {   // every chunk, then the helpers joined
            if(!open)return;
            work();
            while(finished.load(std::memory_order_acquire)!=chunks)__builtin_ia32_pause();
            helpers->join();open=false;
        }
        ~PrepJob() {   // a way out by an exception: no chunk is started any more, the ones running are waited for
            if(!open)return;
            next.store(chunks,std::memory_order_relaxed);
            helpers->join();
        }
    } prep_job;
    if(lean_pre_mode && !lean_plans.empty()) {
        prep_job.helpers=impl_->pass_helpers.get();
        prep_job.chunks=(lean_plans.size()+kPrepGrain-1)/kPrepGrain;
        prep_job.done=std::make_unique<std::atomic<uint8_t>[]>(prep_job.chunks);
        for(size_t c=0;c<prep_job.chunks;++c)prep_job.done[c].store(0,std::memory_order_relaxed);
        prep_job.run=[&](size_t c) {
            uint64_t made=0,refused=0;
            const size_t end=std::min(lean_plans.size(),(c+1)*kPrepGrain);
            for(size_t i=c*kPrepGrain;i<end;++i) {
                auto& plan=lean_plans[i];
                if(!plan.pre_planned)continue;
                plan.pre_ok=prep_lean(packets[i],plan,plan.pre);
                ++(plan.pre_ok?made:refused);
            }
            if(made)impl_->lean_pre_made.fetch_add(made,std::memory_order_relaxed);
            if(refused)impl_->lean_pre_refused.fetch_add(refused,std::memory_order_relaxed);
        };
        PrepJob* const job=&prep_job;
        prep_job.helpers->start(prep_job.helpers->size()+1,1,[job](size_t,size_t) {job->work();});
        prep_job.open=true;
    }
    if(lean_records==1) {
        size_t unplanned=0;
        for(const auto& plan:lean_plans)unplanned+=!plan.ok;
        draws.reserve(lean_plans.empty()?packets.size():unplanned+64);
    }
    // native_lean_block_reuse: the last system, bool/loop and fetch block this pass placed, so a draw whose block is the same bytes binds that
    // copy instead of writing another into the write-combined ring (consecutive draws mostly share them).
    struct LastBlock {uint32_t offset=UINT32_MAX;size_t bytes=0;std::array<uint8_t,768> copy;};
    LastBlock last_system,last_bool_loop,last_fetch;
    const bool reuse_blocks=impl_->lean_block_reuse;
    const bool index_heap_on=impl_->index_heap_generation!=0;   // native_index_heap
    const bool block_heap_on=impl_->block_heap_generation!=0;   // native_block_heap
    const auto lean_translated=[&](const DrawPacket& packet,size_t at) -> bool {
        LeanPlan local;
        LeanPlan* planned=at<lean_plans.size()?&lean_plans[at]:nullptr;
        // A plan made before the loop holds if the memo it names is still in place and still valid (the loop may have retired resident
        // textures, met a resolve, retired sets or cleared the memos since); otherwise the plan is made here.
        if(planned && planned->ok && planned->generation==impl_->binding_memo_generation && !impl_->memo_stale(*planned->memo) &&
           planned->memo->resolve_epoch==impl_->resolve_epoch && impl_->memo_set_live(*planned->memo)) {
        } else if(planned && !planned->ok && planned->generation==0) {
            if(!plan_lean(packet,local))return false;   // a plan made before the loop declined: re-checked here, as the loop may have filled the memo
            planned=&local;
        } else {
            if(!plan_lean(packet,local))return false;
            planned=&local;
        }
        auto& plan=*planned;
        Impl::BindingMemo* memo=plan.memo;
        // native_lean_pre: the plan made before the loop holds, so its pre-made part is this draw's (mode 2: remade here from the packet, compared,
        // and the remade one used). Without one the commit reads the packet as before.
        const LeanPlan::Pre* pre=nullptr;
        LeanPlan::Pre remade;
        bool pre_ready_here=false;
        if(lean_pre_mode && planned!=&local && plan.pre_planned) {
            pre_ready_here=prep_job.ready(at);
            if(!pre_ready_here)++prep_job.not_ready;
        }
        if(pre_ready_here && plan.pre_ok) {
            if(lean_pre_mode==1)pre=&plan.pre;
            else if(prep_lean(packet,plan,remade)) {
                remade.vertices_identity=packet.vertices_identity;
                ++impl_->lean_pre_checked;
                if(const char* part=pre_differs(plan.pre,remade);part && ++impl_->lean_pre_differ<=16u)
                    std::fprintf(stderr,"native lean pre: differs part=%s draw=%llu checked=%llu\n",part,(unsigned long long)packet.draw_id,
                                 (unsigned long long)impl_->lean_pre_checked);
                pre=&remade;
            }
            if(pre)++impl_->lean_pre_used;
            if(((impl_->lean_pre_used)&0x3FFFFu)==0 && pre)
                std::fprintf(stderr,"native lean pre: mode=%u used=%llu made=%llu refused=%llu not ready=%llu resident hits=%llu stale=%llu | verify checked=%llu "
                                    "differ=%llu resident checked=%llu differ=%llu\n",lean_pre_mode,(unsigned long long)impl_->lean_pre_used,
                             (unsigned long long)impl_->lean_pre_made.load(std::memory_order_relaxed),
                             (unsigned long long)impl_->lean_pre_refused.load(std::memory_order_relaxed),
                             (unsigned long long)impl_->lean_pre_not_ready,(unsigned long long)impl_->lean_pre_resident_hits,(unsigned long long)impl_->lean_pre_resident_stale,
                             (unsigned long long)impl_->lean_pre_checked,(unsigned long long)impl_->lean_pre_differ,
                             (unsigned long long)impl_->lean_pre_resident_checked,(unsigned long long)impl_->lean_pre_resident_differ);
        }
        const size_t system_bytes=pre?pre->system_bytes:packet.system_constants.size()*4,vertex_bytes=pre?pre->vertex_bytes:packet.vertex_constants.size()*16,
                     pixel_bytes=pre?pre->pixel_bytes:packet.pixel_constants.size()*16,fetch_bytes=pre?pre->fetch_bytes:packet.fetch_size()*4;
        const size_t index_count=pre?size_t(pre->draw.index_count):packet.indices_size();
        // native_block_heap: the heap copy's test (below); a draw bound from it reserves ring space only for its system block (copied when
        // a writer changed it) and its guest memory.
        const auto& heap_block=packet.lean_heap;
        const bool heap_blocks=block_heap_on && heap_block.bytes && heap_block.generation==impl_->block_heap_generation &&
            heap_block.sizes[0]==system_bytes && heap_block.sizes[1]==vertex_bytes && heap_block.sizes[2]==pixel_bytes &&
            heap_block.sizes[3]==fetch_bytes;
        const auto ring_base=impl_->ring_reserve(heap_blocks && !impl_->block_heap_verify?
            align_up(system_bytes,256)+align_up(::thps::native_renderer::vertex_bytes(packet),256):plan.total);
        if(!ring_base)return false;
        // From here the draw is this path's.
        // native_template_presenter_state (B1): the template's state takes what this draw resolved - the plan's memo and bundle, under the
        // stamps they were found under - where they did not come from it; a state last made for another session or owner starts afresh.
        TemplatePresenterState* tstate=nullptr;
        if(impl_->template_state && packet.template_state.value) {
            tstate=template_presenter_state(packet.template_state.value);
            const uint32_t owners=tstate->owners.load(std::memory_order_relaxed);
            if(tstate->session!=impl_->session_serial || tstate->owner!=owners) {
                tstate->session=impl_->session_serial;tstate->owner=owners;
                tstate->memo=nullptr;tstate->memo_generation=0;
                tstate->bundle.reset();tstate->pipeline_cache_generation=0;
                tstate->system_epoch=0;
            }
            ++impl_->tstate_commits;
            if(plan.state_memo)++impl_->tstate_memo_hits;
            else if(packet.lean_binding_id) {
                tstate->memo=memo;tstate->memo_generation=plan.generation;
                tstate->binding_id=packet.lean_binding_id;tstate->binding_generation=packet.lean_binding_generation;
                ++impl_->tstate_memo_fills;
            }
            if(plan.state_bundle)++impl_->tstate_bundle_hits;
            else if(packet.lean_pipeline_id) {
                tstate->bundle=plan.bundle;tstate->pipeline_cache_generation=plan.pipeline_generation;
                tstate->pipeline_id=packet.lean_pipeline_id;tstate->pipeline_generation=packet.lean_pipeline_generation;
                tstate->live=lean_live_words(packet);
                ++impl_->tstate_bundle_fills;
            }
            if((impl_->tstate_commits&0x3FFFFu)==0)
                std::fprintf(stderr,"native template presenter state: mode=%u commits=%llu memo hits=%llu fills=%llu bundle hits=%llu fills=%llu "
                                    "system hits=%llu placed=%llu refused=%llu switches=%llu | verify checked=%llu differ=%llu\n",impl_->template_state,
                             (unsigned long long)impl_->tstate_commits,(unsigned long long)impl_->tstate_memo_hits,
                             (unsigned long long)impl_->tstate_memo_fills,(unsigned long long)impl_->tstate_bundle_hits,
                             (unsigned long long)impl_->tstate_bundle_fills,(unsigned long long)impl_->tstate_system_hits,
                             (unsigned long long)impl_->tstate_system_placed,(unsigned long long)impl_->tstate_system_refused,
                             (unsigned long long)impl_->lean_resident_memory.system.switches,
                             (unsigned long long)impl_->tstate_checked.load(std::memory_order_relaxed),
                             (unsigned long long)impl_->tstate_differ.load(std::memory_order_relaxed));
        }
        LeanDraw draw;
        std::optional<uint64_t> resident_indices;
        // native_index_heap: the decode's GPU copy, placed by the converter, bound as it is (nothing copied, nothing looked up: the packet
        // carries the offset). The view must still be the one the copy was taken for, under this session's heap.
        if(pre?pre->heap_index:(index_heap_on && packet.indices_view && packet.indices_view==packet.indices_heap_view &&
           packet.indices_heap_generation==impl_->index_heap_generation)) {
            resident_indices=pre?pre->heap_index_offset:packet.indices_heap_offset;
            ++impl_->index_heap_draws;impl_->index_heap_bytes_bound+=index_count*4;
            if(impl_->index_heap_verify && impl_->index_heap_draws%impl_->index_heap_verify==0) {
                // verify: the copy's bytes against the view's (a read of write-combined memory: sampled)
                ++impl_->index_heap_checked;
                if(std::memcmp(impl_->ring.mapped+packet.indices_heap_offset,packet.indices_data(),packet.indices_size()*4)!=0 &&
                   ++impl_->index_heap_differ<=8u)
                    std::fprintf(stderr,"native index heap: differ at %llx (%zu indices) draw=%llu checked=%llu\n",
                                 (unsigned long long)packet.indices_heap_offset,packet.indices_size(),(unsigned long long)packet.draw_id,
                                 (unsigned long long)impl_->index_heap_checked);
            }
        } else if(index_heap_on) {
            ++impl_->index_heap_copied;impl_->index_heap_copied_bytes+=index_count*4;
            impl_->index_heap_unviewed+=pre?pre->indices_unviewed:packet.indices_view==nullptr;
        }
        if(index_heap_on && ((impl_->index_heap_draws+impl_->index_heap_copied)&0x3FFFFu)==0) {
            const auto st=index_heap_stats();
            std::fprintf(stderr,"native index heap: bound=%llu (%.1f MB) copied=%llu (%.1f MB, not a view %llu) | heap placed=%llu refused=%llu "
                                "freed=%llu returned=%llu live=%.1f MB top=%.1f of %.1f MB | checked=%llu differ=%llu\n",
                         (unsigned long long)impl_->index_heap_draws,double(impl_->index_heap_bytes_bound)/1048576.0,
                         (unsigned long long)impl_->index_heap_copied,double(impl_->index_heap_copied_bytes)/1048576.0,
                         (unsigned long long)impl_->index_heap_unviewed,(unsigned long long)st.placed,(unsigned long long)st.refused,
                         (unsigned long long)st.freed,(unsigned long long)st.returned,double(st.live_bytes)/1048576.0,double(st.top)/1048576.0,
                         double(st.size)/1048576.0,(unsigned long long)impl_->index_heap_checked,(unsigned long long)impl_->index_heap_differ);
        }
        if(!resident_indices && impl_->lean_resident_indices && packet.indices_identity && !packet.indices_empty())
            resident_indices=impl_->lean_resident_index_offset(packet,[&](const void* data,size_t bytes,uint64_t at) {
                arena.copy_owned(impl_->ring.mapped+at,data,bytes);   // the packet's bytes: alive until the pass returns
            });
        draw.ib_in_ring=resident_indices.has_value();
        draw.ib_offset=resident_indices?*resident_indices:arena.add_owned(pre?pre->indices:packet.indices_data(),index_count*4,16);
        perf.vertex_bytes+=(pre?pre->vbytes: ::thps::native_renderer::vertex_bytes(packet))+index_count*4;
        // A lean draw uploads and owns no image, so it keeps no per-texture vectors (three allocations a draw, and the upload loop after
        // recording walked them for every draw): its texture_upload stays empty and that loop passes it by.
        // native_lean_lazy_last_use: the resident entries' last use (a cold line each) is refreshed once every 16 passes per memo.
        const bool refresh=!impl_->lean_lazy_last_use || memo->textures_refreshed+16<=impl_->pass_serial;
        if(refresh)memo->textures_refreshed=impl_->pass_serial;
        // native_lean_memo_summary: outside a refresh, the walk below does nothing for a memo without cascades but count its textures, so the
        // count is added whole (the same counters; the vector's line and each entry's cascade line are not read).
        const bool summary=!refresh && impl_->memo_summary_usable(*memo);
        if(summary) {
            const size_t plain=memo->summary_textures;
            reused_texture_bindings+=plain;texture_bindings+=plain;perf.texture_resident_hits+=plain;
            if((++impl_->memo_summary_skips&0x3FFFFu)==0)
                std::fprintf(stderr,"native lean memo summary: skips=%llu checked=%llu differ=%llu\n",(unsigned long long)impl_->memo_summary_skips,
                             (unsigned long long)impl_->memo_summary_checked.load(std::memory_order_relaxed),
                             (unsigned long long)impl_->memo_summary_differ.load(std::memory_order_relaxed));
        }
        // native_lean_pre: outside a refresh the walk below only counts the plain textures and records the bound cascades' reads, in order;
        // the pre-made list stands in for it (the memo's textures are final once it is made).
        const bool listed=!summary && !refresh && pre && pre->cascades!=kPreNoList;
        if(listed) {
            reused_texture_bindings+=pre->plain;texture_bindings+=pre->plain;perf.texture_resident_hits+=pre->plain;
            for(size_t i=0;i<pre->cascades;++i) {
                const auto& c=pre->cascade[i];
                if(c.bound) {
                    const auto& shadow=impl_->shadow_depth[size_t(c.cascade)];
                    read_attachment(c.resolved?shadow.resolved_attachment:shadow.attachment,pre->draw.order,c.binding);
                }
            }
        }
        const size_t n=(summary || listed)?0:memo->textures.size();
        for(size_t i=0;i<n;++i) {
            const auto& m=memo->textures[i];
            if(m.cascade>=0) {
                // A session cascade (native_persistent_cascades): no resident entry; its read goes in the ledger as the full path records it.
                if(m.bound) {
                    const auto& shadow=impl_->shadow_depth[size_t(m.cascade)];
                    read_attachment(m.resolved?shadow.resolved_attachment:shadow.attachment,packet.draw_id,m.binding);
                }
                continue;
            }
            if(refresh)static_cast<Impl::ResidentTexture*>(m.entry)->last_use=impl_->pass_serial;
            ++reused_texture_bindings;++texture_bindings;++perf.texture_resident_hits;
            // Not listed in the pass's shared map: that map only spares a later full-path draw its resident lookup, and filling it was a hash
            // lookup (and an entry with a copy of the mips) for each texture of every lean draw.
        }
        memo->last_use=impl_->pass_serial;
        if((++impl_->binding_memo_hits&0xFFFFu)==0)
            std::fprintf(stderr,"native binding memo: hits=%llu misses=%llu entries=%zu resident_epoch=%llu resolve_epoch=%llu lean=%llu declined=%llu reasons=%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu ids hit=%llu miss=%llu checked=%llu differ=%llu pipeline ids hit=%llu miss=%llu differ=%llu records=%llu checked=%llu differ=%llu\n",
                         (unsigned long long)impl_->binding_memo_hits,(unsigned long long)impl_->binding_memo_misses,impl_->binding_memo_count,
                         (unsigned long long)impl_->resident_epoch,(unsigned long long)impl_->resolve_epoch,(unsigned long long)impl_->lean_draws,
                         (unsigned long long)impl_->lean_declined,
                         [&]{return (unsigned long long)impl_->lean_decline_reasons[0].load();}(),(unsigned long long)impl_->lean_decline_reasons[1].load(),
                         (unsigned long long)impl_->lean_decline_reasons[2].load(),(unsigned long long)impl_->lean_decline_reasons[3].load(),
                         (unsigned long long)impl_->lean_decline_reasons[4].load(),(unsigned long long)impl_->lean_decline_reasons[5].load(),
                         (unsigned long long)impl_->lean_decline_reasons[6].load(),(unsigned long long)impl_->lean_decline_reasons[7].load(),
                         (unsigned long long)impl_->lean_decline_reasons[8].load(),(unsigned long long)impl_->lean_decline_reasons[9].load(),
                         (unsigned long long)impl_->lean_decline_reasons[10].load(),(unsigned long long)impl_->lean_decline_reasons[11].load(),
                         (unsigned long long)impl_->lean_decline_reasons[12].load(),
                         (unsigned long long)impl_->lean_id_hits.load(),(unsigned long long)impl_->lean_id_misses.load(),
                         (unsigned long long)impl_->lean_id_checked.load(),(unsigned long long)impl_->lean_id_differ.load(),
                         (unsigned long long)impl_->lean_pipeline_hits.load(),(unsigned long long)impl_->lean_pipeline_misses.load(),
                         (unsigned long long)impl_->lean_pipeline_differ.load(),(unsigned long long)impl_->lean_records_drawn,
                         (unsigned long long)impl_->lean_records_checked,(unsigned long long)impl_->lean_records_differ);
        uint64_t used=0;
        const auto place=[&](const void* data,size_t bytes,bool owned) -> uint32_t {
            const uint64_t offset=*ring_base+used;
            perf.block_bytes+=bytes;
            if(owned && ring_jobs.on)ring_jobs.add(impl_->ring.mapped+offset,data,bytes);   // native_ring_copy_async: made on the helpers
            else if(owned)arena.copy_owned(impl_->ring.mapped+offset,data,bytes);
            else if(bytes)std::memcpy(impl_->ring.mapped+offset,data,bytes);
            used+=align_up(bytes,256);
            return uint32_t(offset);
        };
        const auto place_reused=[&](LastBlock& last,const void* data,size_t bytes,bool owned) -> uint32_t {
            if(reuse_blocks && bytes<=last.copy.size() && last.offset!=UINT32_MAX && last.bytes==bytes && std::memcmp(last.copy.data(),data,bytes)==0) {
                used+=align_up(bytes,256);   // its reserved space stays unused: the reservation was made for the whole draw
                ++perf.lean_blocks_reused;
                return last.offset;
            }
            const uint32_t offset=place(data,bytes,owned);
            if(reuse_blocks && bytes<=last.copy.size()) {last.offset=offset;last.bytes=bytes;std::memcpy(last.copy.data(),data,bytes);}
            return offset;
        };
        // native_block_heap: the converter's copy of the five blocks in the heap, bound where it is while the sizes are the ones it wrote and
        // the session's heap is the one it was placed in; the system block only while no writer has changed it since (else it is copied).
        // Verify (native_block_heap_verify N): every Nth such draw's heap bytes are compared with what the copy below writes, and the copy
        // is what is bound.
        if(block_heap_on) {
            if(!heap_blocks)++impl_->block_heap_unplaced;
            else if(impl_->block_heap_verify && (impl_->block_heap_draws+impl_->block_heap_unplaced)%impl_->block_heap_verify==0) {
                // A read of write-combined memory: verification only.
                ++impl_->block_heap_checked;
                const uint8_t* at=impl_->ring.mapped+heap_block.offset;
                static constexpr std::array<uint32_t,40> no_controls{};
                const void* bool_loop=packet.shader_controls?static_cast<const void*>(packet.shader_controls->data()):no_controls.data();
                const struct {const char* name;const void* data;size_t bytes;uint32_t place;bool in_place;} parts[]={
                    {"system",packet.system_constants.data(),system_bytes,0u,heap_block.system_writes==packet.system_writes},
                    {"vertex",packet.vertex_constants.data(),vertex_bytes,heap_block.at[0],true},
                    {"pixel",packet.pixel_constants.data(),pixel_bytes,heap_block.at[1],true},
                    {"bool_loop",bool_loop,sizeof(no_controls),heap_block.at[2],true},
                    {"fetch",packet.fetch_data(),fetch_bytes,heap_block.at[3],true}};
                for(const auto& part:parts)
                    if(part.in_place && part.bytes && std::memcmp(at+part.place,part.data,part.bytes)!=0 && ++impl_->block_heap_differ<=16u)
                        std::fprintf(stderr,"native block heap: differ part=%s at %llx+%u (%zu bytes) draw=%llu writes=%u/%u checked=%llu\n",part.name,
                                     (unsigned long long)heap_block.offset,part.place,part.bytes,(unsigned long long)packet.draw_id,
                                     heap_block.system_writes,packet.system_writes,(unsigned long long)impl_->block_heap_checked);
            }
            if(heap_blocks)++impl_->block_heap_draws;
            if(((impl_->block_heap_draws+impl_->block_heap_unplaced)&0x3FFFFu)==0) {
                const auto st=lean_heap_stats();
                // The census: TSC ticks per ns from the activation, and the placements' mean cost by thread kind.
                const double ns=double(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-
                                                                                          impl_->block_heap_clock0).count());
                const double per_ns=ns>0?double(__rdtsc()-impl_->block_heap_tsc0)/ns:1.0;
                const auto us=[per_ns](uint64_t ticks,uint64_t n) {return n?double(ticks)/per_ns/double(n)/1e3:0.0;};
                std::fprintf(stderr,"native block heap: bound=%llu (%.1f MB, system copied %llu) unplaced=%llu | heap placed=%llu refused=%llu "
                                    "freed=%llu returned=%llu live=%.1f MB top=%.1f of %.1f MB | verify=%u checked=%llu differ=%llu | "
                                    "refills=%llu flushes=%llu walk placed=%llu (%.3f us) skipped=%llu other placed=%llu (%.3f us)\n",
                             (unsigned long long)impl_->block_heap_draws,double(impl_->block_heap_bytes_bound)/1048576.0,
                             (unsigned long long)impl_->block_heap_system_copied,(unsigned long long)impl_->block_heap_unplaced,
                             (unsigned long long)st.placed,(unsigned long long)st.refused,(unsigned long long)st.freed,
                             (unsigned long long)st.returned,double(st.live_bytes)/1048576.0,double(st.top)/1048576.0,double(st.size)/1048576.0,
                             impl_->block_heap_verify,(unsigned long long)impl_->block_heap_checked,(unsigned long long)impl_->block_heap_differ,
                             (unsigned long long)st.refills,(unsigned long long)st.flushes,(unsigned long long)st.walk_placed,
                             us(st.walk_ticks,st.walk_placed),(unsigned long long)st.walk_skipped,(unsigned long long)st.other_placed,
                             us(st.other_ticks,st.other_placed));
            }
        }
        if(heap_blocks && !impl_->block_heap_verify) {
            const uint32_t base=uint32_t(heap_block.offset);
            if(heap_block.system_writes==packet.system_writes)draw.dynamic_offsets[0]=base;
            else {
                draw.dynamic_offsets[0]=place(packet.system_constants.data(),system_bytes,true);
                ++impl_->block_heap_system_copied;
            }
            draw.dynamic_offsets[1]=base+heap_block.at[0];draw.dynamic_offsets[2]=base+heap_block.at[1];
            draw.dynamic_offsets[3]=base+heap_block.at[2];draw.dynamic_offsets[4]=draw.dynamic_offsets[5]=base+heap_block.at[3];
            impl_->block_heap_bytes_bound+=heap_block.bytes;
        } else if(plan.packed) {
            // native_lean_packed_blocks: one copy of the converter's packed blocks; each binding's offset is the block's place in it.
            const uint32_t base=place(packet.lean_blocks.data(),packet.lean_blocks.size(),true);
            const auto& at=packet.lean_block_offsets;
            draw.dynamic_offsets[0]=base+at[0];draw.dynamic_offsets[1]=base+at[1];draw.dynamic_offsets[2]=base+at[2];
            draw.dynamic_offsets[3]=base+at[3];draw.dynamic_offsets[4]=draw.dynamic_offsets[5]=base+at[4];
        } else {
        // native_template_presenter_state (modes 1, 2): a template's system block is its packet's, as made, except the two param-gen words the
        // stretch writes (BodySlot::Restore; no other writer edits a scene packet's block in place, chain ops aside). So the copy the template
        // last placed in the resident system pair is this draw's block while its half stands and those words match, and it is bound there
        // (its reserved ring space stays unused, so the other blocks keep their places). Otherwise the block is placed there now (straight in:
        // a deferred copy would leave a same-pass hit unwritten) and bound, or, when the pair cannot take it, copied into the ring as before.
        // Mode 2 binds the ring copy as today and compares the resident bytes with the packet's on every hit.
        bool system_bound=false;
        if(tstate && impl_->template_system && !packet.chain_op && system_bytes) {
            const auto* block=reinterpret_cast<const uint8_t*>(packet.system_constants.data());
            std::array<uint32_t,2> words{};
            for(size_t i=0;i<2;++i) {
                const int32_t offset=i?packet.param_gen_scale_offset_y:packet.param_gen_scale_offset_x;
                if(offset>=0 && size_t(offset)+4<=system_bytes)std::memcpy(&words[i],block+offset,4);
            }
            auto& halves=impl_->lean_resident_memory.system;
            bool resident=false;
            if(tstate->system_epoch!=0 && tstate->system_bytes==system_bytes && tstate->system_param_gen==words &&
               tstate->system_offset>=halves.base) {
                const uint64_t at_half=(tstate->system_offset-halves.base)/halves.half_bytes;
                resident=at_half<2 && tstate->system_epoch==halves.epoch[at_half];
            }
            if(resident) {
                ++impl_->tstate_system_hits;
                if(impl_->template_state==2) {
                    const uint64_t checked=impl_->tstate_checked.fetch_add(1,std::memory_order_relaxed)+1;
                    if(std::memcmp(impl_->ring.mapped+tstate->system_offset,block,system_bytes)!=0 &&
                       impl_->tstate_differ.fetch_add(1,std::memory_order_relaxed)<8u)
                        std::fprintf(stderr,"native template presenter state verify: differs part=system draw=%llu state=%u offset=%llx bytes=%zu "
                                            "param_gen=%08X,%08X checked=%llu\n",(unsigned long long)packet.draw_id,packet.template_state.value,
                                     (unsigned long long)tstate->system_offset,system_bytes,words[0],words[1],(unsigned long long)checked);
                } else {
                    draw.dynamic_offsets[0]=uint32_t(tstate->system_offset);
                    used+=align_up(system_bytes,256);
                    system_bound=true;
                }
            } else if(const auto first=impl_->lean_resident_place(halves,impl_->lean_resident_memory.system_entries,system_bytes)) {
                std::memcpy(impl_->ring.mapped+*first,block,system_bytes);
                tstate->system_offset=*first;tstate->system_epoch=halves.epoch[(*first-halves.base)/halves.half_bytes];
                tstate->system_param_gen=words;tstate->system_bytes=uint32_t(system_bytes);
                ++impl_->tstate_system_placed;
                perf.block_bytes+=system_bytes;
                if(impl_->template_state!=2) {
                    draw.dynamic_offsets[0]=uint32_t(*first);
                    used+=align_up(system_bytes,256);
                    system_bound=true;
                }
            } else {
                ++impl_->tstate_system_refused;
            }
        }
        if(!system_bound)draw.dynamic_offsets[0]=place_reused(last_system,pre?pre->system:packet.system_constants.data(),system_bytes,true);
        draw.dynamic_offsets[1]=place(pre?pre->vertex:packet.vertex_constants.data(),vertex_bytes,true);
        draw.dynamic_offsets[2]=place(pre?pre->pixel:packet.pixel_constants.data(),pixel_bytes,true);
        if(impl_->fetch_resident && !(pre?pre->bool_loop!=nullptr:bool(packet.shader_controls))) {
            // native_fetch_resident: the session's zero block (written once with the ring) instead of 160 zero bytes into the ring.
            draw.dynamic_offsets[3]=uint32_t(impl_->fetch_zero_offset());
            ++impl_->lean_resident_memory.zero_binds;
            if(impl_->fetch_resident>=2) {
                static constexpr std::array<uint8_t,160> zero{};
                ++impl_->fetch_checked;
                if(std::memcmp(impl_->ring.mapped+draw.dynamic_offsets[3],zero.data(),zero.size())!=0 && (++impl_->fetch_differ<=8u))
                    std::fprintf(stderr,"native fetch resident: zero block differs, checked=%llu\n",(unsigned long long)impl_->fetch_checked);
            }
        } else if(pre && !reuse_blocks) {
            // native_lean_pre: the packet's own controls (alive and unchanged until the pass returns) or a static zero block, placed as an owned
            // copy - the same 160 bytes at the same offset, made with the draw's other copies.
            static constexpr std::array<uint32_t,160/4> zero_controls{};
            draw.dynamic_offsets[3]=place(pre->bool_loop?pre->bool_loop:zero_controls.data(),sizeof(zero_controls),true);
        } else {
            std::array<uint32_t,160/4> bool_loop{};
            if(packet.shader_controls)bool_loop=*packet.shader_controls;
            draw.dynamic_offsets[3]=place_reused(last_bool_loop,bool_loop.data(),sizeof(bool_loop),false);
        }
        // native_fetch_resident: a shared fetch block is bound from its resident copy (the block's slot), copied in only on first sight.
        std::optional<uint64_t> fetch_at;
        if(impl_->fetch_pair() && packet.fetch_block) {
            const uint32_t uploads=uint32_t(impl_->lean_resident_memory.fetch_uploads);
            fetch_at=impl_->lean_resident_fetch_offset(*packet.fetch_block);
            if(fetch_at && uint32_t(impl_->lean_resident_memory.fetch_uploads)!=uploads)perf.block_bytes+=fetch_bytes;
            // native_template_fetch_blocks=2: the resident copy against the packet's words, then today's ring copy is the one bound.
            if(fetch_at && impl_->template_fetch==2 && !impl_->fetch_resident) {
                const uint64_t checked=++impl_->template_fetch_checked;
                if(std::memcmp(impl_->ring.mapped+*fetch_at,packet.fetch_data(),fetch_bytes)!=0 && (++impl_->template_fetch_differ<=8u))
                    std::fprintf(stderr,"native template fetch blocks verify: differ at %llx draw=%llu checked=%llu\n",(unsigned long long)*fetch_at,
                                 (unsigned long long)packet.draw_id,(unsigned long long)checked);
                if((checked&0x3FFFFu)==0)
                    std::fprintf(stderr,"native template fetch blocks verify: checked=%llu differ=%llu\n",(unsigned long long)checked,
                                 (unsigned long long)impl_->template_fetch_differ);
                fetch_at.reset();
            }
        }
        if(fetch_at)draw.dynamic_offsets[4]=draw.dynamic_offsets[5]=uint32_t(*fetch_at);
        else draw.dynamic_offsets[4]=draw.dynamic_offsets[5]=place_reused(last_fetch,pre?pre->fetch:packet.fetch_data(),fetch_bytes,true);
        }
        std::optional<uint64_t> resident;
        // native_lean_pre: the hit the table gave before the loop stands while neither half has been dropped since (an entry leaves the table
        // only with its half, and keeps its offset otherwise); a miss is looked up again (an earlier draw of this pass may have placed it).
        const LeanPlan::Pre* spec=lean_pre_mode && planned!=&local && plan.pre_planned?&plan.pre:nullptr;
        const bool spec_hit=spec && spec->resident_hit && spec->resident_epochs==impl_->lean_resident_memory.memory.epoch;
        if(spec && spec->resident_hit && !spec_hit)++impl_->lean_pre_resident_stale;
        if(spec_hit && lean_pre_mode==2) {
            ++impl_->lean_pre_resident_checked;
            const auto* slot=impl_->lean_resident_memory.table.find(spec->vertices_identity);
            if((!slot || slot->offset!=spec->resident_offset) && ++impl_->lean_pre_resident_differ<=16u)
                std::fprintf(stderr,"native lean pre: resident differs draw=%llu pre=%llx table=%lld\n",(unsigned long long)packet.draw_id,
                             (unsigned long long)spec->resident_offset,slot?(long long)slot->offset:-1ll);
        }
        if(spec_hit && lean_pre_mode==1 && impl_->lean_resident) {
            impl_->lean_resident_hit_counted();
            ++impl_->lean_pre_resident_hits;
            resident=spec->resident_offset;
        } else if(impl_->lean_resident && (pre?pre->vertices_identity:packet.vertices_identity))
            resident=impl_->lean_resident_offset(packet,[&](uint64_t at) {
                perf.block_bytes+=::thps::native_renderer::vertex_bytes(packet);
                // the packet's bytes: alive until the pass returns; a deferred composite is built straight into the ring
                if(packet.deferred_vertices)write_vertices(packet,impl_->ring.mapped+at);
                else arena.copy_owned(impl_->ring.mapped+at,packet.vertices.data(),packet.vertices.size());
            });
        if(resident)draw.dynamic_offsets[6]=uint32_t(*resident);
        else if(!(pre?pre->deferred_vertices:packet.deferred_vertices))
            draw.dynamic_offsets[6]=place(pre?pre->vertices:packet.vertices.data(),pre?size_t(pre->vbytes):packet.vertices.size(),true);
        else {
            const uint64_t offset=*ring_base+used,bytes=pre?pre->vbytes: ::thps::native_renderer::vertex_bytes(packet);
            perf.block_bytes+=bytes;
            write_vertices(packet,impl_->ring.mapped+offset);
            used+=align_up(bytes,256);
            draw.dynamic_offsets[6]=uint32_t(offset);
        }
        draw.set=memo->set;
        if(memo->set_use)*memo->set_use=impl_->pass_serial;
        ++perf.translated_set_hits;
        if(performance)++performance->pipeline_cache_hits;
        if(pre) {
            const auto& p=pre->draw;
            draw.layout=p.layout;draw.pipeline=p.pipeline;draw.vk_layout=p.vk_layout;
            draw.viewport=p.viewport;draw.scissor=p.scissor;draw.index_count=p.index_count;
            draw.frame=p.frame;draw.order=p.order;draw.generation=p.generation;draw.ticket=p.ticket;
        } else {
        const auto& bundle=*plan.bundle;
        draw.layout=bundle.layout.get();draw.pipeline=bundle.pipeline.get();draw.vk_layout=checked<VulkanPipelineLayout>(bundle.layout)->vk;
        draw.viewport=packet.viewport;draw.scissor=packet.scissor;draw.index_count=uint32_t(packet.indices_size());
        draw.frame=packet.frame_id;draw.order=packet.draw_id;draw.generation=packet.resource_generation;
        draw.ticket=ExecutionLedger::ticket_id(packet);
        }
        if(lean_records!=1) {
            // The full entry the record loop has read since S3 (mode 2 records it and compares the compact one against it).
            DrawResources full;
            full.bundle=plan.bundle;
            full.ib_in_ring=draw.ib_in_ring;full.ib_offset=draw.ib_offset;full.slot=RenderInputSlot(0,packet.stride);
            full.translated_set=draw.set;full.dynamic_offsets=draw.dynamic_offsets;
            full.lean=true;full.viewport=draw.viewport;full.scissor=draw.scissor;full.index_count=draw.index_count;
            full.frame=draw.frame;full.order=draw.order;full.generation=draw.generation;full.ticket=draw.ticket;
            draws.push_back(std::move(full));
        }
        if(clothing_bind_wanted(packet)) {
            // native_clothing_bind_log: the lean draw binds the memo's set; the memo's textures are what that set was written with.
            auto record=clothing_bind_record(packet,"lean",impl_->pass_serial);
            record.memo_hit=true;record.set=draw.set;record.offsets=draw.dynamic_offsets;record.offsets_known=true;record.blocks_in_ring=true;
            for(auto& t:record.textures) {
                if(t.index>=memo->textures.size())continue;
                const auto& m=memo->textures[t.index];
                t.binding=m.binding;t.cascade=m.cascade;t.serial=m.serial;
                if(m.cascade<0)t.texture=m.bound;
                t.view=m.view?uint64_t(reinterpret_cast<uintptr_t>(static_cast<const VulkanTextureView*>(m.view)->vk)):
                       m.bound?uint64_t(reinterpret_cast<uintptr_t>(static_cast<const VulkanTexture*>(m.bound)->imageView)):0;
                t.sampler=m.sampler?uint64_t(reinterpret_cast<uintptr_t>(static_cast<const VulkanSampler*>(m.sampler)->vk)):0;
            }
            note_clothing_bind(std::move(record));
        }
        if(lean_records) {
            if(planned==&local)lean_holds.push_back(std::move(local.bundle));
            entry_of[at]=kLeanEntry|uint32_t(leans.size());
            leans.push_back(draw);
        }
        ++impl_->lean_draws;
        lap.mark(perf.t_lean);
        return true;
    };
    bool ring_flush_due=false;   // native_lean_pre: a ring batch held back until the pre-made chunks are done
    for(size_t pass_at=0;pass_at<packets.size();++pass_at) {
        const auto& packet=packets[pass_at];
        if(pass_is_shadow && g_clothing_bind_window.load(std::memory_order_relaxed) && g_clothing_bind_log.load(std::memory_order_relaxed)) {
            // native_clothing_bind_log: the casters of the burst's cascades, to set against the receivers' vertex bytes and frames.
            const auto vbytes=vertex_bytes_copy(packet);
            uint64_t vc=1469598103934665603ull;
            for(const auto& r:packet.vertex_constants)vc=fnv_bytes(r.data(),16,vc);
            {
                // The caster's vertex bytes beside the receivers' (clothing_bind_dump_dir), to match the shirt's caster to its receiver.
                std::lock_guard lock(g_clothing_bind_mutex);
                if(!g_clothing_bind_dump_dir.empty())
                    std::ofstream(g_clothing_bind_dump_dir+"/caster-p"+std::to_string(g_composing_present.load(std::memory_order_relaxed))+"-d"+
                                  std::to_string(packet.draw_id)+"-"+std::to_string(packet.width)+".bin",std::ios::binary)
                        .write(reinterpret_cast<const char*>(vbytes.data()),std::streamsize(vbytes.size()));
            }
            std::fprintf(stderr,"native clothing caster: present=%llu frame=%llu draw=%llu pass=%llu target=%ux%u vs=%016llX vbytes=%zu vhash=%016llX "
                                "identity=%016llX vc=%016llX bias=%g/%g cull=%d%d depth=%d/%d/%u idx=%zu ihash=%016llX iid=%016llX\n",(unsigned long long)g_composing_present.load(std::memory_order_relaxed),
                         (unsigned long long)packet.frame_id,(unsigned long long)packet.draw_id,(unsigned long long)impl_->pass_serial,packet.width,
                         packet.height,(unsigned long long)packet.vertex_shader.source_hash,vbytes.size(),
                         (unsigned long long)fnv_bytes(vbytes.data(),vbytes.size()),(unsigned long long)packet.vertices_identity,(unsigned long long)vc,
                         double(packet.depth_bias_constant_factor),double(packet.depth_bias_slope_factor),int(packet.cull_back),int(packet.cull_front),
                         int(packet.depth_test),int(packet.depth_write),uint32_t(packet.depth_compare),packet.indices_size(),
                         (unsigned long long)fnv_bytes(packet.indices_data(),packet.indices_size()*4),(unsigned long long)packet.indices_identity);
        }
        {
            const size_t at=pass_at;
            // native_ring_copy_async: the plan says whether the draw ahead takes the lean path (whose copies the helpers make).
            const auto copies_deferred=[&](size_t j) {return ring_jobs.on && j<lean_plans.size() && lean_plans[j].ok;};
            // the copies recorded so far, to the helpers (native_lean_pre: once its chunks are done and the helpers free)
            if(ring_jobs.on && at && at%ring_jobs.batch==0)ring_flush_due=true;
            if(ring_flush_due && prep_job.release()) {ring_jobs.flush();ring_flush_due=false;}
            // native_lean_pre: a draw whose commit reads its pre-made part reads none of its packet's lines (unless its plan fails in the
            // loop, which reads them on demand), so they are not fetched; its plan's lines are, two ahead.
            const auto pre_ready=[&](size_t j) {return lean_pre_mode==1 && j<lean_plans.size() && lean_plans[j].pre_planned;};
            if(lean_pre_mode==1 && at+2<lean_plans.size()) {
                const char* base=reinterpret_cast<const char*>(&lean_plans[at+2]);
                for(size_t line=0;line<sizeof(LeanPlan);line+=64)__builtin_prefetch(base+line);
            }
            if(at+3<packets.size() && !pre_ready(at+3))prefetch_struct(packets[at+3]);
            if(at+2<packets.size() && !pre_ready(at+2))prefetch_children(packets[at+2],copies_deferred(at+2));
            if(blocks_ahead && at+blocks_ahead<packets.size() && !pre_ready(at+blocks_ahead))
                prefetch_blocks(packets[at+blocks_ahead],copies_deferred(at+blocks_ahead));
            // A draw the converter cleared for the lean path with a binding id is planned from its memo, not its TexturePackets: fetching those
            // (each texture's payload and mips) was demand traffic the lean path never reads (a measurable share of a heavy frame
            // in prefetch lines).
            if(at+1<packets.size() && !pre_ready(at+1)) {
                const auto& next=packets[at+1];
                if(!(next.lean_checked && next.lean_decline==0xFF && next.lean_binding_id))prefetch_textures(next);
            }
            // The lean commit's pointer chase (the plan's memo, then each memo texture's resident entry) was the presenter's other cold
            // loads: the memo two ahead, its entries one ahead.
            if(at+2<lean_plans.size() && lean_plans[at+2].ok) {
                __builtin_prefetch(lean_plans[at+2].memo);
                // native_lean_prefetch_fit: the memo's other lines too. The plan check and the commit read its epochs, `set` and `set_use`
                // (line 1) and `dead`, `set_resident` and the summary (line 2), and only line 0 was fetched (the plan check and memo_stale
                // then took demand misses on those lines).
                if(impl_->lean_prefetch_fit) {
                    const uintptr_t first=reinterpret_cast<uintptr_t>(lean_plans[at+2].memo)&~uintptr_t(63);
                    const uintptr_t last=(reinterpret_cast<uintptr_t>(lean_plans[at+2].memo)+sizeof(Impl::BindingMemo)-1)&~uintptr_t(63);
                    for(uintptr_t line=first+64;line<=last;line+=64)__builtin_prefetch(reinterpret_cast<const void*>(line));
                }
            }
            // native_template_presenter_state: the template's state two ahead (its index is in the packet's line 0, fetched three ahead).
            if(impl_->template_state && at+2<packets.size() && packets[at+2].template_state.value) {
                const auto* state=reinterpret_cast<const char*>(template_presenter_state(packets[at+2].template_state.value));
                __builtin_prefetch(state);__builtin_prefetch(state+64);
            }
            // native_resident_table: the resident lookups' slots two ahead (the identities are in the packet three ahead's prefetched lines).
            if(pre_ready(at+2)) {
                // native_lean_pre: the commit looks the guest memory up again only when the pre-made lookup missed.
                const auto& p=lean_plans[at+2].pre;
                if(impl_->resident_table && !p.resident_hit && p.vertices_identity)
                    __builtin_prefetch(impl_->lean_resident_memory.table.slot_address(p.vertices_identity));
            } else if(impl_->resident_table && at+2<packets.size()) {
                const auto& ahead=packets[at+2];
                if(ahead.vertices_identity)__builtin_prefetch(impl_->lean_resident_memory.table.slot_address(ahead.vertices_identity));
                if(impl_->lean_resident_indices && ahead.indices_identity && !(impl_->index_resident_slot && ahead.indices_view))
                    __builtin_prefetch(impl_->lean_resident_memory.index_table.slot_address(ahead.indices_identity));
            }
            if(at+1<lean_plans.size() && lean_plans[at+1].ok && lean_plans[at+1].generation==impl_->binding_memo_generation) {   // a memo still in place
                const auto* memo=lean_plans[at+1].memo;
                // native_lean_prefetch_fit: the set's last-use cell the commit writes (`*memo->set_use`, its own allocation: a cold line).
                if(impl_->lean_prefetch_fit && memo->set_use)__builtin_prefetch(memo->set_use.get());
                // native_lean_memo_summary: a memo without cascades whose refresh is not due reads neither the textures nor their entries in
                // the commit, so neither is fetched (the entries were a cold line a texture, written once in 16 passes).
                const bool refresh_due=!(impl_->lean_lazy_last_use && memo->textures_refreshed+16>impl_->pass_serial);
                const bool walk=pre_ready(at+1) && memo->summarized && memo->summary_cascades<=4?refresh_due:
                    !(impl_->lean_memo_summary && memo->summarized && memo->summary_cascades==0 && impl_->lean_lazy_last_use &&
                                  memo->textures_refreshed+16>impl_->pass_serial);
                if(walk) {
                    __builtin_prefetch(memo->textures.data());
                    for(const auto& m:memo->textures)__builtin_prefetch(m.entry);
                }
            }
        }
        if(performance)++performance->draws;
        if(lean_records==1 && draws.size()+leans.size()!=pass_at)   // every packet has exactly one entry, or the record loop would mix them
            throw Error(ErrorCode::invalid_input,"native_lean_records: draw entries out of step at packet "+std::to_string(pass_at));
        if(g_clothing_draw_log.load(std::memory_order_relaxed) && packet.pixel_shader.source_hash==0x737360EDE3DFF6C4ull) {
            // Everything a receiver pixel depends on, hashed: its vertex bytes (the CPU-skinned stream), both constant banks, the system
            // constants, its fetch words, the non-cascade textures, and the frame's two cascades (frame, serial, size) it binds.
            const auto vbytes=vertex_bytes_copy(packet);
            uint64_t vc=1469598103934665603ull,pc=vc,tex=vc;
            for(const auto& r:packet.vertex_constants)vc=fnv_bytes(r.data(),16,vc);
            for(const auto& r:packet.pixel_constants)pc=fnv_bytes(r.data(),16,pc);
            for(const auto& t:packet.textures)
                if(!(t.format==TexturePacket::Format::d24fs8_bits && t.rgba.size()==4)) {
                    tex=fnv_bytes(&t.guest_address,sizeof t.guest_address,tex);tex=fnv_bytes(&t.width,sizeof t.width,tex);
                    const auto* bytes=t.shared_rgba?t.shared_rgba->data():t.rgba.data();const size_t n=t.shared_rgba?t.shared_rgba->size():t.rgba.size();
                    tex=fnv_bytes(bytes,std::min<size_t>(n,4096),tex);
                }
            const uint64_t fetch=packet.fetch_block?fnv_bytes(packet.fetch_block->words.data(),packet.fetch_block->words.size()*4):0;
            std::string cascades;
            for(const auto& c:impl_->shadow_depth) {
                char one[96];
                std::snprintf(one,sizeof one," %ux%u/f%llu/s%llu/r%llu",c.width,c.height,(unsigned long long)c.frame,(unsigned long long)c.serial,
                              (unsigned long long)c.resolved_serial);
                cascades+=one;
            }
            if(g_clothing_dump_window.load(std::memory_order_relaxed)) {
                std::lock_guard lock(g_clothing_dump_mutex);
                static uint64_t last_present=~0ull;static uint32_t seq=0;
                const uint64_t present=g_composing_present.load(std::memory_order_relaxed);
                if(present!=last_present){last_present=present;seq=0;}
                if(!g_clothing_dump_dir.empty()) {
                    char name[160];
                    // The two vertex fetch constants (94, 95) as the packet carries them: word 0 = the stream's offset in these bytes | 3,
                    // word 1 = its size in dwords << 2 | endian.
                    const uint32_t* fw=packet.fetch_block?packet.fetch_block->words.data():nullptr;
                    std::snprintf(name,sizeof name,"/vb-%llu-%02u-idx%zu-f94_%08X_%08X-f95_%08X_%08X.bin",(unsigned long long)present,seq++,
                                  packet.indices_size(),fw?fw[188]:0u,fw?fw[189]:0u,fw?fw[190]:0u,fw?fw[191]:0u);
                    std::ofstream(g_clothing_dump_dir+name,std::ios::binary).write(reinterpret_cast<const char*>(vbytes.data()),std::streamsize(vbytes.size()));
                }
            }
            std::fprintf(stderr,"native clothing draw: present=%llu frame=%llu draw=%llu vs=%016llX verts=%zu vhash=%016llX idx=%zu vc=%016llX pc=%016llX sys=%016llX "
                                "fetch=%016llX tex=%016llX lean=%d cascades=%zu%s\n",
                         (unsigned long long)g_composing_present.load(std::memory_order_relaxed),
                         (unsigned long long)packet.frame_id,(unsigned long long)packet.draw_id,(unsigned long long)packet.vertex_shader.source_hash,
                         vbytes.size(),(unsigned long long)fnv_bytes(vbytes.data(),vbytes.size()),packet.indices_size(),(unsigned long long)vc,
                         (unsigned long long)pc,(unsigned long long)fnv_bytes(packet.system_constants.data(),packet.system_constants.size()*4),
                         (unsigned long long)fetch,(unsigned long long)tex,int(impl_->translated_lean_path),impl_->shadow_depth.size(),cascades.c_str());
        }
        if(lean_translated(packet,pass_at))continue;
        if(lean_records==1)entry_of[pass_at]=uint32_t(draws.size());
        if(packet.abi==DrawPacket::Abi::scene_translated_v1 && impl_->translated_lean_path)++impl_->lean_declined;
        const bool scene_color=packet.abi==DrawPacket::Abi::scene_color_v1;
        const bool scene_textured=packet.abi==DrawPacket::Abi::scene_textured_v1;
        const bool scene_world_textured=is_world_textured_packet(packet);
        const bool native_fog=packet.abi==DrawPacket::Abi::scene_fog_v1;
        const bool scene_fog=native_fog || (scene_textured && packet.stride==48);
        const bool scene_material=packet.abi==DrawPacket::Abi::scene_material_v1;
        // A translated pair: both stages are the offline translation of the
        // guest's own microcode, so the packet carries guest memory and guest
        // constant blocks instead of a CPU vertex layout.
        const bool translated=packet.abi==DrawPacket::Abi::scene_translated_v1;
        uint32_t translated_cascades=0;
        if(translated)
            for(const auto& t:packet.textures)
                if(t.format==TexturePacket::Format::d24fs8_bits && t.rgba.size()==4)++translated_cascades;
        const auto* ground=ground_material_spec(packet);
        const bool shadow_layered=is_shadow_layered_packet(packet);
        const auto shadow_offset=shadow_layered_layout(packet.vertex_shader.source_hash,packet.pixel_shader.source_hash).shadow_offset();
        // A draw that reads a shadow cascade needs both cascades of this frame. Without them the draw is skipped here, before any
        // attachment is read: the same condition used to throw from the texture loop, after reads had already been recorded, and
        // that left the session terminal for every later present.
        if(((ground && packet.textures.size()>ground->asset_textures) || (shadow_layered && packet.textures.size()>shadow_offset) ||
            (translated && translated_cascades)) &&
           impl_->shadow_depth.size()!=2) {
            if(performance) {
                ++performance->draws_skipped_shadow;
                ++performance->skipped_by_cascades[std::min<size_t>(impl_->shadow_depth.size(),2)];
            }
            {
                auto& skipped=impl_->skipped_last_pass;
                auto found=std::find_if(skipped.begin(),skipped.end(),[&](const SkippedShadowDraw& s){
                    return s.vertex==packet.vertex_shader.source_hash && s.pixel==packet.pixel_shader.source_hash && s.textures==packet.textures.size();});
                if(found==skipped.end())skipped.push_back({packet.vertex_shader.source_hash,packet.pixel_shader.source_hash,uint32_t(packet.textures.size()),1});
                else ++found->count;
            }
            {
                // Why the cascades are not both here: how many the frame has and what the last pass was.
                static std::atomic<uint32_t> skipped_logged{0};
                if(skipped_logged.fetch_add(1,std::memory_order_relaxed)<6)
                    std::cerr<<"native shadow skip: cascades="<<impl_->shadow_depth.size()<<" current_is_shadow="<<impl_->current_is_shadow
                        <<" ground="<<(ground?1:0)<<" shadow_layered="<<(shadow_layered?1:0)<<" textures="<<packet.textures.size()
                        <<" vs="<<std::hex<<packet.vertex_shader.source_hash<<" ps="<<packet.pixel_shader.source_hash<<std::dec<<'\n'<<std::flush;
            }
            draws.push_back({});
            draws.back().skipped=true;
            continue;
        }
        // A translated draw that samples the frame's depth (the fog) where this pass has no snapshot of it: a pass the presenter did not split
        // (the pedestrian inset's own fog, 520x292). It is skipped here - that view draws without its fog - instead of throwing from the bind
        // loop, which refused the whole frame and recovered the session (8 recoveries in each 22-minute roam, gates g6 and d6).
        if(translated && packet.native_depth_texture>=0) {
            const auto& fog=impl_->fog_depth;
            // A chain op (the brightpass, the DoF composite) is sized as its guest target (1040x584) while the snapshot is the frame's; it samples
            // the depth by its own normalised coordinates, so only the frame has to match. The size test skipped both on every frame: no bloom
            // and no DoF ("native fog skip ... 1040x584" in the log).
            // native_depth_history: a draw before this frame's snapshot (the water before the fog) reads the previous frame's instead.
            if(!impl_->depth_snapshot_for(packet)) {
                static std::atomic<uint32_t> skipped_logged{0};
                const uint32_t n=skipped_logged.fetch_add(1,std::memory_order_relaxed)+1;
                if(n<=4u || n%4096u==0u) {
                    std::fprintf(stderr,"native fog skip #%u: no depth snapshot for draw %llu (%ux%u, snapshot %s) vs=%016llx ps=%016llx\n",n,
                                 (unsigned long long)packet.draw_id,packet.width,packet.height,fog?"of another frame or size":"absent",
                                 (unsigned long long)packet.vertex_shader.source_hash,(unsigned long long)packet.pixel_shader.source_hash);
                    const auto& kept=impl_->previous_fog_depth;
                    if(RenderSession::depth_history_setting())
                        std::fprintf(stderr,"native fog skip #%u: packet frame %llu chain_op %d; kept snapshot %s frame %llu %ux%u texture %d\n",n,
                                     (unsigned long long)packet.frame_id,packet.chain_op?1:0,kept?"present":"absent",
                                     kept?(unsigned long long)kept->frame:0ull,kept?kept->target.width:0u,kept?kept->target.height:0u,
                                     kept && kept->target.texture?1:0);
                }
                draws.push_back({});
                draws.back().skipped=true;
                continue;
            }
        }
        const bool wide_material=is_wide_material_packet(packet);
        // The compact layout reserves binding 20 for material constants, so a
        // shadow-layered family with nine asset textures cannot place its
        // second native shadow texture there. Give those packets the same
        // 0..31 texture/sampler layout and binding-32 constants used by wide
        // materials.
        bool wide_descriptors=ground || wide_material ||
            (shadow_layered && shadow_offset>=9);
        const bool scene_environment=scene_material && ((packet.vertex_shader.source_hash==0x0C9C861F0B07F49Bull &&
            (packet.pixel_shader.source_hash==0x2E359DDF8C8FB2F0ull||packet.pixel_shader.source_hash==0xB6CE960981B58CC2ull||(packet.pixel_shader.source_hash==0x1E9F04DCBABD7AE5ull||packet.pixel_shader.source_hash==0xB3FCD145CDF460C1ull)||packet.pixel_shader.source_hash==0x0D4F6E005F24DA71ull||packet.pixel_shader.source_hash==0xDD13F86BD7D13E4Cull)) || (packet.vertex_shader.source_hash==0x117ED964325D72C4ull &&
            packet.pixel_shader.source_hash==0x3ECAC3FBB31C94FAull) || (packet.vertex_shader.source_hash==0xACF273A52EE8AC9Aull &&
            (packet.pixel_shader.source_hash==0x103EE3B9F99A45FEull||packet.pixel_shader.source_hash==0x19F010CFC32DF232ull)) ||
            (packet.vertex_shader.source_hash==0xF660E2C6F8C25B8Cull&&packet.pixel_shader.source_hash==0x633E98AB4B7DC314ull) ||
            (packet.vertex_shader.source_hash==0x117ED964325D72C4ull&&packet.pixel_shader.source_hash==0xB6CC68F1C11CCFBEull) ||
            (packet.vertex_shader.source_hash==0x117ED964325D72C4ull&&(packet.pixel_shader.source_hash==0x289AC59C92E69231ull||packet.pixel_shader.source_hash==0x227EEA26D1AC808Dull)) ||
            is_cross_lit_material(packet.vertex_shader.source_hash,packet.pixel_shader.source_hash) || (four_uv_material_texture_count(packet.vertex_shader.source_hash,packet.pixel_shader.source_hash)!=0) || (five_uv_material_texture_count(packet.vertex_shader.source_hash,packet.pixel_shader.source_hash)!=0) ||
            (packet.vertex_shader.source_hash==0xEF0E19B166E9EA75ull&&(packet.pixel_shader.source_hash==0xAA31CCA7AFF6A6C5ull||packet.pixel_shader.source_hash==0xD58BE2A06833FAE1ull)) ||
            (packet.vertex_shader.source_hash==0x73FCB3D9A8812F27ull&&(packet.pixel_shader.source_hash==0x37786BDB18089489ull||packet.pixel_shader.source_hash==0x3F8DC5BC2BA7E98Eull)) || is_refractive_material(packet) || wide_material ||
            (packet.vertex_shader.source_hash==0xDF1F771CD4F2F5B3ull&&packet.pixel_shader.source_hash==0x9BF00102BA5646B6ull));
        const bool scene_atmosphere=packet.abi==DrawPacket::Abi::scene_atmosphere_v1;
        const bool postfx=packet.abi==DrawPacket::Abi::postfx_downsample_v1;
        const bool scene_depth=packet.abi==DrawPacket::Abi::scene_depth_v1;
        const bool scene_depth_textured_v2=packet.abi==DrawPacket::Abi::scene_depth_textured_v2;
        const bool scene_depth_textured=packet.abi==DrawPacket::Abi::scene_depth_textured_v1 || scene_depth_textured_v2;
        const bool ui=packet.abi!=DrawPacket::Abi::authored_color_v1 && !translated && !scene_textured && !native_fog && !scene_material && !scene_atmosphere && !postfx &&
            packet.abi!=DrawPacket::Abi::scene_color_v1 && !scene_depth && !scene_depth_textured;
        const bool textured=ui || scene_textured || native_fog || scene_material || scene_atmosphere || postfx ||
            scene_depth_textured || translated;
        const bool dual_ui=packet.abi==DrawPacket::Abi::ui_dual_fixture_v1 ||
        (packet.abi==DrawPacket::Abi::retail_ui_v1 && packet.vertex_shader.source_hash==0x8AD8A17EC2D63185ull);
        const auto& vs=packet.vertex_shader.spirv;
        const auto& ps=packet.pixel_shader.spirv;
        // The sampled slots the shaders actually declare, from their own SPIR-V: the family tables are a hand-maintained subset, and the two validation
        // failures seen were one class - a material family reading fetch 14 whose draw used binding 28 that its layout did not declare (07988),
        // and a declared fetch whose texture the packet did not stage, left unwritten (08114). The layout is stretched to cover every declared slot and
        // the bind loop fills what the draw did not stage.
        // Both lists are a function of the shader pair, so they are kept per pair (a heavy frame asked ~1,640 times, each merging four copies).
        lap.mark(perf.t_classify);
        const Impl::DeclaredPair& declared_pair=impl_->declared_pair_for(packet);
        lap.mark(perf.t_declared);
        const std::vector<uint32_t>& declared_bindings=declared_pair.sampled;
        // The blocks the shaders declare (retail_constants and the like). A block at 20/21 needs the narrow layout, whose 20/21 are blocks; a sampled
        // binding past 19 needs the wide one, whose 20/21 are fetch 10's texture and sampler. A program that needs both cannot be laid out by either
        // table, and is refused by name instead of being given a layout whose binding 20 is the wrong type (07990).
        const std::vector<uint32_t>& declared_buffers=declared_pair.buffers;
        const bool needs_narrow_blocks = std::find(declared_buffers.begin(),declared_buffers.end(),20u)!=declared_buffers.end() ||
                                         std::find(declared_buffers.begin(),declared_buffers.end(),21u)!=declared_buffers.end();
        const bool needs_wide_fetches = !declared_bindings.empty() && declared_bindings.back()>=20u;
        // A program that declares a block at 20/21 *and* a texture fetch the wide layout needs cannot be described by one Vulkan layout: the two
        // tables put different types at those bindings, and Vulkan allows one type per set binding. That is an artifact-generation question, so the draw
        // is skipped and counted - refusing the whole frame for it turned one family's layout into a black screen.
        const bool unlayoutable=!translated && !postfx && needs_wide_fetches && needs_narrow_blocks;
        if(unlayoutable) {
            static std::atomic<std::uint32_t> logged{0};
            if(logged.fetch_add(1,std::memory_order_relaxed)<8)
                std::fprintf(stderr,"native draw skipped: shader declares a block at binding 20/21 and a texture fetch the wide layout needs "
                                    "(vs=%016llX ps=%016llX)\n",(unsigned long long)packet.vertex_shader.source_hash,
                             (unsigned long long)packet.pixel_shader.source_hash);
            draws.push_back({});
            draws.back().skipped=true;
            continue;
        }
        if(!translated && !postfx && needs_wide_fetches && !(scene_color || scene_depth || scene_depth_textured || native_fog))
            wide_descriptors=true;
        // A family that is wide for its own reasons (ground, a wide material) puts fetch 10's texture and sampler at 20/21, where this program wants its
        // block: neither table can serve it, so it is skipped and counted rather than binding a buffer into a sampled-image slot.
        if(!translated && needs_narrow_blocks && wide_descriptors) {
            static std::atomic<std::uint32_t> logged{0};
            if(logged.fetch_add(1,std::memory_order_relaxed)<8)
                std::fprintf(stderr,"native draw skipped: shader declares a block at binding 20/21 and is laid out with the wide fetch set "
                                    "(vs=%016llX ps=%016llX)\n",(unsigned long long)packet.vertex_shader.source_hash,
                             (unsigned long long)packet.pixel_shader.source_hash);
            draws.push_back({});
            draws.back().skipped=true;
            continue;
        }
        // A translated packet binds no vertex buffer (its program reads the guest memory block below), so its vertices are not copied here too.
        const bool translated_packet=packet.abi==DrawPacket::Abi::scene_translated_v1;
        const uint64_t vb_offset=translated_packet?0:arena.add_owned(packet.vertices.data(),packet.vertices.size(),16);
        // native_index16 (off): indices that fit 16 bits go up as 16-bit, half the bytes into the write-combined arena. Measured slower on the
        // heavy view (i16-1, 36.9 against 39.4 scenes/s): the scan and the narrowing stores cost more than the bytes saved.
        bool index16=false;
        uint64_t ib_offset=0;
        if(impl_->index16 && !packet.indices_empty()) {
            uint32_t highest=0;
            for(size_t i=0;i<packet.indices_size();++i)highest=std::max(highest,packet.indices_data()[i]);
            index16=highest<0xFFFFu;
        }
        if(index16)ib_offset=arena.add_u16(packet.indices_data(),packet.indices_size(),16);
        else ib_offset=arena.add_owned(packet.indices_data(),packet.indices_size()*4,16);
        perf.vertex_bytes+=vertex_bytes(packet)+packet.indices_size()*4;lap.mark(perf.t_buffers);
        std::vector<std::unique_ptr<RenderTexture>> texture;
        std::vector<std::unique_ptr<RenderTextureView>> texture_views;
        std::vector<RecycledBuffer> texture_upload;
        std::vector<RenderTexture*> bound_texture;
        std::vector<std::unique_ptr<RenderSampler>> sampler;
        // Every sampled binding this draw's descriptor set was actually given a texture or sampler for. What the shaders declare but this does not list is
        // filled with the 1x1 stand-in below instead of being left unwritten.
        std::vector<uint32_t> written_bindings;
        bool needs_dummy=false;
        RecycledSet descriptors;
        RenderDescriptorRange ranges[]={{RenderDescriptorRangeType::TEXTURE,ui_texture_binding,1},
                                        {RenderDescriptorRangeType::SAMPLER,ui_sampler_binding,1},
                                        {RenderDescriptorRangeType::TEXTURE,2,1},{RenderDescriptorRangeType::SAMPLER,3,1},
                                        {RenderDescriptorRangeType::TEXTURE,4,1},{RenderDescriptorRangeType::SAMPLER,5,1},
                                        {RenderDescriptorRangeType::TEXTURE,6,1},{RenderDescriptorRangeType::SAMPLER,7,1},
                                        {RenderDescriptorRangeType::TEXTURE,8,1},{RenderDescriptorRangeType::SAMPLER,9,1},
                                        {RenderDescriptorRangeType::TEXTURE,10,1},{RenderDescriptorRangeType::SAMPLER,11,1},
                                        {RenderDescriptorRangeType::TEXTURE,12,1},{RenderDescriptorRangeType::SAMPLER,13,1},
                                        {RenderDescriptorRangeType::TEXTURE,14,1},{RenderDescriptorRangeType::SAMPLER,15,1},
                                        {RenderDescriptorRangeType::TEXTURE,16,1},{RenderDescriptorRangeType::SAMPLER,17,1},
                                        {RenderDescriptorRangeType::TEXTURE,18,1},{RenderDescriptorRangeType::SAMPLER,19,1},
                                        {RenderDescriptorRangeType::STRUCTURED_BUFFER,20,1},
                                        // The translated vertex program reads the guest
                                        // vertex bank while its fragment reads the pixel
                                        // bank; a binding is shared across stages, so the
                                        // second bank needs its own.
                                        {RenderDescriptorRangeType::STRUCTURED_BUFFER,21,1}};
        // A translated pair's layout: the program's own texture bindings at
        // `fetch * 2` / `fetch * 2 + 1`, then the guest constant blocks and the
        // guest vertex memory. Bindings 40..46 are reserved for this form and
        // are not part of any bridge layout.
        // Reused by every draw on this thread: the layout cache and the set capture copy what they keep, so nothing holds it past the draw.
        thread_local std::vector<RenderDescriptorRange> translated_ranges;
        translated_ranges.clear();
        if(translated) {
            translated_ranges.reserve(packet.texture_bindings.size()*2+7);
            for(const uint32_t binding:packet.texture_bindings) {
                translated_ranges.emplace_back(RenderDescriptorRangeType::TEXTURE,binding,1);
                translated_ranges.emplace_back(RenderDescriptorRangeType::SAMPLER,binding+1,1);
            }
            for(const uint32_t binding:{40u,41u,42u,43u,44u,45u})
                translated_ranges.emplace_back(RenderDescriptorRangeType::CONSTANT_BUFFER,binding,1);
            translated_ranges.emplace_back(RenderDescriptorRangeType::STRUCTURED_BUFFER,46,1);
        }
        const bool cached_set=translated && impl_->translated_set_cache;   // native_translated_set_cache
        // native_translated_sets_persistent: this draw's set may come from the session's cache only if every image it binds has a session owner
        // (cleared by any binding this pass owns alone or whose lifetime is a frame's: cascades, fog depth, resolve targets, postfx sources).
        bool persistent_set=cached_set && impl_->translated_sets_persistent;
        bool in_ring=false,memory_resident=false;   // where this draw's translated blocks went (the ring) and its guest memory (the resident ring)
        Impl::BindingMemo* memo_entry=nullptr;   // this draw's binding memo entry, hit or just made (native_translated_binding_memo)
        // The fixed range a cached translated set binds the guest memory with: the resident ring's slack (every entry has that much past it), the
        // translated ring's, or the pass's own (a set in the pass arena lives one pass).
        const auto memory_range_for=[&]() -> uint64_t {
            return memory_resident?Impl::ResidentGuestMemory::slack:in_ring?Impl::kRingMemoryRange:translated_memory_range;
        };
        thread_local std::vector<uint64_t> bound_serials;
        bound_serials.clear();
        VkDescriptorSet translated_set=VK_NULL_HANDLE;
        std::array<uint32_t,7> dynamic_offsets{};
        // native_clothing_bind_log: this draw is a clothing receiver in a burst; which way its set was found, and the handles its writes named.
        const bool clothing_bind=translated && clothing_bind_wanted(packet);
        const char* clothing_path=cached_set?"full-cached":"full-plume";
        thread_local std::map<uint32_t,uint64_t> clothing_intended;
        bool clothing_memo_hit=false;
        if(clothing_bind)clothing_intended.clear();
        std::vector<RenderDescriptorRange> ground_ranges;
        if(wide_descriptors) {
            ground_ranges.reserve(34);
            for(uint32_t fetch=0;fetch<16;++fetch) {
                ground_ranges.emplace_back(RenderDescriptorRangeType::TEXTURE,fetch*2,1);
                ground_ranges.emplace_back(RenderDescriptorRangeType::SAMPLER,fetch*2+1,1);
            }
            ground_ranges.emplace_back(RenderDescriptorRangeType::STRUCTURED_BUFFER,32,1);
            ground_ranges.emplace_back(RenderDescriptorRangeType::STRUCTURED_BUFFER,33,1);
        }
        // How many ranges the chosen table declares. The narrow tables are dense from binding 0, so the count is also the highest binding plus one - and a
        // write past it lands in the wrong binding (VUID-VkWriteDescriptorSet-dstArrayElement-00321) or on a slot the layout does not have. A UI packet got
        // two ranges whatever its shader declared, so a batch with two textures, or a shader reading binding 16, wrote outside its own layout; the count now
        // covers what this draw stages and what both stages declare (the narrow table has 22 ranges, so up to binding 21).
        uint32_t layout_ranges=translated?uint32_t(translated_ranges.size()):(wide_descriptors?34u:scene_material?22u:
            ((dual_ui || scene_atmosphere || (postfx && packet.textures.size()==2))?4u:2u));
        if(!translated && !wide_descriptors && !scene_material) {
            const uint32_t staged=uint32_t(packet.textures.size()*2u);
            const uint32_t declared=declared_bindings.empty()?0u:declared_bindings.back()+2u;
            layout_ranges=std::min(22u,std::max(layout_ranges,std::max(staged,declared)));
            // Past the narrow table's last range there is no slot to write: skip the draw instead of writing outside the layout.
            if(declared>22u) {
                static std::atomic<std::uint32_t> logged{0};
                if(logged.fetch_add(1,std::memory_order_relaxed)<8)
                    std::fprintf(stderr,"native draw skipped: shader declares a sampled binding past the narrow layout's last range (21) "
                                        "(vs=%016llX ps=%016llX)\n",(unsigned long long)packet.vertex_shader.source_hash,
                                 (unsigned long long)packet.pixel_shader.source_hash);
                draws.push_back({});
                draws.back().skipped=true;
                continue;
            }
        }
        RenderDescriptorSetDesc set_desc(translated?translated_ranges.data():(wide_descriptors?ground_ranges.data():ranges),layout_ranges);
        const bool postfx_modulate=postfx && !packet.pixel_constants.empty();
        RenderPushConstantRange push_range(0,0,0,native_fog?68u:(ground||shadow_layered||native_raster_material_packet(packet)||scene_color)?8u:scene_material?sizeof(MaterialPush):(scene_world_textured?20u:((scene_depth_textured_v2 || scene_atmosphere)?sizeof(float):(dual_ui?sizeof(dual::UiDualPush):(postfx_modulate?packet.pixel_constants.size()*16:sizeof(UiDdPush))))),RenderShaderStageFlag::VERTEX|RenderShaderStageFlag::PIXEL);
        dual::UiDualPush push{};
        MaterialPush material_push{};
        float depth_alpha_reference=0;
        std::array<uint32_t,17> sampled_pixel_constants{};
        RenderPipelineLayoutDesc layout_desc;
        layout_desc.allowInputLayout = true;
        if(textured) {
            if(!cached_set) {
                descriptors=rent_set(impl_->sets,set_desc,[&] {return device->createDescriptorSet(set_desc);}); checked<VulkanDescriptorSet>(descriptors);
            }
            // Every write of this draw's set, sent once when this block ends; for a cached translated set, kept for the cache lookup below.
            DescriptorWrites writes=cached_set?DescriptorWrites(translated_ranges.data()):DescriptorWrites(descriptors.get());
            lap.mark(perf.t_descriptors);
            // Plume's setters take the *flattened descriptor index* of the set
            // layout, not the shader binding; the bridge layouts are dense so the
            // two coincide, and the translated layout is not. Its ranges are laid
            // out as each texture slot's image and sampler (2 per slot, in packet
            // order), then the guest constant blocks 40..46.
            const auto descriptor_index=[&](uint32_t binding) -> uint32_t {
                if(!translated)return binding;
                if(binding>=40 && binding<=46)return 2u*uint32_t(packet.texture_bindings.size())+(binding-40);
                for(size_t slot=0;slot<packet.texture_bindings.size();++slot) {
                    if(binding==packet.texture_bindings[slot])return uint32_t(slot)*2;
                    if(binding==packet.texture_bindings[slot]+1)return uint32_t(slot)*2+1;
                }
                throw Error(ErrorCode::invalid_input,("Translated descriptor binding outside the layout: "+std::to_string(binding)).c_str());
            };
            if(native_fog) {
                if(!impl_->fog_depth || impl_->fog_depth->consumed || impl_->fog_depth->frame!=packet.frame_id ||
                   impl_->fog_depth->order!=(packet.depth_resolve_order?packet.depth_resolve_order:packet.draw_id) || impl_->fog_depth->target.width!=packet.width ||
                   impl_->fog_depth->target.height!=packet.height)
                    throw Error(ErrorCode::invalid_input,"Native fog depth snapshot unavailable/mismatched");
                persistent_set=false;   // a frame's resource, not the session's
                writes.setTexture(0,impl_->fog_depth->target.texture.get(),RenderTextureLayout::SHADER_READ);
                read_attachment(impl_->fog_depth->target.attachment,packet.draw_id,0);
                RenderSamplerDesc sd;sd.minFilter=sd.magFilter=RenderFilter::LINEAR;
                sd.addressU=sd.addressV=RenderTextureAddressMode::CLAMP;sd.minLOD=sd.maxLOD=0;
                writes.setSampler(1,impl_->sampler_for(sd));
                written_bindings.push_back(0u);written_bindings.push_back(1u);
            }
            struct ShadowBound {RenderTexture* image=nullptr;RenderTextureView* view=nullptr;uint64_t attachment=0,serial=0;bool resolved=false;};
            const auto bind_shadow=[&](size_t cascade,uint32_t binding) -> ShadowBound {
                const auto sampled=spirv_sampled_image(packet.pixel_shader.spirv,0,binding,packet.pixel_shader.spirv_digest);
                const auto multisampled=spirv_image_multisampled(packet.pixel_shader.spirv,0,binding,packet.pixel_shader.spirv_digest);
                // Some material variants reserve shadow slots but do not use them: a slot the shader declares *no* image at is skipped. It used to skip
                // whenever the image was not declared multisampled, which made the resolved-2D path below unreachable: a family that reads the cascade as a
                // plain 2D image got no descriptor at all, and reading it is exactly the invalid-descriptor draw Vulkan validation reported (binding 28,
                // "fetch14_texture") and the class that can hang the GPU.
                if(!multisampled && !sampled)return {};
                auto& shadow=impl_->shadow_depth.at(cascade);
                if(shadow.frame!=packet.frame_id || (shadow.samples!=1 && shadow.samples!=2) || (*multisampled && shadow.samples!=2))
                    throw Error(ErrorCode::invalid_input,"Native shadow sample interface/frame mismatch");
                const bool resolved=!*multisampled && shadow.samples==2;
                auto* image=resolved?shadow.resolved.get():shadow.texture.get();
                if(!image)throw Error(ErrorCode::invalid_input,"Native shadow sampled target unavailable");
                // A translated program samples the cascade as a 2D array too; a
                // one-layer array view over the cascade image is exactly what its
                // sampler declares.
                RenderTextureView* array_view=nullptr;
                if(sampled && sampled->arrayed) {
                    auto& cached=resolved?shadow.resolved_array_view:shadow.array_view;
                    if(!cached) {
                        cached=image->createTextureView(RenderTextureViewDesc::Texture2DArray(scene_depth_format()));
                        if(!cached)throw Error(ErrorCode::creation,"Cascade 2D array view");
                    }
                    array_view=cached.get();
                }
                // A frame's image unless native_persistent_cascades made it the session's (its serial joins the set's key).
                const uint64_t serial=resolved?shadow.resolved_serial:shadow.serial;
                if(serial)bound_serials.push_back(serial);
                else persistent_set=false;
                writes.setTexture(descriptor_index(binding),image,RenderTextureLayout::SHADER_READ,array_view);
                // The sampler of a cascade slot is not a separate binding: the shadow image is sampled with the draw's own sampler path, so only the
                // texture slot is recorded as written (a dummy sampler there would be harmless but pointless).
                written_bindings.push_back(binding);
                const uint64_t attachment=resolved?shadow.resolved_attachment:shadow.attachment;
                read_attachment(attachment,packet.draw_id,binding);
                return {image,array_view,attachment,serial,resolved};
            };
            size_t translated_cascade_index=0;
            // Measurement (native_pair_textures): every pair's bound texture hashes, once per pair, so a family can be found by the texture it is known to
            // sample instead of by guessing pairs. Hashing a texture's whole payload is megabytes of work a bind, so it is done only for a pair that has not
            // been logged yet and only when the trace is on: committed once without the guard, it hashed every payload of every draw and cost the Deck more
            // than a second a present (d52be1b1; the centre roam fell from about 22 to 0.25 presents a second).
            bool log_pair_textures = false;
            std::vector<uint64_t> bound_hashes;
            {
                static std::mutex pair_log_mutex;
                static std::set<std::pair<uint64_t,uint64_t>> pair_logged;
                if (impl_->pair_texture_trace) {
                    std::lock_guard lock(pair_log_mutex);
                    log_pair_textures = pair_logged.emplace(packet.vertex_shader.source_hash, packet.pixel_shader.source_hash).second;
                }
            }
            // native_translated_binding_memo: the bind loop's result for this draw's binding signature, if a valid one is kept.
            const auto memo_texture_ok=[&](size_t i) {
                const auto& t=packet.textures[i];
                if(Impl::cascade_texture(t))return translated && i<packet.texture_bindings.size() && impl_->session_cascade(packet,packet.texture_bindings[i])!=nullptr;
                return t.shared_rgba && t.format!=TexturePacket::Format::d24fs8_bits;
            };
            bool memo_textures_ok=true;
            for(size_t i=0;i<packet.textures.size() && memo_textures_ok;++i)memo_textures_ok=memo_texture_ok(i);
            const bool memo_candidate=persistent_set && impl_->translated_binding_memo && !log_pair_textures && packet.native_depth_texture<0 &&
                (!packet.textures.empty() || impl_->lean_untextured) && memo_textures_ok;
            bool memo_hit=false,memo_ok=memo_candidate;
            uint64_t memo_key=0;
            thread_local std::vector<Impl::BindingMemo::Texture> memo_textures;
            memo_textures.clear();
            if(memo_candidate) {
                memo_key=packet.pixel_shader.spirv_digest*0x9E3779B97F4A7C15ull^packet.pixel_shader.spirv.size();
                const auto mix=[&](uint64_t value) {memo_key=(memo_key^value)*0xFF51AFD7ED558CCDull;memo_key^=memo_key>>32;};
                for(const uint32_t binding:packet.texture_bindings)mix(binding);
                for(size_t i=0;i<packet.textures.size();++i) {
                    const auto& t=packet.textures[i];
                    if(Impl::cascade_texture(t))mix(Impl::cascade_key(*impl_->session_cascade(packet,packet.texture_bindings[i])));
                    else mix(uint64_t(reinterpret_cast<uintptr_t>(t.shared_rgba.get())));
                    for(const uint32_t value:memo_sampler_state(t))mix(value);
                }
                if(const auto bucket=impl_->binding_memos.find(memo_key);bucket!=impl_->binding_memos.end())
                    for(auto& memo:bucket->second) {
                        if(impl_->memo_stale(memo) || memo.resolve_epoch!=impl_->resolve_epoch)continue;
                        if(memo.digest!=packet.pixel_shader.spirv_digest || memo.spirv_size!=packet.pixel_shader.spirv.size() ||
                           memo.texture_bindings!=packet.texture_bindings || memo.textures.size()!=packet.textures.size())continue;
                        bool same=true;
                        for(size_t i=0;i<memo.textures.size() && same;++i) {
                            const auto& m=memo.textures[i];const auto& t=packet.textures[i];
                            if(m.cascade>=0) {same=impl_->memo_cascade_matches(m,packet,t);continue;}
                            same=m.snapshot==t.shared_rgba.get() && m.width==t.width && m.height==t.height && m.row_bytes==t.row_bytes &&
                                 m.format==uint32_t(t.format) && m.dimension==uint32_t(t.dimension) && m.guest_address==t.guest_address &&
                                 m.sampler_state==memo_sampler_state(t) && m.mips==t.mips;
                        }
                        if(!same)continue;
                        // The loop's effects for each texture, in its order: the resident entry's last use, no upload, the image and sampler.
                        for(size_t i=0;i<memo.textures.size();++i) {
                            const auto& m=memo.textures[i];const auto& t=packet.textures[i];
                            if(m.cascade>=0) {
                                // A session cascade (native_persistent_cascades): bound as bind_shadow binds it, its read in the ledger.
                                texture.emplace_back();texture_upload.emplace_back();bound_texture.emplace_back();sampler.emplace_back();
                                if(m.bound) {
                                    const auto& shadow=impl_->shadow_depth[size_t(m.cascade)];
                                    writes.setTexture(descriptor_index(m.binding),m.bound,RenderTextureLayout::SHADER_READ,m.view);
                                    written_bindings.push_back(m.binding);
                                    read_attachment(m.resolved?shadow.resolved_attachment:shadow.attachment,packet.draw_id,m.binding);
                                    bound_serials.push_back(m.serial);
                                }
                                writes.setSampler(descriptor_index(m.binding+1),m.sampler);
                                written_bindings.push_back(m.binding+1);
                                continue;
                            }
                            static_cast<Impl::ResidentTexture*>(m.entry)->last_use=impl_->pass_serial;
                            texture.emplace_back();texture_upload.emplace_back();bound_texture.push_back(m.bound);
                            writes.setTexture(descriptor_index(m.binding),m.bound,RenderTextureLayout::SHADER_READ,m.view);
                            writes.setSampler(descriptor_index(m.binding+1),m.sampler);
                            written_bindings.push_back(m.binding);written_bindings.push_back(m.binding+1);
                            bound_serials.push_back(m.serial);
                            ++reused_texture_bindings;++texture_bindings;++perf.texture_resident_hits;
                            // Looked up first: emplace builds the entry (a copy of the mips) before it finds the key already there, every draw.
                            if(m.shared && !shared_textures.contains(m.snapshot))
                                shared_textures.emplace(m.snapshot,SharedTexture{m.bound,m.view,t.dimension,t.width,t.height,t.row_bytes,t.format,t.mips,
                                                                                 m.serial,static_cast<Impl::ResidentTexture*>(m.entry)});
                        }
                        memo.last_use=impl_->pass_serial;
                        memo_entry=&memo;
                        memo_hit=true;clothing_memo_hit=true;
                        if((++impl_->binding_memo_hits&0xFFFFu)==0)
                            std::fprintf(stderr,"native binding memo: hits=%llu misses=%llu entries=%zu resident_epoch=%llu resolve_epoch=%llu\n",
                                         (unsigned long long)impl_->binding_memo_hits,(unsigned long long)impl_->binding_memo_misses,impl_->binding_memo_count,
                                         (unsigned long long)impl_->resident_epoch,(unsigned long long)impl_->resolve_epoch);
                        break;
                    }
            }
            if(!memo_hit)
            for(size_t index=0;index<packet.textures.size();++index) {
            const auto& t=packet.textures[index];
            const bool cascade_marker=translated && t.format==TexturePacket::Format::d24fs8_bits && t.rgba.size()==4;
            const uint32_t binding=translated?packet.texture_bindings[index]:ground?ground_material_fetch(*ground,uint32_t(index))*2:uint32_t(index)*2;
            const auto payload=t.bytes();
            const char* how="created";
            if(cascade_marker) {
                if(translated_cascade_index>=2 || impl_->shadow_depth.size()!=2)
                    throw Error(ErrorCode::invalid_input,"Translated pair requires both native shadow cascades");
                ++translated_cascade_index;
                // The cascade is the fetch's, not the slot order's: fetch 14 samples cascade 0 (its texel scale is c143.x, the extent the material path
                // checks against cascade 0) and fetch 15 cascade 1 (c143.y). A translated ABI lists its slots in instruction order, and a pixel program
                // that samples fetch 15 first (A6C61FE21ED264EE/737360EDE3DFF6C4, the tutorial's floor) had its two cascades swapped: each read with the
                // other's projection - shadow wedges across the floor, far NPCs' shadows landing near the camera (the factory).
                // The mapped image binding is fetch * 2 (28 for fetch 14, 30 for fetch 15).
                if(binding!=28u && binding!=30u)
                    throw Error(ErrorCode::invalid_input,"Translated cascade binding is not fetch 14 or 15");
                const size_t cascade=binding==28u?0u:1u;
                const auto& shadow=impl_->shadow_depth[cascade];
                if(shadow.frame!=packet.frame_id || (shadow.samples!=1 && shadow.samples!=2))
                    throw Error(ErrorCode::invalid_input,"Translated cascade sample interface/frame mismatch");
                texture.emplace_back();texture_upload.emplace_back();bound_texture.emplace_back();sampler.emplace_back();
                const auto cascade_bound=bind_shadow(cascade,binding);
                // A translated pair has a sampler binding per fetch (binding + 1, "xe_sampler14/15"), unlike the hand-written materials whose cascade
                // slots carry none: left unwritten it was an undefined sampler on every shadow-receiving translated draw (Vulkan validation
                // VUID-vkCmdDrawIndexed-None-08114, binding 29) - the skater clothing's flickering self-shadow.
                RenderSamplerDesc cascade_sd;
                cascade_sd.minFilter=t.min_filter==TexturePacket::Filter::nearest?RenderFilter::NEAREST:RenderFilter::LINEAR;
                cascade_sd.magFilter=t.mag_filter==TexturePacket::Filter::nearest?RenderFilter::NEAREST:RenderFilter::LINEAR;
                cascade_sd.addressU=cascade_sd.addressV=RenderTextureAddressMode::CLAMP;cascade_sd.minLOD=cascade_sd.maxLOD=0;
                RenderSampler* cascade_sampler=impl_->sampler_for(cascade_sd);
                writes.setSampler(descriptor_index(binding+1),cascade_sampler);
                written_bindings.push_back(binding+1u);
                if(memo_candidate) {
                    // native_persistent_cascades: the memo names the cascade by slot and serial; a slot the program does not declare binds nothing.
                    if(cascade_bound.image && !cascade_bound.serial) memo_ok=false;
                    else {
                        Impl::BindingMemo::Texture entry{};
                        entry.width=t.width;entry.height=t.height;entry.format=uint32_t(t.format);entry.sampler_state=memo_sampler_state(t);
                        entry.binding=binding;entry.bound=cascade_bound.image;entry.view=cascade_bound.view;entry.sampler=cascade_sampler;
                        entry.serial=cascade_bound.serial;entry.cascade=int32_t(cascade);entry.resolved=cascade_bound.resolved;
                        memo_textures.push_back(std::move(entry));
                    }
                }
                continue;
            }
            if((ground && index>=ground->asset_textures) || (shadow_layered && index>=shadow_offset)) {
                if(impl_->shadow_depth.size()!=2)throw Error(ErrorCode::invalid_input,"Material requires both native shadow cascades");
                const size_t cascade=index-(ground?ground->asset_textures:shadow_offset);const auto& shadow=impl_->shadow_depth[cascade];
                const float extent=std::bit_cast<float>(packet.pixel_constants[143][cascade]);
                if(!std::isfinite(extent)||extent!=shadow.width||extent!=shadow.height||shadow.frame!=packet.frame_id)
                    throw Error(ErrorCode::invalid_input,"Material shadow target identity/extent mismatch");
                texture.emplace_back();texture_upload.emplace_back();bound_texture.emplace_back();sampler.emplace_back();
                bind_shadow(cascade,binding);
                continue;
            }
            if(scene_material && !scene_environment && index+2>=packet.textures.size() && impl_->shadow_depth.size()==2) {
                const size_t shadow=index-(packet.textures.size()-2);
                texture.emplace_back();texture_upload.emplace_back();bound_texture.emplace_back();sampler.emplace_back();
                bind_shadow(shadow,12+shadow*2);
                continue;
            }
            const RenderFormat texture_formats[]={format,RenderFormat::BC1_UNORM,RenderFormat::BC3_UNORM,RenderFormat::BC5_UNORM,RenderFormat::R32_FLOAT,RenderFormat::R32_FLOAT};
            if(postfx && link_postfx && index==0) {
                texture.emplace_back();texture_upload.emplace_back();bound_texture.emplace_back();
                RenderSamplerDesc sd;
                sd.minFilter=t.min_filter==TexturePacket::Filter::nearest?RenderFilter::NEAREST:RenderFilter::LINEAR;
                sd.magFilter=t.mag_filter==TexturePacket::Filter::nearest?RenderFilter::NEAREST:RenderFilter::LINEAR;
                sd.addressU=t.address_u==TexturePacket::Address::clamp?RenderTextureAddressMode::CLAMP:RenderTextureAddressMode::WRAP;
                sd.addressV=t.address_v==TexturePacket::Address::clamp?RenderTextureAddressMode::CLAMP:RenderTextureAddressMode::WRAP;
                sd.minLOD=sd.maxLOD=0;
                RenderSampler* postfx_sampler=impl_->sampler_for(sd);
                persistent_set=false;   // a frame's resource, not the session's
                writes.setTexture(0,impl_->selected_postfx_source?impl_->selected_postfx_source->texture.get():impl_->postfx_source.get(),RenderTextureLayout::SHADER_READ);
                read_attachment(impl_->selected_postfx_source?impl_->selected_postfx_source->attachment:impl_->postfx_source_id,packet.draw_id,0);
                writes.setSampler(1,postfx_sampler);
                written_bindings.push_back(0u);written_bindings.push_back(1u);
                continue;
            }
            if(postfx && impl_->selected_postfx_second_source && index==1) {
                texture.emplace_back();texture_upload.emplace_back();bound_texture.emplace_back();
                RenderSamplerDesc sd;
                sd.minFilter=t.min_filter==TexturePacket::Filter::nearest?RenderFilter::NEAREST:RenderFilter::LINEAR;
                sd.magFilter=t.mag_filter==TexturePacket::Filter::nearest?RenderFilter::NEAREST:RenderFilter::LINEAR;
                sd.addressU=t.address_u==TexturePacket::Address::clamp?RenderTextureAddressMode::CLAMP:RenderTextureAddressMode::WRAP;
                sd.addressV=t.address_v==TexturePacket::Address::clamp?RenderTextureAddressMode::CLAMP:RenderTextureAddressMode::WRAP;
                sd.minLOD=sd.maxLOD=0;
                RenderSampler* second_sampler=impl_->sampler_for(sd);
                persistent_set=false;   // a frame's resource, not the session's
                writes.setTexture(2,impl_->selected_postfx_second_source->texture.get(),RenderTextureLayout::SHADER_READ);
                read_attachment(impl_->selected_postfx_second_source->attachment,packet.draw_id,2);
                writes.setSampler(3,second_sampler);
                written_bindings.push_back(2u);written_bindings.push_back(3u);
                continue;
            }
            // The frame's own depth, where a translated program samples the title's depth resolve (the fog's fetch 0, r32 float): the guest's copy of
            // it is never written in zero emulation, so its bytes were zero and the fog shaded the whole frame - sky included - as if at depth 0. The
            // presenter renders the frame's prefix with render_pass_for_fog, which snapshots the resolved depth; it is bound here as a 2D array.
            if(translated && packet.native_depth_texture>=0 && index==size_t(packet.native_depth_texture)) {
                auto* fog=const_cast<Impl::FogDepth*>(impl_->depth_snapshot_for(packet));
                if(!fog)
                    throw Error(ErrorCode::invalid_input,"Translated depth input: no depth snapshot for this frame");
                const bool history=!impl_->fog_depth || fog!=&*impl_->fog_depth;
                if(history) {
                    static std::atomic<uint32_t> history_logged{0};
                    if(history_logged.fetch_add(1,std::memory_order_relaxed)<4u)
                        std::fprintf(stderr,"native depth history: draw=%llu frame=%llu vs=%016llx ps=%016llx samples the depth snapshot of frame %llu (%ux%u)\n",
                                     (unsigned long long)packet.draw_id,(unsigned long long)packet.frame_id,
                                     (unsigned long long)packet.vertex_shader.source_hash,(unsigned long long)packet.pixel_shader.source_hash,
                                     (unsigned long long)fog->frame,fog->target.width,fog->target.height);
                }
                if(!fog->array_view) {
                    fog->array_view=fog->target.texture->createTextureView(RenderTextureViewDesc::Texture2DArray(RenderFormat::R32_FLOAT));
                    if(!fog->array_view)throw Error(ErrorCode::creation,"Translated depth input array view");
                }
                {
                    static std::atomic<uint32_t> logged{0};
                    if(logged.fetch_add(1,std::memory_order_relaxed)<3u) {
                        float scale_x=0.f,scale_y=0.f;
                        if(packet.param_gen_scale_offset_x>=0)std::memcpy(&scale_x,reinterpret_cast<const uint8_t*>(packet.system_constants.data())+packet.param_gen_scale_offset_x,4);
                        if(packet.param_gen_scale_offset_y>=0)std::memcpy(&scale_y,reinterpret_cast<const uint8_t*>(packet.system_constants.data())+packet.param_gen_scale_offset_y,4);
                        std::fprintf(stderr,"translated depth input bound: draw=%llu binding=%u snapshot=%ux%u packet=%ux%u viewport=%g,%g,%g,%g param_gen_scale=%g,%g\n",
                            (unsigned long long)packet.draw_id,binding,fog->target.width,fog->target.height,packet.width,packet.height,
                            packet.viewport[0],packet.viewport[1],packet.viewport[2],packet.viewport[3],scale_x,scale_y);
                    }
                }
                texture.emplace_back();texture_upload.emplace_back();bound_texture.push_back(fog->target.texture.get());
                RenderSamplerDesc depth_sd;
                depth_sd.minFilter=t.min_filter==TexturePacket::Filter::nearest?RenderFilter::NEAREST:RenderFilter::LINEAR;
                depth_sd.magFilter=t.mag_filter==TexturePacket::Filter::nearest?RenderFilter::NEAREST:RenderFilter::LINEAR;
                depth_sd.addressU=depth_sd.addressV=RenderTextureAddressMode::CLAMP;depth_sd.minLOD=depth_sd.maxLOD=0;
                persistent_set=false;   // a frame's resource, not the session's
                writes.setTexture(descriptor_index(binding),fog->target.texture.get(),RenderTextureLayout::SHADER_READ,fog->array_view.get());
                writes.setSampler(descriptor_index(binding+1),impl_->sampler_for(depth_sd));
                // The previous frame's snapshot has left the execution ledger with its frame (retire_frame); it is only read, as a resolve target is.
                if(!history)read_attachment(fog->target.attachment,packet.draw_id,binding);
                written_bindings.push_back(binding);written_bindings.push_back(binding+1u);
                continue;
            }
            // A texture whose guest address is one the title resolved a natively rendered pass into: bind the native target those pixels were blitted into
            // (RenderSession::resolve_region) instead of uploading guest memory our path never wrote.
            if(t.guest_address!=0u) {
                const auto resolved=impl_->resolve_targets.find(t.guest_address&0x1FFFFFFFu);
                if(resolved!=impl_->resolve_targets.end() && resolved->second.texture) {
                    texture.emplace_back();texture_upload.emplace_back();
                    bound_texture.push_back(resolved->second.texture.get());
                    RenderSamplerDesc resolve_sd;
                    resolve_sd.minFilter=t.min_filter==TexturePacket::Filter::nearest?RenderFilter::NEAREST:RenderFilter::LINEAR;
                    resolve_sd.magFilter=t.mag_filter==TexturePacket::Filter::nearest?RenderFilter::NEAREST:RenderFilter::LINEAR;
                    resolve_sd.addressU=t.address_u==TexturePacket::Address::clamp?RenderTextureAddressMode::CLAMP:RenderTextureAddressMode::WRAP;
                    resolve_sd.addressV=t.address_v==TexturePacket::Address::clamp?RenderTextureAddressMode::CLAMP:RenderTextureAddressMode::WRAP;
                    resolve_sd.minLOD=0;resolve_sd.maxLOD=0;
                    // Through descriptor_index, as every other setter: a translated layout is not dense, and the raw binding (2 x fetch) wrote past
                    // a one-texture layout's end - plume's bounds check is an assert, compiled out - and corrupted the heap. The Deck's menu
                    // aborts ("free(): invalid pointer", double free; SIGSEGV in VulkanDescriptorSet::setDescriptor).
                    // A translated program samples it as a 2D array (the ordered postfx chain): a one-layer array view, kept on the target.
                    RenderTextureView* resolve_view=resolved->second.view.get();
                    if(translated) {
                        const auto sampled=spirv_sampled_image(packet.pixel_shader.spirv,0,binding,packet.pixel_shader.spirv_digest);
                        if(sampled && sampled->arrayed) {
                            if(!resolved->second.array_view) {
                                resolved->second.array_view=resolved->second.texture->createTextureView(
                                    RenderTextureViewDesc::Texture2DArray(RenderFormat::R8G8B8A8_UNORM));
                                if(!resolved->second.array_view)throw Error(ErrorCode::creation,"Resolve target 2D array view");
                            }
                            resolve_view=resolved->second.array_view.get();
                        }
                    }
                    // The sheet's fetch swizzle names alpha one (TexturePacket::alpha_one): a view whose alpha is ONE, so the composite's alpha
                    // test and blend see an opaque texel as the console's do. The texture's own alpha (whatever the pass wrote) is untouched.
                    if(t.alpha_one && resolve_view==resolved->second.view.get()) {
                        if(!resolved->second.alpha_one_view) {
                            auto desc=RenderTextureViewDesc::Texture2D(RenderFormat::R8G8B8A8_UNORM);
                            desc.componentMapping=RenderComponentMapping(RenderSwizzle::IDENTITY,RenderSwizzle::IDENTITY,RenderSwizzle::IDENTITY,
                                                                         RenderSwizzle::ONE);
                            resolved->second.alpha_one_view=resolved->second.texture->createTextureView(desc);
                            if(!resolved->second.alpha_one_view)throw Error(ErrorCode::creation,"Resolve target alpha-one view");
                        }
                        resolve_view=resolved->second.alpha_one_view.get();
                    }
                    persistent_set=false;   // a resolve target is replaced when its region's size changes
                    writes.setTexture(descriptor_index(binding),resolved->second.texture.get(),RenderTextureLayout::SHADER_READ,
                                            resolve_view);
                    writes.setSampler(descriptor_index(binding+1),impl_->sampler_for(resolve_sd));
                    written_bindings.push_back(binding);written_bindings.push_back(binding+1u);
                    {
                        static std::mutex resolve_trace_mutex;
                        static std::map<uint32_t,uint32_t> resolve_trace_counts;
                        std::lock_guard lock(resolve_trace_mutex);
                        const uint32_t n=++resolve_trace_counts[t.guest_address&0x1FFFFFFFu];
                        if(n==1u||(n%1024u)==0u) {
                            std::fprintf(stderr,"native resolve bind: guest=%08X binding=%u textures=%zu abi=%u imageView=%d pass=%llu binds=%u\n",
                                         t.guest_address,binding,packet.textures.size(),uint32_t(packet.abi),
                                         dynamic_cast<VulkanTexture*>(resolved->second.texture.get())->imageView?1:0,
                                         (unsigned long long)impl_->pass_serial,(unsigned)reused_texture_bindings);
                            // What the draw itself says: a quad that blends to nothing or samples outside its texture is invisible with a correct binding.
                            std::fprintf(stderr,"native resolve quad: verts=%zu indices=%zu blend=%d src=%u dst=%u op=%u mask=%u alpha_test=%d ref=%.3f compare=%u "
                                         "size=%ux%u scissor=%d,%d..%d,%d depth_test=%d write=%d\n",
                                         packet.vertices.size(),packet.indices_size(),packet.blend?1:0,uint32_t(packet.color_blend.source),
                                         uint32_t(packet.color_blend.destination),uint32_t(packet.color_blend.operation),packet.color_write_mask,
                                         packet.alpha_test?1:0,double(packet.alpha_reference),uint32_t(packet.alpha_compare),packet.width,packet.height,
                                         packet.scissor[0],packet.scissor[1],packet.scissor[2],packet.scissor[3],packet.depth_test?1:0,packet.depth_write?1:0);
                            if(packet.vertices.size()>=112u) {
                                const float* v=reinterpret_cast<const float*>(packet.vertices.data());
                                std::fprintf(stderr,"native resolve quad v0: pos=(%.1f,%.1f,%.1f,%.1f) uv=(%.4f,%.4f) colour=(%.3f,%.3f,%.3f,%.3f) stride=%zu\n",
                                             v[0],v[1],v[2],v[3],v[8],v[9],v[12],v[13],v[14],v[15],sizeof(float)*28);
                            }
                            std::fprintf(stderr,"native resolve quad indices:");
                            for(size_t i=0;i<packet.indices_size()&&i<8u;++i) std::fprintf(stderr," %u",packet.indices_data()[i]);
                            std::fprintf(stderr,"  pixel_constants:");
                            for(size_t i=0;i<packet.pixel_constants.size()&&i<12u;++i) { std::fprintf(stderr," %08X",packet.pixel_constants[i][0]); }
                            std::fprintf(stderr,"\n");
                        }
                    }
                    ++reused_texture_bindings;
                    ++texture_bindings;
                    continue;
                }
            }
            ++texture_bindings;
            if (log_pair_textures) {
                uint64_t payload_hash = 1469598103934665603ull;
                for (const uint8_t byte : payload) payload_hash = (payload_hash ^ byte) * 1099511628211ull;
                bound_hashes.push_back(payload_hash);
            }
            const bool cube=t.dimension==TexturePacket::Dimension::cube;
            const auto image=spirv_sampled_image(packet.pixel_shader.spirv,0,binding,packet.pixel_shader.spirv_digest);
            if((image && (image->cube!=cube || image->multisampled)) || (!image && cube))
                throw Error(ErrorCode::invalid_input,"Owned texture does not match shader image dimension");
            // A translated program samples 2D textures as 2D *arrays*: the
            // descriptor must be a 2D-array view, which Plume can now create over
            // a one-layer image (it clamps the view's layer count to the image's).
            // Such an image is not shared with the bridge caches, whose stored
            // view is plain 2D.
            const bool arrayed=image && image->arrayed && !cube;
            RenderTexture* bound=nullptr;RenderTextureView* view=nullptr;
            uint64_t bound_serial=0;   // the session owner's serial, 0 when the image is this pass's alone
            Impl::ResidentTexture* bound_entry=nullptr;   // and its entry (native_translated_binding_memo)
            uint64_t payload_key=0;bool payload_keyed=false;
            if((!arrayed || impl_->payload_array_cache) && !t.shared_rgba && !payload.empty()) {
                // The content key: shape, layout, mips and the bytes themselves. Same content, same image. An arrayed image (2D-array view,
                // native_payload_array_cache) mixes a tag, so a plain-2D entry and an array entry of the same bytes never share a key.
                uint64_t hash=1469598103934665603ull;
                const auto mix=[&](uint64_t value){hash=(hash^value)*1099511628211ull;};
                mix(t.width);mix(t.height);mix(t.row_bytes);mix(uint32_t(t.format));mix(uint32_t(t.dimension));mix(uint64_t(payload.size()));
                for(const auto& mip:t.mips){mix(mip.width);mix(mip.height);mix(mip.row_bytes);}
                for(const uint8_t byte:payload)mix(byte);
                if(arrayed)mix(0x2DA77A7Eull);
                payload_key=hash;payload_keyed=true;
                if(const auto found=impl_->payload_textures.find(payload_key);found!=impl_->payload_textures.end()) {
                    auto& cached=found->second;
                    if(cached.width!=t.width||cached.height!=t.height||cached.row_bytes!=t.row_bytes||cached.format!=t.format||cached.dimension!=t.dimension||
                       cached.mips!=t.mips)
                        throw Error(ErrorCode::invalid_input,"Payload texture metadata mismatch");
                    cached.last_use=impl_->pass_serial;
                    texture.emplace_back();texture_upload.emplace_back();bound=cached.texture.get();view=cached.view.get();how="payload-cache";
                    bound_serial=cached.serial;memo_ok=false;   // a content-keyed image: its identity is a hash of the payload, not kept by the memo
                    ++reused_texture_bindings;++perf.texture_resident_hits;
                }
            }
            if(arrayed && t.shared_rgba) {
                if(const auto resident=impl_->resident_array_textures.find(t.shared_rgba.get());resident!=impl_->resident_array_textures.end()) {
                    auto& cached=resident->second;
                    if(cached.width!=t.width||cached.height!=t.height||cached.row_bytes!=t.row_bytes||cached.format!=t.format||cached.dimension!=t.dimension||cached.mips!=t.mips)
                        throw Error(ErrorCode::invalid_input,"Resident array texture metadata mismatch");
                    cached.last_use=impl_->pass_serial;
                    texture.emplace_back();texture_upload.emplace_back();bound=cached.texture.get();view=cached.view.get();how="resident-array";++impl_->trace_array_hits;
                    bound_serial=cached.serial;bound_entry=&cached;
                    ++reused_texture_bindings;++perf.texture_resident_hits;
                }
            }
            if(!arrayed && t.shared_rgba) {
                const auto found=shared_textures.find(t.shared_rgba.get());
                if(found!=shared_textures.end()) {
                    const auto& cached=found->second;
                    if(cached.width!=t.width||cached.height!=t.height||cached.row_bytes!=t.row_bytes||cached.format!=t.format||cached.dimension!=t.dimension||cached.mips!=t.mips)
                        throw Error(ErrorCode::invalid_input,"Shared texture metadata mismatch");
                    texture.emplace_back();texture_upload.emplace_back();bound=cached.texture;view=cached.view;how="shared-pass";++reused_texture_bindings;
                    bound_serial=cached.serial;bound_entry=cached.entry;
                } else if(const auto resident=impl_->resident_textures.find(t.shared_rgba.get());resident!=impl_->resident_textures.end()) {
                    // The image was created and uploaded by an earlier pass and is unchanged: bind it, upload nothing.
                    auto& cached=resident->second;
                    if(cached.width!=t.width||cached.height!=t.height||cached.row_bytes!=t.row_bytes||cached.format!=t.format||cached.dimension!=t.dimension||cached.mips!=t.mips)
                        throw Error(ErrorCode::invalid_input,"Resident texture metadata mismatch");
                    cached.last_use=impl_->pass_serial;
                    texture.emplace_back();texture_upload.emplace_back();bound=cached.texture.get();view=cached.view.get();how="resident";
                    ++reused_texture_bindings;++perf.texture_resident_hits;
                    bound_serial=cached.serial;bound_entry=&cached;
                    shared_textures.emplace(t.shared_rgba.get(),SharedTexture{bound,view,t.dimension,t.width,t.height,t.row_bytes,t.format,t.mips,bound_serial,bound_entry});
                }
            }
            // native_texture_dormant: the image this payload had before the idle sweep, if its snapshot lives - bound as a resident hit.
            if(!bound && t.shared_rgba && impl_->texture_dormant)
                if(auto* revived=impl_->revive_dormant(arrayed,t)) {
                    texture.emplace_back();texture_upload.emplace_back();bound=revived->texture.get();view=revived->view.get();how="dormant";
                    bound_serial=revived->serial;bound_entry=revived;
                    ++reused_texture_bindings;++perf.texture_resident_hits;
                    if(arrayed)++impl_->trace_array_hits;
                    else shared_textures.emplace(t.shared_rgba.get(),SharedTexture{bound,view,t.dimension,t.width,t.height,t.row_bytes,t.format,t.mips,bound_serial,bound_entry});
                }
            // native_texture_preupload: the image a load-screen pass made and uploaded for this payload, taken into the resident map the
            // creation below would have put it in (with the view it would have made); nothing is uploaded.
            if(!bound && t.shared_rgba && !impl_->preuploaded.empty())
                if(std::unique_ptr<RenderTextureView> premade;auto pre=impl_->take_preuploaded(t,&premade)) {
                    const auto texture_format=texture_formats[uint32_t(t.format)];
                    std::unique_ptr<RenderTextureView> pre_view;
                    // native_first_sight_lean bit 4: the load-screen pass made this image's cube view (a cube) or 2D array view (a 2D image), with
                    // the description below on this image; taken when it is the view this bind makes, else destroyed (it was never bound).
                    if(premade && (cube || arrayed))pre_view=std::move(premade);
                    premade.reset();
                    if(pre_view) {
                    } else if(cube) {
                        DsScope ds(DescriptorTrace::view);pre_view=pre->createTextureView(RenderTextureViewDesc::TextureCube(texture_format));
                        if(!pre_view)throw Error(ErrorCode::creation,"Cube texture view");
                    } else if(arrayed) {
                        DsScope ds(DescriptorTrace::view);pre_view=pre->createTextureView(RenderTextureViewDesc::Texture2DArray(texture_format));
                        if(!pre_view)throw Error(ErrorCode::creation,"2D array texture view");
                    }
                    texture.emplace_back();texture_upload.emplace_back();
                    bound=pre.get();view=pre_view?pre_view.get():nullptr;how="preupload";
                    impl_->resident_bytes+=payload.size();
                    auto& resident=arrayed?impl_->resident_array_textures:impl_->resident_textures;
                    const auto [entry,inserted]=resident.emplace(t.shared_rgba.get(),Impl::ResidentTexture{t.shared_rgba,std::move(pre),std::move(pre_view),
                        t.dimension,t.width,t.height,t.row_bytes,t.format,t.mips,impl_->pass_serial,payload.size()});
                    if(inserted) {bound_serial=entry->second.serial;bound_entry=&entry->second;}
                    if(arrayed)++(inserted?impl_->trace_array_inserts:impl_->trace_array_insert_fails);
                    else shared_textures.emplace(t.shared_rgba.get(),SharedTexture{bound,view,t.dimension,t.width,t.height,t.row_bytes,t.format,t.mips,bound_serial,bound_entry});
                    ++reused_texture_bindings;++perf.texture_resident_hits;
                }
            if(!bound) {
                const auto texture_format=texture_formats[uint32_t(t.format)];
                const auto desc=RenderTextureDesc::Texture(RenderTextureDimension::TEXTURE_2D,
                    t.width,t.height,1,uint32_t(t.mips.size()+1),t.array_layers(),texture_format,
                    cube?RenderTextureFlag::CUBE:RenderTextureFlag::NONE);
                auto created=[&] {DsScope ds(DescriptorTrace::image);return impl_->create_scene_texture(*device,desc);}();   // native_texture_block_pool (the default heap when off)
                std::unique_ptr<RenderTextureView> created_view;
                if(cube) {
                    DsScope ds(DescriptorTrace::view);created_view=created->createTextureView(RenderTextureViewDesc::TextureCube(texture_format));
                    if(!created_view)throw Error(ErrorCode::creation,"Cube texture view");
                } else if(arrayed) {
                    DsScope ds(DescriptorTrace::view);created_view=created->createTextureView(RenderTextureViewDesc::Texture2DArray(texture_format));
                    if(!created_view)throw Error(ErrorCode::creation,"2D array texture view");
                }
                                if(impl_->texture_create_trace) {
                    // Which textures the backend creates rather than reuses (native_texture_create_trace): one line per distinct shape, with the payload size and whether the
                    // packet carried a shared snapshot (the resident map's key). A texture that appears here every scene is one nothing keeps.
                    const uint64_t trace_key=(uint64_t(t.width)<<40)^(uint64_t(t.height)<<20)^uint64_t(t.row_bytes)^(uint64_t(uint32_t(t.format))<<52)^(uint64_t(payload.size())<<8)^(t.shared_rgba?1u:0u);
                    static std::mutex trace_mutex;
                    static std::set<uint64_t> trace_seen;
                    static std::map<uint64_t,uint64_t> trace_counts;
                    {
                        std::lock_guard lock(trace_mutex);
                        trace_seen.insert(trace_key);
                        const uint64_t n=++trace_counts[trace_key];
                        if(n==1u||(n%1024u)==0u)
                            std::fprintf(stderr,"native texture create: %ux%u row_bytes=%u format=%u payload=%zu shared=%d creates=%llu (up to 8 identities per shape)\n",
                                         t.width,t.height,t.row_bytes,uint32_t(t.format),payload.size(),t.shared_rgba?1:0,(unsigned long long)n);
                        // Whether a snapshot is created again (the session dropped it) or every create is a new snapshot (the producer made it anew).
                        static std::unordered_map<const void*,uint64_t> per_snapshot;
                        static uint64_t again=0,fresh=0;
                        if(t.shared_rgba)(++per_snapshot[t.shared_rgba.get()]>1?again:fresh)++;
                        if(per_snapshot.size()>1u<<20)per_snapshot.clear();
                        if(t.shared_rgba && ((again+fresh)%4096u)==0u)
                            std::fprintf(stderr,"native texture create: snapshots created again=%llu first time=%llu arrayed=%d resident=%zu array=%zu payload=%zu resident_MB=%llu payload_MB=%llu pass=%llu idle_evicted=%llu budget_evicted=%llu array_hits=%llu inserts=%llu insert_fails=%llu\n",
                                         (unsigned long long)again,(unsigned long long)fresh,arrayed?1:0,impl_->resident_textures.size(),
                                         impl_->resident_array_textures.size(),impl_->payload_textures.size(),(unsigned long long)(impl_->resident_bytes>>20),
                                         (unsigned long long)(impl_->payload_bytes>>20),(unsigned long long)impl_->pass_serial,
                                         (unsigned long long)impl_->trace_idle_evicted,(unsigned long long)impl_->trace_budget_evicted,(unsigned long long)impl_->trace_array_hits,
                                         (unsigned long long)impl_->trace_array_inserts,(unsigned long long)impl_->trace_array_insert_fails);
                    }
                }
                auto* tex=checked<VulkanTexture>(created);
                if(!tex->imageView || !tex->allocation) throw Error(ErrorCode::creation,"texture allocation/view");
                lap.mark(perf.t_texture_create);
                texture_upload.push_back(rent_buffer(impl_->buffers,3,payload.size(),[&] {return device->createBuffer(RenderBufferDesc::UploadBuffer(payload.size()));}));
                if(upload_helper) {
                    // native_texture_upload_helper: the staging copy and the copy commands go to the helper (see the copy loop).
                    UploadHelper::Job job;
                    job.image=tex->vk;job.staging=checked<VulkanBuffer>(texture_upload.back());job.texture=&t;
                    job.data=payload.data();job.size=payload.size();
                    job.block=RenderFormatBlockWidth(tex->desc.format);job.levels=tex->desc.mipLevels;job.layers=tex->desc.arraySize;
                    upload_helper->add(job);
                    helper_images.push_back(tex);
                } else
                upload(checked<VulkanBuffer>(texture_upload.back()),payload.data(),payload.size());
                perf.texture_bytes+=payload.size();++perf.textures_created;lap.mark(perf.t_texture_upload);
                bound=created.get();view=created_view?created_view.get():nullptr;++unique_texture_uploads;
                if(arrayed && t.shared_rgba) {
                    // Resident under its own map: its view is 2D-array, which a bridge draw of the same snapshot cannot use.
                    texture.emplace_back();
                    impl_->resident_bytes+=payload.size();
                    const auto [entry,inserted]=impl_->resident_array_textures.emplace(t.shared_rgba.get(),Impl::ResidentTexture{t.shared_rgba,std::move(created),std::move(created_view),
                        t.dimension,t.width,t.height,t.row_bytes,t.format,t.mips,impl_->pass_serial,payload.size()});
                    ++(inserted?impl_->trace_array_inserts:impl_->trace_array_insert_fails);
                    if(inserted) {bound_serial=entry->second.serial;bound_entry=&entry->second;}
                } else if(arrayed && payload_keyed) {
                    // native_payload_array_cache: no snapshot, so keyed by its content (with the array tag) like the plain-2D payload textures below;
                    // the entry owns the image and its 2D-array view, and the same bytes bind it from then on.
                    texture.emplace_back();
                    impl_->payload_bytes+=payload.size();
                    const auto [entry,inserted]=impl_->payload_textures.emplace(payload_key,Impl::ResidentTexture{nullptr,std::move(created),std::move(created_view),
                        t.dimension,t.width,t.height,t.row_bytes,t.format,t.mips,impl_->pass_serial,payload.size()});
                    if(inserted)bound_serial=entry->second.serial;
                    memo_ok=false;
                } else if(arrayed) {
                    // No snapshot to key it by: a per-draw image.
                    texture.push_back(std::move(created));
                    texture_views.push_back(std::move(created_view));
                } else if(t.shared_rgba) {
                    // Resident from here on: the draw only borrows the image (its upload is recorded against bound_texture), the session keeps it.
                    texture.emplace_back();
                    impl_->resident_bytes+=payload.size();
                    const auto [entry,inserted]=impl_->resident_textures.emplace(t.shared_rgba.get(),Impl::ResidentTexture{t.shared_rgba,std::move(created),std::move(created_view),
                        t.dimension,t.width,t.height,t.row_bytes,t.format,t.mips,impl_->pass_serial,payload.size()});
                    if(inserted) {bound_serial=entry->second.serial;bound_entry=&entry->second;}
                    shared_textures.emplace(t.shared_rgba.get(),SharedTexture{bound,view,t.dimension,t.width,t.height,t.row_bytes,t.format,t.mips,bound_serial,bound_entry});
                } else if(payload_keyed) {
                    texture.emplace_back();
                    impl_->payload_bytes+=payload.size();
                    const auto [entry,inserted]=impl_->payload_textures.emplace(payload_key,Impl::ResidentTexture{nullptr,std::move(created),std::move(created_view),
                        t.dimension,t.width,t.height,t.row_bytes,t.format,t.mips,impl_->pass_serial,payload.size()});
                    if(inserted)bound_serial=entry->second.serial;
                    memo_ok=false;
                } else {
                    texture.push_back(std::move(created));
                    if(created_view)texture_views.push_back(std::move(created_view));
                }
            }
            // Measurement (native_scene_probe): what the material draw's samplers actually receive. The packet's texture at each binding,
            // its shape and the hash of the bytes the descriptor is bound to - the number to compare with the draw-hook dump's slot hashes.
            // Measurement: the two clothing pairs under investigation. `fetches` is
            // the guest fetch-constant block the translated packet carries (word 0 =
            // descriptor type/address, word 2 = size, word 3 = swizzle/sign bits), so
            // a wrong texture or a wrong sign/swizzle shows in the same line as the
            // payload hash the sampler receives.
            if ((packet.vertex_shader.source_hash == 0x1A1DAC5EAE5A0774ull &&
                 packet.pixel_shader.source_hash == 0x66CEEE9EC0308680ull) ||
                (packet.vertex_shader.source_hash == 0xA6C61FE21ED264EEull &&
                 packet.pixel_shader.source_hash == 0x737360EDE3DFF6C4ull)) {
              static std::atomic<std::uint32_t> traced{0};
              if (traced.fetch_add(1, std::memory_order_relaxed) < 400u) {
                std::uint64_t hash = 1469598103934665603ull;
                for (const std::uint8_t byte : payload) hash = (hash ^ byte) * 1099511628211ull;
                std::string fetch_words;
                const uint32_t fetch_constant = packet.texture_bindings.empty() ? 0u : packet.texture_bindings[index] / 2u;
                if (fetch_constant < 32u && packet.fetch_size() >= (fetch_constant + 1) * 6) {
                    char words[64];
                    std::snprintf(words, sizeof words, " fetch=[%08X %08X %08X %08X %08X %08X]",
                                  packet.fetch_data()[fetch_constant * 6 + 0], packet.fetch_data()[fetch_constant * 6 + 1],
                                  packet.fetch_data()[fetch_constant * 6 + 2], packet.fetch_data()[fetch_constant * 6 + 3],
                                  packet.fetch_data()[fetch_constant * 6 + 4], packet.fetch_data()[fetch_constant * 6 + 5]);
                    fetch_words = words;
                }
                std::fprintf(stderr, "native material bind: draw=%llu index=%zu binding=%u fetch=%u %ux%u row=%u fmt=%u mips=%zu payload=%zu hash=%016llX shared=%d how=%s%s\n",
                             (unsigned long long)packet.draw_id, index, binding, fetch_constant, t.width, t.height, t.row_bytes, uint32_t(t.format),
                             t.mips.size(), payload.size(), (unsigned long long)hash, t.shared_rgba ? 1 : 0, how, fetch_words.c_str());
              }
            }
            bound_texture.push_back(bound);
            RenderSamplerDesc sd;
            sd.minFilter=t.min_filter==TexturePacket::Filter::nearest?RenderFilter::NEAREST:RenderFilter::LINEAR;
            sd.magFilter=t.mag_filter==TexturePacket::Filter::nearest?RenderFilter::NEAREST:RenderFilter::LINEAR;
            sd.mipmapMode=t.mip_filter==TexturePacket::Filter::nearest?RenderMipmapMode::NEAREST:RenderMipmapMode::LINEAR;
            sd.addressU=t.address_u==TexturePacket::Address::clamp?RenderTextureAddressMode::CLAMP:RenderTextureAddressMode::WRAP;
            sd.addressV=t.address_v==TexturePacket::Address::clamp?RenderTextureAddressMode::CLAMP:RenderTextureAddressMode::WRAP;
            if(t.max_anisotropy>1) {sd.anisotropyEnabled=true;sd.maxAnisotropy=t.max_anisotropy;}
            sd.minLOD=0;sd.maxLOD=float(t.mips.size());
            RenderSampler* const bound_sampler=impl_->sampler_for(sd);
            writes.setTexture(descriptor_index(binding),bound,RenderTextureLayout::SHADER_READ,view);
            writes.setSampler(descriptor_index(binding+1),bound_sampler);
            if(memo_candidate) {
                if(!bound_entry || !bound_serial) memo_ok=false;
                else memo_textures.push_back({t.shared_rgba.get(),t.width,t.height,t.row_bytes,uint32_t(t.format),uint32_t(t.dimension),t.guest_address,t.mips,
                    memo_sampler_state(t),binding,bound,view,bound_sampler,bound_entry,bound_serial,!arrayed});
            }
            if(bound_serial)bound_serials.push_back(bound_serial);
            else persistent_set=false;   // an image this pass owns alone: the set must not outlive the pass
            written_bindings.push_back(binding);written_bindings.push_back(binding+1);
            lap.mark(perf.t_descriptors);
            }
            if(memo_candidate && !memo_hit && memo_ok && persistent_set && memo_textures.size()==packet.textures.size()) {
                if(impl_->binding_memo_count>=16384) {
                    prep_job.finish();   // native_lean_pre: the chunks read the plans' memos
                    if(impl_->memo_preclear) {
                        // native_memo_preclear: the same clear, its destructors on the reaper thread.
                        ++impl_->memo_cap_clears;
                        std::fprintf(stderr,"native memo preclear: the cap cleared %zu memos in a pass of %zu packets; preclears=%llu cap clears=%llu "
                                     "pass=%llu\n",impl_->binding_memo_count,packets.size(),(unsigned long long)impl_->memo_preclears,
                                     (unsigned long long)impl_->memo_cap_clears,(unsigned long long)impl_->pass_serial);
                        impl_->bury_memos();
                    } else {
                    impl_->binding_memos.clear();impl_->binding_memo_count=0;++impl_->binding_memo_generation;
                    impl_->memo_by_binding.clear();   // they named the memos just cleared
                    for(auto* resident:{&impl_->resident_textures,&impl_->resident_array_textures})
                        for(auto& [key,entry]:*resident)entry.memos.clear();   // the memos they named are gone
                    }
                }
                auto& bucket=impl_->binding_memos[memo_key];
                bucket.push_back({packet.pixel_shader.spirv_digest,packet.pixel_shader.spirv.size(),packet.texture_bindings,std::move(memo_textures),
                                  impl_->resident_epoch,impl_->resolve_epoch,impl_->pass_serial});
                memo_entry=&bucket.back();
                impl_->summarize_memo(*memo_entry);   // native_lean_memo_summary (nothing when off)
                if(impl_->memo_precise)
                    for(const auto& m:memo_entry->textures)
                        if(m.entry)static_cast<Impl::ResidentTexture*>(m.entry)->memos.push_back(memo_entry);   // a cascade has no resident entry
                ++impl_->binding_memo_count;++impl_->binding_memo_misses;
                memo_textures.clear();
            }
            // native_lean_binding_ids: the memo this draw found or made, under its interned binding id, for the lean plans to come.
            if(memo_entry && packet.lean_binding_id && RenderSession::lean_binding_ids_setting())
                impl_->memo_by_binding[packet.lean_binding_id]={memo_entry,packet.lean_binding_generation,impl_->binding_memo_generation};
            // Every declared sampled slot gets a descriptor before the draw. The packet stages the textures it has; a fetch the shader declares but this
            // draw carries no texture for used to be left unwritten (VUID-vkCmdDrawIndexed-None-08114: "used in draw but never updated"), which on NVIDIA
            // is a hang class. It is bound to a 1x1 black texel and counted, so the family that keeps landing here is named instead of crashing.
            if(!translated) {
                const auto is_written=[&](uint32_t binding){return std::find(written_bindings.begin(),written_bindings.end(),binding)!=written_bindings.end();};
                RenderSamplerDesc standin;
                standin.minFilter=standin.magFilter=RenderFilter::NEAREST;
                standin.mipmapMode=RenderMipmapMode::NEAREST;
                standin.addressU=standin.addressV=RenderTextureAddressMode::CLAMP;
                standin.minLOD=0.f;standin.maxLOD=0.f;
                // A block a declared binding is filled with when nothing bound it: 256 bytes of zeros, the size of the constant block shapes these
                // shaders read. Allocated once per draw at most, because the loop skips bindings already written.
                const std::array<std::uint8_t,256> zero_block{};
                const auto in_layout=[&](uint32_t binding){return binding+2u<=layout_ranges;};   // a texture slot needs its sampler beside it
                for(const uint32_t binding:declared_bindings) {
                    if(!in_layout(binding)) continue;
                    if(binding%2u==0u && !is_written(binding)) {
                        // A fresh image is in UNDEFINED; sampling it without a transition is VUID-vkCmdDraw-None-09600 and can hang. The copy loop below
                        // records that transition, because a barrier may only be recorded while the command buffer is recording.
                        needs_dummy=true;
                        writes.setTexture(descriptor_index(binding),impl_->DummyTexture(device.get()),RenderTextureLayout::SHADER_READ);
                        written_bindings.push_back(binding);
                        static std::atomic<std::uint64_t> texture_standins{0},named{0};
                        const std::uint64_t n=texture_standins.fetch_add(1,std::memory_order_relaxed)+1;
                        if(named.fetch_add(1,std::memory_order_relaxed)<8u)
                            std::fprintf(stderr,"native renderer: draw %llu declares sampled binding %u but staged no texture for it "
                                                "(vs=%016llX ps=%016llX, %zu textures); bound the 1x1 stand-in (%llu draws so far)\n",
                                         (unsigned long long)packet.draw_id,binding,(unsigned long long)packet.vertex_shader.source_hash,
                                         (unsigned long long)packet.pixel_shader.source_hash,packet.textures.size(),(unsigned long long)n);
                    }
                    if(binding%2u==1u && !is_written(binding)) {
                        writes.setSampler(descriptor_index(binding),impl_->sampler_for(standin));
                        written_bindings.push_back(binding);
                    }
                }
                // A declared texture slot's sampler is at binding+1 in every table this path builds; fill it too when the draw staged no texture.
                for(const uint32_t binding:declared_bindings)
                    if(binding%2u==0u && !is_written(binding+1u)) {
                        writes.setSampler(descriptor_index(binding+1u),impl_->sampler_for(standin));
                        written_bindings.push_back(binding+1u);
                    }
                // Blocks the shaders declare but this path did not bind (the retail constant block is one): bound as a zeroed slice of the pass arena, so the
                // draw reads zeros rather than an unwritten descriptor (08114).
                for(const uint32_t binding:declared_buffers) {
                    if(is_written(binding)) continue;
                    // Only the narrow table declares blocks, and only at 20/21; anywhere else this layout has a texture there or nothing at all.
                    if(wide_descriptors || binding+1u>layout_ranges || (binding!=20u && binding!=21u)) continue;
                    const uint64_t block_offset=arena.add(zero_block.data(),zero_block.size(),256);
                    RenderBufferStructuredView zero_view(16,uint32_t(block_offset/16));
                    writes.setBuffer(descriptor_index(binding),arena.buffer.get(),zero_block.size(),&zero_view);
                    written_bindings.push_back(binding);
                    static std::atomic<std::uint64_t> block_standins{0},named_blocks{0};
                    const std::uint64_t n=block_standins.fetch_add(1,std::memory_order_relaxed)+1;
                    if(named_blocks.fetch_add(1,std::memory_order_relaxed)<8u)
                        std::fprintf(stderr,"native renderer: draw %llu declares block binding %u but this path did not bind it "
                                            "(vs=%016llX ps=%016llX); bound a zeroed block (%llu draws so far)\n",
                                     (unsigned long long)packet.draw_id,binding,(unsigned long long)packet.vertex_shader.source_hash,
                                     (unsigned long long)packet.pixel_shader.source_hash,(unsigned long long)n);
                }
            }
            if (log_pair_textures) {
                std::string hashes;
                for (size_t i = 0; i < bound_hashes.size(); ++i) {
                    char text[24];
                    std::snprintf(text, sizeof text, "%s%016llX", i ? "," : "", (unsigned long long)bound_hashes[i]);
                    hashes += text;
                }
                std::fprintf(stderr, "native pair textures: vs=%016llX ps=%016llX draws=%zu textures=%zu hashes=%s\n",
                             (unsigned long long)packet.vertex_shader.source_hash,
                             (unsigned long long)packet.pixel_shader.source_hash, packet.textures.size(),
                             bound_hashes.size(), hashes.c_str());
            }
            if(translated) {
                // Guest constants bound as the guest wrote them: the system
                // block, both 256-register float banks, the fetch block (with
                // the vertex fetch addresses rebased into the memory below) and
                // the guest vertex memory itself. The bool/loop block is zeroed
                // because the ABI refuses a pair that reads it.
                // A draw whose set is kept across passes takes its blocks from the session's ring (see Impl::TranslatedRing): one reservation
                // for all of them, so a draw is wholly in the ring or wholly in the arena.
                std::optional<uint64_t> ring_base;
                if(persistent_set && vertex_bytes(packet)<=Impl::kRingMemoryRange) {
                    const uint64_t total=align_up(packet.system_constants.size()*4,256)+align_up(packet.vertex_constants.size()*16,256)+
                        align_up(packet.pixel_constants.size()*16,256)+256+align_up(packet.fetch_size()*4,256)+align_up(vertex_bytes(packet),256);
                    ring_base=impl_->ring_reserve(total);
                }
                if(persistent_set && !ring_base)persistent_set=false;   // the ring is full and nothing is in flight to wait for: this pass's set
                uint64_t ring_used=0;
                in_ring=ring_base.has_value();
                RenderBuffer* block_buffer=ring_base?impl_->ring.buffer.get():arena.buffer.get();
                const auto place=[&](const void* data,size_t bytes,bool owned) -> uint64_t {
                    perf.block_bytes+=bytes;
                    if(!ring_base)return owned?arena.add_owned(data,bytes,256):arena.add(data,bytes,256);
                    const uint64_t offset=*ring_base+ring_used;
                    if(owned)arena.copy_owned(impl_->ring.mapped+offset,data,bytes);   // the packet's bytes: alive until the pass returns
                    else if(bytes)std::memcpy(impl_->ring.mapped+offset,data,bytes);
                    ring_used+=align_up(bytes,256);
                    return offset;
                };
                const auto bind_block_at=[&](uint32_t binding,uint64_t offset,size_t bytes) {
                    const uint32_t index=descriptor_index(binding);
                    // Plume takes a buffer sub-range only through a view; for a
                    // uniform buffer it uses the view's offset and ignores the
                    // stride, so 16 (the constant block's alignment) is right.
                    RenderBufferStructuredView view(16,uint32_t(offset/16));
                    writes.setBuffer(index,block_buffer,bytes,&view);
                    return offset;
                };
                // Every block but the bool/loop bank (a local below) is the packet's own bytes, so it may be copied later.
                const auto bind_block=[&](uint32_t binding,const void* data,size_t bytes) {
                    return bind_block_at(binding,place(data,bytes,true),bytes);
                };
                bind_block(40,packet.system_constants.data(),packet.system_constants.size()*4);
                bind_block(41,packet.vertex_constants.data(),packet.vertex_constants.size()*16);
                bind_block(42,packet.pixel_constants.data(),packet.pixel_constants.size()*16);
                // The bool and loop banks, for a pair that reads them (the capture sets shader_controls); zeros otherwise, never read.
                std::array<uint32_t,160/4> bool_loop{};
                if(packet.shader_controls)bool_loop=*packet.shader_controls;
                bind_block_at(43,place(bool_loop.data(),sizeof(bool_loop),false),sizeof(bool_loop));
                // 44 and 45 are the same fetch block (both read-only): one upload, bound twice.
                const size_t fetch_bytes=packet.fetch_size()*4;
                bind_block_at(45,bind_block(44,packet.fetch_data(),fetch_bytes),fetch_bytes);
                // native_resident_guest_memory: an unchanged mesh's composite is bound where it already sits in the resident ring.
                std::optional<uint64_t> resident;
                if(impl_->resident_guest_memory && cached_set && packet.vertices_identity &&
                   translated_memory_range<=Impl::ResidentGuestMemory::slack)
                    resident=impl_->resident_offset(packet,impl_->pass_serial);
                memory_resident=resident.has_value();
                if(resident) {
                    RenderBufferStructuredView memory_view(4,uint32_t(*resident/4));
                    writes.setBuffer(descriptor_index(46),impl_->resident_memory.buffer.get(),vertex_bytes(packet),&memory_view);
                } else {
                    uint64_t memory_offset=0;
                    if(!packet.deferred_vertices)memory_offset=place(packet.vertices.data(),packet.vertices.size(),true);
                    else {
                        // A deferred composite, built where place would have copied it.
                        const uint64_t bytes=vertex_bytes(packet);
                        perf.block_bytes+=bytes;
                        if(!ring_base)write_vertices(packet,arena.claim(bytes,256,memory_offset));
                        else {
                            memory_offset=*ring_base+ring_used;
                            write_vertices(packet,impl_->ring.mapped+memory_offset);
                            ring_used+=align_up(bytes,256);
                        }
                    }
                    RenderBufferStructuredView memory_view(4,uint32_t(memory_offset/4));
                    writes.setBuffer(descriptor_index(46),block_buffer,vertex_bytes(packet),&memory_view);
                }
                lap.mark(perf.t_buffers);
            }
            if(scene_material) {
                const size_t constant_bytes=packet.pixel_constants.size()*16;
                const size_t control_bytes=packet.shader_controls?packet.shader_controls->size()*sizeof(uint32_t):0;
                // The pixel constants and then the shader controls, in the pass's arena at a 256-byte boundary: the view's first element is the offset in vec4s.
                const uint64_t material_offset=arena.add(packet.pixel_constants.data(),constant_bytes,256);
                if(control_bytes)arena.add(packet.shader_controls->data(),control_bytes,1);
                const size_t material_size=constant_bytes+control_bytes;
                RenderBufferStructuredView constants_view(16,uint32_t(material_offset/16));
                // Plume setters take shader binding indices. A scene material
                // packet is served by one of two layouts and they reserve
                // different bindings; the fragment artifacts declare which they
                // expect, and the test beside this header checks every one of
                // them against `wide_descriptors`.
                const uint32_t material_binding=wide_descriptors?WIDE_MATERIAL_CONSTANTS_BINDING:COMPACT_MATERIAL_CONSTANTS_BINDING;
                if(!set_has_range(set_desc,RenderDescriptorRangeType::STRUCTURED_BUFFER,material_binding))
                    throw Error(ErrorCode::unsupported,"Material constants binding is not a structured buffer in this descriptor layout");
                writes.setBuffer(material_binding,arena.buffer.get(),material_size,&constants_view);
                lap.mark(perf.t_buffers);
            }
            if(packet.vertex_register_image) {
                // The translated vertex program reads the guest vertex bank while its fragment reads the pixel bank, so the two are separate blocks with
                // separate bindings; a binding is shared across stages. (The block used to be rented per draw and handed back to the pool at the end of the
                // draw's iteration, before the commands that read it ran: the next such draw could rent and overwrite it. The arena lives to the fence.)
                const size_t vertex_bytes=packet.vertex_constants.size()*16;
                const uint64_t vertex_constants_offset=arena.add(packet.vertex_constants.data(),vertex_bytes,256);
                RenderBufferStructuredView vertex_constants_view(16,uint32_t(vertex_constants_offset/16));
                if(!set_has_range(set_desc,RenderDescriptorRangeType::STRUCTURED_BUFFER,TRANSLATED_VERTEX_CONSTANTS_BINDING))
                    throw Error(ErrorCode::unsupported,"Vertex register bank binding is not a structured buffer in this descriptor layout");
                writes.setBuffer(TRANSLATED_VERTEX_CONSTANTS_BINDING,arena.buffer.get(),vertex_bytes,&vertex_constants_view);
                lap.mark(perf.t_buffers);
            }
            layout_desc.descriptorSetDescs=&set_desc; layout_desc.descriptorSetDescsCount=1;
            if(!translated && (ui || native_fog || scene_material || scene_world_textured || scene_depth_textured_v2 || scene_atmosphere || postfx_modulate)) {
                layout_desc.pushConstantRanges=&push_range; layout_desc.pushConstantRangesCount=1;
            }
            if(ground || shadow_layered || native_raster_material_packet(packet)) {
                sampled_pixel_constants[0]=packet.alpha_test?1u:0u;
                sampled_pixel_constants[1]=std::bit_cast<uint32_t>(packet.alpha_reference);
            } else if(scene_material && !translated) {
                material_push={packet.pixel_constants[0],packet.pixel_constants[1],packet.pixel_constants[3],packet.pixel_constants[4],packet.pixel_constants[142],
                    packet.alpha_test?1u:0u,uint32_t(packet.alpha_compare),std::bit_cast<uint32_t>(packet.alpha_reference)};
            } else if(ui) {
                std::memcpy(push.c154.data(),packet.vertex_constants[154].data(),16);
                std::memcpy(push.c255.data(),packet.vertex_constants[255].data(),16);
                push.ndc_scale=packet.ndc_scale; push.ndc_offset=packet.ndc_offset;
                push.alpha[0]=packet.alpha_reference;
                // What the shader will actually compare against: the specialization constant it was compiled with and the push
                // constant reference it reads. Without these two numbers a "the alpha test does nothing" report cannot be
                // distinguished from a stale pipeline or an unwritten push.
                {
                    // This target does not link rex logging, so the numbers go to a file: an unread diagnostic is no diagnostic.
                    static std::atomic<std::uint32_t> ui_state_logged{0};
                    if(ui_state_logged.fetch_add(1,std::memory_order_relaxed)<4) {
                        if(FILE* f=std::fopen("/tmp/thp8-ui-pipeline.log","a");f!=nullptr) {
                            std::fprintf(f,"spec id %u = %u  push.alpha.x = %.3f  blend = %d  alpha_test = %d\n",
                                         alpha_test_enabled_id, packet.alpha_test?1u:0u, packet.alpha_reference,
                                         packet.blend?1:0, packet.alpha_test?1:0);
                            std::fclose(f);
                        }
                    }
                }
                if(dual_ui) std::memcpy(push.pixel_c255.data(),packet.pixel_constants[255].data(),16);
            } else if(scene_depth_textured_v2 || scene_atmosphere) {
                depth_alpha_reference=packet.alpha_reference;
            } else if(native_fog) {
                std::memcpy(sampled_pixel_constants.data(),packet.pixel_constants.data(),64);
                sampled_pixel_constants[16]=std::bit_cast<uint32_t>(packet.alpha_reference);
            } else if(scene_world_textured) {
                std::copy_n(packet.pixel_constants[0].begin(),4,sampled_pixel_constants.begin());
                sampled_pixel_constants[4]=std::bit_cast<uint32_t>(packet.alpha_reference);
            } else if(postfx_modulate) {
                std::memcpy(sampled_pixel_constants.data(),packet.pixel_constants.data(),packet.pixel_constants.size()*16);
            }
            writes.flush();
            // native_clothing_bind_log: the image and sampler handles this draw's writes name (cached mode keeps every write until the set is chosen).
            if(clothing_bind && cached_set) {
                clothing_intended.clear();
                for(size_t i=0;i<writes.count;++i) {
                    const auto& write=writes.writes[i];
                    if(write.descriptorType==VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE)
                        clothing_intended[write.dstBinding]=uint64_t(reinterpret_cast<uintptr_t>(writes.images[i].imageView));
                    else if(write.descriptorType==VK_DESCRIPTOR_TYPE_SAMPLER)
                        clothing_intended[write.dstBinding]=uint64_t(reinterpret_cast<uintptr_t>(writes.images[i].sampler));
                }
            }
            // A memo hit whose blocks are in the ring binds the set the memo kept: its images, samplers, layout and buffers are all fixed by the
            // signature, so only the blocks' dynamic offsets are this draw's own.
            const bool memo_set=cached_set && persistent_set && in_ring && memo_entry && memo_entry->set_resident==memory_resident &&
                impl_->memo_set_live(*memo_entry);
            if(memo_set)clothing_path="full-memo-set";
            if(memo_set) {
                uint32_t blocks=0;
                for(size_t i=0;i<writes.count;++i) {
                    const auto& write=writes.writes[i];
                    if(write.descriptorType!=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC && write.descriptorType!=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC)continue;
                    if(write.dstBinding<40 || write.dstBinding>46)throw Error(ErrorCode::invalid_input,"Translated block outside 40-46");
                    const auto& info=writes.buffers[i];
                    const bool uniform=write.descriptorType==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
                    if(uniform && info.range>kTranslatedBlockRange)throw Error(ErrorCode::unsupported,"Translated constant block exceeds the cached range");
                    if(!uniform && info.range>memory_range_for())throw Error(ErrorCode::invalid_input,"Translated memory block exceeds the pass range");
                    dynamic_offsets[write.dstBinding-40]=uint32_t(info.offset);
                    blocks|=1u<<(write.dstBinding-40);
                }
                if(blocks!=0x7Fu)throw Error(ErrorCode::invalid_input,"Translated draw did not bind all seven guest blocks");
                translated_set=memo_entry->set;
                if(memo_entry->set_use)*memo_entry->set_use=impl_->pass_serial;
                ++perf.translated_set_hits;
                writes.count=0;
            }
            if(cached_set && !memo_set) {
                DsScope ds_block(DescriptorTrace::block);
                // The images and samplers are the set's identity; the seven guest blocks (40-46) become dynamic offsets into the one pass arena.
                std::vector<std::array<uint64_t,3>> images;
                images.reserve(writes.count);
                uint32_t blocks=0;
                for(size_t i=0;i<writes.count;++i) {
                    auto& write=writes.writes[i];
                    if(write.descriptorType==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC || write.descriptorType==VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC) {
                        if(write.dstBinding<40 || write.dstBinding>46)throw Error(ErrorCode::invalid_input,"Translated block outside 40-46");
                        auto& info=writes.buffers[i];
                        const bool uniform=write.descriptorType==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
                        if(uniform && info.range>kTranslatedBlockRange)throw Error(ErrorCode::unsupported,"Translated constant block exceeds the cached range");
                        dynamic_offsets[write.dstBinding-40]=uint32_t(info.offset);
                        // The guest memory's fixed range: the ring's for a draw in it (its slack keeps the range inside the buffer), else the pass's.
                        const uint64_t memory_range=memory_range_for();
                        if(!uniform && info.range>memory_range)throw Error(ErrorCode::invalid_input,"Translated memory block exceeds the pass range");
                        info.offset=0;info.range=uniform?kTranslatedBlockRange:memory_range;
                        blocks|=1u<<(write.dstBinding-40);
                        // The guest memory may be the pass arena or the resident ring: the buffer is part of the set's identity.
                        if(!uniform)images.push_back({write.dstBinding,uint64_t(reinterpret_cast<uintptr_t>(info.buffer)),0});
                    } else {
                        const auto& info=writes.images[i];
                        images.push_back({write.dstBinding,uint64_t(reinterpret_cast<uintptr_t>(info.imageView))^uint64_t(reinterpret_cast<uintptr_t>(info.sampler)),
                                          uint64_t(info.imageLayout)});
                    }
                }
                if(blocks!=0x7Fu)throw Error(ErrorCode::invalid_input,"Translated draw did not bind all seven guest blocks");
                const VkDescriptorSetLayout layout=impl_->translated_set_layout(packet.texture_bindings);
                if(persistent_set) {
                    // The owners' serials join the key: the pass arena (the uniform blocks, and binding 46 unless it is the resident ring) with
                    // the range the set was written for, and every image's resident entry. A recycled address or handle has a new serial.
                    images.push_back({1000u,in_ring?impl_->ring.serial:arena.buffer.get_deleter().serial,
                                      memory_range_for()});
                    for(const uint64_t serial:bound_serials)images.push_back({1001u,serial,0});
                }
                uint64_t key=uint64_t(reinterpret_cast<uintptr_t>(layout))*0x9E3779B97F4A7C15ull;
                for(const auto& image:images)for(const uint64_t value:image) {key=(key^value)*0xFF51AFD7ED558CCDull;key^=key>>32;}
                if(persistent_set) {
                    auto& bucket=impl_->persistent_sets[key];
                    std::shared_ptr<uint64_t> set_use;
                    for(auto& cached:bucket)
                        if(cached.layout==layout && cached.images==images) {translated_set=cached.set;*cached.last_use=impl_->pass_serial;set_use=cached.last_use;break;}
                    if(translated_set) {++perf.translated_set_hits;clothing_path="full-persistent-hit";}
                    else {
                        ++perf.translated_set_misses;clothing_path="full-persistent-new";
                        VkDescriptorPool pool=VK_NULL_HANDLE;
                        translated_set=impl_->allocate_persistent_set(layout,pool);
                        for(size_t i=0;i<writes.count;++i)writes.writes[i].dstSet=translated_set;
                        {DsScope ds(DescriptorTrace::update);vkUpdateDescriptorSets(d->vk,uint32_t(writes.count),writes.writes.data(),0,nullptr);note_descriptor_writes(writes.writes.data(),writes.count);}
                        set_use=std::make_shared<uint64_t>(impl_->pass_serial);
                        bucket.push_back({layout,std::move(images),translated_set,pool,set_use});
                        ++impl_->persistent_set_count;
                    }
                    if(memo_entry && in_ring) {
                        memo_entry->set=translated_set;memo_entry->set_epoch=impl_->persistent_set_epoch;memo_entry->set_use=set_use;
                        memo_entry->set_resident=memory_resident;
                    }
                }
                std::vector<CachedTranslatedSet>* pass_bucket=nullptr;
                if(!persistent_set) {
                    pass_bucket=&translated_sets[key];
                    for(const auto& cached:*pass_bucket)
                        if(cached.layout==layout && cached.images==images) {translated_set=cached.set;break;}
                    if(translated_set) {++perf.translated_set_hits;clothing_path="full-pass-hit";}
                    else {++perf.translated_set_misses;clothing_path="full-pass-new";}
                }
                if(!persistent_set && !translated_set) {
                    if(!translated_pool) {
                        uint32_t capacity=0;
                        translated_pool=impl_->take_translated_pool(d->vk,uint32_t(packets.size()),capacity);
                        translated_pool_owner=std::shared_ptr<void>(nullptr,[impl=impl_.get(),device_vk=d->vk,pool=translated_pool,capacity](void*) {
                            impl->give_back_translated_pool(device_vk,pool,capacity);});
                    }
                    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
                    allocate.descriptorPool=translated_pool;allocate.descriptorSetCount=1;allocate.pSetLayouts=&layout;
                    {DsScope ds(DescriptorTrace::alloc);check(vkAllocateDescriptorSets(d->vk,&allocate,&translated_set),ErrorCode::creation,"translated descriptor set");}
                    for(size_t i=0;i<writes.count;++i)writes.writes[i].dstSet=translated_set;
                    {DsScope ds(DescriptorTrace::update);vkUpdateDescriptorSets(d->vk,uint32_t(writes.count),writes.writes.data(),0,nullptr);note_descriptor_writes(writes.writes.data(),writes.count);}
                    pass_bucket->push_back({layout,std::move(images),translated_set});
                }
                writes.count=0;
            }
            lap.mark(perf.t_descriptors);
        }
        if(scene_color) {
            layout_desc.pushConstantRanges=&push_range;layout_desc.pushConstantRangesCount=1;
            sampled_pixel_constants[0]=packet.alpha_test?1u:0u;
            sampled_pixel_constants[1]=std::bit_cast<uint32_t>(packet.alpha_reference);
        }
        RenderInputSlot slot(0,packet.stride);
        RenderInputElement elements[] = {{"POSITION",0,0,RenderFormat::R32G32B32_FLOAT,0,0}, {"COLOR",0,1,RenderFormat::R32G32B32A32_FLOAT,0,12}};
        RenderInputElement homogeneous_color_elements[]={{"POSITION",0,0,RenderFormat::R32G32B32A32_FLOAT,0,0},
            {"COLOR",0,1,RenderFormat::R32G32B32A32_FLOAT,0,16}};
        RenderInputElement ui_elements[]={{"POSITION",0,0,RenderFormat::R32G32B32A32_FLOAT,0,0},
            {"COLOR",0,1,RenderFormat::R32_UINT,0,16},{"TEXCOORD",0,2,RenderFormat::R32G32_FLOAT,0,20},{"TEXCOORD",1,3,RenderFormat::R32G32_FLOAT,0,28}};
        RenderInputElement material_elements[]={{"POSITION",0,0,RenderFormat::R32G32B32A32_FLOAT,0,0},
            {"COLOR",0,1,RenderFormat::R32_UINT,0,16},{"TEXCOORD",0,2,RenderFormat::R32G32_FLOAT,0,20},
            {"TEXCOORD",1,3,RenderFormat::R32G32_FLOAT,0,28},{"TEXCOORD",2,4,RenderFormat::R32G32_FLOAT,0,36}};
        RenderInputElement shadow_material_elements[]={{"POSITION",0,0,RenderFormat::R32G32B32A32_FLOAT,0,0},
            {"COLOR",0,1,RenderFormat::R32_UINT,0,16},{"TEXCOORD",0,2,RenderFormat::R32G32_FLOAT,0,20},
            {"TEXCOORD",1,3,RenderFormat::R32G32_FLOAT,0,28},{"TEXCOORD",2,4,RenderFormat::R32G32_FLOAT,0,36},
            {"TEXCOORD",5,7,RenderFormat::R32G32B32_FLOAT,0,44},{"TEXCOORD",6,8,RenderFormat::R32G32B32_FLOAT,0,56}};
        RenderInputElement extended_material_elements[]={{"POSITION",0,0,RenderFormat::R32G32B32A32_FLOAT,0,0},
            {"COLOR",0,1,RenderFormat::R32_UINT,0,16},{"TEXCOORD",0,2,RenderFormat::R32G32_FLOAT,0,20},
            {"TEXCOORD",1,3,RenderFormat::R32G32_FLOAT,0,28},{"TEXCOORD",2,4,RenderFormat::R32G32_FLOAT,0,36},
            {"TEXCOORD",3,5,RenderFormat::R32G32_FLOAT,0,44},{"TEXCOORD",4,6,RenderFormat::R32G32_FLOAT,0,52},
            {"TEXCOORD",5,7,RenderFormat::R32G32B32_FLOAT,0,60},{"TEXCOORD",6,8,RenderFormat::R32G32B32_FLOAT,0,72}};
        RenderInputElement depth_textured_elements[]={{"POSITION",0,0,RenderFormat::R32G32B32_FLOAT,0,0},
            {"TEXCOORD",0,1,RenderFormat::R32G32_FLOAT,0,12}};
        RenderInputElement atmosphere_elements[]={{"POSITION",0,0,RenderFormat::R32G32B32A32_FLOAT,0,0},
            {"COLOR",0,1,RenderFormat::R32_UINT,0,16},{"TEXCOORD",0,2,RenderFormat::R32G32_FLOAT,0,20},
            {"TEXCOORD",1,3,RenderFormat::R32G32_FLOAT,0,28}};
        RenderInputElement postfx_elements[]={{"POSITION",0,0,RenderFormat::R32G32B32A32_FLOAT,0,0},
            {"TEXCOORD",0,1,RenderFormat::R32G32_FLOAT,0,16}};
        // One entry per possible fetched register; only the leading
        // stride/16 are handed to the pipeline.
        RenderInputElement register_image_elements[64]{};
        RenderInputElement fog_elements[]={{"POSITION",0,0,RenderFormat::R32G32B32A32_FLOAT,0,0},
            {"COLOR",0,1,RenderFormat::R32G32B32A32_FLOAT,0,16},{"COLOR",1,2,RenderFormat::R32G32B32A32_FLOAT,0,32}};
        RenderInputElement retail_material_elements[]={{"POSITION",0,0,RenderFormat::R32G32B32A32_FLOAT,0,0},
            {"COLOR",0,1,RenderFormat::R32_UINT,0,16},{"TEXCOORD",0,2,RenderFormat::R32G32_FLOAT,0,20},
            {"TEXCOORD",1,3,RenderFormat::R32G32_FLOAT,0,28},{"TEXCOORD",2,4,RenderFormat::R32G32_FLOAT,0,36},
            {"TEXCOORD",3,5,RenderFormat::R32G32_FLOAT,0,44},{"TEXCOORD",4,6,RenderFormat::R32G32_FLOAT,0,52},
            {"TEXCOORD",5,7,RenderFormat::R32G32B32_FLOAT,0,60},{"TEXCOORD",6,8,RenderFormat::R32G32B32_FLOAT,0,72},
            {"TEXCOORD",7,9,RenderFormat::R32G32B32A32_FLOAT,0,84},{"TEXCOORD",8,10,RenderFormat::R32G32B32A32_FLOAT,0,100},
            {"TEXCOORD",9,11,RenderFormat::R32G32B32A32_FLOAT,0,116},{"TEXCOORD",10,12,RenderFormat::R32G32B32A32_FLOAT,0,132}};
        if(wide_material) {
            retail_material_elements[7]={"TEXCOORD",5,7,RenderFormat::R32G32_FLOAT,0,60};
            retail_material_elements[8]={"TEXCOORD",6,8,RenderFormat::R32G32B32_FLOAT,0,68};
        }
        RenderInputElement seven_uv_material_elements[]={{"POSITION",0,0,RenderFormat::R32G32B32A32_FLOAT,0,0},
            {"COLOR",0,1,RenderFormat::R32_UINT,0,16},{"TEXCOORD",0,2,RenderFormat::R32G32_FLOAT,0,20},
            {"TEXCOORD",1,3,RenderFormat::R32G32_FLOAT,0,28},{"TEXCOORD",2,4,RenderFormat::R32G32_FLOAT,0,36},
            {"TEXCOORD",3,5,RenderFormat::R32G32_FLOAT,0,44},{"TEXCOORD",4,6,RenderFormat::R32G32_FLOAT,0,52},
            {"TEXCOORD",5,7,RenderFormat::R32G32_FLOAT,0,60},{"TEXCOORD",6,8,RenderFormat::R32G32_FLOAT,0,68},
            {"TEXCOORD",7,9,RenderFormat::R32G32B32_FLOAT,0,76},{"TEXCOORD",8,10,RenderFormat::R32G32B32_FLOAT,0,88}};
        RenderInputElement ground_elements[]={
            {"POSITION",0,0,RenderFormat::R32G32B32A32_FLOAT,0,0},{"COLOR",0,1,RenderFormat::R32_UINT,0,16},
            {"TEXCOORD",0,2,RenderFormat::R32G32_FLOAT,0,20},{"TEXCOORD",1,3,RenderFormat::R32G32_FLOAT,0,28},
            {"TEXCOORD",2,4,RenderFormat::R32G32_FLOAT,0,36},{"TEXCOORD",3,5,RenderFormat::R32G32_FLOAT,0,44},
            {"TEXCOORD",4,6,RenderFormat::R32G32_FLOAT,0,52},{"TEXCOORD",5,7,RenderFormat::R32G32_FLOAT,0,60},
            {"TEXCOORD",6,8,RenderFormat::R32G32B32A32_FLOAT,0,68},{"TEXCOORD",7,9,RenderFormat::R32G32B32A32_FLOAT,0,84},
            {"TEXCOORD",8,10,RenderFormat::R32G32B32A32_FLOAT,0,100},
            {"TEXCOORD",9,11,RenderFormat::R32G32B32_FLOAT,0,116},{"TEXCOORD",10,12,RenderFormat::R32G32B32_FLOAT,0,128},
            {"TEXCOORD",11,13,RenderFormat::R32G32B32_FLOAT,0,140},{"TEXCOORD",12,14,RenderFormat::R32G32B32_FLOAT,0,152}};
        RenderInputElement shadow_layered_elements[]={
            {"POSITION",0,0,RenderFormat::R32G32B32A32_FLOAT,0,0},{"COLOR",0,1,RenderFormat::R32_UINT,0,16},
            {"TEXCOORD",0,2,RenderFormat::R32G32_FLOAT,0,20},{"TEXCOORD",1,3,RenderFormat::R32G32_FLOAT,0,28},
            {"TEXCOORD",2,4,RenderFormat::R32G32_FLOAT,0,36},{"TEXCOORD",3,5,RenderFormat::R32G32_FLOAT,0,44},
            {"TEXCOORD",4,6,RenderFormat::R32G32_FLOAT,0,52},{"TEXCOORD",5,7,RenderFormat::R32G32_FLOAT,0,60},
            {"TEXCOORD",6,8,RenderFormat::R32G32_FLOAT,0,68},{"TEXCOORD",7,9,RenderFormat::R32G32B32_FLOAT,0,76},
            {"TEXCOORD",8,10,RenderFormat::R32G32B32_FLOAT,0,88},{"TEXCOORD",9,11,RenderFormat::R32G32B32_FLOAT,0,100},
            {"TEXCOORD",10,12,RenderFormat::R32G32B32_FLOAT,0,112},
            {"TEXCOORD",11,13,RenderFormat::R32G32B32_FLOAT,0,124},{"TEXCOORD",12,14,RenderFormat::R32G32B32_FLOAT,0,136}};
        RenderSpecConstant alpha_spec(alpha_test_enabled_id,packet.alpha_test?1u:0u);
        RenderGraphicsPipelineDesc pd;
        // Native vertex programs produce Vulkan clip coordinates. Inheriting
        // Plume's depth-clamp default lets geometry before the near plane
        // write depth zero and occlude the rest of the scene.
        pd.depthClipEnabled=!packet.depth_clamp;
        pd.inputSlots=&slot; pd.inputSlotsCount=1; pd.inputElements=elements; pd.inputElementsCount=2;
        pd.renderTargetCount=1; pd.renderTargetFormat[0]=format; pd.renderTargetBlend[0]=RenderBlendDesc::Copy();
        const RenderBlend factors[]={RenderBlend::ZERO,RenderBlend::ONE,RenderBlend::SRC_COLOR,
            RenderBlend::INV_SRC_COLOR,RenderBlend::SRC_ALPHA,RenderBlend::INV_SRC_ALPHA,
            RenderBlend::DEST_COLOR,RenderBlend::INV_DEST_COLOR,RenderBlend::DEST_ALPHA,
            RenderBlend::INV_DEST_ALPHA,RenderBlend::SRC_ALPHA_SAT};
        const RenderBlendOperation blend_operations[]={RenderBlendOperation::ADD,RenderBlendOperation::SUBTRACT,
            RenderBlendOperation::REV_SUBTRACT,RenderBlendOperation::MIN,RenderBlendOperation::MAX};
        auto& blend=pd.renderTargetBlend[0];
        blend.blendEnabled=packet.blend;
        blend.srcBlend=factors[uint32_t(packet.color_blend.source)];
        blend.dstBlend=factors[uint32_t(packet.color_blend.destination)];
        blend.blendOp=blend_operations[uint32_t(packet.color_blend.operation)];
        blend.srcBlendAlpha=factors[uint32_t(packet.alpha_blend.source)];
        blend.dstBlendAlpha=factors[uint32_t(packet.alpha_blend.destination)];
        blend.blendOpAlpha=blend_operations[uint32_t(packet.alpha_blend.operation)];
        blend.renderTargetWriteMask=uint8_t(packet.color_write_mask);
        pd.depthTargetFormat=scene_depth_format();
        // Both faces culled draws nothing; the presenter drops a main-pass packet that asks for it before it gets here.
        pd.cullMode=packet.cull_back ? RenderCullMode::BACK : packet.cull_front ? RenderCullMode::FRONT : RenderCullMode::NONE;
        pd.frontFace=packet.front_face_clockwise ? RenderFrontFace::CLOCKWISE : RenderFrontFace::COUNTER_CLOCKWISE;
        if(packet.stencil.enabled) {
            // Xenos codes are Plume's less one (Plume's enums open with UNKNOWN).
            const auto face=[](const DrawPacket::StencilFace& f) {
                RenderStencilFaceDesc out;
                out.compareFunction=RenderComparisonFunction(uint32_t(f.compare)+1u);
                out.failOp=RenderStencilOp(uint32_t(f.fail)+1u);
                out.depthFailOp=RenderStencilOp(uint32_t(f.depth_fail)+1u);
                out.passOp=RenderStencilOp(uint32_t(f.pass)+1u);
                return out;
            };
            pd.stencilEnabled=true;pd.stencilReference=packet.stencil.reference;
            pd.stencilReadMask=packet.stencil.read_mask;pd.stencilWriteMask=packet.stencil.write_mask;
            pd.stencilFrontFace=face(packet.stencil.front);pd.stencilBackFace=face(packet.stencil.back);
        } else if(packet.stencil_equal) {
            pd.stencilEnabled=true;pd.stencilReference=*packet.stencil_equal;
            pd.stencilReadMask=255;pd.stencilWriteMask=0;
            pd.stencilFrontFace.compareFunction=pd.stencilBackFace.compareFunction=RenderComparisonFunction::EQUAL;
        }
        pd.depthEnabled=packet.depth_test || packet.depth_write;
        pd.depthWriteEnabled=packet.depth_write;
        const RenderComparisonFunction comparisons[]={RenderComparisonFunction::ALWAYS,
            RenderComparisonFunction::LESS,RenderComparisonFunction::LESS_EQUAL,RenderComparisonFunction::GREATER,
            RenderComparisonFunction::NEVER,RenderComparisonFunction::EQUAL,RenderComparisonFunction::NOT_EQUAL,
            RenderComparisonFunction::GREATER_EQUAL};
        pd.depthFunction=packet.depth_test?comparisons[uint32_t(packet.depth_compare)]:RenderComparisonFunction::ALWAYS;
        if(packet.depth_bias_constant_factor || packet.depth_bias_slope_factor) {
            if(double(packet.depth_bias_constant_factor)<std::numeric_limits<int32_t>::min() ||
               double(packet.depth_bias_constant_factor)>std::numeric_limits<int32_t>::max() ||
               std::trunc(packet.depth_bias_constant_factor)!=packet.depth_bias_constant_factor)
                throw Error(ErrorCode::unsupported,"Native depth bias constant is not integral");
            pd.depthBias=int32_t(packet.depth_bias_constant_factor);
            pd.slopeScaledDepthBias=packet.depth_bias_slope_factor;
        }
        pd.multisampling.sampleCount=packet.samples;
        if(scene_color && packet.stride==32) {pd.inputElements=homogeneous_color_elements;pd.inputElementsCount=2;}
        if(textured) { pd.inputElements=ui_elements; pd.inputElementsCount=3; }
        if(packet.vertex_register_image) {
            // One vec4 per fetched register, at the register's own location.
            // The order is the register number, so the feed and the translated
            // program agree without either reproducing the other's ordering.
            for(uint32_t register_index=0;register_index<packet.stride/16;++register_index)
                register_image_elements[register_index]=RenderInputElement{
                    "TEXCOORD",register_index,register_index,RenderFormat::R32G32B32A32_FLOAT,0,register_index*16};
            pd.inputElements=register_image_elements;
            pd.inputElementsCount=packet.stride/16;
        } else if(scene_material) {
            const bool seven_uv=packet.pixel_shader.source_hash==0x0D4F6E005F24DA71ull;
            pd.inputElements=seven_uv?seven_uv_material_elements:(packet.stride==148?retail_material_elements:(packet.stride==84?extended_material_elements:(packet.stride==68?shadow_material_elements:material_elements)));
            pd.inputElementsCount=seven_uv?11:(packet.stride==148?13:(packet.stride==84?9:(packet.stride==68?7:5)));
        }
        if(ground){pd.inputElements=ground_elements;pd.inputElementsCount=15;}
        if(shadow_layered){pd.inputElements=shadow_layered_elements;pd.inputElementsCount=shadow_layered_layout(packet.vertex_shader.source_hash,packet.pixel_shader.source_hash).tangent_normal?15:13;}
        if(scene_depth_textured) {pd.inputElements=depth_textured_elements;pd.inputElementsCount=2;}
        if(scene_atmosphere) {pd.inputElements=atmosphere_elements;pd.inputElementsCount=4;}
        if(postfx) {pd.inputElements=postfx_elements;pd.inputElementsCount=2;}
        if(scene_fog) {pd.inputElements=fog_elements;pd.inputElementsCount=3;}
        if(translated) {
            // No vertex input at all: the translated program reads the guest's
            // memory through its fetch constants, and owns the clip position.
            pd.inputSlots=nullptr;pd.inputSlotsCount=0;pd.inputElements=nullptr;pd.inputElementsCount=0;
            pd.specConstants=nullptr;pd.specConstantsCount=0;
        }
        if(ui || scene_textured || native_fog || scene_atmosphere) {
            if(ui) pd.inputElementsCount=dual_ui?4:3;
            pd.specConstants=&alpha_spec; pd.specConstantsCount=1;
        }
        // Every input location the program declares must have an attribute description (VUID-VkGraphicsPipelineCreateInfo-Input-07904). The element lists
        // above are per family and a translated family can declare more UVs than its list has, which left locations 5..14 with none. The missing ones get an
        // element over the vertex stream's own first 16 bytes - a valid attribute, and the family is named once so its table can be extended from evidence.
        std::vector<RenderInputElement> declared_input_elements;
        if(pd.inputElements != nullptr && pd.inputElementsCount != 0) {
            const std::vector<uint32_t> declared = spirv_vertex_input_locations(packet.vertex_shader.spirv,packet.vertex_shader.spirv_digest);
            std::string missing;
            for(const uint32_t location:declared) {
                bool covered=false;
                for(uint32_t i=0;i<pd.inputElementsCount && !covered;++i) covered=pd.inputElements[i].location==location;
                if(covered) continue;
                if(declared_input_elements.empty())
                    declared_input_elements.assign(pd.inputElements,pd.inputElements+pd.inputElementsCount);
                declared_input_elements.emplace_back("TEXCOORD",location,location,RenderFormat::R32G32B32A32_FLOAT,0u,0u);
                missing += (missing.empty()?"":",") + std::to_string(location);
            }
            if(!declared_input_elements.empty()) {
                static std::atomic<std::uint32_t> logged{0};
                if(logged.fetch_add(1,std::memory_order_relaxed)<8)
                    std::fprintf(stderr,"native pipeline: vertex program %016llX declares input locations [%s] its element table lacks; described from the "
                                        "stream's first 16 bytes (stride %u, %u element(s) added)\n",
                                 (unsigned long long)packet.vertex_shader.source_hash,missing.c_str(),packet.stride,
                                 uint32_t(declared_input_elements.size()-pd.inputElementsCount));
                pd.inputElements=declared_input_elements.data();
                pd.inputElementsCount=uint32_t(declared_input_elements.size());
            }
        }
        // Final descriptors, including family-specific vertex layouts and
        // specialization constants, are the identity. No packet source hash,
        // object address, or dynamic buffer/descriptor contents can substitute.
        // Measurement: the exact SPIR-V the composed clothing pipeline is built from, once per distinct module. A pair whose edited artifact does not show
        // up here is not drawn by the file that was edited, whatever the artifact directory resolves to.
        if(packet.vertex_shader.source_hash==0xA302D8E66E30062Cull && packet.pixel_shader.source_hash==0xB866EEB4542EC5FCull) {
            static std::mutex shader_trace_mutex;
            static std::set<std::pair<uint64_t,uint64_t>> shader_trace_seen;
            std::lock_guard lock(shader_trace_mutex);
            if(shader_trace_seen.emplace(packet.vertex_shader.spirv_digest,packet.pixel_shader.spirv_digest).second)
                std::fprintf(stderr,"native clothing pipeline: vs_words=%zu vs_digest=%016llX ps_words=%zu ps_digest=%016llX ps_version=%08X ps_head=%08X\n",
                    packet.vertex_shader.spirv.size(),(unsigned long long)packet.vertex_shader.spirv_digest,
                    packet.pixel_shader.spirv.size(),(unsigned long long)packet.pixel_shader.spirv_digest,
                    packet.pixel_shader.spirv.size()>1?packet.pixel_shader.spirv[1]:0u,
                    packet.pixel_shader.spirv.empty()?0u:packet.pixel_shader.spirv[0]);
        }
        // The key is built into one scratch key the thread keeps (no allocation for a cached pipeline); a miss that retains it moves it into the cache.
        thread_local PipelineCacheKey scratch_key;
        PipelineCacheKey* pipeline_key=nullptr;
        uint64_t pipeline_hash=0;
        std::shared_ptr<Impl::PipelineBundle> bundle;
        if(impl_->pipeline_cache) {
            if(fill_pipeline_cache_key(pd,layout_desc,{vs,"main",plume::RenderShaderFormat::SPIRV,packet.vertex_shader.spirv_digest},
                {ps,"main",plume::RenderShaderFormat::SPIRV,packet.pixel_shader.spirv_digest},scratch_key))
                pipeline_key=&scratch_key;
            if(pipeline_key) {
                pipeline_hash=pipeline_cache_key_hash(*pipeline_key);
                const auto range=impl_->pipeline_index.equal_range(pipeline_hash);
                for(auto found=range.first;found!=range.second;++found) {
                    const auto& cached=impl_->pipeline_bundles[found->second];
                    if(cached.hash==pipeline_hash && cached.key==*pipeline_key) {
                        bundle=cached.bundle;break;
                    }
                }
            }
        }
        if(bundle) {
            if(performance)++performance->pipeline_cache_hits;
        } else {
            const bool retain=pipeline_key &&
                impl_->pipeline_bundles.size()<Impl::max_cached_pipelines &&
                pipeline_key->bytes.capacity()<=Impl::max_pipeline_key_bytes-impl_->pipeline_key_bytes;
            // native_pipeline_prewarm: the pipeline an earlier session created for this very key and layout kind, made again on the prewarm
            // thread. Mode 1 takes it when it is ready; anything else (still being made, never seen, mode 2) creates it here as before.
            Impl::PipelinePrewarm::Found warm;
            if(impl_->prewarm && pipeline_key)warm=impl_->prewarm->find(pipeline_hash,*pipeline_key,cached_set);
            if(warm.state==Impl::PipelinePrewarm::State::ready && impl_->prewarm->mode==1) {
                bundle=warm.bundle;
                impl_->prewarm->adopted.fetch_add(1,std::memory_order_relaxed);
            } else if(warm.state==Impl::PipelinePrewarm::State::ready && impl_->prewarm->mode==3 && retain && warm.bundle && warm.bundle->pipeline) {
                // native_pipeline_prewarm=3: only the prewarm thread's VkPipeline (and the shader modules it was made
                // from) is taken; the pipeline layout is the presenter's own, made here exactly as the creation below makes it (the translated set
                // layout swapped in), so every bind names the presenter's layout objects as without prewarm. The two layouts are created from the
                // same description (the key round-trips it), so the pipeline is layout-compatible with it. Only for a key the cache retains: the
                // prewarm entry is left without its objects and is never handed out again (the presenter's cache answers that key from now on).
                bundle=std::make_shared<Impl::PipelineBundle>();
                bundle->layout=profile_create<VulkanPipelineLayout>(performance,&RenderPerformance::layout_creations,
                    &RenderPerformance::layout_creation_ns,[&] {return device->createPipelineLayout(layout_desc);});
                checked<VulkanPipelineLayout>(bundle->layout);
                if(cached_set) {
                    auto* plume_layout=checked<VulkanPipelineLayout>(bundle->layout);
                    const VkDescriptorSetLayout set_layout=impl_->translated_set_layout(packet.texture_bindings);
                    VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
                    info.setLayoutCount=1;info.pSetLayouts=&set_layout;
                    VkPipelineLayout ours=VK_NULL_HANDLE;
                    check(vkCreatePipelineLayout(d->vk,&info,nullptr,&ours),ErrorCode::creation,"translated pipeline layout");
                    vkDestroyPipelineLayout(d->vk,plume_layout->vk,nullptr);
                    plume_layout->vk=ours;
                }
                bundle->vertex=std::move(warm.bundle->vertex);
                bundle->pixel=std::move(warm.bundle->pixel);
                bundle->pipeline=std::move(warm.bundle->pipeline);
                impl_->prewarm->adopted.fetch_add(1,std::memory_order_relaxed);
            } else {
            bundle=std::make_shared<Impl::PipelineBundle>();
            bundle->vertex=profile_create<VulkanShader>(performance,&RenderPerformance::shader_creations,
                &RenderPerformance::shader_creation_ns,[&] {
                    return device->createShader(vs.data(),vs.size()*4,"main",RenderShaderFormat::SPIRV);
                });
            bundle->pixel=profile_create<VulkanShader>(performance,&RenderPerformance::shader_creations,
                &RenderPerformance::shader_creation_ns,[&] {
#if defined(__APPLE__)
                    const std::vector<uint32_t> ps_words=apple_fragment_spirv(ps.data(),ps.size()*4);
                    return device->createShader(ps_words.data(),ps_words.size()*4,"main",RenderShaderFormat::SPIRV);
#else
                    return device->createShader(ps.data(),ps.size()*4,"main",RenderShaderFormat::SPIRV);
#endif
                });
            checked<VulkanShader>(bundle->vertex);checked<VulkanShader>(bundle->pixel);
            bundle->layout=profile_create<VulkanPipelineLayout>(performance,&RenderPerformance::layout_creations,
                &RenderPerformance::layout_creation_ns,[&] {return device->createPipelineLayout(layout_desc);});
            checked<VulkanPipelineLayout>(bundle->layout);
            if(cached_set) {
                // Our pipeline layout over the translated set layout with dynamic blocks, swapped into the Plume object (which destroys it with
                // itself). A translated pipeline pushes no constants, so the layout is the one set.
                auto* plume_layout=checked<VulkanPipelineLayout>(bundle->layout);
                const VkDescriptorSetLayout set_layout=impl_->translated_set_layout(packet.texture_bindings);
                VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
                info.setLayoutCount=1;info.pSetLayouts=&set_layout;
                VkPipelineLayout ours=VK_NULL_HANDLE;
                check(vkCreatePipelineLayout(d->vk,&info,nullptr,&ours),ErrorCode::creation,"translated pipeline layout");
                vkDestroyPipelineLayout(d->vk,plume_layout->vk,nullptr);
                plume_layout->vk=ours;
            }
            pd.pipelineLayout=bundle->layout.get();pd.vertexShader=bundle->vertex.get();pd.pixelShader=bundle->pixel.get();
            const uint32_t slow_us=impl_->pipeline_slow_log_us;
            const ThreadUsage usage0=slow_us?ThreadUsage::now():ThreadUsage{};
            const auto create_begin=slow_us?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
            bundle->pipeline=profile_create<VulkanGraphicsPipeline>(performance,&RenderPerformance::pipeline_creations,
                &RenderPerformance::pipeline_creation_ns,[&] {return device->createGraphicsPipeline(pd);});
            checked<VulkanGraphicsPipeline>(bundle->pipeline);
            if(slow_us) {
                const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-create_begin).count();
                if(ms*1000.0>=slow_us) {
                    const ThreadUsage usage1=ThreadUsage::now();
                    std::fprintf(stderr,"native pipeline slow: ms=%.2f cpu_ms=%.2f majflt=%ld inblock=%ld nvcsw=%ld nivcsw=%ld vs=%016llX ps=%016llX "
                                        "vs_words=%zu ps_words=%zu key=%016llX translated=%d vk_cache=%d\n",
                                 ms,usage1.cpu_ms-usage0.cpu_ms,usage1.majflt-usage0.majflt,usage1.inblock-usage0.inblock,
                                 usage1.nvcsw-usage0.nvcsw,usage1.nivcsw-usage0.nivcsw,
                                 (unsigned long long)packet.vertex_shader.spirv_digest,(unsigned long long)packet.pixel_shader.spirv_digest,
                                 vs.size(),ps.size(),(unsigned long long)pipeline_hash,int(translated),int(impl_->vk_cache!=nullptr));
                }
            }
            if(impl_->prewarm)   // before the key moves into the cache below
                impl_->prewarm->after_live(warm,pipeline_hash,pipeline_key,cached_set,vs,packet.vertex_shader.spirv_digest,ps,
                                           packet.pixel_shader.spirv_digest,packet.vertex_shader.source_hash,packet.pixel_shader.source_hash);
            }
            if(retain) {
                pipeline_key->bytes.shrink_to_fit();   // the key was built with room to spare; a cached one keeps only what it holds
                const auto allocated_bytes=pipeline_key->bytes.capacity();
                impl_->pipeline_bundles.push_back({pipeline_hash,std::move(*pipeline_key),bundle});
                impl_->pipeline_index.emplace(pipeline_hash,impl_->pipeline_bundles.size()-1);
                impl_->pipeline_key_bytes+=allocated_bytes;
                if(performance) {
                    ++performance->pipeline_cache_misses;
                    performance->pipeline_cache_entries=impl_->pipeline_bundles.size();
                    performance->pipeline_cache_key_bytes=impl_->pipeline_key_bytes;
                }
            } else if(performance)++performance->pipeline_cache_bypasses;
        }
        // native_translated_lean_path: the pipeline this translated draw's state names, for the next draw of that state.
        if(translated && cached_set && impl_->translated_lean_path && bundle) {
            TranslatedPipelineState state;
            const uint64_t hash=translated_pipeline_state(packet,state);
            if(impl_->translated_pipeline_count>=8192) {
                impl_->translated_pipelines.clear();impl_->translated_pipeline_count=0;
                impl_->pipeline_by_id.clear();++impl_->translated_pipeline_generation;
            }
            auto& bucket=impl_->translated_pipelines[hash];
            if(std::none_of(bucket.begin(),bucket.end(),[&](const auto& e) {return e.first==state;})) {
                bucket.emplace_back(std::move(state),bundle);
                ++impl_->translated_pipeline_count;
            }
        }
        lap.mark(perf.t_pipeline);
        // Measurement (translated packets only): the state the pipeline and the
        // pass actually get, once per pair. A translated draw that rasterises
        // nothing has to be told apart from one that is not in the presented
        // pass, draws with an empty scissor, or writes with a zero mask.
        if(translated && !first_sight_quiet_setting()) {   // native_first_sight_lean bit 2: not written
            static std::mutex translated_log_mutex;
            static std::set<std::pair<uint64_t,uint64_t>> translated_logged;
            std::lock_guard lock(translated_log_mutex);
            if(translated_logged.emplace(packet.vertex_shader.source_hash,packet.pixel_shader.source_hash).second) {
                std::fprintf(stderr,"translated draw: frame=%llu draw=%llu %ux%u samples=%u viewport=%g,%g,%g,%g,%g,%g scissor=%d,%d,%d,%d indices=%zu "
                    "blend=%d mask=%X depth=%d/%d/%d color_id=%llu depth_id=%llu pass_shadow=%d continue=%d target=%08X/%08X/%08X\n",
                    (unsigned long long)packet.frame_id,(unsigned long long)packet.draw_id,packet.width,packet.height,packet.samples,
                    packet.viewport[0],packet.viewport[1],packet.viewport[2],packet.viewport[3],packet.viewport[4],packet.viewport[5],
                    packet.scissor[0],packet.scissor[1],packet.scissor[2],packet.scissor[3],packet.indices_size(),
                    packet.blend?1:0,packet.color_write_mask,packet.depth_test?1:0,packet.depth_write?1:0,uint32_t(packet.depth_compare),
                    (unsigned long long)impl_->color_id,(unsigned long long)impl_->depth_id,pass_is_shadow?1:0,continue_attachments?1:0,
                    packet.attachment_target?packet.attachment_target->surface:0u,
                    packet.attachment_target?packet.attachment_target->color:0u,
                    packet.attachment_target?packet.attachment_target->depth:0u);
            }
        }
        if(clothing_bind) {
            auto record=clothing_bind_record(packet,clothing_path,impl_->pass_serial);
            record.memo_hit=clothing_memo_hit;record.set=translated_set;record.offsets=dynamic_offsets;record.offsets_known=cached_set;
            record.blocks_in_ring=in_ring;record.memory_resident=memory_resident;
            for(auto& t:record.textures) {
                if(t.index<bound_texture.size())t.texture=bound_texture[t.index];
                if(Impl::cascade_texture(packet.textures[t.index]))t.cascade=t.binding==28u?0:1;
                if(const auto f=clothing_intended.find(t.binding);f!=clothing_intended.end())t.view=f->second;
                if(const auto f=clothing_intended.find(t.binding+1);f!=clothing_intended.end())t.sampler=f->second;
            }
            note_clothing_bind(std::move(record));
        }
        draws.push_back({std::move(bundle),vb_offset,ib_offset,std::move(texture_upload),
            std::move(texture),std::move(texture_views),std::move(bound_texture),std::move(sampler),
            std::move(descriptors),push,material_push,depth_alpha_reference,sampled_pixel_constants,slot,false,needs_dummy});
        draws.back().translated_set=translated_set;
        draws.back().dynamic_offsets=dynamic_offsets;
        draws.back().index16=index16;
    }
    prep_job.finish();   // native_lean_pre: the helpers free before the last ring batch
    impl_->lean_pre_not_ready+=prep_job.not_ready;
    ring_jobs.flush();   // native_ring_copy_async: the last batch, joined before the record chunks start
    perf.texture_bindings+=texture_bindings;
    lap.mark(perf.t_buffers);
    // native_arena_overlap: the deferred copies run on the helpers while this thread records; they are joined, and the arena flushed and
    // unmapped, after the record and before the ring flush and the submit. The guard joins on every way out of the pass (the copies'
    // sources and the arena are this frame's locals).
    struct OverlapJoin {
        PassHelpers* helpers=nullptr;
        ~OverlapJoin() {if(helpers)helpers->join();}
        void operator()() {if(helpers){helpers->join();helpers=nullptr;}}
    } overlap_join;
    const bool overlap_arena=RenderSession::arena_overlap_setting() && !arena.deferred.empty() && impl_->pass_helpers;
    if(overlap_arena) {
        impl_->pass_helpers->start(arena.deferred.size(),16,[&arena](size_t begin,size_t end) {arena.copy_deferred(begin,end);});
        overlap_join.helpers=impl_->pass_helpers.get();
    } else if(!arena.deferred.empty() && impl_->pass_helpers) {
        impl_->pass_helpers->parallel_for(arena.deferred.size(),16,[&](size_t begin,size_t end) {arena.copy_deferred(begin,end);});
        arena.deferred.clear();
    }
    lap.mark(perf.t_arena_copy);
    if(arena_reserved>(8ull<<20)) {
        static std::atomic<uint32_t> logged{0};
        if(logged.fetch_add(1,std::memory_order_relaxed)%512u==0u)
            std::fprintf(stderr,"native arena use: used=%.1f MB of %.1f MB packets=%zu\n",double(arena.used)/1048576.0,double(arena_reserved)/1048576.0,
                         packets.size());
    }
    if(!overlap_arena)arena.finish();   // one flush and one unmap for every draw's vertices, indices and constants; nothing reads the arena before the submit below
    lap.mark(perf.t_buffers);
    const RenderTexture* attachment=color.get();
    RenderFramebufferDesc fd;
    fd.colorAttachments=&attachment; fd.colorAttachmentsCount=1; fd.depthAttachment=depth.get();
    auto framebuffer=device->createFramebuffer(fd);
    checked<VulkanFramebuffer>(framebuffer);
    auto& msaa=impl_->msaa;
    if(packet.samples>1) impl_->keep_alive(msaa);   // the previous pass's, if it is still running
    if(packet.samples>1)
        msaa=std::make_unique<MsaaAttachments>(device.get(),packet,color.get(),depth.get(),(resolve_for_postfx || pass_is_shadow)?resolved_depth.get():nullptr,!continue_attachments,
                                             &impl_->msaa_shared);
    std::vector<uint64_t> attachment_writes;
    if(!continue_attachments || std::any_of(packets.begin(),packets.end(),[](const DrawPacket& p){return p.color_write_mask!=0;}))
        attachment_writes.push_back(impl_->color_id);
    if(!continue_attachments || std::any_of(packets.begin(),packets.end(),[](const DrawPacket& p){return p.depth_write;}))
        attachment_writes.push_back(impl_->depth_id);
    if(!pass_is_shadow && packet.samples>1 && (resolve_for_postfx || want_readback))
        attachment_writes.push_back(impl_->resolved_id);
    if(resolve_for_postfx || (pass_is_shadow && packet.samples>1))attachment_writes.push_back(impl_->resolved_depth_id);
    // The packets the shadow skip dropped are not recorded, so the ledger must not expect them (else the first recorded draw after
    // a skip throws "Recorded draw differs from prepared execution", and the session stays terminal for every later present).
    std::vector<bool>& skipped_draws=scratch->skipped;
    skipped_draws.assign(packets.size(),false);
    // native_lean_records=1: packet i's full entry (draws holds only the draws that are not compact ones); null for a compact one.
    const auto full_entry=[&](size_t i) -> const DrawResources* {
        if(lean_records!=1)return i<draws.size()?&draws[i]:nullptr;
        return (entry_of[i]&kLeanEntry)?nullptr:&draws[entry_of[i]];
    };
    if(lean_records==1 && draws.size()+leans.size()!=packets.size())
        throw Error(ErrorCode::invalid_input,"native_lean_records: "+std::to_string(draws.size())+" full and "+std::to_string(leans.size())+
                    " compact entries for "+std::to_string(packets.size())+" packets");
    for(size_t i=0;i<packets.size();++i)if(const auto* draw=full_entry(i))skipped_draws[i]=draw->skipped;
    if(g_clothing_bind_window.load(std::memory_order_relaxed) && g_clothing_bind_log.load(std::memory_order_relaxed)) {
        // native_clothing_bind_log: the pipeline object each caster and clothing receiver of a burst present is recorded with.
        std::string line;
        for(size_t i=0;i<packets.size();++i) {
            const auto& p=packets[i];
            if(!pass_is_shadow && !clothing_pixel(p.pixel_shader.source_hash))continue;
            const RenderPipeline* pipeline=nullptr;bool lean=false,skipped=false;
            if(const auto* draw=full_entry(i)) {pipeline=draw->bundle?draw->bundle->pipeline.get():nullptr;skipped=draw->skipped;}
            else if(lean_records==1) {pipeline=leans[entry_of[i]&~kLeanEntry].pipeline;lean=true;}
            char one[96];
            std::snprintf(one,sizeof one," d%llu:%s%s%llx",(unsigned long long)p.draw_id,lean?"L":"F",skipped?"S":"",
                          (unsigned long long)uint64_t(reinterpret_cast<uintptr_t>(pipeline)));
            line+=one;
        }
        if(!pass_is_shadow) {
            // Every draw of this pass that reads a clothing receiver's vertex bytes (same composite identity), with its programs and depth state:
            // a receiver drawn over an earlier pass of the same mesh depends on both computing the same depth.
            std::set<const void*> sources;
            for(const auto& p:packets)
                if(clothing_pixel(p.pixel_shader.source_hash))
                    for(const auto& source:p.vertices_sources)if(source)sources.insert(source.get());
            std::string same;
            for(size_t i=0;i<packets.size();++i) {
                const auto& p=packets[i];
                bool shares=false;
                for(const auto& source:p.vertices_sources)shares|=source && sources.contains(source.get());
                if(!shares)continue;
                char one[160];
                std::snprintf(one,sizeof one," [%zu d%llu vs=%08llX ps=%08llX id=%06llX depth=%d/%d/%u blend=%d mask=%X bias=%g/%g]",i,(unsigned long long)p.draw_id,
                              (unsigned long long)(p.vertex_shader.source_hash>>32),(unsigned long long)(p.pixel_shader.source_hash>>32),
                              (unsigned long long)(p.vertices_identity&0xFFFFFF),int(p.depth_test),int(p.depth_write),uint32_t(p.depth_compare),int(p.blend),
                              p.color_write_mask,double(p.depth_bias_constant_factor),double(p.depth_bias_slope_factor));
                same+=one;
            }
            std::fprintf(stderr,"native clothing mesh draws: present=%llu pass=%llu%s\n",(unsigned long long)g_composing_present.load(std::memory_order_relaxed),
                         (unsigned long long)impl_->pass_serial,same.c_str());
        }
        std::fprintf(stderr,"native clothing pipelines: present=%llu pass=%llu shadow=%d target=%ux%u%s\n",
                     (unsigned long long)g_composing_present.load(std::memory_order_relaxed),(unsigned long long)impl_->pass_serial,int(pass_is_shadow),
                     packets.empty()?0u:packets.front().width,packets.empty()?0u:packets.front().height,line.c_str());
    }
    // Which output the ledger does not know (the bare message hid a session that failed ~7 times a second on the centre's views).
    for(const uint64_t id:attachment_writes) if(!impl_->execution.known(id)) {
        const char* name=id==impl_->color_id?"color":id==impl_->depth_id?"depth":id==impl_->resolved_id?"resolved":id==impl_->resolved_depth_id?"resolved_depth":"?";
        throw Error(ErrorCode::invalid_input,std::string("Unknown execution attachment output: ")+name+" id="+std::to_string(id)+
            " shadow="+std::to_string(pass_is_shadow)+" continue="+std::to_string(continue_attachments)+" samples="+std::to_string(packet.samples)+
            " size="+std::to_string(packet.width)+"x"+std::to_string(packet.height)+" postfx="+std::to_string(resolve_for_postfx)+
            " frame="+std::to_string(packet.frame_id)+" draw="+std::to_string(packet.draw_id));
    }
    // native_parallel_record: the draw loop below, recorded into secondary command buffers in
    // contiguous chunks, started here on the pass helpers (the draws' entries, the arena and the framebuffer are final) so they record while this
    // thread prepares the ledger, records the uploads and clears and opens the render pass; this thread records whatever chunk no helper took.
    // A chunk is the loop's own code over its range from a cleared state, so its first draw binds viewport, scissor, pipeline and indices as the
    // loop's first draw does. Each chunk but the first starts at a draw that binds its own descriptor set and pushes nothing; a draw that reads a
    // set or push constants its chunk did not bind (they came from before the chunk) makes the pass record inline as today.
    ParallelRecord* const prec=impl_->parallel_record.get();
    std::shared_ptr<void> prec_owner;   // the pass's secondary buffers, to its (or its batch's) fence; declared before the join guard below
    std::vector<VkCommandBuffer> prec_buffers;
    bool prec_active=false;
    // The record loop's body over [begin, end) into a sink (RecordSink: a secondary buffer). Mirrors the loop below line for line; the only
    // additions are the inherited-state test and the counts.
    const auto record_reads=[](const RenderPipelineLayout* layout,bool vertex) -> uint8_t {
        const auto* l=static_cast<const VulkanPipelineLayout*>(layout);
        return uint8_t((l && !l->descriptorSetLayouts.empty()?RecordCanonDraw::kSet:0)|(l && !l->pushConstantRanges.empty()?RecordCanonDraw::kPush:0)|
                       (vertex?RecordCanonDraw::kVertex:0));
    };
    // What a chunk reads, by value: the job may outlive this function (native_record_defer_join), so it names no local of it. The storage
    // these point at is the pass's (the scratch entries, the full entries, the packets) and, when deferred, is held to the batch's flush.
    struct ChunkView {
        PacketRefs packets;
        uint32_t lean_records=0;
        const uint32_t* entry_of=nullptr;
        const LeanDraw* leans=nullptr;
        const DrawResources* draws=nullptr;
        size_t draws_size=0;
        VkBuffer ring_vk=VK_NULL_HANDLE,arena_vk=VK_NULL_HANDLE;
        const DrawResources* full_entry(size_t i) const {
            if(lean_records!=1)return i<draws_size?&draws[i]:nullptr;
            return (entry_of[i]&kLeanEntry)?nullptr:&draws[entry_of[i]];
        }
    };
    const auto record_chunk=[record_reads](const ChunkView& v,ParallelRecord::Result& out,RecordSink& sink) {
        bool recorded_any=false,set_written=false,push_written=false;
        std::array<float,6> last_viewport{};
        std::array<int32_t,4> last_scissor{};
        const RenderPipeline* last_pipeline=nullptr;
        int last_index_binding=0;
        const auto graphics=[&](const RenderPipeline* p) -> VkPipeline {
            const auto* v=static_cast<const VulkanPipeline*>(p);
            if(!v || v->type!=VulkanPipeline::Type::Graphics) {out.error=true;return VK_NULL_HANDLE;}
            return static_cast<const VulkanGraphicsPipeline*>(v)->vk;
        };
        const auto draw_reads=[&](size_t i,uint8_t reads) {
            if(((reads&RecordCanonDraw::kSet) && !set_written) || ((reads&RecordCanonDraw::kPush) && !push_written))
                if(!out.inherit) {out.inherit=true;out.inherit_at=i;}
        };
        for(size_t i=out.begin;i<out.end && !out.error;++i) {
            const auto& packet=v.packets[i];
            const LeanDraw* compact=v.lean_records==1 && (v.entry_of[i]&kLeanEntry)?&v.leans[v.entry_of[i]&~kLeanEntry]:nullptr;
            if(compact) {
                const auto& d=*compact;
                if(!recorded_any || d.viewport!=last_viewport) {sink.viewport(d.viewport);last_viewport=d.viewport;}
                if(!recorded_any || d.scissor!=last_scissor) {sink.scissor(d.scissor);last_scissor=d.scissor;}
                if(!recorded_any || d.pipeline!=last_pipeline) {
                    const VkPipeline p=graphics(d.pipeline);
                    if(!p)break;
                    sink.pipeline(p);last_pipeline=d.pipeline;
                }
                recorded_any=true;
                sink.set(d.vk_layout,d.set,uint32_t(d.dynamic_offsets.size()),d.dynamic_offsets.data());set_written=true;
                const bool by_first_index=d.ib_offset%4==0 && d.ib_offset/4<=UINT32_MAX;
                const VkBuffer index_buffer=d.ib_in_ring?v.ring_vk:v.arena_vk;
                const int bound_index=by_first_index?(d.ib_in_ring?3:2):0;
                if(!by_first_index || bound_index!=last_index_binding) {
                    sink.index(index_buffer,by_first_index?0:d.ib_offset,VK_INDEX_TYPE_UINT32);last_index_binding=bound_index;
                }
                const uint8_t reads=record_reads(d.layout,false);
                draw_reads(i,reads);
                sink.draw(d.index_count,by_first_index?uint32_t(d.ib_offset/4):0u,reads);
                ++out.draws;++out.compact;
                continue;
            }
            const auto& draw=*v.full_entry(i);
            if(draw.skipped)continue;
            const bool lean=draw.lean;
            const auto& vp=lean?draw.viewport:packet.viewport;
            if(!recorded_any || vp!=last_viewport) {sink.viewport(vp);last_viewport=vp;}
            const auto& sc=lean?draw.scissor:packet.scissor;
            if(!recorded_any || sc!=last_scissor) {sink.scissor(sc);last_scissor=sc;}
            const auto* layout=static_cast<const VulkanPipelineLayout*>(draw.bundle->layout.get());
            if(!recorded_any || draw.bundle->pipeline.get()!=last_pipeline) {
                const VkPipeline p=graphics(draw.bundle->pipeline.get());
                if(!p)break;
                sink.pipeline(p);last_pipeline=draw.bundle->pipeline.get();
            }
            recorded_any=true;
            if(lean || (packet.abi!=DrawPacket::Abi::authored_color_v1 && packet.abi!=DrawPacket::Abi::scene_color_v1 &&
               packet.abi!=DrawPacket::Abi::scene_depth_v1)) {
                if(draw.translated_set)
                    sink.set(layout->vk,draw.translated_set,uint32_t(draw.dynamic_offsets.size()),draw.dynamic_offsets.data());
                else {
                    const auto* set=static_cast<const VulkanDescriptorSet*>(draw.descriptors.get());
                    if(!set) {out.error=true;break;}
                    sink.set(layout->vk,set->vk,0,nullptr);
                }
                set_written=true;
            }
            const void* push=nullptr;
            if(lean || packet.abi==DrawPacket::Abi::scene_translated_v1) {
            } else if(ground_material_spec(packet) || is_shadow_layered_packet(packet) || native_raster_material_packet(packet) || packet.abi==DrawPacket::Abi::scene_color_v1) {
                push=draw.sampled_pixel_constants.data();
            } else if(packet.abi==DrawPacket::Abi::scene_material_v1) {
                push=&draw.material_push;
            } else if(packet.abi==DrawPacket::Abi::scene_depth_textured_v2 || packet.abi==DrawPacket::Abi::scene_atmosphere_v1) {
                push=&draw.depth_alpha_reference;
            } else if(packet.abi==DrawPacket::Abi::scene_fog_v1 || is_world_textured_packet(packet) || (packet.abi==DrawPacket::Abi::postfx_downsample_v1 && !packet.pixel_constants.empty())) {
                push=draw.sampled_pixel_constants.data();
            } else if(packet.abi!=DrawPacket::Abi::authored_color_v1 && packet.abi!=DrawPacket::Abi::scene_textured_v1 &&
               packet.abi!=DrawPacket::Abi::scene_color_v1 && packet.abi!=DrawPacket::Abi::scene_depth_v1 &&
               packet.abi!=DrawPacket::Abi::scene_depth_textured_v1 && packet.abi!=DrawPacket::Abi::postfx_downsample_v1 &&
               packet.abi!=DrawPacket::Abi::scene_translated_v1) {
                push=&draw.push;
            }
            if(push) {
                if(layout->pushConstantRanges.empty()) {out.error=true;break;}   // the loop would push past the layout (Plume asserts only)
                sink.push(layout,push);push_written=true;
            }
            const uint32_t index_count=lean?draw.index_count:uint32_t(packet.indices_size());
            const uint32_t index_size=draw.index16?2u:4u;
            const bool by_first_index=draw.ib_offset%index_size==0 && draw.ib_offset/index_size<=UINT32_MAX;
            const VkBuffer index_buffer=draw.ib_in_ring?v.ring_vk:v.arena_vk;
            const bool vertex=!lean && packet.abi!=DrawPacket::Abi::scene_translated_v1;
            if(vertex)sink.vertex(v.arena_vk,draw.vb_offset);
            const int bound_index=by_first_index?(draw.ib_in_ring?3:draw.index16?1:2):0;
            if(!by_first_index || bound_index!=last_index_binding) {
                sink.index(index_buffer,by_first_index?0:draw.ib_offset,
                           draw.index16?VK_INDEX_TYPE_UINT16:VK_INDEX_TYPE_UINT32);
                last_index_binding=bound_index;
            }
            const uint8_t reads=record_reads(layout,vertex);
            draw_reads(i,reads);
            sink.draw(index_count,by_first_index?uint32_t(draw.ib_offset/index_size):0u,reads);
            ++out.draws;
        }
    };
    // native_record_defer_join: this pass's deferred render pass, when it has one (declared before the join guard: on an exception the guard
    // joins the chunks before this goes). DeferInputs: the storage its chunks read that would otherwise be reused by the next pass.
    struct DeferInputs {
        std::vector<LeanDraw> leans;
        std::vector<uint32_t> entry_of;
        std::vector<const DrawPacket*> packets;
    };
    std::shared_ptr<Impl::DeferredRecord> defer_state;
    // Joins the chunks on every way out (an exception too), before anything they read goes: declared after the body and the tables it reads.
    struct ParallelRecordJoin {
        PassHelpers* helpers=nullptr;
        ~ParallelRecordJoin() {if(helpers)helpers->join();}
        void operator()() {if(helpers){helpers->join();helpers=nullptr;}}
    } prec_join;
    if(ring_jobs.on) {
        // native_ring_copy_async: every recorded copy is made before anything later in the pass (the chunks, the ring flush, the submit).
        const auto join_started=std::chrono::steady_clock::now();
        ring_jobs.join();
        impl_->ring_copy_join_ns+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-join_started).count());
        const auto& copies=*ring_jobs.list;
        ++impl_->ring_copy_passes;impl_->ring_copy_copies+=copies.size();impl_->ring_copy_batches+=ring_jobs.batches;
        for(const auto& c:copies)impl_->ring_copy_bytes+=c.bytes;
        if(impl_->ring_copy_async==2)   // verify: a read of write-combined memory, so every 8th copy
            for(size_t i=0;i<copies.size();i+=8) {
                ++impl_->ring_copy_checked;
                if(std::memcmp(copies[i].destination,copies[i].data,size_t(copies[i].bytes))!=0 && ++impl_->ring_copy_differ<=8u)
                    std::fprintf(stderr,"native ring copy async: MISMATCH pass copy %zu of %zu at ring+%llx (%llu bytes)\n",i,copies.size(),
                                 (unsigned long long)(copies[i].destination-impl_->ring.mapped),(unsigned long long)copies[i].bytes);
            }
        if(impl_->ring_copy_passes==1 || (impl_->ring_copy_passes&1023u)==0)
            std::fprintf(stderr,"native ring copy async: mode=%u passes=%llu copies=%llu (%.1f a pass, %.2f MB a pass) batches=%llu helped=%.1f%% "
                                "join=%.3f ms a pass | verify checked=%llu differ=%llu\n",impl_->ring_copy_async,
                         (unsigned long long)impl_->ring_copy_passes,(unsigned long long)impl_->ring_copy_copies,
                         double(impl_->ring_copy_copies)/double(impl_->ring_copy_passes),
                         double(impl_->ring_copy_bytes)/1048576.0/double(impl_->ring_copy_passes),(unsigned long long)impl_->ring_copy_batches,
                         impl_->ring_copy_copies?100.0*double(impl_->ring_copy_helped.load(std::memory_order_relaxed))/double(impl_->ring_copy_copies):0.0,
                         double(impl_->ring_copy_join_ns)/1e6/double(impl_->ring_copy_passes),(unsigned long long)impl_->ring_copy_checked,
                         (unsigned long long)impl_->ring_copy_differ);
    }
    if(prec) {
        ++prec->considered;
        // Today's loop only: GPU-profiled passes (queries inside the render pass), the compact-entry compare (lean_records 2), the arena
        // overlap's open helper job, and a pass whose render pass opens with the MSAA snapshot draws (recorded inline into it).
        const bool msaa_init=packet.samples>1 && !continue_attachments && !packet.initial_clear;
        if(packets.size()<kParallelRecordMinDraws) ++prec->declined_small;
        else if(msaa_init) ++prec->declined_msaa;
        else if(impl_->gpu_profile.every!=0 || lean_records==2 || overlap_arena || !impl_->pass_helpers || !impl_->experiment) ++prec->declined_state;
        else {
            // Chunk k starts at the first draw from k*n/N on (within kParallelRecordMinChunk) that binds its own set, pushes nothing and binds its
            // indices from the arena (a ring draw's binding class does not carry its index width).
            // native_index_heap: most lean draws bind their indices from the ring buffer then. A lean draw's ring indices are always 32-bit and a
            // chunk's first draw binds its index buffer itself, so such a draw may start a chunk too (the rule kept mode 2's compare exact).
            const bool ring_starts=impl_->index_heap_generation!=0;
            const auto starts_chunk=[&](size_t j) {
                if(lean_records==1 && (entry_of[j]&kLeanEntry))return ring_starts || !leans[entry_of[j]&~kLeanEntry].ib_in_ring;
                const auto* e=full_entry(j);
                return e && !e->skipped && (!e->ib_in_ring || (ring_starts && e->lean)) &&
                       (e->lean || packets[j].abi==DrawPacket::Abi::scene_translated_v1);
            };
            // Two chunks per recording thread: the helpers take chunks while this thread does the setup below, and at the join this thread
            // records what is left, so the split follows whoever has CPU on the co-run Deck.
            const size_t n=std::min<size_t>(2*(impl_->pass_helpers->size()+1),packets.size()/kParallelRecordMinChunk);
            auto& results=prec->results;
            results.resize(std::max<size_t>(n,1));
            size_t chunks=1;
            results[0].begin=0;
            for(size_t k=1;k<n;++k) {
                size_t j=std::max(k*packets.size()/n,results[chunks-1].begin+kParallelRecordMinChunk);
                const size_t limit=std::min(packets.size(),j+kParallelRecordMinChunk);
                while(j<limit && !starts_chunk(j))++j;
                if(j<limit && packets.size()-j>=kParallelRecordMinChunk/2)results[chunks++].begin=j;
            }
            if(chunks<2) ++prec->declined_boundary;
            else {
                results.resize(chunks);
                for(size_t k=0;k<chunks;++k) {
                    auto& r=results[k];
                    r.end=k+1<chunks?results[k+1].begin:packets.size();
                    r.draws=r.compact=0;r.inherit=r.error=false;r.inherit_at=0;r.ns=0;
                }
                std::unique_ptr<ParallelRecord::Set> set;
                try {set=prec->take(chunks);} catch(...) {set=nullptr;}
                auto* fb=checked<VulkanFramebuffer>(framebuffer);
                if(!set || !fb) ++prec->declined_setup;
                else {
                    prec_buffers.clear();
                    for(size_t k=0;k<chunks;++k)prec_buffers.push_back(set->chunks[k].buffer);
                    const VkRenderPass render_pass=fb->renderPass;const VkFramebuffer fb_vk=fb->vk;
                    const bool canon=prec->mode==2;
                    ParallelRecord::Set* chunk_set=set.get();
                    prec_owner=prec->owner(std::move(set));
                    ChunkView view;
                    view.packets=packets;view.lean_records=lean_records;view.entry_of=entry_of.data();view.leans=leans.data();
                    view.draws=draws.data();view.draws_size=draws.size();
                    view.ring_vk=impl_->ring.buffer?checked<VulkanBuffer>(impl_->ring.buffer)->vk:VK_NULL_HANDLE;
                    view.arena_vk=arena.vulkan->vk;
                    std::vector<ParallelRecord::Result>* results_at=&prec->results;
                    // native_record_defer_join: a pass in the batch's shared recording whose render pass can be recorded at the flush. The
                    // chunks get results of their own (prec->results is the next pass's) and a copy of the packet list (its owner is the
                    // caller's); the entries' storage is taken over at the pass's end.
                    if(impl_->record_defer_join && prec->mode==1 && shared_recording) {
                        defer_state=std::make_shared<Impl::DeferredRecord>();
                        defer_state->results.swap(prec->results);
                        std::shared_ptr<DeferInputs> inputs=std::static_pointer_cast<DeferInputs>(std::move(impl_->defer_spare_inputs));
                        if(!inputs)inputs=std::make_shared<DeferInputs>();
                        inputs->packets.resize(packets.size());
                        for(size_t i=0;i<packets.size();++i)inputs->packets[i]=&packets[i];
                        view.packets=PacketRefs(std::span<const DrawPacket* const>(inputs->packets.data(),inputs->packets.size()));
                        defer_state->inputs=std::move(inputs);
                        defer_state->render_pass=render_pass;defer_state->framebuffer=fb_vk;defer_state->width=fb->width;defer_state->height=fb->height;
                        defer_state->chunks=prec_buffers;
                        defer_state->draws_data=draws.data();
                        results_at=&defer_state->results;
                    }
                    // Each chunk: its pool reset (the set came back from its fence), begun as a render pass continuation of this pass's render
                    // pass and framebuffer, the loop's body over its range, ended. The body throws nothing; a failed call marks the chunk.
                    // Everything it reads is captured by value (native_record_defer_join: it may run after this function returns).
                    impl_->pass_helpers->start(chunks,1,[prec,results_at,record_chunk,view,chunk_set,render_pass,fb_vk,canon](size_t begin,size_t end) {
                        for(size_t k=begin;k<end;++k) {
                            auto& r=(*results_at)[k];
                            const auto started=std::chrono::steady_clock::now();
                            const auto& chunk=chunk_set->chunks[k];
                            if(vkResetCommandPool(prec->device(),chunk.pool,0)!=VK_SUCCESS) {r.error=true;continue;}
                            VkCommandBufferInheritanceInfo inheritance{VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO};
                            inheritance.renderPass=render_pass;inheritance.subpass=0;inheritance.framebuffer=fb_vk;
                            VkCommandBufferBeginInfo begin_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
                            begin_info.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT|VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;
                            begin_info.pInheritanceInfo=&inheritance;
                            if(vkBeginCommandBuffer(chunk.buffer,&begin_info)!=VK_SUCCESS) {r.error=true;continue;}
                            if(canon)r.canon.reset();
                            RecordSink sink{chunk.buffer,canon?&r.canon:nullptr};
                            try {record_chunk(view,r,sink);} catch(...) {r.error=true;}
                            if(vkEndCommandBuffer(chunk.buffer)!=VK_SUCCESS)r.error=true;
                            r.ns=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-started).count());
                        }
                    });
                    prec_join.helpers=impl_->pass_helpers.get();
                    prec_active=true;
                }
            }
        }
    }
    impl_->execution.prepare(packets,std::move(attachment_reads),std::move(attachment_writes),continue_attachments,
                             std::move(attachment_copies),&skipped_draws);
    lap.mark(perf.t_setup);
    // Persistent attachment states become reusable only after fence completion.
    // Any abandoned/failed recording terminalizes the session before reuse.
    if(!shared_recording) {   // the shared recording was begun by its first step
    check(vkResetCommandBuffer(c->vk,0),ErrorCode::recording,"reset command buffer");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(c->vk,&begin),ErrorCode::recording,"begin command buffer");
    }
    if(link_postfx && impl_->selected_postfx_source)
        commands->barriers(RenderBarrierStage::GRAPHICS,
            RenderTextureBarrier(impl_->selected_postfx_source->texture.get(),RenderTextureLayout::SHADER_READ));
    // native_texture_upload_batch: the pass's new images go to COPY_DEST in one barrier, each image's
    // levels and faces are one vkCmdCopyBufferToImage with a region apiece (the regions Plume's copyTextureRegion makes, one call each), and
    // they go to SHADER_READ in one barrier. The same copies to the same images before the same draws; only the barrier and call grouping
    // differ. A burst present paid two barriers and a call per level for each image here.
    if(upload_helper) {
        // native_texture_upload_helper: every image this pass created was handed to the helper at its bind (staging copy, barriers, copy). The
        // loop keeps only the 1x1 stand-in's one-time transition, under the inline loop's conditions; then the helper's ended buffer is taken
        // and submitted on its own (before this pass's commands, whatever way they are submitted), and the images' Plume state is set to what
        // its last barrier left.
        for(size_t i=0;i<packets.size() && !impl_->dummy_transitioned;++i) {
            const auto* entry=full_entry(i);
            if(!entry)continue;
            const auto& packet=packets[i]; const auto& draw=*entry;
            if(draw.skipped || packet.abi==DrawPacket::Abi::authored_color_v1 || draw.texture_upload.empty()) continue;
            if(draw.needs_dummy) {
                commands->barriers(RenderBarrierStage::GRAPHICS,RenderTextureBarrier(impl_->DummyTexture(device.get()),RenderTextureLayout::SHADER_READ));
                impl_->dummy_transitioned=true;
            }
        }
        upload_helper->finish(impl_->buffers.bytes,impl_->buffers.entries.size());   // submitted now, ahead of everything of this pass
        upload_guard.helper=nullptr;
        for(auto* image:helper_images) {image->textureLayout=RenderTextureLayout::SHADER_READ;image->barrierStages=RenderBarrierStage::GRAPHICS;}
        impl_->commit_preuploads(preupload_pass);   // native_texture_preupload: submitted with the pass's own new images
    } else
    if(impl_->texture_upload_batch) {
        auto& targets=impl_->upload_batch_targets;targets.clear();
        auto& barriers=impl_->upload_batch_barriers;barriers.clear();
        for(size_t i=0;i<packets.size();++i) {
            const auto* entry=full_entry(i);
            if(!entry)continue;
            const auto& packet=packets[i]; const auto& draw=*entry;
            if(draw.skipped || packet.abi==DrawPacket::Abi::authored_color_v1 || draw.texture_upload.empty()) continue;
            for(size_t index=0;index<packet.textures.size() && index<draw.texture_upload.size();++index) {
                if(!draw.texture_upload[index] || !draw.bound_texture[index]) continue;
                targets.push_back({draw.bound_texture[index],&packet.textures[index],draw.texture_upload[index].get()});
                barriers.push_back(RenderTextureBarrier(draw.bound_texture[index],RenderTextureLayout::COPY_DEST));
            }
            if(draw.needs_dummy && !impl_->dummy_transitioned) {
                commands->barriers(RenderBarrierStage::GRAPHICS,RenderTextureBarrier(impl_->DummyTexture(device.get()),RenderTextureLayout::SHADER_READ));
                impl_->dummy_transitioned=true;
            }
        }
        if(!targets.empty()) {
            commands->barriers(RenderBarrierStage::COPY,barriers.data(),uint32_t(barriers.size()));
            auto& regions=impl_->upload_batch_regions;
            for(const auto& up:targets) {
                const auto& t=*up.texture;
                auto* image=dynamic_cast<VulkanTexture*>(up.target);
                auto* source=dynamic_cast<VulkanBuffer*>(up.buffer);
                if(!image || !source)throw Error(ErrorCode::recording,"Texture upload target/buffer");
                const bool compressed=t.format==TexturePacket::Format::bc1_rgba || t.format==TexturePacket::Format::bc3_rgba || t.format==TexturePacket::Format::bc5_unorm;
                const uint32_t block=RenderFormatBlockWidth(image->desc.format);
                regions.clear();
                for(uint32_t level=0;level<=t.mips.size();++level) {
                    const uint32_t level_width=level?t.mips[level-1].width:t.width;
                    const uint32_t level_height=level?t.mips[level-1].height:t.height;
                    const uint32_t level_row=level?t.mips[level-1].row_bytes:t.row_bytes;
                    const uint64_t level_offset=level?t.mips[level-1].offset:0;
                    const uint64_t face_bytes=uint64_t(level_row)*(compressed?(level_height+3)/4:level_height);
                    const uint32_t row_width=compressed?(level_width+3)&~3u:level_width;
                    for(uint32_t face=0;face<t.array_layers();++face) {
                        VkBufferImageCopy region{};
                        region.bufferOffset=level_offset+face*face_bytes;
                        region.bufferRowLength=((row_width+block-1)/block)*block;
                        region.bufferImageHeight=((level_height+block-1)/block)*block;
                        region.imageSubresource.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT;   // sampled colour images only (created with NONE or CUBE)
                        region.imageSubresource.baseArrayLayer=face;
                        region.imageSubresource.layerCount=1;
                        region.imageSubresource.mipLevel=level;
                        region.imageExtent={level_width,level_height,1};
                        regions.push_back(region);
                    }
                }
                vkCmdCopyBufferToImage(c->vk,source->vk,image->vk,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,uint32_t(regions.size()),regions.data());
            }
            for(auto& barrier:barriers)barrier.layout=RenderTextureLayout::SHADER_READ;
            commands->barriers(RenderBarrierStage::GRAPHICS,barriers.data(),uint32_t(barriers.size()));
        }
    } else
    for(size_t i=0;i<packets.size();++i) {
        const auto* entry=full_entry(i);
        if(!entry)continue;   // a compact lean draw uploads nothing
        const auto& packet=packets[i]; const auto& draw=*entry;
        if(draw.skipped || packet.abi==DrawPacket::Abi::authored_color_v1 || draw.texture_upload.empty()) continue;
        for(size_t index=0;index<packet.textures.size() && index<draw.texture_upload.size();++index) {
        // A draw that created the image (resident or its own) holds the staging buffer; one that reused an image holds none.
        if(!draw.texture_upload[index] || !draw.bound_texture[index]) continue;
        RenderTexture* const upload_target=draw.bound_texture[index];
        const auto& t=packet.textures[index];
        commands->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(upload_target,RenderTextureLayout::COPY_DEST));
        const bool compressed=t.format==TexturePacket::Format::bc1_rgba || t.format==TexturePacket::Format::bc3_rgba || t.format==TexturePacket::Format::bc5_unorm;
        for(uint32_t level=0;level<=t.mips.size();++level) {
            const uint32_t level_width=level?t.mips[level-1].width:t.width;
            const uint32_t level_height=level?t.mips[level-1].height:t.height;
            const uint32_t level_row=level?t.mips[level-1].row_bytes:t.row_bytes;
            const uint64_t level_offset=level?t.mips[level-1].offset:0;
            const uint64_t face_bytes=uint64_t(level_row)*(compressed?(level_height+3)/4:level_height);
            for(uint32_t face=0;face<t.array_layers();++face)
            commands->copyTextureRegion(RenderTextureCopyLocation::Subresource(upload_target,level,face),
                RenderTextureCopyLocation::PlacedFootprint(draw.texture_upload[index].get(),
                    t.format==TexturePacket::Format::rgba8?format:t.format==TexturePacket::Format::bc1_rgba?RenderFormat::BC1_UNORM:
                    t.format==TexturePacket::Format::bc3_rgba?RenderFormat::BC3_UNORM:
                    t.format==TexturePacket::Format::bc5_unorm?RenderFormat::BC5_UNORM:RenderFormat::R32_FLOAT,
                    level_width,level_height,1,compressed?(level_width+3)&~3u:level_width,level_offset+face*face_bytes));
        }
        commands->barriers(RenderBarrierStage::GRAPHICS,RenderTextureBarrier(upload_target,RenderTextureLayout::SHADER_READ));
        }
        // The 1x1 stand-in a draw bound: one transition for the session, recorded here because this is inside the command buffer's recording.
        if(draw.needs_dummy && !impl_->dummy_transitioned) {
            commands->barriers(RenderBarrierStage::GRAPHICS,RenderTextureBarrier(impl_->DummyTexture(device.get()),RenderTextureLayout::SHADER_READ));
            impl_->dummy_transitioned=true;
        }
    }
    lap.mark(perf.t_copy_cmds);
    if(packet.samples==1 && !continue_attachments && !impl_->selected_postfx_load_source && !packet.initial_clear) {
        auto copy_initial=[&](RenderTexture* destination,RenderBuffer* source,VkImageAspectFlags aspect) {
            commands->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(destination,RenderTextureLayout::COPY_DEST));
            VkBufferImageCopy region{};
            region.imageSubresource.aspectMask=aspect; region.imageSubresource.layerCount=1;
            region.imageExtent={width,height,1};
            vkCmdCopyBufferToImage(c->vk,static_cast<VulkanBuffer*>(source)->vk,
                static_cast<VulkanTexture*>(destination)->vk,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&region);
        };
        copy_initial(color.get(),color_upload.get(),VK_IMAGE_ASPECT_COLOR_BIT);
        copy_initial(depth.get(),depth_upload.get(),VK_IMAGE_ASPECT_DEPTH_BIT);
    }
    if(impl_->selected_postfx_load_source) {
        commands->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(color.get(),RenderTextureLayout::COPY_DEST));
        for(size_t i=0;i<impl_->selected_postfx_copies.size();++i) {
            const auto& copy=impl_->selected_postfx_copies[i];auto* source=copy.source->texture.get();
            if(i) {
                // Both copies may write overlapping regions of the same image.
                // Command order or an unchanged COPY_DEST layout is insufficient.
                const VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER,nullptr,
                    VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_TRANSFER_WRITE_BIT};
                vkCmdPipelineBarrier(c->vk,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                    0,1,&barrier,0,nullptr,0,nullptr);
            }
            if(!source) throw Error(ErrorCode::invalid_input,"Postfx copy source is not resident");
            commands->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(source,RenderTextureLayout::COPY_SOURCE));
            const auto& rect=copy.region.source_rect;
            const RenderBox box{int32_t(rect[0]),int32_t(rect[1]),int32_t(rect[2]),int32_t(rect[3])};
            commands->copyTextureRegion(RenderTextureCopyLocation::Subresource(color.get()),RenderTextureCopyLocation::Subresource(source),
                copy.region.destination[0],copy.region.destination[1],0,&box);
            commands->barriers(RenderBarrierStage::GRAPHICS,RenderTextureBarrier(source,RenderTextureLayout::SHADER_READ));
        }
        commands->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(depth.get(),RenderTextureLayout::COPY_DEST));
        const VkClearDepthStencilValue depth_value{1.f,0};
        const VkImageSubresourceRange depth_range{VK_IMAGE_ASPECT_DEPTH_BIT|VK_IMAGE_ASPECT_STENCIL_BIT,0,1,0,1};
        vkCmdClearDepthStencilImage(c->vk,checked<VulkanTexture>(depth)->vk,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,&depth_value,1,&depth_range);
    }
    if(packet.initial_clear) {
        commands->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(color.get(),RenderTextureLayout::COPY_DEST));
        commands->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(depth.get(),RenderTextureLayout::COPY_DEST));
        VkClearColorValue color_value{};
        for(unsigned channel=0;channel<4;++channel) color_value.float32[channel]=packet.initial_clear->color[channel]/255.f;
        VkClearDepthStencilValue depth_value{packet.initial_clear->depth,packet.initial_clear->stencil};
        VkImageSubresourceRange color_range{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        VkImageSubresourceRange depth_range{VK_IMAGE_ASPECT_DEPTH_BIT|VK_IMAGE_ASPECT_STENCIL_BIT,0,1,0,1};
        vkCmdClearColorImage(c->vk,target->vk,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,&color_value,1,&color_range);
        vkCmdClearDepthStencilImage(c->vk,checked<VulkanTexture>(depth)->vk,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,&depth_value,1,&depth_range);
    }
    commands->barriers(RenderBarrierStage::GRAPHICS,RenderTextureBarrier(color.get(),RenderTextureLayout::COLOR_WRITE));
    commands->barriers(RenderBarrierStage::GRAPHICS,RenderTextureBarrier(depth.get(),RenderTextureLayout::DEPTH_WRITE));
    auto& gpu_profile=impl_->gpu_profile;
    // A composed scene's packets all carry frame_id 1, so scenes are counted here: a shadow pass after a non-shadow one starts the next.
    if(pass_is_shadow && !impl_->current_is_shadow) ++gpu_profile.scene;
    const bool profiled=gpu_profile.every!=0 && gpu_profile.scene%gpu_profile.every==0 && packets.size()<=gpu_profile.capacity;
    if(profiled && !gpu_profile.timestamps) {
        gpu_profile.device=d->vk;
        gpu_profile.period_ns=d->physicalDeviceProperties.limits.timestampPeriod;
        VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        info.queryType=VK_QUERY_TYPE_TIMESTAMP; info.queryCount=gpu_profile.capacity+1;
        check(vkCreateQueryPool(d->vk,&info,nullptr,&gpu_profile.timestamps),ErrorCode::creation,"GPU draw profile timestamps");
        info.queryType=VK_QUERY_TYPE_OCCLUSION; info.queryCount=gpu_profile.capacity;
        check(vkCreateQueryPool(d->vk,&info,nullptr,&gpu_profile.samples),ErrorCode::creation,"GPU draw profile samples");
    }
    if(profiled) {
        vkCmdResetQueryPool(c->vk,gpu_profile.timestamps,0,uint32_t(packets.size())+1);
        vkCmdResetQueryPool(c->vk,gpu_profile.samples,0,uint32_t(packets.size()));
    }
    commands->setFramebuffer(framebuffer.get());
    if(msaa && !continue_attachments && !packet.initial_clear) msaa->initialize(commands.get());
    if(profiled) {
        c->checkActiveRenderPass();
        vkCmdWriteTimestamp(c->vk,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,gpu_profile.timestamps,0);
    }
    // native_parallel_record: mode 1 takes the chunks (this thread records those no helper started) and, when every chunk bound all it read,
    // checks the ledger in draw order as the loop does, opens the render pass for secondary buffers (as Plume's checkActiveRenderPass opens it,
    // but with secondary contents) and executes the chunks in order; otherwise the loop below records the pass inline as today. Mode 2: the
    // loop records as today with its canonical form taken, and the chunks (recorded, never executed) are compared with it after the loop.
    bool prec_recorded=false;
    RecordCanon* serial_canon=nullptr;
    if(prec_active && prec->mode==2) {serial_canon=&prec->serial;serial_canon->reset();}
    const auto serial_push=[&](const RenderPipelineLayout* layout,const void* data) {   // Plume's setGraphicsPushConstants(0, data), canonical
        const auto* l=static_cast<const VulkanPipelineLayout*>(layout);
        if(!l || l->pushConstantRanges.empty())return;   // Plume would read past the layout here; a chunk refuses such a draw (error)
        const auto& range=l->pushConstantRanges[0];
        serial_canon->push(l->vk,range.stageFlags&VK_SHADER_STAGE_ALL_GRAPHICS,range.offset,range.size,data);
    };
    // native_record_defer_join: the ledger takes the draws in order now, as below; the recording so far goes into the batch, then this pass's
    // render pass (a primary recorded at the batch's flush, Impl::finish_deferred_records), and the rest of the pass is recorded into a fresh
    // primary. The split's guard takes both out of the batch again if the pass leaves by an exception (the session is failed, as when a
    // shared recording is abandoned).
    struct DeferSplitGuard {
        Impl* impl=nullptr;
        std::shared_ptr<Impl::DeferredRecord> state;
        ~DeferSplitGuard() {if(impl)impl->abandon_deferred_split(state);}
    } defer_split_guard;
    if(prec_active && prec->mode==1 && defer_state) {
        for(size_t i=0;i<packets.size();++i) {
            if(lean_records==1 && (entry_of[i]&kLeanEntry)) {
                const auto& d=leans[entry_of[i]&~kLeanEntry];
                impl_->execution.record_draw(d.frame,d.order,d.generation,d.ticket);
                continue;
            }
            const auto& draw=*full_entry(i);
            if(draw.skipped)continue;
            if(draw.lean)impl_->execution.record_draw(draw.frame,draw.order,draw.generation,draw.ticket);
            else impl_->execution.record_draw(packets[i]);
        }
        commands=impl_->split_for_deferred_record(std::move(commands),defer_state);
        c=checked<VulkanCommandList>(commands);
        defer_split_guard.impl=impl_.get();defer_split_guard.state=defer_state;
        prec_recorded=true;
    } else
    if(prec_active && prec->mode==1) {
        const auto wait_begin=std::chrono::steady_clock::now();
        prec_join();
        const uint64_t waited=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-wait_begin).count());
        prec->wait_ns+=waited;prec->wait_max_ns=std::max(prec->wait_max_ns,waited);
        bool inherit=false,error=false;
        uint64_t drawn=0,compact_drawn=0;
        for(const auto& r:prec->results) {inherit|=r.inherit;error|=r.error;drawn+=r.draws;compact_drawn+=r.compact;prec->helper_ns+=r.ns;}
        if(error)++prec->fallback_error;
        else if(inherit) {
            if(++prec->fallback_inherit<=8u)
                for(const auto& r:prec->results)if(r.inherit)
                    std::fprintf(stderr,"native parallel record: packet %zu (draw %llu, chunk from %zu) reads state its chunk did not bind; recorded inline\n",
                                 r.inherit_at,(unsigned long long)packets[r.inherit_at].draw_id,r.begin);
        } else {
            for(size_t i=0;i<packets.size();++i) {
                if(lean_records==1 && (entry_of[i]&kLeanEntry)) {
                    const auto& d=leans[entry_of[i]&~kLeanEntry];
                    impl_->execution.record_draw(d.frame,d.order,d.generation,d.ticket);
                    continue;
                }
                const auto& draw=*full_entry(i);
                if(draw.skipped)continue;
                if(draw.lean)impl_->execution.record_draw(draw.frame,draw.order,draw.generation,draw.ticket);
                else impl_->execution.record_draw(packets[i]);
            }
            impl_->lean_records_drawn+=compact_drawn;
            const auto* fb=checked<VulkanFramebuffer>(framebuffer);
            VkRenderPassBeginInfo begin_info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            begin_info.renderPass=fb->renderPass;begin_info.framebuffer=fb->vk;
            begin_info.renderArea.extent.width=fb->width;begin_info.renderArea.extent.height=fb->height;
            vkCmdBeginRenderPass(c->vk,&begin_info,VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
            c->activeRenderPass=fb->renderPass;   // Plume's endActiveRenderPass below closes it
            vkCmdExecuteCommands(c->vk,uint32_t(prec_buffers.size()),prec_buffers.data());
            prec_recorded=true;
            ++prec->split;prec->split_draws+=drawn;prec->chunks_recorded+=prec_buffers.size();
        }
    }
    bool recorded_any=false;
    std::array<float,6> last_viewport{};
    std::array<int32_t,4> last_scissor{};
    const RenderPipeline* last_pipeline=nullptr;
    const RenderPipelineLayout* last_layout=nullptr;
    int last_index_binding=0;   // 0: none or a draw's own bind, 1: the arena as 16-bit indices, 2: as 32-bit
    const size_t loop_packets=prec_recorded?0:packets.size();   // native_parallel_record: none when the chunks recorded the pass
    for(size_t i=0;i<loop_packets;++i) {
        const auto& packet=packets[i];
        const LeanDraw* compact=lean_records==1 && (entry_of[i]&kLeanEntry)?&leans[entry_of[i]&~kLeanEntry]:nullptr;
        if(compact) {
            // native_lean_records=1: a lean draw from its compact entry alone, with the same state elision as the loop below.
            const auto& d=*compact;
            if(!recorded_any || d.viewport!=last_viewport) {
                const auto& vp=d.viewport;commands->setViewports(RenderViewport(vp[0],vp[1],vp[2],vp[3],vp[4],vp[5]));last_viewport=vp;
                if(serial_canon)serial_canon->viewport(record_viewport(vp));
            }
            if(!recorded_any || d.scissor!=last_scissor) {
                const auto& sc=d.scissor;commands->setScissors(RenderRect(sc[0],sc[1],sc[2],sc[3]));last_scissor=sc;
                if(serial_canon)serial_canon->scissor(record_scissor(sc));
            }
            if(!recorded_any || d.layout!=last_layout) {commands->setGraphicsPipelineLayout(const_cast<RenderPipelineLayout*>(d.layout));last_layout=d.layout;}
            if(!recorded_any || d.pipeline!=last_pipeline) {
                commands->setPipeline(d.pipeline);last_pipeline=d.pipeline;
                if(serial_canon)serial_canon->pipeline(static_cast<const VulkanGraphicsPipeline*>(d.pipeline)->vk);
            }
            recorded_any=true;
            vkCmdBindDescriptorSets(c->vk,VK_PIPELINE_BIND_POINT_GRAPHICS,d.vk_layout,0,1,&d.set,uint32_t(d.dynamic_offsets.size()),d.dynamic_offsets.data());
            if(serial_canon)serial_canon->set(d.vk_layout,d.set,uint32_t(d.dynamic_offsets.size()),d.dynamic_offsets.data());
            const bool by_first_index=d.ib_offset%4==0 && d.ib_offset/4<=UINT32_MAX;
            RenderBuffer* index_buffer=d.ib_in_ring?impl_->ring.buffer.get():arena.buffer.get();
            const uint64_t index_capacity=d.ib_in_ring?impl_->ring_buffer_size():arena.capacity;
            const int bound_index=by_first_index?(d.ib_in_ring?3:2):0;
            if(!by_first_index || bound_index!=last_index_binding) {
                RenderIndexBufferView iv(RenderBufferReference(index_buffer,by_first_index?0:d.ib_offset),
                                         by_first_index?uint32_t(std::min<uint64_t>(index_capacity,UINT32_MAX)):uint32_t(d.index_count*4),RenderFormat::R32_UINT);
                commands->setIndexBuffer(&iv);last_index_binding=bound_index;
                if(serial_canon)serial_canon->index(static_cast<VulkanBuffer*>(index_buffer)->vk,by_first_index?0:d.ib_offset,VK_INDEX_TYPE_UINT32);
            }
            if(profiled) {c->checkActiveRenderPass(); vkCmdBeginQuery(c->vk,gpu_profile.samples,uint32_t(i),0);}
            commands->drawIndexedInstanced(corun_zero_draws_setting()?0u:d.index_count,1,by_first_index?uint32_t(d.ib_offset/4):0u,0,0);
            if(serial_canon)serial_canon->draw(d.index_count,by_first_index?uint32_t(d.ib_offset/4):0u,record_reads(d.layout,false));
            if(profiled) {
                vkCmdEndQuery(c->vk,gpu_profile.samples,uint32_t(i));
                vkCmdWriteTimestamp(c->vk,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,gpu_profile.timestamps,uint32_t(i)+1);
            }
            impl_->execution.record_draw(d.frame,d.order,d.generation,d.ticket);
            ++impl_->lean_records_drawn;
            continue;
        }
        const auto& draw=*full_entry(i);
        if(lean_records==2 && (entry_of[i]&kLeanEntry)) {
            // native_lean_records=2: the compact entry against the full one this loop records.
            const auto& d=leans[entry_of[i]&~kLeanEntry];
            ++impl_->lean_records_checked;
            const bool same=draw.lean && !draw.skipped && !draw.index16 && d.layout==draw.bundle->layout.get() && d.pipeline==draw.bundle->pipeline.get() &&
                d.vk_layout==checked<VulkanPipelineLayout>(draw.bundle->layout)->vk && d.set==draw.translated_set &&
                d.dynamic_offsets==draw.dynamic_offsets && d.ib_offset==draw.ib_offset && d.ib_in_ring==draw.ib_in_ring &&
                d.index_count==draw.index_count && d.viewport==draw.viewport && d.scissor==draw.scissor && d.frame==draw.frame &&
                d.order==draw.order && d.generation==draw.generation && d.ticket==draw.ticket && draw.index_count==packet.indices_size();
            if(!same && ++impl_->lean_records_differ<=8u)
                std::fprintf(stderr,"native lean records: packet %zu (draw %llu) compact entry differs from its full entry\n",i,(unsigned long long)packet.draw_id);
        }
        if(draw.skipped) {
            // A skipped draw still owns its slots, so the readback below finds every query written: an empty query and a zero-width interval.
            if(profiled) {
                vkCmdBeginQuery(c->vk,gpu_profile.samples,uint32_t(i),0);
                vkCmdEndQuery(c->vk,gpu_profile.samples,uint32_t(i));
                vkCmdWriteTimestamp(c->vk,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,gpu_profile.timestamps,uint32_t(i)+1);
            }
            continue;
        }
        // State a draw shares with the one before is not set again: Plume issues every call as given, and on a heavy frame's ~2,000
        // draws the repeated viewport, scissor, pipeline and index-buffer binds were a large part of the record phase on the
        // Deck. Plume's pipelines all take viewport and scissor as dynamic state, so a pipeline change keeps them.
        const bool lean=draw.lean;
        const auto& vp=lean?draw.viewport:packet.viewport;
        if(!recorded_any || vp!=last_viewport) {
            commands->setViewports(RenderViewport(vp[0],vp[1],vp[2],vp[3],vp[4],vp[5]));last_viewport=vp;
            if(serial_canon)serial_canon->viewport(record_viewport(vp));
        }
        const auto& sc=lean?draw.scissor:packet.scissor;
        if(!recorded_any || sc!=last_scissor) {
            commands->setScissors(RenderRect(sc[0],sc[1],sc[2],sc[3]));last_scissor=sc;
            if(serial_canon)serial_canon->scissor(record_scissor(sc));
        }
        if(!recorded_any || draw.bundle->layout.get()!=last_layout) {commands->setGraphicsPipelineLayout(draw.bundle->layout.get());last_layout=draw.bundle->layout.get();}
        if(!recorded_any || draw.bundle->pipeline.get()!=last_pipeline) {
            commands->setPipeline(draw.bundle->pipeline.get());last_pipeline=draw.bundle->pipeline.get();
            if(serial_canon)serial_canon->pipeline(static_cast<const VulkanGraphicsPipeline*>(draw.bundle->pipeline.get())->vk);
        }
        recorded_any=true;
        if(lean || (packet.abi!=DrawPacket::Abi::authored_color_v1 && packet.abi!=DrawPacket::Abi::scene_color_v1 &&
           packet.abi!=DrawPacket::Abi::scene_depth_v1)) {
            if(draw.translated_set)   // native_translated_set_cache: the cached set, its blocks at this draw's offsets
                vkCmdBindDescriptorSets(c->vk,VK_PIPELINE_BIND_POINT_GRAPHICS,checked<VulkanPipelineLayout>(draw.bundle->layout)->vk,0,1,
                                        &draw.translated_set,uint32_t(draw.dynamic_offsets.size()),draw.dynamic_offsets.data());
            else commands->setGraphicsDescriptorSet(draw.descriptors.get(),0);
            if(serial_canon) {
                const VkPipelineLayout layout=static_cast<const VulkanPipelineLayout*>(last_layout)->vk;
                if(draw.translated_set)serial_canon->set(layout,draw.translated_set,uint32_t(draw.dynamic_offsets.size()),draw.dynamic_offsets.data());
                else serial_canon->set(layout,static_cast<const VulkanDescriptorSet*>(draw.descriptors.get())->vk,0,nullptr);
            }
        }
        // A translated pair pushes nothing (its layout has no push range): it skips the family tests, a run of shader-hash compares on the
        // cold packet for each of a heavy frame's ~2,000 draws.
        if(lean || packet.abi==DrawPacket::Abi::scene_translated_v1) {
        } else if(ground_material_spec(packet) || is_shadow_layered_packet(packet) || native_raster_material_packet(packet) || packet.abi==DrawPacket::Abi::scene_color_v1) {
            commands->setGraphicsPushConstants(0,draw.sampled_pixel_constants.data());
            if(serial_canon)serial_push(last_layout,draw.sampled_pixel_constants.data());
        } else if(packet.abi==DrawPacket::Abi::scene_material_v1) {
            commands->setGraphicsPushConstants(0,&draw.material_push);
            if(serial_canon)serial_push(last_layout,&draw.material_push);
        } else if(packet.abi==DrawPacket::Abi::scene_depth_textured_v2 || packet.abi==DrawPacket::Abi::scene_atmosphere_v1) {
            commands->setGraphicsPushConstants(0,&draw.depth_alpha_reference);
            if(serial_canon)serial_push(last_layout,&draw.depth_alpha_reference);
        } else if(packet.abi==DrawPacket::Abi::scene_fog_v1 || is_world_textured_packet(packet) || (packet.abi==DrawPacket::Abi::postfx_downsample_v1 && !packet.pixel_constants.empty())) {
            commands->setGraphicsPushConstants(0,draw.sampled_pixel_constants.data());
            if(serial_canon)serial_push(last_layout,draw.sampled_pixel_constants.data());
        } else if(packet.abi!=DrawPacket::Abi::authored_color_v1 && packet.abi!=DrawPacket::Abi::scene_textured_v1 &&
           packet.abi!=DrawPacket::Abi::scene_color_v1 && packet.abi!=DrawPacket::Abi::scene_depth_v1 &&
           packet.abi!=DrawPacket::Abi::scene_depth_textured_v1 && packet.abi!=DrawPacket::Abi::postfx_downsample_v1 &&
           // A translated pair pushes nothing: its constants are the guest
           // uniform blocks, and its pipeline layout has no push range at all.
           packet.abi!=DrawPacket::Abi::scene_translated_v1) {
            commands->setGraphicsPushConstants(0,&draw.push);
            if(serial_canon)serial_push(last_layout,&draw.push);
        }
        const uint32_t index_count=lean?draw.index_count:uint32_t(packet.indices_size());
        // The indices are bound once per index width at the arena's start and each draw starts at its own first index, when its offset is
        // a whole number of indices (the arena aligns its spans; a draw that is not falls back to its own bind).
        const uint32_t index_size=draw.index16?2u:4u;
        const bool by_first_index=draw.ib_offset%index_size==0 && draw.ib_offset/index_size<=UINT32_MAX;
        RenderBuffer* index_buffer=draw.ib_in_ring?impl_->ring.buffer.get():arena.buffer.get();
        const uint64_t index_capacity=draw.ib_in_ring?impl_->ring_buffer_size():arena.capacity;
        RenderIndexBufferView iv(RenderBufferReference(index_buffer,by_first_index?0:draw.ib_offset),
                                 by_first_index?uint32_t(std::min<uint64_t>(index_capacity,UINT32_MAX)):uint32_t(index_count*index_size),
                                 draw.index16?RenderFormat::R16_UINT:RenderFormat::R32_UINT);
        // A translated packet has no vertex input: the program fetches from guest
        // memory. Its `vertices` bytes are that memory, uploaded but not bound as
        // a vertex buffer.
        if(!lean && packet.abi!=DrawPacket::Abi::scene_translated_v1) {
            RenderVertexBufferView vv(RenderBufferReference(arena.buffer.get(),draw.vb_offset),packet.vertices.size());
            commands->setVertexBuffers(0,&vv,1,&draw.slot);
            if(serial_canon)serial_canon->vertex(static_cast<VulkanBuffer*>(arena.buffer.get())->vk,draw.vb_offset);
        }
        const int bound_index=by_first_index?(draw.ib_in_ring?3:draw.index16?1:2):0;
        if(!by_first_index || bound_index!=last_index_binding) {
            commands->setIndexBuffer(&iv);last_index_binding=bound_index;
            if(serial_canon)serial_canon->index(static_cast<VulkanBuffer*>(index_buffer)->vk,iv.buffer.offset,record_index_type(iv.format));
        }
        if(profiled) {c->checkActiveRenderPass(); vkCmdBeginQuery(c->vk,gpu_profile.samples,uint32_t(i),0);}
        commands->drawIndexedInstanced(corun_zero_draws_setting()?0u:index_count,1,by_first_index?uint32_t(draw.ib_offset/index_size):0u,0,0);
        if(serial_canon)serial_canon->draw(index_count,by_first_index?uint32_t(draw.ib_offset/index_size):0u,
                                           record_reads(draw.bundle->layout.get(),!lean && packet.abi!=DrawPacket::Abi::scene_translated_v1));
        if(profiled) {
            vkCmdEndQuery(c->vk,gpu_profile.samples,uint32_t(i));
            vkCmdWriteTimestamp(c->vk,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,gpu_profile.timestamps,uint32_t(i)+1);
        }
        if(lean)impl_->execution.record_draw(draw.frame,draw.order,draw.generation,draw.ticket);
        else impl_->execution.record_draw(packet);
    }
    c->endActiveRenderPass();
    if(prec_active && prec->mode==2) {
        // Each chunk's draws against today's loop's same draws: what is bound at every draw (record_canon_differs). A chunk that read state it
        // did not bind, or failed, would have sent mode 1 inline; it is counted and not compared.
        prec_join();
        size_t at=0;
        bool compared=false,inherit=false,error=false;
        for(const auto& r:prec->results)error|=r.error;   // a failed chunk stopped early: its later draws' places are unknown, nothing is compared
        if(!error)for(const auto& r:prec->results) {
            prec->helper_ns+=r.ns;
            if(r.inherit || r.error) {   // counted once a pass, as mode 1 counts the passes it records inline
                ++prec->verify_skipped;
                inherit|=r.inherit;error|=r.error;
                at+=r.draws;continue;
            }
            compared=true;
            for(size_t k=0;k<r.canon.draws.size();++k,++at) {
                ++prec->verify_draws;
                const char* field=at<serial_canon->draws.size()?record_canon_differs(serial_canon->draws[at],r.canon.draws[k]):"count";
                if(field && ++prec->verify_differ<=8u)
                    std::fprintf(stderr,"native parallel record: MISMATCH pass=%llu chunk from packet %zu draw %zu of the pass field=%s\n",
                                 (unsigned long long)impl_->pass_serial,r.begin,at,field);
            }
        }
        if(!error && at!=serial_canon->draws.size() && ++prec->verify_differ<=8u)
            std::fprintf(stderr,"native parallel record: MISMATCH pass=%llu the chunks drew %zu, the loop %zu\n",(unsigned long long)impl_->pass_serial,
                         at,serial_canon->draws.size());
        if(compared)++prec->verify_passes;
        prec->chunks_recorded+=prec->results.size();   // recorded on the helpers (never executed in mode 2; split= counts executed passes only)
        if(error)++prec->fallback_error;
        else if(inherit)++prec->fallback_inherit;
    }
    if(prec_active && (prec->split+prec->verify_passes+prec->fallback_inherit+prec->fallback_error)%1024u==1u)
        std::fprintf(stderr,"native parallel record: mode=%u considered=%llu split(executed)=%llu draws=%llu chunks(recorded)=%llu sets=%llu | declined small=%llu msaa=%llu "
                     "state=%llu boundary=%llu setup=%llu | inline inherit=%llu error=%llu | helper_ms=%.1f (us a draw %.2f) wait_ms=%.1f (max %.2f) | "
                     "verify passes=%llu draws=%llu differ=%llu skipped=%llu\n",
                     prec->mode,(unsigned long long)prec->considered,(unsigned long long)prec->split,(unsigned long long)prec->split_draws,
                     (unsigned long long)prec->chunks_recorded,(unsigned long long)prec->sets,(unsigned long long)prec->declined_small,
                     (unsigned long long)prec->declined_msaa,(unsigned long long)prec->declined_state,(unsigned long long)prec->declined_boundary,
                     (unsigned long long)prec->declined_setup,(unsigned long long)prec->fallback_inherit,(unsigned long long)prec->fallback_error,
                     double(prec->helper_ns)/1e6,
                     (prec->split_draws+prec->verify_draws)?double(prec->helper_ns)/1e3/double(prec->split_draws+prec->verify_draws):0.0,
                     double(prec->wait_ns)/1e6,double(prec->wait_max_ns)/1e6,(unsigned long long)prec->verify_passes,
                     (unsigned long long)prec->verify_draws,(unsigned long long)prec->verify_differ,(unsigned long long)prec->verify_skipped);
    lap.mark(perf.t_record);
    if(overlap_arena) {
        overlap_join();
        lap.mark(perf.t_arena_copy);   // what the copies cost this thread beyond the record: the wait for the last chunks
        arena.deferred.clear();
        arena.finish();
        lap.mark(perf.t_buffers);
    }
    if(pass_is_shadow) {
        commands->barriers(RenderBarrierStage::GRAPHICS,RenderTextureBarrier(depth.get(),RenderTextureLayout::SHADER_READ));
        // Preserve legacy MS artifacts while new consumers use a sampled 2D
        // view. Resolve both samples on the GPU, under this submission's fence.
        if(packet.samples>1)msaa->resolve_depth(commands.get(),depth.get(),resolved_depth.get());
        if(want_readback) {
            if(packet.samples!=1) throw Error(ErrorCode::invalid_input,"Shadow depth readback sample count");
            commands->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(depth.get(),RenderTextureLayout::COPY_SOURCE));
            VkBufferImageCopy copy{};
            copy.imageSubresource.aspectMask=VK_IMAGE_ASPECT_DEPTH_BIT;
            copy.imageSubresource.layerCount=1;
            copy.imageExtent={width,height,1};
            vkCmdCopyImageToBuffer(c->vk,checked<VulkanTexture>(depth)->vk,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,rb->vk,1,&copy);
            VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
            vkCmdPipelineBarrier(c->vk,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,0,nullptr);
            commands->barriers(RenderBarrierStage::GRAPHICS,RenderTextureBarrier(depth.get(),RenderTextureLayout::SHADER_READ));
        }
    } else if(resolve_for_postfx) {
        if(!resolved || packet.samples<=1)
            throw Error(ErrorCode::invalid_input,"Postfx handoff requires an MSAA resolve target");
        commands->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(color.get(),RenderTextureLayout::COPY_SOURCE));
        commands->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(resolved.get(),RenderTextureLayout::COPY_DEST));
        commands->resolveTexture(resolved.get(),color.get());
        if(want_readback) {
            if(msaa) msaa->read(commands.get(),color.get(),depth.get());
            commands->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(resolved.get(),RenderTextureLayout::COPY_SOURCE));
            VkBufferImageCopy copy{};
            copy.imageSubresource.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT;
            copy.imageSubresource.layerCount=1;
            copy.imageExtent={width,height,1};
            vkCmdCopyImageToBuffer(c->vk,checked<VulkanTexture>(resolved)->vk,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,rb->vk,1,&copy);
            VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
            vkCmdPipelineBarrier(c->vk,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,0,nullptr);
        }
        commands->barriers(RenderBarrierStage::GRAPHICS,RenderTextureBarrier(resolved.get(),RenderTextureLayout::SHADER_READ));
        if(!msaa || !resolved_depth) throw Error(ErrorCode::invalid_input,"Postfx handoff requires depth resolve storage");
        msaa->resolve_depth(commands.get(),depth.get(),resolved_depth.get(),depth_resolve_mode);
    } else if(!want_readback) {
        commands->barriers(RenderBarrierStage::GRAPHICS,RenderTextureBarrier(color.get(),RenderTextureLayout::SHADER_READ));
    } else {
        if(msaa) msaa->read(commands.get(),color.get(),depth.get());
        commands->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(color.get(),RenderTextureLayout::COPY_SOURCE));
        // Pinned Plume lacks the image-to-buffer copy branch (it dereferences
        // dstTexture for a buffer destination). Own this operation in the adapter.
        if(resolved) {
            commands->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(resolved.get(),RenderTextureLayout::COPY_DEST));
            commands->resolveTexture(resolved.get(),color.get());
            commands->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(resolved.get(),RenderTextureLayout::COPY_SOURCE));
            target=checked<VulkanTexture>(resolved);
        }
        VkBufferImageCopy copy{};
        copy.imageSubresource.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT;
        copy.imageSubresource.layerCount=1;
        copy.imageExtent={width,height,1};
        vkCmdCopyImageToBuffer(c->vk,target->vk,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,rb->vk,1,&copy);
        if(packet.samples==1) {
            commands->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(depth.get(),RenderTextureLayout::COPY_SOURCE));
            copy.bufferOffset=color_bytes;
            copy.imageSubresource.aspectMask=VK_IMAGE_ASPECT_DEPTH_BIT;
            vkCmdCopyImageToBuffer(c->vk,checked<VulkanTexture>(depth)->vk,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,rb->vk,1,&copy);
        }
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(c->vk,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,0,nullptr);
    }
    if(!impl_->queued_resolves.empty()) {
        // The queued resolves (queue_resolve) out of this pass's output: its resolve image when it has one, else its single-sampled colour.
        RenderTexture* output=resolve_for_postfx && resolved?resolved.get():(packet.samples==1?color.get():nullptr);
        if(!output)throw Error(ErrorCode::invalid_input,"Queued resolve out of a multisampled pass without its resolve image");
        auto* source=dynamic_cast<VulkanTexture*>(output);
        if(!source)throw Error(ErrorCode::invalid_input,"Queued resolve source is not a Vulkan texture");
        const RenderTextureLayout output_after=RenderTextureLayout::SHADER_READ;
        commands->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(output,RenderTextureLayout::COPY_SOURCE));
        for(const auto& request:impl_->queued_resolves) {
            auto& target=impl_->resolve_target_for(request.guest_address,request.width,request.height);
            auto* destination=checked<VulkanTexture>(target.texture);
            commands->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(target.texture.get(),RenderTextureLayout::COPY_DEST));
            std::int32_t x0=request.rect[0],y0=request.rect[1],x1=request.rect[2],y1=request.rect[3];
            if(x0<0 || y0<0 || x1<=x0 || y1<=y0) {x0=0;y0=0;x1=std::int32_t(width);y1=std::int32_t(height);}
            x1=std::min<std::int32_t>(x1,std::int32_t(width));y1=std::min<std::int32_t>(y1,std::int32_t(height));
            const std::int32_t region_w=request.scale?x1-x0:std::min<std::int32_t>(x1-x0,std::int32_t(request.width));
            const std::int32_t region_h=request.scale?y1-y0:std::min<std::int32_t>(y1-y0,std::int32_t(request.height));
            VkImageBlit blit{};
            blit.srcSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};blit.dstSubresource=blit.srcSubresource;
            blit.srcOffsets[0]={x0,y0,0};blit.srcOffsets[1]={x0+region_w,y0+region_h,1};
            blit.dstOffsets[0]={0,0,0};
            blit.dstOffsets[1]=request.scale?VkOffset3D{std::int32_t(request.width),std::int32_t(request.height),1}:VkOffset3D{region_w,region_h,1};
            vkCmdBlitImage(c->vk,source->vk,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,destination->vk,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&blit,
                           request.scale?VK_FILTER_LINEAR:VK_FILTER_NEAREST);
            commands->barriers(RenderBarrierStage::GRAPHICS,RenderTextureBarrier(target.texture.get(),RenderTextureLayout::SHADER_READ));
        }
        commands->barriers(RenderBarrierStage::GRAPHICS,RenderTextureBarrier(output,output_after));
        impl_->queued_resolves.clear();
    }
    if(!shared_recording)check(vkEndCommandBuffer(c->vk),ErrorCode::recording,"end command buffer");   // the shared one ends at the flush
    if(impl_->inject_failure_every && ++impl_->injection_counter%impl_->inject_failure_every==0)
        throw Error(ErrorCode::recording,"injected recording failure (native_inject_pass_failure)");
    impl_->execution.validate_recording();
    if(impl_->ring.mapped)check(vmaFlushAllocation(checked<VulkanDevice>(impl_->device)->allocator,impl_->ring.allocation,0,VK_WHOLE_SIZE),
                                ErrorCode::creation,"translated ring flush");
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount=1; submit.pCommandBuffers=&c->vk;
    // In a submission batch a pass that reads nothing back joins it; one that does (or is profiled) submits the batch before itself.
    const bool batched=impl_->batching && impl_->pass_overlap && !want_readback && !profiled;
    if(shared_recording && !batched)throw Error(ErrorCode::recording,"native_chain_one_recording: a shared pass outside the batch");
    if(impl_->batching && !batched)impl_->flush_batch();
    if(!batched) {
    SubmitWatch().Begin(packets.size(),width,height);
    struct SubmitWatchEnd { ~SubmitWatchEnd() { SubmitWatch().End(); } } watch_end;
    { std::lock_guard queue_lock(*q->queue->mutex);
      check(vkQueueSubmit(q->queue->vk,1,&submit,f->vk),ErrorCode::submit,"queue submit"); }
    }
    lap.mark(perf.t_submit);
    ProfileClock::time_point wait_begin{};
    if(performance)wait_begin=ProfileClock::now();
    // native_pass_overlap: a pass that reads nothing back is left running. Its owners go with its fence; the readback and teardown below
    // find them moved (the draws list is empty) and do nothing. Passes that have finished meanwhile are reaped without waiting; a pass that
    // reads back waits for everything before it as before.
    const bool deferred=impl_->pass_overlap && !want_readback && !profiled;
    if(deferred) impl_->reap_in_flight();
    else impl_->retire_in_flight();
    if(deferred) {
        Impl::InFlight standalone;
        // A batched pass's owners go with the batch's fence; its own fence was never submitted and goes back unsignaled.
        Impl::InFlight& pass=batched?impl_->batch:standalone;
        if(batched) {
            impl_->spare_fences.push_back(std::move(fence));
            if(!shared_recording) {
            impl_->close_open_recording();   // after the shared recording's steps (native_chain_one_recording)
            impl_->batch_buffers.push_back(c->vk);   // with its owners below: a buffer is never in the batch without its command list
            if(!impl_->batch_time_path.empty())
                impl_->label_batch("pass "+std::to_string(width)+"x"+std::to_string(height)+" s"+std::to_string(packet.samples)+
                                   " draws="+std::to_string(packets.size())+(pass_is_shadow?" shadow":"")+(resolve_for_postfx?" postfx-retain":"")+
                                   (continue_attachments?" continue":"")+(link_postfx?" linked":""));
            }
        } else pass.fence=std::move(fence);
        if(!shared_recording)pass.keep.push_back(impl_->command_list_return(std::move(commands)));   // back to the spare lists once the pass completes
        pass.keep.push_back(std::make_shared<decltype(framebuffer)>(std::move(framebuffer)));
        pass.keep.push_back(std::make_shared<RecycledBuffer>(std::move(arena.buffer)));
        auto kept_draws=std::make_shared<std::vector<DrawResources>>(std::move(draws));
        const DrawResources* const kept_draws_data=kept_draws->data();
        pass.keep.push_back(std::move(kept_draws));
        if(!preupload_pass.staging.empty())pass.keep.push_back(std::make_shared<std::vector<RecycledBuffer>>(std::move(preupload_pass.staging)));
        if(lean_records) {
            // native_lean_records: the compact entries name their pipelines by pointer; these plans and holds keep the bundles to the fence.
            if(scratch==&own)pass.keep.push_back(std::make_shared<std::vector<LeanPlan>>(std::move(own.plans)));
            else {   // native_pass_scratch_reuse: the kept plans stay; their references go to the fence with the holds
                lean_holds.reserve(lean_holds.size()+lean_plans.size());
                for(auto& plan:lean_plans)if(plan.bundle)lean_holds.push_back(std::move(plan.bundle));
            }
            pass.keep.push_back(std::make_shared<std::vector<std::shared_ptr<Impl::PipelineBundle>>>(std::move(lean_holds)));
        }
        pass.keep.push_back(std::make_shared<std::unique_ptr<RenderBuffer>>(std::move(color_upload)));
        pass.keep.push_back(std::make_shared<std::unique_ptr<RenderBuffer>>(std::move(depth_upload)));
        // The owner holds a null pointer (its deleter carries the pool), so it tests false: test the pool.
        if(translated_pool)pass.keep.push_back(std::move(translated_pool_owner));
        pass.keep.push_back(impl_->ring_release());   // the ring span this pass wrote, free once its fence is reaped
        // native_parallel_record: the secondary buffers the primary executes. Like the pool's owner, it holds a null pointer, so it tests
        // false: `if(prec_owner)` never kept it, the set went back to the spares at the pass's end and a later split reset its pools while
        // the GPU still ran them (VUID-vkResetCommandPool-commandPool-00040, then a GPU hang).
        if(prec_owner.use_count())pass.keep.push_back(std::move(prec_owner));
        if(defer_state) {
            // native_record_defer_join: the chunks run on past this function. What they read stays where they read it: the full entries are in
            // the batch now (moved, not copied: the same storage), the compact entries and the entry list are taken from the scratch, the
            // packet list is the state's own copy, and the packets are the caller's until its batch ends. The batch's flush joins them.
            auto* inputs=static_cast<DeferInputs*>(defer_state->inputs.get());
            inputs->leans.swap(leans);inputs->entry_of.swap(entry_of);
            if(kept_draws_data!=defer_state->draws_data)impl_->pass_helpers->join();   // never expected: the entries moved; joined now, to be safe
            defer_state->complete=true;
            defer_split_guard.impl=nullptr;
            prec_join.helpers=nullptr;
            ++impl_->defer_passes;
        }
        if(shared_recording) {   // with every owner above in the batch: back to it for its next step (the flush submits it)
            impl_->give_open_recording(std::move(commands));
            shared_guard.armed=false;
        }
        if(!batched)impl_->in_flight.push_back(std::move(standalone));
        draws.clear();
        if(performance) {   // the wait for the previous pass is this pass's fence time now
            ++performance->fence_waits;
            performance->fence_wait_ns+=profile_nanoseconds(ProfileClock::now()-wait_begin);
        }
    } else {
    auto wait=vkWaitForFences(d->vk,1,&f->vk,VK_TRUE,5'000'000'000ULL);
    if(performance && wait==VK_SUCCESS) {
        ++performance->fence_waits;
        performance->fence_wait_ns+=profile_nanoseconds(ProfileClock::now()-wait_begin);
    }
    // A timed-out GPU still owns all objects. Until recoverable device teardown
    // exists, terminate this isolated replay process without unsafe destructors.
    if(wait==VK_TIMEOUT) { std::fputs("native replay: terminal GPU timeout\n",stderr); std::_Exit(124); }
    check(wait,ErrorCode::submit,"completion fence");
    impl_->ring.released=impl_->ring.written;
    impl_->give_back_command_list(std::move(commands));   // completed: nothing reads its recording any more   // this pass and every one before it have completed (retire_in_flight waited for them)
    // Signaled and finished with: reset it and keep it for the next pass (only a normal wait gets here; an exception destroys the fence with the pass).
    check(vkResetFences(d->vk,1,&f->vk),ErrorCode::submit,"completion fence reset");
    impl_->spare_fence=std::move(fence);
    }
    if(profiled) {
        // One "pass" line, then one line a draw: the GPU time from the previous draw's end to this one's (bottom of pipe, so draws that overlap
        // share their time), and the samples that passed the depth test - overdraw is their sum over the pass's width*height*samples.
        const uint32_t count=uint32_t(packets.size());
        std::vector<uint64_t> stamps(count+1),passed(count);
        const auto got_stamps=vkGetQueryPoolResults(d->vk,gpu_profile.timestamps,0,count+1,stamps.size()*8,stamps.data(),8,
            VK_QUERY_RESULT_64_BIT|VK_QUERY_RESULT_WAIT_BIT);
        const auto got_samples=vkGetQueryPoolResults(d->vk,gpu_profile.samples,0,count,passed.size()*8,passed.data(),8,
            VK_QUERY_RESULT_64_BIT|VK_QUERY_RESULT_WAIT_BIT);
        if(!gpu_profile.out && !gpu_profile.path.empty()) {
            gpu_profile.out=std::fopen(gpu_profile.path.c_str(),"w");
            if(gpu_profile.out)std::fputs("# pass frame kind width height samples draws gpu_us samples_passed\n"
                                          "# draw frame index abi vs ps indices viewport_w viewport_h depth_only blend skipped gpu_us samples_passed\n",gpu_profile.out);
        }
        if(gpu_profile.out && got_stamps==VK_SUCCESS && got_samples==VK_SUCCESS) {
            uint64_t total=0;
            for(const auto value:passed)total+=value;
            std::fprintf(gpu_profile.out,"pass %llu %s %u %u %u %u %.1f %llu present=%llu\n",(unsigned long long)gpu_profile.scene,pass_is_shadow?"shadow":"color",
                width,height,packet.samples,count,double(stamps[count]-stamps[0])*gpu_profile.period_ns/1000.0,(unsigned long long)total,
                (unsigned long long)g_composing_present.load(std::memory_order_relaxed));
            for(uint32_t i=0;i<count;++i) {
                const auto& drawn=packets[i];
                std::fprintf(gpu_profile.out,"draw %llu %u %u %016llx %016llx %zu %.0f %.0f %d %d %d %.2f %llu\n",(unsigned long long)gpu_profile.scene,i,
                    unsigned(drawn.abi),(unsigned long long)drawn.vertex_shader.source_hash,(unsigned long long)drawn.pixel_shader.source_hash,
                    drawn.indices_size(),drawn.viewport[2],drawn.viewport[3],drawn.depth_only?1:0,drawn.blend?1:0,full_entry(i) && full_entry(i)->skipped?1:0,
                    double(stamps[i+1]-stamps[i])*gpu_profile.period_ns/1000.0,(unsigned long long)passed[i]);
            }
            std::fflush(gpu_profile.out);
        }
    }
    lap.reset();
    Image result{width,height,pass_is_shadow || !want_readback?std::vector<uint8_t>{}:std::vector<uint8_t>(width*height*4)};
    if(pass_is_shadow && want_readback) {
        result.depth.resize(uint64_t(width)*height);
        void* mapped=nullptr;
        check(vmaMapMemory(d->allocator,rb->allocation,&mapped),ErrorCode::readback,"shadow depth map");
        auto invalidate=vmaInvalidateAllocation(d->allocator,rb->allocation,0,VK_WHOLE_SIZE);
        if(invalidate==VK_SUCCESS) std::memcpy(result.depth.data(),mapped,color_bytes);
        vmaUnmapMemory(d->allocator,rb->allocation);
        check(invalidate,ErrorCode::readback,"shadow depth invalidate");
    }
    if(!pass_is_shadow && want_readback) {
        if(packet.samples==1) result.depth.resize(uint64_t(width)*height);
        void* mapped=nullptr;
        check(vmaMapMemory(d->allocator,rb->allocation,&mapped),ErrorCode::readback,"readback map");
        auto invalidate=vmaInvalidateAllocation(d->allocator,rb->allocation,0,VK_WHOLE_SIZE);
        if(invalidate==VK_SUCCESS) {
            std::memcpy(result.rgba.data(),mapped,result.rgba.size());
            if(packet.samples==1) {
                std::memcpy(result.depth.data(),static_cast<const uint8_t*>(mapped)+color_bytes,color_bytes);
            }
        }
        vmaUnmapMemory(d->allocator,rb->allocation);
        check(invalidate,ErrorCode::readback,"readback invalidate");
        if(msaa) msaa->collect(result);
    }
    lap.mark(perf.t_readback);
    // The pass's per-draw objects (texture images, upload buffers, descriptor sets) go here, after the fence, so their cost is named.
    draws.clear();shared_textures.clear();
    lap.mark(perf.t_teardown);
    impl_->width=width;impl_->height=height;impl_->samples=packet.samples;
    impl_->stencil_initialized=stencil_initialized;
    impl_->attachment_target=packet.attachment_target;
    impl_->frame=packet.frame_id;impl_->first_draw=packet.draw_id;impl_->last_draw=packets.back().draw_id;
    impl_->current_is_shadow=pass_is_shadow;
    if(impl_->fog_depth && std::any_of(packets.begin(),packets.end(),[](const auto& p){return p.abi==DrawPacket::Abi::scene_fog_v1;}))
        impl_->fog_depth->consumed=true;
    // Shadow inputs remain alive through any fog split and retire with the frame.
    impl_->suppress_preceding_clear=!continue_attachments && packet.initial_clear.has_value();
    impl_->execution.complete();
    // Every submission path honors bootstrap visibility, including generic
    // render_pass callers. Keep it sticky until this frame is retired.
    for(const auto& draw:packets)if(draw.exposure_history && draw.exposure_history->native_startup &&
                                   !impl_->selected_exposure_history)
        impl_->exposure_priming=true;
    ++impl_->completed;
    guard.complete=true;
    pass_profile.complete=true;
    return result;
}
}

namespace thps::native_renderer {
namespace {
// native_vblank_display_lock: present ids on the swapchain and a waiter thread that timestamps when each present
// is shown (vkWaitForPresentKHR). Off unless request_present_timing(true) ran before the presenter was created.
std::atomic<bool> g_present_timing_requested{false};
std::atomic<bool> g_present_ready_per_image{false};   // request_present_ready_per_image (native_present_ready_per_image)
std::atomic<uint64_t> g_split_xsync_ns{0},g_split_acquire_ns{0},g_split_build_ns{0},g_split_present_ns{0},g_split_presents{0};
uint64_t split_now_ns() noexcept {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
std::mutex g_present_timing_samples_mutex;
std::deque<PresentTimingSample> g_present_timing_samples;
// native_flicker_capture (request_present_capture): the frames the window showed, shrunk, read back a few presents later.
std::atomic<uint32_t> g_present_capture_scale{0};
std::atomic<uint64_t> g_present_capture_tag{0};
std::mutex g_present_captures_mutex;
std::deque<PresentCapture> g_present_captures;
}
void request_present_capture(uint32_t scale) noexcept {g_present_capture_scale.store(scale,std::memory_order_relaxed);}
void set_present_capture_tag(uint64_t tag) noexcept {g_present_capture_tag.store(tag,std::memory_order_relaxed);}
bool pop_present_capture(PresentCapture& out) {
    std::lock_guard lock(g_present_captures_mutex);
    if(g_present_captures.empty())return false;
    out=std::move(g_present_captures.front());g_present_captures.pop_front();
    return true;
}
void request_present_timing(bool on) noexcept {g_present_timing_requested.store(on,std::memory_order_relaxed);}
void request_present_ready_per_image(bool on) noexcept {g_present_ready_per_image.store(on,std::memory_order_relaxed);}
void request_clothing_draw_log(bool on) noexcept {g_clothing_draw_log.store(on,std::memory_order_relaxed);}
void note_composing_present(uint64_t present) noexcept {g_composing_present.store(present,std::memory_order_relaxed);}
void request_clothing_bind_log(bool on) noexcept {g_clothing_bind_log.store(on,std::memory_order_relaxed);}
void set_clothing_bind_dump(const std::string& dir) noexcept {std::lock_guard lock(g_clothing_bind_mutex);g_clothing_bind_dump_dir=dir;}
void set_clothing_bind_window(bool on) noexcept {
    g_clothing_bind_window.store(on,std::memory_order_relaxed);
    if(!on) {std::lock_guard lock(g_clothing_bind_mutex);g_clothing_bind_records.clear();}
}
void set_clothing_vertex_dump(const std::string& dir,bool window) noexcept {
    std::lock_guard lock(g_clothing_dump_mutex);
    g_clothing_dump_dir=dir;g_clothing_dump_window.store(window,std::memory_order_relaxed);
}
bool pop_present_timing(PresentTimingSample& out) noexcept {
    std::lock_guard lock(g_present_timing_samples_mutex);
    if(g_present_timing_samples.empty())return false;
    out=g_present_timing_samples.front();g_present_timing_samples.pop_front();
    return true;
}
#if defined(__APPLE__)
// No X server on macOS: the presenter's X11 members stay null (the window is the app's NSWindow, presented through its CAMetalLayer).
using Display=void;
using Window=std::uintptr_t;
#endif
struct WindowPresenter::Impl {
#if defined(__linux__) || defined(_WIN32) || defined(__APPLE__)
    RenderSession::Impl* render=nullptr;
#if defined(_WIN32)
    // Windows: the application's HWND (the SDK's SDL window). There is no display connection; `display` stays null so the X11-only
    // steps below (XSync before acquire, XCloseDisplay) are skipped by the same null checks.
    void* display=nullptr;
    HWND window=nullptr;
#else
    Display* display=nullptr;
    Window window=0;
#endif
    std::unique_ptr<RenderSwapChain> swap;
    std::filesystem::path marker;
    uint32_t width=0,height=0;
    bool owns_window=true;
    // The present waiter (native_vblank_display_lock). `pending` holds (swapchain, present id, window-step start); the thread waits for
    // each in order and records (start, shown). A wait that returns at once is dropped: that present was shown before the wait began,
    // so its time is unknown. `busy` is true while the thread is inside vkWaitForPresentKHR, so a resize can wait for it to leave.
    struct PresentWaiter {
        std::mutex mutex;
        std::condition_variable cv;
        struct Item {VkSwapchainKHR swapchain;uint64_t id;uint64_t start_ns;};
        std::deque<Item> pending;
        bool stop=false,busy=false;
        std::thread thread;
    } waiter;
    bool present_timing=false;
    // native_flicker_capture: a ring of readbacks of the frame each present blits (after the display ramp), shrunk on the GPU. Each is its own
    // submission after the present's, with its own fence, read without waiting once it has signalled (or when its slot comes round again).
    struct CaptureSlot {
        std::unique_ptr<RenderCommandList> list;
        std::unique_ptr<RenderCommandFence> fence;
        std::unique_ptr<RenderBuffer> buffer;
        uint64_t tag=0,bytes=0;
        uint32_t width=0,height=0;
        bool pending=false;
    };
    std::array<CaptureSlot,12> capture_slots;
    size_t capture_next=0;
    std::unique_ptr<RenderTexture> capture_small;
    uint32_t capture_w=0,capture_h=0;
    void collect_capture(VulkanDevice* device,CaptureSlot& slot,bool wait) {
        if(!slot.pending)return;
        auto* f=checked<VulkanCommandFence>(slot.fence);
        const VkResult status=wait?vkWaitForFences(device->vk,1,&f->vk,VK_TRUE,5'000'000'000ULL):vkGetFenceStatus(device->vk,f->vk);
        if(status!=VK_SUCCESS)return;
        vkResetFences(device->vk,1,&f->vk);
        slot.pending=false;
        PresentCapture out;out.tag=slot.tag;out.width=slot.width;out.height=slot.height;out.rgba.resize(slot.bytes);
        auto* rb=checked<VulkanBuffer>(slot.buffer);
        void* mapped=nullptr;
        if(vmaMapMemory(device->allocator,rb->allocation,&mapped)!=VK_SUCCESS)return;
        if(vmaInvalidateAllocation(device->allocator,rb->allocation,0,VK_WHOLE_SIZE)==VK_SUCCESS)std::memcpy(out.rgba.data(),mapped,slot.bytes);
        vmaUnmapMemory(device->allocator,rb->allocation);
        std::lock_guard lock(g_present_captures_mutex);
        if(g_present_captures.size()<512)g_present_captures.push_back(std::move(out));
    }
    // Oldest first, so captures leave in present order; stops at the first one not done yet.
    void collect_captures(VulkanDevice* device,bool wait) {
        for(size_t i=0;i<capture_slots.size();++i) {
            auto& slot=capture_slots[(capture_next+i)%capture_slots.size()];
            if(!slot.pending)continue;
            collect_capture(device,slot,wait);
            if(slot.pending)return;
        }
    }
    void capture_frame(VulkanTexture* source,uint32_t frame_w,uint32_t frame_h) {
        const uint32_t scale=g_present_capture_scale.load(std::memory_order_relaxed);
        auto* device=checked<VulkanDevice>(render->device);
        if(scale==0) {collect_captures(device,false);return;}
        collect_captures(device,false);
        const uint32_t w=std::max<uint32_t>(1,frame_w/scale),h=std::max<uint32_t>(1,frame_h/scale);
        if(!capture_small || capture_w!=w || capture_h!=h) {
            collect_captures(device,true);
            capture_small=render->device->createTexture(RenderTextureDesc::Texture2D(w,h,1,RenderFormat::R8G8B8A8_UNORM,RenderTextureFlag::NONE));
            if(!capture_small)return;
            capture_w=w;capture_h=h;
        }
        auto& slot=capture_slots[capture_next];
        collect_capture(device,slot,true);   // the ring came round: that one must be done before its buffer is reused
        if(!slot.list)slot.list=render->queue->createCommandList();
        if(!slot.fence)slot.fence=render->device->createCommandFence();
        const uint64_t bytes=uint64_t(w)*h*4;
        if(!slot.buffer || slot.bytes!=bytes) {slot.buffer=render->device->createBuffer(RenderBufferDesc::ReadbackBuffer(bytes));slot.bytes=bytes;}
        if(!slot.list || !slot.fence || !slot.buffer)return;
        auto* c=checked<VulkanCommandList>(slot.list);
        auto* src=source;
        auto* small=checked<VulkanTexture>(capture_small);
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if(vkBeginCommandBuffer(c->vk,&begin)!=VK_SUCCESS)return;
        slot.list->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(source,RenderTextureLayout::COPY_SOURCE));
        slot.list->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(capture_small.get(),RenderTextureLayout::COPY_DEST));
        VkImageBlit blit{};blit.srcSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};blit.dstSubresource=blit.srcSubresource;
        blit.srcOffsets[1]={int32_t(frame_w),int32_t(frame_h),1};blit.dstOffsets[1]={int32_t(w),int32_t(h),1};
        vkCmdBlitImage(c->vk,src->vk,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,small->vk,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&blit,VK_FILTER_LINEAR);
        slot.list->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(capture_small.get(),RenderTextureLayout::COPY_SOURCE));
        VkBufferImageCopy copy{};copy.imageSubresource.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT;copy.imageSubresource.layerCount=1;copy.imageExtent={w,h,1};
        vkCmdCopyImageToBuffer(c->vk,small->vk,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,checked<VulkanBuffer>(slot.buffer)->vk,1,&copy);
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(c->vk,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,0,nullptr);
        if(vkEndCommandBuffer(c->vk)!=VK_SUCCESS)return;
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};submit.commandBufferCount=1;submit.pCommandBuffers=&c->vk;
        auto* queue=dynamic_cast<VulkanCommandQueue*>(render->queue.get());
        {std::lock_guard lock(*queue->queue->mutex);
         if(vkQueueSubmit(queue->queue->vk,1,&submit,checked<VulkanCommandFence>(slot.fence)->vk)!=VK_SUCCESS)return;}
        slot.pending=true;slot.tag=g_present_capture_tag.load(std::memory_order_relaxed);slot.width=w;slot.height=h;
        capture_next=(capture_next+1)%capture_slots.size();
    }
    void start_waiter(VkDevice device) {
        waiter.thread=std::thread([this,device] {
            for(;;) {
                PresentWaiter::Item item;
                {
                    std::unique_lock lock(waiter.mutex);
                    waiter.cv.wait(lock,[this] {return waiter.stop || !waiter.pending.empty();});
                    if(waiter.stop)return;
                    item=waiter.pending.front();waiter.pending.pop_front();
                    waiter.busy=true;
                }
                const uint64_t called=split_now_ns();
                const VkResult result=vkWaitForPresentKHR(device,item.swapchain,item.id,100'000'000ULL);
                const uint64_t shown=split_now_ns();
                {
                    std::lock_guard lock(waiter.mutex);
                    waiter.busy=false;
                }
                waiter.cv.notify_all();
                if(result==VK_SUCCESS && shown-called>=50'000ULL) {
                    std::lock_guard lock(g_present_timing_samples_mutex);
                    if(g_present_timing_samples.size()<256)g_present_timing_samples.push_back({item.start_ns,shown});
                }
            }
        });
    }
    // Before the swapchain is re-created or destroyed: drop the queued ids and wait until the thread is out of its call.
    void quiesce_waiter() {
        if(!present_timing)return;
        std::unique_lock lock(waiter.mutex);
        waiter.pending.clear();
        waiter.cv.wait(lock,[this] {return !waiter.busy;});
    }
    void stop_waiter() noexcept {
        if(!waiter.thread.joinable())return;
        {std::lock_guard lock(waiter.mutex);waiter.stop=true;waiter.pending.clear();}
        waiter.cv.notify_all();
        waiter.thread.join();
    }
    explicit Impl(RenderSession::Impl* value):render(value) {
        try {
            if(render->exposure_priming)throw Error(ErrorCode::invalid_input,"Native exposure priming frame cannot be presented");
            if(render->failed || !render->completed || !render->color)
                throw Error(ErrorCode::invalid_input,"Native presentation requires a completed target");
            width=render->width;height=render->height;
            RenderWindow surface_window{};
#if defined(__APPLE__)
            // The application's NSWindow and its CAMetalLayer (the SDK's SDL Metal view): Plume makes a VK_EXT_metal_surface on the layer.
            if(!render->native_window || !render->metal_layer)
                throw Error(ErrorCode::creation,"Native presentation requires the application's own window and its CAMetalLayer");
            surface_window.window=render->native_window;surface_window.view=render->metal_layer;
            owns_window=false;
            std::fprintf(stderr,"native window presenter: Cocoa window %p, CAMetalLayer %p\n",render->native_window,render->metal_layer);
#else
#if !defined(_WIN32)
            if(render->wayland_surface) {
                // The application's window is a Wayland surface (SDL's wayland video driver, e.g. a KDE or GNOME Wayland session): present into it through
                // VK_KHR_wayland_surface. No X display is opened - an SDL Wayland window has no X11 id, and treating the SDL handle as one was a
                // desktop crash (BadWindow, then SIGSEGV in libX11).
                if(!render->wayland_display || !render->window_size) throw Error(ErrorCode::creation,"Native Wayland presentation needs the window's display and size query");
                surface_window.waylandDisplay=static_cast<struct wl_display*>(render->wayland_display);
                surface_window.waylandSurface=static_cast<struct wl_surface*>(render->wayland_surface);
                surface_window.sizeQuery=render->window_size;surface_window.sizeContext=render->window_size_context;
                owns_window=false;
                std::fprintf(stderr,"native window presenter: Wayland surface (wl_surface %p)\n",render->wayland_surface);
            } else
#endif
            {
#if defined(_WIN32)
            // Present into the application's own window (an HWND). The window belongs to the SDK: never destroyed here. No tool window on Windows.
            if(!render->native_window)
                throw Error(ErrorCode::creation,"Native presentation requires the application's own window (no tool window on Windows)");
            window=static_cast<HWND>(render->native_window);
            owns_window=false;
            surface_window=window;
            std::fprintf(stderr,"native window presenter: Win32 surface (HWND %p)\n",render->native_window);
#else
            display=XOpenDisplay(nullptr);
            if(!display) throw Error(ErrorCode::creation,"Native Vulkan X display unavailable");
            if(render->native_window) {
                // Present into the application's own window: one window, its title bar, its focus, its input. The window belongs to the SDK, so it is neither named, re-mapped nor
                // destroyed here (the X11 id is unique per server, so opening a second connection to it is fine). This is what the earlier fork renderer and UnleashedRecomp do: the renderer draws into the
                // app's window, it does not open a second one.
                window=static_cast<::Window>(reinterpret_cast<uintptr_t>(render->native_window));
                owns_window=false;
                XSync(display,False);
            } else if(render->allow_own_window) {
                // Opt-in only (native_own_window, off by default): a second window is a tool window, never a player's. It used to be created whenever the application's window handle
                // was not known at session creation, and the run then presented into it silently - a run with two windows (thps_p8 plus this one) looked like a normal run in the log.
                window=XCreateSimpleWindow(display,DefaultRootWindow(display),0,0,width,height,0,0,0);
                if(!window) throw Error(ErrorCode::creation,"Native Vulkan window creation");
                XStoreName(display,window,"THP8 - Native Vulkan live frame");
                XWMHints hints{};hints.flags=InputHint;hints.input=False;XSetWMHints(display,window,&hints);
                XMapWindow(display,window);XSync(display,False);
            } else {
                // No application window and no opt-in: refuse. The run then has no window at all, which the launchers' single-window check turns into a startup abort, instead of a run that
                // quietly draws into a second window the user is not looking at.
                throw Error(ErrorCode::creation,"Native presentation requires the application's own window (native_own_window=true allows a tool window)");
            }
            surface_window.display=display;surface_window.window=window;
#endif
            }
#endif
            present_timing=g_present_timing_requested.load(std::memory_order_relaxed) && render->device->getCapabilities().presentWait;
            swap=render->queue->createSwapChain(RenderSwapChainDesc(surface_window,RenderFormat::B8G8R8A8_UNORM,2,present_timing));
            // native_present_mode=1: MAILBOX on the same image count (Plume picks FIFO; its resize creates whatever requiredPresentMode says,
            // and keeps it on every later resize). Unsupported: FIFO stays, and the presenter's log line says which mode was made.
            if(present_mode_setting()==1u)
                if(auto* chain=dynamic_cast<plume::VulkanSwapChain*>(swap.get());chain && chain->mailboxPresentModeSupported)
                    chain->requiredPresentMode=VK_PRESENT_MODE_MAILBOX_KHR;
            if(!swap || !swap->resize() || swap->isEmpty() || !swap->getWidth() || !swap->getHeight())
                throw Error(ErrorCode::creation,"Native Vulkan swapchain initialization");
            publish_presentation_extent(swap->getWidth(),swap->getHeight());
            if(const char* value=std::getenv("THPS_NATIVE_TAKEOVER_PATH");value && *value) marker=value;
            if(present_timing)start_waiter(checked<plume::VulkanDevice>(render->device)->vk);
        } catch(...) {close();throw;}
    }
#if defined(_WIN32)
    void close() noexcept {stop_waiter();swap.reset();display=nullptr;window=nullptr;}
#elif defined(__APPLE__)
    void close() noexcept {stop_waiter();swap.reset();display=nullptr;window=0;}
#else
    void close() noexcept {stop_waiter();swap.reset();if(display) {if(window && owns_window) XDestroyWindow(display,window);XCloseDisplay(display);}display=nullptr;window=0;}
#endif
    // native_display_gamma: the title's display ramp drawn over the presented frame into `target`, which the blit then reads (present()).
    // A ring of descriptor sets, more than the presents that can be in flight, so a set a present still reads is never rewritten.
    struct Gamma {
        std::unique_ptr<RenderShader> vertex,fragment;
        std::unique_ptr<RenderPipelineLayout> layout;
        std::unique_ptr<RenderPipeline> pipeline;
        std::unique_ptr<RenderTexture> lut,target;
        std::unique_ptr<RenderFramebuffer> framebuffer;
        std::unique_ptr<RenderBuffer> staging;
        std::array<std::unique_ptr<RenderDescriptorSet>,12> sets;
        uint32_t next=0,width=0,height=0;
        uint64_t version=0;
    } gamma;
    void wait_idle() noexcept {
        if(!render || !render->queue)return;
        if(auto* q=dynamic_cast<VulkanCommandQueue*>(render->queue.get());q && q->queue) {std::lock_guard lock(*q->queue->mutex);vkQueueWaitIdle(q->queue->vk);}
    }
    ~Impl() {
        if(gamma.pipeline)wait_idle();   // its target, sets and ramp may still be read by a present in flight
        if(!marker.empty()) {std::error_code error;std::filesystem::remove(marker,error);auto pending=marker;pending+=".pending";std::filesystem::remove(pending,error);}
        close();
    }
#else
    explicit Impl(RenderSession::Impl*) {throw Error(ErrorCode::unsupported,"Native window presentation unavailable on this platform");}
#endif
};
namespace {
std::mutex g_gamma_mutex;
std::array<uint16_t,768> g_gamma_ramp{};
std::atomic<uint64_t> g_gamma_version{0};
}
void set_display_gamma_ramp(const std::array<std::uint16_t,768>& ramp) {
    std::lock_guard lock(g_gamma_mutex);
    if(g_gamma_version.load(std::memory_order_relaxed) && ramp==g_gamma_ramp)return;
    g_gamma_ramp=ramp;
    g_gamma_version.fetch_add(1,std::memory_order_release);
}
bool& display_gamma_enabled() {static bool enabled=false;return enabled;}
void apply_display_gamma(std::vector<std::uint8_t>& rgba) {
    if(!display_gamma_enabled() || !g_gamma_version.load(std::memory_order_acquire))return;
    std::array<uint8_t,768> table;
    {
        std::lock_guard lock(g_gamma_mutex);
        for(size_t i=0;i<768;++i)table[i]=uint8_t(std::min<uint32_t>(255u,(uint32_t(g_gamma_ramp[i])*255u+32767u)/65535u));
    }
    for(size_t i=0;i+3<rgba.size();i+=4) {rgba[i]=table[rgba[i]];rgba[i+1]=table[256+rgba[i+1]];rgba[i+2]=table[512+rgba[i+2]];}
}
WindowPresentSplit window_present_split() noexcept {
    WindowPresentSplit s;
    s.xsync_ns=g_split_xsync_ns.load(std::memory_order_relaxed);s.acquire_ns=g_split_acquire_ns.load(std::memory_order_relaxed);
    s.build_ns=g_split_build_ns.load(std::memory_order_relaxed);s.present_ns=g_split_present_ns.load(std::memory_order_relaxed);
    s.presents=g_split_presents.load(std::memory_order_relaxed);
    return s;
}
WindowPresenter::WindowPresenter(RenderSession& session):impl_(std::make_unique<Impl>(session.impl_.get())) {
#if defined(__linux__) || defined(_WIN32) || defined(__APPLE__)
    // Once per presenter: what the swapchain really is (Plume clamps the requested 2 images to the surface's minimum and uses FIFO unless
    // told otherwise), so a window stall can be read against the image count and present mode.
    if(auto* chain=dynamic_cast<plume::VulkanSwapChain*>(impl_->swap.get())) {
        VkSurfaceCapabilitiesKHR caps{};
        vkGetPhysicalDeviceSurfaceCapabilitiesKHR(chain->commandQueue->device->physicalDevice,chain->surface,&caps);
        std::fprintf(stderr,"native window presenter: swapchain %ux%u, %u images (requested 2; surface min %u max %u), present mode %d "
                            "(0 immediate, 1 mailbox, 2 fifo, 3 fifo relaxed); mailbox %s, immediate %s, present wait %s; present timing (native_vblank_display_lock) %s\n",
                     chain->getWidth(),chain->getHeight(),chain->getTextureCount(),caps.minImageCount,caps.maxImageCount,
                     int(chain->createdPresentMode),chain->mailboxPresentModeSupported?"supported":"not supported",
                     chain->immediatePresentModeSupported?"supported":"not supported",
                     chain->commandQueue->device->capabilities.presentWait?"supported":"not supported",
                     impl_->present_timing?"on":(g_present_timing_requested.load(std::memory_order_relaxed)?"requested, unavailable":"off"));
    }
#endif
}
WindowPresenter::~WindowPresenter()=default;
void WindowPresenter::present() {
#if defined(__linux__) || defined(_WIN32) || defined(__APPLE__)
    using namespace plume;
    auto& state=*impl_->render;
    if(state.exposure_priming)throw Error(ErrorCode::invalid_input,"Native exposure priming frame cannot be presented");
    if(state.failed || !state.completed || !state.color)
        throw Error(ErrorCode::invalid_input,"Native presentation target became terminal");
    // A frame may change size: the output follows the presentation surface (native_output_width/height 0), and the bringup frame is drawn
    // before the swapchain exists, at the title's 720p mode. The blit below reads the frame at its own size, so the presenter adopts it;
    // refusing it (as this did while the size was fixed) left a 1280x800 Deck on its 1280x720 bringup frame for good.
    impl_->width=state.width;impl_->height=state.height;
    auto* device=checked<VulkanDevice>(state.device);
    auto* queue=dynamic_cast<VulkanCommandQueue*>(state.queue.get());
    auto* chain=checked<VulkanSwapChain>(impl_->swap);
    const bool ready_per_image=g_present_ready_per_image.load(std::memory_order_relaxed);
    std::unique_ptr<RenderCommandSemaphore> acquired,ready;
    if(!state.spare_present_semaphores.empty()) {
        acquired=std::move(state.spare_present_semaphores.back().first);ready=std::move(state.spare_present_semaphores.back().second);
        state.spare_present_semaphores.pop_back();
    } else {
        acquired=state.device->createCommandSemaphore();
    }
    if(!ready_per_image && !ready)ready=state.device->createCommandSemaphore();
    auto* acquire=checked<VulkanCommandSemaphore>(acquired);
    uint32_t index=0;VkResult acquire_result=VK_TIMEOUT;
    uint64_t split_t=split_now_ns();
    const uint64_t window_start_ns=split_t;
    for(unsigned attempt=0;attempt<3;++attempt) {
#if defined(__linux__)
        if(impl_->display)XSync(impl_->display,False);
#endif
        {const uint64_t t=split_now_ns();g_split_xsync_ns.fetch_add(t-split_t,std::memory_order_relaxed);split_t=t;}
        acquire_result=vkAcquireNextImageKHR(device->vk,chain->vk,5'000'000'000ULL,
                                             acquire->vk,VK_NULL_HANDLE,&index);
        {const uint64_t t=split_now_ns();g_split_acquire_ns.fetch_add(t-split_t,std::memory_order_relaxed);split_t=t;}
        if(acquire_result==VK_SUCCESS || acquire_result==VK_SUBOPTIMAL_KHR) break;
        if(acquire_result==VK_ERROR_OUT_OF_DATE_KHR) {
            impl_->quiesce_waiter();   // native_vblank_display_lock: no wait may be inside the swapchain the resize destroys
            state.retire_in_flight();   // a blit in flight may still target the images the resize destroys
            {std::lock_guard lock(*queue->queue->mutex);vkQueueWaitIdle(queue->queue->vk);}
            state.present_semaphores.clear();state.spare_present_semaphores.clear();state.present_ready_by_image.clear();
            if(!impl_->swap->resize() || impl_->swap->isEmpty())
                throw Error(ErrorCode::creation,"Native swapchain resize after acquire");
            publish_presentation_extent(impl_->swap->getWidth(),impl_->swap->getHeight());
            chain=checked<VulkanSwapChain>(impl_->swap);
            continue;
        }
        if(acquire_result!=VK_TIMEOUT)
            check(acquire_result,ErrorCode::submit,"Native swapchain acquire");
    }
    if(acquire_result!=VK_SUCCESS && acquire_result!=VK_SUBOPTIMAL_KHR)
        throw Error(ErrorCode::timeout,"Native swapchain acquire deadline");
    // The semaphore the blit signals and the present waits on: this image's own (native_present_ready_per_image), or the ring's pair.
    RenderCommandSemaphore* ready_semaphore=ready.get();
    if(ready_per_image) {
        auto& slots=state.present_ready_by_image;
        if(slots.size()<=index)slots.resize(std::max<size_t>(size_t(index)+1,chain->getTextureCount()));
        if(!slots[index])slots[index]=state.device->createCommandSemaphore();
        ready_semaphore=slots[index].get();
    }
    auto* signal=dynamic_cast<VulkanCommandSemaphore*>(ready_semaphore);
    if(!signal || !signal->vk)throw Error(ErrorCode::creation,"Plume returned an invalid native object");
    auto commands=state.take_command_list();auto* c=checked<VulkanCommandList>(commands);   // the session's recycled lists (a pool a present)
    std::unique_ptr<RenderCommandFence> fence=std::move(state.spare_fence);
    if(!fence && !state.spare_fences.empty()) {fence=std::move(state.spare_fences.back());state.spare_fences.pop_back();}
    if(!fence)fence=state.device->createCommandFence();
    auto* f=checked<VulkanCommandFence>(fence);
    auto* source=checked<VulkanTexture>(state.resolved?state.resolved:state.color);
    auto* target=dynamic_cast<VulkanTexture*>(impl_->swap->getTexture(index));
    if(!target || !target->vk) throw Error(ErrorCode::creation,"Native swapchain image");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(c->vk,&begin),ErrorCode::recording,"Native present begin");
    // native_display_gamma: the title's display ramp, drawn over the frame into the gamma target; the blit below then reads that.
    if(display_gamma_enabled() && g_gamma_version.load(std::memory_order_acquire)) {
        std::array<uint16_t,768> ramp;uint64_t version;
        {std::lock_guard lock(g_gamma_mutex);ramp=g_gamma_ramp;version=g_gamma_version.load(std::memory_order_relaxed);}
        bool identity=true;
        for(uint32_t i=0;i<768 && identity;++i)identity=std::abs(int(ramp[i])-int((i%256)*257))<=256;
        if(!identity) {
            auto& g=impl_->gamma;
            RenderDevice* render_device=state.device.get();
            const RenderDescriptorRange ranges[2]={RenderDescriptorRange(RenderDescriptorRangeType::TEXTURE,0,1),
                                                   RenderDescriptorRange(RenderDescriptorRangeType::TEXTURE,1,1)};
            const RenderDescriptorSetDesc set_desc(ranges,2);
            if(!g.pipeline) {
                g.vertex=render_device->createShader(attachment_init_vert,sizeof(attachment_init_vert),"main",RenderShaderFormat::SPIRV);
                g.fragment=render_device->createShader(display_gamma_frag,sizeof(display_gamma_frag),"main",RenderShaderFormat::SPIRV);
                RenderPipelineLayoutDesc layout_desc;layout_desc.descriptorSetDescs=&set_desc;layout_desc.descriptorSetDescsCount=1;
                g.layout=render_device->createPipelineLayout(layout_desc);
                RenderGraphicsPipelineDesc pipeline_desc;
                pipeline_desc.pipelineLayout=g.layout.get();pipeline_desc.vertexShader=g.vertex.get();pipeline_desc.pixelShader=g.fragment.get();
                pipeline_desc.renderTargetCount=1;pipeline_desc.renderTargetFormat[0]=RenderFormat::R8G8B8A8_UNORM;
                pipeline_desc.renderTargetBlend[0]=RenderBlendDesc::Copy();
                g.pipeline=render_device->createGraphicsPipeline(pipeline_desc);
                for(auto& set:g.sets)set=render_device->createDescriptorSet(set_desc);
                g.lut=render_device->createTexture(RenderTextureDesc::Texture2D(256,1,1,RenderFormat::R16G16B16A16_UNORM,RenderTextureFlag::NONE));
                g.staging=render_device->createBuffer(RenderBufferDesc::UploadBuffer(256*8));
                if(!g.vertex || !g.fragment || !g.layout || !g.pipeline || !g.lut || !g.staging)
                    throw Error(ErrorCode::creation,"Native display gamma resources");
            }
            if(!g.target || g.width!=state.width || g.height!=state.height) {
                if(g.target)impl_->wait_idle();   // the old target may still be read by a present in flight
                g.target=render_device->createTexture(RenderTextureDesc::Texture2D(state.width,state.height,1,RenderFormat::R8G8B8A8_UNORM,
                                                                                    RenderTextureFlag::RENDER_TARGET));
                const RenderTexture* attachment=g.target.get();
                RenderFramebufferDesc framebuffer_desc;framebuffer_desc.colorAttachments=&attachment;framebuffer_desc.colorAttachmentsCount=1;
                g.framebuffer=render_device->createFramebuffer(framebuffer_desc);
                if(!g.target || !g.framebuffer)throw Error(ErrorCode::creation,"Native display gamma target");
                g.width=state.width;g.height=state.height;
            }
            if(g.version!=version) {
                if(g.version)impl_->wait_idle();   // the last upload may still be in flight (the title changes its ramp at most a few times)
                auto* staging=checked<VulkanBuffer>(g.staging);
                void* mapped=nullptr;
                check(vmaMapMemory(staging->device->allocator,staging->allocation,&mapped),ErrorCode::creation,"Native display gamma map");
                auto* texels=static_cast<uint16_t*>(mapped);
                for(uint32_t i=0;i<256;++i) {texels[i*4]=ramp[i];texels[i*4+1]=ramp[256+i];texels[i*4+2]=ramp[512+i];texels[i*4+3]=65535;}
                const auto flushed=vmaFlushAllocation(staging->device->allocator,staging->allocation,0,256*8);
                vmaUnmapMemory(staging->device->allocator,staging->allocation);
                check(flushed,ErrorCode::creation,"Native display gamma flush");
                commands->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(g.lut.get(),RenderTextureLayout::COPY_DEST));
                commands->copyTextureRegion(RenderTextureCopyLocation::Subresource(g.lut.get()),
                    RenderTextureCopyLocation::PlacedFootprint(g.staging.get(),RenderFormat::R16G16B16A16_UNORM,256,1,1,256,0));
                g.version=version;
                static std::atomic<uint32_t> logged{0};
                if(logged.fetch_add(1,std::memory_order_relaxed)<4)
                    std::fprintf(stderr,"native display gamma: ramp %llu uploaded (R[128]=%u G[128]=%u B[128]=%u)\n",(unsigned long long)version,
                                 ramp[128],ramp[384],ramp[640]);
            }
            auto& set=g.sets[g.next++%g.sets.size()];
            commands->barriers(RenderBarrierStage::GRAPHICS,RenderTextureBarrier(g.lut.get(),RenderTextureLayout::SHADER_READ));
            commands->barriers(RenderBarrierStage::GRAPHICS,RenderTextureBarrier(source,RenderTextureLayout::SHADER_READ));
            commands->barriers(RenderBarrierStage::GRAPHICS,RenderTextureBarrier(g.target.get(),RenderTextureLayout::COLOR_WRITE));
            set->setTexture(0,source,RenderTextureLayout::SHADER_READ);
            set->setTexture(1,g.lut.get(),RenderTextureLayout::SHADER_READ);
            commands->setFramebuffer(g.framebuffer.get());
            commands->setViewports(RenderViewport(0,0,float(state.width),float(state.height),0,1));
            commands->setScissors(RenderRect(0,0,int32_t(state.width),int32_t(state.height)));
            commands->setGraphicsPipelineLayout(g.layout.get());commands->setPipeline(g.pipeline.get());
            commands->setGraphicsDescriptorSet(set.get(),0);
            commands->drawInstanced(3,1,0,0);
            c->endActiveRenderPass();
            source=checked<VulkanTexture>(g.target);
        }
    }
    commands->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(target,RenderTextureLayout::COPY_DEST));
    VkImageBlit blit{};blit.srcSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};blit.dstSubresource=blit.srcSubresource;
    blit.srcOffsets[1]={int32_t(state.width),int32_t(state.height),1};
    blit.dstOffsets[1]={int32_t(impl_->swap->getWidth()),int32_t(impl_->swap->getHeight()),1};
    if(present_letterbox().load(std::memory_order_relaxed)) {
        // native_aspect=letterbox: the frame keeps its own shape, centred; the bars are cleared black (the image's previous contents
        // are undefined after acquire).
        const int64_t sw=impl_->swap->getWidth(),sh=impl_->swap->getHeight(),fw=state.width,fh=state.height;
        int64_t w=sw,h=sh;
        if(fw*sh>fh*sw) h=std::max<int64_t>(1,(sw*fh+fw/2)/fw); else w=std::max<int64_t>(1,(sh*fw+fh/2)/fh);
        if(w!=sw||h!=sh) {
            const VkClearColorValue black{};const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
            vkCmdClearColorImage(c->vk,target->vk,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,&black,1,&range);
            VkMemoryBarrier order{VK_STRUCTURE_TYPE_MEMORY_BARRIER};order.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
            order.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier(c->vk,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,1,&order,0,nullptr,0,nullptr);
            blit.dstOffsets[0]={int32_t((sw-w)/2),int32_t((sh-h)/2),0};
            blit.dstOffsets[1]={int32_t((sw-w)/2+w),int32_t((sh-h)/2+h),1};
        }
    }
    // The blit reads the source as a transfer source, so transition it here: the last pass may have left the resolved colour in
    // shader-read layout (a GPU-only frame resolves for presentation), and a blit from the wrong layout presents black.
    commands->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(source,RenderTextureLayout::COPY_SOURCE));
    vkCmdBlitImage(c->vk,source->vk,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,target->vk,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&blit,VK_FILTER_NEAREST);
    commands->barriers(RenderBarrierStage::COPY,RenderTextureBarrier(target,RenderTextureLayout::PRESENT));
    check(vkEndCommandBuffer(c->vk),ErrorCode::recording,"Native present end");
    // All commands, not just transfer: the image's layout transition (the Plume barrier above) must chain to the acquire semaphore's wait, and
    // its source stage is not transfer - validation reported a write-after-read on the swapchain image after acquire.
    VkPipelineStageFlags stage=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};submit.waitSemaphoreCount=1;submit.pWaitSemaphores=&acquire->vk;submit.pWaitDstStageMask=&stage;
    submit.commandBufferCount=1;submit.pCommandBuffers=&c->vk;submit.signalSemaphoreCount=1;submit.pSignalSemaphores=&signal->vk;
    {std::lock_guard lock(*queue->queue->mutex);check(vkQueueSubmit(queue->queue->vk,1,&submit,f->vk),ErrorCode::submit,"Native present submit");}
    impl_->capture_frame(source,state.width,state.height);   // native_flicker_capture: what this blit read, after it in queue order
    {const uint64_t t=split_now_ns();g_split_build_ns.fetch_add(t-split_t,std::memory_order_relaxed);split_t=t;}
    if(state.pass_overlap) {
        // native_pass_overlap: the blit runs behind the frame's passes and the presenter goes on to the next frame. Its command list waits
        // with its fence; the two semaphores outlive it by a few presents (present_semaphores), since the presentation engine's wait on
        // `ready` is not fenced.
        RenderCommandSemaphore* wait=ready_semaphore;
        state.reap_in_flight();
        RenderSession::Impl::InFlight pass;
        pass.fence=std::move(fence);
        pass.keep.push_back(state.command_list_return(std::move(commands)));
        state.in_flight.push_back(std::move(pass));
        if(!impl_->swap->present(index,&wait,1)) throw Error(ErrorCode::submit,"Native swapchain present");
        state.present_semaphores.emplace_back(std::move(acquired),std::move(ready));
        while(state.present_semaphores.size()>4) {
            if(state.spare_present_semaphores.size()<8)state.spare_present_semaphores.push_back(std::move(state.present_semaphores.front()));
            state.present_semaphores.pop_front();
        }
    } else {
    auto result=vkWaitForFences(device->vk,1,&f->vk,VK_TRUE,5'000'000'000ULL);
    if(result==VK_TIMEOUT) std::_Exit(124);
    check(result,ErrorCode::submit,"Native present fence");
    check(vkResetFences(device->vk,1,&f->vk),ErrorCode::submit,"Native present fence reset");
    state.spare_fence=std::move(fence);
    RenderCommandSemaphore* wait=ready_semaphore;
    if(!impl_->swap->present(index,&wait,1)) throw Error(ErrorCode::submit,"Native swapchain present");
    {std::lock_guard lock(*queue->queue->mutex);check(vkQueueWaitIdle(queue->queue->vk),ErrorCode::submit,"Native presentation retirement");}
    }
    g_split_present_ns.fetch_add(split_now_ns()-split_t,std::memory_order_relaxed);
    g_split_presents.fetch_add(1,std::memory_order_relaxed);
    if(impl_->present_timing) {
        // The id the present above carried (Plume numbers them when the swapchain was created with present wait).
        {std::lock_guard lock(impl_->waiter.mutex);
         if(impl_->waiter.pending.size()<8)impl_->waiter.pending.push_back({chain->vk,chain->currentPresentId,window_start_ns});}
        impl_->waiter.cv.notify_all();
    }
    state.execution.presented(state.resolved?state.resolved_id:state.color_id,state.frame);
    if(!impl_->marker.empty()) {
        uint64_t takeover_first=state.first_draw,takeover_last=state.last_draw;
        if(const char* full=std::getenv("THPS_NATIVE_TAKEOVER_FULL_FRAME");full && std::string_view(full)=="1") {
            if(!state.title_graph.matches(state.frame,state.first_draw,state.last_draw,
                                           state.completed,state.width,state.height))
                throw Error(ErrorCode::invalid_input,"Full-frame takeover requires the complete validated title graph");
            takeover_first=state.title_graph.first_scene;
            takeover_last=state.title_graph.last_ui;
        }
        auto pending=impl_->marker;pending+=".pending";
        {std::ofstream out(pending,std::ios::trunc);out<<takeover_first<<' '<<takeover_last<<' '<<state.suppress_preceding_clear<<' '<<state.frame<<'\n';if(!out) throw Error(ErrorCode::submit,"Native takeover marker write");}
        std::filesystem::rename(pending,impl_->marker);
    }
    if(auto sink=presentation_line_sink()) {
        char line[192];
        const int n=std::snprintf(line,sizeof line,"native Vulkan presentation: width=%u height=%u frame=%ux%u swapchain=true takeover=%s submissions=%llu\n",impl_->swap->getWidth(),impl_->swap->getHeight(),state.width,state.height,impl_->marker.empty()?"false":"true",static_cast<unsigned long long>(state.completed));
        if(n>0)sink(line,std::min<std::size_t>(std::size_t(n),sizeof line-1));
    } else {
        std::fprintf(stdout,"native Vulkan presentation: width=%u height=%u frame=%ux%u swapchain=true takeover=%s submissions=%llu\n",impl_->swap->getWidth(),impl_->swap->getHeight(),state.width,state.height,impl_->marker.empty()?"false":"true",static_cast<unsigned long long>(state.completed));std::fflush(stdout);
    }
#endif
}
void RenderSession::present_window(uint32_t hold_milliseconds) {
    if(hold_milliseconds>5000) throw Error(ErrorCode::invalid_input,"Native presentation hold exceeds bound");
    impl_->retire_in_flight();
    WindowPresenter presenter(*this);
    presenter.present();
    std::this_thread::sleep_for(std::chrono::milliseconds(hold_milliseconds));
}
}
namespace thps::native_renderer {
bool DeviceLost() noexcept { return g_device_lost.load(std::memory_order_relaxed); }
}  // namespace thps::native_renderer
