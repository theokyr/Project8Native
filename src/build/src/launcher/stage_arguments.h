#pragma once

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace thps::launcher {

// A stage's own launch arguments: `launch.args` beside the game binary, one
// argument per line, blank lines and lines starting with '#' ignored, and
// `@STAGE@` replaced by the directory that holds the file. make_stage.sh writes
// it for a native build from recomp/config/native-launch.args.
//
// Why the supervisor owns this: every way a player starts the game (thps-p8-run
// game, the GUI's Play, a settings restart) goes through thps_p8_launch, and
// both callers still pass the emulated build's contract - --gpu_plugin=xenos and
// the emulated GPU's performance flags. For a native build that would load GPU
// emulation back in (`gpu_plugin` empty is "no GPU emulation") and run flags no
// gate measured. A stage with no launch.args is launched exactly as before.
constexpr std::string_view kStageArgumentsFile = "launch.args";

struct StageArguments {
  bool present = false;               // the file exists (absent: launch unchanged)
  std::vector<std::string> arguments;  // in file order, @STAGE@ expanded
  std::string error;                   // set when present but unreadable or malformed
};

StageArguments ReadStageArguments(const std::filesystem::path& stage_directory);

// The flag name an argument sets: "--name=value", "--name" and "--no-name" all
// give "name"; anything that is not a "--" flag gives nullopt.
std::optional<std::string> FlagName(std::string_view argument);

// stage first, then the caller's arguments in their order, with one copy of each
// flag: a caller flag replaces the stage's flag of the same name (settings and
// command lines keep the last word), and caller flags named in `dropped` are
// removed outright (the emulated build's contract). Non-flag caller arguments
// pass through in place.
std::vector<std::string> MergeStageArguments(std::span<const std::string> stage,
                                             std::span<const std::string> caller,
                                             std::span<const std::string> dropped);

}  // namespace thps::launcher
