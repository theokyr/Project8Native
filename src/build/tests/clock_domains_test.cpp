#include "clock_domains.h"
#include "presentation_completion.h"

#include <array>
#include <atomic>
#include <chrono>
#include <concepts>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <thread>
#include <type_traits>

namespace {

using thps8::clock_domains::GuestSwapCompletionStamp;
using thps8::clock_domains::GuestTimebaseElapsedTicks;
using thps8::clock_domains::PresentationDeadlineReached;
using thps8::clock_domains::PresentationFrameOrdinal;
using thps8::clock_domains::RealServiceClock;
using thps8::presentation::GuestSwapCompletionPublisher;
using thps8::presentation::detail::NextPublicationSequence;
using thps8::presentation::detail::PublicationSequence;

template <typename T>
concept SelfArithmetic = requires(T value) {
  value + value;
  value - value;
};

template <typename T>
concept DurationArithmetic = requires(T value) {
  value + std::chrono::seconds{1};
  value - std::chrono::seconds{1};
};

template <typename Left, typename Right>
concept CrossDomainComparison = requires(Left left, Right right) {
  left == right;
  left < right;
};

static_assert(std::same_as<RealServiceClock, std::chrono::steady_clock>);
static_assert(RealServiceClock::is_steady);
static_assert(!std::convertible_to<std::uint64_t, PresentationFrameOrdinal>);
static_assert(!std::convertible_to<PresentationFrameOrdinal, std::uint64_t>);
static_assert(!std::constructible_from<PresentationFrameOrdinal,
                                       RealServiceClock::time_point>);
static_assert(!SelfArithmetic<PresentationFrameOrdinal>);
static_assert(!DurationArithmetic<PresentationFrameOrdinal>);
static_assert(std::is_trivially_copyable_v<PresentationFrameOrdinal>);
static_assert(!std::convertible_to<std::uint64_t, GuestTimebaseElapsedTicks>);
static_assert(!std::convertible_to<GuestTimebaseElapsedTicks, std::uint64_t>);
static_assert(!std::constructible_from<GuestTimebaseElapsedTicks,
                                       RealServiceClock::time_point>);
static_assert(!SelfArithmetic<GuestTimebaseElapsedTicks>);
static_assert(!DurationArithmetic<GuestTimebaseElapsedTicks>);
static_assert(!CrossDomainComparison<PresentationFrameOrdinal,
                                     GuestTimebaseElapsedTicks>);
static_assert(std::is_trivially_copyable_v<GuestTimebaseElapsedTicks>);
static_assert(std::is_trivially_copyable_v<GuestSwapCompletionStamp>);

void Check(bool value, const char *message) {
  if (!value) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

void TestSwapCompletionPublication() {
  GuestSwapCompletionPublisher publisher;
  Check(!publisher.TryRead(4).has_value(),
        "publisher does not fabricate an initial sample");

  const GuestSwapCompletionStamp first{PresentationFrameOrdinal{17},
                                       GuestTimebaseElapsedTicks{987}};
  publisher.Publish(first);
  Check(publisher.TryRead(0) == std::nullopt, "zero retry budget fails closed");
  const auto first_read = publisher.TryRead(1);
  Check(first_read.has_value() && *first_read == first,
        "first published pair is exact");

  const GuestSwapCompletionStamp discontinuous{
      PresentationFrameOrdinal{std::numeric_limits<std::uint64_t>::max()},
      GuestTimebaseElapsedTicks{0}};
  publisher.Publish(discontinuous);
  const auto discontinuous_read = publisher.TryRead(1);
  Check(discontinuous_read.has_value() && *discontinuous_read == discontinuous,
        "discontinuous raw values are preserved as one pair");

  const GuestSwapCompletionStamp wrapped{
      PresentationFrameOrdinal{0},
      GuestTimebaseElapsedTicks{std::numeric_limits<std::uint64_t>::max()}};
  publisher.Publish(wrapped);
  const auto wrapped_read = publisher.TryRead(1);
  Check(wrapped_read.has_value() && *wrapped_read == wrapped,
        "wrap-shaped raw values are not normalized");
}

void TestPublicationSequenceGeneration() {
  Check(NextPublicationSequence(0) == PublicationSequence{1, 2},
        "first publication reserves zero and publishes even generation two");
  Check(NextPublicationSequence(2) == PublicationSequence{3, 4},
        "ordinary publication advances through odd and even generations");
  Check(NextPublicationSequence(std::numeric_limits<std::uint64_t>::max() -
                                1) == PublicationSequence{1, 2},
        "generation wrap skips reserved zero");
}

void TestConcurrentSwapCompletionPublication() {
  constexpr std::array<GuestSwapCompletionStamp, 4> stamps = {{
      {PresentationFrameOrdinal{1}, GuestTimebaseElapsedTicks{101}},
      {PresentationFrameOrdinal{2}, GuestTimebaseElapsedTicks{202}},
      {PresentationFrameOrdinal{3}, GuestTimebaseElapsedTicks{303}},
      {PresentationFrameOrdinal{4}, GuestTimebaseElapsedTicks{404}},
  }};
  constexpr std::size_t publications = 100'000;

  GuestSwapCompletionPublisher publisher;
  publisher.Publish(stamps.front());
  std::atomic<bool> reader_ready{false};
  std::atomic<bool> start{false};
  std::atomic<bool> writer_done{false};
  std::atomic<std::size_t> observations{0};
  std::atomic<bool> torn_pair{false};

  std::thread reader([&] {
    reader_ready.store(true, std::memory_order_release);
    while (!start.load(std::memory_order_acquire)) {
      std::this_thread::yield();
    }
    while (!writer_done.load(std::memory_order_acquire)) {
      const auto observed = publisher.TryRead(4);
      if (!observed.has_value()) {
        continue;
      }
      bool known = false;
      for (const auto &stamp : stamps) {
        known |= *observed == stamp;
      }
      if (!known) {
        torn_pair.store(true, std::memory_order_relaxed);
      }
      observations.fetch_add(1, std::memory_order_relaxed);
    }
  });

  while (!reader_ready.load(std::memory_order_acquire)) {
    std::this_thread::yield();
  }
  start.store(true, std::memory_order_release);
  while (observations.load(std::memory_order_relaxed) == 0) {
    std::this_thread::yield();
  }
  for (std::size_t index = 0; index < publications; ++index) {
    publisher.Publish(stamps[index % stamps.size()]);
    if ((index & 0x3fu) == 0u) {
      std::this_thread::yield();
    }
  }
  writer_done.store(true, std::memory_order_release);
  reader.join();

  Check(observations.load(std::memory_order_relaxed) != 0,
        "concurrent reader observes published pairs");
  Check(!torn_pair.load(std::memory_order_relaxed),
        "concurrent reader never observes a torn pair");
}

} // namespace

int main() {
  const PresentationFrameOrdinal nine{9};
  const PresentationFrameOrdinal ten{10};
  const PresentationFrameOrdinal eleven{11};

  Check(!PresentationDeadlineReached(nine, ten),
        "presentation deadline is not reached early");
  Check(PresentationDeadlineReached(ten, ten),
        "presentation deadline is reached at equality");
  Check(PresentationDeadlineReached(eleven, ten),
        "presentation deadline remains reached afterward");
  TestPublicationSequenceGeneration();
  TestSwapCompletionPublication();
  TestConcurrentSwapCompletionPublication();
  std::cout << "clock domain tests passed\n";
}
