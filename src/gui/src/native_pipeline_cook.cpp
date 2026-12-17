#include "native_pipeline_cook.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <system_error>
#include <vector>

#include "native_translation_set.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#if defined(__APPLE__)
#include <cstdlib>
#include <mach-o/dyld.h>
#endif

namespace fs = std::filesystem;

namespace thps::pipeline_cook {

namespace nt = thps::native_translation;

// --- device identity ---------------------------------------------------------------

namespace {

// The few Vulkan 1.0 declarations the identity needs, so this file builds without
// the Vulkan headers (the supervisor links nothing graphical). Layouts are the
// Vulkan 1.0 ABI.
using VkFlags = std::uint32_t;
using VkResult = std::int32_t;
using VkInstance = struct VkInstance_T*;
using VkPhysicalDevice = struct VkPhysicalDevice_T*;
using PFN_vkVoidFunction = void (*)();
#if defined(_WIN32)
#define THPS_VKAPI __stdcall
#else
#define THPS_VKAPI
#endif
struct VkApplicationInfo {
  std::int32_t sType;  // VK_STRUCTURE_TYPE_APPLICATION_INFO = 0
  const void* pNext;
  const char* pApplicationName;
  std::uint32_t applicationVersion;
  const char* pEngineName;
  std::uint32_t engineVersion;
  std::uint32_t apiVersion;
};
struct VkInstanceCreateInfo {
  std::int32_t sType;  // VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO = 1
  const void* pNext;
  VkFlags flags;
  const VkApplicationInfo* pApplicationInfo;
  std::uint32_t enabledLayerCount;
  const char* const* ppEnabledLayerNames;
  std::uint32_t enabledExtensionCount;
  const char* const* ppEnabledExtensionNames;
};
// VkPhysicalDeviceProperties up to pipelineCacheUUID; the rest (limits, sparse
// properties, ~800 bytes) lands in the padding.
struct VkPhysicalDevicePropertiesHead {
  std::uint32_t apiVersion;
  std::uint32_t driverVersion;
  std::uint32_t vendorID;
  std::uint32_t deviceID;
  std::int32_t deviceType;
  char deviceName[256];
  std::uint8_t pipelineCacheUUID[16];
};
using PFN_GetInstanceProcAddr = PFN_vkVoidFunction(THPS_VKAPI*)(VkInstance, const char*);
using PFN_CreateInstance = VkResult(THPS_VKAPI*)(const VkInstanceCreateInfo*, const void*, VkInstance*);
using PFN_DestroyInstance = void(THPS_VKAPI*)(VkInstance, const void*);
using PFN_EnumeratePhysicalDevices = VkResult(THPS_VKAPI*)(VkInstance, std::uint32_t*, VkPhysicalDevice*);
using PFN_GetPhysicalDeviceProperties = void(THPS_VKAPI*)(VkPhysicalDevice, void*);

std::optional<DeviceIdentity> QueryOnce(std::string* error, const DeviceVisitor* visit = nullptr) {
  const auto fail = [&](const char* why) -> std::optional<DeviceIdentity> {
    if (error) *error = why;
    return std::nullopt;
  };
#if defined(_WIN32)
  HMODULE library = LoadLibraryA("vulkan-1.dll");
  if (!library) return fail("no Vulkan loader (vulkan-1.dll)");
  auto get_instance_proc =
      reinterpret_cast<PFN_GetInstanceProcAddr>(GetProcAddress(library, "vkGetInstanceProcAddr"));
#elif defined(__APPLE__)
  // macOS: the archive's own loader and MoltenVK (libvulkan.1.dylib + MoltenVK_icd.json in the program folder; the supervisor and the
  // launcher both sit there, the cook one folder below). The ICD is named unless the environment already names one, exactly as the
  // renderer does (plume_backend.cpp prepare_apple_vulkan_loader), so both see the same device.
  void* library = nullptr;
  {
    char raw[4096];
    std::uint32_t raw_size = sizeof raw;
    std::error_code ec;
    if (_NSGetExecutablePath(raw, &raw_size) == 0) {
      const fs::path exe = fs::weakly_canonical(raw, ec);
      for (const fs::path& dir : {exe.parent_path(), exe.parent_path().parent_path()}) {
        if (!fs::is_regular_file(dir / "MoltenVK_icd.json", ec)) continue;
        if (!std::getenv("VK_DRIVER_FILES") && !std::getenv("VK_ICD_FILENAMES")) {
          ::setenv("VK_DRIVER_FILES", (dir / "MoltenVK_icd.json").c_str(), 0);
          ::setenv("VK_ICD_FILENAMES", (dir / "MoltenVK_icd.json").c_str(), 0);
        }
        library = dlopen((dir / "libvulkan.1.dylib").c_str(), RTLD_NOW | RTLD_LOCAL);
        break;
      }
    }
  }
  if (!library) library = dlopen("libvulkan.1.dylib", RTLD_NOW | RTLD_LOCAL);
  if (!library) return fail("no Vulkan loader (libvulkan.1.dylib)");
  auto get_instance_proc =
      reinterpret_cast<PFN_GetInstanceProcAddr>(dlsym(library, "vkGetInstanceProcAddr"));
#else
  void* library = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
  if (!library) library = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
  if (!library) return fail("no Vulkan loader (libvulkan.so.1)");
  auto get_instance_proc =
      reinterpret_cast<PFN_GetInstanceProcAddr>(dlsym(library, "vkGetInstanceProcAddr"));
#endif
  // The library stays loaded for the process: unloading a Vulkan loader whose
  // layers registered atexit handlers is not safe, and it is loaded once.
  if (!get_instance_proc) return fail("the Vulkan loader has no vkGetInstanceProcAddr");
  auto create_instance =
      reinterpret_cast<PFN_CreateInstance>(get_instance_proc(nullptr, "vkCreateInstance"));
  if (!create_instance) return fail("no vkCreateInstance");
  VkApplicationInfo app{0, nullptr, "thps_p8 device identity", 1, "thps_p8", 1,
                        (1u << 22) | (2u << 12)};  // VK_API_VERSION_1_2
#if defined(__APPLE__)
  // MoltenVK is a portability driver: the loader lists it only with VK_KHR_portability_enumeration and
  // VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR (0x1), as Plume's instance does.
  static const char* const kPortability[] = {"VK_KHR_portability_enumeration"};
  VkInstanceCreateInfo info{1, nullptr, 0x1u, &app, 0, nullptr, 1, kPortability};
#else
  VkInstanceCreateInfo info{1, nullptr, 0, &app, 0, nullptr, 0, nullptr};
#endif
  VkInstance instance = nullptr;
  if (create_instance(&info, nullptr, &instance) != 0 || !instance)
    return fail("vkCreateInstance failed");
  auto destroy_instance =
      reinterpret_cast<PFN_DestroyInstance>(get_instance_proc(instance, "vkDestroyInstance"));
  auto enumerate = reinterpret_cast<PFN_EnumeratePhysicalDevices>(
      get_instance_proc(instance, "vkEnumeratePhysicalDevices"));
  auto properties = reinterpret_cast<PFN_GetPhysicalDeviceProperties>(
      get_instance_proc(instance, "vkGetPhysicalDeviceProperties"));
  std::optional<DeviceIdentity> chosen;
  VkPhysicalDevice chosen_handle = nullptr;
  if (enumerate && properties) {
    std::uint32_t count = 0;
    if (enumerate(instance, &count, nullptr) == 0 && count > 0) {
      std::vector<VkPhysicalDevice> devices(count);
      // VK_INCOMPLETE (5) still fills what fits.
      const VkResult listed = enumerate(instance, &count, devices.data());
      if (listed == 0 || listed == 5) {
        devices.resize(count);
        // Plume's VulkanDevice: score by type, the first device of a strictly
        // higher score wins (plume_vulkan.cpp, the preferred-name path unused).
        static constexpr std::uint32_t kScore[] = {0, 3, 4, 2, 1};
        std::uint32_t best = 0;
        for (VkPhysicalDevice device : devices) {
          alignas(16) unsigned char storage[4096] = {};
          properties(device, storage);
          VkPhysicalDevicePropertiesHead head;
          std::memcpy(&head, storage, sizeof head);
          if (head.deviceType < 0 || head.deviceType > 4) continue;
          const std::uint32_t score = kScore[head.deviceType];
          if (score <= best) continue;
          best = score;
          DeviceIdentity id;
          id.vendor_id = head.vendorID;
          id.device_id = head.deviceID;
          id.driver_version = head.driverVersion;
          static constexpr char kHex[] = "0123456789abcdef";
          for (std::uint8_t b : head.pipelineCacheUUID) {
            id.cache_uuid.push_back(kHex[b >> 4]);
            id.cache_uuid.push_back(kHex[b & 15]);
          }
          head.deviceName[255] = '\0';
          id.name = head.deviceName;
          chosen = std::move(id);
          chosen_handle = device;
        }
      }
    }
  }
  if (chosen && visit && *visit)
    (*visit)(reinterpret_cast<void*>(get_instance_proc), instance, chosen_handle);
  if (destroy_instance) destroy_instance(instance, nullptr);
  if (!chosen) return fail("no Vulkan physical device");
  return chosen;
}

std::string HexU32(std::uint32_t v) {
  char buf[16];
  std::snprintf(buf, sizeof buf, "%04x", v);
  return buf;
}

bool ParseU32(std::string_view text, int base, std::uint32_t* out) {
  if (text.empty() || text.size() > 10) return false;
  std::uint64_t v = 0;
  for (char c : text) {
    int d;
    if (c >= '0' && c <= '9') d = c - '0';
    else if (base == 16 && c >= 'a' && c <= 'f') d = c - 'a' + 10;
    else return false;
    v = v * static_cast<std::uint64_t>(base) + static_cast<std::uint64_t>(d);
    if (v > 0xFFFFFFFFull) return false;
  }
  *out = static_cast<std::uint32_t>(v);
  return true;
}

bool IsHex(std::string_view text, std::size_t size) {
  return text.size() == size && std::all_of(text.begin(), text.end(), [](char c) {
           return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
         });
}

}  // namespace

std::optional<DeviceIdentity> QueryVulkanDevice(std::string* error) {
  static std::once_flag once;
  static std::optional<DeviceIdentity> cached;
  static std::string cached_error;
  std::call_once(once, [] { cached = QueryOnce(&cached_error); });
  if (!cached && error) *error = cached_error;
  return cached;
}

std::optional<DeviceIdentity> VisitVulkanDevice(const DeviceVisitor& visit, std::string* error) {
  return QueryOnce(error, &visit);
}

std::string IdentityText(const DeviceIdentity& id) {
  std::string name = id.name;
  for (char& c : name)
    if (c == ' ' || c == '\t' || c == '"' || c == '\\' || static_cast<unsigned char>(c) < 32) c = '_';
  return "vendor=" + HexU32(id.vendor_id) + " device=" + HexU32(id.device_id) +
         " driver=" + std::to_string(id.driver_version) + " uuid=" + id.cache_uuid + " name=" + name;
}

bool ParseIdentityText(std::string_view text, DeviceIdentity* out) {
  DeviceIdentity id;
  bool vendor = false, device = false, driver = false, uuid = false;
  std::size_t i = 0;
  while (i < text.size()) {
    while (i < text.size() && text[i] == ' ') ++i;
    const std::size_t start = i;
    while (i < text.size() && text[i] != ' ') ++i;
    const std::string_view word = text.substr(start, i - start);
    const auto eq = word.find('=');
    if (eq == std::string_view::npos) continue;
    const std::string_view k = word.substr(0, eq), v = word.substr(eq + 1);
    if (k == "vendor") vendor = ParseU32(v, 16, &id.vendor_id);
    else if (k == "device") device = ParseU32(v, 16, &id.device_id);
    else if (k == "driver") driver = ParseU32(v, 10, &id.driver_version);
    else if (k == "uuid") {
      uuid = IsHex(v, 32);
      id.cache_uuid = std::string(v);
    } else if (k == "name") id.name = std::string(v);
  }
  if (!(vendor && device && driver && uuid)) return false;
  if (out) *out = std::move(id);
  return true;
}

// --- key -------------------------------------------------------------------------

std::string ComputeCookKey(const CookKeyInputs& in) {
  std::string text = "thp8-native-pipeline-cook\n";
  text += "set_key=" + in.set_key + "\n";
  text += "recipe_sha256=" + in.recipe_sha256 + "\n";
  text += "tool_sha256=" + in.tool_sha256 + "\n";
  text += "vendor=" + HexU32(in.device.vendor_id) + "\n";
  text += "device=" + HexU32(in.device.device_id) + "\n";
  text += "driver=" + std::to_string(in.device.driver_version) + "\n";
  text += "uuid=" + in.device.cache_uuid + "\n";
  text += "step_version=" + in.step_version + "\n";
  return nt::Sha256Hex(text).substr(0, 32);
}

// --- receipt -----------------------------------------------------------------------

std::string RenderCookReceipt(const CookReceipt& r) {
  std::string out = "{\n";
  const auto str = [&](const char* k, const std::string& v) {
    out += std::string(" \"") + k + "\": \"" + v + "\",\n";
  };
  const auto num = [&](const char* k, std::uint64_t v, bool last = false) {
    out += std::string(" \"") + k + "\": " + std::to_string(v) + (last ? "\n" : ",\n");
  };
  std::string name = r.inputs.device.name;
  for (char& c : name)
    if (c == '"' || c == '\\' || static_cast<unsigned char>(c) < 32) c = '_';
  str("schema", std::string(kReceiptSchema));
  str("cook_key", r.cook_key);
  str("set_key", r.inputs.set_key);
  str("recipe_sha256", r.inputs.recipe_sha256);
  str("tool_sha256", r.inputs.tool_sha256);
  str("device_uuid", r.inputs.device.cache_uuid);
  str("device_name", name);
  str("step_version", r.inputs.step_version);
  num("vendor_id", r.inputs.device.vendor_id);
  num("device_id", r.inputs.device.device_id);
  num("driver_version", r.inputs.device.driver_version);
  num("pipelines", r.pipelines);
  num("created", r.created);
  num("failed", r.failed);
  num("unresolved", r.unresolved);
  num("cache_bytes", r.cache_bytes);
  num("cook_ms", r.cook_ms, true);
  out += "}\n";
  return out;
}

bool ParseCookReceipt(std::string_view text, CookReceipt* out, std::string* error) {
  const auto fail = [&](const char* why) {
    if (error) *error = why;
    return false;
  };
  if (text.size() > 16 * 1024) return fail("receipt too large");
  std::map<std::string, std::string> s;
  std::map<std::string, std::uint64_t> n;
  if (!nt::ParseFlatJson(text, &s, &n)) return fail("receipt is not the expected JSON shape");
  static const char* kStrings[] = {"schema", "cook_key", "set_key", "recipe_sha256", "tool_sha256",
                                   "device_uuid", "device_name", "step_version"};
  static const char* kNumbers[] = {"vendor_id", "device_id", "driver_version", "pipelines", "created",
                                   "failed", "unresolved", "cache_bytes", "cook_ms"};
  if (s.size() != std::size(kStrings) || n.size() != std::size(kNumbers))
    return fail("receipt has missing or unknown keys");
  for (const char* k : kStrings)
    if (!s.count(k)) return fail("receipt has missing or unknown keys");
  for (const char* k : kNumbers)
    if (!n.count(k)) return fail("receipt has missing or unknown keys");
  if (s["schema"] != kReceiptSchema) return fail("unknown receipt schema");
  CookReceipt r;
  r.cook_key = s["cook_key"];
  r.inputs.set_key = s["set_key"];
  r.inputs.recipe_sha256 = s["recipe_sha256"];
  r.inputs.tool_sha256 = s["tool_sha256"];
  r.inputs.device.cache_uuid = s["device_uuid"];
  r.inputs.device.name = s["device_name"];
  r.inputs.step_version = s["step_version"];
  if (n["vendor_id"] > 0xFFFFFFFFull || n["device_id"] > 0xFFFFFFFFull ||
      n["driver_version"] > 0xFFFFFFFFull)
    return fail("bad device identity");
  r.inputs.device.vendor_id = static_cast<std::uint32_t>(n["vendor_id"]);
  r.inputs.device.device_id = static_cast<std::uint32_t>(n["device_id"]);
  r.inputs.device.driver_version = static_cast<std::uint32_t>(n["driver_version"]);
  r.pipelines = n["pipelines"];
  r.created = n["created"];
  r.failed = n["failed"];
  r.unresolved = n["unresolved"];
  r.cache_bytes = n["cache_bytes"];
  r.cook_ms = n["cook_ms"];
  if (!nt::IsSetKey(r.cook_key) || !nt::IsSetKey(r.inputs.set_key)) return fail("bad key");
  if (!nt::IsHex64(r.inputs.recipe_sha256) || !nt::IsHex64(r.inputs.tool_sha256) ||
      !IsHex(r.inputs.device.cache_uuid, 32))
    return fail("bad hash");
  if (r.inputs.step_version.empty()) return fail("bad step version");
  if (ComputeCookKey(r.inputs) != r.cook_key) return fail("key is not the hash of the inputs");
  if (r.created + r.failed > r.pipelines) return fail("counts disagree");
  if (out) *out = std::move(r);
  return true;
}

CookCheck CheckCookCheap(const fs::path& dir, std::string_view expected_key, CookReceipt* receipt) {
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) return CookCheck::Missing;
  std::ifstream in(dir / kReceiptName, std::ios::binary);
  if (!in) return CookCheck::Missing;
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  CookReceipt r;
  if (!ParseCookReceipt(text, &r, nullptr)) return CookCheck::Invalid;
  if (r.cook_key != dir.filename().string()) return CookCheck::KeyMismatch;
  if (!expected_key.empty() && r.cook_key != expected_key) return CookCheck::KeyMismatch;
  for (const char* name : {kPrewarmName, kVkCacheName}) {
    const auto size = fs::file_size(dir / name, ec);
    if (ec || size == 0) return CookCheck::FilesMissing;
  }
  if (receipt) *receipt = std::move(r);
  return CookCheck::Ok;
}

