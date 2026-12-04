#pragma once

#include <rex/ppc/func.h>

#include <atomic>
#include <array>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "camera_assignment_ingress.h"
#include "camera_continuity_ingress.h"
#include "frontend_state_reader.h"
#include "frontend_readiness_witness_ingress.h"
#include "guest_command_queue.h"
#include "loading_screen_boundary_normalizer.h"
#include "loading_screen_prebind_fifo.h"
#include "loading_screen_transition_ingress.h"
#include "level_launch_capture.h"
#include "level_launch_ingress.h"
#include "level_launch_prebind_fifo.h"
#include "level_launch_followup_capture.h"
#include "level_launch_followup_ingress.h"
#include "level_launch_followup_prebind_fifo.h"
#include "level_launch_core_capture.h"
#include "level_launch_core_ingress.h"
#include "level_launch_core_prebind_fifo.h"
#include "level_launch_v55_branch_capture.h"
#include "level_launch_v55_branch_transport.h"
#include "main_handoff_capture.h"
#include "manager_slot_transfer_v56.h"
#include "notify_bail_done_v58_capture.h"
#include "restart_level_v57_request.h"
#include "dispatch_window_v73_probe.h"
#include "main_tail_task_visit_capture.h"
#include "movie_transition_ingress.h"
#include "observed_output.h"
#include "pause_state_reader.h"
#include "producer_gate.h"
#include "skater_lifetime_ingress.h"
#include "title_state_hook_trace.h"
#include "title_state_source.h"
#include "title_state_spine.h"
#include "input_surface_ledger.h"
#include "viewport_registry_membership_v59.h"
#include "viewport_registry_membership_ingress_v59.h"
#include "viewport_registry_membership_prebind_v59.h"
#include "allocator_reuse_sidecar_v63.h"
#include "producer_allocator_capture_v63.h"
#include "thp8_seed_preflight.h"
#include "settings_menu_session.h"

namespace rex::runtime {
class FunctionDispatcher;
}
namespace rex::system {
class XThread;
}

namespace thps8::hooks {

inline constexpr std::uint32_t kFrameBoundaryAddress = 0x823979A8;
inline constexpr std::uint32_t kInFrontendAddress = 0x821C6840;
// Derived deleting-destructor vtable slot used by the delayed collector. The
// nested base destructor at 0x823240A0 is a generated direct call and therefore
// cannot be intercepted through the dispatcher table.
inline constexpr std::uint32_t kCollectorDestructorAddress = 0x8234ADE8;
inline constexpr std::uint32_t kSettingsMenuPadLeftEvent = input::kPadLeftEvent;
inline constexpr std::uint32_t kSettingsMenuPadRightEvent = input::kPadRightEvent;
inline constexpr std::uint32_t kSettingsMenuPadBackEvent = input::kPadBackEvent;
inline constexpr std::uint32_t kSettingsMenuPadChooseEvent =
    input::kPadChooseEvent;
inline constexpr std::uint32_t kSettingsMenuPerformanceRow =
    input::kPerformanceRow;
inline constexpr std::uint32_t kGraphicsMenuState = input::kGraphicsMenuState;
inline constexpr std::uint32_t kSettingsMenuCreateScript =
    input::kSettingsMenuCreateScript;
inline constexpr std::uint32_t kAboutMenuCreateScript =
    input::kAboutMenuCreateScript;
inline constexpr std::uint32_t kDisplayMenuCreateScript =
    input::kDisplayMenuCreateScript;
inline constexpr std::uint32_t kGraphicsMenuCreateScript =
    input::kGraphicsMenuCreateScript;
inline constexpr std::uint32_t kControlsMenuCreateScript =
    input::kControlsMenuCreateScript;
inline constexpr std::uint32_t kControlsMenuToggleRumbleScript = 0x3793C1FC;
inline constexpr std::uint32_t kControlsMenuRumbleRow = input::kRumbleRow;
inline constexpr std::uint32_t kControlsMenuRumbleUnavailableScript =
    0x4F21EC44;
inline constexpr std::uint32_t kAudioMenuCreateScript =
    input::kAudioMenuCreateScript;
inline constexpr std::uint32_t kAudioMenuDecrementOutputGainScript = 0x294B5512;
inline constexpr std::uint32_t kAudioMenuIncrementOutputGainScript = 0x32E6D633;
inline constexpr std::uint32_t kAudioMenuOutputVolumeRow = input::kOutputVolumeRow;
inline constexpr std::uint32_t kAudioMenuOutputGainUnavailableScript =
    0x8486AB13;
inline constexpr std::uint32_t kProfilesMenuCreateScript =
    input::kProfilesMenuCreateScript;
inline constexpr std::uint32_t kSettingsMenuOpenProfilesScript = 0xD68DB9FE;
inline constexpr std::uint32_t kSettingsMenuProfilesAvailableScript =
    0x131F99E0;
inline constexpr std::uint32_t kSettingsMenuProfilesUnavailableScript =
    0x6961BC29;
inline constexpr bool IsAuthoredSettingsStateCreateScript(
    std::uint32_t script) noexcept {
  return script == kSettingsMenuCreateScript ||
         script == kAboutMenuCreateScript ||
         script == kDisplayMenuCreateScript ||
         script == kGraphicsMenuCreateScript ||
         script == kAudioMenuCreateScript ||
         script == kControlsMenuCreateScript ||
         script == kProfilesMenuCreateScript;
}
inline constexpr bool IsAuthoredSettingsStateDestroyScript(
    std::uint32_t script) noexcept {
  const auto tracked = input::ResolveTrackedUiTreeDestroy(script);
  return tracked && tracked->state_qbkey != input::kPauseOptionsState;
}
inline constexpr bool IsAuthoredSettingsStateLifecycleScript(
    std::uint32_t script) noexcept {
  return IsAuthoredSettingsStateCreateScript(script) ||
         IsAuthoredSettingsStateDestroyScript(script);
}
inline constexpr std::uint32_t kControlsMenuVerticalMenu = 0x787580BE;
inline constexpr bool IsControlsMenuRumbleInput(
    std::uint32_t event, std::uint32_t target) noexcept {
  return target == kControlsMenuRumbleRow &&
         (event == kSettingsMenuPadLeftEvent ||
          event == kSettingsMenuPadRightEvent);
}
inline constexpr std::uint32_t kSettingsMenuTogglePerformanceScript =
    0x1C471FEC;
inline constexpr std::uint32_t kSettingsMenuPerformanceOnScript = 0x601199B6;
inline constexpr std::uint32_t kSettingsMenuPerformanceOffScript = 0x4E6A4945;
inline constexpr std::uint32_t kDisplayMenuWindowSizeRow = input::kWindowSizeRow;
inline constexpr std::uint32_t kDisplayMenuMonitorRow = input::kMonitorRow;
inline constexpr std::uint32_t kDisplayMenuModeRow = input::kModeRow;
inline constexpr std::uint32_t kDisplayMenuOutputFitRow = input::kOutputFitRow;
inline constexpr std::uint32_t kDisplayMenuCurrentRunSizeRow = 0x0AA33A0A;
inline constexpr std::uint32_t kDisplayMenuCurrentRunMonitorRow = 0x954AF46B;
inline constexpr std::uint32_t kDisplayMenuCurrentRunModeRow = 0x399E4FC2;
inline constexpr std::uint32_t kDisplayMenuCurrentRunOutputFitRow = 0xBDDE6059;
inline constexpr std::uint32_t kDisplayMenuBrightnessRow = input::kBrightnessRow;
inline constexpr std::uint32_t kDisplayMenuDecrementBrightnessScript =
    0xDF1E2CF0;
inline constexpr std::uint32_t kDisplayMenuIncrementBrightnessScript =
    0x733BD7F1;
inline constexpr std::array<std::uint32_t, 11>
    kDisplayMenuBrightnessPresentationScripts = {
        0x8F0F32DE, 0xF8080248, 0x610153F2, 0x16066364,
        0x8862F6C7, 0xFF65C651, 0x666C97EB, 0x116BA77D,
        0x81D4BAEC, 0xF6D38A7A, 0x5E26F10C};
inline constexpr std::uint32_t kDisplayMenuBrightnessUnavailableScript =
    0xCDD6EE5C;
inline constexpr std::uint32_t kDisplayMenuTrickStringRow = input::kTrickStringRow;
inline constexpr std::uint32_t kDisplayMenuToggleTrickStringScript = 0x58606F2F;
inline constexpr std::uint32_t kDisplayMenuTrickStringOnScript = 0x27CD6FE8;
inline constexpr std::uint32_t kDisplayMenuTrickStringOffScript = 0xC2FEE940;
inline constexpr std::uint32_t kDisplayMenuTrickStringUnavailableScript =
    0x30997645;
inline constexpr std::uint32_t kDisplayMenuSubtitlesRow = input::kSubtitlesRow;
inline constexpr std::uint32_t kDisplayMenuToggleSubtitlesScript = 0xBC652449;
inline constexpr std::uint32_t kDisplayMenuSubtitlesOnScript = 0x5670A841;
inline constexpr std::uint32_t kDisplayMenuSubtitlesOffScript = 0x6D854FCB;
inline constexpr std::uint32_t kDisplayMenuSubtitlesUnavailableScript =
    0x8921FCD8;
inline constexpr std::uint32_t kDisplayMenuVerticalMenu = 0x94C5B7B2;
inline constexpr bool IsDisplayMenuCycleInput(std::uint32_t event,
                                              std::uint32_t target) noexcept {
  const bool cycle_event = event == kSettingsMenuPadLeftEvent ||
                           event == kSettingsMenuPadRightEvent;
  const bool display_row = target == kDisplayMenuWindowSizeRow ||
                           target == kDisplayMenuMonitorRow ||
                           target == kDisplayMenuModeRow ||
                           target == kDisplayMenuOutputFitRow;
  return cycle_event && display_row;
}
inline constexpr std::uint32_t kSettingsMenuAnchor = input::kSettingsAnchor;
inline constexpr std::uint32_t kSettingsMenuVerticalMenu =
    input::kSettingsVerticalMenu;
inline constexpr std::uint32_t kSettingsMenuApplyButton = input::kApplyButton;
inline constexpr std::uint32_t kSettingsMenuDiscardButton =
    input::kDiscardButton;
inline constexpr std::uint32_t kRestartNowButton = input::kRestartNowButton;
inline constexpr std::uint32_t kRestartReviewButton =
    input::kRestartReviewButton;
inline constexpr std::uint32_t kRestartReviewBackButton =
    input::kRestartReviewBackButton;
inline constexpr std::uint32_t kSettingsMenuDialogVerticalMenu =
    input::kDialogVerticalMenu;
inline constexpr std::uint32_t kRestartRequiredDialogScript = 0x3069A540;
inline constexpr std::uint32_t kRestartNowScript = 0x4A2F5675;
inline constexpr std::uint32_t kRestartLaterScript = 0xEE9826A5;
inline constexpr std::uint32_t kRestartReviewScript = 0x02FF5B8C;
inline constexpr std::uint32_t kRestartReviewBackScript = 0x127DC56E;
inline constexpr std::uint32_t kRestartUnavailableDialogScript = 0x07333EB3;
inline constexpr std::uint32_t kRevisionConflictDialogScript = 0x7B59DE0F;
inline constexpr std::uint32_t kSaveFailedDialogScript = 0xD02C8334;
inline constexpr std::uint32_t kDurabilityUncertainDialogScript = 0x52EAF535;
inline constexpr std::uint32_t kApplyRecoveryContinueScript = 0x71E4185D;
inline constexpr std::uint32_t kRevisionConflictContinueButton =
    input::kRevisionConflictContinueButton;
inline constexpr std::uint32_t kSaveFailedContinueButton =
    input::kSaveFailedContinueButton;
inline constexpr std::uint32_t kDurabilityUncertainContinueButton =
    input::kDurabilityUncertainContinueButton;
// Stock shared options lifecycle and the one independently authored extension
// point.  Keep these together: the linked seam admits only this exact pair.
inline constexpr std::uint32_t kPauseOptionsCreateScript =
    input::kPauseOptionsCreateScript;
inline constexpr std::uint32_t kPauseOptionsDestroyScript =
    input::kPauseOptionsDestroyScript;
inline constexpr std::uint32_t kAppendPauseOptionsEntryScript = 0xF690C3AC;

// Factory-bound validated invocation snapshot for one authored destroy.
// Stable state identity plus domain generation distinguishes an outer destroy
// from a same-state recreation performed by nested retail script execution.
// It does not identify instances across separately invoked destroy calls; the
// recovered lifecycle seam exposes no per-instance identity for that claim.
class UiTreeDestroyAdmissionToken final {
 public:
  UiTreeDestroyAdmissionToken(const UiTreeDestroyAdmissionToken &) = default;
  UiTreeDestroyAdmissionToken(UiTreeDestroyAdmissionToken &&) = default;
  UiTreeDestroyAdmissionToken &operator=(
      const UiTreeDestroyAdmissionToken &) = default;
  UiTreeDestroyAdmissionToken &operator=(UiTreeDestroyAdmissionToken &&) =
      default;
  ~UiTreeDestroyAdmissionToken() = default;

