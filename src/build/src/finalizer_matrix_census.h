#pragma once

// Passive finalizer observations only. No normalization model, guest write,
// cross-visit lifetime claim, replay, or scheduler credit.
#include "rotation_matrix_census.h"

namespace thps8::finalizer_matrix {
using rotation_matrix::Matrix;
using rotation_matrix::Controls;
using rotation_matrix::Gate;
using rotation_matrix::Budget;
using rotation_matrix::Decision;
using rotation_matrix::Range;
using rotation_matrix::Serial;
using rotation_matrix::Inc;
using rotation_matrix::ValidStride;
struct Identity {
  core_clock::Identity core{};
  std::uint64_t object_visit = 0, core_entry = 0;
  std::uint32_t component = 0, vtable = 0, type = 0, state_link = 0, entry_sp = 0;
  bool operator==(const Identity &) const = default;
};
inline bool ValidIdentity(const Identity &id) noexcept {
  return core_clock::Qualified(id.core) && Serial(id.core.iteration) &&
         Serial(id.core.ticket) && Serial(id.object_visit) && Serial(id.core_entry) &&
         id.vtable == 0x82002B70 && id.type == 0x9B373E58 &&
         id.state_link == id.core.state && Range(id.component, 32, 4) &&
         Range(id.core.component, 2852, 16) && Range(id.core.object, 312, 16) &&
         Range(id.state_link, 32, 4) && id.entry_sp > 112 &&
         Range(id.entry_sp - 112, 112, 16);
}
inline bool SeamMatches(const Identity &id, std::uint32_t sp,
                        std::uint32_t component) noexcept {
  return ValidIdentity(id) && sp == id.entry_sp - 112 && component == id.component;
}
struct Snapshot {
  Matrix owner{}, core{}, published{};
  Controls controls{};
};
enum class Stage { Before, Normalized, Repaired, Published };
struct Record {
  Identity identity{};
  std::uint64_t id = 0, publication = 0;
  Snapshot entry{}, before{}, normalized{}, repaired{}, published{};
  std::uint32_t predicate = 0;
  bool begun = false, entry_seen = false, before_seen = false,
       normalized_seen = false, repaired_seen = false, published_seen = false,
       normal_return = false, invalidated = false, nested = false;
  bool Begin(Identity value, Decision decision) noexcept {
    if (begun || invalidated || nested || normal_return || !ValidIdentity(value) ||
        !Serial(decision.id) || decision.publication > 128) {
      Invalidate(); return false;
    }
    identity = value; id = decision.id; publication = decision.publication;
    begun = true; return true;
  }
  void Invalidate(bool reentry = false) noexcept { invalidated = true; nested |= reentry; }
  bool Entry(const Snapshot &value) noexcept {
    if (!begun || normal_return || entry_seen || before_seen || normalized_seen ||
        repaired_seen || published_seen) { Invalidate(); return false; }
    entry = value; entry_seen = true; return true;
  }
  bool Capture(Stage stage, const Snapshot &value, std::uint32_t raw = 0) noexcept {
    if (!begun || normal_return || !entry_seen) { Invalidate(); return false; }
    switch (stage) {
    case Stage::Before:
      if (before_seen || normalized_seen || repaired_seen || published_seen) break;
      before = value; before_seen = true; return true;
    case Stage::Normalized:
      if (!before_seen || normalized_seen || repaired_seen || published_seen) break;
      normalized = value; normalized_seen = true; return true;
    case Stage::Repaired:
      if (!normalized_seen || repaired_seen || published_seen) break;
      repaired = value; predicate = raw; repaired_seen = true; return true;
    case Stage::Published:
      if (!repaired_seen || published_seen) break;
      published = value; published_seen = true; return true;
    }
    Invalidate(); return false;
  }
  void Complete() noexcept {
    if (!begun || normal_return) Invalidate();
    normal_return = true;
  }
  bool Qualified(bool live) const noexcept {
    return begun && publication && publication <= 128 &&
           entry_seen && before_seen && normalized_seen && repaired_seen &&
           published_seen && normal_return && !invalidated && live;
  }
  const char *Outcome(bool live) const noexcept {
    if (nested) return "nested";
    if (invalidated || !live) return "invalid_identity";
    if (!normal_return) return "unwind";
    if (!entry_seen) return "missing_entry";
    if (!before_seen) return "missing_before";
    if (!normalized_seen) return "missing_normalized";
    if (!repaired_seen) return "missing_repaired";
    if (!published_seen) return "missing_published";
    return "normal";
  }
};
} // namespace thps8::finalizer_matrix
