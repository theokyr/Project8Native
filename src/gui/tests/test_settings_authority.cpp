#include "../src/settings_authority.h"
#include "../src/runtime_launch_settings.h"
#include "../src/settings_evidence_ledger.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace {

using thps::Settings;
using thps::SettingsLoadResult;
using thps::SettingsLoadStatus;
using thps::SettingsStoreDocument;
using thps::SettingsWriteDisposition;
using thps::SettingsWriteResult;
using thps::settings_authority::Authority;
using thps::settings_authority::Capabilities;
using thps::settings_authority::Values;

int failures = 0;

void Check(bool condition, const char *message) {
  if (condition)
    return;
  std::fprintf(stderr, "FAIL: %s\n", message);
  ++failures;
}

bool Has(const std::vector<std::string> &argv, const std::string &value) {
  return std::find(argv.begin(), argv.end(), value) != argv.end();
}

struct TempDirectory {
  std::filesystem::path path;
  TempDirectory() {
    static unsigned sequence = 0;
    path = std::filesystem::temp_directory_path() /
           ("thp8-settings-authority-test-" + std::to_string(++sequence));
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
    std::filesystem::create_directories(path);
  }
  ~TempDirectory() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }
};

void Write(const std::filesystem::path &path, const std::string &text) {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output << text;
}

std::string Read(const std::filesystem::path &path) {
  std::ifstream input(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(input), {});
}

thps::LaunchPaths Paths() {
  return {"/opt/thps/thps_p8_launch", "/opt/thps/game",
          {}, "/opt/thps/logs/last_launch.json"};
}

void TestSevenIdDriftGuardAndSchemaValidation() {
  const std::vector<std::string> expected = {
      "display.window_size", "display.monitor", "display.mode",
      "display.output_fit",
      "internal.compatibility_sync", "graphics.performance_preset",
      "graphics.frame_pacing", "display.aspect", "graphics.movie_gap_hold",
      "controls.gamepad_prompt_labels", "launcher.ui_scale", "launcher.high_contrast", "launcher.reduce_motion",
      "launcher.quick_start"};
  std::vector<std::string> actual;
  for (const auto &definition : thps::setting_schema::CurrentLauncherSettings())
    actual.emplace_back(definition.stable_id);
  Check(actual == expected, "authority census is exactly the fourteen launcher IDs");

  Authority normal("unused");
  Check(normal.Validate({{"display.window_size", "1280x800"},
                         {"display.monitor", "0"},
                         {"display.mode", "false"},
                         {"display.output_fit", "stretch"},
                         {"graphics.performance_preset", "true"},
                         {"controls.gamepad_prompt_labels", "cross_circle"}})
            .ok(),
        "schema-derived canonical values validate");
  Check(!normal.Validate({{"display.monitor", "00"}}).ok(),
        "noncanonical monitor spelling is rejected");
  Check(!normal.Validate({{"display.window_size", "1081p"}}).ok(),
        "choice outside schema is rejected");
  Check(!normal.Validate(
             {{"controls.gamepad_prompt_labels", "automatic"}}).ok(),
        "prompt-label Automatic is represented by absence, not a persisted value");
  Check(!normal.Validate({{"future.setting", "true"}}).ok(),
        "unknown stable ID is rejected");
  Check(!normal.Validate({{"controls.rumble", "false"}}).ok(),
        "title-owned product setting is rejected by launcher authority");
  Check(!normal.Validate({{"video.subtitles", "true"}}).ok(),
        "title-owned subtitles is rejected by launcher authority");
  Check(!normal.Validate({{"hud.trick_string", "true"}}).ok(),
        "title-owned trick-string is rejected by launcher authority");
  Check(!normal.Validate({{"internal.compatibility_sync", "true"}}).ok(),
        "compatibility control is absent without diagnostic capability");
  Authority diagnostic("unused", {.diagnostic_build = true});
  Check(diagnostic.Validate({{"internal.compatibility_sync", "false"}}).ok(),
        "diagnostic capability admits internal compatibility control");
}

void TestEveryTraceRequiredIdRejected() {
  Authority authority("unused", {.diagnostic_build = true});
  for (const auto &record :
       thps::settings_evidence::ProductSettingsEvidenceLedger()) {
    if (record.disposition !=
        thps::settings_evidence::Disposition::TraceRequired)
      continue;
    if (!record.candidate_stable_id.empty()) {
      const Values candidate{{std::string(record.candidate_stable_id), "true"}};
      Check(!authority.Validate(candidate).ok(),
            "every TraceRequired candidate stable ID is rejected");
    }
    // Record IDs and family evidence IDs are evidence vocabulary, never a
    // back door into the settings namespace.
    Check(!authority.Validate({{std::string(record.record_id), "true"}}).ok(),
          "every TraceRequired record ID is rejected");
  }
}

void TestEvidenceLedgerMatchesProductSchema() {
  const auto product = thps::setting_schema::ProductSettings();
  const auto records =
      thps::settings_evidence::ProductSettingsEvidenceLedger();
  for (const auto& record : records) {
    if (record.disposition == thps::settings_evidence::Disposition::Proven) {
      const auto matches = std::count_if(
          product.begin(), product.end(), [&](const auto& definition) {
            return definition.stable_id == record.accepted_stable_id;
          });
      Check(matches == 1,
            "every Proven evidence ID exists exactly once in ProductSettings");
    } else if (!record.candidate_stable_id.empty()) {
      const auto found = thps::setting_schema::LookupProductSetting(
          record.candidate_stable_id);
      Check(!found,
            "TraceRequired candidate is absent from ProductSettings");
    }
  }
  for (const auto& definition : product) {
    const auto matches = std::count_if(
        records.begin(), records.end(), [&](const auto& record) {
          return record.disposition ==
                     thps::settings_evidence::Disposition::Proven &&
                 record.accepted_stable_id == definition.stable_id;
        });
    Check(matches == 1,
          "every ProductSettings row has exactly one Proven evidence record");
  }
}

