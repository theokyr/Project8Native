// thps_p8_gui - the launcher front end.
//
// Own the SDL loop, require a zero-warning document load, and get a controller reaching every
// control before any decoration exists.
//
// The event loop is ours rather than RmlUi's Backend::ProcessEvents() because
// that function drains SDL_PollEvent inside its own translation unit and ends
// with `default: break;` - no SDL_EVENT_GAMEPAD_* can escape it. A launcher
// that cannot be driven from the couch is not the launcher we want, so we take
// RmlUi's platform and renderer interfaces and leave its loop.

#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <SDL3_image/SDL_image.h>

#include <RmlUi/Core.h>

#include "RmlUi_Platform_SDL.h"
#include "RmlUi_Renderer_SDL.h"
#include "appimage_thumbnail.h"
#include "launcher_app.h"
#include "cpu_support.h"
#include "launcher_input_policy.h"
#include "launcher_input_source.h"
#include "launcher_localization.h"
#include "launcher_stick_navigation.h"
#ifdef THPS_P8_GUI_TEST_HOOKS
#include "layout_report.h"
#include "test_render_interface.h"
#endif
#include "platform.h"
#include "profile_cli.h"
#include "profile_migration.h"
#include "user_data_root.h"

namespace {

// The launcher's own window. 1280x800 is the ceiling rather than the size,
// because the number that matters is the Steam Deck's panel: 1280x800, with no
// window manager decoration a player can drag and no keyboard to resize with.
// A 1280x720 window on that panel leaves the launcher sitting under a KDE
// panel with its bottom row of controls unreachable in the hand.
//
// Clamping to the display's *usable* bounds rather than its full bounds is the
// part that matters on a desktop: usable excludes panels and docks, so the
// launcher never opens larger than the space it actually has.
constexpr int kMaxWidth = 1280;
constexpr int kMaxHeight = 800;

// At or below this, the display is a handheld panel rather than a desktop and
// the launcher takes the whole of it. The Deck's 1280x800 is the case in hand;
// the comparison is against the display's FULL bounds, not the usable ones, so
// a small window on a large desktop never trips it.
constexpr int kHandheldWidth = 1280;
constexpr int kHandheldHeight = 800;

struct WindowGeometry {
  int width = kMaxWidth;
  int height = kMaxHeight;
  bool fullscreen = false;
};

// Sized from the display the launcher will actually open on. SDL reports
// usable bounds in the same coordinates SDL_CreateWindow takes, so no DPI
// arithmetic is needed here - SDL_WINDOW_HIGH_PIXEL_DENSITY handles the rest.
WindowGeometry ResolveWindowGeometry() {
  WindowGeometry geometry;
  int count = 0;
  SDL_DisplayID* displays = SDL_GetDisplays(&count);
  if (!displays || count < 1) {
    if (displays) SDL_free(displays);
    return geometry;  // no displays enumerated: keep the conservative default
  }
  const SDL_DisplayID primary = displays[0];
  SDL_free(displays);

  SDL_Rect usable{};
  SDL_Rect full{};
  const bool have_usable = SDL_GetDisplayUsableBounds(primary, &usable);
  const bool have_full = SDL_GetDisplayBounds(primary, &full);

  if (have_usable && usable.w > 0 && usable.h > 0) {
    geometry.width = std::min(kMaxWidth, usable.w);
    geometry.height = std::min(kMaxHeight, usable.h);
  }
  if (have_full && full.w > 0 && full.h > 0 &&
      full.w <= kHandheldWidth && full.h <= kHandheldHeight) {
    geometry.fullscreen = true;
    geometry.width = full.w;
    geometry.height = full.h;
  }
  return geometry;
}

// Every RCSS parse failure and every RML structural complaint arrives through
// LogMessage. The old UI stack shipped 81 of these and nobody noticed, because
// a warning costs nothing at runtime and the screen still draws something. So
// they are counted here and the count is checked at startup rather than left as
// a log line somebody might scroll past.
class CountingSystemInterface final : public SystemInterface_SDL {
 public:
  explicit CountingSystemInterface(SDL_Window* window) : SystemInterface_SDL(window) {}

  bool LogMessage(Rml::Log::Type type, const Rml::String& message) override {
    switch (type) {
      case Rml::Log::LT_ERROR:
      case Rml::Log::LT_ASSERT:
        ++errors_;
        std::fprintf(stderr, "[rmlui:error] %s\n", message.c_str());
        break;
      case Rml::Log::LT_WARNING:
        ++warnings_;
        std::fprintf(stderr, "[rmlui:warn ] %s\n", message.c_str());
        break;
      default:
        break;
    }
    return true;
  }

  int warnings() const { return warnings_; }
  int errors() const { return errors_; }

