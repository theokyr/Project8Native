#include "profile_catalog.h"

#include "profile_paths.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cctype>
#include <fstream>
#include <set>
#include <sstream>
#include <system_error>

namespace thps {
namespace {

constexpr std::size_t kMaximumProfileLeafBytes = 96;
constexpr std::size_t kMaximumCatalogEntries = 128;
constexpr std::size_t kMaximumInspectedChildren = 4096;
constexpr unsigned kMaximumGeneratedProfiles = 10000;

std::string FoldAscii(std::string_view value) {
  std::string folded;
  folded.reserve(value.size());
  for (unsigned char ch : value)
    folded.push_back(static_cast<char>(std::tolower(ch)));
  return folded;
}

bool IsReserved(std::string_view leaf) {
  if (leaf.empty() || leaf.front() == '.') return true;
  const std::string folded = FoldAscii(leaf);
  static constexpr std::array<std::string_view, 8> reserved = {
      "config", "logs", "saves", "game", "cache", "tmp", "temp", "profiles"};
  if (std::find(reserved.begin(), reserved.end(), folded) != reserved.end()) return true;
  return folded.starts_with(".thp8") || folded.ends_with(".tmp") ||
         folded.ends_with(".new") || folded.ends_with(".partial");
}

bool ValidCurrentMigrationMarker(std::string_view bytes) {
  std::istringstream input{std::string(bytes)};
  std::string line;
  if (!std::getline(input, line) ||
      line != "thp8_default_profile_migration = 2" ||
      !std::getline(input, line) ||
      line != "source = \"launcher-and-rexglue-default\"") return false;
  std::set<std::string> paths;
  std::size_t lines = 0;
  while (std::getline(input, line)) {
    if (line.empty() || ++lines > kMaximumInspectedChildren) return false;
    const std::size_t separator = line.find("  ");
    if (separator != 64 || line.size() <= 66 ||
        !std::all_of(line.begin(), line.begin() + 64, [](unsigned char ch) {
          return std::isxdigit(ch) != 0;
        })) return false;
    const std::string_view suffix(line.data() + 66, line.size() - 66);
    const std::size_t colon = suffix.find(':');
    if (colon == std::string_view::npos || colon == 0) return false;
    std::size_t size = 0;
    const auto [end, error] = std::from_chars(
        suffix.data(), suffix.data() + colon, size);
    const std::string path_text(suffix.substr(colon + 1));
    const std::filesystem::path path(path_text);
    if (error != std::errc{} || end != suffix.data() + colon ||
        size != path_text.size() || path.empty() || path.is_absolute() ||
        path.lexically_normal() != path ||
        path == std::filesystem::path(".thp8-default-profile") ||
        !paths.insert(path_text).second)
      return false;
    for (const auto& component : path)
      if (component == "." || component == "..") return false;
  }
  return input.eof();
}

bool RegularMarker(const std::filesystem::path& directory) {
  std::error_code ec;
  const std::filesystem::path profile_marker_path =
      directory / std::string(kLauncherProfileMarkerName);
  const auto profile_marker_status =
      std::filesystem::symlink_status(profile_marker_path, ec);
  if (!ec && std::filesystem::is_regular_file(profile_marker_status)) {
    const auto size = std::filesystem::file_size(profile_marker_path, ec);
    if (ec || size > 64) return false;
    std::ifstream input(profile_marker_path, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(input)), {});
    return (input.good() || input.eof()) &&
           bytes == "thp8_profile = " +
                        std::to_string(kLauncherProfileMarkerVersion) + "\n";
  }
  if (directory.filename().string() != kDefaultProfileName) return false;
  ec.clear();
  const std::filesystem::path migration_marker_path =
      directory / ".thp8-default-profile";
  const auto migration_marker_status =
      std::filesystem::symlink_status(migration_marker_path, ec);
  if (ec || !std::filesystem::is_regular_file(migration_marker_status)) return false;
  const auto size = std::filesystem::file_size(migration_marker_path, ec);
  if (ec || size > 1024 * 1024) return false;
  std::ifstream input(migration_marker_path, std::ios::binary);
  const std::string bytes((std::istreambuf_iterator<char>(input)), {});
  return (input.good() || input.eof()) && ValidCurrentMigrationMarker(bytes);
}

bool DirectChildFoldExists(const std::filesystem::path& root,
                           std::string_view candidate, std::error_code* error) {
  const std::string wanted = FoldAscii(candidate);
  std::size_t inspected = 0;
  for (std::filesystem::directory_iterator it(root, *error), end;
       !*error && it != end; it.increment(*error)) {
    if (++inspected > kMaximumInspectedChildren) {
      *error = std::make_error_code(std::errc::value_too_large);
      return false;
    }
    if (FoldAscii(it->path().filename().string()) == wanted) return true;
  }
  return false;
}

}  // namespace

