#pragma once
#include "draw_packet.h"
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace thps::native_renderer {
struct TitleSceneShaderRecipe {
    uint64_t vertex_hash,pixel_hash;
    const char* vertex_file;
    const char* pixel_file;
    uint32_t asset_mask=0,optional_asset_mask=0;
};
std::span<const TitleSceneShaderRecipe> title_scene_shader_recipes();
// Adapter filename lookup only. Consumption must still verify the requested
// artifact against the pair selected from complete CPU source words.
const TitleSceneShaderRecipe& title_scene_shader_recipe(uint64_t vertex_hash,uint64_t pixel_hash);
// The stage a pair actually runs. Bridge is the hand-authored vertex artifact
// plus its C++ adapter; translated is the offline translation of the guest's
// own microcode for both stages, whose artifacts and ABI sidecar live beside
// the bridge ones. A pair is upgraded to translated when the stage ships all
// three files for it and to nothing else when it does not, so coverage can grow
// one pair at a time with the bridge as the fallback.
enum class TitleSceneShaderKind { bridge, translated };

struct TranslatedPairAbi {
    uint64_t vertex_hash=0,pixel_hash=0,vertex_modification=0,pixel_modification=0;
    uint32_t interpolator_mask=0,bool_bits=0,loop_bits=0,system_constants_bytes=0;
    struct Texture {
        uint32_t slot=0,fetch=0,dimension=0,image_binding=0,sampler_binding=0;
    };
    std::vector<Texture> textures;
    struct Sampler { uint32_t fetch=0,mag=0,min=0,mip=0,aniso=0; };
    std::vector<Sampler> samplers;
    struct VertexFetch { uint32_t fetch=0,stride_words=0; };
    std::vector<VertexFetch> vertex_fetches;
    // The translator indexes its float constants through a *packed* array: only
    // the registers the stage reads, in ascending register order. Each entry is
    // (packed index, guest register), so the packet can build that array from
    // the captured bank without reimplementing the analysis.
    std::vector<std::pair<uint32_t,uint32_t>> float_registers_vertex,float_registers_pixel;
    // The SDK's XeSystemConstants layout, by name, and the flag bit positions,
    // both emitted by the generator from offsetof/the translator's constants so
    // the renderer fills the block without compiling against the SDK.
    std::map<std::string,uint32_t> system_fields;
    std::map<std::string,uint32_t> flag_shifts;
    // Unique per parsed ABI (copies share it: same contents). The two lookups below are memoized per thread by (serial, name pointer): every
    // translated draw makes ~20 of them, each a std::string built and a map searched (a measurable share of the conversion pool on the Deck).
    // `name` must be a string literal or otherwise outlive the ABI.
    uint64_t serial=0;
    uint32_t system_field_offset(const char* name) const;
    uint32_t flag_shift(const char* name) const;
    // The fields and flags the translated packet writes, resolved once when the ABI is read (-1: the ABI has none). Every translated draw
    // looked ~22 of them up by name (memoized_lookup and its string map: a measurable share of the Deck's conversion pool).
    struct Resolved {
        int32_t flags=-1,vertex_base_index=-1,vertex_index_endian=-1,vertex_index_min=-1,vertex_index_max=-1,color_exp_bias=-1,param_gen_scale_x=-1,param_gen_scale_y=-1,ndc_scale=-1,ndc_offset=-1,alpha_test_reference=-1,textures_resolution_scaled=-1,texture_swizzled_signs=-1,texture_swizzles=-1;
        int32_t flag_xy_divided_by_w=-1,flag_z_divided_by_w=-1,flag_w_not_reciprocal=-1,flag_primitive_polygonal=-1,flag_primitive_line=-1,flag_msaa_samples=-1,flag_alpha_pass_if_less=-1,flag_alpha_pass_if_equal=-1,flag_alpha_pass_if_greater=-1;
    } resolved;
    // A resolved value, or the same refusal system_field_offset / flag_shift make for a missing name.
    uint32_t field(int32_t value,const char* name) const;
    uint32_t shift(int32_t value,const char* name) const;
};
// Strict reader for the translator's `.abi` sidecar. Every line is known; a
// missing required line, an unknown line, a bad count or a binding outside the
// packet's ranges refuse the file rather than filling a default.
TranslatedPairAbi parse_translated_pair_abi(std::string_view text);
TranslatedPairAbi read_translated_pair_abi(const std::filesystem::path& path);

struct TitleSceneShaderPair {
    std::string vertex_file,pixel_file;
    ShaderArtifact vertex,pixel;
    ShaderArtifact pixel_fetch0_unsigned;
    uint32_t asset_mask=0,optional_asset_mask=0;
    TitleSceneShaderKind kind=TitleSceneShaderKind::bridge;
    // Present only for a translated pair: the program's own texture order and
    // fetch list, which replace the recipe's hand-authored asset mask.
    std::shared_ptr<const TranslatedPairAbi> translated;
};

// How a caller reaches a stage's shader artifacts: does this file exist, read
// its SPIR-V words, read its text. The two build paths (the library's prepared
// directory and the live path's directory beside the binary) differ only here,
// so the translated upgrade lives in one place.
struct TitleSceneArtifactAccess {
    std::string name_prefix;
    std::function<bool(const std::string&)> exists;
    std::function<std::vector<uint32_t>(const std::string&)> load_spirv;
    std::function<std::string(const std::string&)> load_text;
};
// Upgrades a pair to the translated form when the stage ships its three files.
// Returns false (leaving the pair untouched) when it ships none; a partial set,
// a bad sidecar or a pair that reads bool/loop constants is refused, never
// guessed. The bridge artifacts and the table row stay in place either way.
// Off by default. The translated packet form is complete enough to build, admit
// and record a draw, but its stages sample 2D textures as *arrayed* images (the
// translator declares every 2D fetch as a 2D array with a layer coordinate),
// and Plume's texture view dimension enum has no 2D-array value, so the frame is
// refused at binding time. Until a 2D-array view exists, a stage that ships the
// artifacts must not silently break the level: the switch keeps the upgrade off
// and the bridge drawing.
bool& translated_pairs_setting();
// native_convert_slow_trace_us: this thread's time (ns) in the pair and system-constant stderr lines (unbuffered writes to the log file).
std::uint64_t& stderr_log_ns();
bool upgrade_title_scene_pair_to_translated(TitleSceneShaderPair& pair, const TitleSceneArtifactAccess& access);

enum class SceneMaterialFetch0Mode { signed_null_x, unsigned_xy };
SceneMaterialFetch0Mode scene_material_fetch0_mode(std::span<const uint32_t> descriptor);
// The configured artifact directory wins. An explicit fallback supports older
// partial packages only when the named file is absent; a broken override fails.
std::filesystem::path resolve_title_shader_artifact(const std::filesystem::path& artifacts,
    const std::filesystem::path& fallback_artifacts,std::string_view filename);
// Prepared once on the CPU. Selection compares complete source words; neither
// a GPU hash nor a GPU-chosen filename is an input. Files contain LE words.
class TitleSceneShaderLibrary {
public:
    TitleSceneShaderLibrary(const std::filesystem::path& sources,const std::filesystem::path& artifacts,
        std::span<const TitleSceneShaderRecipe> recipes=title_scene_shader_recipes(),
        const std::filesystem::path& fallback_artifacts={});
    std::shared_ptr<const TitleSceneShaderPair> select(std::span<const uint32_t> vertex,
        std::span<const uint32_t> pixel,uint32_t mode) const;
private:
    std::vector<std::shared_ptr<const TitleSceneShaderPair>> pairs_;
};
// Transport diagnostic, distinct from the SDK's semantic shader hash.
uint64_t title_shader_word_fingerprint(std::span<const uint32_t> words);
ShaderArtifact consume_title_scene_shader(const TitleSceneShaderPair&,std::string_view requested_file,
    uint64_t requested_hash);
}
