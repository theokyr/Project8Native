#include "user_data_root.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <system_error>

#include "profile_migration.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <knownfolders.h>
#include <objbase.h>
#include <shlobj.h>
#endif

namespace thps {
namespace {

namespace fs = std::filesystem;

std::string EnvOrEmpty(const char* name) {
  const char* value = std::getenv(name);
  return value ? std::string(value) : std::string();
}

bool Absolute(const std::string& value) {
  return !value.empty() && fs::path(value).is_absolute();
}

// A real directory (a symlink is not followed: a portable folder whose config/
// is a pointer is somebody else's layout, and copying through it is a guess).
bool IsRealDirectory(const fs::path& path) {
  std::error_code ec;
  const fs::file_status status = fs::symlink_status(path, ec);
  return !ec && fs::is_directory(status);
}

bool HasEntryOtherThan(const fs::path& directory,
                       const std::vector<std::string>& ignored) {
  if (!IsRealDirectory(directory)) return false;
  std::error_code ec;
  for (fs::directory_iterator it(directory, ec), end; !ec && it != end;
       it.increment(ec)) {
    const std::string name = it->path().filename().string();
    bool skip = false;
    for (const std::string& i : ignored) skip = skip || (i == name);
    if (!skip) return true;
  }
  return false;
}

bool SameDirectory(const fs::path& a, const fs::path& b) {
  std::error_code ec;
  if (!fs::exists(a, ec) || !fs::exists(b, ec)) return false;
  return fs::equivalent(a, b, ec) && !ec;
}

bool WriteMarker(const fs::path& path, const std::string& body, std::string* error) {
  const fs::path temp = path.string() + ".tmp";
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out << body;
    out.flush();
    if (!out) {
      *error = "cannot write " + temp.string();
      return false;
    }
  }
  std::error_code ec;
  fs::rename(temp, path, ec);
  if (ec) {
    fs::remove(temp, ec);
    *error = "cannot publish " + path.string();
    return false;
  }
  return true;
}

// Copies `source` into `destination` without ever replacing a destination file
// (the "existing files win" rule the Deck wrapper's cp -n applies). Returns the
// number of source files that are absent at the destination afterwards.
bool MergeCopy(const fs::path& source, const fs::path& destination,
               std::string* error) {
  std::error_code ec;
  fs::create_directories(destination, ec);
  if (ec) {
    *error = "cannot create " + destination.string();
    return false;
  }
  for (fs::recursive_directory_iterator it(source, ec), end; !ec && it != end;
       it.increment(ec)) {
    const fs::path relative = fs::relative(it->path(), source, ec);
    if (ec) break;
    const fs::path target = destination / relative;
    const fs::file_status status = it->symlink_status(ec);
    if (ec) break;
    if (fs::is_directory(status)) {
      fs::create_directories(target, ec);
    } else if (fs::symlink_status(target, ec).type() == fs::file_type::not_found) {
      ec.clear();
      fs::copy(it->path(), target,
               fs::copy_options::copy_symlinks | fs::copy_options::skip_existing, ec);
    }
    if (ec) break;
  }
  if (ec) {
    *error = "cannot copy " + source.string() + " to " + destination.string() + ": " + ec.message();
    return false;
  }
  return true;
}

#if defined(_WIN32)
// The v0.x runtime's GetUserFolder() on Windows.
fs::path DocumentsFolder() {
  fs::path result;
  PWSTR path = nullptr;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, KF_FLAG_DEFAULT, nullptr, &path)) && path)
    result = fs::path(path);
  CoTaskMemFree(path);
  return result;
}
#endif

}  // namespace

DesktopPlatform CurrentDesktopPlatform() {
#if defined(_WIN32)
  return DesktopPlatform::kWindows;
#elif defined(__APPLE__)
  return DesktopPlatform::kMacOS;
#else
  return DesktopPlatform::kLinux;
#endif
}

UserDataEnvironment CurrentUserDataEnvironment() {
#if defined(_WIN32)
  // Windows: %LOCALAPPDATA%\project8native (the per-user, non-roaming data folder). XDG_DATA_HOME still wins when it names an
  // absolute Windows folder, so a tester can point the launcher somewhere else; HOME is not consulted (Wine passes the Unix one through,
  // and a drive-less path is not absolute here anyway).
  const std::string xdg = EnvOrEmpty("XDG_DATA_HOME");
  return {Absolute(xdg) ? xdg : EnvOrEmpty("LOCALAPPDATA"), std::string(), DocumentsFolder()};
#else
  return {EnvOrEmpty("XDG_DATA_HOME"), EnvOrEmpty("HOME")};
#endif
}

