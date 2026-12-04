// Authored CPU regression for SDK patch 0160. Link this test with the actual
// patched memory_posix.cpp as a separate object, -ffunction-sections and
// -Wl,--gc-sections,--wrap=memfd_create,--wrap=ftruncate64,--wrap=close.
// No GPU, guest Memory instance, /proc inspection, or copied mapping helper.
//
// Reproduce with clang 20 / Ubuntu 24.04 (C++ mode predefines _GNU_SOURCE).
// Set sdk to the pinned SDK header tree, repo to the source repository, and work
// to a NEW private directory. This patches only a copied production TU:
//   mkdir -p "$work/src/core"
//   cp "$sdk/src/core/memory_posix.cpp" "$work/src/core/"
//   patch_file="$repo/games/tony-hawks-project-8/recomp/patches/rexglue-sdk-v0.10.0/0160-fix-linux-use-anonymous-guest-memory.patch"
//   patch --directory="$work" --strip=1 --fuzz=0 --input="$patch_file"
//   clang++ -std=c++23 -march=x86-64-v2 -O1 -DNDEBUG -fno-lto \
//     -ffunction-sections -fdata-sections -I"$sdk/include" \
//     -I"$sdk/out/build/linux-amd64-ubuntu24/include" \
//     -I"$sdk/thirdparty/fmt/include" -I"$sdk/thirdparty/spdlog/include" \
//     -I"$sdk/thirdparty/simde" "$work/src/core/memory_posix.cpp" \
//     "$repo/games/tony-hawks-project-8/recomp/build/tests/sdk_linux_memory_lifecycle_test.cpp" \
//     -Wl,--gc-sections,--wrap=memfd_create,--wrap=ftruncate64,--wrap=close \
//     -pthread -lrt -o "$work/lifecycle-test"
//   "$work/lifecycle-test"
// The two translation units link without SDK objects or stubs. For a negative
// control, substitute the ORIGINAL "$sdk/src/core/memory_posix.cpp": expect
// exit 1 with "mapping is not anonymous and correctly sized". Its only named
// object is the test-owned O_EXCL sentinel, cleaned on that failure too.
#include <rex/memory/utils.h>

#if REX_PLATFORM_LINUX && !REX_PLATFORM_ANDROID
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <limits>
#include <poll.h>
#include <signal.h>
#include <stdexcept>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {
using namespace rex::memory;
struct Calls {
  int create = 0, truncate = 0, close = 0, last_fd = -1;
  int create_error = 0, truncate_error = 0;
  bool poison_close_errno = false;
} calls;
void check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}
}

extern "C" int __real_memfd_create(const char*, unsigned int);
extern "C" int __real_ftruncate64(int, off64_t);
extern "C" int __real_close(int);
extern "C" int __wrap_memfd_create(const char* name, unsigned int flags) {
  ++calls.create;
  if (calls.create_error) { errno = calls.create_error; return -1; }
  calls.last_fd = __real_memfd_create(name, flags);
  return calls.last_fd;
}
extern "C" int __wrap_ftruncate64(int fd, off64_t length) {
  ++calls.truncate;
  if (calls.truncate_error) { errno = calls.truncate_error; return -1; }
  return __real_ftruncate64(fd, length);
}
extern "C" int __wrap_close(int fd) {
  if (fd == calls.last_fd) ++calls.close;
  const int result = __real_close(fd);
  if (calls.poison_close_errno) errno = EBUSY;
  return result;
}

