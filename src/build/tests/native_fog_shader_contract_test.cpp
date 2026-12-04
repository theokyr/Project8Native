#include <bit>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
constexpr uint32_t kSpirvMagic = 0x07230203;
constexpr uint16_t kOpImageSampleExplicitLod = 88;
constexpr uint16_t kOpExtInst = 12;
constexpr uint16_t kOpDecorate = 71;
constexpr uint16_t kOpConstant = 43;
constexpr uint16_t kOpDPdxCoarse = 213;
constexpr uint16_t kOpDPdyCoarse = 214;
constexpr uint32_t kDecorationCentroid = 16;
constexpr uint32_t kDecorationInvariant = 18;
constexpr uint32_t kImageOperandsGradMask = 0x4;
constexpr uint32_t kGlslStd450Floor = 8;

std::vector<uint32_t> read_module(const char* path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    const auto size = input.tellg();
    if (!input || size < 20 || size > 1024 * 1024 || size % 4)
        throw std::runtime_error("Invalid SPIR-V module");
    std::vector<uint32_t> words(static_cast<size_t>(size) / 4);
    input.seekg(0);
    input.read(reinterpret_cast<char*>(words.data()), size);
    if (!input || words.front() != kSpirvMagic)
        throw std::runtime_error("Unreadable SPIR-V module");
    return words;
}

struct Contract {
    unsigned invariant = 0;
    unsigned centroid = 0;
    unsigned depth_bias = 0;
    unsigned coarse_dx = 0;
    unsigned coarse_dy = 0;
    unsigned gradient_sample = 0;
    unsigned coordinate_floor = 0;
};

Contract inspect(const std::vector<uint32_t>& words) {
    Contract found;
    for (size_t offset = 5; offset < words.size();) {
        const uint16_t count = static_cast<uint16_t>(words[offset] >> 16);
        const uint16_t opcode = static_cast<uint16_t>(words[offset]);
        if (!count || offset + count > words.size())
            throw std::runtime_error("Malformed SPIR-V instruction stream");
        if (opcode == kOpExtInst && count >= 6) {
            found.coordinate_floor += words[offset + 4] == kGlslStd450Floor;
        } else if (opcode == kOpDecorate && count >= 3) {
            found.centroid += words[offset + 2] == kDecorationCentroid;
            found.invariant += words[offset + 2] == kDecorationInvariant;
        } else if (opcode == kOpConstant && count >= 4) {
            found.depth_bias += words[offset + 3] == std::bit_cast<uint32_t>(0.00146484375f);
        } else if (opcode == kOpDPdxCoarse) {
            ++found.coarse_dx;
        } else if (opcode == kOpDPdyCoarse) {
            ++found.coarse_dy;
        } else if (opcode == kOpImageSampleExplicitLod && count >= 6) {
            found.gradient_sample += (words[offset + 5] & kImageOperandsGradMask) != 0;
        }
        offset += count;
    }
    return found;
}
}

int main(int argc, char** argv) try {
    if (argc != 3)
        throw std::runtime_error("Expected fog vertex and fragment SPIR-V paths");
    const Contract vertex = inspect(read_module(argv[1]));
    const Contract fragment = inspect(read_module(argv[2]));
    const bool passed = vertex.invariant >= 2 && fragment.centroid >= 2 &&
        fragment.depth_bias >= 1 && fragment.coarse_dx >= 1 &&
        fragment.coarse_dy >= 1 && fragment.gradient_sample >= 1 &&
        fragment.coordinate_floor >= 1;
    std::cout << "native fog shader contract: invariant=" << vertex.invariant
              << " centroid=" << fragment.centroid
              << " depth_bias=" << fragment.depth_bias
              << " coarse_dx=" << fragment.coarse_dx
              << " coarse_dy=" << fragment.coarse_dy
              << " gradient_sample=" << fragment.gradient_sample
              << " coordinate_floor=" << fragment.coordinate_floor
              << " passed=" << passed << '\n';
    return passed ? 0 : 1;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
