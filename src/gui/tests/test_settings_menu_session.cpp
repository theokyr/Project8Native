#include "../src/settings_menu_session.h"

#include <cstdio>
#include <limits>
#include <string>
#include <utility>

namespace {

int failures = 0;

void Check(bool value, const char* message) {
  if (!value) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    ++failures;
  }
}

thps::settings_transaction::Snapshot Snapshot(
    thps::settings_transaction::Values requested = {}) {
  return {17, std::move(requested), {}};
}

thps::settings_transaction::ValidationResult AlwaysValid(
    const thps::settings_transaction::Values&) {
  return {};
}

thps::settings_transaction::CommitResult SuccessfulCommit(
    std::uint64_t, const thps::settings_transaction::Values& requested) {
  return {true, 18, requested, {}, std::nullopt};
}

const thps::setting_schema::SettingDefinition& RumbleDefinition() {
  const auto found =
      thps::setting_schema::LookupProductSetting("controls.rumble");
  return *found->definition;
}

const thps::setting_schema::SettingDefinition& SubtitlesDefinition() {
  const auto found =
      thps::setting_schema::LookupProductSetting("video.subtitles");
  return *found->definition;
}

const thps::setting_schema::SettingDefinition& TrickStringDefinition() {
  const auto found =
      thps::setting_schema::LookupProductSetting("hud.trick_string");
  return *found->definition;
}

const thps::setting_schema::SettingDefinition& BrightnessDefinition() {
  const auto found =
      thps::setting_schema::LookupProductSetting("display.brightness");
  return *found->definition;
}

void TestSubtitlesCompatibilityIgnoresNarrativeWording() {
  auto definition = SubtitlesDefinition();
  definition.label_key = "renamed.label";
  definition.help_key = "rewritten help";
  definition.capability_predicate = "equivalent capability wording";
  definition.title_binding = "equivalent binding wording";
  definition.default_value.value = "runtime-owned";
  definition.recovery_behavior = "rewritten recovery notes";
  definition.acceptance_fixture = "renamed-evidence-note";
  Check(thps::settings_menu_detail::IsCompatibleSubtitlesDefinition(
            definition),
        "subtitle runtime compatibility ignores narrative schema wording");
  definition.owner = thps::setting_schema::Owner::Host;
  Check(!thps::settings_menu_detail::IsCompatibleSubtitlesDefinition(
             definition),
        "subtitle runtime compatibility still rejects structural owner drift");
}

void TestTrickStringCompatibilityIgnoresNarrativeWording() {
  auto definition = TrickStringDefinition();
  definition.label_key = "renamed.label";
  definition.help_key = "rewritten help";
  definition.title_binding = "equivalent binding wording";
  definition.recovery_behavior = "rewritten recovery notes";
  definition.acceptance_fixture = "renamed-evidence-note";
  Check(thps::settings_menu_detail::IsCompatibleTrickStringDefinition(
            definition),
        "trick-string runtime compatibility ignores narrative schema wording");
  definition.capability_predicate = "different_runtime_capability";
  Check(!thps::settings_menu_detail::IsCompatibleTrickStringDefinition(
             definition),
        "trick-string runtime compatibility rejects capability drift");
}

void TestBrightnessCompatibilityAndPreviewLifecycle() {
  auto definition = BrightnessDefinition();
  definition.label_key = "renamed.label";
  definition.help_key = "rewritten help";
  definition.title_binding = "same runtime contract, different prose";
  Check(thps::settings_menu_detail::IsCompatibleBrightnessDefinition(
            definition),
        "brightness runtime compatibility ignores narrative wording");
  definition.allowed_values =
      definition.allowed_values.first(definition.allowed_values.size() - 1);
  Check(!thps::settings_menu_detail::IsCompatibleBrightnessDefinition(
             definition),
        "brightness runtime compatibility rejects range drift");

  thps::SettingsMenuSession session;
  const auto begun = session.Begin(Snapshot());
  const auto invalid = session.AttachCurrentRunBrightness(
      begun->session_id, begun->view_revision, 11);
  const auto attached = session.AttachCurrentRunBrightness(
      begun->session_id, begun->view_revision, 5);
  const auto stale = session.RecordCurrentRunBrightnessPreview(
      attached.view->session_id, attached.view->view_revision - 1, 4);
  const auto changed = session.RecordCurrentRunBrightnessPreview(
      attached.view->session_id, attached.view->view_revision, 4);
  const auto restore_target = session.CurrentRunBrightnessRestoreTarget(
      changed.view->session_id, changed.view->view_revision);
  const auto prompt = session.RequestBack(changed.view->session_id,
                                          changed.view->view_revision);
  const auto refused = session.ResolveBack(
      prompt.view->session_id, prompt.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Discard, 17,
      AlwaysValid, SuccessfulCommit);
  const auto reconciled = session.RecordCurrentRunBrightnessPreview(
      refused.view->session_id, refused.view->view_revision, 5);
  const auto discarded = session.ResolveBack(
      reconciled.view->session_id, reconciled.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Discard, 17,
      AlwaysValid, SuccessfulCommit);
  Check(!invalid.accepted && attached.accepted && !stale.accepted &&
            changed.accepted && changed.view && changed.view->dirty &&
            restore_target == 5 &&
            !refused.accepted && refused.view && reconciled.accepted &&
            reconciled.view && !reconciled.view->dirty &&
            discarded.accepted && !discarded.view,
        "brightness is bounded, revisioned, dirty, and cannot close before exact rollback reconciliation");

  thps::SettingsMenuSession uncertain;
  const auto next = uncertain.Begin(Snapshot());
  const auto next_attached = uncertain.AttachCurrentRunBrightness(
      next->session_id, next->view_revision, 5);
  const auto marked = uncertain.MarkCurrentRunBrightnessRestoreRequired(
      next_attached.view->session_id, next_attached.view->view_revision,
      std::nullopt);
  const auto uncertain_restore_target =
      uncertain.CurrentRunBrightnessRestoreTarget(
          marked.view->session_id, marked.view->view_revision);
  const auto uncertain_prompt = uncertain.RequestBack(
      marked.view->session_id, marked.view->view_revision);
  const auto apply_refused = uncertain.ResolveBack(
      uncertain_prompt.view->session_id, uncertain_prompt.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Apply, 17,
      AlwaysValid, SuccessfulCommit);
  Check(marked.accepted && marked.view && marked.view->dirty &&
            marked.view->brightness_restore_required &&
            uncertain_restore_target == 5 &&
            !apply_refused.accepted && apply_refused.view &&
            apply_refused.view->brightness_restore_required &&
            !uncertain.Cancel(),
        "an uncertain physical mutation stays dirty and rollback-required even without a readable scalar");
}

void TestDraftSurvivesPageReentry() {
  thps::SettingsMenuSession session;
  const auto begun = session.Begin(Snapshot());
  Check(begun && begun->session_id != 0 && begun->view_revision == 1 &&
            begun->baseline_revision == 17 && begun->performance_enabled &&
            !begun->dirty,
        "begin presents the ProductDefault On value from a clean draft");

  const auto toggled =
      session.TogglePerformance(begun->session_id, begun->view_revision);
  Check(toggled.accepted && toggled.view &&
            toggled.view->session_id == begun->session_id &&
            toggled.view->view_revision == 2 &&
            !toggled.view->performance_enabled && toggled.view->dirty,
        "toggle edits the requested value and advances only the view revision");

  const auto reopened = session.Begin(
      Snapshot({{"graphics.performance_preset", "true"}}));
  Check(reopened && reopened->session_id == begun->session_id &&
            reopened->view_revision == 2 && !reopened->performance_enabled &&
            reopened->dirty,
        "page reentry retains the original menu session and dirty draft");
}

void TestReplayAndWrongSessionFailClosed() {
  thps::SettingsMenuSession session;
  const auto begun = session.Begin(Snapshot());
  const auto updated =
      session.TogglePerformance(begun->session_id, begun->view_revision);
  const auto stale =
      session.TogglePerformance(begun->session_id, begun->view_revision);
  const auto wrong = session.TogglePerformance(begun->session_id + 1,
                                               updated.view->view_revision);
  Check(!stale.accepted && stale.view &&
            stale.view->view_revision == updated.view->view_revision &&
            !wrong.accepted && wrong.view == std::nullopt,
        "stale and wrong-session actions cannot mutate the draft");
}

