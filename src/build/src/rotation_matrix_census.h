#pragma once

// Value-only V305 passive capture. No matrix arithmetic, second guest step,
// scheduler credit, SDK dependency, or borrowed lifetime pointers.
#include "physics_sibling_clock.h"
#include <array>
#include <cstdint>
#include <limits>

namespace thps8::rotation_matrix {
using Matrix = std::array<std::uint32_t, 16>; // Memory-order guest XYZW rows.
struct Controls {
  std::uint32_t host = 0, guest = 0;
  bool native_backend = false;
};
struct Axes {
  std::array<std::uint32_t, 3> target{}, rate{}, accumulator{};
  unsigned active = 0;
  bool operator==(const Axes &) const = default;
};
struct Identity {
  sibling_clock::Identity sibling{};
  std::uint64_t object_visit = 0, core_entry = 0, sibling_entry = 0;
  std::uint32_t entry_sp = 0;
  bool operator==(const Identity &) const = default;
};
inline bool Serial(std::uint64_t value) noexcept { return value && value != UINT64_MAX; }
inline bool Range(std::uint32_t address, std::uint32_t bytes,
                  std::uint32_t alignment) noexcept {
  return address && bytes && alignment && !(alignment & (alignment - 1)) &&
         !(address & (alignment - 1)) && address <= UINT32_MAX - (bytes - 1);
}
inline bool ValidIdentity(const Identity &id) noexcept {
  return sibling_clock::Qualified(sibling_clock::Kind::Rotation, id.sibling) &&
         Serial(id.sibling.core.iteration) && Serial(id.sibling.core.ticket) &&
         Serial(id.object_visit) && Serial(id.core_entry) && Serial(id.sibling_entry) &&
         Range(id.sibling.component, 88, 4) &&
         Range(id.sibling.object, 208, 16) &&
         Range(id.sibling.core.component, 96, 16) &&
         id.entry_sp > 224 && Range(id.entry_sp - 224, 224, 16);
}
inline bool SeamMatches(const Identity &id, std::uint32_t sp,
                        std::uint32_t component, std::uint32_t axis,
                        std::uint32_t active_word) noexcept {
  return ValidIdentity(id) && sp == id.entry_sp - 224 &&
         component == id.sibling.component && axis == 1 &&
         active_word == component + 60;
}
inline void Inc(std::uint64_t &value, bool &saturated) noexcept {
  if (value == UINT64_MAX) saturated = true;
  else ++value;
}
inline std::uint64_t Reserve(std::uint64_t &value, bool &saturated) noexcept {
  if (value >= UINT64_MAX - 1) { saturated = true; return 0; }
  return ++value;
}
struct Gate {
  std::uint64_t generation = 0;
  unsigned depth = 0;
  bool saturated = false;
  std::uint64_t Enter() noexcept {
    if (depth == std::numeric_limits<unsigned>::max()) { saturated = true; return 0; }
    ++depth;
    const auto token = Reserve(generation, saturated);
    return depth == 1 && !saturated ? token : 0;
  }
  void Exit() noexcept { if (depth) --depth; else saturated = true; }
  bool Matches(std::uint64_t token) const noexcept {
    return !saturated && depth == 1 && Serial(token) && token == generation;
  }
};
inline bool ValidStride(std::uint32_t stride) noexcept { return stride && stride <= 1024; }
struct Decision { std::uint64_t id = 0, publication = 0; };
struct Budget {
  std::uint64_t admitted = 0, selected = 0, reserved = 0, skipped = 0, suppressed = 0;
  bool saturated = false;
  Decision Next(std::uint32_t stride) noexcept {
    if (!ValidStride(stride)) return {};
    const auto id = Reserve(admitted, saturated);
    if (!id) return {};
    if (id > 8 && id % stride) { Inc(skipped, saturated); return {id, 0}; }
    Inc(selected, saturated);
    if (reserved >= 128) { Inc(suppressed, saturated); return {id, 0}; }
    return {id, ++reserved};
  }
};

// Decode an exactly promoted binary32 using integers only. Unsupported binary64
// values retain their raw bits but cannot claim an exact f32 observation.
inline bool PromotedBinary32(std::uint64_t bits, std::uint32_t &word) noexcept {
  const auto sign = std::uint32_t(bits >> 32) & 0x80000000u;
  const auto exponent = unsigned((bits >> 52) & 2047);
  const auto fraction = bits & 0x000FFFFFFFFFFFFFull;
  if (!exponent) {
    if (fraction) return false;
    word = sign; return true;
  }
  if (exponent == 2047) {
    if (fraction & ((std::uint64_t(1) << 29) - 1)) return false;
    word = sign | 0x7F800000u | std::uint32_t(fraction >> 29); return true;
  }
  const int power = int(exponent) - 1023;
  if (power < -149 || power > 127) return false;
  const auto mantissa = (std::uint64_t(1) << 52) | fraction;
  const unsigned shift = power >= -126 ? 29 : unsigned(-power - 97);
  if (mantissa & ((std::uint64_t(1) << shift) - 1)) return false;
  const auto payload = std::uint32_t(mantissa >> shift);
  word = sign | (power >= -126 ? (std::uint32_t(power + 127) << 23) |
                                    (payload & 0x7FFFFF) : payload);
  return true;
}
struct Scalar {
  Axes axes{};
  Controls controls{};
  std::uint64_t delta64 = 0, rate64 = 0, angle64 = 0;
  std::uint32_t delta = 0, rate = 0, angle = 0;
  bool exact = false;
};
struct Before {
  Matrix rotation{}, owner{}, core{};
  Axes axes{};
  Controls controls{};
};
struct After {
  Matrix owner{}, core{};
  Axes axes{};
  Controls controls{};
};
struct Record {
  Identity identity{};
  std::uint64_t id = 0, publication = 0;
  Axes entry{};
  Controls entry_controls{};
  Scalar scalar{};
  Before before{};
  After after{};
  bool begun = false, scalar_seen = false, before_seen = false, after_seen = false,
       normal_return = false, invalidated = false, nested = false;
  bool Begin(Identity value, Decision decision, Axes axes, Controls controls) noexcept {
    if (begun || invalidated || nested || normal_return || !ValidIdentity(value) || !Serial(decision.id) ||
        decision.publication > 128 || axes.active != 2) return false;
    identity = value; id = decision.id; publication = decision.publication;
    entry = axes; entry_controls = controls; begun = true; return true;
  }
  void Invalidate(bool reentry = false) noexcept { invalidated = true; nested |= reentry; }
  bool ScalarInput(const Scalar &value) noexcept {
    if (!begun || normal_return || scalar_seen || before_seen || after_seen) { Invalidate(); return false; }
    scalar = value; scalar_seen = true; return true;
  }
  bool MatrixInput(const Before &value) noexcept {
    if (!begun || normal_return || !scalar_seen || before_seen || after_seen) { Invalidate(); return false; }
    before = value; before_seen = true; return true;
  }
  bool MatrixOutput(const After &value) noexcept {
    if (!begun || normal_return || !before_seen || after_seen) { Invalidate(); return false; }
    after = value; after_seen = true; return true;
  }
  void Complete() noexcept {
    if (!begun || normal_return) Invalidate();
    normal_return = true;
  }
  bool ActiveY() const noexcept {
    return entry.active == 2 && scalar.axes.active == 2 &&
           before.axes.active == 2 && after.axes.active == 2;
  }
  bool Qualified(bool live) const noexcept {
    return begun && scalar_seen && before_seen && after_seen && normal_return &&
           !invalidated && live && ActiveY();
  }
  const char *Outcome(bool live) const noexcept {
    if (nested) return "nested";
    if (invalidated || !live) return "invalid_identity";
    if (!normal_return) return "unwind";
    if (!scalar_seen) return "missing_scalar";
    if (!before_seen) return "missing_before";
    if (!after_seen) return "missing_after";
    if (!ActiveY()) return "active_axis_changed";
    return "normal";
  }
};
} // namespace thps8::rotation_matrix
