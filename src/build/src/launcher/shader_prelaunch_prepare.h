#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace thps::launcher {
struct ShaderPrelaunchPrepareResult {
  std::string status = "rejected";
  std::string error, request_sha256, activation_sha256, pack_sha256;
  std::filesystem::path store;
  std::vector<std::string> game_args;
};

// Explicit owner-approved recipe, never an unknown-profile approval or player
// fallback. The pinned isolated Python worker validates/cooks only a NEW
// candidate. Native byte/catalog validation is NOT independent SPIRV semantic
// validation: pinned worker validation and the final SDK profile gate remain
// mandatory. Runtime paths/stdlib/tool dependencies remain trusted/immutable.
// Worker success + candidate validation precede all live-store writes. Publish
// uses the existing selection lock/CAS contract. A possibly completed replace
// or post-commit failure is commit_uncertain, never rollback or launch consent.
// Rejected pre-commit work may leave private unselected artifacts, not a changed
// active selector. Single-threaded Linux/exclusive-reaper/shared-runner scope.
// Only selected permits a caller to continue, after checking expected store and
// request and reopening ReadShaderSelection (also on every game restart).
ShaderPrelaunchPrepareResult PrepareShaderSelection(
    const std::filesystem::path& recipe_path,
    std::string_view expected_recipe_sha256,
    const std::filesystem::path& new_work_directory,
    const std::filesystem::path& expected_store,
    std::string_view expected_request_sha256,
    bool trust_pinned_worker = false) noexcept;
}  // namespace thps::launcher
