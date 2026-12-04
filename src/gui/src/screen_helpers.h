// Small pure helpers for the v1 Profiles / Help / Support / About screens
// (plan M6). Header-only; no RmlUi, no SDL, no clock of their own.

#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace thps {

// A transient one-line message ("Game installed"). One at a time; a newer
// message replaces the old one. Time is a caller-supplied millisecond clock.
class Toast {
 public:
  static constexpr std::int64_t kDefaultMs = 3500;

  void Show(std::string catalog_key, std::int64_t now_ms,
            std::int64_t duration_ms = kDefaultMs) {
    key_ = std::move(catalog_key);
    until_ms_ = now_ms + std::max<std::int64_t>(duration_ms, 0);
  }
  // Empty when nothing is showing.
  [[nodiscard]] const std::string& KeyAt(std::int64_t now_ms) const {
    static const std::string kNone;
    return (!key_.empty() && now_ms < until_ms_) ? key_ : kNone;
  }
  [[nodiscard]] bool VisibleAt(std::int64_t now_ms) const {
    return !KeyAt(now_ms).empty();
  }
  void Clear() { key_.clear(); }

 private:
  std::string key_;
  std::int64_t until_ms_ = 0;
};

// How far through a scrolling box the player is, 0..100. A box that does not
// overflow reads as 0 (there is nothing to scroll).
[[nodiscard]] inline int ScrollPercent(float scroll_top, float scroll_height,
                                       float client_height) {
  const float range = scroll_height - client_height;
  if (!(range > 1.0f)) return 0;
  const float fraction = std::clamp(scroll_top / range, 0.0f, 1.0f);
  return static_cast<int>(fraction * 100.0f + 0.5f);
}

// FNV-1a over bytes. Used only by the scripted test driver to prove the saved
// support report is byte-identical to the previewed one.
[[nodiscard]] inline std::uint64_t Fnv1a64(std::string_view bytes) {
  std::uint64_t hash = 14695981039346656037ull;
  for (const unsigned char c : bytes) {
    hash ^= c;
    hash *= 1099511628211ull;
  }
  return hash;
}

}  // namespace thps
