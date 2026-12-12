#pragma once

#include "setting_schema.h"
#include "settings.h"
#include "settings_transaction.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace thps {

struct RuntimeLaunchCapabilities {
  bool diagnostic_build = false;
  // The stage runs the native renderer (launch.args present). Only then does the
  // projection emit --native_present_mode, --native_aspect and
  // --native_movie_gap_hold; the emulated stage has no such cvars.
  bool native_stage = false;
};

struct RuntimeProjectionResult;
class RuntimeProjectionBuilder;

class RuntimeLaunchSettings {
 private:
  std::optional<std::string> window_size_;
  std::optional<unsigned> monitor_;
  std::optional<bool> fullscreen_;
  std::optional<std::string> output_fit_;
  std::optional<bool> compatibility_sync_;
  std::optional<std::string> frame_pacing_;
  std::optional<std::string> aspect_;
  std::optional<bool> movie_gap_hold_;
  bool native_stage_ = false;
  bool performance_preset_ = false;

  friend struct RuntimeProjectionResult;
  friend class RuntimeProjectionBuilder;
  friend RuntimeProjectionResult ProjectRuntimeLaunchSettings(
      const settings_transaction::Values&, RuntimeLaunchCapabilities);
#ifdef THPS_RUNTIME_LAUNCH_TESTING
  friend RuntimeProjectionResult ProjectRuntimeLaunchSettingsForTest(
      const settings_transaction::Values&, RuntimeLaunchCapabilities,
      std::span<const setting_schema::SettingDefinition>);
#endif
};

struct RuntimeProjectionResult {
  RuntimeProjectionResult(const RuntimeProjectionResult&) = default;
  RuntimeProjectionResult& operator=(const RuntimeProjectionResult&) = default;
  RuntimeProjectionResult(RuntimeProjectionResult&& other) noexcept;
  RuntimeProjectionResult& operator=(RuntimeProjectionResult&& other) noexcept;
  [[nodiscard]] bool ok() const { return renderable_; }
  [[nodiscard]] const std::vector<settings_transaction::Diagnostic>&
  diagnostics() const { return diagnostics_; }
  // The canonical settings-owned argv suffix. It deliberately contains no
  // executable, profile/path, or supervisor-owned arguments, so a restart can
  // replace only settings it owns without reconstructing the whole launch.
  [[nodiscard]] std::vector<std::string> RenderManagedArguments() const;
  [[nodiscard]] std::vector<std::string> Render(const LaunchPaths& paths) const;

 private:
  RuntimeProjectionResult() = default;
  RuntimeLaunchSettings settings_;
  std::vector<settings_transaction::Diagnostic> diagnostics_;
  bool renderable_ = false;
  friend class RuntimeProjectionBuilder;
  friend RuntimeProjectionResult ProjectRuntimeLaunchSettings(
      const settings_transaction::Values&, RuntimeLaunchCapabilities);
#ifdef THPS_RUNTIME_LAUNCH_TESTING
  friend RuntimeProjectionResult ProjectRuntimeLaunchSettingsForTest(
      const settings_transaction::Values&, RuntimeLaunchCapabilities,
      std::span<const setting_schema::SettingDefinition>);
#endif
};

RuntimeProjectionResult ProjectRuntimeLaunchSettings(
    const settings_transaction::Values& requested,
    RuntimeLaunchCapabilities capabilities = {});
#ifdef THPS_RUNTIME_LAUNCH_TESTING
RuntimeProjectionResult ProjectRuntimeLaunchSettingsForTest(
    const settings_transaction::Values& requested,
    RuntimeLaunchCapabilities capabilities,
    std::span<const setting_schema::SettingDefinition> definitions);
#endif

const std::vector<std::string>& RuntimeResolutionChoices();
bool IsExplicitRuntimeMode(const std::string& value, int* width, int* height);
const std::vector<std::pair<std::string, std::string>>& RuntimePerformanceFlags();

// True only for player-facing display/performance arguments owned by the
// canonical runtime projection. The diagnostic compatibility --vsync switch
// is intentionally not restart-managed and therefore remains untouched.
bool IsRuntimeManagedArgument(std::string_view argument);

}  // namespace thps
