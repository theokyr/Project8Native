// Windows port: see thp8_posix.h in this directory (on the include path of the Windows build only).
#pragma once
#include "thp8_posix.h"
#define DT_UNKNOWN 0
#define DT_DIR 4
#define DT_REG 8
#define DT_LNK 10
struct dirent { unsigned char d_type; char d_name[260]; };
typedef struct thp8_DIR DIR;
#ifdef __cplusplus
extern "C" {
#endif
DIR* opendir(const char* path);
struct dirent* readdir(DIR* dir);
int closedir(DIR* dir);
#ifdef __cplusplus
}
#endif
