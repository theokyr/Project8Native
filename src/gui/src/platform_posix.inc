// POSIX implementation of platform.h. Included by platform.cpp; not a
// standalone translation unit.

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstdio>
#include <cstring>

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace thps::platform {
namespace {

// handles_[0] is the read end of the child's stdout pipe, +1 so that a
// default-constructed Child (all zeroes) is never mistaken for fd 0.
int ReadFd(const std::uint64_t* h) { return int(h[0]) - 1; }
void SetReadFd(std::uint64_t* h, int fd) { h[0] = std::uint64_t(fd + 1); }

}  // namespace

Child::~Child() {
  if (!valid_) return;
  const int fd = ReadFd(handles_);
  if (fd >= 0) ::close(fd);
  if (pid_ > 0) {
    // Reap, so a cancelled extraction does not leave a zombie behind for the
    // rest of the launcher's life. RequestStop has already been called in the
    // cancel path; in the normal path the child is long gone and this returns
    // immediately.
    int status = 0;
    while (::waitpid(pid_, &status, WNOHANG) < 0 && errno == EINTR) {
    }
  }
}

Child::Child(Child&& other) noexcept {
  *this = std::move(other);
}

Child& Child::operator=(Child&& other) noexcept {
  if (this == &other) return *this;
  valid_ = other.valid_;
  handles_[0] = other.handles_[0];
  handles_[1] = other.handles_[1];
  pid_ = other.pid_;
  other.valid_ = false;
  other.handles_[0] = other.handles_[1] = 0;
  other.pid_ = -1;
  return *this;
}

Child Start(const std::vector<std::string>& argv) {
  Child child;
  if (argv.empty()) return child;

  int fds[2] = {-1, -1};
  if (::pipe(fds) != 0) return child;

  // posix_spawn rather than fork+exec: fork in a process that has SDL, a GPU
  // context and RmlUi's allocators live is a good way to inherit a lock held by
  // a thread that does not exist in the child. posix_spawn is the vfork-shaped
  // path and touches none of it.
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addclose(&actions, fds[0]);
  posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
  posix_spawn_file_actions_addclose(&actions, fds[1]);

  std::vector<char*> raw;
  raw.reserve(argv.size() + 1);
  for (const std::string& arg : argv) raw.push_back(const_cast<char*>(arg.c_str()));
  raw.push_back(nullptr);

  pid_t pid = -1;
  const int rc = ::posix_spawn(&pid, argv[0].c_str(), &actions, nullptr, raw.data(), environ);
  posix_spawn_file_actions_destroy(&actions);
  ::close(fds[1]);

  if (rc != 0) {
    ::close(fds[0]);
    std::fprintf(stderr, "thps_p8_gui: could not start %s: %s\n", argv[0].c_str(),
                 std::strerror(rc));
    return child;
  }

  // CLOEXEC on the read end so the *game* does not inherit it across the
  // handoff. The game must not inherit the launcher's descriptors - a GPU or
  // pipe fd held open by a process that has exited is a leak nobody can see.
  ::fcntl(fds[0], F_SETFD, FD_CLOEXEC);

  SetReadFd(child.handles_, fds[0]);
  child.pid_ = pid;
  child.valid_ = true;
  return child;
}

int Child::Drain(const std::function<void(const std::string&)>& on_line) {
  if (!valid_) return -1;
  const int fd = ReadFd(handles_);
  if (fd < 0) return -1;

  std::string pending;
  char buf[4096];
  for (;;) {
    const ssize_t n = ::read(fd, buf, sizeof(buf));
    if (n < 0) {
      if (errno == EINTR) continue;
      break;
    }
    if (n == 0) break;  // child closed stdout
    pending.append(buf, size_t(n));
    size_t start = 0;
    for (;;) {
      const size_t nl = pending.find('\n', start);
      if (nl == std::string::npos) break;
      on_line(pending.substr(start, nl - start));
      start = nl + 1;
    }
    pending.erase(0, start);
  }
  if (!pending.empty()) on_line(pending);

  int status = 0;
  while (::waitpid(pid_, &status, 0) < 0) {
    if (errno != EINTR) return -1;
  }
  pid_ = -1;  // reaped; the destructor must not try again
  if (WIFSIGNALED(status)) return -1;  // stopped, or died - both are "not a result"
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

int Child::DrainBounded(std::size_t maximum_bytes, std::string* out,
                        bool* overflowed) {
  if (!out || !overflowed) return -1;
  out->clear();
  *overflowed = false;
  if (!valid_) return -1;
  const int fd = ReadFd(handles_);
  if (fd < 0) return -1;

  bool read_failed = false;
  char buf[256];
  for (;;) {
    const ssize_t n = ::read(fd, buf, sizeof(buf));
    if (n < 0) {
      if (errno == EINTR) continue;
      read_failed = true;
      break;
    }
    if (n == 0) break;
    const std::size_t got = static_cast<std::size_t>(n);
    if (got > maximum_bytes - out->size()) {
      *overflowed = true;
      out->clear();
      // A bounded probe cannot wait for an overproducing or wedged worker.
      // SIGKILL is deliberate here: SIGTERM may be ignored, and the result is
      // already unusable once the byte contract has been exceeded.
      if (pid_ > 0) ::kill(pid_, SIGKILL);
      break;
    }
    out->append(buf, got);
  }
  ::close(fd);
  SetReadFd(handles_, -1);

  int status = 0;
  while (::waitpid(pid_, &status, 0) < 0) {
    if (errno != EINTR) {
      pid_ = -1;
      return -1;
    }
  }
  pid_ = -1;
  if (*overflowed || read_failed || WIFSIGNALED(status)) return -1;
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

void Child::RequestStop() {
  if (!valid_ || pid_ <= 0) return;
  ::kill(pid_, SIGTERM);
}

void RequestStopByPid(int pid) {
  if (pid > 0) ::kill(pid, SIGTERM);
}

std::vector<std::filesystem::path> RemovableMediaRoots() {
  // Desktop automounters put each volume in a directory named for its label:
  // udisks2 under /run/media/<user>/, older setups under /media/<user>/, and
  // SteamOS mounts the SD card directly under /run/media/. Only the children of
  // those folders are volumes, so only they are returned; the folders
  // themselves are not. At most one level is read.
  std::vector<std::filesystem::path> parents;
  const char* user = std::getenv("USER");
  if (user && *user && std::string(user).find('/') == std::string::npos) {
    parents.push_back(std::filesystem::path("/run/media") / user);
    parents.push_back(std::filesystem::path("/media") / user);
  }
  parents.push_back("/run/media");
  parents.push_back("/media");

  std::vector<std::filesystem::path> roots;
  std::error_code ec;
  for (const auto& parent : parents) {
    if (!std::filesystem::is_directory(parent, ec)) continue;
    std::filesystem::directory_iterator it(
        parent, std::filesystem::directory_options::skip_permission_denied, ec);
    for (; !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
      if (roots.size() >= 16) return roots;
      const std::string name = it->path().filename().string();
      if (name.empty() || name[0] == '.') continue;
      std::error_code status_ec;
      if (!std::filesystem::is_directory(it->path(), status_ec)) continue;
      // /run/media/<user> is itself a child of /run/media; it is a container,
      // not a volume.
      if (user && name == user && parent == "/run/media") continue;
      if (std::find(roots.begin(), roots.end(), it->path()) == roots.end())
        roots.push_back(it->path());
    }
    ec.clear();
  }
  return roots;
}

namespace {

#if defined(__linux__)
// SteamOS Desktop Mode: thps-p8-run wraps this launcher in its own gamescope,
// whose DISPLAY is gamescope's Xwayland (WAYLAND_DISPLAY is unset and
// XDG_CURRENT_DESKTOP says gamescope), so a plain xdg-open would start the file
// manager INSIDE the launcher's window. The session bus is untouched by
// gamescope, so the folder is asked for there first: the freedesktop
// FileManager1.ShowFolders call, which Dolphin answers in the desktop's own
// session (an already running Dolphin opens the window; otherwise the bus
// starts one with the session's activation environment). busctl (systemd) and
// dbus-send are both on SteamOS's read-only image; either one is enough. Only
// when neither reaches a file manager does xdg-open run, and then with the
// desktop's display variables that thps-p8-run saved before wrapping
// (OuterSessionEnvironment), never gamescope's. Local IPC only: no network.
// The path and its URI are positional parameters, never part of the script.
constexpr const char kDesktopOpenScript[] =
    "uri=$1; dir=$2\n"
    "busctl --user --timeout=10 call org.freedesktop.FileManager1 /org/freedesktop/FileManager1 "
    "org.freedesktop.FileManager1 ShowFolders ass 1 \"$uri\" '' >/dev/null 2>&1 && exit 0\n"
    "dbus-send --session --print-reply --reply-timeout=10000 --dest=org.freedesktop.FileManager1 "
    "--type=method_call /org/freedesktop/FileManager1 org.freedesktop.FileManager1.ShowFolders "
    "\"array:string:$uri\" string: >/dev/null 2>&1 && exit 0\n"
    "exec xdg-open \"$dir\"\n";
#endif

// Waits up to a second for the opener, so a fast failure is reported and no
// zombie is left; one still running after that is not a failure.
bool AwaitOpener(pid_t pid) {
  int status = 0;
  for (int i = 0; i < 100; ++i) {
    const pid_t done = ::waitpid(pid, &status, WNOHANG);
    if (done == pid) return WIFEXITED(status) && WEXITSTATUS(status) == 0;
    if (done < 0) return true;
    ::usleep(10 * 1000);
  }
  return true;
}

}  // namespace

bool OpenFolder(const std::filesystem::path& path) {
  // posix_spawn, not system("xdg-open ... &"): the shell's exit status is not
  // the opener's, so the old failure branch could never fire. Detached by
  // design - xdg-open returns quickly but the file manager it starts should
  // outlive this call, and this process is about to exit anyway.
  const std::string target = path.string();
#if defined(__linux__)
  if (InDesktopWrapper(ProcessEnvironment())) {
    std::vector<std::string> entries;
    for (char** e = environ; e && *e; ++e) entries.emplace_back(*e);
    const std::vector<std::string> outer = OuterSessionEnvironment(entries);
    std::vector<char*> envp;
    envp.reserve(outer.size() + 1);
    for (const std::string& entry : outer) envp.push_back(const_cast<char*>(entry.c_str()));
    envp.push_back(nullptr);
    const std::string uri = FileUri(target);
    const char* argv[] = {"/bin/sh", "-c", kDesktopOpenScript, "thps-p8-open-folder",
                          uri.c_str(), target.c_str(), nullptr};
    pid_t pid = -1;
    if (::posix_spawn(&pid, "/bin/sh", nullptr, nullptr, const_cast<char* const*>(argv),
                      envp.data()) != 0)
      return false;
    return AwaitOpener(pid);
  }
#endif
  const char* argv[] = {"xdg-open", target.c_str(), nullptr};
  pid_t pid = -1;
  const int rc = ::posix_spawnp(&pid, "xdg-open", nullptr, nullptr,
                                const_cast<char* const*>(argv), environ);
  if (rc != 0) return false;
  // Do not block on it, but do not leave a zombie either: a second-long wait is
  // longer than xdg-open takes to hand off and shorter than a user notices.
  return AwaitOpener(pid);
}

[[noreturn]] void ExecReplace(const std::vector<std::string>& argv) {
#if defined(__linux__)
  // SteamOS installs RenderDoc's loader system-wide. The runtime probes for
  // that library by name, so merely having the developer tool installed makes
  // every player launch attach it and pay its Vulkan-hook overhead. Release
  // archives carry a tiny library with no RENDERDOC_GetAPI in no-renderdoc/;
  // put it first for every supported launcher path. Developers can opt back
  // into the system library explicitly when they actually want a capture.
  if (const char* allow = std::getenv("THPS_P8_RENDERDOC");
      !allow || std::strcmp(allow, "1") != 0) {
    const std::filesystem::path shadow = SelfDir() / "no-renderdoc";
    if (std::filesystem::is_regular_file(shadow / "librenderdoc.so")) {
      std::string library_path = shadow.string();
      if (const char* inherited = std::getenv("LD_LIBRARY_PATH");
          inherited && *inherited) {
        library_path += ":";
        library_path += inherited;
      }
      ::setenv("LD_LIBRARY_PATH", library_path.c_str(), 1);
    }
  }
#endif
  std::vector<char*> raw;
  raw.reserve(argv.size() + 1);
  for (const std::string& arg : argv) raw.push_back(const_cast<char*>(arg.c_str()));
  raw.push_back(nullptr);
  ::execv(argv[0].c_str(), raw.data());
  std::fprintf(stderr, "thps_p8_gui: could not start %s: %s\n", argv[0].c_str(),
               std::strerror(errno));
  std::_Exit(1);
}

std::filesystem::path SiblingExe(const std::filesystem::path& dir, const char* stem) {
  return dir / stem;
}

int ReserveStdoutChannel() {
  std::fflush(stdout);
  const int channel = fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, 3);
  if (channel < 0) return -1;
  if (dup2(STDERR_FILENO, STDOUT_FILENO) < 0) {
    close(channel);
    return -1;
  }
  return channel;
}

bool WriteStdoutChannel(int channel, const std::string& bytes) {
  if (channel < 0) return false;
  bool ok = true;
  for (std::size_t done = 0; ok && done < bytes.size();) {
    const ssize_t n = write(channel, bytes.data() + done, bytes.size() - done);
    if (n > 0) done += std::size_t(n);
    else if (n < 0 && errno == EINTR) continue;
    else ok = false;
  }
  return close(channel) == 0 && ok;
}

}  // namespace thps::platform
