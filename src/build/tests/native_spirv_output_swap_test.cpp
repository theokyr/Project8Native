// spirv_output_swap.h: the programs native_offscreen_pass draws an MRT pre-pass's outputs with. The fixture is an authored two-output
// fragment program (spirv-as of the module in tools/tests/test_pipeline_recipe_variants.py; both outputs Invariant, an access chain into
// output 1, output 0 computed from output 1). The digests are shared with that test: tools/pipeline_recipe.py derives the same words.
#include "native_renderer/draw_packet.h"
#include "native_renderer/spirv_output_swap.h"
#include <cstdio>
#include <vector>
using namespace thps::native_renderer;
namespace {
const std::vector<uint32_t> kMrt = {
    0x7230203,0x10000,0x70000,0x13,0x0,0x20011,0x1,0x3000e,0x0,0x1,0x8000f,0x4,
    0x1,0x6e69616d,0x0,0x2,0x3,0x4,0x30010,0x1,0x7,0x40047,0x2,0x1e,
    0x0,0x40047,0x3,0x1e,0x0,0x30047,0x3,0x12,0x40047,0x4,0x1e,0x1,
    0x30047,0x4,0x12,0x20013,0x5,0x30021,0x6,0x5,0x30016,0x7,0x20,0x40017,
    0x8,0x7,0x4,0x40015,0x9,0x20,0x1,0x4002b,0x9,0xa,0x3,0x4002b,
    0x7,0xb,0x3f800000,0x40020,0xc,0x1,0x8,0x40020,0xd,0x3,0x8,0x4003b,
    0xc,0x2,0x1,0x4003b,0xd,0x3,0x3,0x4003b,0xd,0x4,0x3,0x40020,
    0xe,0x3,0x7,0x50036,0x5,0x1,0x0,0x6,0x200f8,0xf,0x4003d,0x8,
    0x10,0x2,0x3003e,0x4,0x10,0x50041,0xe,0x11,0x4,0xa,0x3003e,0x11,
    0xb,0x4003d,0x8,0x12,0x4,0x3003e,0x3,0x12,0x100fd,0x10038};
unsigned failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}
// (storage class, Location or -1, in the entry point's interface) of OpVariable `id`.
struct Var { uint32_t storage = 0; int location = -1; bool interface = false; int decorations = 0; };
Var describe(const std::vector<uint32_t>& w, uint32_t id) {
    Var v;
    for (size_t at = 5; at < w.size(); at += w[at] >> 16) {
        const uint32_t count = w[at] >> 16, op = w[at] & 0xFFFFu;
        if (op == 59 && w[at + 2] == id) v.storage = w[at + 3];
        if (op == 71 && w[at + 1] == id) {
            ++v.decorations;
            if (w[at + 2] == 30) v.location = int(w[at + 3]);
        }
        if (op == 15)
            for (uint32_t i = 3; i < count; ++i) v.interface = v.interface || w[at + i] == id;
    }
    return v;
}
}  // namespace
int main() {
    constexpr uint32_t kOut0 = 3, kOut1 = 4, kPrivate = 6, kOutput = 3;
    const auto keep0 = spirv_single_output(kMrt, 0), keep1 = spirv_single_output(kMrt, 1), swap = spirv_swap_output_locations01(kMrt);
    check(!keep0.empty() && !keep1.empty() && !swap.empty(), "all three variants exist");
    check(digest_spirv(keep0) == 0x31556d339a84b0ccull, "keep0 digest (shared with test_pipeline_recipe_variants.py)");
    check(digest_spirv(swap) == 0x191e3a2c850e479aull, "swap digest (shared with test_pipeline_recipe_variants.py)");
    check(digest_spirv(keep1) == 0x189d0f96b57087beull, "keep1 digest (shared with test_pipeline_recipe_variants.py)");
    // keep 0: output 0 stays at Location 0; output 1 is a Private variable with no decorations and no interface entry (SPIR-V 1.0).
    {
        const Var a = describe(keep0, kOut0), b = describe(keep0, kOut1);
        check(a.storage == kOutput && a.location == 0 && a.interface, "keep0: output 0 is the output at location 0");
        check(b.storage == kPrivate && b.location == -1 && !b.interface && b.decorations == 0, "keep0: output 1 is private");
        check(keep0[3] == kMrt[3] + 2, "keep0: two new Private pointer types (the variable's and the access chain's)");
    }
    // keep 1: output 1 is the pass's Location 0; output 0 is Private.
    {
        const Var a = describe(keep1, kOut0), b = describe(keep1, kOut1);
        check(b.storage == kOutput && b.location == 0 && b.interface, "keep1: output 1 is the output at location 0");
        check(a.storage == kPrivate && a.location == -1 && !a.interface && a.decorations == 0, "keep1: output 0 is private");
        check(keep1[3] == kMrt[3] + 1, "keep1: one new Private pointer type (output 0 has no access chain)");
    }
    // The plain exchange is unchanged: same length, Locations 0 <-> 1.
    check(swap.size() == kMrt.size() && describe(swap, kOut0).location == 1 && describe(swap, kOut1).location == 0, "swap exchanges");
    // Nothing to do for a program without a Location 1 output, a bad keep, or a malformed module.
    {
        auto single = kMrt;
        for (size_t at = 5; at < single.size(); at += single[at] >> 16)
            if ((single[at] & 0xFFFFu) == 71 && single[at + 1] == kOut1 && single[at + 2] == 30) single[at + 3] = 2;   // output 1 at location 2
        check(spirv_single_output(single, 0).empty() && spirv_single_output(single, 1).empty(), "no Location 1: no variant");
        check(spirv_single_output(kMrt, 2).empty(), "keep 2 is refused");
        check(spirv_single_output(std::vector<uint32_t>(kMrt.begin(), kMrt.begin() + 20), 0).empty(), "truncated module is refused");
    }
    // A demoted pointer passed to OpCopyObject is not rewritten (a shape outside the rewrite).
    {
        auto copy = kMrt;
        copy.insert(copy.end() - 2, {(4u << 16) | 83u, 13u, 19u, kOut1});   // %19 = OpCopyObject %ptr_out_v4 %out1, before OpReturn
        copy[3] = 20;
        check(spirv_single_output(copy, 0).empty(), "keep0 refuses a copied output pointer");
        check(!spirv_single_output(copy, 1).empty(), "keep1 keeps output 1 (the copied one) and demotes output 0");
    }
    if (failures) return 1;
    std::puts("native_spirv_output_swap: ok");
    return 0;
}
