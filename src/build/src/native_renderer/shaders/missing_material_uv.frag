#version 450

// The missing-material checker in the surface's own parameterisation (`native_missing_material_checker`).
//
// The screen-space checker (missing_material.frag) is a sticker on the window: its cells are 16 pixels of the frame, so on a floor or a wall seen at an
// angle the pattern does not follow the surface and reads as noise laid over it rather than as the surface's material (owner, 2026-10-21: "checkerboards,
// but they don't align to their faces properly"). This variant declares the family's own vec2 output - its first smooth vec2 varying, which is almost
// always the texture coordinate - and sizes the cells by that varying's screen-space derivative, so the pattern is attached to the face:
// perspective-correct, foreshortened with it, and about the same size on screen at any distance.
//
// MM_LOCATION is the vertex program's output location. One artifact is built per location (missing_material_uv_<n>.frag.spv) because a SPIR-V interface
// location is a compile-time constant; the presenter picks the variant that matches the family's own vec2 output and falls back to the screen-space
// checker when the vertex program has no smooth vec2 output at all.
#ifndef MM_LOCATION
#define MM_LOCATION 0
#endif

layout(location = MM_LOCATION) in vec2 uv;
layout(location = 0) out vec4 colour;

void main() {
  // One pixel in the varying's own units; 24 of those per cell. The max() keeps a degenerate or constant varying from dividing by zero.
  // Cells of about 24 pixels along each of the surface coordinate's own axes. Sizing both axes by one fwidth (the old form) made a grazing floor
  // stripe into long converging bars and moire into noise at the far end; per-axis lengths keep the cells readable while the pattern's phase stays on
  // the surface, so it slides with the face instead of sitting on the window.
  const vec2 grad = max(vec2(length(dFdx(uv)), length(dFdy(uv))), vec2(1e-6));
  const vec2 cell = floor(uv / (grad * 24.0));
  const float parity = mod(cell.x + cell.y, 2.0);
  // Full alpha: the checker is opaque, so it reads as the draw's own surface rather than as a blend over whatever was behind it.
  colour = parity < 1.0 ? vec4(1.0, 0.0, 1.0, 1.0) : vec4(0.0, 0.0, 0.0, 1.0);
}
