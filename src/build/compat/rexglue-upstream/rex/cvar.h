// rex/cvar.h for the UPSTREAM rexglue SDK generation (THPS_P8_SDK_GENERATION=upstream).
//
// Upstream rexglue has no cvars: settings are rex::Setting members of a rex::SettingOwner, named
// "<scope>.<name>", and an unknown --flag ends startup. The game declares ~680 flags with the fork's
// REXCVAR_* macros and reads them ~1,600 times through REXCVAR_GET. This header keeps that surface
// (macros, rex::cvar::FlagEntry / FlagRegistrar / Query / SetFlagByName / GetFlagInfo / ...), so the game
// sources compile unchanged against both generations; the fork build never sees this directory.
//
// How a flag reaches the upstream registry (cvar_shim.cpp):
//   - REXCVAR_DEFINE_* defines the same `T& FLAGS_<name>_storage_()` as the fork (REXCVAR_GET stays a plain
//     load) and registers a FlagEntry in the game's flag table during static initialisation.
//   - rex::cvar::AttachToSettings(registry), called from the app's OnConfigure (before the command line,
//     the config file and the environment are applied), creates one rex::Setting<T> per flag in the owner
//     scope "thps_p8" with the flag's default, mirrors every change into the storage, registers the owner
//     and adds the flat alias `<name>` -> `thps_p8.<name>`. So every launch line keeps its flag names and
//     defaults: --native_block_heap=96 sets thps_p8.native_block_heap.
//   - Commands (REXCVAR_DEFINE_COMMAND[_ARGS]) become rex::ConsoleCommand in the same owner, aliased the
//     same way.
//   - SDK flags the game reads by its fork name (log_file, user_data_root, ...) resolve through
//     rex::cvar::ResolveSdkName (the fork name -> upstream setting name table in cvar_shim.cpp).
#pragma once

#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/string/numeric.h>

namespace rex {
class SettingsRegistry;
}

namespace rex::cvar {

enum class FlagType { Boolean, Int32, Int64, Uint32, Uint64, Double, String, Command };

enum class Lifecycle { kInitOnly, kHotReload, kRequiresRestart };

enum class Source { kDefault, kConfig, kEnvironment, kCommandLine, kRuntime };

struct Constraints {
  std::optional<double> min;
  std::optional<double> max;
  std::vector<std::string> allowed_values;
  std::function<bool(std::string_view)> custom_validator;

  bool HasRangeConstraint() const { return min.has_value() || max.has_value(); }
  bool HasAllowedValues() const { return !allowed_values.empty(); }
};

struct FlagEntry {
  std::string name;
  FlagType type;
  std::string category;
  std::string description;
  std::function<bool(std::string_view)> setter;
  std::function<std::string()> getter;
  std::function<void(std::string_view args)> command_callback;
  Lifecycle lifecycle = Lifecycle::kHotReload;
  Constraints constraints;
  std::string default_value;
  bool is_debug_only = false;
  Source source = Source::kDefault;
};

std::optional<size_t> RegisterFlag(FlagEntry entry);
void UnregisterFlag(std::string_view name);

bool SetFlagByName(std::string_view name, std::string_view value);
std::string GetFlagByName(std::string_view name);
Source GetFlagSource(std::string_view name);
bool InvokeCommand(std::string_view name, std::string_view args);

template <typename T>
T Query(std::string_view name);
template <>
bool Query<bool>(std::string_view name);
template <>
int32_t Query<int32_t>(std::string_view name);
template <>
int64_t Query<int64_t>(std::string_view name);
template <>
uint32_t Query<uint32_t>(std::string_view name);
template <>
uint64_t Query<uint64_t>(std::string_view name);
template <>
double Query<double>(std::string_view name);
template <>
std::string Query<std::string>(std::string_view name);

std::vector<std::string> ListFlags();
const FlagEntry* GetFlagInfo(std::string_view name);

// Launch commands (`+name args`): the app hands them over once it has its arguments; the dev console
// takes them when it runs them.
void SetLaunchCommands(std::vector<std::string> commands);
std::vector<std::string> TakeLaunchCommands();

// The upstream bridge (see the file comment). Idempotent; returns false when the owner could not be
// registered (the reason is logged).
bool AttachToSettings(rex::SettingsRegistry& registry);
// Registers an inert std::string setting for every driver-scoped SDK flag a launch line may carry
// (kDriverScopedFlags in cvar_shim.cpp) that no loaded driver registered: with no graphics driver (the
// native product) gpu.xenos.* / gpu.vulkan.* do not exist, and a launch-line value waiting for them would
// end startup as an unknown setting. Call it from OnInit, after the drivers connect. Returns how many it
// registered.
size_t RegisterMissingDriverSettings(rex::SettingsRegistry& registry);
// The upstream setting name of an SDK flag the game names by its fork name, or empty.
std::string_view ResolveSdkName(std::string_view fork_name);

using ChangeCallback = std::function<void(std::string_view name, std::string_view new_value)>;
void RegisterChangeCallback(std::string_view name, ChangeCallback callback);
void UnregisterChangeCallbacks(std::string_view name);

namespace detail {
void ApplyToEntry(std::string_view name, const std::function<void(FlagEntry&)>& fn);
}

struct FlagRegistrar {
  std::string owned_name_;

