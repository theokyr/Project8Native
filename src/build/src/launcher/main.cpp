// thps_p8_launch - the port's launcher.
//
//   thps_p8_launch [launcher options] [--] [game arguments...]
//
// Runs the game as a CHILD process, waits for it however it ends, and reclaims
// what its own teardown could not. Everything it does not recognise is passed
// straight through, so it is a drop-in prefix for any existing command:
//
//   thps_p8_launch --game_data_root=/path --monitor=2 --gpu_plugin=xenos
//   thps_p8_launch --sweep-only            # reclaim and exit, run nothing
//   thps_p8_launch --check                 # report stale state, change nothing
//
// Launcher options are prefixed `--launcher-` where they could be confused with
// a game cvar, and arguments after a bare `--` are passed through untouched.
// Exception: the reserved --launcher-capture* family selects an isolated
// operation and rejects mixed player arguments, even behind the separator.
//
//   --sweep-only            reclaim orphaned segments and exit
//   --check                 report stale processes and segments, change nothing
//   --no-sweep              do not reclaim after the child exits
//   --force                 start even if an instance is already running
//   --json                  with --check only: the same facts on stdout as JSON
//   --launcher-breadcrumb=P record how the run ended to P, for the GUI
//   --launcher-game=PATH    game binary (default: `thps_p8` beside this one)
//   --launcher-help         this text
//
// ------------------------------------------------------------------- why
//
// Cleanup belongs in a parent process, not in the game. The runtime frees its
// guest-memory segment on a clean teardown, but the teardown mostly does not
// run - a hard exit on window close, an _exit(0) in the signal handler, and
// SIGKILL or a crash skipping everything. No in-process handler survives
// SIGKILL; a parent does. Measured before this existed: 35 orphans holding
// 13 GiB of a 16 GiB /dev/shm, after which the next launch died on SIGBUS.
//
// Cleanup runs on the child's DESTRUCTION, not on the next launch. The startup
// preflight is the backstop for the one case that cannot cover: this launcher
// being killed alongside its game, leaving nobody to reap. It reports what it
// finds - orphaned games whose launcher is gone, launchers stalled with no
// child, zombies nobody reaped, leftover segments - and refuses to start on top
// of a live instance rather than black-screening against it.
//
// This is also the seam the shipping launcher grows from: first-run dump path
// and extraction, then settings. Deliberately CLI-only for now - the
// pass-through and process-lifetime behaviour is what everything else sits on,
// so it is worth having correct and boring first.

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "platform.h"
#include "profile_catalog.h"
#include "profile_paths.h"
#include "program_version.h"
#include "runtime_launch_settings.h"
#include "settings_store.h"
#include "shader_selection.h"
#include "stage_arguments.h"
#include "native_translation_set.h"
#include "native_pipeline_cook.h"
#include "shader_profile_capture.h"
#include "shader_prelaunch_prepare.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

#if defined(_WIN32)
constexpr const char* kDefaultGameName = "thps_p8.exe";
constexpr const char* kLauncherName = "thps_p8_launch.exe";
constexpr char kPathSep = '\\';
#else
constexpr const char* kDefaultGameName = "thps_p8";
// make_stage.sh keeps the binary as thps_p8_real behind a `thps_p8` shell wrapper whose one job
// is `ulimit -c 0`. Supervising the wrapper leaves the running game named thps_p8_real, so the
// instance check and the segment sweep (both by /proc comm) would not see it: a second launch
// would sweep a live game's guest memory. A stage that has the real binary is supervised through
// it directly, and the child takes the wrapper's no-core limit here.
constexpr const char* kStageRealGameName = "thps_p8_real";
constexpr const char* kLauncherName = "thps_p8_launch";
constexpr char kPathSep = '/';
#endif

// The shm names the runtime creates. Policy lives here; platform.h holds only
// the mechanism.
constexpr const char* kShmPrefix = "xenia_memory_";
constexpr const char* kRestartTicketEnv = "THPS_P8_RESTART_TICKET";
constexpr const char* kRestartNonceEnv = "THPS_P8_RESTART_NONCE";
constexpr const char* kProfileHandoffEnv = "THPS_P8_PROFILE_HANDOFF";
constexpr const char* kEffectivePerformanceEnv =
    "THPS_P8_EFFECTIVE_PERFORMANCE_PRESET";
constexpr const char* kEffectiveDisplayWindowSizeEnv =
    "THPS_P8_CURRENT_RUN_DISPLAY_WINDOW_SIZE";
constexpr const char* kEffectiveDisplayMonitorEnv =
    "THPS_P8_CURRENT_RUN_DISPLAY_MONITOR";
constexpr const char* kEffectiveDisplayModeEnv =
    "THPS_P8_CURRENT_RUN_DISPLAY_MODE";
constexpr const char* kEffectiveDisplayDefault = "default";
constexpr const char* kLegacyRestartTicketMagic = "thps-p8-restart-v1\n";
constexpr const char* kRequestTicketMagic = "thps-p8-request-v2\n";

#if defined(_WIN32)
volatile LONG g_shutdown_requested = 0;
BOOL WINAPI ObserveConsoleShutdown(DWORD event) {
  if (event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT ||
      event == CTRL_CLOSE_EVENT || event == CTRL_LOGOFF_EVENT ||
      event == CTRL_SHUTDOWN_EVENT) {
    InterlockedExchange(&g_shutdown_requested, 1);
    // Ctrl+C/Break is delivered to the child independently. Keep the
    // supervisor alive to reap it and finish cleanup.
    return event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT;
  }
  return FALSE;
}
#endif

struct Options {
  bool sweep_only = false;
  bool check_only = false;
  bool sweep_after = true;
  bool force = false;
  bool help = false;
  bool json = false;
  std::string breadcrumb;
  std::string game;
  std::vector<std::string> child_args;
  std::string profile_gui;
  std::string profile_game_root;
  std::string profiles_root;
  std::string profile_name;
  std::string profile_locale;
  std::vector<std::string> profile_child_args;
  bool profile_authority_seen = false;
  std::string shader_store;
  std::string shader_request;
  bool shader_selection_seen = false;
  std::string shader_prepare_recipe;
  std::string shader_prepare_sha256;
  std::string shader_prepare_work;
  bool shader_prepare_seen = false;
  bool shader_prepare_trust = false;
  bool invalid = false;
};

// A separate operation, never a variant of player launch. Reserve this option
// family even behind -- so malformed/incomplete capture authority cannot fall
// through into the ordinary child, restart, prepared-store or sweep paths.
struct ProfileCaptureOptions {
  bool seen = false;
  bool valid = false;
  std::filesystem::path request;
  std::string request_sha256;
  std::filesystem::path output;
  unsigned timeout_seconds = 0;
  bool trust_immutable_bundle = false;
};

bool IsCaptureOptionFamily(std::string_view argument) {
  return argument.starts_with("--launcher-capture") ||
         argument.starts_with("--no-launcher-capture");
}

bool IsShaderPrepareOptionFamily(std::string_view argument) {
  return argument.starts_with("--launcher-shader-prepare") ||
         argument.starts_with("--no-launcher-shader-prepare");
}

bool CanonicalShaderHash(std::string_view value) {
  if (value.size() != 64) return false;
  for (char c : value)
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  return true;
}

bool CanonicalCapturePath(std::string_view value) {
  if (value.empty() || value.size() > 4096 ||
      value.find('\0') != std::string_view::npos) return false;
  const std::filesystem::path path(value);
  if (!path.is_absolute() || path == path.root_path() || path.filename().empty() ||
      path.lexically_normal().string() != value) return false;
  for (const auto& component : path) {
    if (component == "." || component == "..") return false;
  }
  return true;
}

ProfileCaptureOptions ParseProfileCaptureArgs(int argc, char** argv) noexcept {
  ProfileCaptureOptions result;
  try {
    for (int i = 1; i < argc; ++i) {
      if (IsCaptureOptionFamily(argv[i])) result.seen = true;
    }
    if (!result.seen) return result;
    bool operation = false, request = false, hash = false;
    bool output = false, timeout = false, consent = false;
    for (int i = 1; i < argc; ++i) {
      const std::string_view argument(argv[i]);
      constexpr std::string_view request_prefix = "--launcher-capture-request=";
      constexpr std::string_view hash_prefix = "--launcher-capture-request-sha256=";
      constexpr std::string_view output_prefix = "--launcher-capture-output=";
      constexpr std::string_view timeout_prefix = "--launcher-capture-timeout=";
      if (argument == "--launcher-capture-shader-profile" && !operation) {
        operation = true;
      } else if (argument == "--launcher-capture-trust-immutable-bundle" && !consent) {
        consent = true;
      } else if (argument.starts_with(request_prefix) && !request) {
        const auto value = argument.substr(request_prefix.size());
        if (!CanonicalCapturePath(value)) return result;
        request = true;
        result.request = value;
      } else if (argument.starts_with(hash_prefix) && !hash) {
        const auto value = argument.substr(hash_prefix.size());
        if (value.size() != 64) return result;
        for (char c : value) {
          if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return result;
        }
        hash = true;
        result.request_sha256 = value;
      } else if (argument.starts_with(output_prefix) && !output) {
        const auto value = argument.substr(output_prefix.size());
        if (!CanonicalCapturePath(value)) return result;
        output = true;
        result.output = value;
      } else if (argument.starts_with(timeout_prefix) && !timeout) {
        const auto value = argument.substr(timeout_prefix.size());
        if (value.empty() || value.size() > 3 || value.front() == '0') return result;
        unsigned seconds = 0;
        for (char c : value) {
          if (c < '0' || c > '9') return result;
          seconds = seconds * 10 + static_cast<unsigned>(c - '0');
        }
        if (seconds < 1 || seconds > 120) return result;
        timeout = true;
        result.timeout_seconds = seconds;
      } else {
        return result;  // Includes every player option, delimiter and duplicate.
      }
    }
    result.valid = operation && request && hash && output && timeout && consent;
    result.trust_immutable_bundle = consent;
  } catch (...) {
    result.valid = false;
  }
  return result;
}

