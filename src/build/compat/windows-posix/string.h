// Windows port: see thp8_posix.h in this directory (on the include path of the Windows build only).
#pragma once
#include_next <string.h>
#ifdef __cplusplus
extern "C"
#endif
void* memmem(const void* haystack, size_t haystack_size, const void* needle, size_t needle_size);
