#include "frontend_readiness_witness_capture.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <vector>

namespace fr = thps8::frontend_readiness;

namespace {

void Check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

struct Fixture {
  std::unordered_map<std::uint32_t, std::uint32_t> words;
  std::vector<std::uint32_t> reads;
  std::size_t fail_read = 0;
  std::vector<std::uint32_t> scripted_owner;
  std::size_t owner_reads = 0;
  std::uint64_t originals = 0;
  std::uint64_t result = 1;
  bool original_entered = false;
  bool read_after_original = false;
  fr::WitnessEvidence evidence{};
  fr::ProducerToken producer = 0;
  std::size_t observations = 0;
};

bool Read(void *context, std::uint32_t address, void *destination,
          std::size_t size) {
  auto &f = *static_cast<Fixture *>(context);
  f.read_after_original |= f.original_entered;
  f.reads.push_back(address);
  if (f.fail_read != 0 && f.reads.size() == f.fail_read)
    return false;
  std::uint32_t value = 0;
  if (address == fr::kFrontendOwnerGlobal &&
      f.owner_reads < f.scripted_owner.size()) {
    value = f.scripted_owner[f.owner_reads++];
  } else {
    const auto it = f.words.find(address);
    if (it == f.words.end() || size != 4)
      return false;
    value = it->second;
  }
  auto *bytes = static_cast<std::uint8_t *>(destination);
  bytes[0] = static_cast<std::uint8_t>(value >> 24);
  bytes[1] = static_cast<std::uint8_t>(value >> 16);
  bytes[2] = static_cast<std::uint8_t>(value >> 8);
  bytes[3] = static_cast<std::uint8_t>(value);
  return true;
}

std::uint64_t Original(void *context, void *, std::uint8_t *) {
  auto &f = *static_cast<Fixture *>(context);
  ++f.originals;
  f.original_entered = true;
  return f.result;
}

void Observe(void *context, fr::WitnessEvidence evidence,
             fr::ProducerToken producer) {
  auto &f = *static_cast<Fixture *>(context);
  f.evidence = evidence;
  f.producer = producer;
  ++f.observations;
}

Fixture Make(std::uint64_t result = 1) {
  Fixture f;
  f.words[fr::kFrontendOwnerGlobal] = 0x1000;
  f.words[0x1020] = 0x2000;
  f.result = result;
  return f;
}

fr::CaptureOps Ops(Fixture &f) {
  return {.read_context = &f,
          .read = &Read,
          .original_context = &f,
          .original = &Original,
          .observation_context = &f,
          .observe = &Observe};
}

void CheckCommon(const Fixture &f, fr::CapturePhase phase,
                 fr::WitnessDisposition disposition) {
  Check(f.originals == 1, "retail original executes exactly once");
  Check(!f.read_after_original, "capture performs no post-original reads");
  Check(f.observations == 1, "one exact attempt publishes one observation");
  Check(f.evidence.disposition == disposition, "expected disposition");
  (void)phase;
}

void TestPositiveCanonicalValues() {
  for (const auto result : {std::uint64_t{0}, std::uint64_t{1}}) {
    auto f = Make(result);
    fr::WitnessCapture capture;
    const auto returned =
        capture.Capture(Ops(f), nullptr, nullptr,
                        fr::kNaturalWitnessLinkRegister, 0x2000, 0x4444);
    Check(returned == result, "exact original result is preserved");
    CheckCommon(f, fr::CapturePhase::Captured,
                result ? fr::WitnessDisposition::CapturedTrue
                       : fr::WitnessDisposition::CapturedFalse);
    Check(f.reads ==
              std::vector<std::uint32_t>{fr::kFrontendOwnerGlobal, 0x1020,
                                         fr::kFrontendOwnerGlobal, 0x1020},
          "two passes read only global owner and owner state");
    Check(f.evidence.exact_candidate && f.evidence.stable_owner_state &&
              f.evidence.receiver_matches_state &&
              f.evidence.canonical_result && f.evidence.value == (result != 0),
          "success evidence is closed and complete");
    Check(f.producer == 0x4444, "producer is carried only to private sink");
    const auto snapshot = capture.Snapshot();
    Check(snapshot.phase == fr::CapturePhase::Captured &&
              snapshot.counters.calls == 1 &&
              snapshot.counters.capture_attempts == 1 &&
              snapshot.counters.captured == 1 &&
              snapshot.counters.failed == 0 &&
              snapshot.counters.originals == 1 &&
              snapshot.counters.original_returns == 1 &&
              snapshot.counters.original_faults == 0 &&
              snapshot.counters.original_inflight == 0 &&
              snapshot.counters.observations == 1,
          "successful one-shot accounting is exact");
  }
}

void TestFailures() {
  {
    auto f = Make();
    f.fail_read = 1;
    fr::WitnessCapture c;
    (void)c.Capture(Ops(f), nullptr, nullptr, fr::kNaturalWitnessLinkRegister,
                    0x2000, 1);
    CheckCommon(f, fr::CapturePhase::Failed,
                fr::WitnessDisposition::ReadUnavailable);
    Check(c.Snapshot().phase == fr::CapturePhase::Failed,
          "read failure permanently fails one-shot");
  }
  {
    auto f = Make();
    f.words[fr::kFrontendOwnerGlobal] = 0;
    fr::WitnessCapture c;
    (void)c.Capture(Ops(f), nullptr, nullptr, fr::kNaturalWitnessLinkRegister,
                    0x2000, 1);
    CheckCommon(f, fr::CapturePhase::Failed,
                fr::WitnessDisposition::ZeroPointer);
  }
  {
    auto f = Make();
    f.words[fr::kFrontendOwnerGlobal] = 0xfffffff0u;
    fr::WitnessCapture c;
    (void)c.Capture(Ops(f), nullptr, nullptr, fr::kNaturalWitnessLinkRegister,
                    0x2000, 1);
    CheckCommon(f, fr::CapturePhase::Failed,
                fr::WitnessDisposition::AddressOverflow);
  }
  {
    auto f = Make();
    f.scripted_owner = {0x1000, 0x3000};
    f.words[0x3020] = 0x2000;
    fr::WitnessCapture c;
    (void)c.Capture(Ops(f), nullptr, nullptr, fr::kNaturalWitnessLinkRegister,
                    0x2000, 1);
    CheckCommon(f, fr::CapturePhase::Failed,
                fr::WitnessDisposition::TornSnapshot);
  }
  {
    auto f = Make();
    fr::WitnessCapture c;
    (void)c.Capture(Ops(f), nullptr, nullptr, fr::kNaturalWitnessLinkRegister,
                    0x3000, 1);
    CheckCommon(f, fr::CapturePhase::Failed,
                fr::WitnessDisposition::ReceiverMismatch);
  }
  {
    auto f = Make(2);
    fr::WitnessCapture c;
    Check(c.Capture(Ops(f), nullptr, nullptr, fr::kNaturalWitnessLinkRegister,
                    0x2000, 1) == 2,
          "noncanonical retail result is still returned unchanged");
    CheckCommon(f, fr::CapturePhase::Failed,
                fr::WitnessDisposition::NonCanonicalResult);
  }
}

bool ThrowRead(void *, std::uint32_t, void *, std::size_t) {
  throw std::runtime_error("checked read failure");
}

std::uint64_t ThrowOriginal(void *context, void *, std::uint8_t *) {
  auto &f = *static_cast<Fixture *>(context);
  ++f.originals;
  throw std::runtime_error("retail failure");
}

void ThrowObserve(void *, fr::WitnessEvidence, fr::ProducerToken) {
  throw std::runtime_error("sink failure");
}

void TestThrowingCallbacks() {
  {
    auto f = Make();
    auto ops = Ops(f);
    ops.read = &ThrowRead;
    fr::WitnessCapture capture;
    const auto result = capture.Capture(
        ops, nullptr, nullptr, fr::kNaturalWitnessLinkRegister, 0x2000, 1);
    const auto snapshot = capture.Snapshot();
    Check(result == 1 && f.originals == 1 &&
              snapshot.phase == fr::CapturePhase::Failed &&
              snapshot.counters.failed == 1 &&
              f.evidence.disposition == fr::WitnessDisposition::ReadUnavailable,
          "throwing checked read becomes unavailable and cannot skip retail");
  }
  {
    auto f = Make();
    auto ops = Ops(f);
    ops.original = &ThrowOriginal;
    fr::WitnessCapture capture;
    bool threw = false;
    try {
      (void)capture.Capture(ops, nullptr, nullptr,
                            fr::kNaturalWitnessLinkRegister, 0x2000, 1);
    } catch (const std::runtime_error &) {
      threw = true;
    }
    auto snapshot = capture.Snapshot();
    Check(threw && snapshot.phase == fr::CapturePhase::Failed &&
              snapshot.counters.calls == 1 &&
              snapshot.counters.capture_attempts == 1 &&
              snapshot.counters.failed == 1 &&
              snapshot.counters.originals == 1 &&
              snapshot.counters.original_returns == 0 &&
              snapshot.counters.original_faults == 1 &&
              snapshot.counters.original_inflight == 0 &&
              snapshot.counters.observations == 0 && f.observations == 0,
          "throwing original terminally fails without normal-return evidence");

    f.original_entered = false;
    ops.original = &Original;
    const auto repeated = capture.Capture(
        ops, nullptr, nullptr, fr::kNaturalWitnessLinkRegister, 0x2000, 1);
    snapshot = capture.Snapshot();
    Check(repeated == 1 && snapshot.phase == fr::CapturePhase::Failed &&
              snapshot.counters.calls == 2 &&
              snapshot.counters.capture_attempts == 1 &&
              snapshot.counters.repeats == 1 &&
              snapshot.counters.failed_terminal_passthroughs == 1 &&
              snapshot.counters.originals == 2 &&
              snapshot.counters.original_returns == 1 &&
              snapshot.counters.original_faults == 1 &&
              snapshot.counters.failed == 1 &&
              snapshot.counters.reentries == 0 &&
              snapshot.counters.observations == 0,
          "post-throw exact repeat runs retail with restored depth and no "
          "recapture");
  }
  {
    auto f = Make();
    auto ops = Ops(f);
    ops.observe = &ThrowObserve;
    fr::WitnessCapture capture;
    const auto result = capture.Capture(
        ops, nullptr, nullptr, fr::kNaturalWitnessLinkRegister, 0x2000, 1);
    auto snapshot = capture.Snapshot();
    Check(result == 1 && snapshot.phase == fr::CapturePhase::Captured &&
              snapshot.counters.captured == 1 &&
              snapshot.counters.observations == 0 &&
              snapshot.counters.observation_delivery_failures == 1,
          "throwing sink cannot perturb retail return or capture outcome");
    ops.observe = &Observe;
    f.original_entered = false;
    (void)capture.Capture(ops, nullptr, nullptr,
                          fr::kNaturalWitnessLinkRegister, 0x2000, 1);
    snapshot = capture.Snapshot();
    Check(
        snapshot.phase == fr::CapturePhase::Captured &&
            snapshot.counters.repeats == 1 &&
            snapshot.counters.captured_terminal_passthroughs == 1 &&
            snapshot.counters.originals == 2 &&
            snapshot.counters.observations == 0 &&
            snapshot.counters.observation_delivery_failures == 1,
        "sink failure remains finalized and later exact call is only a repeat");
  }
  {
    auto f = Make();
    auto ops = Ops(f);
    fr::WitnessCapture capture;
    (void)capture.Capture(ops, nullptr, nullptr,
                          fr::kNaturalWitnessLinkRegister, 0x2000, 1);
    ops.original = &ThrowOriginal;
    bool threw = false;
    try {
      (void)capture.Capture(ops, nullptr, nullptr,
                            fr::kNaturalWitnessLinkRegister, 0x2000, 1);
    } catch (const std::runtime_error &) {
      threw = true;
    }
    const auto snapshot = capture.Snapshot();
    Check(threw && snapshot.phase == fr::CapturePhase::Captured &&
              snapshot.counters.calls == 2 &&
              snapshot.counters.capture_attempts == 1 &&
              snapshot.counters.repeats == 1 &&
              snapshot.counters.captured_terminal_passthroughs == 1 &&
              snapshot.counters.failed_terminal_passthroughs == 0 &&
              snapshot.counters.originals == 2 &&
              snapshot.counters.original_returns == 1 &&
              snapshot.counters.original_faults == 1 &&
              snapshot.counters.original_inflight == 0,
          "throwing captured-terminal pass-through is balanced and visible");
  }
}

void TestNonCandidateAndRepeat() {
  auto f = Make();
  fr::WitnessCapture c;
  (void)c.Capture(Ops(f), nullptr, nullptr, 0xDEADBEEFu, 0x2000, 1);
  Check(c.Snapshot().phase == fr::CapturePhase::Armed && f.reads.empty() &&
            f.observations == 0,
        "noncandidate cannot consume the armed one-shot");
  f.original_entered = false;
  (void)c.Capture(Ops(f), nullptr, nullptr, fr::kNaturalWitnessLinkRegister,
                  0x2000, 1);
  f.original_entered = false;
  (void)c.Capture(Ops(f), nullptr, nullptr, fr::kNaturalWitnessLinkRegister,
                  0x2000, 1);
  const auto s = c.Snapshot();
  Check(s.phase == fr::CapturePhase::Captured && s.counters.calls == 3 &&
            s.counters.non_candidates == 1 && s.counters.repeats == 1 &&
            s.counters.originals == 3 && s.counters.observations == 1,
        "repeat calls execute retail but cannot replace first evidence");
}

void TestRecurrentNaturalCallsRemainRetailPassThroughs() {
  auto f = Make();
  fr::WitnessCapture capture;
  auto ops = Ops(f);
  for (std::uint64_t call = 0; call < 230; ++call) {
    f.original_entered = false;
    Check(capture.Capture(ops, nullptr, nullptr,
                          fr::kNaturalWitnessLinkRegister, 0x2000, 1) == 1,
          "every recurrent natural call preserves the retail result");
  }
  const auto snapshot = capture.Snapshot();
  Check(snapshot.phase == fr::CapturePhase::Captured &&
            snapshot.counters.calls == 230 &&
            snapshot.counters.capture_attempts == 1 &&
            snapshot.counters.captured == 1 &&
            snapshot.counters.repeats == 229 &&
            snapshot.counters.captured_terminal_passthroughs == 229 &&
            snapshot.counters.failed_terminal_passthroughs == 0 &&
            snapshot.counters.originals == 230 && f.originals == 230 &&
            snapshot.counters.original_returns == 230 &&
            snapshot.counters.original_faults == 0 &&
            snapshot.counters.original_inflight == 0 &&
            snapshot.counters.observations == 1 && f.observations == 1,
        "230 natural calls produce one witness and 229 retail pass-throughs");
}

struct ReentryContext {
  fr::WitnessCapture *capture = nullptr;
  fr::CaptureOps ops{};
  std::atomic<unsigned> calls{0};
  bool nested = false;
};

std::uint64_t ReenterOriginal(void *context, void *, std::uint8_t *) {
  auto &r = *static_cast<ReentryContext *>(context);
  ++r.calls;
  if (!r.nested) {
    r.nested = true;
    (void)r.capture->Capture(r.ops, nullptr, nullptr,
                             fr::kNaturalWitnessLinkRegister, 0x2000, 9);
  }
  return 1;
}

void TestReentry() {
  auto f = Make();
  fr::WitnessCapture capture;
  ReentryContext r{.capture = &capture};
  r.ops = Ops(f);
  r.ops.original_context = &r;
  r.ops.original = &ReenterOriginal;
  (void)capture.Capture(r.ops, nullptr, nullptr,
                        fr::kNaturalWitnessLinkRegister, 0x2000, 9);
  const auto s = capture.Snapshot();
  Check(r.calls == 2 && s.counters.calls == 2 && s.counters.originals == 2 &&
            s.counters.reentries == 1 && s.counters.capture_attempts == 1 &&
            s.counters.captured == 1,
        "recursive exact call is counted and cannot recapture");
}

struct BlockingOriginal {
  std::mutex mutex;
  std::condition_variable cv;
  bool entered = false;
  bool release = false;
  std::atomic<unsigned> calls{0};
};

std::uint64_t BlockOriginal(void *context, void *, std::uint8_t *) {
  auto &b = *static_cast<BlockingOriginal *>(context);
  const auto call = ++b.calls;
  if (call == 1) {
    std::unique_lock lock(b.mutex);
    b.entered = true;
    b.cv.notify_all();
    b.cv.wait(lock, [&] { return b.release; });
  }
  return 1;
}

void TestConcurrentOverlap() {
  auto f = Make();
  fr::WitnessCapture capture;
  BlockingOriginal blocking;
  auto ops = Ops(f);
  ops.original_context = &blocking;
  ops.original = &BlockOriginal;
  std::thread first([&] {
    (void)capture.Capture(ops, nullptr, nullptr,
                          fr::kNaturalWitnessLinkRegister, 0x2000, 7);
  });
  {
    std::unique_lock lock(blocking.mutex);
    blocking.cv.wait(lock, [&] { return blocking.entered; });
  }
  std::thread second([&] {
    (void)capture.Capture(ops, nullptr, nullptr,
                          fr::kNaturalWitnessLinkRegister, 0x2000, 7);
  });
  second.join();
  {
    std::lock_guard lock(blocking.mutex);
    blocking.release = true;
  }
  blocking.cv.notify_all();
  first.join();
  const auto s = capture.Snapshot();
  Check(blocking.calls == 2 && s.counters.calls == 2 &&
            s.counters.originals == 2 && s.counters.overlaps == 1 &&
            s.counters.capture_attempts == 1 && s.counters.captured == 1,
        "concurrent overlap is counted and cannot replace active capture");
}

} // namespace

int main() {
  TestPositiveCanonicalValues();
  TestFailures();
  TestThrowingCallbacks();
  TestNonCandidateAndRepeat();
  TestRecurrentNaturalCallsRemainRetailPassThroughs();
  TestReentry();
  TestConcurrentOverlap();
  std::cout << "frontend readiness witness capture tests passed\n";
}
