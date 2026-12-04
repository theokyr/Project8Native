#include "retail_ui_draw_capture.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace thps8::retail_ui {
DrawCapture CaptureDraw(CheckedRead read, void* context, DrawRequest request) noexcept {
  DrawCapture out;
  out.request = request;
  if (request.caller_lr == 0x8234fd14) out.kind = DrawKind::TextBatch;
  if (request.caller_lr == 0x82372fe4) out.kind = DrawKind::Sprite;
  if (request.caller_lr == 0x82371868) out.kind = DrawKind::AuxiliaryQuad;
  if (request.caller_lr == 0x8222bf94) out.kind = DrawKind::TexturedRect;
  if (out.kind == DrawKind::Unknown) return out;
  if (!request.device || request.topology != (out.kind == DrawKind::TexturedRect ? 6u : 13u) || !request.vertex_count ||
      request.vertex_count % 4 != 0 ||
      (out.kind == DrawKind::TextBatch &&
       (request.vertex_count > 1024 || request.stride != 28 || request.vertices != 0x827ddb80)) ||
      (out.kind == DrawKind::Sprite &&
       (request.vertex_count != 4 || request.vertices != 0x82803ac8 ||
        (request.stride != 28 && request.stride != 36))) ||
      (out.kind == DrawKind::AuxiliaryQuad &&
       (request.vertex_count != 4 || request.vertices != 0x82803a30 || request.stride != 28)) ||
      (out.kind == DrawKind::TexturedRect &&
       (request.vertex_count != 4 || request.stride != 20 || !request.entry_stack ||
        uint64_t(request.entry_stack) + 96 != request.vertices))) {
    out.status = Status::Malformed;
    return out;
  }
  if (!read) return out;
  Status failure = Status::Unreadable;
  const auto bytes = [&](uint32_t base, uint64_t offset, void* data, size_t count) {
    const uint64_t address = uint64_t(base) + offset;
    if (address > UINT32_MAX || count > uint64_t(UINT32_MAX) + 1 - address) {
      failure = Status::Overflow;
      return false;
    }
    try {
      if (read(context, static_cast<uint32_t>(address), data, count)) return true;
      failure = Status::Unreadable;
    } catch (...) { failure = Status::CallbackException; }
    return false;
  };
  const auto word = [](const uint8_t* p) {
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
  };
  // Coordinate words only; XYZUV rectangles have no stored W. Never copy UV.
  const size_t count = std::min<size_t>(request.vertex_count, out.vertices.size());
  for (size_t i = 0; i < count; ++i) {
    std::array<uint8_t, 16> raw{};
    const size_t coordinate_bytes = out.kind == DrawKind::TexturedRect ? 12 : 16;
    if (!bytes(request.vertices, uint64_t(i) * request.stride, raw.data(), coordinate_bytes)) {
      out.status = failure;
      return out;
    }
    DrawVertex vertex{std::bit_cast<float>(word(raw.data())),
                      std::bit_cast<float>(word(raw.data() + 4)),
                      std::bit_cast<float>(word(raw.data() + 8)),
                      out.kind == DrawKind::TexturedRect ? 1.f : std::bit_cast<float>(word(raw.data() + 12))};
    if (!std::isfinite(vertex.x) || !std::isfinite(vertex.y) ||
        !std::isfinite(vertex.z) || !std::isfinite(vertex.w)) {
      out.status = Status::NonFinite;
      return out;
    }
    out.vertices[out.captured_vertices++] = vertex;
  }
  out.status = count == request.vertex_count ? Status::Complete : Status::Truncated;
  out.scissor_status = Status::Complete;
  // These are device state observations, independent of vertex positions.
  constexpr std::array<uint32_t, 7> offsets{11584, 12400, 12404, 12408, 12412, 10308, 10312};
  for (size_t i = 0; i < offsets.size(); ++i) {
    std::array<uint8_t, 4> raw{};
    if (!bytes(request.device, offsets[i], raw.data(), raw.size())) {
      out.scissor_status = failure;
      break;
    }
    const auto value = word(raw.data());
    if (i == 0) out.scissor_enabled = value;
    else if (i < 5) out.requested_scissor[i - 1] = std::bit_cast<int32_t>(value);
    else if (i == 5) out.packed_scissor_tl = value;
    else out.packed_scissor_br = value;
  }
  return out;
}
}  // namespace thps8::retail_ui
