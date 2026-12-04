#pragma once
#include "draw_packet.h"
#include <filesystem>
namespace thps::native_renderer {
// Versioned owned input packet. Expected output is deliberately a separate file.
DrawPacket load_draw_capture(const std::filesystem::path& path);
void save_scene_color_capture(const DrawPacket& packet,const std::filesystem::path& path);
void save_scene_sky_capture(const DrawPacket& packet,const std::filesystem::path& path);
void save_scene_textured_capture(const DrawPacket& packet,const std::filesystem::path& path);
void save_scene_depth_capture(const DrawPacket& packet,const std::filesystem::path& path);
void save_scene_atmosphere_capture(const DrawPacket& packet,const std::filesystem::path& path);
void save_scene_material_capture(const DrawPacket& packet,const std::filesystem::path& path);
// Atomic codec for title-produced native postfx packets. This retains the
// established replay ABI while removing Python from packet construction.
void save_postfx_capture(const DrawPacket& packet,const std::filesystem::path& path);
}
