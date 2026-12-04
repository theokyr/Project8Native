#include "support_dump_probe.h"

#include <array>
#include <string_view>
#include <utility>

namespace thps {
namespace {

struct WireVerdict {
  std::string_view document;
  SupportDumpVerdict verdict;
};

// The worker emits one of these exact documents and nothing else. Exact-byte
// parsing rejects duplicate/unknown fields, alternative JSON types, leading or
// trailing bytes, and any path/hash/size-bearing extension by construction.
constexpr std::array<WireVerdict, 5> kWireVerdicts = {{
    {R"({"verdict":"accepted"})", SupportDumpVerdict::Accepted},
    {R"({"verdict":"wrong_build"})", SupportDumpVerdict::WrongBuild},
    {R"({"verdict":"unknown"})", SupportDumpVerdict::Unknown},
    {R"({"verdict":"missing"})", SupportDumpVerdict::Missing},
    {R"({"verdict":"unreadable"})", SupportDumpVerdict::Unreadable},
}};

}  // namespace

std::string_view SupportDumpVerdictName(SupportDumpVerdict verdict) {
  switch (verdict) {
    case SupportDumpVerdict::Accepted: return "accepted";
    case SupportDumpVerdict::WrongBuild: return "wrong_build";
    case SupportDumpVerdict::Unknown: return "unknown";
    case SupportDumpVerdict::Missing: return "missing";
    case SupportDumpVerdict::Unreadable: return "unreadable";
  }
  return "unknown";
}

SupportDumpProbeResult ProbeSupportDump(
    const ResolvedProfilePaths& paths,
    const std::filesystem::path& identity_worker,
    const SupportDumpWorkerRunner& run_worker) {
  if (!run_worker) return {};
  const std::filesystem::path xex = paths.game_root() / "default.xex";
  const SupportDumpWorkerResult result = run_worker(
      {identity_worker.string(), "--identify_xex=" + xex.string(), "--json"},
      kSupportDumpMaximumWorkerOutputBytes);
  if (!result.ran || result.exit_code < 0 || result.stdout_overflow ||
      result.out.size() > kSupportDumpMaximumWorkerOutputBytes) {
    return {};
  }
  for (const WireVerdict& candidate : kWireVerdicts) {
    if (result.out == candidate.document) {
      const int expected_exit =
          candidate.verdict == SupportDumpVerdict::Accepted ? 0 : 1;
      if (result.exit_code != expected_exit) return {};
      return SupportDumpProbeResult(candidate.verdict);
    }
  }
  return {};
}

}  // namespace thps
