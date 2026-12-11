#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "profile_paths.h"
#include "settings.h"
#include "shader_preparation_session.h"

namespace thps {

// Explicit one-GUI-session authority, not a validated pack or a preset. Only
// the native supervisor opens/revalidates this selection on each generation.
struct PreparedShaderSelection {
  std::filesystem::path store;
  std::string request;
  bool configured() const { return !store.empty() || !request.empty(); }
};

struct ProfileCliResult {
  bool ok = false;
  bool wants_play = false;
  bool show_profiles = false;
  bool migration_only = false;
  // --portable: the legacy layout (config/, logs/ beside the executable, no XDG root).
  // Developer/test only; the product default with no root flags is the XDG root.
  bool portable_layout = false;
  ProfilePathRequest paths;
  std::filesystem::path adopt_launcher_root;
  std::filesystem::path adopt_user_data_root;
  // --disc-search-dir: one more folder scanned (not recursively, read only) for
  // a disc image on first run, and offered as a browser root. The AppImage
  // passes the folder that holds the .AppImage file.
  std::filesystem::path disc_search_dir;
  PreparedShaderSelection prepared_shaders;
  // Parsed recipe authority is NOT approval or permission to invoke tools.
  // Only the explicit one-session review/confirmation may compose preparation.
  ShaderPreparationAuthority shader_preparation;
  std::vector<std::string> child_arguments;
  std::string error;
};

// Pure parsing of the launcher's root-selection surface. Unrelated arguments
// are returned for lossless forwarding to the game behind a bare separator.
ProfileCliResult ParseProfileCli(const std::vector<std::string_view>& arguments,
                                 std::filesystem::path program_root);

LaunchPaths MakeProfileLaunchPaths(const ResolvedProfilePaths& paths,
                                   std::filesystem::path launcher_exe);
std::vector<std::string> AppendChildArguments(
    std::vector<std::string> launcher_argv,
    const std::vector<std::string>& child_arguments);

// Pure composition; empty means invalid authority/conflicting arguments.
// Never reads a store, changes a setting, cooks shaders, or launches a child.
std::vector<std::string> ApplyPreparedShaderSelection(
    std::vector<std::string> launcher_argv,
    const PreparedShaderSelection& selection);

struct ProfileReturnArgumentsResult {
  std::vector<std::string> arguments;
  std::string error;
  bool ok() const { return error.empty(); }
};

// Produces only the supervisor-owned semantic authority fields. The
// supervisor independently validates them and reconstructs the GUI argv; this
// layer never forwards an arbitrary executable command through the game.
ProfileReturnArgumentsResult BuildProfileReturnArguments(
    const ProfileCliResult& original, const ResolvedProfilePaths& resolved,
    const std::filesystem::path& gui_executable,
    std::string_view developer_locale);

}  // namespace thps