void TestLegacyRoundTripAndUnknownText() {
  TempDirectory temp;
  const auto file = temp.path / "settings.toml";
  const std::string legacy =
      "# launcher v0\n[display]\nresolution = \"720p\" # keep\n"
      "vsync = true\nfuture_mode = { opaque = true } # untouched\n"
      "[plugin.future]\npayload = [1, 2, 3]\n";
  Write(file, legacy);

  Authority authority(file);
  const auto loaded = authority.Reload();
  Check(loaded.loaded && loaded.snapshot.revision == 1,
        "legacy document establishes revision one");
  Check(loaded.snapshot.requested ==
            Values{{"display.window_size", "720p"}},
        "ordinary authority hides internal compatibility legacy state");
  Values changed = loaded.snapshot.requested;
  changed["display.monitor"] = "1";
  changed["controls.gamepad_prompt_labels"] = "b_a";
  const auto committed = authority.Commit(1, changed);
  Check(committed.committed && committed.revision == 2,
        "legacy commit advances monotonically after read-back");
  const std::string rewritten = Read(file);
  Check(rewritten.find("future_mode = { opaque = true } # untouched\n") !=
            std::string::npos &&
            rewritten.find("[plugin.future]\npayload = [1, 2, 3]\n") !=
                std::string::npos,
        "unknown legacy text survives authority commit");
  Check(rewritten.find("\"internal.compatibility_sync\" = \"true\"\n") != std::string::npos,
        "hidden compatibility legacy value survives unrelated product commit");
  Check(rewritten.find("schema_version = 2\n") == 0,
        "legacy document upgrades through the existing codec");
  Check(authority.snapshot().requested.at(
            "controls.gamepad_prompt_labels") == "b_a" &&
            rewritten.find(
                "\"controls.gamepad_prompt_labels\" = \"b_a\"\n") !=
                std::string::npos,
        "successful authority read-back publishes the selected profile's prompt-label override");
}

void TestPromptLabelsStayInSelectedProfile() {
  TempDirectory temp;
  const auto first_file = temp.path / "first" / "config" / "settings.toml";
  const auto second_file = temp.path / "second" / "config" / "settings.toml";
  Authority first(first_file);
  Authority second(second_file);
  Check(first.Reload().loaded && second.Reload().loaded,
        "two selected-profile authorities establish independent baselines");
  const auto first_commit = first.Commit(
      first.snapshot().revision,
      {{"controls.gamepad_prompt_labels", "a_b"}});
  const auto second_commit = second.Commit(
      second.snapshot().revision,
      {{"controls.gamepad_prompt_labels", "cross_circle"}});
  Check(first_commit.committed && second_commit.committed &&
            first.snapshot().requested.at(
                "controls.gamepad_prompt_labels") == "a_b" &&
            second.snapshot().requested.at(
                "controls.gamepad_prompt_labels") == "cross_circle" &&
            Read(first_file).find("\"a_b\"") != std::string::npos &&
            Read(second_file).find("\"cross_circle\"") !=
                std::string::npos,
        "prompt-label overrides persist only in each selected profile's settings file");
}

void TestPresentationRowsPersistAndNeverReachArgv() {
  TempDirectory temp;
  const auto file = temp.path / "config" / "settings.toml";
  Authority authority(file);
  Check(authority.Reload().loaded, "presentation authority establishes a baseline");
  const auto baseline = authority.RenderArgv(Paths(), {});
  const Values presentation = {{"launcher.ui_scale", "150"},
                               {"launcher.high_contrast", "true"},
                               {"launcher.reduce_motion", "true"}};
  const auto committed = authority.Commit(authority.snapshot().revision, presentation);
  Check(committed.committed, "text size, contrast and motion commit through the authority");
  const std::string text = Read(file);
  Check(text.find("\"launcher.ui_scale\" = \"150\"") != std::string::npos &&
            text.find("\"launcher.high_contrast\" = \"true\"") != std::string::npos &&
            text.find("\"launcher.reduce_motion\" = \"true\"") != std::string::npos,
        "presentation values persist in the selected profile's settings file");
  const auto rendered = authority.RenderArgv(Paths(), authority.snapshot().requested);
  Check(rendered.diagnostics.empty() && rendered.argv == baseline.argv,
        "presentation rows never change the launch argv");
  const auto bad = authority.Commit(authority.snapshot().revision,
                                    {{"launcher.ui_scale", "115"}});
  Check(!bad.committed, "an unlisted text size is refused");
}

void TestExactArgvRendering() {
  Authority normal("unused");
  const auto unset = normal.RenderArgv(Paths(), {});
  std::vector<std::string> expected = {
      "/opt/thps/thps_p8_launch", "--game_data_root=/opt/thps/game",
      "--mnk_mode=true", "--gpu_plugin=xenos",
      "--launcher-breadcrumb=/opt/thps/logs/last_launch.json"};
  expected.push_back("--present_letterbox=true");
  for (const auto &[name, value] : Settings::PerformanceFlags())
    expected.push_back("--" + name + "=" + value);
  Check(unset.ok() && unset.argv == expected,
        "unset authority values render the exact product-default argv bundle");

  thps::LaunchPaths explicit_paths = Paths();
  explicit_paths.user_data_root = "/data/profiles/Deck α";
  const auto explicit_profile = normal.RenderArgv(explicit_paths, {});
  std::vector<std::string> explicit_expected = expected;
  explicit_expected.insert(explicit_expected.begin() + 2,
                           "--user_data_root=/data/profiles/Deck α");
  Check(explicit_profile.ok() && explicit_profile.argv == explicit_expected,
        "authority renders the exact explicit profile argv without losing spaces or UTF-8");

  const Values set{{"display.window_size", "1280x800"},
                   {"display.monitor", "2"},
                   {"display.mode", "true"},
                   {"graphics.performance_preset", "false"}};
  const auto rendered = normal.RenderArgv(Paths(), set);
  const std::vector<std::string> exact = {
      "/opt/thps/thps_p8_launch",
      "--game_data_root=/opt/thps/game",
      "--mnk_mode=true",
      "--gpu_plugin=xenos",
      "--launcher-breadcrumb=/opt/thps/logs/last_launch.json",
      "--window_width=1280",
      "--window_height=800",
      "--video_mode_width=1280",
      "--video_mode_height=800",
      "--monitor=3",
      "--fullscreen=true",
      "--present_letterbox=true"};
  Check(rendered.ok() && rendered.argv == exact,
        "set authority values render exact mode, ordinal, fullscreen, and off bundle");
  Values stretched = set;
  stretched["display.output_fit"] = "stretch";
  auto stretch_expected = exact;
  stretch_expected.back() = "--present_letterbox=false";
  const auto stretch_rendered = normal.RenderArgv(Paths(), stretched);
  Check(stretch_rendered.ok() && stretch_rendered.argv == stretch_expected,
        "explicit stretch maps to the sole false presenter argument");
  for (const std::string prompt :
       {"a_b", "b_a", "cross_circle", "south_east"}) {
    Values with_prompt = set;
    with_prompt["controls.gamepad_prompt_labels"] = prompt;
    const auto prompt_rendered = normal.RenderArgv(Paths(), with_prompt);
    Check(prompt_rendered.ok() && prompt_rendered.argv == exact,
          "each launcher-only prompt-label override leaves argv byte-identical");
  }
  const std::vector<std::string> managed(exact.begin() + 5, exact.end());
  const auto managed_projection = thps::ProjectRuntimeLaunchSettings(set);
  Check(managed_projection.ok() &&
            managed_projection.RenderManagedArguments() == managed,
        "managed projection exposes the exact settings-owned argv suffix");
  for (const auto& argument : managed)
    Check(thps::IsRuntimeManagedArgument(argument),
          "every canonical display argument is restart-managed");
  Check(thps::IsRuntimeManagedArgument("--resolution=720p") &&
            thps::IsRuntimeManagedArgument("--present_letterbox=false") &&
            thps::IsRuntimeManagedArgument("--gpu_cp_fastpath=custom") &&
            !thps::IsRuntimeManagedArgument("--vsync=false") &&
            !thps::IsRuntimeManagedArgument("--unmanaged=keep"),
        "managed matcher owns all display/performance values but not diagnostic vsync");

  Authority diagnostic("unused", {.diagnostic_build = true});
  const auto compatibility = diagnostic.RenderArgv(
      Paths(), {{"internal.compatibility_sync", "false"},
                {"graphics.performance_preset", "false"}});
  Check(compatibility.ok() && Has(compatibility.argv, "--vsync=false"),
        "diagnostic internal compatibility value reaches its legacy flag");
  const auto compatibility_projection = thps::ProjectRuntimeLaunchSettings(
      {{"internal.compatibility_sync", "false"},
       {"graphics.performance_preset", "false"}},
      {.diagnostic_build = true});
  Check(compatibility_projection.ok() &&
            Has(compatibility_projection.RenderManagedArguments(), "--vsync=false"),
        "diagnostic projection can still render compatibility outside restart policy");
  Check(!normal.RenderArgv(Paths(),
                           {{"internal.compatibility_sync", "false"}})
             .ok(),
        "ordinary argv rendering cannot masquerade compatibility as VSync");
  Check(!normal.RenderArgv(Paths(), {{"fullscreen", "true"}}).ok() &&
            !normal.RenderArgv(Paths(), {{"display.monitor", "00"}}).ok() &&
            !normal.RenderArgv(Paths(), {{"future.setting", "true"}}).ok(),
        "runtime projection rejects aliases, noncanonical values, and unknown IDs");
  Check(!normal.RenderArgv(
                   Paths(),
                   {{"display.monitor", std::to_string(
                                            std::numeric_limits<unsigned>::max())}})
              .ok(),
        "runtime projection rejects a monitor ordinal that cannot become one-based");
}

