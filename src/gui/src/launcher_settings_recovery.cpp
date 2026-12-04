#include "launcher_settings_recovery.h"

#include <utility>

namespace thps {

LauncherStartupDestination ChooseOrdinaryStartupDestination(bool installed) {
  return installed ? LauncherStartupDestination::Home
                   : LauncherStartupDestination::FirstRun;
}

LauncherSettingsRecoveryGate::LauncherSettingsRecoveryGate(
    Reloader reload, PreviousAvailable previous_available,
    PreviousRestorer restore_previous)
    : reload_(std::move(reload)),
      previous_available_(std::move(previous_available)),
      restore_previous_(std::move(restore_previous)) {}

void LauncherSettingsRecoveryGate::Begin(
    settings_authority::LoadResult failed_load) {
  incident_ = std::move(failed_load.recovery);
  RefreshPreviousAvailability();
}

void LauncherSettingsRecoveryGate::RefreshPreviousAvailability() {
  previous_available_now_ = false;
  if (incident_ && previous_available_) {
    try {
      previous_available_now_ = previous_available_();
    } catch (...) {
      previous_available_now_ = false;
    }
  }
}

bool LauncherSettingsRecoveryGate::can_continue() const {
  return incident_ && incident_->quarantine_succeeded();
}

const settings_authority::LoadResult::RecoveryIncident*
LauncherSettingsRecoveryGate::incident() const {
  return incident_ ? &*incident_ : nullptr;
}

LauncherRecoveryControls LauncherSettingsRecoveryGate::controls() const {
  const bool continuation = can_continue();
  return {continuation && !previous_available_now_,
          !continuation && !previous_available_now_, previous_available_now_,
          previous_available_now_
              ? "recovery_restore_previous"
              : (continuation ? "recovery_continue" : "recovery_retry")};
}

LauncherRecoveryAction LauncherSettingsRecoveryGate::ClassifyElementAction(
    std::string_view element_id) {
  if (element_id == "recovery_continue") return LauncherRecoveryAction::Continue;
  if (element_id == "recovery_retry") return LauncherRecoveryAction::Retry;
  if (element_id == "recovery_restore_previous")
    return LauncherRecoveryAction::RestorePrevious;
  if (element_id == "recovery_folder") return LauncherRecoveryAction::OpenFolder;
  if (element_id == "recovery_quit" || element_id == "back")
    return LauncherRecoveryAction::Quit;
  return LauncherRecoveryAction::Other;
}

std::vector<std::string> LauncherSettingsRecoveryGate::GuardLaunchArgv(
    std::vector<std::string> argv) const {
  return unresolved() ? std::vector<std::string>{} : std::move(argv);
}

LauncherRecoveryDecision LauncherSettingsRecoveryGate::Act(
    LauncherRecoveryAction action) {
  if (!incident_) return {};
  if (action == LauncherRecoveryAction::OpenFolder)
    return {LauncherRecoveryDecisionKind::OpenFolder, false};
  if (action == LauncherRecoveryAction::Quit)
    return {LauncherRecoveryDecisionKind::Quit, false};
  if (action == LauncherRecoveryAction::Other)
    return {};
  if (previous_available_now_ &&
      (action == LauncherRecoveryAction::Continue ||
       action == LauncherRecoveryAction::Retry))
    return {};
  if (action == LauncherRecoveryAction::Continue && !can_continue()) return {};

  if (action == LauncherRecoveryAction::RestorePrevious) {
    if (!previous_available_now_ || !restore_previous_) return {};
    settings_authority::LoadResult loaded;
    try {
      loaded = restore_previous_();
    } catch (...) {
      loaded.loaded = false;
    }
    if (loaded.loaded && loaded.store_status == SettingsLoadStatus::Valid) {
      incident_.reset();
      previous_available_now_ = false;
      return {LauncherRecoveryDecisionKind::Resume, false};
    }
    if (loaded.recovery) incident_ = std::move(loaded.recovery);
    RefreshPreviousAvailability();
    return {LauncherRecoveryDecisionKind::RemainBlocked, false};
  }

  settings_authority::LoadResult loaded = reload_();
  if (!loaded.loaded || (loaded.store_status != SettingsLoadStatus::Missing &&
                         loaded.store_status != SettingsLoadStatus::Valid)) {
    if (loaded.recovery) incident_ = std::move(loaded.recovery);
    RefreshPreviousAvailability();
    return {LauncherRecoveryDecisionKind::RemainBlocked, false};
  }

  if (loaded.store_status == SettingsLoadStatus::Missing) {
    RefreshPreviousAvailability();
    if (previous_available_now_)
      return {LauncherRecoveryDecisionKind::RemainBlocked, false};
  }

  const bool seed = loaded.store_status == SettingsLoadStatus::Missing;
  incident_.reset();
  previous_available_now_ = false;
  return {LauncherRecoveryDecisionKind::Resume, seed};
}

}  // namespace thps
