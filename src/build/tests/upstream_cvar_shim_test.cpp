// The upstream-generation settings layer (compat/rexglue-upstream): the game's REXCVAR_* flags keep their flat
// names and defaults on rex::SettingsRegistry, commands run by their flat name, SDK flags resolve by their fork
// name, and driver-scoped launch flags are accepted when no driver owns them.
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <string>

#include <rex/cvar.h>
#include <rex/setting.h>
#include <rex/settings_registry.h>

REXCVAR_DEFINE_BOOL(shim_test_bool, true, "Test", "bool");
REXCVAR_DEFINE_UINT32(shim_test_u32, 7, "Test", "u32");
REXCVAR_DEFINE_INT32(shim_test_i32, -3, "Test", "i32");
REXCVAR_DEFINE_DOUBLE(shim_test_f64, 0.5, "Test", "f64");
REXCVAR_DEFINE_STRING(shim_test_string, "abc", "Test", "string");
static int g_command_runs = 0;
static std::string g_command_args;
REXCVAR_DEFINE_COMMAND(shim_test_command, [] { ++g_command_runs; }, "Test", "command");
REXCVAR_DEFINE_COMMAND_ARGS(shim_test_command_args, [](std::string_view a) { g_command_args = a; }, "Test",
                            "command with args");
REXCVAR_DECLARE(std::string, perf_log_csv);

int main() {
  // Defaults before the registry exists, as static initialisation leaves them.
  assert(REXCVAR_GET(shim_test_bool));
  assert(REXCVAR_GET(shim_test_u32) == 7);
  assert(REXCVAR_GET(shim_test_i32) == -3);
  assert(REXCVAR_GET(shim_test_string) == "abc");
  assert(REXCVAR_GET(perf_log_csv).empty());

  rex::SettingsRegistry& registry = REX_SETTINGS();
  assert(rex::cvar::AttachToSettings(registry));
  assert(rex::cvar::AttachToSettings(registry));  // idempotent

  // Registered under the game scope with the fork default.
  auto found = registry.Find("thps_p8.shim_test_u32");
  assert(found.has_value());
  assert((*found)->GetDefaultText() == "7");
  assert(registry.IsAlias("shim_test_u32"));

  // A launch line: flat names at the command-line layer reach the storage REXCVAR_GET reads.
  assert(registry.SetText(rex::SettingLayer::kCommandLine, "shim_test_u32", "96").has_value());
  assert(REXCVAR_GET(shim_test_u32) == 96);
  assert(registry.SetText(rex::SettingLayer::kCommandLine, "shim_test_bool", "false").has_value());
  assert(!REXCVAR_GET(shim_test_bool));
  assert(registry.SetText(rex::SettingLayer::kCommandLine, "shim_test_i32", "-12").has_value());
  assert(REXCVAR_GET(shim_test_i32) == -12);
  assert(registry.SetText(rex::SettingLayer::kCommandLine, "shim_test_f64", "2.25").has_value());
  assert(REXCVAR_GET(shim_test_f64) == 2.25);
  assert(registry.SetText(rex::SettingLayer::kCommandLine, "shim_test_string", "@STAGE@/x y").has_value());
  assert(REXCVAR_GET(shim_test_string) == "@STAGE@/x y");
  assert(registry.SetText(rex::SettingLayer::kCommandLine, "perf_log_csv", "/run/frames.csv").has_value());
  assert(REXCVAR_GET(perf_log_csv) == "/run/frames.csv");
  // A value the type refuses is refused, and the storage keeps its value.
  assert(!registry.SetText(rex::SettingLayer::kCommandLine, "shim_test_u32", "abc").has_value());
  assert(REXCVAR_GET(shim_test_u32) == 96);

  // The fork API on top: by-name reads and writes (the dev console, the debug panel, parity toggles).
  assert(rex::cvar::GetFlagByName("shim_test_u32") == "96");
  assert(rex::cvar::Query<uint32_t>("shim_test_u32") == 96);
  assert(rex::cvar::SetFlagByName("shim_test_u32", "5"));
  assert(REXCVAR_GET(shim_test_u32) == 5);
  assert((*registry.Find("thps_p8.shim_test_u32"))->GetText() == "5");
  assert(rex::cvar::Query<bool>("shim_test_bool") == false);
  const rex::cvar::FlagEntry* info = rex::cvar::GetFlagInfo("shim_test_bool");
  assert(info && info->type == rex::cvar::FlagType::Boolean && info->default_value == "true");
  assert(rex::cvar::GetFlagInfo("no_such_flag_anywhere") == nullptr);

  // Commands: by the fork API and by their flat name through the registry (the console).
  assert(rex::cvar::InvokeCommand("shim_test_command", ""));
  assert(g_command_runs == 1);
  assert(registry.Run("shim_test_command", "").has_value());
  assert(g_command_runs == 2);
  assert(registry.Run("shim_test_command_args", "a b").has_value());
  assert(g_command_args == "a b");

  // An SDK flag by its fork name: log_file is log.file_name upstream.
  assert(rex::cvar::ResolveSdkName("log_file") == "log.file_name");

  // Launch commands are handed over once.
  rex::cvar::SetLaunchCommands({"map 1", "exec x"});
  assert(rex::cvar::TakeLaunchCommands().size() == 2);
  assert(rex::cvar::TakeLaunchCommands().empty());

  // No driver loaded here: a launch-line value for a driver setting waits, and the inert owner accepts it.
  assert(registry.SetText(rex::SettingLayer::kCommandLine, "gpu_native_texture_readback", "true").has_value());
  assert(rex::cvar::RegisterMissingDriverSettings(registry) > 0);
  auto inert = registry.Find("gpu.vulkan.native_texture_readback");
  assert(inert.has_value() && (*inert)->GetText() == "true");
  assert(rex::cvar::RegisterMissingDriverSettings(registry) == 0);  // nothing left to add

  std::puts("upstream_cvar_shim_test: ok");
  return 0;
}
