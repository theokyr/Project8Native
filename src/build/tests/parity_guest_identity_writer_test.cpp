#include "parity_capture.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>

namespace {
namespace fs = std::filesystem;
using parity_capture::detail::GuestCaptureIdentity;
using parity_capture::detail::WriteGuestIdentityCapture;
unsigned checks = 0;

void Check(bool value, const char* message) {
  ++checks;
  if (!value) throw std::runtime_error(message);
}

std::string Read(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  Check(bool(file), "fixture file must be readable");
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

void WriteSentinel(const fs::path& path) {
  std::ofstream file(path, std::ios::binary);
  file << "existing artifact must survive\n";
  file.close();
  Check(bool(file), "fixture sentinel must be written");
}

std::set<std::string> Entries(const fs::path& directory) {
  std::set<std::string> entries;
  for (const auto& entry : fs::directory_iterator(directory))
    entries.insert(entry.path().filename().string());
  return entries;
}

rex::ui::RawImage Image() {
  rex::ui::RawImage image;
  image.width = 2;
  image.height = 2;
  image.stride = 12;
  // Row padding and X bytes differ from all RGB values. The final row has
  // no trailing padding, which the RawImage contract explicitly permits.
  image.data = {10, 20, 30, 1, 40, 50, 60, 2, 201, 202, 203, 204,
                70, 80, 90, 3, 100, 110, 120, 4};
  return image;
}

GuestCaptureIdentity Identity() {
  return {"0123456789abcdef0123456789abcdef", 9007199254740993ull, 53, 2, 2};
}
}  // namespace

int main(int argc, char** argv) {
  try {
    Check(argc == 2, "test requires an owned empty temporary directory");
    const fs::path root = argv[1];
    Check(fs::is_directory(root) && fs::is_empty(root), "test root must exist and be empty");
    Check(parity_capture::detail::LowerHex(Identity().run_id, 32), "lowercase run ID admitted");
    for (const std::string bad : {std::string(), std::string(31, 'a'), std::string(33, 'a'),
                                 std::string(32, 'A'), std::string(31, 'a') + 'g'})
      Check(!parity_capture::detail::LowerHex(bad, 32), "noncanonical run ID rejected");

    const auto success = root / "success";
    fs::create_directory(success);
    const auto png = success / "capture.png";
    const auto sidecar = success / "capture.identity.json";
    std::string error = "caller stale error";
    Check(WriteGuestIdentityCapture(png, Image(), Identity(), error), "real writer succeeds");
    Check(error.empty(), "successful write clears error");
    Check(Entries(success) == std::set<std::string>{"capture.png", "capture.identity.json"},
          "successful pair leaves no locks or temporary files");
    const auto first_png = Read(png), first_sidecar = Read(sidecar);
    Check(!WriteGuestIdentityCapture(png, Image(), Identity(), error), "existing pair cannot be replaced");
    Check(!error.empty() && Read(png) == first_png && Read(sidecar) == first_sidecar,
          "existing successful pair survives refused rewrite");

    unsigned invalid_case = 0;
    const auto invalid = [&](auto change) {
      const auto directory = root / ("invalid-" + std::to_string(++invalid_case));
      fs::create_directory(directory);
      auto image = Image();
      auto identity = Identity();
      change(image, identity);
      error.clear();
      Check(!WriteGuestIdentityCapture(directory / "capture.png", image, identity, error),
            "invalid input rejected at the real writer seam");
      Check(!error.empty() && fs::is_empty(directory), "invalid input creates no artifacts");
    };
    invalid([](auto&, auto& id) { id.output_swap_serial = 0; });
    invalid([](auto&, auto& id) { id.refresh_generation = 0; });
    invalid([](auto&, auto& id) { id.width = 3; });
    invalid([](auto&, auto& id) { id.height = 3; });
    invalid([](auto& image, auto& id) { image.width = id.width = 0; });
    invalid([](auto& image, auto& id) { image.height = id.height = 0; });
    invalid([](auto& image, auto&) { image.stride = 7; });
    invalid([](auto& image, auto&) { image.data.pop_back(); });
    invalid([](auto& image, auto&) { image.data.clear(); });
    invalid([](auto&, auto& id) { id.run_id.clear(); });
    invalid([](auto&, auto& id) { id.run_id = std::string(32, 'A'); });
    invalid([](auto&, auto& id) { id.run_id[5] = 'g'; });

    unsigned stale_case = 0;
    for (const std::string name : {"capture.png", "capture.identity.json", "capture.png.tmp",
                                   "capture.identity.json.tmp", "capture.identity.json.lock"}) {
      const auto directory = root / ("stale-" + std::to_string(++stale_case));
      fs::create_directory(directory);
      const auto stale = directory / name;
      WriteSentinel(stale);
      const auto before = Read(stale);
      error.clear();
      Check(!WriteGuestIdentityCapture(directory / "capture.png", Image(), Identity(), error),
            "each orphan final, temporary file and lock is rejected");
      Check(!error.empty() && Read(stale) == before && Entries(directory) == std::set<std::string>{name},
            "stale refusal preserves exact original bytes and creates no extra files");
    }
    const auto locked = root / "locked";
    fs::create_directory(locked);
    fs::create_directory(locked / "capture.identity.json.lock");
    WriteSentinel(locked / "capture.identity.json.lock" / "owner");
    Check(!WriteGuestIdentityCapture(locked / "capture.png", Image(), Identity(), error),
          "another writer's lock directory is rejected");
    Check(Entries(locked) == std::set<std::string>{"capture.identity.json.lock"} &&
              Read(locked / "capture.identity.json.lock" / "owner") == "existing artifact must survive\n",
          "refusal cannot remove another writer's lock or owner data");

#if !defined(_WIN32)
    const auto dangling = root / "dangling";
    fs::create_directory(dangling);
    fs::create_symlink("absent-target", dangling / "capture.identity.json");
    Check(!WriteGuestIdentityCapture(dangling / "capture.png", Image(), Identity(), error),
          "dangling stale sidecar is rejected");
    Check(fs::read_symlink(dangling / "capture.identity.json") == "absent-target" &&
              Entries(dangling) == std::set<std::string>{"capture.identity.json"},
          "dangling sidecar remains untouched");
#endif
    const auto blocked = root / "parent-is-file";
    WriteSentinel(blocked);
    Check(!WriteGuestIdentityCapture(blocked / "capture.png", Image(), Identity(), error),
          "unwritable destination fails without relying on process UID");
    Check(!error.empty() && Read(blocked) == "existing artifact must survive\n",
          "destination failure preserves parent data and reports an error");
    std::cout << "parity guest identity writer checks=" << checks << '\n';
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "parity guest identity writer: " << error.what() << '\n';
    return 1;
  }
}
