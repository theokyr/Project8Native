#pragma once

#include <array>
#include <cstdint>
#include <limits>

namespace thps8::native_render {

struct RetailClearObservation {
  bool state_available = false;
  bool payload_available = false;
  bool full_target = false;
  bool recognized = false;
  bool attempted = false;
  bool issued = false;
  uint32_t payload_reason = 0;
  uint32_t backend_reason = 0;
  // 0=legacy fresh, 1=new proven fresh, 2=retained staging.
  uint32_t payload_origin = 0;
  bool retained_query_attempted = false;
  uint32_t retained_reason = 0;
  bool retained_proof_rejected = false;
};

// Owned by the single command-processor callback, not atomic or frame-delayed.
// Denominator is ONLY observed known-shader, nonindexed three-vertex rectangle
// draws. This is neither all GPU draws nor complete shutdown accounting.
struct RetailClearCounters {
  uint64_t observed_rectangles = 0, state_available = 0, payload_available = 0;
  uint64_t full_target = 0, fresh_full_target = 0;
  uint64_t recognized = 0, attempted = 0, issued = 0, full_target_issued = 0;
  uint64_t fresh_payload_available = 0, retained_payload_available = 0;
  uint64_t retained_full_target = 0, retained_issued = 0, retained_query_attempts = 0;
  uint64_t retained_proof_rejected = 0;
  std::array<uint64_t, 10> retained_reasons{};
  // Payload enum0..6, unknown7; clear enum0..9, unknown10. Backend reasons
  // count ATTEMPTS only; payload reasons count every observed rectangle.
  std::array<uint64_t, 8> payload_reasons{};
  std::array<uint64_t, 11> backend_reasons{};
  bool saturated = false;

  void Increment(uint64_t& value) noexcept {
    if (value == std::numeric_limits<uint64_t>::max()) saturated = true;
    else ++value;
  }
  void Observe(const RetailClearObservation& observation) noexcept {
    Increment(observed_rectangles);
    if (observation.state_available) Increment(state_available);
    if (observation.payload_available) Increment(payload_available);
    if (observation.full_target) Increment(full_target);
    if (observation.payload_available) {
      if (observation.payload_origin == 2) {
        Increment(retained_payload_available);
        if (observation.full_target) Increment(retained_full_target);
        if (observation.issued) Increment(retained_issued);
      } else {
        Increment(fresh_payload_available);
        if (observation.full_target) Increment(fresh_full_target);
      }
    }
    if (observation.recognized) Increment(recognized);
    if (observation.attempted) Increment(attempted);
    if (observation.issued) Increment(issued);
    if (observation.full_target && observation.issued) Increment(full_target_issued);
    Increment(payload_reasons[observation.payload_reason < 7 ? observation.payload_reason : 7]);
    if (observation.attempted)
      Increment(backend_reasons[observation.backend_reason < 10 ? observation.backend_reason : 10]);
    if (observation.retained_query_attempted) {
      Increment(retained_query_attempts);
      Increment(retained_reasons[observation.retained_reason < 9 ? observation.retained_reason : 9]);
      if (observation.retained_proof_rejected) Increment(retained_proof_rejected);
    }
  }
};

}  // namespace thps8::native_render
