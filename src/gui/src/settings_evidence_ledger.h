#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace thps::settings_evidence {

inline constexpr std::uint32_t kLedgerVersion = 1;

// Proven records describe rows already admitted to the typed setting schema.
// TraceRequired records are product-family commitments or observed stock-row
// candidates. They MUST NOT become SettingDefinition objects until their
// evidence gate is closed.
enum class Disposition { Proven, TraceRequired };

struct Record {
  std::uint32_t ledger_version;
  std::string_view record_id;
  Disposition disposition;
  std::string_view page;
  std::uint32_t page_order;
  std::uint32_t row_order;
  std::string_view accepted_stable_id;
  // A namespace proposal carried only to make a trace target durable. It is
  // never a SettingDefinition ID and conveys no owner, scope, or binding.
  std::string_view candidate_stable_id;
  std::string_view evidence_id;
  std::string_view evidence_summary;
  std::string_view decision_rule;
  std::string_view required_fixture;
  std::string_view invalidation_conditions;
};

struct ValidationIssue {
  std::string record_id;
  std::string message;
};

std::span<const Record> ProductSettingsEvidenceLedger();
std::vector<ValidationIssue> Validate(std::span<const Record> records);
std::string RenderTsv(std::span<const Record> records);
std::string RenderJson(std::span<const Record> records);
std::string RenderProductSettingsEvidenceTsv();
std::string RenderProductSettingsEvidenceJson();
std::string_view ToString(Disposition disposition);

} // namespace thps::settings_evidence
