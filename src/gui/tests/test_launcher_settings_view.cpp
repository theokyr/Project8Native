// The v1 Settings view: rows DOM, resolved "Game default (...)" words,
// group suppression, the native-stage hiding of inert rows, and the presentation
// table's coverage of every visible row. Pure; uses the real English catalog.

#include "../src/launcher_settings_view.h"

#include <iostream>
#include <set>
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

thps::LauncherSettingsRows Composed(bool multiple_displays = true) {
  return thps::ComposeLauncherSettingsRows(
      thps::setting_schema::CurrentLauncherSettings(),
      {.diagnostic_build = false, .sdl_display_count_positive = multiple_displays});
}

}  // namespace

int main() {
  const thps::LocalizationCatalog catalog(thps::LauncherEnglishCatalog());

  // --- presentation table ---------------------------------------------------
  const auto table = thps::LauncherPresentation();
  Check(table.size() == 13, "thirteen presentation rows are embedded");
  const auto composed = Composed();
  Check(composed.ok(), "schema composes");
  for (const auto& row : composed.rows) {
    const auto* p = thps::FindSettingPresentation(row.stable_id);
    Check(p != nullptr, "every visible row has a presentation: " + row.stable_id);
    if (!p) continue;
    for (const std::string* key :
         {&p->label_key, &p->help_key, &p->detail_key, &p->effect_key}) {
      Check(!catalog.Translate(*key).starts_with('#') &&
                !catalog.Translate(*key).empty(),
            "catalog key exists: " + *key);
    }
    if (!p->dependency_key.empty())
      Check(!catalog.Translate(p->dependency_key).starts_with('#'),
            "dependency key exists: " + p->dependency_key);
  }
  Check(thps::FindSettingPresentation("internal.compatibility_sync") == nullptr,
        "the diagnostic row has no presentation");
  Check(!thps::ParseLauncherPresentation("nope\n").ok(), "bad header is refused");
  {
    const std::string header =
        "stable_id\tlabel_key\thelp_key\tdetail_key\teffect_key\t"
        "dependency_key\tkind\tnative_stage\n";
    Check(thps::ParseLauncherPresentation(header + "a\tl\th\td\te\t\ttoggle\tinert\n").ok(),
          "a well-formed row parses");
    Check(!thps::ParseLauncherPresentation(header + "a\tl\th\td\te\t\tspin\tused\n").ok(),
          "an unknown kind is refused");
    Check(!thps::ParseLauncherPresentation(
               header + "a\tl\th\td\te\t\ttoggle\tused\na\tl\th\td\te\t\ttoggle\tused\n").ok(),
          "a duplicate stable_id is refused");
    Check(!thps::ParseLauncherPresentation(header + "a\tl\th\td\te\ttoggle\tused\n").ok(),
          "a short row is refused");
  }

  // --- rows DOM, every row visible ------------------------------------------
  const auto model = Model({});
  thps::SettingsView view =
      thps::BuildSettingsView(composed, model, kDisplays, catalog, false);
  Check(view.ok(), "view builds: " + view.error);
  Check(view.RowCount() == 10 && view.groups.size() == 5 &&
            view.hidden_labels.empty(),
        "non-native: ten rows in five groups (Frame pacing is native-only), nothing hidden");
  Check(view.Find("graphics.frame_pacing") == nullptr,
        "the emulated stage never shows Frame pacing");
  Check(view.Find("graphics.movie_gap_hold") == nullptr,
        "the emulated stage never shows Smooth video transitions");
  std::set<std::string> ids;
  for (const auto& group : view.groups) {
    Check(view.rml.find("id=\"" + group.element_id + "\"") != std::string::npos,
          "group heading element is in the RML");
    for (const auto& row : group.rows) {
      for (const std::string* id : {&row.action_id, &row.label_id, &row.value_id,
                                    &row.dot_id, &row.state_id}) {
        Check(ids.insert(*id).second, "unique element id: " + *id);
        Check(view.rml.find("id=\"" + *id + "\"") != std::string::npos,
              "row element is in the RML: " + *id);
      }
      Check(view.FindByElement(row.action_id) == &row &&
                view.FindByElement(row.value_id) == &row,
            "an element id resolves back to its row");
    }
  }
  Check(view.rml.find("data-role=\"row-toggle\"") != std::string::npos &&
            view.rml.find("data-role=\"row-cycle\"") != std::string::npos,
        "toggle rows and picker rows carry their prompt roles");
  Check(view.rml.find("internal.compatibility_sync") == std::string::npos,
        "the diagnostic row is absent");

  // --- resolved Game default words ------------------------------------------
  const auto* size = view.Find("display.window_size");
  ExpectEq(size->value, "Game default (your display's size)", "unset size chip");
  ExpectEq(view.Find("display.mode")->value, "Game default (Fullscreen)",
           "unset mode with no size resolves to Fullscreen");
  ExpectEq(view.Find("display.monitor")->value, "Game default (main display)",
           "unset monitor chip");
  ExpectEq(view.Find("graphics.performance_preset")->value, "On",
           "performance default reads as On");
  ExpectEq(view.Find("display.output_fit")->value, "Preserve aspect",
           "output fit default");
  ExpectEq(view.Find("controls.gamepad_prompt_labels")->value, "Automatic",
           "prompt labels default");
  Check(!view.Find("display.window_size")->changed, "defaults carry no changed dot");
  Check(view.Find("display.window_size")->effect == "Next time you press Play" &&
            view.Find("controls.gamepad_prompt_labels")->effect == "Right away",
        "effect words follow the lifecycle");
  Check(!view.Find("display.window_size")->dependency.empty() &&
            view.Find("display.mode")->dependency.empty(),
        "only the size row carries the windowed dependency note");

  {
    const auto sized = Model({{"display.window_size", "4k"}});
    const auto v = thps::BuildSettingsView(composed, sized, kDisplays, catalog, false);
    ExpectEq(v.Find("display.window_size")->value, "4K", "explicit size chip");
    ExpectEq(v.Find("display.mode")->value, "Game default (Windowed)",
             "a chosen size with no mode launches windowed (RenderArgv rule)");
    Check(v.Find("display.window_size")->changed, "explicit size is changed");
  }
  {
    const auto picked = Model({{"display.monitor", "1"},
                               {"graphics.performance_preset", "false"},
                               {"display.output_fit", "stretch"}});
    const auto v = thps::BuildSettingsView(composed, picked, kDisplays, catalog, false);
    ExpectEq(v.Find("display.monitor")->value, "HDMI-A-1 (1920x1080 @ 60 Hz)",
             "monitor chip names the display");
    ExpectEq(v.Find("graphics.performance_preset")->value, "Off", "performance off");
    ExpectEq(v.Find("display.output_fit")->value, "Stretch", "stretch");
    Check(v.Find("display.monitor")->choice_labels.size() == 3 &&
              v.Find("display.monitor")->current == 2,
          "the picker knows the current position");
  }

  // --- launcher presentation rows ---------------------------------
  {
    ExpectEq(view.Find("launcher.ui_scale")->value, "100%", "text size defaults to 100%");
    ExpectEq(view.Find("launcher.high_contrast")->value, "Off", "high contrast defaults to Off");
    ExpectEq(view.Find("launcher.reduce_motion")->value, "Off", "reduce motion defaults to Off");
    ExpectEq(view.Find("launcher.quick_start")->value, "Off", "quick start defaults to Off");
    Check(view.Find("launcher.quick_start")->toggle &&
              Model({{"launcher.quick_start", "true"}}).quick_start() && !Model({}).quick_start() &&
              view.Find("launcher.quick_start")->effect == "Right away",
          "quick start is a toggle row, off unless set, applied right away");
    Check(!view.Find("launcher.ui_scale")->toggle && view.Find("launcher.high_contrast")->toggle &&
              view.Find("launcher.reduce_motion")->toggle,
          "text size is a picker row; contrast and motion are toggles");
    Check(view.Find("launcher.ui_scale")->choice_labels.size() == 3 &&
              view.Find("launcher.ui_scale")->effect == "Right away",
          "text size offers 100/130/150 and applies right away");
    const auto big = Model({{"launcher.ui_scale", "150"}, {"launcher.high_contrast", "true"},
                            {"launcher.reduce_motion", "true"}});
    const auto v = thps::BuildSettingsView(composed, big, kDisplays, catalog, false);
    ExpectEq(v.Find("launcher.ui_scale")->value, "150%", "explicit text size");
    ExpectEq(v.Find("launcher.high_contrast")->value, "On", "explicit contrast");
    Check(v.Find("launcher.ui_scale")->changed && v.Find("launcher.reduce_motion")->changed &&
              v.Find("launcher.high_contrast")->current == 1,
          "non-default presentation values are changed");
    Check(big.ui_scale_percent() == 150 && big.high_contrast() && big.reduce_motion() &&
              Model({}).ui_scale_percent() == 100 && !Model({}).high_contrast() &&
              !Model({}).reduce_motion(),
          "the model reads the three values with 100 / off defaults");
    Check(Model({{"launcher.ui_scale", "100"}}).CurrentChoice("launcher.ui_scale", kDisplays) == 0 &&
              !Model({{"launcher.ui_scale", "100"}}).IsChanged("launcher.ui_scale"),
          "an explicit 100 folds onto the default");
  }

  // --- group suppression: no monitor row, no empty group ---------------------
  {
    const auto one = Composed(false);
    const auto v = thps::BuildSettingsView(one, model, {{-1, "Game default"}},
                                           catalog, false);
    Check(v.RowCount() == 9 && v.Find("display.monitor") == nullptr,
          "no monitor row when only one display exists");
  }

  // --- native stage: inert rows hidden, empty group suppressed ----------------
  {
    const auto v = thps::BuildSettingsView(composed, model, kDisplays, catalog, true);
    Check(v.ok() && v.Find("graphics.performance_preset") == nullptr &&
              v.Find("display.output_fit") == nullptr,
          "native stage hides performance boost and picture shape");
    Check(v.Find("display.window_size") != nullptr &&
              v.Find("controls.gamepad_prompt_labels") != nullptr,
          "native stage keeps the rows the native stage uses");
    bool performance_group = false;
    for (const auto& group : v.groups) performance_group |= group.page == "performance";
    Check(performance_group, "the Performance group stays: Frame pacing lives in it");
    const auto* pacing = v.Find("graphics.frame_pacing");
    Check(pacing != nullptr && pacing->toggle, "native stage shows Frame pacing as a toggle row");
    if (pacing) {
      ExpectEq(pacing->value, "Smooth (MAILBOX)", "frame pacing defaults to Smooth");
      Check(pacing->choice_labels.size() == 2 && pacing->choice_labels[1] == "Classic vsync (FIFO)" &&
                !pacing->changed && pacing->current == 0,
            "frame pacing offers Smooth (default) and Classic");
      Check(pacing->help.find("MAILBOX") != std::string::npos &&
                pacing->help.find("FIFO") != std::string::npos,
            "frame pacing help explains both modes");
    }
    const auto classic = thps::BuildSettingsView(
        composed, Model({{"graphics.frame_pacing", "classic"}}), kDisplays, catalog, true);
    ExpectEq(classic.Find("graphics.frame_pacing")->value, "Classic vsync (FIFO)", "classic chip");
    Check(classic.Find("graphics.frame_pacing")->changed && classic.Find("graphics.frame_pacing")->current == 1,
          "classic is a changed value");
    const auto* gap = v.Find("graphics.movie_gap_hold");
    Check(gap != nullptr && gap->toggle,
          "native stage shows Smooth video transitions as a toggle row");
    if (gap) {
      ExpectEq(gap->label, "Smooth video transitions", "gap hold label");
      ExpectEq(gap->value, "On", "the gap hold defaults to On");
      Check(gap->choice_labels.size() == 2 && gap->choice_labels[0] == "On" &&
                gap->choice_labels[1] == "Off" && !gap->changed && gap->current == 0,
            "the gap hold offers On (default) and Off");
      Check(gap->help.find("Off matches the original game") != std::string::npos,
            "the help names Off as the original behaviour");
    }
    const auto original = thps::BuildSettingsView(
        composed, Model({{"graphics.movie_gap_hold", "false"}}), kDisplays, catalog, true);
    ExpectEq(original.Find("graphics.movie_gap_hold")->value, "Off", "off chip");
    Check(original.Find("graphics.movie_gap_hold")->changed &&
              original.Find("graphics.movie_gap_hold")->current == 1,
          "Off is a changed value");
    const auto explicit_on = thps::BuildSettingsView(
        composed, Model({{"graphics.movie_gap_hold", "true"}}), kDisplays, catalog, true);
    Check(!explicit_on.Find("graphics.movie_gap_hold")->changed &&
              explicit_on.Find("graphics.movie_gap_hold")->current == 0,
          "an explicit true folds onto the default");
    Check(v.hidden_labels.size() == 2, "both hidden rows are named");
    const std::string note = thps::MoreOptionsDetail(v, catalog);
    Check(note.find("Picture shape") != std::string::npos &&
              note.find("Performance boost") != std::string::npos &&
              note.find("native renderer") != std::string::npos,
          "the More options detail names the hidden rows and why");
    const std::string plain = thps::MoreOptionsDetail(view, catalog);
    Check(plain.find("native renderer") == std::string::npos,
          "no native note when nothing is hidden");
  }

  // --- a row with no presentation is a build error ---------------------------
  {
    auto broken = composed;
    broken.rows[0].stable_id = "display.unpresented";
    const auto v = thps::BuildSettingsView(broken, model, kDisplays, catalog, false);
    Check(!v.ok(), "a visible row without presentation is refused");
  }

  // --- synthetic rows for the layout gate -------------------------------------
  for (const int n : {6, 10, 30}) {
    thps::SettingsView padded =
        thps::BuildSettingsView(composed, model, kDisplays, catalog, false);
    const std::size_t before = padded.RowCount();
    thps::AppendSyntheticSettingsRows(padded, n, catalog);
    Check(padded.RowCount() == before + static_cast<std::size_t>(n),
          "synthetic rows are added: " + std::to_string(n));
    std::set<std::string> unique;
    for (const auto& group : padded.groups)
      for (const auto& row : group.rows)
        Check(unique.insert(row.action_id).second, "synthetic ids stay unique");
  }

  // --- the native-only marker ----------------------------------------------------
  // The embedded table marks Frame pacing `only`; the parser accepts the word.
  {
    const std::string header =
        "stable_id\tlabel_key\thelp_key\tdetail_key\teffect_key\t"
        "dependency_key\tkind\tnative_stage\n";
    const auto parsed = thps::ParseLauncherPresentation(
        header +
        "graphics.frame_pacing\tlauncher.settings.graphics.frame_pacing.label\t"
        "launcher.settings.graphics.frame_pacing.help\t"
        "launcher.settings.graphics.frame_pacing.detail\t"
        "launcher.settings.effect.restart\t\ttoggle\tonly\n");
    Check(parsed.ok() && parsed.rows.size() == 1 &&
              parsed.rows[0].interaction == thps::SettingInteraction::Toggle &&
              parsed.rows[0].native_stage == thps::NativeStageUse::Only,
          "an enum row such as Frame pacing fits the presentation table as-is");
    const auto* embedded = thps::FindSettingPresentation("graphics.frame_pacing");
    Check(embedded && embedded->native_stage == thps::NativeStageUse::Only,
          "the embedded Frame pacing row is native-only");
  }

  return g_failures ? 1 : 0;
}