 private:
  int warnings_ = 0;
  int errors_ = 0;
};

// Assets live beside the executable in an installed portable directory; the
// source tree is the fallback so the build tree runs without an install step.
std::filesystem::path ResolveAssetRoot() {
  if (const char* base = SDL_GetBasePath()) {
    std::filesystem::path beside = std::filesystem::path(base) / "assets";
    if (std::filesystem::exists(beside / "ui" / "shell.rml")) {
      return beside;
    }
  }
  return std::filesystem::path(THPS_P8_GUI_SOURCE_ASSETS);
}

// A controller press becomes the same key event a keyboard would produce, so
// the navigation graph RCSS declares with `nav: auto` is the only navigation
// model in the program. Nothing downstream knows which device moved focus.
Rml::Input::KeyIdentifier GamepadButtonToKey(Uint8 button) {
  switch (button) {
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return Rml::Input::KI_UP;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return Rml::Input::KI_DOWN;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return Rml::Input::KI_LEFT;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return Rml::Input::KI_RIGHT;
    case SDL_GAMEPAD_BUTTON_SOUTH: return Rml::Input::KI_RETURN;
    case SDL_GAMEPAD_BUTTON_EAST: return Rml::Input::KI_ESCAPE;
    // LB/RB walk the tab ring. This is the safety net that makes a
    // hand-authored nav-* graph unnecessary: even if a spatial edge is missing,
    // every focusable element is still reachable.
    //
    // LB/RB are the section-tab bumpers (plan §2.3) and reach the app as
    // PagePrev/PageNext intents instead; X/Y are Reset/Help intents.
    default: return Rml::Input::KI_UNKNOWN;
  }
}

Rml::Input::KeyIdentifier StickDirectionToKey(
    thps::LauncherNavigationDirection direction) {
  switch (direction) {
    case thps::LauncherNavigationDirection::Up:
      return Rml::Input::KI_UP;
    case thps::LauncherNavigationDirection::Down:
      return Rml::Input::KI_DOWN;
    case thps::LauncherNavigationDirection::Left:
      return Rml::Input::KI_LEFT;
    case thps::LauncherNavigationDirection::Right:
      return Rml::Input::KI_RIGHT;
  }
  return Rml::Input::KI_UNKNOWN;
}

// The semantic intent a pad button raises in the shell, if any. B is Back,
// never a key.
std::optional<thps::LauncherIntent> PadIntentFor(Uint8 button) {
  if (button == SDL_GAMEPAD_BUTTON_EAST) return thps::LauncherIntent::Back;
  switch (button) {
    case SDL_GAMEPAD_BUTTON_WEST: return thps::LauncherIntent::Reset;
    case SDL_GAMEPAD_BUTTON_NORTH: return thps::LauncherIntent::Help;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return thps::LauncherIntent::PagePrev;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return thps::LauncherIntent::PageNext;
    default: return std::nullopt;
  }
}

thps::LauncherKeyKind KeyKindFor(SDL_Keycode key) {
  if (key == SDLK_ESCAPE) return thps::LauncherKeyKind::Back;
  switch (key) {
    case SDLK_R: return thps::LauncherKeyKind::Reset;
    case SDLK_H: return thps::LauncherKeyKind::Help;
    case SDLK_PAGEUP: return thps::LauncherKeyKind::PagePrev;
    case SDLK_PAGEDOWN: return thps::LauncherKeyKind::PageNext;
    default: return thps::LauncherKeyKind::Other;
  }
}

std::optional<thps::LauncherIntent> IntentForDisposition(
    thps::LauncherKeyDisposition disposition) {
  switch (disposition) {
    case thps::LauncherKeyDisposition::DispatchBack:
      return thps::LauncherIntent::Back;
    case thps::LauncherKeyDisposition::DispatchReset:
      return thps::LauncherIntent::Reset;
    case thps::LauncherKeyDisposition::DispatchHelp:
      return thps::LauncherIntent::Help;
    case thps::LauncherKeyDisposition::DispatchPagePrev:
      return thps::LauncherIntent::PagePrev;
    case thps::LauncherKeyDisposition::DispatchPageNext:
      return thps::LauncherIntent::PageNext;
    default:
      return std::nullopt;
  }
}

thps::LauncherFaceButtonLabel LauncherFaceButtonLabelFromSdl(
    SDL_GamepadButtonLabel label) {
  switch (label) {
    case SDL_GAMEPAD_BUTTON_LABEL_A:
      return thps::LauncherFaceButtonLabel::A;
    case SDL_GAMEPAD_BUTTON_LABEL_B:
      return thps::LauncherFaceButtonLabel::B;
    case SDL_GAMEPAD_BUTTON_LABEL_X:
      return thps::LauncherFaceButtonLabel::X;
    case SDL_GAMEPAD_BUTTON_LABEL_Y:
      return thps::LauncherFaceButtonLabel::Y;
    case SDL_GAMEPAD_BUTTON_LABEL_CROSS:
      return thps::LauncherFaceButtonLabel::Cross;
    case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE:
      return thps::LauncherFaceButtonLabel::Circle;
    case SDL_GAMEPAD_BUTTON_LABEL_SQUARE:
      return thps::LauncherFaceButtonLabel::Square;
    case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE:
      return thps::LauncherFaceButtonLabel::Triangle;
    case SDL_GAMEPAD_BUTTON_LABEL_UNKNOWN:
      return thps::LauncherFaceButtonLabel::Unknown;
  }
  return thps::LauncherFaceButtonLabel::Unknown;
}

thps::LauncherGamepadPromptStyle LauncherGamepadPromptStyleFor(
    SDL_Gamepad* gamepad) {
  return thps::LauncherGamepadPromptStyleForLabels(
      LauncherFaceButtonLabelFromSdl(SDL_GetGamepadButtonLabel(
          gamepad, SDL_GAMEPAD_BUTTON_SOUTH)),
      LauncherFaceButtonLabelFromSdl(SDL_GetGamepadButtonLabel(
          gamepad, SDL_GAMEPAD_BUTTON_EAST)));
}

bool IsActionableLauncherKey(SDL_Keycode key) {
  switch (key) {
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
    case SDLK_ESCAPE:
    case SDLK_TAB:
    case SDLK_SPACE:
    case SDLK_UP:
    case SDLK_DOWN:
    case SDLK_LEFT:
    case SDLK_RIGHT:
    case SDLK_R:
    case SDLK_H:
    case SDLK_PAGEUP:
    case SDLK_PAGEDOWN:
      return true;
    default:
      return false;
  }
}

thps::LauncherPointerButtonKind LauncherPointerButtonKindFromSdl(
    Uint8 button) {
  if (button == SDL_BUTTON_LEFT)
    return thps::LauncherPointerButtonKind::Primary;
  if (button == SDL_BUTTON_RIGHT)
    return thps::LauncherPointerButtonKind::Secondary;
  return thps::LauncherPointerButtonKind::Other;
}

#ifdef THPS_P8_GUI_TEST_HOOKS
// One scripted-driver action. Fixed words, plus nav:/press:/wait:/shot:/report:
// with a constrained argument, so an environment variable can never smuggle in
// anything the UI could not already do.
bool IsSafeTestName(const std::string& name) {
  if (name.empty() || name.size() > 200) return false;
  for (unsigned char c : name) {
    if (!(std::isalnum(c) || c == '_' || c == '-' || c == '.' || c == '/'))
      return false;
  }
  return name.find("..") == std::string::npos;
}

bool IsValidTestAction(const std::string& action,
                       const std::vector<std::string>& allowed) {
  if (std::find(allowed.begin(), allowed.end(), action) != allowed.end())
    return true;
  const auto colon = action.find(':');
  if (colon == std::string::npos) return false;
  const std::string verb = action.substr(0, colon);
  const std::string arg = action.substr(colon + 1);
  if (verb == "nav")
    return arg == "up" || arg == "down" || arg == "left" || arg == "right";
  if (verb == "press")
    return arg == "a" || arg == "b" || arg == "x" || arg == "y" ||
           arg == "lb" || arg == "rb";
  if (verb == "wait") {
    if (arg.empty() || arg.size() > 4) return false;
    return std::all_of(arg.begin(), arg.end(),
                       [](unsigned char c) { return std::isdigit(c) != 0; });
  }
  if (verb == "waitms") {
    if (arg.empty() || arg.size() > 5) return false;
    return std::all_of(arg.begin(), arg.end(),
                       [](unsigned char c) { return std::isdigit(c) != 0; });
  }
  if (verb == "key")
    return arg == "escape" || arg == "r" || arg == "h" || arg == "pageup" ||
           arg == "pagedown" || arg == "up" || arg == "down" || arg == "left" ||
           arg == "right" || arg == "return";
  if (verb == "shot" || verb == "report") return IsSafeTestName(arg);
  return false;
}

SDL_GamepadButton TestButtonFor(const std::string& name) {
  if (name == "up") return SDL_GAMEPAD_BUTTON_DPAD_UP;
  if (name == "down") return SDL_GAMEPAD_BUTTON_DPAD_DOWN;
  if (name == "left") return SDL_GAMEPAD_BUTTON_DPAD_LEFT;
  if (name == "right") return SDL_GAMEPAD_BUTTON_DPAD_RIGHT;
  if (name == "a") return SDL_GAMEPAD_BUTTON_SOUTH;
  if (name == "b") return SDL_GAMEPAD_BUTTON_EAST;
  if (name == "x") return SDL_GAMEPAD_BUTTON_WEST;
  if (name == "y") return SDL_GAMEPAD_BUTTON_NORTH;
  if (name == "lb") return SDL_GAMEPAD_BUTTON_LEFT_SHOULDER;
  return SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER;
}

constexpr SDL_JoystickID kTestPadId = 0x7e57;
#endif

}  // namespace

