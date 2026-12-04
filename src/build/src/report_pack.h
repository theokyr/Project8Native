// The report pack: one pad combination captures everything needed to diagnose what the screen shows, as one folder a person can hand over and an agent can
// read. Format and field meanings: recomp/notes/report-pack.md.
//
// The combination is SELECT+LB held (owner, 2026-10-20 - changed from SELECT+START+LB+RB so START never interferes with pausing). Nothing runs in the draw
// hook: the presenter polls the pad on its own thread, and the pack is written from the frame it has already composed.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "native_renderer/draw_packet.h"
#include "native_scene_draw.h"

namespace thps::report_pack {

// Polls the pad for the capture combination and returns true exactly once per press. Safe to call every present from the presenter thread; reading the pad
// through the input system's UI path means the guest's own view of it is untouched.
bool PollAndTakeRequest();

// Requests a capture from anywhere (the `report_capture` cvar command, for tests): the same path the pad combination takes.
void RequestCapture();

// The emulated reference run's pack thread (pad combination and report_capture, frame from the SDK presenter); call once when a GPU
// plugin is configured.
void StartEmulatedCapture();

// Whether the confirmation notice is up: three seconds of wall-clock time from the press, not a count of presents (a level composes ~20 a second, so
// 180 presents held the notice for nine seconds and every new pack restarted it). The presenter draws it through the UI path.
bool NoticeActive();
// The number of the pack the notice confirms: 1 for the run's first pack, and so on - its position in profile/reports/.
int NoticePackNumber();

// Writes the pack for the frame just composed. `frame` is the frame's RGBA readback (`width*height*4` bytes); `packets` are the packets that composed it,
// so the pack can name what drew every part of the image. Returns the folder, or an empty string when no pack could be written.
std::string Capture(const std::uint8_t* frame, std::uint32_t width, std::uint32_t height, std::uint64_t present,
                    const thps::native_scene_draw::SceneFrame& scene,
                    const std::vector<thps::native_renderer::DrawPacket>& ui);

// The title state a pack records, filled by a guest-thread read posted at capture time and read back by the next capture (or by the same one when it has
// already arrived). Kept as plain values so nothing here touches guest memory from the presenter thread.
struct TitleState {
  bool valid = false;
  float x = 0, y = 0, z = 0;
  std::uint32_t skater = 0;
};
void RequestTitleState();
TitleState LastTitleState();

}  // namespace thps::report_pack