 private:
  UiTreeDestroyAdmissionToken(std::uint32_t destroy_script,
                              std::uint32_t expected_state,
                              state::Generation ui_tree_generation) noexcept
      : destroy_script_qbkey_(destroy_script),
        expected_state_qbkey_(expected_state),
        ui_tree_generation_(ui_tree_generation) {}

  std::uint32_t destroy_script_qbkey_ = 0;
  std::uint32_t expected_state_qbkey_ = 0;
  state::Generation ui_tree_generation_ = 0;

  friend class TitleStateHooks;
};

struct FunctionTableOps {
  enum class ExchangeResult : std::uint8_t { Exchanged, Mismatch, Failed };
  void *context = nullptr;
  ::PPCFunc *(*get)(void *context, std::uint32_t address) = nullptr;
  bool (*set)(void *context, std::uint32_t address,
              ::PPCFunc *function) = nullptr;
  ExchangeResult (*compare_exchange)(void *context, std::uint32_t address,
                                     ::PPCFunc *expected,
                                     ::PPCFunc *desired) = nullptr;
};

[[nodiscard]] FunctionTableOps
MakeFunctionTableOps(rex::runtime::FunctionDispatcher *dispatcher) noexcept;

// Tests inject this seam to observe the adapter without emulating a guest
// stack. Production leaves it null and uses the evidence-bound import ABI.
using PredicateCall = bool (*)(void *context, ::PPCFunc *predicate,
                               PPCContext &parent, std::uint8_t *base);
// Deferred queue commands use a distinct, typed call-frame adapter. The
// borrowed execution frame is valid only for the exact owner-bound drain and
// must never be retained by the callback.
using GuestPredicateCall = std::optional<bool> (*)(
    void *context, const guest::QueryPredicate &query,
    const guest::GuestExecutionFrame &frame);
using GuestPackageCall = std::optional<thp8_seed_guest::Receipt> (*)(
    void *context, thp8_seed_guest::PackageId package,
    const guest::GuestExecutionFrame &frame);
using GuestScriptCall = bool (*)(void *context, std::uint32_t script,
                                 const guest::GuestExecutionFrame &frame);
using GuestRumbleCall = std::optional<bool> (*)(
    void *context, std::optional<bool> desired,
    const guest::GuestExecutionFrame &frame);
using HostOutputGainCall = std::optional<float> (*)(
    void *context, std::optional<float> desired,
    const guest::GuestExecutionFrame &frame);
enum class SubtitlesCallKind : std::uint8_t {
  Read,
  UserWrite,
  RollbackExactBaseline,
};
struct GuestSubtitlesRequest {
  SubtitlesCallKind kind = SubtitlesCallKind::Read;
  std::optional<bool> desired;
  // Present only for compensating rollback and equal to desired. The hook
  // sources both from the retained session baseline; ordinary callers cannot
  // turn the network fail-close into a general write path.
  std::optional<bool> exact_baseline;
};
using GuestSubtitlesCall = std::optional<bool> (*)(
    void *context, GuestSubtitlesRequest request,
    const guest::GuestExecutionFrame &frame);
enum class TrickStringCallKind : std::uint8_t {
  Read,
  UserWrite,
  RollbackExactBaseline,
};
struct GuestTrickStringRequest {
  TrickStringCallKind kind = TrickStringCallKind::Read;
  std::optional<bool> desired;
  // Present only for compensating rollback and equal to desired. Both values
  // come from the retained session baseline, keeping this a fixed control
  // bridge rather than a general global-flag writer.
  std::optional<bool> exact_baseline;
};
[[nodiscard]] inline constexpr bool IsValidTrickStringRequest(
    const GuestTrickStringRequest& request) noexcept {
  return (request.kind == TrickStringCallKind::Read && !request.desired &&
          !request.exact_baseline) ||
         (request.kind == TrickStringCallKind::UserWrite && request.desired &&
          !request.exact_baseline) ||
         (request.kind == TrickStringCallKind::RollbackExactBaseline &&
          request.desired && request.exact_baseline &&
          request.desired == request.exact_baseline);
}
using GuestTrickStringCall = std::optional<bool> (*)(
    void *context, GuestTrickStringRequest request,
    const guest::GuestExecutionFrame &frame);
enum class BrightnessCallKind : std::uint8_t {
  Read,
  UserWrite,
  RollbackExactBaseline,
};
struct GuestBrightnessRequest {
  BrightnessCallKind kind = BrightnessCallKind::Read;
  std::optional<int> desired;
  std::optional<int> exact_baseline;
};
enum class BrightnessCallStatus : std::uint8_t {
  Verified,
  Unavailable,
  MutationRestoreRequired,
};
struct GuestBrightnessResult {
  BrightnessCallStatus status = BrightnessCallStatus::Unavailable;
  std::optional<int> observed;