void TestFramePacingArgvAndBytes() {
  Authority native("unused", Capabilities{.native_stage = true});
  Authority emulated("unused");
  const auto has = [](const std::vector<std::string> &argv, const std::string &flag) {
    return std::find(argv.begin(), argv.end(), flag) != argv.end();
  };
  // Absent = the product default Smooth = MAILBOX, on a native stage only.
  const auto smooth = native.RenderArgv(Paths(), {});
  Check(smooth.ok() && has(smooth.argv, "--native_present_mode=1"),
        "a native stage with no stored value launches MAILBOX (--native_present_mode=1)");
  const auto explicit_smooth =
      native.RenderArgv(Paths(), {{"graphics.frame_pacing", "smooth"}});
  Check(explicit_smooth.ok() && explicit_smooth.argv == smooth.argv,
        "an explicit smooth equals the default argv");
  const auto classic =
      native.RenderArgv(Paths(), {{"graphics.frame_pacing", "classic"}});
  Check(classic.ok() && has(classic.argv, "--native_present_mode=0") &&
            !has(classic.argv, "--native_present_mode=1"),
        "classic maps to --native_present_mode=0 (FIFO)");
  const auto old_stage =
      emulated.RenderArgv(Paths(), {{"graphics.frame_pacing", "classic"}});
  const auto old_default = emulated.RenderArgv(Paths(), {});
  const auto flagged = [](const std::string &a) {
    return a.starts_with("--native_present_mode");
  };
  Check(old_stage.ok() && old_default.ok() &&
            std::none_of(old_stage.argv.begin(), old_stage.argv.end(), flagged) &&
            std::none_of(old_default.argv.begin(), old_default.argv.end(), flagged),
        "the emulated stage never receives --native_present_mode");
  Check(!native.RenderArgv(Paths(), {{"graphics.frame_pacing", "mailbox"}}).ok(),
        "a value outside the enum is refused");
  Check(thps::IsRuntimeManagedArgument("--native_present_mode=1"),
        "the flag is restart-managed so a restart replaces it");

  // settings.toml bytes: the sparse default writes nothing, Classic writes one line.
  TempDirectory temp;
  const auto file = temp.path / "settings.toml";
  Authority store(file, Capabilities{.native_stage = true});
  const auto loaded = store.Reload();
  const auto committed = store.Commit(loaded.snapshot.revision,
                                      {{"graphics.frame_pacing", "classic"}});
  Check(committed.committed, "classic frame pacing commits");
  Check(Read(file) ==
            "schema_version = 2\n\n[requested]\n\"graphics.frame_pacing\" = \"classic\"\n",
        "settings.toml holds exactly the one frame-pacing line");
}

void TestMovieGapHoldArgvAndBytes() {
  Authority native("unused", Capabilities{.native_stage = true});
  Authority emulated("unused");
  const auto has = [](const std::vector<std::string> &argv, const std::string &flag) {
    return std::find(argv.begin(), argv.end(), flag) != argv.end();
  };
  const auto count = [](const std::vector<std::string> &argv) {
    return std::count_if(argv.begin(), argv.end(), [](const std::string &a) {
      return a.starts_with("--native_movie_gap_hold");
    });
  };
  // Absent = the product default On, emitted explicitly on a native stage so the
  // launcher, not the game's cvar default, decides the hold.
  const auto on = native.RenderArgv(Paths(), {});
  Check(on.ok() && has(on.argv, "--native_movie_gap_hold=true") && count(on.argv) == 1,
        "a native stage with no stored value launches with the gap hold on");
  const auto explicit_on =
      native.RenderArgv(Paths(), {{"graphics.movie_gap_hold", "true"}});
  Check(explicit_on.ok() && explicit_on.argv == on.argv,
        "an explicit On equals the default argv");
  const auto off =
      native.RenderArgv(Paths(), {{"graphics.movie_gap_hold", "false"}});
  Check(off.ok() && has(off.argv, "--native_movie_gap_hold=false") && count(off.argv) == 1,
        "Off (the original game) maps to --native_movie_gap_hold=false");
  const auto old_stage =
      emulated.RenderArgv(Paths(), {{"graphics.movie_gap_hold", "false"}});
  const auto old_default = emulated.RenderArgv(Paths(), {});
  Check(old_stage.ok() && old_default.ok() && count(old_stage.argv) == 0 &&
            count(old_default.argv) == 0,
        "the emulated stage never receives --native_movie_gap_hold");
  Check(!native.RenderArgv(Paths(), {{"graphics.movie_gap_hold", "on"}}).ok(),
        "a non-boolean value is refused");
  Check(thps::IsRuntimeManagedArgument("--native_movie_gap_hold=true"),
        "the flag is restart-managed so a restart replaces it");

  // settings.toml bytes: the sparse default writes nothing, Off writes one line.
  TempDirectory temp;
  const auto file = temp.path / "settings.toml";
  Authority store(file, Capabilities{.native_stage = true});
  const auto loaded = store.Reload();
  const auto committed = store.Commit(loaded.snapshot.revision,
                                      {{"graphics.movie_gap_hold", "false"}});
  Check(committed.committed, "movie gap hold Off commits");
  Check(Read(file) ==
            "schema_version = 2\n\n[requested]\n\"graphics.movie_gap_hold\" = \"false\"\n",
        "settings.toml holds exactly the one movie-gap-hold line");
}

