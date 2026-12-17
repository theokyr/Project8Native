// The launcher's state. One RmlUi document (shell.rml) is the whole UI: the
// navigation core (launcher_navigation.h) says which section, pushed screen and
// modal are showing, and `State` says what the Play and setup content mean
// (checking, ready, copying, starting, ...). Keeping both in C++ and the markup
// dumb is what stops "which panel is showing" from becoming a property of
// several elements that can disagree.
//
// Nothing in this file touches the OS directly. Running a child, stopping one,
// asking about free space and opening a folder all go through platform.h, which
// is what lets the Windows build be a second .inc rather than a second UI.

#pragma once

#include <SDL3/SDL.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "profile_paths.h"
#include "profile_catalog.h"
#include "profile_switch.h"

#include <RmlUi/Core.h>

#include "disc_browser.h"
#include "disc_verifier.h"
#include "environment.h"
#include "file_locations.h"
#include "graphics_cleanup.h"
#include "graphics_preflight.h"
#include "home_status.h"
#include "launch_summary.h"
#include "native_translation_session.h"
#include "native_translation_view.h"
#include "platform.h"
#include "launcher_localization.h"
#include "launcher_input_source.h"
#include "launcher_navigation.h"
#include "launcher_prompts.h"
#include "launcher_state.h"
#include "launcher_settings_model.h"
#include "launcher_settings_rows.h"
#include "launcher_settings_view.h"
#include "launcher_settings_recovery.h"
#include "profile_paths.h"
#include "screen_helpers.h"
#include "settings.h"
#include "settings_authority.h"
#include "setup_flow.h"
#include "shader_preparation_session.h"
#include "support_export.h"
#include "support_report_visit.h"
#include "troubleshooting.h"

namespace thps {

// Set by the SDL file-dialog callback, which SDL may invoke on another thread.
// The loop drains it; nothing else touches RmlUi off the main thread.
class PendingPick {
 public:
  // A request remains busy through callback completion until the UI consumes
  // its result. This makes the dialog strictly single-flight across the async
  // boundary and the following frame transition.
  bool TryBeginRequest() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (busy_ || result_) return false;
    busy_ = true;
    return true;
  }
  // `unavailable`: the dialog never opened (SDL found no portal and no zenity);
  // reported as a cancel the launcher explains.
  void Set(std::string path, bool cancelled, bool unavailable = false) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!busy_ || result_) return;
    result_ = Result{std::move(path), cancelled || unavailable, unavailable};
  }
  // Returns true if a pick was waiting, and clears it.
  bool Take(std::string* out_path, bool* out_cancelled, bool* out_unavailable = nullptr) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!result_) return false;
    *out_path = std::move(result_->path);
    *out_cancelled = result_->cancelled;
    if (out_unavailable) *out_unavailable = result_->unavailable;
    result_.reset();
    busy_ = false;
    return true;
  }

 private:
  struct Result {
    std::string path;
    bool cancelled = false;
    bool unavailable = false;
  };
  std::mutex mutex_;
  bool busy_ = false;
  std::optional<Result> result_;
};

// Semantic inputs that must reach the app as one-shot intents rather than as
// RmlUi keys. Back in particular is never a direct action: it is a
// question put to the navigation core.
enum class LauncherIntent : std::uint8_t {
  Back = 0,
  Reset,     // pad X / key R
  Help,      // pad Y / key H
  PagePrev,  // pad LB / key PageUp
  PageNext,  // pad RB / key PageDown
};

class LauncherApp {
 public:
  LauncherApp(Rml::Context* context, std::filesystem::path ui_dir,
              ResolvedProfilePaths paths,
              std::vector<std::string> child_arguments = {},
              std::string developer_locale = "en",
              ProfileSwitchAuthority profile_switch_authority = {});
  ~LauncherApp();

  // Loads settings and decides the start-up state (setup or Play). Call
  // EnableShell() next, with the loaded shell document.
  bool Initialise();

