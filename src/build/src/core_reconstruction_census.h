#pragma once

// Value-only observations of the conditional core reconstruction stores.
// No helper arithmetic, cross-visit continuity, guest writes or replay.
#include "rotation_matrix_census.h"

namespace thps8::core_reconstruction {
using rotation_matrix::Matrix;
using rotation_matrix::Controls;
using rotation_matrix::Gate;
using rotation_matrix::Budget;
using rotation_matrix::Decision;
using rotation_matrix::Range;
using rotation_matrix::Serial;
using rotation_matrix::Inc;
using rotation_matrix::ValidStride;
using Words = std::array<std::uint32_t, 4>;
struct Identity {
  core_clock::Identity core{};
  std::uint64_t object_visit = 0, core_entry = 0;
  std::uint32_t caller = 0, entry_sp = 0;
  bool operator==(const Identity &) const = default;
};
inline bool CallerAllowed(std::uint32_t caller) noexcept {
  return caller == 0x820F19F8 || caller == 0x820F2168 || caller == 0x820F3058;
}
inline bool ValidIdentity(const Identity &id) noexcept {
  return core_clock::Qualified(id.core) && Serial(id.core.iteration) &&
         Serial(id.core.ticket) && Serial(id.object_visit) && Serial(id.core_entry) &&
         CallerAllowed(id.caller) && Range(id.core.component, 2852, 16) &&
         Range(id.core.object, 312, 16) && Range(id.core.state, 28, 4) &&
         id.entry_sp > 192 && Range(id.entry_sp - 192, 192, 16);
}
enum class Stage { Seed, Copied };
inline bool SeamMatches(const Identity &id, Stage stage, std::uint32_t sp,
                        std::uint32_t component, std::uint32_t destination,
                        std::uint32_t matrix) noexcept {
  if (stage != Stage::Seed && stage != Stage::Copied) return false;
  return ValidIdentity(id) && sp == id.entry_sp - 192 &&
         component == id.core.component && matrix == component + 32 &&
         destination == component + (stage == Stage::Seed ? 48 : 64);
}
struct Snapshot {
  Matrix owner{}, core{};
  Words up96{}, target112{}, previous128{};
  std::uint32_t blend160 = 0, delta164 = 0, state_id = 0;
  Controls controls{};
};
struct Record {
  Identity identity{};
  std::uint64_t id = 0, publication = 0;
  Snapshot entry{}, seed{}, copied{}, returned{};
  bool begun = false, entry_seen = false, seed_seen = false, copied_seen = false,
       return_seen = false, normal_return = false, invalidated = false, nested = false;
  void Invalidate(bool reentry = false) noexcept { invalidated = true; nested |= reentry; }
  bool Begin(Identity value, Decision decision) noexcept {
    if (begun || invalidated || nested || normal_return || !ValidIdentity(value) ||
        !Serial(decision.id) || decision.publication > 128) {
      Invalidate(); return false;
    }
    identity = value; id = decision.id; publication = decision.publication;
    begun = true; return true;
  }
  bool Entry(const Snapshot &value) noexcept {
    if (!begun || normal_return || entry_seen || seed_seen || copied_seen || return_seen) {
      Invalidate(); return false;
    }
    entry = value; entry_seen = true; return true;
  }
  bool Capture(Stage stage, const Snapshot &value) noexcept {
    if (!begun || !entry_seen || normal_return || return_seen) {
      Invalidate(); return false;
    }
    if (stage == Stage::Seed && !seed_seen && !copied_seen) {
      seed = value; seed_seen = true; return true;
    }
    if (stage == Stage::Copied && seed_seen && !copied_seen) {
      copied = value; copied_seen = true; return true;
    }
    Invalidate(); return false;
  }
  // The conditional block can be absent. Retain the actual return image, but
  // do not turn an absent/missing store pair into a qualified reconstruction.
  bool Return(const Snapshot &value) noexcept {
    if (!begun || !entry_seen || normal_return || return_seen) {
      Invalidate(); return false;
    }
    returned = value; return_seen = true; return true;
  }
  void Complete() noexcept {
    if (!begun || normal_return) Invalidate();
    normal_return = true;
  }
  bool Qualified(bool live) const noexcept {
    return begun && publication && publication <= 128 && entry_seen && seed_seen &&
           copied_seen && return_seen && normal_return && !invalidated && live;
  }
  const char *Outcome(bool live) const noexcept {
    if (nested) return "nested";
    if (invalidated || !live) return "invalid_identity";
    if (!normal_return) return "unwind";
    if (!entry_seen) return "missing_entry";
    if (!seed_seen) return "seed_unobserved";
    if (!copied_seen) return "missing_copied";
    if (!return_seen) return "missing_return";
    return "normal";
  }
};
} // namespace thps8::core_reconstruction
