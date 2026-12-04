#include "../src/launcher_app.h"

#include <cstdlib>
#include <iostream>
#include <string>

namespace {

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

}  // namespace

int main() {
  thps::PendingPick pending;
  std::string path;
  bool cancelled = true;

  Check(pending.TryBeginRequest(), "first dialog request begins");
  Check(!pending.TryBeginRequest(), "repeat request is rejected while dialog is open");
  pending.Set("disc.iso", false);
  Check(!pending.TryBeginRequest(),
        "request remains busy after callback until result consumption");
  pending.Set("replacement.iso", false);
  Check(pending.Take(&path, &cancelled) && path == "disc.iso" && !cancelled,
        "callback queues exactly one immutable result");
  Check(!pending.Take(&path, &cancelled), "consumed result is removed");
  Check(pending.TryBeginRequest(), "new dialog can begin after result consumption");
  pending.Set({}, true);
  Check(pending.Take(&path, &cancelled) && cancelled,
        "cancel completion follows the same single-flight lifecycle");
  return 0;
}
