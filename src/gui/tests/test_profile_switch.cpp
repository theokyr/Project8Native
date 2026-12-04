#include "../src/profile_switch.h"

#include <cstdio>

namespace {
int failures = 0;
void Check(bool value, const char* message) {
  if (!value) { std::fprintf(stderr, "FAIL: %s\n", message); ++failures; }
}
}  // namespace

int main() {
  thps::ProfileSwitchIntent intent;
  Check(intent.BeginSelect("Other", "Deck") && intent.pending() &&
            !intent.creating() && intent.selected_name() == "Other",
        "selection opens one explicit confirmation");
  Check(!intent.BeginSelect("Third", "Deck") && !intent.BeginCreate(),
        "selection and creation are single-flight while confirmation is open");
  Check(intent.Confirm() && intent.busy() && !intent.Confirm(),
        "confirmation is consumable exactly once");
  intent.Cancel();
  Check(!intent.pending() && !intent.busy() && intent.BeginCreate() &&
            intent.creating(),
        "cancel clears the flight and create has its own confirmation intent");
  intent.Cancel();
  Check(!intent.BeginSelect("Deck", "Deck") &&
            !intent.BeginSelect("../escape", "Deck"),
        "same and unsafe selection never open confirmation");

  using Args = std::vector<std::string_view>;
  auto parsed = thps::ParseProfileCli(
      Args{"--game-root=/media/Game Data", "--profiles-root=/data/Profiles α",
           "--profile=Deck", "--", "--profile=child", "two words"}, "/opt/p8");
  thps::ProfileSwitchAuthority authority{"/opt/p8/thps_p8_gui", parsed, "qps-ploc"};
  Check(thps::CanSwitchProfiles(authority),
        "parsed explicit-root authority enables profile switching");
  auto trailing_root = authority;
  trailing_root.original.paths.program_root = "/opt/p8/";
  Check(thps::CanSwitchProfiles(trailing_root),
        "a trailing program-root separator preserves profile authority");
  const auto switched = thps::BuildProfileSwitchArgv(authority, "Deck", "Profile 2");
  const std::vector<std::string> expected = {
      "/opt/p8/thps_p8_gui", "--gui", "--game-root=/media/Game Data",
      "--profiles-root=/data/Profiles α", "--profile=Profile 2",
      "--ui-locale=qps-ploc", "--", "--profile=child", "two words"};
  Check(switched.ok() && switched.argv == expected,
        "switch argv preserves exact absolute authority, locale, and child boundary/order");
  Check(!thps::BuildProfileSwitchArgv(authority, "Deck", "Deck").ok(),
        "same-profile switch is rejected");
  Check(!thps::BuildProfileSwitchArgv(authority, "Deck", "../escape").ok(),
        "unsafe selection is rejected");
  auto displaced = authority;
  displaced.gui_executable = "/other/thps_p8_gui";
  Check(!thps::CanSwitchProfiles(displaced) &&
            !thps::BuildProfileSwitchArgv(displaced, "Deck", "Other").ok(),
        "replacement executable cannot escape the authoritative program root");
  authority.original.migration_only = true;
  Check(!thps::BuildProfileSwitchArgv(authority, "Deck", "Other").ok(),
        "migration-only authority cannot switch");
  authority.original.migration_only = false;
  authority.original.adopt_user_data_root = "/legacy";
  Check(!thps::BuildProfileSwitchArgv(authority, "Deck", "Other").ok(),
        "adoption authority cannot switch");

  auto default_game = thps::ParseProfileCli(
      Args{"--profiles-root=/profiles", "--profile=default"}, "/opt/p8");
  const auto default_switched = thps::BuildProfileSwitchArgv(
      {"/opt/p8/thps_p8_gui", default_game, "en"}, "default", "Other");
  Check(default_switched.ok() && default_switched.argv[2] == "--game-root=/opt/p8/game",
        "implicit game root becomes an exact absolute root in replacement argv");
  auto prepared_authority = thps::ProfileSwitchAuthority{
      "/opt/p8/thps_p8_gui", default_game, "en"};
  prepared_authority.original.prepared_shaders = {"/private/shaders", std::string(64, 'a')};
  Check(!thps::CanSwitchProfiles(prepared_authority) &&
            !thps::BuildProfileSwitchArgv(prepared_authority, "default", "Other").ok(),
        "prepared selection explicitly disables switches instead of carrying or silently dropping approval");
  prepared_authority.original.prepared_shaders = {};
  prepared_authority.original.shader_preparation = {"/private/recipe.json", std::string(64, 'b'), "/private/new-work"};
  Check(!thps::CanSwitchProfiles(prepared_authority) &&
            !thps::BuildProfileSwitchArgv(prepared_authority, "default", "Other").ok(),
        "programmatic preparation authority independently disables profile switching");
  return failures == 0 ? 0 : 1;
}
