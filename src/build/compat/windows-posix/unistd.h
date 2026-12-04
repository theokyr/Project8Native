// Windows port: see thp8_posix.h in this directory (on the include path of the Windows build only).
#pragma once
#include "thp8_posix.h"
#include <stdlib.h>
#ifndef STDIN_FILENO
#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2
#endif
#ifndef F_OK
#define F_OK 0
#define W_OK 2
#define R_OK 4
#define X_OK 0
#endif
#define _SC_NPROCESSORS_ONLN 84
#define _SC_NPROCESSORS_CONF 83
#define _SC_PAGESIZE 30
#define _SC_PAGE_SIZE _SC_PAGESIZE
#define _SC_CLK_TCK 2
#define pread thp8_pread
#define pwrite thp8_pwrite
#define fsync thp8_fsync
#define fdatasync thp8_fsync
#define ftruncate thp8_ftruncate
#define gettid thp8_gettid
#define getppid thp8_getppid
#define usleep thp8_usleep
#define readlink thp8_readlink
#define sysconf thp8_sysconf
#define setenv thp8_setenv
#define unsetenv thp8_unsetenv
#define fork thp8_fork
#define link thp8_link
#define nice thp8_nice
#ifdef __cplusplus
extern "C" {
#endif
int thp8_link(const char* target, const char* path);   // CreateHardLink
int thp8_nice(int increment);                          // the calling thread's priority (setpriority)
#ifdef __cplusplus
}
#endif
#ifndef environ
#define environ _environ
#endif
