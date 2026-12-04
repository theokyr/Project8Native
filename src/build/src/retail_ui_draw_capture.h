#pragma once

#include "retail_ui_probe.h"

namespace thps8::retail_ui {

enum class DrawKind { Unknown, TextBatch, Sprite, AuxiliaryQuad, TexturedRect };
struct DrawRequest {
  uint32_t caller_lr = 0, device = 0, topology = 0;
  uint32_t vertex_count = 0, vertices = 0, stride = 0;
  uint32_t entry_stack = 0;
};
struct DrawVertex { float x = 0, y = 0, z = 0, w = 0; };
// TexturedRect source is XYZUV: w=1 is a host placeholder, not a copied word.
struct DrawCapture {
  Status status = Status::Unavailable, scissor_status = Status::Unavailable;
  DrawKind kind = DrawKind::Unknown;
  DrawRequest request;
  uint32_t scissor_enabled = 0, packed_scissor_tl = 0, packed_scissor_br = 0;
  std::array<int32_t, 4> requested_scissor{};
  std::array<DrawVertex, 256> vertices{};
  size_t captured_vertices = 0;
};

// Copies final CPU-side vertices BEFORE the submit function can allocate,
// reenter, or reuse scratch. GPU clipping/presentation and widget ownership are
// not proved by this observation. Text batches may contain several elements.
DrawCapture CaptureDraw(CheckedRead read, void* context, DrawRequest request) noexcept;

// Diagnostic bridge implementation only; arming is tied to the bounded V275
// settings observations, not a claim that a subsequent draw belongs to them.
void ArmDrawCapture(uint32_t observation_sequence, uint32_t root_id = 0) noexcept;
uint64_t EnterObservedCommandDraw(uint32_t observation_sequence) noexcept;
void LeaveObservedCommandDraw(uint64_t previous) noexcept;

}  // namespace thps8::retail_ui
