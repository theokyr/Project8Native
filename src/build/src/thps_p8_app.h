// thps_p8 - ReXGlue Recompiled Project
//
// Customize your app by overriding virtual hooks from rex::ReXApp.

#pragma once

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

#include <format>
#include <SDL3/SDL.h>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/perf/counter.h>
#if defined(THPS_P8_SDK_UPSTREAM)
// The upstream SDK generation: the app is a rex::app::TitleApp (merge doc 7.6.2 has the hook map).
#include <rex/app/title_app.h>
#include <rex/kernel/title_paths.h>
#include <rex/cli.h>
#include <rex/hid/input_system.h>
#include <rex/settings_registry.h>
#include <rex/ui/ui_system.h>
#include <rex/gpu/graphics_system.h>
namespace thps::native_runtime {
void NoteGraphicsDriver(bool present);  // native_runtime_core.h
}  // namespace thps::native_runtime
#else
#include <rex/rex_app.h>
#if __has_include(<rex/system/shader_profile_exit.h>)
#include <rex/system/shader_profile_exit.h>
#include <rex/thread/timer_queue.h>
#endif
#include <rex/ui/keybinds.h>
#include <rex/ui/vulkan/provider.h>
#endif

#ifdef __linux__
#include <csignal>
#include <sys/prctl.h>
#include <unistd.h>
#ifndef PR_SET_PTRACER
#define PR_SET_PTRACER 0x59616d61
#endif

// Present only in -fprofile-generate builds; weak so normal builds link.
extern "C" int __llvm_profile_write_file(void) __attribute__((weak));
#endif

#if !defined(THPS_P8_SDK_UPSTREAM)
#include "console_input_guard.h"
#endif
#include "build_identity.h"
#include "native_retail_clear_runtime.h"
#include "unplanned_exit_guard.h"
#include "native_exit.h"
// Unconditional: `NativeTitleOutputCaptureCohort` below is used by the published-output capture
// hook, which is not a UI-geometry diagnostic. Only the include was guarded, so building with
// `THPS_UI_GEOMETRY_DIAGNOSTICS` off failed on a use of a function whose definition was never
// guarded in the first place.
#include "title_constant_order_bridge.h"
#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
#include "retail_ui_gpu_state_log.h"
#include "title_shader_capture.h"
#include "retail_capture_ui.h"
#endif
#if !defined(THPS_P8_SDK_UPSTREAM)
// The F1 panel, the corner indicator and the console's input guard are ImGui dialogs on the fork's drawer; upstream
// draws dialogs through rex::ui::IUISystem (merge doc 7.6.2: dev surfaces, not ported). The console's command path
// (dev_console.h, +commands, fixture commands) does not need them and works on both generations.
#include "debug_panel.h"
#endif
#include "dev_cheats.h"
#include "dev_console.h"
#include "dev_overlay_keys.h"
#include "dump_gate.h"
#include "guest_call.h"
#if defined(THPS_PERF_DIAGNOSTICS) || defined(THPS_NATIVE_REPLACEMENT)
#include "guest_native_draw_queue.h"
#endif
#if defined(THPS_TITLE_STATE_DIAGNOSTICS)
#include "main_loop_lifetime_capture.h"
#endif
#include "title_state_bridge_policy.h"
#include "main_iteration_termination.h"
#include "title_state_hooks.h"
#include "settings_authority.h"
#include "settings_menu_session.h"
#include "restart_request.h"
#include "guest_probe.h"
#include "guest_spin_yield.h"

// The SDK's TimerQueue strategy switch (patch 0027, default off), defined in librexruntimerd.so.
REXCVAR_DECLARE(bool, timer_queue_blocking_wait);
#if !defined(THPS_P8_SDK_UPSTREAM)
#include "native_indicator.h"
#endif
#include "native_presenter_lifetime.h"
#include "async_measure_io.h"
#if defined(THPS_NATIVE_REPLACEMENT)
#include "native_scene_draw.h"
#endif
#include "native_renderer/native_scene_mark_gate.h"
#include "parity_capture.h"
#include "rexglue_input_record.h"
#include "rexglue_script_input.h"
#if defined(THPS_P8_SDK_UPSTREAM)
#include <cstdio>
#include <rex/logging/logger.h>
#include "upstream_input_drivers.h"
#endif
#include "common/runtime_graphics_record.h"

REXCVAR_DEFINE_STRING(thps_backend_gpu_record, "", "Support",
                     "Internal fixed destination for the last successfully "
                     "published graphics setup");

#if !defined(THPS_P8_SDK_UPSTREAM)
inline std::optional<thps::runtime_graphics::Snapshot>
ThpsP8CaptureActiveVulkanGraphics(
    rex::ui::GraphicsProvider* active_provider) noexcept {
  const auto* vulkan =
      dynamic_cast<const rex::ui::vulkan::VulkanProvider*>(active_provider);
  if (!vulkan || !vulkan->vulkan_device()) return std::nullopt;
  const auto& properties = vulkan->vulkan_device()->properties();
  const std::uint32_t driver_id =
      static_cast<std::uint32_t>(properties.driverID);
  const thps::runtime_graphics::VulkanProperties captured(
      properties.vendorID, properties.deviceID,
      driver_id == 0 ? std::nullopt
                     : std::optional<std::uint32_t>(driver_id),
      properties.driverVersion, properties.apiVersion);
  return thps::runtime_graphics::CaptureActiveVulkan(&captured);
}
#endif

// A screenshot at every mark of a marked fixture. Off by default because a
// guest-output readback stalls the GPU, and the fixtures that carry marks are
// the same ones `make perf-run` measures - a measured run must not pay for a
// diagnostic. `make replay` and `make record` turn it on (SHOTS=false opts
// out); everything else has to ask.
REXCVAR_DEFINE_BOOL(thps_dev_surfaces, false, "Dev",
                    "Arm the developer surfaces a player must not reach by accident: the F1 debug panel, "
                    "F5 residency toggle, F9 input mark, F10 parity capture and the SELECT+LB report pack "
                    "(which writes a pack under <user_data_root>/reports). Off by default; dev and bench "
                    "stages pass --thps_dev_surfaces=true. Also gives the SDK's overlay keys back (F3 debug, "
                    "Backtick console, F4 settings, F7 achievements), which have no key otherwise.");
REXCVAR_DEFINE_BOOL(sdl_joystick_background_events, true, "Input",
                    "Let SDL deliver gamepad events while the window does not have focus (SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS), so a pad drives the title without the window having to be "
                    "clicked first.");
REXCVAR_DEFINE_BOOL(mark_screenshot, false, "Input",
                    "Capture the guest output into <run dir>/marks/ every time a "
                    "replay mark fires or F9 stamps one");
REXCVAR_DEFINE_STRING(native_title_live_scene_mark, "", "Input",
                      "Prearm native capture at this replay mark and begin two frames after its next presentation");

#if defined(THPS_PERF_DIAGNOSTICS)
REXCVAR_DEFINE_BOOL(guest_native_output_probe, false, "Guest",
                    "Diagnostic only: log the title-owned callback at the GPU plugin's guest "
                    "output boundary while continuing the normal emulated renderer path");

inline bool ThpsP8NativeGuestOutputProbe(
    const rex::graphics::NativeGuestOutputProbeContext& context, void*) {
  static std::atomic<uint64_t> calls{0};
  const uint64_t call = calls.fetch_add(1, std::memory_order_relaxed) + 1;
  if (call == 1 || (call & 0xFF) == 0) {
    REXLOG_INFO("THP8 native guest-output probe: call={} backend={} guest={}x{} display={}x{}",
                call, static_cast<uint32_t>(context.backend), context.guest_output_width,
                context.guest_output_height, context.display_width, context.display_height);
  }
  return false;
}
#endif

// The recomp_ui_seed package registers a title-native THP8 settings state and adds its
// row to the title's options menus. Player settings moved to the launcher (1.0.0), so the
// row is stale ("THP8 Options appears in settings menus sometimes").
REXCVAR_DEFINE_BOOL(thp8_ui_seed, false, "Guest",
                    "Load the recomp_ui_seed package at the title-state boundary: a THP8 settings row in the title's options menus. "
                    "Off: the package is not enqueued and the menus are the title's own (settings live in the launcher); "
                    "the log says 'recomp_ui_seed not loaded'.");
// The native exit (native_exit.h): a QUIT TO DESKTOP row in the title's OPTIONS page and the in-game
// pause OPTIONS page, behind a confirmation; QUIT ends the game through the orderly stop (status 0).
REXCVAR_DEFINE_BOOL(thp8_native_exit, true, "Guest",
                    "Add QUIT TO DESKTOP to the title's OPTIONS menu and the in-game pause OPTIONS menu, with a confirmation. "
                    "Off: those menus are the game's own.");
#if defined(THPS_TITLE_STATE_DIAGNOSTICS)
REXCVAR_DEFINE_BOOL(title_state_probe, false, "Guest",
                    "Diagnostic only: install the evidence-bound title-state "
                    "frame hook and bounded typed guest-command bridge");
REXCVAR_DEFINE_BOOL(title_state_seed_load_only, false, "Guest",
                    "Diagnostic only: load and verify the fixed THP8 seed "
                    "without invoking its registration script");

inline void ThpsP8LogMainLoopLifetimeMilestone(
    thps8::main_loop_lifetime::Milestone milestone,
    bool seal = false) noexcept {
  try {
    (void)thps8::main_loop_lifetime::ObserveMilestone(milestone);
    if (seal) {
      (void)thps8::main_loop_lifetime::SealCapture();
    }
    REXLOG_INFO("main-loop-lifetime-snapshot\n{}",
                thps8::main_loop_lifetime::SerializeJson(
                    thps8::main_loop_lifetime::SnapshotCapture()));
  } catch (...) {
    REXLOG_ERROR("main-loop-lifetime-snapshot: serialization failed");
  }
}

class ThpsP8MainLoopLifetimeScopeExit {
 public:
  explicit ThpsP8MainLoopLifetimeScopeExit(
      thps8::main_loop_lifetime::Milestone milestone,
      bool seal = false) noexcept
      : milestone_(milestone), seal_(seal) {}

  ~ThpsP8MainLoopLifetimeScopeExit() noexcept {
    ThpsP8LogMainLoopLifetimeMilestone(milestone_, seal_);
  }

  ThpsP8MainLoopLifetimeScopeExit(
      const ThpsP8MainLoopLifetimeScopeExit&) = delete;
  ThpsP8MainLoopLifetimeScopeExit& operator=(
      const ThpsP8MainLoopLifetimeScopeExit&) = delete;

 private:
  thps8::main_loop_lifetime::Milestone milestone_;
  bool seal_;
};

inline void ThpsP8LogTitleStateTrace(void*, std::string_view jsonl) {
  REXLOG_INFO("title-state-hook-trace-snapshot\n{}", jsonl);
}

inline void ThpsP8ObserveTerminalTitleStateSinkReturned(void*) noexcept {
  ThpsP8LogMainLoopLifetimeMilestone(
      thps8::main_loop_lifetime::Milestone::TerminalSinkReturned);
}
#endif

#ifdef __linux__
// The SDK installs no SIGTERM handler, so the default action kills the
// process before any atexit work runs - which means an instrumented build
// never writes its .profraw and PGO is impossible. Flush and leave.
//
// An input recording has no userspace buffer to lose (see
// rexglue_input_record.h), so all this owes it is an fsync, which is
// async-signal-safe; the run's last line is already in the kernel. That makes
// closing the window, `make stop` and a stray Ctrl-C all leave a parseable
// recording behind.
inline void ThpsP8OnTerminate(int) {
  rexglue_input_record::FlushOnSignal();
  if (__llvm_profile_write_file) {
    __llvm_profile_write_file();
  }
  _exit(0);
}

// Signal handlers cannot safely enter the runtime. Diagnostic evidence runs
// instead hand the request to a host watcher whose lifetime is bounded by the
// runtime. The watcher marshals normal title termination onto the UI thread;
// it does not depend on a replay, input polling, or any guest thread making
// progress.
inline volatile sig_atomic_t g_thps_p8_cooperative_terminate = 0;

enum class ThpsP8CooperativeTerminateState : uint8_t {
  Ready,
  Queued,
  Executed,
  Canceled,
};

inline std::atomic<ThpsP8CooperativeTerminateState>
    g_thps_p8_cooperative_terminate_state{
        ThpsP8CooperativeTerminateState::Canceled};
inline std::atomic<rex::Runtime*> g_thps_p8_cooperative_terminate_runtime{
    nullptr};
inline std::atomic<thps8::hooks::TitleStateHooks*>
    g_thps_p8_cooperative_terminate_hooks{nullptr};
inline std::atomic<uint32_t> g_thps_p8_cooperative_terminate_requests{0};
inline std::atomic<uint32_t> g_thps_p8_cooperative_terminate_queue_attempts{0};
inline std::atomic<uint32_t> g_thps_p8_cooperative_terminate_queue_rejections{0};
inline std::atomic<uint32_t> g_thps_p8_cooperative_terminate_queue_accepts{0};
inline std::atomic<uint32_t> g_thps_p8_cooperative_terminate_executions{0};
inline std::atomic<uint32_t>
    g_thps_p8_cooperative_terminate_terminal_publish_calls{0};
