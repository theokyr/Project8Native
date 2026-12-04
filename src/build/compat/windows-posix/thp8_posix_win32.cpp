// thp8_posix_win32.cpp - the implementations behind this directory's POSIX headers (see thp8_posix.h for what each one does).
// Windows build only.
#include "thp8_posix.h"

#include <windows.h>
#include <bcrypt.h>
#include <synchapi.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include <dirent.h>
#include <dlfcn.h>
#include <execinfo.h>
#include <fcntl.h>
#include <linux/futex.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

namespace {
HANDLE OsHandle(int fd) { return reinterpret_cast<HANDLE>(_get_osfhandle(fd)); }

std::wstring Wide(const char* utf8) {
  if (!utf8) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
  std::wstring out(n > 0 ? n - 1 : 0, L'\0');
  if (n > 1) MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out.data(), n);
  return out;
}
std::string Narrow(const wchar_t* wide) {
  if (!wide) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
  std::string out(n > 0 ? n - 1 : 0, '\0');
  if (n > 1) WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), n, nullptr, nullptr);
  return out;
}

uint64_t FileTime100ns(const FILETIME& t) { return (uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; }

// Child processes started by posix_spawn, by pid: waitpid needs the handle (a pid alone can be reused once the handle closes).
std::mutex g_children_mutex;
std::map<pid_t, HANDLE> g_children;
}  // namespace

