#pragma once

#include "clock_domains.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

namespace thps8::presentation {

static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
static_assert(
    std::atomic<clock_domains::PresentationFrameOrdinal>::is_always_lock_free);
static_assert(
    std::atomic<clock_domains::GuestTimebaseElapsedTicks>::is_always_lock_free);

namespace detail {

struct PublicationSequence {
  std::uint64_t writing = 1;
  std::uint64_t published = 2;

  friend constexpr bool operator==(const PublicationSequence &,
                                   const PublicationSequence &) = default;
};

[[nodiscard]] constexpr PublicationSequence
NextPublicationSequence(std::uint64_t current_even) noexcept {
  constexpr std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max();
  if (current_even >= maximum - 1) {
    return {.writing = 1, .published = 2};
  }
  return {.writing = current_even + 1, .published = current_even + 2};
}

static_assert(NextPublicationSequence(0) == PublicationSequence{1, 2});
static_assert(
    NextPublicationSequence(std::numeric_limits<std::uint64_t>::max() - 1) ==
    PublicationSequence{1, 2});

} // namespace detail

// Allocation-free publication of the latest recovered guest swap-completion
// pair. The callback is the sole writer. An odd release-store marks a write in
// progress, the typed fields are release-stored, and the following even release
// publishes the complete pair. Readers are bounded and accept only an unchanged
// nonzero even sequence. Reusing an even value takes 2^63 publications, which
// is the formal ABA bound of this process-lifetime observation seam.
class GuestSwapCompletionPublisher {
public:
  void Publish(clock_domains::GuestSwapCompletionStamp stamp) noexcept {
    const detail::PublicationSequence next =
        detail::NextPublicationSequence(writer_generation_);
    sequence_.store(next.writing, std::memory_order_release);
    completed_.store(stamp.completed, std::memory_order_release);
    elapsed_.store(stamp.elapsed, std::memory_order_release);
    sequence_.store(next.published, std::memory_order_release);
    writer_generation_ = next.published;
  }

  [[nodiscard]] std::optional<clock_domains::GuestSwapCompletionStamp>
  TryRead(std::size_t max_attempts) const noexcept {
    for (std::size_t attempt = 0; attempt < max_attempts; ++attempt) {
      const std::uint64_t before = sequence_.load(std::memory_order_acquire);
      if (before == 0 || (before & 1u) != 0u) {
        continue;
      }

      const auto completed = completed_.load(std::memory_order_acquire);
      const auto elapsed = elapsed_.load(std::memory_order_acquire);
      const std::uint64_t after = sequence_.load(std::memory_order_acquire);
      if (before == after && (after & 1u) == 0u) {
        return clock_domains::GuestSwapCompletionStamp{completed, elapsed};
      }
    }
    return std::nullopt;
  }

private:
  std::uint64_t writer_generation_ = 0;
  std::atomic<std::uint64_t> sequence_{0};
  std::atomic<clock_domains::PresentationFrameOrdinal> completed_{
      clock_domains::PresentationFrameOrdinal{0}};
  std::atomic<clock_domains::GuestTimebaseElapsedTicks> elapsed_{
      clock_domains::GuestTimebaseElapsedTicks{0}};
};

} // namespace thps8::presentation