int main(int argc, char** argv) {
#ifdef THPS_P8_GUI_TEST_HOOKS
  // Bounded offscreen-only integration driver. Each explicit action traverses
  // the real UI after a rendered frame; ordinary launches never enter it.
  // Compiled only when THPS_P8_GUI_TEST_HOOKS is set (dev/test configure);
  // release and portable builds carry none of it.
  std::vector<std::string> test_actions;
  if (const char* sequence = SDL_getenv("THPS_P8_GUI_TEST_ACTIONS")) {
    const char* driver = SDL_getenv("SDL_VIDEODRIVER");
    std::size_t sequence_size = 0;
    while (sequence_size <= 2048 && sequence[sequence_size]) ++sequence_size;
    const std::string text(sequence, std::min(sequence_size, std::size_t{2048}));
    if (!driver || std::strcmp(driver, "offscreen") != 0 || text.empty() ||
        sequence_size > 2048) {
      std::fprintf(stderr, "thps_p8_gui: invalid offscreen test action sequence\n");
      return 2;
    }
    const std::vector<std::string> allowed = {
        "play", "back", "quit", "test_modal_stop_copying", "test_space_freed",
        "prep_start", "prep_stop", "prep_back"};
    for (std::size_t begin = 0; begin <= text.size();) {
      const auto end = text.find(',', begin);
      const auto action = text.substr(begin, end - begin);
      if (test_actions.size() == 96 || !IsValidTestAction(action, allowed)) {
        std::fprintf(stderr, "thps_p8_gui: invalid offscreen test action\n");
        return 2;
      }
      test_actions.push_back(action);
      if (end == std::string::npos) break;
      begin = end + 1;
    }
  }
#endif
  const std::filesystem::path portable_dir = thps::platform::SelfDir();
  // Started from an AppImage: give that file its icon in Dolphin and on the desktop (see
  // appimage_thumbnail.h; SteamOS has no libappimage for the AppImage thumbnailer).
  thps::WriteOwnAppImageThumbnails(portable_dir);
  std::vector<std::string_view> arguments;
  // `--print-launch-argv` (before any `--`) is consumed here so the profile and
  // locale parsers never see it: headless, it prints the argv Play would hand
  // to the supervisor and exits (see PrintLaunchArgv below).
  bool print_launch_argv = false;
  bool passthrough = false;
  for (int i = 1; i < argc; ++i) {
    const std::string_view argument(argv[i]);
    if (argument == "--") passthrough = true;
    if (!passthrough && argument == "--print-launch-argv") {
      print_launch_argv = true;
      continue;
    }
    arguments.emplace_back(argument);
  }
  // The printed argv is parsed byte for byte by thps-p8-run, but this process
  // loads a Vulkan loader (and with it any layer the player's environment
  // enables) to compute the pipeline cook key, and a layer may print to stdout
  // (the validation layer's info line when it logs to a file). So the
  // argv goes out on a private copy of stdout and stdout itself becomes stderr
  // before anything else runs: nothing but the argv can reach the wrapper.
  int launch_argv_channel = -1;
  if (print_launch_argv) {
    launch_argv_channel = thps::platform::ReserveStdoutChannel();
    if (launch_argv_channel < 0) {
      std::fprintf(stderr, "thps_p8_gui: --print-launch-argv: cannot reserve stdout\n");
      return 1;
    }
  }
  // The game, its translator and its pipeline cook need x86-64-v3 (AVX2); this binary does not. Ask the CPU before
  // anything could start them: the launcher then says why Play is closed, and --print-launch-argv refuses, so
  // thps-p8-run's game mode opens the launcher instead of a game that would die on its first AVX2 instruction.
  const std::string cpu_refusal = thps::CpuRefusalSentence(thps::DetectCpuSupport());
  if (!cpu_refusal.empty()) {
    std::fprintf(stderr, "thps_p8_gui: %s\n", cpu_refusal.c_str());
    if (print_launch_argv) return 4;
  }
  const thps::LauncherLocaleCliResult locale_cli =
      thps::ParseLauncherLocaleCli(arguments);
  if (!locale_cli.ok) {
    std::fprintf(stderr, "thps_p8_gui: %s\n", locale_cli.error.c_str());
    return 2;
  }
  thps::ProfileCliResult profile_cli =
      thps::ParseProfileCli(locale_cli.remaining_arguments, portable_dir);
  if (!profile_cli.ok) {
    std::fprintf(stderr, "thps_p8_gui: %s\n", profile_cli.error.c_str());
    return 2;
  }
  const bool direct_play = profile_cli.wants_play;
  // No root flags: the product default. Saves, settings, profiles and per-device
  // caches live under the XDG data dir, never in the (replaceable) install folder;
  // the Deck wrapper passes the same root explicitly. --portable is the opt-out
  // for developers and tests.
  thps::DesktopAdoptionRequest desktop_adoption;
  bool desktop_layout = false;
  if (profile_cli.paths.profiles_root.empty() && !profile_cli.portable_layout) {
    const thps::UserDataEnvironment user_environment = thps::CurrentUserDataEnvironment();
    const thps::UserDataRoot user_root = thps::ResolveDesktopUserDataRoot(user_environment);
    std::string root_error = user_root.error;
    if (!user_root.ok || !thps::EnsureUserDataRootWritable(user_root.root, &root_error)) {
      std::fprintf(stderr, "thps_p8_gui: %s\n", root_error.c_str());
      return 1;
    }
    std::error_code root_ec;
    desktop_layout = true;
    profile_cli.paths.profiles_root = user_root.root / "profiles";
    desktop_adoption = {user_root.root, portable_dir,
                        thps::SelectLegacyRuntimeRoot(user_root.legacy_runtime_roots,
                                                      user_root.root)};
    std::filesystem::create_directories(user_root.root / "cache", root_ec);
    // The disc copy (multi-GB) is part of "the install folder is replaceable": it lives beside
    // the saves, unless this folder already holds one (an existing portable install keeps
    // working in place; nothing is moved). install.toml stays in the folder and is re-adopted
    // by the launcher when a new folder meets an existing game directory.
    if (profile_cli.paths.game_root.empty() &&
        !std::filesystem::exists(portable_dir / "game" / "default.xex", root_ec)) {
      const char* install_root = std::getenv("THPS_P8_ROOT");
      profile_cli.paths.game_root = thps::DesktopGameRoot(
          user_root.root, user_environment, thps::CurrentDesktopPlatform(),
          install_root ? install_root : "");
    }
  }
  thps::ResolvedProfilePaths profile_paths =
      thps::ResolveProfilePaths(profile_cli.paths);
  thps::ProfileSwitchAuthority profile_switch_authority{
      thps::platform::SiblingExe(portable_dir, "thps_p8_gui"), profile_cli,
      locale_cli.locale};

  thps::ProfileMigrationResult profile_migration{.ok = true};
  std::vector<std::filesystem::path> adoption_from;
  if (desktop_layout) {
    const thps::DesktopAdoptionResult adopted =
        thps::AdoptDesktopUserData(profile_paths, desktop_adoption);
    profile_migration.ok = adopted.ok;
    profile_migration.error = adopted.error;
    if (adopted.adopted) adoption_from = adopted.from;
  } else {
    profile_migration = thps::AdoptPortableDefaultProfile(
        profile_paths,
        {.launcher_root = profile_cli.adopt_launcher_root,
         .user_data_root = profile_cli.adopt_user_data_root,
         .merge_into_existing = true});
  }
  if (!profile_migration.ok) {
    std::fprintf(stderr, "thps_p8_gui: default-profile migration failed: %s\n",
                 profile_migration.error.c_str());
    return 2;
  }
  // The Deck's direct-game shortcut uses this same pre-SDL migration gate,
  // then starts the supervisor itself. No video device or launcher window is
  // required merely to hand legacy state to the explicit default profile.
  if (profile_cli.migration_only) return 0;

  if (print_launch_argv) {
    // The same migration gate as the launcher ran above, then the real launch
    // builder and nothing else: no SDL, no window, no worker, no marker write.
    // thps-p8-run's `game` mode starts the supervisor from exactly this argv, so
    // the shortcut and the Play button cannot disagree about a setting.
    thps::LauncherApp headless(nullptr, ResolveAssetRoot() / "ui",
                               std::move(profile_paths),
                               std::move(profile_cli.child_arguments),
                               locale_cli.locale,
                               std::move(profile_switch_authority));
    const std::vector<std::string> launch = headless.HeadlessLaunchArgv();
    if (launch.empty()) {
      std::fprintf(stderr, "thps_p8_gui: --print-launch-argv: the launcher would not "
                           "start the game from these settings (unreadable settings or "
                           "arguments); open the launcher\n");
      return 3;
    }
    // NUL-terminated: an argument may hold any byte but NUL.
    std::string bytes;
    for (const std::string& argument : launch) {
      bytes.append(argument);
      bytes.push_back('\0');
    }
    return thps::platform::WriteStdoutChannel(launch_argv_channel, bytes) ? 0 : 1;
  }

  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
    std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
    return 1;
  }

  // Resolved before the window exists, because the window icon comes out of it.
  const std::filesystem::path assets_for_icon = ResolveAssetRoot();

  WindowGeometry geometry = ResolveWindowGeometry();
