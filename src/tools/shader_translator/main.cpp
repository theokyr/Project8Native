// Thin authored adapter over the separately supplied BSD-licensed ReXGlue /
// Xenia translator. No guest shader instructions or translated bodies live here.
#include <bit>
#include <charconv>
#include <cstring>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <fcntl.h>
#include <iostream>
#include <iterator>
#include <optional>
#include <set>
#include <tuple>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <unistd.h>

#define XXH_INLINE_ALL
#include <xxhash.h>
#include <nlohmann/json.hpp>
#include <rex/crypto/sha256.h>

#include "translator_sdk.h"

#include "pair_manifest.h"

#ifndef THP8_TRANSLATOR_SDK_IDENTITY
#error "Configure with an explicit SDK source/build identity"
#endif

namespace {
using thp8sdk::Shader;
using thp8sdk::SpirvShader;
using thp8sdk::SpirvShaderTranslator;
using thp8sdk::SpirvTranslationProfile;
using Json = nlohmann::json;

struct DeviceProfile {
  SpirvTranslationProfile value;
  SpirvShaderTranslator::Features features{false};
  std::string canonical, sha256, target_env;
};

template <typename T> T ProfileValue(const Json& object, const char* key) {
  const auto& value = object.at(key);
  if constexpr (std::is_same_v<T, bool>) {
    if (!value.is_boolean()) throw std::runtime_error("profile boolean required");
  } else {
    if (!value.is_number_unsigned() || value.get<uint64_t>() > UINT32_MAX)
      throw std::runtime_error("profile uint32 required");
  }
  return value.get<T>();
}

DeviceProfile LoadProfile(const std::string& filename) {
  DeviceProfile result;
  std::ifstream stream(filename, std::ios::binary);
  if (!stream) throw std::runtime_error("cannot read profile");
  std::vector<char> bytes(65537);
  stream.read(bytes.data(), bytes.size());
  if (stream.bad() || stream.gcount() == 0 || stream.gcount() > 65536)
    throw std::runtime_error("profile size invalid");
  result.canonical.assign(bytes.data(), size_t(stream.gcount()));
  std::vector<std::set<std::string>> keys;
  auto callback = [&keys](int depth, Json::parse_event_t event, Json& parsed) {
    if (depth > 32) throw std::runtime_error("profile nesting exceeds limit");
    if (event == Json::parse_event_t::object_start) keys.emplace_back();
    if (event == Json::parse_event_t::key &&
        (keys.empty() || !keys.back().insert(parsed.get<std::string>()).second))
      throw std::runtime_error("duplicate profile JSON field");
    if (event == Json::parse_event_t::object_end) keys.pop_back();
    return true;
  };
  const auto json = Json::parse(result.canonical, callback);
  const auto& features = json.at("features");
#define FEATURE(type, name) result.features.name = ProfileValue<type>(features, #name)
  FEATURE(uint32_t, spirv_version); FEATURE(uint32_t, max_storage_buffer_range);
  FEATURE(bool, full_draw_index_uint32); FEATURE(bool, vertex_pipeline_stores_and_atomics);
  FEATURE(bool, fragment_stores_and_atomics); FEATURE(bool, clip_distance);
  FEATURE(bool, cull_distance); FEATURE(bool, image_view_format_swizzle);
  FEATURE(bool, signed_zero_inf_nan_preserve_float32); FEATURE(bool, denorm_flush_to_zero_float32);
  FEATURE(bool, rounding_mode_rte_float32); FEATURE(bool, fragment_shader_sample_interlock);
  FEATURE(bool, demote_to_helper_invocation); FEATURE(bool, sample_rate_shading);
#undef FEATURE
  SpirvTranslationProfile::Renderer renderer;
  const auto& render = json.at("renderer");
#define RENDER(type, name) renderer.name = ProfileValue<type>(render, #name)
  RENDER(bool, native_2x_msaa_with_attachments); RENDER(bool, native_2x_msaa_no_attachments);
  RENDER(bool, edram_fragment_shader_interlock); RENDER(uint32_t, draw_resolution_scale_x);
  RENDER(uint32_t, draw_resolution_scale_y); RENDER(bool, constants_dynamic_offsets);
  RENDER(bool, constants_descriptor_write_merge); RENDER(uint32_t, guest_shader_vertex_stages);
#undef RENDER
  SpirvTranslationProfile::DeviceQualification device;
  const auto& enabled = json.at("enabled_device");
#define DEVICE(type, name) device.name = ProfileValue<type>(enabled, #name)
  DEVICE(uint32_t, api_version); DEVICE(bool, khr_spirv_1_4_enabled_or_promoted);
  DEVICE(bool, scalar_block_layout_enabled); DEVICE(bool, geometry_shader_enabled);
  DEVICE(bool, tessellation_shader_enabled); DEVICE(uint32_t, vendor_id);
  DEVICE(uint32_t, device_id); DEVICE(uint32_t, driver_version);
#undef DEVICE
  result.value = thp8sdk::gfx::CaptureSpirvTranslationProfile(result.features, renderer, device);
  std::string regenerated;
  if (!thp8sdk::gfx::SerializeSpirvTranslationProfileCanonicalJson(result.value, regenerated) ||
      regenerated != result.canonical)
    throw std::runtime_error("profile canonical bytes or complete SDK ABI mismatch");
  if (renderer.edram_fragment_shader_interlock)
    throw std::runtime_error("interlock renderer not supported by first profile cook path");
  if (!device.scalar_block_layout_enabled || VK_API_VERSION_VARIANT(device.api_version) != 0 ||
      VK_API_VERSION_MAJOR(device.api_version) != 1 ||
      VK_API_VERSION_MINOR(device.api_version) < 1)
    throw std::runtime_error("enabled Vulkan 1.1+ scalar block layout required");
  const uint32_t minor = VK_API_VERSION_MINOR(device.api_version);
  result.target_env = minor >= 3 ? "vulkan1.3" : minor >= 2 ? "vulkan1.2" : "vulkan1.1";
  if (minor == 1 && result.features.spirv_version == spv::Spv_1_4 &&
      device.khr_spirv_1_4_enabled_or_promoted) result.target_env = "vulkan1.1spv1.4";
  if ((minor == 1 && result.features.spirv_version > spv::Spv_1_3 &&
       result.target_env != "vulkan1.1spv1.4") ||
      (result.features.spirv_version >= spv::Spv_1_4 &&
       !device.khr_spirv_1_4_enabled_or_promoted))
    throw std::runtime_error("SPIR-V version exceeds enabled device environment");
  result.sha256 = rex::crypto::sha256(result.canonical);
  return result;
}

Json ProfileDescription(const DeviceProfile& profile) {
  return {{"schema", "thp8.shader-translator/v2"}, {"backend", "vulkan"},
          {"sdk_identity", THP8_TRANSLATOR_SDK_IDENTITY},
          {"profile_canonical", profile.canonical}, {"profile_sha256", profile.sha256},
          {"target_env", profile.target_env}, {"required_features", {"scalarBlockLayout"}},
          {"supported_stages", {"vertex", "pixel"}},
          {"scope", "ordinary_vertex_fragment_no_memexport_no_interlock"}};
}

void ValidateImportMetadata(const SpirvShader& shader) {
  const auto& textures = shader.GetTextureBindingsAfterTranslation();
  const auto& samplers = shader.GetSamplerBindingsAfterTranslation();
  if (!thp8sdk::BindingsReady(shader) || textures.size() > 256 || samplers.size() > 1024)
    throw std::runtime_error("translation binding publication or import limits invalid");
  std::set<std::tuple<uint32_t, uint32_t, uint32_t>> texture_keys;
  uint32_t mask = 0;
  for (const auto& binding : textures) {
    const uint32_t fetch = binding.fetch_constant, dimension = uint32_t(binding.dimension);
    const uint32_t sign = binding.is_signed;
    if (fetch > 31 || dimension > 3 || sign > 1 ||
        !texture_keys.emplace(fetch, dimension, sign).second)
      throw std::runtime_error("invalid or duplicate ordered texture metadata");
    mask |= uint32_t(1) << fetch;
  }
  if (mask != shader.GetUsedTextureMaskAfterTranslation())
    throw std::runtime_error("used texture mask does not match imported bindings");
  std::set<std::tuple<uint32_t, uint32_t, uint32_t, uint32_t, uint32_t>> sampler_keys;
  for (const auto& binding : samplers) {
    const uint32_t fetch = binding.fetch_constant, mag = uint32_t(binding.mag_filter);
    const uint32_t min = uint32_t(binding.min_filter), mip = uint32_t(binding.mip_filter);
    const uint32_t aniso = uint32_t(binding.aniso_filter);
    if (fetch > 31 || mag > 3 || mag == 2 || min > 3 || min == 2 || mip > 3 ||
        aniso > 7 || aniso == 6 || !(mask & (uint32_t(1) << fetch)) ||
        !sampler_keys.emplace(fetch, mag, min, mip, aniso).second)
      throw std::runtime_error("invalid or duplicate ordered sampler metadata");
  }
}

constexpr std::string_view kProfile =
    "vulkan1.2-spv1.0-scalar-block-layout-translator-features-none-shared128m-scale1-native2x0-interlock0";

// ---------------------------------------------------------------------------
// Pair mode: translate a draw's guest vertex and pixel microcode together and
// describe the ABI the runtime packet has to satisfy.
// ---------------------------------------------------------------------------

// The guest program as both spellings the pipeline uses: host-order dwords for
// the analyzer, guest storage bytes for the identity the scene table keys on.
struct Ucode {
  std::vector<uint32_t> words;
  std::vector<uint8_t> guest;
  uint64_t hash = 0;
  std::string hash_string;
  std::string sha256;
};

Ucode LoadUcode(const std::string& filename, bool guest_file_order) {
  std::ifstream stream(filename, std::ios::binary | std::ios::ate);
  if (!stream) throw std::runtime_error("cannot read " + filename);
  const auto size = stream.tellg();
  if (size < 12 || size > 4 * 1024 * 1024 || size % 4)
    throw std::runtime_error("ucode must be 12..4194304 bytes and dword aligned");
  std::vector<uint8_t> bytes(static_cast<size_t>(size));
  stream.seekg(0);
  if (!stream.read(reinterpret_cast<char*>(bytes.data()), size)) throw std::runtime_error("short input read");
  Ucode ucode;
  ucode.words.resize(bytes.size() / 4);
  ucode.guest.resize(bytes.size());
  for (size_t i = 0; i < ucode.words.size(); ++i) {
    const uint8_t* p = bytes.data() + i * 4;
    if (guest_file_order) {
      // Guest storage: big-endian per dword.
      ucode.guest[i * 4 + 0] = p[0];
      ucode.guest[i * 4 + 1] = p[1];
      ucode.guest[i * 4 + 2] = p[2];
      ucode.guest[i * 4 + 3] = p[3];
      ucode.words[i] = uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | uint32_t(p[3]);
    } else {
      // Host-order dwords (Shader::DumpUcode words written little-endian).
      ucode.words[i] = uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
      ucode.guest[i * 4 + 0] = uint8_t(ucode.words[i] >> 24);
      ucode.guest[i * 4 + 1] = uint8_t(ucode.words[i] >> 16);
      ucode.guest[i * 4 + 2] = uint8_t(ucode.words[i] >> 8);
      ucode.guest[i * 4 + 3] = uint8_t(ucode.words[i]);
    }
  }
  ucode.hash = XXH3_64bits(ucode.guest.data(), ucode.guest.size());
  {
    char buffer[20];
    std::snprintf(buffer, sizeof buffer, "%016llx", static_cast<unsigned long long>(ucode.hash));
    ucode.hash_string = buffer;
  }
  ucode.sha256 = rex::crypto::sha256(std::string_view(reinterpret_cast<const char*>(ucode.guest.data()), ucode.guest.size()));
  return ucode;
}

std::string Hex64(uint64_t value) {
  char buffer[20];
  std::snprintf(buffer, sizeof buffer, "%016llx", static_cast<unsigned long long>(value));
  return buffer;
}

Json DescriptorJson(const thp8::translator_abi::DescriptorVar& descriptor) {
  return {{"id", descriptor.id}, {"set", descriptor.set}, {"binding", descriptor.binding},
          {"storage_class", descriptor.storage_class}, {"kind", descriptor.kind}, {"name", descriptor.name}};
}

Json BitsJson(const Shader::ConstantRegisterMap& map) {
  std::vector<uint64_t> floats;
  for (uint32_t i = 0; i < 256 / 64; ++i) floats.push_back(map.float_bitmap[i]);
  std::vector<uint32_t> bools, fetch;
  for (uint32_t i = 0; i < 256 / 32; ++i) bools.push_back(map.bool_bitmap[i]);
  for (uint32_t i = 0; i < 96 / 32; ++i) fetch.push_back(map.vertex_fetch_bitmap[i]);
  return {{"float_bitmap", floats}, {"float_count", map.float_count},
          {"float_dynamic_addressing", map.float_dynamic_addressing},
          {"loop_bitmap", map.loop_bitmap}, {"bool_bitmap", bools},
          {"vertex_fetch_bitmap", fetch}};
}

Json StageJson(const Shader& shader, const Ucode& ucode, const std::vector<uint32_t>& spirv,
               uint64_t modification, bool vertex) {
  const auto info = thp8::translator_abi::Inspect(spirv);
  Json descriptors = Json::array();
  for (const auto& descriptor : info.descriptors) descriptors.push_back(DescriptorJson(descriptor));
  Json bindings = Json::array();
  if (vertex) {
    for (const auto& binding : thp8sdk::VertexBindings(shader)) {
      Json attributes = Json::array();
      for (const auto& attribute : binding.attributes) {
        const auto& a = attribute.fetch_instr.attributes;
        attributes.push_back({{"offset_dwords", a.offset}, {"data_format", uint32_t(a.data_format)},
                              {"stride_dwords", a.stride}, {"exp_adjust", a.exp_adjust},
                              {"is_signed", a.is_signed}, {"is_integer", a.is_integer},
                              {"is_index_rounded", a.is_index_rounded}});
      }
      bindings.push_back({{"fetch_constant", binding.fetch_constant},
                          {"stride_words", binding.stride_words},
                          {"attributes", attributes}});
    }
  }
  const auto& constants = thp8sdk::ConstantRegisterMap(shader);
  Json json = {{"ucode_sha256", ucode.sha256}, {"ucode_hash", Hex64(ucode.hash)},
               {"dwords", ucode.words.size()}, {"modification", Hex64(modification)},
               {"spirv_sha256", rex::crypto::sha256(std::string_view(reinterpret_cast<const char*>(spirv.data()), spirv.size() * 4))},
               {"spirv_bytes", spirv.size() * 4},
               {"constant_register_map", BitsJson(constants)},
               {"writes_interpolators", thp8sdk::WritesInterpolators(shader)},
               {"writes_color_targets", thp8sdk::WritesColorTargets(shader)},
               {"writes_depth", thp8sdk::WritesDepth(shader)},
               {"kills_pixels", thp8sdk::KillsPixels(shader)},
               {"uses_dynamic_register_addressing", thp8sdk::UsesRegisterDynamicAddressing(shader)},
               {"register_static_address_bound", thp8sdk::RegisterStaticAddressBound(shader)},
               {"has_vertex_index", info.has_vertex_index},
               {"has_frag_coord", info.has_frag_coord},
               {"has_front_facing", info.has_front_facing},
               {"writes_position", info.writes_position},
               {"writes_frag_depth", info.writes_depth},
               {"input_locations", info.input_locations}, {"output_locations", info.output_locations},
               {"descriptors", descriptors}};
  if (vertex) json["vertex_bindings"] = bindings;
  return json;
}

std::string JsonString(std::string_view input) {
  constexpr char hex[] = "0123456789abcdef";
  std::string out = "\"";
  for (const unsigned char c : input) {
    if (c == '\\' || c == '"') { out += '\\'; out += char(c); }
    else if (c < 32) {
      out += "\\u00"; out += hex[c >> 4]; out += hex[c & 15];
    } else out += char(c);
  }
  return out + '"';
}

void Describe() {
  const std::string abi = "rexglue-spirv-mod" +
      std::to_string(SpirvShaderTranslator::Modification::kVersion) +
      "-system-" + std::to_string(sizeof(SpirvShaderTranslator::SystemConstants));
  std::cout << "{\"schema\":\"thp8.shader-translator/v1\",\"backend\":\"vulkan\","
               "\"abi\":" << JsonString(abi) << ",\"sdk_identity\":"
            << JsonString(THP8_TRANSLATOR_SDK_IDENTITY) << ",\"profile\":"
            << JsonString(kProfile)
            << ",\"target_env\":\"vulkan1.2\",\"required_features\":[\"scalarBlockLayout\"]}\n";
}

uint64_t ParseModification(std::string_view text) {
  if (text.size() != 16) throw std::runtime_error("modification must be exactly 16 hex digits");
  uint64_t value = 0;
  const auto result = std::from_chars(text.data(), text.data() + text.size(), value, 16);
  if (result.ec != std::errc{} || result.ptr != text.data() + text.size())
    throw std::runtime_error("invalid hexadecimal modification");
  return value;
}

void CheckModification(uint64_t value, bool vertex, const DeviceProfile* profile = nullptr) {
  static_assert(SpirvShaderTranslator::Modification::kVersion == 12,
                "Review modification masks when the SDK ABI changes");
  const SpirvShaderTranslator::Modification modification(value);
  if (profile && vertex) {
    if ((value >> 32) || modification.vertex.dynamic_addressable_register_count > 128 ||
        modification.vertex.user_clip_plane_count > 6 ||
        (modification.GetVertexClipDistanceCount() && !profile->features.clip_distance) ||
        (modification.GetVertexCullDistanceCount() && !profile->features.cull_distance))
      throw std::runtime_error("vertex modification unsupported by enabled profile");
    return;
  }
  if (vertex) {
    // This offline profile has no tessellation, user clip/cull or atomics.
    // Do not silently lower a requested live-device variant to another ABI.
    if ((value >> 32) || modification.vertex.user_clip_plane_count ||
        modification.vertex.user_clip_plane_cull || modification.vertex.vertex_kill_and ||
        modification.vertex.dynamic_addressable_register_count > 128)
      throw std::runtime_error("vertex modification unsupported by portable profile");
  } else {
    if ((value >> 49) || modification.pixel.dynamic_addressable_register_count > 128 ||
        static_cast<uint32_t>(modification.pixel.depth_stencil_mode) > 3)
      throw std::runtime_error("pixel modification invalid for translator ABI");
  }
}

// The offline profile the renderer's own artifacts are built for: no optional
// translator features, no resolution scaling, no interlock, single-sample
// semantics. Used when pair mode is run without a captured device profile; the
// manifest records the canonical profile digest all the same.
DeviceProfile DefaultProfile() {
  DeviceProfile profile;
  profile.features = SpirvShaderTranslator::Features(false);
  // One shared-memory storage buffer, not the emulated plugin's four 128 MB
  // slices: the native packet binds the one guest range the draw's vertex
  // fetches address, and a single binding keeps the shader's addressing free of
  // a buffer index the packet would have to reproduce.
  profile.features.max_storage_buffer_range = 512u * 1024u * 1024u;
  SpirvTranslationProfile::Renderer renderer;
  SpirvTranslationProfile::DeviceQualification device;
  device.api_version = VK_API_VERSION_1_2;
  device.scalar_block_layout_enabled = true;
  device.khr_spirv_1_4_enabled_or_promoted = true;
  profile.value = thp8sdk::gfx::CaptureSpirvTranslationProfile(profile.features, renderer, device);
  std::string canonical;
  if (!thp8sdk::gfx::SerializeSpirvTranslationProfileCanonicalJson(profile.value, canonical))
    throw std::runtime_error("cannot serialize the default translation profile");
  profile.canonical = canonical;
  profile.sha256 = rex::crypto::sha256(canonical);
  profile.target_env = "vulkan1.2";
  return profile;
}

struct StageResult {
  Ucode ucode;
  uint64_t modification = 0;
  std::vector<uint32_t> spirv;
  Json json;
  std::vector<thp8::translator_abi::TextureBinding> textures;
  std::vector<thp8::translator_abi::SamplerBinding> samplers;
  uint32_t used_texture_mask = 0;
};

StageResult TranslateStage(const Ucode& ucode, bool vertex, uint32_t interpolator_mask,
                           const DeviceProfile& profile, uint32_t param_gen_pos = UINT32_MAX) {
  static_assert(std::endian::native == std::endian::little,
                "This translation profile is explicitly little-endian");
  SpirvShader shader(vertex ? thp8sdk::xenos::ShaderType::kVertex : thp8sdk::xenos::ShaderType::kPixel,
                     ucode.hash, ucode.words.data(), ucode.words.size(), std::endian::native);
  thp8sdk::StringBuffer disassembly;
  thp8sdk::AnalyzeUcode(shader, disassembly);
  if (!thp8sdk::IsUcodeAnalyzed(shader)) throw std::runtime_error("ucode analysis failed");
  if (!vertex && thp8sdk::MemExportEMWritten(shader))
    throw std::runtime_error("pixel shader memexport is unsupported by the portable profile");
  const auto& renderer = profile.value.renderer;
  SpirvShaderTranslator translator(profile.features, renderer.native_2x_msaa_with_attachments,
      renderer.native_2x_msaa_no_attachments, renderer.edram_fragment_shader_interlock,
      renderer.draw_resolution_scale_x, renderer.draw_resolution_scale_y);
  // The native renderer draws the title's scene at the host's output size, a non-integer multiple of the guest's target (1920/1040), so the
  // pixel position a program reads (ps_param_gen) is scaled at run time from the system constants (the fork's option; see the ABI's
  // param_gen_scale fields). Without it a screen-space fetch - the fog's depth lookup - read 1.85x past its texture and the fog covered the frame.
  translator.SetParamGenScaleFromSystemConstants(!renderer.edram_fragment_shader_interlock);
  const uint32_t dynamic_registers = shader.GetDynamicAddressableRegisterCount(0);
  SpirvShaderTranslator::Modification modification(
      vertex ? translator.GetDefaultVertexShaderModification(dynamic_registers)
             : translator.GetDefaultPixelShaderModification(dynamic_registers));
  modification.vertex.interpolator_mask = interpolator_mask;
  modification.pixel.interpolator_mask = interpolator_mask;
  if (!vertex && param_gen_pos != UINT32_MAX) {
    modification.pixel.param_gen_enable = 1;
    modification.pixel.param_gen_interpolator = param_gen_pos;
  }
  CheckModification(modification.value, vertex, &profile);
  auto* translation = shader.GetOrCreateTranslation(modification.value);
  if (!translation || !translator.TranslateAnalyzedShader(*translation) || !thp8sdk::IsValid(*translation) ||
      thp8sdk::HasErrors(*translation))
    throw std::runtime_error(std::string("SDK shader translation failed: ") + (vertex ? "vertex" : "pixel"));
  const auto& bytes = thp8sdk::TranslatedBinary(*translation);
  if (bytes.size() < 20 || bytes.size() % 4 || bytes[0] != 3 || bytes[1] != 2 || bytes[2] != 35 || bytes[3] != 7)
    throw std::runtime_error("translator did not return a SPIR-V module");
  StageResult result;
  result.ucode = ucode;
  result.modification = modification.value;
  result.spirv.resize(bytes.size() / 4);
  std::memcpy(result.spirv.data(), bytes.data(), bytes.size());
  for (const auto& binding : shader.GetTextureBindingsAfterTranslation())
    result.textures.push_back({uint32_t(binding.fetch_constant), uint32_t(binding.dimension),
                               uint32_t(binding.is_signed)});
  for (const auto& binding : shader.GetSamplerBindingsAfterTranslation())
    result.samplers.push_back({uint32_t(binding.fetch_constant), uint32_t(binding.mag_filter),
                               uint32_t(binding.min_filter), uint32_t(binding.mip_filter),
                               uint32_t(binding.aniso_filter)});
  result.used_texture_mask = shader.GetUsedTextureMaskAfterTranslation();
  result.json = StageJson(shader, ucode, result.spirv, result.modification, vertex);
  return result;
}

void WriteExclusive(const std::string& filename, const void* data, size_t size) {
  const int descriptor = ::open(filename.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
  if (descriptor < 0) throw std::runtime_error("cannot create output file " + filename);
  FILE* file = ::fdopen(descriptor, "wb");
  if (!file) {
    ::close(descriptor);
    throw std::runtime_error("cannot open output stream; partial output may remain");
  }
  const bool wrote = std::fwrite(data, 1, size, file) == size;
  const bool closed = std::fclose(file) == 0;
  if (!wrote || !closed) throw std::runtime_error("failed writing output; partial output may remain");
}

// The packet's texture slots: the unique fetch constants a stage samples, in
// the translator's binding order, each satisfied at `fetch * 2` with its
// sampler at `fetch * 2 + 1`. The signed/unsigned and 2D/3D variants the
// translator declares are aliases of one guest texture (see RemapStage).
Json TexturesJson(const StageResult& stage) {
  Json textures = Json::array();
  std::vector<uint32_t> seen;
  for (const auto& texture : stage.textures) {
    if (std::find(seen.begin(), seen.end(), texture.fetch_constant) != seen.end()) continue;
    seen.push_back(texture.fetch_constant);
    textures.push_back({{"slot", seen.size() - 1},
                        {"fetch_constant", texture.fetch_constant},
                        {"dimension", texture.dimension},
                        {"binding", texture.fetch_constant * 2},
                        {"sampler_binding", texture.fetch_constant * 2 + 1},
                        {"translator_bindings", Json::array()}});
    for (size_t i = 0; i < stage.textures.size(); ++i) {
      if (stage.textures[i].fetch_constant != texture.fetch_constant) continue;
      textures.back()["translator_bindings"].push_back(
          {{"binding", i}, {"is_signed", stage.textures[i].is_signed}});
    }
  }
  return textures;
}

Json SamplersJson(const StageResult& stage) {
  Json samplers = Json::array();
  std::vector<uint32_t> seen;
  for (size_t i = 0; i < stage.samplers.size(); ++i) {
    const auto& sampler = stage.samplers[i];
    if (std::find(seen.begin(), seen.end(), sampler.fetch_constant) != seen.end()) continue;
    seen.push_back(sampler.fetch_constant);
    samplers.push_back({{"fetch_constant", sampler.fetch_constant},
                        {"mag_filter", sampler.mag_filter},
                        {"min_filter", sampler.min_filter},
                        {"mip_filter", sampler.mip_filter},
                        {"aniso_filter", sampler.aniso_filter},
                        {"binding", sampler.fetch_constant * 2 + 1},
                        {"translator_binding", stage.textures.size() + i}});
  }
  return samplers;
}

Json RawTextureBindingsJson(const StageResult& stage) {
  Json textures = Json::array();
  for (size_t i = 0; i < stage.textures.size(); ++i) {
    textures.push_back({{"translator_binding", i},
                        {"fetch_constant", stage.textures[i].fetch_constant},
                        {"dimension", stage.textures[i].dimension},
                        {"is_signed", stage.textures[i].is_signed}});
  }
  return textures;
}

// Reads the two stages of a pair, translates them, optionally rewrites the
// descriptor decorations into the native single-set ABI, and writes the two
// SPIR-V modules plus the manifest that is the packet's contract.
// A depth-only draw (no pixel object: the title's shadow casters) has no pixel program; its pair is the vertex program and this module, a
// fragment stage that writes nothing - the pass keeps depth and the colour targets are not written (`--pixel none`).
constexpr uint32_t kNullPixelModule[] = {
    0x07230203u, 0x00010500u, 0x00070000u, 0x00000005u, 0x00000000u, 0x00020011u, 0x00000001u, 0x0003000Eu, 0x00000000u, 0x00000001u,
    0x0005000Fu, 0x00000004u, 0x00000001u, 0x6E69616Du, 0x00000000u, 0x00030010u, 0x00000001u, 0x00000007u, 0x00020013u, 0x00000002u,
    0x00030021u, 0x00000003u, 0x00000002u, 0x00050036u, 0x00000002u, 0x00000001u, 0x00000000u, 0x00000003u, 0x000200F8u, 0x00000004u,
    0x000100FDu, 0x00010038u};

StageResult NullPixelStage() {
  StageResult stage;
  stage.ucode.hash = 0;
  stage.ucode.hash_string = "0000000000000000";
  stage.spirv.assign(std::begin(kNullPixelModule), std::end(kNullPixelModule));
  stage.json = {{"descriptors", Json::array()},
                {"null_pixel", true},
                {"spirv_sha256", rex::crypto::sha256(std::string_view(reinterpret_cast<const char*>(stage.spirv.data()), stage.spirv.size() * 4))},
                {"spirv_bytes", stage.spirv.size() * 4},
                {"constant_register_map",
                 {{"float_bitmap", std::vector<uint64_t>(4, 0)}, {"float_count", 0}, {"float_dynamic_addressing", false},
                  {"loop_bitmap", 0u}, {"bool_bitmap", std::vector<uint32_t>(8, 0)}, {"vertex_fetch_bitmap", std::vector<uint32_t>(3, 0)}}}};
  return stage;
}

// What one pair translates to, in memory: the three files the runtime reads (and the human manifest the oracle compares).
struct PairArtifacts {
  std::string vertex_spv, pixel_spv, manifest_text, abi_text;
  Json manifest;
};

// Ucode from host-order dwords already in memory (no file): the generated corpus of thps_p8_translate. The identity is the same
// XXH3-64 of the big-endian words the dump loader computes.
Ucode UcodeFromWords(const std::vector<uint32_t>& words) {
  Ucode ucode;
  ucode.words = words;
  ucode.guest.resize(words.size() * 4);
  for (size_t i = 0; i < words.size(); ++i) {
    ucode.guest[i * 4 + 0] = uint8_t(words[i] >> 24);
    ucode.guest[i * 4 + 1] = uint8_t(words[i] >> 16);
    ucode.guest[i * 4 + 2] = uint8_t(words[i] >> 8);
    ucode.guest[i * 4 + 3] = uint8_t(words[i]);
  }
  ucode.hash = XXH3_64bits(ucode.guest.data(), ucode.guest.size());
  ucode.hash_string = Hex64(ucode.hash);
  ucode.sha256 = rex::crypto::sha256(std::string_view(reinterpret_cast<const char*>(ucode.guest.data()), ucode.guest.size()));
  return ucode;
}

PairArtifacts BuildPair(const Ucode& vertex_ucode, const Ucode& pixel_ucode, bool null_pixel, bool native_abi,
                        const DeviceProfile& profile, uint32_t pixel_param_gen) {
  // The pixel shader's interpolator inputs are what both stages are translated
  // against; without the guest's SQ registers the conservative static bound is
  // the analysis's own answer, exactly as the emulated plugin would compute it
  // for a draw whose program control word names no extra registers.
  std::optional<SpirvShader> pixel_shader;
  if (!null_pixel) {
    pixel_shader.emplace(thp8sdk::xenos::ShaderType::kPixel, pixel_ucode.hash, pixel_ucode.words.data(), pixel_ucode.words.size(),
                         std::endian::native);
    thp8sdk::StringBuffer pixel_disassembly;
    thp8sdk::AnalyzeUcode(*pixel_shader, pixel_disassembly);
    if (!thp8sdk::IsUcodeAnalyzed(*pixel_shader)) throw std::runtime_error("pixel ucode analysis failed");
  }
  // The guest's ps_param_gen (SQ_PROGRAM_CNTL.param_gen, SQ_CONTEXT_MISC.param_gen_pos) is not in the microcode; --pixel-param-gen supplies it
  // from the emulated dumps' modification (0000050000030003: the fog, position into r2). Without it the fog read r2 as an interpolator.
  thp8sdk::reg::SQ_PROGRAM_CNTL program_cntl{};
  thp8sdk::reg::SQ_CONTEXT_MISC context_misc{};
  if (pixel_param_gen != UINT32_MAX) {
    program_cntl.param_gen = 1;
    context_misc.param_gen_pos = pixel_param_gen;
  }
  uint32_t param_gen_pos = UINT32_MAX;
  // The SDK's draw path (vulkan command_processor IssueDraw): the interpolators a pair passes are those the vertex program writes AND the
  // pixel program reads. The pixel side alone was 0xFFFF for the ground pixel shaders, so a ground pair whose vertex program writes 0..10
  // (0x7FF, the emulated dumps' modification for 7F96BB3455D28F5F) read r11..r15 as undefined varyings: a floor white on one run and
  // black on the next (run hps1, houses restart 06). Registers outside the mask start at zero in the pixel program, as on the SDK.
  SpirvShader vertex_shader(thp8sdk::xenos::ShaderType::kVertex, vertex_ucode.hash, vertex_ucode.words.data(),
                            vertex_ucode.words.size(), std::endian::native);
  thp8sdk::StringBuffer vertex_disassembly;
  thp8sdk::AnalyzeUcode(vertex_shader, vertex_disassembly);
  if (!thp8sdk::IsUcodeAnalyzed(vertex_shader)) throw std::runtime_error("vertex ucode analysis failed");
  // No pixel program reads anything, so the vertex program passes no interpolators (as the SDK's draw path does for a null pixel object).
  const uint32_t interpolator_mask =
      null_pixel ? 0u : thp8sdk::WritesInterpolators(vertex_shader) & pixel_shader->GetInterpolatorInputMask(program_cntl, context_misc, param_gen_pos);
  if (!null_pixel && pixel_param_gen != UINT32_MAX && param_gen_pos != pixel_param_gen)
    throw std::runtime_error("pixel param_gen register is past the shader's interpolators");
  auto vertex = TranslateStage(vertex_ucode, true, interpolator_mask, profile);
  auto pixel = null_pixel ? NullPixelStage() : TranslateStage(pixel_ucode, false, interpolator_mask, profile, param_gen_pos);

  Json abi = {{"mode", native_abi ? "native_single_set" : "translator"},
              {"guest_stream_binding", thp8::translator_abi::kBindingGuestVertexMemory},
              {"system_constants_binding", thp8::translator_abi::kBindingSystemConstants},
              {"float_constants_bindings", {thp8::translator_abi::kBindingFloatConstantsVertex,
                                            thp8::translator_abi::kBindingFloatConstantsPixel}},
              {"bool_loop_constants_binding", thp8::translator_abi::kBindingBoolLoopConstants},
              {"fetch_constants_bindings", {thp8::translator_abi::kBindingFetchConstantsVertex,
                                            thp8::translator_abi::kBindingFetchConstantsPixel}}};
  if (native_abi) {
    for (auto* stage : {&vertex, &pixel}) {
      const bool is_vertex = stage == &vertex;
      if (!is_vertex && null_pixel) continue;   // the null module declares no descriptors
      auto remap = thp8::translator_abi::RemapStage(stage->spirv, is_vertex, stage->textures, stage->samplers);
      if (!remap.ok) throw std::runtime_error(std::string("native ABI remap failed: ") + remap.error);
      if (remap.descriptors.size() != stage->json["descriptors"].size())
        throw std::runtime_error("native ABI remap changed the descriptor count");
    }
    abi["mapped_texture_binding"] = "fetch * 2";
    abi["mapped_sampler_binding"] = "fetch * 2 + 1";
  }

  const Json manifest = {
      {"schema", "thp8.shader-pair-manifest/v1"},
      {"sdk_identity", THP8_TRANSLATOR_SDK_IDENTITY},
      {"profile", profile.sha256},
      {"target_env", profile.target_env},
      {"translator", {{"modification_version", SpirvShaderTranslator::Modification::kVersion},
                      {"system_constants_bytes", sizeof(SpirvShaderTranslator::SystemConstants)}}},
      {"vertex_stage_hash", Hex64(vertex.ucode.hash)},
      {"pixel_stage_hash", Hex64(pixel.ucode.hash)},
      {"interpolator_mask", interpolator_mask},
      {"pixel_param_gen_position", param_gen_pos == UINT32_MAX ? Json(nullptr) : Json(param_gen_pos)},
      {"vertex", vertex.json},
      {"pixel", pixel.json},
      {"textures", TexturesJson(pixel)},
      {"translator_texture_bindings", RawTextureBindingsJson(pixel)},
      {"samplers", SamplersJson(pixel)},
      {"vertex_textures", TexturesJson(vertex)},
      {"vertex_translator_texture_bindings", RawTextureBindingsJson(vertex)},
      {"used_texture_mask", pixel.used_texture_mask},
      {"abi", abi},
      {"packet", {{"form", "translated"},
                  {"cpu_clip", false},
                  {"ndc_tail", false},
                  {"guest_constants", true},
                  {"guest_vertex_streams", true},
                  {"position_export", "guest"},
                  {"note", "the vertex stage writes the guest's own clip position against the system "
                           "constants block; the packet carries no CPU position, no clip test and no NDC tail"}}}};

  // The compact ABI sidecar the renderer reads at run time. The JSON above is
  // the human record; this is the same contract in a form the native renderer
  // can parse without a JSON dependency, and it is strict (unknown or missing
  // lines are refused by the reader).
  std::string abi_text = "thp8-pair-abi 1\n";
  abi_text += "vertex_hash " + vertex.ucode.hash_string + "\n";
  abi_text += "pixel_hash " + pixel.ucode.hash_string + "\n";
  abi_text += "vertex_modification " + Hex64(vertex.modification) + "\n";
  abi_text += "pixel_modification " + Hex64(pixel.modification) + "\n";
  // Every number in the sidecar is decimal except the three identities (hashes
  // and modifications), which the reader parses as 16 hexadecimal digits.
  abi_text += "interpolator_mask " + std::to_string(interpolator_mask) + "\n";
  {
    auto unique_fetches = [](const StageResult& stage) {
      std::vector<uint32_t> seen;
      for (const auto& texture : stage.textures)
        if (std::find(seen.begin(), seen.end(), texture.fetch_constant) == seen.end())
          seen.push_back(texture.fetch_constant);
      return seen;
    };
    const auto pixel_fetches = unique_fetches(pixel);
    for (size_t slot = 0; slot < pixel_fetches.size(); ++slot) {
      const uint32_t fetch = pixel_fetches[slot];
      uint32_t dimension = 0;
      for (const auto& texture : pixel.textures)
        if (texture.fetch_constant == fetch) { dimension = texture.dimension; break; }
      abi_text += "texture " + std::to_string(slot) + " " + std::to_string(fetch) + " " +
                  std::to_string(dimension) + " " + std::to_string(fetch * 2) + " " +
                  std::to_string(fetch * 2 + 1) + "\n";
    }
    std::vector<uint32_t> sampler_fetches;
    for (const auto& sampler : pixel.samplers) {
      if (std::find(sampler_fetches.begin(), sampler_fetches.end(), sampler.fetch_constant) != sampler_fetches.end())
        continue;
      sampler_fetches.push_back(sampler.fetch_constant);
      abi_text += "sampler " + std::to_string(sampler.fetch_constant) + " " + std::to_string(sampler.mag_filter) +
                  " " + std::to_string(sampler.min_filter) + " " + std::to_string(sampler.mip_filter) + " " +
                  std::to_string(sampler.aniso_filter) + "\n";
    }
    for (const auto& binding : vertex.json["vertex_bindings"])
      abi_text += "vertex_fetch " + std::to_string(binding["fetch_constant"].get<uint32_t>()) + " " +
                  std::to_string(binding["stride_words"].get<uint32_t>()) + "\n";
    // The float constants are a *packed* array, not the register bank: the
    // translator indexes it through ConstantRegisterMap::GetPackedFloatConstantIndex,
    // so the packet must copy the used registers into that order. Naming the
    // mapping here is what lets it do so without reimplementing the analysis.
    for (const auto& [stage_name, stage] : {std::pair<const char*, const StageResult*>("vertex", &vertex),
                                           std::pair<const char*, const StageResult*>("pixel", &pixel)}) {
      const auto& map = stage->json["constant_register_map"];
      const auto bitmap = map["float_bitmap"];
      uint32_t packed = 0;
      for (uint32_t block = 0; block < bitmap.size(); ++block) {
        const uint64_t word = bitmap[block].get<uint64_t>();
        for (uint32_t bit = 0; bit < 64; ++bit) {
          if (!(word & (uint64_t(1) << bit))) continue;
          abi_text += std::string("float_register ") + stage_name + " " + std::to_string(packed++) + " " +
                      std::to_string(block * 64 + bit) + "\n";
        }
      }
      if (packed != map["float_count"].get<uint32_t>())
        throw std::runtime_error("float constant packing differs from the analysis count");
    }
    // Whether either stage reads bool or loop constants. The packet has no
    // capture of those banks, so a pair that reads them is not translatable
    // until it does; the count lets the renderer refuse instead of running the
    // program against zeros.
    auto popcount_json = [](const Json& array) {
      uint32_t bits = 0;
      for (const auto& word : array) bits += uint32_t(__builtin_popcount(word.get<uint32_t>()));
      return bits;
    };
    uint32_t bool_bits = 0, loop_bits = 0;
    for (const auto* stage : {&vertex, &pixel}) {
      bool_bits += popcount_json((*stage).json["constant_register_map"]["bool_bitmap"]);
      loop_bits += uint32_t(__builtin_popcount((*stage).json["constant_register_map"]["loop_bitmap"].get<uint32_t>()));
    }
    abi_text += "bool_bits " + std::to_string(bool_bits) + "\n";
    abi_text += "loop_bits " + std::to_string(loop_bits) + "\n";
    // The system constants block, by offset, so the renderer fills the SDK's
    // own std140 layout without compiling against the SDK. Offsets come from
    // `offsetof` on the struct the translator emitted against.
    abi_text += "system_constants " + std::to_string(sizeof(SpirvShaderTranslator::SystemConstants)) + "\n";
#define THP8_SYSTEM_FIELD(name) \
    abi_text += std::string("system_field ") + #name + " " + \
        std::to_string(offsetof(SpirvShaderTranslator::SystemConstants, name)) + " " + \
        std::to_string(sizeof(SpirvShaderTranslator::SystemConstants{}.name)) + "\n";
    THP8_SYSTEM_FIELD(flags)
    THP8_SYSTEM_FIELD(vertex_base_index)
    THP8_SYSTEM_FIELD(ndc_scale)
    THP8_SYSTEM_FIELD(ndc_offset)
    THP8_SYSTEM_FIELD(textures_resolution_scaled)
    THP8_SYSTEM_FIELD(texture_swizzled_signs)
    THP8_SYSTEM_FIELD(texture_swizzles)
    THP8_SYSTEM_FIELD(alpha_test_reference)
    THP8_SYSTEM_FIELD(alpha_to_mask)
    // Read by every translated program, so a packet that leaves them zero draws nothing: the vertex stage clamps each index into
    // [vertex_index_min, vertex_index_max] (zero collapses every vertex onto vertex 0), and the pixel stage multiplies each colour
    // output by color_exp_bias[rt] (zero makes it black and transparent).
    THP8_SYSTEM_FIELD(vertex_index_endian)
    THP8_SYSTEM_FIELD(vertex_index_min)
    THP8_SYSTEM_FIELD(vertex_index_max)
    THP8_SYSTEM_FIELD(color_exp_bias)
    // The runtime pixel-position scale (guest target / host output, x then y) the translator reads in place of the interlock-only
    // polygon-offset scales: see SetParamGenScaleFromSystemConstants.
    abi_text += std::string("system_field param_gen_scale_x ") +
        std::to_string(offsetof(SpirvShaderTranslator::SystemConstants, edram_poly_offset_front_scale)) + " 4\n";
    abi_text += std::string("system_field param_gen_scale_y ") +
        std::to_string(offsetof(SpirvShaderTranslator::SystemConstants, edram_poly_offset_back_scale)) + " 4\n";
#undef THP8_SYSTEM_FIELD
    {
      const std::pair<const char*, uint32_t> shifts[] = {
          {"xy_divided_by_w", THP8_SYSFLAG_SHIFT(XYDividedByW)},
          {"z_divided_by_w", THP8_SYSFLAG_SHIFT(ZDividedByW)},
          {"w_not_reciprocal", THP8_SYSFLAG_SHIFT(WNotReciprocal)},
          {"primitive_polygonal", THP8_SYSFLAG_SHIFT(PrimitivePolygonal)},
          {"primitive_line", THP8_SYSFLAG_SHIFT(PrimitiveLine)},
          {"msaa_samples", THP8_SYSFLAG_SHIFT_MsaaSamples},
          {"depth_float24", THP8_SYSFLAG_SHIFT(DepthFloat24)},
          {"alpha_pass_if_less", THP8_SYSFLAG_SHIFT(AlphaPassIfLess)},
          {"alpha_pass_if_equal", THP8_SYSFLAG_SHIFT(AlphaPassIfEqual)},
          {"alpha_pass_if_greater", THP8_SYSFLAG_SHIFT(AlphaPassIfGreater)}};
      for (const auto& [name, value] : shifts)
        abi_text += std::string("flag_shift ") + name + " " + std::to_string(value) + "\n";
    }
  }

  PairArtifacts out;
  out.vertex_spv.assign(reinterpret_cast<const char*>(vertex.spirv.data()), vertex.spirv.size() * 4);
  out.pixel_spv.assign(reinterpret_cast<const char*>(pixel.spirv.data()), pixel.spirv.size() * 4);
  out.manifest_text = manifest.dump(2) + "\n";
  out.abi_text = std::move(abi_text);
  out.manifest = manifest;
  return out;
}

int RunPair(const std::string& vertex_path, const std::string& pixel_path, const std::string& vertex_out,
            const std::string& pixel_out, const std::string& manifest_out, bool guest_file_order,
            bool native_abi, const DeviceProfile& profile, uint32_t pixel_param_gen) {
  const Ucode vertex_ucode = LoadUcode(vertex_path, guest_file_order);
  const bool null_pixel = pixel_path == "none";
  const Ucode pixel_ucode = null_pixel ? Ucode{} : LoadUcode(pixel_path, guest_file_order);
  const PairArtifacts pair = BuildPair(vertex_ucode, pixel_ucode, null_pixel, native_abi, profile, pixel_param_gen);
  std::string abi_path = manifest_out;
  if (abi_path.size() > 5 && abi_path.compare(abi_path.size() - 5, 5, ".json") == 0)
    abi_path.erase(abi_path.size() - 5);
  abi_path += ".abi";
  WriteExclusive(abi_path, pair.abi_text.data(), pair.abi_text.size());

  WriteExclusive(vertex_out, pair.vertex_spv.data(), pair.vertex_spv.size());
  WriteExclusive(pixel_out, pair.pixel_spv.data(), pair.pixel_spv.size());
  WriteExclusive(manifest_out, pair.manifest_text.data(), pair.manifest_text.size());
  std::cout << pair.manifest.dump() << '\n';
  return 0;
}

int Run(int argc, char** argv) {
  if (argc == 2 && std::string_view(argv[1]) == "--describe") { Describe(); return 0; }
  if (argc == 2 && std::string_view(argv[1]) == "--help") {
    std::cout << "--describe [--profile FILE] | --input FILE --output FILE --stage vertex|pixel --modification HEX64 [--profile FILE]\n"
                 "--disassemble --input FILE --output FILE --stage vertex|pixel (analyzed microcode text only)\n"
                 "--analyze-early-depth --input FILE --stage vertex|pixel --profile FILE (JSON only; no translation/output/modification)\n"
                 "--pair --profile FILE --vertex FILE --pixel FILE --vertex-output FILE --pixel-output FILE\n"
                 "       --manifest FILE [--guest-order] [--native-abi] [--pixel-param-gen N] (both stages, ABI manifest, native packet\n"
                 "       binding map; N: the guest's ps_param_gen register, when SQ_PROGRAM_CNTL.param_gen is set)\n"
                 "Input: little-endian host-order ucode dump; --guest-order instead reads guest storage bytes\n"
                 "(the .ucode.bin.<stage> dumps --dump_shaders writes). Outputs are exclusive new files.\n";
    return 0;
  }
  std::string input, output, stage, modification_text, profile_path;
  std::string vertex_input, pixel_input, vertex_output, pixel_output, manifest_output, param_gen_text;
  bool describe = false, analyze_early_depth = false, disassemble = false;
  bool pair = false, guest_order = false, native_abi = false;
  for (int i = 1; i < argc; ++i) {
    const std::string_view option(argv[i]);
    if (option == "--describe") {
      if (describe) throw std::runtime_error("duplicate describe option");
      describe = true; continue;
    }
    if (option == "--analyze-early-depth") {
      if (analyze_early_depth) throw std::runtime_error("duplicate analysis option");
      analyze_early_depth = true; continue;
    }
    if (option == "--disassemble") {
      if (disassemble) throw std::runtime_error("duplicate disassemble option");
      disassemble = true; continue;
    }
    if (option == "--pair") {
      if (pair) throw std::runtime_error("duplicate pair option");
      pair = true; continue;
    }
    if (option == "--guest-order") {
      if (guest_order) throw std::runtime_error("duplicate guest-order option");
      guest_order = true; continue;
    }
    if (option == "--native-abi") {
      if (native_abi) throw std::runtime_error("duplicate native-abi option");
      native_abi = true; continue;
    }
    if (i + 1 >= argc) throw std::runtime_error("missing option value");
    std::string* destination = nullptr;
    if (option == "--input") destination = &input;
    else if (option == "--output") destination = &output;
    else if (option == "--stage") destination = &stage;
    else if (option == "--modification") destination = &modification_text;
    else if (option == "--profile") destination = &profile_path;
    else if (option == "--vertex") destination = &vertex_input;
    else if (option == "--pixel") destination = &pixel_input;
    else if (option == "--vertex-output") destination = &vertex_output;
    else if (option == "--pixel-output") destination = &pixel_output;
    else if (option == "--manifest") destination = &manifest_output;
    else if (option == "--pixel-param-gen") destination = &param_gen_text;
    else throw std::runtime_error("unknown option");
    if (!destination->empty()) throw std::runtime_error("duplicate option");
    *destination = argv[++i];
    if (destination->empty()) throw std::runtime_error("empty option value");
  }
  DeviceProfile profile;
  if (pair) {
    if (describe || analyze_early_depth || disassemble || !input.empty() || !output.empty() || !stage.empty() ||
        !modification_text.empty() || vertex_input.empty() || pixel_input.empty() ||
        vertex_output.empty() || pixel_output.empty() || manifest_output.empty())
      throw std::runtime_error("pair mode needs both inputs, both outputs and the manifest");
    profile = profile_path.empty() ? DefaultProfile() : LoadProfile(profile_path);
    thp8sdk::InitQuietLogging();
    uint32_t pixel_param_gen = UINT32_MAX;
    if (!param_gen_text.empty()) {
      pixel_param_gen = static_cast<uint32_t>(std::stoul(param_gen_text));
      if (pixel_param_gen >= 16) throw std::runtime_error("pixel param_gen register must be 0..15");
    }
    return RunPair(vertex_input, pixel_input, vertex_output, pixel_output, manifest_output, guest_order,
                   native_abi, profile, pixel_param_gen);
  }
  if (guest_order || native_abi || !param_gen_text.empty())
    throw std::runtime_error("guest-order, native-abi and pixel-param-gen are pair-mode options");
  if (disassemble && (describe || analyze_early_depth || input.empty() || output.empty() ||
      !profile_path.empty() || !modification_text.empty() || (stage != "vertex" && stage != "pixel")))
    throw std::runtime_error("disassembly requires only input, output and valid stage");
  if (analyze_early_depth && (describe || profile_path.empty() || input.empty() ||
      !output.empty() || !modification_text.empty() || (stage != "vertex" && stage != "pixel")))
    throw std::runtime_error("analysis requires only input, valid stage and canonical profile");
  if (!profile_path.empty()) profile = LoadProfile(profile_path);
  if (describe) {
    if (!input.empty() || !output.empty() || !stage.empty() || !modification_text.empty())
      throw std::runtime_error("describe cannot be mixed with translation options");
    if (profile_path.empty()) Describe();
    else std::cout << ProfileDescription(profile).dump() << '\n';
    return 0;
  }
  if (!analyze_early_depth && !disassemble && (input.empty() || output.empty() || modification_text.empty() ||
      (stage != "vertex" && stage != "pixel")))
    throw std::runtime_error("all four options and a valid stage are required");
  const uint64_t modification = analyze_early_depth || disassemble ? 0 : ParseModification(modification_text);
  const bool vertex = stage == "vertex";
  if (!analyze_early_depth && !disassemble)
    CheckModification(modification, vertex, profile_path.empty() ? nullptr : &profile);
  static_assert(std::endian::native == std::endian::little,
                "This dump adapter profile is explicitly little-endian");
  std::ifstream stream(input, std::ios::binary | std::ios::ate);
  if (!stream) throw std::runtime_error("cannot read input");
  const auto size = stream.tellg();
  if (size < 12 || size > 4 * 1024 * 1024 || size % 4)
    throw std::runtime_error("ucode must be 12..4194304 bytes and dword aligned");
  std::vector<uint8_t> bytes(static_cast<size_t>(size));
  stream.seekg(0);
  if (!stream.read(reinterpret_cast<char*>(bytes.data()), size))
    throw std::runtime_error("short input read");
  std::vector<uint32_t> words(bytes.size() / 4);
  for (size_t i = 0; i < words.size(); ++i) {
    const auto* p = bytes.data() + i * 4;
    words[i] = uint32_t(p[0]) | (uint32_t(p[1]) << 8) |
               (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
  }
  thp8sdk::InitQuietLogging();
  SpirvShader shader(vertex ? thp8sdk::xenos::ShaderType::kVertex :
                             thp8sdk::xenos::ShaderType::kPixel,
                     XXH3_64bits(bytes.data(), bytes.size()), words.data(), words.size(),
                     std::endian::native);
  thp8sdk::StringBuffer disassembly;
  thp8sdk::AnalyzeUcode(shader, disassembly);
  if (!thp8sdk::IsUcodeAnalyzed(shader)) throw std::runtime_error("ucode analysis failed");
  if (disassemble) {
    const int descriptor = ::open(output.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (descriptor < 0) throw std::runtime_error("cannot create exclusive private output file");
    FILE* file = ::fdopen(descriptor, "wb");
    if (!file) { ::close(descriptor); throw std::runtime_error("cannot open disassembly output stream"); }
    const auto& text = thp8sdk::UcodeDisassembly(shader);
    const bool write_failed = fwrite(text.data(), 1, text.size(), file) != text.size();
    const bool close_failed = fclose(file) != 0;
    if (write_failed || close_failed)
      throw std::runtime_error("disassembly output write failed; partial output may remain");
    return 0;
  }
  if (analyze_early_depth) {
    // This is source analysis, not translation or a claim of cookability. The
    // SDK predicate deliberately returns false for kill/depth/memexport use.
    const Json analysis = {{"schema", "thp8.shader-early-depth-analysis/v1"},
      {"sdk_identity", THP8_TRANSLATOR_SDK_IDENTITY}, {"profile_sha256", profile.sha256},
      {"sha256", rex::crypto::sha256(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()))},
      {"stage", stage}, {"endian", "little"},
      {"implicit_early_z_write_allowed", thp8sdk::ImplicitEarlyZWriteAllowed(shader)},
      {"writes_color_target_0", thp8sdk::WritesColorTarget(shader, 0)}};
    std::cout << analysis.dump() << '\n';
    return 0;
  }
  if (thp8sdk::MemExportEMWritten(shader))
    throw std::runtime_error("memexport is unsupported by portable profile");
  const auto& renderer = profile.value.renderer;
  SpirvShaderTranslator translator(profile.features, renderer.native_2x_msaa_with_attachments,
      renderer.native_2x_msaa_no_attachments, renderer.edram_fragment_shader_interlock,
      renderer.draw_resolution_scale_x, renderer.draw_resolution_scale_y);
  auto* translation = shader.GetOrCreateTranslation(modification);
  if (!translation || !translator.TranslateAnalyzedShader(*translation) ||
      !thp8sdk::IsValid(*translation) || thp8sdk::HasErrors(*translation))
    throw std::runtime_error("SDK shader translation failed or reported errors");
  const auto& spirv = thp8sdk::TranslatedBinary(*translation);
  if (spirv.size() < 20 || spirv.size() % 4 || spirv[0] != 3 || spirv[1] != 2 ||
      spirv[2] != 35 || spirv[3] != 7)
    throw std::runtime_error("translator did not return a SPIR-V module");
  if (!profile_path.empty()) {
    if (spirv.size() > 16 * 1024 * 1024)
      throw std::runtime_error("translation exceeds module import limit");
    ValidateImportMetadata(shader);
  }
  // Refuse overwrite/symlink targets. The Python wrapper owns final promotion
  // only after independent spirv-val verification of this temporary output.
  const int descriptor = ::open(output.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  if (descriptor < 0) throw std::runtime_error("cannot create exclusive private output file");
  FILE* file = ::fdopen(descriptor, "wb");
  if (!file) {
    ::close(descriptor);
    // Never unlink by pathname: an independently mutable parent could now
    // resolve it to a replacement file. The private wrapper owns its temp tree.
    throw std::runtime_error("cannot open output stream; partial output may remain");
  }
  const bool wrote = std::fwrite(spirv.data(), 1, spirv.size(), file) == spirv.size();
  const bool closed = std::fclose(file) == 0;
  if (!wrote || !closed) {
    throw std::runtime_error("failed writing SPIR-V output; partial output may remain");
  }
  if (!profile_path.empty()) {
    Json textures = Json::array(), samplers = Json::array();
    for (const auto& binding : shader.GetTextureBindingsAfterTranslation()) {
      textures.push_back({{"fetch_constant", uint32_t(binding.fetch_constant)},
                          {"dimension", uint32_t(binding.dimension)},
                          {"is_signed", uint32_t(binding.is_signed)}});
    }
    for (const auto& binding : shader.GetSamplerBindingsAfterTranslation()) {
      samplers.push_back({{"fetch_constant", uint32_t(binding.fetch_constant)},
                         {"mag_filter", uint32_t(binding.mag_filter)},
                         {"min_filter", uint32_t(binding.min_filter)},
                         {"mip_filter", uint32_t(binding.mip_filter)},
                         {"aniso_filter", uint32_t(binding.aniso_filter)}});
    }
    const Json metadata = {{"schema", "thp8.shader-variant/v2"},
      {"sha256", rex::crypto::sha256(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()))},
      {"stage", stage}, {"modification", modification_text}, {"endian", "little"},
      {"profile_sha256", profile.sha256}, {"sdk_identity", THP8_TRANSLATOR_SDK_IDENTITY},
      {"output_sha256", rex::crypto::sha256(std::string_view(reinterpret_cast<const char*>(spirv.data()), spirv.size()))},
      {"size", spirv.size()}, {"texture_bindings", textures}, {"sampler_bindings", samplers},
      {"used_texture_mask", shader.GetUsedTextureMaskAfterTranslation()}};
    std::cout << metadata.dump() << '\n';
  }
  return 0;
}
}  // namespace

#ifndef THP8_TRANSLATOR_NO_MAIN
int main(int argc, char** argv) {
  try { return Run(argc, argv); }
  catch (const std::exception& error) {
    std::cerr << "thp8-shader-translator: " << error.what() << '\n';
    return 1;
  }
}
#endif  // THP8_TRANSLATOR_NO_MAIN
