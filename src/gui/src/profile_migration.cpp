#include "profile_migration.h"

#include <array>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <map>
#include <set>
#include <random>
#include <sstream>
#include <string_view>
#include <system_error>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

namespace thps {
namespace {

namespace fs = std::filesystem;

constexpr std::string_view kMarkerName = ".thp8-default-profile";

ProfileMigrationResult Failure(std::string message) {
  return {.ok = false, .adopted = false, .error = std::move(message)};
}

bool IsInstallMetadata(const fs::path& relative) {
  return relative.generic_string() == "config/install.toml";
}

bool ReadBytes(const fs::path& path, std::string* bytes) {
  std::ifstream input(path, std::ios::binary);
  if (!input) return false;
  bytes->assign(std::istreambuf_iterator<char>(input),
                std::istreambuf_iterator<char>());
  return input.good() || input.eof();
}

std::uint32_t RotateRight(std::uint32_t value, unsigned count) {
  return (value >> count) | (value << (32 - count));
}

std::string Sha256(std::string_view input) {
  constexpr std::array<std::uint32_t, 64> constants = {
      0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b,
      0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
      0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7,
      0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
      0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152,
      0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
      0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
      0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
      0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819,
      0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
      0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
      0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
      0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
  std::array<std::uint32_t, 8> hash = {
      0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
      0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  std::vector<std::uint8_t> message(input.begin(), input.end());
  const std::uint64_t bit_count = static_cast<std::uint64_t>(message.size()) * 8;
  message.push_back(0x80);
  while ((message.size() % 64) != 56) message.push_back(0);
  for (int shift = 56; shift >= 0; shift -= 8) {
    message.push_back(static_cast<std::uint8_t>(bit_count >> shift));
  }
  for (std::size_t offset = 0; offset < message.size(); offset += 64) {
    std::array<std::uint32_t, 64> words{};
    for (std::size_t i = 0; i < 16; ++i) {
      const std::size_t at = offset + i * 4;
      words[i] = (static_cast<std::uint32_t>(message[at]) << 24) |
                 (static_cast<std::uint32_t>(message[at + 1]) << 16) |
                 (static_cast<std::uint32_t>(message[at + 2]) << 8) |
                 message[at + 3];
    }
    for (std::size_t i = 16; i < words.size(); ++i) {
      const std::uint32_t s0 = RotateRight(words[i - 15], 7) ^
                               RotateRight(words[i - 15], 18) ^
                               (words[i - 15] >> 3);
      const std::uint32_t s1 = RotateRight(words[i - 2], 17) ^
                               RotateRight(words[i - 2], 19) ^
                               (words[i - 2] >> 10);
      words[i] = words[i - 16] + s0 + words[i - 7] + s1;
    }
    auto [a, b, c, d, e, f, g, h] = hash;
    for (std::size_t i = 0; i < words.size(); ++i) {
      const std::uint32_t sum1 = RotateRight(e, 6) ^ RotateRight(e, 11) ^
                                 RotateRight(e, 25);
      const std::uint32_t choice = (e & f) ^ (~e & g);
      const std::uint32_t temp1 = h + sum1 + choice + constants[i] + words[i];
      const std::uint32_t sum0 = RotateRight(a, 2) ^ RotateRight(a, 13) ^
                                 RotateRight(a, 22);
      const std::uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
      const std::uint32_t temp2 = sum0 + majority;
      h = g; g = f; f = e; e = d + temp1;
      d = c; c = b; b = a; a = temp1 + temp2;
    }
    hash[0] += a; hash[1] += b; hash[2] += c; hash[3] += d;
    hash[4] += e; hash[5] += f; hash[6] += g; hash[7] += h;
  }
  std::ostringstream output;
  output << std::hex << std::setfill('0');
  for (const std::uint32_t word : hash) output << std::setw(8) << word;
  return output.str();
}

struct SourceEntry {
  fs::path source;
  fs::path relative;
  bool directory = false;
};

using SourceManifest = std::vector<SourceEntry>;

bool IsRuntimeExcluded(std::string_view name) {
  return name == "cache" || name == "config" || name == "logs" ||
         name.starts_with(".thp8-");
}

bool AddTree(const fs::path& source, const fs::path& destination_prefix,
             bool skip_install_metadata, SourceManifest* manifest,
             std::map<std::string, fs::path>* owners, std::string* error) {
  std::error_code ec;
  const fs::file_status root_status = fs::symlink_status(source, ec);
  if (ec && root_status.type() != fs::file_type::not_found) {
    *error = "cannot inspect " + source.string();
    return false;
  }
  if (root_status.type() == fs::file_type::not_found) return true;
  if (!fs::is_directory(root_status) && !fs::is_regular_file(root_status)) {
    *error = "unsafe migration source root at " + source.string();
    return false;
  }
  if (fs::is_regular_file(root_status)) {
    const std::string key = destination_prefix.generic_string();
    if (const auto [owner, inserted] = owners->emplace(key, source); !inserted) {
      *error = "migration sources collide at " + key;
      return false;
    }
    manifest->push_back({source, destination_prefix, false});
    return true;
  }
  const std::string root_key = destination_prefix.generic_string();
  if (const auto [owner, inserted] = owners->emplace(root_key, source); !inserted) {
    *error = "migration sources collide at " + root_key;
    return false;
  }
  manifest->push_back({source, destination_prefix, true});
  fs::recursive_directory_iterator it(source, fs::directory_options::none, ec), end;
  while (!ec && it != end) {
    const fs::file_status status = it->symlink_status(ec);
    const fs::path within = fs::relative(it->path(), source, ec);
    const fs::path relative = destination_prefix / within;
    if (ec) break;
    if (!fs::is_directory(status) && !fs::is_regular_file(status)) {
      *error = "unsafe migration source entry at " + it->path().string();
      return false;
    }
    if (it->path().filename() == kMarkerName) {
      *error = "reserved migration marker in source profile";
      return false;
    }
    if (!(skip_install_metadata && IsInstallMetadata(relative))) {
      const std::string key = relative.generic_string();
      if (const auto [owner, inserted] = owners->emplace(key, it->path()); !inserted) {
        *error = "migration sources collide at " + key;
        return false;
      }
      manifest->push_back({it->path(), relative, fs::is_directory(status)});
    }
    it.increment(ec);
  }
  if (ec) {
    *error = "cannot enumerate " + source.string();
    return false;
  }
  return true;
}

bool BuildManifest(const ResolvedProfilePaths& paths,
                   const DefaultProfileMigrationSources& sources,
                   SourceManifest* manifest, std::string* error) {
  manifest->clear();
  std::map<std::string, fs::path> owners;
  const fs::path launcher_root = sources.launcher_root.empty()
                                     ? paths.program_root()
                                     : sources.launcher_root;
  if (!AddTree(launcher_root / "config", "config", true, manifest, &owners,
               error)) {
    return false;
  }
  if (!sources.portable_saves_root.empty() &&
      !AddTree(sources.portable_saves_root, "saves", false, manifest, &owners,
               error)) {
    return false;
  }
  if (!sources.user_data_root.empty()) {
    std::error_code ec;
    const fs::file_status root_status =
        fs::symlink_status(sources.user_data_root, ec);
    if (ec && root_status.type() != fs::file_type::not_found) {
      *error = "cannot inspect " + sources.user_data_root.string();
      return false;
    }
    if (root_status.type() != fs::file_type::not_found) {
      if (!fs::is_directory(root_status)) {
        *error = "unsafe migration source root at " +
                 sources.user_data_root.string();
        return false;
      }
      fs::directory_iterator it(sources.user_data_root,
                                fs::directory_options::none, ec), end;
      while (!ec && it != end) {
        const std::string name = it->path().filename().string();
        if (!IsRuntimeExcluded(name) &&
            !AddTree(it->path(), it->path().filename(), false, manifest,
                     &owners, error)) {
          return false;
        }
        it.increment(ec);
      }
      if (ec) {
        *error = "cannot enumerate " + sources.user_data_root.string();
        return false;
      }
    }
  }
  std::sort(manifest->begin(), manifest->end(),
            [](const SourceEntry& left, const SourceEntry& right) {
              return left.relative.generic_string() < right.relative.generic_string();
            });
  return true;
}

bool BuildMarker(const SourceManifest& manifest, unsigned version,
                 std::string_view source_name, std::string* marker,
                 std::string* error) {
  std::ostringstream output;
  output << "thp8_default_profile_migration = "
         << version << '\n' << "source = \"" << source_name << "\"\n";
  for (const SourceEntry& entry : manifest) {
    if (entry.directory) continue;
    std::string bytes;
    if (!ReadBytes(entry.source, &bytes)) {
      *error = "cannot read " + entry.source.string();
      return false;
    }
    const std::string path = entry.relative.generic_string();
    output << Sha256(bytes) << "  " << path.size() << ':' << path << '\n';
  }
  *marker = output.str();
  return true;
}

bool BuildSourceMarker(const SourceManifest& manifest, std::string* marker,
                       std::string* error) {
  return BuildMarker(manifest, kDefaultProfileMigrationVersion,
                     "launcher-and-rexglue-default", marker, error);
}

bool ParseReceipt(std::string_view bytes, unsigned version,
                  std::string_view source_name,
                  std::vector<fs::path>* listed_paths = nullptr) {
  std::istringstream input{std::string(bytes)};
  std::string line;
  if (!std::getline(input, line) ||
      line != "thp8_default_profile_migration = " +
                  std::to_string(version) ||
      !std::getline(input, line) ||
      line != "source = \"" + std::string(source_name) + "\"") {
    return false;
  }
  std::set<std::string> unique_paths;
  while (std::getline(input, line)) {
    if (line.empty()) return false;
    const std::size_t separator = line.find("  ");
    if (separator != 64 || line.size() <= separator + 2) return false;
    if (!std::all_of(line.begin(), line.begin() + 64, [](unsigned char ch) {
          return std::isxdigit(ch) != 0;
        })) {
      return false;
    }
    const std::string_view suffix(line.data() + separator + 2,
                                  line.size() - separator - 2);
    const std::size_t colon = suffix.find(':');
    if (colon == std::string_view::npos || colon == 0) return false;
    std::size_t declared_size = 0;
    const auto [end, error] = std::from_chars(
        suffix.data(), suffix.data() + colon, declared_size);
    if (error != std::errc{} || end != suffix.data() + colon) return false;
    const std::string path_text(suffix.substr(colon + 1));
    const fs::path path(path_text);
    if (path_text.size() != declared_size || path.empty() || path.is_absolute() ||
        path.lexically_normal() != path || path == kMarkerName ||
        !unique_paths.insert(path_text).second) {
      return false;
    }
    for (const fs::path& component : path) {
      if (component == ".." || component == ".") return false;
    }
    if (listed_paths) listed_paths->push_back(path);
  }
  return input.eof();
}

// A receipt a later version wrote: "thp8_default_profile_migration = N" with N above this
// build's version. That version owns the profile now; this one must not inspect, re-adopt or
// refuse it (players keep older versions beside newer ones, all on this one profile).
bool IsNewerClosedReceipt(std::string_view bytes) {
  constexpr std::string_view kHead = "thp8_default_profile_migration = ";
  if (bytes.substr(0, kHead.size()) != kHead) return false;
  const std::string_view rest = bytes.substr(kHead.size());
  const std::size_t end = rest.find('\n');
  if (end == std::string_view::npos || end == 0) return false;
  unsigned version = 0;
  const auto [ptr, error] = std::from_chars(rest.data(), rest.data() + end, version);
  return error == std::errc{} && ptr == rest.data() + end &&
         version > kDefaultProfileMigrationVersion;
}

bool ValidateV1ReceiptAgainstDestination(const fs::path& destination,
                                         std::string_view marker) {
  std::vector<fs::path> paths;
  if (!ParseReceipt(marker, 1, "portable-default", &paths)) return false;
  for (const fs::path& relative : paths) {
    const auto first = relative.begin();
    if (first == relative.end() || (*first != "config" && *first != "saves")) {
      return false;
    }
    std::error_code ec;
    if (!fs::is_regular_file(fs::symlink_status(destination / relative, ec)) || ec) {
      return false;
    }
  }
  return true;
}

bool WriteBytes(const fs::path& path, std::string_view bytes,
                std::string* error) {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output) {
    *error = "cannot create " + path.string();
    return false;
  }
  output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  output.flush();
  if (!output) {
    *error = "cannot write " + path.string();
    return false;
  }
#ifndef _WIN32
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0 || ::fsync(fd) != 0) {
    if (fd >= 0) ::close(fd);
    *error = "cannot make " + path.string() + " durable";
    return false;
  }
  ::close(fd);
#endif
  return true;
}

bool SyncDirectory(const fs::path& path, std::string* error) {
#ifndef _WIN32
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY);
  if (fd < 0 || ::fsync(fd) != 0) {
    if (fd >= 0) ::close(fd);
    *error = "cannot make directory " + path.string() + " durable";
    return false;
  }
  ::close(fd);
#else
  (void)path;
  (void)error;
#endif
  return true;
}

bool SyncTreeDirectories(const fs::path& root, std::string* error) {
  std::vector<fs::path> directories{root};
  std::error_code ec;
  fs::recursive_directory_iterator it(root, fs::directory_options::none, ec), end;
  while (!ec && it != end) {
    if (fs::is_directory(it->symlink_status(ec))) directories.push_back(it->path());
    it.increment(ec);
  }
  if (ec) {
    *error = "cannot enumerate staged profile directories";
    return false;
  }
  std::sort(directories.begin(), directories.end(),
            [](const fs::path& left, const fs::path& right) {
              return std::distance(left.begin(), left.end()) >
                     std::distance(right.begin(), right.end());
            });
  for (const fs::path& directory : directories) {
    if (!SyncDirectory(directory, error)) return false;
  }
  return true;
}

bool InspectTree(const fs::path& root, bool allow_marker,
                 std::string* error) {
  std::error_code ec;
  const fs::file_status root_status = fs::symlink_status(root, ec);
  if (ec && root_status.type() != fs::file_type::not_found) {
    *error = "cannot inspect " + root.string();
    return false;
  }
  if (root_status.type() == fs::file_type::not_found) return true;
  if (!fs::is_directory(root_status)) {
    *error = "unsafe profile path type at " + root.string();
    return false;
  }
  fs::recursive_directory_iterator it(
      root, fs::directory_options::none, ec), end;
  if (ec) {
    *error = "cannot enumerate " + root.string();
    return false;
  }
  while (it != end) {
    const fs::path path = it->path();
    const fs::file_status status = it->symlink_status(ec);
    if (ec || (!fs::is_directory(status) && !fs::is_regular_file(status))) {
      *error = "unsafe profile entry at " + path.string();
      return false;
    }
    if (!allow_marker && path.filename() == kMarkerName) {
      *error = "reserved migration marker in source profile";
      return false;
    }
    it.increment(ec);
    if (ec) {
      *error = "cannot enumerate " + root.string();
      return false;
    }
  }
  return true;
}

bool CopyTree(const SourceManifest& manifest, const fs::path& destination,
              std::string* error) {
  for (const SourceEntry& entry : manifest) {
    std::error_code ec;
      const fs::file_status status = fs::symlink_status(entry.source, ec);
      if (ec || (entry.directory ? !fs::is_directory(status)
                                 : !fs::is_regular_file(status))) {
        *error = "migration source changed at " + entry.source.string();
        return false;
      }
      const fs::path target = destination / entry.relative;
      if (entry.directory) {
        fs::create_directories(target, ec);
      } else {
        fs::create_directories(target.parent_path(), ec);
        if (!ec) fs::copy_file(entry.source, target, fs::copy_options::none, ec);
        if (!ec) {
          std::string source_bytes;
          std::string target_bytes;
          if (!ReadBytes(entry.source, &source_bytes) ||
              !ReadBytes(target, &target_bytes) || source_bytes != target_bytes) {
            *error = "copied profile bytes did not verify at " +
                     entry.relative.string();
            return false;
          }
#ifndef _WIN32
          const int fd = ::open(target.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
          if (fd < 0 || ::fsync(fd) != 0) {
            if (fd >= 0) ::close(fd);
            *error = "cannot make copied profile file durable at " +
                     entry.relative.string();
            return false;
          }
          ::close(fd);
#endif
        }
      }
      if (ec) {
        *error = "cannot copy profile entry " + entry.relative.string();
        return false;
      }
  }
  return true;
}

bool MergeTree(const SourceManifest& manifest, const fs::path& destination,
               std::string* error) {
  for (const SourceEntry& entry : manifest) {
    const fs::path target = destination / entry.relative;
    std::error_code ec;
    const fs::file_status status = fs::symlink_status(target, ec);
    if (status.type() == fs::file_type::not_found) {
      SourceManifest one{entry};
      if (!CopyTree(one, destination, error)) return false;
      continue;
    }
    if (ec || entry.directory != fs::is_directory(status) ||
        (!entry.directory && !fs::is_regular_file(status))) {
      *error = "V1 profile conflicts with current source at " +
               entry.relative.string();
      return false;
    }
    if (!entry.directory) {
      std::string source_bytes, target_bytes;
      if (!ReadBytes(entry.source, &source_bytes) ||
          !ReadBytes(target, &target_bytes) || source_bytes != target_bytes) {
        *error = "V1 profile conflicts with current source at " +
                 entry.relative.string();
        return false;
      }
    }
  }
  return true;
}

// Copy-only, existing entries win: a type clash (file vs directory) refuses before anything is written.
bool MergeMissing(const SourceManifest& manifest, const fs::path& destination,
                  std::string* error) {
  SourceManifest missing;
  for (const SourceEntry& entry : manifest) {
    std::error_code ec;
    const fs::file_status status = fs::symlink_status(destination / entry.relative, ec);
    if (status.type() == fs::file_type::not_found) {
      missing.push_back(entry);
      continue;
    }
    if (ec || entry.directory != fs::is_directory(status) ||
        (!entry.directory && !fs::is_regular_file(status))) {
      *error = "existing default profile conflicts with portable profile state at " +
               entry.relative.string();
      return false;
    }
  }
  return CopyTree(missing, destination, error) && SyncTreeDirectories(destination, error);
}

bool TreesEqual(const SourceManifest& manifest, const fs::path& destination,
                std::string* error) {
  const fs::path scratch = destination.parent_path() /
      (".thp8-compare-" + std::to_string(
          std::chrono::steady_clock::now().time_since_epoch().count()));
  std::error_code ec;
  fs::create_directory(scratch, ec);
  if (ec || !CopyTree(manifest, scratch, error)) {
    fs::remove_all(scratch, ec);
    return false;
  }

  auto collect = [](const fs::path& root, bool ignore_marker,
                    std::error_code* out_ec) {
    std::vector<std::pair<std::string, std::string>> entries;
    fs::recursive_directory_iterator it(root, fs::directory_options::none, *out_ec), end;
    while (!*out_ec && it != end) {
      const fs::path relative = fs::relative(it->path(), root, *out_ec);
      if (*out_ec) break;
      if (!(ignore_marker && relative == kMarkerName)) {
        const fs::file_status status = it->symlink_status(*out_ec);
        if (*out_ec) break;
        if (fs::is_directory(status)) {
          entries.emplace_back(relative.generic_string() + "/", std::string());
        } else if (fs::is_regular_file(status)) {
          std::string bytes;
          if (!ReadBytes(it->path(), &bytes)) {
            *out_ec = std::make_error_code(std::errc::io_error);
            break;
          }
          entries.emplace_back(relative.generic_string(), std::move(bytes));
        }
      }
      it.increment(*out_ec);
    }
    std::sort(entries.begin(), entries.end());
    return entries;
  };

  std::error_code left_ec;
  std::error_code right_ec;
  const auto left = collect(scratch, false, &left_ec);
  const auto right = collect(destination, true, &right_ec);
  fs::remove_all(scratch, ec);
  if (left_ec || right_ec) {
    *error = "cannot compare portable and explicit default profiles";
    return false;
  }
  if (left != right) {
    *error = "explicit default profile conflicts with portable profile state";
    return false;
  }
  return true;
}

fs::path UniqueStagingPath(const fs::path& parent) {
  std::random_device random;
  for (int attempt = 0; attempt < 32; ++attempt) {
    const fs::path candidate = parent /
        (".thp8-default-staging-" + std::to_string(random()) + "-" +
         std::to_string(attempt));
    std::error_code ec;
    const fs::file_status status = fs::symlink_status(candidate, ec);
    if (status.type() == fs::file_type::not_found) return candidate;
  }
  return {};
}

bool UpgradeV1(const fs::path& destination, const fs::path& parent,
               const SourceManifest& current_manifest,
               std::string_view current_marker, std::string* error) {
  const fs::path staging = UniqueStagingPath(parent);
  if (staging.empty()) {
    *error = "cannot allocate V1 migration staging path";
    return false;
  }
  std::error_code ec;
  fs::copy(destination, staging,
           fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
  if (ec) {
    fs::remove_all(staging, ec);
    *error = "cannot stage V1 default profile";
    return false;
  }
  fs::remove(staging / kMarkerName, ec);
  SourceManifest runtime_only;
  std::copy_if(current_manifest.begin(), current_manifest.end(),
               std::back_inserter(runtime_only), [](const SourceEntry& entry) {
                 const auto first = entry.relative.begin();
                 return first == entry.relative.end() || *first != "config";
               });
  if (ec || !MergeTree(runtime_only, staging, error) ||
      !WriteBytes(staging / kMarkerName, current_marker, error) ||
      !SyncTreeDirectories(staging, error)) {
    fs::remove_all(staging, ec);
    if (error->empty()) *error = "cannot prepare V1 default-profile upgrade";
    return false;
  }
  const fs::path backup = parent /
      (".thp8-v1-backup-" + std::to_string(
          std::chrono::steady_clock::now().time_since_epoch().count()));
  fs::rename(destination, backup, ec);
  if (ec) {
    fs::remove_all(staging, ec);
    *error = "cannot reserve V1 default profile for upgrade";
    return false;
  }
  fs::rename(staging, destination, ec);
  if (ec) {
    std::error_code rollback_ec;
    fs::rename(backup, destination, rollback_ec);
    fs::remove_all(staging, rollback_ec);
    *error = rollback_ec ? "V1 upgrade publication and rollback failed"
                         : "cannot publish V1 default-profile upgrade";
    return false;
  }
  if (!SyncDirectory(parent, error)) return false;
  fs::remove_all(backup, ec);
  if (ec || !SyncDirectory(parent, error)) {
    *error = "V1 upgrade succeeded but backup cleanup was not durable";
    return false;
  }
  return true;
}

bool IsEmptyDirectory(const fs::path& path, bool* empty, std::string* error) {
  std::error_code ec;
  fs::directory_iterator it(path, fs::directory_options::none, ec), end;
  if (ec) {
    *error = "cannot enumerate " + path.string();
    return false;
  }
  *empty = it == end;
  return true;
}

bool IsPathPrefix(const fs::path& prefix, const fs::path& path) {
  auto prefix_it = prefix.begin();
  auto path_it = path.begin();
  while (prefix_it != prefix.end() && path_it != path.end()) {
    if (*prefix_it != *path_it) return false;
    ++prefix_it;
    ++path_it;
  }
  return prefix_it == prefix.end();
}

bool ResolveForOverlap(const fs::path& path, fs::path* resolved,
                       std::string* error) {
  std::error_code ec;
  *resolved = fs::weakly_canonical(path, ec).lexically_normal();
  if (ec || !resolved->is_absolute()) {
    *error = "cannot safely resolve profile migration path " + path.string();
    return false;
  }
  return true;
}

bool ValidateNoOverlap(const ResolvedProfilePaths& paths,
                       const SourceManifest& manifest, std::string* error) {
  fs::path profiles_root;
  fs::path destination;
  if (!ResolveForOverlap(paths.profile_root().parent_path(), &profiles_root, error) ||
      !ResolveForOverlap(paths.profile_root(), &destination, error)) {
    return false;
  }
  for (const SourceEntry& entry : manifest) {
    fs::path source;
    if (!ResolveForOverlap(entry.source, &source, error)) {
      return false;
    }
    if (IsPathPrefix(source, profiles_root) ||
        IsPathPrefix(source, destination) ||
        IsPathPrefix(destination, source)) {
      *error = "explicit profiles root overlaps migration source " +
               entry.source.string();
      return false;
    }
  }
  return true;
}

bool ValidatePublishedWinner(const fs::path& destination,
                             std::string_view expected_marker,
                             std::string* error) {
  if (!InspectTree(destination, true, error)) return false;
  const fs::path marker = destination / kMarkerName;
  std::error_code ec;
  const fs::file_status status = fs::symlink_status(marker, ec);
  std::string bytes;
  if (ec || !fs::is_regular_file(status) || !ReadBytes(marker, &bytes) ||
      bytes != expected_marker) {
    *error = "concurrent default-profile publication did not match this source";
    return false;
  }
  return true;
}

}  // namespace

ProfileMigrationResult AdoptPortableDefaultProfile(
    const ResolvedProfilePaths& paths,
    const DefaultProfileMigrationSources& sources) {
  if (!paths.has_explicit_profile_root() ||
      paths.profile_name() != kDefaultProfileName) {
    return {.ok = true, .adopted = false, .error = {}};
  }

  const fs::path destination = paths.profile_root();
  const fs::path parent = destination.parent_path();
  std::string error;
  std::error_code ec;

  // A V2 receipt closes adoption permanently. The destination is now the sole
  // authority, so do not even inspect mutable legacy sources on later starts.
  // The receipt is read before the tree is inspected: what a version writes
  // into a closed profile later (any file type) is not this step's business,
  // and a later version's receipt closes it just the same.
  const fs::file_status early_destination_status =
      fs::symlink_status(destination, ec);
  if (early_destination_status.type() != fs::file_type::not_found) {
    if (ec) return Failure("cannot inspect explicit default profile");
    if (fs::is_directory(early_destination_status)) {
      const fs::path early_marker = destination / kMarkerName;
      const fs::file_status early_marker_status =
          fs::symlink_status(early_marker, ec);
      std::string early_marker_bytes;
      if (!ec && fs::is_regular_file(early_marker_status) &&
          ReadBytes(early_marker, &early_marker_bytes) &&
          (ParseReceipt(early_marker_bytes, kDefaultProfileMigrationVersion,
                        "launcher-and-rexglue-default") ||
           IsNewerClosedReceipt(early_marker_bytes))) {
        return {.ok = true, .adopted = false, .error = {}};
      }
      ec.clear();
    }
    if (!InspectTree(destination, true, &error)) return Failure(error);
  }
  ec.clear();
  SourceManifest manifest;
  if (!BuildManifest(paths, sources, &manifest, &error) ||
      !ValidateNoOverlap(paths, manifest, &error)) {
    return Failure(error);
  }
  fs::create_directories(parent, ec);
  if (ec) {
    return Failure("cannot create profiles root " + parent.string());
  }
  const fs::file_status parent_status = fs::symlink_status(parent, ec);
  if (ec || !fs::is_directory(parent_status)) {
    return Failure("unsafe profiles root " + parent.string());
  }
  std::string expected_marker;
  if (!BuildSourceMarker(manifest, &expected_marker, &error)) {
    return Failure(error);
  }

  const fs::path marker = destination / kMarkerName;
  const fs::file_status destination_status = fs::symlink_status(destination, ec);
  if (ec && destination_status.type() != fs::file_type::not_found) {
    return Failure("cannot inspect explicit default profile");
  }
  bool publish_new_directory = destination_status.type() == fs::file_type::not_found;
  if (destination_status.type() != fs::file_type::not_found) {
    if (!InspectTree(destination, true, &error)) return Failure(error);
    const fs::file_status marker_status = fs::symlink_status(marker, ec);
    if (ec && marker_status.type() != fs::file_type::not_found) {
      return Failure("cannot inspect default-profile migration marker");
    }
    if (marker_status.type() != fs::file_type::not_found) {
      std::string marker_bytes;
      if (!fs::is_regular_file(marker_status) || !ReadBytes(marker, &marker_bytes)) {
        return Failure("invalid default-profile migration marker");
      }
      if (ParseReceipt(marker_bytes, kDefaultProfileMigrationVersion,
                       "launcher-and-rexglue-default")) {
        return {.ok = true, .adopted = false, .error = {}};
      }
      if (ValidateV1ReceiptAgainstDestination(destination, marker_bytes)) {
        if (!UpgradeV1(destination, parent, manifest, expected_marker, &error)) {
          return Failure("cannot upgrade V1 default profile: " + error +
                         "; the existing profile and marker were preserved");
        }
        return {.ok = true, .adopted = true, .error = {}};
      }
      return Failure("invalid default-profile migration marker");
    }
    bool destination_empty = false;
    if (!IsEmptyDirectory(destination, &destination_empty, &error)) {
      return Failure(error);
    }
    if (destination_empty) {
      fs::remove(destination, ec);
      if (ec) return Failure("cannot prepare empty explicit default profile");
      publish_new_directory = true;
    }
  }

  if (!publish_new_directory) {
    if (!TreesEqual(manifest, destination, &error)) {
      if (!sources.merge_into_existing) return Failure(error);
      error.clear();
      if (!MergeMissing(manifest, destination, &error)) return Failure(error);
    }
    const fs::path marker_temp = destination /
        (".thp8-default-profile.tmp-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!WriteBytes(marker_temp, expected_marker, &error)) {
      fs::remove(marker_temp, ec);
      return Failure(error);
    }
    fs::rename(marker_temp, marker, ec);
    if (ec || !SyncDirectory(destination, &error)) {
      fs::remove(marker_temp, ec);
      return Failure(ec ? "cannot publish default-profile migration marker" : error);
    }
    return {.ok = true, .adopted = true, .error = {}};
  }

  const fs::path staging = UniqueStagingPath(parent);
  if (staging.empty()) return Failure("cannot allocate profile migration staging path");
  fs::create_directory(staging, ec);
  if (ec) return Failure("cannot create profile migration staging directory");
  std::string marker_after_copy;
  SourceManifest manifest_after_copy;
  if (!CopyTree(manifest, staging, &error) ||
      !BuildManifest(paths, sources, &manifest_after_copy, &error) ||
      !BuildSourceMarker(manifest_after_copy, &marker_after_copy, &error) ||
      marker_after_copy != expected_marker ||
      !WriteBytes(staging / kMarkerName, expected_marker, &error) ||
      !SyncTreeDirectories(staging, &error)) {
    fs::remove_all(staging, ec);
    if (error.empty()) error = "portable profile changed during migration";
    return Failure(error);
  }
  fs::rename(staging, destination, ec);
  if (ec) {
    fs::remove_all(staging, ec);
    if (ValidatePublishedWinner(destination, expected_marker, &error)) {
      return {.ok = true, .adopted = false, .error = {}};
    }
    return Failure(error);
  }
  if (!SyncDirectory(parent, &error)) {
    return Failure(error);
  }
  return {.ok = true, .adopted = true, .error = {}};
}

}  // namespace thps
