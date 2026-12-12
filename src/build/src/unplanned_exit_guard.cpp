// See unplanned_exit_guard.h.
#include "unplanned_exit_guard.h"

#if defined(__linux__)

#include <dlfcn.h>
#include <pthread.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

// THPS_UNPLANNED_EXIT_XLIB: the target links libX11 (the player: the native presenter opens its own display); the
// guard then also replaces libX11's IO error handler. Its unit test builds without it.
#if defined(THPS_UNPLANNED_EXIT_XLIB)
#include <X11/Xlib.h>
#endif

extern "C" int __llvm_profile_write_file(void) __attribute__((weak));

namespace thps::unplanned_exit {
namespace {

using ExitFn = void (*)(int);

// g_hooks and g_libc_exit are written once, before g_armed is published.
std::atomic<bool> g_armed{false};
Hooks g_hooks;
ExitFn g_libc_exit = nullptr;
// One thread ends the run; any other that arrives parks.
std::atomic<bool> g_ending{false};
// The thread that runs the orderly stop is itself inside an exit: the orderly stop cannot finish.
std::atomic<bool> g_orderly_blocked{false};

ExitFn LibcExit() {
  if (!g_libc_exit) g_libc_exit = reinterpret_cast<ExitFn>(dlsym(RTLD_NEXT, "exit"));
  return g_libc_exit;
}

void Describe(char* out, std::size_t size, void* caller) {
  Dl_info info{};
  if (caller && dladdr(caller, &info) && info.dli_fname) {
    const char* base = std::strrchr(info.dli_fname, '/');
    base = base ? base + 1 : info.dli_fname;
    std::snprintf(out, size, "%s+0x%lx", base,
                  static_cast<unsigned long>(static_cast<const char*>(caller) -
                                             static_cast<const char*>(info.dli_fbase)));
  } else {
    std::snprintf(out, size, "%p", caller);
  }
}

// stderr is unbuffered: the line reaches the run's stdio (the Deck's journal) even if the flush below never runs.
void Line(const char* text) {
  std::fprintf(stderr, "thps_p8: %s\n", text);
  if (g_hooks.log) g_hooks.log(g_hooks.context, text);
}

[[noreturn]] void Park() {
  for (;;) pause();
}

[[noreturn]] void End(int status, const char* what, void* caller) {
  char thread[32] = "?";
  pthread_getname_np(pthread_self(), thread, sizeof thread);
  char where[256];
  Describe(where, sizeof where, caller);
  char line[768];
  const bool orderly_thread = g_hooks.on_orderly_thread && g_hooks.on_orderly_thread(g_hooks.context);
  if (orderly_thread) g_orderly_blocked.store(true, std::memory_order_release);
  if (g_ending.exchange(true, std::memory_order_acq_rel)) {
    std::snprintf(line, sizeof line, "unplanned exit: %s from %s on thread %s; another thread is ending the run", what,
                  where, thread);
    Line(line);
    Park();
  }
  std::snprintf(line, sizeof line,
                "unplanned exit: %s from %s on thread %s while the title runs; static destructors are skipped", what,
                where, thread);
  Line(line);
  if (!orderly_thread && g_hooks.request_orderly_stop && g_hooks.request_orderly_stop(g_hooks.context)) {
    Line("unplanned exit: orderly stop requested; waiting for it to end the run");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kOrderlyWaitMs);
    while (std::chrono::steady_clock::now() < deadline && !g_orderly_blocked.load(std::memory_order_acquire))
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    Line(g_orderly_blocked.load(std::memory_order_acquire)
             ? "unplanned exit: the orderly stop's thread is blocked too; ending the run here"
             : "unplanned exit: the orderly stop did not finish in time; ending the run here");
  } else {
    Line(orderly_thread ? "unplanned exit: on the orderly stop's own thread; ending the run here"
                        : "unplanned exit: no orderly stop available; ending the run here");
  }
  std::snprintf(line, sizeof line, "unplanned exit: process ends with status %d", status);
  Line(line);
  if (g_hooks.flush) g_hooks.flush(g_hooks.context);
  if (__llvm_profile_write_file) __llvm_profile_write_file();
  std::fflush(nullptr);
  _exit(status);
}

#if defined(THPS_UNPLANNED_EXIT_XLIB)
// libX11 calls this when a display connection breaks (the display server ended), on whichever thread was talking to
// it. The default handler prints "X connection to <name> broken" and calls exit(1); returning from here does the same.
int OnXIOError(Display* display) {
  const char* name = display ? XDisplayString(display) : nullptr;
  if (!g_armed.load(std::memory_order_acquire)) {
    std::fprintf(stderr, "X connection to %s broken (explicit kill or server shutdown).\n", name ? name : "?");
    exit(1);
  }
  char what[256];
  // The window's display is gone: the player closed the window (Desktop Mode's nested gamescope) or the session
  // ended. A finished run, status 0, as the SIGTERM path reports it.
  std::snprintf(what, sizeof what, "X display %s connection lost", name ? name : "?");
  End(0, what, __builtin_return_address(0));
}
#endif

}  // namespace

void Arm(const Hooks& hooks) {
  if (g_armed.load(std::memory_order_acquire)) return;
  g_hooks = hooks;
  (void)LibcExit();
#if defined(THPS_UNPLANNED_EXIT_XLIB)
  XSetIOErrorHandler(OnXIOError);
#endif
  g_armed.store(true, std::memory_order_release);
}

bool Armed() { return g_armed.load(std::memory_order_acquire); }

namespace detail {
[[noreturn]] void Exit(int status, void* caller) {
  if (g_armed.load(std::memory_order_acquire)) {
    char what[64];
    std::snprintf(what, sizeof what, "exit(%d)", status);
    End(status, what, caller);
  }
  if (ExitFn libc = LibcExit()) libc(status);
  _exit(status);
}
}  // namespace detail

}  // namespace thps::unplanned_exit

// The executable's exit() interposes the C library's for every shared library (libX11, SDL, Vulkan layers and
// drivers), as the executable's operator new does. Not armed, it is the C library's exit.
extern "C" void exit(int status) noexcept {  // noreturn: <stdlib.h> declares it so
  thps::unplanned_exit::detail::Exit(status, __builtin_return_address(0));
}

#else

namespace thps::unplanned_exit {
void Arm(const Hooks&) {}
bool Armed() { return false; }
}  // namespace thps::unplanned_exit

#endif
