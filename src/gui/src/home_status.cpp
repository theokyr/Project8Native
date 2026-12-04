#include "home_status.h"

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>

#include "platform.h"

namespace thps {

CheckResult ParseCheckJson(const std::string& json) {
  CheckResult out;
  if (json.empty()) return out;
  out.ran = true;

  auto number = [&json](const char* key, long long fallback) -> long long {
    const size_t at = json.find(key);
    if (at == std::string::npos) return fallback;
    const size_t colon = json.find(':', at + std::strlen(key));
    if (colon == std::string::npos) return fallback;
    return std::strtoll(json.c_str() + colon + 1, nullptr, 10);
  };
  out.live_instances = int(number("\"live_instances\"", 0));
  out.removed = int(number("\"removed\"", 0));
  out.bytes = (unsigned long long)number("\"bytes\"", 0);
  out.sweep_ran = json.find("\"ran\": true") != std::string::npos;

  // Only the game array carries pids we may signal; stop before the launcher
  // array so a stalled launcher is never mistaken for a running game.
  const size_t games_at = json.find("\"game\": [");
  const size_t launchers_at = json.find("\"launcher\": [");
  size_t cursor = games_at;
  while (cursor != std::string::npos) {
    cursor = json.find("\"pid\":", cursor);
    if (cursor == std::string::npos) break;
    if (launchers_at != std::string::npos && cursor > launchers_at) break;
    out.game_pids.push_back(int(std::strtol(json.c_str() + cursor + 6, nullptr, 10)));
    cursor += 6;
  }
  return out;
}

HomeVerdict ClassifyCheck(const CheckResult& check) {
  if (check.live_instances > 0) return HomeVerdict::Blocked;
  if (check.sweep_ran && check.removed > 0) return HomeVerdict::Debris;
  return HomeVerdict::Ready;
}

ProbeOutcome RunProbeWithTimeout(const std::vector<std::string>& argv,
                                 std::int64_t timeout_ms,
                                 std::size_t max_bytes) {
  ProbeOutcome outcome;
  platform::Child child = platform::Start(argv);
  if (!child.valid()) return outcome;
  outcome.ran = true;

  // The watchdog only ever asks the child to stop, and only while `done` is
  // unset under the mutex; the drain below then returns -1 on its own. There
  // is a window of a few instructions between the child being reaped and
  // `done` being set in which a late SIGTERM could name a recycled pid; the
  // deadline would have to land in exactly that window, so it is accepted.
  std::mutex mutex;
  std::condition_variable wake;
  bool done = false;
  bool fired = false;
  std::thread watchdog([&] {
    std::unique_lock<std::mutex> lock(mutex);
    if (!wake.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                       [&] { return done; })) {
      fired = true;
      child.RequestStop();
    }
  });

  outcome.exit_code =
      child.DrainBounded(max_bytes, &outcome.out, &outcome.overflowed);
  {
    std::lock_guard<std::mutex> lock(mutex);
    done = true;
  }
  wake.notify_all();
  watchdog.join();
  outcome.timed_out = fired;
  if (outcome.timed_out || outcome.overflowed) outcome.out.clear();
  return outcome;
}

namespace {

ProbeOutcome DefaultRunner(const std::vector<std::string>& argv,
                           std::int64_t timeout_ms, std::size_t max_bytes) {
  return RunProbeWithTimeout(argv, timeout_ms, max_bytes);
}

ProbeRunner ResolveRunner(const HomeStatusOptions& options) {
  if (options.runner) return options.runner;
  const std::size_t max_bytes = options.max_output_bytes;
  return [max_bytes](const std::vector<std::string>& argv,
                     std::int64_t timeout_ms) {
    return DefaultRunner(argv, timeout_ms, max_bytes);
  };
}

// One --check: answered, timed out, or unusable. A probe that did not answer is
// reported as "did not run" and the caller decides what that means.
CheckResult RunCheckVia(const ProbeRunner& runner,
                        const std::filesystem::path& launcher,
                        std::int64_t timeout_ms, bool* timed_out) {
  const ProbeOutcome probe =
      runner({launcher.string(), "--check", "--json"}, timeout_ms);
  if (timed_out) *timed_out = probe.timed_out;
  if (!probe.ran || probe.timed_out || probe.overflowed || probe.out.empty())
    return {};
  return ParseCheckJson(probe.out);
}

}  // namespace

HomeStatus::HomeStatus(std::filesystem::path launcher, HomeStatusOptions options)
    : launcher_(std::move(launcher)), options_(std::move(options)) {
  options_.runner = ResolveRunner(options_);
}

HomeStatus::~HomeStatus() {
  if (worker_.joinable()) worker_.join();
}

bool HomeStatus::busy() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return busy_;
}

void HomeStatus::StartLocked() {
  if (busy_) return;
  if (worker_.joinable()) worker_.join();  // finished: it cleared busy_ last
  busy_ = true;
  worker_ = std::thread([this] { Work(); });
}

bool HomeStatus::RequestCheck() {
  std::lock_guard<std::mutex> lock(mutex_);
  const bool merged = want_check_ || want_sweep_;
  want_check_ = true;
  StartLocked();
  return !merged;
}

bool HomeStatus::RequestSweep() {
  std::lock_guard<std::mutex> lock(mutex_);
  const bool merged = want_sweep_;
  want_sweep_ = true;
  StartLocked();
  return !merged;
}

void HomeStatus::Work() {
  for (;;) {
    bool sweep = false;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!want_check_ && !want_sweep_) {
        busy_ = false;
        return;
      }
      sweep = want_sweep_;
      want_check_ = want_sweep_ = false;
    }

    HomeStatusUpdate update;
    if (sweep) {
      const ProbeOutcome swept = options_.runner(
          {launcher_.string(), "--sweep-only"}, options_.sweep_timeout_ms);
      update.swept = true;
      update.sweep_ok = swept.ran && !swept.timed_out && !swept.overflowed &&
                        swept.exit_code == 0;
    }
    update.check = RunCheckVia(options_.runner, launcher_,
                               options_.check_timeout_ms, &update.timed_out);
    update.verdict = ClassifyCheck(update.check);

    std::lock_guard<std::mutex> lock(mutex_);
    if (result_) {
      // An older update the loop has not drained yet: keep what it learned
      // about a sweep so a coalesced pair never loses "cleaned up".
      update.swept = update.swept || result_->swept;
      update.sweep_ok = update.sweep_ok || result_->sweep_ok;
    }
    result_ = std::move(update);
    ready_.store(true, std::memory_order_release);
  }
}

std::optional<HomeStatusUpdate> HomeStatus::Take(std::int64_t now_ms) {
  if (!ready_.load(std::memory_order_acquire)) return std::nullopt;
  std::optional<HomeStatusUpdate> update;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    update = std::move(result_);
    result_.reset();
    ready_.store(false, std::memory_order_release);
  }
  if (!update) return std::nullopt;
  // A probe that gave no answer is not evidence that the obstacle is gone: the
  // previous Blocked/Debris verdict stands until a check actually reports.
  if (!update->check.ran && verdict_) update->verdict = *verdict_;
  verdict_ = update->verdict;
  taken_at_ms_ = now_ms;
  return update;
}

bool HomeStatus::RepollDue(std::int64_t now_ms) const {
  if (!verdict_ || *verdict_ == HomeVerdict::Ready) return false;
  if (ready_.load(std::memory_order_acquire)) return false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (busy_ || want_check_ || want_sweep_) return false;
  }
  return now_ms - taken_at_ms_ >= kRepollMs;
}

}  // namespace thps
