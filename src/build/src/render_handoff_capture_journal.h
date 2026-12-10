#pragma once

// Bounded transport foundation only, not an integrated render census or a
// scheduling/resource/GPU-completion certificate. No allocation or guest reads.
// Record is caller-authored POD: it MUST contain copied values, not guest
// pointers, translated spans, borrowed strings, or reducer-dependent tokens.
// Trivial-copy traits cannot enforce that semantic restriction.
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>
#include <utility>

namespace thps8::render_handoff::capture {

enum class Failure : std::uint32_t {
  None = 0, Capacity = 1, TicketWrap = 2, AbandonedReservation = 3,
  InvalidReservation = 4, DuplicatePublication = 5, External = 6,
};
enum class DrainStop : std::uint8_t { Busy, Gap, Empty, Batch, Fatal };
struct DrainResult {
  DrainStop stop = DrainStop::Empty;
  std::size_t consumed = 0;
};

template<class Record, std::size_t Capacity>
class Journal {
  static_assert(Capacity > 0 && Capacity < std::numeric_limits<std::size_t>::max());
  static_assert(Capacity <= std::numeric_limits<std::uint64_t>::max());
  static_assert(std::is_trivially_copyable_v<Record>);
  static_assert(std::is_nothrow_default_constructible_v<Record>);
  static_assert(std::is_nothrow_copy_assignable_v<Record>);
  static_assert(std::atomic<std::size_t>::is_always_lock_free);
  static_assert(std::atomic<std::uint32_t>::is_always_lock_free);
  enum class SlotState : std::uint32_t { Empty, Reserved, Writing, Ready, Abandoned };
  struct Slot {
    std::atomic<std::uint32_t> state{static_cast<std::uint32_t>(SlotState::Empty)};
    Record record{};
  };

 public:
  // An affine host capability, never a guest pointer. The Journal must outlive
  // every reservation and every in-flight producer/reducer call. No reset or
  // relocation is supported. Destruction/unwind of an unfilled reservation is
  // permanent loss, not permission to skip its ticket.
  // Each Reservation is SINGLE-OWNER: concurrent access to the same capability
  // is forbidden, including Publish/move/destruction/ticket(). Cross-thread
  // transfer requires caller synchronization. The slot CAS does not make the
  // capability's plain owner_/index_ fields safe for concurrent use.
  class Reservation {
    friend class Journal;
   public:
    Reservation() noexcept = default;
    Reservation(const Reservation&) = delete;
    Reservation& operator=(const Reservation&) = delete;
    Reservation(Reservation&& other) noexcept
        : owner_(std::exchange(other.owner_, nullptr)), index_(other.index_) {}
    Reservation& operator=(Reservation&&) = delete;
    ~Reservation() { if (owner_) owner_->Abandon(index_); }
    explicit operator bool() const noexcept { return owner_ != nullptr; }
    std::uint64_t ticket() const noexcept {
      return owner_ ? owner_->first_ticket_ + index_ : 0;
    }
   private:
    Reservation(Journal* owner, std::size_t index) noexcept : owner_(owner), index_(index) {}
    Journal* owner_ = nullptr;
    std::size_t index_ = 0;
  };

  // Non-default bases support isolated wrap-boundary tests. The full inclusive
  // range is checked without computing an overflowing end-exclusive ticket.
  explicit Journal(std::uint64_t first_ticket = 1) noexcept : first_ticket_(first_ticket) {
    if (!first_ticket || first_ticket > std::numeric_limits<std::uint64_t>::max() - (Capacity - 1))
      Fail(Failure::TicketWrap);
  }
  Journal(const Journal&) = delete;
  Journal& operator=(const Journal&) = delete;
  Journal(Journal&&) = delete;
  Journal& operator=(Journal&&) = delete;

  Failure FirstFailure() const noexcept {
    return static_cast<Failure>(failure_.load(std::memory_order_acquire));
  }
  void Fail(Failure reason = Failure::External) noexcept {
    if (reason == Failure::None) reason = Failure::External;
    std::uint32_t empty = 0;
    (void)failure_.compare_exchange_strong(empty, static_cast<std::uint32_t>(reason),
        std::memory_order_release, std::memory_order_relaxed);
  }

