#pragma once

#include "live_title_renderer.h"
#include <cstdint>

namespace thps::native_renderer {
// Private diagnostic snapshot of owned packets, including all shaders,
// constants, initial attachments and interned textures. Never ship or commit
// owner-derived archives. Saving refuses to replace an existing archive.
// FA2 losslessly compresses the unchanged live packet bytes, preserving all
// attachment samples. Loading also accepts retained FA1 archives.
// The explicit stored-byte budget includes headers and shaders. Its admitted
// range is 40 bytes..2 GiB; a failed save removes its pending file.
void save_title_frame_archive(const PreparedTitleFrame&, const std::filesystem::path&,
                              uint64_t byte_budget=2ull*1024*1024*1024);
PreparedTitleFrame load_title_frame_archive(const std::filesystem::path&);
}
