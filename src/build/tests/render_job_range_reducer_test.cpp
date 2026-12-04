#include "render_handoff_capture_reducer.h"
#include "render_handoff_capture_journal.h"
#include <cstdlib>
#include <iostream>
#include <memory>

namespace {
using namespace thps8::render_handoff;
using namespace thps8::render_handoff::capture;
namespace job = thps8::render_job_range;
constexpr std::uint32_t kManager = 0x827EB030;
constexpr std::uint32_t kCursor = 0x93000000, kJob = kCursor + 16, kEnd = kJob + 320;
constexpr std::uint32_t Arena(unsigned i) { return 0x91000000 + i * 0x1000; }
void Check(bool value, const char* reason) {
  if (!value) { std::cerr << "render_job_range_reducer: " << reason << '\n'; std::exit(1); }
}
AllocatorSet Words() {
  AllocatorSet words;
  for (unsigned i = 0; i < words.size(); ++i) words[i] = {Arena(i), 2, 0};
  return words;
}
RawRecord Scope(Kind kind, std::uint64_t invocation = 1, bool selected = true) {
  const bool main = kind == Kind::Snapshot || kind == Kind::List;
  RawRecord r; r.key = {main ? 1u : 2u, kind, invocation};
  r.thread = main ? 10 : 20; r.capture_logger = main ? 101 : 202;
  r.main = main ? MainOrigin{10, 2, 2, 0x90000000} : MainOrigin{};
  r.caller = kind == Kind::Snapshot ? 0x8222AAF0 : kind == Kind::List ? 0x823603BC :
             kind == Kind::Adoption ? 0x8234E038 : kind == Kind::Take ? 0x8234E150 :
             kind == Kind::Discard ? 0x8234E44C : 0x8234EA1C;
  r.entry_sp = main ? 0x70002000 : 0x70003000; r.head = kJob;
  r.entry_valid = r.readable = r.seam_valid = r.owner_live = true;
  r.literal_normal_return = r.return_abi_valid = true; r.selected = selected;
  r.allocators = Words(); r.host_csr = 0x1F80; r.guest_csr = 0x820;
  return r;
}
RawRecord Build(std::uint64_t invocation = 1) {
  RawRecord r;
  r.key = {1, Kind::Count, invocation}; r.thread = 10; r.capture_logger = 101;
  r.main = {10, 1, 1, 0x90000000}; r.caller = 0x8232A594; r.entry_sp = 0x70001000;
  r.head = kManager;
  // This immutable dedicated field must survive head becoming the returned job.
  r.allocators[0].address = kManager;
  r.entry_valid = r.owner_live = r.seam_valid = r.literal_normal_return = r.return_abi_valid = true;
  return r;
}
RawRecord BuildPhase(RawRecord base, RawOp op) {
  base.op = op; base.seam_sp = base.entry_sp - 144;
  if (op == RawOp::JobAllocateBegin) {
    base.address = Arena(0); base.count = 312; base.slot = 16; base.args[0] = kManager;
  } else if (op == RawOp::JobReserve) {
    base.seam_sp = base.entry_sp - 272; base.address = Arena(0); base.head = kJob;
    base.count = 320; base.slot = 0; base.args = {kCursor, kEnd, kEnd - kCursor, 0};
  } else if (op == RawOp::JobAllocateReturn || op == RawOp::JobPublish || op == RawOp::JobBuildFinish) {
    base.head = kJob; base.address = Arena(0); base.args[0] = kManager;
  }
  return base;
}
RawRecord PointerLoad(RawRecord consumer) {
  consumer.op = RawOp::JobRead; consumer.head = kJob;
  consumer.seam_sp = consumer.entry_sp - 336;
  consumer.args = {consumer.seam_sp + 112, 1, kManager, 0x827F0050};
  return consumer;
}
RawRecord Reuse(unsigned slot) {
  RawRecord r; r.op = RawOp::AllocatorReuse; r.key = {1, Kind::Count, 0};
  r.thread = 10; r.capture_logger = 101; r.address = Arena(0); r.slot = slot;
  return r;
}
RawRecord CloseWindow() {
  auto r = Build();
  r.op = RawOp::JobWindowClose; r.key.invocation = 0; r.count = job::kMaxBuilds;
  return r;
}
bool SameCounters(const Counters& a, const Counters& b) {
  return a.events == b.events && a.started == b.started && a.committed == b.committed &&
      a.aborted == b.aborted && a.snapshot_publications == b.snapshot_publications &&
      a.snapshot_adoptions == b.snapshot_adoptions && a.list_publications == b.list_publications &&
      a.list_adoptions == b.list_adoptions && a.superseded_snapshots == b.superseded_snapshots &&
      a.superseded_lists == b.superseded_lists && a.duplicate_adoptions == b.duplicate_adoptions &&
      a.discards == b.discards && a.consumer_entries == b.consumer_entries &&
      a.consumer_returns == b.consumer_returns && a.consumer_invalid == b.consumer_invalid &&
      a.allocator_reuses == b.allocator_reuses && a.allocator_invalidations == b.allocator_invalidations &&
      a.unknown == b.unknown && a.capacity_loss == b.capacity_loss;
}
struct Harness {
  std::unique_ptr<Reducer> reducer = std::make_unique<Reducer>();
  std::uint64_t ticket = 0;
  ReducedEvent Send(RawRecord r) { return reducer->Reduce(++ticket, r); }
  ReducedEvent Send(RawRecord r, RawOp op) { r.op = op; return Send(r); }
  void ReadEntry(RawRecord r) { Send(r, RawOp::ReadBegin); Send(r, RawOp::ReadEnd); }
  void Bind() {
    auto r = Scope(Kind::List);
    Send(r, RawOp::Enter); ReadEntry(r); Send(r, RawOp::Finish);
    Check(reducer->Snapshot().allocators[0].bound && !reducer->Failed(),
          "checked six-family metadata supplies real binding without inventing list transfer");
  }
  ReducedEvent Construct(RawRecord base = Build()) {
    ReducedEvent out;
    for (const auto op : {RawOp::JobBuildEnter, RawOp::JobAllocateBegin, RawOp::JobReserve,
                          RawOp::JobAllocateReturn, RawOp::JobPublish, RawOp::JobBuildFinish})
      out = Send(BuildPhase(base, op));
    return out;
  }
  void Transfer(RawRecord r) {
    Send(r, RawOp::Enter);
    if (r.key.kind == Kind::List) ReadEntry(r);
    Send(r, RawOp::Begin); Send(r, RawOp::Commit); Send(r, RawOp::Finish);
  }
  void PublishAndAdopt(bool selected = true) {
    Transfer(Scope(Kind::Snapshot, 1, selected));
    Transfer(Scope(Kind::List, 2, selected));
    Transfer(Scope(Kind::Adoption, 1, selected));
    Transfer(Scope(Kind::Take, 1, selected));
  }
  RawRecord Consumer(bool selected = true) {
    auto r = Scope(Kind::Consumer, 17, selected);
    Send(r, RawOp::Enter); ReadEntry(r); return r;
  }
};

void ActualRawAdapterHappyPathAndFinalReceipt() {
  Harness h; h.Bind();
  const auto before = h.reducer->Snapshot();
  const auto constructed = h.Construct();
  const auto after = h.reducer->Snapshot();
  Check(!h.reducer->JobFailed() && !h.reducer->Failed() && !constructed.emit && !constructed.job_emit &&
        SameCounters(before.counters, after.counters) && before.staging == after.staging &&
        before.pending_list == after.pending_list,
        "all job construction records leave existing handoff counters and transfers untouched");
  const auto& allocation = constructed.job.allocation;
  Check(allocation.producer.manager == kManager && allocation.allocator == Arena(0) &&
        allocation.reservation.returned == kJob && allocation.reservation.oldcursor == kCursor &&
        allocation.reservation.newcursor == kEnd && allocation.reservation.rounded == 320 &&
        allocation.reservation.total == 336 && allocation.range_matches && allocation.lease_matches &&
        allocation.finished && allocation.normal && !allocation.invalidated,
        "raw manager, allocator, padding and literal return/publication fields map exactly");
  h.PublishAndAdopt(); const auto consumer = h.Consumer();
  const auto before_read = h.reducer->Snapshot();
  const auto read = h.Send(PointerLoad(consumer));
  Check(read.job_emit && !read.emit && !read.job_end && read.job_reads == 1 && read.job.matched &&
        read.job.allocation.id == allocation.id && read.job.event.pointer == kJob &&
        read.job.event.consumer.key.writer == 2 && read.job.event.consumer.key.invocation == 17 &&
        read.thread == 20 && read.capture_logger == 202,
        "actual CBC0 pointer-load row retains source capture identity and exact producer range");
  Check(read.job.event.consumer.list_adoption == before_read.active_list.token.generation &&
        read.job.event.consumer.list_publication == before_read.active_list.source_generation &&
        read.job.event.consumer.list_origin == before_read.active_list.origin &&
        SameCounters(before_read.counters, h.reducer->Snapshot().counters),
        "adapter joins current exact list adoption and original consumer without handoff mutation");
  const auto finish = h.Send(consumer, RawOp::Finish);
  Check(finish.job_emit && finish.job_end && finish.job_reads == 1 && finish.emit &&
        finish.consumer.normal_return && !finish.consumer.invalidated &&
        finish.consumer.serial == read.job.event.consumer.serial && finish.sequence > read.sequence,
        "selected final receipt is separately joined to actual consumer return, not inferred by job read");
}
void JournalDeferralCannotReorderPhysicalJobStages() {
  Harness h; h.Bind();
  Journal<RawRecord, 6> journal(h.ticket + 1);
  auto enter = journal.Reserve(); auto begin = journal.Reserve(); auto reserve = journal.Reserve();
  auto returned = journal.Reserve(); auto published = journal.Reserve(); auto finished = journal.Reserve();
  Check(journal.Publish(std::move(finished), BuildPhase(Build(), RawOp::JobBuildFinish)) &&
        journal.Publish(std::move(published), BuildPhase(Build(), RawOp::JobPublish)) &&
        journal.Publish(std::move(returned), BuildPhase(Build(), RawOp::JobAllocateReturn)),
        "publish tail records first without exposing them past a journal gap");
  ReducedEvent last;
  auto reduce = [&](std::uint64_t ticket, const RawRecord& r) noexcept {
    last = h.reducer->Reduce(ticket, r); h.ticket = ticket;
  };
  Check(journal.TryDrain(6, reduce).stop == DrainStop::Gap && !h.reducer->JobFailed(),
        "deferred publication cannot make an orphan finish hit the model");
  Check(journal.Publish(std::move(reserve), BuildPhase(Build(), RawOp::JobReserve)) &&
        journal.Publish(std::move(begin), BuildPhase(Build(), RawOp::JobAllocateBegin)) &&
        journal.Publish(std::move(enter), BuildPhase(Build(), RawOp::JobBuildEnter)), "fill earlier immutable records");
  Check(journal.TryDrain(6, reduce).consumed == 6 && !h.reducer->JobFailed() &&
        last.job.allocation.range_matches && last.job.allocation.finished,
        "shared ordered adapter resolves exact reserve and return after delayed publication");
}
void SelectionChangesOnlyIndependentRows() {
  Harness selected; selected.Bind(); selected.Construct(); selected.PublishAndAdopt(true);
  auto selected_consumer = selected.Consumer(true);
  auto yes = selected.Send(PointerLoad(selected_consumer));
  auto yes_end = selected.Send(selected_consumer, RawOp::Finish);
  Harness unselected; unselected.Bind(); unselected.Construct(); unselected.PublishAndAdopt(false);
  auto unselected_consumer = unselected.Consumer(false);
  auto no = unselected.Send(PointerLoad(unselected_consumer));
  auto no_end = unselected.Send(unselected_consumer, RawOp::Finish);
  Check(yes.job.matched && no.job.matched && yes.job_emit && !no.job_emit &&
        yes_end.job_end && !no_end.job_end && !no_end.job_emit && no_end.job_reads == 1,
        "unsampled actual reads still reduce, but independent read/end rows follow original scope selection");
  Check(SameCounters(selected.reducer->Snapshot().counters, unselected.reducer->Snapshot().counters) &&
        yes.job.counters.reads == no.job.counters.reads && yes.job.counters.matches == no.job.counters.matches,
        "row selection alters neither handoff nor job evidence counters");
}
void OriginalHeldGenerationCanChangeAfterReadOrBeforeRead() {
  for (unsigned mode = 0; mode < 3; ++mode) {
    Harness h; h.Bind(); h.Construct(); h.PublishAndAdopt(); auto consumer = h.Consumer(false);
    h.Send(Reuse(1));
    if (mode == 1) h.Send(Reuse(0));
    const auto read = h.Send(PointerLoad(consumer));
    Check(read.job.candidate_known && read.job.read_lease.slot == 0 && read.job.matched == (mode != 1),
          "actual family mutation only censors held slot on return to its observed epoch, not other selected slot");
    if (mode == 2) h.Send(Reuse(0));
    const auto finish = h.Send(consumer, RawOp::Finish);
    Check(finish.consumer.invalidated == (mode != 0) && finish.consumer.normal_return &&
          finish.consumer.held_generation_changed_mask == (mode != 0 ? 1u : 0u),
          "canonical final consumer remains distinct from earlier range-read observation");
    Check(finish.retained_invalid_consumer == (mode != 0) && !finish.job_emit && !finish.job_end &&
          !h.reducer->JobFailed() && !h.reducer->Failed(),
          "all-invalid handoff output retention stays unchanged while unselected job rows remain suppressed");
  }
}
void SideModelFaultsDoNotPoisonHandoff() {
  for (unsigned failure = 0; failure < 4; ++failure) {
    Harness h; h.Bind(); const auto before = h.reducer->Snapshot().counters;
    auto raw = Build(); h.Send(BuildPhase(raw, RawOp::JobBuildEnter));
    if (failure == 0) { raw.allocators[0].address += 4; h.Send(BuildPhase(raw, RawOp::JobAllocateBegin)); }
    if (failure == 1) h.Send(BuildPhase(raw, RawOp::JobPublish));
    if (failure == 2) { h.Send(BuildPhase(raw, RawOp::JobAllocateBegin)); h.Send(BuildPhase(raw, RawOp::JobAllocateBegin)); }
    if (failure == 3) { raw.caller ^= 4; h.Send(BuildPhase(raw, RawOp::JobAllocateBegin)); }
    Check(h.reducer->JobFailed() && !h.reducer->Failed() && SameCounters(before, h.reducer->Snapshot().counters),
          "job manager/phase/duplicate/caller loss retires only side model, not healthy handoff semantics");
    h.PublishAndAdopt(); auto consumer = h.Consumer();
    const auto discarded_job = h.Send(PointerLoad(consumer));
    const auto finish = h.Send(consumer, RawOp::Finish);
    Check(!discarded_job.job_emit && finish.consumer.normal_return && !finish.consumer.invalidated &&
          !h.reducer->Failed(), "handoff consumer still completes after permanent side-model failure");
  }
  Harness origin; origin.Bind(); auto wrong_origin = Build(); ++wrong_origin.main.thread;
  origin.Send(BuildPhase(wrong_origin, RawOp::JobBuildEnter));
  Check(origin.reducer->JobFailed() && !origin.reducer->Failed(),
        "copied Main-origin thread mismatch is isolated from intact shared raw writer identity");
}
void MissingManagerAndUnknownRangesRemainObservable() {
  Harness missing; missing.Bind(); auto raw = Build(); raw.allocators[0].address = 0;
  const auto constructed = missing.Construct(raw);
  Check(constructed.job.allocation.producer.manager == 0 && constructed.job.allocation.invalidated &&
        !missing.reducer->JobFailed(), "missing immutable manager censors producer instead of inventing manager from job head");
  missing.PublishAndAdopt(); const auto consumer = missing.Consumer();
  const auto read = missing.Send(PointerLoad(consumer));
  Check(read.job_emit && read.job.candidate_known && read.job.unknown && !read.job.matched,
        "raw invalid producer remains diagnosable through a current range candidate");
  Harness absent; absent.Bind(); absent.PublishAndAdopt(); const auto unknown_consumer = absent.Consumer();
  const auto unknown = absent.Send(PointerLoad(unknown_consumer));
  Check(unknown.job_emit && unknown.job.unknown && !unknown.job.candidate_known &&
        !unknown.job.address_candidates && !absent.reducer->JobFailed(),
        "actual pointer load without observed allocation is explicit unknown, not fabricated historical join");
  const auto finish = absent.Send(unknown_consumer, RawOp::Finish);
  Check(finish.job_end && finish.consumer.normal_return && !finish.consumer.invalidated,
        "unknown job range does not mutate existing consumer validity");
}
void ChangedListAndConsumerScopeCannotBorrowOldToken() {
  Harness h; h.Bind(); h.Construct(); h.PublishAndAdopt(); const auto consumer = h.Consumer();
  auto discard = Scope(Kind::Discard);
  h.Send(discard, RawOp::Enter); h.Send(discard, RawOp::Finish);
  const auto read = h.Send(PointerLoad(consumer));
  Check(read.job.candidate_known && !read.job.consumer_current && !read.job.matched &&
        !read.job.event.consumer.list_current,
        "captured consumer list token is compared with current active list, not merely cached entry flags");
  const auto finish = h.Send(consumer, RawOp::Finish);
  Check(finish.consumer.normal_return && finish.consumer.invalidated && !finish.consumer.list_unchanged,
        "existing canonical list invalidation remains visible at final consumer receipt");
  for (unsigned mismatch = 0; mismatch < 3; ++mismatch) {
    Harness wrong; wrong.Bind(); wrong.Construct(); wrong.PublishAndAdopt(); auto active = wrong.Consumer();
    auto forged = PointerLoad(active);
    if (mismatch == 0) ++forged.key.invocation;
    if (mismatch == 1) forged.entry_sp += 16;
    if (mismatch == 2) forged.caller ^= 4;
    wrong.Send(forged);
    Check(wrong.reducer->JobFailed() && !wrong.reducer->Failed(),
          "job read cannot borrow another consumer invocation/frame/caller");
    Check(wrong.Send(active, RawOp::Finish).consumer.normal_return,
          "side scope mismatch leaves exact original handoff consumer finish available");
  }
}
void MissingAndUnwoundBuildsNeverUpgradeThroughAdapter() {
  for (bool unwind : {false, true}) {
    Harness h; h.Bind(); const auto base = Build();
    h.Send(BuildPhase(base, RawOp::JobBuildEnter));
    h.Send(BuildPhase(base, RawOp::JobAllocateBegin));
    if (unwind) h.Send(BuildPhase(base, RawOp::JobReserve));
    h.Send(BuildPhase(base, RawOp::JobAllocateReturn));
    h.Send(BuildPhase(base, RawOp::JobPublish));
    auto end = BuildPhase(base, RawOp::JobBuildFinish);
    end.literal_normal_return = end.return_abi_valid = !unwind;
    const auto constructed = h.Send(end);
    Check(constructed.job.allocation.invalidated && constructed.job.allocation.missing == !unwind &&
          constructed.job.allocation.normal == !unwind && !h.reducer->JobFailed(),
          "partial reservation witness and later unwind remain distinct local construction censors");
    h.PublishAndAdopt(); const auto consumer = h.Consumer();
    const auto read = h.Send(PointerLoad(consumer));
    Check(read.job_emit && read.job.unknown && !read.job.matched &&
          read.job.candidate_known == unwind && read.job.address_candidates == 1,
          "actual job-pointer load cannot fill missing reservation or upgrade unwound producer provenance");
    const auto finish = h.Send(consumer, RawOp::Finish);
    Check(finish.consumer.normal_return && !finish.consumer.invalidated && !h.reducer->Failed(),
          "local job provenance censor does not alter established handoff consumer semantics");
  }
}
void GlobalWriterAndTransportLossRemainGlobal() {
  for (bool logger : {false, true}) {
    Harness h; h.Bind(); auto r = BuildPhase(Build(), RawOp::JobBuildEnter);
    if (logger) ++r.capture_logger; else ++r.thread;
    h.Send(r);
    Check(h.reducer->Failed() && h.reducer->JobFailed(),
          "job routing never weakens shared immutable writer/thread/logger authority");
  }
  Harness h; h.Bind();
  auto r = BuildPhase(Build(), RawOp::JobBuildEnter);
  const auto gap = h.reducer->Reduce(h.ticket + 2, r);
  Check(gap.poisoned && h.reducer->Failed() && h.reducer->JobFailed(),
        "shared capture-ticket gap permanently seals both models");
}
void OrderedCloseStillOwesSelectedAndUnselectedReturns() {
  // Canonical Census permits only one live consumer. Exercise both selection
  // paths separately rather than inventing concurrent consumer authority.
  for (bool selected : {false, true}) {
    Harness h; h.Bind(); h.Construct(); h.PublishAndAdopt();
    const auto consumer = h.Consumer(selected);
    const auto read = h.Send(PointerLoad(consumer));
    const auto before = h.reducer->Snapshot().counters;
    const auto close = h.Send(CloseWindow());
    Check(read.job.matched && close.job_close && !close.job_drained &&
          close.job_close_summary.closed && !close.job_close_summary.poisoned &&
          close.job_window.pending_mask == 2 &&
          close.job_window.pending_selected_mask == (selected ? 2u : 0u) &&
          close.job_window.pending_invocations[1] == consumer.key.invocation &&
          !close.job_window.drain_ticket,
          "ordered close retains exact selected or unsampled consumer return obligation");
    Check(close.job_window.admitted_builds == job::kMaxBuilds &&
          close.job_close_summary.counters.builds == 1 &&
          close.job_close_summary.counters.reads == 1 &&
          close.job_window.selected_reads == (selected ? 1u : 0u) &&
          close.job_window.selected_consumers == (selected ? 1u : 0u) &&
          !close.job_window.selected_ends,
          "synthetic admission deficit stays explicit, never inventing observed builds or a qualified complete prefix");
    const auto late = h.Send(PointerLoad(consumer));
    Check(!late.job_emit && !late.job_end && !late.job.matched && !late.job_reads &&
          SameCounters(before, h.reducer->Snapshot().counters),
          "queued post-close pointer load cannot extend range evidence or mutate handoff");
    const auto finish = h.Send(consumer, RawOp::Finish);
    Check(finish.job_drained && finish.job_end == selected && finish.job_emit == selected &&
          finish.job_reads == 1 && finish.job_window.drained &&
          finish.job_window.close_ticket == close.sequence &&
          finish.job_window.drain_ticket == finish.sequence &&
          !finish.job_window.pending_mask && !finish.job_window.pending_selected_mask &&
          !finish.job_window.pending_invocations[1] && finish.job_window.ignored_after_close == 1 &&
          finish.job_window.selected_ends == (selected ? 1u : 0u),
          "last original Finish emits drained control even when its ordinary job End is unselected");
    Check(finish.consumer.normal_return && !finish.consumer.invalidated &&
          finish.job_close_summary.ticket == close.sequence &&
          finish.job_close_summary.counters.reads == 1 &&
          !h.reducer->Failed() && !h.reducer->JobFailed(),
          "canonical completion and frozen close snapshot remain separate from later ignored read");
  }
}
void NoReadConsumersDoNotDelayOrReopenClosedWindow() {
  Harness h; h.Bind(); h.Construct(); h.PublishAndAdopt();
  auto consumer = h.Consumer();
  const auto before = h.reducer->Snapshot().counters;
  const auto close = h.Send(CloseWindow());
  Check(close.job_close && close.job_drained && close.job_window.drained &&
        close.job_window.close_ticket == close.sequence && close.job_window.drain_ticket == close.sequence &&
        !close.job_window.pending_mask && !close.job_window.selected_consumers &&
        !close.job_close_summary.counters.reads && SameCounters(before, h.reducer->Snapshot().counters),
        "live consumer without admitted pointer loads allows same-ticket close and drain");
  const auto ignored = h.Send(PointerLoad(consumer));
  const auto finish = h.Send(consumer, RawOp::Finish);
  Check(!ignored.job_emit && !finish.job_emit && !finish.job_end && !finish.job_drained &&
        !finish.job_reads && finish.consumer.normal_return && !finish.consumer.invalidated,
        "post-close read cannot create an End obligation in already-live consumer");
  ++consumer.key.invocation;
  h.Send(consumer, RawOp::Enter); h.ReadEntry(consumer);
  h.Send(PointerLoad(consumer));
  const auto next_finish = h.Send(consumer, RawOp::Finish);
  Check(!next_finish.job_emit && !next_finish.job_drained && !next_finish.job_reads &&
        next_finish.job_window.drain_ticket == close.sequence &&
        next_finish.job_window.ignored_after_close == 2 &&
        !next_finish.job_window.selected_reads && !next_finish.job_window.selected_ends &&
        next_finish.consumer.normal_return && !h.reducer->JobFailed() && !h.reducer->Failed(),
        "new post-close consumer still completes canonical handoff but never reopens range capture");
}
void HeldCloseJournalTicketKeepsBothSidesOrdered() {
  Harness h; h.Bind(); h.Construct(); h.PublishAndAdopt();
  const auto consumer = h.Consumer(false);
  Journal<RawRecord, 3> journal(h.ticket + 1);
  auto early = journal.Reserve(); auto close = journal.Reserve(); auto late = journal.Reserve();
  Check(journal.Publish(std::move(early), PointerLoad(consumer)) &&
        journal.Publish(std::move(late), PointerLoad(consumer)), "publish both sides of held close marker");
  unsigned reads = 0, closes = 0;
  auto reduce = [&](std::uint64_t ticket, const RawRecord& r) noexcept {
    const auto out = h.reducer->Reduce(ticket, r); h.ticket = ticket;
    if (out.job.matched) ++reads;
    if (out.job_close) ++closes;
  };
  const auto prefix = journal.TryDrain(3, reduce);
  Check(prefix.consumed == 1 && prefix.stop == DrainStop::Gap && reads == 1 && !closes,
        "later published raw read cannot cross an unpublished reserved close");
  Check(journal.Publish(std::move(close), CloseWindow()), "publish previously reserved close without abandoning ticket");
  Check(journal.TryDrain(3, reduce).consumed == 2 && reads == 1 && closes == 1,
        "close consumes its ordered ticket before ignoring ready suffix read");
  const auto finish = h.Send(consumer, RawOp::Finish);
  Check(finish.job_drained && !finish.job_emit && finish.job_reads == 1 &&
        finish.job_close_summary.counters.reads == 1 &&
        finish.job_window.ignored_after_close == 1 && !h.reducer->JobFailed() && !h.reducer->Failed(),
        "deferred close still owes unsampled prefix return without absorbing suffix evidence");
}
void CloseFaultsRemainSideLossAndNeverFabricateDrain() {
  for (unsigned fault = 0; fault < 4; ++fault) {
    Harness h; h.Bind(); const auto before = h.reducer->Snapshot().counters;
    auto close = CloseWindow();
    if (fault == 0) --close.count;
    if (fault == 1) close.owner_live = false;
    if (fault == 2) close.entry_sp += 4;
    if (fault == 3) h.Send(close);
    const auto rejected = h.Send(close);
    Check(h.reducer->JobFailed() && !h.reducer->Failed() && !rejected.job_close &&
          !rejected.job_drained && SameCounters(before, h.reducer->Snapshot().counters),
          "invalid or duplicate close poisons only job model, not old handoff, and grants no receipt");
  }
  Harness lost; lost.Bind(); lost.Construct(); lost.PublishAndAdopt();
  auto consumer = lost.Consumer(); lost.Send(PointerLoad(consumer)); lost.Send(CloseWindow());
  ++consumer.key.invocation;
  const auto wrong_finish = lost.Send(consumer, RawOp::Finish);
  Check(lost.reducer->Failed() && lost.reducer->JobFailed() && !wrong_finish.job_drained,
        "wrong original Finish identity is shared loss, never synthetic discharge of close obligation");
}
} // namespace
int main() {
  ActualRawAdapterHappyPathAndFinalReceipt();
  JournalDeferralCannotReorderPhysicalJobStages();
  SelectionChangesOnlyIndependentRows();
  OriginalHeldGenerationCanChangeAfterReadOrBeforeRead();
  SideModelFaultsDoNotPoisonHandoff();
  MissingManagerAndUnknownRangesRemainObservable();
  ChangedListAndConsumerScopeCannotBorrowOldToken();
  MissingAndUnwoundBuildsNeverUpgradeThroughAdapter();
  GlobalWriterAndTransportLossRemainGlobal();
  OrderedCloseStillOwesSelectedAndUnselectedReturns();
  NoReadConsumersDoNotDelayOrReopenClosedWindow();
  HeldCloseJournalTicketKeepsBothSidesOrdered();
  CloseFaultsRemainSideLossAndNeverFabricateDrain();
  std::cout << "render_job_range_reducer: 13 scenario groups passed\n";
}
