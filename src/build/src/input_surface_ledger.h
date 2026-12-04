#pragma once

#include "input_epoch.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace thps8::input {

// Evidence-bound QBKeys observed on the native Settings input seam. This is
// intentionally not a general THP8 pad map: unknown events and targets remain
// outside the ledger and fail closed.
inline constexpr std::uint32_t kPadLeftEvent = 0x6949DB75;
inline constexpr std::uint32_t kPadRightEvent = 0x05DDD87C;
inline constexpr std::uint32_t kPadBackEvent = 0x7EE0FD2A;
inline constexpr std::uint32_t kPadChooseEvent = 0x1E3E253B;

inline constexpr std::uint32_t kPerformanceRow = 0xB132CEBA;
inline constexpr std::uint32_t kWindowSizeRow = 0xF8CC1BF6;
inline constexpr std::uint32_t kMonitorRow = 0x7B0659BD;
inline constexpr std::uint32_t kModeRow = 0x386C9AD9;
inline constexpr std::uint32_t kOutputFitRow = 0x647EE530;
inline constexpr std::uint32_t kRumbleRow = 0x7DE3A797;
inline constexpr std::uint32_t kOutputVolumeRow = 0x863F0ABF;
inline constexpr std::uint32_t kTrickStringRow = 0x281B542B;
inline constexpr std::uint32_t kSubtitlesRow = 0x845900F9;
inline constexpr std::uint32_t kBrightnessRow = 0x9928B9E6;
inline constexpr std::uint32_t kProfilesRow = 0xCCDBD29F;
inline constexpr std::uint32_t kSystemTarget = 0x36B2EE74;
inline constexpr std::uint32_t kSettingsAnchor = 0xA25F5919;
inline constexpr std::uint32_t kSettingsVerticalMenu = 0x57E8AD63;
inline constexpr std::uint32_t kApplyButton = 0x20212D87;
inline constexpr std::uint32_t kDiscardButton = 0xDAC597B0;
inline constexpr std::uint32_t kRestartNowButton = 0x8DE6802A;
inline constexpr std::uint32_t kRestartReviewButton = 0x17CBE375;
inline constexpr std::uint32_t kRestartReviewBackButton = 0x3FA79715;
inline constexpr std::uint32_t kDialogVerticalMenu = 0x57074860;
inline constexpr std::uint32_t kRevisionConflictContinueButton = 0x8AC164C6;
inline constexpr std::uint32_t kSaveFailedContinueButton = 0xF4B94FE5;
inline constexpr std::uint32_t kDurabilityUncertainContinueButton = 0x900E2C74;

// Stable semantic action catalog v1. These nonzero IDs use the canonical
// input_epoch ActionId and must not be renumbered when the catalog grows.
inline constexpr std::uint32_t kInputSurfaceActionCatalogVersion = 1;
inline constexpr ActionId kMenuDecrementAction{0x00010001};
inline constexpr ActionId kMenuIncrementAction{0x00010002};
inline constexpr ActionId kMenuCancelAction{0x00010003};
inline constexpr ActionId kMenuConfirmAction{0x00010004};

// The remaining enums describe this process-local ledger schema. Their
// explicit values stabilize tests and diagnostics, but are not persisted IDs.
enum class SurfaceContext : std::uint8_t {
  SettingsRoot = 0,
  Graphics = 1,
  Display = 2,
  Controls = 3,
  BackChoice = 4,
  RestartChoice = 5,
  RestartReview = 6,
  ApplyRecovery = 7,
  Audio = 8,
  Profiles = 9,
};
enum class SurfacePhase : std::uint8_t {
  Editing = 0,
  AwaitingBackChoice = 1,
  AwaitingApplyRecovery = 2,
  AwaitingRestartChoice = 3,
  ReviewingRestart = 4,
};
enum class RecoveryKind : std::uint8_t {
  None = 0,
  RevisionConflict = 1,
  SaveFailed = 2,
  DurabilityUncertain = 3,
};

