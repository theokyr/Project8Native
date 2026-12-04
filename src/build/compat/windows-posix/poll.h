// Windows port: see thp8_posix.h in this directory (on the include path of the Windows build only).
#pragma once
#include "thp8_posix.h"
#include <winsock2.h>
typedef unsigned long nfds_t;
#define poll(fds, n, timeout) WSAPoll((fds), (n), (timeout))