  [[nodiscard]] constexpr bool verified() const noexcept {
    return status == BrightnessCallStatus::Verified && observed.has_value();
  }
};
[[nodiscard]] inline constexpr bool IsValidBrightnessRequest(
    const GuestBrightnessRequest& request) noexcept {
  const auto in_range = [](const std::optional<int>& value) {
    return value && *value >= 0 && *value <= 10;
  };
  return (request.kind == BrightnessCallKind::Read && !request.desired &&
          !request.exact_baseline) ||
         (request.kind == BrightnessCallKind::UserWrite &&
          in_range(request.desired) && !request.exact_baseline) ||
         (request.kind == BrightnessCallKind::RollbackExactBaseline &&
          in_range(request.desired) && in_range(request.exact_baseline) &&
          request.desired == request.exact_baseline);
}
using GuestBrightnessCall = GuestBrightnessResult (*)(
    void *context, GuestBrightnessRequest request,
    const guest::GuestExecutionFrame &frame);

struct SettingsMenuCallbacks {
  void *context = nullptr;
  std::optional<thps::SettingsMenuView> (*begin)(void *context) = nullptr;
  thps::SettingsMenuActionResult (*toggle)(void *context,
      std::uint64_t session_id, std::uint64_t view_revision) = nullptr;
  thps::SettingsMenuActionResult (*request_back)(
      void *context, std::uint64_t session_id,
      std::uint64_t view_revision) = nullptr;
  thps::SettingsMenuActionResult (*resolve_back)(
      void *context, std::uint64_t session_id, std::uint64_t view_revision,
      thps::settings_transaction::DirtyNavigationChoice choice) = nullptr;
  bool (*cancel)(void *context) = nullptr;
  thps::SettingsMenuActionResult (*resolve_restart)(
      void *context, std::uint64_t session_id, std::uint64_t view_revision,
      thps::RestartChoice choice) = nullptr;
  thps::SettingsMenuActionResult (*review_back)(
      void *context, std::uint64_t session_id,
      std::uint64_t view_revision) = nullptr;
  thps::SettingsMenuActionResult (*resolve_apply_recovery)(
      void *context, std::uint64_t session_id,
      std::uint64_t view_revision) = nullptr;
  thps::SettingsMenuActionResult (*cycle_window_size)(
      void *context, std::uint64_t session_id,
      std::uint64_t view_revision) = nullptr;
  thps::SettingsMenuActionResult (*cycle_monitor)(
      void *context, std::uint64_t session_id,
      std::uint64_t view_revision) = nullptr;
  thps::SettingsMenuActionResult (*cycle_fullscreen)(
      void *context, std::uint64_t session_id,
      std::uint64_t view_revision) = nullptr;
  std::vector<thps::DisplayOption> (*display_catalog)(void *context) = nullptr;
  thps::SettingsMenuActionResult (*attach_rumble)(
      void *context, std::uint64_t session_id, std::uint64_t view_revision,
      bool observed) = nullptr;
  thps::SettingsMenuActionResult (*record_rumble)(
      void *context, std::uint64_t session_id, std::uint64_t view_revision,
      bool observed) = nullptr;
  std::optional<bool> (*rumble_restore_target)(
      void *context, std::uint64_t session_id,
      std::uint64_t view_revision) = nullptr;
  thps::SettingsMenuActionResult (*resolve_back_rumble)(
      void *context, std::uint64_t session_id, std::uint64_t view_revision,
      thps::settings_transaction::DirtyNavigationChoice choice,
      bool restore_confirmed) = nullptr;
  bool (*cancel_rumble)(void *context, bool restore_confirmed,
                        bool session_terminating) = nullptr;
  thps::SettingsMenuActionResult (*attach_output_gain)(
      void *context, std::uint64_t session_id, std::uint64_t view_revision,
      double observed) = nullptr;
  thps::SettingsMenuActionResult (*record_output_gain)(
      void *context, std::uint64_t session_id, std::uint64_t view_revision,
      double observed) = nullptr;
  std::optional<double> (*output_gain_restore_target)(
      void *context, std::uint64_t session_id,
      std::uint64_t view_revision) = nullptr;
  thps::SettingsMenuActionResult (*resolve_back_previews)(
      void *context, std::uint64_t session_id, std::uint64_t view_revision,
      thps::settings_transaction::DirtyNavigationChoice choice,
      bool rumble_restore_confirmed,
      bool output_gain_restore_confirmed) = nullptr;
  bool (*cancel_previews)(void *context, bool rumble_restore_confirmed,
                          bool output_gain_restore_confirmed,
                          bool session_terminating) = nullptr;
  bool (*open_profiles_available)(void *context) = nullptr;
  bool (*open_profiles)(void *context) = nullptr;
  thps::SettingsMenuActionResult (*attach_subtitles)(
      void *context, std::uint64_t session_id, std::uint64_t view_revision,
      bool observed) = nullptr;
  thps::SettingsMenuActionResult (*record_subtitles)(
      void *context, std::uint64_t session_id, std::uint64_t view_revision,
      bool observed) = nullptr;
  std::optional<bool> (*subtitles_restore_target)(
      void *context, std::uint64_t session_id,
      std::uint64_t view_revision) = nullptr;
  thps::SettingsMenuActionResult (*attach_trick_string)(
      void *context, std::uint64_t session_id, std::uint64_t view_revision,
      bool observed) = nullptr;
  thps::SettingsMenuActionResult (*record_trick_string)(
      void *context, std::uint64_t session_id, std::uint64_t view_revision,
      bool observed) = nullptr;
  std::optional<bool> (*trick_string_restore_target)(
      void *context, std::uint64_t session_id,
      std::uint64_t view_revision) = nullptr;
  thps::SettingsMenuActionResult (*resolve_back_all_previews)(
      void *context, std::uint64_t session_id, std::uint64_t view_revision,
      thps::settings_transaction::DirtyNavigationChoice choice,
      bool rumble_restore_confirmed, bool output_gain_restore_confirmed,
      bool subtitles_restore_confirmed,
      bool trick_string_restore_confirmed,
      bool brightness_restore_confirmed) = nullptr;
  bool (*cancel_all_previews)(void *context, bool rumble_restore_confirmed,
                              bool output_gain_restore_confirmed,
                              bool subtitles_restore_confirmed,
                              bool trick_string_restore_confirmed,
                              bool brightness_restore_confirmed,
                              bool session_terminating) = nullptr;
  thps::SettingsMenuActionResult (*cycle_output_fit)(
      void *context, std::uint64_t session_id,
      std::uint64_t view_revision) = nullptr;
  thps::SettingsMenuActionResult (*attach_brightness)(
      void *context, std::uint64_t session_id, std::uint64_t view_revision,
      int observed) = nullptr;
  thps::SettingsMenuActionResult (*record_brightness)(
      void *context, std::uint64_t session_id, std::uint64_t view_revision,
      int observed) = nullptr;
  thps::SettingsMenuActionResult (*mark_brightness_restore_required)(
      void *context, std::uint64_t session_id, std::uint64_t view_revision,
      std::optional<int> observed) = nullptr;
  std::optional<int> (*brightness_restore_target)(
      void *context, std::uint64_t session_id,
      std::uint64_t view_revision) = nullptr;
  std::optional<display::ObservedOutput> (*read_observed_output)(
      void *context) = nullptr;
  bool (*present_observed_output)(void *context, std::string_view label,
                                 const guest::GuestExecutionFrame &frame) = nullptr;
};

enum class RumbleSaveReassertStatus : std::uint8_t {
  None,
  Verified,
  Unavailable,
  Mismatch,
  Fault,
};

struct SettingsMenuBridgeSnapshot {
  std::uint64_t pause_options_create_calls = 0;
  std::uint64_t pause_options_duplicate_creates = 0;
  std::uint64_t pause_options_destroy_calls = 0;
  std::uint64_t row_install_calls = 0;
  std::uint64_t row_install_successes = 0;
  std::uint64_t row_install_failures = 0;
  std::uint64_t begin_calls = 0;
  std::uint64_t toggle_calls = 0;
  std::uint64_t toggle_accepts = 0;
  std::uint64_t display_cycle_calls = 0;
  std::uint64_t display_cycle_accepts = 0;
  std::uint64_t presentation_calls = 0;
  std::uint64_t display_presentation_calls = 0;
  std::uint64_t display_presentation_successes = 0;
  std::uint64_t display_presentation_failures = 0;
  std::optional<display::ObservedOutput> observed_output;
  std::uint64_t rumble_reads = 0;
  std::uint64_t rumble_writes = 0;
  std::uint64_t rumble_verified_writes = 0;
  std::uint64_t rumble_failures = 0;
  std::uint64_t rumble_reconciliation_failures = 0;
  std::uint64_t rumble_presentations = 0;
  std::uint64_t rumble_save_reassert_attempts = 0;
  std::uint64_t rumble_save_reassert_verified = 0;
  std::uint64_t rumble_save_reassert_failures = 0;
  RumbleSaveReassertStatus rumble_save_reassert_status =
      RumbleSaveReassertStatus::None;
  std::uint64_t output_gain_reads = 0;
  std::uint64_t output_gain_writes = 0;
  std::uint64_t output_gain_verified_writes = 0;
  std::uint64_t output_gain_failures = 0;
  std::uint64_t output_gain_reconciliation_failures = 0;
  std::uint64_t output_gain_presentations = 0;
  std::uint64_t subtitles_reads = 0;
  std::uint64_t subtitles_writes = 0;
  std::uint64_t subtitles_verified_writes = 0;
  std::uint64_t subtitles_failures = 0;
  std::uint64_t subtitles_reconciliation_failures = 0;
  std::uint64_t subtitles_presentations = 0;
  std::uint64_t trick_string_reads = 0;
  std::uint64_t trick_string_writes = 0;
  std::uint64_t trick_string_verified_writes = 0;
  std::uint64_t trick_string_failures = 0;
  std::uint64_t trick_string_reconciliation_failures = 0;
  std::uint64_t trick_string_presentations = 0;
  std::uint64_t brightness_reads = 0;
  std::uint64_t brightness_writes = 0;
  std::uint64_t brightness_verified_writes = 0;
  std::uint64_t brightness_failures = 0;
  std::uint64_t brightness_reconciliation_failures = 0;
  std::uint64_t brightness_presentations = 0;
  std::uint64_t back_calls = 0;
  std::uint64_t propagated_back_suppressions = 0;
  std::uint64_t prompt_calls = 0;
  std::uint64_t resolve_calls = 0;
  std::uint64_t navigate_calls = 0;
  std::uint64_t stay_calls = 0;
  std::uint64_t guest_route_calls = 0;
  std::uint64_t guest_route_failures = 0;
  std::uint64_t route_recoveries = 0;
  std::uint64_t route_recovery_failures = 0;
  std::uint64_t owner_rejections = 0;
  std::uint64_t recursive_rejections = 0;
  std::uint64_t cancel_calls = 0;
  std::uint64_t open_profiles_calls = 0;
  std::uint64_t open_profiles_accepts = 0;
  std::uint64_t open_profiles_rejections = 0;
  std::uint64_t open_profiles_presentations = 0;
  std::uint64_t open_profiles_presentation_failures = 0;
  bool profiles_page_active = false;
  std::optional<thps::SettingsMenuView> view;
};
using TraceSink = void (*)(void *context, std::string_view jsonl);
using TerminalSinkReturnedObserver = void (*)(void *context) noexcept;

struct LevelLaunchTerminalSnapshot {
  bool ingress_bound = false;
  bool ingress_closed = false;
  std::size_t pending = 0;
  level_launch::CaptureCounterSnapshot capture{};
  level_launch::Counters ingress{};
  level_launch::PrebindCounters prebind{};
};

struct SeedAdmission {
  thps::thp8_seed::PreflightResult preflight{};
  guest::Admission admission{};
  bool deferred_until_boundary = false;
};
enum class LevelLaunchDrainProvenance : std::uint8_t {
  BoundaryOwner,
  TerminalOwnerDrain,
};

struct LevelLaunchTraceCallbacks {
  void *context = nullptr;
  void (*boundary_drained)(void *, LevelLaunchDrainProvenance,
                           std::span<const level_launch::Evidence>,
                           const level_launch::Counters &,
                           const level_launch::PrebindCounters &) noexcept =
      nullptr;
  void (*terminal)(void *, const LevelLaunchTerminalSnapshot &) noexcept =
      nullptr;
};

struct LevelLaunchFollowupTerminalSnapshot {
  bool ingress_bound = false;
  bool ingress_closed = false;
  std::size_t pending = 0;
  level_launch_followup::CaptureCounterSnapshot capture{};
  level_launch_followup::IngressCounters ingress{};
  level_launch_followup::PrebindCounters prebind{};
};

struct LevelLaunchFollowupTraceCallbacks {
  void *context = nullptr;
  void (*boundary_drained)(void *, LevelLaunchDrainProvenance,
      std::span<const level_launch_followup::Evidence>,
      const level_launch_followup::IngressCounters &,
      const level_launch_followup::PrebindCounters &) noexcept = nullptr;
  void (*terminal)(void *,
      const LevelLaunchFollowupTerminalSnapshot &) noexcept = nullptr;
};

struct LevelLaunchCoreTerminalSnapshot {
  bool ingress_bound = false;
  bool ingress_closed = false;
  std::size_t pending = 0;
  level_launch_core::CaptureCounterSnapshot capture{};
  level_launch_core::IngressCounters ingress{};
  level_launch_core::PrebindCounters prebind{};
};

struct LevelLaunchCoreTraceCallbacks {
  void *context = nullptr;
  void (*boundary_drained)(void *, LevelLaunchDrainProvenance,
      std::span<const level_launch_core::Evidence>,
      const level_launch_core::IngressCounters &,
      const level_launch_core::PrebindCounters &) noexcept = nullptr;
  void (*terminal)(void *, const LevelLaunchCoreTerminalSnapshot &) noexcept =
      nullptr;
};

struct LevelLaunchV55BranchTerminalSnapshot {
  bool ingress_bound = false;
  bool ingress_closed = false;
  std::size_t capture_active_depth = 0;
  level_launch_v55_branch::CaptureCounters capture{};
  level_launch_v55_branch::IngressCounters ingress{};
  level_launch_v55_branch::PrebindCounters prebind{};
};

struct ManagerSlotTransferV56TerminalSnapshot {
  bool ingress_bound = false;
  manager_slot_transfer_v56::CaptureCounters capture{};
  manager_slot_transfer_v56::IngressCounters ingress{};
  manager_slot_transfer_v56::PrebindCounters prebind{};
};

struct RestartLevelV57TerminalSnapshot {
  bool ingress_bound = false;
  std::size_t capture_active_depth = 0;
  restart_level_v57::CaptureCounters capture{};
  restart_level_v57::IngressCounters ingress{};
  restart_level_v57::PrebindCounters prebind{};
};
struct DispatchWindowV73TerminalSnapshot {
  bool ingress_bound = false;
  std::size_t capture_active_depth = 0;
  dispatch_window_v73::CaptureCounters capture{};
  dispatch_window_v73::IngressCounters ingress{};
  dispatch_window_v73::PrebindCounters prebind{};
};

struct NotifyBailDoneV58TerminalSnapshot {
  bool ingress_bound = false;
  notify_bail_done_v58::CaptureCounters capture{};
  notify_bail_done_v58::IngressCounters ingress{};
  notify_bail_done_v58::PrebindCounters prebind{};
};

struct ViewportRegistryMembershipV59TerminalSnapshot {
  bool ingress_bound = false;
  trace::ViewportRegistryMembershipV59BridgeCounters bridge{};
  viewport_registry_membership_v59::Counters ingress{};
  viewport_registry_membership_v59::RelationCensusCounters relation_census{};
  viewport_registry_membership_v59::GenerationTupleCensusCounters
      generation_tuple_census{};
  viewport_registry_membership_v59::PrebindCounters prebind{};
};

struct AllocatorReuseV63BridgeCounters {
  producer_allocator_capture_v63::Counters producer_capture{};
  std::uint64_t producer_scopes = 0;
  std::uint64_t producer_scope_rejected = 0;
  std::uint64_t producer_v59_unusable = 0;
  std::uint64_t producer_allocation_mismatch = 0;
  std::uint64_t collector_candidates = 0;
  std::uint64_t collector_complete = 0;
  std::array<std::uint64_t, 10> collector_status{};
};

struct AllocatorReuseV63TerminalSnapshot {
  bool bound = false;
  AllocatorReuseV63BridgeCounters bridge{};
  allocator_reuse_sidecar_v63::Counters sidecar{};
};

enum class InstallStatus : std::uint8_t {
  Installed,
  AlreadyInstalled,
  InvalidFunctionTable,
  BoundaryUnavailable,
  PredicateUnavailable,
  WrapperSlotBusy,
  SetRefused,
  LinkedOriginalUnavailable,
  IndirectTargetUnavailable,
  IndirectTargetAlreadyWrapper,
  ExchangeMismatch,
  ExchangeFailed,
  DirectRecoveryPending,
};

[[nodiscard]] constexpr std::string_view
InstallStatusName(InstallStatus status) noexcept {
  switch (status) {
  case InstallStatus::Installed: return "installed";
  case InstallStatus::AlreadyInstalled: return "already_installed";
  case InstallStatus::InvalidFunctionTable: return "invalid_function_table";
  case InstallStatus::BoundaryUnavailable: return "boundary_unavailable";
  case InstallStatus::PredicateUnavailable: return "predicate_unavailable";
  case InstallStatus::WrapperSlotBusy: return "wrapper_slot_busy";
  case InstallStatus::SetRefused: return "set_refused";
  case InstallStatus::LinkedOriginalUnavailable:
    return "linked_original_unavailable";
  case InstallStatus::IndirectTargetUnavailable:
    return "indirect_target_unavailable";
  case InstallStatus::IndirectTargetAlreadyWrapper:
    return "indirect_target_already_wrapper";
  case InstallStatus::ExchangeMismatch: return "exchange_mismatch";
  case InstallStatus::ExchangeFailed: return "exchange_failed";
  case InstallStatus::DirectRecoveryPending:
    return "direct_recovery_pending";
  }
  return "unknown";
}

class TitleStateHooks final {
public:
  class FrontendWitnessProducerLease final {
  public:
    FrontendWitnessProducerLease() noexcept = default;
    FrontendWitnessProducerLease(FrontendWitnessProducerLease &&) noexcept =
        default;
    FrontendWitnessProducerLease &
    operator=(FrontendWitnessProducerLease &&) noexcept = default;
    FrontendWitnessProducerLease(const FrontendWitnessProducerLease &) =
        delete;
    FrontendWitnessProducerLease &
    operator=(const FrontendWitnessProducerLease &) = delete;
    [[nodiscard]] explicit operator bool() const noexcept {
      return owner_ != nullptr && static_cast<bool>(lease_);
    }

