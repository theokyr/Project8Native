/* Test stand-in for libvulkan.so.1 that behaves like a loader with a chatty layer.
 *
 * test_print_launch_argv.py puts this on LD_LIBRARY_PATH in front of
 * `thps_p8_gui --print-launch-argv`. The launcher's cook-key device probe
 * (native_pipeline_cook.cpp, QueryOnce) dlopens "libvulkan.so.1" and gets this:
 * every entry point prints to stdout, through stdio (buffered, flushed at exit, as
 * a layer's printf is) and through write(1) (immediate), the way the Khronos
 * validation layer printed its info line when it logged to a file (rc6 vv). It
 * answers with one discrete GPU so the probe succeeds, and appends to the file named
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

__attribute__((visibility("default"))) PFN_void vkGetInstanceProcAddr(void* instance, const char* name) {
  (void)instance;
  if (!strcmp(name, "vkCreateInstance")) return (PFN_void)CreateInstance;
  if (!strcmp(name, "vkDestroyInstance")) return (PFN_void)DestroyInstance;
  if (!strcmp(name, "vkEnumeratePhysicalDevices")) return (PFN_void)EnumeratePhysicalDevices;
  if (!strcmp(name, "vkGetPhysicalDeviceProperties")) return (PFN_void)GetPhysicalDeviceProperties;
  return NULL;
}
