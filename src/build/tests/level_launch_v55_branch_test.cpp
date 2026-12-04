#include "level_launch_v55_branch_capture.h"
#include "level_launch_v55_branch_transport.h"

#include <array>
#include <cstdlib>
#include <iostream>

namespace branch = thps8::level_launch_v55_branch;

namespace {

void Check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

std::uint64_t ReturnOriginal(void *context, void *, std::uint8_t *) {
  ++*static_cast<unsigned *>(context);
  return 0x100000001ull;
}

bool Submit(void *context, branch::Observation observation,
            branch::ProducerToken producer) noexcept {
  return static_cast<branch::Ingress *>(context)
             ->Submit(observation, producer)
             .status == branch::AdmissionStatus::Accepted;
}

void TestAbiShapeAndOpaqueReturn() {
  Check(branch::ClassifyReturnShape(0) == branch::ReturnShape::ExactZero64,
        "exact zero");
  Check(branch::ClassifyReturnShape(1) == branch::ReturnShape::ExactOne64,
        "exact one");
  Check(branch::ClassifyReturnShape(0x100000000ull) ==
            branch::ReturnShape::Low32ZeroUpperNonzero,
        "upper nonzero low zero");
  Check(branch::ClassifyReturnShape(0x100000001ull) ==
            branch::ReturnShape::Low32OneUpperNonzero,
        "upper nonzero low one");
  Check(branch::ClassifyReturnShape(2) ==
            branch::ReturnShape::OtherNoncanonical,
        "other ABI shape");

  branch::Capture capture;
  unsigned calls = 0;
  Check(branch::CaptureAroundOriginal(capture, &calls, ReturnOriginal, nullptr,
                                      nullptr, branch::kEarlyPredicateLr) ==
            0x100000001ull,
        "full r3 is returned unchanged");
  Check(calls == 1 &&
            capture.SnapshotCounters().calls_ignored_outside_scope == 1,
        "unrelated pre-admission call is ignored");
}

void TestAtomicPathsAndPoisoning() {
  constexpr branch::ProducerToken kOwner = 0x5155u;
  branch::Capture capture;
  branch::Ingress ingress(kOwner);

  auto early_only = capture.OpenScope(nullptr, nullptr, kOwner);
  Check(static_cast<bool>(early_only), "early-only scope admitted");
  capture.ObserveReturn(nullptr, nullptr, branch::kEarlyPredicateLr, 0);
  Check(early_only.CloseNormal(&ingress, Submit), "early-only published");

  auto two_stage = capture.OpenScope(nullptr, nullptr, kOwner);
  Check(static_cast<bool>(two_stage), "two-stage scope admitted");
  capture.ObserveReturn(nullptr, nullptr, branch::kEarlyPredicateLr, 1);
  capture.ObserveReturn(nullptr, nullptr, branch::kPostStorePredicateLr,
                        0x100000001ull);
  Check(two_stage.CloseNormal(&ingress, Submit), "two-stage published");

  auto poison = capture.OpenScope(nullptr, nullptr, kOwner);
  Check(static_cast<bool>(poison), "poison scope admitted");
  capture.ObserveReturn(nullptr, nullptr, branch::kPostStorePredicateLr, 1);
  capture.ObserveReturn(nullptr, nullptr, 0xDEADBEEFu, 0);
  Check(poison.CloseNormal(&ingress, Submit), "poison record retained");

  std::array<branch::Evidence, 3> output{};
  Check(ingress.Drain(kOwner, output) == 3, "one record per scope drained");
  Check(output[0].observation.path == branch::Path::EarlyOnly &&
            output[0].observation.post.reach == branch::Reach::NotReached &&
            output[0].usable,
        "early-only has explicit post NotReached");
  Check(output[1].observation.path == branch::Path::EarlyThenPost &&
            output[1].observation.post.shape ==
                branch::ReturnShape::Low32OneUpperNonzero &&
            output[1].usable,
        "two-stage transaction retains both shapes");
  Check(output[2].observation.poisoned && !output[2].usable,
        "predicate order fault poisons the transaction");
  Check(capture.SnapshotCounters().unrelated_lr_calls_ignored == 1,
        "unrelated LR is transparent diagnostic only");
}

void TestHighVolumeUnrelatedLrsStayTransparent() {
  constexpr branch::ProducerToken kOwner = 0x5155u;
  branch::Capture capture;
  branch::Ingress ingress(kOwner);
  std::uint8_t base = 0;
  auto scope = capture.OpenScope(reinterpret_cast<void *>(1), &base, kOwner);
  capture.ObserveReturn(reinterpret_cast<void *>(1), &base,
                        branch::kEarlyPredicateLr, 1);
  for (std::size_t i = 0; i < 74579; ++i)
    capture.ObserveReturn(reinterpret_cast<void *>(1), &base,
                          0x82000000u + static_cast<std::uint32_t>(i), i);
  capture.ObserveReturn(reinterpret_cast<void *>(1), &base,
                        branch::kPostStorePredicateLr, 0);
  Check(scope.CloseNormal(&ingress, Submit), "interleaved scope published");
  std::array<branch::Evidence, 1> output{};
  Check(ingress.Drain(kOwner, output) == 1 && output[0].usable &&
            !output[0].observation.poisoned,
        "unrelated LR volume does not poison exact-LR transaction");
  const auto counters = capture.SnapshotCounters();
  Check(counters.calls_observed == 2 &&
            counters.unrelated_lr_calls_ignored == 74579,
        "only exact LRs count as observed evidence calls");
}

void TestFaultDiscardAndFixedBounds() {
  constexpr branch::ProducerToken kOwner = 7;
  branch::Capture capture;
  branch::Ingress ingress(kOwner);
  auto fault = capture.OpenScope(nullptr, nullptr, kOwner);
  Check(static_cast<bool>(fault), "faulting scope admitted");
  capture.ObserveReturn(nullptr, nullptr, branch::kEarlyPredicateLr, 1);
  fault.CloseFault();
  Check(ingress.SnapshotCounters().submitted == 0 &&
            capture.SnapshotCounters().scopes_discarded_fault == 1,
        "faulted scope is discarded without publication");

  const branch::Observation observation{
      .path = branch::Path::EarlyOnly,
      .early = {.reach = branch::Reach::Returned,
                .shape = branch::ReturnShape::ExactOne64},
      .post = {.reach = branch::Reach::NotReached,
               .shape = branch::ReturnShape::OtherNoncanonical},
      .poisoned = false};
  branch::PrebindFifo prebind;
  for (std::size_t i = 0; i < branch::PrebindFifo::kCapacity; ++i)
    Check(prebind.Buffer(observation, kOwner) ==
              branch::PrebindStatus::Buffered,
          "prebind capacity retained");
  Check(prebind.Buffer(observation, kOwner) == branch::PrebindStatus::Full,
        "prebind overflow rejected");
  prebind.BindAndReplay(ingress);
  for (std::size_t i = branch::PrebindFifo::kCapacity;
       i < branch::Ingress::kCapacity; ++i)
    Check(ingress.Submit(observation, kOwner).status ==
              branch::AdmissionStatus::Accepted,
          "ingress accepts through capacity");
  Check(ingress.Submit(observation, kOwner).status ==
            branch::AdmissionStatus::Full,
        "ingress overflow rejected");
}

void TestNestedExactFrameMatching() {
  branch::Capture capture;
  std::uint8_t outer_base = 0;
  std::uint8_t inner_base = 0;
  auto outer = capture.OpenScope(reinterpret_cast<void *>(1), &outer_base, 1);
  auto inner = capture.OpenScope(reinterpret_cast<void *>(2), &inner_base, 2);
  capture.ObserveReturn(reinterpret_cast<void *>(1), &outer_base,
                        branch::kEarlyPredicateLr, 1);
  Check(capture.SnapshotCounters().foreign_calls_ignored == 1,
        "outer call cannot corrupt active inner frame");
  capture.ObserveReturn(reinterpret_cast<void *>(2), &inner_base,
                        branch::kEarlyPredicateLr, 1);
  inner.CloseFault();
  capture.ObserveReturn(reinterpret_cast<void *>(1), &outer_base,
                        branch::kEarlyPredicateLr, 1);
  Check(capture.ActiveDepth() == 1,
        "closing inner restores independently correlated outer frame");
  outer.CloseFault();
}

} // namespace

int main() {
  TestAbiShapeAndOpaqueReturn();
  TestAtomicPathsAndPoisoning();
  TestHighVolumeUnrelatedLrsStayTransparent();
  TestFaultDiscardAndFixedBounds();
  TestNestedExactFrameMatching();
  std::cout << "level launch V55 branch tests passed\n";
}
