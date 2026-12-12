#include "file_locations.h"

#include <system_error>

namespace thps {

bool PathIsInside(const std::filesystem::path& inner, const std::filesystem::path& outer) {
  const auto a = inner.lexically_normal();
  const auto b = outer.lexically_normal();
  if (b.empty()) return false;
  const auto relative = a.lexically_relative(b);
  if (relative.empty()) return false;
  const std::string first = relative.begin()->string();
  return first != "..";
}

std::uint64_t DirectoryBytes(const std::filesystem::path& root, std::size_t max_entries) {
  std::error_code ec;
  std::uint64_t total = 0;
  std::size_t seen = 0;
  std::filesystem::recursive_directory_iterator it(
      root, std::filesystem::directory_options::skip_permission_denied, ec);
  const std::filesystem::recursive_directory_iterator end;
  while (!ec && it != end) {
    if (++seen > max_entries) break;
    std::error_code entry_ec;
    if (it->is_regular_file(entry_ec) && !it->is_symlink(entry_ec)) {
      const auto size = it->file_size(entry_ec);
      if (!entry_ec) total += size;
    }
    it.increment(ec);
  }
  return total;
}

FileProbe RealFileProbe() {
  FileProbe probe;
  probe.exists = [](const std::filesystem::path& p) {
    std::error_code ec;
    return std::filesystem::exists(p, ec);
  };
  probe.is_directory = [](const std::filesystem::path& p) {
    std::error_code ec;
    return std::filesystem::is_directory(p, ec);
  };
  probe.directory_bytes = [](const std::filesystem::path& p) { return DirectoryBytes(p); };
  return probe;
}

namespace {

FileLocation Make(const FileProbe& probe, bool env_can_open, std::string id,
                  std::filesystem::path path, FileSafety safety, bool is_file = false) {
  // A resolver root may end in a separator; shown and opened without it.
  if (!path.has_filename() && path.has_parent_path() && path != path.root_path())
    path = path.parent_path();
  FileLocation row;
  row.id = std::move(id);
  row.safety = safety;
  row.exists = probe.exists && probe.exists(path);
  if (row.exists) {
    row.open_target = is_file ? path.parent_path() : path;
    if (is_file && (!probe.is_directory || !probe.is_directory(row.open_target)))
      row.open_target.clear();
    if (!is_file && (!probe.is_directory || !probe.is_directory(path))) row.open_target.clear();
  }
  row.can_open = env_can_open && !row.open_target.empty();
  row.path = std::move(path);
  return row;
}

}  // namespace

std::filesystem::path GameLogDir(const ResolvedProfilePaths& paths, const EnvLookup& env) {
  const char* dir = env ? env("THPS_P8_LOG_DIR") : nullptr;
  if (dir && *dir) return std::filesystem::path(dir);
  return paths.program_root() / "logs";
}

std::vector<FileLocation> BuildFileLocations(const ResolvedProfilePaths& paths,
                                             const std::filesystem::path& graphics_set_dir,
                                             const std::filesystem::path& game_log_dir,
                                             bool env_can_open, const FileProbe& probe) {
  std::vector<FileLocation> rows;
  FileLocation data = Make(probe, env_can_open, "data", paths.shared_user_data_root(),
                           FileSafety::Info);
  data.inside_install = PathIsInside(paths.shared_user_data_root(), paths.program_root());
  rows.push_back(std::move(data));
  rows.push_back(Make(probe, env_can_open, "saves", paths.profile_root() / "saves",
                      FileSafety::Keep));
  rows.push_back(Make(probe, env_can_open, "settings", paths.settings_file(), FileSafety::Keep,
                      /*is_file=*/true));
  if (!graphics_set_dir.empty()) {
    FileLocation set = Make(probe, env_can_open, "graphics", graphics_set_dir, FileSafety::Safe);
    if (set.exists && probe.directory_bytes) {
      set.bytes = probe.directory_bytes(graphics_set_dir);
      set.has_bytes = true;
    }
    rows.push_back(std::move(set));
  }
  if (paths.has_explicit_profile_root())
    rows.push_back(Make(probe, env_can_open, "cache", paths.shared_user_data_root() / "cache",
                        FileSafety::Safe));
  // Lexically, with any trailing separator dropped, so ".../logs/" and ".../logs" are one folder.
  auto same_folder = [](std::filesystem::path a, std::filesystem::path b) {
    a = a.lexically_normal();
    b = b.lexically_normal();
    if (!a.has_filename() && a.has_parent_path()) a = a.parent_path();
    if (!b.has_filename() && b.has_parent_path()) b = b.parent_path();
    return a == b;
  };
  const bool shared_logs =
      !game_log_dir.empty() && same_folder(game_log_dir, paths.diagnostics_root());
  if (!game_log_dir.empty())
    rows.push_back(Make(probe, env_can_open, "game_logs", game_log_dir, FileSafety::Safe));
  if (!shared_logs)
    rows.push_back(Make(probe, env_can_open, "logs", paths.diagnostics_root(), FileSafety::Safe));
  rows.push_back(Make(probe, env_can_open, "reports", paths.diagnostics_root() / "support",
                      FileSafety::Safe));
  rows.push_back(Make(probe, env_can_open, "game", paths.game_root(), FileSafety::Keep));
  FileLocation install = Make(probe, env_can_open, "install", paths.program_root(),
                              FileSafety::Info);
  install.inside_install = rows.front().inside_install;
  rows.push_back(std::move(install));
  return rows;
}

}  // namespace thps
