#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace thps::thp8_seed {

// The bundle is selected by a closed product enum. Callers cannot substitute
// paths, sizes, hashes, permissions, or an alternate manifest.
enum class Bundle : std::uint8_t {
  RecompUiSeed = 0,
};

enum class Failure : std::uint8_t {
  None = 0,
  Missing,
  WrongType,
  UnexpectedEntry,
  MultipleLinks,
  WrongSize,
  WrongPermissions,
  WrongHash,
  Io,
};

struct FileDescriptor {
  std::string_view relative_path;
  std::uint64_t size;
  std::string_view sha256;
  std::uint16_t permissions;
};

struct BundleDescriptor {
  Bundle bundle;
  std::string_view stable_id;
  std::string_view subtree;
  std::string_view source_relative_path;
  std::string_view source_sha256;
  std::string_view manifest_relative_path;
  std::string_view manifest_sha256;
  std::span<const FileDescriptor> files;
};

struct PreflightResult {
  bool accepted = false;
  Bundle bundle = Bundle::RecompUiSeed;
  Failure failure = Failure::Io;
  std::string diagnostic;
};

const BundleDescriptor& DescriptorFor(Bundle bundle);

// launch_game_root is the already-resolved game-data authority. All content
// below it is selected by DescriptorFor(bundle). This function performs no
// writes and rejects before a guest command can be submitted.
PreflightResult Preflight(Bundle bundle,
                          const std::filesystem::path& launch_game_root);

}  // namespace thps::thp8_seed
