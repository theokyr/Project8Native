#include "viewport_registry_membership_prebind_v59.h"

namespace thps8::viewport_registry_membership_v59 {

void Prebind::Refresh() noexcept {
  counters_.pending = size_;
  counters_.bound = bound_;
  counters_.closed = closed_;
  counters_.equations =
      counters_.observed == counters_.retained + counters_.overflow +
                                counters_.invalid + counters_.rejected_closed &&
      counters_.retained == counters_.replayed + counters_.replay_failures +
                                counters_.shutdown_discards + counters_.pending +
                                counters_.replay_in_flight;
  counters_.clean = counters_.equations && counters_.overflow == 0 &&
      counters_.invalid == 0 && counters_.rejected_closed == 0 &&
      counters_.replay_failures == 0 && counters_.shutdown_discards == 0;
}

PrebindBatchResult Prebind::Buffer(
    std::span<const InsertionInput> batch) noexcept {
  std::lock_guard lock(mutex_);
  ++counters_.observed_batches;
  counters_.observed += batch.size();
  if (closed_ || bound_) {
    counters_.rejected_closed += batch.size();
    Refresh();
    return {.status = PrebindStatus::Closed};
  }
  for (std::size_t i = 0; i < batch.size(); ++i) {
    if (!batch[i].complete || batch[i].node == 0 || batch[i].owner == 0) {
      counters_.invalid += batch.size();
      Refresh();
      return {.status = PrebindStatus::Invalid};
    }
    for (std::size_t j = 0; j < i; ++j) {
      if (batch[i].node == batch[j].node || batch[i].owner == batch[j].owner) {
        counters_.invalid += batch.size();
        Refresh();
        return {.status = PrebindStatus::Invalid};
      }
    }
    for (std::size_t j = 0; j < size_; ++j) {
      if (batch[i].node == queue_[j].node || batch[i].owner == queue_[j].owner) {
        counters_.invalid += batch.size();
        Refresh();
        return {.status = PrebindStatus::Invalid};
      }
    }
  }
  if (batch.size() > kCapacity - size_) {
    counters_.overflow += batch.size();
    Refresh();
    return {.status = PrebindStatus::Full};
  }
  for (auto input : batch) {
    // Allocator authority is valid only in the synchronous composed producer
    // call. Never persist it for later replay detached from that allocation.
    input.allocator_owner_restart_authorized = false;
    queue_[size_++] = input;
  }
  counters_.retained += batch.size();
  Refresh();
  return {.status = PrebindStatus::Buffered, .count = batch.size()};
}

void Prebind::BindAndReplay(void *context, ReplayAdmitter admitter) noexcept {
  std::array<InsertionInput, kCapacity> replay{};
  std::size_t replay_size = 0;
  {
    std::lock_guard lock(mutex_);
    if (closed_ || bound_) return;
    bound_ = true;
    closed_ = true;
    replay_size = size_;
    for (std::size_t i = 0; i < replay_size; ++i) replay[i] = queue_[i];
    counters_.replay_in_flight += replay_size;
    queue_ = {};
    size_ = 0;
    Refresh();
  }
  bool replay_ok = replay_size == 0;
  if (replay_size != 0 && admitter != nullptr) {
    const auto result = admitter(context,
        std::span<const InsertionInput>(replay.data(), replay_size));
    replay_ok = result.status == AdmissionStatus::Accepted &&
                result.count == replay_size;
  }
  {
    std::lock_guard lock(mutex_);
    counters_.replay_in_flight -= replay_size;
    if (replay_ok)
      counters_.replayed += replay_size;
    else
      counters_.replay_failures += replay_size;
    Refresh();
  }
}

void Prebind::Close() noexcept {
  std::lock_guard lock(mutex_);
  if (closed_) return;
  closed_ = true;
  counters_.shutdown_discards += size_;
  queue_ = {};
  size_ = 0;
  Refresh();
}

PrebindCounters Prebind::SnapshotCounters() const noexcept {
  std::lock_guard lock(mutex_);
  return counters_;
}

bool Prebind::Closed() const noexcept {
  std::lock_guard lock(mutex_);
  return closed_;
}

}  // namespace thps8::viewport_registry_membership_v59
