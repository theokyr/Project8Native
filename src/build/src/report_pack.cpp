#include "report_pack.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <memory>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#if defined(THPS_P8_SDK_UPSTREAM)
#include <rex/hid/input_system.h>
#include <rex/hid/pad.h>
#else
#include <rex/input/input.h>
#include <rex/input/input_system.h>
#include <rex/graphics/graphics_system.h>
#include <rex/ui/presenter.h>
#endif

#include "guest_call.h"
#include "native_scene_draw.h"
#include "png_writer.h"

#include <bit>

// The two guest-side readers the pack needs, declared here rather than by including dev_cheats.h: that header defines cvars, and a second
// translation unit including it collides on their storage. The definitions live in the TU that owns the cheat surface (thps_p8_app.h/main.cpp).
namespace thps::cheats {
struct Position {
  float x = 0.0f;
  float y = 0.0f;
  float z = 0.0f;
  float w = 0.0f;
};
bool GetLocalSkaterOnGuestThread(std::uint32_t& skater);
bool ReadPosition(std::uint32_t skater, Position& position);
}  // namespace thps::cheats

REXCVAR_DECLARE(bool, thps_dev_surfaces);   // thps_p8_app.h

REXCVAR_DEFINE_UINT32(report_pack_chord_guard_ms, 150, "Dev",
                      "With thps_dev_surfaces (upstream SDK only): keep the SELECT+LB report-pack chord from the title. While both are held, and until each is "
                      "released, the title sees neither; a SELECT pressed alone is held back this many milliseconds so an LB that follows it makes the chord "
                      "without the title having seen a Back press (a SELECT tap shorter than that still reaches the title, late). 0 = the title sees the pad "
                      "as it is (the chord leaks SELECT as Back and opens menu dialogs). Default 150 (host probe 2026-11-20, chord-guard-*.json). No effect without thps_dev_surfaces.");

namespace thps::report_pack {
namespace {

// SELECT and LB, the combination the owner chose: START is deliberately absent so a capture never lands on the pause menu's own button.
#if defined(THPS_P8_SDK_UPSTREAM)
constexpr std::uint16_t kSelect = rex::hid::kPadBack;                    // 0x0020
constexpr std::uint16_t kLeftShoulder = rex::hid::kPadLeftShoulder;      // 0x0100
#else
constexpr std::uint16_t kSelect = rex::input::X_INPUT_GAMEPAD_BACK;            // 0x0020
constexpr std::uint16_t kLeftShoulder = rex::input::X_INPUT_GAMEPAD_LEFT_SHOULDER;   // 0x0100
#endif
constexpr std::uint16_t kCaptureCombination = kSelect | kLeftShoulder;
// Two consecutive polls at 60 Hz: a press a person makes is held for tens of presents, and a one-present glitch is not a press.
constexpr int kRequiredPolls = 2;
constexpr auto kNoticeDuration = std::chrono::seconds(3);

#if defined(THPS_P8_SDK_UPSTREAM)
// The title's view of user 0 while the chord guard is on (report_pack_chord_guard_ms). Runs inside the input system's lock, on whichever thread reads the
// pad for the title (GetState and the pad keystrokes), so it keeps only plain state and never calls back into the input system.
struct ChordGuard {
  std::int64_t hold_ns = 0;
  bool chord = false;               // both were held; stays until both are released, so releasing one first never shows the other as a fresh press
  std::uint16_t previous = 0;       // the raw buttons of the previous read
  std::int64_t select_down_ns = 0;  // when a lone SELECT went down
  std::int64_t tap_until_ns = 0;    // a lone SELECT released inside the hold: shown to the title until then, so the tap is not lost