inline thps8::restart_request::PendingTicket
    g_thps_p8_pending_restart_ticket;

inline void ThpsP8OnCooperativeTerminate(int) {
  g_thps_p8_cooperative_terminate = 1;
}
#endif

#if defined(THPS_P8_SDK_UPSTREAM)
class ThpsP8App : public rex::app::TitleApp {
 public:
  ThpsP8App() : rex::app::TitleApp("thps_p8", kPPCImageConfig) {}
#else
class ThpsP8App : public rex::ReXApp {
 public:
  using rex::ReXApp::ReXApp;
#endif

  ~ThpsP8App() override {
    // Also covers setup failure before OnShutdown: the base still owns a live
    // runtime here, so drain callbacks and the writer before base teardown.
    parity_capture_.Stop();
#if defined(THPS_TITLE_STATE_DIAGNOSTICS)
    ThpsP8LogMainLoopLifetimeMilestone(
        thps8::main_loop_lifetime::Milestone::AppDestructorEntered);
    ThpsP8MainLoopLifetimeScopeExit main_loop_lifetime_returning(
        thps8::main_loop_lifetime::Milestone::AppDestructorBodyReturning,
        true);
#endif
#if defined(__linux__)
    REXLOG_INFO("title-state shutdown lifecycle: app_destructor_entered");
    StopRuntimeTerminationWatcher();
    REXLOG_INFO("title-state shutdown lifecycle: app_destructor_returning");
#endif
  }

#if !defined(THPS_P8_SDK_UPSTREAM)
  static std::unique_ptr<rex::ui::WindowedApp> Create(
      rex::ui::WindowedAppContext& ctx) {
    return std::unique_ptr<ThpsP8App>(new ThpsP8App(ctx, "thps_p8",
        PPCImageConfig));
  }
#endif

  // This hook is the first title-owned point after the SDK has initialized its
  // logging sinks. Emit the identity before setup can fail, without relying on
  // a runtime, renderer, game data, or player profile existing yet.
#if !defined(THPS_P8_SDK_UPSTREAM)
  void OnPostInitLogging() override { LogIdentity(); }
  void OnConfigureLogging(rex::LogConfig& config) override {
    if (const auto dir = ThpsP8LogDirFromEnvironment(); !dir.empty()) config.log_dir = dir;
  }
#endif
  // THPS_P8_LOG_DIR: the folder the run's thps_p8_NNN.log goes to, set by thps-p8-run to the player's user-data
  // logs folder. Without it the SDK writes <executable dir>/logs, which an installed copy links to that same folder
  // and which the AppImage's read-only mount cannot hold (no log file at all). Upstream sets it on the title layer, so a
  // log folder from the config file or the command line still wins.
  static std::filesystem::path ThpsP8LogDirFromEnvironment() {
    const char* dir = std::getenv("THPS_P8_LOG_DIR");
    if (!dir || !*dir) return {};
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return std::filesystem::path(dir);
  }
  void LogIdentity() {
#if defined(THPS_TITLE_STATE_DIAGNOSTICS)
    (void)thps8::main_loop_lifetime::ResetCapture();
#endif
    REXLOG_INFO("{}", thps_p8::build_identity_summary());
  }

  // Scripted input playback: --input_json / --input_json_file drive a
  // virtual pad on slot 0 directly inside the process - no OS injection.
  // Recording (--input_record_file) installs second on purpose: its tap nests
  // whatever the script layer built, so a recording captures the scripted pad
  // as well as the real one and a fixture run can be recorded like a human
  // session. Both are inert with their cvars unset.
  // Capture the raw launch authority before ReXGlue substitutes its runtime
  // fallback. An implicit game-data path is never a profile persistence
  // authority.
  void CaptureLaunchAuthority() {
#if defined(THPS_P8_SDK_UPSTREAM)
    // Upstream's app.user_root always has a value ({app.root}/user); explicit means a layer above the default set it
    // (the command line --user_data_root, the config file or the environment), as an empty fork flag meant implicit.
    settings_user_data_root_explicit_ = false;
    if (auto found = REX_SETTINGS().Find("app.user_root"); found && *found != nullptr &&
        (*found)->GetLayer() > rex::SettingLayer::kTitle) {
      settings_user_data_root_ = (*found)->GetText();
      settings_user_data_root_explicit_ = !settings_user_data_root_.empty();
    }
#else
    settings_user_data_root_ =
        REXCVAR_QUERY(std::string, user_data_root);
    settings_user_data_root_explicit_ = !settings_user_data_root_.empty();
#endif
    if (const char* effective = std::getenv(
            "THPS_P8_EFFECTIVE_PERFORMANCE_PRESET")) {
      if (std::string_view(effective) == "true" ||
          std::string_view(effective) == "false") {
        if (!settings_startup_effective_)
          settings_startup_effective_.emplace();
        settings_startup_effective_->emplace(
            "graphics.performance_preset",
            std::string_view(effective) == "true" ? "true" : "false");
      }
    }
    const char* current_window = std::getenv(
        "THPS_P8_CURRENT_RUN_DISPLAY_WINDOW_SIZE");
    const char* current_monitor = std::getenv(
        "THPS_P8_CURRENT_RUN_DISPLAY_MONITOR");
    const char* current_mode = std::getenv(
        "THPS_P8_CURRENT_RUN_DISPLAY_MODE");
    if (current_window && current_monitor && current_mode) {
      thps::settings_authority::Values display_witness;
      const auto add_current_request = [&display_witness](
          std::string_view id, std::string_view raw) {
        if (raw == "default")
          return true;
        const auto normalized =
            thps::setting_schema::NormalizeCurrentLauncherScalar(id, raw);
        if (!normalized || *normalized != raw)
          return false;
        display_witness.emplace(std::string(id), *normalized);
        return true;
      };
      if (add_current_request("display.window_size", current_window) &&
          add_current_request("display.monitor", current_monitor) &&
          add_current_request("display.mode", current_mode)) {
        if (!settings_startup_effective_)
          settings_startup_effective_.emplace();
        settings_startup_effective_->insert(display_witness.begin(),
                                             display_witness.end());
        settings_display_startup_effective_known_ = true;
      }
    }
  }

#if !defined(THPS_P8_SDK_UPSTREAM)
  void OnPreSetup(rex::RuntimeConfig& config) override {
    CaptureLaunchAuthority();
#if defined(THPS_PERF_DIAGNOSTICS) || defined(THPS_NATIVE_REPLACEMENT)
    // The draw-queue probe is the native replacement path's entry point, so it is installed on
    // the native-path option rather than on the diagnostics. A build with every diagnostic off
    // still routes guest output through it, which is what lets the native draw be issued.
    if (REXCVAR_GET(guest_native_draw_queue_probe)) {
      config.native_guest_output_probe = thps::native_draw_queue::OnGuestOutput;
    }
#if defined(THPS_PERF_DIAGNOSTICS)
    else if (REXCVAR_GET(guest_native_output_probe)) {
      config.native_guest_output_probe = ThpsP8NativeGuestOutputProbe;
    }
#endif
#endif
    rexglue_script_input::PollObserver poll_observer;
#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
    if (thps::native_renderer::NativeTitleLiveEnabled()) {
      // The guest-output callback is one slot, and the live renderer and the draw-queue census
      // both want it. Assigning unconditionally let the live join *replace* the census, so with
      // the live path on the queue probe's counters were never printed at all - a census that
      // silently does not run is worse than one that refuses. Chain them instead: the census
      // first, then the live join, and keep the live join's answer.
      //
      // The queue probe only exists under THPS_PERF_DIAGNOSTICS, so the chain does too; without
      // it the name `thps::native_draw_queue` is not declared and referencing it is a compile
      // error, which is how the default build broke the first time this was written.
#if defined(THPS_PERF_DIAGNOSTICS)
      if (REXCVAR_GET(guest_native_draw_queue_probe)) {
        config.native_guest_output_probe =
            [](const rex::graphics::NativeGuestOutputProbeContext& context, void* user) {
              const bool census = thps::native_draw_queue::OnGuestOutput(context, user);
              const bool live = thps::native_renderer::NativeTitleGpuJoin(context, user);
              return census || live;
            };
      } else {
        config.native_guest_output_probe = thps::native_renderer::NativeTitleGpuJoin;
      }
#else
      config.native_guest_output_probe = thps::native_renderer::NativeTitleGpuJoin;
#endif
    }
    if (REXCVAR_GET(retail_ui_gpu_state_probe)) {
      if (config.native_guest_output_probe) {
        REXLOG_WARN("retail-ui-gpu-state: disabled because another output probe is active");
      } else {
        config.native_guest_output_probe = thps8::retail_ui::RetailUiGpuStateProbe;
      }
    }
#else
    // The live GPU join and the retail-UI probe are UI-geometry features by construction: they live in
    // `title_constant_order_bridge.cpp` and the sources beside it, which the build adds to the target
    // only under `THPS_UI_GEOMETRY_DIAGNOSTICS`, and the cvars they read - `native_title_live_takeover`
    // among them - are defined in those same translation units. So a build without that option has no
    // live join to install and nothing to warn about: the request cannot even be expressed, because the
    // cvar does not exist. What the player path needs is the keyed draw replacement, which is installed
    // above on `THPS_NATIVE_REPLACEMENT` and does not depend on any of this.
#endif
#if defined(REX_NATIVE_GUEST_CURRENT_CLEAR_VERSION) && REX_NATIVE_GUEST_CURRENT_CLEAR_VERSION >= 1
    if (thps8::native_render::RetailClearProbeEnabled()) {
      if (config.native_guest_output_probe) {
        REXLOG_WARN("native-retail-clear: disabled because another output probe is active");
      } else {
        config.native_guest_output_probe = thps8::native_render::NativeRetailClearProbe;
        REXLOG_INFO("native-retail-clear: enabled substitute={} "
            "requires=gpu_vertex_payload_probe contract=current_sdk_targets_not_independent_renderer",
            REXCVAR_GET(native_retail_clear_substitute));
      }
    }
#endif
    if (REXCVAR_GET(dev_console)) {
      poll_observer = [] { thps::guest_call::Pump(); };
    }
    rexglue_script_input::Install(config, std::move(poll_observer));
    rexglue_input_record::Install(config);
#ifdef THPS_NATIVE_PRESENTER
    // Whether emulation is in the frame at all is decided here and nowhere else: `gpu_plugin` is
    // resolved by the runtime from the launch configuration, and with no plugin there is nothing
    // else to own the window and the present. Recorded rather than acted on - the window is opened
    // at the frame boundary, once the native path has a frame to present.
    thps::native_presenter::NoteGpuPluginConfigured(!config.gpu_plugin.empty());
#endif
  }
#endif

