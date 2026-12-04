#include "render_handoff_capture_reducer.h"
#include "render_handoff_capture_journal.h"
#include <cstdlib>
#include <iostream>
#include <memory>

namespace {
using namespace thps8::render_handoff;
using namespace thps8::render_handoff::capture;
void Check(bool value, const char* reason) {
  if (!value) { std::cerr << "render_handoff_capture_reducer: " << reason << '\n'; std::exit(1); }
}
constexpr std::uint32_t kHead = 0x93000000;
constexpr std::uint32_t Arena(unsigned index) { return 0x91000000 + index * 0x1000; }
AllocatorSet Words() {
  AllocatorSet values;
  for (unsigned i = 0; i < values.size(); ++i) values[i] = {Arena(i), 3, 0};
  return values;
}
RawRecord Entry(Kind kind, std::uint64_t invocation = 1, bool selected = true) {
  RawRecord r;
  const bool main = kind == Kind::Snapshot || kind == Kind::List;
  r.key = {main ? 1u : 2u, kind, invocation};
  r.thread = main ? 10 : 20; r.capture_logger = main ? 101 : 202;
  r.main = main ? MainOrigin{10, invocation, invocation, 0x90000000} : MainOrigin{};
  switch (kind) {
  case Kind::Snapshot: r.caller = 0x8222AAF0; break;
  case Kind::Adoption: r.caller = 0x8234E038; break;
  case Kind::List: r.caller = 0x823603BC; break;
  case Kind::Take: r.caller = 0x8234E150; break;
  case Kind::Discard: r.caller = 0x8234E44C; break;
  case Kind::Consumer: r.caller = 0x8234EA1C; break;
  default: break;
  }
  r.entry_sp = 0x70001000; r.head = kHead;
  r.entry_valid = r.owner_live = r.seam_valid = r.readable = true;
  r.literal_normal_return = r.return_abi_valid = true; r.selected = selected;
  r.allocators = Words(); r.host_csr = 0x1F80; r.guest_csr = 0x820;
  return r;
}
RawRecord Mutation(RawOp op, std::uint32_t address = Arena(0), std::uint32_t slot = 1) {
  RawRecord r;
  r.op = op; r.key = {1, Kind::Count, 0}; r.thread = 10; r.capture_logger = 101;
  r.address = address; r.slot = slot; r.selected = true; r.args[1] = 2;
  return r;
}
struct Harness {
  // The production reducer is static storage. Keep this multi-megabyte test
  // fixture off the native stack too, including when scenario calls inline.
  std::unique_ptr<Reducer> storage = std::make_unique<Reducer>();
  Reducer& reducer = *storage;
  Harness() = default;
  Harness(const Harness&) = delete;
  Harness& operator=(const Harness&) = delete;
  Harness(Harness&&) = delete;
  Harness& operator=(Harness&&) = delete;
  std::uint64_t ticket = 0;
  ReducedEvent Send(RawRecord r, RawOp op) {
    r.op = op; return reducer.Reduce(++ticket, r);
  }
  ReducedEvent Read(RawRecord r) {
    Send(r, RawOp::ReadBegin); return Send(r, RawOp::ReadEnd);
  }
  ReducedEvent Transfer(RawRecord r) {
    Send(r, RawOp::Enter);
    if (r.key.kind == Kind::List) Read(r);
    Send(r, RawOp::Begin); Send(r, RawOp::Commit);
    return Send(r, RawOp::Finish);
  }
  void Ready(bool selected = true) {
    Transfer(Entry(Kind::Snapshot, 1, selected));
    Transfer(Entry(Kind::List, 1, selected));
    Transfer(Entry(Kind::Adoption, 1, selected));
    Transfer(Entry(Kind::Take, 1, selected));
    Check(!reducer.Failed(), "ready transitions retain separate sources");
  }
};

void DeferredJournalUsesCaptureOrderNotPublicationOrder() {
  Journal<RawRecord, 8> journal;
  auto storage = std::make_unique<Reducer>();
  auto& reducer = *storage;
  auto r = Entry(Kind::Snapshot);
  auto enter = journal.Reserve(); auto begin = journal.Reserve(); auto commit = journal.Reserve();
  auto finish = journal.Reserve();
  r.op = RawOp::Commit; Check(journal.Publish(std::move(commit), r), "publish later commit first");
  r.op = RawOp::Finish; Check(journal.Publish(std::move(finish), r), "publish later finish first");
  unsigned rows = 0;
  ReducedEvent last;
  auto drain = [&](std::uint64_t ticket, const RawRecord& raw) noexcept {
    last = reducer.Reduce(ticket, raw); rows += last.emit;
  };
  Check(journal.TryDrain(8, drain).stop == DrainStop::Gap && reducer.LastTicket() == 0,
        "ready commit never overtakes unpublished entry");
  r.op = RawOp::Enter; Check(journal.Publish(std::move(enter), r), "publish first descriptor");
  Check(journal.TryDrain(8, drain).consumed == 1 && reducer.LastTicket() == 1,
        "partial prefix stops before missing begin");
  r.op = RawOp::Begin; Check(journal.Publish(std::move(begin), r), "publish begin");
  Check(journal.TryDrain(8, drain).consumed == 3 && rows == 1 && !reducer.Failed(),
        "ordered reducer resolves token despite reverse producer publication");
  Check(last.sequence == 4 && last.enter_sequence == 1 && last.begin_sequence == 2 &&
        last.commit_sequence == 3 && last.token.serial && last.accepted && last.emit,
        "output receipts identify actual capture ticket prefix");
  Check(last.writer == 1 && last.thread == 10 && last.capture_logger == 101,
        "output retains capture writer guest thread and logger independent of reducer executor");
}
void FullChainAndSamplingOnlyAffectsOutput() {
  Harness h; h.Ready(false);
  auto entry = Entry(Kind::Consumer);
  h.Send(entry, RawOp::Enter);
  auto captured = h.Read(entry);
  Check(!captured.emit && captured.consumer.serial && !captured.consumer.invalidated,
        "unsampled publications still resolve exact consumer association");
  auto returned = h.Send(entry, RawOp::Finish);
  Check(returned.emit && returned.consumer.normal_return && !returned.consumer.invalidated &&
        returned.consumer.origins_equal && returned.consumer.leases_unchanged,
        "actual consumer finish retains distinct origin and slot observations");
  Check(returned.read_begin_sequence && returned.read_end_sequence == returned.begin_sequence &&
        returned.enter_sequence < returned.read_begin_sequence &&
        returned.read_begin_sequence < returned.read_end_sequence &&
        returned.read_end_sequence < returned.sequence,
        "consumer receipts preserve fully bracketed checked entry");
  const auto state = h.reducer.Snapshot();
  Check(state.counters.snapshot_publications == 1 && state.counters.list_publications == 1 &&
        state.counters.snapshot_adoptions == 1 && state.counters.list_adoptions == 1 &&
        state.counters.consumer_returns == 1, "each unsampled physical transition reduced once");
}
void InvalidConsumerRetentionDoesNotReinterpretValidity() {
  for (unsigned variant = 0; variant < 5; ++variant) {
    Harness h; h.Ready(false);
    const bool selected = variant == 3;
    auto consumer = Entry(Kind::Consumer, 17, selected);
    h.Send(consumer, RawOp::Enter);
    const auto entered = h.Read(consumer);
    Check(!entered.emit && !entered.retained_invalid_consumer && !entered.consumer.invalidated,
          "invalid-row retention applies only after actual consumer finish");
    if (variant == 1 || variant == 3) {
      auto mutation = Mutation(RawOp::AllocatorInvalidate);
      h.Send(mutation, mutation.op);
    }
    if (variant == 2) consumer.literal_normal_return = false;
    if (variant == 4) consumer.owner_live = false;
    const auto returned = h.Send(consumer, RawOp::Finish);
    const bool invalid = variant != 0;
    Check(returned.consumer.invalidated == invalid && returned.emit == invalid &&
          returned.retained_invalid_consumer == (invalid && !selected),
          "all invalid finishes survive stride, valid unselected finishes stay suppressed");
    Check(returned.counters.consumer_entries == 1 && returned.counters.consumer_invalid == unsigned(invalid),
          "retention cannot add or duplicate underlying consumer transitions");
  }
  Harness mixed; mixed.Ready(false);
  mixed.Transfer(Entry(Kind::Snapshot, 2, false));
  mixed.Transfer(Entry(Kind::Adoption, 2, false));
  auto consumer = Entry(Kind::Consumer, 17, false);
  mixed.Send(consumer, RawOp::Enter); mixed.Read(consumer);
  const auto returned = mixed.Send(consumer, RawOp::Finish);
  Check(!returned.consumer.origins_equal && !returned.consumer.invalidated &&
        !returned.emit && !returned.retained_invalid_consumer,
        "different snapshot/list origins alone never invent invalidity or exceptional retention");
}
void EveryAddressMutationCensorsFirstBindingReads() {
  for (auto op : {RawOp::AllocatorReuse, RawOp::AllocatorInvalidate}) {
    for (auto address : {Arena(0), 0x97000000u}) {
      Harness h;
      auto list = Entry(Kind::List);
      h.Send(list, RawOp::Enter); h.Send(list, RawOp::ReadBegin);
      auto m = Mutation(op, address);
      const auto mutation = h.Send(m, op);
      Check(!mutation.emit, "unwatched physical mutation remains transport-only observation");
      auto end = h.Send(list, RawOp::ReadEnd);
      Check(!end.readable && !end.entry_valid && !end.leases[0].known,
            "any address overlap rejects first-binding read, even unrelated or unbound");
      h.Send(list, RawOp::Begin); h.Send(list, RawOp::Commit);
      auto finish = h.Send(list, RawOp::Finish);
      Check(!finish.token && !finish.accepted && !h.reducer.Snapshot().pending_list.valid &&
            !h.reducer.Failed(), "read censor cannot invent publication origin or stale leases");
    }
  }
}
void PublicationRequiresExactPreparedCurrentSlots() {
  for (bool before_begin : {false, true}) {
    Harness h;
    auto list = Entry(Kind::List);
    h.Send(list, RawOp::Enter); h.Read(list);
    if (!before_begin) h.Send(list, RawOp::Begin);
    auto mutation = Mutation(RawOp::AllocatorReuse);
    auto event = h.Send(mutation, mutation.op);
    Check(event.accepted && event.args[2] == 3 && event.leases[0].slot == 1,
          "reducer derives reuse count from checked binding and advances only selected slot");
    if (before_begin) h.Send(list, RawOp::Begin);
    h.Send(list, RawOp::Commit);
    const auto finish = h.Send(list, RawOp::Finish);
    Check(finish.accepted && finish.pending_list.valid && !finish.pending_list.leases_current,
          "other-slot rotation before begin or commit censors preparation but retains raw store");
  }
}
void ConsumerRetainedSlotAndExactReturnRemainDistinct() {
  for (bool return_to_old_slot : {false, true}) {
    Harness h; h.Ready();
    auto consumer = Entry(Kind::Consumer);
    h.Send(consumer, RawOp::Enter); const auto entry = h.Read(consumer);
    Check(entry.consumer.serial && !entry.consumer.invalidated, "valid consumer entry");
    auto mutation = Mutation(RawOp::AllocatorReuse);
    h.Send(mutation, mutation.op);
    if (return_to_old_slot) {
      mutation.slot = 2; h.Send(mutation, mutation.op);
      mutation.slot = 0; h.Send(mutation, mutation.op);
    }
    const auto finish = h.Send(consumer, RawOp::Finish);
    Check(finish.consumer.normal_return && finish.consumer.leases_unchanged != return_to_old_slot &&
          finish.consumer.invalidated == return_to_old_slot,
          "literal return survives reuse while exact referenced-slot epoch decides retention");
  }
}
void HeldDiagnosticsFollowOrderedCapturePhases() {
  for (unsigned variant = 0; variant < 4; ++variant) {
    Harness h; h.Ready();
    auto mutation = Mutation(RawOp::AllocatorReuse, Arena(4), 1);
    auto rotate = [&] {
      mutation.slot = 1; h.Send(mutation, mutation.op);
      mutation.slot = 2; h.Send(mutation, mutation.op);
      mutation.slot = 0; h.Send(mutation, mutation.op);
    };
    if (variant == 0) rotate();
    auto consumer = Entry(Kind::Consumer, 17, false);
    h.Send(consumer, RawOp::Enter); h.Send(consumer, RawOp::ReadBegin);
    if (variant == 2) {
      auto unknown = Mutation(RawOp::AllocatorInvalidate, 0x97000000);
      h.Send(unknown, unknown.op);
    }
    const auto entry = h.Send(consumer, RawOp::ReadEnd);
    if (variant == 1) rotate();
    if (variant == 3) h.Send(mutation, mutation.op);
    const auto finish = h.Send(consumer, RawOp::Finish);
    Check(finish.consumer.held_entry == entry.consumer.held_entry &&
          finish.read_end_sequence == entry.sequence && finish.sequence > entry.sequence,
          "phase diagnostics retain exact ordered ReadEnd and Finish receipts");
    Check(finish.consumer.held_generation_changed_mask == (variant == 1 ? 16u : 0u) &&
          !finish.consumer.held_binding_changed_mask,
          "only actual same-binding held reuse between entry and finish gets transition bit");
    Check(finish.consumer.entry_invalidated == (variant == 0 || variant == 2) &&
          finish.consumer.held_entry_fresh_mask == (variant == 2 ? 0u : 63u) &&
          finish.consumer.held_entry_valid_mask == (variant == 2 ? 0u : variant == 0 ? 47u : 63u),
          "already-stale held slot and overlap-censored checked read have distinct phase masks");
    Check(finish.consumer.held_finish_valid_mask == (variant < 2 ? 47u : 63u) &&
          finish.consumer.finish_leases_unchanged == (variant >= 2) &&
          finish.consumer.invalidated == (variant != 3) &&
          finish.retained_invalid_consumer == (variant != 3),
          "phase enrichment changes neither canonical AND validity nor all-invalid output retention");
    Check(finish.consumer.held_finish[4].slot == 0,
          "current selected slot one cannot replace original held slot zero in diagnostics");
  }
}
void LateUnwindPoisonsAdoptedDescendantNotNewerPublication() {
  Harness h;
  auto first = Entry(Kind::Snapshot);
  h.Send(first, RawOp::Enter); h.Send(first, RawOp::Begin); h.Send(first, RawOp::Commit);
  h.Transfer(Entry(Kind::List)); h.Transfer(Entry(Kind::Adoption)); h.Transfer(Entry(Kind::Take));
  auto consumer = Entry(Kind::Consumer);
  h.Send(consumer, RawOp::Enter); h.Read(consumer);
  first.literal_normal_return = false; first.return_abi_valid = false;
  const auto aborted = h.Send(first, RawOp::Finish);
  Check(!aborted.active_snapshot.valid && !aborted.accepted && !aborted.normal_return,
        "producer wrapper unwind retires already adopted descendant");
  const auto finish = h.Send(consumer, RawOp::Finish);
  Check(finish.consumer.normal_return && finish.consumer.invalidated &&
        !finish.consumer.snapshot_unchanged, "late unwind cannot be hidden by deferred consumer finish");
}
void SnapshotDuplicateAdoptionAndUnknownTransferArePreserved() {
  Harness h;
  auto unknown = h.Transfer(Entry(Kind::Adoption));
  Check(unknown.accepted && !unknown.active_snapshot.valid && unknown.token.serial,
        "actual adoption can be observed without known staged source");
  h.Transfer(Entry(Kind::Snapshot));
  h.Transfer(Entry(Kind::Adoption, 4));
  const auto duplicate = h.Transfer(Entry(Kind::Adoption, 9));
  Check(duplicate.accepted && duplicate.active_snapshot.valid &&
        duplicate.counters.duplicate_adoptions == 1 && !h.reducer.Failed(),
        "lazy omitted polls allow invocation gaps and real duplicate staging adoption");
}
void CaptureTimeFlagsCannotBeRefreshedByReducer() {
  for (auto fail_at : {RawOp::Begin, RawOp::Commit, RawOp::Finish}) {
    Harness h;
    auto r = Entry(Kind::Snapshot);
    h.Send(r, RawOp::Enter);
    r.owner_live = fail_at != RawOp::Begin; h.Send(r, RawOp::Begin);
    r.owner_live = fail_at != RawOp::Commit; h.Send(r, RawOp::Commit);
    r.owner_live = fail_at != RawOp::Finish; const auto result = h.Send(r, RawOp::Finish);
    Check(!result.staging.valid && !result.accepted && result.literal_normal_return,
          "captured false owner validity stays false regardless of later reducer thread state");
  }
}
void NormalDiscardPreservesAcceptedPhysicalTransition() {
  for (unsigned failure = 0; failure < 3; ++failure) {
    Harness h; h.Ready();
    auto discard = Entry(Kind::Discard);
    const auto entered = h.Send(discard, RawOp::Enter);
    Check(entered.accepted && entered.begin_seen && !entered.active_list.valid &&
          entered.counters.discards == 1, "discard observed once at actual entry");
    if (failure == 1) discard.literal_normal_return = false;
    if (failure == 2) discard.owner_live = false;
    const auto returned = h.Send(discard, RawOp::Finish);
    Check(returned.accepted == (failure == 0) && returned.counters.discards == 1 &&
          returned.begin_sequence == returned.enter_sequence && !returned.commit_sequence &&
          returned.commit_seen == (failure != 1),
          "normal discard retains acceptance; unwind or owner loss censors without second mutation");
  }
}
void MalformedScopeAndReadSequencesArePermanentLoss() {
  for (unsigned variant = 0; variant < 9; ++variant) {
    Harness h;
    auto r = Entry(Kind::List);
    h.Send(r, RawOp::Enter);
    if (variant == 0) h.Send(r, RawOp::Enter);
    if (variant == 1) h.Send(r, RawOp::ReadEnd);
    if (variant == 2) { h.Send(r, RawOp::ReadBegin); h.Send(r, RawOp::ReadBegin); }
    if (variant == 3) { h.Read(r); h.Send(r, RawOp::ReadEnd); }
    if (variant == 4) h.Send(r, RawOp::Begin);
    if (variant == 5) h.Send(r, RawOp::Commit);
    if (variant == 6) h.Send(r, RawOp::Finish);
    if (variant == 7) { ++r.key.invocation; h.Send(r, RawOp::ReadBegin); }
    if (variant == 8) { h.Read(r); h.Send(r, RawOp::Begin); h.Send(r, RawOp::Begin); }
    Check(h.reducer.Failed(), "nested orphan repeated or cross-scope event permanently poisons reducer");
    h.Send(Entry(Kind::Snapshot), RawOp::Enter);
    Check(h.reducer.Failed() && h.reducer.Snapshot().poisoned,
          "later valid record cannot revive poisoned transcript");
  }
}
void WriterIncarnationsTicketsAndCapacityNeverRevive() {
  for (unsigned variant = 0; variant < 7; ++variant) {
    Harness h;
    auto r = Entry(Kind::Snapshot); h.Send(r, RawOp::Enter);
    if (variant == 0) { r.key.writer = 3; h.Send(r, RawOp::Enter); }
    if (variant == 1) { ++r.thread; h.Send(r, RawOp::Begin); }
    if (variant == 2) { ++r.capture_logger; h.Send(r, RawOp::Begin); }
    if (variant == 3) { r.key.writer = Reducer::kMaxWriters + 1; h.Send(r, RawOp::Begin); }
    if (variant == 4) { r.key.invocation = Reducer::kMaxInvocations + 1; h.Send(r, RawOp::Begin); }
    if (variant == 5) h.reducer.Reduce(h.ticket + 2, r);
    if (variant == 6) h.reducer.Reduce(h.ticket, r);
    Check(h.reducer.Failed(), "writer reuse mutation bounds ticket gap and replay fail closed");
  }
  auto bounded_storage = std::make_unique<Reducer>(Limits{1, 100});
  auto& bounded = *bounded_storage;
  auto r = Entry(Kind::Snapshot);
  r.op = RawOp::Enter; bounded.Reduce(1, r);
  r.op = RawOp::Begin; bounded.Reduce(2, r);
  r.op = RawOp::Commit; bounded.Reduce(3, r);
  Check(bounded.Failed(), "underlying Census capacity failure propagates permanently");
  Harness h;
  auto finished = Entry(Kind::Adoption, 10);
  h.Send(finished, RawOp::Enter); h.Send(finished, RawOp::Finish);
  h.Send(finished, RawOp::Enter);
  Check(h.reducer.Failed(), "closed invocation highwater survives reusable per-kind slot");
}
void FailedMetadataNeverBorrowsPreviousCaptureAndRebindIsFresh() {
  Harness h; h.Ready();
  const auto old = h.reducer.Snapshot().active_list.leases[0];
  auto invalidate = Mutation(RawOp::AllocatorInvalidate);
  const auto event = h.Send(invalidate, invalidate.op);
  Check(event.emit && !event.leases[0].known && event.args[1] == 2,
        "watched initializer or destructor invalidates observed incarnation");
  auto list = Entry(Kind::List, 2);
  h.Send(list, RawOp::Enter); h.Read(list); h.Send(list, RawOp::Begin); h.Send(list, RawOp::Commit);
  const auto newer = h.Send(list, RawOp::Finish);
  Check(newer.leases[0].known && newer.leases[0].binding != old.binding,
        "same numeric allocator gets fresh binding, never old incarnation");
  list = Entry(Kind::List, 3); list.readable = false;
  h.Send(list, RawOp::Enter); const auto failed = h.Read(list);
  Check(!failed.entry_valid && !failed.leases[0].known && !failed.readable,
        "failed next checked read has fresh unknown DTO, not earlier six leases");
}
void SerializedReducerPoisonIsPermanent() {
  Journal<RawRecord, 1> journal;
  auto storage = std::make_unique<Reducer>();
  auto& reducer = *storage;
  { auto abandoned = journal.Reserve(); Check(bool(abandoned), "reserve record"); }
  Check(journal.FirstFailure() == Failure::AbandonedReservation, "journal records abandoned hole");
  // This isolated test owns the reducer exclusively. Production may instead
  // permanently close the failed Journal and make its reducer inaccessible;
  // it must never mutate a live reducer outside the successful drain claimant.
  if (journal.FirstFailure() != Failure::None) reducer.Poison();
  Check(reducer.Failed(), "serialized explicit poison permanently retires reducer");
  auto r = Entry(Kind::Snapshot);
  Check(reducer.Reduce(1, r).poisoned && reducer.LastTicket() == 0,
        "global capture loss never resumes reduction after a missing record");
}
} // namespace
int main() {
  DeferredJournalUsesCaptureOrderNotPublicationOrder();
  FullChainAndSamplingOnlyAffectsOutput();
  InvalidConsumerRetentionDoesNotReinterpretValidity();
  EveryAddressMutationCensorsFirstBindingReads();
  PublicationRequiresExactPreparedCurrentSlots();
  ConsumerRetainedSlotAndExactReturnRemainDistinct();
  HeldDiagnosticsFollowOrderedCapturePhases();
  LateUnwindPoisonsAdoptedDescendantNotNewerPublication();
  SnapshotDuplicateAdoptionAndUnknownTransferArePreserved();
  CaptureTimeFlagsCannotBeRefreshedByReducer();
  NormalDiscardPreservesAcceptedPhysicalTransition();
  MalformedScopeAndReadSequencesArePermanentLoss();
  WriterIncarnationsTicketsAndCapacityNeverRevive();
  FailedMetadataNeverBorrowsPreviousCaptureAndRebindIsFresh();
  SerializedReducerPoisonIsPermanent();
  std::cout << "render_handoff_capture_reducer: 15 scenario groups passed\n";
}
