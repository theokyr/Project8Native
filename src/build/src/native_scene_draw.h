// The native scene path for the player build: a title indexed draw that lands in render target 0 is read at the draw, from the
// guest's own device state, and prepared as the same scene packet the emulated oracle builds.
//
// This header is the seam between the draw hook (title_replacement_hooks.cpp) and the presenter (native_presenter_lifetime.cpp).
// Every entry point here runs on the guest thread at the draw, or on the presenter at a present, and none throws into the guest.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/ppc.h>

#include "native_renderer/draw_packet.h"

REXCVAR_DECLARE(bool, native_scene_probe);
REXCVAR_DECLARE(bool, native_scene_path);
REXCVAR_DECLARE(bool, native_shadow_passes);
REXCVAR_DECLARE(bool, native_shadow_empty_cascades);
REXCVAR_DECLARE(uint64_t, native_frame_trace);
REXCVAR_DECLARE(bool, native_clear_census);

namespace thps::native_scene_draw {

// The three guest emitters the constant and raster state is folded from (sub_823C1B28 dirty bank, sub_823C26D8 defaults,
// sub_823C1788 raster), and the window setter (sub_823B6618). Each runs on the guest's own call, then the original.
void ObserveDirty(std::uint32_t device, std::uint64_t dirty, std::uint32_t destination, std::uint32_t bank) noexcept;
void ObserveDefaults(std::uint32_t device, std::uint32_t metadata, std::uint32_t source) noexcept;
void ObserveRaster(std::uint32_t device, std::uint64_t dirty, std::uint32_t destination, std::uint32_t source) noexcept;
void ObserveWindow(std::uint32_t device, std::array<std::uint32_t, 4> bounds, std::uint32_t before) noexcept;
std::uint32_t WindowMode(std::uint32_t device) noexcept;
// The title's blend control word for the device's current raster (the text blend when the device is not observed).
std::uint32_t BlendControlFor(std::uint32_t device) noexcept;
// A report pack arms the draw dump: the next draw matching native_texture_dump_vs/_ps is written into `folder`.
void ArmDrawDump(const std::string& folder);
bool DrawDumpArmed();
std::string TakeDrawDumpArm();
// The title's RB_COLORCONTROL and RB_ALPHA_REF words for the device's current raster. False when the device is not observed or the title
// has not written its colour control yet.
bool AlphaControlFor(std::uint32_t device, std::uint32_t* color_control, std::uint32_t* reference_bits) noexcept;

// An indexed draw while RT0 is bound. With native_scene_path, the draw's inputs are copied here and queued: no texture bytes are read and
// no lock is held across the reads. The presenter converts them in TakeFrame. Renders nothing itself.
// After the guest draw call returns: the held capture takes the vertex program the call's binder patched for this draw, and is queued.
void FinishDraw();
// native_record_pool_prewarm: fills the draw-record pool in the background (once; no-op when 0).
void PrewarmRecordPool();
// native_pair_preload: start the thread that reads last sessions' translated pairs into memory (presenter start).
void StartPairPreload();
// native_texture_preconvert: start the thread that records or replays the level entry's first-sight textures (presenter start).
void StartTexturePreconvert();
// native_first_view_seed: each present's conversion wait (take) and draw count, from the presenter.
void NoteFirstViewTake(std::uint64_t take_ns, std::size_t draws) noexcept;
// native_first_view_seed: stop the replay and residency-poll threads and wait (up to 3 s) for the records in flight - before guest memory
// is unmapped at shutdown. Idempotent.
void QuiesceFirstViewSeed() noexcept;
// native_seed_dir: the stage's seed data directory (preconvert lists, pipeline cache) a fresh player starts from; empty when none.
std::string SeedDirectory();
// native_walk_watch: the walk in the record watch (WalkWatchBegin at a body's end, WalkWatchEnd at the next body's start).
void WalkWatchBegin() noexcept;
void WalkWatchEnd() noexcept;
// native_commit_page_scope: the title's draw commit (the observers, the binder and its bind hook) and FinishDraw read guest pages through one
// draw's page cache, as the capture does - outside it each read was a heap lookup and a locked range query. Opened after SubmitIndexedDraw
// returns (the capture has its own); does nothing when a scope is already open or the switch is off.
// native_commit_state_scope: the observers' state lock held across a draw commit's observer calls (Pause/Resume around its guest calls).
// native_draw_fused: 0 off, 1 on, 2 on with the skipped fetch compare checked (read once).
std::uint32_t DrawFusedMode() noexcept;
// native_draw_fused: a draw commit takes the observers' state lock and holds it through FinishDraw (BeginDrawHold at the commit, released by
// FinishDraw); PauseDrawHold / ResumeDrawHold let go around a guest call made inside it. NoteNativeCommit: the commit ran natively.
void BeginDrawHold(std::uint32_t device) noexcept;
void PauseDrawHold() noexcept;
void ResumeDrawHold() noexcept;
void NoteNativeCommit() noexcept;
class CommitStateScope {
 public:
  CommitStateScope();
  ~CommitStateScope();
  CommitStateScope(const CommitStateScope&) = delete;
  CommitStateScope& operator=(const CommitStateScope&) = delete;
  void Pause();
  void Resume();

