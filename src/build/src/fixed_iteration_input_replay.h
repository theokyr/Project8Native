#pragma once

#include "fixed_iteration_input_cache.h"
#include <cstring>

namespace thps8::input {

// The runtime must validate the complete writable guest packet range before
// supplying checked_packet. Null means an SDK-style status-only query.
template <typename Context>
inline void ReplayObservedInput(Context& context, std::uint8_t* checked_packet,
                                const ObservedIterationInputCache::Result& result) {
  if (result.writes_packet && checked_packet)
    std::memcpy(checked_packet, result.packet.data(), result.packet.size());
  // Common title wrapper converts r4 to r5 and passes zero flags in r4; its
  // u32 XAM import returns in r3. Preserve all unrelated registers and LR.
  context.r5.u64 = context.r4.u64;
  context.r4.s64 = 0;
  context.r3.u64 = result.status;
}

}  // namespace thps8::input