#ifdef THPS_P8_GUI_TEST_HOOKS
  // Scripted-driver runs pick their own window size (e.g. 1280x720) so layout
  // gates do not depend on whatever display the offscreen driver invents.
  if (!test_actions.empty()) {
    if (const char* size = SDL_getenv("THPS_P8_GUI_TEST_SIZE")) {
      int w = 0, h = 0;
      if (std::sscanf(size, "%dx%d", &w, &h) == 2 && w >= 320 && h >= 240 &&
          w <= 4096 && h <= 4096) {
        geometry.width = w;
        geometry.height = h;
        geometry.fullscreen = false;
      } else {
        std::fprintf(stderr, "thps_p8_gui: invalid THPS_P8_GUI_TEST_SIZE\n");
        return 2;
      }
    }
  }
#endif
  SDL_WindowFlags window_flags =
      SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
  if (geometry.fullscreen) window_flags |= SDL_WINDOW_FULLSCREEN;
  SDL_Window* window = SDL_CreateWindow("Project 8 Native", geometry.width,
                                        geometry.height, window_flags);
  if (!window) {
    std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
    SDL_Quit();
    return 1;
  }

  // A project-authored wordmark, never box art: the icon travels in the release
  // archive, and shipping any part of the game's own artwork would put guest
  // content in an artifact whose whole claim is that it carries none.
  //
  // A BMP, loaded by SDL itself rather than a PNG through SDL3_image. The PNG
  // version failed with "Unsupported image format" on a Windows build whose
  // package DID ship libpng beside it - SDL3_image resolves its codecs by
  // dlopen'ing them under names that vary by packaging, and the icon is not
  // worth depending on that. SDL_LoadBMP has no codec, no dynamic load and no
  // packaging question.
  //
  // Best-effort. A missing or unreadable icon is a cosmetic loss and must not
  // stop the launcher, which is why nothing here returns.
  {
    const std::filesystem::path icon_path = assets_for_icon / "ui" / "icon.bmp";
    if (SDL_Surface* icon = SDL_LoadBMP(icon_path.string().c_str())) {
      SDL_SetWindowIcon(window, icon);
      SDL_DestroySurface(icon);
    } else {
      std::fprintf(stderr, "thps_p8_gui: no window icon at %s (%s)\n",
                   icon_path.string().c_str(), SDL_GetError());
    }
  }

  SDL_Renderer* renderer = SDL_CreateRenderer(window, nullptr);
  if (!renderer) {
    std::fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 1;
  }
  SDL_SetRenderVSync(renderer, 1);

  CountingSystemInterface system_interface(window);
  Rml::SetSystemInterface(&system_interface);
  // The stock backend. In test-hook builds running the scripted offscreen
  // driver on SDL's software renderer it is swapped for a straight-alpha
  // equivalent (see test_render_interface.h); release rendering is untouched.
  std::unique_ptr<RenderInterface_SDL> render_owner;
