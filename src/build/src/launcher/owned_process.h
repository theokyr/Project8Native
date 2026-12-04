#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace thps::launcher::internal {
struct OwnedProcessFileLimit {
  std::filesystem::path path;
  std::uint64_t max_bytes;
};

// Fixed classifications remain allocation-free throughout owned-child cleanup.
struct OwnedProcessResult {
  int returncode = 0;
  bool has_code = false;
  bool cleanup = false;
  bool leftovers = true;
  const char* status = "supervision_error";
};
struct OwnedProcessFailure { const char* message; };

// Internal Linux-only worker primitive. Caller validates and pins executable,
// environment, working/output directory ownership, and every worker input.
// Single-threaded supervisor only: immutable arguments/limits, exclusive child
// reaping, no disposition changes, and no descendant session/group escape.
// One shared single-flight gate owns SIGINT/SIGTERM handlers for ALL callers.
// No native request/pack/profile validation, restart tickets, shell or global
// SHM sweep occurs here. Pre-fork failures throw; after fork every path performs
// retained-leader cleanup before return (unreapable/kernel-stuck tasks fail).
// stdio_log must be NEW and explicitly present once in nonzero bounded limits.
// Monitoring bounds accepted evidence, not a filesystem quota. Missing monitored
// files are allowed; nonregular/oversized/inaccessible files cancel the worker.
// timeout_seconds: 1..3600, then TERM up to1s / KILL up to3s. SIGKILL of the
// supervisor, hostile same-UID mutation and uninterruptible I/O are not covered.
OwnedProcessResult RunOwnedProcess(
    const std::vector<std::string>& argv,
    const std::map<std::string, std::string>& environment,
    const std::filesystem::path& working_directory,
    const std::filesystem::path& stdio_log, unsigned timeout_seconds,
    std::span<const OwnedProcessFileLimit> limits);
}  // namespace thps::launcher::internal
