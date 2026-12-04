#pragma once

namespace thps {

// State for one visit to the Support Report page. A previously saved report
// never authorizes opening the folder during a later visit, and any failed
// operation removes the affordance until this visit saves successfully again.
class SupportReportVisit final {
 public:
  void Enter() noexcept {
    active_ = true;
    can_open_folder_ = false;
  }
  void Exit() noexcept {
    active_ = false;
    can_open_folder_ = false;
  }

  void CompleteSave(bool succeeded) noexcept {
    can_open_folder_ = active_ && succeeded;
  }

  void CompleteOpen(bool succeeded) noexcept {
    if (!active_ || !succeeded) can_open_folder_ = false;
  }

  [[nodiscard]] bool can_open_folder() const noexcept {
    return active_ && can_open_folder_;
  }

 private:
  bool active_ = false;
  bool can_open_folder_ = false;
};

}  // namespace thps
