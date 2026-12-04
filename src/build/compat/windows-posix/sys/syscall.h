// Windows port: see thp8_posix.h in this directory (on the include path of the Windows build only).
#pragma once
#include "../thp8_posix.h"
#define SYS_futex 202
#define SYS_gettid 186
#define SYS_sched_setattr 314
#define SYS_close_range 436
#define SYS_tgkill 234
#ifdef __cplusplus
extern "C"
#endif
long syscall(long number, ...);
