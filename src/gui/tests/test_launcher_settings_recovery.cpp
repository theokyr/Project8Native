#include "../src/launcher_settings_recovery.h"

#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace {

using thps::LauncherRecoveryAction;
using thps::LauncherRecoveryDecisionKind;
using thps::LauncherSettingsRecoveryGate;
using thps::LauncherStartupDestination;
using thps::SettingsLoadStatus;
using thps::settings_authority::LoadResult;

int failures = 0;

void Check(bool condition, const char* message) {
  if (condition) return;
  std::fprintf(stderr, "FAIL: %s\n", message);
  ++failures;
}

LoadResult Incident(SettingsLoadStatus status, bool quarantine_complete,
                    std::filesystem::path quarantine = {}) {
  LoadResult result;
  result.store_status = status;
  result.recovery = LoadResult::RecoveryIncident{
      status, "/profiles/deck/config/settings.toml", std::move(quarantine),
      quarantine_complete, {{"display.mode", 4, "invalid value"}}};
  return result;
}

LoadResult Resolved(SettingsLoadStatus status) {
  LoadResult result;
  result.loaded = true;
  result.store_status = status;
  result.snapshot.revision = 1;
  if (status == SettingsLoadStatus::Valid)
    result.snapshot.requested["display.mode"] = "true";
  return result;
}

void TestIoGateSuppressesEveryStaleAction() {
  int reloads = 0;
  LauncherSettingsRecoveryGate gate([&] {
    ++reloads;
    return Resolved(SettingsLoadStatus::Missing);
  });
  gate.Begin(Incident(SettingsLoadStatus::IoError, false));
  const auto io_controls = gate.controls();
  Check(gate.unresolved() && !gate.can_continue() &&
            !io_controls.continue_visible && io_controls.retry_visible &&
            std::string(io_controls.focus_id) == "recovery_retry",
        "IO incident is blocked with Retry focused");
  Check(gate.GuardLaunchArgv({"thps_p8_launch", "--play"}).empty(),
        "unresolved recovery makes a stale launch argv empty");
  Check(LauncherSettingsRecoveryGate::ClassifyElementAction("play") ==
                LauncherRecoveryAction::Other &&
            gate.Act(LauncherRecoveryAction::Other).kind ==
                LauncherRecoveryDecisionKind::Ignored &&
            reloads == 0 && gate.unresolved(),
        "stale Play and all ordinary actions are ignored without reload");
  Check(gate.Act(LauncherRecoveryAction::Continue).kind ==
                LauncherRecoveryDecisionKind::Ignored &&
            reloads == 0 && gate.unresolved(),
        "IO incident cannot dispatch hidden Continue");

  const auto retried = gate.Act(LauncherRecoveryAction::Retry);
  Check(reloads == 1 &&
            retried.kind == LauncherRecoveryDecisionKind::Resume &&
            retried.seed_handheld_defaults && !gate.unresolved(),
        "Retry fresh-loads Missing and resumes with the default-seed policy");
  Check(gate.GuardLaunchArgv({"thps_p8_launch", "--play"}).size() == 2,
        "resolved recovery releases launch argv unchanged");
}

void TestContinueFreshReloadAcceptsConcurrentValid() {
  int reloads = 0;
  LauncherSettingsRecoveryGate gate([&] {
    ++reloads;
    return Resolved(SettingsLoadStatus::Valid);
  });
  gate.Begin(Incident(SettingsLoadStatus::InvalidOrCorrupt, true,
                      "/profiles/deck/config/settings.toml.corrupt"));
  const auto safe_controls = gate.controls();
  Check(gate.can_continue() && safe_controls.continue_visible &&
            !safe_controls.retry_visible &&
            std::string(safe_controls.focus_id) == "recovery_continue",
        "durably quarantined incident shows and focuses Continue");
  const auto continued = gate.Act(LauncherRecoveryAction::Continue);
  Check(reloads == 1 &&
            continued.kind == LauncherRecoveryDecisionKind::Resume &&
            !continued.seed_handheld_defaults && !gate.unresolved(),
        "Continue performs fresh reload and adopts concurrent Valid settings");
}

