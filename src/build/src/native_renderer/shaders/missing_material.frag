#version 450

// The missing-material checker (`native_missing_material_checker`).
//
// A scene draw whose shader pair has no recipe still has geometry and, for many families, a translated vertex program - the table's vertex artifacts
// are shared across several pixel families, so what is usually missing is the pixel stage. Drawing such a draw with this fragment shader paints a
// procedural magenta/black checker over the draw's own triangles, through the scene pipeline and under the draw's own depth state, so the surface
// appears where it belongs and occludes correctly. Before this, those draws vanished and the region read as a hole in the world.
//
// Why screen space, when the request was world or UV space: the vertex families do not agree on a varying layout (some are bridge-style streams, some
// are translated retail programs with their own interpolation), and gl_FragCoord is the one input that exists for every one of them without
// inventing a varying per family. The cell size is therefore fixed in pixels rather than scaled to the draw; it is legible at 1280x720 and at the
// Deck's resolution, which is what this needs to be - a mark that says "a draw is missing here", not a measurement of the surface.
layout(location = 0) out vec4 colour;

void main() {
  const float cell = 16.0;
  const vec2 cell_xy = floor(gl_FragCoord.xy / cell);
  const float parity = mod(cell_xy.x + cell_xy.y, 2.0);
  // Full alpha: the checker is opaque, so it reads as the draw's own surface rather than as a blend over whatever was behind it.
  colour = parity < 1.0 ? vec4(1.0, 0.0, 1.0, 1.0) : vec4(0.0, 0.0, 0.0, 1.0);
}
