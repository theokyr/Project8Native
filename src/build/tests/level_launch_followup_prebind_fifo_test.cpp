#include "level_launch_followup_prebind_fifo.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <vector>

namespace {

using namespace thps8::level_launch_followup;

void Check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

Snapshot GoodSnapshot(std::uint32_t token) {
  return {.coherent_state = ReadState::Stable,
          .manager_global_state = ReadState::Stable,
          .request_token_state = ReadState::Stable,
          .stored_request_state = ReadState::Stable,
          .launch_flag_state = ReadState::Stable,
          .manager_class = ManagerClass::Usable,
          .request_token = token,
          .stored_request = token,
          .launch_flag_byte = 1};
}

Observation Good(std::uint32_t token) {
  return {.operation = Operation::LaunchGame,
          .pre = GoodSnapshot(token),
          .post = GoodSnapshot(token),
          .manager_relation = ManagerRelation::Same};
}

struct ReplaySink {
  std::vector<Observation> observations;
  std::vector<BoundaryOwnerToken> producers;
  std::size_t reject_index = static_cast<std::size_t>(-1);
};

bool Admit(void *context, Observation observation,
           BoundaryOwnerToken producer) noexcept {
  auto &sink = *static_cast<ReplaySink *>(context);
  const auto index = sink.observations.size();
  sink.observations.push_back(observation);
  sink.producers.push_back(producer);
  return index != sink.reject_index;
}

bool AdmitToIngress(void *context, Observation observation,
                    BoundaryOwnerToken producer) noexcept {
  auto &ingress = *static_cast<Ingress *>(context);
  return ingress.Submit(observation, producer).status ==
         AdmissionStatus::Accepted;
}

void TestExactOrderedReplayIntoIngress() {
  constexpr BoundaryOwnerToken kOwner = 0x5252u;
  PrebindFifo fifo;
  Check(fifo.Buffer(Good(1), kOwner) == PrebindStatus::Buffered &&
            fifo.Buffer(Good(2), kOwner) == PrebindStatus::Buffered,
        "pre-owner followups are retained");
  Ingress ingress(kOwner);
  fifo.BindAndReplay(&ingress, AdmitToIngress);
  fifo.BindAndReplay(&ingress, AdmitToIngress);

  std::array<Evidence, 2> output{};
  Check(ingress.Drain(kOwner, output).count == 2 &&
            output[0].observation.pre.request_token == 1 &&
            output[1].observation.pre.request_token == 2,
        "binding replays exact FIFO order into followup ingress once");
  const auto counters = fifo.SnapshotCounters();
  Check(fifo.Closed() && fifo.Pending() == 0 && counters.observed == 2 &&
            counters.retained == 2 && counters.replayed == 2 &&
            counters.pending == 0 && counters.integrity,
        "successful replay closes both exact partitions");

  Check(fifo.Buffer(Good(3), kOwner) == PrebindStatus::Closed,
        "post-bind observation fails closed");
  const auto rejected = fifo.SnapshotCounters();
  Check(rejected.observed == 3 && rejected.rejected_closed == 1 &&
            !rejected.integrity,
        "closed rejection remains in the observed partition");
}

void TestOverflowAndReplayFailure() {
  PrebindFifo overflow;
  for (std::size_t index = 0; index < PrebindFifo::kCapacity; ++index) {
    Check(overflow.Buffer(Good(static_cast<std::uint32_t>(index)), index + 1) ==
              PrebindStatus::Buffered,
          "capacity-sized followup prefix is retained");
  }
  Check(overflow.Buffer(Good(0xff), 0xff) == PrebindStatus::Full,
        "prebind overflow is explicit");
  ReplaySink sink;
  overflow.BindAndReplay(&sink, Admit);
  Check(sink.observations.size() == PrebindFifo::kCapacity,
        "overflow preserves the retained prefix");
  for (std::size_t index = 0; index < sink.observations.size(); ++index) {
    Check(sink.observations[index].pre.request_token == index &&
              sink.producers[index] == index + 1,
          "observation and producer ordering remain exact");
  }
  const auto overflow_counters = overflow.SnapshotCounters();
  Check(overflow_counters.observed == 17 &&
            overflow_counters.retained == 16 &&
            overflow_counters.overflow == 1 &&
            overflow_counters.replayed == 16 &&
            !overflow_counters.integrity,
        "overflow is conserved without disturbing replay");

  PrebindFifo failure;
  Check(failure.Buffer(Good(1), 1) == PrebindStatus::Buffered &&
            failure.Buffer(Good(2), 2) == PrebindStatus::Buffered,
        "replay-failure fixtures are retained");
  ReplaySink rejecting;
  rejecting.reject_index = 0;
  failure.BindAndReplay(&rejecting, Admit);
  const auto failed = failure.SnapshotCounters();
  Check(failed.retained == 2 && failed.replayed == 1 &&
            failed.replay_failures == 1 && failed.pending == 0 &&
            !failed.integrity,
        "destination rejection is one terminal replay loss");
}

void TestShutdownLossIsExactAndIdempotent() {
  PrebindFifo fifo;
  Check(fifo.Buffer(Good(1), 1) == PrebindStatus::Buffered &&
            fifo.Buffer(Good(2), 2) == PrebindStatus::Buffered,
        "shutdown fixtures are retained");
  fifo.Close();
  fifo.Close();
  const auto counters = fifo.SnapshotCounters();
  Check(fifo.Closed() && fifo.Pending() == 0 && counters.observed == 2 &&
            counters.retained == 2 && counters.shutdown_discards == 2 &&
            counters.pending == 0 && !counters.integrity,
        "shutdown discard is exact and idempotent");

  PrebindFifo no_destination;
  Check(no_destination.Buffer(Good(3), 3) == PrebindStatus::Buffered,
        "null destination fixture is retained");
  no_destination.BindAndReplay(nullptr, nullptr);
  Check(no_destination.SnapshotCounters().replay_failures == 1 &&
            !no_destination.SnapshotCounters().integrity,
        "missing destination fails closed");
}

}  // namespace

int main() {
  TestExactOrderedReplayIntoIngress();
  TestOverflowAndReplayFailure();
  TestShutdownLossIsExactAndIdempotent();
  std::cout << "level launch followup prebind FIFO tests passed\n";
  return 0;
}
