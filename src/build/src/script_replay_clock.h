#pragma once

#include <algorithm>
#include <cstdint>
#include <mutex>

namespace rexglue_script_input {

struct ReplayClockOptions {
  bool poll_clock = false;
  std::int64_t handover_ms = 18000;
  std::int64_t polls_per_second = 120;
};

struct ReplayClockSample {
  std::int64_t time_ms = 0;
  std::uint64_t polls = 0;
  bool engaged_now = false;
};

// The driver has two consumers of one timeline. Pad-state requests advance the
// poll clock; keystroke requests only read it. Keep the handover tuple and poll
// counter under one lock so a concurrent reader cannot observe a published
// base poll before its matching time, or subtract a newer base from an older
// poll index. Wall time is supplied by the caller so this policy can be tested
// without sleeps, an SDK, or a running game.
class ScriptReplayClock {
 public:
  [[nodiscard]] ReplayClockSample Sample(std::int64_t wall_ms,
                                         bool advance_poll,
                                         ReplayClockOptions options) {
    std::lock_guard lock(mutex_);
    if (advance_poll) ++polls_;
    ReplayClockSample sample{.time_ms = wall_ms, .polls = polls_};
    if (!options.poll_clock) return sample;

    if (!engaged_ && advance_poll && wall_ms >= options.handover_ms) {
      base_poll_ = polls_;
      base_time_ms_ = wall_ms;
      engaged_ = true;
      sample.engaged_now = true;
    }
    if (!engaged_ && !advance_poll) {
      // A keystroke-only burst must not run past the requested switch while
      // waiting for the first state poll to establish its anchor.
      sample.time_ms = std::min(wall_ms, options.handover_ms);
    }
    if (engaged_) {
      const auto hz = static_cast<std::uint64_t>(
          std::max<std::int64_t>(1, options.polls_per_second));
      sample.time_ms = base_time_ms_ +
          static_cast<std::int64_t>((polls_ - base_poll_) * 1000 / hz);
    }
    return sample;
  }

 private:
  std::mutex mutex_;
  std::uint64_t polls_ = 0;
  std::uint64_t base_poll_ = 0;
  std::int64_t base_time_ms_ = 0;
  bool engaged_ = false;
};

}  // namespace rexglue_script_input