  void Apply(rex::hid::PadState& state) {
    const std::int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const std::uint16_t raw = state.buttons;
    const bool select = (raw & kSelect) != 0, shoulder = (raw & kLeftShoulder) != 0;
    if (select && shoulder) chord = true;
    if (chord) {
      if (!select && !shoulder) chord = false;
      tap_until_ns = 0;
      state.buttons = static_cast<std::uint16_t>(state.buttons & ~kCaptureCombination);
      previous = raw;
      return;
    }
    if (select) {
      if ((previous & kSelect) == 0) select_down_ns = now;
      if (now - select_down_ns < hold_ns) state.buttons = static_cast<std::uint16_t>(state.buttons & ~kSelect);
    } else if ((previous & kSelect) != 0 && now - select_down_ns < hold_ns) {
      tap_until_ns = now + std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::milliseconds(60)).count();
    }
    if (!select && now < tap_until_ns) state.buttons = static_cast<std::uint16_t>(state.buttons | kSelect);
    previous = raw;
  }
};

// Installed once, from the first poll (before the title has a menu up): the guard only exists with dev surfaces on and a non-zero hold.
void InstallChordGuard(rex::hid::IInputSystem& input) {
  const std::uint32_t hold_ms = REXCVAR_GET(report_pack_chord_guard_ms);
  if (hold_ms == 0) return;
  auto guard = std::make_shared<ChordGuard>();
  guard->hold_ns = std::int64_t(hold_ms) * 1'000'000;
  input.SetTitleStateFilter([guard](std::uint32_t user, rex::hid::PadState& state) {
    if (user == 0) guard->Apply(state);
  });
  REXLOG_INFO("report pack: SELECT+LB chord hidden from the title (lone SELECT held back {} ms)", hold_ms);
}
#endif

std::atomic<bool> g_armed{true}, g_requested{false};
std::atomic<int> g_polls{0}, g_packs{0}, g_notice_pack{0};
std::atomic<std::int64_t> g_notice_until{0};   // steady_clock nanoseconds

// A press: the notice is up for three seconds from now and names the pack that is about to be written.
void ArmNotice() {
  g_notice_pack.store(g_packs.fetch_add(1, std::memory_order_relaxed) + 1, std::memory_order_relaxed);
  g_notice_until.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                           (std::chrono::steady_clock::now() + kNoticeDuration).time_since_epoch()).count(),
                       std::memory_order_relaxed);
}
std::mutex g_state_mutex;
TitleState g_state{};
std::atomic<bool> g_state_pending{false};

std::filesystem::path PackRoot() {
  std::error_code error;
  if (auto* runtime = rex::Runtime::instance(); runtime != nullptr) {
    const auto root = runtime->user_data_root();
    if (!root.empty()) return root / "reports";
  }
  std::error_code ignored;
  auto fallback = std::filesystem::path("reports");
  std::filesystem::create_directories(fallback, ignored);
  return fallback;
}

std::string Timestamp() {
  const auto now = std::chrono::system_clock::now();
  const auto seconds = std::chrono::time_point_cast<std::chrono::seconds>(now);
  const std::time_t time = std::chrono::system_clock::to_time_t(seconds);
  std::tm utc{};
  gmtime_r(&time, &utc);
  char text[32] = {};
  std::strftime(text, sizeof text, "%Y%m%dT%H%M%SZ", &utc);
  return text;
}

std::string RssKilobytes() {
  std::ifstream status("/proc/self/status");
  std::string line;
  while (std::getline(status, line)) {
    if (line.rfind("VmRSS:", 0) != 0) continue;
    return line.substr(6);
  }
  return "unknown";
}

std::string JsonEscape(const std::string& value) {
  std::string out;
  out.reserve(value.size() + 8);
  for (const char c : value) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          char escaped[8];
          std::snprintf(escaped, sizeof escaped, "\\u%04X", static_cast<unsigned>(static_cast<unsigned char>(c)));
          out += escaped;
        } else {
          out += c;
        }
    }
  }
  return out;
}

