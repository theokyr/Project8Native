// Compiled only into a THPS_P8_PGO=generate build (CMakeLists.txt, codegen round 2026-11-02).
//
// The instrumented player writes its profile counters with the LLVM profile runtime's at-exit hook, but a Deck run never exits: the
// runner stops the title with SIGTERM to its service and then SIGKILL. So when THPS_P8_PGO_DUMP_AT=<seconds> is set, a detached thread
// sleeps that long from process start and then writes the counters once (__llvm_profile_write_file, to LLVM_PROFILE_FILE; %p in the
// name keeps runs apart). The counters are read while the game runs: a few counts in flight may be lost, which a profile tolerates.
// recomp/tools/thp8_pgo.sh sets both variables for its training runs.

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

extern "C" int __llvm_profile_write_file(void);

namespace {

struct PgoTimedDump {
  PgoTimedDump() {
    const char* at = std::getenv("THPS_P8_PGO_DUMP_AT");
    if (at == nullptr || *at == '\0') {
      return;
    }
    const long seconds = std::strtol(at, nullptr, 10);
    if (seconds <= 0) {
      return;
    }
    std::thread([seconds] {
      std::this_thread::sleep_for(std::chrono::seconds(seconds));
      const int rc = __llvm_profile_write_file();
      std::fprintf(stderr, "thps_p8 pgo: profile counters written after %lds (rc %d)\n", seconds, rc);
    }).detach();
  }
};

PgoTimedDump g_pgo_timed_dump;

}  // namespace