  private:
    friend class TitleStateHooks;
    FrontendWitnessProducerLease(TitleStateHooks *owner,
                                 ProducerGate::Lease lease) noexcept
        : owner_(owner), lease_(std::move(lease)) {}
    TitleStateHooks *owner_ = nullptr;
    ProducerGate::Lease lease_{};
  };

  struct FrontendWitnessHookSnapshot {
    struct PrebindCounters {
      std::uint64_t observed = 0;
      std::uint64_t retained = 0;
      std::uint64_t replayed = 0;
      std::uint64_t overflow = 0;
      std::uint64_t shutdown_censored = 0;
      std::uint64_t pending = 0;
      bool observation_partition_valid = false;
      bool retention_balance_valid = false;
    };
    bool ingress_bound = false;
    bool terminal = false;
    frontend_readiness::CaptureSnapshot capture{};
    frontend_readiness::IngressCounters counters{};
    PrebindCounters prebind{};
    std::optional<frontend_readiness::DrainedWitness> winner;
    frontend_readiness::DrainStatus last_drain =
        frontend_readiness::DrainStatus::Empty;
  };

  class CollectorProducerLease final {
  public:
    CollectorProducerLease() noexcept = default;
    CollectorProducerLease(CollectorProducerLease &&) noexcept = default;
    CollectorProducerLease &operator=(CollectorProducerLease &&) noexcept =
        default;
    CollectorProducerLease(const CollectorProducerLease &) = delete;
    CollectorProducerLease &operator=(const CollectorProducerLease &) = delete;
    [[nodiscard]] explicit operator bool() const noexcept {
      return owner_ != nullptr && static_cast<bool>(lease_);
    }

  private:
    friend class TitleStateHooks;
    CollectorProducerLease(TitleStateHooks *owner,
                           ProducerGate::Lease lease) noexcept
        : owner_(owner), lease_(std::move(lease)) {}
    TitleStateHooks *owner_ = nullptr;
    ProducerGate::Lease lease_{};
  };

  class DispatcherWrapperTransaction final {
  public:
    DispatcherWrapperTransaction() noexcept = default;
    DispatcherWrapperTransaction(DispatcherWrapperTransaction &&) noexcept =
        default;
    DispatcherWrapperTransaction &
    operator=(DispatcherWrapperTransaction &&) noexcept = default;
    DispatcherWrapperTransaction(const DispatcherWrapperTransaction &) = delete;
    DispatcherWrapperTransaction &
    operator=(const DispatcherWrapperTransaction &) = delete;
    [[nodiscard]] explicit operator bool() const noexcept {
      return owner_ != nullptr && static_cast<bool>(lease_);
    }
    void RetailReturned() noexcept;

  private:
    friend class TitleStateHooks;
    DispatcherWrapperTransaction(TitleStateHooks *owner,
                                 ProducerGate::Lease lease) noexcept
        : owner_(owner), lease_(std::move(lease)) {}
    TitleStateHooks *owner_ = nullptr;
    ProducerGate::Lease lease_{};
    bool retail_returned_ = false;
  };

  class LevelLaunchProducerLease final {
  public:
    LevelLaunchProducerLease() noexcept = default;
    LevelLaunchProducerLease(LevelLaunchProducerLease &&) noexcept = default;
    LevelLaunchProducerLease &operator=(LevelLaunchProducerLease &&) noexcept =
        default;
    LevelLaunchProducerLease(const LevelLaunchProducerLease &) = delete;
    LevelLaunchProducerLease &operator=(const LevelLaunchProducerLease &) =
        delete;
    [[nodiscard]] explicit operator bool() const noexcept {
      return owner_ != nullptr && static_cast<bool>(lease_);
    }
    [[nodiscard]] level_launch::CaptureCounters *
    CaptureCounters() const noexcept;

  private:
    friend class TitleStateHooks;
    LevelLaunchProducerLease(TitleStateHooks *owner,
                             ProducerGate::Lease lease) noexcept
        : owner_(owner), lease_(std::move(lease)) {}
    TitleStateHooks *owner_ = nullptr;
    ProducerGate::Lease lease_{};
  };

  class LevelLaunchFollowupProducerLease final {
  public:
    LevelLaunchFollowupProducerLease() noexcept = default;
    LevelLaunchFollowupProducerLease(
        LevelLaunchFollowupProducerLease &&) noexcept = default;
    LevelLaunchFollowupProducerLease &operator=(
        LevelLaunchFollowupProducerLease &&) noexcept = default;
    LevelLaunchFollowupProducerLease(
        const LevelLaunchFollowupProducerLease &) = delete;
    LevelLaunchFollowupProducerLease &operator=(
        const LevelLaunchFollowupProducerLease &) = delete;
    [[nodiscard]] explicit operator bool() const noexcept {
      return owner_ != nullptr && static_cast<bool>(lease_);
    }
    [[nodiscard]] level_launch_followup::CaptureCounters *
    CaptureCounters() const noexcept;

  private:
    friend class TitleStateHooks;
    LevelLaunchFollowupProducerLease(TitleStateHooks *owner,
                                    ProducerGate::Lease lease) noexcept
        : owner_(owner), lease_(std::move(lease)) {}
    TitleStateHooks *owner_ = nullptr;
    ProducerGate::Lease lease_{};
  };

  class LevelLaunchCoreProducerLease final {
  public:
    LevelLaunchCoreProducerLease() noexcept = default;
    LevelLaunchCoreProducerLease(LevelLaunchCoreProducerLease &&) noexcept =
        default;
    LevelLaunchCoreProducerLease &operator=(
        LevelLaunchCoreProducerLease &&) noexcept = default;
    LevelLaunchCoreProducerLease(const LevelLaunchCoreProducerLease &) = delete;
    LevelLaunchCoreProducerLease &operator=(
        const LevelLaunchCoreProducerLease &) = delete;
    [[nodiscard]] explicit operator bool() const noexcept {
      return owner_ != nullptr && static_cast<bool>(lease_);
    }
    [[nodiscard]] level_launch_core::CaptureCounters *
    CaptureCounters() const noexcept;

  private:
    friend class TitleStateHooks;
    LevelLaunchCoreProducerLease(TitleStateHooks *owner,
                                 ProducerGate::Lease lease) noexcept
        : owner_(owner), lease_(std::move(lease)) {}
    TitleStateHooks *owner_ = nullptr;
    ProducerGate::Lease lease_{};
  };

  class ManagerSlotTransferV56ProducerLease final {
  public:
    ManagerSlotTransferV56ProducerLease() noexcept = default;
    ManagerSlotTransferV56ProducerLease(
        ManagerSlotTransferV56ProducerLease &&) noexcept = default;
    ManagerSlotTransferV56ProducerLease &operator=(
        ManagerSlotTransferV56ProducerLease &&) noexcept = default;
    ManagerSlotTransferV56ProducerLease(
        const ManagerSlotTransferV56ProducerLease &) = delete;
    ManagerSlotTransferV56ProducerLease &operator=(
        const ManagerSlotTransferV56ProducerLease &) = delete;
    [[nodiscard]] explicit operator bool() const noexcept {
      return owner_ != nullptr && static_cast<bool>(lease_);
    }

  private:
    friend class TitleStateHooks;
    ManagerSlotTransferV56ProducerLease(TitleStateHooks *owner,
                                        ProducerGate::Lease lease) noexcept
        : owner_(owner), lease_(std::move(lease)) {}
    TitleStateHooks *owner_ = nullptr;
    ProducerGate::Lease lease_{};
  };

  class RestartLevelV57ProducerLease final {
  public:
    RestartLevelV57ProducerLease() noexcept = default;
    RestartLevelV57ProducerLease(RestartLevelV57ProducerLease &&) noexcept =
        default;
    RestartLevelV57ProducerLease &
    operator=(RestartLevelV57ProducerLease &&) noexcept = default;
    RestartLevelV57ProducerLease(const RestartLevelV57ProducerLease &) =
        delete;
    RestartLevelV57ProducerLease &
    operator=(const RestartLevelV57ProducerLease &) = delete;
    [[nodiscard]] explicit operator bool() const noexcept {
      return owner_ != nullptr && static_cast<bool>(lease_);
    }

  private:
    friend class TitleStateHooks;
    RestartLevelV57ProducerLease(TitleStateHooks *owner,
                                 ProducerGate::Lease lease) noexcept
        : owner_(owner), lease_(std::move(lease)) {}
    TitleStateHooks *owner_ = nullptr;
    ProducerGate::Lease lease_{};
  };

  class DispatchWindowV73ProducerLease final {
  public:
    DispatchWindowV73ProducerLease() noexcept = default;
    DispatchWindowV73ProducerLease(DispatchWindowV73ProducerLease &&) noexcept = default;
    DispatchWindowV73ProducerLease &operator=(DispatchWindowV73ProducerLease &&) noexcept = default;
    DispatchWindowV73ProducerLease(const DispatchWindowV73ProducerLease &) = delete;
    DispatchWindowV73ProducerLease &operator=(const DispatchWindowV73ProducerLease &) = delete;
    [[nodiscard]] explicit operator bool() const noexcept { return owner_ && static_cast<bool>(lease_); }
  private:
    friend class TitleStateHooks;
    DispatchWindowV73ProducerLease(TitleStateHooks *owner, ProducerGate::Lease lease) noexcept : owner_(owner), lease_(std::move(lease)) {}
    TitleStateHooks *owner_ = nullptr;
    ProducerGate::Lease lease_{};
  };

  class NotifyBailDoneV58ProducerLease final {
  public:
    NotifyBailDoneV58ProducerLease() noexcept = default;
    NotifyBailDoneV58ProducerLease(NotifyBailDoneV58ProducerLease &&) noexcept =
        default;
    NotifyBailDoneV58ProducerLease &
    operator=(NotifyBailDoneV58ProducerLease &&) noexcept = default;
    NotifyBailDoneV58ProducerLease(const NotifyBailDoneV58ProducerLease &) =
        delete;
    NotifyBailDoneV58ProducerLease &
    operator=(const NotifyBailDoneV58ProducerLease &) = delete;
    [[nodiscard]] explicit operator bool() const noexcept {
      return owner_ != nullptr && static_cast<bool>(lease_);
    }

  private:
    friend class TitleStateHooks;
    NotifyBailDoneV58ProducerLease(TitleStateHooks *owner,
                                   ProducerGate::Lease lease) noexcept
        : owner_(owner), lease_(std::move(lease)) {}
    TitleStateHooks *owner_ = nullptr;
    ProducerGate::Lease lease_{};
  };

  class ViewportRegistryMembershipV59ProducerLease final {
  public:
    ViewportRegistryMembershipV59ProducerLease() noexcept = default;
    ViewportRegistryMembershipV59ProducerLease(
        ViewportRegistryMembershipV59ProducerLease &&) noexcept = default;
    ViewportRegistryMembershipV59ProducerLease &operator=(
        ViewportRegistryMembershipV59ProducerLease &&) noexcept = default;
    ViewportRegistryMembershipV59ProducerLease(
        const ViewportRegistryMembershipV59ProducerLease &) = delete;
    ViewportRegistryMembershipV59ProducerLease &operator=(
        const ViewportRegistryMembershipV59ProducerLease &) = delete;
    [[nodiscard]] explicit operator bool() const noexcept {
      return owner_ != nullptr && static_cast<bool>(lease_);
    }

  private:
    friend class TitleStateHooks;
    ViewportRegistryMembershipV59ProducerLease(
        TitleStateHooks *owner, ProducerGate::Lease lease) noexcept
        : owner_(owner), lease_(std::move(lease)) {}
    TitleStateHooks *owner_ = nullptr;
    ProducerGate::Lease lease_{};
  };

