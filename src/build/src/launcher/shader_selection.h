#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace thps::launcher {

struct ShaderSelectionResult {
  bool ok = false;
  std::string error;
  std::string activation_sha256;
  std::string request_sha256;
  std::string pack_sha256;
  std::string sdk_identity;
  std::vector<std::string> game_args;
};

// Reopen on EVERY launch/restart. Store must be absolute; the store/parent must
// remain owner-controlled.
// The externally expected request authenticates declared catalog/profile/media/
// tool/SDK pins, not independent runtime disc or executable measurements.
// Catalog/pack are byte-hashed, not semantically validated here. The native SDK
// must still validate the pack/profile before guest execution. No tool is run.
// Concurrent selection/file mutation is rejected; a malicious same-uid writer
// is outside the owner-controlled-store contract. Returned paths can change
// after return: the child's mandatory pack SHA check is still authoritative.
// Linux/macOS supported; other platforms fail closed. Errors contain no paths.
ShaderSelectionResult ReadShaderSelection(
    const std::filesystem::path& store,
    std::string_view expected_request_sha256);

}  // namespace thps::launcher
