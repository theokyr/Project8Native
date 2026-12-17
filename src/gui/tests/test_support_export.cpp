#include "../src/support_export.h"
#include "../../common/runtime_graphics_record.h"

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace {

int g_failures = 0;

void Check(bool condition, const char* message) {
  if (condition) return;
  std::cerr << "FAIL: " << message << '\n';
  ++g_failures;
}

std::filesystem::path TemporaryRoot() {
  static std::atomic<unsigned> sequence{0};
  return std::filesystem::temp_directory_path() /
         ("thps-p8-support-export-test-" + std::to_string(sequence++));
}

void Put(const std::filesystem::path& path, std::string_view bytes) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output << bytes;
}

std::string Get(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input),
          std::istreambuf_iterator<char>()};
}

struct Fixture {
  std::filesystem::path root = TemporaryRoot();
  thps::ResolvedProfilePaths paths;

  explicit Fixture(std::optional<std::string_view> build_identity = std::nullopt)
      : paths(Resolve(root, build_identity)) {
    std::filesystem::create_directories(paths.diagnostics_root());
  }
  ~Fixture() {
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
  }

 private:
  static thps::ResolvedProfilePaths Resolve(
      const std::filesystem::path& root,
      std::optional<std::string_view> build_identity) {
    if (build_identity) {
      Put(root / "install-owner-secret" / "build-id.json", *build_identity);
    }
    return thps::ResolveProfilePaths({
        .program_root = root / "install-owner-secret",
        .game_root = root / "game-owner-secret",
        .profiles_root = root / "profiles-owner-secret",
        .profile_name = "Owner Profile Secret",
    });
  }
};

thps::SupportDumpProbeResult DumpResult(
    const thps::ResolvedProfilePaths& paths, std::string_view verdict,
    int exit_code) {
  return thps::ProbeSupportDump(
      paths, paths.program_root() / "thps_p8_identify",
      [verdict = std::string(verdict), exit_code](
          const std::vector<std::string>&, std::size_t) {
        return thps::SupportDumpWorkerResult{
            .ran = true,
            .exit_code = exit_code,
            .out = "{\"verdict\":\"" + verdict + "\"}",
        };
      });
}

