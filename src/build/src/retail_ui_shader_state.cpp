#include "retail_ui_shader_state.h"

namespace thps8::retail_ui {
ShaderState CaptureShaderState(CheckedRead read, void* context, uint32_t device) noexcept {
  ShaderState out;
  out.device = device;
  if (!read || !device) return out;
  Status failure = Status::Unreadable;
  const auto bytes = [&](uint32_t offset, void* data, size_t count) {
    const uint64_t address = uint64_t(device) + offset;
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
  const auto identities = [&](std::array<uint32_t, 3>& values) {
    constexpr std::array<uint32_t, 3> offsets{12420, 12416, 11536};
    for (size_t i = 0; i < values.size(); ++i) {
      std::array<uint8_t, 4> raw{};
      if (!bytes(offsets[i], raw.data(), raw.size())) return false;
      values[i] = word(raw.data());
    }
    return true;
  };
  std::array<uint32_t, 3> before{}, after{};
  std::array<uint8_t, 4096> bank{};
  if (!identities(before)) { out.status = failure; return out; }
  if (!before[0] || !before[1] || !before[2]) {
    out.status = Status::Missing;
    return out;
  }
  // 823B33A0 writes device + (112 + index) * 16; the adjacent
  // 823B34B0 bank begins at vector 368, bounding this bank to 256.
  if (!bytes(112 * 16, bank.data(), bank.size()) || !identities(after)) {
    out.status = failure;
    return out;
  }
  if (before != after) { out.status = Status::Partial; return out; }
  out.vertex_shader = before[0];
  out.pixel_shader = before[1];
  out.declaration = before[2];
  for (size_t i = 0; i < out.vertex_constants.size(); ++i)
    for (size_t j = 0; j < 4; ++j)
      out.vertex_constants[i][j] = word(bank.data() + i * 16 + j * 4);
  out.status = Status::Complete;
  return out;
}
}  // namespace thps8::retail_ui