#ifdef THPS_P8_GUI_TEST_HOOKS
  bool straight_alpha_test_render = false;
  {
    const char* renderer_name = SDL_GetRendererName(renderer);
    if (!test_actions.empty() && renderer_name &&
        std::strcmp(renderer_name, "software") == 0) {
      render_owner = std::make_unique<StraightAlphaTestRenderInterface>(renderer);
      straight_alpha_test_render = true;
    }
  }
#endif
  if (!render_owner) render_owner = std::make_unique<RenderInterface_SDL>(renderer);
  RenderInterface_SDL& render_interface = *render_owner;
  Rml::SetRenderInterface(&render_interface);

  if (!Rml::Initialise()) {
    std::fprintf(stderr, "Rml::Initialise failed\n");
    return 1;
  }

  const std::filesystem::path& assets = assets_for_icon;
  const std::filesystem::path ui = assets / "ui";

  // Loaded before any document: a document that references a missing family
  // silently falls back and the layout is wrong in ways that read as bad RCSS.
  const struct { const char* file; bool fallback; } faces[] = {
      // Direction A: Inter for the UI, Space Grotesk for display/title/heading,
      // one static instance per weight the token sheets use. Noto Sans Regular is
      // the fallback face for glyphs those two lack (pseudo-locale accents, and
      // any later translation outside their Latin/Greek/Cyrillic coverage).
      {"fonts/Inter-Regular.ttf", false},
      {"fonts/Inter-SemiBold.ttf", false},
      {"fonts/SpaceGrotesk-SemiBold.ttf", false},
      {"fonts/SpaceGrotesk-Bold.ttf", false},
      {"fonts/NotoSans-Regular.ttf", true},
      {"fonts/NotoSansMono-Regular.ttf", false},
      // Button icons for the prompt chips (Kenney Input Prompts 1.5, CC0): one
      // family per pad, glyphs at private-use codepoints (launcher_prompts.cpp).
      {"fonts/kenney/xbox.ttf", false},
      {"fonts/kenney/ps.ttf", false},
      {"fonts/kenney/switch.ttf", false},
  };
  for (const auto& face : faces) {
    const std::string path = (ui / face.file).string();
    if (!Rml::LoadFontFace(path, face.fallback)) {
      std::fprintf(stderr, "failed to load font face: %s\n", path.c_str());
      return 1;
    }
  }

  // Seeded from the geometry actually requested, so a SDL_GetWindowSizeInPixels
  // that declines to answer leaves the context sized like the window rather
  // than like a constant that has nothing to do with it.
  int pixel_w = geometry.width;
  int pixel_h = geometry.height;
  SDL_GetWindowSizeInPixels(window, &pixel_w, &pixel_h);

  Rml::Context* context = Rml::CreateContext("launcher", Rml::Vector2i(pixel_w, pixel_h));
  if (!context) {
    std::fprintf(stderr, "Rml::CreateContext failed\n");
    return 1;
  }
  context->SetDensityIndependentPixelRatio(SDL_GetWindowDisplayScale(window));

  // The portable directory is wherever the executable lives: the install is a
  // folder, not a set of XDG paths.
  thps::LauncherApp app(context, ui, std::move(profile_paths),
                        std::move(profile_cli.child_arguments),
                        locale_cli.locale, std::move(profile_switch_authority));
  app.SetBaseDisplayScale(SDL_GetWindowDisplayScale(window));
  if (!adoption_from.empty()) app.SetAdoptionNotice(adoption_from, desktop_adoption.root);
  if (!profile_cli.disc_search_dir.empty()) app.SetDiscSearchDir(profile_cli.disc_search_dir);
  if (!cpu_refusal.empty()) app.SetCpuRefusal(cpu_refusal);
  if (!app.Initialise()) {
    std::fprintf(stderr, "thps_p8_gui: could not initialise the launcher\n");
    return 1;
  }
  {
    Rml::ElementDocument* shell =
#if defined(_WIN32)
        // RmlUi resolves a document's relative references (icons/...) through a URL with '/' separators: a backslash path loses the
        // directory and the icons resolve against the working directory (the launcher's mark was blank on Windows).
        context->LoadDocument((ui / "shell.rml").generic_string());
#else
        context->LoadDocument((ui / "shell.rml").string());
#endif
    if (!shell) {
      std::fprintf(stderr, "failed to load %s\n",
                   (ui / "shell.rml").string().c_str());
      return 1;
    }
    shell->Show();
    if (!app.EnableShell(shell)) {
      std::fprintf(stderr, "thps_p8_gui: could not enable the launcher shell\n");
      return 1;
    }
  }
  if (profile_cli.show_profiles && !app.ShowProfilesAtStartup()) {
    std::fprintf(stderr,
                 "thps_p8_gui: --show-profiles authority is unavailable\n");
    return 2;
  }

  // The gate the old stack never had. Anything that failed to parse has already
  // reported itself by this point, so this is the earliest place the answer is
  // known and the loudest place to say it.
  std::printf("thps_p8_gui: RmlUi %s, document loaded with %d warning(s), %d error(s)\n",
              THPS_P8_GUI_RMLUI_COMMIT, system_interface.warnings(), system_interface.errors());
  if (const char* strict = SDL_getenv("THPS_P8_GUI_STRICT")) {
    if (strict[0] == '1' && (system_interface.warnings() || system_interface.errors())) {
      std::fprintf(stderr, "thps_p8_gui: refusing to run with RCSS/RML diagnostics (STRICT)\n");
      return 2;
    }
  }
  if (SDL_getenv("THPS_P8_GUI_EXIT_AFTER_LOAD")) {
    Rml::Shutdown();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return (system_interface.warnings() || system_interface.errors()) ? 2 : 0;
  }

  // Test hook. Synthetic clicks are unreliable under a bare X server with no
  // window manager, so the handoff path needs a way to be exercised that does
  // not depend on one. Drives the real action, not a shortcut around it.
