#include "native_renderer/packet_fd_transport.h"
#include "native_renderer/renderer.h"
#include <chrono>
#include <cstring>
#include <future>
#include <iostream>
#include <algorithm>
#include <atomic>
#if defined(__linux__)
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <cerrno>
#endif

using namespace thps::native_renderer;
namespace { std::atomic_bool canceled=false; }
int main() {
#if !defined(__linux__)
    return 0;
#else
    int failures=0;const auto root=std::filesystem::temp_directory_path()/("thp8-fd-transport-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directory(root);const auto socket=root/"packets.sock";PacketFdReceiver receiver(socket);
    DrawPacket p;p.abi=DrawPacket::Abi::retail_ui_v1;p.frame_id=77;p.draw_id=201;p.resource_generation=9;p.width=p.height=1;p.stride=28;
    p.vertices.resize(112);p.indices={0,1,3,3,1,2};const uint32_t one=0x3f800000,color=0xff804020;
    for(size_t i=0;i<p.vertices.size();i+=28){std::memcpy(p.vertices.data()+i+12,&one,4);std::memcpy(p.vertices.data()+i+16,&color,4);}
    p.viewport={0,0,1,1,0,1};p.scissor={0,0,1,1};p.ndc_scale={1,-1,1,0};p.vertex_constants.resize(256);p.vertex_constants[255]={one,0xbf800000,0,0};
    p.vertex_shader.source_hash=1;p.pixel_shader.source_hash=2;p.vertex_shader.source_words={1};p.pixel_shader.source_words={2};p.vertex_shader.spirv=p.pixel_shader.spirv={0x07230203,0x10000,0,1,0};
    TexturePacket texture;texture.width=texture.height=1;texture.row_bytes=4;texture.rgba={1,2,3,4};p.textures.push_back(texture);
    for(uint32_t i=0;i<p.gamma_ramp_256.size();++i)p.gamma_ramp_256[i]=i|(i<<10)|(i<<20);
    auto pending=std::async(std::launch::async,[&]{return receiver.receive(std::chrono::steady_clock::now()+std::chrono::seconds(2));});
    if(!packet_fd_transport_available(socket))++failures;publish_packet_fd(p,socket);auto copy=pending.get();
    if(!copy||!same_draw_packet(p,*copy))++failures;
    ++p.draw_id;auto repeated=std::async(std::launch::async,[&]{return receiver.receive(std::chrono::steady_clock::now()+std::chrono::seconds(2));});
    publish_packet_fd(p,socket);auto reference=repeated.get();
    if(!reference||!same_draw_packet(p,*reference)||!copy||copy->textures.size()!=1||
       !copy->textures[0].shared_rgba||reference->textures[0].shared_rgba!=copy->textures[0].shared_rgba)++failures;
    {
        auto mipped=p;++mipped.draw_id;auto& t=mipped.textures[0];t.width=t.height=4;t.row_bytes=16;
        t.rgba.resize(84);t.mip_filter=TexturePacket::Filter::linear;t.max_anisotropy=4;
        t.mips={{2,2,8,64},{1,1,4,80}};
        auto received=std::async(std::launch::async,[&]{return receiver.receive(std::chrono::steady_clock::now()+std::chrono::seconds(2));});
        publish_packet_fd(mipped,socket);auto copy=received.get();
        if(!copy || !same_draw_packet(mipped,*copy) || copy->textures[0].mips!=t.mips ||
           copy->textures[0].mip_filter!=TexturePacket::Filter::linear || copy->textures[0].max_anisotropy!=4)++failures;
    }
    {
        auto fog=p;fog.abi=DrawPacket::Abi::scene_fog_v1;fog.samples=2;fog.stride=48;fog.textures.clear();
        fog.vertices.assign(48*3,0);fog.indices={0,1,2};fog.vertex_constants.clear();
        for(size_t i=0;i<3;++i)std::memcpy(fog.vertices.data()+i*48+12,&one,4);
        fog.vertex_shader.source_hash=0xD29F793A3627368Full;fog.pixel_shader.source_hash=0x871053C761F556B8ull;
        fog.depth_resolve_order=fog.draw_id-1;fog.attachment_target=DrawPacket::AttachmentTarget{0x10001,4,8};
        fog.pixel_constants={{one,0x7fc00001,0,0},{0,0,0xbf800000,0x40000000},{0,0x435d0000,one,one},{0,one,0,0}};
        auto received=std::async(std::launch::async,[&]{return receiver.receive(std::chrono::steady_clock::now()+std::chrono::seconds(2));});
        publish_packet_fd(fog,socket);auto copy=received.get();
        if(!copy || !same_draw_packet(fog,*copy))++failures;
    }
    for(size_t count:{9u,11u,13u,16u}) {
        DrawPacket material=p;material.abi=DrawPacket::Abi::scene_material_v1;material.draw_id+=count;material.stride=148;
        material.vertices.assign(148*4,0);
        for(size_t offset=0;offset<material.vertices.size();offset+=148)std::memcpy(material.vertices.data()+offset+12,&one,4);
        material.vertex_constants.resize(256);material.pixel_constants.resize(256);material.textures.assign(count,texture);
        for(size_t index=0;index<count;++index)material.textures[index].rgba[0]=uint8_t(index);
        auto receive=[&] {
            auto result=std::async(std::launch::async,[&]{return receiver.receive(std::chrono::steady_clock::now()+std::chrono::seconds(2));});
            publish_packet_fd(material,socket);return result.get();
        };
        auto first=receive();++material.draw_id;auto second=receive();
        if(!first||!second||first->textures.size()!=count||second->textures.size()!=count||first->pixel_constants.size()!=256) {++failures;continue;}
        for(size_t index=0;index<count;++index)
            if(!std::ranges::equal(first->textures[index].bytes(),material.textures[index].rgba)||
               !first->textures[index].shared_rgba||first->textures[index].shared_rgba!=second->textures[index].shared_rgba)++failures;
    }
    {
        DrawPacket material=p;material.abi=DrawPacket::Abi::scene_material_v1;material.draw_id++;
        material.vertex_shader.source_hash=0x7868734BBC76C399ull;material.pixel_shader.source_hash=0xC68C9E4EC1B2B76Cull;
        material.stride=148;material.vertices.assign(148*3,0);material.indices={0,1,2};material.vertex_constants.resize(256);material.pixel_constants.resize(256);
        for(size_t offset=0;offset<material.vertices.size();offset+=148)std::memcpy(material.vertices.data()+offset+12,&one,4);
        material.textures.assign(4,texture);material.shader_controls.emplace();
        for(uint32_t i=0;i<material.shader_controls->size();++i)(*material.shader_controls)[i]=0x80000000u+i;
        auto received=std::async(std::launch::async,[&]{return receiver.receive(std::chrono::steady_clock::now()+std::chrono::seconds(2));});
        publish_packet_fd(material,socket);auto copy=received.get();
        if(!copy || !same_draw_packet(material,*copy) || copy->shader_controls!=material.shader_controls)++failures;
        auto missing=material;missing.shader_controls.reset();
        try{publish_packet_fd(missing,socket);++failures;}catch(const Error&){}
    }
    auto excessive=p;excessive.textures.assign(17,texture);
    try {publish_packet_fd(excessive,socket);++failures;}catch(const Error&) {}
    auto cube=p;cube.abi=DrawPacket::Abi::scene_textured_v1;cube.textures[0].dimension=TexturePacket::Dimension::cube;
    cube.textures[0].rgba.resize(24);for(unsigned i=0;i<24;++i)cube.textures[0].rgba[i]=uint8_t(i+1);
    publish_packet_fd(cube,socket);auto cube_copy=receiver.receive(std::chrono::steady_clock::now()+std::chrono::seconds(1));
    cube.draw_id++;
    publish_packet_fd(cube,socket);auto cube_reuse=receiver.receive(std::chrono::steady_clock::now()+std::chrono::seconds(1));
    if(!cube_copy || !cube_reuse || !same_draw_packet(*cube_reuse,cube) ||
       cube_copy->textures[0].shared_rgba!=cube_reuse->textures[0].shared_rgba)++failures;
    const auto reject_cube=[&](auto c) {try{publish_packet_fd(c,socket);++failures;}catch(const Error&) {}};
    auto invalid_cube=cube;invalid_cube.textures[0].dimension=TexturePacket::Dimension::image_2d;
    if(same_draw_packet_inputs(cube,invalid_cube))++failures;reject_cube(invalid_cube);
    invalid_cube=cube;invalid_cube.textures[0].rgba.resize(20);reject_cube(invalid_cube);
    invalid_cube=cube;invalid_cube.textures[0].height=2;reject_cube(invalid_cube);
    invalid_cube=cube;invalid_cube.textures[0].dimension=TexturePacket::Dimension(99);reject_cube(invalid_cube);
    invalid_cube=cube;invalid_cube.textures[0].format=TexturePacket::Format::r32_float;reject_cube(invalid_cube);
    invalid_cube=cube;invalid_cube.abi=DrawPacket::Abi::postfx_downsample_v1;reject_cube(invalid_cube);
    FramePacketSequence sequence;sequence.append(p);
    TitleFrameClose closed{p.frame_id,p.draw_id,sequence.count,sequence.hash,{0x4000,1049},0x8235df08,1050};
    const auto deadline=[] {return std::chrono::steady_clock::now()+std::chrono::seconds(2);};
    const auto reject=[&](auto operation) {try {operation();++failures;}catch(const Error&) {}};
    auto sender=std::async(std::launch::async,[&]{return publish_frame_close_fd(closed,socket,deadline());});
    auto event=receiver.receive_event(deadline());
    if(!event || !std::holds_alternative<TitleFrameClose>(*event) || std::get<TitleFrameClose>(*event)!=closed)++failures;
    if(sender.wait_for(std::chrono::milliseconds(0))!=std::future_status::timeout)++failures;
    reject([&]{receiver.receive_event(deadline());}); // no next frame before replying
    TitleFrameReply reply{closed,TitleFrameDisposition::presented,22};
    auto wrong=reply;++wrong.close.title_frame.device;
    reject([&]{receiver.reply_frame_close(wrong);}); // rejected reply leaves request pending
    wrong=reply;wrong.completed_submission=0;reject([&]{receiver.reply_frame_close(wrong);});
    receiver.reply_frame_close(reply);if(sender.get()!=reply)++failures;
    reject([&]{receiver.reply_frame_close(reply);}); // no duplicate reply
    auto after_close=std::async(std::launch::async,[&]{return receiver.receive_event(deadline());});
    publish_packet_fd(p,socket);event=after_close.get();
    if(!event || !std::holds_alternative<DrawPacket>(*event) || !same_draw_packet(std::get<DrawPacket>(*event),p))++failures;
    for(auto disposition:{TitleFrameDisposition::incomplete,TitleFrameDisposition::not_requested}) {
        auto release=std::async(std::launch::async,[&]{return publish_frame_close_fd(closed,socket,deadline());});
        event=receiver.receive_event(deadline());reply={closed,disposition,0};
        wrong=reply;wrong.completed_submission=22;reject([&]{receiver.reply_frame_close(wrong);});
        receiver.reply_frame_close(reply);if(release.get()!=reply)++failures;
    }
    auto invalid=closed;invalid.present_count_after++;
    reject([&]{publish_frame_close_fd(invalid,socket,deadline());});
    // A draw-only consumer rejects the control and closes its retained peer;
    // neither side invents completion or strands the other until its deadline.
    auto legacy=std::async(std::launch::async,[&]{try{publish_frame_close_fd(closed,socket,deadline());return false;}catch(const Error& e){return e.code==ErrorCode::closed;}});
    reject([&]{receiver.receive(deadline());});if(!legacy.get())++failures;
    for(unsigned mode=0;mode<3;++mode) {
        const auto path=root/("release-"+std::to_string(mode)+".sock");
        auto waiting=std::make_unique<PacketFdReceiver>(path);canceled=false;
        auto failure=std::async(std::launch::async,[&] {
            try {
                publish_frame_close_fd(closed,path,mode==0?std::chrono::steady_clock::now()+std::chrono::milliseconds(80):deadline(),
                    []() noexcept {return canceled.load();});return false;
            } catch(const Error& e) {return e.code==(mode==0?ErrorCode::timeout:ErrorCode::closed);}
        });
        if(!waiting->receive_event(deadline()))++failures;
        if(mode==1)waiting.reset(); // consumer exit releases peer
        if(mode==2)canceled=true;  // accepted title shutdown releases wait
        if(!failure.get())++failures;
    }
    {
        const auto path=root/"saturated.sock";auto saturated=std::make_unique<PacketFdReceiver>(path);
        sockaddr_un address{};address.sun_family=AF_UNIX;std::memcpy(address.sun_path,path.c_str(),path.string().size()+1);
        std::vector<int> peers;bool full=false;
        for(unsigned i=0;i<32;++i) {
            const int peer=::socket(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC|SOCK_NONBLOCK,0);
            if(peer<0)return 1;
            if(connect(peer,reinterpret_cast<sockaddr*>(&address),sizeof(address))) {
                full=errno==EAGAIN;close(peer);break;
            }
            peers.push_back(peer);
        }
        if(!full)return 1;
        auto blocked=std::async(std::launch::async,[&] {
            try{publish_frame_close_fd(closed,path,deadline());return false;}
            catch(const Error& e){return e.code==ErrorCode::backpressure;}
        });
        if(blocked.wait_for(std::chrono::milliseconds(200))!=std::future_status::ready)++failures;
        saturated.reset();for(int peer:peers)close(peer);
        if(!blocked.get())++failures;
    }
    // Exercise publisher decoding independently of the receiver's validator.
    for(unsigned mode=0;mode<3;++mode) {
        const auto path=root/("bad-reply-"+std::to_string(mode)+".sock");
        const int listener=::socket(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0);
        sockaddr_un address{};address.sun_family=AF_UNIX;
        std::memcpy(address.sun_path,path.c_str(),path.string().size()+1);
        if(listener<0 || bind(listener,reinterpret_cast<sockaddr*>(&address),sizeof(address)) || listen(listener,1))return 1;
        auto result=std::async(std::launch::async,[&] {
            try {publish_frame_close_fd(closed,path,deadline());return false;}
            catch(const Error& e){return e.code==ErrorCode::invalid_input;}
        });
        const int peer=accept(listener,nullptr,nullptr);
        std::array<uint8_t,32> header{};std::array<char,CMSG_SPACE(sizeof(int))> control{};
        iovec iov{header.data(),header.size()};msghdr request{};request.msg_iov=&iov;request.msg_iovlen=1;
        request.msg_control=control.data();request.msg_controllen=control.size();
        if(recvmsg(peer,&request,0)!=32)return 1;
        const auto* cmsg=CMSG_FIRSTHDR(&request);if(!cmsg || cmsg->cmsg_len!=CMSG_LEN(sizeof(int)))return 1;
        int memory=-1;std::memcpy(&memory,CMSG_DATA(cmsg),sizeof(memory));
        std::array<uint8_t,72> bytes{};if(pread(memory,bytes.data(),56,0)!=56)return 1;close(memory);
        const uint64_t magic=0x31524638504854ull,submission=22;const uint32_t disposition=1;
        std::memcpy(bytes.data(),&magic,8);std::memcpy(bytes.data()+56,&disposition,4);
        if(mode!=2)std::memcpy(bytes.data()+64,&submission,8);
        if(mode==0)bytes[0]^=1; // unknown schema
        if(mode==1)bytes[8]^=1; // well-formed reply to a different frame
        if(send(peer,bytes.data(),bytes.size(),MSG_NOSIGNAL)!=ssize_t(bytes.size()))return 1;
        close(peer);close(listener);std::filesystem::remove(path);
        if(!result.get())++failures;
    }
    // The production sender owns one active socket dictionary. Finish the
    // original receiver session before testing independent profile sessions.
    for(bool enabled:{false,true}) {
        PacketTransportProfile sent,received;
        const auto path=root/(enabled?"profile-on.sock":"profile-off.sock");
        PacketFdReceiver profiled(path,enabled?&received:nullptr);
        for(unsigned repetition=0;repetition<2;++repetition) {
            publish_packet_fd(p,path,enabled?&sent:nullptr);
            const auto actual=profiled.receive(std::chrono::steady_clock::now()+std::chrono::seconds(2));
            if(!actual || !same_draw_packet(*actual,p))++failures;
        }
        if(enabled) {
            if(sent.send_packets!=2 || received.receive_packets!=2 || !sent.send_wire_bytes ||
               sent.send_wire_bytes!=received.receive_wire_bytes || sent.texture_keys!=2 ||
               sent.texture_key_bytes!=8 || sent.encode_ns<sent.texture_key_ns)++failures;
            auto invalid=p;invalid.indices[0]=UINT32_MAX;
            try {publish_packet_fd(invalid,path,&sent);++failures;}catch(const Error&) {}
            if(sent.send_packets!=2 || sent.texture_keys!=2 || sent.send_wire_bytes!=received.receive_wire_bytes)++failures;
        } else if(sent.send_packets || received.receive_packets || sent.encode_ns || sent.texture_key_ns ||
                  received.decode_ns || received.receive_wait_ns)++failures;
    }
    size_t regular=0;for(const auto& entry:std::filesystem::directory_iterator(root))regular+=entry.is_regular_file();if(regular)++failures;
    std::filesystem::remove_all(root);std::cout<<"native packet fd transport failures="<<failures<<'\n';return failures?1:0;
#endif
}
