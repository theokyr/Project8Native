#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace thps::runtime_graphics {

inline constexpr std::uint32_t kSchemaVersion = 1;
inline constexpr std::size_t kMaximumRecordBytes = 512;

enum class Backend { Vulkan };
enum class SourceStatus { Available, Missing, Unreadable, Invalid };

struct Snapshot {
  Snapshot(Backend backend, std::uint32_t vulkan_vendor_id,
           std::uint32_t vulkan_device_id,
           std::optional<std::uint32_t> vulkan_driver_id,
           std::uint32_t vulkan_driver_version_raw,
           std::uint32_t vulkan_api_version_packed)
      : backend(backend),
        vulkan_vendor_id(vulkan_vendor_id),
        vulkan_device_id(vulkan_device_id),
        vulkan_driver_id(vulkan_driver_id),
        vulkan_driver_version_raw(vulkan_driver_version_raw),
        vulkan_api_version_packed(vulkan_api_version_packed) {}

  Backend backend;
  // Raw Vulkan VkPhysicalDeviceProperties values. api_version_packed uses
  // VK_MAKE_API_VERSION encoding. driver_version_raw is vendor-defined.
  std::uint32_t vulkan_vendor_id;
  std::uint32_t vulkan_device_id;
  std::optional<std::uint32_t> vulkan_driver_id;
  std::uint32_t vulkan_driver_version_raw;
  std::uint32_t vulkan_api_version_packed;

  bool operator==(const Snapshot&) const = default;
};

struct VulkanProperties {
  VulkanProperties(std::uint32_t vendor_id, std::uint32_t device_id,
                   std::optional<std::uint32_t> driver_id,
                   std::uint32_t driver_version_raw,
                   std::uint32_t api_version_packed)
      : vendor_id(vendor_id),
        device_id(device_id),
        driver_id(driver_id),
        driver_version_raw(driver_version_raw),
        api_version_packed(api_version_packed) {}
  std::uint32_t vendor_id;
  std::uint32_t device_id;
  std::optional<std::uint32_t> driver_id;
  std::uint32_t driver_version_raw;
  std::uint32_t api_version_packed;
};

struct ReadResult {
  SourceStatus status = SourceStatus::Missing;
  std::optional<Snapshot> snapshot;
};

std::string_view BackendName(Backend backend) noexcept;
std::string_view SourceStatusName(SourceStatus status) noexcept;
std::optional<Snapshot> CaptureActiveVulkan(
    const VulkanProperties* active_properties) noexcept;

// Canonical product-owned source format. It contains only a closed backend
// enum and numeric GPU identifiers: no paths, names, timestamps, hashes, logs,
// environment, or other free-form input can enter the record.
std::string Serialize(const Snapshot& snapshot);

// Atomically replaces one caller-owned fixed leaf, so observers see the old or
// new complete record. A failure before rename retains the old record. A
// directory-flush failure after rename means replacement occurred but its
// crash durability could not be confirmed. Failure never changes game launch.
bool Publish(const std::filesystem::path& destination,
             const Snapshot& snapshot) noexcept;

// Reads at most kMaximumRecordBytes and accepts only Serialize's schema-1 wire
// shape. It never returns raw source bytes.
ReadResult Read(const std::filesystem::path& source) noexcept;

}  // namespace thps::runtime_graphics
