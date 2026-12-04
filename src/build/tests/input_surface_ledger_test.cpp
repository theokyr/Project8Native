#include "input_surface_ledger.h"

#include <array>
#include <cstdlib>
#include <iostream>

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      std::cerr << "CHECK failed at " << __FILE__ << ':' << __LINE__ << ": " \
                << #condition << '\n';                                         \
      std::abort();                                                            \
    }                                                                          \
  } while (false)

using namespace thps8::input;

constexpr InputRecord E(std::uint32_t event, std::uint32_t target,
                        ActionId action, SurfaceContext context,
                        SurfacePhase phase, Widget widget, Command command,
                        std::uint32_t script) {
  return {event, target, action, context, phase, widget, command, script};
}

constexpr std::array<InputRecord, 35> kExpected{
    E(kPadLeftEvent, kPerformanceRow, kMenuDecrementAction,
      SurfaceContext::Graphics, SurfacePhase::Editing, Widget::Performance,
      Command::TogglePerformance, 0x1C471FEC),
    E(kPadRightEvent, kPerformanceRow, kMenuIncrementAction,
      SurfaceContext::Graphics, SurfacePhase::Editing, Widget::Performance,
      Command::TogglePerformance, 0x1C471FEC),
    E(kPadLeftEvent, kWindowSizeRow, kMenuDecrementAction,
      SurfaceContext::Display, SurfacePhase::Editing, Widget::WindowSize,
      Command::CycleWindowSize, 0x6008670E),
    E(kPadRightEvent, kWindowSizeRow, kMenuIncrementAction,
      SurfaceContext::Display, SurfacePhase::Editing, Widget::WindowSize,
      Command::CycleWindowSize, 0x6008670E),
    E(kPadLeftEvent, kMonitorRow, kMenuDecrementAction,
      SurfaceContext::Display, SurfacePhase::Editing, Widget::Monitor,
      Command::CycleMonitor, 0x75687C48),
    E(kPadRightEvent, kMonitorRow, kMenuIncrementAction,
      SurfaceContext::Display, SurfacePhase::Editing, Widget::Monitor,
      Command::CycleMonitor, 0x75687C48),
    E(kPadLeftEvent, kModeRow, kMenuDecrementAction, SurfaceContext::Display,
      SurfacePhase::Editing, Widget::DisplayMode, Command::CycleFullscreen,
      0x512BDB2A),
    E(kPadRightEvent, kModeRow, kMenuIncrementAction, SurfaceContext::Display,
      SurfacePhase::Editing, Widget::DisplayMode, Command::CycleFullscreen,
      0x512BDB2A),
    E(kPadLeftEvent, kOutputFitRow, kMenuDecrementAction,
      SurfaceContext::Display, SurfacePhase::Editing, Widget::OutputFit,
      Command::CycleOutputFit, 0xA036290C),
    E(kPadRightEvent, kOutputFitRow, kMenuIncrementAction,
      SurfaceContext::Display, SurfacePhase::Editing, Widget::OutputFit,
      Command::CycleOutputFit, 0xA036290C),
    E(kPadLeftEvent, kBrightnessRow, kMenuDecrementAction,
      SurfaceContext::Display, SurfacePhase::Editing, Widget::Brightness,
      Command::DecrementBrightness, 0xDF1E2CF0),
    E(kPadRightEvent, kBrightnessRow, kMenuIncrementAction,
      SurfaceContext::Display, SurfacePhase::Editing, Widget::Brightness,
      Command::IncrementBrightness, 0x733BD7F1),
    E(kPadLeftEvent, kTrickStringRow, kMenuDecrementAction,
      SurfaceContext::Display, SurfacePhase::Editing, Widget::TrickString,
      Command::ToggleTrickString, 0x58606F2F),
    E(kPadRightEvent, kTrickStringRow, kMenuIncrementAction,
      SurfaceContext::Display, SurfacePhase::Editing, Widget::TrickString,
      Command::ToggleTrickString, 0x58606F2F),
    E(kPadLeftEvent, kSubtitlesRow, kMenuDecrementAction,
      SurfaceContext::Display, SurfacePhase::Editing, Widget::Subtitles,
      Command::ToggleSubtitles, 0xBC652449),
    E(kPadRightEvent, kSubtitlesRow, kMenuIncrementAction,
      SurfaceContext::Display, SurfacePhase::Editing, Widget::Subtitles,
      Command::ToggleSubtitles, 0xBC652449),
    E(kPadLeftEvent, kRumbleRow, kMenuDecrementAction, SurfaceContext::Controls,
      SurfacePhase::Editing, Widget::Rumble, Command::ToggleRumble, 0x3793C1FC),
    E(kPadRightEvent, kRumbleRow, kMenuIncrementAction,
      SurfaceContext::Controls, SurfacePhase::Editing, Widget::Rumble,
      Command::ToggleRumble, 0x3793C1FC),
    E(kPadLeftEvent, kOutputVolumeRow, kMenuDecrementAction,
      SurfaceContext::Audio, SurfacePhase::Editing, Widget::OutputVolume,
      Command::DecrementOutputVolume, 0x294B5512),
    E(kPadRightEvent, kOutputVolumeRow, kMenuIncrementAction,
      SurfaceContext::Audio, SurfacePhase::Editing, Widget::OutputVolume,
      Command::IncrementOutputVolume, 0x32E6D633),
    E(kPadChooseEvent, kSystemTarget, kMenuConfirmAction,
      SurfaceContext::Profiles, SurfacePhase::Editing, Widget::OpenProfiles,
      Command::OpenProfiles, 0xD68DB9FE),
    E(kPadBackEvent, kSettingsAnchor, kMenuCancelAction,
      SurfaceContext::SettingsRoot, SurfacePhase::Editing, Widget::SettingsBack,
      Command::RequestBack, 0x70492CA4),
    E(kPadBackEvent, kSettingsVerticalMenu, kMenuCancelAction,
      SurfaceContext::SettingsRoot, SurfacePhase::Editing, Widget::SettingsBack,
      Command::RequestBack, 0x70492CA4),
    E(kPadBackEvent, kDialogVerticalMenu, kMenuCancelAction,
      SurfaceContext::BackChoice, SurfacePhase::AwaitingBackChoice,
      Widget::DialogBack, Command::Continue, 0x99621A2F),
    E(kPadChooseEvent, kApplyButton, kMenuConfirmAction,
      SurfaceContext::BackChoice, SurfacePhase::AwaitingBackChoice,
      Widget::Apply, Command::Apply, 0x20095D99),
    E(kPadChooseEvent, kDiscardButton, kMenuConfirmAction,
      SurfaceContext::BackChoice, SurfacePhase::AwaitingBackChoice,
      Widget::Discard, Command::Discard, 0xD6958A37),
    E(kPadChooseEvent, kRestartNowButton, kMenuConfirmAction,
      SurfaceContext::RestartChoice, SurfacePhase::AwaitingRestartChoice,
      Widget::RestartNow, Command::RestartNow, 0x4A2F5675),
    E(kPadChooseEvent, kDiscardButton, kMenuConfirmAction,
      SurfaceContext::RestartChoice, SurfacePhase::AwaitingRestartChoice,
      Widget::RestartLater, Command::RestartLater, 0xEE9826A5),
    E(kPadChooseEvent, kRestartReviewButton, kMenuConfirmAction,
      SurfaceContext::RestartChoice, SurfacePhase::AwaitingRestartChoice,
      Widget::RestartReview, Command::RestartReview, 0x02FF5B8C),
    E(kPadBackEvent, kDialogVerticalMenu, kMenuCancelAction,
      SurfaceContext::RestartReview, SurfacePhase::ReviewingRestart,
      Widget::RestartReviewBack, Command::RestartReviewBack, 0x127DC56E),
    E(kPadChooseEvent, kRestartReviewBackButton, kMenuConfirmAction,
      SurfaceContext::RestartReview, SurfacePhase::ReviewingRestart,
      Widget::RestartReviewBack, Command::RestartReviewBack, 0x127DC56E),
    E(kPadBackEvent, kDialogVerticalMenu, kMenuCancelAction,
      SurfaceContext::ApplyRecovery, SurfacePhase::AwaitingApplyRecovery,
      Widget::RecoveryContinue, Command::ApplyRecoveryContinue, 0x71E4185D),
    E(kPadChooseEvent, kRevisionConflictContinueButton, kMenuConfirmAction,
      SurfaceContext::ApplyRecovery, SurfacePhase::AwaitingApplyRecovery,
      Widget::RecoveryContinue, Command::ApplyRecoveryContinue, 0x71E4185D),
    E(kPadChooseEvent, kSaveFailedContinueButton, kMenuConfirmAction,
      SurfaceContext::ApplyRecovery, SurfacePhase::AwaitingApplyRecovery,
      Widget::RecoveryContinue, Command::ApplyRecoveryContinue, 0x71E4185D),
    E(kPadChooseEvent, kDurabilityUncertainContinueButton, kMenuConfirmAction,
      SurfaceContext::ApplyRecovery, SurfacePhase::AwaitingApplyRecovery,
      Widget::RecoveryContinue, Command::ApplyRecoveryContinue, 0x71E4185D),
};

