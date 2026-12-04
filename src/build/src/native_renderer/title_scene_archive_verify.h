#pragma once
#include "title_scene_archive.h"
#include "live_title_renderer.h"
namespace thps::native_renderer {
// Independent completed-census/consumption witnesses, supplied by the capture
// supervisor. A prepared frame cannot enumerate its clipped-away no-ops.
struct TitleSceneArchiveWitness {
    uint64_t order=0;
    uint32_t token=0;
    TitleFrameIdentity cpu_frame;
    uint64_t cpu_call=0,cpu_order=0,vertex_source=0,pixel_source=0;
    uint32_t no_op=0,had_packet=0,primitive=0,index_count=0,index_element=0,index_endian=0;
    uint64_t vertex_fingerprint=0,pixel_fingerprint=0,index_fingerprint=0,position_fingerprint=0,attribute_fingerprint=0;
};
struct TitleSceneArchiveVerification {uint64_t frame=0,records=0,packets=0,no_ops=0;};
TitleSceneArchiveVerification verify_title_scene_archive_frame(const std::filesystem::path& directory,
    const PreparedTitleFrame&,uint64_t frame,std::span<const TitleSceneArchiveWitness>);
// Strict bounded THP8SCENE1 witness table; no GPU initialization or guest reads.
TitleSceneArchiveVerification verify_title_scene_archive_files(const std::filesystem::path& archive,
    const std::filesystem::path& directory,const std::filesystem::path& witnesses);
}