  // The runtime compiles the per-frame perf-counter CSV writer in
  // (Profiler::Flip() pumps it from the command processor), but nothing in
  // SDK v0.8.0 consumes the --perf_log_csv cvar, so the file is never
  // opened. Wire it here once logging is up.
  // The application's window has just been opened: hand its native handle to the native presenter, which then presents into THIS window instead of opening a second one, and make sure a
  // gamepad works while the window does not have focus (SDL drops joystick events for an unfocused window unless this hint is set).
#if defined(THPS_P8_SDK_UPSTREAM)
  void NoteOpenedWindow() {
    if (REXCVAR_GET(sdl_joystick_background_events)) SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    // The X11 window id (upstream's NativeWindow::window for kX11 holds it as an integer, as the fork's handle did). A Wayland window (SDL's
    // wayland video driver, a desktop Wayland session) is a wl_surface instead and goes to the presenter's Wayland path: handing its pointer
    // over as an X11 id crashes the desktop build (BadWindow, resource id = the pointer's low bits, then SIGSEGV in libX11).
    void* native_window = nullptr;
    bool wayland_window = false, cocoa_window = false;
    if (auto window = GetUI().GetNativeWindow(); window) {
      if (window->type == rex::NativeWindow::Type::kWayland) {
        wayland_window = window->window != nullptr && window->display != nullptr && window->sdl != nullptr;
        thps::native_presenter::NoteAppWaylandWindow(window->display, window->window, window->sdl);
      } else if (window->type == rex::NativeWindow::Type::kX11) {
        native_window = window->window;
      } else if (window->type == rex::NativeWindow::Type::kCocoa) {
        // macOS: the NSWindow and the CAMetalLayer the SDK made on it; NoteAppCocoaWindow sets both (NoteAppWindow below is then not called).
        cocoa_window = window->window != nullptr && window->layer != nullptr;
        if (cocoa_window) thps::native_presenter::NoteAppCocoaWindow(window->window, window->layer);
      }
#if defined(_WIN32)
      // Windows: the SDK's SDL window is an HWND (NativeWindow::window), which the presenter's Win32 path takes as is.
      else if (window->type == rex::NativeWindow::Type::kWin32) {
        native_window = window->window;
      }
#endif
#if defined(__linux__)
      // The project mark on the game's own window: the titlebar and task bar icon of a launch straight onto a desktop
      // compositor where no desktop entry claims the window (inside a gamescope the nested window is gamescope's, and
      // thps-p8-run names the entry instead). The launcher's 64 px BMP beside the executable; best effort.
      if (window->sdl != nullptr) {
        if (const char* base = SDL_GetBasePath()) {
          if (SDL_Surface* icon = SDL_LoadBMP((std::string(base) + "assets/ui/icon.bmp").c_str())) {
            SDL_SetWindowIcon(static_cast<SDL_Window*>(window->sdl), icon);
            SDL_DestroySurface(icon);
          }
        }
      }
#endif
    }
#else
  void OnOpened(rex::ui::UISetupEvent& event) override {
    rex::ReXApp::OnOpened(event);
    if (REXCVAR_GET(sdl_joystick_background_events)) SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    void* native_window = window() != nullptr ? window()->GetNativeWindowHandle() : nullptr;
    const bool wayland_window = false;
#endif
    {
      // One line of evidence about what SDL reports for this window, so a null handle is explained rather than guessed at.
      const char* driver = SDL_GetCurrentVideoDriver();
      SDL_Window* sdl_window = SDL_GetKeyboardFocus();
      const Sint64 x11_window = sdl_window ? SDL_GetNumberProperty(SDL_GetWindowProperties(sdl_window), SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0) : 0;
      REXLOG_INFO("native presenter: window look-up: sdk_handle={:X} driver={} sdl_keyboard_focus={} x11_property={:X}", reinterpret_cast<std::uintptr_t>(native_window),
                  driver ? driver : "(none)", static_cast<const void*>(sdl_window), static_cast<std::uintptr_t>(x11_window));
    }
#if defined(THPS_P8_SDK_UPSTREAM)
    if (!cocoa_window) thps::native_presenter::NoteAppWindow(native_window);
    if (native_window == nullptr && !wayland_window && !cocoa_window) {
#else
    thps::native_presenter::NoteAppWindow(native_window);
    if (native_window == nullptr && !wayland_window) {
#endif
      REXLOG_WARN("native presenter: the SDK window has no native handle on this platform/driver; the presenter would open a window of its own");
    }
  }

#if !defined(THPS_P8_SDK_UPSTREAM)
  void OnPostSetup() override { PostSetup(); }
#endif
  void PostSetup() {
    ConfigureNativeExit();
    const std::string backend_gpu_record =
        REXCVAR_QUERY(std::string, thps_backend_gpu_record);
    // With no GPU plugin there is no graphics system at all - that is the zero-emulation
    // configuration, not a failure - and the record below is a diagnostic with nothing to publish in
    // it. This used to dereference the system unconditionally, which is why the title stopped dead
    // right after setup in that configuration: it was a null dereference, and it looked like a hang
    // because it happened before anything had been logged about the scene.
#if defined(THPS_P8_SDK_UPSTREAM)
    // No graphics system on the product (no driver); the record has nothing to publish, as on the fork's product.
    const std::optional<thps::runtime_graphics::Snapshot> graphics;
#else
    auto* graphics_system = runtime()->graphics_system();
    const auto graphics =
        graphics_system ? ThpsP8CaptureActiveVulkanGraphics(graphics_system->provider())
                        : std::nullopt;
#endif
    if (!backend_gpu_record.empty() && graphics &&
        !thps::runtime_graphics::Publish(backend_gpu_record, *graphics)) {
      REXLOG_WARN("thp8-support: graphics setup publish unavailable");
    }
    // After registration, so GetFunction can find what it is replacing.
    thps::spin::Install(runtime());
    // timer_queue_blocking_wait (SDK patch 0027) never took effect here: the TimerQueue thread starts at static
    // initialisation, before the command line is parsed, and enters its spin wait with an empty queue and no deadline. The
    // strategy is chosen per wait call, and the native build queues no guest timer, so that first call spins for the whole
    // session. One no-op timer due now returns it from
    // that call; its next wait reads the cvar and blocks. Nothing else changes: the flag's default (false) keeps the spin.
#if !defined(THPS_P8_SDK_UPSTREAM)
    if (REXCVAR_GET(timer_queue_blocking_wait)) {
      rex::thread::QueueTimerOnce([](void*) {}, nullptr, rex::thread::TimerQueueWaitItem::clock::now());
      REXLOG_INFO("timer queue: blocking wait (kicked the dispatch thread out of its start-up spin)");
    }
#endif
    settings_current_run_present_letterbox_ =
        thps8::hooks::ReadLinkedHostOutputFit();

    const auto title_bridge_mode = thps8::hooks::SelectTitleBridgeMode(
#if defined(THPS_TITLE_STATE_DIAGNOSTICS)
        true, REXCVAR_GET(title_state_probe));
#else
        false, false);
#endif
    const bool title_diagnostics =
        title_bridge_mode == thps8::hooks::TitleBridgeMode::Diagnostic;
    {
      if (settings_user_data_root_explicit_) {
        settings_authority_ =
            std::make_unique<thps::settings_authority::Authority>(
                std::filesystem::path(settings_user_data_root_) / "config" /
                "settings.toml", thps::settings_authority::Capabilities{},
                thps::settings_authority::Loader{},
                thps::settings_authority::Saver{},
                thps::settings_authority::Resetter{},
                thps::settings_authority::Restorer{},
                thps::settings_authority::TransactionFactory{},
                settings_startup_effective_);
        const auto loaded = settings_authority_->Reload();
        if (loaded.loaded) {
          settings_menu_session_ =
              std::make_unique<thps::SettingsMenuSession>();
          REXLOG_INFO(
              "thp8-settings-menu: authority ready root={} revision={}",
              settings_user_data_root_, loaded.snapshot.revision);
        } else {
          REXLOG_WARN(
              "thp8-settings-menu: authority unavailable root={} diagnostics={}",
              settings_user_data_root_, loaded.diagnostics.size());
          settings_authority_.reset();
        }
      } else {
        REXLOG_WARN(
            "thp8-settings-menu: disabled without explicit user_data_root");
      }
      std::optional<thps8::hooks::trace::TraceIdentity> trace_identity;
      if (title_diagnostics) {
        trace_identity.emplace(
            std::string(thps_p8::build_identity().qualification), "2CB96AE4",
            "deck-title-state-boundary-v1");
      }
      title_state_hooks_ = std::make_unique<thps8::hooks::TitleStateHooks>(
          thps8::hooks::MakeFunctionTableOps(runtime()->function_dispatcher()),
          nullptr, nullptr,
          std::move(trace_identity),
#if defined(THPS_TITLE_STATE_DIAGNOSTICS)
          title_diagnostics ? &ThpsP8LogTitleStateTrace : nullptr, nullptr,
          title_diagnostics, nullptr, nullptr,
          title_diagnostics ? &ThpsP8ObserveTerminalTitleStateSinkReturned
                            : nullptr,
#else
          nullptr, nullptr, false, nullptr, nullptr, nullptr,
#endif
          nullptr, nullptr,
          nullptr, &thps8::hooks::CallLinkedGuestPredicate, nullptr,
          thps8::hooks::LevelLaunchTraceCallbacks{},
          thps8::hooks::LevelLaunchFollowupTraceCallbacks{},
          thps8::hooks::LevelLaunchCoreTraceCallbacks{},
          &thps8::hooks::CallLinkedRecompUiSeed, nullptr,
          thps8::hooks::SettingsMenuCallbacks{
              this, &ThpsP8App::BeginSettingsMenu,
              &ThpsP8App::ToggleSettingsPerformance,
              &ThpsP8App::RequestSettingsBack,
              &ThpsP8App::ResolveSettingsBack,
              &ThpsP8App::CancelSettingsMenu,
              &ThpsP8App::ResolveSettingsRestart,
              &ThpsP8App::ReviewSettingsRestartBack,
              &ThpsP8App::ResolveSettingsApplyRecovery,
              &ThpsP8App::CycleSettingsWindowSize,
              &ThpsP8App::CycleSettingsMonitor,
              &ThpsP8App::CycleSettingsFullscreen,
              &ThpsP8App::SettingsDisplayCatalog,
              &ThpsP8App::AttachSettingsRumble,
              &ThpsP8App::RecordSettingsRumble,
              &ThpsP8App::SettingsRumbleRestoreTarget,
              &ThpsP8App::ResolveSettingsBackWithRumble,
              &ThpsP8App::CancelSettingsMenuWithRumble,
              &ThpsP8App::AttachSettingsOutputGain,
              &ThpsP8App::RecordSettingsOutputGain,
              &ThpsP8App::SettingsOutputGainRestoreTarget,
              &ThpsP8App::ResolveSettingsBackWithPreviews,
              &ThpsP8App::CancelSettingsMenuWithPreviews,
              &ThpsP8App::SettingsOpenProfilesAvailable,
              &ThpsP8App::RequestSettingsOpenProfiles,
              &ThpsP8App::AttachSettingsSubtitles,
              &ThpsP8App::RecordSettingsSubtitles,
              &ThpsP8App::SettingsSubtitlesRestoreTarget,
              &ThpsP8App::AttachSettingsTrickString,
              &ThpsP8App::RecordSettingsTrickString,
              &ThpsP8App::SettingsTrickStringRestoreTarget,
              &ThpsP8App::ResolveSettingsBackWithAllPreviews,
              &ThpsP8App::CancelSettingsMenuWithAllPreviews,
              &ThpsP8App::CycleSettingsOutputFit,
              &ThpsP8App::AttachSettingsBrightness,
              &ThpsP8App::RecordSettingsBrightness,
              &ThpsP8App::MarkSettingsBrightnessRestoreRequired,
              &ThpsP8App::SettingsBrightnessRestoreTarget,
              &ThpsP8App::ReadObservedOutput,
              &ThpsP8App::PresentObservedOutput},
          &thps8::hooks::CallLinkedGuestScript, nullptr,
          &thps8::hooks::CallLinkedGuestRumble, nullptr,
          &thps8::hooks::CallLinkedHostOutputGain, nullptr,
          &thps8::hooks::CallLinkedGuestSubtitles, nullptr,
          &thps8::hooks::CallLinkedGuestTrickString, nullptr,
          &thps8::hooks::CallLinkedGuestBrightness, nullptr);
      const auto status = thps8::hooks::InstallLinkedTitleStateOverride(
          *title_state_hooks_, title_diagnostics);
      if (status == thps8::hooks::InstallStatus::Installed) {
        REXLOG_INFO(
            "title-state hook: installed boundary=frame_delta_update "
            "predicate=stable-direct-read dispatcher_wrapper={}",
            title_diagnostics ? "collector_destructor_dispatch" : "none");
        if (!REXCVAR_GET(thp8_ui_seed)) {
          REXLOG_INFO("thp8-seed: recomp_ui_seed not loaded (thp8_ui_seed off: settings live in the launcher)");
        } else {
          const auto seed = title_state_hooks_->EnqueueRecompUiSeed(
              runtime()->game_data_root(),
#if defined(THPS_TITLE_STATE_DIAGNOSTICS)
              title_diagnostics && REXCVAR_GET(title_state_seed_load_only)
                  ? thps8::thp8_seed_guest::PackageId::RecompUiSeedLoadOnly
                  : thps8::thp8_seed_guest::PackageId::RecompUiSeed);
#else
              thps8::thp8_seed_guest::PackageId::RecompUiSeed);
#endif
          if (seed.preflight.accepted) {
            REXLOG_INFO(
                "thp8-seed: fixed package preflight accepted "
                "deferred_until_boundary={} admission={}",
                seed.deferred_until_boundary,
                static_cast<unsigned>(seed.admission.status));
          } else {
            REXLOG_INFO("thp8-seed: fixed package inactive preflight={}",
                        static_cast<unsigned>(seed.preflight.failure));
          }
        }
      } else {
        REXLOG_ERROR(
            "title-state hook: install refused status={} status_code={} "
            "product_bridge={} indirect_address={:08X}",
            thps8::hooks::InstallStatusName(status),
            static_cast<unsigned>(status),
            !title_diagnostics,
            thps8::hooks::kCollectorDestructorAddress);
        title_state_hooks_.reset();
      }
    }

#ifdef __linux__
    // Let same-user tools (gdb PC sampler) attach under yama ptrace_scope=1.
    prctl(PR_SET_PTRACER, (unsigned long)-1, 0, 0, 0);
    StartRuntimeTerminationWatcher();
    // From here a library's exit() (libX11 when the display goes away: Desktop Mode's nested gamescope window closed)
    // must not run the static destructors under the running title. unplanned_exit_guard.h.
    ArmUnplannedExitGuard();
#endif
    std::string csv_path = REXCVAR_QUERY(std::string, perf_log_csv);
    if (!csv_path.empty()) {
      rex::perf::SetCsvLogPath(csv_path);
      // Anchor the two clocks to each other. frames.csv carries no timestamp
      // column - its only time axis is the row index, and integrating
      // frame_time_us gives seconds from the FIRST FLIP, not from launch.
      // Input marks are on the input timebase. Neither can be converted to the
      // other without a common point, and this line is it: the input-clock
      // reading at the moment the CSV was armed, which is before any row
      // exists. phase_report.py reads it as the lower bound on row 0.
      REXLOG_INFO("perf: csv armed at input t={}ms -> {}",
                  rexglue_script_input::NowMs(), csv_path);
    }
    // Guest-output parity captures and scheduled residency toggles. Idle
    // unless frame/toggle/publication capture is enabled or F10 is pressed:
    // no thread, no polling, no guest memory reads.
    parity_capture_.Start(runtime());
#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
    // The published-output cohort lookup lives in the capture bridge, which a player build does not
    // compile. It is capture machinery, not the native draw path: without the diagnostics there is no
    // cohort to select, so the callback is simply not installed.
    parity_capture_.EnablePublishedOutputCapture([](uint64_t serial) {
      return thps::native_renderer::NativeTitleOutputCaptureCohort(serial);
    });
#endif
    InstallMarkScreenshots();

    // The developer console layer. Entirely inert unless --dev_console is set:
    // no guest function is hooked, no launch command runs, and the run is
    // byte-identical to one built without these headers. That is the rule for
    // anything that can touch guest behaviour in this project, and it keeps
    // existing performance measurements valid across this change.
    if (REXCVAR_GET(dev_console)) {
      thps::probe::SetRuntime(runtime());
      // OnPreSetup appended a disconnected driver to the title's input system.
      // Enabling the queue here lets that known guest input thread drain jobs.
      thps::guest_call::Install();
      thps::cheats::Install();
      // Readiness is observed, never inferred from a scheduled 'gameplay'
      // mark. Guest object queries remain on the existing input-thread pump.
      struct FixtureReadiness {
        std::atomic<bool> pending{false};
        std::atomic<bool> skater{false};
        std::atomic<uint64_t> sampled_frame{0};
        std::atomic<bool> menu_ready{false};
        std::atomic<unsigned> menu_kind{~0u};
        std::atomic<uint64_t> menu_sampled_frame{0};
      };
      auto fixture = std::make_shared<FixtureReadiness>();
      rexglue_script_input::SetConditionObserver(
          [this, fixture](std::string_view condition) {
            if (!title_state_hooks_) return false;
            const auto frontend = title_state_hooks_->CachedInFrontend();
            const auto snapshot = title_state_hooks_->CurrentSnapshot();
            if (condition == "frontend") {
              if (!frontend || !*frontend || !snapshot ||
                  snapshot->phase != thps8::state::TitlePhase::Frontend)
                return false;
              thps::cheats::GlobalSymbol symbol;
              return thps::cheats::ResolveGlobalSymbol(
                         thps::probe::Checksum("ui_enter_freeskate"), symbol) &&
                     symbol.value != 0;
            }
#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
            using thps8::retail_ui::CaptureMenu;
            std::optional<CaptureMenu> menu;
            if (condition == "intro") menu = CaptureMenu::Intro;
            else if (condition == "intro_movie") menu = CaptureMenu::IntroMovie;
            else if (condition == "mainmenu") menu = CaptureMenu::MainMenu;
            else if (condition == "selectskater") menu = CaptureMenu::SelectSkater;
            else if (condition == "freeskateready") menu = CaptureMenu::FreeSkateReady;
            if (menu) {
              if (!frontend || !*frontend || !snapshot ||
                  snapshot->phase != thps8::state::TitlePhase::Frontend)
                return false;
              const auto frame = thps::guest_call::frames();
              const auto kind = static_cast<unsigned>(*menu);
              if ((fixture->menu_sampled_frame.load(std::memory_order_acquire) != frame ||
                   fixture->menu_kind.load(std::memory_order_acquire) != kind) &&
                  !fixture->pending.exchange(true, std::memory_order_acq_rel)) {
                thps::guest_call::Post([fixture, frame, kind, menu = *menu] {
                  // All bounded registry/focus reads run on the existing guest
                  // pump, not the host input observer. Natural first-boot UI
                  // creation can return before the real menu exists.
                  bool ready = thps8::retail_ui::CaptureMenuReady(menu);
                  if (menu == CaptureMenu::Intro || menu == CaptureMenu::IntroMovie)
                    ready = ready || thps8::retail_ui::CaptureMenuReady(
                                         CaptureMenu::MainMenu);
                  fixture->menu_ready.store(ready, std::memory_order_release);
                  fixture->menu_kind.store(kind, std::memory_order_release);
                  fixture->menu_sampled_frame.store(frame, std::memory_order_release);
                  fixture->pending.store(false, std::memory_order_release);
                });
              }
              const auto sampled =
                  fixture->menu_sampled_frame.load(std::memory_order_acquire);
              return fixture->menu_kind.load(std::memory_order_acquire) == kind &&
                     sampled <= frame && frame - sampled <= 2 &&
                     fixture->menu_ready.load(std::memory_order_acquire);
            }
            if (condition == "pose_ready")
              return thps::native_renderer::NativeCapturePoseReady();
            if (condition != "skater" || !frontend || *frontend ||
                !snapshot || snapshot->phase == thps8::state::TitlePhase::Loading ||
                !thps::native_renderer::NativeCaptureSceneReady()) {
              fixture->skater.store(false, std::memory_order_release);
              return false;
            }
            const auto frame = thps::guest_call::frames();
            if (fixture->sampled_frame.load(std::memory_order_acquire) != frame &&
                !fixture->pending.exchange(true, std::memory_order_acq_rel)) {
              thps::guest_call::Post([fixture, frame] {
                uint32_t skater = 0;
                thps::cheats::Position position;
                const bool ready = thps::cheats::GetLocalSkaterOnGuestThread(skater) &&
                    thps::cheats::ReadPosition(skater, position) &&
                    std::isfinite(position.x) && std::isfinite(position.y) &&
                    std::isfinite(position.z);
                fixture->skater.store(ready, std::memory_order_release);
                fixture->sampled_frame.store(frame, std::memory_order_release);
                fixture->pending.store(false, std::memory_order_release);
              });
            }
            const auto sampled = fixture->sampled_frame.load(std::memory_order_acquire);
            return sampled <= frame && frame - sampled <= 2 &&
                   fixture->skater.load(std::memory_order_acquire);
#else
            return false;
#endif
          });
      // Fixture commands use the exact same parser and dispatcher as typed,
      // --exec and +argument commands. The callback runs on an input-polling
      // guest thread, but ExecuteLine only performs bounded host work and all
      // guest calls still go through the input-poll pump.
      rexglue_script_input::SetCommandObserver(
          [](size_t, const std::string& command, int64_t) {
#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
            if (rexglue_script_input::GetStatus().sequence_mode &&
                command.starts_with("cheat_warp_pose ")) {
              float x=0, y=0, z=0;
              if (std::sscanf(command.c_str(), "cheat_warp_pose %f %f %f", &x, &y, &z) == 3)
                thps::native_renderer::ResetNativeCapturePose(x, y, z);
            }
#endif
            thps::dev_console::ExecuteLine(command);
          });
      if (REXCVAR_GET(cheat_skip_intro)) thps::cheats::StartIntroSkipWatch();
      // Ordered after the pump so a `+wait`-bearing launch line has something
      // to defer onto.
      thps::dev_console::RunLaunchCommands();
      thps::dev_console::RunStartupExec();
    }
  }

