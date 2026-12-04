// Test-only linker wrapper. NEVER link into the shipped supervisor.
// Root links a separate preparation driver with -Wl,--wrap=fsync and this TU.
// Configure one immutable fault spec per driver process using BOTH:
//   THPS_TEST_FSYNC_FAIL_PATH=<exact absolute /proc/self/fd target>
//   THPS_TEST_FSYNC_FAIL_OCCURRENCE=<canonical positive uint64>
// Only the Nth matching parent fsync fails. Missing/invalid configuration and
// every other fsync delegate unchanged. Children execute a separate interpreter
// with explicit recipe environment; no Python/native child is interposed.

#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <unistd.h>

extern "C" int __real_fsync(int fd);

extern "C" int __wrap_fsync(int fd) {
  const char* wanted = std::getenv("THPS_TEST_FSYNC_FAIL_PATH");
  const char* occurrence = std::getenv("THPS_TEST_FSYNC_FAIL_OCCURRENCE");
  if (!wanted || !occurrence) return __real_fsync(fd);
  const std::size_t path_size = strnlen(wanted, 4097);
  const std::size_t number_size = strnlen(occurrence, 21);
  if (!path_size || path_size > 4096 || wanted[0] != '/' ||
      !number_size || number_size > 20 || occurrence[0] < '1' ||
      occurrence[0] > '9') return __real_fsync(fd);
  std::uint64_t nth = 0;
  const auto parsed = std::from_chars(occurrence, occurrence + number_size, nth);
  if (parsed.ec != std::errc{} || parsed.ptr != occurrence + number_size || !nth)
    return __real_fsync(fd);
  std::array<char, 64> descriptor{};
  const int length = std::snprintf(descriptor.data(), descriptor.size(),
                                   "/proc/self/fd/%d", fd);
  if (length <= 0 || static_cast<std::size_t>(length) >= descriptor.size())
    return __real_fsync(fd);
  std::array<char, 4097> target{};
  const auto count = ::readlink(descriptor.data(), target.data(), target.size());
  if (count <= 0 || static_cast<std::size_t>(count) != path_size ||
      std::string_view(target.data(), static_cast<std::size_t>(count)) !=
          std::string_view(wanted, path_size)) return __real_fsync(fd);

  static std::atomic<std::uint64_t> matches{0};
  const auto previous = matches.fetch_add(1, std::memory_order_relaxed);
  if (previous == nth - 1) {
    constexpr char marker[] = "native-prepare-test-fsync: injected EIO\n";
    // Best-effort test diagnostic; do not overwrite the injected errno.
    const auto ignored = ::write(STDERR_FILENO, marker, sizeof(marker) - 1);
    (void)ignored;
    errno = EIO;
    return -1;
  }
  return __real_fsync(fd);
}
