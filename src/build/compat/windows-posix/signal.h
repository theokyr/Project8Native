// Windows port: see thp8_posix.h in this directory (on the include path of the Windows build only).
#pragma once
#include_next <signal.h>
#include "thp8_posix.h"
// UCRT's signal() fails hard (invalid-parameter handler) for a signal number it does not know, so every call goes through
// thp8_signal, which accepts the Linux numbers below and ignores them.
#ifndef SIGHUP
#define SIGHUP 1
#endif
#ifndef SIGQUIT
#define SIGQUIT 3
#endif
#ifndef SIGTRAP
#define SIGTRAP 5
#endif
#ifndef SIGBUS
#define SIGBUS 7
#endif
#ifndef SIGKILL
#define SIGKILL 9
#endif
#ifndef SIGUSR1
#define SIGUSR1 10
#endif
#ifndef SIGUSR2
#define SIGUSR2 12
#endif
#ifndef SIGPIPE
#define SIGPIPE 13
#endif
#ifndef SIGALRM
#define SIGALRM 14
#endif
#ifndef SIGCHLD
#define SIGCHLD 17
#endif
#ifndef SIGXFSZ
#define SIGXFSZ 25
#endif
#ifndef SIGPROF
#define SIGPROF 27
#endif
#define SA_SIGINFO 4
#define SA_RESTART 0x10000000
#define SA_ONSTACK 0x08000000
#define SA_RESETHAND 0x80000000
#define SA_NODEFER 0x40000000
typedef struct { unsigned long long bits; } sigset_t;
typedef struct { int si_signo, si_errno, si_code; void* si_addr; } siginfo_t;
struct sigaction {
  union { void (*sa_handler)(int); void (*sa_sigaction)(int, siginfo_t*, void*); };
  sigset_t sa_mask;
  int sa_flags;
};
typedef void (*thp8_sighandler_t)(int);
#ifdef __cplusplus
extern "C" {
#endif
int sigaction(int sig, const struct sigaction* action, struct sigaction* old);
int sigemptyset(sigset_t* set);
int sigfillset(sigset_t* set);
int sigaddset(sigset_t* set, int sig);
thp8_sighandler_t thp8_signal(int sig, thp8_sighandler_t handler);
int kill(pid_t pid, int sig);
#ifdef __cplusplus
}
#endif
#ifdef __cplusplus
namespace std { using ::thp8_signal; }
#endif
#define signal(sig, handler) thp8_signal((sig), (handler))
