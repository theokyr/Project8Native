// Windows port: see thp8_posix.h in this directory (on the include path of the Windows build only).
#pragma once
#include "thp8_posix.h"
#define SCHED_OTHER 0
#define SCHED_FIFO 1
#define SCHED_RR 2
#define SCHED_BATCH 3
#define SCHED_IDLE 5
struct sched_param { int sched_priority; };
#define CPU_SETSIZE 1024
typedef struct { uint64_t bits[CPU_SETSIZE / 64]; } cpu_set_t;
#define CPU_ZERO(set) do { for (int thp8_i = 0; thp8_i < CPU_SETSIZE / 64; ++thp8_i) (set)->bits[thp8_i] = 0; } while (0)
#define CPU_SET(cpu, set) ((set)->bits[(cpu) / 64] |= (1ull << ((cpu) % 64)))
#define CPU_CLR(cpu, set) ((set)->bits[(cpu) / 64] &= ~(1ull << ((cpu) % 64)))
#define CPU_ISSET(cpu, set) (((set)->bits[(cpu) / 64] >> ((cpu) % 64)) & 1ull)
#define CPU_COUNT(set) thp8_cpu_count(set)
#ifdef __cplusplus
extern "C" {
#endif
int thp8_cpu_count(const cpu_set_t* set);
int sched_setscheduler(pid_t pid, int policy, const struct sched_param* param);
int sched_getscheduler(pid_t pid);
int sched_setaffinity(pid_t pid, size_t size, const cpu_set_t* set);
int sched_getaffinity(pid_t pid, size_t size, cpu_set_t* set);
int sched_getcpu(void);
int sched_yield(void);
#ifdef __cplusplus
}
#endif
