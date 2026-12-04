#pragma once

#include <array>
#include <cstdint>

namespace thps8::geometry {

// These deliberately separate coordinate spaces even when their representation
// is identical. Callers must cross an explicit transform before mixing them.
struct RequestedOutputExtent {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
};

struct DrawablePixelExtent {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
};

struct RenderPixelExtent {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
};

// Allocation padding is storage only, never composition or pointer space.
struct PaddedRenderPixelExtent {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
};

struct RenderAlignment {
  std::uint32_t x = 1;
  std::uint32_t y = 1;
};

// Half-open integer raster bounds, independent of the camera viewport.
struct RenderScissorRect {
  std::uint32_t x = 0;
  std::uint32_t y = 0;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
};

struct RenderViewportRect {
  std::uint32_t x = 0;
  std::uint32_t y = 0;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
};

struct LogicalWindowExtent {
  double width = 0.0;
  double height = 0.0;
};

struct AuthoredUiExtent {
  double width = 0.0;
  double height = 0.0;
};

struct OutputPixelPoint {
  double x = 0.0;
  double y = 0.0;
};

struct ContentPixelPoint {
  double x = 0.0;
  double y = 0.0;
};

struct RenderPixelPoint {
  double x = 0.0;
  double y = 0.0;
};

struct LogicalWindowPoint {
  double x = 0.0;
  double y = 0.0;
};

struct AuthoredUiPoint {
  double x = 0.0;
  double y = 0.0;
};

// Normalized player-local viewport units. The geometric far edge is 1;
// pointer ownership is half-open [0, 1) on each axis.
struct PlayerViewportPoint {
  double x = 0.0;
  double y = 0.0;
};

struct OutputPixelRect {
  OutputPixelPoint origin;
  double width = 0.0;
  double height = 0.0;
};

struct BarInsets {
  double left = 0.0;
  double top = 0.0;
  double right = 0.0;
  double bottom = 0.0;
};

struct DpiScale {
  double x = 1.0;
  double y = 1.0;
};

enum class AspectPolicy : std::uint8_t {
  Auto,
  Ratio4x3,
  Ratio16x10,
  Ratio16x9,
  Ratio21x9,
  Ratio32x9,
  // Stretch composes at 16:9 and then independently scales each axis to fill.
  Stretch,
};

enum class GeometryValidation : std::uint8_t {
  Valid,
  ZeroRequestedOutputExtent,
  ZeroDrawableExtent,
  InvalidDpiScale,
  InvalidRenderScale,
  InvalidAuthoredUiExtent,
  InvalidAspectPolicy,
  RenderExtentOverflow,
  InvalidRenderAlignment,
  PaddedRenderExtentOverflow,
  InvalidPlayerLayout,
  InsufficientSplitRenderExtent,
};

enum class PlayerLayout : std::uint8_t {
  Single,
  TopBottom,
  LeftRight,
};

enum class PointerMappingStatus : std::uint8_t {
  Mapped,
  OutsideContent,
};

struct FrameGeometryRequest {
  RequestedOutputExtent requested_output;
  DrawablePixelExtent drawable;
  AspectPolicy aspect = AspectPolicy::Auto;
  double render_scale = 1.0;
  DpiScale dpi;
  AuthoredUiExtent authored_ui;
  RenderAlignment render_alignment{};
  PlayerLayout player_layout = PlayerLayout::Single;
};

struct PointerToUiResult {
  PointerMappingStatus status = PointerMappingStatus::OutsideContent;
  AuthoredUiPoint point;
};

struct PointerToRenderResult {
  PointerMappingStatus status = PointerMappingStatus::OutsideContent;
  RenderPixelPoint point;
};

struct PointerToPlayerResult {
  PointerMappingStatus status = PointerMappingStatus::OutsideContent;
  std::uint32_t player = 0;  // Valid only when status is Mapped.
  PlayerViewportPoint point;
};

struct PlayerViewportGeometry {
  OutputPixelRect output_rect;
  RenderViewportRect render_rect;
  // Undistorted camera aspect, including the split but excluding padding.
  double composition_aspect = 0.0;

