#include "../src/launcher_settings_model.h"

#include <cstdio>

namespace {
int failures = 0;
void Check(bool value, const char* message) {
  if (!value) { std::fprintf(stderr, "FAIL: %s\n", message); ++failures; }
}

thps::settings_transaction::Snapshot Snapshot(
    thps::settings_authority::Values values = {}) {
  return {7, std::move(values), {{"effective.only", "ignored"}}};
}

void TestRefreshAndCycles() {
  thps::LauncherSettingsModel model;
  Check(model.Refresh(Snapshot({{"internal.compatibility_sync", "true"},
                                {"graphics.performance_preset", "true"}}),
                      {.diagnostic_build = true}) && model.revision() == 7,
        "valid requested snapshot refreshes without reading effective state");
  auto window = model.CycleWindowSize();
  Check(window.ok() && window.values().at("display.window_size") == "720p" &&
            window.values().at("internal.compatibility_sync") == "true",
        "window cycle starts unset at first schema value and preserves hidden IDs");
  Check(!model.requested().contains("display.window_size"),
        "prospective edits do not leak into the authoritative refreshed model");
  for (int i = 0; i < 5; ++i) {
    Check(model.Refresh(Snapshot(window.values()), {.diagnostic_build = true}), "window step refreshes");
    window = model.CycleWindowSize();
  }
  Check(!window.values().contains("display.window_size"), "window cycle returns to unset");

  model.Refresh(Snapshot());
  auto full = model.CycleFullscreen();
  Check(full.values().at("display.mode") == "true", "fullscreen unset cycles true");
  model.Refresh(Snapshot(full.values())); full = model.CycleFullscreen();
  Check(full.values().at("display.mode") == "false", "fullscreen true cycles false");
  model.Refresh(Snapshot(full.values())); full = model.CycleFullscreen();
  Check(!full.values().contains("display.mode"), "fullscreen false cycles absent");

  model.Refresh(Snapshot());
  Check(model.output_fit() == "preserve_aspect",
        "absent output fit resolves from its product default");
  auto output_fit = model.CycleOutputFit();
  Check(output_fit.ok() &&
            output_fit.values().at("display.output_fit") == "stretch",
        "preserve aspect cycles to explicit stretch");
  model.Refresh(Snapshot(output_fit.values()));
  output_fit = model.CycleOutputFit();
  Check(output_fit.ok() && !output_fit.values().contains("display.output_fit"),
        "stretch cycles back to sparse product-default preserve aspect");

  model.Refresh(Snapshot());
  Check(model.frame_pacing() == "smooth",
        "absent frame pacing resolves to the Smooth product default");
  auto pacing = model.CycleFramePacing();
  Check(pacing.ok() && pacing.values().at("graphics.frame_pacing") == "classic",
        "smooth cycles to explicit classic");
  model.Refresh(Snapshot(pacing.values()));
  Check(model.frame_pacing() == "classic" && model.IsChanged("graphics.frame_pacing"),
        "classic reads back and is a change");
  pacing = model.CycleFramePacing();
  Check(pacing.ok() && !pacing.values().contains("graphics.frame_pacing"),
        "classic cycles back to the sparse default");
  model.Refresh(Snapshot({{"graphics.frame_pacing", "smooth"}}));
  Check(!model.IsChanged("graphics.frame_pacing") &&
            model.CurrentChoice("graphics.frame_pacing", {}) == 0,
        "an explicit smooth folds onto the default");

  model.Refresh(Snapshot());
  Check(model.movie_gap_hold(),
        "absent movie gap hold resolves to the On product default");
  Check(model.Choices("graphics.movie_gap_hold", {}).size() == 2 &&
            !model.Choices("graphics.movie_gap_hold", {})[0] &&
            *model.Choices("graphics.movie_gap_hold", {})[1] == "false",
        "movie gap hold offers the sparse default and explicit Off");
  auto gap = model.Step("graphics.movie_gap_hold", 1, {});
  Check(gap.ok() && gap.values().at("graphics.movie_gap_hold") == "false",
        "On steps to explicit Off (the original game)");
  model.Refresh(Snapshot(gap.values()));
  Check(!model.movie_gap_hold() && model.IsChanged("graphics.movie_gap_hold") &&
            model.CurrentChoice("graphics.movie_gap_hold", {}) == 1,
        "Off reads back and is a change");
  gap = model.Step("graphics.movie_gap_hold", 1, {});
  Check(gap.ok() && !gap.values().contains("graphics.movie_gap_hold"),
        "Off steps back to the sparse default");
  model.Refresh(Snapshot({{"graphics.movie_gap_hold", "true"}}));
  Check(model.movie_gap_hold() && !model.IsChanged("graphics.movie_gap_hold") &&
            model.CurrentChoice("graphics.movie_gap_hold", {}) == 0,
        "an explicit true folds onto the default");
  Check(model.Reset("graphics.movie_gap_hold").ok(),
        "the gap hold is a resettable launcher row");

  model.Refresh(Snapshot());
  const auto performance_definition =
      thps::setting_schema::LookupCurrentLauncherSetting(
          "graphics.performance_preset");
  const auto schema_default = thps::setting_schema::ResolveBooleanDefault(
      *performance_definition->definition);
  Check(schema_default && model.performance_enabled() == *schema_default,
        "absent performance presentation resolves from ProductDefault schema");
  auto performance = model.CyclePerformance();
  Check(performance.values().at("graphics.performance_preset") == "false", "default On cycles explicit Off");
  model.Refresh(Snapshot(performance.values())); performance = model.CyclePerformance();
  Check(!performance.values().contains("graphics.performance_preset"), "Off cycles schema-default On absence");

  model.Refresh(Snapshot());
  constexpr const char* expected_prompt_values[] = {
      "a_b", "b_a", "cross_circle", "south_east"};
  for (const char* expected : expected_prompt_values) {
    const auto prompt = model.CycleGamepadPromptLabels();
    Check(prompt.ok() &&
              prompt.values().at("controls.gamepad_prompt_labels") == expected,
          "prompt-label cycle follows the exact schema order");
    Check(model.Refresh(Snapshot(prompt.values())),
          "each canonical prompt-label proposal refreshes");
  }
  const auto automatic = model.CycleGamepadPromptLabels();
  Check(automatic.ok() &&
            !automatic.values().contains("controls.gamepad_prompt_labels"),
        "final prompt-label choice cycles to absent Automatic");
}

void TestMonitorSeedAndFailure() {
  thps::LauncherSettingsModel model;
  model.Refresh(Snapshot({{"internal.compatibility_sync", "false"}}),
                {.diagnostic_build = true});
  const std::vector<thps::DisplayOption> displays =
      {{-1, "Game default"}, {0, "Panel"}, {2, "External"}};
  auto monitor = model.CycleMonitor(displays);
  Check(monitor.values().at("display.monitor") == "0", "missing monitor selects first real display");
  model.Refresh(Snapshot(monitor.values()), {.diagnostic_build = true});
  monitor = model.CycleMonitor(displays);
  Check(monitor.values().at("display.monitor") == "2", "current monitor advances to next display");
  model.Refresh(Snapshot({{"display.monitor", "1"}}));
  Check(!model.CycleMonitor(displays).values().contains("display.monitor"),
        "unplugged current monitor returns to default absence");

  model.Refresh(Snapshot({{"internal.compatibility_sync", "false"}}),
                {.diagnostic_build = true});
  const auto seeded = model.SeedDeckDefaults();
  Check(seeded.values().at("display.window_size") == "720p" &&
            seeded.values().at("display.mode") == "true" &&
            seeded.values().at("internal.compatibility_sync") == "false",
        "Deck seed atomically adds both defaults without dropping hidden IDs");

  Check(!model.Refresh(Snapshot({{"future.setting", "true"}})) && !model.valid() &&
            model.requested().empty(),
        "unknown or invalid snapshots fail closed without editable state");
  Check(!model.CycleWindowSize().ok() && !model.CycleMonitor(displays).ok() &&
            !model.CycleFullscreen().ok() && !model.CyclePerformance().ok() &&
            !model.CycleOutputFit().ok() &&
            !model.CycleGamepadPromptLabels().ok() &&
            !model.SeedDeckDefaults().ok(),
        "failed-refresh model offers no proposal for any edit");

  thps::LauncherSettingsModel never_loaded;
  Check(!never_loaded.CycleWindowSize().ok() &&
            !never_loaded.CycleMonitor(displays).ok() &&
            !never_loaded.CycleFullscreen().ok() &&
            !never_loaded.CycleOutputFit().ok() &&
            !never_loaded.CyclePerformance().ok() &&
            !never_loaded.CycleGamepadPromptLabels().ok() &&
            !never_loaded.SeedDeckDefaults().ok(),
        "default-constructed model offers no proposal for any edit");
}

void TestRequestedEffectiveComparisonResolvesSparseDefaults() {
  thps::LauncherSettingsModel model;
  Check(model.Refresh(Snapshot(), {}, thps::settings_authority::Values{}, true) &&
            model.effective_performance_enabled() == true &&
            !model.performance_restart_required(),
        "known sparse requested/effective maps compare at ProductDefault");
  Check(model.Refresh(Snapshot({{"graphics.performance_preset", "false"}}),
                      {}, thps::settings_authority::Values{}) &&
            model.effective_performance_enabled() == true &&
            model.performance_restart_required(),
        "explicit requested Off differs from effective sparse default On");
  Check(model.Refresh(Snapshot({{"graphics.performance_preset", "false"}})) &&
            !model.effective_performance_enabled() &&
            !model.performance_restart_required(),
        "absent startup witness keeps effective state Unknown");
}

void TestPromptPublicationFollowsCommitOutcome() {
  using Values = thps::settings_authority::Values;
  thps::LauncherSettingsModel model;
  const Values verified{{"controls.gamepad_prompt_labels", "a_b"}};
  Check(model.Refresh({7, verified, {}}),
        "prompt publication fixture starts from a verified value");

  const auto proposed = model.CycleGamepadPromptLabels();
  Check(proposed.ok() &&
            proposed.values().at("controls.gamepad_prompt_labels") == "b_a",
        "fixture proposes the next prompt value without publishing it");
  Check(model.Refresh({8, proposed.values(), {}}) &&
            model.revision() == 8 &&
            model.gamepad_prompt_labels() == "b_a",
        "a committed read-back publishes the new prompt value");

  Check(model.Refresh({7, verified, {}}) &&
            model.RefreshAfterUncommittedPromptChange(
                {7, verified, {}}, std::string("a_b")) &&
            model.revision() == 7 &&
            model.gamepad_prompt_labels() == "a_b",
        "an ordinary save failure retains the verified prompt and revision");
  Check(model.RefreshAfterUncommittedPromptChange(
            {7, verified, {}}, std::string("a_b")) &&
            model.gamepad_prompt_labels() == "a_b",
        "a rolled-back read-back mismatch retains the verified prompt");

  const Values uncertain{{"display.mode", "true"},
                         {"controls.gamepad_prompt_labels", "cross_circle"}};
  Check(model.RefreshAfterUncommittedPromptChange(
            {8, uncertain, {}}, std::string("a_b")) &&
            model.revision() == 8 && model.fullscreen() == true &&
            model.gamepad_prompt_labels() == "a_b",
        "durability uncertainty keeps its advanced revision and reconciled values without publishing prompt text");
  const auto retry = model.CycleGamepadPromptLabels();
  Check(retry.ok() &&
            retry.values().at("controls.gamepad_prompt_labels") == "b_a" &&
            retry.values().at("display.mode") == "true" &&
            model.revision() == 8,
        "a later retry starts from the retained verified prompt at the advanced revision");

  const Values last_explicit{
      {"controls.gamepad_prompt_labels", "south_east"}};
  Check(model.Refresh({9, last_explicit, {}}) &&
            model.RefreshAfterUncommittedPromptChange(
                {10, {}, {}}, std::string("south_east")) &&
            model.revision() == 10 &&
            model.gamepad_prompt_labels() == "south_east",
        "a failed clear-to-Automatic retains the last verified explicit prompt");
  Check(model.Refresh({11, {}, {}}) &&
            !model.gamepad_prompt_labels(),
        "a committed clear publishes Automatic as absence");

  Check(!model.RefreshAfterUncommittedPromptChange(
            {12, {}, {}}, std::string("controller-family")) &&
            model.valid() && model.revision() == 11 &&
            !model.gamepad_prompt_labels(),
        "the failed-outcome helper cannot inject or publish a value that was not the verified baseline");
}

void TestDisplayCurrentRunRequestDistinguishesUnknownAndSparseDefaults() {
  thps::LauncherSettingsModel model;
  Check(model.Refresh(Snapshot({{"display.window_size", "1080p"}})) &&
            !model.display_startup_effective_known() &&
            !model.effective_window_size() && !model.effective_monitor() &&
            !model.effective_fullscreen() &&
            !model.display_restart_required(),
        "absent launch witness presents Display current-run state as unknown");

  Check(model.Refresh(Snapshot(), {}, thps::settings_authority::Values{}, true) &&
            model.display_startup_effective_known() &&
            !model.effective_window_size() && !model.effective_monitor() &&
            !model.effective_fullscreen() &&
            !model.display_restart_required(),
        "known sparse launch witness preserves three GAME DEFAULT requests");

  const thps::settings_authority::Values launched{
      {"display.window_size", "720p"},
      {"display.monitor", "2"},
      {"display.mode", "false"},
  };
  Check(model.Refresh(Snapshot(launched), {}, launched, true) &&
            model.display_startup_effective_known() &&
            model.effective_window_size() == "720p" &&
            model.effective_monitor() == 2 &&
            model.effective_fullscreen() == false &&
            !model.display_restart_required(),
        "canonical explicit Display launch request round-trips by typed field");

  Check(model.Refresh(
            Snapshot({{"display.window_size", "1080p"},
                      {"display.monitor", "2"},
                      {"display.mode", "false"}}), {}, launched, true) &&
            model.display_restart_required(),
        "one requested/current-run Display difference requires restart");
  Check(model.Refresh(Snapshot({{"display.mode", "false"}}), {},
                      thps::settings_authority::Values{}, true) &&
            model.display_restart_required(),
        "explicit requested value differs from a known sparse runtime default");

  Check(model.Refresh(Snapshot(), {},
                      thps::settings_authority::Values{
                          {"display.monitor", "-1"}}, true) &&
            !model.display_startup_effective_known() &&
            !model.display_restart_required(),
        "noncanonical Display witness is withdrawn instead of inferred");

  Check(model.Refresh(
            Snapshot({{"graphics.performance_preset", "false"}}), {},
            thps::settings_authority::Values{
                {"graphics.performance_preset", "true"}}) &&
            !model.display_startup_effective_known() &&
            model.effective_performance_enabled() == true &&
            model.performance_restart_required(),
        "Performance witness cannot imply a known sparse Display witness");
  Check(model.Refresh(
            Snapshot({{"graphics.performance_preset", "false"}}), {},
            thps::settings_authority::Values{
                {"display.monitor", "-1"},
                {"graphics.performance_preset", "true"}}, true) &&
            !model.display_startup_effective_known() &&
            model.effective_performance_enabled() == true &&
            model.performance_restart_required(),
        "malformed Display witness does not erase independent Performance truth");
}
// --- v1 Settings: Choices / Step / Select / Reset / ResetAll ------------------
void TestV1StepResetAndChoices() {
  const std::vector<thps::DisplayOption> displays = {
      {-1, "Game default"}, {0, "DP-1"}, {1, "HDMI-A-1"}};
  thps::LauncherSettingsModel model;
  Check(model.Refresh(Snapshot()), "empty snapshot refreshes");

  // Choices: absent first, then the schema's order.
  const auto sizes = model.Choices("display.window_size", displays);
  Check(sizes.size() == 6 && !sizes[0] && *sizes[1] == "720p" &&
            *sizes[5] == "1280x800",
        "window-size choices are unset then the five schema values");
  const auto monitors = model.Choices("display.monitor", displays);
  Check(monitors.size() == 3 && !monitors[0] && *monitors[2] == "1",
        "monitor choices skip the Game default entry and use zero-based indices");
  Check(model.Choices("display.mode", displays).size() == 3 &&
            model.Choices("display.output_fit", displays).size() == 2 &&
            model.Choices("graphics.performance_preset", displays).size() == 2 &&
            model.Choices("controls.gamepad_prompt_labels", displays).size() == 5,
        "choice counts per row");
  Check(model.Choices("display.unsupported", displays).empty(),
        "unknown rows have no choices");

  // Step forward and backward, wrapping both ways.
  auto edit = model.Step("display.window_size", -1, displays);
  Check(edit.ok() && edit.values().at("display.window_size") == "1280x800",
        "stepping back from unset wraps to the last value");
  Check(model.Refresh(Snapshot(edit.values())), "refresh after step back");
  edit = model.Step("display.window_size", 1, displays);
  Check(edit.ok() && !edit.values().contains("display.window_size"),
        "stepping forward from the last value wraps to unset");
  edit = model.Step("display.window_size", -1, displays);
  Check(edit.ok() && edit.values().at("display.window_size") == "4k",
        "stepping back from the last value reaches the previous one");

  // Select by index, and out-of-range failure.
  Check(model.Select("display.window_size", 2, displays).values().at(
            "display.window_size") == "1080p",
        "select by index");
  Check(!model.Select("display.window_size", 6, displays).ok(),
        "select past the end is refused");
  Check(!model.Step("display.unsupported", 1, displays).ok(),
        "stepping an unknown row is refused");

  // Two-state rows keep default-erase semantics.
  model.Refresh(Snapshot());
  edit = model.Step("graphics.performance_preset", 1, displays);
  Check(edit.ok() && edit.values().at("graphics.performance_preset") == "false",
        "performance boost steps from default On to explicit false");
  model.Refresh(Snapshot(edit.values()));
  Check(model.CurrentChoice("graphics.performance_preset", displays) == 1 &&
            model.IsChanged("graphics.performance_preset"),
        "performance Off is the changed choice");
  edit = model.Step("graphics.performance_preset", -1, displays);
  Check(edit.ok() && !edit.values().contains("graphics.performance_preset"),
        "returning to On erases the key (default-erase invariant)");
  model.Refresh(Snapshot({{"graphics.performance_preset", "true"}}));
  Check(model.CurrentChoice("graphics.performance_preset", displays) == 0 &&
            !model.IsChanged("graphics.performance_preset"),
        "an explicit true is the default, not a change");
  model.Refresh(Snapshot());
  edit = model.Step("display.output_fit", -1, displays);
  Check(edit.ok() && edit.values().at("display.output_fit") == "stretch",
        "output fit toggles in either direction");

  // A monitor that vanished reads as the default and steps from there.
  model.Refresh(Snapshot({{"display.monitor", "5"}}));
  Check(model.CurrentChoice("display.monitor", displays) == 0,
        "an unknown monitor index reads as the default choice");
  edit = model.Step("display.monitor", 1, displays);
  Check(edit.ok() && edit.values().at("display.monitor") == "0",
        "stepping from a vanished monitor reaches the first display");
  edit = model.Step("display.monitor", -1, displays);
  Check(edit.ok() && edit.values().at("display.monitor") == "1",
        "stepping back wraps to the last display");

  // Reset and ResetAll.
  model.Refresh(Snapshot({{"display.window_size", "4k"},
                          {"display.mode", "true"},
                          {"controls.gamepad_prompt_labels", "a_b"}}));
  edit = model.Reset("display.window_size");
  Check(edit.ok() && !edit.values().contains("display.window_size") &&
            edit.values().at("display.mode") == "true",
        "reset removes only the named row");
  Check(!model.Reset("display.unsupported").ok(), "reset of an unknown row fails");
  edit = model.ResetAll();
  Check(edit.ok() && edit.values().empty(), "reset-all clears every launcher row");
  Check(model.IsChanged("display.mode") && !model.IsChanged("display.monitor"),
        "changed marker follows the stored key");

  // Round trip through every choice of every row returns to the start.
  for (const char* id : {"display.window_size", "display.monitor", "display.mode",
                         "display.output_fit", "graphics.performance_preset",
                         "graphics.frame_pacing", "graphics.movie_gap_hold",
                         "controls.gamepad_prompt_labels"}) {
    model.Refresh(Snapshot());
    const auto count = model.Choices(id, displays).size();
    thps::settings_authority::Values values;
    for (std::size_t i = 0; i < count; ++i) {
      auto next = model.Step(id, 1, displays);
      Check(next.ok(), "step succeeds");
      values = next.values();
      model.Refresh(Snapshot(values));
    }
    Check(!model.IsChanged(id), "a full lap of steps returns to the default");
  }

  // The Deck seed still reads as changed from the default.
  model.Refresh(Snapshot());
  edit = model.SeedDeckDefaults();
  model.Refresh(Snapshot(edit.values()));
  Check(model.IsChanged("display.window_size") && model.IsChanged("display.mode") &&
            model.CurrentChoice("display.window_size", displays) == 1,
        "the Deck seed is 720p fullscreen");
}
}  // namespace

int main() {
  TestRefreshAndCycles();
  TestMonitorSeedAndFailure();
  TestRequestedEffectiveComparisonResolvesSparseDefaults();
  TestPromptPublicationFollowsCommitOutcome();
  TestDisplayCurrentRunRequestDistinguishesUnknownAndSparseDefaults();
  TestV1StepResetAndChoices();
  return failures ? 1 : 0;
}
