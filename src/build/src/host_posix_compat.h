#pragma once
// Darwin stand-ins for the Linux thread APIs the player uses only for diagnostics: thread names, thread ids, per-thread CPU time.
// Force-included (-include) into the player, renderer and launcher targets on Apple only (recomp/build/CMakeLists.txt); Linux and
// Windows never see this file. Everything that changes behaviour (scheduling, affinity, futexes, huge pages, the crash handler's
// register read) is a visible #if at its own call site instead.
#if defined(__APPLE__) && defined(__cplusplus)
#include <mach/mach.h>
#include <pthread.h>
#include <sys/resource.h>
#include <sys/types.h>
#include <unistd.h>

#include <cstdint>
#include <cstring>
#include <cerrno>

// Linux gettid(): the kernel thread id. Darwin's 64-bit system-wide thread id, truncated (used only in logs and thread tables).
inline pid_t gettid() noexcept {
  std::uint64_t id = 0;
  pthread_threadid_np(nullptr, &id);
  return static_cast<pid_t>(id);
}

// Linux pthread_setname_np(thread, name). Darwin names only the calling thread; naming another thread is skipped (names are
// diagnostics: Instruments / lldb show the ones threads set themselves).
inline int pthread_setname_np(pthread_t thread, const char* name) noexcept {
  if (pthread_equal(thread, pthread_self())) return ::pthread_setname_np(name);
  return 0;
}

// getrusage(RUSAGE_THREAD, ...): the calling thread's user / system time from Mach thread_info. Other `who` values pass through.
#ifndef RUSAGE_THREAD
#define RUSAGE_THREAD 0x7468
inline int thps_darwin_getrusage(int who, struct rusage* usage) noexcept {
  if (who != RUSAGE_THREAD) return ::getrusage(who, usage);
  *usage = {};
  thread_basic_info_data_t info{};
  mach_msg_type_number_t count = THREAD_BASIC_INFO_COUNT;
  const mach_port_t self = mach_thread_self();
  const kern_return_t kr = thread_info(self, THREAD_BASIC_INFO, reinterpret_cast<thread_info_t>(&info), &count);
  mach_port_deallocate(mach_task_self(), self);
  if (kr != KERN_SUCCESS) return -1;
  usage->ru_utime.tv_sec = info.user_time.seconds;
  usage->ru_utime.tv_usec = info.user_time.microseconds;
  usage->ru_stime.tv_sec = info.system_time.seconds;
  usage->ru_stime.tv_usec = info.system_time.microseconds;
  return 0;
}
#define getrusage(who, usage) thps_darwin_getrusage((who), (usage))
#endif

// setpriority(PRIO_PROCESS, <own tid or 0>, n): on Linux the calling thread's nice value. On Darwin PRIO_PROCESS is the whole process,
// so the calling-thread forms become a thread QoS class instead (n > 0: utility, the "behind the game's own threads" class; the player's
// threads stay at the default). Any other target passes through unchanged.
#include <pthread/qos.h>
inline int thps_darwin_setpriority(int which, id_t who, int prio) noexcept {
  if (which == PRIO_PROCESS && (who == 0 || who == static_cast<id_t>(gettid()))) {
    return pthread_set_qos_class_self_np(prio > 0 ? QOS_CLASS_UTILITY : QOS_CLASS_DEFAULT, 0) == 0 ? 0 : -1;
  }
  return ::setpriority(which, who, prio);
}
#define setpriority(which, who, prio) thps_darwin_setpriority((which), static_cast<id_t>(who), (prio))

// readlink("/proc/self/exe"): the running executable's real path (no /proc on Darwin). Every other path passes through.
#include <mach-o/dyld.h>
#include <climits>
#include <cstdlib>
inline ssize_t thps_darwin_readlink(const char* path, char* buffer, std::size_t size) noexcept {
  if (std::strcmp(path, "/proc/self/exe") != 0) return ::readlink(path, buffer, size);
  char raw[PATH_MAX];
  std::uint32_t raw_size = sizeof raw;
  char resolved[PATH_MAX];
  if (_NSGetExecutablePath(raw, &raw_size) != 0 || ::realpath(raw, resolved) == nullptr) {
    errno = ENOENT;
    return -1;
  }
  const std::size_t length = std::strlen(resolved);
  const std::size_t copied = length < size ? length : size;   // readlink: no terminator, truncated to the buffer
  std::memcpy(buffer, resolved, copied);
  return static_cast<ssize_t>(copied);
}
#define readlink(path, buffer, size) thps_darwin_readlink((path), (buffer), (size))

// The Linux scheduling surface the renderer's optional pinning uses (native_walk_core / native_thread_affinity / core scheduling,
// all off by default). macOS exposes no CPU affinity: every setter fails with ENOSYS, so each feature reports itself unavailable and
// stays off, exactly as on a Linux kernel without it.
#include <sched.h>
#include <sys/sysctl.h>
#include <cerrno>
#include <cstring>
#ifndef CPU_SETSIZE
#define CPU_SETSIZE 1024
struct thps_darwin_cpu_set { std::uint64_t bits[CPU_SETSIZE / 64]; };
typedef thps_darwin_cpu_set cpu_set_t;
#define CPU_ZERO(set) std::memset((set), 0, sizeof(cpu_set_t))
#define CPU_SET(cpu, set) ((set)->bits[std::size_t(cpu) / 64] |= (std::uint64_t(1) << (std::size_t(cpu) % 64)))
#define CPU_CLR(cpu, set) ((set)->bits[std::size_t(cpu) / 64] &= ~(std::uint64_t(1) << (std::size_t(cpu) % 64)))
#define CPU_ISSET(cpu, set) (((set)->bits[std::size_t(cpu) / 64] >> (std::size_t(cpu) % 64)) & 1u)
inline int thps_darwin_cpu_count(const cpu_set_t* set) noexcept {
  int n = 0;
  for (const auto word : set->bits) n += __builtin_popcountll(word);
  return n;
}
#define CPU_COUNT(set) thps_darwin_cpu_count(set)
// Every online CPU (hw.logicalcpu), as Linux reports for an unpinned thread.
inline int sched_getaffinity(pid_t, std::size_t, cpu_set_t* set) noexcept {
  CPU_ZERO(set);
  int cpus = 1;
  std::size_t size = sizeof cpus;
  if (sysctlbyname("hw.logicalcpu", &cpus, &size, nullptr, 0) != 0 || cpus < 1) cpus = 1;
  for (int cpu = 0; cpu < cpus && cpu < CPU_SETSIZE; ++cpu) CPU_SET(cpu, set);
  return 0;
}
inline int sched_setaffinity(pid_t, std::size_t, const cpu_set_t*) noexcept {
  errno = ENOSYS;
  return -1;
}
#endif
#ifndef SCHED_BATCH
#define SCHED_BATCH 3
#define SCHED_IDLE 5
#endif
inline int thps_darwin_sched_setscheduler(pid_t, int, const sched_param*) noexcept {
  errno = ENOSYS;
  return -1;
}
#define sched_setscheduler(pid, policy, param) thps_darwin_sched_setscheduler((pid), (policy), (param))
inline int sched_getcpu() noexcept { return -1; }
// Transparent huge pages: no madvise hint on Darwin; MADV_NORMAL keeps the call a no-op.
#ifndef MADV_HUGEPAGE
#include <sys/mman.h>
#define MADV_HUGEPAGE MADV_NORMAL
#endif
#endif
#if defined(__APPLE__) && defined(__cplusplus)
#include "host_arch_compat.h"
#endif