void TestRoundTripAndCancel() {
  thps::SettingsMenuSession session;
  const auto begun = session.Begin(Snapshot());
  const auto off =
      session.TogglePerformance(begun->session_id, begun->view_revision);
  const auto on = session.TogglePerformance(off.view->session_id,
                                            off.view->view_revision);
  Check(on.accepted && on.view->performance_enabled && !on.view->dirty,
        "returning to an absent ProductDefault clears the pending edit");
  Check(session.Cancel() && !session.current_view() && !session.Cancel(),
        "cancel discards and ends the session exactly once");

  const auto restarted = session.Begin(
      Snapshot({{"graphics.performance_preset", "false"}}));
  Check(restarted && restarted->session_id != begun->session_id &&
            !restarted->performance_enabled && !restarted->dirty,
        "a later visit receives a new session and its own baseline");
  const auto default_on = session.TogglePerformance(
      restarted->session_id, restarted->view_revision);
  const auto explicit_off = session.TogglePerformance(
      default_on.view->session_id, default_on.view->view_revision);
  Check(default_on.accepted && default_on.view->performance_enabled &&
            default_on.view->dirty && explicit_off.accepted &&
            !explicit_off.view->performance_enabled &&
            !explicit_off.view->dirty,
        "an explicit Off baseline can round-trip through default On");
}

void TestInvalidSnapshotDoesNotOpenSession() {
  thps::SettingsMenuSession session;
  Check(!session.Begin(Snapshot({{"graphics.performance_preset", "maybe"}})) &&
            !session.current_view(),
        "invalid requested settings fail closed before a session opens");
}

void TestCleanBackNavigatesWithoutCallbacks() {
  thps::SettingsMenuSession session;
  const auto begun = session.Begin(Snapshot());
  int validations = 0;
  int commits = 0;
  const auto result = session.RequestBack(begun->session_id,
                                          begun->view_revision);
  Check(result.accepted &&
            result.status == thps::SettingsMenuActionStatus::Navigate &&
            !result.view && !session.current_view(),
        "clean Back closes the session and navigates immediately");
  Check(validations == 0 && commits == 0,
        "clean Back needs no validation or commit callback");
  (void)validations;
  (void)commits;
}

void TestDirtyBackPromptsAndContinueRetainsDraft() {
  thps::SettingsMenuSession session;
  const auto begun = session.Begin(Snapshot());
  const auto edited =
      session.TogglePerformance(begun->session_id, begun->view_revision);
  const auto prompt = session.RequestBack(edited.view->session_id,
                                          edited.view->view_revision);
  Check(prompt.accepted && prompt.status == thps::SettingsMenuActionStatus::Prompt &&
            prompt.view && prompt.view->view_revision == 3 &&
            prompt.view->phase == thps::SettingsMenuPhase::AwaitingBackChoice &&
            prompt.view->dirty && !prompt.view->performance_enabled,
        "dirty Back advances into the explicit choice phase");

  const auto reopened = session.Begin(Snapshot());
  const auto toggle_while_prompt = session.TogglePerformance(
      prompt.view->session_id, prompt.view->view_revision);
  Check(reopened && reopened->phase == thps::SettingsMenuPhase::AwaitingBackChoice &&
            reopened->session_id == begun->session_id &&
            !toggle_while_prompt.accepted && toggle_while_prompt.view,
        "reentry preserves the prompt and edits are rejected while it is open");

  const auto wrong_resolution = session.ResolveBack(
      prompt.view->session_id + 1, prompt.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Discard, 17,
      AlwaysValid, SuccessfulCommit);
  const auto stale_resolution = session.ResolveBack(
      prompt.view->session_id, prompt.view->view_revision - 1,
      thps::settings_transaction::DirtyNavigationChoice::Discard, 17,
      AlwaysValid, SuccessfulCommit);
  Check(!wrong_resolution.accepted && !wrong_resolution.view &&
            !stale_resolution.accepted && stale_resolution.view &&
            stale_resolution.view->phase ==
                thps::SettingsMenuPhase::AwaitingBackChoice,
        "wrong-session and stale choices cannot resolve the active prompt");

  const auto continued = session.ResolveBack(
      prompt.view->session_id, prompt.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::ContinueEditing, 17,
      AlwaysValid, SuccessfulCommit);
  Check(continued.accepted &&
            continued.status == thps::SettingsMenuActionStatus::Stay &&
            continued.view && continued.view->view_revision == 4 &&
            continued.view->phase == thps::SettingsMenuPhase::Editing &&
            continued.view->dirty && !continued.view->performance_enabled,
        "Continue Editing returns to Editing and retains the dirty value");

  const auto replay = session.ResolveBack(
      prompt.view->session_id, prompt.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Discard, 17,
      AlwaysValid, SuccessfulCommit);
  Check(!replay.accepted && replay.view && replay.view->view_revision == 4,
        "a resolved prompt cannot be replayed");
}

void TestDiscardClosesWithoutCommit() {
  thps::SettingsMenuSession session;
  const auto begun = session.Begin(Snapshot());
  const auto edited =
      session.TogglePerformance(begun->session_id, begun->view_revision);
  const auto prompt =
      session.RequestBack(edited.view->session_id, edited.view->view_revision);
  int validations = 0;
  int commits = 0;
  const auto discarded = session.ResolveBack(
      prompt.view->session_id, prompt.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Discard, 999,
      [&](const auto&) {
        ++validations;
        return thps::settings_transaction::ValidationResult{};
      },
      [&](std::uint64_t, const auto&) {
        ++commits;
        return thps::settings_transaction::CommitResult{};
      });
  Check(discarded.accepted &&
            discarded.status == thps::SettingsMenuActionStatus::Navigate &&
            !discarded.view && !discarded.required_lifecycle &&
            !session.current_view(),
        "Discard closes and navigates without reporting an apply lifecycle");
  Check(validations == 0 && commits == 0,
        "Discard invokes neither validation nor commit");
}

void TestApplySuccessEntersRestartChoice() {
  thps::SettingsMenuSession session;
  const auto begun = session.Begin(Snapshot());
  const auto edited =
      session.TogglePerformance(begun->session_id, begun->view_revision);
  const auto prompt =
      session.RequestBack(edited.view->session_id, edited.view->view_revision);
  int validations = 0;
  int commits = 0;
  const auto applied = session.ResolveBack(
      prompt.view->session_id, prompt.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Apply, 17,
      [&](const auto& values) {
        ++validations;
        Check(values.at("graphics.performance_preset") == "false",
              "Apply validates the complete prospective value map");
        return thps::settings_transaction::ValidationResult{};
      },
      [&](std::uint64_t revision, const auto& values) {
        ++commits;
        Check(revision == 17,
              "Apply passes the draft baseline revision to the committer");
        return thps::settings_transaction::CommitResult{
            true, 18, values, {}, std::nullopt};
      });
  Check(applied.accepted &&
            applied.status == thps::SettingsMenuActionStatus::Prompt &&
            applied.apply.status ==
                thps::settings_transaction::ApplyStatus::Applied &&
            applied.required_lifecycle ==
                thps::setting_schema::Lifecycle::ProcessRestart &&
            applied.view && applied.view->phase ==
                thps::SettingsMenuPhase::AwaitingRestartChoice &&
            applied.view->restart_required && session.current_view(),
        "successful ProcessRestart Apply enters an explicit restart choice");
  Check(validations == 1 && commits == 1,
        "successful Apply validates and commits exactly once");
}


