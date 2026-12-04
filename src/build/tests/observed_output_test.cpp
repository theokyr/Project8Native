#include "observed_output.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <limits>

int main() {
  using namespace thps8::display;
  assert(FormatObservedOutput(std::nullopt) == "OUTPUT CHECK: UNAVAILABLE");
  assert(FormatObservedOutput(ObservedOutput{}) == "OUTPUT CHECK: UNAVAILABLE");
  assert(FormatObservedOutput(ObservedOutput{0, {1280, 800}}) ==
         "OUTPUT CHECK: UNAVAILABLE");
  assert(FormatObservedOutput(ObservedOutput{1, {0, 800}}) ==
         "OUTPUT CHECK: UNAVAILABLE");
  assert(FormatObservedOutput(ObservedOutput{1, {1280, 0}}) ==
         "OUTPUT CHECK: UNAVAILABLE");
  const ObservedOutput original{7, {1280, 800}};
  auto current = original;
  assert(FormatObservedOutput(current) == "OUTPUT CHECK: 1280 X 800");
  current = {8, {1001, 777}};
  assert(FormatObservedOutput(current) == "OUTPUT CHECK: 1001 X 777");
  assert(FormatObservedOutput(original) == "OUTPUT CHECK: 1280 X 800");
  assert(FormatObservedOutput(ObservedOutput{9, {1, 1}}) ==
         "OUTPUT CHECK: 1 X 1");
  constexpr auto maximum = std::numeric_limits<std::uint32_t>::max();
  assert(FormatObservedOutput(ObservedOutput{10, {maximum, maximum}}) ==
         "OUTPUT CHECK: 4294967295 X 4294967295");
  assert(FormatObservedOutput(current).size() <= 64);
}