  // Runs during SetupPresentation, before the runtime exists - registration
  // only; the bind callback resolves the presenter when it actually fires.
#if !defined(THPS_P8_SDK_UPSTREAM)
  void OnCreateDialogs(rex::ui::ImGuiDrawer* drawer) override {
    // Resolved once here (binds are registered once): with thps_dev_surfaces off no dev key exists.
    const bool dev_surfaces = REXCVAR_GET(thps_dev_surfaces);
    if (dev_surfaces) {
      parity_capture_.RegisterBinds();
      RegisterNativeResidencyBind();
      RegisterInputMarkBind();
    }
    // Corner readout of the draw path the frames on screen are actually
    // taking. Creates no dialog - and so leaves the ImGui drawer detached and
    // the frame untouched - unless this run starts in native mode, is a
    // scheduled-toggle run, or someone presses F5. See native_indicator.h.
    native_indicator::Attach(drawer, &app_context());
    // F1: the run's own readout - perf counters, replay marks, recording
    // state, draw path. Registers the key and nothing else; no dialog exists
    // and no UI repaint happens until someone presses it, which is what keeps
    // a measured run identical to one built without this header.
    if (dev_surfaces) debug_panel::Attach(drawer, &app_context());
    // Keeps console typing out of the guest pad. The SDK's own suppression
    // keys off WantCaptureMouse, so without this every character typed into
    // the console also drives the skater - see console_input_guard.h.
    if (REXCVAR_GET(dev_console)) thps::console_guard::Attach(window(), drawer);
  }
#endif

#if !defined(THPS_P8_SDK_UPSTREAM)
  void OnShutdown() override { Teardown(); }
#endif
  // The fork SDK calls this as OnShutdown while Runtime and its dispatcher are alive; on the upstream SDK OnRun calls
  // it after the run loop ends and before TitleApp::OnStop unloads the title (OnShutdown runs after the unload there).
  void Teardown() {
#if defined(THPS_P8_SDK_UPSTREAM) && defined(THPS_NATIVE_REPLACEMENT)
    thps::native_scene_draw::QuiesceFirstViewSeed();   // a shutdown that skipped OnTitleExit (idempotent)
#endif
    // Drain the post-publication producer before withdrawing title hooks or
    // stopping the parity queue. The SDK setter waits for an active callback.
    parity_capture_.DisablePublishedOutputCapture();
#if defined(THPS_TITLE_STATE_DIAGNOSTICS)
    ThpsP8LogMainLoopLifetimeMilestone(
        thps8::main_loop_lifetime::Milestone::OnShutdownEntered);
    ThpsP8MainLoopLifetimeScopeExit main_loop_lifetime_returning(
        thps8::main_loop_lifetime::Milestone::OnShutdownReturned);
    REXLOG_INFO("title-state shutdown lifecycle: on_shutdown_entered");
#endif
#if defined(__linux__)
    // Publishes cancellation and withdraws both capture-free callback targets
    // before hook teardown begins. This hook and the deferred callback execute
    // serially on the UI thread, so an Executed callback finishes first.
    StopRuntimeTerminationWatcher();
#endif
    // The SDK invokes this while Runtime and its dispatcher are still alive.
    // Seal/join diagnostic producers before atomically restoring the linked
    // indirect slot. A guest reader that acquired the wrapper just before the
    // exchange may still enter it afterward, so retain the owner and retail
    // fallback until SDK-owned guest execution objects are gone.
    if (title_state_hooks_ &&
        !title_state_hooks_->RestoreLinkedDispatcherSlots()) {
      REXLOG_ERROR("title-state hook: linked dispatcher restore refused");
    }
    // Restore seals and drains admitted guest producers first, so cancellation
    // cannot race a post-retail toggle or its presentation callback.
    if (title_state_hooks_) {
      title_state_hooks_->CancelSettingsMenu();
    }
    // First, because the observer holds `this` and fires from guest threads
    // that are still polling: clearing it is what makes the teardown below
    // safe. Everything after this point can assume no new capture is queued.
    rexglue_script_input::SetMarkObserver({});
    rexglue_script_input::SetCommandObserver({});
    rexglue_script_input::SetConditionObserver({});
    // Ordered: the indicator's dialog has to be gone before ReXApp destroys
    // the drawer it registered itself with, which happens after this returns.
#if !defined(THPS_P8_SDK_UPSTREAM)
    thps::console_guard::Detach();
    native_indicator::Detach();
    debug_panel::Detach();
    rex::ui::UnregisterBind(kNativeResidencyBind);
    rex::ui::UnregisterBind(kInputMarkBind);
#endif
    parity_capture_.Stop();
#if defined(THPS_TITLE_STATE_DIAGNOSTICS)
    REXLOG_INFO("title-state shutdown lifecycle: on_shutdown_returning");
#endif
  }

#if !defined(THPS_P8_SDK_UPSTREAM)
  void OnGuestThreadExit(rex::system::XThread* thread) override {
    // This hook follows the SDK module waiter's main-thread wait. Keep the
    // two milestones independent of optional title-state diagnostics so a
    // missing final "Execution complete" can be localized without guessing.
    try { REXLOG_INFO("title-state shutdown lifecycle: guest_exit_hook_entered"); }
    catch (...) {}
    if (title_state_hooks_) {
#if defined(THPS_TITLE_STATE_DIAGNOSTICS)
      if (title_state_hooks_->IsLatchedBoundaryOwner(
              reinterpret_cast<std::uintptr_t>(thread))) {
        ThpsP8LogMainLoopLifetimeMilestone(
            thps8::main_loop_lifetime::Milestone::BoundaryOwnerGuestExit);
      }
#endif
      title_state_hooks_->GuestThreadExited(thread);
    }
    try { REXLOG_INFO("title-state shutdown lifecycle: guest_exit_hook_returned"); }
    catch (...) {}
  }

