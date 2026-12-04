#include "parity_capture.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <stdexcept>
#include <string>

namespace {
using parity_capture::detail::CapturePublishedGuestOutput;
using parity_capture::detail::GuestCaptureIdentity;
using parity_capture::detail::PublishedGuestCapture;
using parity_capture::detail::WriteGuestCaptureCompletion;
using parity_capture::detail::WriteGuestIdentityCapture;
namespace fs = std::filesystem;

unsigned checks = 0;

void Check(bool value, const char* message) {
  ++checks;
  if (!value) throw std::runtime_error(message);
}

struct TemporaryDirectory {
  fs::path path;

  TemporaryDirectory() {
    const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
    for (unsigned attempt = 0; attempt < 32; ++attempt) {
      const auto candidate = fs::temp_directory_path() /
          ("thps-p8-published-capture-" + std::to_string(unique) + "-" +
           std::to_string(attempt));
      if (fs::create_directory(candidate)) {
        path = candidate;
        return;
      }
    }
    throw std::runtime_error("cannot create an exclusive fixture directory");
  }

  ~TemporaryDirectory() {
    std::error_code error;
    fs::remove_all(path, error);
  }
};

std::string Read(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  Check(bool(file), "fixture file is readable");
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

void WriteSentinel(const fs::path& path) {
  std::ofstream file(path, std::ios::binary);
  file << "existing artifact\n";
  file.close();
  Check(bool(file), "fixture sentinel is written");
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
  // The last row intentionally omits trailing padding, as RawImage permits.
  image.data = {10, 20, 30, 1, 40, 50, 60, 2, 201, 202, 203, 204,
                70, 80, 90, 3, 100, 110, 120, 4};
  return image;
}

GuestCaptureIdentity Identity() {
  return {"0123456789abcdef0123456789abcdef", 9007199254740993ull, 53, 2, 2};
}

bool Empty(const PublishedGuestCapture& output) {
  return output.image.width == 0 && output.image.height == 0 &&
         output.image.stride == 0 && output.image.data.empty() &&
         output.identity.run_id.empty() && output.identity.output_swap_serial == 0 &&
         output.identity.refresh_generation == 0 && output.identity.width == 0 &&
         output.identity.height == 0;
}

void CheckSuccessfulOutput(const PublishedGuestCapture& output) {
  Check(output.identity.run_id == "0123456789abcdef0123456789abcdef",
        "capture retains its own run ID");
  Check(output.identity.output_swap_serial == 9007199254740993ull &&
            output.identity.refresh_generation == 53 && output.identity.width == 2 &&
            output.identity.height == 2,
        "capture preserves the entire published identity without serial rounding");
  Check(output.image.width == 2 && output.image.height == 2 && output.image.stride == 12 &&
            output.image.data == Image().data,
        "capture owns the exact readback pixels and padded row layout");
}

template <typename Capture>
void CheckRejected(const GuestCaptureIdentity& published, uint64_t expected_serial,
                   Capture&& capture, unsigned expected_calls) {
  PublishedGuestCapture output;
  output.image = Image();
  output.identity = Identity();
  std::string error = "stale caller error";
  unsigned calls = 0;
  const bool accepted = CapturePublishedGuestOutput(
      published, expected_serial,
      [&](rex::ui::RawImage& image, GuestCaptureIdentity& identity) {
        ++calls;
        Check(Empty(output), "old capture is cleared before readback begins");
        return capture(image, identity);
      },
      output, error);
  Check(!accepted, "invalid publication or readback is rejected by the real capture seam");
  Check(calls == expected_calls, "readback executes only for an admissible publication");
  Check(Empty(output), "rejected capture cannot expose old or partially read back data");
  Check(!error.empty() && error != "stale caller error", "rejection supplies a fresh error");
}

void CheckCompletionWriter() {
  TemporaryDirectory temporary;
  const auto png = temporary.path / "capture.png";
  const auto completion = temporary.path / "capture.complete.json";
  const std::set<std::string> pair_entries{"capture.png", "capture.identity.json"};
  std::string error;
  Check(WriteGuestIdentityCapture(png, Image(), Identity(), error),
        "completion fixture begins with an actual successful PNG identity pair");
  const auto png_before = Read(png);
  const auto identity_before = Read(temporary.path / "capture.identity.json");
  Check(Entries(temporary.path) == pair_entries,
        "pair alone is not a writer completion acknowledgement");
  error = "stale caller error";
  Check(WriteGuestCaptureCompletion(png, Identity(), error),
        "real completion writer acknowledges the completed pair");
  Check(error.empty(), "successful completion clears stale error");
  const std::string expected =
      "{\n  \"schema\": 1, \"run_id\": \"0123456789abcdef0123456789abcdef\", "
      "\"output_swap_serial\": 9007199254740993,\n"
      "  \"png\": \"capture.png\"\n}\n";
  Check(Read(completion) == expected,
        "completion JSON has exact run, PNG name and lossless integer serial");
  const std::set<std::string> completed_entries{
      "capture.png", "capture.identity.json", "capture.complete.json"};
  Check(Entries(temporary.path) == completed_entries,
        "successful completion removes temporary file and directory lock");
  Check(!WriteGuestCaptureCompletion(png, Identity(), error) && !error.empty(),
        "existing completion is refused");
  Check(Read(completion) == expected && Entries(temporary.path) == completed_entries,
        "refused completion preserves the exact final acknowledgement");
  fs::remove(completion);

  for (const std::string name : {"capture.complete.json.tmp", "capture.complete.json.lock"}) {
    const auto stale = temporary.path / name;
    const bool lock = name == "capture.complete.json.lock";
    if (lock) fs::create_directory(stale);
    const auto sentinel = lock ? stale / "owner" : stale;
    WriteSentinel(sentinel);
    auto expected_entries = pair_entries;
    expected_entries.insert(name);
    Check(!WriteGuestCaptureCompletion(png, Identity(), error) && !error.empty(),
          "stale completion temporary file or another writer's lock is refused");
    Check(Read(sentinel) == "existing artifact\n" &&
              Entries(temporary.path) == expected_entries,
          "stale refusal preserves the existing artifact and publishes no completion");
    fs::remove_all(stale);
  }

  const auto invalid = [&](const fs::path& candidate, const GuestCaptureIdentity& identity) {
    error = "stale caller error";
    Check(!WriteGuestCaptureCompletion(candidate, identity, error),
          "invalid completion request is rejected");
    Check(!error.empty() && error != "stale caller error" &&
              Entries(temporary.path) == pair_entries,
          "completion rejection reports a fresh error without creating artifacts");
  };
  auto identity = Identity();
  identity.output_swap_serial = 0;
  invalid(png, identity);
  for (const std::string bad : {std::string(), std::string(31, 'a'), std::string(33, 'a'),
                               std::string(32, 'A'), std::string(31, 'a') + 'g'}) {
    identity = Identity();
    identity.run_id = bad;
    invalid(png, identity);
  }
  invalid(temporary.path / "bad name.png", Identity());
  invalid(temporary.path / "capture.txt", Identity());
  invalid(temporary.path / "missing-parent" / "capture.png", Identity());
  Check(Read(png) == png_before && Read(temporary.path / "capture.identity.json") == identity_before,
        "all completion failures preserve the original PNG and identity pair");
}
}  // namespace

int main() {
  try {
    auto published = Identity();
    auto source_identity = Identity();
    auto source_image = Image();
    PublishedGuestCapture output;
    std::string error = "stale caller error";
    unsigned calls = 0;
    Check(CapturePublishedGuestOutput(
              published, published.output_swap_serial,
              [&](rex::ui::RawImage& image, GuestCaptureIdentity& identity) {
                ++calls;
                image = source_image;
                identity = source_identity;
                return true;
              },
              output, error),
          "exact publication readback succeeds");
    Check(calls == 1 && error.empty(), "success reads once and clears stale errors");
    CheckSuccessfulOutput(output);

    // The writer consumes this result later, after the producer's metadata and
    // pixel storage have been reused or destroyed.
    published = {};
    source_identity.run_id.assign(4096, 'f');
    source_identity = {};
    source_image.data.assign(4096, 255);
    source_image = {};
    CheckSuccessfulOutput(output);

    const auto valid_capture = [](rex::ui::RawImage& image, GuestCaptureIdentity& identity) {
      image = Image();
      identity = Identity();
      return true;
    };
    CheckRejected(Identity(), Identity().output_swap_serial + 1, valid_capture, 0);
    CheckRejected(Identity(), 0, valid_capture, 0);

    const auto invalid_publication = [&](auto change) {
      auto identity = Identity();
      change(identity);
      CheckRejected(identity, identity.output_swap_serial, valid_capture, 0);
    };
    invalid_publication([](auto& identity) { identity.output_swap_serial = 0; });
    invalid_publication([](auto& identity) { identity.refresh_generation = 0; });
    invalid_publication([](auto& identity) { identity.width = 0; });
    invalid_publication([](auto& identity) { identity.height = 0; });
    for (const std::string bad : {std::string(), std::string(31, 'a'), std::string(33, 'a'),
                                 std::string(32, 'A'), std::string(31, 'a') + 'g'}) {
      invalid_publication([&](auto& identity) { identity.run_id = bad; });
    }

    const auto invalid_readback = [&](auto change) {
      CheckRejected(
          Identity(), Identity().output_swap_serial,
          [&](rex::ui::RawImage& image, GuestCaptureIdentity& identity) {
            image = Image();
            identity = Identity();
            change(image, identity);
            return true;
          },
          1);
    };
    // Each identity field differs independently; the changed dimensions still
    // describe valid images, so identity matching must reject those cases.
    invalid_readback([](auto&, auto& identity) { identity.run_id[0] = 'f'; });
    invalid_readback([](auto&, auto& identity) { ++identity.output_swap_serial; });
    invalid_readback([](auto&, auto& identity) { ++identity.refresh_generation; });
    invalid_readback([](auto& image, auto& identity) { image.width = identity.width = 1; });
    invalid_readback([](auto& image, auto& identity) { image.height = identity.height = 1; });
    invalid_readback([](auto&, auto& identity) { identity.output_swap_serial = 0; });
    invalid_readback([](auto&, auto& identity) { identity.refresh_generation = 0; });
    invalid_readback([](auto&, auto& identity) { identity.run_id.clear(); });
    invalid_readback([](auto& image, auto&) { image.width = 1; });
    invalid_readback([](auto& image, auto&) { image.height = 1; });
    invalid_readback([](auto& image, auto&) { image.stride = 7; });
    invalid_readback([](auto& image, auto&) { image.data.pop_back(); });
    invalid_readback([](auto& image, auto&) { image.data.clear(); });

    CheckRejected(
        Identity(), Identity().output_swap_serial,
        [](rex::ui::RawImage& image, GuestCaptureIdentity& identity) {
          image = Image();
          identity = Identity();
          return false;
        },
        1);

    CheckCompletionWriter();
    std::cout << "parity published capture checks=" << checks << '\n';
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "parity published capture: " << error.what() << '\n';
    return 1;
  }
}