// A pack is handed to other people, and path-valued cvars (the user data root, the translated set, an adopted legacy root) name the
// reporter's account. "/home/<account>" and "/Users/<account>" are written as "~" so the pack says where things are relative to home
// without saying whose (tools/mirror/check_release_privacy.sh scans the report-pack formats for the same shapes).
std::string ScrubAccountPaths(std::string text) {
  for (const char* root : {"/home/", "/Users/"}) {
    const std::size_t root_length = std::strlen(root);
    for (std::size_t at = text.find(root); at != std::string::npos; at = text.find(root, at + 1)) {
      std::size_t end = at + root_length;
      while (end < text.size() && text[end] != '/' && text[end] != '"' && text[end] != ' ' && text[end] != '\n') ++end;
      if (end == at + root_length) continue;
      text.replace(at, end - at, "~");
    }
  }
  return text;
}

// Every cvar and its current value: a pack is only useful if the run it came from can be recreated, and cvars are the whole of that description here.
void WriteCvars(std::ostream& out) {
  for (const std::string& name : rex::cvar::ListFlags()) {
    std::ostringstream value;
    value << rex::cvar::GetFlagByName(name);
    out << name << '=' << ScrubAccountPaths(value.str()) << '\n';
  }
}

// The checker's marker hash (native_scene_draw.cpp's CheckerPixelArtifact): a packet carrying it is drawn as a checker, not as its own material.
constexpr std::uint64_t kCheckerPixelHash = 0x0C4EC4EC4EC4EC4Eull;