#ifdef THPS_P8_GUI_TEST_HOOKS
  if (const char* action = SDL_getenv("THPS_P8_GUI_TEST_ACTION")) {
    app.OnAction(action);
  }
#endif
  if (direct_play && app.IsInstalled()) {
    app.OnAction("play");
  }
  bool test_failure = false;
#ifdef THPS_P8_GUI_TEST_HOOKS
  const auto test_trace = [&](std::size_t step, const char* action) {
    const auto* focus = context->GetFocusElement();
    std::string nav = app.DebugNavSummary();
    // v1 traces carry wall-clock milliseconds so a driver test can measure the
    // Starting hold against the supervisor stub's own timestamp.
    if (!nav.empty()) {
      nav += " t=" + std::to_string(
          std::chrono::duration_cast<std::chrono::milliseconds>(
              std::chrono::system_clock::now().time_since_epoch()).count());
    }
    std::printf("thps_p8_gui_test: step=%zu action=%s state=%d launch=%d quit=%d focus=%s%s%s\n",
                step, action, static_cast<int>(app.state()), app.should_launch(),
                app.quit_requested(), focus ? focus->GetId().c_str() : "none",
                nav.empty() ? "" : " ", nav.c_str());
    std::fflush(stdout);
  };
  std::size_t test_step = 0;
  std::size_t test_wait = 0;
  // `waitms:N` holds the script for N wall-clock milliseconds while frames keep
  // being drawn and polled (the home-status 1 s repoll is wall-clock, not frames).
  std::chrono::steady_clock::time_point test_wait_until{};
  if (!test_actions.empty()) test_trace(0, "initial");
#endif

  std::unordered_map<SDL_JoystickID, SDL_Gamepad*> pads;
  thps::LauncherInputSourceTracker input_sources;
  thps::LauncherStickNavigationPolicy stick_navigation;
  thps::LauncherScrollPolicy right_stick_scroll;
  const auto dispatch_stick_navigation =
      [&](const thps::LauncherNavigationEvent& navigation) {
        if (input_sources.ActivateGamepad(navigation.device))
          app.SetInputPromptSource(input_sources.snapshot());
        app.NoteOtherInput();
        const Rml::Input::KeyIdentifier key =
            StickDirectionToKey(navigation.direction);
        // Every edge or repeat is one complete pulse, so release, ownership
        // transfer, or disconnect can never strand RmlUi in a pressed state.
        context->ProcessKeyDown(key, 0);
        context->ProcessKeyUp(key, 0);
      };
  int pad_count = 0;
  if (SDL_JoystickID* ids = SDL_GetGamepads(&pad_count)) {
    for (int i = 0; i < pad_count; ++i) {
      if (SDL_Gamepad* pad = SDL_OpenGamepad(ids[i])) {
        pads[ids[i]] = pad;
        input_sources.ConnectGamepad(ids[i],
                                     LauncherGamepadPromptStyleFor(pad));
        stick_navigation.ConnectGamepad(ids[i]);
        right_stick_scroll.ConnectGamepad(ids[i]);
      }
    }
    SDL_free(ids);
  }
#ifdef THPS_P8_GUI_TEST_HOOKS
  // Scripted nav/press actions arrive as real SDL gamepad events from one
  // synthetic pad, so they take exactly the path a controller takes.
  if (!test_actions.empty()) {
    input_sources.ConnectGamepad(
        kTestPadId,
        thps::LauncherGamepadPromptStyleForLabels(
            thps::LauncherFaceButtonLabel::A, thps::LauncherFaceButtonLabel::B));
    stick_navigation.ConnectGamepad(kTestPadId);
    right_stick_scroll.ConnectGamepad(kTestPadId);
  }