// Pointer-free identities for the bounded authored options UI trees. The
// create/destroy scripts are the recovered lifecycle observations; state_qbkey
// is the stable identity published to StateDomain::UiTree. About and
// PauseOptions are tracked lifecycle states but deliberately own no Settings
// input.
struct UiTreeStateRecord {
  std::uint32_t create_script_qbkey = 0;
  std::uint32_t destroy_script_qbkey = 0;
  std::uint32_t state_qbkey = 0;
  std::optional<SurfaceContext> input_context;

  friend bool operator==(const UiTreeStateRecord&,
                         const UiTreeStateRecord&) = default;
};

inline constexpr std::uint32_t kPauseOptionsCreateScript = 0x8075D1AA;
inline constexpr std::uint32_t kSettingsMenuCreateScript = 0x2CCA664C;
inline constexpr std::uint32_t kAboutMenuCreateScript = 0x07530CFB;
inline constexpr std::uint32_t kDisplayMenuCreateScript = 0xF560B7DD;
inline constexpr std::uint32_t kGraphicsMenuCreateScript = 0xB12B94DA;
inline constexpr std::uint32_t kAudioMenuCreateScript = 0x0EB9E4E7;
inline constexpr std::uint32_t kControlsMenuCreateScript = 0x03574B91;
inline constexpr std::uint32_t kProfilesMenuCreateScript = 0x7E1CF816;

inline constexpr std::uint32_t kPauseOptionsDestroyScript = 0x9285C018;
inline constexpr std::uint32_t kSettingsMenuDestroyScript = 0x390A22A8;
inline constexpr std::uint32_t kAboutMenuDestroyScript = 0x18093603;
inline constexpr std::uint32_t kDisplayMenuDestroyScript = 0xEF091A80;
inline constexpr std::uint32_t kGraphicsMenuDestroyScript = 0xA4EBD03E;
inline constexpr std::uint32_t kAudioMenuDestroyScript = 0x11E3DE1F;
inline constexpr std::uint32_t kControlsMenuDestroyScript = 0x16970F75;
inline constexpr std::uint32_t kProfilesMenuDestroyScript = 0x6BDCBCF2;

inline constexpr std::uint32_t kPauseOptionsState = 0x117E1A1D;
inline constexpr std::uint32_t kSettingsMenuState = 0x188A7865;
inline constexpr std::uint32_t kAboutMenuState = 0x03ADF27C;
inline constexpr std::uint32_t kDisplayMenuState = 0xDBA762B4;
inline constexpr std::uint32_t kGraphicsMenuState = 0x856B8AF3;
inline constexpr std::uint32_t kAudioMenuState = 0x0A471A60;
inline constexpr std::uint32_t kControlsMenuState = 0x371755B8;
inline constexpr std::uint32_t kProfilesMenuState = 0x4A5CE63F;

inline constexpr std::array kTrackedUiTreeStates{
    UiTreeStateRecord{kPauseOptionsCreateScript, kPauseOptionsDestroyScript,
                      kPauseOptionsState, std::nullopt},
    UiTreeStateRecord{kSettingsMenuCreateScript, kSettingsMenuDestroyScript,
                      kSettingsMenuState, SurfaceContext::SettingsRoot},
    UiTreeStateRecord{kAboutMenuCreateScript, kAboutMenuDestroyScript,
                      kAboutMenuState, std::nullopt},
    UiTreeStateRecord{kDisplayMenuCreateScript, kDisplayMenuDestroyScript,
                      kDisplayMenuState,
                      SurfaceContext::Display},
    UiTreeStateRecord{kGraphicsMenuCreateScript, kGraphicsMenuDestroyScript,
                      kGraphicsMenuState,
                      SurfaceContext::Graphics},
    UiTreeStateRecord{kAudioMenuCreateScript, kAudioMenuDestroyScript,
                      kAudioMenuState,
                      SurfaceContext::Audio},
    UiTreeStateRecord{kControlsMenuCreateScript, kControlsMenuDestroyScript,
                      kControlsMenuState,
                      SurfaceContext::Controls},
    UiTreeStateRecord{kProfilesMenuCreateScript, kProfilesMenuDestroyScript,
                      kProfilesMenuState,
                      SurfaceContext::Profiles},
};

