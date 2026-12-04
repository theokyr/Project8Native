#include "viewport_registry_membership_prebind_v59.h"

#include <array>
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <thread>

namespace {
using namespace thps8::viewport_registry_membership_v59;
void Check(bool value, const char *message) {
  if (!value) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
BatchAdmission Replay(void *context,
                      std::span<const InsertionInput> batch) noexcept {
  return static_cast<Ingress *>(context)->AdmitInsertions(batch);
}

void TestAtomicReplayAndSynchronization() {
  Prebind prebind;
  const std::array first{InsertionInput{1, 11, 80, true},
                         InsertionInput{2, 12, 80, true}};
  Check(prebind.Buffer(first).count == 2, "batch retained");
  Ingress ingress(8, 80);
  prebind.BindAndReplay(&ingress, Replay);
  prebind.BindAndReplay(&ingress, Replay);
  const auto c = prebind.SnapshotCounters();
  Check(c.observed == 2 && c.retained == 2 && c.replayed == 2 &&
            c.pending == 0 && c.bound && c.closed && c.clean,
        "bind replay is synchronized and idempotent");
  Check(ingress.SnapshotCounters().admitted == 2,
        "batch replay admitted exactly once");
  Check(prebind.Buffer(first).status == PrebindStatus::Closed &&
            !prebind.SnapshotCounters().clean,
        "post-bind buffer explicitly rejected");
}

void TestBatchAtomicityFailureAndClose() {
  Prebind prebind;
  const std::array invalid{InsertionInput{1, 2, 50, true},
                           InsertionInput{3, 2, 50, true}};
  Check(prebind.Buffer(invalid).status == PrebindStatus::Invalid &&
            prebind.SnapshotCounters().pending == 0,
        "invalid batch has no prefix retention");
  const std::array good{InsertionInput{4, 5, 50, true}};
  Check(prebind.Buffer(good).status == PrebindStatus::Buffered,
        "valid replay candidate retained");
  prebind.BindAndReplay(nullptr, nullptr);
  const auto failed = prebind.SnapshotCounters();
  Check(failed.replay_failures == 1 && failed.pending == 0 &&
            failed.equations && !failed.clean,
        "failed replay conserved explicitly");
  Prebind shutdown;
  Check(shutdown.Buffer(good).status == PrebindStatus::Buffered,
        "shutdown candidate retained");
  shutdown.Close(); shutdown.Close();
  Check(shutdown.SnapshotCounters().shutdown_discards == 1 &&
            shutdown.SnapshotCounters().pending == 0,
        "close partitions retained observations");
}

struct ReentrantContext {
  Prebind *prebind = nullptr;
  Ingress *ingress = nullptr;
  std::atomic<bool> entered = false;
  std::atomic<bool> release = false;
};
BatchAdmission ReentrantReplay(
    void *opaque, std::span<const InsertionInput> batch) noexcept {
  auto &context = *static_cast<ReentrantContext *>(opaque);
  const auto during = context.prebind->SnapshotCounters();
  if (during.replay_in_flight != batch.size() || !during.equations)
    return {.status = AdmissionStatus::Invalid};
  context.prebind->Close();
  context.entered.store(true, std::memory_order_release);
  while (!context.release.load(std::memory_order_acquire))
    std::this_thread::yield();
  return context.ingress->AdmitInsertions(batch);
}

void TestReentrantReplayAndConcurrentClosure() {
  Prebind prebind;
  const std::array input{InsertionInput{7, 8, 90, true}};
  Check(prebind.Buffer(input).status == PrebindStatus::Buffered,
        "reentrant candidate retained");
  Ingress ingress(9, 90);
  ReentrantContext context{&prebind, &ingress};
  std::thread replay([&] { prebind.BindAndReplay(&context, ReentrantReplay); });
  while (!context.entered.load(std::memory_order_acquire))
    std::this_thread::yield();
  Check(prebind.Buffer(input).status == PrebindStatus::Closed,
        "concurrent buffer observes closed binding");
  prebind.Close();
  context.release.store(true, std::memory_order_release);
  replay.join();
  const auto c = prebind.SnapshotCounters();
  Check(c.observed == 2 && c.retained == 1 && c.replayed == 1 &&
            c.replay_in_flight == 0 && c.rejected_closed == 1 &&
            c.pending == 0 && c.equations && !c.clean,
        "reentrant replay and concurrent rejection reconcile exactly");
  Check(ingress.SnapshotCounters().admitted == 1,
        "reentrant callback admitted once outside prebind lock");
}

void TestAllocatorAuthorizationIsNeverReplayed() {
  Ingress ingress(9, 90);
  const std::array first{InsertionInput{1, 11, 90, true}};
  const std::array removed{CollectorRemovalInput{1, 11, 90, true}};
  Check(ingress.AdmitInsertions(first).status == AdmissionStatus::Accepted &&
            ingress.AdmitRemovals(removed).status == AdmissionStatus::Accepted,
        "replay fixture establishes owner tombstone");
  Prebind prebind;
  const std::array authorized{
      InsertionInput{2, 11, 90, true, 0, false, true}};
  Check(prebind.Buffer(authorized).status == PrebindStatus::Buffered,
        "synchronous-only authority is accepted only as ordinary envelope");
  prebind.BindAndReplay(&ingress, Replay);
  const auto prebind_counters = prebind.SnapshotCounters();
  const auto ingress_counters = ingress.SnapshotCounters();
  Check(prebind_counters.replay_failures == 1 &&
            ingress_counters.allocator_owner_restart_admitted == 0 &&
            ingress_counters.insertion_rejected_reuse == 1,
        "buffering strips allocator authority before owner-only replay");
}

struct TupleReplayContext {
  Ingress *ingress = nullptr;
  InsertionInput replayed{};
};

BatchAdmission CaptureTupleReplay(
    void *opaque, std::span<const InsertionInput> batch) noexcept {
  auto &context = *static_cast<TupleReplayContext *>(opaque);
  if (batch.size() == 1) context.replayed = batch.front();
  return context.ingress->AdmitInsertions(batch);
}

void TestDiagnosticTupleSurvivesReplayWhileAuthorityDoesNot() {
  using namespace thps8::viewport_registry_generation_tuple_v67;
  Prebind prebind;
  Ingress ingress(9, 90);
  const OpaqueDescriptorTuple tuple{0, 0x1010, 0x1414};
  const std::array input{InsertionInput{
      .node = 7,
      .owner = 8,
      .producer = 90,
      .complete = true,
      .allocator_owner_restart_authorized = true,
      .generation_tuple = tuple,
      .tuple_status = ProducerTupleStatus::Complete}};
  Check(prebind.Buffer(input).status == PrebindStatus::Buffered,
        "tuple-bearing input retained");
  TupleReplayContext context{&ingress};
  prebind.BindAndReplay(&context, CaptureTupleReplay);
  Check(context.replayed.generation_tuple == tuple &&
            context.replayed.tuple_status == ProducerTupleStatus::Complete,
        "diagnostic tuple survives prebind round trip");
  Check(!context.replayed.allocator_owner_restart_authorized,
        "allocator authority remains stripped on replay");
  const auto census = ingress.SnapshotGenerationTupleCensus();
  Check(census.insertion_complete == 1 && census.insertion_zero_masks[1] == 1,
        "replayed tuple reaches owner-bound census");
}

void TestEveryProducerStatusSurvivesReplayAndCountsOnlyThere() {
  using namespace thps8::viewport_registry_generation_tuple_v67;
  Prebind prebind;
  std::array<InsertionInput,
             static_cast<std::size_t>(ProducerTupleStatus::Count)> inputs{};
  for (std::size_t i = 0; i < inputs.size(); ++i) {
    inputs[i] = {.node = 100 + i, .owner = 1000 + i, .producer = 90,
                 .complete = true,
                 .allocator_owner_restart_authorized = true,
                 .tuple_status = static_cast<ProducerTupleStatus>(i)};
  }
  Check(prebind.Buffer(inputs).status == PrebindStatus::Buffered,
        "all producer statuses buffer without entering owner census");
  Ingress ingress(9, 90);
  auto before = ingress.SnapshotGenerationTupleCensus();
  Check(before.insertion_complete == 0 &&
            before.insertion_producer_statuses[0] == 0,
        "prebind retention alone contributes no V68 status counts");
  prebind.BindAndReplay(&ingress, Replay);
  const auto census = ingress.SnapshotGenerationTupleCensus();
  for (std::size_t i = 0; i < inputs.size(); ++i)
    Check(census.insertion_producer_statuses[i] == 1,
          "each replayed producer status reaches its exact V68 bucket");
  Check(census.insertion_complete == 1 && census.insertion_incomplete == 5 &&
            census.insertion_producer_status_invalid == 0 &&
            census.status_equations && census.status_valid,
        "replayed V68 producer partitions bind to V67 totals");
  Check(ingress.SnapshotCounters().admitted == inputs.size(),
        "prebind strips every replay authorization before admission");
}
}  // namespace

int main() {
  TestAtomicReplayAndSynchronization();
  TestBatchAtomicityFailureAndClose();
  TestReentrantReplayAndConcurrentClosure();
  TestAllocatorAuthorizationIsNeverReplayed();
  TestDiagnosticTupleSurvivesReplayWhileAuthorityDoesNot();
  TestEveryProducerStatusSurvivesReplayAndCountsOnlyThere();
}
