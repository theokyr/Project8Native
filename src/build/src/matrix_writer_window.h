#pragma once

// Bounded diagnostic window, not allocation-lifetime proof or scheduler credit.
// Every selected event is retained; there is no sampling inside a window.
#include "finalizer_matrix_census.h"

namespace thps8::matrix_writer_window {
using finalizer_matrix::Matrix;
using finalizer_matrix::Controls;
using finalizer_matrix::Range;
using finalizer_matrix::Serial;
using finalizer_matrix::Inc;
using finalizer_matrix::ValidStride;
constexpr std::uint32_t kMaxWindows = 128, kMaxEvents = 128;
struct Anchor {
  core_clock::Identity core{};
  std::uint64_t object_visit = 0, core_entry = 0;
  std::uint32_t finalizer = 0, dispatch_sp = 0;
};
inline bool ValidAnchor(const Anchor &a) noexcept {
  return core_clock::Qualified(a.core) && Serial(a.core.iteration) &&
         a.core.iteration < UINT64_MAX - 1 && Serial(a.core.ticket) &&
         a.core.ticket < UINT64_MAX - 1 && Serial(a.object_visit) &&
         Serial(a.core_entry) && Range(a.core.object, 312, 16) &&
         Range(a.core.component, 2852, 16) && Range(a.finalizer, 32, 4) &&
         Range(a.dispatch_sp, 160, 16);
}
inline bool SameStorage(const core_clock::Identity &a,
                        const core_clock::Identity &b) noexcept {
  // Deliberately excludes visit/ticket: equal fields do not prove allocation life.
  return a.thread == b.thread && a.object == b.object &&
         a.object_vtable == b.object_vtable && a.component == b.component &&
         a.vtable == b.vtable && a.type == b.type && a.state == b.state;
}
struct Dispatch {
  std::uint64_t id = 0;
  std::uint32_t component = 0, vtable = 0, type = 0, target = 0, sp = 0;
};
struct Budget {
  std::uint64_t eligible = 0, selected = 0, reserved = 0, skipped = 0, suppressed = 0;
  bool saturated = false;
  std::uint64_t Next(std::uint32_t stride) noexcept {
    if (!ValidStride(stride) || saturated || eligible >= UINT64_MAX - 1) {
      saturated = true; return 0;
    }
    ++eligible;
    if (eligible > 8 && eligible % stride) { Inc(skipped, saturated); return 0; }
    Inc(selected, saturated);
    if (reserved >= kMaxWindows) { Inc(suppressed, saturated); return 0; }
    return ++reserved;
  }
};
struct Record {
  Anchor anchor{};
  Dispatch dispatch{};
  std::uint64_t window = 0, publication = 0, events = 0, dispatches = 0;
  std::uint64_t next_visit = 0, next_iteration = 0, next_ticket = 0;
  bool begun = false, closed = false, anchor_returned = false,
       anchor_visit_returned = false, next_visit_seen = false, rotation_seen = false,
       invalidated = false, nested = false, event_overflow = false, timed_out = false;
  const char *outcome = "open";
  bool Begin(const Anchor &a, std::uint64_t id, std::uint64_t reservation) noexcept {
    if (begun || closed || invalidated || !ValidAnchor(a) || !Serial(id) ||
        !reservation || reservation > kMaxWindows) {
      invalidated = true;
      Close("invalid_begin", true); return false;
    }
    anchor = a; window = id; publication = reservation; begun = true; return true;
  }
  void Close(const char *reason, bool invalid = false) noexcept {
    if (closed) return;
    outcome = reason; invalidated |= invalid; closed = true;
  }
  void Nested() noexcept { nested = true; Close("nested", true); }
  bool Event() noexcept {
    if (!begun || closed) return false;
    if (events >= kMaxEvents) {
      event_overflow = true; Close("event_overflow", true); return false;
    }
    ++events; return true;
  }
  bool AnchorReturned() noexcept {
    if (!begun || closed || anchor_returned || anchor_visit_returned) {
      Close("anchor_return_order", true); return false;
    }
    anchor_returned = true; return true;
  }
  bool VisitReturned(std::uint64_t visit) noexcept {
    if (!begun || closed) return false;
    if (visit == anchor.object_visit && anchor_returned && !anchor_visit_returned &&
        !dispatch.id) { anchor_visit_returned = true; return true; }
    Close("visit_ended_before_rotation", true); return false;
  }
  bool NextVisit(std::uint64_t visit, std::uint64_t iteration,
                 std::uint64_t ticket) noexcept {
    if (!begun || closed || !anchor_visit_returned || next_visit_seen ||
        !Serial(visit) || visit <= anchor.object_visit ||
        iteration != anchor.core.iteration + 1 || ticket != anchor.core.ticket + 1) {
      Close("unexpected_next_visit", true); return false;
    }
    next_visit_seen = true; next_visit = visit;
    next_iteration = iteration; next_ticket = ticket; return true;
  }
  bool BeginDispatch(Dispatch value) noexcept {
    if (!begun || closed || !anchor_returned || dispatch.id ||
        (anchor_visit_returned && !next_visit_seen) ||
        dispatches >= UINT64_MAX - 1 || !value.component || !value.target) {
      Close("dispatch_order", true); return false;
    }
    value.id = ++dispatches; dispatch = value; return true;
  }
  bool ReturnDispatch(std::uint32_t sp, std::uint32_t component) noexcept {
    if (!begun || closed || !dispatch.id || sp != dispatch.sp ||
        component != dispatch.component) {
      Close("dispatch_return_mismatch", true); return false;
    }
    dispatch = {}; return true;
  }
  bool Rotation() noexcept {
    if (!begun || closed || !next_visit_seen || !dispatch.id ||
        dispatch.target != 0x82113C28) {
      Close("rotation_order", true); return false;
    }
    rotation_seen = true; Close("rotation_before_matrix"); return true;
  }
  void EndIteration(std::uint64_t iteration) noexcept {
    if (begun && !closed && iteration >= anchor.core.iteration + 1) {
      timed_out = true; Close("next_iteration_timeout", true);
    }
  }
};
} // namespace thps8::matrix_writer_window
