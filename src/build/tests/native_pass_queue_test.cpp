#include "native_renderer/pass_queue.h"
#include <future>
#include <iostream>
using namespace thps::native_renderer;
static DrawPacket draw(uint64_t id=1) {
    DrawPacket p;p.frame_id=1;p.draw_id=id;p.resource_generation=1;
    p.width=p.height=1;p.stride=28;p.vertices.resize(84);p.indices={0,1,2};
    p.initial_color={1,2,3,255};p.initial_depth={1};p.viewport={0,0,1,1,0,1};p.scissor={0,0,1,1};
    p.vertex_shader.spirv=p.pixel_shader.spirv={0x07230203,0x10000,0,1,0};return p;
}
int main() {
    int failures=0;
    auto reject=[&](ErrorCode expected,auto action) {
        try {action();++failures;} catch(const Error& e) {if(e.code!=expected) ++failures;}
    };
    auto executor=[](std::span<const DrawPacket>,bool) {return Image{};};
    OwnedPassQueue queue(1,1024*1024);
    std::vector<DrawPacket> first{draw()},second{draw(2)};
    second[0].initial_color.clear();second[0].initial_depth.clear();
    reject(ErrorCode::invalid_input,[&]{queue.enqueue(second,true);});
    auto invalid=first;invalid[0].indices[0]=9;
    reject(ErrorCode::invalid_input,[&]{queue.enqueue(invalid);});
    if(invalid.empty() || invalid[0].indices[0]!=9) ++failures;
    const auto* vertex_storage=first[0].vertices.data();
    if(queue.enqueue(first)!=1 || !first.empty()) ++failures;
    const auto charged=queue.status().bytes;
    std::promise<void> started,release;
    auto released=release.get_future();
    auto worker=std::async(std::launch::async,[&] {
        queue.consume_next([&](auto draws,bool continuation) {
            started.set_value();
            if(continuation || draws[0].vertices.data()!=vertex_storage) throw std::runtime_error("ownership copy/order");
            released.wait();return Image{};
        });

    });
    started.get_future().wait();
    if(!queue.status().executing || queue.status().bytes!=charged || queue.status().passes!=1) ++failures;
    reject(ErrorCode::backpressure,[&]{queue.enqueue(second,true);});
    reject(ErrorCode::invalid_input,[&]{queue.consume_next(executor);});
    if(second.empty()) ++failures;
    release.set_value();worker.get();
    if(queue.status().bytes || queue.status().passes || queue.status().completed!=1) ++failures;
    if(queue.enqueue(second,true)!=2 || !second.empty()) ++failures;
    reject(ErrorCode::invalid_input,[&]{queue.consume_next(executor);}); // Consumer remains bound.
    queue.close();
    auto later=std::vector<DrawPacket>{draw(3)};
    reject(ErrorCode::closed,[&]{queue.enqueue(later);});
    // Independent queue: ordered continuation and closed-queue draining.
    OwnedPassQueue ordered;auto a=std::vector<DrawPacket>{draw()};auto b=std::vector<DrawPacket>{draw(2)};
    b[0].initial_color.clear();b[0].initial_depth.clear();
    ordered.enqueue(a);ordered.enqueue(b,true);
    auto stale=std::vector<DrawPacket>{draw(2)};
    reject(ErrorCode::invalid_input,[&]{ordered.enqueue(stale);});
    ordered.close();unsigned calls=0;
    while(ordered.consume_next([&](auto draws,bool continuation) {
        if(draws[0].draw_id!=++calls || continuation!=(calls==2)) ++failures;
        return Image{};
    })) {}
    if(calls!=2 || ordered.status().completed!=2 || ordered.status().bytes) ++failures;
    // An executor failure terminates dependent queued work without replay.
    OwnedPassQueue failed;a={draw()};b={draw(2)};failed.enqueue(a);failed.enqueue(b);
    reject(ErrorCode::submit,[&]{failed.consume_next([](auto,bool)->Image {throw Error(ErrorCode::submit,"injected");});});
    if(!failed.status().failed || failed.status().passes || failed.status().completed) ++failures;
    reject(ErrorCode::device_lost,[&]{failed.consume_next(executor);});
    reject(ErrorCode::device_lost,[&]{failed.enqueue(later);});
    // Spare capacity is owned memory too and must not bypass the byte budget.
    OwnedPassQueue small(2,4096);a={draw()};a[0].vertices.reserve(8192);
    reject(ErrorCode::backpressure,[&]{small.enqueue(a);});
    if(a.empty() || a[0].vertices.capacity()<8192) ++failures;
    std::cout<<"native pass queue failures="<<failures<<'\n';return failures?1:0;
}
