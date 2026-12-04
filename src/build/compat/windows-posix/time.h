// Windows port: see thp8_posix.h in this directory (on the include path of the Windows build only).
#pragma once
#include_next <time.h>
#include "thp8_posix.h"
#ifndef CLOCK_REALTIME
#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
#define CLOCK_PROCESS_CPUTIME_ID 2
#define CLOCK_THREAD_CPUTIME_ID 3
#define CLOCK_MONOTONIC_RAW 4
#define CLOCK_REALTIME_COARSE 5
#define CLOCK_MONOTONIC_COARSE 6
#define CLOCK_BOOTTIME 7
#endif
typedef int clockid_t;
#define clock_gettime thp8_clock_gettime
#define nanosleep thp8_nanosleep
#ifdef __cplusplus
inline struct tm* gmtime_r(const time_t* t, struct tm* out) { return gmtime_s(out, t) == 0 ? out : nullptr; }
inline struct tm* localtime_r(const time_t* t, struct tm* out) { return localtime_s(out, t) == 0 ? out : nullptr; }
inline time_t timegm(struct tm* t) { return _mkgmtime(t); }
#endif
