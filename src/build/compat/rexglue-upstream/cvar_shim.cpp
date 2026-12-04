// The game's flag table on the upstream rexglue SDK generation: see rex/cvar.h in this directory.
#include <rex/cvar.h>

#include <algorithm>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <rex/console_command.h>
#include <rex/logging/log_category.h>
#include <rex/setting.h>
#include <rex/settings_registry.h>

namespace rex::cvar {
namespace {

constexpr std::string_view kScope = "thps_p8";

class GameSettingOwner final : public rex::SettingOwner {
 public:
  GameSettingOwner() : rex::SettingOwner(kScope) {}
};

class InertOwner final : public rex::SettingOwner {
 public:
  explicit InertOwner(std::string_view scope) : rex::SettingOwner(scope) {}
  std::deque<std::unique_ptr<rex::Setting<std::string>>> members;
};

struct Table {
  std::recursive_mutex mutex;
  // Stable addresses: GetFlagInfo hands out pointers.
  std::map<std::string, std::unique_ptr<FlagEntry>, std::less<>> flags;
  // Synthesised entries for SDK settings looked up by their fork name.
  std::map<std::string, std::unique_ptr<FlagEntry>, std::less<>> sdk_entries;
  std::unordered_map<std::string, std::vector<ChangeCallback>> callbacks;
  std::vector<std::string> launch_commands;
  rex::SettingsRegistry* registry = nullptr;
  std::unique_ptr<GameSettingOwner> owner;
  std::deque<std::unique_ptr<rex::SettingBase>> settings;
  std::deque<std::unique_ptr<rex::ConsoleCommand>> commands;
  std::vector<rex::ScopeGuard> watches;
  std::deque<std::unique_ptr<InertOwner>> inert_owners;
};

Table& table() {
  static Table* t = new Table();  // never destroyed: static destructors of other TUs still unregister
  return *t;
}

// The fork name of an SDK flag the game reads -> its upstream setting. Only names the game itself reads
// (REXCVAR_QUERY / GetFlagInfo / GetFlagByName); launch-line names resolve through the SDK alias table.
constexpr std::pair<std::string_view, std::string_view> kSdkNames[] = {
    {"log_file", "log.file_name"},
    {"log_level", "log.level"},
    {"user_data_root", "app.user_root"},
    {"game_data_root", "title.game_root"},
    {"vsync", "gpu.vsync"},
    {"gpu_shader_pack_strict", "gpu.shader_pack_strict"},
    {"anisotropic_override", "gpu.xenos.anisotropic_override"},
    {"gpu_thp8_shadow_readback_folder", "gpu.vulkan.thp8_shadow_readback_folder"},
    {"gpu_thp8_shadow_readback_request", "gpu.vulkan.thp8_shadow_readback_request"},
    {"mnk_mode", "hid.mnk_mode"},
    {"fullscreen", "ui.fullscreen"},
    {"monitor", "ui.monitor"},
    {"window_width", "ui.window_width"},
    {"window_height", "ui.window_height"},
};

// Driver-scoped targets of the SDK aliases that the product's, the harness's and the route configs' launch
// lines carry (recomp/tools/upstream_flag_audit.py checks this list against them). With the driver loaded
// the driver owns them; without it RegisterMissingDriverSettings accepts them as inert text.
constexpr std::string_view kDriverScopedFlags[] = {
    "gpu.xenos.async_shader_compilation",
    "gpu.xenos.cp_pipeline",
    "gpu.xenos.depth_float24_convert_in_pixel_shader",
    "gpu.xenos.half_pixel_offset",
    "gpu.vulkan.native_attachment_readback",
    "gpu.vulkan.native_sky_tail_min_frame",
    "gpu.vulkan.native_sky_tail_readback",
    "gpu.vulkan.native_texture_readback",
    "gpu.vulkan.readback_resolve",
    "gpu.vulkan.retained_clear_payload_capacity_256",
    "gpu.vulkan.retained_clear_payload_history",
    "gpu.vulkan.retained_clear_payload_probe",
    "gpu.vulkan.thp8_7201_attachment_min_frame",
    "gpu.vulkan.thp8_7201_attachment_readback",
    "gpu.vulkan.thp8_7373_attachment_readback",
    "gpu.vulkan.thp8_adee_attachment_readback",
    "gpu.vulkan.thp8_shadow_map_texture_probe",
    "gpu.vulkan.thp8_shadow_raw_depth_min_frame",
    "gpu.vulkan.thp8_shadow_raw_depth_probe",
    "gpu.vulkan.vertex_payload_probe",
};

// Game flags that launch lines carry (native-launch.args, shipped-defaults-v1.tsv, stage launch.args, deck_level_run.sh, the route
// config) but that only a diagnostic build configuration defines (THPS_UI_GEOMETRY_DIAGNOSTICS: title_constant_order_bridge.cpp and
// its siblings; THPS_TITLE_STATE_DIAGNOSTICS; THPS_RESOURCE_RETIREMENT_DIAGNOSTICS). The fork's parser ignored a flag no TU
// defined; upstream ends startup on it. A build without the defining TU accepts them as inert text settings (thps_p8.<name>, flat
// alias), as the fork's product effectively did. Found by --thps_check_launch_args on stage pb620up (merge doc 7.6.2).
constexpr std::string_view kOtherConfigurationFlags[] = {
    "guest_resource_retirement_guard", "native_capture_pose_basis", "native_capture_pose_camera",
    "native_title_allocation_order", "native_title_clear_inputs", "native_title_constant_order",
    "native_title_cpu_frame_assembly", "native_title_ground_material_audit", "native_title_indexed_constants_audit",
    "native_title_live_from_clear", "native_title_live_full_pass", "native_title_live_material_frame_skip",
    "native_title_live_scene_min_frame", "native_title_live_scene_min_order", "native_title_live_scene_pair_gate",
    "native_title_live_scene_pair_gate_target", "native_title_live_scene_post_mark_min_frame", "native_title_live_takeover",
    "native_title_operation_audit", "native_title_operation_order", "native_title_output_identity",
    "native_title_pose_witness", "native_title_postfx_inputs", "native_title_resolve_inputs",
    "native_title_scene_geometry_audit", "native_title_scene_inputs", "native_title_shader_directory", "title_state_probe",
};

std::string FullName(std::string_view flat) {
  return std::string(kScope) + "." + std::string(flat);
}

void NotifyCallbacks(std::string_view name, std::string_view value) {
  std::vector<ChangeCallback> calls;
  {
    auto& t = table();
    std::lock_guard lock(t.mutex);
    if (auto it = t.callbacks.find(std::string(name)); it != t.callbacks.end()) calls = it->second;
  }
  for (auto& call : calls) call(name, value);
}

FlagEntry* FindGame(std::string_view name) {
  auto& t = table();
  auto it = t.flags.find(name);
  return it == t.flags.end() ? nullptr : it->second.get();
}

rex::SettingBase* FindSdk(std::string_view name) {
  auto& t = table();
  rex::SettingsRegistry* registry = t.registry;
  if (!registry) registry = &REX_SETTINGS();
  if (auto found = registry->Find(name)) return *found;
  const std::string_view mapped = ResolveSdkName(name);
  if (!mapped.empty()) {
    if (auto found = registry->Find(mapped)) return *found;
  }
  return nullptr;
}

FlagType TypeOf(rex::SettingType type) {
  switch (type) {
    case rex::SettingType::kBool: return FlagType::Boolean;
    case rex::SettingType::kI32: return FlagType::Int32;
    case rex::SettingType::kI64: return FlagType::Int64;
    case rex::SettingType::kU32: return FlagType::Uint32;
    case rex::SettingType::kU64: return FlagType::Uint64;
    case rex::SettingType::kF64: return FlagType::Double;
    default: return FlagType::String;
  }
}

template <typename T>
void MakeSetting(Table& t, FlagEntry& entry, T default_value) {
  auto setting = std::make_unique<rex::Setting<T>>(t.owner.get(), entry.name, default_value,
                                                    entry.description);
  const std::string name = entry.name;
  t.watches.push_back(setting->OnChange([name](const T& value) {
    const std::string text = rex::detail::RenderSetting(value);
    std::function<bool(std::string_view)> setter;
    {
      auto& tt = table();
      std::lock_guard lock(tt.mutex);
      if (FlagEntry* e = FindGame(name)) {
        setter = e->setter;
        e->source = Source::kRuntime;
      }
    }
    if (setter && setter(text)) NotifyCallbacks(name, text);
  }));
  t.settings.push_back(std::move(setting));
}

template <typename T>
T ParseDefault(const FlagEntry& entry) {
  T value{};
  if (!rex::detail::ParseSetting(entry.default_value, value)) {
    if constexpr (std::is_same_v<T, f64>) {
      ParseDouble(entry.default_value, value);
    }
  }
  return value;
}

}  // namespace

namespace detail {
void ApplyToEntry(std::string_view name, const std::function<void(FlagEntry&)>& fn) {
  auto& t = table();
  std::lock_guard lock(t.mutex);
  if (FlagEntry* e = FindGame(name)) fn(*e);
}
}  // namespace detail

std::optional<size_t> RegisterFlag(FlagEntry entry) {
  auto& t = table();
  std::lock_guard lock(t.mutex);
  if (t.flags.contains(entry.name)) {
    std::fprintf(stderr, "thps_p8: flag %s defined twice; the second definition is ignored\n",
                 entry.name.c_str());
    return std::nullopt;
  }
  if (t.owner) {
    // Every game flag is a static: the owner registers after static initialisation. A late flag still
    // works through SetFlagByName/GetFlagByName, but not from the command line.
    std::fprintf(stderr, "thps_p8: flag %s registered after the settings owner\n", entry.name.c_str());
  }
  const std::string name = entry.name;
  t.flags.emplace(name, std::make_unique<FlagEntry>(std::move(entry)));
  return t.flags.size() - 1;
}

void UnregisterFlag(std::string_view name) {
  auto& t = table();
  std::lock_guard lock(t.mutex);
  // The upstream setting keeps its storage pointer through the entry name only, and the owner outlives
  // every flag (static teardown), so only the table entry goes.
  if (auto it = t.flags.find(name); it != t.flags.end()) t.flags.erase(it);
}

bool AttachToSettings(rex::SettingsRegistry& registry) {
  auto& t = table();
  std::lock_guard lock(t.mutex);
  if (t.owner) return true;
  t.registry = &registry;
  t.owner = std::make_unique<GameSettingOwner>();
  for (auto& [name, entry] : t.flags) {
    switch (entry->type) {
      case FlagType::Boolean: MakeSetting<bool>(t, *entry, ParseDefault<bool>(*entry)); break;
      case FlagType::Int32: MakeSetting<i32>(t, *entry, ParseDefault<i32>(*entry)); break;
      case FlagType::Int64: MakeSetting<i64>(t, *entry, ParseDefault<i64>(*entry)); break;
      case FlagType::Uint32: MakeSetting<u32>(t, *entry, ParseDefault<u32>(*entry)); break;
      case FlagType::Uint64: MakeSetting<u64>(t, *entry, ParseDefault<u64>(*entry)); break;
      case FlagType::Double: MakeSetting<f64>(t, *entry, ParseDefault<f64>(*entry)); break;
      case FlagType::String: MakeSetting<std::string>(t, *entry, entry->default_value); break;
      case FlagType::Command: {
        const std::string flag = name;
        t.commands.push_back(std::make_unique<rex::ConsoleCommand>(
            t.owner.get(), name, entry->description,
            [flag](std::string_view args) -> rex::Result<void> {
              if (!InvokeCommand(flag, args))
                return rex::Err(rex::ErrorCategory::kConfig, "unknown command " + flag);
              return rex::Ok();
            }));
        break;
      }
    }
  }
  std::vector<std::string> inert;
  for (std::string_view name : kOtherConfigurationFlags) {
    if (t.flags.contains(name)) continue;
    t.settings.push_back(std::make_unique<rex::Setting<std::string>>(
        t.owner.get(), std::string(name), std::string(),
        "Inert in this build configuration: a diagnostic configuration defines it (THP8 launch-line compatibility)"));
    inert.emplace_back(name);
  }
  if (auto registered = registry.Register(*t.owner); !registered) {
    REXLOG_ERROR("thps_p8: game settings not registered: {}", registered.error().GetDescription());
    return false;
  }
  for (auto& [name, entry] : t.flags) registry.AddAlias(name, FullName(name));
  for (const std::string& name : inert) registry.AddAlias(name, FullName(name));
  if (!inert.empty())
    REXLOG_DEBUG("thps_p8: {} flags of other build configurations accepted as inert", inert.size());
  REXLOG_DEBUG("thps_p8: {} game flags registered as {}.<name> with flat aliases", t.flags.size(), kScope);
  return true;
}

size_t RegisterMissingDriverSettings(rex::SettingsRegistry& registry) {
  auto& t = table();
  std::lock_guard lock(t.mutex);
  std::map<std::string, std::vector<std::string>, std::less<>> missing;  // scope -> member names
  for (std::string_view full : kDriverScopedFlags) {
    if (registry.Find(full)) continue;
    const size_t dot = full.rfind('.');
    missing[std::string(full.substr(0, dot))].emplace_back(full.substr(dot + 1));
  }
  size_t added = 0;
  for (auto& [scope, names] : missing) {
    auto owner = std::make_unique<InertOwner>(scope);
    for (const std::string& name : names) {
      owner->members.push_back(std::make_unique<rex::Setting<std::string>>(
          owner.get(), name, std::string(),
          "Inert: the driver that owns this setting is not loaded (THP8 launch-line compatibility)"));
    }
    if (auto registered = registry.Register(*owner); !registered) {
      REXLOG_WARN("thps_p8: inert {} settings not registered: {}", scope,
                  registered.error().GetDescription());
      continue;
    }
    added += names.size();
    t.inert_owners.push_back(std::move(owner));
  }
  if (added) REXLOG_INFO("thps_p8: {} driver settings accepted as inert (no driver owns them)", added);
  return added;
}

std::string_view ResolveSdkName(std::string_view fork_name) {
  for (const auto& [fork, upstream] : kSdkNames) {
    if (fork == fork_name) return upstream;
  }
  return {};
}

bool SetFlagByName(std::string_view name, std::string_view value) {
  auto& t = table();
  std::function<bool(std::string_view)> setter;
  bool attached = false;
  {
    std::lock_guard lock(t.mutex);
    FlagEntry* e = FindGame(name);
    if (e) {
      if (e->type == FlagType::Command) return false;
      if (e->constraints.custom_validator && !e->constraints.custom_validator(value)) return false;
      setter = e->setter;
      attached = t.owner != nullptr;
    }
  }
  if (setter) {
    if (attached) {
      // Through the registry, so the setting, the storage (OnChange) and the overlay agree.
      auto set = t.registry->SetText(FullName(name), value);
      return set.has_value();
    }
    if (!setter(value)) return false;
    NotifyCallbacks(name, value);
    return true;
  }
  rex::SettingsRegistry& registry = t.registry ? *t.registry : REX_SETTINGS();
  if (registry.SetText(name, value)) return true;
  const std::string_view mapped = ResolveSdkName(name);
  return !mapped.empty() && registry.SetText(mapped, value).has_value();
}

std::string GetFlagByName(std::string_view name) {
  std::function<std::string()> getter;
  {
    auto& t = table();
    std::lock_guard lock(t.mutex);
    if (FlagEntry* e = FindGame(name)) getter = e->getter;
  }
  if (getter) return getter();
  if (rex::SettingBase* s = FindSdk(name)) return s->GetText();
  return {};
}

Source GetFlagSource(std::string_view name) {
  auto& t = table();
  std::lock_guard lock(t.mutex);
  if (FlagEntry* e = FindGame(name)) return e->source;
  return Source::kDefault;
}

bool InvokeCommand(std::string_view name, std::string_view args) {
  std::function<void(std::string_view)> run;
  {
    auto& t = table();
    std::lock_guard lock(t.mutex);
    FlagEntry* e = FindGame(name);
    if (!e || e->type != FlagType::Command) {
      // An SDK console command by its fork name (the alias table resolves it).
      rex::SettingsRegistry* registry = t.registry;
      return registry && registry->Run(name, args).has_value();
    }
    run = e->command_callback;
  }
  if (run) run(args);
  return true;
}

template <>
std::string Query<std::string>(std::string_view name) {
  return GetFlagByName(name);
}
template <>
bool Query<bool>(std::string_view name) {
  return detail::ParseBool(GetFlagByName(name));
}
namespace {
template <typename T>
T QueryNumber(std::string_view name) {
  const std::string text = GetFlagByName(name);
  T value{};
  if constexpr (std::is_same_v<T, double>) {
    ParseDouble(text, value);
  } else {
    std::from_chars(text.data(), text.data() + text.size(), value);
  }
  return value;
}
}  // namespace
template <>
int32_t Query<int32_t>(std::string_view name) {
  return QueryNumber<int32_t>(name);
}
template <>
int64_t Query<int64_t>(std::string_view name) {
  return QueryNumber<int64_t>(name);
}
template <>
uint32_t Query<uint32_t>(std::string_view name) {
  return QueryNumber<uint32_t>(name);
}
template <>
uint64_t Query<uint64_t>(std::string_view name) {
  return QueryNumber<uint64_t>(name);
}
template <>
double Query<double>(std::string_view name) {
  return QueryNumber<double>(name);
}

std::vector<std::string> ListFlags() {
  auto& t = table();
  std::lock_guard lock(t.mutex);
  std::vector<std::string> out;
  out.reserve(t.flags.size());
  for (const auto& [name, entry] : t.flags) out.push_back(name);
  return out;
}

const FlagEntry* GetFlagInfo(std::string_view name) {
  auto& t = table();
  std::lock_guard lock(t.mutex);
  if (FlagEntry* e = FindGame(name)) return e;
  rex::SettingBase* s = FindSdk(name);
  if (!s) return nullptr;
  auto it = t.sdk_entries.find(name);
  if (it == t.sdk_entries.end()) {
    auto entry = std::make_unique<FlagEntry>();
    entry->name = std::string(name);
    entry->type = TypeOf(s->GetType());
    entry->category = "SDK";
    entry->description = s->GetHelp();
    const std::string full = s->GetName();
    entry->setter = [full](std::string_view v) {
      return table().registry && table().registry->SetText(full, v).has_value();
    };
    entry->getter = [s] { return s->GetText(); };
    entry->default_value = s->GetDefaultText();
    it = t.sdk_entries.emplace(std::string(name), std::move(entry)).first;
  }
  return it->second.get();
}

void SetLaunchCommands(std::vector<std::string> commands) {
  auto& t = table();
  std::lock_guard lock(t.mutex);
  t.launch_commands = std::move(commands);
}

std::vector<std::string> TakeLaunchCommands() {
  auto& t = table();
  std::lock_guard lock(t.mutex);
  return std::exchange(t.launch_commands, {});
}

void RegisterChangeCallback(std::string_view name, ChangeCallback callback) {
  auto& t = table();
  std::lock_guard lock(t.mutex);
  t.callbacks[std::string(name)].push_back(std::move(callback));
}

void UnregisterChangeCallbacks(std::string_view name) {
  auto& t = table();
  std::lock_guard lock(t.mutex);
  t.callbacks.erase(std::string(name));
}

}  // namespace rex::cvar

// Fork SDK flags the game reads through REXCVAR_GET, and fork SDK flags a launch line may carry that the
// upstream SDK has no setting for. Same names and defaults as the fork; the game owns them here.
REXCVAR_DEFINE_STRING(perf_log_csv, "", "Perf",
                      "Per-frame perf counter CSV (the fork SDK's flag): the app arms rex::platform::SetCSVLogPath "
                      "with it. Rows come from the emulated command processor's frame end; the native product "
                      "writes the header only, as on the fork.");
REXCVAR_DEFINE_BOOL(timer_queue_blocking_wait, false, "Kernel",
                    "Fork SDK patch 0027 (TimerQueue blocking wait). Accepted and inert: the upstream timer "
                    "queue always waits on a condition variable.");
REXCVAR_DEFINE_BOOL(gpu_shader_profile_only, false, "GPU",
                    "Fork SDK strict shader-profile export mode. Accepted and inert on the upstream SDK.");
REXCVAR_DEFINE_BOOL(present_letterbox, true, "UI/Presenter",
                    "The fork SDK presenter's letterbox flag, which the launcher passes as the run's output fit. "
                    "The native presenter does not read it; the in-game settings menu reads it as the current "
                    "run's output fit.");