  explicit TitleStateHooks(
      FunctionTableOps table, PredicateCall predicate_call = nullptr,
      void *predicate_context = nullptr,
      std::optional<trace::TraceIdentity> trace_identity = std::nullopt,
      TraceSink trace_sink = nullptr, void *trace_sink_context = nullptr,
      bool sample_predicate = true,
      state::PauseGuestReadCallback pause_read = nullptr,
      void *pause_read_context = nullptr,
      TerminalSinkReturnedObserver terminal_sink_returned_observer = nullptr,
      void *terminal_sink_returned_context = nullptr,
      state::GuestReadCallback frontend_read = nullptr,
      void *frontend_read_context = nullptr,
      GuestPredicateCall guest_predicate_call = nullptr,
      void *guest_predicate_context = nullptr,
      LevelLaunchTraceCallbacks level_launch_trace = {},
      LevelLaunchFollowupTraceCallbacks level_launch_followup_trace = {},
      LevelLaunchCoreTraceCallbacks level_launch_core_trace = {},
      GuestPackageCall guest_package_call = nullptr,
      void *guest_package_context = nullptr,
      SettingsMenuCallbacks settings_menu = {},
      GuestScriptCall guest_script_call = nullptr,
      void *guest_script_context = nullptr,
      GuestRumbleCall guest_rumble_call = nullptr,
      void *guest_rumble_context = nullptr,
      HostOutputGainCall host_output_gain_call = nullptr,
      void *host_output_gain_context = nullptr,
      GuestSubtitlesCall guest_subtitles_call = nullptr,
      void *guest_subtitles_context = nullptr,
      GuestTrickStringCall guest_trick_string_call = nullptr,
      void *guest_trick_string_context = nullptr,
      GuestBrightnessCall guest_brightness_call = nullptr,
      void *guest_brightness_context = nullptr);
  // After Install succeeds, this owner must outlive every guest thread that can
  // enter Wrapper(). Direct-mode destruction restores its boundary slot.
  // Linked mode must explicitly disarm secondary dispatcher slots before the
  // Runtime dies; its later destruction only retires global routing.
  ~TitleStateHooks();

  TitleStateHooks(const TitleStateHooks &) = delete;
  TitleStateHooks &operator=(const TitleStateHooks &) = delete;

  [[nodiscard]] InstallStatus Install();
  // Installs the strong link override for a direct generated
  // callsite. Unlike FunctionDispatcher replacement, this covers generated
  // `bl` calls while retaining __imp__sub_* as the always-original entry.
  // Without a dispatcher-resolved predicate target, sampling uses the bounded
  // stable direct-memory observer rather than a nested guest call.
  [[nodiscard]] InstallStatus InstallLinkedOverride(
      ::PPCFunc *original, std::uint32_t indirect_address = 0,
      ::PPCFunc *indirect_wrapper = nullptr);

  // Stops command and diagnostic producer admission, then waits for every
  // producer that was already admitted. This does not prove that a guest has
  // not already acquired a dispatcher wrapper pointer.
  void BeginShutdown() noexcept;
  // Completes the real shutdown barrier, records the immutable diagnostics
  // terminal snapshot, and publishes it to the configured sink. This is
  // at-most-once across explicit publication, owner-thread exit, and
  // destruction. It does not synthesize a guest-thread-exit observation.
  void PublishShutdownTerminal() noexcept;
  // Records host-side shutdown handoff milestones without entering the guest
  // or changing shutdown ownership. Safe for the runtime watcher and its
  // capture-free UI callback.
  void ObserveShutdownLifecycle(
      const trace::ShutdownLifecycleObservation &observation) noexcept;
  // Linked diagnostic mode must disarm dispatcher-owned indirect slots while the
  // Runtime is still alive. SDK atomic slots make this safe against live
  // readers, but the owner and retail fallback must outlive stale wrapper
  // entries. Idempotent after success; retryable after backend refusal.
  [[nodiscard]] bool RestoreLinkedDispatcherSlots() noexcept;
  // Reports whether a nonzero opaque thread identity is the exact guest
  // boundary owner already latched by a proven boundary execution. This is a
  // read-only identity check; it neither establishes ownership nor changes
  // shutdown state.
  [[nodiscard]] bool
  IsLatchedBoundaryOwner(std::uintptr_t identity) const noexcept;
  void GuestThreadExited(rex::system::XThread *thread) noexcept;
  // SDK-independent seams for deterministic owner/auxiliary exit coverage.
  // Production latches and compares the XThread object identity through the
  // regular boundary and exit callbacks instead.
  void OnFrameBoundaryForTesting(PPCContext &context, std::uint8_t *base,
                                 std::uintptr_t owner_identity,
                                 bool proven_owner = true);
  void ExecutePendingSeedAfterRetailForTesting(
      std::uint32_t return_address, std::uintptr_t entry_owner,
      std::uintptr_t return_owner, PPCContext &context,
      std::uint8_t *base) noexcept;
  void ExecutePendingSeedRegistrationForTesting(
      frontend_readiness::WitnessEvidence evidence,
      frontend_readiness::ProducerToken producer, PPCContext &context,
      std::uint8_t *base) noexcept;
  void ObservePauseOptionsCreateForTesting(
      std::uintptr_t entry_owner, std::uintptr_t return_owner,
      PPCContext &context, std::uint8_t *base) noexcept;
  void ObservePauseOptionsDestroyForTesting(
      std::uintptr_t entry_owner, std::uintptr_t return_owner,
      PPCContext &context, std::uint8_t *base) noexcept;
  void SetPauseOptionsExtensionEnabledForTesting(bool enabled) noexcept;
  [[nodiscard]] std::optional<UiTreeDestroyAdmissionToken>
  CaptureUiTreeDestroyForTesting(std::uint32_t script,
                                 std::uintptr_t entry_owner) const noexcept;
  void ObserveSettingsMenuScriptForTesting(
      std::uint32_t script, std::uintptr_t entry_owner,
      std::uintptr_t return_owner, PPCContext &context, std::uint8_t *base,
      bool recursive = false, bool semantic_input = false,
      std::optional<UiTreeDestroyAdmissionToken> destroy_token =
          std::nullopt) noexcept;
  void ObserveSettingsMenuEventForTesting(
      std::uint32_t event, std::uint32_t target,
      std::uintptr_t entry_owner, std::uintptr_t return_owner,
      PPCContext &context, std::uint8_t *base) noexcept;
  [[nodiscard]] SettingsMenuBridgeSnapshot
  SettingsMenuSnapshotForTesting() const noexcept;
  [[nodiscard]] std::optional<bool>
  CommittedRumbleIntentForTesting() const noexcept;
  void CancelSettingsMenu() noexcept;
  void GuestThreadExitedForTesting(std::uintptr_t identity) noexcept;
  [[nodiscard]] pause::Admission SubmitPauseSetterForTesting(
      pause::PauseSetterObservation observation) noexcept;
  [[nodiscard]] movie::Admission SubmitMovieUpdaterForTesting(
      movie::MovieUpdaterObservation observation,
      movie::BoundaryOwnerToken producer_owner) noexcept;
  [[nodiscard]] loading_screen::Admission SubmitLoadingScreenForTesting(
      loading_screen::Observation observation,
      loading_screen::BoundaryOwnerToken producer_owner) noexcept;
  [[nodiscard]] loading_screen::PrebindCounters
  LoadingScreenPrebindCountersForTesting() const noexcept;
  [[nodiscard]] level_launch::Admission SubmitLevelLaunchForTesting(
      level_launch::Observation observation,
      level_launch::BoundaryOwnerToken producer_owner) noexcept;
  [[nodiscard]] LevelLaunchTerminalSnapshot
  LevelLaunchSnapshotForTesting() const noexcept;
  [[nodiscard]] level_launch_followup::Admission
  SubmitLevelLaunchFollowupForTesting(
      level_launch_followup::Observation observation,
      level_launch_followup::BoundaryOwnerToken producer_owner) noexcept;
  [[nodiscard]] LevelLaunchFollowupTerminalSnapshot
  LevelLaunchFollowupSnapshotForTesting() const noexcept;
  [[nodiscard]] level_launch_core::Admission SubmitLevelLaunchCoreForTesting(
      level_launch_core::Observation observation,
      level_launch_core::BoundaryOwnerToken producer_owner) noexcept;
  [[nodiscard]] LevelLaunchCoreTerminalSnapshot
  LevelLaunchCoreSnapshotForTesting() const noexcept;
  [[nodiscard]] LevelLaunchV55BranchTerminalSnapshot
  LevelLaunchV55BranchSnapshotForTesting() const noexcept;
  [[nodiscard]] ManagerSlotTransferV56TerminalSnapshot
  ManagerSlotTransferV56SnapshotForTesting() const noexcept;
  [[nodiscard]] RestartLevelV57TerminalSnapshot
  RestartLevelV57SnapshotForTesting() const noexcept;
  [[nodiscard]] DispatchWindowV73TerminalSnapshot
  DispatchWindowV73SnapshotForTesting() const noexcept;
  [[nodiscard]] NotifyBailDoneV58TerminalSnapshot
  NotifyBailDoneV58SnapshotForTesting() const noexcept;
  [[nodiscard]] ViewportRegistryMembershipV59TerminalSnapshot
  ViewportRegistryMembershipV59SnapshotForTesting() const noexcept;
  [[nodiscard]] AllocatorReuseV63TerminalSnapshot
  AllocatorReuseV63SnapshotForTesting() const noexcept;
  [[nodiscard]] camera_assignment::Admission SubmitCameraAssignmentForTesting(
      camera_assignment::Observation observation,
      camera_assignment::BoundaryOwnerToken producer_owner) noexcept;
  [[nodiscard]] camera_continuity::Admission SubmitCameraContinuityForTesting(
      camera_lifecycle::Observation observation, std::uint32_t private_owner,
      camera_continuity::CheckedSlot private_pre,
      camera_continuity::CheckedSlot private_post,
      std::uint32_t private_requested,
      camera_continuity::BoundaryOwner producer_owner) noexcept;
  [[nodiscard]] camera_continuity::Admission SubmitCameraCollectorForTesting(
      camera_collector::SweepObservation sweep,
      std::span<const camera_collector::PrivateRemovalEnvelope> removals,
      camera_continuity::BoundaryOwner producer_owner) noexcept;
  [[nodiscard]] main_handoff::Admission SubmitMainHandoffForTesting(
      main_handoff::Evidence evidence) noexcept;
  [[nodiscard]] main_handoff::Counters
  MainHandoffCountersForTesting() const noexcept;
  [[nodiscard]] main_tail_task_visit::Admission
  SubmitMainTailTaskVisitForTesting(
      main_tail_task_visit::Evidence evidence) noexcept;
  [[nodiscard]] main_tail_task_visit::IngressCounters
  MainTailTaskVisitCountersForTesting() const noexcept;
  [[nodiscard]] skater::Admission SubmitSkaterRegistryForTesting(
      skater::RegistryObservation observation,
      skater::PrivateRegistryEnvelope envelope) noexcept;
  [[nodiscard]] frontend_readiness::DrainResult
  DrainFrontendWitnessForTesting(
      frontend_readiness::BoundaryOwnerToken owner) noexcept;
  [[nodiscard]] FrontendWitnessHookSnapshot
  FrontendWitnessSnapshotForTesting() const noexcept;
  void FailNextPauseReductionForTesting() noexcept;
  void FailNextFrontendReductionForTesting() noexcept;
  void FailNextLoadingReductionForTesting() noexcept;
  // Runs a deterministic test callback while holding production admission.
  // Shutdown must not complete until the callback returns.
  [[nodiscard]] bool RunProducerForTesting(void (*callback)(void *),
                                           void *context) noexcept;
  [[nodiscard]] std::string SerializeTrace() const;
  [[nodiscard]] camera_continuity::Counters
  CameraContinuityCountersForTesting() const noexcept;
  [[nodiscard]] std::size_t CameraContinuityPendingForTesting() const noexcept;

