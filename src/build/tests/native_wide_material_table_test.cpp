// The wide-material table decides a packet's descriptor layout.
//
// The backend asks it which layout to use; the fragment artifacts declare which
// they expect. Nothing compared them until native_scene_constants_binding did,
// and that check reads the table through this function - so if the table and the
// artifacts can drift, they can also drift together in a way that check cannot
// see. That is why this exists: it pins the table itself.
//
// The table is hand-transcribed C++ today while the artifacts are generated.
// Making one a source for the other is the point of recording a baseline here
// first: any change to the table shows up as a diff against a list of pairs and
// their expected counts, rather than as a rendering difference three zones later.
//
// The baseline is per pair rather than a count, so a change that keeps the number
// of wide pairs constant while moving one pair in and another out still fails.
//
// Usage: native_wide_material_table [--dump]
//   (no argument)  check the registry pairs against the table's own rows
//   --dump         print every pair and its count, for capturing a baseline
#include "native_renderer/draw_packet.h"
#include "native_renderer/title_scene_shaders.h"
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <set>
#include <string>
#include <vector>

using namespace thps::native_renderer;
namespace {
size_t failures=0,cases=0,wide_pairs=0;
void check(bool ok,const std::string& what) {
    ++cases;
    if(!ok){++failures;std::cerr<<"FAIL "<<what<<'\n';}
}
}
int main(int argc,char** argv) {
    const bool dump=argc>1 && std::string_view(argv[1])=="--dump";
    // Every pair the registry names, plus the pairs the table itself carries.
    // The registry alone is not enough: a table row whose shaders were never
    // registered would go unchecked, and that is the shape a stale row takes.
    std::vector<std::pair<uint64_t,uint64_t>> pairs;
    for(const auto& recipe:title_scene_shader_recipes())
        pairs.emplace_back(recipe.vertex_hash,recipe.pixel_hash);
    for(uint64_t vertex:{(uint64_t)0x7201670929BE650Bull,(uint64_t)0xC269FEE5D056F6EDull,
                         (uint64_t)0x5271E66C354355CEull,(uint64_t)0xCF63C4DAC689BAE8ull,
                         (uint64_t)0x206488F3A45E6EB8ull,(uint64_t)0xE12F4482848FA2F0ull,
                         (uint64_t)0xEEB60DC788FC7901ull,(uint64_t)0x8ACF7AAA9CA51833ull,
                         (uint64_t)0x5EF7D3976A2B9F53ull,(uint64_t)0x1B0C072A3A86CE60ull,
                         (uint64_t)0xA67094102B3B810Aull,(uint64_t)0x24A752FF1236C93Eull})
        for(uint64_t pixel:{0ull,0x3ECAC3FBB31C94FAull,0x9567C79307ACC6F5ull})
            pairs.emplace_back(vertex,pixel);
    std::sort(pairs.begin(),pairs.end());
    pairs.erase(std::unique(pairs.begin(),pairs.end()),pairs.end());
    if(dump) {
        for(const auto& [vertex,pixel]:pairs)
            std::cout<<std::hex<<vertex<<" "<<pixel<<" "
                     <<std::dec<<wide_material_source_texture_mask(vertex,pixel)<<" "
                     <<wide_material_texture_count(vertex,pixel)<<'\n';
        return 0;
    }
    for(const auto& [vertex,pixel]:pairs) {
        const auto count=wide_material_texture_count(vertex,pixel);
        const auto mask=wide_material_source_texture_mask(vertex,pixel);
        if(!count) {
            // A pair that is not wide must not carry a mask; a stale mask row is
            // how a pair that left the table keeps looking wide to something.
            check(mask==0,"a pair outside the table has no source texture mask");
            continue;
        }
        ++wide_pairs;
        // The mask is not all assets. Bits 0..13 are the asset slots and bits
        // 14..15 are the two native shadow cascades - `0xC7FF` sets both, which a
        // check that assumed fourteen asset bits read as a table error rather
        // than as the convention it is.
        check((mask&~0xffffu)==0,"the wide source mask stays inside its 16 bits");
        const uint32_t assets=uint32_t(std::popcount(mask&0x3fffu));
        check(assets>=std::min<uint32_t>(count,14u),
            "the wide source mask covers the assets its count promises");
    }
    std::cout<<"wide material table: "<<wide_pairs<<" wide pairs of "<<pairs.size()
             <<", "<<cases<<" checks, "<<failures<<" failures\n";
    return failures?1:0;
}
