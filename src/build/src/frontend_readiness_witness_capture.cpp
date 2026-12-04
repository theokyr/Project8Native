#include "frontend_readiness_witness_capture.h"

#include <array>
#include <limits>

namespace thps8::frontend_readiness {
namespace {

thread_local std::size_t capture_depth = 0;

bool ReadU32(CheckedRead read, void *context, std::uint32_t address,
             std::uint32_t &value) {
  if (read == nullptr)
    return false;
  std::array<std::uint8_t, 4> bytes{};
  try {
    if (!read(context, address, bytes.data(), bytes.size()))
      return false;
  } catch (...) {
    return false;
  }
  value = (static_cast<std::uint32_t>(bytes[0]) << 24) |
          (static_cast<std::uint32_t>(bytes[1]) << 16) |
          (static_cast<std::uint32_t>(bytes[2]) << 8) |
          static_cast<std::uint32_t>(bytes[3]);
  return true;
}

class CaptureDepthGuard {
public:
  CaptureDepthGuard() noexcept { ++capture_depth; }
  ~CaptureDepthGuard() { --capture_depth; }
  CaptureDepthGuard(const CaptureDepthGuard &) = delete;
  CaptureDepthGuard &operator=(const CaptureDepthGuard &) = delete;
};

class OriginalOutcomeGuard {
public:
  OriginalOutcomeGuard(std::atomic<std::uint64_t> &calls,
                       std::atomic<std::uint64_t> &returns,
                       std::atomic<std::uint64_t> &faults,
                       std::atomic<std::uint64_t> &inflight) noexcept
      : returns_(returns), faults_(faults), inflight_(inflight) {
    ++calls;
    ++inflight_;
  }

  ~OriginalOutcomeGuard() {
    --inflight_;
    if (returned_) {
      ++returns_;
    } else {
      ++faults_;
    }
  }

  void Returned() noexcept { returned_ = true; }

