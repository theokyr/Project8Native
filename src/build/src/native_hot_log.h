#pragma once
// native_hot_log_quiet: routine in-level chatter from the hot threads (walk, presenter) logs at info by default and at debug
// (filtered before formatting, so no run.log write) when the cvar is on. Each such write can wait 20-40 ms on ext4's jbd2 commit
// (every 5 s), which is the 5 s drop grid (300-frame round, ab513lq / ab514lq; ab515lg / ab516lg for this lever).
#include <rex/cvar.h>
#include <rex/logging.h>

REXCVAR_DECLARE(bool, native_hot_log_quiet);

#define THPS_HOT_LOG(...)                       \
  do {                                          \
    if (REXCVAR_GET(native_hot_log_quiet))      \
      REXLOG_DEBUG(__VA_ARGS__);                \
    else                                        \
      REXLOG_INFO(__VA_ARGS__);                 \
  } while (0)