enum class RequestKind { RestartGame, OpenProfiles };

bool TakeUniqueOption(std::string_view argument, std::string_view prefix,
                      std::string* destination, bool* seen) {
  if (!argument.starts_with(prefix)) return false;
  if (*seen || argument.size() == prefix.size()) return false;
  *seen = true;
  *destination = std::string(argument.substr(prefix.size()));
  return true;
}

std::string DirectoryOf(const std::string& path) {
  const std::size_t slash = path.find_last_of("/\\");
  return slash == std::string::npos ? std::string(".") : path.substr(0, slash);
}

std::string BaseNameOf(const std::string& path) {
  const std::size_t slash = path.find_last_of("/\\");
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

Options ParseArgs(int argc, char** argv) {
  Options options;
  bool passthrough = false;
  bool saw_profile_gui = false, saw_profile_game_root = false;
  bool saw_profiles_root = false, saw_profile_name = false;
  bool saw_profile_locale = false;
  bool saw_shader_store = false, saw_shader_request = false;
  bool saw_prepare_recipe = false, saw_prepare_hash = false, saw_prepare_work = false;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    // Only the new reserved prepare family is intercepted at every position.
    // Existing store/request and ordinary player passthrough keep their rules.
    if (IsShaderPrepareOptionFamily(arg)) {
      options.shader_prepare_seen = true;
      if (passthrough) { options.invalid = true; continue; }
      if (arg.starts_with("--launcher-shader-prepare-recipe=")) {
        if (!TakeUniqueOption(arg, "--launcher-shader-prepare-recipe=",
                              &options.shader_prepare_recipe, &saw_prepare_recipe)) options.invalid = true;
      } else if (arg.starts_with("--launcher-shader-prepare-sha256=")) {
        if (!TakeUniqueOption(arg, "--launcher-shader-prepare-sha256=",
                              &options.shader_prepare_sha256, &saw_prepare_hash)) options.invalid = true;
      } else if (arg.starts_with("--launcher-shader-prepare-work=")) {
        if (!TakeUniqueOption(arg, "--launcher-shader-prepare-work=",
                              &options.shader_prepare_work, &saw_prepare_work)) options.invalid = true;
      } else if (arg == "--launcher-shader-prepare-trust" && !options.shader_prepare_trust) {
        options.shader_prepare_trust = true;
      } else {
        options.invalid = true;
      }
      continue;
    }
    // Other arguments after a bare `--` belong to the game.
    if (passthrough) {
      options.child_args.push_back(arg);
      continue;
    }
    if (arg == "--") {
      passthrough = true;
    } else if (arg == "--sweep-only") {
      options.sweep_only = true;
    } else if (arg == "--check") {
      options.check_only = true;
    } else if (arg == "--no-sweep") {
      options.sweep_after = false;
    } else if (arg == "--force") {
      options.force = true;
    } else if (arg == "--json") {
      options.json = true;
    } else if (arg.rfind("--launcher-breadcrumb=", 0) == 0) {
      options.breadcrumb = arg.substr(std::strlen("--launcher-breadcrumb="));
    } else if (arg == "--launcher-help") {
      options.help = true;
    } else if (arg.rfind("--launcher-game=", 0) == 0) {
      options.game = arg.substr(std::strlen("--launcher-game="));
    } else if (arg.rfind("--launcher-shader-store=", 0) == 0) {
      options.shader_selection_seen = true;
      if (!TakeUniqueOption(arg, "--launcher-shader-store=", &options.shader_store,
                            &saw_shader_store)) options.invalid = true;
    } else if (arg.rfind("--launcher-shader-request=", 0) == 0) {
      options.shader_selection_seen = true;
      if (!TakeUniqueOption(arg, "--launcher-shader-request=", &options.shader_request,
                            &saw_shader_request)) options.invalid = true;
    } else if (arg.rfind("--launcher-profile-gui=", 0) == 0) {
      options.profile_authority_seen = true;
      if (!TakeUniqueOption(arg, "--launcher-profile-gui=", &options.profile_gui,
                            &saw_profile_gui)) options.invalid = true;
    } else if (arg.rfind("--launcher-profile-game-root=", 0) == 0) {
      options.profile_authority_seen = true;
      if (!TakeUniqueOption(arg, "--launcher-profile-game-root=",
                            &options.profile_game_root, &saw_profile_game_root))
        options.invalid = true;
    } else if (arg.rfind("--launcher-profiles-root=", 0) == 0) {
      options.profile_authority_seen = true;
      if (!TakeUniqueOption(arg, "--launcher-profiles-root=", &options.profiles_root,
                            &saw_profiles_root)) options.invalid = true;
    } else if (arg.rfind("--launcher-profile=", 0) == 0) {
      options.profile_authority_seen = true;
      if (!TakeUniqueOption(arg, "--launcher-profile=", &options.profile_name,
                            &saw_profile_name)) options.invalid = true;
    } else if (arg.rfind("--launcher-ui-locale=", 0) == 0) {
      options.profile_authority_seen = true;
      if (!TakeUniqueOption(arg, "--launcher-ui-locale=", &options.profile_locale,
                            &saw_profile_locale)) options.invalid = true;
    } else if (arg.rfind("--launcher-profile-child-arg=", 0) == 0) {
      options.profile_authority_seen = true;
      options.profile_child_args.emplace_back(
          arg.substr(std::strlen("--launcher-profile-child-arg=")));
    } else {
      options.child_args.push_back(arg);
    }
  }
  const bool complete_profile_authority = saw_profile_gui &&
      saw_profile_game_root && saw_profiles_root && saw_profile_name &&
      saw_profile_locale;
  if (options.profile_authority_seen && !complete_profile_authority)
    options.invalid = true;
  if (options.shader_selection_seen && !(saw_shader_store && saw_shader_request))
    options.invalid = true;
  if (options.shader_prepare_seen) {
    if (!(saw_prepare_recipe && saw_prepare_hash && saw_prepare_work && options.shader_prepare_trust &&
          saw_shader_store && saw_shader_request) ||
        !CanonicalCapturePath(options.shader_prepare_recipe) ||
        !CanonicalCapturePath(options.shader_prepare_work) ||
        !CanonicalCapturePath(options.shader_store) ||
        !CanonicalShaderHash(options.shader_prepare_sha256) ||
        !CanonicalShaderHash(options.shader_request) ||
        options.help || options.check_only || options.sweep_only || options.json ||
        options.profile_authority_seen)
      options.invalid = true;
    // A hidden/unknown selection authority must not reach the worker or player.
    // This extra restriction applies only to explicitly requested preparation.
    for (const auto& argument : options.child_args)
      if (argument.starts_with("--launcher-shader") || argument.starts_with("--no-launcher-shader"))
        options.invalid = true;
  }
  return options;
}

bool ConflictsWithShaderSelection(const std::vector<std::string>& arguments) {
  for (std::string_view argument : arguments) {
    // A second delimiter would hide appended authority from the SDK parser.
    if (argument == "--") return true;
    if (!argument.starts_with("--")) continue;
    argument.remove_prefix(2);
    argument = argument.substr(0, argument.find('='));
    if (argument.starts_with("no-")) argument.remove_prefix(3);
    if (argument == "gpu_shader_pack_strict" || argument == "gpu_shader_pack_path" ||
        argument == "gpu_shader_pack_sha256" || argument == "gpu_shader_pack_sdk_identity" ||
        argument == "async_shader_compilation") return true;
  }
  return false;
}

std::optional<std::vector<std::string>> BuildProfileReturnArgv(
    const Options& options, const std::filesystem::path& launcher_path) {
  if (!options.profile_authority_seen || options.invalid ||
      options.profile_gui.empty() ||
      options.profile_game_root.empty() || options.profiles_root.empty() ||
      options.profile_name.empty() || options.profile_locale.empty())
    return std::nullopt;
  try {
    const std::filesystem::path gui(options.profile_gui);
    const std::filesystem::path game_root(options.profile_game_root);
    const std::filesystem::path profiles_root(options.profiles_root);
    const auto normalized_launcher = launcher_path.lexically_normal();
    const auto normalized_gui = gui.lexically_normal();
    if (!gui.is_absolute() || normalized_gui != gui ||
        normalized_gui.parent_path() != normalized_launcher.parent_path() ||
        !game_root.is_absolute() || game_root.lexically_normal() != game_root ||
        !profiles_root.is_absolute() ||
        profiles_root.lexically_normal() != profiles_root ||
        !thps::IsSafeCatalogProfileLeaf(options.profile_name) ||
        (options.profile_locale != "en" &&
         options.profile_locale != "qps-ploc"))
      return std::nullopt;

    std::vector<std::string> argv = {
        normalized_gui.string(), "--gui",
        "--game-root=" + game_root.string(),
        "--profiles-root=" + profiles_root.string(),
        "--profile=" + options.profile_name,
        "--ui-locale=" + options.profile_locale,
        "--show-profiles"};
    if (!options.profile_child_args.empty()) {
      argv.emplace_back("--");
      argv.insert(argv.end(), options.profile_child_args.begin(),
                  options.profile_child_args.end());
    }
    return argv;
  } catch (...) {
    return std::nullopt;
  }
}

