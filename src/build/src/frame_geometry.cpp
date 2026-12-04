#include "frame_geometry.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace thps8::geometry {
namespace {

double CompositionAspect(AspectPolicy policy, double drawable_aspect) noexcept {
  switch (policy) {
    case AspectPolicy::Auto:
      return drawable_aspect;
    case AspectPolicy::Ratio4x3:
      return 4.0 / 3.0;
    case AspectPolicy::Ratio16x10:
      return 16.0 / 10.0;
    case AspectPolicy::Ratio16x9:
    case AspectPolicy::Stretch:
      return 16.0 / 9.0;
    case AspectPolicy::Ratio21x9:
      return 21.0 / 9.0;
    case AspectPolicy::Ratio32x9:
      return 32.0 / 9.0;
  }
  return drawable_aspect;
}

bool PositiveFinite(double value) noexcept {
  return std::isfinite(value) && value > 0.0;
}

bool KnownAspectPolicy(AspectPolicy policy) noexcept {
  switch (policy) {
    case AspectPolicy::Auto:
    case AspectPolicy::Ratio4x3:
    case AspectPolicy::Ratio16x10:
    case AspectPolicy::Ratio16x9:
    case AspectPolicy::Ratio21x9:
    case AspectPolicy::Ratio32x9:
    case AspectPolicy::Stretch:
      return true;
  }
  return false;
}

bool RoundExtent(double value, std::uint32_t* result) noexcept {
  constexpr double maximum =
      static_cast<double>(std::numeric_limits<std::uint32_t>::max());
  if (!std::isfinite(value)) {
    return false;
  }
  const double rounded = std::floor(value + 0.5);
  if (rounded > maximum) {
    return false;
  }
  *result = std::max<std::uint32_t>(
      1, static_cast<std::uint32_t>(rounded));
  return true;
}

bool AlignExtent(std::uint32_t active, std::uint32_t alignment,
                 std::uint32_t* result) noexcept {
  const std::uint64_t padded =
      ((static_cast<std::uint64_t>(active) + alignment - 1) / alignment) *
      alignment;
  if (padded > std::numeric_limits<std::uint32_t>::max()) {
    return false;
  }
  *result = static_cast<std::uint32_t>(padded);
  return true;
}

}  // namespace

OutputPixelPoint PlayerViewportGeometry::PlayerToOutput(
    PlayerViewportPoint point) const noexcept {
  return {output_rect.origin.x + point.x * output_rect.width,
          output_rect.origin.y + point.y * output_rect.height};
}

PlayerViewportPoint PlayerViewportGeometry::OutputToPlayer(
    OutputPixelPoint point) const noexcept {
  return {(point.x - output_rect.origin.x) / output_rect.width,
          (point.y - output_rect.origin.y) / output_rect.height};
}

ContentPixelPoint FrameGeometry::OutputToContent(
    OutputPixelPoint point) const noexcept {
  return {point.x - content_rect.origin.x, point.y - content_rect.origin.y};
}

OutputPixelPoint FrameGeometry::ContentToOutput(
    ContentPixelPoint point) const noexcept {
  return {point.x + content_rect.origin.x, point.y + content_rect.origin.y};
}

RenderPixelPoint FrameGeometry::ContentToRender(
    ContentPixelPoint point) const noexcept {
  return {point.x * static_cast<double>(active_render.width) /
              content_rect.width,
          point.y * static_cast<double>(active_render.height) /
              content_rect.height};
}

ContentPixelPoint FrameGeometry::RenderToContent(
    RenderPixelPoint point) const noexcept {
  return {point.x * content_rect.width /
              static_cast<double>(active_render.width),
          point.y * content_rect.height /
              static_cast<double>(active_render.height)};
}

AuthoredUiPoint FrameGeometry::ContentToUi(
    ContentPixelPoint point) const noexcept {
  return {point.x * authored_ui.width / content_rect.width,
          point.y * authored_ui.height / content_rect.height};
}