fs::path DesktopGameRoot(const fs::path& root, const UserDataEnvironment& environment,
                         DesktopPlatform platform, const std::string& install_root_override) {
  const fs::path own = root / "game";
  std::error_code ec;
  if (platform != DesktopPlatform::kLinux || fs::is_regular_file(own / "default.xex", ec))
    return own;
  fs::path install_root;
  if (Absolute(install_root_override))
    install_root = install_root_override;
  else if (Absolute(environment.home))
    install_root = fs::path(environment.home) / ".local" / "opt" / "thps-p8";
  if (install_root.empty()) return own;
  const fs::path shared = install_root.lexically_normal() / "game";
  return fs::is_regular_file(shared / "default.xex", ec) ? shared : own;
}

UserDataRoot ResolveDesktopUserDataRoot(const UserDataEnvironment& environment) {
  return ResolveDesktopUserDataRootFor(environment, CurrentDesktopPlatform());
}

UserDataRoot ResolveDesktopUserDataRootFor(const UserDataEnvironment& environment,
                                           DesktopPlatform platform) {
  UserDataRoot result;
  const auto normal = [](fs::path path) {
    path = path.lexically_normal();
    if (path.filename().empty()) path = path.parent_path();
    return path;
  };
  fs::path data;
  if (Absolute(environment.xdg_data_home)) {
    data = fs::path(environment.xdg_data_home);
  } else if (Absolute(environment.home)) {
    // macOS: ~/Library/Application Support, the platform's place for
    // per-user application data. An explicit absolute XDG_DATA_HOME still wins (above), as on Linux.
    data = platform == DesktopPlatform::kMacOS
               ? fs::path(environment.home) / "Library" / "Application Support"
               : fs::path(environment.home) / ".local" / "share";
  } else {
    result.error =
        "Project 8 Native cannot tell where to keep your saves: neither XDG_DATA_HOME nor "
        "HOME names an absolute folder.";
    return result;
  }
  data = normal(data);
  result.root = data / std::string(kUserDataDirName);

  // Where the v0.x runtime (ReXGlue GetUserFolder()/thps_p8) wrote.
  std::vector<fs::path> candidates;
  const auto add = [&](const fs::path& path) {
    for (const fs::path& seen : candidates)
      if (seen == path) return;
    candidates.push_back(path);
  };
  const std::string legacy(kLegacyRuntimeDirName);
  if (platform == DesktopPlatform::kWindows && !environment.documents.empty() &&
      environment.documents.is_absolute()) {
    add(normal(environment.documents) / legacy);
  } else if (platform == DesktopPlatform::kMacOS) {
    // The POSIX user folder, not Application Support.
    if (Absolute(environment.xdg_data_home))
      add(normal(fs::path(environment.xdg_data_home)) / legacy);
    else if (Absolute(environment.home))
      add(normal(fs::path(environment.home) / ".local" / "share") / legacy);
  }
  add(data / legacy);
  result.legacy_runtime_roots = candidates;
  result.legacy_runtime_root = candidates.front();
  result.ok = true;
  return result;
}

fs::path SelectLegacyRuntimeRoot(const std::vector<fs::path>& candidates, const fs::path& root) {
  for (const fs::path& candidate : candidates)
    if (!SameDirectory(candidate, root) &&
        HasEntryOtherThan(candidate, {"cache", "config", "logs"}))
      return candidate;
  return candidates.empty() ? fs::path() : candidates.front();
}

bool EnsureUserDataRootWritable(const fs::path& root, std::string* error) {
  const auto fail = [&](const std::string& why) {
    *error = "Project 8 Native cannot write to its save folder " + root.string() + " (" + why +
             "). Make that folder writable, or set XDG_DATA_HOME to a folder you can write to.";
    return false;
  };
  std::error_code ec;
  fs::create_directories(root, ec);
  if (ec) return fail(ec.message());
  if (!fs::is_directory(root, ec)) return fail("it is not a folder");
  const fs::path probe = root / (".write-probe-" + std::to_string(std::rand()));
  {
    std::ofstream out(probe, std::ios::binary | std::ios::trunc);
    out << "x";
    out.flush();
    if (!out) return fail("a test file could not be created");
  }
  fs::remove(probe, ec);  // our own probe file, never player data
  return true;
}

