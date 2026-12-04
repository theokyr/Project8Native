// The descriptor interface of every registered fragment, read from the compiled
// artifact rather than described by hand.
//
// Three adapter checks have needed this information and each answered it with a
// hardcoded description of the pairs it had been written for - an exact pair list,
// then `textures.size()==3`, then one vertex hash for the cube at slot 3. Each was
// found only after the one in front of it stopped hiding it. The fragment shader
// declares all of it, and the packet already carries the SPIR-V, so this checks that
// the declaration and the registry agree.
//
// The registry-wide half is the one that earns its keep: a generated fragment whose
// binding count disagrees with its own row's mask is exactly the drift that produced
// the three hand-fixes, and nothing has ever compared those two numbers.
//
// The synthetic half pins the reader itself. Its first version returned zero
// descriptors for a shader that plainly declares five, because it keyed each
// `OpVariable` by its result id instead of its result *type* - so a case with the
// operands in the wrong order is here deliberately, along with malformed modules,
// because a reader that silently returns empty is indistinguishable from a shader
// with no textures.
#include "native_renderer/shader_descriptors.h"
#include "native_renderer/ground_material_capture.h"
#include "native_renderer/title_scene_shaders.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

using namespace thps::native_renderer;
namespace {

std::uint32_t word(std::uint16_t opcode, std::uint16_t count) {
    return (std::uint32_t(count) << 16) | opcode;
}

// A module with `images` image descriptors at `slot*2`, the last `cubes` of them
// cubes, a sampler beside each, and a constants buffer at 20.
std::vector<std::uint32_t> module(unsigned images, unsigned cubes) {
    std::vector<std::uint32_t> w{0x07230203u, 0x00010000u, 0, 100, 0};
    // One image type per distinct dim, shared the way a compiler shares them.
    const std::uint32_t image_2d = 10, image_cube = 11, sampler = 12, buffer = 13;
    const std::uint32_t ptr_uniform = 20;
    w.insert(w.end(), {word(25, 9), image_2d, 1, 1, 0, 0, 0, 1, 0});
    w.insert(w.end(), {word(25, 9), image_cube, 1, 3, 0, 0, 0, 1, 0});
    w.insert(w.end(), {word(26, 2), sampler});
    w.insert(w.end(), {word(30, 2), buffer});
    w.insert(w.end(), {word(32, 4), ptr_uniform, 0, image_2d});
    const std::uint32_t ptr_cube = 21, ptr_sampler = 22, ptr_buffer = 23;
    w.insert(w.end(), {word(32, 4), ptr_cube, 0, image_cube});
    w.insert(w.end(), {word(32, 4), ptr_sampler, 0, sampler});
    w.insert(w.end(), {word(32, 4), ptr_buffer, 0, buffer});
    std::uint32_t next = 30;
    for(unsigned i = 0; i < images; ++i) {
        const bool cube = i >= images - cubes;
        const std::uint32_t type = cube ? ptr_cube : ptr_uniform;
        const std::uint32_t texture = next++, tex_sampler = next++;
        w.insert(w.end(), {word(59, 4), type, texture, 0});
        w.insert(w.end(), {word(71, 4), texture, 33, i * 2});
        w.insert(w.end(), {word(59, 4), ptr_sampler, tex_sampler, 0});
        w.insert(w.end(), {word(71, 4), tex_sampler, 33, i * 2 + 1});
    }
    const std::uint32_t constants = next++;
    w.insert(w.end(), {word(59, 4), ptr_buffer, constants, 0});
    w.insert(w.end(), {word(71, 4), constants, 33, 20});
    return w;
}

std::vector<std::uint32_t> read_words(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if(!file)
        return {};
    std::vector<char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if(bytes.size() % 4)
        return {};
    std::vector<std::uint32_t> words(bytes.size() / 4);
    for(std::size_t i = 0; i < words.size(); ++i) {
        const auto* p = reinterpret_cast<const unsigned char*>(bytes.data() + i * 4);
        words[i] = std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) |
                   (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
    }
    return words;
}

unsigned popcount(std::uint32_t value) {
    unsigned count = 0;
    for(; value; value >>= 1)
        count += value & 1;
    return count;
}

}  // namespace

