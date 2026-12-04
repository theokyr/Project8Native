#include "render_handoff_census.h"
#include <cstdlib>
#include <iostream>

namespace {
using namespace thps8::render_handoff;
constexpr std::uint64_t kMain = 10, kWorker = 20;
constexpr std::uint32_t kHead = 0x93000000;
MainOrigin Main(std::uint64_t tick = 1) { return {kMain, tick, tick, 0x90000000}; }
WorkerOrigin Worker(std::uint32_t caller, std::uint64_t invocation = 1) {
  return {kWorker, invocation, caller};
}
std::uint32_t Arena(unsigned index) { return 0x91000000 + index*0x1000; }
void Check(bool value, const char* reason) {
  if (!value) { std::cerr << "render_handoff_census: " << reason << '\n'; std::exit(1); }
}
void Bind(Census &c, unsigned count = 3) {
  for (unsigned i = 0; i < kAllocatorCount; ++i)
    Check(c.ObserveAllocator(i, Arena(i), count, 0), "checked six distinct arena bindings");
}
Token PublishSnapshot(Census &c, MainOrigin origin = Main()) {
  const auto token = c.SnapshotBegin(origin);
  Check(bool(token) && !c.Snapshot().staging.valid, "snapshot begin poisons staging before writes");
  Check(c.SnapshotCommit(token), "actual snapshot store commits exact token");
  return token;
}
Token PublishList(Census &c, MainOrigin origin = Main(), std::uint32_t head = kHead) {
  const auto token = c.ListPublishBegin(origin, head, c.CaptureLeases());
  Check(bool(token) && !c.Snapshot().pending_list.valid, "list begin poisons pending destination");
  Check(c.ListPublishCommit(token), "actual list publication commits");
  return token;
}
Token Adopt(Census &c, std::uint64_t invocation = 1, std::uint32_t caller = 0x8234E038) {
  auto token = c.AdoptionBegin(Worker(caller, invocation));
  Check(bool(token) && !c.Snapshot().active_snapshot.valid, "adoption begin invalidates active destination");
  Check(c.AdoptionCommit(token), "actual snapshot adoption commits");
  return token;
}
Token Take(Census &c, std::uint64_t invocation = 1, std::uint32_t head = kHead) {
  auto token = c.TakeBegin(Worker(0x8234E150, invocation), head);
  Check(bool(token) && !c.Snapshot().active_list.valid, "take begin invalidates active destination");
  Check(c.TakeCommit(token), "actual list take commits");
  return token;
}
void Ready(Census &c) { Bind(c); PublishSnapshot(c); PublishList(c); Adopt(c); Take(c); }

void SeparateTransfersAndLiteralConsumer() {
  Census c; Ready(c);
  auto state = c.Snapshot();
  Check(state.staging.valid && !state.pending_ready && state.active_snapshot.valid,
        "adoption clears pending readiness but preserves historical staging");
  Check(!state.pending_list.valid && state.active_list.valid, "list take clears pending association");
  Check(state.active_snapshot.source_generation == 1 && state.active_list.source_generation == 1,
        "snapshot and list retain distinct publication source fields");
  auto consumer = c.CaptureConsumer(Worker(0x8234EA1C), kHead, c.CaptureLeases());
  Check(consumer.serial && consumer.snapshot_known && consumer.list_known &&
        consumer.head_matches && consumer.origins_equal && consumer.leases_known &&
        consumer.leases_unchanged && !consumer.normal_return, "entry evidence is not a returned consumer");
  auto returned = c.FinishConsumer(consumer, true, c.CaptureLeases());
  Check(returned.normal_return && returned.snapshot_unchanged && returned.list_unchanged &&
        returned.leases_unchanged && !returned.invalidated, "exact normal return compares retained observational associations");
  Check(!c.Snapshot().consumer_active && c.Snapshot().counters.consumer_returns == 1,
        "one literal normal return counted once");
  auto stale = c.FinishConsumer(consumer, true, c.CaptureLeases());
  Check(!stale.normal_return && stale.invalidated && c.Snapshot().counters.consumer_returns == 1,
        "duplicate consumer completion cannot manufacture another return");
}
void SupersessionDuplicateAdoptionAndDifferentOrigins() {
  Census c; Bind(c);
  auto old = PublishSnapshot(c); auto latest = PublishSnapshot(c, Main(2));
  Check(c.Snapshot().counters.superseded_snapshots == 1 && latest.generation != old.generation,
        "pending snapshot overwrite retained as supersession");
  const auto first_adopt = Adopt(c); const auto second_adopt = Adopt(c, 2, 0x8234E17C);
  Check(first_adopt.generation != second_adopt.generation &&
        c.Snapshot().active_snapshot.source_generation == latest.generation &&
        c.Snapshot().counters.duplicate_adoptions == 1, "duplicate ready-race adoption has a new adoption generation but same staged source");
  auto lp1 = PublishList(c, Main(2)); auto lp2 = PublishList(c, Main(3));
  Check(lp1.generation != lp2.generation && c.Snapshot().counters.superseded_lists == 1,
        "list supersession is independent of snapshot readiness");
  Take(c);
  const auto consumer = c.CaptureConsumer(Worker(0x8234EA1C), kHead, c.CaptureLeases());
  Check(consumer.snapshot_known && consumer.list_known && !consumer.origins_equal,
        "separate source origins never paired by ring pulse or generation number");
  Check(c.FinishConsumer(consumer, true, c.CaptureLeases()).normal_return,
        "different origins do not erase actual literal consumer return");
}
void PartialTransfersNeverReviveOldDestination() {
  Census c; Ready(c);
  auto unpublished = c.SnapshotBegin(Main(2));
  Check(!c.Snapshot().staging.valid, "partial publication poisons staging");
  auto ad = Adopt(c, 2);
  Check(!c.Snapshot().active_snapshot.valid, "adoption of incomplete publication remains unknown");
  c.SnapshotAbort(unpublished);
  Check(!c.SnapshotCommit(unpublished) && !c.Snapshot().staging.valid,
        "late store cannot revive aborted publication token");
  c.AdoptionAbort(ad);
  Check(!c.Snapshot().active_snapshot.valid, "aborted adoption stays invalid");
  auto pending = c.ListPublishBegin(Main(2), kHead, c.CaptureLeases());
  auto take = Take(c, 2);
  Check(!c.Snapshot().active_list.valid, "partial list publication does not leave old active-list proof");
  c.ListPublishAbort(pending); c.TakeAbort(take);
  Check(!c.ListPublishCommit(pending) && !c.Snapshot().pending_list.valid &&
        !c.Snapshot().active_list.valid, "aborted list generations cannot return to valid");
}
void UnknownChannelsCanRecoverOnlyWithNewTokens() {
  Census c; Ready(c);
  Check(!c.SnapshotBegin({}) && !c.Snapshot().staging.valid && !c.Snapshot().poisoned,
        "missing main origin retires staging without poisoning whole boot capture");
  PublishSnapshot(c, Main(2));
  Check(!c.AdoptionBegin(Worker(0xDEADBEEF, 2)) && !c.Snapshot().active_snapshot.valid &&
        !c.Snapshot().poisoned, "unknown worker caller retires only active snapshot association");
  Adopt(c, 3);
  Check(!c.ListPublishBegin({}, kHead, c.CaptureLeases()) && !c.Snapshot().pending_list.valid,
        "unknown list publisher cannot reuse prior pending generation");
  PublishList(c, Main(2));
  Check(!c.TakeBegin(Worker(0xDEADBEEF, 2), kHead) && !c.Snapshot().active_list.valid,
        "unknown taker cannot reuse prior active generation");
  Take(c, 3);
  Check(c.Snapshot().active_snapshot.valid && c.Snapshot().active_list.valid,
        "new exact transfers can establish new observations after an unknown association");
}
void LateAbortInvalidatesDescendantsNotNewerPublication() {
  for (unsigned channel = 0; channel < 2; ++channel) {
    Census c; Ready(c);
    const auto old = channel == 0 ? c.Snapshot().staging.token : c.Snapshot().pending_list.token;
    const auto consumer = c.CaptureConsumer(Worker(0x8234EA1C), kHead, c.CaptureLeases());
    const auto newer = channel == 0 ? PublishSnapshot(c, Main(2)) : PublishList(c, Main(2));
    if (channel == 0) c.SnapshotAbort(old); else c.ListPublishAbort(old);
    const auto state = c.Snapshot();
    Check(channel == 0 ? (state.staging.valid && state.staging.token == newer && !state.active_snapshot.valid)
                       : (state.pending_list.valid && state.pending_list.token == newer && !state.active_list.valid),
          "late abort censors adopted descendant but not independently newer pending generation");
    const auto returned = c.FinishConsumer(consumer, true, c.CaptureLeases());
    Check(returned.normal_return && returned.invalidated &&
          (channel == 0 ? !returned.snapshot_unchanged : !returned.list_unchanged),
          "literal consumer return cannot recover an aborted source association");
  }
}
void NestedTransactionsRetirePendingAuthority() {
  for (unsigned kind = 0; kind < 4; ++kind) {
    Census c; Bind(c); PublishSnapshot(c); PublishList(c);
    Token first, nested;
    if (kind == 0) { first = c.SnapshotBegin(Main(2)); nested = c.SnapshotBegin(Main(2)); }
    if (kind == 1) { first = c.AdoptionBegin(Worker(0x8234E038)); nested = c.AdoptionBegin(Worker(0x8234E038, 2)); }
    if (kind == 2) { first = c.ListPublishBegin(Main(2), kHead, c.CaptureLeases()); nested = c.ListPublishBegin(Main(2), kHead, c.CaptureLeases()); }
    if (kind == 3) { first = c.TakeBegin(Worker(0x8234E150), kHead); nested = c.TakeBegin(Worker(0x8234E150, 2), kHead); }
    Check(bool(first) && !nested, "nested transfer cannot replace pending transaction with valid child token");
    bool committed = kind == 0 ? c.SnapshotCommit(first) : kind == 1 ? c.AdoptionCommit(first) :
                     kind == 2 ? c.ListPublishCommit(first) : c.TakeCommit(first);
    Check(!committed, "retired parent cannot commit after nesting");
  }
}
void PerSlotReuseIsNotWholeArenaInvalidation() {
  Census c; Bind(c);
  auto leases = c.CaptureLeases();
  Check(leases[0].known && leases[0].generation == 0 &&
        c.LeasesUnchanged(leases, c.CaptureLeases()), "epoch zero means no observed reuse since checked binding");
  Check(c.ReuseAllocator(Arena(0), 3, 1) && c.LeasesUnchanged(leases, c.CaptureLeases()),
        "reuse of another slot does not invalidate retained slot zero");
  Check(c.ReuseAllocator(Arena(0), 3, 2) && c.LeasesUnchanged(leases, c.CaptureLeases()),
        "second distinct-slot reuse retains old slot epoch");
  Check(c.ReuseAllocator(Arena(0), 3, 0) && !c.LeasesUnchanged(leases, c.CaptureLeases()),
        "return to exact referenced slot changes its reuse generation");
  auto state = c.Snapshot();
  Check(state.allocators[0].generations[0] == 1 && state.allocators[0].generations[1] == 1 &&
        state.allocators[0].generations[2] == 1 && state.allocators[1].generations[0] == 0,
        "six allocator families have independent per-slot epochs");
}
void IncarnationAliasMissingRotationAndMetadataChanges() {
  Census c; Bind(c); auto old = c.CaptureLeases();
  c.InvalidateAllocator(Arena(0));
  Check(!c.CaptureLeases()[0].known && !c.LeasesUnchanged(old, c.CaptureLeases()), "known initializer/destructor retires old incarnation");
  Check(c.ObserveAllocator(0, Arena(0), 3, 0), "same-address arena can be checked and rebound");
  Check(c.CaptureLeases()[0].binding != old[0].binding &&
        !c.LeasesUnchanged(old, c.CaptureLeases()), "same address/slot/zero epoch never revives old lease");
  old = c.CaptureLeases();
  Check(!c.ReuseAllocator(Arena(0), 3, 2) && !c.CaptureLeases()[0].known,
        "missing rotation relation is censored not guessed from actual new slot");
  Check(c.ObserveAllocator(0, Arena(0), 3, 2) && !c.LeasesUnchanged(old, c.CaptureLeases()),
        "new checked baseline has fresh binding after lost rotation");
  old = c.CaptureLeases();
  Check(c.ObserveAllocator(0, Arena(0)+0x100, 2, 1) && !c.LeasesUnchanged(old, c.CaptureLeases()),
        "changed allocator/count/selected slot invalidate previous association");
  Check(!c.ObserveAllocator(1, Arena(0)+0x100, 2, 1) &&
        !c.CaptureLeases()[0].known && !c.CaptureLeases()[1].known,
        "aliased manager slots cannot manufacture independent arena identities");
  for (auto count : {0u, 17u}) Check(!c.ObserveAllocator(2, Arena(2), count, 0), "slot-count bounds fail closed");
  Check(!c.ObserveAllocator(2, Arena(2), 3, 3) && !c.ObserveAllocator(2, 0xFFFFFFFC, 1, 0),
        "slot index and allocator extent bounded");
  Check(!c.ObserveAllocator(6, Arena(0), 1, 0), "only six manager associations exist");
}
void StalePrepublicationLeaseIsNeverPromoted() {
  for (bool rotate_before_begin : {false, true}) {
    Census c; Bind(c); PublishSnapshot(c); Adopt(c);
    const auto prepared = c.CaptureLeases();
    Token token;
    if (!rotate_before_begin) token = c.ListPublishBegin(Main(), kHead, prepared);
    Check(c.ReuseAllocator(Arena(0), 3, 1) &&
          c.LeasesUnchanged(prepared, c.CaptureLeases()),
          "another selected slot preserves referenced-slot epoch but not preparation association");
    if (rotate_before_begin) token = c.ListPublishBegin(Main(), kHead, prepared);
    Check(c.ListPublishCommit(token) && !c.Snapshot().pending_list.leases_current,
          "any slot selection before begin or commit censors publication preparation association");
    Take(c);
    auto consumer = c.CaptureConsumer(Worker(0x8234EA1C), kHead, c.CaptureLeases());
    Check(consumer.list_known && !consumer.leases_known && consumer.invalidated,
          "unchanged old-slot epoch cannot revive censored publication association");
    Check(c.FinishConsumer(consumer, true, c.CaptureLeases()).normal_return,
          "censored preparation still retains actual normal consumer return");
  }
  Census c; Bind(c); PublishSnapshot(c); Adopt(c);
  auto old = c.CaptureLeases();
  Check(c.ReuseAllocator(Arena(0), 3, 1) && c.ReuseAllocator(Arena(0), 3, 2) &&
        c.ReuseAllocator(Arena(0), 3, 0), "actual referenced slot reused before list store");
  auto token = c.ListPublishBegin(Main(), kHead, old);
  Check(c.ListPublishCommit(token) && !c.Snapshot().pending_list.leases_current,
        "store remains observed while stale preparation leases are explicitly unknown");
  Take(c);
  auto consumer = c.CaptureConsumer(Worker(0x8234EA1C), kHead, c.CaptureLeases());
  Check(consumer.list_known && !consumer.leases_known && !consumer.leases_unchanged &&
        consumer.invalidated, "known list transfer cannot promote outdated arena association");
  Check(c.FinishConsumer(consumer, true, c.CaptureLeases()).normal_return,
        "literal consumer return remains separate from lease observation failure");
}
void ConsumerExactnessUnwindDiscardAndConcurrentReuse() {
  for (unsigned mutation = 0; mutation < 4; ++mutation) {
    Census c; Ready(c);
    auto consumer = c.CaptureConsumer(Worker(0x8234EA1C), kHead, c.CaptureLeases());
    auto forged = consumer;
    if (mutation == 0) ++forged.serial;
    if (mutation == 1) ++forged.worker.invocation;
    if (mutation == 2) forged.head += 4;
    if (mutation == 3) ++forged.snapshot_publication;
    Check(!c.FinishConsumer(forged, true, c.CaptureLeases()).normal_return &&
          !c.Snapshot().consumer_active, "failed completion retires in-flight consumer observation authority");
    const auto late = c.FinishConsumer(consumer, true, c.CaptureLeases());
    Check(!late.normal_return && late.invalidated && c.Snapshot().counters.consumer_returns == 0,
          "late original DTO cannot revive authority after failed return identity");
  }
  for (unsigned cause = 0; cause < 4; ++cause) {
    Census c; Ready(c);
    auto consumer = c.CaptureConsumer(Worker(0x8234EA1C), kHead, c.CaptureLeases());
    if (cause == 0) Check(c.Discard(Worker(0x8234E44C)), "explicit worker discard observed");
    if (cause == 1) Adopt(c, 2, 0x8234E17C);
    if (cause == 2) { c.InvalidateAllocator(Arena(0)); Check(c.ObserveAllocator(0, Arena(0), 3, 0), "arena recreated during consumer"); }
    auto result = c.FinishConsumer(consumer, cause != 3, c.CaptureLeases());
    Check(result.invalidated && result.normal_return == (cause != 3),
          "discard/adoption/reuse and missing normal return remain distinct censors");
  }
  Census c; Ready(c);
  auto consumer = c.CaptureConsumer(Worker(0x8234EA1C), kHead, c.CaptureLeases());
  Check(!c.CaptureConsumer(Worker(0x8234EA1C, 2), kHead, c.CaptureLeases()).serial &&
        c.Snapshot().poisoned, "nested consumer permanently poisons shared observation authority");
  Check(c.FinishConsumer(consumer, true, c.CaptureLeases()).invalidated,
        "later exact return cannot recover poisoned associations");
}
void ThreadOwnerScopeAndGlobalCapacityNeverRecover() {
  for (unsigned cause = 0; cause < 3; ++cause) {
    Census c; Ready(c);
    if (cause == 0) { auto origin = Main(2); ++origin.thread; Check(!c.SnapshotBegin(origin), "main thread change rejected"); }
    if (cause == 1) { auto origin = Main(2); origin.main += 4; Check(!c.SnapshotBegin(origin), "main owner change rejected"); }
    if (cause == 2) { auto worker = Worker(0x8234E038, 2); ++worker.thread; Check(!c.AdoptionBegin(worker), "worker thread change rejected"); }
    Check(c.Snapshot().poisoned && !c.SnapshotBegin(Main(3)) && !c.CaptureLeases()[0].known,
          "owner/thread poison is permanent for this bounded census");
  }
  Census c; Ready(c);
  Check(!c.AdoptionBegin(Worker(0x8234E038)) && !c.Snapshot().active_snapshot.valid &&
        !c.Snapshot().poisoned, "reused worker invocation cannot mint another adoption");
  Adopt(c, 2);
  Census cap({2, kSerialLimit}); PublishSnapshot(cap);
  Check(!cap.AdoptionBegin(Worker(0x8234E038)) && cap.Snapshot().poisoned &&
        cap.Snapshot().counters.capacity_loss == 1, "event-cap loss invalidates old generation authority");
  Census wrap({100, 1}); PublishSnapshot(wrap);
  Check(!wrap.SnapshotBegin(Main(2)) && wrap.Snapshot().poisoned,
        "token/generation wrap does not reuse zero or a previous identifier");
  Census reuse_wrap({1000, 20}); Bind(reuse_wrap, 1); auto old = reuse_wrap.CaptureLeases();
  for (unsigned i = 0; i < 20; ++i) Check(reuse_wrap.ReuseAllocator(Arena(0), 1, 0), "bounded per-slot increments");
  Check(!reuse_wrap.ReuseAllocator(Arena(0), 1, 0) && !reuse_wrap.CaptureLeases()[0].known &&
        !reuse_wrap.LeasesUnchanged(old, reuse_wrap.CaptureLeases()), "per-slot wrap censors that family rather than wrapping epoch");
  Census invalid({kMaxEvents+1, kSerialLimit}); Check(invalid.Snapshot().poisoned, "invalid limits fail closed");
  Check(!Range(1, 0, 4) && !Range(1, 4, 0), "public range helper avoids zero-size/zero-alignment arithmetic");
}
void EmptyAndUntrackedSourcesAreNotInvented() {
  Census c; Bind(c);
  Adopt(c); Take(c, 1, 0);
  Check(!c.Snapshot().active_snapshot.valid && !c.Snapshot().active_list.valid,
        "transfer events without observed sources retain unknown association");
  auto consumer = c.CaptureConsumer(Worker(0x8234EA1C), 0, c.CaptureLeases());
  Check(consumer.serial && !consumer.snapshot_known && !consumer.list_known && consumer.invalidated,
        "empty CBC0 can be recorded without inventing publication ancestry");
  Check(c.FinishConsumer(consumer, true, c.CaptureLeases()).normal_return,
        "empty or unknown source does not erase actual consumer return");
}
void HeldSlotDiagnosticsSeparateEntryFromFinish() {
  for (unsigned change = 0; change < 6; ++change) {
    Census c; Ready(c);
    const auto entry = c.CaptureConsumer(Worker(0x8234EA1C), kHead, c.CaptureLeases());
    Check(entry.held_entry_observed_mask == 63 && entry.held_entry_fresh_mask == 63 &&
          entry.held_entry_valid_mask == 63 && entry.entry_leases_unchanged && !entry.entry_invalidated &&
          entry.held_entry[0].known && !entry.held_entry[0].generation &&
          !entry.held_finish_observed_mask && !entry.finish_leases_unchanged,
          "six known held epochs at entry include valid zero, with no fabricated finish phase");
    if (change <= 1) {
      Check(c.ReuseAllocator(Arena(0), 3, 1), "select a different slot");
      if (change == 1) {
        Check(c.ReuseAllocator(Arena(0), 3, 2) && c.ReuseAllocator(Arena(0), 3, 0),
              "actual held slot reused during consumer");
      }
    } else if (change == 2 || change == 4) {
      c.InvalidateAllocator(Arena(0));
      if (change == 2) Check(c.ObserveAllocator(0, Arena(0), 3, 0), "same-address fresh incarnation");
    } else if (change == 3) {
      Check(c.ObserveAllocator(0, Arena(0), 2, 1), "changed slot-count binds fresh incarnation");
    } else Check(c.ObserveAllocator(0, Arena(0) + 0x100, 3, 0), "changed allocator family address");
    const auto finish = c.FinishConsumer(entry, true, c.CaptureLeases());
    Check(finish.held_entry == entry.held_entry && finish.entry_leases_unchanged &&
          !finish.entry_invalidated && finish.normal_return,
          "entry observations remain immutable through literal return");
    Check(finish.held_finish[0].slot == 0 && finish.held_generation_changed_mask == (change == 1 ? 1u : 0u) &&
          finish.held_binding_changed_mask == (change == 2 || change == 3 || change == 5 ? 1u : 0u),
          "held slot is not selected slot; epoch and binding changes are separate comparable facts");
    Check(finish.held_finish_observed_mask == (change == 4 ? 62u : 63u) &&
          finish.held_finish_fresh_mask == (change == 4 ? 62u : 63u) &&
          finish.held_finish_valid_mask == (change == 0 ? 63u : 62u) &&
          finish.finish_leases_unchanged == (change == 0) && finish.invalidated == (change != 0),
          "unknown retired binding has no change credit; same held epoch in other selected slot stays valid");
  }
}
void AlreadyInvalidEntryIsNotDuringConsumerChange() {
  for (bool binding : {false, true}) {
    Census c; Ready(c);
    if (binding) {
      c.InvalidateAllocator(Arena(2));
      Check(c.ObserveAllocator(2, Arena(2), 3, 0), "rebind before consumer entry");
    } else {
      Check(c.ReuseAllocator(Arena(2), 3, 1) && c.ReuseAllocator(Arena(2), 3, 2) &&
            c.ReuseAllocator(Arena(2), 3, 0), "held slot reused before consumer entry");
    }
    const auto entry = c.CaptureConsumer(Worker(0x8234EA1C), kHead, c.CaptureLeases());
    const auto finish = c.FinishConsumer(entry, true, c.CaptureLeases());
    Check(entry.entry_invalidated && !entry.entry_leases_unchanged && entry.held_entry_valid_mask == 59 &&
          entry.held_entry_observed_mask == 63 && entry.held_entry_fresh_mask == 63,
          "known stale held lease at entry identifies the exact allocator family");
    Check(finish.held_entry == finish.held_finish && !finish.held_binding_changed_mask &&
          !finish.held_generation_changed_mask && finish.held_finish_valid_mask == 59 &&
          !finish.finish_leases_unchanged && finish.invalidated,
          "unchanged entry-to-finish state does not blame this consumer for an earlier stale lease");
  }
}
void UnknownReadAndUnknownHeldSlotStayDistinct() {
  Census c; Ready(c);
  auto fresh = c.CaptureLeases(); fresh[3].known = false;
  const auto entry = c.CaptureConsumer(Worker(0x8234EA1C), kHead, fresh);
  const auto finish = c.FinishConsumer(entry, true, c.CaptureLeases());
  Check(entry.held_entry_observed_mask == 63 && entry.held_entry_fresh_mask == 55 &&
        entry.held_entry_valid_mask == 55 && entry.entry_invalidated && !entry.entry_leases_unchanged,
        "failed checked witness is distinct from known model epoch at original held slot");
  Check(finish.held_finish_valid_mask == 63 && finish.finish_leases_unchanged &&
        !finish.leases_unchanged && finish.invalidated && !finish.held_generation_changed_mask &&
        !finish.held_binding_changed_mask,
        "fresh finish cannot revive entry read uncertainty or invent intervening mutation");
  Census unknown; PublishSnapshot(unknown); PublishList(unknown); Bind(unknown); Adopt(unknown); Take(unknown);
  const auto noheld = unknown.CaptureConsumer(Worker(0x8234EA1C), kHead, unknown.CaptureLeases());
  Check(noheld.held_entry_fresh_mask == 63 && !noheld.held_entry_observed_mask &&
        !noheld.held_entry_valid_mask && noheld.held_entry[0].allocator == Arena(0) &&
        !noheld.held_entry[0].known && !noheld.held_entry[0].generation,
        "known current allocator cannot turn an unknown original slot-zero placeholder into a held observation");
  const auto noheld_finish = unknown.FinishConsumer(noheld, true, unknown.CaptureLeases());
  Check(!noheld_finish.held_finish_observed_mask && noheld_finish.held_finish_fresh_mask == 63 &&
        !noheld_finish.held_generation_changed_mask && !noheld_finish.held_binding_changed_mask,
        "unknown held association has no comparable change masks even across normal return");
  for (const auto slot : {kMaxSlots, UINT32_MAX}) {
    Census bounded; Bind(bounded); PublishSnapshot(bounded);
    auto bad = bounded.CaptureLeases(); bad[1].slot = slot;
    const auto publication = bounded.ListPublishBegin(Main(), kHead, bad);
    Check(bounded.ListPublishCommit(publication), "raw list retains malformed held index without association");
    Adopt(bounded); Take(bounded);
    const auto value = bounded.CaptureConsumer(Worker(0x8234EA1C), kHead, bounded.CaptureLeases());
    Check(value.held_entry[1].slot == slot && !value.held_entry[1].known &&
          !value.held_entry[1].generation && value.held_entry_observed_mask == 61 &&
          value.held_entry_fresh_mask == 63 && value.held_entry_valid_mask == 61,
          "out-of-range held indices remain raw placeholders without indexing the fixed epoch array");
  }
}
void FailedFinishNeverReturnsForgedPhaseDiagnostics() {
  Census c; Ready(c);
  const auto entry = c.CaptureConsumer(Worker(0x8234EA1C), kHead, c.CaptureLeases());
  auto forged = entry;
  forged.held_finish = entry.held_entry;
  forged.held_finish_observed_mask = forged.held_finish_fresh_mask = forged.held_finish_valid_mask = 63;
  forged.held_generation_changed_mask = forged.held_binding_changed_mask = 63;
  forged.finish_leases_unchanged = true;
  const auto failed = c.FinishConsumer(forged, true, c.CaptureLeases());
  Check(failed.invalidated && !failed.normal_return && !failed.held_finish_observed_mask &&
        !failed.held_finish_fresh_mask && !failed.held_finish_valid_mask &&
        !failed.held_generation_changed_mask && !failed.held_binding_changed_mask &&
        !failed.finish_leases_unchanged && failed.held_finish == LeaseSet{},
        "mismatched exact DTO has no finish observation, even if forged masks claimed one");
  Check(c.FinishConsumer(entry, true, c.CaptureLeases()).invalidated,
        "new diagnostic fields participate in exact immutable consumer token equality");
}
} // namespace
int main() {
  SeparateTransfersAndLiteralConsumer();
  SupersessionDuplicateAdoptionAndDifferentOrigins();
  PartialTransfersNeverReviveOldDestination();
  UnknownChannelsCanRecoverOnlyWithNewTokens();
  LateAbortInvalidatesDescendantsNotNewerPublication();
  NestedTransactionsRetirePendingAuthority();
  PerSlotReuseIsNotWholeArenaInvalidation();
  IncarnationAliasMissingRotationAndMetadataChanges();
  StalePrepublicationLeaseIsNeverPromoted();
  ConsumerExactnessUnwindDiscardAndConcurrentReuse();
  ThreadOwnerScopeAndGlobalCapacityNeverRecover();
  EmptyAndUntrackedSourcesAreNotInvented();
  HeldSlotDiagnosticsSeparateEntryFromFinish();
  AlreadyInvalidEntryIsNotDuringConsumerChange();
  UnknownReadAndUnknownHeldSlotStayDistinct();
  FailedFinishNeverReturnsForgedPhaseDiagnostics();
  std::cout << "render_handoff_census: PASS\n";
}
