#pragma once
#include "draw_packet.h"
#include "title_frame_close.h"
#include <chrono>
#include <filesystem>
#include <optional>
#include <map>
#include <variant>

namespace thps::native_renderer {

// Optional host-clock observations of the existing transport work. Counters
// are caller-owned and non-atomic; keep the receiver's profile alive until it
// is destroyed, and do not share it with another concurrently active owner.
// Snapshot/reset only after its users stop. A null profile adds no clock reads.
// Wire byte counts cover encoded memfd payloads, excluding socket headers.
// Packet counts/bytes include successful DrawPackets only; timings include
// attempted work, and receive wait/read also include control events/timeouts.
// encode_ns includes texture_key_ns; texture_key_bytes counts full payloads
// actually hashed, including sent-dictionary hits when no memo entry applies.
// Memo hits skip hashing only immutable shared payloads with the same complete
// descriptor, control-block ownership and vector address. Entry/capacity counts
// are the current snapshot; lookup time is included in encode_ns.
struct PacketTransportProfile {
    uint64_t send_packets=0,send_wire_bytes=0,texture_keys=0,texture_key_bytes=0;
    uint64_t texture_key_ns=0,encode_ns=0,lock_wait_ns=0,memfd_write_ns=0,send_io_ns=0;
    uint64_t texture_key_memo_hits=0,texture_key_memo_misses=0,texture_key_memo_bypasses=0;
    uint64_t texture_key_memo_full=0,texture_key_memo_entries=0,texture_key_memo_capacity_bytes=0;
    uint64_t texture_key_memo_lookup_ns=0;
    uint64_t receive_packets=0,receive_wire_bytes=0,receive_wait_ns=0,receive_read_ns=0,decode_ns=0;
};

// Linux-only anonymous-memory packet transport. Payload bytes live in memfd
// objects and the Unix socket carries ownership of the descriptor, never a
// pathname to packet storage.
bool packet_fd_transport_available(const std::filesystem::path& socket_path) noexcept;
void publish_packet_fd(const DrawPacket& packet,const std::filesystem::path& socket_path,
    PacketTransportProfile* profile=nullptr,bool texture_key_memo=true);
// The publisher retains its close connection until the matching receiver
// reply, peer exit, cancellation or deadline. Cancellation only releases this
// transport wait; the title's existing termination safe points own unwinding.
TitleFrameReply publish_frame_close_fd(const TitleFrameClose&,const std::filesystem::path& socket_path,
    std::chrono::steady_clock::time_point deadline,bool (*canceled)() noexcept=nullptr);
using TitleStreamEvent=std::variant<DrawPacket,TitleFrameClose>;

class PacketFdReceiver {
public:
    explicit PacketFdReceiver(const std::filesystem::path& socket_path,PacketTransportProfile* profile=nullptr);
    ~PacketFdReceiver();
    PacketFdReceiver(const PacketFdReceiver&)=delete;
    PacketFdReceiver& operator=(const PacketFdReceiver&)=delete;
    std::optional<DrawPacket> receive(std::chrono::steady_clock::time_point deadline);
    std::optional<TitleStreamEvent> receive_event(std::chrono::steady_clock::time_point deadline);
    void reply_frame_close(const TitleFrameReply&);
private:
    int socket_=-1;
    int close_peer_=-1;
    std::optional<TitleFrameClose> pending_close_;
    void abandon_close() noexcept;
    std::filesystem::path path_;
    PacketTransportProfile* profile_=nullptr;
    std::map<std::pair<std::uint64_t,std::uint64_t>,std::shared_ptr<const std::vector<std::uint8_t>>> texture_cache_;
};

}
