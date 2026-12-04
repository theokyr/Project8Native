#include "native_renderer/title_constants_capture.h"
#include "native_renderer/renderer.h"
#include <chrono>
#include <fstream>
#include <iostream>
using namespace thps::native_renderer;
int main() {
    const auto path=std::filesystem::temp_directory_path()/("thp8-defaults-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Cleanup {std::filesystem::path path;~Cleanup(){std::filesystem::remove(path);}} cleanup{path};
    std::vector<uint8_t> data{'T','H','P','8','S','D','0','1'};
    auto put=[&](uint32_t v){for(int s:{0,8,16,24})data.push_back(uint8_t(v>>s));};
    for(uint32_t v:{1u,2u,3u,0xe0000000u,12u,1u})put(v);
    data.resize(32+4096+156,0); // Authored dummy bank and code; never submitted.
    const uint8_t records[]={0,255,0,4,0,0,0,32,0,0,0,0};data.insert(data.end(),std::begin(records),std::end(records));
    put(0x1020);put(16);
    const uint8_t values[]={0x3f,0x80,0,0,0xbf,0x80,0,0,0,0,0,0,0,0,0,0};data.insert(data.end(),std::begin(values),std::end(values));
    auto save=[&](const auto& bytes){std::ofstream f(path,std::ios::binary);f.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());};
    save(data);auto result=load_title_constants_capture(path);int failures=0;
    if(result.vertex(255)!=std::array<uint32_t,4>{0x3f800000,0xbf800000,0,0})++failures;
    auto reject=[&](auto bytes){save(bytes);try{load_title_constants_capture(path);++failures;}catch(const Error&) {}};
    auto bad=data;bad.pop_back();reject(bad);
    bad=data;bad.push_back(0);reject(bad);
    bad=data;bad[0]='X';reject(bad);
    bad=data;bad[28]=2;reject(bad);
    bad=data;bad[32+4096+156+12]=0;reject(bad); // Wrong physical source address.
    std::cout<<"title constant capture failures="<<failures<<'\n';return failures?1:0;
}
