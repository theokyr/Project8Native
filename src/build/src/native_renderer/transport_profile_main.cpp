#include "packet_fd_transport.h"
#include "title_frame_archive.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#if defined(__linux__)
#include <cerrno>
#include <csignal>
#include <poll.h>
#include <sys/prctl.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

using namespace thps::native_renderer;
namespace {
using Clock=std::chrono::steady_clock;
using Deadline=Clock::time_point;
uint64_t nanoseconds(Clock::duration duration) {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count());
}
void require(bool ok,const char* message) {
    if(!ok)throw std::runtime_error(message);
}
void before_deadline(Deadline deadline) {
    require(Clock::now()<deadline,"Transport benchmark deadline expired");
}
std::string quoted(std::string_view value) {
    constexpr char hex[]="0123456789abcdef";
    std::string result="\"";
    for(unsigned char c:value) {
        if(c=='\"' || c=='\\'){result+='\\';result+=char(c);}
        else if(c<32){result+="\\u00";result+=hex[c>>4];result+=hex[c&15];}
        else result+=char(c);
    }
    result+='\"';return result;
}
void profile_json(std::ostream& out,const PacketTransportProfile& p) {
    out<<'{';bool first=true;
    const auto field=[&](const char* name,uint64_t value) {
        if(!first)out<<',';first=false;out<<'\"'<<name<<"\":"<<value;
    };
#define FIELD(name) field(#name,p.name)
    FIELD(send_packets);FIELD(send_wire_bytes);FIELD(texture_keys);FIELD(texture_key_bytes);
    FIELD(texture_key_memo_hits);FIELD(texture_key_memo_misses);FIELD(texture_key_memo_bypasses);
    FIELD(texture_key_memo_full);FIELD(texture_key_memo_entries);FIELD(texture_key_memo_capacity_bytes);
    FIELD(texture_key_memo_lookup_ns);FIELD(texture_key_ns);FIELD(encode_ns);FIELD(lock_wait_ns);FIELD(memfd_write_ns);FIELD(send_io_ns);
    FIELD(receive_packets);FIELD(receive_wire_bytes);FIELD(receive_wait_ns);FIELD(receive_read_ns);FIELD(decode_ns);
#undef FIELD
    out<<'}';
}
void flush(std::ofstream& out) {
    out.flush();require(bool(out),"Transport benchmark report write failed");
}
std::ofstream report(const std::filesystem::path& path) {
    // C++23 exclusive creation also protects against a file appearing after
    // the directory preflight. No report from an earlier run is replaced.
    std::ofstream out(path,std::ios::out|std::ios::noreplace);
    require(bool(out),"Transport benchmark report already exists or cannot be created");
    return out;
}
void require_absent(const std::filesystem::path& path) {
    std::error_code error;const auto status=std::filesystem::symlink_status(path,error);
    require((!error || error==std::errc::no_such_file_or_directory) &&
            status.type()==std::filesystem::file_type::not_found,
            "Transport benchmark output path already exists or cannot be inspected");
}
std::map<uint64_t,TitleFrameClose> read_closes(const std::filesystem::path& path) {
    require(std::filesystem::file_size(path)<=4*1024*1024,"Transport close log exceeds bound");
    std::ifstream input(path);require(bool(input),"Cannot read retained close log");
    std::map<uint64_t,TitleFrameClose> result;
    std::string line;
    while(std::getline(input,line)) {
        if(line.find_first_not_of(" \t\r")==std::string::npos)continue;
        std::istringstream row(line);std::array<uint64_t,8> values{};std::string trailing;
        for(auto& value:values) {
            std::string token;require(bool(row>>token),"Malformed retained close record");
            const auto parsed=std::from_chars(token.data(),token.data()+token.size(),value,10);
            require(!token.empty() && token.front()>='0' && token.front()<='9' &&
                    parsed.ec==std::errc{} && parsed.ptr==token.data()+token.size(),
                    "Retained close fields must be unsigned decimal integers");
        }
        require(!(row>>trailing),"Trailing retained close record data");
        for(size_t i=4;i<values.size();++i)
            require(values[i]<=std::numeric_limits<uint32_t>::max(),"Retained close field overflow");
        const TitleFrameClose close{values[0],values[1],values[2],values[3],
            {uint32_t(values[4]),uint32_t(values[5])},uint32_t(values[6]),uint32_t(values[7])};
        validate_title_frame_close(close);
        require(result.emplace(close.frame,close).second,"Duplicate frame in retained close log");
    }
    require(input.eof(),"Retained close log read failed");return result;
}
struct Frame {
    std::vector<const DrawPacket*> packets;
    TitleFrameClose close;
};
Frame prepare(const PreparedTitleFrame& archive,const std::map<uint64_t,TitleFrameClose>& closes) {
    Frame result;
    for(const auto* phase:{&archive.scene,&archive.postfx,&archive.ui})
        for(const auto& packet:*phase)result.packets.push_back(&packet);
    require(!result.packets.empty() && result.packets.size()<=4096,"Invalid archive packet count");
    std::sort(result.packets.begin(),result.packets.end(),
        [](const auto* a,const auto* b){return a->draw_id<b->draw_id;});
    const auto found=closes.find(result.packets.front()->frame_id);
    require(found!=closes.end(),"Archive has no exact retained frame close");result.close=found->second;
    FramePacketSequence sequence;uint64_t previous=0;
    for(const auto* packet:result.packets) {
        require(packet->draw_id>previous,"Archive contains duplicate packet orders");
        previous=packet->draw_id;sequence.append(*packet);
    }
    sequence.verify(result.close);return result;
}
#if defined(__linux__)
class ChildGuard {
    pid_t child_;
public:
    explicit ChildGuard(pid_t child):child_(child){}
    ~ChildGuard() {
        if(child_<=0)return;
        ::kill(child_,SIGKILL);
        int status=0;while(::waitpid(child_,&status,0)<0 && errno==EINTR){}
    }
    ChildGuard(const ChildGuard&)=delete;
    ChildGuard& operator=(const ChildGuard&)=delete;
    void finish(Deadline deadline) {
        for(;;) {
            int status=0;const auto waited=::waitpid(child_,&status,WNOHANG);
            if(waited==child_) {
                child_=-1;
                require(WIFEXITED(status) && WEXITSTATUS(status)==0,"Transport sender failed");return;
            }
            if(waited<0) {
                if(errno==EINTR)continue;
                if(errno==ECHILD)child_=-1;
                throw std::runtime_error("Transport sender wait failed");
            }
            before_deadline(deadline);
            ::poll(nullptr,0,1);
        }
    }
};
void send_frames(const std::array<Frame,2>& frames,const std::filesystem::path& socket,
                 const std::filesystem::path& output,bool enabled,bool memo_enabled,Deadline deadline) {
    struct Row {uint64_t copy_ns=0,publication_ns=0,close_wait_ns=0;PacketTransportProfile profile;};
    std::array<Row,2> rows;PacketTransportProfile profile;
    for(size_t index=0;index<frames.size();++index) {
        const auto& frame=frames[index];
        uint64_t copy_ns=0;
        const auto publication_begin=Clock::now();
        for(const auto* source:frame.packets) {
            before_deadline(deadline);
            const auto copy_begin=Clock::now();
            // Match PublishFrameClose: retain the CPU packet, deep-copy the
            // packet vectors, and bind only its output frame alias.
            auto packet=*source;packet.frame_id=frame.close.frame;
            copy_ns+=nanoseconds(Clock::now()-copy_begin);
            publish_packet_fd(packet,socket,enabled?&profile:nullptr,memo_enabled);
        }
        const auto publication_ns=nanoseconds(Clock::now()-publication_begin);
        const auto close_begin=Clock::now();
        const auto reply=publish_frame_close_fd(frame.close,socket,deadline);
        const auto close_wait_ns=nanoseconds(Clock::now()-close_begin);
        require(reply.close==frame.close && reply.disposition==TitleFrameDisposition::not_requested &&
                reply.completed_submission==0,"Transport benchmark received a non-diagnostic reply");
        rows[index]={copy_ns,publication_ns,close_wait_ns,profile};
    }
    // File I/O between close replies would enter the next receiver's wait.
    auto out=report(output);
    for(size_t index=0;index<frames.size();++index) {
        const auto& frame=frames[index];const auto& row=rows[index];
        out<<"{\"schema\":\"thp8_transport_profile_v1\",\"side\":\"sender\",\"profile_enabled\":"
           <<(enabled?"true":"false")<<",\"frame\":"<<frame.close.frame
           <<",\"packets\":"<<frame.packets.size()<<",\"copy_ns\":"<<row.copy_ns
           <<",\"publication_wall_ns\":"<<row.publication_ns<<",\"close_reply_wait_ns\":"<<row.close_wait_ns
           <<",\"reply\":\"not_requested\",\"completed_submission\":0,\"cumulative_profile\":";
        profile_json(out,row.profile);out<<"}\n";
    }
    flush(out);
    out.close();require(bool(out),"Transport sender report close failed");
}
#endif
}