 private:
  bool active_ = false;
};
class DrawReadScope {
 public:
  explicit DrawReadScope(std::uint32_t device);
  ~DrawReadScope();
  DrawReadScope(const DrawReadScope&) = delete;
  DrawReadScope& operator=(const DrawReadScope&) = delete;

 private:
  bool active_ = false;
};
// The vertex-declaration patcher's destination for the draw in progress (the command-buffer copy of the vertex program).
void NoteBoundVertexProgram(std::uint32_t object, std::uint32_t variant, std::uint32_t program);
// The binder's two ways of loading a vertex program (sub_823C28D8): in place (sub_823C2790 returned nonzero: the GPU runs the object's own
// microcode, patched for the declaration now or earlier), or a patched command-buffer copy (sub_823C2578). Each records what the device now runs.
void NoteInPlaceVertexBind(std::uint32_t device, std::uint32_t object, std::uint32_t variant);
void BeginCopyVertexBind();
void EndCopyVertexBind(std::uint32_t device);
void SubmitIndexedDraw(std::uint32_t device, std::uint32_t primitive, std::uint32_t base_vertex, std::uint32_t first_index,
                       std::uint32_t index_count, std::uint32_t render_target);
// A non-indexed draw (DrawPrimitive) while RT0 is bound: the title issued no index buffer, so the sequence is synthesised here (0..n-1, or an expanded
// triangle list for a strip) and the draw is recorded like every other one. Off unless native_scene_nonindexed is set; it exists because the guest
// issues thousands of these a run and they were the one class of draw the native path could not see at all (drops.txt: "non-indexed draw"). Returns
// whether the draw was recorded: false means the caller should count it as dropped, which is what happens with the switch off or a topology outside scope.
// `ui_position`: for a draw the title made inside its UI walk, the UI batch count at the draw (DrawPacket::ui_position); -1 otherwise.
// `user_vertices`/`user_stride`: a DrawPrimitiveUP's own vertex argument, which becomes the draw's fetch-95 stream (0: the device's fetch block).
// `chain`: a postfx chain op (DrawPacket::chain_op). A rect list (primitive 8, three vertices) needs `user_vertices`: its fourth corner is made in the copy.
bool SubmitDrawPrimitive(std::uint32_t device, std::uint32_t primitive, std::uint32_t base_vertex, std::uint32_t vertex_count,
                         std::uint32_t render_target, std::int32_t ui_position = -1, std::uint32_t user_vertices = 0,
                         std::uint32_t user_stride = 0, bool chain = false);
// Whether the frame has queued RT0 packets yet (the presenter asks before it takes them).
bool SceneQueued();
// How many draws are queued for this frame, i.e. the position a clear issued now would fall at.
std::size_t QueuedCount();
// Converts the frame's queued RT0 draws on the presenter's thread, in draw order, and empties the queue. The resolve markers' indices
// are then positions among the resulting packets.
// A resolve that copies RT0 into a sheet. `atlas_base` is the address the UI atlas keys the sheet by; `index` is how many scene
// packets were queued before the resolve, so the scene before it is the sheet's content.
struct ResolveMarker {
  std::uint32_t atlas_base = 0;
  std::size_t index = 0;
  // For the ordered postfx chain (native_chain_ordered): the render target the resolve reads (the surface word bound at the RT0 slot), the
  // destination texture's size, and the source rectangle the title passed (all -1: the whole target).
  std::uint32_t source = 0, width = 0, height = 0;
  std::array<std::int32_t, 4> rect{-1, -1, -1, -1};
  // The destination as a texture fetch names it: the physical base, one 4 KB page above the object's word for the 0xE0000000 window (the
  // offset the fog's depth input already accounts for), in the A window the chain's packets key their textures by.
  std::uint32_t fetch_base = 0;
  // The title's resolve flags (r4 of the resolve call): bits 0-2 the source (0-3 a colour target of an MRT set, 4 depth/stencil), 0x100/0x200
  // clear the colour / depth target after the copy. native_offscreen_pass resolves a pass's second colour output by them.
  std::uint32_t flags = 0;
};
// native_defer_verify: compare the iteration's stream ranges with their bytes at the draw (the worker, before the handshake's release).
void VerifyDeferredStreams() noexcept;
// native_defer_streams: every queued stream snapshot taken (the worker, before the handshake's release; on every render-body call).
void DrainDeferredStreams() noexcept;
// native_capture_replay_verify: recompute this iteration's captured draws from their raw device blocks and compare (call at the body's start).
void VerifyCaptureReplays() noexcept;
// native_deferred_capture: wait until the helper has completed every deferred capture (call before the frame's records are taken).
void DrainDeferredCaptures() noexcept;
// native_deferred_capture: the deferred tails queued and not yet finished (a guest file read waits for none to remain).
std::uint64_t DeferredCapturesOutstanding() noexcept;
void NoteResolve(std::uint32_t atlas_base, std::uint32_t source = 0, std::uint32_t width = 0, std::uint32_t height = 0,
                 std::array<std::int32_t, 4> rect = {-1, -1, -1, -1}, std::uint32_t fetch_base = 0, std::uint32_t flags = 0);
// native_chain_ordered: the title's postfx chain (its rect draws and resolves) is captured and composed in order after the scene.
bool ChainOrdered();
// Whether the vertex program bound now is the postfx chain's (11215C54F02E6FF6): its rect draws are the chain's ops.
bool ChainRectProgramBound();
// The title's water ripple pass (sub_82331008) is running on this thread: its DrawPrimitiveUP quad lists are the ripple sprites, drawn into
// the quarter-size ripple target (40057350), not UI. native_ripple_quads records them as scene draws (issue #22).
void SetRipplePass(bool active);
bool RipplePass();
// A render target the title resolved into a texture: the destination's physical base and its size. The picture-in-picture inset is composited from such a
// texture, whose guest memory our own path never writes, so composition has to recognise it.
struct ResolvedTarget {
  std::uint32_t base = 0, width = 0, height = 0;
  // The destination texture object the resolve wrote (the guest's own resource address). A UI batch that composites a resolve result names this object, so the
  // presenter recognises it before decoding anything.
  std::uint32_t object = 0;
};
void NoteResolvedTarget(std::uint32_t physical_base, std::uint32_t width, std::uint32_t height, std::uint32_t object = 0);
std::vector<ResolvedTarget> ResolvedTargets();
// native_offscreen_movie: whether the title resolved its Bink strip's own target (one the scene does not draw into) into this physical page;
// with native_offscreen_movie_own_target, out of `source` itself and into no page another target also resolves into.
bool OffscreenMoviePage(std::uint32_t physical_page, std::uint32_t source);
// Bink quads the title has drawn (a running count; a present compares it with the previous present's to know a movie frame came).
std::uint64_t MovieQuadsDrawn();
// native_offscreen_movie_recent_scene_target: a resolve with a clear out of `source` (RT0 at the end of every frame) keeps it a scene target.
void NoteSceneTargetClearResolve(std::uint32_t source);
// native_scene_copy: whether the title resolved a target into this physical page (fetch-base page, as a k_8_8_8_8 fetch names it) that a scene
// draw may sample; such a draw binds the native resolve there by address.
bool SceneCopyPage(std::uint32_t physical_page);
// The resolve target a guest resource address names, when it is one.
bool ResolvedTargetFor(std::uint32_t object, ResolvedTarget* out);
// The resolve target whose destination is the given *physical* page. A guest address is not an identity: 0xA6734000 and 0xE6734000 are the same physical
// page seen through the 64 KB and 4 KB page views, and the title uses one alias in one zone and the other in the next (keyed by address, the inset
// composite matched in funpark and missed in the factory, which read its sheet as unmapped guest memory and went black). Callers pass an address already masked with
// 0x1FFFFFFF.
bool ResolvedTargetForPhysical(std::uint32_t physical, ResolvedTarget* out);
struct SceneBatch;
struct SceneBatchDeleter {
  void operator()(SceneBatch*) const;
};
using SceneBatchPtr = std::unique_ptr<SceneBatch, SceneBatchDeleter>;
// A converted frame's packets in the title's order. By value, the packets moved out of their records (as it always was); by reference
// (native_convert_by_reference), pointers into the batch's records, and the frame keeps the batch: the records go back to the recycler when the
// frame is dropped, and the packets are freed there. Indexing and iteration give the packets either way, so the composer reads one type.
class SceneFrame {
 public:
  using DrawPacket = thps::native_renderer::DrawPacket;
  template <typename T>
  struct Iterator {
    DrawPacket* const* at = nullptr;
    T& operator*() const { return **at; }
    T* operator->() const { return *at; }
    Iterator& operator++() {
      ++at;
      return *this;
    }
    bool operator==(const Iterator& other) const { return at == other.at; }
    bool operator!=(const Iterator& other) const { return at != other.at; }
  };
  SceneFrame() = default;
  SceneFrame(SceneFrame&&) noexcept = default;
  SceneFrame& operator=(SceneFrame&&) noexcept = default;
  SceneFrame(const SceneFrame&) = delete;
  SceneFrame& operator=(const SceneFrame&) = delete;
  std::size_t size() const { return packets_.size(); }
  bool empty() const { return packets_.empty(); }
  DrawPacket& operator[](std::size_t i) { return *packets_[i]; }
  const DrawPacket& operator[](std::size_t i) const { return *packets_[i]; }
  DrawPacket& front() { return *packets_.front(); }
  const DrawPacket& front() const { return *packets_.front(); }
  Iterator<DrawPacket> begin() { return {packets_.data()}; }
  Iterator<DrawPacket> end() { return {packets_.data() + packets_.size()}; }
  Iterator<const DrawPacket> begin() const { return {packets_.data()}; }
  Iterator<const DrawPacket> end() const { return {packets_.data() + packets_.size()}; }
  // The packets the frame owns by value (the packet vector recycler harvests them); empty by reference.
  std::vector<DrawPacket>& owned() { return owned_; }
  void clear() {
    packets_.clear();
    owned_.clear();
    batch_.reset();
  }

