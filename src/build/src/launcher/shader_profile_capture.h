#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace thps::launcher {
struct ShaderProfileCaptureResult {
  bool qualified = false;
  std::string error, status, request_sha256, profile_sha256, result_sha256;
};

// Explicit Linux-only operation; never starts a player or invokes a cooker.
// The request is the externally SHA-pinned canonical V317 JSON contract. The
// caller additionally consents to immutable native paths/dependencies/driver/
// configuration and no session escape, and exclusively owns child reaping.
// No SIGCHLD handler/auto-reaper/concurrent waitpid(-1) or disposition changes.
// Run from a single-threaded supervisor: SIGINT/SIGTERM are temporarily owned
// for cancellation and restored after owned-child cleanup. SIGKILL is outside
// that guarantee. Linux close_range must succeed or child setup fails closed.
// Hashes do not attest the dynamic loader, runtime disc, or a hostile same UID.
// NEW private output only. Failures retain evidence, never overwrite/delete it.
// Successful evidence means bounded process exit, not joined SDK teardown.
// The caller must approve result/profile pins separately before offline cook.
// Errors are bounded constants; unsupported platforms fail without execution.
// Native admitted subset uses UTF8 byte bounds and normalized single-slash
// absolute paths (Python's broader Unicode/leading-double-slash cases reject).
ShaderProfileCaptureResult CaptureShaderProfile(
    const std::filesystem::path& request_path,
    std::string_view expected_request_sha256,
    const std::filesystem::path& output,
    unsigned timeout_seconds = 45,
    bool trust_immutable_bundle = false) noexcept;
}  // namespace thps::launcher