#endif
  std::printf("thps_p8_gui: %d gamepad(s) connected at start\n", pad_count);

  bool running = true;
  while (running) {
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
      switch (ev.type) {
        case SDL_EVENT_QUIT:
          running = false;
          break;

        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
          context->SetDimensions(Rml::Vector2i(ev.window.data1, ev.window.data2));
          // The launcher owns the final ratio: display scale x the text size.
          app.SetBaseDisplayScale(SDL_GetWindowDisplayScale(window));
          break;

        // Hotplug: a pad connected after launch must work without a restart,
        // because the common case is picking the controller up after the
        // window is already open.
        case SDL_EVENT_GAMEPAD_ADDED:
          if (const auto existing = pads.find(ev.gdevice.which);
              existing != pads.end()) {
            input_sources.ConnectGamepad(
                ev.gdevice.which,
                LauncherGamepadPromptStyleFor(existing->second));
            stick_navigation.ConnectGamepad(ev.gdevice.which);
            right_stick_scroll.ConnectGamepad(ev.gdevice.which);
            break;
          }
          if (SDL_Gamepad* pad = SDL_OpenGamepad(ev.gdevice.which)) {
            pads[ev.gdevice.which] = pad;
            input_sources.ConnectGamepad(
                ev.gdevice.which, LauncherGamepadPromptStyleFor(pad));
            stick_navigation.ConnectGamepad(ev.gdevice.which);
            right_stick_scroll.ConnectGamepad(ev.gdevice.which);
            std::printf("thps_p8_gui: gamepad connected: %s\n", SDL_GetGamepadName(pad));
          }
          break;

        case SDL_EVENT_GAMEPAD_REMOVED:
          if (auto it = pads.find(ev.gdevice.which); it != pads.end()) {
            SDL_CloseGamepad(it->second);
            pads.erase(it);
            std::printf("thps_p8_gui: gamepad disconnected\n");
          }
          if (input_sources.DisconnectGamepad(ev.gdevice.which))
            app.SetInputPromptSource(input_sources.snapshot());
          (void)stick_navigation.DisconnectGamepad(ev.gdevice.which);
          (void)right_stick_scroll.DisconnectGamepad(ev.gdevice.which);
          break;

        case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
          std::optional<thps::LauncherNavigationEvent> navigation;
          if (ev.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX) {
            navigation = stick_navigation.ObserveLeftAxis(
                ev.gaxis.which, thps::LauncherStickAxis::Horizontal,
                ev.gaxis.value,
                thps::LauncherStickNavigationPolicy::Clock::now());
          } else if (ev.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) {
            navigation = stick_navigation.ObserveLeftAxis(
                ev.gaxis.which, thps::LauncherStickAxis::Vertical,
                ev.gaxis.value,
                thps::LauncherStickNavigationPolicy::Clock::now());
          }
          if (ev.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHTY)
            right_stick_scroll.ObserveRightVertical(ev.gaxis.which,
                                                    ev.gaxis.value);
          if (navigation) dispatch_stick_navigation(*navigation);
          // Preserve the original event path exactly once. The pinned RmlUi
          // backend currently ignores controller axes, but it still owns all
          // SDL events that this launcher does not consume outright.
          RmlSDL::InputEventHandler(context, window, ev);
          break;
        }

        case SDL_EVENT_GAMEPAD_BUTTON_DOWN: {
          // East is Back everywhere in this UI, and RmlUi has no default action
          // for KI_ESCAPE, so it would fall into the void if left to the
          // document. Handled here rather than mapped to a key.
          //
          // B raises a Back *intent*: the navigation core decides whether that
          // pops, closes, asks, or arms a quit. It never cancels work itself.
          // v1 also turns X/Y/LB/RB into one-shot intents.
          if (const auto intent = PadIntentFor(ev.gbutton.button)) {
            if (input_sources.ActivateGamepad(ev.gbutton.which))
              app.SetInputPromptSource(input_sources.snapshot());
            app.OnIntent(*intent);
            break;
          }
          const Rml::Input::KeyIdentifier key =
              GamepadButtonToKey(ev.gbutton.button);
          if (key != Rml::Input::KI_UNKNOWN) {
            if (input_sources.ActivateGamepad(ev.gbutton.which))
              app.SetInputPromptSource(input_sources.snapshot());
            app.NoteOtherInput();
            const int modifier =
                (ev.gbutton.button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) ? Rml::Input::KM_SHIFT : 0;
            context->ProcessKeyDown(key, modifier);
          }
          break;
        }

        case SDL_EVENT_GAMEPAD_BUTTON_UP: {
          (void)input_sources.ObserveRelease();
          const Rml::Input::KeyIdentifier key =
              GamepadButtonToKey(ev.gbutton.button);
          if (key != Rml::Input::KI_UNKNOWN) {
            context->ProcessKeyUp(key, 0);
          }
          break;
        }

        case SDL_EVENT_KEY_UP: {
          (void)input_sources.ObserveRelease();
          const auto disposition = thps::ClassifyLauncherKeyEvent(
              KeyKindFor(ev.key.key), thps::LauncherKeyPhase::Up,
              ev.key.repeat);
          if (disposition == thps::LauncherKeyDisposition::ForwardToDocument)
            RmlSDL::InputEventHandler(context, window, ev);
          break;
        }

        case SDL_EVENT_MOUSE_BUTTON_UP: {
          (void)input_sources.ObserveRelease();
          const auto disposition = thps::ClassifyLauncherPointerButtonEvent(
              LauncherPointerButtonKindFromSdl(ev.button.button),
              thps::LauncherPointerButtonPhase::Up);
          if (disposition ==
              thps::LauncherPointerDisposition::ForwardToDocument)
            RmlSDL::InputEventHandler(context, window, ev);
          break;
        }

        case SDL_EVENT_KEY_DOWN: {
          const auto disposition = thps::ClassifyLauncherKeyEvent(
              KeyKindFor(ev.key.key), thps::LauncherKeyPhase::Down,
              ev.key.repeat);
          if (disposition != thps::LauncherKeyDisposition::Consume &&
              IsActionableLauncherKey(ev.key.key) &&
              input_sources.ActivateKeyboard())
            app.SetInputPromptSource(input_sources.snapshot());
          if (const auto intent = IntentForDisposition(disposition)) {
            app.OnIntent(*intent);
          } else if (disposition ==
                     thps::LauncherKeyDisposition::ForwardToDocument) {
            app.NoteOtherInput();
            RmlSDL::InputEventHandler(context, window, ev);
          }
          break;
        }

        case SDL_EVENT_MOUSE_BUTTON_DOWN: {
          const auto button =
              LauncherPointerButtonKindFromSdl(ev.button.button);
          const auto disposition = thps::ClassifyLauncherPointerButtonEvent(
              button, thps::LauncherPointerButtonPhase::Down);
          if (button != thps::LauncherPointerButtonKind::Other &&
              input_sources.ActivateMouseButton())
            app.SetInputPromptSource(input_sources.snapshot());
          if (disposition == thps::LauncherPointerDisposition::DispatchBack)
            app.OnIntent(thps::LauncherIntent::Back);
          else if (disposition ==
                   thps::LauncherPointerDisposition::ForwardToDocument)
            RmlSDL::InputEventHandler(context, window, ev);
          break;
        }

        case SDL_EVENT_MOUSE_MOTION:
          if (input_sources.ActivateMouseMotion(ev.motion.xrel, ev.motion.yrel))
            app.SetInputPromptSource(input_sources.snapshot());
          RmlSDL::InputEventHandler(context, window, ev);
          break;

        case SDL_EVENT_MOUSE_WHEEL:
          if (input_sources.ActivateMouseWheel(ev.wheel.x, ev.wheel.y))
            app.SetInputPromptSource(input_sources.snapshot());
          RmlSDL::InputEventHandler(context, window, ev);
          break;

        default:
          RmlSDL::InputEventHandler(context, window, ev);
          break;
      }
    }

    // Drains the file-dialog handoff, which SDL may have completed on another
    // thread. Nothing outside this call touches RmlUi off the main thread.
    app.Poll();
    if (app.quit_requested()) running = false;

    if (running && !app.quit_requested()) {
      if (const auto repeat = stick_navigation.PollRepeat(
              thps::LauncherStickNavigationPolicy::Clock::now()))
        dispatch_stick_navigation(*repeat);
    }

    if (running && !app.quit_requested()) {
      const float scroll = right_stick_scroll.Poll(
          thps::LauncherScrollPolicy::Clock::now());
      if (scroll != 0.0f) app.ScrollFocusedViewport(scroll);
    }

    context->Update();

    SDL_SetRenderDrawColor(renderer, 12, 18, 28, 255);
    SDL_RenderClear(renderer);
    render_interface.BeginFrame();
#ifdef THPS_P8_GUI_TEST_HOOKS
    if (straight_alpha_test_render)
      static_cast<StraightAlphaTestRenderInterface&>(render_interface)
          .UseStraightAlphaDrawState();
#endif
    context->Render();
    render_interface.EndFrame();