  [[nodiscard]] bool Installed() const noexcept;
  [[nodiscard]] bool CoreCreated() const noexcept;
  [[nodiscard]] std::optional<bool> CachedInFrontend() const noexcept;
  [[nodiscard]] state::Snapshot CurrentSnapshot() const;
  // Returns one snapshot/event view captured under the spine's synchronization
  // point. It is absent only before the boundary has created the core; shutdown
  // does not revoke read access to an existing immutable consumer view.
  [[nodiscard]] std::optional<state::ConsumerRead>
  ReadState(state::EventCursor cursor, std::size_t max_events = 256) const;
  // A positional convenience for attaching at the current event tail. A later
  // ReadState can still report a gap if retention advances in between calls.
  [[nodiscard]] std::optional<state::EventCursor> StateTailCursor() const;
  [[nodiscard]] guest::Admission Enqueue(guest::CommandSubmission submission);
  // The caller supplies only the already-authoritative game root. Package
  // paths and identity are closed over by the fixed descriptor. Rejection
  // returns before queue admission, so no guest attempt is possible.
  [[nodiscard]] SeedAdmission EnqueueRecompUiSeed(
      const std::filesystem::path &launch_game_root,
      thp8_seed_guest::PackageId package =
          thp8_seed_guest::PackageId::RecompUiSeed);
  [[nodiscard]] std::vector<guest::CommandCompletion> TakeCompletions();

  // Public for deterministic unit coverage; dispatcher installation points at
  // Wrapper(), which forwards here.
  void OnFrameBoundary(PPCContext &context, std::uint8_t *base);
  static void Wrapper(PPCContext &context, std::uint8_t *base);
  // Called only after the linked strong override has executed retail.
  static bool DispatchLinked(PPCContext &context, std::uint8_t *base);
  static void ExecuteLinkedPendingSeedAfterRetail(
      std::uint32_t return_address, std::uintptr_t entry_owner,
      std::uintptr_t return_owner, PPCContext &context,
      std::uint8_t *base) noexcept;
  static void ObserveLinkedPauseOptionsCreateAfterRetail(
      std::uintptr_t entry_owner, std::uintptr_t return_owner,
      PPCContext &context, std::uint8_t *base) noexcept;
  static void ObserveLinkedPauseOptionsDestroyAfterRetail(
      std::uintptr_t entry_owner,
      std::uintptr_t return_owner, PPCContext &context,
      std::uint8_t *base) noexcept;
  [[nodiscard]] static std::optional<UiTreeDestroyAdmissionToken>
  CaptureLinkedUiTreeDestroyBeforeRetail(
      std::uint32_t script, std::uintptr_t entry_owner) noexcept;
  static void ObserveLinkedSettingsMenuScriptAfterRetail(
      std::uint32_t script, std::uintptr_t entry_owner,
      std::uintptr_t return_owner, PPCContext &context, std::uint8_t *base,
      bool recursive,
      std::optional<UiTreeDestroyAdmissionToken> destroy_token =
          std::nullopt) noexcept;
  static void ObserveLinkedSettingsMenuEventBeforeRetail(
      std::uint32_t event, std::uint32_t target,
      std::uintptr_t entry_owner) noexcept;
  static void ObserveLinkedSettingsMenuEventAfterRetail(
      std::uint32_t event, std::uint32_t target,
      std::uintptr_t entry_owner, std::uintptr_t return_owner,
      PPCContext &context, std::uint8_t *base) noexcept;
  // Defined and called only by the explicit UI-geometry diagnostic build.
  // Holds a producer lease while the matched live title owner reads metadata.
  static void ReadLinkedSettingsUiForDiagnostic(
      std::uint32_t event, std::uint32_t target,
      std::uintptr_t entry_owner, std::uintptr_t return_owner,
      void (*inspect)(std::uint32_t, std::uint32_t) noexcept) noexcept;
  // The stock controller-preferences serializer remains the sole serializer.
  // This boundary only restores an already-successful title-menu Apply to the
  // retail manager immediately before the original snapshots its eight slots.
  static void RunLinkedControllerPreferencesSerializer(
      ::PPCFunc *original, PPCContext &context, std::uint8_t *base);
  // The retail profile decoder is authoritative only after this intent has
  // crossed a verified, normally returning serializer. Clear that exact older
  // generation only after a later load returns normally.
  static void RunLinkedAuthoritativeControllerPreferencesLoad(
      ::PPCFunc *original, PPCContext &context, std::uint8_t *base);
  static void
  ObserveLinkedPauseSetter(pause::PauseSetterObservation observation) noexcept;
  static void
  ObserveLinkedMovieUpdater(movie::MovieUpdaterObservation observation,
                            movie::BoundaryOwnerToken producer_owner) noexcept;
  static void ObserveLinkedLoadingScreen(
      loading_screen::Observation observation,
      loading_screen::BoundaryOwnerToken producer_owner) noexcept;
  [[nodiscard]] static LevelLaunchProducerLease
  AcquireLinkedLevelLaunchProducer() noexcept;
  static void ObserveLinkedLevelLaunch(
      LevelLaunchProducerLease &lease, level_launch::Observation observation,
      level_launch::BoundaryOwnerToken producer_owner) noexcept;
  [[nodiscard]] static LevelLaunchFollowupProducerLease
  AcquireLinkedLevelLaunchFollowupProducer() noexcept;
  static void ObserveLinkedLevelLaunchFollowup(
      LevelLaunchFollowupProducerLease &lease,
      level_launch_followup::Observation observation,
      level_launch_followup::BoundaryOwnerToken producer_owner) noexcept;
  [[nodiscard]] static LevelLaunchCoreProducerLease
  AcquireLinkedLevelLaunchCoreProducer() noexcept;
  static void ObserveLinkedLevelLaunchCore(
      LevelLaunchCoreProducerLease &lease,
      level_launch_core::Observation observation,
      level_launch_core::BoundaryOwnerToken producer_owner) noexcept;
  [[nodiscard]] static ManagerSlotTransferV56ProducerLease
  AcquireLinkedManagerSlotTransferV56Producer() noexcept;
  [[nodiscard]] static bool ObserveLinkedManagerSlotTransferV56(
      ManagerSlotTransferV56ProducerLease &lease,
      manager_slot_transfer_v56::Observation observation,
      manager_slot_transfer_v56::ProducerToken producer_owner) noexcept;
  static void AccumulateLinkedManagerSlotTransferV56Capture(
      ManagerSlotTransferV56ProducerLease &lease,
      const manager_slot_transfer_v56::CaptureCounters &capture) noexcept;
  [[nodiscard]] static RestartLevelV57ProducerLease
  AcquireLinkedRestartLevelV57Producer() noexcept;
  [[nodiscard]] static bool ObserveLinkedRestartLevelV57(
      RestartLevelV57ProducerLease &lease,
      restart_level_v57::Observation observation,
      restart_level_v57::ProducerToken producer_owner) noexcept;
  static void AccumulateLinkedRestartLevelV57Capture(
      RestartLevelV57ProducerLease &lease,
      const restart_level_v57::CaptureCounters &before,
      const restart_level_v57::CaptureCounters &after,
      std::size_t before_active_depth,
      std::size_t after_active_depth) noexcept;
  [[nodiscard]] static DispatchWindowV73ProducerLease
  AcquireLinkedDispatchWindowV73Producer() noexcept;
  [[nodiscard]] static bool ObserveLinkedDispatchWindowV73(
      DispatchWindowV73ProducerLease &, dispatch_window_v73::Observation,
      dispatch_window_v73::ProducerToken) noexcept;
  static void AccumulateLinkedDispatchWindowV73Capture(
      DispatchWindowV73ProducerLease &,
      const dispatch_window_v73::CaptureCounters &before,
      const dispatch_window_v73::CaptureCounters &after,
      std::size_t before_depth, std::size_t after_depth) noexcept;
  [[nodiscard]] static NotifyBailDoneV58ProducerLease
  AcquireLinkedNotifyBailDoneV58Producer() noexcept;
  [[nodiscard]] static bool ObserveLinkedNotifyBailDoneV58(
      NotifyBailDoneV58ProducerLease &lease,
      notify_bail_done_v58::Observation observation,
      notify_bail_done_v58::ProducerToken producer_owner) noexcept;
  static void AccumulateLinkedNotifyBailDoneV58Capture(
      NotifyBailDoneV58ProducerLease &lease,
      const notify_bail_done_v58::CaptureCounters &before,
      const notify_bail_done_v58::CaptureCounters &after) noexcept;
  [[nodiscard]] static ViewportRegistryMembershipV59ProducerLease
  AcquireLinkedViewportRegistryMembershipV59Producer() noexcept;
  static void ObserveLinkedViewportRegistryMembershipV59Insertion(
      ViewportRegistryMembershipV59ProducerLease &lease,
      viewport_registry_membership_v59::Observation observation,
      viewport_registry_membership_v59::PrivateInsertion insertion,
      viewport_registry_membership_v59::ProducerToken producer) noexcept;
  static void ObserveLinkedViewportRegistryMembershipV59Collector(
      ViewportRegistryMembershipV59ProducerLease &lease,
      std::span<const camera_collector::PrivateRemovalEnvelope> removals,
      viewport_registry_membership_v59::BoundaryOwnerToken producer) noexcept;
  static void ObserveLinkedAllocatorReuseV63Producer(
      ViewportRegistryMembershipV59ProducerLease &lease,
      producer_allocator_capture_v63::ScopeSnapshot capture,
      viewport_registry_membership_v59::Observation observation,
      viewport_registry_membership_v59::PrivateInsertion insertion,
      viewport_registry_membership_v59::ProducerToken producer,
      bool allocator_scope_attempted = true) noexcept;
  static void ObserveLinkedAllocatorReuseV63Collector(
      ViewportRegistryMembershipV59ProducerLease &lease,
      std::span<const camera_collector::PrivateRemovalEnvelope> removals,
      viewport_registry_membership_v59::BoundaryOwnerToken producer) noexcept;
  // Composite wrappers must route legacy and V59 evidence through the same
  // already-admitted lease. Neither helper reacquires the producer gate.
  static void ObserveLinkedCameraRegistryProducerWithV59Lease(
      ViewportRegistryMembershipV59ProducerLease &lease,
      camera_registry_producer::Observation observation,
      std::uint32_t private_owner,
      camera_registry_producer::BoundaryOwnerToken producer_owner) noexcept;
  static void ObserveLinkedCameraCollectorWithV59Lease(
      ViewportRegistryMembershipV59ProducerLease &lease,
      camera_collector::SweepObservation sweep,
      std::span<const camera_collector::PrivateRemovalEnvelope> removals,
      camera_continuity::BoundaryOwner producer_owner) noexcept;
  static void AccumulateLinkedLevelLaunchV55BranchCapture(
      LevelLaunchProducerLease &lease,
      const level_launch_v55_branch::CaptureCounters &before,
      const level_launch_v55_branch::CaptureCounters &after,
      std::size_t before_active_depth,
      std::size_t after_active_depth) noexcept;
  [[nodiscard]] static bool ObserveLinkedLevelLaunchV55Branch(
      LevelLaunchProducerLease &lease,
      level_launch_v55_branch::Observation observation,
      level_launch_v55_branch::ProducerToken producer_owner) noexcept;
  static void ObserveLinkedCameraAssignment(
      camera_assignment::Observation observation,
      camera_assignment::BoundaryOwnerToken producer_owner) noexcept;
  static void ObserveLinkedCameraContinuity(
      camera_lifecycle::Observation observation, std::uint32_t private_owner,
      camera_continuity::CheckedSlot private_pre,
      camera_continuity::CheckedSlot private_post,
      std::uint32_t private_requested,
      camera_continuity::BoundaryOwner producer_owner) noexcept;
  static void ObserveLinkedCameraRegistryProducer(
      camera_registry_producer::Observation observation,
      std::uint32_t private_owner,
      camera_registry_producer::BoundaryOwnerToken producer_owner) noexcept;
  [[nodiscard]] static main_handoff::ReportDisposition
  ObserveLinkedMainHandoffCompleted(
      main_handoff::Evidence evidence) noexcept;
  [[nodiscard]] static main_tail_task_visit::ReportDisposition
  ObserveLinkedMainTailTaskVisitCompleted(
      main_tail_task_visit::Evidence evidence) noexcept;
  [[nodiscard]] static CollectorProducerLease
  AcquireLinkedCameraCollectorProducer() noexcept;
  [[nodiscard]] static FrontendWitnessProducerLease
  AcquireLinkedFrontendWitnessProducer() noexcept;
  [[nodiscard]] static std::uint64_t CaptureLinkedFrontendWitness(
      FrontendWitnessProducerLease &lease,
      const frontend_readiness::CaptureOps &ops, void *guest_context,
      std::uint8_t *base, std::uint32_t link_register,
      std::uint32_t entry_receiver,
      frontend_readiness::ProducerToken private_producer);
  [[nodiscard]] static DispatcherWrapperTransaction
  AcquireLinkedDispatcherWrapperTransaction(std::uint32_t lr) noexcept;
  static void ObserveLinkedCameraCollector(
      CollectorProducerLease &lease,
      camera_collector::SweepObservation sweep,
      std::span<const camera_collector::PrivateRemovalEnvelope> removals,
      camera_continuity::BoundaryOwner producer_owner) noexcept;
  static void ObserveLinkedFrontendWitness(
      FrontendWitnessProducerLease &lease,
      frontend_readiness::WitnessEvidence evidence,
      frontend_readiness::ProducerToken private_producer) noexcept;
  static void ObserveLinkedSkaterRegistry(
      skater::RegistryObservation observation,
      skater::PrivateRegistryEnvelope envelope) noexcept;

private:
  template <typename T>
  struct PreviewRestoreStatus {
    bool required = false;
    std::optional<T> target;
    bool physical_confirmed = false;
    bool reconciled = false;
    bool mutation_restore_required = false;
    std::optional<T> mutation_observed;

