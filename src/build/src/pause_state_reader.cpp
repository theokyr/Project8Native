#include "pause_state_reader.h"

namespace thps8::state {
namespace {

class Reader {
 public:
  Reader(PauseGuestReadCallback read, void* context, PauseReaderLimits limits)
      : read_(read), context_(context), limits_(limits) {}

  PauseReadResult Run() {
    if (read_ == nullptr) {
      return Unavailable(PauseUnavailableReason::ReadFailure);
    }

    std::uint8_t first = 0;
    if (!Observe(first)) return Failure();

    std::uint8_t second = 0;
    if (!Observe(second)) return Failure();

    if (first != second) {
      return Unavailable(PauseUnavailableReason::TornSnapshot);
    }

    result_.state = first == 0u ? PauseReadState::Running
                                : PauseReadState::Paused;
    result_.reason = PauseUnavailableReason::None;
    return result_;
  }

 private:
  bool Observe(std::uint8_t& value) {
    std::uint8_t first = 0;
    std::uint8_t second = 0;
    if (!Read(first) || !Read(second)) return false;
    if (first != second) {
      failure_ = PauseUnavailableReason::TornSnapshot;
      return false;
    }
    value = first;
    return true;
  }

  bool Read(std::uint8_t& value) {
    if (result_.reads_attempted == limits_.max_reads) {
      failure_ = PauseUnavailableReason::ReadBudgetExhausted;
      return false;
    }
    ++result_.reads_attempted;
    if (!read_(context_, kPauseStateByte, &value, sizeof(value))) {
      failure_ = PauseUnavailableReason::ReadFailure;
      return false;
    }
    return true;
  }

  PauseReadResult Failure() { return Unavailable(failure_); }

  PauseReadResult Unavailable(PauseUnavailableReason reason) {
    result_.state = PauseReadState::Unavailable;
    result_.reason = reason;
    return result_;
  }

  PauseGuestReadCallback read_ = nullptr;
  void* context_ = nullptr;
  PauseReaderLimits limits_{};
  PauseReadResult result_{};
  PauseUnavailableReason failure_ = PauseUnavailableReason::ReadFailure;
};

}  // namespace

PauseReadResult ReadPauseState(PauseGuestReadCallback read, void* context,
                               PauseReaderLimits limits) {
  return Reader(read, context, limits).Run();
}

}  // namespace thps8::state