  // Player launches still require owned media before runtime construction.
  // New-SDK explicit strict profile preparation may defer this check: it
  // exports device/settings metadata and exits before loading any guest XEX.
  // This early hook precedes SDK config loading and mode validation, so final
  // permission to omit media is checked again at the post-binding hook below.
  // This is not a general-purpose switch to ignore the player's dump gate.
  void OnConfigurePaths(rex::PathConfig& paths) override {
#if __has_include(<rex/system/shader_profile_exit.h>)
    if (REXCVAR_GET(gpu_shader_profile_only) &&
        REXCVAR_GET(gpu_shader_pack_strict)) {
      profile_only_media_gate_deferred_ = true;
      return;
    }
#endif
    dump_gate::Enforce(paths.game_data_root);
  }

#if __has_include(<rex/system/shader_profile_exit.h>)
  std::optional<rex::PathConfig> OnFinalizePaths(
      const rex::PathConfig& defaults,
      std::function<void(rex::PathConfig)> resume) override {
    (void)resume;
    // The SDK reaches this hook only after latching resolved init settings and
    // binding a strict lifecycle whose immutable profile-only mode matches.
    // If config resolution changed the early request, restore the player gate.
    if (profile_only_media_gate_deferred_ &&
        !(REXCVAR_GET(gpu_shader_profile_only) &&
          REXCVAR_GET(gpu_shader_pack_strict))) {
      dump_gate::Enforce(defaults.game_data_root);
    }
    return defaults;
  }
#endif
#endif  // !THPS_P8_SDK_UPSTREAM (OnGuestThreadExit, OnConfigurePaths, OnFinalizePaths)

#if defined(THPS_P8_SDK_UPSTREAM)
  // ---------------------------------------------------------------- upstream SDK lifecycle (merge doc 7.6.2)
  // fork ReXApp hook           -> here
  // OnPostInitLogging          -> OnConfigure (first)
  // OnPreSetup(RuntimeConfig&) -> OnConfigure (settings shim, input driver), OnInit (launch authority, presenter note)
  // OnConfigurePaths           -> OnInit (dump gate on title.game_root, before TitleRuntime::Load)
  // OnOpened                   -> OnInit (the window is open there)
  // OnPostSetup                -> OnTitleLaunch (after TitleRuntime::Load, before the guest starts)
  // OnShutdown                 -> OnRun's tail (before OnStop unloads the title)
  // OnGuestThreadExit          -> OnTitleExit (the title's main thread returned)
  // OnCreateDialogs            -> none (dev surfaces not ported; warned)

  rex::AppSysRequirements GetRequirements() const override {
    // The native product: no graphics driver (the native presenter owns the window's surface), audio, input, a window.
    // --thps_check_launch_args needs none of them.
    rex::AppSysRequirements needs;
    needs.graphics_family = rex::GraphicsFamily::kNone;
    needs.audio = !check_launch_args_;
    needs.input = !check_launch_args_;
    needs.ui = !check_launch_args_;
    return needs;
  }

  // --thps_check_launch_args: the parse-only check of a launch line. Every flag on the command line is applied as on a
  // real launch (the game's flags, the SDK's, the inert driver-scoped ones), then the app shuts down before the title
  // loads: no driver starts, no window opens, no guest code runs. Exit status 0 = every flag accepted; 1 = the SDK's
  // "unknown setting '<name>' from CommandLine" error names the rejected ones.
  std::span<const rex::CLIAction> GetActions() const override {
    static constexpr rex::CLIAction kActions[] = {REX_CLI_ACTION(
        thps_check_launch_args,
        "Apply the command line and exit: 0 when every flag is accepted, 1 naming the unknown ones (no title, no window)")};
    return kActions;
  }

  rex::Result<void> OnAction(const rex::CLIActionHit& hit) override {
    if (hit.action.name != "thps_check_launch_args") return rex::Ok();
    check_launch_args_ = true;
    for (const auto& [name, value] : {std::pair<const char*, const char*>{"ui.driver", "none"},
                                      {"apu.driver", "none"},
                                      {"hid.drivers", ""}}) {
      if (auto set = REX_SETTINGS().SetText(rex::SettingLayer::kTitle, name, value); !set)
        REXLOG_WARN("launch-args check: {} not set: {}", name, set.error().GetDescription());
    }
    return rex::Ok();
  }

  void OnRegisterModules(std::vector<rex::IModule*>& modules) override {
    modules.push_back(&thps::upstream_input::Module());
  }

  rex::Result<void> OnConfigure(rex::SettingsRegistry& settings) override {
    LogIdentity();
    // The game's flags as thps_p8.<name> settings with their flat names (compat/rexglue-upstream/cvar_shim.cpp),
    // before the config file, environment and command line apply.
    if (!rex::cvar::AttachToSettings(settings))
      return rex::Err(rex::ErrorCategory::kConfig, "the game's settings did not register");
    // The scripted pad / dev console observer driver first, then SDL's pads (upstream_input_drivers.h).
    if (auto set = settings.SetText(rex::SettingLayer::kTitle, "hid.drivers",
                                    std::string(thps::upstream_input::kScriptDriverName) + ",sdl3");
        !set) {
      REXLOG_WARN("thps_p8: hid.drivers not set: {}", set.error().GetDescription());
    }
    // No graphics driver: the native presenter owns the window and the present (the fork's empty gpu_plugin). The
    // requirements already ask for graphics family none, which starts no driver; gpu.driver=none also makes the
    // driver name say so, so the window opens without SDL's Vulkan flag as the fork's did (ui_system.cpp sets it only
    // for a "vulkan" driver name). The rexgpu module itself stays loaded: the app refuses to start without its
    // graphics system, which with no driver runs no thread and does no work.
    if (auto set = settings.SetText(rex::SettingLayer::kTitle, "gpu.driver", "none"); !set) {
      REXLOG_WARN("thps_p8: gpu.driver not set: {}", set.error().GetDescription());
    }
    if (const auto dir = ThpsP8LogDirFromEnvironment(); !dir.empty()) {
      if (auto set = settings.SetText(rex::SettingLayer::kTitle, "app.log_root", dir.string()); !set)
        REXLOG_WARN("thps_p8: app.log_root not set: {}", set.error().GetDescription());
    }
    // The fork's log line, "[YYYY-MM-DD HH:MM:SS.mmm] [level] [logger] [tNNN] msg", so log-reading tools
    // read an upstream run.log without conversion. Title layer: a config file or --log.pattern still overrides.
    // Applied with the other startup-only log settings after OnConfigure (App::Init -> ApplySettled, before the file opens).
    if (auto set = settings.SetText(rex::SettingLayer::kTitle, "log.pattern", "[%Y-%m-%d %H:%M:%S.%e] [%l] [%n] [%j] %v"); !set) {
      REXLOG_WARN("thps_p8: log.pattern not set: {}", set.error().GetDescription());
    }
    // The SDK's developer overlays (F3 debug, Backtick console, F4 settings, F7 achievements) get no key before any window
    // opens; OnInit gives the keys back with --thps_dev_surfaces=true (dev_overlay_keys.h).
    (void)thps::dev_overlay_keys::Apply(false, [&settings](std::string_view name, std::string_view chord) {
      if (auto set = settings.SetText(rex::SettingLayer::kTitle, name, chord); !set) {
        REXLOG_WARN("thps_p8: {} not set: {}", name, set.error().GetDescription());
        return false;
      }
      return true;
    });
    thps::upstream_input::SetPollObserverSource([]() -> rexglue_script_input::PollObserver {
      if (REXCVAR_GET(dev_console)) return [] { thps::guest_call::Pump(); };
      return {};
    });
    return rex::Ok();
  }

  rex::Result<void> OnInit() override {
    // Driver-scoped launch flags no loaded driver owns (no graphics driver on the product) parse as inert settings,
    // so they do not end startup as unknown (cvar_shim.cpp).
    (void)rex::cvar::RegisterMissingDriverSettings(REX_SETTINGS());
    {
      // The product shape, one line a gate can grep: no graphics driver, so the GPU block goes to the game's recipient
      // when the title registers its interrupt (native_runtime_core.cpp, AttachGpuMmio).
      rex::gpu::IGraphicsSystem& graphics = GetGraphics();
      const bool driver = graphics.HasDriver();
      thps::native_runtime::NoteGraphicsDriver(driver);
      if (driver)
        REXLOG_WARN("graphics: driver '{}' is running - not the product shape (the native presenter expects none)",
                    graphics.GetDriverName());
      else
        REXLOG_INFO("graphics: no graphics driver (gpu.driver={}, graphics family none); the native presenter owns the "
                    "window and the game's GPU MMIO recipient takes the GPU block",
                    graphics.GetDriverName());
    }
    if (check_launch_args_) {
      // The SDK reports unknown command-line settings right after OnInit; LaunchTitle then does nothing.
      REXLOG_INFO("launch-args check: command line applied; the SDK reports any unknown flag next");
      rex::app::RequestShutdown(0);
      return rex::Ok();
    }
    CaptureLaunchAuthority();
    rexglue_input_record::ReportUnavailableIfRequested();
    // Player launches still require owned media before the title loads (the fork's OnConfigurePaths).
    dump_gate::Enforce(GetTitleRuntime().GetTitlePaths().game_root.Get());
#ifdef THPS_NATIVE_PRESENTER
    // No graphics driver: the native presenter owns the window and the present (the fork's empty gpu_plugin).
    thps::native_presenter::NoteGpuPluginConfigured(false);
#endif
    NoteOpenedWindow();
    if (REXCVAR_GET(thps_dev_surfaces)) {
      const int restored = thps::dev_overlay_keys::Apply(true, [](std::string_view name, std::string_view chord) {
        if (auto set = REX_SETTINGS().SetText(rex::SettingLayer::kTitle, name, chord); !set) {
          REXLOG_WARN("thps_dev_surfaces: {} not set: {}", name, set.error().GetDescription());
          return false;
        }
        return true;
      });
      REXLOG_INFO("thps_dev_surfaces: {} SDK overlay keys bound (F3 debug, Backtick console, F4 settings, F7 achievements)",
                  restored);
    } else {
      REXLOG_INFO("developer overlay keys: off");
    }
    if (REXCVAR_GET(thps_dev_surfaces))
      REXLOG_WARN("thps_dev_surfaces: the F1 panel, F5/F9/F10 binds and the indicator are not available on the upstream "
                  "SDK generation; the SELECT+LB report pack and the console command path are");
    return rex::Ok();
  }

  rex::Result<void> OnTitleLaunch(rex::kernel::TitleRuntime& title) override {
    rex::Runtime::Bind(&title);
    PostSetup();
    title_launched_ = true;
    return rex::Ok();
  }

  // Shutdown, before the SDK unloads the title runtime (TitleApp::OnStop -> Unload, ahead of OnShutdown). Detached host threads of the
  // native renderer read guest memory (the seed residency poll, the texture preconvert's source hashes, ...); Unload unmaps it under them,
  // and every exit of the ported build faulted (a crash dialog on a player's quit). The
  // fork never unmapped guest memory before the process ended, so the process ends here, as it effectively did there: logs and the
  // measurement files flushed, then _Exit - the kernel takes the mappings, the threads, the Vulkan device and the window. Nothing is
  // persisted later in the SDK's teardown (settings are not written back; the pipeline cache saves as it goes). A launch that never
  // started the title keeps the SDK's ordinary teardown.
  void OnTitleStopping(int exit_code) override {
    if (!title_launched_) return;
    try { REXLOG_INFO("title-state shutdown lifecycle: process_exit_before_unload code={}", exit_code); }
    catch (...) {}
#if defined(THPS_NATIVE_REPLACEMENT)
    thps::native_scene_draw::QuiesceFirstViewSeed();
#endif
    thps::async_io::Writer::Get().DrainAndGoSynchronous();
    REX_LOGGER().Flush();
    std::fflush(nullptr);
    std::_Exit(exit_code);
  }
  bool title_launched_ = false;

  void OnTitleExit(rex::kernel::TitleExitReason reason) override {
    // The fork's app ended with the title's main thread; so does this one (no restart prompt).
    try { REXLOG_INFO("title-state shutdown lifecycle: guest_exit_hook_entered reason={}", static_cast<int>(reason)); }
    catch (...) {}
    // Guest memory goes away in the teardown that follows: the detached first-view seed threads stop reading it first (else the exit faults).
#if defined(THPS_NATIVE_REPLACEMENT)
    thps::native_scene_draw::QuiesceFirstViewSeed();
#endif
    if (title_state_hooks_) title_state_hooks_->PublishShutdownTerminal();
    rex::app::RequestShutdown(0);
  }

  void OnRun() override {
    rex::app::TitleApp::OnRun();
    Teardown();
  }

  void OnShutdown() override { rex::Runtime::Bind(nullptr); }

  // The fork's accessors the shared code above calls.
  rex::Runtime* runtime() const { return rex::Runtime::instance(); }
  struct UiPoster {
    ThpsP8App* app;
    template <typename F>
    bool CallInUIThreadDeferred(F&& fn) {
      app->GetUI().PostTask(std::forward<F>(fn));
      return true;
    }
  };
  UiPoster app_context() { return UiPoster{this}; }

  bool check_launch_args_ = false;
#endif

  // Override virtual hooks for customization:
  // void OnPostInitLogging() override {}
  // void OnPreSetup(rex::RuntimeConfig& config) override {}
  // void OnLoadXexImage(std::string& xex_image) override {}
  // void OnPostSetup() override {}
  // void OnCreateDialogs(rex::ui::ImGuiDrawer* drawer) override {}
  // void OnShutdown() override {}