  void SetState(State state);
  // Main/UI thread only. Retail locales remain unavailable until their title
  // content, encoding, fonts, and media mapping are independently proven.
  void SetDeveloperLocale(std::string locale);
  // Receives an already classified, current-session source. It changes only
  // helper copy; navigation remains owned by the SDL-to-RmlUi event path.
  void SetInputPromptSource(LauncherInputSourceSnapshot source);
  // Strict startup route used only by the supervisor's validated return argv.
  // It never guesses roots and refuses to expose Profiles before installation.
  bool ShowProfilesAtStartup();
  State state() const { return state_; }

  // Called from the loop once per frame; drains the file-dialog handoff and
  // moves the extraction bar.
  void Poll();

  // Element event entry point. Buttons carry an `id` and this maps it to work.
  void OnAction(const Rml::String& id);

  bool quit_requested() const { return quit_requested_; }
  // True when the loop's exit is a confirmed profile switch: the
  // handoff argv replaces this launcher with itself under another profile.
  bool profile_switch_requested() const { return !replacement_argv_.empty(); }

  // Adopts the loaded shell document and wires it to the navigation core
  // (tabs, prompt bar, modal layer). Returns false when the shell is already
  // enabled or `shell` is null.
  bool EnableShell(Rml::ElementDocument* shell);
  // The window's own display scale (SDL). The launcher multiplies it by the
  // player's text size (launcher.ui_scale) and sets the context's ratio.
  void SetBaseDisplayScale(float scale);
  // The one-time copy of earlier saves into the XDG root happened during this
  // start-up; the Play screen says so (the originals are left in place).
  void SetAdoptionNotice(const std::vector<std::filesystem::path>& from,
                         const std::filesystem::path& to);
  // --disc-search-dir (before Initialise): one more folder the first-run scan
  // looks in, and the first root of the disc browser. Read only.
  void SetDiscSearchDir(std::filesystem::path dir) { disc_search_dir_ = std::move(dir); }
  // A CPU without x86-64-v3 (cpu_support.h): the sentence shown on Play; Play and Prepare graphics stay closed.
  void SetCpuRefusal(std::string sentence) { cpu_refusal_ = std::move(sentence); }
  int ui_scale_percent() const;
  bool high_contrast() const;
  bool reduce_motion() const;
  // One-shot semantic input. Back goes through the navigation core and can
  // only pop, close or ask; it never performs a destructive step itself.
  void OnIntent(LauncherIntent intent);
  // Any other input (a press, a stick pulse) ends an armed double-B quit.
  void NoteOtherInput();
  // Right-stick scroll: moves the nearest scrollable ancestor of the focused
  // element by `delta_dp`.
  void ScrollFocusedViewport(float delta_dp);
  // Shell element click (tab or modal choice). Main/UI thread only.
  void OnShellAction(const Rml::String& id);
  // Left/Right on a focused Settings row (key, D-pad or stick all arrive as the
  // same RmlUi key event). Returns true when the key was consumed.
  bool OnShellKey(int key_identifier);
#ifdef THPS_P8_GUI_TEST_HOOKS
  // One line of navigation state for the scripted-driver trace.
  std::string DebugNavSummary() const;
#endif

  // True when the loop should exit *in order to* hand off to the launcher.
  bool should_launch() const { return should_launch_; }
  // argv for that handoff, already absolute. Empty if should_launch() is false.
  std::vector<std::string> LaunchArgv();

  // True when the portable directory already holds a finished install.
  bool IsInstalled() const;

  // Headless (no document, no window): loads the settings the way the launcher
  // does and returns the argv Play would hand to the supervisor, or empty when
  // the launcher would not start the game (unreadable settings, a profile
  // shader-preparation authority that has no review screen). It is what
  // `thps_p8_gui --print-launch-argv` prints and what thps-p8-run's `game` mode
  // executes, so both routes use one builder. It reads the settings exactly as the
  // launcher does (an unreadable file is set aside the same way) and writes nothing else.
  std::vector<std::string> HeadlessLaunchArgv();

