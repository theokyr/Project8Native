// Fork header name on the upstream SDK: upstream's rex/memory.h, plus rex::memory::Memory (the fork's rex/memory.h
// pulled in rex/system/xmemory.h). See thp8_fork_api.h.
#pragma once
#include_next <rex/memory.h>
#include "../thp8_fork_api.h"
