#include "manager_slot_transfer_v56.h"

#include <array>
#include <cassert>
#include <limits>

namespace thps8::manager_slot_transfer_v56 {
namespace {
bool ReadWord(const CaptureOps &ops, std::uint32_t address,
              std::uint32_t &value) {
  if (ops.read == nullptr)
    return false;
  std::array<std::uint8_t, sizeof(std::uint32_t)> bytes{};
  try {
    if (!ops.read(ops.read_context, address, bytes.data(), bytes.size()))
      return false;
  } catch (...) {
    return false;
  }
  value = (static_cast<std::uint32_t>(bytes[0]) << 24) |
          (static_cast<std::uint32_t>(bytes[1]) << 16) |
          (static_cast<std::uint32_t>(bytes[2]) << 8) |
          static_cast<std::uint32_t>(bytes[3]);
  return true;
}
bool AddOffset(std::uint32_t base, std::uint32_t offset, std::uint32_t &out) {
  if (base > std::numeric_limits<std::uint32_t>::max() - offset)
    return false;
  out = base + offset;
  return true;
}
} // namespace

CheckedPair ReadCoherentPair(const CaptureOps &ops, std::uint32_t manager) {
  std::uint32_t current_address = 0, previous_address = 0;
  CheckedPair first{}, second{};
  if (!AddOffset(manager, kCurrentOffset, current_address) ||
      !AddOffset(manager, kPreviousOffset, previous_address) ||
      !ReadWord(ops, current_address, first.current) ||
      !ReadWord(ops, previous_address, first.previous) ||
      !ReadWord(ops, current_address, second.current) ||
      !ReadWord(ops, previous_address, second.previous))
    return {};
  if (first.current != second.current || first.previous != second.previous)
    return {.current = second.current,
            .previous = second.previous,
            .state = ReadState::Torn};
  first.state = ReadState::Stable;
  return first;
}

void CaptureAroundOriginal(const CaptureOps &ops, void *guest_context,
                           std::uint8_t *base, std::uint32_t manager,
                           std::uint32_t proposed, CallerClass caller,
                           ProducerToken producer, CaptureCounters &counters) {
  // The linked wrapper establishes this invariant before entering capture.
  // There is intentionally no diagnostic fallback that could skip retail.
  assert(ops.original != nullptr);
  ++counters.calls;
  caller == CallerClass::Unknown ? ++counters.unknown_callers
                                 : ++counters.known_callers;
  const ManagerClass manager_class =
      manager == 0          ? ManagerClass::Null
      : (manager & 3u) != 0 ? ManagerClass::Misaligned
      : manager > std::numeric_limits<std::uint32_t>::max() - kPreviousOffset
          ? ManagerClass::Overflow
          : ManagerClass::Usable;
  const CheckedPair pre = manager_class == ManagerClass::Usable
                              ? ReadCoherentPair(ops, manager)
                              : CheckedPair{};
  if (pre.state == ReadState::Stable)
    ++counters.pre_coherent;
  else if (pre.state == ReadState::Torn)
    ++counters.pre_torn;
  else
    ++counters.pre_unavailable;
  ++counters.original_attempts;
  struct Inflight final {
    std::uint64_t &value;
    explicit Inflight(std::uint64_t &counter) : value(counter) { ++value; }
    ~Inflight() { --value; }
  };
  {
    Inflight inflight(counters.original_inflight);
    try {
      ops.original(ops.original_context, guest_context, base);
    } catch (...) {
      ++counters.original_faults;
      throw;
    }
  }
  ++counters.original_returns;
  const CheckedPair post = manager_class == ManagerClass::Usable
                               ? ReadCoherentPair(ops, manager)
                               : CheckedPair{};
  if (post.state == ReadState::Stable)
    ++counters.post_coherent;
  else if (post.state == ReadState::Torn)
    ++counters.post_torn;
  else
    ++counters.post_unavailable;
  Observation observation{
      .caller = caller,
      .manager = manager_class,
      .post_current_to_proposed =
          Relate(post.state == ReadState::Stable, post.current, proposed),
      .pre_state = pre.state,
      .post_state = post.state,
      .poisoned = caller == CallerClass::Unknown,
  };
  try {
    if (ops.observe != nullptr &&
        ops.observe(ops.observation_context, observation, producer)) {
      ++counters.records_published;
      return;
    }
    ++counters.records_rejected;
  } catch (...) {
    ++counters.sink_faults;
    ++counters.records_rejected;
  }
}

Admission Ingress::Submit(Observation observation,
                          ProducerToken producer) noexcept {
  std::lock_guard lock(mutex_);
  ++counters_.submitted;
  if (closed_) {
    ++counters_.rejected_closed;
    counters_.admission_integrity =
        counters_.submitted ==
        counters_.accepted + counters_.full + counters_.rejected_closed;
    counters_.retention_integrity =
        counters_.accepted == counters_.drained + size_;
    return {AdmissionStatus::Closed, 0};
  }
  if (size_ == queue_.size()) {
    ++counters_.full;
    counters_.admission_integrity =
        counters_.submitted ==
        counters_.accepted + counters_.full + counters_.rejected_closed;
    counters_.retention_integrity =
        counters_.accepted == counters_.drained + size_;
    return {AdmissionStatus::Full, 0};
  }
  const auto sequence = next_sequence_++;
  queue_[(head_ + size_) % queue_.size()] = {observation, producer, sequence};
  ++size_;
  ++counters_.accepted;
  counters_.pending = size_;
  counters_.admission_integrity =
      counters_.submitted ==
      counters_.accepted + counters_.full + counters_.rejected_closed;
  counters_.retention_integrity =
      counters_.accepted == counters_.drained + size_;
  return {AdmissionStatus::Accepted, sequence};
}
std::size_t Ingress::Drain(ProducerToken owner,
                           std::span<Evidence> output) noexcept {
  std::lock_guard lock(mutex_);
  if (owner != owner_) {
    ++counters_.wrong_owner_drains;
    counters_.admission_integrity =
        counters_.submitted ==
        counters_.accepted + counters_.full + counters_.rejected_closed;
    counters_.retention_integrity =
        counters_.accepted == counters_.drained + size_;
    return 0;
  }
  const auto count = output.size() < size_ ? output.size() : size_;
  for (std::size_t i = 0; i < count; ++i) {
    const Entry &entry = queue_[head_];
    const bool producer_match = entry.producer == owner_;
    const bool usable =
        producer_match && !entry.observation.poisoned &&
        entry.observation.manager == ManagerClass::Usable &&
        entry.observation.post_state == ReadState::Stable &&
        entry.observation.post_current_to_proposed == Relation::Equal;
    output[i] = {entry.observation, entry.sequence, producer_match, usable};
    if (!producer_match)
      ++counters_.producer_mismatches;
    if (entry.observation.poisoned)
      ++counters_.poisoned;
    if (!usable)
      ++counters_.unusable;
    head_ = (head_ + 1) % queue_.size();
  }
  size_ -= count;
  counters_.drained += count;
  counters_.pending = size_;
  counters_.admission_integrity =
      counters_.submitted ==
      counters_.accepted + counters_.full + counters_.rejected_closed;
  counters_.retention_integrity =
      counters_.accepted == counters_.drained + size_;
  return count;
}
void Ingress::Close() noexcept {
  std::lock_guard lock(mutex_);
  closed_ = true;
  counters_.closed = true;
  counters_.admission_integrity =
      counters_.submitted ==
      counters_.accepted + counters_.full + counters_.rejected_closed;
  counters_.retention_integrity =
      counters_.accepted == counters_.drained + size_;
}
bool Ingress::Closed() const noexcept {
  std::lock_guard lock(mutex_);
  return closed_;
}
IngressCounters Ingress::SnapshotCounters() const noexcept {
  std::lock_guard lock(mutex_);
  return counters_;
}

PrebindStatus PrebindFifo::Buffer(Observation observation,
                                  ProducerToken producer) noexcept {
  std::lock_guard lock(mutex_);
  ++counters_.observed;
  if (closed_) {
    ++counters_.rejected_closed;
    counters_.admission_integrity =
        counters_.observed ==
        counters_.retained + counters_.full + counters_.rejected_closed;
    counters_.retention_integrity =
        counters_.retained == counters_.replayed + counters_.replay_failures +
                                  counters_.shutdown_discards + size_;
    return PrebindStatus::Closed;
  }
  if (size_ == queue_.size()) {
    ++counters_.full;
    counters_.admission_integrity =
        counters_.observed ==
        counters_.retained + counters_.full + counters_.rejected_closed;
    counters_.retention_integrity =
        counters_.retained == counters_.replayed + counters_.replay_failures +
                                  counters_.shutdown_discards + size_;
    return PrebindStatus::Full;
  }
  queue_[size_++] = {observation, producer};
  ++counters_.retained;
  counters_.pending = size_;
  counters_.admission_integrity =
      counters_.observed ==
      counters_.retained + counters_.full + counters_.rejected_closed;
  counters_.retention_integrity =
      counters_.retained == counters_.replayed + counters_.replay_failures +
                                counters_.shutdown_discards + size_;
  return PrebindStatus::Buffered;
}
void PrebindFifo::BindAndReplay(Ingress &ingress) noexcept {
  std::lock_guard lock(mutex_);
  if (closed_)
    return;
  for (std::size_t i = 0; i < size_; ++i)
    ingress.Submit(queue_[i].observation, queue_[i].producer).status ==
            AdmissionStatus::Accepted
        ? ++counters_.replayed
        : ++counters_.replay_failures;
  size_ = 0;
  closed_ = true;
  counters_.bound = true;
  counters_.closed = true;
  counters_.pending = 0;
  counters_.admission_integrity =
      counters_.observed ==
      counters_.retained + counters_.full + counters_.rejected_closed;
  counters_.retention_integrity =
      counters_.retained == counters_.replayed + counters_.replay_failures +
                                counters_.shutdown_discards;
}
void PrebindFifo::Close() noexcept {
  std::lock_guard lock(mutex_);
  if (closed_)
    return;
  closed_ = true;
  counters_.closed = true;
  counters_.shutdown_discards += size_;
  size_ = 0;
  counters_.pending = 0;
  counters_.admission_integrity =
      counters_.observed ==
      counters_.retained + counters_.full + counters_.rejected_closed;
  counters_.retention_integrity =
      counters_.retained == counters_.replayed + counters_.replay_failures +
                                counters_.shutdown_discards;
}
bool PrebindFifo::Bound() const noexcept {
  std::lock_guard lock(mutex_);
  return counters_.bound;
}
bool PrebindFifo::Closed() const noexcept {
  std::lock_guard lock(mutex_);
  return closed_;
}
PrebindCounters PrebindFifo::SnapshotCounters() const noexcept {
  std::lock_guard lock(mutex_);
  return counters_;
}
} // namespace thps8::manager_slot_transfer_v56