void TestRestartChoicesAndReplaySafety() {
  const auto open_choice = [](thps::SettingsMenuSession& session) {
    const auto begun = session.Begin(
        Snapshot(), thps::settings_authority::Values{});
    const auto edited = session.TogglePerformance(begun->session_id,
                                                   begun->view_revision);
    const auto prompt = session.RequestBack(edited.view->session_id,
                                             edited.view->view_revision);
    return session.ResolveBack(
        prompt.view->session_id, prompt.view->view_revision,
        thps::settings_transaction::DirtyNavigationChoice::Apply, 17,
        AlwaysValid, SuccessfulCommit);
  };

  thps::SettingsMenuSession review_session;
  const auto choice = open_choice(review_session);
  Check(choice.view && choice.view->performance_enabled == false &&
            choice.view->effective_performance_enabled == true &&
            choice.view->restart_required,
        "restart choice presents requested Off and startup-effective On");
  const auto review = review_session.ResolveRestart(
      choice.view->session_id, choice.view->view_revision,
      thps::RestartChoice::Review);
  const auto back = review_session.ReviewBack(
      review.view->session_id, review.view->view_revision);
  Check(review.accepted && review.view && review.view->phase ==
            thps::SettingsMenuPhase::ReviewingRestart &&
            back.accepted && back.view && back.view->phase ==
            thps::SettingsMenuPhase::AwaitingRestartChoice,
        "Review and Back round-trip without closing the saved session");

  int requests = 0;
  const auto unavailable = review_session.ResolveRestart(
      back.view->session_id, back.view->view_revision,
      thps::RestartChoice::Now, [&] { ++requests; return false; });
  Check(unavailable.accepted && unavailable.status ==
            thps::SettingsMenuActionStatus::RestartUnavailable &&
            unavailable.view && requests == 1,
        "rejected restart remains in the choice and reports unavailable");
  const auto stale = review_session.ResolveRestart(
      back.view->session_id, back.view->view_revision,
      thps::RestartChoice::Now, [&] { ++requests; return true; });
  Check(!stale.accepted && stale.view && requests == 1,
        "stale restart action fails before invoking its callback");
  const auto accepted = review_session.ResolveRestart(
      unavailable.view->session_id, unavailable.view->view_revision,
      thps::RestartChoice::Now, [&] { ++requests; return true; });
  Check(accepted.accepted && accepted.status ==
            thps::SettingsMenuActionStatus::RestartAccepted &&
            !accepted.view && !review_session.current_view() && requests == 2,
        "accepted restart closes only after the callback accepts");

  thps::SettingsMenuSession later_session;
  const auto later_choice = open_choice(later_session);
  const auto later = later_session.ResolveRestart(
      later_choice.view->session_id, later_choice.view->view_revision,
      thps::RestartChoice::Later);
  Check(later.accepted && later.status ==
            thps::SettingsMenuActionStatus::Navigate && !later.view &&
            !later_session.current_view(),
        "Later closes and navigates without requesting restart");
}

void TestApplyFailuresRetainRecoverableDraft() {
  using thps::settings_transaction::ApplyStatus;
  using thps::settings_transaction::CommitDisposition;
  using thps::settings_transaction::CommitResult;
  using thps::settings_transaction::DirtyNavigationChoice;

  const auto exercise = [&](const char* label, std::uint64_t current_revision,
                            const thps::settings_transaction::Validator& validator,
                            const thps::settings_transaction::Committer& committer,
                            ApplyStatus expected,
                            thps::ApplyRecoveryKind expected_recovery,
                            int expected_commits) {
    thps::SettingsMenuSession session;
    const auto begun = session.Begin(Snapshot());
    const auto edited =
        session.TogglePerformance(begun->session_id, begun->view_revision);
    const auto prompt = session.RequestBack(edited.view->session_id,
                                            edited.view->view_revision);
    int commits = 0;
    const auto result = session.ResolveBack(
        prompt.view->session_id, prompt.view->view_revision,
        DirtyNavigationChoice::Apply, current_revision, validator,
        [&](std::uint64_t revision, const auto& values) {
          ++commits;
          return committer(revision, values);
        });
    Check(result.accepted &&
              result.status == thps::SettingsMenuActionStatus::Prompt &&
              result.apply.status == expected && result.view &&
              result.view->phase ==
                  thps::SettingsMenuPhase::AwaitingApplyRecovery &&
              result.view->view_revision == 4 && result.view->dirty &&
              !result.view->performance_enabled && result.apply.recovery &&
              result.apply_recovery == expected_recovery &&
              !result.required_lifecycle && commits == expected_commits,
          label);
    const auto recovery_view = *result.view;
    const auto recovered = session.ResolveApplyRecovery(
        recovery_view.session_id, recovery_view.view_revision);
    Check(recovered.accepted &&
              recovered.status == thps::SettingsMenuActionStatus::Stay &&
              recovered.view &&
              recovered.view->phase == thps::SettingsMenuPhase::Editing &&
              recovered.view->baseline_revision ==
                  recovery_view.baseline_revision &&
              recovered.view->performance_enabled ==
                  recovery_view.performance_enabled &&
              recovered.view->dirty == recovery_view.dirty,
          "recovery Continue Editing preserves the recoverable draft");
    const auto prompt_again = session.RequestBack(
        recovered.view->session_id, recovered.view->view_revision);
    Check(prompt_again.accepted && prompt_again.view &&
              prompt_again.view->phase ==
                  thps::SettingsMenuPhase::AwaitingBackChoice,
          "a failed Apply can return to the choice prompt");
  };

  exercise(
      "validation failure returns to Editing with a recoverable dirty draft", 17,
      [](const auto&) {
        return thps::settings_transaction::ValidationResult{
            {{"graphics.performance_preset", "rejected"}}};
      },
      SuccessfulCommit, ApplyStatus::ValidationFailed,
      thps::ApplyRecoveryKind::SaveFailed, 0);
  exercise("revision mismatch returns to Editing with a recoverable dirty draft",
           18, AlwaysValid, SuccessfulCommit, ApplyStatus::RevisionConflict,
           thps::ApplyRecoveryKind::RevisionConflict, 0);
  exercise(
      "concurrent commit returns a typed conflict and retains the dirty draft", 17,
      AlwaysValid,
      [](std::uint64_t, const auto&) {
        CommitResult result;
        result.disposition = CommitDisposition::ConcurrentChange;
        result.diagnostics.push_back({"", "changed on disk"});
        return result;
      },
      ApplyStatus::RevisionConflict, thps::ApplyRecoveryKind::RevisionConflict,
      1);
  exercise(
      "commit failure returns to Editing with a recoverable dirty draft", 17,
      AlwaysValid,
      [](std::uint64_t, const auto&) {
        CommitResult result;
        result.diagnostics.push_back({"", "write failed"});
        return result;
      },
      ApplyStatus::CommitFailed, thps::ApplyRecoveryKind::SaveFailed, 1);
}

void TestWrongAndStaleBackActionsFailClosed() {
  thps::SettingsMenuSession session;
  const auto begun = session.Begin(Snapshot());
  const auto wrong = session.RequestBack(begun->session_id + 1,
                                         begun->view_revision);
  const auto stale = session.RequestBack(begun->session_id,
                                         begun->view_revision + 1);
  const auto premature = session.ResolveBack(
      begun->session_id, begun->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Discard, 17,
      AlwaysValid, SuccessfulCommit);
  Check(!wrong.accepted && !wrong.view && !stale.accepted && stale.view &&
            !premature.accepted && premature.view && session.current_view(),
        "wrong-session, stale, and premature Back actions cannot close or mutate");
}

