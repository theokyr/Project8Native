// Small fork names the game reaches through the fork's transitive includes (every fork header pulled in
// rex/bit.h and rex/chrono/clock.h): rex::bit_scan_forward and rex::chrono::Clock (upstream: rex::Clock).
#pragma once
#include <rex/bit.h>
#include <rex/chrono.h>

namespace rex::chrono {
using Clock = ::rex::Clock;
}  // namespace rex::chrono

namespace rex {
// The fork's rex::FlushLogging: flush every sink.
inline void FlushLogging() { ::rex::log::Flush(); }
}  // namespace rex
