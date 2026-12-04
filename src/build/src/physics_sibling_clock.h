#pragma once

#include "core_physics_clock.h"
#include <array>
#include <limits>

namespace thps8::sibling_clock {

enum class Kind { Adjustment, Rotation };

template <typename T> inline void IncrementSaturated(T &value) noexcept {
  if (value != std::numeric_limits<T>::max())
    ++value;
}

struct AxisSnapshot {
  std::array<std::uint32_t, 3> target{}, rate{}, accumulated{};
  unsigned active_mask = 0;
  bool valid = false;
};

inline unsigned ActiveAxisMask(std::array<std::uint32_t, 3> words) noexcept {
  return unsigned((words[0] >> 24) != 0) |
         (unsigned((words[1] >> 24) != 0) << 1) |
         (unsigned((words[2] >> 24) != 0) << 2);
}

struct LoadRecord {
  unsigned loads = 0, applied = 0, rejected = 0;
  std::array<std::uint32_t, 3> original{}, used{};
  void Loaded(std::uint32_t bits) noexcept {
    if (loads < original.size()) {
      original[loads] = bits;
      used[loads] = bits;
    }
    IncrementSaturated(loads);
  }
  void Applied(std::uint32_t bits) noexcept {
    if (loads && loads <= used.size())
      used[loads - 1] = bits;
    IncrementSaturated(applied);
  }
  void Rejected() noexcept { IncrementSaturated(rejected); }
};

inline bool OwnInvocationLoad(Kind expected, Kind actual,
                              std::uint32_t expected_component,
                              std::uint32_t actual_component,
                              unsigned depth) noexcept {
  return expected == actual && expected_component == actual_component &&
         depth == 1;
}

class CensusBudget {
public:
  static constexpr unsigned kLimit = 256;
  enum class Decision { Skip, Publish, Saturated };
  Decision Admit(bool has_loads) noexcept {
    if (!has_loads)
      return Decision::Skip;
    if (published < kLimit) {
      ++published;
      return Decision::Publish;
    }
    IncrementSaturated(suppressed);
    return suppressed == 1 ? Decision::Saturated : Decision::Skip;
  }
  std::uint64_t published = 0, suppressed = 0, errors = 0;
};

struct Identity {
  core_clock::Identity core{};
  std::uint32_t component = 0, vtable = 0, type = 0, object = 0;
  friend bool operator==(Identity, Identity) = default;
};

inline bool Qualified(Kind kind, const Identity &identity) noexcept {
  return core_clock::Qualified(identity.core) && identity.component &&
         identity.object == identity.core.object &&
         identity.vtable ==
             (kind == Kind::Adjustment ? 0x82002794 : 0x82003034) &&
         identity.type == (kind == Kind::Adjustment ? 0x9F9CC949 : 0x52D61A0D);
}

// Value-only publication, never a pointer to the expired core update scope.
// A single latest certificate deliberately rejects out-of-order/multi-owner
// consumers instead of inventing ownership from ambient global values.
class Certificate {
public:
  void Invalidate() noexcept { valid_ = false; }
  bool Publish(core_clock::Identity core, std::uint32_t ambient,
               std::uint32_t scale, std::uint32_t replacement) noexcept {
    valid_ = false;
    core_clock::Patch check;
    if (!check.Begin(core, ambient, ambient, std::bit_cast<float>(scale)) ||
        replacement != check.replacement())
      return false;
    core_ = core;
    ambient_ = ambient;
    scale_ = scale;
    replacement_ = replacement;
    valid_ = true;
    return true;
  }
  bool Matches(const core_clock::Identity &core) const noexcept {
    return valid_ && core == core_;
  }
  bool Replacement(const core_clock::Identity &core, double loaded,
                   std::uint32_t ambient, std::uint32_t scale,
                   double &replacement) const noexcept {
    if (!Matches(core) || ambient != ambient_ || scale != scale_ ||
        !std::isfinite(loaded) || loaded <= 0 ||
        loaded != double(std::bit_cast<float>(ambient_)))
      return false;
    replacement = double(std::bit_cast<float>(replacement_));
    return true;
  }

private:
  core_clock::Identity core_{};
  std::uint32_t ambient_ = 0, scale_ = 0, replacement_ = 0;
  bool valid_ = false;
};

// Bind publication to one actual object-update invocation, not merely its
// object address and iteration. Nested object visits conservatively retire
// the outer certificate; returning from them never restores an older value.
class ObjectUpdateBoundary {
public:
  explicit ObjectUpdateBoundary(Certificate &certificate) noexcept
      : certificate_(certificate) {
    certificate_.Invalidate();
  }
  ~ObjectUpdateBoundary() { certificate_.Invalidate(); }
  ObjectUpdateBoundary(const ObjectUpdateBoundary &) = delete;
  ObjectUpdateBoundary &operator=(const ObjectUpdateBoundary &) = delete;

private:
  Certificate &certificate_;
};

inline bool EntryAllowed(Kind kind, const Identity &identity,
                         const Certificate &certificate, std::uint64_t caller,
                         unsigned depth, bool phase,
                         bool flags_clear) noexcept {
  return caller == 0x8221E564 && depth == 1 && phase && flags_clear &&
         Qualified(kind, identity) && certificate.Matches(identity.core);
}

inline bool LoadAllowed(Kind kind, unsigned reads, unsigned helper_depth,
                        bool helper_admitted) noexcept {
  return kind == Kind::Adjustment
             ? reads == 0 && helper_depth == 1 && helper_admitted
             : reads < 3 && helper_depth == 0;
}

inline bool AdjustmentHelperAllowed(std::uint64_t caller,
                                    std::uint32_t component,
                                    const Identity &identity) noexcept {
  return caller == 0x820CE498 && component == identity.component;
}
} // namespace thps8::sibling_clock
