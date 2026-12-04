#pragma once
#include "title_scene_inputs.h"
#include <filesystem>
#include <memory>

namespace thps::native_renderer {
// Private owner-derived evidence, never distributable assets. GPU identities
// must come from the token-verified consumption join, not present_count + 1.
struct TitleSceneArchiveEntry {
    uint64_t gpu_frame=0,gpu_order=0;
    uint32_t token=0;
    bool had_packet=false;
    TitleSceneInputs inputs; // packet intentionally absent after loading
};
// Immutable records and byte-verified interned blobs. A fresh directory is
// required; duplicate frame/draw keys never overwrite. A failed write poisons
// the writer. A record is published only after every referenced blob exists.
// The caller must reserve this entire disk budget in EVERY aggregate quota
// root before starting capture; this writer bounds its own root only.
class TitleSceneArchiveWriter {
public:
    static constexpr uint64_t maximum_budget=512ull*1024*1024;
    explicit TitleSceneArchiveWriter(const std::filesystem::path&,uint64_t budget=maximum_budget);
    ~TitleSceneArchiveWriter();
    TitleSceneArchiveWriter(const TitleSceneArchiveWriter&)=delete;
    TitleSceneArchiveWriter& operator=(const TitleSceneArchiveWriter&)=delete;
    std::filesystem::path save(const TitleSceneInputs&,uint64_t gpu_frame,uint64_t gpu_order,uint32_t token);
    uint64_t charged_bytes() const;
    uint64_t records() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
// No guest reads, shader-library selection or geometry reinterpretation. All
// adapter inputs, including decoded fetches, partial constants and no-ops, are
// restored. Rebuild with prepare_title_scene_packet(entry.inputs). The frozen
// prepared-frame archive remains the separate before-change output oracle.
TitleSceneArchiveEntry load_title_scene_archive_entry(const std::filesystem::path&);
}
