#include "../src/setting_schema.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

namespace {

using thps::setting_schema::CurrentLauncherSettings;
using thps::setting_schema::Domain;
using thps::setting_schema::ProductSettings;
using thps::setting_schema::RequestedEffectivePresentation;
using thps::setting_schema::SettingDefinition;

int g_failures = 0;

void Check(bool condition, const char *message) {
  if (condition)
    return;
  std::fprintf(stderr, "FAIL: %s\n", message);
  ++g_failures;
}

const SettingDefinition *Find(std::string_view id) {
  for (const SettingDefinition &definition : CurrentLauncherSettings()) {
    if (definition.stable_id == id)
      return &definition;
  }
  return nullptr;
}

const SettingDefinition *FindProduct(std::string_view id) {
  for (const SettingDefinition &definition : ProductSettings()) {
    if (definition.stable_id == id)
      return &definition;
  }
  return nullptr;
}

void TestExactCurrentLauncherIds() {
  constexpr std::array<std::string_view, 14> expected = {
      "display.window_size",
      "display.monitor",
      "display.mode",
      "display.output_fit",
      "internal.compatibility_sync",
      "graphics.performance_preset",
      "graphics.frame_pacing",
      "display.aspect",
      "graphics.movie_gap_hold",
      "controls.gamepad_prompt_labels",
      "launcher.ui_scale",
      "launcher.high_contrast",
      "launcher.reduce_motion",
      "launcher.quick_start",
  };
  const auto definitions = CurrentLauncherSettings();
  Check(definitions.size() == expected.size(),
        "registry has exactly the current fourteen launcher rows");
  for (std::size_t i = 0; i < expected.size() && i < definitions.size(); ++i)
    Check(definitions[i].stable_id == expected[i],
          "current launcher stable IDs and source order are exact");
}

void TestExactProductIds() {
  constexpr std::array<std::string_view, 19> expected = {
      "display.window_size",
      "display.monitor",
      "display.mode",
      "display.output_fit",
      "internal.compatibility_sync",
      "graphics.performance_preset",
      "graphics.frame_pacing",
      "display.aspect",
      "graphics.movie_gap_hold",
      "controls.gamepad_prompt_labels",
      "launcher.ui_scale",
      "launcher.high_contrast",
      "launcher.reduce_motion",
      "launcher.quick_start",
      "controls.rumble",
      "display.brightness",
      "controls.camera.invert_y",
      "video.subtitles",
      "hud.trick_string",
  };
  const auto definitions = ProductSettings();
  Check(definitions.size() == expected.size(),
        "product schema has exactly nineteen admitted rows");
  for (std::size_t i = 0; i < expected.size() && i < definitions.size(); ++i)
    Check(definitions[i].stable_id == expected[i],
          "product stable IDs and source order are exact");
  Check(thps::setting_schema::Validate(definitions).empty(),
        "complete product schema passes metadata validation");
}

void TestRegistryIsCompleteAndValid() {
  const auto definitions = CurrentLauncherSettings();
  Check(thps::setting_schema::Validate(definitions).empty(),
        "current launcher registry passes metadata validation");
  for (const SettingDefinition &definition : definitions) {
    Check(definition.schema_version == thps::setting_schema::kSchemaVersion,
          "every row carries the current schema version");
    Check(!definition.stable_id.empty(), "stable ID is present");
    Check(!definition.page.empty(), "page is present");
    Check(definition.page_order > 0, "page order is present");
    Check(definition.row_order > 0, "row order is present");
    Check(!definition.label_key.empty(), "label localization key is present");
    Check(!definition.help_key.empty(), "help localization key is present");
    Check(!definition.capability_predicate.empty(),
          "capability predicate is present");
    Check(!definition.title_binding.empty(), "title binding is present");
    Check(!definition.recovery_behavior.empty(),
          "recovery behavior is present");
    Check(!definition.acceptance_fixture.empty(),
          "acceptance fixture is present");
    if (definition.stable_id == "controls.gamepad_prompt_labels" ||
        definition.stable_id == "display.output_fit" ||
        definition.stable_id == "graphics.frame_pacing" ||
        definition.stable_id == "display.aspect" ||
        definition.stable_id == "graphics.movie_gap_hold" ||
        definition.stable_id.starts_with("launcher."))
      Check(definition.migration_aliases.empty(),
            "new prompt-label preference invents no migration alias");
    else
      Check(!definition.migration_aliases.empty(),
            "current legacy setting key is represented as an alias");
  }
}

void TestLauncherPresentationContracts() {
  const SettingDefinition *scale = Find("launcher.ui_scale");
  const SettingDefinition *contrast = Find("launcher.high_contrast");
  const SettingDefinition *motion = Find("launcher.reduce_motion");
  Check(scale && contrast && motion, "the three launcher presentation rows exist");
  if (!scale || !contrast || !motion) return;
  Check(thps::setting_schema::IsLauncherUiScaleContract(*scale) &&
            thps::setting_schema::IsLauncherHighContrastContract(*contrast) &&
            thps::setting_schema::IsLauncherReduceMotionContract(*motion),
        "each presentation row passes its exact contract");
  Check(!thps::setting_schema::IsLauncherUiScaleContract(*contrast) &&
            !thps::setting_schema::IsLauncherHighContrastContract(*motion),
        "contracts are not interchangeable");
  Check(scale->allowed_values.size() == 3 && scale->allowed_values[0] == "100" &&
            scale->allowed_values[1] == "130" && scale->allowed_values[2] == "150",
        "text size offers exactly 100, 130 and 150 percent");
  for (const SettingDefinition *row : {scale, contrast, motion})
    Check(row->page == "launcher" && row->page_order == 55 &&
              row->lifecycle == thps::setting_schema::Lifecycle::HotApply &&
              row->title_binding.find("no title or argv binding") !=
                  std::string_view::npos,
          "presentation rows are HotApply launcher rows with no title or argv binding");
  Check(thps::setting_schema::NormalizeCurrentLauncherScalar("launcher.ui_scale", "130") &&
            !thps::setting_schema::NormalizeCurrentLauncherScalar("launcher.ui_scale", "115") &&
            !thps::setting_schema::NormalizeCurrentLauncherScalar("launcher.high_contrast", "yes"),
        "presentation values normalise through the schema");
  SettingDefinition altered = *scale;
  altered.lifecycle = thps::setting_schema::Lifecycle::ProcessRestart;
  Check(!thps::setting_schema::IsLauncherUiScaleContract(altered),
        "a changed lifecycle breaks the contract");
}

void TestLauncherFramePacingContract() {
  const SettingDefinition *definition = Find("graphics.frame_pacing");
  Check(definition != nullptr, "frame pacing row exists");
  if (!definition) return;
  Check(thps::setting_schema::IsLauncherFramePacingContract(*definition),
        "frame pacing passes its exact contract");
  Check(definition->page == "performance" && definition->page_order == 20 &&
            definition->row_order == 2 &&
            definition->allowed_values.size() == 2 &&
            definition->allowed_values[0] == "smooth" &&
            definition->allowed_values[1] == "classic" &&
            definition->default_value.value == "smooth" &&
            definition->lifecycle ==
                thps::setting_schema::Lifecycle::ProcessRestart &&
            definition->scope == thps::setting_schema::Scope::SignedInProfile,
        "frame pacing is a profile-scoped restart enum defaulting to smooth");
  SettingDefinition mutated = *definition;
  mutated.default_value.value = "classic";
  Check(!thps::setting_schema::IsLauncherFramePacingContract(mutated),
        "a changed default breaks the contract");
}

void TestLauncherMovieGapHoldContract() {
  const SettingDefinition *definition = Find("graphics.movie_gap_hold");
  Check(definition != nullptr, "movie gap hold row exists");
  if (!definition) return;
  Check(thps::setting_schema::IsLauncherMovieGapHoldContract(*definition),
        "movie gap hold passes its exact contract");
  Check(definition->page == "performance" && definition->page_order == 20 &&
            definition->row_order == 3 &&
            definition->value_type == thps::setting_schema::ValueType::Boolean &&
            definition->widget == thps::setting_schema::Widget::Toggle &&
            definition->default_value.semantics ==
                thps::setting_schema::DefaultSemantics::ProductDefault &&
            definition->default_value.value == "true" &&
            thps::setting_schema::ResolveBooleanDefault(*definition) == true &&
            definition->lifecycle ==
                thps::setting_schema::Lifecycle::ProcessRestart &&
            definition->scope == thps::setting_schema::Scope::SignedInProfile,
        "movie gap hold is a profile-scoped restart toggle defaulting to On");
  SettingDefinition mutated = *definition;
  mutated.default_value.value = "false";
  Check(!thps::setting_schema::IsLauncherMovieGapHoldContract(mutated),
        "a changed default breaks the contract (On is a deliberate deviation)");
  mutated = *definition;
  mutated.lifecycle = thps::setting_schema::Lifecycle::HotApply;
  Check(!thps::setting_schema::IsLauncherMovieGapHoldContract(mutated),
        "a changed lifecycle breaks the contract");
}

void TestLauncherGamepadPromptLabelsContract() {
  const SettingDefinition *definition =
      Find("controls.gamepad_prompt_labels");
  Check(definition != nullptr,
        "launcher gamepad prompt-label preference exists");
  if (!definition)
    return;
  constexpr std::array<std::string_view, 4> expected_values = {
      "a_b", "b_a", "cross_circle", "south_east"};
  Check(definition->domain == Domain::Controls &&
            definition->page == "controls" && definition->page_order == 50 &&
            definition->row_order == 4 &&
            definition->value_type ==
                thps::setting_schema::ValueType::StringEnum &&
            definition->widget == thps::setting_schema::Widget::Cycle &&
            definition->validator ==
                thps::setting_schema::Validator::AllowedValues &&
            definition->owner == thps::setting_schema::Owner::Host &&
            definition->scope ==
                thps::setting_schema::Scope::SignedInProfile &&
            definition->lifecycle ==
                thps::setting_schema::Lifecycle::HotApply,
        "prompt-label type, controls position, host owner, profile scope, and HotApply lifecycle are exact");
  Check(definition->allowed_values.size() == expected_values.size() &&
            std::equal(definition->allowed_values.begin(),
                       definition->allowed_values.end(),
                       expected_values.begin(), expected_values.end()),
        "prompt-label preference has exactly four canonical label choices");
  Check(definition->default_value.semantics ==
                thps::setting_schema::DefaultSemantics::RuntimeDefault &&
            definition->default_value.value == "unset" &&
            definition->capability_predicate == "always" &&
            definition->requested_effective ==
                RequestedEffectivePresentation::RequestedOnly &&
            definition->title_binding.find("no title or argv binding") !=
                std::string_view::npos &&
            definition->migration_aliases.empty() &&
            definition->acceptance_fixture ==
                "launcher.gamepad_prompt_labels.persisted_live_override",
        "prompt-label absence is Automatic and metadata stays launcher-only without aliases");
  for (const std::string_view accepted : expected_values)
    Check(thps::setting_schema::NormalizeCurrentLauncherScalar(
              "controls.gamepad_prompt_labels", accepted) ==
              std::optional<std::string>(accepted),
          "prompt-label normalization accepts each canonical choice");
  for (const std::string_view rejected :
       {"automatic", "xbox", "playstation", "generic", "A_B"})
    Check(!thps::setting_schema::NormalizeCurrentLauncherScalar(
              "controls.gamepad_prompt_labels", rejected),
          "prompt-label normalization rejects noncanonical and family values");
}

void TestLauncherOutputFitSemanticContract() {
  const SettingDefinition* definition = Find("display.output_fit");
  Check(definition &&
            thps::setting_schema::IsLauncherOutputFitContract(*definition),
        "canonical output-fit row passes its exact semantic contract");
  if (!definition)
    return;
  Check(definition->allowed_values.size() == 2 &&
            definition->allowed_values[0] == "preserve_aspect" &&
            definition->allowed_values[1] == "stretch" &&
            definition->default_value.semantics ==
                thps::setting_schema::DefaultSemantics::ProductDefault &&
            definition->default_value.value == "preserve_aspect" &&
            definition->requested_effective ==
                RequestedEffectivePresentation::RequestedAndEffective,
        "output-fit enum, default, and requested/effective shape are exact");
  SettingDefinition narrative = *definition;
  narrative.page = "renamed";
  narrative.page_order = 99;
  narrative.row_order = 77;
  narrative.label_key = "copy.changed";
  narrative.help_key = "help.changed";
  narrative.title_binding = "narrative changed";
  narrative.recovery_behavior = "copy changed";
  narrative.acceptance_fixture = "fixture changed";
  Check(thps::setting_schema::IsLauncherOutputFitContract(narrative),
        "output-fit runtime admission ignores narrative and presentation metadata");
  narrative = *definition;
  narrative.owner = thps::setting_schema::Owner::Title;
  Check(!thps::setting_schema::IsLauncherOutputFitContract(narrative),
        "output-fit runtime admission fails closed on typed semantic drift");
}

void TestValidationRejectsBrokenMetadata() {
  std::array<SettingDefinition, 2> broken = {CurrentLauncherSettings()[0],
                                             CurrentLauncherSettings()[1]};
  broken[1].stable_id = broken[0].stable_id;
  broken[1].page = broken[0].page;
  broken[1].row_order = broken[0].row_order;
  broken[1].help_key = {};
  broken[1].value_type = thps::setting_schema::ValueType::Boolean;
  broken[1].validator = thps::setting_schema::Validator::AllowedValues;
  broken[1].default_value = {
      thps::setting_schema::DefaultSemantics::ProductDefault, "not-a-boolean"};
  const auto issues = thps::setting_schema::Validate(broken);
  Check(issues.size() >= 5, "validation detects duplicate IDs/order, missing "
                            "fields, and invalid type/default combinations");
}

void TestLegacyVsyncClassification() {
  const SettingDefinition *definition = Find("internal.compatibility_sync");
  Check(definition != nullptr,
        "legacy compatibility synchronization row exists");
  if (!definition)
    return;
  Check(definition->domain == Domain::InternalCompatibility,
        "legacy vsync belongs to internal compatibility");
  Check(
      definition->requested_effective ==
          RequestedEffectivePresentation::InternalCompatibilityOnly,
      "legacy vsync does not claim player requested/effective presenter state");
  Check(definition->title_binding.find(
            "internal guest WAIT/vblank compatibility") !=
            std::string_view::npos,
        "binding states the proven compatibility purpose");
  Check(definition->recovery_behavior.find(
            "never infer a player frame cap or present policy") !=
            std::string_view::npos,
        "recovery forbids treating legacy vsync as native VSync or frame cap");
  Check(definition->migration_aliases.size() == 1 &&
            definition->migration_aliases.front() == "vsync",
        "legacy persisted key is retained only as a migration alias");
}

void TestTitleOwnedRumbleContract() {
  const SettingDefinition *definition = FindProduct("controls.rumble");
  Check(definition != nullptr, "title-owned rumble product row exists");
  if (!definition)
    return;
  Check(definition->domain == Domain::Controls &&
            definition->value_type == thps::setting_schema::ValueType::Boolean &&
            definition->widget == thps::setting_schema::Widget::Toggle &&
            definition->validator ==
                thps::setting_schema::Validator::Boolean &&
            definition->owner == thps::setting_schema::Owner::Title &&
            definition->scope == thps::setting_schema::Scope::SaveSlot &&
            definition->lifecycle ==
                thps::setting_schema::Lifecycle::Previewable,
        "rumble type, presentation, owner, scope, and lifecycle are exact");
  Check(definition->allowed_values.size() == 2 &&
            definition->allowed_values[0] == "false" &&
            definition->allowed_values[1] == "true",
        "rumble has the exact canonical Boolean values");
  Check(definition->default_value.semantics ==
                thps::setting_schema::DefaultSemantics::RuntimeDefault &&
            definition->default_value.value == "unset",
        "rumble does not invent a startup or product default");
  Check(definition->title_binding ==
            "globalinfo.options.controllerpreferences[0].vibrationon",
        "rumble binds only the proven title-save slot-0 field");
  Check(definition->requested_effective ==
                RequestedEffectivePresentation::RequestedAndEffective &&
            definition->capability_predicate ==
                "verified_live_title_readback",
        "rumble exposes requested and verified live readback without a startup-effective claim");
  Check(!thps::setting_schema::LookupCurrentLauncherSetting("controls.rumble") &&
            !thps::setting_schema::NormalizeCurrentLauncherScalar(
                "controls.rumble", "false"),
        "title-owned rumble is absent from launcher lookup and normalization");
  Check(thps::setting_schema::NormalizeProductSettingScalar(
            "controls.rumble", "false") == std::optional<std::string>("false") &&
            !thps::setting_schema::NormalizeProductSettingScalar(
                "controls.rumble", "off"),
        "product normalization accepts only canonical rumble booleans");
}

void TestTitleOwnedBrightnessContract() {
  const SettingDefinition *definition = FindProduct("display.brightness");
  Check(definition != nullptr, "title-owned brightness product row exists");
  if (!definition)
    return;
  Check(definition->domain == Domain::Display &&
            definition->page == "display" && definition->page_order == 10 &&
            definition->row_order == 6 &&
            definition->value_type == thps::setting_schema::ValueType::Integer &&
            definition->widget == thps::setting_schema::Widget::Cycle &&
            definition->validator ==
                thps::setting_schema::Validator::AllowedValues &&
            definition->owner == thps::setting_schema::Owner::Title &&
            definition->scope == thps::setting_schema::Scope::Session &&
            definition->lifecycle ==
                thps::setting_schema::Lifecycle::Previewable,
        "brightness type, presentation, owner, scope, and lifecycle are exact");
  constexpr std::array<std::string_view, 11> expected_values = {
      "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10"};
  Check(std::equal(definition->allowed_values.begin(),
                   definition->allowed_values.end(), expected_values.begin(),
                   expected_values.end()),
        "brightness has the exact canonical integer values 0 through 10");
  Check(definition->default_value.semantics ==
                thps::setting_schema::DefaultSemantics::ProductDefault &&
            definition->default_value.value == "5",
        "brightness uses the retail product default 5");
  Check(definition->title_binding.find("se_brightness") !=
                std::string_view::npos &&
            definition->title_binding.find("menu_adjust_brightness") !=
                std::string_view::npos &&
            definition->title_binding.find("ScreenFX") !=
                std::string_view::npos,
        "brightness names the retail value, callback, and ScreenFX consumer");
  Check(definition->requested_effective ==
                RequestedEffectivePresentation::RequestedAndEffective &&
            definition->capability_predicate ==
                "verified_live_title_readback",
        "brightness exposes requested/effective state only behind live readback");
  Check(definition->migration_aliases.empty() &&
            definition->recovery_behavior.find("retail default 5") !=
                std::string_view::npos &&
            definition->recovery_behavior.find("no persistence is claimed") !=
                std::string_view::npos &&
            definition->acceptance_fixture ==
                "title-settings-display-brightness-static-contract",
        "brightness has no invented alias or persistence and uses static acceptance");
  Check(!thps::setting_schema::LookupCurrentLauncherSetting(
                "display.brightness") &&
            !thps::setting_schema::NormalizeCurrentLauncherScalar(
                "display.brightness", "5"),
        "title-owned brightness is isolated from the launcher projection");
  for (const std::string_view accepted : {"0", "5", "10"}) {
    Check(thps::setting_schema::NormalizeProductSettingScalar(
              "display.brightness", accepted) ==
              std::optional<std::string>(accepted),
          "brightness accepts an exact bounded integer member");
  }
  for (const std::string_view rejected : {"-1", "11", "05", "+5"}) {
    Check(!thps::setting_schema::NormalizeProductSettingScalar(
              "display.brightness", rejected),
          "brightness rejects out-of-range and noncanonical integers");
  }
  Check(thps::setting_schema::NormalizeProductSettingScalar(
            "display.window_size", "720p") ==
                std::optional<std::string>("720p") &&
            !thps::setting_schema::NormalizeProductSettingScalar(
                "display.window_size", "720P"),
        "integer allowed-values support does not change StringEnum matching");
}

void TestPlatformOwnedCameraInvertYContract() {
  const SettingDefinition *definition =
      FindProduct("controls.camera.invert_y");
  Check(definition != nullptr,
        "platform-owned camera Y inversion product row exists");
  if (!definition)
    return;
  Check(definition->domain == Domain::Controls &&
            definition->page == "controls" && definition->page_order == 50 &&
            definition->row_order == 3 &&
            definition->value_type == thps::setting_schema::ValueType::Boolean &&
            definition->widget == thps::setting_schema::Widget::Toggle &&
            definition->validator ==
                thps::setting_schema::Validator::Boolean &&
            definition->owner == thps::setting_schema::Owner::Platform &&
            definition->scope ==
                thps::setting_schema::Scope::SignedInProfile &&
            definition->lifecycle ==
                thps::setting_schema::Lifecycle::Previewable,
        "camera Y inversion type, presentation, platform owner, profile scope, and lifecycle are exact");
  Check(definition->allowed_values.size() == 2 &&
            definition->allowed_values[0] == "false" &&
            definition->allowed_values[1] == "true" &&
            definition->default_value.semantics ==
                thps::setting_schema::DefaultSemantics::ProductDefault &&
            definition->default_value.value == "true" &&
            thps::setting_schema::ResolveBooleanDefault(*definition) == true,
        "camera Y inversion has canonical Boolean values and retail true fallback");
  Check(definition->title_binding ==
            "Xbox Game Profile GSID3 0x10040002 -> "
            "default_user_axis_inversion -> CameraLookAround "
            "islookaroundyinverted/lookaroundsetinverty",
        "camera Y inversion names the exact platform seed and title camera binding");
  Check(definition->requested_effective ==
                RequestedEffectivePresentation::RequestedAndEffective &&
            definition->capability_predicate ==
                "verified_live_title_camera_readback",
        "camera Y requested/effective presentation requires current-camera readback");
  Check(definition->migration_aliases.empty() &&
            definition->recovery_behavior.find("current skater camera") !=
                std::string_view::npos &&
            definition->recovery_behavior.find("does not write GSID3") !=
                std::string_view::npos &&
            definition->recovery_behavior.find(
                "update default_user_axis_inversion") !=
                std::string_view::npos &&
            definition->recovery_behavior.find("cold start") !=
                std::string_view::npos &&
            definition->recovery_behavior.find("leaves it unchanged") !=
                std::string_view::npos &&
            definition->acceptance_fixture ==
                "title-settings-controls-camera-invert-y-platform-seed",
        "camera Y recovery is bounded to current-camera preview/discard and the current platform seed");
  Check(thps::setting_schema::ToString(
            thps::setting_schema::Owner::Platform) == "Platform",
        "platform owner has an exact census spelling");
  Check(!thps::setting_schema::LookupCurrentLauncherSetting(
                "controls.camera.invert_y") &&
            !thps::setting_schema::NormalizeCurrentLauncherScalar(
                "controls.camera.invert_y", "true"),
        "platform-owned camera Y inversion is isolated from the launcher projection");
  Check(thps::setting_schema::NormalizeProductSettingScalar(
            "controls.camera.invert_y", "false") ==
                std::optional<std::string>("false") &&
            thps::setting_schema::NormalizeProductSettingScalar(
                "controls.camera.invert_y", "true") ==
                std::optional<std::string>("true") &&
            !thps::setting_schema::NormalizeProductSettingScalar(
                "controls.camera.invert_y", "on"),
        "product normalization accepts only canonical camera Y booleans");
}

void TestTitleOwnedSubtitlesContract() {
  const SettingDefinition *definition = FindProduct("video.subtitles");
  Check(definition != nullptr, "title-owned subtitles product row exists");
  if (!definition)
    return;
  Check(definition->domain == Domain::Display &&
            definition->page == "display" && definition->page_order == 10 &&
            definition->row_order == 8 &&
            definition->value_type == thps::setting_schema::ValueType::Boolean &&
            definition->widget == thps::setting_schema::Widget::Toggle &&
            definition->validator == thps::setting_schema::Validator::Boolean &&
            definition->owner == thps::setting_schema::Owner::Title &&
            definition->scope == thps::setting_schema::Scope::SaveSlot &&
            definition->lifecycle == thps::setting_schema::Lifecycle::Previewable,
        "subtitles type, display position, title owner, save scope, and lifecycle are exact");
  Check(definition->allowed_values.size() == 2 &&
            definition->allowed_values[0] == "false" &&
            definition->allowed_values[1] == "true" &&
            definition->default_value.semantics ==
                thps::setting_schema::DefaultSemantics::RuntimeDefault &&
            definition->default_value.value == "unset" &&
            !thps::setting_schema::ResolveBooleanDefault(*definition),
        "subtitles uses canonical Boolean values without inventing one locale-independent default");
  Check(definition->capability_predicate ==
                "verified_live_title_global_flag_readback && !in_network_game" &&
            definition->title_binding ==
                "NO_DISPLAY_CUTSCENE_SUBTITLES global flag 462 (inverted: "
                "false=set/suppressed, true=unset/allowed)" &&
            definition->requested_effective ==
                RequestedEffectivePresentation::RequestedOnly,
        "subtitles has the exact non-network capability, inverted flag binding, and requested-only presentation");
  Check(definition->dependencies.size() == 4 &&
            definition->dependencies[0].find("English startup") != std::string_view::npos &&
            definition->dependencies[1] == "menu capability: !in_network_game" &&
            definition->dependencies[2].find("subtitle array") != std::string_view::npos &&
            definition->dependencies[2].find("authored text") != std::string_view::npos &&
            definition->dependencies[3].find("eleven") != std::string_view::npos &&
            definition->dependencies[3].find("bypass requested Off") != std::string_view::npos,
        "subtitles records locale, network, authored-media, and forced-list dependencies");
  Check(definition->migration_aliases.empty() &&
            definition->recovery_behavior.find("restore the captured flag") != std::string_view::npos &&
            definition->recovery_behavior.find("stock title SaveSlot state") != std::string_view::npos &&
            definition->recovery_behavior.find("no localized-media") != std::string_view::npos &&
            definition->recovery_behavior.find("visual-load") != std::string_view::npos &&
            definition->recovery_behavior.find("cross-slot") != std::string_view::npos &&
            definition->recovery_behavior.find("universal suppression") != std::string_view::npos &&
            definition->recovery_behavior.find("effective-output claim") != std::string_view::npos &&
            definition->acceptance_fixture ==
                "title-settings-video-subtitles-save-slot-contract",
        "subtitles recovery and acceptance stay bounded to captured preview and stock SaveSlot state");
  Check(!thps::setting_schema::LookupCurrentLauncherSetting("video.subtitles") &&
            !thps::setting_schema::NormalizeCurrentLauncherScalar(
                "video.subtitles", "true"),
        "title-owned subtitles is isolated from the launcher projection");
  Check(thps::setting_schema::NormalizeProductSettingScalar(
            "video.subtitles", "false") == std::optional<std::string>("false") &&
            thps::setting_schema::NormalizeProductSettingScalar(
                "video.subtitles", "true") == std::optional<std::string>("true") &&
            !thps::setting_schema::NormalizeProductSettingScalar(
                "video.subtitles", "off"),
        "product normalization accepts only canonical subtitle booleans");
}

void TestTitleOwnedHudTrickStringContract() {
  const SettingDefinition *definition = FindProduct("hud.trick_string");
  Check(definition != nullptr,
        "title-owned trick-string product row exists");
  if (!definition)
    return;
  Check(definition->domain == Domain::Display &&
            definition->page == "display" && definition->page_order == 10 &&
            definition->row_order == 7 &&
            definition->value_type == thps::setting_schema::ValueType::Boolean &&
            definition->widget == thps::setting_schema::Widget::Toggle &&
            definition->validator == thps::setting_schema::Validator::Boolean &&
            definition->owner == thps::setting_schema::Owner::Title &&
            definition->scope == thps::setting_schema::Scope::SaveSlot &&
            definition->lifecycle == thps::setting_schema::Lifecycle::Previewable,
        "trick-string type, display position, title owner, save scope, and lifecycle are exact");
  Check(definition->allowed_values.size() == 2 &&
            definition->allowed_values[0] == "false" &&
            definition->allowed_values[1] == "true" &&
            definition->default_value.semantics ==
                thps::setting_schema::DefaultSemantics::ProductDefault &&
            definition->default_value.value == "true" &&
            thps::setting_schema::ResolveBooleanDefault(*definition) == true,
        "trick-string has canonical Boolean values and the proven enabled default");
  Check(definition->capability_predicate ==
                "verified_live_title_global_flag_readback" &&
            definition->title_binding.find("NO_DISPLAY_TRICKSTRING global flag 417") !=
                std::string_view::npos &&
            definition->title_binding.find("inverted") != std::string_view::npos &&
            definition->title_binding.find("score-pot and multiplier feedback") !=
                std::string_view::npos &&
            definition->requested_effective ==
                RequestedEffectivePresentation::RequestedAndEffective,
        "trick-string binds exact inverted flag 417 and exposes only verified live state");
  Check(definition->dependencies.size() == 1 &&
            definition->dependencies[0].find("Off suppresses trick text") !=
                std::string_view::npos &&
            definition->dependencies[0].find("score-pot") !=
                std::string_view::npos &&
            definition->dependencies[0].find("multiplier feedback") !=
                std::string_view::npos,
        "trick-string models its linked score-pot and multiplier suppression");
  Check(definition->migration_aliases.empty() &&
            definition->recovery_behavior.find("restore the captured flag") !=
                std::string_view::npos &&
            definition->recovery_behavior.find("stock title SaveSlot state") !=
                std::string_view::npos &&
            definition->recovery_behavior.find("exact live flag") !=
                std::string_view::npos &&
            definition->recovery_behavior.find("visual widget") !=
                std::string_view::npos &&
            definition->recovery_behavior.find("visual-load restoration") !=
                std::string_view::npos &&
            definition->recovery_behavior.find("cross-slot") !=
                std::string_view::npos &&
            definition->acceptance_fixture ==
                "title-settings-hud-trick-string-save-slot-contract",
        "trick-string recovery remains bounded to exact flag state and stock SaveSlot ownership");
  Check(!thps::setting_schema::LookupCurrentLauncherSetting("hud.trick_string") &&
            !thps::setting_schema::NormalizeCurrentLauncherScalar(
                "hud.trick_string", "true"),
        "title-owned trick-string is isolated from the launcher projection");
  Check(thps::setting_schema::NormalizeProductSettingScalar(
            "hud.trick_string", "false") ==
                std::optional<std::string>("false") &&
            thps::setting_schema::NormalizeProductSettingScalar(
                "hud.trick_string", "true") ==
                std::optional<std::string>("true") &&
            !thps::setting_schema::NormalizeProductSettingScalar(
                "hud.trick_string", "off"),
        "product normalization accepts only canonical trick-string booleans");
}

void TestCensusIsDeterministic() {
  constexpr std::string_view heading =
      "schema_version\tpage\tpage_order\trow_order\tstable_"
      "id\tdomain\twidget\tvalue_type"
      "\tvalidator\tallowed_values\tdefault_semantics\tdefault_value\towner"
      "\tscope\tlifecycle\tcapability_predicate\tdependencies"
      "\trequested_effective\tlabel_key\thelp_key\ttitle_binding"
      "\tmigration_aliases\trecovery_behavior\tacceptance_fixture\n";
  const std::string first =
      thps::setting_schema::RenderCurrentLauncherCensusTsv();
  const std::string second =
      thps::setting_schema::RenderCurrentLauncherCensusTsv();
  Check(first == second, "census rendering is deterministic");
  Check(first.starts_with(heading), "census headings and order are exact");

  const std::string json =
      thps::setting_schema::RenderCurrentLauncherCensusJson();
  Check(json.starts_with("{\"schema_version\":1,\"rows\":["),
        "JSON census has the versioned root expected by --dump-census");
  Check(json.find("\"requested_effective_presentation\"") != std::string::npos,
        "JSON census exposes requested/effective presentation");
  Check(json.find("\"localization_keys\":[") != std::string::npos,
        "JSON census exposes localization keys as an array");
  const std::string product_json =
      thps::setting_schema::RenderProductCensusJson();
  Check(json.find("controls.rumble") == std::string::npos &&
            json.find("display.brightness") == std::string::npos &&
            json.find("controls.camera.invert_y") == std::string::npos &&
            json.find("video.subtitles") == std::string::npos &&
            json.find("hud.trick_string") == std::string::npos &&
            product_json.find("controls.rumble") != std::string::npos &&
            product_json.find("display.brightness") != std::string::npos &&
            product_json.find("controls.camera.invert_y") !=
                std::string::npos &&
            product_json.find("video.subtitles") != std::string::npos &&
            product_json.find("hud.trick_string") != std::string::npos,
        "product census admits non-launcher rows without changing launcher census");
  Check(thps::setting_schema::RenderProductCensusTsv() ==
            thps::setting_schema::RenderProductCensusTsv(),
        "product TSV census rendering is deterministic");

  const std::size_t display_mode = first.find("\tdisplay.mode\t");
  const std::size_t compatibility =
      first.find("\tinternal.compatibility_sync\t");
  const std::size_t output_fit = first.find("\tdisplay.output_fit\t");
  const std::size_t performance = first.find("\tgraphics.performance_preset\t");
  const std::size_t prompt_labels =
      first.find("\tcontrols.gamepad_prompt_labels\t");
  const std::size_t monitor = first.find("\tdisplay.monitor\t");
  const std::size_t window_size = first.find("\tdisplay.window_size\t");
  Check(window_size < monitor && monitor < display_mode &&
            display_mode < output_fit && output_fit < compatibility &&
            compatibility < performance &&
            performance < prompt_labels,
        "census order is deterministic by page and row order");
}

void TestCanonicalLookupAndNormalization() {
  const auto canonical =
      thps::setting_schema::LookupCurrentLauncherSetting("display.window_size");
  const auto alias = thps::setting_schema::LookupCurrentLauncherSetting("resolution");
  Check(canonical && !canonical->matched_alias && alias && alias->matched_alias &&
            alias->canonical_id == canonical->canonical_id,
        "stable-ID and migration alias resolve through the exact registry span");
  Check(thps::setting_schema::NormalizeCurrentLauncherScalar("display.monitor", "00") ==
            std::optional<std::string>("0"),
        "schema normalization canonicalizes scalar integers");
  Check(!thps::setting_schema::NormalizeCurrentLauncherScalar("display.mode", "yes") &&
            !thps::setting_schema::NormalizeCurrentLauncherScalar(
                "display.output_fit", "crop") &&
            !thps::setting_schema::LookupCurrentLauncherSetting("future.setting"),
        "invalid scalars and unknown IDs fail closed");
}

void TestGlobalAliasUniqueness() {
  std::vector<SettingDefinition> definitions(CurrentLauncherSettings().begin(),
                                             CurrentLauncherSettings().end());
  definitions[1].migration_aliases = definitions[0].migration_aliases;
  Check(!thps::setting_schema::Validate(definitions).empty(),
        "duplicate aliases across rows are rejected globally");
  const std::array<std::string_view, 1> canonical_collision = {
      definitions[0].stable_id};
  definitions.assign(CurrentLauncherSettings().begin(), CurrentLauncherSettings().end());
  definitions[1].migration_aliases = canonical_collision;
  Check(!thps::setting_schema::Validate(definitions).empty(),
        "migration alias cannot collide with any canonical stable ID");
}

void TestBooleanDefaultResolution() {
  auto definition = CurrentLauncherSettings().back();
  definition.value_type = thps::setting_schema::ValueType::CompositeBoolean;
  definition.default_value =
      {thps::setting_schema::DefaultSemantics::ProductDefault, "true"};
  Check(thps::setting_schema::ResolveBooleanDefault(definition) == true,
        "boolean ProductDefault true resolves through schema");
  definition.default_value.value = "false";
  Check(thps::setting_schema::ResolveBooleanDefault(definition) == false,
        "boolean ProductDefault false resolves through schema");
  definition.default_value.value = "invalid";
  Check(!thps::setting_schema::ResolveBooleanDefault(definition),
        "invalid boolean ProductDefault fails closed");
  definition.default_value =
      {thps::setting_schema::DefaultSemantics::RuntimeDefault, "unset"};
  Check(!thps::setting_schema::ResolveBooleanDefault(definition),
        "RuntimeDefault has no product boolean resolution");
  definition.value_type = thps::setting_schema::ValueType::Integer;
  definition.default_value =
      {thps::setting_schema::DefaultSemantics::ProductDefault, "true"};
  Check(!thps::setting_schema::ResolveBooleanDefault(definition),
        "non-boolean definitions cannot claim boolean defaults");
}

} // namespace

