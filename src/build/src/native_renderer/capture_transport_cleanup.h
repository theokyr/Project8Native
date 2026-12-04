#pragma once
#include <filesystem>

namespace thps::native_renderer {
// Run only after the producer's capture-stopped acknowledgement. Completed
// frame JSON is independent GPU census evidence, not a transport packet.
inline void remove_title_transport_files(const std::filesystem::path& root) {
    const auto regular=[](const auto& entry) {
        return std::filesystem::is_regular_file(entry.symlink_status());
    };
    for(const auto& entry:std::filesystem::directory_iterator(root))
        if(regular(entry) && entry.path().extension()==".ndraw")std::filesystem::remove(entry.path());
    const auto packets=root/"packets";
    if(!std::filesystem::is_directory(std::filesystem::symlink_status(packets)))return;
    for(const auto& entry:std::filesystem::directory_iterator(packets)) {
        const auto extension=entry.path().extension();
        if(regular(entry) && (extension==".ndraw" || extension==".ntp" || extension==".ntc"))
            std::filesystem::remove(entry.path());
    }
}
}