void TestAllowlistedPreviewAndPrivacy() {
  Fixture fixture(R"json({
    "build_id":"bundle-123",
    "program_build_id":"program-456",
    "workspace_rev":"revision-789",
    "sdk_rev":"sdk-abc",
    "toolchain":"portable-build (ubuntu 24.04, clang-20)",
    "sdk_prefix":"/home/private/sdk-secret",
    "abi_floor":{"glibc":"2.38","glibcxx":"3.4.33", "owner_path":"/home/private/abi-secret"},
    "staged":["thps_p8","private-payload-name"],
    "stripped":true,
    "strip_status":{"stripped_files":["private-stripped-name"],"unstripped_files":["private-symbol-name"]},
    "renderdoc_shadowed":true,
    "thp8_seed":{"files":[{"path":"private-seed-path"}]}
  })json");
  Put(fixture.paths.launch_breadcrumb(), R"json({
    "tool":"thps_p8_launch",
    "schema_version":2,
    "game":"/mnt/private/game-secret",
    "exit_status":134,
    "signalled":true,
    "args":["--profile=Owner Profile Secret", {"exit_status":0}]
  })json");
  Put(fixture.paths.runtime_graphics_record(),
      thps::runtime_graphics::Serialize(thps::runtime_graphics::Snapshot(
          thps::runtime_graphics::Backend::Vulkan, 4098, 5688, 3, 100925443,
          4206873)));

  thps::settings_transaction::Snapshot settings;
  settings.revision = 77;
  settings.requested = {
      {"display.window_size", "1280x800"},
      {"display.mode", "true"},
      {"future.private_path", "/home/private/settings-secret"},
  };
  settings.effective = {
      {"display.window_size", "720p"},
      {"display.mode", "not-a-valid-scalar"},
  };

  const auto dump = DumpResult(fixture.paths, "accepted", 0);
  const auto first =
      thps::BuildSupportReportPreview(fixture.paths, settings, dump);
  const auto second =
      thps::BuildSupportReportPreview(fixture.paths, settings, dump);
  Check(first.valid() && first.exportable(),
        "collector returns a valid exportable preview");
  Check(first.bytes().starts_with("{\n  \"schema_version\": 4,"),
        "support report uses graphics-preflight schema 4");
  Check(first.bytes().find("\"graphics_preflight\": {\"status\": \"not_run\"}") !=
            std::string::npos,
        "a preflight that did not run is a typed status");

  // The launcher's graphics preflight: ids and requirement names only.
  thps::GraphicsPreflightSummary failed;
  failed.status = thps::GraphicsPreflightSummary::Status::Failed;
  failed.device = true;
  failed.vendor_id = 4098;
  failed.device_id = 5695;
  failed.driver_version = 8388611;
  failed.api_version = 4206882;
  failed.missing = {"scalar_block_layout", "depth_format"};
  const auto with_preflight =
      thps::BuildSupportReportPreview(fixture.paths, settings, dump, failed);
  Check(with_preflight.bytes().find(
            "\"graphics_preflight\": {\"status\": \"failed\", \"vulkan_vendor_id\": 4098, "
            "\"vulkan_device_id\": 5695, \"vulkan_driver_version_raw\": 8388611, "
            "\"vulkan_api_version_packed\": 4206882, "
            "\"missing\": [\"scalar_block_layout\", \"depth_format\"]}") != std::string::npos,
        "a failed preflight names what is missing");
  thps::GraphicsPreflightSummary no_driver;
  no_driver.status = thps::GraphicsPreflightSummary::Status::Failed;
  no_driver.missing = {"vulkan_driver"};
  Check(thps::BuildSupportReportPreview(fixture.paths, settings, dump, no_driver)
                .bytes()
                .find("\"graphics_preflight\": {\"status\": \"failed\", "
                      "\"missing\": [\"vulkan_driver\"]}") != std::string::npos,
        "no device: no ids");
  thps::GraphicsPreflightSummary passed = failed;
  passed.status = thps::GraphicsPreflightSummary::Status::Passed;
  passed.missing.clear();
  Check(thps::BuildSupportReportPreview(fixture.paths, settings, dump, passed)
                .bytes()
                .find("\"vulkan_api_version_packed\": 4206882, \"missing\": []}") !=
            std::string::npos,
        "a passed preflight carries its ids and an empty list");
  Check(first.bytes() == second.bytes(), "preview bytes are deterministic");
  Check(first.bytes().find("\"build_id\": \"bundle-123\"") != std::string::npos &&
            first.bytes().find("\"workspace_rev\": \"revision-789\"") !=
                std::string::npos &&
            first.bytes().find(
                "\"toolchain\": \"portable-build (ubuntu 24.04, "
                "clang-20)\"") !=
                std::string::npos,
        "minimal printable build identity is included");
  Check(first.bytes().find("\"exit_status\": 134") != std::string::npos &&
            first.bytes().find("\"signalled\": true") != std::string::npos,
        "typed launch outcome is included");
  Check(first.bytes().find(
            "{\"id\": \"display.window_size\", \"requested\": "
            "\"1280x800\", \"effective\": \"720p\"}") != std::string::npos &&
            first.bytes().find(
            "{\"id\": \"display.mode\", \"requested\": \"true\", "
            "\"effective\": null}") != std::string::npos,
        "requested and effective known settings remain distinct");
  Check(first.bytes().find(
            "\"dump_verdict\": {\"status\": \"available\", "
            "\"verdict\": \"accepted\"}") != std::string::npos &&
            first.dump_probe().verdict() ==
                thps::SupportDumpVerdict::Accepted,
        "typed installed dump verdict is retained in the exact preview");
  Check(first.bytes().find(
            "\"backend_gpu\": {\"status\": \"available\", "
            "\"source\": \"last_successfully_published_setup\", \"backend\": "
            "\"vulkan\", \"vulkan_vendor_id\": 4098, "
            "\"vulkan_device_id\": 5688, \"vulkan_driver_id\": 3, "
            "\"vulkan_driver_version_raw\": 100925443, "
            "\"vulkan_api_version_packed\": 4206873}") != std::string::npos,
        "typed last-successful graphics setup is included");

  for (std::string_view forbidden : {
           "Owner Profile Secret", "install-owner-secret", "game-owner-secret",
           "profiles-owner-secret", "/home/private", "/mnt/private",
           "private-payload-name", "private-seed-path", "future.private_path",
           "settings-secret", "sdk_prefix", "staged", "abi_floor", "args",
           "stripped", "strip_status", "renderdoc_shadowed",
           "private-stripped-name", "private-symbol-name", "game\""}) {
    Check(first.bytes().find(forbidden) == std::string::npos,
          "paths, identity, args, inventories, and unknown settings stay absent");
  }
  Check(first.bytes().find("\"recent_log\": [") != std::string::npos,
        "typed recent launch history is collected");
  Check(first.bytes().find(
            "{\"id\": \"backend_gpu\", \"reason\": \"not_collected\"}") ==
            std::string::npos,
        "collected backend GPU input is not also listed as omitted");
  for (std::string_view omission : {
           "mod_manifest", "screenshot", "crash_breadcrumb"}) {
    Check(first.bytes().find(omission) != std::string::npos,
          "uncollected future support data has an explicit omission record");
  }
}