bool IsSafeCatalogProfileLeaf(std::string_view leaf) {
  return !leaf.empty() && leaf.size() <= kMaximumProfileLeafBytes &&
         leaf != "." && leaf != ".." && !IsReserved(leaf) &&
         SanitizeProfileLeaf(leaf) == leaf;
}

ProfileCatalogResult EnumerateProfiles(const std::filesystem::path& profiles_root,
                                       std::string active_name) {
  ProfileCatalogResult result;
  if (!profiles_root.is_absolute()) {
    result.error = "profiles root is not absolute";
    return result;
  }
  if (!IsSafeCatalogProfileLeaf(active_name)) {
    result.error = "active profile name is unsafe";
    return result;
  }

  std::error_code ec;
  const auto root_status = std::filesystem::symlink_status(profiles_root, ec);
  if (ec || !std::filesystem::is_directory(root_status)) {
    result.error = "profiles root is unavailable or unsafe";
    return result;
  }

  std::size_t inspected = 0;
  for (std::filesystem::directory_iterator it(profiles_root, ec), end;
       !ec && it != end; it.increment(ec)) {
    if (++inspected > kMaximumInspectedChildren) {
      result.error = "profiles root contains too many entries";
      break;
    }
    const std::string leaf = it->path().filename().string();
    if (!IsSafeCatalogProfileLeaf(leaf)) continue;
    std::error_code status_error;
    const auto status = it->symlink_status(status_error);
    if (status_error || !std::filesystem::is_directory(status)) continue;
    if (leaf != active_name && !RegularMarker(it->path())) continue;
    if (result.entries.size() == kMaximumCatalogEntries) {
      result.error = "profile catalog limit reached";
      break;
    }
    result.entries.push_back({leaf, leaf == active_name});
  }
  if (!result.error.empty()) {
    result.entries.clear();
    return result;
  }
  if (ec) {
    result.entries.clear();
    result.error = "cannot enumerate profiles root";
    return result;
  }

  if (std::none_of(result.entries.begin(), result.entries.end(),
                   [](const auto& entry) { return entry.active; })) {
    result.error = "active profile is not a safe direct child";
    return result;
  }
  std::sort(result.entries.begin(), result.entries.end(), [](const auto& a, const auto& b) {
    const std::string af = FoldAscii(a.name), bf = FoldAscii(b.name);
    return af == bf ? a.name < b.name : af < bf;
  });
  for (std::size_t i = 1; i < result.entries.size(); ++i) {
    if (FoldAscii(result.entries[i - 1].name) == FoldAscii(result.entries[i].name)) {
      result.entries.clear();
      result.error = "profile names are ambiguous on case-insensitive filesystems";
      return result;
    }
  }
  return result;
}

ProfileCreateResult CreateNextProfile(const std::filesystem::path& profiles_root) {
  ProfileCreateResult result;
  if (!profiles_root.is_absolute()) {
    result.error = "profiles root is not absolute";
    return result;
  }
  std::error_code ec;
  const auto root_status = std::filesystem::symlink_status(profiles_root, ec);
  if (ec || !std::filesystem::is_directory(root_status)) {
    result.error = "profiles root is unavailable or unsafe";
    return result;
  }
  for (unsigned number = 1; number <= kMaximumGeneratedProfiles; ++number) {
    const std::string name = "Profile " + std::to_string(number);
    const std::filesystem::path directory = profiles_root / name;
    ec.clear();
    if (DirectChildFoldExists(profiles_root, name, &ec)) continue;
    if (ec) {
      result.error = "cannot inspect existing profile names";
      return result;
    }
    if (!std::filesystem::create_directory(directory, ec)) {
      if (!ec || ec == std::errc::file_exists) continue;
      result.error = "cannot reserve a new profile directory";
      return result;
    }
    const std::filesystem::path marker =
        directory / std::string(kLauncherProfileMarkerName);
    {
      std::ofstream output(marker, std::ios::binary | std::ios::out | std::ios::trunc);
      output << "thp8_profile = " << kLauncherProfileMarkerVersion << "\n";
      output.close();
      if (output) {
        result.name = name;
        return result;
      }
    }
    std::filesystem::remove(marker, ec);
    ec.clear();
    std::filesystem::remove(directory, ec);
    result.error = "cannot write the new profile descriptor";
    return result;
  }
  result.error = "profile limit reached";
  return result;
}

}  // namespace thps
