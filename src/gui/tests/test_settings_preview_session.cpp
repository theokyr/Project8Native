#include "../src/settings_preview_session.h"

#include <cstdlib>
#include <iostream>
#include <limits>

using namespace thps::settings_preview_session;

namespace {

void Check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

ValidationResult Ok(const Values &) { return {}; }
ValidationResult RestoreOk(const Values &, std::span<const std::string>) {
  return {};
}

Snapshot DisplaySnapshot() {
  return {41,
          {{"display.mode", "windowed"}, {"audio.volume", "8"}},
          {{"display.mode", "borderless"}, {"audio.volume", "8"}},
          {{"display.mode", "fullscreen"}, {"audio.volume", "8"}},
          {{"display.mode", "display"}, {"audio.volume", "audio"}}};
}

Snapshot EffectiveOnlyDisplayChangeSnapshot() {
  return {42,
          {{"display.mode", "windowed"}},
          {{"display.mode", "borderless"}},
          {{"display.mode", "windowed"}},
          {{"display.mode", "display"}}};
}

void TestStartKeepAndReplayFailClosed() {
  auto now = Clock::time_point{};
  std::uint64_t revision = 41;
  int applies = 0;
  int restores = 0;
  Session session([&] { return now; }, [&] { return revision; }, Ok,
                  [&](const Values &candidate) {
                    ++applies;
                    Check(candidate.at("display.mode") == "fullscreen",
                          "apply receives complete candidate");
                    return ValidationResult{};
                  },
                  [&](const Values &, std::span<const std::string>) {
                    ++restores;
                    return ValidationResult{};
                  },
                  ClosePolicy::RevertActive);
  const auto started =
      session.Start(DisplaySnapshot(), std::chrono::seconds(15));
  Check(started.status == ResultStatus::Started && started.attempt_id != 0,
        "start creates an attempt");
  Check(session.state() == State::AwaitingDecision && applies == 1,
        "successful apply awaits decision");
  Check(session.Keep(started.attempt_id + 1).status == ResultStatus::Rejected,
        "stale keep fails closed");
  Check(session.Keep(started.attempt_id).status == ResultStatus::Kept,
        "current attempt can be kept");
  Check(session.Keep(started.attempt_id).status == ResultStatus::Rejected &&
            session.Revert(started.attempt_id).status == ResultStatus::Rejected,
        "replayed terminal actions are idempotent");
  Check(restores == 0, "kept preview is not restored");
}

void TestPrevalidationAndNestedStartAreAtomic() {
  auto now = Clock::time_point{};
  std::uint64_t revision = 41;
  int applies = 0;
  Session *session_pointer = nullptr;
  bool nested_rejected = false;
  Session session([&] { return now; }, [&] { return revision; },
                  [&](const Values &) {
                    nested_rejected =
                        session_pointer
                            ->Start(DisplaySnapshot(), std::chrono::seconds(1))
                            .status == ResultStatus::Rejected;
                    return ValidationResult{{{"display.mode", "unsupported"}}};
                  },
                  [&](const Values &) {
                    ++applies;
                    return ValidationResult{};
                  },
                  RestoreOk, ClosePolicy::RevertActive);
  session_pointer = &session;
  const auto rejected =
      session.Start(DisplaySnapshot(), std::chrono::seconds(10));
  Check(rejected.status == ResultStatus::Rejected && nested_rejected,
        "nested attempt and invalid candidate are rejected");
  Check(applies == 0 && session.state() == State::Idle &&
            !session.active_attempt_id(),
        "prevalidation failure changes no preview state");
}

void TestTimeoutRestoresEffectiveExactlyOnce() {
  auto now = Clock::time_point{};
  std::uint64_t revision = 41;
  int restores = 0;
  Values restored;
  Session session([&] { return now; }, [&] { return revision; }, Ok, Ok,
                  [&](const Values &values, std::span<const std::string> ids) {
                    ++restores;
                    restored = values;
                    Check(ids.size() == 1 && ids.front() == "display.mode",
                          "restore receives only affected IDs");
                    return ValidationResult{};
                  },
                  ClosePolicy::RevertActive);
  const auto id =
      session.Start(DisplaySnapshot(), std::chrono::seconds(5)).attempt_id;
  now += std::chrono::seconds(4);
  Check(session.Timeout(id).status == ResultStatus::NotDue,
        "early timeout does not restore");
  now += std::chrono::seconds(1);
  Check(session.Timeout(id).status == ResultStatus::Reverted,
        "deadline timeout reverts");
  Check(restores == 1 && restored == DisplaySnapshot().effective,
        "timeout restores the page-entry effective snapshot exactly once");
  Check(session.Timeout(id).status == ResultStatus::Rejected && restores == 1,
        "replayed timeout cannot restore twice");

  Session explicit_revert([&] { return now; }, [&] { return revision; }, Ok, Ok,
                          [&](const Values &, std::span<const std::string>) {
                            ++restores;
                            return ValidationResult{};
                          },
                          ClosePolicy::RevertActive);
  const auto revert_id =
      explicit_revert.Start(DisplaySnapshot(), std::chrono::seconds(5))
          .attempt_id;
  Check(explicit_revert.Revert(revert_id).status == ResultStatus::Reverted &&
            restores == 2,
        "explicit revert restores once");
}

void TestInterruptFailureRetainsDomainRecovery() {
  auto now = Clock::time_point{};
  std::uint64_t revision = 41;
  int restores = 0;
  Session session([&] { return now; }, [&] { return revision; }, Ok, Ok,
                  [&](const Values &, std::span<const std::string>) {
                    ++restores;
                    return ValidationResult{{{"display.mode", "device lost"}}};
                  },
                  ClosePolicy::RevertActive);
  const auto id =
      session.Start(DisplaySnapshot(), std::chrono::seconds(5)).attempt_id;
  const auto failed = session.Interrupt(id, "focus loss");
  Check(failed.status == ResultStatus::RestoreFailed && restores == 1,
        "interruption reports restore failure");
  Check(session.state() == State::RecoveryRequired && failed.recovery &&
            failed.recovery->baseline_revision == 41 &&
            failed.recovery->domains == std::vector<std::string>{"display"} &&
            failed.recovery->stable_ids ==
                std::vector<std::string>{"display.mode"} &&
            !failed.recovery->last_known_good_retained,
        "restore failure retains scoped recovery breadcrumb");
  Check(session.Revert(id).status == ResultStatus::Rejected && restores == 1,
        "recovery state cannot repeat restore");
}

void TestApplyFailureAndClosePolicies() {
  auto now = Clock::time_point{};
  std::uint64_t revision = 41;
  Session apply_failure([&] { return now; }, [&] { return revision; }, Ok,
                        [](const Values &) {
                          return ValidationResult{
                              {{"display.mode", "apply failed"}}};
                        },
                        RestoreOk, ClosePolicy::RevertActive);
  const auto failed =
      apply_failure.Start(DisplaySnapshot(), std::chrono::seconds(2));
  Check(failed.status == ResultStatus::ApplyFailed && failed.recovery &&
            failed.recovery->domains == std::vector<std::string>{"display"} &&
            apply_failure.state() == State::RecoveryRequired,
        "apply failure records display recovery uncertainty");

  int destructor_restores = 0;
  {
    Session session([&] { return now; }, [&] { return revision; }, Ok, Ok,
                    [&](const Values &, std::span<const std::string>) {
                      ++destructor_restores;
                      return ValidationResult{};
                    },
                    ClosePolicy::RevertActive);
    session.Start(DisplaySnapshot(), std::chrono::seconds(2));
  }
  Check(destructor_restores == 1,
        "default nonthrowing destructor reverts an active preview");

  int policy_restores = 0;
  Session external_recovery([&] { return now; }, [&] { return revision; }, Ok,
                            Ok,
                            [&](const Values &, std::span<const std::string>) {
                              ++policy_restores;
                              return ValidationResult{};
                            },
                            ClosePolicy::MarkRecoveryRequired);
  const auto id =
      external_recovery.Start(DisplaySnapshot(), std::chrono::seconds(2))
          .attempt_id;
  const auto closed = external_recovery.Close();
  Check(closed.attempt_id == id &&
            closed.status == ResultStatus::RestoreFailed &&
            external_recovery.state() == State::RecoveryRequired &&
            policy_restores == 0 && closed.recovery,
        "explicit external-recovery close policy leaves a breadcrumb");
  Check(external_recovery.Close().status == ResultStatus::Rejected,
        "close is idempotent");
}

void TestRevisionConflictClockFailureAndInterruptionClasses() {
  auto now = Clock::time_point{};
  std::uint64_t revision = 41;
  int restores = 0;
  Session conflict([&] { return now; }, [&] { return revision; }, Ok, Ok,
                   [&](const Values &, std::span<const std::string>) {
                     ++restores;
                     return ValidationResult{};
                   },
                   ClosePolicy::RevertActive);
  const auto id =
      conflict.Start(DisplaySnapshot(), std::chrono::seconds(5)).attempt_id;
  revision = 42;
  const auto kept = conflict.Keep(id);
  Check(kept.status == ResultStatus::RevisionConflict && restores == 1 &&
            kept.recovery && kept.recovery->last_known_good_retained,
        "revision conflict restores instead of keeping stale preview");

  int applies = 0;
  Session broken_clock([]() -> Clock::time_point { throw 1; },
                       [&] { return revision; }, Ok,
                       [&](const Values &) {
                         ++applies;
                         return ValidationResult{};
                       },
                       RestoreOk, ClosePolicy::RevertActive);
  Check(broken_clock.Start(DisplaySnapshot(), std::chrono::seconds(1)).status ==
                ResultStatus::Rejected &&
            applies == 0 && broken_clock.state() == State::Idle,
        "clock failure fails closed before applying candidate");

  for (const char *reason : {"sign-out", "disconnect", "suspend"}) {
    revision = 41;
    Session interrupted([&] { return now; }, [&] { return revision; }, Ok, Ok,
                        [&](const Values &, std::span<const std::string>) {
                          ++restores;
                          return ValidationResult{};
                        },
                        ClosePolicy::RevertActive);
    const auto interrupt_id =
        interrupted.Start(DisplaySnapshot(), std::chrono::seconds(5))
            .attempt_id;
    Check(interrupted.Interrupt(interrupt_id, reason).status ==
              ResultStatus::Reverted,
          "named lifecycle interruption reverts");
  }
  Check(restores == 4, "all named interruption classes restore exactly once");

  Session effective_scope([&] { return now; }, [&] { return revision; }, Ok, Ok,
                          [](const Values &, std::span<const std::string>) {
                            return ValidationResult{
                                {{"display.mode", "restore failed"}}};
                          },
                          ClosePolicy::RevertActive);
  const auto effective_id =
      effective_scope
          .Start(EffectiveOnlyDisplayChangeSnapshot(), std::chrono::seconds(5))
          .attempt_id;
  const auto effective_failure = effective_scope.Revert(effective_id);
  Check(effective_failure.recovery &&
            effective_failure.recovery->stable_ids ==
                std::vector<std::string>{"display.mode"} &&
            effective_failure.recovery->domains ==
                std::vector<std::string>{"display"},
        "recovery scope compares preview candidate with effective state");
}

void TestKeepGuardsDeadlineClockAndReentrancy() {
  auto now = Clock::time_point{};
  std::uint64_t revision = 41;
  int restores = 0;
  bool clock_throws = false;
  Session *session_pointer = nullptr;
  bool nested_revert_rejected = false;
  bool nested_close_rejected = false;
  Session session(
      [&] {
        if (clock_throws)
          throw 1;
        return now;
      },
      [&] {
        nested_revert_rejected =
            session_pointer->Revert(*session_pointer->active_attempt_id())
                .status == ResultStatus::Rejected;
        nested_close_rejected =
            session_pointer->Close().status == ResultStatus::Rejected;
        return revision;
      },
      Ok, Ok,
      [&](const Values &, std::span<const std::string>) {
        ++restores;
        return ValidationResult{};
      },
      ClosePolicy::RevertActive);
  session_pointer = &session;
  auto id =
      session.Start(DisplaySnapshot(), std::chrono::seconds(5)).attempt_id;
  Check(session.Keep(id).status == ResultStatus::Kept &&
            nested_revert_rejected && nested_close_rejected,
        "revision callback reentrancy is rejected before keep publication");

  Session deadline([&] { return now; }, [&] { return revision; }, Ok, Ok,
                   [&](const Values &, std::span<const std::string>) {
                     ++restores;
                     return ValidationResult{};
                   },
                   ClosePolicy::RevertActive);
  id = deadline.Start(DisplaySnapshot(), std::chrono::seconds(5)).attempt_id;
  now += std::chrono::seconds(5);
  Check(deadline.Keep(id).status == ResultStatus::Reverted,
        "keep at the exact deadline reverts");

  now = Clock::time_point{};
  Session clock_failure(
      [&] {
        if (clock_throws)
          throw 1;
        return now;
      },
      [&] { return revision; }, Ok, Ok,
      [&](const Values &, std::span<const std::string>) {
        ++restores;
        return ValidationResult{};
      },
      ClosePolicy::RevertActive);
  id = clock_failure.Start(DisplaySnapshot(), std::chrono::seconds(5))
           .attempt_id;
  clock_throws = true;
  Check(clock_failure.Keep(id).status == ResultStatus::Reverted,
        "keep clock failure restores and fails closed");
  Check(restores == 2,
        "deadline and clock-failure restores occur exactly once");
}

void TestRecoveryResolutionOverflowAndReentrantClose() {
  auto now = Clock::time_point{};
  std::uint64_t revision = 41;
  bool fail_apply = true;
  Session recovery([&] { return now; }, [&] { return revision; }, Ok,
                   [&](const Values &) {
                     if (fail_apply)
                       return ValidationResult{{{"", "uncertain apply"}}};
                     return ValidationResult{};
                   },
                   RestoreOk, ClosePolicy::RevertActive);
  Check(recovery.Start(DisplaySnapshot(), std::chrono::seconds(1)).status ==
            ResultStatus::ApplyFailed,
        "fixture enters recovery");
  Check(recovery.Start(DisplaySnapshot(), std::chrono::seconds(1)).status ==
            ResultStatus::Rejected,
        "unresolved recovery blocks start");
  Check(recovery.ResolveRecovery(RecoveryResolution::EffectiveRestored, {})
                .status == ResultStatus::Rejected,
        "recovery cannot be cleared without verification");
  Check(recovery.ResolveRecovery(
                    RecoveryResolution::EffectiveRestored,
                    [](RecoveryResolution, const Snapshot &,
                       std::span<const std::string> ids) {
                      Check(ids.size() == 1 && ids.front() == "display.mode",
                            "recovery verification receives affected IDs");
                      return ValidationResult{};
                    })
                .status == ResultStatus::Reverted,
        "verified effective restoration resolves recovery");
  fail_apply = false;
  Check(recovery.Start(DisplaySnapshot(), std::chrono::seconds(1)).status ==
            ResultStatus::Started,
        "resolved recovery permits a new attempt");

  Session id_overflow([&] { return now; }, [&] { return revision; }, Ok, Ok,
                      RestoreOk, ClosePolicy::RevertActive,
                      std::numeric_limits<std::uint64_t>::max());
  Check(id_overflow.Start(DisplaySnapshot(), std::chrono::seconds(1)).status ==
            ResultStatus::Rejected,
        "attempt ID wrap is rejected before apply");
  Session deadline_overflow([&] { return Clock::time_point::max(); },
                            [&] { return revision; }, Ok, Ok, RestoreOk,
                            ClosePolicy::RevertActive);
  Check(deadline_overflow.Start(DisplaySnapshot(), std::chrono::seconds(1))
                .status == ResultStatus::Rejected,
        "deadline overflow is rejected before apply");

  Session *pointer = nullptr;
  bool close_rejected = false;
  Session reentrant([&] { return now; }, [&] { return revision; }, Ok,
                    [&](const Values &) {
                      close_rejected =
                          pointer->Close().status == ResultStatus::Rejected;
                      return ValidationResult{};
                    },
                    RestoreOk, ClosePolicy::RevertActive);
  pointer = &reentrant;
  Check(reentrant.Start(DisplaySnapshot(), std::chrono::seconds(1)).status ==
                ResultStatus::Started &&
            close_rejected,
        "reentrant close cannot corrupt start publication");

  Session unresolved(
      [&] { return now; }, [&] { return revision; }, Ok,
      [](const Values &) { return ValidationResult{{{"", "apply failed"}}}; },
      RestoreOk, ClosePolicy::RevertActive);
  unresolved.Start(DisplaySnapshot(), std::chrono::seconds(1));
  Check(unresolved.Close().status == ResultStatus::RestoreFailed,
        "close reports unresolved recovery instead of reverted");
}

} // namespace

int main() {
  TestStartKeepAndReplayFailClosed();
  TestPrevalidationAndNestedStartAreAtomic();
  TestTimeoutRestoresEffectiveExactlyOnce();
  TestInterruptFailureRetainsDomainRecovery();
  TestApplyFailureAndClosePolicies();
  TestRevisionConflictClockFailureAndInterruptionClasses();
  TestKeepGuardsDeadlineClockAndReentrancy();
  TestRecoveryResolutionOverflowAndReentrantClose();
  std::cout << "settings preview session tests passed\n";
}
