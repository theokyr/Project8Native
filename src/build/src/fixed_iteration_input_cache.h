#pragma once

#include <array>
#include <cstdint>

namespace thps8::input {

// Experimental natural Main-iteration identity, NOT a simulation tick. The
// caller supplies the current guest-thread owner on every operation. Serialize
// access on that owner (or externally); this class is not a concurrent queue.
struct ObservedMainIteration {
  std::uintptr_t owner = 0;
  std::uint64_t iteration = 0;
  friend bool operator==(ObservedMainIteration, ObservedMainIteration) = default;
};

class ObservedIterationInputCache {
 public:
  // SDK rex/input/input.h asserts X_INPUT_STATE is 16 bytes: BE packet u32,
  // BE buttons u16, two trigger bytes, four BE axis i16. Preserve bytes, not
  // host-endian fields. The integrating bridge must also assert SDK size.
  using Packet = std::array<std::uint8_t, 16>;
  struct Result {
    std::uint32_t status = 0;
    bool writes_packet = false;
    Packet packet{};
  };

  [[nodiscard]] bool Begin(ObservedMainIteration token) noexcept {
    if (!token.owner || !token.iteration || active_.iteration ||
        (owner_ && token.owner != owner_) || token.iteration <= last_iteration_)
      return false;
    owner_ = token.owner;
    last_iteration_ = token.iteration;
    active_ = token;
    present_ = {};
    results_ = {};
    return true;
  }

  [[nodiscard]] bool End(ObservedMainIteration token) noexcept {
    if (!Matches(token)) return false;
    active_ = {};
    present_ = {};
    results_ = {};
    return true;
  }

  [[nodiscard]] bool Lookup(ObservedMainIteration token, std::uint32_t user,
                            Result* result) const noexcept {
    // A miss never changes the destination: the bridge must take the ordinary
    // path. A failure hit carries no write authorization for guest memory.
    if (!result || !Matches(token) || user >= results_.size() || !present_[user])
      return false;
    *result = results_[user];
    return true;
  }

  [[nodiscard]] bool StoreFirst(ObservedMainIteration token, std::uint32_t user,
                                std::uint32_t status,
                                const Packet* packet) noexcept {
    if (!Matches(token) || user >= results_.size() || present_[user] ||
        (status == 0 && !packet)) return false;
    Result result{};
    result.status = status;
    result.writes_packet = status == 0;
    if (result.writes_packet) result.packet = *packet;
    results_[user] = result;
    present_[user] = true;
    return true;
  }

 private:
  [[nodiscard]] bool Matches(ObservedMainIteration token) const noexcept {
    return token.owner && token.iteration && token == active_;
  }
  std::uintptr_t owner_ = 0;
  std::uint64_t last_iteration_ = 0;
  ObservedMainIteration active_{};
  std::array<Result, 4> results_{};
  std::array<bool, 4> present_{};
};

}  // namespace thps8::input
