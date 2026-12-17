// Graphics preflight: what the native renderer needs from the Vulkan device,
// checked by the launcher before "Prepare graphics" and before Play, so a GPU
// that cannot run the game gets one plain sentence instead of a failed start.
//
// The requirements are the ones the renderer cannot work without:
//   * a Vulkan loader and a physical device (the one Plume's VulkanDevice picks);
//   * Vulkan 1.2 (Plume's instance and allocator, and the translated SPIR-V);
//   * VK_KHR_swapchain (Plume's only required device extension);
//   * VK_EXT_scalar_block_layout with scalarBlockLayout (the translated shaders'
//     constant layout; Plume enables the feature only when the extension is listed);
//   * textureCompressionBC with BC1/BC3/BC5 sampled (the game's textures);
//   * the scene depth format as a sampled depth/stencil attachment with copies:
//     D32_SFLOAT_S8_UINT, or D24_UNORM_S8_UINT when launch.args turns on
//     native_depth_unorm24.
// 2D-array image views (how the translated shaders sample every 2D texture) are
// core Vulkan 1.0 and need no query. Pipeline-level limits are proven per device
// by the pipeline cook, which creates every pipeline the game uses.
//
// SDL-free and UI-free: Evaluate() is pure, so tests feed it fake capabilities.

#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "localization_catalog.h"

namespace thps::graphics_preflight {

enum class Requirement : std::uint8_t {
  VulkanLoader = 0,
  VulkanDevice,
  Vulkan12,
  Swapchain,
  ScalarBlockLayout,
  CompressedTextures,
  DepthFormat,
};

// VkFormatFeatureFlagBits the renderer relies on.
inline constexpr std::uint32_t kSampledImage = 0x1;
inline constexpr std::uint32_t kDepthStencilAttachment = 0x200;
inline constexpr std::uint32_t kTransferSrc = 0x4000;
inline constexpr std::uint32_t kTransferDst = 0x8000;
inline constexpr std::uint32_t kDepthNeeds =
    kSampledImage | kDepthStencilAttachment | kTransferSrc | kTransferDst;
inline constexpr std::uint32_t kCompressedNeeds = kSampledImage | kTransferDst;
inline constexpr std::uint32_t kVulkan12 = (1u << 22) | (2u << 12);

struct Capabilities {
  bool loader = false;  // a Vulkan loader was found and an instance created
  bool device = false;  // a physical device was found
  std::string error;    // why not, for logs
  std::uint32_t vendor_id = 0, device_id = 0, driver_version = 0, api_version = 0;
  std::string device_name;
  bool ext_swapchain = false;
  bool ext_scalar_block_layout = false;
  bool scalar_block_layout = false;     // VkPhysicalDeviceScalarBlockLayoutFeatures
  bool texture_compression_bc = false;  // VkPhysicalDeviceFeatures
  // optimalTilingFeatures
  std::uint32_t d32s8 = 0, d24s8 = 0, bc1 = 0, bc3 = 0, bc5 = 0;
};

struct Result {
  bool ran = false;     // false: the stage does not use the native renderer
  bool passed = true;
  bool faked = false;   // a test override supplied the capabilities
  bool depth_unorm24 = false;
  std::vector<Requirement> missing;
  Capabilities caps;
};

// Reads the device Plume would pick through the Vulkan loader (one instance,
// tens of milliseconds). Never cached here; the launcher keeps its Result.
[[nodiscard]] Capabilities QueryCapabilities();

// Pure: what `caps` lacks for the renderer. `depth_unorm24` selects D24S8.
[[nodiscard]] Result Evaluate(const Capabilities& caps, bool depth_unorm24);

// Test override (THPS_P8_GUI_TEST_GRAPHICS_PROBE): "pass", or "missing:" and a
// comma list of RequirementId values. Capabilities that pass, minus those.
// nullopt for anything else.
[[nodiscard]] std::optional<Capabilities> FakeCapabilities(std::string_view spec);

// Stable id for logs and the support report ("scalar_block_layout", ...).
[[nodiscard]] const char* RequirementId(Requirement requirement) noexcept;

// True when <program_root>/launch.args sets --native_depth_unorm24=true.
[[nodiscard]] bool LaunchArgsUseDepthUnorm24(const std::filesystem::path& program_root);

// The player-facing text: each missing requirement in one sentence, then the
// advice. Empty when the preflight passed or did not run.
[[nodiscard]] std::string ProblemText(const Result& result, const LocalizationCatalog& catalog);
// One line for logs and stderr: "passed (vendor=... device=... api=1.3.x)" or
// "failed: scalar_block_layout, depth_format (...)".
[[nodiscard]] std::string LogLine(const Result& result);

}  // namespace thps::graphics_preflight
