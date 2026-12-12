#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "profile_paths.h"

namespace thps {

// Where a player's data lives on every platform that has no explicit root
// the XDG data directory, never the install folder, which an update
// replaces. The Steam Deck wrapper (src/dist/steamdeck/thps-p8-run) computes
// the same directory and passes it explicitly; the two agree by construction
// and by test (test_user_data_root.cpp, test_deck_profile_handoff.py).
//
//   <root>                 ${XDG_DATA_HOME:-$HOME/.local/share}/project8native
//                          macOS: ${XDG_DATA_HOME:-$HOME/Library/Application Support}/project8native
//   <root>/profiles/<name> one directory per profile: config/settings.toml,
//                          saves/, logs/, first-view-seed/ ...
//   <root>/cache           per-device derived data shared by every profile: the
//                          pipeline cache (--cache_root)
//   <root>/native-translations   the per-device translated shader set
//
// The legacy ReXGlue runtime root (.../thps_p8) is deliberately a different
// directory: it stays an adoption SOURCE and is never written again. It is
// where v0.x's runtime (ReXGlue GetUserFolder()/thps_p8) wrote, which is not
// always beside <root>:
//   Linux    ${XDG_DATA_HOME:-$HOME/.local/share}/thps_p8   (beside <root>)
//   macOS    ${XDG_DATA_HOME:-$HOME/.local/share}/thps_p8   (the POSIX folder, not Application Support)
//   Windows  <FOLDERID_Documents>\thps_p8
inline constexpr std::string_view kUserDataDirName = "project8native";
inline constexpr std::string_view kLegacyRuntimeDirName = "thps_p8";
inline constexpr std::string_view kDesktopAdoptionMarker = ".adopted-desktop-v1";
// The marker the Deck wrapper writes after copying <install root>/userdata/.
// Shared so either front end closes the same adoption.
inline constexpr std::string_view kInstallUserdataMarker = ".adopted-install-userdata-v1";
inline constexpr std::string_view kInstallUserdataDirName = "userdata";

// Environment inputs, passed explicitly so resolution is pure and testable.
// Empty means unset.
struct UserDataEnvironment {
  std::string xdg_data_home;
  std::string home;
  // Windows only: the Documents known folder (SHGetKnownFolderPath), where the
  // v0.x runtime kept its thps_p8 folder. Empty elsewhere.
  std::filesystem::path documents;
};
UserDataEnvironment CurrentUserDataEnvironment();

struct UserDataRoot {
  bool ok = false;
  std::filesystem::path root;                 // <xdg data>/project8native
  // Where v0.x saves may be, most likely first (no duplicates). The first is
  // the folder the v0.x runtime itself used on this platform; on macOS and
  // Windows the sibling <data>/thps_p8 follows as a harmless second guess.
  std::vector<std::filesystem::path> legacy_runtime_roots;
  // legacy_runtime_roots.front().
  std::filesystem::path legacy_runtime_root;
  std::string error;
};

enum class DesktopPlatform { kLinux, kMacOS, kWindows };
DesktopPlatform CurrentDesktopPlatform();

// XDG_DATA_HOME when it is an absolute path (the XDG spec ignores a relative
// one), else $HOME/.local/share ($HOME/Library/Application Support on macOS;
// on Windows CurrentUserDataEnvironment puts %LOCALAPPDATA% in xdg_data_home).
// Fails only when neither is usable.
UserDataRoot ResolveDesktopUserDataRoot(const UserDataEnvironment& environment);
// The same for an explicit platform, so every platform's choice is testable anywhere.
UserDataRoot ResolveDesktopUserDataRootFor(const UserDataEnvironment& environment,
                                           DesktopPlatform platform);

// The first candidate that holds something adoption would copy (anything but
// cache/, config/, logs/) and is not `root` itself; else the first candidate
// (empty when there is none). Passed as DesktopAdoptionRequest::legacy_runtime_root.
std::filesystem::path SelectLegacyRuntimeRoot(
    const std::vector<std::filesystem::path>& candidates, const std::filesystem::path& root);

// Where a directly started program folder keeps the disc copy: <root>/game. On Linux, when that
// holds no game but the installed copy's (and the AppImage's) shared disc copy does
// (<install root>/game, install root = THPS_P8_ROOT or ~/.local/opt/thps-p8), that one: players
// may run several versions both ways, and one disc copy serves them all.
std::filesystem::path DesktopGameRoot(const std::filesystem::path& root,
                                      const UserDataEnvironment& environment,
                                      DesktopPlatform platform,
                                      const std::string& install_root_override);

// Creates the root and proves it can be written. On failure `error` is a
// player-readable sentence naming the folder and the way out.
bool EnsureUserDataRootWritable(const std::filesystem::path& root, std::string* error);

struct DesktopAdoptionRequest {
  std::filesystem::path root;                 // the XDG user-data root
  std::filesystem::path portable_dir;         // the install folder (beside the executable)
  std::filesystem::path legacy_runtime_root;  // the legacy ReXGlue root
};

struct DesktopAdoptionResult {
  bool ok = false;
  // True only when this call copied something. The notice is shown for it.
  bool adopted = false;
  // The source folders that contributed, in the order they were copied.
  std::vector<std::filesystem::path> from;
  std::string error;
};

// One-time, copy-only adoption of pre-XDG data into `request.root`.
//
// Sources (nothing is ever moved, modified or deleted):
//   1. <install>/userdata/        root-shaped (the pre-XDG Deck layout); merged
//                                 with "existing destination files win".
//   2. <install>/config/ and <install>/saves/   the portable layout; config/install.toml
//                                 is install metadata and is not copied.
//   3. <legacy runtime root>      ReXGlue's saves and profile-level state;
//                                 cache/, config/ and logs/ are not copied.
// 2 and 3 become profiles/default through AdoptPortableDefaultProfile (its own
// receipt). When both hold saves/, the legacy runtime root wins and the
// portable saves/ is left unadopted (they would collide on one destination).
//
// Authority afterwards: DesktopAdoptionMarker closes everything; the sources
// are not even inspected on later launches, so the XDG copy always wins from
// then on. If profiles/default already holds data that adoption never wrote
// (the player has been using the XDG root), nothing from 2 and 3 is copied at
// all and the marker is written: XDG wins.
DesktopAdoptionResult AdoptDesktopUserData(const ResolvedProfilePaths& paths,
                                           const DesktopAdoptionRequest& request);

// "Your saves from <from> were copied to <to>; the originals were left in place."
std::string AdoptionNoticeSources(const std::vector<std::filesystem::path>& from);

}  // namespace thps
