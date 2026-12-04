#version 450

// The missing-material checker in the surface's own parameterisation, for vertex programs whose interpolants are vec4 (the material and ground families
// declare one vec4 per output location - `o0..o7`, `uv01/uv23/uv45`), not vec2. The first two components are used as the surface coordinate: for the
// ground that is uv0, for the material families a packed pair of the same texture coordinates the fragment stage samples with. The cells are sized by
// the coordinate's screen-space derivative, so the pattern is attached to the face (see missing_material_uv.frag).
//
// MM_LOCATION is the vertex program's output location; one artifact is built per location and the presenter picks the one that matches.

#ifndef MM_LOCATION
#define MM_LOCATION 0
#endif

layout(location = MM_LOCATION) in vec4 surface_io;
layout(location = 0) out vec4 colour;

void main() {
  const vec2 uv = surface_io.xy;
  // Cells of about 24 pixels along each of the surface coordinate's own axes. Sizing both axes by one fwidth (the old form) made a grazing floor
  // stripe into long converging bars and moire into noise at the far end; per-axis lengths keep the cells readable while the pattern's phase stays on
  // the surface, so it slides with the face instead of sitting on the window.
  const vec2 grad = max(vec2(length(dFdx(uv)), length(dFdy(uv))), vec2(1e-6));
  const vec2 cell = floor(uv / (grad * 24.0));
  const float parity = mod(cell.x + cell.y, 2.0);
  colour = parity < 1.0 ? vec4(1.0, 0.0, 1.0, 1.0) : vec4(0.0, 0.0, 0.0, 1.0);
}