ContentPixelPoint FrameGeometry::UiToContent(
    AuthoredUiPoint point) const noexcept {
  return {point.x * content_rect.width / authored_ui.width,
          point.y * content_rect.height / authored_ui.height};
}

LogicalWindowPoint FrameGeometry::OutputToLogical(
    OutputPixelPoint point) const noexcept {
  return {point.x / dpi.x, point.y / dpi.y};
}

OutputPixelPoint FrameGeometry::LogicalToOutput(
    LogicalWindowPoint point) const noexcept {
  return {point.x * dpi.x, point.y * dpi.y};
}

OutputPixelPoint FrameGeometry::RenderToOutput(
    RenderPixelPoint point) const noexcept {
  return ContentToOutput(RenderToContent(point));
}

OutputPixelPoint FrameGeometry::UiToOutput(
    AuthoredUiPoint point) const noexcept {
  return ContentToOutput(UiToContent(point));
}

bool FrameGeometry::ContainsContent(OutputPixelPoint point) const noexcept {
  return std::isfinite(point.x) && std::isfinite(point.y) &&
         point.x >= content_rect.origin.x && point.y >= content_rect.origin.y &&
         point.x <= content_rect.origin.x + content_rect.width &&
         point.y <= content_rect.origin.y + content_rect.height;
}

PointerToRenderResult FrameGeometry::MapPointerToRender(
    OutputPixelPoint point) const noexcept {
  if (!ContainsContent(point)) {
    return {};
  }
  return {PointerMappingStatus::Mapped, ContentToRender(OutputToContent(point))};
}

PointerToUiResult FrameGeometry::MapPointerToUi(
    OutputPixelPoint point) const noexcept {
  if (!ContainsContent(point)) {
    return {};
  }
  return {PointerMappingStatus::Mapped, ContentToUi(OutputToContent(point))};
}

RenderScissorRect FrameGeometry::OutputScissorToRender(
    OutputPixelRect rect) const noexcept {
  if (!std::isfinite(rect.origin.x) || !std::isfinite(rect.origin.y) ||
      !PositiveFinite(rect.width) || !PositiveFinite(rect.height) ||
      !PositiveFinite(content_rect.width) ||
      !PositiveFinite(content_rect.height) || active_render.width == 0 ||
      active_render.height == 0) {
    return {};
  }
  const double right = rect.origin.x + rect.width;
  const double bottom = rect.origin.y + rect.height;
  if (!std::isfinite(right) || !std::isfinite(bottom)) {
    return {};
  }
  const double left = std::max(rect.origin.x, content_rect.origin.x);
  const double top = std::max(rect.origin.y, content_rect.origin.y);
  const double clipped_right =
      std::min(right, content_rect.origin.x + content_rect.width);
  const double clipped_bottom =
      std::min(bottom, content_rect.origin.y + content_rect.height);
  if (left >= clipped_right || top >= clipped_bottom) {
    return {};
  }
  const auto near = ContentToRender(OutputToContent({left, top}));
  const auto far =
      ContentToRender(OutputToContent({clipped_right, clipped_bottom}));
  const auto edge = [](double value, std::uint32_t extent, bool upper) {
    return static_cast<std::uint32_t>(std::clamp(
        upper ? std::ceil(value) : std::floor(value), 0.0,
        static_cast<double>(extent)));
  };
  const auto x = edge(near.x, active_render.width, false);
  const auto y = edge(near.y, active_render.height, false);
  const auto end_x = edge(far.x, active_render.width, true);
  const auto end_y = edge(far.y, active_render.height, true);
  return {x, y, end_x - x, end_y - y};
}

