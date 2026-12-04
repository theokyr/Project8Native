// The first-run setup flow as data (plan §2.5 "Setup", milestone M5).
//
// Pure: no RmlUi, no SDL, no clock of its own, no filesystem. It owns *where the
// player is* in "choose disc -> check -> copy -> prepare graphics -> ready", what
// each failure means and what the player may do about it, the copy's smoothed
// rate and time estimate, and the words for all of it. LauncherApp feeds it
// events (a pick, a verdict, a copy result) and renders the SetupView it hands
// back; tests drive the same events and read the same view without a window.
//
// Failures are classified here once, so every screen
// cannot disagree about which cause deserves "Check again" and which deserves
// "Try again":
//
//   different release / different game / not a disc   Choose another file | Back
//   not enough room                                   Check again | Choose another file | Back
//   could not read / copy                             Try again | Choose another file
//   stopped by you                                    Start over | Not now

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "localization_catalog.h"

namespace thps {

// What `thps_p8_identify --identify_disc` said about a file.
enum class DiscVerdict : std::uint8_t {
  Exact = 0,    // the supported 2006 retail disc
  WrongBuild,   // this game, a different release
  NotThisGame,  // a disc, not this game
  NotADisc,     // not a disc image at all
  Unreadable,   // missing, I/O error, tool absent or unanswered
};

enum class SetupPhase : std::uint8_t {
  Welcome = 0,
  Browse,     // choosing a disc image
  Verifying,  // identity check in flight
  Copying,
  Graphics,   // native stages: building the translated set (consent first)
  Ready,
  Failed,
};

enum class SetupCause : std::uint8_t {
  NotADisc = 0,
  WrongBuild,
  NotThisGame,
  NoSpace,
  Io,       // could not read the file, or the copy failed
  Stopped,  // the player stopped the copy
};

enum class FailureAction : std::uint8_t {
  ChooseAnother = 0,
  Back,
  CheckAgain,
  TryAgain,
  StartOver,
  NotNow,
};

struct FailurePlan {
  FailureAction primary = FailureAction::ChooseAnother;
  std::vector<FailureAction> secondary;
};

[[nodiscard]] SetupCause CauseForVerdict(DiscVerdict verdict) noexcept;  // not Exact
[[nodiscard]] FailurePlan PlanForCause(SetupCause cause);
[[nodiscard]] const char* SetupCauseName(SetupCause cause) noexcept;
[[nodiscard]] const char* FailureActionName(FailureAction action) noexcept;
[[nodiscard]] const char* SetupPhaseName(SetupPhase phase) noexcept;

// What the adapter has to do next. The flow never performs anything itself.
enum class SetupCommand : std::uint8_t {
  None = 0,
  ShowBrowser,   // list a folder
  ShowWelcome,
  Verify,        // run the identity check on disc_path() again
  CheckSpace,    // ask the volume again (Check again)
  Quit,
};

enum class CopyOutcome : std::uint8_t { Succeeded = 0, Failed, Stopped };

// Free space as the player is told it. `available == 0` means "unknown" and
// never refuses (platform.h: a failed query must not turn into "no room").
struct SpaceVerdict {
  bool ok = true;
  std::uint64_t needed = 0;  // disc bytes plus headroom
  std::uint64_t available = 0;
};
[[nodiscard]] SpaceVerdict JudgeSpace(std::uint64_t disc_bytes,
                                      std::uint64_t available,
                                      std::uint64_t headroom) noexcept;

class SetupFlow final {
 public:
  // `graphics_step`: this install needs the first-launch graphics preparation, so
  // setup has a fourth step after the copy and Ready comes after it.
  explicit SetupFlow(bool graphics_step = false) : graphics_step_(graphics_step) {}

  void SetGraphicsStep(bool on) { graphics_step_ = on; }

  [[nodiscard]] SetupPhase phase() const { return phase_; }
  [[nodiscard]] SetupCause cause() const { return cause_; }
  [[nodiscard]] const std::string& disc_path() const { return disc_path_; }
  [[nodiscard]] std::uint64_t disc_bytes() const { return disc_bytes_; }
  [[nodiscard]] const SpaceVerdict& space() const { return space_; }
  [[nodiscard]] bool graphics_step() const { return graphics_step_; }

