#include "../src/platform.h"

#include <charconv>
#include <cstdio>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>

namespace {

int g_failures = 0;

void Check(bool condition, const char* message) {
  if (condition) return;
  std::cerr << "FAIL: " << message << '\n';
  ++g_failures;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc == 2 && std::string_view(argv[1]).starts_with("--emit=")) {
    const std::string_view value(argv[1] + 7);
    std::size_t count = 0;
    const auto parsed =
        std::from_chars(value.data(), value.data() + value.size(), count);
    if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size())
      return 2;
    for (std::size_t index = 0; index < count; ++index) std::putchar('x');
    std::fflush(stdout);
    return 0;
  }

  const std::string self = argv[0];
  const auto exact = thps::platform::RunBounded({self, "--emit=64"}, 64);
  Check(exact.ran && exact.exit_code == 0 && !exact.stdout_overflow &&
            exact.out == std::string(64, 'x'),
        "bounded runner retains an exact-limit unterminated stdout body");

  const auto overflow = thps::platform::RunBounded({self, "--emit=65"}, 64);
  Check(overflow.ran && overflow.exit_code == -1 &&
            overflow.stdout_overflow && overflow.out.empty(),
        "bounded runner terminates and discards an over-limit unterminated body");
  return g_failures == 0 ? 0 : 1;
}
