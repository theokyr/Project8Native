#include "presented_pointer.h"

#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string_view>

namespace {
using namespace thps8::geometry;

void Check(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "presented_pointer_test: " << message << '\n';
    std::exit(EXIT_FAILURE);
  }
}

void Mapped(const PresentedPointerGeometry &geometry, OutputPixelPoint output,
            RenderPixelPoint expected) {
  const auto result = MapPresentedPointer(geometry, output);
  Check(result.status == PointerMappingStatus::Mapped, "visible point maps");
  Check(std::abs(result.point.x - expected.x) < 1e-9, "source x matches");
  Check(std::abs(result.point.y - expected.y) < 1e-9, "source y matches");
}

void Outside(const PresentedPointerGeometry &geometry, OutputPixelPoint point) {
  const auto result = MapPresentedPointer(geometry, point);
  Check(result.status == PointerMappingStatus::OutsideContent,
        "outside or invalid input fails closed");
}

void TestObservedOddFit() {
  const PresentedPointerGeometry fit{1001, 1000, 1280, 720, 0,
                                     218,  1001, 563,  true};
  // Integer presenter edges differ from an ideal fractional 16:9 fit.
  Mapped(fit, {0, 218}, {0, 0});
  Mapped(fit, {500.5, 499.5}, {640, 360});
  Mapped(fit, {250.25, 358.75}, {320, 180});
  Outside(fit, {500, 217.999});
  Outside(fit, {500, 781});
  Outside(fit, {1001, 500});
  Outside(fit, {-0.001, 500});
  const auto near_edge = MapPresentedPointer(
      fit, {std::nextafter(1001.0, 0.0), std::nextafter(781.0, 0.0)});
  Check(near_edge.status == PointerMappingStatus::Mapped &&
            near_edge.point.x < 1280 && near_edge.point.y < 720,
        "last representable interior point stays in the source");
}

void TestCropAndStretch() {
  const PresentedPointerGeometry crop{1000, 1000, 1600, 900, -300,
                                      -100, 1600, 1200, true};
  Mapped(crop, {0, 0}, {300, 75});
  Mapped(crop, {500, 500}, {800, 450});
  Outside(crop, {-1, 500});
  Outside(crop, {1000, 500});
  Outside(crop, {500, 1000});
  Outside(crop, {500, -1});

  const PresentedPointerGeometry stretch{1024, 768,  1280, 720, 0,
                                         0,    1024, 768,  true};
  Mapped(stretch, {256, 576}, {320, 540});
  Mapped(stretch, {512, 384}, {640, 360});
  Outside(stretch, {1024, 0});
  Outside(stretch, {0, 768});

  const PresentedPointerGeometry pillar{1920, 1080, 1440, 1080, 240,
                                        0,    1440, 1080, true};
  Outside(pillar, {239.999, 540});
  Outside(pillar, {1680, 540});
  Mapped(pillar, {240, 540}, {0, 540});
}

void TestRoundTrips() {
  for (const PresentedPointerGeometry geometry :
       {PresentedPointerGeometry{1001, 1000, 1280, 720, 0, 218, 1001, 563,
                                 true},
        PresentedPointerGeometry{1000, 1000, 1600, 900, -300, -100, 1600, 1200,
                                 true},
        PresentedPointerGeometry{1024, 768, 1280, 720, 0, 0, 1024, 768,
                                 true}}) {
    for (const RenderPixelPoint source : std::array<RenderPixelPoint, 3>{
             {{geometry.source_width * 0.25, geometry.source_height * 0.25},
              {geometry.source_width * 0.5, geometry.source_height * 0.5},
              {geometry.source_width * 0.75, geometry.source_height * 0.75}}}) {
      const OutputPixelPoint output{
          geometry.content_x +
              source.x / geometry.source_width * geometry.content_width,
          geometry.content_y +
              source.y / geometry.source_height * geometry.content_height};
      Mapped(geometry, output, source);
    }
  }
}

void TestInvalidAndExtremeInputs() {
  const PresentedPointerGeometry valid{100, 100, 100, 100, 0,
                                       0,   100, 100, true};
  for (const double bad : {std::numeric_limits<double>::quiet_NaN(),
                           std::numeric_limits<double>::infinity(),
                           -std::numeric_limits<double>::infinity()}) {
    Outside(valid, {bad, 50});
    Outside(valid, {50, bad});
  }
  for (auto member : {&PresentedPointerGeometry::output_width,
                      &PresentedPointerGeometry::output_height,
                      &PresentedPointerGeometry::source_width,
                      &PresentedPointerGeometry::source_height,
                      &PresentedPointerGeometry::content_width,
                      &PresentedPointerGeometry::content_height}) {
    auto invalid = valid;
    invalid.*member = 0;
    Outside(invalid, {50, 50});
  }
  auto invalid = valid;
  invalid.has_guest_output = false;
  Outside(invalid, {50, 50});
  invalid = valid;
  invalid.content_x = 100;
  Outside(invalid, {50, 50});
  invalid.content_x = -100;
  Outside(invalid, {0, 50});

  // Addition must not wrap at either signed or unsigned 32-bit limits.
  const auto max = std::numeric_limits<std::uint32_t>::max();
  const auto min = std::numeric_limits<std::int32_t>::min();
  const PresentedPointerGeometry huge{max, max, max, max, min,
                                      min, max, max, true};
  Mapped(huge, {0, 0}, {2147483648.0, 2147483648.0});
  Outside(huge, {2147483647.0, 0});
  const PresentedPointerGeometry positive{
      max, max, max, max, std::numeric_limits<std::int32_t>::max(),
      0,   max, max, true};
  Mapped(positive, {2147483648.0, 0}, {1, 0});
  Outside(positive, {double(max), 0});
}
} // namespace

int main() {
  TestObservedOddFit();
  TestCropAndStretch();
  TestRoundTrips();
  TestInvalidAndExtremeInputs();
  std::cout << "presented_pointer_test: all checks passed\n";
}
