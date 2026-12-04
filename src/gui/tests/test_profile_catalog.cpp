#include "../src/profile_catalog.h"

#include <atomic>
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <thread>
#include <vector>
#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace {
int failures = 0;
void Check(bool value, const char* message) {
  if (!value) { std::fprintf(stderr, "FAIL: %s\n", message); ++failures; }
}
struct TempDirectory {
  std::filesystem::path path;
  TempDirectory() {
    static std::atomic<unsigned> sequence = 0;
    path = std::filesystem::temp_directory_path() /
           ("thp8-profile-catalog-test-" + std::to_string(++sequence));
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
    std::filesystem::create_directories(path);
  }
  ~TempDirectory() { std::error_code ec; std::filesystem::remove_all(path, ec); }
};
void Marker(const std::filesystem::path& directory, std::string bytes = "thp8_profile = 1\n") {
  std::filesystem::create_directories(directory);
  std::ofstream(directory / ".thp8-profile", std::ios::binary) << bytes;
}
}  // namespace

int main() {
  TempDirectory temp;
  Marker(temp.path / "default");
  Marker(temp.path / "Profile 2");
  Marker(temp.path / "profile 1");
  Marker(temp.path / "bad:name");
  Marker(temp.path / ".hidden");
  Marker(temp.path / "stale", "thp8_profile = 99\n");
  std::filesystem::create_directories(temp.path / "legacy-corrupt");
  std::ofstream(temp.path / "legacy-corrupt/.thp8-default-profile") <<
      "thp8_default_profile_migration = 99\nsource = \"wrong\"\n";
  std::filesystem::create_directory_symlink(temp.path / "Profile 2", temp.path / "linked");
  std::ofstream(temp.path / "fifo-shaped-ordinary-file").put('\n');
#ifndef _WIN32
  ::mkfifo((temp.path / "named-pipe").c_str(), 0600);
#endif
  const auto catalog = thps::EnumerateProfiles(temp.path, "default");
  Check(catalog.ok() && catalog.entries.size() == 3,
        "catalog rejects files, FIFOs, symlinks, and unanchored/unsafe directories");
  Check(catalog.entries[0].name == "default" && catalog.entries[0].active &&
            catalog.entries[1].name == "profile 1" &&
            catalog.entries[2].name == "Profile 2",
        "catalog sorts deterministically and marks the active profile");

  Marker(temp.path / "Case");
  Marker(temp.path / "case");
  Check(!thps::EnumerateProfiles(temp.path, "default").ok(),
        "case-fold ambiguous profile names fail closed");
  std::filesystem::remove_all(temp.path / "Case");
  std::filesystem::remove_all(temp.path / "case");

  TempDirectory legacy;
  Marker(legacy.path / "Current");
  std::filesystem::create_directories(legacy.path / "default");
  const auto legacy_marker = legacy.path / "default/.thp8-default-profile";
  std::ofstream(legacy_marker) <<
      "thp8_default_profile_migration = 2\n"
      "source = \"launcher-and-rexglue-default\"\n";
  Check(thps::EnumerateProfiles(legacy.path, "Current").entries.size() == 2,
        "strict current migration receipt anchors only canonical default");
  std::ofstream(legacy_marker, std::ios::trunc) <<
      "thp8_default_profile_migration = 99\n"
      "source = \"launcher-and-rexglue-default\"\n";
  Check(thps::EnumerateProfiles(legacy.path, "Current").entries.size() == 1,
        "unknown migration receipt version does not anchor default");
  std::ofstream(legacy_marker, std::ios::trunc) << "corrupt\n";
  Check(thps::EnumerateProfiles(legacy.path, "Current").entries.size() == 1,
        "corrupt migration receipt does not anchor default");
  std::ofstream(legacy_marker, std::ios::binary | std::ios::trunc) <<
      std::string(1024 * 1024 + 1, 'x');
  Check(thps::EnumerateProfiles(legacy.path, "Current").entries.size() == 1,
        "oversized migration receipt is rejected without being read");
  std::filesystem::create_directories(legacy.path / "NotDefault");
  std::ofstream(legacy.path / "NotDefault/.thp8-default-profile") <<
      "thp8_default_profile_migration = 2\n"
      "source = \"launcher-and-rexglue-default\"\n";
  Check(thps::EnumerateProfiles(legacy.path, "Current").entries.size() == 1,
        "legacy receipt cannot anchor a non-default destination");

  std::vector<thps::ProfileCreateResult> creates(8);
  std::vector<std::thread> threads;
  for (auto& result : creates)
    threads.emplace_back([&result, &temp] { result = thps::CreateNextProfile(temp.path); });
  for (auto& thread : threads) thread.join();
  std::vector<std::string> names;
  for (const auto& result : creates) {
    Check(result.ok(), "concurrent profile creation succeeds");
    names.push_back(result.name);
    std::ifstream marker(temp.path / result.name / ".thp8-profile");
    std::string bytes((std::istreambuf_iterator<char>(marker)), {});
    Check(bytes == "thp8_profile = 1\n", "created profile has exact versioned marker");
  }
  std::sort(names.begin(), names.end());
  Check(std::adjacent_find(names.begin(), names.end()) == names.end(),
        "concurrent creation never replaces or shares a directory");
  Check(std::filesystem::is_directory(temp.path / "Profile 2"),
        "pre-existing profile contents remain untouched");

  Check(!thps::IsSafeCatalogProfileLeaf("../escape") &&
            !thps::IsSafeCatalogProfileLeaf("CON") &&
            !thps::IsSafeCatalogProfileLeaf("tmp") &&
            !thps::IsSafeCatalogProfileLeaf("name.tmp") &&
            !thps::IsSafeCatalogProfileLeaf(std::string(97, 'x')),
        "traversal, devices, internal/temp, and overlong leaves are rejected");
  return failures == 0 ? 0 : 1;
}
