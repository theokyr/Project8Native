#include "thp8_seed_preflight.h"

#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
namespace {

int failures = 0;
void Check(bool value, const char* message) {
  if (!value) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    ++failures;
  }
}

struct Tree {
  fs::path root;
  Tree() {
    static unsigned sequence = 0;
    root = fs::temp_directory_path() /
           ("thp8-seed-preflight-" + std::to_string(++sequence));
    std::error_code ignored;
    fs::remove_all(root, ignored);
    fs::create_directories(root / "DATA/thp8/seed");
  }
  ~Tree() {
    std::error_code ignored;
    fs::remove_all(root, ignored);
  }
};

void CopyFixture(Tree& tree, const fs::path& fixture_root) {
  const auto& descriptor =
      thps::thp8_seed::DescriptorFor(thps::thp8_seed::Bundle::RecompUiSeed);
  for (const auto& file : descriptor.files) {
    fs::path source = fixture_root /
        (file.relative_path.ends_with("pak.xen") ? "recomp_ui_seed.pak"
                                                  : "recomp_ui_seed.pab");
    const fs::path destination = tree.root / descriptor.subtree / file.relative_path;
    fs::copy_file(source, destination);
    fs::permissions(destination, fs::perms::owner_read | fs::perms::owner_write |
                                     fs::perms::group_read | fs::perms::others_read);
  }
}

}  // namespace

int main(int argc, char** argv) {
  using namespace thps::thp8_seed;
  Check(argc == 2, "fixture root is supplied by CTest");
  if (argc != 2) return 1;
  const fs::path fixtures = argv[1];
  const auto& descriptor = DescriptorFor(Bundle::RecompUiSeed);
  Check(descriptor.stable_id == "recomp_ui_seed" &&
            descriptor.subtree == "DATA/thp8/seed" && descriptor.files.size() == 2 &&
            descriptor.source_sha256 ==
                "ece3675b2b79e93050150d3fbda67030e4de30349ffdd7776bc4816e1ac08fba" &&
            descriptor.manifest_sha256 ==
                "8b97f827ba59ace05ac3ba9fb8105cc9b9b810d87afb1cf60cb7ec1c29b090c6",
        "closed descriptor binds source, canonical manifest, subtree, and inventory");

  Tree clean;
  CopyFixture(clean, fixtures);
  const auto clean_result = Preflight(Bundle::RecompUiSeed, clean.root);
  if (!clean_result.accepted) {
    std::fprintf(stderr, "clean preflight diagnostic: %s (failure=%u)\n",
                 clean_result.diagnostic.c_str(),
                 static_cast<unsigned>(clean_result.failure));
  }
  Check(clean_result.accepted, "exact checked-in seed is admitted");

  Tree missing;
  CopyFixture(missing, fixtures);
  fs::remove(missing.root / "DATA/thp8/seed/recomp_ui_seed.pab.xen");
  Check(Preflight(Bundle::RecompUiSeed, missing.root).failure == Failure::Missing,
        "missing member rejects");

  Tree corrupt;
  CopyFixture(corrupt, fixtures);
  { std::fstream io(corrupt.root / "DATA/thp8/seed/recomp_ui_seed.pak.xen",
                    std::ios::binary | std::ios::in | std::ios::out);
    io.seekp(17); io.put('\xff'); }
  Check(Preflight(Bundle::RecompUiSeed, corrupt.root).failure == Failure::WrongHash,
        "same-size corruption rejects");

  Tree extra;
  CopyFixture(extra, fixtures);
  std::ofstream(extra.root / "DATA/thp8/seed/extra").put('x');
  Check(Preflight(Bundle::RecompUiSeed, extra.root).failure == Failure::UnexpectedEntry,
        "extra member rejects");

  Tree symlink;
  CopyFixture(symlink, fixtures);
  fs::remove(symlink.root / "DATA/thp8/seed/recomp_ui_seed.pab.xen");
  fs::create_symlink(fixtures / "recomp_ui_seed.pab",
                     symlink.root / "DATA/thp8/seed/recomp_ui_seed.pab.xen");
  Check(Preflight(Bundle::RecompUiSeed, symlink.root).failure == Failure::WrongType,
        "file symlink rejects");

#ifndef _WIN32
  Tree permission;
  CopyFixture(permission, fixtures);
  fs::permissions(permission.root / "DATA/thp8/seed/recomp_ui_seed.pak.xen",
                  fs::perms::owner_all, fs::perm_options::replace);
  Check(Preflight(Bundle::RecompUiSeed, permission.root).failure ==
            Failure::WrongPermissions,
        "wrong permission class rejects");
#endif

  Tree linked;
  CopyFixture(linked, fixtures);
  fs::create_hard_link(linked.root / "DATA/thp8/seed/recomp_ui_seed.pak.xen",
                       linked.root / "outside-link");
  Check(Preflight(Bundle::RecompUiSeed, linked.root).failure ==
            Failure::MultipleLinks,
        "hard-linked member rejects");

  Tree special;
  CopyFixture(special, fixtures);
  fs::remove(special.root / "DATA/thp8/seed/recomp_ui_seed.pab.xen");
  fs::create_directory(special.root / "DATA/thp8/seed/recomp_ui_seed.pab.xen");
  Check(Preflight(Bundle::RecompUiSeed, special.root).failure == Failure::WrongType,
        "special or non-regular member rejects");

  Tree directory_link;
  CopyFixture(directory_link, fixtures);
  fs::rename(directory_link.root / "DATA/thp8/seed", directory_link.root / "real-seed");
  fs::create_directory_symlink(directory_link.root / "real-seed",
                               directory_link.root / "DATA/thp8/seed");
  Check(Preflight(Bundle::RecompUiSeed, directory_link.root).failure ==
            Failure::WrongType,
        "directory symlink rejects");

  const auto forged = Preflight(static_cast<Bundle>(255), clean.root);
  Check(!forged.accepted, "unknown bundle enum rejects without selecting a path");
  return failures == 0 ? 0 : 1;
}