    [[nodiscard]] bool handled() const noexcept {
      return physical_confirmed && reconciled;
    }

    [[nodiscard]] bool failed() const noexcept {
      return required && !handled();
    }
  };
  struct CurrentRunRestoreOutcome {
    PreviewRestoreStatus<bool> rumble{};
    PreviewRestoreStatus<double> output_gain{};
    PreviewRestoreStatus<bool> subtitles{};
    PreviewRestoreStatus<bool> trick_string{};
    PreviewRestoreStatus<int> brightness{};
  };

  static constexpr std::size_t kCameraContinuityPrebindCapacity = 16;
  struct CameraContinuityPrebindObservation {
    camera_registry_producer::Observation observation{};
    std::uint32_t private_owner = 0;
    camera_registry_producer::BoundaryOwnerToken producer_owner = 0;
  };
  struct Core;
  void EnsureCore(state::WriterToken writer_token);
  void ExecutePendingSeedAfterRetail(std::uint32_t return_address,
                                     std::uintptr_t entry_owner,
                                     std::uintptr_t return_owner,
                                     PPCContext &context,
                                     std::uint8_t *base) noexcept;
  void ExecutePendingSeedRegistration(
      frontend_readiness::WitnessEvidence evidence,
      frontend_readiness::ProducerToken producer, PPCContext &context,
      std::uint8_t *base) noexcept;
  void ObservePauseOptionsCreate(
      std::uintptr_t entry_owner, std::uintptr_t return_owner,
      PPCContext &context, std::uint8_t *base) noexcept;
  void ObservePauseOptionsDestroy(
      std::uintptr_t entry_owner, std::uintptr_t return_owner,
      PPCContext &context, std::uint8_t *base) noexcept;
  void PublishTrackedUiTreeCreate(std::uint32_t script,
                                  std::uintptr_t owner) noexcept;
  void PublishTrackedUiTreeDestroy(
      std::uint32_t script, std::uintptr_t owner,
      const UiTreeDestroyAdmissionToken &token) noexcept;
  [[nodiscard]] CurrentRunRestoreOutcome RestoreCurrentRunPreviews(
      const thps::SettingsMenuView &current, PPCContext &context,
      std::uint8_t *base) noexcept;
  [[nodiscard]] thps::SettingsMenuView ReconcileCurrentRunRestores(
      thps::SettingsMenuView current,
      CurrentRunRestoreOutcome &outcome) noexcept;
  void PresentCurrentRunRestoreFailures(
      const CurrentRunRestoreOutcome &outcome, PPCContext &context,
      std::uint8_t *base) noexcept;
  [[nodiscard]] std::optional<std::uint64_t>
  ReassertCommittedRumbleBeforeSerializer(
      PPCContext &context, std::uint8_t *base) noexcept;
  void MarkCommittedRumbleSerializedAfterSerializer(
      std::optional<std::uint64_t> reasserted_generation) noexcept;
  [[nodiscard]] std::optional<std::uint64_t>
  CaptureCommittedRumbleGenerationBeforeAuthoritativeLoad() const noexcept;
  void ClearCommittedRumbleAfterAuthoritativeLoad(
      std::optional<std::uint64_t> captured_generation) noexcept;
  [[nodiscard]] bool PresentOpenProfilesAvailability(
      bool available, PPCContext &context, std::uint8_t *base) noexcept;
  [[nodiscard]] std::optional<bool>
  SamplePredicate(PPCContext &context, std::uint8_t *base,
                  std::optional<trace::FrontendUnavailableReason> *unavailable);
  [[nodiscard]] std::optional<bool>
  SamplePause(std::uint8_t *base,
              std::optional<trace::PauseUnavailableReason> *unavailable);
  [[nodiscard]] state::FrontendReadResult
  SampleFrontendMap(std::uint8_t *base) const;
  void ProjectFrontendMap(
      const std::optional<trace::BoundaryTicket> &trace_boundary,
      const state::FrontendReadResult &sample,
      state::WriterToken writer) noexcept;
  void MaybeEmitTrace(bool force = false) noexcept;
  void RefreshDispatcherWrapperTraceSnapshotLocked() const noexcept;
  void OnFrameBoundaryWithOwner(PPCContext &context, std::uint8_t *base,
                                pause::BoundaryOwnerToken owner,
                                bool proven_owner,
                                bool gate_already_held = false,
                                bool original_already_called = false);
  void DrainPauseIngress(
      const std::optional<trace::BoundaryTicket> &trace_boundary,
      pause::BoundaryOwnerToken owner, bool project, std::optional<bool> paused,
      std::optional<trace::PauseUnavailableReason> pause_unavailable,
      state::WriterToken writer) noexcept;
  void
  DrainMovieIngress(const std::optional<trace::BoundaryTicket> &trace_boundary,
                    movie::BoundaryOwnerToken owner) noexcept;
  void DrainLoadingScreenIngress(
      const std::optional<trace::BoundaryTicket> &trace_boundary,
      loading_screen::BoundaryOwnerToken owner) noexcept;
  void DrainLevelLaunchIngress(level_launch::BoundaryOwnerToken owner) noexcept;
  void DrainLevelLaunchFollowupIngress(
      level_launch_followup::BoundaryOwnerToken owner) noexcept;
  void DrainLevelLaunchCoreIngress(
      level_launch_core::BoundaryOwnerToken owner) noexcept;
  void DrainLevelLaunchV55BranchIngress(
      level_launch_v55_branch::ProducerToken owner) noexcept;
  void DrainManagerSlotTransferV56Ingress(
      manager_slot_transfer_v56::ProducerToken owner) noexcept;
  void DrainRestartLevelV57Ingress(
      restart_level_v57::ProducerToken owner) noexcept;
  void DrainDispatchWindowV73Ingress(
      dispatch_window_v73::ProducerToken owner) noexcept;
  void DrainNotifyBailDoneV58Ingress(
      notify_bail_done_v58::ProducerToken owner) noexcept;
  void DrainViewportRegistryMembershipV59Ingress(
      viewport_registry_membership_v59::BoundaryOwnerToken owner) noexcept;
  void DrainCameraAssignmentIngress(
      const std::optional<trace::BoundaryTicket> &trace_boundary,
      camera_assignment::BoundaryOwnerToken owner) noexcept;
  void DrainCameraContinuityIngress(
      const std::optional<trace::BoundaryTicket> &trace_boundary,
      camera_continuity::BoundaryOwner owner) noexcept;
  void DrainMainHandoffIngress(
      const std::optional<trace::BoundaryTicket> &trace_boundary,
      main_handoff::DrainOwnerToken owner) noexcept;
  void DrainMainTailTaskVisitIngress(
      const std::optional<trace::BoundaryTicket> &trace_boundary,
      main_tail_task_visit::DrainOwnerToken owner) noexcept;
  void
  DrainSkaterIngress(const std::optional<trace::BoundaryTicket> &trace_boundary,
                     skater::BoundaryOwnerToken owner) noexcept;
  [[nodiscard]] frontend_readiness::DrainResult
  DrainFrontendWitnessIngress(
      frontend_readiness::BoundaryOwnerToken owner) noexcept;
  [[nodiscard]] guest::OwnerBindStatus
  ObserveBoundaryOwner(std::uintptr_t identity) noexcept;
  void GuestThreadExitedIdentity(
      std::uintptr_t identity,
      const trace::ThreadObservation &observation) noexcept;
  void PublishTerminal(
      const trace::ThreadObservation *exit_observation) noexcept;
  void ObservePublicationRequested(
      trace::ShutdownLifecycleActor actor,
      trace::ShutdownOwnerRelation owner_relation =
          trace::ShutdownOwnerRelation::NotApplicable) noexcept;

