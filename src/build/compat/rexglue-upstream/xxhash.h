// xxHash on the upstream SDK generation: the prefix installs the headers only (the SDK links xxhash privately and
// exports none of its symbols), so it is compiled header only here. Same XXH3 as the fork's static libxxhash (0.8.x).
#pragma once
#ifndef XXH_INLINE_ALL
#define XXH_INLINE_ALL
#endif
#include_next <xxhash.h>
