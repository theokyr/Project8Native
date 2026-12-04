#include "resource_retirement_barrier.h"
#include <cstdlib>
#include <iostream>

using thps::retirement_trace::CpuRetirementBarrier;
void Check(bool condition, const char* reason) {
  if (!condition) { std::cerr << reason << '\n'; std::exit(1); }
}
int main() {
  thps::retirement_trace::OwnerRetirementState owner;
  owner.Close();
  Check(owner.Closed(), "unload closes future borrows");
  auto completion = owner.BeforeLoadCompletion();
  owner.Close();
  owner.LoadCompleted(completion);
  Check(owner.Closed(), "nested newer unload cannot be undone by older load completion");
  completion = owner.BeforeLoadCompletion();
  owner.LoadCompleted(completion);
  Check(!owner.Closed(), "completed reload reopens the owner");
  owner.LastCpuUse(100);
  Check(!owner.GpuRetired(103) && owner.GpuRetired(104),
        "retail four-swap delay must follow last CPU submission");
  owner.LastCpuUse(UINT64_MAX - 1);
  Check(!owner.GpuRetired(1) && owner.GpuRetired(2), "swap counter wrap");
  CpuRetirementBarrier b;
  Check(b.Quiescent(), "initial state");
  b.Build(); b.Build();
  Check(!b.Quiescent(), "partially built list must pin resources");
  b.Publish(true);
  auto first = b.TakeBegin(true);
  Check(!b.Quiescent(), "take store is not consumer completion");
  b.TakeCommit(first);
  Check(!b.Quiescent(), "adopted list before CPU entry must pin resources");
  auto phase = b.PhaseBegin();
  b.Build(); b.Publish(true);
  b.PhaseEnd(phase);
  Check(!b.Quiescent(), "next queued batch survives previous CPU return");
  auto second = b.TakeBegin(true); b.TakeCommit(second);
  phase = b.PhaseBegin(); b.PhaseEnd(phase);
  Check(b.Quiescent(), "final CPU return releases the final batch");

  // The V991 loading path replaces adopted lists without a CBC0 call.
  b.Build(); b.Publish(true);
  first = b.TakeBegin(true); b.TakeCommit(first);
  b.Build(); b.Publish(true);
  second = b.TakeBegin(true); b.TakeCommit(second);
  Check(second != first, "generation changes across reused list storage");
  auto discard = b.DiscardBegin(); b.DiscardEnd(discard);
  Check(b.Quiescent(), "supersession and discard must not leak old leases");

  b.Build(); b.Publish(true);
  discard = b.DiscardBegin();
  b.Build(); b.Publish(true);
  b.DiscardEnd(discard);
  Check(!b.Quiescent(), "late discard must not erase a newer publication");
  second = b.TakeBegin(true); b.TakeCommit(second);
  phase = b.PhaseBegin();
  Check(!b.Quiescent(), "CPU phase remains protected");
  b.PhaseEnd(phase);
  Check(b.Quiescent(), "new publication completes normally");

  // V993 rejected whole-renderer quiescence: unrelated jobs always overlap.
  b.Build(); b.Publish(true, false);
  Check(b.Quiescent(), "unrelated queued jobs do not pin this owner");
  second = b.TakeBegin(true); b.TakeCommit(second);
  phase = b.PhaseBegin();
  Check(b.Quiescent(), "unrelated active jobs do not pin this owner");
  b.Build();
  Check(!b.Quiescent(), "unclassified building work remains conservative");
  b.Publish(true, false); b.PhaseEnd(phase);
  Check(b.Quiescent(), "unrelated next frame cannot starve retirement");

  CpuRetirementBarrier invalid;
  invalid.TakeBegin(true);
  invalid.TakeCommit(0);
  Check(!invalid.Quiescent(), "missing publication cannot authorize retirement");
}
