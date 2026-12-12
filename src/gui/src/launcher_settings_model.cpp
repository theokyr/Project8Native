#include "launcher_settings_model.h"

#include <charconv>

namespace thps {
namespace {

template <typename T>
std::optional<T> Parsed(const settings_authority::Values& values,
                        const char* id);

template <>
std::optional<std::string> Parsed(const settings_authority::Values& values,
                                  const char* id) {
  const auto found = values.find(id);
  return found == values.end() ? std::nullopt
                               : std::optional<std::string>(found->second);
}

template <>
std::optional<bool> Parsed(const settings_authority::Values& values,
                           const char* id) {
  const auto found = values.find(id);
  return found == values.end() ? std::nullopt
                               : std::optional<bool>(found->second == "true");
}

bool CanonicalEffectiveDisplay(
    const settings_authority::Values& values) {
  constexpr const char* kIds[] = {
      "display.window_size", "display.monitor", "display.mode"};
  for (const char* id : kIds) {
    const auto found = values.find(id);
    if (found == values.end()) continue;
    const auto normalized =
        setting_schema::NormalizeCurrentLauncherScalar(id, found->second);
    if (!normalized || *normalized != found->second) return false;
  }
  return true;
}

bool SupportedLauncherModelLifecycle(
    const setting_schema::SettingDefinition& definition) {
  if (definition.stable_id == "controls.gamepad_prompt_labels")
    return setting_schema::IsLauncherGamepadPromptLabelsContract(definition);
  if (definition.stable_id == "display.output_fit")
    return setting_schema::IsLauncherOutputFitContract(definition);
  if (definition.stable_id == "graphics.frame_pacing")
    return setting_schema::IsLauncherFramePacingContract(definition);
  if (definition.stable_id == "display.aspect")
    return setting_schema::IsLauncherAspectContract(definition);
  if (definition.stable_id == "graphics.movie_gap_hold")
    return setting_schema::IsLauncherMovieGapHoldContract(definition);
  if (definition.stable_id.starts_with("launcher."))
    return setting_schema::IsLauncherPresentationContract(definition);
  if (definition.lifecycle == setting_schema::Lifecycle::ProcessRestart)
    return true;
  return false;
}

}  // namespace

bool LauncherSettingsModel::Refresh(
    const settings_transaction::Snapshot& snapshot,
    settings_authority::Capabilities capabilities,
    std::optional<settings_authority::Values> effective,
    bool display_startup_effective_known) {
  bool acceptable = true;
  for (const auto& [id, value] : snapshot.requested) {
    const auto lookup = setting_schema::LookupCurrentLauncherSetting(id);
    const auto normalized = setting_schema::NormalizeCurrentLauncherScalar(id, value);
    if (!lookup || lookup->matched_alias || !normalized || *normalized != value ||
        !SupportedLauncherModelLifecycle(*lookup->definition) ||
        lookup->definition->scope == setting_schema::Scope::DerivedEffective ||
        (id == "internal.compatibility_sync" && !capabilities.diagnostic_build)) {
      acceptable = false;
      break;
    }
  }
  if (!acceptable) {
    requested_.clear();
    effective_.reset();
    display_startup_effective_known_ = false;
    revision_ = snapshot.revision;
    valid_ = false;
    return false;
  }
  requested_ = snapshot.requested;
  // Display and Performance are independent witnesses carried in one value
  // map. A malformed or absent Display witness must not erase valid
  // Performance truth, nor may Performance's presence imply GAME DEFAULT for
  // Display.
  display_startup_effective_known_ =
      display_startup_effective_known && effective.has_value() &&
      CanonicalEffectiveDisplay(*effective);
  effective_ = std::move(effective);
  revision_ = snapshot.revision;
  valid_ = true;
  return true;
}

bool LauncherSettingsModel::RefreshAfterUncommittedPromptChange(
    const settings_transaction::Snapshot& snapshot,
    std::optional<std::string> verified_prompt_labels,
    settings_authority::Capabilities capabilities) {
  if (!valid_ || gamepad_prompt_labels() != verified_prompt_labels)
    return false;
  if (!Refresh(snapshot, capabilities)) return false;
  constexpr std::string_view id = "controls.gamepad_prompt_labels";
  if (!verified_prompt_labels) {
    requested_.erase(std::string(id));
    return true;
  }
  const auto definition = setting_schema::LookupCurrentLauncherSetting(id);
  const auto normalized = setting_schema::NormalizeCurrentLauncherScalar(
      id, *verified_prompt_labels);
  if (!definition || definition->matched_alias ||
      !setting_schema::IsLauncherGamepadPromptLabelsContract(
          *definition->definition) ||
      !normalized || *normalized != *verified_prompt_labels) {
    requested_.clear();
    effective_.reset();
    display_startup_effective_known_ = false;
    valid_ = false;
    return false;
  }
  requested_[std::string(id)] = std::move(*verified_prompt_labels);
  return true;
}

std::optional<std::string> LauncherSettingsModel::window_size() const {
  return Parsed<std::string>(requested_, "display.window_size");
}

std::optional<int> LauncherSettingsModel::monitor() const {
  const auto raw = Parsed<std::string>(requested_, "display.monitor");
  if (!raw) return std::nullopt;
  int value = 0;
  const auto parsed = std::from_chars(raw->data(), raw->data() + raw->size(), value);
  return parsed.ec == std::errc{} && parsed.ptr == raw->data() + raw->size()
             ? std::optional<int>(value) : std::nullopt;
}

std::optional<bool> LauncherSettingsModel::fullscreen() const {
  return Parsed<bool>(requested_, "display.mode");
}

std::string LauncherSettingsModel::output_fit() const {
  const auto value = Parsed<std::string>(requested_, "display.output_fit");
  if (value)
    return *value;
  const auto definition = setting_schema::LookupCurrentLauncherSetting(
      "display.output_fit");
  if (!definition || !setting_schema::IsLauncherOutputFitContract(
                         *definition->definition))
    return {};
  return std::string(definition->definition->default_value.value);
}

int LauncherSettingsModel::ui_scale_percent() const {
  const auto value = Parsed<std::string>(requested_, "launcher.ui_scale");
  if (value == "130") return 130;
  if (value == "150") return 150;
  return 100;
}

bool LauncherSettingsModel::high_contrast() const {
  return Parsed<bool>(requested_, "launcher.high_contrast").value_or(false);
}

bool LauncherSettingsModel::reduce_motion() const {
  return Parsed<bool>(requested_, "launcher.reduce_motion").value_or(false);
}

bool LauncherSettingsModel::quick_start() const {
  return Parsed<bool>(requested_, "launcher.quick_start").value_or(false);
}

ModelEditResult LauncherSettingsModel::CycleUiScale() const {
  auto result = EditableCopy();
  if (!result.ok()) return result;
  auto& next = *result.values_;
  const int current = ui_scale_percent();
  if (current == 100) next["launcher.ui_scale"] = "130";
  else if (current == 130) next["launcher.ui_scale"] = "150";
  else next.erase("launcher.ui_scale");
  return result;
}

ModelEditResult LauncherSettingsModel::ToggleLauncherFlag(
    std::string_view stable_id, bool current) const {
  auto result = EditableCopy();
  if (!result.ok()) return result;
  auto& next = *result.values_;
  if (current) next.erase(std::string(stable_id));
  else next[std::string(stable_id)] = "true";
  return result;
}

std::optional<std::string>
LauncherSettingsModel::gamepad_prompt_labels() const {
  return Parsed<std::string>(requested_, "controls.gamepad_prompt_labels");
}

std::optional<std::string>
LauncherSettingsModel::effective_window_size() const {
  return display_startup_effective_known_
             ? Parsed<std::string>(*effective_, "display.window_size")
             : std::nullopt;
}

std::optional<int> LauncherSettingsModel::effective_monitor() const {
  if (!display_startup_effective_known_) return std::nullopt;
  const auto raw = Parsed<std::string>(*effective_, "display.monitor");
  if (!raw) return std::nullopt;
  int value = 0;
  const auto parsed =
      std::from_chars(raw->data(), raw->data() + raw->size(), value);
  return parsed.ec == std::errc{} && parsed.ptr == raw->data() + raw->size()
             ? std::optional<int>(value)
             : std::nullopt;
}

std::optional<bool> LauncherSettingsModel::effective_fullscreen() const {
  return display_startup_effective_known_
             ? Parsed<bool>(*effective_, "display.mode")
             : std::nullopt;
}

bool LauncherSettingsModel::performance_enabled() const {
  const auto value = Parsed<bool>(requested_, "graphics.performance_preset");
  const auto definition = setting_schema::LookupCurrentLauncherSetting(
      "graphics.performance_preset");
  const auto product_default = definition
      ? setting_schema::ResolveBooleanDefault(*definition->definition)
      : std::nullopt;
  return value.value_or(product_default.value_or(false));
}

std::optional<bool> LauncherSettingsModel::effective_performance_enabled() const {
  if (!effective_)
    return std::nullopt;
  const auto found = effective_->find("graphics.performance_preset");
  if (found != effective_->end()) {
    const auto normalized = setting_schema::NormalizeCurrentLauncherScalar(
        "graphics.performance_preset", found->second);
    if (!normalized || *normalized != found->second)
      return std::nullopt;
  }
  const auto value = Parsed<bool>(*effective_, "graphics.performance_preset");
  const auto definition = setting_schema::LookupCurrentLauncherSetting(
      "graphics.performance_preset");
  const auto product_default = definition
      ? setting_schema::ResolveBooleanDefault(*definition->definition)
      : std::nullopt;
  if (!product_default)
    return std::nullopt;
  return value.value_or(*product_default);
}

bool LauncherSettingsModel::performance_restart_required() const {
  const auto effective = effective_performance_enabled();
  return effective && *effective != performance_enabled();
}

bool LauncherSettingsModel::display_restart_required() const {
  if (!display_startup_effective_known_) return false;
  return window_size() != effective_window_size() ||
         monitor() != effective_monitor() ||
         fullscreen() != effective_fullscreen();
}

ModelEditResult LauncherSettingsModel::EditableCopy() const {
  ModelEditResult result;
  if (valid_) result.values_ = requested_;
  else result.diagnostics_.push_back({{}, "settings model has no valid snapshot"});
  return result;
}

ModelEditResult LauncherSettingsModel::CycleWindowSize() const {
  auto result = EditableCopy();
  if (!result.ok()) return result;
  auto& next = *result.values_;
  const auto definition = setting_schema::LookupCurrentLauncherSetting("display.window_size");
  const auto current = window_size();
  if (!current) {
    next["display.window_size"] = std::string(definition->definition->allowed_values.front());
    return result;
  }
  const auto choices = definition->definition->allowed_values;
  for (std::size_t i = 0; i < choices.size(); ++i) {
    if (choices[i] != *current) continue;
    if (i + 1 == choices.size()) next.erase("display.window_size");
    else next["display.window_size"] = choices[i + 1];
    return result;
  }
  return result;
}

ModelEditResult LauncherSettingsModel::CycleMonitor(
    const std::vector<DisplayOption>& displays) const {
  auto result = EditableCopy();
  if (!result.ok()) return result;
  auto& next = *result.values_;
  const auto current = monitor();
  if (!current) {
    for (const auto& display : displays) {
      if (display.index >= 0) {
        next["display.monitor"] = std::to_string(display.index);
        break;
      }
    }
    return result;
  }
  for (std::size_t i = 0; i < displays.size(); ++i) {
    if (displays[i].index != *current) continue;
    std::size_t following = i + 1;
    while (following < displays.size() && displays[following].index < 0) ++following;
    if (following == displays.size()) next.erase("display.monitor");
    else next["display.monitor"] = std::to_string(displays[following].index);
    return result;
  }
  next.erase("display.monitor");
  return result;
}

ModelEditResult LauncherSettingsModel::CycleFullscreen() const {
  auto result = EditableCopy();
  if (!result.ok()) return result;
  auto& next = *result.values_;
  const auto value = fullscreen();
  if (!value) next["display.mode"] = "true";
  else if (*value) next["display.mode"] = "false";
  else next.erase("display.mode");
  return result;
}

ModelEditResult LauncherSettingsModel::CycleOutputFit() const {
  auto result = EditableCopy();
  if (!result.ok()) return result;
  const auto definition = setting_schema::LookupCurrentLauncherSetting(
      "display.output_fit");
  if (!definition || !setting_schema::IsLauncherOutputFitContract(
                         *definition->definition)) {
    result.values_.reset();
    result.diagnostics_.push_back(
        {"display.output_fit", "output-fit setting is unavailable"});
    return result;
  }
  auto& next = *result.values_;
  if (output_fit() == "preserve_aspect")
    next["display.output_fit"] = "stretch";
  else
    next.erase("display.output_fit");
  return result;
}

std::string LauncherSettingsModel::frame_pacing() const {
  const auto value = Parsed<std::string>(requested_, "graphics.frame_pacing");
  if (value) return *value;
  const auto definition =
      setting_schema::LookupCurrentLauncherSetting("graphics.frame_pacing");
  if (!definition || !setting_schema::IsLauncherFramePacingContract(
                         *definition->definition))
    return {};
  return std::string(definition->definition->default_value.value);
}

std::string LauncherSettingsModel::aspect() const {
  const auto value = Parsed<std::string>(requested_, "display.aspect");
  if (value) return *value;
  return AspectDefault();
}

std::string LauncherSettingsModel::AspectDefault() {
  const auto definition =
      setting_schema::LookupCurrentLauncherSetting("display.aspect");
  if (!definition ||
      !setting_schema::IsLauncherAspectContract(*definition->definition))
    return {};
  return std::string(definition->definition->default_value.value);
}

bool LauncherSettingsModel::movie_gap_hold() const {
  const auto value = Parsed<bool>(requested_, "graphics.movie_gap_hold");
  if (value) return *value;
  const auto definition =
      setting_schema::LookupCurrentLauncherSetting("graphics.movie_gap_hold");
  if (!definition || !setting_schema::IsLauncherMovieGapHoldContract(
                         *definition->definition))
    return true;
  return setting_schema::ResolveBooleanDefault(*definition->definition)
      .value_or(true);
}

ModelEditResult LauncherSettingsModel::CycleFramePacing() const {
  auto result = EditableCopy();
  if (!result.ok()) return result;
  auto& next = *result.values_;
  if (frame_pacing() == "smooth") next["graphics.frame_pacing"] = "classic";
  else next.erase("graphics.frame_pacing");
  return result;
}

ModelEditResult LauncherSettingsModel::CyclePerformance() const {
  auto result = EditableCopy();
  if (!result.ok()) return result;
  auto& next = *result.values_;
  const auto found = requested_.find("graphics.performance_preset");
  const auto definition = setting_schema::LookupCurrentLauncherSetting(
      "graphics.performance_preset");
  const auto product_default = definition
      ? setting_schema::ResolveBooleanDefault(*definition->definition)
      : std::nullopt;
  if (!product_default) {
    result.values_.reset();
    result.diagnostics_.push_back(
        {{}, "performance setting has no valid ProductDefault"});
    return result;
  }
  const bool current = found == requested_.end()
                           ? *product_default : found->second == "true";
  const bool next_value = !current;
  if (next_value == *product_default) next.erase("graphics.performance_preset");
  else next["graphics.performance_preset"] = next_value ? "true" : "false";
  return result;
}

ModelEditResult LauncherSettingsModel::CycleGamepadPromptLabels() const {
  auto result = EditableCopy();
  if (!result.ok()) return result;
  auto& next = *result.values_;
  const auto definition = setting_schema::LookupCurrentLauncherSetting(
      "controls.gamepad_prompt_labels");
  if (!definition) {
    result.values_.reset();
    result.diagnostics_.push_back(
        {{}, "gamepad prompt-label setting is unavailable"});
    return result;
  }
  const auto current = gamepad_prompt_labels();
  if (!current) {
    next["controls.gamepad_prompt_labels"] =
        std::string(definition->definition->allowed_values.front());
    return result;
  }
  const auto choices = definition->definition->allowed_values;
  for (std::size_t index = 0; index < choices.size(); ++index) {
    if (choices[index] != *current) continue;
    if (index + 1 == choices.size())
      next.erase("controls.gamepad_prompt_labels");
    else
      next["controls.gamepad_prompt_labels"] = choices[index + 1];
    return result;
  }
  result.values_.reset();
  result.diagnostics_.push_back(
      {{"controls.gamepad_prompt_labels"},
       "gamepad prompt-label value is outside the schema"});
  return result;
}

namespace {

constexpr std::string_view kLauncherRowIds[] = {
    "display.window_size", "display.monitor", "display.mode",
    "display.output_fit", "graphics.performance_preset",
    "graphics.frame_pacing", "display.aspect", "graphics.movie_gap_hold",
    "controls.gamepad_prompt_labels", "launcher.ui_scale", "launcher.high_contrast", "launcher.reduce_motion",
    "launcher.quick_start"};

bool IsLauncherRowId(std::string_view id) {
  for (const auto row : kLauncherRowIds)
    if (row == id) return true;
  return false;
}

}  // namespace

std::vector<std::optional<std::string>> LauncherSettingsModel::Choices(
    std::string_view stable_id,
    const std::vector<DisplayOption>& displays) const {
  std::vector<std::optional<std::string>> choices;
  if (stable_id == "display.window_size" ||
      stable_id == "controls.gamepad_prompt_labels") {
    const auto definition = setting_schema::LookupCurrentLauncherSetting(stable_id);
    if (!definition) return choices;
    choices.emplace_back(std::nullopt);
    for (const auto value : definition->definition->allowed_values)
      choices.emplace_back(std::string(value));
  } else if (stable_id == "display.monitor") {
    choices.emplace_back(std::nullopt);
    for (const auto& display : displays)
      if (display.index >= 0) choices.emplace_back(std::to_string(display.index));
  } else if (stable_id == "display.mode") {
    choices = {std::nullopt, std::string("true"), std::string("false")};
  } else if (stable_id == "display.output_fit") {
    choices = {std::nullopt, std::string("stretch")};
  } else if (stable_id == "launcher.ui_scale") {
    // Unset already means 100%; the larger sizes are the explicit ones.
    choices = {std::nullopt, std::string("130"), std::string("150")};
  } else if (stable_id == "launcher.high_contrast" ||
             stable_id == "launcher.reduce_motion" ||
             stable_id == "launcher.quick_start") {
    // Unset already means off.
    choices = {std::nullopt, std::string("true")};
  } else if (stable_id == "display.aspect") {
    // Unset already means the product default; the other shapes are explicit.
    const auto definition = setting_schema::LookupCurrentLauncherSetting(stable_id);
    if (!definition) return choices;
    choices.emplace_back(std::nullopt);
    const std::string fallback = AspectDefault();
    for (const auto value : definition->definition->allowed_values)
      if (value != fallback) choices.emplace_back(std::string(value));
  } else if (stable_id == "graphics.frame_pacing") {
    // Unset already means Smooth (MAILBOX); Classic (FIFO) is the explicit one.
    choices = {std::nullopt, std::string("classic")};
  } else if (stable_id == "graphics.movie_gap_hold") {
    // Unset already means On (the hold); Off (the original game) is explicit.
    choices = {std::nullopt, std::string("false")};
  } else if (stable_id == "graphics.performance_preset") {
    // Unset already means On, so On is "key absent"; Off is the explicit one.
    choices = {std::nullopt, std::string("false")};
  }
  return choices;
}

std::size_t LauncherSettingsModel::CurrentChoice(
    std::string_view stable_id,
    const std::vector<DisplayOption>& displays) const {
  const auto choices = Choices(stable_id, displays);
  const auto found = requested_.find(std::string(stable_id));
  if (found == requested_.end()) return 0;
  const std::string& value = found->second;
  // Explicit spellings of the default fold onto "absent".
  if (stable_id == "display.output_fit" && value == "preserve_aspect") return 0;
  if (stable_id == "graphics.performance_preset" && value == "true") return 0;
  if (stable_id == "graphics.frame_pacing" && value == "smooth") return 0;
  if (stable_id == "display.aspect" && value == AspectDefault()) return 0;
  if (stable_id == "graphics.movie_gap_hold" && value == "true") return 0;
  if (stable_id == "launcher.ui_scale" && value == "100") return 0;
  if ((stable_id == "launcher.high_contrast" ||
       stable_id == "launcher.reduce_motion" ||
       stable_id == "launcher.quick_start") && value == "false") return 0;
  for (std::size_t i = 1; i < choices.size(); ++i)
    if (choices[i] && *choices[i] == value) return i;
  return 0;  // not offered here (a vanished monitor): shown as the default
}

ModelEditResult LauncherSettingsModel::Select(
    std::string_view stable_id, std::size_t index,
    const std::vector<DisplayOption>& displays) const {
  auto result = EditableCopy();
  if (!result.ok()) return result;
  const auto choices = Choices(stable_id, displays);
  if (index >= choices.size()) {
    result.values_.reset();
    result.diagnostics_.push_back({std::string(stable_id), "no such choice"});
    return result;
  }
  auto& next = *result.values_;
  if (choices[index]) next[std::string(stable_id)] = *choices[index];
  else next.erase(std::string(stable_id));
  return result;
}

ModelEditResult LauncherSettingsModel::Step(
    std::string_view stable_id, int delta,
    const std::vector<DisplayOption>& displays) const {
  const auto choices = Choices(stable_id, displays);
  if (choices.empty()) {
    ModelEditResult result;
    result.diagnostics_.push_back({std::string(stable_id), "unknown setting"});
    return result;
  }
  const long count = static_cast<long>(choices.size());
  const long current = static_cast<long>(CurrentChoice(stable_id, displays));
  const long next = (((current + delta) % count) + count) % count;
  return Select(stable_id, static_cast<std::size_t>(next), displays);
}

ModelEditResult LauncherSettingsModel::Reset(std::string_view stable_id) const {
  auto result = EditableCopy();
  if (!result.ok()) return result;
  if (!IsLauncherRowId(stable_id)) {
    result.values_.reset();
    result.diagnostics_.push_back({std::string(stable_id), "unknown setting"});
    return result;
  }
  result.values_->erase(std::string(stable_id));
  return result;
}

ModelEditResult LauncherSettingsModel::ResetAll() const {
  auto result = EditableCopy();
  if (!result.ok()) return result;
  for (const auto id : kLauncherRowIds) result.values_->erase(std::string(id));
  return result;
}

bool LauncherSettingsModel::IsChanged(std::string_view stable_id) const {
  const auto found = requested_.find(std::string(stable_id));
  if (found == requested_.end()) return false;
  // An explicit spelling of the default is not a change.
  if (stable_id == "display.output_fit" && found->second == "preserve_aspect")
    return false;
  if (stable_id == "graphics.performance_preset" && found->second == "true")
    return false;
  if (stable_id == "graphics.frame_pacing" && found->second == "smooth")
    return false;
  if (stable_id == "display.aspect" && found->second == AspectDefault())
    return false;
  if (stable_id == "graphics.movie_gap_hold" && found->second == "true")
    return false;
  if (stable_id == "launcher.ui_scale" && found->second == "100") return false;
  if ((stable_id == "launcher.high_contrast" ||
       stable_id == "launcher.reduce_motion" ||
       stable_id == "launcher.quick_start") && found->second == "false")
    return false;
  return true;
}

ModelEditResult LauncherSettingsModel::SeedDeckDefaults() const {
  auto result = EditableCopy();
  if (!result.ok()) return result;
  auto& next = *result.values_;
  next["display.window_size"] = "720p";
  next["display.mode"] = "true";
  return result;
}

}  // namespace thps
