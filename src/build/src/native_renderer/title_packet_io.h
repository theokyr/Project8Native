#pragma once
#include "draw_packet.h"
#include <filesystem>
namespace thps::native_renderer {
// Private owned title-input wire format. Initial attachments are deliberately
// absent and must be supplied from an explicit clear or completed transfer.
void save_title_packet(const DrawPacket&,const std::filesystem::path&);
DrawPacket load_title_packet(const std::filesystem::path&);
struct TitleFrameClear {
    uint64_t frame_id=0,draw_id=0,resource_generation=0;
    uint32_t width=0,height=0,samples=0;
    DrawPacket::AttachmentClear value{};
};
void save_title_clear(const TitleFrameClear&,const std::filesystem::path&);
TitleFrameClear load_title_clear(const std::filesystem::path&);
void bind_title_clear(DrawPacket&,const TitleFrameClear&);
}
