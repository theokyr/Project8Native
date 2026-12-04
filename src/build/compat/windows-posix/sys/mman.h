// Windows port: see thp8_posix.h in this directory (on the include path of the Windows build only).
#pragma once
#include "../thp8_posix.h"
#define PROT_NONE 0
#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4
#define MAP_SHARED 1
#define MAP_PRIVATE 2
#define MAP_FIXED 0x10
#define MAP_ANONYMOUS 0x20
#define MAP_ANON MAP_ANONYMOUS
#define MAP_NORESERVE 0x4000
#define MAP_POPULATE 0x8000
#define MAP_FAILED ((void*)-1)
#define MADV_NORMAL 0
#define MADV_RANDOM 1
#define MADV_SEQUENTIAL 2
#define MADV_WILLNEED 3
#define MADV_DONTNEED 4
#define MADV_HUGEPAGE 14
#define MADV_NOHUGEPAGE 15
#ifdef __cplusplus
extern "C" {
#endif
// Anonymous mappings only (VirtualAlloc reserve + commit); munmap releases a whole mapping made here (a partial unmap is refused).
void* mmap(void* address, size_t length, int prot, int flags, int fd, int64_t offset);
int munmap(void* address, size_t length);
int madvise(void* address, size_t length, int advice);
int mprotect(void* address, size_t length, int prot);
#ifdef __cplusplus
}
#endif
