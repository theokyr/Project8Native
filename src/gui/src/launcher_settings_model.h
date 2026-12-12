#pragma once

#include "settings.h"
#include "settings_authority.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace thps {

class ModelEditResult {
 public:
  ModelEditResult() = default;
  [[nodiscard]] bool ok() const { return values_.has_value(); }
  [[nodiscard]] const settings_authority::Values& values() const { return *values_; }
  [[nodiscard]] const std::vector<settings_transaction::Diagnostic>& diagnostics() const {
    return diagnostics_;
  }
 private:
  std::optional<settings_authority::Values> values_;
  std::vector<settings_transaction::Diagnostic> diagnostics_;
  friend class LauncherSettingsModel;
};

class LauncherSettingsModel {
 public:
  bool Refresh(const settings_transaction::Snapshot& snapshot,
               settings_authority::Capabilities capabilities = {},
               std::optional<settings_authority::Values> effective = std::nullopt,
               bool display_startup_effective_known = false);
  // Refreshes revision and every reconciled authority value after a failed
  // commit, but keeps launcher prompt text at its pre-commit verified value.
  bool RefreshAfterUncommittedPromptChange(
      const settings_transaction::Snapshot& snapshot,
      std::optional<std::string> verified_prompt_labels,
      settings_authority::Capabilities capabilities = {});
  [[nodiscard]] bool valid() const { return valid_; }
  [[nodiscard]] std::uint64_t revision() const { return revision_; }
  [[nodiscard]] const settings_authority::Values& requested() const { return requested_; }

  [[nodiscard]] std::optional<std::string> window_size() const;
  [[nodiscard]] std::optional<int> monitor() const;
  [[nodiscard]] std::optional<bool> fullscreen() const;
  [[nodiscard]] std::string output_fit() const;
  // "smooth" (MAILBOX, the default) or "classic" (FIFO).
  [[nodiscard]] std::string frame_pacing() const;
  // "fill", "letterbox" or "stretch" (native_aspect); unset follows the schema default.
  [[nodiscard]] std::string aspect() const;
  [[nodiscard]] static std::string AspectDefault();
  // native_movie_gap_hold: true (the default) holds the last frame over the
  // black frame between two movies; false is the original game's behaviour.
  [[nodiscard]] bool movie_gap_hold() const;
  [[nodiscard]] std::optional<std::string> gamepad_prompt_labels() const;
  // Launcher presentation: text size 100/130/150, high contrast and
  // reduce motion. Absent means 100 / off. Applied immediately.
  [[nodiscard]] int ui_scale_percent() const;
  [[nodiscard]] bool high_contrast() const;
  [[nodiscard]] bool reduce_motion() const;
  // Launcher behaviour (M8): start Play by itself after a short splash. Absent = off.
  [[nodiscard]] bool quick_start() const;
  // These values describe the immutable request used to launch this process,
  // not observed SDL/presenter output.  A known sparse map means GAME DEFAULT;
  // an absent map means that the current-run request is unknown.
  [[nodiscard]] bool display_startup_effective_known() const {
    return display_startup_effective_known_;
  }
  [[nodiscard]] std::optional<std::string> effective_window_size() const;
  [[nodiscard]] std::optional<int> effective_monitor() const;
  [[nodiscard]] std::optional<bool> effective_fullscreen() const;
  [[nodiscard]] bool performance_enabled() const;
  [[nodiscard]] std::optional<bool> effective_performance_enabled() const;
  [[nodiscard]] bool performance_restart_required() const;
  [[nodiscard]] bool display_restart_required() const;

  [[nodiscard]] ModelEditResult CycleWindowSize() const;
  [[nodiscard]] ModelEditResult CycleMonitor(
      const std::vector<DisplayOption>& displays) const;
  [[nodiscard]] ModelEditResult CycleFullscreen() const;
  [[nodiscard]] ModelEditResult CycleOutputFit() const;
  [[nodiscard]] ModelEditResult CycleFramePacing() const;
  [[nodiscard]] ModelEditResult CyclePerformance() const;
  [[nodiscard]] ModelEditResult CycleGamepadPromptLabels() const;
  [[nodiscard]] ModelEditResult CycleUiScale() const;
  [[nodiscard]] ModelEditResult ToggleLauncherFlag(std::string_view stable_id,
                                                   bool current) const;
  [[nodiscard]] ModelEditResult SeedDeckDefaults() const;

  // --- v1 Settings -------------------------------------------------
  // The ordered values a row can take. `nullopt` means "the key is absent": the
  // schema's own default (Game default, Automatic, On, Preserve aspect). The
  // first entry is always `nullopt` except for two-state rows whose other state
  // is the explicit one. `displays` only matters for display.monitor.
  [[nodiscard]] std::vector<std::optional<std::string>> Choices(
      std::string_view stable_id,
      const std::vector<DisplayOption>& displays) const;
  // Index into Choices() of what is requested now.
  [[nodiscard]] std::size_t CurrentChoice(
      std::string_view stable_id,
      const std::vector<DisplayOption>& displays) const;
  // Sets the row to Choices()[index]. Out-of-range or unknown rows fail.
  [[nodiscard]] ModelEditResult Select(
      std::string_view stable_id, std::size_t index,
      const std::vector<DisplayOption>& displays) const;
  // Moves by `delta` through Choices(), wrapping at both ends.
  [[nodiscard]] ModelEditResult Step(
      std::string_view stable_id, int delta,
      const std::vector<DisplayOption>& displays) const;
  // Removes the row's key (back to the schema default).
  [[nodiscard]] ModelEditResult Reset(std::string_view stable_id) const;
  // Removes every launcher row's key.
  [[nodiscard]] ModelEditResult ResetAll() const;
  // True when the stored value differs from the default (the key is present).
  [[nodiscard]] bool IsChanged(std::string_view stable_id) const;

 private:
  settings_authority::Values requested_;
  std::optional<settings_authority::Values> effective_;
  bool display_startup_effective_known_ = false;
  std::uint64_t revision_ = 0;
  bool valid_ = false;
  [[nodiscard]] ModelEditResult EditableCopy() const;
};

}  // namespace thps
