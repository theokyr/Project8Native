// Unit test for the layout reporter on a fixture document: a focusable button
// inside the viewport, one hanging off the edge, small text, and a contrast
// pair with a known ratio. Needs no window; a stub renderer is enough for
// RmlUi to lay out text with the bundled font.
#include "../src/layout_report.h"

#include <RmlUi/Core.h>

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>

namespace {

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

class StubRenderer final : public Rml::RenderInterface {
 public:
  Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex>,
                                              Rml::Span<const int>) override {
    return 1;
  }
  void RenderGeometry(Rml::CompiledGeometryHandle, Rml::Vector2f,
                      Rml::TextureHandle) override {}
  void ReleaseGeometry(Rml::CompiledGeometryHandle) override {}
  Rml::TextureHandle LoadTexture(Rml::Vector2i&, const Rml::String&) override {
    return 0;
  }
  Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte>,
                                     Rml::Vector2i) override {
    return 1;
  }
  void ReleaseTexture(Rml::TextureHandle) override {}
  void EnableScissorRegion(bool) override {}
  void SetScissorRegion(Rml::Rectanglei) override {}
};

// Pull `"key":value` for the element whose id is `id` out of the report.
std::string Field(const std::string& json, const std::string& id,
                  const std::string& key) {
  const auto at = json.find("\"id\":\"" + id + "\"");
  if (at == std::string::npos) return "<missing>";
  const auto end = json.find("}\n", at);
  const auto row_end = json.find("\"contrast\"", at);
  (void)end;
  const auto k = json.find("\"" + key + "\":", at);
  if (k == std::string::npos || k > row_end + 40) return "<missing>";
  auto v = k + key.size() + 3;
  auto stop = json.find_first_of(",}", v);
  return json.substr(v, stop - v);
}

}  // namespace

int main() {
  Check(std::fabs(thps::LayoutContrastRatio(0, 0, 0, 255, 255, 255) - 21.0) < 0.01,
        "black on white is 21:1");
  Check(std::fabs(thps::LayoutContrastRatio(255, 255, 255, 255, 255, 255) - 1.0) <
            0.01,
        "identical colours are 1:1");

  StubRenderer renderer;
  Rml::SetRenderInterface(&renderer);
  Check(Rml::Initialise(), "RmlUi initialises");
  Check(Rml::LoadFontFace(std::string(THPS_TEST_UI_DIR) +
                              "/fonts/NotoSans-Regular.ttf",
                          true),
        "font loads");
  Rml::Context* context = Rml::CreateContext("t", Rml::Vector2i(400, 300));
  Check(context != nullptr, "context");

  const char* rml = R"(<rml><head><style>
    body { width: 400px; height: 300px; font-family: "Noto Sans";
           background-color: #ffffff; color: #000000; }
    .btn { display: block; position: absolute; width: 120px; height: 40px;
           tab-index: auto; font-size: 20px; }
    #inside { left: 10px; top: 10px; }
    #outside { left: 350px; top: 10px; }
    #small { position: absolute; left: 10px; top: 100px; font-size: 12px; color: #777777; }
    #hidden { display: none; }
  </style></head><body>
    <div id="inside" class="btn">Okay</div>
    <div id="outside" class="btn">Far</div>
    <div id="small">tiny grey</div>
    <div id="hidden" class="btn">never</div>
  </body></rml>)";
  Rml::ElementDocument* doc = context->LoadDocumentFromMemory(rml);
  Check(doc != nullptr, "fixture loads");
  doc->Show();
  context->Update();

  const std::string json = thps::BuildLayoutReportJson(context, 0, 0, 0);
  Check(json.find("thps-layout-report/v1") != std::string::npos, "schema tag");
  Check(Field(json, "inside", "focusable") == "true", "button is focusable");
  Check(Field(json, "inside", "inside_viewport") == "true", "inside is inside");
  Check(Field(json, "outside", "inside_viewport") == "false",
        "off-edge button flagged");
  Check(Field(json, "inside", "font_size_dp") == "20.00", "font size in dp");
  Check(Field(json, "small", "focusable") == "false", "plain text not focusable");
  Check(Field(json, "small", "font_size_dp") == "12.00", "small font reported");
  Check(Field(json, "small", "fg") == "\"#777777\"", "fg colour");
  Check(Field(json, "small", "bg") == "\"#ffffff\"", "bg colour");
  const double ratio = std::atof(Field(json, "small", "contrast").c_str());
  Check(std::fabs(ratio - 4.48) < 0.05, "#777 on white is about 4.48:1");
  Check(json.find("\"id\":\"hidden\"") == std::string::npos,
        "display:none elements are not reported");

  Rml::Shutdown();
  return 0;
}
