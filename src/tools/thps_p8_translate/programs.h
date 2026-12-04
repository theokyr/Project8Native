#pragma once
// Disc-derived shader program corpus for the native renderer: a C++ port of recomp/tools/bound_vertex_programs.py,
// vertex_declaration_patch.py and title_vertex_declarations.py (the Python tools are the specification and the test oracle).
//
// From the bytes of DATA/FXFILES/MaterialLibrary.bin.xen it produces
//   * every bound vertex program: each library vertex container patched with each catalogued declaration that supplies every
//     usage the program fetches (the D3D layer's declaration patch, sub_823C1C98),
//   * every library pixel program (no patch touches them),
//   * every library vertex program unpatched (the "object copy" a recipe row may name),
//   * every partial binding: a container patched with a catalogued declaration that lacks some of the usages it fetches (those
//     fetches keep the patch's default). The title draws textured materials on meshes without UVs (flags 0x838 / 0x438); that is
//     where 0693ac90, 826f5842 and 7625e109 come from (bound_vertex_programs.generate_partial).
// Programs are keyed by GuestHash: XXH3-64 of the big-endian words, the identity the runtime and the dump file names use.
// No SDK dependency: this unit is built into the unit test as well.
#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

namespace thp8::programs {

using Words = std::vector<uint32_t>;

uint64_t GuestHash(const Words& words);

struct VertexContainer {
  size_t at = 0;
  Words words;
  std::vector<uint32_t> fetches;  // fetch instruction word indexes, sorted
  std::vector<uint32_t> usage;
};

std::vector<VertexContainer> VertexContainers(const uint8_t* lib, size_t size);

struct Corpus {
  std::map<uint64_t, Words> bound;      // patched vertex programs
  std::map<uint64_t, Words> unpatched;  // library vertex programs not already among `bound`
  std::map<uint64_t, Words> partial;    // partial-declaration bindings not already among `bound`
  std::map<uint64_t, Words> pixel;
  size_t containers = 0;
  size_t catalogue_size = 0;
};

Corpus Generate(const uint8_t* lib, size_t size);

}  // namespace thp8::programs