 private:
#if __has_include(<rex/system/shader_profile_exit.h>)
  bool profile_only_media_gate_deferred_ = false;
#endif
  static std::optional<thps8::display::ObservedOutput>
  ReadObservedOutput(void* opaque) {
#if defined(THPS_P8_SDK_UPSTREAM)
    // No graphics system on this generation's product: no presented-geometry witness (the fork's product returned
    // nullopt the same way, its graphics_system() being null).
    (void)opaque;
    return std::nullopt;
#else
    auto& app = *static_cast<ThpsP8App*>(opaque);
    auto* active_runtime = app.runtime();
    auto* graphics = active_runtime ? active_runtime->graphics_system() : nullptr;
    auto* presenter = graphics ? graphics->presenter() : nullptr;
    rex::ui::PresentedGeometry geometry{};
    if (!presenter || !presenter->GetPresentedGeometry(geometry) ||
        (geometry.status != rex::ui::PresentedStatus::Presented &&
         geometry.status != rex::ui::PresentedStatus::Suboptimal))
      return std::nullopt;
    const thps8::display::ObservedOutput output{
        geometry.generation, {geometry.output_width, geometry.output_height}};
    if (!thps8::display::IsValidObservedOutput(output)) return std::nullopt;
    return output;
#endif
  }

  static bool PresentObservedOutput(
      void*, std::string_view label,
      const thps8::guest::GuestExecutionFrame& frame) {
    return thps8::hooks::CallLinkedGuestOutputText(nullptr, label, frame);
  }

  static std::optional<thps::SettingsMenuView>
  BeginSettingsMenu(void* opaque) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    if (!app.settings_authority_ || !app.settings_menu_session_)
      return std::nullopt;
    return app.settings_menu_session_->Begin(
        app.settings_authority_->snapshot(), app.settings_startup_effective_,
        app.settings_display_startup_effective_known_,
        app.settings_current_run_present_letterbox_);
  }

  static thps::SettingsMenuActionResult ToggleSettingsPerformance(
      void* opaque, std::uint64_t session_id,
      std::uint64_t view_revision) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    if (!app.settings_menu_session_)
      return {};
    return app.settings_menu_session_->TogglePerformance(session_id,
                                                         view_revision);
  }

  static thps::SettingsMenuActionResult CycleSettingsWindowSize(
      void* opaque, std::uint64_t session_id,
      std::uint64_t view_revision) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    if (!app.settings_menu_session_)
      return {};
    return app.settings_menu_session_->CycleWindowSize(session_id,
                                                       view_revision);
  }

  static std::vector<thps::DisplayOption> SettingsDisplayCatalog(void*) {
    std::vector<thps::DisplayOption> displays{{-1, "Game default"}};
    int count = 0;
    SDL_DisplayID* ids = SDL_GetDisplays(&count);
    if (!ids)
      return displays;
    // The authored page has fixed truthful presentation scripts for four
    // physical ordinals. Never make a fifth selectable as though it could be
    // represented; a previously persisted higher ordinal remains UNAVAILABLE.
    for (int index = 0; index < count && index < 4; ++index) {
      const char* name = SDL_GetDisplayName(ids[index]);
      displays.push_back({index, name ? name : "Display"});
    }
    SDL_free(ids);
    return displays;
  }

  static thps::SettingsMenuActionResult CycleSettingsMonitor(
      void* opaque, std::uint64_t session_id,
      std::uint64_t view_revision) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    if (!app.settings_menu_session_)
      return {};
    return app.settings_menu_session_->CycleMonitor(
        session_id, view_revision, SettingsDisplayCatalog(nullptr));
  }

  static thps::SettingsMenuActionResult CycleSettingsFullscreen(
      void* opaque, std::uint64_t session_id,
      std::uint64_t view_revision) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    if (!app.settings_menu_session_)
      return {};
    return app.settings_menu_session_->CycleFullscreen(session_id,
                                                       view_revision);
  }

  static thps::SettingsMenuActionResult CycleSettingsOutputFit(
      void* opaque, std::uint64_t session_id,
      std::uint64_t view_revision) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    if (!app.settings_menu_session_)
      return {};
    return app.settings_menu_session_->CycleOutputFit(session_id,
                                                      view_revision);
  }

  static thps::SettingsMenuActionResult RequestSettingsBack(
      void* opaque, std::uint64_t session_id,
      std::uint64_t view_revision) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    if (!app.settings_menu_session_)
      return {};
    return app.settings_menu_session_->RequestBack(session_id, view_revision);
  }

  static thps::SettingsMenuActionResult ResolveSettingsBack(
      void* opaque, std::uint64_t session_id, std::uint64_t view_revision,
      thps::settings_transaction::DirtyNavigationChoice choice) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    if (!app.settings_authority_ || !app.settings_menu_session_)
      return {};
    auto result = app.settings_menu_session_->ResolveBack(
        session_id, view_revision, choice,
        app.settings_authority_->snapshot().revision,
        [&app](const thps::settings_transaction::Values& requested) {
          return app.settings_authority_->Validate(requested);
        },
        [&app](std::uint64_t expected_revision,
               const thps::settings_transaction::Values& requested) {
          return app.settings_authority_->Commit(expected_revision, requested);
        });
    REXLOG_INFO(
        "thp8-settings-menu: resolve choice={} accepted={} status={} "
        "diagnostics={} dirty_retained={}",
        static_cast<unsigned>(choice), result.accepted,
        static_cast<unsigned>(result.status), result.diagnostics.size(),
        result.view && result.view->dirty);
    return result;
  }

  static thps::SettingsMenuActionResult AttachSettingsRumble(
      void* opaque, std::uint64_t session_id, std::uint64_t view_revision,
      bool observed) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    return app.settings_menu_session_
        ? app.settings_menu_session_->AttachCurrentRunRumble(
              session_id, view_revision, observed)
        : thps::SettingsMenuActionResult{};
  }

  static thps::SettingsMenuActionResult RecordSettingsRumble(
      void* opaque, std::uint64_t session_id, std::uint64_t view_revision,
      bool observed) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    return app.settings_menu_session_
        ? app.settings_menu_session_->RecordCurrentRunRumblePreview(
              session_id, view_revision, observed)
        : thps::SettingsMenuActionResult{};
  }

  static std::optional<bool> SettingsRumbleRestoreTarget(
      void* opaque, std::uint64_t session_id, std::uint64_t view_revision) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    return app.settings_menu_session_
        ? app.settings_menu_session_->CurrentRunRumbleRestoreTarget(
              session_id, view_revision)
        : std::nullopt;
  }

  static thps::SettingsMenuActionResult ResolveSettingsBackWithRumble(
      void* opaque, std::uint64_t session_id, std::uint64_t view_revision,
      thps::settings_transaction::DirtyNavigationChoice choice,
      bool restore_confirmed) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    if (!app.settings_authority_ || !app.settings_menu_session_)
      return {};
    return app.settings_menu_session_->ResolveBack(
        session_id, view_revision, choice,
        app.settings_authority_->snapshot().revision,
        [&app](const auto& requested) {
          return app.settings_authority_->Validate(requested);
        },
        [&app](std::uint64_t revision, const auto& requested) {
          return app.settings_authority_->Commit(revision, requested);
        }, restore_confirmed);
  }

  static bool CancelSettingsMenuWithRumble(void* opaque,
                                            bool restore_confirmed,
                                            bool session_terminating) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    return app.settings_menu_session_ && app.settings_menu_session_->Cancel(
        restore_confirmed, session_terminating);
  }

  static thps::SettingsMenuActionResult AttachSettingsOutputGain(
      void* opaque, std::uint64_t session_id, std::uint64_t view_revision,
      double observed) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    return app.settings_menu_session_
        ? app.settings_menu_session_->AttachCurrentRunOutputGain(
              session_id, view_revision, observed)
        : thps::SettingsMenuActionResult{};
  }

  static thps::SettingsMenuActionResult RecordSettingsOutputGain(
      void* opaque, std::uint64_t session_id, std::uint64_t view_revision,
      double observed) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    return app.settings_menu_session_
        ? app.settings_menu_session_->RecordCurrentRunOutputGainPreview(
              session_id, view_revision, observed)
        : thps::SettingsMenuActionResult{};
  }

  static std::optional<double> SettingsOutputGainRestoreTarget(
      void* opaque, std::uint64_t session_id, std::uint64_t view_revision) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    return app.settings_menu_session_
        ? app.settings_menu_session_->CurrentRunOutputGainRestoreTarget(
              session_id, view_revision)
        : std::nullopt;
  }

  static thps::SettingsMenuActionResult ResolveSettingsBackWithPreviews(
      void* opaque, std::uint64_t session_id, std::uint64_t view_revision,
      thps::settings_transaction::DirtyNavigationChoice choice,
      bool rumble_restore_confirmed,
      bool output_gain_restore_confirmed) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    if (!app.settings_authority_ || !app.settings_menu_session_)
      return {};
    return app.settings_menu_session_->ResolveBack(
        session_id, view_revision, choice,
        app.settings_authority_->snapshot().revision,
        [&app](const auto& requested) {
          return app.settings_authority_->Validate(requested);
        },
        [&app](std::uint64_t revision, const auto& requested) {
          return app.settings_authority_->Commit(revision, requested);
        }, rumble_restore_confirmed, output_gain_restore_confirmed);
  }

  static bool CancelSettingsMenuWithPreviews(
      void* opaque, bool rumble_restore_confirmed,
      bool output_gain_restore_confirmed, bool session_terminating) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    return app.settings_menu_session_ && app.settings_menu_session_->Cancel(
        rumble_restore_confirmed, session_terminating,
        output_gain_restore_confirmed);
  }

  static thps::SettingsMenuActionResult AttachSettingsSubtitles(
      void* opaque, std::uint64_t session_id, std::uint64_t view_revision,
      bool observed) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    return app.settings_menu_session_
        ? app.settings_menu_session_->AttachCurrentRunSubtitles(
              session_id, view_revision, observed)
        : thps::SettingsMenuActionResult{};
  }

  static thps::SettingsMenuActionResult RecordSettingsSubtitles(
      void* opaque, std::uint64_t session_id, std::uint64_t view_revision,
      bool observed) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    return app.settings_menu_session_
        ? app.settings_menu_session_->RecordCurrentRunSubtitlesPreview(
              session_id, view_revision, observed)
        : thps::SettingsMenuActionResult{};
  }

  static std::optional<bool> SettingsSubtitlesRestoreTarget(
      void* opaque, std::uint64_t session_id, std::uint64_t view_revision) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    return app.settings_menu_session_
        ? app.settings_menu_session_->CurrentRunSubtitlesRestoreTarget(
              session_id, view_revision)
        : std::nullopt;
  }

  static thps::SettingsMenuActionResult AttachSettingsTrickString(
      void* opaque, std::uint64_t session_id, std::uint64_t view_revision,
      bool observed) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    return app.settings_menu_session_
        ? app.settings_menu_session_->AttachCurrentRunTrickString(
              session_id, view_revision, observed)
        : thps::SettingsMenuActionResult{};
  }

  static thps::SettingsMenuActionResult RecordSettingsTrickString(
      void* opaque, std::uint64_t session_id, std::uint64_t view_revision,
      bool observed) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    return app.settings_menu_session_
        ? app.settings_menu_session_->RecordCurrentRunTrickStringPreview(
              session_id, view_revision, observed)
        : thps::SettingsMenuActionResult{};
  }

  static std::optional<bool> SettingsTrickStringRestoreTarget(
      void* opaque, std::uint64_t session_id, std::uint64_t view_revision) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    return app.settings_menu_session_
        ? app.settings_menu_session_->CurrentRunTrickStringRestoreTarget(
              session_id, view_revision)
        : std::nullopt;
  }

  static thps::SettingsMenuActionResult AttachSettingsBrightness(
      void* opaque, std::uint64_t session_id, std::uint64_t view_revision,
      int observed) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    return app.settings_menu_session_
        ? app.settings_menu_session_->AttachCurrentRunBrightness(
              session_id, view_revision, observed)
        : thps::SettingsMenuActionResult{};
  }

  static thps::SettingsMenuActionResult RecordSettingsBrightness(
      void* opaque, std::uint64_t session_id, std::uint64_t view_revision,
      int observed) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    return app.settings_menu_session_
        ? app.settings_menu_session_->RecordCurrentRunBrightnessPreview(
              session_id, view_revision, observed)
        : thps::SettingsMenuActionResult{};
  }

  static std::optional<int> SettingsBrightnessRestoreTarget(
      void* opaque, std::uint64_t session_id, std::uint64_t view_revision) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    return app.settings_menu_session_
        ? app.settings_menu_session_->CurrentRunBrightnessRestoreTarget(
              session_id, view_revision)
        : std::nullopt;
  }

  static thps::SettingsMenuActionResult MarkSettingsBrightnessRestoreRequired(
      void* opaque, std::uint64_t session_id, std::uint64_t view_revision,
      std::optional<int> observed) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    return app.settings_menu_session_
        ? app.settings_menu_session_->MarkCurrentRunBrightnessRestoreRequired(
              session_id, view_revision, observed)
        : thps::SettingsMenuActionResult{};
  }

  static thps::SettingsMenuActionResult ResolveSettingsBackWithAllPreviews(
      void* opaque, std::uint64_t session_id, std::uint64_t view_revision,
      thps::settings_transaction::DirtyNavigationChoice choice,
      bool rumble_restore_confirmed, bool output_gain_restore_confirmed,
      bool subtitles_restore_confirmed, bool trick_string_restore_confirmed,
      bool brightness_restore_confirmed) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    if (!app.settings_authority_ || !app.settings_menu_session_)
      return {};
    return app.settings_menu_session_->ResolveBack(
        session_id, view_revision, choice,
        app.settings_authority_->snapshot().revision,
        [&app](const auto& requested) {
          return app.settings_authority_->Validate(requested);
        },
        [&app](std::uint64_t revision, const auto& requested) {
          return app.settings_authority_->Commit(revision, requested);
        }, rumble_restore_confirmed, output_gain_restore_confirmed,
        subtitles_restore_confirmed, trick_string_restore_confirmed,
        brightness_restore_confirmed);
  }

  static bool CancelSettingsMenuWithAllPreviews(
      void* opaque, bool rumble_restore_confirmed,
      bool output_gain_restore_confirmed, bool subtitles_restore_confirmed,
      bool trick_string_restore_confirmed, bool brightness_restore_confirmed,
      bool session_terminating) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    return app.settings_menu_session_ && app.settings_menu_session_->Cancel(
        rumble_restore_confirmed, session_terminating,
        output_gain_restore_confirmed, subtitles_restore_confirmed,
        trick_string_restore_confirmed, brightness_restore_confirmed);
  }

  static bool CancelSettingsMenu(void* opaque) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    if (!app.settings_menu_session_)
      return false;
    const bool canceled = app.settings_menu_session_->Cancel();
    if (canceled) {
      REXLOG_INFO(
          "thp8-settings-menu: canceled edits=discarded commits=0 persistence=0");
    }
    return canceled;
  }

  static thps::SettingsMenuActionResult ResolveSettingsRestart(
      void* opaque, std::uint64_t session_id, std::uint64_t view_revision,
      thps::RestartChoice choice) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    if (!app.settings_menu_session_)
      return {};
    auto result = app.settings_menu_session_->ResolveRestart(
        session_id, view_revision, choice,
        [&app] { return app.RequestSettingsRestart(); });
    REXLOG_INFO(
        "thp8-settings-menu: restart choice={} accepted={} status={} "
        "diagnostics={}",
        static_cast<unsigned>(choice), result.accepted,
        static_cast<unsigned>(result.status), result.diagnostics.size());
    return result;
  }

  static thps::SettingsMenuActionResult ReviewSettingsRestartBack(
      void* opaque, std::uint64_t session_id, std::uint64_t view_revision) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    if (!app.settings_menu_session_)
      return {};
    return app.settings_menu_session_->ReviewBack(session_id, view_revision);
  }

  static thps::SettingsMenuActionResult ResolveSettingsApplyRecovery(
      void* opaque, std::uint64_t session_id, std::uint64_t view_revision) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    std::lock_guard lock(app.settings_menu_mutex_);
    if (!app.settings_menu_session_)
      return {};
    return app.settings_menu_session_->ResolveApplyRecovery(session_id,
                                                            view_revision);
  }

  static bool SettingsOpenProfilesAvailable(void* opaque) {
    const auto& app = *static_cast<ThpsP8App*>(opaque);
#if defined(__linux__)
    const char* authority = std::getenv("THPS_P8_PROFILE_HANDOFF");
    const char* ticket = std::getenv("THPS_P8_RESTART_TICKET");
    const char* nonce = std::getenv("THPS_P8_RESTART_NONCE");
    return authority && std::string_view(authority) == "1" && ticket &&
           *ticket && nonce && *nonce &&
           app.runtime_termination_watcher_active_.load(
               std::memory_order_acquire) &&
           g_thps_p8_cooperative_terminate_state.load(
               std::memory_order_acquire) ==
               ThpsP8CooperativeTerminateState::Ready &&
           g_thps_p8_cooperative_terminate_runtime.load(
               std::memory_order_acquire) != nullptr &&
           g_thps_p8_cooperative_terminate_hooks.load(
               std::memory_order_acquire) != nullptr;
#else
    (void)app;
    return false;
#endif
  }

  static bool RequestSettingsOpenProfiles(void* opaque) {
    auto& app = *static_cast<ThpsP8App*>(opaque);
    if (!SettingsOpenProfilesAvailable(opaque)) {
      REXLOG_WARN("thp8-settings-menu: open profiles unavailable authority=absent");
      return false;
    }
    return app.RequestSettingsHandoff(
        thps8::restart_request::RequestKind::OpenProfiles);
  }

  bool RequestSettingsRestart() {
    return RequestSettingsHandoff(
        thps8::restart_request::RequestKind::RestartGame);
  }

  bool RequestSettingsHandoff(thps8::restart_request::RequestKind kind) {
#if defined(__linux__)
    if (!runtime_termination_watcher_active_.load(std::memory_order_acquire) ||
        g_thps_p8_cooperative_terminate_state.load(std::memory_order_acquire) !=
            ThpsP8CooperativeTerminateState::Ready ||
        g_thps_p8_cooperative_terminate_runtime.load(
            std::memory_order_acquire) == nullptr ||
        g_thps_p8_cooperative_terminate_hooks.load(
            std::memory_order_acquire) == nullptr) {
      REXLOG_WARN("thp8-settings-menu: handoff unavailable termination=not-ready");
      return false;
    }
    const char* ticket = std::getenv("THPS_P8_RESTART_TICKET");
    const char* nonce = std::getenv("THPS_P8_RESTART_NONCE");
    if (!ticket || !nonce ||
        !thps8::restart_request::Publish(ticket, nonce, kind)) {
      REXLOG_WARN("thp8-settings-menu: handoff unavailable ticket=invalid");
      return false;
    }
    const std::filesystem::path ticket_path(ticket);
    const std::string ticket_nonce(nonce);
    if (!g_thps_p8_pending_restart_ticket.Arm(
            {ticket_path, ticket_nonce})) {
      (void)thps8::restart_request::Withdraw(ticket_path, ticket_nonce);
      return false;
    }
    auto ready = ThpsP8CooperativeTerminateState::Ready;
    if (!g_thps_p8_cooperative_terminate_state.compare_exchange_strong(
            ready, ThpsP8CooperativeTerminateState::Queued,
            std::memory_order_acq_rel, std::memory_order_acquire)) {
      if (auto pending = g_thps_p8_pending_restart_ticket.Take())
        (void)thps8::restart_request::Withdraw(pending->path, pending->nonce);
      return false;
    }
    const bool accepted = app_context().CallInUIThreadDeferred(
        [] {
          auto identity = g_thps_p8_pending_restart_ticket.Take();
          if (!identity)
            return;
          auto queued = ThpsP8CooperativeTerminateState::Queued;
          if (!g_thps_p8_cooperative_terminate_state.compare_exchange_strong(
                  queued, ThpsP8CooperativeTerminateState::Executed,
                  std::memory_order_acq_rel, std::memory_order_acquire)) {
            (void)thps8::restart_request::Withdraw(identity->path,
                                                    identity->nonce);
            return;
          }
          auto* active_hooks = g_thps_p8_cooperative_terminate_hooks.load(
              std::memory_order_acquire);
          auto* active_runtime = g_thps_p8_cooperative_terminate_runtime.load(
              std::memory_order_acquire);
          if (!active_hooks || !active_runtime ||
              !active_runtime->kernel_state()) {
            (void)thps8::restart_request::Withdraw(identity->path,
                                                    identity->nonce);
            return;
          }
          active_hooks->ObserveShutdownLifecycle(
              {thps8::hooks::trace::ShutdownLifecycleStage::UiCallbackClaimed,
               thps8::hooks::trace::ShutdownLifecycleActor::UiThread});
          active_hooks->PublishShutdownTerminal();
          g_thps_p8_cooperative_terminate_terminal_publish_calls.fetch_add(
              1, std::memory_order_relaxed);
          g_thps_p8_cooperative_terminate_executions.fetch_add(
              1, std::memory_order_relaxed);
          REXLOG_INFO(
              "thp8-settings-menu: handoff callback executing on UI thread; "
              "supervisor owns cleanup");
          // The launcher is already supervising this process and owns the
          // post-exit shared-memory sweep.  Do not enter TerminateTitle here:
          // its guest-thread callback fanout can throw while the title is
          // live, and ordinary SDK window close hard-exits for the same reason
          // after flushing the terminal breadcrumb.
          rex::FlushLogging();
          std::_Exit(0);
        });
    if (!accepted) {
      auto queued = ThpsP8CooperativeTerminateState::Queued;
      g_thps_p8_cooperative_terminate_state.compare_exchange_strong(
          queued, ThpsP8CooperativeTerminateState::Ready,
          std::memory_order_acq_rel, std::memory_order_acquire);
      if (auto pending = g_thps_p8_pending_restart_ticket.Take())
        (void)thps8::restart_request::Withdraw(pending->path, pending->nonce);
      REXLOG_WARN("thp8-settings-menu: handoff unavailable ui-queue=rejected");
      return false;
    }
    REXLOG_INFO("thp8-settings-menu: handoff ticket published ui-queue=accepted");
    return true;
#else
    REXLOG_WARN("thp8-settings-menu: handoff unavailable platform=unsupported");
    return false;
#endif
  }

  void ConfigureNativeExit() {
    thps::native_exit::HostOps host;
    host.context = this;
    host.request_stop = &ThpsP8App::RequestNativeExit;
    host.log = [](void*, const char* line) {
      try { REXLOG_INFO("{}", line); }
      catch (...) {}
    };
    const bool enabled = REXCVAR_GET(thp8_native_exit);
    thps::native_exit::Instance().Configure(enabled, host);
    REXLOG_INFO("native-exit: {}", enabled ? "on (QUIT TO DESKTOP in the OPTIONS menus)" : "off (thp8_native_exit=false)");
  }

  // QUIT TO DESKTOP confirmed, on the guest thread. The SIGTERM path: the termination watcher queues title termination on
  // the UI thread, which ends in OnTitleStopping (logs and measurement files flushed, then _Exit with status 0).
  static bool RequestNativeExit(void* context) {
    auto& app = *static_cast<ThpsP8App*>(context);
#if defined(__linux__)
    if (app.runtime_termination_watcher_active_.load(std::memory_order_acquire) &&
        g_thps_p8_cooperative_terminate_state.load(std::memory_order_acquire) !=
            ThpsP8CooperativeTerminateState::Canceled) {
      g_thps_p8_cooperative_terminate = 1;
      return true;
    }
#else
    (void)app;
#endif
#if defined(THPS_P8_SDK_UPSTREAM)
    // No termination watcher (another platform, or it is not running): the SDK's stop, which also ends in OnTitleStopping.
    rex::app::RequestShutdown(0);
    return true;
#else
    return false;
#endif
  }