void WriteDraws(std::ostream& out, const thps::native_scene_draw::SceneFrame& scene,
                const std::vector<thps::native_renderer::DrawPacket>& ui) {
  // The resolve destinations this run has recorded (the title renders into these on the 360's GPU: reflections, decals, the inset). A texture with this
  // address is one whose bytes only exist if our own path wrote the destination, so a surface that samples it is the case NEXT calls the rainbow/noise
  // hypothesis - the sampler reads storage this path never filled.
  const auto resolve_targets = thps::native_scene_draw::ResolvedTargets();
  const auto is_resolve_destination = [&resolve_targets](std::uint32_t address) {
    for (const auto& target : resolve_targets)
      if (target.base == address || (target.object != 0u && target.object == address)) return true;
    return false;
  };
  out << "# every packet that composed the captured frame, in draw order\n";
  out << "# kind S=scene U=ui  draw  abi  vs  ps  state(stride/vertices/indices/textures/blend/alpha/depth)  draw_w x draw_h\n";
  const auto row = [&](char kind, const thps::native_renderer::DrawPacket& packet) {
    out << kind << "  " << packet.draw_id << "  abi=" << static_cast<int>(packet.abi) << "  vs=0x" << std::hex << packet.vertex_shader.source_hash
        << "  ps=0x" << packet.pixel_shader.source_hash << std::dec << "  " << packet.stride << '/' << packet.vertices.size() << '/'
        << packet.indices_size() << '/' << packet.textures.size() << '/' << (packet.blend ? 1 : 0) << '/' << (packet.alpha_test ? 1 : 0) << '/'
        << (packet.depth_test ? 1 : 0) << "  " << packet.width << 'x' << packet.height;
    if (packet.pixel_shader.source_hash == kCheckerPixelHash) out << "  CHECKER";
    // A scene draw's depth state: compare, write, and the bias it carries. Two coplanar layers (the Capitol dome's window glow and glass) fight
    // or not on these alone, and the per-pair system-constant log holds only each pair's first draw.
    if (kind == 'S' && packet.depth_test)
      out << "  zfunc=" << int(packet.depth_compare) << " zwrite=" << (packet.depth_write ? 1 : 0) << " bias=" << packet.depth_bias_constant_factor
          << '/' << packet.depth_bias_slope_factor;
    // A UI packet's screen rectangle in output pixels, its first vertex colour and its blend: which batch draws a given HUD element (the
    // flourish under the stance sign that the emulated frame has and ours lacks) is otherwise only a texture hash. Positions map to NDC as the
    // UI vertex program does: x * c154.z - 1, (y * c154.w - 1) * c255.y.
    if (kind == 'U' && (packet.stride == 28 || packet.stride == 36) && packet.vertex_constants.size() > 255u && !packet.vertices.empty()) {
      const float scale_x = std::bit_cast<float>(packet.vertex_constants[154][2]), scale_y = std::bit_cast<float>(packet.vertex_constants[154][3]);
      const float sign_y = std::bit_cast<float>(packet.vertex_constants[255][1]);
      float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
      for (std::size_t v = 0; v + packet.stride <= packet.vertices.size(); v += packet.stride) {
        float px = 0.f, py = 0.f;
        std::memcpy(&px, packet.vertices.data() + v, sizeof(px));
        std::memcpy(&py, packet.vertices.data() + v + 4, sizeof(py));
        const float nx = px * scale_x - 1.f, ny = (py * scale_y - 1.f) * sign_y;
        x0 = std::min(x0, nx); x1 = std::max(x1, nx); y0 = std::min(y0, ny); y1 = std::max(y1, ny);
      }
      // NDC y is up; the rectangle is written top-left origin, as the frame.png reads.
      const auto px_x = [&](float n) { return int((n + 1.f) * 0.5f * float(packet.width)); };
      const auto px_y = [&](float n) { return int((1.f - n) * 0.5f * float(packet.height)); };
      std::uint32_t colour = 0;
      if (packet.vertices.size() >= 20u) std::memcpy(&colour, packet.vertices.data() + 16, sizeof(colour));
      out << "  rect=" << px_x(x0) << ',' << px_y(y1) << '-' << px_x(x1) << ',' << px_y(y0) << "  colour=0x" << std::hex << colour << std::dec
          << "  blendf=" << int(packet.color_blend.source) << ',' << int(packet.color_blend.destination) << ',' << int(packet.color_blend.operation)
          << "  aref=" << packet.alpha_reference;
    }
    // The camera, from the sky/fog vertex program that draws every frame: its ABI packs guest c224..c227 (the view-projection rows) at 7..10.
    // A frame whose main view loses the world but keeps its shadow passes (the zone-barrier blank, run pad-zones1 pack 6) is told apart here:
    // a camera that moved or broke changes these rows; a skipped scene render leaves them as the frame before.
    if (packet.vertex_shader.source_hash == 0xD29F793A3627368Full && packet.vertex_constants.size() > 10u) {
      out << "  camera_c224_c227=";
      for (std::size_t r = 7; r <= 10; ++r)
        for (std::size_t w = 0; w < 4; ++w)
          out << (r == 7 && w == 0 ? "" : ",") << std::bit_cast<float>(packet.vertex_constants[r][w]);
    }
    // The first texture the draw samples, named by shape, format and a content hash of the bytes this path uploaded. A surface that looks wrong rather
    // than absent is usually a texture decoded wrongly, and this is the only field that says which texture the draw actually read.
    // Every texture the packet staged, in binding order, with its shape, format and byte count. The order is the family's slot list, so this is what
    // says whether the diffuse landed where the shader reads it: a family whose slot 0 is a two-channel BC5 normal map is right, and the shirt is white
    // when a later slot is missing or empty. `bytes` against the base size is also how a texture with no mip chain is told from one that has it.
    for (std::size_t index = 0; index < packet.textures.size(); ++index) {
      const auto& texture = packet.textures[index];
      std::uint64_t hash = 1469598103934665603ull;
      const auto bytes = texture.bytes();
      for (const std::uint8_t byte : bytes) hash = (hash ^ byte) * 1099511628211ull;
      std::uint64_t nonzero = 0;
      for (std::size_t i = 0; i < bytes.size(); i += 4u) nonzero += bytes[i] != 0u || bytes[i + 1u] != 0u || bytes[i + 2u] != 0u;
      out << "  tex" << index << '=' << texture.width << 'x' << texture.height << "/fmt" << static_cast<int>(texture.format) << "/row"
          << texture.row_bytes << "/bytes" << bytes.size() << "/mips" << texture.mips.size() << "/nz" << nonzero << "/hash" << std::hex << hash
          << std::dec;
      if (texture.guest_address != 0u) out << "/guest0x" << std::hex << texture.guest_address << std::dec;
      // A texture the guest addresses but this path holds no bytes for: a resolve destination the title renders into on the 360's GPU (reflections,
      // decals, the inset) or a texture whose read failed. That is the one case where a surface can look *wrong* rather than absent - rainbow/static
      // noise where the sampler reads uninitialised storage - so the pack names it instead of leaving it to be guessed from the hash.
      if (texture.guest_address != 0u && bytes.empty()) out << "/empty";
      if (texture.guest_address != 0u && is_resolve_destination(texture.guest_address)) out << "/resolve";
    }
    out << '\n';
  };
  for (const auto& packet : scene) row('S', packet);
  for (const auto& packet : ui) row('U', packet);
}

}  // namespace