void TestRuntimeGraphicsStatesAreBoundedAndProjected() {
  Fixture fixture("{\"build_id\":\"build\"}\n");
  const auto source = fixture.paths.runtime_graphics_record();
  const auto preview = [&fixture] {
    return thps::BuildSupportReportPreview(
        fixture.paths, thps::settings_transaction::Snapshot{},
        thps::SupportDumpProbeResult{});
  };

  const auto missing = preview();
  Check(missing.bytes().find(
            "\"backend_gpu\": {\"status\": \"missing\"}") !=
            std::string::npos,
        "missing graphics record remains a typed status");

  Put(source, thps::runtime_graphics::Serialize(
                  thps::runtime_graphics::Snapshot(
                      thps::runtime_graphics::Backend::Vulkan, 1, 2,
                      std::nullopt, 3, 4)));
  Check(preview().bytes().find("\"vulkan_driver_id\": null") !=
            std::string::npos,
        "unavailable Vulkan driver ID is represented as typed null");

  Put(source,
      "{\"tool\":\"thps_p8\",\"schema_version\":1,"
      "\"backend\":\"vulkan\",\"vulkan_vendor_id\":4098,"
      "\"vulkan_device_id\":5688,\"vulkan_driver_id\":3,"
      "\"vulkan_driver_version_raw\":9,\"vulkan_api_version_packed\":7,"
      "\"device_name\":\"/home/owner/private-gpu\"}\n");
  const auto extended = preview();
  Check(extended.bytes().find(
            "\"backend_gpu\": {\"status\": \"invalid\"}") !=
            std::string::npos &&
            extended.bytes().find("private-gpu") == std::string::npos &&
            extended.bytes().find("device_name") == std::string::npos,
        "unknown privacy-bearing fields invalidate without being copied");

  Put(source,
      "{\"tool\":\"thps_p8\",\"schema_version\":1,"
      "\"backend\":\"vulkan\",\"vulkan_vendor_id\":1,"
      "\"vulkan_vendor_id\":2,\"vulkan_device_id\":3,"
      "\"vulkan_driver_id\":4,\"vulkan_driver_version_raw\":5,"
      "\"vulkan_api_version_packed\":6}\n");
  Check(preview().bytes().find(
            "\"backend_gpu\": {\"status\": \"invalid\"}") !=
            std::string::npos,
        "duplicate typed fields are rejected");

  Put(source, std::string(thps::runtime_graphics::kMaximumRecordBytes + 1,
                          'x'));
  Check(preview().bytes().find(
            "\"backend_gpu\": {\"status\": \"invalid\"}") !=
            std::string::npos,
        "oversized graphics input is rejected without copying bytes");

  std::filesystem::remove(source);
  std::filesystem::create_directory(source);
  Check(preview().bytes().find(
            "\"backend_gpu\": {\"status\": \"unreadable\"}") !=
            std::string::npos,
        "unreadable graphics input remains a typed status");
}

