#include "launcher_app.h"
#include "user_data_root.h"

#include "profile_cli.h"
#include "native_translation_set.h"

#include "common/supported_dumps.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iterator>
#include <utility>

#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/Input.h>
#include <RmlUi/Core/Elements/ElementFormControl.h>
#include <RmlUi/Core/StringUtilities.h>

namespace thps {
namespace {
// This version still has its Prepare graphics step ahead of it (the set or its cook).
bool PrepareNeeded(TranslationStatus status) {
  return status == TranslationStatus::Needed || status == TranslationStatus::Stale ||
         status == TranslationStatus::Damaged;
}

// The shell's own click listener: tab buttons and modal choices announce
// themselves by id.
class ShellListener final : public Rml::EventListener {
 public:
  explicit ShellListener(LauncherApp* app) : app_(app) {}
  void ProcessEvent(Rml::Event& event) override {
    Rml::Element* element = event.GetTargetElement();
    while (element) {
      const Rml::String id = element->GetId();
      if (!id.empty()) {
        app_->OnShellAction(id);
        return;
      }
      element = element->GetParentNode();
    }
  }

 private:
  LauncherApp* app_;
};

// Left/Right on a Settings row change its value. A key, the D-pad and a
// stick pulse all arrive as the same RmlUi keydown, so one listener covers every
// input. It runs before the document's own spatial navigation and stops the
// event only when it handled it.
class ShellKeyListener final : public Rml::EventListener {
 public:
  explicit ShellKeyListener(LauncherApp* app) : app_(app) {}
  void ProcessEvent(Rml::Event& event) override {
    const int key = event.GetParameter<int>("key_identifier", 0);
    if (app_->OnShellKey(key)) event.StopPropagation();
  }

 private:
  LauncherApp* app_;
};

std::int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

constexpr NavSection kShellTabs[] = {NavSection::Play, NavSection::Settings,
                                     NavSection::Profiles, NavSection::Help};

// The recovery button the settings-recovery gate's focus_id names.
const char* RecoveryV1Id(const char* gate_id) {
  const std::string id = gate_id ? gate_id : "";
  if (id == "recovery_continue") return "rec_continue";
  if (id == "recovery_restore_previous") return "rec_restore";
  return "rec_retry";
}

std::string TabId(NavSection section) {
  return std::string("tab_") + NavSectionName(section);
}

// The setup page's "install the disc found here" buttons: setup_install_nearby,
// then setup_install_nearby_1 .. _3 when several supported images sit there
// (setup.rml). The first-run scan probes no more candidates than this.
constexpr std::size_t kMaxNearbyDiscs = 4;

std::string NearbyButtonId(std::size_t index) {
  return index == 0 ? std::string("setup_install_nearby")
                    : "setup_install_nearby_" + std::to_string(index);
}

// kMaxNearbyDiscs when `id` is not one of those buttons.
std::size_t NearbyButtonIndex(std::string_view id) {
  for (std::size_t i = 0; i < kMaxNearbyDiscs; ++i)
    if (id == NearbyButtonId(i)) return i;
  return kMaxNearbyDiscs;
}

// SDL's native dialog is asynchronous. One allocation owns every pointer SDL
// receives, as well as a shared mailbox that remains valid if LauncherApp is
// destroyed before the callback. PendingPick's single-flight gate prevents a
// second allocation until this callback's result has been consumed.
struct DialogRequest {
  DialogRequest(std::shared_ptr<PendingPick> pending, std::string disc_image,
                std::string all_files)
      : pending(std::move(pending)),
        disc_image_name(std::move(disc_image)),
        all_files_name(std::move(all_files)) {
    filters[0] = {disc_image_name.c_str(), "iso;img"};
    filters[1] = {all_files_name.c_str(), "*"};
  }

  std::shared_ptr<PendingPick> pending;
  std::string disc_image_name;
  std::string all_files_name;
  SDL_DialogFileFilter filters[2]{};
};

// Sizes in the units a player thinks in. GB, not GiB: this number sits next to
// what a file manager says about the same drive, and disagreeing with it by 7%
// would read as a bug in the launcher.
std::string HumanBytes(std::uint64_t bytes) {
  char buf[64];
  const double gb = double(bytes) / 1e9;
  if (gb >= 1.0) {
    std::snprintf(buf, sizeof(buf), "%.1f GB", gb);
  } else {
    std::snprintf(buf, sizeof(buf), "%.0f MB", double(bytes) / 1e6);
  }
  return buf;
}

// Extraction writes the disc's own byte count, plus room for the filesystem's
// own overhead and for the install not to land a user at zero free space.
// Deliberately generous: refusing a copy that would have fitted costs the user
// a settings change, and allowing one that does not costs them the whole copy.
constexpr std::uint64_t kSpaceHeadroomBytes = 512ull * 1000 * 1000;

}  // namespace

LauncherApp::LauncherApp(Rml::Context* context, std::filesystem::path ui_dir,
                         ResolvedProfilePaths paths,
                         std::vector<std::string> child_arguments,
                         std::string developer_locale,
                         ProfileSwitchAuthority profile_switch_authority)
    : context_(context),
      ui_dir_(std::move(ui_dir)),
      paths_(std::move(paths)),
      child_arguments_(std::move(child_arguments)),
      profile_switch_authority_(std::move(profile_switch_authority)),
      shader_preparation_session_(profile_switch_authority_.original.shader_preparation,
                                  profile_switch_authority_.original.prepared_shaders.store,
                                  profile_switch_authority_.original.prepared_shaders.request),
      settings_authority_(paths_.settings_file(),
                          {.native_stage = IsNativeStage(paths_.program_root())}),
      settings_recovery_gate_(
          [this] { return settings_authority_.Reload(); },
          [this] { return settings_authority_.HasValidPrevious(); },
          [this] { return settings_authority_.RestorePrevious(); }),
      localization_(LauncherEnglishCatalog()) {
  localization_.SetLocale(IsDeveloperLauncherLocale(developer_locale)
                              ? std::move(developer_locale)
                              : "en");
  localization_subscription_ = localization_.Subscribe(
      [this](LocalizationCatalog::Revision) { RefreshLocalizedCopy(); });
  home_status_ = std::make_unique<HomeStatus>(
      platform::SiblingExe(paths_.program_root(), "thps_p8_launch"));
  verifier_ = std::make_unique<DiscVerifier>(
      platform::SiblingExe(paths_.program_root(), "thps_p8_identify"));
}

LauncherApp::~LauncherApp() {
  // The document can outlive this object in the RmlUi context. Remove its raw
  // listener pointers before releasing their app-owned storage, so constructing
  // a second LauncherApp can never dispatch into the first one.
  if (shell_ && shell_listener_)
    shell_->RemoveEventListener(Rml::EventId::Click, shell_listener_.get());
  shell_listener_.reset();
  localization_.Unsubscribe(localization_subscription_);
  // Closing the window mid-extract used to leave the worker running and the
  // partial bytes on disk. Stop it and join, so the process does not outlive
  // the UI that was reporting on it.
  CancelExtract();
  JoinExtractThread();
}

bool LauncherApp::IsInstalled() const {
  return HasInstalledGame(paths_);
}

bool LauncherApp::Initialise() {
  // Capability membership is an initialization snapshot. Hotplug refreshes
  // both the monitor choices and schema row membership when Settings opens.
  EnumerateDisplays();
  if (!RecomposeSettingsRows()) return false;

  const settings_authority::LoadResult loaded_settings =
      settings_authority_.Reload();
  const bool had_settings =
      loaded_settings.loaded &&
      loaded_settings.store_status == SettingsLoadStatus::Valid;
  for (const auto& diagnostic : loaded_settings.diagnostics) {
    std::fprintf(stderr, "thps_p8_gui: settings%s%s: %s\n",
                 diagnostic.stable_id.empty() ? "" : " [",
                 diagnostic.stable_id.empty()
                     ? ""
                     : (diagnostic.stable_id + "]").c_str(),
                 diagnostic.message.c_str());
  }
  if (!loaded_settings.loaded) {
    PresentSettingsRecovery(loaded_settings);
    return true;
  }
  ApplyAuthoritativeSettings();
  if (!had_settings) SeedHandheldDefaults();
  ContinueOrdinaryStartup();
  return true;
}

void LauncherApp::ContinueOrdinaryStartup() {
  InitTranslation();
  // Before deciding which screen to open on: an install can be complete and
  // still be missing its marker.
  AdoptExistingInstall();
  if (ChooseOrdinaryStartupDestination(IsInstalled()) ==
      LauncherStartupDestination::Home) {
    ReadLastRun();
    RefreshHomeState();
  } else {
    ScanForNearbyDisc();
    SetState(State::kWelcome);
  }
}

void LauncherApp::PresentSettingsRecovery(
    settings_authority::LoadResult result) {
  should_launch_ = false;
  settings_recovery_gate_.Begin(std::move(result));
  SetState(State::kSettingsRecovery);
}

void LauncherApp::RetrySettingsRecovery(bool require_quarantined_incident) {
  const LauncherRecoveryDecision decision = settings_recovery_gate_.Act(
      require_quarantined_incident ? LauncherRecoveryAction::Continue
                                   : LauncherRecoveryAction::Retry);
  if (decision.kind == LauncherRecoveryDecisionKind::Ignored) return;
  if (decision.kind == LauncherRecoveryDecisionKind::RemainBlocked) {
    if (const auto* incident = settings_recovery_gate_.incident()) {
      for (const auto& diagnostic : incident->diagnostics) {
        std::string label = diagnostic.key.empty()
                                ? std::string{}
                                : " [" + diagnostic.key + "]";
        std::string line = diagnostic.line == 0
                               ? std::string{}
                               : " (line " + std::to_string(diagnostic.line) + ")";
        std::fprintf(stderr, "thps_p8_gui: settings recovery%s: %s%s\n",
                     label.c_str(), diagnostic.message.c_str(), line.c_str());
      }
    }
    if (shell_) RenderShell();
    return;
  }
  ApplyAuthoritativeSettings();
  if (decision.seed_handheld_defaults) SeedHandheldDefaults();
  ContinueOrdinaryStartup();
  LeaveRecoveryV1();
}

void LauncherApp::RestorePreviousSettingsRecovery() {
  const LauncherRecoveryDecision decision =
      settings_recovery_gate_.Act(LauncherRecoveryAction::RestorePrevious);
  if (decision.kind == LauncherRecoveryDecisionKind::Ignored) return;
  if (decision.kind == LauncherRecoveryDecisionKind::RemainBlocked) {
    if (shell_) RenderShell();
    return;
  }
  ApplyAuthoritativeSettings();
  ContinueOrdinaryStartup();
  LeaveRecoveryV1();
}

// An already-extracted game directory with no install marker.
//
// WHY THIS EXISTS
//
// IsInstalled() wants two things: `game/default.xex` and `config/install.toml`.
// The marker is written last by the extraction step, deliberately, so that a
// death mid-extract leaves a first-run install rather than a broken one.
//
// That is right for an extraction this launcher performed, and wrong for an
// install that arrived any other way. A portable directory copied from another
// machine, or deployed to a Steam Deck with the disc tree rsync'd in beside it,
// has a complete and valid game and no marker - and the launcher responds by
// asking a handheld with no keyboard to browse for a disc image it already has.
// "Copy the folder to another device and play" is the install model this
// project chose, so the launcher has to recognise the result of it.
//
// The size check is a sanity signal and explicitly NOT an identity check -
// `supported_dumps.h` says xex_size "sharpens the 'truncated' message only".
// Identity stays where it already is: the game's own OnConfigurePaths gate
// hashes default.xex against the same table and exits 3 on a mismatch, and that
// gate guards every way in. All this decides is which screen to open on, so the
// cost of being wrong is a Play button that then refuses with a clear message,
// not a bad launch.
void LauncherApp::AdoptExistingInstall() {
  std::error_code ec;
  if (std::filesystem::exists(paths_.install_metadata_root() / "config" / "install.toml", ec)) {
    return;
  }

  const std::filesystem::path xex = paths_.game_root() / "default.xex";
  if (!std::filesystem::exists(xex, ec)) return;
  const std::uintmax_t size = std::filesystem::file_size(xex, ec);
  if (ec) return;

  bool plausible = false;
  for (const auto& dump : thps::identify::kSupportedDumps) {
    if (size == dump.xex_size) {
      plausible = true;
      break;
    }
  }
  if (!plausible) return;

  std::filesystem::create_directories(paths_.install_metadata_root() / "config", ec);
  const std::filesystem::path file =
      paths_.install_metadata_root() / "config" / "install.toml";
  const std::filesystem::path temp = file.string() + ".new";
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    if (!out) return;
    // `source_image` is provenance only and nothing reads it back; "adopted"
    // records that no image was picked on this machine.
    out << "[install]\ngame_data = \"game\"\nsource_image = \"adopted\"\n";
    if (!out) return;
  }
  std::filesystem::rename(temp, file, ec);
  if (ec) {
    std::filesystem::remove(temp, ec);
    return;
  }
  std::fprintf(stderr, "thps_p8_gui: adopted an existing game directory at %s\n",
               paths_.game_root().string().c_str());
}

