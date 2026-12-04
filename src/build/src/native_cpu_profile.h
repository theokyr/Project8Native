#pragma once

// An in-process CPU sampling profiler, for the host side of the native path (measurement only; off unless native_cpu_profile is set).
//
// Why it exists: `perf` is not installed, `samply` cannot map its ring buffers under the workstation's perf_event_mlock_kb limit, and the phase timers
// say which stage costs what but not which function inside it. This samples every thread of the process on its own CPU clock (a POSIX timer per thread,
// delivered as SIGPROF to that thread, so idle threads cost nothing and busy ones are sampled in proportion to the CPU they burn), unwinds a few frames
// in the handler, and appends fixed-size records to a file. tools/cpu_profile_report.py resolves them offline against the binary and the maps file.
namespace thps::native_cpu_profile {

// Starts the sampler thread when native_cpu_profile is set. Idempotent; a no-op otherwise and on non-Linux hosts.
void Start();

}  // namespace thps::native_cpu_profile
