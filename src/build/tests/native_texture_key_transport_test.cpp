#include "native_renderer/packet_fd_transport.h"
#include "native_renderer/renderer.h"
#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <utility>
#if defined(__linux__)
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

using namespace thps::native_renderer;
namespace {
void require(bool ok,const char* message) {if(!ok)throw std::runtime_error(message);}
#if defined(__linux__)
constexpr uint64_t fd16=0x3631444638504854ull;
class Fd {
public:
    explicit Fd(int fd=-1):value(fd){}
    ~Fd(){if(value>=0)::close(value);}
    Fd(const Fd&)=delete;
    Fd& operator=(const Fd&)=delete;
    int value;
};
struct TemporaryDirectory {
    std::filesystem::path path;
    TemporaryDirectory() {
        auto pattern=(std::filesystem::temp_directory_path()/"thp8-memo-wire-XXXXXX").string();
        std::vector<char> name(pattern.begin(),pattern.end());name.push_back(0);
        require(::mkdtemp(name.data())!=nullptr,"Cannot create memo wire fixture directory");path=name.data();
    }
    ~TemporaryDirectory(){std::error_code ignored;std::filesystem::remove_all(path,ignored);}
};
struct Wire {
    std::array<uint8_t,32> header{};
    std::vector<uint8_t> payload;
    bool operator==(const Wire&) const=default;
};
void readable(int fd) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    for(;;) {
        const auto left=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-std::chrono::steady_clock::now()).count();
        require(left>0,"Memo wire fixture receive timeout");
        pollfd event{fd,POLLIN,0};const int ready=::poll(&event,1,int(left));
        if(ready<0 && errno==EINTR)continue;
        require(ready>0 && (event.revents&POLLIN),"Memo wire fixture socket not readable");return;
    }
}
// One tiny SCM_RIGHTS message is sent before each receive, so the listener
// backlog cannot fill. No thread/child survives a failure or needs joining.
class Listener {
    std::filesystem::path path_;
    Fd socket_;
public:
    explicit Listener(const std::filesystem::path& path)
        :path_(path),socket_(::socket(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC|SOCK_NONBLOCK,0)) {
        require(socket_.value>=0,"Memo wire fixture socket creation");
        sockaddr_un target{};target.sun_family=AF_UNIX;const auto text=path.string();
        require(text.size()<sizeof(target.sun_path),"Memo wire fixture socket path");
        std::memcpy(target.sun_path,text.c_str(),text.size()+1);
        require(::bind(socket_.value,reinterpret_cast<sockaddr*>(&target),sizeof(target))==0 &&
                ::listen(socket_.value,1)==0,"Memo wire fixture listen");
    }
    ~Listener(){std::error_code ignored;std::filesystem::remove(path_,ignored);}
    Wire receive() {
        readable(socket_.value);Fd peer(::accept4(socket_.value,nullptr,nullptr,SOCK_CLOEXEC|SOCK_NONBLOCK));
        require(peer.value>=0,"Memo wire fixture accept");readable(peer.value);
        Wire result;std::array<char,CMSG_SPACE(sizeof(int))> control{};
        iovec iov{result.header.data(),result.header.size()};msghdr message{};
        message.msg_iov=&iov;message.msg_iovlen=1;message.msg_control=control.data();message.msg_controllen=control.size();
        const auto count=::recvmsg(peer.value,&message,MSG_DONTWAIT|MSG_CMSG_CLOEXEC);
        const auto* rights=CMSG_FIRSTHDR(&message);
        require(rights && rights->cmsg_level==SOL_SOCKET && rights->cmsg_type==SCM_RIGHTS &&
                rights->cmsg_len==CMSG_LEN(sizeof(int)),"Memo wire fixture descriptor rights");
        int memory=-1;std::memcpy(&memory,CMSG_DATA(rights),sizeof(memory));Fd owned(memory);
        require(count==ssize_t(result.header.size()) && !(message.msg_flags&(MSG_TRUNC|MSG_CTRUNC)),
                "Memo wire fixture truncated socket header");
        uint64_t magic=0;std::memcpy(&magic,result.header.data(),sizeof(magic));
        require(magic==fd16,"Memo wire fixture socket schema changed");
        struct stat state{};
        require(::fstat(memory,&state)==0 && state.st_size>0 && state.st_size<=65536,"Memo wire fixture payload size");
        result.payload.resize(size_t(state.st_size));size_t offset=0;
        while(offset<result.payload.size()) {
            const auto read=::pread(memory,result.payload.data()+offset,result.payload.size()-offset,off_t(offset));
            if(read<0 && errno==EINTR)continue;
            require(read>0,"Memo wire fixture payload read");offset+=size_t(read);
        }
        return result;
    }
};
// Independent, bounded FD16 prefix reader. It reaches the texture key and
// payload flag without using the production decoder or memo helper.
struct Reader {
    const std::vector<uint8_t>& bytes;size_t offset=0;
    void skip(size_t count) {require(count<=bytes.size()-offset,"Memo wire prefix bounds");offset+=count;}
    template<class T>T scalar() {
        require(sizeof(T)<=bytes.size()-offset,"Memo wire scalar bounds");T value;
        std::memcpy(&value,bytes.data()+offset,sizeof(value));offset+=sizeof(value);return value;
    }
    void vector(size_t stride) {
        const auto count=scalar<uint64_t>();require(count<=(bytes.size()-offset)/stride,"Memo wire vector bounds");
        skip(size_t(count)*stride);
    }
};
struct TextureWire {std::array<uint64_t,2> key;bool present;std::vector<uint8_t> bytes;};
TextureWire texture_wire(const Wire& wire) {
    Reader r{wire.payload};require(r.scalar<uint64_t>()==fd16,"Memo wire payload schema changed");
    r.skip(4+3*8+4*4+6*4+4*4+8*4+256*4); // ABI, identity, target and viewport state.
    r.skip(5*4+6*4+2*4); // Flags, comparisons, alpha/write mask, blend and stencil.
    const auto clear=r.scalar<uint32_t>();require(clear<=1,"Memo wire clear flag");if(clear)r.skip(12);
    for(size_t stride:{1u,4u,16u,16u,1u,4u})r.vector(stride);
    for(unsigned shader=0;shader<2;++shader){r.skip(8);r.vector(4);r.vector(4);r.vector(8);}
    require(r.scalar<uint32_t>()==1,"Memo wire fixture must have one texture");r.skip(8*4);
    TextureWire result{{r.scalar<uint64_t>(),r.scalar<uint64_t>()},false,{}};
    const auto present=r.scalar<uint32_t>();require(present<=1,"Memo wire texture payload flag");result.present=present;
    if(present) {
        const auto count=r.scalar<uint64_t>();require(count<=r.bytes.size()-r.offset,"Memo wire texture bytes");
        result.bytes.assign(r.bytes.begin()+r.offset,r.bytes.begin()+r.offset+size_t(count));
    }
    return result;
}
DrawPacket packet() {
    DrawPacket p;p.abi=DrawPacket::Abi::retail_ui_v1;p.frame_id=77;p.draw_id=201;p.resource_generation=9;
    p.width=p.height=1;p.stride=28;p.vertices.resize(112);p.indices={0,1,3,3,1,2};
    const uint32_t one=0x3f800000,color=0xff804020;
    for(size_t i=0;i<p.vertices.size();i+=28) {
        std::memcpy(p.vertices.data()+i+12,&one,4);std::memcpy(p.vertices.data()+i+16,&color,4);
    }
    p.viewport={0,0,1,1,0,1};p.scissor={0,0,1,1};p.ndc_scale={1,-1,1,0};
    p.vertex_shader.source_hash=1;p.pixel_shader.source_hash=2;
    p.vertex_shader.source_words={1};p.pixel_shader.source_words={2};
    p.vertex_shader.spirv=p.pixel_shader.spirv={0x07230203,0x10000,0,1,0};
    TexturePacket t;t.width=t.height=1;t.row_bytes=4;
    t.shared_rgba=std::make_shared<const std::vector<uint8_t>>(std::initializer_list<uint8_t>{1,2,3,4});
    p.textures.push_back(std::move(t));return p;
}
std::vector<Wire> capture(const std::vector<DrawPacket>& packets,const std::filesystem::path& path,
                          bool memo,PacketTransportProfile& profile) {
    Listener listener(path);std::vector<Wire> result;
    for(const auto& p:packets){publish_packet_fd(p,path,&profile,memo);result.push_back(listener.receive());}
    return result;
}
#endif
}
int main() {try {
#if !defined(__linux__)
    return 0;
#else
    TemporaryDirectory root;std::vector<DrawPacket> packets;
    auto p=packet();packets.push_back(p);++p.draw_id;packets.push_back(p);
    ++p.draw_id;p.textures[0].min_filter=TexturePacket::Filter::linear;packets.push_back(p);
    ++p.draw_id;packets.push_back(p);
    ++p.draw_id;p.textures[0].min_filter=TexturePacket::Filter::nearest;
    p.textures[0].shared_rgba.reset();p.textures[0].rgba={17,2,3,4};packets.push_back(p);
    ++p.draw_id;p.textures[0].rgba[0]=18;packets.push_back(p);
    PacketTransportProfile off,on;
    const auto expected=capture(packets,root.path/"off.sock",false,off);
    const auto actual=capture(packets,root.path/"on.sock",true,on);
    require(actual==expected,"Memo changed FD16 header or encoded bytes");
    require(off.send_packets==6 && on.send_packets==6 && off.send_wire_bytes==on.send_wire_bytes &&
            off.texture_keys==6 && off.texture_key_bytes==24 && on.texture_keys==4 && on.texture_key_bytes==16 &&
            on.texture_key_memo_hits==2 && on.texture_key_memo_misses==2 && on.texture_key_memo_bypasses==2,
            "Memo wire fixture did not exercise expected hits/rekeys/bypasses");
    std::vector<TextureWire> textures;for(const auto& wire:actual)textures.push_back(texture_wire(wire));
    for(size_t i=0;i<textures.size();++i) {
        const bool payload=i!=1 && i!=3;
        require(textures[i].present==payload,"Warm FD16 packet failed to reference its prior payload");
        const std::vector<uint8_t> bytes{i==4?uint8_t(17):i==5?uint8_t(18):uint8_t(1),2,3,4};
        require(textures[i].bytes==(payload?bytes:std::vector<uint8_t>{}),"FD16 payload bytes differ from authored texture");
    }
    require(textures[0].key==textures[1].key && textures[2].key==textures[3].key &&
            textures[0].key!=textures[2].key && textures[0].key!=textures[4].key &&
            textures[4].key!=textures[5].key,"Descriptor or inline payload change failed to rekey");

    // Encode may memoize the immutable key before connect fails. Successful
    // publication alone may commit the sent dictionary: retry still owns data.
    const auto retry_path=root.path/"retry.sock";PacketTransportProfile retry;
    bool rejected=false;
    try{publish_packet_fd(packets[0],retry_path,&retry,true);}
    catch(const Error& error){rejected=error.code==ErrorCode::closed;}
    require(rejected && retry.send_packets==0 && retry.texture_keys==1,
            "Missing receiver did not fail after computing the texture key");
    const auto recovered=capture({packets[0]},retry_path,true,retry);
    require(recovered.size()==1 && recovered[0]==expected[0] && texture_wire(recovered[0]).present &&
            retry.send_packets==1 && retry.texture_keys==1 && retry.texture_key_memo_hits==1,
            "Failed send committed a payload reference or lost the reusable immutable key");
    std::cout<<"native texture key transport exact_fd16=true warm_reference=true descriptor_rekey=true "
               "inline_mutation=true failed_send_retry=true\n";
    return 0;
#endif
}catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}}
