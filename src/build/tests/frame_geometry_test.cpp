#include "frame_geometry.h"

#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string_view>

namespace {

using namespace thps8::geometry;

constexpr double kTolerance = 1e-9;

void Check(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "frame_geometry_test: " << message << '\n';
    std::exit(EXIT_FAILURE);
  }
}

void Near(double actual, double expected, std::string_view message) {
  Check(std::abs(actual - expected) <= kTolerance, message);
}

FrameGeometry Make(AspectPolicy aspect, DrawablePixelExtent drawable,
                   double render_scale = 1.0, DpiScale dpi = {1.0, 1.0},
                   PlayerLayout layout = PlayerLayout::Single,
                   RenderAlignment alignment = {}) {
  const FrameGeometryResult result = BuildFrameGeometry({
      .requested_output = {drawable.width, drawable.height},
      .drawable = drawable,
      .aspect = aspect,
      .render_scale = render_scale,
      .dpi = dpi,
      // A synthetic design space proves transforms without claiming THP8's
      // still-unrecovered authored canvas.
      .authored_ui = {1000.0, 500.0},
      .render_alignment = alignment,
      .player_layout = layout,
  });
  Check(static_cast<bool>(result), "valid request must build geometry");
  return result.geometry;
}

void CheckRoundTrips(const FrameGeometry& geometry) {
  const std::array<AuthoredUiPoint, 5> points{{
      {0.0, 0.0},
      {geometry.authored_ui.width, 0.0},
      {0.0, geometry.authored_ui.height},
      {geometry.authored_ui.width, geometry.authored_ui.height},
      {geometry.authored_ui.width * 0.5, geometry.authored_ui.height * 0.5},
  }};
  for (const AuthoredUiPoint point : points) {
    const OutputPixelPoint output = geometry.UiToOutput(point);
    const PointerToUiResult inverse = geometry.MapPointerToUi(output);
    Check(inverse.status == PointerMappingStatus::Mapped,
          "UI corner/center maps inside content");
    Near(inverse.point.x, point.x, "output/UI x round trip");
    Near(inverse.point.y, point.y, "output/UI y round trip");

    const PointerToRenderResult render = geometry.MapPointerToRender(output);
    Check(render.status == PointerMappingStatus::Mapped,
          "output/render map accepts content point");
    const OutputPixelPoint render_inverse =
        geometry.RenderToOutput(render.point);
    Near(render_inverse.x, output.x, "output/render x round trip");
    Near(render_inverse.y, output.y, "output/render y round trip");

    const LogicalWindowPoint logical = geometry.OutputToLogical(output);
    const OutputPixelPoint logical_inverse =
        geometry.LogicalToOutput(logical);
    Near(logical_inverse.x, output.x, "output/logical x round trip");
    Near(logical_inverse.y, output.y, "output/logical y round trip");
  }
}

void TestAspectMatrixAndRoundTrips() {
  for (const AspectPolicy aspect :
       {AspectPolicy::Ratio4x3, AspectPolicy::Ratio16x10,
        AspectPolicy::Ratio16x9, AspectPolicy::Ratio21x9,
        AspectPolicy::Ratio32x9}) {
    const FrameGeometry geometry =
        Make(aspect, {2561, 1081}, 1.375, {1.25, 1.5});
    CheckRoundTrips(geometry);
    Near(geometry.bars.left, geometry.bars.right,
         "odd-width horizontal bars remain centered");
    Near(geometry.bars.top, geometry.bars.bottom,
         "odd-height vertical bars remain centered");
    Check(geometry.active_render.width > 0 &&
              geometry.active_render.height > 0,
          "fractional scale yields a physical render extent");
    Near(geometry.logical_window.width, 2561.0 / 1.25,
         "fractional horizontal DPI is applied once");
    Near(geometry.logical_window.height, 1081.0 / 1.5,
         "fractional vertical DPI is applied once");
  }
}

void TestBarsAndPointerRejection() {
  const FrameGeometry pillar =
      Make(AspectPolicy::Ratio4x3, {1920, 1080});
  Near(pillar.content_rect.width, 1440.0, "4:3 fit width");
  Near(pillar.bars.left, 240.0, "4:3 left pillarbox");
  Near(pillar.bars.right, 240.0, "4:3 right pillarbox");
  Check(pillar.MapPointerToUi({239.999, 540.0}).status ==
            PointerMappingStatus::OutsideContent,
        "pointer in pillarbox is rejected");
  Check(pillar.MapPointerToUi({240.0, 540.0}).status ==
            PointerMappingStatus::Mapped,
        "pointer on content edge is accepted");

  const FrameGeometry letter =
      Make(AspectPolicy::Ratio32x9, {1280, 1024});
  Check(letter.bars.top > 0.0 && letter.bars.bottom > 0.0,
        "wide content letterboxes in a narrow drawable");
  Check(letter.MapPointerToRender({640.0, letter.bars.top - 0.001}).status ==
            PointerMappingStatus::OutsideContent,
        "pointer in letterbox is rejected");
}