void TestBreadcrumbOutcomeStates() {
  Fixture fixture("{\"build_id\":\"build\"}\n");
  thps::settings_transaction::Snapshot settings;

  const auto missing = thps::BuildSupportReportPreview(
      fixture.paths, settings, thps::SupportDumpProbeResult{});
  Check(missing.bytes().find(
            "\"dump_verdict\": {\"status\": \"unavailable\"}") !=
            std::string::npos &&
            missing.bytes().find("\"dump_verdict\": {\"status\": "
                                 "\"unavailable\", \"verdict\"") ==
                std::string::npos,
        "unavailable dump probe omits a guessed verdict");
  Check(missing.bytes().find(
            "\"last_launch\": {\n    \"status\": \"missing\"") !=
            std::string::npos,
        "missing launch breadcrumb is represented without a guessed outcome");

  Put(fixture.paths.launch_breadcrumb(),
      "{\"tool\":\"thps_p8_launch\",\"schema_version\":1,"
      "\"exit_status\":0,\"signalled\":true,"
      "\"args\":[\"exit_status\\\": 200\"]}\n");
  const auto inconsistent =
      thps::BuildSupportReportPreview(
          fixture.paths, settings, thps::SupportDumpProbeResult{});
  Check(inconsistent.bytes().find(
            "\"last_launch\": {\n    \"status\": \"invalid\"") !=
            std::string::npos &&
            inconsistent.bytes().find("\"exit_status\": 0") == std::string::npos,
        "inconsistent typed outcome is rejected instead of exposing raw input");

  Put(fixture.paths.launch_breadcrumb(),
      "{\"tool\":\"thps_p8_launch\",\"schema_version\":1,"
      "\"exit_status\":0,\"signalled\":false}\n");
  const auto clean = thps::BuildSupportReportPreview(
      fixture.paths, settings, thps::SupportDumpProbeResult{});
  Check(clean.bytes().find("\"exit_status\": 0") != std::string::npos &&
            clean.bytes().find("\"signalled\": false") != std::string::npos,
        "legacy clean exit remains available as a typed launch outcome");
}

void TestLastLaunchDispositionIsStrictAndPathFree() {
  using thps::LastLaunchDisposition;
  Fixture fixture("{\"build_id\":\"build\"}\n");
  const auto breadcrumb = fixture.paths.launch_breadcrumb();

  Check(thps::ReadLastLaunchDisposition(fixture.paths) ==
            LastLaunchDisposition::None,
        "missing breadcrumb does not offer recovery");

  Put(breadcrumb,
      "{\"tool\":\"thps_p8_launch\",\"schema_version\":1,"
      "\"exit_status\":23,\"signalled\":false}\n");
  Check(thps::ReadLastLaunchDisposition(fixture.paths) ==
            LastLaunchDisposition::Failed,
        "valid legacy nonzero outcome offers failed-launch recovery");

  Put(breadcrumb,
      "{\"tool\":\"thps_p8_launch\",\"schema_version\":2,"
      "\"exit_status\":139,\"signalled\":true}\n");
  Check(thps::ReadLastLaunchDisposition(fixture.paths) ==
            LastLaunchDisposition::Signalled,
        "valid current signalled outcome offers unexpected-stop recovery");

  Put(breadcrumb,
      "{\"tool\":\"thps_p8_launch\",\"schema_version\":2,"
      "\"exit_status\":0,\"signalled\":false}\n");
  Check(thps::ReadLastLaunchDisposition(fixture.paths) ==
            LastLaunchDisposition::None,
        "clean outcome does not offer recovery");

  for (std::string_view hostile : {
           "{malformed /home/owner/raw-secret",
           "{\"tool\":\"other\",\"schema_version\":2,"
           "\"exit_status\":23,\"signalled\":false}",
           "{\"tool\":\"thps_p8_launch\",\"schema_version\":3,"
           "\"exit_status\":23,\"signalled\":false}",
           "{\"tool\":\"thps_p8_launch\",\"schema_version\":2,"
           "\"exit_status\":0,\"signalled\":true}",
           "{\"tool\":\"thps_p8_launch\",\"schema_version\":2,"
           "\"exit_status\":300,\"signalled\":true}"}) {
    Put(breadcrumb, hostile);
    Check(thps::ReadLastLaunchDisposition(fixture.paths) ==
              LastLaunchDisposition::None,
          "hostile or inconsistent outcome fails closed without recovery");
  }

  Put(breadcrumb, std::string(64 * 1024 + 1, 'x'));
  Check(thps::ReadLastLaunchDisposition(fixture.paths) ==
            LastLaunchDisposition::None,
        "oversized breadcrumb fails closed without recovery");

  std::filesystem::remove(breadcrumb);
  std::filesystem::create_directory(breadcrumb);
  Check(thps::ReadLastLaunchDisposition(fixture.paths) ==
            LastLaunchDisposition::None,
        "unreadable breadcrumb fails closed without recovery");
}

