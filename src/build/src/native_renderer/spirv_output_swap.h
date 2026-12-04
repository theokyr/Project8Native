#pragma once
// native_offscreen_pass: a fragment program's second colour output as the only one a single-attachment pass writes. The presenter renders
// an MRT pre-pass (the title's oC0 and oC1 into two targets of one surface set) as two passes; the second pass draws the same program with
// its Output Location decorations 0 and 1 exchanged, so the colour attachment at location 0 receives oC1 and oC0 is discarded. Only the
// literals of two OpDecorate instructions change: the word count stays, the digest does not. thps_p8_pipeline_cook and
// tools/pipeline_recipe.py derive the same variant from every translated fragment program, so its pipelines can be cooked.
#include <cstdint>
#include <map>
#include <set>
#include <vector>

namespace thps::native_renderer {

// The variant's words, or empty when the program has no Output variable decorated Location 1 (nothing to exchange).
inline std::vector<std::uint32_t> spirv_swap_output_locations01(const std::vector<std::uint32_t>& words) {
    constexpr std::uint32_t kOpVariable = 59, kOpDecorate = 71, kDecorationLocation = 30, kStorageOutput = 3;
    if (words.size() < 5 || words[0] != 0x07230203u) return {};
    std::set<std::uint32_t> outputs;
    for (std::size_t at = 5; at < words.size();) {
        const std::uint32_t count = words[at] >> 16, opcode = words[at] & 0xFFFFu;
        if (count == 0 || at + count > words.size()) return {};
        if (opcode == kOpVariable && count >= 4 && words[at + 3] == kStorageOutput) outputs.insert(words[at + 2]);
        at += count;
    }
    std::vector<std::uint32_t> out = words;
    bool has0 = false, has1 = false;
    for (std::size_t at = 5; at < out.size();) {
        const std::uint32_t count = out[at] >> 16, opcode = out[at] & 0xFFFFu;
        if (opcode == kOpDecorate && count == 4 && out[at + 2] == kDecorationLocation && outputs.count(out[at + 1])) {
            if (out[at + 3] == 0u) {
                out[at + 3] = 1u;
                has0 = true;
            } else if (out[at + 3] == 1u) {
                out[at + 3] = 0u;
                has1 = true;
            }
        }
        at += count;
    }
    (void)has0;
    if (!has1) return {};
    return out;
}


// native_offscreen_single_output: the program as the only colour output of a single-attachment pass, without the warning the plain exchange
// earns (Undefined-Value-ShaderOutputNotConsumed: a pipeline whose fragment program writes a location with no colour attachment; rc6 vv, 5 + 5
// koi/fountain pre-pass pipelines). The Output variable decorated Location `keep` (0 or 1) becomes the pass's Location 0; every other Output
// variable with a Location becomes a Private variable of the same type: its loads and stores, and with them the kept output's value, are
// unchanged, but it is no longer part of the interface (no decorations, no OpEntryPoint entry before SPIR-V 1.4) - the program declares only
// the output its pass consumes. A new OpTypePointer Private follows each Output pointer type the demoted variables (and access chains into
// them) use. Empty when the program has no Output decorated Location 1 (a single-output program needs no variant), has no output at `keep`,
// or passes a demoted pointer anywhere but OpLoad / OpStore / an access chain (not a shape the translator emits; nothing is rewritten then).
// thps_p8_pipeline_cook and tools/pipeline_recipe.py derive the same two variants (keep 0 and keep 1) from every translated fragment program.
inline std::vector<std::uint32_t> spirv_single_output(const std::vector<std::uint32_t>& words, std::uint32_t keep) {
    constexpr std::uint32_t kOpEntryPoint = 15, kOpTypePointer = 32, kOpFunctionCall = 57, kOpVariable = 59, kOpCopyMemory = 63,
                            kOpCopyMemorySized = 64, kOpAccessChain = 65, kOpInBoundsAccessChain = 66, kOpPtrAccessChain = 67, kOpDecorate = 71,
                            kOpCopyObject = 83, kOpSelect = 169, kOpPhi = 245, kDecorationLocation = 30, kStorageOutput = 3, kStoragePrivate = 6;
    if (keep > 1u || words.size() < 5 || words[0] != 0x07230203u) return {};
    std::set<std::uint32_t> outputs;
    std::map<std::uint32_t, std::uint32_t> location;                  // output variable -> its Location
    std::map<std::uint32_t, std::pair<std::uint32_t, std::uint32_t>> pointer;   // OpTypePointer id -> (storage class, pointee)
    std::map<std::uint32_t, std::uint32_t> private_pointer;           // pointee -> an existing OpTypePointer Private
    std::map<std::uint32_t, std::uint32_t> variable_type;             // output variable -> its pointer type
    for (std::size_t at = 5; at < words.size();) {
        const std::uint32_t count = words[at] >> 16, opcode = words[at] & 0xFFFFu;
        if (count == 0 || at + count > words.size()) return {};
        if (opcode == kOpVariable && count >= 4 && words[at + 3] == kStorageOutput) {
            outputs.insert(words[at + 2]);
            variable_type[words[at + 2]] = words[at + 1];
        } else if (opcode == kOpTypePointer && count == 4) {
            pointer[words[at + 1]] = {words[at + 2], words[at + 3]};
            if (words[at + 2] == kStoragePrivate) private_pointer.emplace(words[at + 3], words[at + 1]);
        }
        at += count;
    }
    for (std::size_t at = 5; at < words.size(); at += words[at] >> 16)
        if ((words[at] & 0xFFFFu) == kOpDecorate && (words[at] >> 16) == 4 && words[at + 2] == kDecorationLocation && outputs.count(words[at + 1]))
            location[words[at + 1]] = words[at + 3];
    std::uint32_t kept = 0;
    bool has1 = false;
    std::set<std::uint32_t> demoted;   // the demoted variables, then every access chain into them
    for (const auto& [id, at_location] : location) {
        if (at_location == 1u) has1 = true;
        if (at_location == keep && kept == 0u) kept = id;
        else demoted.insert(id);
    }
    if (!has1 || kept == 0u) return {};
    const std::set<std::uint32_t> roots = demoted;
    std::map<std::uint32_t, std::uint32_t> retype;   // an Output pointer type a demoted id uses -> its Private twin (0 until assigned)
    for (std::uint32_t id : roots) retype[variable_type[id]] = 0u;
    for (std::size_t at = 5; at < words.size(); at += words[at] >> 16) {
        const std::uint32_t count = words[at] >> 16, opcode = words[at] & 0xFFFFu;
        if ((opcode == kOpAccessChain || opcode == kOpInBoundsAccessChain || opcode == kOpPtrAccessChain) && count >= 4 && demoted.count(words[at + 3])) {
            demoted.insert(words[at + 2]);
            retype[words[at + 1]] = 0u;
        } else if (opcode == kOpFunctionCall || opcode == kOpCopyObject || opcode == kOpSelect || opcode == kOpPhi || opcode == kOpCopyMemory ||
                   opcode == kOpCopyMemorySized) {
            for (std::uint32_t i = 1; i < count; ++i)
                if (demoted.count(words[at + i])) return {};
        }
    }
    std::uint32_t bound = words[3];
    for (auto& [type, twin] : retype) {
        const auto found = pointer.find(type);
        if (found == pointer.end() || found->second.first != kStorageOutput) return {};
        const auto existing = private_pointer.find(found->second.second);
        twin = existing != private_pointer.end() ? existing->second : bound++;
    }
    std::vector<std::uint32_t> out(words.begin(), words.begin() + 5);
    out[3] = bound;
    const bool interface_lists_all_globals = words[1] >= 0x00010400u;
    for (std::size_t at = 5; at < words.size();) {
        const std::uint32_t count = words[at] >> 16, opcode = words[at] & 0xFFFFu;
        const auto op = words.begin() + std::ptrdiff_t(at);
        at += count;
        if (opcode == kOpEntryPoint && count >= 4 && !interface_lists_all_globals) {
            std::size_t name_end = 3;   // the name literal: up to and including the word holding its NUL
            while (name_end < count) {
                const std::uint32_t w = op[std::ptrdiff_t(name_end++)];
                if ((w & 0xFFu) == 0 || (w & 0xFF00u) == 0 || (w & 0xFF0000u) == 0 || (w & 0xFF000000u) == 0) break;
            }
            std::vector<std::uint32_t> entry(op, op + std::ptrdiff_t(name_end));
            for (std::size_t i = name_end; i < count; ++i)
                if (!roots.count(op[std::ptrdiff_t(i)])) entry.push_back(op[std::ptrdiff_t(i)]);
            entry[0] = (std::uint32_t(entry.size()) << 16) | kOpEntryPoint;
            out.insert(out.end(), entry.begin(), entry.end());
            continue;
        }
        if (opcode == kOpDecorate && count >= 3 && roots.count(op[1])) continue;   // no Location, no Invariant on a Private variable
        out.insert(out.end(), op, op + count);
        std::uint32_t* written = out.data() + (out.size() - count);
        if (opcode == kOpDecorate && count == 4 && written[1] == kept && written[2] == kDecorationLocation) written[3] = 0u;
        if (opcode == kOpTypePointer && count == 4) {
            const auto twin = retype.find(written[1]);
            if (twin != retype.end() && twin->second >= words[3])   // a new twin, right after the type it mirrors (its pointee precedes both)
                out.insert(out.end(), {(4u << 16) | kOpTypePointer, twin->second, kStoragePrivate, written[3]});
            written = nullptr;
        }
        if (written && opcode == kOpVariable && count >= 4 && roots.count(written[2])) {
            written[1] = retype[written[1]];
            written[3] = kStoragePrivate;
        }
        if (written && (opcode == kOpAccessChain || opcode == kOpInBoundsAccessChain || opcode == kOpPtrAccessChain) && count >= 4 &&
            demoted.count(written[2]))
            written[1] = retype[written[1]];
    }
    return out;
}

}  // namespace thps::native_renderer
