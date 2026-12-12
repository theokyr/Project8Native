#include "../src/launcher_localization.h"
#include "../src/launcher_prompts.h"
#include "../src/launcher_settings_rows.h"
#include "../src/setting_schema.h"
#include "../src/support_report_visit.h"

#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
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
  SupportReportVisit report_visit;
  Check(!report_visit.can_open_folder(),
        "support report folder starts unavailable");
  report_visit.CompleteSave(true);
  Check(!report_visit.can_open_folder(),
        "a save result outside a support report visit is ignored");
  report_visit.Enter();
  Check(!report_visit.can_open_folder(),
        "entering support report starts with no saved report");
  report_visit.CompleteSave(true);
  Check(report_visit.can_open_folder(),
        "a successful save enables the folder action");
  report_visit.CompleteOpen(true);
  Check(report_visit.can_open_folder(),
        "a successful folder open retains the action");
  report_visit.Enter();
  Check(!report_visit.can_open_folder(),
        "entering support report clears an earlier visit");
  report_visit.CompleteSave(true);
  report_visit.Exit();
  Check(!report_visit.can_open_folder(),
        "leaving support report clears the current visit");
  report_visit.CompleteSave(true);
  Check(!report_visit.can_open_folder(),
        "a late save result cannot revive a completed visit");
  report_visit.Enter();
  report_visit.CompleteSave(true);
  report_visit.CompleteSave(false);
  Check(!report_visit.can_open_folder(),
        "a failed save clears an earlier success");
  report_visit.CompleteSave(true);
  report_visit.CompleteOpen(false);
  Check(!report_visit.can_open_folder(),
        "a failed folder open clears the action");

  LocalizationCatalog catalog(LauncherEnglishCatalog());
  const auto census = catalog.Census("en");
  Check(census.keys.size() == 474,
        "launcher catalog exact key census changes only with an audited copy change");

  for (std::uint8_t i = 0; i <= static_cast<std::uint8_t>(PromptLabel::Sections); ++i)
    Check(!catalog.Translate(PromptLabelCatalogKey(static_cast<PromptLabel>(i)))
               .starts_with("#"),
          "every prompt label has an English catalog entry");
  for (const NavSection section : {NavSection::Play, NavSection::Settings,
                                   NavSection::Profiles, NavSection::Help})
    Check(!catalog.Translate(TabCatalogKey(section)).starts_with("#"),
          "every section tab has an English catalog entry");

  const LauncherSettingsRows settings_rows = ComposeLauncherSettingsRows(
      setting_schema::CurrentLauncherSettings());
  Check(settings_rows.ok(), "current schema composes launcher settings rows");
  for (const LauncherSettingGroup& group : settings_rows.groups) {
    Check(!catalog.Translate(group.catalog_key).starts_with("#"),
          "every generated settings group has a catalog entry");
  }
  auto renamed_definition = setting_schema::CurrentLauncherSettings().front();
  renamed_definition.page = "renamed_page";
  const LauncherSettingsRows renamed =
      ComposeLauncherSettingsRows(std::span(&renamed_definition, 1));
  Check(renamed.ok() && renamed.groups.size() == 1 &&
            catalog.Translate(renamed.groups.front().catalog_key).starts_with("#"),
        "a renamed or new page cannot silently render a blank group heading");
  for (const auto& definition : setting_schema::CurrentLauncherSettings()) {
    Check(!catalog.Translate(definition.label_key).starts_with("#") &&
              !catalog.Translate(definition.help_key).starts_with("#"),
          "every schema setting names valid catalog keys");
    if (definition.capability_predicate == "diagnostic_build") {
      Check(settings_rows.rml.find(std::string(definition.stable_id)) ==
                std::string::npos,
            "hidden diagnostic setting has no production row");
      continue;
    }
  }
  Check(catalog.Translate("launcher.play.notice.action") ==
            "Review support report",
        "last-run recovery has exact English action copy");
  Check(catalog.Translate("launcher.action.restore_previous_settings") ==
            "Restore previous settings",
        "settings recovery has exact previous-settings action copy");
  Check(catalog.Translate("launcher.support.note.saved").find(
            "support/report.json") != std::string::npos &&
            !catalog.Translate("launcher.support.note.failed").starts_with("#") &&
            catalog.Translate("launcher.action.support_open_folder") ==
                "Open report folder" &&
            catalog.Translate("launcher.support.note.open_failed").find(
                "Nothing was uploaded") != std::string::npos &&
            catalog.Translate("launcher.support.note.open_failed").find('/') ==
                std::string::npos,
        "support report copy makes scope and local-only handling explicit");
  Check(LocalizeProgramVersion(catalog, ProgramVersionStatus::Available,
                               "program-456") == "Version program-456" &&
            LocalizeProgramVersion(catalog, ProgramVersionStatus::Available,
                                   "legacy-build-123") ==
                "Version legacy-build-123",
        "current and legacy-shaped opaque program identities use exact English copy");
  Check(LocalizeProgramVersion(catalog, ProgramVersionStatus::Available,
                               "program-456", "1.0.0-dev") ==
            "Version 1.0.0-dev (build program-456)" &&
            LocalizeProgramVersion(catalog, ProgramVersionStatus::Available,
                                   "program-456", {}) == "Version program-456" &&
            LocalizeProgramVersion(catalog, ProgramVersionStatus::Missing,
                                   "program-456", "1.0.0-dev") ==
                "Version unavailable",
        "about text shows product version with the build id when known");
  for (const ProgramVersionStatus unavailable : {
           ProgramVersionStatus::Missing, ProgramVersionStatus::Unreadable,
           ProgramVersionStatus::Invalid}) {
    const std::string text =
        LocalizeProgramVersion(catalog, unavailable, "must-not-leak");
    Check(text == "Version unavailable" &&
              text.find("must-not-leak") == std::string::npos,
          "unavailable program identities collapse without raw status or value leakage");
  }
  Check(LocalizeProgramVersion(catalog, ProgramVersionStatus::Available, {}) ==
            "Version unavailable",
        "an empty nominally available identity fails closed");
  Check(catalog.Translate("launcher.input_prompt.keyboard") ==
            "Enter: Select · Esc: Back" &&
            catalog.Translate("launcher.input_prompt.mouse") ==
            "Left click: Select · Right click: Back" &&
            catalog.Translate("launcher.input_prompt.neutral") ==
            "Select · Back",
        "non-pad input prompts remain exact and truthful");
  Check(catalog.Translate("launcher.input_prompt.gamepad") ==
            "South button: Select · East button: Back" &&
            catalog.Translate("launcher.input_prompt.gamepad_a_b") ==
                "A: Select · B: Back" &&
            catalog.Translate("launcher.input_prompt.gamepad_b_a") ==
                "B: Select · A: Back" &&
            catalog.Translate("launcher.input_prompt.gamepad_cross_circle") ==
                "Cross: Select · Circle: Back",
        "effective face-button pairs and their generic fallback have exact English copy");
  Check(catalog.Translate("launcher.value.automatic") == "Automatic" &&
            catalog.Translate("launcher.value.prompt_a_b") == "A / B" &&
            catalog.Translate("launcher.value.prompt_b_a") == "B / A" &&
            catalog.Translate("launcher.value.prompt_cross_circle") ==
                "Cross / Circle" &&
            catalog.Translate("launcher.value.prompt_south_east") ==
                "South / East" &&
            catalog.Translate("launcher.settings.group.controls") ==
                "Controls" &&
            catalog.Translate(
                "settings.controls.gamepad_prompt_labels.label") ==
                "Gamepad button labels" &&
            catalog.Translate(
                "settings.controls.gamepad_prompt_labels.help").find(
                "without changing controls") != std::string::npos,
        "manual prompt-label row has exact English labels without family claims");

  catalog.SetLocale("not-delivered");
  Check(catalog.Translate("launcher.play.blocked.title") ==
            "The game is already running.",
        "an unavailable locale falls back to embedded English");
  Check(!IsDeveloperLauncherLocale("fr") && !IsDeveloperLauncherLocale("de"),
        "unproven retail locales are not exposed");
  Check(IsDeveloperLauncherLocale("en") && IsDeveloperLauncherLocale("qps-ploc") &&
            IsDeveloperLauncherLocale("qps-plocm"),
        "only English and the two developer pseudo-locales are selectable");

  catalog.SetLocale("qps-ploc");
  Check(!catalog.Translate("launcher.play.notice.action").starts_with("#") &&
            catalog.Translate("launcher.play.notice.action") !=
                "Review support report" &&
            catalog.Translate("launcher.action.support_open_folder") !=
                "Open report folder" &&
            catalog.Translate("launcher.input_prompt.gamepad_a_b") !=
                "A: Select · B: Back" &&
            catalog.Translate("launcher.input_prompt.gamepad_b_a") !=
                "B: Select · A: Back" &&
            catalog.Translate("launcher.input_prompt.gamepad_cross_circle") !=
                "Cross: Select · Circle: Back" &&
            catalog.Translate("launcher.input_prompt.mouse") !=
                "Left click: Select · Right click: Back" &&
            catalog.Translate("launcher.value.automatic") != "Automatic" &&
            catalog.Translate("launcher.value.prompt_south_east") !=
                "South / East" &&
            catalog.Translate(
                "settings.controls.gamepad_prompt_labels.label") !=
                "Gamepad button labels",
        "expanded pseudo-locale reaches recovery actions, pad prompts, and prompt-label settings copy");
  Check(ComposeLauncherSettingsRows(setting_schema::CurrentLauncherSettings()).rml ==
            settings_rows.rml,
        "pseudo-locale refresh does not rebuild or alter the settings tree");
  Check(LocalizeProgramVersion(catalog, ProgramVersionStatus::Available,
                               "program-456").find("program-456") !=
            std::string::npos,
        "expanded pseudo-locale preserves the opaque program identity");
  Check(catalog.Translate("launcher.setup.fail.io.title").starts_with("⟦"),
        "developer expansion locale reaches launcher screen copy");
  Check(catalog.Format("launcher.setup.check.body", {{"filename", "disc.iso"}})
            .find("disc.iso") != std::string::npos,
        "pseudo-localized setup copy preserves its named filename");
  Check(catalog.Format("launcher.setup.copy.detail",
                       {{"done", "2.0 GB"}, {"total", "5.0 GB"}, {"rate", "50 MB"},
                        {"eta", "soon"}})
            .find("2.0 GB") != std::string::npos,
        "pseudo-localized progress preserves named measurements");
  Check(catalog.Format("launcher.profiles.switch_confirm",
                       {{"profile", "Deck α"}}).find("Deck α") != std::string::npos,
        "pseudo-localized profile confirmation preserves the profile name");
  const std::string recovery = catalog.Format(
      "launcher.recovery.corrupt",
      {{"settings", "settings.toml"},
       {"recovery", "/profiles/deck/config/settings.toml.invalid-7"}});
  Check(recovery.starts_with("⟦") &&
            recovery.find("settings.toml.invalid-7") != std::string::npos &&
            recovery.find("{recovery}") == std::string::npos,
        "pseudo-localized recovery copy preserves named settings paths");
  Check(catalog.Format(
            "launcher.recovery.failed",
            {{"settings", "/read-only/config/settings.toml"},
             {"diagnostic", "permission denied"}})
                .find("permission denied") != std::string::npos,
        "pseudo-localized failed recovery preserves named diagnostics");
  catalog.SetLocale("qps-plocm");
  Check(catalog.Translate("launcher.play.notice.action").find(
            "\342\200\256") != std::string::npos,
        "mirrored pseudo-locale reaches the last-run recovery action");
  Check(catalog.Translate("launcher.input_prompt.gamepad_a_b").find(
            "\342\200\256") != std::string::npos &&
            catalog.Translate("launcher.input_prompt.gamepad_b_a").find(
                "\342\200\256") != std::string::npos &&
            catalog.Translate(
                "launcher.input_prompt.gamepad_cross_circle").find(
                "\342\200\256") != std::string::npos &&
            catalog.Translate("launcher.input_prompt.mouse").find(
                "\342\200\256") != std::string::npos,
        "mirrored pseudo-locale reaches pad and pointer prompts");
  Check(LocalizeProgramVersion(catalog, ProgramVersionStatus::Available,
                               "legacy-build-123").find(
            "legacy-build-123") != std::string::npos,
        "mirrored pseudo-locale preserves the opaque legacy identity");
  Check(catalog.Translate("launcher.play.chip.ready").find("\342\200\256") !=
            std::string::npos,
        "developer mirrored locale reaches launcher status copy");

  LocalizationCatalog missing({});
  Check(missing.Translate("launcher.setup.title.welcome") ==
            "#launcher.setup.title.welcome",
        "missing launcher keys remain visibly diagnosable");

  catalog.SetLocale("en");
  Check(catalog.Format("launcher.setup.fail.no_space.body",
      {{"needed", "5.2 GB"}, {"free", "4.0 GB"}}).find("5.2 GB") !=
          std::string::npos,
        "measured no-space detail uses safe named catalog formatting");
  return 0;
}
