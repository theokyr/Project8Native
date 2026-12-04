#include "launch_summary.h"

namespace thps {

std::string WindowSizeWords(std::string_view value) {
  if (value == "4k") return "4K";
  const std::size_t x = value.find('x');
  if (x != std::string_view::npos && x > 0 && x + 1 < value.size()) {
    std::string out(value.substr(0, x));
    out += "\xC3\x97";  // U+00D7 MULTIPLICATION SIGN
    out += value.substr(x + 1);
    return out;
  }
  return std::string(value);
}

LaunchSummary BuildLaunchSummary(const LauncherSettingsModel& model,
                                 std::span<const DisplayOption> displays,
                                 std::string_view profile_name,
                                 const LocalizationCatalog& catalog,
                                 bool native_stage) {
  LaunchSummary summary;
  // Size. Unset means the game chooses.
  const auto size = model.window_size();
  const std::string size_words = size ? WindowSizeWords(*size)
                                     : catalog.Translate("launcher.summary.size_default");

  // Mode. RenderArgv emits --fullscreen=false whenever a size is chosen and the
  // mode is not, so that case is known and resolves to "Windowed"; only an
  // entirely unset pair is left to the game.
  const auto fullscreen = model.fullscreen();
  std::string mode_words;
  if (fullscreen) {
    mode_words = catalog.Translate(*fullscreen ? "launcher.value.fullscreen"
                                               : "launcher.value.windowed");
  } else if (size) {
    mode_words = catalog.Translate("launcher.value.windowed");
  } else {
    mode_words = catalog.Translate("launcher.summary.mode_default");
  }

  // Display. The index the model stores is the game's monitor ordinal.
  std::string display_words = catalog.Translate("launcher.summary.display_default");
  if (const auto monitor = model.monitor()) {
    display_words = catalog.Format("launcher.summary.display_number",
                                   {{"number", std::to_string(*monitor + 1)}});
    for (const DisplayOption& option : displays) {
      if (option.index == *monitor && !option.name.empty()) {
        display_words = catalog.Format(
            "launcher.summary.display_named",
            {{"number", std::to_string(*monitor + 1)}, {"name", option.name}});
        break;
      }
    }
  }
  summary.resolution.label = catalog.Translate("launcher.summary.resolution");
  // Nothing chosen at all reads as one sentence rather than three repeats.
  summary.resolution.value =
      !size && !fullscreen && !model.monitor()
          ? catalog.Translate("launcher.summary.all_default")
          : catalog.Format("launcher.summary.resolution_line",
                           {{"size", size_words},
                            {"mode", mode_words},
                            {"display", display_words}});

  if (!native_stage) {
    summary.picture.label = catalog.Translate("launcher.summary.picture");
    summary.picture.value = catalog.Format(
        "launcher.summary.picture_line",
        {{"fit", catalog.Translate(model.output_fit() == "stretch"
                                       ? "launcher.value.stretch"
                                       : "launcher.value.preserve_aspect")},
         {"boost", catalog.Translate(model.performance_enabled()
                                         ? "launcher.value.on"
                                         : "launcher.value.off")}});
  }

  summary.profile.label = catalog.Translate("launcher.summary.profile");
  summary.profile.value = std::string(profile_name);
  return summary;
}

}  // namespace thps
