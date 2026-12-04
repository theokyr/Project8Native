// Windows port: see thp8_posix.h in this directory (on the include path of the Windows build only).
#pragma once
#include "thp8_posix.h"
// Only for the signal pre-handlers, which are never installed on Windows (sigaction fails): the type has to exist to compile.
#define REG_RIP 16
typedef struct { struct { long long gregs[23]; } uc_mcontext; } ucontext_t;
