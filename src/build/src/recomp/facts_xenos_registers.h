// Xenos hardware render-state registers, as field extractors.
//
// The guest D3D9-X runtime shadows GPU state in its device object, and that block is packed rather than indexed by D3DRS_*
// value, so reading a state out of it needs the hardware layout. These extractors are transcribed from Xenia's register
// definitions (`src/xenia/gpu/registers.h`: RB_COLORCONTROL, RB_COLOR_MASK, RB_BLENDCONTROL). The transcription, its source
// path, and the evidence from this title's own state dump are in `recomp/facts/xenos-register-state-layout.md`.
//
// Field names and bit positions match the hardware so a reader can check them against that document. Nothing here assumes
// *where* in the guest device a state is stored - that is what `ui_state_probe` measures.
#pragma once

#include <cstdint>

namespace thps::xenos {

// RB_COLORCONTROL - the alpha test. The alpha reference value is not in this register.
inline std::uint32_t color_control_alpha_func(std::uint32_t v) { return v & 0x7u; }             // bits 0-2
inline std::uint32_t color_control_alpha_test_enable(std::uint32_t v) { return (v >> 3) & 0x1u; }  // bit 3
inline std::uint32_t color_control_alpha_to_mask_enable(std::uint32_t v) { return (v >> 4) & 0x1u; }  // bit 4

// RB_COLOR_MASK - four write-enable bits per render target, starting at bit 0. channel: 0=R, 1=G, 2=B, 3=A.
inline std::uint32_t color_mask_write(std::uint32_t v, unsigned render_target, unsigned channel) {
  return (v >> (render_target * 4u + channel)) & 0x1u;
}

// RB_BLENDCONTROL[0-3] - colour and alpha factors are separate, as on the hardware.
inline std::uint32_t blend_color_src(std::uint32_t v) { return v & 0x1Fu; }          // bits 0-4
inline std::uint32_t blend_color_op(std::uint32_t v) { return (v >> 5) & 0x7u; }     // bits 5-7
inline std::uint32_t blend_color_dst(std::uint32_t v) { return (v >> 8) & 0x1Fu; }   // bits 8-12
inline std::uint32_t blend_alpha_src(std::uint32_t v) { return (v >> 16) & 0x1Fu; }  // bits 16-20
inline std::uint32_t blend_alpha_op(std::uint32_t v) { return (v >> 21) & 0x7u; }    // bits 21-23
inline std::uint32_t blend_alpha_dst(std::uint32_t v) { return (v >> 24) & 0x1Fu; }  // bits 24-28

}  // namespace thps::xenos
