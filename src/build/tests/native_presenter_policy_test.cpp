// The presenter's process-wide policy, and the one thing about it that can lose the display.
//
// `NativeOwnsPresentation()` decides whether this process opens a window of its own. Getting the
// default wrong means either a player build with no window at all, or a build with emulation still
// loaded that seizes the display from the emulated plugin. The default is therefore part of the
// contract rather than an implementation detail, and it is checked here before the presenter exists
// in any other configuration - this test links the inert branch on purpose, so it runs in every build.
#include "native_presenter_lifetime.h"

#include <cstdlib>
#include <iostream>

// NoteGpuPluginConfigured starts the emulated build's report-pack poller (report_pack.cpp, the player's): not part of the policy.
namespace thps::report_pack {
void StartEmulatedCapture() {}
}  // namespace thps::report_pack

int main() {
  using namespace thps::native_presenter;

  // Before anything is decided, the plugin is assumed present: the native path must not take the
  // display by default, because a configuration that never calls NoteGpuPluginConfigured would
  // otherwise silently open a second window over the emulated one.
  if (NativeOwnsPresentation()) {
    std::cerr << "presentation claimed before the GPU plugin was resolved" << std::endl;
    return EXIT_FAILURE;
  }
  if (Started()) {
    std::cerr << "a presenter exists before presentation was claimed" << std::endl;
    return EXIT_FAILURE;
  }

  // With a plugin configured, the plugin keeps the window and the native path stays a pass-through.
  NoteGpuPluginConfigured(true);
  if (NativeOwnsPresentation()) {
    std::cerr << "native path claimed presentation with a GPU plugin configured" << std::endl;
    return EXIT_FAILURE;
  }

  // With no plugin, there is nothing else to own the window and the native path must.
  NoteGpuPluginConfigured(false);
  if (!NativeOwnsPresentation()) {
    std::cerr << "native path declined presentation with no GPU plugin" << std::endl;
    return EXIT_FAILURE;
  }

  // Claiming presentation must not by itself open a window: the window is opened at the frame
  // boundary, when there is a frame to show. EnsureStarted() is what opens it, and in this build it
  // is inert because the native renderer is not linked.
  EnsureStarted();
  PresentFrame();
  if (Started()) {
    std::cerr << "presenter became resident in a build with no native renderer" << std::endl;
    return EXIT_FAILURE;
  }

  // And the decision is not sticky in the wrong direction: resolving it back to "plugin present"
  // returns the display to the plugin.
  NoteGpuPluginConfigured(true);
  if (NativeOwnsPresentation()) {
    std::cerr << "presentation stayed claimed after a GPU plugin was configured" << std::endl;
    return EXIT_FAILURE;
  }

  std::cout << "native presenter policy: ok" << std::endl;
  return EXIT_SUCCESS;
}
