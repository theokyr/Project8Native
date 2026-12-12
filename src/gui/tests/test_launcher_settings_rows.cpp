#include "../src/launcher_settings_rows.h"
#include "../src/launcher_settings_model.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <set>
#include <string>
#include <vector>

namespace {

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

}  // namespace

int main() {
  using namespace thps;
  using thps::setting_schema::CurrentLauncherSettings;
  using thps::setting_schema::SettingDefinition;

  const auto current = CurrentLauncherSettings();
  LauncherSettingsRows golden = ComposeLauncherSettingsRows(current);
  Check(golden.ok() && golden.rows.size() == 13,
        "current production schema has exactly thirteen visible rows");
  const std::vector<std::string_view> expected = {
      "launcher.quick_start",
      "display.window_size", "display.monitor", "display.mode",
      "display.output_fit",
      "display.aspect",
      "graphics.performance_preset", "graphics.frame_pacing",
      "graphics.movie_gap_hold",
      "controls.gamepad_prompt_labels",
      "launcher.ui_scale", "launcher.high_contrast", "launcher.reduce_motion"};
  const std::vector<LauncherSettingAdapter> expected_adapters = {
      LauncherSettingAdapter::QuickStart,
      LauncherSettingAdapter::WindowSize, LauncherSettingAdapter::Monitor,
      LauncherSettingAdapter::DisplayMode,
      LauncherSettingAdapter::OutputFit,
      LauncherSettingAdapter::Aspect,
      LauncherSettingAdapter::PerformancePreset,
      LauncherSettingAdapter::FramePacing,
      LauncherSettingAdapter::MovieGapHold,
      LauncherSettingAdapter::GamepadPromptLabels,
      LauncherSettingAdapter::UiScale, LauncherSettingAdapter::HighContrast,
      LauncherSettingAdapter::ReduceMotion};
  for (std::size_t i = 0; i < expected.size(); ++i)
    Check(golden.rows[i].stable_id == expected[i] &&
              golden.rows[i].adapter == expected_adapters[i] &&
              LauncherSettingAdapterFor(expected[i]) == expected_adapters[i],
          "golden rows retain exact exhaustive value/edit adapters");
  Check(!LauncherSettingAdapterFor("display.unsupported"),
        "adapter has no generic fallback");
  Check(golden.initial_focus_id == golden.rows.front().action_id,
        "initial focus is derived from the first schema row");
  Check(golden.rml.find("internal.compatibility_sync") == std::string::npos,
        "diagnostic compatibility setting is absent from production RML");

  std::set<std::string> ids;
  for (const auto& row : golden.rows) {
    Check(ids.insert(row.label_id).second && ids.insert(row.help_id).second &&
              ids.insert(row.action_id).second && ids.insert(row.value_id).second,
          "all generated row ids are unique");
    Check(ResolveLauncherSettingAction(golden, row.action_id) ==
              row.stable_id &&
              ResolveLauncherSettingAction(golden, row.value_id) ==
              row.stable_id,
          "button and value span resolve to the same stable id");
  }
  Check(ResolveLauncherSettingAction(golden, "not_a_setting").empty(),
        "foreign actions do not resolve as settings");

  std::vector<SettingDefinition> shuffled(current.begin(), current.end());
  std::reverse(shuffled.begin(), shuffled.end());
  LauncherSettingsRows reordered = ComposeLauncherSettingsRows(shuffled);
  Check(reordered.ok() && reordered.rml == golden.rml,
        "input reorder cannot change schema-derived composition");

  std::vector<SettingDefinition> incrementally_added = {
      current[0], current[1], current[2], current[4], current[5], current[6],
      current[7], current[8], current[9], current[10], current[11],
      current[12], current[13]};
  Check(ComposeLauncherSettingsRows(incrementally_added).rows.size() == 12,
        "a schema subset composes without a hand-maintained row list");
  incrementally_added.push_back(current[3]);
  Check(ComposeLauncherSettingsRows(incrementally_added).rml == golden.rml,
        "adding a supported schema row automatically joins composition");

  std::vector<SettingDefinition> duplicate_id(current.begin(), current.end());
  duplicate_id.push_back(current.front());
  duplicate_id.back().page_order = 9;
  duplicate_id.back().row_order = 9;
  Check(!ComposeLauncherSettingsRows(duplicate_id).ok(),
        "duplicate stable ids are rejected");

  std::vector<SettingDefinition> duplicate_order(current.begin(), current.end());
  duplicate_order[1].page_order = duplicate_order[0].page_order;
  duplicate_order[1].row_order = duplicate_order[0].row_order;
  Check(!ComposeLauncherSettingsRows(duplicate_order).ok(),
        "duplicate row order within one page is rejected");

  std::vector<SettingDefinition> cross_page_same_order = {current[0], current[5]};
  cross_page_same_order[1].page_order = cross_page_same_order[0].page_order;
  cross_page_same_order[1].row_order = cross_page_same_order[0].row_order;
  const LauncherSettingsRows cross_page =
      ComposeLauncherSettingsRows(cross_page_same_order);
  Check(cross_page.ok() && cross_page.rows[0].stable_id == "display.window_size" &&
            cross_page.rows[1].stable_id == "graphics.performance_preset",
        "same row order across pages is accepted and page name breaks order ties");

  std::vector<SettingDefinition> inconsistent_page = {current[0], current[1]};
  inconsistent_page[1].page_order = inconsistent_page[0].page_order + 1;
  Check(!ComposeLauncherSettingsRows(inconsistent_page).ok(),
        "one page cannot declare inconsistent page orders");

  std::vector<SettingDefinition> unsupported(current.begin(), current.end());
  unsupported.front().stable_id = "display.<unsupported>&\"";
  Check(!ComposeLauncherSettingsRows(unsupported).ok(),
        "unsupported visible setting fails closed without a generic widget");

  LauncherSettingsRows diagnostic_hidden = ComposeLauncherSettingsRows(current);
  Check(diagnostic_hidden.ok(), "disabled capability hides diagnostic setting");
  Check(!ComposeLauncherSettingsRows(current, {.diagnostic_build = true}).ok(),
        "enabled unsupported diagnostic setting fails closed");
  const LauncherSettingsRows no_displays = ComposeLauncherSettingsRows(
      current, {.diagnostic_build = false,
                .sdl_display_count_positive = false});
  Check(no_displays.ok() && no_displays.rows.size() == 12 &&
            no_displays.initial_focus_id == golden.rows.front().action_id &&
            no_displays.rml.find(golden.rows[2].action_id) == std::string::npos,
        "production no-display capability hides only monitor and keeps focus");
  Check(ComposeLauncherSettingsRows(
            current, {.sdl_display_count_positive = true}).rml == golden.rml,
        "hotplug capability recomposition restores the current golden tree");

  std::vector<SettingDefinition> unknown_capability = {current.front()};
  unknown_capability.front().capability_predicate = "future.capability";
  Check(!ComposeLauncherSettingsRows(unknown_capability).ok(),
        "unknown capability predicates fail closed");

  Check(LauncherSettingElementId("a.b", "action") !=
            LauncherSettingElementId("a_b", "action") &&
            LauncherSettingElementId("a-b", "action") !=
            LauncherSettingElementId("a_b", "action"),
        "hostile stable-id punctuation cannot collapse generated ids");
  std::vector<SettingDefinition> hostile_page = {current.front()};
  hostile_page.front().page = "display\"><script>&";
  const LauncherSettingsRows escaped = ComposeLauncherSettingsRows(hostile_page);
  Check(escaped.ok() && escaped.rml.find("<script>") == std::string::npos &&
            escaped.rml.find("display\"") == std::string::npos,
        "schema text cannot inject markup into generated RML");

  std::string owned_stable = "display.window_size";
  std::string owned_page = "display";
  std::string owned_label = "settings.display.window_size.label";
  std::string owned_help = "settings.display.window_size.help";
  std::vector<SettingDefinition> ephemeral = {current.front()};
  ephemeral.front().stable_id = owned_stable;
  ephemeral.front().page = owned_page;
  ephemeral.front().label_key = owned_label;
  ephemeral.front().help_key = owned_help;
  LauncherSettingsRows owned = ComposeLauncherSettingsRows(ephemeral);
  owned_stable.assign("mutated");
  owned_page.assign("mutated");
  owned_label.assign("mutated");
  owned_help.assign("mutated");
  ephemeral.clear();
  Check(owned.ok() && owned.rows.front().stable_id == "display.window_size" &&
            owned.rows.front().page == "display" &&
            owned.rows.front().label_key ==
                "settings.display.window_size.label" &&
            ResolveLauncherSettingAction(owned, owned.rows.front().value_id) ==
                "display.window_size",
        "composed rows own schema text after source mutation and destruction");

  Check(golden.rml.find("settings_group_display") != std::string::npos &&
            golden.rml.find("settings_group_performance") != std::string::npos &&
            golden.rml.find("settings_group_controls") != std::string::npos,
        "schema pages generate their localized group mounts");
  Check(golden.groups.size() == 5 &&
            golden.groups[0].catalog_key == "launcher.settings.group.startup" &&
            golden.groups[4].catalog_key == "launcher.settings.group.launcher" &&
            golden.groups[1].catalog_key == "launcher.settings.group.display" &&
            golden.groups[2].catalog_key ==
                "launcher.settings.group.performance" &&
            golden.groups[3].catalog_key ==
                "launcher.settings.group.controls",
        "group ids and catalog keys are mechanically derived from owned pages");

  // Exercise the same exhaustive adapter dispatch used by LauncherApp and
  // pin the four existing edit meanings (including sparse defaults).
  LauncherSettingsModel model;
  Check(model.Refresh({1, {}, {}}), "adapter fixture has a valid snapshot");
  const std::vector<DisplayOption> displays = {{-1, "Default"}, {0, "Panel"}};
  for (const auto& row : golden.rows) {
    ModelEditResult edit;
    switch (row.adapter) {
      case LauncherSettingAdapter::WindowSize:
        edit = model.CycleWindowSize();
        Check(edit.ok() && edit.values().at("display.window_size") == "720p",
              "window-size adapter retains its first cycle value");
        break;
      case LauncherSettingAdapter::Monitor:
        edit = model.CycleMonitor(displays);
        Check(edit.ok() && edit.values().at("display.monitor") == "0",
              "monitor adapter retains zero-based selection");
        break;
      case LauncherSettingAdapter::DisplayMode:
        edit = model.CycleFullscreen();
        Check(edit.ok() && edit.values().at("display.mode") == "true",
              "display-mode adapter retains unset-to-fullscreen behavior");
        break;
      case LauncherSettingAdapter::OutputFit:
        edit = model.CycleOutputFit();
        Check(edit.ok() && edit.values().at("display.output_fit") == "stretch",
              "output-fit adapter retains default-preserve to stretch behavior");
        break;
      case LauncherSettingAdapter::PerformancePreset:
        edit = model.CyclePerformance();
        Check(edit.ok() &&
                  edit.values().at("graphics.performance_preset") == "false",
              "performance adapter retains default-On to explicit-Off behavior");
        break;
      case LauncherSettingAdapter::GamepadPromptLabels:
        edit = model.CycleGamepadPromptLabels();
        Check(edit.ok() &&
                  edit.values().at("controls.gamepad_prompt_labels") == "a_b",
              "prompt-label adapter retains Automatic-to-A/B behavior");
        break;
    }
  }
  return 0;
}
