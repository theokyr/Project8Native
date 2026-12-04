#include "../src/settings_transaction.h"

#include <cstdlib>
#include <iostream>

using namespace thps::settings_transaction;

namespace {

void Check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

ValidationResult AlwaysValid(const Values &) { return {}; }

CommitResult CommitAt(std::uint64_t revision, const Values &requested) {
  return {true, revision + 1, requested, {}, std::nullopt};
}

void TestDistinctStateAndDiscard() {
  Draft draft({7, {{"display.mode", "false"}},
                   {{"display.mode", "true"}}});
  Check(draft.edit({"display.mode", "true"}, AlwaysValid).ok(), "edit valid");
  const auto state = draft.state("display.mode");
  Check(state.baseline == "false", "baseline retained");
  Check(state.requested == "false", "committed request retained");
  Check(state.pending == "true", "pending is distinct");
  Check(!state.preview_applied, "preview is independently absent");
  Check(state.effective == "true", "effective is distinct");
  Check(draft.discard().ok(), "non-preview discard succeeds");
  Check(!draft.dirty(), "discard clears draft");
  Check(draft.state("display.mode").requested == "false",
        "discard never commits");
}

void TestPreviewDiscardRestoresPageEntryBaseline() {
  Draft draft({3, {{"display.mode", "false"}},
                   {{"display.mode", "effective-old"}}});
  draft.edit({"display.mode", "true"}, AlwaysValid);
  draft.mark_preview_applied("display.mode", "true");
  Check(draft.state("display.mode").preview_applied == "true",
        "preview-applied value is distinct");
  Values restored;
  const auto result = draft.discard(
      [&](const Values &baseline, std::span<const std::string> ids) {
        Check(ids.size() == 1 && ids.front() == "display.mode",
              "restore identifies previewed rows");
        restored = baseline;
        return ValidationResult{};
      });
  Check(result.ok() && restored.at("display.mode") == "effective-old",
        "discard restores page-entry effective baseline");
  Check(!draft.dirty() && !draft.state("display.mode").preview_applied,
        "successful restore clears preview and draft");

  draft.edit({"display.mode", "true"}, AlwaysValid);
  draft.mark_preview_applied("display.mode", "true");
  draft.edit({"display.mode", "false"}, AlwaysValid);
  Check(draft.dirty(), "preview differing from baseline remains dirty");
  draft.mark_preview_applied("display.mode", "effective-old");
  Check(!draft.dirty(), "previewing the baseline clears dirty state");

  draft.edit({"display.mode", "true"}, AlwaysValid);
  draft.mark_preview_applied("display.mode", "true");
  Check(!draft.discard().ok(), "preview cannot be silently discarded");
  Check(draft.dirty(), "failed preview restore keeps draft recoverable");
  Check(draft.last_recovery() &&
            draft.last_recovery()->stage == "preview-restore",
        "preview failure leaves breadcrumb");
}

void TestCompositeIsAllOrNothing() {
  Draft draft({1, {{"a", "old"}, {"b", "old"}}, {}});
  const Mutation changes[] = {{"a", "new"}, {"b", "bad"}};
  auto reject_bad = [](const Values &values) {
    ValidationResult result;
    if (values.at("b") == "bad")
      result.diagnostics.push_back({"b", "not supported"});
    return result;
  };
  Check(!draft.edit(changes, reject_bad).ok(), "composite rejected");
  Check(!draft.dirty(), "rejected composite installs no members");

  const Mutation accepted[] = {{"a", "new"}, {"b", "also-new"}};
  Check(draft.edit(accepted, AlwaysValid).ok(), "composite accepted");
  Check(draft.dirty_ids() == std::vector<std::string>({"a", "b"}),
        "composite installs every member");
}

void TestRevisionConflictRetainsDraft() {
  Draft draft({4, {{"a", "old"}}, {{"a", "old"}}});
  draft.edit({"a", "new"}, AlwaysValid);
  bool commit_called = false;
  const auto result = draft.apply(
      5, AlwaysValid, [&](std::uint64_t, const Values &) {
        commit_called = true;
        return CommitResult{};
      });
  Check(result.status == ApplyStatus::RevisionConflict, "conflict reported");
  Check(!commit_called, "conflict cannot call persistence");
  Check(draft.dirty(), "conflict retains pending edits");
  Check(result.recovery && result.recovery->stage == "revision-conflict",
        "conflict leaves recovery breadcrumb");
}

void TestApplyFailureAndSuccess() {
  Draft draft({9, {{"a", "old"}}, {{"a", "effective-old"}}});
  draft.edit({"a", "new"}, AlwaysValid);
  const auto failed = draft.apply(
      9, AlwaysValid, [](std::uint64_t, const Values &) {
        return CommitResult{false, 0, {}, {{"a", "disk full"}}, std::nullopt};
      });
  Check(failed.status == ApplyStatus::CommitFailed, "commit failure reported");
  Check(draft.dirty(), "failed commit retains pending request");
  Check(draft.state("a").effective == "effective-old",
        "failed commit retains effective state");
  Check(failed.recovery && failed.recovery->last_known_good_retained,
        "failed commit records last-known-good recovery");

  const auto applied = draft.apply(9, AlwaysValid, CommitAt);
  Check(applied.applied(), "apply succeeds");
  Check(!draft.dirty(), "success clears pending state");
  Check(draft.baseline_revision() == 10, "success advances revision");
  const auto state = draft.state("a");
  Check(state.baseline == "new" && state.requested == "new" &&
            state.effective == "new" && !state.pending,
        "success advances baseline requested and effective");
}

void TestConcurrentCommitMapsToRevisionConflict() {
  Draft draft({9, {{"a", "old"}}, {{"a", "effective-old"}}});
  draft.edit({"a", "new"}, AlwaysValid);
  const auto conflict = draft.apply(
      9, AlwaysValid, [](std::uint64_t, const Values &) {
        CommitResult result;
        result.diagnostics.push_back({"", "settings changed on disk"});
        result.disposition = CommitDisposition::ConcurrentChange;
        return result;
      });
  Check(conflict.status == ApplyStatus::RevisionConflict &&
            conflict.disposition == CommitDisposition::ConcurrentChange,
        "typed concurrent commit maps to revision conflict");
  Check(draft.dirty() && draft.baseline_revision() == 9 &&
            draft.state("a").pending == "new" &&
            draft.state("a").effective == "effective-old",
        "typed concurrent commit retains the complete draft and baseline");

  const auto ordinary = draft.apply(
      9, AlwaysValid, [](std::uint64_t, const Values &) {
        return CommitResult{false, 0, {}, {{"", "disk full"}}, std::nullopt};
      });
  Check(ordinary.status == ApplyStatus::CommitFailed &&
            ordinary.disposition == CommitDisposition::None && draft.dirty(),
        "ordinary commit failure remains distinct and retains the draft");
}

void TestDurabilityUncertainCommitReconcilesVisibleState() {
  Draft draft({9, {{"a", "old"}}, {{"a", "effective-old"}}});
  draft.edit({"a", "new"}, AlwaysValid);
  const auto uncertain = draft.apply(
      9, AlwaysValid, [](std::uint64_t, const Values &values) {
        CommitResult result;
        result.revision = 10;
        result.effective = values;
        result.diagnostics.push_back({"", "directory durability uncertain"});
        result.disposition = CommitDisposition::DurabilityUncertain;
        return result;
      });
  Check(uncertain.status == ApplyStatus::CommitFailed && uncertain.recovery &&
            uncertain.disposition == CommitDisposition::DurabilityUncertain,
        "durability uncertainty remains a visible failed Apply");
  Check(!draft.dirty() && draft.baseline_revision() == 10 &&
            draft.state("a").baseline == "new" &&
            draft.state("a").requested == "new" &&
            draft.state("a").effective == "new" &&
            !draft.state("a").pending,
        "durability uncertainty reconciles the visible authoritative state");
}

void TestNavigationChoices() {
  Draft draft({2, {{"a", "old"}}, {{"a", "old"}}});
  draft.edit({"a", "new"}, AlwaysValid);
  Check(draft.resolve_navigation(DirtyNavigationChoice::ContinueEditing, 2,
                                 AlwaysValid, CommitAt)
            .status == NavigationStatus::Stay,
        "continue stays without commit");
  Check(draft.dirty(), "continue retains draft across page navigation prompt");
  Check(draft.resolve_navigation(DirtyNavigationChoice::Discard, 2, AlwaysValid,
                                 CommitAt)
            .status == NavigationStatus::Navigate,
        "discard permits navigation");
  Check(!draft.dirty(), "navigation discard clears draft");

  draft.edit({"a", "new"}, AlwaysValid);
  Check(draft.resolve_navigation(DirtyNavigationChoice::Apply, 2, AlwaysValid,
                                 CommitAt)
            .status == NavigationStatus::Navigate,
        "successful apply permits navigation");
}

void TestLifecycleAggregation() {
  using thps::setting_schema::CurrentLauncherSettings;
  using thps::setting_schema::Lifecycle;
  Draft known({0, {{"display.window_size", "720p"}}, {}},
              CurrentLauncherSettings());
  Check(!known.required_lifecycle(), "clean draft has no lifecycle");
  known.edit({"display.window_size", "1080p"}, AlwaysValid);
  Check(known.required_lifecycle() == Lifecycle::ProcessRestart,
        "schema lifecycle is aggregated");

  Draft unknown({0, {{"future.setting", "a"}}, {}});
  unknown.edit({"future.setting", "b"}, AlwaysValid);
  Check(unknown.required_lifecycle() == Lifecycle::ProcessRestart,
        "unknown lifecycle fails safely toward restart");
}

void TestUnsetIsTransactionalAndPreservesOtherEdits() {
  Draft draft({12, {{"display.mode", "true"},
                    {"display.window_size", "720p"}}, {}});
  Check(draft.edit({"display.window_size", "1080p"}, AlwaysValid).ok(),
        "ordinary edit succeeds before unset");
  Check(draft.unset("display.mode", AlwaysValid).ok(),
        "unset accepts sparse game-default state");
  const auto prospective = draft.prospective_requested();
  Check(!prospective.contains("display.mode") &&
            prospective.at("display.window_size") == "1080p" &&
            draft.dirty() && draft.state("display.mode").dirty,
        "unset removes only its key and retains unrelated pending edits");

  const auto rejected = draft.unset(
      "display.window_size", [](const Values&) {
        return ValidationResult{{{"display.window_size", "required"}}};
      });
  Check(!rejected.ok() &&
            draft.prospective_requested().at("display.window_size") == "1080p" &&
            !draft.prospective_requested().contains("display.mode"),
        "rejected unset leaves the complete prospective map unchanged");

  Check(draft.edit({"display.mode", "true"}, AlwaysValid).ok() &&
            !draft.state("display.mode").dirty,
        "editing an unset key back to its baseline clears its tombstone");
}

} // namespace

int main() {
  TestDistinctStateAndDiscard();
  TestPreviewDiscardRestoresPageEntryBaseline();
  TestCompositeIsAllOrNothing();
  TestRevisionConflictRetainsDraft();
  TestApplyFailureAndSuccess();
  TestConcurrentCommitMapsToRevisionConflict();
  TestDurabilityUncertainCommitReconcilesVisibleState();
  TestNavigationChoices();
  TestLifecycleAggregation();
  TestUnsetIsTransactionalAndPreservesOtherEdits();
  std::cout << "settings transaction tests passed\n";
}
