// Windows port: see thp8_posix.h in this directory (on the include path of the Windows build only).
#pragma once
#include "thp8_posix.h"
// posix_spawn on CreateProcess. File actions: only "stdout to a file" (addopen on fd 1) and "stderr to stdout" (adddup2 1 -> 2) and
// closes (ignored: Windows children inherit only handles marked inheritable). Attributes are ignored.
typedef struct { int out_fd_open; char out_path[1024]; int out_flags; int err_to_out; int dup_to_out; } posix_spawn_file_actions_t;
typedef struct { int unused; } posix_spawnattr_t;
#ifdef __cplusplus
extern "C" {
#endif
int posix_spawn_file_actions_init(posix_spawn_file_actions_t* a);
int posix_spawn_file_actions_destroy(posix_spawn_file_actions_t* a);
int posix_spawn_file_actions_addclose(posix_spawn_file_actions_t* a, int fd);
int posix_spawn_file_actions_adddup2(posix_spawn_file_actions_t* a, int fd, int newfd);
int posix_spawn_file_actions_addopen(posix_spawn_file_actions_t* a, int fd, const char* path, int flags, int mode);
int posix_spawn(pid_t* pid, const char* path, const posix_spawn_file_actions_t* actions, const posix_spawnattr_t* attr,
                char* const argv[], char* const envp[]);
int posix_spawnp(pid_t* pid, const char* file, const posix_spawn_file_actions_t* actions, const posix_spawnattr_t* attr,
                 char* const argv[], char* const envp[]);
#ifdef __cplusplus
}
#endif