// --- what an install needs ------------------------------------------------------------

bool CookInstall::required() const {
  std::error_code ec;
  return fs::is_regular_file(recipe, ec) && fs::is_regular_file(tool, ec);
}

CookInstall DescribeCookInstall(const fs::path& program_root) {
  CookInstall install;
  install.recipe = program_root / kRecipeRelative;
#if defined(_WIN32)
  install.tool = program_root / kToolDir / (std::string(kToolStem) + ".exe");
#else
  install.tool = program_root / kToolDir / kToolStem;
#endif
  install.stage_shaders = program_root / "native-shaders";
  return install;
}

CookEvaluation EvaluateCook(const fs::path& store, std::string_view set_key,
                            const CookInstall& install) {
  CookEvaluation e;
  if (!install.required()) {
    e.state = CookState::NotRequired;
    e.detail = "the install ships no pipeline recipe or cook tool";
    return e;
  }
  std::string why;
  const auto device = QueryVulkanDevice(&why);
  if (!device) {
    e.state = CookState::NoDevice;
    e.detail = why;
    return e;
  }
  e.inputs.set_key = std::string(set_key);
  e.inputs.device = *device;
  if (!nt::Sha256File(install.recipe, &e.inputs.recipe_sha256) ||
      !nt::Sha256File(install.tool, &e.inputs.tool_sha256)) {
    e.state = CookState::NotRequired;
    e.detail = "the recipe or the cook tool cannot be read";
    return e;
  }
  e.key = ComputeCookKey(e.inputs);
  e.dir = store / e.key;
  const CookCheck check = CheckCookCheap(e.dir, e.key);
  if (check == CookCheck::Ok) {
    e.state = CookState::Ready;
    return e;
  }
  // Another finished cook in the store: this one was cooked for another device,
  // driver, set or build (an update) - "stale" for the player.
  std::error_code ec;
  bool other = false;
  for (fs::directory_iterator it(store, ec), end; !ec && it != end; it.increment(ec)) {
    const std::string name = it->path().filename().string();
    if (name == e.key || !nt::IsSetKey(name)) continue;
    std::error_code file_ec;
    if (fs::is_regular_file(it->path() / kReceiptName, file_ec)) {
      other = true;
      break;
    }
  }
  e.state = other ? CookState::Stale : CookState::Needed;
  e.detail = check == CookCheck::Missing ? "not cooked" : "cook incomplete or damaged";
  return e;
}

const char* RefusalSentence(CookState state) {
  switch (state) {
    case CookState::Stale:
      return "The graphics pipelines were prepared for a different graphics driver, device or "
             "version. Open the launcher and press Play to prepare them again.";
    case CookState::Needed:
      return "The graphics pipelines for this device have not been prepared. Open the launcher "
             "and press Play to prepare them.";
    default:
      return "The graphics pipelines could not be checked.";
  }
}

}  // namespace thps::pipeline_cook
