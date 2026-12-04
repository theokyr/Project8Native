// Declarations for the five census hook bodies `title_constant_order_bridge.cpp` calls.
//
// The bridge must not include `guest_d3d_census.h`: that header brings in
// `guest_native_draw_queue.h`, which *defines* its cvars, so a second translation unit including it
// is a duplicate symbol - which is the same structural problem the hooks themselves had. These
// declarations name the functions and nothing else, so the definitions stay in one translation unit
// (`main.cpp`, through `guest_d3d_census_hooks.h`) and the bridge can still call them.
//
// The bodies are the census work that used to be a `REX_HOOK_RAW` for each of these addresses. They
// live as functions because a `REX_HOOK_RAW` and the bridge's `REX_FUNC` for one address are two
// definitions of one symbol, and `THPS_PERF_DIAGNOSTICS` could not be enabled at all until each
// address had exactly one definition that did both jobs.
#pragma once

#include <cstdint>

#include <rex/ppc/context.h>

namespace thps::d3d_census {
// Read-only: notes the call and its arguments.
void hook_sub_82359E88(PPCContext& ctx, uint8_t* base);
void hook_sub_823BC4B8(PPCContext& ctx, uint8_t* base);
void hook_sub_823C1788(PPCContext& ctx, uint8_t* base);
// The draw entry points. True means the guest call should be skipped, which is what the census's
// `guest_d3d_suppress_draws` early return becomes once the body is a function.
bool hook_sub_823B4308(PPCContext& ctx, uint8_t* base);
bool hook_sub_823B4710(PPCContext& ctx, uint8_t* base);
}
