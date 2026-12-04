// "What Play will use" - the three read-only lines on the Play section (plan
// 2.5), built from the same LauncherSettingsModel the argv renderer reads, with
// "Game default" resolved into words wherever the launcher can know the answer.
//
// Pure: no RmlUi, no SDL, no clock. The model is the requested state the next
// Play will launch with; the strings come from the catalog so the pseudo-locales
// exercise them like any other copy.

#pragma once

#include <span>
#include <string>
#include <string_view>

#include "launcher_settings_model.h"
#include "localization_catalog.h"
#include "settings.h"

namespace thps {

struct LaunchSummaryRow {
  std::string label;
  std::string value;
};

struct LaunchSummary {
  LaunchSummaryRow resolution;  // size, mode and display
  LaunchSummaryRow picture;     // output fit and performance boost
  LaunchSummaryRow profile;
};

// `displays` is the launcher's own enumeration (index == the game's monitor
// ordinal, -1 == "Game default"); `profile_name` is the active profile.
//
// `native_stage` (IsNativeStage): the stage runs the native renderer, which
// ignores the picture-shape and performance-boost settings (the supervisor drops
// the performance flags, stage_arguments.cpp MergeStageArguments; the native
// presenter has no letterbox). The Picture row would then name two settings that
// do nothing, so it is left empty and the Play section hides it.
[[nodiscard]] LaunchSummary BuildLaunchSummary(
    const LauncherSettingsModel& model, std::span<const DisplayOption> displays,
    std::string_view profile_name, const LocalizationCatalog& catalog,
    bool native_stage = false);

// The player-facing spelling of a window-size setting value ("4k" -> "4K",
// "1280x800" -> "1280×800"). Unknown values are shown as stored.
[[nodiscard]] std::string WindowSizeWords(std::string_view value);

}  // namespace thps
