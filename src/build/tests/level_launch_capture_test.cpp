#include "level_launch_capture.h"

#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
using namespace thps8::level_launch;
void Check(bool v, const char *m) {
  if (!v) {
    std::cerr << "FAIL: " << m << '\n';
    std::exit(1);
  }
}
struct ReadValue {
  std::uint32_t address;
  std::uint32_t value;
  std::size_t size;
};
struct Fixture {
  void *guest{};
  std::uint8_t *base{};
  std::vector<int> events;
  std::vector<ReadValue> values;
  std::size_t next{};
  int throw_read{};
  bool throw_original{};
  bool throw_sink{};
  bool block_original{};
  bool original_entered{};
  bool release_original{};
  int originals{};
  int observations{};
  Observation observation{};
  CaptureCounters counters;
  std::mutex mutex;
  std::condition_variable condition;
  Fixture() {
    static int guest_storage;
    static std::uint8_t base_storage;
    guest = &guest_storage;
    base = &base_storage;
    values = {
        {kManagerGlobalAddress, 0x20000000u, 4}, {0x20000098u, 0xA1B2C3D4u, 4},
        {kManagerGlobalAddress, 0x20000000u, 4}, {0x20000098u, 0xA1B2C3D4u, 4},
        {0x2000009Cu, 0xA1B2C3D4u, 4},           {0x2000003Du, 1, 1},
        {0x2000009Cu, 0xA1B2C3D4u, 4},           {0x2000003Du, 1, 1}};
  }
};
void Original(void *c, void *guest, std::uint8_t *base, std::uint32_t manager,
              std::uint32_t id) {
  auto &f = *static_cast<Fixture *>(c);
  Check(guest == f.guest && base == f.base && manager == 0x20000000u &&
            id == 0xA1B2C3D4u,
        "retail arguments forwarded");
  f.events.push_back(2);
  ++f.originals;
  if (f.throw_original)
    throw std::runtime_error("retail");
  if (f.block_original) {
    std::unique_lock lock(f.mutex);
    f.original_entered = true;
    f.condition.notify_all();
    f.condition.wait(lock, [&] { return f.release_original; });
  }
}
bool Read(void *c, std::uint32_t address, void *destination, std::size_t size) {
  auto &f = *static_cast<Fixture *>(c);
  f.events.push_back(f.originals == 0 ? 1 : 3);
  const auto call = ++f.next;
  if (static_cast<int>(call) == f.throw_read)
    throw std::runtime_error("read");
  Check(call <= f.values.size(), "fixture supplies every read");
  const auto &v = f.values[call - 1];
  Check(address == v.address && size == v.size,
        "exact recovered read address and width");
  if (size == 1)
    *static_cast<std::uint8_t *>(destination) =
        static_cast<std::uint8_t>(v.value);
  else {
    const std::uint8_t b[4] = {static_cast<std::uint8_t>(v.value >> 24),
                               static_cast<std::uint8_t>(v.value >> 16),
                               static_cast<std::uint8_t>(v.value >> 8),
                               static_cast<std::uint8_t>(v.value)};
    std::memcpy(destination, b, 4);
  }
  return true;
}
void Observe(void *c, Observation o, BoundaryOwnerToken) {
  auto &f = *static_cast<Fixture *>(c);
  f.events.push_back(4);
  ++f.observations;
  f.observation = o;
  if (f.throw_sink)
    throw std::runtime_error("sink");
}
Fixture Make() { return Fixture{}; }
CaptureOps Ops(Fixture &f) {
  return {.original_context = &f,
          .original = &Original,
          .read_context = &f,
          .read = &Read,
          .observation_context = &f,
          .observe = &Observe,
          .counters = &f.counters};
}
void Capture(Fixture &f) {
  CaptureAroundOriginal(Ops(f), f.guest, f.base, 0x20000000u, 0xA1B2C3D4u,
                        CallerClass::LaunchLevel, 0x1111u);
}

