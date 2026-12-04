// Compiled only for THPS_UI_GEOMETRY_DIAGNOSTICS. No player input behavior.
#include "retail_ui_draw_capture.h"
#include "title_shader_capture.h"
#include "retail_ui_text_batch.h"
#include "retail_ui_command_bridge.h"
#include "retail_ui_shader_state.h"
#include "retail_ui_gpu_state_log.h"

#include <rex/logging.h>
#include <rex/memory.h>
#include <rex/ppc.h>
#include <rex/system/thread_state.h>
#include <atomic>
#include <cstring>
#include <limits>

REX_EXTERN(__imp__sub_823B42A8);
REX_EXTERN(__imp__sub_8234F300);
REX_EXTERN(__imp__sub_8234FCA0);
REX_EXTERN(__imp__sub_82350078);

namespace thps8::retail_ui {
namespace {
thread_local uint64_t draw_budget = 0;
std::atomic<uint64_t> pending_clones{0};
std::array<std::atomic<uint32_t>, 25> scope_roots{};
std::atomic<bool> tracking_enabled{false};
std::atomic<uint64_t> shader_sample_serial{0};
TextBatchThreadGate text_thread_gate;
thread_local TextBatchOwners text_owners;
using Owners = std::array<TextQuadOwner, 64>;

void ObserveTextThread() noexcept {
  const auto current = reinterpret_cast<uintptr_t>(rex::runtime::ThreadState::Get());
  text_thread_gate.Observe(current);
}
bool Read(void*, uint32_t address, void* destination, size_t size) {
  auto* thread = rex::runtime::ThreadState::Get();
  if (!thread || !thread->memory() || !size ||
      size - 1 > std::numeric_limits<uint32_t>::max() - address) return false;
  auto* memory = thread->memory();
  auto* heap = memory->LookupHeap(address);
  if (!heap || heap->QueryRangeAccess(address, address + static_cast<uint32_t>(size - 1)) ==
                   rex::memory::PageAccess::kNoAccess) return false;
  const auto* source = memory->TranslateVirtual<const uint8_t*>(address);
  if (!source) return false;
  std::memcpy(destination, source, size);
  return true;
}
bool ReadPhysical(void*,uint32_t address,void* destination,size_t size) {
  if(!size || address>=0x20000000 || size>0x20000000-address) return false;
  auto* thread=rex::runtime::ThreadState::Get();
  if(!thread || !thread->memory()) return false;
  auto* memory=thread->memory();auto* heap=memory->GetPhysicalHeap();
  if(!heap || heap->QueryRangeAccess(address,address+uint32_t(size)-1)==rex::memory::PageAccess::kNoAccess) return false;
  std::memcpy(destination,memory->TranslatePhysical<const uint8_t*>(address),size);
  return true;
}
TextBatchOwners::Count ReadTextCount() noexcept {
  std::array<uint8_t, 8> bytes{};
  try {
    if (!Read(nullptr, 0x827e4b8c, bytes.data(), bytes.size())) return std::nullopt;
  } catch (...) { return std::nullopt; }
  const auto word = [](const uint8_t* p) {
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
  };
  if (word(bytes.data() + 4) != 0x827ddb80) return std::nullopt;
  return word(bytes.data());
}
uint32_t Take(std::atomic<uint64_t>& budget) noexcept {
  auto value = budget.load(std::memory_order_relaxed);
  while (uint32_t(value) != 0) {
    if (budget.compare_exchange_weak(value, value - 1, std::memory_order_acquire,
                                    std::memory_order_relaxed))
      return static_cast<uint32_t>(value >> 32);
  }
  return 0;
}
uint32_t Admit(uint32_t lr) noexcept {
  if ((lr != 0x8234fd14 && lr != 0x82372fe4) || !uint32_t(draw_budget)) return 0;
  return uint32_t(draw_budget-- >> 32);
}
void Log(uint32_t sequence, const DrawCapture& capture, const Owners& owners,
         const MembershipScan& membership, const ShaderState& shader, uint64_t shader_sample) noexcept {
  try {
    const bool contended = text_thread_gate.Contended();
    REXLOG_INFO("retail-ui-membership: observation={} root={:08X} status={} elements={} members={} "
                "last_address={:08X} last_id={:08X} last_type={:08X} last_vtable={:08X} "
                "phase=pre_submit_current_scope", sequence, membership.root_id,
                StatusName(membership.status), membership.elements, membership.count,
                membership.last_address, membership.last_id, membership.last_type, membership.last_vtable);
    REXLOG_INFO("retail-ui-draw: phase=pre_submit_attempt observation={} kind={} status={} caller={:08X} "
                "stride={} requested={} captured={} scissor_status={} enabled={} "
                "requested_clip=({},{},{},{}) packed_clip=({:08X},{:08X}) text_thread_contended={}",
                sequence, capture.kind == DrawKind::Sprite ? "sprite" : "text_batch",
                StatusName(capture.status), capture.request.caller_lr,
                capture.request.stride, capture.request.vertex_count, capture.captured_vertices,
                StatusName(capture.scissor_status), capture.scissor_enabled,
                capture.requested_scissor[0], capture.requested_scissor[1],
                capture.requested_scissor[2], capture.requested_scissor[3],
                capture.packed_scissor_tl, capture.packed_scissor_br, contended);
    REXLOG_INFO("retail-ui-shader-state: sample={} observation={} caller={:08X} status={} device={:08X} "
                "vs_object={:08X} ps_object={:08X} declaration={:08X} "
                "contract=pre_submit_cpu_cache_not_gpu_snapshot zero_vectors_omitted=true",
                shader_sample, sequence, capture.request.caller_lr, StatusName(shader.status), shader.device,
                shader.vertex_shader, shader.pixel_shader, shader.declaration);
    if (shader.status == Status::Complete) {
      for (size_t i = 0; i < shader.vertex_constants.size(); ++i) {
        const auto& c = shader.vertex_constants[i];
        if (!(c[0] | c[1] | c[2] | c[3])) continue;
        REXLOG_INFO("retail-ui-vs-constant: sample={} observation={} caller={:08X} index={} "
                    "bits=({:08X},{:08X},{:08X},{:08X})", shader_sample, sequence,
                    capture.request.caller_lr, i, c[0], c[1], c[2], c[3]);
      }
    }
    for (size_t i = 0; i < capture.captured_vertices; i += 4) {
      if (i + 4 > capture.captured_vertices) break;
      const auto* v = capture.vertices.data() + i;
      const auto owner = contended ? TextQuadOwner{} : owners[i / 4];
      const auto match = MatchPrimitive(membership, owner.primitive);
      uint64_t generation = 0;
      const auto command_match = CommandCloneMatch(owner.primitive, generation);
      REXLOG_INFO("retail-ui-quad: observation={} ordinal={} xy=({},{},{},{},{},{},{},{}) "
                  "zw=({},{},{},{},{},{},{},{}) primitive={:08X} append_draw={} attribution={}", sequence, i / 4,
                  v[0].x, v[0].y, v[1].x, v[1].y, v[2].x, v[2].y, v[3].x, v[3].y,
                  v[0].z, v[0].w, v[1].z, v[1].w, v[2].z, v[2].w, v[3].z, v[3].w,
                  owner.primitive, owner.draw, owner.known() ? "append_invocation" : "unknown");
      REXLOG_INFO("retail-ui-correlation: observation={} ordinal={} status={} id={:08X} "
                  "element={:08X} parent={:08X} role={} index={} "
                  "contract=current_membership_not_draw_lifetime", sequence, i / 4,
                  StatusName(match.status), match.member.id, match.member.element,
                  match.member.parent, static_cast<unsigned>(match.member.role), match.member.index);
      REXLOG_INFO("retail-ui-command-quad: observation={} ordinal={} generation={} status={} "
                  "id={:08X} role={} index={} contract=producer_scope_and_observed_arena_epochs",
                  sequence, i / 4, generation, StatusName(command_match.status), command_match.member.id,
                  static_cast<unsigned>(command_match.member.role), command_match.member.index);
    }
  } catch (...) {}
}
}  // namespace
void ArmDrawCapture(uint32_t sequence, uint32_t root_id) noexcept {
  if (sequence == 0 || sequence > 24) return;
  tracking_enabled.store(true);
  scope_roots[sequence].store(root_id);
  ArmCommandCapture(sequence, root_id);
  ArmGpuStateCapture(sequence);
  pending_clones.store(uint64_t(sequence) << 32 | 8u, std::memory_order_release);
}
uint64_t EnterObservedCommandDraw(uint32_t sequence) noexcept {
  const auto previous = draw_budget;
  draw_budget = sequence && sequence <= 24 ? uint64_t(sequence) << 32 | 4u : 0;
  return previous;
}
void LeaveObservedCommandDraw(uint64_t previous) noexcept { draw_budget = previous; }
}  // namespace thps8::retail_ui