  OriginalOutcomeGuard(const OriginalOutcomeGuard &) = delete;
  OriginalOutcomeGuard &operator=(const OriginalOutcomeGuard &) = delete;

private:
  std::atomic<std::uint64_t> &returns_;
  std::atomic<std::uint64_t> &faults_;
  std::atomic<std::uint64_t> &inflight_;
  bool returned_ = false;
};

} // namespace

std::uint64_t WitnessCapture::Capture(const CaptureOps &ops,
                                      void *guest_context, std::uint8_t *base,
                                      std::uint32_t link_register,
                                      std::uint32_t entry_receiver,
                                      ProducerToken producer) {
  ++calls_;
  const auto call_original = [&] {
    OriginalOutcomeGuard outcome(originals_, original_returns_,
                                 original_faults_, original_inflight_);
    const auto result = ops.original(ops.original_context, guest_context, base);
    outcome.Returned();
    return result;
  };

  if (link_register != kNaturalWitnessLinkRegister) {
    ++non_candidates_;
    return call_original();
  }

  std::unique_lock lock(capture_mutex_, std::try_to_lock);
  if (!lock.owns_lock()) {
    if (capture_depth != 0) {
      ++reentries_;
    } else {
      ++overlaps_;
    }
    return call_original();
  }

  const auto phase = phase_.load();
  if (phase != CapturePhase::Armed) {
    ++repeats_;
    if (phase == CapturePhase::Captured) {
      ++captured_terminal_passthroughs_;
    } else {
      ++failed_terminal_passthroughs_;
    }
    return call_original();
  }

  phase_.store(CapturePhase::Capturing);
  ++capture_attempts_;
  const ProducerToken captured_producer = producer;

  WitnessEvidence evidence{.exact_candidate = true};
  std::uint32_t owner_first = 0;
  std::uint32_t state_first = 0;
  std::uint32_t owner_second = 0;
  std::uint32_t state_second = 0;

  bool precondition_ok = true;
  if (!ReadU32(ops.read, ops.read_context, kFrontendOwnerGlobal, owner_first)) {
    evidence.disposition = WitnessDisposition::ReadUnavailable;
    precondition_ok = false;
  } else if (owner_first == 0) {
    evidence.disposition = WitnessDisposition::ZeroPointer;
    precondition_ok = false;
  } else if (owner_first >
             std::numeric_limits<std::uint32_t>::max() - kFrontendStateOffset) {
    evidence.disposition = WitnessDisposition::AddressOverflow;
    precondition_ok = false;
  } else if (!ReadU32(ops.read, ops.read_context,
                      owner_first + kFrontendStateOffset, state_first)) {
    evidence.disposition = WitnessDisposition::ReadUnavailable;
    precondition_ok = false;
  } else if (state_first == 0) {
    evidence.disposition = WitnessDisposition::ZeroPointer;
    precondition_ok = false;
  } else if (!ReadU32(ops.read, ops.read_context, kFrontendOwnerGlobal,
                      owner_second)) {
    evidence.disposition = WitnessDisposition::ReadUnavailable;
    precondition_ok = false;
  } else if (owner_second == 0) {
    evidence.disposition = WitnessDisposition::ZeroPointer;
    precondition_ok = false;
  } else if (owner_second >
             std::numeric_limits<std::uint32_t>::max() - kFrontendStateOffset) {
    evidence.disposition = WitnessDisposition::AddressOverflow;
    precondition_ok = false;
  } else if (!ReadU32(ops.read, ops.read_context,
                      owner_second + kFrontendStateOffset, state_second)) {
    evidence.disposition = WitnessDisposition::ReadUnavailable;
    precondition_ok = false;
  } else if (state_second == 0) {
    evidence.disposition = WitnessDisposition::ZeroPointer;
    precondition_ok = false;
  } else if (owner_first != owner_second || state_first != state_second) {
    evidence.disposition = WitnessDisposition::TornSnapshot;
    precondition_ok = false;
  } else {
    evidence.stable_owner_state = true;
    if (entry_receiver != state_first) {
      evidence.disposition = WitnessDisposition::ReceiverMismatch;
      precondition_ok = false;
    } else {
      evidence.receiver_matches_state = true;
    }
  }

  std::uint64_t original_result = 0;
  try {
    CaptureDepthGuard depth_guard;
    original_result = call_original();
  } catch (...) {
    phase_.store(CapturePhase::Failed);
    ++failed_;
    throw;
  }

  if (precondition_ok) {
    if (original_result > 1u) {
      evidence.disposition = WitnessDisposition::NonCanonicalResult;
    } else {
      evidence.canonical_result = true;
      evidence.value = original_result != 0;
      evidence.disposition = evidence.value ? WitnessDisposition::CapturedTrue
                                            : WitnessDisposition::CapturedFalse;
    }
  }

  const bool success =
      evidence.disposition == WitnessDisposition::CapturedTrue ||
      evidence.disposition == WitnessDisposition::CapturedFalse;
  phase_.store(success ? CapturePhase::Captured : CapturePhase::Failed);
  if (success) {
    ++captured_;
  } else {
    ++failed_;
  }
  if (ops.observe != nullptr) {
    try {
      ops.observe(ops.observation_context, evidence, captured_producer);
      ++observations_;
    } catch (...) {
      ++observation_delivery_failures_;
    }
  }
  return original_result;
}

CaptureSnapshot WitnessCapture::Snapshot() const noexcept {
  return {
      .phase = phase_.load(),
      .counters =
          {
              .calls = calls_.load(),
              .non_candidates = non_candidates_.load(),
              .capture_attempts = capture_attempts_.load(),
              .captured = captured_.load(),
              .failed = failed_.load(),
              .reentries = reentries_.load(),
              .overlaps = overlaps_.load(),
              .repeats = repeats_.load(),
              .captured_terminal_passthroughs =
                  captured_terminal_passthroughs_.load(),
              .failed_terminal_passthroughs =
                  failed_terminal_passthroughs_.load(),
              .originals = originals_.load(),
              .original_returns = original_returns_.load(),
              .original_faults = original_faults_.load(),
              .original_inflight = original_inflight_.load(),
              .observations = observations_.load(),
              .observation_delivery_failures =
                  observation_delivery_failures_.load(),
          },
  };
}

} // namespace thps8::frontend_readiness