void TestStableOrderAndAccounting() {
  auto f = Make();
  Capture(f);
  Check(f.originals == 1 && f.observations == 1 && f.next == 8,
        "stable two-pass capture");
  Check(f.events == std::vector<int>({1, 1, 1, 1, 2, 3, 3, 3, 3, 4}),
        "pre/original/post/sink order");
  const auto &o = f.observation;
  Check(o.manager_class == ManagerClass::Usable &&
            o.manager_global_state == ReadState::Stable &&
            o.manager_matches_global &&
            o.pre_level_id_state == ReadState::Stable &&
            o.pre_level_id_matches &&
            o.post_level_id_state == ReadState::Stable &&
            o.post_level_id_matches &&
            o.post_launch_flag_state == ReadState::Stable &&
            o.post_launch_flag_matches,
        "stable correlations");
  const auto c = f.counters.Snapshot();
  Check(c.entries == 1 && c.original_calls == 1 && c.returns == 1 &&
            c.faults == 0 && c.inflight == 0 && c.Balanced(),
        "return equations");
}
void TestTornAndDiagnosticExceptions() {
  auto torn = Make();
  torn.values[6].value = 7;
  Capture(torn);
  Check(torn.observation.post_level_id_state == ReadState::Torn &&
            torn.observation.post_launch_flag_state == ReadState::Torn &&
            !torn.observation.post_level_id_matches &&
            !torn.observation.post_launch_flag_matches,
        "cross-pass post change tears the coherent pair");
  auto entry_torn = Make();
  entry_torn.values[2].value = 0x30000000u;
  Capture(entry_torn);
  Check(entry_torn.observation.manager_global_state == ReadState::Torn &&
            entry_torn.observation.pre_level_id_state == ReadState::Torn &&
            !entry_torn.observation.manager_matches_global &&
            !entry_torn.observation.pre_level_id_matches,
        "cross-pass entry change tears the coherent pair");
  auto read = Make();
  read.throw_read = 5;
  Capture(read);
  auto rc = read.counters.Snapshot();
  Check(read.originals == 1 && read.observations == 1 &&
            read.observation.post_level_id_state == ReadState::Unavailable &&
            rc.diagnostic_read_faults == 1 && rc.Balanced(),
        "read exception contained");
  auto sink = Make();
  sink.throw_sink = true;
  Capture(sink);
  auto sc = sink.counters.Snapshot();
  Check(sink.originals == 1 && sc.sink_faults == 1 && sc.Balanced(),
        "sink exception contained");
}
void TestLiveInflightAccounting() {
  auto f = Make();
  f.block_original = true;
  std::thread worker([&] { Capture(f); });
  {
    std::unique_lock lock(f.mutex);
    f.condition.wait(lock, [&] { return f.original_entered; });
  }
  const auto live = f.counters.Snapshot();
  Check(live.entries == 1 && live.original_calls == 1 && live.returns == 0 &&
            live.faults == 0 && live.inflight == 1 && live.Balanced(),
        "live inflight equations balance while retail is blocked");
  {
    std::lock_guard lock(f.mutex);
    f.release_original = true;
  }
  f.condition.notify_all();
  worker.join();
  const auto terminal = f.counters.Snapshot();
  Check(terminal.returns == 1 && terminal.inflight == 0 && terminal.Balanced(),
        "terminal equations balance after retail returns");
}
void TestRetailFaultPropagation() {
  auto f = Make();
  f.throw_original = true;
  bool propagated = false;
  try {
    Capture(f);
  } catch (const std::runtime_error &) {
    propagated = true;
  }
  const auto c = f.counters.Snapshot();
  Check(propagated && f.originals == 1 && f.observations == 0 && f.next == 4,
        "retail fault propagation");
  Check(c.entries == 1 && c.original_calls == 1 && c.returns == 0 &&
            c.faults == 1 && c.inflight == 0 && c.Balanced(),
        "fault equations");
}
void TestNullSinkAndReader() {
  auto f = Make();
  auto ops = Ops(f);
  ops.observe = nullptr;
  ops.read = nullptr;
  CaptureAroundOriginal(ops, f.guest, f.base, 0x20000000u, 0xA1B2C3D4u,
                        CallerClass::LaunchLevel, 0x1111u);
  Check(f.originals == 1 && f.next == 0 && f.counters.Snapshot().Balanced(),
        "null sink/read preserves retail");
}
} // namespace
int main() {
  TestStableOrderAndAccounting();
  TestTornAndDiagnosticExceptions();
  TestRetailFaultPropagation();
  TestLiveInflightAccounting();
  TestNullSinkAndReader();
}
