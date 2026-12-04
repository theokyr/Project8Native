// Windows port: see thp8_posix.h in this directory (on the include path of the Windows build only).
#pragma once
#include "../thp8_posix.h"
#define PR_SET_PDEATHSIG 1
#define PR_SET_NAME 15
#define PR_GET_NAME 16
#define PR_SET_PTRACER 0x59616d61
#define PR_SET_PTRACER_ANY ((unsigned long)-1)
#define PR_SCHED_CORE 62
#ifdef __cplusplus
extern "C"
#endif
int prctl(int option, ...);