DesktopAdoptionResult AdoptDesktopUserData(const ResolvedProfilePaths& paths,
                                           const DesktopAdoptionRequest& request) {
  DesktopAdoptionResult result;
  const fs::path& root = request.root;
  const fs::path marker = root / std::string(kDesktopAdoptionMarker);
  std::error_code ec;
  fs::create_directories(root, ec);
  if (ec) {
    result.error = "cannot create " + root.string();
    return result;
  }
  if (fs::exists(fs::symlink_status(marker, ec))) {
    result.ok = true;  // closed: the XDG copy is the only authority from here on
    return result;
  }

  // What each source holds, decided before anything is written.
  const fs::path install_userdata = request.portable_dir / std::string(kInstallUserdataDirName);
  const bool have_userdata =
      IsRealDirectory(install_userdata) && !SameDirectory(install_userdata, root) &&
      !fs::exists(fs::symlink_status(root / std::string(kInstallUserdataMarker), ec)) &&
      HasEntryOtherThan(install_userdata, {});
  const bool have_config =
      HasEntryOtherThan(request.portable_dir / "config", {"install.toml"});
  const bool have_portable_saves = HasEntryOtherThan(request.portable_dir / "saves", {});
  const bool have_legacy =
      !SameDirectory(request.legacy_runtime_root, root) &&
      HasEntryOtherThan(request.legacy_runtime_root, {"cache", "config", "logs"});
  const bool legacy_has_saves = IsRealDirectory(request.legacy_runtime_root / "saves");

  // 1. A root-shaped pre-XDG layout: merge, existing files win.
  if (have_userdata) {
    if (!MergeCopy(install_userdata, root, &result.error)) return result;
    std::string error;
    if (!WriteMarker(root / std::string(kInstallUserdataMarker),
                     "copied from " + install_userdata.string() + "\n", &error)) {
      result.error = error;
      return result;
    }
    result.from.push_back(install_userdata);
    result.adopted = true;
  }

  // 2 and 3: into profiles/default, only when XDG does not already hold its own
  // default profile (data AdoptPortableDefaultProfile never wrote).
  const fs::path profile = paths.profile_root();
  const bool profile_has_own_data =
      HasEntryOtherThan(profile, {".thp8-default-profile"}) &&
      !fs::exists(fs::symlink_status(profile / ".thp8-default-profile", ec));
  const bool want_profile_sources = have_config || have_portable_saves || have_legacy;
  if (want_profile_sources && !profile_has_own_data) {
    DefaultProfileMigrationSources sources;
    sources.launcher_root = request.portable_dir;
    if (have_legacy) sources.user_data_root = request.legacy_runtime_root;
    if (have_portable_saves && !(have_legacy && legacy_has_saves))
      sources.portable_saves_root = request.portable_dir / "saves";
    const ProfileMigrationResult migrated = AdoptPortableDefaultProfile(paths, sources);
    if (!migrated.ok) {
      result.error = "your earlier saves could not be copied: " + migrated.error;
      return result;
    }
    if (migrated.adopted) {
      if (have_config || !sources.portable_saves_root.empty())
        result.from.push_back(request.portable_dir);
      if (have_legacy) result.from.push_back(request.legacy_runtime_root);
      result.adopted = result.adopted || !result.from.empty();
    }
  }

  std::string body = "desktop_user_data_adoption = 1\n";
  for (const fs::path& from : result.from) body += "copied_from = \"" + from.string() + "\"\n";
  if (want_profile_sources && profile_has_own_data)
    body += "note = \"profiles/default already held data; xdg wins\"\n";
  if (!WriteMarker(marker, body, &result.error)) return result;
  result.ok = true;
  return result;
}

std::string AdoptionNoticeSources(const std::vector<fs::path>& from) {
  std::string joined;
  for (const fs::path& path : from) {
    if (!joined.empty()) joined += ", ";
    joined += path.string();
  }
  return joined;
}

}  // namespace thps