void TestAutoAndExplicitStretch() {
  const FrameGeometry automatic =
      Make(AspectPolicy::Auto, {1111, 777}, 0.625);
  Near(automatic.content_rect.width, 1111.0, "Auto fills width");
  Near(automatic.content_rect.height, 777.0, "Auto fills height");
  Near(automatic.bars.left + automatic.bars.right + automatic.bars.top +
           automatic.bars.bottom,
       0.0, "Auto has no bars");
  Check(automatic.active_render.width == 694 &&
            automatic.active_render.height == 486,
        "fractional render dimensions round half upward");

  const FrameGeometry stretch =
      Make(AspectPolicy::Stretch, {1024, 768});
  Near(stretch.content_rect.width, 1024.0, "Stretch fills width");
  Near(stretch.content_rect.height, 768.0, "Stretch fills height");
  Near(stretch.composition_aspect, 16.0 / 9.0,
       "Stretch retains explicit 16:9 composition intent");
  const OutputPixelPoint center = stretch.UiToOutput({500.0, 250.0});
  Near(center.x, 512.0, "Stretch UI center maps to output center x");
  Near(center.y, 384.0, "Stretch UI center maps to output center y");
  CheckRoundTrips(stretch);
}

void TestOddFractionalFit() {
  const FrameGeometry geometry =
      Make(AspectPolicy::Ratio16x9, {1001, 1000}, 1.333333333,
           {1.333333333, 1.777777777});
  Near(geometry.content_rect.width, 1001.0, "narrow output fits full width");
  Near(geometry.content_rect.height, 1001.0 * 9.0 / 16.0,
       "fit retains fractional content height");
  Check(geometry.bars.top != std::floor(geometry.bars.top),
        "odd fit retains fractional bar edge");
  CheckRoundTrips(geometry);
}

void TestClosedValidation() {
  FrameGeometryRequest request{
      .requested_output = {1920, 1080},
      .drawable = {1920, 1080},
      .aspect = AspectPolicy::Auto,
      .render_scale = 1.0,
      .dpi = {1.0, 1.0},
      .authored_ui = {1000.0, 500.0},
  };
  request.requested_output.width = 0;
  Check(BuildFrameGeometry(request).validation ==
            GeometryValidation::ZeroRequestedOutputExtent,
        "zero requested output fails closed");
  request.requested_output.width = 1920;
  request.drawable.height = 0;
  Check(BuildFrameGeometry(request).validation ==
            GeometryValidation::ZeroDrawableExtent,
        "zero drawable fails closed");
  request.drawable.height = 1080;
  request.dpi.x = std::numeric_limits<double>::quiet_NaN();
  Check(BuildFrameGeometry(request).validation ==
            GeometryValidation::InvalidDpiScale,
        "non-finite DPI fails closed");
  request.dpi = {1.0, 1.0};
  request.render_scale = 0.0;
  Check(BuildFrameGeometry(request).validation ==
            GeometryValidation::InvalidRenderScale,
        "non-positive render scale fails closed");
  request.render_scale = 1.0;
  request.authored_ui.height = -1.0;
  Check(BuildFrameGeometry(request).validation ==
            GeometryValidation::InvalidAuthoredUiExtent,
        "invalid authored UI extent fails closed");
  request.authored_ui.height = 500.0;
  request.aspect = static_cast<AspectPolicy>(255);
  Check(BuildFrameGeometry(request).validation ==
            GeometryValidation::InvalidAspectPolicy,
        "unknown aspect policy fails closed");
  request.aspect = AspectPolicy::Auto;
  request.render_scale = std::numeric_limits<double>::max();
  Check(BuildFrameGeometry(request).validation ==
            GeometryValidation::RenderExtentOverflow,
        "overflowing render extent fails closed");
}

