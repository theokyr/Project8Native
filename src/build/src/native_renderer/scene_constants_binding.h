#pragma once
#include <cstdint>

namespace thps::native_renderer {
// The descriptor bindings a scene material packet's constants live at.
//
// There are two layouts and the backend picks between them per packet, from the
// vertex/pixel pair (see `wide_layout` in the test beside this): the compact
// layout reserves binding 20, the wide one binding 32. The shader artifacts
// declare which one they expect, and those declarations are written by a
// separate authoring step - the Python generator for generated fragments, by
// hand for the rest.
//
// **The choice has been measured and it is not derivable from the program.**
// `wide_material_texture_count`'s membership *is* `wide_layout`, and three
// candidates were tested against the 118 registry pairs that have a parsed pixel
// program and all three fail to separate the two sets: the texture count (wide
// rows are {1,3,4,6,7,8,9,10,11} and every one also appears in a not-wide row), the
// maximum constant index (255 for 18 of 20 wide rows and 87 of 98 not-wide ones),
// and the distinct constant count (3..26 against 0..40). The choice comes from how
// the material's technique lays out its constant ranges, which is in the material's
// data and not in the program. See the comment on `wide_material_texture_count`.
//
// That is why the artifact's declaration is the only statement of this fact, and why
// a disagreeing artifact is caught rather than made impossible. R-B's "derive it and
// the drift class goes away" applies to the *texture order*, which is now generated
// and guarded; this one is a table, and it says so.
//
// Nothing tied the two halves together. A fragment generated before the compact
// rule existed kept binding 32 while its packet was compact, which is not a
// wrong image: it reads a descriptor the compact layout never writes, and the
// driver aborts at pipeline creation. That happened once on cretepark and the
// artifact was never regenerated, because a mismatch is invisible until the
// draw is reached on hardware.
//
// Naming the bindings here does not by itself stop the Python emitter from
// disagreeing; the test does, by reading each artifact and comparing it against
// these. What naming them here stops is the backend and the check drifting apart
// while both agree with each other and neither agrees with the shaders.
inline constexpr uint32_t COMPACT_MATERIAL_CONSTANTS_BINDING = 20;
inline constexpr uint32_t WIDE_MATERIAL_CONSTANTS_BINDING = 32;
// The translated vertex program's register bank, bound only for a
// vertex-register-image packet. The compact layout reserves 21 for it.
inline constexpr uint32_t TRANSLATED_VERTEX_CONSTANTS_BINDING = 21;
}