bool PollAndTakeRequest() {
  // A request made by a command (`report_capture`, the scripted form of the pad combination) is taken here. It used to be set and never read: only the
  // pad branch below returned true, so every scripted capture was silently dropped and no pack appeared.
  if (g_requested.exchange(false, std::memory_order_acq_rel)) {
    ArmNotice();
    RequestTitleState();
    return true;
  }
  // The pad chord is a dev surface: without thps_dev_surfaces it neither polls nor writes a pack. Cached after the first read
  // (cvars are final once the app is running), so the per-present cost is one bool.
  static const bool dev_surfaces = REXCVAR_GET(thps_dev_surfaces);
  if (!dev_surfaces) return false;
#if defined(THPS_P8_SDK_UPSTREAM)
  // Upstream's input system reads a user's pad without consuming anything the title sees. The raw read: with the chord guard on, the title's own
  // view (GetState) no longer carries the chord.
  auto* input = REX_INTERFACE(rex::hid::IInputSystem);
  if (input == nullptr) return false;
  static const bool guard_installed = (InstallChordGuard(*input), true);
  (void)guard_installed;
  const auto reading = input->GetRawState(0);
  if (!reading) return false;
  const std::uint16_t buttons = reading->buttons;
#else
  auto* runtime = rex::Runtime::instance();
  if (runtime == nullptr) return false;
  auto* input = runtime->input_system();
  if (input == nullptr) return false;
  // The interface the runtime exposes only sets up and shuts down; the state read lives on the implementation, and the UI path is the one meant for a
  // reader that must not consume the guest's own view of the pad.
  auto* system = dynamic_cast<rex::input::InputSystem*>(input);
  if (system == nullptr) return false;
  rex::input::X_INPUT_STATE state{};
  if (system->GetStateForUI(0, &state) != 0) return false;
  const std::uint16_t buttons = state.gamepad.buttons.get();
#endif
  if ((buttons & kCaptureCombination) == kCaptureCombination) {
    if (g_polls.fetch_add(1, std::memory_order_relaxed) + 1 >= kRequiredPolls && g_armed.exchange(false)) {
      ArmNotice();
      RequestTitleState();
      return true;
    }
  } else {
    // Any release re-arms: a capture is one press, never a repeat while held.
    g_polls.store(0, std::memory_order_relaxed);
    g_armed.store(true, std::memory_order_relaxed);
  }
  return false;
}

void RequestCapture() {
  g_requested.store(true, std::memory_order_release);   // the notice is armed when the presenter takes the request
  RequestTitleState();
}

