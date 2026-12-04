#include "main_iteration_termination.h"
#include <array>
#include <cassert>
#include <iostream>

namespace {
struct Context {
  std::array<std::uint64_t, 256> registers{};
  friend bool operator==(const Context &, const Context &) = default;
};
struct Exit {};
struct Thread {
  bool guest = true, running = true;
  unsigned exits = 0;
  bool is_guest_thread() const { return guest; }
  bool is_running() const { return running; }
  void Exit(int code) { assert(code == 0); ++exits; throw ::Exit{}; }
};
struct Api {
  static inline bool bound = true, return_null = false, terminating = false;
  static inline unsigned checks = 0, lookups = 0;
  static inline Thread thread;
  static inline Context *context = nullptr;
  static bool IsInThread() { return bound; }
  static Thread *GetCurrentThread() {
    ++lookups;
    assert(bound);
    return return_null ? nullptr : &thread;
  }
  static void CheckTitleTermination() {
    ++checks;
    context->registers.fill(0xDEADBEEF);
    if (terminating)
      throw Exit{};
  }
};

struct JobApi : Api {
  static void CheckTitleTermination() {
    ++checks;
    if (terminating)
      throw Exit{};
  }
};
} // namespace

int main() {
  Context context;
  context.registers.fill(0x123456789ABCDEF0);
  const Context before = context;
  Api::context = &context;
  using thps8::main_iteration::CheckTermination;
  for (auto caller : {0ull, 0x8222AB08ull, 0x8222AB10ull, 0x18222AB0Cull})
    CheckTermination<Api>(caller, context);
  assert(Api::checks == 0 && Api::lookups == 0 && context == before);
  Api::bound = false;
  CheckTermination<Api>(0x8222AB0C, context);
  assert(Api::checks == 0 && Api::lookups == 0);
  Api::bound = true;
  Api::return_null = true;
  CheckTermination<Api>(0x8222AB0C, context);
  assert(Api::checks == 0);
  Api::return_null = false;
  Api::thread.guest = false;
  CheckTermination<Api>(0x8222AB0C, context);
  assert(Api::checks == 0);
  Api::thread.guest = true;
  CheckTermination<Api>(0x8222AB0C, context);
  assert(Api::checks == 1 && context == before);
  Api::terminating = true;
  bool escaped = false;
  try {
    CheckTermination<Api>(0x8222AB0C, context);
  } catch (Exit &) {
    escaped = true;
  }
  assert(escaped && Api::checks == 2);
  // Mid-assembly callback has no PPC arguments and leaves preceding condition
  // register storage intact on the SDK's ordinary read-only return path.
  using thps8::main_iteration::CheckJobDrainTermination;
  context = before;
  Api::checks = 0;
  Api::lookups = 0;
  Api::terminating = false;
  Api::bound = false;
  CheckJobDrainTermination<JobApi>();
  assert(Api::checks == 0 && Api::lookups == 0);
  Api::bound = true;
  Api::return_null = true;
  CheckJobDrainTermination<JobApi>();
  assert(Api::checks == 0);
  Api::return_null = false;
  Api::thread.guest = false;
  CheckJobDrainTermination<JobApi>();
  assert(Api::checks == 0);
  Api::thread.guest = true;
  CheckJobDrainTermination<JobApi>();
  assert(Api::checks == 1 && context == before);
  // Both dispatcher and group-completion edges share the same callback;
  // repeated polls must neither consume cancellation nor alter branch state.
  CheckJobDrainTermination<JobApi>();
  assert(Api::checks == 2 && context == before);
  Api::terminating = true;
  escaped = false;
  try {
    CheckJobDrainTermination<JobApi>();
  } catch (Exit &) {
    escaped = true;
  }
  assert(escaped && Api::checks == 3);
  // A delayed guest can reach the same safe point after the SDK has cleared
  // its temporary flag. The accepted process-stop request must still exit it.
  thps8::main_iteration::ProcessStopRequest stop;
  Api::terminating = false;
  context = before;
  CheckTermination<Api>(0x8222AB0C, context, stop);
  assert(Api::checks == 4 && context == before && Api::thread.exits == 0);
  stop.Request();
  for (auto caller : {0ull, 0x8222AB08ull, 0x8222AB10ull, 0x18222AB0Cull})
    CheckTermination<Api>(caller, context, stop);
  assert(Api::checks == 4 && Api::thread.exits == 0 && context == before);
  Api::bound = false;
  CheckTermination<Api>(0x8222AB0C, context, stop);
  CheckJobDrainTermination<JobApi>(stop);
  Api::bound = true;
  Api::return_null = true;
  CheckJobDrainTermination<JobApi>(stop);
  Api::return_null = false;
  Api::thread.guest = false;
  CheckJobDrainTermination<JobApi>(stop);
  Api::thread.guest = true;
  Api::thread.running = false;
  CheckJobDrainTermination<JobApi>(stop);
  assert(Api::thread.exits == 0 && Api::checks == 5 && context == before);
  Api::thread.running = true;
  escaped = false;
  try { CheckTermination<Api>(0x8222AB0C, context, stop); }
  catch (Exit&) { escaped = true; }
  assert(escaped && Api::thread.exits == 1 && Api::checks == 5);
  // The request isn't consumed by the first thread or a redundant request.
  stop.Request();
  escaped = false;
  try { CheckJobDrainTermination<JobApi>(stop); }
  catch (Exit&) { escaped = true; }
  assert(escaped && Api::thread.exits == 2 && Api::checks == 5 && stop.requested());
  std::cout << "main_iteration_termination_test: passed\n";
}
