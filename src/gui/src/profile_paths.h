#pragma once

#include "program_version.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace thps {

// Version the spelling rules independently from the settings schema. A future
// migration can therefore reproduce the path selected by an older build.
inline constexpr std::uint32_t kProfilePathSchemaVersion = 1;
inline constexpr std::string_view kDefaultProfileName = "default";

// Converts an untrusted display/profile name to one portable path component.
// The result is never empty, ".", "..", or a Windows device name.
std::string SanitizeProfileLeaf(std::string_view name);

struct ProfilePathRequest {
  std::filesystem::path program_root;

  // Empty values select the existing portable layout. Explicit values make the
  // same resolver usable by a platform shortcut, updater, or test without
  // consulting process state.
  std::filesystem::path game_root;
  std::filesystem::path profiles_root;
  std::string profile_name = std::string(kDefaultProfileName);
  // Where config/install.toml lives. Empty: the program root (a writable
  // install folder; the installed wrapper links its config/ to the user data).
  // A read-only program folder (the AppImage) names the user-data root here.
  std::filesystem::path install_metadata_root;
};

// A process receives this value once, before constructing the guest. The
// fields are private and const, assignment is disabled, and there is no global
// selector: changing profile means constructing a new process/root set.
class ResolvedProfilePaths final {
 public:
  ResolvedProfilePaths(const ResolvedProfilePaths&) = default;
  ResolvedProfilePaths(ResolvedProfilePaths&&) = default;
  ResolvedProfilePaths& operator=(const ResolvedProfilePaths&) = delete;
  ResolvedProfilePaths& operator=(ResolvedProfilePaths&&) = delete;

  const std::filesystem::path& program_root() const { return program_root_; }
  const ResolvedProgramVersion& program_version() const {
    return program_version_;
  }
  const std::filesystem::path& install_metadata_root() const {
    return install_metadata_root_;
  }
  const std::filesystem::path& game_root() const { return game_root_; }
  const std::filesystem::path& profile_root() const { return profile_root_; }
  // Explicit-profile ReXGlue/XAM content is rooted directly here. Empty means
  // legacy runtime authority is unresolved; this never guesses a `saves` path.
  const std::filesystem::path& runtime_user_data_root() const {
    return runtime_user_data_root_;
  }
  // The root shared by every profile of this install/user: the directory that
  // holds the profiles directory in the explicit layout, the portable install
  // directory otherwise. Per-device derived data (the translated shader set)
  // lives here, never inside a profile.
  const std::filesystem::path& shared_user_data_root() const {
    return shared_user_data_root_;
  }
  const std::filesystem::path& settings_file() const { return settings_file_; }
  const std::filesystem::path& diagnostics_root() const {
    return diagnostics_root_;
  }
  const std::filesystem::path& launch_breadcrumb() const {
    return launch_breadcrumb_;
  }
  const std::filesystem::path& runtime_graphics_record() const {
    return runtime_graphics_record_;
  }
  const std::string& profile_name() const { return profile_name_; }
  bool has_explicit_profile_root() const { return explicit_profile_root_; }
  std::uint32_t schema_version() const { return kProfilePathSchemaVersion; }

 private:
  friend ResolvedProfilePaths ResolveProfilePaths(const ProfilePathRequest&);

  ResolvedProfilePaths(std::filesystem::path program_root,
                       ResolvedProgramVersion program_version,
                       std::filesystem::path install_metadata_root,
                       std::filesystem::path game_root,
                       std::filesystem::path profile_root,
                       std::string profile_name, bool explicit_profile_root);

  const std::filesystem::path program_root_;
  const ResolvedProgramVersion program_version_;
  const std::filesystem::path install_metadata_root_;
  const std::filesystem::path game_root_;
  const std::filesystem::path profile_root_;
  const std::filesystem::path runtime_user_data_root_;
  const std::filesystem::path shared_user_data_root_;
  const std::filesystem::path settings_file_;
  const std::filesystem::path diagnostics_root_;
  const std::filesystem::path launch_breadcrumb_;
  const std::filesystem::path runtime_graphics_record_;
  const std::string profile_name_;
  const bool explicit_profile_root_;
};

// Resolves paths without current-directory, environment, or writability probes
// and captures one bounded program identity from program_root/build-id.json.
// The caller supplies the executable/program root.
ResolvedProfilePaths ResolveProfilePaths(const ProfilePathRequest& request);

// The install marker remains program-owned while the selected game tree may be
// external. This consumes an already-resolved root set and never re-resolves.
bool HasInstalledGame(const ResolvedProfilePaths& paths);

}  // namespace thps
