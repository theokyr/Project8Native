#include "native_renderer/renderer.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string_view>

using namespace thps::native_renderer;

namespace {
// Fixed observations of the source-derived 633E algebra on synthetic inputs.
// The cases isolate each consumed ambient coefficient and distinguish alpha
// masking, additive diffuse and directional masking. No owner asset is used.
constexpr std::array<std::array<uint8_t, 4>, 30> expected{{
    {35, 65, 161, 32}, // complete material
    {22, 22, 65, 32},  // zero additive diffuse retains ambient and sun
    {35, 65, 161, 0},  // zero opacity affects alpha only
    {35, 65, 161, 64}, // full opacity affects alpha only
    {71, 87, 129, 51}, // unit c0
    {13, 43, 96, 32},  // additive diffuse without ambient or sun
    {17, 17, 29, 32},  // ambient without additive diffuse or sun
    {6, 5, 22, 32},    // black directional map clamps to c255.z
    {0, 0, 0, 32},     // zero c255.z removes that floor
    {63, 88, 152, 32}, // nonunit normal, saturated sun
    {19, 68, 128, 32}, // back-facing normal, zero sun
    {20, 26, 26, 32},  // constant ambient only
    {24, 37, 48, 32},  // c208
    {19, 21, 14, 32},  // c209
    {26, 42, 59, 32},  // c210
    {23, 34, 42, 32},  // c211
    {19, 22, 17, 32},  // c212
    {20, 23, 20, 32},  // c213
    {26, 41, 56, 32},  // c214
    {22, 30, 34, 32},  // c215
    {33, 54, 171, 32}, // nondefault c255.x/y polynomial scales
    {70, 86, 161, 64}, // unit vertex color
    {31, 79, 151, 173}, // enabled alpha>0 rejects zero opacity; clear survives
    {35, 65, 161, 32},  // enabled alpha>0 retains positive output
    {31, 79, 151, 173}, // alpha equal to reference must be rejected
    {35, 65, 161, 128}, // reference one float below alpha passes
    {31, 79, 151, 173}, // reference one float above alpha rejects
    {31, 79, 151, 173}, // zero vertex alpha rejects
    {31, 79, 151, 173}, // zero c0 alpha rejects
    {31, 79, 151, 173}, // zero base texture alpha rejects
}};
constexpr std::array<float, 8> raster_depth{{.75f,.5f,.75f,.5f,.75f,.75f,.75f,.75f}};

ShaderArtifact shader(const std::filesystem::path& directory, const char* name,
                      uint64_t source_hash) {
    std::ifstream input(directory / name, std::ios::binary | std::ios::ate);
    const auto size = input.tellg();
    if (!input || size < 20 || size % 4)
        throw Error(ErrorCode::invalid_input, "F660 material shader size");
    ShaderArtifact artifact;
    artifact.source_hash = source_hash;
    artifact.spirv.edit().resize(static_cast<size_t>(size) / 4);
    input.seekg(0);
    input.read(reinterpret_cast<char*>(artifact.spirv.edit().data()), size);
    if (!input)
        throw Error(ErrorCode::invalid_input, "F660 material shader read");
    return artifact;
}

DrawPacket fixture(const std::filesystem::path& directory, unsigned test) {
    DrawPacket packet;
    packet.abi = DrawPacket::Abi::scene_material_v1;
    packet.frame_id = test + 1;
    packet.draw_id = packet.resource_generation = 1;
    packet.vertex_shader = shader(directory, "scene_material_f660.vert.spv", 0xF660E2C6F8C25B8Cull);
    packet.pixel_shader = shader(directory, "scene_material_633e.frag.spv", 0x633E98AB4B7DC314ull);
    packet.vertex_constants.resize(256);
    packet.pixel_constants.resize(256);
    auto constant = [&](unsigned index, std::array<float, 4> value) {
        packet.pixel_constants[index] = std::bit_cast<std::array<uint32_t, 4>>(value);
    };
    constant(0, {.5f, .75f, 1.25f, .625f});
    constant(1, {1, 1, 0, 0});
    constant(177, {0, 0, -1, 0});
    constant(178, {.5f, .25f, .75f, 0});
    constant(255, {3, 1, .3f, 0});
    constexpr std::array<std::array<float, 4>, 9> ambient{{
        {.125f, .1875f, .25f, 0}, {.03125f, -.0625f, .125f, 0},
        {-.125f, .0625f, .03125f, 0}, {.0625f, .03125f, -.0625f, 0},
        {.125f, -.0625f, .03125f, 0}, {-.125f, .09375f, .0625f, 0},
        {.0625f, -.125f, .09375f, 0}, {.03125f, .0625f, -.03125f, 0},
        {.125f, .0625f, .03125f, 0},
    }};
    for (unsigned index = 0; index < ambient.size(); ++index)
        constant(207 + index, ambient[index]);

    std::array<std::array<uint8_t, 4>, 4> texels{{
        {204, 153, 102, 204}, {128, 0, 0, 255},
        {64, 128, 192, 255}, {32, 64, 128, 255},
    }};
    if (test == 1) texels[2] = {};
    if (test == 2) texels[1][0] = 0;
    if (test == 3) texels[1][0] = 255;
    if (test == 4) constant(0, {1, 1, 1, 1});
    if (test == 5 || test == 7 || test == 8 || (test >= 11 && test <= 19))
        for (unsigned index = 207; index <= 215; ++index) constant(index, {});
    if (test == 5 || test == 6 || (test >= 11 && test <= 19)) constant(178, {});
    if (test == 6 || test == 7 || test == 8 || (test >= 11 && test <= 19)) texels[2] = {};
    if (test == 7 || test == 8) texels[3] = {};
    if (test == 8) constant(255, {3, 1, 0, 0});
    if (test >= 11 && test <= 19) {
        constant(207, {.4f, .3f, .2f, 0});
        if (test > 11) constant(207 + test - 11, {.15f, .25f, .35f, 0});
    }
    if (test == 20) constant(255, {1, 2, .3f, 0});
    if (test >= 22) {
        packet.alpha_test = true;
        packet.alpha_compare = DrawPacket::Compare::greater;
        packet.alpha_reference = 0;
    }
    if (test == 22) texels[1][0] = 0;
    if (test >= 24 && test <= 26) {
        // Binary-exact alpha=.5, so strict equality and adjacent floats test
        // the source comparison independently of UNORM output rounding.
        constant(0, {.5f, .75f, 1.25f, .5f});
        texels[0][3] = texels[1][0] = 255;
        packet.alpha_reference = test == 24 ? .5f :
            std::nextafter(.5f, test == 25 ? 0.f : 1.f);
    }
    if (test == 28) constant(0, {.5f, .75f, 1.25f, 0});
    if (test == 29) texels[0][3] = 0;
    for (const auto& texel : texels) {
        TexturePacket texture;
        texture.width = texture.height = 1;
        texture.row_bytes = 4;
        texture.rgba.assign(texel.begin(), texel.end());
        packet.textures.push_back(std::move(texture));
    }

    // The production F660 vertex ABI consumes its prepared normal at byte116.
    // Constant varyings across a full-target quad avoid interpolation ambiguity.
    struct Vertex { std::array<float, 4> position; uint32_t color; std::array<float, 32> values; };
    static_assert(sizeof(Vertex) == 148);
    const std::array<std::array<float, 2>, 4> corners{{{-1, -1}, {1, -1}, {-1, 1}, {1, 1}}};
    std::array<Vertex, 4> vertices{};
    std::array<float, 3> normal{.5f, -.25f, .75f};
    if (test == 9) normal = {1, -.5f, 1.5f};
    if (test == 10) normal = {0, 0, -1};
    for (unsigned index = 0; index < vertices.size(); ++index) {
        auto& vertex = vertices[index];
        vertex.position = {corners[index][0], corners[index][1], .5f, 1};
        vertex.color = test == 21 ? 0xffffffffu : 0x80ffc080u;
        if (test >= 24 && test <= 26) vertex.color = 0xffffc080u;
        if (test == 27) vertex.color = 0x00ffc080u;
        for (unsigned lane = 0; lane < 6; ++lane) vertex.values[lane] = .5f;
        for (unsigned lane = 0; lane < 3; ++lane) vertex.values[24 + lane] = normal[lane];
    }
    packet.stride = sizeof(Vertex);
    packet.vertices.resize(sizeof(vertices));
    std::memcpy(packet.vertices.data(), vertices.data(), sizeof(vertices));
    packet.indices = {0, 1, 2, 2, 1, 3};
    packet.width = packet.height = 8;
    packet.samples = 2;
    packet.viewport = {0, 0, 8, 8, 0, 1};
    packet.scissor = {0, 0, 8, 8};
    packet.depth_test = packet.depth_write = true;
    packet.depth_compare = DrawPacket::Compare::less_equal;
    packet.initial_clear = DrawPacket::AttachmentClear{{31, 79, 151, 173}, .75f, 0};
    return packet;
}
}

