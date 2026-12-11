#include "disc_verifier.h"

#include <chrono>
#include <condition_variable>
#include <cstdlib>

#include "platform.h"

namespace thps {
namespace {

// The value of the first `"<key>"` string field, or empty.
std::string JsonString(const std::string& json, const char* key) {
  const std::string quoted = std::string("\"") + key + "\"";
  std::size_t at = json.find(quoted);
  if (at == std::string::npos) return {};
  at = json.find(':', at + quoted.size());
  if (at == std::string::npos) return {};
  const std::size_t open = json.find('"', at + 1);
  if (open == std::string::npos) return {};
  const std::size_t close = json.find('"', open + 1);
  if (close == std::string::npos) return {};
  return json.substr(open + 1, close - open - 1);
}

std::uint64_t JsonNumber(const std::string& json, const char* key) {
  const std::string quoted = std::string("\"") + key + "\"";
  const std::size_t at = json.find(quoted);
  if (at == std::string::npos) return 0;
  const std::size_t colon = json.find(':', at + quoted.size());
  if (colon == std::string::npos) return 0;
  return std::strtoull(json.c_str() + colon + 1, nullptr, 10);
}

// The real runner: one child, a watchdog that stops it on the deadline or on
// cancel, whichever comes first. Same bounds as RunProbeWithTimeout, plus the
// cancel the destructor needs.
ProbeOutcome RunIdentifyChild(const std::vector<std::string>& argv,
                              std::int64_t timeout_ms, std::size_t max_bytes,
                              const std::atomic<bool>& cancel) {
  ProbeOutcome outcome;
  platform::Child child = platform::Start(argv);
  if (!child.valid()) return outcome;
  outcome.ran = true;

  std::mutex mutex;
  std::condition_variable wake;
  bool done = false;
  bool fired = false;
  std::thread watchdog([&] {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    std::unique_lock<std::mutex> lock(mutex);
    while (!done) {
      if (cancel.load() || std::chrono::steady_clock::now() >= deadline) {
        fired = !cancel.load();
        child.RequestStop();
        return;
      }
      wake.wait_for(lock, std::chrono::milliseconds(50));
    }
  });
  outcome.exit_code = child.DrainBounded(max_bytes, &outcome.out, &outcome.overflowed);
  {
    std::lock_guard<std::mutex> lock(mutex);
    done = true;
  }
  wake.notify_all();
  watchdog.join();
  outcome.timed_out = fired;
  if (outcome.timed_out || outcome.overflowed || cancel.load()) outcome.out.clear();
  return outcome;
}

}  // namespace

const std::vector<std::string>& KnownIdentifyVerdicts() {
  static const std::vector<std::string> verdicts = {
      "EXACT", "SAME_TITLE_WRONG_BUILD", "NOT_THIS_GAME", "NOT_A_DISC", "IO_ERROR"};
  return verdicts;
}

VerifyOutcome ParseIdentifyOutput(const ProbeOutcome& probe) {
  VerifyOutcome outcome;
  outcome.timed_out = probe.timed_out;
  if (!probe.ran || probe.timed_out || probe.overflowed || probe.out.empty())
    return outcome;
  const std::string verdict = JsonString(probe.out, "verdict");
  if (verdict == "EXACT") {
    if (probe.exit_code != 0) return outcome;
    outcome.verdict = DiscVerdict::Exact;
    outcome.bytes = JsonNumber(probe.out, "bytes");
  } else if (verdict == "SAME_TITLE_WRONG_BUILD") {
    outcome.verdict = DiscVerdict::WrongBuild;
  } else if (verdict == "NOT_THIS_GAME") {
    outcome.verdict = DiscVerdict::NotThisGame;
  } else if (verdict == "NOT_A_DISC") {
    outcome.verdict = DiscVerdict::NotADisc;
  }  // IO_ERROR and anything unknown stay Unreadable
  return outcome;
}

struct DiscVerifier::State {
  std::filesystem::path tool;
  DiscVerifierOptions options;
  std::atomic<bool> cancel{false};
  std::mutex mutex;
  std::optional<VerifyResult> verify;
  std::optional<NearbyResult> nearby;
};

DiscVerifier::DiscVerifier(std::filesystem::path identify_tool,
                           DiscVerifierOptions options)
    : state_(std::make_shared<State>()) {
  state_->tool = std::move(identify_tool);
  state_->options = std::move(options);
}

DiscVerifier::~DiscVerifier() {
  state_->cancel.store(true);
  Join(verify_thread_);
  Join(nearby_thread_);
}

void DiscVerifier::Join(std::thread& thread) {
  if (thread.joinable()) thread.join();
}

bool DiscVerifier::RequestVerify(const std::string& path, std::uint64_t token) {
  if (verify_busy_.exchange(true)) return false;
  Join(verify_thread_);  // a finished worker still holds its thread object
  const std::shared_ptr<State> state = state_;
  verify_thread_ = std::thread([this, state, path, token] {
    const std::vector<std::string> argv = {state->tool.string(),
                                           "--identify_disc=" + path, "--json"};
    ProbeOutcome probe;
    if (state->options.runner) {
      probe = state->options.runner(argv, state->options.verify_timeout_ms,
                                    state->cancel);
    } else {
      probe = RunIdentifyChild(argv, state->options.verify_timeout_ms,
                               state->options.max_output_bytes, state->cancel);
    }
    VerifyResult result;
    result.token = token;
    result.path = path;
    result.outcome = ParseIdentifyOutput(probe);
    {
      std::lock_guard<std::mutex> lock(state->mutex);
      state->verify = std::move(result);
    }
    verify_busy_.store(false);
  });
  return true;
}

std::optional<VerifyResult> DiscVerifier::TakeVerify() {
  std::lock_guard<std::mutex> lock(state_->mutex);
  std::optional<VerifyResult> out = std::move(state_->verify);
  state_->verify.reset();
  return out;
}

bool DiscVerifier::RequestNearby(std::vector<std::string> candidates) {
  if (nearby_busy_.exchange(true)) return false;
  Join(nearby_thread_);
  const std::shared_ptr<State> state = state_;
  nearby_thread_ = std::thread([this, state, candidates = std::move(candidates)] {
    NearbyResult found;
    std::size_t probed = 0;
    for (const std::string& path : candidates) {
      if (state->cancel.load() || probed++ >= state->options.max_nearby_probes) break;
      const std::vector<std::string> argv = {state->tool.string(),
                                             "--identify_disc=" + path, "--json"};
      ProbeOutcome probe;
      if (state->options.runner) {
        probe = state->options.runner(argv, state->options.nearby_timeout_ms,
                                      state->cancel);
      } else {
        probe = RunIdentifyChild(argv, state->options.nearby_timeout_ms,
                                 state->options.max_output_bytes, state->cancel);
      }
      if (ParseIdentifyOutput(probe).verdict == DiscVerdict::Exact) {
        if (found.path.empty()) found.path = path;
        found.paths.push_back(path);
      }
    }
    {
      std::lock_guard<std::mutex> lock(state->mutex);
      state->nearby = std::move(found);
    }
    nearby_busy_.store(false);
  });
  return true;
}

std::optional<DiscVerifier::NearbyResult> DiscVerifier::TakeNearby() {
  std::lock_guard<std::mutex> lock(state_->mutex);
  std::optional<NearbyResult> out = std::move(state_->nearby);
  state_->nearby.reset();
  return out;
}

}  // namespace thps
