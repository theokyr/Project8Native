#include "profile_switch.h"

#include "launcher_localization.h"
#include "profile_catalog.h"
#include "profile_paths.h"

namespace thps {
namespace {

std::filesystem::path NormalizeDirectory(std::filesystem::path path) {
  path = path.lexically_normal();
  if (path.filename().empty())
    path = path.parent_path();
  return path;
}

}  // namespace

bool ProfileSwitchIntent::BeginSelect(std::string name,
                                      std::string_view active_profile) {
  if (pending() || busy_ || name == active_profile ||
      !IsSafeCatalogProfileLeaf(name)) return false;
  kind_ = Kind::Select;
  selected_name_ = std::move(name);
  return true;
}

bool ProfileSwitchIntent::BeginCreate() {
  if (pending() || busy_) return false;
  kind_ = Kind::Create;
  selected_name_.clear();
  return true;
}

bool ProfileSwitchIntent::Confirm() {
  if (!pending() || busy_) return false;
  busy_ = true;
  return true;
}

void ProfileSwitchIntent::Cancel() {
  kind_ = Kind::None;
  selected_name_.clear();
  busy_ = false;
}

bool CanSwitchProfiles(const ProfileSwitchAuthority& authority) {
  const std::filesystem::path game_root = authority.original.paths.game_root.empty()
      ? authority.original.paths.program_root / "game"
      : authority.original.paths.game_root;
  return authority.original.ok && !authority.original.migration_only &&
         !authority.original.prepared_shaders.configured() &&
         !authority.original.shader_preparation.configured() &&
         authority.original.adopt_launcher_root.empty() &&
         authority.original.adopt_user_data_root.empty() &&
         authority.gui_executable.is_absolute() &&
         authority.original.paths.program_root.is_absolute() &&
         game_root.is_absolute() &&
         authority.original.paths.profiles_root.is_absolute() &&
         NormalizeDirectory(authority.gui_executable.parent_path()) ==
             NormalizeDirectory(authority.original.paths.program_root) &&
         IsDeveloperLauncherLocale(authority.developer_locale);
}

ProfileSwitchArgvResult BuildProfileSwitchArgv(
    const ProfileSwitchAuthority& authority, std::string_view active_profile,
    std::string_view selected_profile) {
  ProfileSwitchArgvResult result;
  const std::filesystem::path game_root = authority.original.paths.game_root.empty()
      ? authority.original.paths.program_root / "game"
      : authority.original.paths.game_root;
  if (!CanSwitchProfiles(authority)) {
    result.error = "profile switching requires safe, non-adoption launcher authority";
    return result;
  }
  if (selected_profile == active_profile) {
    result.error = "profile is already active";
    return result;
  }
  if (!IsSafeCatalogProfileLeaf(selected_profile)) {
    result.error = "selected profile name is unsafe";
    return result;
  }
  result.argv = {authority.gui_executable.string(), "--gui",
                 "--game-root=" + game_root.lexically_normal().string(),
                 "--profiles-root=" + authority.original.paths.profiles_root.string(),
                 "--profile=" + std::string(selected_profile),
                 "--ui-locale=" + authority.developer_locale};
  // A read-only program folder (the AppImage) keeps its install marker and disc
  // search folder in the next session too.
  if (!authority.original.paths.install_metadata_root.empty())
    result.argv.push_back("--install-metadata-root=" +
                          authority.original.paths.install_metadata_root.string());
  if (!authority.original.disc_search_dir.empty())
    result.argv.push_back("--disc-search-dir=" + authority.original.disc_search_dir.string());
  if (!authority.original.child_arguments.empty()) {
    result.argv.emplace_back("--");
    result.argv.insert(result.argv.end(), authority.original.child_arguments.begin(),
                       authority.original.child_arguments.end());
  }
  return result;
}

}  // namespace thps