namespace {
struct Handle {
  FileMappingHandle fd;
  std::string name;
  ~Handle() { if (fd != kFileMappingHandleInvalid) CloseFileMappingHandle(fd, name); }
  void close() {
    check(fd != kFileMappingHandleInvalid, "double handle close in test");
    const int old_fd = static_cast<int>(fd);
    CloseFileMappingHandle(fd, name);
    fd = kFileMappingHandleInvalid;
    errno = 0;
    check(fcntl(old_fd, F_GETFD) == -1 && errno == EBADF, "handle was not closed");
  }
};
struct View {
  FileMappingHandle fd;
  void* data;
  size_t size;
  ~View() { if (data) UnmapFileView(fd, data, size); }
  void unmap() {
    check(data && UnmapFileView(fd, data, size), "unmap failed");
    data = nullptr;
  }
  uint32_t& word() { return *static_cast<uint32_t*>(data); }
};
View view(FileMappingHandle fd, size_t size, size_t offset = 0,
          PageAccess access = PageAccess::kReadWrite) {
  void* data = MapFileView(fd, nullptr, size, access, offset);
  check(data != nullptr, "MapFileView failed");
  return {fd, data, size};
}
struct Sentinel {
  std::string name = "xenia_memory_sdk_lifecycle_" + std::to_string(getpid());
  std::string shm_name = "/" + name;
  int fd = -1;
  struct stat original {};
  static constexpr std::array<unsigned char, 8> marker{0x16, 0x60, 0x21, 0x09, 1, 2, 3, 4};
  explicit Sentinel(size_t page) {
    fd = shm_open(shm_name.c_str(), O_CREAT | O_EXCL | O_RDWR, 0600);
    check(fd >= 0, "exclusive sentinel creation failed");
    try {
      check(ftruncate(fd, static_cast<off_t>(page)) == 0, "sentinel truncate failed");
      check(pwrite(fd, marker.data(), marker.size(), 0) == ssize_t(marker.size()), "sentinel write failed");
      check(fstat(fd, &original) == 0, "sentinel stat failed");
    } catch (...) {
      __real_close(fd);
      shm_unlink(shm_name.c_str());
      throw;
    }
  }
  ~Sentinel() {
    if (fd >= 0) __real_close(fd);
    // This test created the name exclusively and is its only owner.
    shm_unlink(shm_name.c_str());
  }
  void unchanged() const {
    struct stat named {}, opened {};
    const std::string path = "/dev/shm/" + name;
    check(lstat(path.c_str(), &named) == 0, "SDK removed the unrelated named sentinel");
    check(fstat(fd, &opened) == 0, "sentinel descriptor invalid");
    for (const auto& value : {named, opened})
      check(value.st_dev == original.st_dev && value.st_ino == original.st_ino &&
            value.st_size == original.st_size, "SDK replaced or resized the named sentinel");
    std::array<unsigned char, marker.size()> value{};
    check(pread(fd, value.data(), value.size(), 0) == ssize_t(value.size()) && value == marker,
          "SDK modified the named sentinel contents");
  }
};
Handle create(const std::string& name, size_t length,
              PageAccess access = PageAccess::kReadWrite) {
  const auto fd = CreateFileMappingHandle(name, length, access, false);
  check(fd != kFileMappingHandleInvalid, "CreateFileMappingHandle failed");
  try {
    struct stat st {};
    check(fstat(static_cast<int>(fd), &st) == 0 && st.st_nlink == 0 &&
          st.st_size == static_cast<off_t>(length), "mapping is not anonymous and correctly sized");
    const int flags = fcntl(static_cast<int>(fd), F_GETFD);
    check(flags >= 0 && (flags & FD_CLOEXEC) != 0, "mapping lacks FD_CLOEXEC");
  } catch (...) {
    CloseFileMappingHandle(fd, name);
    throw;
  }
  return {fd, name};
}
void aliases_and_close(const Sentinel& sentinel, size_t page) {
  calls = {};
  auto handle = create(sentinel.name, page * 2);
  check(calls.create == 1 && calls.truncate == 1, "production creation seam not exercised");
  auto first = view(handle.fd, page);
  auto alias = view(handle.fd, page);
  auto second_page = view(handle.fd, page, page);
  check(first.word() == 0 && second_page.word() == 0, "new backing is not zero initialized");
  first.word() = 0x12345678;
  second_page.word() = 0x89abcdef;
  check(alias.word() == first.word(), "same-handle aliases do not share writes");
  alias.unmap();
  alias.data = MapFileView(handle.fd, nullptr, page, PageAccess::kReadWrite, 0);
  check(alias.data && alias.word() == first.word(), "data lost across unmap/remap");
  void* reserved = mmap(nullptr, page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  check(reserved != MAP_FAILED, "test-owned reservation failed");
  void* fixed = MapFileView(handle.fd, reserved, page, PageAccess::kReadWrite, page);
  if (fixed != reserved) { munmap(reserved, page); check(false, "fixed view did not replace reservation"); }
  View fixed_view{handle.fd, fixed, page};
  check(fixed_view.word() == second_page.word(), "fixed offset alias mismatch");
  auto readonly = view(handle.fd, page, 0, PageAccess::kReadOnly);
  check(readonly.word() == first.word(), "read-only alias mismatch");
  check(MapFileView(handle.fd, nullptr, page, PageAccess::kReadWrite, 1) == nullptr,
        "misaligned file offset accepted");
  check(MapFileView(handle.fd, nullptr, 0, PageAccess::kReadWrite, 0) == nullptr,
        "zero-length mmap unexpectedly succeeded");
  check(fcntl(static_cast<int>(handle.fd), F_GETFD) >= 0, "failed mapping closed backing fd");
  sentinel.unchanged();
  handle.close();
  first.word() = 0x87654321;
  check(alias.word() == first.word() && readonly.word() == first.word(),
        "closing fd invalidated live shared mappings");
  sentinel.unchanged();
}
void independent_names_and_execute(const Sentinel& sentinel, size_t page) {
  auto one = create(sentinel.name, page);
  auto two = create(sentinel.name, page);
  auto a = view(one.fd, page);
  auto b = view(two.fd, page);
  a.word() = 1; b.word() = 2;
  check(a.word() == 1 && b.word() == 2, "same diagnostic name reused backing");
  one.close();
  check(b.word() == 2, "closing one name affected independent handle");
  auto long_name = create(std::string(300, 'x'), page);
  auto executable = create(sentinel.name, page, PageAccess::kExecuteReadWrite);
  auto rx = view(executable.fd, page, 0, PageAccess::kExecuteReadOnly);
  auto rwx = view(executable.fd, page, 0, PageAccess::kExecuteReadWrite);
  rwx.word() = 42;
  check(rx.word() == 42, "executable view alias mismatch");
  sentinel.unchanged();
}
void failures(const Sentinel& sentinel, size_t page) {
  for (int error : {ENOSYS, EMFILE, ENOMEM}) {
    calls = {}; calls.create_error = error;
    errno = 0;
    check(CreateFileMappingHandle(sentinel.name, page, PageAccess::kReadWrite, false) ==
              kFileMappingHandleInvalid && errno == error, "creation failure was hidden");
    check(calls.create == 1 && calls.truncate == 0 && calls.close == 0,
          "creation failure performed extra backing operations");
    sentinel.unchanged();
  }
  calls = {}; calls.truncate_error = ENOSPC; calls.poison_close_errno = true;
  errno = 0;
  check(CreateFileMappingHandle(sentinel.name, page, PageAccess::kReadWrite, false) ==
            kFileMappingHandleInvalid && errno == ENOSPC, "truncate failure errno was lost");
  check(calls.create == 1 && calls.truncate == 1 && calls.close == 1 && calls.last_fd >= 0,
        "truncate failure did not close exactly its created descriptor");
  errno = 0;
  check(fcntl(calls.last_fd, F_GETFD) == -1 && errno == EBADF, "truncate failure leaked fd");
  calls = {};
  for (PageAccess access : {PageAccess::kNoAccess, PageAccess::kReadOnly,
                           PageAccess::kExecuteReadOnly, static_cast<PageAccess>(99)}) {
    errno = 0;
    check(CreateFileMappingHandle(sentinel.name, page, access, false) == kFileMappingHandleInvalid &&
          errno == EINVAL, "unsupported creation access accepted");
  }
  errno = 0;
  check(CreateFileMappingHandle(sentinel.name, std::numeric_limits<size_t>::max(),
            PageAccess::kReadWrite, false) == kFileMappingHandleInvalid && errno == EOVERFLOW,
        "unrepresentable backing length accepted");
  check(calls.create == 0 && calls.truncate == 0 && calls.close == 0,
        "invalid arguments allocated a descriptor");
  sentinel.unchanged();
}
int reap(pid_t pid) {
  int status = 0;
  pid_t result;
  do { result = waitpid(pid, &status, 0); } while (result < 0 && errno == EINTR);
  check(result == pid, "waitpid failed");
  return status;
}
void descriptor_zero(const Sentinel& sentinel, size_t page) {
  const pid_t child = fork();
  check(child >= 0, "fd-zero fork failed");
  if (child == 0) {
    alarm(5);
    calls = {};
    __real_close(STDIN_FILENO);
    const auto fd = CreateFileMappingHandle(sentinel.name, page, PageAccess::kReadWrite, false);
    if (fd != 0) _exit(10);
    void* data = MapFileView(fd, nullptr, page, PageAccess::kReadWrite, 0);
    if (!data) _exit(11);
    *static_cast<uint32_t*>(data) = 7;
    CloseFileMappingHandle(fd, sentinel.name);
    if (fcntl(0, F_GETFD) != -1 || errno != EBADF || *static_cast<uint32_t*>(data) != 7) _exit(12);
    if (!UnmapFileView(fd, data, page)) _exit(13);
    _exit(0);
  }
  const int status = reap(child);
  check(WIFEXITED(status) && WEXITSTATUS(status) == 0, "descriptor-zero lifecycle failed");
  sentinel.unchanged();
}
void abrupt_exit(const Sentinel& sentinel, size_t page, bool kill_child) {
  int ready[2];
  check(pipe2(ready, O_CLOEXEC) == 0, "readiness pipe failed");
  const pid_t child = fork();
  check(child >= 0, "abrupt-exit fork failed");
  if (child == 0) {
    alarm(5);
    __real_close(ready[0]);
    calls = {};
    const auto fd = CreateFileMappingHandle(sentinel.name, page, PageAccess::kReadWrite, false);
    struct stat st {};
    if (fd == kFileMappingHandleInvalid || fstat(static_cast<int>(fd), &st) != 0 || st.st_nlink != 0)
      _exit(20);
    void* data = MapFileView(fd, nullptr, page, PageAccess::kReadWrite, 0);
    if (!data) _exit(21);
    *static_cast<volatile uint32_t*>(data) = 0x01600009;
    const unsigned char marker = 1;
    if (write(ready[1], &marker, 1) != 1) _exit(22);
    if (!kill_child) _exit(0); // Intentionally no Unmap/Close/destructors.
    for (;;) pause();
  }
  __real_close(ready[1]);
  pollfd pending{ready[0], POLLIN, 0};
  int polled;
  do { polled = poll(&pending, 1, 4000); } while (polled < 0 && errno == EINTR);
  unsigned char marker = 0;
  const bool reported = polled == 1 && read(ready[0], &marker, 1) == 1 && marker == 1;
  __real_close(ready[0]);
  if (kill_child || !reported) kill(child, SIGKILL);
  const int status = reap(child);
  check(reported, "child did not report a populated anonymous mapping");
  check(kill_child ? WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL
                   : WIFEXITED(status) && WEXITSTATUS(status) == 0,
        "child termination did not match requested path");
  sentinel.unchanged();
}
}

int main() {
  try {
    const size_t page = page_size();
    Sentinel sentinel(page);
    aliases_and_close(sentinel, page);
    independent_names_and_execute(sentinel, page);
    failures(sentinel, page);
    descriptor_zero(sentinel, page);
    abrupt_exit(sentinel, page, false);
    abrupt_exit(sentinel, page, true);
    sentinel.unchanged();
    std::cout << "SDK Linux memory lifecycle: aliases/remap/close, independent names, "
                 "RO/RX/RWX views, FD_CLOEXEC/fd0, creation/truncate failures, "
                 "_exit/SIGKILL and named sentinel: PASS\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "SDK Linux memory lifecycle: " << error.what() << '\n';
    return 1;
  }
}
#else
int main() { return 77; }
#endif
