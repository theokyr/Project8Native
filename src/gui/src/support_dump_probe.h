#pragma once

#include "profile_paths.h"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace thps {

enum class SupportDumpVerdict {
  Accepted,
  WrongBuild,
  Unknown,
  Missing,
  Unreadable,
};

struct SupportDumpWorkerResult {
  bool ran = false;
  int exit_code = -1;
  bool stdout_overflow = false;
  std::string out;
};

using SupportDumpWorkerRunner = std::function<SupportDumpWorkerResult(
    const std::vector<std::string>& argv, std::size_t maximum_stdout_bytes)>;

// A closed typed projection of the installed-dump worker. Unavailable means
// the worker could not be started, did not exit normally and successfully, or
// violated its exact bounded protocol. It never carries worker bytes or paths.
class SupportDumpProbeResult final {
 public:
  SupportDumpProbeResult() = default;

  [[nodiscard]] bool available() const noexcept { return verdict_.has_value(); }
  [[nodiscard]] std::optional<SupportDumpVerdict> verdict() const noexcept {
    return verdict_;
  }

 private:
  explicit SupportDumpProbeResult(SupportDumpVerdict verdict)
      : verdict_(verdict) {}

  std::optional<SupportDumpVerdict> verdict_;

  friend SupportDumpProbeResult ProbeSupportDump(
      const ResolvedProfilePaths&, const std::filesystem::path&,
      const SupportDumpWorkerRunner&);
};

inline constexpr std::size_t kSupportDumpMaximumWorkerOutputBytes = 64;

// Probes exactly <game_root>/default.xex using the packaged identity worker.
// The caller supplies the already platform-resolved sibling executable and a
// bounded argv runner, keeping the parser independently testable and the path
// choice impossible to override through report data.
SupportDumpProbeResult ProbeSupportDump(
    const ResolvedProfilePaths& paths,
    const std::filesystem::path& identity_worker,
    const SupportDumpWorkerRunner& run_worker);

std::string_view SupportDumpVerdictName(SupportDumpVerdict verdict);

}  // namespace thps
