// Windows port: see thp8_posix.h in this directory (on the include path of the Windows build only).
#pragma once
#include "thp8_posix.h"
typedef void* pthread_t;   // a thread HANDLE (std::thread::native_handle() on the MSVC STL); pthread_self() is the pseudo handle
#ifdef __cplusplus
extern "C" {
#endif
pthread_t pthread_self(void);
int pthread_setname_np(pthread_t thread, const char* name);
int pthread_getname_np(pthread_t thread, char* name, size_t size);
#ifdef __cplusplus
}
#endif
struct sched_param;
#ifdef __cplusplus
extern "C"
#endif
int pthread_setschedparam(pthread_t thread, int policy, const struct sched_param* param);
