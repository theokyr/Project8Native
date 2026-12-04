// See pair_manifest.h. This walks SPIR-V modules the SDK translator produced;
// it never edits instruction bodies, only the DescriptorSet/Binding decorations
// of descriptor variables, so the translated ALU/fetch code is exactly what the
// translator emitted.
#include "pair_manifest.h"

#include <algorithm>
#include <cstring>
#include <array>
#include <map>
#include <set>
#include <sstream>

namespace thp8::translator_abi {
namespace {

enum : uint16_t {
    kOpEntryPoint = 15,
    kOpName = 5,
    kOpTypeImage = 25,
    kOpTypeSampler = 26,
    kOpTypeArray = 28,
    kOpTypeRuntimeArray = 29,
    kOpTypeStruct = 30,
    kOpTypePointer = 32,
    kOpVariable = 59,
    kOpDecorate = 71,
};
enum : uint32_t {
    kDecorationBuiltIn = 11,
    kDecorationBinding = 33,
    kDecorationDescriptorSet = 34,
    kBuiltInPosition = 0,
    kBuiltInFragCoord = 15,
    kBuiltInFrontFacing = 17,
    kBuiltInFragDepth = 22,
    kBuiltInVertexIndex = 42,
    kStorageClassUniformConstant = 0,
    kStorageClassInput = 1,
    kStorageClassUniform = 2,
    kStorageClassOutput = 3,
    kStorageClassStorageBuffer = 12,
};

struct RawVar {
    uint32_t id = 0;
    uint32_t type_id = 0;
    uint32_t storage_class = 0;
};

struct Decorations {
    std::map<uint32_t, uint32_t> binding, set, builtin, location;
};

// The literal string of an OpName starts at operand 2 and runs to the end of
// the instruction, NUL terminated.
std::string LiteralName(const std::vector<uint32_t>& words, size_t first, size_t last) {
    std::string out;
    for (size_t i = first; i < last; ++i) {
        const uint32_t word = words[i];
        for (unsigned shift = 0; shift < 32; shift += 8) {
            const char c = char((word >> shift) & 0xFFu);
            if (!c) return out;
            out.push_back(c);
        }
    }
    return out;
}

struct Scan {
    Decorations decorations;
    std::vector<RawVar> variables;
    std::map<uint32_t, std::string> names;
    std::map<uint32_t, uint32_t> pointer_storage, pointer_type;
    std::set<uint32_t> image_types, sampler_types, struct_types, runtime_array_types;
    // Struct types decorated BufferBlock (SPIR-V 1.0 storage buffers are
    // declared as Uniform storage class with a BufferBlock pointee).
    std::set<uint32_t> buffer_block_types;
    std::map<uint32_t, uint32_t> runtime_array_element, array_element;
    std::set<uint32_t> interface_ids;
};

Scan ScanModule(const std::vector<uint32_t>& spirv) {
    Scan scan;
    if (spirv.size() < 5) return scan;
    size_t i = 5;
    while (i < spirv.size()) {
        const uint32_t word = spirv[i];
        const uint16_t opcode = uint16_t(word & 0xFFFFu);
        const size_t count = word >> 16;
        const size_t step = count ? count : 1;
        if (i + step > spirv.size()) break;
        switch (opcode) {
            case kOpName:
                if (step >= 3) scan.names[spirv[i + 1]] = LiteralName(spirv, i + 2, i + step);
                break;
            case kOpDecorate:
                if (step >= 3) {
                    const uint32_t target = spirv[i + 1], decoration = spirv[i + 2];
                    if (decoration == kDecorationBinding && step >= 4) scan.decorations.binding[target] = spirv[i + 3];
                    else if (decoration == kDecorationDescriptorSet && step >= 4) scan.decorations.set[target] = spirv[i + 3];
                    else if (decoration == kDecorationBuiltIn && step >= 4) scan.decorations.builtin[target] = spirv[i + 3];
                    else if (decoration == 30 /* Location */ && step >= 4) scan.decorations.location[target] = spirv[i + 3];
                    else if (decoration == 3 /* BufferBlock */) scan.buffer_block_types.insert(target);
                }
                break;
            case kOpVariable:
                if (step >= 4) scan.variables.push_back({spirv[i + 2], spirv[i + 1], spirv[i + 3]});
                break;
            case kOpTypePointer:
                if (step >= 4) {
                    scan.pointer_storage[spirv[i + 1]] = spirv[i + 2];
                    scan.pointer_type[spirv[i + 1]] = spirv[i + 3];
                }
                break;
            case kOpTypeImage:
                if (step >= 2) scan.image_types.insert(spirv[i + 1]);
                break;
            case kOpTypeSampler:
                if (step >= 2) scan.sampler_types.insert(spirv[i + 1]);
                break;
            case kOpTypeStruct:
                if (step >= 2) scan.struct_types.insert(spirv[i + 1]);
                break;
            case kOpTypeArray:
                if (step >= 3) scan.array_element[spirv[i + 1]] = spirv[i + 2];
                break;
            case kOpTypeRuntimeArray:
                if (step >= 3) {
                    scan.runtime_array_types.insert(spirv[i + 1]);
                    scan.runtime_array_element[spirv[i + 1]] = spirv[i + 2];
                }
                break;
            case kOpEntryPoint:
                // Operands: ExecutionModel, EntryPoint id, name (words), interface ids.
                if (step >= 4) {
                    size_t name_start = i + 3;
                    size_t cursor = name_start;
                    bool done = false;
                    while (cursor < i + step && !done) {
                        uint32_t w = spirv[cursor];
                        for (unsigned shift = 0; shift < 32; shift += 8)
                            if (!char((w >> shift) & 0xFFu)) { done = true; break; }
                        ++cursor;
                    }
                    for (size_t k = cursor; k < i + step; ++k) scan.interface_ids.insert(spirv[k]);
                }
                break;
            default:
                break;
        }
        i += step;
    }
    return scan;
}

uint32_t lookup_array_element(const Scan& scan, uint32_t id) {
    auto it = scan.runtime_array_element.find(id);
    if (it != scan.runtime_array_element.end()) return it->second;
    auto fixed = scan.array_element.find(id);
    return fixed == scan.array_element.end() ? 0u : fixed->second;
}

std::string KindOf(const Scan& scan, const RawVar& var) {
    const auto pointer = [&](uint32_t id) {
        auto it = scan.pointer_type.find(id);
        return it == scan.pointer_type.end() ? 0u : it->second;
    };
    const uint32_t pointee = pointer(var.type_id);
    if (scan.image_types.count(pointee)) return "image";
    if (scan.sampler_types.count(pointee)) return "sampler";
    if (scan.struct_types.count(pointee)) {
        if (scan.buffer_block_types.count(pointee)) return "storage_buffer";
        return var.storage_class == kStorageClassUniform ? "uniform_block" : "storage_buffer";
    }
    if (scan.buffer_block_types.count(lookup_array_element(scan, pointee))) return "storage_buffer";
    auto array = scan.runtime_array_element.find(pointee);
    if (array != scan.runtime_array_element.end() && scan.struct_types.count(array->second))
        return "storage_buffer";
    return "other";
}

}  // namespace

ModuleInfo Inspect(const std::vector<uint32_t>& spirv) {
    ModuleInfo info;
    const Scan scan = ScanModule(spirv);
    for (const auto& var : scan.variables) {
        auto set = scan.decorations.set.find(var.id);
        auto binding = scan.decorations.binding.find(var.id);
        if (set == scan.decorations.set.end() && binding == scan.decorations.binding.end()) continue;
        DescriptorVar descriptor;
        descriptor.id = var.id;
        descriptor.storage_class = var.storage_class;
        descriptor.set = set == scan.decorations.set.end() ? 0u : set->second;
        descriptor.binding = binding == scan.decorations.binding.end() ? 0u : binding->second;
        auto name = scan.names.find(var.id);
        if (name != scan.names.end()) descriptor.name = name->second;
        descriptor.kind = KindOf(scan, var);
        info.descriptors.push_back(std::move(descriptor));
    }
    for (const auto& [id, builtin] : scan.decorations.builtin) {
        const bool is_input = scan.interface_ids.count(id) != 0;
        switch (builtin) {
            case kBuiltInPosition: if (!is_input) info.writes_position = true; break;
            case kBuiltInVertexIndex: info.has_vertex_index = true; break;
            case kBuiltInFragCoord: info.has_frag_coord = true; break;
            case kBuiltInFrontFacing: info.has_front_facing = true; break;
            case kBuiltInFragDepth: info.writes_depth = true; break;
            default: break;
        }
    }
    for (const auto& var : scan.variables) {
        if (!scan.interface_ids.count(var.id)) continue;
        auto location = scan.decorations.location.find(var.id);
        if (location == scan.decorations.location.end()) continue;
        if (var.storage_class == kStorageClassInput) info.input_locations.push_back(location->second);
        else if (var.storage_class == kStorageClassOutput) info.output_locations.push_back(location->second);
        else if (var.storage_class == kStorageClassStorageBuffer ||
                 var.storage_class == kStorageClassUniform) info.uses_shared_memory = true;
    }
    std::sort(info.input_locations.begin(), info.input_locations.end());
    info.input_locations.erase(std::unique(info.input_locations.begin(), info.input_locations.end()), info.input_locations.end());
    std::sort(info.output_locations.begin(), info.output_locations.end());
    info.output_locations.erase(std::unique(info.output_locations.begin(), info.output_locations.end()), info.output_locations.end());
    std::sort(info.descriptors.begin(), info.descriptors.end(), [](const DescriptorVar& a, const DescriptorVar& b) {
        return a.set != b.set ? a.set < b.set : a.binding < b.binding;
    });
    return info;
}

RemapResult RemapStage(std::vector<uint32_t>& spirv, bool vertex,
                       const std::vector<TextureBinding>& textures,
                       const std::vector<SamplerBinding>& samplers) {
    RemapResult result;
    if (spirv.size() < 5 || spirv[0] != 0x07230203u) {
        result.error = "not a SPIR-V module";
        return result;
    }
    const Scan scan = ScanModule(spirv);
    struct Edit { uint32_t set_word = 0, binding_word = 0; uint32_t new_set = 0, new_binding = 0; };
    std::vector<Edit> edits;
    std::set<uint32_t> used_bindings;
    const uint32_t texture_count = uint32_t(textures.size());
    const uint32_t sampler_count = uint32_t(samplers.size());
    // The translator declares both the signed and the unsigned image for every
    // fetch constant it samples (and both the 2D and the 3D view for stacked
    // ones); the guest picks one at run time from the fetch constant's sign
    // bits. The native set has one image per fetch constant, so the variants of
    // a fetch are aliases of it - but only while they agree on the dimension,
    // because one binding cannot be both a 2D array and a 3D image.
    std::map<uint32_t, uint32_t> fetch_dimension;
    std::map<uint32_t, std::array<uint32_t, 4>> fetch_sampler_filters;
    for (const auto& texture : textures) {
        auto inserted = fetch_dimension.emplace(texture.fetch_constant, texture.dimension);
        if (!inserted.second && inserted.first->second != texture.dimension) {
            result.error = "fetch constant " + std::to_string(texture.fetch_constant) +
                           " is sampled as more than one dimension in one stage";
            return result;
        }
    }
    for (const auto& sampler : samplers) {
        const std::array<uint32_t, 4> filters{sampler.mag_filter, sampler.min_filter, sampler.mip_filter,
                                              sampler.aniso_filter};
        auto inserted = fetch_sampler_filters.emplace(sampler.fetch_constant, filters);
        if (!inserted.second && inserted.first->second != filters) {
            result.error = "fetch constant " + std::to_string(sampler.fetch_constant) +
                           " needs two different samplers in one stage";
            return result;
        }
    }
    for (const auto& var : scan.variables) {
        auto set_it = scan.decorations.set.find(var.id);
        auto binding_it = scan.decorations.binding.find(var.id);
        if (set_it == scan.decorations.set.end() && binding_it == scan.decorations.binding.end()) continue;
        const uint32_t set = set_it == scan.decorations.set.end() ? 0u : set_it->second;
        const uint32_t binding = binding_it == scan.decorations.binding.end() ? 0u : binding_it->second;
        const std::string kind = KindOf(scan, var);
        uint32_t new_binding = 0;
        if (set == 0 && binding == 0 && kind == "storage_buffer") {
            new_binding = kBindingGuestVertexMemory;
        } else if (set == 1 && kind == "uniform_block") {
            switch (binding) {
                case 0: new_binding = kBindingSystemConstants; break;
                case 1: new_binding = kBindingFloatConstantsVertex; break;
                case 2: new_binding = kBindingFloatConstantsPixel; break;
                case 3: new_binding = kBindingBoolLoopConstants; break;
                case 4: new_binding = vertex ? kBindingFetchConstantsVertex : kBindingFetchConstantsPixel; break;
                default:
                    result.error = "unexpected constant buffer binding " + std::to_string(binding);
                    return result;
            }
        } else if (set == 3 && kind == "image") {
            if (binding >= texture_count) {
                result.error = "texture binding " + std::to_string(binding) + " outside the translated list (" +
                               std::to_string(texture_count) + ")";
                return result;
            }
            new_binding = textures[binding].fetch_constant * 2;
        } else if (set == 3 && kind == "sampler") {
            if (binding < texture_count || binding - texture_count >= sampler_count) {
                result.error = "sampler binding " + std::to_string(binding) + " outside the translated list (" +
                               std::to_string(texture_count) + "+" + std::to_string(sampler_count) + ")";
                return result;
            }
            new_binding = samplers[binding - texture_count].fetch_constant * 2 + 1;
        } else if (set == 2) {
            result.error = "the vertex stage samples textures, which the single-set ABI cannot place yet";
            return result;
        } else {
            std::ostringstream message;
            message << "unmapped descriptor set " << set << " binding " << binding << " kind " << kind;
            result.error = message.str();
            return result;
        }
        if (new_binding >= 32 && new_binding < kBindingSystemConstants) {
            result.error = "binding outside both descriptor regions";
            return result;
        }
        // Texture and sampler variants of one fetch constant share a binding by
        // construction. A buffer/constant binding collision is refused.
        if (!used_bindings.insert(new_binding).second && !(set == 3)) {
            result.error = "two translated descriptors need binding " + std::to_string(new_binding);
            return result;
        }
        Edit edit;
        edit.new_set = 0;
        edit.new_binding = new_binding;
        // Locate the decoration instructions again to patch their value word.
        size_t i = 5;
        while (i < spirv.size()) {
            const uint32_t word = spirv[i];
            const uint16_t opcode = uint16_t(word & 0xFFFFu);
            const size_t count = word >> 16;
            const size_t step = count ? count : 1;
            if (i + step > spirv.size()) break;
            if (opcode == kOpDecorate && step >= 4 && spirv[i + 1] == var.id) {
                if (spirv[i + 2] == kDecorationBinding) edit.binding_word = uint32_t(i + 3);
                else if (spirv[i + 2] == kDecorationDescriptorSet) edit.set_word = uint32_t(i + 3);
            }
            i += step;
        }
        edits.push_back(edit);
    }
    for (const auto& edit : edits) {
        if (edit.binding_word) spirv[edit.binding_word] = edit.new_binding;
        if (edit.set_word) spirv[edit.set_word] = edit.new_set;
    }
    // The packet's texture slots are the unique fetch constants in the order the
    // translator first declared them, each at `fetch * 2`.
    std::vector<uint32_t> seen;
    for (const auto& texture : textures) {
        if (std::find(seen.begin(), seen.end(), texture.fetch_constant) == seen.end()) {
            seen.push_back(texture.fetch_constant);
            result.texture_bindings.push_back(texture.fetch_constant * 2);
        }
    }
    result.ok = true;
    result.descriptors = Inspect(spirv).descriptors;
    return result;
}

}  // namespace thp8::translator_abi
