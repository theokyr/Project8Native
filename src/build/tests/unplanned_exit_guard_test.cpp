// unplanned_exit_guard: an exit() while armed ends the process with the caller's status and without the atexit
// handlers (the static destructors' list); not armed, exit() is the C library's. Each case runs in a forked child.
#include "unplanned_exit_guard.h"

#include <sys/wait.h>
#include <unistd.h>

#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

namespace {

int g_out = -1;  // the child's end of the pipe

void Note(const char* text) { (void)!write(g_out, text, std::strlen(text)); }

struct Outcome {
  int status = -1;
  std::string notes;
  double seconds = 0;
};

template <typename F>
Outcome RunChild(F&& body) {
  int fds[2];
  assert(pipe(fds) == 0);
  const auto start = std::chrono::steady_clock::now();
  const pid_t pid = fork();
  assert(pid >= 0);
  if (pid == 0) {
    close(fds[0]);
    g_out = fds[1];
    std::atexit([] { Note("A"); });  // stands in for a static destructor
    body();
    _exit(99);  // body must not return
  }
  close(fds[1]);
  Outcome out;
  char buffer[64];
  for (ssize_t n; (n = read(fds[0], buffer, sizeof buffer)) > 0;) out.notes.append(buffer, std::size_t(n));
  close(fds[0]);
  int status = 0;
  assert(waitpid(pid, &status, 0) == pid);
  out.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  out.status = WIFEXITED(status) ? WEXITSTATUS(status) : 1000 + WTERMSIG(status);
  return out;
}

thps::unplanned_exit::Hooks BaseHooks() {
  thps::unplanned_exit::Hooks hooks;
  hooks.flush = [](void*) { Note("F"); };
  return hooks;
}

// exit() from another thread, as libX11 calls it from whichever thread hit the broken connection.
[[noreturn]] void ExitFromThread(int status) {
  std::thread([status] { std::exit(status); }).join();
  _exit(98);
}

}  // namespace

int main() {
  // Not armed: the C library's exit, atexit handlers run.
  {
    const Outcome out = RunChild([] { std::exit(4); });
    assert(out.status == 4);
    assert(out.notes == "A");
  }
  // Armed, no orderly stop: status kept, flushed, no atexit handler.
  {
    const Outcome out = RunChild([] {
      thps::unplanned_exit::Arm(BaseHooks());
      ExitFromThread(3);
    });
    assert(out.status == 3);
    assert(out.notes == "F");
  }
  // Armed, the orderly stop ends the process itself (OnTitleStopping's _Exit): the guard waits for it.
  {
    const Outcome out = RunChild([] {
      auto hooks = BaseHooks();
      hooks.request_orderly_stop = [](void*) {
        std::thread([] {
          std::this_thread::sleep_for(std::chrono::milliseconds(20));
          Note("O");
          _exit(0);
        }).detach();
        return true;
      };
      thps::unplanned_exit::Arm(hooks);
      ExitFromThread(1);
    });
    assert(out.status == 0);
    assert(out.notes == "O");
  }
  // Armed, the orderly stop never finishes: the guard ends the run after its bounded wait.
  {
    const Outcome out = RunChild([] {
      auto hooks = BaseHooks();
      hooks.request_orderly_stop = [](void*) { return true; };
      thps::unplanned_exit::Arm(hooks);
      ExitFromThread(5);
    });
    assert(out.status == 5);
    assert(out.notes == "F");
    assert(out.seconds >= thps::unplanned_exit::kOrderlyWaitMs / 1000.0 * 0.9);
  }
  // Armed, the caller is the orderly stop's own thread: no wait.
  {
    const Outcome out = RunChild([] {
      auto hooks = BaseHooks();
      hooks.request_orderly_stop = [](void*) { return true; };
      hooks.on_orderly_thread = [](void*) { return true; };
      thps::unplanned_exit::Arm(hooks);
      ExitFromThread(6);
    });
    assert(out.status == 6);
    assert(out.notes == "F");
    assert(out.seconds < thps::unplanned_exit::kOrderlyWaitMs / 1000.0 / 2);
  }
  std::puts("unplanned_exit_guard: ok");
  return 0;
}
