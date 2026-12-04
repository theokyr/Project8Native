#pragma once

#include "core_physics_clock.h"
#include <array>
#include <cstdint>
#include <limits>

namespace thps8::displacement {
using Words = std::array<std::uint32_t, 4>;
enum class Verdict : unsigned {
  Match,
  Mismatch,
  Nonfinite,
  UnderflowExcluded,
  UnsupportedMode
};
struct LaneResult {
  std::uint32_t expected = 0;
  Verdict verdict = Verdict::UnsupportedMode;
};

template <typename T> inline void Increment(T &counter) noexcept {
  if (counter != std::numeric_limits<T>::max())
    ++counter;
}

// VectorMaskL reverses all 16 loaded bytes. A host u32 is already the correct
// binary32 bit pattern; reversing lane order (not another byte swap) gives
// XYZW.
inline Words GuestLanes(Words host) noexcept {
  return {host[3], host[2], host[1], host[0]};
}

inline std::uint64_t RoundEven(std::uint64_t value, unsigned shift) noexcept {
  if (!shift)
    return value;
  if (shift >= 64)
    return 0;
  const auto quotient = value >> shift;
  const auto remainder = value & ((std::uint64_t{1} << shift) - 1);
  const auto halfway = std::uint64_t{1} << (shift - 1);
  return quotient +
         (remainder > halfway || (remainder == halfway && (quotient & 1)));
}

// Integer-only binary32 multiplication witness for the observed RN+DAZ+FTZ
// host mode. No host floating-point calculation or environment modification.
// NaN/Inf inputs and tiny nonzero products are explicitly unqualified rather
// than claiming payload/tininess semantics beyond this bounded verifier.
inline LaneResult Verify(std::uint32_t velocity, std::uint32_t delta,
                         std::uint32_t observed, bool supported_mode) noexcept {
  if (!supported_mode)
    return {};
  const auto va = (velocity >> 23) & 255, vb = (delta >> 23) & 255;
  if (va == 255 || vb == 255)
    return {0, Verdict::Nonfinite};
  const auto sign = (velocity ^ delta) & 0x80000000u;
  std::uint32_t expected = sign;
  // DAZ treats subnormal inputs as signed zero, including their sign in mul.
  if (va && vb) {
    const std::uint64_t product =
        std::uint64_t((velocity & 0x7FFFFF) | 0x800000) *
        ((delta & 0x7FFFFF) | 0x800000);
    const unsigned high = unsigned((product >> 47) != 0);
    int exponent = int(va) + int(vb) - 254 + int(high);
    if (exponent < -126)
      return {sign, Verdict::UnderflowExcluded};
    auto significand = RoundEven(product, 23 + high);
    if (significand == 0x1000000) {
      significand >>= 1;
      ++exponent;
    }
    expected |= exponent > 127 ? 0x7F800000u
                               : (std::uint32_t(exponent + 127) << 23) |
                                     (std::uint32_t(significand) & 0x7FFFFF);
  }
  return {expected, observed == expected ? Verdict::Match : Verdict::Mismatch};
}

inline bool ChildAdmitted(std::uint64_t caller, unsigned depth,
                          core_clock::Identity expected,
                          core_clock::Identity live, bool phase) noexcept {
  return caller == 0x820FCCDC && depth == 1 && phase &&
         core_clock::Qualified(expected) && expected == live;
}

struct Pair {
  core_clock::Identity identity{};
  Words velocity{}, delta{};
  bool pending = false;
  bool Retire() noexcept {
    const bool lost = pending;
    pending = false;
    return lost;
  }
  bool Begin(core_clock::Identity owner, Words velocity_words,
             Words delta_words) noexcept {
    if (pending) {
      pending = false;
      return false;
    }
    if (!core_clock::Qualified(owner))
      return false;
    identity = owner;
    velocity = velocity_words;
    delta = delta_words;
    pending = true;
    return true;
  }
  bool End(core_clock::Identity owner) noexcept {
    const bool accepted = pending && owner == identity;
    pending = false;
    return accepted;
  }
};

inline bool ValidStride(std::uint32_t stride) noexcept {
  return stride >= 1 && stride <= 1024;
}
inline bool SelectedPair(std::uint64_t pair, std::uint32_t stride) noexcept {
  return pair && ValidStride(stride) && (pair <= 8 || pair % stride == 0);
}

struct Budget {
  static constexpr std::uint64_t kLimit = 256;
  enum class Decision { Publish, Saturated, Skip };
  std::uint64_t published = 0, suppressed = 0;
  Decision Next() noexcept {
    if (published < kLimit) {
      ++published;
      return Decision::Publish;
    }
    const bool first = suppressed == 0;
    Increment(suppressed);
    return first ? Decision::Saturated : Decision::Skip;
  }
};
} // namespace thps8::displacement
