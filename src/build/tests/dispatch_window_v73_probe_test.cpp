#include "dispatch_window_v73_probe.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

using namespace thps8::dispatch_window_v73;
namespace {
void Check(bool v, const char *m) { if (!v) { std::cerr << m << '\n'; std::exit(1); } }
struct Harness {
  Capture *capture{}; void *context=reinterpret_cast<void*>(0x1234);
  std::uint8_t *base=reinterpret_cast<std::uint8_t*>(0x5678);
  std::vector<std::pair<std::uint32_t,std::uint32_t>> calls;
  std::vector<Observation> records; int outer_calls=0, dispatch_calls=0;
  bool throw_outer=false, throw_dispatch=false, pointers=true, reject=false;
};
bool Sink(void *p, Observation o, ProducerToken) noexcept { auto&h=*static_cast<Harness*>(p);h.records.push_back(o);return !h.reject; }
void Dispatch(void *p, void *c, std::uint8_t *b) { auto&h=*static_cast<Harness*>(p);++h.dispatch_calls;h.pointers&=c==h.context&&b==h.base;if(h.throw_dispatch)throw std::runtime_error("dispatch"); }
void Outer(void *p, void *c, std::uint8_t *b) { auto&h=*static_cast<Harness*>(p);++h.outer_calls;h.pointers&=c==h.context&&b==h.base;for(auto [lr,key]:h.calls)CallDispatchOriginal(*h.capture,&h,&Dispatch,c,b,lr,key);if(h.throw_outer)throw std::runtime_error("outer"); }
Observation Run(std::vector<std::pair<std::uint32_t,std::uint32_t>> calls) { Capture c;Harness h{.capture=&c,.calls=std::move(calls)};CaptureOuterOriginal(c,&h,&Outer,h.context,h.base,7,&h,&Sink);Check(h.outer_calls==1&&h.dispatch_calls==static_cast<int>(h.calls.size())&&h.pointers,"original exactly once and exact pointers");Check(h.records.size()==1,"one record");return h.records[0]; }
void TestShapes() {
  auto good=Run({{kTargetCallerLr,kTargetKey},{kLaterCallerLr,kLaterKey}});
  Check(good.target==DispatchState::Returned&&good.later==DispatchState::Returned&&good.relative_order==RelativeOrder::TargetBeforeLater&&good.window==WindowState::Normal&&good.poison==PoisonReason::None,"positive shape");
  auto missing=Run({{kTargetCallerLr,kTargetKey}});Check(missing.later==DispatchState::NotObserved&&missing.relative_order==RelativeOrder::NotComparable,"missing later");
  auto neither=Run({{0x1111,1}});Check(neither.target==DispatchState::NotObserved&&neither.later==DispatchState::NotObserved,"neither");
  auto order=Run({{kLaterCallerLr,kLaterKey},{kTargetCallerLr,kTargetKey}});Check(order.relative_order==RelativeOrder::LaterBeforeTarget&&order.poison!=PoisonReason::None,"later before target poisons");
  auto dup=Run({{kTargetCallerLr,kTargetKey},{kTargetCallerLr,kTargetKey}});Check(dup.poison==PoisonReason::DuplicateTarget,"duplicate target poisons");
  auto wrong=Run({{kTargetCallerLr,kTargetKey+1},{kLaterCallerLr,kLaterKey+1}});Check(wrong.poison==PoisonReason::Multiple&&wrong.target==DispatchState::NotObserved,"wrong keys poison without match");
}
void TestOutsideForeignAndFaults() {
  Capture c;Harness h{.capture=&c};CallDispatchOriginal(c,&h,&Dispatch,h.context,h.base,kTargetCallerLr,kTargetKey);
  auto scope=c.OpenScope(h.context,h.base,1);CallDispatchOriginal(c,&h,&Dispatch,reinterpret_cast<void*>(2),h.base,kTargetCallerLr,kTargetKey);Check(scope.CloseNormal(&h,&Sink),"scope close");
  auto n=c.SnapshotCounters();Check(n.outside_scope_ignored==1&&n.foreign_ignored==1&&n.dispatch_original_attempts==2&&n.dispatch_original_returns==2,"transparent calls accounted");
  h.records.clear();h.calls={{kTargetCallerLr,kTargetKey}};h.throw_dispatch=true;bool threw=false;try{CaptureOuterOriginal(c,&h,&Outer,h.context,h.base,1,&h,&Sink);}catch(...){threw=true;}Check(threw&&h.records.size()==1&&h.records[0].window==WindowState::Faulted&&h.records[0].target==DispatchState::Faulted,"dispatch fault records then rethrows");n=c.SnapshotCounters();Check(n.outer_original_attempts==1&&n.outer_original_faults==1&&n.outer_original_inflight==0&&n.dispatch_original_attempts==3&&n.dispatch_original_faults==1&&n.dispatch_original_inflight==0,"fault equations");
}
void TestNestedCapacityBarrier() {
  Capture c;Harness h{.capture=&c,.calls={{kTargetCallerLr,kTargetKey}}};std::vector<Scope> scopes;for(std::size_t i=0;i<Capture::kMaxScopeDepth;++i)scopes.emplace_back(c.OpenScope(h.context,h.base,i+1));CaptureOuterOriginal(c,&h,&Outer,h.context,h.base,99,&h,&Sink);auto n=c.SnapshotCounters();Check(n.scopes_rejected_capacity==1&&n.barriers_entered==1&&n.barriers_exited==1&&n.suppressed_calls==1&&h.records.empty(),"capacity barrier blocks parent correlation");while(!scopes.empty()){Check(scopes.back().CloseFault(&h,&Sink),"lifo close");scopes.pop_back();}n=c.SnapshotCounters();Check(n.scopes_admitted==n.scopes_closed_normal+n.scopes_closed_fault+n.active_scopes,"scope conservation");
}
void TestMisorderedCloseRetainsHandleAndNestedAttribution() {
  Capture c; Harness h{.capture=&c};
  auto outer=c.OpenScope(h.context,h.base,1);
  auto inner=c.OpenScope(h.context,h.base,2);
  Check(!outer.CloseNormal(&h,&Sink),"non-LIFO close retains handle");
  CallDispatchOriginal(c,&h,&Dispatch,h.context,h.base,kTargetCallerLr,kTargetKey);
  Check(inner.CloseNormal(&h,&Sink),"inner closes first");
  CallDispatchOriginal(c,&h,&Dispatch,h.context,h.base,kTargetCallerLr,kTargetKey);
  CallDispatchOriginal(c,&h,&Dispatch,h.context,h.base,kLaterCallerLr,kLaterKey);
  Check(outer.CloseNormal(&h,&Sink),"retained outer closes later");
  Check(h.records.size()==2&&h.records[0].later==DispatchState::NotObserved&&
        h.records[1].relative_order==RelativeOrder::TargetBeforeLater,
        "nested dispatches attribute only to exact top frame");
}
void TestOuterFaultWithoutDispatch() {
  Capture c; Harness h{.capture=&c,.throw_outer=true}; bool threw=false;
  try{CaptureOuterOriginal(c,&h,&Outer,h.context,h.base,7,&h,&Sink);}
  catch(...){threw=true;}
  const auto n=c.SnapshotCounters();
  Check(threw&&h.records.size()==1&&h.records[0].window==WindowState::Faulted&&
        h.records[0].target==DispatchState::NotObserved&&
        n.outer_original_attempts==1&&n.outer_original_faults==1&&
        n.outer_original_inflight==0&&n.scopes_closed_fault==1,
        "outer fault without dispatch publishes bounded fault and rethrows");
}
void TestSaturationGuardsDoNotFalseDecrement() {
  Capture c; Harness h{.capture=&c}; CaptureCounters counters{};
  counters.dispatch_original_inflight=std::numeric_limits<std::uint64_t>::max();
  c.PrimeForTesting(counters);
  CallDispatchOriginal(c,&h,&Dispatch,h.context,h.base,0,0);
  auto snapshot=c.SnapshotCounters();
  Check(snapshot.dispatch_original_inflight==
            std::numeric_limits<std::uint64_t>::max()&&
        snapshot.arithmetic_faults==1,
        "failed inflight increment is never decremented");
  c.PrimeForTesting({},std::numeric_limits<std::size_t>::max());
  CaptureOuterOriginal(c,&h,&Outer,h.context,h.base,1,&h,&Sink);
  snapshot=c.SnapshotCounters();
  Check(c.BarrierDepthForTesting()==std::numeric_limits<std::size_t>::max()&&
        snapshot.barriers_entered==0&&snapshot.barriers_exited==0&&
        snapshot.arithmetic_faults==1,
        "failed barrier-depth increment is never decremented or balanced falsely");
}
void TestTransport() {
  Observation good{DispatchState::Returned,DispatchState::Returned,RelativeOrder::TargetBeforeLater,WindowState::Normal,PoisonReason::None};Ingress in(7);Check(in.Submit(good,7).status==AdmissionStatus::Accepted,"submit");Check(in.Submit(good,8).status==AdmissionStatus::Accepted,"foreign submit retained");std::array<Evidence,2> out{};Check(in.Drain(9,out)==0,"wrong owner drain");Check(in.Drain(7,out)==2&&out[0].usable&&!out[1].usable,"usable exact contract");auto ic=in.SnapshotCounters();Check(ic.admission_integrity&&ic.retention_integrity&&ic.producer_mismatches==1,"ingress equations");
  PrebindFifo pre;for(std::size_t i=0;i<PrebindFifo::kCapacity;++i)Check(pre.Buffer(good,7)==PrebindStatus::Buffered,"prebind retain");Check(pre.Buffer(good,7)==PrebindStatus::Full,"prebind bound");Ingress replay(7);pre.BindAndReplay(replay);auto pc=pre.SnapshotCounters();Check(pc.bound&&pc.closed&&pc.admission_integrity&&pc.retention_integrity&&pc.replayed==PrebindFifo::kCapacity,"prebind replay conservation");PrebindFifo shutdown;Check(shutdown.Buffer(good,7)==PrebindStatus::Buffered,"shutdown retain");shutdown.Close();pc=shutdown.SnapshotCounters();Check(pc.shutdown_discards==1&&pc.pending==0&&pc.retention_integrity,"shutdown loss explicit");
  replay.Close();Check(replay.Submit(good,7).status==AdmissionStatus::Closed,
      "closed ingress rejects visibly");
  Ingress full(7);for(std::size_t i=0;i<Ingress::kCapacity;++i)
    Check(full.Submit(good,7).status==AdmissionStatus::Accepted,"fill ingress");
  PrebindFifo blocked;Check(blocked.Buffer(good,7)==PrebindStatus::Buffered,
      "blocked replay retained");blocked.BindAndReplay(full);pc=blocked.SnapshotCounters();
  Check(pc.replay_failures==1&&pc.retention_integrity,
      "replay into full ingress fails closed and visible");
}
}
int main(){TestShapes();TestOutsideForeignAndFaults();TestNestedCapacityBarrier();TestMisorderedCloseRetainsHandleAndNestedAttribution();TestOuterFaultWithoutDispatch();TestSaturationGuardsDoNotFalseDecrement();TestTransport();std::cout<<"dispatch window v73 probe tests passed\n";}
