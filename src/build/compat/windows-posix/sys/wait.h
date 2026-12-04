// Windows port: see thp8_posix.h in this directory (on the include path of the Windows build only).
#pragma once
#include "../thp8_posix.h"
#define WNOHANG 1
#define WUNTRACED 2
// The status word: the exit code in bits 8..15 as on Linux; a process ended by TerminateProcess/kill reports "signalled" (low bits 9).
#define WIFEXITED(s) (((s) & 0x7f) == 0)
#define WEXITSTATUS(s) (((s) >> 8) & 0xff)
#define WIFSIGNALED(s) (((s) & 0x7f) != 0 && ((s) & 0x7f) != 0x7f)
#define WTERMSIG(s) ((s) & 0x7f)
#define WIFSTOPPED(s) 0
#define WSTOPSIG(s) 0
#define WCOREDUMP(s) 0
#ifdef __cplusplus
extern "C" {
#endif
pid_t waitpid(pid_t pid, int* status, int options);
#ifdef __cplusplus
}
#endif
