// What "Where are my files?" shows (plan M6, Help section). Pure: the launcher's
// own resolved roots go in (the same ResolvedProfilePaths every other screen and
// the supervisor handoff use), a probe answers "does it exist / how big", and
// the rows come out. No path in here is spelled by hand: every one is a member
// of the resolver's result or a fixed leaf under one (the same leaves the
// launcher and the Deck wrapper write).

#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "profile_paths.h"

namespace thps {

enum class FileSafety : std::uint8_t {
  Keep = 0,  // saves, settings, the game data copy: never delete by habit
  Safe,      // a cache the launcher or the game makes again
  Info,      // neither (the data root, the install folder)
};

struct FileLocation {
  std::string id;            // data, saves, settings, graphics, cache, logs, reports, game, install
  std::filesystem::path path;
  FileSafety safety = FileSafety::Info;
  bool exists = false;
  // Folder an "Open folder" button would open: the path itself for a folder,
  // its parent for a file. Empty when nothing can be opened (not created yet).
  std::filesystem::path open_target;
  bool can_open = false;     // open_target exists AND this environment can open folders
  std::uint64_t bytes = 0;   // measured only for the graphics set
  bool has_bytes = false;
  // True for the data root when it sits inside the install folder (the portable
  // layout): the install note then warns that an update replaces that folder.
  bool inside_install = false;
};

// Everything the filesystem is asked, injected so tests need no real tree.
struct FileProbe {
  std::function<bool(const std::filesystem::path&)> exists;
  std::function<bool(const std::filesystem::path&)> is_directory;
  // Total size of the regular files under a folder.
  std::function<std::uint64_t(const std::filesystem::path&)> directory_bytes;
};
FileProbe RealFileProbe();

// `graphics_set_dir` is the translated set the launcher expects for this install
// (empty when the build has no graphics step: the row is then omitted).
// `env_can_open` is environment.h CanOpenFolder(): false under gamescope or with
// no display, which hides every Open folder action.
// The pipeline cache row exists only where the launcher passes --cache_root
// (explicit profile roots: every XDG, Deck and --profiles-root run).
std::vector<FileLocation> BuildFileLocations(const ResolvedProfilePaths& paths,
                                             const std::filesystem::path& graphics_set_dir,
                                             bool env_can_open, const FileProbe& probe);

// Sum of regular-file sizes under `root`, never following symlinks and giving
// up (returning what it has) after `max_entries` entries so a pathological tree
// cannot stall the launcher.
std::uint64_t DirectoryBytes(const std::filesystem::path& root,
                             std::size_t max_entries = 200000);

// True when `inner` is `outer` or lies under it (lexical, no filesystem access).
bool PathIsInside(const std::filesystem::path& inner, const std::filesystem::path& outer);

}  // namespace thps