void TestDurabilityUncertainApplyReturnsCleanEditingView() {
  using thps::settings_transaction::ApplyStatus;
  using thps::settings_transaction::CommitDisposition;
  using thps::settings_transaction::CommitResult;
  using thps::settings_transaction::DirtyNavigationChoice;

  thps::SettingsMenuSession session;
  const auto begun = session.Begin(Snapshot());
  const auto edited =
      session.TogglePerformance(begun->session_id, begun->view_revision);
  const auto prompt = session.RequestBack(edited.view->session_id,
                                          edited.view->view_revision);
  const auto uncertain = session.ResolveBack(
      prompt.view->session_id, prompt.view->view_revision,
      DirtyNavigationChoice::Apply, 17, AlwaysValid,
      [](std::uint64_t, const auto& values) {
        CommitResult result;
        result.revision = 18;
        result.effective = values;
        result.diagnostics.push_back({"", "directory durability uncertain"});
        result.disposition = CommitDisposition::DurabilityUncertain;
        return result;
      });
  Check(uncertain.accepted &&
            uncertain.status == thps::SettingsMenuActionStatus::Prompt &&
            uncertain.apply.status == ApplyStatus::CommitFailed &&
            uncertain.apply.disposition ==
                CommitDisposition::DurabilityUncertain &&
            uncertain.apply_recovery ==
                thps::ApplyRecoveryKind::DurabilityUncertain &&
            uncertain.view &&
            uncertain.view->phase ==
                thps::SettingsMenuPhase::AwaitingApplyRecovery &&
            uncertain.view->baseline_revision == 18 &&
            !uncertain.view->dirty && !uncertain.view->performance_enabled,
        "durability uncertainty stays visible but reconciles the menu draft");
  const auto premature_toggle = session.TogglePerformance(
      uncertain.view->session_id, uncertain.view->view_revision);
  Check(!premature_toggle.accepted && premature_toggle.view,
        "recovery dialog gates edits until Continue Editing");
  const auto recovered = session.ResolveApplyRecovery(
      uncertain.view->session_id, uncertain.view->view_revision);
  Check(recovered.accepted && recovered.view &&
            recovered.view->phase == thps::SettingsMenuPhase::Editing &&
            recovered.view->baseline_revision == 18 &&
            !recovered.view->dirty &&
            !recovered.view->performance_enabled,
        "durability recovery retains its reconciled clean baseline exactly");
  const auto toggled_on = session.TogglePerformance(
      recovered.view->session_id, recovered.view->view_revision);
  Check(toggled_on.accepted && toggled_on.view &&
            toggled_on.view->performance_enabled && toggled_on.view->dirty,
        "editing continues from the reconciled durability-uncertain baseline");
  const auto toggled_off = session.TogglePerformance(
      toggled_on.view->session_id, toggled_on.view->view_revision);
  Check(toggled_off.accepted && toggled_off.view &&
            !toggled_off.view->performance_enabled && !toggled_off.view->dirty,
        "returning to the reconciled value clears the new draft");
  const auto back = session.RequestBack(toggled_off.view->session_id,
                                        toggled_off.view->view_revision);
  Check(back.accepted &&
            back.status == thps::SettingsMenuActionStatus::Navigate &&
            !back.view && !session.current_view(),
        "reconciled durability uncertainty permits a subsequent clean Back");
}

void TestShutdownCancelFromPrompt() {
  thps::SettingsMenuSession session;
  const auto begun = session.Begin(Snapshot());
  const auto edited =
      session.TogglePerformance(begun->session_id, begun->view_revision);
  const auto prompt =
      session.RequestBack(edited.view->session_id, edited.view->view_revision);
  Check(prompt.view &&
            prompt.view->phase == thps::SettingsMenuPhase::AwaitingBackChoice &&
            session.Cancel() && !session.current_view() && !session.Cancel(),
        "shutdown Cancel discards and closes from the choice phase exactly once");
}

void TestDisplayCyclesShareDraftAndReachGameDefault() {
  thps::SettingsMenuSession session;
  const auto begun = session.Begin(Snapshot({
      {"display.window_size", "1280x800"},
      {"display.monitor", "2"},
      {"display.mode", "false"},
  }));
  Check(begun && begun->window_size == "1280x800" && begun->monitor == 2 &&
            begun->fullscreen == false && !begun->dirty,
        "display values are exposed without manufacturing defaults");

  const auto size_default =
      session.CycleWindowSize(begun->session_id, begun->view_revision);
  const auto monitor_default = session.CycleMonitor(
      size_default.view->session_id, size_default.view->view_revision,
      {{0, "Primary"}, {2, "Deck"}});
  const auto mode_default = session.CycleFullscreen(
      monitor_default.view->session_id, monitor_default.view->view_revision);
  Check(size_default.accepted && !size_default.view->window_size &&
            monitor_default.accepted && !monitor_default.view->monitor &&
            mode_default.accepted && !mode_default.view->fullscreen &&
            mode_default.view->dirty && mode_default.view->restart_required &&
            mode_default.view->view_revision == 4,
        "each display cycle reaches sparse GAME DEFAULT in one shared draft");

  const auto performance = session.TogglePerformance(
      mode_default.view->session_id, mode_default.view->view_revision);
  Check(performance.accepted && performance.view &&
            !performance.view->window_size && !performance.view->monitor &&
            !performance.view->fullscreen &&
            !performance.view->performance_enabled && performance.view->dirty,
        "editing another page preserves every pending display unset");

  const auto prompt = session.RequestBack(performance.view->session_id,
                                          performance.view->view_revision);
  bool saw_complete_map = false;
  const auto applied = session.ResolveBack(
      prompt.view->session_id, prompt.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Apply, 17,
      [&](const auto& values) {
        saw_complete_map = !values.contains("display.window_size") &&
                           !values.contains("display.monitor") &&
                           !values.contains("display.mode") &&
                           values.at("graphics.performance_preset") == "false";
        return thps::settings_transaction::ValidationResult{};
      },
      SuccessfulCommit);
  Check(applied.accepted && saw_complete_map,
        "Apply receives display defaults and the cross-page edit atomically");
}

void TestDisplayCycleGuardsAndMonitorTopology() {
  thps::SettingsMenuSession session;
  const auto begun = session.Begin(Snapshot());
  const auto no_displays = session.CycleMonitor(
      begun->session_id, begun->view_revision, {});
  Check(no_displays.accepted && no_displays.view && !no_displays.view->monitor &&
            !no_displays.view->dirty,
        "empty topology leaves monitor at GAME DEFAULT without dirtying");

  const auto first = session.CycleMonitor(
      no_displays.view->session_id, no_displays.view->view_revision,
      {{-1, "Unavailable"}, {0, "Primary"}, {2, "Second"}});
  Check(first.accepted && first.view->monitor == 0 && first.view->dirty,
        "monitor cycle skips invalid topology entries");
  const auto stale = session.CycleFullscreen(
      first.view->session_id, first.view->view_revision - 1);
  Check(!stale.accepted && stale.view && !stale.view->fullscreen &&
            stale.view->monitor == 0,
        "stale display actions fail closed without changing the shared draft");

  const auto prompt =
      session.RequestBack(first.view->session_id, first.view->view_revision);
  const auto gated = session.CycleWindowSize(prompt.view->session_id,
                                              prompt.view->view_revision);
  Check(!gated.accepted && gated.view && !gated.view->window_size &&
            gated.view->monitor == 0,
        "display edits are rejected while the dirty Back prompt is open");
}

void TestReturningPerformanceToDefaultPreservesDisplayDraft() {
  thps::SettingsMenuSession session;
  const auto begun = session.Begin(Snapshot());
  const auto display = session.CycleFullscreen(begun->session_id,
                                                begun->view_revision);
  const auto performance_off = session.TogglePerformance(
      display.view->session_id, display.view->view_revision);
  const auto performance_default = session.TogglePerformance(
      performance_off.view->session_id, performance_off.view->view_revision);
  Check(performance_default.accepted && performance_default.view &&
            performance_default.view->performance_enabled &&
            performance_default.view->fullscreen == true &&
            performance_default.view->dirty,
        "returning one setting to sparse default preserves another page's edit");
}

void TestDisplayOnlyApplyRequiresRestart() {
  thps::SettingsMenuSession session;
  const auto begun = session.Begin(
      Snapshot(),
      thps::settings_authority::Values{{"graphics.performance_preset", "true"}});
  const auto display = session.CycleWindowSize(begun->session_id,
                                                begun->view_revision);
  const auto prompt = session.RequestBack(display.view->session_id,
                                          display.view->view_revision);
  const auto applied = session.ResolveBack(
      prompt.view->session_id, prompt.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Apply, 17,
      AlwaysValid, SuccessfulCommit);
  Check(applied.accepted && applied.view &&
            applied.status == thps::SettingsMenuActionStatus::Prompt &&
            applied.view->phase ==
                thps::SettingsMenuPhase::AwaitingRestartChoice &&
            applied.view->restart_required,
        "Display-only ProcessRestart Apply presents the restart choice");
}