void TestFiniteLegacyRendererDifferential() {
  Authority diagnostic("unused", {.diagnostic_build = true});
  for (const std::string size : {"", "720p", "1280x800"}) {
    for (int fullscreen : {-1, 0, 1}) {
      for (int performance : {-1, 0, 1}) {
        for (int monitor : {-1, 0}) {
          Settings legacy;
          legacy.resolution = size;
          legacy.fullscreen = fullscreen;
          legacy.performance = performance;
          legacy.monitor = monitor;
          Values values;
          if (!size.empty()) values["display.window_size"] = size;
          if (fullscreen >= 0) values["display.mode"] = fullscreen ? "true" : "false";
          if (performance >= 0)
            values["graphics.performance_preset"] = performance ? "true" : "false";
          if (monitor >= 0) values["display.monitor"] = std::to_string(monitor);
          const auto native = diagnostic.RenderArgv(Paths(), values);
          auto without_output_fit = native.argv;
          const auto output_fit = std::find(
              without_output_fit.begin(), without_output_fit.end(),
              "--present_letterbox=true");
          if (output_fit != without_output_fit.end())
            without_output_fit.erase(output_fit);
          Check(native.ok() && without_output_fit == thps::RenderArgv(Paths(), legacy),
                "schema-native renderer matches legacy renderer over finite valid states");
        }
      }
    }
  }
}

void TestSyntheticRuntimeSchemaRejections() {
  auto derived = thps::setting_schema::CurrentLauncherSettings().front();
  derived.stable_id = "synthetic.derived";
  derived.validator = thps::setting_schema::Validator::Boolean;
  derived.scope = thps::setting_schema::Scope::DerivedEffective;
  auto hot = derived;
  hot.stable_id = "synthetic.hot";
  hot.scope = thps::setting_schema::Scope::SignedInProfile;
  hot.lifecycle = thps::setting_schema::Lifecycle::HotApply;
  auto unmapped = hot;
  unmapped.stable_id = "synthetic.unmapped";
  unmapped.lifecycle = thps::setting_schema::Lifecycle::ProcessRestart;
  const auto output_fit =
      *thps::setting_schema::LookupCurrentLauncherSetting(
           "display.output_fit")
           ->definition;
  const std::array definitions = {derived, hot, unmapped, output_fit};
  for (const std::string id : {"synthetic.derived", "synthetic.hot"}) {
    const auto result = thps::ProjectRuntimeLaunchSettingsForTest(
        {{id, "true"}}, {}, definitions);
    Check(!result.ok() && result.Render(Paths()).empty() &&
              result.diagnostics().front().message.find("non-process") !=
                  std::string::npos,
          "synthetic derived and non-restart rows fail before rendering");
  }
  const auto unmapped_result = thps::ProjectRuntimeLaunchSettingsForTest(
      {{"synthetic.unmapped", "true"}}, {}, definitions);
  Check(!unmapped_result.ok() && unmapped_result.Render(Paths()).empty() &&
            unmapped_result.diagnostics().front().message.find("no runtime mapping") !=
                std::string::npos,
        "normalized admitted future rows fail unless explicitly mapped");

  auto altered_prompt =
      *thps::setting_schema::LookupCurrentLauncherSetting(
           "controls.gamepad_prompt_labels")
           ->definition;
  altered_prompt.owner = thps::setting_schema::Owner::Title;
  const std::array altered_definitions = {altered_prompt, output_fit};
  const auto altered_prompt_result =
      thps::ProjectRuntimeLaunchSettingsForTest(
          {{"controls.gamepad_prompt_labels", "a_b"}}, {},
          altered_definitions);
  Check(!altered_prompt_result.ok() &&
            altered_prompt_result.Render(Paths()).empty(),
        "the launcher-only HotApply exception requires the exact schema identity and ownership");

  auto invalid = thps::ProjectRuntimeLaunchSettingsForTest(
      {{"synthetic.unmapped", "true"}}, {}, definitions);
  const auto observed = invalid.diagnostics();
  auto copied = invalid;
  auto moved = std::move(copied);
  Check(!observed.empty() && !invalid.ok() && !moved.ok() &&
            invalid.Render(Paths()).empty() && moved.Render(Paths()).empty(),
        "copying, moving, or observing diagnostics cannot make an invalid projection render");
}

void TestOutputFitRuntimeAdmissionIsSemantic() {
  const auto lookup = thps::setting_schema::LookupCurrentLauncherSetting(
      "display.output_fit");
  auto narrative = *lookup->definition;
  narrative.page = "renamed";
  narrative.page_order = 900;
  narrative.row_order = 800;
  narrative.label_key = "copy.changed";
  narrative.help_key = "help.changed";
  narrative.title_binding = "prose changed";
  narrative.recovery_behavior = "prose changed";
  narrative.acceptance_fixture = "prose changed";
  const std::array narrative_definitions = {narrative};
  const auto accepted = thps::ProjectRuntimeLaunchSettingsForTest(
      {{"display.output_fit", "stretch"}}, {}, narrative_definitions);
  Check(accepted.ok() && accepted.RenderManagedArguments() ==
            std::vector<std::string>{"--present_letterbox=false"},
        "runtime output-fit admission ignores narrative and presentation metadata");
  narrative.owner = thps::setting_schema::Owner::Title;
  const std::array hostile_definitions = {narrative};
  Check(!thps::ProjectRuntimeLaunchSettingsForTest(
             {{"display.output_fit", "stretch"}}, {}, hostile_definitions)
             .ok(),
        "runtime output-fit admission fails closed on typed semantic drift");
  const auto sparse_hostile = thps::ProjectRuntimeLaunchSettingsForTest(
      {}, {}, hostile_definitions);
  Check(!sparse_hostile.ok() &&
            sparse_hostile.RenderManagedArguments().empty(),
        "sparse settings cannot synthesize presenter argv from a hostile output-fit row");
  const std::array missing_definitions = {
      *thps::setting_schema::LookupCurrentLauncherSetting(
           "display.window_size")
           ->definition};
  const auto sparse_missing = thps::ProjectRuntimeLaunchSettingsForTest(
      {}, {}, missing_definitions);
  Check(!sparse_missing.ok() &&
            sparse_missing.RenderManagedArguments().empty(),
        "sparse settings cannot synthesize presenter argv without an output-fit row");
}

