#include "guest_command_queue.h"
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>
namespace {
using namespace thps8::guest;
constexpr GuestOwnerToken kOwner = 0x1234;
constexpr CommandTarget kTarget{GuestPhase::MainPostRetailBoundary,
                                GuestThread::MainXThread};
void Check(bool v, const char *m) {
  if (!v) {
    std::cerr << "FAIL: " << m << '\n';
    std::exit(1);
  }
}
CommandSubmission Submission() { return {QueryPredicate{}, 7, kTarget}; }
CommandSubmission DiagnosticSubmission() {
  return {DiagnosticCommand{}, 7, kTarget};
}
CommandSubmission PackageSubmission() {
  return {LoadPackageCommand{}, 7, kTarget};
}
GuestExecutionFrame Frame() {
  return {reinterpret_cast<void *>(0x1000), 0x82000000, true};
}
class Executor final : public GuestCommandExecutor {
public:
  bool GuestAvailable(const GuestExecutionFrame &f) const noexcept override {
    return available && f.Complete();
  }
  ExecutionResult Execute(const GuestCommand &,
                          const GuestExecutionFrame &f) override {
    ++calls;
    saw_parent = f.parent_context;
    if (fault)
      throw std::runtime_error("guest exploded");
    if (queue) {
      auto a = queue->Enqueue(Submission());
      Check(a.status == AdmissionStatus::Accepted, "reentrant enqueue");
      queue = nullptr;
    }
    if (shutdown_queue) {
      shutdown_cancelled = shutdown_queue->CancelAllForShutdown();
      shutdown_queue = nullptr;
    }
    return result;
  }
  bool available = true, fault = false;
  int calls = 0;
  void *saw_parent = nullptr;
  GuestCommandQueue *queue = nullptr;
  GuestCommandQueue *shutdown_queue = nullptr;
  std::size_t shutdown_cancelled = 0;
  ExecutionResult result{CompletionStatus::Success,
                         ExecutionMode::GuestCallFrame,
                         {},
                         PredicateResult{true}};
};
GuestCommandQueue Queue(std::size_t cap = 8) {
  return GuestCommandQueue({cap, 7, {kTarget}});
}
void CheckEquations(const QueueSnapshot &s) {
  const auto &c = s.counters;
  Check(c.admission_attempts == c.admitted + c.rejected_full +
                                    c.rejected_shutdown + c.rejected_target +
                                    c.rejected_revision +
                                    c.rejected_guest_unavailable,
        "admission equation");
  Check(c.bind_attempts ==
            c.bind_successes + c.bind_repeats + c.bind_zero + c.bind_conflicts,
        "binding status equation");
  Check(c.drain_attempts == c.drain_successes + c.drain_unbound + c.drain_zero +
                                c.drain_wrong_owner + c.drain_missing_frame +
                                c.drain_sealed,
        "drain status equation");
  Check(c.executor_attempts == c.executor_returns + c.executor_faults,
        "executor outcome equation");
  Check(c.admitted == c.completed + s.outstanding, "lifetime equation");
  Check(c.completed == c.completed_success + c.completed_rejected +
                           c.completed_cancelled + c.completed_expired +
                           c.completed_unavailable + c.completed_wrong_thread +
                           c.completed_guest_fault,
        "completion status equation");
  Check(c.completed == c.completed_mode_none +
                           c.completed_mode_guest_call_frame +
                           c.completed_mode_host_diagnostic,
        "completion execution-mode equation");
}
void TestAdmissionBindingAndAuthority() {
  auto q = Queue(1);
  Check(q.BindOwner(0) == OwnerBindStatus::ZeroOwner, "zero bind rejected");
  Check(q.BindOwner(kOwner) == OwnerBindStatus::Bound, "owner binds once");
  Check(q.BindOwner(kOwner) == OwnerBindStatus::AlreadyBound,
        "same bind idempotent");
  Check(q.BindOwner(kOwner + 1) == OwnerBindStatus::ConflictingOwner,
        "conflict rejected");
  Check(q.Enqueue(Submission()).status == AdmissionStatus::Accepted, "admit");
  Check(q.Enqueue(Submission()).status == AdmissionStatus::QueueFull,
        "bounded");
  auto stale = Submission();
  stale.revision = 6;
  Check(Queue().Enqueue(stale).status == AdmissionStatus::StaleRevision,
        "stale rejected");
  auto unsupported = Submission();
  unsupported.target.phase = GuestPhase::Presentation;
  Check(Queue().Enqueue(unsupported).status ==
            AdmissionStatus::UnsupportedTarget,
        "target rejected");
  CheckEquations(q.Snapshot());
}
void TestFailClosedDrainRetainsFifo() {
  Executor e;
  auto f = Frame();
  auto q = Queue();
  Check(q.Enqueue(Submission()).status == AdmissionStatus::Accepted,
        "retention fixture admitted");
  Check(q.Drain(kTarget, kOwner, f, e).status == DrainStatus::UnboundOwner,
        "unbound drain");
  Check(q.BindOwner(kOwner) == OwnerBindStatus::Bound,
        "retention fixture owner bound");
  Check(q.Drain(kTarget, 0, f, e).status == DrainStatus::ZeroOwner,
        "zero drain");
  Check(q.Drain(kTarget, kOwner + 1, f, e).status == DrainStatus::WrongOwner,
        "wrong owner");
  auto missing = f;
  missing.call_frame_capable = false;
  Check(q.Drain(kTarget, kOwner, missing, e).status ==
            DrainStatus::MissingExecutionFrame,
        "missing frame");
  Check(e.calls == 0 && q.Outstanding() == 1,
        "failed authority retains without execution");
  auto d = q.Drain(kTarget, kOwner, f, e);
  Check(d.status == DrainStatus::Drained && d.completed == 1,
        "authorized recovery drains");
  Check(q.TakeCompletions()[0].enqueue_sequence == 1, "head retained");
}
void TestMpscMigrationAndOrder() {
  auto q = Queue(64);
  Check(q.BindOwner(kOwner) == OwnerBindStatus::Bound,
        "migration fixture owner bound");
  std::vector<std::thread> ps;
  for (int p = 0; p < 4; ++p)
    ps.emplace_back([&] {
      for (int i = 0; i < 8; ++i)
        Check(q.Enqueue(Submission()).status == AdmissionStatus::Accepted,
              "mpsc admission");
    });
  for (auto &t : ps)
    t.join();
  Executor e;
  DrainResult d;
  std::thread migrated([&] { d = q.Drain(kTarget, kOwner, Frame(), e); });
  migrated.join();
  Check(d.completed == 32 && e.calls == 32, "same token migrates host thread");
  auto cs = q.TakeCompletions();
  for (std::size_t i = 1; i < cs.size(); ++i)
    Check(cs[i - 1].enqueue_sequence < cs[i].enqueue_sequence,
          "fifo completion");
  CheckEquations(q.Snapshot());
}
void TestOwnedStatusesAndExecutionMode() {
  auto q = Queue();
  Check(q.BindOwner(kOwner) == OwnerBindStatus::Bound,
        "status fixture owner bound");
  auto cancelled = Submission();
  cancelled.cancellation = std::make_shared<Cancellation>();
  cancelled.cancellation->Cancel();
  auto expired = Submission();
  expired.deadline = CommandClock::now();
  Check(q.Enqueue(cancelled).status == AdmissionStatus::Accepted,
        "cancelled fixture admitted");
  Check(q.Enqueue(expired).status == AdmissionStatus::Accepted,
        "expired fixture admitted");
  Executor e;
  Check(q.Drain(kTarget, kOwner, Frame(), e, CommandClock::now()).completed ==
            2,
        "queue-owned status fixtures drained");
  auto c = q.TakeCompletions();
  Check(c[0].status == CompletionStatus::Cancelled &&
            c[0].execution_mode == ExecutionMode::None &&
            c[1].status == CompletionStatus::Expired,
        "queue-owned modes none");
  Check(q.Enqueue(Submission()).status == AdmissionStatus::Accepted,
        "unavailable fixture admitted");
  e.available = false;
  Check(q.Drain(kTarget, kOwner, Frame(), e).completed == 1,
        "unavailable fixture drained");
  Check(q.TakeCompletions()[0].status == CompletionStatus::GuestUnavailable,
        "unavailable typed");
  Check(q.Enqueue(Submission()).status == AdmissionStatus::Accepted,
        "fault fixture admitted");
  e.available = true;
  e.fault = true;
  Check(q.Drain(kTarget, kOwner, Frame(), e).completed == 1,
        "fault fixture drained");
  Check(q.TakeCompletions()[0].status == CompletionStatus::GuestFault,
        "fault contained");
}
void TestDeadlineBoundary() {
  auto q = Queue();
  Check(q.BindOwner(kOwner) == OwnerBindStatus::Bound,
        "deadline fixture owner bound");
  const auto deadline =
      CommandClock::time_point{CommandClock::duration{100}};
  auto before = Submission();
  before.deadline = deadline;
  Check(q.Enqueue(std::move(before)).status == AdmissionStatus::Accepted,
        "before-deadline fixture admitted");
  Executor e;
  Check(q.Drain(kTarget, kOwner, Frame(), e,
                deadline - CommandClock::duration{1})
                .completed == 1,
        "before-deadline fixture drained");
  Check(q.TakeCompletions()[0].status == CompletionStatus::Success,
        "command remains live immediately before deadline");

  auto exact = Submission();
  exact.deadline = deadline;
  Check(q.Enqueue(std::move(exact)).status == AdmissionStatus::Accepted,
        "exact-deadline fixture admitted");
  Check(q.Drain(kTarget, kOwner, Frame(), e, deadline).completed == 1,
        "exact-deadline fixture drained");
  Check(q.TakeCompletions()[0].status == CompletionStatus::Expired &&
            e.calls == 1,
        "command expires at exact deadline without execution");
  CheckEquations(q.Snapshot());
}
void TestPredicateMustUseGuestCallFrame() {
  auto q = Queue();
  Check(q.BindOwner(kOwner) == OwnerBindStatus::Bound,
        "mode fixture owner bound");
  Executor e;
  e.result = {CompletionStatus::Success,
              ExecutionMode::HostDiagnostic,
              {},
              PredicateResult{true}};
  Check(q.Enqueue(Submission()).status == AdmissionStatus::Accepted,
        "host-mode predicate fixture admitted");
  Check(q.Drain(kTarget, kOwner, Frame(), e).completed == 1,
        "host-mode predicate fixture drained");
  auto c = q.TakeCompletions()[0];
  Check(c.status == CompletionStatus::Rejected &&
            c.execution_mode == ExecutionMode::None &&
            std::holds_alternative<std::monostate>(c.result),
        "predicate host result fails closed");
  e.result = {CompletionStatus::Success,
              ExecutionMode::GuestCallFrame,
              {},
              DiagnosticResult{true}};
  Check(q.Enqueue(Submission()).status == AdmissionStatus::Accepted,
        "wrong-result predicate fixture admitted");
  Check(q.Drain(kTarget, kOwner, Frame(), e).completed == 1,
        "wrong-result predicate fixture drained");
  c = q.TakeCompletions()[0];
  Check(c.status == CompletionStatus::Rejected &&
            c.execution_mode == ExecutionMode::None &&
            std::holds_alternative<std::monostate>(c.result),
        "predicate wrong result variant fails closed");
  e.result = {CompletionStatus::Success,
              ExecutionMode::GuestCallFrame,
              {},
              PredicateResult{true}};
  Check(q.Enqueue(Submission()).status == AdmissionStatus::Accepted,
        "guest-mode predicate fixture admitted");
  Check(q.Drain(kTarget, kOwner, Frame(), e).completed == 1,
        "guest-mode predicate fixture drained");
  c = q.TakeCompletions()[0];
  Check(c.status == CompletionStatus::Success &&
            c.execution_mode == ExecutionMode::GuestCallFrame,
        "guest call frame success explicit");
}
void TestDiagnosticMustUseHostDiagnosticResult() {
  auto q = Queue();
  Check(q.BindOwner(kOwner) == OwnerBindStatus::Bound,
        "diagnostic fixture owner bound");
  Executor e;
  e.result = {CompletionStatus::Success,
              ExecutionMode::GuestCallFrame,
              {},
              DiagnosticResult{true}};
  Check(q.Enqueue(DiagnosticSubmission()).status == AdmissionStatus::Accepted,
        "wrong-mode diagnostic fixture admitted");
  Check(q.Drain(kTarget, kOwner, Frame(), e).completed == 1,
        "wrong-mode diagnostic fixture drained");
  auto c = q.TakeCompletions()[0];
  Check(c.status == CompletionStatus::Rejected &&
            c.execution_mode == ExecutionMode::None &&
            std::holds_alternative<std::monostate>(c.result),
        "diagnostic guest-call mode fails closed");

  e.result = {CompletionStatus::Success,
              ExecutionMode::HostDiagnostic,
              {},
              PredicateResult{true}};
  Check(q.Enqueue(DiagnosticSubmission()).status == AdmissionStatus::Accepted,
        "wrong-result diagnostic fixture admitted");
  Check(q.Drain(kTarget, kOwner, Frame(), e).completed == 1,
        "wrong-result diagnostic fixture drained");
  c = q.TakeCompletions()[0];
  Check(c.status == CompletionStatus::Rejected &&
            c.execution_mode == ExecutionMode::None &&
            std::holds_alternative<std::monostate>(c.result),
        "diagnostic wrong result variant fails closed");

  e.result = {CompletionStatus::Success,
              ExecutionMode::HostDiagnostic,
              {},
              DiagnosticResult{true}};
  Check(q.Enqueue(DiagnosticSubmission()).status == AdmissionStatus::Accepted,
        "valid diagnostic fixture admitted");
  Check(q.Drain(kTarget, kOwner, Frame(), e).completed == 1,
        "valid diagnostic fixture drained");
  c = q.TakeCompletions()[0];
  Check(c.status == CompletionStatus::Success &&
            c.execution_mode == ExecutionMode::HostDiagnostic &&
            std::get<DiagnosticResult>(c.result).captured,
        "diagnostic host result succeeds explicitly");
}
void TestPackageRequiresVerifiedPointerFreeReceipt() {
  auto q = Queue();
  Check(q.BindOwner(kOwner) == OwnerBindStatus::Bound,
        "package fixture owner bound");
  Executor e;
  thps8::thp8_seed_guest::Receipt receipt;
  receipt.outcome = thps8::thp8_seed_guest::Outcome::LoadedAndVerified;
  receipt.construct_calls = receipt.add_string_calls =
      receipt.finalize_calls = 3;
  receipt.stack_restores = 1;
  receipt.load_pak_calls = receipt.registration_script_calls = 1;
  receipt.load_qb_calls = 2;
  receipt.add_checksum_calls = 2;
  receipt.verification_nodes = 6;
  receipt.verification_reads = 58;
  receipt.preload_symbols_absent = 4;
  receipt.postload_symbols_verified = 4;
  receipt.verified_panel_count = 2;
  receipt.settings_state_matches_after = 1;
  receipt.about_state_matches_after = 1;
  e.result = {CompletionStatus::Success, ExecutionMode::GuestCallFrame, {},
              receipt};
  Check(q.Enqueue(PackageSubmission()).status == AdmissionStatus::Accepted,
        "package admitted");
  Check(q.Drain(kTarget, kOwner, Frame(), e).completed == 1,
        "package drained");
  auto completion = q.TakeCompletions()[0];
  Check(completion.status == CompletionStatus::Success &&
            std::get<thps8::thp8_seed_guest::Receipt>(completion.result)
                .Success(),
        "verified package receipt accepted");

  for (const auto forged_reads : {0u, 57u}) {
    receipt.verification_reads = forged_reads;
    e.result = {CompletionStatus::Success, ExecutionMode::GuestCallFrame, {},
                receipt};
    Check(q.Enqueue(PackageSubmission()).status == AdmissionStatus::Accepted,
          "under-read forged receipt admitted to validation");
    Check(q.Drain(kTarget, kOwner, Frame(), e).completed == 1,
          "under-read forged receipt drained");
    completion = q.TakeCompletions()[0];
    Check(completion.status == CompletionStatus::Rejected &&
              std::holds_alternative<std::monostate>(completion.result),
          "zero or under-minimum forged success fails closed");
  }
  receipt.verification_reads = 58;

  receipt.verified_panel_count = 3;
  e.result = {CompletionStatus::Success, ExecutionMode::GuestCallFrame, {},
              receipt};
  Check(q.Enqueue(PackageSubmission()).status == AdmissionStatus::Accepted,
        "tampered receipt admitted to validation");
  Check(q.Drain(kTarget, kOwner, Frame(), e).completed == 1,
        "tampered receipt drained");
  completion = q.TakeCompletions()[0];
  Check(completion.status == CompletionStatus::Rejected &&
            completion.execution_mode == ExecutionMode::None &&
            std::holds_alternative<std::monostate>(completion.result),
        "tampered receipt fails closed");

  auto cancelled = PackageSubmission();
  cancelled.cancellation = std::make_shared<Cancellation>();
  cancelled.cancellation->Cancel();
  const auto calls_before_cancel = e.calls;
  Check(q.Enqueue(std::move(cancelled)).status == AdmissionStatus::Accepted,
        "cancelled package admitted");
  Check(q.Drain(kTarget, kOwner, Frame(), e).completed == 1,
        "cancelled package retired");
  completion = q.TakeCompletions()[0];
  Check(completion.status == CompletionStatus::Cancelled &&
            e.calls == calls_before_cancel,
        "cancelled package makes no guest attempt");

  e.fault = true;
  Check(q.Enqueue(PackageSubmission()).status == AdmissionStatus::Accepted,
        "faulting package admitted");
  Check(q.Drain(kTarget, kOwner, Frame(), e).completed == 1,
        "faulting package retired");
  completion = q.TakeCompletions()[0];
  Check(completion.status == CompletionStatus::GuestFault &&
            completion.execution_mode == ExecutionMode::None,
        "package adapter fault is contained");

  auto shutdown = Queue();
  Check(shutdown.Enqueue(PackageSubmission()).status ==
            AdmissionStatus::Accepted,
        "shutdown package admitted");
  Check(shutdown.CancelAllForShutdown() == 1,
        "shutdown cancels package without owner");
  completion = shutdown.TakeCompletions()[0];
  Check(completion.status == CompletionStatus::Cancelled,
        "shutdown package cancellation typed");
  CheckEquations(q.Snapshot());
  CheckEquations(shutdown.Snapshot());
}
void TestCancellationShutdownAndReentrancy() {
  auto q = Queue();
  Check(q.BindOwner(kOwner) == OwnerBindStatus::Bound,
        "reentrant fixture owner bound");
  Executor e;
  Check(q.Enqueue(Submission()).status == AdmissionStatus::Accepted,
        "reentrant fixture admitted");
  e.queue = &q;
  Check(q.Drain(kTarget, kOwner, Frame(), e).completed == 1 &&
            q.Outstanding() == 1,
        "reentrant deferred");
  Check(q.Drain(kTarget, kOwner, Frame(), e).completed == 1,
        "reentrant later drain");

  auto terminal_during_drain = Queue();
  Check(terminal_during_drain.BindOwner(kOwner) == OwnerBindStatus::Bound,
        "terminal-tail fixture owner bound");
  Check(terminal_during_drain.Enqueue(Submission()).status ==
                AdmissionStatus::Accepted &&
            terminal_during_drain.Enqueue(Submission()).status ==
                AdmissionStatus::Accepted,
        "terminal-tail fixture admitted");
  Executor terminal_executor;
  terminal_executor.shutdown_queue = &terminal_during_drain;
  const auto terminal_drain =
      terminal_during_drain.Drain(kTarget, kOwner, Frame(), terminal_executor);
  Check(terminal_drain.completed == 1 && terminal_executor.calls == 1 &&
            terminal_executor.shutdown_cancelled == 1,
        "terminal cancellation retires unexecuted cohort tail");
  const auto terminal_completions = terminal_during_drain.TakeCompletions();
  Check(terminal_completions.size() == 2 &&
            terminal_completions[0].status == CompletionStatus::Cancelled &&
            terminal_completions[1].status == CompletionStatus::Success,
        "terminal tail is cancelled without a second executor call");

  auto shutdown = Queue();
  Executor never;
  Check(shutdown.Enqueue(Submission()).status == AdmissionStatus::Accepted,
        "first shutdown fixture admitted");
  Check(shutdown.Enqueue(Submission()).status == AdmissionStatus::Accepted,
        "second shutdown fixture admitted");
  Check(shutdown.CancelAllForShutdown() == 2, "shutdown cancels all");
  Check(never.calls == 0 && shutdown.Outstanding() == 0,
        "shutdown never executes");
  auto cs = shutdown.TakeCompletions();
  Check(cs.size() == 2 && cs[0].status == CompletionStatus::Cancelled &&
            cs[1].status == CompletionStatus::Cancelled &&
            cs[0].enqueue_sequence < cs[1].enqueue_sequence,
        "shutdown fifo cancelled");
  Check(shutdown.Enqueue(Submission()).status == AdmissionStatus::ShuttingDown,
        "sealed admission");
  Check(shutdown.Drain(kTarget, kOwner, Frame(), never).status ==
            DrainStatus::Sealed,
        "sealed drain");
  auto snap = shutdown.Snapshot();
  Check(!snap.owner_bound && snap.sealed, "snapshot privacy-safe state");
  CheckEquations(snap);
}
} // namespace
int main() {
  TestAdmissionBindingAndAuthority();
  TestFailClosedDrainRetainsFifo();
  TestMpscMigrationAndOrder();
  TestOwnedStatusesAndExecutionMode();
  TestDeadlineBoundary();
  TestPredicateMustUseGuestCallFrame();
  TestDiagnosticMustUseHostDiagnosticResult();
  TestPackageRequiresVerifiedPointerFreeReceipt();
  TestCancellationShutdownAndReentrancy();
  std::cout << "guest command queue tests passed\n";
}
