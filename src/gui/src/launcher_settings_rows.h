#pragma once

#include "setting_schema.h"

#include <span>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace thps {

struct LauncherSettingsCapabilities {
  bool diagnostic_build = false;
  bool sdl_display_count_positive = true;
};

enum class LauncherSettingAdapter {
  WindowSize,
  Monitor,
  DisplayMode,
  OutputFit,
  PerformancePreset,
  GamepadPromptLabels,
  FramePacing,
  Aspect,
  MovieGapHold,
  UiScale,
  HighContrast,
  ReduceMotion,
  QuickStart,
};

struct LauncherSettingRow {
  std::string stable_id;
  std::string page;
  std::string label_key;
  std::string help_key;
  LauncherSettingAdapter adapter = LauncherSettingAdapter::WindowSize;
  std::string label_id;
  std::string help_id;
  std::string action_id;
  std::string value_id;
};

struct LauncherSettingGroup {
  std::string page;
  std::string element_id;
  std::string catalog_key;
};

struct LauncherSettingsRows {
  std::vector<LauncherSettingRow> rows;
  std::vector<LauncherSettingGroup> groups;
  std::string rml;
  std::string initial_focus_id;
  std::string error;

  [[nodiscard]] bool ok() const { return error.empty(); }
};

// DOM ids are derived from the authoritative stable id. Every non-alphanumeric
// byte is hex encoded, so distinct stable ids cannot collapse to one RML id.
std::string LauncherSettingElementId(std::string_view stable_id,
                                     std::string_view role);

LauncherSettingsRows ComposeLauncherSettingsRows(
    std::span<const setting_schema::SettingDefinition> definitions,
    LauncherSettingsCapabilities capabilities = {});

// Both the button and its value span resolve to the same schema stable id.
std::string_view ResolveLauncherSettingAction(
    const LauncherSettingsRows& settings_rows, std::string_view element_id);

// The production launcher deliberately has no generic setting widget. A new
// visible schema definition must receive reviewed value/edit behavior first.
bool IsSupportedLauncherSetting(std::string_view stable_id);
std::optional<LauncherSettingAdapter> LauncherSettingAdapterFor(
    std::string_view stable_id);

}  // namespace thps
