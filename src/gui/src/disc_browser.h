// The in-app disc browser's listing logic (Setup, step 2).
//
// Pure with respect to the UI: it reads directories and returns rows, so a
// controller-only screen can show "pick the file you made from your disc"
// without a mouse-driven OS file dialog (audit item 25). Everything is bounded.
//
//   * One directory at a time, never recursive: a listing can only ever cost
//     one directory read, and the player decides what to open next.
//   * At most `max_scanned` directory entries are examined and at most
//     `max_entries` rows returned, so a folder with a million files costs the
//     same as one with a thousand. `truncated` says so; the screen tells the
//     player rather than pretending the list is complete.
//   * Only directories and `.iso` / `.img` files are rows. Hidden entries
//     (a leading dot) are never listed.
//   * A symlink is judged by what it points at (`status`, not `symlink_status`).
//     One that points nowhere, or at itself, or around a loop, fails that stat
//     and simply is not a row. Nothing here follows a link more than the one
//     stat the OS does, and nothing recurses, so a loop cannot hang a listing.
//   * Permission and I/O errors become a typed `error`, not an exception and
//     not a silent empty list.

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace thps {

enum class BrowseSort : std::uint8_t { Name = 0, Size };

enum class BrowseError : std::uint8_t {
  None = 0,
  NotFound,
  NotADirectory,
  PermissionDenied,
  TooDeep,  // path longer than kMaxBrowseDepth components
  Io,
};

struct BrowseOptions {
  std::size_t max_scanned = 4096;  // directory entries examined
  std::size_t max_entries = 200;   // rows returned
  BrowseSort sort = BrowseSort::Name;
};

inline constexpr std::size_t kMaxBrowseDepth = 64;

struct DiscEntry {
  std::string name;
  std::filesystem::path path;
  bool is_dir = false;
  std::uint64_t size = 0;  // files only
};

struct DiscListing {
  std::filesystem::path dir;
  std::vector<DiscEntry> entries;  // directories first, then images
  bool truncated = false;          // the scan or the row cap was hit
  std::size_t scanned = 0;
  BrowseError error = BrowseError::None;
};

// True for `.iso` / `.img` in any letter case.
[[nodiscard]] bool IsDiscImageName(const std::string& name);

// Directories are always listed first and by name. Files follow: by name
// (case-insensitive) or by size, largest first (ties by name).
[[nodiscard]] DiscListing ListDiscDirectory(const std::filesystem::path& dir,
                                            const BrowseOptions& options = {});

// The folder above `dir`, or empty at a filesystem root. Purely lexical.
[[nodiscard]] std::filesystem::path BrowseParent(const std::filesystem::path& dir);

// A place the browser can start from.
struct BrowseRoot {
  std::string kind;   // "launcher" | "disc" | "downloads" | "media" | "home"
  std::string label;  // folder name; for "media" the volume label
  std::filesystem::path path;
};

// The starting points, in the order the player should see them: the launcher's
// own folder, its ./disc, Downloads, each removable volume, then home. Only
// directories that exist and can be listed are returned; duplicates (the same
// directory reached two ways) are returned once. Bounded: at most 24 roots.
//
// `beside` (the folder holding the AppImage file, --disc-search-dir) comes first
// when given, and replaces the program folder and its ./disc: inside an AppImage
// the program folder is a read-only mount the player never put anything in.
[[nodiscard]] std::vector<BrowseRoot> DiscBrowseRoots(
    const std::filesystem::path& program_root, const std::filesystem::path& home,
    const std::vector<std::filesystem::path>& removable_media,
    const std::filesystem::path& beside = {});

[[nodiscard]] const char* BrowseErrorName(BrowseError error) noexcept;

}  // namespace thps
