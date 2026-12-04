#include "script_replay_clock.h"

#include <array>
#include <barrier>
#include <cstdlib>
#include <iostream>
#include <thread>

namespace {

using namespace rexglue_script_input;

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "script_replay_clock_test: " << message << '\n';
    std::exit(1);
  }
}

void WallFixturesKeepTheirOriginalTimebase() {
  ScriptReplayClock clock;
  const ReplayClockOptions wall;
  const auto pad = clock.Sample(1200, true, wall);
  const auto key = clock.Sample(1350, false, wall);
  Check(pad.time_ms == 1200 && key.time_ms == 1350,
        "wall-only pad and keystroke events retain wall timing");
  Check(pad.polls == 1 && key.polls == 1,
        "keystrokes do not count as pad polls in wall mode");
}

void SlowFramesCannotFireCommandsOrMarksOnTheKeystrokeClock() {
  ScriptReplayClock clock;
  const ReplayClockOptions poll{true, 18000, 120};
  Check(clock.Sample(17950, true, poll).time_ms == 17950,
        "menus stay on wall time before handover");
  Check(clock.Sample(18003, false, poll).time_ms == 18000,
        "keystrokes cannot consume future events before the handover poll");
  const auto start = clock.Sample(18007, true, poll);
  Check(start.engaged_now && start.time_ms == 18007,
        "the first eligible pad poll anchors handover without a time jump");

  // At a slow host's wall time 60s, a command/mark due at virtual 19s must
  // still be pending. Repeated XInputGetKeystroke calls cannot fire it.
  for (int i = 0; i != 1000; ++i) {
    const auto key = clock.Sample(60000 + i, false, poll);
    Check(key.time_ms == 18007 && key.polls == start.polls,
          "keystrokes read the frozen poll clock while the guest is stalled");
  }
  for (int i = 1; i <= 119; ++i) {
    const auto pad = clock.Sample(80000 + i, true, poll);
    Check(pad.time_ms == 18007 + i * 1000 / 120,
          "only pad polls advance fixture time after handover");
    Check(clock.Sample(100000 + i, false, poll).time_ms == pad.time_ms,
          "pad, keystroke, command and mark consumers share one time");
    Check(pad.time_ms < 19000, "future event stays pending before its poll");
  }
  Check(clock.Sample(200000, true, poll).time_ms == 19007,
        "the event becomes due on the correct pad poll despite host delay");
}

void ConcurrentHandoverPublishesOneCompleteAnchor() {
  constexpr std::size_t kThreads = 16;
  ScriptReplayClock clock;
  const ReplayClockOptions poll{true, 75000, 2};
  std::barrier start(static_cast<std::ptrdiff_t>(kThreads));
  std::array<ReplayClockSample, kThreads> samples;
  std::array<std::thread, kThreads> workers;
  for (std::size_t i = 0; i != kThreads; ++i) {
    workers[i] = std::thread([&, i] {
      start.arrive_and_wait();
      samples[i] = clock.Sample(75017, true, poll);
    });
  }
  for (auto& worker : workers) worker.join();
  unsigned starts = 0;
  std::array<bool, kThreads> seen{};
  for (const auto& sample : samples) {
    starts += sample.engaged_now;
    Check(sample.polls >= 1 && sample.polls <= kThreads,
          "concurrent poll has a bounded serialized index");
    seen[sample.polls - 1] = true;
    Check(sample.time_ms == 75017 + static_cast<std::int64_t>(sample.polls - 1) * 500,
          "no reader sees unset base time or underflowed poll difference");
  }
  Check(starts == 1, "exactly one caller establishes handover");
  for (bool value : seen) Check(value, "every concurrent pad poll is counted once");
  const auto key = clock.Sample(1000000, false, poll);
  Check(key.time_ms == 75017 + (kThreads - 1) * 500 && key.polls == kThreads,
        "post-handover keystroke reads the complete latest anchor");
}

void InvalidPollRateRemainsBounded() {
  ScriptReplayClock clock;
  const ReplayClockOptions poll{true, 0, 0};
  Check(clock.Sample(1, true, poll).time_ms == 1, "zero threshold can anchor");
  Check(clock.Sample(2, true, poll).time_ms == 1001,
        "nonpositive poll rate retains the existing one-hertz lower bound");
}

}  // namespace

int main() {
  WallFixturesKeepTheirOriginalTimebase();
  SlowFramesCannotFireCommandsOrMarksOnTheKeystrokeClock();
  ConcurrentHandoverPublishesOneCompleteAnchor();
  InvalidPollRateRemainsBounded();
  return 0;
}