int main(int argc, char** argv) try {
    const char* enabled = std::getenv("THPS_NATIVE_VULKAN_TESTS");
    if (!enabled || std::string_view(enabled) != "1") return 77;
    if (argc != 2) throw Error(ErrorCode::invalid_input, "Expected shader directory");
    RenderSession session;
    unsigned failures = 0;
    for (unsigned test = 0; test < expected.size(); ++test) {
        auto packet = fixture(argv[1], test);
        const auto image = session.render_pass(std::span(&packet, 1));
        session.retire_frame();
        if (image.sample_rgba.size() != 512 || image.depth.size() != 128)
            throw Error(ErrorCode::readback, "F660 material readback shape");
        unsigned wrong = 0;
        for (unsigned sample = 0; sample < 128; ++sample) {
            bool differs = image.depth[sample] != (test < 22 ? .5f : raster_depth[test-22]);
            for (unsigned channel = 0; channel < 4; ++channel)
                differs |= std::abs(int(image.sample_rgba[sample * 4 + channel]) - expected[test][channel]) > 1;
            wrong += differs;
        }
        if (wrong) {
            ++failures;
            std::cerr << "F660 material case=" << test << " wrong_samples=" << wrong << " first_rgba=";
            for (unsigned channel = 0; channel < 4; ++channel)
                std::cerr << unsigned(image.sample_rgba[channel]) << ',';
            std::cerr << '\n';
        }
    }
    std::cout << "F660 material GPU cases=" << expected.size() << " failed=" << failures << '\n';
    return failures ? 1 : 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
