#include "common/runtime_graphics_record.h"

#include <filesystem>
#include <fstream>
#include <limits>
#include <string>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

int failures = 0;

void Check(bool condition) {
  if (!condition) ++failures;
}

void Put(const std::filesystem::path& path, std::string_view bytes) {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output << bytes;
}

}  // namespace

int main() {
  using thps::runtime_graphics::Backend;
  using thps::runtime_graphics::Snapshot;
  using thps::runtime_graphics::SourceStatus;

  const Snapshot known(Backend::Vulkan, 0x1002, 0x163f, 3, 100925443,
                       4206873);
  const Snapshot unknown_driver(
      Backend::Vulkan, std::numeric_limits<std::uint32_t>::max(), 0,
      std::nullopt, std::numeric_limits<std::uint32_t>::max(), 0);
  Check(!thps::runtime_graphics::CaptureActiveVulkan(nullptr));
  const thps::runtime_graphics::VulkanProperties active(
      0x1002, 0x163f, 3, 100925443, 4206873);
  const auto captured = thps::runtime_graphics::CaptureActiveVulkan(&active);
  Check(captured && *captured == known);
  Check(thps::runtime_graphics::Serialize(known) ==
        "{\"tool\":\"thps_p8\",\"schema_version\":1,"
        "\"backend\":\"vulkan\",\"vulkan_vendor_id\":4098,"
        "\"vulkan_device_id\":5695,\"vulkan_driver_id\":3,"
        "\"vulkan_driver_version_raw\":100925443,"
        "\"vulkan_api_version_packed\":4206873}\n");
  Check(thps::runtime_graphics::Serialize(unknown_driver).find(
            "\"vulkan_driver_id\":null") != std::string::npos);

  const auto root = std::filesystem::temp_directory_path() /
#ifdef _WIN32
                    "thps-p8-runtime-graphics-record-test";
#else
                    ("thps-p8-runtime-graphics-record-test-" +
                     std::to_string(static_cast<unsigned long long>(::getpid())));
#endif
  std::error_code ec;
  std::filesystem::remove_all(root, ec);
  const auto record = root / "profile" / "logs" / "backend_gpu.json";
  Check(thps::runtime_graphics::Publish(record, known));
  const auto read = thps::runtime_graphics::Read(record);
  Check(read.status == SourceStatus::Available && read.snapshot == known);
#ifndef _WIN32
  struct stat info{};
  Check(::stat(record.c_str(), &info) == 0 && (info.st_mode & 0777) == 0600);
  const auto blocked_temporary = record.parent_path() /
      ("." + record.filename().string() + ".tmp." +
       std::to_string(static_cast<unsigned long long>(::getpid())));
  std::filesystem::create_symlink(record, blocked_temporary);
  Check(!thps::runtime_graphics::Publish(record, unknown_driver));
  const auto retained = thps::runtime_graphics::Read(record);
  Check(retained.snapshot && *retained.snapshot == known);
  std::filesystem::remove(blocked_temporary);
#endif

  Check(thps::runtime_graphics::Publish(record, unknown_driver));
  const auto unknown_read = thps::runtime_graphics::Read(record);
  Check(unknown_read.snapshot && *unknown_read.snapshot == unknown_driver);
  Put(record, thps::runtime_graphics::Serialize(known) + "x");
  Check(thps::runtime_graphics::Read(record).status == SourceStatus::Invalid);
  Put(record,
      "{\"tool\":\"thps_p8\",\"schema_version\":1,"
      "\"backend\":\"vulkan\",\"vulkan_vendor_id\":01,"
      "\"vulkan_device_id\":2,\"vulkan_driver_id\":null,"
      "\"vulkan_driver_version_raw\":3,"
      "\"vulkan_api_version_packed\":4}\n");
  Check(thps::runtime_graphics::Read(record).status == SourceStatus::Invalid);

#ifndef _WIN32
  const auto target = root / "target.json";
  Put(target, thps::runtime_graphics::Serialize(known));
  std::filesystem::remove(record);
  std::filesystem::create_symlink(target, record);
  Check(thps::runtime_graphics::Read(record).status == SourceStatus::Unreadable);
  Check(!thps::runtime_graphics::Publish(record, unknown_driver));
  const auto target_read = thps::runtime_graphics::Read(target);
  Check(target_read.snapshot && *target_read.snapshot == known);

  const auto redirected_root = root / "redirected";
  std::filesystem::create_directories(redirected_root);
  const auto linked_profile = root / "linked-profile";
  std::filesystem::create_directory_symlink(redirected_root, linked_profile);
  const auto redirected_record = linked_profile / "logs" / "backend_gpu.json";
  Check(thps::runtime_graphics::Read(redirected_record).status ==
        SourceStatus::Unreadable);
  Check(!thps::runtime_graphics::Publish(redirected_record, known));
  Check(!std::filesystem::exists(redirected_root / "logs"));
#endif

  std::filesystem::remove_all(root, ec);
  return failures == 0 ? 0 : 1;
}