#if defined(__linux__)
  void ArmUnplannedExitGuard() {
    thps::unplanned_exit::Hooks hooks;
    hooks.context = this;
    // The SIGTERM path: the watcher queues title termination on the UI thread, which ends in OnTitleStopping.
    hooks.request_orderly_stop = [](void* context) {
      auto& app = *static_cast<ThpsP8App*>(context);
      if (!app.runtime_termination_watcher_active_.load(std::memory_order_acquire)) return false;
      if (g_thps_p8_cooperative_terminate_state.load(std::memory_order_acquire) ==
          ThpsP8CooperativeTerminateState::Canceled)
        return false;
      g_thps_p8_cooperative_terminate = 1;
      return true;
    };
    hooks.on_orderly_thread = [](void* context) {
#if defined(THPS_P8_SDK_UPSTREAM)
      return static_cast<ThpsP8App*>(context)->GetUI().IsUIThread();
#else
      (void)context;
      return false;
#endif
    };
    hooks.log = [](void*, const char* line) {
      try { REXLOG_WARN("{}", line); }
      catch (...) {}
    };
    hooks.flush = [](void*) {
      thps::async_io::Writer::Get().DrainAndGoSynchronous();
      try { rex::FlushLogging(); }
      catch (...) {}
    };
    thps::unplanned_exit::Arm(hooks);
  }

  void StartRuntimeTerminationWatcher() {
    runtime_termination_watcher_active_.store(true,
                                              std::memory_order_release);
    runtime_termination_watcher_stop_.store(false, std::memory_order_release);
    g_thps_p8_cooperative_terminate = 0;
    g_thps_p8_cooperative_terminate_requests.store(0,
                                                   std::memory_order_relaxed);
    g_thps_p8_cooperative_terminate_queue_attempts.store(
        0, std::memory_order_relaxed);
    g_thps_p8_cooperative_terminate_queue_rejections.store(
        0, std::memory_order_relaxed);
    g_thps_p8_cooperative_terminate_queue_accepts.store(
        0, std::memory_order_relaxed);
    g_thps_p8_cooperative_terminate_executions.store(
        0, std::memory_order_relaxed);
    g_thps_p8_cooperative_terminate_terminal_publish_calls.store(
        0, std::memory_order_relaxed);
    g_thps_p8_cooperative_terminate_hooks.store(title_state_hooks_.get(),
                                                std::memory_order_release);
    g_thps_p8_cooperative_terminate_runtime.store(runtime(),
                                                  std::memory_order_release);
    g_thps_p8_cooperative_terminate_state.store(
        ThpsP8CooperativeTerminateState::Ready,
        std::memory_order_release);
    // Publish the complete handoff before replacing the default handlers, and
    // install the handlers before starting the watcher. There is therefore no
    // interval where a cooperative signal can take the default fatal action or
    // leave a request with no live consumer.
    std::signal(SIGTERM, ThpsP8OnCooperativeTerminate);
    std::signal(SIGINT, ThpsP8OnCooperativeTerminate);
    runtime_termination_watcher_ = std::thread([this] {
      while (!runtime_termination_watcher_stop_.load(
          std::memory_order_acquire)) {
        if (g_thps_p8_cooperative_terminate != 1) {
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
          continue;
        }

        if (g_thps_p8_cooperative_terminate_requests.exchange(
                1, std::memory_order_relaxed) == 0) {
          REXLOG_INFO("title-state termination watcher: request observed");
          if (auto* active_hooks =
                  g_thps_p8_cooperative_terminate_hooks.load(
                      std::memory_order_acquire)) {
            active_hooks->ObserveShutdownLifecycle(
                {thps8::hooks::trace::ShutdownLifecycleStage::RequestObserved,
                 thps8::hooks::trace::ShutdownLifecycleActor::RuntimeWatcher});
          }
        }

        auto expected = ThpsP8CooperativeTerminateState::Ready;
        if (!g_thps_p8_cooperative_terminate_state.compare_exchange_strong(
                expected, ThpsP8CooperativeTerminateState::Queued,
                std::memory_order_acq_rel, std::memory_order_acquire)) {
          return;
        }

        const uint32_t attempt =
            g_thps_p8_cooperative_terminate_queue_attempts.fetch_add(
                1, std::memory_order_relaxed) + 1;
        if (auto* active_hooks = g_thps_p8_cooperative_terminate_hooks.load(
                std::memory_order_acquire)) {
          active_hooks->ObserveShutdownLifecycle(
              {thps8::hooks::trace::ShutdownLifecycleStage::UiQueueAttempted,
               thps8::hooks::trace::ShutdownLifecycleActor::RuntimeWatcher});
        }
        const bool accepted = app_context().CallInUIThreadDeferred([] {
          auto queued = ThpsP8CooperativeTerminateState::Queued;
          if (!g_thps_p8_cooperative_terminate_state.compare_exchange_strong(
                  queued, ThpsP8CooperativeTerminateState::Executed,
                  std::memory_order_acq_rel, std::memory_order_acquire)) {
            REXLOG_INFO(
                "title-state shutdown lifecycle: ui_callback_claim_rejected");
            return;
          }
          // Terminal publication is the primary operation. It is independent
          // of SDK termination availability and runs while UI serialization
          // still guarantees that the hooks owner remains alive.
          auto* active_hooks = g_thps_p8_cooperative_terminate_hooks.load(
              std::memory_order_acquire);
          if (active_hooks != nullptr) {
            active_hooks->ObserveShutdownLifecycle(
                {thps8::hooks::trace::ShutdownLifecycleStage::UiCallbackClaimed,
                 thps8::hooks::trace::ShutdownLifecycleActor::UiThread});
            REXLOG_INFO(
                "title-state shutdown lifecycle: ui_callback_claimed");
            active_hooks->PublishShutdownTerminal();
            g_thps_p8_cooperative_terminate_terminal_publish_calls.fetch_add(
                1, std::memory_order_relaxed);
          }
          auto* active_runtime =
              g_thps_p8_cooperative_terminate_runtime.load(
                  std::memory_order_acquire);
          if (active_runtime != nullptr &&
              active_runtime->kernel_state() != nullptr) {
            g_thps_p8_cooperative_terminate_executions.fetch_add(
                1, std::memory_order_relaxed);
            REXLOG_INFO("title-state termination watcher: executing on UI thread");
            REXLOG_INFO(
                "title-state shutdown lifecycle: sdk_terminate_title_entered");
            thps8::main_iteration::process_stop.Request();
            active_runtime->kernel_state()->TerminateTitle();
#if defined(THPS_TITLE_STATE_DIAGNOSTICS)
            ThpsP8LogMainLoopLifetimeMilestone(
                thps8::main_loop_lifetime::Milestone::SdkTerminateReturned);
#endif
            REXLOG_INFO(
                "title-state shutdown lifecycle: sdk_terminate_title_returned");
          }
        });
        if (accepted) {
          g_thps_p8_cooperative_terminate_queue_accepts.fetch_add(
              1, std::memory_order_relaxed);
          if (auto* active_hooks =
                  g_thps_p8_cooperative_terminate_hooks.load(
                      std::memory_order_acquire)) {
            active_hooks->ObserveShutdownLifecycle(
                {thps8::hooks::trace::ShutdownLifecycleStage::UiQueueAccepted,
                 thps8::hooks::trace::ShutdownLifecycleActor::RuntimeWatcher});
          }
          REXLOG_INFO(
              "title-state termination watcher: UI request queued attempt={}",
              attempt);
          return;
        }

        auto queued = ThpsP8CooperativeTerminateState::Queued;
        g_thps_p8_cooperative_terminate_state.compare_exchange_strong(
            queued, ThpsP8CooperativeTerminateState::Ready,
            std::memory_order_acq_rel, std::memory_order_acquire);
        g_thps_p8_cooperative_terminate_queue_rejections.fetch_add(
            1, std::memory_order_relaxed);
        if (auto* active_hooks = g_thps_p8_cooperative_terminate_hooks.load(
                std::memory_order_acquire)) {
          active_hooks->ObserveShutdownLifecycle(
              {thps8::hooks::trace::ShutdownLifecycleStage::UiQueueRejected,
               thps8::hooks::trace::ShutdownLifecycleActor::RuntimeWatcher});
        }
        // Bound rejection logging to powers of two; the counter itself remains
        // exact, while a stopped UI loop cannot flood the diagnostic log.
        if ((attempt & (attempt - 1)) == 0) {
          REXLOG_WARN(
              "title-state termination watcher: UI queue rejected attempt={}",
              attempt);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    });
  }

  void StopRuntimeTerminationWatcher() {
    const bool was_active = runtime_termination_watcher_active_.exchange(
        false, std::memory_order_acq_rel);
    // Cancel before clearing either callback target. A capture-free callback
    // still queued on the UI thread will fail its Queued -> Executed claim and
    // touch neither object. OnShutdown and an executing callback are themselves
    // serialized by the UI thread.
    g_thps_p8_cooperative_terminate_state.store(
        ThpsP8CooperativeTerminateState::Canceled,
        std::memory_order_release);
    if (auto pending = g_thps_p8_pending_restart_ticket.Take()) {
      (void)thps8::restart_request::Withdraw(pending->path, pending->nonce);
      REXLOG_INFO("thp8-settings-menu: canceled queued restart ticket");
    }
    // Also withdraw the owner here for destructor/future stop callers which do
    // not enter OnShutdown.
    g_thps_p8_cooperative_terminate_hooks.store(nullptr,
                                                std::memory_order_release);
    g_thps_p8_cooperative_terminate_runtime.store(nullptr,
                                                  std::memory_order_release);
    if (!was_active) {
      return;
    }
    runtime_termination_watcher_stop_.store(true, std::memory_order_release);
    if (runtime_termination_watcher_.joinable()) {
      runtime_termination_watcher_.join();
    }
    // Once no watcher can consume a request, retain the ordinary diagnostic
    // hard-exit fallback for a teardown hang or a second external stop.
    std::signal(SIGTERM, ThpsP8OnTerminate);
    std::signal(SIGINT, ThpsP8OnTerminate);
    REXLOG_INFO(
        "title-state termination watcher: stopped requests={} queue_attempts={} "
        "queue_rejections={} queue_accepts={} executions={} "
        "terminal_publish_calls={}",
        g_thps_p8_cooperative_terminate_requests.load(
            std::memory_order_relaxed),
        g_thps_p8_cooperative_terminate_queue_attempts.load(
            std::memory_order_relaxed),
        g_thps_p8_cooperative_terminate_queue_rejections.load(
            std::memory_order_relaxed),
        g_thps_p8_cooperative_terminate_queue_accepts.load(
            std::memory_order_relaxed),
        g_thps_p8_cooperative_terminate_executions.load(
            std::memory_order_relaxed),
        g_thps_p8_cooperative_terminate_terminal_publish_calls.load(
            std::memory_order_relaxed));
  }

  std::atomic<bool> runtime_termination_watcher_active_{false};
  std::atomic<bool> runtime_termination_watcher_stop_{true};
  std::thread runtime_termination_watcher_;
#endif
  std::mutex settings_menu_mutex_;
  std::string settings_user_data_root_;
  bool settings_user_data_root_explicit_ = false;
  std::optional<thps::settings_authority::Values>
      settings_startup_effective_;
  bool settings_display_startup_effective_known_ = false;
  std::optional<bool> settings_current_run_present_letterbox_;
  std::unique_ptr<thps::settings_authority::Authority> settings_authority_;
  std::unique_ptr<thps::SettingsMenuSession> settings_menu_session_;
  // Declared last so it is destroyed first: its producer barrier retires every
  // callback before the session and authority targets can be released.
  std::unique_ptr<thps8::hooks::TitleStateHooks> title_state_hooks_;
  // Marks name the moments a human already decided were worth looking at, so
  // they are also where a run should be photographed. This is the whole of the
  // wiring: the input layer publishes the event, the capture harness owns the
  // presenter readback, and neither knows about the other.
  //
  // The label carries the mark's ordinal, zero-padded, so `ls` sorts the marks
  // directory into fixture order and two runs of one fixture produce
  // file names that differ only in the mode suffix - which is what makes
  // `mark_03_*_emu.png` vs `mark_03_*_native.png` a comparison rather than a
  // scavenger hunt.
  //
  // The observer runs on a guest input-polling thread. RequestNamedCapture only
  // queues, so nothing here touches the presenter or the filesystem on that
  // thread.
  void InstallMarkScreenshots() {
    const bool capture_marks = REXCVAR_QUERY(bool, mark_screenshot);
    const std::string arm_mark =
        REXCVAR_QUERY(std::string, native_title_live_scene_mark);
    if (!capture_marks && arm_mark.empty()) {
      return;
    }
    if (capture_marks) {
      REXLOG_INFO("mark-screenshot: on - one guest-output capture per mark");
    }
    if (!arm_mark.empty()) {
      REXLOG_INFO("native scene mark gate: waiting for '{}'", arm_mark);
    }
    rexglue_script_input::SetMarkObserver(
        [this, capture_marks, arm_mark](size_t ordinal,
                                       const std::string& name, int64_t t_ms) {
          if (capture_marks) {
            parity_capture_.RequestNamedCapture(
                std::format("{:02}_{}", ordinal, name), t_ms);
            // With no GPU emulation the presenter writes the mark: the next frame it composes, as <label>_native.png (it only queues here).
            thps::native_presenter::RequestMarkCapture(
                std::format("{:02}_{}", ordinal, name));
          }
          if (!arm_mark.empty() && name == arm_mark) {
#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
            thps::native_renderer::ArmNativeSceneCaptureAfterMark(name);
#endif
          }
        });
  }

  // Tier 2 of the fallback contract:
  // F5 flips the master residency cvar mid-run, so one run can produce the
  // toggle pairs the parity protocol grades against. The cvar is latched once
  // per frame at IssueSwap on the CP thread inside rexgpu-xenos - this bind
  // only writes the cvar and never latches or invalidates anything itself.
  //
  // The write itself lives in parity_capture::ToggleResidency, which addresses
  // the cvar by name (exactly like parity_capture's ModeTag(): the app must
  // still build and run against an SDK without the residency patches, where
  // this cvar simply does not exist). With its default target,
  // --parity_toggle_schedule fires the same function from the capture harness's
  // worker thread, so a scripted residency toggle and a human F5 press are
  // byte-for-byte the same event. --parity_toggle_cvar may instead name another
  // boolean cvar for an isolated sub-lever gate. This matters because synthetic
  // keypresses cannot reach the F5 bind at all on an unfocused window.
  // The bind stays for humans.
  //
  // The lambda is deliberately captureless: a gdb-driven fallback calls it by
  // its mangled name when neither a keypress nor a schedule is available. The
  // indicator call keeps it that way (native_indicator holds its state in a
  // process singleton for exactly this reason) and is safe off the UI thread,
  // which is where that gdb fallback would land.
#if !defined(THPS_P8_SDK_UPSTREAM)
  static void RegisterNativeResidencyBind() {
    rex::ui::RegisterBind(kNativeResidencyBind, "F5", "Toggle native residency", [] {
      parity_capture::ToggleResidency("F5");
      // Asking for the other mode is the signal that you want to watch it.
      native_indicator::Show();
    });
  }

  // F9 stamps the next name from --input_mark_names into the recording that
  // `make record` has open, on the input timebase. It is the cheap half of
  // answering "when did this run actually reach gameplay": press it when you
  // see the boundary, and every replay of that take re-announces it at the
  // same millisecond for phase_report.py to line up against frames.csv.
  //
  // Registered unconditionally, like F5 and F10 - the recorder is what knows
  // whether a recording is open, and it warns rather than going quiet when
  // one is not, so a press during a plain `make play` says why nothing
  // happened instead of looking like a dead key.
  static void RegisterInputMarkBind() {
    rex::ui::RegisterBind(kInputMarkBind, "F9", "Mark this moment in the input recording",
                          [] { rexglue_input_record::MarkNext(); });
  }
#endif

  static constexpr const char* kNativeResidencyBind = "bind_native_residency";
  static constexpr const char* kNativeResidencyCvar = parity_capture::kResidencyCvar;
  static constexpr const char* kInputMarkBind = "bind_input_mark";

  parity_capture::ParityCapture parity_capture_;
};