extern "C" REX_FUNC(sub_823B42A8) {
  using namespace thps8::retail_ui;
  if (ctx.lr == 0x8234fd14 && tracking_enabled.load()) {
    ObserveTextThread();
    const auto count = ReadTextCount();
    text_owners.BeforeSubmit(count && *count == ctx.r5.u32 && ctx.r4.u32 == 13 &&
                             ctx.r6.u32 == 0x827ddb80 && ctx.r7.u32 == 28 ? count : std::nullopt);
  }
  const auto native_device=ctx.r3.u32;
  auto postfx_pending=thps::native_renderer::BeginNativePostfxDraw(native_device,
      {static_cast<uint32_t>(ctx.lr),ctx.r4.u32,ctx.r5.u32,ctx.r6.u32,ctx.r7.u32});
  thps::native_renderer::NativePostfxScope postfx_scope(native_device,ctx.r1.u32,postfx_pending?&*postfx_pending:nullptr);
  auto native_pending=thps::native_renderer::BeginNativeTitleDraw(native_device,
      {static_cast<uint32_t>(ctx.lr),ctx.r4.u32,ctx.r5.u32,ctx.r6.u32,ctx.r7.u32});
  thps::native_renderer::NativeTitleDrawScope native_scope(native_device,ctx.r1.u32,native_pending?&*native_pending:nullptr);
  const auto sequence = Admit(static_cast<uint32_t>(ctx.lr));
  const bool collect_geometry = CommandGeometryActive();
  if (!sequence && !collect_geometry) {
    __imp__sub_823B42A8(ctx, base);
    if(native_pending) thps::native_renderer::FinishNativeTitleDraw(*native_pending);
    return;
  }
  const auto capture = CaptureDraw(&Read, nullptr,
      {static_cast<uint32_t>(ctx.lr), ctx.r3.u32, ctx.r4.u32,
       ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r1.u32});
  Owners owners{};
  if (capture.kind == DrawKind::TextBatch) {
    for (size_t i = 0; i + 4 <= capture.captured_vertices; i += 4)
      owners[i / 4] = text_owners.Owner(static_cast<uint32_t>(i));
  }
  if (collect_geometry) {
    std::array<uint32_t, 64> primitives{};
    if (!text_thread_gate.Contended()) {
      for (size_t i = 0; i < primitives.size(); ++i) primitives[i] = owners[i].primitive;
    }
    // At the exact sprite submit caller, r30 retains the draw-entry primitive.
    if (capture.kind == DrawKind::Sprite) primitives[0] = ctx.r30.u32;
    ObserveCommandGeometry(capture, primitives, ctx.r1.u32);
  }
  // Re-resolve current membership from an ID, never from an event-time pointer.
  // Joining this observation to historical append labels is diagnostic only.
  const auto membership = sequence
      ? CaptureMembership(&Read, nullptr, scope_roots[sequence].load()) : MembershipScan{};
  // Reuse the existing four-attempt-per-observation budget. Capture BEFORE
  // the original can reenter; log the owned copy only after it returns.
  const auto shader = sequence && capture.status == Status::Complete
      ? CaptureShaderState(&Read, nullptr, capture.request.device) : ShaderState{};
  if(sequence && capture.status == Status::Complete)
    thps::native_renderer::capture_title_shader_defaults(ctx.r3.u32,&Read,&ReadPhysical,nullptr);
  const auto shader_sample = sequence ? shader_sample_serial.fetch_add(1) + 1 : 0;
  __imp__sub_823B42A8(ctx, base);
  const auto retail_result = ctx;
  if(native_pending) thps::native_renderer::FinishNativeTitleDraw(*native_pending);
  if (sequence) Log(sequence, capture, owners, membership, shader, shader_sample);
  ctx = retail_result;
}

