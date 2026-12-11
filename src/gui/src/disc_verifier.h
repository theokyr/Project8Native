// "Is this file the supported disc?", asked off the UI thread (plan M5).
//
// `thps_p8_identify --identify_disc=<path> --json` is the only thing in the
// launcher that reads a disc image (the GUI links no SDK, plan D17). It used to
// run inline on the UI thread, so a slow USB stick or network share froze the
// window with no frame drawn and no cursor feedback (audit item 20). Here it
// runs on a short-lived worker, bounded in bytes and time, and hands its verdict
// to the loop through one mutex-guarded slot the loop drains once per frame:
// the same shape as HomeStatus and the extraction worker, and the same rule, the
// worker never touches RmlUi.
//
// Two independent jobs share the machinery:
//   * Verify(path)         the player's pick; its answer is a VerifyResult.
//   * Nearby(candidates)   startup: probe up to a few disc-sized files beside
//                          the launcher, answer with the first supported one.
// They have separate slots, so a pick made while the startup scan is still
// running is never queued behind it.
//
// Parsing is pure and tested against fixed JSON; the runner is injectable so
// tests need no process, and a stub `thps_p8_identify` can sleep in the
// offscreen scenario to prove frames are drawn meanwhile.

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "home_status.h"  // ProbeOutcome
#include "setup_flow.h"   // DiscVerdict

namespace thps {

struct VerifyOutcome {
  DiscVerdict verdict = DiscVerdict::Unreadable;
  std::uint64_t bytes = 0;  // the disc's size, Exact only
  bool timed_out = false;
};

// Turns what the worker printed into a verdict. EXACT needs exit code 0 as well
// as the verdict field; every other verdict is taken from the `"verdict"` field
// alone. Anything unparseable, empty or overflowing is Unreadable (fail closed).
[[nodiscard]] VerifyOutcome ParseIdentifyOutput(const ProbeOutcome& probe);

// Every verdict string `thps_p8_identify` can emit that the GUI maps to a cause.
// Pinned against identify/main.cpp by tests/test_launcher_contracts.py.
[[nodiscard]] const std::vector<std::string>& KnownIdentifyVerdicts();

using IdentifyRunner = std::function<ProbeOutcome(
    const std::vector<std::string>& argv, std::int64_t timeout_ms,
    const std::atomic<bool>& cancel)>;

struct DiscVerifierOptions {
  IdentifyRunner runner;  // empty: the real, bounded, cancellable runner
  std::int64_t verify_timeout_ms = 120000;
  std::int64_t nearby_timeout_ms = 10000;
  std::size_t max_output_bytes = 64 * 1024;
  std::size_t max_nearby_probes = 4;
};

struct VerifyResult {
  std::uint64_t token = 0;  // echoes the request, so a stale answer can be dropped
  std::string path;
  VerifyOutcome outcome;
};

class DiscVerifier final {
 public:
  DiscVerifier(std::filesystem::path identify_tool, DiscVerifierOptions options = {});
  // Asks any running child to stop and joins; never blocks on a slow disc.
  ~DiscVerifier();
  DiscVerifier(const DiscVerifier&) = delete;
  DiscVerifier& operator=(const DiscVerifier&) = delete;

  // UI thread. Returns false while a verification is already in flight; the
  // caller does not queue (the screen is a single-flight state).
  bool RequestVerify(const std::string& path, std::uint64_t token);
  [[nodiscard]] bool verify_busy() const { return verify_busy_.load(); }
  [[nodiscard]] std::optional<VerifyResult> TakeVerify();

  // UI thread. Probes at most `max_nearby_probes` candidates, in order, and keeps
  // every EXACT. Returns false while a scan is in flight.
  bool RequestNearby(std::vector<std::string> candidates);
  [[nodiscard]] bool nearby_busy() const { return nearby_busy_.load(); }
  // Present once per scan, when it finishes: the supported image, or nullopt
  // inside the optional-optional (empty path) when none matched.
  struct NearbyResult {
    std::string path;                // the first supported image; empty: nothing matched
    std::vector<std::string> paths;  // every supported image, in candidate order
  };
  [[nodiscard]] std::optional<NearbyResult> TakeNearby();

 private:
  struct State;
  void Join(std::thread& thread);
  std::shared_ptr<State> state_;
  std::thread verify_thread_;
  std::thread nearby_thread_;
  std::atomic<bool> verify_busy_{false};
  std::atomic<bool> nearby_busy_{false};
};

}  // namespace thps