  FunctionTableOps table_;
  PredicateCall predicate_call_ = nullptr;
  void *predicate_context_ = nullptr;
  std::optional<trace::TraceIdentity> trace_identity_;
  TraceSink trace_sink_ = nullptr;
  void *trace_sink_context_ = nullptr;
  TerminalSinkReturnedObserver terminal_sink_returned_observer_ = nullptr;
  void *terminal_sink_returned_context_ = nullptr;
  std::uint64_t traced_boundaries_ = 0;
  bool sample_predicate_ = true;
  state::PauseGuestReadCallback pause_read_ = nullptr;
  void *pause_read_context_ = nullptr;
  state::GuestReadCallback frontend_read_ = nullptr;
  void *frontend_read_context_ = nullptr;
  GuestPredicateCall guest_predicate_call_ = nullptr;
  void *guest_predicate_context_ = nullptr;
  GuestPackageCall guest_package_call_ = nullptr;
  void *guest_package_context_ = nullptr;
  SettingsMenuCallbacks settings_menu_{};
  GuestScriptCall guest_script_call_ = nullptr;
  void *guest_script_context_ = nullptr;
  GuestRumbleCall guest_rumble_call_ = nullptr;
  void *guest_rumble_context_ = nullptr;
  HostOutputGainCall host_output_gain_call_ = nullptr;
  void *host_output_gain_context_ = nullptr;
  GuestSubtitlesCall guest_subtitles_call_ = nullptr;
  void *guest_subtitles_context_ = nullptr;
  GuestTrickStringCall guest_trick_string_call_ = nullptr;
  void *guest_trick_string_context_ = nullptr;
  GuestBrightnessCall guest_brightness_call_ = nullptr;
  void *guest_brightness_context_ = nullptr;
  LevelLaunchTraceCallbacks level_launch_trace_{};
  LevelLaunchFollowupTraceCallbacks level_launch_followup_trace_{};
  LevelLaunchCoreTraceCallbacks level_launch_core_trace_{};
  ::PPCFunc *original_ = nullptr;
  ::PPCFunc *predicate_ = nullptr;
  std::uint32_t linked_indirect_address_ = 0;
  ::PPCFunc *linked_indirect_original_ = nullptr;
  ::PPCFunc *linked_indirect_wrapper_ = nullptr;
  bool linked_indirect_installed_ = false;
  bool linked_mode_ = false;
  std::atomic<bool> installed_{false};
  enum class ShutdownState : std::uint8_t { Running, Closing, Closed };
  std::atomic<ShutdownState> shutdown_state_{ShutdownState::Running};
  ProducerGate producer_gate_;
  mutable std::mutex dispatcher_wrapper_counters_mutex_;
  trace::DispatcherWrapperSnapshot dispatcher_wrapper_counters_{};
  mutable std::mutex shutdown_mutex_;
  std::condition_variable shutdown_cv_;
  std::atomic<bool> publication_requested_observed_{false};
  std::atomic<bool> terminal_emitted_{false};
  std::atomic<std::uintptr_t> boundary_owner_{0};
  std::atomic<int> cached_frontend_{-1};
  mutable std::mutex frontend_witness_ingress_mutex_;
  struct FrontendWitnessPrebindEnvelope {
    frontend_readiness::WitnessEvidence evidence{};
    frontend_readiness::ProducerToken private_producer = 0;
  };
  std::optional<frontend_readiness::WitnessIngress>
      frontend_witness_ingress_;
  frontend_readiness::WitnessCapture frontend_witness_capture_;
  std::optional<FrontendWitnessPrebindEnvelope> frontend_witness_prebind_;
  FrontendWitnessHookSnapshot::PrebindCounters
      frontend_witness_prebind_counters_{};
  std::optional<frontend_readiness::DrainedWitness> frontend_witness_winner_;
  frontend_readiness::DrainStatus frontend_witness_last_drain_ =
      frontend_readiness::DrainStatus::Empty;
  FrontendWitnessHookSnapshot frontend_witness_terminal_snapshot_{};
  pause::PauseTransitionIngress pause_ingress_;
  movie::MovieTransitionIngress movie_ingress_;
  mutable std::mutex loading_screen_ingress_mutex_;
  std::optional<loading_screen::TransitionIngress> loading_screen_ingress_;
  loading_screen::PrebindFifo loading_screen_prebind_;
  loading_screen::BoundaryNormalizer loading_screen_normalizer_;
  mutable std::mutex level_launch_ingress_mutex_;
  std::optional<level_launch::Ingress> level_launch_ingress_;
  level_launch::PrebindFifo level_launch_prebind_;
  level_launch::CaptureCounters level_launch_capture_counters_;
  LevelLaunchTerminalSnapshot level_launch_terminal_snapshot_{};
  mutable std::mutex level_launch_followup_ingress_mutex_;
  std::optional<level_launch_followup::Ingress>
      level_launch_followup_ingress_;
  level_launch_followup::PrebindFifo level_launch_followup_prebind_;
  level_launch_followup::CaptureCounters level_launch_followup_capture_counters_;
  LevelLaunchFollowupTerminalSnapshot
      level_launch_followup_terminal_snapshot_{};
  mutable std::mutex level_launch_core_ingress_mutex_;
  std::optional<level_launch_core::Ingress> level_launch_core_ingress_;
  level_launch_core::PrebindFifo level_launch_core_prebind_;
  level_launch_core::CaptureCounters level_launch_core_capture_counters_;
  LevelLaunchCoreTerminalSnapshot level_launch_core_terminal_snapshot_{};
  mutable std::mutex level_launch_v55_branch_ingress_mutex_;
  std::optional<level_launch_v55_branch::Ingress>
      level_launch_v55_branch_ingress_;
  level_launch_v55_branch::PrebindFifo level_launch_v55_branch_prebind_;
  level_launch_v55_branch::CaptureCounters
      level_launch_v55_branch_capture_counters_{};
  std::size_t level_launch_v55_branch_capture_active_depth_ = 0;
  LevelLaunchV55BranchTerminalSnapshot
      level_launch_v55_branch_terminal_snapshot_{};
  mutable std::mutex manager_slot_transfer_v56_ingress_mutex_;
  std::optional<manager_slot_transfer_v56::Ingress>
      manager_slot_transfer_v56_ingress_;
  manager_slot_transfer_v56::PrebindFifo manager_slot_transfer_v56_prebind_;
  manager_slot_transfer_v56::CaptureCounters
      manager_slot_transfer_v56_capture_counters_{};
  ManagerSlotTransferV56TerminalSnapshot
      manager_slot_transfer_v56_terminal_snapshot_{};
  mutable std::mutex restart_level_v57_ingress_mutex_;
  std::optional<restart_level_v57::Ingress> restart_level_v57_ingress_;
  restart_level_v57::PrebindFifo restart_level_v57_prebind_;
  restart_level_v57::CaptureCounters restart_level_v57_capture_counters_{};
  std::size_t restart_level_v57_capture_active_depth_ = 0;
  RestartLevelV57TerminalSnapshot restart_level_v57_terminal_snapshot_{};
  mutable std::mutex dispatch_window_v73_ingress_mutex_;
  std::optional<dispatch_window_v73::Ingress> dispatch_window_v73_ingress_;
  dispatch_window_v73::PrebindFifo dispatch_window_v73_prebind_;
  dispatch_window_v73::CaptureCounters dispatch_window_v73_capture_counters_{};
  std::size_t dispatch_window_v73_capture_active_depth_ = 0;
  DispatchWindowV73TerminalSnapshot dispatch_window_v73_terminal_snapshot_{};
  mutable std::mutex notify_bail_done_v58_ingress_mutex_;
  std::optional<notify_bail_done_v58::Ingress> notify_bail_done_v58_ingress_;
  notify_bail_done_v58::PrebindFifo notify_bail_done_v58_prebind_;
  notify_bail_done_v58::CaptureCounters
      notify_bail_done_v58_capture_counters_{};
  NotifyBailDoneV58TerminalSnapshot notify_bail_done_v58_terminal_snapshot_{};
  mutable std::mutex viewport_registry_membership_v59_ingress_mutex_;
  std::optional<viewport_registry_membership_v59::Ingress>
      viewport_registry_membership_v59_ingress_;
  viewport_registry_membership_v59::Prebind
      viewport_registry_membership_v59_prebind_;
  trace::ViewportRegistryMembershipV59BridgeCounters
      viewport_registry_membership_v59_bridge_counters_{};
  static constexpr std::size_t
      kViewportRegistryMembershipV59PretraceCapacity = 256;
  std::array<viewport_registry_membership_v59::Observation,
             kViewportRegistryMembershipV59PretraceCapacity>
      viewport_registry_membership_v59_pretrace_{};
  std::size_t viewport_registry_membership_v59_pretrace_size_ = 0;
  ViewportRegistryMembershipV59TerminalSnapshot
      viewport_registry_membership_v59_terminal_snapshot_{};
  std::optional<allocator_reuse_sidecar_v63::Sidecar>
      allocator_reuse_v63_sidecar_;
  AllocatorReuseV63BridgeCounters allocator_reuse_v63_bridge_counters_{};
  AllocatorReuseV63TerminalSnapshot allocator_reuse_v63_terminal_snapshot_{};
  mutable std::mutex camera_assignment_ingress_mutex_;
  std::optional<camera_assignment::AssignmentIngress>
      camera_assignment_ingress_;
  std::atomic<std::uint64_t> camera_assignment_unbound_owner_rejections_{0};
  std::atomic<std::uint64_t> camera_assignment_correlation_losses_{0};
  mutable std::mutex camera_continuity_ingress_mutex_;
  std::optional<camera_continuity::Ingress> camera_continuity_ingress_;
  std::atomic<std::uint64_t> camera_continuity_unbound_owner_rejections_{0};
  std::array<CameraContinuityPrebindObservation,
             kCameraContinuityPrebindCapacity>
      camera_continuity_prebind_{};
  std::size_t camera_continuity_prebind_size_ = 0;
  camera_continuity::PrebindBufferCounters
      camera_continuity_prebind_counters_{};
  camera_continuity::Counters camera_continuity_terminal_counters_{};
  std::uint64_t camera_continuity_terminal_pending_ = 0;
  mutable std::mutex main_handoff_ingress_mutex_;
  main_handoff::CaptureIngress main_handoff_ingress_;
  main_handoff::EpochOpenStatus main_handoff_epoch_open_status_ =
      main_handoff::EpochOpenStatus::Busy;
  bool main_handoff_epoch_owned_ = false;
  main_handoff::CaptureCounters main_handoff_capture_baseline_{};
  main_handoff::CaptureCounters main_handoff_terminal_capture_delta_{};
  main_handoff::Counters main_handoff_terminal_counters_{};
  std::size_t main_handoff_terminal_pending_ = 0;
  mutable std::mutex main_tail_task_visit_ingress_mutex_;
  main_tail_task_visit::Ingress main_tail_task_visit_ingress_;
  main_tail_task_visit::EpochOpenStatus main_tail_task_visit_epoch_open_status_ =
      main_tail_task_visit::EpochOpenStatus::Busy;
  bool main_tail_task_visit_epoch_owned_ = false;
  main_tail_task_visit::Counters main_tail_task_visit_capture_baseline_{};
  main_tail_task_visit::Counters main_tail_task_visit_terminal_capture_delta_{};
  main_tail_task_visit::IngressCounters
      main_tail_task_visit_terminal_counters_{};
  mutable std::mutex skater_ingress_mutex_;
  std::optional<skater::SkaterLifetimeIngress> skater_ingress_;
  std::atomic<std::uint64_t> skater_unbound_owner_rejections_{0};
  mutable std::mutex core_mutex_;
  std::unique_ptr<Core> core_;
  bool seed_request_pending_ = false;
  bool seed_request_consumed_ = false;
  std::filesystem::path seed_request_game_root_;
  thp8_seed_guest::PackageId seed_request_package_ =
      thp8_seed_guest::PackageId::RecompUiSeed;
  bool seed_registration_pending_ = false;
  bool seed_registration_consumed_ = false;
  bool pause_options_extension_enabled_ = false;
  bool pause_options_instance_open_ = false;
  std::mutex seed_completion_mutex_;
  std::vector<guest::CommandCompletion> seed_completions_;
  mutable std::mutex settings_menu_mutex_;
  SettingsMenuBridgeSnapshot settings_menu_snapshot_{};
  // Set only by a successful Apply of a changed, verified current-run rumble
  // preview. It deliberately outlives the authored menu while stock Options
  // navigates to SAVE GAME. A verified serializer pass marks its generation as
  // serialized; only a later authoritative retail load may retire that same
  // unchanged generation.
  std::optional<bool> committed_rumble_intent_;
  std::uint64_t committed_rumble_generation_ = 0;
  std::optional<std::uint64_t> serialized_rumble_generation_;
  bool suppress_next_settings_back_ = false;
};

} // namespace thps8::hooks

namespace thps8::hooks {
[[nodiscard]] InstallStatus
InstallLinkedTitleStateOverride(TitleStateHooks &hooks,
                                bool install_diagnostic_dispatcher);
[[nodiscard]] std::optional<bool> CallLinkedGuestPredicate(
    void *context, const guest::QueryPredicate &query,
    const guest::GuestExecutionFrame &frame);
[[nodiscard]] std::optional<thp8_seed_guest::Receipt>
CallLinkedRecompUiSeed(void *context, thp8_seed_guest::PackageId package,
                       const guest::GuestExecutionFrame &frame);
[[nodiscard]] bool CallLinkedGuestScript(
    void *context, std::uint32_t script,
    const guest::GuestExecutionFrame &frame);
[[nodiscard]] bool CallLinkedGuestOutputText(
    void *context, std::string_view label,
    const guest::GuestExecutionFrame &frame);
[[nodiscard]] std::optional<bool> CallLinkedGuestRumble(
    void *context, std::optional<bool> desired,
    const guest::GuestExecutionFrame &frame);
[[nodiscard]] std::optional<float> CallLinkedHostOutputGain(
    void *context, std::optional<float> desired,
    const guest::GuestExecutionFrame &frame);
[[nodiscard]] std::optional<bool> CallLinkedGuestSubtitles(
    void *context, GuestSubtitlesRequest request,
    const guest::GuestExecutionFrame &frame);
[[nodiscard]] std::optional<bool> CallLinkedGuestTrickString(
    void *context, GuestTrickStringRequest request,
    const guest::GuestExecutionFrame &frame);
[[nodiscard]] GuestBrightnessResult CallLinkedGuestBrightness(
    void *context, GuestBrightnessRequest request,
    const guest::GuestExecutionFrame &frame);
// Copies and validates the registered cvar metadata before querying so a
// missing or non-Boolean flag cannot masquerade as the Boolean default.
[[nodiscard]] std::optional<bool> ReadLinkedHostOutputFit();
}
