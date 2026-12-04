// Fork header name on the upstream SDK: upstream's rex/ppc/stack.h plus the fork's stack_push / stack_guard
// (thp8_fork_ppc.h).
#pragma once
#include_next <rex/ppc/stack.h>
#include "../../thp8_fork_ppc.h"
