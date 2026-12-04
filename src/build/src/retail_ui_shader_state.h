#pragma once

#include "retail_ui_probe.h"

namespace thps8::retail_ui {

// Pre-submit CPU cache observations. Not CP shader hashes, an atomic snapshot,
// GPU-consumed constants, shader exports, or a source-to-raster transform.
struct ShaderState {
  Status status = Status::Unavailable;
  uint32_t device = 0, vertex_shader = 0, pixel_shader = 0, declaration = 0;
  // Preserve bits, including unused NaNs, signed zero and integer payloads.
  std::array<std::array<uint32_t, 4>, 256> vertex_constants{};
};

// Fixed 4 KiB constant bank, no shader object traversal or guest calls. Identity
// reread detects some mutation but cannot exclude ABA or constant-only writes.
// Failure discards the entire candidate; no partial bank is exposed as valid.
ShaderState CaptureShaderState(CheckedRead read, void* context, uint32_t device) noexcept;

}  // namespace thps8::retail_ui
