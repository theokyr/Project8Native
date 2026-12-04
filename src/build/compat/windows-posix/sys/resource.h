// Windows port: see thp8_posix.h in this directory (on the include path of the Windows build only).
#pragma once
#include "../thp8_posix.h"
#include <time.h>
#define PRIO_PROCESS 0
#define PRIO_PGRP 1
#define PRIO_USER 2
#define RUSAGE_SELF 0
#define RUSAGE_CHILDREN (-1)
#define RUSAGE_THREAD 1
#define RLIMIT_CORE 4
#define RLIMIT_NOFILE 7
#define RLIMIT_AS 9
#define RLIM_INFINITY (~0ull)
typedef unsigned long long rlim_t;
struct rlimit { rlim_t rlim_cur, rlim_max; };
#ifndef THP8_TIMEVAL_DEFINED
#define THP8_TIMEVAL_DEFINED
struct thp8_timeval { long long tv_sec; long long tv_usec; };
#endif
struct rusage { struct thp8_timeval ru_utime, ru_stime; long ru_maxrss, ru_ixrss, ru_idrss, ru_isrss, ru_minflt, ru_majflt, ru_nswap,
                ru_inblock, ru_oublock, ru_msgsnd, ru_msgrcv, ru_nsignals, ru_nvcsw, ru_nivcsw; };
#ifdef __cplusplus
extern "C" {
#endif
int setpriority(int which, id_t who, int prio);
int getpriority(int which, id_t who);
int getrusage(int who, struct rusage* usage);
int setrlimit(int resource, const struct rlimit* limit);
int getrlimit(int resource, struct rlimit* limit);
#ifdef __cplusplus
}
#endif
