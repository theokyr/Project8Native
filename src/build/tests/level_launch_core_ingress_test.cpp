#include "level_launch_core_ingress.h"

#include <array>
#include <cstdlib>
#include <iostream>

namespace {
using namespace thps8::level_launch_core;
constexpr BoundaryOwnerToken kOwner = 0x5353u;
void Check(bool value, const char *message) {
  if (!value) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
void TestOrderOwnershipAndUnknown() {
  Ingress ingress(kOwner);
  Check(ingress.Submit({CallerClass::Retry}, kOwner).sequence == 1 &&
            ingress.Submit({CallerClass::LaunchGame}, kOwner).sequence == 2 &&
            ingress.Submit({CallerClass::Unknown}, kOwner).sequence == 3,
        "admission sequence exact");
  std::array<Evidence, 3> output{};
  Check(ingress.Drain(7, output).status == DrainStatus::WrongBoundaryOwner &&
            ingress.Pending() == 3, "wrong owner is nonconsuming");
  Check(ingress.Drain(kOwner, output).count == 3 &&
            output[0].observation.caller == CallerClass::Retry &&
            output[1].observation.caller == CallerClass::LaunchGame &&
            output[0].usable && output[1].usable &&
            !output[2].caller_known && !output[2].usable,
        "FIFO and fail-closed class derivation exact");
  const auto counters = ingress.SnapshotCounters();
  Check(counters.submitted == 3 && counters.accepted == 3 &&
            counters.drained == 3 && counters.pending == 0 &&
            counters.unknown_callers == 1 && !counters.integrity,
        "unknown caller poisons engaged integrity");
}
void TestProducerCapacityAndClosure() {
  Ingress ingress(kOwner);
  ingress.Submit({CallerClass::Unnamed}, 9);
  std::array<Evidence, 1> one{};
  ingress.Drain(kOwner, one);
  Check(!one[0].producer_owner_match && !one[0].usable &&
            ingress.SnapshotCounters().producer_owner_mismatches == 1,
        "producer mismatch retained unusable");
  for (std::size_t i = 0; i < Ingress::kCapacity; ++i)
    Check(ingress.Submit({CallerClass::Retry}, kOwner).status ==
              AdmissionStatus::Accepted, "capacity prefix accepted");
  Check(ingress.Submit({CallerClass::Retry}, kOwner).status ==
            AdmissionStatus::QueueFull, "overflow explicit");
  ingress.Close(); ingress.Close();
  Check(ingress.Submit({CallerClass::Retry}, kOwner).status ==
            AdmissionStatus::Closed, "closure rejects");
  const auto c = ingress.SnapshotCounters();
  Check(c.submitted == c.accepted + c.dropped + c.rejected_closed &&
            c.accepted == c.drained + c.pending && !c.integrity,
        "transport partitions remain exact");
}
}  // namespace
int main() { TestOrderOwnershipAndUnknown(); TestProducerCapacityAndClosure(); }
