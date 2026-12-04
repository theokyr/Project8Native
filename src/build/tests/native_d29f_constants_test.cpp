#include "native_renderer/scene_color_capture_adapter.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <iostream>

using namespace thps::native_renderer;

namespace {
using Vec = std::array<float, 4>;
using Constants = std::map<uint32_t, std::array<uint32_t, 4>>;
constexpr std::array<std::array<float, 3>, 3> positions{{
    {-.5f, -.25f, .25f}, {.5f, -.25f, .5f}, {0.f, .5f, .75f}}};

std::array<uint32_t, 4> bits(Vec value) {
    std::array<uint32_t, 4> result;
    for (size_t i = 0; i < 4; ++i) result[i] = std::bit_cast<uint32_t>(value[i]);
    return result;
}

Constants constants(float unit, float exponent) {
    Constants result;
    result[0] = bits({.125f, .25f, .375f, .5f});
    result[1] = bits({.5f, .625f, .75f, .875f});
    result[2] = bits({.4f, 0.f, 0.f, 0.f});
    result[3] = bits({2.f, 0.f, 0.f, 0.f});
    result[4] = bits({.75f, 0.f, 0.f, 0.f});
    result[177] = bits({.25f, -.5f, .75f, 0.f});
    result[178] = bits({.25f, .5f, .75f, 1.f});
    result[254] = bits({unit, .125f, exponent, .75f});
    result[255] = bits({.25f, 0.f, 0.f, 0.f});
    for (uint32_t row = 0; row < 4; ++row) {
        Vec matrix{};
        matrix[row] = 1.f;
        result[224 + row] = bits(matrix);
    }
    return result;
}

// Independent real-valued oracle for the audited D29F dataflow. c254.x is
// consumed by both scattering terms and the extinction subtraction; c254.z
// is the phase exponent. Distinct RGBA coefficients also guard the final
// register permutations, which cancel to ordinary RGBA order. Double/pow
// deliberately avoids mirroring the adapter's float/exp2(log2) expression.
std::array<std::array<double, 4>, 2> expected(
    const std::array<float, 3>& position, const Constants& values) {
    const auto c = [&](uint32_t row, size_t lane) {
        return double(std::bit_cast<float>(values.at(row)[lane]));
    };
    double radius_squared = 0;
    for (float coordinate : position) radius_squared += double(coordinate) * coordinate;
    double incidence = 0;
    for (size_t i = 0; i < 3; ++i)
        incidence -= double(position[i]) * c(177, i) / std::sqrt(radius_squared);
    const double unit = c(254, 0), g = c(2, 0);
    const double phase_denominator = std::abs(g * g + unit - 2 * g * incidence);
    const double phase = std::pow(unit - g, 2) / std::pow(phase_denominator, c(254, 2));
    std::array<std::array<double, 4>, 2> result{};
    for (size_t i = 0; i < 4; ++i) {
        const double total = c(0, i) + c(1, i);
        const double extinction = std::pow(2.0, -total * c(254, 3));
        const double rayleigh = c(3, 0) * c(254, 1) * c(0, i) *
                                (incidence * incidence + unit);
        const double mie = c(4, 0) * c(255, 0) * c(1, i) * phase;
        result[0][i] = (rayleigh + mie) / total * c(178, i) * (unit - extinction);
        result[1][i] = extinction;
    }
    return result;
}

template<class Capture> Capture geometry(const Constants& values) {
    Capture result;
    result.frame = 1;
    result.order = 2;
    result.vertex_shader_hash = 0xD29F793A3627368Full;
    result.vertex_constants = values;
    result.primitive = 6;
    result.index_element_size = 2;
    result.vertex_fetch = 95;
    result.viewport = {0, 0, 32, 32, 0, 1};
    result.color_mask = 15;
    result.guest_indices = {0, 0, 0, 1, 0, 2};
    for (const auto& position : positions) {
        for (float coordinate : position) {
            const auto word = std::bit_cast<uint32_t>(coordinate);
            result.guest_vertices.insert(result.guest_vertices.end(), {
                uint8_t(word >> 24), uint8_t(word >> 16), uint8_t(word >> 8), uint8_t(word)});
        }
        result.guest_vertices.insert(result.guest_vertices.end(), 8, 0);
    }
    return result;
}

ShaderArtifact shader() {
    ShaderArtifact result;
    result.spirv = {0x07230203, 0x10000, 0, 1, 0};
    return result;
}

float word(const DrawPacket& packet, size_t vertex, size_t lane) {
    float result;
    std::memcpy(&result, packet.vertices.data() + vertex * packet.stride + lane * 4, 4);
    return result;
}

bool close(float actual, double reference) {
    return std::isfinite(actual) && std::abs(double(actual) - reference) <=
           2e-6 * std::max(1.0, std::abs(reference));
}
}

int main() try {
    unsigned cases = 0, failed = 0;
    for (float unit : {.75f, 1.f, 1.25f}) for (float exponent : {.5f, 1.5f, 2.25f}) {
        const auto values = constants(unit, exponent);
        auto fog = geometry<SceneSkyCapture>(values);
        fog.pixel_shader_hash = 0x871053C761F556B8ull;
        fog.native_depth = true;
        fog.depth_control = 0x70;
        fog.color_control = 0xc;
        fog.blend_control = 0x07060706;
        fog.pixel_constants[0] = bits({.4f, 0, 0, 0});
        fog.pixel_constants[152] = bits({0, 0, -1, 2});
        fog.pixel_constants[153] = bits({0, 3, 1.f / 32, 1.f / 32});
        fog.pixel_constants[255] = bits({0, .375f, 0, 0});
        const auto fog_packet = adapt_scene_sky_capture(fog, shader(), shader());

        auto color = geometry<SceneColorCapture>(values);
        color.pixel_shader_hash = 0x12F19B8755C3166Eull;
        color.pixel_constant255 = bits({.375f, 0, 0, 0});
        color.depth_control = 0x700736;
        color.color_control = 0x87000004;
        color.mode_control = 4;
        color.blend_control = 0x00010001;
        color.clip_control = 0x80000;
        color.vte_control = 0x43f;
        color.raster_control = 0x218000;
        const auto color_packet = adapt_scene_color_capture(color, shader(), shader());

        bool fog_ok = fog_packet.stride == 48 && fog_packet.vertices.size() == 3 * 48;
        bool color_ok = color_packet.stride == 32 && color_packet.vertices.size() == 3 * 32;
        if (fog_ok && color_ok) for (size_t vertex = 0; vertex < positions.size(); ++vertex) {
            const auto reference = expected(positions[vertex], values);
            for (size_t lane = 0; lane < 4; ++lane) {
                fog_ok &= close(word(fog_packet, vertex, 4 + lane), reference[0][lane]);
                fog_ok &= close(word(fog_packet, vertex, 8 + lane), reference[1][lane]);
                color_ok &= close(word(color_packet, vertex, 4 + lane),
                                  reference[0][lane] + .375 * reference[1][lane]);
            }
        }
        cases += 2;
        failed += !fog_ok;
        failed += !color_ok;
        std::cout << "D29F constants: c254.x=" << unit << " c254.z=" << exponent
                  << " fog=" << fog_ok << " color=" << color_ok << '\n';
    }
    std::cout << "native D29F constant cases=" << cases << " failed=" << failed << '\n';
    return failed ? 1 : 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
