#pragma once

#include "core_displacement_census.h"
#include <array>
#include <cstdint>
#include <limits>

namespace thps8::collision_query {
using Words = displacement::Words;
inline void Increment(std::uint64_t &value, bool &saturated) noexcept {
  if (value == UINT64_MAX)
    saturated = true;
  else
    ++value;
}
inline bool QueryCaller(std::uint64_t caller) noexcept {
  return caller == 0x820F7D8C || caller == 0x820EBF24 || caller == 0x820F13A0;
}
inline bool QueryAddress(std::uint32_t component) noexcept {
  return component && !(component & 15) && component <= UINT32_MAX - 404;
}
inline bool CoreEntryMatches(std::uint64_t expected,
                             std::uint64_t current) noexcept {
  return expected && expected != UINT64_MAX && expected == current;
}
// Object invocation boundary, not allocator identity. Nested entry/exit retires
// the old generation permanently; saturated generations never admit again.
struct ObjectVisit {
  std::uint64_t generation = 0;
  std::uint32_t object = 0;
  unsigned depth = 0;
  bool saturated = false;
  void Enter(std::uint64_t caller, std::uint32_t owner) noexcept {
    Increment(generation, saturated);
    ++depth;
    object = !saturated && depth == 1 && caller == 0x82223B50 ? owner : 0;
  }
  void Exit() noexcept {
    Increment(generation, saturated);
    object = 0;
    --depth;
  }
  bool Matches(std::uint64_t expected, std::uint32_t owner) const noexcept {
    return !saturated && depth == 1 && generation && generation == expected &&
           owner && object == owner;
  }
};
inline bool ShapeArguments(std::uint64_t caller, std::uint32_t sp,
                           std::uint32_t segment,
                           std::uint32_t collector) noexcept {
  const unsigned offset = caller == 0x8221B5C0   ? 384
                          : caller == 0x8221B6D8 ? 256
                          : caller == 0x8221B7D8 ? 512
                                                 : 0;
  return offset && sp >= 192 && sp <= UINT32_MAX - offset &&
         segment == sp + 144 && collector == sp + offset;
}
struct Target {
  std::uint32_t object = 0, vtable = 0, target = 0;
};
template <typename T> struct Targets {
  std::array<T, 8> values{};
  std::uint64_t selected = 0, overflow = 0;
  unsigned stored = 0;
  bool saturated = false;
  void Add(T target) noexcept {
    Increment(selected, saturated);
    if (stored < values.size())
      values[stored++] = target;
    else
      Increment(overflow, saturated);
  }
};
struct Lifecycle {
  bool input = false, returned = false, invalidated = false;
  std::uint32_t result = 0;
  void Invalidate() noexcept { invalidated = true; }
  void Complete(std::uint32_t value) noexcept {
    returned = true;
    result = value;
  }
  const char *Outcome(bool identity) const noexcept {
    if (!returned)
      return "unwind";
    if (!identity || invalidated)
      return "invalid_identity";
    return input ? "normal" : "missing_input";
  }
};

// V301 value-only origin copied through the still-live V299 observer scopes.
struct TraversalOrigin {
  core_clock::Identity identity{};
  std::uint64_t query_id = 0, child_visit = 0, object_visit = 0;
  std::uint32_t query = 0, cache = 0;
  bool operator==(const TraversalOrigin &) const = default;
};
namespace traversal {
inline std::uint64_t ReserveSerial(std::uint64_t &serial,
                                   bool &saturated) noexcept {
  if (serial >= UINT64_MAX - 1) {
    saturated = true;
    return 0;
  }
  return ++serial;
}
enum class Kind : unsigned { Filter, Provider, Child20, Child24 };
inline unsigned Bit(Kind kind) noexcept { return 1u << unsigned(kind); }
inline bool ValidStride(std::uint32_t stride) noexcept {
  return stride && stride <= 65536;
}
inline bool SampleLeaf(std::uint64_t leaf, std::uint32_t stride) noexcept {
  return leaf && ValidStride(stride) && (leaf <= 8 || leaf % stride == 0);
}
inline bool FrameAddress(std::uint32_t entry_sp, std::uint32_t size) noexcept {
  return !(entry_sp & 15) && size && entry_sp >= size;
}
inline bool RecursiveNode(std::uint64_t caller, std::uint32_t node,
                          std::uint32_t r31, std::uint32_t r27,
                          std::uint32_t r28) noexcept {
  return caller == 0x824A51B0
             ? node == std::uint32_t(r31 + std::uint32_t(r27 - r28))
             : caller == 0x824A52DC && node == r31;
}
struct Chain {
  std::uint64_t id = 0, ordinal = 0, frame = 0, parent_frame = 0;
  unsigned depth = 0, selected = 0, returned = 0, pending = 0,
           retired_pending = 0;
  std::uint32_t key = 0, child = 0, feedback_bits = 0, collector_before = 0;
  std::array<Target, 4> targets{};
  std::array<std::uint32_t, 4> return_r3{};
  bool invalidated = false, link = false, feedback = false,
       collector_before_valid = false;
  void Retire() noexcept {
    if (HasPending())
      ++retired_pending;
    invalidated = true;
    pending = 0;
    link = false;
  }
  bool HasPending() const noexcept { return pending || link; }
  bool Select(Kind kind, Target target) noexcept {
    const auto bit = Bit(kind);
    if (invalidated || pending || (selected & bit) || !target.target ||
        (kind == Kind::Filter && selected) ||
        (kind == Kind::Provider && (selected & ~(Bit(Kind::Filter)))) ||
        ((kind == Kind::Child20 || kind == Kind::Child24) &&
         (!link || target.object != child ||
          (selected & (Bit(Kind::Child20) | Bit(Kind::Child24)))))) {
      Retire();
      return false;
    }
    if (kind == Kind::Child20 || kind == Kind::Child24)
      link = false;
    selected |= bit;
    pending = unsigned(kind) + 1;
    targets[unsigned(kind)] = target;
    return true;
  }
  bool Returned(Kind kind, std::uint32_t value) noexcept {
    if (invalidated || pending != unsigned(kind) + 1) {
      Retire();
      return false;
    }
    returned |= Bit(kind);
    return_r3[unsigned(kind)] = value;
    pending = 0;
    if (kind == Kind::Provider) {
      child = value;
      link = value != 0;
    }
    return true;
  }
  bool Feedback(std::uint32_t value) noexcept {
    if (invalidated || feedback || !(returned & Bit(Kind::Child24))) {
      Retire();
      return false;
    }
    feedback = true;
    feedback_bits = value;
    return true;
  }
};
struct LeafBudget {
  static constexpr unsigned kLeaves = 128, kChains = 16;
  std::uint64_t published = 0, suppressed = 0;
  bool saturated = false;
  bool Admit() noexcept {
    if (published < kLeaves) {
      ++published;
      return true;
    }
    Increment(suppressed, saturated);
    return false;
  }
};
} // namespace traversal
} // namespace thps8::collision_query
