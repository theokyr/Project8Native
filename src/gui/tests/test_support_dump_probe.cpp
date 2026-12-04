#include "../src/support_dump_probe.h"

#include <atomic>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

int g_failures = 0;

void Check(bool condition, const char* message) {
  if (condition) return;
  std::cerr << "FAIL: " << message << '\n';
  ++g_failures;
}

std::filesystem::path TemporaryRoot() {
  static std::atomic<unsigned> sequence{0};
  return std::filesystem::temp_directory_path() /
         ("thps-p8-support-dump-probe-test-" +
          std::to_string(sequence.fetch_add(1)));
}

thps::ResolvedProfilePaths Paths(const std::filesystem::path& root) {
  return thps::ResolveProfilePaths({
      .program_root = root / "program owner secret",
      .game_root = root / "game owner secret",
      .profiles_root = root / "profiles owner secret",
      .profile_name = "Owner Profile Secret",
  });
}

thps::SupportDumpProbeResult Probe(
    const thps::ResolvedProfilePaths& paths,
    thps::SupportDumpWorkerResult worker_result) {
  return thps::ProbeSupportDump(
      paths, paths.program_root() / "thps_p8_identify",
      [worker_result = std::move(worker_result)](
          const std::vector<std::string>&, std::size_t) {
        return worker_result;
      });
}

void TestExactCommandAndBound() {
  const auto root = TemporaryRoot();
  const auto paths = Paths(root);
  bool called = false;
  const auto result = thps::ProbeSupportDump(
      paths, root / "worker owner secret",
      [&](const std::vector<std::string>& argv, std::size_t maximum_bytes) {
        called = true;
        Check(argv == std::vector<std::string>{
                          (root / "worker owner secret").string(),
                          "--identify_xex=" +
                              (paths.game_root() / "default.xex").string(),
                          "--json"},
              "probe invokes only the worker and fixed installed XEX");
        Check(maximum_bytes == thps::kSupportDumpMaximumWorkerOutputBytes,
              "probe imposes its own hard worker-output ceiling");
        return thps::SupportDumpWorkerResult{
            .ran = true,
            .exit_code = 0,
            .out = R"({"verdict":"accepted"})",
        };
      });
  Check(called && result.available() &&
            result.verdict() == thps::SupportDumpVerdict::Accepted,
        "canonical accepted worker result becomes a typed verdict");
}

void TestAllCanonicalVerdicts() {
  const auto paths = Paths(TemporaryRoot());
  struct Case {
    std::string_view name;
    thps::SupportDumpVerdict verdict;
    int exit_code;
  };
  for (const Case& test : {
           Case{"accepted", thps::SupportDumpVerdict::Accepted, 0},
           Case{"wrong_build", thps::SupportDumpVerdict::WrongBuild, 1},
           Case{"unknown", thps::SupportDumpVerdict::Unknown, 1},
           Case{"missing", thps::SupportDumpVerdict::Missing, 1},
           Case{"unreadable", thps::SupportDumpVerdict::Unreadable, 1},
       }) {
    const auto result = Probe(
        paths,
        {.ran = true,
         .exit_code = test.exit_code,
         .out = "{\"verdict\":\"" + std::string(test.name) + "\"}"});
    Check(result.available() && result.verdict() == test.verdict &&
              thps::SupportDumpVerdictName(*result.verdict()) == test.name,
          "every canonical worker verdict has one exact typed projection");
  }
}

void TestProtocolFailuresAreUnavailable() {
  const auto paths = Paths(TemporaryRoot());
  for (std::string_view hostile : {
           "",
           R"({"verdict":"accepted"}\n)",
           R"( {"verdict":"accepted"})",
           R"({"verdict":"accepted","verdict":"accepted"})",
           R"({"verdict":"accepted","path":"/home/owner/secret"})",
           R"({"verdict":"accepted","sha256":"secret"})",
           R"({"verdict":"accepted","size":8237056})",
           R"({"verdict":"EXACT"})",
           R"({"verdict":"future"})",
       }) {
    const auto result = Probe(
        paths, {.ran = true, .exit_code = 0, .out = std::string(hostile)});
    Check(!result.available() && !result.verdict(),
          "unknown, duplicate, extended, or noncanonical output is unavailable");
  }

  for (const thps::SupportDumpWorkerResult& failed : {
           thps::SupportDumpWorkerResult{},
           thps::SupportDumpWorkerResult{.ran = true,
                                         .exit_code = -1,
                                         .out = R"({"verdict":"accepted"})"},
           thps::SupportDumpWorkerResult{.ran = true,
                                         .exit_code = 2,
                                         .out = {}},
           thps::SupportDumpWorkerResult{
               .ran = true,
               .exit_code = 0,
               .stdout_overflow = true,
               .out = R"({"verdict":"accepted"})"},
           thps::SupportDumpWorkerResult{
               .ran = true,
               .exit_code = 0,
               .out = std::string(
                   thps::kSupportDumpMaximumWorkerOutputBytes + 1, 'x')},
       }) {
    Check(!Probe(paths, failed).available(),
          "start, abnormal-exit, invalid-CLI, and bound failures are unavailable");
  }
}

void TestExitCodeMustAgreeWithVerdict() {
  const auto paths = Paths(TemporaryRoot());
  Check(!Probe(paths, {.ran = true,
                       .exit_code = 1,
                       .out = R"({"verdict":"accepted"})"})
             .available(),
        "accepted is rejected unless the worker exits zero");
  Check(!Probe(paths, {.ran = true,
                       .exit_code = 0,
                       .out = R"({"verdict":"missing"})"})
             .available(),
        "a nonaccepted subject verdict is rejected unless the worker exits one");
}

}  // namespace

int main() {
  TestExactCommandAndBound();
  TestAllCanonicalVerdicts();
  TestProtocolFailuresAreUnavailable();
  TestExitCodeMustAgreeWithVerdict();
  return g_failures == 0 ? 0 : 1;
}
