#include "input_surface_ledger.h"

#include <array>

namespace thps8::input {
namespace {

inline constexpr std::uint32_t kTogglePerformanceScript = 0x1C471FEC;
inline constexpr std::uint32_t kCycleWindowSizeScript = 0x6008670E;
inline constexpr std::uint32_t kCycleMonitorScript = 0x75687C48;
inline constexpr std::uint32_t kCycleFullscreenScript = 0x512BDB2A;
inline constexpr std::uint32_t kCycleOutputFitScript = 0xA036290C;
inline constexpr std::uint32_t kToggleRumbleScript = 0x3793C1FC;
inline constexpr std::uint32_t kDecrementOutputVolumeScript = 0x294B5512;
inline constexpr std::uint32_t kIncrementOutputVolumeScript = 0x32E6D633;
inline constexpr std::uint32_t kOpenProfilesScript = 0xD68DB9FE;
inline constexpr std::uint32_t kToggleTrickStringScript = 0x58606F2F;
inline constexpr std::uint32_t kToggleSubtitlesScript = 0xBC652449;
inline constexpr std::uint32_t kDecrementBrightnessScript = 0xDF1E2CF0;
inline constexpr std::uint32_t kIncrementBrightnessScript = 0x733BD7F1;
inline constexpr std::uint32_t kSettingsBackScript = 0x70492CA4;
inline constexpr std::uint32_t kContinueScript = 0x99621A2F;
inline constexpr std::uint32_t kApplyScript = 0x20095D99;
inline constexpr std::uint32_t kDiscardScript = 0xD6958A37;
inline constexpr std::uint32_t kRestartNowScript = 0x4A2F5675;
inline constexpr std::uint32_t kRestartLaterScript = 0xEE9826A5;
inline constexpr std::uint32_t kRestartReviewScript = 0x02FF5B8C;
inline constexpr std::uint32_t kRestartReviewBackScript = 0x127DC56E;
inline constexpr std::uint32_t kApplyRecoveryContinueScript = 0x71E4185D;

constexpr InputRecord Record(std::uint32_t event, std::uint32_t target,
                             ActionId action, SurfaceContext context,
                             SurfacePhase phase, Widget widget,
                             Command command, std::uint32_t script) noexcept {
  return {event, target, action, context, phase, widget, command, script};
}

// One row per executable semantic. Targets reused by authored dialogs remain
// distinct because phase, context, widget and command are carried together.
constexpr std::array kRecords{
    Record(kPadLeftEvent, kPerformanceRow, kMenuDecrementAction,
           SurfaceContext::Graphics, SurfacePhase::Editing, Widget::Performance,
           Command::TogglePerformance, kTogglePerformanceScript),
    Record(kPadRightEvent, kPerformanceRow, kMenuIncrementAction,
           SurfaceContext::Graphics, SurfacePhase::Editing, Widget::Performance,
           Command::TogglePerformance, kTogglePerformanceScript),
    Record(kPadLeftEvent, kWindowSizeRow, kMenuDecrementAction,
           SurfaceContext::Display, SurfacePhase::Editing, Widget::WindowSize,
           Command::CycleWindowSize, kCycleWindowSizeScript),
    Record(kPadRightEvent, kWindowSizeRow, kMenuIncrementAction,
           SurfaceContext::Display, SurfacePhase::Editing, Widget::WindowSize,
           Command::CycleWindowSize, kCycleWindowSizeScript),
    Record(kPadLeftEvent, kMonitorRow, kMenuDecrementAction,
           SurfaceContext::Display, SurfacePhase::Editing, Widget::Monitor,
           Command::CycleMonitor, kCycleMonitorScript),
    Record(kPadRightEvent, kMonitorRow, kMenuIncrementAction,
           SurfaceContext::Display, SurfacePhase::Editing, Widget::Monitor,
           Command::CycleMonitor, kCycleMonitorScript),
    Record(kPadLeftEvent, kModeRow, kMenuDecrementAction,
           SurfaceContext::Display, SurfacePhase::Editing, Widget::DisplayMode,
           Command::CycleFullscreen, kCycleFullscreenScript),
    Record(kPadRightEvent, kModeRow, kMenuIncrementAction,
           SurfaceContext::Display, SurfacePhase::Editing, Widget::DisplayMode,
           Command::CycleFullscreen, kCycleFullscreenScript),
    Record(kPadLeftEvent, kOutputFitRow, kMenuDecrementAction,
           SurfaceContext::Display, SurfacePhase::Editing, Widget::OutputFit,
           Command::CycleOutputFit, kCycleOutputFitScript),
    Record(kPadRightEvent, kOutputFitRow, kMenuIncrementAction,
           SurfaceContext::Display, SurfacePhase::Editing, Widget::OutputFit,
           Command::CycleOutputFit, kCycleOutputFitScript),
    Record(kPadLeftEvent, kBrightnessRow, kMenuDecrementAction,
           SurfaceContext::Display, SurfacePhase::Editing, Widget::Brightness,
           Command::DecrementBrightness, kDecrementBrightnessScript),
    Record(kPadRightEvent, kBrightnessRow, kMenuIncrementAction,
           SurfaceContext::Display, SurfacePhase::Editing, Widget::Brightness,
           Command::IncrementBrightness, kIncrementBrightnessScript),
    Record(kPadLeftEvent, kTrickStringRow, kMenuDecrementAction,
           SurfaceContext::Display, SurfacePhase::Editing, Widget::TrickString,
           Command::ToggleTrickString, kToggleTrickStringScript),
    Record(kPadRightEvent, kTrickStringRow, kMenuIncrementAction,
           SurfaceContext::Display, SurfacePhase::Editing, Widget::TrickString,
           Command::ToggleTrickString, kToggleTrickStringScript),
    Record(kPadLeftEvent, kSubtitlesRow, kMenuDecrementAction,
           SurfaceContext::Display, SurfacePhase::Editing, Widget::Subtitles,
           Command::ToggleSubtitles, kToggleSubtitlesScript),
    Record(kPadRightEvent, kSubtitlesRow, kMenuIncrementAction,
           SurfaceContext::Display, SurfacePhase::Editing, Widget::Subtitles,
           Command::ToggleSubtitles, kToggleSubtitlesScript),
    Record(kPadLeftEvent, kRumbleRow, kMenuDecrementAction,
           SurfaceContext::Controls, SurfacePhase::Editing, Widget::Rumble,
           Command::ToggleRumble, kToggleRumbleScript),
    Record(kPadRightEvent, kRumbleRow, kMenuIncrementAction,
           SurfaceContext::Controls, SurfacePhase::Editing, Widget::Rumble,
           Command::ToggleRumble, kToggleRumbleScript),
    Record(kPadLeftEvent, kOutputVolumeRow, kMenuDecrementAction,
           SurfaceContext::Audio, SurfacePhase::Editing, Widget::OutputVolume,
           Command::DecrementOutputVolume, kDecrementOutputVolumeScript),
    Record(kPadRightEvent, kOutputVolumeRow, kMenuIncrementAction,
           SurfaceContext::Audio, SurfacePhase::Editing, Widget::OutputVolume,
           Command::IncrementOutputVolume, kIncrementOutputVolumeScript),
    Record(kPadChooseEvent, kSystemTarget, kMenuConfirmAction,
           SurfaceContext::Profiles, SurfacePhase::Editing,
           Widget::OpenProfiles, Command::OpenProfiles, kOpenProfilesScript),
    Record(kPadBackEvent, kSettingsAnchor, kMenuCancelAction,
           SurfaceContext::SettingsRoot, SurfacePhase::Editing,
           Widget::SettingsBack, Command::RequestBack, kSettingsBackScript),
    Record(kPadBackEvent, kSettingsVerticalMenu, kMenuCancelAction,
           SurfaceContext::SettingsRoot, SurfacePhase::Editing,
           Widget::SettingsBack, Command::RequestBack, kSettingsBackScript),
    Record(kPadBackEvent, kDialogVerticalMenu, kMenuCancelAction,
           SurfaceContext::BackChoice, SurfacePhase::AwaitingBackChoice,
           Widget::DialogBack, Command::Continue, kContinueScript),
    Record(kPadChooseEvent, kApplyButton, kMenuConfirmAction,
           SurfaceContext::BackChoice, SurfacePhase::AwaitingBackChoice,
           Widget::Apply, Command::Apply, kApplyScript),
    Record(kPadChooseEvent, kDiscardButton, kMenuConfirmAction,
           SurfaceContext::BackChoice, SurfacePhase::AwaitingBackChoice,
           Widget::Discard, Command::Discard, kDiscardScript),
    Record(kPadChooseEvent, kRestartNowButton, kMenuConfirmAction,
           SurfaceContext::RestartChoice, SurfacePhase::AwaitingRestartChoice,
           Widget::RestartNow, Command::RestartNow, kRestartNowScript),
    Record(kPadChooseEvent, kDiscardButton, kMenuConfirmAction,
           SurfaceContext::RestartChoice, SurfacePhase::AwaitingRestartChoice,
           Widget::RestartLater, Command::RestartLater, kRestartLaterScript),
    Record(kPadChooseEvent, kRestartReviewButton, kMenuConfirmAction,
           SurfaceContext::RestartChoice, SurfacePhase::AwaitingRestartChoice,
           Widget::RestartReview, Command::RestartReview, kRestartReviewScript),
    Record(kPadBackEvent, kDialogVerticalMenu, kMenuCancelAction,
           SurfaceContext::RestartReview, SurfacePhase::ReviewingRestart,
           Widget::RestartReviewBack, Command::RestartReviewBack,
           kRestartReviewBackScript),
    Record(kPadChooseEvent, kRestartReviewBackButton, kMenuConfirmAction,
           SurfaceContext::RestartReview, SurfacePhase::ReviewingRestart,
           Widget::RestartReviewBack, Command::RestartReviewBack,
           kRestartReviewBackScript),
    Record(kPadBackEvent, kDialogVerticalMenu, kMenuCancelAction,
           SurfaceContext::ApplyRecovery, SurfacePhase::AwaitingApplyRecovery,
           Widget::RecoveryContinue, Command::ApplyRecoveryContinue,
           kApplyRecoveryContinueScript),
    Record(kPadChooseEvent, kRevisionConflictContinueButton,
           kMenuConfirmAction, SurfaceContext::ApplyRecovery,
           SurfacePhase::AwaitingApplyRecovery, Widget::RecoveryContinue,
           Command::ApplyRecoveryContinue, kApplyRecoveryContinueScript),
    Record(kPadChooseEvent, kSaveFailedContinueButton, kMenuConfirmAction,
           SurfaceContext::ApplyRecovery, SurfacePhase::AwaitingApplyRecovery,
           Widget::RecoveryContinue, Command::ApplyRecoveryContinue,
           kApplyRecoveryContinueScript),
    Record(kPadChooseEvent, kDurabilityUncertainContinueButton,
           kMenuConfirmAction, SurfaceContext::ApplyRecovery,
           SurfacePhase::AwaitingApplyRecovery, Widget::RecoveryContinue,
           Command::ApplyRecoveryContinue, kApplyRecoveryContinueScript),
};

bool RecoveryMatches(const InputRecord& record, RecoveryKind recovery) noexcept {
  if (record.phase != SurfacePhase::AwaitingApplyRecovery ||
      record.event_qbkey == kPadBackEvent)
    return true;
  if (record.target_qbkey == kRevisionConflictContinueButton)
    return recovery == RecoveryKind::RevisionConflict;
  if (record.target_qbkey == kSaveFailedContinueButton)
    return recovery == RecoveryKind::SaveFailed;
  if (record.target_qbkey == kDurabilityUncertainContinueButton)
    return recovery == RecoveryKind::DurabilityUncertain;
  return false;
}

std::optional<SurfaceContext> ActiveContext(SurfaceState state) noexcept {
  if (!state.ui_tree_identity)
    return std::nullopt;
  if (state.phase == SurfacePhase::Editing)
    return ResolveSettingsInputContext(*state.ui_tree_identity);
  if (*state.ui_tree_identity != kSettingsMenuState)
    return std::nullopt;
  switch (state.phase) {
  case SurfacePhase::Editing:
    return SurfaceContext::SettingsRoot;
  case SurfacePhase::AwaitingBackChoice:
    return SurfaceContext::BackChoice;
  case SurfacePhase::AwaitingApplyRecovery:
    return SurfaceContext::ApplyRecovery;
  case SurfacePhase::AwaitingRestartChoice:
    return SurfaceContext::RestartChoice;
  case SurfacePhase::ReviewingRestart:
    return SurfaceContext::RestartReview;
  }
  return std::nullopt;
}

}  // namespace

std::span<const InputRecord> SettingsInputRecords() noexcept {
  return kRecords;
}

bool IsProvenSettingsInputCandidate(std::uint32_t event_qbkey,
                                    std::uint32_t target_qbkey) noexcept {
  for (const auto& record : kRecords) {
    if (record.event_qbkey == event_qbkey &&
        record.target_qbkey == target_qbkey)
      return true;
  }
  return false;
}

std::optional<InputRecord> ResolveSettingsInput(
    std::uint32_t event_qbkey, std::uint32_t target_qbkey,
    SurfaceState state) noexcept {
  const auto active_context = ActiveContext(state);
  if (!active_context)
    return std::nullopt;
  for (const auto& record : kRecords) {
    if (record.event_qbkey == event_qbkey &&
        record.target_qbkey == target_qbkey && record.phase == state.phase &&
        record.context == *active_context &&
        (record.context != SurfaceContext::Profiles || state.profiles_active) &&
        RecoveryMatches(record, state.recovery))
      return record;
  }
  return std::nullopt;
}

}  // namespace thps8::input
