#include "settings_preview_session.h"

#include <algorithm>
#include <exception>
#include <limits>
#include <utility>

namespace thps::settings_preview_session {
namespace {
class Guard {
public:
  explicit Guard(bool &value) : value_(value) { value_ = true; }
  ~Guard() { value_ = false; }

private:
  bool &value_;
};

ValidationResult
Invoke(const std::function<ValidationResult(const Values &)> &fn,
       const Values &values, std::string_view missing) {
  if (!fn)
    return {{{"", std::string(missing)}}};
  try {
    return fn(values);
  } catch (const std::exception &e) {
    return {{{"", std::string("callback threw: ") + e.what()}}};
  } catch (...) {
    return {{{"", "callback threw an unknown exception"}}};
  }
}

ValidationResult InvokeRestore(const Restorer &fn, const Values &values,
                               std::span<const std::string> ids) {
  if (!fn)
    return {{{"", "preview restore callback is required"}}};
  try {
    return fn(values, ids);
  } catch (const std::exception &e) {
    return {{{"", std::string("callback threw: ") + e.what()}}};
  } catch (...) {
    return {{{"", "callback threw an unknown exception"}}};
  }
}

std::vector<std::string> Affected(const Values &a, const Values &b) {
  std::vector<std::string> result;
  auto i = a.begin();
  auto j = b.begin();
  while (i != a.end() || j != b.end()) {
    if (j == b.end() || (i != a.end() && i->first < j->first)) {
      result.push_back(i++->first);
    } else if (i == a.end() || j->first < i->first) {
      result.push_back(j++->first);
    } else {
      if (i->second != j->second)
        result.push_back(i->first);
      ++i;
      ++j;
    }
  }
  return result;
}
} // namespace

Session::Session(Now now, CurrentRevision revision, Prevalidator prevalidate,
                 Applier apply, Restorer restore, ClosePolicy policy,
                 std::uint64_t first_id)
    : now_(std::move(now)), current_revision_(std::move(revision)),
      prevalidate_(std::move(prevalidate)), apply_(std::move(apply)),
      restore_(std::move(restore)), close_policy_(policy),
      next_attempt_id_(first_id) {}

Session::~Session() noexcept {
  try {
    (void)Close();
  } catch (...) {
  }
}

Result Session::Start(Snapshot input, Clock::duration window) {
  if (closed_)
    return Reject(0, "preview session is closed");
  if (state_ == State::RecoveryRequired)
    return Reject(0, "preview recovery must be explicitly resolved");
  if (transition_in_progress_ || active_attempt_id_)
    return Reject(active_attempt_id_.value_or(0),
                  "a preview attempt is already active");
  if (window <= Clock::duration::zero())
    return Reject(0, "preview decision window must be positive");
  if (next_attempt_id_ == 0 ||
      next_attempt_id_ == std::numeric_limits<std::uint64_t>::max())
    return Reject(0, "preview attempt ID space is exhausted");
  Clock::time_point started;
  try {
    if (!now_)
      return Reject(0, "monotonic clock callback is required");
    started = now_();
  } catch (...) {
    return Reject(0, "monotonic clock callback failed");
  }
  if (started > Clock::time_point::max() - window)
    return Reject(0, "preview deadline would overflow");

  // Prepare every allocating/throwing publication object before applying.
  std::optional<Snapshot> prepared(std::move(input));
  auto ids = Affected(prepared->effective, prepared->candidate);
  const auto deadline = started + window;
  const auto id = next_attempt_id_;
  Guard guard(transition_in_progress_);
  auto validation = Invoke(prevalidate_, prepared->candidate,
                           "preview prevalidator is required");
  if (!validation.ok())
    return {ResultStatus::Rejected, 0, std::move(validation.diagnostics), {}};
  auto applied =
      Invoke(apply_, prepared->candidate, "preview apply callback is required");
  snapshot_.swap(prepared);
  affected_ids_.swap(ids);
  if (!applied.ok()) {
    state_ = State::RecoveryRequired;
    last_recovery_ = Breadcrumb(
        "preview-apply",
        "preview apply failed; effective display state is unknown", false);
    return {ResultStatus::ApplyFailed, 0, std::move(applied.diagnostics),
            last_recovery_};
  }
  active_attempt_id_ = id;
  ++next_attempt_id_;
  restore_attempted_ = false;
  state_ = State::AwaitingDecision;
  deadline_ = deadline;
  return {ResultStatus::Started, id, {}, {}};
}

Result Session::Keep(std::uint64_t id) {
  if (transition_in_progress_ || state_ != State::AwaitingDecision ||
      active_attempt_id_ != id)
    return Reject(id, "attempt is not the active preview");
  bool clock_failed = false, expired = false, conflict = false;
  {
    Guard guard(transition_in_progress_);
    try {
      if (!now_)
        clock_failed = true;
      else
        expired = now_() >= deadline_;
    } catch (...) {
      clock_failed = true;
    }
    try {
      conflict = !current_revision_ ||
                 current_revision_() != snapshot_->baseline_revision;
    } catch (...) {
      conflict = true;
    }
  }
  if (state_ != State::AwaitingDecision || active_attempt_id_ != id)
    return Reject(id, "preview changed during keep validation");
  if (clock_failed)
    return Restore(id, "preview-clock-failure",
                   "clock failed while keeping; preview was reverted");
  if (expired)
    return Restore(id, "preview-timeout",
                   "keep arrived at or after deadline; preview was reverted");
  if (conflict) {
    auto result =
        Restore(id, "preview-revision-conflict", "settings revision changed");
    if (result.status == ResultStatus::RestoreFailed)
      return result;
    last_recovery_ =
        Breadcrumb("preview-revision-conflict",
                   "revision changed; preview restored without commit", true);
    return {ResultStatus::RevisionConflict,
            id,
            {{"", "settings revision changed during display preview"}},
            last_recovery_};
  }
  active_attempt_id_.reset();
  state_ = State::Kept;
  return {ResultStatus::Kept, id, {}, {}};
}

Result Session::Revert(std::uint64_t id) {
  return Restore(id, "preview-revert", "preview was reverted");
}

Result Session::Timeout(std::uint64_t id) {
  if (transition_in_progress_ || state_ != State::AwaitingDecision ||
      active_attempt_id_ != id)
    return Reject(id, "attempt is not the active preview");
  Clock::time_point current;
  bool clock_failed = false;
  {
    Guard guard(transition_in_progress_);
    try {
      if (!now_)
        clock_failed = true;
      else
        current = now_();
    } catch (...) {
      clock_failed = true;
    }
  }
  if (state_ != State::AwaitingDecision || active_attempt_id_ != id)
    return Reject(id, "preview changed during timeout validation");
  if (clock_failed)
    return Restore(id, "preview-clock-failure",
                   "clock failed; preview was reverted");
  if (current < deadline_)
    return {ResultStatus::NotDue, id, {}, {}};
  return Restore(id, "preview-timeout", "preview timed out and was reverted");
}

Result Session::Interrupt(std::uint64_t id, std::string reason) {
  if (reason.empty())
    reason = "unspecified interruption";
  return Restore(id, "preview-interrupt", "preview interrupted: " + reason);
}

Result Session::ResolveRecovery(RecoveryResolution resolution,
                                const RecoveryVerifier &verify) {
  if (closed_)
    return Reject(0, "preview session is closed");
  if (transition_in_progress_ || state_ != State::RecoveryRequired ||
      !snapshot_)
    return Reject(0, "there is no unresolved preview recovery");
  if (!verify)
    return Reject(0, "recovery verifier is required");
  ValidationResult result;
  {
    Guard guard(transition_in_progress_);
    try {
      result = verify(resolution, *snapshot_, affected_ids_);
    } catch (const std::exception &e) {
      result.diagnostics.push_back(
          {"", std::string("recovery verifier threw: ") + e.what()});
    } catch (...) {
      result.diagnostics.push_back({"", "recovery verifier threw"});
    }
  }
  if (!result.ok())
    return {ResultStatus::Rejected, 0, std::move(result.diagnostics),
            last_recovery_};
  state_ = resolution == RecoveryResolution::EffectiveRestored ? State::Reverted
                                                               : State::Kept;
  last_recovery_.reset();
  return {state_ == State::Reverted ? ResultStatus::Reverted
                                    : ResultStatus::Kept,
          0,
          {},
          {}};
}

Result Session::Close() {
  if (transition_in_progress_)
    return Reject(active_attempt_id_.value_or(0),
                  "preview transition is in progress");
  if (closed_)
    return Reject(active_attempt_id_.value_or(0), "preview session is closed");
  closed_ = true;
  if (!active_attempt_id_ && state_ == State::RecoveryRequired)
    return {ResultStatus::RestoreFailed,
            0,
            {{"", "unresolved preview recovery remains"}},
            last_recovery_};
  if (!active_attempt_id_)
    return {state_ == State::Kept ? ResultStatus::Kept : ResultStatus::Reverted,
            0,
            {},
            last_recovery_};
  const auto id = *active_attempt_id_;
  if (close_policy_ == ClosePolicy::RevertActive)
    return Restore(id, "preview-close",
                   "active preview closed and was reverted");
  active_attempt_id_.reset();
  state_ = State::RecoveryRequired;
  last_recovery_ =
      Breadcrumb("preview-close",
                 "active preview closed without automatic restore", false);
  return {ResultStatus::RestoreFailed,
          id,
          {{"", "close policy requires external display recovery"}},
          last_recovery_};
}

State Session::state() const { return state_; }
std::optional<std::uint64_t> Session::active_attempt_id() const {
  return active_attempt_id_;
}
const std::optional<Snapshot> &Session::snapshot() const { return snapshot_; }
const std::optional<RecoveryBreadcrumb> &Session::last_recovery() const {
  return last_recovery_;
}

Result Session::Restore(std::uint64_t id, std::string stage,
                        std::string detail) {
  if (transition_in_progress_ || state_ != State::AwaitingDecision ||
      active_attempt_id_ != id)
    return Reject(id, "attempt is not the active preview");
  if (restore_attempted_)
    return Reject(id, "restore was already attempted");
  Guard guard(transition_in_progress_);
  restore_attempted_ = true;
  active_attempt_id_.reset();
  auto result = InvokeRestore(restore_, snapshot_->effective, affected_ids_);
  if (!result.ok()) {
    state_ = State::RecoveryRequired;
    last_recovery_ =
        Breadcrumb(std::move(stage),
                   detail + "; restoring effective snapshot failed", false);
    return {ResultStatus::RestoreFailed, id, std::move(result.diagnostics),
            last_recovery_};
  }
  state_ = State::Reverted;
  return {ResultStatus::Reverted, id, {}, {}};
}

Result Session::Reject(std::uint64_t id, std::string message) const {
  return {
      ResultStatus::Rejected, id, {{"", std::move(message)}}, last_recovery_};
}

RecoveryBreadcrumb Session::Breadcrumb(std::string stage, std::string detail,
                                       bool retained) const {
  RecoveryBreadcrumb result;
  if (!snapshot_)
    return result;
  result.baseline_revision = snapshot_->baseline_revision;
  result.stage = std::move(stage);
  result.detail = std::move(detail);
  result.last_known_good_retained = retained;
  result.stable_ids = affected_ids_;
  for (const auto &id : affected_ids_) {
    const auto found = snapshot_->domains.find(id);
    const std::string domain =
        found == snapshot_->domains.end() ? "unknown" : found->second;
    if (std::find(result.domains.begin(), result.domains.end(), domain) ==
        result.domains.end())
      result.domains.push_back(domain);
  }
  return result;
}
} // namespace thps::settings_preview_session
