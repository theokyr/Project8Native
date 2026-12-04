#include "loading_screen_prebind_fifo.h"

#include <cstdlib>
#include <iostream>
#include <vector>

namespace {

using namespace thps8::loading_screen;

void Check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

Observation Show() {
  return {.operation = Operation::Show,
          .caller = CallerClass::ScriptShow,
          .active_byte = 1,
          .active_valid = true};
}

Observation Hide() {
  return {.operation = Operation::Hide,
          .caller = CallerClass::ScriptHide,
          .active_byte = 0,
          .active_valid = true};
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

void TestReplayIsOrderedAndExactlyOnce() {
  PrebindFifo fifo;
  Check(fifo.Buffer(Show(), 0x1111u) == PrebindStatus::Buffered &&
            fifo.Buffer(Hide(), 0x2222u) == PrebindStatus::Buffered,
        "pre-owner observations are buffered");
  auto before = fifo.SnapshotCounters();
  Check(before.observed == 2 && before.retained == 2 && before.pending == 2 &&
            before.integrity,
        "retention accounting is exact before binding");

  ReplaySink sink;
  fifo.BindAndReplay(&sink, Admit);
  fifo.BindAndReplay(&sink, Admit);
  Check(fifo.Closed() && fifo.Pending() == 0 && sink.observations.size() == 2 &&
            sink.observations[0].operation == Operation::Show &&
            sink.observations[1].operation == Operation::Hide &&
            sink.producers[0] == 0x1111u && sink.producers[1] == 0x2222u,
        "binding replays the private-token FIFO prefix exactly once");
  const auto after = fifo.SnapshotCounters();
  Check(after.observed == 2 && after.retained == 2 && after.replayed == 2 &&
            after.lost == 0 && after.pending == 0 && after.integrity,
        "successful replay closes both conservation equations");
  Check(fifo.Buffer(Show(), 0x3333u) == PrebindStatus::Closed &&
            fifo.SnapshotCounters().observed == 2,
        "post-bind observations are left to the live ingress accounting");
}

void TestOverflowRetainsPrefix() {
  PrebindFifo fifo;
  for (std::size_t index = 0; index < PrebindFifo::kCapacity; ++index) {
    Check(fifo.Buffer(index % 2 == 0 ? Show() : Hide(), index + 1) ==
              PrebindStatus::Buffered,
          "capacity-sized prefix is retained");
  }
  Check(fifo.Buffer(Show(), 0xffffu) == PrebindStatus::Full,
        "overflow is explicit");

  ReplaySink sink;
  fifo.BindAndReplay(&sink, Admit);
  Check(sink.observations.size() == PrebindFifo::kCapacity,
        "overflow does not disturb the retained prefix");
  for (std::size_t index = 0; index < sink.producers.size(); ++index)
    Check(sink.producers[index] == index + 1,
          "FIFO producer order survives overflow");
  const auto counters = fifo.SnapshotCounters();
  Check(counters.observed == 17 && counters.retained == 16 &&
            counters.replayed == 16 && counters.lost == 1 &&
            counters.overflow == 1 && counters.pending == 0 &&
            !counters.integrity,
        "overflow loss and conservation accounting are exact");
}

void TestReplayFailureAndShutdownDiscard() {
  PrebindFifo failed;
  Check(failed.Buffer(Show(), 1) == PrebindStatus::Buffered &&
            failed.Buffer(Hide(), 2) == PrebindStatus::Buffered &&
            failed.Buffer(Show(), 3) == PrebindStatus::Buffered,
        "replay-failure fixtures are retained");
  ReplaySink sink;
  sink.reject_index = 1;
  failed.BindAndReplay(&sink, Admit);
  const auto replay = failed.SnapshotCounters();
  Check(replay.observed == 3 && replay.retained == 3 && replay.replayed == 2 &&
            replay.lost == 1 && replay.replay_failures == 1 &&
            replay.pending == 0 && !replay.integrity,
        "failed destination admission is one explicit terminal loss");

  PrebindFifo shutdown;
  Check(shutdown.Buffer(Show(), 1) == PrebindStatus::Buffered &&
            shutdown.Buffer(Hide(), 2) == PrebindStatus::Buffered,
        "shutdown fixtures are retained");
  shutdown.Close();
  shutdown.Close();
  const auto closed = shutdown.SnapshotCounters();
  Check(shutdown.Closed() && shutdown.Pending() == 0 && closed.observed == 2 &&
            closed.retained == 2 && closed.replayed == 0 && closed.lost == 2 &&
            closed.shutdown_discards == 2 && closed.pending == 0 &&
            !closed.integrity,
        "shutdown abandonment is idempotent and explicitly accounted");
}

} // namespace

int main() {
  TestReplayIsOrderedAndExactlyOnce();
  TestOverflowRetainsPrefix();
  TestReplayFailureAndShutdownDiscard();
  std::cout << "loading screen prebind FIFO tests passed\n";
  return 0;
}
