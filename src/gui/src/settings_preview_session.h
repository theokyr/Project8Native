#pragma once

#include "settings_transaction.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>

namespace thps::settings_preview_session {

using Values = settings_transaction::Values;
using ValidationResult = settings_transaction::ValidationResult;
using RecoveryBreadcrumb = settings_transaction::RecoveryBreadcrumb;
using Clock = std::chrono::steady_clock;

enum class State { Idle, AwaitingDecision, Kept, Reverted, RecoveryRequired };
enum class ClosePolicy { RevertActive, MarkRecoveryRequired };
enum class RecoveryResolution { EffectiveRestored, CandidateAccepted };

struct Snapshot {
  std::uint64_t baseline_revision = 0;
  Values baseline;
  Values effective;
  Values candidate;
  std::map<std::string, std::string, std::less<>> domains;
};

enum class ResultStatus {
  Started,
  Kept,
  Reverted,
  NotDue,
  Rejected,
  ApplyFailed,
  RestoreFailed,
  RevisionConflict,
};

struct Result {
  ResultStatus status = ResultStatus::Rejected;
  std::uint64_t attempt_id = 0;
  std::vector<settings_transaction::Diagnostic> diagnostics;
  std::optional<RecoveryBreadcrumb> recovery;

  [[nodiscard]] bool ok() const {
    return status == ResultStatus::Started || status == ResultStatus::Kept ||
           status == ResultStatus::Reverted;
  }
};

using Now = std::function<Clock::time_point()>;
using CurrentRevision = std::function<std::uint64_t()>;
using Prevalidator = std::function<ValidationResult(const Values &)>;
using Applier = std::function<ValidationResult(const Values &)>;
using Restorer = std::function<ValidationResult(const Values &,
                                                std::span<const std::string>)>;
using RecoveryVerifier = std::function<ValidationResult(
    RecoveryResolution, const Snapshot &, std::span<const std::string>)>;

// Host-only coordinator for a live display preview. Callbacks must implement an
// all-or-nothing apply where possible. The coordinator nevertheless treats any
// callback failure as potentially state-changing and records recovery data.
class Session {
public:
  Session(Now now, CurrentRevision current_revision, Prevalidator prevalidate,
          Applier apply, Restorer restore, ClosePolicy close_policy,
          std::uint64_t first_attempt_id = 1);
  ~Session() noexcept;

  Session(const Session &) = delete;
  Session &operator=(const Session &) = delete;
  Session(Session &&) = delete;
  Session &operator=(Session &&) = delete;

  Result Start(Snapshot snapshot, Clock::duration decision_window);
  Result Keep(std::uint64_t attempt_id);
  Result Revert(std::uint64_t attempt_id);
  Result Timeout(std::uint64_t attempt_id);
  Result Interrupt(std::uint64_t attempt_id, std::string reason);
  Result ResolveRecovery(RecoveryResolution resolution,
                         const RecoveryVerifier &verify);
  Result Close();

  [[nodiscard]] State state() const;
  [[nodiscard]] std::optional<std::uint64_t> active_attempt_id() const;
  [[nodiscard]] const std::optional<Snapshot> &snapshot() const;
  [[nodiscard]] const std::optional<RecoveryBreadcrumb> &last_recovery() const;

private:
  Result Restore(std::uint64_t attempt_id, std::string stage,
                 std::string detail);
  Result Reject(std::uint64_t attempt_id, std::string message) const;
  RecoveryBreadcrumb Breadcrumb(std::string stage, std::string detail,
                                bool retained) const;

  Now now_;
  CurrentRevision current_revision_;
  Prevalidator prevalidate_;
  Applier apply_;
  Restorer restore_;
  ClosePolicy close_policy_;
  State state_ = State::Idle;
  std::uint64_t next_attempt_id_ = 1;
  std::optional<std::uint64_t> active_attempt_id_;
  std::optional<Snapshot> snapshot_;
  Clock::time_point deadline_{};
  bool transition_in_progress_ = false;
  bool restore_attempted_ = false;
  bool closed_ = false;
  std::vector<std::string> affected_ids_;
  std::optional<RecoveryBreadcrumb> last_recovery_;
};

} // namespace thps::settings_preview_session
