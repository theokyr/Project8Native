#pragma once
#include <atomic>
#include "draw_packet.h"
#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
namespace plume { struct RenderTexture; }
namespace thps::native_renderer {
class WindowPresenter;
enum class ExecutionRole { scene,postfx,ui,ui_copy,presentation_gamma };
enum class DepthResolveMode : uint32_t { minimum=0, sample_zero_d24=1, fog_sample_one_d24=2 };
enum class ErrorCode { invalid_input, unsupported, creation, recording, submit, timeout, device_lost, readback, backpressure, closed };
struct Error : std::runtime_error {
    ErrorCode code;
    Error(ErrorCode c, const char* message) : std::runtime_error(message), code(c) {}
    Error(ErrorCode c, const std::string& message) : std::runtime_error(message), code(c) {}
};
struct Image {
    uint32_t width, height;
    std::vector<uint8_t> rgba; // Resolved RGBA8, one value per pixel.
    std::vector<float> depth; // Pixel-major, then sample-major D32 values.
    std::vector<uint8_t> sample_rgba; // Same ordering; populated for MSAA.
    uint32_t samples=1;
};
// Resolved RGBA8 images only. The graph must prove any guest sample invariance
// before expressing a multisample target write as one of these copies.
struct PostfxTargetCopy {
    uint64_t source=0;
    std::array<uint32_t,4> source_rect{}; // Left, top, right, bottom; exclusive end.
    std::array<uint32_t,2> destination{}; // Destination x, y.
    bool operator==(const PostfxTargetCopy&) const=default;
};
struct RenderSessionOptions {
    bool profile=false;
    bool pipeline_cache=true;
    // Measurement (native_texture_create_trace): name each distinct texture the backend creates instead of reusing. The backend has no cvar dependency; the presenter sets it.
    bool texture_create_trace=false;
    // Measurement (native_pair_textures): for each shader pair, the first time it is drawn, the hashes of the texture payloads it binds - so a family can be found by
    // the texture it is known to sample. Off by default: the hash covers a texture's whole payload, which is megabytes a bind, so it must never run in a normal frame.
    bool pair_texture_trace=false;
    // The application's own native window (X11 window id on Linux) to present into. Non-null: the presenter creates no window of its own, so the title has exactly one window, with the
    // SDK's title bar and focus. Null: nothing to present into - refused unless allow_own_window is set, because a run that silently opened a second window looked exactly like a healthy
    // run in the log (run trace2, 2026-10-20: two windows, a 1280x720 swapchain of its own, and no line saying so).
    void* native_window=nullptr;
    // A Wayland application window (the SDK's SDL window on the wayland video driver): its wl_display and wl_surface, and how to read its size in pixels
    // (a Wayland surface has none to query). Set instead of native_window; the presenter then makes a VK_KHR_wayland_surface and opens no X display.
    void* wayland_display=nullptr;
    void* wayland_surface=nullptr;
    void (*window_size)(void* context,uint32_t* width,uint32_t* height)=nullptr;
    void* window_size_context=nullptr;
    // macOS: native_window is the application's NSWindow and this its CAMetalLayer (the SDK's SDL Metal view); the presenter makes a
    // VK_EXT_metal_surface on the layer through MoltenVK.
    void* metal_layer=nullptr;
    // Whether the presenter may open a window of its own when there is no application window: a tool window, never a player's or a test run's. native_own_window, off by default.
    bool allow_own_window=false;
    // Fault injection (native_inject_pass_failure): every Nth pass throws after command recording, as a real recording failure does, so the
    // session's recovery is exercised on a live run. 0 is off.
    uint32_t inject_failure_every=0;
    // Measurement (native_gpu_draw_profile): every pass of each frame whose id is a multiple of this records a GPU timestamp after each draw
    // and the draw's samples passed (an occlusion query), and appends one line a draw to gpu_draw_profile_file
    // (recomp/tools/gpu_draw_profile_report.py). Answers where the GPU time goes and how much each draw overdraws. 0 is off.
    uint32_t gpu_draw_profile_every=0;
    std::string gpu_draw_profile_file;
    // Measurement (native_batch_gpu_time_file): a timestamp before and after each submission batch (begin_submit_batch), read once the
    // batch completes; one line a batch: sequence, GPU microseconds, command buffers, the host's submit time in ms. Empty: off.
    std::string batch_gpu_time_file;
    // native_pass_overlap: a pass that reads nothing back is left running while the next pass is recorded (RenderSession::Impl::InFlight).
    bool pass_overlap=false;
    // native_chain_one_recording: in a submission batch (the ordered postfx chain), the passes and resolves that join it are recorded into one
    // command buffer, ended at the batch's flush, instead of one each. Needs pass_overlap.
    bool chain_one_recording=false;
    // native_pool_retained_targets: a frame's retained single-sample targets (the postfx chain's resolves and stage outputs) go back to the
    // shape pool at retire_frame instead of being destroyed, so the next frame's chain does not create them again.
    bool pool_retained_targets=false;
    // native_translated_set_cache: translated draws share cached descriptor sets with dynamic buffer offsets (RenderSession::Impl).
    bool translated_set_cache=false;
    // native_translated_sets_persistent: translated sets whose every resource has a session owner are kept across passes (keyed by the
    // owners' serials), not rebuilt every pass. Needs translated_set_cache.
    bool translated_sets_persistent=false;
    // native_descriptor_pool_reset: persistent sets from pools without FREE_DESCRIPTOR_SET, each reset as a whole once its sets are all released.
    uint32_t descriptor_pool_reset=0;
    // native_descriptor_pool_reserve: persistent FREE pools made ahead in load-screen passes.
    uint32_t descriptor_pool_reserve=0;
    // native_translated_pool_reserve: per-pass translated pools made ahead in load-screen passes (count, and the floor of their size).
    uint32_t translated_pool_reserve=0,translated_pool_reserve_sets=0;
    // native_translated_binding_memo: a translated draw's bind-loop result kept across frames for its binding signature. Needs the above.
    bool translated_binding_memo=false;
    // native_translated_lean_path: a translated draw whose binding memo keeps a valid set and whose pipeline is known takes a short preparation
    // (no family classification, layout or descriptor capture). Needs the above.
    bool translated_lean_path=false;
    // native_lean_block_reuse: a lean draw whose system, bool/loop or fetch block equals the pass's previous one binds that copy.
    bool lean_block_reuse=false;
    // native_lean_resident_memory: a lean draw's guest memory with an identity is copied once into a resident region of the translated ring and
    // bound there in later frames.
    bool lean_resident_memory=false;
    // native_lean_resident_indices: the same for a lean draw's expanded indices, bound from the ring's buffer as the index buffer.
    bool lean_resident_indices=false;
    // native_index_resident_slot (with lean_resident_indices): the resident index copy is found through the shared decode, not a map; 2 verifies.
    uint32_t index_resident_slot=0;
    // native_fetch_resident (with lean_resident_memory): a lean draw's shared fetch block (native_shared_fetch_block) is bound from a resident
    // copy the block's slot names, and a draw without shader_controls binds one zero bool/loop block; 2 verifies every hit.
    uint32_t fetch_resident=0;
    // native_template_fetch_blocks (with lean_resident_memory): the draw templates' shared fetch blocks are bound from native_fetch_resident's
    // resident copies (without its zero bool/loop block, and without turning native_shared_fetch_block on); 2 verifies (today's ring copy draws).
    uint32_t template_fetch=0;
    // native_resident_table (with lean_resident_memory): the resident regions' identity lookups in flat open-addressed tables, not
    // std::unordered_map; 2 keeps both, compares every lookup and binds the map's answer.
    uint32_t resident_table=0;
    // native_block_prefetch: the draw loop prefetches every line of the blocks a translated draw copies (not only the first), this many
    // packets ahead (0 off, at most 3).
    uint32_t block_prefetch=0;
    // native_lean_memo_summary: a binding memo keeps its texture and cascade counts, and a lean draw whose memo binds no cascade skips the
    // per-texture walks (the plan's validity loop, the commit's counter loop, the look-ahead's entry prefetches) outside its resident
    // refresh pass; 2 also walks and compares the counts.
    uint32_t lean_memo_summary=0;
    // native_lean_prefetch_fit: the draw loop's look-ahead fetches every line of the memo and its set-use cell (both read by the lean
    // commit), and not the texture-binding list or the resident-hit guest memory a memo-planned lean draw never reads. Hints only.
    bool lean_prefetch_fit=false;
    // native_lean_untextured: translated draws that bind no texture (depth and shadow-caster passes) take the binding memo and the lean path too.
    bool lean_untextured=false;
    // native_memo_precise_invalidation: an evicted resident texture invalidates the binding memos that bind it, not every memo.
    bool memo_precise_invalidation=false;
    // native_persistent_cascades: the two shadow cascades are session images (one per cascade, kept across frames with a serial), so the
    // translated shadow receivers that sample them can keep their sets, binding memos and the lean path.
    bool persistent_cascades=false;
    // native_lean_lazy_last_use: a lean draw refreshes its memo's resident textures' last use once every 16 passes, not at every draw.
    bool lean_lazy_last_use=false;
    // native_arena_lean_reserve: a pass arena reserves only the indices of the translated packets the lean path will take.
    bool arena_lean_reserve=false;
    // native_target_pool: the presenter's render targets are created in a VMA pool that keeps a block (not freed when it empties).
    bool target_pool=false;
    // native_parallel_lean: pass helpers that plan the lean draws in parallel before the preparation loop (0: planned in the loop).
    uint32_t parallel_lean_helpers=0;
    // native_pass_scratch_reuse: a pass's per-draw tables (compact entries, plans, entry and skip lists, the ledger's draw lists) are kept
    // across passes and cleared, not allocated afresh every pass.
    bool pass_scratch_reuse=false;
    // native_resident_guest_memory: translated packets with a guest-memory identity are bound from a resident ring (needs the set cache).
    bool resident_guest_memory=false;
    // native_index16: a draw whose indices fit 16 bits uploads and binds them as 16-bit.
    bool index16=false;
    // native_arena_host_memory: the pass's upload arena is allocated in system memory instead of the device-local BAR window.
    bool arena_host_memory=false;
    // native_parallel_validate: helper threads that run each packet's validation alongside the presenter (0: serial).
    uint32_t parallel_validate_helpers=0;
    // native_parallel_arena: helper threads that do the pass's packet-owned upload copies after recording (0: copied in each draw's turn).
    uint32_t parallel_arena_helpers=0;
    // native_texture_dormant (transition-textures-2026-10-30.md): a resident texture image idle past the limit is kept, unpinned, under a weak
    // reference to its snapshot payload instead of destroyed; the same payload bound again while the snapshot lives revives it (no create,
    // upload or copy). 0 off, 1 on, 2 on and every revival checks the payload's hash against the one taken when the image went dormant.
    uint32_t texture_dormant=0;
    // native_texture_dormant_mb: the dormant images' byte budget (payload bytes); past it the longest-dormant go.
    uint32_t texture_dormant_mb=256;
    // native_payload_array_cache: snapshot-less textures a translated program samples as 2D arrays (the 1x1 null images among them) are kept in the
    // content-keyed payload cache too, under a key that carries the array view, instead of created, uploaded and destroyed every pass.
    bool payload_array_cache=false;
    // native_texture_upload_batch: a pass's new images are transitioned in one barrier each way and each image's levels copied in one call.
    bool texture_upload_batch=false;
    // native_texture_upload_helper (last-mile-2026-10-30.md): a helper thread copies each new image's payload into its staging buffer and
    // records its barriers and copy into its own command buffer, submitted ahead of the pass's. 0 off, 1 on, 2 on and every copy checks the
    // payload's hash against the one taken at the bind.
    uint32_t texture_upload_helper=0;
    // native_memo_preclear (entry-loss round, 2026-11-05): the translated binding memo table is cleared during a load screen (a pass of under
    // 64 packets after >= 1 s with no pass of 64+) once it holds at least this many memos, instead of at its 16,384 cap inside a level
    // entry's first present; every clear (the cap's too) hands the old table to a nice-19 thread to destroy. 0 off.
    uint32_t memo_preclear=0;
    // native_texture_block_pool (entry-loss round, 2026-11-05): scene texture images come from a VMA pool that keeps this many blocks
    // allocated from the session's start, so a level entry's new images do not make (and a level change does not free) device memory
    // blocks. 0 off (the default heap).
    uint32_t texture_block_pool=0;
    // native_texture_preupload (entry first-sight round, 2026-11-06): the textures native_texture_preconvert's replay prepares during a load
    // screen are offered here (offer_texture_preupload); in load-screen passes (under 64 packets, no pass of 64+ for 250 ms) the presenter makes
    // and uploads up to this many of their images a pass (the helper uploads them, as a bind's new image), held apart under the payload's
    // identity (a weak reference, so the CPU cache is not pinned) until a draw binds that payload: the bind then takes the image as its
    // resident image instead of creating and uploading it. Needs native_texture_upload_helper. 0 off.
    uint32_t texture_preupload=0;
    // native_texture_preupload_mb: the held (not yet bound) images' payload budget; native_texture_preupload_keep_ms: how long after the last
    // upload unbound images are kept.
    uint32_t texture_preupload_mb=128,texture_preupload_keep_ms=5000;
    // native_template_presenter_state (design B1, abstract-pipeline-coherence-2026-10-29.md section 14): the lean plan of a draw template's
    // packet takes its binding memo and pipeline bundle from the template's presenter state when its stamps still hold, and (1, 2) binds the
    // template's resident system block. 0 off, 1 on, 2 verify (today's path draws; the state's memo, bundle and resident bytes are compared
    // with it), 3 the lookups only (no resident system blocks).
    uint32_t template_presenter_state=0;
    // native_sweep_candidates (losing-frames-2026-10-30.md): the per-pass session sweeps (the resident and payload idle scans, persistent-set
    // retirement) walk only the entries a periodic full scan found old enough to go before the next full scan, and the dormant expiry scan
    // runs every fourth sweep (always when the dormant budget is exceeded). The same entries go at the same sweeps. 0 off, 1 on, 2 on and
    // every sweep also runs today's full scan and counts (and removes) anything the candidate pass missed.
    uint32_t sweep_candidates=0;
    // native_pipeline_prewarm (losing-frames-2026-10-30.md section 9): every pipeline the presenter creates is appended to
    // pipeline_prewarm_file; a later session re-creates the file's pipelines on a nice-19 thread at session start, and a miss of the presenter's
    // own cache takes a ready one whose key (every creation input) and layout kind are equal. 0 off, 1 on, 2 verify (record and replay, but every
    // miss still creates its pipeline as today; the prewarmed shader words are compared with the draw's).
    uint32_t pipeline_prewarm=0;
    std::string pipeline_prewarm_file;
    // Threads that re-create the file's pipelines at session start: 1 in a game session; the pipeline cook (thps_p8_pipeline_cook) uses
    // the machine's cores, since nothing else runs then.
    uint32_t pipeline_prewarm_threads=1;
    // native_vk_pipeline_cache (pipeline-stall round, 2026-11-03): a VkPipelineCache every pipeline goes through, loaded from
    // vk_pipeline_cache_file at session start and saved back by a nice-19 thread when it grew (and at session end). The driver checks the
    // file's header (vendor, device, cache UUID) and ignores data it cannot use, so a pipeline is the one the driver would make anyway.
    // 0 off, 1 on.
    uint32_t vk_pipeline_cache=0;
    std::string vk_pipeline_cache_file;
    // native_seed_dir (seed round, 2026-11-04): a pipeline cache shipped with the stage, loaded read-only when vk_pipeline_cache_file does
    // not exist yet (a fresh player). Its header must name this device and driver (vendor, device, pipelineCacheUUID), else it is ignored and
    // logged once. The first save writes the player's own file. Empty: none.
    std::string vk_pipeline_cache_seed_file;
    // native_pipeline_slow_log_us (measurement): a pipeline creation taking at least this long logs its wall / thread CPU time, major faults,
    // block reads and context switches with its shaders' digests. 0 off.
    uint32_t pipeline_slow_log_us=0;
    // native_parallel_record (losing-frames-2026-10-30.md section 10): a pass of 512+ packets records its draws into Vulkan secondary command
    // buffers in contiguous chunks (two per recording thread) on the pass helpers and the presenter, executed in draw order from the primary
    // inside a render pass begun for secondary contents. 0 off, 1 on, 2 verify (the loop records as today; the chunks are recorded too, never
    // executed, and what each draw sees bound is compared with the loop's).
    uint32_t parallel_record=0;
    // native_ring_copy_async (presenter-parallelism round, 2026-11-02): a lean draw's block copies into its own ring reservation are recorded in
    // the commit and run on the pass helpers, handed over every ring_copy_batch packets while the presenter goes on with the loop, and joined
    // before the record chunks start. 0 off, 1 on, 2 on and every 8th copy's destination is compared with its source after the join.
    uint32_t ring_copy_async=0;
    uint32_t ring_copy_batch=128;
    // native_lean_pre (lean-commit round, 2026-11-02): the packet-only part of each lean commit made on the pass helpers with the plans;
    // 0 off, 1 on, 2 verify (remade in the commit and compared; the remade one used).
    uint32_t lean_pre=0;
    // native_index_heap (presenter serial-work round 2): MB of the translated ring buffer given to the decodes' GPU index copies, written by the
    // decoding thread; a lean draw whose indices are a view of its decode binds that copy instead of copying the view into the pass arena.
    // 0 off. index_heap_verify: every Nth bound copy is compared with the view's bytes (0 off).
    uint32_t index_heap_mb=0;
    uint32_t index_heap_verify=0;
    // native_block_heap (presenter serial-work round 3): MB of the translated ring buffer given to the packets' guest blocks, written by the
    // converting thread; a lean draw binds them in place instead of copying them into the ring. 0 off. block_heap_verify: every Nth eligible
    // draw's in-place blocks are compared with the copy, and the copy is bound (0 off).
    uint32_t block_heap_mb=0;
    uint32_t block_heap_verify=0;
    // native_record_defer_join: a parallel-recorded pass inside a shared batch recording leaves its chunks running: its render pass (begin,
    // execute the chunks, end) is a primary of its own in the batch, recorded at the batch's flush, so the presenter does not wait mid-pass.
    bool record_defer_join=false;
};
// native_template_presenter_state: the table of per-template presenter states (DrawPacket::template_state). A draw template takes an index when
// its first persistent packet is made and returns it when it is destroyed; 0 when the table is full. Thread-safe; the state itself is the
// presenter's (plume_backend.cpp).
uint32_t acquire_template_presenter_state() noexcept;
void release_template_presenter_state(uint32_t index) noexcept;
// native_texture_preupload: whether a session with the lever on is open (an offer is dropped otherwise), and the offer itself (any thread). Each
// texture carries its payload as the draw's packet will (shared_rgba: the snapshot's shared payload, or its own bytes by an aliasing reference)
// and the image's metadata; the payload pointer is the identity a later bind matches.
bool texture_preupload_wanted() noexcept;
void offer_texture_preupload(std::vector<TexturePacket> textures);
// Cumulative host-clock costs; fence waits are host waiting, not GPU timestamps.
// Collection is opt-in and does not include archive IO or window presentation.
struct RenderPerformance {
    uint64_t passes=0,draws=0,shader_creations=0,layout_creations=0,pipeline_creations=0,fence_waits=0;
    uint64_t pass_ns=0,shader_creation_ns=0,layout_creation_ns=0,pipeline_creation_ns=0,fence_wait_ns=0;
    // Disjoint outcomes per draw: reused, retained miss, or uncached fallback.
    uint64_t pipeline_cache_hits=0,pipeline_cache_misses=0,pipeline_cache_bypasses=0;
    uint64_t pipeline_cache_entries=0,pipeline_cache_key_bytes=0;
    // Draws that read shadow cascades while the frame had not produced both. They are skipped before any attachment is read and counted.
    uint64_t draws_skipped_shadow=0;
    // The same count by how many cascades the frame had when the draw was skipped: none, one, three or more.
    std::array<uint64_t,3> skipped_by_cascades{};
    // Where a pass's time goes (profile only), nanoseconds summed over passes: the packets' vertex/index/constant buffers, texture image creation,
    // texture bytes into the upload buffers, descriptor sets, pipeline selection, the pass setup (framebuffer, ledger), the texture copy commands, draw
    // recording, the end of recording and submit, the readback, and the teardown of the pass's objects. The fence wait is fence_wait_ns.
    // t_validate is the pass's validation and admission of its packets; t_targets what follows until the first packet: the command list and fence, the
    // color/depth/resolve targets when the shape changed, and the initial-attachment uploads.
    uint64_t t_buffers=0,t_texture_create=0,t_texture_upload=0,t_descriptors=0,t_pipeline=0,t_setup=0,t_copy_cmds=0,t_record=0,t_submit=0,
        t_readback=0,t_teardown=0,t_validate=0,t_targets=0;
    uint64_t textures_created=0,texture_bytes=0,texture_bindings=0,vertex_bytes=0,texture_resident_hits=0;
    uint64_t t_classify=0,t_declared=0,t_arena_copy=0,t_lean=0;   // ...; the arena's deferred copies at the pass's end (native_parallel_arena)   // the buffers phase's first parts: the draw's family tests, then its declared-pair lookup
    uint64_t block_bytes=0;   // a translated draw's guest blocks (system, constants, bool/loop, fetch, guest memory) copied into the arena or the ring
    uint64_t lean_blocks_reused=0;   // native_lean_block_reuse: blocks a lean draw bound from an identical earlier draw's copy
    // native_translated_set_cache: translated draws whose set this pass already had, and those that allocated and wrote one.
    uint64_t translated_set_hits=0,translated_set_misses=0;};
// native_descriptor_trace (descriptor-path diagnostic, 2026-11-08): the presenter's descriptor work by part - descriptor pool creation, set
// allocation, descriptor writes, image view creation, scene image creation - as time, minor faults (getrusage around each call, only while
// the trace is on) and calls, run totals read by the present timings.
struct DescriptorTrace {
    enum Part {pool=0,alloc=1,update=2,view=3,image=4,block=5,parts=6};   // block: the whole persistent-set miss path (its pool / alloc / update included)
    std::atomic<uint64_t> ns[parts]{},faults[parts]{},calls[parts]{};
};
DescriptorTrace& descriptor_trace();
bool& descriptor_trace_setting();
// native_corun_idle bit 4 (diagnostic, scoping note section 51): every scene draw is recorded with an index count of 0 (the GPU draws nothing).
bool& corun_zero_draws_setting();
// native_present_mode (window-stalls lever 2, evidence only): 0 FIFO (the default, unchanged), 1 MAILBOX on the same images when the surface
// supports it (else FIFO, logged).
uint32_t& present_mode_setting();
// native_async_measure_io: where WindowPresenter::present writes its per-present "native Vulkan presentation" line. Null (the default):
// stdout with an fflush, as before; the runtime sets its background writer when the switch is on.
using PresentationLineSink=void(*)(const char* line,std::size_t size);
PresentationLineSink& presentation_line_sink();
// One shader pair among the draws a pass skipped for lack of both cascades, with its texture count and how many draws it was.
struct SkippedShadowDraw {uint64_t vertex=0,pixel=0;uint32_t textures=0,count=0;};
// Exclusive process-local Vulkan ownership while Plume uses global dispatch.
// Construct, submit and destroy on one thread. No concurrent SDK GPU execution.
class RenderSession {
public:
    explicit RenderSession(RenderSessionOptions options={});
    ~RenderSession();
    RenderSession(const RenderSession&)=delete;
    RenderSession& operator=(const RenderSession&)=delete;
    // Continuation omits initial bytes and loads the last completed GPU targets.
    Image render_pass(PacketRefs packets, bool continue_attachments=false);
    // The A/B switch for an experiment under measurement (native_ab_alternate flips it per present): code under test consults it beside its
    // own option. On unless something turns it off.
    void set_experiment(bool on);
    // native_pipeline_prewarm's progress (the pipeline cook, thps_p8_pipeline_cook, waits on it): the file's pipelines kept, made and
    // refused so far, and whether the replay is over. All zero / not active when the session has no prewarm.
    struct PipelinePrewarmProgress {uint64_t loaded=0,rejected=0,created=0,failed=0;bool active=false,done=false;};
    PipelinePrewarmProgress pipeline_prewarm_progress() const;
    // The Vulkan device this session renders with (the pipeline cook's receipt; pipelineCacheUUID decides whether a VkPipelineCache
    // file is this device's).
    struct DeviceIdentity {uint32_t api_version=0,driver_version=0,vendor_id=0,device_id=0;std::array<uint8_t,16> cache_uuid{};std::string name;};
    DeviceIdentity device_identity() const;
    // native_stream_tail_pass_helpers: calls body(i) for i in [0, helpers + 1) on the pass helpers and the calling thread (the presenter, between
    // passes) and returns once every call is done. False when the session has no pass helpers. One caller at a time, as for every pass.
    bool run_on_pass_helpers(const std::function<void(std::size_t)>& body);
    // Whether one packet passes the packet's own validation and the backend's admission, without submitting anything. A pass throws for
    // the first packet it refuses and so refuses the whole frame; the caller that composes a frame from many draws uses this to drop
    // the draws it cannot render (and to say why) instead of losing every draw of the frame. The reason is filled when it is refused.
    // `first_draw` is the packet's place in its pass: a pass's first packet carries the attachments' initialisation, and every later one (the UI's) must not.
    static bool admits(const DrawPacket& packet, std::string* reason=nullptr, bool first_draw=true);
    // native_lean_binding_ids: give an admitted translated packet its interned binding id (on the converting thread); 0 when the switch is off.
    static void intern_lean_binding(DrawPacket& packet);
    // native_draw_templates: the binding and pipeline intern tables' current generations (binding << 32 | pipeline). A packet's ids name
    // the same signature while both are the ones it was interned under.
    static uint64_t lean_intern_generations() noexcept;
    static bool& lean_flags_setting();   // native_lean_flags
    // native_lean_intern_placeholders: a translated packet's small inline payloads (the 1x1 / cube null stand-ins, no snapshot) get one
    // process-wide immortal snapshot per exact byte content, so the lean path (which keys by snapshot) takes their draws.
    static bool& lean_intern_placeholders_setting();
    static bool is_interned_placeholder(const void* payload) noexcept;
    static bool& intern_fast_hash_setting();
    static bool& indices_by_reference_setting();   // native_indices_by_reference: a translated packet names its triangles in the shared decode
    static bool& arena_overlap_setting();
    static bool& shared_fetch_block_setting();
    static uint32_t& intern_memo_slots_setting();   // native_intern_memo_slots: the converters' per-thread intern memo size   // native_shared_fetch_block: a translated packet's fetch words as a shared block
    static void (*&helper_thread_start_setting())();   // run by each pass helper thread as it starts (the host's thread placement)   // native_arena_overlap: a pass's deferred arena copies run on the helpers during the record
    static bool& helpers_claim_join_setting();   // native_helpers_claim_join: a pass's parallel_for joins the chunks in progress only   // native_intern_fast_hash: the intern keys hashed eight bytes a step, not by std::hash
    static uint32_t& lean_records_setting();
    // native_shadow_preplan_skip: a shadow pass makes no lean pre-plan on the pass helpers.
    static bool& shadow_preplan_skip_setting();   // native_lean_records: 0 off, 1 lean draws record from a compact entry, 2 build both, compare, record the old
    // native_depth_history: a translated draw that samples the frame's depth before this frame has a snapshot of it (the water CF63C4DA/1E237FE2,
    // drawn before the fog) binds the previous frame's snapshot - the console's depth copy at that point is the last frame's - instead of being skipped.
    static bool& depth_history_setting();
    static uint32_t& lean_pipeline_ids_setting();   // native_lean_pipeline_ids: 0 off, 1 use the ids, 2 use them and check each against the full lookup
    static uint32_t& lean_binding_ids_setting();   // 0 off, 1 use the ids, 2 use them and check each against the full memo match
    // Same submission, **no CPU readback**: the target stays on the GPU and the returned Image has no pixels. Presenting
    // does not need them - only a capture does - and `render_pass` resolves RGBA8 to the CPU on every call, which is a
    // GPU-to-CPU copy and a stall per frame. Use this for the frame, and `render_pass` when a mark wants pixels.
    Image render_pass_gpu_only(PacketRefs packets, bool continue_attachments=false);
    // Diagnostic: copy a completed single-sample shadow depth target to host.
    Image render_shadow_pass_with_depth_readback(PacketRefs packets);
    Image render_pass_for_postfx(PacketRefs packets, uint64_t retained_key,
                                 bool readback=false, bool continue_attachments=false);
    // A native resolve: the title copies a region of a render target into a texture named by a guest address (the pedestrian inset resolves its 520x292 pass
    // into the texture its UI quad then samples). The pass was rendered and retained under pass_key; this blits its region into the native texture registered
    // for `guest_address`, and any packet whose texture carries that address samples it. Must be called before the pass that samples it. False when there is no
    // retained pass for the key.
    // `scale`: the source rectangle is stretched over the whole destination (linear) instead of copied 1:1 and clipped - a resolve out of a
    // target rendered at another resolution than the title's (the frame, for the ordered postfx chain).
    bool resolve_region(std::uint32_t guest_address, std::uint32_t width, std::uint32_t height, std::array<std::int32_t, 4> source_rect,
                        std::uint64_t pass_key, bool scale=false);
    // A resolve out of the *next* pass's output, recorded at the end of that pass's own command list (no submission of its own): what resolve_region
    // does for a retained pass, for the pass about to be rendered. drop_queued_resolves discards any a refused pass left behind.
    void queue_resolve(std::uint32_t guest_address, std::uint32_t width, std::uint32_t height, std::array<std::int32_t, 4> source_rect,
                       bool scale=false);
    void drop_queued_resolves();
    // A submission batch (the ordered postfx chain): between begin and end, passes that read nothing back and native resolves are recorded
    // as usual but submitted together at end (one vkQueueSubmit, one fence) instead of one submission and one fence each. Anything that
    // must wait or submits otherwise flushes the batch first, so queue order is unchanged.
    void begin_submit_batch();
    void end_submit_batch();
    // Whether a native texture exists for a resolve destination, so a packet that samples one can be dropped until it does.
    bool has_resolve_target(std::uint32_t guest_address) const;
    // The native texture a resolve wrote, read back to host: the check that a resolve actually copied the pass.
    Image read_resolve_target(std::uint32_t guest_address);
    // Diagnostic: the exposure pass's 1x1 history as it stands (the target the next frame's exposure pass reads), read back; empty when none.
    Image read_exposure_history();
    // Measurement: shadow cascade `index` of the last frame (0 is the one fetch 14 samples) as a grey image, near white to far black,
    // normalised to the depth range it holds. Empty when the frame had no such cascade.
    Image read_shadow_cascade(std::size_t index);
    // native_clothing_bind_log: after a burst present's passes, for each clothing receiver draw recorded since the last call: the ring bytes
    // its blocks were read from against the packet's, its set's contents against those when it was recorded, and every bound image's GPU
    // bytes against its payload (a mismatching image is written into `dir`). One stderr line a draw.
    void check_clothing_binds(const std::string& dir);
    // Complete a scene prefix and retain its sample0 D24 depth for one fog draw.
    Image render_pass_for_fog(PacketRefs packets,uint64_t fog_order,
                              uint64_t resolve_order=0,bool readback=false);
    // native_inset_fog_depth: hand back the depth snapshot render_pass_for_fog made for a pass other than the frame's (the ped-cam inset's,
    // 520x292), so the frame's own split can make its snapshot and the frame's early depth samplers still read the previous frame's.
    // set_fog_depth_aside: before such a pass, the frame's snapshot (if one exists) is moved aside; release_fog_depth puts it back.
    void set_fog_depth_aside();
    void release_fog_depth();
    // Render one postfx stage. Later stages sample the preceding stage's color
    // target directly; only the final stage crosses back to host memory.
    Image render_postfx_stage(const DrawPacket& packet, bool link_previous, bool final_readback,
                              bool continue_target=false);
    void retain_postfx_target(uint64_t key);
    void promote_postfx_target(uint64_t key);
    void retain_resolved_target(uint64_t key);
    void retain_resolved_depth(uint64_t key);
    Image render_postfx_stage_from(const DrawPacket& packet, uint64_t source_key,
                                   bool final_readback, bool continue_target=false);
    // Resume one retained target while sampling another retained target.
    Image render_postfx_stage_from_on(const DrawPacket& packet, uint64_t source_key,
                                      uint64_t target_key, bool final_readback);
    Image render_postfx_stage_from_two(const DrawPacket& packet, uint64_t source_key,
                                       uint64_t second_source_key, bool final_readback);
    struct ExposureResult {Image image;bool native_history=false,discontinuity_seed=false,priming=false;};
    // Retain this completed exposure for current-frame cutoff and next-frame
    // history. Native startup primes an unpresented frame with an authored zero;
    // legacy diagnostic packets may still opt into captured seeds.
    ExposureResult render_exposure_stage(const DrawPacket& packet,uint64_t source_key,bool readback);
    // CPU graph sources name immutable completed outputs. A target load copies
    // its prior version, then ordered overlays, without changing retained inputs.
    // At most 4096 overlays; nonempty overlays require a complete target load.
    Image render_postfx_node(DrawPacket packet,std::array<uint64_t,2> sources,
                             uint64_t target_load,bool readback,
                             std::span<const PostfxTargetCopy> overlays={});
    // Resume a retained color target while sampling two other retained targets.
    // Used for the retail full-resolution postfx ping-pong edge.
    Image render_postfx_stage_from_two_on(const DrawPacket& packet, uint64_t source_key,
                                          uint64_t second_source_key, uint64_t target_key,
                                          bool final_readback);
    // Seed a new target from retained single-sample color, then execute later
    // draws in the same pass. This preserves the retail postfx-to-MSAA UI edge.
    // `retain_key` (non-zero): the pass's target is retained under that key afterwards, like render_pass_for_postfx, so a later pass or resolve
    // can read it (the ordered postfx chain's RT0 segments).
    Image render_pass_from_postfx(PacketRefs packets, uint64_t source_key,
                                  bool final_readback=true, uint64_t retain_key=0);
    // The packets drawn over a copy of a retained target (render_pass_for_postfx's, same size as the packets): the ordered postfx chain's
    // passes into RT0, which continue the frame after the chain's own passes have used the session's targets. `retain_key` as above.
    Image render_pass_loaded(PacketRefs packets, uint64_t load_key, bool readback, uint64_t retain_key=0);
    uint64_t completed_submissions() const;
    uint64_t target_generations() const; // Changes only when target storage is recreated.
    RenderPerformance performance() const;
    // The shadow cascades the frame holds now (width, height each), in the order they were produced; the draws the last pass skipped for
    // lack of both. Diagnostics: they say why a frame's ground, which samples both cascades, was not drawn.
    std::vector<std::array<uint32_t,2>> shadow_cascade_sizes() const;
    std::vector<SkippedShadowDraw> last_pass_skipped_shadow_draws() const;
    void begin_title_execution(std::span<DrawPacket> scene,std::span<DrawPacket> postfx,std::span<DrawPacket> ui);
    void derive_title_execution(DrawPacket& packet,ExecutionRole role);
    std::string completed_title_execution() const;
    uint64_t presented_title_submission(uint64_t frame) const;
    bool exposure_priming_required() const;
    // Completed and sealed, but deliberately unpresented. Never suppression evidence.
    uint64_t primed_title_submission(uint64_t frame) const;
    // Drop frame-local render targets and links after presentation while
    // retaining the Vulkan device and command queue for the next title frame.
    void retire_frame();
    // Whether a pass that threw after command recording began left the session terminal: every later pass is refused until recover().
    bool failed() const;
    // Leave the terminal state. Waits for the device, drops the frame-local targets, links and the ledger the failed pass left half-built, and
    // starts clean; the device, queue, shaders and pipeline cache stay. The window needs a completed target, so the next pass that completes
    // supplies it. One refused draw used to freeze the window for the rest of the process (run 88), because nothing could clear the state.
    void recover();
    // Seal after the validated title graph's gamma submission completes.
    // Any later draw or retirement invalidates its presentation evidence.
    void complete_title_graph(uint64_t frame,uint64_t first_scene,
                              uint64_t last_ui,uint64_t gamma_order);
    void complete_postfx_graph(uint64_t frame,uint64_t first_scene,uint64_t last_postfx);
    // Present the completed native color target through an owned Vulkan swapchain.
    void present_window(uint32_t hold_milliseconds=1500);
private:
    friend class WindowPresenter;
    struct Impl;
    // Reads a 4-byte colour texture back to host, after the work in flight: read_resolve_target and read_exposure_history.
    Image read_back_rgba8(plume::RenderTexture* texture,std::uint32_t width,std::uint32_t height);
    Image render_pass_impl(PacketRefs, bool continue_attachments,
                           bool link_postfx, bool readback, bool resolve_for_postfx=false,
                           DepthResolveMode depth_resolve_mode=DepthResolveMode::minimum);
    std::unique_ptr<Impl> impl_;
};
// The display gamma ramp the title uploads (823C50B8): 256 16-bit entries per channel, R then G then B. WindowPresenter applies it to the
// presented frame when display_gamma_enabled() (native_display_gamma), as the console's display (and the emulated presenter) does.
void set_display_gamma_ramp(const std::array<std::uint16_t,768>& ramp);
bool& display_gamma_enabled();
// The same ramp on a host copy of a frame (RGBA8), so captures (marks, packs) show what the window shows. A no-op when it is off or unknown.
void apply_display_gamma(std::vector<std::uint8_t>& rgba);
// WindowPresenter::present's parts, summed in nanoseconds since start (window-stalls-2026-10-30.md): the XSync before the acquire, the
// vkAcquireNextImageKHR call(s), the blit's recording and vkQueueSubmit, and vkQueuePresentKHR (with the fence wait and queue idle on the
// non-overlap path). Always counted (four clock reads a present); native_window_timing writes them to present.csv.
struct WindowPresentSplit { uint64_t xsync_ns=0,acquire_ns=0,build_ns=0,present_ns=0,presents=0; };
WindowPresentSplit window_present_split() noexcept;
// native_vblank_display_lock: when requested before the WindowPresenter is created (and the device has VK_KHR_present_wait), the swapchain
// carries present ids and a waiter thread records, per present, the steady-clock start of the window step and when vkWaitForPresentKHR
// reported it shown. The presenter drains them with pop_present_timing.
struct PresentTimingSample { uint64_t present_ns=0,shown_ns=0; };
void request_present_timing(bool on) noexcept;
// native_present_ready_per_image: the semaphore each present waits on is the acquired image's own, not one of a ring of four presents' pairs
// (a ring reuse can signal a semaphore whose earlier present is still pending: VUID-vkQueueSubmit-pSignalSemaphores-00067). Set before
// the WindowPresenter is created.
void request_present_ready_per_image(bool on) noexcept;
// native_clothing_draw_log: one stderr line per skater-clothing receiver draw (pixel 737360ED) as a pass records it - hashes of its vertex
// bytes, constants, fetch words and textures, and the frame's cascades - so a dark burst frame can be told from its neighbours by its inputs.
void request_clothing_draw_log(bool on) noexcept;
void set_clothing_vertex_dump(const std::string& dir,bool window) noexcept;   // native_clothing_vertex_dump: a burst's clothing vertex bytes
// native_clothing_bind_log: the GPU side of the clothing receiver draws while the window is open (a report-pack burst; RenderSession::check_clothing_binds).
void request_clothing_bind_log(bool on) noexcept;
void set_clothing_bind_window(bool on) noexcept;
void set_clothing_bind_dump(const std::string& dir) noexcept;   // with the window: the casters' and receivers' vertex bytes into dir
void note_composing_present(uint64_t present) noexcept;   // the presenter's count while it composes (the burst files' present number)
bool pop_present_timing(PresentTimingSample& out) noexcept;
// Persistent native presentation owner. The window and swapchain remain alive
// while successive completed RenderSession targets are presented.
class WindowPresenter {
public:
    explicit WindowPresenter(RenderSession& session);
    ~WindowPresenter();
    WindowPresenter(const WindowPresenter&)=delete;
    WindowPresenter& operator=(const WindowPresenter&)=delete;
    void present();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
// One ordered submission with one initialization and one final readback.
// Draw inputs remain immutable for the duration of this synchronous call.
Image render_pass(std::span<const DrawPacket> packets);
Image render_dual_ui_fixture(std::span<const uint32_t> vertex_spirv, std::span<const uint32_t> pixel_spirv);
Image render_pass_fixture(std::span<const uint32_t> vertex_spirv, std::span<const uint32_t> pixel_spirv);
Image render_packet(const DrawPacket& packet);
Image render_ui_fixture(std::span<const uint32_t> vertex_spirv, std::span<const uint32_t> pixel_spirv, uint32_t samples=1);
Image render_msaa_attachment_fixture(std::span<const uint32_t> vertex_spirv, std::span<const uint32_t> pixel_spirv);
Image render_blend_fixture(std::span<const uint32_t> vertex_spirv, std::span<const uint32_t> pixel_spirv);
Image render_attachment_fixture(std::span<const uint32_t> vertex_spirv, std::span<const uint32_t> pixel_spirv);
Image render_bringup(std::span<const uint32_t> vertex_spirv, std::span<const uint32_t> pixel_spirv);
}
