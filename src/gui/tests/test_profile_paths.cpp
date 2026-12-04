#include "../src/profile_paths.h"

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string_view>
#include <type_traits>

namespace {

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

std::filesystem::path TemporaryRoot() {
  static std::atomic<unsigned> sequence{0};
  return std::filesystem::temp_directory_path() /
         ("thps-p8-profile-paths-test-" + std::to_string(sequence++));
}

void Put(const std::filesystem::path& path, std::string_view bytes) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output << bytes;
}

void TestProgramVersionSnapshot() {
  const auto root = TemporaryRoot();

  const auto current_root = root / "current";
  Put(current_root / "build-id.json", R"json({
    "build_id":"bundle-123",
    "program_build_id":"program-456",
    "workspace_rev":"revision-789",
    "sdk_rev":"sdk-abc",
    "toolchain":"portable-build (ubuntu 24.04, clang-20)",
    "product_version":"1.0.0-dev",
    "private_source":"/home/owner/source"
  })json");
  const auto current =
      thps::ResolveProfilePaths({.program_root = current_root});
  const auto& current_version = current.program_version();
  Check(current_version.status() == thps::ProgramVersionStatus::Available,
        "current program identity is available");
  Check(current_version.build_id() == "bundle-123" &&
            current_version.program_build_id() == "program-456" &&
            current_version.version_id() == "program-456" &&
            current_version.workspace_rev() == "revision-789" &&
            current_version.sdk_rev() == "sdk-abc" &&
            current_version.toolchain() ==
                "portable-build (ubuntu 24.04, clang-20)",
        "current program identity retains only accepted typed fields");
  Check(current_version.product_version() == "1.0.0-dev" &&
            current_version.version_id() == "program-456",
        "product_version is carried for display and never replaces version_id");

  const auto legacy_root = root / "legacy";
  Put(legacy_root / "build-id.json", "{\"build_id\":\"legacy-123\"}\n");
  const auto legacy =
      thps::ResolveProfilePaths({.program_root = legacy_root});
  Check(legacy.program_version().status() ==
                thps::ProgramVersionStatus::Available &&
            legacy.program_version().build_id() == "legacy-123" &&
            !legacy.program_version().program_build_id() &&
            legacy.program_version().version_id() == "legacy-123",
        "legacy build identity falls back to build_id as version_id");

  const auto missing =
      thps::ResolveProfilePaths({.program_root = root / "missing"});
  Check(missing.program_version().status() ==
                thps::ProgramVersionStatus::Missing &&
            missing.program_version().version_id().empty(),
        "missing identity remains an empty typed snapshot");

  const auto unreadable_root = root / "unreadable";
  std::filesystem::create_directories(unreadable_root / "build-id.json");
  const auto unreadable =
      thps::ResolveProfilePaths({.program_root = unreadable_root});
  Check(unreadable.program_version().status() ==
            thps::ProgramVersionStatus::Unreadable,
        "unreadable identity source remains distinct from invalid content");

  const auto invalid_root = root / "invalid";
  Put(invalid_root / "build-id.json",
      "{\"build_id\":\"/home/owner/private\"}\n");
  const auto invalid =
      thps::ResolveProfilePaths({.program_root = invalid_root});
  Check(invalid.program_version().status() ==
                thps::ProgramVersionStatus::Invalid &&
            invalid.program_version().build_id().empty() &&
            invalid.program_version().version_id().empty(),
        "invalid identity rejects and drops hostile field bytes");

  Put(current_root / "build-id.json",
      "{\"build_id\":\"replacement\","
      "\"program_build_id\":\"replacement-program\"}\n");
  Check(current.program_root() == current_root &&
            current.program_version().build_id() == "bundle-123" &&
            current.program_version().version_id() == "program-456",
        "resolved paths and program identity survive source replacement");

  std::error_code ignored;
  std::filesystem::remove_all(root, ignored);
}

}  // namespace