 private:
  static void SetDocumentText(Rml::ElementDocument* document,
                              const char* element_id, const std::string& text);
  void RefreshLocalizedCopy();
  // --- shell adapter ---------------------------------------------------------
  void RenderShell();
  void UpdateShellPrompts();
  void ApplyNavResult(const NavResult& result);
  void FocusShellElement(const std::string& id, NavSection fallback_section);
  std::string FocusedShellId() const;
  PromptRole FocusedPromptRole() const;
  void OnBack();
  void ConfirmStopCopyingFocus();
  void BeginPick();
  void VerifyPicked(const std::string& path);
  // --- setup flow --------------------------------------------------
  void PollVerifier();
  void OnVerifyResult(const VerifyResult& result);
  // Free-space gate between "this is the disc" and the first byte written;
  // true when the copy may begin. Moves to kFailNoSpace when it may not.
  bool RunSpaceCheck();
  std::uint64_t InstallVolumeFreeBytes() const;
  bool WriteInstallMarker();
  // After a finished copy: straight into the Play section (and the graphics
  // step when this stage needs it).
  void AfterInstall();
  void MountSetupPartial();
  void RenderSetup(bool progress_only = false);
  bool OnSetupAction(const std::string& id);
  void ApplySetupNav();
  void FocusSetup(const std::string& remembered);
  CopyProgress CurrentCopyProgress() const;
  void CancelVerify();
  void EnterBrowser();
  void ListBrowserDirectory(const std::filesystem::path& dir, const std::string& focus);
  void BrowserUp();
  void RenderBrowser();
  void ApplySetupCommand(SetupCommand command);
  bool SetupOwnsBack() const;
  bool HandleSetupBack();
  // Looks for a disc image sitting beside the launcher and verifies it. Called
  // once, from Initialise(), and only when nothing is installed yet.
  void ScanForNearbyDisc();
  // Recognises a game directory that is already extracted but carries no
  // install marker, and writes the marker rather than asking for the disc again.
  void AdoptExistingInstall();
  // First-run only: picks display defaults that suit a handheld panel.
  void SeedHandheldDefaults();
  void BeginExtract();
  void CancelExtract();
  void JoinExtractThread();
  // Re-runs --check on the status worker (kChecking first) and moves home to
  // ready / debris / blocked accordingly.
  void RefreshHomeState();
  // --- v1 Play section --------------------------------------------
  void MountPlayPartial();
  void RenderPlay();
  void StartPlay();
  // Quick start: after the first "ready" verdict, when the setting is on and every
  // Play gate would open, show the splash instead of the Play screen.
  bool TryQuickStart();
  void PollQuickStart();
  void CancelQuickStart();
  std::string QuickStartBackGlyph() const;
  void OnPlayAction(const std::string& id);
  void PollHomeStatus();
  void ApplyHomeUpdate(const HomeStatusUpdate& update);
  void EnsurePlayFocus();
  void StopRunningGame();
  void PollStarting();
  void UpdateStartingBar();
  // --- first-launch graphics preparation (native stage, plan M5) --------------
  // Idempotent. Builds the session when this stage's launch.args names a
  // translation dir; otherwise the step does not exist for this install.
  void InitTranslation();
  bool TranslationGateOpen() const;
  // The graphics preflight (graphics_preflight.h) failed: nothing can be
  // prepared or played on this device.
  bool GraphicsBlocked() const;
  // The consent screen, a pushed screen. Opens nothing that runs; running
  // needs prep_start.
  void OpenPrepareScreen();
  void MountPreparePartial();
  void RenderPrepare();
  bool OnPrepareAction(const std::string& id);
  void PollTranslation();
  void FinishPrepareScreen();
  void FocusPrepare(const PrepareView& view);
  std::vector<std::string> TranslationArguments() const;
  bool PrepareScreenOpen() const;
  std::vector<std::string> PreflightLaunchArgv() const;
  void OpenRuntimeUserDataFolder() const;
  void OpenDiagnosticsFolder() const;
  void OpenSettingsFolder() const;
  // Classifies the supervisor's typed breadcrumb through the support parser.
  void ReadLastRun();

  // Pure current selection-only composition; no preparation or approval.
  std::vector<std::string> BuildLaunchArgv() const;

