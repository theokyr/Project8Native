#include "launcher_settings_view.h"

#include "launch_summary.h"

namespace thps {
namespace {

std::string Escape(std::string_view input) {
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

std::string RowRml(const SettingsViewRow& row) {
  const char* role = row.toggle ? "row-toggle" : "row-cycle";
  std::string rml = "<button id=\"" + Escape(row.action_id) +
                    "\" class=\"btn row bg-2 fg-text-1\" data-role=\"" + role +
                    "\"><span id=\"" + Escape(row.label_id) +
                    "\" class=\"row-label t-body\">" + Escape(row.label) +
                    "</span><span id=\"" + Escape(row.value_id) +
                    "\" class=\"row-value t-label fg-accent\">" +
                    Escape("\xE2\x80\xB9 " + row.value + " \xE2\x80\xBA") +
                    "</span><span id=\"" + Escape(row.dot_id) +
                    (row.changed ? "\" class=\"dot bg-accent\"></span>"
                                 : "\" class=\"dot bg-accent off\"></span>") +
                    "<span id=\"" + Escape(row.state_id) +
                    "\" class=\"row-state t-caption fg-accent\"></span></button>";
  return rml;
}

std::string GroupRml(const SettingsViewGroup& group) {
  std::string rml = "<p id=\"" + Escape(group.element_id) +
                    "\" class=\"setting-group t-label fg-text-2\">" +
                    Escape(group.title) + "</p>";
  for (const SettingsViewRow& row : group.rows) rml += RowRml(row);
  return rml;
}

std::string EncodeId(std::string_view stable_id, std::string_view role) {
  return LauncherSettingElementId(stable_id, role);
}

std::string PromptLabelValue(const std::optional<std::string>& stored,
                             const LocalizationCatalog& catalog) {
  if (!stored) return catalog.Translate("launcher.value.automatic");
  if (*stored == "a_b") return catalog.Translate("launcher.value.prompt_a_b");
  if (*stored == "b_a") return catalog.Translate("launcher.value.prompt_b_a");
  if (*stored == "cross_circle")
    return catalog.Translate("launcher.value.prompt_cross_circle");
  return catalog.Translate("launcher.value.prompt_south_east");
}

}  // namespace

// display.aspect's stored value -> its catalog key.
static const char* AspectValueKey(std::string_view value) {
  if (value == "fill") return "launcher.value.aspect_fill";
  if (value == "letterbox") return "launcher.value.aspect_letterbox";
  return "launcher.value.aspect_stretch";
}

std::string ResolveDefaultLabel(LauncherSettingAdapter adapter,
                                const LauncherSettingsModel& model,
                                const LocalizationCatalog& catalog) {
  switch (adapter) {
    case LauncherSettingAdapter::WindowSize:
      return catalog.Translate("launcher.settings.default.window_size");
    case LauncherSettingAdapter::Monitor:
      return catalog.Translate("launcher.settings.default.monitor");
    case LauncherSettingAdapter::DisplayMode:
      // RenderArgv: a chosen size with no mode launches windowed; with neither,
      // the SDK's own default is borderless fullscreen (settings.h).
      return catalog.Translate(model.window_size() ? "launcher.value.windowed"
                                                   : "launcher.value.fullscreen");
    case LauncherSettingAdapter::OutputFit:
      return catalog.Translate("launcher.value.preserve_aspect");
    case LauncherSettingAdapter::PerformancePreset:
      return catalog.Translate("launcher.value.on");
    case LauncherSettingAdapter::FramePacing:
      return catalog.Translate("launcher.value.frame_pacing_smooth");
    case LauncherSettingAdapter::Aspect:
      return catalog.Translate(AspectValueKey(model.AspectDefault()));
    case LauncherSettingAdapter::MovieGapHold:
      return catalog.Translate("launcher.value.on");
    case LauncherSettingAdapter::GamepadPromptLabels:
      return catalog.Translate("launcher.value.automatic");
    case LauncherSettingAdapter::UiScale:
      return catalog.Translate("launcher.value.scale_100");
    case LauncherSettingAdapter::HighContrast:
    case LauncherSettingAdapter::ReduceMotion:
    case LauncherSettingAdapter::QuickStart:
      return catalog.Translate("launcher.value.off");
  }
  return {};
}

std::string SettingChoiceLabel(LauncherSettingAdapter adapter,
                               const std::optional<std::string>& stored,
                               const LauncherSettingsModel& model,
                               const std::vector<DisplayOption>& displays,
                               const LocalizationCatalog& catalog) {
  const auto resolved_default = [&] {
    return catalog.Format("launcher.settings.value.game_default_resolved",
                          {{"words", ResolveDefaultLabel(adapter, model, catalog)}});
  };
  switch (adapter) {
    case LauncherSettingAdapter::WindowSize:
      return stored ? WindowSizeWords(*stored) : resolved_default();
    case LauncherSettingAdapter::Monitor: {
      if (!stored) return resolved_default();
      int index = -1;
      try { index = std::stoi(*stored); } catch (...) { return *stored; }
      for (const DisplayOption& display : displays)
        if (display.index == index && !display.name.empty()) return display.name;
      return catalog.Format("launcher.summary.display_number",
                            {{"number", std::to_string(index + 1)}});
    }
    case LauncherSettingAdapter::DisplayMode:
      if (!stored) return resolved_default();
      return catalog.Translate(*stored == "true" ? "launcher.value.fullscreen"
                                                  : "launcher.value.windowed");
    case LauncherSettingAdapter::OutputFit:
      return catalog.Translate(stored ? "launcher.value.stretch"
                                      : "launcher.value.preserve_aspect");
    case LauncherSettingAdapter::PerformancePreset:
      return catalog.Translate(stored ? "launcher.value.off"
                                      : "launcher.value.on");
    case LauncherSettingAdapter::FramePacing:
      return catalog.Translate(stored ? "launcher.value.frame_pacing_classic"
                                      : "launcher.value.frame_pacing_smooth");
    case LauncherSettingAdapter::Aspect:
      return catalog.Translate(
          AspectValueKey(stored ? *stored : model.AspectDefault()));
    case LauncherSettingAdapter::MovieGapHold:
      return catalog.Translate(stored && *stored == "false"
                                   ? "launcher.value.off"
                                   : "launcher.value.on");
    case LauncherSettingAdapter::GamepadPromptLabels:
      return PromptLabelValue(stored, catalog);
    case LauncherSettingAdapter::UiScale:
      return catalog.Translate(!stored ? "launcher.value.scale_100"
                               : *stored == "130" ? "launcher.value.scale_130"
                                                  : "launcher.value.scale_150");
    case LauncherSettingAdapter::HighContrast:
    case LauncherSettingAdapter::ReduceMotion:
    case LauncherSettingAdapter::QuickStart:
      return catalog.Translate(stored ? "launcher.value.on"
                                      : "launcher.value.off");
  }
  return {};
}

const SettingsViewRow* SettingsView::Find(std::string_view stable_id) const {
  for (const auto& group : groups)
    for (const auto& row : group.rows)
      if (row.stable_id == stable_id) return &row;
  return nullptr;
}

const SettingsViewRow* SettingsView::FindByElement(
    std::string_view element_id) const {
  for (const auto& group : groups)
    for (const auto& row : group.rows)
      if (row.action_id == element_id || row.value_id == element_id ||
          row.label_id == element_id || row.dot_id == element_id ||
          row.state_id == element_id)
        return &row;
  return nullptr;
}

std::size_t SettingsView::RowCount() const {
  std::size_t count = 0;
  for (const auto& group : groups) count += group.rows.size();
  return count;
}

SettingsView BuildSettingsView(const LauncherSettingsRows& composed,
                               const LauncherSettingsModel& model,
                               const std::vector<DisplayOption>& displays,
                               const LocalizationCatalog& catalog,
                               bool native_stage) {
  SettingsView view;
  if (!composed.ok()) {
    view.error = composed.error;
    return view;
  }
  for (const LauncherSettingRow& source : composed.rows) {
    const SettingPresentation* presentation =
        FindSettingPresentation(source.stable_id);
    if (!presentation) {
      view.error = "no presentation for visible setting: " + source.stable_id;
      view.groups.clear();
      return view;
    }
    if (!native_stage && presentation->native_stage == NativeStageUse::Only)
      continue;  // a native-renderer setting: nothing to show on the emulated stage
    if (native_stage && presentation->native_stage == NativeStageUse::Inert) {
      view.hidden_labels.push_back(catalog.Translate(presentation->label_key));
      continue;
    }
    SettingsViewRow row;
    row.stable_id = source.stable_id;
    row.page = source.page;
    row.action_id = source.action_id;
    row.label_id = source.label_id;
    row.value_id = source.value_id;
    row.dot_id = EncodeId(source.stable_id, "dot");
    row.state_id = EncodeId(source.stable_id, "state");
    row.label = catalog.Translate(presentation->label_key);
    row.toggle = presentation->interaction == SettingInteraction::Toggle;
    row.help = catalog.Translate(presentation->help_key);
    row.detail = catalog.Translate(presentation->detail_key);
    row.effect = catalog.Translate(presentation->effect_key);
    if (!presentation->dependency_key.empty())
      row.dependency = catalog.Translate(presentation->dependency_key);
    row.changed = model.IsChanged(source.stable_id);
    row.default_words = ResolveDefaultLabel(source.adapter, model, catalog);
    const auto choices = model.Choices(source.stable_id, displays);
    for (const auto& choice : choices)
      row.choice_labels.push_back(
          SettingChoiceLabel(source.adapter, choice, model, displays, catalog));
    row.current = model.CurrentChoice(source.stable_id, displays);
    if (row.current < row.choice_labels.size())
      row.value = row.choice_labels[row.current];
    if (view.groups.empty() || view.groups.back().page != source.page) {
      SettingsViewGroup group;
      group.page = source.page;
      for (const auto& candidate : composed.groups)
        if (candidate.page == source.page) {
          group.element_id = candidate.element_id;
          group.title = catalog.Translate(candidate.catalog_key);
        }
      view.groups.push_back(std::move(group));
    }
    view.groups.back().rows.push_back(std::move(row));
  }
  for (const auto& group : view.groups) view.rml += GroupRml(group);
  return view;
}

std::string MoreOptionsDetail(const SettingsView& view,
                              const LocalizationCatalog& catalog) {
  std::string text = catalog.Translate("launcher.settings.more.help");
  if (!view.hidden_labels.empty()) {
    std::string names;
    for (const std::string& label : view.hidden_labels) {
      if (!names.empty()) names += ", ";
      names += label;
    }
    text += " " + catalog.Format("launcher.settings.more.native_hidden",
                                 {{"names", names}});
  }
  return text;
}

void AppendSyntheticSettingsRows(SettingsView& view, int count,
                                 const LocalizationCatalog& catalog) {
  if (count <= 0) return;
  SettingsViewGroup group;
  group.page = "synthetic";
  group.element_id = "settings_group_synthetic";
  group.title = "Synthetic";
  for (int i = 1; i <= count; ++i) {
    SettingsViewRow row;
    const std::string id = "synthetic.row" + std::to_string(i);
    row.stable_id = id;
    row.page = group.page;
    row.action_id = EncodeId(id, "action");
    row.label_id = EncodeId(id, "label");
    row.value_id = EncodeId(id, "value");
    row.dot_id = EncodeId(id, "dot");
    row.state_id = EncodeId(id, "state");
    row.label = "Synthetic setting " + std::to_string(i);
    row.value = catalog.Translate("launcher.value.on");
    row.toggle = true;
    row.help = catalog.Translate("launcher.settings.more.help");
    row.detail = row.help;
    row.effect = catalog.Translate("launcher.settings.effect.restart");
    row.default_words = row.value;
    row.choice_labels = {row.value, catalog.Translate("launcher.value.off")};
    row.synthetic = true;
    group.rows.push_back(std::move(row));
  }
  view.rml += GroupRml(group);
  view.groups.push_back(std::move(group));
}

}  // namespace thps
