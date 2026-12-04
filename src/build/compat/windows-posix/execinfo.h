// Windows port: see thp8_posix.h in this directory (on the include path of the Windows build only).
#pragma once
#include "thp8_posix.h"
#ifdef __cplusplus
extern "C" {
#endif
int backtrace(void** frames, int count);
char** backtrace_symbols(void* const* frames, int count);
void backtrace_symbols_fd(void* const* frames, int count, int fd);
#ifdef __cplusplus
}
#endif
