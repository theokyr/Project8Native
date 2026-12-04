#include "level_launch_core_capture.h"

#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace thps8::level_launch_core;
void Check(bool value, const char *message) {
  if (!value) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
struct Fixture {
  void *guest = reinterpret_cast<void *>(0x1110u);
  std::uint8_t *base = reinterpret_cast<std::uint8_t *>(0x2220u);
  int originals = 0;
  bool throw_original = false;
  bool throw_sink = false;
  std::vector<Observation> observations;
  CaptureCounters counters;
};
void Original(void *context, void *guest, std::uint8_t *base) {
  auto &f = *static_cast<Fixture *>(context);
  Check(guest == f.guest && base == f.base, "arguments preserved");
  ++f.originals;
  if (f.throw_original) throw std::runtime_error("retail");
}
void Observe(void *context, Observation observation, BoundaryOwnerToken owner) {
  auto &f = *static_cast<Fixture *>(context);
  Check(owner == 0x5353u, "producer forwarded privately");
  f.observations.push_back(observation);
  if (f.throw_sink) throw std::runtime_error("sink");
}
void Capture(Fixture &f, std::uint32_t lr) {
  CaptureOps ops{&f, Original, &f, Observe, &f.counters};
  CaptureAroundOriginal(ops, f.guest, f.base, lr, 0x5353u);
}
void TestExactClassificationAndNormalReturns() {
  Fixture f;
  const std::pair<std::uint32_t, CallerClass> cases[] = {
      {kUnnamedCallerLr, CallerClass::Unnamed},
      {kRetryCallerLr, CallerClass::Retry},
      {kLaunchGameCallerLr, CallerClass::LaunchGame},
      {kDoneJoinLevelCleanupCallerLr, CallerClass::DoneJoinLevelCleanup},
      {0xDEADBEEFu, CallerClass::Unknown}};
  for (const auto &[lr, expected] : cases) {
    Capture(f, lr);
    Check(f.observations.back().caller == expected, "exact LR class retained");
  }
  const auto counters = f.counters.SnapshotCounters();
  Check(f.originals == 5 && f.observations.size() == 5 &&
            counters.entries == 5 && counters.original_calls == 5 &&
            counters.returns == 5 && counters.Balanced(),
        "normal-return accounting is exact");
}
void TestFaultBehavior() {
  Fixture retail;
  retail.throw_original = true;
  bool propagated = false;
  try { Capture(retail, kRetryCallerLr); } catch (const std::runtime_error &) {
    propagated = true;
  }
  const auto failed = retail.counters.SnapshotCounters();
  Check(propagated && retail.originals == 1 && retail.observations.empty() &&
            failed.faults == 1 && failed.returns == 0 && failed.Balanced(),
        "retail fault propagates without return record");
  Fixture sink;
  sink.throw_sink = true;
  Capture(sink, kLaunchGameCallerLr);
  Check(sink.originals == 1 && sink.counters.SnapshotCounters().sink_faults == 1 &&
            sink.counters.SnapshotCounters().Balanced(),
        "sink fault is contained after retail return");
  Fixture absent;
  CaptureOps ops{&absent, Original, nullptr, nullptr, &absent.counters};
  CaptureAroundOriginal(ops, absent.guest, absent.base, kUnnamedCallerLr, 0);
  Check(absent.originals == 1 && absent.counters.SnapshotCounters().Balanced(),
        "absent diagnostics preserve retail behavior");
}
}  // namespace
int main() { TestExactClassificationAndNormalReturns(); TestFaultBehavior(); }
