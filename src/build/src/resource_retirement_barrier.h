#pragma once

#include <atomic>
#include <cstdint>

namespace thps::retirement_trace {

class OwnerRetirementState {
 public:
  void Close() noexcept {
    auto state = state_.load();
    while (!state_.compare_exchange_weak(state, (state + 2) | 1)) {}
  }
  std::uint64_t BeforeLoadCompletion() const noexcept { return state_.load(); }
  void LoadCompleted(std::uint64_t before) noexcept {
    state_.compare_exchange_strong(before, (before + 2) & ~std::uint64_t{1});
  }
  bool Closed() const noexcept { return state_.load() & 1; }
  void LastCpuUse(std::uint64_t swap) noexcept {
    last_swap_.store(swap);
    used_.store(true);
  }
  bool GpuRetired(std::uint64_t swap) const noexcept {
    return !used_.load() || swap - last_swap_.load() >= 4;
  }
 private:
  std::atomic<std::uint64_t> state_{0}, last_swap_{0};
  std::atomic<bool> used_{false};
};

// Experimental owner-specific CPU-job condition, supplemental to retail GPU
// readiness. One Main producer and one render worker own the original seams.
// Transfers publish the destination before clearing the source; Main reads
// them in the same direction and cannot concurrently publish its own work.
// This does not certify GPU completion or replace the original four-swap gate.
class CpuRetirementBarrier {
 public:
  using Ticket = std::uint64_t;
  struct Discard { Ticket queued, active; };

  void Build() noexcept {
    if (!building_.load()) building_.store((++issued_ << 1) | 1);
  }
  void Publish(bool nonempty, bool uses_owner = true) noexcept {
    auto ticket = building_.load();
    if (nonempty && !ticket) valid_.store(false);
    if (!uses_owner) ticket &= ~Ticket{1};
    queued_.store(nonempty ? ticket : 0);
    building_.store(0);
  }
  Ticket TakeBegin(bool nonempty) noexcept {
    const auto ticket = nonempty ? queued_.load() : 0;
    if ((nonempty && !ticket) || phase_.load()) valid_.store(false);
    active_.store(ticket);  // Replacement retires an unconsumed adopted list.
    return ticket;
  }
  void TakeCommit(Ticket ticket) noexcept {
    queued_.compare_exchange_strong(ticket, 0);
  }
  Ticket PhaseBegin() noexcept {
    if (phase_.exchange(true)) valid_.store(false);
    return active_.load();
  }
  void PhaseEnd(Ticket ticket) noexcept {
    active_.compare_exchange_strong(ticket, 0);
    phase_.store(false);
  }
  Discard DiscardBegin() const noexcept {
    return {queued_.load(), active_.load()};
  }
  void DiscardEnd(Discard tickets) noexcept {
    queued_.compare_exchange_strong(tickets.queued, 0);
    active_.compare_exchange_strong(tickets.active, 0);
  }
  bool Quiescent() const noexcept {
    return valid_.load() && !building_.load() && !(queued_.load() & 1) &&
           !(active_.load() & 1);
  }

 private:
  Ticket issued_ = 0;  // Main only.
  std::atomic<Ticket> building_{0}, queued_{0}, active_{0};
  std::atomic<bool> phase_{false}, valid_{true};
};
}  // namespace thps::retirement_trace
