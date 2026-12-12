// Unplanned process exit while the title runs (Linux).
//
// The title's orderly stop ends in std::_Exit (ThpsP8App::OnTitleStopping, the settings-menu handoff): no static
// destructor ever runs under the threads that still use those objects. A third-party library that calls exit() while
// the title runs skips all of that. exit() runs the static destructors while the converter, presenter and guest
// threads keep going, and one of them faults on freed memory. Seen in Steam Deck Desktop Mode: closing the nested
// gamescope window kills its Xwayland, libX11's default IO error handler prints "X connection to :1 broken" and calls
// exit(1), and a StreamConverter worker takes SIGSEGV in the destroyed texture table about 25 ms later.
//
// Once armed (at title launch), the guard takes over that exit:
//   * exit() is interposed by the executable (ELF interposition, the same mechanism that replaces operator new);
//   * libX11's IO error handler is replaced, so a lost display is reported as such and ends the run with status 0
//     (the player closed the window; the launcher must not read it as a failed run).
// The calling thread asks for the orderly stop (the SIGTERM path: title terminate on the UI thread, then
// OnTitleStopping) and waits a bounded time for it to end the process. When the orderly stop cannot run - the caller IS
// the UI thread, the watcher is gone, or the wait runs out - the guard ends the process itself: measurement files and
// logs flushed, then _exit with no destructors. Not armed, exit() is the C library's.
#pragma once

namespace thps::unplanned_exit {

struct Hooks {
  void* context = nullptr;
  // Ask for the orderly stop. True when one is (now) on its way and can still finish.
  bool (*request_orderly_stop)(void* context) = nullptr;
  // True on the thread that has to run the orderly stop: waiting there would wait for itself.
  bool (*on_orderly_thread)(void* context) = nullptr;
  // One line for the run's log (the guard also writes it to stderr).
  void (*log)(void* context, const char* line) = nullptr;
  // Measurement files and the log, flushed. Called once, right before the process ends.
  void (*flush)(void* context) = nullptr;
};

// Arms the guard. Called once the title is running (after the termination watcher has started). Linux only; a
// no-op elsewhere.
void Arm(const Hooks& hooks);
bool Armed();

// How long a non-orderly thread waits for the orderly stop before ending the process itself.
inline constexpr int kOrderlyWaitMs = 1500;

}  // namespace thps::unplanned_exit