void PrintHelp() {
  std::printf(
      "thps_p8_launch - run the port and clean up after it.\n\n"
      "  thps_p8_launch [launcher options] [--] [game arguments...]\n\n"
      "Launcher options:\n"
      "  --sweep-only          reclaim orphaned guest-memory segments and exit\n"
      "  --check               report stale processes and segments, change nothing\n"
      "  --no-sweep            do not reclaim after the child exits\n"
      "  --force               start even if an instance is already running\n"
      "  --json                with --check only: the same facts on stdout as JSON\n"
      "  --launcher-breadcrumb=PATH  record how the run ended, for a GUI to read\n"
      "  --launcher-game=PATH  game binary (default: %s beside this one)\n"
      "  --launcher-shader-store=PATH  private prepared shader store (paired)\n"
      "  --launcher-shader-request=SHA256  expected prepared content request\n"
      "  --launcher-shader-prepare-recipe=ABS  optional pinned prelaunch cook recipe\n"
      "    requires --launcher-shader-prepare-sha256=SHA256 --launcher-shader-prepare-work=NEW_ABS\n"
      "    --launcher-shader-prepare-trust and the paired shader store/request above\n"
      "    cannot be combined with profile-return authority; start a new GUI session explicitly\n"
      "    cooks once before launch; selected authority is reopened on every restart\n"
      "  --launcher-capture-shader-profile  separate native profile capture operation\n"
      "    requires --launcher-capture-request=ABS --launcher-capture-request-sha256=SHA256\n"
      "    --launcher-capture-output=NEW_ABS --launcher-capture-timeout=1..120\n"
      "    --launcher-capture-trust-immutable-bundle; no other options or -- allowed\n"
      "  --launcher-help       this text\n\n"
      "Except the reserved --launcher-capture* operation family (at any position),\n"
      "and --launcher-shader-prepare* (also reserved behind --),\n"
      "other arguments and arguments after bare `--` pass through unchanged.\n"
      "Prepared shader mode refuses conflicting\n"
      "shader/async flags and a second delimiter; it revalidates every restart.\n",
      kDefaultGameName);
}

void ReportSweep(const launcher::platform::SweepResult& result) {
  if (!result.supported) return;  // nothing to reclaim on this OS by design
  if (!result.ran) {
    std::fprintf(stderr, "thps_p8_launch: sweeping nothing - %s\n",
                 result.declined_because.c_str());
    return;
  }
  if (result.removed > 0) {
    std::fprintf(stderr,
                 "thps_p8_launch: reclaimed %zu orphaned segment(s), %.2f GiB\n",
                 result.removed,
                 static_cast<double>(result.bytes) / (1024.0 * 1024.0 * 1024.0));
  }
  if (result.skipped > 0) {
    std::fprintf(stderr, "thps_p8_launch: skipped %zu segment(s) owned by another user\n",
                 result.skipped);
  }
}

struct RestartTicket {
  std::filesystem::path path;
  std::string nonce;
};

std::optional<std::string> FindUniqueUserDataRoot(
    const std::vector<std::string>& args) {
  std::optional<std::string> found;
  for (std::size_t i = 0; i < args.size(); ++i) {
    std::string value;
    bool matched = false;
    if (args[i].rfind("--user_data_root=", 0) == 0) {
      value = args[i].substr(std::strlen("--user_data_root="));
      matched = true;
    } else if (args[i] == "--user_data_root") {
      if (++i >= args.size() || args[i].empty() || args[i].rfind("--", 0) == 0)
        return std::nullopt;
      value = args[i];
      matched = true;
    }
    if (!matched) continue;
    if (value.empty() || found) return std::nullopt;
    found = std::move(value);
  }
  return found;
}

// Exit status of a launch the supervisor refuses because the native stage's
// per-user translated shader set is missing or invalid (first-launch translation
// plan, M5), or its pipelines are not cooked for this device (shader cooking,
// 2026-11-20). Distinct from 1 (running/orphans), 2 (bad arguments) and 127.
constexpr int kExitTranslationSetRefused = 78;

// The value of the last `--name=value` in `args`.
std::optional<std::string> LastFlagValue(const std::vector<std::string>& args,
                                         const std::string& name) {
  const std::string prefix = "--" + name + "=";
  std::optional<std::string> found;
  for (const auto& argument : args)
    if (argument.rfind(prefix, 0) == 0) found = argument.substr(prefix.size());
  return found;
}

// What the active translated set must have been made from (update-path gap U1):
// the shipped recipe and translator beside the game executable, the player's
// MaterialLibrary under --game_data_root, and the build's sdk_rev. Mirrors the
// GUI's MakeTranslationConfig (program root = the stage directory).
thps::native_translation::PreflightInstall DescribeInstallForPreflight(
    const std::filesystem::path& stage_dir, const std::vector<std::string>& child_args) {
  thps::native_translation::PreflightInstall install;
  install.recipe = stage_dir / "recipe" / "native-pair-recipe-v1.tsv";
#ifdef _WIN32
  install.translator = stage_dir / "translator" / "thps_p8_translate.exe";
#else
  install.translator = stage_dir / "translator" / "thps_p8_translate";
#endif
  if (const auto root = LastFlagValue(child_args, "game_data_root"); root && !root->empty())
    install.game_material = std::filesystem::path(*root) / "DATA" / "FXFILES" / "MaterialLibrary.bin.xen";
  thps::ProfilePathRequest request;
  request.program_root = stage_dir;
  const thps::ResolvedProfilePaths resolved = thps::ResolveProfilePaths(request);
  for (char c : resolved.program_version().sdk_rev().value_or("")) {
    const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
                    (c >= 'A' && c <= 'Z') || c == '.' || c == '-' || c == '_' || c == '+';
    install.sdk_identity.push_back(ok ? c : '_');
  }
  return install;
}

std::string RandomNonce() {
  std::random_device random;
  std::string text(32, '0');
  constexpr char hex[] = "0123456789abcdef";
  for (char& c : text) c = hex[random() & 15u];
  return text;
}

std::optional<RestartTicket> CreateRestartTicket() {
  std::error_code ec;
  const auto directory = std::filesystem::temp_directory_path(ec);
  if (ec) return std::nullopt;
  try {
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
      RestartTicket ticket{directory / ("thps-p8-restart-" + RandomNonce()), RandomNonce()};
#if defined(_WIN32)
      HANDLE file = CreateFileA(ticket.path.string().c_str(), GENERIC_WRITE, 0, nullptr,
                                CREATE_NEW,
                                FILE_ATTRIBUTE_TEMPORARY | FILE_ATTRIBUTE_HIDDEN, nullptr);
      if (file == INVALID_HANDLE_VALUE) continue;
      CloseHandle(file);
#else
      const int fd = ::open(ticket.path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
      if (fd < 0) continue;
      ::close(fd);
#endif
      return ticket;
    }
  } catch (...) {
    return std::nullopt;
  }
  return std::nullopt;
}

void RemoveRestartTicket(const RestartTicket& ticket) {
  std::error_code ignored;
  std::filesystem::remove(ticket.path, ignored);
}

std::optional<bool> EffectivePerformancePreset(
    const std::vector<std::string>& args) {
  const auto& flags = thps::RuntimePerformanceFlags();
  std::vector<bool> seen(flags.size(), false);
  bool any_managed = false;
  bool exact = true;
  for (const auto& arg : args) {
    for (std::size_t i = 0; i < flags.size(); ++i) {
      const auto& [name, value] = flags[i];
      const std::string prefix = "--" + name + "=";
      if (arg.rfind(prefix, 0) != 0) continue;
      any_managed = true;
      if (seen[i] || arg != prefix + value) exact = false;
      seen[i] = true;
      break;
    }
  }
  if (!any_managed) return false;
  for (const bool present : seen) exact = exact && present;
  if (!exact) return std::nullopt;
  return true;
}

struct EffectiveDisplayWitness {
  std::string window_size = kEffectiveDisplayDefault;
  std::string monitor = kEffectiveDisplayDefault;
  std::string mode = kEffectiveDisplayDefault;
};

std::optional<std::string> UniqueArgumentValue(
    const std::vector<std::string>& args, std::string_view name,
    bool* present) {
  const std::string bare = "--" + std::string(name);
  const std::string prefix = bare + "=";
  std::optional<std::string> value;
  *present = false;
  for (const auto& arg : args) {
    if (arg == bare) return std::nullopt;
    if (arg.rfind(prefix, 0) != 0) continue;
    if (*present) return std::nullopt;
    *present = true;
    value = arg.substr(prefix.size());
  }
  return value;
}

std::optional<EffectiveDisplayWitness> EffectiveDisplay(
    const std::vector<std::string>& args) {
  EffectiveDisplayWitness witness;
  bool resolution_present = false;
  bool window_width_present = false;
  bool window_height_present = false;
  bool video_width_present = false;
  bool video_height_present = false;
  bool monitor_present = false;
  bool mode_present = false;
  const auto resolution =
      UniqueArgumentValue(args, "resolution", &resolution_present);
  const auto window_width =
      UniqueArgumentValue(args, "window_width", &window_width_present);
  const auto window_height =
      UniqueArgumentValue(args, "window_height", &window_height_present);
  const auto video_width =
      UniqueArgumentValue(args, "video_mode_width", &video_width_present);
  const auto video_height =
      UniqueArgumentValue(args, "video_mode_height", &video_height_present);
  const auto monitor = UniqueArgumentValue(args, "monitor", &monitor_present);
  const auto mode = UniqueArgumentValue(args, "fullscreen", &mode_present);

  const bool any_explicit_size = window_width_present || window_height_present ||
                                 video_width_present || video_height_present;
  if ((resolution_present && !resolution) ||
      (window_width_present && !window_width) ||
      (window_height_present && !window_height) ||
      (video_width_present && !video_width) ||
      (video_height_present && !video_height) ||
      (monitor_present && !monitor) || (mode_present && !mode) ||
      (resolution_present && any_explicit_size))
    return std::nullopt;

  if (resolution_present) {
    bool canonical = false;
    for (const auto& choice : thps::RuntimeResolutionChoices()) {
      int ignored_width = 0;
      int ignored_height = 0;
      canonical = canonical ||
                  (!choice.empty() &&
                   !thps::IsExplicitRuntimeMode(
                       choice, &ignored_width, &ignored_height) &&
                   choice == *resolution);
    }
    if (!canonical) return std::nullopt;
    witness.window_size = *resolution;
  } else if (any_explicit_size) {
    if (!window_width_present || !window_height_present ||
        !video_width_present || !video_height_present ||
        *window_width != *video_width || *window_height != *video_height)
      return std::nullopt;
    std::string canonical_size;
    for (const auto& choice : thps::RuntimeResolutionChoices()) {
      int width = 0;
      int height = 0;
      if (thps::IsExplicitRuntimeMode(choice, &width, &height) &&
          *window_width == std::to_string(width) &&
          *window_height == std::to_string(height))
        canonical_size = choice;
    }
    if (canonical_size.empty()) return std::nullopt;
    witness.window_size = std::move(canonical_size);
  }

  if (monitor_present) {
    unsigned requested = 0;
    const auto parsed = std::from_chars(
        monitor->data(), monitor->data() + monitor->size(), requested);
    if (monitor->empty() || parsed.ec != std::errc{} ||
        parsed.ptr != monitor->data() + monitor->size() || requested == 0 ||
        std::to_string(requested) != *monitor)
      return std::nullopt;
    witness.monitor = std::to_string(requested - 1);
  }
  if (mode_present) {
    if (*mode != "true" && *mode != "false") return std::nullopt;
    witness.mode = *mode;
  }
  return witness;
}