[[nodiscard]] constexpr std::optional<UiTreeStateRecord>
ResolveTrackedUiTreeCreate(std::uint32_t create_script_qbkey) noexcept {
  for (const auto& record : kTrackedUiTreeStates) {
    if (record.create_script_qbkey == create_script_qbkey)
      return record;
  }
  return std::nullopt;
}

[[nodiscard]] constexpr std::optional<UiTreeStateRecord>
ResolveTrackedUiTreeDestroy(std::uint32_t destroy_script_qbkey) noexcept {
  for (const auto& record : kTrackedUiTreeStates) {
    if (record.destroy_script_qbkey == destroy_script_qbkey)
      return record;
  }
  return std::nullopt;
}

[[nodiscard]] constexpr std::optional<SurfaceContext>
ResolveSettingsInputContext(std::uint64_t ui_tree_identity) noexcept {
  for (const auto& record : kTrackedUiTreeStates) {
    if (record.state_qbkey == ui_tree_identity)
      return record.input_context;
  }
  return std::nullopt;
}
enum class Widget : std::uint8_t {
  Performance = 0,
  WindowSize = 1,
  Monitor = 2,
  DisplayMode = 3,
  Rumble = 4,
  SettingsBack = 5,
  DialogBack = 6,
  Apply = 7,
  Discard = 8,
  RestartNow = 9,
  RestartLater = 10,
  RestartReview = 11,
  RestartReviewBack = 12,
  RecoveryContinue = 13,
  OutputVolume = 14,
  OpenProfiles = 15,
  Subtitles = 16,
  OutputFit = 17,
  TrickString = 18,
  Brightness = 19,
};
enum class Command : std::uint8_t {
  TogglePerformance = 0,
  CycleWindowSize = 1,
  CycleMonitor = 2,
  CycleFullscreen = 3,
  ToggleRumble = 4,
  RequestBack = 5,
  Continue = 6,
  Apply = 7,
  Discard = 8,
  RestartNow = 9,
  RestartLater = 10,
  RestartReview = 11,
  RestartReviewBack = 12,
  ApplyRecoveryContinue = 13,
  DecrementOutputVolume = 14,
  IncrementOutputVolume = 15,
  OpenProfiles = 16,
  ToggleSubtitles = 17,
  CycleOutputFit = 18,
  ToggleTrickString = 19,
  DecrementBrightness = 20,
  IncrementBrightness = 21,
};

struct SurfaceState {
  SurfacePhase phase = SurfacePhase::Editing;
  RecoveryKind recovery = RecoveryKind::None;
  bool profiles_active = false;
  std::optional<std::uint64_t> ui_tree_identity;
};

struct InputRecord {
  std::uint32_t event_qbkey = 0;
  std::uint32_t target_qbkey = 0;
  ActionId action = kMenuConfirmAction;
  SurfaceContext context = SurfaceContext::SettingsRoot;
  SurfacePhase phase = SurfacePhase::Editing;
  Widget widget = Widget::SettingsBack;
  Command command = Command::RequestBack;
  std::uint32_t command_qbkey = 0;

  friend bool operator==(const InputRecord&, const InputRecord&) = default;
};

[[nodiscard]] std::span<const InputRecord> SettingsInputRecords() noexcept;

[[nodiscard]] bool IsProvenSettingsInputCandidate(
    std::uint32_t event_qbkey, std::uint32_t target_qbkey) noexcept;

[[nodiscard]] std::optional<InputRecord> ResolveSettingsInput(
    std::uint32_t event_qbkey, std::uint32_t target_qbkey,
    SurfaceState state) noexcept;

}  // namespace thps8::input
