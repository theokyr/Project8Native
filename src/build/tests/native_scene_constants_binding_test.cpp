// Every scene fragment artifact declares the constants binding its descriptor
// layout will provide, and nothing compared the two.
//
// The layout is chosen by the backend, per packet, from the vertex/pixel pair.
// The binding is written into the artifact by whatever produced it - the Python
// generator for generated fragments, by hand for the rest. When they disagree
// the symptom is not a wrong image: the fragment reads a descriptor the layout
// never writes, and the driver aborts at pipeline creation. That happened once
// (scene_material_6998.frag declared 32 while its pair is compact), and it sat
// in the tree because nothing looks at the two halves together and the draw
// that would exercise it is only reached on hardware.
//
// This walks the registry and checks every fragment that declares constants
// against the layout its pair will be served by. It reads the artifact sources
// rather than the compiled SPIR-V because the source is what the emitter writes
// and a source that disagrees fails the build's own shader compilation too.
#include "native_renderer/title_scene_shaders.h"
#include "native_renderer/draw_packet.h"
#include "native_renderer/ground_material_capture.h"
#include "native_renderer/scene_constants_binding.h"
#include "native_renderer/scene_shadow_layered_capture.h"
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <regex>
#include <sstream>
#include <string>
#include <utility>

using namespace thps::native_renderer;
namespace {
// Pairs that declare the wide binding while the backend would give them the
// compact layout. Empty, and it earned its keep on the way there: it held
// scene_material_fb7d and scene_material_d6c4, and when their rows were added
// to ground_material_specs this failed with "0 of the 2 declared known
// ground-spec gaps are still present; remove the fixed ones" - which is the
// list doing exactly what it is for, rather than quietly widening.
//
// The set is exact: a new mismatch fails this test, and so does fixing one of
// these without removing it here.
// Empty today; the mechanism stays because the class of mismatch recurs. The
// explicit count is what lets it be empty - a zero-length C array is not legal,
// and an array that silently becomes length one would be worse.
constexpr std::size_t known_missing_ground_spec_count = 0;
constexpr std::array<std::pair<uint64_t,uint64_t>,known_missing_ground_spec_count>
    known_missing_ground_spec{};
bool known_missing(uint64_t vertex,uint64_t pixel) {
    for(const auto& pair:known_missing_ground_spec)
        if(pair.first==vertex && pair.second==pixel)return true;
    return false;
}
size_t failures=0,cases=0,checked=0,undeclared=0,missing=0,known=0;
void fail(const std::string& what) {
    ++failures;
    std::cerr<<"FAIL "<<what<<'\n';
}
// The layout the backend picks, from the same predicates it uses. Kept here as
// one expression so the three terms can be read against the backend's
// `wide_descriptors`, which is `ground || wide_material || (shadow_layered &&
// shadow_offset>=9)`.
bool wide_layout(uint64_t vertex,uint64_t pixel) {
    if(ground_material_spec(vertex,pixel))return true;
    if(wide_material_texture_count(vertex,pixel)!=0)return true;
    const auto layout=shadow_layered_layout(vertex,pixel);
    return layout.stride!=0 && layout.shadow_offset()>=9;
}
}
int main(int argc,char** argv) {
    if(argc<2) {
        std::cerr<<"usage: native_scene_constants_binding <shader source directory>\n";
        return 2;
    }
    const std::filesystem::path sources=argv[1];
    // Only the constants buffer, not the texture/sampler declarations.
    const std::regex constants(R"(binding=([0-9]+),std430\)[^;]*Constants)");
    for(const auto& recipe:title_scene_shader_recipes()) {
        ++cases;
        std::string stem=recipe.pixel_file;
        if(stem.size()>4)stem.resize(stem.size()-4);   // strip ".spv", leaving "*.frag"
        const auto path=sources/stem;
        std::ifstream file(path);
        if(!file) {
            ++missing;
            continue;
        }
        std::stringstream text;
        text<<file.rdbuf();
        const std::string body=text.str();
        std::smatch match;
        if(!std::regex_search(body,match,constants)) {
            // A fragment with no constants buffer is legitimate - depth-only
            // families have none - and it constrains nothing.
            ++undeclared;
            continue;
        }
        ++checked;
        const uint32_t declared=uint32_t(std::stoul(match[1].str()));
        const uint32_t expected=wide_layout(recipe.vertex_hash,recipe.pixel_hash)?
            WIDE_MATERIAL_CONSTANTS_BINDING:COMPACT_MATERIAL_CONSTANTS_BINDING;
        if(declared!=expected) {
            if(known_missing(recipe.vertex_hash,recipe.pixel_hash)) {
                ++known;
                continue;
            }
            std::ostringstream message;
            message<<"constants binding "<<declared<<" but the pair is served by "<<expected
                   <<": vertex=0x"<<std::hex<<recipe.vertex_hash<<" pixel=0x"<<recipe.pixel_hash
                   <<std::dec<<" "<<recipe.vertex_file<<" -> "<<recipe.pixel_file;
            fail(message.str());
        }
        // A generated fragment must not name the translated vertex bank; only a
        // register-image packet binds 21 and those pairs carry no CPU streams.
        if(declared==TRANSLATED_VERTEX_CONSTANTS_BINDING)
            fail("pixel fragment declares the translated vertex binding: "+std::string(recipe.pixel_file));
    }
    // A check that reads nothing must not pass. The first version of this test
    // looked for `*.frag.frag`, found no sources at all, reported every recipe
    // as missing one, and still exited zero - which is the same shape of
    // failure it was written to catch.
    if(checked==0) {
        std::cerr<<"FAIL read no fragment sources under "<<sources<<"\n";
        ++failures;
    }
    if(missing!=0) {
        std::cerr<<"FAIL "<<missing<<" recipes have no fragment source under "<<sources<<"\n";
        ++failures;
    }
    // Every declared known-missing row must still be one. Otherwise the list
    // outlives the problem and quietly widens.
    if(known!=known_missing_ground_spec_count) {
        std::cerr<<"FAIL "<<known<<" of the "<<known_missing_ground_spec_count
                 <<" declared known ground-spec gaps are still present; remove the fixed ones\n";
        ++failures;
    }
    std::cout<<"scene constants binding: "<<checked<<" declared, "<<undeclared
             <<" without constants, "<<missing<<" without a source, "<<known
             <<" known ground-spec gaps, "<<cases<<" recipes, "<<failures<<" failures\n";
    return failures?1:0;
}