void ClearRestartEnvironment();

bool PublishRestartEnvironment(const RestartTicket& ticket,
                               const std::vector<std::string>& child_args,
                               bool profile_handoff_available) {
  const auto effective = EffectivePerformancePreset(child_args);
  const auto display = EffectiveDisplay(child_args);
  ClearRestartEnvironment();
#if defined(_WIN32)
  const bool ok = SetEnvironmentVariableA(kRestartTicketEnv, ticket.path.string().c_str()) &&
                  SetEnvironmentVariableA(kRestartNonceEnv, ticket.nonce.c_str()) &&
                  (!profile_handoff_available ||
                   SetEnvironmentVariableA(kProfileHandoffEnv, "1")) &&
                  (!effective || SetEnvironmentVariableA(
                      kEffectivePerformanceEnv, *effective ? "true" : "false")) &&
                  (!display ||
                   (SetEnvironmentVariableA(kEffectiveDisplayWindowSizeEnv,
                                            display->window_size.c_str()) &&
                    SetEnvironmentVariableA(kEffectiveDisplayMonitorEnv,
                                            display->monitor.c_str()) &&
                    SetEnvironmentVariableA(kEffectiveDisplayModeEnv,
                                            display->mode.c_str())));
#else
  const bool ok = ::setenv(kRestartTicketEnv, ticket.path.c_str(), 1) == 0 &&
                  ::setenv(kRestartNonceEnv, ticket.nonce.c_str(), 1) == 0 &&
                  (!profile_handoff_available ||
                   ::setenv(kProfileHandoffEnv, "1", 1) == 0) &&
                  (!effective || ::setenv(kEffectivePerformanceEnv,
                                           *effective ? "true" : "false", 1) == 0) &&
                  (!display ||
                   (::setenv(kEffectiveDisplayWindowSizeEnv,
                             display->window_size.c_str(), 1) == 0 &&
                    ::setenv(kEffectiveDisplayMonitorEnv,
                             display->monitor.c_str(), 1) == 0 &&
                    ::setenv(kEffectiveDisplayModeEnv,
                             display->mode.c_str(), 1) == 0));
#endif
  if (!ok) ClearRestartEnvironment();
  return ok;
}

void ClearRestartEnvironment() {
#if defined(_WIN32)
  SetEnvironmentVariableA(kRestartTicketEnv, nullptr);
  SetEnvironmentVariableA(kRestartNonceEnv, nullptr);
  SetEnvironmentVariableA(kProfileHandoffEnv, nullptr);
  SetEnvironmentVariableA(kEffectivePerformanceEnv, nullptr);
  SetEnvironmentVariableA(kEffectiveDisplayWindowSizeEnv, nullptr);
  SetEnvironmentVariableA(kEffectiveDisplayMonitorEnv, nullptr);
  SetEnvironmentVariableA(kEffectiveDisplayModeEnv, nullptr);
#else
  ::unsetenv(kRestartTicketEnv);
  ::unsetenv(kRestartNonceEnv);
  ::unsetenv(kProfileHandoffEnv);
  ::unsetenv(kEffectivePerformanceEnv);
  ::unsetenv(kEffectiveDisplayWindowSizeEnv);
  ::unsetenv(kEffectiveDisplayMonitorEnv);
  ::unsetenv(kEffectiveDisplayModeEnv);
#endif
}

std::optional<RequestKind> ParseRequestPayload(std::string_view contents,
                                               std::string_view nonce) {
  if (contents == std::string(kLegacyRestartTicketMagic) +
                      std::string(nonce) + "\n")
    return RequestKind::RestartGame;
  const std::string prefix = std::string(kRequestTicketMagic) +
      std::string(nonce) + "\n";
  if (!contents.starts_with(prefix)) return std::nullopt;
  const std::string_view action = contents.substr(prefix.size());
  if (action == "restart-game\n") return RequestKind::RestartGame;
  if (action == "open-profiles\n") return RequestKind::OpenProfiles;
  return std::nullopt;
}

std::optional<RequestKind> ConsumeRestartTicket(const RestartTicket& ticket) {
#if defined(_WIN32)
  HANDLE file = CreateFileW(ticket.path.c_str(), GENERIC_READ, 0, nullptr,
                            OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
                            nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    RemoveRestartTicket(ticket);
    return std::nullopt;
  }
  BY_HANDLE_FILE_INFORMATION info{};
  const bool admissible = GetFileInformationByHandle(file, &info) &&
      !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY |
                                 FILE_ATTRIBUTE_REPARSE_POINT)) &&
      info.nFileSizeHigh == 0 && info.nFileSizeLow <= 128;
  std::string contents(admissible ? info.nFileSizeLow : 0, '\0');
  DWORD read = 0;
  const bool readable = admissible &&
      (contents.empty() || ReadFile(file, contents.data(), info.nFileSizeLow,
                                    &read, nullptr)) &&
      read == info.nFileSizeLow;
  CloseHandle(file);
  RemoveRestartTicket(ticket);
  return readable ? ParseRequestPayload(contents, ticket.nonce) : std::nullopt;
#else
  const int fd = ::open(ticket.path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) {
    RemoveRestartTicket(ticket);
    return std::nullopt;
  }
  struct stat info {};
  const bool admissible = ::fstat(fd, &info) == 0 && S_ISREG(info.st_mode) &&
                          info.st_uid == ::geteuid() &&
                          (info.st_mode & 0777) == 0600 && info.st_size >= 0 &&
                          info.st_size <= 128;
  std::string contents;
  if (admissible) {
    contents.resize(static_cast<std::size_t>(info.st_size));
    std::size_t offset = 0;
    while (offset < contents.size()) {
      const ssize_t count = ::read(fd, contents.data() + offset,
                                   contents.size() - offset);
      if (count <= 0) {
        contents.clear();
        break;
      }
      offset += static_cast<std::size_t>(count);
    }
  }
  ::close(fd);
  RemoveRestartTicket(ticket);
  return admissible ? ParseRequestPayload(contents, ticket.nonce)
                    : std::nullopt;
#endif
}

std::optional<std::vector<std::string>> RefreshManagedSettingsArgs(
    const std::vector<std::string>& prior) {
  const auto user_root = FindUniqueUserDataRoot(prior);
  if (!user_root) return std::nullopt;
  const auto loaded = thps::LoadSettingsStore(
      std::filesystem::path(*user_root) / "config" / "settings.toml");
  thps::settings_transaction::Values requested;
  if (loaded.status == thps::SettingsLoadStatus::Valid) {
    requested = loaded.document.values;
  } else if (loaded.status != thps::SettingsLoadStatus::Missing) {
    return std::nullopt;
  }

  // This supervisor refreshes the player-facing launch contract. The legacy
  // compatibility switch is diagnostic-only, so it neither blocks a restart
  // nor replaces an explicitly supplied --vsync argument.
  requested.erase("internal.compatibility_sync");
  const auto projection = thps::ProjectRuntimeLaunchSettings(requested,
                                                              {.diagnostic_build = false});
  if (!projection.ok()) return std::nullopt;

  std::vector<std::string> refreshed;
  for (const auto& arg : prior)
    if (!thps::IsRuntimeManagedArgument(arg)) refreshed.push_back(arg);
  auto managed = projection.RenderManagedArguments();
  refreshed.insert(refreshed.end(), std::make_move_iterator(managed.begin()),
                   std::make_move_iterator(managed.end()));
  return refreshed;
}