void TestPromptOnlyRuntimeSemanticContractMutations() {
  using Definition = thps::setting_schema::SettingDefinition;
  enum class Mutation {
    SchemaVersion,
    StableId,
    Domain,
    ValueType,
    Widget,
    Validator,
    AllowedCount,
    AllowedValue,
    AllowedOrder,
    DefaultSemantics,
    DefaultValue,
    Owner,
    Scope,
    Lifecycle,
    Capability,
    TitleBinding,
    RequestedEffective,
    Alias,
    Dependency,
    Recovery,
    Acceptance,
  };
  struct Case {
    const char* name;
    Mutation mutation;
  };
  constexpr std::array cases{
      Case{"schema version", Mutation::SchemaVersion},
      Case{"stable ID", Mutation::StableId},
      Case{"domain", Mutation::Domain},
      Case{"value type", Mutation::ValueType},
      Case{"widget", Mutation::Widget},
      Case{"validator", Mutation::Validator},
      Case{"allowed-value count", Mutation::AllowedCount},
      Case{"allowed value", Mutation::AllowedValue},
      Case{"allowed order", Mutation::AllowedOrder},
      Case{"default semantics", Mutation::DefaultSemantics},
      Case{"default value", Mutation::DefaultValue},
      Case{"owner", Mutation::Owner},
      Case{"scope", Mutation::Scope},
      Case{"lifecycle", Mutation::Lifecycle},
      Case{"capability", Mutation::Capability},
      Case{"title binding", Mutation::TitleBinding},
      Case{"requested/effective presentation", Mutation::RequestedEffective},
      Case{"migration aliases", Mutation::Alias},
      Case{"dependencies", Mutation::Dependency},
      Case{"recovery", Mutation::Recovery},
      Case{"acceptance fixture", Mutation::Acceptance},
  };
  constexpr std::string_view wrong_values[] = {
      "a_b", "b_a", "cross_circle", "generic"};
  constexpr std::string_view short_values[] = {
      "a_b", "b_a", "cross_circle"};
  constexpr std::string_view reordered_values[] = {
      "b_a", "a_b", "cross_circle", "south_east"};
  constexpr std::string_view one_alias[] = {"prompt_labels"};
  constexpr std::string_view one_dependency[] = {"controller family"};

  const auto lookup = thps::setting_schema::LookupCurrentLauncherSetting(
      "controls.gamepad_prompt_labels");
  Check(lookup &&
            thps::setting_schema::IsLauncherGamepadPromptLabelsContract(
                *lookup->definition),
        "canonical prompt-label row passes the shared semantic contract");
  if (!lookup) return;
  const Definition output_fit =
      *thps::setting_schema::LookupCurrentLauncherSetting(
           "display.output_fit")
           ->definition;

  for (const Case& item : cases) {
    Definition mutated = *lookup->definition;
    switch (item.mutation) {
      case Mutation::SchemaVersion: ++mutated.schema_version; break;
      case Mutation::StableId: mutated.stable_id = "controls.prompt_labels"; break;
      case Mutation::Domain:
        mutated.domain = thps::setting_schema::Domain::Display;
        break;
      case Mutation::ValueType:
        mutated.value_type = thps::setting_schema::ValueType::Integer;
        break;
      case Mutation::Widget:
        mutated.widget = thps::setting_schema::Widget::Toggle;
        break;
      case Mutation::Validator:
        mutated.validator = thps::setting_schema::Validator::Boolean;
        break;
      case Mutation::AllowedCount: mutated.allowed_values = short_values; break;
      case Mutation::AllowedValue: mutated.allowed_values = wrong_values; break;
      case Mutation::AllowedOrder:
        mutated.allowed_values = reordered_values;
        break;
      case Mutation::DefaultSemantics:
        mutated.default_value.semantics =
            thps::setting_schema::DefaultSemantics::ProductDefault;
        break;
      case Mutation::DefaultValue: mutated.default_value.value = "a_b"; break;
      case Mutation::Owner: mutated.owner = thps::setting_schema::Owner::Title; break;
      case Mutation::Scope:
        mutated.scope = thps::setting_schema::Scope::Session;
        break;
      case Mutation::Lifecycle:
        mutated.lifecycle = thps::setting_schema::Lifecycle::ProcessRestart;
        break;
      case Mutation::Capability:
        mutated.capability_predicate = "diagnostic_build";
        break;
      case Mutation::TitleBinding: mutated.title_binding = "--prompt-labels"; break;
      case Mutation::RequestedEffective:
        mutated.requested_effective =
            thps::setting_schema::RequestedEffectivePresentation::
                RequestedAndEffective;
        break;
      case Mutation::Alias: mutated.migration_aliases = one_alias; break;
      case Mutation::Dependency: mutated.dependencies = one_dependency; break;
      case Mutation::Recovery: mutated.recovery_behavior = "best effort"; break;
      case Mutation::Acceptance:
        mutated.acceptance_fixture = "launcher.prompt.unproven";
        break;
    }
    Check(!thps::setting_schema::IsLauncherGamepadPromptLabelsContract(
              mutated),
          item.name);
    const std::array definitions = {mutated, output_fit};
    const auto result = thps::ProjectRuntimeLaunchSettingsForTest(
        {{"controls.gamepad_prompt_labels", "a_b"}}, {}, definitions);
    Check(!result.ok() && result.Render(Paths()).empty(),
          "every hostile prompt semantic mutation fails closed before rendering");
  }

  Definition presentation_only = *lookup->definition;
  presentation_only.page = "input_labels";
  presentation_only.page_order = 700;
  presentation_only.row_order = 90;
  presentation_only.label_key = "copy.changed.label";
  presentation_only.help_key = "copy.changed.help";
  const std::array presentation_definitions = {presentation_only, output_fit};
  const std::array canonical_definitions = {*lookup->definition, output_fit};
  const auto canonical = thps::ProjectRuntimeLaunchSettingsForTest(
      {{"controls.gamepad_prompt_labels", "a_b"}}, {}, canonical_definitions);
  const auto presentation = thps::ProjectRuntimeLaunchSettingsForTest(
      {{"controls.gamepad_prompt_labels", "a_b"}}, {},
      presentation_definitions);
  Check(presentation.ok() && canonical.ok() &&
            presentation.RenderManagedArguments() ==
                std::vector<std::string>{"--present_letterbox=true"} &&
            presentation.Render(Paths()) == canonical.Render(Paths()),
        "copy and page ordering do not add prompt argv to the required output-fit default");
}

struct FakeStore {
  bool missing = true;
  Values persisted;
  bool fail_save = false;
  SettingsWriteDisposition save_disposition = SettingsWriteDisposition::None;
  bool fail_load = false;
  bool fail_readback = false;
  bool mismatch_readback = false;
  bool fail_rollback = false;
  bool fail_reset = false;
  bool save_pending_readback = false;
  int save_calls = 0;
  int rollback_calls = 0;
  int reset_calls = 0;

