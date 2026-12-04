#include "producer_gate.h"

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <latch>
#include <thread>

namespace {

void Check(bool condition, const char* expression) {
  if (condition) return;
  std::cerr << "FAIL: " << expression << '\n';
  std::exit(1);
}

#define CHECK(expression) Check(static_cast<bool>(expression), #expression)

void TestSealIsAnAtomicAdmissionAndCompletionBarrier() {
  thps8::hooks::ProducerGate gate;
  auto admitted = gate.TryAcquire();
  CHECK(admitted);

  std::latch seal_started(1);
  std::atomic<bool> seal_returned = false;
  std::thread shutdown([&] {
    seal_started.count_down();
    gate.SealAndWait();
    seal_returned.store(true, std::memory_order_release);
  });
  seal_started.wait();
  while (!gate.Sealed()) std::this_thread::yield();

  CHECK(!gate.TryAcquire());
  CHECK(!seal_returned.load(std::memory_order_acquire));
  admitted = {};
  shutdown.join();
  CHECK(seal_returned.load(std::memory_order_acquire));
  CHECK(!gate.TryAcquire());

  // Concurrent callers observe the same already-completed barrier.
  std::thread second([&] { gate.SealAndWait(); });
  second.join();
}

}  // namespace

int main() {
  TestSealIsAnAtomicAdmissionAndCompletionBarrier();
  return 0;
}