void TestUncertainQuarantineRequiresRetryAndStaysBlockedOnFailure() {
  int reloads = 0;
  std::deque<LoadResult> loads;
  loads.push_back(Incident(SettingsLoadStatus::IoError, false));
  loads.push_back(Resolved(SettingsLoadStatus::Valid));
  LauncherSettingsRecoveryGate gate([&] {
    ++reloads;
    LoadResult next = std::move(loads.front());
    loads.pop_front();
    return next;
  });
  gate.Begin(Incident(SettingsLoadStatus::NewerVersion, false,
                      "/profiles/deck/config/settings.toml.newer"));
  Check(!gate.can_continue() &&
            gate.Act(LauncherRecoveryAction::Continue).kind ==
                LauncherRecoveryDecisionKind::Ignored &&
            reloads == 0,
        "durability-uncertain quarantine never offers functional Continue");
  Check(gate.Act(LauncherRecoveryAction::Retry).kind ==
                LauncherRecoveryDecisionKind::RemainBlocked &&
            reloads == 1 && gate.unresolved(),
        "failed IO retry refreshes incident and remains blocked");
  const auto resolved = gate.Act(LauncherRecoveryAction::Retry);
  Check(resolved.kind == LauncherRecoveryDecisionKind::Resume &&
            !resolved.seed_handheld_defaults && reloads == 2,
        "later successful retry resumes without seeding over Valid settings");
}

void TestNonReloadRecoveryActions() {
  int reloads = 0;
  LauncherSettingsRecoveryGate gate([&] {
    ++reloads;
    return Resolved(SettingsLoadStatus::Missing);
  });
  gate.Begin(Incident(SettingsLoadStatus::IoError, false));
  Check(LauncherSettingsRecoveryGate::ClassifyElementAction(
            "recovery_folder") == LauncherRecoveryAction::OpenFolder &&
            LauncherSettingsRecoveryGate::ClassifyElementAction(
                "recovery_quit") == LauncherRecoveryAction::Quit &&
            LauncherSettingsRecoveryGate::ClassifyElementAction(
                "recovery_restore_previous") ==
                LauncherRecoveryAction::RestorePrevious &&
            LauncherSettingsRecoveryGate::ClassifyElementAction("settings") ==
                LauncherRecoveryAction::Other,
        "only recovery element IDs classify as recovery actions");
  Check(gate.Act(LauncherRecoveryAction::OpenFolder).kind ==
                LauncherRecoveryDecisionKind::OpenFolder &&
            gate.Act(LauncherRecoveryAction::Quit).kind ==
                LauncherRecoveryDecisionKind::Quit &&
            reloads == 0 && gate.unresolved(),
        "Open Folder and Quit do not mutate or resolve persisted settings");
}

void TestPreviousRestoreIsIncidentScopedAndFailsClosed() {
  int reloads = 0;
  int availability_checks = 0;
  int restores = 0;
  LauncherSettingsRecoveryGate gate(
      [&] {
        ++reloads;
        return Resolved(SettingsLoadStatus::Missing);
      },
      [&] {
        ++availability_checks;
        return true;
      },
      [&] {
        ++restores;
        return Resolved(SettingsLoadStatus::Valid);
      });

  Check(gate.Act(LauncherRecoveryAction::RestorePrevious).kind ==
                LauncherRecoveryDecisionKind::Ignored &&
            availability_checks == 0 && restores == 0,
        "restore is inert without an unresolved startup incident");
  gate.Begin(Incident(SettingsLoadStatus::InvalidOrCorrupt, true,
                      "/profiles/deck/config/settings.toml.corrupt"));
  const auto continuable_controls = gate.controls();
  Check(!continuable_controls.continue_visible &&
            !continuable_controls.retry_visible &&
            continuable_controls.restore_previous_visible &&
            std::string(continuable_controls.focus_id) ==
                "recovery_restore_previous" &&
            availability_checks == 1,
        "a valid previous file exclusively exposes and focuses restore over Continue");
  Check(gate.Act(LauncherRecoveryAction::Continue).kind ==
                LauncherRecoveryDecisionKind::Ignored &&
            gate.Act(LauncherRecoveryAction::Retry).kind ==
                LauncherRecoveryDecisionKind::Ignored &&
            reloads == 0 && availability_checks == 1 && gate.unresolved(),
        "hidden stale Continue and Retry fail closed while restore is available");
  const auto restored = gate.Act(LauncherRecoveryAction::RestorePrevious);
  Check(restored.kind == LauncherRecoveryDecisionKind::Resume &&
            !restored.seed_handheld_defaults && restores == 1 && reloads == 0 &&
            !gate.unresolved(),
        "restored Valid authority resumes without default seeding or a second reload");
  Check(gate.Act(LauncherRecoveryAction::RestorePrevious).kind ==
                LauncherRecoveryDecisionKind::Ignored &&
            restores == 1,
        "a stale restore action fails closed after recovery resolves");

  bool available = true;
  int failing_reloads = 0;
  LauncherSettingsRecoveryGate failing(
      [&] {
        ++failing_reloads;
        return Resolved(SettingsLoadStatus::Missing);
      },
      [&] { return available; },
      [&] {
        ++restores;
        available = false;
        return Incident(SettingsLoadStatus::IoError, false);
      });
  failing.Begin(Incident(SettingsLoadStatus::IoError, false));
  const auto blocked_controls = failing.controls();
  Check(!blocked_controls.continue_visible &&
            !blocked_controls.retry_visible &&
            blocked_controls.restore_previous_visible &&
            std::string(blocked_controls.focus_id) ==
                "recovery_restore_previous",
        "a valid previous file exclusively exposes restore over blocked Retry");
  Check(failing.Act(LauncherRecoveryAction::Continue).kind ==
                LauncherRecoveryDecisionKind::Ignored &&
            failing.Act(LauncherRecoveryAction::Retry).kind ==
                LauncherRecoveryDecisionKind::Ignored &&
            failing_reloads == 0 && failing.unresolved(),
        "hidden stale actions cannot reload a noncontinuable incident");
  const auto failed = failing.Act(LauncherRecoveryAction::RestorePrevious);
  Check(failed.kind == LauncherRecoveryDecisionKind::RemainBlocked &&
            !failed.seed_handheld_defaults && failing.unresolved() &&
            !failing.controls().restore_previous_visible,
        "failed restore remains blocked and refreshes stale availability");
  Check(failing.Act(LauncherRecoveryAction::RestorePrevious).kind ==
                LauncherRecoveryDecisionKind::Ignored,
        "a restore action fails closed once its previous file is unavailable");
}

