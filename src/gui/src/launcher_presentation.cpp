#include "launcher_presentation.h"

#include <set>
#include <system_error>

namespace thps {
namespace {

#include "launcher_presentation_tsv.inc"

std::vector<std::string_view> SplitTabs(std::string_view line) {
  std::vector<std::string_view> cells;
  std::size_t begin = 0;
  while (true) {
    const std::size_t tab = line.find('\t', begin);
    if (tab == std::string_view::npos) {
      cells.push_back(line.substr(begin));
      return cells;
    }
    cells.push_back(line.substr(begin, tab - begin));
    begin = tab + 1;
  }
}

constexpr std::string_view kHeader =
    "stable_id\tlabel_key\thelp_key\tdetail_key\teffect_key\tdependency_key\t"
    "kind\tnative_stage";

}  // namespace

PresentationParse ParseLauncherPresentation(std::string_view tsv) {
  PresentationParse result;
  std::set<std::string> seen;
  bool header_seen = false;
  std::size_t line_number = 0;
  while (!tsv.empty()) {
    const std::size_t newline = tsv.find('\n');
    std::string_view line = tsv.substr(0, newline);
    tsv = newline == std::string_view::npos ? std::string_view{}
                                            : tsv.substr(newline + 1);
    ++line_number;
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (line.empty()) continue;
    const std::string where = " (line " + std::to_string(line_number) + ")";
    if (!header_seen) {
      if (line != kHeader) {
        result.error = "unexpected presentation header" + where;
        result.rows.clear();
        return result;
      }
      header_seen = true;
      continue;
    }
    const auto cells = SplitTabs(line);
    if (cells.size() != 8) {
      result.error = "presentation row needs 8 columns" + where;
      result.rows.clear();
      return result;
    }
    SettingPresentation row;
    row.stable_id = std::string(cells[0]);
    row.label_key = std::string(cells[1]);
    row.help_key = std::string(cells[2]);
    row.detail_key = std::string(cells[3]);
    row.effect_key = std::string(cells[4]);
    row.dependency_key = std::string(cells[5]);
    if (cells[6] == "toggle") row.interaction = SettingInteraction::Toggle;
    else if (cells[6] == "choice") row.interaction = SettingInteraction::Choice;
    else result.error = "unknown kind" + where;
    if (cells[7] == "used") row.native_stage = NativeStageUse::Used;
    else if (cells[7] == "inert") row.native_stage = NativeStageUse::Inert;
    else if (cells[7] == "only") row.native_stage = NativeStageUse::Only;
    else result.error = "unknown native_stage" + where;
    if (row.stable_id.empty() || row.label_key.empty() || row.help_key.empty() ||
        row.detail_key.empty() || row.effect_key.empty())
      result.error = "empty required presentation cell" + where;
    if (!seen.insert(row.stable_id).second)
      result.error = "duplicate presentation stable_id" + where;
    if (!result.error.empty()) {
      result.rows.clear();
      return result;
    }
    result.rows.push_back(std::move(row));
  }
  if (!header_seen) result.error = "presentation table is empty";
  return result;
}

std::span<const SettingPresentation> LauncherPresentation() {
  static const PresentationParse parsed =
      ParseLauncherPresentation(kEmbeddedLauncherPresentationTsv);
  return parsed.rows;
}

const SettingPresentation* FindSettingPresentation(std::string_view stable_id) {
  for (const SettingPresentation& row : LauncherPresentation())
    if (row.stable_id == stable_id) return &row;
  return nullptr;
}

bool IsNativeStage(const std::filesystem::path& program_root) {
  std::error_code ec;
  return std::filesystem::is_regular_file(program_root / "launch.args", ec);
}

}  // namespace thps
