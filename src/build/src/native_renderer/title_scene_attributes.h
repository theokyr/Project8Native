#pragma once
#include "title_shader_resources.h"
#include <memory>

namespace thps::native_renderer {
struct TitleSceneAttribute {
    TitleVertexFetch declaration;
    uint32_t endian=0;
    // Format lanes before destination register writes/swizzling or shader ALU.
    std::vector<std::array<float,4>> values;
};
struct TitleSceneAttributes {
    std::array<uint32_t,2> strides{},counts{}; // fetch94, fetch95
    std::vector<TitleSceneAttribute> fields;
    uint64_t fingerprint=0;
    size_t byte_size() const;
};
std::shared_ptr<const TitleSceneAttributes> prepare_title_scene_attributes(
    const TitleShaderResources&,const std::array<std::span<const uint8_t>,2>&,
    const std::array<uint32_t,2>& endian);

// Pointers identify locations in the adapter's captured streams. Live reads
// return CPU-owned decoded values and reject undeclared locations. Standalone
// legacy captures use their existing big-endian convention.
class SceneAttributeReader {
 public:
    SceneAttributeReader(std::shared_ptr<const TitleSceneAttributes>,
        std::span<const uint8_t> positions,std::span<const uint8_t> attributes={});
    float half(const uint8_t*) const;
    std::array<float,3> direction(const uint8_t*) const;
    std::array<float,4> color(const uint8_t*) const;
    std::array<float,2> float2(const uint8_t*) const;
    void color(const uint8_t*,float*) const;
    uint32_t rgba8(const uint8_t*) const;
 private:
    // Locate p in the owned streams and refuse unless this many bytes follow it.
    //
    // The legacy branches used to read first and ask afterwards - `unpack(word(p,2),16)`,
    // `uint32_t(p[0])<<8|p[1]` - so a capture whose attributes were never prepared read
    // whatever followed its buffer. AddressSanitizer reports the first of them as a 2-byte
    // heap overflow inside half(); bounding them then turned up 74 reads in the adapter test
    // whose pointer was in neither stream at all, because the environment block indexes
    // guest_vertices while the reader was handed guest_positions and guest_attributes.
    const uint8_t* checked(const uint8_t*,std::size_t bytes) const;
    const std::array<float,4>& value(const uint8_t*,uint32_t format) const;
    std::shared_ptr<const TitleSceneAttributes> owned_;
    std::array<std::span<const uint8_t>,2> sources_;
};
template<class Capture> SceneAttributeReader scene_attributes(const Capture& capture) {
    if constexpr(requires {capture.guest_attributes;})
        return {capture.native_attributes,capture.guest_positions,capture.guest_attributes};
    else if constexpr(requires {capture.guest_vertices;})
        return {capture.native_attributes,capture.guest_vertices};
    else return {capture.native_attributes,capture.vertices};
}
}
