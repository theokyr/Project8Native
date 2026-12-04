#include "level_launch_core_prebind_fifo.h"

#include <array>
#include <cstdlib>
#include <iostream>

namespace {
using namespace thps8::level_launch_core;
void Check(bool value, const char *message) {
  if (!value) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
bool Admit(void *context, Observation observation,
           BoundaryOwnerToken producer) noexcept {
  auto &ingress = *static_cast<Ingress *>(context);
  return ingress.Submit(observation, producer).status == AdmissionStatus::Accepted;
}
void TestReplayAndUnknownPoison() {
  constexpr BoundaryOwnerToken owner = 0x5353u;
  PrebindFifo fifo;
  Check(fifo.Buffer({CallerClass::Retry}, owner) == PrebindStatus::Buffered &&
            fifo.Buffer({CallerClass::Unknown}, owner) == PrebindStatus::Buffered,
        "prebind prefix retained");
  Check(!fifo.SnapshotCounters().integrity &&
            fifo.SnapshotCounters().unknown_callers == 1,
        "unknown prebind caller poisons engaged integrity");
  Ingress ingress(owner);
  fifo.BindAndReplay(&ingress, Admit); fifo.BindAndReplay(&ingress, Admit);
  std::array<Evidence, 2> output{};
  Check(ingress.Drain(owner, output).count == 2 && output[0].sequence == 1 &&
            output[1].sequence == 2 && output[0].usable && !output[1].usable,
        "ordered replay preserves unknown unusability");
  const auto c = fifo.SnapshotCounters();
  Check(c.observed == 2 && c.retained == 2 && c.replayed == 2 &&
            c.pending == 0 && fifo.Closed(), "replay partitions exact");
}
void TestOverflowFailureAndShutdown() {
  PrebindFifo overflow;
  for (std::size_t i = 0; i < PrebindFifo::kCapacity; ++i)
    Check(overflow.Buffer({CallerClass::Unnamed}, i) == PrebindStatus::Buffered,
          "capacity prefix retained");
  Check(overflow.Buffer({CallerClass::Unnamed}, 0) == PrebindStatus::Full,
        "overflow explicit");
  overflow.BindAndReplay(nullptr, nullptr);
  const auto failed = overflow.SnapshotCounters();
  Check(failed.observed == 17 && failed.retained == 16 && failed.overflow == 1 &&
            failed.replay_failures == 16 && failed.pending == 0 &&
            !failed.integrity, "replay failures and overflow conserved");
  PrebindFifo shutdown;
  shutdown.Buffer({CallerClass::LaunchGame}, 1);
  shutdown.Close(); shutdown.Close();
  Check(shutdown.SnapshotCounters().shutdown_discards == 1 &&
            shutdown.Pending() == 0 &&
            shutdown.Buffer({CallerClass::Retry}, 1) == PrebindStatus::Closed,
        "shutdown loss and closure exact");
}
}  // namespace
int main() { TestReplayAndUnknownPoison(); TestOverflowFailureAndShutdown(); }