#ifdef THPS_P8_GUI_TEST_HOOKS
    if (!test_actions.empty()) {
      if (const char* shots = SDL_getenv("THPS_P8_GUI_TEST_SHOTS")) {
        const auto path = std::filesystem::path(shots) /
                          ("frame-" + std::to_string(test_step) + ".png");
        SDL_Surface* frame = SDL_RenderReadPixels(renderer, nullptr);
        if (!frame || !IMG_SavePNG(frame, path.string().c_str())) {
          std::fprintf(stderr, "thps_p8_gui: offscreen test screenshot failed\n");
          SDL_DestroySurface(frame);
          app.OnAction("quit");
          test_failure = true;
          running = false;
        } else {
          SDL_DestroySurface(frame);
        }
      }
    }
    // Actions run after the frame is drawn and before it is presented, so
    // shot:/report: see exactly the pixels and layout of the current frame.
    if (running && !test_actions.empty() && !app.quit_requested()) {
      if (test_wait > 0) {
        --test_wait;
      } else if (std::chrono::steady_clock::now() < test_wait_until) {
        // still waiting out a waitms
      } else if (test_step < test_actions.size()) {
        const std::string action = test_actions[test_step++];
        const auto colon = action.find(':');
        const std::string verb =
            colon == std::string::npos ? action : action.substr(0, colon);
        const std::string arg =
            colon == std::string::npos ? std::string{} : action.substr(colon + 1);
        const auto test_path = [&](const std::string& name,
                                   const char* extension) {
          std::filesystem::path path(name);
          if (path.is_absolute()) return path;
          const char* base = SDL_getenv("THPS_P8_GUI_TEST_SHOTS");
          path = std::filesystem::path(base ? base : ".") / path;
          if (path.extension().empty()) path += extension;
          return path;
        };
        if (verb == "nav" || verb == "press") {
          const SDL_GamepadButton button = TestButtonFor(arg);
          for (const bool down : {true, false}) {
            SDL_Event synthetic{};
            synthetic.type = down ? SDL_EVENT_GAMEPAD_BUTTON_DOWN
                                  : SDL_EVENT_GAMEPAD_BUTTON_UP;
            synthetic.gbutton.which = kTestPadId;
            synthetic.gbutton.button = static_cast<Uint8>(button);
            synthetic.gbutton.down = down;
            SDL_PushEvent(&synthetic);
          }
        } else if (verb == "key") {
          const SDL_Keycode keycode =
              arg == "escape" ? SDLK_ESCAPE : arg == "r" ? SDLK_R
              : arg == "h" ? SDLK_H : arg == "pageup" ? SDLK_PAGEUP
              : arg == "up" ? SDLK_UP : arg == "down" ? SDLK_DOWN
              : arg == "left" ? SDLK_LEFT : arg == "right" ? SDLK_RIGHT
              : arg == "return" ? SDLK_RETURN
                                                       : SDLK_PAGEDOWN;
          for (const bool down : {true, false}) {
            SDL_Event synthetic{};
            synthetic.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
            synthetic.key.key = keycode;
            synthetic.key.down = down;
            synthetic.key.repeat = false;
            SDL_PushEvent(&synthetic);
          }
        } else if (verb == "wait") {
          test_wait = static_cast<std::size_t>(std::atoi(arg.c_str()));
        } else if (verb == "waitms") {
          test_wait_until = std::chrono::steady_clock::now() +
                            std::chrono::milliseconds(std::atoll(arg.c_str()));
        } else if (verb == "shot") {
          const auto path = test_path(arg, ".png");
          SDL_Surface* frame = SDL_RenderReadPixels(renderer, nullptr);
          if (!frame || !IMG_SavePNG(frame, path.string().c_str())) {
            std::fprintf(stderr, "thps_p8_gui: shot:%s failed\n", arg.c_str());
            test_failure = true;
            running = false;
          }
          SDL_DestroySurface(frame);
        } else if (verb == "report") {
          const auto path = test_path(arg, ".json");
          const std::string json =
              thps::BuildLayoutReportJson(context, 12, 18, 28);
          std::FILE* out = std::fopen(path.string().c_str(), "wb");
          if (!out || std::fwrite(json.data(), 1, json.size(), out) != json.size()) {
            std::fprintf(stderr, "thps_p8_gui: report:%s failed\n", arg.c_str());
            test_failure = true;
            running = false;
          }
          if (out) std::fclose(out);
        } else {
          app.OnAction(action);
        }
        test_trace(test_step, action.c_str());
      } else {
        app.OnAction("quit");
        test_trace(++test_step, "quit");
        // Recovery screens may deliberately ignore generic quit. The test
        // driver still has a hard frame bound and cannot grant a handoff.
        running = false;
      }
      if (app.quit_requested()) running = false;
    }
#endif
    SDL_RenderPresent(renderer);
  }

  for (auto& [id, pad] : pads) {
    (void)id;
    SDL_CloseGamepad(pad);
  }
  const std::vector<std::string> launch = test_failure
      ? std::vector<std::string>{} : app.LaunchArgv();

  const bool launch_requested = app.should_launch();

  Rml::Shutdown();
  SDL_DestroyRenderer(renderer);
  SDL_DestroyWindow(window);
  SDL_Quit();

  if (launch.empty() && launch_requested && !test_failure) {
    // v1 refuses to start Starting on an empty argv (it raises the Launch
    // problem modal first), so this is only reachable if the settings changed
    // between that check and here. Say so rather than vanishing silently.
    std::fprintf(stderr, "thps_p8_gui: the game could not be started: the launch "
                         "arguments could not be built. Nothing was changed.\n");
    return 3;
  }
  if (!launch.empty()) {
    // Replace this process rather than becoming its parent. The GUI is one-shot
    // and never returns, so there is nothing for it to wait for, and on POSIX
    // replacing the image means no orphaned parent is left holding the window's
    // GPU file descriptors while the game runs. Windows cannot replace an
    // image and spawns instead - platform_windows.inc says why that still
    // answers the same concern.
    //
    // After Rml::Shutdown and SDL_Quit on purpose: the handoff must not inherit
    // a live renderer.
#ifdef THPS_P8_GUI_TEST_HOOKS
    // A scripted run never re-executes itself for a profile switch (the new
    // process would inherit the script and loop); it reports the argv instead.
    if (!test_actions.empty() && app.profile_switch_requested()) {
      std::printf("thps_p8_gui: profile switch handoff:");
      for (const std::string& argument : launch) std::printf(" [%s]", argument.c_str());
      std::printf("\n");
      std::fflush(stdout);
      return 0;
    }
#endif
    std::printf("thps_p8_gui: handing off to %s\n", launch[0].c_str());
    std::fflush(stdout);
    thps::platform::ExecReplace(launch);  // does not return
  }
  return test_failure ? 2 : 0;
}
