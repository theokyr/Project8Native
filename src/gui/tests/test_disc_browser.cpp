// The in-app disc browser's listing (plan M5): bounds, hidden files, symlink
// loops, permission errors, huge directories capped, size sort, starting roots.

#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>

#include "../src/disc_browser.h"

namespace fs = std::filesystem;
using namespace thps;

namespace {

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

void Touch(const fs::path& path, std::size_t bytes = 0) {
  std::ofstream out(path, std::ios::binary);
  if (bytes) {
    const std::string chunk(bytes, 'x');
    out.write(chunk.data(), std::streamsize(chunk.size()));
  }
}

std::vector<std::string> Names(const DiscListing& listing) {
  std::vector<std::string> names;
  for (const DiscEntry& entry : listing.entries) names.push_back(entry.name);
  return names;
}

fs::path Scratch() {
  const char* home = std::getenv("HOME");
  fs::path base = fs::path(home ? home : "/tmp") / ".cache" / "project8-native" / "tmp";
  fs::create_directories(base);
  fs::path root = base / ("disc-browser-test-" + std::to_string(::getpid()));
  fs::remove_all(root);
  fs::create_directories(root);
  return root;
}

}  // namespace

int main() {
  const fs::path root = Scratch();

  // --- names ---------------------------------------------------------------
  Check(IsDiscImageName("a.iso") && IsDiscImageName("A.ISO") && IsDiscImageName("b.Img"),
        "iso and img in any case");
  Check(!IsDiscImageName("a.zip") && !IsDiscImageName("iso") && !IsDiscImageName(".iso") &&
            !IsDiscImageName("a.iso.txt"),
        "everything else is not an image");

  // --- what is listed, and in what order -----------------------------------
  {
    const fs::path dir = root / "mixed";
    fs::create_directories(dir / "Zeta");
    fs::create_directories(dir / "alpha");
    fs::create_directories(dir / ".hidden-dir");
    Touch(dir / ".hidden.iso", 10);
    Touch(dir / "small.iso", 10);
    Touch(dir / "Big.ISO", 5000);
    Touch(dir / "mid.img", 300);
    Touch(dir / "notes.txt", 1);
    Touch(dir / "archive.zip", 1);

    DiscListing by_name = ListDiscDirectory(dir);
    Check(by_name.error == BrowseError::None && !by_name.truncated, "clean listing");
    const std::vector<std::string> expected_name = {"alpha", "Zeta", "Big.ISO", "mid.img",
                                                    "small.iso"};
    Check(Names(by_name) == expected_name,
          "directories first by name, then images by name; hidden and other files absent");
    Check(by_name.entries[2].size == 5000 && !by_name.entries[2].is_dir &&
              by_name.entries[0].is_dir,
          "sizes and kinds");

    BrowseOptions size_sort;
    size_sort.sort = BrowseSort::Size;
    const std::vector<std::string> expected_size = {"alpha", "Zeta", "Big.ISO", "mid.img",
                                                    "small.iso"};
    Check(Names(ListDiscDirectory(dir, size_sort)) == expected_size,
          "size sort puts the largest image first, directories still first");
    Touch(dir / "huge.iso", 90000);
    const DiscListing sorted = ListDiscDirectory(dir, size_sort);
    Check(sorted.entries[2].name == "huge.iso" && sorted.entries[3].name == "Big.ISO",
          "largest first");
    Touch(dir / "twin.iso", 300);
    const DiscListing ties = ListDiscDirectory(dir, size_sort);
    const auto mid = std::find_if(ties.entries.begin(), ties.entries.end(),
                                  [](const DiscEntry& e) { return e.name == "mid.img"; });
    const auto twin = std::find_if(ties.entries.begin(), ties.entries.end(),
                                   [](const DiscEntry& e) { return e.name == "twin.iso"; });
    Check(mid < twin, "equal sizes fall back to name");
  }

  // --- huge directories are capped ------------------------------------------
  {
    const fs::path dir = root / "huge";
    fs::create_directories(dir);
    for (int i = 0; i < 600; ++i) Touch(dir / ("f" + std::to_string(i) + ".iso"));
    BrowseOptions options;
    options.max_scanned = 4096;
    options.max_entries = 100;
    DiscListing capped = ListDiscDirectory(dir, options);
    Check(capped.entries.size() == 100 && capped.truncated && capped.scanned == 600,
          "rows are capped and the listing says so");
    options.max_scanned = 50;
    capped = ListDiscDirectory(dir, options);
    Check(capped.scanned == 50 && capped.truncated && capped.entries.size() <= 50,
          "the scan itself is capped, not just the rows");
    Check(ListDiscDirectory(root / "mixed").truncated == false, "small directories are whole");
  }

  // --- symlinks: loops, dangling links, links to directories ----------------
  {
    const fs::path dir = root / "links";
    fs::create_directories(dir / "real");
    Touch(dir / "real" / "inner.iso", 20);
    std::error_code ec;
    fs::create_directory_symlink(dir, dir / "real" / "up");  // loops back to its parent
    fs::create_directory_symlink(dir / "real", dir / "alias");
    fs::create_symlink(dir / "b", dir / "a");  // a -> b -> a
    fs::create_symlink(dir / "a", dir / "b");
    fs::create_symlink(dir / "nowhere.iso", dir / "dangling.iso");
    fs::create_symlink(dir / "real" / "inner.iso", dir / "linked.iso");

    const DiscListing top = ListDiscDirectory(dir);
    Check(top.error == BrowseError::None, "a directory full of links lists");
    const std::vector<std::string> expected = {"alias", "real", "linked.iso"};
    Check(Names(top) == expected,
          "a link to a directory and to an image are rows; loops and dangling links are not");

    // Walking the loop (real/up/real/up/...) is the player's choice, one listing at
    // a time, and bounded by depth: it cannot run away.
    fs::path walk = dir;
    int steps = 0;
    for (; steps < 200; ++steps) {
      const DiscListing listing = ListDiscDirectory(walk);
      if (listing.error != BrowseError::None) break;
      const auto next = std::find_if(listing.entries.begin(), listing.entries.end(),
                                     [](const DiscEntry& e) { return e.name == "real"; });
      if (next == listing.entries.end()) {
        const auto up = std::find_if(listing.entries.begin(), listing.entries.end(),
                                     [](const DiscEntry& e) { return e.name == "up"; });
        if (up == listing.entries.end()) break;
        walk = up->path;
      } else {
        walk = next->path;
      }
    }
    Check(steps < 200, "following a symlink loop is refused by the depth bound, not endless");
  }

  // --- errors ----------------------------------------------------------------
  {
    DiscListing missing = ListDiscDirectory(root / "does-not-exist");
    Check(missing.error == BrowseError::NotFound && missing.entries.empty(), "missing");
    Touch(root / "plain.txt", 1);
    Check(ListDiscDirectory(root / "plain.txt").error == BrowseError::NotADirectory,
          "a file is not a directory");
    Check(ListDiscDirectory(root / "plain.txt" / "child").error != BrowseError::None,
          "a path under a file fails");

    const fs::path locked = root / "locked";
    fs::create_directories(locked);
    Touch(locked / "x.iso", 1);
    fs::permissions(locked, fs::perms::none);
    if (::geteuid() != 0) {
      Check(ListDiscDirectory(locked).error == BrowseError::PermissionDenied,
            "an unreadable folder is a typed permission error, not an empty list");
    }
    fs::permissions(locked, fs::perms::owner_all);

    fs::path deep = root;
    for (int i = 0; i < 80; ++i) deep /= "d";
    Check(ListDiscDirectory(deep).error == BrowseError::TooDeep, "absurd depth is refused");
  }

  // --- parents ---------------------------------------------------------------
  Check(BrowseParent("/a/b/c") == "/a/b", "parent");
  Check(BrowseParent("/a/b/c/") == "/a/b", "parent ignores a trailing separator");
  Check(BrowseParent("/a") == "/", "parent of a top-level folder is the root");
  Check(BrowseParent("/").empty(), "nothing above the root");

  // --- starting points ------------------------------------------------------
  {
    const fs::path program = root / "launcher";
    const fs::path home = root / "home";
    fs::create_directories(program / "disc");
    fs::create_directories(home / "Downloads");
    fs::create_directories(root / "media" / "USBSTICK");
    fs::create_directories(root / "media" / "SDCARD");
    const std::vector<fs::path> media = {root / "media" / "USBSTICK", root / "media" / "SDCARD",
                                         root / "media" / "GONE"};
    const auto roots = DiscBrowseRoots(program, home, media);
    std::vector<std::string> kinds;
    for (const BrowseRoot& r : roots) kinds.push_back(r.kind);
    const std::vector<std::string> expected = {"launcher", "disc", "downloads",
                                               "media",    "media", "home"};
    Check(kinds == expected, "launcher folder, ./disc, Downloads, media, home, in that order");
    Check(roots[3].label == "USBSTICK" && roots[4].label == "SDCARD",
          "a volume is labelled by its folder name; one that is gone is not offered");
    // The same directory reached twice is one row.
    const auto twice = DiscBrowseRoots(program, program, {program / "disc"});
    int disc_rows = 0;
    for (const BrowseRoot& r : twice) disc_rows += r.path == program / "disc";
    Check(disc_rows == 1, "duplicates collapse");
    const auto none = DiscBrowseRoots(root / "nope", "", {});
    Check(none.empty(), "roots that do not exist are not offered");
    // An AppImage: the folder holding the .AppImage file leads and replaces the
    // (read-only, mounted) program folder and its ./disc.
    fs::create_directories(root / "Applications");
    const auto beside = DiscBrowseRoots(program, home, {}, root / "Applications");
    std::vector<std::string> beside_kinds;
    for (const BrowseRoot& r : beside) beside_kinds.push_back(r.kind);
    Check(beside_kinds == std::vector<std::string>{"beside", "downloads", "home"} &&
              beside[0].label == "Applications",
          "the AppImage's folder first, no program folder or ./disc");
  }

  fs::remove_all(root);
  return 0;
}
