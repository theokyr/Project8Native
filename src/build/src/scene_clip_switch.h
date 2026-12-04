#pragma once
// Whether the scene adapters' NDC clip test is disabled (native_scene_clip_off): a measurement, not a feature. The templates that clip a draw's triangles
// to the six NDC planes are what turn an off-screen draw into a no-op; `no-op: fully clipped environment draw` is the largest refusal by count, and the
// owner's packs show ground and floors missing exactly where it spikes. With this on every triangle is kept, so a draw that comes back with it was culled by
// our clip test rather than finished by the title.
//
// A plain function rather than a REXCVAR_DECLARE: the native renderer library is also built without the runtime's cvar headers (the replay tool), and this
// switch only has to be readable from the adapters. `native_scene_draw.cpp` defines the cvar and answers here.
namespace thps::scene_clip {
bool Disabled() noexcept;
// Shadow casters in front of the projection skip the CPU clip and are clipped by the GPU (native_caster_gpu_clip).
bool CasterGpuClip() noexcept;
// Measurement: invert the casters' CPU front-face test (native_caster_cull_flip).
bool CasterCullFlip() noexcept;
// The emulator's float24 depth trick - a float24 target's viewport depth range halved to [0, 0.5] - for the native passes
// (native_depth_pack_float24). The emulator undoes it in its depth resolve; the native renderer samples its cascades directly.
bool DepthPackFloat24() noexcept;
// Measurement: log each shadow caster draw that covers more than a quarter of its cascade (native_caster_area_log).
bool CasterAreaLog() noexcept;
}  // namespace thps::scene_clip