// Reports stale state and answers one question: is it safe to start?
//
// The cases worth naming separately, because they mean different things to
// whoever is reading:
//
//   live game        two instances fight over the shader cache and GPU and both
//                    black-screen, so this is a refusal, not a warning.
//   orphaned game    running with init as its parent - its launcher died, so
//                    nothing is going to clean up after it.
//   zombie game      already released its memory, waiting to be reaped. Holds
//                    no segment and blocks nothing.
//   stalled launcher a launcher with no game of its own, usually left by a
//                    child that was killed out from under it.
// `reporting` suppresses the decision - --check describes what it found and
// never speaks about starting or refusing, because it does neither.
bool Preflight(const std::string& game_name, bool force, bool reporting = false) {
  const auto games = launcher::platform::FindProcesses(game_name);
  const auto launchers = launcher::platform::FindProcesses(kLauncherName);

  std::size_t live = 0;
  for (const auto& proc : games) {
    if (proc.IsZombie()) {
      std::fprintf(stderr,
                   "thps_p8_launch: pid %d is a zombie %s - nobody reaped it. It holds\n"
                   "                no memory and blocks nothing.\n",
                   proc.pid, game_name.c_str());
      continue;
    }
    ++live;
    if (proc.IsOrphaned()) {
      std::fprintf(stderr,
                   "thps_p8_launch: pid %d is a running %s with no launcher (adopted by\n"
                   "                init) - nothing will clean up after it. 'make stop'.\n",
                   proc.pid, game_name.c_str());
    } else {
      std::fprintf(stderr, "thps_p8_launch: pid %d is already running %s\n", proc.pid,
                   game_name.c_str());
    }
  }

  // A launcher with no game is one whose child is gone. Ours is not in this
  // list (FindProcesses excludes self), so any hit is a leftover.
  if (!games.empty() || !launchers.empty()) {
    for (const auto& proc : launchers) {
      if (proc.IsZombie()) continue;
      bool has_child = false;
      for (const auto& game : games) {
        if (game.ppid == proc.pid) {
          has_child = true;
          break;
        }
      }
      if (!has_child) {
        std::fprintf(stderr,
                     "thps_p8_launch: pid %d is a launcher with no game - stalled, and\n"
                     "                safe to kill.\n",
                     proc.pid);
      }
    }
  }

  if (live == 0) return true;
  if (reporting) return false;
  if (force) {
    std::fprintf(stderr,
                 "thps_p8_launch: --force given; starting anyway. Two instances fight\n"
                 "                over the shader cache and GPU - expect a black screen.\n");
    return true;
  }
  std::fprintf(stderr,
               "thps_p8_launch: refusing to start on top of a live instance.\n"
               "                Run 'make stop', or pass --force.\n");
  return false;
}

#if defined(_WIN32)

// CreateProcess takes one command line, so each argument has to be re-quoted to
// survive the runtime's own parsing on the way back out.
std::string QuoteArgument(const std::string& arg) {
  if (!arg.empty() && arg.find_first_of(" \t\"") == std::string::npos) return arg;
  std::string out = "\"";
  for (std::size_t i = 0; i < arg.size(); ++i) {
    std::size_t backslashes = 0;
    while (i < arg.size() && arg[i] == '\\') {
      ++backslashes;
      ++i;
    }
    if (i == arg.size()) {
      out.append(backslashes * 2, '\\');
      break;
    }
    if (arg[i] == '"') {
      out.append(backslashes * 2 + 1, '\\');
    } else {
      out.append(backslashes, '\\');
    }
    out.push_back(arg[i]);
  }
  out.push_back('"');
  return out;
}

int RunChild(const std::string& game, const std::vector<std::string>& args) {
  std::string command = QuoteArgument(game);
  for (const std::string& arg : args) {
    command += ' ';
    command += QuoteArgument(arg);
  }
  STARTUPINFOA startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  std::vector<char> mutable_command(command.begin(), command.end());
  mutable_command.push_back('\0');
  if (!CreateProcessA(game.c_str(), mutable_command.data(), nullptr, nullptr, TRUE, 0,
                      nullptr, nullptr, &startup, &process)) {
    std::fprintf(stderr, "thps_p8_launch: cannot start %s (error %lu)\n", game.c_str(),
                 GetLastError());
    return 127;
  }
  SetConsoleCtrlHandler(ObserveConsoleShutdown, TRUE);
  // Console Ctrl+C reaches the whole group, so the child already gets it; we
  // only need to outlive it.
  WaitForSingleObject(process.hProcess, INFINITE);
  DWORD code = 0;
  GetExitCodeProcess(process.hProcess, &code);
  SetConsoleCtrlHandler(ObserveConsoleShutdown, FALSE);
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  return static_cast<int>(code);
}

#else  // POSIX

volatile sig_atomic_t g_child = 0;
volatile sig_atomic_t g_shutdown_requested = 0;

// Forward and then WAIT. The game's own handler is what flushes an in-progress
// input recording, so killing it out from under itself would cost the take.
extern "C" void ForwardSignal(int signo) {
  g_shutdown_requested = 1;
  if (g_child > 0) {
    ::kill(g_child, signo);
  }
}

int RunChild(const std::string& game, const std::vector<std::string>& args) {
  std::vector<char*> argv;
  argv.push_back(const_cast<char*>(game.c_str()));
  for (const std::string& arg : args) {
    argv.push_back(const_cast<char*>(arg.c_str()));
  }
  argv.push_back(nullptr);

  const pid_t pid = ::fork();
  if (pid < 0) {
    std::perror("thps_p8_launch: fork");
    return 127;
  }
  if (pid == 0) {
#if defined(__APPLE__)
    // The portable Mac archive carries its Vulkan loader and MoltenVK beside
    // the game. A GUI launch does not inherit Homebrew's shell environment, so
    // point the child at those packaged files before dyld and the loader run.
    const std::string game_dir = DirectoryOf(game);
    std::string library_path = game_dir;
    if (const char* inherited = std::getenv("DYLD_LIBRARY_PATH");
        inherited && *inherited) {
      library_path += ":";
      library_path += inherited;
    }
    const std::string driver_manifest = game_dir + "/MoltenVK_icd.json";
    ::setenv("DYLD_LIBRARY_PATH", library_path.c_str(), 1);
    ::setenv("VK_ICD_FILENAMES", driver_manifest.c_str(), 1);
#endif
    if (BaseNameOf(game) == kStageRealGameName) {
      const rlimit no_core{0, 0};
      ::setrlimit(RLIMIT_CORE, &no_core);
    }
    ::execv(game.c_str(), argv.data());
    std::fprintf(stderr, "thps_p8_launch: cannot exec %s: %s\n", game.c_str(),
                 std::strerror(errno));
    ::_exit(127);
  }

  g_child = pid;
  // A terminal delivers Ctrl-C to the whole foreground group, so the child gets
  // it directly too; forwarding covers being signalled on our own.
  std::signal(SIGINT, ForwardSignal);
  std::signal(SIGTERM, ForwardSignal);
  std::signal(SIGHUP, ForwardSignal);

  int status = 0;
  while (true) {
    const pid_t done = ::waitpid(pid, &status, 0);
    if (done == pid) break;
    if (done < 0 && errno == EINTR) continue;  // a forwarded signal interrupted us
    if (done < 0) {
      std::perror("thps_p8_launch: waitpid");
      return 127;
    }
  }
  g_child = 0;

  if (WIFEXITED(status)) return WEXITSTATUS(status);
  if (WIFSIGNALED(status)) {
    const int signo = WTERMSIG(status);
    std::fprintf(stderr, "thps_p8_launch: child terminated by signal %d (%s)\n", signo,
                 ::strsignal(signo));
    return 128 + signo;  // the shell convention, so `make` still sees a failure
  }
  return 0;
}

#endif

int ReplaceWithProfileGui(const std::vector<std::string>& argv) {
  if (argv.empty()) return 127;
#if defined(_WIN32)
  std::string command;
  for (const std::string& arg : argv) {
    if (!command.empty()) command.push_back(' ');
    command += QuoteArgument(arg);
  }
  STARTUPINFOA startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  std::vector<char> mutable_command(command.begin(), command.end());
  mutable_command.push_back('\0');
  if (!CreateProcessA(argv.front().c_str(), mutable_command.data(), nullptr,
                      nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) {
    std::fprintf(stderr, "thps_p8_launch: cannot reopen profile launcher (error %lu)\n",
                 GetLastError());
    return 127;
  }
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  return 0;
#else
  std::vector<char*> raw;
  raw.reserve(argv.size() + 1);
  for (const std::string& arg : argv)
    raw.push_back(const_cast<char*>(arg.c_str()));
  raw.push_back(nullptr);
  ::execv(argv.front().c_str(), raw.data());
  std::fprintf(stderr, "thps_p8_launch: cannot reopen profile launcher: %s\n",
               std::strerror(errno));
  return 127;
#endif
}

bool ShutdownRequested() {
#if defined(_WIN32)
  return InterlockedCompareExchange(&g_shutdown_requested, 0, 0) != 0;
#else
  return g_shutdown_requested != 0;
#endif
}

// --- machine-readable output ------------------------------------------------
//
// stdout only, and only under --check. Everything the text path prints keeps
// going to stderr byte-for-byte, so adding --json cannot change what a human or
// an existing script sees; the two streams carry the same facts in two shapes.
// Keep one stable envelope for every machine-readable disc-check result rather
// than inventing a second shape for this entry point.

std::string JsonEscape(const std::string& in) {
  std::string out;
  out.reserve(in.size() + 8);
  for (const char c : in) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", c);
          out += buf;
        } else {
          out += c;
        }
    }
  }
  return out;
}

// The four cases Preflight already names in prose, materialised so a consumer
// does not have to re-derive them from ppid and state.
const char* ClassifyGame(const launcher::platform::ProcessInfo& p) {
  if (p.IsZombie()) return "zombie";
  return p.IsOrphaned() ? "orphaned" : "live";
}