void TestRecentLaunchOrderingGapsAndMalformedEntries() {
  Fixture fixture("{\"build_id\":\"build\"}\n");
  const auto current = fixture.paths.launch_breadcrumb();
  Put(current,
      "{\"tool\":\"thps_p8_launch\",\"schema_version\":2,"
      "\"exit_status\":0,\"signalled\":false}\n");
  Put(std::filesystem::path(current.string() + ".1"),
      "{\"tool\":\"thps_p8_launch\",\"schema_version\":2,"
      "\"exit_status\":23,\"signalled\":false,"
      "\"args\":[\"/home/owner/recent-secret\"]}\n");
  // .2 is deliberately absent: a gap must not hide the older exact slot.
  Put(std::filesystem::path(current.string() + ".3"),
      "{\"tool\":\"thps_p8_launch\",\"schema_version\":2,"
      "\"exit_status\":139,\"signalled\":true}\n");
  Put(std::filesystem::path(current.string() + ".4"),
      "{malformed /home/owner/malformed-secret");

  const auto preview = thps::BuildSupportReportPreview(
      fixture.paths, thps::settings_transaction::Snapshot{},
      thps::SupportDumpProbeResult{});
  const auto recent = preview.bytes().find("\"recent_log\": [");
  const auto newest = preview.bytes().find(
      "{\"status\": \"available\", \"exit_status\": 0, "
      "\"signalled\": false}", recent);
  const auto previous = preview.bytes().find(
      "{\"status\": \"available\", \"exit_status\": 23, "
      "\"signalled\": false}", newest + 1);
  const auto older = preview.bytes().find(
      "{\"status\": \"available\", \"exit_status\": 139, "
      "\"signalled\": true}", previous + 1);
  const auto malformed = preview.bytes().find(
      "{\"status\": \"invalid\"}", older + 1);
  Check(recent != std::string::npos && newest != std::string::npos &&
            previous != std::string::npos && older != std::string::npos &&
            malformed != std::string::npos &&
            newest < previous && previous < older && older < malformed,
        "recent launch entries remain typed and newest-first across gaps");
  Check(preview.bytes().find("recent-secret") == std::string::npos &&
            preview.bytes().find("malformed-secret") == std::string::npos &&
            preview.bytes().find("args") == std::string::npos,
        "recent history never copies raw fields or malformed source bytes");
  Check(preview.bytes().find(
            "\"last_launch\": {\n    \"status\": \"available\"") !=
            std::string::npos,
        "top-level current launch summary remains available");
}

void TestHostileKnownBuildFieldIsRejected() {
  Fixture fixture(R"json({
    "build_id":"/home/owner/private-build",
    "workspace_rev":"token=private-secret",
    "sdk_rev":"sdk safe-looking but private",
    "toolchain":"clang-20"
  })json");
  const auto preview = thps::BuildSupportReportPreview(
      fixture.paths, thps::settings_transaction::Snapshot{},
      thps::SupportDumpProbeResult{});
  Check(preview.bytes().find("\"build\": {\n    \"status\": \"invalid\"") !=
            std::string::npos,
        "path-like or secret-shaped known build values reject the projection");
  Check(preview.bytes().find("private-build") == std::string::npos &&
            preview.bytes().find("private-secret") == std::string::npos &&
            preview.bytes().find("safe-looking") == std::string::npos,
        "rejected known fields cannot leak their original printable values");
}

