// Layout report: walks the live RmlUi tree and describes every visible element
// that a player can focus or read. It exists so layout drift, clipping, tiny
// text and low contrast fail a test instead of waiting for a human with a
// controller. Pure RmlUi; no SDL, no launcher state.
#pragma once

#include <string>

namespace Rml {
class Context;
}

namespace thps {

// WCAG relative-luminance contrast ratio of two opaque sRGB colours (0-255).
double LayoutContrastRatio(int r1, int g1, int b1, int r2, int g2, int b2);

// JSON document:
//   {"schema":"thps-layout-report/v1","viewport":{"w":..,"h":..},
//    "dp_ratio":..,"elements":[{...}, ...]}
// Each element: id, path, tag, focusable, text, rect{x,y,w,h} (dp),
// font_size_dp, inside_viewport, in_scroll_container, fg/bg "#rrggbb",
// contrast (null when the background is not determinable).
// `backdrop_*` is the colour behind the whole page (the renderer clear colour).
std::string BuildLayoutReportJson(Rml::Context* context, int backdrop_r,
                                  int backdrop_g, int backdrop_b);

}  // namespace thps