  Reservation Reserve() noexcept {
    auto candidate = next_.load(std::memory_order_relaxed);
    // Saturating, progress-only strong CAS. Every failed CAS learns a strictly
    // larger counter because no operation resets/decrements it. There can be
    // at most Capacity failures before full; no retry cap fabricates contention
    // loss. This is a capacity-dependent bound, NOT fixed-small-step, wait-free,
    // or real-time suitability. Production capacity/hook cost needs measuring.
    for (std::size_t attempt = 0; attempt < Capacity; ++attempt) {
      if (FirstFailure() != Failure::None) return {};
      if (candidate >= Capacity) { Fail(Failure::Capacity); return {}; }
      if (next_.compare_exchange_strong(candidate, candidate + 1,
              std::memory_order_relaxed, std::memory_order_relaxed)) {
        slots_[candidate].state.store(static_cast<std::uint32_t>(SlotState::Reserved),
                                      std::memory_order_relaxed);
        return Reservation(this, candidate);
      }
    }
    // Reaching this line implies Capacity successful competing reservations.
    Fail(Failure::Capacity);
    return {};
  }

  bool Publish(Reservation&& reservation, const Record& record) noexcept {
    if (reservation.owner_ != this || reservation.index_ >= Capacity) {
      Fail(Failure::InvalidReservation);
      // A different journal's capability remains owned by that journal: its
      // destructor still abandons the original hole instead of hiding it.
      return false;
    }
    auto& slot = slots_[reservation.index_];
    std::uint32_t expected = static_cast<std::uint32_t>(SlotState::Reserved);
    if (!slot.state.compare_exchange_strong(expected, static_cast<std::uint32_t>(SlotState::Writing),
            std::memory_order_acquire, std::memory_order_relaxed)) {
      Fail(Failure::DuplicatePublication);
      reservation.owner_ = nullptr;
      return false;
    }
    // Copy cannot throw. Even if another producer reports permanent failure,
    // finish publishing this immutable raw payload; the reducer remains fatal.
    slot.record = record;
    slot.state.store(static_cast<std::uint32_t>(SlotState::Ready), std::memory_order_release);
    reservation.owner_ = nullptr;
    return true;
  }

  // Invoke outside guest locks only. Callback is a serialized reducer, must be
  // noexcept and may not retain guest data through Record. Busy/gap are ordinary
  // deferral, not loss. A result is only a consumed prefix, never a full flush.
  template<class Reducer>
  DrainResult TryDrain(std::size_t max_batch, Reducer&& reduce) noexcept {
    static_assert(std::is_nothrow_invocable_v<Reducer&, std::uint64_t, const Record&>);
    if (reducer_.test_and_set(std::memory_order_acquire)) return {DrainStop::Busy, 0};
    struct Release {
      std::atomic_flag& flag;
      ~Release() { flag.clear(std::memory_order_release); }
    } release{reducer_};
    std::size_t consumed = 0;
    while (consumed < max_batch) {
      if (FirstFailure() != Failure::None) return {DrainStop::Fatal, consumed};
      if (cursor_ == next_.load(std::memory_order_relaxed)) return {DrainStop::Empty, consumed};
      auto& slot = slots_[cursor_];
      if (slot.state.load(std::memory_order_acquire) != static_cast<std::uint32_t>(SlotState::Ready))
        return {DrainStop::Gap, consumed};
      if (FirstFailure() != Failure::None) return {DrainStop::Fatal, consumed};
      reduce(first_ticket_ + cursor_, static_cast<const Record&>(slot.record));
      ++cursor_;
      ++consumed;
    }
    return {FirstFailure() == Failure::None ? DrainStop::Batch : DrainStop::Fatal, consumed};
  }

 private:
  void Abandon(std::size_t index) noexcept {
    auto& slot = slots_[index];
    std::uint32_t expected = static_cast<std::uint32_t>(SlotState::Reserved);
    (void)slot.state.compare_exchange_strong(expected, static_cast<std::uint32_t>(SlotState::Abandoned),
        std::memory_order_release, std::memory_order_relaxed);
    Fail(Failure::AbandonedReservation);
  }
  const std::uint64_t first_ticket_;
  std::array<Slot, Capacity> slots_{};
  std::atomic<std::size_t> next_{0};
  std::atomic<std::uint32_t> failure_{0};
  std::atomic_flag reducer_ = ATOMIC_FLAG_INIT;
  std::size_t cursor_ = 0; // Only accessed by the successful reducer claimant.
};

} // namespace thps8::render_handoff::capture
