// The launcher's answer to "is anything in the way of pressing Play?", asked
// off the UI thread (plan M3).
//
// `thps_p8_launch --check --json` is the single source of truth for live game
// instances and orphaned shared-memory segments; this module only runs it,
// reads it and classifies it. It used to run inline on the UI thread
// (RefreshHomeState/RunCheck), which meant no frame was ever drawn while it
// worked and a wedged probe froze the window. Here it runs on a short-lived
// worker, bounded in bytes and in time, and hands its verdict to the loop
// through one mutex-guarded slot that the loop drains once per frame - the same
// shape as the extraction worker, and the same rule: the worker never touches
// RmlUi.
//
// Everything that decides something (parsing, classification, when to ask
// again) is pure and takes its clock as an argument, so tests drive it with a
// fake runner and fake milliseconds.

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace thps {

// What `thps_p8_launch --check --json` said. The GUI forms no opinion of its
// own about process state - it renders this.
struct CheckResult {
  bool ran = false;              // the command itself worked
  int live_instances = 0;
  bool sweep_ran = false;
  int removed = 0;
  unsigned long long bytes = 0;
  std::vector<int> game_pids;    // so "Stop" has something to signal
};

// Four scalars and a pid list from a producer in this repo whose shape is
// pinned by schema_version; deliberately not a JSON library. An empty string
// yields ran == false.
[[nodiscard]] CheckResult ParseCheckJson(const std::string& json);

enum class HomeVerdict : std::uint8_t { Ready = 0, Blocked, Debris };

// A live instance outranks debris, because starting a second copy is the
// failure that black-screens both of them.
[[nodiscard]] HomeVerdict ClassifyCheck(const CheckResult& check);

struct ProbeOutcome {
  bool ran = false;        // the process started
  int exit_code = -1;
  bool timed_out = false;  // the deadline stopped it
  bool overflowed = false; // it wrote past the byte ceiling
  std::string out;
};

// Runs argv with stdout retained up to `max_bytes` and a hard deadline. On
// expiry the child is asked to stop and the outcome says so; a probe that
// never answers cannot hold the caller past `timeout_ms` plus the child's own
// reaction to SIGTERM. Called from the worker thread only.
[[nodiscard]] ProbeOutcome RunProbeWithTimeout(
    const std::vector<std::string>& argv, std::int64_t timeout_ms,
    std::size_t max_bytes);

using ProbeRunner = std::function<ProbeOutcome(const std::vector<std::string>&,
                                               std::int64_t timeout_ms)>;

struct HomeStatusOptions {
  ProbeRunner runner;  // empty: the real, bounded runner
  std::int64_t check_timeout_ms = 5000;
  std::int64_t sweep_timeout_ms = 15000;
  std::size_t max_output_bytes = 64 * 1024;
};

struct HomeStatusUpdate {
  CheckResult check;
  HomeVerdict verdict = HomeVerdict::Ready;
  bool timed_out = false;  // the check itself did not answer in time
  bool swept = false;      // a clean-up was part of this request
  bool sweep_ok = false;   // ... and it reported success
};

class HomeStatus final {
 public:
  // The 1 s self-refresh while Blocked or Debris (plan 2.5).
  static constexpr std::int64_t kRepollMs = 1000;

  explicit HomeStatus(std::filesystem::path launcher,
                      HomeStatusOptions options = {});
  ~HomeStatus();
  HomeStatus(const HomeStatus&) = delete;
  HomeStatus& operator=(const HomeStatus&) = delete;

  // UI thread. Requests coalesce: asking while a worker is running schedules
  // exactly one more pass after it. Returns false when the request merged into
  // an already queued one.
  bool RequestCheck();
  // Reclaims orphaned segments (`--sweep-only`), then checks again, so the
  // update that follows is a fresh verdict and never a guess.
  bool RequestSweep();

  [[nodiscard]] bool busy() const;
  // UI thread, once per frame. Cheap when nothing is waiting.
  [[nodiscard]] std::optional<HomeStatusUpdate> Take(std::int64_t now_ms);

  // True when the last verdict can clear by itself (Blocked/Debris), nothing
  // is in flight, and kRepollMs has passed since it was taken.
  [[nodiscard]] bool RepollDue(std::int64_t now_ms) const;
  // The last verdict handed out by Take(); nullopt before the first.
  [[nodiscard]] std::optional<HomeVerdict> verdict() const { return verdict_; }

 private:
  void StartLocked();
  void Work();

  const std::filesystem::path launcher_;
  HomeStatusOptions options_;

  mutable std::mutex mutex_;
  std::thread worker_;
  bool busy_ = false;
  bool want_check_ = false;
  bool want_sweep_ = false;
  std::optional<HomeStatusUpdate> result_;
  std::atomic<bool> ready_{false};

  // UI-thread-only.
  std::optional<HomeVerdict> verdict_;
  std::int64_t taken_at_ms_ = 0;
};

}  // namespace thps
