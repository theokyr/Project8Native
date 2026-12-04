// Diagnostic only. No guest writes, persistent guest references or input policy.
#include "retail_ui_command_bridge.h"
#include "retail_ui_draw_capture.h"
#include "retail_ui_geometry_packet.h"
#include <rex/logging.h>
#include <rex/memory.h>
#include <rex/ppc.h>
#include <rex/system/thread_state.h>
#include <atomic>
#include <cstring>
#include <mutex>

REX_EXTERN(__imp__sub_823719B0);
REX_EXTERN(__imp__sub_8235A7E8);
REX_EXTERN(__imp__sub_822FC118);
REX_EXTERN(__imp__sub_822FC068);
REX_EXTERN(__imp__sub_822FCA20);
REX_EXTERN(__imp__sub_82373380);

namespace thps8::retail_ui {
namespace {
constexpr uint32_t kOwner = 0x827eb030;
std::atomic<bool> enabled{false};
std::atomic<bool> faulted{false};
std::atomic<uint64_t> pending{0};
std::array<std::atomic<uint32_t>, 25> roots{};
std::mutex mutex;
UiCommandEpochs epochs;
uint32_t commands_arena = 0, clones_arena = 0;
template <typename Action>
void Observe(Action&& action) noexcept {
  try { action(); } catch (...) { faulted.store(true); enabled.store(false); }
}

bool Read(void*, uint32_t address, void* out, size_t size) noexcept {
  try {
    auto* thread = rex::runtime::ThreadState::Get();
    if (!thread || !thread->memory() || !size || size - 1 > UINT32_MAX - address) return false;
    auto* memory = thread->memory();
    auto* heap = memory->LookupHeap(address);
    if (!heap || heap->QueryRangeAccess(address, address + uint32_t(size - 1)) ==
                     rex::memory::PageAccess::kNoAccess) return false;
    const auto* source = memory->TranslateVirtual<const uint8_t*>(address);
    if (!source) return false;
    std::memcpy(out, source, size); return true;
  } catch (...) { return false; }
}
bool Word(uint32_t base, uint64_t offset, uint32_t& out) noexcept {
  if (uint64_t(base) + offset > UINT32_MAX) return false;
  std::array<uint8_t, 4> b{};
  if (!Read(nullptr, uint32_t(uint64_t(base) + offset), b.data(), b.size())) return false;
  out = uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3];
  return true;
}
// Called with the host metadata mutex held. Replacement invalidates all tokens.
bool Arenas() noexcept {
  uint32_t command = 0, clone = 0;
  if (!Word(kOwner, 4, command) || !Word(kOwner, 12, clone) || !command || !clone) {
    epochs.Invalidate(); return false;
  }
  if (command != commands_arena || clone != clones_arena) {
    epochs.Invalidate(); commands_arena = command; clones_arena = clone;
  }
  return true;
}
struct Position { uint32_t index = 0, slots = 0, base = 0, cursor = 0, capacity = 0; };
bool PositionAt(uint32_t arena, Position& p) noexcept {
  uint32_t bases = 0, cursors = 0;
  if (!arena || !Word(arena, 256, p.slots) || !Word(arena, 260, p.index) ||
      !Word(arena, 264, p.capacity) || !Word(arena, 316, bases) || !Word(arena, 320, cursors) ||
      !p.slots || p.slots > 8 || p.index >= p.slots || !p.capacity || !bases || !cursors ||
      !Word(bases, uint64_t(p.index) * 4, p.base) ||
      !Word(cursors, uint64_t(p.index) * 4, p.cursor)) return false;
  return p.base && uint64_t(p.base) + p.capacity <= uint64_t(UINT32_MAX) + 1 &&
         p.cursor >= p.base && uint64_t(p.cursor) <= uint64_t(p.base) + p.capacity;
}
bool Contains(const Position& p, uint32_t pointer, uint32_t size) noexcept {
  return pointer >= p.base && uint64_t(pointer) + size <= p.cursor;
}
bool Command(uint32_t address, uint32_t& head) noexcept {
  uint32_t type = 0;
  return address && Word(address, 0, type) && type == 0x00080002 &&
         Word(address, 16, head) && head;
}
struct Producer {
  MembershipScan membership;
  UiCommandRecord record;
  rex::runtime::ThreadState* thread = nullptr;
  bool valid = false;
};
thread_local Producer* producer = nullptr;
thread_local const UiCommandRecord* consumer = nullptr;
thread_local GeometryPacket* geometry = nullptr;
thread_local rex::runtime::ThreadState* consumer_thread = nullptr;
thread_local uint32_t consumer_stack = 0;
uint32_t Take() noexcept {
  auto value = pending.load(std::memory_order_relaxed);
  while (uint32_t(value)) {
    if (pending.compare_exchange_weak(value, value - 1, std::memory_order_acquire,
                                     std::memory_order_relaxed)) return uint32_t(value >> 32);
  }
  return 0;
}
}  // namespace

