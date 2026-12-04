#include "thp8_seed_preflight.h"

#include <rex/crypto/sha256.h>

#include <array>
#include <fstream>
#include <system_error>
#include <unordered_set>

namespace thps::thp8_seed {
namespace {

constexpr std::array<FileDescriptor, 2> kRecompUiSeedFiles{{
    {"recomp_ui_seed.pak.xen", 4096,
     "71e5684d65597aefdd7acd479394be171060c9ca2b31828e7cce55929edef523",
     0644},
    {"recomp_ui_seed.pab.xen", 16384,
     "d2c8e00252428645328737412324123b0b3fd36d3deaa2b646c02c0e5e6e2633",
     0644},
}};

const BundleDescriptor kRecompUiSeed{
    Bundle::RecompUiSeed,
    "recomp_ui_seed",
    "DATA/thp8/seed",
    "recomp/fixtures/thp8_assets/recomp_ui_seed.json",
    "ece3675b2b79e93050150d3fbda67030e4de30349ffdd7776bc4816e1ac08fba",
    "recomp/fixtures/thp8_assets/expected/recomp_ui_seed/recomp_ui_seed.manifest.json",
    "8b97f827ba59ace05ac3ba9fb8105cc9b9b810d87afb1cf60cb7ec1c29b090c6",
    kRecompUiSeedFiles};

PreflightResult Reject(Bundle bundle, Failure failure, std::string diagnostic) {
  return {false, bundle, failure, std::move(diagnostic)};
}

bool IsDirectoryWithoutLink(const std::filesystem::path& path,
                            std::error_code& error) {
  const auto status = std::filesystem::symlink_status(path, error);
  return !error && status.type() == std::filesystem::file_type::directory;
}

}  // namespace

const BundleDescriptor& DescriptorFor(Bundle bundle) {
  switch (bundle) {
    case Bundle::RecompUiSeed:
      return kRecompUiSeed;
  }
  // A forged enum never selects caller-controlled state.
  return kRecompUiSeed;
}

PreflightResult Preflight(Bundle bundle,
                          const std::filesystem::path& launch_game_root) {
  if (bundle != Bundle::RecompUiSeed) {
    return Reject(Bundle::RecompUiSeed, Failure::WrongType,
                  "unknown THP8 synthetic seed bundle");
  }
  const BundleDescriptor& descriptor = DescriptorFor(bundle);
  std::error_code error;
  if (!IsDirectoryWithoutLink(launch_game_root, error)) {
    return Reject(bundle, error ? Failure::Io : Failure::WrongType,
                  "launch game root is not a real directory");
  }

  // Check every product-owned path component independently: weakly_canonical
  // or a normal open would otherwise follow a substituted directory symlink.
  std::filesystem::path cursor = launch_game_root;
  for (const std::filesystem::path component :
       {std::filesystem::path("DATA"), std::filesystem::path("thp8"),
        std::filesystem::path("seed")}) {
    cursor /= component;
    if (!std::filesystem::exists(std::filesystem::symlink_status(cursor, error))) {
      return Reject(bundle, error ? Failure::Io : Failure::Missing,
                    "seed directory is missing");
    }
    if (error || !IsDirectoryWithoutLink(cursor, error)) {
      return Reject(bundle, error ? Failure::Io : Failure::WrongType,
                    "seed path component is not a real directory");
    }
  }
  const std::filesystem::path subtree = cursor;

  std::unordered_set<std::string> expected;
  for (const FileDescriptor& file : descriptor.files) {
    expected.emplace(file.relative_path);
  }
  std::size_t count = 0;
  for (std::filesystem::directory_iterator it(subtree, error), end;
       !error && it != end; it.increment(error)) {
    ++count;
    const std::string leaf = it->path().filename().string();
    if (!expected.contains(leaf)) {
      return Reject(bundle, Failure::UnexpectedEntry,
                    "seed directory contains an unexpected entry");
    }
  }
  if (error) return Reject(bundle, Failure::Io, "cannot enumerate seed directory");
  if (count != descriptor.files.size()) {
    return Reject(bundle, Failure::Missing, "seed directory inventory is incomplete");
  }

  for (const FileDescriptor& file : descriptor.files) {
    const std::filesystem::path path = subtree / file.relative_path;
    const auto before = std::filesystem::symlink_status(path, error);
    if (error) return Reject(bundle, Failure::Io, "cannot inspect seed file");
    if (before.type() == std::filesystem::file_type::not_found) {
      return Reject(bundle, Failure::Missing, "seed file is missing");
    }
    if (before.type() != std::filesystem::file_type::regular) {
      return Reject(bundle, Failure::WrongType,
                    "seed file is not a real regular file");
    }
    const auto links = std::filesystem::hard_link_count(path, error);
    if (error) return Reject(bundle, Failure::Io, "cannot inspect seed link count");
    if (links != 1) {
      return Reject(bundle, Failure::MultipleLinks,
                    "seed file must have exactly one hard link");
    }
    const auto size = std::filesystem::file_size(path, error);
    if (error) return Reject(bundle, Failure::Io, "cannot inspect seed size");
    if (size != file.size) {
      return Reject(bundle, Failure::WrongSize, "seed file size does not match");
    }
#ifndef _WIN32
    constexpr auto kPermissionMask = std::filesystem::perms::owner_all |
                                     std::filesystem::perms::group_all |
                                     std::filesystem::perms::others_all;
    const auto actual_permissions =
        static_cast<unsigned>(before.permissions() & kPermissionMask);
    if (actual_permissions != file.permissions) {
      return Reject(bundle, Failure::WrongPermissions,
                    "seed file permissions do not match");
    }
#endif
    std::ifstream input(path, std::ios::binary);
    std::string bytes(static_cast<std::size_t>(file.size), '\0');
    input.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    // Reading exactly the known size need not probe one byte beyond the end,
    // so eofbit is not a completion signal here. gcount plus badbit prove the
    // requested bytes were delivered; the post-read stat below rejects a
    // concurrent size change.
    if (input.gcount() != static_cast<std::streamsize>(bytes.size()) ||
        input.bad()) {
      return Reject(bundle, Failure::Io, "cannot read complete seed file");
    }
    if (rex::crypto::sha256(std::string_view(bytes)) != file.sha256) {
      return Reject(bundle, Failure::WrongHash, "seed file hash does not match");
    }
    // Detect ordinary replacement/truncation races around the read. This is a
    // portable best-effort check; callers still consume immediately before
    // guest submission rather than treating the result as a durable token.
    const auto after = std::filesystem::symlink_status(path, error);
    if (error || after.type() != std::filesystem::file_type::regular ||
        std::filesystem::file_size(path, error) != file.size || error) {
      return Reject(bundle, Failure::Io, "seed file changed during preflight");
    }
  }
  return {true, bundle, Failure::None, {}};
}

}  // namespace thps::thp8_seed
