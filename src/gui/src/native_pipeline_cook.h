// The per-device cooked Vulkan pipelines (shader cooking is a required step
// before Play). "Prepare graphics" translates the
// shaders (native_translation_set.h) and then cooks the pipelines the game would
// otherwise build mid-play: the shipped pipeline recipe (render-state keys that
// name their shaders by digest, no shader code) is resolved against the player's
// translated set, and every pipeline is created once on this GPU and driver
// through a VkPipelineCache, by thps_p8_pipeline_cook (the presenter's own
// creation code, src/native_renderer/pipeline_cook_main.cpp).
//
// Standard library only (plus a dlopen of the Vulkan loader for the device
// identity), so the launcher GUI and the process supervisor compile the same
// file and agree on the layout, the key and the receipt.
//
// Layout under a store root (<shared user data root>/native-pipelines):
//
//   <cook-key>/native-pipelines-v1.bin           the prewarm file (keys + SPIR-V by digest)
//   <cook-key>/native-vk-pipeline-cache-v1.bin   the VkPipelineCache the cook filled
//   <cook-key>/receipt.json                      inputs and counts; written LAST
//   <cook-key>.partial/                          work directory; never used, removed on failure
//
// The game is pointed at the two files (native_pipeline_prewarm_file,
// native_vk_pipeline_cache_file) and keeps appending what a session adds, so the
// set grows per device. The cook key is the hash of the translated set's key, the
// recipe, the cook tool (a proxy for the renderer build) and the device identity
// (vendor, device, driver version, pipelineCacheUUID): a driver update, a GPU
// change, a new translated set or a new build selects a new, uncooked key, and
// Play waits for the cook again.

#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace thps::pipeline_cook {

inline constexpr std::string_view kReceiptSchema = "thp8.native-pipeline-cook-receipt/v1";
// Part of the cook key: bump when the cook's own behaviour changes in a way the
// other inputs do not capture.
inline constexpr std::string_view kStepVersion = "1";
inline constexpr const char* kStoreDirName = "native-pipelines";
inline constexpr const char* kReceiptName = "receipt.json";
inline constexpr const char* kPrewarmName = "native-pipelines-v1.bin";
inline constexpr const char* kVkCacheName = "native-vk-pipeline-cache-v1.bin";
inline constexpr const char* kPartialSuffix = ".partial";
// Relative to the program root (the stage / install directory).
inline constexpr const char* kRecipeRelative = "recipe/native-pipeline-recipe-v1.tsv";
inline constexpr const char* kToolDir = "translator";
inline constexpr const char* kToolStem = "thps_p8_pipeline_cook";

// --- device identity ---------------------------------------------------------------

struct DeviceIdentity {
  std::uint32_t vendor_id = 0;
  std::uint32_t device_id = 0;
  std::uint32_t driver_version = 0;
  std::string cache_uuid;  // pipelineCacheUUID, 32 lowercase hex characters
  std::string name;        // for logs only; not part of the key

  [[nodiscard]] bool same_device(const DeviceIdentity& o) const {
    return vendor_id == o.vendor_id && device_id == o.device_id &&
           driver_version == o.driver_version && cache_uuid == o.cache_uuid;
  }
};

// The physical device Plume's VulkanDevice picks (the first device of the
// highest type score: discrete 4, integrated 3, virtual 2, CPU 1, other 0),
// through the Vulkan loader opened at run time. Cached for the process. nullopt
// when there is no loader or no device (error says why).
[[nodiscard]] std::optional<DeviceIdentity> QueryVulkanDevice(std::string* error = nullptr);
// Opens a fresh instance, picks the same device and calls `visit` with the
// loader's vkGetInstanceProcAddr, the instance and that VkPhysicalDevice (Vulkan
// 1.0 ABI handles as void*) before the instance is destroyed. Not cached; the
// graphics preflight (graphics_preflight.h) reads the device's capabilities here.
using DeviceVisitor = std::function<void(void* get_instance_proc_addr, void* instance,
                                         void* physical_device)>;