void ArmCommandCapture(uint32_t sequence, uint32_t root) noexcept {
  if (!sequence || sequence > 24 || faulted.load()) return;
  roots[sequence].store(root);
  enabled.store(true);
  pending.store(uint64_t(sequence) << 32 | 1u, std::memory_order_release);
}
void ObserveCommandClone(uint32_t original, uint32_t clone, uint32_t expected_vtable) noexcept {
  if (!producer || !producer->valid) return;
  if (!producer->thread || producer->thread != rex::runtime::ThreadState::Get()) {
    producer->valid = false; return;
  }
  auto& record = producer->record;
  Position position;
  uint32_t table = 0;
  if (record.count == record.members.size() || !PositionAt(record.clones.arena, position) ||
      position.index != record.clones.slot || !Contains(position, clone, 84) ||
      !Word(clone, 0, table) || table != expected_vtable ||
      (table != 0x820172b0 && table != 0x8201b038)) { producer->valid = false; return; }
  record.members[record.count++] = {clone, MatchPrimitive(producer->membership, original)};
}
PrimitiveMatch CommandCloneMatch(uint32_t clone, uint64_t& generation) noexcept {
  generation = 0;
  if (!enabled.load() || !consumer || !consumer_thread ||
      consumer_thread != rex::runtime::ThreadState::Get()) return {};
  try {
    std::lock_guard lock(mutex);
    if (!Arenas() || !epochs.Live(consumer->generation)) return {};
    generation = consumer->generation;
    return MatchClone(*consumer, clone);
  } catch (...) { return {}; }
}
bool CommandGeometryActive() noexcept {
  if (!geometry || geometry->status != Status::Complete) return false;
  if (!enabled.load()) { geometry->Invalidate(Status::Unavailable); return false; }
  if (geometry->draws == GeometryPacket::kMaxDraws) {
    geometry->Invalidate(Status::Truncated); return false;
  }
  return true;
}
void ObserveCommandGeometry(const DrawCapture& capture,
                            const std::array<uint32_t, 64>& primitives, uint32_t stack) noexcept {
  if (!geometry || !consumer) return;
  try {
    std::lock_guard lock(mutex);
    if (!enabled.load() || !consumer_thread || consumer_thread != rex::runtime::ThreadState::Get() ||
        !Arenas() || !epochs.Live(consumer->generation)) {
      geometry->Invalidate(Status::Unavailable); return;
    }
    std::array<PrimitiveMatch, 64> matches{};
    for (size_t i = 0; i < matches.size(); ++i) matches[i] = MatchClone(*consumer, primitives[i]);
    geometry->Add(capture, matches);
    if (geometry->status != Status::Complete) {
      try {
        REXLOG_INFO("retail-ui-geometry-rejected: generation={} status={} caller={:08X} "
                    "topology={} vertices={:08X} count={} stride={}", consumer->generation,
                    StatusName(geometry->status), capture.request.caller_lr, capture.request.topology,
                    capture.request.vertices, capture.request.vertex_count, capture.request.stride);
        // Bounded numeric backchain evidence only; never read code or payloads.
        for (size_t i = 0; i < 16; ++i) {
          uint32_t parent = 0, lr = 0;
          if (!Word(stack, 0, parent) || parent <= stack || uint64_t(parent) - stack > 1048576 ||
              parent < 8 || !Word(parent - 8, 0, lr)) break;
          REXLOG_INFO("retail-ui-geometry-rejected-frame: generation={} ordinal={} return={:08X} "
                      "within_consumer_stack={}", consumer->generation, i, lr, parent <= consumer_stack);
          stack = parent;
        }
      } catch (...) {}
    }
  } catch (...) { geometry->Invalidate(Status::CallbackException); }
}
}  // namespace thps8::retail_ui

extern "C" REX_FUNC(sub_82373380) {
  using namespace thps8::retail_ui;
  const bool scoped = ctx.lr == 0x82371a38;
  const auto original = ctx.r3.u32;
  __imp__sub_82373380(ctx, base);
  if (scoped) ObserveCommandClone(original, ctx.r3.u32, 0x8201b038);
}

