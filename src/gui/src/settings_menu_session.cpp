#include "settings_menu_session.h"

#include "setting_schema.h"

#include <cmath>
#include <string>
#include <utility>

namespace thps {
namespace {

constexpr char kPerformanceId[] = "graphics.performance_preset";
constexpr char kWindowSizeId[] = "display.window_size";
constexpr char kMonitorId[] = "display.monitor";
constexpr char kFullscreenId[] = "display.mode";
constexpr char kOutputFitId[] = "display.output_fit";
constexpr char kRumbleId[] = "controls.rumble";
constexpr char kSubtitlesId[] = "video.subtitles";
constexpr char kTrickStringId[] = "hud.trick_string";
constexpr char kBrightnessId[] = "display.brightness";

const setting_schema::SettingDefinition* RumbleDefinition() {
  const auto found = setting_schema::LookupProductSetting(kRumbleId);
  if (!found || found->matched_alias || !found->definition ||
      found->definition->stable_id != kRumbleId ||
      found->definition->value_type != setting_schema::ValueType::Boolean ||
      found->definition->widget != setting_schema::Widget::Toggle ||
      found->definition->validator != setting_schema::Validator::Boolean ||
      found->definition->default_value.semantics !=
          setting_schema::DefaultSemantics::RuntimeDefault ||
      found->definition->default_value.value != "unset" ||
      found->definition->owner != setting_schema::Owner::Title ||
      found->definition->scope != setting_schema::Scope::SaveSlot ||
      found->definition->lifecycle != setting_schema::Lifecycle::Previewable ||
      found->definition->capability_predicate !=
          "verified_live_title_readback" ||
      found->definition->title_binding !=
          "globalinfo.options.controllerpreferences[0].vibrationon" ||
      found->definition->requested_effective !=
          setting_schema::RequestedEffectivePresentation::
              RequestedAndEffective)
    return nullptr;
  return found->definition;
}

SettingsMenuActionResult MissingRumbleDefinition(
    std::optional<SettingsMenuView> view) {
  return {false, std::move(view),
          {{kRumbleId, "title rumble schema definition is unavailable"}}};
}

const setting_schema::SettingDefinition* SubtitlesDefinition() {
  const auto found = setting_schema::LookupProductSetting(kSubtitlesId);
  if (!found || found->matched_alias || !found->definition ||
      !settings_menu_detail::IsCompatibleSubtitlesDefinition(
          *found->definition))
    return nullptr;
  return found->definition;
}

SettingsMenuActionResult MissingSubtitlesDefinition(
    std::optional<SettingsMenuView> view) {
  return {false, std::move(view),
          {{kSubtitlesId, "title subtitle schema definition is unavailable"}}};
}

const setting_schema::SettingDefinition* TrickStringDefinition() {
  const auto found = setting_schema::LookupProductSetting(kTrickStringId);
  if (!found || found->matched_alias || !found->definition ||
      !settings_menu_detail::IsCompatibleTrickStringDefinition(
          *found->definition))
    return nullptr;
  return found->definition;
}

SettingsMenuActionResult MissingTrickStringDefinition(
    std::optional<SettingsMenuView> view) {
  return {false, std::move(view),
          {{kTrickStringId,
            "title HUD trick-string schema definition is unavailable"}}};
}

const setting_schema::SettingDefinition* BrightnessDefinition() {
  const auto found = setting_schema::LookupProductSetting(kBrightnessId);
  if (!found || found->matched_alias || !found->definition ||
      !settings_menu_detail::IsCompatibleBrightnessDefinition(
          *found->definition))
    return nullptr;
  return found->definition;
}

SettingsMenuActionResult MissingBrightnessDefinition(
    std::optional<SettingsMenuView> view) {
  return {false, std::move(view),
          {{kBrightnessId,
            "title brightness schema definition is unavailable"}}};
}

ApplyRecoveryKind ClassifyApplyRecovery(
    const settings_transaction::ApplyResult& apply) {
  if (apply.status == settings_transaction::ApplyStatus::RevisionConflict)
    return ApplyRecoveryKind::RevisionConflict;
  if (apply.disposition ==
      settings_transaction::CommitDisposition::DurabilityUncertain)
    return ApplyRecoveryKind::DurabilityUncertain;
  return ApplyRecoveryKind::SaveFailed;
}

settings_transaction::ValidationResult ValidateSetting(
    std::string_view stable_id,
    const settings_transaction::Values& values) {
  const auto found = values.find(stable_id);
  if (found == values.end() ||
      setting_schema::NormalizeCurrentLauncherScalar(stable_id,
                                                     found->second))
    return {};
  return {{{std::string(stable_id), "invalid requested setting value"}}};
}

}  // namespace

bool settings_menu_detail::IsCompatibleSubtitlesDefinition(
    const setting_schema::SettingDefinition& definition) noexcept {
  return definition.stable_id == kSubtitlesId &&
         definition.value_type == setting_schema::ValueType::Boolean &&
         definition.widget == setting_schema::Widget::Toggle &&
         definition.validator == setting_schema::Validator::Boolean &&
         definition.default_value.semantics ==
             setting_schema::DefaultSemantics::RuntimeDefault &&
         definition.owner == setting_schema::Owner::Title &&
         definition.scope == setting_schema::Scope::SaveSlot &&
         definition.lifecycle == setting_schema::Lifecycle::Previewable &&
         definition.requested_effective ==
             setting_schema::RequestedEffectivePresentation::RequestedOnly;
}

bool settings_menu_detail::IsCompatibleTrickStringDefinition(
    const setting_schema::SettingDefinition& definition) noexcept {
  return definition.stable_id == kTrickStringId &&
         definition.value_type == setting_schema::ValueType::Boolean &&
         definition.widget == setting_schema::Widget::Toggle &&
         definition.validator == setting_schema::Validator::Boolean &&
         definition.default_value.semantics ==
             setting_schema::DefaultSemantics::ProductDefault &&
         definition.default_value.value == "true" &&
         definition.owner == setting_schema::Owner::Title &&
         definition.scope == setting_schema::Scope::SaveSlot &&
         definition.lifecycle == setting_schema::Lifecycle::Previewable &&
         definition.capability_predicate ==
             "verified_live_title_global_flag_readback" &&
         definition.requested_effective ==
             setting_schema::RequestedEffectivePresentation::
                 RequestedAndEffective;
}

bool settings_menu_detail::IsCompatibleBrightnessDefinition(
    const setting_schema::SettingDefinition& definition) noexcept {
  if (definition.stable_id != kBrightnessId ||
      definition.allowed_values.size() != 11)
    return false;
  for (std::size_t value = 0; value < definition.allowed_values.size();
       ++value) {
    if (definition.allowed_values[value] != std::to_string(value))
      return false;
  }
  return definition.value_type == setting_schema::ValueType::Integer &&
         definition.widget == setting_schema::Widget::Cycle &&
         definition.validator == setting_schema::Validator::AllowedValues &&
         definition.default_value.semantics ==
             setting_schema::DefaultSemantics::ProductDefault &&
         definition.default_value.value == "5" &&
         definition.owner == setting_schema::Owner::Title &&
         definition.scope == setting_schema::Scope::Session &&
         definition.lifecycle == setting_schema::Lifecycle::Previewable &&
         definition.capability_predicate == "verified_live_title_readback" &&
         definition.requested_effective ==
             setting_schema::RequestedEffectivePresentation::
                 RequestedAndEffective;
}

std::optional<SettingsMenuView> SettingsMenuSession::Begin(
    settings_transaction::Snapshot snapshot) {
  return Begin(std::move(snapshot), std::nullopt);
}

std::optional<SettingsMenuView> SettingsMenuSession::Begin(
    settings_transaction::Snapshot snapshot,
    std::optional<settings_authority::Values> startup_effective,
    bool display_startup_effective_known,
    std::optional<bool> current_run_present_letterbox) {
  if (draft_)
    return MakeView();

  if (!model_.Refresh(snapshot, {}, startup_effective,
                      display_startup_effective_known))
    return std::nullopt;

  baseline_ = snapshot;
  startup_effective_ = std::move(startup_effective);
  display_startup_effective_known_ = display_startup_effective_known;
  const auto output_fit_definition =
      setting_schema::LookupCurrentLauncherSetting(kOutputFitId);
  if (current_run_present_letterbox && output_fit_definition &&
      setting_schema::IsLauncherOutputFitContract(
          *output_fit_definition->definition)) {
    current_run_output_fit_ = *current_run_present_letterbox
                                  ? "preserve_aspect"
                                  : "stretch";
  } else {
    current_run_output_fit_.reset();
  }
  draft_.emplace(std::move(snapshot), setting_schema::CurrentLauncherSettings());
  session_id_ = next_session_id_++;
  view_revision_ = 1;
  phase_ = SettingsMenuPhase::Editing;
  restart_required_ = false;
  apply_recovery_.reset();
  return MakeView();
}

std::optional<SettingsMenuView> SettingsMenuSession::current_view() const {
  if (!draft_)
    return std::nullopt;
  return MakeView();
}

SettingsMenuActionResult SettingsMenuSession::TogglePerformance(
    std::uint64_t session_id, std::uint64_t view_revision) {
  return ApplyModelProposal(session_id, view_revision, kPerformanceId,
                            model_.CyclePerformance());
}

SettingsMenuActionResult SettingsMenuSession::CycleOutputFit(
    std::uint64_t session_id, std::uint64_t view_revision) {
  return ApplyModelProposal(session_id, view_revision, kOutputFitId,
                            model_.CycleOutputFit());
}

SettingsMenuActionResult SettingsMenuSession::AttachCurrentRunRumble(
    std::uint64_t session_id, std::uint64_t view_revision, bool observed) {
  if (!draft_ || session_id != session_id_)
    return {};
  const auto* definition = RumbleDefinition();
  if (!definition)
    return MissingRumbleDefinition(MakeView());
  if (view_revision != view_revision_ || phase_ != SettingsMenuPhase::Editing)
    return {false, MakeView(), {}};
  if (rumble_.attached())
    return {true, MakeView(), {}, SettingsMenuActionStatus::Stay};
  rumble_.attach(observed);
  ++view_revision_;
  return {true, MakeView(), {}, SettingsMenuActionStatus::Updated,
          {}, definition->lifecycle};
}

SettingsMenuActionResult SettingsMenuSession::RecordCurrentRunRumblePreview(
    std::uint64_t session_id, std::uint64_t view_revision, bool observed) {
  if (!draft_ || session_id != session_id_)
    return {};
  const auto* definition = RumbleDefinition();
  if (!definition)
    return MissingRumbleDefinition(MakeView());
  const bool restoring_exact_baseline =
      (phase_ == SettingsMenuPhase::AwaitingBackChoice ||
       phase_ == SettingsMenuPhase::AwaitingApplyRecovery) &&
      rumble_.baseline &&
      observed == *rumble_.baseline;
  if (view_revision != view_revision_ ||
      (phase_ != SettingsMenuPhase::Editing && !restoring_exact_baseline) ||
      !rumble_.attached())
    return {false, MakeView(), {}};
  rumble_.record(observed);
  ++view_revision_;
  return {true, MakeView(), {}, SettingsMenuActionStatus::Updated,
          {}, definition->lifecycle};
}

std::optional<bool> SettingsMenuSession::CurrentRunRumbleRestoreTarget(
    std::uint64_t session_id, std::uint64_t view_revision) const {
  if (!draft_ || session_id != session_id_ || view_revision != view_revision_ ||
      !rumble_.attached())
    return std::nullopt;
  return rumble_.restore_target();
}

SettingsMenuActionResult SettingsMenuSession::AttachCurrentRunOutputGain(
    std::uint64_t session_id, std::uint64_t view_revision, double observed) {
  if (!draft_ || session_id != session_id_)
    return {};
  if (view_revision != view_revision_ || phase_ != SettingsMenuPhase::Editing)
    return {false, MakeView(), {}};
  if (!std::isfinite(observed) || observed < 0.0 || observed > 1.0)
    return {false, MakeView(),
            {{"audio.output_gain", "invalid current-run output gain"}}};
  if (output_gain_.attached())
    return {true, MakeView(), {}, SettingsMenuActionStatus::Stay};
  output_gain_.attach(observed);
  ++view_revision_;
  return {true, MakeView(), {}, SettingsMenuActionStatus::Updated,
          {}, setting_schema::Lifecycle::Previewable};
}

SettingsMenuActionResult SettingsMenuSession::RecordCurrentRunOutputGainPreview(
    std::uint64_t session_id, std::uint64_t view_revision, double observed) {
  if (!draft_ || session_id != session_id_)
    return {};
  if (!std::isfinite(observed) || observed < 0.0 || observed > 1.0)
    return {false, MakeView(),
            {{"audio.output_gain", "invalid current-run output gain"}}};
  const bool restoring_exact_baseline =
      (phase_ == SettingsMenuPhase::AwaitingBackChoice ||
       phase_ == SettingsMenuPhase::AwaitingApplyRecovery) &&
      output_gain_.baseline && observed == *output_gain_.baseline;
  if (view_revision != view_revision_ ||
      (phase_ != SettingsMenuPhase::Editing && !restoring_exact_baseline) ||
      !output_gain_.attached())
    return {false, MakeView(), {}};
  output_gain_.record(observed);
  ++view_revision_;
  return {true, MakeView(), {}, SettingsMenuActionStatus::Updated,
          {}, setting_schema::Lifecycle::Previewable};
}

std::optional<double> SettingsMenuSession::CurrentRunOutputGainRestoreTarget(
    std::uint64_t session_id, std::uint64_t view_revision) const {
  if (!draft_ || session_id != session_id_ || view_revision != view_revision_ ||
      !output_gain_.attached())
    return std::nullopt;
  return output_gain_.restore_target();
}

SettingsMenuActionResult SettingsMenuSession::AttachCurrentRunSubtitles(
    std::uint64_t session_id, std::uint64_t view_revision, bool observed) {
  if (!draft_ || session_id != session_id_)
    return {};
  const auto* definition = SubtitlesDefinition();
  if (!definition)
    return MissingSubtitlesDefinition(MakeView());
  if (view_revision != view_revision_ || phase_ != SettingsMenuPhase::Editing)
    return {false, MakeView(), {}};
  if (subtitles_.attached())
    return {true, MakeView(), {}, SettingsMenuActionStatus::Stay};
  subtitles_.attach(observed);
  ++view_revision_;
  return {true, MakeView(), {}, SettingsMenuActionStatus::Updated,
          {}, definition->lifecycle};
}

SettingsMenuActionResult SettingsMenuSession::RecordCurrentRunSubtitlesPreview(
    std::uint64_t session_id, std::uint64_t view_revision, bool observed) {
  if (!draft_ || session_id != session_id_)
    return {};
  const auto* definition = SubtitlesDefinition();
  if (!definition)
    return MissingSubtitlesDefinition(MakeView());
  const bool restoring_exact_baseline =
      (phase_ == SettingsMenuPhase::AwaitingBackChoice ||
       phase_ == SettingsMenuPhase::AwaitingApplyRecovery) &&
      subtitles_.baseline &&
      observed == *subtitles_.baseline;
  if (view_revision != view_revision_ ||
      (phase_ != SettingsMenuPhase::Editing && !restoring_exact_baseline) ||
      !subtitles_.attached())
    return {false, MakeView(), {}};
  subtitles_.record(observed);
  ++view_revision_;
  return {true, MakeView(), {}, SettingsMenuActionStatus::Updated,
          {}, definition->lifecycle};
}

std::optional<bool> SettingsMenuSession::CurrentRunSubtitlesRestoreTarget(
    std::uint64_t session_id, std::uint64_t view_revision) const {
  if (!draft_ || session_id != session_id_ || view_revision != view_revision_ ||
      !subtitles_.attached())
    return std::nullopt;
  return subtitles_.restore_target();
}

SettingsMenuActionResult SettingsMenuSession::AttachCurrentRunTrickString(
    std::uint64_t session_id, std::uint64_t view_revision, bool observed) {
  if (!draft_ || session_id != session_id_)
    return {};
  const auto* definition = TrickStringDefinition();
  if (!definition)
    return MissingTrickStringDefinition(MakeView());
  if (view_revision != view_revision_ || phase_ != SettingsMenuPhase::Editing)
    return {false, MakeView(), {}};
  if (trick_string_.attached())
    return {true, MakeView(), {}, SettingsMenuActionStatus::Stay};
  trick_string_.attach(observed);
  ++view_revision_;
  return {true, MakeView(), {}, SettingsMenuActionStatus::Updated,
          {}, definition->lifecycle};
}

SettingsMenuActionResult SettingsMenuSession::RecordCurrentRunTrickStringPreview(
    std::uint64_t session_id, std::uint64_t view_revision, bool observed) {
  if (!draft_ || session_id != session_id_)
    return {};
  const auto* definition = TrickStringDefinition();
  if (!definition)
    return MissingTrickStringDefinition(MakeView());
  const bool restoring_exact_baseline =
      (phase_ == SettingsMenuPhase::AwaitingBackChoice ||
       phase_ == SettingsMenuPhase::AwaitingApplyRecovery) &&
      trick_string_.baseline && observed == *trick_string_.baseline;
  if (view_revision != view_revision_ ||
      (phase_ != SettingsMenuPhase::Editing && !restoring_exact_baseline) ||
      !trick_string_.attached())
    return {false, MakeView(), {}};
  trick_string_.record(observed);
  ++view_revision_;
  return {true, MakeView(), {}, SettingsMenuActionStatus::Updated,
          {}, definition->lifecycle};
}

std::optional<bool> SettingsMenuSession::CurrentRunTrickStringRestoreTarget(
    std::uint64_t session_id, std::uint64_t view_revision) const {
  if (!draft_ || session_id != session_id_ || view_revision != view_revision_ ||
      !trick_string_.attached())
    return std::nullopt;
  return trick_string_.restore_target();
}

SettingsMenuActionResult SettingsMenuSession::AttachCurrentRunBrightness(
    std::uint64_t session_id, std::uint64_t view_revision, int observed) {
  if (!draft_ || session_id != session_id_)
    return {};
  const auto* definition = BrightnessDefinition();
  if (!definition)
    return MissingBrightnessDefinition(MakeView());
  if (observed < 0 || observed > 10)
    return {false, MakeView(),
            {{kBrightnessId, "invalid current-run brightness"}}};
  if (view_revision != view_revision_ || phase_ != SettingsMenuPhase::Editing)
    return {false, MakeView(), {}};
  if (brightness_.attached())
    return {true, MakeView(), {}, SettingsMenuActionStatus::Stay};
  brightness_.attach(observed);
  ++view_revision_;
  return {true, MakeView(), {}, SettingsMenuActionStatus::Updated,
          {}, definition->lifecycle};
}

SettingsMenuActionResult
SettingsMenuSession::RecordCurrentRunBrightnessPreview(
    std::uint64_t session_id, std::uint64_t view_revision, int observed) {
  if (!draft_ || session_id != session_id_)
    return {};
  const auto* definition = BrightnessDefinition();
  if (!definition)
    return MissingBrightnessDefinition(MakeView());
  if (observed < 0 || observed > 10)
    return {false, MakeView(),
            {{kBrightnessId, "invalid current-run brightness"}}};
  const bool restoring_exact_baseline =
      (phase_ == SettingsMenuPhase::AwaitingBackChoice ||
       phase_ == SettingsMenuPhase::AwaitingApplyRecovery) &&
      brightness_.baseline && observed == *brightness_.baseline;
  if (view_revision != view_revision_ ||
      (phase_ != SettingsMenuPhase::Editing && !restoring_exact_baseline) ||
      !brightness_.attached())
    return {false, MakeView(), {}};
  brightness_.record(observed);
  if (restoring_exact_baseline)
    brightness_restore_required_ = false;
  ++view_revision_;
  return {true, MakeView(), {}, SettingsMenuActionStatus::Updated,
          {}, definition->lifecycle};
}

SettingsMenuActionResult
SettingsMenuSession::MarkCurrentRunBrightnessRestoreRequired(
    std::uint64_t session_id, std::uint64_t view_revision,
    std::optional<int> observed) {
  if (!draft_ || session_id != session_id_ || view_revision != view_revision_ ||
      !brightness_.attached() ||
      (phase_ != SettingsMenuPhase::Editing &&
       phase_ != SettingsMenuPhase::AwaitingBackChoice &&
       phase_ != SettingsMenuPhase::AwaitingApplyRecovery) ||
      (observed && (*observed < 0 || *observed > 10)))
    return {false, MakeView(), {}};
  if (observed)
    brightness_.record(*observed);
  brightness_restore_required_ = true;
  ++view_revision_;
  return {true, MakeView(), {}, SettingsMenuActionStatus::Updated,
          {}, setting_schema::Lifecycle::Previewable};
}

std::optional<int> SettingsMenuSession::CurrentRunBrightnessRestoreTarget(
    std::uint64_t session_id, std::uint64_t view_revision) const {
  if (!draft_ || session_id != session_id_ || view_revision != view_revision_ ||
      !brightness_.attached())
    return std::nullopt;
  return brightness_restore_required_ ? brightness_.baseline
                                      : brightness_.restore_target();
}

SettingsMenuActionResult SettingsMenuSession::ApplyModelProposal(
    std::uint64_t session_id, std::uint64_t view_revision,
    std::string_view stable_id, ModelEditResult proposal) {
  if (!draft_ || session_id != session_id_)
    return {};
  if (view_revision != view_revision_ || phase_ != SettingsMenuPhase::Editing)
    return {false, MakeView(), {}};
  if (!proposal.ok())
    return {false, MakeView(), proposal.diagnostics()};

  const auto proposed = proposal.values().find(stable_id);
  const auto validate = [stable_id](const auto& values) {
    return ValidateSetting(stable_id, values);
  };
  auto validation = proposed == proposal.values().end()
                        ? draft_->unset(std::string(stable_id), validate)
                        : draft_->edit({std::string(stable_id), proposed->second},
                                       validate);
  if (!validation.ok())
    return {false, MakeView(), std::move(validation.diagnostics)};

  settings_transaction::Snapshot prospective{
      baseline_->revision, draft_->prospective_requested(),
      baseline_->effective};
  if (!model_.Refresh(prospective, {}, startup_effective_,
                      display_startup_effective_known_))
    return {false, MakeView(),
            {{std::string(stable_id),
              "prospective settings model was rejected"}}};
  ++view_revision_;
  return {true, MakeView(), {}, SettingsMenuActionStatus::Updated};
}

SettingsMenuActionResult SettingsMenuSession::CycleWindowSize(
    std::uint64_t session_id, std::uint64_t view_revision) {
  return ApplyModelProposal(session_id, view_revision, kWindowSizeId,
                            model_.CycleWindowSize());
}

SettingsMenuActionResult SettingsMenuSession::CycleMonitor(
    std::uint64_t session_id, std::uint64_t view_revision,
    const std::vector<DisplayOption>& displays) {
  return ApplyModelProposal(session_id, view_revision, kMonitorId,
                            model_.CycleMonitor(displays));
}

SettingsMenuActionResult SettingsMenuSession::CycleFullscreen(
    std::uint64_t session_id, std::uint64_t view_revision) {
  return ApplyModelProposal(session_id, view_revision, kFullscreenId,
                            model_.CycleFullscreen());
}

SettingsMenuActionResult SettingsMenuSession::RequestBack(
    std::uint64_t session_id, std::uint64_t view_revision) {
  if (!draft_ || session_id != session_id_)
    return {};
  if (view_revision != view_revision_ ||
      phase_ != SettingsMenuPhase::Editing)
    return {false, MakeView(), {}};

  if (!draft_->dirty() && !rumble_.dirty() && !output_gain_.dirty() &&
      !subtitles_.dirty() && !trick_string_.dirty() && !brightness_.dirty() &&
      !brightness_restore_required_) {
    Close();
    return {true, std::nullopt, {}, SettingsMenuActionStatus::Navigate};
  }

  phase_ = SettingsMenuPhase::AwaitingBackChoice;
  ++view_revision_;
  return {true, MakeView(), {}, SettingsMenuActionStatus::Prompt};
}

SettingsMenuActionResult SettingsMenuSession::ResolveBack(
    std::uint64_t session_id, std::uint64_t view_revision,
    settings_transaction::DirtyNavigationChoice choice,
    std::uint64_t current_revision,
    const settings_transaction::Validator& prevalidate,
    const settings_transaction::Committer& commit,
    bool rumble_restore_confirmed,
    bool output_gain_restore_confirmed,
    bool subtitles_restore_confirmed,
    bool trick_string_restore_confirmed,
    bool brightness_restore_confirmed) {
  if (!draft_ || session_id != session_id_)
    return {};
  if (view_revision != view_revision_ ||
      phase_ != SettingsMenuPhase::AwaitingBackChoice)
    return {false, MakeView(), {}};

  if (choice == settings_transaction::DirtyNavigationChoice::ContinueEditing) {
    phase_ = SettingsMenuPhase::Editing;
    ++view_revision_;
    return {true, MakeView(), {}, SettingsMenuActionStatus::Stay};
  }

  const bool rumble_dirty = rumble_.dirty();
  const bool output_gain_dirty = output_gain_.dirty();
  const bool subtitles_dirty = subtitles_.dirty();
  const bool trick_string_dirty = trick_string_.dirty();
  const bool brightness_dirty =
      brightness_.dirty() || brightness_restore_required_;
  if (choice == settings_transaction::DirtyNavigationChoice::Apply &&
      brightness_restore_required_) {
    return {false, MakeView(),
            {{kBrightnessId,
              "exact brightness rollback is required after an uncertain mutation"}},
            SettingsMenuActionStatus::Stay, {},
            setting_schema::Lifecycle::Previewable};
  }
  if (choice == settings_transaction::DirtyNavigationChoice::Discard &&
      rumble_dirty && !rumble_restore_confirmed) {
    const auto* rumble_definition = RumbleDefinition();
    if (!rumble_definition)
      return MissingRumbleDefinition(MakeView());
    return {false, MakeView(),
            {{std::string(rumble_definition->stable_id),
              "verified current-run rumble restoration is required"}},
            SettingsMenuActionStatus::Stay,
            {}, rumble_definition->lifecycle};
  }
  if (choice == settings_transaction::DirtyNavigationChoice::Discard &&
      output_gain_dirty && !output_gain_restore_confirmed) {
    return {false, MakeView(),
            {{"audio.output_gain",
              "verified current-run output gain restoration is required"}},
            SettingsMenuActionStatus::Stay,
            {}, setting_schema::Lifecycle::Previewable};
  }
  if (choice == settings_transaction::DirtyNavigationChoice::Discard &&
      subtitles_dirty && !subtitles_restore_confirmed) {
    const auto* definition = SubtitlesDefinition();
    if (!definition)
      return MissingSubtitlesDefinition(MakeView());
    return {false, MakeView(),
            {{std::string(definition->stable_id),
              "verified current-run subtitle restoration is required"}},
            SettingsMenuActionStatus::Stay, {}, definition->lifecycle};
  }
  if (choice == settings_transaction::DirtyNavigationChoice::Discard &&
      trick_string_dirty && !trick_string_restore_confirmed) {
    const auto* definition = TrickStringDefinition();
    if (!definition)
      return MissingTrickStringDefinition(MakeView());
    return {false, MakeView(),
            {{std::string(definition->stable_id),
              "verified current-run HUD trick-string restoration is required"}},
            SettingsMenuActionStatus::Stay, {}, definition->lifecycle};
  }
  if (choice == settings_transaction::DirtyNavigationChoice::Discard &&
      brightness_dirty && !brightness_restore_confirmed) {
    const auto* definition = BrightnessDefinition();
    if (!definition)
      return MissingBrightnessDefinition(MakeView());
    return {false, MakeView(),
            {{std::string(definition->stable_id),
              "verified current-run brightness restoration is required"}},
            SettingsMenuActionStatus::Stay, {}, definition->lifecycle};
  }

  const auto lifecycle = draft_->required_lifecycle();
  auto navigation = draft_->resolve_navigation(choice, current_revision,
                                                prevalidate, commit);
  if (navigation.status == settings_transaction::NavigationStatus::Navigate) {
    if (choice == settings_transaction::DirtyNavigationChoice::Apply &&
        lifecycle == setting_schema::Lifecycle::ProcessRestart) {
      auto reconciled = draft_->snapshot();
      if (!model_.Refresh(reconciled, {}, startup_effective_,
                          display_startup_effective_known_))
        return {false, MakeView(),
                {{kPerformanceId, "committed settings model was rejected"}},
                SettingsMenuActionStatus::Stay, std::move(navigation.apply)};
      baseline_ = std::move(reconciled);
      if (rumble_dirty)
        rumble_.acknowledge();
      if (output_gain_dirty)
        output_gain_.acknowledge();
      if (subtitles_dirty)
        subtitles_.acknowledge();
      if (trick_string_dirty)
        trick_string_.acknowledge();
      if (brightness_dirty)
        brightness_.acknowledge();
      brightness_restore_required_ = false;
      // Reaching this branch proves that at least one successfully committed
      // setting requires a process restart. This includes Display settings,
      // whose effective startup value is intentionally not synthesized.
      restart_required_ = true;
      phase_ = SettingsMenuPhase::AwaitingRestartChoice;
      ++view_revision_;
      return {true, MakeView(), {}, SettingsMenuActionStatus::Prompt,
              std::move(navigation.apply), lifecycle};
    }
    std::optional<setting_schema::Lifecycle> completed_lifecycle = lifecycle;
    if (!completed_lifecycle && rumble_dirty) {
      const auto* rumble_definition = RumbleDefinition();
      if (!rumble_definition)
        return MissingRumbleDefinition(MakeView());
      completed_lifecycle = rumble_definition->lifecycle;
    } else if (!completed_lifecycle && output_gain_dirty) {
      completed_lifecycle = setting_schema::Lifecycle::Previewable;
    } else if (!completed_lifecycle && subtitles_dirty) {
      const auto* definition = SubtitlesDefinition();
      if (!definition)
        return MissingSubtitlesDefinition(MakeView());
      completed_lifecycle = definition->lifecycle;
    } else if (!completed_lifecycle && trick_string_dirty) {
      const auto* definition = TrickStringDefinition();
      if (!definition)
        return MissingTrickStringDefinition(MakeView());
      completed_lifecycle = definition->lifecycle;
    } else if (!completed_lifecycle && brightness_dirty) {
      const auto* definition = BrightnessDefinition();
      if (!definition)
        return MissingBrightnessDefinition(MakeView());
      completed_lifecycle = definition->lifecycle;
    }
    if (rumble_dirty)
      rumble_.acknowledge();
    if (output_gain_dirty)
      output_gain_.acknowledge();
    if (subtitles_dirty)
      subtitles_.acknowledge();
    if (trick_string_dirty)
      trick_string_.acknowledge();
    if (brightness_dirty)
      brightness_.acknowledge();
    brightness_restore_required_ = false;
    Close();
    return {true, std::nullopt, {}, SettingsMenuActionStatus::Navigate,
            std::move(navigation.apply),
            choice == settings_transaction::DirtyNavigationChoice::Apply
                ? completed_lifecycle : std::nullopt};
  }

  if (!draft_->dirty()) {
    auto reconciled = draft_->snapshot();
    if (!model_.Refresh(reconciled, {}, startup_effective_,
                        display_startup_effective_known_))
      return {false, MakeView(),
              {{kPerformanceId, "reconciled settings model was rejected"}},
              SettingsMenuActionStatus::Stay, std::move(navigation.apply),
              std::nullopt};
    baseline_ = std::move(reconciled);
  }
  apply_recovery_ = ClassifyApplyRecovery(navigation.apply);
  phase_ = SettingsMenuPhase::AwaitingApplyRecovery;
  ++view_revision_;
  auto diagnostics = navigation.apply.diagnostics;
  return {true, MakeView(), std::move(diagnostics),
          SettingsMenuActionStatus::Prompt, std::move(navigation.apply),
          std::nullopt, apply_recovery_};
}

SettingsMenuActionResult SettingsMenuSession::ResolveRestart(
    std::uint64_t session_id, std::uint64_t view_revision,
    RestartChoice choice, const RestartRequester& request_restart) {
  if (!draft_ || session_id != session_id_)
    return {};
  if (view_revision != view_revision_ ||
      phase_ != SettingsMenuPhase::AwaitingRestartChoice)
    return {false, MakeView(), {}};

  if (choice == RestartChoice::Review) {
    phase_ = SettingsMenuPhase::ReviewingRestart;
    ++view_revision_;
    return {true, MakeView(), {}, SettingsMenuActionStatus::Stay};
  }
  if (choice == RestartChoice::Later) {
    Close();
    return {true, std::nullopt, {}, SettingsMenuActionStatus::Navigate};
  }
  if (!request_restart || !request_restart()) {
    ++view_revision_;
    std::vector<settings_transaction::Diagnostic> diagnostics;
    diagnostics.push_back(
        {{}, "restart is unavailable; settings remain saved"});
    return {true, MakeView(), std::move(diagnostics),
            SettingsMenuActionStatus::RestartUnavailable};
  }
  Close();
  return {true, std::nullopt, {}, SettingsMenuActionStatus::RestartAccepted};
}

SettingsMenuActionResult SettingsMenuSession::ReviewBack(
    std::uint64_t session_id, std::uint64_t view_revision) {
  if (!draft_ || session_id != session_id_)
    return {};
  if (view_revision != view_revision_ ||
      phase_ != SettingsMenuPhase::ReviewingRestart)
    return {false, MakeView(), {}};
  phase_ = SettingsMenuPhase::AwaitingRestartChoice;
  ++view_revision_;
  return {true, MakeView(), {}, SettingsMenuActionStatus::Stay};
}

SettingsMenuActionResult SettingsMenuSession::ResolveApplyRecovery(
    std::uint64_t session_id, std::uint64_t view_revision) {
  if (!draft_ || session_id != session_id_)
    return {};
  if (view_revision != view_revision_ ||
      phase_ != SettingsMenuPhase::AwaitingApplyRecovery || !apply_recovery_)
    return {false, MakeView(), {}};
  phase_ = SettingsMenuPhase::Editing;
  apply_recovery_.reset();
  ++view_revision_;
  return {true, MakeView(), {}, SettingsMenuActionStatus::Stay};
}

bool SettingsMenuSession::Cancel(bool rumble_restore_confirmed,
                                 bool session_terminating,
                                 bool output_gain_restore_confirmed,
                                 bool subtitles_restore_confirmed,
                                 bool trick_string_restore_confirmed,
                                 bool brightness_restore_confirmed) {
  if (!draft_)
    return false;
  if (!session_terminating &&
      ((rumble_.dirty() && !rumble_restore_confirmed) ||
       (output_gain_.dirty() && !output_gain_restore_confirmed) ||
       (subtitles_.dirty() && !subtitles_restore_confirmed) ||
       (trick_string_.dirty() && !trick_string_restore_confirmed) ||
       ((brightness_.dirty() || brightness_restore_required_) &&
        !brightness_restore_confirmed)))
    return false;
  const auto result = draft_->discard();
  if (!result.ok())
    return false;
  Close();
  return true;
}

void SettingsMenuSession::Close() {
  draft_.reset();
  baseline_.reset();
  model_ = {};
  session_id_ = 0;
  view_revision_ = 0;
  phase_ = SettingsMenuPhase::Editing;
  startup_effective_.reset();
  display_startup_effective_known_ = false;
  current_run_output_fit_.reset();
  restart_required_ = false;
  apply_recovery_.reset();
  rumble_.reset();
  output_gain_.reset();
  subtitles_.reset();
  trick_string_.reset();
  brightness_.reset();
  brightness_restore_required_ = false;
}

SettingsMenuView SettingsMenuSession::MakeView() const {
  SettingsMenuView view{session_id_, view_revision_, draft_->baseline_revision(),
                        model_.performance_enabled(), draft_->dirty(), phase_};
  view.effective_performance_enabled = model_.effective_performance_enabled();
  view.rumble_baseline = rumble_.baseline;
  view.rumble_preview = rumble_.preview;
  view.output_gain_baseline = output_gain_.baseline;
  view.output_gain_preview = output_gain_.preview;
  view.subtitles_baseline = subtitles_.baseline;
  view.subtitles_preview = subtitles_.preview;
  view.trick_string_baseline = trick_string_.baseline;
  view.trick_string_preview = trick_string_.preview;
  view.brightness_baseline = brightness_.baseline;
  view.brightness_preview = brightness_.preview;
  view.brightness_restore_required = brightness_restore_required_;
  view.window_size = model_.window_size();
  view.monitor = model_.monitor();
  view.fullscreen = model_.fullscreen();
  view.output_fit = model_.output_fit();
  view.display_startup_effective_known =
      model_.display_startup_effective_known();
  view.effective_window_size = model_.effective_window_size();
  view.effective_monitor = model_.effective_monitor();
  view.effective_fullscreen = model_.effective_fullscreen();
  view.effective_output_fit = current_run_output_fit_;
  view.dirty = view.dirty || rumble_.dirty() || output_gain_.dirty() ||
               subtitles_.dirty() || trick_string_.dirty() ||
               brightness_.dirty() || brightness_restore_required_;
  view.restart_required = restart_required_ ||
                          model_.performance_restart_required() ||
                          model_.display_restart_required() ||
                          (current_run_output_fit_ &&
                           *current_run_output_fit_ != view.output_fit) ||
                          (draft_->dirty() && draft_->required_lifecycle() ==
                                                   setting_schema::Lifecycle::ProcessRestart);
  view.apply_recovery = apply_recovery_;
  return view;
}

}  // namespace thps
