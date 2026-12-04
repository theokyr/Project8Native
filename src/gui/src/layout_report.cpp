#include "layout_report.h"

#include <RmlUi/Core.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace thps {
namespace {

struct Rgb {
  double r, g, b;
};

double Channel(double c) {
  c /= 255.0;
  return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

double Luminance(double r, double g, double b) {
  return 0.2126 * Channel(r) + 0.7152 * Channel(g) + 0.0722 * Channel(b);
}

Rgb Over(const Rml::Colourb& top, double opacity, Rgb below) {
  const double a = (top.alpha / 255.0) * opacity;
  return {top.red * a + below.r * (1 - a), top.green * a + below.g * (1 - a),
          top.blue * a + below.b * (1 - a)};
}

std::string Hex(Rgb c) {
  char buf[16];
  std::snprintf(buf, sizeof buf, "#%02x%02x%02x",
                static_cast<int>(std::lround(c.r)),
                static_cast<int>(std::lround(c.g)),
                static_cast<int>(std::lround(c.b)));
  return buf;
}

std::string Escape(const std::string& in) {
  std::string out;
  for (unsigned char c : in) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof buf, "\\u%04x", c);
          out += buf;
        } else {
          out += static_cast<char>(c);
        }
    }
  }
  return out;
}

// First `max_bytes` bytes, never ending inside a UTF-8 sequence.
std::string Truncate(const std::string& in, size_t max_bytes) {
  if (in.size() <= max_bytes) return in;
  size_t cut = max_bytes;
  while (cut > 0 && (static_cast<unsigned char>(in[cut]) & 0xC0) == 0x80) --cut;
  return in.substr(0, cut);
}

std::string Num(double v) {
  char buf[32];
  std::snprintf(buf, sizeof buf, "%.2f", v);
  return buf;
}

