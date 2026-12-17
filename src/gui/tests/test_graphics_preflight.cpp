// The graphics preflight's verdicts on fake device capabilities: each
// requirement alone, the depth-format switch, the test override, and the
// player text. Never opens a Vulkan instance.

#include "../src/graphics_preflight.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include "../src/launcher_localization.h"

namespace {

int g_failures = 0;

void Check(bool condition, const std::string& message) {
  if (condition) return;
  std::cerr << "FAIL: " << message << '\n';
  ++g_failures;
}

using namespace thps::graphics_preflight;
namespace fs = std::filesystem;

std::string Ids(const Result& r) {
  std::string out;
  for (Requirement m : r.missing) out += std::string(out.empty() ? "" : ",") + RequirementId(m);
  return out;
}

Capabilities Good() { return *FakeCapabilities("pass"); }

void TestEvaluate() {
  Result r = Evaluate(Good(), false);
  Check(r.ran && r.passed && r.missing.empty(), "a capable device passes");

  Capabilities c = Good();
  c.loader = c.device = false;
  r = Evaluate(c, false);
  Check(!r.passed && Ids(r) == "vulkan_driver", "no loader: only the driver is named: " + Ids(r));

  c = Good();
  c.device = false;
  r = Evaluate(c, false);
  Check(Ids(r) == "vulkan_device", "no device: only the device is named: " + Ids(r));

  c = Good();
  c.api_version = (1u << 22) | (1u << 12) | 182;
  Check(Ids(Evaluate(c, false)) == "vulkan_1_2", "Vulkan 1.1 device");

  c = Good();
  c.ext_swapchain = false;
  Check(Ids(Evaluate(c, false)) == "swapchain", "no swapchain extension");

  // Plume enables scalarBlockLayout only when the extension is listed: both count.
  c = Good();
  c.ext_scalar_block_layout = false;
  Check(Ids(Evaluate(c, false)) == "scalar_block_layout", "scalar layout extension not listed");
  c = Good();
  c.scalar_block_layout = false;
  Check(Ids(Evaluate(c, false)) == "scalar_block_layout", "scalar layout feature off");

  c = Good();
  c.texture_compression_bc = false;
  Check(Ids(Evaluate(c, false)) == "compressed_textures", "no BC feature");
  c = Good();
  c.bc5 = kTransferDst;  // not sampled
  Check(Ids(Evaluate(c, false)) == "compressed_textures", "BC5 not sampled");

  // The depth format follows native_depth_unorm24.
  c = Good();
  c.d32s8 = kDepthStencilAttachment | kSampledImage;  // no copies
  Check(Ids(Evaluate(c, false)) == "depth_format", "D32S8 without transfer is missing");
  Check(Evaluate(c, true).passed, "D24S8 path ignores D32S8");
  c = Good();
  c.d24s8 = 0;
  Check(Evaluate(c, false).passed, "D32S8 path ignores D24S8 (AMD has none)");
  Check(Ids(Evaluate(c, true)) == "depth_format", "D24S8 path needs D24S8");

  c = Good();
  c.api_version = (1u << 22) | (1u << 12);
  c.scalar_block_layout = false;
  c.d32s8 = 0;
  Check(Ids(Evaluate(c, false)) == "vulkan_1_2,scalar_block_layout,depth_format",
        "every missing requirement is listed in order: " + Ids(Evaluate(c, false)));
}

void TestFake() {
  Check(FakeCapabilities("pass").has_value() && Evaluate(Good(), false).passed, "pass override");
  auto c = FakeCapabilities("missing:depth_format,swapchain");
  Check(c && Ids(Evaluate(*c, false)) == "swapchain,depth_format", "missing list override");
  c = FakeCapabilities("missing:vulkan_driver");
  Check(c && Ids(Evaluate(*c, false)) == "vulkan_driver", "driver override");
  Check(!FakeCapabilities("missing:nonsense"), "unknown id refused");
  Check(!FakeCapabilities("fail"), "unknown spec refused");
}

void TestLaunchArgs() {
  const fs::path dir = fs::path(std::getenv("HOME")) / ".cache" / "project8-native" / "tmp" /
                       "graphics-preflight-launch-args";
  fs::create_directories(dir);
  Check(!LaunchArgsUseDepthUnorm24(dir), "no launch.args: D32S8");
  const auto write = [&](const char* text) { std::ofstream(dir / "launch.args") << text; };
  write("--guest_native_present=true\n# --native_depth_unorm24=true\n");
  Check(!LaunchArgsUseDepthUnorm24(dir), "a comment does not count");
  write("--native_depth_unorm24=true\n");
  Check(LaunchArgsUseDepthUnorm24(dir), "turned on");
  write("--native_depth_unorm24=true\n--native_depth_unorm24=false\n");
  Check(!LaunchArgsUseDepthUnorm24(dir), "the last one wins");
  std::error_code ec;
  fs::remove_all(dir, ec);
}

void TestText() {
  thps::LocalizationCatalog catalog(thps::LauncherEnglishCatalog());
  Check(ProblemText(Evaluate(Good(), false), catalog).empty(), "no text when passed");
  Check(ProblemText(Result{}, catalog).empty(), "no text when not run");
  Capabilities c = Good();
  c.api_version = (1u << 22) | (1u << 12) | 182;
  c.texture_compression_bc = false;
  const std::string text = ProblemText(Evaluate(c, false), catalog);
  Check(text.find("supports Vulkan 1.1.182; the game needs Vulkan 1.2") != std::string::npos,
        "version named: " + text);
  Check(text.find("BC compressed textures") != std::string::npos, "textures named: " + text);
  Check(text.find("Graphics device: Test GPU.") != std::string::npos, "device named: " + text);
  Check(text.find("support report") != std::string::npos, "advice: " + text);
  Check(text.find('{') == std::string::npos && text.find("launcher.") == std::string::npos,
        "every placeholder and key resolves: " + text);
  c = Good();
  c.d24s8 = 0;
  Check(ProblemText(Evaluate(c, true), catalog).find("D24_UNORM_S8_UINT") != std::string::npos,
        "the D24S8 path names its format");
  c.loader = c.device = false;
  const std::string none = ProblemText(Evaluate(c, false), catalog);
  Check(none.find("No Vulkan graphics driver") != std::string::npos &&
            none.find("Graphics device:") == std::string::npos,
        "no driver: no device line: " + none);

  Check(LogLine(Result{}) == "not run", "log: not run");
  Check(LogLine(Evaluate(Good(), false)).rfind("passed (vendor=1002 device=163f api=1.3.289", 0) == 0,
        "log: passed: " + LogLine(Evaluate(Good(), false)));
  Check(LogLine(Evaluate(*FakeCapabilities("missing:swapchain"), false)).rfind("failed: swapchain (", 0) == 0,
        "log: failed");
}

}  // namespace

int main() {
  TestEvaluate();
  TestFake();
  TestLaunchArgs();
  TestText();
  if (g_failures) {
    std::cerr << g_failures << " check(s) failed\n";
    return 1;
  }
  std::cout << "graphics_preflight: ok\n";
  return 0;
}