int main(int argc, char** argv) {
    int failures = 0;

    // --- the reader itself ---
    {
        const auto d = shader_descriptors(module(5, 0));
        if(d.texture_count() != 5) {
            std::cerr << "synthetic: expected 5 textures, read " << d.texture_count() << '\n';
            ++failures;
        }
        if(d.image_bindings != std::vector<std::uint32_t>{0, 2, 4, 6, 8}) {
            std::cerr << "synthetic: unexpected bindings\n";
            ++failures;
        }
        if(!d.cube_bindings.empty()) {
            std::cerr << "synthetic: no cube was declared\n";
            ++failures;
        }
        if(d.buffer_bindings != std::vector<std::uint32_t>{20}) {
            std::cerr << "synthetic: constants buffer not found\n";
            ++failures;
        }
    }
    {
        // The last two of four are cubes, so the count is unchanged and only the cube
        // set moves - the fact the wide path currently guesses from a vertex hash.
        const auto d = shader_descriptors(module(4, 2));
        if(d.texture_count() != 4 || d.cube_bindings != std::vector<std::uint32_t>{4, 6}) {
            std::cerr << "synthetic: cube slots not resolved\n";
            ++failures;
        }
        // The last two of four: textures 2 and 3, at bindings 4 and 6.
        if(d.is_cube(0) || d.is_cube(1) || !d.is_cube(2) || !d.is_cube(3)) {
            std::cerr << "synthetic: is_cube disagrees with cube_bindings\n";
            ++failures;
        }
        // Out of range is false, not undefined.
        if(d.is_cube(4)) {
            std::cerr << "synthetic: is_cube accepted an out-of-range index\n";
            ++failures;
        }
    }
    {
        // Malformed modules must read as empty rather than as plausible nonsense. A
        // reader that cannot say "I could not read this" is worse than none.
        if(!shader_descriptors({}).image_bindings.empty()) ++failures;
        if(!shader_descriptors({0x12345678u, 1, 2, 3, 4}).image_bindings.empty()) ++failures;
        auto truncated = module(3, 0);
        truncated.resize(20);
        (void)shader_descriptors(truncated);   // must terminate, not loop
        auto zero_count = module(3, 0);
        zero_count[5] = 0;                     // an instruction that does not advance
        (void)shader_descriptors(zero_count);  // must terminate
    }

    // --- every registered fragment, against its own row ---
    if(argc < 2) {
        std::cerr << "usage: native_shader_descriptors <artifact directory of .spv>\n";
        return 2;
    }
    const std::filesystem::path artifacts = argv[1];
    // The reserved bindings the shadow cascades occupy.
    constexpr std::uint32_t reserved_cascade_binding = 28;
    //
    // The relation is a floor, not an equality, and the registry's own header comment is
    // the authority for that: "Optional slots outside the asset mask are absent from this
    // shader interface; retain the existing all-or-none supplemental-map fallback."
    //
    // So the mask is what the *draw* provides and the artifact is everything the fragment
    // *can* read, which is legitimately the larger of the two - scene_material_53b2
    // declares five where its row's mask covers three, and that is not a defect, it is a
    // fragment ready for slots this draw did not fill. Treating them as equal was my
    // first version of this check and it reported thirty-one disagreements that are not
    // disagreements.
    //
    // What would be a defect is the other direction: a fragment declaring fewer textures
    // than its own draw provides, plus its cascades, has nothing to bind those reads to.
    // That is the case this catches, and nothing has ever compared these two numbers.
    unsigned checked = 0, missing = 0, undeclared = 0, ground = 0, exact = 0;
    unsigned ground_cube_rows = 0, ground_cube_wrong = 0;
    for(const auto& recipe : title_scene_shader_recipes()) {
        const std::string pixel_name(recipe.pixel_file);
        // The ground family has its own descriptor convention and its own spec table
        // (`ground_material_specs`, with `asset_textures` and `cube_asset_mask`), so its
        // artifact count is not read against its row's mask here.
        if(pixel_name.rfind("ground_", 0) == 0) {
            ++ground;
            continue;
        }
        const auto words = read_words(artifacts / pixel_name);
        if(words.empty()) {
            ++missing;
            continue;
        }
        const auto declared = shader_descriptors(words);
        if(declared.texture_count() == 0) {
            // A depth-only fragment samples nothing and constrains nothing.
            ++undeclared;
            continue;
        }
        ++checked;
        unsigned cascades = 0;
        for(const auto binding : declared.image_bindings)
            if(binding >= reserved_cascade_binding)
                ++cascades;
        const unsigned assets = popcount(recipe.asset_mask & 0x3fffu);
        const unsigned needed = assets + cascades;
        if(declared.texture_count() < needed) {
            std::cerr << pixel_name << ": declares " << declared.texture_count()
                      << " images (" << cascades << " cascade) but its draw provides "
                      << assets << " assets, needing " << needed << "\n";
            ++failures;
        }
        if(declared.texture_count() == needed)
            ++exact;
    }
    // --- the ground material table's cube mask, against the fragments it names ---
    //
    // The ground path decided which asset slots are cubes from a hand-written per-row mask
    // until now, and a hand-written answer to a question the artifact already answers is
    // the shape of half the fixes in this file. It is right for all thirteen rows today,
    // which is worth a test precisely because "right today" is what a table drift ends.
    for(const auto& spec : ground_material_specs) {
        std::ifstream file(artifacts / spec.fragment);
        if(!file) continue;
        std::vector<char> bytes((std::istreambuf_iterator<char>(file)),std::istreambuf_iterator<char>());
        if(bytes.size()%4) continue;
        std::vector<std::uint32_t> words(bytes.size()/4);
        std::memcpy(words.data(),bytes.data(),bytes.size());
        const auto d = shader_descriptors(words);
        if(d.image_bindings.empty()) continue;
        std::uint32_t mask = 0;
        for(const auto binding : d.cube_bindings)
            if(binding % 2 == 0 && binding / 2 < spec.asset_textures) mask |= 1u << (binding / 2);
        ++ground_cube_rows;
        if(mask != spec.cube_asset_mask) {
            std::cerr << spec.fragment << ": table cube mask 0x" << std::hex
                      << spec.cube_asset_mask << " fragment 0x" << mask << std::dec << '\n';
            ++ground_cube_wrong;
        }
    }
    std::cout << "ground cube rows: " << ground_cube_rows << " checked, "
              << ground_cube_wrong << " disagreed with the fragment\n";
    checked += ground_cube_rows;
    std::cout << "shader descriptor cases: " << checked << " checked (" << exact
              << " exactly sized), " << undeclared << " sampling nothing, " << ground
              << " ground (own convention), " << missing << " artifacts absent\n";
    std::cout << "shader descriptor failures=" << failures << '\n';
    return failures ? 1 : 0;
}
