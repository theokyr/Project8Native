#include "disc_browser.h"

#include <algorithm>
#include <cctype>

namespace thps {
namespace {

namespace fs = std::filesystem;

std::string Lower(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(),
                 [](unsigned char c) { return char(std::tolower(c)); });
  return text;
}

BrowseError ErrorFor(const std::error_code& ec) {
  if (ec == std::errc::no_such_file_or_directory) return BrowseError::NotFound;
  if (ec == std::errc::not_a_directory) return BrowseError::NotADirectory;
  if (ec == std::errc::permission_denied || ec == std::errc::operation_not_permitted)
    return BrowseError::PermissionDenied;
  return BrowseError::Io;
}

std::size_t PathDepth(const fs::path& path) {
  std::size_t depth = 0;
  for (const auto& part : path) {
    (void)part;
    ++depth;
  }
  return depth;
}

}  // namespace

bool IsDiscImageName(const std::string& name) {
  const auto dot = name.rfind('.');
  if (dot == std::string::npos || dot == 0) return false;
  const std::string ext = Lower(name.substr(dot));
  return ext == ".iso" || ext == ".img";
}

DiscListing ListDiscDirectory(const fs::path& dir, const BrowseOptions& options) {
  DiscListing listing;
  listing.dir = dir;
  if (PathDepth(dir) > kMaxBrowseDepth) {
    listing.error = BrowseError::TooDeep;
    return listing;
  }
  std::error_code ec;
  const fs::file_status dir_status = fs::status(dir, ec);
  if (ec) {
    listing.error = ErrorFor(ec);
    return listing;
  }
  if (!fs::is_directory(dir_status)) {
    listing.error = fs::exists(dir_status) ? BrowseError::NotADirectory
                                           : BrowseError::NotFound;
    return listing;
  }

  fs::directory_iterator it(dir, fs::directory_options::none, ec);
  if (ec) {
    listing.error = ErrorFor(ec);
    return listing;
  }
  std::vector<DiscEntry> dirs, files;
  for (; it != fs::directory_iterator(); it.increment(ec)) {
    if (ec) {
      // Stopped mid-read (the device went away, say): keep what was read.
      listing.error = listing.entries.empty() && dirs.empty() && files.empty()
                          ? ErrorFor(ec) : BrowseError::None;
      listing.truncated = true;
      break;
    }
    if (listing.scanned >= options.max_scanned) {
      listing.truncated = true;
      break;
    }
    ++listing.scanned;
    const std::string name = it->path().filename().string();
    if (name.empty() || name[0] == '.') continue;
    std::error_code status_ec;
    const fs::file_status status = it->status(status_ec);  // follows symlinks
    if (status_ec) continue;  // dangling or looping link, vanished entry
    if (fs::is_directory(status)) {
      dirs.push_back({name, it->path(), true, 0});
    } else if (fs::is_regular_file(status) && IsDiscImageName(name)) {
      std::error_code size_ec;
      const std::uintmax_t size = it->file_size(size_ec);
      if (size_ec) continue;
      files.push_back({name, it->path(), false, std::uint64_t(size)});
    }
  }

  const auto by_name = [](const DiscEntry& a, const DiscEntry& b) {
    const std::string la = Lower(a.name), lb = Lower(b.name);
    return la != lb ? la < lb : a.name < b.name;
  };
  std::sort(dirs.begin(), dirs.end(), by_name);
  if (options.sort == BrowseSort::Size) {
    std::sort(files.begin(), files.end(),
              [&](const DiscEntry& a, const DiscEntry& b) {
                return a.size != b.size ? a.size > b.size : by_name(a, b);
              });
  } else {
    std::sort(files.begin(), files.end(), by_name);
  }

  listing.entries = std::move(dirs);
  listing.entries.insert(listing.entries.end(), files.begin(), files.end());
  if (listing.entries.size() > options.max_entries) {
    listing.entries.resize(options.max_entries);
    listing.truncated = true;
  }
  return listing;
}

fs::path BrowseParent(const fs::path& dir) {
  fs::path normal = dir.lexically_normal();
  if (normal.has_filename() == false && normal.has_relative_path())
    normal = normal.parent_path();  // strip a trailing separator
  const fs::path parent = normal.parent_path();
  if (parent.empty() || parent == normal) return {};
  return parent;
}

std::vector<BrowseRoot> DiscBrowseRoots(const fs::path& program_root,
                                        const fs::path& home,
                                        const std::vector<fs::path>& removable_media,
                                        const fs::path& beside) {
  std::vector<BrowseRoot> roots;
  const auto add = [&roots](const char* kind, std::string label, const fs::path& path) {
    if (path.empty() || roots.size() >= 24) return;
    std::error_code ec;
    if (!fs::is_directory(path, ec) || ec) return;
    const fs::path canonical = fs::weakly_canonical(path, ec);
    for (const BrowseRoot& existing : roots) {
      std::error_code same_ec;
      if (existing.path == path ||
          (!ec && fs::weakly_canonical(existing.path, same_ec) == canonical && !same_ec))
        return;
    }
    roots.push_back({kind, std::move(label), path});
  };
  // program_root often ends in a separator, which leaves filename() empty.
  const auto leaf = [](fs::path path) {
    if (!path.has_filename()) path = path.parent_path();
    return path.filename().string();
  };
  if (!beside.empty()) {
    add("beside", leaf(beside), beside);
  } else {
    add("launcher", leaf(program_root), program_root);
    add("disc", "disc", program_root / "disc");
  }
  if (!home.empty()) add("downloads", "Downloads", home / "Downloads");
  for (const fs::path& media : removable_media)
    add("media", media.filename().string(), media);
  if (!home.empty()) add("home", home.filename().string(), home);
  return roots;
}

const char* BrowseErrorName(BrowseError error) noexcept {
  switch (error) {
    case BrowseError::None: return "none";
    case BrowseError::NotFound: return "not_found";
    case BrowseError::NotADirectory: return "not_a_directory";
    case BrowseError::PermissionDenied: return "permission_denied";
    case BrowseError::TooDeep: return "too_deep";
    case BrowseError::Io: return "io";
  }
  return "?";
}

}  // namespace thps