extern "C" REX_FUNC(sub_8234F300) {
  using namespace thps8::retail_ui;
  if (!tracking_enabled.load()) { __imp__sub_8234F300(ctx, base); return; }
  ObserveTextThread();
  text_owners.Begin(ctx.r3.u32, ReadTextCount());
  try { __imp__sub_8234F300(ctx, base); }
  catch (...) { text_owners.Abort(); throw; }
  const auto retail_result = ctx;
  text_owners.Finish(ReadTextCount());
  ctx = retail_result;
}

extern "C" REX_FUNC(sub_8234FCA0) {
  using namespace thps8::retail_ui;
  if (!tracking_enabled.load()) { __imp__sub_8234FCA0(ctx, base); return; }
  ObserveTextThread();
  try { __imp__sub_8234FCA0(ctx, base); }
  catch (...) { text_owners.Abort(); throw; }
  const auto retail_result = ctx;
  text_owners.AfterFlush(ReadTextCount());
  ctx = retail_result;
}

extern "C" REX_FUNC(sub_82350078) {
  using namespace thps8::retail_ui;
  // Sample only the recovered list-publication caller. No persistent clone
  // pointer map: arena reuse and command-generation ownership remain unproved.
  const bool scoped = ctx.lr == 0x82371a38;
  const auto sequence = scoped ? Take(pending_clones) : 0;
  const auto original = ctx.r3.u32;
  if (!sequence) {
    __imp__sub_82350078(ctx, base);
    if (scoped) ObserveCommandClone(original, ctx.r3.u32);
    return;
  }
  const auto membership = CaptureMembership(&Read, nullptr, scope_roots[sequence].load());
  const auto match = MatchPrimitive(membership, original);
  __imp__sub_82350078(ctx, base);
  const auto retail_result = ctx;
  const auto clone = ctx.r3.u32;
  ObserveCommandClone(original, clone);
  try {
    std::array<uint8_t, 4> table{};
    const bool clone_valid = clone && Read(nullptr, clone, table.data(), table.size()) &&
                             table == std::array<uint8_t, 4>{0x82, 0x01, 0x72, 0xb0};
    REXLOG_INFO("retail-ui-clone: observation={} original={:08X} clone={:08X} clone_valid={} "
                "scope={} elements={} members={} match={} id={:08X} parent={:08X} role={} index={} "
                "contract=entry_membership_and_return_copy_not_command_generation", sequence,
                original, clone, clone_valid, StatusName(membership.status), membership.elements,
                membership.count, StatusName(match.status), match.member.id, match.member.parent,
                static_cast<unsigned>(match.member.role), match.member.index);
  } catch (...) {}
  ctx = retail_result;
}
