#pragma once
// Darwin has no prctl(2). This stand-in is on the include path of the Apple build only (recomp/build/CMakeLists.txt): every call fails
// with EINVAL, which each caller already treats as "not supported here" (PR_SET_PTRACER for a debugger attach, PR_SCHED_CORE cookies,
// PR_SET_PDEATHSIG for an owned child; macOS has none of them).
#include <cerrno>
#ifndef PR_SET_PDEATHSIG
#define PR_SET_PDEATHSIG 1
#endif
#ifndef PR_SCHED_CORE
#define PR_SCHED_CORE 62
#define PR_SCHED_CORE_GET 0
#define PR_SCHED_CORE_CREATE 1
#define PR_SCHED_CORE_SHARE_TO 2
#define PR_SCHED_CORE_SHARE_FROM 3
#endif
inline int prctl(int, ...) noexcept {
  errno = EINVAL;
  return -1;
}