void StartEmulatedCapture() {
  // The emulated reference run (emu_level_run.sh, --gpu_plugin=xenos): the native presenter does not run, so nothing polls the pad
  // combination or takes a `report_capture`. This thread does both and writes the pack from the SDK presenter's own image of the
  // presented guest output (CaptureGuestOutput): frame.png and state.json (the skater's position) as on the native path; the draw
  // lists are empty because there are no native packets. Started once, only when a GPU plugin is configured.
#if defined(THPS_P8_SDK_UPSTREAM)
  // No emulated presenter on this SDK generation (the product loads no graphics driver; the emulated reference run's
  // capture path is not ported, merge doc 7.x triage row 10).
  REXLOG_WARN("report pack (emulated): not available on the upstream SDK generation");
  return;
#else
  static std::atomic<bool> started{false};
  if (started.exchange(true)) return;
  std::thread([] {
    std::uint64_t taken = 0;
    for (;;) {
      std::this_thread::sleep_for(std::chrono::milliseconds(16));
      if (!PollAndTakeRequest()) continue;
      auto* runtime = rex::Runtime::instance();
      auto* graphics = runtime != nullptr ? static_cast<rex::graphics::GraphicsSystem*>(runtime->graphics_system()) : nullptr;
      auto* presenter = graphics != nullptr ? graphics->presenter() : nullptr;
      rex::ui::RawImage image;
      if (presenter == nullptr || !presenter->CaptureGuestOutput(image) || image.width == 0 || image.height == 0) {
        REXLOG_WARN("report pack (emulated): no guest output to capture");
        continue;
      }
      for (int i = 0; i < 25 && g_state_pending.load(std::memory_order_acquire); ++i)   // the skater position, read on the guest thread
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
      std::vector<std::uint8_t> rgba(std::size_t(image.width) * image.height * 4u);
      for (std::uint32_t y = 0; y < image.height; ++y)
        std::memcpy(rgba.data() + std::size_t(y) * image.width * 4u, image.data.data() + std::size_t(y) * image.stride, image.width * 4u);
      const auto folder = Capture(rgba.data(), image.width, image.height, ++taken, {}, {});
      REXLOG_INFO("report pack (emulated): {} ({}x{})", folder, image.width, image.height);
      if (!folder.empty()) thps::native_scene_draw::ArmDrawDump(folder);   // the next matching draw's inputs (and cascades) land in this pack
      // The emulator's own shadow cascades (fetch 14/15), read back from the GPU at the next tutorial-floor draw, for the comparison with the
      // native packs' cascade0/1.png. Runtime flags of our SDK fork; an SDK without them, or without gpu_native_texture_readback, does nothing.
      if (!folder.empty() && rex::cvar::SetFlagByName("gpu_thp8_shadow_readback_folder", folder))
        rex::cvar::SetFlagByName("gpu_thp8_shadow_readback_request", std::to_string(taken));
      // One pack per press: this thread polls every 16 ms, far faster than a present, and a held SELECT+LB re-armed between polls (14
      // packs in five seconds, run emu-pad4). Hold off 1.5 s and drop whatever arrived meanwhile.
      std::this_thread::sleep_for(std::chrono::milliseconds(1500));
      g_requested.store(false, std::memory_order_release);
      g_armed.store(false, std::memory_order_relaxed);
    }
  }).detach();
#endif
}

REXCVAR_DEFINE_COMMAND(report_capture, ([] { thps::report_pack::RequestCapture(); }), "Native",
                       "report_capture - write a report pack now (the pad combination is SELECT+LB held)");

bool NoticeActive() {
  const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  return now < g_notice_until.load(std::memory_order_relaxed);
}
int NoticePackNumber() { return g_notice_pack.load(std::memory_order_relaxed); }

void RequestTitleState() {
  if (g_state_pending.exchange(true, std::memory_order_acq_rel)) return;
  thps::guest_call::Post([] {
    uint32_t skater = 0;
    thps::cheats::Position position;
    const bool ready = thps::cheats::GetLocalSkaterOnGuestThread(skater) && thps::cheats::ReadPosition(skater, position) &&
                       std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z);
    {
      std::lock_guard lock(g_state_mutex);
      g_state = TitleState{ready, position.x, position.y, position.z, skater};
    }
    g_state_pending.store(false, std::memory_order_release);
  });
}

TitleState LastTitleState() {
  std::lock_guard lock(g_state_mutex);
  return g_state;
}

