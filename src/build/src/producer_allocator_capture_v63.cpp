#include "producer_allocator_capture_v63.h"

#include <array>

namespace thps8::producer_allocator_capture_v63 {
namespace {

struct Frame {
  std::uint64_t id = 0;
  std::uint32_t expected_pool = 0;
  State state = State::None;
  std::uintptr_t allocation = 0;
  Counters counters{};
  bool in_capture = false;
  bool captured = false;
};

struct ThreadState {
  std::array<Frame, kMaximumScopeDepth> frames{};
  std::size_t depth = 0;
  std::uint64_t next_id = 1;
  Counters counters{};
};

thread_local ThreadState tls;

void Count(Counters &counters, State state) noexcept {
  switch (state) {
  case State::Complete: ++counters.complete; break;
  case State::NullResult: ++counters.null_results; break;
  case State::Foreign: ++counters.foreign; break;
  case State::MissingScope: ++counters.missing_scope; break;
  case State::Nested: ++counters.nested; break;
  case State::Duplicate: ++counters.duplicate; break;
  case State::Overflow: ++counters.overflow; break;
  case State::Order: ++counters.order; break;
  case State::OriginalThrew: ++counters.original_threw; break;
  case State::None: break;
  }
}

void Record(Frame *frame, State state, bool update_frame_state = true) noexcept {
  Count(tls.counters, state);
  if (frame != nullptr) {
    if (update_frame_state)
      frame->state = state;
    Count(frame->counters, state);
  }
}

ScopeSnapshot Snapshot(const Frame &frame) noexcept {
  return {.state = frame.state,
          .allocation = frame.allocation,
          .counters = frame.counters,
          .active = true};
}

Frame *TopFor(ScopeTicket ticket) noexcept {
  if (tls.depth == 0 || ticket.id == 0)
    return nullptr;
  Frame &top = tls.frames[tls.depth - 1];
  return top.id == ticket.id ? &top : nullptr;
}

} // namespace

ScopeTicket BeginScope(std::uint32_t expected_pool,
                       bool canonical_context_accepted) noexcept {
  if (tls.depth == kMaximumScopeDepth) {
    Count(tls.counters, State::Overflow);
    return {.rejected = State::Overflow};
  }

  Frame &frame = tls.frames[tls.depth++];
  frame = {};
  frame.id = tls.next_id++;
  if (frame.id == 0)
    frame.id = tls.next_id++;
  frame.expected_pool = expected_pool;
  if (expected_pool == 0 || !canonical_context_accepted)
    frame.state = State::Foreign;
  return {.id = frame.id};
}

ScopeSnapshot SnapshotScope(ScopeTicket ticket) noexcept {
  if (ticket.rejected != State::None)
    return {.state = ticket.rejected, .counters = tls.counters};
  if (Frame *frame = TopFor(ticket))
    return Snapshot(*frame);
  Count(tls.counters, State::Order);
  return {.state = State::Order};
}

ScopeSnapshot EndScope(ScopeTicket ticket) noexcept {
  if (ticket.rejected != State::None)
    return {.state = ticket.rejected, .counters = tls.counters};
  Frame *frame = TopFor(ticket);
  if (frame == nullptr) {
    Count(tls.counters, State::Order);
    return {.state = State::Order};
  }
  ScopeSnapshot result = Snapshot(*frame);
  result.active = false;
  *frame = {};
  --tls.depth;
  return result;
}

Counters ThreadCounters() noexcept { return tls.counters; }

State CaptureObjectAllocation(const CaptureOps &ops, void *guest_context,
                              std::uint8_t *base,
                              std::uint64_t link_register, std::uint32_t pool,
                              std::uint32_t size, std::uint32_t r5,
                              std::uint32_t r6) {
  Frame *frame = tls.depth == 0 ? nullptr : &tls.frames[tls.depth - 1];
  State preliminary = State::None;
  bool update_frame_state = true;
  const bool exact_call =
      frame != nullptr && link_register == kCanonicalLinkRegister &&
      pool == frame->expected_pool && size == kCanonicalSize &&
      r5 == kCanonicalR5 && r6 == kCanonicalR6;
  if (frame == nullptr) {
    preliminary = State::MissingScope;
  } else if (frame->state == State::Foreign || !exact_call) {
    preliminary = State::Foreign;
    // Generic allocator traffic inside a valid producer scope is diagnostic,
    // not terminal. It must neither block the exact call nor erase its result.
    update_frame_state = frame->state == State::Foreign;
  } else if (frame->in_capture) {
    preliminary = State::Nested;
  } else if (frame->captured) {
    preliminary = State::Duplicate;
  }

  ++tls.counters.calls;
  if (frame != nullptr)
    ++frame->counters.calls;

  const bool owns_capture = frame != nullptr && !frame->in_capture;
  if (owns_capture)
    frame->in_capture = true;
  try {
    ops.original(ops.original_context, guest_context, base);
  } catch (...) {
    if (owns_capture)
      frame->in_capture = false;
    // A throwing invocation has exactly one outcome. Only nonexact foreign
    // traffic is harmless to an earlier valid terminal observation; a second
    // exact attempt must poison the scope even when its retail call throws.
    const bool poison_frame = preliminary != State::Foreign;
    Record(frame, State::OriginalThrew, poison_frame);
    throw;
  }
  if (owns_capture)
    frame->in_capture = false;

  if (preliminary != State::None) {
    Record(frame, preliminary, update_frame_state);
    return preliminary;
  }

  frame->captured = true;
  frame->allocation = ops.read_result == nullptr
                          ? 0
                          : ops.read_result(ops.result_context, guest_context);
  const State result =
      frame->allocation == 0 ? State::NullResult : State::Complete;
  Record(frame, result);
  return result;
}

} // namespace thps8::producer_allocator_capture_v63
