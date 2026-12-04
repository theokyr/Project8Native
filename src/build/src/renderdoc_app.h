#pragma once

// ReXGlue's public Vulkan provider headers retain only an opaque pointer to
// RenderDoc's API table. The portable SDK deliberately does not ship the
// optional RenderDoc development header, so title-side provider inspection
// needs only the same forward declaration used by ReXGlue on macOS.
struct RENDERDOC_API_1_0_0;
