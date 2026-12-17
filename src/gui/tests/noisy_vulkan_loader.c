/* Test stand-in for libvulkan.so.1 that behaves like a loader with a chatty layer.
 *
 * test_print_launch_argv.py puts this on LD_LIBRARY_PATH in front of
 * `thps_p8_gui --print-launch-argv`. The launcher's cook-key device probe
 * (native_pipeline_cook.cpp, QueryOnce) dlopens "libvulkan.so.1" and gets this:
 * every entry point prints to stdout, through stdio (buffered, flushed at exit, as
 * a layer's printf is) and through write(1) (immediate), the way the Khronos
 * validation layer printed its info line when it logged to a file. It
 * answers with one discrete GPU that has everything the graphics preflight checks
 * (graphics_preflight.cpp), so both probes succeed, and appends to the file named
 * by NOISY_VULKAN_MARKER so the test can tell the probe really ran;
 * NOISY_VULKAN_SILENT=1 keeps the device and drops the output (the control arm).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef void (*PFN_void)(void);

static void noise(const char* where) {
  const char* marker = getenv("NOISY_VULKAN_MARKER");
  if (marker) {
    FILE* f = fopen(marker, "a");
    if (f) {
      fprintf(f, "%s\n", where);
      fclose(f);
    }
  }
  /* NOISY_VULKAN_SILENT=1: the same device, no output (the control arm). */
  const char* silent = getenv("NOISY_VULKAN_SILENT");
  if (silent && silent[0] == '1') return;
  char line[160];
  int n = snprintf(line, sizeof line, "NOISY-LAYER raw %s\n", where);
  if (n > 0) (void)!write(1, line, (size_t)n);
  printf("NOISY-LAYER stdio %s\n", where);
}

static int fake_instance;
static int fake_device;

static int32_t CreateInstance(const void* info, const void* alloc, void** instance) {
  (void)info;
  (void)alloc;
  noise("vkCreateInstance");
  *instance = &fake_instance;
  return 0;
}

static void DestroyInstance(void* instance, const void* alloc) {
  (void)instance;
  (void)alloc;
  noise("vkDestroyInstance");
}

static int32_t EnumeratePhysicalDevices(void* instance, uint32_t* count, void** devices) {
  (void)instance;
  noise("vkEnumeratePhysicalDevices");
  if (!devices) {
    *count = 1;
    return 0;
  }
  if (*count < 1) return 5; /* VK_INCOMPLETE */
  devices[0] = &fake_device;
  *count = 1;
  return 0;
}

/* The head of VkPhysicalDeviceProperties (Vulkan 1.0 ABI). */
struct PropertiesHead {
  uint32_t apiVersion, driverVersion, vendorID, deviceID;
  int32_t deviceType;
  char deviceName[256];
  uint8_t pipelineCacheUUID[16];
};

static void GetPhysicalDeviceProperties(void* device, void* out) {
  (void)device;
  noise("vkGetPhysicalDeviceProperties");
  struct PropertiesHead head;
  memset(&head, 0, sizeof head);
  head.apiVersion = (1u << 22) | (2u << 12);
  head.driverVersion = 0x1234;
  head.vendorID = 0x1002;
  head.deviceID = 0x163f;
  head.deviceType = 2; /* discrete */
  strcpy(head.deviceName, "Noisy Test GPU");
  for (int i = 0; i < 16; ++i) head.pipelineCacheUUID[i] = (uint8_t)(i * 17);
  memcpy(out, &head, sizeof head);
}

/* Graphics preflight: the swapchain and scalar block layout extensions, the
 * features, and every format with all the bits it checks. */
struct ExtensionProperties {
  char extensionName[256];
  uint32_t specVersion;
};

static int32_t EnumerateDeviceExtensionProperties(void* device, const char* layer, uint32_t* count,
                                                  struct ExtensionProperties* out) {
  (void)device;
  (void)layer;
  noise("vkEnumerateDeviceExtensionProperties");
  static const char* const names[] = {"VK_KHR_swapchain", "VK_EXT_scalar_block_layout"};
  if (!out) {
    *count = 2;
    return 0;
  }
  uint32_t n = *count < 2 ? *count : 2;
  for (uint32_t i = 0; i < n; ++i) {
    memset(&out[i], 0, sizeof out[i]);
    strcpy(out[i].extensionName, names[i]);
    out[i].specVersion = 1;
  }
  *count = n;
  return n < 2 ? 5 : 0;
}

static void GetPhysicalDeviceFeatures(void* device, uint32_t* features) {
  (void)device;
  noise("vkGetPhysicalDeviceFeatures");
  for (int i = 0; i < 55; ++i) features[i] = 1;
}

struct FeaturesHeader {
  int32_t sType;
  void* pNext;
};

static void GetPhysicalDeviceFeatures2(void* device, struct FeaturesHeader* chain) {
  (void)device;
  noise("vkGetPhysicalDeviceFeatures2");
  for (struct FeaturesHeader* s = chain; s; s = (struct FeaturesHeader*)s->pNext) {
    uint32_t* body = (uint32_t*)((char*)s + sizeof(struct FeaturesHeader));
    if (s->sType == 1000059000) for (int i = 0; i < 55; ++i) body[i] = 1;
    if (s->sType == 1000221000) body[0] = 1; /* scalarBlockLayout */
  }
}

static void GetPhysicalDeviceFormatProperties(void* device, int32_t format, uint32_t* props) {
  (void)device;
  (void)format;
  noise("vkGetPhysicalDeviceFormatProperties");
  props[0] = 0;
  props[1] = 0x1 | 0x200 | 0x4000 | 0x8000;
  props[2] = 0;
}

__attribute__((visibility("default"))) PFN_void vkGetInstanceProcAddr(void* instance, const char* name) {
  (void)instance;
  if (!strcmp(name, "vkCreateInstance")) return (PFN_void)CreateInstance;
  if (!strcmp(name, "vkDestroyInstance")) return (PFN_void)DestroyInstance;
  if (!strcmp(name, "vkEnumeratePhysicalDevices")) return (PFN_void)EnumeratePhysicalDevices;
  if (!strcmp(name, "vkGetPhysicalDeviceProperties")) return (PFN_void)GetPhysicalDeviceProperties;
  if (!strcmp(name, "vkEnumerateDeviceExtensionProperties"))
    return (PFN_void)EnumerateDeviceExtensionProperties;
  if (!strcmp(name, "vkGetPhysicalDeviceFeatures")) return (PFN_void)GetPhysicalDeviceFeatures;
  if (!strcmp(name, "vkGetPhysicalDeviceFeatures2")) return (PFN_void)GetPhysicalDeviceFeatures2;
  if (!strcmp(name, "vkGetPhysicalDeviceFormatProperties"))
    return (PFN_void)GetPhysicalDeviceFormatProperties;
  return NULL;
}