std::optional<DeviceIdentity> VisitVulkanDevice(const DeviceVisitor& visit,
                                                std::string* error = nullptr);
// "vendor=1002 device=163f driver=<n> uuid=<32 hex> name=<name with _ for spaces>"
[[nodiscard]] std::string IdentityText(const DeviceIdentity& id);
// Parses IdentityText's output (the cook tool prints it as "device <text>").
[[nodiscard]] bool ParseIdentityText(std::string_view text, DeviceIdentity* out);

// --- key -------------------------------------------------------------------------

struct CookKeyInputs {
  std::string set_key;        // the translated set the shaders come from
  std::string recipe_sha256;  // the shipped pipeline recipe
  std::string tool_sha256;    // thps_p8_pipeline_cook (the renderer build that creates them)
  DeviceIdentity device;
  std::string step_version = std::string(kStepVersion);
};
// 32 lowercase hex characters.
[[nodiscard]] std::string ComputeCookKey(const CookKeyInputs& inputs);

// --- receipt -----------------------------------------------------------------------

struct CookReceipt {
  std::string cook_key;
  CookKeyInputs inputs;
  std::uint64_t pipelines = 0;   // recipe keys whose shaders were found in the set
  std::uint64_t created = 0;     // made on this device
  std::uint64_t failed = 0;      // refused by the driver (e.g. a format this GPU lacks)
  std::uint64_t unresolved = 0;  // recipe keys whose shaders the set does not have
  std::uint64_t cache_bytes = 0; // the VkPipelineCache file the cook wrote
  std::uint64_t cook_ms = 0;
};
[[nodiscard]] std::string RenderCookReceipt(const CookReceipt& receipt);
[[nodiscard]] bool ParseCookReceipt(std::string_view text, CookReceipt* out, std::string* error);

enum class CookCheck : std::uint8_t { Ok = 0, Missing, Invalid, KeyMismatch, FilesMissing };
// Receipt present, valid, its key the hash of its inputs and the directory's name
// (and `expected_key` when given), both files present and non-empty.
[[nodiscard]] CookCheck CheckCookCheap(const std::filesystem::path& dir,
                                       std::string_view expected_key = {},
                                       CookReceipt* receipt = nullptr);

// --- what an install needs ------------------------------------------------------------

struct CookInstall {
  std::filesystem::path recipe;  // <program root>/recipe/native-pipeline-recipe-v1.tsv
  std::filesystem::path tool;    // <program root>/translator/thps_p8_pipeline_cook
  std::filesystem::path stage_shaders;  // <program root>/native-shaders (the presenter's own programs)
  // Both files present: the stage requires a cook before Play. A stage without
  // the recipe (a developer stage, an older release) is outside the step.
  [[nodiscard]] bool required() const;
};
[[nodiscard]] CookInstall DescribeCookInstall(const std::filesystem::path& program_root);

enum class CookState : std::uint8_t {
  NotRequired = 0,  // the install ships no recipe/tool
  Ready,            // the expected cook is there and checks out
  Needed,           // nothing cooked for this device and set
  Stale,            // cooks exist, none for this device/driver/set/build (an update)
  NoDevice,         // no Vulkan device could be identified (cannot cook here)
};

struct CookEvaluation {
  CookState state = CookState::NotRequired;
  CookKeyInputs inputs;
  std::string key;
  std::filesystem::path dir;  // the expected cook directory
  std::string detail;         // short diagnostic for logs
};

// `store` = <shared user data root>/native-pipelines. Hashes the recipe and the
// tool (~10 MB) and queries the device (cached): tens of milliseconds.
[[nodiscard]] CookEvaluation EvaluateCook(const std::filesystem::path& store,
                                          std::string_view set_key,
                                          const CookInstall& install);

// One player-facing sentence for a refused launch.
[[nodiscard]] const char* RefusalSentence(CookState state);

}  // namespace thps::pipeline_cook