constexpr RecoveryKind RecoveryFor(const InputRecord& record) {
  if (record.target_qbkey == kRevisionConflictContinueButton)
    return RecoveryKind::RevisionConflict;
  if (record.target_qbkey == kSaveFailedContinueButton)
    return RecoveryKind::SaveFailed;
  if (record.target_qbkey == kDurabilityUncertainContinueButton)
    return RecoveryKind::DurabilityUncertain;
  return RecoveryKind::None;
}

constexpr bool ProfilesActiveFor(const InputRecord& record) {
  return record.context == SurfaceContext::Profiles;
}

constexpr std::uint64_t IdentityFor(const InputRecord& record) {
  if (record.phase != SurfacePhase::Editing)
    return kSettingsMenuState;
  for (const auto& ui_tree : kTrackedUiTreeStates) {
    if (ui_tree.input_context && *ui_tree.input_context == record.context)
      return ui_tree.state_qbkey;
  }
  return 0;
}

void TestStableActionCatalog() {
  CHECK(kInputSurfaceActionCatalogVersion == 1);
  CHECK(kMenuDecrementAction.value == 0x00010001);
  CHECK(kMenuIncrementAction.value == 0x00010002);
  CHECK(kMenuCancelAction.value == 0x00010003);
  CHECK(kMenuConfirmAction.value == 0x00010004);
}

