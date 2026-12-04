#include "title_scene_archive_verify.h"
#include "title_scene_packet.h"
#include "title_frame_archive.h"
#include <charconv>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace thps::native_renderer {
namespace {
[[noreturn]] void reject(const std::string& message) {throw Error(ErrorCode::invalid_input,message.c_str());}
uint64_t number(std::string_view word) {
    uint64_t n=0;const auto result=std::from_chars(word.data(),word.data()+word.size(),n);
    if(word.empty() || result.ec!=std::errc{} || result.ptr!=word.data()+word.size())reject("Scene witness integer");
    return n;
}
std::vector<uint64_t> row(std::string_view line,size_t count) {
    std::istringstream stream{std::string(line)};std::string word;std::vector<uint64_t> values;
    while(stream>>word) {if(values.size()==count)reject("Scene witness extra field");values.push_back(number(word));}
    if(values.size()!=count)reject("Scene witness missing field");
    return values;
}
}
TitleSceneArchiveVerification verify_title_scene_archive_frame(const std::filesystem::path& directory,
    const PreparedTitleFrame& prepared,uint64_t frame,std::span<const TitleSceneArchiveWitness> witnesses) {
    if(!frame || witnesses.empty() || witnesses.size()>4096 || prepared.scene.empty())reject("Scene archive verification frame/count");
    std::map<uint64_t,const DrawPacket*> packets;
    for(const auto& packet:prepared.scene) {
        if(packet.frame_id!=frame || !packet.draw_id || !packets.emplace(packet.draw_id,&packet).second)
            reject("Scene archive prepared frame/order identity");
    }
    std::set<uint64_t> records;std::set<uint32_t> tokens;
    TitleSceneArchiveVerification result{frame};uint64_t last=0,last_call=0;
    const auto cpu_frame=witnesses.front().cpu_frame;
    for(const auto& w:witnesses) {
        if(w.order<=last || w.order>4096 || w.cpu_order!=w.order || w.cpu_frame!=cpu_frame ||
           !w.cpu_frame.device || w.cpu_call<=last_call || !w.token || !tokens.insert(w.token).second ||
           w.no_op>3 || w.had_packet>1 || (w.had_packet?(w.no_op!=0):(w.no_op==0)))
            reject("Scene archive witness order/identity/outcome");
        last=w.order;last_call=w.cpu_call;records.insert(w.order);
        auto entry=load_title_scene_archive_entry(directory/("frame-"+std::to_string(frame)+"-draw-"+std::to_string(w.order)+".nsi"));
        const auto& in=entry.inputs;
        if(entry.gpu_frame!=frame || entry.gpu_order!=w.order || entry.token!=w.token || entry.had_packet!=bool(w.had_packet) ||
           in.frame!=w.cpu_frame || !in.operation || in.operation->frame!=w.cpu_frame ||
           in.operation->call!=w.cpu_call || in.operation->order!=w.cpu_order || in.operation->entry!=0x823B4710 || in.operation->segment ||
           !in.shaders || in.shaders->vertex.source_hash!=w.vertex_source || in.shaders->pixel.source_hash!=w.pixel_source ||
           uint32_t(in.no_op)!=w.no_op || !in.packet_rejection.empty() || in.vertex_finalization_failed ||
           in.primitive!=w.primitive || in.index_count!=w.index_count || in.index_element!=w.index_element || in.index_endian!=w.index_endian ||
           title_shader_word_fingerprint(in.vertex_code)!=w.vertex_fingerprint || title_shader_word_fingerprint(in.pixel_code)!=w.pixel_fingerprint ||
           !in.index_sequence || in.index_sequence->fingerprint!=w.index_fingerprint || !in.positions || in.positions->fingerprint!=w.position_fingerprint ||
           !in.attributes || in.attributes->fingerprint!=w.attribute_fingerprint)
            reject("Original scene input differs from joined witness order="+std::to_string(w.order));
        auto rebuilt=prepare_title_scene_packet(in);
        if(bool(rebuilt.packet)!=entry.had_packet || uint32_t(rebuilt.no_op)!=w.no_op)
            reject("Reconstructed scene outcome differs order="+std::to_string(w.order));
        const auto found=packets.find(w.order);
        if(!rebuilt.packet) {
            if(found!=packets.end())reject("Clipped no-op unexpectedly has an archived packet");
            bind_title_scene_no_op(in,rebuilt.no_op,w.order);++result.no_ops;
        } else {
            if(found==packets.end())reject("Reconstructed scene packet missing from prepared archive");
            auto& packet=*rebuilt.packet;const auto& oracle=*found->second;
            // Mirror TitleCpuFrames::compare: only the GPU frame alias and
            // qualified late polygon-bias inputs are supplied after CPU prepare.
            // Do not copy constants, geometry, shaders, attachment clears or
            // arbitrary state from the expected output to make a match.
            packet.frame_id=frame;
            if(packet.abi==DrawPacket::Abi::scene_depth_v1 || packet.abi==DrawPacket::Abi::scene_depth_textured_v2 ||
               (packet.abi==DrawPacket::Abi::scene_material_v1 && is_wide_shadow_depth(packet.vertex_shader.source_hash,packet.pixel_shader.source_hash))) {
                packet.depth_bias_constant_factor=oracle.depth_bias_constant_factor;
                packet.depth_bias_slope_factor=oracle.depth_bias_slope_factor;
            }
            if(!same_draw_packet(packet,oracle))reject("Reconstructed scene packet differs order="+std::to_string(w.order)+
                " component="+draw_packet_input_difference(packet,oracle));
            packets.erase(found);++result.packets;
        }
        ++result.records;
    }
    if(!packets.empty())reject("Prepared scene packet has no original-input witness");
    const auto prefix="frame-"+std::to_string(frame)+"-draw-";
    for(const auto& file:std::filesystem::directory_iterator(directory)) {
        const auto name=file.path().filename().string();
        if(!name.starts_with(prefix))continue;
        if(!name.ends_with(".nsi") || !file.is_regular_file() || file.is_symlink())reject("Unexpected original scene record");
        const auto order=number(std::string_view(name).substr(prefix.size(),name.size()-prefix.size()-4));
        if(!records.erase(order))reject("Unwitnessed original scene record");
    }
    if(!records.empty())reject("Original scene record disappeared during verification");
    return result;
}
TitleSceneArchiveVerification verify_title_scene_archive_files(const std::filesystem::path& archive,
    const std::filesystem::path& directory,const std::filesystem::path& witnesses) {
    if(!std::filesystem::is_regular_file(std::filesystem::symlink_status(witnesses)) || std::filesystem::file_size(witnesses)>2*1024*1024)
        reject("Scene witness file bound");
    std::ifstream input(witnesses,std::ios::binary);std::string line;
    if(!std::getline(input,line) || !line.starts_with("THP8SCENE1 "))reject("Scene witness schema");
    const auto header=row(std::string_view(line).substr(11),2);const auto frame=header[0],count=header[1];
    if(!frame || !count || count>4096)reject("Scene witness header bounds");
    std::vector<TitleSceneArchiveWitness> values;values.reserve(count);
    for(uint64_t i=0;i<count;++i) {
        if(!std::getline(input,line) || input.eof())reject("Scene witness truncated row");
        const auto r=row(line,19);
        for(auto n:{1,2,3,8,9,10,11,12,13})if(r[n]>UINT32_MAX)reject("Scene witness field overflow");
        values.push_back({r[0],uint32_t(r[1]),{uint32_t(r[2]),uint32_t(r[3])},r[4],r[5],r[6],r[7],
            uint32_t(r[8]),uint32_t(r[9]),uint32_t(r[10]),uint32_t(r[11]),uint32_t(r[12]),uint32_t(r[13]),r[14],r[15],r[16],r[17],r[18]});
    }
    if(input.peek()!=std::char_traits<char>::eof())reject("Scene witness trailing rows");
    return verify_title_scene_archive_frame(directory,load_title_frame_archive(archive),frame,values);
}
}
