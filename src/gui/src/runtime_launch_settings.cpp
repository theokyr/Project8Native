#include "runtime_launch_settings.h"

#include <charconv>
#include <iterator>
#include <limits>
#include <unordered_set>

namespace thps {

RuntimeProjectionResult::RuntimeProjectionResult(
    RuntimeProjectionResult&& other) noexcept
    : settings_(std::move(other.settings_)),
      diagnostics_(std::move(other.diagnostics_)),
      renderable_(other.renderable_) {
  other.renderable_ = false;
}

RuntimeProjectionResult& RuntimeProjectionResult::operator=(
    RuntimeProjectionResult&& other) noexcept {
  if (this == &other) return *this;
  settings_ = std::move(other.settings_);
  diagnostics_ = std::move(other.diagnostics_);
  renderable_ = other.renderable_;
  other.renderable_ = false;
  return *this;
}

const std::vector<std::string>& RuntimeResolutionChoices() {
  return Settings::ResolutionChoices();
}

bool IsExplicitRuntimeMode(const std::string& value, int* width, int* height) {
  return Settings::IsExplicitMode(value, width, height);
}

const std::vector<std::pair<std::string, std::string>>& RuntimePerformanceFlags() {
  return Settings::PerformanceFlags();
}

bool IsRuntimeManagedArgument(std::string_view argument) {
  constexpr std::string_view display_names[] = {
      "resolution", "window_width", "window_height", "video_mode_width",
      "video_mode_height", "monitor", "fullscreen", "present_letterbox",
      "native_present_mode", "native_aspect", "native_movie_gap_hold"};
  for (const auto name : display_names) {
    const std::string prefix = "--" + std::string(name) + "=";
    if (argument.starts_with(prefix)) return true;
  }
  for (const auto& [name, value] : RuntimePerformanceFlags()) {
    (void)value;
    const std::string prefix = "--" + name + "=";
    if (argument.starts_with(prefix)) return true;
  }
  return false;
}

class RuntimeProjectionBuilder {
 public:
  static RuntimeProjectionResult Project(
    const settings_transaction::Values& requested,
    RuntimeLaunchCapabilities capabilities,
    std::span<const setting_schema::SettingDefinition> definitions) {
  RuntimeProjectionResult result;
  if (definitions.empty()) definitions = setting_schema::CurrentLauncherSettings();
  std::unordered_set<std::string> admitted;
  std::unordered_set<std::string> launcher_only;
  bool output_fit_admitted = false;
  result.settings_.native_stage_ = capabilities.native_stage;
  for (const auto& definition : definitions) {
    if (definition.stable_id == "controls.gamepad_prompt_labels") {
      if (setting_schema::IsLauncherGamepadPromptLabelsContract(definition))
        launcher_only.emplace(definition.stable_id);
      continue;
    }
    if (definition.stable_id.starts_with("launcher.")) {
      // How the launcher itself looks, moves and starts: never a launch argument.
      if (setting_schema::IsLauncherPresentationContract(definition))
        launcher_only.emplace(definition.stable_id);
      continue;
    }
    if (definition.stable_id == "display.output_fit") {
      if (setting_schema::IsLauncherOutputFitContract(definition)) {
        admitted.emplace(definition.stable_id);
        result.settings_.output_fit_ =
            std::string(definition.default_value.value);
        output_fit_admitted = true;
      }
      continue;
    }
    if (definition.stable_id == "display.aspect") {
      if (setting_schema::IsLauncherAspectContract(definition)) {
        admitted.emplace(definition.stable_id);
        result.settings_.aspect_ = std::string(definition.default_value.value);
      }
      continue;
    }
    if (definition.stable_id == "graphics.movie_gap_hold") {
      if (setting_schema::IsLauncherMovieGapHoldContract(definition)) {
        const auto default_value = setting_schema::ResolveBooleanDefault(definition);
        if (default_value) {
          admitted.emplace(definition.stable_id);
          result.settings_.movie_gap_hold_ = *default_value;
        }
      }
      continue;
    }
    if (definition.stable_id == "graphics.frame_pacing") {
      if (setting_schema::IsLauncherFramePacingContract(definition)) {
        admitted.emplace(definition.stable_id);
        result.settings_.frame_pacing_ =
            std::string(definition.default_value.value);
      }
      continue;
    }
    if (definition.lifecycle == setting_schema::Lifecycle::ProcessRestart &&
        definition.scope != setting_schema::Scope::DerivedEffective)
      admitted.emplace(definition.stable_id);
    if (definition.stable_id == "graphics.performance_preset" &&
        definition.default_value.semantics ==
            setting_schema::DefaultSemantics::ProductDefault) {
      const auto default_value = setting_schema::ResolveBooleanDefault(definition);
      if (default_value) result.settings_.performance_preset_ = *default_value;
      else result.diagnostics_.push_back(
          {std::string(definition.stable_id), "invalid boolean product default"});
    }
  }
  if (!output_fit_admitted) {
    result.diagnostics_.push_back(
        {"display.output_fit", "required output-fit schema contract is unavailable"});
  }
  for (const auto& [id, value] : requested) {
    const auto lookup = setting_schema::LookupSetting(definitions, id);
    if (!lookup || lookup->matched_alias ||
        (!admitted.contains(id) && !launcher_only.contains(id))) {
      result.diagnostics_.push_back({id, "unknown, aliased, or non-process setting ID"});
      continue;
    }
    const auto normalized = setting_schema::NormalizeSettingScalar(
        definitions, id, value);
    if (!normalized || *normalized != value) {
      result.diagnostics_.push_back({id, "non-canonical runtime setting value"});
      continue;
    }
    if (launcher_only.contains(id)) continue;
    if (id == "display.window_size") result.settings_.window_size_ = value;
    else if (id == "display.monitor") {
      unsigned monitor = 0;
      const auto parsed = std::from_chars(value.data(), value.data() + value.size(), monitor);
      if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() ||
          monitor == std::numeric_limits<unsigned>::max())
        result.diagnostics_.push_back({id, "monitor ordinal cannot be translated safely"});
      else result.settings_.monitor_ = monitor;
    } else if (id == "display.mode") result.settings_.fullscreen_ = value == "true";
    else if (id == "display.output_fit") result.settings_.output_fit_ = value;
    else if (id == "graphics.frame_pacing") result.settings_.frame_pacing_ = value;
    else if (id == "display.aspect") result.settings_.aspect_ = value;
    else if (id == "graphics.movie_gap_hold")
      result.settings_.movie_gap_hold_ = value == "true";
    else if (id == "internal.compatibility_sync") {
      if (!capabilities.diagnostic_build)
        result.diagnostics_.push_back({id, "internal compatibility setting requires a diagnostic build"});
      else result.settings_.compatibility_sync_ = value == "true";
    } else if (id == "graphics.performance_preset") {
      result.settings_.performance_preset_ = value == "true";
    } else result.diagnostics_.push_back({id, "admitted schema row has no runtime mapping"});
  }
  result.renderable_ = result.diagnostics_.empty();
  return result;
  }
};