int main() {
  static_assert(!std::is_copy_assignable_v<thps::ResolvedProfilePaths>);
  static_assert(!std::is_move_assignable_v<thps::ResolvedProfilePaths>);
  static_assert(!std::is_copy_assignable_v<thps::ResolvedProgramVersion>);
  static_assert(!std::is_move_assignable_v<thps::ResolvedProgramVersion>);

  TestProgramVersionSnapshot();

  {
    // The translated shader set is per device: every profile of one install
    // resolves the same shared root, and it is outside every profile.
    const auto deck = thps::ResolveProfilePaths(
        {.program_root = "/opt/p8", .profiles_root = "/data/userdata/profiles",
         .profile_name = "deck"});
    const auto guest = thps::ResolveProfilePaths(
        {.program_root = "/opt/p8", .profiles_root = "/data/userdata/profiles",
         .profile_name = "guest"});
    Check(deck.shared_user_data_root() == "/data/userdata" &&
              guest.shared_user_data_root() == deck.shared_user_data_root(),
          "profiles of one install share one user data root");
    Check(deck.profile_root() != guest.profile_root() &&
              deck.profile_root().string().rfind(
                  deck.shared_user_data_root().string() + "/profiles/", 0) == 0,
          "the shared root is the parent of the profiles directory");
    const auto portable = thps::ResolveProfilePaths({.program_root = "/opt/p8"});
    Check(portable.shared_user_data_root() == "/opt/p8",
          "the portable layout shares the install directory");
  }

  const auto legacy = thps::ResolveProfilePaths({.program_root = "/opt/p8/./"});
  Check(legacy.schema_version() == 1, "path contract is versioned");
  Check(legacy.program_root() == "/opt/p8/", "program root is retained");
  Check(legacy.install_metadata_root() == "/opt/p8/",
        "legacy install metadata remains in the portable root");
  Check(legacy.game_root() == "/opt/p8/game", "game defaults to portable game directory");
  Check(legacy.profile_name() == "default", "existing users are the default profile");
  Check(legacy.profile_root() == "/opt/p8/", "default preserves the existing writable root");
  Check(legacy.runtime_user_data_root().empty(),
        "legacy runtime data remains unresolved without guessing ReXGlue state");
  Check(legacy.settings_file() == "/opt/p8/config/settings.toml",
        "legacy settings path is resolved once from the profile root");
  Check(legacy.diagnostics_root() == "/opt/p8/logs" &&
            legacy.launch_breadcrumb() == "/opt/p8/logs/last_launch.json" &&
            legacy.runtime_graphics_record() ==
                "/opt/p8/logs/backend_gpu.json",
        "legacy diagnostic input paths are deterministic");
  Check(!legacy.has_explicit_profile_root(),
        "legacy root retains provenance needed to omit runtime redirection");

  const auto legacy_named = thps::ResolveProfilePaths(
      {.program_root = "/opt/p8", .profile_name = "cannot-switch-in-place"});
  Check(legacy_named.profile_name() == "default",
        "a named profile requires an explicit writable parent");

  const auto explicit_paths = thps::ResolveProfilePaths({
      .program_root = "/opt/p8",
      .game_root = "/mnt/owner-media/game/../game",
      .profiles_root = "/home/player/.local/share/project8/profiles",
      .profile_name = "Alex: Deck/Run?  ",
  });
  Check(explicit_paths.game_root() == "/mnt/owner-media/game", "explicit game root is lexical");
  Check(explicit_paths.profile_name() == "Alex_ Deck_Run_", "invalid runs become underscores");
  Check(explicit_paths.profile_root() ==
            "/home/player/.local/share/project8/profiles/Alex_ Deck_Run_",
        "explicit writable parent receives the sanitized leaf");
  Check(explicit_paths.has_explicit_profile_root(),
        "explicit writable parent retains provenance for child propagation");
  Check(explicit_paths.runtime_user_data_root() == explicit_paths.profile_root(),
        "explicit runtime data is rooted directly in the selected profile");
  Check(explicit_paths.settings_file() ==
            "/home/player/.local/share/project8/profiles/Alex_ Deck_Run_/config/settings.toml" &&
            explicit_paths.diagnostics_root() ==
            "/home/player/.local/share/project8/profiles/Alex_ Deck_Run_/logs" &&
            explicit_paths.launch_breadcrumb() ==
                "/home/player/.local/share/project8/profiles/Alex_ Deck_Run_/logs/last_launch.json" &&
            explicit_paths.runtime_graphics_record() ==
                "/home/player/.local/share/project8/profiles/Alex_ Deck_Run_/logs/backend_gpu.json",
        "explicit profile products have one deterministic resolved contract");
  Check(explicit_paths.install_metadata_root() == explicit_paths.program_root(),
        "named profiles share one install marker and installed game");
  const auto second_profile = thps::ResolveProfilePaths({
      .program_root = "/opt/p8",
      .game_root = "/mnt/owner-media/game",
      .profiles_root = "/home/player/.local/share/project8/profiles",
      .profile_name = "Second",
  });
  Check(second_profile.install_metadata_root() == explicit_paths.install_metadata_root(),
        "profile selection cannot split install metadata");
  Check(second_profile.game_root() == explicit_paths.game_root(),
        "profile selection cannot split installed game data");
  Check(second_profile.profile_root() != explicit_paths.profile_root(),
        "named profiles still have distinct writable roots");
  Check(second_profile.settings_file() != explicit_paths.settings_file() &&
            second_profile.diagnostics_root() != explicit_paths.diagnostics_root() &&
            second_profile.launch_breadcrumb() != explicit_paths.launch_breadcrumb() &&
            second_profile.runtime_graphics_record() !=
                explicit_paths.runtime_graphics_record() &&
            second_profile.runtime_user_data_root() !=
                explicit_paths.runtime_user_data_root(),
        "switching profiles changes every profile-scoped product");

  Check(thps::SanitizeProfileLeaf("../save") == ".._save", "separators cannot escape parent");
  Check(thps::SanitizeProfileLeaf("... ") == "default", "dot-only names use default");
  Check(thps::SanitizeProfileLeaf("con") == "_con", "Windows devices are reserved");
  Check(thps::SanitizeProfileLeaf("LPT9.txt") == "_LPT9.txt", "device stems are reserved");
  Check(thps::SanitizeProfileLeaf("speedrun") == "speedrun", "portable names are unchanged");

  return 0;
}