extern "C" REX_FUNC(sub_822FC118) {
  using namespace thps8::retail_ui;
  ArenaEpoch key;
  if (enabled.load()) Observe([&] {
    std::lock_guard lock(mutex);
    if (Arenas() && (ctx.r3.u32 == commands_arena || ctx.r3.u32 == clones_arena)) {
      Position p;
      if (PositionAt(ctx.r3.u32, p)) key = epochs.BeginReset(ctx.r3.u32, (p.index + 1) % p.slots);
      else epochs.Invalidate();
    }
  });
  try { __imp__sub_822FC118(ctx, base); }
  catch (...) { Observe([&] { std::lock_guard lock(mutex); epochs.Invalidate(); }); throw; }
  const auto result = ctx;
  if (key.serial) Observe([&] {
    std::lock_guard lock(mutex);
    Position p;
    if (PositionAt(key.arena, p) && p.index == key.slot && p.cursor == p.base) epochs.FinishReset(key);
    else epochs.Invalidate();
  });
  ctx = result;
}

extern "C" REX_FUNC(sub_822FC068) {
  using namespace thps8::retail_ui;
  if (enabled.load()) Observe([&] {
    std::lock_guard lock(mutex);
    if (!Arenas() || ctx.r3.u32 == commands_arena || ctx.r3.u32 == clones_arena) epochs.Invalidate();
  });
  __imp__sub_822FC068(ctx, base);
}

extern "C" REX_FUNC(sub_822FCA20) {
  using namespace thps8::retail_ui;
  // Any observed allocator-family initialization invalidates old metadata,
  // including an allocator object recreated at a formerly used address.
  if (enabled.load()) Observe([&] { std::lock_guard lock(mutex); epochs.Invalidate(); });
  __imp__sub_822FCA20(ctx, base);
}

extern "C" REX_FUNC(sub_8235A7E8) {
  using namespace thps8::retail_ui;
  uint64_t generation = 0;
  if (producer && producer->valid && ctx.lr == 0x8235b62c && ctx.r3.u32 == kOwner) Observe([&] {
    auto& record = producer->record;
    uint32_t head = 0;
    Position command, clone;
    std::lock_guard lock(mutex);
    if (producer->thread && producer->thread == rex::runtime::ThreadState::Get() &&
        Arenas() && PositionAt(commands_arena, command) && PositionAt(clones_arena, clone) &&
        commands_arena == record.commands.arena && clones_arena == record.clones.arena &&
        command.index == record.commands.slot && clone.index == record.clones.slot &&
        Contains(command, ctx.r4.u32, 32) && Command(ctx.r4.u32, head)) {
      record.command = ctx.r4.u32; record.head = head;
      generation = epochs.Publish(record);
    }
    producer->valid = false;  // One publication per captured producer invocation.
  });
  try { __imp__sub_8235A7E8(ctx, base); }
  catch (...) { Observe([&] { std::lock_guard lock(mutex); epochs.Cancel(generation); }); throw; }
  const auto result = ctx;
  if (generation) {
    try { REXLOG_INFO("retail-ui-command-publish: generation={} observation={} command={:08X} "
                      "head={:08X} members={} scope={}", generation, producer->record.observation,
                      producer->record.command, producer->record.head, producer->record.count,
                      StatusName(producer->record.scope)); } catch (...) {}
  }
  ctx = result;
}

