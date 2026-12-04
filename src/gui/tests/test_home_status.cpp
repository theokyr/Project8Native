// Home status: parsing, classification, the async worker with a fake runner
// (blocked -> ready, debris sweep, timeouts, coalescing), the 1 s self-refresh
// rule, and the real bounded/deadline runner against child processes (this test
// binary re-executes itself in the --emit / --sleep modes below).

#include "../src/home_status.h"

#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <iostream>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

namespace {

int g_failures = 0;

void Check(bool condition, const char* message) {
  if (condition) return;
  std::cerr << "FAIL: " << message << '\n';
  ++g_failures;
}

using thps::HomeStatus;
using thps::HomeStatusUpdate;
using thps::HomeVerdict;
using thps::ProbeOutcome;

const char* kLive =
    "{\n  \"live_instances\": 1,\n  \"sweep\": {\"ran\": true, \"removed\": 0, "
    "\"bytes\": 0},\n  \"processes\": {\"game\": [{\"pid\": 4242}], "
    "\"launcher\": [{\"pid\": 77}]}\n}\n";
const char* kDebris =
    "{\n  \"live_instances\": 0,\n  \"sweep\": {\"ran\": true, \"removed\": 2, "
    "\"bytes\": 4096},\n  \"processes\": {\"game\": [], \"launcher\": []}\n}\n";
const char* kClear =
    "{\n  \"live_instances\": 0,\n  \"sweep\": {\"ran\": true, \"removed\": 0, "
    "\"bytes\": 0},\n  \"processes\": {\"game\": [], \"launcher\": []}\n}\n";

ProbeOutcome Answer(const char* json) {
  ProbeOutcome out;
  out.ran = true;
  out.exit_code = 0;
  out.out = json;
  return out;
}

std::optional<HomeStatusUpdate> WaitForUpdate(HomeStatus& status,
                                              std::int64_t now_ms) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (std::chrono::steady_clock::now() < deadline) {
    if (auto update = status.Take(now_ms)) return update;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return std::nullopt;
}

void ParsingAndClassification() {
  const auto live = thps::ParseCheckJson(kLive);
  Check(live.ran && live.live_instances == 1 && live.game_pids.size() == 1 &&
            live.game_pids[0] == 4242,
        "a live game yields its pid and never the launcher's");
  Check(thps::ClassifyCheck(live) == HomeVerdict::Blocked, "live is blocked");

  const auto debris = thps::ParseCheckJson(kDebris);
  Check(debris.removed == 2 && debris.bytes == 4096 && debris.sweep_ran,
        "debris carries count and bytes");
  Check(thps::ClassifyCheck(debris) == HomeVerdict::Debris, "debris is debris");

  const auto clear = thps::ParseCheckJson(kClear);
  Check(thps::ClassifyCheck(clear) == HomeVerdict::Ready, "clear is ready");

  thps::CheckResult both = debris;
  both.live_instances = 1;
  Check(thps::ClassifyCheck(both) == HomeVerdict::Blocked,
        "a live instance outranks debris");
  Check(!thps::ParseCheckJson("").ran, "empty output is 'did not run'");
}

void BlockedThenReadyWithRepoll() {
  std::mutex mutex;
  int checks = 0;
  bool game_closed = false;
  thps::HomeStatusOptions options;
  options.runner = [&](const std::vector<std::string>& argv, std::int64_t) {
    std::lock_guard<std::mutex> lock(mutex);
    Check(argv.size() == 3 && argv[1] == "--check" && argv[2] == "--json",
          "the check argv is exactly --check --json");
    ++checks;
    return Answer(game_closed ? kClear : kLive);
  };
  HomeStatus status("/fake/thps_p8_launch", options);

  Check(!status.verdict(), "no verdict before the first answer");
  Check(!status.RepollDue(10'000), "nothing to repoll before the first answer");
  Check(status.RequestCheck(), "the first request starts a pass");
  auto first = WaitForUpdate(status, 100);
  Check(first && first->verdict == HomeVerdict::Blocked &&
            first->check.game_pids.size() == 1,
        "first pass reports the running game");
  Check(!first->timed_out && !first->swept, "a plain check neither times out nor sweeps");

  // Blocked self-refreshes: not due inside a second of the answer, due after.
  Check(!status.RepollDue(100 + HomeStatus::kRepollMs - 1), "not due before 1 s");
  Check(status.RepollDue(100 + HomeStatus::kRepollMs), "due at 1 s");

  { std::lock_guard<std::mutex> lock(mutex); game_closed = true; }
  Check(status.RequestCheck(), "the repoll is an ordinary request");
  auto second = WaitForUpdate(status, 1100);
  Check(second && second->verdict == HomeVerdict::Ready &&
            second->check.game_pids.empty(),
        "when the game exits the verdict flips to Ready");
  Check(!status.RepollDue(1'000'000), "Ready never repolls by itself");
  Check(checks == 2, "exactly one probe per request");
  Check(!status.Take(1200), "an update is delivered once");
}

void DebrisSweepThenClear() {
  std::mutex mutex;
  std::vector<std::string> calls;
  bool swept = false;
  thps::HomeStatusOptions options;
  options.runner = [&](const std::vector<std::string>& argv, std::int64_t) {
    std::lock_guard<std::mutex> lock(mutex);
    calls.push_back(argv[1]);
    if (argv[1] == "--sweep-only") {
      swept = true;
      return Answer("");  // ran, exit 0, silent
    }
    return Answer(swept ? kClear : kDebris);
  };
  HomeStatus status("/fake/thps_p8_launch", options);
  status.RequestCheck();
  auto dirty = WaitForUpdate(status, 0);
  Check(dirty && dirty->verdict == HomeVerdict::Debris && !dirty->swept,
        "debris is reported by a check without sweeping");
  Check(status.RepollDue(HomeStatus::kRepollMs), "debris also self-refreshes");

  status.RequestSweep();
  auto clean = WaitForUpdate(status, 2000);
  Check(clean && clean->swept && clean->sweep_ok &&
            clean->verdict == HomeVerdict::Ready,
        "a sweep is followed by a fresh check that clears the verdict");
  Check(calls.size() == 3 && calls[0] == "--check" &&
            calls[1] == "--sweep-only" && calls[2] == "--check",
        "sweep runs before its confirming check");
}

void SweepFailureIsReported() {
  thps::HomeStatusOptions options;
  options.runner = [&](const std::vector<std::string>& argv, std::int64_t) {
    if (argv[1] == "--sweep-only") {
      ProbeOutcome failed;
      failed.ran = true;
      failed.exit_code = 1;
      return failed;
    }
    return Answer(kDebris);
  };
  HomeStatus status("/fake/thps_p8_launch", options);
  status.RequestSweep();
  auto update = WaitForUpdate(status, 0);
  Check(update && update->swept && !update->sweep_ok &&
            update->verdict == HomeVerdict::Debris,
        "a failed sweep leaves debris standing and says it failed");
}

void TimeoutsAreNotEvidence() {
  std::mutex mutex;
  bool answer = true;
  std::vector<std::int64_t> deadlines;
  thps::HomeStatusOptions options;
  options.check_timeout_ms = 1234;
  options.runner = [&](const std::vector<std::string>&, std::int64_t timeout) {
    std::lock_guard<std::mutex> lock(mutex);
    deadlines.push_back(timeout);
    if (answer) return Answer(kLive);
    ProbeOutcome hung;
    hung.ran = true;
    hung.timed_out = true;
    return hung;
  };
  HomeStatus status("/fake/thps_p8_launch", options);
  status.RequestCheck();
  auto live = WaitForUpdate(status, 0);
  Check(live && live->verdict == HomeVerdict::Blocked, "starts blocked");

  { std::lock_guard<std::mutex> lock(mutex); answer = false; }
  status.RequestCheck();
  auto hung = WaitForUpdate(status, 1000);
  Check(hung && hung->timed_out && !hung->check.ran,
        "a probe that never answers is reported as timed out");
  Check(hung->verdict == HomeVerdict::Blocked,
        "a silent probe does not clear a Blocked verdict");
  Check(deadlines.size() == 2 && deadlines[0] == 1234 && deadlines[1] == 1234,
        "the configured deadline reaches the runner");
  Check(status.RepollDue(2000), "a timed-out Blocked keeps polling");

  // First-ever answer is a timeout: nothing known, so not a blocker.
  thps::HomeStatusOptions cold;
  cold.runner = [](const std::vector<std::string>&, std::int64_t) {
    ProbeOutcome none;  // never started
    return none;
  };
  HomeStatus fresh("/fake/missing", cold);
  fresh.RequestCheck();
  auto nothing = WaitForUpdate(fresh, 0);
  Check(nothing && !nothing->check.ran && nothing->verdict == HomeVerdict::Ready,
        "no probe at all and no history reads as Ready (the supervisor still refuses)");
}

void RequestsCoalesce() {
  std::mutex mutex;
  std::condition_variable cv;
  bool entered = false, release = false;
  int calls = 0;
  thps::HomeStatusOptions options;
  options.runner = [&](const std::vector<std::string>&, std::int64_t) {
    std::unique_lock<std::mutex> lock(mutex);
    ++calls;
    entered = true;
    cv.notify_all();
    cv.wait(lock, [&] { return release; });
    return Answer(kClear);
  };
  HomeStatus status("/fake/thps_p8_launch", options);
  status.RequestCheck();
  {
    std::unique_lock<std::mutex> lock(mutex);
    cv.wait(lock, [&] { return entered; });
  }
  Check(status.busy(), "busy while a probe runs");
  Check(!status.RepollDue(10'000), "no repoll while busy");
  Check(status.RequestCheck(), "one more pass is queued behind the running one");
  Check(!status.RequestCheck(), "further requests merge into the queued pass");
  { std::lock_guard<std::mutex> lock(mutex); release = true; }
  cv.notify_all();
  auto update = WaitForUpdate(status, 0);
  Check(update.has_value(), "the coalesced passes deliver");
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (status.busy() && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  Check(calls == 2, "three requests cost exactly two probes");
}

void RealRunnerIsBounded(const std::string& self) {
  const auto exact = thps::RunProbeWithTimeout({self, "--emit=64"}, 5000, 64);
  Check(exact.ran && exact.exit_code == 0 && !exact.overflowed &&
            !exact.timed_out && exact.out == std::string(64, 'x'),
        "output exactly at the ceiling is kept");

  const auto over = thps::RunProbeWithTimeout({self, "--emit=65"}, 5000, 64);
  Check(over.ran && over.overflowed && over.out.empty(),
        "output past the ceiling is discarded and flagged");

  const auto started = std::chrono::steady_clock::now();
  const auto hung = thps::RunProbeWithTimeout({self, "--sleep=20000"}, 300, 64);
  const auto elapsed = std::chrono::steady_clock::now() - started;
  Check(hung.ran && hung.timed_out && hung.out.empty(),
        "a child that outlives the deadline is stopped and flagged");
  Check(elapsed < std::chrono::seconds(5),
        "the deadline, not the child, bounds the wait");

  const auto missing =
      thps::RunProbeWithTimeout({"/nonexistent/thps_p8_launch", "--check"}, 1000, 64);
  Check(!missing.ran, "a missing executable reports 'did not run'");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc == 2 && std::string_view(argv[1]).starts_with("--emit=")) {
    const std::string_view value(argv[1] + 7);
    std::size_t count = 0;
    std::from_chars(value.data(), value.data() + value.size(), count);
    for (std::size_t i = 0; i < count; ++i) std::putchar('x');
    std::fflush(stdout);
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]).starts_with("--sleep=")) {
    const std::string_view value(argv[1] + 8);
    long long ms = 0;
    std::from_chars(value.data(), value.data() + value.size(), ms);
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    return 0;
  }

  ParsingAndClassification();
  BlockedThenReadyWithRepoll();
  DebrisSweepThenClear();
  SweepFailureIsReported();
  TimeoutsAreNotEvidence();
  RequestsCoalesce();
  RealRunnerIsBounded(argv[0]);
  return g_failures == 0 ? 0 : 1;
}
