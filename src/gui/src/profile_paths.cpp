#include "profile_paths.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <utility>

namespace thps {
namespace {

bool IsWindowsDeviceName(std::string_view leaf) {
  std::string upper;
  upper.reserve(leaf.size());
  for (const unsigned char ch : leaf) {
    upper.push_back(static_cast<char>(std::toupper(ch)));
  }

  const std::size_t dot = upper.find('.');
  const std::string_view stem(upper.data(), dot == std::string::npos ? upper.size() : dot);
  constexpr std::array<std::string_view, 4> fixed = {"CON", "PRN", "AUX", "NUL"};
  if (std::find(fixed.begin(), fixed.end(), stem) != fixed.end()) return true;
  if (stem.size() == 4 && (stem.starts_with("COM") || stem.starts_with("LPT")) &&
      stem[3] >= '1' && stem[3] <= '9') {
    return true;
  }
  return false;
}

std::filesystem::path Lexical(std::filesystem::path path) {
  return path.lexically_normal();
}

}  // namespace

std::string SanitizeProfileLeaf(std::string_view name) {
  std::string leaf;
  leaf.reserve(name.size());
  bool replacing = false;
  for (const unsigned char ch : name) {
    const bool invalid = ch < 0x20 || ch == 0x7f || ch == '<' || ch == '>' ||
                         ch == ':' || ch == '"' || ch == '/' || ch == '\\' ||
                         ch == '|' || ch == '?' || ch == '*';
    if (invalid) {
      if (!replacing) leaf.push_back('_');
      replacing = true;
    } else {
      leaf.push_back(static_cast<char>(ch));
      replacing = false;
    }
  }

  while (!leaf.empty() && (leaf.back() == ' ' || leaf.back() == '.')) leaf.pop_back();
  if (leaf.empty() || leaf == "." || leaf == "..") leaf = std::string(kDefaultProfileName);
  if (IsWindowsDeviceName(leaf)) leaf.insert(leaf.begin(), '_');
  return leaf;
}

ResolvedProfilePaths::ResolvedProfilePaths(std::filesystem::path program_root,
                                           ResolvedProgramVersion program_version,
                                           std::filesystem::path install_metadata_root,
                                           std::filesystem::path game_root,
                                           std::filesystem::path profile_root,
                                           std::string profile_name,
                                           bool explicit_profile_root)
    : program_root_(std::move(program_root)),
      program_version_(std::move(program_version)),
      install_metadata_root_(std::move(install_metadata_root)),
      game_root_(std::move(game_root)),
      profile_root_(std::move(profile_root)),
      runtime_user_data_root_(explicit_profile_root ? profile_root_
                                                    : std::filesystem::path{}),
      shared_user_data_root_(explicit_profile_root
                                 ? profile_root_.parent_path().parent_path()
                                 : profile_root_),
      settings_file_(profile_root_ / "config" / "settings.toml"),
      diagnostics_root_(profile_root_ / "logs"),
      launch_breadcrumb_(diagnostics_root_ / "last_launch.json"),
      runtime_graphics_record_(diagnostics_root_ / "backend_gpu.json"),
      profile_name_(std::move(profile_name)),
      explicit_profile_root_(explicit_profile_root) {}

ResolvedProfilePaths ResolveProfilePaths(const ProfilePathRequest& request) {
  const std::filesystem::path program_root = Lexical(request.program_root);
  const ResolvedProgramVersion program_version =
      ResolvedProgramVersion::Capture(program_root);
  const std::filesystem::path game_root = request.game_root.empty()
                                              ? Lexical(program_root / "game")
                                              : Lexical(request.game_root);
  const std::string profile_name = request.profiles_root.empty()
                                       ? std::string(kDefaultProfileName)
                                       : SanitizeProfileLeaf(request.profile_name);

  // Existing installs write launcher config/ and logs/ beneath the portable
  // directory. Keep that exact root for the default profile until migration is
  // integrated. The legacy ReXGlue runtime root remains unresolved. New/named
  // profiles require an explicit parent, so this proof contract never guesses
  // a platform-specific writable location.
  const std::filesystem::path profile_root =
      request.profiles_root.empty()
          ? program_root
          : Lexical(request.profiles_root / profile_name);

  // install.toml describes the installed owner-media tree, not a player's
  // settings or runtime user data. It remains shared when an explicit named
  // profile root is selected.
  const std::filesystem::path install_metadata_root =
      request.install_metadata_root.empty()
          ? program_root
          : Lexical(request.install_metadata_root);
  return ResolvedProfilePaths(program_root, program_version, install_metadata_root,
                              game_root, profile_root, profile_name,
                              !request.profiles_root.empty());
}

bool HasInstalledGame(const ResolvedProfilePaths& paths) {
  std::error_code ec;
  const bool marker = std::filesystem::exists(
      paths.install_metadata_root() / "config" / "install.toml", ec);
  if (ec || !marker) return false;
  return std::filesystem::exists(paths.game_root() / "default.xex", ec) && !ec;
}

}  // namespace thps
