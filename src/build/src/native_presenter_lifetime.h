#pragma once

#include <cstdint>
#include <string>

// The native presentation owner, inside the title process.
//
// When a GPU emulation plugin is loaded it owns the window, the swapchain and the present, and the
// native renderer is a pass- through that hands it completed frames. With no plugin loaded there is
// nothing else in the process that can own them: this is the policy decision and the lifetime of the
// objects that take over.
//
// Deliberately tiny and side-effect free when the build does not link the native renderer: every
// entry point is a no-op unless `THPS_NATIVE_PRESENTER` is defined, so no other configuration changes
// behaviour or gains a dependency by including this.
namespace thps::native_presenter {

// Record whether GPU emulation is configured for this run. Called once, from the app's OnPreSetup,
// which is the only point where the resolved `gpu_plugin` is visible before the runtime is built.
// Defaults to "the plugin is present" so that a build which forgets to call this keeps the behaviour
// it had rather than silently seizing the display.
void NoteGpuPluginConfigured(bool gpu_plugin_present);

// The application's own native window (X11 window id), once the SDK has opened it. The presenter then presents into that window and creates none of its own: one window, with the
// SDK's title bar, focus and input. Called from the app's window-opened hook; inert when the native path does not own presentation.
void NoteAppWindow(void* native_window);
// The same for a Wayland window (the SDK's SDL window on the wayland video driver): its wl_display and wl_surface, and the SDL_Window whose pixel
// size the swapchain follows. Presents through VK_KHR_wayland_surface; no X11 call is made for it.
void NoteAppWaylandWindow(void* wl_display, void* wl_surface, void* sdl_window);
// macOS: the SDK's NSWindow and its CAMetalLayer (VK_EXT_metal_surface through MoltenVK).
void NoteAppCocoaWindow(void* ns_window, void* metal_layer);

// True when GPU emulation is off and presentation is therefore the native path's responsibility.
// This answers the policy question in every build, including one that links no presenter: the
// responsibility does not depend on what this tree happened to link, and a build that denied it would
// hide a configuration whose window never appears.
bool NativeOwnsPresentation();

// Create the window and swapchain the first time this is called after the native path has taken over.
// Cheap and idempotent, so it can be driven from a per-frame call site without a state flag there.
// Inert, like the two below, in a build that links no native renderer - which is what `Started()`
// reporting false then means.
void EnsureStarted();

// Present the completed native frame, if one is complete and presentation is owed. A no-op when the
// native path does not own presentation, or when nothing has been completed in this frame.
void PresentFrame();

// Whether the window and swapchain are up. Residency is reported rather than inferred, because
// "presentation is owed" and "a presenter exists" are different facts and a diagnostic that conflates
// them cannot tell a missing window from an idle one.
bool Started();

// Swaps issued but not yet completed. The Present path notes the issue; the vblank source completes it,
// which is the order hardware uses - the GPU advances the flip counter at the next vertical blank, not
// when the game asks for a flip.
void NoteSwapIssued();
std::uint64_t IssuedSwaps();

// native_aspect (recomp/facts/display-aspect-2026-11-21.md): how the title's 16:9 frame meets a surface of another shape.
//   stretch    the frame fills the surface and the 3D image is stretched with it (the behaviour up to 2026-11-21).
//   fill       the frame fills the surface and the title's projection follows the surface's aspect (guest_display_aspect.h).
//   letterbox  the frame keeps 16:9 and is centred on the surface with black bars.
// AspectFillActive: native_aspect=fill and the native path presents. FillSurfaceAspect: the presentation surface's width / height, 0
// before a surface exists. Both are cheap (atomics) and read on the guest's render thread.
bool AspectFillActive();
double FillSurfaceAspect();

// The title resolved a render target (sub_823BC4B8). With native_rt0_debug set, the presenter draws its debug image of the
// scene render target under the UI from the first resolve on.
void NoteRt0Resolve(std::uint32_t device, std::uint32_t texture);

// A script `mark` asks for the next composed frame to be written as <mark_screenshot_dir>/<label>_native.png (the label is "<ordinal>_<name>"). It only queues: it runs on
// the input thread and touches neither the presenter nor the filesystem. The frame is the one the window shows next, so two runs of one script give captures taken at the
// same script time whatever their frame rates (the A/B of the synchronous and the asynchronous presenter). Inert when the native path does not own presentation.
void RequestMarkCapture(const std::string& label);

// Frames actually delivered to the swapchain, and frames that had nothing to deliver. Reported
// separately because a window that is up with nothing in it and a window that is showing frames are
// different states, and the first is otherwise indistinguishable from the second without a picture.
uint64_t PresentedFrames();
uint64_t SkippedPresents();

// native_vblank_display_lock (window-stalls-2026-10-30.md): microseconds the DPC thread adds to its next vblank period, so the guest's
// vblank grid slews toward the display's flips. The presenter writes it; the DPC takes it once a tick (0 when off, unset or stale).
std::int32_t TakeDisplayLockCorrectionUs();

}  // namespace thps::native_presenter