void TestDisplayCurrentRunRequestIsImmutableAcrossDraftAndCommit() {
  thps::SettingsMenuSession session;
  const thps::settings_authority::Values launched{
      {"display.window_size", "720p"},
      {"display.monitor", "1"},
      {"display.mode", "true"},
  };
  const auto begun = session.Begin(Snapshot(launched), launched, true);
  Check(begun && begun->display_startup_effective_known &&
            begun->effective_window_size == "720p" &&
            begun->effective_monitor == 1 &&
            begun->effective_fullscreen == true &&
            !begun->restart_required,
        "session exposes the canonical current-run Display request");

  const auto edited =
      session.CycleWindowSize(begun->session_id, begun->view_revision);
  Check(edited.accepted && edited.view &&
            edited.view->window_size == "1080p" &&
            edited.view->effective_window_size == "720p" &&
            edited.view->effective_monitor == 1 &&
            edited.view->effective_fullscreen == true &&
            edited.view->dirty && edited.view->restart_required,
        "draft edit changes requested Display only and reports restart");

  const auto prompt = session.RequestBack(edited.view->session_id,
                                           edited.view->view_revision);
  const auto applied = session.ResolveBack(
      prompt.view->session_id, prompt.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Apply, 17,
      AlwaysValid, SuccessfulCommit);
  Check(applied.accepted && applied.view &&
            applied.view->window_size == "1080p" &&
            applied.view->effective_window_size == "720p" &&
            applied.view->effective_monitor == 1 &&
            applied.view->effective_fullscreen == true &&
            applied.view->restart_required,
        "successful commit cannot rewrite the immutable current-run request");

  thps::SettingsMenuSession sparse;
  const auto sparse_view = sparse.Begin(
      Snapshot(), thps::settings_authority::Values{}, true);
  Check(sparse_view && sparse_view->display_startup_effective_known &&
            !sparse_view->effective_window_size &&
            !sparse_view->effective_monitor &&
            !sparse_view->effective_fullscreen,
        "known sparse session exposes GAME DEFAULT rather than UNKNOWN");

  thps::SettingsMenuSession unknown;
  const auto unknown_view = unknown.Begin(Snapshot());
  Check(unknown_view && !unknown_view->display_startup_effective_known &&
            !unknown_view->effective_window_size &&
            !unknown_view->effective_monitor &&
            !unknown_view->effective_fullscreen,
        "missing session witness remains distinguishable from sparse defaults");

  thps::SettingsMenuSession preexisting;
  const auto preexisting_view = preexisting.Begin(
      Snapshot({{"display.monitor", "3"}}),
      thps::settings_authority::Values{{"display.monitor", "1"}}, true);
  Check(preexisting_view && !preexisting_view->dirty &&
            preexisting_view->restart_required &&
            preexisting_view->monitor == 3 &&
            preexisting_view->effective_monitor == 1,
        "clean committed Display difference still reports pending restart");
}

void TestCurrentRunRumbleBaselineAndVerifiedPreview() {
  thps::SettingsMenuSession session;
  const auto begun = session.Begin(Snapshot());
  const auto attached = session.AttachCurrentRunRumble(
      begun->session_id, begun->view_revision, true);
  Check(attached.accepted && attached.view &&
            attached.status == thps::SettingsMenuActionStatus::Updated &&
            attached.required_lifecycle == RumbleDefinition().lifecycle &&
            attached.view->rumble_baseline == true &&
            attached.view->rumble_preview == true && !attached.view->dirty &&
            !attached.view->restart_required,
        "first verified rumble readback attaches a clean current-run baseline");

  const auto reattached = session.AttachCurrentRunRumble(
      attached.view->session_id, attached.view->view_revision, false);
  Check(reattached.accepted && reattached.view &&
            reattached.status == thps::SettingsMenuActionStatus::Stay &&
            reattached.view->view_revision == attached.view->view_revision &&
            reattached.view->rumble_baseline == true &&
            reattached.view->rumble_preview == true,
        "page reentry cannot rebase an attached rumble session");

  const auto preview = session.RecordCurrentRunRumblePreview(
      reattached.view->session_id, reattached.view->view_revision, false);
  Check(preview.accepted && preview.view &&
            preview.view->rumble_baseline == true &&
            preview.view->rumble_preview == false && preview.view->dirty &&
            !preview.view->restart_required &&
            session.CurrentRunRumbleRestoreTarget(
                preview.view->session_id, preview.view->view_revision) == true,
        "verified live preview is dirty, non-restart, and exposes its restore target");

  const auto round_trip = session.RecordCurrentRunRumblePreview(
      preview.view->session_id, preview.view->view_revision, true);
  Check(round_trip.accepted && round_trip.view && !round_trip.view->dirty &&
            !session.CurrentRunRumbleRestoreTarget(
                round_trip.view->session_id,
                round_trip.view->view_revision),
        "verified preview returning to baseline clears composite dirtiness");
}

void TestRumbleOnlyApplyUsesTitleLifecycleWithoutLauncherCommit() {
  thps::SettingsMenuSession session;
  const auto begun = session.Begin(Snapshot());
  const auto attached = session.AttachCurrentRunRumble(
      begun->session_id, begun->view_revision, true);
  const auto preview = session.RecordCurrentRunRumblePreview(
      attached.view->session_id, attached.view->view_revision, false);
  const auto prompt = session.RequestBack(preview.view->session_id,
                                          preview.view->view_revision);
  int validations = 0;
  int commits = 0;
  const auto applied = session.ResolveBack(
      prompt.view->session_id, prompt.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Apply, 17,
      [&](const auto&) {
        ++validations;
        return thps::settings_transaction::ValidationResult{};
      },
      [&](std::uint64_t, const auto&) {
        ++commits;
        return thps::settings_transaction::CommitResult{};
      });
  Check(prompt.accepted && prompt.view && prompt.view->dirty &&
            applied.accepted &&
            applied.status == thps::SettingsMenuActionStatus::Navigate &&
            applied.required_lifecycle == RumbleDefinition().lifecycle &&
            !applied.view && !session.current_view() && validations == 0 &&
            commits == 0,
        "rumble-only Apply uses the title lifecycle without launcher disk IO or restart");
}

void TestRumbleDiscardRequiresVerifiedRestore() {
  thps::SettingsMenuSession session;
  const auto begun = session.Begin(Snapshot());
  const auto attached = session.AttachCurrentRunRumble(
      begun->session_id, begun->view_revision, false);
  const auto preview = session.RecordCurrentRunRumblePreview(
      attached.view->session_id, attached.view->view_revision, true);
  const auto prompt = session.RequestBack(preview.view->session_id,
                                          preview.view->view_revision);
  const auto refused = session.ResolveBack(
      prompt.view->session_id, prompt.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Discard, 17,
      AlwaysValid, SuccessfulCommit);
  Check(!refused.accepted && refused.view && refused.view->dirty &&
            refused.view->phase == thps::SettingsMenuPhase::AwaitingBackChoice &&
            refused.required_lifecycle == RumbleDefinition().lifecycle &&
            refused.diagnostics.size() == 1 &&
            refused.diagnostics.front().stable_id ==
                RumbleDefinition().stable_id,
        "Discard obtains the rumble stable ID and lifecycle from the product schema");
  const auto discarded = session.ResolveBack(
      prompt.view->session_id, prompt.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Discard, 17,
      AlwaysValid, SuccessfulCommit, true);
  Check(discarded.accepted &&
            discarded.status == thps::SettingsMenuActionStatus::Navigate &&
            !discarded.view && !session.current_view(),
        "hook-confirmed rumble restoration permits Discard navigation");
}