  SettingsLoadResult Load(const std::filesystem::path &) {
    SettingsLoadResult result;
    if (fail_load) {
      result.status = SettingsLoadStatus::IoError;
      result.diagnostics = {{"", 0, "injected standalone load failure"}};
      return result;
    }
    if (save_pending_readback && fail_readback) {
      result.status = SettingsLoadStatus::IoError;
      result.diagnostics = {{"", 0, "injected reload failure"}};
      return result;
    }
    if (missing) {
      result.status = SettingsLoadStatus::Missing;
      return result;
    }
    result.status = SettingsLoadStatus::Valid;
    result.document.values = persisted;
    result.document.source_text = "fake last-known-good source";
    if (save_pending_readback && mismatch_readback)
      result.document.values["display.mode"] =
          result.document.values["display.mode"] == "true" ? "false" : "true";
    if (save_pending_readback && !mismatch_readback)
      save_pending_readback = false;
    return result;
  }
  SettingsWriteResult Save(const std::filesystem::path &, const Values &value,
                           const SettingsStoreDocument *) {
    ++save_calls;
    if (save_pending_readback) {
      ++rollback_calls;
      if (fail_rollback)
        return Failure("injected rollback failure");
      persisted = value;
      missing = false;
      save_pending_readback = false;
      return Success();
    }
    if (fail_save) {
      auto failure = Failure("injected save failure");
      failure.disposition = save_disposition;
      return failure;
    }
    persisted = value;
    missing = false;
    save_pending_readback = true;
    return Success();
  }
  SettingsWriteResult Restore(const std::filesystem::path &,
                              const SettingsStoreDocument &basis) {
    ++rollback_calls;
    if (fail_rollback) return Failure("injected rollback failure");
    persisted = basis.values;
    missing = false;
    save_pending_readback = false;
    return Success();
  }
  SettingsWriteResult Reset(const std::filesystem::path &) {
    ++reset_calls;
    if (fail_reset)
      return Failure("injected reset failure");
    missing = true;
    persisted = {};
    save_pending_readback = false;
    return Success();
  }

  static SettingsWriteResult Success() {
    SettingsWriteResult result;
    result.ok = true;
    return result;
  }
  static SettingsWriteResult Failure(std::string error) {
    SettingsWriteResult result;
    result.error = std::move(error);
    return result;
  }
};

Authority FakeAuthority(FakeStore *store) {
  return Authority(
      "unused", {},
      [store](const auto &path) { return store->Load(path); },
      [store](const auto &path, const auto &settings, const auto *basis) {
        return store->Save(path, settings, basis);
      },
      [store](const auto &path) { return store->Reset(path); },
      [store](const auto &path, const auto &basis) {
        return store->Restore(path, basis);
      });
}

void TestNonLauncherProductRowsCannotEnterLauncherPersistenceOrArgv() {
  FakeStore store;
  Authority authority = FakeAuthority(&store);
  Check(authority.Reload().loaded,
        "launcher authority establishes a baseline before rejection test");
  for (const auto &values :
       {Values{{"controls.rumble", "false"}},
        Values{{"controls.camera.invert_y", "false"}},
        Values{{"video.subtitles", "false"}},
        Values{{"hud.trick_string", "false"}}}) {
    const auto committed = authority.Commit(1, values);
    const auto rendered = authority.RenderArgv(Paths(), values);
    Check(!committed.committed && store.save_calls == 0 &&
              authority.snapshot().requested.empty(),
          "non-launcher product row is never written to launcher persistence");
    Check(!rendered.ok() && rendered.argv.empty(),
          "non-launcher product row is never rendered into launcher argv");
  }
}

void TestConflictAndSaveFailureAtomicity() {
  FakeStore store;
  Authority authority = FakeAuthority(&store);
  Check(authority.Reload().loaded && authority.snapshot().revision == 1,
        "missing sparse store establishes a revisioned default");
  const Values request{{"display.mode", "true"}};
  const auto conflict = authority.Commit(0, request);
  Check(!conflict.committed && store.save_calls == 0 && conflict.recovery &&
            conflict.recovery->stage == "revision-conflict",
        "expected-revision conflict performs no write");

  store.fail_save = true;
  const auto save_failure = authority.Commit(1, request);
  Check(!save_failure.committed && authority.snapshot().revision == 1 &&
            authority.snapshot().requested.empty() && save_failure.recovery &&
            save_failure.recovery->last_known_good_retained,
        "save failure atomically retains last-known-good snapshot");
  Check(store.missing, "failed save leaves the fake persisted store missing");
}

void TestTypedDiskConflictPropagation() {
  for (const auto disposition : {SettingsWriteDisposition::BasisChanged,
                                 SettingsWriteDisposition::BasisDisappeared,
                                 SettingsWriteDisposition::BasisRecheckMismatch}) {
    FakeStore store;
    Authority authority = FakeAuthority(&store);
    Check(authority.Reload().loaded, "disk-conflict fixture loads");
    store.fail_save = true;
    store.save_disposition = disposition;
    const auto result = authority.Commit(1, {{"display.mode", "true"}});
    Check(!result.committed &&
              result.disposition ==
                  thps::settings_transaction::CommitDisposition::ConcurrentChange &&
              result.recovery && result.recovery->stage == "revision-conflict" &&
              authority.snapshot().revision == 1 && store.missing,
          "each typed store basis conflict propagates without replacement or revision advance");
  }

  FakeStore store;
  Authority authority = FakeAuthority(&store);
  Check(authority.Reload().loaded, "ordinary failure fixture loads");
  store.fail_save = true;
  const auto result = authority.Commit(1, {{"display.mode", "true"}});
  Check(!result.committed &&
            result.disposition ==
                thps::settings_transaction::CommitDisposition::None &&
            result.recovery && result.recovery->stage == "save",
        "ordinary save failure remains distinct from concurrent change");
}

