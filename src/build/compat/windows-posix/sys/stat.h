// Windows port: see thp8_posix.h in this directory (on the include path of the Windows build only).
#pragma once
#include_next <sys/stat.h>
#include "../thp8_posix.h"
// 64-bit sizes: the UCRT's struct stat has a 32-bit st_size.
#define stat _stat64
#define fstat _fstat64
#define lstat _stat64
#ifndef S_IFLNK
#define S_IFLNK 0xA000
#endif
#ifndef S_ISREG
#define S_ISREG(m) (((m) & _S_IFMT) == _S_IFREG)
#define S_ISDIR(m) (((m) & _S_IFMT) == _S_IFDIR)
#define S_ISLNK(m) 0
#define S_ISFIFO(m) (((m) & _S_IFMT) == _S_IFIFO)
#define S_ISCHR(m) (((m) & _S_IFMT) == _S_IFCHR)
#endif
#define S_IRWXU 0700
#define S_IRUSR 0400
#define S_IWUSR 0200
#define S_IXUSR 0100
#define S_IRWXG 0070
#define S_IRGRP 0040
#define S_IWGRP 0020
#define S_IXGRP 0010
#define S_IRWXO 0007
#define S_IROTH 0004
#define S_IWOTH 0002
#define S_IXOTH 0001
typedef unsigned short mode_t;
#ifdef __cplusplus
inline int mkdir(const char* path, int) { return _mkdir(path); }
#endif
