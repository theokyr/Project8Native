#pragma once

// What a fragment shader's descriptor interface actually declares.
//
// The adapter has needed the same three facts three times - how many textures a draw
// carries, which of them are cubes, and where the constants live - and has answered each
// one with a hardcoded description of the pairs it happened to have been written for: an
// exact `(vertex, pixel)` list, then a fixed `textures.size()==3`, then a single vertex
// hash for the cube at slot 3. Each was found only after the one in front of it stopped
// hiding it, and each is declared by the fragment shader, which the packet already
// carries as `ShaderArtifact::spirv`.
//
// So this reads the declaration instead. SPIR-V resolves a descriptor through three
// hops - `OpVariable` names its `OpTypePointer`, the pointer names its pointee, and the
// pointee says whether this is an image, a sampler or a buffer - and the first hop is
// the one that is easy to get wrong. Keying a variable by anything other than its
// *type* word makes every lookup miss, which is how a first attempt returned zero
// descriptors for a shader that plainly declares five.
//
// The adapter's binding convention is `index * 2` for the image and `index * 2 + 1` for
// its sampler, so the image bindings *are* the slot indices.

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace thps::native_renderer {

struct ShaderDescriptors {
    // Bindings of `OpTypeImage` descriptors, sorted. Under the adapter's convention
    // these are `slot * 2`, so this list's size is the material's texture count.
    std::vector<uint32_t> image_bindings;
    // The subset of the above whose `Dim` is Cube. This is what the wide path currently
    // decides by comparing the vertex hash against one value.
    std::vector<uint32_t> cube_bindings;
    // Bindings of storage buffers - the constants bank under the adapter's convention.
    std::vector<uint32_t> buffer_bindings;

    std::size_t texture_count() const { return image_bindings.size(); }
    // By binding, not by position. A fragment's slots need not be contiguous - d6c4
    // declares 0, 2, 4 and 26 - so the index into `image_bindings` is not the slot the
    // adapter is asking about. The adapter's convention is `slot * 2`.
    bool cube_at_binding(std::uint32_t binding) const {
        return std::find(cube_bindings.begin(), cube_bindings.end(), binding) != cube_bindings.end();
    }
    bool has_binding(std::uint32_t binding) const {
        return std::find(image_bindings.begin(), image_bindings.end(), binding) != image_bindings.end();
    }
    bool is_cube(std::size_t texture_index) const {
        if(texture_index >= image_bindings.size())
            return false;
        const uint32_t binding = image_bindings[texture_index];
        return std::find(cube_bindings.begin(), cube_bindings.end(), binding) != cube_bindings.end();
    }
};

namespace shader_descriptor_detail {

// SPIR-V opcodes and enumerants this reader needs, named rather than left as literals.
enum : uint16_t {
    op_type_image = 25,
    op_type_sampler = 26,
    op_type_runtime_array = 29,
    op_type_struct = 30,
    op_type_pointer = 32,
    op_variable = 59,
    op_decorate = 71,
};
enum : uint32_t {
    storage_class_uniform_constant = 0,
    decoration_binding = 33,
    // `Dim` in `OpTypeImage`. Only the two a fragment's texture declarations use are
    // named; anything else is neither.
    dim_2d = 1,
    dim_cube = 3,
};

// The first value recorded against a key, or `fallback`.
inline uint32_t lookup(const std::vector<std::pair<uint32_t, uint32_t>>& table,
                       uint32_t key, uint32_t fallback = 0) {
    for(const auto& [k, v] : table)
        if(k == key)
            return v;
    return fallback;
}

inline bool has(const std::vector<std::pair<uint32_t, uint32_t>>& table, uint32_t key) {
    for(const auto& [k, _] : table)
        if(k == key)
            return true;
    return false;
}

inline bool contains(const std::vector<uint32_t>& values, uint32_t value) {
    return std::find(values.begin(), values.end(), value) != values.end();
}

}  // namespace shader_descriptor_detail

// Walks the module once and resolves afterwards, because variables, pointers and image
// types are declared once and referenced by id.
inline ShaderDescriptors shader_descriptors(const std::vector<uint32_t>& spirv) {
    using namespace shader_descriptor_detail;
    ShaderDescriptors out;
    if(spirv.size() < 5 || spirv[0] != 0x07230203u)
        return out;

    std::vector<std::pair<uint32_t, uint32_t>> binding_of;        // target id -> binding
    std::vector<std::pair<uint32_t, uint32_t>> pointer_to;        // pointer id -> pointee id
    std::vector<std::pair<uint32_t, uint32_t>> variable_type;     // variable id -> pointer id
    std::vector<std::pair<uint32_t, uint32_t>> variable_storage;  // variable id -> storage class
    std::vector<std::pair<uint32_t, uint32_t>> image_dim;         // image type id -> Dim
    std::vector<std::pair<uint32_t, uint32_t>> runtime_array_element;  // array id -> element id
    std::vector<uint32_t> struct_types;

    std::size_t i = 5;
    while(i < spirv.size()) {
        const uint16_t opcode = uint16_t(spirv[i] & 0xffffu);
        const uint32_t words = spirv[i] >> 16;
        // A zero word count would not advance the walk. The spec forbids it; stepping by
        // one keeps a malformed module from looping forever.
        const std::size_t step = words ? words : 1;
        if(i + step > spirv.size())
            break;
        switch(opcode) {
        case op_decorate:
            if(step >= 4 && spirv[i + 2] == decoration_binding)
                binding_of.emplace_back(spirv[i + 1], spirv[i + 3]);
            break;
        case op_variable:
            // Operands: ResultType, ResultId, StorageClass.
            if(step >= 4) {
                variable_type.emplace_back(spirv[i + 2], spirv[i + 1]);
                variable_storage.emplace_back(spirv[i + 2], spirv[i + 3]);
            }
            break;
        case op_type_pointer:
            // Operands: ResultId, StorageClass, Type.
            if(step >= 4)
                pointer_to.emplace_back(spirv[i + 1], spirv[i + 3]);
            break;
        case op_type_image:
            // Operands: ResultId, SampledType, Dim, Depth, Arrayed, MS, Sampled, Format.
            if(step >= 9)
                image_dim.emplace_back(spirv[i + 1], spirv[i + 3]);
            break;
        case op_type_struct:
            if(step >= 2)
                struct_types.push_back(spirv[i + 1]);
            break;
        case op_type_runtime_array:
            // Operands: ResultId, ElementType. Recorded as a pair so a buffer whose
            // pointee is an array of structs resolves the same as one that points at the
            // struct directly - both spellings occur.
            if(step >= 3)
                runtime_array_element.emplace_back(spirv[i + 1], spirv[i + 2]);
            break;
        default:
            break;
        }
        i += step;
    }

    for(const auto& [id, storage] : variable_storage) {
        if(storage != storage_class_uniform_constant || !has(binding_of, id))
            continue;
        const uint32_t binding = lookup(binding_of, id);
        // Two hops, not one: the variable names a pointer type, and the pointer names
        // the pointee that says what this descriptor is. Stopping after the first hop is
        // how this reader first reported zero descriptors for a shader declaring five -
        // and the same mistake, twice, in the same afternoon.
        const uint32_t pointee = lookup(pointer_to, lookup(variable_type, id));
        if(has(image_dim, pointee)) {
            out.image_bindings.push_back(binding);
            if(lookup(image_dim, pointee) == dim_cube)
                out.cube_bindings.push_back(binding);
        } else if(contains(struct_types, pointee) ||
                  contains(struct_types, lookup(runtime_array_element, pointee))) {
            out.buffer_bindings.push_back(binding);
        }
    }
    std::sort(out.image_bindings.begin(), out.image_bindings.end());
    std::sort(out.cube_bindings.begin(), out.cube_bindings.end());
    std::sort(out.buffer_bindings.begin(), out.buffer_bindings.end());
    return out;
}

}  // namespace thps::native_renderer
