#include "../src/profile_cli.h"
#include "../src/launcher_localization.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <string_view>
#include <vector>

namespace {
int failures = 0;
void Check(bool value, const char* message) {
  if (!value) { std::fprintf(stderr, "FAIL: %s\n", message); ++failures; }
}
struct TempDirectory {
  std::filesystem::path path;
  TempDirectory() {
    static unsigned sequence = 0;
    path = std::filesystem::temp_directory_path() /
           ("thp8-profile-cli-test-" + std::to_string(++sequence));
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
    std::filesystem::create_directories(path);
  }
  ~TempDirectory() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }
};
void Touch(const std::filesystem::path& path) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream(path).put('\n');
}
}  // namespace

int main() {
  using Args = std::vector<std::string_view>;
  const auto locale_default = thps::ParseLauncherLocaleCli(
      Args{"--play", "argument with spaces"});
  Check(locale_default.ok && locale_default.locale == "en" &&
            locale_default.remaining_arguments ==
                Args{"--play", "argument with spaces"},
        "developer locale defaults to English without perturbing arguments");
  const auto locale_selected = thps::ParseLauncherLocaleCli(
      Args{"--profiles-root=/data/profiles", "--ui-locale=qps-ploc",
           "--profile=Deck", "tail"});
  Check(locale_selected.ok && locale_selected.locale == "qps-ploc" &&
            locale_selected.remaining_arguments ==
                Args{"--profiles-root=/data/profiles", "--profile=Deck", "tail"},
        "one pre-boundary developer locale is consumed in place");
  for (const Args args : {Args{"--ui-locale=qps-ploc", "--ui-locale=qps-plocm"},
                          Args{"--ui-locale=fr"}, Args{"--ui-locale="},
                          Args{"--ui-locale", "qps-ploc"}}) {
    Check(!thps::ParseLauncherLocaleCli(args).ok,
          "duplicate, invalid, empty, and split developer locales fail closed");
  }
  const auto locale_boundary = thps::ParseLauncherLocaleCli(
      Args{"--ui-locale=qps-plocm", "before", "--",
           "--ui-locale=fr", "after α"});
  Check(locale_boundary.ok && locale_boundary.locale == "qps-plocm" &&
            locale_boundary.remaining_arguments ==
                Args{"before", "--", "--ui-locale=fr", "after α"},
        "post-boundary locale spelling is forwarded byte-for-byte and in order");
  const auto locale_profile_boundary = thps::ParseProfileCli(
      locale_boundary.remaining_arguments, "/opt/p8");
  Check(locale_profile_boundary.ok && locale_profile_boundary.child_arguments ==
            std::vector<std::string>{"before", "--ui-locale=fr", "after α"},
        "production locale filter preserves the profile parser boundary and child order");

  const auto legacy = thps::ParseProfileCli(Args{"--play", "--unrelated"}, "/opt/p8");
  Check(legacy.ok && legacy.wants_play, "play and legacy arguments parse");
  Check(legacy.paths.profiles_root.empty(), "legacy parsing does not invent a profile root");
  Check(legacy.child_arguments == std::vector<std::string>{"--unrelated"},
        "unknown arguments remain available to the game");

  const auto show_profiles = thps::ParseProfileCli(
      Args{"--show-profiles", "--game-root=/media/game",
           "--profiles-root=/data/profiles", "--profile=Deck"}, "/opt/p8");
  Check(show_profiles.ok && show_profiles.show_profiles &&
            !show_profiles.wants_play,
        "show-profiles consumes one explicit complete-root startup request");
  for (const Args args : {
           Args{"--show-profiles"},
           Args{"--show-profiles=true"},
           Args{"--show-profiles", "--game-root=/game",
                "--profiles-root=/profiles"},
           Args{"--show-profiles", "--game-root=/game",
                "--profiles-root=/profiles", "--profile=Deck", "--play"},
           Args{"--show-profiles", "--show-profiles", "--game-root=/game",
                "--profiles-root=/profiles", "--profile=Deck"}}) {
    Check(!thps::ParseProfileCli(args, "/opt/p8").ok,
          "show-profiles rejects incomplete, conflicting, and duplicate authority");
  }
  const auto child_show_profiles = thps::ParseProfileCli(
      Args{"--", "--show-profiles"}, "/opt/p8");
  Check(child_show_profiles.ok && !child_show_profiles.show_profiles &&
            child_show_profiles.child_arguments ==
                std::vector<std::string>{"--show-profiles"},
        "post-boundary show-profiles remains an exact child argument");

  const auto explicit_profile = thps::ParseProfileCli(
      Args{"--game-root=/media/game", "--profiles-root=/data/profiles",
           "--profile=Deck: Run"}, "/opt/p8");
  Check(explicit_profile.ok, "explicit roots parse");
  const auto resolved = thps::ResolveProfilePaths(explicit_profile.paths);
  Check(resolved.game_root() == "/media/game", "game root reaches resolver");
  Check(resolved.profile_root() == "/data/profiles/Deck_ Run",
        "profile name is sanitized by the canonical resolver");
  Check(resolved.has_explicit_profile_root(), "explicit provenance survives resolution");
  Check(resolved.runtime_user_data_root() == resolved.profile_root() &&
            resolved.runtime_user_data_root().filename() != "saves",
        "runtime storage uses the profile root without a fake saves subdirectory");
  const auto legacy_launch_paths = thps::MakeProfileLaunchPaths(
      thps::ResolveProfilePaths({.program_root = "/opt/p8"}),
      "/opt/p8/thps_p8_launch");
  Check(legacy_launch_paths.user_data_root.empty(),
        "legacy handoff leaves the unknown ReXGlue runtime root unresolved");

  const auto adoption = thps::ParseProfileCli(
      Args{"--profiles-root=/data/profiles", "--profile=default",
           "--adopt-launcher-root=/data/launcher",
           "--adopt-user-data-root=/home/deck/.local/share/thps_p8",
           "--migrate-profile-only"}, "/opt/p8");
  Check(adoption.ok && adoption.migration_only &&
            adoption.adopt_launcher_root == "/data/launcher" &&
            adoption.adopt_user_data_root == "/home/deck/.local/share/thps_p8",
        "exact absolute adoption roots reach migration-only mode");

  // The AppImage: a read-only program folder keeps config/install.toml in the
  // user data, and adds the folder holding the .AppImage file to the disc scan.
  const auto appimage = thps::ParseProfileCli(
      Args{"--game-root=/home/deck/.local/opt/thps-p8/game",
           "--profiles-root=/home/deck/.local/share/project8native/profiles",
           "--install-metadata-root=/home/deck/.local/share/project8native",
           "--disc-search-dir=/home/deck/Applications"}, "/tmp/.mount_Proj1");
  Check(appimage.ok && appimage.disc_search_dir == "/home/deck/Applications" &&
            appimage.child_arguments.empty(),
        "install metadata root and disc search folder parse");
  const auto appimage_paths = thps::ResolveProfilePaths(appimage.paths);
  Check(appimage_paths.install_metadata_root() == "/home/deck/.local/share/project8native" &&
            appimage_paths.program_root() == "/tmp/.mount_Proj1",
        "install.toml moves out of the program folder; the program root stays");
  Check(thps::ResolveProfilePaths({.program_root = "/opt/p8"}).install_metadata_root() == "/opt/p8",
        "without the flag install.toml stays beside the program");
  for (const Args args : {Args{"--install-metadata-root"}, Args{"--disc-search-dir"},
                          Args{"--install-metadata-root=relative"},
                          Args{"--disc-search-dir=relative"},
                          Args{"--install-metadata-root=/a", "--install-metadata-root=/b"},
                          Args{"--disc-search-dir=/a", "--disc-search-dir=/b"}}) {
    Check(!thps::ParseProfileCli(args, "/opt/p8").ok,
          "install metadata root and disc search folder: one absolute = value each");
  }

  const auto portable = thps::ParseProfileCli(Args{"--portable", "--", "--portable"}, "/opt/p8");
  Check(portable.ok && portable.portable_layout && portable.child_arguments.size() == 1 &&
            portable.child_arguments[0] == "--portable",
        "--portable before the separator selects the legacy layout; after it, it is the game's");
  Check(!thps::ParseProfileCli(Args{"--portable", "--profiles-root=/data/p"}, "/opt/p8").ok,
        "--portable and an explicit profiles root conflict");
  Check(!thps::ParseProfileCli(Args{"--play"}, "/opt/p8").portable_layout,
        "the default is not portable");

  const auto boundary = thps::ParseProfileCli(
      Args{"--profiles-root=/data/Profiles α", "--profile=Deck β", "--",
           "--profile=belongs to game", "argument with spaces"}, "/opt/p8");
  Check(boundary.ok && boundary.paths.profiles_root == "/data/Profiles α" &&
            boundary.paths.profile_name == "Deck β",
        "spaces and non-ASCII bytes survive root parsing");
  Check(boundary.child_arguments ==
            std::vector<std::string>{"--profile=belongs to game", "argument with spaces"},
        "bare separator stops launcher-owned parsing");

  for (const Args args : {Args{"--game-root=a", "--game-root=b"},
                          Args{"--profiles-root=a", "--profiles-root=b"},
                          Args{"--profile=a", "--profile=b"},
                          Args{"--game-root="}, Args{"--profiles-root="},
                          Args{"--profile="}, Args{"--profile=named"}}) {
    Check(!thps::ParseProfileCli(args, "/opt/p8").ok,
          "duplicate, empty, and unrooted profile selections fail closed");
  }
  for (const Args args : {Args{"--game-root"}, Args{"--profiles-root"},
                          Args{"--profile"}, Args{"--adopt-launcher-root"},
                          Args{"--adopt-user-data-root"}}) {
    Check(!thps::ParseProfileCli(args, "/opt/p8").ok,
          "launcher root options require exact equals-form values");
  }
  for (const Args args : {Args{"--game-root=."}, Args{"--game-root=../game"},
                          Args{"--profiles-root=."},
                          Args{"--profiles-root=../profiles"},
                          Args{"--profiles-root=/p", "--adopt-launcher-root=relative"},
                          Args{"--profiles-root=/p", "--adopt-user-data-root=relative"}}) {
    const auto relative = thps::ParseProfileCli(args, "/opt/p8");
    Check(!relative.ok && relative.error.find("absolute path") != std::string::npos,
          "explicit authority roots reject dot-relative paths with a clear error");
  }
  for (const Args args : {
           Args{"--adopt-user-data-root=/legacy"},
           Args{"--profiles-root=/p", "--profile=named",
                "--adopt-user-data-root=/legacy"},
           Args{"--profiles-root=/p", "--profile=named",
                "--migrate-profile-only"},
           Args{"--profiles-root=/p", "--play", "--migrate-profile-only"},
           Args{"--profiles-root=/p", "--adopt-user-data-root=/a",
                "--adopt-user-data-root=/b"},
           Args{"--profiles-root=/p", "--", "--adopt-user-data-root=/child"}}) {
    const auto rejected = thps::ParseProfileCli(args, "/opt/p8");
    if (args.back() == "--adopt-user-data-root=/child") {
      Check(rejected.ok && rejected.adopt_user_data_root.empty() &&
                rejected.child_arguments.back() == "--adopt-user-data-root=/child",
            "post-boundary adoption spelling belongs to child unchanged");
    } else {
      Check(!rejected.ok, "invalid adoption scope or duplicate fails closed");
    }
  }
  Check(!thps::ParseProfileCli(
             Args{"--profiles-root=/data/profiles", "--user_data_root=/other"},
             "/opt/p8").ok,
        "explicit profile cannot be ambiguously overridden by a runtime root");
  Check(!thps::ParseProfileCli(
             Args{"--profiles-root=/data/profiles", "--", "--user_data_root", "/other"},
             "/opt/p8").ok,
        "bare separator cannot introduce an ambiguous split-form runtime root");

  for (const Args args : {
           Args{"--user_data_root=/a", "--user_data_root=/b"},
           Args{"--user_data_root", "/a", "--user_data_root", "/b"},
           Args{"--user_data_root=/a", "--user_data_root", "/b"},
           Args{"--user_data_root=/a", "--", "--user_data_root=/b"},
           Args{"--user_data_root", "/a", "--", "--user_data_root", "/b"}}) {
    Check(!thps::ParseProfileCli(args, "/opt/p8").ok,
          "joined, split, mixed, and cross-boundary runtime roots reject duplicates");
  }
  const auto atomic_split = thps::ParseProfileCli(
      Args{"--user_data_root", "--value-that-resembles-a-flag", "tail"}, "/opt/p8");
  Check(atomic_split.ok && atomic_split.child_arguments ==
                               std::vector<std::string>{"--user_data_root",
                                                        "--value-that-resembles-a-flag",
                                                        "tail"},
        "split runtime root and its value are retained atomically");
  Check(!thps::ParseProfileCli(
             Args{"--thps_backend_gpu_record=/tmp/redirect.json"},
             "/opt/p8").ok &&
            !thps::ParseProfileCli(
                 Args{"--", "--thps_backend_gpu_record", "/tmp/redirect.json"},
                 "/opt/p8").ok,
        "child arguments cannot redirect the launcher-owned support destination");

  const auto handoff_request = thps::ParseProfileCli(
      Args{"--game-root=/media/Game Data", "--profiles-root=/data/Profiles",
           "--profile=Deck α", "--resolution=720p", "argument with spaces"},
      "/opt/p8");
  const auto handoff_paths = thps::ResolveProfilePaths(handoff_request.paths);
  const auto launch_paths =
      thps::MakeProfileLaunchPaths(handoff_paths, "/opt/p8/thps_p8_launch");
  Check(launch_paths.user_data_root == handoff_paths.runtime_user_data_root() &&
            launch_paths.breadcrumb == handoff_paths.launch_breadcrumb() &&
            launch_paths.backend_gpu_record ==
                handoff_paths.runtime_graphics_record(),
        "handoff consumes the resolved runtime and support-record contracts");
  const auto handoff = thps::AppendChildArguments(
      thps::RenderArgv(launch_paths, thps::Settings{}),
      handoff_request.child_arguments);
  Check(handoff.size() > 8 && handoff[0] == "/opt/p8/thps_p8_launch" &&
            handoff[1] == "--game_data_root=/media/Game Data" &&
            handoff[2] == "--user_data_root=/data/Profiles/Deck α" &&
            handoff[5] == "--launcher-breadcrumb=/data/Profiles/Deck α/logs/last_launch.json" &&
            handoff[6] == "--thps_backend_gpu_record=/data/Profiles/Deck α/logs/backend_gpu.json" &&
            handoff[handoff.size() - 3] == "--" &&
            handoff[handoff.size() - 2] == "--resolution=720p" &&
            handoff.back() == "argument with spaces",
        "parse, resolve, render, and supervisor separation form one exact handoff");

  const auto default_request = thps::ParseProfileCli({}, "/opt/p8");
  const auto default_paths = thps::ResolveProfilePaths(default_request.paths);
  const auto default_launch = thps::MakeProfileLaunchPaths(
      default_paths, "/opt/p8/thps_p8_launch");
  const auto default_argv = thps::RenderArgv(default_launch, thps::Settings{});
  Check(default_launch.user_data_root.empty() &&
            default_launch.backend_gpu_record ==
                "/opt/p8/logs/backend_gpu.json" &&
            std::find(default_argv.begin(), default_argv.end(),
                      "--thps_backend_gpu_record=/opt/p8/logs/backend_gpu.json") !=
                default_argv.end(),
        "legacy profile keeps save authority untouched while routing the fixed support record");

  const auto return_arguments = thps::BuildProfileReturnArguments(
      handoff_request, handoff_paths, "/opt/p8/thps_p8_gui", "qps-ploc");
  const std::vector<std::string> expected_return_arguments = {
      "--launcher-profile-gui=/opt/p8/thps_p8_gui",
      "--launcher-profile-game-root=/media/Game Data",
      "--launcher-profiles-root=/data/Profiles",
      "--launcher-profile=Deck α",
      "--launcher-ui-locale=qps-ploc",
      "--launcher-profile-child-arg=--resolution=720p",
      "--launcher-profile-child-arg=argument with spaces"};
  Check(return_arguments.ok() &&
            return_arguments.arguments == expected_return_arguments,
        "complete authority produces the supervisor's exact semantic return fields");
  const auto trailing_root_request = thps::ParseProfileCli(
      Args{"--game-root=/media/Game Data", "--profiles-root=/data/Profiles",
           "--profile=Deck"},
      "/opt/p8/");
  const auto trailing_root_paths =
      thps::ResolveProfilePaths(trailing_root_request.paths);
  Check(thps::BuildProfileReturnArguments(
            trailing_root_request, trailing_root_paths,
            "/opt/p8/thps_p8_gui", "en").ok(),
        "a trailing program-root separator preserves return authority");
  Check(!thps::BuildProfileReturnArguments(
             handoff_request, handoff_paths, "/other/thps_p8_gui", "en").ok() &&
            !thps::BuildProfileReturnArguments(
             handoff_request, handoff_paths, "/opt/p8/thps_p8_gui",
             "qps-plocm").ok(),
        "displaced GUI and unsupported return locale fail closed");

  TempDirectory install;
  const auto external = thps::ResolveProfilePaths(
      {.program_root = install.path / "portable",
       .game_root = install.path / "external-game"});
  Touch(external.install_metadata_root() / "config" / "install.toml");
  Touch(external.game_root() / "default.xex");
  Check(thps::HasInstalledGame(external),
        "external selected game passes when portable game is absent");
  std::filesystem::remove(external.game_root() / "default.xex");
  Touch(external.program_root() / "game" / "default.xex");
  Check(!thps::HasInstalledGame(external),
        "portable game cannot satisfy a missing selected external game");

  const std::string request(64, 'a');
  const std::string request_option = "--prepared-shader-request=" + request;
  const std::string store_option = "--prepared-shader-store=/private/Shader Store";
  const auto prepared = thps::ParseProfileCli(
      Args{store_option, request_option, "--play", "--", "--resolution=720p",
           "--gpu_shader_pack_missing_capture_dir=/private/misses"}, "/opt/p8");
  Check(prepared.ok && prepared.wants_play && prepared.prepared_shaders.configured() &&
            prepared.prepared_shaders.store == "/private/Shader Store" &&
            prepared.prepared_shaders.request == request &&
            prepared.child_arguments.size() == 2,
        "explicit prepared pair is GUI-owned; independent capture diagnostic stays a child option");
  const std::vector<std::string> base = {"/opt/p8/thps_p8_launch", "--vsync=false",
                                         "--", "--resolution=720p"};
  const auto selected = thps::ApplyPreparedShaderSelection(base, prepared.prepared_shaders);
  Check(selected == std::vector<std::string>{"/opt/p8/thps_p8_launch",
          "--launcher-shader-store=/private/Shader Store", "--launcher-shader-request=" + request,
          "--vsync=false", "--", "--resolution=720p"},
        "native pair precedes separator without altering any game flag or preset");
  Check(thps::ApplyPreparedShaderSelection(base, {}) == base &&
            thps::ApplyPreparedShaderSelection({}, prepared.prepared_shaders).empty(),
        "unconfigured argv unchanged and missing executable refused");
  for (const Args args : {Args{store_option}, Args{request_option},
           Args{store_option, request_option, store_option},
           Args{store_option, request_option, request_option},
           Args{"--prepared-shader-store", request_option},
           Args{store_option, "--prepared-shader-request"},
           Args{"--no-prepared-shader-store=/private/store", request_option},
           Args{"--", store_option, request_option},
           Args{store_option, request_option, "--", "--"},
           Args{store_option, request_option, "--profiles-root=/profiles", "--migrate-profile-only"},
           Args{store_option, request_option, "--profiles-root=/profiles", "--adopt-launcher-root=/old"},
           Args{store_option, request_option, "--game-root=/game", "--profiles-root=/profiles",
                "--profile=default", "--show-profiles"}}) {
    Check(!thps::ParseProfileCli(args, "/opt/p8").ok,
          "prepared pair rejects incomplete, duplicate, malformed, misplaced and profile-transition authority");
  }
  for (const std::string path : std::vector<std::string>{"", "relative", "/", "/private/", "/private/./store",
                                 "/private/../store", "/private//store", std::string(4097, 'x'),
                                 std::string("/private/sto\0re", 15)}) {
    const std::string option = "--prepared-shader-store=" + path;
    Check(!thps::ParseProfileCli(Args{option, request_option}, "/opt/p8").ok,
          "store requires bounded canonical absolute spelling without NUL");
  }
  for (const std::string hash : std::vector<std::string>{"", std::string(63, 'a'), std::string(65, 'a'),
                                 std::string(64, 'A'), std::string(64, 'g')}) {
    const std::string option = "--prepared-shader-request=" + hash;
    Check(!thps::ParseProfileCli(Args{store_option, option}, "/opt/p8").ok,
          "request requires exact lowercase 64-hex spelling");
  }
  for (const std::string name : {"launcher-shader-store", "launcher-shader-request"}) {
    for (const std::string prefix : {"--", "--no-"}) {
      for (const std::string suffix : {"", "=value"}) {
        const std::string raw = prefix + name + suffix;
        Check(!thps::ParseProfileCli(Args{raw}, "/opt/p8").ok &&
                  !thps::ParseProfileCli(Args{"--", raw}, "/opt/p8").ok,
              "raw supervisor shader authority never becomes game passthrough");
      }
    }
  }
  for (const std::string name : {"gpu_shader_pack_strict", "gpu_shader_pack_path",
                                 "gpu_shader_pack_sha256", "gpu_shader_pack_sdk_identity",
                                 "async_shader_compilation"}) {
    for (const std::string prefix : {"--", "--no-"}) {
      for (const std::string suffix : {"", "=false"}) {
        const std::string raw = prefix + name + suffix;
        Check(!thps::ParseProfileCli(Args{store_option, request_option, raw}, "/opt/p8").ok &&
                  !thps::ParseProfileCli(Args{store_option, request_option, "--", raw}, "/opt/p8").ok,
              "prepared authority rejects controlled child cvars on either side of separator");
        Check(thps::ApplyPreparedShaderSelection({"launcher", raw}, prepared.prepared_shaders).empty(),
              "composition independently refuses controlled flags");
        Check(thps::ParseProfileCli(Args{raw}, "/opt/p8").ok,
              "unconfigured game cvar passthrough is preserved");
      }
    }
  }
  auto return_prepared = handoff_request;
  return_prepared.prepared_shaders = prepared.prepared_shaders;
  Check(!thps::BuildProfileReturnArguments(return_prepared, handoff_paths,
                                           "/opt/p8/thps_p8_gui", "en").ok(),
        "prepared authority cannot silently disappear from profile-return reconstruction");
  for (int preset : {-1, 0, 1}) {
    thps::Settings settings;
    settings.performance = preset;
    const auto ordinary = thps::RenderArgv(default_launch, settings);
    auto with_selection = thps::ApplyPreparedShaderSelection(ordinary, prepared.prepared_shaders);
    Check(with_selection.size() == ordinary.size() + 2,
          "each existing preset admits only the additional supervisor pair");
    if (with_selection.size() == ordinary.size() + 2) {
      with_selection.erase(with_selection.begin() + 1, with_selection.begin() + 3);
      Check(with_selection == ordinary, "prepared launch leaves preset-rendered argv byte-identical");
    }
  }
  const std::string recipe_option = "--prepare-shader-recipe=/private/Recipe α.json";
  const std::string recipe_hash_option = "--prepare-shader-sha256=" + std::string(64, 'b');
  const std::string work_option = "--prepare-shader-work=/private/New Work α";
  const Args preparation_args{store_option, request_option, recipe_option, recipe_hash_option, work_option};
  auto explicit_preparation_args = preparation_args;
  explicit_preparation_args.push_back("--play");
  const auto preparation = thps::ParseProfileCli(explicit_preparation_args, "/opt/p8");
  Check(preparation.ok && preparation.wants_play && preparation.shader_preparation.configured() &&
            preparation.shader_preparation.recipe == "/private/Recipe α.json" &&
            preparation.shader_preparation.recipe_sha256 == std::string(64, 'b') &&
            preparation.shader_preparation.work == "/private/New Work α" &&
            preparation.child_arguments.empty(),
        "explicit three-field recipe plus selection pair parses as unapproved GUI session authority");
  Check(!prepared.shader_preparation.configured() && !legacy.shader_preparation.configured(),
        "legacy and selection-only parsing never invent preparation authority");
  Check(thps::ApplyPreparedShaderSelection(base, preparation.prepared_shaders) == selected,
        "CLI composition remains selection-only: preparation requires separate interactive session approval");
  for (std::size_t i = 0; i < preparation_args.size(); ++i) {
    auto missing = preparation_args;
    missing.erase(missing.begin() + i);
    Check(!thps::ParseProfileCli(missing, "/opt/p8").ok,
          "every preparation or paired-selection field is required");
    auto duplicate = preparation_args;
    duplicate.push_back(preparation_args[i]);
    Check(!thps::ParseProfileCli(duplicate, "/opt/p8").ok,
          "duplicate preparation and selection fields fail closed");
  }
  for (const std::string raw : {"--prepare-shader-recipe", "--prepare-shader-sha256",
           "--prepare-shader-work", "--prepare-shader-trust", "--prepare-shader-trust=true",
           "--no-prepare-shader-work=/private/new", "--prepare-shader-unknown=1",
           "--prepare-shaders-recipe=/private/typo"}) {
    Check(!thps::ParseProfileCli(Args{raw}, "/opt/p8").ok &&
              !thps::ParseProfileCli(Args{"--", raw}, "/opt/p8").ok,
          "closed GUI preparation family rejects typos, negation, split values and trust flags everywhere");
    Check(thps::ApplyPreparedShaderSelection({"launcher", "--", raw}, prepared.prepared_shaders).empty(),
          "selection composer independently refuses injected GUI preparation authority");
  }
  for (const std::string raw : {"--launcher-shader-prepare", "--launcher-shader-prepare-recipe=/recipe",
           "--launcher-shader-prepare-sha256=bad", "--launcher-shader-prepare-work=/work",
           "--launcher-shader-prepare-trust", "--no-launcher-shader-prepare-trust",
           "--launcher-shader-prepare-unknown=x"}) {
    Check(!thps::ParseProfileCli(Args{raw}, "/opt/p8").ok &&
              !thps::ParseProfileCli(Args{"--", raw}, "/opt/p8").ok,
          "raw supervisor preparation is never authorized by GUI passthrough");
    Check(thps::ApplyPreparedShaderSelection({"launcher", raw}, prepared.prepared_shaders).empty(),
          "selection composer cannot carry caller-supplied native preparation trust");
  }
  for (const std::string path : std::vector<std::string>{"", "relative", "/", "/private/", "/private/./new",
           "/private/../new", "/private//new", std::string(4097, 'x'), std::string("/private/ne\0w", 13)}) {
    for (std::size_t i : {std::size_t{2}, std::size_t{4}}) {
      const std::string option = std::string(i == 2 ? "--prepare-shader-recipe=" : "--prepare-shader-work=") + path;
      auto invalid = preparation_args; invalid[i] = option;
      Check(!thps::ParseProfileCli(invalid, "/opt/p8").ok,
            "recipe/work authority requires bounded canonical absolute paths without NUL");
    }
  }
  for (const std::string hash : {std::string{}, std::string(63, 'b'), std::string(65, 'b'),
                                 std::string(64, 'B'), std::string(64, 'z')}) {
    const std::string option = "--prepare-shader-sha256=" + hash;
    auto invalid = preparation_args; invalid[3] = option;
    Check(!thps::ParseProfileCli(invalid, "/opt/p8").ok, "recipe SHA256 is exact lowercase 64-hex");
  }
  auto misplaced = preparation_args; misplaced.insert(misplaced.begin(), "--");
  Check(!thps::ParseProfileCli(misplaced, "/opt/p8").ok,
        "complete preparation authority cannot move behind the delimiter");
  for (const Args tail : {Args{"--profiles-root=/profiles", "--profile=default", "--show-profiles", "--game-root=/game"},
                          Args{"--profiles-root=/profiles", "--migrate-profile-only"},
                          Args{"--profiles-root=/profiles", "--adopt-launcher-root=/old"},
                          Args{"--", "--async_shader_compilation=true"}, Args{"--", "--"}}) {
    auto invalid = preparation_args; invalid.insert(invalid.end(), tail.begin(), tail.end());
    Check(!thps::ParseProfileCli(invalid, "/opt/p8").ok,
          "preparation retains all selection migration/profile/controlled-cvar guards");
  }
  auto preparation_only_return = handoff_request;
  preparation_only_return.shader_preparation = preparation.shader_preparation;
  Check(!thps::BuildProfileReturnArguments(preparation_only_return, handoff_paths,
                                           "/opt/p8/thps_p8_gui", "en").ok(),
        "even programmatic preparation without a selection cannot escape through profile return");
  return failures == 0 ? 0 : 1;
}
