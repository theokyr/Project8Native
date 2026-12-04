#include "stage_arguments.h"

#include <fstream>
#include <unordered_set>

namespace thps::launcher {

StageArguments ReadStageArguments(const std::filesystem::path& stage_directory) {
  StageArguments result;
  const auto path = stage_directory / kStageArgumentsFile;
  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) return result;
  result.present = true;
  if (!std::filesystem::is_regular_file(path, ec)) {
    result.error = "launch.args is not a regular file";
    return result;
  }
  std::ifstream file(path);
  if (!file) {
    result.error = "launch.args cannot be read";
    return result;
  }
  const std::string stage = stage_directory.string();
  std::string line;
  while (std::getline(file, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const auto first = line.find_first_not_of(" \t");
    if (first == std::string::npos || line[first] == '#') continue;
    line.erase(0, first);
    line.erase(line.find_last_not_of(" \t") + 1);
    if (!FlagName(line)) {
      // Only flags: a positional here would change what the caller's own
      // positionals mean.
      result.error = "launch.args holds a line that is not a --flag";
      result.arguments.clear();
      return result;
    }
    for (std::size_t at = line.find("@STAGE@"); at != std::string::npos;
         at = line.find("@STAGE@", at + stage.size()))
      line.replace(at, 7, stage);
    result.arguments.push_back(std::move(line));
  }
  return result;
}

std::optional<std::string> FlagName(std::string_view argument) {
  if (argument.size() <= 2 || !argument.starts_with("--")) return std::nullopt;
  std::string_view name = argument.substr(2);
  name = name.substr(0, name.find('='));
  if (name.empty()) return std::nullopt;
  if (name.starts_with("no-") && name.size() > 3) name.remove_prefix(3);
  return std::string(name);
}

std::vector<std::string> MergeStageArguments(std::span<const std::string> stage,
                                             std::span<const std::string> caller,
                                             std::span<const std::string> dropped) {
  const std::unordered_set<std::string> drop(dropped.begin(), dropped.end());
  std::unordered_set<std::string> caller_names;
  for (const auto& argument : caller)
    if (const auto name = FlagName(argument); name && !drop.contains(*name))
      caller_names.insert(*name);

  std::vector<std::string> merged;
  merged.reserve(stage.size() + caller.size());
  std::unordered_set<std::string> seen;
  for (const auto& argument : stage) {
    const auto name = FlagName(argument);
    if (!name || caller_names.contains(*name) || !seen.insert(*name).second) continue;
    merged.push_back(argument);
  }
  // A flag the caller gives twice keeps its last copy, matching what the caller
  // meant when it appended an override.
  std::unordered_set<std::string> later;
  std::vector<bool> keep(caller.size(), true);
  for (std::size_t i = caller.size(); i-- > 0;) {
    const auto name = FlagName(caller[i]);
    if (!name) continue;
    if (drop.contains(*name) || !later.insert(*name).second) keep[i] = false;
  }
  for (std::size_t i = 0; i < caller.size(); ++i)
    if (keep[i]) merged.push_back(caller[i]);
  return merged;
}

}  // namespace thps::launcher
