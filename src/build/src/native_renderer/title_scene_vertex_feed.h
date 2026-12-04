#pragma once
#include "title_shader_resources.h"
#include <array>
#include <memory>
#include <span>

namespace thps::native_renderer {
// One guest stream word in host order. Shared by the attribute decoder and the
// vertex feed so a format decodes the same way in both.
uint32_t scene_stream_word(const uint8_t* bytes,uint32_t endian);
// Xenos half: exponent31 is the finite extended range, exponent0 flushes to a
// signed zero instead of a subnormal.
float scene_stream_half(uint32_t bits);
// Decode one fetch at a declaration's offset. Formats 6, 16 and 31 occupy one
// word and leave the unused lanes zero; 37 and 57 are whole 32-bit floats and
// occupy two and three words. Anything else is refused rather than guessed.
std::array<float,4> scene_stream_decode(const uint8_t* bytes,uint32_t format,uint32_t endian);

// The guest register file image one native vertex program reads. The attribute
// location of a guest register is the register number itself, so the feed and
// the translated program agree without either reproducing the other's
// ordering, and the stride is 16 * (highest fetched register + 1).
//
// Registers start at zero, which is not a convenience: the captured programs
// begin `mad` accumulate chains whose addend is a register no instruction has
// written, so retail hardware must start the file at zero for the results to
// be matrix sums. The verified ground vertex has the same shape.
struct TitleVertexFeed {
    // Highest register any declaration writes, plus one. Lanes a fetch does not
    // write stay zero, matching that initial state.
    uint32_t registers=0;
    // Bytes per vertex: registers * 16.
    uint32_t stride=0;
    uint32_t vertices=0;
    // registers vec4 per vertex, in attribute-location order.
    std::vector<float> values;
    uint64_t fingerprint=0;
    size_t byte_size() const;
};
// Decode a translated vertex program's fetch list into its register image.
// Fails closed on a stream, format or addressing form outside the recovered
// scope rather than producing a plausible wrong vertex.
std::shared_ptr<const TitleVertexFeed> prepare_title_vertex_feed(
    const TitleShaderResources&,const std::array<std::span<const uint8_t>,2>&,
    const std::array<uint32_t,2>& endian);
}
