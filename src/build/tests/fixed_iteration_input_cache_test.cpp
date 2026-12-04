#include "fixed_iteration_input_cache.h"

#include <cstdlib>
#include <iostream>
#include <limits>

namespace {
using namespace thps8::input;
using Cache = ObservedIterationInputCache;
void Check(bool ok, const char* message) {
  if (!ok) {
    std::cerr << "fixed_iteration_input_cache_test: " << message << '\n';
    std::exit(1);
  }
}
Cache::Packet Packet(std::uint8_t seed) {
  Cache::Packet packet{};
  for (std::size_t i = 0; i < packet.size(); ++i)
    packet[i] = static_cast<std::uint8_t>(seed + i * 13);
  return packet;
}
void FrozenPackets() {
  Cache cache;
  const ObservedMainIteration first{7, 1}, second{7, 2};
  Check(cache.Begin(first), "first iteration admitted");
  Cache::Result result{99, true, Packet(44)};
  const auto sentinel = result.packet;
  for (std::uint32_t user = 0; user < 4; ++user) {
    Check(!cache.Lookup(first, user, &result), "first poll is natural");
    Check(result.status == 99 && result.packet == sentinel, "miss leaves output intact");
    const auto packet = Packet(static_cast<std::uint8_t>(user));
    Check(cache.StoreFirst(first, user, 0, &packet), "cache first success per user");
    const auto changed = Packet(123);
    Check(!cache.StoreFirst(first, user, 0, &changed), "later input cannot overwrite");
  }
  for (unsigned poll = 0; poll < 11; ++poll) for (std::uint32_t user = 0; user < 4; ++user) {
    Check(cache.Lookup(first, user, &result), "repeat poll hits");
    Check(result.status == 0 && result.writes_packet && result.packet == Packet(user),
          "exact per-user bytes retained regardless of poll count");
  }
  Check(cache.End(first) && cache.Begin(second), "next observed iteration begins");
  Check(!cache.Lookup(first, 0, &result) && !cache.Lookup(second, 0, &result),
        "old token stale and next iteration starts uncached");
  const auto changed = Packet(123);
  Check(cache.StoreFirst(second, 0, 0, &changed) && cache.Lookup(second, 0, &result),
        "new iteration captures changed natural input");
  Check(result.packet == changed, "new bytes observable next iteration");
}
void FailureAndGuards() {
  Cache cache;
  const ObservedMainIteration token{7, 10}, other{8, 10};
  Cache::Result result{};
  Check(!cache.Begin({0, 1}) && !cache.Begin({7, 0}), "zero identity rejected");
  Check(cache.Begin(token), "nonzero starting iteration accepted");
  Check(!cache.Begin(token) && !cache.Begin({7, 9}) && !cache.Begin(other),
        "repeat, stale and wrong owner cannot begin");
  Check(!cache.Begin({7, 11}), "nested begin cannot retire an active iteration");
  Check(!cache.StoreFirst(other, 0, 0, nullptr) && !cache.End(other), "wrong owner bypasses");
  Check(!cache.StoreFirst(token, 0, 0, nullptr), "null success cannot supply bytes");
  Check(!cache.Lookup(token, 0, &result), "null success did not freeze uninitialized data");
  const auto poison = Packet(255);
  for (std::uint32_t user = 0; user < 4; ++user) {
    const std::uint32_t error = user == 3 ? UINT32_MAX : 1167 + user;
    Check(cache.StoreFirst(token, user, error, &poison), "first failure retained");
    Check(cache.Lookup(token, user, &result) && result.status == error &&
          !result.writes_packet && result.packet == Cache::Packet{},
          "failure preserves status, never authorizes destination write");
  }
  for (std::uint32_t user : {4u, 255u, UINT32_MAX}) {
    Check(!cache.Lookup(token, user, &result) && !cache.StoreFirst(token, user, 0, &poison),
          "unsupported users bypass including ANY_USER normalization");
  }
  Check(!cache.Lookup(token, 0, nullptr), "null host result safe");
  Check(cache.End(token) && !cache.End(token), "end retires exact iteration");
  Check(!cache.Begin({8, 11}), "owner remains bound after end");
  Check(cache.Begin({7, 11}) && cache.End({7, 11}), "zero-poll iteration is valid");
  Check(cache.Begin({7, std::numeric_limits<std::uint64_t>::max()}), "maximum serial valid");
  Check(!cache.Begin({7, 1}), "serial wrap cannot revive old identity");
}
}  // namespace
int main() {
  FrozenPackets();
  FailureAndGuards();
  std::cout << "fixed_iteration_input_cache_test: passed\n";
}
