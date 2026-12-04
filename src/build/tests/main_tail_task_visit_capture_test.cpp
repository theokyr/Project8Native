#include "main_tail_task_visit_capture.h"

#include <array>
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <thread>

using namespace thps8::main_tail_task_visit;
namespace {
constexpr RelationToken kMain = 0x101, kOther = 0x102;
constexpr DrainOwnerToken kOwner = 0x201;
void Check(bool value, const char *message) {
  if (!value) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
CaptureResult ValidInterval() {
  BeginInterval(kMain);
  TaskEnter(TaskCaller::ExpectedMainTail, kMain);
  TaskReturn(TaskCaller::ExpectedMainTail, kMain);
  OpaqueScanEnter(OpaqueCaller::ExpectedMainTail, kMain);
  OpaqueScanReturn(OpaqueCaller::ExpectedMainTail, kMain);
  return CloseIntervalAtBoundary(kMain);
}
void TestValidAndIngress() {
  const auto result = ValidInterval();
  Check(result.completed && result.evidence.usable &&
            result.evidence.interval_ordinal == 1 &&
            result.evidence.task_entries == 1 &&
            result.evidence.task_returns == 1,
        "one exact task visit closes one tail interval");
  Ingress ingress;
  Check(ingress.SubmitEvidence(result.evidence).status == AdmissionStatus::Accepted,
        "valid evidence accepts before owner bind");
  std::array<Evidence, 1> out{};
  Check(ingress.Drain(kOwner, out).status == DrainStatus::Unbound &&
            ingress.BindBoundaryOwner(kOwner) == BindStatus::Bound &&
            ingress.Drain(kOwner + 1, out).status == DrainStatus::WrongOwner &&
            ingress.Drain(kOwner, out).count == 1 && out[0].sequence == 1,
        "prebind and owner-authorized FIFO drain fail closed");
  CompleteCaptureReport(ReportDisposition::Accepted);
}
void TestMalformedIntervals() {
  BeginInterval(kMain);
  TaskEnter(TaskCaller::Unknown, kOther);
  TaskEnter(TaskCaller::ExpectedMainTail, kMain);
  TaskReturn(TaskCaller::ExpectedMainTail, kMain);
  TaskReturn(TaskCaller::Unknown, kOther);
  OpaqueScanEnter(OpaqueCaller::Unknown, kOther);
  OpaqueScanReturn(OpaqueCaller::Unknown, kOther);
  const auto bad = CloseIntervalAtBoundary(kOther);
  Check(bad.completed && !bad.evidence.usable && bad.evidence.reentered &&
            !bad.evidence.task_thread_match &&
            bad.evidence.unknown_caller_entries == 1,
        "caller/thread/reentry contradictions remain explicit and unusable");
  CompleteCaptureReport(ReportDisposition::Rejected);
  TaskEnter(TaskCaller::ExpectedMainTail, kMain);
  TaskReturn(TaskCaller::ExpectedMainTail, kMain);
  Check(!CloseIntervalAtBoundary(kMain).completed,
        "orphan task and boundary taps do not invent an interval");
}
void TestOpaqueOrderingReentryAndOrphans() {
  BeginInterval(kMain);
  OpaqueScanEnter(OpaqueCaller::ExpectedMainTail, kMain);
  OpaqueScanEnter(OpaqueCaller::ExpectedMainTail, kMain);
  OpaqueScanReturn(OpaqueCaller::ExpectedMainTail, kMain);
  OpaqueScanReturn(OpaqueCaller::ExpectedMainTail, kMain);
  const auto out_of_order = CloseIntervalAtBoundary(kMain);
  Check(out_of_order.completed && !out_of_order.evidence.usable &&
            out_of_order.evidence.opaque_reentered &&
            !out_of_order.evidence.task_before_opaque,
        "opaque-before-task and opaque reentry fail the combined interval");
  CompleteCaptureReport(ReportDisposition::Rejected);
  OpaqueScanEnter(OpaqueCaller::ExpectedMainTail, kMain);
  OpaqueScanReturn(OpaqueCaller::ExpectedMainTail, kMain);
  const auto counters = SnapshotCounters();
  Check(counters.orphan_opaque_entries != 0 &&
            counters.orphan_opaque_returns != 0,
        "opaque orphan entry and normal return remain separate faults");
}
void TestCutoffStates() {
  auto snapshot = SnapshotCounters();
  Check(snapshot.cutoff_no_interval == 1 && snapshot.CutoffPartitionValid(),
        "quiescent cutoff occupies only no-interval state");
  BeginInterval(kMain);
  snapshot = SnapshotCounters();
  Check(snapshot.cutoff_pre_task == 1 && snapshot.CutoffPartitionValid(),
        "pre-visit cutoff is distinct");
  TaskEnter(TaskCaller::ExpectedMainTail, kMain);
  snapshot = SnapshotCounters();
  Check(snapshot.cutoff_task_active == 1 && snapshot.CutoffPartitionValid(),
        "active-visit cutoff is distinct");
  TaskReturn(TaskCaller::ExpectedMainTail, kMain);
  snapshot = SnapshotCounters();
  Check(snapshot.cutoff_between_task_opaque == 1 &&
            snapshot.CutoffPartitionValid(),
        "between-task-and-opaque cutoff is distinct");
  OpaqueScanEnter(OpaqueCaller::ExpectedMainTail, kMain);
  snapshot = SnapshotCounters();
  Check(snapshot.cutoff_opaque_active == 1 && snapshot.CutoffPartitionValid(),
        "opaque-active cutoff is distinct");
  OpaqueScanReturn(OpaqueCaller::ExpectedMainTail, kMain);
  snapshot = SnapshotCounters();
  Check(snapshot.cutoff_post_opaque == 1 && snapshot.CutoffPartitionValid(),
        "post-opaque cutoff is distinct");
  const auto result = CloseIntervalAtBoundary(kMain);
  CompleteCaptureReport(ReportDisposition::Unavailable);
  Check(result.completed, "post-visit interval closes");
}
void TestOverflowClosePrivacy() {
  Ingress ingress(kOwner);
  Evidence evidence{.interval_ordinal=1,.task_entries=1,.task_returns=1,
      .expected_caller_entries=1,.opaque_entries=1,.opaque_returns=1,
      .expected_opaque_caller_entries=1,.interval_thread_stable=true,
      .task_thread_match=true,.task_caller_stable=true,.task_balanced=true,
      .opaque_thread_match=true,.opaque_caller_stable=true,.opaque_balanced=true,
      .task_before_opaque=true,
      .boundary_thread_match=true,.usable=true};
  for (std::size_t i=0;i<Ingress::kCapacity;++i)
    Check(ingress.SubmitEvidence(evidence).status==AdmissionStatus::Accepted,
          "bounded records accept through capacity");
  Check(ingress.SubmitEvidence(evidence).status==AdmissionStatus::QueueFull,
        "overflow is explicit");
  ingress.Close();
  Check(ingress.SubmitEvidence(evidence).status==AdmissionStatus::Closed,
        "post-close submission is rejected");
  std::array<Evidence,Ingress::kCapacity> out{};
  Check(ingress.Drain(kOwner,out).count==out.size(),
        "terminal drain retains all accepted evidence");
  const auto counters=ingress.SnapshotCounters();
  Check(counters.SubmissionEquationValid()&&counters.QueueEquationValid()&&
            counters.pending==0,"ingress equations close exactly");
  static_assert(std::is_trivially_copyable_v<Evidence>);
  Check(sizeof(Evidence)<=64,"evidence is compact and pointer-free");
}
void TestSealConcurrencyAndGeneration() {
  BeginInterval(kMain);
  TaskEnter(TaskCaller::ExpectedMainTail,kMain);
  SealCaptureEpoch();
  auto sealed=SnapshotCounters();
  Check(!sealed.epoch_open&&sealed.cutoff_visit_active==1,
        "seal is nonblocking and exposes active visit cutoff");
  BeginInterval(kOther);
  TaskReturn(TaskCaller::ExpectedMainTail,kMain);
  auto result=CloseIntervalAtBoundary(kMain);
  Check(result.completed,"pre-seal interval may finish");
  CompleteCaptureReport(ReportDisposition::Rejected);
  sealed=SnapshotCounters();
  Check(sealed.report_inflight==0&&sealed.cutoff_no_interval==1,
        "finished cutoff scope closes report exactly");
  const auto reopened=OpenCaptureEpoch();
  Check(reopened.status==EpochOpenStatus::Opened&&
            reopened.generation==sealed.generation+1,
        "quiescent title lifetime reopens by generation");
}
void TestConcurrentCutoffCardinality() {
  std::atomic<int> ready{0}; std::atomic<bool> release{false};
  std::array<std::thread,2> threads;
  for(int i=0;i<2;++i) threads[i]=std::thread([&,i]{
    BeginInterval(kMain+i); ready.fetch_add(1);
    while(!release.load()){}
    auto r=CloseIntervalAtBoundary(kMain+i);
    if(r.completed) CompleteCaptureReport(ReportDisposition::Rejected);
  });
  while(ready.load()!=2){}
  const auto overlap=SnapshotCounters();
  Check(overlap.cutoff_pre_visit==2&&!overlap.CutoffPartitionValid(),
        "concurrent intervals fail cutoff cardinality instead of collapsing");
  release.store(true); for(auto &t:threads)t.join();
}
}
int main(){
  Check(OpenCaptureEpoch().status==EpochOpenStatus::Opened,"epoch opens");
  TestValidAndIngress(); TestMalformedIntervals();
  TestOpaqueOrderingReentryAndOrphans(); TestCutoffStates();
  TestOverflowClosePrivacy(); TestSealConcurrencyAndGeneration();
  TestConcurrentCutoffCardinality(); SealCaptureEpoch();
  const auto c=SnapshotCounters();
  Check(c.delta_valid&&c.ReportEquationValid(),"terminal report equation closes");
  std::cout<<"main tail task visit capture tests passed\n";
}