  // --- settings -------------------------------------------------------------
  void EnumerateDisplays();
  bool RecomposeSettingsRows();
  bool PersistSettings(const settings_authority::Values& requested);
  void ApplyAuthoritativeSettings();
  // Text size, high contrast and reduce motion: re-applied after every
  // verified settings change and when the shell attaches.
  void ApplyPresentationPrefs();
  void PresentSettingsRecovery(settings_authority::LoadResult result);
  void RetrySettingsRecovery(bool require_quarantined_incident);
  void RestorePreviousSettingsRecovery();
  void ContinueOrdinaryStartup();

  // --- v1 Settings section -----------------------------------------
  void MountSettingsPartial();
  void RenderSettings();
  void RenderSettingsDetail();
  void RenderPicker();
  void SyncSettingsFocus();
  const SettingsViewRow* FocusedSettingsRow() const;
  bool OnSettingsAction(const std::string& id);
  void StepSetting(const std::string& stable_id, int delta);
  void ResetSetting(const std::string& stable_id);
  void ResetAllSettings();
  void OpenPicker(const SettingsViewRow& row);
  void CommitSettingsEdit(const ModelEditResult& edit, const std::string& stable_id);
  bool HandleSettingsIntent(LauncherIntent intent);
  bool SettingsKeysActive() const;

  // --- v1 Profiles / Help / Support / Recovery / toast --------------
  bool MountPartialFile(const char* file, const char* mount_id);
  void MountM6Partials();
  void LoadProfileCatalog();
  bool ProfilesTabAvailable() const;
  void RenderProfilesSection();
  void SyncProfilesFocus();
  bool OnProfilesAction(const std::string& id);
  void OpenProfileModal(bool creating, std::string name);
  void ProfileFailure(const char* note_key);
  void RenderHelp();
  void RenderTopic();
  bool OnHelpAction(const std::string& id);
  bool HandleHelpIntent();
  // Where are my files? / Troubleshooting.
  void OpenFilesScreen();
  void RenderFiles();
  bool OnFilesAction(const std::string& id);
  // Old graphics files (a row of Where are my files?): scanned off the UI thread
  // when the screen opens, removed on the player's press (graphics_cleanup.h).
  [[nodiscard]] graphics_cleanup::ScanInput CleanupInput() const;
  void StartCleanupScan();
  void StartCleanupRemove();  // after the confirmation: the guarded removal
  void PollCleanup();
  [[nodiscard]] bool CleanupUsable() const;
  // Refreshes .last-used in this version's set and cook: the evidence other
  // versions' "Old graphics files" go by. Called when a launch argv is handed out.
  void RecordGraphicsUse() const;
  bool OpenFolderPath(const std::filesystem::path& path);
  void OpenTroubleshooting();
  void RenderTrouble();
  bool OnTroubleAction(const std::string& id);
  void GoToFramePacing();
  void PushHelpTopic();
  void CollectSupportPreview();
  void OpenSupportReportV1();
  void RenderSupport();
  void SyncSupportScroll();
  void PageScrollTopPushed(int delta);
  bool OnSupportAction(const std::string& id);
  bool SupportScreenOpen() const;
  bool CanOpenFolderNow() const;
  void RenderRecovery();
  bool OnRecoveryAction(const std::string& id);
  void LeaveRecoveryV1();
  void RecoveryDetailText(std::string* detail, std::string* path) const;
  void ShowToast(const std::string& catalog_key);
  void RenderToast();
  void ApplyContentFit();
  bool OnScrollerKey(int key_identifier);

  // --- profiles ------------------------------------------------------------
  void ConfirmProfileAction();

  // --- support report ------------------------------------------------------
  // The preview is collected exactly once on entry. Saving publishes these
  // retained bytes and never takes a second, potentially different snapshot.
  void SaveSupportReport();
  void OpenSupportReportFolder();