  explicit FlagRegistrar(FlagEntry e) {
    std::string name = e.name;
    if (RegisterFlag(std::move(e)).has_value()) {
      owned_name_ = std::move(name);
    }
  }

  FlagRegistrar(FlagRegistrar&& other) noexcept : owned_name_(std::move(other.owned_name_)) {
    other.owned_name_.clear();
  }

  ~FlagRegistrar() {
    if (!owned_name_.empty()) {
      UnregisterFlag(owned_name_);
    }
  }

  FlagRegistrar&& range(double min_val, double max_val) && {
    apply_([=](FlagEntry& entry) {
      entry.constraints.min = min_val;
      entry.constraints.max = max_val;
    });
    return std::move(*this);
  }

  FlagRegistrar&& allowed(std::initializer_list<std::string> values) && {
    std::vector<std::string> vals(values);
    apply_([vals = std::move(vals)](FlagEntry& entry) { entry.constraints.allowed_values = vals; });
    return std::move(*this);
  }

  FlagRegistrar&& lifecycle(Lifecycle lc) && {
    apply_([=](FlagEntry& entry) { entry.lifecycle = lc; });
    return std::move(*this);
  }

  FlagRegistrar&& debug_only() && {
    apply_([](FlagEntry& entry) { entry.is_debug_only = true; });
    return std::move(*this);
  }

  FlagRegistrar&& validator(std::function<bool(std::string_view)> fn) && {
    apply_([fn = std::move(fn)](FlagEntry& entry) mutable {
      entry.constraints.custom_validator = std::move(fn);
    });
    return std::move(*this);
  }

  FlagRegistrar(const FlagRegistrar&) = delete;
  FlagRegistrar& operator=(const FlagRegistrar&) = delete;
  FlagRegistrar& operator=(FlagRegistrar&&) = delete;

 private:
  void apply_(const std::function<void(FlagEntry&)>& fn) {
    if (!owned_name_.empty()) detail::ApplyToEntry(owned_name_, fn);
  }
};

inline bool ParseDouble(std::string_view s, double& out) {
  if (s.empty())
    return false;
  char* end = nullptr;
  std::string str(s);
  out = std::strtod(str.c_str(), &end);
  return end != str.c_str() && *end == '\0';
}

namespace detail {
inline bool ParseBool(std::string_view v) {
  return v == "true" || v == "1" || v == "yes" || v == "on";
}
}  // namespace detail

}  // namespace rex::cvar

#define REXCVAR_DECLARE(type, name) type& FLAGS_##name##_storage_()
#define REXCVAR_GET(name) (FLAGS_##name##_storage_())
#define REXCVAR_SET(name, value) (FLAGS_##name##_storage_() = (value))
#define REXCVAR_QUERY(type, name) (::rex::cvar::Query<type>(#name))

