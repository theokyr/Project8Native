#pragma once

#include "launcher_settings_model.h"
#include "settings_transaction.h"

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace thps {

namespace settings_menu_detail {
[[nodiscard]] bool IsCompatibleSubtitlesDefinition(
    const setting_schema::SettingDefinition& definition) noexcept;
[[nodiscard]] bool IsCompatibleTrickStringDefinition(
    const setting_schema::SettingDefinition& definition) noexcept;
[[nodiscard]] bool IsCompatibleBrightnessDefinition(
    const setting_schema::SettingDefinition& definition) noexcept;
}

enum class SettingsMenuPhase {
  Editing,
  AwaitingBackChoice,
  AwaitingApplyRecovery,
  AwaitingRestartChoice,
  ReviewingRestart,
};

enum class ApplyRecoveryKind {
  RevisionConflict,
  SaveFailed,
  DurabilityUncertain,
};

enum class SettingsMenuActionStatus {
  Rejected,
  Updated,
  Prompt,
  Navigate,
  Stay,
  RestartAccepted,
  RestartUnavailable,
};

enum class RestartChoice { Now, Later, Review };
using RestartRequester = std::function<bool()>;

struct SettingsMenuView {
  SettingsMenuView() = default;
  SettingsMenuView(std::uint64_t session, std::uint64_t revision,
                   std::uint64_t baseline, bool performance, bool is_dirty,
                   SettingsMenuPhase current_phase = SettingsMenuPhase::Editing)
      : session_id(session),
        view_revision(revision),
        baseline_revision(baseline),
        performance_enabled(performance),
        dirty(is_dirty),
        phase(current_phase) {}

  std::uint64_t session_id = 0;
  std::uint64_t view_revision = 0;
  std::uint64_t baseline_revision = 0;
  bool performance_enabled = true;
  std::optional<std::string> window_size;
  std::optional<int> monitor;
  std::optional<bool> fullscreen;
  std::string output_fit = "preserve_aspect";
  // `false` means the current process supplied no trustworthy launch-request
  // witness.  When true, absent typed fields mean the corresponding request
  // was sparse (GAME DEFAULT), rather than UNKNOWN.
  bool display_startup_effective_known = false;
  std::optional<std::string> effective_window_size;
  std::optional<int> effective_monitor;
  std::optional<bool> effective_fullscreen;
  // Read once from the registered presenter cvar for this process. Absence is
  // the only Unknown state and can never be rewritten by a draft or commit.
  std::optional<std::string> effective_output_fit;
  std::optional<bool> effective_performance_enabled;
  // This is the title-save-owned logical enable state for local player/skater
  // slot 0. The baseline and preview remain outside the launcher settings map;
  // Apply hands the verified value to the title's native save path.
  std::optional<bool> rumble_baseline;
  std::optional<bool> rumble_preview;
  std::optional<double> output_gain_baseline;
  std::optional<double> output_gain_preview;
  // Logical title-save-owned state: true means global flag 462 is clear.
  // The title bridge is solely responsible for physical reads and writes.
  std::optional<bool> subtitles_baseline;
  std::optional<bool> subtitles_preview;
  // Logical title-save-owned state: true means global flag 417 is clear.
  std::optional<bool> trick_string_baseline;
  std::optional<bool> trick_string_preview;
  // Exact current-session title value. Absence means live QB readback is
  // unavailable; the retail cold default must never be substituted here.
  std::optional<int> brightness_baseline;
  std::optional<int> brightness_preview;
  bool brightness_restore_required = false;
  bool restart_required = false;
  bool dirty = false;
  SettingsMenuPhase phase = SettingsMenuPhase::Editing;
  std::optional<ApplyRecoveryKind> apply_recovery;
};

struct SettingsMenuActionResult {
  SettingsMenuActionResult() = default;
  SettingsMenuActionResult(
      bool is_accepted, std::optional<SettingsMenuView> current_view,
      std::vector<settings_transaction::Diagnostic> current_diagnostics,
      SettingsMenuActionStatus current_status =
          SettingsMenuActionStatus::Rejected,
      settings_transaction::ApplyResult apply_result = {},
      std::optional<setting_schema::Lifecycle> lifecycle = std::nullopt,
      std::optional<ApplyRecoveryKind> recovery_kind = std::nullopt)
      : accepted(is_accepted),
        view(std::move(current_view)),
        diagnostics(std::move(current_diagnostics)),
        status(current_status),
        apply(std::move(apply_result)),
        required_lifecycle(lifecycle),
        apply_recovery(recovery_kind) {}

  bool accepted = false;
  std::optional<SettingsMenuView> view;
  std::vector<settings_transaction::Diagnostic> diagnostics;
  SettingsMenuActionStatus status = SettingsMenuActionStatus::Rejected;
  settings_transaction::ApplyResult apply;
  std::optional<setting_schema::Lifecycle> required_lifecycle;
  std::optional<ApplyRecoveryKind> apply_recovery;
};

// Owns the uncommitted settings draft for one title-menu visit. Reopening the
// Settings page during that visit returns the same view until navigation or
// shutdown cancellation closes it.
class SettingsMenuSession {
 public:
  [[nodiscard]] std::optional<SettingsMenuView>
  Begin(settings_transaction::Snapshot snapshot);
  [[nodiscard]] std::optional<SettingsMenuView>
  Begin(settings_transaction::Snapshot snapshot,
        std::optional<settings_authority::Values> startup_effective,
        bool display_startup_effective_known = false,
        std::optional<bool> current_run_present_letterbox = std::nullopt);
  [[nodiscard]] std::optional<SettingsMenuView> current_view() const;

  [[nodiscard]] SettingsMenuActionResult
  TogglePerformance(std::uint64_t session_id, std::uint64_t view_revision);

  // The title hook attaches the first verified retail readback and records a
  // preview only after a retail write has itself been read back successfully.
  [[nodiscard]] SettingsMenuActionResult AttachCurrentRunRumble(
      std::uint64_t session_id, std::uint64_t view_revision, bool observed);
  [[nodiscard]] SettingsMenuActionResult RecordCurrentRunRumblePreview(
      std::uint64_t session_id, std::uint64_t view_revision, bool observed);
  [[nodiscard]] std::optional<bool> CurrentRunRumbleRestoreTarget(
      std::uint64_t session_id, std::uint64_t view_revision) const;
  [[nodiscard]] SettingsMenuActionResult AttachCurrentRunOutputGain(
      std::uint64_t session_id, std::uint64_t view_revision, double observed);
  [[nodiscard]] SettingsMenuActionResult RecordCurrentRunOutputGainPreview(
      std::uint64_t session_id, std::uint64_t view_revision, double observed);
  [[nodiscard]] std::optional<double> CurrentRunOutputGainRestoreTarget(
      std::uint64_t session_id, std::uint64_t view_revision) const;
  [[nodiscard]] SettingsMenuActionResult AttachCurrentRunSubtitles(
      std::uint64_t session_id, std::uint64_t view_revision, bool observed);
  [[nodiscard]] SettingsMenuActionResult RecordCurrentRunSubtitlesPreview(
      std::uint64_t session_id, std::uint64_t view_revision, bool observed);
  [[nodiscard]] std::optional<bool> CurrentRunSubtitlesRestoreTarget(
      std::uint64_t session_id, std::uint64_t view_revision) const;
  [[nodiscard]] SettingsMenuActionResult AttachCurrentRunTrickString(
      std::uint64_t session_id, std::uint64_t view_revision, bool observed);
  [[nodiscard]] SettingsMenuActionResult RecordCurrentRunTrickStringPreview(
      std::uint64_t session_id, std::uint64_t view_revision, bool observed);
  [[nodiscard]] std::optional<bool> CurrentRunTrickStringRestoreTarget(
      std::uint64_t session_id, std::uint64_t view_revision) const;
  [[nodiscard]] SettingsMenuActionResult AttachCurrentRunBrightness(
      std::uint64_t session_id, std::uint64_t view_revision, int observed);
  [[nodiscard]] SettingsMenuActionResult RecordCurrentRunBrightnessPreview(
      std::uint64_t session_id, std::uint64_t view_revision, int observed);
  [[nodiscard]] SettingsMenuActionResult MarkCurrentRunBrightnessRestoreRequired(
      std::uint64_t session_id, std::uint64_t view_revision,
      std::optional<int> observed);
  [[nodiscard]] std::optional<int> CurrentRunBrightnessRestoreTarget(
      std::uint64_t session_id, std::uint64_t view_revision) const;

  [[nodiscard]] SettingsMenuActionResult
  CycleWindowSize(std::uint64_t session_id, std::uint64_t view_revision);
  [[nodiscard]] SettingsMenuActionResult
  CycleMonitor(std::uint64_t session_id, std::uint64_t view_revision,
               const std::vector<DisplayOption>& displays);
  [[nodiscard]] SettingsMenuActionResult
  CycleFullscreen(std::uint64_t session_id, std::uint64_t view_revision);
  [[nodiscard]] SettingsMenuActionResult
  CycleOutputFit(std::uint64_t session_id, std::uint64_t view_revision);

  [[nodiscard]] SettingsMenuActionResult
  RequestBack(std::uint64_t session_id, std::uint64_t view_revision);

  [[nodiscard]] SettingsMenuActionResult ResolveBack(
      std::uint64_t session_id, std::uint64_t view_revision,
      settings_transaction::DirtyNavigationChoice choice,
      std::uint64_t current_revision,
      const settings_transaction::Validator& prevalidate,
      const settings_transaction::Committer& commit,
      bool rumble_restore_confirmed = false,
      bool output_gain_restore_confirmed = false,
      bool subtitles_restore_confirmed = false,
      bool trick_string_restore_confirmed = false,
      bool brightness_restore_confirmed = false);

  [[nodiscard]] SettingsMenuActionResult ResolveRestart(
      std::uint64_t session_id, std::uint64_t view_revision,
      RestartChoice choice, const RestartRequester& request_restart = {});

  [[nodiscard]] SettingsMenuActionResult ReviewBack(
      std::uint64_t session_id, std::uint64_t view_revision);

  [[nodiscard]] SettingsMenuActionResult ResolveApplyRecovery(
      std::uint64_t session_id, std::uint64_t view_revision);

  // Cancellation never persists. Dirty live previews may close only after
  // each owning bridge confirms restoration, or while the process is
  // terminating and all preview state is about to cease existing.
  bool Cancel(bool rumble_restore_confirmed = false,
              bool session_terminating = false,
              bool output_gain_restore_confirmed = false,
              bool subtitles_restore_confirmed = false,
              bool trick_string_restore_confirmed = false,
              bool brightness_restore_confirmed = false);

 private:
  template <typename T>
  struct CurrentRunPreview {
    std::optional<T> baseline;
    std::optional<T> preview;

    [[nodiscard]] bool attached() const { return baseline.has_value(); }
    [[nodiscard]] bool dirty() const {
      return baseline && preview && *baseline != *preview;
    }
    [[nodiscard]] std::optional<T> restore_target() const {
      return dirty() ? baseline : std::nullopt;
    }
    void attach(T observed) { baseline = preview = observed; }
    void record(T observed) { preview = observed; }
    void acknowledge() { baseline = preview; }
    void reset() { baseline.reset(); preview.reset(); }
  };

  [[nodiscard]] SettingsMenuView MakeView() const;
  [[nodiscard]] SettingsMenuActionResult ApplyModelProposal(
      std::uint64_t session_id, std::uint64_t view_revision,
      std::string_view stable_id, ModelEditResult proposal);
  void Close();

  std::optional<settings_transaction::Snapshot> baseline_;
  std::optional<settings_transaction::Draft> draft_;
  LauncherSettingsModel model_;
  std::uint64_t next_session_id_ = 1;
  std::uint64_t session_id_ = 0;
  std::uint64_t view_revision_ = 0;
  SettingsMenuPhase phase_ = SettingsMenuPhase::Editing;
  std::optional<settings_authority::Values> startup_effective_;
  bool display_startup_effective_known_ = false;
  std::optional<std::string> current_run_output_fit_;
  bool restart_required_ = false;
  std::optional<ApplyRecoveryKind> apply_recovery_;
  CurrentRunPreview<bool> rumble_;
  CurrentRunPreview<double> output_gain_;
  CurrentRunPreview<bool> subtitles_;
  CurrentRunPreview<bool> trick_string_;
  CurrentRunPreview<int> brightness_;
  bool brightness_restore_required_ = false;
};

}  // namespace thps