std::string Capture(const std::uint8_t* frame, std::uint32_t width, std::uint32_t height, std::uint64_t present,
                    const thps::native_scene_draw::SceneFrame& scene,
                    const std::vector<thps::native_renderer::DrawPacket>& ui) {
  g_requested.store(false, std::memory_order_release);
  const auto root = PackRoot();
  // The folder carries the number the notice showed, so "pack 7" names one folder; it also keeps two packs taken in the same second apart.
  char number[16];
  std::snprintf(number, sizeof number, "-%02d", NoticePackNumber());
  const auto folder = root / (Timestamp() + number);
  std::error_code error;
  std::filesystem::create_directories(folder, error);
  if (error) {
    REXLOG_WARN("report pack: could not create {}: {}", folder.string(), error.message());
    return {};
  }
  // Everything that depends on this frame or on live state is taken now, on the presenter thread; the PNG encode and the writes - seconds of work,
  // which froze the window and its notice for as long - run on a thread of their own.
  struct Files {
    std::filesystem::path folder;
    std::vector<std::uint8_t> frame;
    std::uint32_t width = 0, height = 0;
    std::vector<std::pair<std::string, std::string>> texts;   // file name, contents
  };
  auto files = std::make_shared<Files>();
  files->folder = folder;
  if (frame != nullptr && width != 0 && height != 0) {
    files->frame.assign(frame, frame + std::size_t(width) * height * 4u);
    files->width = width;
    files->height = height;
  }
  {
    std::ostringstream cvars, draws;
    WriteCvars(cvars);
    WriteDraws(draws, scene, ui);
    files->texts.emplace_back("cvars.txt", cvars.str());
    files->texts.emplace_back("draws.txt", draws.str());
  }
  files->texts.emplace_back("refusals.txt", thps::native_scene_draw::RefusalCensusText());
  files->texts.emplace_back("pairs.txt", thps::native_scene_draw::PairCensusText());
  // The draws that left the scene path without a refusal to name them: never recorded, queue full, or refused admission.
  files->texts.emplace_back("drops.txt", thps::native_scene_draw::DropCensusText());
  const TitleState state = LastTitleState();
  {
    std::ostringstream state_file;
    state_file << "{\n";
    state_file << "  \"captured_utc\": \"" << Timestamp() << "\",\n";
    state_file << "  \"present\": " << present << ",\n";
    state_file << "  \"frame\": {\"width\": " << width << ", \"height\": " << height << ", \"file\": \"frame.png\"},\n";
    state_file << "  \"rss\": \"" << JsonEscape(RssKilobytes()) << "\",\n";
    state_file << "  \"cvars_file\": \"cvars.txt\",\n";
    state_file << "  \"draws_file\": \"draws.txt\",\n";
    state_file << "  \"refusals_file\": \"refusals.txt\",\n";
    state_file << "  \"pairs_file\": \"pairs.txt\",\n";
    state_file << "  \"drops_file\": \"drops.txt\",\n";
    state_file << "  \"scene_packets\": " << scene.size() << ", \"ui_packets\": " << ui.size() << ",\n";
    state_file << "  \"skater\": {\"valid\": " << (state.valid ? "true" : "false") << ", \"address\": " << state.skater << ", \"x\": " << state.x
               << ", \"y\": " << state.y << ", \"z\": " << state.z << "},\n";
    // Named so an agent reading a pack knows what is missing rather than assuming it was captured: the zone/level name, the camera and the career/goal
    // state need title-state readers this build does not have yet (NEXT item 5).
    state_file << "  \"not_captured\": [\"zone\", \"level\", \"camera\", \"career\", \"goal\", \"heading\"],\n";
    state_file << "  \"pad_combination\": \"select+lb (held)\",\n";
    state_file << "  \"format\": \"recomp/notes/report-pack.md\"\n";
    state_file << "}\n";
    files->texts.emplace_back("state.json", state_file.str());
  }
  std::thread([files]() {
    for (const auto& [name, contents] : files->texts) {
      std::ofstream out(files->folder / name, std::ios::binary);
      out << contents;
    }
    if (!files->frame.empty() &&
        !thps::png::WritePngRgba((files->folder / "frame.png").string(), files->frame.data(), files->width, files->height, true))
      REXLOG_WARN("report pack: {} was not written", (files->folder / "frame.png").string());
    REXLOG_INFO("report pack: wrote {}", files->folder.string());
  }).detach();
  return folder.string();
}

}  // namespace thps::report_pack