void TestPaddingDoesNotChangeComposition() {
  FrameGeometryRequest request{
      .requested_output = {1111, 777},
      .drawable = {1111, 777},
      .aspect = AspectPolicy::Auto,
      .render_scale = 0.625,
      .dpi = {1.25, 1.5},
      .authored_ui = {1000, 500},
      .render_alignment = {64, 32},
  };
  const auto result = BuildFrameGeometry(request);
  Check(static_cast<bool>(result), "aligned fractional geometry builds");
  const auto& geometry = result.geometry;
  Check(geometry.active_render.width == 694 &&
            geometry.active_render.height == 486 &&
            geometry.padded_render.width == 704 &&
            geometry.padded_render.height == 512,
        "allocation rounds up independently after active extent rounding");
  Near(geometry.composition_aspect, 1111.0 / 777.0,
       "allocation padding never controls aspect");
  Near(geometry.effective_render_scale_x, 694.0 / 1111.0,
       "effective scale measures active pixels only");
  CheckRoundTrips(geometry);
  const auto whole = geometry.OutputScissorToRender(geometry.drawable_rect);
  Check(whole.x == 0 && whole.y == 0 && whole.width == 694 &&
            whole.height == 486,
        "full drawable scissor excludes allocation padding");

  request.render_alignment = {1, 1};
  const auto unpadded = BuildFrameGeometry(request);
  Check(unpadded.geometry.padded_render.width == 694 &&
            unpadded.geometry.padded_render.height == 486,
        "default alignment preserves existing allocation extent");
  request.render_alignment = {7, 3};
  const auto non_power_two = BuildFrameGeometry(request);
  Check(non_power_two.geometry.padded_render.width == 700 &&
            non_power_two.geometry.padded_render.height == 486,
        "alignment need not be a power of two");
  request.render_alignment.x = 0;
  Check(BuildFrameGeometry(request).validation ==
            GeometryValidation::InvalidRenderAlignment,
        "zero alignment is rejected before division");
  request.render_alignment = {2, 1};
  request.drawable.width = std::numeric_limits<std::uint32_t>::max();
  request.render_scale = 1.0;
  Check(BuildFrameGeometry(request).validation ==
            GeometryValidation::PaddedRenderExtentOverflow,
        "valid active extent with overflowing padding is rejected");
}

void TestIndependentScissor() {
  const auto geometry = Make(AspectPolicy::Auto, {101, 99}, 1.375);
  const auto scissor = geometry.OutputScissorToRender({{10.25, 5.25}, 10.5, 10.25});
  Check(scissor.x == 14 && scissor.y == 7 && scissor.width == 15 &&
            scissor.height == 15,
        "fractional scissor conservatively covers intersected pixels");
  Near(geometry.viewport_rect.width, 101, "scissor does not resize viewport");
  const auto pillar = Make(AspectPolicy::Ratio4x3, {1920, 1080}, 0.625);
  const auto crossing = pillar.OutputScissorToRender({{200, -20}, 200, 120});
  Check(crossing.x == 0 && crossing.y == 0 && crossing.width == 100 &&
            crossing.height == 63,
        "clip bars and outside before conservative raster rounding");
  const auto covered = pillar.OutputScissorToRender({{-10, -10}, 2000, 1200});
  Check(covered.x == 0 && covered.y == 0 && covered.width == 900 &&
            covered.height == 675,
        "oversized scissor clips to the active raster");
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const double inf = std::numeric_limits<double>::infinity();
  const double maximum = std::numeric_limits<double>::max();
  for (const OutputPixelRect rect : std::array<OutputPixelRect, 9>{{
           {{0, 0}, 240, 1080}, {{1680, 0}, 240, 1080},
           {{240, 0}, 0, 10}, {{240, 0}, -1, 10},
           {{nan, 0}, 10, 10}, {{240, 0}, inf, 10},
           {{240, 0}, 10, nan}, {{maximum, 0}, maximum, 10},
           {{300, 2000}, 10, 10},
       }}) {
    const auto empty = pillar.OutputScissorToRender(rect);
    Check(empty.width == 0 && empty.height == 0,
          "empty, bar-only, outside and non-finite scissors are rejected");
  }
  for (const auto aspect : {AspectPolicy::Auto, AspectPolicy::Ratio4x3,
                            AspectPolicy::Ratio16x10, AspectPolicy::Ratio16x9,
                            AspectPolicy::Ratio21x9, AspectPolicy::Ratio32x9,
                            AspectPolicy::Stretch}) {
    const auto odd = Make(aspect, {1001, 777}, 1.333, {1.25, 1.5});
    const auto whole = odd.OutputScissorToRender(odd.drawable_rect);
    Check(whole.x == 0 && whole.y == 0 &&
              whole.width == odd.active_render.width &&
              whole.height == odd.active_render.height,
          "every aspect clips whole-output scissor to the full active raster");
  }
}

