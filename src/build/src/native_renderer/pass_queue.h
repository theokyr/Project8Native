#pragma once
#include "renderer.h"
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
namespace thps::native_renderer {
// Owns queued and executing CPU payloads. Producers supply actual frame/draw/
// generation identities and initial samples; the queue never invents them.
class OwnedPassQueue {
public:
    explicit OwnedPassQueue(size_t max_passes=8,size_t max_bytes=256*1024*1024);
    // Success empties packets. Every rejection leaves producer ownership intact.
    uint64_t enqueue(std::vector<DrawPacket>& packets,bool continuation=false);
    // Only one consumer thread is admitted. Executor must return only after the
    // GPU fence (or terminal teardown); borrowed input spans cannot escape it.
    using Executor=std::function<Image(std::span<const DrawPacket>,bool)>;
    std::optional<Image> consume_next(const Executor& executor);
    std::optional<Image> render_next(RenderSession& session);
    void close(); // Reject new work, drain previously accepted work.
    struct Status {size_t passes,bytes;uint64_t completed;bool closed,failed,executing;};
    Status status() const;
private:
    struct Pass {std::vector<DrawPacket> draws;size_t bytes=0;uint64_t sequence=0;bool continuation=false;};
    mutable std::mutex mutex_;
    std::deque<std::unique_ptr<Pass>> pending_;
    size_t max_passes_,max_bytes_,passes_=0,bytes_=0;
    uint64_t next_=1,completed_=0,frame_=0,draw_=0;
    uint32_t width_=0,height_=0,samples_=0;
    bool closed_=false,failed_=false,executing_=false;
    std::thread::id consumer_;
};
}