extern "C" REX_FUNC(sub_823719B0) {
  using namespace thps8::retail_ui;
  if (!enabled.load()) { __imp__sub_823719B0(ctx, base); return; }
  if (!(ctx.r6.u32 & 4)) {
    if (consumer) {
      // A producer reentering a consumer is not part of its observed packet.
      // Do not rely on the usual producer path being draw-free.
      if (geometry) geometry->Invalidate(Status::Partial);
      const auto* previous_consumer = consumer;
      auto* previous_geometry = geometry;
      const auto previous_budget = EnterObservedCommandDraw(0);
      consumer = nullptr; geometry = nullptr;
      try { __imp__sub_823719B0(ctx, base); }
      catch (...) {
        consumer = previous_consumer; geometry = previous_geometry;
        LeaveObservedCommandDraw(previous_budget); throw;
      }
      consumer = previous_consumer; geometry = previous_geometry;
      LeaveObservedCommandDraw(previous_budget);
      return;
    }
    if (producer) {
      producer->valid = false;
      __imp__sub_823719B0(ctx, base); return;
    }
    const auto sequence = Take();
    if (!sequence) { __imp__sub_823719B0(ctx, base); return; }
    Producer capture;
    capture.thread = rex::runtime::ThreadState::Get();
    capture.record.observation = sequence;
    capture.membership = CaptureMembership(Read, nullptr, roots[sequence].load());
    capture.record.scope = capture.membership.status;
    Observe([&] {
      std::lock_guard lock(mutex);
      Position command, clone;
      if (Arenas() && PositionAt(commands_arena, command) && PositionAt(clones_arena, clone)) {
        capture.record.commands = epochs.Epoch(commands_arena, command.index);
        capture.record.clones = epochs.Epoch(clones_arena, clone.index);
        capture.valid = capture.record.commands.serial && capture.record.clones.serial;
      }
    });
    producer = &capture;
    try { __imp__sub_823719B0(ctx, base); }
    catch (...) { producer = nullptr; throw; }
    producer = nullptr;
    return;
  }
  UiCommandRecord record;
  bool claimed = false, admitted = false;
  uint32_t head = 0, installed = 0;
  if (!consumer && ctx.lr == 0x8235ac80 && ctx.r6.u32 == 6 &&
      Command(ctx.r30.u32, head) && Word(0x82803a00, 0, installed) && head == installed) Observe([&] {
    std::lock_guard lock(mutex);
    if (Arenas()) {
      claimed = epochs.Claim(ctx.r30.u32, head, record);
      if (claimed) admitted = epochs.AdmitCapture(record.generation);
    }
  });
  const auto* previous = consumer;
  auto* previous_geometry = geometry;
  auto* previous_thread = consumer_thread;
  const auto previous_stack = consumer_stack;
  GeometryPacket packet;
  consumer = claimed ? &record : nullptr;
  geometry = admitted ? &packet : nullptr;
  consumer_thread = rex::runtime::ThreadState::Get();
  consumer_stack = ctx.r1.u32;
  const auto previous_budget = EnterObservedCommandDraw(admitted ? record.observation : 0);
  try { __imp__sub_823719B0(ctx, base); }
  catch (...) {
    consumer = previous; geometry = previous_geometry;
    consumer_thread = previous_thread; consumer_stack = previous_stack;
    LeaveObservedCommandDraw(previous_budget); throw;
  }
  const auto result = ctx;
  if (admitted) {
    try {
      std::lock_guard lock(mutex);
      if (!enabled.load() || !Arenas() || !epochs.Live(record.generation))
        packet.Invalidate(Status::Unavailable);
    } catch (...) { packet.Invalidate(Status::CallbackException); }
  }
  consumer = previous;
  geometry = previous_geometry;
  consumer_thread = previous_thread; consumer_stack = previous_stack;
  LeaveObservedCommandDraw(previous_budget);
  if (admitted) {
    try {
      REXLOG_INFO("retail-ui-geometry-packet: generation={} observation={} status={} ownership={} "
                  "draws={} quads={} matched={} unmatched={} scissor_incomplete={} elements={} "
                  "contract=cpu_envelopes_not_visible_or_present", record.generation, record.observation,
                  StatusName(packet.status), StatusName(packet.ownership_status), packet.draws,
                  packet.quads, packet.matched, packet.unmatched, packet.scissor_incomplete, packet.count);
      REXLOG_INFO("retail-ui-cpu-clip-packet: generation={} status={} shapes={} nonempty={} "
                  "contract=cached_rect_source_space_not_raster", record.generation,
                  StatusName(packet.clip_status), packet.shape_count, packet.nonempty_shapes);
      for (size_t i = 0; i < packet.count; ++i) {
        const auto& e = packet.entries[i];
        REXLOG_INFO("retail-ui-geometry-element: generation={} id={:08X} element={:08X} parent={:08X} "
                    "role={} quads={} xy=({},{},{},{})", record.generation, e.id, e.element, e.parent,
                    static_cast<unsigned>(e.role), e.quads, e.min_x, e.min_y, e.max_x, e.max_y);
        if (packet.clip_status == Status::Complete) {
          size_t nonempty = 0;
          CpuClipRect bounds;
          for (size_t j = 0; j < packet.shape_count; ++j) {
            const auto& shape = packet.shapes[j];
            if (shape.envelope != i || !shape.polygon.count) continue;
            for (size_t k = 0; k < shape.polygon.count; ++k) {
              const auto& p = shape.polygon.points[k];
              if (!nonempty && !k) bounds = {p.x, p.y, p.x, p.y};
              else {
                bounds.left = std::min(bounds.left, p.x); bounds.top = std::min(bounds.top, p.y);
                bounds.right = std::max(bounds.right, p.x); bounds.bottom = std::max(bounds.bottom, p.y);
              }
            }
            ++nonempty;
          }
          REXLOG_INFO("retail-ui-cpu-clip-element: generation={} id={:08X} role={} nonempty={} "
                      "xy=({},{},{},{}) contract=source_space_intersection_envelope", record.generation,
                      e.id, static_cast<unsigned>(e.role), nonempty,
                      bounds.left, bounds.top, bounds.right, bounds.bottom);
        }
      }
    } catch (...) {}
    try { REXLOG_INFO("retail-ui-command-consume: generation={} observation={} command={:08X} "
                      "head={:08X} members={} contract=observed_arena_epochs_not_present", record.generation,
                      record.observation, record.command, record.head, record.count); } catch (...) {}
  }
  ctx = result;
}