RuntimeProjectionResult ProjectRuntimeLaunchSettings(
    const settings_transaction::Values& requested,
    RuntimeLaunchCapabilities capabilities) {
  return RuntimeProjectionBuilder::Project(
      requested, capabilities, setting_schema::CurrentLauncherSettings());
}

#ifdef THPS_RUNTIME_LAUNCH_TESTING
RuntimeProjectionResult ProjectRuntimeLaunchSettingsForTest(
    const settings_transaction::Values& requested,
    RuntimeLaunchCapabilities capabilities,
    std::span<const setting_schema::SettingDefinition> definitions) {
  return RuntimeProjectionBuilder::Project(requested, capabilities, definitions);
}
#endif

std::vector<std::string> RuntimeProjectionResult::RenderManagedArguments() const {
  if (!ok()) return {};
  const RuntimeLaunchSettings& settings = settings_;
  std::vector<std::string> argv;
  if (settings.window_size_) {
    int width = 0, height = 0;
    if (IsExplicitRuntimeMode(*settings.window_size_, &width, &height)) {
      argv.push_back("--window_width=" + std::to_string(width));
      argv.push_back("--window_height=" + std::to_string(height));
      argv.push_back("--video_mode_width=" + std::to_string(width));
      argv.push_back("--video_mode_height=" + std::to_string(height));
    } else argv.push_back("--resolution=" + *settings.window_size_);
  }
  if (settings.monitor_) argv.push_back("--monitor=" + std::to_string(*settings.monitor_ + 1));
  if (settings.fullscreen_) argv.push_back(std::string("--fullscreen=") + (*settings.fullscreen_ ? "true" : "false"));
  else if (settings.window_size_) argv.push_back("--fullscreen=false");
  if (settings.output_fit_) {
    argv.push_back(std::string("--present_letterbox=") +
                   (*settings.output_fit_ == "preserve_aspect" ? "true"
                                                                 : "false"));
  }
  if (settings.native_stage_ && settings.aspect_)
    argv.push_back("--native_aspect=" + *settings.aspect_);
  if (settings.native_stage_ && settings.frame_pacing_)
    argv.push_back(std::string("--native_present_mode=") +
                   (*settings.frame_pacing_ == "classic" ? "0" : "1"));
  if (settings.native_stage_ && settings.movie_gap_hold_)
    argv.push_back(std::string("--native_movie_gap_hold=") +
                   (*settings.movie_gap_hold_ ? "true" : "false"));
  if (settings.compatibility_sync_) argv.push_back(std::string("--vsync=") + (*settings.compatibility_sync_ ? "true" : "false"));
  if (settings.performance_preset_)
    for (const auto& [name, value] : RuntimePerformanceFlags()) argv.push_back("--" + name + "=" + value);
  return argv;
}

std::vector<std::string> RuntimeProjectionResult::Render(
    const LaunchPaths& paths) const {
  if (!ok()) return {};
  std::vector<std::string> argv = {paths.launcher_exe.string(),
      "--game_data_root=" + paths.game_data_root.string()};
  if (!paths.user_data_root.empty()) argv.push_back("--user_data_root=" + paths.user_data_root.string());
  argv.push_back("--mnk_mode=true");
  argv.push_back("--gpu_plugin=xenos");
  if (!paths.breadcrumb.empty()) argv.push_back("--launcher-breadcrumb=" + paths.breadcrumb.string());
  if (!paths.backend_gpu_record.empty())
    argv.push_back("--thps_backend_gpu_record=" +
                   paths.backend_gpu_record.string());
  auto managed = RenderManagedArguments();
  argv.insert(argv.end(), std::make_move_iterator(managed.begin()),
              std::make_move_iterator(managed.end()));
  return argv;
}

}  // namespace thps