// Players keep several versions side by side, all reading one settings.toml. Every launcher up to
// 1.0.0-beta3 moves the whole file aside when one known setting holds a value it does not
// offer, so the values below are frozen: a value may never be added to (or dropped from) a
// setting these versions shipped. A new choice needs a new stable ID.
void TestShippedSettingValuesAreFrozen() {
  struct Shipped {
    std::string_view id;
    std::vector<std::string_view> values;  // empty: a non-negative integer
  };
  const std::vector<Shipped> shipped = {
      {"display.window_size", {"720p", "1080p", "1440p", "4k", "1280x800"}},
      {"display.monitor", {}},
      {"display.mode", {"false", "true"}},
      {"display.output_fit", {"preserve_aspect", "stretch"}},
      {"internal.compatibility_sync", {"false", "true"}},
      {"graphics.performance_preset", {"false", "true"}},
      {"graphics.frame_pacing", {"smooth", "classic"}},
      {"display.aspect", {"fill", "letterbox", "stretch"}},
      {"graphics.movie_gap_hold", {"false", "true"}},  // 1.0.0-beta4
      {"controls.gamepad_prompt_labels", {"a_b", "b_a", "cross_circle", "south_east"}},
      {"launcher.ui_scale", {"100", "130", "150"}},
      {"launcher.high_contrast", {"false", "true"}},
      {"launcher.reduce_motion", {"false", "true"}},
      {"launcher.quick_start", {"false", "true"}},
  };
  for (const Shipped &entry : shipped) {
    const SettingDefinition *definition = Find(entry.id);
    Check(definition != nullptr, "a shipped setting ID is never removed or renamed");
    if (!definition) continue;
    if (entry.values.empty()) {
      Check(definition->validator == thps::setting_schema::Validator::NonNegativeInteger,
            "a shipped integer setting stays a non-negative integer");
      continue;
    }
    std::vector<std::string_view> now(definition->allowed_values.begin(),
                                      definition->allowed_values.end());
    std::vector<std::string_view> then = entry.values;
    std::sort(now.begin(), now.end());
    std::sort(then.begin(), then.end());
    if (now != then)
      std::fprintf(stderr, "  %.*s: values differ from the shipped set\n",
                   static_cast<int>(entry.id.size()), entry.id.data());
    Check(now == then,
          "a shipped setting's values are frozen (older launchers quarantine settings.toml "
          "over an unknown value); add a new stable ID instead");
  }
}

