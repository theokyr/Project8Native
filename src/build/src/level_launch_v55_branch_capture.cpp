#include "level_launch_v55_branch_capture.h"

namespace thps8::level_launch_v55_branch {
Scope Capture::OpenScope(void *ctx, std::uint8_t *base,
                         ProducerToken producer) noexcept {
  if (depth_ == frames_.size()) {
    ++counters_.scopes_rejected_capacity;
    return {};
  }
  const auto identity = next_identity_++;
  frames_[depth_++] = {.guest_context = ctx,
                       .base = base,
                       .producer = producer,
                       .identity = identity};
  ++counters_.scopes_admitted;
  return Scope(this, identity);
}
void Capture::ObserveReturn(void *ctx, std::uint8_t *base, std::uint32_t lr,
                            std::uint64_t r3) noexcept {
  if (depth_ == 0) {
    ++counters_.calls_ignored_outside_scope;
    return;
  }
  Frame &frame = frames_[depth_ - 1];
  if (frame.guest_context != ctx || frame.base != base) {
    ++counters_.foreign_calls_ignored;
    return;
  }
  const BranchClass branch = ClassifyBranch(lr);
  if (branch == BranchClass::Unknown) {
    ++counters_.unrelated_lr_calls_ignored;
    return;
  }
  ++counters_.calls_observed;
  const PredicateReturn value{Reach::Returned, ClassifyReturnShape(r3)};
  switch (branch) {
  case BranchClass::EarlyPredicate:
    if (frame.early.reach == Reach::Returned) {
      frame.poisoned = true;
      ++counters_.duplicate_faults;
    } else if (frame.post.reach == Reach::Returned) {
      frame.early = value;
      frame.poisoned = true;
      ++counters_.order_faults;
    } else
      frame.early = value;
    break;
  case BranchClass::PostStorePredicate:
    if (frame.post.reach == Reach::Returned) {
      frame.poisoned = true;
      ++counters_.duplicate_faults;
    } else {
      frame.post = value;
      if (frame.early.reach != Reach::Returned) {
        frame.poisoned = true;
        ++counters_.order_faults;
      }
    }
    break;
  case BranchClass::Unknown:
    break;
  }
}
bool Capture::CloseNormal(std::uint64_t identity, void *context,
                          ObservationSink sink) noexcept {
  if (depth_ == 0 || frames_[depth_ - 1].identity != identity)
    return false;
  Frame frame = frames_[--depth_];
  frames_[depth_] = {};
  if (frame.early.reach != Reach::Returned) {
    frame.poisoned = true;
    ++counters_.order_faults;
  }
  ++counters_.scopes_closed_normal;
  const Observation observation{frame.post.reach == Reach::Returned
                                    ? Path::EarlyThenPost
                                    : Path::EarlyOnly,
                                frame.early, frame.post, frame.poisoned};
  if (sink != nullptr && sink(context, observation, frame.producer)) {
    ++counters_.records_published;
    return true;
  }
  ++counters_.records_rejected;
  return false;
}
void Capture::CloseFault(std::uint64_t identity) noexcept {
  if (depth_ == 0 || frames_[depth_ - 1].identity != identity)
    return;
  frames_[--depth_] = {};
  ++counters_.scopes_discarded_fault;
}
Scope::Scope(Scope &&other) noexcept
    : capture_(other.capture_), identity_(other.identity_) {
  other.capture_ = nullptr;
}
Scope &Scope::operator=(Scope &&other) noexcept {
  if (this != &other) {
    CloseFault();
    capture_ = other.capture_;
    identity_ = other.identity_;
    other.capture_ = nullptr;
  }
  return *this;
}
Scope::~Scope() { CloseFault(); }
bool Scope::CloseNormal(void *context, ObservationSink sink) noexcept {
  if (!capture_)
    return false;
  if (capture_->depth_ == 0 ||
      capture_->frames_[capture_->depth_ - 1].identity != identity_)
    return false;
  Capture *capture = capture_;
  const auto identity = identity_;
  capture_ = nullptr;
  return capture->CloseNormal(identity, context, sink);
}
void Scope::CloseFault() noexcept {
  if (!capture_)
    return;
  if (capture_->depth_ == 0 ||
      capture_->frames_[capture_->depth_ - 1].identity != identity_)
    return;
  Capture *capture = capture_;
  const auto identity = identity_;
  capture_ = nullptr;
  capture->CloseFault(identity);
}
std::uint64_t CaptureAroundOriginal(Capture &capture, void *context,
                                    OriginalCall original, void *guest_context,
                                    std::uint8_t *base, std::uint32_t lr) {
  const auto r3 = original(context, guest_context, base);
  capture.ObserveReturn(guest_context, base, lr, r3);
  return r3;
}
} // namespace thps8::level_launch_v55_branch