 private:
  friend SceneFrame ConvertFrame(SceneBatchPtr, std::vector<ResolveMarker>*);
  std::vector<DrawPacket*> packets_;
  std::vector<DrawPacket> owned_;
  SceneBatchPtr batch_;
};
// Takes the queued scene and, when given, the resolves recorded with it.
SceneFrame TakeFrame(std::vector<ResolveMarker>* resolves = nullptr);
// TakeFrame in its two halves. BeginFrame takes the queue (the frame's draws and resolves) and prepares every texture they sample, which reads live guest memory:
// it runs on the guest's thread, at the present, so the textures are the ones the draws saw. ConvertFrame turns the batch into packets (the conversion pool, no guest
// memory) on whichever thread composes the frame. TakeFrame is ConvertFrame(BeginFrame()).
SceneBatchPtr BeginFrame();
// Whether the batch holds no draw and no resolve (a present with nothing new).
bool BatchIsEmpty(const SceneBatchPtr& batch);
// The Bink movie quads the title drew into the batch's frame, and how many of them native_movie_skip_open_draw left undrawn.
struct BatchMovie {
  std::uint32_t quads = 0;
  std::uint32_t open_skips = 0;
};
BatchMovie BatchMovieDraws(const SceneBatchPtr& batch);
// The postfx chain draws the title made in the batch's frame.
std::uint32_t BatchChainDraws(const SceneBatchPtr& batch);
SceneFrame ConvertFrame(SceneBatchPtr batch, std::vector<ResolveMarker>* resolves = nullptr);
// RT0 is 1040x584 and the frame is the output's size: a scene packet is stretched to fill the frame by scaling its viewport and scissor (see the
// definition). The presenter's ComposeSceneFrame applies it to every packet of the frame's view; native_convert_stretch moves that to the converter.
void StretchRt0ToFrame(thps::native_renderer::DrawPacket& packet, std::uint32_t frame_width, std::uint32_t frame_height);
// native_convert_stretch: the converters apply StretchRt0ToFrame to a scene packet bound for the frame's view, for
// the output size, as they build it (DrawPacket::convert_stretch). The presenter publishes the view's target and the output size it composed the
// last frame with (none: the converters stretch nothing); a packet converted against an older pair is put back by the presenter, so a change in
// flight costs the presenter's own stretch, never a wrong one. Set by the presenter at session creation.
bool& ConvertStretchSetting();
void PublishConvertStretch(const thps::native_renderer::DrawPacket::AttachmentTarget* view, std::uint32_t frame_width, std::uint32_t frame_height);
// Puts back what the converter's stretch replaced (a no-op on a packet it did not stretch).
void UndoConvertStretch(thps::native_renderer::DrawPacket& packet);
// The title's postfx chain (native_scene_path): each chain draw and each resolve is captured at its call, in the order the title issues
// them, and shares one operation order with the scene draws. The chain's ops are taken per present, in that order.
// A resolve's order is reserved at its entry; its copy state is read at the entry of the copy-state routine it calls from 823BCE94.
void BeginChainResolve(std::uint32_t device);
void NoteChainResolveAt(std::uint32_t device, std::uint32_t destination_kind, std::uint32_t source_select_address,
                        std::array<int32_t, 4> bounds);
void NoteChainDraw(std::uint32_t device, std::uint32_t primitive, std::uint32_t count, std::uint32_t vertices, std::uint32_t stride);
std::vector<thps::native_renderer::DrawPacket> TakeChain();
// The first of `count` operation ordinals no title draw or resolve will use (the presenter's own draws, in the same order).
std::uint64_t ReserveChainOrder(std::uint64_t count);
// Reads the chain's translated programs once, on the presenter's thread. The guest's draw only reads them (no file I/O there).
void PreloadChainArtifacts();
// The host time the presenter spent composing a frame with scene packets. Logged with the census.
void NoteComposition(std::uint64_t nanoseconds);
// One present, and whether the title drew a new RT0 scene for it (the cadence the presenter's retention depends on).
void NoteFrame(bool has_scene);
// Logs and clears the census. The presenter calls it every 240 presents.
void LogCensus();
// Measurement (native_scene_refusal_census): the draws each refusal reason dropped in the window, with the last pair that met it. It clears the
// window's refusals whether or not it logs, so the presenter calls it every 240 presents, before LogCensus.
void LogRefusalCensus();
// Measurement (native_session_profile): the guest thread's capture cost per draw, the presenter's conversion cost per record, and the texture and
// packet caches' hit counts, for the window since the last report. The presenter calls it with the session profile, every 240 presents.
void LogConversionTimings();
// The async presenter's invariant, measured (native_async_present): retirement of a frame is signalled when the guest has captured it, not when the presenter has composed it,
// so the presenter thread must read no live guest memory. The presenter thread calls MarkPresenterThread once when it starts; from then on every read of guest memory made
// on it (the scene path's readers: the texture cache's fallback, the probes) is counted. PresenterGuestReads must stay 0; the presenter logs it with its RSS line.
void MarkPresenterThread();
std::uint64_t PresenterGuestReads();
// native_stream_tail_async=1: the stream tail of the frame the presenter converted last (present.csv's tail_* columns, native_present_timings).
// Taken (and cleared) by the present that writes its timings row, on the presenter thread. The per-record times need native_stream_tail_timing.
struct TailFrameTiming {
  double wait_ms = 0;          // the presenter's time completing the tail: helping its queued records and waiting for the held ones
  double arrive_ms = 0;        // from the release (BeginFrame) to the presenter's arrival at the tail
  double done_ms = 0;          // from the release to the frame's last record converted
  double assemble_ms = 0;      // ConvertFrame outside the tail (the packets' assembly)
  std::uint32_t helped = 0;    // the frame's queued records the presenter converted itself
  std::uint32_t held = 0;      // the records it found a worker converting (it waited for them)
  double held_conv_ms = 0;     // native_stream_tail_timing: the longest conversion (pop to done) of a held record
  double last8_conv_ms = 0;    // native_stream_tail_timing: the mean conversion of the frame's last 8 records
  double last_after_ms = 0;    // native_stream_tail_timing: the frame's last record done, after the presenter's arrival (0 when before)
};
TailFrameTiming TakeTailFrameTiming();
// native_stream_tail_pass_helpers: `run(body)` calls body on the pass helpers and the calling thread and returns once all are done (false when
// it could not). Set on the presenter thread before its first ConvertFrame.
void SetTailParallel(std::function<bool(const std::function<void(std::size_t)>&)> run);
// Measurement (native_draw_census): decodes the stage-0 texture a draw at `device` samples, as the scene path does, into a PNG.
void DumpStage0Texture(std::uint32_t device, const std::string& path);
// Measurement (native_texture_dump_family): one family's draw, dumped at the guest draw hook - the fetch constant per slot, the decoded texels and their
// hashes, the sampler the packet carries, both constant banks, the two vertex streams, the indices and the raster. It reads the guest state itself, so the
// same code produces the emulated build's dump (native_scene_path=false) for the same draw and the two can be diffed.
void DumpDrawInputs(std::uint32_t device, std::uint32_t primitive, std::uint32_t base_vertex, std::uint32_t first_index,
                    std::uint32_t index_count) noexcept;
// Measurement: the order of world-textured draws and RT0 resolves, from the first such draw (300 events).
void NoteOrder(const char* what, std::uint32_t object);
// Measurement: one shader-constant upload (sub_823B33A0): start register, count and source address.
void NoteConstantUpload(std::uint32_t start, std::uint32_t count, std::uint32_t source);
// Measurement (native_frame_trace = N): every draw, bind and resolve the title issues between two presents, logged for present N.
// The hooks record their events; the presenter flushes at every present, so the log for present N is the frame it composed.
void FlushFrameTrace(std::uint64_t present);
// Trace the first frame at or after this present (native_frame_trace_on_inset asks for one when a small pass appears in the frame).
void RequestFrameTrace(std::uint64_t present);
// The report pack's request: traces the first present with draws at or after `present`, even when a trace was already logged this run,
// so every pack's frame has its draws (shader objects, vertex colour, raster state) in run.log under "native frame trace".
void RequestPackFrameTrace(std::uint64_t present);
// Where the requested pack trace is written: the pack's own trace.txt. Without one it goes to run.log as before.
void SetPackTraceFile(const std::string& path);
void TraceIndexed(std::uint32_t device, std::uint32_t primitive, std::uint32_t base_vertex, std::uint32_t first_index,
                  std::uint32_t index_count);
// A marker in the frame trace (a pass begins or ends, a job is read). Costs one atomic load when the trace is off.
void TraceMark(const char* what, std::uint32_t a = 0, std::uint32_t b = 0, std::uint32_t c = 0, std::uint32_t d = 0);
void TraceUserPointer(std::uint32_t device, std::uint32_t primitive, std::uint32_t count, std::uint32_t vertices,
                      std::uint32_t stride);
void TraceResolve(std::uint32_t device, std::uint32_t flags, std::uint32_t rect, std::uint32_t texture, std::uint32_t point,
                  std::uint32_t colour);

// The draws that leave the scene path without reaching the refusal census (never recorded, queue full, refused admission), counted by reason.
void NoteDrawDropped(const char* reason, std::uint64_t vertex, std::uint64_t pixel);
std::string DropCensusText();

// The refusals and the per-pair draws, as text, for a report pack: the same numbers the census logs print, in a form that can be written to a file.
std::string RefusalCensusText();
std::string PairCensusText();

// native_engine_mesh_carry & 16 (the stamp-aware page clock): whether the native SetIndices / SetStreamSource bodies
// run (guest_d3d_census_hooks.h), and their fence stamp: stores `value` into the guest word at `address` through the physical mapping, a
// write to the page clock only when the word lies in a proved range; false when not taken (the caller stores it as the title does).
bool EngineMeshStampClock() noexcept;
bool EngineMeshStampWord(std::uint32_t address, std::uint32_t value) noexcept;
void EngineMeshStampDeclined() noexcept;
void EngineMeshStampChecked(bool same) noexcept;   // native_engine_mesh_stamp_check's outcome

}  // namespace thps::native_scene_draw