void TestTypedStartupRecoveryIncident() {
  const std::filesystem::path settings = "/profiles/deck/config/settings.toml";
  const std::filesystem::path quarantine =
      "/profiles/deck/config/settings.toml.invalid-7";
  Authority corrupt(
      settings, {},
      [quarantine](const auto&) {
        SettingsLoadResult result;
        result.status = SettingsLoadStatus::InvalidOrCorrupt;
        result.quarantine_path = quarantine;
        result.quarantine_complete = true;
        result.diagnostics.push_back(
            {"display.mode", 12, "expected a boolean"});
        return result;
      });
  const auto incident = corrupt.Reload();
  Check(!incident.loaded && incident.recovery &&
            incident.recovery->status == SettingsLoadStatus::InvalidOrCorrupt &&
            incident.recovery->settings_path == settings &&
            incident.recovery->quarantine_path == quarantine &&
            incident.recovery->quarantine_succeeded() &&
            incident.recovery->diagnostics.size() == 1 &&
            incident.recovery->diagnostics.front().key == "display.mode" &&
            incident.recovery->diagnostics.front().line == 12 &&
            incident.recovery->diagnostics.front().message ==
                "expected a boolean",
        "authority preserves typed corrupt-store recovery evidence");

  Authority io(
      settings, {}, [](const auto&) {
        SettingsLoadResult result;
        result.status = SettingsLoadStatus::IoError;
        result.diagnostics.push_back({{}, 0, "permission denied"});
        return result;
      });
  const auto failed = io.Reload();
  Check(!failed.loaded && failed.recovery &&
            failed.recovery->status == SettingsLoadStatus::IoError &&
            !failed.recovery->quarantine_succeeded() &&
            failed.recovery->quarantine_path.empty() &&
            failed.recovery->diagnostics.front().message == "permission denied",
        "authority distinguishes IO/quarantine failure from safe quarantine");

  Authority quarantine_failed(
      settings, {}, [](const auto&) {
        SettingsLoadResult result;
        result.status = SettingsLoadStatus::NewerVersion;
        result.quarantine_path =
            "/profiles/deck/config/settings.toml.newer";
        result.quarantine_complete = false;
        result.diagnostics.push_back(
            {{}, 0, "could not preserve newer settings"});
        return result;
      });
  const auto newer = quarantine_failed.Reload();
  Check(newer.recovery &&
            newer.recovery->status == SettingsLoadStatus::NewerVersion &&
            !newer.recovery->quarantine_succeeded() &&
            !newer.recovery->quarantine_path.empty(),
        "durability-uncertain newer quarantine cannot offer Continue");
}

void TestMissingBaselineReadbackRollback() {
  FakeStore store;
  Authority authority = FakeAuthority(&store);
  Check(authority.Reload().loaded, "missing baseline loads");
  store.fail_readback = true;
  const Values request{{"display.mode", "true"}};
  const auto reload_failure = authority.Commit(1, request);
  Check(!reload_failure.committed && authority.snapshot().revision == 1 &&
            authority.snapshot().requested.empty() && reload_failure.recovery &&
            reload_failure.recovery->stage == "reload" &&
            reload_failure.recovery->last_known_good_retained,
        "missing-baseline readback failure reports successful rollback");
  Check(store.reset_calls == 1 && store.missing,
        "missing-baseline rollback resets the newly written fake store");
}

void TestValidBaselineReadbackRollback() {
  FakeStore store;
  store.missing = false;
  store.persisted["display.window_size"] = "720p";
  store.persisted["display.mode"] = "false";
  store.persisted["controls.gamepad_prompt_labels"] = "a_b";
  Authority authority = FakeAuthority(&store);
  const auto loaded = authority.Reload();
  Check(loaded.loaded && loaded.snapshot.requested.at("display.mode") == "false",
        "valid fake baseline loads");
  store.fail_readback = true;
  Values request = loaded.snapshot.requested;
  request["display.mode"] = "true";
  request["controls.gamepad_prompt_labels"] = "cross_circle";
  const auto failure = authority.Commit(1, request);
  Check(!failure.committed && failure.recovery &&
            failure.recovery->last_known_good_retained,
        "valid-baseline readback failure reports successful rollback");
  Check(store.rollback_calls == 1 && !store.missing &&
            store.persisted.at("display.window_size") == "720p" &&
            store.persisted.at("display.mode") == "false" &&
            store.persisted.at("controls.gamepad_prompt_labels") == "a_b" &&
            authority.snapshot().requested.at(
                "controls.gamepad_prompt_labels") == "a_b",
        "valid-baseline rollback restores prior persisted fake settings");

  store.fail_load = true;
  const auto standalone_failure = authority.Reload();
  Check(!standalone_failure.loaded && authority.snapshot().revision == 1 &&
            authority.snapshot().requested.at("display.mode") == "false",
        "standalone reload failure retains the revisioned in-memory baseline");
  store.fail_load = false;

  // A valid but different read-back uses the same rollback path.
  store.fail_readback = false;
  store.mismatch_readback = true;
  const auto mismatch = authority.Commit(1, request);
  Check(!mismatch.committed && mismatch.recovery &&
            mismatch.recovery->stage == "read-back-mismatch" &&
            mismatch.recovery->last_known_good_retained &&
            store.rollback_calls == 2 && store.persisted.at("display.mode") == "false",
        "read-back mismatch restores the valid baseline too");
}

void TestRollbackFailureIsHonest() {
  FakeStore valid;
  valid.missing = false;
  valid.persisted["display.mode"] = "false";
  Authority valid_authority = FakeAuthority(&valid);
  Check(valid_authority.Reload().loaded, "rollback-failure valid baseline loads");
  valid.fail_readback = true;
  valid.fail_rollback = true;
  const auto failed_restore =
      valid_authority.Commit(1, {{"display.mode", "true"}});
  Check(!failed_restore.committed && failed_restore.recovery &&
            !failed_restore.recovery->last_known_good_retained &&
            valid.rollback_calls == 1 && valid.persisted.at("display.mode") == "true",
        "failed valid rollback admits persisted divergence");
  Check(std::any_of(failed_restore.diagnostics.begin(),
                    failed_restore.diagnostics.end(), [](const auto &item) {
                      return item.message.find("rollback failed") !=
                             std::string::npos;
                    }),
        "failed valid rollback is explicit in diagnostics");

  FakeStore missing;
  Authority missing_authority = FakeAuthority(&missing);
  Check(missing_authority.Reload().loaded,
        "rollback-failure missing baseline loads");
  missing.fail_readback = true;
  missing.fail_reset = true;
  const auto failed_reset =
      missing_authority.Commit(1, {{"display.mode", "true"}});
  Check(!failed_reset.committed && failed_reset.recovery &&
            !failed_reset.recovery->last_known_good_retained &&
            missing.reset_calls == 1 && !missing.missing &&
            missing.persisted.at("display.mode") == "true",
        "failed missing rollback admits newly persisted file remains");
}

Authority ProductionAuthorityWithHooks(
    const std::filesystem::path &file, thps::SettingsTransactionHooks hooks) {
  return Authority(file, {}, {}, {}, {}, {},
                   [hooks = std::move(hooks)](const auto &path) {
                     return std::make_unique<thps::SettingsStoreTransaction>(
                         path, hooks);
                   });
}

