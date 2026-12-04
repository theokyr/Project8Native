// Fork header name on the upstream SDK: the fork's process-wide audio output gain (rex::audio::Get/SetOutputGain,
// fork 13ada214) is upstream's live setting apu.gain (f64, 0..4, refuses values out of range).
#pragma once
#include <charconv>
#include <cmath>
#include <format>
#include <string>

#include <rex/setting.h>
#include <rex/settings_registry.h>
#if defined(__APPLE__)
#include "common/float_from_chars.h"  // thps_p8's include path has recomp/
#endif

namespace rex::audio {

inline float GetOutputGain() {
  auto found = REX_SETTINGS().Find("apu.gain");
  if (!found || *found == nullptr) return std::nanf("");
  const std::string text = (*found)->GetText();
  double value = 0.0;
#if defined(__APPLE__)
  // Apple libc++'s floating-point std::from_chars is macOS 26.0+; the package supports 14.0 (same grammar and result).
  const auto parsed = thps::text::FloatFromChars(text.data(), text.data() + text.size(), value);
#else
  const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
#endif
  return parsed.ec == std::errc() ? static_cast<float>(value) : std::nanf("");
}

// NaN and negative values silence the output on the fork; upstream refuses them, which leaves the gain as it was
// (the caller reads it back and sees that).
inline void SetOutputGain(float gain) {
  if (!std::isfinite(gain) || gain < 0.0f) gain = 0.0f;
  (void)REX_SETTINGS().SetText("apu.gain", std::format("{}", static_cast<double>(gain)));
}

}  // namespace rex::audio
