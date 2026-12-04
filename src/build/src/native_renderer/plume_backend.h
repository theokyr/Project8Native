#pragma once
#include "renderer.h"
namespace thps::native_renderer {
Image plume_render_pass(std::span<const DrawPacket>);
// Whether Vulkan has told us the device is gone (VK_ERROR_DEVICE_LOST from a submit, a fence or a device wait). A lost device cannot be recovered by
// rebuilding the session: every later submit fails, so the presenter says it once and stops composing. Set at the first such result, never cleared.
bool DeviceLost() noexcept;
}
