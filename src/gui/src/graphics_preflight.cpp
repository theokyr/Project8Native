#include "graphics_preflight.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>

#include "native_pipeline_cook.h"

namespace fs = std::filesystem;

namespace thps::graphics_preflight {

namespace {

// The few Vulkan declarations the probe needs (Vulkan 1.0/1.1 ABI), so this file
// builds without the Vulkan headers, like native_pipeline_cook.cpp.
#if defined(_WIN32)
#define THPS_PREFLIGHT_VKAPI __stdcall
#else
#define THPS_PREFLIGHT_VKAPI
#endif
using VkResult = std::int32_t;
using PFN_vkVoidFunction = void (*)();
using PFN_GetInstanceProcAddr = PFN_vkVoidFunction(THPS_PREFLIGHT_VKAPI*)(void*, const char*);
struct VkExtensionProperties {
  char extensionName[256];
  std::uint32_t specVersion;
};
struct VkFormatProperties {
  std::uint32_t linearTilingFeatures;
  std::uint32_t optimalTilingFeatures;
  std::uint32_t bufferFeatures;
};
// VkPhysicalDeviceFeatures is 55 VkBool32; textureCompressionBC is member 22.
constexpr int kFeatureCount = 55;
constexpr int kTextureCompressionBC = 22;
struct VkPhysicalDeviceScalarBlockLayoutFeatures {
  std::int32_t sType;  // 1000221000
  void* pNext;
  std::uint32_t scalarBlockLayout;
};
struct VkPhysicalDeviceFeatures2 {
  std::int32_t sType;  // 1000059000
  void* pNext;
  std::uint32_t features[kFeatureCount];
};
using PFN_EnumerateDeviceExtensionProperties =
    VkResult(THPS_PREFLIGHT_VKAPI*)(void*, const char*, std::uint32_t*, VkExtensionProperties*);
using PFN_GetPhysicalDeviceProperties = void(THPS_PREFLIGHT_VKAPI*)(void*, void*);
using PFN_GetPhysicalDeviceFeatures = void(THPS_PREFLIGHT_VKAPI*)(void*, std::uint32_t*);
using PFN_GetPhysicalDeviceFeatures2 = void(THPS_PREFLIGHT_VKAPI*)(void*, VkPhysicalDeviceFeatures2*);
using PFN_GetPhysicalDeviceFormatProperties =
    void(THPS_PREFLIGHT_VKAPI*)(void*, std::int32_t, VkFormatProperties*);

constexpr std::int32_t kFormatD24S8 = 129;  // VK_FORMAT_D24_UNORM_S8_UINT
constexpr std::int32_t kFormatD32S8 = 130;  // VK_FORMAT_D32_SFLOAT_S8_UINT
constexpr std::int32_t kFormatBC1 = 133;    // VK_FORMAT_BC1_RGBA_UNORM_BLOCK
constexpr std::int32_t kFormatBC3 = 137;    // VK_FORMAT_BC3_UNORM_BLOCK
constexpr std::int32_t kFormatBC5 = 141;    // VK_FORMAT_BC5_UNORM_BLOCK

constexpr Requirement kAll[] = {Requirement::VulkanLoader,      Requirement::VulkanDevice,
                                Requirement::Vulkan12,          Requirement::Swapchain,
                                Requirement::ScalarBlockLayout, Requirement::CompressedTextures,
                                Requirement::DepthFormat};

bool Has(std::uint32_t flags, std::uint32_t needed) { return (flags & needed) == needed; }

std::string ApiText(std::uint32_t packed) {
  return std::to_string(packed >> 22) + "." + std::to_string((packed >> 12) & 0x3ff) + "." +
         std::to_string(packed & 0xfff);
}

}  // namespace

const char* RequirementId(Requirement requirement) noexcept {
  switch (requirement) {
    case Requirement::VulkanLoader: return "vulkan_driver";
    case Requirement::VulkanDevice: return "vulkan_device";
    case Requirement::Vulkan12: return "vulkan_1_2";
    case Requirement::Swapchain: return "swapchain";
    case Requirement::ScalarBlockLayout: return "scalar_block_layout";
    case Requirement::CompressedTextures: return "compressed_textures";
    case Requirement::DepthFormat: return "depth_format";
  }
  return "unknown";
}

Capabilities QueryCapabilities() {
  Capabilities caps;
  std::string error;
  const auto identity = pipeline_cook::VisitVulkanDevice(
      [&](void* proc, void* instance, void* device) {
        auto get = reinterpret_cast<PFN_GetInstanceProcAddr>(proc);
        const auto load = [&](const char* name) { return get(instance, name); };
        auto extensions = reinterpret_cast<PFN_EnumerateDeviceExtensionProperties>(
            load("vkEnumerateDeviceExtensionProperties"));
        auto properties =
            reinterpret_cast<PFN_GetPhysicalDeviceProperties>(load("vkGetPhysicalDeviceProperties"));
        auto features =
            reinterpret_cast<PFN_GetPhysicalDeviceFeatures>(load("vkGetPhysicalDeviceFeatures"));
        auto features2 =
            reinterpret_cast<PFN_GetPhysicalDeviceFeatures2>(load("vkGetPhysicalDeviceFeatures2"));
        auto formats = reinterpret_cast<PFN_GetPhysicalDeviceFormatProperties>(
            load("vkGetPhysicalDeviceFormatProperties"));
        if (properties) {
          alignas(16) unsigned char storage[4096] = {};
          properties(device, storage);
          std::memcpy(&caps.api_version, storage, sizeof caps.api_version);
        }
        if (extensions) {
          std::uint32_t count = 0;
          if (extensions(device, nullptr, &count, nullptr) == 0 && count > 0) {
            std::vector<VkExtensionProperties> list(count);
            const VkResult listed = extensions(device, nullptr, &count, list.data());
            if (listed == 0 || listed == 5) {  // VK_INCOMPLETE still fills what fits
              list.resize(count);
              for (VkExtensionProperties& e : list) {
                e.extensionName[255] = '\0';
                const std::string_view name(e.extensionName);
                if (name == "VK_KHR_swapchain") caps.ext_swapchain = true;
                if (name == "VK_EXT_scalar_block_layout") caps.ext_scalar_block_layout = true;
              }
            }
          }
        }
        if (features) {
          std::uint32_t all[kFeatureCount] = {};
          features(device, all);
          caps.texture_compression_bc = all[kTextureCompressionBC] != 0;
        }
        // vkGetPhysicalDeviceFeatures2 is core 1.1: only on a device that has it.
        if (features2 && caps.api_version >= ((1u << 22) | (1u << 12))) {
          VkPhysicalDeviceScalarBlockLayoutFeatures scalar{1000221000, nullptr, 0};
          VkPhysicalDeviceFeatures2 chain{1000059000, &scalar, {}};
          features2(device, &chain);
          caps.scalar_block_layout = scalar.scalarBlockLayout != 0;
        }
        if (formats) {
          const auto optimal = [&](std::int32_t format) {
            VkFormatProperties props{};
            formats(device, format, &props);
            return props.optimalTilingFeatures;
          };
          caps.d32s8 = optimal(kFormatD32S8);
          caps.d24s8 = optimal(kFormatD24S8);
          caps.bc1 = optimal(kFormatBC1);
          caps.bc3 = optimal(kFormatBC3);
          caps.bc5 = optimal(kFormatBC5);
        }
      },
      &error);
  if (!identity) {
    caps.error = error;
    // No loader, or one with no driver behind it (vkCreateInstance fails), reads
    // the same to a player: there is no Vulkan driver.
    caps.loader = error.rfind("no Vulkan physical device", 0) == 0;
    caps.device = false;
    return caps;
  }
  caps.loader = caps.device = true;
  caps.vendor_id = identity->vendor_id;
  caps.device_id = identity->device_id;
  caps.driver_version = identity->driver_version;
  caps.device_name = identity->name;
  return caps;
}

Result Evaluate(const Capabilities& caps, bool depth_unorm24) {
  Result result;
  result.ran = true;
  result.caps = caps;
  result.depth_unorm24 = depth_unorm24;
  const auto miss = [&](Requirement r) { result.missing.push_back(r); };
  if (!caps.loader) {
    miss(Requirement::VulkanLoader);
  } else if (!caps.device) {
    miss(Requirement::VulkanDevice);
  } else {
    if (caps.api_version < kVulkan12) miss(Requirement::Vulkan12);
    if (!caps.ext_swapchain) miss(Requirement::Swapchain);
    if (!caps.ext_scalar_block_layout || !caps.scalar_block_layout)
      miss(Requirement::ScalarBlockLayout);
    if (!caps.texture_compression_bc || !Has(caps.bc1, kCompressedNeeds) ||
        !Has(caps.bc3, kCompressedNeeds) || !Has(caps.bc5, kCompressedNeeds))
      miss(Requirement::CompressedTextures);
    if (!Has(depth_unorm24 ? caps.d24s8 : caps.d32s8, kDepthNeeds)) miss(Requirement::DepthFormat);
  }
  result.passed = result.missing.empty();
  return result;
}

std::optional<Capabilities> FakeCapabilities(std::string_view spec) {
  Capabilities caps;
  caps.loader = caps.device = true;
  caps.vendor_id = 0x1002;
  caps.device_id = 0x163f;
  caps.api_version = (1u << 22) | (3u << 12) | 289;
  caps.device_name = "Test GPU";
  caps.ext_swapchain = caps.ext_scalar_block_layout = caps.scalar_block_layout = true;
  caps.texture_compression_bc = true;
  caps.d32s8 = caps.d24s8 = kDepthNeeds;
  caps.bc1 = caps.bc3 = caps.bc5 = kCompressedNeeds;
  if (spec == "pass") return caps;
  constexpr std::string_view kPrefix = "missing:";
  if (spec.substr(0, kPrefix.size()) != kPrefix) return std::nullopt;
  std::string_view rest = spec.substr(kPrefix.size());
  while (!rest.empty()) {
    const std::size_t comma = rest.find(',');
    const std::string_view id = rest.substr(0, comma);
    rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
    bool known = false;
    for (Requirement r : kAll) {
      if (id != RequirementId(r)) continue;
      known = true;
      switch (r) {
        case Requirement::VulkanLoader: caps.loader = false; [[fallthrough]];
        case Requirement::VulkanDevice: caps.device = false; break;
        case Requirement::Vulkan12: caps.api_version = (1u << 22) | (1u << 12); break;
        case Requirement::Swapchain: caps.ext_swapchain = false; break;
        case Requirement::ScalarBlockLayout: caps.scalar_block_layout = false; break;
        case Requirement::CompressedTextures: caps.texture_compression_bc = false; break;
        case Requirement::DepthFormat: caps.d32s8 = caps.d24s8 = 0; break;
      }
    }
    if (!known) return std::nullopt;
  }
  return caps;
}

bool LaunchArgsUseDepthUnorm24(const fs::path& program_root) {
  std::ifstream in(program_root / "launch.args");
  if (!in) return false;
  bool on = false;
  for (std::string line; std::getline(in, line);) {
    const auto first = line.find_first_not_of(" \t");
    if (first == std::string::npos || line[first] == '#') continue;
    std::string word = line.substr(first);
    while (!word.empty() && (word.back() == '\r' || word.back() == ' ' || word.back() == '\t'))
      word.pop_back();
    if (word == "--native_depth_unorm24=true" || word == "--native_depth_unorm24") on = true;
    else if (word == "--native_depth_unorm24=false") on = false;  // the last one wins
  }
  return on;
}

std::string ProblemText(const Result& result, const LocalizationCatalog& catalog) {
  if (!result.ran || result.passed) return {};
  std::string text;
  for (Requirement r : result.missing) {
    const std::string key = std::string("launcher.graphics.missing.") + RequirementId(r);
    std::string sentence;
    if (r == Requirement::Vulkan12)
      sentence = catalog.Format(key, {{"version", ApiText(result.caps.api_version)}});
    else if (r == Requirement::DepthFormat)
      sentence = catalog.Format(
          key, {{"format", result.depth_unorm24 ? "D24_UNORM_S8_UINT" : "D32_SFLOAT_S8_UINT"}});
    else
      sentence = catalog.Translate(key);
    if (!text.empty()) text += " ";
    text += sentence;
  }
  if (result.caps.device && !result.caps.device_name.empty())
    text += " " + catalog.Format("launcher.graphics.device", {{"name", result.caps.device_name}});
  text += " " + catalog.Translate("launcher.graphics.advice");
  return text;
}

std::string LogLine(const Result& result) {
  if (!result.ran) return "not run";
  const Capabilities& c = result.caps;
  char ids[64];
  std::snprintf(ids, sizeof ids, "vendor=%04x device=%04x", c.vendor_id, c.device_id);
  std::string detail = c.device ? std::string(ids) + " api=" + ApiText(c.api_version) +
                                      " name=\"" + c.device_name + "\""
                                : c.error;
  if (result.faked) detail += " (test override)";
  if (result.passed) return "passed (" + detail + ")";
  std::string line = "failed:";
  for (std::size_t i = 0; i < result.missing.size(); ++i)
    line += std::string(i ? ", " : " ") + RequirementId(result.missing[i]);
  return line + " (" + detail + ")";
}

}  // namespace thps::graphics_preflight
