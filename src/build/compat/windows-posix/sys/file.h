// Windows port: see thp8_posix.h in this directory (on the include path of the Windows build only).
#pragma once
#include "../thp8_posix.h"
#define LOCK_SH 1
#define LOCK_EX 2
#define LOCK_NB 4
#define LOCK_UN 8
#ifdef __cplusplus
extern "C"
#endif
int flock(int fd, int operation);
