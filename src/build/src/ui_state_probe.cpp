#include "ui_state_probe.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>

#include <rex/logging.h>
#include <rex/memory.h>

#include "recomp/facts_xenos_registers.h"

namespace thps::ui_state {
namespace {

std::atomic<int> g_stage{0};  // 0 = nothing yet, 1 = one sample, 2 = diffed
std::uint32_t g_panel[kWordCount] = {};
std::uint32_t g_text[kWordCount] = {};
bool g_first_was_panel = false;

void Grab(std::uint32_t* out, const std::uint8_t* device) {
  std::memcpy(out, device + kBlockBase, sizeof(std::uint32_t) * kWordCount);
}

// A big-endian float at `offset` within one 28-byte guest vertex.
float GuestFloat(const std::uint8_t* vertex, int offset) {
  const std::uint8_t* q = vertex + offset;
  const std::uint32_t bits =
      (std::uint32_t(q[0]) << 24) | (std::uint32_t(q[1]) << 16) | (std::uint32_t(q[2]) << 8) | std::uint32_t(q[3]);
  float value = 0.f;
  std::memcpy(&value, &bits, sizeof(value));
  return value;
}

// Log a differing word under each Xenos layout, so it can be recognised without guessing. Every field is printed for every
// differing word; a word that is genuinely RB_COLORCONTROL will read as a sane alpha function with a sane enable, and one that
// is something else will not, which is how the mapping gets established.
void Decode(std::uint32_t offset, std::uint32_t panel, std::uint32_t text) {
  using namespace thps::xenos;
  REXLOG_INFO("ui state diff +{:04X}: panel={:08X} text={:08X}", offset, panel, text);
  REXLOG_INFO("  as RB_COLORCONTROL: alpha_func={} alpha_test_enable={} alpha_to_mask_enable={}",
              color_control_alpha_func(text), color_control_alpha_test_enable(text),
              color_control_alpha_to_mask_enable(text));
  REXLOG_INFO("  as RB_COLOR_MASK:   rt0 r={} g={} b={} a={}", color_mask_write(text, 0, 0), color_mask_write(text, 0, 1),
              color_mask_write(text, 0, 2), color_mask_write(text, 0, 3));
  REXLOG_INFO("  as RB_BLENDCONTROL: color_src={} color_op={} color_dst={} alpha_src={} alpha_op={} alpha_dst={}",
              blend_color_src(text), blend_color_op(text), blend_color_dst(text), blend_alpha_src(text),
              blend_alpha_op(text), blend_alpha_dst(text));
}

}  // namespace

void Reset() {
  g_stage.store(0);
  g_first_was_panel = false;
}

void ProbeCommit(const std::uint8_t* device, std::uint32_t caller_lr, rex::memory::Memory* memory) {
  if (device == nullptr) return;
  // The five pending slots `sub_823B3DF8` flushes. A slot holds a pointer when that state is pending; the commit copies it into
  // the device shadow and clears the slot, so a non-null slot *is* a dirty bit.
  struct Slot {
    std::uint32_t pointer_offset;   // in the device
    std::uint32_t shadow_offset;    // where the commit copies it to
    std::uint32_t bytes;            // how much it copies
  };
  static constexpr Slot kSlots[5] = {
      {0, 1792, 16384},   // vertex constant bank,  sub_823C1B28
      {8, 5888, 17408},   // pixel constant bank,   sub_823C1B28
      {16, 0, 0},         // unknown,               sub_823C28D8 (size is a sub_823C28D8 argument)
      {24, 0, 0},         // unknown,               sub_823C1560
      {32, 0, 0},         // unknown,               sub_823C1560
  };
  std::uint32_t mask = 0;
  for (int i = 0; i < 5; ++i) {
    // `sub_823B3DF8` loads these with `ld r11,0(r31)` - 64-bit - so a 4-byte read would take the low half and look like garbage.
    std::uint64_t pointer = 0;
    std::memcpy(&pointer, device + kSlots[i].pointer_offset, sizeof(pointer));
    if (pointer != 0) mask |= 1u << i;
  }
  static std::atomic<std::uint32_t> commits{0};
  const std::uint32_t n = commits.fetch_add(1, std::memory_order_relaxed);
  // Log the mask for the first commits of each distinct value, then stop: the point is to see which slots carry state and what
  // they hold, not to trace every draw.
  static std::atomic<std::uint32_t> seen{0xFFFFFFFFu};
  const std::uint32_t previous = seen.exchange(mask, std::memory_order_relaxed);
  // Log on a mask change *and* periodically: the first call in a run happens before the device is populated, so logging only the
  // first call shows garbage and logging only changes shows one line. Both were tried.
  const bool changed = previous != mask;
  // Called from DrawPrimitiveUP's entry, so this now runs per draw: report the call count alongside the mask, and sample on a
  // change plus periodically. The count is the comparison the commit hook could not give.
  const bool periodic = n == 0 || (n % 20000) == 0;
  if ((!changed && !periodic) || n > 200000) return;
  REXLOG_INFO("ui commit: mask={:02X} caller={:08X} ({}) commit #{}", mask, caller_lr,
              mask == 0 ? "nothing pending" : "pending slots below", n);
  for (int i = 0; i < 5; ++i) {
    if ((mask & (1u << i)) == 0) continue;
    std::uint64_t pointer = 0;
    std::memcpy(&pointer, device + kSlots[i].pointer_offset, sizeof(pointer));
    // The pending block is guest memory; the device holds its address. Read the first words through the same device pointer's
    // address space is not possible here (this file has no Memory), so log the address and let the caller resolve it.
    REXLOG_INFO("  slot {} (device+{}): pending={:016X} -> shadow+{} bytes={}", i, kSlots[i].pointer_offset, pointer,
                kSlots[i].shadow_offset, kSlots[i].bytes);
    // Peek at the pending block. Its first words are the state that is about to be committed, which is what the per-batch state
    // has to come from; a slot carrying few, small values is a state block, one carrying floats is a constant bank.
    //
    // The slot values are logged raw and never dereferenced. Two attempts to read the pointed-to block crashed the process on the
    // second draw of the run (one log line, no frames): the values are not pointers we can resolve - `0xFEFFFFFFFFFFFFFF` is
    // -0x0100000000000001 in two's complement, which is not a host or a guest address. So the offsets `+0, +8, +16, +24, +32` hold
    // something other than the pending blocks, or the 64-bit read spans two 32-bit fields. Recording the raw values is the honest
    // output; the layout needs the storing instruction, not a guess.
  }
}

namespace {

// The device field `sub_823C28D8` reads its shadow pointer from.
constexpr std::uint32_t kShadowPointerOffset = 12420;
constexpr std::uint32_t kShadowWords = 512;

std::uint32_t g_shadow_panel[kShadowWords] = {};
std::uint32_t g_shadow_text[kShadowWords] = {};
std::atomic<int> g_shadow_stage{0};
bool g_shadow_first_panel = false;

}  // namespace

void ProbeShadow(const std::uint8_t* device, bool text_like, rex::memory::Memory* memory) {
  if (device == nullptr || memory == nullptr) return;
  const int stage = g_shadow_stage.load(std::memory_order_relaxed);
  if (stage >= 2) return;
  // The shadow is a guest address held in the device.
  std::uint32_t shadow_address = 0;
  std::memcpy(&shadow_address, device + kShadowPointerOffset, sizeof(shadow_address));
  if (shadow_address == 0) return;
  const std::uint8_t* shadow = memory->TranslateVirtual<const std::uint8_t*>(shadow_address);
  if (shadow == nullptr) return;
  if (stage == 0) {
    std::memcpy(text_like ? g_shadow_text : g_shadow_panel, shadow, sizeof(std::uint32_t) * kShadowWords);
    g_shadow_first_panel = !text_like;
    g_shadow_stage.store(1);
    REXLOG_INFO("ui shadow probe: first sample is a {} draw (shadow={:08X}, {} words)", text_like ? "text" : "panel",
                shadow_address, kShadowWords);
    return;
  }
  if (g_shadow_first_panel == text_like) return;
  std::memcpy(text_like ? g_shadow_text : g_shadow_panel, shadow, sizeof(std::uint32_t) * kShadowWords);
  g_shadow_stage.store(2);
  std::uint32_t differing = 0, logged = 0;
  for (std::uint32_t k = 0; k < kShadowWords; ++k) {
    if (g_shadow_panel[k] == g_shadow_text[k]) continue;
    ++differing;
    if (logged >= 24) continue;
    ++logged;
    using namespace thps::xenos;
    const std::uint32_t value = g_shadow_text[k];
    REXLOG_INFO("ui shadow diff +{:04X}: panel={:08X} text={:08X}", k * 4u, g_shadow_panel[k], value);
    REXLOG_INFO("   as RB_COLORCONTROL alpha_func={} alpha_test_enable={} to_mask={}",
                color_control_alpha_func(value), color_control_alpha_test_enable(value),
                color_control_alpha_to_mask_enable(value));
    REXLOG_INFO("   as RB_COLOR_MASK rt0 r={} g={} b={} a={}", color_mask_write(value, 0, 0), color_mask_write(value, 0, 1),
                color_mask_write(value, 0, 2), color_mask_write(value, 0, 3));
    REXLOG_INFO("   as RB_BLENDCONTROL color_src={} color_op={} color_dst={} alpha_src={} alpha_op={} alpha_dst={}",
                blend_color_src(value), blend_color_op(value), blend_color_dst(value), blend_alpha_src(value),
                blend_alpha_op(value), blend_alpha_dst(value));
  }
  REXLOG_INFO("ui shadow probe: diff complete, {} of {} words differ", differing, kShadowWords);
}

bool IsTextLike(const std::uint8_t* source, std::uint32_t count) {
  if (source == nullptr || count == 0) return false;
  const std::uint8_t alpha = source[16];
  float u0 = 1e9f, v0 = 1e9f, u1 = -1e9f, v1 = -1e9f;
  for (std::uint32_t vertex = 0; vertex < count; ++vertex) {
    const std::uint8_t* base = source + vertex * 28u;
    const float u = GuestFloat(base, 20), v = GuestFloat(base, 24);
    u0 = std::min(u0, u); u1 = std::max(u1, u);
    v0 = std::min(v0, v); v1 = std::max(v1, v);
  }
  const bool panel_uvs = u0 <= 0.001f && v0 <= 0.001f && u1 >= 0.999f && v1 >= 0.999f;
  return alpha >= 0xC0u && !panel_uvs;
}

void Probe(bool text_like, const std::uint8_t* device) {
  if (device == nullptr) return;
  const int stage = g_stage.load(std::memory_order_relaxed);
  if (stage >= 2) return;
  if (stage == 0) {
    // First sample of either kind. Which arrives first depends on the route, so record which it was and wait for the other.
    if (text_like) {
      Grab(g_text, device);
    } else {
      Grab(g_panel, device);
    }
    g_first_was_panel = !text_like;
    g_stage.store(1);
    REXLOG_INFO("ui state probe: first sample is a {} batch ({} words from device +{:04X}, device={:p})",
                text_like ? "text" : "panel", kWordCount, kBlockBase, static_cast<const void*>(device));
    // A zero-filled sample means this draw's device pointer is not the one the panel used, or does not translate. Printing the
    // first word tells the two apart immediately: a real block has non-zero state at +2C00's neighbours.
    std::uint32_t first = 0;
    std::memcpy(&first, device + kBlockBase, sizeof(first));
    REXLOG_INFO("ui state probe: first word at +{:04X} = {:08X}", kBlockBase, first);
    return;
  }
  // Stage 1: only the other kind completes the pair.
  if (g_first_was_panel == text_like) return;
  if (text_like) {
    Grab(g_text, device);
  } else {
    Grab(g_panel, device);
  }
  {
    std::uint32_t text_first = 0, panel_first = 0;
    std::memcpy(&text_first, g_text, sizeof(text_first));
    std::memcpy(&panel_first, g_panel, sizeof(panel_first));
    REXLOG_INFO("ui state probe: paired panel first word={:08X} text first word={:08X} (device={:p})", panel_first,
                text_first, static_cast<const void*>(device));
  }
  g_stage.store(2);
  std::uint32_t differing = 0, logged = 0;
  for (std::uint32_t k = 0; k < kWordCount; ++k) {
    if (g_panel[k] == g_text[k]) continue;
    ++differing;
    // Cap the decode so a wide window cannot flood the log; the count still covers every word.
    if (logged < 40) {
      ++logged;
      Decode(kBlockBase + k * 4u, g_panel[k], g_text[k]);
    }
  }
  REXLOG_INFO("ui state probe: panel-vs-text diff complete, {} of {} words differ ({} decoded)", differing, kWordCount,
              logged);
}

}  // namespace thps::ui_state
