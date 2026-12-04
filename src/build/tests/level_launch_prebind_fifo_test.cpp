#include "level_launch_prebind_fifo.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <vector>

namespace {

using namespace thps8::level_launch;

void Check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

Observation Launch(std::uint32_t level_id) {
  return {.caller = CallerClass::LaunchLevel,
          .level_id = level_id,
          .manager_class = ManagerClass::Usable,
          .manager_global_state = ReadState::Stable,
          .manager_matches_global = true,
          .pre_level_id_state = ReadState::Stable,
          .pre_level_id_matches = true,
          .post_level_id_state = ReadState::Stable,
          .post_level_id_matches = true,
          .post_launch_flag_state = ReadState::Stable,
          .post_launch_flag_matches = true};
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

void TestReplayIsOrderedAndExactlyOnce() {
  PrebindFifo fifo;
  Check(fifo.Buffer(Launch(0x11111111u), 0x1111u) ==
                PrebindStatus::Buffered &&
            fifo.Buffer(Launch(0x22222222u), 0x2222u) ==
                PrebindStatus::Buffered,
        "pre-owner launches are retained");
  const auto before = fifo.SnapshotCounters();
  Check(before.observed == 2 && before.retained == 2 && before.pending == 2 &&
            before.integrity,
        "both prebind conservation equations hold before binding");

  ReplaySink sink;
  fifo.BindAndReplay(&sink, Admit);
  fifo.BindAndReplay(&sink, Admit);
  Check(fifo.Closed() && fifo.Pending() == 0 && sink.observations.size() == 2 &&
            sink.observations[0].level_id == 0x11111111u &&
            sink.observations[1].level_id == 0x22222222u &&
            sink.producers[0] == 0x1111u && sink.producers[1] == 0x2222u,
        "binding replays the exact FIFO prefix once");
  const auto after = fifo.SnapshotCounters();
  Check(after.observed == 2 && after.retained == 2 && after.replayed == 2 &&
            after.pending == 0 && after.integrity,
        "successful replay closes the retained partition");

  Check(fifo.Buffer(Launch(3), 3) == PrebindStatus::Closed,
        "closed FIFO fails closed");
  const auto rejected = fifo.SnapshotCounters();
  Check(rejected.observed == 3 && rejected.retained == 2 &&
            rejected.rejected_closed == 1 && !rejected.integrity,
        "closed rejection remains in the observed partition");
}

void TestOverflowRetainsExactPrefix() {
  PrebindFifo fifo;
  for (std::size_t index = 0; index < PrebindFifo::kCapacity; ++index) {
    Check(fifo.Buffer(Launch(static_cast<std::uint32_t>(index)), index + 1) ==
              PrebindStatus::Buffered,
          "capacity-sized prefix is retained");
  }
  Check(fifo.Buffer(Launch(0xffffffffu), 0xffffu) == PrebindStatus::Full,
        "overflow fails closed");

  ReplaySink sink;
  fifo.BindAndReplay(&sink, Admit);
  Check(sink.observations.size() == PrebindFifo::kCapacity,
        "overflow does not disturb the retained prefix");
  for (std::size_t index = 0; index < sink.observations.size(); ++index) {
    Check(sink.observations[index].level_id == index &&
              sink.producers[index] == index + 1,
          "observation and producer FIFO order survive overflow");
  }
  const auto counters = fifo.SnapshotCounters();
  Check(counters.observed == 17 && counters.retained == 16 &&
            counters.overflow == 1 && counters.replayed == 16 &&
            counters.pending == 0 && !counters.integrity,
        "overflow and both exact partitions are conserved");
}

void TestReplayFailuresAreTerminal() {
  PrebindFifo fifo;
  Check(fifo.Buffer(Launch(1), 1) == PrebindStatus::Buffered &&
            fifo.Buffer(Launch(2), 2) == PrebindStatus::Buffered &&
            fifo.Buffer(Launch(3), 3) == PrebindStatus::Buffered,
        "replay failure fixtures are retained");
  ReplaySink sink;
  sink.reject_index = 1;
  fifo.BindAndReplay(&sink, Admit);
  const auto counters = fifo.SnapshotCounters();
  Check(sink.observations.size() == 3 && counters.observed == 3 &&
            counters.retained == 3 && counters.replayed == 2 &&
            counters.replay_failures == 1 && counters.pending == 0 &&
            !counters.integrity,
        "a destination rejection is one terminal replay failure");

  PrebindFifo null_destination;
  Check(null_destination.Buffer(Launch(4), 4) == PrebindStatus::Buffered,
        "null-admitter fixture is retained");
  null_destination.BindAndReplay(nullptr, nullptr);
  Check(null_destination.SnapshotCounters().replay_failures == 1 &&
            !null_destination.SnapshotCounters().integrity,
        "missing destination fails closed without dropping accounting");
}

void TestReplayIntoLevelLaunchIngress() {
  constexpr BoundaryOwnerToken kOwner = 0x5151u;
  PrebindFifo fifo;
  Check(fifo.Buffer(Launch(0xaau), kOwner) == PrebindStatus::Buffered &&
            fifo.Buffer(Launch(0xbbu), kOwner) == PrebindStatus::Buffered,
        "ingress replay fixtures are retained");
  Ingress ingress(kOwner);
  fifo.BindAndReplay(&ingress, AdmitToIngress);

  std::array<Evidence, 2> evidence{};
  const auto drained = ingress.Drain(kOwner, evidence);
  Check(drained.status == DrainStatus::Drained && drained.count == 2 &&
            evidence[0].observation.level_id == 0xaau &&
            evidence[1].observation.level_id == 0xbbu &&
            evidence[0].sequence == 1 && evidence[1].sequence == 2 &&
            evidence[0].producer_owner_match &&
            evidence[1].producer_owner_match,
        "replay admits the exact ordered prefix into level-launch ingress");
  Check(fifo.SnapshotCounters().integrity &&
            ingress.SnapshotCounters().accepted == 2,
        "prebind and ingress accounting agree after replay");
}

void TestShutdownDiscardIsExactAndIdempotent() {
  PrebindFifo fifo;
  Check(fifo.Buffer(Launch(1), 1) == PrebindStatus::Buffered &&
            fifo.Buffer(Launch(2), 2) == PrebindStatus::Buffered,
        "shutdown fixtures are retained");
  fifo.Close();
  fifo.Close();
  const auto counters = fifo.SnapshotCounters();
  Check(fifo.Closed() && fifo.Pending() == 0 && counters.observed == 2 &&
            counters.retained == 2 && counters.shutdown_discards == 2 &&
            counters.pending == 0 && !counters.integrity,
        "shutdown abandonment is exact and idempotent");
}

}  // namespace

int main() {
  TestReplayIsOrderedAndExactlyOnce();
  TestOverflowRetainsExactPrefix();
  TestReplayFailuresAreTerminal();
  TestReplayIntoLevelLaunchIngress();
  TestShutdownDiscardIsExactAndIdempotent();
  std::cout << "level launch prebind FIFO tests passed\n";
  return 0;
}