int main(int argc, char **argv) {
  if (argc == 2 && std::strcmp(argv[1], "--dump-census") == 0) {
    std::fputs(thps::setting_schema::RenderCurrentLauncherCensusJson().c_str(),
               stdout);
    std::fputc('\n', stdout);
    return 0;
  }
  if (argc == 2 && std::strcmp(argv[1], "--dump-product-census") == 0) {
    std::fputs(thps::setting_schema::RenderProductCensusJson().c_str(),
               stdout);
    return 0;
  }
  if (argc != 1) {
    std::fprintf(stderr,
                 "usage: %s [--dump-census|--dump-product-census]\n",
                 argv[0]);
    return 2;
  }
  TestExactCurrentLauncherIds();
  TestShippedSettingValuesAreFrozen();
  TestExactProductIds();
  TestRegistryIsCompleteAndValid();
  TestValidationRejectsBrokenMetadata();
  TestLegacyVsyncClassification();
  TestLauncherFramePacingContract();
  TestLauncherMovieGapHoldContract();
  TestLauncherPresentationContracts();
  TestLauncherGamepadPromptLabelsContract();
  TestLauncherOutputFitSemanticContract();
  TestTitleOwnedRumbleContract();
  TestTitleOwnedBrightnessContract();
  TestPlatformOwnedCameraInvertYContract();
  TestTitleOwnedSubtitlesContract();
  TestTitleOwnedHudTrickStringContract();
  TestCensusIsDeterministic();
  TestCanonicalLookupAndNormalization();
  TestGlobalAliasUniqueness();
  TestBooleanDefaultResolution();

  if (g_failures) {
    std::fprintf(stderr, "\n%d assertion(s) failed\n", g_failures);
    return 1;
  }
  std::printf("setting schema: all assertions passed\n");
  return 0;
}