  // Events. Each returns false and changes nothing when it does not apply in
  // the current phase (a late result after the player went back, say).
  void Restart();                         // -> Welcome
  bool OpenBrowser();                     // Welcome|Failed -> Browse
  bool CloseBrowser();                    // Browse -> Welcome
  bool BeginVerify(const std::string& path);  // Welcome|Browse|Failed -> Verifying
  // Verifying only. Exact leaves the phase at Verifying (the space question is
  // next) and returns CheckSpace; everything else is a failure.
  SetupCommand OnVerified(DiscVerdict verdict, std::uint64_t disc_bytes);
  // Verifying (after Exact) or Failed(NoSpace) after Check again.
  bool OnSpace(const SpaceVerdict& space);  // true: Copying; false: Failed(NoSpace)
  // Copying only.
  bool OnCopyResult(CopyOutcome outcome);
  // Graphics only (or Copying when there is no graphics step).
  bool OnGraphicsDone();
  // Failed only: the player chose one of the plan's actions.
  SetupCommand Apply(FailureAction action);

  // Steps shown in the stepper, in order, and their state in this phase.
  enum class StepState : std::uint8_t { Pending = 0, Active, Done, Failed };
  struct Step {
    const char* key;  // "disc" | "check" | "copy" | "graphics"
    StepState state;
  };
  [[nodiscard]] std::vector<Step> Steps() const;
  [[nodiscard]] int StepNumber() const;  // 1-based, the active one
  [[nodiscard]] int StepCount() const { return graphics_step_ ? 4 : 3; }

 private:
  void Fail(SetupCause cause);

  bool graphics_step_ = false;
  SetupPhase phase_ = SetupPhase::Welcome;
  SetupCause cause_ = SetupCause::Io;
  SetupPhase failed_in_ = SetupPhase::Verifying;  // for the stepper
  std::string disc_path_;
  std::uint64_t disc_bytes_ = 0;
  SpaceVerdict space_;
};

// Smoothed copy rate and time-left (plan §2.5: 10-second exponential average
// of the bytes-done samples, UI-side). The clock is an argument.
class EtaEstimator final {
 public:
  static constexpr double kTauSeconds = 10.0;
  // Samples closer together than this are folded into the next one, so a burst of
  // progress lines in one frame cannot spike the rate.
  static constexpr std::int64_t kMinSampleMs = 250;
  // No estimate is offered before this much copying has been observed.
  static constexpr std::int64_t kMinObservedMs = 3000;

  void Reset();
  void AddSample(std::int64_t now_ms, std::uint64_t done_bytes);

  [[nodiscard]] double BytesPerSecond() const { return rate_; }
  // Seconds left for `total` bytes, rounded up; -1 while unknown.
  [[nodiscard]] std::int64_t EtaSeconds(std::uint64_t total) const;

 private:
  bool have_anchor_ = false;
  std::int64_t first_ms_ = 0;
  std::int64_t last_ms_ = 0;
  std::uint64_t last_done_ = 0;
  std::uint64_t latest_done_ = 0;
  double rate_ = 0.0;
  bool have_rate_ = false;
};

// ---------------------------------------------------------------- the words ---

enum class SetupPanel : std::uint8_t { Welcome = 0, Browser, Checking, Copy, Failed };
[[nodiscard]] SetupPanel PanelFor(SetupPhase phase) noexcept;

struct CopyProgress {
  std::uint64_t done = 0;
  std::uint64_t total = 0;
  double fraction = 0.0;
  double bytes_per_second = 0.0;
  std::int64_t eta_seconds = -1;
};

struct SetupStepView {
  std::string label;
  SetupFlow::StepState state = SetupFlow::StepState::Pending;
};

struct SetupActionView {
  FailureAction action = FailureAction::ChooseAnother;
  std::string label;
};

struct SetupView {
  SetupPanel panel = SetupPanel::Welcome;
  std::string title;
  std::string caption;  // "Step 2 of 4"
  std::vector<SetupStepView> steps;
  // Welcome
  std::string need_heading, need_disc, need_space, privacy;
  // Checking
  std::string checking_body, checking_note;
  // Copy
  std::string copy_status, copy_percent, copy_detail, copy_note, copy_stop;
  double copy_fraction = 0.0;
  // Failed
  std::string fail_label, fail_title, fail_body;
  SetupActionView primary;
  std::vector<SetupActionView> secondary;
};

// `free_bytes` is the install volume's free space (0 = unknown). `file_name`
// is the disc image's file name for the checking line.
[[nodiscard]] SetupView BuildSetupView(const SetupFlow& flow, const CopyProgress& copy,
                                       std::uint64_t free_bytes,
                                       const std::string& file_name,
                                       const LocalizationCatalog& catalog);

[[nodiscard]] std::string SetupBytesText(std::uint64_t bytes);
[[nodiscard]] std::string SetupEtaText(std::int64_t seconds,
                                       const LocalizationCatalog& catalog);
[[nodiscard]] const char* FailureActionCatalogKey(FailureAction action) noexcept;
// The measured size of the install: what the supported disc image weighs, used
// before any disc is picked ("About 5 GB").
inline constexpr std::uint64_t kNominalInstallBytes = 4'700'000'000ull;

}  // namespace thps
