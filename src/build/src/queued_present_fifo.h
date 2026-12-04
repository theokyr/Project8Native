// Running the title's queued GPU callbacks where the GPU would have reached them.
//
// `sub_823B61C0(device, 1, callback, parameter)` only *appends* `callback` to the command queue; on hardware the GPU
// runs it later, when it reaches that point in the ring - after the rest of that frame's commands, including the RT0
// re-bind and the job preparation. Running it inline at queue time puts it inside exactly those windows, which is the
// shape of both remaining faults: a present between the RT0 unbind and its re-bind, and a render pass visiting a job
// between its claim and its preparation.
//
// So each callback is held in a FIFO and drained at the next submission boundary, on the thread that queued it:
//   * the next `sub_823B61C0` entry (the next submit),
//   * the next Present (`sub_823BB778`).
// Never on the delivery thread - that is what produced the million-violation storms when the callback was dispatched
// from there - and each entry runs exactly once, removed under the mutex before it is invoked.
#ifndef THPS_QUEUED_PRESENT_FIFO_H_
#define THPS_QUEUED_PRESENT_FIFO_H_

#include <cstdint>
#include <atomic>
#include <deque>
#include <mutex>

#include <rex/ppc/func.h>
#include <rex/runtime.h>
#include <rex/thread.h>

namespace thps::queued_present {

struct Item {
  std::uint32_t callback = 0;
  std::uint32_t parameter = 0;
  std::uint32_t thread = 0;  // only the queueing thread may run it
};

inline std::mutex& Mutex() {
  static std::mutex mutex;
  return mutex;
}

inline std::deque<Item>& Queue() {
  static std::deque<Item> queue;
  return queue;
}

inline void Push(std::uint32_t callback, std::uint32_t parameter, std::uint32_t thread) {
  std::lock_guard lock(Mutex());
  Queue().push_back(Item{callback, parameter, thread});
}

// Takes the entries queued by `thread`, oldest first, so they can be run after the lock is released. Removing them
// here - rather than after running - is what keeps the "exactly once" guarantee even if a callback re-enters.
inline std::deque<Item> TakeFor(std::uint32_t thread) {
  std::deque<Item> mine;
  std::lock_guard lock(Mutex());
  auto& queue = Queue();
  for (auto it = queue.begin(); it != queue.end();) {
    if (it->thread == thread) {
      mine.push_back(*it);
      it = queue.erase(it);
    } else {
      ++it;
    }
  }
  return mine;
}

// Runs everything this thread queued, oldest first. Called at the two points the decomp shows as "the GPU reached
// here": the next submit (`sub_823B61C0` entry) and the present (`sub_823BB778`). Entries are removed under the mutex
// before they are invoked, so a callback runs exactly once even if it re-enters.
inline void DrainOnCurrentThread() {
  const std::uint32_t thread = static_cast<std::uint32_t>(rex::thread::current_thread_id());
  auto pending = TakeFor(thread);
  if (pending.empty()) return;
  auto* runtime = rex::Runtime::instance();
  auto* dispatcher = runtime != nullptr ? runtime->function_dispatcher() : nullptr;
  if (dispatcher == nullptr) return;
  for (const auto& item : pending) {
    if (::PPCFunc* function = dispatcher->GetFunction(item.callback); function != nullptr) {
      static std::atomic<std::uint32_t> logged{0};
      if (logged.fetch_add(1, std::memory_order_relaxed) < 4) {
        REXLOG_INFO("queued present: draining callback {:08X} (param {}) at a submission boundary", item.callback,
                    item.parameter);
      }
      ::rex::ppc::GuestToHostFunction<void>(function, item.parameter);
    }
  }
}

inline std::size_t Pending() {
  std::lock_guard lock(Mutex());
  return Queue().size();
}

}  // namespace thps::queued_present

#endif  // THPS_QUEUED_PRESENT_FIFO_H_
