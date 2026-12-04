// The scene_clip switches' answers for a binary that does not define them (the renderer's tests, the replay tool): every measurement off,
// the clip on, casters clipped by the GPU: the player's cvar defaults. Weak, so native_scene_draw.cpp's definitions (the cvars) are the ones the player links.
#include "../scene_clip_switch.h"
namespace thps::scene_clip {
__attribute__((weak)) bool Disabled() noexcept { return false; }
__attribute__((weak)) bool CasterGpuClip() noexcept { return true; }
__attribute__((weak)) bool CasterCullFlip() noexcept { return false; }
__attribute__((weak)) bool DepthPackFloat24() noexcept { return false; }
__attribute__((weak)) bool CasterAreaLog() noexcept { return false; }
}  // namespace thps::scene_clip