void TestTrackedUiTreeMappingIsExactAndPointerFree() {
  constexpr std::array<UiTreeStateRecord, 8> kExpectedUiTrees{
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
  CHECK(kTrackedUiTreeStates == kExpectedUiTrees);
  for (const auto& expected : kExpectedUiTrees) {
    CHECK(ResolveTrackedUiTreeCreate(expected.create_script_qbkey) == expected);
    CHECK(ResolveTrackedUiTreeDestroy(expected.destroy_script_qbkey) ==
          expected);
    CHECK(ResolveSettingsInputContext(expected.state_qbkey) ==
          expected.input_context);
  }
  for (std::size_t left = 0; left < kExpectedUiTrees.size(); ++left) {
    const auto& lhs = kExpectedUiTrees[left];
    CHECK(lhs.create_script_qbkey != lhs.destroy_script_qbkey);
    for (std::size_t right = 0; right < kExpectedUiTrees.size(); ++right) {
      const auto& rhs = kExpectedUiTrees[right];
      CHECK(lhs.create_script_qbkey != rhs.destroy_script_qbkey);
      if (left == right)
        continue;
      CHECK(lhs.create_script_qbkey != rhs.create_script_qbkey);
      CHECK(lhs.destroy_script_qbkey != rhs.destroy_script_qbkey);
      CHECK(lhs.state_qbkey != rhs.state_qbkey);
    }
  }
  CHECK(!ResolveTrackedUiTreeCreate(0xDEADBEEF));
  CHECK(!ResolveTrackedUiTreeDestroy(0xDEADBEEF));
  CHECK(!ResolveSettingsInputContext(0xDEADBEEF));
}

void TestCatalogAndResolverAreExhaustive() {
  const auto actual = SettingsInputRecords();
  CHECK(actual.size() == kExpected.size());
  for (std::size_t i = 0; i < kExpected.size(); ++i) {
    CHECK(actual[i] == kExpected[i]);
    CHECK(IsProvenSettingsInputCandidate(
        kExpected[i].event_qbkey, kExpected[i].target_qbkey));
    const auto resolved = ResolveSettingsInput(
        kExpected[i].event_qbkey, kExpected[i].target_qbkey,
        {kExpected[i].phase, RecoveryFor(kExpected[i]),
         ProfilesActiveFor(kExpected[i]), IdentityFor(kExpected[i])});
    CHECK(resolved && *resolved == kExpected[i]);
  }
}

void TestEveryWrongPhaseAndRecoveryFailsClosed() {
  constexpr std::array kPhases{
      SurfacePhase::Editing, SurfacePhase::AwaitingBackChoice,
      SurfacePhase::AwaitingApplyRecovery,
      SurfacePhase::AwaitingRestartChoice, SurfacePhase::ReviewingRestart};
  for (const auto& expected : kExpected) {
    for (const auto phase : kPhases) {
      bool tuple_exists_in_phase = false;
      for (const auto& candidate : kExpected) {
        tuple_exists_in_phase |= candidate.event_qbkey == expected.event_qbkey &&
                                 candidate.target_qbkey == expected.target_qbkey &&
                                 candidate.phase == phase;
      }
      const auto resolved = ResolveSettingsInput(
          expected.event_qbkey, expected.target_qbkey,
          {phase, RecoveryFor(expected), ProfilesActiveFor(expected),
           IdentityFor(expected)});
      CHECK(resolved.has_value() == tuple_exists_in_phase);
    }
  }

  constexpr std::array kRecoveryKinds{
      RecoveryKind::None, RecoveryKind::RevisionConflict,
      RecoveryKind::SaveFailed, RecoveryKind::DurabilityUncertain};
  constexpr std::array kRecoveryButtons{
      kRevisionConflictContinueButton, kSaveFailedContinueButton,
      kDurabilityUncertainContinueButton};
  for (std::size_t button = 0; button < kRecoveryButtons.size(); ++button) {
    for (std::size_t kind = 0; kind < kRecoveryKinds.size(); ++kind) {
      const auto resolved = ResolveSettingsInput(
          kPadChooseEvent, kRecoveryButtons[button],
          {SurfacePhase::AwaitingApplyRecovery, kRecoveryKinds[kind], false,
           kSettingsMenuState});
      CHECK(resolved.has_value() == (kind == button + 1));
    }
  }
}

void TestModalPhasesSuppressStaleEditingInputs() {
  constexpr std::array kModalPhases{
      SurfacePhase::AwaitingBackChoice, SurfacePhase::AwaitingApplyRecovery,
      SurfacePhase::AwaitingRestartChoice, SurfacePhase::ReviewingRestart};
  // Intentional: once a modal owns the input surface, delayed row/root events
  // from the Editing phase must not mutate the retained settings draft.
  for (const auto& editing : kExpected) {
    if (editing.phase != SurfacePhase::Editing)
      continue;
    for (const auto modal : kModalPhases) {
      CHECK(!ResolveSettingsInput(editing.event_qbkey, editing.target_qbkey,
                                  {modal, RecoveryKind::None, true,
                                   kSettingsMenuState}));
    }
  }
}

void TestCandidateUnionAndUnknownTuplesFailClosed() {
  constexpr std::array kEvents{
      kPadLeftEvent, kPadRightEvent, kPadBackEvent, kPadChooseEvent};
  constexpr std::array kTargets{
      kPerformanceRow, kWindowSizeRow, kMonitorRow, kModeRow, kOutputFitRow,
      kRumbleRow, kOutputVolumeRow, kBrightnessRow, kTrickStringRow,
      kSubtitlesRow,
      kProfilesRow, kSystemTarget,
      kSettingsAnchor, kSettingsVerticalMenu, kApplyButton, kDiscardButton,
      kRestartNowButton, kRestartReviewButton, kRestartReviewBackButton,
      kDialogVerticalMenu, kRevisionConflictContinueButton,
      kSaveFailedContinueButton, kDurabilityUncertainContinueButton};
  for (const auto event : kEvents) {
    for (const auto target : kTargets) {
      bool present_in_catalog = false;
      for (const auto& record : kExpected) {
        present_in_catalog |= record.event_qbkey == event &&
                              record.target_qbkey == target;
      }
      CHECK(IsProvenSettingsInputCandidate(event, target) ==
            present_in_catalog);
    }
  }
  CHECK(!IsProvenSettingsInputCandidate(0xDEADBEEF, kPerformanceRow));
  CHECK(!IsProvenSettingsInputCandidate(kPadRightEvent, 0xDEADBEEF));
  CHECK(!IsProvenSettingsInputCandidate(kPadChooseEvent, kPerformanceRow));
  CHECK(!IsProvenSettingsInputCandidate(kPadChooseEvent, kOutputVolumeRow));
  CHECK(!IsProvenSettingsInputCandidate(kPadChooseEvent, kProfilesRow));
  CHECK(IsProvenSettingsInputCandidate(kPadChooseEvent, kSystemTarget));
  CHECK(!ResolveSettingsInput(kPadChooseEvent, kSystemTarget,
                              {SurfacePhase::Editing, RecoveryKind::None,
                               false, kProfilesMenuState}));
  CHECK(ResolveSettingsInput(
      kPadChooseEvent, kSystemTarget,
      {SurfacePhase::Editing, RecoveryKind::None, true,
       kProfilesMenuState}));
  CHECK(!IsProvenSettingsInputCandidate(kPadChooseEvent, 0xD565CA75));
  // The ledger deliberately contains no inferred Up/Down semantics.
  CHECK(!IsProvenSettingsInputCandidate(0x896F7396, kSettingsVerticalMenu));
}

void TestUiTreeContextAndModalOwnershipFailClosed() {
  for (const auto& expected : kExpected) {
    if (expected.phase != SurfacePhase::Editing)
      continue;
    CHECK(!ResolveSettingsInput(
        expected.event_qbkey, expected.target_qbkey,
        {expected.phase, RecoveryFor(expected), true, std::nullopt}));
    CHECK(!ResolveSettingsInput(
        expected.event_qbkey, expected.target_qbkey,
        {expected.phase, RecoveryFor(expected), true, 0xDEADBEEFu}));
    for (const auto& ui_tree : kTrackedUiTreeStates) {
      const auto resolved = ResolveSettingsInput(
          expected.event_qbkey, expected.target_qbkey,
          {expected.phase, RecoveryFor(expected), true,
           ui_tree.state_qbkey});
      const bool context_matches = ui_tree.input_context &&
                                   *ui_tree.input_context == expected.context;
      CHECK(resolved.has_value() == context_matches);
      if (resolved)
        CHECK(*resolved == expected);
    }
  }

  for (const auto& expected : kExpected) {
    if (expected.phase == SurfacePhase::Editing)
      continue;
    for (const auto& ui_tree : kTrackedUiTreeStates) {
      const auto resolved = ResolveSettingsInput(
          expected.event_qbkey, expected.target_qbkey,
          {expected.phase, RecoveryFor(expected), true,
           ui_tree.state_qbkey});
      CHECK(resolved.has_value() ==
            (ui_tree.state_qbkey == kSettingsMenuState));
    }
    CHECK(!ResolveSettingsInput(
        expected.event_qbkey, expected.target_qbkey,
        {expected.phase, RecoveryFor(expected), true, std::nullopt}));
    CHECK(!ResolveSettingsInput(
        expected.event_qbkey, expected.target_qbkey,
        {expected.phase, RecoveryFor(expected), true, 0xDEADBEEFu}));
  }
}

int main() {
  TestStableActionCatalog();
  TestTrackedUiTreeMappingIsExactAndPointerFree();
  TestCatalogAndResolverAreExhaustive();
  TestEveryWrongPhaseAndRecoveryFailsClosed();
  TestModalPhasesSuppressStaleEditingInputs();
  TestCandidateUnionAndUnknownTuplesFailClosed();
  TestUiTreeContextAndModalOwnershipFailClosed();
}
