#include "pass_queue.h"
#include <limits>
#include <unordered_set>
namespace thps::native_renderer {
namespace {
size_t storage(const std::vector<DrawPacket>& packets) {
    // Charge retained capacity, including nested arrays, not just logical size.
    size_t bytes=0;
    auto add=[&](const auto& vector) {
        if(vector.capacity()>(std::numeric_limits<size_t>::max()-bytes)/sizeof(vector[0]))
            throw Error(ErrorCode::invalid_input,"Pass storage overflow");
        bytes+=vector.capacity()*sizeof(vector[0]);
    };
    add(packets);
    std::unordered_set<const void*> shared_textures;
    for(const auto& p:packets) {
        add(p.vertices);add(p.indices);add(p.initial_color);add(p.initial_depth);
        add(p.vertex_constants);add(p.pixel_constants);add(p.textures);
        for(const auto* shader:{&p.vertex_shader,&p.pixel_shader}) {
            add(shader->spirv);add(shader->source_words);add(shader->specialization);
        }
        for(const auto& texture:p.textures) if(!texture.shared_rgba || shared_textures.insert(texture.shared_rgba.get()).second) {
            const auto payload=texture.bytes();bytes+=payload.size();
        }
    }
    return bytes;
}
}
OwnedPassQueue::OwnedPassQueue(size_t passes,size_t bytes):max_passes_(passes),max_bytes_(bytes) {
    if(!passes || passes>64 || !bytes || bytes>256*1024*1024)
        throw Error(ErrorCode::invalid_input,"Invalid pass queue limits");
}
uint64_t OwnedPassQueue::enqueue(std::vector<DrawPacket>& packets,bool continuation) {
    std::lock_guard lock(mutex_);
    if(failed_) throw Error(ErrorCode::device_lost,"Native pass queue is terminal");
    if(closed_) throw Error(ErrorCode::closed,"Native pass queue is closed");
    validate_pass(packets,!continuation);
    const auto& first=packets.front();
    if(!first.frame_id || !first.draw_id || !first.resource_generation || !next_ ||
       first.frame_id<frame_ || (first.frame_id==frame_ && first.draw_id<=draw_))
        throw Error(ErrorCode::invalid_input,"Missing or unordered native pass identity");
    if(continuation && (!frame_ || first.frame_id!=frame_ || first.width!=width_ ||
       first.height!=height_ || first.samples!=samples_))
        throw Error(ErrorCode::invalid_input,"Native pass continuation has no matching predecessor");
    const auto bytes=storage(packets);
    if(passes_>=max_passes_ || bytes>max_bytes_-bytes_)
        throw Error(ErrorCode::backpressure,"Native pass queue capacity exhausted");
    // Allocate every queue node before moving producer storage.
    auto pass=std::make_unique<Pass>();
    pending_.push_back(std::move(pass));
    auto& accepted=*pending_.back();
    accepted.bytes=bytes;accepted.sequence=next_++;accepted.continuation=continuation;
    frame_=first.frame_id;draw_=packets.back().draw_id;
    width_=first.width;height_=first.height;samples_=first.samples;
    accepted.draws.swap(packets);
    ++passes_;bytes_+=bytes;
    return accepted.sequence;
}
std::optional<Image> OwnedPassQueue::consume_next(const Executor& executor) {
    if(!executor) throw Error(ErrorCode::invalid_input,"Missing native pass executor");
    std::unique_ptr<Pass> pass;
    {
        std::lock_guard lock(mutex_);
        if(failed_) throw Error(ErrorCode::device_lost,"Native pass queue is terminal");
        if(executing_ || (consumer_!=std::thread::id{} && consumer_!=std::this_thread::get_id()))
            throw Error(ErrorCode::invalid_input,"Native pass queue has another consumer");
        if(pending_.empty()) return {};
        consumer_=std::this_thread::get_id();executing_=true;
        pass=std::move(pending_.front());pending_.pop_front();
    }
    try {
        auto image=executor(pass->draws,pass->continuation);
        std::lock_guard lock(mutex_);
        bytes_-=pass->bytes;--passes_;completed_=pass->sequence;executing_=false;
        // Destroy storage before releasing capacity to a concurrent producer.
        pass.reset();
        return image;
    } catch(...) {
        std::lock_guard lock(mutex_);
        failed_=true;closed_=true;executing_=false;
        pending_.clear();pass.reset();bytes_=0;passes_=0;
        throw;
    }
}
std::optional<Image> OwnedPassQueue::render_next(RenderSession& session) {
    return consume_next([&](std::span<const DrawPacket> draws,bool continuation) {
        return session.render_pass(draws,continuation);
    });
}
void OwnedPassQueue::close() {std::lock_guard lock(mutex_);closed_=true;}
OwnedPassQueue::Status OwnedPassQueue::status() const {
    std::lock_guard lock(mutex_);return {passes_,bytes_,completed_,closed_,failed_,executing_};
}
}