void EmitCheckJson(const std::string& game_path, const std::string& game_name,
                   const launcher::platform::SweepResult& sweep,
                   const std::vector<std::string>& child_args) {
  const auto games = launcher::platform::FindProcesses(game_name);
  const auto launchers = launcher::platform::FindProcesses(kLauncherName);

  std::size_t live = 0;
  for (const auto& proc : games) {
    if (!proc.IsZombie()) ++live;
  }

  std::printf("{\n");
  std::printf("  \"tool\": \"thps_p8_launch\",\n");
  std::printf("  \"command\": \"check\",\n");
  std::printf("  \"schema_version\": 1,\n");
  std::printf("  \"clear\": %s,\n", (live == 0 && !(sweep.ran && sweep.removed > 0)) ? "true" : "false");

  // std::filesystem rather than access(2): this reporting path is shared by
  // every platform, and X_OK/F_OK do not exist on Windows. "Executable" has no
  // direct equivalent there either - the OS decides by extension, not by a
  // permission bit - so the closest honest answer is "it is a regular file".
  std::error_code ec;
  const bool exists = std::filesystem::exists(game_path, ec);
#if defined(_WIN32)
  const bool executable = exists && std::filesystem::is_regular_file(game_path, ec);
#else
  const bool executable = ::access(game_path.c_str(), X_OK) == 0;
#endif
  std::printf("  \"game\": {\n");
  std::printf("    \"path\": \"%s\",\n", JsonEscape(game_path).c_str());
  std::printf("    \"name\": \"%s\",\n", JsonEscape(game_name).c_str());
  std::printf("    \"exists\": %s,\n", exists ? "true" : "false");
  std::printf("    \"executable\": %s\n", executable ? "true" : "false");
  std::printf("  },\n");

  std::printf("  \"processes\": {\n    \"game\": [");
  for (std::size_t i = 0; i < games.size(); ++i) {
    const auto& p = games[i];
    std::printf("%s\n      {\"pid\": %d, \"ppid\": %d, \"state\": \"%c\", \"zombie\": %s, "
                "\"orphaned\": %s, \"classification\": \"%s\"}",
                i ? "," : "", p.pid, p.ppid, p.state, p.IsZombie() ? "true" : "false",
                p.IsOrphaned() ? "true" : "false", ClassifyGame(p));
  }
  std::printf("%s],\n    \"launcher\": [", games.empty() ? "" : "\n    ");
  bool first = true;
  for (const auto& p : launchers) {
    if (p.IsZombie()) continue;
    // A launcher with no game is one whose child is gone: a leftover, not a
    // peer. Ours is never in this list - FindProcesses excludes self.
    bool has_child = false;
    for (const auto& g : games) {
      if (g.ppid == p.pid) has_child = true;
    }
    std::printf("%s\n      {\"pid\": %d, \"ppid\": %d, \"state\": \"%c\", \"zombie\": false, "
                "\"orphaned\": %s, \"has_child\": %s, \"classification\": \"%s\"}",
                first ? "" : ",", p.pid, p.ppid, p.state, p.IsOrphaned() ? "true" : "false",
                has_child ? "true" : "false", has_child ? "live" : "stalled");
    first = false;
  }
  std::printf("%s]\n  },\n", first ? "" : "\n    ");

  std::printf("  \"live_instances\": %zu,\n", live);
  std::printf("  \"sweep\": {\n");
  std::printf("    \"supported\": %s,\n", sweep.supported ? "true" : "false");
  std::printf("    \"dry_run\": true,\n");
  std::printf("    \"ran\": %s,\n", sweep.ran ? "true" : "false");
  std::printf("    \"removed\": %zu,\n", sweep.removed);
  std::printf("    \"bytes\": %llu,\n", (unsigned long long)sweep.bytes);
  std::printf("    \"skipped\": %zu,\n", sweep.skipped);
  std::printf("    \"declined_because\": \"%s\"\n", JsonEscape(sweep.declined_because).c_str());
  std::printf("  },\n");

  // stat only, never a verdict. The launcher does not form opinions about
  // passthrough args - the refusal lives in the game.
  std::string data_root;
  for (const std::string& arg : child_args) {
    if (arg.rfind("--game_data_root=", 0) == 0) {
      data_root = arg.substr(std::strlen("--game_data_root="));
    }
  }
  std::printf("  \"data_root\": {\n");
  std::printf("    \"given\": %s", data_root.empty() ? "false" : "true");
  if (!data_root.empty()) {
    std::error_code root_ec;
    const bool ok = std::filesystem::exists(data_root, root_ec);
    const bool is_dir = ok && std::filesystem::is_directory(data_root, root_ec);
    std::printf(",\n    \"path\": \"%s\",\n", JsonEscape(data_root).c_str());
    std::printf("    \"exists\": %s,\n", ok ? "true" : "false");
    std::printf("    \"is_directory\": %s\n", is_dir ? "true" : "false");
  } else {
    std::printf("\n");
  }
  std::printf("  }\n}\n");
}

// Closes the "the window vanished and nothing happened" hole: if the GUI execs
// this launcher and the game dies before drawing anything, the only evidence is
// an exit status nobody saw. Written after the child is reaped, so it records
// what actually happened rather than what was attempted.
std::filesystem::path BreadcrumbSibling(const std::filesystem::path& path,
                                        unsigned generation) {
  std::filesystem::path sibling = path;
  sibling += "." + std::to_string(generation);
  return sibling;
}

