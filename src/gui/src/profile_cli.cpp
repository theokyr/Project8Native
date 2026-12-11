#include "profile_cli.h"

#include <algorithm>
#include <utility>

namespace thps {
namespace {

bool TakeValue(std::string_view argument, std::string_view prefix,
               std::string* value) {
  if (!argument.starts_with(prefix)) return false;
  *value = std::string(argument.substr(prefix.size()));
  return true;
}

std::filesystem::path NormalizeDirectory(std::filesystem::path path) {
  path = path.lexically_normal();
  if (path.filename().empty())
    path = path.parent_path();
  return path;
}

std::string_view OptionName(std::string_view argument) {
  if (!argument.starts_with("--")) return {};
  argument.remove_prefix(2);
  argument = argument.substr(0, argument.find('='));
  if (argument.starts_with("no-")) argument.remove_prefix(3);
  return argument;
}

bool IsRawShaderAuthority(std::string_view argument) {
  const auto name = OptionName(argument);
  return name == "launcher-shader-store" || name == "launcher-shader-request" ||
         name.starts_with("launcher-shader-prepare");
}

bool IsShaderPreparationOption(std::string_view argument) {
  return OptionName(argument).starts_with("prepare-shader");
}

bool IsPreparedOption(std::string_view argument) {
  const auto name = OptionName(argument);
  return name == "prepared-shader-store" || name == "prepared-shader-request";
}

bool IsControlledShaderOption(std::string_view argument) {
  const auto name = OptionName(argument);
  return name == "gpu_shader_pack_strict" || name == "gpu_shader_pack_path" ||
         name == "gpu_shader_pack_sha256" || name == "gpu_shader_pack_sdk_identity" ||
         name == "async_shader_compilation";
}

bool ValidShaderAuthorityPath(const std::filesystem::path& path) {
  const std::string value = path.string();
  if (value.empty() || value.size() > 4096 || value.find('\0') != std::string::npos ||
      !path.is_absolute() || path == path.root_path() || path.filename().empty() ||
      path.lexically_normal().string() != value) return false;
  for (const auto& component : path) {
    if (component == "." || component == "..") return false;
  }
  return true;
}

bool ValidShaderAuthorityHash(std::string_view hash) {
  return hash.size() == 64 &&
         std::all_of(hash.begin(), hash.end(), [](char c) {
           return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
         });
}

bool ValidPreparedSelection(const PreparedShaderSelection& selection) {
  return ValidShaderAuthorityPath(selection.store) && ValidShaderAuthorityHash(selection.request);
}

}  // namespace

ProfileCliResult ParseProfileCli(const std::vector<std::string_view>& arguments,
                                 std::filesystem::path program_root) {
  ProfileCliResult result;
  result.paths.program_root = std::move(program_root);
  bool saw_game_root = false;
  bool saw_profiles_root = false;
  bool saw_profile = false;
  bool saw_adopt_launcher_root = false;
  bool saw_adopt_user_data_root = false;
  bool saw_install_metadata_root = false;
  bool saw_disc_search_dir = false;
  bool saw_show_profiles = false;
  bool saw_shader_store = false;
  bool saw_shader_request = false;
  bool saw_prepare_recipe = false, saw_prepare_hash = false, saw_prepare_work = false;
  bool passthrough = false;

  for (const std::string_view argument : arguments) {
    if (IsRawShaderAuthority(argument)) {
      result.error = "raw launcher shader authority is not accepted; use GUI selection/preparation options";
      return result;
    }
    if (IsShaderPreparationOption(argument)) {
      if (passthrough) {
        result.error = "shader preparation authority must precede --";
        return result;
      }
      std::string value;
      if (TakeValue(argument, "--prepare-shader-recipe=", &value) && !saw_prepare_recipe) {
        saw_prepare_recipe = true;
        result.shader_preparation.recipe = std::move(value);
      } else if (TakeValue(argument, "--prepare-shader-sha256=", &value) && !saw_prepare_hash) {
        saw_prepare_hash = true;
        result.shader_preparation.recipe_sha256 = std::move(value);
      } else if (TakeValue(argument, "--prepare-shader-work=", &value) && !saw_prepare_work) {
        saw_prepare_work = true;
        result.shader_preparation.work = std::move(value);
      } else {
        result.error = "shader preparation requires three exact unique = options and interactive approval, not a trust flag";
        return result;
      }
      continue;
    }
    if (IsPreparedOption(argument)) {
      if (passthrough) {
        result.error = "prepared shader authority must precede --";
        return result;
      }
      std::string value;
      if (TakeValue(argument, "--prepared-shader-store=", &value) && !saw_shader_store) {
        saw_shader_store = true;
        result.prepared_shaders.store = std::move(value);
      } else if (TakeValue(argument, "--prepared-shader-request=", &value) && !saw_shader_request) {
        saw_shader_request = true;
        result.prepared_shaders.request = std::move(value);
      } else {
        result.error = "prepared shader options require one exact = value each";
        return result;
      }
      continue;
    }
    if (passthrough) {
      result.child_arguments.emplace_back(argument);
      continue;
    }
    if (argument == "--") {
      passthrough = true;
      continue;
    }
    if (argument == "--play") {
      result.wants_play = true;
      continue;
    }
    if (argument == "--show-profiles") {
      if (saw_show_profiles) {
        result.error = "--show-profiles may be specified only once";
        return result;
      }
      saw_show_profiles = true;
      result.show_profiles = true;
      continue;
    }
    if (argument.starts_with("--show-profiles=")) {
      result.error = "--show-profiles does not take a value";
      return result;
    }
    if (argument == "--migrate-profile-only") {
      if (result.migration_only) {
        result.error = "--migrate-profile-only may be specified only once";
        return result;
      }
      result.migration_only = true;
      continue;
    }
    if (argument == "--gui") continue;
    if (argument == "--portable") {
      result.portable_layout = true;
      continue;
    }
    if (argument == "--game-root" || argument == "--profiles-root" ||
        argument == "--profile" || argument == "--adopt-launcher-root" ||
        argument == "--adopt-user-data-root" ||
        argument == "--install-metadata-root" || argument == "--disc-search-dir") {
      result.error = std::string(argument) + " requires an = value";
      return result;
    }

    std::string value;
    if (TakeValue(argument, "--game-root=", &value)) {
      if (saw_game_root) {
        result.error = "--game-root may be specified only once";
        return result;
      }
      if (value.empty()) {
        result.error = "--game-root requires a non-empty path";
        return result;
      }
      saw_game_root = true;
      if (!std::filesystem::path(value).is_absolute()) {
        result.error = "--game-root requires an absolute path";
        return result;
      }
      result.paths.game_root = std::move(value);
    } else if (TakeValue(argument, "--profiles-root=", &value)) {
      if (saw_profiles_root) {
        result.error = "--profiles-root may be specified only once";
        return result;
      }
      if (value.empty()) {
        result.error = "--profiles-root requires a non-empty path";
        return result;
      }
      saw_profiles_root = true;
      if (!std::filesystem::path(value).is_absolute()) {
        result.error = "--profiles-root requires an absolute path";
        return result;
      }
      result.paths.profiles_root = std::move(value);
    } else if (TakeValue(argument, "--profile=", &value)) {
      if (saw_profile) {
        result.error = "--profile may be specified only once";
        return result;
      }
      if (value.empty()) {
        result.error = "--profile requires a non-empty name";
        return result;
      }
      saw_profile = true;
      result.paths.profile_name = std::move(value);
    } else if (TakeValue(argument, "--adopt-launcher-root=", &value)) {
      if (saw_adopt_launcher_root) {
        result.error = "--adopt-launcher-root may be specified only once";
        return result;
      }
      saw_adopt_launcher_root = true;
      if (value.empty() || !std::filesystem::path(value).is_absolute()) {
        result.error = "--adopt-launcher-root requires an absolute path";
        return result;
      }
      result.adopt_launcher_root = std::move(value);
    } else if (TakeValue(argument, "--adopt-user-data-root=", &value)) {
      if (saw_adopt_user_data_root) {
        result.error = "--adopt-user-data-root may be specified only once";
        return result;
      }
      saw_adopt_user_data_root = true;
      if (value.empty() || !std::filesystem::path(value).is_absolute()) {
        result.error = "--adopt-user-data-root requires an absolute path";
        return result;
      }
      result.adopt_user_data_root = std::move(value);
    } else if (TakeValue(argument, "--install-metadata-root=", &value)) {
      if (saw_install_metadata_root) {
        result.error = "--install-metadata-root may be specified only once";
        return result;
      }
      saw_install_metadata_root = true;
      if (value.empty() || !std::filesystem::path(value).is_absolute()) {
        result.error = "--install-metadata-root requires an absolute path";
        return result;
      }
      result.paths.install_metadata_root = std::move(value);
    } else if (TakeValue(argument, "--disc-search-dir=", &value)) {
      if (saw_disc_search_dir) {
        result.error = "--disc-search-dir may be specified only once";
        return result;
      }
      saw_disc_search_dir = true;
      if (value.empty() || !std::filesystem::path(value).is_absolute()) {
        result.error = "--disc-search-dir requires an absolute path";
        return result;
      }
      result.disc_search_dir = std::move(value);
    } else {
      result.child_arguments.emplace_back(argument);
    }
  }

  if (saw_prepare_recipe || saw_prepare_hash || saw_prepare_work) {
    if (!(saw_prepare_recipe && saw_prepare_hash && saw_prepare_work && saw_shader_store && saw_shader_request) ||
        !ValidShaderAuthorityPath(result.shader_preparation.recipe) ||
        !ValidShaderAuthorityHash(result.shader_preparation.recipe_sha256) ||
        !ValidShaderAuthorityPath(result.shader_preparation.work)) {
      result.error = "shader preparation requires canonical absolute recipe/new-work paths, a lowercase SHA256 and paired prepared selection";
      return result;
    }
  }

  if (saw_shader_store || saw_shader_request) {
    if (!saw_shader_store || !saw_shader_request ||
        !ValidPreparedSelection(result.prepared_shaders)) {
      result.error = "prepared shaders require a canonical absolute store and a paired 64-character lowercase request hash";
      return result;
    }
    if (result.show_profiles || result.migration_only || saw_adopt_launcher_root ||
        saw_adopt_user_data_root) {
      result.error = "prepared shader selection cannot be carried through profile switching or adoption";
      return result;
    }
    for (const auto& argument : result.child_arguments) {
      if (argument == "--" || IsControlledShaderOption(argument)) {
        result.error = "prepared shader selection conflicts with child shader authority or an extra --";
        return result;
      }
    }
  }

  if (result.portable_layout && saw_profiles_root) {
    result.error = "--portable cannot be combined with --profiles-root";
    return result;
  }
  if (saw_profile && !saw_profiles_root) {
    result.error = "--profile requires --profiles-root";
    return result;
  }
  if ((saw_adopt_launcher_root || saw_adopt_user_data_root ||
       result.migration_only) && !saw_profiles_root) {
    result.error = "profile adoption requires --profiles-root";
    return result;
  }
  if ((saw_adopt_launcher_root || saw_adopt_user_data_root ||
       result.migration_only) && result.paths.profile_name != kDefaultProfileName) {
    result.error = "profile adoption is supported only for --profile=default";
    return result;
  }
  if (result.migration_only && result.wants_play) {
    result.error = "--migrate-profile-only cannot be combined with --play";
    return result;
  }
  if (result.show_profiles &&
      (!saw_game_root || !saw_profiles_root || !saw_profile)) {
    result.error =
        "--show-profiles requires explicit --game-root, --profiles-root, and --profile authority";
    return result;
  }
  if (result.show_profiles &&
      (result.wants_play || result.migration_only || saw_adopt_launcher_root ||
       saw_adopt_user_data_root)) {
    result.error =
        "--show-profiles cannot be combined with play or profile adoption";
    return result;
  }
  std::size_t user_data_roots = 0;
  for (std::size_t i = 0; i < result.child_arguments.size(); ++i) {
    const std::string& argument = result.child_arguments[i];
    if (argument == "--thps_backend_gpu_record" ||
        argument.starts_with("--thps_backend_gpu_record=")) {
      result.error = "the support graphics destination is launcher-owned";
      return result;
    } else if (argument == "--user_data_root") {
      ++user_data_roots;
      if (i + 1 >= result.child_arguments.size() ||
          result.child_arguments[i + 1].empty()) {
        result.error = "--user_data_root requires a non-empty value";
        return result;
      }
      ++i;  // Its value is one atomic option, even if it resembles a flag.
    } else if (argument.starts_with("--user_data_root=")) {
      ++user_data_roots;
      if (argument.size() == std::string_view("--user_data_root=").size()) {
        result.error = "--user_data_root requires a non-empty value";
        return result;
      }
    }
  }
  if (user_data_roots > 1) {
    result.error = "--user_data_root may be specified only once";
    return result;
  }
  if (saw_profiles_root && user_data_roots != 0) {
    result.error = "--user_data_root cannot override an explicit profile root";
    return result;
  }
  result.ok = true;
  return result;
}

LaunchPaths MakeProfileLaunchPaths(const ResolvedProfilePaths& paths,
                                   std::filesystem::path launcher_exe) {
  LaunchPaths launch;
  launch.launcher_exe = std::move(launcher_exe);
  launch.game_data_root = paths.game_root();
  if (paths.has_explicit_profile_root())
    launch.user_data_root = paths.runtime_user_data_root();
  launch.breadcrumb = paths.launch_breadcrumb();
  launch.backend_gpu_record = paths.runtime_graphics_record();
  return launch;
}

std::vector<std::string> AppendChildArguments(
    std::vector<std::string> launcher_argv,
    const std::vector<std::string>& child_arguments) {
  if (!child_arguments.empty()) {
    launcher_argv.emplace_back("--");
    launcher_argv.insert(launcher_argv.end(), child_arguments.begin(),
                         child_arguments.end());
  }
  return launcher_argv;
}

ProfileReturnArgumentsResult BuildProfileReturnArguments(
    const ProfileCliResult& original, const ResolvedProfilePaths& resolved,
    const std::filesystem::path& gui_executable,
    std::string_view developer_locale) {
  ProfileReturnArgumentsResult result;
  if (original.prepared_shaders.configured() || original.shader_preparation.configured()) {
    result.error = "prepared shader selection does not permit profile return; start a new GUI session explicitly";
    return result;
  }
  const bool locale_supported = developer_locale == "en" ||
                                developer_locale == "qps-ploc";
  if (!original.ok || original.migration_only ||
      !original.adopt_launcher_root.empty() ||
      !original.adopt_user_data_root.empty() ||
      !resolved.has_explicit_profile_root() ||
      !gui_executable.is_absolute() ||
      !resolved.program_root().is_absolute() ||
      !resolved.game_root().is_absolute() ||
      !original.paths.profiles_root.is_absolute() ||
      NormalizeDirectory(gui_executable.parent_path()) !=
          NormalizeDirectory(resolved.program_root()) ||
      resolved.profile_name().empty() ||
      SanitizeProfileLeaf(resolved.profile_name()) != resolved.profile_name() ||
      !locale_supported) {
    result.error = "profile return requires complete launcher authority";
    return result;
  }
  result.arguments = {
      "--launcher-profile-gui=" + gui_executable.lexically_normal().string(),
      "--launcher-profile-game-root=" +
          resolved.game_root().lexically_normal().string(),
      "--launcher-profiles-root=" +
          original.paths.profiles_root.lexically_normal().string(),
      "--launcher-profile=" + resolved.profile_name(),
      "--launcher-ui-locale=" + std::string(developer_locale),
  };
  for (const auto& child : original.child_arguments) {
    result.arguments.emplace_back("--launcher-profile-child-arg=" + child);
  }
  return result;
}

std::vector<std::string> ApplyPreparedShaderSelection(
    std::vector<std::string> launcher_argv,
    const PreparedShaderSelection& selection) {
  if (!selection.configured()) return launcher_argv;
  if (!ValidPreparedSelection(selection) || launcher_argv.empty()) return {};
  bool separator = false;
  for (std::size_t i = 1; i < launcher_argv.size(); ++i) {
    const auto& argument = launcher_argv[i];
    if (IsRawShaderAuthority(argument) || IsPreparedOption(argument) || IsShaderPreparationOption(argument) ||
        IsControlledShaderOption(argument)) return {};
    if (argument == "--") {
      if (separator) return {};
      separator = true;
    }
  }
  launcher_argv.insert(launcher_argv.begin() + 1,
                      {"--launcher-shader-store=" + selection.store.string(),
                       "--launcher-shader-request=" + selection.request});
  return launcher_argv;
}

}  // namespace thps
