#pragma once

#include <cstdint>
#include <span>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace thps::setting_schema {

inline constexpr std::uint32_t kSchemaVersion = 1;

enum class Domain {
  Display,
  Graphics,
  Controls,
  Launcher,
  InternalCompatibility,
};

enum class ValueType {
  Boolean,
  Integer,
  StringEnum,
  CompositeBoolean,
};

enum class Widget {
  Toggle,
  Cycle,
};

enum class Validator {
  Boolean,
  NonNegativeInteger,
  AllowedValues,
};

enum class DefaultSemantics {
  RuntimeDefault,
  ProductDefault,
};

enum class Owner {
  Host,
  Title,
  InternalCompatibility,
  Platform,
};

enum class Scope {
  SignedInProfile,
  InstallWide,
  Session,
  DerivedEffective,
  SaveSlot,
};

// This is the sole lifecycle vocabulary used by the settings model. Keep the
// spelling aligned with the production plan: consumers serialize these names.
enum class Lifecycle {
  HotApply,
  Previewable,
  RendererReinit,
  TitleReload,
  ProcessRestart,
};

enum class RequestedEffectivePresentation {
  RequestedOnly,
  RequestedAndEffective,
  EffectiveOnly,
  InternalCompatibilityOnly,
};

struct DefaultValue {
  DefaultSemantics semantics;
  // Canonical scalar spelling. RuntimeDefault uses the reserved value
  // "unset"; ProductDefault contains a value valid for the setting's type.
  std::string_view value;
};

struct SettingDefinition {
  std::uint32_t schema_version;
  std::string_view stable_id;
  std::string_view page;
  std::uint32_t page_order;
  std::uint32_t row_order;
  Domain domain;
  ValueType value_type;
  Widget widget;
  Validator validator;
  std::span<const std::string_view> allowed_values;
  DefaultValue default_value;
  Owner owner;
  Scope scope;
  Lifecycle lifecycle;
  std::string_view label_key;
  std::string_view help_key;
  std::string_view capability_predicate;
  std::string_view title_binding;
  std::span<const std::string_view> migration_aliases;
  RequestedEffectivePresentation requested_effective;
  std::span<const std::string_view> dependencies;
  std::string_view recovery_behavior;
  std::string_view acceptance_fixture;
};

struct ValidationIssue {
  std::string stable_id;
  std::string message;
};

// The product registry contains every setting whose schema contract is proven.
// CurrentLauncherSettings is the strict host-persistence/argv projection of
// that registry; non-launcher rows must never enter it implicitly.
std::span<const SettingDefinition> ProductSettings();
std::span<const SettingDefinition> CurrentLauncherSettings();

struct SettingLookup {
  const SettingDefinition* definition = nullptr;
  std::string_view canonical_id;
  bool matched_alias = false;
};

// Exact lookup over the one authoritative registry span. Aliases are accepted
// only for legacy reads; writers always use canonical_id.
std::optional<SettingLookup> LookupCurrentLauncherSetting(std::string_view id);
std::optional<SettingLookup> LookupProductSetting(std::string_view id);
std::optional<SettingLookup> LookupSetting(
    std::span<const SettingDefinition> definitions, std::string_view id);
std::optional<std::string> NormalizeSettingScalar(
    std::span<const SettingDefinition> definitions,
    std::string_view stable_id, std::string_view scalar);
std::optional<bool> ResolveBooleanDefault(const SettingDefinition& definition);
std::optional<std::string> NormalizeCurrentLauncherScalar(
    std::string_view stable_id, std::string_view scalar);
std::optional<std::string> NormalizeProductSettingScalar(
    std::string_view stable_id, std::string_view scalar);

// Semantic admission gate for the one persisted launcher-only HotApply row.
// Presentation copy and ordering deliberately are not part of this contract.
bool IsLauncherGamepadPromptLabelsContract(
    const SettingDefinition& definition);

// Semantic admission gate for the presenter output-fit projection. Copy,
// ordering, and other narrative census fields deliberately do not participate.
bool IsLauncherOutputFitContract(const SettingDefinition& definition);
bool IsLauncherFramePacingContract(const SettingDefinition& definition);
// display.aspect: the native presenter's native_aspect (fill, letterbox, stretch).
bool IsLauncherAspectContract(const SettingDefinition& definition);
// graphics.movie_gap_hold: the native presenter's native_movie_gap_hold, a
// deliberate deviation from the console (On holds the last frame over the
// black frame between two movies; Off is the original behaviour).
bool IsLauncherMovieGapHoldContract(const SettingDefinition& definition);
// launcher.ui_scale / high_contrast / reduce_motion: how this launcher looks and
// moves. Never an argv or title binding.
bool IsLauncherUiScaleContract(const SettingDefinition& definition);
bool IsLauncherHighContrastContract(const SettingDefinition& definition);
bool IsLauncherReduceMotionContract(const SettingDefinition& definition);
// launcher.quick_start: whether the launcher starts Play by itself after a short
// splash. A launcher behaviour, never an argv or title binding.
bool IsLauncherQuickStartContract(const SettingDefinition& definition);
bool IsLauncherPresentationContract(const SettingDefinition& definition);

std::vector<ValidationIssue>
Validate(std::span<const SettingDefinition> definitions);

// A deterministic, generated view of the registry. This is the census source;
// callers may check it in as an artifact later without maintaining a second
// hand-written table.
std::string RenderCensusTsv(std::span<const SettingDefinition> definitions);
std::string RenderProductCensusTsv();
std::string RenderCurrentLauncherCensusTsv();
std::string RenderCensusJson(std::span<const SettingDefinition> definitions);
std::string RenderProductCensusJson();
std::string RenderCurrentLauncherCensusJson();

std::string_view ToString(Domain value);
std::string_view ToString(ValueType value);
std::string_view ToString(Widget value);
std::string_view ToString(Validator value);
std::string_view ToString(DefaultSemantics value);
std::string_view ToString(Owner value);
std::string_view ToString(Scope value);
std::string_view ToString(Lifecycle value);
std::string_view ToString(RequestedEffectivePresentation value);

} // namespace thps::setting_schema
