// Authored pre-fork rejection tests only. No child, SDK, GPU or game executes.
#include "../src/launcher/owned_process.h"

#include <cstdio>
#include <functional>
#include <string_view>

namespace {
using namespace thps::launcher::internal;
int failures = 0;
void Reject(const std::function<void()>& run, std::string_view expected) {
  try {
    run();
    std::fprintf(stderr, "FAIL: rejected configuration returned normally\n");
    ++failures;
  } catch (const OwnedProcessFailure& error) {
    if (error.message != expected) {
      std::fprintf(stderr, "FAIL: wrong bounded preflight classification\n");
      ++failures;
    }
  } catch (...) {
    std::fprintf(stderr, "FAIL: unexpected preflight exception\n");
    ++failures;
  }
}
}  // namespace

int main() {
  using namespace thps::launcher::internal;
  const std::filesystem::path log = "/owned-process-authored-no-output/stdio.log";
  const std::vector<std::string> argv = {"/owned-process-authored-no-executable"};
  const std::map<std::string, std::string> env;
  const std::vector<OwnedProcessFileLimit> limits = {{log, 1024}};
  auto run = [&](const std::vector<std::string>& args,
                 const std::map<std::string, std::string>& environment,
                 unsigned seconds, const std::vector<OwnedProcessFileLimit>& files) {
    (void)RunOwnedProcess(args, environment, "/", log, seconds, files);
  };
  Reject([&] { run({}, env, 1, limits); }, "worker argv count bound");
  Reject([&] { run(std::vector<std::string>(129, "argument"), env, 1, limits); },
         "worker argv count bound");
  Reject([&] { run({"relative"}, env, 1, limits); }, "worker absolute bounded paths required");
  Reject([&] { run(argv, env, 0, limits); }, "worker timeout outside bounds");
  Reject([&] { run(argv, env, 3601, limits); }, "worker timeout outside bounds");
  auto nul = argv;
  nul.emplace_back("bad\0argument", 12);
  Reject([&] { run(nul, env, 1, limits); }, "worker argument bound");
  auto large = argv;
  large.emplace_back(8193, 'a');
  Reject([&] { run(large, env, 1, limits); }, "worker argument bound");
  large = argv;
  large.insert(large.end(), 8, std::string(8192, 'a'));
  Reject([&] { run(large, env, 1, limits); }, "worker aggregate argv bound");
  Reject([&] { run(argv, {{"BAD=KEY", "x"}}, 1, limits); }, "worker environment field bound");
  Reject([&] { run(argv, {{"", "x"}}, 1, limits); }, "worker environment field bound");
  Reject([&] { run(argv, {{"LANG", std::string("a\0b", 3)}}, 1, limits); },
         "worker environment field bound");
  std::map<std::string, std::string> many;
  for (unsigned i = 0; i < 65; ++i) many.emplace("KEY" + std::to_string(i), "x");
  Reject([&] { run(argv, many, 1, limits); }, "worker environment count bound");
  many.clear();
  for (unsigned i = 0; i < 4; ++i) many.emplace("KEY" + std::to_string(i), std::string(8192, 'x'));
  Reject([&] { run(argv, many, 1, limits); }, "worker aggregate environment bound");
  Reject([&] { run(argv, env, 1, {}); }, "worker file limit count bound");
  Reject([&] { run(argv, env, 1, {{log, 0}}); }, "worker file limit invalid");
  Reject([&] { run(argv, env, 1, {{log, 2ull * 1024 * 1024 * 1024 + 1}}); },
         "worker file limit invalid");
  Reject([&] { run(argv, env, 1, {{log, 1}, {log, 2}}); }, "worker file limit invalid");
  Reject([&] { run(argv, env, 1, {{"relative", 1}}); }, "worker file limit invalid");
  Reject([&] { run(argv, env, 1, {{"/different/output", 1}}); }, "worker stdio limit required");
  Reject([&] { run(argv, env, 1, std::vector<OwnedProcessFileLimit>(65, {log, 1})); },
         "worker file limit count bound");
  return failures ? 1 : 0;
}
