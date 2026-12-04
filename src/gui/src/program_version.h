#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace thps {

enum class ProgramVersionStatus { Available, Missing, Unreadable, Invalid };

std::string_view ProgramVersionStatusName(ProgramVersionStatus status) noexcept;

struct ProfilePathRequest;
class ResolvedProfilePaths;

// The allowlisted program identity captured while the process resolves its
// roots. It deliberately retains values rather than a source path: later
// replacement of build-id.json cannot change this process's version identity.
class ResolvedProgramVersion final {
 public:
  ResolvedProgramVersion(const ResolvedProgramVersion&) = default;
  ResolvedProgramVersion(ResolvedProgramVersion&&) = default;
  ResolvedProgramVersion& operator=(const ResolvedProgramVersion&) = delete;
  ResolvedProgramVersion& operator=(ResolvedProgramVersion&&) = delete;

  ProgramVersionStatus status() const noexcept { return status_; }
  const std::string& version_id() const noexcept { return version_id_; }
  const std::string& build_id() const noexcept { return build_id_; }
  const std::optional<std::string>& program_build_id() const noexcept {
    return program_build_id_;
  }
  const std::optional<std::string>& workspace_rev() const noexcept {
    return workspace_rev_;
  }
  const std::optional<std::string>& sdk_rev() const noexcept {
    return sdk_rev_;
  }
  const std::optional<std::string>& toolchain() const noexcept {
    return toolchain_;
  }
  // The player-facing release version (VERSION at the workspace root, written
  // into build-id.json by the stager). Display only: identity stays version_id.
  const std::optional<std::string>& product_version() const noexcept {
    return product_version_;
  }

 private:
  friend ResolvedProfilePaths ResolveProfilePaths(const ProfilePathRequest&);

  static ResolvedProgramVersion Capture(
      const std::filesystem::path& program_root);

  ResolvedProgramVersion(ProgramVersionStatus status, std::string build_id,
                         std::optional<std::string> program_build_id,
                         std::optional<std::string> workspace_rev,
                         std::optional<std::string> sdk_rev,
                         std::optional<std::string> toolchain,
                         std::optional<std::string> product_version = std::nullopt);

  const ProgramVersionStatus status_;
  const std::string version_id_;
  const std::string build_id_;
  const std::optional<std::string> program_build_id_;
  const std::optional<std::string> workspace_rev_;
  const std::optional<std::string> sdk_rev_;
  const std::optional<std::string> toolchain_;
  const std::optional<std::string> product_version_;
};

}  // namespace thps