void TestCombinedApplyFailureRetainsRumblePreview() {
  thps::SettingsMenuSession session;
  const auto begun = session.Begin(Snapshot());
  const auto attached = session.AttachCurrentRunRumble(
      begun->session_id, begun->view_revision, true);
  const auto preview = session.RecordCurrentRunRumblePreview(
      attached.view->session_id, attached.view->view_revision, false);
  const auto persisted = session.TogglePerformance(
      preview.view->session_id, preview.view->view_revision);
  const auto prompt = session.RequestBack(persisted.view->session_id,
                                          persisted.view->view_revision);
  const auto failed = session.ResolveBack(
      prompt.view->session_id, prompt.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Apply, 17,
      AlwaysValid,
      [](std::uint64_t, const auto&) {
        thps::settings_transaction::CommitResult result;
        result.diagnostics.push_back({"", "write failed"});
        return result;
      });
  Check(failed.accepted && failed.view && failed.view->dirty &&
            failed.view->phase ==
                thps::SettingsMenuPhase::AwaitingApplyRecovery &&
            failed.view->rumble_baseline == true &&
            failed.view->rumble_preview == false &&
            !failed.view->performance_enabled,
        "persistent Apply failure retains the verified live preview and both drafts");
}

void TestCombinedRestartIgnoresRumbleLifecycle() {
  thps::SettingsMenuSession session;
  const auto begun = session.Begin(Snapshot());
  const auto attached = session.AttachCurrentRunRumble(
      begun->session_id, begun->view_revision, true);
  const auto preview = session.RecordCurrentRunRumblePreview(
      attached.view->session_id, attached.view->view_revision, false);
  const auto persisted = session.TogglePerformance(
      preview.view->session_id, preview.view->view_revision);
  const auto prompt = session.RequestBack(persisted.view->session_id,
                                          persisted.view->view_revision);
  const auto applied = session.ResolveBack(
      prompt.view->session_id, prompt.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Apply, 17,
      AlwaysValid, SuccessfulCommit);
  Check(applied.accepted && applied.view &&
            applied.required_lifecycle ==
                thps::setting_schema::Lifecycle::ProcessRestart &&
            applied.view->phase ==
                thps::SettingsMenuPhase::AwaitingRestartChoice &&
            applied.view->restart_required && !applied.view->dirty &&
            applied.view->rumble_baseline == false &&
            applied.view->rumble_preview == false,
        "persisted ProcessRestart remains authoritative while rumble is acknowledged for this run");
}

void TestRumbleCancelRequiresRestoreOrTermination() {
  thps::SettingsMenuSession session;
  const auto begun = session.Begin(Snapshot());
  const auto attached = session.AttachCurrentRunRumble(
      begun->session_id, begun->view_revision, true);
  const auto preview = session.RecordCurrentRunRumblePreview(
      attached.view->session_id, attached.view->view_revision, false);
  Check(preview.view && !session.Cancel() && session.current_view() &&
            session.Cancel(true) && !session.current_view(),
        "ordinary cancellation requires hook-confirmed preview restoration");

  thps::SettingsMenuSession terminating;
  const auto next = terminating.Begin(Snapshot());
  const auto next_attached = terminating.AttachCurrentRunRumble(
      next->session_id, next->view_revision, false);
  const auto next_preview = terminating.RecordCurrentRunRumblePreview(
      next_attached.view->session_id, next_attached.view->view_revision, true);
  Check(next_preview.view && terminating.Cancel(false, true) &&
            !terminating.current_view(),
        "process termination may close a dirty title-owned preview");
}

void TestCurrentRunOutputGainLifecycle() {
  thps::SettingsMenuSession session;
  const auto begun = session.Begin(Snapshot());
  const auto invalid = session.AttachCurrentRunOutputGain(
      begun->session_id, begun->view_revision,
      std::numeric_limits<double>::quiet_NaN());
  Check(!invalid.accepted && invalid.view &&
            invalid.view->view_revision == begun->view_revision &&
            !invalid.view->output_gain_baseline,
        "non-finite output gain readback fails closed");

  constexpr double baseline = 0.373125;
  constexpr double observed = 0.61875;
  const auto attached = session.AttachCurrentRunOutputGain(
      begun->session_id, begun->view_revision, baseline);
  const auto preview = session.RecordCurrentRunOutputGainPreview(
      attached.view->session_id, attached.view->view_revision, observed);
  Check(attached.accepted && attached.view && !attached.view->dirty &&
            attached.view->output_gain_baseline == baseline &&
            preview.accepted && preview.view && preview.view->dirty &&
            preview.view->output_gain_preview == observed &&
            session.CurrentRunOutputGainRestoreTarget(
                preview.view->session_id, preview.view->view_revision) == baseline,
        "output gain preserves exact verified values and exposes its baseline");

  const auto bad_preview = session.RecordCurrentRunOutputGainPreview(
      preview.view->session_id, preview.view->view_revision, 1.01);
  Check(!bad_preview.accepted && bad_preview.view &&
            bad_preview.view->view_revision == preview.view->view_revision &&
            bad_preview.view->output_gain_preview == observed,
        "out-of-range preview readback cannot mutate session state");
}

void TestOutputGainOnlyApplyAndVerifiedRestore() {
  thps::SettingsMenuSession apply_session;
  const auto begun = apply_session.Begin(Snapshot());
  const auto attached = apply_session.AttachCurrentRunOutputGain(
      begun->session_id, begun->view_revision, 0.42);
  const auto preview = apply_session.RecordCurrentRunOutputGainPreview(
      attached.view->session_id, attached.view->view_revision, 0.67);
  const auto prompt = apply_session.RequestBack(
      preview.view->session_id, preview.view->view_revision);
  int validations = 0;
  int commits = 0;
  const auto applied = apply_session.ResolveBack(
      prompt.view->session_id, prompt.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Apply, 17,
      [&](const auto&) {
        ++validations;
        return thps::settings_transaction::ValidationResult{};
      },
      [&](std::uint64_t, const auto&) {
        ++commits;
        return thps::settings_transaction::CommitResult{};
      });
  Check(applied.accepted && !applied.view && applied.required_lifecycle ==
            thps::setting_schema::Lifecycle::Previewable &&
            validations == 0 && commits == 0,
        "output-only Apply performs no persistence and requests no restart");

  thps::SettingsMenuSession discard_session;
  const auto next = discard_session.Begin(Snapshot());
  const auto next_attached = discard_session.AttachCurrentRunOutputGain(
      next->session_id, next->view_revision, 0.31);
  const auto next_preview = discard_session.RecordCurrentRunOutputGainPreview(
      next_attached.view->session_id, next_attached.view->view_revision, 0.83);
  const auto next_prompt = discard_session.RequestBack(
      next_preview.view->session_id, next_preview.view->view_revision);
  const auto refused = discard_session.ResolveBack(
      next_prompt.view->session_id, next_prompt.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Discard, 17,
      AlwaysValid, SuccessfulCommit);
  const auto discarded = discard_session.ResolveBack(
      next_prompt.view->session_id, next_prompt.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Discard, 17,
      AlwaysValid, SuccessfulCommit, false, true);
  Check(!refused.accepted && refused.view && discarded.accepted &&
            !discarded.view,
        "output gain Discard requires verified restoration");
}

void TestOutputGainCancelAndCombinedRestart() {
  thps::SettingsMenuSession cancelled;
  const auto begun = cancelled.Begin(Snapshot());
  const auto attached = cancelled.AttachCurrentRunOutputGain(
      begun->session_id, begun->view_revision, 0.2);
  const auto preview = cancelled.RecordCurrentRunOutputGainPreview(
      attached.view->session_id, attached.view->view_revision, 0.9);
  Check(preview.view && !cancelled.Cancel() && cancelled.current_view() &&
            cancelled.Cancel(false, false, true) && !cancelled.current_view(),
        "nonterminating Cancel requires output restoration confirmation");

  thps::SettingsMenuSession terminating;
  const auto term = terminating.Begin(Snapshot());
  const auto term_attached = terminating.AttachCurrentRunOutputGain(
      term->session_id, term->view_revision, 0.4);
  const auto term_preview = terminating.RecordCurrentRunOutputGainPreview(
      term_attached.view->session_id, term_attached.view->view_revision, 0.1);
  Check(term_preview.view && terminating.Cancel(false, true),
        "terminating process may close a dirty current-run preview");

  thps::SettingsMenuSession combined;
  const auto root = combined.Begin(Snapshot());
  const auto gain = combined.AttachCurrentRunOutputGain(
      root->session_id, root->view_revision, 0.35);
  const auto rumble = combined.AttachCurrentRunRumble(
      gain.view->session_id, gain.view->view_revision, true);
  const auto gain_edit = combined.RecordCurrentRunOutputGainPreview(
      rumble.view->session_id, rumble.view->view_revision, 0.7);
  const auto rumble_edit = combined.RecordCurrentRunRumblePreview(
      gain_edit.view->session_id, gain_edit.view->view_revision, false);
  const auto persistent = combined.TogglePerformance(
      rumble_edit.view->session_id, rumble_edit.view->view_revision);
  const auto choice = combined.RequestBack(
      persistent.view->session_id, persistent.view->view_revision);
  const auto applied = combined.ResolveBack(
      choice.view->session_id, choice.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Apply, 17,
      AlwaysValid, SuccessfulCommit);
  Check(applied.accepted && applied.view && !applied.view->dirty &&
            applied.required_lifecycle ==
                thps::setting_schema::Lifecycle::ProcessRestart &&
            applied.view->restart_required &&
            applied.view->output_gain_baseline == 0.7 &&
            applied.view->rumble_baseline == false,
        "ProcessRestart dominates while both live-preview baselines advance");
}

