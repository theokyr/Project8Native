#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace thps {

inline constexpr unsigned kLauncherProfileMarkerVersion = 1;
inline constexpr std::string_view kLauncherProfileMarkerName = ".thp8-profile";

struct ProfileCatalogEntry {
  std::string name;
  bool active = false;
};

struct ProfileCatalogResult {
  std::vector<ProfileCatalogEntry> entries;
  std::string error;
  bool ok() const { return error.empty(); }
};

struct ProfileCreateResult {
  std::string name;
  std::string error;
  bool ok() const { return error.empty(); }
};

bool IsSafeCatalogProfileLeaf(std::string_view leaf);

// Enumerates only safe direct children anchored by a launcher-owned descriptor.
// The active profile is retained even when it predates that descriptor.
ProfileCatalogResult EnumerateProfiles(const std::filesystem::path& profiles_root,
                                       std::string active_name);

// Atomically reserves the first available "Profile N" directory, then writes
// its versioned descriptor. Existing directories and their contents are never
// opened for writing.
ProfileCreateResult CreateNextProfile(const std::filesystem::path& profiles_root);

}  // namespace thps