extern "C" {

// ---------------------------------------------------------------- unistd
ssize_t thp8_pread(int fd, void* buffer, size_t count, int64_t offset) {
  OVERLAPPED o{};
  o.Offset = DWORD(uint64_t(offset));
  o.OffsetHigh = DWORD(uint64_t(offset) >> 32);
  DWORD got = 0;
  if (!ReadFile(OsHandle(fd), buffer, DWORD(count > 0x7fffffff ? 0x7fffffff : count), &got, &o)) {
    if (GetLastError() == ERROR_HANDLE_EOF) return 0;
    errno = EIO;
    return -1;
  }
  return ssize_t(got);
}
ssize_t thp8_pwrite(int fd, const void* buffer, size_t count, int64_t offset) {
  OVERLAPPED o{};
  o.Offset = DWORD(uint64_t(offset));
  o.OffsetHigh = DWORD(uint64_t(offset) >> 32);
  DWORD put = 0;
  if (!WriteFile(OsHandle(fd), buffer, DWORD(count > 0x7fffffff ? 0x7fffffff : count), &put, &o)) {
    errno = EIO;
    return -1;
  }
  return ssize_t(put);
}
int thp8_fsync(int fd) { return _commit(fd); }
int thp8_ftruncate(int fd, int64_t length) { return _chsize_s(fd, length) == 0 ? 0 : -1; }
pid_t thp8_gettid(void) { return pid_t(GetCurrentThreadId()); }
pid_t thp8_getppid(void) { return 0; }
int thp8_usleep(useconds_t us) {
  Sleep(DWORD((us + 999) / 1000));
  return 0;
}
unsigned thp8_sleep(unsigned seconds) {
  Sleep(DWORD(seconds) * 1000u);
  return 0;
}
ssize_t thp8_readlink(const char* path, char* buffer, size_t size) {
  // /proc/self/exe is how the shared code finds files beside the executable; the module's own path answers it.
  if (path && std::strcmp(path, "/proc/self/exe") == 0) {
    wchar_t wide[32768];
    const DWORD n = GetModuleFileNameW(nullptr, wide, DWORD(sizeof wide / sizeof wide[0]));
    if (n == 0 || n >= sizeof wide / sizeof wide[0]) {
      errno = ENAMETOOLONG;
      return -1;
    }
    std::string utf8 = Narrow(wide);
    const size_t len = utf8.size() < size ? utf8.size() : size;
    std::memcpy(buffer, utf8.data(), len);
    return ssize_t(len);
  }
  errno = ENOENT;
  return -1;
}
long thp8_sysconf(int name) {
  SYSTEM_INFO info{};
  GetSystemInfo(&info);
  switch (name) {
    case _SC_NPROCESSORS_ONLN:
    case _SC_NPROCESSORS_CONF: return long(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
    case _SC_PAGESIZE: return long(info.dwPageSize);
    case _SC_CLK_TCK: return 100;
    default: errno = EINVAL; return -1;
  }
}
int thp8_setenv(const char* name, const char* value, int overwrite) {
  if (!overwrite && std::getenv(name)) return 0;
  return _putenv_s(name, value ? value : "") == 0 ? 0 : -1;
}
int thp8_unsetenv(const char* name) { return _putenv_s(name, "") == 0 ? 0 : -1; }
pid_t thp8_fork(void) {
  errno = ENOSYS;
  return -1;
}
int kill(pid_t pid, int sig) {
  HANDLE h = OpenProcess(sig == 0 ? PROCESS_QUERY_LIMITED_INFORMATION : (PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION), FALSE,
                         DWORD(pid));
  if (!h) {
    errno = ESRCH;
    return -1;
  }
  int rc = 0;
  if (sig == 0) {
    DWORD code = 0;
    if (!GetExitCodeProcess(h, &code) || code != STILL_ACTIVE) {
      errno = ESRCH;
      rc = -1;
    }
  } else if (!TerminateProcess(h, 128u + unsigned(sig))) {
    errno = EPERM;
    rc = -1;
  }
  CloseHandle(h);
  return rc;
}
int thp8_kill(pid_t pid, int sig) { return kill(pid, sig); }

// ---------------------------------------------------------------- time
int thp8_clock_gettime(int clock, struct timespec* ts) {
  switch (clock) {
    case CLOCK_REALTIME:
    case CLOCK_REALTIME_COARSE: {
      FILETIME ft;
      GetSystemTimePreciseAsFileTime(&ft);
      const uint64_t t = FileTime100ns(ft) - 116444736000000000ull;  // 1601 -> 1970
      ts->tv_sec = time_t(t / 10000000ull);
      ts->tv_nsec = long((t % 10000000ull) * 100u);
      return 0;
    }
    case CLOCK_PROCESS_CPUTIME_ID:
    case CLOCK_THREAD_CPUTIME_ID: {
      FILETIME c, e, k, u;
      const BOOL ok = clock == CLOCK_THREAD_CPUTIME_ID ? GetThreadTimes(GetCurrentThread(), &c, &e, &k, &u)
                                                       : GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
      if (!ok) {
        errno = EINVAL;
        return -1;
      }
      const uint64_t t = FileTime100ns(k) + FileTime100ns(u);
      ts->tv_sec = time_t(t / 10000000ull);
      ts->tv_nsec = long((t % 10000000ull) * 100u);
      return 0;
    }
    default: {  // CLOCK_MONOTONIC and friends: the performance counter
      static LARGE_INTEGER frequency = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f;
      }();
      LARGE_INTEGER now;
      QueryPerformanceCounter(&now);
      const uint64_t f = uint64_t(frequency.QuadPart), n = uint64_t(now.QuadPart);
      ts->tv_sec = time_t(n / f);
      ts->tv_nsec = long(((n % f) * 1000000000ull) / f);
      return 0;
    }
  }
}
int thp8_nanosleep(const struct timespec* request, struct timespec* remain) {
  if (remain) remain->tv_sec = 0, remain->tv_nsec = 0;
  // A high-resolution waitable timer (the SDK's own sleep primitive on Windows uses the same): no 15.6 ms rounding.
  static thread_local HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
  const int64_t ns = int64_t(request->tv_sec) * 1000000000ll + request->tv_nsec;
  if (ns <= 0) return 0;
  if (timer) {
    LARGE_INTEGER due;
    due.QuadPart = -((ns + 99) / 100);
    if (SetWaitableTimerEx(timer, &due, 0, nullptr, nullptr, nullptr, 0)) {
      WaitForSingleObject(timer, INFINITE);
      return 0;
    }
  }
  Sleep(DWORD((ns + 999999) / 1000000));
  return 0;
}

// ---------------------------------------------------------------- dirent
struct thp8_DIR {
  HANDLE find = INVALID_HANDLE_VALUE;
  WIN32_FIND_DATAW data{};
  bool first = true;
  dirent entry{};
};
DIR* opendir(const char* path) {
  std::wstring pattern = Wide(path);
  if (!pattern.empty() && pattern.back() != L'\\' && pattern.back() != L'/') pattern += L'\\';
  pattern += L'*';
  auto* dir = new thp8_DIR;
  dir->find = FindFirstFileW(pattern.c_str(), &dir->data);
  if (dir->find == INVALID_HANDLE_VALUE) {
    delete dir;
    errno = ENOENT;
    return nullptr;
  }
  return dir;
}
struct dirent* readdir(DIR* dir) {
  if (!dir) return nullptr;
  if (!dir->first && !FindNextFileW(dir->find, &dir->data)) return nullptr;
  dir->first = false;
  const std::string name = Narrow(dir->data.cFileName);
  std::snprintf(dir->entry.d_name, sizeof dir->entry.d_name, "%s", name.c_str());
  dir->entry.d_type = (dir->data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? DT_DIR
                      : (dir->data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ? DT_LNK
                                                                                    : DT_REG;
  return &dir->entry;
}
int closedir(DIR* dir) {
  if (!dir) return -1;
  FindClose(dir->find);
  delete dir;
  return 0;
}

// ---------------------------------------------------------------- dlfcn / execinfo
namespace {
thread_local char g_dlerror[256];
thread_local bool g_dlerror_set = false;
thread_local char g_dladdr_name[MAX_PATH * 3];
}
void* dlopen(const char* name, int) {
  if (!name) return GetModuleHandleW(nullptr);
  HMODULE m = LoadLibraryW(Wide(name).c_str());
  if (!m) {
    std::snprintf(g_dlerror, sizeof g_dlerror, "LoadLibrary(%s) failed: %lu", name, GetLastError());
    g_dlerror_set = true;
  }
  return m;
}
void* dlsym(void* handle, const char* symbol) {
  void* p = reinterpret_cast<void*>(GetProcAddress(handle ? static_cast<HMODULE>(handle) : GetModuleHandleW(nullptr), symbol));
  if (!p) {
    std::snprintf(g_dlerror, sizeof g_dlerror, "GetProcAddress(%s) failed", symbol);
    g_dlerror_set = true;
  }
  return p;
}
int dlclose(void* handle) { return handle && FreeLibrary(static_cast<HMODULE>(handle)) ? 0 : -1; }
const char* dlerror(void) {
  if (!g_dlerror_set) return nullptr;
  g_dlerror_set = false;
  return g_dlerror;
}
int dladdr(const void* address, Dl_info* info) {
  HMODULE module = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          static_cast<LPCWSTR>(address), &module))
    return 0;
  wchar_t wide[MAX_PATH];
  const DWORD n = GetModuleFileNameW(module, wide, MAX_PATH);
  const std::string name = n ? Narrow(wide) : std::string();
  std::snprintf(g_dladdr_name, sizeof g_dladdr_name, "%s", name.c_str());
  info->dli_fname = g_dladdr_name;
  info->dli_fbase = module;
  info->dli_sname = nullptr;
  info->dli_saddr = nullptr;
  return 1;
}
int backtrace(void** frames, int count) { return count > 0 ? int(CaptureStackBackTrace(0, DWORD(count), frames, nullptr)) : 0; }
char** backtrace_symbols(void* const* frames, int count) {
  // One allocation holding the pointer table and the strings, freed with free() as glibc's is.
  const size_t line = 2 * MAX_PATH + 64;
  char** out = static_cast<char**>(std::malloc(size_t(count) * (sizeof(char*) + line)));
  if (!out) return nullptr;
  char* text = reinterpret_cast<char*>(out + count);
  for (int i = 0; i < count; ++i) {
    Dl_info info{};
    out[i] = text + size_t(i) * line;
    if (dladdr(frames[i], &info) && info.dli_fname)
      std::snprintf(out[i], line, "%s(+0x%llx) [%p]", info.dli_fname,
                    static_cast<unsigned long long>(static_cast<const char*>(frames[i]) - static_cast<const char*>(info.dli_fbase)),
                    frames[i]);
    else
      std::snprintf(out[i], line, "[%p]", frames[i]);
  }
  return out;
}
void backtrace_symbols_fd(void* const* frames, int count, int fd) {
  char** lines = backtrace_symbols(frames, count);
  if (!lines) return;
  for (int i = 0; i < count; ++i) {
    _write(fd, lines[i], unsigned(std::strlen(lines[i])));
    _write(fd, "\n", 1);
  }
  std::free(lines);
}

// ---------------------------------------------------------------- pthread / sched
pthread_t pthread_self(void) { return GetCurrentThread(); }
int pthread_setname_np(pthread_t thread, const char* name) {
  return SUCCEEDED(SetThreadDescription(static_cast<HANDLE>(thread), Wide(name).c_str())) ? 0 : EINVAL;
}
int pthread_getname_np(pthread_t thread, char* name, size_t size) {
  if (!name || size == 0) return EINVAL;
  name[0] = '\0';
  PWSTR wide = nullptr;
  if (FAILED(GetThreadDescription(static_cast<HANDLE>(thread), &wide))) return EINVAL;
  const std::string utf8 = Narrow(wide);
  LocalFree(wide);
  std::snprintf(name, size, "%s", utf8.c_str());
  return 0;
}
int thp8_cpu_count(const cpu_set_t* set) {
  int n = 0;
  for (int i = 0; i < CPU_SETSIZE / 64; ++i) n += __builtin_popcountll(set->bits[i]);
  return n;
}
int sched_setscheduler(pid_t, int, const struct sched_param*) {
  errno = EPERM;
  return -1;
}
int sched_getscheduler(pid_t) { return SCHED_OTHER; }
namespace {
bool IsSelf(pid_t pid) { return pid == 0 || DWORD(pid) == GetCurrentThreadId(); }
}
int sched_setaffinity(pid_t pid, size_t, const cpu_set_t* set) {
  if (!IsSelf(pid)) {
    errno = ESRCH;
    return -1;
  }
  const DWORD_PTR mask = DWORD_PTR(set->bits[0]);
  if (!mask || !SetThreadAffinityMask(GetCurrentThread(), mask)) {
    errno = EINVAL;
    return -1;
  }
  return 0;
}
int sched_getaffinity(pid_t pid, size_t, cpu_set_t* set) {
  if (!IsSelf(pid)) {
    errno = ESRCH;
    return -1;
  }
  DWORD_PTR process = 0, system = 0;
  if (!GetProcessAffinityMask(GetCurrentProcess(), &process, &system)) {
    errno = EINVAL;
    return -1;
  }
  CPU_ZERO(set);
  set->bits[0] = uint64_t(process);
  return 0;
}
int sched_getcpu(void) { return int(GetCurrentProcessorNumber()); }
int sched_yield(void) {
  SwitchToThread();
  return 0;
}

// ---------------------------------------------------------------- resource
int setpriority(int which, id_t who, int prio) {
  // Linux nice is per thread (the callers pass their own tid or 0). The Windows thread priority closest to it: 19 = lowest.
  if (which != PRIO_PROCESS || !IsSelf(pid_t(who))) return 0;
  int level = THREAD_PRIORITY_NORMAL;
  if (prio >= 15) level = THREAD_PRIORITY_LOWEST;
  else if (prio >= 5) level = THREAD_PRIORITY_BELOW_NORMAL;
  else if (prio <= -10) level = THREAD_PRIORITY_HIGHEST;
  else if (prio < 0) level = THREAD_PRIORITY_ABOVE_NORMAL;
  return SetThreadPriority(GetCurrentThread(), level) ? 0 : -1;
}
int getpriority(int, id_t) {
  errno = 0;
  switch (GetThreadPriority(GetCurrentThread())) {
    case THREAD_PRIORITY_LOWEST: return 19;
    case THREAD_PRIORITY_BELOW_NORMAL: return 10;
    case THREAD_PRIORITY_ABOVE_NORMAL: return -5;
    case THREAD_PRIORITY_HIGHEST: return -10;
    default: return 0;
  }
}
int getrusage(int who, struct rusage* usage) {
  std::memset(usage, 0, sizeof *usage);
  FILETIME c, e, k, u;
  const BOOL ok = who == RUSAGE_THREAD ? GetThreadTimes(GetCurrentThread(), &c, &e, &k, &u)
                                       : GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
  if (!ok) {
    errno = EINVAL;
    return -1;
  }
  const uint64_t user = FileTime100ns(u) / 10u, kernel = FileTime100ns(k) / 10u;
  usage->ru_utime.tv_sec = (long long)(user / 1000000u);
  usage->ru_utime.tv_usec = (long long)(user % 1000000u);
  usage->ru_stime.tv_sec = (long long)(kernel / 1000000u);
  usage->ru_stime.tv_usec = (long long)(kernel % 1000000u);
  return 0;
}
int setrlimit(int, const struct rlimit*) { return 0; }
int getrlimit(int, struct rlimit* limit) {
  limit->rlim_cur = limit->rlim_max = RLIM_INFINITY;
  return 0;
}

// ---------------------------------------------------------------- syscall / prctl
long syscall(long number, ...) {
  va_list args;
  va_start(args, number);
  long rc = -1;
  if (number == SYS_futex) {
    auto* word = va_arg(args, volatile uint32_t*);
    const int op = va_arg(args, int) & ~FUTEX_PRIVATE_FLAG;
    const uint32_t value = va_arg(args, uint32_t);
    const auto* timeout = va_arg(args, const struct timespec*);
    if (op == FUTEX_WAIT) {
      uint32_t expected = value;
      DWORD ms = INFINITE;
      if (timeout) ms = DWORD(int64_t(timeout->tv_sec) * 1000 + (timeout->tv_nsec + 999999) / 1000000);
      if (*word != value) {
        errno = EAGAIN;
      } else if (WaitOnAddress(word, &expected, sizeof expected, ms)) {
        rc = 0;
      } else {
        errno = GetLastError() == ERROR_TIMEOUT ? ETIMEDOUT : EINTR;
      }
    } else if (op == FUTEX_WAKE) {
      if (value == 1) WakeByAddressSingle(const_cast<uint32_t*>(word));
      else WakeByAddressAll(const_cast<uint32_t*>(word));
      rc = 0;   // the count of woken waiters is not known here; the callers do not read it
    } else {
      errno = ENOSYS;
    }
  } else if (number == SYS_gettid) {
    rc = long(GetCurrentThreadId());
  } else {
    errno = ENOSYS;   // sched_setattr, close_range, tgkill: Linux-only tuning / hygiene
  }
  va_end(args);
  return rc;
}
int prctl(int, ...) {
  errno = EINVAL;
  return -1;
}

// ---------------------------------------------------------------- signal
int sigaction(int, const struct sigaction*, struct sigaction* old) {
  if (old) std::memset(old, 0, sizeof *old);
  errno = ENOSYS;
  return -1;
}
int sigemptyset(sigset_t* set) {
  set->bits = 0;
  return 0;
}
int sigfillset(sigset_t* set) {
  set->bits = ~0ull;
  return 0;
}
int sigaddset(sigset_t* set, int sig) {
  set->bits |= 1ull << (sig & 63);
  return 0;
}
#undef signal
thp8_sighandler_t thp8_signal(int sig, thp8_sighandler_t handler) {
  switch (sig) {
    case SIGINT: case SIGILL: case SIGFPE: case SIGSEGV: case SIGTERM: case SIGBREAK: case SIGABRT:
      return ::signal(sig, handler);
    default:
      return SIG_DFL;   // SIGPIPE, SIGHUP, SIGUSR1...: no such signal on Windows
  }
}

// ---------------------------------------------------------------- mman
void* mmap(void* address, size_t length, int prot, int flags, int fd, int64_t) {
  if (!(flags & MAP_ANONYMOUS) || fd != -1 || (flags & MAP_FIXED)) {
    errno = ENOTSUP;
    return MAP_FAILED;
  }
  const DWORD protect = prot == PROT_NONE ? PAGE_NOACCESS : (prot & PROT_WRITE) ? PAGE_READWRITE : PAGE_READONLY;
  void* p = VirtualAlloc(address, length, prot == PROT_NONE ? MEM_RESERVE : (MEM_RESERVE | MEM_COMMIT), protect);
  if (!p) {
    errno = ENOMEM;
    return MAP_FAILED;
  }
  return p;
}
int munmap(void* address, size_t) {
  // Only a whole mapping made by mmap above: VirtualFree(MEM_RELEASE) frees the reservation it started.
  MEMORY_BASIC_INFORMATION info{};
  if (!VirtualQuery(address, &info, sizeof info) || info.AllocationBase != address) {
    errno = EINVAL;
    return -1;
  }
  return VirtualFree(address, 0, MEM_RELEASE) ? 0 : -1;
}
int madvise(void*, size_t, int) { return 0; }
int mprotect(void* address, size_t length, int prot) {
  DWORD old = 0;
  const DWORD protect = prot == PROT_NONE ? PAGE_NOACCESS : (prot & PROT_WRITE) ? PAGE_READWRITE : PAGE_READONLY;
  return VirtualProtect(address, length, protect, &old) ? 0 : -1;
}

// ---------------------------------------------------------------- fcntl / flock / getrandom
int fcntl(int fd, int command, ...) {
  if (_get_osfhandle(fd) == -1) {
    errno = EBADF;
    return -1;
  }
  switch (command) {
    case F_GETFD: return FD_CLOEXEC;
    case F_SETFD:
    case F_SETFL: return 0;
    case F_GETFL: return 0;
    default: errno = EINVAL; return -1;
  }
}
int flock(int fd, int operation) {
  HANDLE h = OsHandle(fd);
  OVERLAPPED o{};
  if (operation & LOCK_UN) return UnlockFileEx(h, 0, MAXDWORD, MAXDWORD, &o) ? 0 : -1;
  DWORD flags = (operation & LOCK_EX) ? LOCKFILE_EXCLUSIVE_LOCK : 0;
  if (operation & LOCK_NB) flags |= LOCKFILE_FAIL_IMMEDIATELY;
  if (LockFileEx(h, flags, 0, MAXDWORD, MAXDWORD, &o)) return 0;
  errno = GetLastError() == ERROR_LOCK_VIOLATION ? EWOULDBLOCK : EIO;
  return -1;
}
ssize_t getrandom(void* buffer, size_t length, unsigned) {
  if (BCryptGenRandom(nullptr, static_cast<PUCHAR>(buffer), ULONG(length), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
    errno = EIO;
    return -1;
  }
  return ssize_t(length);
}

// ---------------------------------------------------------------- spawn / wait
int posix_spawn_file_actions_init(posix_spawn_file_actions_t* a) {
  std::memset(a, 0, sizeof *a);
  return 0;
}
int posix_spawn_file_actions_destroy(posix_spawn_file_actions_t*) { return 0; }
int posix_spawn_file_actions_addclose(posix_spawn_file_actions_t*, int) { return 0; }
int posix_spawn_file_actions_adddup2(posix_spawn_file_actions_t* a, int fd, int newfd) {
  if (fd == STDOUT_FILENO && newfd == STDERR_FILENO) a->err_to_out = 1;
  else if (newfd == STDOUT_FILENO) a->dup_to_out = fd;
  return 0;
}
int posix_spawn_file_actions_addopen(posix_spawn_file_actions_t* a, int fd, const char* path, int flags, int) {
  if (fd != STDOUT_FILENO) return ENOTSUP;
  a->out_fd_open = 1;
  a->out_flags = flags;
  std::snprintf(a->out_path, sizeof a->out_path, "%s", path);
  return 0;
}
namespace {
// CreateProcess takes one command line; the child's CRT splits it back with the MSVC rules (backslashes count only before a quote).
std::wstring Quote(const std::wstring& arg) {
  if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
  std::wstring out = L"\"";
  for (size_t i = 0;; ++i) {
    size_t slashes = 0;
    while (i < arg.size() && arg[i] == L'\\') ++i, ++slashes;
    if (i == arg.size()) {
      out.append(slashes * 2, L'\\');
      break;
    }
    if (arg[i] == L'"') {
      out.append(slashes * 2 + 1, L'\\');
      out.push_back(L'"');
    } else {
      out.append(slashes, L'\\');
      out.push_back(arg[i]);
    }
  }
  out.push_back(L'"');
  return out;
}
int Spawn(pid_t* pid, const char* path, bool search, const posix_spawn_file_actions_t* actions, char* const argv[], char* const envp[]) {
  std::wstring command;
  for (size_t i = 0; argv && argv[i]; ++i) {
    if (i) command.push_back(L' ');
    command += Quote(Wide(argv[i]));
  }
  std::wstring environment;
  if (envp) {
    for (size_t i = 0; envp[i]; ++i) {
      environment += Wide(envp[i]);
      environment.push_back(L'\0');
    }
    environment.push_back(L'\0');
  }
  STARTUPINFOW si{};
  si.cb = sizeof si;
  HANDLE out = INVALID_HANDLE_VALUE;
  if (actions && actions->out_fd_open) {
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    out = CreateFileW(Wide(actions->out_path).c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                      (actions->out_flags & O_TRUNC) ? CREATE_ALWAYS : OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) return EIO;
    if (actions->out_flags & O_APPEND) SetFilePointer(out, 0, nullptr, FILE_END);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = out;
    si.hStdError = actions->err_to_out ? out : GetStdHandle(STD_ERROR_HANDLE);
  }
  PROCESS_INFORMATION pi{};
  std::wstring application = search ? std::wstring() : Wide(path);
  const BOOL ok = CreateProcessW(search ? nullptr : application.c_str(), command.data(), nullptr, nullptr, out != INVALID_HANDLE_VALUE,
                                 CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW, envp ? environment.data() : nullptr, nullptr, &si, &pi);
  if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
  if (!ok) return GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND ? ENOENT : EIO;
  CloseHandle(pi.hThread);
  {
    std::lock_guard lock(g_children_mutex);
    g_children[pid_t(pi.dwProcessId)] = pi.hProcess;
  }
  if (pid) *pid = pid_t(pi.dwProcessId);
  return 0;
}
}  // namespace
int posix_spawn(pid_t* pid, const char* path, const posix_spawn_file_actions_t* actions, const posix_spawnattr_t*, char* const argv[],
                char* const envp[]) {
  return Spawn(pid, path, false, actions, argv, envp);
}
int posix_spawnp(pid_t* pid, const char* file, const posix_spawn_file_actions_t* actions, const posix_spawnattr_t*, char* const argv[],
                 char* const envp[]) {
  return Spawn(pid, file, true, actions, argv, envp);
}
pid_t waitpid(pid_t pid, int* status, int options) {
  HANDLE h = nullptr;
  {
    std::lock_guard lock(g_children_mutex);
    auto it = g_children.find(pid);
    if (it != g_children.end()) h = it->second;
  }
  if (!h) {
    errno = ECHILD;
    return -1;
  }
  const DWORD wait = WaitForSingleObject(h, (options & WNOHANG) ? 0 : INFINITE);
  if (wait == WAIT_TIMEOUT) return 0;
  DWORD code = 0;
  GetExitCodeProcess(h, &code);
  if (status) *status = code >= 128u && code < 128u + 64u ? int(code - 128u) : int((code & 0xffu) << 8);
  {
    std::lock_guard lock(g_children_mutex);
    g_children.erase(pid);
  }
  CloseHandle(h);
  return pid;
}

}  // extern "C"

extern "C" int pthread_setschedparam(pthread_t, int, const struct sched_param*) { return EPERM; }   // no SCHED_IDLE / SCHED_BATCH

extern "C" int thp8_link(const char* target, const char* path) {
  if (CreateHardLinkW(Wide(path).c_str(), Wide(target).c_str(), nullptr)) return 0;
  errno = GetLastError() == ERROR_ALREADY_EXISTS ? EEXIST : EPERM;
  return -1;
}
extern "C" int thp8_nice(int increment) { return setpriority(PRIO_PROCESS, 0, increment); }
extern "C" void* memmem(const void* haystack, size_t haystack_size, const void* needle, size_t needle_size) {
  if (needle_size == 0) return const_cast<void*>(haystack);
  const auto* h = static_cast<const unsigned char*>(haystack);
  const auto* n = static_cast<const unsigned char*>(needle);
  for (size_t i = 0; i + needle_size <= haystack_size; ++i)
    if (h[i] == n[0] && std::memcmp(h + i, n, needle_size) == 0) return const_cast<unsigned char*>(h + i);
  return nullptr;
}
