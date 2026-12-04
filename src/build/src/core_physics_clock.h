#pragma once

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>

namespace thps8::core_clock {

inline constexpr float kFixedSeconds = 1.0f / 60.0f;
static_assert(std::bit_cast<std::uint32_t>(kFixedSeconds) == 0x3C888889);

struct Identity {
  std::uintptr_t thread = 0;
  std::uint64_t iteration = 0, ticket = 0;
  std::uint32_t component = 0, object = 0, state = 0;
  std::uint32_t vtable = 0, type = 0, object_vtable = 0;
  friend bool operator==(Identity, Identity) = default;
};

inline bool Qualified(Identity identity) noexcept {
  return identity.thread && identity.iteration && identity.ticket &&
         identity.component && identity.object && identity.state &&
         identity.vtable == 0x82002A10 && identity.type == 0x5BD63B29 &&
         identity.object_vtable == 0x82004FD0;
}

inline bool SelectorAdmitted(Identity expected, Identity live,
                             std::uint32_t component, unsigned depth,
                             bool phase, bool eligible,
                             bool already_seen) noexcept {
  return eligible && !already_seen && depth == 1 && phase &&
         component == expected.component && Qualified(live) && live == expected;
}

// Actual pre-switch selector observations, not executed/completed child calls.
struct SelectorCensus {
  std::array<std::uint64_t, 10> selected{};
  std::uint64_t attempts = 0, admitted = 0, unknown = 0, rejected = 0,
                errors = 0;
  bool saturated = false;
  void Increment(std::uint64_t &counter) noexcept {
    if (counter == std::numeric_limits<std::uint64_t>::max())
      saturated = true;
    else
      ++counter;
  }
  bool Observe(bool qualified, std::uint32_t selector) noexcept {
    const bool was_saturated = saturated;
    const auto previous_attempts = attempts;
    Increment(attempts);
    if (!qualified) {
      Increment(rejected);
    } else {
      Increment(admitted);
      if (selector < selected.size())
        Increment(selected[selector]);
      else
        Increment(unknown);
    }
    return (!was_saturated && saturated) ||
           (attempts != previous_attempts &&
            (attempts <= 4 || attempts % 120 == 0));
  }
};

// Pure conditional-restore transaction. The runtime separately validates
// memory access, dispatch phase, exact callers and live component flags.
class Patch {
public:
  bool Begin(Identity identity, std::uint32_t original_bits,
             std::uint32_t ambient_bits, float latched_scale) noexcept {
    if (active_ || !Qualified(identity) || original_bits != ambient_bits)
      return false;
    const float original = std::bit_cast<float>(original_bits);
    const float replacement = kFixedSeconds * latched_scale;
    // Never turn a retail zero/negative/invalid delta into an executed step.
    if (!std::isfinite(original) || original <= 0 ||
        !std::isfinite(latched_scale) || latched_scale <= 0 ||
        !std::isfinite(replacement) || replacement <= 0)
      return false;
    identity_ = identity;
    original_ = original_bits;
    replacement_ = std::bit_cast<std::uint32_t>(replacement);
    active_ = true;
    return true;
  }
  bool Restore(Identity current, std::uint32_t current_bits,
               std::uint32_t *restore_bits) noexcept {
    const bool allowed = active_ && restore_bits && current == identity_ &&
                         current_bits == replacement_;
    active_ = false;
    if (allowed)
      *restore_bits = original_;
    return allowed;
  }
  [[nodiscard]] std::uint32_t replacement() const noexcept {
    return replacement_;
  }
  [[nodiscard]] std::uint32_t original() const noexcept { return original_; }
  [[nodiscard]] bool active() const noexcept { return active_; }

private:
  Identity identity_{};
  std::uint32_t original_ = 0, replacement_ = 0;
  bool active_ = false;
};
} // namespace thps8::core_clock