// A disc image sitting next to the launcher.
//
// WHY THIS EXISTS
//
// The install is one portable directory, and the intended shape is that a
// player drops their own dump beside it and runs the launcher. Until now the
// only way to say which file that was, was SDL_ShowOpenFileDialog - a file
// browser, driven by a mouse. On a Steam Deck there is no mouse and no
// keyboard, and a directory tree navigated with a trackpad is the worst
// possible first thirty seconds of a port that otherwise plays with a pad.
//
// Scanning is cheap if it is done in the right order. Identity costs about
// 58 ms per candidate - fine once, not fine across a Downloads folder - so the
// size filter runs first and rejects everything that could not be this disc
// before any subprocess is spawned. The retail image is 7.3 GB; a 6 GB floor
// leaves room for a differently-packed dump without admitting a stray ISO.
//
// Deliberately NOT recursive, and deliberately only two directories. A scan
// that wanders is a scan that hashes somebody's entire media library on
// startup, and "why did the launcher take four minutes to open" is a much
// worse bug than "I had to press Browse".
void LauncherApp::ScanForNearbyDisc() {
  // 6 GB. Below this it cannot be an XGD2 image of this title, whatever it is.
  constexpr std::uintmax_t kMinDiscBytes = 6ull * 1000 * 1000 * 1000;

  const std::filesystem::path tool =
      platform::SiblingExe(paths_.program_root(), "thps_p8_identify");
  std::error_code ec;
  if (!std::filesystem::exists(tool, ec)) return;

  std::vector<std::pair<std::uintmax_t, std::filesystem::path>> candidates;
  // An AppImage adds the folder its file sits in (--disc-search-dir): the program
  // folder is then a read-only mount nobody puts a disc in.
  std::vector<std::filesystem::path> dirs = {paths_.program_root(),
                                             paths_.program_root() / "disc"};
  if (!disc_search_dir_.empty()) dirs.insert(dirs.begin(), disc_search_dir_);
  for (const auto& dir : dirs) {
    if (!std::filesystem::is_directory(dir, ec)) continue;
    for (const auto& entry : std::filesystem::directory_iterator(
             dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
      if (ec) break;
      if (!entry.is_regular_file(ec)) continue;
      std::string ext = entry.path().extension().string();
      std::transform(ext.begin(), ext.end(), ext.begin(),
                     [](unsigned char c) { return char(std::tolower(c)); });
      if (ext != ".iso" && ext != ".img") continue;
      const std::uintmax_t size = entry.file_size(ec);
      if (ec || size < kMinDiscBytes) continue;
      candidates.emplace_back(size, entry.path());
    }
  }
  // Largest first: if a directory holds both a full dump and something else
  // over the floor, the full dump is the better first guess.
  std::sort(candidates.begin(), candidates.end(),
            [](const auto& a, const auto& b) { return a.first > b.first; });
  if (candidates.empty()) return;
  if (candidates.size() > kMaxNearbyDiscs) candidates.resize(kMaxNearbyDiscs);

  // The probes (about 58 ms each, at most four) run on the verifier's worker:
  // the first frame no longer waits for them. The result is
  // picked up by PollVerifier(), which reveals the "install this disc" shortcut.
  std::vector<std::string> paths;
  for (const auto& [size, path] : candidates) paths.push_back(path.string());
  (void)verifier_->RequestNearby(std::move(paths));
}

// First-run defaults for a handheld panel.
//
// The game's own default is a 720p borderless window on the primary display,
// which is right on a desktop and wrong on a Steam Deck: a 1280x720 window on
// a 1280x800 panel is neither fullscreen nor comfortably windowed, and there
// is no window manager to fix it with.
//
// 720p fullscreen is the arm chosen here, so the guest renders a video mode
// the 2006 title actually shipped and the compositor letterboxes it. The 16:10
// alternative is offered in Settings; which one becomes the default is a
// question about how the HUD and the FMVs are framed, and that is decided from
// screenshots taken on the hardware rather than from here.
//
// Only ever on first run. A settings file that exists is the player's, and a
// launcher that re-decides display settings behind somebody's back is worse
// than one that guessed wrong once.
//
// Not on macOS: a 13-inch MacBook's built-in panel reports 1280x800 (points, the
// Retina panel's logical size), which is not the hardware this was reasoned
// about. A Mac starts at the native resolution; the player picks another in
// Settings.
void LauncherApp::SeedHandheldDefaults() {
#if defined(__APPLE__)
  return;
#else
  if (displays_.size() < 2) return;  // index 0 is the "Game default" entry

  SDL_DisplayID* ids = nullptr;
  int count = 0;
  ids = SDL_GetDisplays(&count);
  if (!ids || count < 1) {
    if (ids) SDL_free(ids);
    return;
  }
  SDL_Rect bounds{};
  const bool have = SDL_GetDisplayBounds(ids[0], &bounds);
  SDL_free(ids);
  if (!have) return;

  // The Deck's panel exactly. Deliberately not a "small screen" heuristic:
  // seeding settings is a decision, and it should fire on the hardware it was
  // reasoned about rather than on anything that happens to be short.
  if (bounds.w != 1280 || bounds.h != 800) return;

  const auto seed = settings_model_.SeedDeckDefaults();
  if (seed.ok() && PersistSettings(seed.values())) {
    std::fprintf(stderr, "thps_p8_gui: 1280x800 panel detected; defaulting to "
                         "720p fullscreen\n");
  }
#endif
}

void LauncherApp::EnumerateDisplays() {
  displays_.clear();
  // "Game default" first, so the list always has a way back to not choosing.
  // Its index is -1, which RenderArgv reads as "emit no --monitor at all".
  displays_.push_back({-1, localization_.Translate("launcher.value.game_default")});

  int count = 0;
  SDL_DisplayID* ids = SDL_GetDisplays(&count);
  if (!ids) return;
  for (int i = 0; i < count; ++i) {
    const char* name = SDL_GetDisplayName(ids[i]);
    std::string label = name ? name : localization_.Translate("launcher.display.unnamed");
    // The refresh rate is the part that matters here and the part a display's
    // name never carries: the port's frame pacing follows the guest refresh, so
    // "which of my two monitors" is really "60 Hz or 144 Hz".
    if (const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(ids[i])) {
      label = localization_.Format("launcher.display.description",
                                   {{"name", label},
                                    {"width", std::to_string(mode->w)},
                                    {"height", std::to_string(mode->h)},
                                    {"refresh", std::to_string(
                                        int(mode->refresh_rate + 0.5f))}});
    }
    // The game's --monitor counts in SDL's display ordinal, which is the index
    // in this array and NOT the SDL_DisplayID.
    displays_.push_back({i, label});
  }
  SDL_free(ids);
}

void LauncherApp::SetDocumentText(Rml::ElementDocument* document,
                                  const char* element_id,
                                  const std::string& text) {
  if (!document) return;
  if (Rml::Element* e = document->GetElementById(element_id)) {
    // Paths and display names are untrusted text. SetInnerRML parses markup,
    // so escape every value before inserting it; a filename containing '<' or
    // '&' must remain visible text rather than becoming a broken RML element.
    e->SetInnerRML(Rml::StringUtilities::EncodeRml(text));
  }
}

void LauncherApp::SetState(State state) {
  // Focus belongs to the shell (nav_ and FocusShellElement); the state only
  // says which screen content the shell renders.
  state_ = state;
}

void LauncherApp::SetInputPromptSource(LauncherInputSourceSnapshot source) {
  assert(std::this_thread::get_id() == ui_thread_id_);
  if (input_prompt_source_ == source) return;
  input_prompt_source_ = source;
  if (shell_) UpdateShellPrompts();
}

// --- shell adapter ----------------------------------------------------------

bool LauncherApp::EnableShell(Rml::ElementDocument* shell) {
  if (!shell || shell_) return false;
  shell_ = shell;
  ApplyPresentationPrefs();
  shell_listener_ = std::make_unique<ShellListener>(this);
  shell_->AddEventListener(Rml::EventId::Click, shell_listener_.get());
  shell_key_listener_ = std::make_unique<ShellKeyListener>(this);
  shell_->AddEventListener(Rml::EventId::Keydown, shell_key_listener_.get());
  MountPlayPartial();
  InitTranslation();
  MountPreparePartial();
  MountSetupPartial();
  MountM6Partials();
#ifdef THPS_P8_GUI_TEST_HOOKS
  // Test-only: the Profiles tab exists without explicit profile authority, so the
  // shared layout cases keep one tab strip. The real rule is ProfilesTabAvailable().
  test_profiles_tab_ = SDL_getenv("THPS_P8_GUI_TEST_PROFILES_TAB") != nullptr;
  test_can_open_folder_ = SDL_getenv("THPS_P8_GUI_TEST_CAN_OPEN") != nullptr;
  if (const char* spec = SDL_getenv("THPS_P8_GUI_TEST_PRESENTATION")) {
    const std::string_view part(spec);
    std::size_t at = 0;
    while (at <= part.size()) {
      const std::size_t comma = std::min(part.find(',', at), part.size());
      const std::string_view item = part.substr(at, comma - at);
      if (item.starts_with("scale=")) test_scale_ = std::atoi(std::string(item.substr(6)).c_str());
      else if (item.starts_with("hc=")) test_hc_ = item.substr(3) == "1" ? 1 : 0;
      else if (item.starts_with("calm=")) test_calm_ = item.substr(5) == "1" ? 1 : 0;
      at = comma + 1;
    }
    ApplyPresentationPrefs();
  }
  if (const char* ms = SDL_getenv("THPS_P8_GUI_TEST_TOAST_MS"))
    toast_ms_ = std::atoll(ms);
  // Test-only: lets a scripted run sit on the Starting screen long enough to be
  // captured (the real hold is the plan's 400 ms).
  if (const char* hold = SDL_getenv("THPS_P8_GUI_STARTING_HOLD_MS"))
    starting_hold_ms_ = std::atoll(hold);
  // Test-only: the quick-start splash length (a huge value holds it for a capture).
  if (const char* splash = SDL_getenv("THPS_P8_GUI_QUICKSTART_MS"))
    quick_start_ms_ = std::atoll(splash);
  // Test-only: crowd the Settings list with display-only rows so the layout gate
  // sees what 6, 10 or 30 proven rows would do.
  if (const char* rows = SDL_getenv("THPS_P8_GUI_TEST_SYNTHETIC_ROWS"))
    synthetic_rows_ = std::clamp(std::atoi(rows), 0, 60);
#endif
  // Profiles is a tab only when switching is possible; otherwise it
  // would lead to a dead-end note screen.
  nav_.SetSectionAvailable(NavSection::Profiles, ProfilesTabAvailable());
  LoadProfileCatalog();
  if (settings_recovery_gate_.unresolved()) {
    nav_.EnterRecovery();
  } else if (IsInstalled()) {
    nav_.EnterShell(NavSection::Play);
  } else {
    nav_.EnterSetup(NavSetupStep::Welcome);
  }
  RenderShell();
  FocusShellElement({}, nav_.section());
  return true;
}

std::string LauncherApp::FocusedShellId() const {
  if (!context_) return {};
  const Rml::Element* focus = context_->GetFocusElement();
  return focus ? focus->GetId() : std::string{};
}

PromptRole LauncherApp::FocusedPromptRole() const {
  const Rml::Element* element = context_ ? context_->GetFocusElement() : nullptr;
  while (element) {
    const Rml::String role = element->GetAttribute<Rml::String>("data-role", "");
    if (role == "row-cycle") return PromptRole::RowCycle;
    if (role == "row-toggle") return PromptRole::RowToggle;
    if (role == "list-item") return PromptRole::ListItem;
    if (role == "scroller") return PromptRole::Scroller;
    if (role == "modal-safe") return PromptRole::ModalSafe;
    if (role == "modal-danger") return PromptRole::ModalDanger;
    if (role == "button") return PromptRole::Button;
    element = element->GetParentNode();
  }
  return PromptRole::Button;
}

void LauncherApp::FocusShellElement(const std::string& id,
                                    NavSection fallback_section) {
  if (!shell_) return;
  if (nav_.mode() == NavMode::Setup) {
    FocusSetup(id);
    return;
  }
  if (PrepareScreenOpen() && nav_.modal_depth() == 0) {
    // The preparation screen owns its focus; a remembered id is honoured only
    // when it is one of this screen's visible controls.
    Rml::Element* remembered = id.starts_with("prep_") ? shell_->GetElementById(id) : nullptr;
    if (remembered && remembered->IsVisible(true))
      remembered->Focus();
    else
      FocusPrepare(prepare_view_);
    return;
  }
  if (nav_.mode() == NavMode::Recovery) {
    Rml::Element* target = shell_->GetElementById(
        RecoveryV1Id(settings_recovery_gate_.controls().focus_id));
    if (id == "rec_details") target = shell_->GetElementById(id);
    if (target) target->Focus();
    return;
  }
  if (nav_.mode() == NavMode::Shell && nav_.modal_depth() == 0 && nav_.top_pushed()) {
    // Pushed text screens: a remembered id of the screen, else its first stop.
    std::string first;
    const char* prefix = "";
    switch (*nav_.top_pushed()) {
      case NavPushed::SupportReport: first = "sup_save"; prefix = "sup_"; break;
      case NavPushed::Licences: first = "about_body"; prefix = "about_"; break;
      case NavPushed::HelpTopic: first = "topic_body"; prefix = "topic_"; break;
      case NavPushed::Files: first = files_first_id_; prefix = "files_"; break;
      case NavPushed::Troubleshooting:
        first = trouble_rows_.empty() ? std::string("trouble_list") : trouble_rows_.front().id;
        prefix = "ts_";
        break;
      default: break;
    }
    if (!first.empty()) {
      Rml::Element* remembered = id.starts_with(prefix) ? shell_->GetElementById(id) : nullptr;
      // Files / Troubleshooting were just un-hidden, so their computed visibility is
      // not up to date yet: their rows are checked against the model instead.
      const auto top_screen = *nav_.top_pushed();
      bool usable = remembered && remembered->IsVisible(true);
      if (top_screen == NavPushed::Troubleshooting)
        usable = remembered && std::any_of(trouble_rows_.begin(), trouble_rows_.end(),
                                           [&](const TroubleRow& r) { return r.id == id; });
      else if (top_screen == NavPushed::Files)
        usable = remembered && (id == "files_body" || id == files_first_id_ ||
                                (id == "files_clean" && CleanupUsable()) ||
                                std::any_of(files_rows_.begin(), files_rows_.end(),
                                            [&](const FileLocation& r) {
                                              return r.can_open && "files_open_" + r.id == id;
                                            }));
      Rml::Element* target = usable ? remembered : shell_->GetElementById(first);
      if (target) target->Focus();
      return;
    }
  }
  // A remembered tab id is stale by definition (focus memo is for content);
  // the section's own tab is the right landing spot.
  const bool usable = !id.empty() && !id.starts_with("tab_");
  Rml::Element* target = usable ? shell_->GetElementById(id) : nullptr;
  // Settings names its first row as the initial focus, so a pad player lands on
  // something editable and LB/RB still move between sections.
  if (!target && nav_.mode() == NavMode::Shell &&
      fallback_section == NavSection::Settings && nav_.modal_depth() == 0 &&
      nav_.section() == NavSection::Settings && !settings_view_.groups.empty())
    target = shell_->GetElementById(
        settings_view_.groups.front().rows.front().action_id);
  // Profiles and Help land on their first item, like Settings, so a pad player
  // starts on something to choose and LB/RB still change section.
  if (!target && nav_.mode() == NavMode::Shell && nav_.modal_depth() == 0 &&
      nav_.pushed_depth() == 0) {
    if (nav_.section() == NavSection::Help) {
      target = shell_->GetElementById("help_support");
    } else if (nav_.section() == NavSection::Profiles && profile_catalog_available_) {
      for (std::size_t i = 0; i < profile_entries_.size() && !target; ++i)
        if (!profile_entries_[i].active)
          target = shell_->GetElementById("profile_row_" + std::to_string(i));
      if (!target) target = shell_->GetElementById("profile_new");
    }
  }
  if (!target) target = shell_->GetElementById(TabId(fallback_section));
  if (target) target->Focus();
}

void LauncherApp::RenderShell() {
  if (!shell_) return;
  // The text screens (support report, about, controls) replace the tab strip
  // with their own title row; B pops back to the section.
  const auto pushed_top = nav_.top_pushed();
  const bool text_screen = nav_.mode() == NavMode::Shell && pushed_top &&
                           (*pushed_top == NavPushed::SupportReport ||
                            *pushed_top == NavPushed::Licences ||
                            *pushed_top == NavPushed::HelpTopic ||
                            *pushed_top == NavPushed::Files ||
                            *pushed_top == NavPushed::Troubleshooting);
  const bool tabs = nav_.mode() == NavMode::Shell && !text_screen;
  if (Rml::Element* strip = shell_->GetElementById("shell_tabstrip"))
    strip->SetProperty("display", tabs ? "flex" : "none");
  const bool modal_open = nav_.modal_depth() > 0;
  for (const NavSection section : kShellTabs) {
    Rml::Element* tab = shell_->GetElementById(TabId(section));
    if (!tab) continue;
    tab->SetInnerRML(Rml::StringUtilities::EncodeRml(
        localization_.Translate(TabCatalogKey(section))));
    tab->SetClass("selected", nav_.section() == section);
    // A modal traps focus: nothing beneath it may be reached or activated. A
    // pushed screen (the graphics preparation) traps the tab ring the same way.
    tab->SetAttribute("disabled", modal_open);
    // `disabled` means nothing on a <button> in RmlUi (only form inputs); the
    // focus order is what actually keeps the pad out from beneath a modal.
    if (modal_open || nav_.pushed_depth() > 0) tab->SetProperty("tab-index", "none");
    else tab->RemoveProperty("tab-index");
    tab->SetProperty("display", nav_.SectionAvailable(section) ? "block" : "none");
  }
  SetDocumentText(shell_, "shell_section_title",
                  localization_.Translate(TabCatalogKey(nav_.section())));
  // Every section has a real screen now; the title/body slot stays hidden.
  for (const char* placeholder : {"shell_section_title", "shell_section_body"})
    if (Rml::Element* e = shell_->GetElementById(placeholder))
      e->SetProperty("display", "none");

  Rml::Element* scrim = shell_->GetElementById("shell_modal");
  const std::optional<NavModal> modal = nav_.modal();
  const bool picker = modal && *modal == NavModal::ValuePicker;
  if (Rml::Element* picker_scrim = shell_->GetElementById("shell_picker"))
    picker_scrim->SetProperty("display", picker ? "block" : "none");
  if (picker) RenderPicker();
  if (scrim) {
    scrim->SetProperty("display", modal && !picker ? "block" : "none");
    if (modal && !picker) {
      // Each modal names its own copy; the safe choice is always the first.
      std::string stem = "launcher.modal.stop_copying.";
      std::string safe = "keep", danger = "stop";
      std::string title_text, body_text, safe_text, danger_text;
      if (*modal == NavModal::StopGame) {
        stem = "launcher.modal.stop_game.";
      } else if (*modal == NavModal::LaunchProblem) {
        stem = "launcher.modal.launch_problem.";
        safe = "back";
        danger.clear();
      } else if (*modal == NavModal::StopPreparing) {
        stem = "launcher.modal.stop_prepare.";
        safe = "keep";
        danger = "stop";
      } else if (*modal == NavModal::ResetSettings) {
        stem = "launcher.modal.reset_settings.";
        safe = "keep";
        danger = "stop";
      } else if (*modal == NavModal::QuitLauncher) {
        stem = "launcher.modal.quit_launcher.";
        safe = "keep";
        danger.clear();
        safe_text = localization_.Translate("launcher.modal.quit_launcher.keep");
        danger_text = localization_.Translate("launcher.action.quit");
      } else if (*modal == NavModal::RemoveOldGraphics) {
        using graphics_cleanup::Kind;
        using graphics_cleanup::Reason;
        stem = "launcher.modal.remove_old_graphics.";
        std::size_t sets = 0, cooks = 0, unfinished = 0;
        for (const graphics_cleanup::Entry& entry : cleanup_scan_.stale) {
          if (entry.kind == Kind::Work || entry.reason == Reason::Unfinished) ++unfinished;
          else if (entry.kind == Kind::Set) ++sets;
          else ++cooks;
        }
        const std::string days = std::to_string(graphics_cleanup::kStaleAfterDays);
        std::string what;
        const auto part = [&](const char* key, std::size_t count) {
          if (!count) return;
          if (!what.empty()) what += ", ";
          what += localization_.Format(stem + key, {{"days", days}, {"count", std::to_string(count)}});
        };
        part("sets", sets);
        part("cooks", cooks);
        part("unfinished", unfinished);
        body_text = localization_.Format(stem + "body", {{"what", what},
                                                         {"size", PrepareBytesText(cleanup_scan_.bytes)}});
        safe_text = localization_.Translate("launcher.action.cancel");
        danger_text = localization_.Translate("launcher.files.old_graphics.remove");
      } else if (*modal == NavModal::SwitchProfile) {
        const bool creating = profile_switch_intent_.creating();
        stem = creating ? "launcher.modal.create_profile." : "launcher.modal.switch_profile.";
        title_text = localization_.Translate(stem + "title");
        body_text = creating
            ? localization_.Translate("launcher.profiles.create_confirm")
            : localization_.Format("launcher.profiles.switch_confirm",
                                   {{"profile", profile_switch_intent_.selected_name()}});
        safe_text = localization_.Translate("launcher.action.cancel");
        danger_text = localization_.Translate(creating
                                                  ? "launcher.action.profile_create_confirm"
                                                  : "launcher.action.profile_switch_confirm");
      }
      if (title_text.empty()) title_text = localization_.Translate(stem + "title");
      if (body_text.empty()) body_text = localization_.Translate(stem + "body");
      if (safe_text.empty()) safe_text = localization_.Translate(stem + safe);
      if (danger_text.empty() && !danger.empty())
        danger_text = localization_.Translate(stem + danger);
      const bool has_danger = !danger_text.empty();
      SetDocumentText(shell_, "shell_modal_title", title_text);
      SetDocumentText(shell_, "shell_modal_body", body_text);
      SetDocumentText(shell_, "shell_modal_safe", safe_text);
      if (has_danger) SetDocumentText(shell_, "shell_modal_danger", danger_text);
      // A problem notice has one way out; the destructive choice is absent.
      if (Rml::Element* choice = shell_->GetElementById("shell_modal_danger"))
        choice->SetProperty("display", has_danger ? "block" : "none");
    }
  }
  RenderPlay();
  RenderSettings();
  RenderPrepare();
  RenderSetup();
  RenderProfilesSection();
  RenderHelp();
  RenderSupport();
  RenderRecovery();
  RenderToast();
  ApplyContentFit();
  shell_prompt_rml_.clear();  // force the bar to rebuild (copy may have changed)
  UpdateShellPrompts();
}

namespace {
// A prompt chip's RML: the Kenney icon for the glyph when the active set has
// one (class glyph + the set's font class), else the glyph's text as before.
std::string PromptChipRml(const std::string& glyph, PromptGlyphSet set,
                          const char* extra_class = "") {
  const auto icon = PromptGlyphIcon(glyph, set);
  std::string cls = "chip";
  if (*extra_class) cls += std::string(" ") + extra_class;
  if (icon) cls += std::string(" glyph ") + icon->font_class;
  return "<span class=\"" + cls + "\">" +
         Rml::StringUtilities::EncodeRml(icon ? icon->text : glyph) + "</span>";
}

// The same for a chip element that lives in the shell document (the tab
// strip's LB / RB, the quick-start splash's Back chip).
void ApplyChipIcon(Rml::Element* chip, const std::string& glyph, PromptGlyphSet set) {
  if (!chip) return;
  const auto icon = PromptGlyphIcon(glyph, set);
  const std::string text = Rml::StringUtilities::EncodeRml(icon ? icon->text : glyph);
  for (const char* cls : {"glyph-xbox", "glyph-ps", "glyph-switch"})
    chip->SetClass(cls, icon && std::string_view(icon->font_class) == cls);
  chip->SetClass("glyph", icon.has_value());
  if (chip->GetInnerRML() != text) chip->SetInnerRML(text);   // called every frame: no relayout unless it changed
}
}  // namespace

void LauncherApp::UpdateShellPrompts() {
  if (!shell_) return;
  const auto requested = settings_model_.gamepad_prompt_labels();
  const auto manual = requested
      ? LauncherGamepadPromptStyleForSetting(*requested)
      : std::optional<LauncherGamepadPromptStyle>{};
  const std::vector<PromptItem> items = ResolvePromptBar(
      nav_.screen(), FocusedPromptRole(), input_prompt_source_, manual,
      nav_.quit_armed(NowMs()));
  const PromptGlyphSet glyph_set = ResolvePromptGlyphSet(input_prompt_source_, manual);
  // The tab strip's bumper chips follow the same set (L1 / R1, L / R, LB / RB).
  ApplyChipIcon(shell_->GetElementById("tab_chip_lb"),
                "LB", glyph_set);
  ApplyChipIcon(shell_->GetElementById("tab_chip_rb"), "RB", glyph_set);
  std::string rml;
  for (const PromptItem& item : items) {
    // Compaction, not wrapping: at large text the tab strip already carries the LB / RB
    // chips, so the "Sections" hint is dropped to keep the bar on one line (the layout
    // gate measures it).
    if (big_layout_ && item.label_key == PromptLabelCatalogKey(PromptLabel::Sections))
      continue;
    rml += "<span class=\"prompt\">";
    for (const std::string& glyph : item.glyphs)
      rml += PromptChipRml(glyph, glyph_set);
    rml += "<span>" +
           Rml::StringUtilities::EncodeRml(localization_.Translate(item.label_key)) +
           "</span></span>";
  }
  if (rml == shell_prompt_rml_) return;
  shell_prompt_rml_ = rml;
  if (Rml::Element* bar = shell_->GetElementById("shell_prompts"))
    bar->SetInnerRML(rml);
}

void LauncherApp::ApplyNavResult(const NavResult& result) {
  switch (result.event) {
    case NavEvent::None:
      return;
    case NavEvent::QuitConfirmed:
      quit_requested_ = true;
      return;
    case NavEvent::ModalClosed:
      if (result.confirmed && result.modal == NavModal::StopCopying)
        CancelExtract();
      if (result.confirmed && result.modal == NavModal::StopGame)
        StopRunningGame();
      if (result.confirmed && result.modal == NavModal::ResetSettings) {
        ResetAllSettings();
        // From Help > Troubleshooting there is no row to flash "Saved" on.
        if (nav_.top_pushed() == NavPushed::Troubleshooting && problem_id_.empty())
          ShowToast("launcher.toast.settings_reset");
      }
      if (result.confirmed && result.modal == NavModal::StopPreparing && translation_)
        translation_->Cancel();
      if (result.confirmed && result.modal == NavModal::QuitLauncher)
        quit_requested_ = true;
      if (result.confirmed && result.modal == NavModal::RemoveOldGraphics)
        StartCleanupRemove();
      if (result.modal == NavModal::SwitchProfile) {
        // Only an explicit confirm hands off; B leaves everything as it was.
        if (result.confirmed) ConfirmProfileAction();
        else profile_switch_intent_.Cancel();
      }
      if (result.modal == NavModal::ValuePicker) {
        // Only an explicit pick changes anything; B (confirmed == false) leaves
        // the value exactly as it was.
        if (result.confirmed && picker_chosen_)
          CommitSettingsEdit(
              settings_model_.Select(picker_row_, picker_choice_, displays_),
              picker_row_);
        picker_chosen_ = false;
      }
      RenderShell();
      FocusShellElement(result.focus, nav_.section());
      // Remove went dim while the removal runs: the focus goes to the stop above it,
      // where the player was, not back to the top of the screen.
      if (result.confirmed && result.modal == NavModal::RemoveOldGraphics && shell_)
        if (Rml::Element* above = shell_->GetElementById(files_clean_above_)) above->Focus();
      return;
    case NavEvent::ModalOpened:
      RenderShell();
      if (result.modal == NavModal::ValuePicker) {
        const SettingsViewRow* row = settings_view_.Find(picker_row_);
        if (Rml::Element* item = shell_ ? shell_->GetElementById(
                                              "picker_item_" +
                                              std::to_string(row ? row->current : 0))
                                        : nullptr)
          item->Focus();
        return;
      }
      if (Rml::Element* safe = shell_ ? shell_->GetElementById("shell_modal_safe")
                                      : nullptr)
        safe->Focus();
      return;
    case NavEvent::SectionChanged:
    case NavEvent::ScreenPopped:
    case NavEvent::ScreenPushed:
    case NavEvent::SetupStepChanged:
      // Entering Settings: a monitor may have been plugged in since startup.
      if (nav_.mode() == NavMode::Shell && nav_.section() == NavSection::Settings) {
        EnumerateDisplays();
        (void)RecomposeSettingsRows();
      }
      // Entering Profiles: another launcher or the player may have changed the
      // list since the last look.
      if (nav_.mode() == NavMode::Shell && nav_.section() == NavSection::Profiles &&
          nav_.pushed_depth() == 0 && result.event == NavEvent::SectionChanged) {
        LoadProfileCatalog();
        profile_problem_key_.clear();
        profiles_selected_ = 0;
      }
      RenderShell();
      FocusShellElement(result.focus, nav_.section());
      return;
    case NavEvent::PageStep:
      // LB/RB in a pushed text screen page its text.
      PageScrollTopPushed(result.page_delta);
      UpdateShellPrompts();
      return;
    case NavEvent::QuitArmed:
      UpdateShellPrompts();
      return;
  }
}

void LauncherApp::OnShellAction(const Rml::String& id) {
  if (!shell_) return;
  // While Starting the launcher is already on its way out: nothing beneath the
  // Starting screen may be reached or changed (the quick-start splash likewise;
  // only Back leaves it).
  if (state_ == State::kStarting || state_ == State::kQuickStart) return;
  user_input_seen_ = true;
  if (nav_.mode() == NavMode::Recovery) {
    (void)OnRecoveryAction(id);
    return;
  }
  if (id.starts_with("play_")) {
    OnPlayAction(id);
    return;
  }
  if (id.starts_with("prep_")) {
    (void)OnPrepareAction(id);
    return;
  }
  if ((id.starts_with("setup_") || id.starts_with("db_")) &&
      nav_.mode() == NavMode::Setup && nav_.modal_depth() == 0) {
    (void)OnSetupAction(id);
    return;
  }
  if (id.starts_with("tab_")) {
    for (const NavSection section : kShellTabs) {
      if (id == TabId(section)) {
        ApplyNavResult(nav_.SelectSection(section, FocusedShellId()));
        return;
      }
    }
    return;
  }
  if (id == "shell_modal_safe") {
    ApplyNavResult(nav_.ResolveModal(false));
  } else if (id == "shell_modal_danger") {
    ApplyNavResult(nav_.ResolveModal(true));
  } else if (OnSupportAction(id) || OnFilesAction(id) || OnTroubleAction(id) ||
             OnHelpAction(id) || OnProfilesAction(id)) {
    return;
  } else {
    (void)OnSettingsAction(id);
  }
}

void LauncherApp::NoteOtherInput() {
  user_input_seen_ = true;
  nav_.NoteOtherInput();
  if (shell_) UpdateShellPrompts();
}

void LauncherApp::OnBack() {
  if (shell_ && state_ == State::kStarting) return;
  if (shell_ && state_ == State::kQuickStart) {
    CancelQuickStart();
    return;
  }
  // The settings incident cannot be left with B; say what to do instead.
  if (shell_ && settings_recovery_gate_.unresolved()) {
    ShowToast("launcher.toast.choose_option");
    return;
  }
  if (!shell_) return;
  if (PrepareScreenOpen() && nav_.modal_depth() == 0) {
    // B on the preparation screen never stops a run by itself: while it runs it
    // asks; otherwise it leaves (nothing was started).
    (void)OnPrepareAction(translation_->running() ? "prep_stop" : "prep_back");
    return;
  }
  if (HandleSetupBack()) return;
  ApplyNavResult(nav_.Back(NowMs(), FocusedShellId()));
}

void LauncherApp::OnIntent(LauncherIntent intent) {
  if (shell_ && state_ == State::kStarting) return;
  if (shell_ && state_ == State::kQuickStart) {
    // B inside the splash is the one way out: it opens the launcher.
    if (intent == LauncherIntent::Back) CancelQuickStart();
    return;
  }
  user_input_seen_ = true;
  switch (intent) {
    case LauncherIntent::Back:
      OnBack();
      return;
    case LauncherIntent::PagePrev:
    case LauncherIntent::PageNext:
      if (!shell_) return;
      ApplyNavResult(nav_.TabStep(intent == LauncherIntent::PagePrev ? -1 : 1,
                                  FocusedShellId()));
      nav_.NoteOtherInput();
      return;
    case LauncherIntent::Reset:
      last_intent_ = "reset";
      break;
    case LauncherIntent::Help:
      last_intent_ = "help";
      break;
  }
  // Reset/Help: the Settings section consumes them; elsewhere they are
  // one-shot semantic inputs, recorded and otherwise inert.
  if (shell_ && nav_.mode() == NavMode::Recovery) {
    if (intent == LauncherIntent::Help) (void)OnRecoveryAction("rec_details");
    NoteOtherInput();
    return;
  }
  if (!HandleSettingsIntent(intent) && intent == LauncherIntent::Help)
    (void)HandleHelpIntent();
  NoteOtherInput();
}

void LauncherApp::ScrollFocusedViewport(float delta_dp) {
  if (delta_dp == 0.0f || !context_) return;
  Rml::Element* element = context_->GetFocusElement();
  while (element) {
    if (element->GetScrollHeight() > element->GetClientHeight() + 1.0f) {
      const auto overflow = element->GetComputedValues().overflow_y();
      if (overflow == Rml::Style::Overflow::Auto ||
          overflow == Rml::Style::Overflow::Scroll) {
        const float dp = context_->GetDensityIndependentPixelRatio();
        element->SetScrollTop(
            std::max(0.0f, element->GetScrollTop() + delta_dp * dp));
        return;
      }
    }
    element = element->GetParentNode();
  }
}

#ifdef THPS_P8_GUI_TEST_HOOKS
std::string LauncherApp::DebugNavSummary() const {
  if (!shell_) return {};
  std::string out = std::string("nav=") + NavScreenName(nav_.screen()) +
                    " section=" + NavSectionName(nav_.section()) +
                    " pushed=" + std::to_string(nav_.pushed_depth()) +
                    " modal=" +
                    (nav_.modal() ? NavModalName(*nav_.modal()) : "none") +
                    " armed=" + (nav_.quit_armed(NowMs()) ? "1" : "0") +
                    " intent=" + (last_intent_.empty() ? "none" : last_intent_) +
                    " sel=" + (settings_selected_.empty() ? "none" : settings_selected_) +
                    " rows=" + std::to_string(settings_view_.RowCount());
  {
    // Graphics preparation: state:failure:phase:done/total ("none" without a step).
    static const char* kStates[] = {"idle", "review", "running", "succeeded", "failed", "cancelled"};
    if (translation_) {
      const PrepareSnapshot snap = translation_->Snapshot();
      out += std::string(" prep=") + kStates[static_cast<int>(snap.state)] + ":" +
             PrepareFailureName(snap.failure) + ":" +
             (snap.phase.empty() ? "-" : snap.phase) + ":" + std::to_string(snap.done) +
             "/" + std::to_string(snap.total) + ":" +
             std::to_string(static_cast<int>(translation_->evaluation().status));
    } else {
      out += " prep=none";
    }
  }
  // Profiles / Help / Support / toast / recovery, one token each.
  out += " prof=" + std::to_string(profile_entries_.size()) + ":" +
         std::to_string(profiles_selected_) + ":" +
         (profile_catalog_available_ ? "1" : "0") + ":" +
         (nav_.SectionAvailable(NavSection::Profiles) ? "tab" : "notab");
  {
    std::size_t opens = 0;
    for (const FileLocation& row : files_rows_) opens += row.can_open ? 1 : 0;
    out += " files=" + std::to_string(files_rows_.size()) + ":" + std::to_string(opens) + ":" +
           (files_last_opened_.empty() ? std::string("none") : files_last_opened_);
    // Full paths (spaces as '_'), because the layout report clips text at 80 bytes.
    out += " filepaths=";
    for (std::size_t i = 0; i < files_rows_.size(); ++i) {
      std::string path = files_rows_[i].path.string();
      std::replace(path.begin(), path.end(), ' ', '_');
      out += (i ? "," : "") + files_rows_[i].id + "=" + path;
    }
    if (files_rows_.empty()) out += "none";
    // Old graphics files: hidden | checking | removing | <stale entries>:<bytes>:<last result>.
    out += " clean=";
    if (!cleanup_shown_) {
      out += "hidden";
    } else if (!cleanup_gate_open_) {
      out += "ready";
    } else if (cleanup_.removing()) {
      out += "removing";
    } else if (cleanup_checking_) {
      out += "checking";
    } else {
      static const char* const kResult[] = {"removed", "partial", "nothing", "running",
                                            "nocheck", "busy",    "failed",  "ready"};
      out += std::to_string(cleanup_scan_.stale.size()) + ":" +
             std::to_string(cleanup_scan_.bytes) + ":" +
             (cleanup_result_ ? kResult[static_cast<int>(cleanup_result_->status)] : "none");
    }
    out += " ts=";
    for (std::size_t i = 0; i < trouble_rows_.size(); ++i)
      out += (i ? "," : "") + trouble_rows_[i].id.substr(3) + (trouble_rows_[i].applies_now ? "!" : "");
    if (trouble_rows_.empty()) out += "none";
  }
  out += std::string(" toast=") + (toast_.KeyAt(NowMs()).empty()
                                       ? std::string("none")
                                       : toast_.KeyAt(NowMs()).substr(toast_.KeyAt(NowMs()).rfind('.') + 1));
  out += std::string(" rec=") + (settings_recovery_gate_.unresolved() ? "1" : "0") +
         (recovery_details_open_ ? "d" : "-");
  if (support_open_) {
    char buffer[64];
    std::snprintf(buffer, sizeof buffer, " sup=%zu:%016llx", support_report_preview_.bytes().size(),
                  static_cast<unsigned long long>(Fnv1a64(support_report_preview_.bytes())));
    out += buffer;
    out += std::string(" supsaved=") + (support_report_visit_.can_open_folder() ? "1" : "0");
    out += " suppct=" + std::to_string(support_percent_);
  } else {
    out += " sup=none";
  }
  out += std::string(" setup=") + SetupPhaseName(setup_.phase()) + ":" +
         (setup_.phase() == SetupPhase::Failed ? SetupCauseName(setup_.cause()) : "-") +
         ":" + std::to_string(setup_.StepNumber()) + ":" +
         std::to_string(browser_rows_.size()) + ":" +
         (browser_sort_ == BrowseSort::Size ? "size" : "name");
  out += " disc=" + (setup_.disc_path().empty()
                         ? std::string("none")
                         : std::filesystem::path(setup_.disc_path()).filename().string());
  {
    // What the three presentation rows actually did to the rendered tree.
    char buffer[160];
    const float dpr = context_ ? context_->GetDensityIndependentPixelRatio() : 0.0f;
    std::string bg = "none";
    int transitions = -1;
    if (shell_) {
      if (Rml::Element* content = shell_->GetElementById("shell_content")) {
        const Rml::Colourb c = content->GetComputedValues().background_color();
        char hex[8];
        std::snprintf(hex, sizeof hex, "%02x%02x%02x", c.red, c.green, c.blue);
        bg = hex;
      }
      if (Rml::Element* tab = shell_->GetElementById("tab_play")) {
        const Rml::TransitionList* list = tab->GetComputedValues().transition();
        transitions = list && !list->none ? 1 : 0;
      }
    }
    std::snprintf(buffer, sizeof buffer, " scale=%d dpr=%.2f hc=%d calm=%d bg=%s trans=%d",
                  ui_scale_percent(), static_cast<double>(dpr),
                  high_contrast() ? 1 : 0, reduce_motion() ? 1 : 0, bg.c_str(),
                  transitions);
    out += buffer;
  }
  out += " prompts=";
  const auto requested = settings_model_.gamepad_prompt_labels();
  const auto manual = requested
      ? LauncherGamepadPromptStyleForSetting(*requested)
      : std::optional<LauncherGamepadPromptStyle>{};
  const auto items = ResolvePromptBar(nav_.screen(), FocusedPromptRole(),
                                      input_prompt_source_, manual,
                                      nav_.quit_armed(NowMs()));
  bool first = true;
  for (const PromptItem& item : items) {
    if (!first) out += "|";
    first = false;
    for (std::size_t i = 0; i < item.glyphs.size(); ++i)
      out += (i ? "+" : "") + item.glyphs[i];
    out += ">" + item.label_key.substr(item.label_key.rfind('.') + 1);
  }
  return out;
}
#endif

void LauncherApp::SetDeveloperLocale(std::string locale) {
  assert(std::this_thread::get_id() == ui_thread_id_);
  localization_.SetLocale(IsDeveloperLauncherLocale(locale) ? std::move(locale) : "en");
}

void LauncherApp::BeginPick() {
  // Do not change state or allocate callback storage for a repeated Browse.
  // Busy remains set after callback completion until Poll consumes the result.
  if (!pending_pick_->TryBeginRequest()) return;
  SetState(State::kPicking);
  auto* request = new DialogRequest(
      pending_pick_, localization_.Translate("launcher.dialog.disc_image"),
      localization_.Translate("launcher.dialog.all_files"));
  SDL_ShowOpenFileDialog(
      [](void* userdata, const char* const* filelist, int /*filter*/) {
        // Take ownership immediately: every callback exit releases the filter
        // strings/array, while the copied shared_ptr protects the mailbox.
        std::unique_ptr<DialogRequest> request(
            static_cast<DialogRequest*>(userdata));
        // NULL is an error (no xdg-desktop-portal FileChooser and no zenity: an
        // AppImage on a bare desktop, Game Mode); an empty list is a cancel.
        if (!filelist) {
          const char* why = SDL_GetError();
          std::fprintf(stderr, "thps_p8_gui: the system file picker is not available: %s\n",
                       why && *why ? why : "unknown error");
          request->pending->Set({}, /*cancelled=*/true, /*unavailable=*/true);
          return;
        }
        // zenity's backend can report a cancel as one empty name.
        if (!filelist[0] || !*filelist[0]) {
          request->pending->Set({}, /*cancelled=*/true);
          return;
        }
        request->pending->Set(filelist[0], /*cancelled=*/false);
      },
      request, nullptr, request->filters, 2, nullptr, false);
}

std::uint64_t LauncherApp::InstallVolumeFreeBytes() const {
  std::uint64_t available = platform::FreeSpaceBytes(paths_.game_root());
#ifdef THPS_P8_GUI_TEST_HOOKS
  // Test-only: a fixed free-space figure, so the screens read the same on every
  // machine; `test_space_freed` raises it (the drive "got room").
  if (const char* fake = SDL_getenv("THPS_P8_GUI_TEST_FREE_BYTES"))
    available = test_space_freed_ ? 500'000'000'000ull : std::strtoull(fake, nullptr, 10);
#endif
  return available;
}

bool LauncherApp::RunSpaceCheck() {
  // FreeSpaceBytes deliberately walks to the nearest existing parent. During
  // first run game_root does not exist yet, so this probes the install volume
  // without creating the extraction directory merely to ask about capacity.
  std::uint64_t available = InstallVolumeFreeBytes();
  // 0 means the query failed, not that the disk is full. Refusing here would
  // turn "we could not ask" into "you cannot install", which is a worse answer
  // than letting the copy try and report honestly if it runs out.
  if (available == 0)
    std::fprintf(stderr, "thps_p8_gui: free space unknown for %s; proceeding\n",
                 paths_.game_root().string().c_str());
  // A disc that reported no size has nothing to measure against.
  SpaceVerdict verdict = disc_bytes_ > 0
      ? JudgeSpace(disc_bytes_, available, kSpaceHeadroomBytes)
      : SpaceVerdict{};
  verdict.available = available;
  if (setup_.OnSpace(verdict)) return true;

  std::fprintf(stderr, "thps_p8_gui: need %llu bytes + headroom, have %llu\n",
               (unsigned long long)disc_bytes_, (unsigned long long)available);
  SetState(State::kFailNoSpace);
  return false;
}

void LauncherApp::VerifyPicked(const std::string& path) {
  disc_path_ = path;
  disc_bytes_ = 0;
  // A failure state does not track the flow, so start it from a known place
  // whatever came before.
  setup_.Restart();
  setup_.BeginVerify(path);
  ++verify_token_;
  check_since_ms_ = NowMs();
  SetState(State::kVerifying);
  // Identity is answered by the SDK-side worker, never here: this process links
  // no SDK and must not learn to read a disc image. It runs on the verifier's
  // thread so frames keep being drawn while a slow disc is read.
  if (!verifier_->RequestVerify(path, verify_token_)) pending_verify_ = path;
  if (shell_) {
    ApplySetupNav();
    RenderShell();
    FocusSetup({});
  }
}

void LauncherApp::CancelVerify() {
  // The check itself cannot be recalled; its answer is dropped by token.
  ++verify_token_;
  pending_verify_.clear();
  setup_.Restart();
  (void)setup_.OpenBrowser();
  SetState(State::kWelcome);
  ApplySetupNav();
  RenderShell();
  FocusSetup({});
}

void LauncherApp::OnVerifyResult(const VerifyResult& result) {
  if (result.token != verify_token_ || state_ != State::kVerifying) return;
  disc_bytes_ = result.outcome.verdict == DiscVerdict::Exact ? result.outcome.bytes : 0;
  const SetupCommand next =
      setup_.OnVerified(result.outcome.verdict, result.outcome.bytes);
  if (next == SetupCommand::CheckSpace) {
    // The identity JSON already carries the disc's total byte count, so the
    // free-space question is answered from a measurement rather than a guess -
    // and answered here, between "this is the right disc" and the first byte
    // written.
    if (RunSpaceCheck()) BeginExtract();
  } else {
    switch (setup_.cause()) {
      case SetupCause::WrongBuild: SetState(State::kFailWrongBuild); break;
      case SetupCause::NotThisGame: SetState(State::kFailNotGame); break;
      case SetupCause::NotADisc: SetState(State::kFailNotDisc); break;
      default: SetState(State::kFailIo); break;
    }
  }
  if (shell_) {
    ApplySetupNav();
    RenderShell();
    FocusSetup({});
  }
}

void LauncherApp::PollVerifier() {
  if (!verifier_) return;
  if (!pending_verify_.empty() && !verifier_->verify_busy()) {
    const std::string path = std::move(pending_verify_);
    pending_verify_.clear();
    (void)verifier_->RequestVerify(path, verify_token_);
  }
  if (const auto found = verifier_->TakeNearby()) {
    if (!found->paths.empty() && nearby_discs_.empty()) {
      nearby_discs_ = found->paths;
      if (nearby_discs_.size() > kMaxNearbyDiscs) nearby_discs_.resize(kMaxNearbyDiscs);
      for (const std::string& disc : nearby_discs_)
        std::fprintf(stderr, "thps_p8_gui: found a supported disc image beside "
                             "the launcher: %s\n", disc.c_str());
      if (shell_ && nav_.mode() == NavMode::Setup) {
        const bool at_welcome = setup_.phase() == SetupPhase::Welcome;
        const std::string focused = FocusedShellId();
        RenderShell();
        // Land on the shortcut only if the player has not already moved off the
        // default; a late discovery must not steal a deliberate choice.
        if (at_welcome && (focused.empty() || focused == "setup_browse"))
          FocusSetup({});
      }
    }
  }
  if (const auto verified = verifier_->TakeVerify()) OnVerifyResult(*verified);
}

void LauncherApp::Poll() {
  PollHomeStatus();
  PollCleanup();
  PollTranslation();
  PollStarting();
  PollQuickStart();
  PollVerifier();
  if (shell_) SyncSettingsFocus();
  if (shell_) SyncProfilesFocus();
  if (shell_) SyncSupportScroll();
  if (shell_) RenderToast();
  if (shell_) UpdateShellPrompts();
  if (state_ == State::kVerifying && shell_ && nav_.mode() == NavMode::Setup)
    RenderSetup(/*progress_only=*/true);
  std::string path;
  bool cancelled = false;
  bool unavailable = false;
  if (pending_pick_->Take(&path, &cancelled, &unavailable)) {
    if (cancelled || path.empty()) {
      SetState(State::kWelcome);
      if (unavailable) ShowToast("launcher.toast.no_file_picker");
    } else {
      VerifyPicked(path);
    }
  }

  if (state_ == State::kExtracting) {
    const int result = extract_result_.load();
    if (result == 0) {
      const double fraction = extract_progress_.load();
      eta_.AddSample(NowMs(), extract_done_.load());
      // The worker emits `PROGRESS <fraction> <done> <total>` per chunk; the
      // setup screen draws the bar and the sentence from them.
      (void)fraction;
      if (shell_ && nav_.mode() == NavMode::Setup)
        RenderSetup(/*progress_only=*/true);
    } else {
      JoinExtractThread();
      // A confirmation may still be up if the copy ended under it.
      if (shell_ && nav_.modal() == NavModal::StopCopying)
        ApplyNavResult(nav_.ResolveModal(false));
      if (result == 1) {
        if (WriteInstallMarker()) {
          (void)setup_.OnCopyResult(CopyOutcome::Succeeded);
          AfterInstall();
        } else {
          (void)setup_.OnCopyResult(CopyOutcome::Failed);
          SetState(State::kFailIo);
        }
      } else if (result == 3) {
        (void)setup_.OnCopyResult(CopyOutcome::Stopped);
        SetState(State::kCancelled);
      } else {
        (void)setup_.OnCopyResult(CopyOutcome::Failed);
        SetState(State::kFailIo);
      }
      if (shell_ && nav_.mode() == NavMode::Setup) {
        ApplySetupNav();
        RenderShell();
        FocusSetup({});
      }
    }
  }
}

void LauncherApp::OnAction(const Rml::String& id) {
#ifdef THPS_P8_GUI_TEST_HOOKS
  // Scripted-driver only: raises the Stop-copying confirmation in the shell
  // so the modal layer can be traversed and captured without a real copy.
  if (id == "test_modal_stop_copying" && shell_) {
    ApplyNavResult(nav_.OpenModal(NavModal::StopCopying, FocusedShellId()));
    return;
  }
  if (id == "test_space_freed") {
    test_space_freed_ = true;
    return;
  }
#endif
  // Once this one-shot handoff is confirmed, queued UI actions cannot change
  // its settings between confirmation and the final same-argv check.
  if (should_launch_ && profile_switch_authority_.original.shader_preparation.configured()) return;
  // A settings incident is a pre-title gate. Ignore every ordinary launcher
  // action even if a stale mouse/pad event names a hidden control.
  if (settings_recovery_gate_.unresolved()) {
    const LauncherRecoveryAction recovery_action =
        LauncherSettingsRecoveryGate::ClassifyElementAction(id);
    if (recovery_action == LauncherRecoveryAction::Continue) {
      RetrySettingsRecovery(/*require_quarantined_incident=*/true);
    } else if (recovery_action == LauncherRecoveryAction::Retry) {
      RetrySettingsRecovery(/*require_quarantined_incident=*/false);
    } else if (recovery_action == LauncherRecoveryAction::RestorePrevious) {
      RestorePreviousSettingsRecovery();
    } else if (recovery_action == LauncherRecoveryAction::OpenFolder) {
      if (settings_recovery_gate_.Act(recovery_action).kind ==
          LauncherRecoveryDecisionKind::OpenFolder) {
        OpenSettingsFolder();
      }
    } else if (recovery_action == LauncherRecoveryAction::Quit) {
      if (settings_recovery_gate_.Act(recovery_action).kind ==
          LauncherRecoveryDecisionKind::Quit) {
        quit_requested_ = true;
      }
    } else {
      (void)settings_recovery_gate_.Act(LauncherRecoveryAction::Other);
    }
    return;
  }
  // The graphics preparation owns its screen's whole input domain: Back never
  // stops a run (the explicit Stop does), and nothing else is reachable while
  // it is open.
  if (id.starts_with("prep_") && PrepareScreenOpen()) {
    (void)OnPrepareAction(id);
    return;
  }
  // Scripted runs reach the Play section through the same ids a click does.
  if (id == "play") {
    StartPlay();
  } else if (id == "back") {
    OnBack();
  } else if (id == "quit" || id == "close") {
    quit_requested_ = true;
  } else {
    OnShellAction(id);
  }
}

void LauncherApp::RefreshLocalizedCopy() {
  // LocalizationCatalog notifications are synchronous. LauncherApp mutates
  // its catalog only from the UI loop, and deliberately relies on that simple
  // ownership rule instead of making RmlUi access concurrently callable.
  assert(std::this_thread::get_id() == ui_thread_id_);
  if (shell_) RenderShell();
}

void LauncherApp::SaveSupportReport() {
  if (!SupportScreenOpen()) return;
  const SupportExportResult result =
      ExportSupportReport(paths_, support_report_preview_);
  support_report_visit_.CompleteSave(result.ok);
  support_report_note_key_ = result.ok ? "launcher.support.note.saved"
                                       : "launcher.support.note.failed";
  if (!result.ok) {
    // The screen deliberately offers only actionable, path-free copy. Keep
    // the concrete I/O diagnostic available to support without exposing an
    // owner-bearing path in the player UI.
    std::fprintf(stderr, "thps_p8_gui: support report export failed: %s\n",
                 result.error.c_str());
  }
  RenderSupport();
}

void LauncherApp::OpenSupportReportFolder() {
  if (!SupportScreenOpen() ||
      !support_report_visit_.can_open_folder()) {
    return;
  }

  // The destination is the fixed parent of ExportSupportReport's only output.
  // No UI text, report content, or prior result path participates in this
  // decision, and opening it never recollects or rewrites the report.
  const std::filesystem::path path = paths_.diagnostics_root() / "support";
  if (platform::OpenFolder(path)) {
    support_report_visit_.CompleteOpen(true);
    return;
  }

  support_report_visit_.CompleteOpen(false);
  support_report_note_key_ = "launcher.support.note.open_failed";
  RenderSupport();
  std::fprintf(stderr, "thps_p8_gui: could not open support report folder\n");
}

void LauncherApp::CollectSupportPreview() {
  support_report_visit_.Enter();
  const std::filesystem::path identity_worker =
      platform::SiblingExe(paths_.program_root(), "thps_p8_identify");
  const SupportDumpProbeResult dump_probe = ProbeSupportDump(
      paths_, identity_worker,
      [](const std::vector<std::string>& argv, std::size_t maximum_bytes) {
        const platform::BoundedRunResult result =
            platform::RunBounded(argv, maximum_bytes);
        return SupportDumpWorkerResult{
            .ran = result.ran,
            .exit_code = result.exit_code,
            .stdout_overflow = result.stdout_overflow,
            .out = result.out,
        };
      });
  InitTranslation();
  GraphicsPreflightSummary preflight;
  if (graphics_preflight_.ran) {
    const graphics_preflight::Capabilities& caps = graphics_preflight_.caps;
    preflight.status = graphics_preflight_.passed ? GraphicsPreflightSummary::Status::Passed
                                                  : GraphicsPreflightSummary::Status::Failed;
    preflight.device = caps.device;
    preflight.vendor_id = caps.vendor_id;
    preflight.device_id = caps.device_id;
    preflight.driver_version = caps.driver_version;
    preflight.api_version = caps.api_version;
    for (const graphics_preflight::Requirement r : graphics_preflight_.missing)
      preflight.missing.push_back(graphics_preflight::RequirementId(r));
  }
  support_report_preview_ = BuildSupportReportPreview(
      paths_, settings_authority_.snapshot(), dump_probe, preflight);
  support_report_note_key_ = "launcher.support.note.ready";
}

bool LauncherApp::ShowProfilesAtStartup() {
  if (!IsInstalled() || !CanSwitchProfiles(profile_switch_authority_))
    return false;
  if (!shell_) return false;
  // The Profiles section is the startup route for the supervisor.
  LoadProfileCatalog();
  if (!profile_catalog_available_) return false;
  nav_.SetSectionAvailable(NavSection::Profiles, true);
  ApplyNavResult(nav_.SelectSection(NavSection::Profiles, FocusedShellId()));
  return nav_.section() == NavSection::Profiles;
}

void LauncherApp::ConfirmProfileAction() {
  // Raised from the SwitchProfile modal's explicit confirm.
  if (!profile_switch_intent_.Confirm()) return;
  const auto fail = [&](const char* key) {
    profile_switch_intent_.Cancel();
    ProfileFailure(key);
  };
  std::string selected = profile_switch_intent_.selected_name();
  if (profile_switch_intent_.creating()) {
    const auto created = CreateNextProfile(paths_.profile_root().parent_path());
    if (!created.ok()) {
      fail("launcher.profiles.create_failed");
      return;
    }
    selected = created.name;
  } else {
    const auto refreshed = EnumerateProfiles(paths_.profile_root().parent_path(),
                                             paths_.profile_name());
    const bool still_selectable = refreshed.ok() &&
        std::any_of(refreshed.entries.begin(), refreshed.entries.end(),
                    [&](const auto& entry) {
                      return !entry.active && entry.name == selected;
                    });
    if (!still_selectable) {
      fail("launcher.profiles.switch_failed");
      return;
    }
  }
  const auto handoff = BuildProfileSwitchArgv(
      profile_switch_authority_, paths_.profile_name(), selected);
  if (!handoff.ok()) {
    fail("launcher.profiles.switch_failed");
    return;
  }
  replacement_argv_ = handoff.argv;
  should_launch_ = false;
  quit_requested_ = true;
}

// --------------------------------------------------------------- settings ---

bool LauncherApp::RecomposeSettingsRows() {
  // Composition validates the schema's rows and their catalog keys; the
  // Settings section builds its view from the composed rows.
  LauncherSettingsRows composed = ComposeLauncherSettingsRows(
      setting_schema::CurrentLauncherSettings(),
      {.diagnostic_build = false,
       .sdl_display_count_positive = displays_.size() > 1});
  if (!composed.ok()) {
    std::fprintf(stderr, "thps_p8_gui: cannot compose settings rows: %s\n",
                 composed.error.c_str());
    return false;
  }
  for (const auto& group : composed.groups) {
    if (localization_.Translate(group.catalog_key).starts_with('#')) {
      std::fprintf(stderr, "thps_p8_gui: missing settings group catalog key: %s\n",
                   group.catalog_key.c_str());
      return false;
    }
  }
  settings_rows_ = std::move(composed);
  return true;
}

bool LauncherApp::PersistSettings(const settings_authority::Values& requested) {
  const auto verified_prompt = settings_model_.gamepad_prompt_labels();
  const auto committed = settings_authority_.Commit(
      settings_model_.revision(), requested);
  if (committed.committed) {
    ApplyAuthoritativeSettings();
    return true;
  }

  // A non-committed result never publishes new launcher prompt text. Refresh
  // the authority's revision and other reconciled values (including a visible
  // but durability-uncertain replacement), while retaining the pre-commit
  // verified prompt so a later edit can retry from the current revision.
  settings_model_.RefreshAfterUncommittedPromptChange(
      settings_authority_.snapshot(), verified_prompt);
  for (const auto& diagnostic : committed.diagnostics) {
    std::fprintf(stderr, "thps_p8_gui: settings commit%s%s: %s\n",
                 diagnostic.stable_id.empty() ? "" : " [",
                 diagnostic.stable_id.empty()
                     ? ""
                     : (diagnostic.stable_id + "]").c_str(),
                 diagnostic.message.c_str());
  }
  return false;
}

void LauncherApp::ApplyAuthoritativeSettings() {
  settings_model_.Refresh(settings_authority_.snapshot());
  ApplyPresentationPrefs();
}

int LauncherApp::ui_scale_percent() const {
#ifdef THPS_P8_GUI_TEST_HOOKS
  if (test_scale_ > 0) return test_scale_;
#endif
  return settings_model_.ui_scale_percent();
}

bool LauncherApp::high_contrast() const {
#ifdef THPS_P8_GUI_TEST_HOOKS
  if (test_hc_ >= 0) return test_hc_ != 0;
#endif
  return settings_model_.high_contrast();
}

bool LauncherApp::reduce_motion() const {
#ifdef THPS_P8_GUI_TEST_HOOKS
  if (test_calm_ >= 0) return test_calm_ != 0;
#endif
  return settings_model_.reduce_motion();
}

void LauncherApp::SetAdoptionNotice(const std::vector<std::filesystem::path>& from,
                                    const std::filesystem::path& to) {
  adoption_from_ = AdoptionNoticeSources(from);
  adoption_to_ = to.string();
}

void LauncherApp::SetBaseDisplayScale(float scale) {
  base_display_scale_ = scale > 0.0f ? scale : 1.0f;
  ApplyPresentationPrefs();
}

void LauncherApp::ApplyPresentationPrefs() {
  if (!context_) return;
  context_->SetDensityIndependentPixelRatio(
      base_display_scale_ * static_cast<float>(ui_scale_percent()) /
      100.0f);
  // The class names are the whole contract with tokens-hc.rcss / components.rcss.
  if (shell_) {
    shell_->SetClass("hc", high_contrast());
    shell_->SetClass("calm", reduce_motion());
    const bool big = ui_scale_percent() >= 130;
    shell_->SetClass("big", big);
    if (big != big_layout_) {
      big_layout_ = big;
      // The detail pane is a drawer at large sizes: closed until Y opens it.
      settings_help_visible_ = !big;
      RenderSettingsDetail();
    }
  }
}

// -------------------------------------------------------------- extraction ---

void LauncherApp::BeginExtract() {
  SetState(State::kExtracting);
  eta_.Reset();
  eta_.AddSample(NowMs(), 0);
  setup_copy_signature_.clear();
  extract_progress_.store(0.0);
  extract_done_.store(0);
  extract_total_.store(disc_bytes_);
  extract_result_.store(0);
  extract_cancelled_.store(false);

  const std::string tool =
      platform::SiblingExe(paths_.program_root(), "thps_p8_identify").string();
  const std::string game_dir = paths_.game_root().string();
  const std::string image = disc_path_;

  // The worker only writes atomics. Every RmlUi call stays on the loop.
  extract_thread_ = std::thread([this, tool, game_dir, image]() {
    platform::Child child = platform::Start(
        {tool, "--identify_disc=" + image, "--extract_to=" + game_dir, "--json"});
    if (!child.valid()) {
      extract_result_.store(2);
      return;
    }
    {
      // Published before the first read, so a Cancel arriving in the same frame
      // as the start still finds something to stop.
      std::lock_guard<std::mutex> lock(extract_mutex_);
      extract_child_ = std::make_unique<platform::Child>(std::move(child));
    }

    bool exact = false;
    platform::Child* running = nullptr;
    {
      std::lock_guard<std::mutex> lock(extract_mutex_);
      running = extract_child_.get();
    }
    const int rc = running->Drain([this, &exact](const std::string& line) {
      double fraction = 0.0;
      unsigned long long done = 0, total = 0;
      if (std::sscanf(line.c_str(), "PROGRESS %lf %llu %llu", &fraction, &done, &total) == 3) {
        extract_progress_.store(fraction);
        extract_done_.store(done);
        if (total) extract_total_.store(total);
      } else if (line.find("\"EXACT\"") != std::string::npos) {
        exact = true;
      }
    });

    {
      std::lock_guard<std::mutex> lock(extract_mutex_);
      extract_child_.reset();
    }

    if (extract_cancelled_.load()) {
      // Remove the partial. install.toml is written last, so the install
      // already reads as "not done" and first run would simply repeat - but the
      // orphaned bytes were never reclaimed, and 4.7 GB of them is not
      // something to leave lying in a folder the user was told is portable.
      std::error_code ec;
      std::filesystem::remove_all(game_dir, ec);
      if (ec) {
        std::fprintf(stderr, "thps_p8_gui: could not remove partial install at %s: %s\n",
                     game_dir.c_str(), ec.message().c_str());
      }
      extract_result_.store(3);
      return;
    }
    extract_result_.store((rc == 0 && exact) ? 1 : 2);
  });
}

void LauncherApp::CancelExtract() {
  if (state_ != State::kExtracting && !extract_thread_.joinable()) return;
  extract_cancelled_.store(true);
  std::lock_guard<std::mutex> lock(extract_mutex_);
  if (extract_child_) extract_child_->RequestStop();
}

void LauncherApp::JoinExtractThread() {
  if (extract_thread_.joinable()) extract_thread_.join();
}

bool LauncherApp::WriteInstallMarker() {
  std::error_code ec;
  std::filesystem::create_directories(paths_.install_metadata_root() / "config", ec);
  std::ofstream marker(paths_.install_metadata_root() / "config" / "install.toml",
                       std::ios::trunc);
  if (!marker) return false;
  // Written last, on purpose: IsInstalled() keys off this file, so a run that
  // dies mid-extract leaves a first-run install rather than a broken "ready"
  // one. The disc path is recorded for provenance only - nothing reads it back
  // to find game data, because the game data is inside this directory.
  marker << "# Written by thps_p8_gui on first run. Delete to set up again.\n"
         << "[install]\n"
         << "game_data = \"game\"\n"
         << "source_image = \"" << disc_path_ << "\"\n";
  marker.close();
  return bool(marker);
}

void LauncherApp::AfterInstall() {
  // There is no "Done / Continue" screen: first run ends in the Play section. On a
  // native stage the graphics step is the last part of setup, so it follows the
  // copy straight away (its consent screen still has to be answered by the
  // player; nothing runs by itself).
  nav_.EnterShell(NavSection::Play);
  if (translation_) translation_->Evaluate();
  // Preparing graphics runs the translator, built for the same CPU level as the game: not on a CPU that lacks it.
  const bool graphics = cpu_refusal_.empty() && translation_required_ && translation_ && !TranslationGateOpen();
  setup_chain_ = graphics;
  RefreshHomeState();
  if (graphics) {
    OpenPrepareScreen();
  } else {
    (void)setup_.OnGraphicsDone();
    RenderShell();
    FocusShellElement({}, NavSection::Play);
    ShowToast("launcher.toast.installed");
  }
}

// --- v1 Play section ----------------------------------------------------------

namespace {

// The ids the Play section owns; focus inside them follows the phase.
bool IsPlayControlId(const std::string& id) {
  return id == "play_primary" || id == "play_stop" || id == "play_cleanup" ||
         id == "play_settings" || id == "play_notice_action";
}

std::string ReadWholeFile(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void SetVisible(Rml::Element* element, bool visible, const char* shown) {
  if (element) element->SetProperty("display", visible ? shown : "none");
}

// A control that cannot be used right now: dimmed, announced as disabled, and
// out of the focus order so the pad never lands on it.
void SetUsable(Rml::Element* button, bool usable) {
  if (!button) return;
  button->SetClass("off", !usable);
  button->SetAttribute("disabled", !usable);
  if (usable) {
    button->RemoveProperty("tab-index");
  } else {
    button->SetProperty("tab-index", "none");
  }
}

}  // namespace

// --- v1 Setup -----------------------------------------------------------------

namespace {

std::string HomeDirectory() {
#if defined(_WIN32)
  const char* home = std::getenv("USERPROFILE");
#else
  const char* home = std::getenv("HOME");
#endif
  return home ? home : std::string{};
}

// The list of removable volumes the browser offers. Tests substitute a folder
// whose children stand in for mounted drives, so a developer's real USB sticks
// never leak into a capture.
std::vector<std::filesystem::path> MediaRoots() {
#ifdef THPS_P8_GUI_TEST_HOOKS
  if (const char* fake = SDL_getenv("THPS_P8_GUI_TEST_MEDIA_ROOT")) {
    std::vector<std::filesystem::path> volumes;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(fake, ec))
      if (!ec && entry.is_directory(ec)) volumes.push_back(entry.path());
    std::sort(volumes.begin(), volumes.end());
    return volumes;
  }
#endif
  return platform::RemovableMediaRoots();
}

// Keeps the tail of a long path: the folder the player is in matters, the
// prefix far less.
std::string ShortPath(const std::filesystem::path& path) {
  const std::string text = path.string();
  constexpr std::size_t kMax = 64;
  if (text.size() <= kMax) return text;
  std::string tail = text.substr(text.size() - (kMax - 1));
  const std::size_t slash = tail.find('/');
  if (slash != std::string::npos && slash < 16) tail = tail.substr(slash);
  return "\xE2\x80\xA6" + tail;
}

}  // namespace

void LauncherApp::MountSetupPartial() {
  if (!shell_ || setup_partial_mounted_) return;
  Rml::Element* mount = shell_->GetElementById("shell_setup");
  if (!mount) return;
  const std::string text = ReadWholeFile(ui_dir_ / "setup.rml");
  const std::size_t open = text.find("<partial>");
  const std::size_t close = text.rfind("</partial>");
  if (open == std::string::npos || close == std::string::npos || close < open) {
    std::fprintf(stderr, "thps_p8_gui: setup.rml is missing or malformed\n");
    return;
  }
  mount->SetInnerRML(text.substr(open + 9, close - (open + 9)));
  setup_partial_mounted_ = true;
}

CopyProgress LauncherApp::CurrentCopyProgress() const {
  CopyProgress progress;
  progress.done = extract_done_.load();
  progress.total = extract_total_.load();
  progress.fraction = extract_progress_.load();
  progress.bytes_per_second = eta_.BytesPerSecond();
  progress.eta_seconds = eta_.EtaSeconds(progress.total);
#ifdef THPS_P8_GUI_TEST_HOOKS
  // Test-only: wall-clock rate and ETA differ run to run, so a capture pins them.
  if (SDL_getenv("THPS_P8_GUI_TEST_PIN_COPY")) {
    progress.bytes_per_second = 38e6;
    progress.eta_seconds = 58;
  }
#endif
  return progress;
}

void LauncherApp::ApplySetupNav() {
  if (!shell_ || nav_.mode() != NavMode::Setup) return;
  NavSetupStep step = NavSetupStep::Welcome;
  switch (setup_.phase()) {
    case SetupPhase::Browse:
    case SetupPhase::Verifying:
    case SetupPhase::Failed: step = NavSetupStep::ChooseDisc; break;
    case SetupPhase::Copying: step = NavSetupStep::Copy; break;
    default: break;
  }
  nav_.SetSetupStep(step);
}

void LauncherApp::FocusSetup(const std::string& remembered) {
  if (!shell_ || nav_.mode() != NavMode::Setup || nav_.modal_depth() > 0) return;
  if (!remembered.empty() &&
      (remembered.starts_with("setup_") || remembered.starts_with("db_"))) {
    Rml::Element* element = shell_->GetElementById(remembered);
    if (element && element->IsVisible(true)) {
      element->Focus();
      return;
    }
  }
  const char* wanted = "setup_browse";
  switch (setup_.phase()) {
    case SetupPhase::Welcome:
      wanted = nearby_discs_.empty() ? "setup_browse" : "setup_install_nearby";
      break;
    case SetupPhase::Browse: wanted = "db_row_0"; break;
    case SetupPhase::Verifying: wanted = "setup_check_cancel"; break;
    case SetupPhase::Copying: wanted = "setup_stop"; break;
    case SetupPhase::Failed: wanted = "setup_fail_primary"; break;
    default: break;
  }
  if (Rml::Element* element = shell_->GetElementById(wanted)) element->Focus();
}

bool LauncherApp::SetupOwnsBack() const {
  if (!shell_ || nav_.mode() != NavMode::Setup || nav_.modal_depth() > 0) return false;
  const SetupPhase phase = setup_.phase();
  return phase == SetupPhase::Browse || phase == SetupPhase::Verifying ||
         phase == SetupPhase::Failed;
}

// B inside setup. It only ever goes back or asks (never starts or removes
// anything): up a folder, out of the browser, out of a failure, out of a check.
// Welcome (double-B quit) and Copy (the Stop confirmation) stay with the core.
bool LauncherApp::HandleSetupBack() {
  if (!SetupOwnsBack()) return false;
  nav_.NoteOtherInput();
  switch (setup_.phase()) {
    case SetupPhase::Browse:
      if (!browser_dir_.empty()) {
        BrowserUp();
      } else {
        (void)setup_.CloseBrowser();
        ApplySetupNav();
        RenderShell();
        FocusSetup({});
      }
      return true;
    case SetupPhase::Verifying:
      CancelVerify();
      return true;
    case SetupPhase::Failed:
      setup_.Restart();
      SetState(State::kWelcome);
      ApplySetupNav();
      RenderShell();
      FocusSetup({});
      return true;
    default:
      return false;
  }
}

void LauncherApp::EnterBrowser() {
  browser_roots_ = DiscBrowseRoots(paths_.program_root(), HomeDirectory(), MediaRoots(),
                                   disc_search_dir_);
  if (!browser_dir_.empty()) {
    // Coming back after a failed pick: reopen the folder it was in.
    ListBrowserDirectory(browser_dir_, {});
    return;
  }
  browser_listing_ = {};
  browser_signature_.clear();
  ApplySetupNav();
  RenderShell();
  FocusSetup({});
}

void LauncherApp::ListBrowserDirectory(const std::filesystem::path& dir,
                                       const std::string& focus) {
  BrowseOptions options;
  options.sort = browser_sort_;
  browser_dir_ = dir;
  browser_listing_ = ListDiscDirectory(dir, options);
  browser_signature_.clear();
  ApplySetupNav();
  RenderShell();
  FocusSetup(focus);
}

void LauncherApp::BrowserUp() {
  bool at_root = false;
  for (const BrowseRoot& root : browser_roots_)
    if (root.path == browser_dir_) at_root = true;
  const std::filesystem::path parent = BrowseParent(browser_dir_);
  if (at_root || parent.empty()) {
    browser_dir_.clear();
    browser_listing_ = {};
    browser_signature_.clear();
    ApplySetupNav();
    RenderShell();
    FocusSetup({});
    return;
  }
  ListBrowserDirectory(parent, {});
}

void LauncherApp::RenderBrowser() {
  if (!shell_) return;
  Rml::Element* list = shell_->GetElementById("db_list");
  if (!list) return;
  const auto t = [&](const char* key) { return localization_.Translate(key); };
  const bool roots_view = browser_dir_.empty();

  std::vector<BrowserRow> rows;
  std::string rml, path_text, note;
  const auto add_row = [&](BrowserRow row, const std::string& label,
                           const std::string& value) {
    rml += "<button id=\"db_row_" + std::to_string(rows.size()) +
           "\" class=\"btn row bg-2 fg-text-1\" data-role=\"list-item\">"
           "<span class=\"row-label t-body\">" +
           Rml::StringUtilities::EncodeRml(label) +
           "</span><span class=\"row-value t-label fg-accent\">" +
           Rml::StringUtilities::EncodeRml(value) + "</span></button>";
    rows.push_back(std::move(row));
  };
  const std::string chevron = "\xE2\x80\xBA";

  if (roots_view) {
    path_text = t("launcher.setup.browser.where");
    for (const BrowseRoot& root : browser_roots_) {
      std::string label;
      if (root.kind == "launcher")
        label = localization_.Format("launcher.setup.browser.root.launcher",
                                     {{"name", root.label}});
      else if (root.kind == "beside")
        label = localization_.Format("launcher.setup.browser.root.beside",
                                     {{"name", root.label}});
      else if (root.kind == "disc") label = t("launcher.setup.browser.root.disc");
      else if (root.kind == "downloads") label = t("launcher.setup.browser.root.downloads");
      else if (root.kind == "media")
        label = localization_.Format("launcher.setup.browser.root.media",
                                     {{"name", root.label}});
      else label = localization_.Format("launcher.setup.browser.root.home",
                                        {{"name", root.label}});
      add_row({BrowserRow::Kind::Root, root.path}, label, chevron);
    }
    add_row({BrowserRow::Kind::Picker, {}}, t("launcher.setup.browser.picker"), chevron);
  } else {
    path_text = ShortPath(browser_dir_);
    add_row({BrowserRow::Kind::Up, {}}, t("launcher.setup.browser.up"), "");
    for (const DiscEntry& entry : browser_listing_.entries)
      add_row({entry.is_dir ? BrowserRow::Kind::Dir : BrowserRow::Kind::File, entry.path},
              entry.name, entry.is_dir ? chevron : SetupBytesText(entry.size));
    switch (browser_listing_.error) {
      case BrowseError::None:
        if (browser_listing_.entries.empty()) note = t("launcher.setup.browser.empty");
        break;
      case BrowseError::PermissionDenied:
        note = t("launcher.setup.browser.error.permission");
        break;
      case BrowseError::NotFound:
        note = t("launcher.setup.browser.error.missing");
        break;
      default: note = t("launcher.setup.browser.error.generic"); break;
    }
    if (note.empty() && browser_listing_.truncated)
      note = localization_.Format(
          "launcher.setup.browser.truncated",
          {{"count", std::to_string(browser_listing_.entries.size())}});
  }
  browser_rows_ = std::move(rows);

  SetDocumentText(shell_, "db_path", path_text);
  SetDocumentText(shell_, "db_note", note);
  SetVisible(shell_->GetElementById("db_note"), !note.empty(), "block");
  SetDocumentText(shell_, "db_sort",
                  t(browser_sort_ == BrowseSort::Size
                        ? "launcher.setup.browser.sort_size"
                        : "launcher.setup.browser.sort_name"));
  SetVisible(shell_->GetElementById("db_sort"), !roots_view, "block");

  const std::string signature = (roots_view ? "r|" : "d|") + browser_dir_.string() + "|" + rml;
  if (signature != browser_signature_) {
    list->SetInnerRML(rml);
    browser_signature_ = signature;
    list->SetScrollTop(0.0f);
  }
  // RmlUi's spatial navigation does not cross a scrolling container's edge, so
  // the list's top edge is wired to the sort button by hand.
  if (Rml::Element* first = shell_->GetElementById("db_row_0")) {
    if (roots_view) first->RemoveProperty("nav-up");
    else first->SetProperty("nav-up", "#db_sort");
  }
  if (Rml::Element* sort = shell_->GetElementById("db_sort"))
    sort->SetProperty("nav-down", "#db_row_0");
}

void LauncherApp::RenderSetup(bool progress_only) {
  if (!shell_) return;
  const bool show = nav_.mode() == NavMode::Setup;
  if (show) MountSetupPartial();
  SetVisible(shell_->GetElementById("shell_setup"), show, "flex");
  if (!show || !setup_partial_mounted_) return;

  const std::string file =
      std::filesystem::path(setup_.disc_path()).filename().string();
  const std::uint64_t free_bytes =
      setup_.phase() == SetupPhase::Welcome ? InstallVolumeFreeBytes() : 0;
  const SetupView view = BuildSetupView(setup_, CurrentCopyProgress(), free_bytes, file,
                                        localization_);

  if (progress_only) {
    if (view.panel == SetupPanel::Copy) {
      const std::string signature =
          view.copy_percent + "|" + view.copy_detail + "|" + view.copy_status;
      if (signature == setup_copy_signature_) return;
      setup_copy_signature_ = signature;
      SetDocumentText(shell_, "setup_copy_status", view.copy_status);
      SetDocumentText(shell_, "setup_copy_percent", view.copy_percent);
      SetDocumentText(shell_, "setup_copy_detail", view.copy_detail);
      if (Rml::Element* fill = shell_->GetElementById("setup_copy_fill"))
        fill->SetProperty("width",
                          std::to_string(int(view.copy_fraction * 1000.0) / 10.0) + "%");
    } else if (view.panel == SetupPanel::Checking) {
      if (Rml::Element* fill = shell_->GetElementById("setup_check_fill")) {
        float phase = reduce_motion()
            ? 0.3f  // reduce motion: a still segment, not a sliding one
            : float((NowMs() - check_since_ms_) % 1500) / 1500.0f;
#ifdef THPS_P8_GUI_TEST_HOOKS
        if (SDL_getenv("THPS_P8_GUI_TEST_PIN_COPY")) phase = 0.3f;  // repeatable capture
#endif
        fill->SetProperty("margin-left", std::to_string(int(320.0f * phase)) + "dp");
      }
    }
    return;
  }

  // The chip in the top bar says where the player is, in words.
  if (Rml::Element* chip = shell_->GetElementById("shell_status")) {
    chip->SetInnerRML(Rml::StringUtilities::EncodeRml(
        localization_.Translate("launcher.setup.chip")));
    chip->SetClass("s-ok", false);
    chip->SetClass("s-warn", false);
    chip->SetClass("s-danger", false);
    chip->SetClass("s-accent", true);
  }
  if (Rml::Element* content = shell_->GetElementById("shell_content"))
    content->SetClass("fit", view.panel == SetupPanel::Browser);

  SetDocumentText(shell_, "setup_title", view.title);
  SetDocumentText(shell_, "setup_caption", view.caption);
  for (std::size_t i = 0; i < 4; ++i) {
    const std::string stem = "setup_step_" + std::to_string(i);
    Rml::Element* item = shell_->GetElementById(stem);
    SetVisible(item, i < view.steps.size(), "flex");
    if (i >= view.steps.size()) continue;
    const auto state = view.steps[i].state;
    SetDocumentText(shell_, (stem + "_label").c_str(), view.steps[i].label);
    if (Rml::Element* dot = shell_->GetElementById(stem + "_dot")) {
      dot->SetClass("bg-ok", state == SetupFlow::StepState::Done);
      dot->SetClass("bg-accent", state == SetupFlow::StepState::Active);
      dot->SetClass("bg-line", state == SetupFlow::StepState::Pending);
      dot->SetClass("bg-danger", state == SetupFlow::StepState::Failed);
    }
    if (Rml::Element* label = shell_->GetElementById(stem + "_label")) {
      label->SetClass("fg-text-2", state == SetupFlow::StepState::Done);
      label->SetClass("fg-text-1", state == SetupFlow::StepState::Active);
      label->SetClass("fg-text-3", state == SetupFlow::StepState::Pending);
      label->SetClass("fg-danger", state == SetupFlow::StepState::Failed);
    }
  }

  const struct { const char* id; SetupPanel panel; } panels[] = {
      {"setup_welcome", SetupPanel::Welcome}, {"setup_browser", SetupPanel::Browser},
      {"setup_checking", SetupPanel::Checking}, {"setup_copy", SetupPanel::Copy},
      {"setup_failed", SetupPanel::Failed}};
  for (const auto& panel : panels)
    SetVisible(shell_->GetElementById(panel.id), view.panel == panel.panel, "flex");

  switch (view.panel) {
    case SetupPanel::Welcome: {
      SetDocumentText(shell_, "setup_need_heading", view.need_heading);
      SetDocumentText(shell_, "setup_need_disc", view.need_disc);
      SetDocumentText(shell_, "setup_need_space", view.need_space);
      SetDocumentText(shell_, "setup_privacy", view.privacy);
      for (std::size_t i = 0; i < kMaxNearbyDiscs; ++i) {
        const std::string id = NearbyButtonId(i);
        const bool shown = i < nearby_discs_.size();
        SetVisible(shell_->GetElementById(id), shown, "block");
        if (shown)
          SetDocumentText(shell_, id.c_str(),
                          localization_.Format(
                              "launcher.setup.button.nearby",
                              {{"filename",
                                std::filesystem::path(nearby_discs_[i]).filename().string()}}));
      }
      SetDocumentText(shell_, "setup_browse",
                      localization_.Translate("launcher.setup.button.browse"));
      SetDocumentText(shell_, "setup_not_now",
                      localization_.Translate("launcher.setup.button.not_now"));
      break;
    }
    case SetupPanel::Browser:
      RenderBrowser();
      break;
    case SetupPanel::Checking:
      SetDocumentText(shell_, "setup_check_body", view.checking_body);
      SetDocumentText(shell_, "setup_check_note", view.checking_note);
      SetDocumentText(shell_, "setup_check_cancel",
                      localization_.Translate("launcher.setup.action.back"));
      break;
    case SetupPanel::Copy:
      setup_copy_signature_.clear();
      SetDocumentText(shell_, "setup_copy_status", view.copy_status);
      SetDocumentText(shell_, "setup_copy_percent", view.copy_percent);
      SetDocumentText(shell_, "setup_copy_detail", view.copy_detail);
      SetDocumentText(shell_, "setup_copy_note", view.copy_note);
      SetDocumentText(shell_, "setup_stop", view.copy_stop);
      if (Rml::Element* fill = shell_->GetElementById("setup_copy_fill"))
        fill->SetProperty("width",
                          std::to_string(int(view.copy_fraction * 1000.0) / 10.0) + "%");
      break;
    case SetupPanel::Failed: {
      SetDocumentText(shell_, "setup_fail_label", view.fail_label);
      SetDocumentText(shell_, "setup_fail_title", view.fail_title);
      SetDocumentText(shell_, "setup_fail_body", view.fail_body);
      setup_fail_actions_.clear();
      setup_fail_actions_.push_back(view.primary.action);
      SetDocumentText(shell_, "setup_fail_primary", view.primary.label);
      for (std::size_t i = 0; i < 2; ++i) {
        const std::string id = "setup_fail_second_" + std::to_string(i);
        const bool have = i < view.secondary.size();
        SetVisible(shell_->GetElementById(id), have, "block");
        if (have) {
          setup_fail_actions_.push_back(view.secondary[i].action);
          SetDocumentText(shell_, id.c_str(), view.secondary[i].label);
        }
      }
      break;
    }
  }
}

void LauncherApp::ApplySetupCommand(SetupCommand command) {
  switch (command) {
    case SetupCommand::None:
      break;
    case SetupCommand::ShowBrowser:
      EnterBrowser();
      return;
    case SetupCommand::ShowWelcome:
      SetState(State::kWelcome);
      break;
    case SetupCommand::Verify:
      VerifyPicked(setup_.disc_path());
      return;
    case SetupCommand::CheckSpace:
      if (RunSpaceCheck()) BeginExtract();
      break;
    case SetupCommand::Quit:
      quit_requested_ = true;
      return;
  }
  ApplySetupNav();
  RenderShell();
  FocusSetup({});
}

bool LauncherApp::OnSetupAction(const std::string& id) {
  if (const std::size_t nearby = NearbyButtonIndex(id); nearby != kMaxNearbyDiscs) {
    if (nearby < nearby_discs_.size() && setup_.phase() == SetupPhase::Welcome)
      VerifyPicked(nearby_discs_[nearby]);
  } else if (id == "setup_browse") {
    if (setup_.OpenBrowser()) {
      browser_dir_.clear();
      EnterBrowser();
    }
  } else if (id == "setup_not_now") {
    // "Not now" leaves the launcher: ask first, so a stray press on the first
    // screen of a first run is not a way out of it.
    ApplyNavResult(nav_.OpenModal(NavModal::QuitLauncher, FocusedShellId()));
  } else if (id == "setup_stop") {
    if (setup_.phase() == SetupPhase::Copying)
      ApplyNavResult(nav_.OpenModal(NavModal::StopCopying, FocusedShellId()));
  } else if (id == "setup_check_cancel") {
    if (setup_.phase() == SetupPhase::Verifying) CancelVerify();
  } else if (id == "setup_fail_primary" || id == "setup_fail_second_0" ||
             id == "setup_fail_second_1") {
    const std::size_t index = id == "setup_fail_primary" ? 0
                              : id == "setup_fail_second_0" ? 1 : 2;
    if (index < setup_fail_actions_.size())
      ApplySetupCommand(setup_.Apply(setup_fail_actions_[index]));
  } else if (id == "db_sort") {
    if (setup_.phase() == SetupPhase::Browse && !browser_dir_.empty()) {
      browser_sort_ = browser_sort_ == BrowseSort::Name ? BrowseSort::Size
                                                        : BrowseSort::Name;
      ListBrowserDirectory(browser_dir_, "db_sort");
    }
  } else if (id.starts_with("db_row_")) {
    if (setup_.phase() != SetupPhase::Browse) return true;
    const std::size_t index = std::strtoul(id.c_str() + 7, nullptr, 10);
    if (index >= browser_rows_.size()) return true;
    const BrowserRow row = browser_rows_[index];
    switch (row.kind) {
      case BrowserRow::Kind::Up: BrowserUp(); break;
      case BrowserRow::Kind::Root:
      case BrowserRow::Kind::Dir: ListBrowserDirectory(row.path, {}); break;
      case BrowserRow::Kind::File: VerifyPicked(row.path.string()); break;
      case BrowserRow::Kind::Picker: BeginPick(); break;
    }
  } else {
    return false;
  }
  return true;
}

void LauncherApp::MountPlayPartial() {
  if (!shell_ || play_partial_mounted_) return;
  Rml::Element* mount = shell_->GetElementById("shell_play");
  if (!mount) return;
  // play.rml is a fragment, not a document: everything inside <partial>.
  const std::string text = ReadWholeFile(ui_dir_ / "play.rml");
  const std::size_t open = text.find("<partial>");
  const std::size_t close = text.rfind("</partial>");
  if (open == std::string::npos || close == std::string::npos || close < open) {
    std::fprintf(stderr, "thps_p8_gui: play.rml is missing or malformed\n");
    return;
  }
  mount->SetInnerRML(text.substr(open + 9, close - (open + 9)));
  play_partial_mounted_ = true;
}

void LauncherApp::RenderPlay() {
  if (!shell_) return;
  const bool quick = state_ == State::kQuickStart;
  const bool starting = state_ == State::kStarting || quick;
  const bool checking = state_ == State::kChecking;
  // A CPU that cannot run the game outranks every other state: nothing it could clear would make Play work.
  const bool cpu = !cpu_refusal_.empty();
  const bool blocked = cpu || state_ == State::kBlocked;
  const bool debris = !cpu && state_ == State::kDebris;
  const bool ready = !cpu && !checking && !blocked && !debris;  // Ready or Starting

  // The Starting layer covers the whole shell and is independent of the section.
  SetVisible(shell_->GetElementById("shell_starting"), starting, "flex");
  if (starting) {
    SetDocumentText(shell_, "starting_title",
                    localization_.Translate(quick ? "launcher.play.quickstart.title"
                                                  : "launcher.play.starting.title"));
    SetDocumentText(shell_, "starting_body",
                    localization_.Translate(quick ? "launcher.play.quickstart.body"
                                                  : "launcher.play.starting.body"));
    UpdateStartingBar();
  }
  // The splash's one control: B (or the pad's East button) opens the launcher.
  SetVisible(shell_->GetElementById("starting_hint"), quick, "flex");
  if (quick) {
    {
      const auto requested = settings_model_.gamepad_prompt_labels();
      const auto manual = requested ? LauncherGamepadPromptStyleForSetting(*requested)
                                    : std::optional<LauncherGamepadPromptStyle>{};
      ApplyChipIcon(shell_->GetElementById("starting_hint_chip"), QuickStartBackGlyph(),
                    ResolvePromptGlyphSet(input_prompt_source_, manual));
    }
    SetDocumentText(shell_, "starting_hint_label",
                    localization_.Translate("launcher.play.quickstart.hint"));
  }

  // Status chip in the top bar.
  if (Rml::Element* chip = nav_.mode() == NavMode::Shell
                               ? shell_->GetElementById("shell_status")
                               : nullptr) {
    const char* key = starting ? "launcher.play.chip.starting"
                      : checking ? "launcher.play.chip.checking"
                      : cpu ? "launcher.play.chip.unsupported"
                      : blocked ? "launcher.play.chip.blocked"
                      : debris ? "launcher.play.chip.debris"
                               : "launcher.play.chip.ready";
    chip->SetInnerRML(Rml::StringUtilities::EncodeRml(localization_.Translate(key)));
    chip->SetClass("s-ok", state_ == State::kReady);
    chip->SetClass("s-warn", debris);
    chip->SetClass("s-danger", blocked);
    chip->SetClass("s-accent", starting);
  }

  Rml::Element* play = shell_->GetElementById("shell_play");
  const bool show = nav_.mode() == NavMode::Shell &&
                    nav_.section() == NavSection::Play && nav_.pushed_depth() == 0;
  SetVisible(play, show, "flex");
  if (!show || !play_partial_mounted_) return;

  const char* phase = cpu ? "unsupported" : checking ? "checking" : blocked ? "blocked"
                      : debris ? "debris" : "ready";
  SetDocumentText(shell_, "play_title",
                  localization_.Translate(std::string("launcher.play.hero.") + phase));
  SetDocumentText(shell_, "play_subtitle",
                  localization_.Translate(std::string("launcher.play.subtitle.") + phase));

  // Problem banner: a live copy of the game, or temporary data left behind.
  Rml::Element* problem = shell_->GetElementById("play_problem");
  SetVisible(problem, blocked || debris, "flex");
  if (blocked || debris) {
    problem->SetClass("bd-danger", blocked);
    problem->SetClass("bd-warn", debris);
    if (Rml::Element* label = shell_->GetElementById("play_problem_label")) {
      label->SetClass("fg-danger", blocked);
      label->SetClass("fg-warn", debris);
    }
    SetDocumentText(shell_, "play_problem_label",
                    localization_.Translate("launcher.play.banner.problem"));
    SetDocumentText(shell_, "play_problem_title",
                    cpu ? cpu_refusal_
                        : localization_.Translate(blocked ? "launcher.play.blocked.title"
                                                          : "launcher.play.debris.title"));
    SetDocumentText(shell_, "play_problem_body",
                    localization_.Translate(
                        cpu ? "launcher.play.unsupported.body"
                        : blocked ? "launcher.play.blocked.body"
                        : play_cleaning_ ? "launcher.play.cleaning.body"
                                         : "launcher.play.debris.body"));
    SetDocumentText(shell_, "play_problem_poll",
                    cpu ? std::string() : localization_.Translate("launcher.play.polling"));
  }

  // Primary: Play when it can be pressed, otherwise the reason it cannot.
  Rml::Element* primary = shell_->GetElementById("play_primary");
  SetDocumentText(shell_, "play_primary",
                  localization_.Translate(
                      ready ? "launcher.play.button.play"
                      : cpu ? "launcher.play.button.unsupported"
                      : checking ? "launcher.play.button.checking"
                      : blocked ? "launcher.play.button.blocked"
                                : "launcher.play.button.debris"));
  SetUsable(primary, ready);

  // Remedies, shown only for the problem they answer.
  SetVisible(shell_->GetElementById("play_actions"), (blocked && !cpu) || debris, "flex");
  Rml::Element* stop = shell_->GetElementById("play_stop");
  Rml::Element* cleanup = shell_->GetElementById("play_cleanup");
  SetVisible(stop, blocked && !cpu, "block");
  SetVisible(cleanup, debris, "block");
  SetDocumentText(shell_, "play_stop",
                  localization_.Translate("launcher.play.action.stop"));
  SetDocumentText(shell_, "play_cleanup",
                  localization_.Translate(play_cleaning_
                                              ? "launcher.play.action.cleaning"
                                              : "launcher.play.action.cleanup"));
  SetUsable(cleanup, !play_cleaning_);

  // What Play will use. Not relevant while Play is unavailable.
  const bool summary = ready || checking;
  SetVisible(shell_->GetElementById("play_summary"), summary, "flex");
  if (summary) {
    const bool native_stage = IsNativeStage(paths_.program_root());
    const LaunchSummary lines = BuildLaunchSummary(
        settings_model_, displays_, paths_.profile_name(), localization_,
        native_stage);
    // The native renderer does not use picture shape or performance boost, so
    // there is nothing honest to say on that row (release gap B2).
    SetVisible(shell_->GetElementById("play_sum_picture_row"), !native_stage, "flex");
    SetDocumentText(shell_, "play_summary_title",
                    localization_.Translate("launcher.play.summary.title"));
    SetDocumentText(shell_, "play_sum_resolution_label", lines.resolution.label);
    SetDocumentText(shell_, "play_sum_resolution_value", lines.resolution.value);
    SetDocumentText(shell_, "play_sum_picture_label", lines.picture.label);
    SetDocumentText(shell_, "play_sum_picture_value", lines.picture.value);
    SetDocumentText(shell_, "play_sum_profile_label", lines.profile.label);
    SetDocumentText(shell_, "play_sum_profile_value", lines.profile.value);
    SetDocumentText(shell_, "play_settings",
                    localization_.Translate("launcher.play.action.settings"));
  }

  // The one-time graphics step, when this stage needs it and it has not been
  // done (or is out of date): pressing Play leads into it.
  const bool prepare_notice = (ready || checking) && translation_required_ &&
                              translation_ && !TranslationGateOpen();
  SetVisible(shell_->GetElementById("play_prepare"), prepare_notice, "flex");
  if (prepare_notice && GraphicsBlocked()) {
    SetDocumentText(shell_, "play_prepare_label",
                    localization_.Translate("launcher.play.graphics.label"));
    SetDocumentText(shell_, "play_prepare_body",
                    localization_.Translate("launcher.play.graphics.body"));
  } else if (prepare_notice) {
    SetDocumentText(shell_, "play_prepare_label",
                    localization_.Translate("launcher.play.prepare.label"));
    SetDocumentText(shell_, "play_prepare_body",
                    localization_.Translate(
                        PlayPrepareNoticeKey(translation_->evaluation().status)));
  }

  const bool adopted = (ready || checking) && !adoption_from_.empty();
  SetVisible(shell_->GetElementById("play_adopt"), adopted, "flex");
  if (adopted) {
    SetDocumentText(shell_, "play_adopt_label",
                    localization_.Translate("launcher.play.adopt.label"));
    SetDocumentText(shell_, "play_adopt_body",
                    localization_.Format("launcher.play.adopt.body",
                                         {{"from", adoption_from_}, {"to", adoption_to_}}));
  }

  // The last session's outcome. Context, never a blocker.
  const bool notice = state_ == State::kReady && !last_run_note_key_.empty();
  SetVisible(shell_->GetElementById("play_notice"), notice, "flex");
  if (notice) {
    SetDocumentText(shell_, "play_notice_label",
                    localization_.Translate("launcher.play.banner.notice"));
    SetDocumentText(shell_, "play_notice_body",
                    localization_.Translate(last_run_note_key_));
    SetDocumentText(shell_, "play_notice_action",
                    localization_.Translate("launcher.play.notice.action"));
  }
}

void LauncherApp::EnsurePlayFocus() {
  if (!shell_ || !context_ || nav_.mode() != NavMode::Shell ||
      nav_.section() != NavSection::Play || nav_.modal_depth() > 0 ||
      state_ == State::kStarting || state_ == State::kQuickStart)
    return;
  const std::string focused = FocusedShellId();
  // Focus follows the phase only when it is already on a Play control, nowhere,
  // or still on the Play tab where startup left it untouched.
  const bool free_to_move = focused.empty() || IsPlayControlId(focused) ||
                            (focused == "tab_play" && !user_input_seen_);
  if (!free_to_move) return;
  const char* wanted = state_ == State::kBlocked  ? "play_stop"
                       : state_ == State::kDebris ? "play_cleanup"
                       : state_ == State::kReady  ? "play_primary"
                                                  : nullptr;
  if (!wanted) return;
  if (Rml::Element* target = shell_->GetElementById(wanted)) target->Focus();
}

void LauncherApp::PollHomeStatus() {
  if (!home_status_) return;
  const std::int64_t now = NowMs();
  if (const auto update = home_status_->Take(now)) ApplyHomeUpdate(*update);
  // Blocked and Debris clear by themselves (the player closes the game, a
  // sweep lands): ask again once a second, off the frame.
  if (home_status_->RepollDue(now))
    (void)home_status_->RequestCheck();
}

void LauncherApp::ApplyHomeUpdate(const HomeStatusUpdate& update) {
  last_check_ = update.check;
  if (update.swept) play_cleaning_ = false;
  if (state_ == State::kStarting || state_ == State::kQuickStart) return;  // already leaving
  const State before = state_;
  const State next = update.verdict == HomeVerdict::Blocked  ? State::kBlocked
                     : update.verdict == HomeVerdict::Debris ? State::kDebris
                                                             : State::kReady;
  if (next != before) SetState(next);
  RenderShell();
  if (next != before) EnsurePlayFocus();
  // Only the first verdict of a launch may quick start; later ones (a game that was
  // running, a clean-up) never start Play by themselves.
  const bool first_verdict = quick_start_armed_;
  quick_start_armed_ = false;
  if (next == State::kReady && play_when_ready_) {
    play_when_ready_ = false;
    StartPlay();
  } else if (next != State::kReady) {
    play_when_ready_ = false;
  } else if (first_verdict && TryQuickStart()) {
    return;
  }
}

bool LauncherApp::TryQuickStart() {
  // Every Play gate has to be open already, so the splash never leads into a screen
  // that asks something: the setting is on, nothing was pressed yet, the launcher is
  // on the Play section, the game is installed, nothing runs or needs cleaning, the
  // graphics set is prepared (or not required) and the launch argv builds.
  if (!shell_ || !settings_model_.quick_start() || user_input_seen_) return false;
  if (!cpu_refusal_.empty()) return false;
  if (state_ != State::kReady || !IsInstalled()) return false;
  if (settings_recovery_gate_.unresolved()) return false;
  if (nav_.mode() != NavMode::Shell || nav_.section() != NavSection::Play ||
      nav_.pushed_depth() != 0 || nav_.modal_depth() != 0)
    return false;
  if (profile_switch_authority_.original.shader_preparation.configured()) return false;
  InitTranslation();
  if (translation_required_ && translation_) {
    translation_->Evaluate();
    if (!TranslationGateOpen()) return false;
  }
  if (PreflightLaunchArgv().empty()) return false;
  SetState(State::kQuickStart);
  quick_start_since_ms_ = NowMs();
  quick_start_polls_ = 0;
  RenderShell();
  return true;
}

void LauncherApp::PollQuickStart() {
  if (!shell_ || state_ != State::kQuickStart) return;
  ++quick_start_polls_;
  UpdateStartingBar();
  // Frames have been drawn for at least the splash length: hand over to the ordinary
  // Play path (which re-checks every gate and shows the Starting screen).
  if (quick_start_polls_ >= 3 && NowMs() - quick_start_since_ms_ >= quick_start_ms_) {
    SetState(State::kReady);
    StartPlay();
    if (state_ == State::kReady) {  // a gate closed in the meantime: show the launcher
      RenderShell();
      EnsurePlayFocus();
    }
  }
}

void LauncherApp::CancelQuickStart() {
  if (state_ != State::kQuickStart) return;
  quick_start_armed_ = false;
  SetState(State::kReady);
  RenderShell();
  EnsurePlayFocus();
}

std::string LauncherApp::QuickStartBackGlyph() const {
  const auto requested = settings_model_.gamepad_prompt_labels();
  const auto manual = requested
      ? LauncherGamepadPromptStyleForSetting(*requested)
      : std::optional<LauncherGamepadPromptStyle>{};
  const auto items = ResolvePromptBar(NavScreenId::Play, PromptRole::Button,
                                      input_prompt_source_, manual, false);
  for (const PromptItem& item : items) {
    if (item.label_key == PromptLabelCatalogKey(PromptLabel::Back) ||
        item.label_key == PromptLabelCatalogKey(PromptLabel::Quit)) {
      std::string glyphs;
      for (std::size_t i = 0; i < item.glyphs.size(); ++i)
        glyphs += (i ? " " : "") + item.glyphs[i];
      return glyphs;
    }
  }
  return "B";
}

void LauncherApp::StartPlay() {
  if (!shell_) return;
  if (!cpu_refusal_.empty()) {
    // The game cannot run on this CPU (the Play screen says why); nothing is started.
    play_when_ready_ = false;
    return;
  }
  if (state_ == State::kChecking) {
    // `--play` and scripted runs can arrive before the first answer; honour the
    // intent once the check says Ready rather than racing it.
    play_when_ready_ = true;
    return;
  }
  if (state_ != State::kReady) return;
  if (profile_switch_authority_.original.shader_preparation.configured()) {
    // The operator-only profile shader-preparation review (an Xenia-era path,
    // superseded by the first-launch translation step) had its only screen in
    // the retired launcher documents. Without a screen no consent can be
    // given, so fail closed: nothing starts.
    std::fprintf(stderr, "thps_p8_gui: shader-preparation authority was supplied but the "
                         "launcher has no review screen for it; not starting\n");
    ApplyNavResult(nav_.OpenModal(NavModal::LaunchProblem, FocusedShellId()));
    return;
  }
  InitTranslation();
  if (translation_required_ && translation_) {
    // Play on a native stage needs a valid prepared set. Look at the disk as it
    // is now (not at what startup saw); a missing or stale set leads into the
    // consent screen instead of into the game.
    translation_->Evaluate();
    if (!TranslationGateOpen()) {
      OpenPrepareScreen();
      return;
    }
  }
  if (PreflightLaunchArgv().empty()) {
    // Nothing was changed and nothing is lost: say so, instead of quitting.
    ApplyNavResult(nav_.OpenModal(NavModal::LaunchProblem, FocusedShellId()));
    return;
  }
  SetState(State::kStarting);
  starting_since_ms_ = NowMs();
  starting_polls_ = 0;
  RenderShell();
}

void LauncherApp::UpdateStartingBar() {
  Rml::Element* fill = shell_ ? shell_->GetElementById("starting_fill") : nullptr;
  if (!fill) return;
  // A sliding segment, so the bar reads as "working". Held still when a test
  // pins the hold, so captures are repeatable.
  float phase = 0.30f;
  // Reduce motion: the segment stays where it is; the words say what is happening.
  const bool pinned = starting_hold_ms_ != 400 || quick_start_ms_ != 2500;
  if (!pinned && !reduce_motion()) {
    const std::int64_t since = state_ == State::kQuickStart ? quick_start_since_ms_
                                                            : starting_since_ms_;
    phase = float((NowMs() - since) % 1500) / 1500.0f;
  }
  fill->SetProperty("margin-left", std::to_string(int(320.0f * phase)) + "dp");
}

void LauncherApp::PollStarting() {
  if (!shell_ || state_ != State::kStarting || should_launch_) return;
  ++starting_polls_;
  UpdateStartingBar();
  // Frames have been drawn (the loop renders after every Poll) for at least the
  // hold, then the existing D10 handoff runs: close the window, exec the
  // supervisor. The hold is pre-game wall time only; no game input exists yet.
  if (starting_polls_ >= 3 && NowMs() - starting_since_ms_ >= starting_hold_ms_) {
    should_launch_ = true;
    quit_requested_ = true;
    // Measured, not assumed: the hold time is logged.
    std::printf("thps_p8_gui: starting screen held %lld ms over %d frames\n",
                static_cast<long long>(NowMs() - starting_since_ms_),
                starting_polls_);
    std::fflush(stdout);
  }
}

std::vector<std::string> LauncherApp::PreflightLaunchArgv() const {
#ifdef THPS_P8_GUI_TEST_HOOKS
  if (SDL_getenv("THPS_P8_GUI_TEST_EMPTY_ARGV")) return {};
#endif
  // A native stage whose contract names the per-user set must have a valid one
  // right now; the supervisor checks the same thing (cheaply) before it starts
  // the game, so this is the same answer one step earlier, with a modal.
  if (translation_required_ && !TranslationGateOpen()) return {};
  return BuildLaunchArgv();
}

void LauncherApp::StopRunningGame() {
  // The pids come from --check --json, so the GUI never goes looking for
  // processes itself. Then ask again straight away rather than in a second.
  for (const int pid : last_check_.game_pids) platform::RequestStopByPid(pid);
  if (home_status_) (void)home_status_->RequestCheck();
}

void LauncherApp::OnPlayAction(const std::string& id) {
  if (id == "play_primary") {
    StartPlay();
  } else if (id == "play_stop") {
    if (state_ == State::kBlocked)
      ApplyNavResult(nav_.OpenModal(NavModal::StopGame, FocusedShellId()));
  } else if (id == "play_cleanup") {
    if (state_ == State::kDebris && !play_cleaning_ && home_status_) {
      play_cleaning_ = true;
      (void)home_status_->RequestSweep();
      RenderPlay();
    }
  } else if (id == "play_settings") {
    ApplyNavResult(nav_.SelectSection(NavSection::Settings, FocusedShellId()));
  } else if (id == "play_notice_action") {
    // The last session's outcome has a way forward: the support report.
    if (state_ == State::kReady && !last_run_note_key_.empty()) OpenSupportReportV1();
  }
}

// --- first-launch graphics preparation (native stage) -----------------------

namespace {

NativeTranslationConfig MakeTranslationConfig(const ResolvedProfilePaths& paths) {
  NativeTranslationConfig config;
  // The translated set depends on the recipe, the translator and the game data,
  // never on a profile, so it is stored once per install/user under the shared
  // user data root and every profile reuses it. It stays outside anything an
  // update replaces.
  config.store = paths.shared_user_data_root() / native_translation::kStoreDirName;
  // Worker threads: min(cores, 8). The Deck measured 5.7 s at 4 and 4.4 s at 8.
  config.workers = static_cast<int>(
      std::clamp(std::thread::hardware_concurrency(), 1u, 8u));
  config.game_data = paths.game_root() / "DATA";
  config.recipe = paths.program_root() / "recipe" / "native-pair-recipe-v1.tsv";
  config.translator = platform::SiblingExe(paths.program_root() / "translator",
                                           "thps_p8_translate");
  config.sdk_identity = paths.program_version().sdk_rev().value_or("");
  // Shader cooking: a stage that ships the pipeline
  // recipe and the cook tool also cooks this device's pipelines, stored beside
  // the sets and shared by every profile; Play waits for it.
  config.cook = pipeline_cook::DescribeCookInstall(paths.program_root());
  config.pipelines_store = paths.shared_user_data_root() / pipeline_cook::kStoreDirName;
#ifdef THPS_P8_GUI_TEST_HOOKS
  // Test-only: a fixed free-space figure for the step's own check, so the
  // "not enough disk space" screen reads the same on every machine.
  if (const char* fake = SDL_getenv("THPS_P8_GUI_TEST_PREPARE_FREE_BYTES")) {
    const std::uint64_t bytes = std::strtoull(fake, nullptr, 10);
    config.free_space = [bytes](const std::filesystem::path&) { return bytes; };
  }
#endif
  return config;
}

}  // namespace

void LauncherApp::InitTranslation() {
  if (translation_initialised_) return;
  translation_initialised_ = true;
  translation_required_ = LaunchArgsNameTranslationDir(paths_.program_root());
  // Setup has a fourth step (and ends after it) only when this stage needs one.
  setup_.SetGraphicsStep(translation_required_);
  if (!translation_required_) return;
  NativeTranslationConfig config = MakeTranslationConfig(paths_);
  // A set written by an earlier build lives inside the profile; adopt it.
  if (!paths_.runtime_user_data_root().empty())
    (void)AdoptLegacyTranslationStore(
        paths_.runtime_user_data_root() / native_translation::kStoreDirName,
        config.store);
  // Graphics preflight: a stage that ships the pipeline cook runs the native
  // renderer for players, so check the Vulkan device before Prepare and Play.
  const bool native_renderer = config.cook.required();
  translation_ = std::make_unique<NativeTranslationSession>(std::move(config));
  std::optional<graphics_preflight::Capabilities> fake;
#ifdef THPS_P8_GUI_TEST_HOOKS
  if (const char* spec = SDL_getenv("THPS_P8_GUI_TEST_GRAPHICS_PROBE")) {
    fake = graphics_preflight::FakeCapabilities(spec);
    if (!fake) std::fprintf(stderr, "thps_p8_gui: bad THPS_P8_GUI_TEST_GRAPHICS_PROBE '%s'\n", spec);
  }
#endif
  if (native_renderer || fake) {
    graphics_preflight_ = graphics_preflight::Evaluate(
        fake ? *fake : graphics_preflight::QueryCapabilities(),
        graphics_preflight::LaunchArgsUseDepthUnorm24(paths_.program_root()));
    graphics_preflight_.faked = fake.has_value();
    std::fprintf(stderr, "thps_p8_gui: graphics preflight %s\n",
                 graphics_preflight::LogLine(graphics_preflight_).c_str());
  }
  translation_->Evaluate();
}

bool LauncherApp::GraphicsBlocked() const {
  return translation_required_ && graphics_preflight_.ran && !graphics_preflight_.passed;
}

bool LauncherApp::TranslationGateOpen() const {
  if (GraphicsBlocked()) return false;
  return !translation_required_ || !translation_ ||
         translation_->evaluation().status == TranslationStatus::Ready;
}

bool LauncherApp::PrepareScreenOpen() const {
  if (!translation_ || !shell_) return false;
  return nav_.mode() == NavMode::Shell &&
         nav_.top_pushed() == NavPushed::ShaderReview;
}

std::vector<std::string> LauncherApp::TranslationArguments() const {
  // The set, whenever it is ready, even while its pipelines still need a cook:
  // the supervisor then refuses for the cook (or a bench's escape skips only the
  // cook) instead of reporting a missing set. Play itself waits on the full gate.
  if (!translation_required_ || !translation_ || !translation_->evaluation().set_ready)
    return {};
  const TranslationEvaluation& e = translation_->evaluation();
  std::vector<std::string> args;
  // Absolute: the set is shared by every profile, so it is not under the
  // profile's own user data root.
  args.push_back("--native_translation_dir=" + e.set_dir.string());
  const NativeTranslationConfig& config = translation_->config();
  std::error_code ec;
  if (std::filesystem::is_regular_file(config.recipe, ec))
    args.push_back("--native_pair_recipe_file=" + config.recipe.string());
  // The safety net for a pair the recipe does not cover: only where the shipped
  // translator it spawns exists.
  if (std::filesystem::is_regular_file(
          platform::SiblingExe(paths_.program_root() / "translator",
                               "thp8-shader-translator"),
          ec))
    args.push_back("--native_translate_on_miss=true");
  return args;
}

void LauncherApp::MountPreparePartial() {
  if (!shell_ || prepare_partial_mounted_) return;
  Rml::Element* mount = shell_->GetElementById("shell_prepare");
  if (!mount) return;
  const std::string text = ReadWholeFile(ui_dir_ / "prepare.rml");
  const std::size_t open = text.find("<partial>");
  const std::size_t close = text.rfind("</partial>");
  if (open == std::string::npos || close == std::string::npos || close < open) {
    std::fprintf(stderr, "thps_p8_gui: prepare.rml is missing or malformed\n");
    return;
  }
  mount->SetInnerRML(text.substr(open + 9, close - (open + 9)));
  prepare_partial_mounted_ = true;
}

void LauncherApp::OpenPrepareScreen() {
  if (!translation_ || !cpu_refusal_.empty()) return;
  translation_->Evaluate();
  if (!translation_->BeginReview()) return;
  prepare_signature_.clear();
  if (shell_) ApplyNavResult(nav_.Push(NavPushed::ShaderReview, FocusedShellId()));
}

void LauncherApp::RenderPrepare() {
  if (!translation_ || !shell_) return;
  Rml::ElementDocument* doc = shell_;
  const bool open = PrepareScreenOpen();
  MountPreparePartial();
  SetVisible(shell_->GetElementById("shell_prepare"), open, "flex");
  if (Rml::Element* content = shell_->GetElementById("shell_content"))
    content->SetClass("fit", open || (nav_.mode() == NavMode::Shell &&
                                      nav_.section() == NavSection::Settings));
  if (!open || !prepare_partial_mounted_) return;
  const PrepareSnapshot snap = translation_->Snapshot();
  const PrepareView view = BuildPrepareView(
      snap, translation_->evaluation(), EstimatePrepareBytes(translation_->config()),
      localization_, &graphics_preflight_);
  prepare_view_ = view;
  SetDocumentText(doc, "prep_title", view.title);
  // The last step of first-run setup, when this screen was chained after the copy.
  SetVisible(doc->GetElementById("prep_setup_step"), setup_chain_, "block");
  if (setup_chain_)
    SetDocumentText(doc, "prep_setup_step",
                    localization_.Format("launcher.setup.caption",
                                         {{"n", std::to_string(setup_.StepCount())},
                                          {"total", std::to_string(setup_.StepCount())}}));
  SetDocumentText(doc, "prep_subtitle", view.subtitle);
  SetVisible(doc->GetElementById("prep_subtitle"), !view.subtitle.empty(), "block");
  SetVisible(doc->GetElementById("prep_facts"), view.show_facts, "flex");
  for (int i = 0; i < 3; ++i) {
    SetDocumentText(doc, ("prep_fact_" + std::to_string(i) + "_label").c_str(),
                    view.facts[i].label);
    SetDocumentText(doc, ("prep_fact_" + std::to_string(i) + "_value").c_str(),
                    view.facts[i].value);
  }
  SetVisible(doc->GetElementById("prep_progress"), view.show_progress, "flex");
  if (view.show_progress) {
    SetDocumentText(doc, "prep_status", view.status);
    SetDocumentText(doc, "prep_eta", view.eta);
    const double fraction = std::clamp(view.fraction, 0.0, 1.0);
    if (Rml::Element* fill = doc->GetElementById("prep_fill"))
      fill->SetProperty("width", std::to_string(int(fraction * 1000.0) / 10.0) + "%");
    if (Rml::Element* bar = doc->GetElementById("prep_bar"))
      bar->SetAttribute("value", float(fraction));
  }
  SetVisible(doc->GetElementById("prep_problem"), view.show_problem, "flex");
  SetDocumentText(doc, "prep_problem_label", view.problem_label);
  SetDocumentText(doc, "prep_problem_body", view.problem_body);
  SetDocumentText(doc, "prep_start", view.start_label);
  SetDocumentText(doc, "prep_stop", view.stop_label);
  SetDocumentText(doc, "prep_back", view.back_label);
  SetVisible(doc->GetElementById("prep_start"), view.show_start, "block");
  SetVisible(doc->GetElementById("prep_stop"), view.show_stop, "block");
  SetVisible(doc->GetElementById("prep_back"), !view.show_stop, "block");
  // Focus follows the phase only when it is on this screen's own controls (or
  // nowhere): a stale pointer at a hidden button would strand the pad.
  if (nav_.modal_depth() == 0) {
    const std::string focused = FocusedShellId();
    const bool own = focused == "prep_start" || focused == "prep_stop" ||
                     focused == "prep_back";
    const char* wanted = view.show_stop ? "prep_stop" : view.show_start ? "prep_start"
                                                                        : "prep_back";
    const bool hidden = (focused == "prep_start" && !view.show_start) ||
                        (focused == "prep_stop" && !view.show_stop) ||
                        (focused == "prep_back" && view.show_stop);
    if (focused.empty() || !own || hidden)
      if (Rml::Element* target = doc->GetElementById(wanted)) target->Focus();
  }
}

void LauncherApp::FocusPrepare(const PrepareView& view) {
  if (!shell_) return;
  const char* wanted = view.show_stop ? "prep_stop" : view.show_start ? "prep_start"
                                                                      : "prep_back";
  if (Rml::Element* target = shell_->GetElementById(wanted)) target->Focus();
}

bool LauncherApp::OnPrepareAction(const std::string& id) {
  if (!translation_ || !PrepareScreenOpen()) return false;
  const PrepareSnapshot snap = translation_->Snapshot();
  if (id == "prep_start") {
    if (snap.state == PrepareState::Running || !cpu_refusal_.empty()) return true;
    if (GraphicsBlocked()) return true;  // the screen offers no start; a stray press does nothing
    // The visible affirmative action: the only place a run can begin. A retry
    // after a failure is a fresh review and a fresh click on the same screen.
    if (snap.state == PrepareState::Failed || snap.state == PrepareState::Idle)
      (void)translation_->BeginReview();
    if (!translation_->Confirm()) return true;
    prepare_signature_.clear();
    RenderShell();
    return true;
  }
  if (id == "prep_stop") {
    if (snap.state != PrepareState::Running) return true;
    // B and A both ask; only the modal's explicit Stop cancels the run.
    ApplyNavResult(nav_.OpenModal(NavModal::StopPreparing, FocusedShellId()));
    return true;
  }
  if (id == "prep_back") {
    if (snap.state == PrepareState::Running) return true;
    translation_->Cancel();  // Review -> Idle; nothing was started
    translation_->Acknowledge();
    FinishPrepareScreen();
    return true;
  }
  return false;
}

void LauncherApp::FinishPrepareScreen() {
  // Setup ends here whichever way the player leaves this screen.
  const bool finished_install = setup_chain_;
  setup_chain_ = false;
  (void)setup_.OnGraphicsDone();
  // A confirmation may still be up if the run ended under it.
  if (nav_.modal() == NavModal::StopPreparing)
    ApplyNavResult(nav_.ResolveModal(false));
  if (nav_.top_pushed() == NavPushed::ShaderReview)
    ApplyNavResult(nav_.Back(NowMs(), std::string{}));
  RenderShell();
  // Opened from Help > Troubleshooting, the player returns there, not to Play.
  FocusShellElement(nav_.pushed_depth() > 0 ? FocusedShellId() : "play_primary",
                    NavSection::Play);
  EnsurePlayFocus();
  if (finished_install) ShowToast("launcher.toast.installed");
}

void LauncherApp::PollTranslation() {
  if (!translation_) return;
  const PrepareSnapshot snap = translation_->Snapshot();
  if (snap.state == PrepareState::Idle || snap.state == PrepareState::Review) return;
  if (snap.state == PrepareState::Succeeded || snap.state == PrepareState::Cancelled) {
    // Done: reopen the world exactly as a later launch will, then leave.
    translation_->Join();
    translation_->Acknowledge();
    translation_->Evaluate();
    prepare_signature_.clear();
    if (PrepareScreenOpen()) FinishPrepareScreen();
    else if (shell_) RenderShell();
    return;
  }
  const std::string signature =
      std::to_string(int(snap.state)) + "|" + std::to_string(int(snap.failure)) + "|" +
      snap.phase + "|" + std::to_string(snap.done) + "|" + std::to_string(snap.total) +
      "|" + std::to_string(snap.eta_seconds) + "|" +
      std::to_string(int(snap.fraction * 1000.0));
  if (signature == prepare_signature_) return;
  prepare_signature_ = signature;
  if (snap.state == PrepareState::Failed) translation_->Join();
  if (shell_) RenderShell();
}

std::vector<std::string> LauncherApp::LaunchArgv() {
  if (!replacement_argv_.empty()) return replacement_argv_;
  if (!should_launch_) return {};
  auto argv = BuildLaunchArgv();
  if (profile_switch_authority_.original.shader_preparation.configured())
    argv = shader_preparation_session_.TakeLaunchArgv(argv);
  if (argv.empty()) return {};
  RecordGraphicsUse();
  std::error_code ec;
  std::filesystem::create_directories(paths_.diagnostics_root(), ec);
  return argv;
}

std::vector<std::string> LauncherApp::HeadlessLaunchArgv() {
  const settings_authority::LoadResult loaded = settings_authority_.Reload();
  for (const auto& diagnostic : loaded.diagnostics) {
    std::fprintf(stderr, "thps_p8_gui: settings%s%s: %s\n",
                 diagnostic.stable_id.empty() ? "" : " [",
                 diagnostic.stable_id.empty() ? "" : (diagnostic.stable_id + "]").c_str(),
                 diagnostic.message.c_str());
  }
  if (!loaded.loaded) return {};
  if (profile_switch_authority_.original.shader_preparation.configured()) return {};
  ApplyAuthoritativeSettings();
  InitTranslation();
  if (GraphicsBlocked()) {
    // No window here: the reason goes to stderr (the wrapper's log), in the
    // same words the launcher shows.
    std::fprintf(stderr, "thps_p8_gui: not starting the game. %s %s\n",
                 localization_.Translate("launcher.graphics.title").c_str(),
                 graphics_preflight::ProblemText(graphics_preflight_, localization_).c_str());
    return {};
  }
  std::vector<std::string> argv = BuildLaunchArgv();
  if (!argv.empty()) RecordGraphicsUse();  // thps-p8-run game starts the game with this
  return argv;
}

std::vector<std::string> LauncherApp::BuildLaunchArgv() const {
  const LaunchPaths paths = MakeProfileLaunchPaths(
      paths_, platform::SiblingExe(paths_.program_root(), "thps_p8_launch"));
  const auto rendered = settings_authority_.RenderArgv(
      paths, settings_authority_.snapshot().requested);
  if (!rendered.ok()) return {};
  std::vector<std::string> supervisor_argv = rendered.argv;
  if (CanSwitchProfiles(profile_switch_authority_) &&
      (profile_switch_authority_.developer_locale == "en" ||
       profile_switch_authority_.developer_locale == "qps-ploc")) {
    const auto profile_return = BuildProfileReturnArguments(
        profile_switch_authority_.original, paths_,
        profile_switch_authority_.gui_executable,
        profile_switch_authority_.developer_locale);
    if (!profile_return.ok()) return {};
    supervisor_argv.insert(supervisor_argv.begin() + 1,
                           profile_return.arguments.begin(),
                           profile_return.arguments.end());
  }
  std::vector<std::string> child = child_arguments_;
  // The pipeline cache is per device, not per profile: beside the translated set
  // under the shared root (the Deck wrapper passes the same directory). An
  // explicit --cache_root from the caller wins.
  if (paths_.has_explicit_profile_root()) {
    bool named = false;
    for (const std::string& argument : child)
      named = named || argument == "--cache_root" || argument.starts_with("--cache_root=");
    if (!named)
      child.push_back("--cache_root=" + (paths_.shared_user_data_root() / "cache").string());
  }
  for (std::string& argument : TranslationArguments())
    child.push_back(std::move(argument));
  return settings_recovery_gate_.GuardLaunchArgv(
      ApplyPreparedShaderSelection(
          AppendChildArguments(std::move(supervisor_argv), child),
          profile_switch_authority_.original.prepared_shaders));
}

void LauncherApp::RefreshHomeState() {
  // The check runs on a worker; the Play section says "Checking" until it answers.
  SetState(State::kChecking);
  (void)home_status_->RequestCheck();
  if (shell_) RenderShell();
}

void LauncherApp::ReadLastRun() {
  last_run_note_key_.clear();
  switch (ReadLastLaunchDisposition(paths_)) {
    case LastLaunchDisposition::None:
      return;
    case LastLaunchDisposition::Failed:
      last_run_note_key_ = "launcher.last_run.failed";
      return;
    case LastLaunchDisposition::Signalled:
      last_run_note_key_ = "launcher.last_run.signalled";
      return;
  }
}

void LauncherApp::OpenRuntimeUserDataFolder() const {
  if (paths_.runtime_user_data_root().empty()) {
    std::fprintf(stderr,
                 "thps_p8_gui: runtime user-data folder is unavailable without "
                 "explicit profile authority\n");
    return;
  }
  std::error_code ec;
  const std::filesystem::path& path = paths_.runtime_user_data_root();
  std::filesystem::create_directories(path, ec);
  if (!platform::OpenFolder(path)) {
    std::fprintf(stderr, "thps_p8_gui: could not open %s\n", path.string().c_str());
  }
}

void LauncherApp::OpenDiagnosticsFolder() const {
  std::error_code ec;
  const std::filesystem::path& path = paths_.diagnostics_root();
  std::filesystem::create_directories(path, ec);
  if (!platform::OpenFolder(path)) {
    std::fprintf(stderr, "thps_p8_gui: could not open %s\n", path.string().c_str());
  }
}

void LauncherApp::OpenSettingsFolder() const {
  const auto* incident = settings_recovery_gate_.incident();
  if (!incident) return;
  const std::filesystem::path path =
      incident->settings_path.parent_path();
  if (path.empty() || !platform::OpenFolder(path)) {
    std::fprintf(stderr, "thps_p8_gui: could not open settings folder %s\n",
                 path.string().c_str());
  }
}

// --- v1 Settings section ------------------------------------------------------

void LauncherApp::MountSettingsPartial() {
  if (!shell_ || settings_partial_mounted_) return;
  Rml::Element* mount = shell_->GetElementById("shell_settings");
  if (!mount) return;
  const std::string text = ReadWholeFile(ui_dir_ / "settings.rml");
  const std::size_t open = text.find("<partial>");
  const std::size_t close = text.rfind("</partial>");
  if (open == std::string::npos || close == std::string::npos || close < open) {
    std::fprintf(stderr, "thps_p8_gui: settings.rml is missing or malformed\n");
    return;
  }
  mount->SetInnerRML(text.substr(open + 9, close - (open + 9)));
  settings_partial_mounted_ = true;
}

bool LauncherApp::SettingsKeysActive() const {
  return shell_ && state_ != State::kStarting &&
         nav_.mode() == NavMode::Shell &&
         nav_.section() == NavSection::Settings && nav_.modal_depth() == 0 &&
         nav_.pushed_depth() == 0 && settings_partial_mounted_;
}

const SettingsViewRow* LauncherApp::FocusedSettingsRow() const {
  if (!context_) return nullptr;
  const Rml::Element* element = context_->GetFocusElement();
  while (element) {
    const std::string id = element->GetId();
    if (!id.empty())
      if (const SettingsViewRow* row = settings_view_.FindByElement(id)) return row;
    element = element->GetParentNode();
  }
  return nullptr;
}

void LauncherApp::RenderSettings() {
  if (!shell_) return;
  const bool show = nav_.mode() == NavMode::Shell &&
                    nav_.section() == NavSection::Settings;
  SetVisible(shell_->GetElementById("shell_settings"), show, "flex");
  if (!show) return;
  MountSettingsPartial();
  if (!settings_partial_mounted_) return;

  SettingsView view = BuildSettingsView(settings_rows_, settings_model_, displays_,
                                        localization_,
                                        IsNativeStage(paths_.program_root()));
#ifdef THPS_P8_GUI_TEST_HOOKS
  if (view.ok() && synthetic_rows_ > 0)
    AppendSyntheticSettingsRows(view, synthetic_rows_, localization_);
#endif
  if (!view.ok()) {
    std::fprintf(stderr, "thps_p8_gui: cannot build settings view: %s\n",
                 view.error.c_str());
    return;
  }
  settings_view_ = std::move(view);

  // The structure (which rows, their labels) is remounted only when it changed;
  // values are updated in place so a focused row keeps focus while it is edited.
  std::string signature = IsNativeStage(paths_.program_root()) ? "n|" : "e|";
  for (const SettingsViewGroup& group : settings_view_.groups) {
    signature += group.title + "|";
    for (const SettingsViewRow& row : group.rows)
      signature += row.action_id + "=" + row.label + "|";
  }
  if (signature != settings_mounted_signature_) {
    const std::string focused = FocusedShellId();
    if (Rml::Element* rows = shell_->GetElementById("settings_rows"))
      rows->SetInnerRML(settings_view_.rml);
    settings_mounted_signature_ = signature;
    if (!focused.empty())
      if (Rml::Element* again = shell_->GetElementById(focused)) again->Focus();
  }

  // RmlUi's spatial navigation never enters or leaves a scrolling container on
  // its own (ElementDocument.cpp SearchNavigationTarget), so the list's edges are
  // wired by hand: tab -> first row, first row -> tab, last row <-> footer.
  {
    std::string first, last;
    for (const SettingsViewGroup& group : settings_view_.groups)
      for (const SettingsViewRow& row : group.rows) {
        if (first.empty()) first = row.action_id;
        last = row.action_id;
      }
    const auto wire = [&](const char* id, const char* property,
                          const std::string& target) {
      if (Rml::Element* element = shell_->GetElementById(id)) {
        if (target.empty()) element->RemoveProperty(property);
        else element->SetProperty(property, "#" + target);
      }
    };
    wire("tab_settings", "nav-down", first.empty() ? "settings_reset_all" : first);
    if (!first.empty()) {
      wire(first.c_str(), "nav-up", "tab_settings");
      wire(last.c_str(), "nav-down", "settings_reset_all");
    }
    wire("settings_reset_all", "nav-up", last.empty() ? "tab_settings" : last);
  }

  const bool modal_open = nav_.modal_depth() > 0;
  const std::int64_t now = NowMs();
  for (const SettingsViewGroup& group : settings_view_.groups) {
    for (const SettingsViewRow& row : group.rows) {
      SetDocumentText(shell_, row.value_id.c_str(),
                      "\xE2\x80\xB9 " + row.value + " \xE2\x80\xBA");
      if (Rml::Element* dot = shell_->GetElementById(row.dot_id))
        dot->SetClass("off", !row.changed);
      const bool flash = row.stable_id == saved_flash_id_ && now < saved_flash_until_ms_;
      const bool problem = row.stable_id == problem_id_;
      SetDocumentText(shell_, row.state_id.c_str(),
                      problem ? localization_.Translate("launcher.settings.state.problem")
                      : flash ? localization_.Translate("launcher.settings.state.saved")
                              : std::string());
      if (Rml::Element* button = shell_->GetElementById(row.action_id)) {
        // A modal traps the whole input domain: nothing beneath it is reachable.
        // (A <button> has no `disabled` semantics in RmlUi; tab-index is what
        // takes an element out of the focus order.)
        if (modal_open) button->SetProperty("tab-index", "none");
        else button->RemoveProperty("tab-index");
      }
    }
  }
  SetDocumentText(shell_, "settings_reset_all",
                  localization_.Translate("launcher.settings.reset_all"));
  for (const char* id : {"settings_reset_all"}) {
    if (Rml::Element* button = shell_->GetElementById(id)) {
      if (modal_open) button->SetProperty("tab-index", "none");
      else button->RemoveProperty("tab-index");
    }
  }
  if (settings_selected_.empty() && !settings_more_selected_ &&
      settings_view_.RowCount() > 0)
    settings_selected_ = settings_view_.groups.front().rows.front().stable_id;
  RenderSettingsDetail();
}

void LauncherApp::RenderSettingsDetail() {
  if (!shell_) return;
  if (Rml::Element* pane = shell_->GetElementById("settings_detail"))
    pane->SetClass("hidden", !settings_help_visible_);
  const SettingsViewRow* row =
      settings_more_selected_ ? nullptr : settings_view_.Find(settings_selected_);
  std::string title, help, extra, dependency, default_line, effect_line, changed,
      problem;
  if (row) {
    title = row->label;
    help = row->help;
    extra = row->detail;
    dependency = row->dependency;
    default_line = localization_.Format("launcher.settings.line.default",
                                        {{"value", row->default_words}});
    effect_line = localization_.Format("launcher.settings.line.effect",
                                       {{"when", row->effect}});
    changed = localization_.Translate(row->changed ? "launcher.settings.line.changed"
                                                   : "launcher.settings.line.unchanged");
    if (problem_id_ == row->stable_id)
      problem = localization_.Translate("launcher.settings.problem");
  } else if (settings_more_selected_) {
    title = localization_.Translate("launcher.settings.more.label");
    help = MoreOptionsDetail(settings_view_, localization_);
  } else {
    help = localization_.Translate("launcher.settings.detail.empty");
  }
  const std::pair<const char*, const std::string*> fields[] = {
      {"detail_title", &title},       {"detail_help", &help},
      {"detail_extra", &extra},       {"detail_dependency", &dependency},
      {"detail_default", &default_line}, {"detail_effect", &effect_line},
      {"detail_changed", &changed},   {"detail_problem", &problem}};
  for (const auto& [id, text] : fields) {
    SetDocumentText(shell_, id, *text);
    SetVisible(shell_->GetElementById(id), !text->empty(), "block");
  }
}

void LauncherApp::RenderPicker() {
  if (!shell_) return;
  const SettingsViewRow* row = settings_view_.Find(picker_row_);
  Rml::Element* list = shell_->GetElementById("picker_list");
  if (!row || !list) return;
  std::string signature = row->stable_id + "|" + std::to_string(row->current);
  for (const std::string& label : row->choice_labels) signature += "|" + label;
  if (signature != picker_mounted_signature_) {
    const std::string current = localization_.Translate("launcher.settings.picker.current");
    std::string rml;
    for (std::size_t i = 0; i < row->choice_labels.size(); ++i) {
      rml += "<button id=\"picker_item_" + std::to_string(i) +
             "\" class=\"btn row bg-2 fg-text-1\" data-role=\"list-item\">"
             "<span class=\"row-label t-body\">" +
             Rml::StringUtilities::EncodeRml(row->choice_labels[i]) + "</span>" +
             (i == row->current
                  ? "<span class=\"row-state t-caption fg-accent\">" +
                        Rml::StringUtilities::EncodeRml(current) + "</span>"
                  : std::string()) +
             "</button>";
    }
    list->SetInnerRML(rml);
    picker_mounted_signature_ = signature;
  }
  SetDocumentText(shell_, "picker_title",
                  localization_.Format("launcher.settings.picker.title",
                                       {{"setting", row->label}}));
  SetDocumentText(shell_, "picker_position",
                  localization_.Format(
                      "launcher.settings.picker.position",
                      {{"index", std::to_string(row->current + 1)},
                       {"count", std::to_string(row->choice_labels.size())}}));
}

void LauncherApp::SyncSettingsFocus() {
  if (!SettingsKeysActive()) return;
  bool changed = false;
  const std::int64_t now = NowMs();
  if (!saved_flash_id_.empty() && now >= saved_flash_until_ms_) {
    saved_flash_id_.clear();
    changed = true;
  }
  const std::string focused = FocusedShellId();
  if (const SettingsViewRow* row = FocusedSettingsRow()) {
    if (settings_more_selected_ || settings_selected_ != row->stable_id) {
      settings_more_selected_ = false;
      settings_selected_ = row->stable_id;
      changed = true;
    }
  }
  if (changed) RenderSettings();
}

bool LauncherApp::OnShellKey(int key_identifier) {
  if (OnScrollerKey(key_identifier)) return true;
  if (key_identifier != Rml::Input::KI_LEFT &&
      key_identifier != Rml::Input::KI_RIGHT)
    return false;
  if (!SettingsKeysActive()) return false;
  const SettingsViewRow* row = FocusedSettingsRow();
  if (!row) return false;
  user_input_seen_ = true;
  nav_.NoteOtherInput();
  if (!row->synthetic)
    StepSetting(row->stable_id, key_identifier == Rml::Input::KI_RIGHT ? 1 : -1);
  return true;
}

bool LauncherApp::OnSettingsAction(const std::string& id) {
  if (id.starts_with("picker_item_")) {
    if (nav_.modal() != NavModal::ValuePicker) return true;
    picker_choice_ = static_cast<std::size_t>(std::atoi(id.c_str() + 12));
    picker_chosen_ = true;
    ApplyNavResult(nav_.ResolveModal(true));
    return true;
  }
  if (!SettingsKeysActive()) return false;
  if (id == "settings_reset_all") {
    ApplyNavResult(nav_.OpenModal(NavModal::ResetSettings, FocusedShellId()));
    return true;
  }
  const SettingsViewRow* row = settings_view_.FindByElement(id);
  if (!row) return false;
  if (row->synthetic) return true;
  if (row->toggle) StepSetting(row->stable_id, 1);
  else OpenPicker(*row);
  return true;
}

void LauncherApp::OpenPicker(const SettingsViewRow& row) {
  picker_row_ = row.stable_id;
  picker_chosen_ = false;
  picker_mounted_signature_.clear();
  ApplyNavResult(nav_.OpenModal(NavModal::ValuePicker, FocusedShellId()));
}

bool LauncherApp::HandleSettingsIntent(LauncherIntent intent) {
  if (!SettingsKeysActive()) return false;
  if (intent == LauncherIntent::Help) {
    settings_help_visible_ = !settings_help_visible_;
    RenderSettingsDetail();
    return true;
  }
  if (intent == LauncherIntent::Reset) {
    if (const SettingsViewRow* row = FocusedSettingsRow())
      if (!row->synthetic) ResetSetting(row->stable_id);
    return true;
  }
  return false;
}

void LauncherApp::StepSetting(const std::string& stable_id, int delta) {
  CommitSettingsEdit(settings_model_.Step(stable_id, delta, displays_), stable_id);
}

void LauncherApp::ResetSetting(const std::string& stable_id) {
  if (!settings_model_.IsChanged(stable_id)) return;
  CommitSettingsEdit(settings_model_.Reset(stable_id), stable_id);
}

void LauncherApp::ResetAllSettings() {
  CommitSettingsEdit(settings_model_.ResetAll(), std::string());
}

void LauncherApp::CommitSettingsEdit(const ModelEditResult& edit,
                                     const std::string& stable_id) {
  user_input_seen_ = true;
  problem_id_.clear();
  if (!edit.ok()) {
    problem_id_ = stable_id;
  } else if (edit.values() != settings_model_.requested()) {
    if (PersistSettings(edit.values())) {
      saved_flash_id_ = stable_id;
      saved_flash_until_ms_ = NowMs() + 1200;
    } else {
      problem_id_ = stable_id;
    }
  }
  RenderSettings();
  UpdateShellPrompts();
}


// --- v1 Profiles / Help / Support / Recovery / toast ---------------------------

namespace {

// RmlUi's spatial navigation never enters or leaves a scrolling container on its
// own, so list edges are wired by hand (same reason as the Settings list).
void WireNav(Rml::ElementDocument* doc, const char* id, const char* property,
             const std::string& target) {
  if (!doc) return;
  if (Rml::Element* element = doc->GetElementById(id)) {
    if (target.empty()) element->RemoveProperty(property);
    else element->SetProperty(property, "#" + target);
  }
}

void SetTabbable(Rml::Element* element, bool tabbable) {
  if (!element) return;
  if (tabbable) element->RemoveProperty("tab-index");
  else element->SetProperty("tab-index", "none");
}

}  // namespace

bool LauncherApp::MountPartialFile(const char* file, const char* mount_id) {
  Rml::Element* mount = shell_ ? shell_->GetElementById(mount_id) : nullptr;
  if (!mount) return false;
  const std::string text = ReadWholeFile(ui_dir_ / file);
  const std::size_t open = text.find("<partial>");
  const std::size_t close = text.rfind("</partial>");
  if (open == std::string::npos || close == std::string::npos || close < open) {
    std::fprintf(stderr, "thps_p8_gui: %s is missing or malformed\n", file);
    return false;
  }
  mount->SetInnerRML(text.substr(open + 9, close - (open + 9)));
  return true;
}

void LauncherApp::MountM6Partials() {
  static const struct {
    const char* file;
    const char* mount;
  } kParts[] = {{"profiles.rml", "shell_profiles"},
                {"help.rml", "shell_help"},
                {"support.rml", "shell_support"},
                {"recovery.rml", "shell_recovery"}};
  for (std::size_t i = 0; i < 4; ++i)
    if (!m6_mounted_[i]) m6_mounted_[i] = MountPartialFile(kParts[i].file, kParts[i].mount);
}

bool LauncherApp::CanOpenFolderNow() const {
  if (test_can_open_folder_) return true;
  return CanOpenFolder(ProcessEnvironment());
}

void LauncherApp::ShowToast(const std::string& catalog_key) {
  toast_.Show(catalog_key, NowMs(), toast_ms_);
  RenderToast();
}

void LauncherApp::RenderToast() {
  if (!shell_) return;
  const std::string key = toast_.KeyAt(NowMs());
  SetVisible(shell_->GetElementById("shell_toast"), !key.empty(), "block");
  if (key != toast_shown_) {
    toast_shown_ = key;
    if (!key.empty()) SetDocumentText(shell_, "toast_text", localization_.Translate(key));
  }
}

void LauncherApp::ApplyContentFit() {
  if (!shell_) return;
  bool fit = false;
  if (nav_.mode() == NavMode::Shell) {
    const auto top = nav_.top_pushed();
    if (top) {
      fit = *top == NavPushed::SupportReport || *top == NavPushed::Licences ||
            *top == NavPushed::HelpTopic || *top == NavPushed::Files ||
            *top == NavPushed::Troubleshooting;
    } else {
      fit = nav_.section() == NavSection::Settings ||
            nav_.section() == NavSection::Profiles ||
            nav_.section() == NavSection::Help;
    }
  }
  // RenderPrepare/RenderSetup decide "fit" for their own screens; this only adds
  // the other ones, so it never clears what they set.
  if (fit)
    if (Rml::Element* content = shell_->GetElementById("shell_content"))
      content->SetClass("fit", true);
}

// ----------------------------------------------------------------- Profiles --

bool LauncherApp::ProfilesTabAvailable() const {
  if (test_profiles_tab_) return true;
  return paths_.has_explicit_profile_root() &&
         CanSwitchProfiles(profile_switch_authority_);
}

void LauncherApp::LoadProfileCatalog() {
  profile_entries_.clear();
  profile_catalog_available_ = false;
  if (!paths_.has_explicit_profile_root() ||
      !CanSwitchProfiles(profile_switch_authority_)) {
    profile_note_key_ = "launcher.profiles.unavailable";
    return;
  }
  const auto catalog = EnumerateProfiles(paths_.profile_root().parent_path(),
                                         paths_.profile_name());
  if (!catalog.ok()) {
    profile_note_key_ = "launcher.profiles.load_failed";
    return;
  }
  profile_entries_ = catalog.entries;
  profile_catalog_available_ = true;
  profile_note_key_ = "launcher.profiles.note";
}

void LauncherApp::ProfileFailure(const char* note_key) {
  profile_switch_intent_.Cancel();
  LoadProfileCatalog();
  profile_problem_key_ = note_key;
  RenderShell();
}

void LauncherApp::RenderProfilesSection() {
  if (!shell_) return;
  const bool show = nav_.mode() == NavMode::Shell &&
                    nav_.section() == NavSection::Profiles &&
                    nav_.pushed_depth() == 0;
  SetVisible(shell_->GetElementById("shell_profiles"), show, "flex");
  if (!show || !m6_mounted_[0]) return;
  const bool modal_open = nav_.modal_depth() > 0;
  const std::string active_word = localization_.Translate("launcher.profiles.active");
  SetDocumentText(shell_, "profiles_title",
                  localization_.Translate("launcher.profiles.v1.title"));
  SetDocumentText(shell_, "profile_new",
                  localization_.Translate("launcher.profiles.v1.new"));
  Rml::Element* new_button = shell_->GetElementById("profile_new");
  SetVisible(new_button, profile_catalog_available_, "block");
  SetTabbable(new_button, !modal_open);

  std::string signature = active_word;
  for (const auto& entry : profile_entries_)
    signature += "|" + entry.name + (entry.active ? "*" : "");
  if (signature != profiles_signature_) {
    profiles_signature_ = signature;
    std::string rml;
    for (std::size_t i = 0; i < profile_entries_.size(); ++i) {
      const auto& entry = profile_entries_[i];
      rml += "<button id=\"profile_row_" + std::to_string(i) +
             "\" class=\"btn row bg-2 fg-text-1\" data-role=\"list-item\">"
             "<span class=\"dot bg-accent" + std::string(entry.active ? "" : " off") +
             "\"></span><span class=\"row-label t-body\">" +
             Rml::StringUtilities::EncodeRml(entry.name) + "</span>" +
             (entry.active ? "<span class=\"row-state t-caption fg-accent\">" +
                                 Rml::StringUtilities::EncodeRml(active_word) + "</span>"
                           : std::string()) +
             "</button>";
    }
    if (Rml::Element* rows = shell_->GetElementById("profile_rows")) {
      const std::string focused = FocusedShellId();
      rows->SetInnerRML(rml);
      if (focused.starts_with("profile_row_"))
        if (Rml::Element* again = shell_->GetElementById(focused)) again->Focus();
    }
  }
  const std::size_t count = profile_entries_.size();
  for (std::size_t i = 0; i < count; ++i)
    SetTabbable(shell_->GetElementById("profile_row_" + std::to_string(i)), !modal_open);
  if (profiles_selected_ < 0 || static_cast<std::size_t>(profiles_selected_) > count)
    profiles_selected_ = 0;

  std::string title, status, body, note;
  if (!profile_catalog_available_) {
    body = localization_.Translate(profile_note_key_.empty()
                                       ? "launcher.profiles.unavailable"
                                       : profile_note_key_);
  } else if (static_cast<std::size_t>(profiles_selected_) < count) {
    const auto& entry = profile_entries_[profiles_selected_];
    title = entry.name;
    if (entry.active) status = active_word;
    body = localization_.Translate("launcher.profiles.v1.body");
    note = entry.active
               ? localization_.Translate("launcher.profiles.note")
               : localization_.Translate("launcher.profiles.v1.switch_hint") + " " +
                     localization_.Translate("launcher.profiles.note");
  } else {
    title = localization_.Translate("launcher.profiles.v1.new_title");
    body = localization_.Translate("launcher.profiles.v1.new_body");
    note = localization_.Translate("launcher.profiles.note");
  }
  const std::string problem = profile_problem_key_.empty()
                                  ? std::string()
                                  : localization_.Translate(profile_problem_key_);
  const std::pair<const char*, const std::string*> fields[] = {
      {"pdetail_title", &title}, {"pdetail_status", &status}, {"pdetail_body", &body},
      {"pdetail_note", &note}, {"pdetail_problem", &problem}};
  for (const auto& [id, text] : fields) {
    SetDocumentText(shell_, id, *text);
    SetVisible(shell_->GetElementById(id), !text->empty(), "block");
  }

  const std::string first = count ? "profile_row_0"
                                  : (profile_catalog_available_ ? "profile_new" : "");
  const std::string last = count ? "profile_row_" + std::to_string(count - 1) : "";
  WireNav(shell_, "tab_profiles", "nav-down", first);
  if (count) {
    WireNav(shell_, "profile_row_0", "nav-up", "tab_profiles");
    WireNav(shell_, last.c_str(), "nav-down",
            profile_catalog_available_ ? "profile_new" : "");
  }
  WireNav(shell_, "profile_new", "nav-up", count ? last : "tab_profiles");
}

void LauncherApp::SyncProfilesFocus() {
  if (!shell_ || nav_.mode() != NavMode::Shell ||
      nav_.section() != NavSection::Profiles || nav_.pushed_depth() > 0 ||
      nav_.modal_depth() > 0)
    return;
  const std::string focused = FocusedShellId();
  int index = -1;
  if (focused.starts_with("profile_row_"))
    index = std::atoi(focused.c_str() + 12);
  else if (focused == "profile_new")
    index = static_cast<int>(profile_entries_.size());
  if (index < 0 || index == profiles_selected_) return;
  profiles_selected_ = index;
  RenderProfilesSection();
}

void LauncherApp::OpenProfileModal(bool creating, std::string name) {
  if (!shell_ || nav_.modal_depth() > 0 || !profile_catalog_available_) return;
  const bool began = creating
      ? profile_switch_intent_.BeginCreate()
      : profile_switch_intent_.BeginSelect(std::move(name), paths_.profile_name());
  if (!began) return;
  profile_problem_key_.clear();
  ApplyNavResult(nav_.OpenModal(NavModal::SwitchProfile, FocusedShellId()));
}

bool LauncherApp::OnProfilesAction(const std::string& id) {
  if (nav_.mode() != NavMode::Shell || nav_.section() != NavSection::Profiles ||
      nav_.pushed_depth() > 0 || nav_.modal_depth() > 0)
    return false;
  if (id == "profile_new") {
    OpenProfileModal(true, {});
    return true;
  }
  if (id.starts_with("profile_row_")) {
    const std::size_t index = std::strtoul(id.c_str() + 12, nullptr, 10);
    if (index < profile_entries_.size() && !profile_entries_[index].active)
      OpenProfileModal(false, profile_entries_[index].name);
    return true;
  }
  return false;
}

// --------------------------------------------------------------------- Help --

void LauncherApp::PushHelpTopic() {
  ApplyNavResult(nav_.Push(NavPushed::HelpTopic, FocusedShellId()));
}

bool LauncherApp::HandleHelpIntent() {
  if (!shell_ || nav_.mode() != NavMode::Shell || nav_.modal_depth() > 0 ||
      nav_.pushed_depth() > 0 || nav_.section() == NavSection::Settings)
    return false;
  help_origin_ = nav_.section();
  PushHelpTopic();
  return true;
}

bool LauncherApp::OnHelpAction(const std::string& id) {
  if (nav_.mode() != NavMode::Shell || nav_.modal_depth() > 0 ||
      nav_.pushed_depth() > 0 || nav_.section() != NavSection::Help)
    return false;
  if (id == "help_support") {
    OpenSupportReportV1();
  } else if (id == "help_about") {
    ApplyNavResult(nav_.Push(NavPushed::Licences, FocusedShellId()));
  } else if (id == "help_files") {
    OpenFilesScreen();
  } else if (id == "help_trouble") {
    OpenTroubleshooting();
  } else if (id == "help_controls") {
    help_origin_ = NavSection::Help;
    PushHelpTopic();
  } else {
    return false;
  }
  return true;
}

void LauncherApp::RenderTopic() {
  const char* context = help_origin_ == NavSection::Play ? "launcher.topic.context.play"
                        : help_origin_ == NavSection::Profiles
                            ? "launcher.topic.context.profiles"
                            : "launcher.topic.context.help";
  SetDocumentText(shell_, "topic_title", localization_.Translate("launcher.topic.title"));
  SetDocumentText(shell_, "topic_context", localization_.Translate(context));
  SetDocumentText(shell_, "topic_note", localization_.Translate("launcher.topic.note"));
  SetDocumentText(shell_, "topic_docs", localization_.Translate("launcher.topic.docs"));
  std::string rml;
  for (const char* row : {"move", "choose", "back", "reset", "help", "sections", "scroll"}) {
    const std::string stem = std::string("launcher.topic.row.") + row;
    rml += "<div class=\"topic-row\"><span class=\"keys t-label fg-accent\">" +
           Rml::StringUtilities::EncodeRml(localization_.Translate(stem + ".keys")) +
           "</span><span class=\"what t-body fg-text-1\">" +
           Rml::StringUtilities::EncodeRml(localization_.Translate(stem + ".what")) +
           "</span></div>";
  }
  if (rml != topic_signature_) {
    topic_signature_ = rml;
    if (Rml::Element* rows = shell_->GetElementById("topic_rows")) rows->SetInnerRML(rml);
  }
}

void LauncherApp::RenderHelp() {
  if (!shell_) return;
  const bool in_shell = nav_.mode() == NavMode::Shell;
  const auto top = nav_.top_pushed();
  const bool list = in_shell && !top && nav_.section() == NavSection::Help;
  const bool about = in_shell && top == NavPushed::Licences;
  const bool topic = in_shell && top == NavPushed::HelpTopic;
  const bool files = in_shell && top == NavPushed::Files;
  const bool trouble = in_shell && top == NavPushed::Troubleshooting;
  SetVisible(shell_->GetElementById("shell_help"), list || about || topic || files || trouble,
             "flex");
  if (!(list || about || topic || files || trouble) || !m6_mounted_[1]) return;
  SetVisible(shell_->GetElementById("help_list"), list, "flex");
  SetVisible(shell_->GetElementById("about_screen"), about, "flex");
  SetVisible(shell_->GetElementById("topic_screen"), topic, "flex");
  SetVisible(shell_->GetElementById("files_screen"), files, "flex");
  SetVisible(shell_->GetElementById("trouble_screen"), trouble, "flex");
  if (files) RenderFiles();
  if (trouble) RenderTrouble();
  if (list) {
    const bool modal_open = nav_.modal_depth() > 0;
    static const char* const kRows[] = {"support", "about", "files", "trouble", "controls"};
    for (const char* row : kRows) {
      const std::string id = std::string("help_") + row;
      const std::string stem = std::string("launcher.help.") + row;
      SetDocumentText(shell_, (id + "_label").c_str(), localization_.Translate(stem + ".label"));
      SetDocumentText(shell_, (id + "_sub").c_str(), localization_.Translate(stem + ".sub"));
      SetTabbable(shell_->GetElementById(id), !modal_open);
    }
    WireNav(shell_, "tab_help", "nav-down", "help_support");
    for (std::size_t i = 0; i < std::size(kRows); ++i) {
      const std::string id = std::string("help_") + kRows[i];
      WireNav(shell_, id.c_str(), "nav-up",
              i == 0 ? std::string("tab_help") : std::string("help_") + kRows[i - 1]);
      WireNav(shell_, id.c_str(), "nav-down",
              i + 1 < std::size(kRows) ? std::string("help_") + kRows[i + 1] : std::string{});
    }
  }
  if (about) {
    SetDocumentText(shell_, "about_title", localization_.Translate("launcher.about.product_name"));
    SetDocumentText(shell_, "about_tagline", localization_.Translate("launcher.about.tagline"));
    SetDocumentText(
        shell_, "about_build",
        LocalizeProgramVersion(localization_, paths_.program_version().status(),
                               paths_.program_version().version_id(),
                               paths_.program_version().product_version().value_or(
                                   std::string{})));
    SetDocumentText(shell_, "about_summary_v1", localization_.Translate("launcher.about.summary"));
    SetDocumentText(shell_, "about_disclaimer_v1", localization_.Translate("launcher.about.disclaimer"));
    SetDocumentText(shell_, "about_credits_v1", localization_.Translate("launcher.about.credits"));
  }
  if (topic) RenderTopic();
}

// ------------------------------------------------ Where are my files? / Troubleshooting --

bool LauncherApp::OpenFolderPath(const std::filesystem::path& path) {
#ifdef THPS_P8_GUI_TEST_HOOKS
  // Scripted runs never start a file manager: the folder the press chose is
  // recorded and traced instead.
  if (test_can_open_folder_) {
    files_last_opened_ = path.string();
    return true;
  }
#endif
  return platform::OpenFolder(path);
}

void LauncherApp::OpenFilesScreen() {
  if (!shell_ || nav_.mode() != NavMode::Shell || nav_.modal_depth() > 0) return;
  InitTranslation();
  if (translation_) translation_->Evaluate();  // the row's gate reads it
  std::filesystem::path set;
  if (translation_required_ && translation_) {
    const TranslationEvaluation& evaluation = translation_->evaluation();
    // The expected set's own folder; before anything is prepared, the store.
    set = evaluation.set_dir.empty() ? translation_->config().store : evaluation.set_dir;
  }
  files_rows_ = BuildFileLocations(paths_, set, GameLogDir(paths_, ProcessEnvironment()),
                                   CanOpenFolderNow(), RealFileProbe());
  files_signature_.clear();
  // Old graphics files: only where this build prepares graphics at all. A fresh
  // look every time the screen opens; the last removal's line is not repeated.
  cleanup_shown_ = translation_required_ && translation_ != nullptr;
  // Offered only while this version still needs Prepare graphics: that is when the
  // space is about to be needed. Ready graphics: the row offers nothing.
  cleanup_gate_open_ = cleanup_shown_ && PrepareNeeded(translation_->evaluation().status);
  cleanup_result_.reset();
  cleanup_scan_ = {};
  if (cleanup_gate_open_) StartCleanupScan();
  files_first_id_ = "files_body";
  for (const FileLocation& row : files_rows_) {
    if (row.can_open) {
      files_first_id_ = "files_open_" + row.id;
      break;
    }
  }
  ApplyNavResult(nav_.Push(NavPushed::Files, FocusedShellId()));
}

void LauncherApp::RenderFiles() {
  if (!shell_ || !m6_mounted_[1]) return;
  SetDocumentText(shell_, "files_title", localization_.Translate("launcher.files.title"));
  SetDocumentText(shell_, "files_intro", localization_.Translate("launcher.files.intro"));
  SetDocumentText(shell_, "files_safe_title", localization_.Translate("launcher.files.safe.title"));
  SetDocumentText(shell_, "files_safe_body", localization_.Translate("launcher.files.safe.body"));
  const bool any_open = std::any_of(files_rows_.begin(), files_rows_.end(),
                                    [](const FileLocation& r) { return r.can_open; });
  // The line explaining why there is no button exists only when none can work.
  SetDocumentText(shell_, "files_nofolders",
                  any_open ? std::string{} : localization_.Translate("launcher.files.nofolders"));
  SetVisible(shell_->GetElementById("files_nofolders"), !any_open, "block");

  const bool clean_usable = CleanupUsable();
  // The focus stops, top to bottom: the text box (only when no folder can be opened,
  // so a pad can still scroll it), the Open folder buttons, and Remove when usable.
  std::vector<std::string> stops;
  if (!any_open) stops.push_back("files_body");
  std::size_t clean_position = 0;  // where Remove sits among the stops
  std::string rml;
  const auto cleanup_row = [&] {
    using graphics_cleanup::RemoveStatus;
    const auto caption = [](const std::string& text, const char* tone = "fg-text-2") {
      return "<span class=\"t-caption " + std::string(tone) + "\">" +
             Rml::StringUtilities::EncodeRml(text) + "</span>";
    };
    std::string lines;
    if (!cleanup_gate_open_) {
      lines += caption(localization_.Translate("launcher.files.old_graphics.ready"));
    } else if (cleanup_.removing()) {
      lines += caption(localization_.Translate("launcher.files.old_graphics.removing"));
    } else if (cleanup_checking_) {
      lines += caption(localization_.Translate("launcher.files.old_graphics.checking"));
    } else {
      if (cleanup_result_) {
        const char* key = "launcher.files.old_graphics.result.failed";
        switch (cleanup_result_->status) {
          case RemoveStatus::Removed: key = "launcher.files.old_graphics.result.removed"; break;
          case RemoveStatus::Partial: key = "launcher.files.old_graphics.result.partial"; break;
          case RemoveStatus::Nothing: key = "launcher.files.old_graphics.result.nothing"; break;
          case RemoveStatus::GameRunning: key = "launcher.files.old_graphics.result.running"; break;
          case RemoveStatus::CheckFailed: key = "launcher.files.old_graphics.result.nocheck"; break;
          case RemoveStatus::Busy: key = "launcher.files.old_graphics.result.busy"; break;
          case RemoveStatus::Failed: break;
          case RemoveStatus::NotNeeded: break;  // the gate closed; the row says why
        }
        lines += caption(localization_.Format(key, {{"size", PrepareBytesText(cleanup_result_->freed)}}),
                         "fg-accent");
      }
      if (cleanup_scan_.stale.empty()) {
        lines += caption(localization_.Translate("launcher.files.old_graphics.none"));
      } else {
        lines += caption(localization_.Format(
            "launcher.files.old_graphics.found",
            {{"size", PrepareBytesText(cleanup_scan_.bytes)},
             {"days", std::to_string(graphics_cleanup::kStaleAfterDays)}}));
        lines += caption(localization_.Translate("launcher.files.old_graphics.note"));
      }
    }
    rml += "<div class=\"file-row bg-1 bd-line\"><div class=\"file-text\">"
           "<span class=\"t-label fg-accent\">" +
           Rml::StringUtilities::EncodeRml(
               localization_.Translate("launcher.files.row.old_graphics.label")) +
           "</span>" + lines + "</div>";
    // Always laid out (the row keeps its shape); dimmed and out of the focus order
    // when there is nothing to remove or a scan or removal is running.
    rml += std::string("<button id=\"files_clean\" class=\"btn file-open t-label bg-2 fg-text-1") +
           (clean_usable ? "" : " off") + "\" data-role=\"button\">" +
           Rml::StringUtilities::EncodeRml(localization_.Translate("launcher.files.old_graphics.remove")) +
           "</button></div>";
    clean_position = stops.size();
    if (clean_usable) stops.push_back("files_clean");
  };
  bool cleanup_placed = false;
  for (const FileLocation& row : files_rows_) {
    const std::string stem = "launcher.files.row." + row.id;
    std::string note;
    if (row.id == "data") {
      note = localization_.Translate(row.inside_install ? "launcher.files.row.data_inside.note"
                                                        : "launcher.files.row.data.note");
    } else if (row.id == "saves") {
      note = localization_.Format(stem + ".note", {{"profile", paths_.profile_name()}});
    } else if (row.id == "graphics") {
      note = row.has_bytes
                 ? localization_.Format(stem + ".size", {{"size", PrepareBytesText(row.bytes)}})
                 : localization_.Translate(stem + (row.exists ? ".note" : ".none"));
    } else if (row.id == "install") {
      note = localization_.Translate(row.inside_install ? "launcher.files.row.install_inside.note"
                                                        : "launcher.files.row.install.note");
    } else {
      note = localization_.Translate(stem + ".note");
    }
    if (!row.exists && row.id != "graphics")
      note += " " + localization_.Translate("launcher.files.missing");
    rml += "<div class=\"file-row bg-1 bd-line\"><div class=\"file-text\">"
           "<span class=\"t-label fg-accent\">" +
           Rml::StringUtilities::EncodeRml(localization_.Translate(stem + ".label")) +
           "</span><span class=\"file-path t-mono fg-text-1\">" +
           Rml::StringUtilities::EncodeRml(row.path.string()) +
           "</span><span class=\"t-caption fg-text-2\">" + Rml::StringUtilities::EncodeRml(note) +
           "</span></div>";
    if (row.can_open) {
      rml += "<button id=\"files_open_" + row.id +
             "\" class=\"btn file-open t-label bg-2 fg-text-1\" data-role=\"list-item\">" +
             Rml::StringUtilities::EncodeRml(localization_.Translate("launcher.files.open")) +
             "</button>";
      stops.push_back("files_open_" + row.id);
    }
    rml += "</div>";
    // The old graphics files sit right under this version's own prepared graphics.
    if (row.id == "graphics" && cleanup_shown_) {
      cleanup_row();
      cleanup_placed = true;
    }
  }
  if (cleanup_shown_ && !cleanup_placed) cleanup_row();
  // The rows are rebuilt when their text changes (a scan or a removal answering), which
  // drops the focus with the old elements: it goes back to the same id afterwards.
  const std::string focused = FocusedShellId();
  bool rebuilt = false;
  if (rml != files_signature_) {
    files_signature_ = rml;
    if (Rml::Element* rows = shell_->GetElementById("files_rows")) rows->SetInnerRML(rml);
    rebuilt = true;
  }
  // With buttons, they are the focus stops (the right stick scrolls the box);
  // without any, the box itself is, so a pad can still scroll the text.
  SetTabbable(shell_->GetElementById("files_body"), !any_open);
  SetUsable(shell_->GetElementById("files_clean"), clean_usable);
  for (std::size_t i = 0; i < stops.size(); ++i) {
    WireNav(shell_, stops[i].c_str(), "nav-up", i ? stops[i - 1] : std::string{});
    WireNav(shell_, stops[i].c_str(), "nav-down", i + 1 < stops.size() ? stops[i + 1] : std::string{});
  }
  // Remove just became unusable under the focus (a press, or a scan that found
  // nothing): the stop above it takes the focus, so the pad is never stranded.
  files_clean_above_ = clean_position > 0 ? stops[clean_position - 1]
                       : stops.empty()    ? std::string("files_body")
                                          : stops.front();
  std::string target;
  if (focused == "files_clean" && !clean_usable)
    target = files_clean_above_;
  else if (rebuilt && std::find(stops.begin(), stops.end(), focused) != stops.end())
    target = focused;
  if (!target.empty())
    if (Rml::Element* element = shell_->GetElementById(target)) element->Focus();
}

bool LauncherApp::OnFilesAction(const std::string& id) {
  if (nav_.mode() != NavMode::Shell || nav_.top_pushed() != NavPushed::Files ||
      nav_.modal_depth() > 0)
    return false;
  if (id == "files_clean") {
    // Asks first (Cancel focused): the dialog says what goes and what it costs.
    if (CleanupUsable()) ApplyNavResult(nav_.OpenModal(NavModal::RemoveOldGraphics, id));
    return true;
  }
  if (!id.starts_with("files_open_")) return false;
  const std::string wanted = id.substr(std::strlen("files_open_"));
  for (const FileLocation& row : files_rows_) {
    // Re-asked at the press, not only when the screen was built.
    if (row.id == wanted && row.can_open && CanOpenFolderNow()) {
      if (!OpenFolderPath(row.open_target))
        std::fprintf(stderr, "thps_p8_gui: could not open %s\n", row.open_target.string().c_str());
      break;
    }
  }
  return true;
}

graphics_cleanup::ScanInput LauncherApp::CleanupInput() const {
  graphics_cleanup::ScanInput input;
  input.data_root = paths_.shared_user_data_root();
  if (translation_) {
    const TranslationEvaluation& e = translation_->evaluation();
    input.own_set_key = e.key;
    input.own_cook_key = e.cook.key;
    // Asked again under the store lock: another launcher may have prepared since.
    input.prepare_needed = [config = translation_->config()] {
      return PrepareNeeded(EvaluateTranslation(config).status);
    };
  }
  input.now = static_cast<std::int64_t>(std::time(nullptr));
#ifdef THPS_P8_GUI_TEST_HOOKS
  // Scripted runs move the clock instead of the files (seconds, may be negative).
  if (const char* shift = SDL_getenv("THPS_P8_GUI_TEST_CLOCK_SHIFT"))
    input.now += std::strtoll(shift, nullptr, 10);
#endif
  return input;
}

void LauncherApp::StartCleanupRemove() {
  if (!CleanupUsable()) return;
  const std::filesystem::path launcher =
      platform::SiblingExe(paths_.program_root(), "thps_p8_launch");
  // The single source of truth for a running game, as for Play and the shm sweep.
  auto game_check = [launcher] {
    const ProbeOutcome probe =
        RunProbeWithTimeout({launcher.string(), "--check", "--json"}, 5000, 64 * 1024);
    if (!probe.ran || probe.timed_out || probe.overflowed || probe.out.empty())
      return graphics_cleanup::GameCheck::Unknown;
    const CheckResult check = ParseCheckJson(probe.out);
    if (!check.ran) return graphics_cleanup::GameCheck::Unknown;
    return check.live_instances > 0 ? graphics_cleanup::GameCheck::Running
                                     : graphics_cleanup::GameCheck::Clear;
  };
  if (cleanup_.RequestRemove(CleanupInput(), std::move(game_check))) {
    cleanup_result_.reset();
    std::fprintf(stderr, "thps_p8_gui: removing %zu old graphics entries (%llu bytes)\n",
                 cleanup_scan_.stale.size(), (unsigned long long)cleanup_scan_.bytes);
  }
}

void LauncherApp::StartCleanupScan() {
  if (cleanup_.RequestScan(CleanupInput())) cleanup_checking_ = true;
}

void LauncherApp::PollCleanup() {
  // Focus scrolls only the button into view; on arriving at Remove the whole row
  // is brought in, so its lines (what goes, what it costs) are read with it.
  const bool on_clean = shell_ && nav_.top_pushed() == NavPushed::Files &&
                        FocusedShellId() == "files_clean";
  if (on_clean && !cleanup_focus_seen_)
    if (Rml::Element* button = shell_->GetElementById("files_clean"))
      if (Rml::Element* row = button->GetParentNode())
        row->ScrollIntoView(Rml::ScrollIntoViewOptions(Rml::ScrollAlignment::Nearest));
  cleanup_focus_seen_ = on_clean;
  auto update = cleanup_.Take();
  if (!update) return;
  cleanup_checking_ = false;
  cleanup_scan_ = std::move(update->scan);
  if (update->removal) {
    cleanup_result_ = update->removed;
    if (update->removed.status == graphics_cleanup::RemoveStatus::NotNeeded) {
      cleanup_gate_open_ = false;
      cleanup_result_.reset();
      cleanup_scan_ = {};
    }
    std::fprintf(stderr,
                 "thps_p8_gui: old graphics files: %zu removed, %zu not, %llu bytes freed\n",
                 update->removed.removed, update->removed.failed,
                 (unsigned long long)update->removed.freed);
    // The expected set may have gone with an old selector (never this version's own);
    // re-read what is on disk before Play trusts it.
    if (translation_) translation_->Evaluate();
  }
  if (shell_ && nav_.top_pushed() == NavPushed::Files) RenderShell();
}

bool LauncherApp::CleanupUsable() const {
  return cleanup_shown_ && cleanup_gate_open_ && !cleanup_checking_ && !cleanup_.busy() &&
         !cleanup_scan_.stale.empty();
}

void LauncherApp::RecordGraphicsUse() const {
  if (!translation_required_ || !translation_) return;
  const TranslationEvaluation& e = translation_->evaluation();
  if (e.set_ready) graphics_cleanup::TouchLastUsed(e.set_dir);
  if (e.cook.state == pipeline_cook::CookState::Ready) graphics_cleanup::TouchLastUsed(e.cook.dir);
}

void LauncherApp::OpenTroubleshooting() {
  if (!shell_ || nav_.mode() != NavMode::Shell || nav_.modal_depth() > 0) return;
  InitTranslation();
  if (translation_) translation_->Evaluate();
  trouble_signature_.clear();
  trouble_rows_ = BuildTroubleRows(
      {translation_required_ && translation_,
       translation_ ? translation_->evaluation().status : TranslationStatus::Ready});
  ApplyNavResult(nav_.Push(NavPushed::Troubleshooting, FocusedShellId()));
}

void LauncherApp::RenderTrouble() {
  if (!shell_ || !m6_mounted_[1]) return;
  SetDocumentText(shell_, "trouble_title", localization_.Translate("launcher.trouble.title"));
  SetDocumentText(shell_, "trouble_intro", localization_.Translate("launcher.trouble.intro"));
  const std::string focused = FocusedShellId();
  std::string rml;
  for (const TroubleRow& row : trouble_rows_) {
    const std::string stem = "launcher.trouble." + row.stem;
    rml += "<button id=\"" + row.id +
           "\" class=\"btn row stack bg-2 fg-text-1\" data-role=\"list-item\">"
           "<span class=\"t-body\">" +
           Rml::StringUtilities::EncodeRml(localization_.Translate(stem + ".label")) +
           "</span><span class=\"t-caption fg-text-2\">" +
           Rml::StringUtilities::EncodeRml(localization_.Translate(stem + ".sub")) + "</span>";
    if (row.applies_now)
      rml += "<span class=\"t-caption fg-accent\">" +
             Rml::StringUtilities::EncodeRml(localization_.Translate("launcher.trouble.now")) +
             "</span>";
    rml += "</button>";
  }
  if (rml != trouble_signature_) {
    trouble_signature_ = rml;
    if (Rml::Element* list = shell_->GetElementById("trouble_list")) list->SetInnerRML(rml);
    if (!focused.empty() && focused.starts_with("ts_"))
      if (Rml::Element* again = shell_->GetElementById(focused)) again->Focus();
  }
  for (std::size_t i = 0; i < trouble_rows_.size(); ++i) {
    WireNav(shell_, trouble_rows_[i].id.c_str(), "nav-up",
            i == 0 ? std::string{} : trouble_rows_[i - 1].id);
    WireNav(shell_, trouble_rows_[i].id.c_str(), "nav-down",
            i + 1 < trouble_rows_.size() ? trouble_rows_[i + 1].id : std::string{});
  }
}

void LauncherApp::GoToFramePacing() {
  // Back to the Settings section itself (the Help stack is cleared), landing on
  // the row so the player sees both its value and its explanation.
  nav_.EnterShell(NavSection::Settings);
  EnumerateDisplays();
  (void)RecomposeSettingsRows();
  RenderShell();  // builds the rows this look-up needs
  // Copied: RenderSettings below replaces the view the row points into.
  const SettingsViewRow* row = settings_view_.Find("graphics.frame_pacing");
  const std::string action_id = row ? row->action_id : std::string{};
  settings_more_selected_ = false;
  if (row) {
    settings_selected_ = row->stable_id;
    RenderSettings();
  }
  FocusShellElement(action_id, NavSection::Settings);
  SyncSettingsFocus();
}

bool LauncherApp::OnTroubleAction(const std::string& id) {
  if (!id.starts_with("ts_") || nav_.mode() != NavMode::Shell ||
      nav_.top_pushed() != NavPushed::Troubleshooting || nav_.modal_depth() > 0)
    return false;
  for (const TroubleRow& row : trouble_rows_) {
    if (row.id != id) continue;
    switch (row.action) {
      case TroubleAction::PrepareGraphics: OpenPrepareScreen(); break;
      case TroubleAction::SupportReport: OpenSupportReportV1(); break;
      case TroubleAction::FramePacing: GoToFramePacing(); break;
      case TroubleAction::ResetSettings:
        ApplyNavResult(nav_.OpenModal(NavModal::ResetSettings, FocusedShellId()));
        break;
    }
    return true;
  }
  return false;
}

// ------------------------------------------------------------ Support report --

bool LauncherApp::SupportScreenOpen() const {
  return shell_ && nav_.mode() == NavMode::Shell &&
         nav_.top_pushed() == NavPushed::SupportReport;
}

void LauncherApp::OpenSupportReportV1() {
  if (!shell_ || nav_.mode() != NavMode::Shell || nav_.modal_depth() > 0 ||
      nav_.top_pushed() == NavPushed::SupportReport)
    return;
  const std::string focus = FocusedShellId();
  // Collected exactly once, here. Saving publishes these retained bytes and
  // never takes a second snapshot.
  CollectSupportPreview();
  support_open_ = true;
  support_render_pending_ = true;
  support_percent_ = -1;
  ApplyNavResult(nav_.Push(NavPushed::SupportReport, focus));
}

void LauncherApp::RenderSupport() {
  if (!shell_) return;
  const bool show = SupportScreenOpen();
  SetVisible(shell_->GetElementById("shell_support"), show, "flex");
  if (support_open_ && !show) {
    support_report_visit_.Exit();
    support_open_ = false;
  }
  if (!show || !m6_mounted_[2]) return;
  const std::pair<const char*, const char*> fields[] = {
      {"sup_title", "launcher.support.v1.title"},
      {"sup_privacy", "launcher.support.v1.privacy"},
      {"sup_inc_label", "launcher.support.v1.inc_label"},
      {"sup_inc_body", "launcher.support.v1.inc_body"},
      {"sup_exc_label", "launcher.support.v1.exc_label"},
      {"sup_exc_body", "launcher.support.v1.exc_body"},
      {"sup_save", "launcher.action.support_save"},
      {"sup_open", "launcher.action.support_open_folder"}};
  for (const auto& [id, key] : fields)
    SetDocumentText(shell_, id, localization_.Translate(key));
  if (support_render_pending_) {
    // SetDocumentText escapes the payload; with pre-wrap on this element, what
    // the player reviews is the exact retained byte sequence.
    SetDocumentText(shell_, "sup_preview", support_report_preview_.bytes());
    if (Rml::Element* preview = shell_->GetElementById("sup_preview"))
      preview->SetScrollTop(0.0f);
    support_render_pending_ = false;
    support_percent_ = -1;
  }
  SetDocumentText(shell_, "sup_note", localization_.Translate(support_report_note_key_));
  const bool can_open = support_report_visit_.can_open_folder() && CanOpenFolderNow();
  Rml::Element* open = shell_->GetElementById("sup_open");
  SetVisible(open, can_open, "block");
  WireNav(shell_, "sup_preview", "nav-down", "sup_save");
  WireNav(shell_, "sup_save", "nav-up", "sup_preview");
  WireNav(shell_, "sup_save", "nav-right", can_open ? "sup_open" : "");
  WireNav(shell_, "sup_open", "nav-left", "sup_save");
  WireNav(shell_, "sup_open", "nav-up", "sup_preview");
  SyncSupportScroll();
}

void LauncherApp::SyncSupportScroll() {
  if (!shell_ || !SupportScreenOpen()) return;
  Rml::Element* preview = shell_->GetElementById("sup_preview");
  if (!preview) return;
  const int percent = ScrollPercent(preview->GetScrollTop(), preview->GetScrollHeight(),
                                    preview->GetClientHeight());
  if (percent == support_percent_) return;
  support_percent_ = percent;
  SetDocumentText(shell_, "sup_percent",
                  localization_.Format("launcher.support.v1.percent",
                                       {{"percent", std::to_string(percent)}}));
}

bool LauncherApp::OnSupportAction(const std::string& id) {
  if (!SupportScreenOpen() || nav_.modal_depth() > 0) return false;
  if (id == "sup_save") SaveSupportReport();
  else if (id == "sup_open") OpenSupportReportFolder();
  else return false;
  return true;
}

void LauncherApp::PageScrollTopPushed(int delta) {
  if (!shell_) return;
  const auto top = nav_.top_pushed();
  const char* id = top == NavPushed::SupportReport ? "sup_preview"
                   : top == NavPushed::Licences    ? "about_body"
                   : top == NavPushed::HelpTopic   ? "topic_body"
                   : top == NavPushed::Files       ? "files_body"
                   : top == NavPushed::Troubleshooting ? "trouble_list"
                                                   : nullptr;
  if (!id) return;
  if (Rml::Element* box = shell_->GetElementById(id))
    box->SetScrollTop(std::max(0.0f, box->GetScrollTop() +
                                         static_cast<float>(delta) *
                                             box->GetClientHeight() * 0.9f));
  SyncSupportScroll();
}

bool LauncherApp::OnScrollerKey(int key_identifier) {
  if (!shell_ || !context_ ||
      (key_identifier != Rml::Input::KI_UP && key_identifier != Rml::Input::KI_DOWN))
    return false;
  if (nav_.mode() != NavMode::Shell || nav_.pushed_depth() == 0 || nav_.modal_depth() > 0)
    return false;
  Rml::Element* focus = context_->GetFocusElement();
  if (!focus || focus->GetAttribute<Rml::String>("data-role", "") != "scroller")
    return false;
  const bool down = key_identifier == Rml::Input::KI_DOWN;
  // Where are my files? with no folder to open (Game Mode): down from the text box
  // goes straight to Remove while it is usable; the right stick still scrolls.
  if (down && focus->GetId() == "files_body" && CleanupUsable()) return false;
  const float top = focus->GetScrollTop();
  const float range = focus->GetScrollHeight() - focus->GetClientHeight();
  // At the end of the text the key is navigation again (the Save button sits
  // below the preview), so a pad player is never trapped inside it.
  if ((down && top >= range - 0.5f) || (!down && top <= 0.5f)) return false;
  const float dp = context_->GetDensityIndependentPixelRatio();
  focus->SetScrollTop(std::max(0.0f, top + (down ? 1.0f : -1.0f) * 90.0f * dp));
  user_input_seen_ = true;
  nav_.NoteOtherInput();
  SyncSupportScroll();
  return true;
}

// ----------------------------------------------------------------- Recovery --

void LauncherApp::RecoveryDetailText(std::string* detail, std::string* path) const {
  std::string diagnostic = "settings reload failed";
  const auto* incident = settings_recovery_gate_.incident();
  if (incident && !incident->diagnostics.empty()) {
    diagnostic.clear();
    for (const auto& item : incident->diagnostics) {
      if (!diagnostic.empty()) diagnostic += "; ";
      if (!item.key.empty()) diagnostic += item.key + ": ";
      diagnostic += item.message;
      if (item.line != 0) diagnostic += " (line " + std::to_string(item.line) + ")";
    }
  }
  const bool may_continue = settings_recovery_gate_.controls().continue_visible;
  if (incident) {
    *path = incident->settings_path.string();
    if (may_continue) {
      const char* key = incident->status == SettingsLoadStatus::NewerVersion
                            ? "launcher.recovery.newer" : "launcher.recovery.corrupt";
      *detail = localization_.Format(
          key, {{"settings", incident->settings_path.filename().string()},
                {"recovery", incident->quarantine_path.string()}});
      *path = incident->quarantine_path.string();
    } else {
      *detail = localization_.Format(
          "launcher.recovery.failed",
          {{"settings", incident->settings_path.string()}, {"diagnostic", diagnostic}});
    }
  } else {
    *detail = localization_.Format(
        "launcher.recovery.failed",
        {{"settings", paths_.settings_file().string()}, {"diagnostic", diagnostic}});
  }
}

void LauncherApp::RenderRecovery() {
  if (!shell_) return;
  const bool show = nav_.mode() == NavMode::Recovery;
  SetVisible(shell_->GetElementById("shell_recovery"), show, "flex");
  if (!show || !m6_mounted_[3]) return;
  if (Rml::Element* chip = shell_->GetElementById("shell_status")) {
    chip->SetInnerRML(Rml::StringUtilities::EncodeRml(localization_.Translate("launcher.rec.chip")));
    chip->SetClass("s-ok", false);
    chip->SetClass("s-warn", false);
    chip->SetClass("s-accent", false);
    chip->SetClass("s-danger", true);
  }
  const LauncherRecoveryControls controls = settings_recovery_gate_.controls();
  SetDocumentText(shell_, "rec_title", localization_.Translate("launcher.rec.title"));
  SetDocumentText(shell_, "rec_body",
                  localization_.Translate(controls.continue_visible
                                              ? "launcher.rec.body.set_aside"
                                              : "launcher.rec.body.blocked"));
  const std::pair<const char*, const char*> labels[] = {
      {"rec_continue", "launcher.action.continue_defaults"},
      {"rec_restore", "launcher.action.restore_previous_settings"},
      {"rec_retry", "launcher.action.retry_settings"},
      {"rec_folder", "launcher.action.open_settings_folder"},
      {"rec_quit", "launcher.action.quit"}};
  for (const auto& [id, key] : labels) SetDocumentText(shell_, id, localization_.Translate(key));
  SetDocumentText(shell_, "rec_details",
                  localization_.Translate(recovery_details_open_ ? "launcher.rec.details.hide"
                                                                 : "launcher.rec.details.show"));
  SetVisible(shell_->GetElementById("rec_continue"), controls.continue_visible, "block");
  SetVisible(shell_->GetElementById("rec_restore"), controls.restore_previous_visible, "block");
  SetVisible(shell_->GetElementById("rec_retry"), controls.retry_visible, "block");
  SetVisible(shell_->GetElementById("rec_detail_box"), recovery_details_open_, "flex");
  SetVisible(shell_->GetElementById("rec_folder"),
             recovery_details_open_ && CanOpenFolderNow() &&
                 settings_recovery_gate_.incident() != nullptr,
             "block");
  std::string detail, path;
  RecoveryDetailText(&detail, &path);
  SetDocumentText(shell_, "rec_detail_text", detail);
  SetDocumentText(shell_, "rec_detail_path", path);
}

bool LauncherApp::OnRecoveryAction(const std::string& id) {
  if (id == "rec_details") {
    recovery_details_open_ = !recovery_details_open_;
    RenderRecovery();
    FocusShellElement("rec_details", NavSection::Play);
    return true;
  }
  const char* gate_id = id == "rec_continue" ? "recovery_continue"
                       : id == "rec_restore" ? "recovery_restore_previous"
                       : id == "rec_retry"   ? "recovery_retry"
                       : id == "rec_folder"  ? "recovery_folder"
                       : id == "rec_quit"    ? "recovery_quit"
                                             : nullptr;
  if (!gate_id) return false;
  OnAction(gate_id);
  // A refused retry leaves the incident up: refresh what it offers.
  if (nav_.mode() == NavMode::Recovery) {
    RenderRecovery();
    FocusShellElement(RecoveryV1Id(settings_recovery_gate_.controls().focus_id),
                      NavSection::Play);
  }
  return true;
}

void LauncherApp::LeaveRecoveryV1() {
  if (!shell_ || nav_.mode() != NavMode::Recovery || settings_recovery_gate_.unresolved())
    return;
  recovery_details_open_ = false;
  if (IsInstalled()) nav_.EnterShell(NavSection::Play);
  else nav_.EnterSetup(NavSetupStep::Welcome);
  RenderShell();
  FocusShellElement({}, NavSection::Play);
  EnsurePlayFocus();
}

}  // namespace thps