void TestPartialRestoreReconcilesPromptBeforeRetry() {
  thps::SettingsMenuSession session;
  const auto begun = session.Begin(Snapshot());
  const auto rumble = session.AttachCurrentRunRumble(
      begun->session_id, begun->view_revision, false);
  const auto gain = session.AttachCurrentRunOutputGain(
      rumble.view->session_id, rumble.view->view_revision, 0.25);
  const auto rumble_edit = session.RecordCurrentRunRumblePreview(
      gain.view->session_id, gain.view->view_revision, true);
  const auto gain_edit = session.RecordCurrentRunOutputGainPreview(
      rumble_edit.view->session_id, rumble_edit.view->view_revision, 0.75);
  const auto prompt = session.RequestBack(
      gain_edit.view->session_id, gain_edit.view->view_revision);

  const auto restored_rumble = session.RecordCurrentRunRumblePreview(
      prompt.view->session_id, prompt.view->view_revision, false);
  Check(restored_rumble.accepted && restored_rumble.view &&
            restored_rumble.view->phase ==
                thps::SettingsMenuPhase::AwaitingBackChoice &&
            restored_rumble.view->dirty &&
            restored_rumble.view->rumble_baseline ==
                restored_rumble.view->rumble_preview &&
            restored_rumble.view->output_gain_baseline !=
                restored_rumble.view->output_gain_preview,
        "successful partial restore updates the retained prompt view");
  const auto wrong_direction = session.RecordCurrentRunOutputGainPreview(
      restored_rumble.view->session_id,
      restored_rumble.view->view_revision, 0.5);
  Check(!wrong_direction.accepted && wrong_direction.view &&
            wrong_direction.view->view_revision ==
                restored_rumble.view->view_revision,
        "prompt reconciliation accepts only the exact baseline");
  const auto restored_gain = session.RecordCurrentRunOutputGainPreview(
      restored_rumble.view->session_id,
      restored_rumble.view->view_revision, 0.25);
  Check(restored_gain.accepted && restored_gain.view &&
            !restored_gain.view->dirty,
        "retry can reconcile only the remaining physical domain");
  const auto discarded = session.ResolveBack(
      restored_gain.view->session_id, restored_gain.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Discard, 17,
      AlwaysValid, SuccessfulCommit, false, false);
  Check(discarded.accepted && !discarded.view,
        "a fully reconciled prompt can discard without redundant restores");
}

void TestSubtitlesPreviewApplyDiscardAndCancel() {
  thps::SettingsMenuSession apply;
  const auto begun = apply.Begin(Snapshot());
  const auto attached = apply.AttachCurrentRunSubtitles(
      begun->session_id, begun->view_revision, true);
  const auto changed = apply.RecordCurrentRunSubtitlesPreview(
      attached.view->session_id, attached.view->view_revision, false);
  Check(changed.accepted && changed.view && changed.view->dirty &&
            changed.view->subtitles_baseline == true &&
            changed.view->subtitles_preview == false &&
            apply.CurrentRunSubtitlesRestoreTarget(
                changed.view->session_id, changed.view->view_revision) == true,
        "subtitle state is an exact title-owned preview outside launcher values");
  const auto prompt = apply.RequestBack(changed.view->session_id,
                                        changed.view->view_revision);
  int validations = 0;
  int commits = 0;
  const auto applied = apply.ResolveBack(
      prompt.view->session_id, prompt.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Apply, 17,
      [&](const auto&) {
        ++validations;
        return thps::settings_transaction::ValidationResult{};
      },
      [&](std::uint64_t, const auto&) {
        ++commits;
        return thps::settings_transaction::CommitResult{};
      });
  Check(applied.accepted && !applied.view &&
            applied.required_lifecycle == SubtitlesDefinition().lifecycle &&
            validations == 0 && commits == 0,
        "subtitle-only Apply acknowledges live title state without launcher writes");

  thps::SettingsMenuSession discard;
  const auto next = discard.Begin(Snapshot());
  const auto next_attached = discard.AttachCurrentRunSubtitles(
      next->session_id, next->view_revision, false);
  const auto next_changed = discard.RecordCurrentRunSubtitlesPreview(
      next_attached.view->session_id, next_attached.view->view_revision, true);
  const auto next_prompt = discard.RequestBack(
      next_changed.view->session_id, next_changed.view->view_revision);
  const auto refused = discard.ResolveBack(
      next_prompt.view->session_id, next_prompt.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Discard, 17,
      AlwaysValid, SuccessfulCommit);
  const auto discarded = discard.ResolveBack(
      next_prompt.view->session_id, next_prompt.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Discard, 17,
      AlwaysValid, SuccessfulCommit, false, false, true);
  Check(!refused.accepted && refused.view && refused.diagnostics.size() == 1 &&
            refused.diagnostics.front().stable_id == "video.subtitles" &&
            discarded.accepted && !discarded.view,
        "subtitle Discard requires exact physical baseline restoration");

  thps::SettingsMenuSession cancel;
  const auto cancel_begin = cancel.Begin(Snapshot());
  const auto cancel_attach = cancel.AttachCurrentRunSubtitles(
      cancel_begin->session_id, cancel_begin->view_revision, true);
  const auto cancel_change = cancel.RecordCurrentRunSubtitlesPreview(
      cancel_attach.view->session_id, cancel_attach.view->view_revision, false);
  Check(cancel_change.view && !cancel.Cancel() && cancel.current_view() &&
            cancel.Cancel(false, false, false, true) && !cancel.current_view(),
        "subtitle Cancel cannot leak an unconfirmed live preview");

  thps::SettingsMenuSession recovery;
  const auto recovery_begin = recovery.Begin(Snapshot());
  const auto recovery_attach = recovery.AttachCurrentRunSubtitles(
      recovery_begin->session_id, recovery_begin->view_revision, true);
  const auto recovery_change = recovery.RecordCurrentRunSubtitlesPreview(
      recovery_attach.view->session_id, recovery_attach.view->view_revision,
      false);
  const auto launcher_change = recovery.TogglePerformance(
      recovery_change.view->session_id, recovery_change.view->view_revision);
  const auto recovery_prompt = recovery.RequestBack(
      launcher_change.view->session_id, launcher_change.view->view_revision);
  const auto failed = recovery.ResolveBack(
      recovery_prompt.view->session_id, recovery_prompt.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Apply, 17,
      AlwaysValid,
      [](std::uint64_t, const auto&) {
        thps::settings_transaction::CommitResult result;
        result.diagnostics.push_back({"", "write failed"});
        return result;
      });
  const auto stale = recovery.RecordCurrentRunSubtitlesPreview(
      failed.view->session_id, failed.view->view_revision - 1, true);
  const auto reconciled = recovery.RecordCurrentRunSubtitlesPreview(
      failed.view->session_id, failed.view->view_revision, true);
  Check(failed.view && failed.view->phase ==
            thps::SettingsMenuPhase::AwaitingApplyRecovery &&
            !stale.accepted && reconciled.accepted && reconciled.view &&
            reconciled.view->phase ==
                thps::SettingsMenuPhase::AwaitingApplyRecovery &&
            reconciled.view->subtitles_baseline ==
                reconciled.view->subtitles_preview &&
            reconciled.view->dirty && recovery.Cancel() &&
            !recovery.current_view(),
        "failed mixed Apply permits exact-baseline teardown reconciliation while rejecting stale revisions");
}

