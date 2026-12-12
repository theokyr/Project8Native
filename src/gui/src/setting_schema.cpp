#include "setting_schema.h"

#include <algorithm>
#include <charconv>
#include <iterator>
#include <limits>
#include <sstream>
#include <unordered_set>

namespace thps::setting_schema {
namespace {

using namespace std::literals;

constexpr std::string_view kWindowSizes[] = {"720p"sv, "1080p"sv, "1440p"sv,
                                             "4k"sv, "1280x800"sv};
constexpr std::string_view kDisplayModes[] = {"false"sv, "true"sv};
constexpr std::string_view kOutputFitValues[] = {"preserve_aspect"sv,
                                                 "stretch"sv};
constexpr std::string_view kFramePacingValues[] = {"smooth"sv, "classic"sv};
constexpr std::string_view kAspectValues[] = {"fill"sv, "letterbox"sv,
                                              "stretch"sv};
constexpr std::string_view kMovieGapHoldValues[] = {"false"sv, "true"sv};
constexpr std::string_view kCompatibilitySyncValues[] = {"false"sv, "true"sv};
constexpr std::string_view kPerformanceValues[] = {"false"sv, "true"sv};
constexpr std::string_view kGamepadPromptLabelValues[] = {
    "a_b"sv, "b_a"sv, "cross_circle"sv, "south_east"sv};
constexpr std::string_view kGamepadPromptTitleBinding =
    "native launcher prompt resolver only; no title or argv binding"sv;
constexpr std::string_view kGamepadPromptRecovery =
    "absent selects Automatic from the producing pad; a verified explicit "
    "label override applies immediately, while failed persistence retains "
    "the last verified value"sv;
constexpr std::string_view kGamepadPromptAcceptance =
    "launcher.gamepad_prompt_labels.persisted_live_override"sv;
constexpr std::string_view kUiScaleValues[] = {"100"sv, "130"sv, "150"sv};
constexpr std::string_view kLauncherFlagValues[] = {"false"sv, "true"sv};
constexpr std::string_view kLauncherPresentationBinding =
    "launcher presentation only; no title or argv binding"sv;
constexpr std::string_view kUiScaleRecovery =
    "absent or an unlisted value renders at 100%; a verified value applies "
    "immediately, while failed persistence retains the last verified value"sv;
constexpr std::string_view kHighContrastRecovery =
    "absent or invalid renders the default colours; a verified value applies "
    "immediately, while failed persistence retains the last verified value"sv;
constexpr std::string_view kReduceMotionRecovery =
    "absent or invalid keeps the standard motion; a verified value applies "
    "immediately, while failed persistence retains the last verified value"sv;
constexpr std::string_view kLauncherBehaviourBinding =
    "launcher behaviour only; no title or argv binding"sv;
constexpr std::string_view kQuickStartRecovery =
    "absent or invalid keeps the Play screen; a verified value applies "
    "immediately, while failed persistence retains the last verified value"sv;
constexpr std::string_view kRumbleValues[] = {"false"sv, "true"sv};
constexpr std::string_view kCameraInvertYValues[] = {"false"sv, "true"sv};
constexpr std::string_view kSubtitlesValues[] = {"false"sv, "true"sv};
constexpr std::string_view kHudTrickStringValues[] = {"false"sv, "true"sv};
constexpr std::string_view kBrightnessValues[] = {
    "0"sv, "1"sv, "2"sv, "3"sv, "4"sv, "5"sv,
    "6"sv, "7"sv, "8"sv, "9"sv, "10"sv};

constexpr std::string_view kResolutionAliases[] = {"resolution"sv};
constexpr std::string_view kMonitorAliases[] = {"monitor"sv};
constexpr std::string_view kFullscreenAliases[] = {"fullscreen"sv};
constexpr std::string_view kCompatibilitySyncAliases[] = {"vsync"sv};
constexpr std::string_view kPerformanceAliases[] = {"performance"sv};

constexpr std::string_view kWindowSizeDependencies[] = {
    "display.mode: when unset, selecting a size launches windowed"sv};
constexpr std::string_view kSubtitlesDependencies[] = {
    "default: English startup sets suppression (false); other locale "
    "cleared-state permits subtitles (true)"sv,
    "menu capability: !in_network_game"sv,
    "display requires a matching subtitle array and authored text"sv,
    "eleven movie_subtitles_force_display entries bypass requested Off"sv,
};
constexpr std::string_view kHudTrickStringDependencies[] = {
    "consumer coupling: Off suppresses trick text, score-pot, and multiplier "
    "feedback"sv,
};

constexpr SettingDefinition kProductSettings[] = {
    {kSchemaVersion,
     "display.window_size",
     "display",
     10,
     1,
     Domain::Display,
     ValueType::StringEnum,
     Widget::Cycle,
     Validator::AllowedValues,
     kWindowSizes,
     {DefaultSemantics::RuntimeDefault, "unset"},
     Owner::Host,
     Scope::SignedInProfile,
     Lifecycle::ProcessRestart,
     "settings.display.window_size.label",
     "settings.display.window_size.help",
     "always",
     "launcher argv: --resolution or --video_mode_width/--video_mode_height",
     kResolutionAliases,
     RequestedEffectivePresentation::RequestedOnly,
     kWindowSizeDependencies,
     "invalid or unavailable value becomes unset; runtime default is retained",
     "launcher.window_size.round_trip_and_argv"},
    {kSchemaVersion,
     "display.monitor",
     "display",
     10,
     2,
     Domain::Display,
     ValueType::Integer,
     Widget::Cycle,
     Validator::NonNegativeInteger,
     {},
     {DefaultSemantics::RuntimeDefault, "unset"},
     Owner::Host,
     Scope::SignedInProfile,
     Lifecycle::ProcessRestart,
     "settings.display.monitor.label",
     "settings.display.monitor.help",
     "sdl.display_count > 0",
     "launcher argv: zero-based selection translated to one-based --monitor",
     kMonitorAliases,
     RequestedEffectivePresentation::RequestedOnly,
     {},
     "missing or invalid display becomes unset and lets SDL choose the default",
     "launcher.monitor.ordinal_translation_and_missing_display"},
    {kSchemaVersion,
     "display.mode",
     "display",
     10,
     3,
     Domain::Display,
     ValueType::Boolean,
     Widget::Cycle,
     Validator::Boolean,
     kDisplayModes,
     {DefaultSemantics::RuntimeDefault, "unset"},
     Owner::Host,
     Scope::SignedInProfile,
     Lifecycle::ProcessRestart,
     "settings.display.mode.label",
     "settings.display.mode.help",
     "always",
     "launcher argv: --fullscreen",
     kFullscreenAliases,
     RequestedEffectivePresentation::RequestedOnly,
     {},
     "invalid value becomes unset and retains the runtime display-mode default",
     "launcher.display_mode.tristate_round_trip"},
    {kSchemaVersion,
     "display.output_fit",
     "display",
     10,
     4,
     Domain::Display,
     ValueType::StringEnum,
     Widget::Cycle,
     Validator::AllowedValues,
     kOutputFitValues,
     {DefaultSemantics::ProductDefault, "preserve_aspect"},
     Owner::Host,
     Scope::SignedInProfile,
     Lifecycle::ProcessRestart,
     "settings.display.output_fit.label",
     "settings.display.output_fit.help",
     "always",
     "launcher argv: --present_letterbox",
     {},
     RequestedEffectivePresentation::RequestedAndEffective,
     {},
     "invalid value returns to Preserve aspect; the current process remains unchanged",
     "launcher.output_fit.presenter_argument_and_current_run_readback"},
    {kSchemaVersion,
     "internal.compatibility_sync",
     "display",
     10,
     5,
     Domain::InternalCompatibility,
     ValueType::Boolean,
     Widget::Cycle,
     Validator::Boolean,
     kCompatibilitySyncValues,
     {DefaultSemantics::RuntimeDefault, "unset"},
     Owner::InternalCompatibility,
     Scope::SignedInProfile,
     Lifecycle::ProcessRestart,
     "settings.internal.compatibility_sync.label",
     "settings.internal.compatibility_sync.help",
     "diagnostic_build",
     "legacy launcher argv: --vsync (internal guest WAIT/vblank compatibility)",
     kCompatibilitySyncAliases,
     RequestedEffectivePresentation::InternalCompatibilityOnly,
     {},
     "unset preserves the proven internal default; never infer a player frame "
     "cap or present policy",
     "launcher.compatibility_sync.not_presenter_vsync_or_frame_cap"},
    {kSchemaVersion,
     "graphics.performance_preset",
     "performance",
     20,
     1,
     Domain::Graphics,
     ValueType::CompositeBoolean,
     Widget::Toggle,
     Validator::Boolean,
     kPerformanceValues,
     {DefaultSemantics::ProductDefault, "true"},
     Owner::Host,
     Scope::SignedInProfile,
     Lifecycle::ProcessRestart,
     "settings.graphics.performance_preset.label",
     "settings.graphics.performance_preset.help",
     "always",
     "launcher argv: atomic bundle from Settings::PerformanceFlags",
     kPerformanceAliases,
     RequestedEffectivePresentation::RequestedOnly,
     {},
     "unset follows the product default On; Off emits no performance bundle "
     "flags",
     "launcher.performance_preset.default_on_atomic_bundle"},
    {kSchemaVersion,
     "graphics.frame_pacing",
     "performance",
     20,
     2,
     Domain::Graphics,
     ValueType::StringEnum,
     Widget::Cycle,
     Validator::AllowedValues,
     kFramePacingValues,
     {DefaultSemantics::ProductDefault, "smooth"},
     Owner::Host,
     Scope::SignedInProfile,
     Lifecycle::ProcessRestart,
     "settings.graphics.frame_pacing.label",
     "settings.graphics.frame_pacing.help",
     "always",
     "launcher argv: --native_present_mode (native stages only; smooth=1 MAILBOX, classic=0 FIFO)",
     {},
     RequestedEffectivePresentation::RequestedOnly,
     {},
     "unset follows the product default Smooth; Classic emits --native_present_mode=0; emulated stages never receive the flag",
     "launcher.frame_pacing.native_present_mode_argv"},
    {kSchemaVersion,
     "display.aspect",
     "display",
     10,
     9,
     Domain::Display,
     ValueType::StringEnum,
     Widget::Cycle,
     Validator::AllowedValues,
     kAspectValues,
     {DefaultSemantics::ProductDefault, "fill"},
     Owner::Host,
     Scope::SignedInProfile,
     Lifecycle::ProcessRestart,
     "settings.display.aspect.label",
     "settings.display.aspect.help",
     "always",
     "launcher argv: --native_aspect (native stages only; fill, letterbox or stretch)",
     {},
     RequestedEffectivePresentation::RequestedOnly,
     {},
     "unset follows the product default; every value emits --native_aspect=<value>; emulated stages never receive the flag",
     "launcher.aspect.native_aspect_argv"},
    {kSchemaVersion,
     "graphics.movie_gap_hold",
     "performance",
     20,
     3,
     Domain::Graphics,
     ValueType::Boolean,
     Widget::Toggle,
     Validator::Boolean,
     kMovieGapHoldValues,
     {DefaultSemantics::ProductDefault, "true"},
     Owner::Host,
     Scope::SignedInProfile,
     Lifecycle::ProcessRestart,
     "settings.graphics.movie_gap_hold.label",
     "settings.graphics.movie_gap_hold.help",
     "always",
     "launcher argv: --native_movie_gap_hold (native stages only; true holds the last frame over the gap between two movies, false is the console's black frame)",
     {},
     RequestedEffectivePresentation::RequestedOnly,
     {},
     "unset follows the product default On; every value emits --native_movie_gap_hold=<value>; emulated stages never receive the flag",
     "launcher.movie_gap_hold.native_movie_gap_hold_argv"},
    {kSchemaVersion,
     "controls.gamepad_prompt_labels",
     "controls",
     50,
     4,
     Domain::Controls,
     ValueType::StringEnum,
     Widget::Cycle,
     Validator::AllowedValues,
     kGamepadPromptLabelValues,
     {DefaultSemantics::RuntimeDefault, "unset"},
     Owner::Host,
     Scope::SignedInProfile,
     Lifecycle::HotApply,
     "settings.controls.gamepad_prompt_labels.label",
     "settings.controls.gamepad_prompt_labels.help",
     "always",
     kGamepadPromptTitleBinding,
     {},
     RequestedEffectivePresentation::RequestedOnly,
     {},
     kGamepadPromptRecovery,
     kGamepadPromptAcceptance},
    {kSchemaVersion,
     "launcher.ui_scale",
     "launcher",
     55,
     1,
     Domain::Launcher,
     ValueType::StringEnum,
     Widget::Cycle,
     Validator::AllowedValues,
     kUiScaleValues,
     {DefaultSemantics::ProductDefault, "100"},
     Owner::Host,
     Scope::SignedInProfile,
     Lifecycle::HotApply,
     "settings.launcher.ui_scale.label",
     "settings.launcher.ui_scale.help",
     "always",
     kLauncherPresentationBinding,
     {},
     RequestedEffectivePresentation::RequestedOnly,
     {},
     kUiScaleRecovery,
     "launcher.ui_scale.layout_gate_150"},
    {kSchemaVersion,
     "launcher.high_contrast",
     "launcher",
     55,
     2,
     Domain::Launcher,
     ValueType::Boolean,
     Widget::Toggle,
     Validator::Boolean,
     kLauncherFlagValues,
     {DefaultSemantics::ProductDefault, "false"},
     Owner::Host,
     Scope::SignedInProfile,
     Lifecycle::HotApply,
     "settings.launcher.high_contrast.label",
     "settings.launcher.high_contrast.help",
     "always",
     kLauncherPresentationBinding,
     {},
     RequestedEffectivePresentation::RequestedOnly,
     {},
     kHighContrastRecovery,
     "launcher.high_contrast.token_sheet_swap"},
    {kSchemaVersion,
     "launcher.reduce_motion",
     "launcher",
     55,
     3,
     Domain::Launcher,
     ValueType::Boolean,
     Widget::Toggle,
     Validator::Boolean,
     kLauncherFlagValues,
     {DefaultSemantics::ProductDefault, "false"},
     Owner::Host,
     Scope::SignedInProfile,
     Lifecycle::HotApply,
     "settings.launcher.reduce_motion.label",
     "settings.launcher.reduce_motion.help",
     "always",
     kLauncherPresentationBinding,
     {},
     RequestedEffectivePresentation::RequestedOnly,
     {},
     kReduceMotionRecovery,
     "launcher.reduce_motion.static_bars_no_transitions"},
    {kSchemaVersion,
     "launcher.quick_start",
     "startup",
     1,
     1,
     Domain::Launcher,
     ValueType::Boolean,
     Widget::Toggle,
     Validator::Boolean,
     kLauncherFlagValues,
     {DefaultSemantics::ProductDefault, "false"},
     Owner::Host,
     Scope::SignedInProfile,
     Lifecycle::HotApply,
     "settings.launcher.quick_start.label",
     "settings.launcher.quick_start.help",
     "always",
     kLauncherBehaviourBinding,
     {},
     RequestedEffectivePresentation::RequestedOnly,
     {},
     kQuickStartRecovery,
     "launcher.quick_start.splash_then_play"},
    {kSchemaVersion,
     "controls.rumble",
     "controls",
     50,
     1,
     Domain::Controls,
     ValueType::Boolean,
     Widget::Toggle,
     Validator::Boolean,
     kRumbleValues,
     {DefaultSemantics::RuntimeDefault, "unset"},
     Owner::Title,
     Scope::SaveSlot,
     Lifecycle::Previewable,
     "settings.controls.rumble.label",
     "settings.controls.rumble.help",
     "verified_live_title_readback",
     "globalinfo.options.controllerpreferences[0].vibrationon",
     {},
     RequestedEffectivePresentation::RequestedAndEffective,
     {},
     "discard restores the verified live baseline; Apply publishes the value "
     "to the stock title-save serializer",
     "title-settings-controls-rumble-save"},
    {kSchemaVersion,
     "display.brightness",
     "display",
     10,
     6,
     Domain::Display,
     ValueType::Integer,
     Widget::Cycle,
     Validator::AllowedValues,
     kBrightnessValues,
     {DefaultSemantics::ProductDefault, "5"},
     Owner::Title,
     Scope::Session,
     Lifecycle::Previewable,
     "settings.display.brightness.label",
     "settings.display.brightness.help",
     "verified_live_title_readback",
     "se_brightness; menu_adjust_brightness; retail ScreenFX update targets "
     "viewport 0 and also viewport 1 only while InSplitScreenGame",
     {},
     RequestedEffectivePresentation::RequestedAndEffective,
     {},
     "process restart resets to the retail default 5; no persistence is "
     "claimed, nor are future or inactive viewport, per-player, HDR/gamma, "
     "network-sync, or rendered-pixel effects",
     "title-settings-display-brightness-static-contract"},
    {kSchemaVersion,
     "controls.camera.invert_y",
     "controls",
     50,
     3,
     Domain::Controls,
     ValueType::Boolean,
     Widget::Toggle,
     Validator::Boolean,
     kCameraInvertYValues,
     {DefaultSemantics::ProductDefault, "true"},
     Owner::Platform,
     Scope::SignedInProfile,
     Lifecycle::Previewable,
     "settings.controls.camera.invert_y.label",
     "settings.controls.camera.invert_y.help",
     "verified_live_title_camera_readback",
     "Xbox Game Profile GSID3 0x10040002 -> default_user_axis_inversion -> "
     "CameraLookAround islookaroundyinverted/lookaroundsetinverty",
     {},
     RequestedEffectivePresentation::RequestedAndEffective,
     {},
     "preview and discard affect only the current skater camera; Apply does "
     "not write GSID3 or update default_user_axis_inversion; fresh or "
     "replaced skater cameras re-inherit the current global seed; cold start "
     "initializes that seed true, while an unavailable or failed later GSID3 "
     "read leaves it unchanged",
     "title-settings-controls-camera-invert-y-platform-seed"},
    {kSchemaVersion,
     "video.subtitles",
     "display",
     10,
     8,
     Domain::Display,
     ValueType::Boolean,
     Widget::Toggle,
     Validator::Boolean,
     kSubtitlesValues,
     {DefaultSemantics::RuntimeDefault, "unset"},
     Owner::Title,
     Scope::SaveSlot,
     Lifecycle::Previewable,
     "settings.video.subtitles.label",
     "settings.video.subtitles.help",
     "verified_live_title_global_flag_readback && !in_network_game",
     "NO_DISPLAY_CUTSCENE_SUBTITLES global flag 462 (inverted: false=set/"
     "suppressed, true=unset/allowed)",
     {},
     RequestedEffectivePresentation::RequestedOnly,
     kSubtitlesDependencies,
     "preview and discard restore the captured flag; Apply delegates to the "
     "stock title SaveSlot state; no localized-media, visual-load, "
     "cross-slot, universal suppression, or effective-output claim",
     "title-settings-video-subtitles-save-slot-contract"},
    {kSchemaVersion,
     "hud.trick_string",
     "display",
     10,
     7,
     Domain::Display,
     ValueType::Boolean,
     Widget::Toggle,
     Validator::Boolean,
     kHudTrickStringValues,
     {DefaultSemantics::ProductDefault, "true"},
     Owner::Title,
     Scope::SaveSlot,
     Lifecycle::Previewable,
     "settings.hud.trick_string.label",
     "settings.hud.trick_string.help",
     "verified_live_title_global_flag_readback",
     "NO_DISPLAY_TRICKSTRING global flag 417 (inverted: false=set/"
     "suppressed, true=unset/allowed); also gates score-pot and multiplier "
     "feedback",
     {},
     RequestedEffectivePresentation::RequestedAndEffective,
     kHudTrickStringDependencies,
     "preview and discard restore the captured flag; Apply delegates to the "
     "stock title SaveSlot state; effective means the exact live flag, not "
     "proof that a visual widget exists; no visual-load restoration or "
     "cross-slot claim",
     "title-settings-hud-trick-string-save-slot-contract"},
};

constexpr std::size_t kCurrentLauncherSettingCount = 14;
static_assert(sizeof(kProductSettings) / sizeof(kProductSettings[0]) == 19);
static_assert(kProductSettings[kCurrentLauncherSettingCount - 1].stable_id ==
              "launcher.quick_start");
static_assert(kProductSettings[kCurrentLauncherSettingCount].stable_id ==
              "controls.rumble");

bool Empty(std::string_view value) { return value.empty(); }

void AddIssue(std::vector<ValidationIssue> *issues,
              const SettingDefinition &definition, std::string message) {
  issues->push_back({std::string(definition.stable_id), std::move(message)});
}

bool Contains(std::span<const std::string_view> values,
              std::string_view value) {
  return std::find(values.begin(), values.end(), value) != values.end();
}

bool IsCanonicalNonNegativeInteger(std::string_view value) {
  if (value.empty())
    return false;
  unsigned parsed = 0;
  const auto result =
      std::from_chars(value.data(), value.data() + value.size(), parsed);
  return result.ec == std::errc{} &&
         result.ptr == value.data() + value.size() &&
         (value == "0" || value.front() != '0');
}

std::string Join(std::span<const std::string_view> values) {
  std::string result;
  for (std::size_t i = 0; i < values.size(); ++i) {
    if (i != 0)
      result += '|';
    result += values[i];
  }
  return result;
}

std::string TsvField(std::string_view value) {
  std::string result(value);
  std::replace(result.begin(), result.end(), '\t', ' ');
  std::replace(result.begin(), result.end(), '\n', ' ');
  std::replace(result.begin(), result.end(), '\r', ' ');
  return result;
}

std::string JsonString(std::string_view value) {
  std::string result = "\"";
  for (const unsigned char character : value) {
    switch (character) {
    case '\\':
      result += "\\\\";
      break;
    case '"':
      result += "\\\"";
      break;
    case '\b':
      result += "\\b";
      break;
    case '\f':
      result += "\\f";
      break;
    case '\n':
      result += "\\n";
      break;
    case '\r':
      result += "\\r";
      break;
    case '\t':
      result += "\\t";
      break;
    default:
      if (character < 0x20) {
        constexpr char kHex[] = "0123456789abcdef";
        result += "\\u00";
        result += kHex[character >> 4];
        result += kHex[character & 0xf];
      } else {
        result += static_cast<char>(character);
      }
    }
  }
  result += '"';
  return result;
}

std::vector<const SettingDefinition *>
Ordered(std::span<const SettingDefinition> definitions) {
  std::vector<const SettingDefinition *> ordered;
  ordered.reserve(definitions.size());
  for (const SettingDefinition &definition : definitions)
    ordered.push_back(&definition);
  std::stable_sort(ordered.begin(), ordered.end(),
                   [](const auto *left, const auto *right) {
                     if (left->page_order != right->page_order)
                       return left->page_order < right->page_order;
                     if (left->page != right->page)
                       return left->page < right->page;
                     if (left->row_order != right->row_order)
                       return left->row_order < right->row_order;
                     return left->stable_id < right->stable_id;
                   });
  return ordered;
}

} // namespace

#define THPS_ENUM_STRING_CASE(type, name)                                      \
  case type::name:                                                             \
    return #name

std::string_view ToString(Domain value) {
  switch (value) {
    THPS_ENUM_STRING_CASE(Domain, Display);
    THPS_ENUM_STRING_CASE(Domain, Graphics);
    THPS_ENUM_STRING_CASE(Domain, Controls);
    THPS_ENUM_STRING_CASE(Domain, Launcher);
    THPS_ENUM_STRING_CASE(Domain, InternalCompatibility);
  }
  return "unknown";
}

std::string_view ToString(ValueType value) {
  switch (value) {
    THPS_ENUM_STRING_CASE(ValueType, Boolean);
    THPS_ENUM_STRING_CASE(ValueType, Integer);
    THPS_ENUM_STRING_CASE(ValueType, StringEnum);
    THPS_ENUM_STRING_CASE(ValueType, CompositeBoolean);
  }
  return "unknown";
}

std::string_view ToString(Widget value) {
  switch (value) {
    THPS_ENUM_STRING_CASE(Widget, Toggle);
    THPS_ENUM_STRING_CASE(Widget, Cycle);
  }
  return "unknown";
}

std::string_view ToString(Validator value) {
  switch (value) {
    THPS_ENUM_STRING_CASE(Validator, Boolean);
    THPS_ENUM_STRING_CASE(Validator, NonNegativeInteger);
    THPS_ENUM_STRING_CASE(Validator, AllowedValues);
  }
  return "unknown";
}

std::string_view ToString(DefaultSemantics value) {
  switch (value) {
    THPS_ENUM_STRING_CASE(DefaultSemantics, RuntimeDefault);
    THPS_ENUM_STRING_CASE(DefaultSemantics, ProductDefault);
  }
  return "unknown";
}

std::string_view ToString(Owner value) {
  switch (value) {
    THPS_ENUM_STRING_CASE(Owner, Host);
    THPS_ENUM_STRING_CASE(Owner, Title);
    THPS_ENUM_STRING_CASE(Owner, InternalCompatibility);
    THPS_ENUM_STRING_CASE(Owner, Platform);
  }
  return "unknown";
}

std::string_view ToString(Scope value) {
  switch (value) {
    THPS_ENUM_STRING_CASE(Scope, SignedInProfile);
    THPS_ENUM_STRING_CASE(Scope, InstallWide);
    THPS_ENUM_STRING_CASE(Scope, Session);
    THPS_ENUM_STRING_CASE(Scope, DerivedEffective);
    THPS_ENUM_STRING_CASE(Scope, SaveSlot);
  }
  return "unknown";
}

std::string_view ToString(Lifecycle value) {
  switch (value) {
    THPS_ENUM_STRING_CASE(Lifecycle, HotApply);
    THPS_ENUM_STRING_CASE(Lifecycle, Previewable);
    THPS_ENUM_STRING_CASE(Lifecycle, RendererReinit);
    THPS_ENUM_STRING_CASE(Lifecycle, TitleReload);
    THPS_ENUM_STRING_CASE(Lifecycle, ProcessRestart);
  }
  return "unknown";
}

std::string_view ToString(RequestedEffectivePresentation value) {
  switch (value) {
    THPS_ENUM_STRING_CASE(RequestedEffectivePresentation, RequestedOnly);
    THPS_ENUM_STRING_CASE(RequestedEffectivePresentation,
                          RequestedAndEffective);
    THPS_ENUM_STRING_CASE(RequestedEffectivePresentation, EffectiveOnly);
    THPS_ENUM_STRING_CASE(RequestedEffectivePresentation,
                          InternalCompatibilityOnly);
  }
  return "unknown";
}

#undef THPS_ENUM_STRING_CASE

std::span<const SettingDefinition> ProductSettings() {
  return kProductSettings;
}

std::span<const SettingDefinition> CurrentLauncherSettings() {
  return {kProductSettings, kCurrentLauncherSettingCount};
}

std::optional<SettingLookup> LookupSetting(
    std::span<const SettingDefinition> definitions, std::string_view id) {
  std::optional<SettingLookup> found;
  for (const SettingDefinition& definition : definitions) {
    const bool canonical = definition.stable_id == id;
    const bool alias = Contains(definition.migration_aliases, id);
    if (!canonical && !alias) continue;
    if (found || (canonical && alias)) return std::nullopt;
    found = SettingLookup{&definition, definition.stable_id, alias};
  }
  return found;
}

std::optional<SettingLookup> LookupCurrentLauncherSetting(std::string_view id) {
  return LookupSetting(CurrentLauncherSettings(), id);
}

std::optional<SettingLookup> LookupProductSetting(std::string_view id) {
  return LookupSetting(ProductSettings(), id);
}

static std::optional<std::string> NormalizeDefinitionScalar(
    const SettingDefinition& definition, std::string_view scalar) {
  switch (definition.validator) {
    case Validator::Boolean:
      if (scalar == "true" || scalar == "false") return std::string(scalar);
      return std::nullopt;
    case Validator::NonNegativeInteger: {
      if (scalar.empty()) return std::nullopt;
      unsigned long long value = 0;
      const auto parsed = std::from_chars(scalar.data(), scalar.data() + scalar.size(), value);
      if (parsed.ec != std::errc{} || parsed.ptr != scalar.data() + scalar.size() ||
          value > static_cast<unsigned long long>(std::numeric_limits<int>::max()))
        return std::nullopt;
      return std::to_string(value);
    }
    case Validator::AllowedValues:
      if ((definition.value_type == ValueType::StringEnum ||
           definition.value_type == ValueType::Integer) &&
          Contains(definition.allowed_values, scalar))
        return std::string(scalar);
      return std::nullopt;
  }
  return std::nullopt;
}

std::optional<std::string> NormalizeSettingScalar(
    std::span<const SettingDefinition> definitions,
    std::string_view stable_id, std::string_view scalar) {
  const auto lookup = LookupSetting(definitions, stable_id);
  if (!lookup || lookup->matched_alias) return std::nullopt;
  return NormalizeDefinitionScalar(*lookup->definition, scalar);
}

std::optional<std::string> NormalizeCurrentLauncherScalar(
    std::string_view stable_id, std::string_view scalar) {
  return NormalizeSettingScalar(CurrentLauncherSettings(), stable_id, scalar);
}

std::optional<std::string> NormalizeProductSettingScalar(
    std::string_view stable_id, std::string_view scalar) {
  return NormalizeSettingScalar(ProductSettings(), stable_id, scalar);
}

bool IsLauncherGamepadPromptLabelsContract(
    const SettingDefinition& definition) {
  return definition.schema_version == kSchemaVersion &&
         definition.stable_id == "controls.gamepad_prompt_labels" &&
         definition.domain == Domain::Controls &&
         definition.value_type == ValueType::StringEnum &&
         definition.widget == Widget::Cycle &&
         definition.validator == Validator::AllowedValues &&
         definition.allowed_values.size() ==
             std::size(kGamepadPromptLabelValues) &&
         std::equal(definition.allowed_values.begin(),
                    definition.allowed_values.end(),
                    std::begin(kGamepadPromptLabelValues),
                    std::end(kGamepadPromptLabelValues)) &&
         definition.default_value.semantics ==
             DefaultSemantics::RuntimeDefault &&
         definition.default_value.value == "unset" &&
         definition.owner == Owner::Host &&
         definition.scope == Scope::SignedInProfile &&
         definition.lifecycle == Lifecycle::HotApply &&
         definition.capability_predicate == "always" &&
         definition.title_binding == kGamepadPromptTitleBinding &&
         definition.requested_effective ==
             RequestedEffectivePresentation::RequestedOnly &&
         definition.migration_aliases.empty() &&
         definition.dependencies.empty() &&
         definition.recovery_behavior == kGamepadPromptRecovery &&
         definition.acceptance_fixture == kGamepadPromptAcceptance;
}

bool IsLauncherOutputFitContract(const SettingDefinition& definition) {
  return definition.schema_version == kSchemaVersion &&
         definition.stable_id == "display.output_fit" &&
         definition.domain == Domain::Display &&
         definition.value_type == ValueType::StringEnum &&
         definition.widget == Widget::Cycle &&
         definition.validator == Validator::AllowedValues &&
         definition.allowed_values.size() == std::size(kOutputFitValues) &&
         std::equal(definition.allowed_values.begin(),
                    definition.allowed_values.end(),
                    std::begin(kOutputFitValues), std::end(kOutputFitValues)) &&
         definition.default_value.semantics ==
             DefaultSemantics::ProductDefault &&
         definition.default_value.value == "preserve_aspect" &&
         definition.owner == Owner::Host &&
         definition.scope == Scope::SignedInProfile &&
         definition.lifecycle == Lifecycle::ProcessRestart &&
         definition.capability_predicate == "always" &&
         definition.requested_effective ==
             RequestedEffectivePresentation::RequestedAndEffective &&
         definition.migration_aliases.empty();
}

bool IsLauncherAspectContract(const SettingDefinition& definition) {
  return definition.schema_version == kSchemaVersion &&
         definition.stable_id == "display.aspect" &&
         definition.domain == Domain::Display &&
         definition.value_type == ValueType::StringEnum &&
         definition.widget == Widget::Cycle &&
         definition.validator == Validator::AllowedValues &&
         definition.allowed_values.size() == std::size(kAspectValues) &&
         std::equal(definition.allowed_values.begin(),
                    definition.allowed_values.end(), std::begin(kAspectValues),
                    std::end(kAspectValues)) &&
         definition.default_value.semantics ==
             DefaultSemantics::ProductDefault &&
         std::find(std::begin(kAspectValues), std::end(kAspectValues),
                   definition.default_value.value) != std::end(kAspectValues) &&
         definition.owner == Owner::Host &&
         definition.scope == Scope::SignedInProfile &&
         definition.lifecycle == Lifecycle::ProcessRestart &&
         definition.capability_predicate == "always" &&
         definition.requested_effective ==
             RequestedEffectivePresentation::RequestedOnly &&
         definition.migration_aliases.empty();
}

bool IsLauncherFramePacingContract(const SettingDefinition& definition) {
  return definition.schema_version == kSchemaVersion &&
         definition.stable_id == "graphics.frame_pacing" &&
         definition.domain == Domain::Graphics &&
         definition.value_type == ValueType::StringEnum &&
         definition.widget == Widget::Cycle &&
         definition.validator == Validator::AllowedValues &&
         definition.allowed_values.size() == std::size(kFramePacingValues) &&
         std::equal(definition.allowed_values.begin(),
                    definition.allowed_values.end(),
                    std::begin(kFramePacingValues),
                    std::end(kFramePacingValues)) &&
         definition.default_value.semantics ==
             DefaultSemantics::ProductDefault &&
         definition.default_value.value == "smooth" &&
         definition.owner == Owner::Host &&
         definition.scope == Scope::SignedInProfile &&
         definition.lifecycle == Lifecycle::ProcessRestart &&
         definition.capability_predicate == "always" &&
         definition.requested_effective ==
             RequestedEffectivePresentation::RequestedOnly &&
         definition.migration_aliases.empty();
}

bool IsLauncherMovieGapHoldContract(const SettingDefinition& definition) {
  return definition.schema_version == kSchemaVersion &&
         definition.stable_id == "graphics.movie_gap_hold" &&
         definition.domain == Domain::Graphics &&
         definition.value_type == ValueType::Boolean &&
         definition.widget == Widget::Toggle &&
         definition.validator == Validator::Boolean &&
         definition.allowed_values.size() == std::size(kMovieGapHoldValues) &&
         std::equal(definition.allowed_values.begin(),
                    definition.allowed_values.end(),
                    std::begin(kMovieGapHoldValues),
                    std::end(kMovieGapHoldValues)) &&
         definition.default_value.semantics ==
             DefaultSemantics::ProductDefault &&
         definition.default_value.value == "true" &&
         definition.owner == Owner::Host &&
         definition.scope == Scope::SignedInProfile &&
         definition.lifecycle == Lifecycle::ProcessRestart &&
         definition.capability_predicate == "always" &&
         definition.requested_effective ==
             RequestedEffectivePresentation::RequestedOnly &&
         definition.migration_aliases.empty();
}

namespace {
bool LauncherPresentationBase(const SettingDefinition& definition,
                              std::string_view id, ValueType type,
                              Widget widget, Validator validator,
                              std::span<const std::string_view> values,
                              std::string_view default_value,
                              std::uint32_t row, std::string_view recovery,
                              std::string_view page = "launcher",
                              std::uint32_t page_order = 55,
                              std::string_view binding =
                                  kLauncherPresentationBinding) {
  return definition.schema_version == kSchemaVersion &&
         definition.stable_id == id && definition.page == page &&
         definition.page_order == page_order && definition.row_order == row &&
         definition.domain == Domain::Launcher &&
         definition.value_type == type && definition.widget == widget &&
         definition.validator == validator &&
         definition.allowed_values.size() == values.size() &&
         std::equal(definition.allowed_values.begin(),
                    definition.allowed_values.end(), values.begin(),
                    values.end()) &&
         definition.default_value.semantics ==
             DefaultSemantics::ProductDefault &&
         definition.default_value.value == default_value &&
         definition.owner == Owner::Host &&
         definition.scope == Scope::SignedInProfile &&
         definition.lifecycle == Lifecycle::HotApply &&
         definition.capability_predicate == "always" &&
         definition.title_binding == binding &&
         definition.requested_effective ==
             RequestedEffectivePresentation::RequestedOnly &&
         definition.migration_aliases.empty() &&
         definition.dependencies.empty() &&
         definition.recovery_behavior == recovery;
}
}  // namespace

bool IsLauncherUiScaleContract(const SettingDefinition& definition) {
  return LauncherPresentationBase(
      definition, "launcher.ui_scale", ValueType::StringEnum, Widget::Cycle,
      Validator::AllowedValues, kUiScaleValues, "100", 1, kUiScaleRecovery);
}

bool IsLauncherHighContrastContract(const SettingDefinition& definition) {
  return LauncherPresentationBase(
      definition, "launcher.high_contrast", ValueType::Boolean, Widget::Toggle,
      Validator::Boolean, kLauncherFlagValues, "false", 2,
      kHighContrastRecovery);
}

bool IsLauncherReduceMotionContract(const SettingDefinition& definition) {
  return LauncherPresentationBase(
      definition, "launcher.reduce_motion", ValueType::Boolean, Widget::Toggle,
      Validator::Boolean, kLauncherFlagValues, "false", 3,
      kReduceMotionRecovery);
}

bool IsLauncherQuickStartContract(const SettingDefinition& definition) {
  return LauncherPresentationBase(
      definition, "launcher.quick_start", ValueType::Boolean, Widget::Toggle,
      Validator::Boolean, kLauncherFlagValues, "false", 1, kQuickStartRecovery,
      "startup", 1, kLauncherBehaviourBinding);
}

bool IsLauncherPresentationContract(const SettingDefinition& definition) {
  return IsLauncherUiScaleContract(definition) ||
         IsLauncherHighContrastContract(definition) ||
         IsLauncherReduceMotionContract(definition) ||
         IsLauncherQuickStartContract(definition);
}

std::optional<bool> ResolveBooleanDefault(const SettingDefinition& definition) {
  if (definition.value_type != ValueType::Boolean &&
      definition.value_type != ValueType::CompositeBoolean)
    return std::nullopt;
  if (definition.default_value.semantics == DefaultSemantics::RuntimeDefault) {
    if (definition.default_value.value != "unset") return std::nullopt;
    return std::nullopt;
  }
  if (definition.default_value.value == "true") return true;
  if (definition.default_value.value == "false") return false;
  return std::nullopt;
}

std::vector<ValidationIssue>
Validate(std::span<const SettingDefinition> definitions) {
  std::vector<ValidationIssue> issues;
  std::unordered_set<std::string_view> ids;
  std::unordered_set<std::string> page_orders;

  for (const SettingDefinition &definition : definitions) {
    if (definition.schema_version != kSchemaVersion)
      AddIssue(&issues, definition,
               "schema version does not match registry version");
    if (Empty(definition.stable_id))
      AddIssue(&issues, definition, "missing stable ID");
    if (!ids.insert(definition.stable_id).second)
      AddIssue(&issues, definition, "duplicate stable ID or alias collision");
    for (const std::string_view alias : definition.migration_aliases) {
      if (alias.empty()) {
        AddIssue(&issues, definition, "empty migration alias");
      } else if (!ids.insert(alias).second) {
        AddIssue(&issues, definition,
                 "duplicate migration alias or canonical-ID collision");
      }
    }
    if (Empty(definition.page))
      AddIssue(&issues, definition, "missing page");
    if (definition.page_order == 0)
      AddIssue(&issues, definition, "page order must be positive");
    if (definition.row_order == 0)
      AddIssue(&issues, definition, "row order must be positive");
    const std::string page_order = std::string(definition.page) + '\x1f' +
                                   std::to_string(definition.row_order);
    if (!page_orders.insert(page_order).second)
      AddIssue(&issues, definition, "duplicate row order within page");

    if (Empty(definition.label_key))
      AddIssue(&issues, definition, "missing label key");
    if (Empty(definition.help_key))
      AddIssue(&issues, definition, "missing help key");
    if (Empty(definition.capability_predicate))
      AddIssue(&issues, definition, "missing capability predicate");
    if (Empty(definition.title_binding))
      AddIssue(&issues, definition, "missing title binding");
    if (Empty(definition.recovery_behavior))
      AddIssue(&issues, definition, "missing recovery behavior");
    if (Empty(definition.acceptance_fixture))
      AddIssue(&issues, definition, "missing acceptance fixture");

    if (definition.default_value.semantics ==
        DefaultSemantics::RuntimeDefault) {
      if (definition.default_value.value != "unset")
        AddIssue(&issues, definition,
                 "runtime default must use canonical unset value");
    } else if (definition.default_value.value == "unset" ||
               Empty(definition.default_value.value)) {
      AddIssue(&issues, definition,
               "product default must contain a concrete value");
    }

    if (definition.validator == Validator::AllowedValues) {
      if (definition.value_type != ValueType::StringEnum &&
          definition.value_type != ValueType::Integer)
        AddIssue(&issues, definition,
                 "allowed-values validator requires StringEnum or Integer");
      if (definition.allowed_values.empty())
        AddIssue(&issues, definition, "allowed-values validator needs values");
      if (definition.value_type == ValueType::Integer) {
        for (const std::string_view value : definition.allowed_values) {
          if (!IsCanonicalNonNegativeInteger(value))
            AddIssue(&issues, definition,
                     "integer allowed value is not canonical");
        }
      }
    } else if (definition.validator == Validator::NonNegativeInteger) {
      if (definition.value_type != ValueType::Integer)
        AddIssue(&issues, definition, "integer validator requires Integer");
      if (!definition.allowed_values.empty())
        AddIssue(&issues, definition,
                 "integer validator cannot have static allowed values");
    } else if (definition.value_type != ValueType::Boolean &&
               definition.value_type != ValueType::CompositeBoolean) {
      AddIssue(&issues, definition,
               "boolean validator requires a boolean value type");
    }

    if (definition.widget == Widget::Toggle &&
        definition.value_type != ValueType::Boolean &&
        definition.value_type != ValueType::CompositeBoolean)
      AddIssue(&issues, definition,
               "toggle widget requires a boolean value type");
    if (definition.value_type == ValueType::StringEnum &&
        definition.widget != Widget::Cycle)
      AddIssue(&issues, definition, "StringEnum requires the cycle widget");

    if (definition.default_value.semantics ==
        DefaultSemantics::ProductDefault) {
      const std::string_view value = definition.default_value.value;
      if ((definition.value_type == ValueType::Boolean ||
           definition.value_type == ValueType::CompositeBoolean) &&
          value != "true" && value != "false")
        AddIssue(&issues, definition,
                 "boolean product default is not canonical");
      if (definition.value_type == ValueType::Integer &&
          !IsCanonicalNonNegativeInteger(value))
        AddIssue(&issues, definition, "integer product default is invalid");
      if (definition.value_type == ValueType::Integer &&
          definition.validator == Validator::AllowedValues &&
          !Contains(definition.allowed_values, value))
        AddIssue(&issues, definition,
                 "integer product default is not allowed");
      if (definition.value_type == ValueType::StringEnum &&
          !Contains(definition.allowed_values, value))
        AddIssue(&issues, definition, "enum product default is not allowed");
    }

    if (definition.scope == Scope::DerivedEffective &&
        definition.requested_effective !=
            RequestedEffectivePresentation::EffectiveOnly)
      AddIssue(&issues, definition,
               "derived-effective scope requires effective-only presentation");
    if (definition.requested_effective ==
            RequestedEffectivePresentation::EffectiveOnly &&
        definition.lifecycle != Lifecycle::HotApply)
      AddIssue(&issues, definition,
               "effective-only values cannot request a restart lifecycle");
    if (definition.domain == Domain::InternalCompatibility &&
        definition.requested_effective !=
            RequestedEffectivePresentation::InternalCompatibilityOnly)
      AddIssue(&issues, definition,
               "internal compatibility cannot claim player requested/effective "
               "presentation");
  }

  return issues;
}

std::string RenderCensusTsv(std::span<const SettingDefinition> definitions) {
  const auto ordered = Ordered(definitions);

  std::ostringstream out;
  out << "schema_version\tpage\tpage_order\trow_order\tstable_"
         "id\tdomain\twidget\tvalue_type"
         "\tvalidator\tallowed_values\tdefault_semantics\tdefault_value\towner"
         "\tscope\tlifecycle\tcapability_predicate\tdependencies"
         "\trequested_effective\tlabel_key\thelp_key\ttitle_binding"
         "\tmigration_aliases\trecovery_behavior\tacceptance_fixture\n";
  for (const SettingDefinition *definition : ordered) {
    out << definition->schema_version << '\t' << TsvField(definition->page)
        << '\t' << definition->page_order << '\t' << definition->row_order
        << '\t' << TsvField(definition->stable_id) << '\t'
        << ToString(definition->domain) << '\t' << ToString(definition->widget)
        << '\t' << ToString(definition->value_type) << '\t'
        << ToString(definition->validator) << '\t'
        << TsvField(Join(definition->allowed_values)) << '\t'
        << ToString(definition->default_value.semantics) << '\t'
        << TsvField(definition->default_value.value) << '\t'
        << ToString(definition->owner) << '\t' << ToString(definition->scope)
        << '\t' << ToString(definition->lifecycle) << '\t'
        << TsvField(definition->capability_predicate) << '\t'
        << TsvField(Join(definition->dependencies)) << '\t'
        << ToString(definition->requested_effective) << '\t'
        << TsvField(definition->label_key) << '\t'
        << TsvField(definition->help_key) << '\t'
        << TsvField(definition->title_binding) << '\t'
        << TsvField(Join(definition->migration_aliases)) << '\t'
        << TsvField(definition->recovery_behavior) << '\t'
        << TsvField(definition->acceptance_fixture) << '\n';
  }
  return out.str();
}

std::string RenderCurrentLauncherCensusTsv() {
  return RenderCensusTsv(CurrentLauncherSettings());
}

std::string RenderProductCensusTsv() {
  return RenderCensusTsv(ProductSettings());
}

std::string RenderCensusJson(std::span<const SettingDefinition> definitions) {
  const auto ordered = Ordered(definitions);
  std::ostringstream out;
  out << "{\"schema_version\":" << kSchemaVersion << ",\"rows\":[";
  for (std::size_t index = 0; index < ordered.size(); ++index) {
    const SettingDefinition &row = *ordered[index];
    if (index != 0)
      out << ',';
    out << "{\"page\":" << JsonString(row.page)
        << ",\"page_order\":" << row.page_order
        << ",\"row_order\":" << row.row_order
        << ",\"stable_id\":" << JsonString(row.stable_id)
        << ",\"widget\":" << JsonString(ToString(row.widget))
        << ",\"value_type\":" << JsonString(ToString(row.value_type))
        << ",\"owner\":" << JsonString(ToString(row.owner))
        << ",\"scope\":" << JsonString(ToString(row.scope))
        << ",\"lifecycle\":" << JsonString(ToString(row.lifecycle))
        << ",\"capability_predicate\":" << JsonString(row.capability_predicate)
        << ",\"dependencies\":[";
    for (std::size_t dependency = 0; dependency < row.dependencies.size();
         ++dependency) {
      if (dependency != 0)
        out << ',';
      out << JsonString(row.dependencies[dependency]);
    }
    out << "],\"requested_effective_presentation\":"
        << JsonString(ToString(row.requested_effective))
        << ",\"help_key\":" << JsonString(row.help_key)
        << ",\"localization_keys\":[" << JsonString(row.label_key) << ','
        << JsonString(row.help_key) << ']'
        << ",\"recovery_behavior\":" << JsonString(row.recovery_behavior)
        << ",\"acceptance_fixture\":" << JsonString(row.acceptance_fixture)
        << '}';
  }
  out << "]}\n";
  return out.str();
}

std::string RenderCurrentLauncherCensusJson() {
  return RenderCensusJson(CurrentLauncherSettings());
}

std::string RenderProductCensusJson() {
  return RenderCensusJson(ProductSettings());
}

} // namespace thps::setting_schema
