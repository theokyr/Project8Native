#include "render_job_range_census.h"
#include "render_handoff_capture_journal.h"
#include <cstdlib>
#include <iostream>
#include <memory>

namespace {
using namespace thps8::render_job_range;
void Check(bool value, const char* reason) {
  if (!value) { std::cerr << "render_job_range_census: " << reason << '\n'; std::exit(1); }
}
Producer Build(std::uint32_t writer = 1, std::uint64_t invocation = 1) {
  return {{writer, invocation}, {10 + writer, invocation, invocation, 0x90000000},
          0x8232A594, 0x70001000, 0x827EB030, true};
}
Allocator Family() {
  Allocator a; a.address = 0x91000000; a.slot_count = 2; a.current_slot = 0;
  a.binding = 7; a.bound = true; return a;
}
Reservation ReserveWords(const Allocator& a, std::uint32_t cursor = 0x92000000) {
  auto aligned = (std::uint64_t(cursor) + 15) & ~std::uint64_t(15);
  if (!(aligned & 31)) aligned += 16;
  return {a.address, std::uint32_t(aligned), 320, cursor, std::uint32_t(aligned + 320),
          a.current_slot * 4, std::uint32_t(aligned + 320 - cursor)};
}
Lease Held(const Allocator& a, unsigned slot = 0) {
  return {a.address, slot, a.slot_count, a.binding, a.generations[slot], a.bound};
}
ConsumerRef Reader(Lease held, std::uint64_t invocation = 1, std::uint64_t serial = 1000) {
  return {{3, invocation}, serial, 12, 11, {11, 2, 2, 0x90000000}, held,
          0x92000010, 0x8234EA1C, 0x70002000, 1, true, true, true, false};
}
struct Harness {
  // The production model uses fixed inline storage; tests keep that bounded
  // object off the small sanitizer thread stack. The model itself allocates none.
  std::unique_ptr<Model> model;
  Allocator family = Family();
  std::uint64_t ticket = 0;
  explicit Harness(Limits limits = {}) : model(std::make_unique<Model>(limits)) {}
  Result Send(Op op, Producer producer = Build(), std::uint32_t pointer = 0,
              Reservation reservation = {}, bool valid = true, bool normal = true) {
    Event e; e.op = op; e.ticket = ticket += 3; e.producer = producer;
    e.pointer = pointer; e.reservation = reservation; e.valid = valid; e.normal = normal;
    return model->Observe(e, family);
  }
  Result Read(std::uint32_t pointer, ConsumerRef consumer, bool valid = true) {
    Event e; e.op = Op::Read; e.ticket = ticket += 3; e.pointer = pointer;
    e.consumer = consumer; e.valid = valid; return model->Observe(e, family);
  }
  Result Complete(Producer p = Build(), std::uint32_t cursor = 0x92000000) {
    Send(Op::BuildEnter, p); Send(Op::AllocationBegin, p, family.address);
    const auto words = ReserveWords(family, cursor);
    Send(Op::Reserve, p, 0, words); Send(Op::AllocationReturn, p, words.returned);
    Send(Op::Publish, p, words.returned); return Send(Op::BuildFinish, p);
  }
};

void ExactAlignmentAndPointerReadReceipts() {
  for (const auto cursor : {0x92000000u, 0x92000010u, 0x92000001u, 0x92000011u}) {
    Harness h;
    const auto built = h.Complete(Build(), cursor);
    const auto& a = built.allocation;
    Check(!h.model->Failed() && a.range_matches && a.lease_matches && !a.invalidated &&
          a.reservation.returned % 32 == 16 && a.reservation.rounded == 320 &&
          a.reservation.total == a.reservation.newcursor - cursor,
          "actual FC340 alternation and padding are distinguished from requested312 and rounded320");
    Check(a.enter_ticket < a.begin_ticket && a.begin_ticket < a.reserve_ticket &&
          a.reserve_ticket < a.return_ticket && a.return_ticket < a.publish_ticket &&
          a.publish_ticket < a.finish_ticket,
          "all original allocation and publication lifecycle receipts retained in sparse ticket order");
    auto consumer = Reader(a.reserved_lease);
    consumer.list_origin.iteration = consumer.list_origin.ticket = 9;
    consumer.entry_invalidated = true; // A different family or snapshot may be invalid.
    const auto read = h.Read(a.published, consumer);
    Check(read.matched && read.candidate_known && read.candidate_count == 1 && read.address_candidates == 1 &&
          read.allocation.id == a.id && read.read_lease_matches && read.consumer_current &&
          read.event.consumer.entry_invalidated && read.allocation.producer.main != consumer.list_origin,
          "bounded pointer/range correlation preserves distinct origins and canonical invalidity, not whole consumer authority");
    Check(read.event.ticket > read.allocation.finish_ticket && read.counters.matches == 1,
          "read result is current pointer-load evidence, not future consumer completion");
  }
}
void MalformedReservationArithmeticNeverMatches() {
  for (unsigned field = 0; field < 7; ++field) {
    Harness h; const auto p = Build();
    h.Send(Op::BuildEnter, p); h.Send(Op::AllocationBegin, p, h.family.address);
    auto r = ReserveWords(h.family);
    if (field == 0) r.returned -= 16; // Ordinary align-up is wrong here.
    if (field == 1) r.rounded = 312;
    if (field == 2) ++r.total;
    if (field == 3) ++r.newcursor;
    if (field == 4) r.slot_bytes = 3;
    if (field == 5) r = ReserveWords(h.family, UINT32_MAX - 8);
    if (field == 6) r.allocator += 0x1000;
    const auto observed = h.Send(Op::Reserve, p, 0, r);
    Check(!observed.allocation.range_matches && observed.allocation.invalidated &&
          observed.allocation.reservation.returned == r.returned &&
          observed.allocation.reservation.oldcursor == r.oldcursor,
          "raw malformed or wrapped reservation remains intact but never becomes a linked range");
    h.Send(Op::AllocationReturn, p, r.returned); h.Send(Op::Publish, p, r.returned); h.Send(Op::BuildFinish, p);
    const auto read = h.Read(r.returned, Reader(Held(h.family)));
    Check(!read.matched && read.unknown, "raw pointer equality cannot cure reservation mismatch");
  }
}
void HeldSlotGenerationAndIncarnationAttribution() {
  for (unsigned mutation = 0; mutation < 5; ++mutation) {
    Harness h;
    const auto built = h.Complete();
    const auto original = built.allocation.reserved_lease;
    if (mutation == 0) { h.family.current_slot = 1; ++h.family.generations[1]; }
    if (mutation == 1) ++h.family.generations[0];
    if (mutation == 2) ++h.family.binding;
    if (mutation == 3) h.family.bound = false;
    if (mutation == 4) h.family.address += 0x1000;
    const auto read = h.Read(built.allocation.published, Reader(original));
    Check(read.candidate_known && read.allocation.reserved_lease == original &&
          read.read_lease.slot == original.slot && read.matched == (mutation == 0),
          "original held-slot association survives other-slot selection, not epoch/rebind/unknown changes");
    Check(read.read_lease_matches == (mutation == 0), "current held observation is separate from historical candidate");
  }
}
void AddressReuseRequiresOriginalSlotIdentity() {
  Harness h;
  const auto first = h.Complete();
  ++h.family.generations[0];
  const auto second = h.Complete(Build(1, 2));
  Check(!second.allocation.overlap && first.allocation.published == second.allocation.published,
        "same numerical address in a new observed epoch is not same-epoch allocation overlap");
  const auto stale = h.Read(first.allocation.published, Reader(first.allocation.reserved_lease));
  Check(stale.address_candidates == 2 && stale.candidate_count == 1 && stale.candidate_known &&
        stale.allocation.id == first.allocation.id && !stale.read_lease_matches && !stale.matched,
        "old held generation selects historical candidate but cannot revive its current identity");
  const auto fresh = h.Read(second.allocation.published, Reader(second.allocation.reserved_lease, 2, 1001));
  Check(fresh.address_candidates == 2 && fresh.candidate_count == 1 && fresh.matched &&
        fresh.allocation.id == second.allocation.id, "fresh consumer held generation distinguishes reused address");
  auto unknown = Reader(second.allocation.reserved_lease, 3, 1002); unknown.held.known = false;
  const auto address_only = h.Read(second.allocation.published, unknown);
  Check(address_only.address_candidates == 2 && !address_only.candidate_count &&
        !address_only.candidate_known && !address_only.allocation.id && !address_only.matched &&
        !address_only.read_lease.known, "unknown held slot never manufactures address-only provenance");
}
void ReservationOrderNotBuildEntryOrderControlsOverlap() {
  Harness h;
  const auto a = Build(1), b = Build(2);
  h.Send(Op::BuildEnter, a); h.Send(Op::AllocationBegin, a, h.family.address);
  h.Send(Op::BuildEnter, b); h.Send(Op::AllocationBegin, b, h.family.address);
  const auto words = ReserveWords(h.family);
  h.Send(Op::Reserve, b, 0, words);
  const auto later_reserve = h.Send(Op::Reserve, a, 0, words);
  Check(later_reserve.allocation.overlap && later_reserve.counters.overlaps == 1,
        "later reservation checks every occupied record even an earlier-entered scope");
  for (const auto p : {a, b}) {
    h.Send(Op::AllocationReturn, p, words.returned); h.Send(Op::Publish, p, words.returned);
    const auto finish = h.Send(Op::BuildFinish, p);
    Check(finish.allocation.overlap && finish.allocation.invalidated,
          "both overlapping same-binding reservations remain censored without claiming payload overwrite");
  }
  const auto read = h.Read(words.returned, Reader(Held(h.family)));
  Check(read.ambiguous && read.candidate_count == 2 && !read.candidate_known &&
        !read.allocation.id && !read.matched, "duplicate range candidates never pick latest by address");
}
void MissingFailedUnknownAndUnwindRemainSeparate() {
  for (unsigned variant = 0; variant < 5; ++variant) {
    Harness h; const auto p = Build(); const auto words = ReserveWords(h.family);
    h.Send(Op::BuildEnter, p); h.Send(Op::AllocationBegin, p, h.family.address);
    if (variant != 0 && variant != 1) h.Send(Op::Reserve, p, 0, words);
    if (variant != 2) h.Send(Op::AllocationReturn, p, variant == 0 ? 0 : words.returned);
    if (variant == 1 || variant == 4) h.Send(Op::Publish, p, words.returned);
    const auto finish = h.Send(Op::BuildFinish, p, 0, {}, true, variant != 4);
    if (variant == 0) Check(finish.allocation.allocation_failed && !finish.allocation.missing &&
                           !finish.allocation.invalidated, "literal failed allocation is not a missing reservation witness");
    else Check(finish.allocation.invalidated && (variant == 4 || finish.allocation.missing),
               "missing reserve/return/publication or producer unwind cannot qualify a job range");
    const auto read = h.Read(words.returned, Reader(Held(h.family)));
    Check(!read.matched, "partial or unwound producer never becomes completed range correlation");
  }
  Harness h; auto p = Build(); p.valid = false;
  const auto complete = h.Complete(p);
  Check(complete.allocation.invalidated && !h.Read(complete.allocation.published, Reader(Held(h.family))).matched,
        "unknown producer ancestry remains raw, not repaired by pointer and slot equality");
  Harness active;
  active.Send(Op::BuildEnter); active.Send(Op::AllocationBegin, Build(), active.family.address);
  const auto words = ReserveWords(active.family);
  active.Send(Op::Reserve, Build(), 0, words); active.Send(Op::AllocationReturn, Build(), words.returned);
  active.Send(Op::Publish, Build(), words.returned);
  const auto before_finish = active.Read(words.returned, Reader(Held(active.family)));
  Check(before_finish.candidate_known && !before_finish.allocation.finished && !before_finish.matched,
        "read before producer normal return remains explicitly incomplete at that read-time prefix");
}
void SlotLossDuringConstructionIsSticky() {
  for (unsigned phase = 0; phase < 3; ++phase) {
    Harness h; const auto p = Build(); const auto words = ReserveWords(h.family);
    h.Send(Op::BuildEnter, p); h.Send(Op::AllocationBegin, p, h.family.address);
    if (phase == 0) ++h.family.generations[0];
    const auto reserve = h.Send(Op::Reserve, p, 0, words);
    if (phase == 1) ++h.family.binding;
    h.Send(Op::AllocationReturn, p, words.returned);
    if (phase == 2) h.family.bound = false;
    h.Send(Op::Publish, p, words.returned);
    const auto finish = h.Send(Op::BuildFinish, p);
    Check(finish.allocation.invalidated && !finish.allocation.lease_matches,
          "begin/reserve/return/publication lease change permanently censors that construction");
    const auto read = h.Read(words.returned, Reader(reserve.allocation.reserved_lease));
    Check(!read.matched, "later scope or pointer equality cannot repair construction-time identity loss");
  }
}
void ExactScopeAndPhysicalOrderFailuresArePermanent() {
  for (unsigned variant = 0; variant < 9; ++variant) {
    Harness h; auto p = Build();
    h.Send(Op::BuildEnter, p);
    if (variant == 0) h.Send(Op::BuildEnter, p);
    if (variant == 1) { ++p.main.iteration; h.Send(Op::AllocationBegin, p, h.family.address); }
    if (variant == 2) { p.caller ^= 4; h.Send(Op::AllocationBegin, p, h.family.address); }
    if (variant == 3) { p.entry_sp += 16; h.Send(Op::AllocationBegin, p, h.family.address); }
    if (variant == 4) { p.manager += 4; h.Send(Op::AllocationBegin, p, h.family.address); }
    if (variant == 5) { p.valid = false; h.Send(Op::AllocationBegin, p, h.family.address); }
    if (variant == 6) h.Send(Op::Publish, p, 0x92000010);
    if (variant == 7) { h.Send(Op::AllocationBegin, p, h.family.address); h.Send(Op::AllocationBegin, p, h.family.address); }
    if (variant == 8) { ++p.key.invocation; h.Send(Op::AllocationBegin, p, h.family.address); }
    Check(h.model->Failed(), "same-key forged producer, nesting, missing scope, duplicate or wrong order permanently fails");
    Check(h.Send(Op::BuildFinish).poisoned, "global loss never revives on a later normal finish");
  }
}
void ReaderSerialHighwaterSurvivesUnknownZero() {
  Harness h; const auto build = h.Complete();
  auto reader = Reader(build.allocation.reserved_lease);
  Check(h.Read(build.allocation.published, reader).matched, "first consumer range matches");
  reader = Reader({}, 2, 0); reader.current = reader.list_current = reader.list_known = false;
  Check(h.Read(build.allocation.published, reader).unknown && !h.model->Failed(),
        "unknown zero-serial consumer is retained without forgetting earlier serial");
  reader = Reader(build.allocation.reserved_lease, 3, 999);
  Check(h.Read(build.allocation.published, reader).poisoned,
        "a later invocation cannot revive retired serial after an unknown placeholder");
  Harness duplicate; const auto built = duplicate.Complete();
  const auto c = Reader(built.allocation.reserved_lease);
  duplicate.Read(built.allocation.published, c);
  Check(duplicate.Read(built.allocation.published, c).poisoned, "duplicate actual read ordinal fails closed");
}
void ConsumerScopeInvalidityIsNotHiddenByAddress() {
  for (unsigned variant = 0; variant < 5; ++variant) {
    Harness h; const auto built = h.Complete(); auto c = Reader(built.allocation.reserved_lease);
    if (variant == 0) c.current = false;
    if (variant == 1) c.list_current = false;
    if (variant == 2) c.list_origin = {};
    if (variant == 3) c.caller ^= 4;
    if (variant == 4) c.entry_sp += 4;
    const auto read = h.Read(built.allocation.published, c);
    Check(read.candidate_known && !read.consumer_current && !read.matched,
          "raw range candidate cannot manufacture current exact consumer/list geometry");
  }
}
void BoundsTicketsAndOwnerIdentityNeverWrapOrReset() {
  Harness capacity({1, 1}); capacity.Complete();
  Check(capacity.Send(Op::BuildEnter, Build(1, 2)).poisoned && capacity.model->counters().capacity_loss == 1,
        "fixed allocation table cap is explicit permanent loss");
  Harness reads({2, 1}); const auto r = reads.Complete(); auto c = Reader(r.allocation.reserved_lease);
  reads.Read(r.allocation.published, c); ++c.ordinal;
  Check(reads.Read(r.allocation.published, c).poisoned && reads.model->counters().capacity_loss == 1,
        "actual pointer-read budget never silently drops rows");
  for (const auto ticket : std::array<std::uint64_t, 3>{0, 3, UINT64_MAX}) {
    Harness h; h.Send(Op::BuildEnter);
    Event e; e.op = Op::AllocationBegin; e.ticket = ticket; e.producer = Build(); e.valid = true;
    Check(h.model->Observe(e, h.family).poisoned, "zero, duplicate and wrap-boundary tickets fail closed");
  }
  Harness owner; owner.Complete(); auto changed = Build(1, 2); changed.main.main += 0x1000;
  Check(owner.Send(Op::BuildEnter, changed).poisoned, "writer incarnation cannot silently change Main owner");
  Harness writer; writer.Complete(); auto alias = Build(2); alias.main.thread = Build().main.thread;
  Check(writer.Send(Op::BuildEnter, alias).poisoned, "fresh writer cannot reuse numeric producer thread lifetime");
  Harness slots; auto p = Build(); slots.Send(Op::BuildEnter, p); slots.Send(Op::AllocationBegin, p, slots.family.address);
  auto words = ReserveWords(slots.family); words.slot_bytes = UINT32_MAX;
  const auto result = slots.Send(Op::Reserve, p, 0, words);
  Check(!result.allocation.reserved_lease.known && !result.allocation.range_matches &&
        !result.allocation.reserved_lease.generation, "unbounded raw slot index never indexes the epoch array");
}
void OrderedCloseFreezesPrefixWithoutReusingRecords() {
  Harness h({1, 1}); const auto built = h.Complete();
  const auto read = h.Read(built.allocation.published, Reader(built.allocation.reserved_lease));
  Check(read.matched, "pre-close pointer evidence is admitted normally");
  const auto close_ticket = h.ticket += 3;
  const auto closed = h.model->Close(close_ticket);
  Check(closed.closed && !closed.poisoned && h.model->Closed() && !h.model->Failed() &&
        closed.ticket == close_ticket && closed.counters.builds == 1 && closed.counters.reads == 1 &&
        closed.counters.matches == 1 && !closed.active_builds && !closed.active_writer_mask,
        "explicit ordered close freezes a full bounded prefix without capacity loss or release credit");
  const auto ignored_build = h.Send(Op::BuildEnter, Build(1, 2));
  const auto ignored_read = h.Read(built.allocation.published, Reader(built.allocation.reserved_lease, 2, 1001));
  Check(ignored_build.closed && ignored_read.closed && ignored_read.unknown &&
        !ignored_read.candidate_known && !ignored_read.candidate_count && !ignored_read.address_candidates &&
        !ignored_read.allocation.id && !ignored_read.matched && ignored_read.event.pointer == built.allocation.published,
        "post-close work retains raw suffix event only, with no address or old-token qualification");
  Check(h.model->counters().builds == 1 && h.model->counters().reads == 1 && h.model->counters().matches == 1 &&
        !h.model->counters().capacity_loss && !h.model->Failed() &&
        h.model->close_summary().ticket == close_ticket,
        "post-close build/read beyond original bounds do not allocate, advance counters, or reopen window");
}
void CloseRetainsEveryTruncatedProducerIdentity() {
  Harness h;
  const auto first = Build(1), second = Build(64);
  h.Send(Op::BuildEnter, first);
  h.Send(Op::BuildEnter, second); h.Send(Op::AllocationBegin, second, h.family.address);
  h.Send(Op::Reserve, second, 0, ReserveWords(h.family));
  const auto close = h.model->Close(h.ticket += 3);
  Check(close.active_builds == 2 && close.active_writer_mask == (std::uint64_t(1) | (std::uint64_t(1) << 63)) &&
        close.active_record_ids[0] == 1 && close.active_record_ids[63] == 2 &&
        close.counters.build_finishes == 0 && !close.counters.missing,
        "close reports all unfinished writer incarnations including bit63, not fabricated missing or normal finishes");
  for (unsigned i = 1; i < 63; ++i) Check(!close.active_record_ids[i], "unoccupied writer IDs remain zero");
  const auto late = h.Send(Op::BuildFinish, second);
  Check(late.closed && !late.allocation.id && !late.counters.build_finishes &&
        h.model->close_summary().active_record_ids == close.active_record_ids &&
        h.model->close_summary().active_builds == 2,
        "late normal producer return cannot erase the capture-boundary truncation snapshot");
}
void CloseCannotRecoverPoisonOrReplaceItsFirstReceipt() {
  Harness duplicate; duplicate.Complete();
  const auto first = duplicate.model->Close(duplicate.ticket += 3);
  const auto second = duplicate.model->Close(duplicate.ticket += 3);
  Check(second.closed && second.poisoned && duplicate.model->Failed() && second.ticket == first.ticket &&
        second.counters.builds == first.counters.builds && second.counters.failures == first.counters.failures,
        "duplicate close is a failure, never a new window or replacement prefix receipt");
  Harness regression; regression.Send(Op::BuildEnter);
  const auto bad = regression.model->Close(regression.ticket);
  Check(!bad.closed && bad.poisoned && regression.model->Failed(), "close ticket cannot replay or precede admitted prefix");
  Check(!regression.model->Close(regression.ticket += 3).closed,
        "later well-formed close cannot recover existing poison");
  Harness capacity({1, 1}); capacity.Complete(); capacity.Send(Op::BuildEnter, Build(1, 2));
  const auto failed = capacity.model->Close(capacity.ticket += 3);
  Check(failed.poisoned && !failed.closed && failed.counters.capacity_loss == 1,
        "already-exhausted model remains capacity loss, not retroactively clean close");
}
void JournalCloseHoleOrdersBothSidesOfCutoff() {
  namespace capture = thps8::render_handoff::capture;
  struct Transport { Event event{}; bool close = false; };
  capture::Journal<Transport, 4> journal;
  auto model = std::make_unique<Model>();
  const auto family = Family();
  auto enter = journal.Reserve(); auto close = journal.Reserve();
  auto begin = journal.Reserve(); auto read = journal.Reserve();
  Transport payload; payload.event.producer = Build(); payload.event.valid = true;
  payload.event.op = Op::AllocationBegin; payload.event.pointer = family.address;
  Check(journal.Publish(std::move(begin), payload), "publish in-flight post-close allocation record");
  payload.event.op = Op::Read; payload.event.consumer = Reader(Held(family)); payload.event.pointer = 0x92000010;
  Check(journal.Publish(std::move(read), payload), "publish in-flight post-close pointer read");
  payload.event.op = Op::BuildEnter; payload.event.pointer = 0;
  Check(journal.Publish(std::move(enter), payload), "publish actual prefix entry before still-held close slot");
  std::uint32_t ignored = 0;
  CloseSummary summary;
  auto reduce = [&](std::uint64_t ticket, const Transport& raw) noexcept {
    if (raw.close) summary = model->Close(ticket);
    else {
      auto event = raw.event; event.ticket = ticket;
      const auto result = model->Observe(event, family);
      ignored += result.closed;
    }
  };
  const auto prefix = journal.TryDrain(4, reduce);
  Check(prefix.consumed == 1 && prefix.stop == capture::DrainStop::Gap && !model->Closed() &&
        model->counters().builds == 1 && !model->counters().allocation_begins && !model->counters().reads,
        "ready suffix cannot pass reserved but unpublished close marker");
  payload = {}; payload.close = true;
  Check(journal.Publish(std::move(close), payload), "publish ordered close only after its ticket already exists");
  const auto suffix = journal.TryDrain(4, reduce);
  Check(suffix.consumed == 3 && summary.closed && summary.ticket == 2 && summary.active_builds == 1 &&
        ignored == 2 && !model->counters().allocation_begins && !model->counters().reads &&
        !model->Failed() && journal.FirstFailure() == capture::Failure::None,
        "every reserved suffix slot is published and drained without qualification, abandonment, or counter growth");
}
} // namespace
int main() {
  ExactAlignmentAndPointerReadReceipts();
  MalformedReservationArithmeticNeverMatches();
  HeldSlotGenerationAndIncarnationAttribution();
  AddressReuseRequiresOriginalSlotIdentity();
  ReservationOrderNotBuildEntryOrderControlsOverlap();
  MissingFailedUnknownAndUnwindRemainSeparate();
  SlotLossDuringConstructionIsSticky();
  ExactScopeAndPhysicalOrderFailuresArePermanent();
  ReaderSerialHighwaterSurvivesUnknownZero();
  ConsumerScopeInvalidityIsNotHiddenByAddress();
  BoundsTicketsAndOwnerIdentityNeverWrapOrReset();
  OrderedCloseFreezesPrefixWithoutReusingRecords();
  CloseRetainsEveryTruncatedProducerIdentity();
  CloseCannotRecoverPoisonOrReplaceItsFirstReceipt();
  JournalCloseHoleOrdersBothSidesOfCutoff();
  std::cout << "render_job_range_census: 15 scenario groups passed\n";
}
