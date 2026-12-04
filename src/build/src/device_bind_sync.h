// Keeping an interrupt from being in flight across a device unbind.
//
// `sub_823B9770` stores its device argument into `user_data+12184` and handles a zero argument as "no device
// bound". `sub_823BB010` then dereferences `*(device+36)` with no null check, which is the `read of guest 0x24`.
//
// Checking the word before dispatching narrows the window but cannot close it: the guest can unbind between the
// check and the dispatch, and the interrupt is then in flight against a device that no longer exists. Skipping
// guest code or reordering the title's own release is not an option - the title's order is correct on hardware.
// What is missing natively is mutual exclusion: on hardware an interrupt and a device teardown do not overlap.
//
// So the bind path and the delivery thread share one mutex. Delivery holds it for the dispatch; the bind hook holds
// it across the store. The guest's own ordering is untouched - it simply cannot be interrupted in the middle of
// changing the binding.
#ifndef THPS_DEVICE_BIND_SYNC_H_
#define THPS_DEVICE_BIND_SYNC_H_

#include <atomic>
#include <mutex>
#include <cstdint>

namespace thps::device_bind {

inline std::recursive_mutex& Mutex() {
  static std::recursive_mutex mutex;
  return mutex;
}

// Set by the bind hook so delivery can skip ticks while nothing is bound, without polling guest memory.
inline std::atomic<std::uint32_t>& Bound() {
  static std::atomic<std::uint32_t> bound{0};
  return bound;
}

}  // namespace thps::device_bind

#endif  // THPS_DEVICE_BIND_SYNC_H_