// The text an element draws itself (direct text children only).
std::string OwnText(Rml::Element* element) {
  std::string text;
  for (int i = 0; i < element->GetNumChildren(true); ++i) {
    Rml::Element* child = element->GetChild(i);
    if (auto* node = rmlui_dynamic_cast<Rml::ElementText*>(child))
      text += node->GetText();
  }
  // Collapse whitespace so indentation never counts as content.
  std::string out;
  bool space = true;
  for (unsigned char c : text) {
    if (c == ' ' || c == '\n' || c == '\t' || c == '\r') {
      if (!space) out += ' ';
      space = true;
    } else {
      out += static_cast<char>(c);
      space = false;
    }
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

bool Focusable(Rml::Element* element) {
  return element->GetComputedValues().tab_index() !=
         Rml::Style::TabIndex::None;
}

std::string PathOf(Rml::Element* element) {
  std::vector<std::string> parts;
  for (Rml::Element* e = element; e && e->GetParentNode(); e = e->GetParentNode()) {
    std::string part = e->GetTagName();
    if (!e->GetId().empty()) part += "#" + e->GetId();
    parts.push_back(part);
  }
  std::reverse(parts.begin(), parts.end());
  std::string out;
  for (const auto& p : parts) out += (out.empty() ? "" : ">") + p;
  return out;
}

struct Background {
  Rgb colour;
  bool determinable;
};

// Composite background colours from the page backdrop up to `element`. A
// decorator (gradient/image) between the element and its first opaque ancestor
// makes the answer unknowable from computed colours alone.
Background BackgroundFor(Rml::Element* element, Rgb backdrop) {
  std::vector<Rml::Element*> chain;
  for (Rml::Element* e = element; e; e = e->GetParentNode()) chain.push_back(e);
  bool determinable = true;
  // Walk from the element outward until something opaque covers everything
  // below; remember whether a decorator was met before that point.
  size_t base = chain.size();
  for (size_t i = 0; i < chain.size(); ++i) {
    const auto& cv = chain[i]->GetComputedValues();
    if (cv.has_decorator()) determinable = false;
    if (cv.background_color().alpha == 255 && cv.opacity() >= 1.0f) {
      base = i;
      break;
    }
  }
  if (base == chain.size()) base = chain.size() - 1;
  Rgb colour = backdrop;
  for (size_t i = base + 1; i-- > 0;) {
    const auto& cv = chain[i]->GetComputedValues();
    colour = Over(cv.background_color(), 1.0, colour);
  }
  return {colour, determinable};
}

double ChainOpacity(Rml::Element* element) {
  double o = 1.0;
  for (Rml::Element* e = element; e; e = e->GetParentNode())
    o *= e->GetComputedValues().opacity();
  return o;
}

// The nearest ancestor that scrolls, or null. Content inside one may
// legitimately extend past the viewport; the container itself may not.
Rml::Element* ScrollContainer(Rml::Element* element) {
  using Rml::Style::Overflow;
  for (Rml::Element* e = element->GetParentNode(); e; e = e->GetParentNode()) {
    const auto& cv = e->GetComputedValues();
    if (cv.overflow_y() == Overflow::Scroll || cv.overflow_y() == Overflow::Auto)
      return e;
    if (cv.overflow_x() == Overflow::Scroll || cv.overflow_x() == Overflow::Auto)
      return e;
  }
  return nullptr;
}

bool RectInside(Rml::Element* e, Rml::Vector2i viewport) {
  const Rml::Vector2f at = e->GetAbsoluteOffset(Rml::BoxArea::Border);
  const Rml::Vector2f size = e->GetBox().GetSize(Rml::BoxArea::Border);
  const double eps = 0.5;
  return at.x >= -eps && at.y >= -eps && at.x + size.x <= viewport.x + eps &&
         at.y + size.y <= viewport.y + eps;
}

void Walk(Rml::Element* element, Rml::Context* context, Rgb backdrop,
          double dp, Rml::Vector2i viewport, std::string* out, bool* first) {
  if (!element->IsVisible(true)) return;
  const bool focusable = Focusable(element);
  const std::string text = OwnText(element);
  const Rml::Vector2f size = element->GetBox().GetSize(Rml::BoxArea::Border);
  if ((focusable || !text.empty()) && size.x > 0 && size.y > 0) {
    const Rml::Vector2f at = element->GetAbsoluteOffset(Rml::BoxArea::Border);
    const double eps = 0.5;
    const bool inside = at.x >= -eps && at.y >= -eps &&
                        at.x + size.x <= viewport.x + eps &&
                        at.y + size.y <= viewport.y + eps;
    const auto& cv = element->GetComputedValues();
    const double opacity = ChainOpacity(element);
    const Background bg = BackgroundFor(element, backdrop);
    const Rgb fg = Over(cv.color(), opacity, bg.colour);
    std::string row = "{";
    row += "\"id\":\"" + Escape(element->GetId()) + "\"";
    row += ",\"path\":\"" + Escape(PathOf(element)) + "\"";
    row += ",\"tag\":\"" + Escape(element->GetTagName()) + "\"";
    row += std::string(",\"focusable\":") + (focusable ? "true" : "false");
    row += ",\"text\":\"" + Escape(Truncate(text, 80)) + "\"";
    row += ",\"rect\":{\"x\":" + Num(at.x / dp) + ",\"y\":" + Num(at.y / dp) +
           ",\"w\":" + Num(size.x / dp) + ",\"h\":" + Num(size.y / dp) + "}";
    row += ",\"font_size_dp\":" + Num(cv.font_size() / dp);
    row += std::string(",\"inside_viewport\":") + (inside ? "true" : "false");
    Rml::Element* scroller = ScrollContainer(element);
    row += std::string(",\"in_scroll_container\":") +
           (scroller ? "true" : "false");
    // Horizontal containment is required even inside a scroller (only vertical
    // overflow scrolls here), as is the scroller itself being on screen.
    row += std::string(",\"inside_viewport_x\":") +
           ((at.x >= -eps && at.x + size.x <= viewport.x + eps) ? "true" : "false");
    row += std::string(",\"scroller_inside_viewport\":") +
           ((!scroller || RectInside(scroller, viewport)) ? "true" : "false");
    row += ",\"fg\":\"" + Hex(fg) + "\",\"bg\":\"" + Hex(bg.colour) + "\"";
    if (bg.determinable && !text.empty()) {
      row += ",\"contrast\":" +
             Num(LayoutContrastRatio(std::lround(fg.r), std::lround(fg.g),
                                     std::lround(fg.b), std::lround(bg.colour.r),
                                     std::lround(bg.colour.g),
                                     std::lround(bg.colour.b)));
    } else {
      row += ",\"contrast\":null";
    }
    row += "}";
    if (!*first) *out += ",";
    *first = false;
    *out += row;
  }
  for (int i = 0; i < element->GetNumChildren(); ++i)
    Walk(element->GetChild(i), context, backdrop, dp, viewport, out, first);
}

}  // namespace

double LayoutContrastRatio(int r1, int g1, int b1, int r2, int g2, int b2) {
  const double l1 = Luminance(r1, g1, b1);
  const double l2 = Luminance(r2, g2, b2);
  const double hi = std::max(l1, l2), lo = std::min(l1, l2);
  return (hi + 0.05) / (lo + 0.05);
}

std::string BuildLayoutReportJson(Rml::Context* context, int backdrop_r,
                                  int backdrop_g, int backdrop_b) {
  const Rml::Vector2i viewport = context->GetDimensions();
  const double dp = context->GetDensityIndependentPixelRatio();
  std::string out = "{\"schema\":\"thps-layout-report/v1\",\"viewport\":{\"w\":" +
                    std::to_string(viewport.x) +
                    ",\"h\":" + std::to_string(viewport.y) +
                    "},\"dp_ratio\":" + Num(dp) + ",\"elements\":[";
  bool first = true;
  const Rgb backdrop{double(backdrop_r), double(backdrop_g), double(backdrop_b)};
  for (int i = 0; i < context->GetNumDocuments(); ++i) {
    Rml::ElementDocument* doc = context->GetDocument(i);
    if (doc) Walk(doc, context, backdrop, dp, viewport, &out, &first);
  }
  out += "]}\n";
  return out;
}

}  // namespace thps
