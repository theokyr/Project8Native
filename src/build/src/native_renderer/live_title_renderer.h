#pragma once

#include "renderer.h"

#include <filesystem>
#include <span>
#include <vector>

namespace thps::native_renderer {

struct PreparedTitleFrame {
    std::vector<DrawPacket> scene;
    std::vector<DrawPacket> postfx;
    std::vector<DrawPacket> ui;
    std::vector<std::uint32_t> copy_pixel_spirv;
    std::vector<std::uint32_t> gamma_pixel_spirv;
    std::vector<std::uint32_t> gamma_vertex_spirv;
};

// Validate frame identity and ordered scene phases before touching the GPU.
// Returns the number of triangles in the accepted sequence.
std::size_t validate_live_scene_packet_order(std::span<const DrawPacket> pass);
void validate_live_title_phase_order(std::span<const DrawPacket> scene,
                                    std::span<const DrawPacket> postfx,
                                    std::span<const DrawPacket> ui);

// Consume one fully owned frame without consulting capture files. Successive
// calls may share the session and presenter to retain the device, targets and
// swapchain across the title lifetime.
Image render_live_title_frame(PreparedTitleFrame frame, RenderSession& session,
                             WindowPresenter* presenter = nullptr,
                             bool defer_present = false,
                             bool final_readback = true);

// Run the persistent native Vulkan consumer for a title-owned frame stream.
// This API is independent of the replay command-line executable so the title
// lifecycle can own it directly once capture transport is moved in process.
Image render_live_title_stream(const std::filesystem::path& directory);

int native_replay_main(int argc, char** argv);

}
