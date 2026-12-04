#pragma once
// A backtrace on SIGABRT, written to stderr before the process dies: glibc's heap checks ("free(): invalid pointer", "double free
// detected in tcache 2") abort, and the Deck's stage wrapper disables core dumps (ulimit -c 0), so coredumpctl keeps no stack. Four
// such aborts in the Deck menu on 2026-10-22 (runs smoke-20261022T003236Z, gate-d5-roam, gate-d6-nowarp-2/3) left nothing to read.
// Each frame is printed as module + offset; symbolise on the host with `addr2line -Cfie <stage>/thps_p8_real <offset>`.
// Not async-signal-safe (dladdr, snprintf): acceptable for a process that is already aborting. SIGSEGV is left to the SDK.
#include <csignal>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <execinfo.h>
#include <unistd.h>

namespace thps::abort_backtrace {
inline void Write(const char* text) { [[maybe_unused]] const auto written = ::write(2, text, std::strlen(text)); }
inline void OnAbort(int signal) {
  void* frames[64];
  const int count = ::backtrace(frames, 64);
  Write("native abort backtrace (module+offset; addr2line -Cfie <module> <offset>):\n");
  for (int i = 0; i < count; ++i) {
    Dl_info info{};
    char line[512];
    if (::dladdr(frames[i], &info) != 0 && info.dli_fname != nullptr) {
      const auto offset = static_cast<unsigned long>(static_cast<const char*>(frames[i]) - static_cast<const char*>(info.dli_fbase));
      std::snprintf(line, sizeof line, "  #%02d %s+0x%lx %s\n", i, info.dli_fname, offset, info.dli_sname ? info.dli_sname : "");
    } else {
      std::snprintf(line, sizeof line, "  #%02d %p\n", i, frames[i]);
    }
    Write(line);
  }
  std::signal(signal, SIG_DFL);
  std::raise(signal);
}
inline const bool kInstalled = [] {
  struct sigaction action{};
  action.sa_handler = OnAbort;
  sigemptyset(&action.sa_mask);
  action.sa_flags = SA_RESETHAND;
  return ::sigaction(SIGABRT, &action, nullptr) == 0;
}();
}  // namespace thps::abort_backtrace