void TestMissingReloadCannotRaceANewlyAvailablePreviousFile() {
  int availability_checks = 0;
  LauncherSettingsRecoveryGate gate(
      [] { return Resolved(SettingsLoadStatus::Missing); },
      [&] {
        ++availability_checks;
        return availability_checks >= 2;
      },
      [] { return Resolved(SettingsLoadStatus::Valid); });
  gate.Begin(Incident(SettingsLoadStatus::IoError, false));
  Check(!gate.controls().restore_previous_visible &&
            std::string(gate.controls().focus_id) == "recovery_retry",
        "initially unavailable previous settings keep Retry focused");

  const auto retried = gate.Act(LauncherRecoveryAction::Retry);
  const auto refreshed = gate.controls();
  Check(retried.kind == LauncherRecoveryDecisionKind::RemainBlocked &&
            !retried.seed_handheld_defaults && gate.unresolved() &&
            refreshed.restore_previous_visible &&
            std::string(refreshed.focus_id) == "recovery_restore_previous" &&
            availability_checks == 2,
        "Missing reload rechecks a newly available previous file before seeding defaults");

  int failed_checks = 0;
  LauncherSettingsRecoveryGate failed_reload(
      [] { return Incident(SettingsLoadStatus::IoError, false); },
      [&] { return ++failed_checks >= 2; },
      [] { return Resolved(SettingsLoadStatus::Valid); });
  failed_reload.Begin(Incident(SettingsLoadStatus::IoError, false));
  const auto failed = failed_reload.Act(LauncherRecoveryAction::Retry);
  Check(failed.kind == LauncherRecoveryDecisionKind::RemainBlocked &&
            failed_reload.controls().restore_previous_visible &&
            std::string(failed_reload.controls().focus_id) ==
                "recovery_restore_previous" &&
            failed_checks == 2,
        "failed ordinary reload refreshes newly available previous settings");
}

void TestOrdinaryStartupRouting() {
  Check(thps::ChooseOrdinaryStartupDestination(true) ==
                LauncherStartupDestination::Home &&
            thps::ChooseOrdinaryStartupDestination(false) ==
                LauncherStartupDestination::FirstRun,
        "post-resolution routing preserves installed home and uninstalled first-run");
}

}  // namespace

int main() {
  TestIoGateSuppressesEveryStaleAction();
  TestContinueFreshReloadAcceptsConcurrentValid();
  TestUncertainQuarantineRequiresRetryAndStaysBlockedOnFailure();
  TestNonReloadRecoveryActions();
  TestPreviousRestoreIsIncidentScopedAndFailsClosed();
  TestMissingReloadCannotRaceANewlyAvailablePreviousFile();
  TestOrdinaryStartupRouting();
  return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