bool ReplaceBreadcrumbFile(const std::filesystem::path& source,
                           const std::filesystem::path& destination) {
#if defined(_WIN32)
  if (MoveFileExW(source.c_str(), destination.c_str(),
                  MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    return true;
  }
  const DWORD error = GetLastError();
  std::fprintf(stderr,
               "thps_p8_launch: cannot publish launch breadcrumb: error %lu\n",
               static_cast<unsigned long>(error));
#else
  if (::rename(source.c_str(), destination.c_str()) == 0) return true;
  std::fprintf(stderr, "thps_p8_launch: cannot publish launch breadcrumb: %s\n",
               std::strerror(errno));
#endif
  return false;
}

bool WriteBreadcrumbTemporary(const std::filesystem::path& destination,
                              std::string_view bytes,
                              std::filesystem::path* temporary) {
  static std::atomic<unsigned long long> sequence{0};
  const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
  for (unsigned attempt = 0; attempt < 32; ++attempt) {
    *temporary = destination;
    *temporary += ".tmp." + std::to_string(ticks) + "." +
                  std::to_string(sequence.fetch_add(
                      1, std::memory_order_relaxed));
#if defined(_WIN32)
    HANDLE file = CreateFileW(temporary->c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
      if (GetLastError() == ERROR_FILE_EXISTS) continue;
      std::fprintf(stderr,
                   "thps_p8_launch: cannot create launch breadcrumb temporary: error %lu\n",
                   static_cast<unsigned long>(GetLastError()));
      return false;
    }
    DWORD written = 0;
    const bool ok = bytes.size() <= std::numeric_limits<DWORD>::max() &&
                    WriteFile(file, bytes.data(),
                              static_cast<DWORD>(bytes.size()), &written,
                              nullptr) &&
                    written == bytes.size() && FlushFileBuffers(file);
    CloseHandle(file);
    if (!ok) {
      DeleteFileW(temporary->c_str());
      std::fprintf(stderr,
                   "thps_p8_launch: cannot write launch breadcrumb temporary\n");
      return false;
    }
#else
    const int file = ::open(temporary->c_str(),
                            O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (file < 0) {
      if (errno == EEXIST) continue;
      std::fprintf(stderr,
                   "thps_p8_launch: cannot create launch breadcrumb temporary: %s\n",
                   std::strerror(errno));
      return false;
    }
    std::size_t offset = 0;
    while (offset < bytes.size()) {
      const ssize_t written =
          ::write(file, bytes.data() + offset, bytes.size() - offset);
      if (written < 0 && errno == EINTR) continue;
      if (written <= 0) break;
      offset += static_cast<std::size_t>(written);
    }
    const bool wrote = offset == bytes.size();
    const bool flushed = wrote && ::fsync(file) == 0;
    const bool closed = ::close(file) == 0;
    const bool ok = wrote && flushed && closed;
    if (!ok) {
      ::unlink(temporary->c_str());
      std::fprintf(stderr,
                   "thps_p8_launch: cannot write launch breadcrumb temporary: %s\n",
                   std::strerror(errno));
      return false;
    }
#endif
    return true;
  }
  std::fprintf(stderr,
               "thps_p8_launch: cannot allocate launch breadcrumb temporary\n");
  return false;
}

void DiscardBreadcrumbTemporary(const std::filesystem::path& path) {
#if defined(_WIN32)
  DeleteFileW(path.c_str());
#else
  ::unlink(path.c_str());
#endif
}

std::string BreadcrumbBytes(int status) {
  return "{\n  \"tool\": \"thps_p8_launch\",\n  \"schema_version\": 2,\n"
         "  \"exit_status\": " + std::to_string(status) + ",\n" +
         // 128+n is the shell convention RunChild returns for a signalled
         // child, so a consumer can distinguish it from a clean non-zero exit.
         "  \"signalled\": " +
         (status > 128 ? std::string("true") : std::string("false")) +
         "\n}\n";
}

std::optional<int> ReadCanonicalBreadcrumb(
    const std::filesystem::path& path) {
  std::error_code ec;
  const auto size = std::filesystem::file_size(path, ec);
  if (ec || size == 0 || size > 512) return std::nullopt;
  std::ifstream file(path, std::ios::binary);
  if (!file) return std::nullopt;
  std::string bytes(static_cast<std::size_t>(size), '\0');
  file.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  if (file.bad() || static_cast<std::size_t>(file.gcount()) != bytes.size())
    return std::nullopt;

  constexpr std::string_view kPrefix =
      "{\n  \"tool\": \"thps_p8_launch\",\n  \"schema_version\": 2,\n"
      "  \"exit_status\": ";
  if (!bytes.starts_with(kPrefix)) return std::nullopt;
  const std::size_t end = bytes.find(',', kPrefix.size());
  if (end == std::string::npos) return std::nullopt;
  int status = 0;
  const auto parsed = std::from_chars(bytes.data() + kPrefix.size(),
                                      bytes.data() + end, status);
  if (parsed.ec != std::errc{} || parsed.ptr != bytes.data() + end ||
      status < 0 || status > 255 || bytes != BreadcrumbBytes(status)) {
    return std::nullopt;
  }
  return status;
}

bool PublishBreadcrumbFile(const std::filesystem::path& destination,
                           int status) {
  std::filesystem::path temporary;
  if (!WriteBreadcrumbTemporary(destination, BreadcrumbBytes(status),
                                &temporary)) {
    return false;
  }
  if (ReplaceBreadcrumbFile(temporary, destination)) return true;
  DiscardBreadcrumbTemporary(temporary);
  return false;
}

bool RemoveBreadcrumbFile(const std::filesystem::path& path) {
#if defined(_WIN32)
  if (DeleteFileW(path.c_str())) return true;
  const DWORD error = GetLastError();
  if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
    return true;
  std::fprintf(stderr,
               "thps_p8_launch: cannot remove stale launch breadcrumb: error %lu\n",
               static_cast<unsigned long>(error));
  return false;
#else
  if (::unlink(path.c_str()) == 0 || errno == ENOENT) return true;
  std::fprintf(stderr,
               "thps_p8_launch: cannot remove stale launch breadcrumb: %s\n",
               std::strerror(errno));
  return false;
#endif
}

bool PublishRotatedHistory(const std::filesystem::path& destination,
                           const std::vector<int>& history) {
  bool complete = true;
  for (unsigned generation = 4; generation > 0; --generation) {
    const auto sibling = BreadcrumbSibling(destination, generation);
    const bool updated = generation <= history.size()
                             ? PublishBreadcrumbFile(
                                   sibling, history[generation - 1])
                             : RemoveBreadcrumbFile(sibling);
    complete = updated && complete;
  }
  if (!complete) {
    std::fprintf(stderr,
                 "thps_p8_launch: launch breadcrumb history rotation incomplete; publishing current outcome\n");
  }
  return complete;
}

// Publish only the fixed, typed outcome needed by the support UI. In
// particular, the game path and child argv never enter diagnostic storage.
// A complete temporary is durable before fixed-name rotation begins, and the
// final rename means readers see either the old JSON document or the new one,
// never a partially written document.
void WriteBreadcrumb(const std::string& path, int status) {
  if (path.empty()) return;
  std::filesystem::path current_temporary;
  try {
    const std::filesystem::path destination(path);

    // Snapshot only the five exact product-owned leaves and accept only the
    // canonical privacy-safe schema written here. This also scrubs legacy v1
    // files containing paths/argv instead of preserving them in rotation.
    std::vector<int> history;
    for (unsigned generation = 0; generation < 5; ++generation) {
      const auto previous = ReadCanonicalBreadcrumb(
          generation == 0 ? destination
                          : BreadcrumbSibling(destination, generation));
      if (previous) history.push_back(*previous);
    }
    if (history.size() > 4) history.resize(4);

    // Prepare and flush the fresh current record before touching history. If
    // this cannot be done, the complete prior set remains unchanged.
    if (!WriteBreadcrumbTemporary(destination, BreadcrumbBytes(status),
                                  &current_temporary)) {
      return;
    }

    // Fixed siblings only: publish the prior typed outcomes tail-to-head, then
    // atomically replace current last. No directory enumeration or raw-copy
    // path exists.
    PublishRotatedHistory(destination, history);
    if (!ReplaceBreadcrumbFile(current_temporary, destination)) {
      DiscardBreadcrumbTemporary(current_temporary);
      return;
    }
    current_temporary.clear();
#if !defined(_WIN32)
    const int directory = ::open(destination.parent_path().c_str(),
                                 O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (directory >= 0) {
      ::fsync(directory);
      ::close(directory);
    }
#endif
  } catch (...) {
    // Diagnostics must never change the child result or crash the supervisor.
    if (!current_temporary.empty())
      DiscardBreadcrumbTemporary(current_temporary);
    std::fprintf(stderr, "thps_p8_launch: cannot publish launch breadcrumb\n");
  }
}

}  // namespace

int main(int argc, char** argv) {
  const auto capture = ParseProfileCaptureArgs(argc, argv);
  if (capture.seen) {
    if (!capture.valid) {
      std::fprintf(stderr, "thps_p8_launch: invalid or conflicting profile capture authority\n");
      return 2;
    }
    const auto result = thps::launcher::CaptureShaderProfile(
        capture.request, capture.request_sha256, capture.output,
        capture.timeout_seconds, capture.trust_immutable_bundle);
    std::fprintf(stderr, "thps_p8_launch: native profile capture %s\n",
                 result.qualified ? "qualified" : "failed");
    if (!result.qualified) {
      // Module status/error are fixed classifications, never captured paths or
      // child output. Bound them here as well; evidence stays in the new output.
      std::fprintf(stderr, "thps_p8_launch: capture status=%.80s error=%.160s\n",
                   result.status.c_str(), result.error.c_str());
    }
    return result.qualified ? 0 : 1;
  }
  const Options options = ParseArgs(argc, argv);
  if (options.invalid) {
    std::fprintf(stderr,
                 "thps_p8_launch: incomplete or duplicate launcher authority\n");
    return 2;
  }
  // Validate initial prepared arguments before paths, preflight, sweeping or
  // native preparation. Keep the same check in the loop for refreshed settings.
  if (options.shader_selection_seen && ConflictsWithShaderSelection(options.child_args)) {
    std::fprintf(stderr, "thps_p8_launch: conflicting prepared shader arguments\n");
    return 2;
  }
  if (options.help) {
    PrintHelp();
    return 0;
  }

  const std::string self = launcher::platform::SelfPath(argc > 0 ? argv[0] : nullptr);
  const auto profile_return_argv =
      BuildProfileReturnArgv(options, std::filesystem::path(self));
  if (options.profile_authority_seen && !profile_return_argv) {
    std::fprintf(stderr,
                 "thps_p8_launch: invalid profile return authority\n");
    return 2;
  }
  std::string game =
      options.game.empty() ? DirectoryOf(self) + kPathSep + kDefaultGameName : options.game;
#if !defined(_WIN32)
  if (options.game.empty()) {
    const std::string real = DirectoryOf(self) + kPathSep + kStageRealGameName;
    if (::access(real.c_str(), X_OK) == 0) game = real;
  }
#endif
  // The game's own file name, so a renamed or relocated build still guards
  // itself correctly rather than looking for a hardcoded one.
  const std::string game_name = BaseNameOf(game);

  if (options.check_only) {
    // Reports only: no decision printed, and a dry-run sweep - a mode called
    // --check must not delete anything. Exit 1 when something is stale, so a
    // script can gate on it.
    const bool clear = Preflight(game_name, /*force=*/false, /*reporting=*/true);
    const auto result =
        launcher::platform::SweepOrphans(game_name, kShmPrefix, /*dry_run=*/true);
    if (!result.supported) {
      std::fprintf(stderr, "thps_p8_launch: no reclaimable segments on this platform\n");
    } else if (!result.ran) {
      std::fprintf(stderr, "thps_p8_launch: segments present, but a live instance means\n"
                           "                none can be shown to be orphaned\n");
    } else if (result.removed > 0) {
      std::fprintf(stderr, "thps_p8_launch: %zu orphaned segment(s) holding %.2f GiB\n"
                           "                would be reclaimed (--sweep-only)\n",
                   result.removed,
                   static_cast<double>(result.bytes) / (1024.0 * 1024.0 * 1024.0));
    } else {
      std::fprintf(stderr, "thps_p8_launch: clean - no stale processes or segments\n");
    }
    // `clear` only answers "is a live instance running" - Preflight with
    // reporting=true returns live == 0. Returning it alone meant the case this
    // mode exists for, orphaned segments with nothing alive holding them, was
    // reported on stderr and then exited 0, so any script gating on --check
    // saw a clean machine while /dev/shm filled up. Both conditions count as
    // stale.
    const bool orphans = result.ran && result.removed > 0;
    if (options.json) {
      EmitCheckJson(game, game_name, result, options.child_args);
    }
    return (clear && !orphans) ? 0 : 1;
  }

  if (options.json) {
    std::fprintf(stderr, "thps_p8_launch: --json is only meaningful with --check\n");
    return 2;
  }

  if (options.sweep_only) {
    ReportSweep(launcher::platform::SweepOrphans(game_name, kShmPrefix));
    return 0;
  }

  // Explicit supervisor-owned preparation occurs ONCE, not inside the restart
  // loop: NEW work cannot be reused. The native module must compare the recipe
  // store/request to these external authorities BEFORE creating work, invoking
  // a worker or changing selection. Its returned authority is checked again.
  if (options.shader_prepare_seen) {
    const auto prepared = thps::launcher::PrepareShaderSelection(
        options.shader_prepare_recipe, options.shader_prepare_sha256,
        options.shader_prepare_work, options.shader_store, options.shader_request,
        options.shader_prepare_trust);
    if (prepared.status != "selected") {
      std::fprintf(stderr, "thps_p8_launch: shader preparation stopped status=%.80s error=%.160s\n",
                   prepared.status.c_str(), prepared.error.c_str());
      return 1;  // Rejected and commit_uncertain both prohibit player launch.
    }
    if (prepared.store != std::filesystem::path(options.shader_store) ||
        prepared.request_sha256 != options.shader_request) {
      std::fprintf(stderr, "thps_p8_launch: shader preparation authority mismatch\n");
      return 2;
    }
    // Do not use prepared.game_args or cached success. The existing selection
    // reader below reopens/hashes on each launch; SDK pack/profile validation
    // remains mandatory and no new profile is implicitly trusted.
  }

  // Backstop for the one case the post-exit sweep cannot cover: this launcher
  // killed alongside its game, so nobody was left to reap. Usually silent.
  if (!Preflight(game_name, options.force)) {
    return 1;
  }
  if (options.sweep_after) {
    ReportSweep(launcher::platform::SweepOrphans(game_name, kShmPrefix));
  }

  // A native stage names its own launch contract (stage_arguments.h). Read once:
  // a restart refreshes settings, not what the build is.
  const auto stage = thps::launcher::ReadStageArguments(std::filesystem::path(game).parent_path());
  if (!stage.error.empty()) {
    std::fprintf(stderr, "thps_p8_launch: %s\n", stage.error.c_str());
    return 2;
  }
  std::vector<std::string> emulated_contract = {"gpu_plugin"};
  for (const auto& [name, value] : thps::RuntimePerformanceFlags()) {
    (void)value;
    emulated_contract.push_back(name);
  }
  if (stage.present)
    std::fprintf(stderr, "thps_p8_launch: stage launch.args: %zu arguments; the emulated GPU contract is not passed\n",
                 stage.arguments.size());

  std::vector<std::string> child_args = options.child_args;
  // Name every caller flag the stage contract removes: a harness that passes one
  // to A/B it otherwise measures the stage as shipped (tq579is1 ran an A/A).
  if (stage.present) {
    for (const auto& argument : child_args) {
      const auto name = thps::launcher::FlagName(argument);
      if (name && std::find(emulated_contract.begin(), emulated_contract.end(), *name) != emulated_contract.end())
        std::fprintf(stderr,
                     "thps_p8_launch: dropped caller flag %s (emulated GPU contract; put it in the stage's launch.args)\n",
                     argument.c_str());
    }
  }
  int status = 127;
  bool open_profiles = false;
  while (true) {
    // Keep user/settings arguments separate from injected authority. A restart
    // reopens the selection and hashes its pack again; never reuse old success.
    std::vector<std::string> launch_args =
        stage.present ? thps::launcher::MergeStageArguments(stage.arguments, child_args, emulated_contract)
                      : child_args;
    // A native product stage whose launch.args names the per-user translated set
    // (--native_translation_dir) must find a valid one: the receipt present and
    // internally consistent, its key the directory's name, its file count right.
    // Cheap by design (no hashing of ~17k files per launch); the GUI's own gate
    // runs the same function one step earlier. THPS_P8_ALLOW_UNPREPARED_TRANSLATIONS=1
    // is the developer escape (a harness that supplies its own set).
    if (stage.present && LastFlagValue(stage.arguments, "native_translation_dir")) {
      const auto value = LastFlagValue(launch_args, "native_translation_dir");
      const char* allow = std::getenv("THPS_P8_ALLOW_UNPREPARED_TRANSLATIONS");
      if (value && !(allow && std::strcmp(allow, "1") == 0)) {
        const auto user_root = FindUniqueUserDataRoot(child_args);
        const auto install = DescribeInstallForPreflight(
            std::filesystem::path(game).parent_path(), child_args);
        const auto check = thps::native_translation::PreflightTranslationDir(
            *value, user_root ? std::filesystem::path(*user_root) : std::filesystem::path{},
            &install);
        if (!check.ok) {
          std::fprintf(stderr, "thps_p8_launch: translated shader set refused: %s\n",
                       check.message.c_str());
          status = kExitTranslationSetRefused;
          break;
        }
        // The packaged placeholder resolves to the set active.json selected.
        const std::string flag = "--native_translation_dir=";
        for (auto& argument : launch_args)
          if (argument.rfind(flag, 0) == 0 &&
              argument.find(thps::native_translation::kTranslationsPlaceholder) != std::string::npos)
            argument = flag + check.set_dir.string();
        // Shader cooking (owner decision 2026-11-20): a stage that ships the pipeline recipe and the cook tool needs this device's
        // pipelines cooked for this set before the game starts - a fresh profile otherwise builds ~300+ pipelines mid-play (rc5's
        // "stutter fest"). The cook lives beside the translated sets (<shared user data>/native-pipelines/<cook key>), keyed by the
        // set, the recipe, the cook tool and the GPU + driver (pipelineCacheUUID), so a driver update or a new set refuses here with
        // the same status as an unprepared set and the launcher cooks again. THPS_P8_ALLOW_UNCOOKED_PIPELINES=1 is the developer
        // escape (a bench control arm); a caller that names the files itself (a harness) keeps them.
        namespace pc = thps::pipeline_cook;
        const pc::CookInstall cook_install = pc::DescribeCookInstall(std::filesystem::path(game).parent_path());
        if (cook_install.required()) {
          const char* allow_cook = std::getenv("THPS_P8_ALLOW_UNCOOKED_PIPELINES");
          const bool caller_files = LastFlagValue(launch_args, "native_pipeline_prewarm_file").has_value() ||
                                    LastFlagValue(launch_args, "native_vk_pipeline_cache_file").has_value();
          if (allow_cook && std::strcmp(allow_cook, "1") == 0) {
            std::fprintf(stderr, "thps_p8_launch: pipeline cook not required (THPS_P8_ALLOW_UNCOOKED_PIPELINES=1)\n");
          } else if (caller_files) {
            std::fprintf(stderr, "thps_p8_launch: pipeline cook: the caller names the pipeline files; not checked\n");
          } else {
            const std::filesystem::path store =
                check.set_dir.parent_path().parent_path() / pc::kStoreDirName;
            const pc::CookEvaluation cook =
                pc::EvaluateCook(store, check.set_dir.filename().string(), cook_install);
            if (cook.state == pc::CookState::Ready) {
              launch_args.push_back("--native_pipeline_prewarm_file=" + (cook.dir / pc::kPrewarmName).string());
              launch_args.push_back("--native_vk_pipeline_cache_file=" + (cook.dir / pc::kVkCacheName).string());
              std::fprintf(stderr, "thps_p8_launch: pipeline cook %s ready (%s)\n", cook.key.c_str(),
                           pc::IdentityText(cook.inputs.device).c_str());
            } else if (cook.state == pc::CookState::NoDevice) {
              // Nothing can cook here either; the game reports its own device failure.
              std::fprintf(stderr, "thps_p8_launch: pipeline cook not checked: %s\n", cook.detail.c_str());
            } else if (cook.state != pc::CookState::NotRequired) {
              std::fprintf(stderr, "thps_p8_launch: graphics pipelines refused (%s, key %s, %s): %s\n", cook.detail.c_str(),
                           cook.key.c_str(), pc::IdentityText(cook.inputs.device).c_str(), pc::RefusalSentence(cook.state));
              status = kExitTranslationSetRefused;
              break;
            }
          }
        }
      }
    }
    if (options.shader_selection_seen) {
      if (ConflictsWithShaderSelection(child_args)) {
        std::fprintf(stderr, "thps_p8_launch: conflicting prepared shader arguments\n");
        status = 2;
        break;
      }
      const auto selection = thps::launcher::ReadShaderSelection(
          options.shader_store, options.shader_request);
      if (!selection.ok) {
        std::fprintf(stderr, "thps_p8_launch: prepared shader selection rejected: %s\n",
                     selection.error.c_str());
        status = 2;
        break;
      }
      launch_args.insert(launch_args.end(), selection.game_args.begin(), selection.game_args.end());
      std::fprintf(stderr, "thps_p8_launch: prepared shader selection validated request=%s pack=%s\n",
                   selection.request_sha256.c_str(), selection.pack_sha256.c_str());
    }
    const auto ticket = CreateRestartTicket();
    if (!ticket) {
      std::fprintf(stderr,
                   "thps_p8_launch: cannot create restart ticket; restart disabled\n");
      status = RunChild(game, launch_args);
      if (options.sweep_after)
        ReportSweep(launcher::platform::SweepOrphans(game_name, kShmPrefix));
      break;
    }
    if (!PublishRestartEnvironment(
            *ticket, launch_args,
            profile_return_argv.has_value() && options.sweep_after)) {
      RemoveRestartTicket(*ticket);
      std::fprintf(stderr,
                   "thps_p8_launch: cannot publish restart ticket; restart disabled\n");
      status = RunChild(game, launch_args);
      if (options.sweep_after)
        ReportSweep(launcher::platform::SweepOrphans(game_name, kShmPrefix));
      break;
    }
    status = RunChild(game, launch_args);
    ClearRestartEnvironment();

    // RunChild has reaped the child. Cleanup must finish before a successor is
    // allowed to exist, otherwise both can own the same guest-memory names.
    bool cleanup_complete = false;
    if (options.sweep_after) {
      const auto sweep = launcher::platform::SweepOrphans(game_name, kShmPrefix);
      cleanup_complete = sweep.complete;
      ReportSweep(sweep);
    }

    const auto requested = ConsumeRestartTicket(*ticket);
    if (!requested || ShutdownRequested()) break;
    if (!options.sweep_after) {
      std::fprintf(stderr,
                   "thps_p8_launch: restart request refused because --no-sweep disables safe handoff\n");
      break;
    }
    if (!cleanup_complete) {
      std::fprintf(stderr,
                   "thps_p8_launch: restart request refused because cleanup did not complete\n");
      break;
    }
    if (*requested == RequestKind::OpenProfiles) {
      if (!profile_return_argv) {
        std::fprintf(stderr,
                     "thps_p8_launch: profile handoff request refused because return authority is unavailable\n");
        break;
      }
      open_profiles = true;
      std::fprintf(stderr,
                   "thps_p8_launch: game closed; opening launcher profiles\n");
      break;
    }
    const auto refreshed = RefreshManagedSettingsArgs(child_args);
    if (!refreshed) {
      std::fprintf(stderr,
                   "thps_p8_launch: restart request ignored; settings refresh failed closed\n");
      break;
    }
    child_args = *refreshed;
    std::fprintf(stderr, "thps_p8_launch: settings applied; restarting game\n");
  }
  WriteBreadcrumb(options.breadcrumb, status);
  if (open_profiles)
    return ReplaceWithProfileGui(*profile_return_argv);
  return status;
}