void TestPlayerViewportMatrix() {
  for (const auto layout : {PlayerLayout::TopBottom, PlayerLayout::LeftRight}) {
    const bool vertical = layout == PlayerLayout::TopBottom;
    for (const auto aspect : {AspectPolicy::Auto, AspectPolicy::Ratio4x3,
                              AspectPolicy::Ratio16x10, AspectPolicy::Ratio16x9,
                              AspectPolicy::Ratio21x9, AspectPolicy::Ratio32x9,
                              AspectPolicy::Stretch}) {
      const auto geometry = Make(aspect, {1001, 777}, 1.333333333, {1.25, 1.5},
                                 layout, {64, 32});
      Check(geometry.player_count == 2, "split publishes two player viewports");
      const auto& first = geometry.players[0];
      const auto& second = geometry.players[1];
      const auto extent = vertical ? geometry.active_render.height
                                   : geometry.active_render.width;
      Check((vertical ? first.render_rect.height : first.render_rect.width) ==
                extent / 2 &&
                (vertical ? second.render_rect.height : second.render_rect.width) ==
                extent - extent / 2,
            "odd extra render pixel belongs to bottom/right");
      std::uint64_t covered = 0;
      for (std::uint32_t player = 0; player < 2; ++player) {
        const auto& viewport = geometry.players[player];
        for (const auto local : std::array<PlayerViewportPoint, 5>{{
                 {0, 0}, {1, 0}, {0, 1}, {1, 1}, {0.375, 0.625}}}) {
          const auto output = viewport.PlayerToOutput(local);
          const auto inverse = viewport.OutputToPlayer(output);
          Near(inverse.x, local.x, "player/output geometric x round trip");
          Near(inverse.y, local.y, "player/output geometric y round trip");
        }
        const auto output = viewport.PlayerToOutput({0.375, 0.625});
        const auto logical = geometry.OutputToLogical(output);
        const auto mapped = geometry.MapPointerToPlayer(geometry.LogicalToOutput(logical));
        Check(mapped.status == PointerMappingStatus::Mapped && mapped.player == player,
              "fractional DPI pointer maps to the correct player");
        Near(mapped.point.x, 0.375, "player-local pointer x");
        Near(mapped.point.y, 0.625, "player-local pointer y");
        const auto scissor = geometry.OutputScissorToPlayerRender(
            player, geometry.drawable_rect);
        Check(scissor.x == viewport.render_rect.x &&
                  scissor.y == viewport.render_rect.y &&
                  scissor.width == viewport.render_rect.width &&
                  scissor.height == viewport.render_rect.height,
              "full-output player scissor equals its viewport without padding");
        covered += static_cast<std::uint64_t>(scissor.width) * scissor.height;
        const auto own = geometry.OutputScissorToPlayerRender(player, viewport.output_rect);
        Check(own.width == scissor.width && own.height == scissor.height,
              "exact player output bounds cover its complete raster");
        const auto foreign = geometry.OutputScissorToPlayerRender(
            player, geometry.players[1 - player].output_rect);
        Check(foreign.width == 0 && foreign.height == 0,
              "neighbor output rectangle does not bleed across the seam");
      }
      Check(covered == static_cast<std::uint64_t>(geometry.active_render.width) *
                           geometry.active_render.height,
            "player scissors cover exactly the active raster");

      auto seam = second.PlayerToOutput({0, 0});
      auto before = seam;
      if (vertical) before.y = std::nextafter(seam.y, -INFINITY);
      else before.x = std::nextafter(seam.x, -INFINITY);
      const auto on = geometry.MapPointerToPlayer(seam);
      const auto prior = geometry.MapPointerToPlayer(before);
      Check(on.status == PointerMappingStatus::Mapped && on.player == 1 &&
                prior.status == PointerMappingStatus::Mapped && prior.player == 0,
            "shared seam has a single half-open owner");
      Check(on.point.x == 0 && on.point.y == 0 &&
                prior.point.x < 1 && prior.point.y < 1,
            "mapped coordinates remain in the half-open unit square");

      // Independently sample each integer raster pixel center along the split
      // axis: every pixel belongs to exactly the expected side of the partition.
      for (std::uint32_t pixel = 0; pixel < extent; ++pixel) {
        const RenderPixelPoint render = vertical
            ? RenderPixelPoint{0.5, pixel + 0.5}
            : RenderPixelPoint{pixel + 0.5, 0.5};
        const auto mapped = geometry.MapPointerToPlayer(geometry.RenderToOutput(render));
        Check(mapped.status == PointerMappingStatus::Mapped &&
                  mapped.player == (pixel < extent / 2 ? 0u : 1u),
              "every raster pixel center maps to the partition that owns it");
      }
      Check(geometry.MapPointerToPlayer(geometry.UiToOutput({1000, 500})).status ==
                PointerMappingStatus::OutsideContent,
            "far content corner is not owned by a player");
      Check(geometry.MapPointerToPlayer({-1, -1}).status ==
                PointerMappingStatus::OutsideContent,
            "outside pointer has no player owner");
      const auto invalid = geometry.OutputScissorToPlayerRender(2, geometry.drawable_rect);
      Check(invalid.width == 0 && invalid.height == 0,
            "invalid player ID cannot acquire a scissor");
    }
  }
}

