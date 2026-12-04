#include "native_renderer/live_title_renderer.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

int main() {
#if !defined(__linux__)
    return 0;
#else
    const auto root=std::filesystem::temp_directory_path()/
        ("thp8-stop-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const char* previous=std::getenv("THPS_NATIVE_ACQUIRE_SECONDS");
    const bool had_previous=previous;
    const std::string saved=previous?previous:"";
    setenv("THPS_NATIVE_ACQUIRE_SECONDS","0",1);
    int failures=0;
    // Both failures happen before GPU creation: invalid acquisition policy
    // after opening a socket, and an overlong socket path before opening it.
    for(const auto& directory:{root,root/std::string(100,'x')}) {
        std::string program="native-test",mode="--coordinate-live-title";
        std::string path=directory.string(),receipt=(directory/"receipt.json").string(),shaders=path;
        char* args[]={program.data(),mode.data(),path.data(),receipt.data(),shaders.data()};
        const auto result=thps::native_renderer::native_replay_main(5,args);
        std::ifstream stop(directory/"live-stop.json");
        std::string reason((std::istreambuf_iterator<char>(stop)),{});
        if(result!=1 || reason!="{\"reason\":\"native coordinator failed\"}\n" ||
           std::filesystem::exists(receipt) || std::filesystem::exists(directory/"native-packets.sock")) ++failures;
    }
    if(had_previous)setenv("THPS_NATIVE_ACQUIRE_SECONDS",saved.c_str(),1);
    else unsetenv("THPS_NATIVE_ACQUIRE_SECONDS");
    std::filesystem::remove_all(root);
    std::cout<<"native coordinator failure cleanup failures="<<failures<<'\n';
    return failures?1:0;
#endif
}