#define REXCVAR_DETAIL_DEFINE_INTEGRAL(ctype, ftype, name, default_val, category, desc)          \
  ctype& FLAGS_##name##_storage_() {                                                            \
    static ctype storage = (default_val);                                                       \
    return storage;                                                                             \
  }                                                                                             \
  static auto _cvar_reg_##name = ::rex::cvar::FlagRegistrar(                                    \
      {#name, ::rex::cvar::FlagType::ftype, category, desc,                                     \
       [](std::string_view v) {                                                                 \
         ctype val = 0;                                                                         \
         auto [ptr, ec] = std::from_chars(v.data(), v.data() + v.size(), val);                  \
         if (ec != std::errc() || ptr != v.data() + v.size())                                   \
           return false;                                                                        \
         FLAGS_##name##_storage_() = val;                                                       \
         return true;                                                                           \
       },                                                                                       \
       []() { return std::to_string(FLAGS_##name##_storage_()); }, [](std::string_view) {},     \
       ::rex::cvar::Lifecycle::kHotReload, {}, std::to_string(default_val), false})

#define REXCVAR_DEFINE_BOOL(name, default_val, category, desc)                                   \
  bool& FLAGS_##name##_storage_() {                                                              \
    static bool storage = (default_val);                                                         \
    return storage;                                                                              \
  }                                                                                              \
  static auto _cvar_reg_##name = ::rex::cvar::FlagRegistrar(                                     \
      {#name, ::rex::cvar::FlagType::Boolean, category, desc,                                    \
       [](std::string_view v) {                                                                  \
         FLAGS_##name##_storage_() = ::rex::cvar::detail::ParseBool(v);                          \
         return true;                                                                            \
       },                                                                                        \
       []() { return std::string(FLAGS_##name##_storage_() ? "true" : "false"); },               \
       [](std::string_view) {}, ::rex::cvar::Lifecycle::kHotReload, {},                          \
       (default_val) ? "true" : "false", false})

#define REXCVAR_DEFINE_INT32(name, default_val, category, desc) \
  REXCVAR_DETAIL_DEFINE_INTEGRAL(int32_t, Int32, name, default_val, category, desc)
#define REXCVAR_DEFINE_INT64(name, default_val, category, desc) \
  REXCVAR_DETAIL_DEFINE_INTEGRAL(int64_t, Int64, name, default_val, category, desc)
#define REXCVAR_DEFINE_UINT32(name, default_val, category, desc) \
  REXCVAR_DETAIL_DEFINE_INTEGRAL(uint32_t, Uint32, name, default_val, category, desc)
#define REXCVAR_DEFINE_UINT64(name, default_val, category, desc) \
  REXCVAR_DETAIL_DEFINE_INTEGRAL(uint64_t, Uint64, name, default_val, category, desc)

#define REXCVAR_DEFINE_DOUBLE(name, default_val, category, desc)                                \
  double& FLAGS_##name##_storage_() {                                                           \
    static double storage = (default_val);                                                      \
    return storage;                                                                             \
  }                                                                                             \
  static auto _cvar_reg_##name = ::rex::cvar::FlagRegistrar(                                    \
      {#name, ::rex::cvar::FlagType::Double, category, desc,                                    \
       [](std::string_view v) {                                                                 \
         double val = 0;                                                                        \
         if (!::rex::cvar::ParseDouble(v, val))                                                 \
           return false;                                                                        \
         FLAGS_##name##_storage_() = val;                                                       \
         return true;                                                                           \
       },                                                                                       \
       []() { return std::to_string(FLAGS_##name##_storage_()); }, [](std::string_view) {},     \
       ::rex::cvar::Lifecycle::kHotReload, {}, std::to_string(default_val), false})

#define REXCVAR_DEFINE_STRING(name, default_val, category, desc)                       \
  std::string& FLAGS_##name##_storage_() {                                             \
    static std::string storage = (default_val);                                        \
    return storage;                                                                    \
  }                                                                                    \
  static auto _cvar_reg_##name = ::rex::cvar::FlagRegistrar(                           \
      {#name, ::rex::cvar::FlagType::String, category, desc,                           \
       [](std::string_view v) {                                                        \
         FLAGS_##name##_storage_() = std::string(v);                                   \
         return true;                                                                  \
       },                                                                              \
       []() { return FLAGS_##name##_storage_(); }, [](std::string_view) {},            \
       ::rex::cvar::Lifecycle::kHotReload, {}, default_val, false})

#define REXCVAR_DEFINE_COMMAND(name, callback, category, desc)                           \
  std::function<void()>& FLAGS_##name##_storage_() {                                     \
    static std::function<void()> storage = (callback);                                   \
    return storage;                                                                      \
  }                                                                                      \
  static auto _cvar_reg_##name = ::rex::cvar::FlagRegistrar(                             \
      {#name, ::rex::cvar::FlagType::Command, category, desc,                            \
       [](std::string_view) { return false; }, []() { return std::string("<command>"); }, \
       [](std::string_view) { FLAGS_##name##_storage_()(); },                            \
       ::rex::cvar::Lifecycle::kHotReload, {}, "<command>", false})

#define REXCVAR_DEFINE_COMMAND_ARGS(name, callback, category, desc)                      \
  std::function<void(std::string_view)>& FLAGS_##name##_storage_() {                     \
    static std::function<void(std::string_view)> storage = (callback);                   \
    return storage;                                                                      \
  }                                                                                      \
  static auto _cvar_reg_##name = ::rex::cvar::FlagRegistrar(                             \
      {#name, ::rex::cvar::FlagType::Command, category, desc,                            \
       [](std::string_view) { return false; }, []() { return std::string("<command>"); }, \
       [](std::string_view a) { FLAGS_##name##_storage_()(a); },                         \
       ::rex::cvar::Lifecycle::kHotReload, {}, "<command>", false})
