#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <limits>
#include <optional>

namespace thps8::retail_ui {

// Historical append invocation, NOT a live widget ID or lifetime acquisition.
// Primitive addresses may be pooled/reused; never dereference these records.
struct TextQuadOwner {
  uint32_t primitive = 0;
  uint64_t draw = 0;
  [[nodiscard]] bool known() const noexcept { return primitive != 0 && draw != 0; }
};

// Process-lifetime diagnostic guard for the shared retail scratch. Tokens are
// opaque current ThreadState identities, not dereferenceable stored pointers.
// Once a different/unknown writer is seen, never claim attribution again.
class TextBatchThreadGate {
 public:
  void Observe(uintptr_t current) noexcept {
    uintptr_t expected = 0;
    if (!current || (!owner_.compare_exchange_strong(expected, current) && expected != current))
      contended_.store(true);
  }
  [[nodiscard]] bool Contended() const noexcept { return contended_.load(); }
 private:
  std::atomic<uintptr_t> owner_{0};
  std::atomic<bool> contended_{false};
};

// One instance per guest rendering thread. Source-observed text scratch admits
// 1024 vertices, four per quad. This metadata owns no guest memory and performs
// no allocation. All unobserved prefixes, reentry and count failures stay unknown.
class TextBatchOwners {
 public:
  using Count = std::optional<uint32_t>;

  void Begin(uint32_t primitive, Count count) noexcept {
    if (depth_ != 0) {
      ++depth_;
      active_valid_ = false;
      Forget(count);
      return;
    }
    depth_ = 1;
    if (serial_ != std::numeric_limits<uint64_t>::max()) ++serial_;
    else exhausted_ = true;
    active_ = {primitive, exhausted_ ? 0 : serial_};
    active_valid_ = active_.known() && Valid(count);
    Sync(count);
    start_ = count.value_or(0);
  }

  void Finish(Count count) noexcept {
    if (depth_ == 0) { Forget(count); return; }
    if (depth_ > 1) {
      --depth_;
      active_valid_ = false;
      Forget(count);
      return;
    }
    Append(count);
    depth_ = 0;
    active_ = {};
    active_valid_ = false;
  }

  // Called before natural flush/submit, while any active draw is still on its
  // original stack. Remaining buffered suffix belongs to that invocation only.
  void BeforeSubmit(Count count) noexcept { Append(count); }

  // A positive retail flush resets count AFTER submission. Prepare only sets
  // the buffer base; it must never be treated as a count reset.
  void AfterFlush(Count count) noexcept {
    Forget(count);
    if (!count || *count != 0) active_valid_ = false;
    start_ = count.value_or(0);
  }

  void Abort() noexcept {
    Forget(std::nullopt);
    active_ = {};
    active_valid_ = false;
    depth_ = 0;
  }

  [[nodiscard]] TextQuadOwner Owner(uint32_t vertex_offset) const noexcept {
    if (!count_ || vertex_offset % 4 != 0 || vertex_offset >= *count_)
      return {};
    return owners_[vertex_offset / 4];
  }

 private:
  static bool Valid(Count count) noexcept {
    return count && *count <= 1024 && *count % 4 == 0;
  }
  void Forget(Count count) noexcept {
    owners_.fill({});
    count_ = Valid(count) ? count : std::nullopt;
  }
  void Sync(Count count) noexcept {
    if (!Valid(count) || count != count_) Forget(count);
  }
  void Append(Count count) noexcept {
    if (!Valid(count)) {
      active_valid_ = false;
      Forget(count);
      return;
    }
    if (depth_ == 0 || !active_valid_) { Sync(count); return; }
    if (!count_ || *count_ != start_ || *count < start_) {
      active_valid_ = false;
      Forget(count);
      return;
    }
    for (uint32_t vertex = start_; vertex < *count; vertex += 4)
      owners_[vertex / 4] = active_;
    count_ = count;
    start_ = *count;
  }
  std::array<TextQuadOwner, 256> owners_{};
  Count count_ = 0;
  uint32_t depth_ = 0, start_ = 0;
  uint64_t serial_ = 0;
  bool exhausted_ = false, active_valid_ = false;
  TextQuadOwner active_{};
};

}  // namespace thps8::retail_ui