PointerToPlayerResult FrameGeometry::MapPointerToPlayer(
    OutputPixelPoint point) const noexcept {
  if (player_count == 0 || player_count > players.size() ||
      !ContainsContent(point) ||
      point.x >= content_rect.origin.x + content_rect.width ||
      point.y >= content_rect.origin.y + content_rect.height) {
    return {};
  }
  std::uint32_t player = 0;
  if (player_count == 2 &&
      ((player_layout == PlayerLayout::TopBottom &&
        point.y >= players[1].output_rect.origin.y) ||
       (player_layout == PlayerLayout::LeftRight &&
        point.x >= players[1].output_rect.origin.x))) {
    player = 1;
  }
  auto local = players[player].OutputToPlayer(point);
  // Floating-point division may round an interior point to 1. Keep mapped
  // coordinates in the ownership interval after testing exact output edges.
  const double last = std::nextafter(1.0, 0.0);
  local.x = std::clamp(local.x, 0.0, last);
  local.y = std::clamp(local.y, 0.0, last);
  return {PointerMappingStatus::Mapped, player, local};
}

RenderScissorRect FrameGeometry::OutputScissorToPlayerRender(
    std::uint32_t player, OutputPixelRect rect) const noexcept {
  if (player >= player_count || player >= players.size()) {
    return {};
  }
  // The global transform validates the input and clips it to active content.
  const auto scissor = OutputScissorToRender(rect);
  if (scissor.width == 0 || scissor.height == 0) {
    return {};
  }
  const auto& output = players[player].output_rect;
  // Reject rectangles merely adjacent to the selected player before raster
  // rounding can conservatively spill their coverage across the seam.
  if (rect.origin.x >= output.origin.x + output.width ||
      rect.origin.y >= output.origin.y + output.height ||
      rect.origin.x + rect.width <= output.origin.x ||
      rect.origin.y + rect.height <= output.origin.y) {
    return {};
  }
  const auto& viewport = players[player].render_rect;
  const auto x = std::max(scissor.x, viewport.x);
  const auto y = std::max(scissor.y, viewport.y);
  const auto right = std::min(scissor.x + scissor.width,
                             viewport.x + viewport.width);
  const auto bottom = std::min(scissor.y + scissor.height,
                              viewport.y + viewport.height);
  if (right <= x || bottom <= y) {
    return {};
  }
  return {x, y, right - x, bottom - y};
}

