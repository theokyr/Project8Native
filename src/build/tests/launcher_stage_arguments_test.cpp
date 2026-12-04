#include "stage_arguments.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include <unistd.h>

namespace {
namespace fs = std::filesystem;
using namespace thps::launcher;
void Check(bool value, const char* message) {
  if (!value) { std::cerr << message << '\n'; std::exit(1); }
}
using Args = std::vector<std::string>;
}  // namespace

int main() {
  Check(FlagName("--gpu_plugin=xenos") == "gpu_plugin", "name of --name=value");
  Check(FlagName("--gpu_plugin=") == "gpu_plugin", "name of --name=");
  Check(FlagName("--fullscreen") == "fullscreen", "name of --name");
  Check(FlagName("--no-fullscreen") == "fullscreen", "name of --no-name");
  Check(!FlagName("--"), "a bare separator is not a flag");
  Check(!FlagName("+map"), "a launch command is not a flag");
  Check(!FlagName("value"), "a positional is not a flag");

  const Args stage = {"--guest_native_present=true", "--native_title_shader_directory=/s/native-shaders",
                      "--native_output_width=1280", "--async_shader_compilation=false"};
  const Args dropped = {"gpu_plugin", "gpu_cp_fastpath"};
  // The emulated contract is removed, caller flags replace the stage's, the rest pass in order.
  const Args caller = {"--game_data_root=/g", "--gpu_plugin=xenos", "--gpu_cp_fastpath=true",
                       "--native_output_width=1920", "+map", "funpark", "--fullscreen=true"};
  const Args merged = MergeStageArguments(stage, caller, dropped);
  const Args expected = {"--guest_native_present=true", "--native_title_shader_directory=/s/native-shaders",
                         "--async_shader_compilation=false", "--game_data_root=/g",
                         "--native_output_width=1920", "+map", "funpark", "--fullscreen=true"};
  Check(merged == expected, "merge keeps one copy per flag, caller last, emulated flags gone");

  // --native_present_mode is not part of the emulated contract: the stage's value (the
  // product's MAILBOX default) reaches the game, and the launcher's Frame pacing override
  // replaces it as one copy.
  const Args pacing_stage = {"--guest_native_present=true", "--native_present_mode=1"};
  const Args pacing_dropped = {"gpu_plugin", "gpu_cp_fastpath"};
  Check(MergeStageArguments(pacing_stage, Args{"--game_data_root=/g"}, pacing_dropped) ==
            Args({"--guest_native_present=true", "--native_present_mode=1", "--game_data_root=/g"}),
        "stage MAILBOX default passes through");
  Check(MergeStageArguments(pacing_stage, Args{"--native_present_mode=0"}, pacing_dropped) ==
            Args({"--guest_native_present=true", "--native_present_mode=0"}),
        "the launcher's FIFO choice replaces the stage value, one copy");

  // A caller flag given twice keeps its last copy; --no-name replaces --name=.
  const Args twice = MergeStageArguments(Args{"--vsync=true"}, Args{"--vsync=false", "--no-vsync", "--x=1", "--x=2"}, {});
  Check(twice == Args({"--no-vsync", "--x=2"}), "last caller copy wins");

  const fs::path dir = fs::temp_directory_path() / ("thp8-stage-args-" + std::to_string(::getpid()));
  fs::create_directories(dir);
  Check(!ReadStageArguments(dir).present, "absent file: launch unchanged");
  {
    std::ofstream f(dir / "launch.args");
    f << "# native product\n\n  --guest_native_present=true  \r\n--native_title_shader_directory=@STAGE@/native-shaders\n";
  }
  const auto read = ReadStageArguments(dir);
  Check(read.present && read.error.empty(), "file read");
  Check(read.arguments == Args({"--guest_native_present=true",
                                "--native_title_shader_directory=" + dir.string() + "/native-shaders"}),
        "comments, blanks, CR and padding dropped; @STAGE@ expanded");
  {
    std::ofstream f(dir / "launch.args");
    f << "--a=1\npositional\n";
  }
  const auto bad = ReadStageArguments(dir);
  Check(bad.present && !bad.error.empty() && bad.arguments.empty(), "a non-flag line fails closed");
  fs::remove_all(dir);
  std::cout << "launcher_stage_arguments: ok\n";
  return 0;
}
