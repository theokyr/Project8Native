// The "what Play will use" lines: resolved Game-default words for each setting
// combination, including the Deck seed. Pure; uses the real English catalog.

#include "../src/launch_summary.h"

#include <iostream>
#include <string>

#include "../src/launcher_localization.h"
#include "../src/setting_schema.h"

namespace {

int g_failures = 0;

void Check(bool condition, const std::string& message) {
  if (condition) return;
  std::cerr << "FAIL: " << message << '\n';
  ++g_failures;
}

void ExpectEq(const std::string& got, const std::string& want,
              const std::string& what) {
  if (got == want) return;
  std::cerr << "FAIL: " << what << "\n  got : " << got << "\n  want: " << want
            << '\n';
  ++g_failures;
}

thps::LauncherSettingsModel Model(thps::settings_authority::Values values) {
  thps::settings_transaction::Snapshot snapshot;
  snapshot.revision = 1;
  snapshot.requested = std::move(values);
  thps::LauncherSettingsModel model;
  if (!model.Refresh(snapshot)) {
    std::cerr << "FAIL: model rejected a fixture snapshot\n";
    ++g_failures;
  }
  return model;
}

const std::vector<thps::DisplayOption> kDisplays = {
    {-1, "Game default"},
    {0, "DP-1 (2560x1440 @ 144 Hz)"},
    {1, "HDMI-A-1 (1920x1080 @ 60 Hz)"}};

}  // namespace

int main() {
  const thps::LocalizationCatalog catalog(thps::LauncherEnglishCatalog());
  const std::string all = "Game default (the game picks size, mode and display)";
  const std::string size_def = "Game default size", mode_def = "Game default mode",
                    display_def = "Game default display";

  // Nothing chosen: every Game default is spelled out, performance boost reads
  // as On (unset resolves to the product default), picture as preserve aspect.
  {
    const auto s = thps::BuildLaunchSummary(Model({}), kDisplays, "default", catalog);
    ExpectEq(s.resolution.label, "Resolution", "resolution label");
    ExpectEq(s.resolution.value, all,
             "all-default resolution line");
    ExpectEq(s.picture.value, "Preserve aspect · Performance boost On",
             "default picture line");
    ExpectEq(s.profile.label, "Profile", "profile label");
    ExpectEq(s.profile.value, "default", "profile name");
  }

  // A chosen size with no explicit mode resolves the mode to Windowed (that is
  // what the argv renderer emits), not to "Game default".
  {
    const auto s = thps::BuildLaunchSummary(
        Model({{"display.window_size", "1080p"}}), kDisplays, "default", catalog);
    ExpectEq(s.resolution.value, "1080p · Windowed · " + display_def,
             "size without mode resolves to Windowed");
  }

  // The Deck seed: 720p, fullscreen, and (with the Deck's one display) default.
  {
    const auto seed = Model({}).SeedDeckDefaults();
    Check(seed.ok(), "Deck seed is available");
    const auto s = thps::BuildLaunchSummary(Model(seed.values()), kDisplays, "default",
                                            catalog);
    ExpectEq(s.resolution.value, "720p · Fullscreen · " + display_def,
             "Deck seed reads as 720p fullscreen");
  }

  // Explicit display: 1-based number and the launcher's own description.
  {
    const auto s = thps::BuildLaunchSummary(
        Model({{"display.window_size", "4k"},
               {"display.mode", "true"},
               {"display.monitor", "1"}}),
        kDisplays, "second", catalog);
    ExpectEq(s.resolution.value, "4K · Fullscreen · Display 2: HDMI-A-1 (1920x1080 @ 60 Hz)",
             "explicit monitor is named");
    ExpectEq(s.profile.value, "second", "profile follows the argument");
  }

  // A monitor the enumeration no longer has still shows its number.
  {
    const auto s = thps::BuildLaunchSummary(
        Model({{"display.monitor", "5"}}), kDisplays, "default", catalog);
    ExpectEq(s.resolution.value, size_def + " · " + mode_def + " · Display 6",
             "unplugged monitor shows only its number");
  }

  // Explicit windowed mode and an exact mode size.
  {
    const auto s = thps::BuildLaunchSummary(
        Model({{"display.window_size", "1280x800"}, {"display.mode", "false"}}),
        kDisplays, "default", catalog);
    ExpectEq(s.resolution.value, "1280×800 · Windowed · " + display_def,
             "exact size uses a multiplication sign");
  }

  // Picture line: stretch and performance off.
  {
    const auto s = thps::BuildLaunchSummary(
        Model({{"display.output_fit", "stretch"},
               {"graphics.performance_preset", "false"}}),
        kDisplays, "default", catalog);
    ExpectEq(s.picture.value, "Stretch · Performance boost Off",
             "stretch with boost off");
  }
  {
    const auto s = thps::BuildLaunchSummary(
        Model({{"graphics.performance_preset", "true"}}), kDisplays, "default",
        catalog);
    ExpectEq(s.picture.value, "Preserve aspect · Performance boost On",
             "explicit boost on");
  }

  ExpectEq(thps::WindowSizeWords("720p"), "720p", "720p unchanged");
  ExpectEq(thps::WindowSizeWords("4k"), "4K", "4k capitalised");
  ExpectEq(thps::WindowSizeWords("weird"), "weird", "unknown shown as stored");

  // Pseudo-locales must flow through every string (no hard-coded English).
  {
    thps::LocalizationCatalog pseudo(thps::LauncherEnglishCatalog());
    pseudo.SetLocale("qps-ploc");
    const auto s = thps::BuildLaunchSummary(Model({}), kDisplays, "default", pseudo);
    Check(s.resolution.label != "Resolution" && s.picture.value != "Preserve aspect · Performance boost On",
          "the summary is localised through the catalog");
    Check(s.resolution.value.find("Game default") == std::string::npos,
          "no English survives in a pseudo-localised summary");
  }
  // Native stage (release gap B2): the supervisor drops the performance flags and
  // the native presenter has no letterbox, so the Picture row would show two
  // settings that do nothing. It is left empty; the resolution row is unchanged.
  {
    const auto model = Model({{"graphics.performance_preset", "false"},
                              {"display.output_fit", "stretch"},
                              {"display.window_size", "720p"}});
    const auto native =
        thps::BuildLaunchSummary(model, kDisplays, "default", catalog, true);
    Check(native.picture.label.empty() && native.picture.value.empty(),
          "native stage: the Picture row is empty");
    const auto emulated =
        thps::BuildLaunchSummary(model, kDisplays, "default", catalog, false);
    Check(emulated.picture.value.find("Performance boost Off") != std::string::npos,
          "non-native stage: the Picture row still names the boost");
    ExpectEq(native.resolution.value, emulated.resolution.value,
             "native stage leaves the resolution row alone");
    ExpectEq(native.profile.value, "default", "native stage keeps the profile row");
  }

  return g_failures == 0 ? 0 : 1;
}