FrameGeometryResult BuildFrameGeometry(
    const FrameGeometryRequest& request) noexcept {
  FrameGeometryResult result;
  if (request.requested_output.width == 0 ||
      request.requested_output.height == 0) {
    result.validation = GeometryValidation::ZeroRequestedOutputExtent;
    return result;
  }
  if (request.drawable.width == 0 || request.drawable.height == 0) {
    result.validation = GeometryValidation::ZeroDrawableExtent;
    return result;
  }
  if (!PositiveFinite(request.dpi.x) || !PositiveFinite(request.dpi.y)) {
    result.validation = GeometryValidation::InvalidDpiScale;
    return result;
  }
  if (!PositiveFinite(request.render_scale)) {
    result.validation = GeometryValidation::InvalidRenderScale;
    return result;
  }
  if (!PositiveFinite(request.authored_ui.width) ||
      !PositiveFinite(request.authored_ui.height)) {
    result.validation = GeometryValidation::InvalidAuthoredUiExtent;
    return result;
  }
  if (!KnownAspectPolicy(request.aspect)) {
    result.validation = GeometryValidation::InvalidAspectPolicy;
    return result;
  }
  if (request.render_alignment.x == 0 || request.render_alignment.y == 0) {
    result.validation = GeometryValidation::InvalidRenderAlignment;
    return result;
  }
  if (request.player_layout != PlayerLayout::Single &&
      request.player_layout != PlayerLayout::TopBottom &&
      request.player_layout != PlayerLayout::LeftRight) {
    result.validation = GeometryValidation::InvalidPlayerLayout;
    return result;
  }

  const double drawable_width = static_cast<double>(request.drawable.width);
  const double drawable_height = static_cast<double>(request.drawable.height);
  const double drawable_aspect = drawable_width / drawable_height;
  const double composition_aspect =
      CompositionAspect(request.aspect, drawable_aspect);

  double content_width = drawable_width;
  double content_height = drawable_height;
  if (request.aspect != AspectPolicy::Auto &&
      request.aspect != AspectPolicy::Stretch) {
    if (drawable_aspect > composition_aspect) {
      content_width = drawable_height * composition_aspect;
    } else {
      content_height = drawable_width / composition_aspect;
    }
  }

  RenderPixelExtent render;
  if (!RoundExtent(content_width * request.render_scale, &render.width) ||
      !RoundExtent(content_height * request.render_scale, &render.height)) {
    result.validation = GeometryValidation::RenderExtentOverflow;
    return result;
  }
  PaddedRenderPixelExtent padded;
  if (!AlignExtent(render.width, request.render_alignment.x, &padded.width) ||
      !AlignExtent(render.height, request.render_alignment.y, &padded.height)) {
    result.validation = GeometryValidation::PaddedRenderExtentOverflow;
    return result;
  }
  if ((request.player_layout == PlayerLayout::TopBottom && render.height < 2) ||
      (request.player_layout == PlayerLayout::LeftRight && render.width < 2)) {
    result.validation = GeometryValidation::InsufficientSplitRenderExtent;
    return result;
  }

  const double left = (drawable_width - content_width) * 0.5;
  const double top = (drawable_height - content_height) * 0.5;
  FrameGeometry& geometry = result.geometry;
  geometry.requested_output = request.requested_output;
  geometry.drawable = request.drawable;
  geometry.drawable_rect = {{0.0, 0.0}, drawable_width, drawable_height};
  geometry.viewport_rect = geometry.drawable_rect;
  geometry.content_rect = {{left, top}, content_width, content_height};
  geometry.bars = {left, top, drawable_width - content_width - left,
                   drawable_height - content_height - top};
  geometry.active_render = render;
  geometry.padded_render = padded;
  geometry.logical_window = {drawable_width / request.dpi.x,
                             drawable_height / request.dpi.y};
  geometry.authored_ui = request.authored_ui;
  geometry.aspect = request.aspect;
  geometry.composition_aspect = composition_aspect;
  geometry.requested_render_scale = request.render_scale;
  geometry.effective_render_scale_x =
      static_cast<double>(render.width) / content_width;
  geometry.effective_render_scale_y =
      static_cast<double>(render.height) / content_height;
  geometry.dpi = request.dpi;
  geometry.player_layout = request.player_layout;
  geometry.player_count = request.player_layout == PlayerLayout::Single ? 1 : 2;
  geometry.players[0].render_rect = {0, 0, render.width, render.height};
  geometry.players[0].output_rect = geometry.content_rect;
  if (request.player_layout == PlayerLayout::TopBottom) {
    const auto split = render.height / 2;
    const double seam = geometry.RenderToOutput({0, static_cast<double>(split)}).y;
    geometry.players[0].render_rect.height = split;
    geometry.players[0].output_rect.height = seam - top;
    geometry.players[1].render_rect = {0, split, render.width, render.height - split};
    geometry.players[1].output_rect = {{left, seam}, content_width,
                                     top + content_height - seam};
  } else if (request.player_layout == PlayerLayout::LeftRight) {
    const auto split = render.width / 2;
    const double seam = geometry.RenderToOutput({static_cast<double>(split), 0}).x;
    geometry.players[0].render_rect.width = split;
    geometry.players[0].output_rect.width = seam - left;
    geometry.players[1].render_rect = {split, 0, render.width - split, render.height};
    geometry.players[1].output_rect = {{seam, top}, left + content_width - seam,
                                     content_height};
  }
  for (std::uint32_t player = 0; player < geometry.player_count; ++player) {
    const auto& viewport = geometry.players[player].render_rect;
    geometry.players[player].composition_aspect = composition_aspect *
        (static_cast<double>(viewport.width) / render.width) /
        (static_cast<double>(viewport.height) / render.height);
  }
  result.validation = GeometryValidation::Valid;
  return result;
}

}  // namespace thps8::geometry
