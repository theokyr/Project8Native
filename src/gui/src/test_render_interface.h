// Offscreen-test-only render interface (compiled only with THPS_P8_GUI_TEST_HOOKS).
//
// RmlUi's SDL backend draws with a custom premultiplied blend mode
// (ONE, ONE_MINUS_SRC_ALPHA). SDL's software renderer - the only renderer the
// offscreen video driver offers - does not honour that mode for textured
// geometry, so glyph edges were composited twice and goldens came out garbled.
//
// The fix is confined to the test path: this subclass hands the stock SDL
// renderer straight-alpha data and the stock BLEND mode, which every SDL
// renderer (software included) implements exactly:
//   * vertex colours are un-premultiplied when geometry is compiled,
//   * generated (font atlas) textures are un-premultiplied before upload,
//   * loaded images are uploaded as authored (straight) instead of being
//     premultiplied,
//   * every texture and the draw state use SDL_BLENDMODE_BLEND.
// The mathematics is identical to the release path (src*a + dst*(1-a)); only
// where the multiplication happens moves. Release builds never see this file.

#pragma once

#ifdef THPS_P8_GUI_TEST_HOOKS

#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>

#include <algorithm>
#include <vector>

#include <RmlUi/Core/Vertex.h>

#include "RmlUi_Renderer_SDL.h"

class StraightAlphaTestRenderInterface final : public RenderInterface_SDL {
 public:
  explicit StraightAlphaTestRenderInterface(SDL_Renderer* renderer)
      : RenderInterface_SDL(renderer), renderer_(renderer) {}

  // Call right after BeginFrame(): the base class switches the draw state to
  // the custom premultiplied mode there.
  void UseStraightAlphaDrawState() {
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
  }

  Rml::CompiledGeometryHandle CompileGeometry(
      Rml::Span<const Rml::Vertex> vertices,
      Rml::Span<const int> indices) override {
    auto* geometry = new Geometry;
    geometry->vertices.assign(vertices.begin(), vertices.end());
    geometry->indices.assign(indices.begin(), indices.end());
    for (Rml::Vertex& vertex : geometry->vertices) {
      Rml::ColourbPremultiplied& c = vertex.colour;
      if (c.alpha == 0) {
        c.red = c.green = c.blue = 0;
      } else if (c.alpha != 255) {
        const auto lift = [&](Rml::byte v) {
          return static_cast<Rml::byte>(
              std::min(255, (static_cast<int>(v) * 255 + c.alpha / 2) / c.alpha));
        };
        c.red = lift(c.red);
        c.green = lift(c.green);
        c.blue = lift(c.blue);
      }
    }
    geometry->base = RenderInterface_SDL::CompileGeometry(
        Rml::Span<const Rml::Vertex>(geometry->vertices),
        Rml::Span<const int>(geometry->indices));
    return reinterpret_cast<Rml::CompiledGeometryHandle>(geometry);
  }

  void RenderGeometry(Rml::CompiledGeometryHandle handle,
                      Rml::Vector2f translation,
                      Rml::TextureHandle texture) override {
    const auto* geometry = reinterpret_cast<Geometry*>(handle);
    if (texture) {
      RenderInterface_SDL::RenderGeometry(geometry->base, translation, texture);
      return;
    }
    // Untextured geometry goes to SDL one triangle per call. Given a whole
    // mesh, SDL's software path first tries to re-read consecutive triangle
    // pairs as axis-aligned rectangles (SDL_render.c, the software renderer's
    // RenderGeometry reinterpretation) and gets RmlUi's rounded boxes wrong:
    // the top band of every rounded background, border and chip came out with
    // stepped dark gaps along the band's diagonal, which read as clipped text
    // in the goldens (owner report 2026-11-26). GPU renderers, and so the real
    // launcher, draw the same mesh cleanly. A lone triangle cannot be paired,
    // so it takes SDL's plain triangle fill. Colours are already straight
    // (CompileGeometry above).
    for (std::size_t i = 0; i + 2 < geometry->indices.size(); i += 3) {
      SDL_Vertex tri[3];
      for (int k = 0; k < 3; ++k) {
        const Rml::Vertex& v = geometry->vertices[geometry->indices[i + k]];
        tri[k].position = {v.position.x + translation.x, v.position.y + translation.y};
        tri[k].tex_coord = {0.f, 0.f};
        tri[k].color = {v.colour.red / 255.f, v.colour.green / 255.f,
                        v.colour.blue / 255.f, v.colour.alpha / 255.f};
      }
      SDL_RenderGeometry(renderer_, nullptr, tri, 3, nullptr, 0);
    }
  }

  void ReleaseGeometry(Rml::CompiledGeometryHandle handle) override {
    auto* geometry = reinterpret_cast<Geometry*>(handle);
    RenderInterface_SDL::ReleaseGeometry(geometry->base);
    delete geometry;
  }

  Rml::TextureHandle LoadTexture(Rml::Vector2i& dimensions,
                                 const Rml::String& source) override {
    SDL_Surface* loaded = IMG_Load(source.c_str());
    if (!loaded) return {};
    SDL_Surface* rgba = SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(loaded);
    if (!rgba) return {};
    dimensions = {rgba->w, rgba->h};
    SDL_Texture* texture = SDL_CreateTextureFromSurface(renderer_, rgba);
    SDL_DestroySurface(rgba);
    if (texture) SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
    return reinterpret_cast<Rml::TextureHandle>(texture);
  }

  Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> source,
                                     Rml::Vector2i dimensions) override {
    std::vector<Rml::byte> straight(source.begin(), source.end());
    for (std::size_t i = 0; i + 3 < straight.size(); i += 4) {
      const int alpha = straight[i + 3];
      if (alpha == 0 || alpha == 255) continue;
      for (std::size_t j = 0; j < 3; ++j)
        straight[i + j] = static_cast<Rml::byte>(
            std::min(255, (static_cast<int>(straight[i + j]) * 255 + alpha / 2) /
                              alpha));
    }
    SDL_Surface* surface = SDL_CreateSurfaceFrom(
        dimensions.x, dimensions.y, SDL_PIXELFORMAT_RGBA32, straight.data(),
        dimensions.x * 4);
    if (!surface) return {};
    SDL_Texture* texture = SDL_CreateTextureFromSurface(renderer_, surface);
    SDL_DestroySurface(surface);
    if (texture) SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
    return reinterpret_cast<Rml::TextureHandle>(texture);
  }

 private:
  struct Geometry {
    std::vector<Rml::Vertex> vertices;
    std::vector<int> indices;
    Rml::CompiledGeometryHandle base = {};
  };
  SDL_Renderer* renderer_;
};

#endif  // THPS_P8_GUI_TEST_HOOKS