void TestProductionTransactionRecoveryPaths() {
  {
    TempDirectory temp;
    const auto file = temp.path / "settings.toml";
    thps::SettingsTransactionHooks hooks;
    hooks.fail_directory_flush_after_replace = [] { return true; };
    Authority authority = ProductionAuthorityWithHooks(file, std::move(hooks));
    Check(authority.Reload().loaded, "production uncertain fixture loads missing baseline");
    const auto result = authority.Commit(1, {{"display.mode", "true"}});
    Check(!result.committed &&
              result.disposition == thps::settings_transaction::CommitDisposition::DurabilityUncertain &&
              result.recovery &&
              result.recovery->stage == "durability-uncertain" &&
              authority.snapshot().revision == 2 &&
              authority.snapshot().requested.at("display.mode") == "true" &&
              thps::LoadSettingsStore(file).document.values.at("display.mode") == "true",
          "real Authority reconciles a visible durability-uncertain replacement");
  }

  {
    TempDirectory temp;
    const auto file = temp.path / "settings.toml";
    const std::string original =
        "schema_version = 2\n[requested]\n\"display.mode\" = \"false\"\n";
    Write(file, original);
    thps::SettingsTransactionHooks hooks;
    hooks.after_readback = [](SettingsLoadResult &result) {
      result.document.values["display.mode"] = "false";
    };
    hooks.before_rollback_compare = [&] { Write(file, "EXTERNAL-DURING-ROLLBACK\n"); };
    Authority authority = ProductionAuthorityWithHooks(file, std::move(hooks));
    Check(authority.Reload().loaded, "production rollback fixture loads");
    const auto result = authority.Commit(1, {{"display.mode", "true"}});
    Check(!result.committed && result.recovery &&
              result.recovery->stage == "read-back-mismatch" &&
              !result.recovery->last_known_good_retained &&
              Read(file) == "EXTERNAL-DURING-ROLLBACK\n",
          "real Authority conditionally rolls back and preserves a concurrent replacement");
  }
}

void TestStartupEffectiveWitnessSurvivesAuthorityChanges() {
  TempDirectory temp;
  const auto file = temp.path / "settings.toml";
  const Values effective{{"graphics.performance_preset", "true"}};
  Authority authority(file, {}, {}, {}, {}, {}, {}, effective);
  const auto loaded = authority.Reload();
  Check(loaded.loaded && authority.effective() == effective &&
            loaded.snapshot.effective == effective,
        "startup-effective witness survives Reload");
  const auto committed =
      authority.Commit(loaded.snapshot.revision,
                       {{"graphics.performance_preset", "false"}});
  Check(committed.committed && committed.effective == effective &&
            authority.snapshot().effective == effective &&
            authority.effective() == effective,
        "startup-effective witness survives Commit without being promoted");

  Authority unknown(temp.path / "unknown.toml");
  Check(!unknown.effective() && unknown.Reload().snapshot.effective.empty(),
        "absent startup-effective witness remains Unknown");
}

void TestPreviousSettingsRestoreReloadsAuthority() {
  TempDirectory temp;
  const auto file = temp.path / "settings.toml";
  auto backup = file;
  backup += ".bak";
  const std::string previous =
      "# previous authority bytes\r\nschema_version = 2\r\n[requested]\r\n"
      "\"display.mode\" = \"true\"\r\n";
  Write(backup, previous);

  Authority authority(file);
  Check(authority.HasValidPrevious(),
        "authority exposes a valid nonredirected previous file");
  const auto restored = authority.RestorePrevious();
  Check(restored.loaded &&
            restored.store_status == SettingsLoadStatus::Valid &&
            restored.snapshot.revision == 1 &&
            restored.snapshot.requested == Values{{"display.mode", "true"}} &&
            authority.snapshot().requested == restored.snapshot.requested &&
            Read(file) == previous && Read(backup) == previous,
        "successful previous restore reloads authoritative state from exact bytes");

  Write(file, "CONCURRENT\n");
  Check(!authority.HasValidPrevious(),
        "authority hides restore when a primary file is already present");
  const auto refused = authority.RestorePrevious();
  Check(!refused.loaded &&
            refused.store_status == SettingsLoadStatus::IoError &&
            refused.recovery &&
            authority.snapshot().revision == 1 &&
            Read(file) == "CONCURRENT\n" && Read(backup) == previous,
        "authority refuses a stale restore without changing its snapshot or files");

  std::filesystem::remove(file);
  Write(backup, "schema_version = 2\n[requested]\nBROKEN\n");
  Check(!authority.HasValidPrevious(),
        "authority hides an invalid previous file without quarantining it");
}

} // namespace

// Side by side (players keep several versions): the launcher's own save path keeps another
// version's setting and value in the shared file. The store code here is unchanged since
// 1.0.0-beta, so this is also what every shipped launcher does with a newer version's keys.
void TestAnotherVersionsSettingsSurviveACommit() {
  TempDirectory temp;
  const auto file = temp.path / "settings.toml";
  Write(file,
        "schema_version = 2\n[requested]\n\"display.mode\" = \"false\"\n"
        "\"graphics.later_setting\" = \"false\"\n"
        "\"graphics.frame_pacing\" = \"turbo\"\n");
  Authority authority(file, {});
  const auto loaded = authority.Reload();
  Check(loaded.loaded && !loaded.recovery && loaded.diagnostics.empty() &&
            loaded.snapshot.requested.size() == 1,
        "another version's ID and value load without recovery; only known values apply");
  const auto committed = authority.Commit(loaded.snapshot.revision, {{"display.mode", "true"}});
  const std::string text = Read(file);
  Check(committed.committed &&
            text.find("\"graphics.later_setting\" = \"false\"\n") != std::string::npos &&
            text.find("\"graphics.frame_pacing\" = \"turbo\"\n") != std::string::npos &&
            text.find("\"display.mode\" = \"true\"\n") != std::string::npos,
        "a commit keeps another version's setting and value byte-for-byte");
}

int main() {
  TestAnotherVersionsSettingsSurviveACommit();
  TestSevenIdDriftGuardAndSchemaValidation();
  TestEveryTraceRequiredIdRejected();
  TestEvidenceLedgerMatchesProductSchema();
  TestLegacyRoundTripAndUnknownText();
  TestPromptLabelsStayInSelectedProfile();
  TestPresentationRowsPersistAndNeverReachArgv();
  TestExactArgvRendering();
  TestFramePacingArgvAndBytes();
  TestMovieGapHoldArgvAndBytes();
  TestFiniteLegacyRendererDifferential();
  TestOutputFitRuntimeAdmissionIsSemantic();
  TestSyntheticRuntimeSchemaRejections();
  TestPromptOnlyRuntimeSemanticContractMutations();
  TestNonLauncherProductRowsCannotEnterLauncherPersistenceOrArgv();
  TestConflictAndSaveFailureAtomicity();
  TestTypedDiskConflictPropagation();
  TestTypedStartupRecoveryIncident();
  TestMissingBaselineReadbackRollback();
  TestValidBaselineReadbackRollback();
  TestRollbackFailureIsHonest();
  TestProductionTransactionRecoveryPaths();
  TestStartupEffectiveWitnessSurvivesAuthorityChanges();
  TestPreviousSettingsRestoreReloadsAuthority();
  if (failures)
    std::fprintf(stderr, "%d settings-authority test(s) failed\n", failures);
  return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
