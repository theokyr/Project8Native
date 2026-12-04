#include "loading_screen_prebind_fifo.h"

namespace thps8::loading_screen {

void PrebindFifo::RefreshIntegrity() noexcept {
  const bool observation_equation =
      counters_.observed ==
      counters_.replayed + counters_.lost + counters_.pending;
  const bool retention_equation =
      counters_.retained == counters_.replayed + counters_.replay_failures +
                                counters_.shutdown_discards + counters_.pending;
  const bool loss_equation =
      counters_.lost == counters_.overflow + counters_.replay_failures +
                            counters_.shutdown_discards;
  counters_.integrity = counters_.lost == 0 && observation_equation &&
                        retention_equation && loss_equation;
}

void PrebindFifo::RecordLoss(std::uint64_t &cause) noexcept {
  ++counters_.lost;
  ++cause;
}

PrebindStatus PrebindFifo::Buffer(Observation observation,
                                  BoundaryOwnerToken producer) noexcept {
  ++counters_.observed;
  if (closed_) {
    // Once ownership has bound (or shutdown has begun), this FIFO no longer
    // owns observations. The caller must route them to the live ingress or its
    // normal closed-admission path, so they are not charged as prebind loss.
    --counters_.observed;
    return PrebindStatus::Closed;
  }
  if (size_ == kCapacity) {
    RecordLoss(counters_.overflow);
    RefreshIntegrity();
    return PrebindStatus::Full;
  }

  queue_[size_++] = {.observation = observation, .producer = producer};
  ++counters_.retained;
  ++counters_.pending;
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
      RecordLoss(counters_.replay_failures);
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
  counters_.lost += size_;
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

} // namespace thps8::loading_screen
