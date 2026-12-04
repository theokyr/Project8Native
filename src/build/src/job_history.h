// One job's life, so a fault can be answered from its history instead of a theory.
//
// Fault A is one job that reaches `sub_8234ABE0` with `+308 == 0`, and three hypotheses have been closed by
// measurement (pool exhaustion, a freed block, a non-job node). What remains is a specific history: which of the three
// constructors built it, whether either filler ran on it, and what input made the filler skip. This table keeps that
// per address.
//
// Diagnostic only, gated by `guest_native_job_census`, so a mutex is affordable: the visited call runs a handful of
// times per pass rather than per draw.
#ifndef THPS_JOB_HISTORY_H_
#define THPS_JOB_HISTORY_H_

#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <unordered_map>

#include <rex/thread.h>

namespace thps::job_history {

enum class Ctor : std::uint32_t {
  kNone = 0,
  k8234AB70 = 1,
  k8234ADE8 = 2,
  k8234AB00 = 3,
};

struct Entry {
  std::uint32_t address = 0;
  // Construction
  Ctor ctor = Ctor::kNone;
  std::uint32_t ctor_lr = 0;
  std::uint32_t ctor_thread = 0;
  std::uint32_t ctor_frame = 0;
  std::uint32_t ctor_flags_after = 0;   // +24 as the constructor left it
  // Fill attempts: `+308`'s only two writers
  std::uint32_t fill_calls = 0;
  std::uint32_t fill_8234AD38 = 0;
  std::uint32_t fill_8234ADA8 = 0;
  std::uint32_t fill_lr = 0;
  std::uint32_t fill_thread = 0;
  std::uint32_t fill_frame = 0;
  std::uint32_t fill_arg4 = 0;          // the size/selector the allocator was given
  std::uint32_t fill_arg5 = 0;
  std::uint32_t fill_arg6 = 0;
  std::uint32_t fill_caller_r3 = 0;
  std::uint32_t fill_result = 0;        // `+308` after the filler returned
  // Visits from the render path
  std::uint32_t visits = 0;
  std::uint32_t visit_lr = 0;
  std::uint32_t visit_thread = 0;
  std::uint32_t visit_flags = 0;
  std::uint32_t visit_frame = 0;
};

inline std::mutex& Mutex() {
  static std::mutex mutex;
  return mutex;
}

inline std::unordered_map<std::uint32_t, Entry>& Table() {
  static std::unordered_map<std::uint32_t, Entry> table;
  return table;
}

inline Entry& Slot(std::uint32_t address) {
  Entry& entry = Table()[address];
  entry.address = address;
  return entry;
}

inline std::uint32_t CurrentThread() {
  return static_cast<std::uint32_t>(rex::thread::current_thread_id());
}

inline const char* CtorName(Ctor ctor) {
  switch (ctor) {
    case Ctor::k8234AB70: return "sub_8234AB70";
    case Ctor::k8234ADE8: return "sub_8234ADE8";
    case Ctor::k8234AB00: return "sub_8234AB00";
    default: return "NONE";
  }
}

inline std::string Format(const Entry& e) {
  char buffer[1024];
  std::snprintf(buffer, sizeof(buffer),
                "job=%08X ctor=%s ctor_lr=%08X ctor_thread=%08X ctor_frame=%u ctor_24=%08X | "
                "fill_calls=%u AB38=%u ADA8=%u fill_lr=%08X fill_thread=%08X fill_frame=%u "
                "args=%08X,%08X,%08X caller_r3=%08X result=%08X | visits=%u visit_lr=%08X "
                "visit_thread=%08X visit_24=%08X visit_frame=%u",
                e.address, CtorName(e.ctor), e.ctor_lr, e.ctor_thread, e.ctor_frame, e.ctor_flags_after,
                e.fill_calls, e.fill_8234AD38, e.fill_8234ADA8, e.fill_lr, e.fill_thread, e.fill_frame,
                e.fill_arg4, e.fill_arg5, e.fill_arg6, e.fill_caller_r3, e.fill_result, e.visits, e.visit_lr,
                e.visit_thread, e.visit_flags, e.visit_frame);
  return std::string(buffer);
}

}  // namespace thps::job_history

#endif  // THPS_JOB_HISTORY_H_