int main(int argc,char** argv) {try {
#if !defined(__linux__)
    (void)argc;(void)argv;throw std::runtime_error("Transport benchmark requires Linux");
#else
    require(argc>=5 && argc<=7,
        "usage: thps_p8_native_transport_profile first.ntf second.ntf title-frame-closes.log existing-output-dir [profile:0|1] [texture-memo:0|1]");
    const bool enabled=argc==5 || std::string_view(argv[5])=="1";
    require(argc==5 || std::string_view(argv[5])=="0" || std::string_view(argv[5])=="1",
            "Profile mode must be 0 or 1");
    const bool memo_enabled=argc<7 || std::string_view(argv[6])=="1";
    require(argc<7 || std::string_view(argv[6])=="0" || std::string_view(argv[6])=="1",
            "Texture memo mode must be 0 or 1");
    const auto directory=std::filesystem::canonical(argv[4]);
    require(std::filesystem::is_directory(directory),"Output path is not an existing directory");
    const auto socket=directory/"packets.sock";
    const auto sender_path=directory/"sender.jsonl",receiver_path=directory/"receiver.jsonl";
    const auto summary_path=directory/"summary.json";
    require(socket.native().size()<sizeof(sockaddr_un{}.sun_path),"Transport socket path is too long");
    for(const auto& path:{socket,sender_path,receiver_path,summary_path})require_absent(path);

    // Loading, decompression, dictionary reconstruction, sorting and source
    // sequence qualification all happen before the transport measurement.
    const std::array<PreparedTitleFrame,2> archives{
        load_title_frame_archive(argv[1]),load_title_frame_archive(argv[2])};
    const auto closes=read_closes(argv[3]);
    const std::array<Frame,2> frames{prepare(archives[0],closes),prepare(archives[1],closes)};
    require(frames[0].close.frame<frames[1].close.frame,"Archive frames must be distinct and increasing");
    std::array<std::vector<DrawPacket>,2> received_frames;
    for(size_t index=0;index<frames.size();++index)received_frames[index].reserve(frames[index].packets.size());
    struct ReceiveRow {uint64_t receive_ns=0,comparison_ns=0;PacketTransportProfile profile;};
    std::array<ReceiveRow,2> rows;
    PacketTransportProfile profile;
    PacketFdReceiver receiver(socket,enabled?&profile:nullptr);
    const auto benchmark_begin=Clock::now();
    const auto deadline=benchmark_begin+std::chrono::seconds(120);
    const pid_t parent=::getpid(),child=::fork();
    require(child>=0,"Transport benchmark fork failed");
    if(child==0) {
        int status=0;
        try {
            require(::prctl(PR_SET_PDEATHSIG,SIGKILL)==0 && ::getppid()==parent,
                    "Transport sender parent lifetime changed");
            send_frames(frames,socket,sender_path,enabled,memo_enabled,deadline);
        } catch(const std::exception& error) {
            std::cerr<<"transport sender: "<<error.what()<<'\n';std::cerr.flush();status=1;
        } catch(...) {
            std::cerr<<"transport sender: unknown failure\n";std::cerr.flush();status=1;
        }
        // The child inherited the listener. Never run its receiver destructor,
        // which would remove the parent's socket. The report was flushed above.
        ::_exit(status);
    }
    // Declared after receiver so failure kills/reaps only our sender before
    // the listener and socket path are retired.
    ChildGuard child_guard(child);
    uint64_t total_packets=0,total_receive_ns=0,total_comparison_ns=0;
    for(size_t index=0;index<frames.size();++index) {
        const auto& expected=frames[index];auto& received=received_frames[index];
        FramePacketSequence sequence;uint64_t previous=0;
        TitleFrameClose close;
        const auto receive_begin=Clock::now();
        for(;;) {
            before_deadline(deadline);
            auto event=receiver.receive_event(deadline);
            require(event.has_value(),"Transport receive deadline expired");
            if(auto* packet=std::get_if<DrawPacket>(&*event)) {
                require(received.size()<expected.packets.size() && packet->frame_id==expected.close.frame &&
                        packet->draw_id>previous,"Transport packet count/frame/order differs");
                previous=packet->draw_id;sequence.append(*packet);received.push_back(std::move(*packet));
            } else {close=std::get<TitleFrameClose>(*event);break;}
        }
        const auto receive_ns=nanoseconds(Clock::now()-receive_begin);
        // The complete frame has arrived. Full payload comparisons do not
        // backpressure the measured publication loop of either frame: the
        // sender starts the next loop only after this close is answered.
        const auto comparison_begin=Clock::now();
        require(close==expected.close,"Received close differs from retained evidence");
        sequence.verify(close);
        require(received.size()==expected.packets.size(),"Received packet count differs from archive");
        for(size_t i=0;i<received.size();++i) {
            before_deadline(deadline);
            if(!same_draw_packet(*expected.packets[i],received[i]))
                throw std::runtime_error("Transport payload differs from archive at order "+
                    std::to_string(expected.packets[i]->draw_id)+" component="+
                    draw_packet_input_difference(*expected.packets[i],received[i]));
        }
        const auto comparison_ns=nanoseconds(Clock::now()-comparison_begin);
        rows[index]={receive_ns,comparison_ns,profile};
        total_packets+=received.size();total_receive_ns+=receive_ns;total_comparison_ns+=comparison_ns;
        receiver.reply_frame_close({close,TitleFrameDisposition::not_requested,0});
    }
    // Preserve both complete frames until transfer has finished; freeing a
    // frame or flushing a report after replying could stall the next sender.
    child_guard.finish(deadline);
    auto out=report(receiver_path);
    for(size_t index=0;index<frames.size();++index) {
        const auto& close=frames[index].close;const auto& row=rows[index];
        out<<"{\"schema\":\"thp8_transport_profile_v1\",\"side\":\"receiver\",\"profile_enabled\":"
           <<(enabled?"true":"false")<<",\"frame\":"<<close.frame<<",\"packets\":"<<received_frames[index].size()
           <<",\"receive_wall_ns\":"<<row.receive_ns<<",\"comparison_ns\":"<<row.comparison_ns
           <<",\"complete_packets_equal\":true,\"sequence_verified\":true,\"reply\":\"not_requested\",\"completed_submission\":0,\"cumulative_profile\":";
        profile_json(out,row.profile);out<<"}\n";
    }
    flush(out);
    out.close();require(bool(out),"Transport receiver report close failed");
    auto summary=report(summary_path);
    summary<<"{\"schema\":\"thp8_transport_profile_v1\",\"cpu_only\":true,\"profile_enabled\":"
           <<(enabled?"true":"false")<<",\"texture_key_memo_enabled\":"<<(memo_enabled?"true":"false")<<",\"frames\":2,\"packets\":"<<total_packets
           <<",\"complete_packets_equal\":true,\"sequence_verified\":true,\"dictionaries_warm_between_frames\":true"
           <<",\"reply\":\"not_requested\",\"completed_submission\":0,\"sender_exit_code\":0"
           <<",\"receive_wall_ns\":"<<total_receive_ns<<",\"comparison_ns\":"<<total_comparison_ns
           <<",\"benchmark_wall_ns\":"<<nanoseconds(Clock::now()-benchmark_begin)
           <<",\"first_archive\":"<<quoted(std::filesystem::absolute(argv[1]).string())
           <<",\"second_archive\":"<<quoted(std::filesystem::absolute(argv[2]).string())
           <<",\"retained_closes\":"<<quoted(std::filesystem::absolute(argv[3]).string())
           <<",\"cumulative_receiver_profile\":";profile_json(summary,profile);summary<<"}\n";flush(summary);
    summary.close();require(bool(summary),"Transport summary close failed");
    std::cout<<"transport profile frames=2 packets="<<total_packets<<" complete_packets_equal=true cpu_only=true\n";
    return 0;
#endif
} catch(const std::exception& error) {
    std::cerr<<"transport profile: "<<error.what()<<'\n';return 1;
}}