void TestTrickStringPreviewApplyDiscardCancelAndMixedRecovery() {
  thps::SettingsMenuSession apply;
  const auto begun = apply.Begin(Snapshot());
  const auto attached = apply.AttachCurrentRunTrickString(
      begun->session_id, begun->view_revision, true);
  const auto stale = apply.RecordCurrentRunTrickStringPreview(
      attached.view->session_id, attached.view->view_revision - 1, false);
  const auto changed = apply.RecordCurrentRunTrickStringPreview(
      attached.view->session_id, attached.view->view_revision, false);
  const auto prompt = apply.RequestBack(changed.view->session_id,
                                        changed.view->view_revision);
  int validations = 0;
  int commits = 0;
  const auto continued = apply.ResolveBack(
      prompt.view->session_id, prompt.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::ContinueEditing, 17,
      [&](const auto&) {
        ++validations;
        return thps::settings_transaction::ValidationResult{};
      },
      [&](std::uint64_t, const auto&) {
        ++commits;
        return thps::settings_transaction::CommitResult{};
      });
  const auto reprompt = apply.RequestBack(
      continued.view->session_id, continued.view->view_revision);
  const auto applied = apply.ResolveBack(
      reprompt.view->session_id, reprompt.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Apply, 17,
      [&](const auto&) {
        ++validations;
        return thps::settings_transaction::ValidationResult{};
      },
      [&](std::uint64_t, const auto&) {
        ++commits;
        return thps::settings_transaction::CommitResult{};
      });
  Check(!stale.accepted && changed.accepted && changed.view &&
            changed.view->trick_string_baseline == true &&
            changed.view->trick_string_preview == false &&
            continued.accepted && continued.view && continued.view->dirty &&
            applied.accepted && !applied.view && validations == 0 &&
            commits == 0 &&
            applied.required_lifecycle == TrickStringDefinition().lifecycle,
        "trick-string Apply and Continue remain title-owned with stale revisions rejected");

  thps::SettingsMenuSession cancel;
  const auto cancel_begin = cancel.Begin(Snapshot());
  const auto cancel_attach = cancel.AttachCurrentRunTrickString(
      cancel_begin->session_id, cancel_begin->view_revision, true);
  const auto cancel_change = cancel.RecordCurrentRunTrickStringPreview(
      cancel_attach.view->session_id, cancel_attach.view->view_revision, false);
  Check(cancel_change.view && !cancel.Cancel() && cancel.current_view() &&
            cancel.Cancel(false, false, false, false, true) &&
            !cancel.current_view(),
        "trick-string Cancel requires exact restoration unless terminating");

  thps::SettingsMenuSession mixed;
  const auto mixed_begin = mixed.Begin(Snapshot());
  const auto trick_attached = mixed.AttachCurrentRunTrickString(
      mixed_begin->session_id, mixed_begin->view_revision, true);
  const auto subtitles_attached = mixed.AttachCurrentRunSubtitles(
      trick_attached.view->session_id, trick_attached.view->view_revision,
      true);
  const auto trick_changed = mixed.RecordCurrentRunTrickStringPreview(
      subtitles_attached.view->session_id,
      subtitles_attached.view->view_revision, false);
  const auto subtitles_changed = mixed.RecordCurrentRunSubtitlesPreview(
      trick_changed.view->session_id, trick_changed.view->view_revision,
      false);
  const auto mixed_prompt = mixed.RequestBack(
      subtitles_changed.view->session_id,
      subtitles_changed.view->view_revision);
  const auto subtitles_restored = mixed.RecordCurrentRunSubtitlesPreview(
      mixed_prompt.view->session_id, mixed_prompt.view->view_revision, true);
  const auto partial = mixed.ResolveBack(
      subtitles_restored.view->session_id,
      subtitles_restored.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Discard, 17,
      AlwaysValid, SuccessfulCommit, false, false, true, false);
  const auto trick_restored = mixed.RecordCurrentRunTrickStringPreview(
      partial.view->session_id, partial.view->view_revision, true);
  const auto discarded = mixed.ResolveBack(
      trick_restored.view->session_id, trick_restored.view->view_revision,
      thps::settings_transaction::DirtyNavigationChoice::Discard, 17,
      AlwaysValid, SuccessfulCommit);
  Check(!partial.accepted && partial.view && partial.view->dirty &&
            trick_restored.accepted && trick_restored.view &&
            !trick_restored.view->dirty && discarded.accepted &&
            !discarded.view,
        "mixed preview rollback retains the prompt until every physical domain reconciles");
}

void TestOutputFitCurrentRunIsImmutableAndRestartOnly() {
  thps::SettingsMenuSession session;
  const auto begun = session.Begin(Snapshot(),
      thps::settings_authority::Values{}, false, true);
  Check(begun && begun->output_fit == "preserve_aspect" &&
            begun->effective_output_fit == "preserve_aspect" &&
            !begun->restart_required,
        "registered true presenter cvar maps to immutable preserve-aspect truth");
  const auto changed = session.CycleOutputFit(
      begun->session_id, begun->view_revision);
  Check(changed.accepted && changed.view &&
            changed.view->output_fit == "stretch" &&
            changed.view->effective_output_fit == "preserve_aspect" &&
            changed.view->restart_required,
        "output-fit draft changes only requested state and requires restart");

  thps::SettingsMenuSession unknown;
  const auto unknown_view = unknown.Begin(Snapshot(), std::nullopt, false,
                                          std::nullopt);
  Check(unknown_view && !unknown_view->effective_output_fit,
        "missing or wrong-type presenter cvar remains Unknown");
}

}  // namespace

int main() {
  TestSubtitlesCompatibilityIgnoresNarrativeWording();
  TestTrickStringCompatibilityIgnoresNarrativeWording();
  TestBrightnessCompatibilityAndPreviewLifecycle();
  TestDraftSurvivesPageReentry();
  TestReplayAndWrongSessionFailClosed();
  TestRoundTripAndCancel();
  TestInvalidSnapshotDoesNotOpenSession();
  TestCleanBackNavigatesWithoutCallbacks();
  TestDirtyBackPromptsAndContinueRetainsDraft();
  TestDiscardClosesWithoutCommit();
  TestApplySuccessEntersRestartChoice();
  TestRestartChoicesAndReplaySafety();
  TestApplyFailuresRetainRecoverableDraft();
  TestDurabilityUncertainApplyReturnsCleanEditingView();
  TestWrongAndStaleBackActionsFailClosed();
  TestShutdownCancelFromPrompt();
  TestDisplayCyclesShareDraftAndReachGameDefault();
  TestDisplayCycleGuardsAndMonitorTopology();
  TestReturningPerformanceToDefaultPreservesDisplayDraft();
  TestDisplayOnlyApplyRequiresRestart();
  TestDisplayCurrentRunRequestIsImmutableAcrossDraftAndCommit();
  TestCurrentRunRumbleBaselineAndVerifiedPreview();
  TestRumbleOnlyApplyUsesTitleLifecycleWithoutLauncherCommit();
  TestRumbleDiscardRequiresVerifiedRestore();
  TestCombinedApplyFailureRetainsRumblePreview();
  TestCombinedRestartIgnoresRumbleLifecycle();
  TestRumbleCancelRequiresRestoreOrTermination();
  TestCurrentRunOutputGainLifecycle();
  TestOutputGainOnlyApplyAndVerifiedRestore();
  TestOutputGainCancelAndCombinedRestart();
  TestPartialRestoreReconcilesPromptBeforeRetry();
  TestSubtitlesPreviewApplyDiscardAndCancel();
  TestTrickStringPreviewApplyDiscardCancelAndMixedRecovery();
  TestOutputFitCurrentRunIsImmutableAndRestartOnly();
  return failures ? 1 : 0;
}
