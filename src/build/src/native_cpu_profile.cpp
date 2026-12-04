#include "native_cpu_profile.h"

#include <rex/cvar.h>
#include <rex/logging.h>

REXCVAR_DEFINE_BOOL(native_cpu_profile, false, "Native",
                    "Measurement: sample every thread of the process on its own CPU clock and write the samples to native_cpu_profile_file "
                    "(read them with recomp/tools/cpu_profile_report.py).");
REXCVAR_DEFINE_UINT32(native_cpu_profile_hz, 250, "Native", "Samples a second of CPU time per thread for native_cpu_profile (10 to 1000).");
REXCVAR_DEFINE_STRING(native_cpu_profile_file, "cpu-profile.bin", "Native",
                      "Where native_cpu_profile writes its binary samples; <file>.threads, <file>.maps and <file>.meta are written beside it. A relative "
                      "path is relative to the run directory.");

#if defined(__linux__)

#include <dirent.h>
#include <execinfo.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>

namespace thps::native_cpu_profile {
namespace {

// One sample: when, which thread, and the interrupted program counter followed by its callers. 144 bytes, no padding.
constexpr std::size_t kDepth = 16;
struct Record {
  std::uint64_t ns;
  std::uint32_t tid;
  std::uint32_t depth;
  std::uint64_t pc[kDepth];
};
static_assert(sizeof(Record) == 144);

// A lock-free ring with many producers (the signal handlers) and one consumer (the sampler thread). A slot's sequence is zero while it is written and
// index + 1 once it is complete, so the consumer never reads a half-written record and can tell a slot a faster producer has lapped.
struct Slot {
  std::atomic<std::uint64_t> seq{0};
  Record record;
};
constexpr std::size_t kRing = 1u << 15;
Slot* g_ring = nullptr;
std::atomic<std::uint64_t> g_head{0};
std::atomic<bool> g_started{false};
thread_local bool t_in_handler = false;
// Set while this thread's handler is inside the unwinder. A walk through a frame with no usable CFI (a driver stub, a context switch) can dereference a bad
// pointer inside libgcc: that happened once in about ten minutes of sampling and killed the title. While it is set, a SIGSEGV or SIGBUS jumps back to the
// handler, which records the interrupted pc alone; any other fault goes to the handler that was installed before ours.
thread_local sigjmp_buf* t_unwind_jump = nullptr;
struct sigaction g_previous_segv {}, g_previous_bus {};

std::uint32_t CurrentTid() { return std::uint32_t(::gettid()); }

void OnFault(int signal, siginfo_t* info, void* context) {
  if (t_unwind_jump != nullptr) {
    sigjmp_buf* jump = t_unwind_jump;
    t_unwind_jump = nullptr;
    siglongjmp(*jump, 1);
  }
  const struct sigaction& previous = signal == SIGSEGV ? g_previous_segv : g_previous_bus;
  if (previous.sa_flags & SA_SIGINFO) {
    previous.sa_sigaction(signal, info, context);
  } else if (previous.sa_handler == SIG_DFL || previous.sa_handler == SIG_IGN) {
    ::signal(signal, SIG_DFL);   // not ours and nobody's: let the default action take it
    ::raise(signal);
  } else {
    previous.sa_handler(signal);
  }
}

// The SIGPROF handler. It runs on the thread whose CPU clock expired. backtrace() is not formally async-signal-safe; it is primed before the first signal
// (the first call loads the unwinder) and then only walks the CFI, which is why this is a measurement mode and not a feature. The walk is guarded by OnFault.
void OnProf(int, siginfo_t*, void* context) {
  if (t_in_handler) return;
  t_in_handler = true;
  const int saved_errno = errno;
  void* frames[kDepth + 2];
  int count = 0;
  sigjmp_buf jump;
  if (sigsetjmp(jump, 1) == 0) {
    t_unwind_jump = &jump;
    count = ::backtrace(frames, int(kDepth + 2));
    t_unwind_jump = nullptr;
  } else {
    // The walk died: keep the interrupted pc, which the kernel saved in the context.
    frames[0] = frames[1] = nullptr;
    frames[2] = reinterpret_cast<void*>(static_cast<ucontext_t*>(context)->uc_mcontext.gregs[REG_RIP]);
    count = 3;
  }
  const std::uint64_t index = g_head.fetch_add(1, std::memory_order_relaxed);
  Slot& slot = g_ring[index & (kRing - 1)];
  slot.seq.store(0, std::memory_order_release);
  timespec now{};
  ::clock_gettime(CLOCK_MONOTONIC, &now);
  slot.record.ns = std::uint64_t(now.tv_sec) * 1000000000ull + std::uint64_t(now.tv_nsec);
  slot.record.tid = CurrentTid();
  // frames[0] is this handler and frames[1] the signal trampoline: the interrupted code starts at frames[2].
  const int skip = 2;
  const std::size_t depth = count > skip ? std::min<std::size_t>(std::size_t(count - skip), kDepth) : 0;
  slot.record.depth = std::uint32_t(depth);
  for (std::size_t i = 0; i < kDepth; ++i) slot.record.pc[i] = i < depth ? reinterpret_cast<std::uint64_t>(frames[skip + i]) : 0;
  slot.seq.store(index + 1, std::memory_order_release);
  errno = saved_errno;
  t_in_handler = false;
}

std::string ThreadName(pid_t tid) {
  char path[64];
  std::snprintf(path, sizeof path, "/proc/self/task/%d/comm", int(tid));
  char name[64] = {};
  if (std::FILE* file = std::fopen(path, "r"); file != nullptr) {
    if (std::fgets(name, sizeof name, file) == nullptr) name[0] = 0;
    std::fclose(file);
  }
  std::size_t length = std::strlen(name);
  while (length != 0 && (name[length - 1] == '\n' || name[length - 1] == ' ')) name[--length] = 0;
  return name;
}

// A POSIX timer on the thread's CPU clock (CPUCLOCK_SCHED, per thread: the clock id the kernel builds from the tid), delivered to that thread.
bool Arm(pid_t tid, std::uint32_t hz, timer_t* timer) {
  const clockid_t clock = clockid_t((~unsigned(tid)) << 3) | 6;
  sigevent event{};
  event.sigev_notify = SIGEV_THREAD_ID;
  event.sigev_signo = SIGPROF;
  event._sigev_un._tid = tid;
  if (::timer_create(clock, &event, timer) != 0) return false;
  itimerspec spec{};
  spec.it_interval.tv_nsec = spec.it_value.tv_nsec = long(1000000000ull / hz);
  return ::timer_settime(*timer, 0, &spec, nullptr) == 0;
}

void CopyMaps(const std::string& path) {
  std::FILE* in = std::fopen("/proc/self/maps", "r");
  if (in == nullptr) return;
  std::string text;
  char buffer[4096];
  std::size_t read = 0;
  while ((read = std::fread(buffer, 1, sizeof buffer, in)) != 0) text.append(buffer, read);
  std::fclose(in);
  if (std::FILE* out = std::fopen(path.c_str(), "w"); out != nullptr) {
    std::fwrite(text.data(), 1, text.size(), out);
    std::fclose(out);
  }
}

void SamplerMain(std::string file, std::uint32_t hz) {
  ::pthread_setname_np(::pthread_self(), "thps-cpuprof");
  std::FILE* out = std::fopen(file.c_str(), "wb");
  std::FILE* names = std::fopen((file + ".threads").c_str(), "w");
  if (out == nullptr || names == nullptr) {
    REXLOG_ERROR("native cpu profile: cannot open {}", file);
    return;
  }
  {
    timespec mono{}, wall{};
    ::clock_gettime(CLOCK_MONOTONIC, &mono);
    ::clock_gettime(CLOCK_REALTIME, &wall);
    if (std::FILE* meta = std::fopen((file + ".meta").c_str(), "w"); meta != nullptr) {
      std::fprintf(meta, "pid %d\nhz %u\nrecord_bytes %zu\nmonotonic_ns %llu\nwall_ns %llu\n", int(::getpid()), hz, sizeof(Record),
                   (unsigned long long)(std::uint64_t(mono.tv_sec) * 1000000000ull + std::uint64_t(mono.tv_nsec)),
                   (unsigned long long)(std::uint64_t(wall.tv_sec) * 1000000000ull + std::uint64_t(wall.tv_nsec)));
      std::fclose(meta);
    }
  }
  struct Tracked {
    timer_t timer;
    std::string name;
  };
  std::map<pid_t, Tracked> tracked;
  const pid_t self = pid_t(CurrentTid());
  std::uint64_t consumed = 0, dropped = 0, written = 0;
  auto last_scan = std::chrono::steady_clock::time_point{};
  auto last_maps = std::chrono::steady_clock::time_point{};
  for (;;) {
    const auto now = std::chrono::steady_clock::now();
    if (now - last_scan >= std::chrono::seconds(1)) {
      last_scan = now;
      std::map<pid_t, bool> alive;
      if (DIR* dir = ::opendir("/proc/self/task"); dir != nullptr) {
        while (const dirent* entry = ::readdir(dir)) {
          const pid_t tid = pid_t(std::atoi(entry->d_name));
          if (tid <= 0 || tid == self) continue;
          alive[tid] = true;
          const std::string name = ThreadName(tid);
          auto found = tracked.find(tid);
          if (found == tracked.end()) {
            timer_t timer{};
            if (!Arm(tid, hz, &timer)) continue;
            found = tracked.emplace(tid, Tracked{timer, ""}).first;
          }
          if (found->second.name != name) {
            found->second.name = name;
            std::fprintf(names, "%d %s\n", int(tid), name.c_str());
            std::fflush(names);
          }
        }
        ::closedir(dir);
      }
      for (auto it = tracked.begin(); it != tracked.end();) {
        if (!alive.contains(it->first)) {
          ::timer_delete(it->second.timer);
          it = tracked.erase(it);
        } else {
          ++it;
        }
      }
    }
    if (now - last_maps >= std::chrono::seconds(10)) {
      last_maps = now;
      CopyMaps(file + ".maps");
    }
    // Drain what the handlers have completed.
    const std::uint64_t head = g_head.load(std::memory_order_acquire);
    if (head - consumed > kRing) {
      dropped += head - consumed - kRing;
      consumed = head - kRing;
    }
    for (; consumed < head; ++consumed) {
      Slot& slot = g_ring[consumed & (kRing - 1)];
      const std::uint64_t seq = slot.seq.load(std::memory_order_acquire);
      if (seq == consumed + 1) {
        const Record copy = slot.record;
        if (slot.seq.load(std::memory_order_acquire) != consumed + 1) {   // lapped while copying
          ++dropped;
          continue;
        }
        std::fwrite(&copy, sizeof copy, 1, out);
        ++written;
      } else if (seq > consumed + 1) {
        ++dropped;                                // a producer lapped this slot
      } else if (head - consumed > 256) {
        ++dropped;                                // a producer that never finished (killed inside the handler): do not stall behind it
      } else {
        break;                                    // still being written: next round
      }
    }
    std::fflush(out);
    static std::uint64_t reported = 0;
    if (written - reported >= 20000) {
      reported = written;
      REXLOG_INFO("native cpu profile: {} samples written, {} dropped, {} threads armed", written, dropped, tracked.size());
    }
    ::usleep(250 * 1000);
  }
}

}  // namespace

void Start() {
  if (!REXCVAR_GET(native_cpu_profile)) return;
  if (g_started.exchange(true)) return;
  const std::uint32_t hz = std::clamp<std::uint32_t>(REXCVAR_GET(native_cpu_profile_hz), 10, 1000);
  g_ring = new Slot[kRing];
  void* prime[4];
  ::backtrace(prime, 4);   // loads the unwinder now, not inside a signal handler
  struct sigaction action {};
  action.sa_sigaction = OnProf;
  action.sa_flags = SA_SIGINFO | SA_RESTART;
  ::sigemptyset(&action.sa_mask);
  ::sigaction(SIGPROF, &action, nullptr);
  // The fault guard goes in after the runtime's own handlers and chains to them for every fault that is not ours.
  struct sigaction guard {};
  guard.sa_sigaction = OnFault;
  guard.sa_flags = SA_SIGINFO | SA_NODEFER | SA_ONSTACK;
  ::sigemptyset(&guard.sa_mask);
  ::sigaction(SIGSEGV, &guard, &g_previous_segv);
  ::sigaction(SIGBUS, &guard, &g_previous_bus);
  std::string file = REXCVAR_GET(native_cpu_profile_file);
  REXLOG_INFO("native cpu profile: sampling every thread at {} Hz of its CPU time into {}", hz, file);
  std::thread([file, hz] { SamplerMain(file, hz); }).detach();
}

}  // namespace thps::native_cpu_profile

#else

namespace thps::native_cpu_profile {
void Start() {}
}  // namespace thps::native_cpu_profile

#endif
