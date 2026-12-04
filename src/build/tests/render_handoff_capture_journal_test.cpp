#include "render_handoff_capture_journal.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <latch>
#include <limits>
#include <thread>
#include <type_traits>
#include <utility>

namespace {
using namespace thps8::render_handoff::capture;
struct Record { std::uint32_t producer = 0, value = 0; };
void Check(bool condition, const char* message) noexcept {
  if (!condition) {
    std::cerr << "render_handoff_capture_journal: " << message << '\n';
    std::exit(1);
  }
}
template<std::size_t Capacity>
void Put(Journal<Record, Capacity>& journal, std::uint32_t value) {
  auto reservation = journal.Reserve();
  Check(bool(reservation), "reserve complete record");
  Check(journal.Publish(std::move(reservation), Record{0, value}), "publish complete record");
  Check(!reservation && !reservation.ticket(), "published capability is consumed");
}

void EmptyAndBoundedBatch() {
  Journal<Record, 4> journal;
  std::array<std::uint32_t, 4> values{};
  std::size_t count = 0;
  auto reduce = [&](std::uint64_t ticket, const Record& record) noexcept {
    Check(ticket == count + 1, "tickets reduce strictly in reservation order");
    values[count++] = record.value;
  };
  auto result = journal.TryDrain(4, reduce);
  Check(result.stop == DrainStop::Empty && !result.consumed, "zero initialized journal empty");
  Put(journal, 10); Put(journal, 20); Put(journal, 30);
  result = journal.TryDrain(0, reduce);
  Check(result.stop == DrainStop::Batch && !result.consumed && !count, "zero budget does no work");
  result = journal.TryDrain(2, reduce);
  Check(result.stop == DrainStop::Batch && result.consumed == 2 && count == 2, "hard batch limit");
  result = journal.TryDrain(4, reduce);
  Check(result.stop == DrainStop::Empty && result.consumed == 1 && count == 3, "next batch resumes prefix");
  Check(values[0] == 10 && values[1] == 20 && values[2] == 30, "immutable payload words");
  Check(journal.TryDrain(4, reduce).consumed == 0, "already consumed records never replay");
}

void OutOfOrderPublicationAndPersistentHole() {
  Journal<Record, 4> journal;
  auto first = journal.Reserve();
  auto second = journal.Reserve();
  auto third = journal.Reserve();
  Check(first.ticket() == 1 && second.ticket() == 2 && third.ticket() == 3, "unique reservation tickets");
  Check(journal.Publish(std::move(third), Record{0, 30}), "later producer publishes first");
  Check(journal.Publish(std::move(second), Record{0, 20}), "middle producer publishes second");
  std::size_t count = 0;
  auto reduce = [&](std::uint64_t ticket, const Record& record) noexcept {
    Check(ticket == count + 1 && record.value == 10 * ticket, "hole filled without reorder");
    ++count;
  };
  for (unsigned attempt = 0; attempt < 3; ++attempt) {
    const auto result = journal.TryDrain(4, reduce);
    Check(result.stop == DrainStop::Gap && !result.consumed && !count, "never skip or wait for missing producer");
    Check(journal.FirstFailure() == Failure::None, "temporarily missing producer is not loss");
  }
  Check(journal.Publish(std::move(first), Record{0, 10}), "earliest producer eventually ready");
  const auto result = journal.TryDrain(4, reduce);
  Check(result.stop == DrainStop::Empty && result.consumed == 3, "contiguous ready prefix drains in order");
}

void AbandonAndUnwindAreSticky() {
  Journal<Record, 4> journal;
  {
    auto missing = journal.Reserve();
    Put(journal, 22);
    Check(missing.ticket() == 1, "abandoned earliest reservation exists");
  }
  Check(journal.FirstFailure() == Failure::AbandonedReservation, "destructor poisons unresolved hole");
  journal.Fail(Failure::External);
  Check(journal.FirstFailure() == Failure::AbandonedReservation, "first failure immutable");
  Check(!journal.Reserve(), "fatal prevents new reservation");
  auto result = journal.TryDrain(4, [](std::uint64_t, const Record&) noexcept { Check(false, "no post-loss callback"); });
  Check(result.stop == DrainStop::Fatal && !result.consumed, "abandoned ticket never skipped");
  Journal<Record, 2> unwinding;
  try { auto reservation = unwinding.Reserve(); throw 7; }
  catch (int) {}
  Check(unwinding.FirstFailure() == Failure::AbandonedReservation, "producer exception unwinds capability into sticky loss");
}

void CapacityDoesNotWrapOrRecycle() {
  Journal<Record, 2> journal;
  Put(journal, 11); Put(journal, 22);
  Check(journal.TryDrain(3, [](std::uint64_t, const Record&) noexcept {}).consumed == 2, "full journal can drain");
  Check(!journal.Reserve() && journal.FirstFailure() == Failure::Capacity, "append-only capacity never recycles consumed slots");
  Check(!journal.Reserve(), "capacity remains permanently closed");
  journal.Fail(Failure::TicketWrap);
  Check(journal.FirstFailure() == Failure::Capacity, "late failures cannot overwrite capacity winner");
}

void InclusiveTicketWrapBoundary() {
  constexpr auto max = std::numeric_limits<std::uint64_t>::max();
  Journal<Record, 3> fits(max - 2);
  for (unsigned i = 0; i < 3; ++i) {
    auto r = fits.Reserve();
    Check(r.ticket() == max - 2 + i, "inclusive max ticket representable");
    Check(fits.Publish(std::move(r), Record{0, i}), "last representable ticket publishes");
  }
  std::uint32_t count = 0;
  Check(fits.TryDrain(4, [&](std::uint64_t ticket, const Record& r) noexcept {
    Check(ticket == max - 2 + count && r.value == count, "near-wrap reducer never wraps"); ++count;
  }).consumed == 3, "max ticket drains exactly once");
  Check(!fits.Reserve() && fits.FirstFailure() == Failure::Capacity, "capacity closes before sequence reuse");
  Journal<Record, 3> overflow(max - 1);
  Check(overflow.FirstFailure() == Failure::TicketWrap && !overflow.Reserve(), "overflowing ticket range rejected before capture");
  Journal<Record, 1> zero(0);
  Check(zero.FirstFailure() == Failure::TicketWrap, "zero identity rejected");
}

void AffineCapabilitiesAndWrongJournal() {
  using J = Journal<Record, 4>;
  static_assert(!std::is_copy_constructible_v<J> && !std::is_move_constructible_v<J>);
  static_assert(!std::is_copy_constructible_v<J::Reservation>);
  static_assert(std::is_nothrow_move_constructible_v<J::Reservation>);
  J original, wrong;
  {
    auto r = original.Reserve();
    J::Reservation moved(std::move(r));
    Check(!r && moved.ticket() == 1, "move transfers single reservation capability");
    Check(!wrong.Publish(std::move(moved), Record{}), "cross-journal publish rejected");
    Check(bool(moved) && original.FirstFailure() == Failure::None, "true owner capability not silently discarded");
  }
  Check(wrong.FirstFailure() == Failure::InvalidReservation, "wrong journal permanently censored");
  Check(original.FirstFailure() == Failure::AbandonedReservation, "true owner hole abandoned on destruction");
  J duplicate;
  auto r = duplicate.Reserve();
  Check(duplicate.Publish(std::move(r), Record{0, 17}), "first capability publication accepted");
  Check(!duplicate.Publish(std::move(r), Record{0, 99}), "consumed capability cannot overwrite immutable payload");
  Check(duplicate.FirstFailure() == Failure::InvalidReservation, "duplicate capability use is sticky invalidity");
}

void RecursiveReducerContentionIsDeferral() {
  Journal<Record, 4> journal;
  Put(journal, 5); Put(journal, 6);
  const auto result = journal.TryDrain(4, [&](std::uint64_t, const Record&) noexcept {
    const auto nested = journal.TryDrain(4, [](std::uint64_t, const Record&) noexcept { Check(false, "nested reducer never enters"); });
    Check(nested.stop == DrainStop::Busy && !nested.consumed, "nested reducer one-try defers");
    Check(journal.FirstFailure() == Failure::None, "reducer contention never poisons capture");
  });
  Check(result.consumed == 2 && result.stop == DrainStop::Empty, "outer reducer finishes normally");
}

void CompetingReducerContentionIsDeferral() {
  Journal<Record, 4> journal;
  Put(journal, 42);
  std::latch entered(1), resume(1);
  DrainResult owner;
  std::thread first([&] {
    owner = journal.TryDrain(4, [&](std::uint64_t, const Record&) noexcept {
      entered.count_down(); resume.wait(); // Test-controlled stall, never journal waiting.
    });
  });
  entered.wait();
  const auto rival = journal.TryDrain(4, [](std::uint64_t, const Record&) noexcept { Check(false, "rival reducer cannot execute"); });
  Check(rival.stop == DrainStop::Busy && !rival.consumed, "competing reducer returns immediately");
  Check(journal.FirstFailure() == Failure::None, "competing reducer leaves raw capture intact");
  resume.count_down(); first.join();
  Check(owner.consumed == 1 && owner.stop == DrainStop::Empty, "original reducer owns exactly one callback");
}

void FailureDuringCallbackRetainsConsumedPrefix() {
  Journal<Record, 4> journal;
  Put(journal, 1); Put(journal, 2);
  unsigned callbacks = 0;
  const auto result = journal.TryDrain(4, [&](std::uint64_t, const Record&) noexcept {
    ++callbacks; journal.Fail();
  });
  Check(result.stop == DrainStop::Fatal && result.consumed == 1 && callbacks == 1,
        "concurrent/reducer failure stops future callbacks without claiming rollback");
  Check(journal.TryDrain(4, [](std::uint64_t, const Record&) noexcept { Check(false, "permanent fatal"); }).stop == DrainStop::Fatal,
        "later drain cannot resume fatal prefix");
}

void ConcurrentProducersReserveUniqueOrderedTickets() {
  constexpr unsigned producers = 4, per_producer = 128, total = producers * per_producer;
  Journal<Record, total> journal;
  std::array<std::thread, producers> workers;
  std::latch start(producers);
  for (unsigned producer = 0; producer < producers; ++producer) {
    workers[producer] = std::thread([&, producer] {
      start.count_down(); start.wait();
      for (unsigned value = 0; value < per_producer; ++value) {
        auto r = journal.Reserve();
        Check(bool(r), "concurrent reservation cannot fabricate contention loss");
        Check(journal.Publish(std::move(r), Record{producer, value}), "concurrent fixed POD publication");
      }
    });
  }
  for (auto& worker : workers) worker.join();
  std::array<unsigned, producers> next{};
  unsigned count = 0;
  auto reduce = [&](std::uint64_t ticket, const Record& r) noexcept {
    Check(ticket == count + 1 && r.producer < producers, "globally unique ordered tickets");
    Check(r.value == next[r.producer]++, "each producer program order preserved"); ++count;
  };
  while (count < total) {
    const auto result = journal.TryDrain(17, reduce);
    Check(result.consumed && (result.stop == DrainStop::Batch || result.stop == DrainStop::Empty), "bounded chunks progress");
  }
  Check(journal.FirstFailure() == Failure::None && count == total, "all concurrent records survive");
  for (auto n : next) Check(n == per_producer, "each source accounted once");
}

void ConcurrentPublicationAndReductionWithHeldHole() {
  constexpr unsigned producers = 4, per_producer = 128, total = producers * per_producer;
  Journal<Record, total> journal;
  std::array<std::thread, producers> workers;
  std::latch first_reserved(1), start(1), later_ready(producers - 1), release_hole(1), allow_exit(1);
  std::atomic<unsigned> alive{producers};
  for (unsigned producer = 0; producer < producers; ++producer) {
    workers[producer] = std::thread([&, producer] {
      if (!producer) {
        auto first = journal.Reserve();
        Check(first.ticket() == 1, "controlled missing producer owns earliest ticket");
        first_reserved.count_down();
        release_hole.wait(); // Capability stays on this producer, never shared.
        Check(journal.Publish(std::move(first), Record{0, 0}), "held producer release-publishes first payload");
      } else {
        start.wait();
      }
      for (unsigned value = producer ? 0 : 1; value < per_producer; ++value) {
        auto r = journal.Reserve();
        Check(bool(r), "live concurrent producer reservation");
        Check(journal.Publish(std::move(r), Record{producer, value}), "live concurrent producer publication");
        if (producer && !value) later_ready.count_down();
      }
      allow_exit.wait(); // All producer threads stay alive through reduction.
      alive.fetch_sub(1, std::memory_order_relaxed);
    });
  }
  first_reserved.wait(); start.count_down(); later_ready.wait();
  unsigned count = 0;
  std::array<unsigned, producers> next{};
  auto reduce = [&](std::uint64_t ticket, const Record& r) noexcept {
    Check(alive.load(std::memory_order_relaxed) == producers, "payload reduced before producer joins");
    Check(ticket == count + 1 && r.producer < producers, "live reduction keeps global ticket order");
    Check(r.value == next[r.producer]++, "acquired payload preserves producer words and order"); ++count;
  };
  auto result = journal.TryDrain(17, reduce);
  Check(result.stop == DrainStop::Gap && !result.consumed && !count, "ready successors never pass held producer");
  release_hole.count_down();
  // Bounded test polling, not an implementation wait loop. Root also runs the
  // native test under an external timeout. Only slot Ready publishes payload;
  // there is no producer completion/join handshake before reading these words.
  for (unsigned attempt = 0; attempt < 100000 && count < total; ++attempt) {
    result = journal.TryDrain(17, reduce);
    Check(result.stop != DrainStop::Fatal && result.stop != DrainStop::Busy, "live producer activity is not drain contention/loss");
    if (!result.consumed) std::this_thread::yield();
  }
  Check(count == total && journal.FirstFailure() == Failure::None, "all live publications acquired in bounded test window");
  allow_exit.count_down();
  for (auto& worker : workers) worker.join();
  Check(alive.load(std::memory_order_relaxed) == 0, "all test producers joined");
}
} // namespace

int main() {
  EmptyAndBoundedBatch();
  OutOfOrderPublicationAndPersistentHole();
  AbandonAndUnwindAreSticky();
  CapacityDoesNotWrapOrRecycle();
  InclusiveTicketWrapBoundary();
  AffineCapabilitiesAndWrongJournal();
  RecursiveReducerContentionIsDeferral();
  CompetingReducerContentionIsDeferral();
  FailureDuringCallbackRetainsConsumedPrefix();
  ConcurrentProducersReserveUniqueOrderedTickets();
  ConcurrentPublicationAndReductionWithHeldHole();
  std::cout << "render_handoff_capture_journal: 11 groups PASS\n";
}