  [[nodiscard]] OutputPixelPoint PlayerToOutput(
      PlayerViewportPoint point) const noexcept;
  [[nodiscard]] PlayerViewportPoint OutputToPlayer(
      OutputPixelPoint point) const noexcept;
};

struct FrameGeometry {
  RequestedOutputExtent requested_output;
  DrawablePixelExtent drawable;
  OutputPixelRect drawable_rect;
  OutputPixelRect viewport_rect;
  OutputPixelRect content_rect;
  BarInsets bars;
  RenderPixelExtent active_render;
  PaddedRenderPixelExtent padded_render;
  LogicalWindowExtent logical_window;
  AuthoredUiExtent authored_ui;
  AspectPolicy aspect = AspectPolicy::Auto;
  // The undistorted composition aspect. For Stretch this remains 16:9 even
  // though content_rect fills a differently shaped drawable.
  double composition_aspect = 0.0;
  double requested_render_scale = 1.0;
  double effective_render_scale_x = 1.0;
  double effective_render_scale_y = 1.0;
  DpiScale dpi;
  PlayerLayout player_layout = PlayerLayout::Single;
  std::uint32_t player_count = 0;
  std::array<PlayerViewportGeometry, 2> players{};

  [[nodiscard]] ContentPixelPoint OutputToContent(
      OutputPixelPoint point) const noexcept;
  [[nodiscard]] OutputPixelPoint ContentToOutput(
      ContentPixelPoint point) const noexcept;
  [[nodiscard]] RenderPixelPoint ContentToRender(
      ContentPixelPoint point) const noexcept;
  [[nodiscard]] ContentPixelPoint RenderToContent(
      RenderPixelPoint point) const noexcept;
  [[nodiscard]] AuthoredUiPoint ContentToUi(
      ContentPixelPoint point) const noexcept;
  [[nodiscard]] ContentPixelPoint UiToContent(
      AuthoredUiPoint point) const noexcept;
  [[nodiscard]] LogicalWindowPoint OutputToLogical(
      OutputPixelPoint point) const noexcept;
  [[nodiscard]] OutputPixelPoint LogicalToOutput(
      LogicalWindowPoint point) const noexcept;

  [[nodiscard]] OutputPixelPoint RenderToOutput(
      RenderPixelPoint point) const noexcept;
  [[nodiscard]] OutputPixelPoint UiToOutput(
      AuthoredUiPoint point) const noexcept;
  [[nodiscard]] PointerToRenderResult MapPointerToRender(
      OutputPixelPoint point) const noexcept;
  [[nodiscard]] PointerToUiResult MapPointerToUi(
      OutputPixelPoint point) const noexcept;
  [[nodiscard]] bool ContainsContent(OutputPixelPoint point) const noexcept;

  // Clip an output-space scissor to content, then floor its near edges and
  // ceil its far edges to conservatively cover touched active raster pixels.
  // Invalid, empty and bar-only rectangles return an empty scissor. Padding
  // never becomes drawable; this operation does not modify viewport_rect.
  [[nodiscard]] RenderScissorRect OutputScissorToRender(
      OutputPixelRect rect) const noexcept;

  // Player ownership excludes the far surface edges and bars. A shared seam
  // belongs to player 1 (bottom/right); it can never map to both players.
  [[nodiscard]] PointerToPlayerResult MapPointerToPlayer(
      OutputPixelPoint point) const noexcept;
  // Absolute active-raster coordinates, clipped to the selected player's
  // viewport after conservative rounding. Invalid player IDs return empty.
  [[nodiscard]] RenderScissorRect OutputScissorToPlayerRender(
      std::uint32_t player, OutputPixelRect rect) const noexcept;
};

struct FrameGeometryResult {
  GeometryValidation validation = GeometryValidation::ZeroRequestedOutputExtent;
  FrameGeometry geometry;

  [[nodiscard]] explicit operator bool() const noexcept {
    return validation == GeometryValidation::Valid;
  }
};

// Pure and deterministic. Fixed-aspect fits retain fractional half-pixel bar
// edges; only the active render allocation is rounded, half upward, to pixels.
// Splits partition the active raster at floor(extent / 2), giving an odd extra
// pixel to bottom/right. Output seams follow those exact raster boundaries.
[[nodiscard]] FrameGeometryResult BuildFrameGeometry(
    const FrameGeometryRequest& request) noexcept;

}  // namespace thps8::geometry
