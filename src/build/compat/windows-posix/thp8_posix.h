// thp8_posix.h - the POSIX surface the player, the supervisor and the tools use, on Windows (Windows port, 1.0).
//
// This directory is on the include path of the Windows build ONLY (recomp/build/CMakeLists.txt, if(WIN32)): its unistd.h,
// sched.h, sys/resource.h ... stand in for the Linux headers the shared sources include, so the Linux build compiles exactly
// what it compiled before and the shared sources carry no #ifdef for every include. Headers the UCRT also has (fcntl.h,
// signal.h, sys/stat.h, time.h) are wrappers: #include_next first, then what the UCRT lacks.
//
// What each call does here, honestly:
//   - real equivalents: read/write/close/open (UCRT, binary mode: binmode.obj is linked), pread/pwrite (positional ReadFile/WriteFile),
//     fsync (_commit), ftruncate (_chsize_s), gettid (GetCurrentThreadId), clock_gettime (QPC / precise system time / thread
//     and process times), futex wait/wake (WaitOnAddress / WakeByAddress*), posix_spawn + waitpid (CreateProcess, no file actions
//     beyond stdout/stderr to a file), kill (TerminateProcess; signal 0 probes), pthread_setname_np / getname_np (thread
//     descriptions), sched_setaffinity / getaffinity of the calling thread (first 64 logical CPUs), sched_getcpu, getrusage
//     (times only), setpriority on the calling thread (nice -> thread priority), flock (LockFileEx), backtrace
//     (CaptureStackBackTrace), dladdr (module of an address), dlopen/dlsym (LoadLibrary/GetProcAddress), mmap anonymous
//     (VirtualAlloc), readlink("/proc/self/exe") (GetModuleFileName), getrandom (BCryptGenRandom), setenv/unsetenv.
//   - documented no-ops that report failure the way the callers already handle: sigaction (-1, ENOSYS: no fault pre-handler is
//     installed), prctl (-1, EINVAL), sched_setscheduler (-1, EPERM), sched_setattr / other syscalls (-1, ENOSYS), fork (-1),
//     madvise (0: advice only), setrlimit (0), every other readlink (-1, ENOENT: there is no /proc).
// Nothing here may add a queued frame or change pacing; the Linux scheduling knobs it drops are tuning, not function.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <stddef.h>
#include <stdint.h>
#include <errno.h>
#include <io.h>
#include <process.h>
#include <direct.h>
#include <sys/types.h>

#ifndef THP8_POSIX_TYPES
#define THP8_POSIX_TYPES
typedef intptr_t ssize_t;
typedef int pid_t;
typedef unsigned int uid_t;
typedef unsigned int gid_t;
typedef unsigned int id_t;
typedef unsigned int useconds_t;
typedef int64_t off64_t;
#endif

#ifndef ENOTSUP
#define ENOTSUP 129
#endif

#ifdef __cplusplus
extern "C" {
#endif
struct timespec;
// unistd.h
ssize_t thp8_pread(int fd, void* buffer, size_t count, int64_t offset);
ssize_t thp8_pwrite(int fd, const void* buffer, size_t count, int64_t offset);
int thp8_fsync(int fd);
int thp8_ftruncate(int fd, int64_t length);
pid_t thp8_gettid(void);
pid_t thp8_getppid(void);
int thp8_usleep(useconds_t us);
unsigned thp8_sleep(unsigned seconds);
ssize_t thp8_readlink(const char* path, char* buffer, size_t size);
long thp8_sysconf(int name);
int thp8_setenv(const char* name, const char* value, int overwrite);
int thp8_unsetenv(const char* name);
pid_t thp8_fork(void);
int thp8_kill(pid_t pid, int sig);
// time.h
int thp8_clock_gettime(int clock, struct timespec* ts);
int thp8_nanosleep(const struct timespec* request, struct timespec* remain);
#ifdef __cplusplus
}
#endif