  // --- setup flow state --------------------------------------------
  SetupFlow setup_;
  EtaEstimator eta_;
  std::unique_ptr<DiscVerifier> verifier_;
  std::uint64_t verify_token_ = 0;
  std::string pending_verify_;           // a pick made while an old check still ends
  bool setup_partial_mounted_ = false;
  bool setup_chain_ = false;             // the graphics step follows this copy
  std::string setup_copy_signature_;
  std::vector<FailureAction> setup_fail_actions_;
  struct BrowserRow {
    enum class Kind : std::uint8_t { Up, Root, Dir, File, Picker } kind = Kind::Dir;
    std::filesystem::path path;
  };
  std::filesystem::path browser_dir_;    // empty: the list of starting points
  BrowseSort browser_sort_ = BrowseSort::Name;
  DiscListing browser_listing_;
  std::vector<BrowseRoot> browser_roots_;
  std::vector<BrowserRow> browser_rows_;
  std::string browser_signature_;
  std::int64_t check_since_ms_ = 0;
  bool test_space_freed_ = false;  // THPS_P8_GUI_TEST_HOOKS: lifts the fake free-space figure

  CheckResult last_check_;
  std::unique_ptr<HomeStatus> home_status_;
  bool play_partial_mounted_ = false;
  bool prepare_partial_mounted_ = false;
  bool translation_initialised_ = false;
  bool translation_required_ = false;
  std::unique_ptr<NativeTranslationSession> translation_;
  // Run once in InitTranslation on a stage that uses the native renderer.
  graphics_preflight::Result graphics_preflight_;
  std::string prepare_signature_;
  PrepareView prepare_view_;
  bool play_cleaning_ = false;
  bool play_when_ready_ = false;
  bool user_input_seen_ = false;
  std::int64_t starting_since_ms_ = 0;
  int starting_polls_ = 0;
  std::int64_t starting_hold_ms_ = 400;
  bool quick_start_armed_ = true;       // only the first verdict of a launch may quick start
  std::int64_t quick_start_since_ms_ = 0;
  std::int64_t quick_start_ms_ = 2500;  // splash length
  int quick_start_polls_ = 0;

  // Identity is 58 ms and runs inline. Extraction copies ~4.7 GB and cannot, so
  // it runs on a worker. The worker writes only these atomics; the loop reads
  // them and owns every RmlUi call.
  //
  // `extract_child_` is what makes Cancel possible at all: it is the running
  // process, held so the UI thread can stop it while the worker is blocked
  // reading its output. Guarded because both threads touch it.
  std::thread extract_thread_;
  std::mutex extract_mutex_;
  std::unique_ptr<platform::Child> extract_child_;
  std::atomic<double> extract_progress_{0.0};
  std::atomic<std::uint64_t> extract_done_{0};
  std::atomic<std::uint64_t> extract_total_{0};
  std::atomic<int> extract_result_{0};  // 0 running, 1 succeeded, 2 failed, 3 cancelled
  std::atomic<bool> extract_cancelled_{false};

  Rml::Context* context_ = nullptr;
  float base_display_scale_ = 1.0f;
  bool big_layout_ = false;  // text size >= 130%: compact chrome, detail drawer
#ifdef THPS_P8_GUI_TEST_HOOKS
  // Test-only (THPS_P8_GUI_TEST_PRESENTATION="scale=150,hc=1,calm=1"): forces the
  // three presentation values so the layout gate can render every screen,
  // including ones that cannot reach Settings (recovery), at 150% / contrast.
  int test_scale_ = 0;
  int test_hc_ = -1;
  int test_calm_ = -1;
#endif
  std::filesystem::path ui_dir_;
  ResolvedProfilePaths paths_;
  const std::vector<std::string> child_arguments_;
  ProfileSwitchAuthority profile_switch_authority_;
  ShaderPreparationSession shader_preparation_session_;
  settings_authority::Authority settings_authority_;
  LauncherSettingsRecoveryGate settings_recovery_gate_;
  LocalizationCatalog localization_;
  LocalizationCatalog::ListenerId localization_subscription_ = 0;
  const std::thread::id ui_thread_id_ = std::this_thread::get_id();


  Rml::ElementDocument* shell_ = nullptr;
  std::unique_ptr<Rml::EventListener> shell_listener_;
  std::unique_ptr<Rml::EventListener> shell_key_listener_;
  std::string picker_mounted_signature_;
  LauncherNavigation nav_;
  std::string shell_prompt_rml_;
  std::string shell_modal_shown_;
  std::string last_intent_;