void TestPlayerLayoutValidationAndDefaults() {
  for (const auto layout : {PlayerLayout::TopBottom, PlayerLayout::LeftRight}) {
    const auto odd = Make(AspectPolicy::Auto, {5, 7}, 1, {}, layout);
    const auto& a = odd.players[0].render_rect;
    const auto& b = odd.players[1].render_rect;
    if (layout == PlayerLayout::LeftRight) {
      Check(a.width == 2 && b.x == 2 && b.width == 3,
            "five-column layout assigns two then three columns");
    } else {
      Check(a.height == 3 && b.y == 3 && b.height == 4,
            "seven-row layout assigns three then four rows");
    }
    const OutputPixelRect crossing = layout == PlayerLayout::LeftRight
        ? OutputPixelRect{{1.5, 0}, 1, 7}
        : OutputPixelRect{{0, 2.5}, 5, 1};
    const auto first = odd.OutputScissorToPlayerRender(0, crossing);
    const auto second = odd.OutputScissorToPlayerRender(1, crossing);
    if (layout == PlayerLayout::LeftRight) {
      Check(first.x == 1 && first.width == 1 && second.x == 2 && second.width == 1,
            "cross-seam scissor owns one distinct column on each side");
    } else {
      Check(first.y == 2 && first.height == 1 && second.y == 3 && second.height == 1,
            "cross-seam scissor owns one distinct row on each side");
    }
  }
  const auto single = Make(AspectPolicy::Ratio16x9, {1280, 800});
  Check(single.player_count == 1 &&
            single.players[0].render_rect.width == 1280 &&
            single.players[0].render_rect.height == 720,
        "default single player owns the fitted content raster");
  Near(single.players[0].composition_aspect, 16.0 / 9.0,
       "single camera retains composition aspect");
  Check(single.MapPointerToPlayer({640, 20}).status == PointerMappingStatus::OutsideContent,
        "letterbox has no player owner");
  const auto center = single.MapPointerToPlayer({640, 400});
  Check(center.status == PointerMappingStatus::Mapped && center.player == 0,
        "default player index is zero");
  Check(single.MapPointerToPlayer({std::numeric_limits<double>::quiet_NaN(), 400}).status ==
            PointerMappingStatus::OutsideContent,
        "non-finite pointer has no player owner");
  const auto stretch = Make(AspectPolicy::Stretch, {1000, 800}, 1, {},
                            PlayerLayout::LeftRight);
  Near(stretch.players[0].composition_aspect, 8.0 / 9.0,
       "split Stretch preserves undistorted camera composition");
  FrameGeometryRequest request{
      .requested_output = {1, 1}, .drawable = {1, 1},
      .dpi = {}, .authored_ui = {1000, 500},
      .player_layout = PlayerLayout::TopBottom,
  };
  Check(BuildFrameGeometry(request).validation ==
            GeometryValidation::InsufficientSplitRenderExtent,
        "top/bottom split requires two active rows");
  request.player_layout = PlayerLayout::LeftRight;
  Check(BuildFrameGeometry(request).validation ==
            GeometryValidation::InsufficientSplitRenderExtent,
        "left/right split requires two active columns");
  request.player_layout = PlayerLayout::Single;
  Check(static_cast<bool>(BuildFrameGeometry(request)),
        "one-pixel single-player extent remains valid");
  request.player_layout = static_cast<PlayerLayout>(255);
  Check(BuildFrameGeometry(request).validation == GeometryValidation::InvalidPlayerLayout,
        "unknown layout fails closed");
}

}  // namespace

int main() {
  TestAspectMatrixAndRoundTrips();
  TestBarsAndPointerRejection();
  TestAutoAndExplicitStretch();
  TestOddFractionalFit();
  TestClosedValidation();
  TestPaddingDoesNotChangeComposition();
  TestIndependentScissor();
  TestPlayerViewportMatrix();
  TestPlayerLayoutValidationAndDefaults();
  return EXIT_SUCCESS;
}
