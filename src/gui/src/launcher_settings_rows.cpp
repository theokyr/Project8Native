#include "launcher_settings_rows.h"

#include <algorithm>
#include <cctype>
#include <unordered_map>
#include <unordered_set>

namespace thps {
namespace {

std::string EncodeIdPart(std::string_view input) {
  constexpr char hex[] = "0123456789abcdef";
  std::string result;
  for (const unsigned char c : input) {
    if (std::isalnum(c)) {
      result += static_cast<char>(c);
    } else {
      result += '_';
      result += hex[c >> 4];
      result += hex[c & 15];
    }
  }
  return result;
}

std::string EscapeRml(std::string_view input) {
  std::string result;
  for (const char c : input) {
    switch (c) {
      case '&': result += "&amp;"; break;
      case '<': result += "&lt;"; break;
      case '>': result += "&gt;"; break;
      case '"': result += "&quot;"; break;
      case '\'': result += "&#39;"; break;
      default: result += c; break;
    }
  }
  return result;
}

std::optional<bool> Visible(const setting_schema::SettingDefinition& definition,
                            LauncherSettingsCapabilities capabilities) {
  if (definition.capability_predicate == "always") return true;
  if (definition.capability_predicate == "sdl.display_count > 0")
    return capabilities.sdl_display_count_positive;
  if (definition.capability_predicate == "diagnostic_build")
    return capabilities.diagnostic_build;
  return std::nullopt;
}

}  // namespace

std::string LauncherSettingElementId(std::string_view stable_id,
                                     std::string_view role) {
  return "setting_" + EncodeIdPart(stable_id) + "_" + std::string(role);
}

bool IsSupportedLauncherSetting(std::string_view stable_id) {
  return LauncherSettingAdapterFor(stable_id).has_value();
}

std::optional<LauncherSettingAdapter> LauncherSettingAdapterFor(
    std::string_view stable_id) {
  if (stable_id == "display.window_size")
    return LauncherSettingAdapter::WindowSize;
  if (stable_id == "display.monitor") return LauncherSettingAdapter::Monitor;
  if (stable_id == "display.mode") return LauncherSettingAdapter::DisplayMode;
  if (stable_id == "display.output_fit")
    return LauncherSettingAdapter::OutputFit;
  if (stable_id == "graphics.performance_preset")
    return LauncherSettingAdapter::PerformancePreset;
  if (stable_id == "graphics.frame_pacing")
    return LauncherSettingAdapter::FramePacing;
  if (stable_id == "display.aspect") return LauncherSettingAdapter::Aspect;
  if (stable_id == "graphics.movie_gap_hold")
    return LauncherSettingAdapter::MovieGapHold;
  if (stable_id == "controls.gamepad_prompt_labels")
    return LauncherSettingAdapter::GamepadPromptLabels;
  if (stable_id == "launcher.ui_scale") return LauncherSettingAdapter::UiScale;
  if (stable_id == "launcher.high_contrast")
    return LauncherSettingAdapter::HighContrast;
  if (stable_id == "launcher.reduce_motion")
    return LauncherSettingAdapter::ReduceMotion;
  if (stable_id == "launcher.quick_start")
    return LauncherSettingAdapter::QuickStart;
  return std::nullopt;
}

LauncherSettingsRows ComposeLauncherSettingsRows(
    std::span<const setting_schema::SettingDefinition> definitions,
    LauncherSettingsCapabilities capabilities) {
  LauncherSettingsRows result;
  std::vector<const setting_schema::SettingDefinition*> visible;
  std::unordered_set<std::string_view> stable_ids;
  std::unordered_set<std::string> positions;
  std::unordered_map<std::string_view, std::uint32_t> page_orders;

  for (const auto& definition : definitions) {
    if (!stable_ids.insert(definition.stable_id).second) {
      result.error = "duplicate launcher setting stable id: " +
                     std::string(definition.stable_id);
      return result;
    }
    const auto [page_order, inserted_page] =
        page_orders.emplace(definition.page, definition.page_order);
    if (!inserted_page && page_order->second != definition.page_order) {
      result.error = "inconsistent launcher page order: " +
                     std::string(definition.page);
      return result;
    }
    const std::string position = std::string(definition.page) + ":" +
                                 std::to_string(definition.row_order);
    if (!positions.insert(position).second) {
      result.error = "duplicate launcher setting order: " + position;
      return result;
    }
    const std::optional<bool> is_visible = Visible(definition, capabilities);
    if (!is_visible) {
      result.error = "unknown launcher capability predicate: " +
                     std::string(definition.capability_predicate);
      return result;
    }
    if (!*is_visible) continue;
    const auto adapter = LauncherSettingAdapterFor(definition.stable_id);
    if (!adapter) {
      result.error = "unsupported visible launcher setting: " +
                     std::string(definition.stable_id);
      return result;
    }
    visible.push_back(&definition);
  }

  std::sort(visible.begin(), visible.end(), [](const auto* left, const auto* right) {
    if (left->page_order != right->page_order)
      return left->page_order < right->page_order;
    if (left->page != right->page) return left->page < right->page;
    if (left->row_order != right->row_order)
      return left->row_order < right->row_order;
    return left->stable_id < right->stable_id;
  });

  std::unordered_set<std::string> element_ids;
  std::string_view page;
  for (const auto* definition : visible) {
    if (page != definition->page) {
      page = definition->page;
      LauncherSettingGroup group;
      group.page = page;
      group.element_id = "settings_group_" + EncodeIdPart(page);
      group.catalog_key = "launcher.settings.group." + std::string(page);
      if (!element_ids.insert(group.element_id).second) {
        result.error = "duplicate launcher settings group id: " + group.element_id;
        return result;
      }
      result.rml += "<p id=\"" + EscapeRml(group.element_id) +
                    "\" class=\"setting-group\"></p>";
      result.groups.push_back(std::move(group));
    }

    LauncherSettingRow row;
    row.stable_id = definition->stable_id;
    row.page = definition->page;
    row.label_key = definition->label_key;
    row.help_key = definition->help_key;
    const auto adapter = LauncherSettingAdapterFor(definition->stable_id);
    if (!adapter) {
      result.error = "unsupported visible launcher setting changed during composition";
      return result;
    }
    row.adapter = *adapter;
    row.label_id = LauncherSettingElementId(row.stable_id, "label");
    row.help_id = LauncherSettingElementId(row.stable_id, "help");
    row.action_id = LauncherSettingElementId(row.stable_id, "action");
    row.value_id = LauncherSettingElementId(row.stable_id, "value");
    for (const std::string* id : {&row.label_id, &row.help_id, &row.action_id,
                                  &row.value_id}) {
      if (!element_ids.insert(*id).second) {
        result.error = "duplicate launcher setting element id: " + *id;
        return result;
      }
    }
    if (result.initial_focus_id.empty()) result.initial_focus_id = row.action_id;
    result.rml += "<div class=\"setting-row\"><div><span id=\"" +
                  EscapeRml(row.label_id) +
                  "\" class=\"setting-label\"></span><p id=\"" +
                  EscapeRml(row.help_id) +
                  "\" class=\"footer\"></p></div><div class=\"spacer\"/>";
    result.rml += "<button id=\"" + EscapeRml(row.action_id) +
                  "\" class=\"ghost setting-value\"><span id=\"" +
                  EscapeRml(row.value_id) + "\"></span></button></div>";
    result.rows.push_back(std::move(row));
  }
  return result;
}

std::string_view ResolveLauncherSettingAction(
    const LauncherSettingsRows& settings_rows, std::string_view element_id) {
  for (const auto& row : settings_rows.rows) {
    if (element_id == row.action_id || element_id == row.value_id)
      return row.stable_id;
  }
  return {};
}

}  // namespace thps