void TestExactPreviewExport() {
  Fixture fixture("{\"build_id\":\"build\"}\n");
  const auto dump = DumpResult(fixture.paths, "wrong_build", 1);
  Put(fixture.paths.runtime_graphics_record(),
      thps::runtime_graphics::Serialize(thps::runtime_graphics::Snapshot(
          thps::runtime_graphics::Backend::Vulkan, 11, 22, std::nullopt, 33,
          44)));
  const auto preview = thps::BuildSupportReportPreview(
      fixture.paths, thps::settings_transaction::Snapshot{}, dump);
  Put(fixture.paths.runtime_graphics_record(),
      thps::runtime_graphics::Serialize(thps::runtime_graphics::Snapshot(
          thps::runtime_graphics::Backend::Vulkan, 99, 88, 7, 66, 55)));
  const auto exported = thps::ExportSupportReport(fixture.paths, preview);
  Check(exported.ok, "preview exports successfully");
  Check(exported.relative_output == std::filesystem::path{"support/report.json"} &&
            exported.relative_output.is_relative() &&
            exported.relative_output.string().find(fixture.root.string()) ==
                std::string::npos,
        "result exposes only the fixed non-owner output label");
  const auto output =
      fixture.paths.diagnostics_root() / exported.relative_output;
  Check(Get(output) == preview.bytes() &&
            preview.bytes().find("\"vulkan_vendor_id\": 11") !=
                std::string::npos &&
            preview.bytes().find("\"vulkan_vendor_id\": 99") ==
                std::string::npos,
        "exported bytes retain exactly the graphics input the player previewed");

  Put(fixture.paths.program_root() / "build-id.json",
      "{\"build_id\":\"second\"}\n");
  const auto replacement = thps::BuildSupportReportPreview(
      fixture.paths, thps::settings_transaction::Snapshot{}, dump);
  const auto replaced = thps::ExportSupportReport(fixture.paths, replacement);
  const auto replaced_output =
      fixture.paths.diagnostics_root() / replaced.relative_output;
  Check(replacement.bytes() != preview.bytes() &&
            replacement.bytes().find("\"build_id\": \"build\"") !=
                std::string::npos &&
            replacement.bytes().find("second") == std::string::npos &&
            replacement.bytes().find("\"vulkan_vendor_id\": 99") !=
                std::string::npos,
        "new previews refresh runtime input without recapturing process identity");
  Check(replaced.ok && Get(replaced_output) == replacement.bytes(),
        "a later preview atomically replaces the prior report with snapshot bytes");
#ifndef _WIN32
  struct stat status {};
  Check(::stat(replaced_output.c_str(), &status) == 0 &&
            (status.st_mode & 0777) == 0600,
        "support report is private to the current user");
#endif
}

void TestArbitraryOrDefaultPreviewIsRejected() {
  static_assert(!std::is_aggregate_v<thps::SupportReportPreview>);
  static_assert(!std::is_constructible_v<thps::SupportReportPreview,
                                         std::string>);

  Fixture fixture;
  const thps::SupportReportPreview foreign;
  Check(!foreign.valid() && !foreign.exportable() && foreign.bytes().empty(),
        "a default or foreign preview is invalid and carries no bytes");
  const auto exported = thps::ExportSupportReport(fixture.paths, foreign);
  Check(!exported.ok &&
            exported.error == "support report preview is not exportable",
        "export refuses a preview not issued by the collector");
  Check(!std::filesystem::exists(fixture.paths.diagnostics_root() /
                                 exported.relative_output),
        "rejected preview does not create a report");
}

#ifndef _WIN32
void TestSupportDirectorySymlinkIsRejected() {
  Fixture fixture("{\"build_id\":\"build\"}\n");
  const auto outside = fixture.root / "outside";
  std::filesystem::create_directories(outside);
  std::filesystem::create_directory_symlink(
      outside, fixture.paths.diagnostics_root() / "support");
  const auto preview = thps::BuildSupportReportPreview(
      fixture.paths, thps::settings_transaction::Snapshot{},
      thps::SupportDumpProbeResult{});
  const auto exported = thps::ExportSupportReport(fixture.paths, preview);
  Check(!exported.ok, "a linked support directory is rejected");
  Check(!std::filesystem::exists(outside / "report.json"),
        "a linked support directory cannot redirect the fixed output leaf");
}
#endif

}  // namespace

int main() {
  TestAllowlistedPreviewAndPrivacy();
  TestRuntimeGraphicsStatesAreBoundedAndProjected();
  TestBreadcrumbOutcomeStates();
  TestLastLaunchDispositionIsStrictAndPathFree();
  TestRecentLaunchOrderingGapsAndMalformedEntries();
  TestHostileKnownBuildFieldIsRejected();
  TestExactPreviewExport();
  TestArbitraryOrDefaultPreviewIsRejected();
#ifndef _WIN32
  TestSupportDirectorySymlinkIsRejected();
#endif
  return g_failures == 0 ? 0 : 1;
}
