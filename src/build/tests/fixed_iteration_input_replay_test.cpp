#include "fixed_iteration_input_replay.h"
#include <array>
#include <cassert>
#include <cstdint>
#include <iostream>

namespace {
union Register {
  std::uint64_t u64;
  std::int64_t s64;
};
struct Context {
  Register r3, r4, r5;
  std::array<std::uint64_t, 32> unrelated;
  std::uint64_t lr;
};
using Result = thps8::input::ObservedIterationInputCache::Result;
Context Seed() {
  Context context{{0xFFFFFFFF00000002}, {0xABCD000012345678}, {0xFEED}, {},
                  0x823A643C};
  context.unrelated.fill(0x1212121234343434);
  return context;
}
void CheckContext(const Context& context, const Context& before,
                  std::uint32_t status) {
  assert(context.r3.u64 == status);
  assert(context.r4.u64 == 0);
  assert(context.r5.u64 == before.r4.u64);
  assert(context.unrelated == before.unrelated && context.lr == before.lr);
}
}

int main() {
  const auto before = Seed();
  Result success{};
  success.writes_packet = true;
  for (std::size_t i = 0; i < success.packet.size(); ++i)
    success.packet[i] = static_cast<std::uint8_t>(i * 17);
  std::array<std::uint8_t, 18> destination;
  destination.fill(0xCA);
  auto context = before;
  thps8::input::ReplayObservedInput(context, destination.data() + 1, success);
  CheckContext(context, before, 0);
  assert(destination.front() == 0xCA && destination.back() == 0xCA);
  for (std::size_t i = 0; i < success.packet.size(); ++i)
    assert(destination[i + 1] == success.packet[i]);

  context = before;
  thps8::input::ReplayObservedInput(context, nullptr, success);
  CheckContext(context, before, 0);
  for (const auto status : {1167u, UINT32_MAX}) {
    const Result failure{status, false, success.packet};
    context = before;
    destination.fill(0xCA);
    thps8::input::ReplayObservedInput(context, destination.data() + 1, failure);
    CheckContext(context, before, status);
    for (auto byte : destination) assert(byte == 0xCA);
    context = before;
    thps8::input::ReplayObservedInput(context, nullptr, failure);
    CheckContext(context, before, status);
  }
  std::cout << "fixed_iteration_input_replay_test: passed\n";
}
