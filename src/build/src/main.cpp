// thps_p8 - ReXGlue Recompiled Project

#include "thps_p8_init.h"  // generated/default (fork SDK) or generated/upstream (upstream SDK)

#include "abort_backtrace.h"

#include "guest_ring_wait.h"
#include "guest_swap_wait.h"
#include "guest_allocator_observer.h"
#include "guest_foreign_delete_guard.h"
// guest_d3d_buffer_census.h is deliberately NOT included. Its 176 hooks sit on
// D3D9-X functions called up to ~912 times a frame, and even a default-off
// cvar load plus a call indirection on those is not obviously free - the
// accepted player binary must not carry a closed diagnostic's cost. The census
// answered its question (L2 is dead; see deck-perf.md, "L2's producer signal
// is not in D3D9-X") and the header is kept so the result is reproducible:
// add the include, rebuild, run with --guest_d3d_buffer_census=true.
#if defined(THPS_PERF_DIAGNOSTICS) || defined(THPS_NATIVE_REPLACEMENT)
// The hook definitions live in the sibling header; `guest_d3d_census.h` itself now holds the
// five hook *functions* the bridge calls and no `REX_HOOK_RAW` definitions, so both files
// can include it without colliding.
#include "guest_d3d_census_hooks.h"
#include "pakman_trace_hooks.h"
#include "guest_d3d_device_native.h"
#include "guest_d3d_native_submit.h"
#include "guest_d3d_native_present.h"
#endif
#include "guest_render_workload.h"
#include "target_race_probe.h"   // the job-pass body the census hook calls; the target free deferral
#include "flight_hooks.h"
#include "guest_resource_retirement_trace.h"
#include "guest_u8x4_unpack.h"
#include "guest_vertex_unpack.h"
#include "guest_display_aspect.h"
#include "guest_cutscene_clock.h"
#include "guest_xbl_signin.h"
#include "guest_frame_lock_interval.h"
#include "thps_p8_app.h"

#if defined(__linux__)
#include <malloc.h>

namespace {
// The draw hook allocates every draw's record on the guest's thread and the presenter and conversion threads free them, so glibc kept
// trimming the heap top and growing it again (sbrk): allocation was ~20% of the guest thread on a heavy view (perf-look20). Keep freed
// memory, pad growth and keep mid-size blocks off mmap. Measured with GLIBC_TUNABLES first (malloc-1 vs base67-1, same views): 1,200-1,500
// draws 45.8 -> 53.2 scenes/s, 1,500+ 33.5 -> 34.1. Memory grows to the peak working set and stays there; the run cap is 8 GB.
#if !defined(_WIN32)  // glibc only; the Windows heap has no such knobs
const bool g_malloc_tuned = [] {
  mallopt(M_TRIM_THRESHOLD, 1 << 30);
  mallopt(M_TOP_PAD, 256 << 20);
  mallopt(M_MMAP_THRESHOLD, 64 << 20);
  return true;
}();
#endif
}  // namespace
#endif

#if defined(THPS_P8_SDK_UPSTREAM)
namespace {
// REX_TITLE_APP's steps, plus the Source-style +commands of the command line handed to the dev console
// (dev_console.h RunLaunchCommands), which the fork's ReXApp stashed itself.
int ThpsP8Main(ThpsP8App& app, const rex::CLIArgList& args) {
  const auto commands = args.GetLaunchCommands();
  rex::cvar::SetLaunchCommands(std::vector<std::string>(commands.begin(), commands.end()));
  if (app.Init(args) && app.LaunchTitle()) {
    app.Run();
  }
  return app.Shutdown();
}
}  // namespace
REX_TITLE_APP_MAIN(ThpsP8App, ThpsP8Main)
#else
REX_DEFINE_APP(thps_p8, ThpsP8App::Create)
#endif
