#include "level_launch_core_prebind_fifo.h"

namespace thps8::level_launch_core {

void PrebindFifo::RefreshIntegrity() noexcept {
  const bool observed_equation =
      counters_.observed == counters_.retained + counters_.overflow +
                                counters_.rejected_closed;
  const bool retained_equation =
      counters_.retained == counters_.replayed + counters_.replay_failures +
                                counters_.shutdown_discards + counters_.pending;
  counters_.integrity = observed_equation && retained_equation &&
                        counters_.overflow == 0 &&
                        counters_.rejected_closed == 0 &&
                        counters_.replay_failures == 0 &&
                        counters_.shutdown_discards == 0 &&
                        counters_.unknown_callers == 0;
}

PrebindStatus PrebindFifo::Buffer(Observation observation,
                                  BoundaryOwnerToken producer) noexcept {
  ++counters_.observed;
  if (closed_) {
    ++counters_.rejected_closed;
    RefreshIntegrity();
    return PrebindStatus::Closed;
  }
  if (size_ == kCapacity) {
    ++counters_.overflow;
    RefreshIntegrity();
    return PrebindStatus::Full;
  }
  queue_[size_++] = {.observation = observation, .producer = producer};
  ++counters_.retained;
  ++counters_.pending;
  if (observation.caller == CallerClass::Unknown)
    ++counters_.unknown_callers;
  RefreshIntegrity();
  return PrebindStatus::Buffered;
}

void PrebindFifo::BindAndReplay(void *context,
                                PrebindReplayAdmitter admitter) noexcept {
  if (closed_)
    return;
  closed_ = true;
  for (std::size_t index = 0; index < size_; ++index) {
    const auto &entry = queue_[index];
    if (admitter != nullptr &&
        admitter(context, entry.observation, entry.producer)) {
      ++counters_.replayed;
    } else {
      ++counters_.replay_failures;
    }
    --counters_.pending;
  }
  queue_ = {};
  size_ = 0;
  RefreshIntegrity();
}

void PrebindFifo::Close() noexcept {
  if (closed_)
    return;
  closed_ = true;
  counters_.shutdown_discards += size_;
  counters_.pending -= size_;
  queue_ = {};
  size_ = 0;
  RefreshIntegrity();
}

PrebindCounters PrebindFifo::SnapshotCounters() const noexcept {
  return counters_;
}
std::size_t PrebindFifo::Pending() const noexcept { return size_; }
bool PrebindFifo::Closed() const noexcept { return closed_; }

}  // namespace thps8::level_launch_core
