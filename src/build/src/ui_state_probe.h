// Panel-versus-text diff of the guest's packed render-state block.
//
// The title's panels carry vertex alpha 0x00 and are invisible or fading overlays on hardware, but every packet currently gets
// the same blend/alpha-test state, so they render opaque and cover the text. Taking each batch's state from the guest at draw
// time is the fix, and that needs to know *where* in the device object each state lives.
//
// This probe answers that by measurement rather than by inference: it records the state block for one panel draw and one text
// draw, diffs them word by word, and decodes each differing word under the Xenos register layouts documented in
// `recomp/facts/xenos-register-state-layout.md`. Nothing here is on the render path; the presenter calls Probe() per batch and
// the whole thing costs one memcpy per draw until both samples are taken.
//
// It is deliberately its own translation unit: the hook file is large and had been edited with brace-counted text surgery, which
// broke it three times. A plain call from the hook makes failures local and visible.
#pragma once

#include <cstdint>

namespace rex::memory {
class Memory;
}

namespace thps::ui_state {

// How many words of the state block are sampled, starting at kBlockBase.
// Device-relative start of the sampled window and how many words to take.
//
// The first attempt used 0x2C00 for 64 words and produced only `panel=<nonzero> text=00000000`: the area is not the state shadow,
// and a search of 121 MiB of recompiled sources found no device-relative store at +11308 at all. The window now spans everything
// between the vertex constant bank (112*16 = 0x700) and RT0 (3042*4 = 0x2F88), which is where a D3D9 device keeps its state block
// and which the first window never covered.
inline constexpr std::uint32_t kBlockBase = 0x700;
inline constexpr std::uint32_t kWordCount = (0x2F88 - 0x700) / 4;

// Is this batch text rather than a panel? Text carries an opaque vertex colour (alpha >= 0xC0) and UVs that address a
// sub-rectangle of its sheet; a panel carries a low or zero alpha and often the whole 0..1 sheet. The guest vertex is big-endian
// `x, y, z, w, colour, u, v` at 28 bytes: the colour's first byte is the alpha and u/v are at 20/24.
//
// This lives here rather than in the hook so the classification has one definition. It previously had two, and the frame-side
// copy read the alpha from the wrong offset after the snapshot's byte swap, which classified every text batch as a panel.
bool IsTextLike(const std::uint8_t* source, std::uint32_t count);

// Record `device` for this draw. `text_like` selects which sample this draw can fill: the first panel and the first text batch,
// in either order. Logs the diff once both are present.
void Probe(bool text_like, const std::uint8_t* device);

// Observe D3D's pending-state commit, `sub_823B3DF8`, at entry.
//
// That is the flush the lazy-state model needs to be read from: its body loads five pending pointers from the device at
// `+0, +8, +16, +24, +32`, copies each non-null one into a device shadow, and clears the pointer. The two that are already
// identified are `+0` -> `device+1792` (16384 bytes: the vertex constant bank) and `+8` -> `device+5888` (17408 bytes: the pixel
// constant bank), both through `sub_823C1B28`; `+16` goes through `sub_823C28D8` and `+24`/`+32` through `sub_823C1560`.
//
// Logging which pointers are non-null gives the dirty mask, and peeking at each pending block gives the storage layout of whatever
// set those bits - which is how the batch's blend/alpha state gets found. Read-only: it never writes to the device.
// `caller_lr` identifies which of `sub_823B3DF8`'s callers this is: several call it, and only the draw path passes the D3D
// device in r3.
void ProbeCommit(const std::uint8_t* device, std::uint32_t caller_lr, rex::memory::Memory* memory);

// Sample the device's register shadow for one panel draw and one text draw and diff it.
//
// `sub_823C28D8` - the flush for pending slot 2 - reads its state through `*(device+12420)`, so that pointer plus an offset is where
// the values selected by a dirty bit actually live. Rather than decode 500 lines of that flush to find which bit is
// RB_BLENDCONTROL, this dumps the shadow for a panel and for a text batch and diffs it: the entries that differ between those two
// draws *are* the per-batch state, and decoding each one through the Xenos layouts says which register it is. Nothing is assumed
// about the bit mapping.
void ProbeShadow(const std::uint8_t* device, bool text_like, rex::memory::Memory* memory);

// Forget both samples, for a run that wants a fresh diff.
void Reset();

}  // namespace thps::ui_state