  State state_ = State::kWelcome;
  // Dialog callbacks may arrive after LauncherApp teardown. Each invocation
  // retains this mailbox independently and never calls back through `this`.
  std::shared_ptr<PendingPick> pending_pick_ = std::make_shared<PendingPick>();
  bool quit_requested_ = false;
  bool should_launch_ = false;
  std::vector<std::string> replacement_argv_;
  std::string disc_path_;
  std::uint64_t disc_bytes_ = 0;  // as reported by identity, before any copy
  // Verified disc images found next to the launcher (or in --disc-search-dir),
  // in scan order; the setup page offers one button each (kMaxNearbyDiscs).
  std::vector<std::string> nearby_discs_;
  // --disc-search-dir: the folder holding the AppImage file (empty otherwise).
  std::filesystem::path disc_search_dir_;
  std::string cpu_refusal_;  // empty: the CPU runs the game
  LauncherInputSourceSnapshot input_prompt_source_;
  std::string last_run_note_key_;
  std::string adoption_from_;
  std::string adoption_to_;
  LauncherSettingsModel settings_model_;
  LauncherSettingsRows settings_rows_;
  // v1 Settings.
  SettingsView settings_view_;
  bool settings_partial_mounted_ = false;
  std::string settings_mounted_signature_;
  bool settings_help_visible_ = true;
  bool settings_more_selected_ = false;
  std::string settings_selected_;     // stable id shown in the detail pane
  std::string picker_row_;            // stable id the picker is choosing for
  std::size_t picker_choice_ = 0;     // index the player picked
  bool picker_chosen_ = false;
  std::string saved_flash_id_;
  std::int64_t saved_flash_until_ms_ = 0;
  std::string problem_id_;
  int synthetic_rows_ = 0;            // test hook: layout-gate filler rows
  std::vector<DisplayOption> displays_;
  std::vector<ProfileCatalogEntry> profile_entries_;
  bool profile_catalog_available_ = false;
  ProfileSwitchIntent profile_switch_intent_;
  std::string profile_note_key_;
  // v1 M6 state.
  bool m6_mounted_[4] = {false, false, false, false};  // profiles, help, support, recovery
  int profiles_selected_ = 0;              // row index; profile_entries_.size() = "new"
  std::string profiles_signature_;
  std::string profile_problem_key_;
  NavSection help_origin_ = NavSection::Help;
  std::string topic_signature_;
  bool support_open_ = false;              // a v1 visit is in progress
  bool support_render_pending_ = false;
  int support_percent_ = -1;
  bool recovery_details_open_ = false;
  Toast toast_;
  std::string toast_shown_;
  std::int64_t toast_ms_ = Toast::kDefaultMs;
  bool test_profiles_tab_ = false;
  bool test_can_open_folder_ = false;
  // Where are my files? / Troubleshooting.
  std::vector<FileLocation> files_rows_;
  std::string files_signature_;
  std::string files_first_id_ = "files_body";
  std::string files_last_opened_;           // test hook only: the folder an Open press chose
  graphics_cleanup::CleanupWorker cleanup_;
  bool cleanup_shown_ = false;     // this build has a graphics step: the row exists
  bool cleanup_checking_ = false;   // a scan is running and has not answered yet
  bool cleanup_gate_open_ = false;  // this version still needs Prepare graphics
  std::string files_clean_above_;   // the focus stop above Remove (where it goes when Remove dims)
  bool cleanup_focus_seen_ = false;  // Remove had the focus at the last render
  graphics_cleanup::ScanResult cleanup_scan_;
  std::optional<graphics_cleanup::RemoveResult> cleanup_result_;
  std::vector<TroubleRow> trouble_rows_;
  std::string trouble_signature_;
  SupportReportPreview support_report_preview_;
  std::string support_report_note_key_ = "launcher.support.note.ready";
  SupportReportVisit support_report_visit_;
};

}  // namespace thps
