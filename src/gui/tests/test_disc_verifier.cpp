// The identity worker's answer, parsed and delivered off the UI thread (plan M5).

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>

#include "../src/disc_verifier.h"

using namespace thps;

namespace {

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

ProbeOutcome Out(const std::string& json, int exit_code = 0) {
  ProbeOutcome probe;
  probe.ran = true;
  probe.exit_code = exit_code;
  probe.out = json;
  return probe;
}

template <typename Take>
auto WaitFor(Take take) {
  for (int i = 0; i < 400; ++i) {
    if (auto value = take()) return value;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return decltype(take()){};
}

}  // namespace

int main() {
  // --- parsing --------------------------------------------------------------
  const VerifyOutcome exact = ParseIdentifyOutput(
      Out("{\n  \"verdict\": \"EXACT\",\n  \"bytes\": 7838315520,\n  \"xex\": 1\n}\n"));
  Check(exact.verdict == DiscVerdict::Exact && exact.bytes == 7838315520ull, "exact + bytes");
  Check(ParseIdentifyOutput(Out("{\"verdict\": \"EXACT\", \"bytes\": 5}", 3)).verdict ==
            DiscVerdict::Unreadable,
        "EXACT needs a clean exit");
  Check(ParseIdentifyOutput(Out("{\"verdict\": \"SAME_TITLE_WRONG_BUILD\"}", 1)).verdict ==
            DiscVerdict::WrongBuild,
        "wrong build");
  Check(ParseIdentifyOutput(Out("{\"verdict\": \"NOT_THIS_GAME\"}", 1)).verdict ==
            DiscVerdict::NotThisGame,
        "other game");
  Check(ParseIdentifyOutput(Out("{\"verdict\": \"NOT_A_DISC\"}", 1)).verdict ==
            DiscVerdict::NotADisc,
        "not a disc");
  Check(ParseIdentifyOutput(Out("{\"verdict\": \"IO_ERROR\"}", 1)).verdict ==
            DiscVerdict::Unreadable,
        "io error");
  Check(ParseIdentifyOutput(Out("[error] [fs] boom\n")).verdict == DiscVerdict::Unreadable,
        "garbage fails closed");
  Check(ParseIdentifyOutput(Out("")).verdict == DiscVerdict::Unreadable, "empty fails closed");
  Check(ParseIdentifyOutput({}).verdict == DiscVerdict::Unreadable, "did not run");
  ProbeOutcome late = Out("{\"verdict\": \"EXACT\", \"bytes\": 5}");
  late.timed_out = true;
  const VerifyOutcome timed = ParseIdentifyOutput(late);
  Check(timed.verdict == DiscVerdict::Unreadable && timed.timed_out, "a timeout is not exact");
  ProbeOutcome overflow = Out("{\"verdict\": \"EXACT\"}");
  overflow.overflowed = true;
  Check(ParseIdentifyOutput(overflow).verdict == DiscVerdict::Unreadable, "overflow fails closed");
  Check(KnownIdentifyVerdicts().size() == 5, "five verdict strings");

  // --- the worker -----------------------------------------------------------
  std::atomic<int> calls{0};
  DiscVerifierOptions options;
  options.runner = [&](const std::vector<std::string>& argv, std::int64_t,
                       const std::atomic<bool>&) {
    ++calls;
    Check(argv.size() == 3 && argv[0] == "tool" && argv[2] == "--json" &&
              argv[1].starts_with("--identify_disc="),
          "the worker is called with the contract's argv");
    if (argv[1].find("slow") != std::string::npos)
      std::this_thread::sleep_for(std::chrono::milliseconds(150));
    if (argv[1].find("exact") != std::string::npos)
      return Out("{\"verdict\": \"EXACT\", \"bytes\": 42}");
    return Out("{\"verdict\": \"NOT_A_DISC\"}", 1);
  };
  {
    DiscVerifier verifier("tool", options);
    Check(verifier.RequestVerify("/x/slow-exact.iso", 7), "request accepted");
    Check(verifier.verify_busy(), "busy while the worker sleeps");
    Check(!verifier.RequestVerify("/x/other.iso", 8), "single flight: a second request is refused");
    Check(!verifier.TakeVerify().has_value(), "no answer yet (the caller is not blocked)");
    const auto result = WaitFor([&] { return verifier.TakeVerify(); });
    Check(result && result->token == 7 && result->path == "/x/slow-exact.iso" &&
              result->outcome.verdict == DiscVerdict::Exact && result->outcome.bytes == 42,
          "the answer carries the request's token and path");
    Check(!verifier.TakeVerify().has_value(), "an answer is delivered once");
    for (int i = 0; i < 400 && verifier.verify_busy(); ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    Check(!verifier.verify_busy(), "idle again");
    Check(verifier.RequestVerify("/x/plain.iso", 9), "a new request after the answer");
    const auto second = WaitFor([&] { return verifier.TakeVerify(); });
    Check(second && second->token == 9 && second->outcome.verdict == DiscVerdict::NotADisc,
          "second answer");

    // Nearby: probes every candidate and reports each supported image (the first
    // one also as `path`); a pick during the scan is not queued behind it.
    calls = 0;
    Check(verifier.RequestNearby({"/n/a.iso", "/n/exact-1.iso", "/n/exact-2.iso"}), "scan");
    Check(verifier.RequestVerify("/x/exact-pick.iso", 11), "a pick can run beside the scan");
    const auto picked = WaitFor([&] { return verifier.TakeVerify(); });
    Check(picked && picked->token == 11, "pick answered");
    const auto nearby = WaitFor([&] { return verifier.TakeNearby(); });
    Check(nearby && nearby->path == "/n/exact-1.iso", "the first supported image leads");
    Check(nearby && nearby->paths == std::vector<std::string>{"/n/exact-1.iso", "/n/exact-2.iso"},
          "every supported image is listed, in candidate order");
    Check(calls == 4, "the scan probed all three candidates; the pick made the fourth call");
  }

  // --- the probe cap and an empty result ---------------------------------------
  {
    std::atomic<int> probes{0};
    DiscVerifierOptions capped;
    capped.max_nearby_probes = 2;
    capped.runner = [&](const std::vector<std::string>&, std::int64_t,
                        const std::atomic<bool>&) {
      ++probes;
      return Out("{\"verdict\": \"NOT_A_DISC\"}", 1);
    };
    DiscVerifier verifier("tool", capped);
    Check(verifier.RequestNearby({"a", "b", "c", "d"}), "scan");
    const auto nothing = WaitFor([&] { return verifier.TakeNearby(); });
    Check(nothing && nothing->path.empty() && nothing->paths.empty() && probes == 2,
          "at most max_nearby_probes candidates are probed, and an empty answer is still an answer");
  }

  // --- the real runner: a missing tool is unreadable, never a crash -----------
  {
    DiscVerifier verifier("/nonexistent/thps_p8_identify");
    Check(verifier.RequestVerify("/x/a.iso", 1), "request");
    const auto result = WaitFor([&] { return verifier.TakeVerify(); });
    Check(result && result->outcome.verdict == DiscVerdict::Unreadable,
          "a missing identify tool is Unreadable");
  }
  return 0;
}
