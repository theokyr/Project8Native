#pragma once
#include <cstdint>
#include <optional>

namespace thps::native_renderer {
// Opt-in fixture gate. Expected camera and model basis come from the
// native_capture_pose_camera/native_capture_pose_basis diagnostic cvars.
// Call before dispatching the corresponding retail position/orientation warp.
void ResetNativeCapturePose(float x,float y,float z) noexcept;
bool NativeCapturePoseReady() noexcept;
// Opt-in via native_title_pose_witness. A finite A564/83ED skater draw was
// observed within two GPU frames; combine with independent frontend/load state.
bool NativeCaptureSceneReady() noexcept;
// Call only from the SDK's post-publication observer on the same GPU producer
// thread that invokes NativeTitleGpuJoin. Returns the selected completed cohort
// for the exact last successfully written swap, never a frame-offset guess.
// This read-only query does not arm capture and is empty after failure or stop.
std::optional<uint64_t> NativeTitleOutputCaptureCohort(uint64_t output_swap_serial) noexcept;
}
