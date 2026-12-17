#pragma once

#include "profile_paths.h"
#include "settings_transaction.h"
#include "support_dump_probe.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace thps {

inline constexpr std::uint32_t kSupportReportSchemaVersion = 4;

// The launcher's graphics preflight (graphics_preflight.h) as the report
// carries it: numeric device ids and requirement ids only, no device name.
struct GraphicsPreflightSummary {
  enum class Status { NotRun, Passed, Failed };
  Status status = Status::NotRun;
  bool device = false;  // a Vulkan device was found (the ids below are valid)
  std::uint32_t vendor_id = 0, device_id = 0, driver_version = 0, api_version = 0;
  std::vector<std::string> missing;  // RequirementId values
};

// The only player-facing distinction retained from the supervisor's typed
// launch record. Missing, unreadable, malformed, or clean records all require
// no recovery affordance and deliberately collapse to None.
enum class LastLaunchDisposition { None, Failed, Signalled };

// The complete bytes shown to the player before export. Only the collector can
// create an exportable preview, and ExportSupportReport writes its exact bytes;
// it never recollects data behind the preview.
class SupportReportPreview final {
 public:
  SupportReportPreview() = default;

  [[nodiscard]] const std::string& bytes() const noexcept { return bytes_; }
  [[nodiscard]] bool exportable() const noexcept { return exportable_; }
  [[nodiscard]] bool valid() const noexcept { return exportable_; }
  [[nodiscard]] const SupportDumpProbeResult& dump_probe() const noexcept {
    return dump_probe_;
  }

 private:
  explicit SupportReportPreview(std::string bytes,
                                SupportDumpProbeResult dump_probe)
      : bytes_(std::move(bytes)),
        exportable_(true),
        dump_probe_(std::move(dump_probe)) {}

  std::string bytes_;
  bool exportable_ = false;
  SupportDumpProbeResult dump_probe_;

  friend SupportReportPreview BuildSupportReportPreview(
      const ResolvedProfilePaths& paths,
      const settings_transaction::Snapshot& settings,
      const SupportDumpProbeResult& dump_probe,
      const GraphicsPreflightSummary& graphics_preflight);
};

struct SupportExportResult {
  bool ok = false;
  // Product-owned label suitable for display; never an owner-bearing path.
  std::filesystem::path relative_output{"support/report.json"};
  std::string error;
};

// Collects the retained program-version snapshot plus fixed typed fields from
// last_launch.json and the last successful runtime graphics setup. Source
// paths, profile identity, child arguments, raw settings documents, and
// unknown settings are never copied into the preview.
SupportReportPreview BuildSupportReportPreview(
    const ResolvedProfilePaths& paths,
    const settings_transaction::Snapshot& settings,
    const SupportDumpProbeResult& dump_probe,
    const GraphicsPreflightSummary& graphics_preflight = {});

// Strictly classifies the current thps_p8_launch breadcrumb using the same
// bounded parser as the support report. It never returns raw status, path, or
// source bytes to the UI.
LastLaunchDisposition ReadLastLaunchDisposition(
    const ResolvedProfilePaths& paths);

// Atomically publishes the exact preview bytes to the one product-owned leaf:
// <diagnostics_root>/support/report.json.
SupportExportResult ExportSupportReport(const ResolvedProfilePaths& paths,
                                        const SupportReportPreview& preview);

}  // namespace thps
