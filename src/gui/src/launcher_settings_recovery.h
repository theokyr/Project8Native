#pragma once

#include "settings_authority.h"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace thps {

enum class LauncherRecoveryAction {
  Continue,
  Retry,
  RestorePrevious,
  OpenFolder,
  Quit,
  Other,
};

enum class LauncherRecoveryDecisionKind {
  Ignored,
  RemainBlocked,
  OpenFolder,
  Quit,
  Resume,
};

struct LauncherRecoveryDecision {
  LauncherRecoveryDecisionKind kind = LauncherRecoveryDecisionKind::Ignored;
  bool seed_handheld_defaults = false;
};

struct LauncherRecoveryControls {
  bool continue_visible = false;
  bool retry_visible = true;
  bool restore_previous_visible = false;
  const char* focus_id = "recovery_retry";
};

enum class LauncherStartupDestination { Home, FirstRun };
[[nodiscard]] LauncherStartupDestination ChooseOrdinaryStartupDestination(
    bool installed);

// The executable launcher's pre-title recovery state machine, separated from
// RmlUi so its fail-closed action and reload policy can be executed in tests.
// It owns no persistence operation: only Authority::Reload can resolve it.
class LauncherSettingsRecoveryGate final {
 public:
  using Reloader = std::function<settings_authority::LoadResult()>;
  using PreviousAvailable = std::function<bool()>;
  using PreviousRestorer = std::function<settings_authority::LoadResult()>;

  explicit LauncherSettingsRecoveryGate(
      Reloader reload, PreviousAvailable previous_available = {},
      PreviousRestorer restore_previous = {});

  void Begin(settings_authority::LoadResult failed_load);
  [[nodiscard]] bool unresolved() const { return incident_.has_value(); }
  [[nodiscard]] bool can_continue() const;
  [[nodiscard]] const settings_authority::LoadResult::RecoveryIncident*
  incident() const;
  [[nodiscard]] LauncherRecoveryControls controls() const;
  [[nodiscard]] static LauncherRecoveryAction ClassifyElementAction(
      std::string_view element_id);
  [[nodiscard]] std::vector<std::string> GuardLaunchArgv(
      std::vector<std::string> argv) const;

  // Hidden/stale launcher actions map to Other and cannot escape the gate.
  LauncherRecoveryDecision Act(LauncherRecoveryAction action);

 private:
  void RefreshPreviousAvailability();

  Reloader reload_;
  PreviousAvailable previous_available_;
  PreviousRestorer restore_previous_;
  std::optional<settings_authority::LoadResult::RecoveryIncident> incident_;
  bool previous_available_now_ = false;
};

}  // namespace thps
