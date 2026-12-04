#include "dispatch_window_v73_probe.h"

#include <cassert>
#include <limits>

namespace thps8::dispatch_window_v73 {
namespace {
bool Inc(std::uint64_t &value, std::uint64_t &faults) noexcept {
  if (value == std::numeric_limits<std::uint64_t>::max()) {
    if (faults != std::numeric_limits<std::uint64_t>::max()) ++faults;
    return false;
  }
  ++value;
  return true;
}
void Add(std::uint64_t &value, std::uint64_t amount,
         std::uint64_t &faults) noexcept {
  if (amount > std::numeric_limits<std::uint64_t>::max() - value) {
    value = std::numeric_limits<std::uint64_t>::max();
    if (faults != std::numeric_limits<std::uint64_t>::max()) ++faults;
    return;
  }
  value += amount;
}
void Sub(std::uint64_t &value, std::uint64_t amount,
         std::uint64_t &faults) noexcept {
  if (amount > value) {
    value = 0;
    if (faults != std::numeric_limits<std::uint64_t>::max()) ++faults;
    return;
  }
  value -= amount;
}
struct Inflight {
  std::uint64_t &value;
  std::uint64_t &faults;
  bool admitted = false;
  explicit Inflight(std::uint64_t &v, std::uint64_t &f) : value(v), faults(f) {
    admitted = Inc(value, faults);
  }
  ~Inflight() { if (admitted) Sub(value, 1, faults); }
};
bool Usable(const Observation &o) noexcept {
  return o.poison == PoisonReason::None && o.window == WindowState::Normal &&
         o.target == DispatchState::Returned &&
         o.later == DispatchState::Returned &&
         o.relative_order == RelativeOrder::TargetBeforeLater;
}
void Refresh(IngressCounters &c, std::size_t pending) noexcept {
  c.pending = pending;
  c.admission_integrity = c.submitted >= c.accepted &&
      c.submitted - c.accepted >= c.full &&
      c.submitted - c.accepted - c.full == c.rejected_closed;
  c.retention_integrity = c.accepted >= c.drained &&
      c.accepted - c.drained == pending;
}
void Refresh(PrebindCounters &c, std::size_t pending) noexcept {
  c.pending = pending;
  c.admission_integrity = c.observed >= c.retained &&
      c.observed - c.retained >= c.full &&
      c.observed - c.retained - c.full == c.rejected_closed;
  c.retention_integrity = c.retained >= c.replayed &&
      c.retained - c.replayed >= c.replay_failures &&
      c.retained - c.replayed - c.replay_failures >= c.shutdown_discards &&
      c.retained - c.replayed - c.replay_failures - c.shutdown_discards == pending;
}
} // namespace

void Capture::Poison(Frame &frame, PoisonReason reason) noexcept {
  frame.poison = frame.poison == PoisonReason::None ? reason
                                                    : PoisonReason::Multiple;
}
Scope Capture::OpenScope(void *context, std::uint8_t *base,
                         ProducerToken producer) noexcept {
  Inc(counters_.scopes_requested, counters_.arithmetic_faults);
  if (depth_ == frames_.size() || barrier_depth_ != 0) {
    Inc(counters_.scopes_rejected_capacity, counters_.arithmetic_faults);
    return {};
  }
  if (next_identity_ == std::numeric_limits<std::uint64_t>::max()) {
    Inc(counters_.arithmetic_faults, counters_.arithmetic_faults);
    Inc(counters_.scopes_rejected_capacity, counters_.arithmetic_faults);
    return {};
  }
  const auto identity = next_identity_++;
  frames_[depth_++] = {context, base, producer, identity};
  counters_.active_scopes = depth_;
  Inc(counters_.scopes_admitted, counters_.arithmetic_faults);
  return Scope(this, identity);
}
bool Capture::Close(std::uint64_t identity, WindowState window,
                    void *sink_context, ObservationSink sink) noexcept {
  if (depth_ == 0 || frames_[depth_ - 1].identity != identity) return false;
  Frame frame = frames_[--depth_]; frames_[depth_] = {};
  counters_.active_scopes = depth_;
  Inc(window == WindowState::Normal ? counters_.scopes_closed_normal
                                    : counters_.scopes_closed_fault,
      counters_.arithmetic_faults);
  RelativeOrder order = frame.later_before_target
                            ? RelativeOrder::LaterBeforeTarget
                            : frame.target_before_later
                                  ? RelativeOrder::TargetBeforeLater
                                  : RelativeOrder::NotComparable;
  Observation observation{frame.target, frame.later, order, window, frame.poison};
  if (sink && sink(sink_context, observation, frame.producer)) {
    Inc(counters_.records_published, counters_.arithmetic_faults); return true;
  }
  Inc(counters_.records_rejected, counters_.arithmetic_faults); return false;
}
Scope::Scope(Scope &&other) noexcept : capture_(other.capture_), identity_(other.identity_) { other.capture_ = nullptr; }
Scope::~Scope() { if (capture_) (void)CloseFault(nullptr, nullptr); }
bool Scope::CloseNormal(void *context, ObservationSink sink) noexcept {
  if (!capture_) return false;
  if (!capture_->Close(identity_, WindowState::Normal, context, sink))
    return false;
  capture_ = nullptr;
  return true;
}
bool Scope::CloseFault(void *context, ObservationSink sink) noexcept {
  if (!capture_) return false;
  if (!capture_->Close(identity_, WindowState::Faulted, context, sink))
    return false;
  capture_ = nullptr;
  return true;
}

void CallDispatchOriginal(Capture &capture, void *original_context,
                          OriginalCall original, void *context,
                          std::uint8_t *base, std::uint32_t lr,
                          std::uint32_t key) {
  assert(original); Inc(capture.counters_.dispatch_calls, capture.counters_.arithmetic_faults);
  Capture::Frame *frame = nullptr;
  if (capture.barrier_depth_ != 0) Inc(capture.counters_.suppressed_calls, capture.counters_.arithmetic_faults);
  else if (capture.depth_ == 0) Inc(capture.counters_.outside_scope_ignored, capture.counters_.arithmetic_faults);
  else if (capture.frames_[capture.depth_ - 1].context != context ||
           capture.frames_[capture.depth_ - 1].base != base)
    Inc(capture.counters_.foreign_ignored, capture.counters_.arithmetic_faults);
  else frame = &capture.frames_[capture.depth_ - 1];
  enum class Kind { None, Target, Later } kind = Kind::None;
  if (frame) {
    if (lr == kTargetCallerLr) {
      if (key == kTargetKey) { kind = Kind::Target; Inc(capture.counters_.target_key_matches, capture.counters_.arithmetic_faults); }
      else { capture.Poison(*frame, PoisonReason::WrongTargetKey); Inc(capture.counters_.wrong_key_faults, capture.counters_.arithmetic_faults); }
    } else if (lr == kLaterCallerLr) {
      if (key == kLaterKey) { kind = Kind::Later; Inc(capture.counters_.later_key_matches, capture.counters_.arithmetic_faults); }
      else { capture.Poison(*frame, PoisonReason::WrongLaterKey); Inc(capture.counters_.wrong_key_faults, capture.counters_.arithmetic_faults); }
    } else Inc(capture.counters_.unrelated_ignored, capture.counters_.arithmetic_faults);
  }
  Inc(capture.counters_.dispatch_original_attempts, capture.counters_.arithmetic_faults);
  try {
    Inflight in(capture.counters_.dispatch_original_inflight,
                capture.counters_.arithmetic_faults);
    original(original_context, context, base);
  } catch (...) {
    Inc(capture.counters_.dispatch_original_faults, capture.counters_.arithmetic_faults);
    if (frame && kind != Kind::None) {
      auto &state = kind == Kind::Target ? frame->target : frame->later;
      if (state != DispatchState::NotObserved) { capture.Poison(*frame, kind == Kind::Target ? PoisonReason::DuplicateTarget : PoisonReason::DuplicateLater); Inc(capture.counters_.duplicate_faults, capture.counters_.arithmetic_faults); }
      state = DispatchState::Faulted;
      Inc(kind == Kind::Target ? capture.counters_.target_faulted : capture.counters_.later_faulted, capture.counters_.arithmetic_faults);
    }
    throw;
  }
  Inc(capture.counters_.dispatch_original_returns, capture.counters_.arithmetic_faults);
  if (!frame || kind == Kind::None) return;
  auto &state = kind == Kind::Target ? frame->target : frame->later;
  if (state != DispatchState::NotObserved) { capture.Poison(*frame, kind == Kind::Target ? PoisonReason::DuplicateTarget : PoisonReason::DuplicateLater); Inc(capture.counters_.duplicate_faults, capture.counters_.arithmetic_faults); }
  if (kind == Kind::Target && frame->later != DispatchState::NotObserved) {
    frame->later_before_target = true;
    capture.Poison(*frame, PoisonReason::LaterBeforeTarget);
    Inc(capture.counters_.order_faults, capture.counters_.arithmetic_faults);
  }
  if (kind == Kind::Later && frame->target != DispatchState::NotObserved)
    frame->target_before_later = true;
  state = DispatchState::Returned;
  Inc(kind == Kind::Target ? capture.counters_.target_returned : capture.counters_.later_returned, capture.counters_.arithmetic_faults);
}

void CaptureOuterOriginal(Capture &capture, void *original_context,
                          OriginalCall original, void *context,
                          std::uint8_t *base, ProducerToken producer,
                          void *sink_context, ObservationSink sink) {
  assert(original); auto scope = capture.OpenScope(context, base, producer);
  const bool barrier = !scope;
  bool barrier_depth_admitted = false;
  if (barrier) {
    if (capture.barrier_depth_ == std::numeric_limits<std::size_t>::max())
      Inc(capture.counters_.arithmetic_faults,
          capture.counters_.arithmetic_faults);
    else {
      ++capture.barrier_depth_;
      barrier_depth_admitted = true;
      Inc(capture.counters_.barriers_entered,
          capture.counters_.arithmetic_faults);
    }
  }
  Inc(capture.counters_.outer_original_attempts, capture.counters_.arithmetic_faults);
  try { Inflight in(capture.counters_.outer_original_inflight,
                    capture.counters_.arithmetic_faults);
        original(original_context, context, base); }
  catch (...) {
    Inc(capture.counters_.outer_original_faults, capture.counters_.arithmetic_faults);
    if (barrier_depth_admitted) { --capture.barrier_depth_; Inc(capture.counters_.barriers_exited, capture.counters_.arithmetic_faults); }
    else (void)scope.CloseFault(sink_context, sink);
    throw;
  }
  Inc(capture.counters_.outer_original_returns, capture.counters_.arithmetic_faults);
  if (barrier_depth_admitted) { --capture.barrier_depth_; Inc(capture.counters_.barriers_exited, capture.counters_.arithmetic_faults); }
  else (void)scope.CloseNormal(sink_context, sink);
}

Admission Ingress::Submit(Observation o, ProducerToken p) noexcept {
  std::lock_guard l(mutex_); Inc(counters_.submitted,counters_.arithmetic_faults);
  if(closed_){Inc(counters_.rejected_closed,counters_.arithmetic_faults);Refresh(counters_,size_);return{AdmissionStatus::Closed,0};}
  if(size_==queue_.size() || next_sequence_==std::numeric_limits<std::uint64_t>::max()){
    if(next_sequence_==std::numeric_limits<std::uint64_t>::max())Inc(counters_.arithmetic_faults,counters_.arithmetic_faults);
    Inc(counters_.full,counters_.arithmetic_faults);Refresh(counters_,size_);return{AdmissionStatus::Full,0};}
  const auto s=next_sequence_++;queue_[(head_+size_)%queue_.size()]={o,p,s};++size_;
  Inc(counters_.accepted,counters_.arithmetic_faults);Refresh(counters_,size_);return{AdmissionStatus::Accepted,s};
}
std::size_t Ingress::Drain(ProducerToken owner,std::span<Evidence> out) noexcept {
  std::lock_guard l(mutex_);if(owner!=owner_){Inc(counters_.wrong_owner_drains,counters_.arithmetic_faults);return 0;}
  const auto n=out.size()<size_?out.size():size_;
  for(std::size_t x=0;x<n;++x){auto&e=queue_[head_];bool m=e.producer==owner_;bool u=m&&Usable(e.observation);out[x]={e.observation,e.sequence,m,u};if(!m)Inc(counters_.producer_mismatches,counters_.arithmetic_faults);if(e.observation.poison!=PoisonReason::None)Inc(counters_.poisoned,counters_.arithmetic_faults);if(!u)Inc(counters_.unusable,counters_.arithmetic_faults);head_=(head_+1)%queue_.size();}
  size_-=n;Add(counters_.drained,n,counters_.arithmetic_faults);Refresh(counters_,size_);return n;
}
void Ingress::Close() noexcept { std::lock_guard l(mutex_);closed_=true;counters_.closed=true;Refresh(counters_,size_); }
IngressCounters Ingress::SnapshotCounters() const noexcept { std::lock_guard l(mutex_);return counters_; }
PrebindStatus PrebindFifo::Buffer(Observation o,ProducerToken p) noexcept { std::lock_guard l(mutex_);Inc(counters_.observed,counters_.arithmetic_faults);if(closed_){Inc(counters_.rejected_closed,counters_.arithmetic_faults);Refresh(counters_,size_);return PrebindStatus::Closed;}if(size_==queue_.size()){Inc(counters_.full,counters_.arithmetic_faults);Refresh(counters_,size_);return PrebindStatus::Full;}queue_[size_++]={o,p};Inc(counters_.retained,counters_.arithmetic_faults);Refresh(counters_,size_);return PrebindStatus::Buffered; }
void PrebindFifo::BindAndReplay(Ingress&i) noexcept { std::lock_guard l(mutex_);if(closed_)return;for(std::size_t x=0;x<size_;++x)i.Submit(queue_[x].observation,queue_[x].producer).status==AdmissionStatus::Accepted?Inc(counters_.replayed,counters_.arithmetic_faults):Inc(counters_.replay_failures,counters_.arithmetic_faults);size_=0;closed_=true;counters_.bound=true;counters_.closed=true;Refresh(counters_,size_); }
void PrebindFifo::Close() noexcept { std::lock_guard l(mutex_);if(closed_)return;closed_=true;counters_.closed=true;Add(counters_.shutdown_discards,size_,counters_.arithmetic_faults);size_=0;Refresh(counters_,size_); }
PrebindCounters PrebindFifo::SnapshotCounters() const noexcept { std::lock_guard l(mutex_);return counters_; }
} // namespace thps8::dispatch_window_v73
