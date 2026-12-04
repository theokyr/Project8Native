#include "native_renderer/capture_transport_cleanup.h"
#include <fstream>
#include <iostream>
#include <map>
#include <unistd.h>

int main() {
    auto name=(std::filesystem::temp_directory_path()/"thp8-transport-cleanup-XXXXXX").string();
    if(!mkdtemp(name.data()))return 1;
    const std::filesystem::path root=name;
    try {
        std::filesystem::create_directory(root/"packets");
        std::filesystem::create_directory(root/"original-scene-inputs");
        const std::map<std::string,std::string> evidence={
            {"packets/frame-11.json","{\"frame\":11,\"draws\":[{\"order\":1,\"indexed\":true,\"scene_input_joined\":true}]}\n"},
            {"packets/frame-12.json.pending","unfinished census must remain diagnosable"},
            {"packets/unrecognized.bin","unknown evidence"},
            {"original-scene-inputs/frame-11-draw-1.nsi","retained original"},
            {"frame.ntf","prepared output"},
            {"native-frame.ppm","native proof"}};
        for(const auto& [path,contents]:evidence)std::ofstream(root/path)<<contents;
        const std::string packets[]={"live-scene.ndraw","packets/frame-11-draw-1.ntp",
            "packets/frame-11-clear-2.ntc","packets/legacy.ndraw"};
        for(const auto& path:packets)std::ofstream(root/path)<<"transport";
        std::filesystem::create_directory(root/"packets/directory.ntp");
        std::filesystem::create_symlink(root/"frame.ntf",root/"packets/link.ntp");
        thps::native_renderer::remove_title_transport_files(root);
        for(const auto& path:packets)if(std::filesystem::exists(root/path))throw std::runtime_error("transport not removed");
        for(const auto& [path,expected]:evidence) {
            std::ifstream input(root/path);const std::string actual((std::istreambuf_iterator<char>(input)),{});
            if(actual!=expected)throw std::runtime_error("capture evidence removed or changed: "+path);
        }
        if(!std::filesystem::is_directory(root/"packets/directory.ntp") ||
           !std::filesystem::is_symlink(root/"packets/link.ntp"))throw std::runtime_error("non-file removed");
        thps::native_renderer::remove_title_transport_files(root); // Repeated cleanup preserves the same evidence.
        std::filesystem::remove_all(root);
        std::cout<<"transport cleanup: four payloads removed; six evidence files and two non-files preserved\n";
        return 0;
    } catch(const std::exception& error) {
        std::cerr<<error.what()<<'\n';std::filesystem::remove_all(root);return 1;
    }
}
