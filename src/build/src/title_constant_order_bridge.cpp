// Diagnostic integration of the independent constant state at actual title
// emission boundaries. No GPU calls and no original draw suppression.
#include "guest_clear_color.h"
#include "thps_p8_pch.h"
#include "native_renderer/material_pass_textures.h"
// Declarations only. The census header itself defines its cvars and pulls in the draw queue, so
// including it here would be a second definition of all of them.
#include "guest_d3d_census_calls.h"
#include "native_renderer/title_shader_constants.h"
#include "native_renderer/title_ui_state.h"
#include "native_renderer/title_indexed_constants.h"
#include "native_renderer/title_scene_inputs.h"
#include "native_renderer/title_scene_token.h"
#include "native_renderer/title_scene_archive.h"
#include "native_renderer/title_cpu_frame.h"
#include "native_renderer/title_output_identity.h"
#include "native_renderer/title_resolve_inputs.h"
#include "native_renderer/title_clear_inputs.h"
#include "native_scene_draw.h"
#include "native_renderer/title_allocation_order.h"
#include "native_renderer/title_scene_packet.h"
#include "native_renderer/title_postfx_packet.h"
#include "native_renderer/title_fog_input.h"
#include "native_renderer/title_shader_source.h"
#include "native_renderer/title_gamma.h"
#include "title_shader_capture.h"
#include "main_iteration_termination.h"
#include "native_renderer/title_ui_shaders.h"
#include "native_renderer/title_packet_io.h"
#include "native_renderer/title_frame_archive.h"
#include "native_renderer/capture_loader.h"
#include "native_renderer/packet_fd_transport.h"
#include "native_renderer/suppression_frame.h"
#include "native_renderer/postfx_capture_adapter.h"
#include "native_renderer/scene_color_capture_adapter.h"
#include "native_renderer/ground_material_capture.h"
#include "native_renderer/scene_shadow_layered_capture.h"
#include "native_renderer/native_scene_mark_gate.h"
#include "native_renderer/capture_pose_gate.h"
#include "title_constant_order_bridge.h"
#include "native_renderer/title_clear_scope.h"
#include "native_renderer/title_indexed_geometry.h"
#include "native_retail_clear.h"
#include <rex/graphics/graphics_system.h>
#include <rex/graphics/native_guest_output.h>
#include <deque>
#include <atomic>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iomanip>
#include <sstream>
#include "native_renderer/title_texture.h"
#include "native_renderer/title_raster_state.h"
#include "native_renderer/renderer.h"
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/memory.h>
#include <rex/ppc.h>
#include <rex/ppc/context.h>
#include <rex/runtime.h>
#include <rex/system/thread_state.h>
#include <algorithm>
#include <bit>
#include <charconv>
#include <cerrno>
#include <cstddef>
#include <cmath>
#include <mutex>
#include <cstring>
#include <cstdlib>
#include <map>
#include <set>
#include <limits>
#include <thread>
#if !defined(REX_NATIVE_GUEST_TRANSFER_STATE_VERSION) || REX_NATIVE_GUEST_TRANSFER_STATE_VERSION != 2
#error "THP8 native title requires the transfer-state v2 SDK probe ABI"
#endif
static_assert(offsetof(rex::graphics::NativeGuestOutputProbeContext,current_draw_valid)==1304,
    "THP8 native title probe layout differs from the selected GPU library");
#if !defined(_WIN32)
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif
REXCVAR_DEFINE_BOOL(native_title_constant_order,false,"Guest",
    "Track native constants at actual title dirty/default emission boundaries");
REXCVAR_DEFINE_BOOL(native_title_operation_order,false,"Guest",
    "Assign bounded CPU emission ordinals and verify complete observed operation streams");
REXCVAR_DEFINE_BOOL(native_title_operation_audit,false,"Guest",
    "Retain bounded CPU draw/clear/resolve call ordering for native frame recovery");
REXCVAR_DEFINE_BOOL(native_title_clear_inputs,false,"Guest",
    "Own CPU clear state and initialize adjacent native scene attachments from verified clear inputs");
REXCVAR_DEFINE_BOOL(native_title_postfx_inputs,false,"Guest",
    "Use CPU-owned immediate postfx geometry, constants, state and descriptors");
REXCVAR_DEFINE_BOOL(native_title_allocation_order,false,"Guest",
    "Retain CPU immediate/clear allocation identities through native packet publication");
REXCVAR_DEFINE_BOOL(native_title_resolve_inputs,false,"Guest",
    "Use CPU-owned resolve state after checking the ordered transfer oracle");
REXCVAR_DEFINE_BOOL(native_title_scene_inputs,false,"Guest",
    "Use token-matched pre-submit CPU geometry and ALU snapshots in scene adapters");
REXCVAR_DEFINE_UINT32(native_title_scene_archive_mib,0,"Guest",
    "Retain joined original scene inputs in a fresh bounded archive (0 disables, maximum 512 MiB; reserve in aggregate quotas first)");
REXCVAR_DEFINE_BOOL(native_title_cpu_frame_assembly,false,"Guest",
    "Seal CPU-prepared frame packets before present and publish after exact late comparison");
REXCVAR_DEFINE_BOOL(native_title_output_identity,false,"Guest",
    "Record versioned SDK output swap aliases for selected completed capture cohorts");
REXCVAR_DEFINE_BOOL(native_title_indexed_constants_audit,false,"Guest",
    "Compare bounded pre-submit indexed ALU snapshots with actual CPU emission state");
REXCVAR_DEFINE_STRING(native_title_shader_directory,"","Guest",
    "Owner-prepared native shader artifacts; absent scene/postfx files fall back beside the live renderer");
REXCVAR_DEFINE_STRING(native_title_live_directory,"","Guest",
    "Private live native packet handoff directory; requires synchronized attachment oracle");
REXCVAR_DEFINE_BOOL(native_title_live_dual,true,"Guest","Select dual UI family for live native transfer");
REXCVAR_DEFINE_BOOL(native_title_live_full_pass,false,"Guest","Publish ordered live UI frame tail");
REXCVAR_DEFINE_BOOL(native_title_live_scene_pair_gate,false,"Guest",
    "After the configured replay mark, capture when the selected exact draw pair is seen");
REXCVAR_DEFINE_UINT32(native_title_live_scene_pair_delay_frames,0,"Guest",
    "Delay pair-gated capture by up to 120 guest presentation frames");
REXCVAR_DEFINE_BOOL(native_title_pose_witness,false,"Guest",
    "Log bounded skater and reflection shader c243 view positions");
REXCVAR_DEFINE_STRING(native_capture_pose_camera,"","Guest",
    "Expected fixture pixel c243 camera XYZ; required with native_capture_pose_basis for pose readiness");
REXCVAR_DEFINE_STRING(native_capture_pose_basis,"","Guest",
    "Expected fixture model c216-c218 normalized XYZ rows (nine whitespace-separated floats)");
REXCVAR_DEFINE_STRING(native_title_live_scene_pair_gate_target,"v1700","Guest",
    "Select the exact draw gate: v1700, d58b, 227e, 9f78, 0af2, bad1, efa6, f114, f660 or 42fb214");
REXCVAR_DEFINE_BOOL(native_title_live_from_clear,false,"Guest","Admit early UI inputs for complete native clear-started frames");
REXCVAR_DEFINE_BOOL(native_title_live_takeover,false,"Guest","Suppress qualified title draws while native presenter is active");
REXCVAR_DEFINE_BOOL(native_title_world_texture_audit,false,"Guest","Retain bounded raw DE49 world draws and exact raster/pixel constants for private adapter comparisons");
REXCVAR_DEFINE_BOOL(native_title_ground_material_audit,false,"Guest","Retain bounded ground-family geometry, full constants and asset textures for private shader recovery");
REXCVAR_DEFINE_BOOL(native_title_fd00_fetch_probe,false,"Guest","Record CPU-owned FD00 fetch5 descriptor words for private LOD diagnosis");
REXCVAR_DEFINE_BOOL(native_title_scene_geometry_audit,false,"Guest","Retain bounded raw scene geometry and clip transforms for private coverage localization");
REXCVAR_DEFINE_UINT32(native_title_live_material_frame_skip,0,"Guest",
    "Skip bounded coherent scene candidates before locking live material capture");
REXCVAR_DEFINE_UINT32(native_title_live_scene_min_order,0,"Guest",
    "Require the first native scene anchor at or after this draw order");
REXCVAR_DEFINE_UINT32(native_title_live_scene_min_frame,0,"Guest",
    "Arm native scene and leading depth capture at or after this title frame");
REXCVAR_DEFINE_UINT32(native_title_live_scene_post_mark_min_frame,0,"Guest",
    "After a native scene mark, wait until at least this title frame before CPU tracking and capture");
REXCVAR_DEFINE_BOOL(native_title_live_source1_mark,false,"Guest",
    "Arm native scene capture on the first eligible CPU source1 resolve request");
REXCVAR_DEFINE_UINT32(native_title_live_source1_min_frame,0,"Guest",
    "Ignore CPU source1 resolve requests before this GPU frame");
REXCVAR_DEFINE_STRING(native_title_resolve_route_probe_path,"","Guest",
    "Record one CPU source1 resolve per frame and periodic frame heartbeats");
REXCVAR_DEFINE_STRING(native_title_live_coordinator,"","Guest",
    "Optional title-owned live native stream coordinator executable");
REXCVAR_DEFINE_STRING(native_title_live_renderer,"","Guest",
    "Native renderer executable launched by the title-owned coordinator");
REX_EXTERN(__imp__sub_823C1B28);
REX_EXTERN(__imp__sub_823C1C98);
REX_EXTERN(__imp__sub_823C26D8);
REX_EXTERN(__imp__sub_823C1788);
REX_EXTERN(__imp__sub_823B6618);
REX_EXTERN(__imp__sub_823B52A0);
REX_EXTERN(__imp__sub_823BA7D8);
REX_EXTERN(__imp__sub_82359E88);
REX_EXTERN(__imp__sub_823B4710);
REX_EXTERN(__imp__sub_823B5ED8);
REX_EXTERN(__imp__sub_823C50B8);
REX_EXTERN(__imp__sub_823C5198);
REX_EXTERN(__imp__sub_823B3DF8);
REX_EXTERN(__imp__sub_823B4308);
REX_EXTERN(__imp__sub_823BA238);
REX_EXTERN(__imp__sub_823BC4B8);
REX_EXTERN(__imp__sub_823C8D28);
REX_EXTERN(__imp__sub_823BB778);
namespace thps::native_renderer {
namespace {
#if defined(REX_NATIVE_GUEST_TRANSFER_STATE_VERSION) && REX_NATIVE_GUEST_TRANSFER_STATE_VERSION >= 2
constexpr bool kTransferColor1Oracle=true;
#else
constexpr bool kTransferColor1Oracle=false;
#endif
std::mutex mutex;
std::atomic_bool fd_transport_enabled=false;
std::atomic_bool native_consumer_exited=false;
std::atomic_uint64_t fd_packets_published=0,packet_file_fallbacks=0;
std::mutex frame_close_mutex;
std::mutex cpu_frame_mutex;
TitleCpuFrames cpu_frames;
std::atomic_uint64_t cpu_frame_last_requested_gpu=UINT64_MAX,cpu_frame_last_requested_present=UINT64_MAX;
bool CpuFrameRequested(uint64_t frame){return frame<=cpu_frame_last_requested_gpu.load();}
bool CpuFrameRequested(TitleFrameIdentity frame){return frame.present_count<=cpu_frame_last_requested_present.load();}
// Measurement retains the checked frame boundary records, but does not archive
// the per-draw diagnostic copies. Production ownership and comparison paths are
// independent of this policy. Cache the exact opt-in before any capture begins.
bool CompactNativeMeasurementDiagnostics() {
    static const bool enabled=[] {
        const auto* value=std::getenv("THPS_NATIVE_MEASURE_STREAM");
        return value && std::string_view(value)=="1";
    }();
    return enabled;
}
bool CpuFrameAssemblyEnabled() {
    if(!REXCVAR_GET(native_title_cpu_frame_assembly))return false;
    if(!REXCVAR_GET(native_title_live_full_pass) || !REXCVAR_GET(native_title_constant_order) || !REXCVAR_GET(native_title_scene_inputs) ||
       !REXCVAR_GET(native_title_operation_order) || !REXCVAR_GET(native_title_allocation_order) ||
       !REXCVAR_GET(native_title_postfx_inputs) || !REXCVAR_GET(native_title_clear_inputs) || !REXCVAR_GET(native_title_resolve_inputs))
        throw Error(ErrorCode::unsupported,"CPU frame assembly requires owned scene/postfx/UI operation inputs");
    return true;
}
void WriteCpuFrameSummary(const char* stage,const TitleCpuFrameSummary& s,uint64_t alias=0) {
    const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
    std::ofstream out(root/"cpu-frame-assembly.jsonl",std::ios::app);
    out<<"{\"stage\":"<<std::quoted(stage)<<",\"device\":"<<s.frame.device<<",\"present_count\":"<<s.frame.present_count
       <<",\"frame\":"<<alias<<",\"operations\":"<<s.operations<<",\"scene\":"<<s.scene<<",\"postfx\":"<<s.postfx
       <<",\"ui\":"<<s.ui<<",\"no_ops\":"<<s.no_ops<<",\"unprepared\":"<<s.unprepared<<",\"other_operations\":"<<s.other_operations
       <<",\"retained_bytes\":"<<cpu_frames.bytes()<<",\"peak_bytes\":"<<cpu_frames.peak_bytes()
       <<",\"unprepared_entries\":[";
    for(size_t i=0;i<s.unprepared_entries.size();++i) {
        const auto& e=s.unprepared_entries[i];
        out<<(i?",":"")<<"{\"role\":"<<e.role<<",\"order\":"<<e.order
           <<",\"rejection\":"<<std::quoted(e.rejection)<<"}";
    }
    out<<"]}\n";
    out.close();if(!out)throw Error(ErrorCode::submit,"CPU frame assembly receipt");
}
void StageCpuFramePacket(const TitleOperationIdentity& id,TitleCpuPacketRole role,
    std::shared_ptr<const DrawPacket> packet,TitleSceneNoOpReason no_op=TitleSceneNoOpReason::none,
    std::string rejection={}) {
    if(!CpuFrameAssemblyEnabled())return;
    std::lock_guard lock(cpu_frame_mutex);
    if(CpuFrameRequested(id.frame))cpu_frames.stage(id,role,std::move(packet),no_op,std::move(rejection));
}
void CompareCpuFramePacket(const DrawPacket&);
void AwaitPacketReceiver(const std::filesystem::path& socket) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    while(!native_consumer_exited.load() && !thps8::main_iteration::process_stop.requested() &&
          !packet_fd_transport_available(socket) && std::chrono::steady_clock::now()<deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if(native_consumer_exited.load() || thps8::main_iteration::process_stop.requested())
        throw Error(ErrorCode::closed,"Native packet consumer stopped");
    if(!packet_fd_transport_available(socket))throw Error(ErrorCode::closed,"Native packet fd receiver unavailable");
}
TitleFrameCloseJoin frame_close_join;
bool frame_close_failed=false;
template<class Operation> auto FrameBoundary(Operation&& operation) {
    std::lock_guard lock(frame_close_mutex);
    if(frame_close_failed)throw Error(ErrorCode::closed,"Title frame boundary session failed");
    try {return operation(frame_close_join);}
    catch(...) {frame_close_failed=true;throw;}
}
void VerifyCpuFrameClose(const TitleFrameClose&);
uint64_t CpuAllocatedPacketOrder(uint64_t);
void VerifyCpuAllocatedPacket(const DrawPacket&);
void PublishFrameClose(const TitleFrameClose& close) {
    // The census above proves this is called and never completes, so the throw is in here.
    // The stage marker turns "it threw" into "it threw here", which is the difference between
    // a verification failure, a transport failure and a receipt-write failure.
    const char* stage="verify-close";
    try {
    VerifyCpuFrameClose(close);
    const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
    if(!fd_transport_enabled.load())throw Error(ErrorCode::unsupported,"Title frame close requires fd stream");
    if(CpuFrameAssemblyEnabled()) {
        stage="await-receiver";
        AwaitPacketReceiver(root/"native-packets.sock");
        TitleCpuFrameBatch batch;
        stage="take-cohort";
        {std::lock_guard lock(cpu_frame_mutex);batch=cpu_frames.take(close);WriteCpuFrameSummary("verified",batch.summary,close.frame);}
        stage="publish-packets";
        for(const auto& owned:batch.packets) {
            if(native_consumer_exited.load() || thps8::main_iteration::process_stop.requested())
                throw Error(ErrorCode::closed,"CPU frame publication canceled");
            auto packet=*owned.packet;packet.frame_id=close.frame;
            publish_packet_fd(packet,root/"native-packets.sock");++fd_packets_published;
        }
        {std::lock_guard lock(cpu_frame_mutex);WriteCpuFrameSummary("published",batch.summary,close.frame);}
    }
    std::ofstream out(root/"title-frame-closes.log",std::ios::app);
    stage="title-frame-closes-write";
    out<<close.frame<<' '<<close.last_order<<' '<<close.packet_count<<' '<<close.packet_hash<<' '
       <<close.title_frame.device<<' '<<close.title_frame.present_count<<' '<<close.present_caller<<' '
       <<close.present_count_after<<'\n';
    out.close();if(!out)throw Error(ErrorCode::submit,"Title frame close receipt write");
    REXLOG_INFO("native title frame: closed frame={} last_order={} packets={} hash={} device={:08X} present_count={} caller={:08X} cpu_return=true gpu_consumed=true",
        close.frame,close.last_order,close.packet_count,close.packet_hash,close.title_frame.device,
        close.title_frame.present_count,close.present_caller);
    const auto start=std::chrono::steady_clock::now();
    // A hillside frame with 1,600 scene draws took 101 seconds to complete on
    // Deck Vulkan. Keep the wait bounded, with cancellation polled inside the
    // transport, but allow that frame to return its actual presentation reply.
    const auto reply=publish_frame_close_fd(close,root/"native-packets.sock",start+std::chrono::seconds(180),
        []() noexcept {return native_consumer_exited.load() || thps8::main_iteration::process_stop.requested();});
    if(CpuFrameAssemblyEnabled()) {
        stage="await-reply";
        std::ifstream ended(root/"native-frame-requests-complete");
        if(ended) {
            verify_title_frame_request_end(ended,reply);
            {std::lock_guard lock(cpu_frame_mutex);
             cpu_frame_last_requested_present.store(close.title_frame.present_count);
             cpu_frame_last_requested_gpu.store(close.frame);cpu_frames=TitleCpuFrames{};}
            FrameBoundary([](auto& join){join=TitleFrameCloseJoin{};});
            REXLOG_INFO("native CPU frame requests: ended frame={} device={:08X} present_count={} completed_submission={} original_execution_preserved=true",
                close.frame,close.title_frame.device,close.title_frame.present_count,reply.completed_submission);
        }
    }
    std::ofstream returned(root/"title-frame-replies.log",std::ios::app);
    returned<<close.frame<<' '<<close.title_frame.device<<' '<<close.title_frame.present_count<<' '
        <<uint32_t(reply.disposition)<<' '<<reply.completed_submission<<'\n';
    returned.close();if(!returned)throw Error(ErrorCode::submit,"Title frame reply receipt write");
    REXLOG_INFO("native title frame: released frame={} present_count={} disposition={} completed_submission={} wait_us={} original_present_preserved=true",
        close.frame,close.title_frame.present_count,uint32_t(reply.disposition),reply.completed_submission,
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count());
    } catch(const std::exception& e) {
        static std::atomic_uint32_t reported{0};
        if(reported.fetch_add(1)<16)
            REXLOG_WARN("native frame close refused: stage={} frame={} error={}",stage,close.frame,e.what());
        throw;
    }
}
void VerifySceneInputPublication();
// Where the close is produced, and where it is not.
//
// The transport says only "no packet arrived". Four sites can produce a close -
// the mark gate, the presentation site, the frame bind and the present return - and three
// of them fail silently by returning an empty optional rather than throwing. Counting each
// site's calls and outcomes is what separates "the close was never produced" from "the close
// was produced and refused downstream", and those send you to different code.
struct TitleCloseSites {
    std::atomic_uint64_t bind_ok{0},consume_calls{0},consume_close{0},consume_empty{0},
        return_calls{0},return_close{0},return_empty{0},publish_calls{0},publish_ok{0},
        presentation_ran{0},presentation_close{0},presentation_empty{0},
        no_op_calls{0},no_op_unrequested{0},no_op_compared{0},no_op_no_assembly{0};
    // Per reason, because the four are compared at five sites between them and a total
    // cannot say which family is short. `recorded` is the outcome the CPU prepare wrote;
    // `verified` is the comparison that clears it. A reason whose recorded count exceeds
    // its verified count is the unverified one.
    std::array<std::atomic_uint64_t,8> no_op_recorded{},no_op_verified{};
};
TitleCloseSites title_close_sites;
std::optional<DrawPacket> PreparedScenePublication(const DrawPacket&);
void BindCpuClearInitialization(DrawPacket&);
void VerifySceneNoOp(TitleSceneNoOpReason);
extern thread_local bool current_draw_packet_owned;
extern thread_local bool current_draw_no_op_owned;
extern uint64_t gpu_frame,gpu_order;
// What the *reference* published while handling this draw, as opposed to what it published for
// the draw the takeover check is running on. `current_draw_packet_owned` is set only when the two
// coincide, so a draw that published something else - or nothing - is indistinguishable from a
// draw whose capture never ran. These record the attempt so the difference can be read.
thread_local uint64_t current_draw_publish_frame=0,current_draw_publish_order=0;
thread_local uint32_t current_draw_publish_calls=0;
thread_local bool current_draw_publish_requested=false;
thread_local uint64_t current_draw_publish_gpu_frame=0,current_draw_publish_gpu_order=0;
// And the values the ownership test actually compares against, which are read after the frame
// boundary rather than at entry. The pair above cannot witness them.
thread_local uint64_t current_draw_authorise_gpu_frame=0,current_draw_authorise_gpu_order=0;
template<class Save>
bool PublishPacket(const DrawPacket& oracle,const std::filesystem::path& fallback,Save&& save) {
    ++current_draw_publish_calls;
    current_draw_publish_frame=oracle.frame_id;current_draw_publish_order=oracle.draw_id;
    current_draw_publish_requested=CpuFrameRequested(oracle.frame_id);
    current_draw_publish_gpu_frame=gpu_frame;current_draw_publish_gpu_order=gpu_order;
    if(CpuFrameAssemblyEnabled() && !current_draw_publish_requested)return false;
    VerifySceneInputPublication();
    VerifyCpuAllocatedPacket(oracle);
    auto prepared=PreparedScenePublication(oracle);
    const auto& packet=prepared?*prepared:oracle;
    auto root=fallback.parent_path();if(root.filename()=="packets")root=root.parent_path();
    const auto socket=root/"native-packets.sock";
    if(CpuFrameAssemblyEnabled()) {
        if(!fd_transport_enabled.load())throw Error(ErrorCode::unsupported,"CPU frame publication requires fd stream");
        CompareCpuFramePacket(packet);
        if(std::getenv("THPS_NATIVE_RETAIN_SOURCE_PAIR_PACKETS")) {
            const auto vertex=packet.vertex_shader.source_hash,pixel=packet.pixel_shader.source_hash;
            if((vertex==0xE12F4482848FA2F0ull && pixel==0x4485E858BBC173A8ull) ||
               (vertex==0x0C9C861F0B07F49Bull && pixel==0xDD13F86BD7D13E4Cull) ||
               (vertex==0xEF0E19B166E9EA75ull && pixel==0xD58BE2A06833FAE1ull) ||
               (vertex==0x117ED964325D72C4ull && pixel==0x227EEA26D1AC808Dull) ||
               (vertex==0xA67094102B3B810Aull && pixel==0x9F781E6360A65514ull) ||
               (vertex==0x65D8783091AD4366ull && pixel==0x0AF2B9D7B734C549ull) ||
               (vertex==0x1B0C072A3A86CE60ull && pixel==0xBAD1922EB0997980ull) ||
               (vertex==0x73FCB3D9A8812F27ull && pixel==0x3F8DC5BC2BA7E98Eull) ||
               (vertex==0x4A2FFBEDD50E200Dull && pixel==0x1B6E79F1C32CC803ull) ||
               (vertex==0x117ED964325D72C4ull && pixel==0xB6CC68F1C11CCFBEull) ||
               (vertex==0x0C9C861F0B07F49Bull && pixel==0x2E359DDF8C8FB2F0ull)) {
                const auto directory=root/"source-pair-packets";
                std::filesystem::create_directories(directory);
                PreparedTitleFrame isolated;isolated.scene.push_back(packet);
                save_title_frame_archive(isolated,directory/("frame-"+std::to_string(packet.frame_id)+
                    "-order-"+std::to_string(packet.draw_id)+".ntf"));
            }
        }
        FrameBoundary([&](auto& join){if(CpuFrameRequested(packet.frame_id))join.packet(packet);});
        // Scoped to this GPU callback. Reaching this point proves exact
        // equality with the independently prepared CPU packet; no range or
        // later-frame marker participates in the decision.
        current_draw_authorise_gpu_frame=gpu_frame;current_draw_authorise_gpu_order=gpu_order;
        if(packet.frame_id==gpu_frame && packet.draw_id==gpu_order)
            current_draw_packet_owned=true;
        return true;
    }
    if(fd_transport_enabled.load()) {
        AwaitPacketReceiver(socket);
        publish_packet_fd(packet,socket);++fd_packets_published;
        if(REXCVAR_GET(native_title_live_full_pass))FrameBoundary([&](auto& join){join.packet(packet);});
    } else {save(packet,fallback);++packet_file_fallbacks;}
    return true;
}
struct LiveEntry {DrawPacket packet;TitleFrameIdentity title_frame;std::optional<TitleOperationIdentity> operation;std::array<std::array<uint32_t,6>,2> fetch{};bool rejected=false;};
std::map<uint32_t,std::deque<LiveEntry>> live_pending;
TitleFrameJoin title_frame_join;
struct PendingTitleClear {TitleClearInput input;std::optional<TitleClearInputs> inputs;};
struct LiveClear {TitleClearInput input;uint64_t generation=0;std::optional<TitleOperationIdentity> operation;std::optional<TitleClearInputs> inputs;};
std::optional<std::pair<uint64_t,TitleClearInputs>> last_cpu_clear;
std::vector<TitleSceneNoOp> clear_no_ops;
std::map<uint32_t,std::deque<LiveClear>> live_clears;
size_t live_clear_count=0;
struct LiveIndexed {
    PendingTitleUiDraw pending;
    rex::graphics::NativeGuestMemoryRange index{},vertex{};
    uint64_t token=0;
    uint32_t primitive=0,count=0,element=0,fetch=0;
    bool prepared=false;
};
std::map<std::pair<uint32_t,uint32_t>,std::deque<LiveIndexed>> live_indexed_pending;
size_t live_indexed_count=0;
uint64_t live_indexed_token=0;
size_t live_count=0,live_bytes=0;
uint64_t live_generation=0;
std::atomic_bool live_started=false,live_finished=false;
std::atomic_bool coordinator_started=false;
std::atomic_bool coordinator_probed=false;
std::atomic_uint64_t live_gpu_frame=0;
std::atomic_uint64_t marked_minimum_scene_frame=0;
std::atomic_bool marked_scene_waiting_for_boundary=false;
std::atomic_bool marked_scene_gate_active=false;
std::atomic_bool marked_scene_pair_watch_active=false;
std::atomic_bool marked_scene_pair_triggered=false;
std::atomic_uint64_t marked_scene_pair_delayed_frame=0;
NativeScenePairPoseJoin marked_scene_pair_pose_join;
TitleOutputIdentity title_output_identity;
std::ofstream title_output_swaps;
bool title_output_identity_rejection_logged=false;
bool title_output_identity_run_checked=false;
uint64_t marked_scene_pair_vertex=0,marked_scene_pair_pixel=0;
uint32_t marked_scene_pair_texture_mask=0;
std::atomic_uint64_t pose_witness_skater_frame=0;
std::atomic_uint64_t pose_witness_reflection_frame=0;
std::atomic_uint64_t pose_witness_gate_frame=0;
std::atomic_uint32_t pose_witness_count=0;
std::mutex capture_pose_mutex;
CapturePoseGate capture_pose_gate;
std::atomic_bool capture_pose_active=false;
std::atomic_uint64_t capture_scene_frame=0,capture_latest_gpu_frame=0;
uint64_t capture_sampled_frame=0;
std::string_view capture_pose_read_failure;
uint64_t capture_pose_read_failure_log_frame=0;
bool capture_pose_evidence_failed=false;
std::atomic_bool renderer_started=false;
uint64_t gpu_frame=0,gpu_order=0;
bool gpu_frame_closed=false;
template<size_t N> bool ParseCapturePoseFloats(const std::string& text,std::array<float,N>& result) {
    std::istringstream input(text);
    for(auto& value:result)if(!(input>>value)||!std::isfinite(value))return false;
    input>>std::ws;
    return input.eof();
}
template<size_t N> std::string CapturePoseFloats(const std::array<float,N>& values) {
    std::ostringstream out;out<<std::setprecision(9);
    for(size_t i=0;i<N;++i){if(i)out<<',';out<<values[i];}
    return out.str();
}
void WriteNativeCapturePoseWitness(const CapturePoseSample& sample) {
    constexpr uintmax_t maximum_bytes=16u*1024u*1024u;
    const auto& directory=REXCVAR_GET(native_title_live_directory);
    if(directory.empty())throw Error(ErrorCode::invalid_input,"Capture pose evidence requires a live directory");
    const auto path=std::filesystem::path(directory).parent_path()/"capture-pose-witnesses.jsonl";
    std::ostringstream line;
    line<<std::setprecision(std::numeric_limits<float>::max_digits10)
        <<"{\"frame\":"<<sample.frame<<",\"camera\":[";
    for(size_t i=0;i<sample.camera.size();++i){if(i)line<<',';line<<sample.camera[i];}
    line<<"],\"vertex_constants\":[";
    for(size_t i=0;i<sample.vertex_constants.size();++i){if(i)line<<',';line<<sample.vertex_constants[i];}
    line<<"],\"ready\":"<<(capture_pose_gate.ready()?"true":"false")
        <<",\"streak\":"<<capture_pose_gate.streak()<<"}\n";
    const auto record=line.str();
    const auto size=std::filesystem::exists(path)?std::filesystem::file_size(path):0;
    if(record.size()>maximum_bytes||size>maximum_bytes-record.size())
        throw Error(ErrorCode::backpressure,"Capture pose evidence size limit");
    std::ofstream out(path,std::ios::binary|std::ios::app);
    out.write(record.data(),std::streamsize(record.size()));out.close();
    if(!out)throw Error(ErrorCode::readback,"Capture pose evidence write failed");
}
void ObserveNativeCapturePose(const rex::graphics::NativeGuestOutputProbeContext& context) {
    if(!capture_pose_active.load(std::memory_order_acquire)&&!REXCVAR_GET(native_title_pose_witness))return;
    std::lock_guard lock(capture_pose_mutex);
    const auto prior_gpu_frame=capture_latest_gpu_frame.exchange(context.current_frame,std::memory_order_acq_rel);
    if(context.current_frame<prior_gpu_frame) {
        capture_scene_frame.store(0,std::memory_order_release);
        capture_sampled_frame=0;
        capture_pose_read_failure={};
    }
    const bool was_ready=capture_pose_gate.ready();
    capture_pose_gate.AdvanceFrame(context.current_frame);
    if(was_ready&&!capture_pose_gate.ready())
        REXLOG_INFO("native capture pose: revoked frame={} reason=missing_or_reordered_frame",context.current_frame);
    if(!context.current_draw_valid||context.current_vertex_ucode_hash!=0x0A56446023493031ull||
       context.current_pixel_ucode_hash!=0x83EDDE918C18FD73ull)return;
    if(capture_sampled_frame==context.current_frame)return;
    capture_sampled_frame=context.current_frame;
    constexpr uint32_t pixel_index=243;
    constexpr uint32_t vertex_indices[]={216,217,218,219,220,221,222,223,224,225,226,227};
    rex::graphics::NativeGuestShaderConstants pixel{};
    rex::graphics::NativeGuestVertexState vertex{};
    CapturePoseSample sample;sample.frame=context.current_frame;
    std::string_view failure;
    if(!context.read_current_pixel_constants||!context.read_current_vertex_state)failure="constant_callback";
    else if(!context.read_current_pixel_constants(context.command_context,&pixel_index,1,&pixel))failure="pixel_read";
    else if(pixel.constant_count!=1||pixel.constant_indices[0]!=pixel_index)failure="pixel_indices";
    // The SDK exports at most eight rows in one NativeGuestVertexState. Read
    // c216..227 in capacity-bounded batches during this same synchronous draw
    // callback; publish nothing until every batch has its exact requested rows.
    static_assert(std::size(vertex.constant_indices)>0);
    static_assert(std::size(vertex.constant_indices)==std::size(vertex.constant_bits));
    for(size_t first=0;failure.empty()&&first<std::size(vertex_indices);) {
        const auto count=std::min(std::size(vertex.constant_indices),std::size(vertex_indices)-first);
        vertex={};
        if(!context.read_current_vertex_state(context.command_context,vertex_indices+first,count,&vertex))
            failure="vertex_read";
        else if(vertex.constant_count!=count)failure="vertex_count";
        for(size_t row=0;failure.empty()&&row<count;++row) {
            if(vertex.constant_indices[row]!=vertex_indices[first+row]){failure="vertex_indices";break;}
            for(size_t lane=0;lane<4;++lane)
                sample.vertex_constants[(first+row)*4+lane]=std::bit_cast<float>(vertex.constant_bits[row][lane]);
        }
        first+=count;
    }
    if(!failure.empty()) {
        capture_scene_frame.store(0,std::memory_order_release);
        capture_pose_gate.Invalidate(context.current_frame);
        if(failure!=capture_pose_read_failure||context.current_frame<capture_pose_read_failure_log_frame||
           context.current_frame-capture_pose_read_failure_log_frame>=120) {
            REXLOG_WARN("native capture pose: unavailable frame={} reason={}",context.current_frame,failure);
            capture_pose_read_failure_log_frame=context.current_frame;
        }
        capture_pose_read_failure=failure;
        return;
    }
    capture_pose_read_failure={};
    for(size_t i=0;i<3;++i)sample.camera[i]=std::bit_cast<float>(pixel.constant_bits[0][i]);
    const bool finite=std::all_of(sample.camera.begin(),sample.camera.end(),[](float value){return std::isfinite(value);})&&
        std::all_of(sample.vertex_constants.begin(),sample.vertex_constants.end(),[](float value){return std::isfinite(value);});
    capture_scene_frame.store(finite?sample.frame:0,std::memory_order_release);
    if(!capture_pose_gate.configured())return;
    const bool ready_before_sample=capture_pose_gate.ready();
    capture_pose_gate.Observe(sample);
    if(capture_pose_evidence_failed)capture_pose_gate.Invalidate(sample.frame);
    else if(finite) {
        try {WriteNativeCapturePoseWitness(sample);}
        catch(const std::exception& error) {
            capture_pose_evidence_failed=true;
            capture_pose_gate.Invalidate(sample.frame);
            REXLOG_WARN("native capture pose: evidence failed frame={} reason={}; qualification revoked",
                sample.frame,error.what());
        }
    }
    if(ready_before_sample&&!capture_pose_gate.ready())
        REXLOG_INFO("native capture pose: revoked frame={} reason=pose_or_camera_drift",sample.frame);
    if(!ready_before_sample&&capture_pose_gate.ready())
        REXLOG_INFO("native capture pose: ready frame={} stable_frames={} c243={} c216_c227={}",
            sample.frame,capture_pose_gate.streak(),CapturePoseFloats(sample.camera),CapturePoseFloats(sample.vertex_constants));
    else if(sample.frame%120==0)
        REXLOG_INFO("native capture pose: pending frame={} stable_frames={} c243={} c216_c227={}",
            sample.frame,capture_pose_gate.streak(),CapturePoseFloats(sample.camera),CapturePoseFloats(sample.vertex_constants));
}
void RecordTitlePoseCameraWitness(const rex::graphics::NativeGuestOutputProbeContext& context) {
    if(!REXCVAR_GET(native_title_pose_witness) ||
       !context.current_draw_valid || !context.read_current_pixel_constants)return;
    const bool skater=context.current_vertex_ucode_hash==0x0A56446023493031ull &&
        context.current_pixel_ucode_hash==0x83EDDE918C18FD73ull;
    const bool reflection=context.current_vertex_ucode_hash==0x24A752FF1236C93Eull &&
        context.current_pixel_ucode_hash==0xEFA6F49617EB0165ull;
    if(!skater && !reflection)return;
    const auto gate=pose_witness_gate_frame.load(std::memory_order_acquire);
    const bool near_gate=gate && context.current_frame>=gate && context.current_frame-gate<=5;
    // Reflection draws can occur for only one frame. Keep every opt-in EFA6
    // occurrence while retaining the periodic skater sample rate.
    if(skater && !near_gate && context.current_frame%30)return;
    auto& last_frame=skater?pose_witness_skater_frame:pose_witness_reflection_frame;
    if(last_frame.exchange(context.current_frame,std::memory_order_acq_rel)==context.current_frame ||
       pose_witness_count.fetch_add(1,std::memory_order_relaxed)>=128)return;
    constexpr uint32_t index=243;
    rex::graphics::NativeGuestShaderConstants constants{};
    if(!context.read_current_pixel_constants(context.command_context,&index,1,&constants) ||
       constants.constant_count!=1 || constants.constant_indices[0]!=index) {
        REXLOG_WARN("native pose camera witness: frame={} pair={} c243=unavailable",
            context.current_frame,skater?"skater-83ed":"reflection-efa6");
        return;
    }
    const auto& bits=constants.constant_bits[0];
    std::string model_rows="not-skater";
    if(skater) {
        model_rows="unavailable";
        constexpr uint32_t requested[]={216,217,218,219};
        rex::graphics::NativeGuestVertexState state{};
        if(context.read_current_vertex_state &&
           context.read_current_vertex_state(context.command_context,requested,std::size(requested),&state) &&
           state.constant_count==std::size(requested)) {
            bool ordered=true;
            for(size_t i=0;i<std::size(requested);++i)
                ordered&=state.constant_indices[i]==requested[i];
            if(ordered) {
                std::ostringstream rows;
                rows<<std::fixed<<std::setprecision(6);
                for(size_t i=0;i<std::size(requested);++i) {
                    if(i)rows<<';';
                    for(size_t lane=0;lane<4;++lane) {
                        if(lane)rows<<',';
                        rows<<std::bit_cast<float>(state.constant_bits[i][lane]);
                    }
                }
                model_rows=rows.str();
            }
        }
    }
    REXLOG_INFO("native pose camera witness: frame={} pair={} c243={:.6f},{:.6f},{:.6f} bits={:08X},{:08X},{:08X} model_rows={}",
        context.current_frame,skater?"skater-83ed":"reflection-efa6",
        std::bit_cast<float>(bits[0]),std::bit_cast<float>(bits[1]),std::bit_cast<float>(bits[2]),
        bits[0],bits[1],bits[2],model_rows);
}
uint64_t EffectiveMinimumSceneFrame() noexcept {
    const auto marked=marked_minimum_scene_frame.load(std::memory_order_acquire);
    return marked?marked:REXCVAR_GET(native_title_live_scene_min_frame);
}
void FailTitleOutputIdentity(const std::exception& error) noexcept {
    title_output_identity.invalidate();
    // This failure ends the opted-in capture, not the running title. A partial
    // ledger must never look like a successful capability receipt.
    live_finished.store(true,std::memory_order_release);
    try {
        if(!title_output_identity_rejection_logged) {
            title_output_identity_rejection_logged=true;
            REXLOG_WARN("native output identity: rejected {}",error.what());
        }
        if(title_output_swaps.is_open())title_output_swaps.close();
        const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
        std::ofstream failed(root/"title-output-swaps.failed",std::ios::out|std::ios::noreplace);
        failed<<"schema=1 identity_version=1 capture_failed\n";
    } catch(...) {}
}
bool CheckTitleOutputIdentityCapability() noexcept {
    if(!REXCVAR_GET(native_title_output_identity))return true;
#if defined(REX_NATIVE_GUEST_OUTPUT_IDENTITY_VERSION) && REX_NATIVE_GUEST_OUTPUT_IDENTITY_VERSION == 1
    try {
        // The opt-in lifetime belongs to exactly one launcher run. Read the
        // environment once; later marks cannot retarget or rearm this ledger.
        if(!title_output_identity_run_checked) {
            title_output_identity_run_checked=true;
            const char* run_id=std::getenv("THPS_NATIVE_CAPTURE_RUN_ID");
            title_output_identity.bind_run(run_id?run_id:"");
        }
        return !title_output_identity.failed();
    } catch(const std::exception& error) {
        FailTitleOutputIdentity(error);return false;
    }
#else
    const Error error(ErrorCode::unsupported,"SDK output swap identity version 1 unavailable");
    FailTitleOutputIdentity(error);return false;
#endif
}
bool TitleOutputIdentitySelected(uint64_t completed_frame) noexcept {
    return REXCVAR_GET(native_title_output_identity) &&
        REXCVAR_GET(native_title_live_full_pass) &&
        marked_scene_gate_active.load(std::memory_order_acquire) &&
        completed_frame>=EffectiveMinimumSceneFrame() && CpuFrameRequested(completed_frame);
}
bool RecordTitleOutputSwap(const rex::graphics::NativeGuestOutputProbeContext& context,
                          uint64_t completed_frame,uint64_t last_order,bool has_draws) noexcept {
    const bool selected=TitleOutputIdentitySelected(completed_frame);
    if(!selected || !has_draws)return true;
    try {
#if defined(REX_NATIVE_GUEST_OUTPUT_IDENTITY_VERSION) && REX_NATIVE_GUEST_OUTPUT_IDENTITY_VERSION == 1
        const auto row=title_output_identity.closed(selected,has_draws,
            {context.output_swap_serial,context.current_frame,completed_frame,last_order,
             title_output_identity.run_id()});
        if(!row)return true;
        if(!title_output_swaps.is_open()) {
            const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
            // A new lifetime cannot truncate or append to a stale run's ledger.
            title_output_swaps.open(root/"title-output-swaps.jsonl",std::ios::out|std::ios::noreplace);
            if(!title_output_swaps)throw Error(ErrorCode::submit,"Output swap ledger exclusive open");
        }
        write_title_output_swap(title_output_swaps,*row);
        title_output_swaps.flush();
        if(!title_output_swaps)throw Error(ErrorCode::submit,"Output swap ledger write");
        title_output_identity.written(*row);
        return true;
#else
        throw Error(ErrorCode::unsupported,"SDK output swap identity version 1 unavailable");
#endif
    } catch(const std::exception& error) {
        FailTitleOutputIdentity(error);return false;
    }
}
bool StopTitleOutputIdentity() noexcept {
    if(!REXCVAR_GET(native_title_output_identity))return true;
    title_output_identity.stop();
    if(!title_output_swaps.is_open())return true;
    title_output_swaps.close();
    if(title_output_swaps)return true;
    const Error error(ErrorCode::submit,"Output swap ledger close");
    FailTitleOutputIdentity(error);return false;
}
void RecordMarkedSceneFailure(std::string_view stage,const std::exception& error) noexcept {
    if(!marked_scene_gate_active.load(std::memory_order_acquire) &&
       !marked_scene_waiting_for_boundary.load(std::memory_order_acquire))return;
    static std::mutex failure_mutex;
    try {
        std::lock_guard lock(failure_mutex);
        const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
        std::ofstream out(root/"native-scene-mark-failures.log",std::ios::app);
        out<<stage<<" live_frame="<<live_gpu_frame.load(std::memory_order_acquire)
           <<" capture_frame="<<gpu_frame<<" capture_order="<<gpu_order
           <<" error="<<error.what()<<'\n';
    } catch(...) {}
}
void RecordMarkedSceneCloseWait(uint64_t frame,uint64_t boundary,
    const TitleFrameCloseJoin::Status& status) noexcept {
    static std::mutex wait_mutex;
    try {
        std::lock_guard lock(wait_mutex);
        const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
        std::ofstream out(root/"native-scene-mark-close-waits.log",std::ios::app);
        out<<"frame="<<frame<<" boundary="<<boundary<<" packets="<<status.packets
           <<" present="<<status.present<<" key="<<status.has_key
           <<" device="<<status.key.device<<" present_count="<<status.key.present_count
           <<" matching_completed="<<status.matching_completed<<" end="<<status.end
           <<" frames="<<status.frames<<" active="<<status.active
           <<" completed="<<status.completed<<'\n';
    } catch(...) {}
}
thread_local bool current_draw_packet_owned=false;
thread_local bool current_draw_no_op_owned=false;
SuppressionFrame frame_suppression;
FrameTakeoverState frame_takeover;
TakeoverMarker CurrentTakeoverMarker() noexcept {
    if(!REXCVAR_GET(native_title_live_takeover)) return {};
    try {
        std::ifstream marker(std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path()/"native-takeover-active");
        return read_takeover_marker(marker);
    } catch(...) {return {};}
}
struct FrameDraw {
    uint64_t order=0,oracle=0,vertex_shader=0,pixel_shader=0;
    uint32_t scene_token=UINT32_MAX;
    std::string file;
    uint32_t primitive=0,count=0,bindings=0,base=0,index_element_size=0,index_base=0,index_size=0;
    std::array<uint32_t,4> vertex_fetch{},vertex_base{},vertex_size{};
    uint32_t texture_mask=0;
    std::array<std::array<uint32_t,6>,32> textures{};
    bool indexed=false,attachment_inert=false,scene_inputs_enabled=false,scene_input_joined=false,vertex_state_probe=false;
    // UINT32_MAX means the SDK has no draw-scoped zero-constant diagnostic.
    uint32_t raw_sq_vs_const=UINT32_MAX,vertex_probe_zero_request_failure=UINT32_MAX;
    uint32_t color_mask=UINT32_MAX,depth_control=UINT32_MAX;
    std::string clear,transfer;
    uint32_t color_target=UINT32_MAX,depth_target=UINT32_MAX,surface=UINT32_MAX;
    bool unconditional=false;
};
std::vector<FrameDraw> frame_draws;
bool Read(void* physical,uint32_t address,void* out,size_t size);
struct SceneInputScope {
    std::optional<TitleSceneInputs> owned;
    const rex::graphics::NativeGuestOutputProbeContext& original;
    SceneInputScope* previous=nullptr;
    uint64_t order=0,geometry_reads=0,constant_vectors=0,raster_words=0,viewport_values=0,shader_loads=0,texture_reads=0,texture_bytes=0;
    uint32_t texture_mask=0,depth_descriptor_reads=0;
    std::optional<DrawPacket::AttachmentTarget> target_oracle;
    rex::graphics::NativeGuestDrawGeometry geometry{};
    rex::graphics::NativeGuestDrawTextures textures{};
    uint64_t resource_metadata_values=0,index_input_bindings=0,position_bindings=0,attribute_bindings=0;
    uint64_t cpu_vertex_queries=0,cpu_pixel_queries=0,packet_comparisons=0,no_op_comparisons=0;
    uint32_t token=UINT32_MAX;
    std::string original_input_file;
    bool failed=false;
    SceneInputScope(const rex::graphics::NativeGuestOutputProbeContext&,uint64_t);
    ~SceneInputScope();
};
thread_local SceneInputScope* active_scene_inputs=nullptr;
TitleTextureCache scene_texture_cache;
template<class Capture> Capture BindSceneGeometry(Capture capture) {
    if(auto* scope=active_scene_inputs) {
        const auto& input=*scope->owned;
        const auto& indices=[&]() -> const std::vector<uint8_t>& {
            if constexpr(requires {capture.guest_indices;})return capture.guest_indices;
            else return capture.indices;
        }();
        if(!input.index_sequence || capture.primitive!=input.primitive ||
           capture.index_element_size!=input.index_element || indices!=input.indices.bytes) {
            scope->failed=true;throw Error(ErrorCode::invalid_input,"Scene adapter index binding differs from CPU input");
        }
        capture.native_indices=input.index_sequence;++scope->index_input_bindings;
        const auto& vertices=[&]() -> const std::vector<uint8_t>& {
            if constexpr(requires {capture.guest_positions;})return capture.guest_positions;
            else if constexpr(requires {capture.guest_vertices;})return capture.guest_vertices;
            else return capture.vertices;
        }();
        if(!input.positions || vertices!=input.vertices[1].bytes) {
            scope->failed=true;throw Error(ErrorCode::invalid_input,"Scene adapter position binding differs from CPU input");
        }
        capture.native_positions=input.positions;++scope->position_bindings;
        if(!input.attributes) {
            scope->failed=true;throw Error(ErrorCode::invalid_input,"Scene adapter missing CPU attributes");
        }
        if constexpr(requires {capture.guest_attributes;})if(!capture.guest_attributes.empty() && capture.guest_attributes!=input.vertices[0].bytes) {
            scope->failed=true;throw Error(ErrorCode::invalid_input,"Scene adapter attribute binding differs from CPU input");
        }
        capture.native_attributes=input.attributes;++scope->attribute_bindings;
    }
    return capture;
}
void VerifySceneInputPublication() {
    if(active_scene_inputs && active_scene_inputs->failed)
        throw Error(ErrorCode::invalid_input,"Cannot publish a failed CPU scene input join");
}
std::optional<DrawPacket> PreparedScenePublication(const DrawPacket& oracle) {
    auto* scope=active_scene_inputs;
    if(!scope)return {};
    switch(oracle.abi) {
    case DrawPacket::Abi::scene_textured_v1:case DrawPacket::Abi::scene_color_v1:
    case DrawPacket::Abi::scene_material_v1:case DrawPacket::Abi::scene_depth_v1:
    case DrawPacket::Abi::scene_depth_textured_v1:case DrawPacket::Abi::scene_depth_textured_v2:
    case DrawPacket::Abi::scene_atmosphere_v1:case DrawPacket::Abi::scene_fog_v1:break;
    default:return {};
    }
    try {
        if(!scope->owned->packet)
            throw Error(ErrorCode::invalid_input,("CPU scene packet unavailable: "+scope->owned->packet_rejection).c_str());
        if(oracle.frame_id!=scope->original.current_frame || oracle.draw_id!=scope->order || scope->packet_comparisons)
            throw Error(ErrorCode::invalid_input,"CPU scene packet publication identity or duplicate");
        if(!scope->target_oracle)throw Error(ErrorCode::invalid_input,"Scene target oracle unavailable");
        std::optional<DrawPacket> initialized_oracle;
        if(REXCVAR_GET(native_title_clear_inputs) && last_cpu_clear && last_cpu_clear->first==oracle.frame_id &&
           last_cpu_clear->second.operation.order+clear_no_ops.size()+1==oracle.draw_id) {
            initialized_oracle=oracle;compact_title_scene_packet(*initialized_oracle);
            BindCpuClearInitialization(*initialized_oracle);
        }
        auto packet=bind_title_scene_packet(*scope->owned->packet,initialized_oracle?*initialized_oracle:oracle,
            scope->owned->operation?scope->owned->operation->order:0,scope->target_oracle);
        ++scope->packet_comparisons;return packet;
    } catch(...) {scope->failed=true;throw;}
}
void VerifySceneNoOp(TitleSceneNoOpReason reason) {
    auto* scope=active_scene_inputs;
    if(!scope)return; // Legacy capture has no CPU ownership claim.

    try {
        VerifySceneInputPublication();
        if(scope->packet_comparisons || scope->no_op_comparisons)
            throw Error(ErrorCode::invalid_input,"CPU scene duplicate outcome");
        const auto no_op=bind_title_scene_no_op(*scope->owned,reason,scope->order);
        bool compared=false;
        ++title_close_sites.no_op_calls;
        if(uint32_t(reason)<title_close_sites.no_op_verified.size())
            ++title_close_sites.no_op_verified[uint32_t(reason)];
        if(CpuFrameAssemblyEnabled()) {
            std::lock_guard lock(cpu_frame_mutex);
            // Count the term this actually tests. An earlier counter here read
            // `scope->owned->frame` instead of `no_op.operation.frame` and reported zero skips
            // against a frame that had one, which is the instrument-watching-the-wrong-branch
            // failure rather than a measurement.
            if(CpuFrameRequested(no_op.operation.frame)) {
                cpu_frames.compare_no_op(no_op.operation,reason,scope->original.current_frame);
                compared=true;++title_close_sites.no_op_compared;
            } else ++title_close_sites.no_op_unrequested;
        } else ++title_close_sites.no_op_no_assembly;
        // This exact callback has no native raster work to replace. Preserve
        // the original callback and omit it from takeover coverage.
        if(compared && scope->original.current_frame==gpu_frame && scope->order==gpu_order)
            current_draw_no_op_owned=true;
        ++scope->no_op_comparisons;
        // This list extends only the uninterrupted interval after this clear.
        // Missing, unsupported, direct, resolve and writing draws cannot enter it.
        if(last_cpu_clear && last_cpu_clear->first==scope->original.current_frame &&
           last_cpu_clear->second.operation.frame==no_op.operation.frame &&
           no_op.operation.order==last_cpu_clear->second.operation.order+clear_no_ops.size()+1)
            clear_no_ops.push_back(no_op);
    } catch(...) {scope->failed=true;throw;}
}
struct FogTransferOracle {
    uint64_t frame=0,order=0;
    uint32_t address=0,length=0;
    std::map<uint32_t,uint32_t> registers;
    bool cpu_owned=false;
    TitleOperationIdentity operation;
};
std::optional<FogTransferOracle> last_scene_transfer;
struct OwnedPostfxInputs {
    TitlePostfxInputs inputs;
    std::optional<PreparedTitlePostfxPacket> prepared;
    std::string rejection;
    size_t byte_size() const {
        return sizeof(*this)+inputs.byte_size()-sizeof(inputs)+rejection.capacity()+
            (prepared?title_scene_packet_bytes(prepared->packet):0);
    }
};
std::map<uint64_t,OwnedPostfxInputs> postfx_inputs_pending;
size_t postfx_input_bytes=0;
thread_local const TitlePostfxInputs* active_postfx_inputs=nullptr;
thread_local const PreparedTitlePostfxPacket* active_postfx_packet=nullptr;
void WriteCpuPostfxPacket(const TitlePostfxInputs&,const PreparedTitlePostfxPacket*,const char* stage,
    uint64_t frame,const std::string& rejection={});
std::map<uint64_t,TitleResolveInputs> cpu_resolve_pending;
std::optional<TitleResolveInputs> last_cpu_resolve;
TitlePostfxResolveHistory postfx_resolve_history;
std::map<uint64_t,FogTransferOracle> postfx_resolve_oracles;
std::map<uint64_t,TitleOperationIdentity> postfx_producer_oracles;
TitleTextureLayout NativeFogDepthDescriptor(const rex::graphics::NativeGuestOutputProbeContext& context) {
    auto* scope=active_scene_inputs;
    if(!scope || !scope->owned || !scope->owned->shaders)
        throw Error(ErrorCode::unsupported,"Native fog requires CPU input ownership");
    try {
        const auto& owned=*scope->owned;
        if(!std::equal(owned.fetch_words.begin(),owned.fetch_words.begin()+6,context.current_textures.fetch_dwords[0]))
            throw Error(ErrorCode::invalid_input,"Native fog CPU depth descriptor mismatch");
        const auto layout=prepare_title_fog_input(owned);
        const auto& resolve=*owned.preceding_resolve;
        if(!last_scene_transfer || !last_scene_transfer->cpu_owned ||
           last_scene_transfer->frame!=context.current_frame ||
           last_scene_transfer->operation!=resolve.operation || last_scene_transfer->order!=resolve.operation.order ||
           owned.operation->order!=gpu_order)
            throw Error(ErrorCode::invalid_input,"Native fog CPU resolve completion identity mismatch");
        const auto& transfer=*last_scene_transfer;
        if(transfer.registers.size()!=TitleResolveInputs::count+resolve.color1_info.has_value())
            throw Error(ErrorCode::invalid_input,"Native fog completed resolve field count");
        for(size_t i=0;i<resolve.words.size();++i)
            if(transfer.registers.at(TitleResolveInputs::registers[i])!=resolve.words[i])
                throw Error(ErrorCode::invalid_input,"Native fog completed resolve differs from prepared dependency");
        const auto color1=transfer.registers.find(TitleResolveInputs::color1_register);
        verify_title_resolve_color1_info(resolve,color1==transfer.registers.end()?
            std::nullopt:std::optional<uint32_t>(color1->second));
        // The late oracle proves only the original write/completion. It does
        // not choose the source or supply any native attachment input.
        if(transfer.address!=layout.address || transfer.length<layout.source_bytes)
            throw Error(ErrorCode::unsupported,"Native fog completed resolve range mismatch");
        ++scope->depth_descriptor_reads;
        return layout;
    } catch(...) {scope->failed=true;throw;}
}

int32_t CurrentSdkAnisotropicOverride() {
    // The SDK owns this CVar in its GPU shared library, where the typed
    // storage accessor has hidden visibility. The core registry is the
    // supported cross-library query and preserves live configuration changes.
    const auto* flag=rex::cvar::GetFlagInfo("anisotropic_override");
    if(!flag || flag->type!=rex::cvar::FlagType::Int32)
        throw Error(ErrorCode::unsupported,"SDK anisotropy override unavailable");
    const auto value=rex::cvar::GetFlagByName("anisotropic_override");
    int32_t result=0;
    const auto [end,error]=std::from_chars(value.data(),value.data()+value.size(),result);
    if(error!=std::errc{} || end!=value.data()+value.size() || result< -1 || result>5)
        throw Error(ErrorCode::invalid_input,"SDK anisotropy override invalid");
    return result;
}
TexturePacket CopySceneTexture(const rex::graphics::NativeGuestOutputProbeContext& context,uint32_t slot) {
    if(slot>=32)throw Error(ErrorCode::invalid_input,"Scene texture slot");
    std::array<uint32_t,6> fetch{};std::copy_n(context.current_textures.fetch_dwords[slot],6,fetch.begin());
    const auto read=[](void*,uint32_t a,void* p,size_t n){return Read(reinterpret_cast<void*>(1),a,p,n);};
    auto* scope=active_scene_inputs;
    if(!scope)return copy_title_texture(fetch,read,nullptr);
    const auto& input=*scope->owned;
    // Optional supplemental maps may fail the existing adapter's all-or-none
    // fallback. A descriptor/content mismatch is never an optional failure.
    if(input.shaders && slot<14 && !input.textures[slot] &&
       (input.shaders->optional_asset_mask&(1u<<slot)) && (input.unavailable_textures&(1u<<slot)))
        throw Error(ErrorCode::unsupported,"Optional scene asset unavailable at CPU preparation");
    try {
        if(!std::equal(fetch.begin(),fetch.end(),input.fetch_words.begin()+slot*6))
            throw Error(ErrorCode::invalid_input,"Scene asset descriptor differs from CPU preparation");
        if(!input.shaders || slot>=14 || !(input.shaders->asset_mask&(1u<<slot)) || !input.textures[slot])
            throw Error(ErrorCode::unsupported,"Scene asset was not prepared on CPU");
        auto result=consume_title_texture(*input.textures[slot],fetch,read,nullptr);
        apply_title_texture_anisotropy_override(result,fetch,input.anisotropic_override);
        ++scope->texture_reads;scope->texture_bytes+=input.textures[slot]->source.size();scope->texture_mask|=1u<<slot;
        return result;
    } catch(...) {scope->failed=true;throw;}
}

bool ReadSceneGeometry(void*,uint32_t,void*,size_t);
bool ReadSceneVertexState(void*,const uint32_t*,uint32_t,rex::graphics::NativeGuestVertexState*);
bool ReadScenePixelConstants(void*,const uint32_t*,uint32_t,rex::graphics::NativeGuestShaderConstants*);

ShaderArtifact LoadNativeShader(const char* name,uint64_t hash) {
    if(auto* scope=active_scene_inputs;scope && scope->owned) {
        try {
            if(!scope->owned->shaders)throw Error(ErrorCode::unsupported,"Scene shader pair was not prepared on CPU");
            auto artifact=consume_title_scene_shader(*scope->owned->shaders,name,hash);
            ++scope->shader_loads;return artifact;
        } catch(...) {scope->failed=true;throw;}
    }
    if(active_postfx_inputs) {
        if(!active_postfx_packet || !active_postfx_packet->shaders)
            throw Error(ErrorCode::unsupported,"Postfx shader pair was not prepared on CPU");
        return consume_title_scene_shader(*active_postfx_packet->shaders,name,hash);
    }
    const auto renderer=std::filesystem::path(REXCVAR_GET(native_title_live_renderer));
    const auto path=resolve_title_shader_artifact(REXCVAR_GET(native_title_shader_directory),
        renderer.parent_path(),name);
    static std::mutex cache_mutex;
    static std::map<std::filesystem::path,std::vector<uint32_t>> cache;
    std::lock_guard lock(cache_mutex);
    if(const auto found=cache.find(path);found!=cache.end()) {
        ShaderArtifact shader;shader.source_hash=hash;shader.spirv=found->second;return shader;
    }
    std::ifstream file(path,std::ios::binary|std::ios::ate);
    const auto size=file.tellg();
    if(!file || size<20 || size>1048576 || size%4) throw Error(ErrorCode::invalid_input,"Native shader file");
    ShaderArtifact shader;shader.source_hash=hash;shader.spirv.resize(size_t(size)/4);
    file.seekg(0);file.read(reinterpret_cast<char*>(shader.spirv.data()),size);
    if(!file || shader.spirv.front()!=0x07230203)
        throw Error(ErrorCode::invalid_input,"Native shader read or SPIR-V header");
    cache.emplace(path,shader.spirv);return shader;
}
void WatchNativeChild(pid_t pid,std::filesystem::path root,std::string name) {
    std::thread([pid,root=std::move(root),name=std::move(name)] {
        int status=0;pid_t waited;
        do {waited=waitpid(pid,&status,0);} while(waited<0 && errno==EINTR);
        if(waited==pid) native_consumer_exited.store(true);
        try {
            auto pending=root/(name+"-exit.pending");
            std::ofstream out(pending,std::ios::trunc);
            out<<"pid="<<pid<<" waited="<<waited<<" status="<<status<<'\n';out.close();
            if(out) std::filesystem::rename(pending,root/(name+"-exit"));
        } catch(const std::exception& e) {
            REXLOG_WARN("native live child: exit marker rejected {}",e.what());
        }
    }).detach();
}
void PublishNativeChild(pid_t pid,const std::filesystem::path& root,const std::string& name) {
    auto pending=root/(name+"-started.pending");
    std::ofstream out(pending,std::ios::trunc);out<<pid<<'\n';out.close();
    if(!out) throw Error(ErrorCode::submit,"Title-owned native child marker");
    std::filesystem::rename(pending,root/(name+"-started"));
}
void StartNativeTitleRendererImpl() {
#if !defined(_WIN32)
    const char* renderer_environment=std::getenv("THPS_NATIVE_TITLE_RENDERER");
    const auto renderer_value=REXCVAR_GET(native_title_live_renderer);
    const std::filesystem::path renderer=renderer_environment && *renderer_environment?
        renderer_environment:renderer_value;
    if(renderer.empty() || !NativeTitleLiveEnabled()) return;
    bool expected=false;
    if(!renderer_started.compare_exchange_strong(expected,true)) return;
    const auto packet_directory=std::filesystem::path(REXCVAR_GET(native_title_live_directory));
    if(!renderer.is_absolute() || !packet_directory.is_absolute() ||
       !std::filesystem::is_regular_file(renderer))
        throw Error(ErrorCode::invalid_input,"Title-owned native renderer paths");
    const auto root=packet_directory.parent_path(),stream=root/"live-title-stream";
    std::filesystem::create_directories(stream);
    std::array<std::string,4> arguments={renderer.string(),"--live-title-stream",stream.string(),
        (root/"native-scene.ppm").string()};
    std::array<char*,5> argv{};
    for(size_t i=0;i<arguments.size();++i) argv[i]=arguments[i].data();
    std::vector<char*> child_environment;
    std::string full_frame="THPS_NATIVE_TAKEOVER_FULL_FRAME=1";
    for(char** value=environ;*value;++value)
        if(std::string_view(*value).rfind("THPS_NATIVE_TAKEOVER_FULL_FRAME=",0)!=0)
            child_environment.push_back(*value);
    child_environment.push_back(full_frame.data());child_environment.push_back(nullptr);
    posix_spawn_file_actions_t actions{};posix_spawn_file_actions_init(&actions);
    const auto log=(stream/"renderer.log").string();
    posix_spawn_file_actions_addopen(&actions,STDOUT_FILENO,log.c_str(),O_WRONLY|O_CREAT|O_TRUNC,0644);
    posix_spawn_file_actions_adddup2(&actions,STDOUT_FILENO,STDERR_FILENO);
    pid_t pid=0;
    const int result=posix_spawn(&pid,renderer.c_str(),&actions,nullptr,argv.data(),child_environment.data());
    posix_spawn_file_actions_destroy(&actions);
    if(result) throw Error(ErrorCode::submit,"Title-owned native renderer spawn");
    WatchNativeChild(pid,root,"native-renderer");PublishNativeChild(pid,root,"native-renderer");
    REXLOG_INFO("native live renderer: title-owned pid={} root={} lifecycle=post_setup",pid,root.string());
#endif
}
void MaybeStartNativeCoordinator() {
#if !defined(_WIN32)
    const char* coordinator_environment=std::getenv("THPS_NATIVE_TITLE_COORDINATOR");
    const char* renderer_environment=std::getenv("THPS_NATIVE_TITLE_RENDERER");
    const auto coordinator_value=REXCVAR_GET(native_title_live_coordinator);
    const auto renderer_value=REXCVAR_GET(native_title_live_renderer);
    if(!coordinator_probed.exchange(true))
        REXLOG_INFO("native live coordinator: probe environment={} cvar={}",
            coordinator_environment?coordinator_environment:"",coordinator_value);
    const std::filesystem::path coordinator=coordinator_environment && *coordinator_environment?
        coordinator_environment:coordinator_value;
    if(coordinator.empty()) return;
    bool expected=false;
    if(!coordinator_started.compare_exchange_strong(expected,true)) return;
    try {
        const std::filesystem::path renderer=renderer_environment && *renderer_environment?
            renderer_environment:renderer_value;
        const std::filesystem::path packet_directory=REXCVAR_GET(native_title_live_directory);
        const std::filesystem::path configured_shaders=REXCVAR_GET(native_title_shader_directory);
        const auto fallback_shaders=renderer.parent_path();
        const auto shader_directory=configured_shaders.empty()?fallback_shaders:configured_shaders;
        if(!coordinator.is_absolute() || !renderer.is_absolute() || !packet_directory.is_absolute() ||
           !shader_directory.is_absolute() || !std::filesystem::is_regular_file(coordinator) ||
           !std::filesystem::is_regular_file(renderer) || !std::filesystem::is_directory(shader_directory))
            throw Error(ErrorCode::invalid_input,"Title-owned native coordinator paths");
        const auto root=packet_directory.parent_path();
        const auto receipt=root/"live-stream-receipt.json";
        std::vector<char*> child_environment;
        std::string external_renderer;
        std::string full_frame="THPS_NATIVE_TAKEOVER_FULL_FRAME=1";
        if(!renderer.empty()) {
            for(char** value=environ;*value;++value)
                if(std::string_view(*value).rfind("THPS_NATIVE_TAKEOVER_FULL_FRAME=",0)!=0)
                    child_environment.push_back(*value);
            external_renderer="THPS_NATIVE_RENDERER_EXTERNAL=request";
            child_environment.push_back(external_renderer.data());child_environment.push_back(full_frame.data());child_environment.push_back(nullptr);
        }
        pid_t pid=0;
        int spawn_result=0;
        if(coordinator.extension()==".py") {
            fd_transport_enabled=false;
            const auto worker=coordinator.parent_path()/"native_live_scene_worker.py";
            const auto vertex=resolve_title_shader_artifact(shader_directory,fallback_shaders,"scene_textured.vert.spv");
            const auto pixel=resolve_title_shader_artifact(shader_directory,fallback_shaders,"scene_textured.frag.spv");
            for(const auto& path:{worker,vertex,pixel}) if(!std::filesystem::is_regular_file(path))
                throw Error(ErrorCode::invalid_input,"Title-owned Python coordinator input missing");
            std::array<std::string,8> arguments={"python3",coordinator.string(),root.string(),renderer.string(),
                vertex.string(),pixel.string(),receipt.string(),worker.string()};
            std::array<char*,9> argv{};for(size_t i=0;i<arguments.size();++i)argv[i]=arguments[i].data();
            spawn_result=posix_spawnp(&pid,"python3",nullptr,nullptr,argv.data(),child_environment.empty()?environ:child_environment.data());
        } else {
            fd_packets_published=0;packet_file_fallbacks=0;
            fd_transport_enabled=true;
            std::array<std::string,6> arguments={coordinator.string(),"--coordinate-live-title",root.string(),receipt.string(),
                shader_directory.string(),fallback_shaders.string()};
            std::array<char*,7> argv{};for(size_t i=0;i<arguments.size();++i)argv[i]=arguments[i].data();
            spawn_result=posix_spawn(&pid,coordinator.c_str(),nullptr,nullptr,argv.data(),child_environment.empty()?environ:child_environment.data());
        }
        if(spawn_result) throw Error(ErrorCode::submit,"Title-owned native coordinator spawn");
        WatchNativeChild(pid,root,"native-coordinator");PublishNativeChild(pid,root,"native-coordinator");
        if(CompactNativeMeasurementDiagnostics())
            REXLOG_INFO("compact native measurement diagnostics: frame ownership and completion receipts retained");
        REXLOG_INFO("native live coordinator: native-shader-roots-v1 title-owned pid={} root={} shaders={} fallback_shaders={}",
            pid,root.string(),shader_directory.string(),fallback_shaders.string());
    } catch(const std::exception& e) {
        REXLOG_WARN("native live coordinator: rejected {}",e.what());
    }
#endif
}
uint64_t first_scene_capture_frame=0;
uint64_t first_textured_scene_capture_frame=0;
uint64_t first_scene_capture_order=0;
uint64_t first_textured_scene_capture_order=0;
uint64_t material_capture_frame=0;
uint64_t sky_capture_frame=0;
unsigned atmosphere_scenes_captured=0;
unsigned postfx_scenes_captured=0;
bool compact_postfx_graph=false;
unsigned material_scenes_captured=0;
unsigned environment_scenes_captured=0;
unsigned gameplay_lit_scenes_captured=0;
unsigned gameplay_seven_layer_scenes_captured=0;
unsigned gameplay_cross_lit_scenes_captured=0;
unsigned gameplay_vertex_lit_scenes_captured=0;
unsigned gameplay_five_layer_scenes_captured=0;
unsigned gameplay_four_uv_lit_scenes_captured=0;
unsigned gameplay_five_uv_lit_scenes_captured=0;
unsigned gameplay_textured_scenes_captured=0;
unsigned world_texture_audit_count=0;
uint64_t world_texture_audit_bytes=0;
unsigned ground_material_audit_count=0;
unsigned ground_scenes_captured=0;
unsigned shadow_layered_scenes_captured=0;
uint64_t ground_material_audit_bytes=0;
unsigned scene_geometry_audit_count=0;
uint64_t scene_geometry_audit_bytes=0;
bool gameplay_environment_frame=false;
uint32_t material_candidate_frames=0;
uint64_t material_candidate_frame=0;
uint32_t scene_candidate_census_count=0;
uint32_t alternate_atmosphere_census_count=0;
uint32_t gpu_join_ui_captured=0;
constexpr uint32_t kMaxMaterialCandidateFrameSkip=3600;
uint32_t MaterialCandidateFrameSkip() {
    return std::min(REXCVAR_GET(native_title_live_material_frame_skip),kMaxMaterialCandidateFrameSkip);
}
void CaptureEnvironmentScene(const rex::graphics::NativeGuestOutputProbeContext& context) {
    const bool compact_textured=context.current_vertex_ucode_hash==0xC269FEE5D056F6EDull &&
        context.current_pixel_ucode_hash==0x9567C79307ACC6F5ull;
    const bool compact_reflection=context.current_vertex_ucode_hash==0x5271E66C354355CEull &&
        context.current_pixel_ucode_hash==0x63A4C3C42DD46336ull;
    const bool compact_material=compact_textured || compact_reflection;
    const bool cf63_material=context.current_vertex_ucode_hash==0xCF63C4DAC689BAE8ull &&
        context.current_pixel_ucode_hash==0x1E237FE2F03436E4ull;
    const bool dominant=context.current_vertex_ucode_hash==0x117ED964325D72C4ull &&
        context.current_pixel_ucode_hash==0x3ECAC3FBB31C94FAull;
    const bool environment=context.current_vertex_ucode_hash==0x0C9C861F0B07F49Bull &&
        context.current_pixel_ucode_hash==0x2E359DDF8C8FB2F0ull;
    const bool gameplay_environment=context.current_vertex_ucode_hash==0x0C9C861F0B07F49Bull &&
        context.current_pixel_ucode_hash==0xB6CE960981B58CC2ull;
    const bool gameplay_layered=context.current_vertex_ucode_hash==0x0C9C861F0B07F49Bull &&
        (context.current_pixel_ucode_hash==0x1E9F04DCBABD7AE5ull || context.current_pixel_ucode_hash==0xB3FCD145CDF460C1ull);
    const bool gameplay_seven_layer=context.current_vertex_ucode_hash==0x0C9C861F0B07F49Bull &&
        context.current_pixel_ucode_hash==0x0D4F6E005F24DA71ull;
    const bool gameplay_six_layer=context.current_vertex_ucode_hash==0x0C9C861F0B07F49Bull &&
        context.current_pixel_ucode_hash==0xDD13F86BD7D13E4Cull;
    const bool gameplay_lit=context.current_vertex_ucode_hash==0xACF273A52EE8AC9Aull &&
        (context.current_pixel_ucode_hash==0x103EE3B9F99A45FEull ||
         context.current_pixel_ucode_hash==0x19F010CFC32DF232ull);
    const bool late_gameplay_lit=context.current_vertex_ucode_hash==0xF660E2C6F8C25B8Cull &&
        context.current_pixel_ucode_hash==0x633E98AB4B7DC314ull;
    const bool gameplay_cross_lit=is_cross_lit_material(context.current_vertex_ucode_hash,
        context.current_pixel_ucode_hash);
    const bool late_four_texture=context.current_vertex_ucode_hash==0x117ED964325D72C4ull &&
        (context.current_pixel_ucode_hash==0x289AC59C92E69231ull||context.current_pixel_ucode_hash==0x227EEA26D1AC808Dull);
    const bool late_three_texture=context.current_vertex_ucode_hash==0x117ED964325D72C4ull &&
        context.current_pixel_ucode_hash==0xB6CC68F1C11CCFBEull;
    const bool gameplay_vertex_lit=context.current_vertex_ucode_hash==0xEF0E19B166E9EA75ull &&
        (context.current_pixel_ucode_hash==0xAA31CCA7AFF6A6C5ull ||
         context.current_pixel_ucode_hash==0xD58BE2A06833FAE1ull);
    const bool gameplay_five_layer=context.current_vertex_ucode_hash==0x73FCB3D9A8812F27ull &&
        (context.current_pixel_ucode_hash==0x37786BDB18089489ull ||
         context.current_pixel_ucode_hash==0x3F8DC5BC2BA7E98Eull);
    const bool refractive=is_refractive_material(context.current_vertex_ucode_hash,context.current_pixel_ucode_hash);
    const auto four_uv_textures=four_uv_material_texture_count(context.current_vertex_ucode_hash,context.current_pixel_ucode_hash);
    const bool gameplay_four_uv_lit=four_uv_textures!=0;
    const auto five_uv_textures=five_uv_material_texture_count(context.current_vertex_ucode_hash,context.current_pixel_ucode_hash);
    const bool gameplay_five_uv_lit=five_uv_textures!=0;
    const auto wide_material_textures=wide_material_texture_count(context.current_vertex_ucode_hash,context.current_pixel_ucode_hash);
    const bool gameplay_wide_material=wide_material_textures!=0;
    const bool three_uv_wide=context.current_vertex_ucode_hash==0x7201670929BE650Bull &&
        context.current_pixel_ucode_hash==0xEE8699C6656551C5ull;
    const bool late_material=context.current_vertex_ucode_hash==0x163FF9EE2835ADADull &&
        context.current_pixel_ucode_hash==0x61C1D654D2652D28ull;
    const bool late_environment=context.current_vertex_ucode_hash==0x0C9C861F0B07F49Bull &&
        context.current_pixel_ucode_hash==0x31D59E40C95A7A55ull;
    const bool shadow_composite=context.current_vertex_ucode_hash==0x12BC3257E2AF3736ull &&
        context.current_pixel_ucode_hash==0x326FD5E95C5B994Dull;
    const size_t lit_stride=gameplay_lit_vertex_stride(context.current_vertex_ucode_hash);
    const size_t guest_stride=compact_material?24:cf63_material?32:lit_stride?lit_stride:shadow_composite?20:(dominant||late_material)?44:48;
    // Packet/frame transport owns the bounded stream. Per-family capture
    // quotas silently truncate otherwise qualified dense gameplay draws.
    if((material_capture_frame && !compact_material && !cf63_material && !environment && !late_three_texture && !gameplay_environment && !gameplay_layered && !gameplay_seven_layer && !gameplay_six_layer && !gameplay_lit && !late_gameplay_lit && !gameplay_cross_lit && !late_four_texture && !gameplay_vertex_lit && !gameplay_five_layer && !gameplay_four_uv_lit && !gameplay_five_uv_lit && !gameplay_wide_material && !refractive && !late_material && !late_environment && !shadow_composite) ||
       context.current_frame<EffectiveMinimumSceneFrame() ||
       (!compact_material&&!cf63_material&&!dominant&&!environment&&!late_three_texture&&!gameplay_environment&&!gameplay_layered&&!gameplay_seven_layer&&!gameplay_six_layer&&!gameplay_lit&&!late_gameplay_lit&&!gameplay_cross_lit&&!late_four_texture&&!gameplay_vertex_lit&&!gameplay_five_layer&&!gameplay_four_uv_lit&&!gameplay_five_uv_lit&&!gameplay_wide_material&&!refractive&&!late_material&&!late_environment&&!shadow_composite) ||
       context.current_primitive_type!=(compact_material?4u:6u) || !context.current_indexed ||
       context.current_geometry.vertex_binding_count!=1 || context.current_geometry.vertex_fetch_constants[0]!=95 ||
       context.current_textures.used_fetch_mask!=(compact_textured?1u:compact_reflection?7u:cf63_material?0x100Fu:refractive?15u:gameplay_wide_material?wide_material_source_texture_mask(context.current_vertex_ucode_hash,context.current_pixel_ucode_hash):gameplay_five_uv_lit?((1u<<five_uv_textures)-1u):gameplay_four_uv_lit?((1u<<four_uv_textures)-1u):gameplay_seven_layer||gameplay_five_layer?127u:gameplay_six_layer?63u:gameplay_vertex_lit?15u:late_gameplay_lit?15u:gameplay_lit||gameplay_cross_lit||gameplay_layered?31u:late_four_texture?15u:late_material?127u:late_environment?15u:shadow_composite?49152u:7u) || !context.read_current_vertex_state || !context.read_current_pixel_constants) return;
    if(gameplay_environment && !material_capture_frame) {
        material_capture_frame=context.current_frame;
        gameplay_environment_frame=true;
        const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
        auto marker=root/"material-capture-frame.json.pending";std::ofstream frame(marker);
        frame<<"{\"frame\":"<<material_capture_frame<<"}\n";frame.close();
        if(!frame) throw Error(ErrorCode::invalid_input,"Gameplay environment capture frame write");
        std::filesystem::rename(marker,root/"material-capture-frame.json");
    }
    rex::graphics::NativeGuestVertexState state{};
    std::array<std::array<uint32_t,4>,256> constants{},pixel_constants{};
    for(uint32_t first=0;first<256;first+=8) {
        std::array<uint32_t,8> requested{};for(uint32_t i=0;i<8;++i)requested[i]=first+i;
        rex::graphics::NativeGuestVertexState vb{};rex::graphics::NativeGuestShaderConstants pb{};
        if(!context.read_current_vertex_state(context.command_context,requested.data(),requested.size(),&vb) ||
           vb.constant_count!=requested.size() || vb.captured_vertex_fetch_count!=1 ||
           !context.read_current_pixel_constants(context.command_context,requested.data(),requested.size(),&pb) ||
           pb.constant_count!=requested.size()) return;
        if(!first)state=vb;
        for(uint32_t i=0;i<8;++i){if(vb.constant_indices[i]!=first+i||pb.constant_indices[i]!=first+i)return;
            std::copy_n(vb.constant_bits[i],4,constants[first+i].begin());std::copy_n(pb.constant_bits[i],4,pixel_constants[first+i].begin());}
    }
    std::vector<uint8_t> indices(context.current_geometry.index_size_bytes),vertices(context.current_geometry.vertex_size_bytes[0]);
    if(indices.empty()||vertices.empty()||vertices.size()%guest_stride||
       !ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.index_guest_base,indices.data(),indices.size())||
       !ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.vertex_guest_bases[0],vertices.data(),vertices.size()))return;
    const uint32_t texture_count=compact_textured?1u:compact_reflection?3u:cf63_material?4u:refractive?4u:gameplay_wide_material?wide_material_textures:gameplay_five_uv_lit?five_uv_textures:gameplay_four_uv_lit?four_uv_textures:gameplay_seven_layer||gameplay_five_layer?7u:gameplay_six_layer?6u:gameplay_vertex_lit?4u:late_gameplay_lit?4u:gameplay_lit||gameplay_cross_lit||gameplay_layered?5u:late_four_texture?4u:late_material?6u:late_environment?4u:shadow_composite?0u:3u;
    std::vector<TexturePacket> textures;for(uint32_t slot=0;slot<texture_count;++slot){
        const uint32_t fetch_index=three_uv_wide && slot==3?13u:slot;
        try {textures.push_back(CopySceneTexture(context,fetch_index));}
        catch(const std::exception&){return;}}
    SceneEnvironmentCapture capture;capture.frame=context.current_frame;capture.order=gpu_order;capture.vertex_shader_hash=context.current_vertex_ucode_hash;
    capture.pixel_shader_hash=context.current_pixel_ucode_hash;capture.guest_indices=std::move(indices);capture.guest_vertices=std::move(vertices);
    capture.vertex_constants=constants;capture.pixel_constants=pixel_constants;capture.textures=std::move(textures);std::copy_n(state.dynamic_viewport,6,capture.viewport.begin());
    std::copy_n(state.ndc_scale,3,capture.ndc_scale.begin());std::copy_n(state.ndc_offset,3,capture.ndc_offset.begin());
    capture.primitive=context.current_primitive_type;capture.index_element_size=context.current_index_element_size;capture.vertex_fetch=95;
    capture.color_mask=state.rb_color_mask;capture.depth_control=state.rb_depthcontrol;capture.color_control=state.rb_colorcontrol;capture.blend_control=state.rb_blendcontrol[0];
    capture.alpha_reference_bits=state.rb_alpha_ref_bits;
    capture.mode_control=state.rb_modecontrol;capture.clip_control=state.pa_cl_clip_cntl;
    capture.vte_control=state.pa_cl_vte_cntl;capture.raster_control=state.pa_su_sc_mode_cntl;
    if(is_wide_shadow_depth(capture.vertex_shader_hash,capture.pixel_shader_hash) && (state.pa_su_sc_mode_cntl&(1u<<11))) {
        auto* runtime=rex::Runtime::instance();
        if(!runtime || !runtime->graphics_system())
            throw Error(ErrorCode::invalid_input,"Wide shadow polygon offset register file unavailable");
        const auto* registers=static_cast<rex::graphics::GraphicsSystem*>(runtime->graphics_system())->register_file();
        const float front_scale=std::bit_cast<float>(registers->values[0x2380]);
        const float front_offset=std::bit_cast<float>(registers->values[0x2381]);
        const float back_scale=std::bit_cast<float>(registers->values[0x2382]);
        const float back_offset=std::bit_cast<float>(registers->values[0x2383]);
        if(!std::isfinite(front_scale)||!std::isfinite(front_offset)||front_scale!=back_scale||front_offset!=back_offset)
            throw Error(ErrorCode::unsupported,"Wide shadow polygon offset face state differs");
        capture.depth_bias_constant_factor=front_offset*float(1u<<24);
        capture.depth_bias_slope_factor=front_scale*(1.0f/16.0f);
    }
    if(refractive) {
#if defined(REX_NATIVE_GUEST_SHADER_CONTROL_VERSION) && REX_NATIVE_GUEST_SHADER_CONTROL_VERSION == 1
        rex::graphics::NativeGuestShaderControl controls{};
        if(!context.read_current_shader_control ||
           !context.read_current_shader_control(context.command_context,&controls))return;
        capture.shader_controls.emplace();std::copy_n(controls.words,40,capture.shader_controls->begin());
#else
        return;
#endif
    }
    const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
    std::optional<DrawPacket> prepared;
    try {
        // Use the CPU library's recipe table instead of duplicating its shader
        // filenames here. LoadNativeShader still checks the source-bound pair.
        const auto& recipe=title_scene_shader_recipe(context.current_vertex_ucode_hash,
            context.current_pixel_ucode_hash);
        prepared=prepare_scene_environment_capture(BindSceneGeometry(std::move(capture)),
            LoadNativeShader(recipe.vertex_file,context.current_vertex_ucode_hash),
            LoadNativeShader(recipe.pixel_file,context.current_pixel_ucode_hash));
    }
    catch(const std::exception& error){std::ofstream out(root/"material-capture-errors.log",std::ios::app);out<<context.current_frame<<' '<<gpu_order<<' '<<std::hex<<context.current_vertex_ucode_hash<<' '<<context.current_pixel_ucode_hash<<std::dec<<' '<<error.what()<<'\n';return;}
    if(!prepared){VerifySceneNoOp(TitleSceneNoOpReason::fully_clipped_environment);return;}
    PublishPacket(*prepared,root/("live-scene-environment-order-"+std::to_string(gpu_order)+".ndraw"),save_scene_material_capture);
    if(gameplay_five_uv_lit)++gameplay_five_uv_lit_scenes_captured;else if(gameplay_four_uv_lit)++gameplay_four_uv_lit_scenes_captured;else if(gameplay_five_layer)++gameplay_five_layer_scenes_captured;else if(gameplay_vertex_lit)++gameplay_vertex_lit_scenes_captured;else if(gameplay_cross_lit)++gameplay_cross_lit_scenes_captured;else if(gameplay_lit)++gameplay_lit_scenes_captured;else if(gameplay_seven_layer||gameplay_six_layer)++gameplay_seven_layer_scenes_captured;else ++environment_scenes_captured;
    if(!CompactNativeMeasurementDiagnostics())REXLOG_INFO("native environment scene capture: frame={} order={} textures={}",context.current_frame,gpu_order,texture_count);
}
bool IsSceneCaptureFrame(const rex::graphics::NativeGuestOutputProbeContext& context) {
    if(material_capture_frame)return context.current_frame==material_capture_frame;
    // Every caller still validates its exact source family and payload. A
    // later legacy capture anchor must not gate already-qualified scene work.
    return REXCVAR_GET(native_title_live_scene_min_order) && gpu_order>=REXCVAR_GET(native_title_live_scene_min_order) &&
        context.current_frame>=EffectiveMinimumSceneFrame() &&
        material_candidate_frames>=MaterialCandidateFrameSkip();
}
void CaptureGroundScene(const rex::graphics::NativeGuestOutputProbeContext& context) {
    const auto* spec=ground_material_spec(context.current_vertex_ucode_hash,context.current_pixel_ucode_hash);
    if(!spec || !IsSceneCaptureFrame(context) ||
       context.current_primitive_type!=6 || !context.current_indexed || context.current_index_element_size!=2 ||
       context.current_geometry.vertex_binding_count!=1 || context.current_geometry.vertex_fetch_constants[0]!=95 ||
       context.current_textures.used_fetch_mask!=((1u<<spec->asset_textures)-1u|0xC000u) ||
       !context.read_current_vertex_state || !context.read_current_pixel_constants)return;
    const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
    DrawPacket packet;
    try {
        GroundMaterialCapture capture;capture.frame=context.current_frame;capture.order=gpu_order;
        capture.vertex_shader_hash=spec->vertex_shader;capture.pixel_shader_hash=spec->pixel_shader;
        rex::graphics::NativeGuestVertexState state{};
        for(uint32_t first=0;first<256;first+=8) {
            std::array<uint32_t,8> requested{};for(uint32_t i=0;i<8;++i)requested[i]=first+i;
            rex::graphics::NativeGuestVertexState vb{};rex::graphics::NativeGuestShaderConstants pb{};
            if(!context.read_current_vertex_state(context.command_context,requested.data(),requested.size(),&vb) ||
               vb.constant_count!=requested.size() || vb.captured_vertex_fetch_count!=1 || vb.vertex_fetch_indices[0]!=95 ||
               !context.read_current_pixel_constants(context.command_context,requested.data(),requested.size(),&pb) ||
               pb.constant_count!=requested.size())return;
            if(!first)state=vb;
            for(uint32_t i=0;i<8;++i) {
                if(vb.constant_indices[i]!=first+i || pb.constant_indices[i]!=first+i)return;
                std::copy_n(vb.constant_bits[i],4,capture.vertex_constants[first+i].begin());
                std::copy_n(pb.constant_bits[i],4,capture.pixel_constants[first+i].begin());
            }
        }
        const auto index_bytes=context.current_geometry.index_size_bytes,vertex_bytes=context.current_geometry.vertex_size_bytes[0];
        if(!index_bytes || !vertex_bytes || uint64_t(index_bytes)+vertex_bytes>4*1024*1024)return;
        capture.indices.resize(index_bytes);capture.vertices.resize(vertex_bytes);
        if(!ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.index_guest_base,capture.indices.data(),index_bytes) ||
           !ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.vertex_guest_bases[0],capture.vertices.data(),vertex_bytes))return;
        for(uint32_t slot=0;slot<spec->asset_textures;++slot) {
            std::array<uint32_t,6> fetch{};std::copy_n(context.current_textures.fetch_dwords[slot],6,fetch.begin());
            capture.fetch_words[slot]=fetch;
            capture.assets.push_back(CopySceneTexture(context,slot));
        }
        capture.primitive=context.current_primitive_type;capture.index_element_size=context.current_index_element_size;
        capture.index_offset=state.vgt_indx_offset;capture.vertex_fetch=95;capture.vertex_endian=state.vertex_fetch_words[0][1]&3;
        std::copy_n(state.dynamic_viewport,6,capture.viewport.begin());
        std::copy_n(state.ndc_scale,3,capture.ndc_scale.begin());std::copy_n(state.ndc_offset,3,capture.ndc_offset.begin());
        for(size_t k=0;k<2;++k) {
            capture.scissor[k]=state.dynamic_scissor_offset[k];
            const int64_t end=int64_t(state.dynamic_scissor_offset[k])+state.dynamic_scissor_extent[k];
            if(end>INT32_MAX)return;capture.scissor[k+2]=int32_t(end);
        }
        capture.color_mask=state.rb_color_mask;capture.depth_control=state.rb_depthcontrol;
        capture.color_control=state.rb_colorcontrol;capture.mode_control=state.rb_modecontrol;
        capture.blend_control=state.rb_blendcontrol[0];capture.alpha_reference_bits=state.rb_alpha_ref_bits;
        packet=adapt_ground_material_capture(BindSceneGeometry(std::move(capture)),LoadNativeShader("ground.vert.spv",spec->vertex_shader),
            LoadNativeShader(spec->fragment,spec->pixel_shader));
    } catch(const std::exception& error) {
        std::ofstream out(root/"material-capture-errors.log",std::ios::app);
        out<<context.current_frame<<' '<<gpu_order<<" ground "<<error.what()<<'\n';return;
    }
    PublishPacket(packet,root/("live-scene-ground-order-"+std::to_string(gpu_order)+".ndraw"),
        [](const DrawPacket&,const std::filesystem::path&){throw Error(ErrorCode::unsupported,"Ground materials require native FD transport");});
    ++ground_scenes_captured;
    if(!CompactNativeMeasurementDiagnostics())REXLOG_INFO("native ground scene capture: frame={} order={} textures={}",context.current_frame,gpu_order,packet.textures.size());
}
void CaptureShadowLayeredScene(const rex::graphics::NativeGuestOutputProbeContext& context) {
    const auto layout=shadow_layered_layout(context.current_vertex_ucode_hash,context.current_pixel_ucode_hash);
    if(!layout.stride || !IsSceneCaptureFrame(context) ||
       context.current_primitive_type!=6 || !context.current_indexed || context.current_index_element_size!=2 ||
       context.current_geometry.vertex_binding_count!=1 || context.current_geometry.vertex_fetch_constants[0]!=95 ||
       context.current_textures.used_fetch_mask!=(0xC000u|((1u<<layout.assets)-1)) ||
       !context.read_current_vertex_state || !context.read_current_pixel_constants)return;
    const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
    std::optional<DrawPacket> prepared;
    try {
        SceneShadowLayeredCapture capture;capture.frame=context.current_frame;capture.order=gpu_order;
        capture.vertex_shader_hash=context.current_vertex_ucode_hash;capture.pixel_shader_hash=context.current_pixel_ucode_hash;
        rex::graphics::NativeGuestVertexState state{};
        for(uint32_t first=0;first<256;first+=8) {
            std::array<uint32_t,8> requested{};for(uint32_t i=0;i<8;++i)requested[i]=first+i;
            rex::graphics::NativeGuestVertexState vb{};rex::graphics::NativeGuestShaderConstants pb{};
            if(!context.read_current_vertex_state(context.command_context,requested.data(),requested.size(),&vb) ||
               vb.constant_count!=requested.size() || vb.captured_vertex_fetch_count!=1 || vb.vertex_fetch_indices[0]!=95 ||
               !context.read_current_pixel_constants(context.command_context,requested.data(),requested.size(),&pb) ||
               pb.constant_count!=requested.size())return;
            if(!first)state=vb;
            for(uint32_t i=0;i<8;++i) {
                if(vb.constant_indices[i]!=first+i || pb.constant_indices[i]!=first+i)return;
                std::copy_n(vb.constant_bits[i],4,capture.vertex_constants[first+i].begin());
                std::copy_n(pb.constant_bits[i],4,capture.pixel_constants[first+i].begin());
            }
        }
        const auto index_bytes=context.current_geometry.index_size_bytes,vertex_bytes=context.current_geometry.vertex_size_bytes[0];
        if(!index_bytes || !vertex_bytes || vertex_bytes%layout.stride || uint64_t(index_bytes)+vertex_bytes>4*1024*1024)return;
        capture.guest_indices.resize(index_bytes);capture.guest_vertices.resize(vertex_bytes);
        if(!ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.index_guest_base,capture.guest_indices.data(),index_bytes) ||
           !ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.vertex_guest_bases[0],capture.guest_vertices.data(),vertex_bytes))return;
        for(uint32_t slot=0;slot<layout.assets;++slot) {
            capture.textures.push_back(CopySceneTexture(context,slot));
        }
        capture.primitive=context.current_primitive_type;capture.index_element_size=context.current_index_element_size;
        capture.vertex_fetch=95;
        std::copy_n(state.dynamic_viewport,6,capture.viewport.begin());
        std::copy_n(state.ndc_scale,3,capture.ndc_scale.begin());std::copy_n(state.ndc_offset,3,capture.ndc_offset.begin());
        for(size_t k=0;k<2;++k) {
            capture.scissor[k]=state.dynamic_scissor_offset[k];
            const int64_t end=int64_t(state.dynamic_scissor_offset[k])+state.dynamic_scissor_extent[k];
            if(end>INT32_MAX)return;capture.scissor[k+2]=int32_t(end);
        }
        capture.color_mask=state.rb_color_mask;capture.depth_control=state.rb_depthcontrol;
        capture.color_control=state.rb_colorcontrol;capture.mode_control=state.rb_modecontrol;
        capture.blend_control=state.rb_blendcontrol[0];
        capture.alpha_reference_bits=state.rb_alpha_ref_bits;
        capture.raster_control=state.pa_su_sc_mode_cntl;
        prepared=prepare_scene_shadow_layered_capture(BindSceneGeometry(std::move(capture)),LoadNativeShader(context.current_vertex_ucode_hash==0x9D204F4DF91FAB64ull?"scene_material_9d20.vert.spv":context.current_vertex_ucode_hash==0x43569E53C6F172F7ull?"scene_material_4356.vert.spv":context.current_vertex_ucode_hash==0xF81044A00FE830A7ull?"scene_material_f810.vert.spv":layout.tangent_normal?"scene_material_f32f.vert.spv":"scene_material_96b1.vert.spv",context.current_vertex_ucode_hash),
            LoadNativeShader(context.current_pixel_ucode_hash==0xA596D292460FE279ull?"scene_material_a596.frag.spv":context.current_pixel_ucode_hash==0xDEDA5BD9E1D0DE98ull?"scene_material_deda.frag.spv":context.current_pixel_ucode_hash==0x226AECBB7585FBC9ull?"scene_material_226a.frag.spv":context.current_pixel_ucode_hash==0x5FD2AB7C058BE27Full?"scene_material_5fd2.frag.spv":context.current_pixel_ucode_hash==0x526C73593E1D3EE6ull?"scene_material_526c.frag.spv":context.current_pixel_ucode_hash==0x6F69939770F9256Eull?"scene_material_6f69.frag.spv":context.current_pixel_ucode_hash==0x25568CBCFDAEFC96ull?"scene_material_2556.frag.spv":context.current_pixel_ucode_hash==0x04E22EC4DD5BBE4Aull?"scene_material_04e2.frag.spv":context.current_pixel_ucode_hash==0x3CB30A72FBDCFF12ull?"scene_material_3cb3.frag.spv":context.current_pixel_ucode_hash==0x47A1169829F2BB5Aull?"scene_material_47a1.frag.spv":context.current_pixel_ucode_hash==0xC9661314B76C117Bull?"scene_material_c966.frag.spv":context.current_pixel_ucode_hash==0xD5C9F298D804D1DAull?"scene_material_d5c9.frag.spv":context.current_pixel_ucode_hash==0x741074DBB9C3F50Dull?"scene_material_7410.frag.spv":context.current_pixel_ucode_hash==0xEA9B993AD6CFC0A8ull?"scene_material_ea9b.frag.spv":layout.tangent_normal?"scene_material_f969.frag.spv":layout.assets==3?"scene_material_5826.frag.spv":layout.assets==4?"scene_material_8933.frag.spv":"scene_material_ddb0.frag.spv",context.current_pixel_ucode_hash));
    } catch(const std::exception& error) {
        std::ofstream out(root/"material-capture-errors.log",std::ios::app);
        out<<context.current_frame<<' '<<gpu_order<<" shadow_layered "<<std::hex<<context.current_vertex_ucode_hash<<' '<<context.current_pixel_ucode_hash<<std::dec<<' '<<error.what()<<'\n';return;
    }
    if(!prepared){VerifySceneNoOp(TitleSceneNoOpReason::fully_clipped_environment);return;}
    const auto& packet=*prepared;
    PublishPacket(packet,root/("live-scene-shadow-layered-order-"+std::to_string(gpu_order)+".ndraw"),
        save_scene_material_capture);
    ++shadow_layered_scenes_captured;
    if(!CompactNativeMeasurementDiagnostics())REXLOG_INFO("native shadow layered scene capture: frame={} order={} textures={}",context.current_frame,gpu_order,packet.textures.size());
}
bool WantsGroundMaterialAudit(const rex::graphics::NativeGuestOutputProbeContext& context) {
    if(!REXCVAR_GET(native_title_ground_material_audit))return false;
    const auto vs=context.current_vertex_ucode_hash,ps=context.current_pixel_ucode_hash;
    return (vs==0x5F660D40B7EA01ECull && ps==0x0A1886B0ECF24E9Full) ||
           (vs==0x59CF48B746C1BD62ull && ps==0x9BCFA0BAF6D51D3Aull) ||
           (vs==0x59529EEA22EB82BEull &&
            (ps==0x7F96BB3455D28F5Full || ps==0xCA585AB18310A237ull)) ||
           (vs==0xD8A7C6C9422B5728ull &&
            (ps==0xCA7AD8EAB515B691ull || ps==0xD9F534C4C36B03E2ull));
}
void AuditGroundMaterial(const rex::graphics::NativeGuestOutputProbeContext& context) {
    if(!WantsGroundMaterialAudit(context) || ground_material_audit_count>=128 ||
       !context.read_current_pixel_constants)return;
    std::array<std::array<uint32_t,4>,256> vertex{},pixel{};
    for(uint32_t first=0;first<256;first+=8) {
        std::array<uint32_t,8> requested{};for(uint32_t i=0;i<8;++i)requested[i]=first+i;
        rex::graphics::NativeGuestVertexState vb{};rex::graphics::NativeGuestShaderConstants pb{};
        if(!context.read_current_vertex_state(context.command_context,requested.data(),requested.size(),&vb) ||
           vb.constant_count!=requested.size() ||
           !context.read_current_pixel_constants(context.command_context,requested.data(),requested.size(),&pb) ||
           pb.constant_count!=requested.size())return;
        for(uint32_t i=0;i<8;++i) {
            if(vb.constant_indices[i]!=first+i || pb.constant_indices[i]!=first+i)return;
            std::copy_n(vb.constant_bits[i],4,vertex[first+i].begin());
            std::copy_n(pb.constant_bits[i],4,pixel[first+i].begin());
        }
    }
    const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path()/"ground-material-audit";
    std::filesystem::create_directories(root);
    const auto stem="frame-"+std::to_string(context.current_frame)+"-order-"+std::to_string(gpu_order);
    std::ostringstream record;
    record<<"{\"frame\":"<<context.current_frame<<",\"order\":"<<gpu_order
          <<",\"vertex_shader\":"<<context.current_vertex_ucode_hash<<",\"pixel_shader\":"<<context.current_pixel_ucode_hash;
    for(const auto& bank:{std::pair{"vertex_constants",&vertex},std::pair{"pixel_constants",&pixel}}) {
        record<<",\""<<bank.first<<"\":[";
        for(uint32_t i=0;i<256;++i) {if(i)record<<',';record<<'['<<i;for(auto bits:(*bank.second)[i])record<<','<<bits;record<<']';}
        record<<']';
    }
    record<<",\"textures\":[";bool comma=false;
    for(uint32_t slot=0;slot<16;++slot) {
        if(!(context.current_textures.used_fetch_mask&(1u<<slot)))continue;
        if(comma)record<<',';comma=true;
        std::array<uint32_t,6> fetch{};std::copy_n(context.current_textures.fetch_dwords[slot],6,fetch.begin());
        record<<"{\"fetch\":"<<slot<<",\"fetch_words\":[";
        for(uint32_t i=0;i<6;++i){if(i)record<<',';record<<fetch[i];}record<<']';
        if(slot==14 || slot==15) {
            // These identify live GPU shadow targets, not fresh CPU assets.
            record<<",\"gpu_shadow_target\":true}";continue;
        }
        std::optional<TexturePacket> texture;
        try {texture=copy_title_texture(fetch,[](void*,uint32_t address,void* out,size_t size){return Read(reinterpret_cast<void*>(1),address,out,size);},nullptr);}
        catch(const std::exception& error) {
            std::ofstream errors(root/"errors.log",std::ios::app);
            errors<<context.current_frame<<' '<<gpu_order<<' '<<slot<<' '<<error.what()<<'\n';
            record<<",\"copy_failed\":true}";continue;
        }
        const auto& t=*texture;const auto bytes=t.bytes();
        const bool retained=bytes.size()<=512ull*1024*1024-ground_material_audit_bytes;
        const auto name=stem+"-fetch-"+std::to_string(slot)+".bin";
        if(retained) {
            if(std::filesystem::space(root).available<bytes.size()+64*1024*1024)
                throw Error(ErrorCode::backpressure,"Ground material audit space");
            std::ofstream payload(root/name,std::ios::binary|std::ios::trunc);
            payload.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());payload.close();
            if(!payload)throw Error(ErrorCode::invalid_input,"Ground material audit texture write");
            ground_material_audit_bytes+=bytes.size();
        }
        record<<",\"binary\":\""<<(retained?name:"")<<"\",\"bytes\":"<<bytes.size()
              <<",\"layout\":["<<t.width<<','<<t.height<<','<<t.row_bytes<<','<<uint32_t(t.format)
              <<','<<uint32_t(t.min_filter)<<','<<uint32_t(t.mag_filter)<<','<<uint32_t(t.address_u)<<','<<uint32_t(t.address_v)<<"]}";
    }
    record<<"]}\n";std::ofstream out(root/"draws.jsonl",std::ios::app);out<<record.str();out.close();
    if(!out)throw Error(ErrorCode::invalid_input,"Ground material audit metadata write");
    ++ground_material_audit_count;
}
void AuditSceneGeometry(const rex::graphics::NativeGuestOutputProbeContext& context) {
    if((!REXCVAR_GET(native_title_scene_geometry_audit) && !WantsGroundMaterialAudit(context)) || scene_geometry_audit_count>=4096 ||
       !IsSceneCaptureFrame(context) ||
       !context.current_indexed || context.current_primitive_type!=6 || !context.read_current_vertex_state)return;
    const auto& geometry=context.current_geometry;
    if(!geometry.vertex_binding_count || geometry.vertex_binding_count>4 || !geometry.index_size_bytes)return;
    uint64_t size=geometry.index_size_bytes;
    for(uint32_t i=0;i<geometry.vertex_binding_count;++i)size+=geometry.vertex_size_bytes[i];
    if(size>4*1024*1024 || size>256ull*1024*1024-scene_geometry_audit_bytes)return;
    const uint32_t requested[]={224,225,226,227};rex::graphics::NativeGuestVertexState state{};
    if(!context.read_current_vertex_state(context.command_context,requested,4,&state) || state.constant_count!=4)return;
    std::vector<uint8_t> bytes(size);
    if(!ReadSceneGeometry(reinterpret_cast<void*>(1),geometry.index_guest_base,bytes.data(),geometry.index_size_bytes))return;
    size_t offset=geometry.index_size_bytes;
    for(uint32_t i=0;i<geometry.vertex_binding_count;++i) {
        if(!ReadSceneGeometry(reinterpret_cast<void*>(1),geometry.vertex_guest_bases[i],bytes.data()+offset,geometry.vertex_size_bytes[i]))return;
        offset+=geometry.vertex_size_bytes[i];
    }
    const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path()/"scene-geometry-audit";
    std::filesystem::create_directories(root);
    const auto name="frame-"+std::to_string(context.current_frame)+"-order-"+std::to_string(gpu_order)+".bin";
    std::ofstream payload(root/name,std::ios::binary|std::ios::trunc);
    payload.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());payload.close();
    if(!payload)throw Error(ErrorCode::invalid_input,"Scene geometry audit payload write");
    std::ofstream out(root/"draws.jsonl",std::ios::app);
    out<<"{\"frame\":"<<context.current_frame<<",\"order\":"<<gpu_order<<",\"binary\":\""<<name<<"\",\"vertex_shader\":"
       <<context.current_vertex_ucode_hash<<",\"pixel_shader\":"<<context.current_pixel_ucode_hash
       <<",\"index_bytes\":"<<geometry.index_size_bytes<<",\"index_element_size\":"<<context.current_index_element_size
       <<",\"index_offset\":"<<state.vgt_indx_offset<<",\"streams\":[";
    for(uint32_t i=0;i<geometry.vertex_binding_count;++i) {
        if(i)out<<',';out<<'['<<geometry.vertex_fetch_constants[i]<<','<<geometry.vertex_size_bytes[i]<<']';
    }
    out<<"],\"vertex_fetches\":[";
    for(uint32_t i=0;i<state.captured_vertex_fetch_count;++i) {
        if(i)out<<',';out<<'['<<state.vertex_fetch_indices[i]<<','<<state.vertex_fetch_words[i][0]<<','<<state.vertex_fetch_words[i][1]<<']';
    }
    out<<"],\"vertex_constants\":[";
    for(uint32_t i=0;i<state.constant_count;++i){if(i)out<<',';out<<'['<<state.constant_indices[i];for(auto bits:state.constant_bits[i])out<<','<<bits;out<<']';}
    out<<"],\"viewport\":[";for(uint32_t i=0;i<6;++i){if(i)out<<',';out<<state.dynamic_viewport[i];}
    out<<"],\"color_mask\":"<<state.rb_color_mask<<",\"depth_control\":"<<state.rb_depthcontrol
       <<",\"color_control\":"<<state.rb_colorcontrol<<",\"mode_control\":"<<state.rb_modecontrol
       <<",\"blend_control\":"<<state.rb_blendcontrol[0]<<",\"vte_control\":"<<state.pa_cl_vte_cntl
       <<",\"clip_control\":"<<state.pa_cl_clip_cntl<<",\"sc_mode_control\":"<<state.pa_su_sc_mode_cntl;
#if defined(REX_NATIVE_GUEST_VERTEX_STATE_VERSION) && REX_NATIVE_GUEST_VERTEX_STATE_VERSION >= 4
    out<<",\"poly_offset_bits\":["<<state.pa_su_poly_offset_front_scale_bits<<','<<state.pa_su_poly_offset_front_offset_bits
       <<','<<state.pa_su_poly_offset_back_scale_bits<<','<<state.pa_su_poly_offset_back_offset_bits<<']';
#else
    // The output probe runs synchronously inside IssueDraw. Older SDK
    // contracts don't carry polygon offset, but the active register file at
    // this callback is therefore the exact state of this audited draw.
    if(auto* runtime=rex::Runtime::instance()) {
        if(auto* active=runtime->graphics_system()) {
            auto* graphics=static_cast<rex::graphics::GraphicsSystem*>(active);
            const auto* registers=graphics->register_file();
            out<<",\"poly_offset_bits\":["<<registers->values[0x2380]<<','<<registers->values[0x2381]
               <<','<<registers->values[0x2382]<<','<<registers->values[0x2383]<<']';
        }
    }
#endif
    out<<",\"vertex_control\":"<<state.pa_su_vtx_cntl<<",\"texture_mask\":"<<context.current_textures.used_fetch_mask
       <<",\"alpha_reference_bits\":"<<state.rb_alpha_ref_bits<<",\"scissor\":["<<state.dynamic_scissor_offset[0]<<','<<state.dynamic_scissor_offset[1]
       <<','<<state.dynamic_scissor_extent[0]<<','<<state.dynamic_scissor_extent[1]<<"]}\n";
    out.close();if(!out)throw Error(ErrorCode::invalid_input,"Scene geometry audit metadata write");
    ++scene_geometry_audit_count;scene_geometry_audit_bytes+=size;
    AuditGroundMaterial(context);
}
void CensusSceneCandidate(const rex::graphics::NativeGuestOutputProbeContext& context) {
    if(scene_candidate_census_count>=4096 ||
       context.current_frame<EffectiveMinimumSceneFrame() ||
       gpu_order<200 || context.current_primitive_type!=6 || !context.current_indexed) return;
    const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
    std::ofstream out(root/"scene-candidates.csv",std::ios::app);
    if(!out) return;
    if(!scene_candidate_census_count)
        out<<"frame,order,vertex_shader,pixel_shader,bindings,texture_mask,index_count,index_bytes\n";
    out<<context.current_frame<<','<<gpu_order<<','<<std::hex
       <<context.current_vertex_ucode_hash<<','<<context.current_pixel_ucode_hash<<std::dec<<','
       <<context.current_geometry.vertex_binding_count<<','<<context.current_textures.used_fetch_mask<<','
       <<context.current_index_count<<','<<context.current_geometry.index_size_bytes<<'\n';
    ++scene_candidate_census_count;
}
void CensusAlternateAtmosphere(const rex::graphics::NativeGuestOutputProbeContext& context) {
    if(alternate_atmosphere_census_count>=3 ||
       context.current_frame<EffectiveMinimumSceneFrame() ||
       context.current_primitive_type!=6 || !context.current_indexed ||
       context.current_vertex_ucode_hash!=0x59F026591AE87B4Bull ||
       context.current_pixel_ucode_hash!=0xB1D8A40AFFC1CE16ull ||
       context.current_geometry.vertex_binding_count!=1 || context.current_textures.used_fetch_mask!=3 ||
       context.current_geometry.vertex_fetch_constants[0]!=95 || !context.read_current_vertex_state) return;
    const uint32_t low[]={0,1,2,3,4,5,6,7};
    const uint32_t mid[]={155};
    const uint32_t high[]={224,225,226,227,253,254,255};
    rex::graphics::NativeGuestVertexState low_state{},mid_state{},high_state{};
    if(!context.read_current_vertex_state(context.command_context,low,std::size(low),&low_state) ||
       low_state.constant_count!=std::size(low) || low_state.captured_vertex_fetch_count!=1 ||
       !context.read_current_vertex_state(context.command_context,mid,std::size(mid),&mid_state) ||
       mid_state.constant_count!=std::size(mid) || mid_state.captured_vertex_fetch_count!=1 ||
       !context.read_current_vertex_state(context.command_context,high,std::size(high),&high_state) ||
       high_state.constant_count!=std::size(high) || high_state.captured_vertex_fetch_count!=1) return;
    const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
    std::ofstream out(root/"alternate-atmosphere-census.jsonl",std::ios::app);
    out<<"{\"frame\":"<<context.current_frame<<",\"order\":"<<gpu_order
       <<",\"vertex_bytes\":"<<context.current_geometry.vertex_size_bytes[0]<<",\"constants\":[";
    bool first=true;
    for(const auto* batch:{&low_state,&mid_state,&high_state}) for(uint32_t i=0;i<batch->constant_count;++i) {
        if(!first)out<<',';first=false;out<<"{\"index\":"<<batch->constant_indices[i]<<",\"bits\":[";
        for(uint32_t word=0;word<4;++word){if(word)out<<',';out<<batch->constant_bits[i][word];}out<<"]}";}
    out<<"]}\n";out.close();if(out)++alternate_atmosphere_census_count;
}
void ResetSceneCaptureForNextFrame(uint64_t current_frame) {
    const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
    const auto request=root/"native-next-frame";
    uint64_t retired=0;
    if(CpuFrameAssemblyEnabled()) {
        retired=material_capture_frame;
        if(!retired || current_frame<=retired)return;
        std::error_code ignored;std::filesystem::remove(request,ignored);
    } else {
        if(!std::filesystem::exists(request)) return;
        std::ifstream in(request);in>>retired;
        if(!in || !retired || retired!=material_capture_frame || current_frame<=retired) return;
        std::filesystem::remove(request);
    }
    first_scene_capture_frame=0;first_textured_scene_capture_frame=0;
    first_scene_capture_order=0;first_textured_scene_capture_order=0;
    material_capture_frame=0;sky_capture_frame=0;
    gpu_join_ui_captured=0;
    atmosphere_scenes_captured=postfx_scenes_captured=material_scenes_captured=0;compact_postfx_graph=false;
    shadow_layered_scenes_captured=0;
    environment_scenes_captured=gameplay_lit_scenes_captured=gameplay_seven_layer_scenes_captured=gameplay_cross_lit_scenes_captured=gameplay_vertex_lit_scenes_captured=gameplay_five_layer_scenes_captured=gameplay_four_uv_lit_scenes_captured=gameplay_five_uv_lit_scenes_captured=0;
    gameplay_environment_frame=false;
    gameplay_textured_scenes_captured=0;
    ground_scenes_captured=0;
    material_candidate_frame=0;
    const auto skip=MaterialCandidateFrameSkip();
    material_candidate_frames=skip?skip-1:0;
    REXLOG_INFO("native scene capture: rearmed after retired frame={} current_frame={}",retired,current_frame);
}
void CaptureFirstScene(const rex::graphics::NativeGuestOutputProbeContext& context) {
    if((first_scene_capture_frame==context.current_frame && !CpuFrameAssemblyEnabled()) ||
       (material_capture_frame && context.current_frame!=material_capture_frame) ||
       context.current_frame<EffectiveMinimumSceneFrame() ||
       context.current_primitive_type!=6 || !context.current_indexed ||
       context.current_vertex_ucode_hash!=0xD29F793A3627368Full ||
       context.current_pixel_ucode_hash!=0x12F19B8755C3166Eull ||
       context.current_geometry.vertex_binding_count!=1 || !context.read_current_vertex_state) return;
    if(!material_capture_frame) {
        if(material_candidate_frame!=context.current_frame) {
            material_candidate_frame=context.current_frame;++material_candidate_frames;
        }
        if(material_candidate_frames<MaterialCandidateFrameSkip()) return;
        if(gpu_order<REXCVAR_GET(native_title_live_scene_min_order)) return;
    }
    const uint32_t constants[]={0,1,2,3,4};
    const uint32_t high_constants[]={177,178,224,225,226,227,254,255};
    const uint32_t pixel_constant=255;
    rex::graphics::NativeGuestVertexState state{};
    rex::graphics::NativeGuestVertexState high_state{};
    rex::graphics::NativeGuestShaderConstants pixel_state{};
    if(!context.read_current_vertex_state(context.command_context,constants,std::size(constants),&state) ||
       state.captured_vertex_fetch_count!=1 || state.constant_count!=std::size(constants) ||
       !context.read_current_vertex_state(context.command_context,high_constants,std::size(high_constants),&high_state) ||
       high_state.captured_vertex_fetch_count!=1 || high_state.constant_count!=std::size(high_constants) ||
       !context.read_current_pixel_constants ||
       !context.read_current_pixel_constants(context.command_context,&pixel_constant,1,&pixel_state) ||
       pixel_state.constant_count!=1 || pixel_state.constant_indices[0]!=pixel_constant) return;
    std::vector<uint8_t> indices(context.current_geometry.index_size_bytes);
    std::vector<uint8_t> vertices(context.current_geometry.vertex_size_bytes[0]);
    if(indices.empty() || indices.size()>4*1024*1024 || vertices.empty() || vertices.size()>4*1024*1024 ||
       !ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.index_guest_base,indices.data(),indices.size()) ||
       !ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.vertex_guest_bases[0],vertices.data(),vertices.size())) return;
    const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
    if(!CompactNativeMeasurementDiagnostics()) {
        auto binary=root/"first-scene.bin.pending";
        std::ofstream payload(binary,std::ios::binary|std::ios::trunc);
        payload.write(reinterpret_cast<const char*>(indices.data()),indices.size());
        payload.write(reinterpret_cast<const char*>(vertices.data()),vertices.size());payload.close();
        if(!payload) throw Error(ErrorCode::invalid_input,"First scene payload write");
        std::filesystem::rename(binary,root/"first-scene.bin");
        auto json=root/"first-scene.json.pending";std::ofstream out(json);
        out<<"{\"frame\":"<<context.current_frame<<",\"order\":"<<gpu_order
           <<",\"vertex_shader\":"<<context.current_vertex_ucode_hash<<",\"pixel_shader\":"<<context.current_pixel_ucode_hash
           <<",\"primitive\":"<<context.current_primitive_type<<",\"count\":"<<context.current_index_count
           <<",\"index_element_size\":"<<context.current_index_element_size<<",\"index_bytes\":"<<indices.size()
           <<",\"vertex_bytes\":"<<vertices.size()<<",\"fetch\":"<<context.current_geometry.vertex_fetch_constants[0]
           <<",\"fetch_words\":["<<state.vertex_fetch_words[0][0]<<','<<state.vertex_fetch_words[0][1]<<"],\"constants\":[";
        bool first_constant=true;
        for(const auto* batch:{&state,&high_state})for(uint32_t i=0;i<batch->constant_count;++i) {
            if(!first_constant)out<<',';first_constant=false;out<<"{\"index\":"<<batch->constant_indices[i]<<",\"bits\":[";
            for(uint32_t word=0;word<4;++word) {if(word) out<<',';out<<batch->constant_bits[i][word];}out<<"]}";}
        out<<"],\"viewport\":[";for(uint32_t i=0;i<6;++i){if(i)out<<',';out<<state.dynamic_viewport[i];}
        out<<"],\"scissor\":["<<state.dynamic_scissor_offset[0]<<','<<state.dynamic_scissor_offset[1]<<','<<state.dynamic_scissor_extent[0]<<','<<state.dynamic_scissor_extent[1]
           <<"],\"raster\":{\"color_mask\":"<<state.rb_color_mask<<",\"depth_control\":"<<state.rb_depthcontrol<<",\"color_control\":"<<state.rb_colorcontrol
           <<",\"mode_control\":"<<state.rb_modecontrol<<",\"blend_control\":"<<state.rb_blendcontrol[0]<<"}}\n";out.close();
        if(!out) throw Error(ErrorCode::invalid_input,"First scene metadata write");
    }
    const auto index_bytes=indices.size(),vertex_bytes=vertices.size();
    SceneColorCapture capture;capture.frame=context.current_frame;capture.order=gpu_order;
    capture.vertex_shader_hash=context.current_vertex_ucode_hash;capture.pixel_shader_hash=context.current_pixel_ucode_hash;
    capture.guest_indices=std::move(indices);capture.guest_vertices=std::move(vertices);
    for(const auto* batch:{&state,&high_state})for(uint32_t i=0;i<batch->constant_count;++i) {
        std::array<uint32_t,4> bits{};std::copy_n(batch->constant_bits[i],4,bits.begin());
        capture.vertex_constants[batch->constant_indices[i]]=bits;
    }
    capture.pixel_constant255.emplace();std::copy_n(pixel_state.constant_bits[0],4,capture.pixel_constant255->begin());
    std::copy_n(state.dynamic_viewport,6,capture.viewport.begin());capture.primitive=context.current_primitive_type;
    capture.index_element_size=context.current_index_element_size;capture.vertex_fetch=context.current_geometry.vertex_fetch_constants[0];
    capture.color_mask=state.rb_color_mask;capture.depth_control=state.rb_depthcontrol;capture.color_control=state.rb_colorcontrol;
    capture.mode_control=state.rb_modecontrol;capture.blend_control=state.rb_blendcontrol[0];
    capture.alpha_reference_bits=state.rb_alpha_ref_bits;
    capture.clip_control=state.pa_cl_clip_cntl;capture.vte_control=state.pa_cl_vte_cntl;capture.raster_control=state.pa_su_sc_mode_cntl;
    auto packet=prepare_scene_color_capture(BindSceneGeometry(std::move(capture)),
        LoadNativeShader("scene_color_homogeneous.vert.spv",context.current_vertex_ucode_hash),
        LoadNativeShader("scene_color.frag.spv",context.current_pixel_ucode_hash));
    if(!packet){VerifySceneNoOp(TitleSceneNoOpReason::fully_clipped_color);return;}
    PublishPacket(*packet,root/"live-scene-color.ndraw",save_scene_color_capture);
    if(!CompactNativeMeasurementDiagnostics())std::filesystem::rename(root/"first-scene.json.pending",root/"first-scene.json");
    first_scene_capture_frame=context.current_frame;first_scene_capture_order=gpu_order;
    // This synchronous copy owns the complete guest ranges and draw state. It
    // is scene input for native rasterization, not a claim that the original
    // GPU staging epoch has been suppressed or replaced.
    if(!CompactNativeMeasurementDiagnostics())REXLOG_INFO("native scene capture: frame={} order={} index_bytes={} vertex_bytes={} synchronous_guest_copy=true",
        context.current_frame,gpu_order,index_bytes,vertex_bytes);
}
void CaptureConstantColorScene(const rex::graphics::NativeGuestOutputProbeContext& context) {
    if(context.current_vertex_ucode_hash!=0x0F30F0B79B26A1D5ull || context.current_pixel_ucode_hash!=0x2083547B9A88B49Cull ||
       !IsSceneCaptureFrame(context) || !context.current_indexed ||
       context.current_primitive_type!=6 || context.current_index_element_size!=2 ||
       context.current_geometry.vertex_binding_count!=1 || context.current_geometry.vertex_fetch_constants[0]!=95 ||
       context.current_textures.used_fetch_mask || !context.read_current_vertex_state || !context.read_current_pixel_constants)return;
    const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
    const uint32_t requested[]={0,224,225,226,227},pixel_row=255;
    rex::graphics::NativeGuestVertexState state{};rex::graphics::NativeGuestShaderConstants pixel{};
    if(!context.read_current_vertex_state(context.command_context,requested,std::size(requested),&state) ||
       state.constant_count!=std::size(requested) || !context.read_current_pixel_constants(context.command_context,&pixel_row,1,&pixel) ||
       pixel.constant_count!=1 || pixel.constant_indices[0]!=255)
        throw Error(ErrorCode::invalid_input,"Constant-color scene matrix/pixel oracle unavailable");
    SceneColorCapture capture;capture.frame=context.current_frame;capture.order=gpu_order;
    capture.vertex_shader_hash=context.current_vertex_ucode_hash;capture.pixel_shader_hash=context.current_pixel_ucode_hash;
    const auto ib=context.current_geometry.index_size_bytes,vb=context.current_geometry.vertex_size_bytes[0];
    if(!ib || !vb || vb%28 || uint64_t(ib)+vb>4*1024*1024)
        throw Error(ErrorCode::invalid_input,"Constant-color scene geometry shape");
    capture.guest_indices.resize(ib);capture.guest_vertices.resize(vb);
    if(!ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.index_guest_base,capture.guest_indices.data(),ib) ||
       !ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.vertex_guest_bases[0],capture.guest_vertices.data(),vb))
        throw Error(ErrorCode::invalid_input,"Constant-color scene geometry oracle unavailable");
    for(size_t i=0;i<std::size(requested);++i) {
        if(state.constant_indices[i]!=requested[i])throw Error(ErrorCode::invalid_input,"Constant-color scene constant index differs");
        std::copy_n(state.constant_bits[i],4,capture.vertex_constants[requested[i]].begin());
    }
    capture.pixel_constant255.emplace();std::copy_n(pixel.constant_bits[0],4,capture.pixel_constant255->begin());
    std::copy_n(state.dynamic_viewport,6,capture.viewport.begin());capture.primitive=6;capture.index_element_size=2;capture.vertex_fetch=95;
    capture.color_mask=state.rb_color_mask;capture.depth_control=state.rb_depthcontrol;capture.color_control=state.rb_colorcontrol;
    capture.mode_control=state.rb_modecontrol;capture.blend_control=state.rb_blendcontrol[0];
    capture.alpha_reference_bits=state.rb_alpha_ref_bits;
    capture.clip_control=state.pa_cl_clip_cntl;capture.vte_control=state.pa_cl_vte_cntl;capture.raster_control=state.pa_su_sc_mode_cntl;
    const auto packet=prepare_scene_color_capture(BindSceneGeometry(std::move(capture)),LoadNativeShader("scene_color.vert.spv",context.current_vertex_ucode_hash),
        LoadNativeShader("scene_color.frag.spv",context.current_pixel_ucode_hash));
    if(!packet){VerifySceneNoOp(TitleSceneNoOpReason::fully_clipped_color);return;}
    PublishPacket(*packet,root/("live-scene-constant-color-order-"+std::to_string(gpu_order)+".ndraw"),save_scene_color_capture);
    if(!CompactNativeMeasurementDiagnostics())REXLOG_INFO("native constant-color scene capture: frame={} order={} pixel_c255x={:08X}",context.current_frame,gpu_order,pixel.constant_bits[0][0]);
}
void CaptureWorldPixelState(const rex::graphics::NativeGuestOutputProbeContext& context,
                           const rex::graphics::NativeGuestVertexState& state,SceneTexturedCapture& capture) {
    const uint32_t requested=0;rex::graphics::NativeGuestShaderConstants pixel{};
    if(!context.read_current_pixel_constants ||
       !context.read_current_pixel_constants(context.command_context,&requested,1,&pixel) ||
       pixel.constant_count!=1 || pixel.constant_indices[0]!=0)
        throw Error(ErrorCode::invalid_input,"World textured pixel c0 unavailable");
    std::array<uint32_t,4> color{};std::copy_n(pixel.constant_bits[0],4,color.begin());capture.pixel_color=color;
    capture.alpha_reference_bits=state.rb_alpha_ref_bits;
    const int64_t right=int64_t(state.dynamic_scissor_offset[0])+state.dynamic_scissor_extent[0];
    const int64_t bottom=int64_t(state.dynamic_scissor_offset[1])+state.dynamic_scissor_extent[1];
    if(right>std::numeric_limits<int32_t>::max() || bottom>std::numeric_limits<int32_t>::max())
        throw Error(ErrorCode::invalid_input,"World textured scissor overflow");
    capture.scissor=std::array<int32_t,4>{state.dynamic_scissor_offset[0],state.dynamic_scissor_offset[1],int32_t(right),int32_t(bottom)};
}
void CaptureFirstTexturedScene(const rex::graphics::NativeGuestOutputProbeContext& context) {
    if(first_textured_scene_capture_frame==context.current_frame ||
       (material_capture_frame && context.current_frame!=material_capture_frame) ||
       (!material_capture_frame &&
        (first_scene_capture_frame!=context.current_frame || gpu_order!=first_scene_capture_order+1)) ||
       context.current_primitive_type!=6 || !context.current_indexed ||
       context.current_vertex_ucode_hash!=0xDE49B6743186CEB8ull ||
       context.current_pixel_ucode_hash!=0x15941A9C1062510Full ||
       context.current_geometry.vertex_binding_count!=1 || context.current_textures.used_fetch_mask!=1 ||
       !context.read_current_vertex_state) return;
    const uint32_t constants[]={0,224,225,226,227};
    rex::graphics::NativeGuestVertexState state{};
    if(!context.read_current_vertex_state(context.command_context,constants,std::size(constants),&state) ||
       state.captured_vertex_fetch_count!=1 || state.constant_count!=std::size(constants)) return;
    std::vector<uint8_t> indices(context.current_geometry.index_size_bytes);
    std::vector<uint8_t> vertices(context.current_geometry.vertex_size_bytes[0]);
    if(indices.empty() || vertices.size()!=96 ||
       !ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.index_guest_base,indices.data(),indices.size()) ||
       !ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.vertex_guest_bases[0],vertices.data(),vertices.size())) return;
    std::array<uint32_t,6> fetch{};std::copy_n(context.current_textures.fetch_dwords[0],6,fetch.begin());
    auto texture=CopySceneTexture(context,0);
    const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
    if(!CompactNativeMeasurementDiagnostics()) {
        auto binary=root/"first-textured-scene.bin.pending";std::ofstream payload(binary,std::ios::binary|std::ios::trunc);
        payload.write(reinterpret_cast<const char*>(indices.data()),indices.size());
        payload.write(reinterpret_cast<const char*>(vertices.data()),vertices.size());
        payload.write(reinterpret_cast<const char*>(texture.rgba.data()),texture.rgba.size());payload.close();
        if(!payload) throw Error(ErrorCode::invalid_input,"First textured scene payload write");
        std::filesystem::rename(binary,root/"first-textured-scene.bin");
        auto json=root/"first-textured-scene.json.pending";std::ofstream out(json);
        out<<"{\"frame\":"<<context.current_frame<<",\"order\":"<<gpu_order
           <<",\"vertex_shader\":"<<context.current_vertex_ucode_hash<<",\"pixel_shader\":"<<context.current_pixel_ucode_hash
           <<",\"primitive\":6,\"count\":"<<context.current_index_count<<",\"index_element_size\":"<<context.current_index_element_size
           <<",\"index_bytes\":"<<indices.size()<<",\"vertex_bytes\":"<<vertices.size()<<",\"vertex_stride\":24,\"fetch\":95"
           <<",\"texture_bytes\":"<<texture.rgba.size()<<",\"texture_width\":"<<texture.width<<",\"texture_height\":"<<texture.height
           <<",\"texture_row_bytes\":"<<texture.row_bytes<<",\"texture_format\":"<<uint32_t(texture.format)
           <<",\"texture_min_filter\":"<<uint32_t(texture.min_filter)<<",\"texture_mag_filter\":"<<uint32_t(texture.mag_filter)
           <<",\"texture_address_u\":"<<uint32_t(texture.address_u)<<",\"texture_address_v\":"<<uint32_t(texture.address_v)
           <<",\"constants\":[";
        for(uint32_t i=0;i<state.constant_count;++i) {if(i) out<<',';out<<"{\"index\":"<<state.constant_indices[i]<<",\"bits\":[";
            for(uint32_t word=0;word<4;++word) {if(word) out<<',';out<<state.constant_bits[i][word];}out<<"]}";}
        out<<"],\"viewport\":[";for(uint32_t i=0;i<6;++i){if(i)out<<',';out<<state.dynamic_viewport[i];}
        out<<"],\"scissor\":["<<state.dynamic_scissor_offset[0]<<','<<state.dynamic_scissor_offset[1]<<','<<state.dynamic_scissor_extent[0]<<','<<state.dynamic_scissor_extent[1]
           <<"],\"raster\":{\"color_mask\":"<<state.rb_color_mask<<",\"depth_control\":"<<state.rb_depthcontrol<<",\"color_control\":"<<state.rb_colorcontrol
           <<",\"mode_control\":"<<state.rb_modecontrol<<",\"blend_control\":"<<state.rb_blendcontrol[0]<<"}}\n";out.close();
        if(!out) throw Error(ErrorCode::invalid_input,"First textured scene metadata write");
    }
    const auto index_bytes=indices.size(),vertex_bytes=vertices.size(),texture_bytes=texture.rgba.size();
    SceneTexturedCapture capture;capture.frame=context.current_frame;capture.order=gpu_order;
    capture.vertex_shader_hash=context.current_vertex_ucode_hash;capture.pixel_shader_hash=context.current_pixel_ucode_hash;
    capture.guest_indices=std::move(indices);capture.guest_vertices=std::move(vertices);capture.texture=std::move(texture);
    for(uint32_t i=0;i<state.constant_count;++i){std::array<uint32_t,4> bits{};std::copy_n(state.constant_bits[i],4,bits.begin());capture.vertex_constants[state.constant_indices[i]]=bits;}
    std::copy_n(state.dynamic_viewport,6,capture.viewport.begin());capture.primitive=context.current_primitive_type;
    std::copy_n(state.ndc_scale,3,capture.ndc_scale.begin());std::copy_n(state.ndc_offset,3,capture.ndc_offset.begin());
    capture.index_element_size=context.current_index_element_size;capture.vertex_fetch=context.current_geometry.vertex_fetch_constants[0];
    capture.color_mask=state.rb_color_mask;capture.depth_control=state.rb_depthcontrol;capture.color_control=state.rb_colorcontrol;
    capture.mode_control=state.rb_modecontrol;capture.blend_control=state.rb_blendcontrol[0];
    CaptureWorldPixelState(context,state,capture);
    const auto native_packet=root/"live-scene.ndraw";
    std::error_code remove_error;std::filesystem::remove(native_packet,remove_error);
    if(remove_error) throw Error(ErrorCode::invalid_input,"Stale native textured scene removal");
    if(auto packet=adapt_scene_world_textured_capture(BindSceneGeometry(std::move(capture)),
        LoadNativeShader("scene_textured.vert.spv",context.current_vertex_ucode_hash),
        LoadNativeShader("scene_world_textured.frag.spv",context.current_pixel_ucode_hash)))
        PublishPacket(*packet,native_packet,save_scene_textured_capture);
    if(!CompactNativeMeasurementDiagnostics())std::filesystem::rename(root/"first-textured-scene.json.pending",root/"first-textured-scene.json");
    first_textured_scene_capture_frame=context.current_frame;first_textured_scene_capture_order=gpu_order;
    if(!CompactNativeMeasurementDiagnostics())REXLOG_INFO("native textured scene capture: frame={} order={} index_bytes={} vertex_bytes={} texture_bytes={} synchronous_guest_copy=true",
        context.current_frame,gpu_order,index_bytes,vertex_bytes,texture_bytes);
}
void AuditWorldTexture(const rex::graphics::NativeGuestOutputProbeContext& context,
                      const rex::graphics::NativeGuestVertexState& state,
                      const std::vector<uint8_t>& indices,const std::vector<uint8_t>& vertices,
                      const TexturePacket& texture) {
    if(!REXCVAR_GET(native_title_world_texture_audit) || world_texture_audit_count>=256)return;
    const uint32_t requested=0;rex::graphics::NativeGuestShaderConstants pixel{};
    const bool pixel_valid=context.read_current_pixel_constants &&
        context.read_current_pixel_constants(context.command_context,&requested,1,&pixel) &&
        pixel.constant_count==1 && pixel.constant_indices[0]==0;
    const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path()/"world-texture-audit";
    std::filesystem::create_directories(root);
    const auto size=indices.size()+vertices.size()+texture.bytes().size();
    const auto name="frame-"+std::to_string(context.current_frame)+"-order-"+std::to_string(gpu_order)+".bin";
    const bool retained=size<=512ull*1024*1024-world_texture_audit_bytes;
    if(retained) {
        std::ofstream data(root/name,std::ios::binary|std::ios::trunc);
        for(const auto bytes:{std::span<const uint8_t>(indices),std::span<const uint8_t>(vertices),texture.bytes()})
            data.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());
        data.close();if(!data)throw Error(ErrorCode::invalid_input,"World texture audit payload write");
        world_texture_audit_bytes+=size;
    }
    uint32_t alpha_min=255,alpha_max=0;
    for(size_t offset=16;offset<vertices.size();offset+=24){alpha_min=std::min(alpha_min,uint32_t(vertices[offset]));alpha_max=std::max(alpha_max,uint32_t(vertices[offset]));}
    std::ofstream out(root/"draws.jsonl",std::ios::app);
    out<<"{\"frame\":"<<context.current_frame<<",\"order\":"<<gpu_order<<",\"binary\":\""<<(retained?name:"")
       <<"\",\"index_bytes\":"<<indices.size()<<",\"vertex_bytes\":"<<vertices.size()<<",\"texture_bytes\":"<<texture.bytes().size()
       <<",\"index_element_size\":"<<context.current_index_element_size<<",\"alpha_min\":"<<alpha_min<<",\"alpha_max\":"<<alpha_max
       <<",\"color_mask\":"<<state.rb_color_mask<<",\"depth_control\":"<<state.rb_depthcontrol<<",\"color_control\":"<<state.rb_colorcontrol
       <<",\"mode_control\":"<<state.rb_modecontrol<<",\"blend_control\":"<<state.rb_blendcontrol[0]<<",\"alpha_reference_bits\":"<<state.rb_alpha_ref_bits
       <<",\"pixel_c0_valid\":"<<(pixel_valid?"true":"false")<<",\"pixel_c0\":[";
    for(uint32_t i=0;i<4;++i){if(i)out<<',';out<<(pixel_valid?pixel.constant_bits[0][i]:0);}
    out<<"],\"vertex_constants\":[";
    for(uint32_t i=0;i<state.constant_count;++i){if(i)out<<',';out<<'['<<state.constant_indices[i];for(auto bits:state.constant_bits[i])out<<','<<bits;out<<']';}
    out<<"],\"viewport\":[";for(uint32_t i=0;i<6;++i){if(i)out<<',';out<<state.dynamic_viewport[i];}
    out<<"],\"scissor\":["<<state.dynamic_scissor_offset[0]<<','<<state.dynamic_scissor_offset[1]<<','<<state.dynamic_scissor_extent[0]<<','<<state.dynamic_scissor_extent[1]
       <<"],\"texture\":["<<texture.width<<','<<texture.height<<','<<texture.row_bytes<<','<<uint32_t(texture.format)<<','<<uint32_t(texture.min_filter)<<','<<uint32_t(texture.mag_filter)<<','<<uint32_t(texture.address_u)<<','<<uint32_t(texture.address_v)
       <<"],\"texture_fingerprint\":"<<title_texture_fingerprint(texture.bytes())
       <<",\"fetch_word4\":"<<context.current_textures.fetch_dwords[0][4]<<"}\n";
    out.close();if(!out)throw Error(ErrorCode::invalid_input,"World texture audit metadata write");
    ++world_texture_audit_count;
}
void CaptureGameplayTexturedScene(const rex::graphics::NativeGuestOutputProbeContext& context) {
    if(!IsSceneCaptureFrame(context) ||
       context.current_primitive_type!=6 || !context.current_indexed ||
       context.current_vertex_ucode_hash!=0xDE49B6743186CEB8ull ||
       context.current_pixel_ucode_hash!=0x15941A9C1062510Full ||
       context.current_geometry.vertex_binding_count!=1 || context.current_geometry.vertex_fetch_constants[0]!=95 ||
       context.current_geometry.vertex_size_bytes[0]%24 || context.current_textures.used_fetch_mask!=1 ||
       !context.read_current_vertex_state) return;
    const uint32_t constants[]={0,224,225,226,227};
    rex::graphics::NativeGuestVertexState state{};
    if(!context.read_current_vertex_state(context.command_context,constants,std::size(constants),&state) ||
       state.captured_vertex_fetch_count!=1 || state.constant_count!=std::size(constants)) return;
    std::vector<uint8_t> indices(context.current_geometry.index_size_bytes);
    std::vector<uint8_t> vertices(context.current_geometry.vertex_size_bytes[0]);
    if(indices.empty() || vertices.empty() ||
       !ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.index_guest_base,indices.data(),indices.size()) ||
       !ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.vertex_guest_bases[0],vertices.data(),vertices.size())) return;
    std::array<uint32_t,6> fetch{};std::copy_n(context.current_textures.fetch_dwords[0],6,fetch.begin());
    auto texture=CopySceneTexture(context,0);
    AuditWorldTexture(context,state,indices,vertices,texture);
    // The leading world draw is also eligible for the general world family.
    // Keep its optional source audit, but publish that draw only once.
    if(first_textured_scene_capture_frame==context.current_frame && first_textured_scene_capture_order==gpu_order)return;
    SceneTexturedCapture capture;capture.frame=context.current_frame;capture.order=gpu_order;
    capture.vertex_shader_hash=context.current_vertex_ucode_hash;capture.pixel_shader_hash=context.current_pixel_ucode_hash;
    capture.guest_indices=std::move(indices);capture.guest_vertices=std::move(vertices);capture.texture=std::move(texture);
    for(uint32_t i=0;i<state.constant_count;++i){std::array<uint32_t,4> bits{};std::copy_n(state.constant_bits[i],4,bits.begin());capture.vertex_constants[state.constant_indices[i]]=bits;}
    std::copy_n(state.dynamic_viewport,6,capture.viewport.begin());capture.primitive=context.current_primitive_type;
    std::copy_n(state.ndc_scale,3,capture.ndc_scale.begin());std::copy_n(state.ndc_offset,3,capture.ndc_offset.begin());
    capture.index_element_size=context.current_index_element_size;capture.vertex_fetch=95;
    capture.color_mask=state.rb_color_mask;capture.depth_control=state.rb_depthcontrol;capture.color_control=state.rb_colorcontrol;
    capture.mode_control=state.rb_modecontrol;capture.blend_control=state.rb_blendcontrol[0];
    CaptureWorldPixelState(context,state,capture);
    if(auto packet=adapt_scene_world_textured_capture(BindSceneGeometry(std::move(capture)),
        LoadNativeShader("scene_textured.vert.spv",context.current_vertex_ucode_hash),
        LoadNativeShader("scene_world_textured.frag.spv",context.current_pixel_ucode_hash))) {
        const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
        PublishPacket(*packet,root/("live-scene-textured-order-"+std::to_string(gpu_order)+".ndraw"),save_scene_textured_capture);
        ++gameplay_textured_scenes_captured;
    }
}
void CaptureDepthScene(const rex::graphics::NativeGuestOutputProbeContext& context) {
    const bool plain=context.current_vertex_ucode_hash==0x4A38EF3E53965DEAull &&
        context.current_geometry.vertex_binding_count==1 && !context.current_textures.used_fetch_mask;
    const bool plain_42fb=context.current_vertex_ucode_hash==0x42FB43A9CF72C756ull &&
        // CPU mode5 preparation supplies a null pixel source; the raw GPU
        // census reports A182 for the same depth-only draw.
        (context.current_pixel_ucode_hash==0 || context.current_pixel_ucode_hash==0xA182991C9EEE2B83ull) &&
        context.current_geometry.vertex_binding_count==1 && !context.current_textures.used_fetch_mask;
    const bool textured=(context.current_vertex_ucode_hash==0xA302D8E66E30062Cull ||
        context.current_vertex_ucode_hash==0x7AA3E7438F0570A9ull ||
        context.current_vertex_ucode_hash==0x96F25390C28C87E3ull) &&
        (context.current_pixel_ucode_hash==0xA182991C9EEE2B83ull ||
         context.current_pixel_ucode_hash==0x93AA152E704C802Aull) &&
        context.current_geometry.vertex_binding_count==2 && context.current_textures.used_fetch_mask==1;
    const uint32_t attribute_stride=context.current_vertex_ucode_hash==0x96F25390C28C87E3ull?24u:16u;
    const uint32_t position_stride=plain_42fb?36u:24u;
    const auto minimum_scene_order=REXCVAR_GET(native_title_live_scene_min_order);
    const auto minimum_scene_frame=EffectiveMinimumSceneFrame();
    // The audited depth families and depth-only raster state below delimit
    // the shadow passes. An absolute order window truncates the first cascade
    // and drops the second when scene topology moves the color anchor later.
    const bool leading_target_depth=!material_capture_frame && minimum_scene_order &&
       context.current_frame>=minimum_scene_frame;
    if((!material_capture_frame && material_candidate_frames<MaterialCandidateFrameSkip()) ||
       (!leading_target_depth && (!first_scene_capture_frame || context.current_frame<=first_scene_capture_frame)) ||
       (material_capture_frame && context.current_frame!=material_capture_frame) ||
       context.current_primitive_type!=6 || !context.current_indexed ||
       (!plain && !plain_42fb && !textured) ||
       !context.read_current_vertex_state) return;
    const uint32_t requested[]={224,225,226,227};
    rex::graphics::NativeGuestVertexState state{};
    if(!context.read_current_vertex_state(context.command_context,requested,std::size(requested),&state) ||
       state.captured_vertex_fetch_count!=(textured?2u:1u) || state.constant_count!=std::size(requested) ||
       context.current_geometry.vertex_fetch_constants[textured?1:0]!=95 ||
       context.current_geometry.vertex_size_bytes[textured?1:0]%position_stride ||
       (textured && (context.current_geometry.vertex_fetch_constants[0]!=94 || context.current_geometry.vertex_size_bytes[0]%attribute_stride))) return;
    if((state.rb_color_mask!=0 || state.rb_depthcontrol!=0x700736) && !CpuFrameAssemblyEnabled()) return;
    std::vector<uint8_t> indices(context.current_geometry.index_size_bytes);
    std::vector<uint8_t> positions(context.current_geometry.vertex_size_bytes[textured?1:0]);
    std::vector<uint8_t> attributes(textured?context.current_geometry.vertex_size_bytes[0]:0);
    if(indices.empty() || positions.empty() || (textured && attributes.empty()) ||
       !ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.index_guest_base,indices.data(),indices.size()) ||
       !ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.vertex_guest_bases[textured?1:0],positions.data(),positions.size()) ||
       (textured && !ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.vertex_guest_bases[0],attributes.data(),attributes.size()))) return;
    TexturePacket texture;
    std::array<uint32_t,6> texture_fetch0{};
    std::array<uint32_t,4> pixel_c0{};
    bool pixel_c0_valid=false;
    if(textured) {
        std::copy_n(context.current_textures.fetch_dwords[0],texture_fetch0.size(),texture_fetch0.begin());
        if(context.current_pixel_ucode_hash==0x93AA152E704C802Aull && context.current_index_count==64 &&
           context.read_current_pixel_constants) {
            const uint32_t requested=0;
            rex::graphics::NativeGuestShaderConstants pixel{};
            pixel_c0_valid=context.read_current_pixel_constants(context.command_context,&requested,1,&pixel) &&
                pixel.constant_count==1 && pixel.constant_indices[0]==requested;
            if(pixel_c0_valid) std::copy_n(pixel.constant_bits[0],pixel_c0.size(),pixel_c0.begin());
        }
        texture=CopySceneTexture(context,0);
    }
    const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
    const std::string stem="depth-scene-order-"+std::to_string(gpu_order);
    if(!CompactNativeMeasurementDiagnostics()) {
        auto binary=root/(stem+".bin.pending");std::ofstream payload(binary,std::ios::binary|std::ios::trunc);
        payload.write(reinterpret_cast<const char*>(indices.data()),indices.size());
        if(textured) payload.write(reinterpret_cast<const char*>(attributes.data()),attributes.size());
        payload.write(reinterpret_cast<const char*>(positions.data()),positions.size());
        if(textured) payload.write(reinterpret_cast<const char*>(texture.rgba.data()),texture.rgba.size());
        payload.close();
        if(!payload) throw Error(ErrorCode::invalid_input,"Depth scene payload write");
        std::filesystem::rename(binary,root/(stem+".bin"));
        auto json=root/(stem+".json.pending");std::ofstream out(json);
        out<<"{\"frame\":"<<context.current_frame<<",\"order\":"<<gpu_order
           <<",\"vertex_shader\":"<<context.current_vertex_ucode_hash<<",\"pixel_shader\":"<<context.current_pixel_ucode_hash
           <<",\"primitive\":6,\"count\":"<<context.current_index_count<<",\"index_element_size\":"<<context.current_index_element_size
           <<",\"index_bytes\":"<<indices.size()<<",\"vertex_bytes\":"<<positions.size()<<",\"vertex_stride\":"<<position_stride<<",\"fetch\":95"
           <<",\"samples\":"<<(1u<<((state.rb_surface_info>>16)&3))<<",\"textured\":"<<(textured?"true":"false");
        if(textured) out<<",\"attribute_bytes\":"<<attributes.size()<<",\"attribute_stride\":"<<attribute_stride<<",\"attribute_fetch\":94"
           <<",\"texture\":{\"bytes\":"<<texture.rgba.size()<<",\"width\":"<<texture.width<<",\"height\":"<<texture.height
           <<",\"row_bytes\":"<<texture.row_bytes<<",\"format\":"<<uint32_t(texture.format)
           <<",\"min_filter\":"<<uint32_t(texture.min_filter)<<",\"mag_filter\":"<<uint32_t(texture.mag_filter)
           <<",\"address_u\":"<<uint32_t(texture.address_u)<<",\"address_v\":"<<uint32_t(texture.address_v)<<'}';
        if(textured && context.current_pixel_ucode_hash==0x93AA152E704C802Aull && context.current_index_count==64) {
            out<<",\"fetch0\":[";
            for(size_t i=0;i<texture_fetch0.size();++i) {if(i)out<<',';out<<texture_fetch0[i];}
            out<<"],\"pixel_c0_valid\":"<<(pixel_c0_valid?"true":"false")<<",\"pixel_c0_bits\":[";
            for(size_t i=0;i<pixel_c0.size();++i) {if(i)out<<',';out<<pixel_c0[i];}
            out<<']';
        }
        out
           <<",\"constants\":[";
        for(uint32_t i=0;i<state.constant_count;++i) {if(i) out<<',';out<<"{\"index\":"<<state.constant_indices[i]<<",\"bits\":[";
            for(uint32_t word=0;word<4;++word) {if(word) out<<',';out<<state.constant_bits[i][word];}out<<"]}";}
        out<<"],\"viewport\":[";for(uint32_t i=0;i<6;++i){if(i)out<<',';out<<state.dynamic_viewport[i];}
        out<<"],\"ndc_offset\":["<<state.ndc_offset[0]<<','<<state.ndc_offset[1]
           <<"],\"sc_mode_control\":"<<state.pa_su_sc_mode_cntl
           <<",\"raster\":{\"color_mask\":"<<state.rb_color_mask<<",\"depth_control\":"<<state.rb_depthcontrol
           <<",\"color_control\":"<<state.rb_colorcontrol
           <<",\"alpha_reference_bits\":"<<state.rb_alpha_ref_bits<<"}}\n";
        out.close();if(!out) throw Error(ErrorCode::invalid_input,"Depth scene metadata write");
    }
    SceneDepthCapture capture;capture.frame=context.current_frame;capture.order=gpu_order;
    capture.samples=1u<<((state.rb_surface_info>>16)&3);
    const auto pixel_source_hash=plain_42fb?0ull:context.current_pixel_ucode_hash;
    capture.vertex_shader_hash=context.current_vertex_ucode_hash;
    // The exact 42FB depth-only recipe has no pixel source. The GPU program
    // still reports A182, but its prepared packet must match the CPU recipe.
    capture.pixel_shader_hash=pixel_source_hash;
    capture.guest_indices=std::move(indices);capture.guest_positions=std::move(positions);capture.guest_attributes=std::move(attributes);
    for(uint32_t i=0;i<state.constant_count;++i){std::array<uint32_t,4> bits{};std::copy_n(state.constant_bits[i],4,bits.begin());capture.vertex_constants[state.constant_indices[i]]=bits;}
    capture.texture=std::move(texture);std::copy_n(state.dynamic_viewport,6,capture.viewport.begin());capture.primitive=context.current_primitive_type;
    capture.index_element_size=context.current_index_element_size;capture.position_fetch=context.current_geometry.vertex_fetch_constants[textured?1:0];
    capture.position_stride=position_stride;
    capture.attribute_fetch=textured?context.current_geometry.vertex_fetch_constants[0]:0;capture.attribute_stride=textured?attribute_stride:0;
    capture.color_mask=state.rb_color_mask;capture.depth_control=state.rb_depthcontrol;capture.color_control=state.rb_colorcontrol;
    capture.raster_control=state.pa_su_sc_mode_cntl;
    capture.ndc_offset={state.ndc_offset[0],state.ndc_offset[1]};
    if(state.pa_su_sc_mode_cntl&(1u<<11)) {
        auto* runtime=rex::Runtime::instance();
        if(!runtime || !runtime->graphics_system())
            throw Error(ErrorCode::invalid_input,"Depth polygon offset register file unavailable");
        const auto* registers=static_cast<rex::graphics::GraphicsSystem*>(runtime->graphics_system())->register_file();
        const float front_scale=std::bit_cast<float>(registers->values[0x2380]);
        const float front_offset=std::bit_cast<float>(registers->values[0x2381]);
        const float back_scale=std::bit_cast<float>(registers->values[0x2382]);
        const float back_offset=std::bit_cast<float>(registers->values[0x2383]);
        if(!std::isfinite(front_scale)||!std::isfinite(front_offset)||front_scale!=back_scale||front_offset!=back_offset)
            throw Error(ErrorCode::unsupported,"Depth polygon offset face state differs");
        // Xenos stores an absolute float24 offset. Vulkan consumes a relative
        // float32 ULP factor; this is ReXGlue's 2^(21+3) conversion.
        capture.depth_bias_constant_factor=front_offset*float(1u<<24);
        capture.depth_bias_slope_factor=front_scale*(1.0f/16.0f);
    }
    capture.alpha_reference_bits=state.rb_alpha_ref_bits;capture.textured=textured;
    const bool guest_7aa3_93aa_alpha=textured &&
        context.current_vertex_ucode_hash==0x7AA3E7438F0570A9ull &&
        pixel_source_hash==0x93AA152E704C802Aull;
    const bool guest_swapped_a182_alpha=textured &&
        (context.current_vertex_ucode_hash==0xA302D8E66E30062Cull ||
         context.current_vertex_ucode_hash==0x96F25390C28C87E3ull) &&
        pixel_source_hash==0xA182991C9EEE2B83ull;
    auto packet=adapt_scene_depth_capture(BindSceneGeometry(std::move(capture)),
        LoadNativeShader(textured?"scene_depth_alpha.vert.spv":"scene_depth.vert.spv",context.current_vertex_ucode_hash),
        LoadNativeShader(guest_7aa3_93aa_alpha?"scene_depth_alpha_7aa3_93aa.frag.spv":
            guest_swapped_a182_alpha?"scene_depth_alpha_a182_swapped.frag.spv":
            textured?"scene_depth_alpha.frag.spv":"scene_depth.frag.spv",pixel_source_hash));
    PublishPacket(packet,root/("live-scene-depth-order-"+std::to_string(gpu_order)+".ndraw"),save_scene_depth_capture);
    if(!CompactNativeMeasurementDiagnostics())std::filesystem::rename(root/(stem+".json.pending"),root/(stem+".json"));
}
void CaptureFirstMaterialScene(const rex::graphics::NativeGuestOutputProbeContext& context) {
    const bool opaque_material=
        context.current_vertex_ucode_hash==0xA6C61FE21ED264EEull &&
        context.current_pixel_ucode_hash==0x737360EDE3DFF6C4ull;
    const bool blended_material=
        context.current_vertex_ucode_hash==0x0A56446023493031ull &&
        context.current_pixel_ucode_hash==0x83EDDE918C18FD73ull;
    const bool four_uv_material=
        context.current_vertex_ucode_hash==0x71C205B096F13FA5ull &&
        context.current_pixel_ucode_hash==0xADEE3761092EE0BBull;
    const bool five_uv_material=
        context.current_vertex_ucode_hash==0x1A1DAC5EAE5A0774ull &&
        context.current_pixel_ucode_hash==0x66CEEE9EC0308680ull;
    const bool steady_material=
        context.current_vertex_ucode_hash==0xA302D8E66E30062Cull &&
        context.current_pixel_ucode_hash==0xB866EEB4542EC5FCull;
    const bool steady_alt_material=
        context.current_vertex_ucode_hash==0x7AA3E7438F0570A9ull &&
        context.current_pixel_ucode_hash==0x2F3A906149E98635ull;
    const bool steady_four_uv_material=
        context.current_vertex_ucode_hash==0x7E9C57C0BC4E0556ull &&
        context.current_pixel_ucode_hash==0xA4EEA080BDF23326ull;
    const bool steady_five_uv_material=
        context.current_vertex_ucode_hash==0x96F25390C28C87E3ull &&
        context.current_pixel_ucode_hash==0x575A9FD6956A075Dull;
    const bool compact_lit_material=
        context.current_vertex_ucode_hash==0x1A807CB5CAF9350Eull &&
        context.current_pixel_ucode_hash==0xB6CE960981B58CC2ull;
    const bool simple_lit_material=context.current_vertex_ucode_hash==0x7AA3E7438F0570A9ull &&
        (context.current_pixel_ucode_hash==0xC7D3012D35182136ull || context.current_pixel_ucode_hash==0xDB8B041AD72C44A9ull);
    const bool reflective_material=context.current_vertex_ucode_hash==0xBAB3EAA3371DBD7Bull &&
        context.current_pixel_ucode_hash==0xA2300AF1AA66DC54ull;
    const bool cinematic_material=context.current_vertex_ucode_hash==0x1CBFF704987E8BC9ull &&
        context.current_pixel_ucode_hash==0xFBB69C4CC944E9F2ull;
    const bool any_five_uv=five_uv_material || steady_five_uv_material;
    const bool any_four_uv=four_uv_material || steady_four_uv_material || reflective_material || cinematic_material;
    const bool steady=steady_material || steady_alt_material || steady_four_uv_material || steady_five_uv_material;
    const uint32_t expected_texture_mask=reflective_material?0x201F:cinematic_material?0x200F:simple_lit_material?(context.current_pixel_ucode_hash==0xC7D3012D35182136ull?0x2001:0x2000):compact_lit_material?0x7:steady?(any_five_uv?0x201F:(any_four_uv?0x200F:0x2007)):
        (any_five_uv?0xE01F:(any_four_uv?0xE00F:0xE007));
    const uint32_t attribute_stride=compact_lit_material?32:(any_five_uv?24:(any_four_uv?20:16));
    if((material_capture_frame && context.current_frame!=material_capture_frame) ||
       context.current_primitive_type!=6 || !context.current_indexed ||
       (!opaque_material && !blended_material && !four_uv_material && !five_uv_material && !steady && !compact_lit_material && !simple_lit_material && !reflective_material && !cinematic_material) ||
       context.current_geometry.vertex_binding_count!=2 || context.current_textures.used_fetch_mask!=expected_texture_mask ||
       !context.read_current_vertex_state || !context.read_current_pixel_constants) return;
    rex::graphics::NativeGuestVertexState state{};
    std::array<std::array<uint32_t,4>,256> constants{};
    std::array<std::array<uint32_t,4>,256> pixel_constants{};
    for(uint32_t first=0;first<256;first+=8) {
        std::array<uint32_t,8> indices{};for(uint32_t i=0;i<8;++i) indices[i]=first+i;
        rex::graphics::NativeGuestVertexState batch{};
        if(!context.read_current_vertex_state(context.command_context,indices.data(),indices.size(),&batch) ||
           batch.constant_count!=indices.size() || batch.captured_vertex_fetch_count!=2) return;
        if(!first) state=batch;
        for(uint32_t i=0;i<8;++i) {
            if(batch.constant_indices[i]!=first+i) return;
            std::copy_n(batch.constant_bits[i],4,constants[first+i].begin());
        }
        rex::graphics::NativeGuestShaderConstants pixel_batch{};
        if(!context.read_current_pixel_constants(context.command_context,indices.data(),indices.size(),&pixel_batch) ||
           pixel_batch.constant_count!=indices.size()) return;
        for(uint32_t i=0;i<8;++i) {
            if(pixel_batch.constant_indices[i]!=first+i) return;
            std::copy_n(pixel_batch.constant_bits[i],4,pixel_constants[first+i].begin());
        }
    }
    std::vector<uint8_t> indices(context.current_geometry.index_size_bytes);
    std::array<std::vector<uint8_t>,2> vertices;
    for(uint32_t i=0;i<2;++i) vertices[i].resize(context.current_geometry.vertex_size_bytes[i]);
    if(indices.empty() || vertices[0].empty() || vertices[1].empty() ||
       !ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.index_guest_base,indices.data(),indices.size())) return;
    for(uint32_t i=0;i<2;++i)
        if(!ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.vertex_guest_bases[i],vertices[i].data(),vertices[i].size())) return;
    // Skip fully off-frustum instances so the first published material packet
    // is capable of changing the native target. This exact family uses fetch95
    // as a 24-byte stream beginning with BE float3 position.
    bool visible_vertex=false;
    for(size_t offset=0;offset+12<=vertices[1].size();offset+=24) {
        float source[4]{0,0,0,1};
        for(uint32_t component=0;component<3;++component) {
            uint32_t bits;std::memcpy(&bits,vertices[1].data()+offset+component*4,4);
            bits=std::byteswap(bits);std::memcpy(source+component,&bits,4);
        }
        if(!std::isfinite(source[0]) || !std::isfinite(source[1]) || !std::isfinite(source[2])) continue;
        float clip[4]{};
        for(uint32_t column=0;column<4;++column) for(uint32_t row=0;row<4;++row) {
            float value;std::memcpy(&value,&constants[224+row][column],4);clip[column]+=source[row]*value;
        }
        if(clip[3]>0 && clip[0]>=-clip[3] && clip[0]<=clip[3] && clip[1]>=-clip[3] &&
           clip[1]<=clip[3] && clip[2]>=0 && clip[2]<=clip[3]) {visible_vertex=true;break;}
    }
    // Large reflective meshes can cross the frustum without owning a vertex
    // strictly inside it. Their indexed triangles are clipped by the adapter.
    if(!visible_vertex && !reflective_material && !CpuFrameAssemblyEnabled()) return;
    if(!material_capture_frame) {
        if(!CpuFrameAssemblyEnabled()) {
            // Scene topology changes substantially between menus, cinematics and
            // character selection.  Lock to the observed color -> textured ->
            // material sequence instead of one historical absolute draw order.
            const auto minimum_scene_order=REXCVAR_GET(native_title_live_scene_min_order);
            const bool classic_anchor=first_scene_capture_frame==context.current_frame &&
                first_textured_scene_capture_frame==context.current_frame &&
                first_scene_capture_order>=minimum_scene_order &&
                first_textured_scene_capture_order==first_scene_capture_order+1 &&
                gpu_order==first_textured_scene_capture_order+1;
            // The alternate character-select topology begins directly with the
            // steady A302/B866 material family. Its explicit minimum order is the
            // ownership anchor; do not infer this mode from an arbitrary material
            // draw later in the frame.
            const bool material_leading_anchor=!first_scene_capture_frame &&
                !first_textured_scene_capture_frame && minimum_scene_order &&
                gpu_order==minimum_scene_order && (steady_material || opaque_material);
            if(!classic_anchor && !material_leading_anchor) return;
            if(classic_anchor && material_candidate_frames<=MaterialCandidateFrameSkip()) return;
        }
        material_capture_frame=context.current_frame;
    }
    // Keep the four common maps in stable descriptor slots, then carry the
    // additional authored maps used by the four/five-UV material families.
    // Shadow fetches 14/15 remain GPU-resident renderer targets.
    //
    // The authored material family's list is the recipe mask's bits - the same declaration the
    // packet path uses - and it kept a literal here long after that changed. The literal
    // `{0,1,2,13}` puts fetch 13 at index 3; the mask puts fetch 3 there for the `0x7f` and
    // `0x2007` families, whose fragments declare 0..6 and 0,1,2,13 respectively and never
    // mention 13 where the literal claims it. That is the whole of the texture-index-3
    // divergence: one packet prepared by this capture path and one by `convert`, disagreeing
    // about one slot, and `CompareCpuFramePacket` refusing to publish until they agree.
    //
    // The three named families keep their literals. Each pads with duplicates to reach the
    // descriptor count the adapter's positional checks expect, so for those the list is a
    // declared convention rather than a claim about which fetches exist.
    std::vector<uint32_t> fetches;
    // The named families' orders come from the generated table. This site and the packet build
    // used to hold their own copies of these literals, which is how a generated fragment's
    // descriptor bindings could disagree with the packet that bound them.
    if(cinematic_material || simple_lit_material || compact_lit_material) {
        const MaterialFamily family=cinematic_material?MaterialFamily::cinematic:
            simple_lit_material?(context.current_pixel_ucode_hash==0xC7D3012D35182136ull?
                MaterialFamily::simple_c7d3:MaterialFamily::simple_other):
            MaterialFamily::compact;
        const auto order=material_family_textures(family);
        fetches.assign(order.begin(),order.end());
    }
    bool fetch_from_mask=false;
    if(fetches.empty()) {
        uint32_t mask=0;
        try {
            mask=title_scene_shader_recipe(context.current_vertex_ucode_hash,
                context.current_pixel_ucode_hash).asset_mask;
        } catch(const Error&) {mask=0;}
        for(uint32_t slot=0;slot<14;++slot)if(mask&(1u<<slot))fetches.push_back(slot);
        // The mask is the source only when it can describe a material draw at all; below four
        // slots it is a recipe that does not describe this draw's texture set, and the literal
        // stands in for it.
        fetch_from_mask=fetches.size()>=4u;
        if(!fetch_from_mask)fetches.clear();
    }
    if(fetches.empty()) {
        const auto order=material_family_textures(MaterialFamily::fallback);
        fetches.assign(order.begin(),order.end());
    }
    std::vector<TexturePacket> textures;
    textures.reserve(fetches.size());
    for(uint32_t fetch_index:fetches)textures.push_back(CopySceneTexture(context,fetch_index));
    if(!compact_lit_material&&!simple_lit_material&&!cinematic_material&&!fetch_from_mask) try {
        for(const uint32_t fetch_index:{3u,4u}) {
            std::array<uint32_t,6> fetch{};std::copy_n(context.current_textures.fetch_dwords[fetch_index],6,fetch.begin());
            textures.push_back(CopySceneTexture(context,fetch_index));
            fetches.push_back(fetch_index);
        }
    } catch(const Error&) {
        // Four-UV shaders bind fetch 3 but leave fetch 4 unused. Preserve a
        // successfully copied fetch 3 when probing the absent fetch 4 fails;
        // the adapter pads only the unused descriptor slot.
    }
    const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
    const std::string stem="material-scene-order-"+std::to_string(gpu_order);
    if(!CompactNativeMeasurementDiagnostics()) {
        auto binary=root/(stem+".bin.pending");std::ofstream payload(binary,std::ios::binary|std::ios::trunc);
        payload.write(reinterpret_cast<const char*>(indices.data()),indices.size());
        for(const auto& stream:vertices) payload.write(reinterpret_cast<const char*>(stream.data()),stream.size());
        for(const auto& texture:textures) payload.write(reinterpret_cast<const char*>(texture.rgba.data()),texture.rgba.size());
        payload.close();if(!payload) throw Error(ErrorCode::invalid_input,"First material scene payload write");
        std::filesystem::rename(binary,root/(stem+".bin"));
        auto json=root/(stem+".json.pending");std::ofstream out(json);
        out<<"{\"frame\":"<<context.current_frame<<",\"order\":"<<gpu_order
           <<",\"vertex_shader\":"<<context.current_vertex_ucode_hash<<",\"pixel_shader\":"<<context.current_pixel_ucode_hash
           <<",\"primitive\":6,\"count\":"<<context.current_index_count<<",\"index_element_size\":"<<context.current_index_element_size
           <<",\"index_bytes\":"<<indices.size()<<",\"vgt_index_offset\":"<<state.vgt_indx_offset
           <<",\"vgt_min_index\":"<<state.vgt_min_vtx_indx<<",\"vgt_max_index\":"<<state.vgt_max_vtx_indx
           <<",\"vertex_streams\":[";
        for(uint32_t i=0;i<2;++i) {if(i)out<<',';out<<"{\"fetch\":"<<context.current_geometry.vertex_fetch_constants[i]
            <<",\"bytes\":"<<vertices[i].size()<<",\"stride\":"<<(i?24:attribute_stride)<<"}";}
        out<<"],\"textures\":[";
        for(uint32_t i=0;i<fetches.size();++i) {if(i)out<<',';const auto& t=textures[i];out<<"{\"fetch\":"<<fetches[i]
            <<",\"bytes\":"<<t.rgba.size()<<",\"width\":"<<t.width<<",\"height\":"<<t.height<<",\"row_bytes\":"<<t.row_bytes
            <<",\"format\":"<<uint32_t(t.format)<<",\"min_filter\":"<<uint32_t(t.min_filter)<<",\"mag_filter\":"<<uint32_t(t.mag_filter)
            <<",\"address_u\":"<<uint32_t(t.address_u)<<",\"address_v\":"<<uint32_t(t.address_v)<<"}";}
        out<<"],\"constants\":[";
        for(uint32_t i=0;i<constants.size();++i) {if(i)out<<',';out<<'['<<constants[i][0]<<','<<constants[i][1]<<','<<constants[i][2]<<','<<constants[i][3]<<']';}
        out<<"],\"pixel_constants\":[";
        for(uint32_t i=0;i<pixel_constants.size();++i) {if(i)out<<',';out<<'['<<pixel_constants[i][0]<<','<<pixel_constants[i][1]<<','<<pixel_constants[i][2]<<','<<pixel_constants[i][3]<<']';}
        out<<"],\"viewport\":[";for(uint32_t i=0;i<6;++i){if(i)out<<',';out<<state.dynamic_viewport[i];}
        out<<"],\"scissor\":["<<state.dynamic_scissor_offset[0]<<','<<state.dynamic_scissor_offset[1]<<','<<state.dynamic_scissor_extent[0]<<','<<state.dynamic_scissor_extent[1]
           <<"],\"raster\":{\"color_mask\":"<<state.rb_color_mask<<",\"depth_control\":"<<state.rb_depthcontrol<<",\"color_control\":"<<state.rb_colorcontrol
           <<",\"mode_control\":"<<state.rb_modecontrol<<",\"blend_controls\":["<<state.rb_blendcontrol[0]<<','<<state.rb_blendcontrol[1]<<','<<state.rb_blendcontrol[2]<<','<<state.rb_blendcontrol[3]<<"]}}\n";
        out.close();if(!out) throw Error(ErrorCode::invalid_input,"First material scene metadata write");
    }
    const auto index_bytes=indices.size(),attribute_bytes=vertices[0].size(),position_bytes=vertices[1].size();
    SceneMaterialCapture capture;capture.frame=context.current_frame;capture.order=gpu_order;
    capture.vertex_shader_hash=context.current_vertex_ucode_hash;capture.pixel_shader_hash=context.current_pixel_ucode_hash;
    capture.guest_indices=std::move(indices);capture.guest_attributes=std::move(vertices[0]);capture.guest_positions=std::move(vertices[1]);
    capture.vertex_constants=constants;capture.pixel_constants=pixel_constants;for(auto& texture:textures)capture.textures.push_back(std::move(texture));
    std::copy_n(state.dynamic_viewport,6,capture.viewport.begin());capture.primitive=context.current_primitive_type;capture.index_element_size=context.current_index_element_size;
    std::copy_n(state.ndc_scale,3,capture.ndc_scale.begin());std::copy_n(state.ndc_offset,3,capture.ndc_offset.begin());
    capture.attribute_fetch=context.current_geometry.vertex_fetch_constants[0];capture.position_fetch=context.current_geometry.vertex_fetch_constants[1];capture.attribute_stride=attribute_stride;
    capture.index_offset=std::int32_t(state.vgt_indx_offset);
    capture.color_mask=state.rb_color_mask;capture.depth_control=state.rb_depthcontrol;capture.color_control=state.rb_colorcontrol;
    capture.mode_control=state.rb_modecontrol;capture.raster_control=state.pa_su_sc_mode_cntl;
    capture.alpha_reference_bits=state.rb_alpha_ref_bits;capture.blend_control=state.rb_blendcontrol[0];
    const char* pixel_shader_name="scene_material_diffuse.frag.spv";
    if(context.current_pixel_ucode_hash==0x737360EDE3DFF6C4ull)
        pixel_shader_name="scene_material_737360.frag.spv";
    else if(context.current_pixel_ucode_hash==0xB866EEB4542EC5FCull)
        pixel_shader_name="scene_material_b866.frag.spv";
    else if(context.current_pixel_ucode_hash==0x2F3A906149E98635ull)
        pixel_shader_name="scene_material_2f3a906149e98635.frag.spv";
    else if(context.current_pixel_ucode_hash==0x83EDDE918C18FD73ull)
        pixel_shader_name="scene_material_83ed.frag.spv";
    else if(context.current_pixel_ucode_hash==0xADEE3761092EE0BBull)
        pixel_shader_name="scene_material_adee.frag.spv";
    else if(context.current_pixel_ucode_hash==0x66CEEE9EC0308680ull)
        pixel_shader_name=scene_material_fetch0_mode(
            std::span(context.current_textures.fetch_dwords[0],6))==SceneMaterialFetch0Mode::unsigned_xy?
            "scene_material_unsigned.frag.spv":"scene_material.frag.spv";
    else if(context.current_pixel_ucode_hash==0xB6CE960981B58CC2ull)
        pixel_shader_name="scene_material_b6ce.frag.spv";
    else if(context.current_pixel_ucode_hash==0xC7D3012D35182136ull)
        pixel_shader_name="scene_material_c7d3.frag.spv";
    else if(context.current_pixel_ucode_hash==0xDB8B041AD72C44A9ull)
        pixel_shader_name="scene_material_db8b.frag.spv";
    else if(context.current_pixel_ucode_hash==0xA2300AF1AA66DC54ull)
        pixel_shader_name="scene_material_a230.frag.spv";
    else if(context.current_pixel_ucode_hash==0xFBB69C4CC944E9F2ull)
        pixel_shader_name="scene_material_fbb6.frag.spv";
    const char* vertex_shader_name=steady_material?"scene_material_a302.vert.spv":blended_material?
        "scene_material_a564.vert.spv":context.current_vertex_ucode_hash==0x71C205B096F13FA5ull?
        "scene_material_71c.vert.spv":context.current_vertex_ucode_hash==0x1A807CB5CAF9350Eull?
        "scene_material_1a80.vert.spv":simple_lit_material?"scene_material_7aa_simple.vert.spv":reflective_material?
        "scene_material_bab3.vert.spv":cinematic_material?"scene_material_1cbf.vert.spv":any_five_uv?
        "scene_material_five_uv.vert.spv":"scene_material.vert.spv";
    DrawPacket packet;
    try {
        packet=adapt_scene_material_capture(BindSceneGeometry(std::move(capture)),LoadNativeShader(vertex_shader_name,context.current_vertex_ucode_hash),
            LoadNativeShader(pixel_shader_name,context.current_pixel_ucode_hash));
    } catch(const std::exception& error) {
        if(std::string_view(error.what())=="Scene material fully clipped") {
            VerifySceneNoOp(TitleSceneNoOpReason::fully_clipped_material);
            return;
        }
        std::ofstream errors(root/"material-capture-errors.log",std::ios::app);
        errors<<context.current_frame<<' '<<gpu_order<<' '<<std::hex<<context.current_vertex_ucode_hash<<' '
              <<context.current_pixel_ucode_hash<<std::dec<<' '<<error.what()<<'\n';
        return;
    }
    if(!CompactNativeMeasurementDiagnostics() && std::getenv("THPS_NATIVE_RETAIN_MATERIAL_PACKETS")) {
        auto evidence=root/"evidence";std::filesystem::create_directories(evidence);
        std::ostringstream name;name<<"material-order-"<<std::setfill('0')<<std::setw(3)<<packet.draw_id
            <<"-vs-"<<std::hex<<packet.vertex_shader.source_hash<<"-ps-"<<packet.pixel_shader.source_hash<<".ndraw";
        save_scene_material_capture(packet,evidence/name.str());
    }
    try {
        PublishPacket(packet,root/("live-scene-material-order-"+std::to_string(gpu_order)+".ndraw"),save_scene_material_capture);
    } catch(const std::exception& error) {
        std::ofstream errors(root/"material-capture-errors.log",std::ios::app);
        errors<<context.current_frame<<' '<<gpu_order<<' '<<std::hex<<context.current_vertex_ucode_hash<<' '
              <<context.current_pixel_ucode_hash<<std::dec<<" publication: "<<error.what()<<'\n';
        return;
    }
    if(!CompactNativeMeasurementDiagnostics())std::filesystem::rename(root/(stem+".json.pending"),root/(stem+".json"));
    ++material_scenes_captured;
    if(material_scenes_captured==1) {
        auto marker=root/"material-capture-frame.json.pending";std::ofstream frame(marker);
        frame<<"{\"frame\":"<<material_capture_frame<<"}\n";frame.close();
        if(!frame) throw Error(ErrorCode::invalid_input,"Material capture frame write");
        std::filesystem::rename(marker,root/"material-capture-frame.json");
    }
    if(!CompactNativeMeasurementDiagnostics())REXLOG_INFO("native material scene capture: frame={} order={} index_bytes={} vertex_bytes={},{} texture_count={} synchronous_guest_copy=true",
        context.current_frame,gpu_order,index_bytes,attribute_bytes,position_bytes,textures.size());
}
void CaptureAtmosphereScene(const rex::graphics::NativeGuestOutputProbeContext& context) {
    const bool atmosphere_vertex=context.current_vertex_ucode_hash==0xBAFD836703B3EE5Aull ||
        context.current_vertex_ucode_hash==0x59F026591AE87B4Bull;
    // The original capture-only path retained three representative atmosphere
    // draws. CPU frame assembly owns every qualified draw, so limiting it to
    // those samples leaves later packets prepared but never compared.
    const auto atmosphere_limit=active_scene_inputs?512u:3u;
    if(atmosphere_scenes_captured>=atmosphere_limit || !material_capture_frame || context.current_frame!=material_capture_frame ||
       context.current_primitive_type!=6 || !context.current_indexed ||
       !atmosphere_vertex ||
       context.current_pixel_ucode_hash!=0xB1D8A40AFFC1CE16ull ||
       context.current_geometry.vertex_binding_count!=1 || context.current_textures.used_fetch_mask!=3 ||
       !context.read_current_vertex_state) return;
    const uint32_t requested_low[]={0,1,2,3,4,5,6,7};
    const uint32_t requested_high[]={224,225,226,227,253,254,255};
    const uint32_t requested_mid[]={155};
    rex::graphics::NativeGuestVertexState state{};
    rex::graphics::NativeGuestVertexState high_state{};
    rex::graphics::NativeGuestVertexState mid_state{};
    if(!context.read_current_vertex_state(context.command_context,requested_low,std::size(requested_low),&state) ||
       state.captured_vertex_fetch_count!=1 || state.constant_count!=std::size(requested_low) ||
       !context.read_current_vertex_state(context.command_context,requested_high,std::size(requested_high),&high_state) ||
       high_state.captured_vertex_fetch_count!=1 || high_state.constant_count!=std::size(requested_high) ||
       !context.read_current_vertex_state(context.command_context,requested_mid,std::size(requested_mid),&mid_state) ||
       mid_state.captured_vertex_fetch_count!=1 || mid_state.constant_count!=std::size(requested_mid) ||
       context.current_geometry.vertex_fetch_constants[0]!=95) return;
    std::vector<uint8_t> indices(context.current_geometry.index_size_bytes);
    std::vector<uint8_t> vertices(context.current_geometry.vertex_size_bytes[0]);
    if(indices.empty() || vertices.empty() || vertices.size()%40 ||
       !ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.index_guest_base,indices.data(),indices.size()) ||
       !ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.vertex_guest_bases[0],vertices.data(),vertices.size())) return;
    std::array<TexturePacket,2> textures;
    for(uint32_t i=0;i<2;++i) {
        textures[i]=CopySceneTexture(context,i);
    }
    const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
    const std::string stem="atmosphere-scene-order-"+std::to_string(gpu_order);
    if(!CompactNativeMeasurementDiagnostics()) {
        auto binary=root/(stem+".bin.pending");std::ofstream payload(binary,std::ios::binary|std::ios::trunc);
        payload.write(reinterpret_cast<const char*>(indices.data()),indices.size());
        payload.write(reinterpret_cast<const char*>(vertices.data()),vertices.size());
        for(const auto& texture:textures) payload.write(reinterpret_cast<const char*>(texture.rgba.data()),texture.rgba.size());
        payload.close();if(!payload) throw Error(ErrorCode::invalid_input,"Atmosphere scene payload write");
        std::filesystem::rename(binary,root/(stem+".bin"));
        auto json=root/(stem+".json.pending");std::ofstream out(json);
        out<<"{\"frame\":"<<context.current_frame<<",\"order\":"<<gpu_order
           <<",\"primitive\":6,\"index_element_size\":"<<context.current_index_element_size
           <<",\"index_bytes\":"<<indices.size()<<",\"vertex_bytes\":"<<vertices.size()
           <<",\"vertex_stride\":40,\"fetch\":95,\"textures\":[";
        for(uint32_t i=0;i<2;++i) {if(i)out<<',';const auto& t=textures[i];out<<"{\"fetch\":"<<i
           <<",\"bytes\":"<<t.rgba.size()<<",\"width\":"<<t.width<<",\"height\":"<<t.height
           <<",\"row_bytes\":"<<t.row_bytes<<",\"format\":"<<uint32_t(t.format)
           <<",\"min_filter\":"<<uint32_t(t.min_filter)<<",\"mag_filter\":"<<uint32_t(t.mag_filter)
           <<",\"address_u\":"<<uint32_t(t.address_u)<<",\"address_v\":"<<uint32_t(t.address_v)<<'}';}
        out<<"],\"constants\":[";
        bool first_constant=true;
        for(const auto* batch:{&state,&mid_state,&high_state}) for(uint32_t i=0;i<batch->constant_count;++i) {
            if(!first_constant)out<<',';first_constant=false;out<<"{\"index\":"<<batch->constant_indices[i]<<",\"bits\":[";
            for(uint32_t word=0;word<4;++word){if(word)out<<',';out<<batch->constant_bits[i][word];}out<<"]}";}
        out<<"],\"viewport\":[";for(uint32_t i=0;i<6;++i){if(i)out<<',';out<<state.dynamic_viewport[i];}
        out<<"],\"raster\":{\"color_mask\":"<<state.rb_color_mask<<",\"depth_control\":"<<state.rb_depthcontrol
           <<",\"color_control\":"<<state.rb_colorcontrol<<",\"alpha_reference_bits\":"<<state.rb_alpha_ref_bits
           <<",\"blend_control\":"<<state.rb_blendcontrol[0]<<"}}\n";out.close();
        if(!out) throw Error(ErrorCode::invalid_input,"Atmosphere scene metadata write");
        std::ofstream census(root/"atmosphere-constant-census.jsonl",std::ios::app);
        census<<"{\"frame\":"<<context.current_frame<<",\"order\":"<<gpu_order<<",\"constants\":[";
        first_constant=true;
        for(const auto* batch:{&state,&mid_state,&high_state}) for(uint32_t i=0;i<batch->constant_count;++i) {
            if(!first_constant)census<<',';first_constant=false;census<<"{\"index\":"<<batch->constant_indices[i]<<",\"bits\":[";
            for(uint32_t word=0;word<4;++word){if(word)census<<',';census<<batch->constant_bits[i][word];}census<<"]}";}
        census<<"]}\n";census.close();
        if(!census) throw Error(ErrorCode::invalid_input,"Atmosphere constant census write");
    }
    const auto index_bytes=indices.size(),vertex_bytes=vertices.size(),texture0_bytes=textures[0].rgba.size(),texture1_bytes=textures[1].rgba.size();
    SceneAtmosphereCapture capture;capture.frame=context.current_frame;capture.order=gpu_order;
    capture.vertex_shader_hash=context.current_vertex_ucode_hash;capture.pixel_shader_hash=context.current_pixel_ucode_hash;
    capture.guest_indices=std::move(indices);capture.guest_vertices=std::move(vertices);capture.textures=std::move(textures);
    for(const auto* batch:{&state,&mid_state,&high_state}) for(uint32_t i=0;i<batch->constant_count;++i){std::array<uint32_t,4> bits{};
        std::copy_n(batch->constant_bits[i],4,bits.begin());capture.vertex_constants[batch->constant_indices[i]]=bits;}
    std::copy_n(state.dynamic_viewport,6,capture.viewport.begin());capture.primitive=context.current_primitive_type;capture.index_element_size=context.current_index_element_size;
    std::copy_n(state.ndc_scale,3,capture.ndc_scale.begin());std::copy_n(state.ndc_offset,3,capture.ndc_offset.begin());
    capture.vertex_fetch=context.current_geometry.vertex_fetch_constants[0];capture.color_mask=state.rb_color_mask;capture.depth_control=state.rb_depthcontrol;
    capture.color_control=state.rb_colorcontrol;capture.alpha_reference_bits=state.rb_alpha_ref_bits;capture.blend_control=state.rb_blendcontrol[0];capture.raster_control=state.pa_su_sc_mode_cntl;
    auto packet=prepare_scene_atmosphere_capture(BindSceneGeometry(std::move(capture)),LoadNativeShader("scene_atmosphere.vert.spv",context.current_vertex_ucode_hash),
        LoadNativeShader("scene_atmosphere.frag.spv",context.current_pixel_ucode_hash));
    // A fully clipped atmosphere polygon is a no-op, and every other fully-clipped family
    // records one here: environment twice, color twice, material once. This site used the
    // throwing wrapper instead, so `prepare_scene_atmosphere_capture`'s nullopt became
    // "Scene atmosphere fully clipped" and the no-op reason the CPU prepare had already
    // written - `TitleSceneNoOpReason::fully_clipped_atmosphere` at title_scene_packet.cpp:270 -
    // was never compared. The frame then carried an unverified no-op, `TitleCpuFrames::take`
    // refused it with "CPU frame contains an unverified no-op", `PublishFrameClose` threw at
    // stage=take-cohort, and the coordinator timed out on an fd packet deadline with
    // memfd_packets=0. Every no-op reason needs its comparison; this was the one without.
    if(!packet){VerifySceneNoOp(TitleSceneNoOpReason::fully_clipped_atmosphere);return;}
    PublishPacket(*packet,root/("live-scene-atmosphere-order-"+std::to_string(gpu_order)+".ndraw"),save_scene_atmosphere_capture);
    if(!CompactNativeMeasurementDiagnostics())std::filesystem::rename(root/(stem+".json.pending"),root/(stem+".json"));
    ++atmosphere_scenes_captured;
    if(!CompactNativeMeasurementDiagnostics())REXLOG_INFO("native atmosphere scene capture: frame={} order={} index_bytes={} vertex_bytes={} texture_bytes={},{}",
        context.current_frame,gpu_order,index_bytes,vertex_bytes,texture0_bytes,texture1_bytes);
}
void CapturePostfxScene(const rex::graphics::NativeGuestOutputProbeContext& context) {
    if(postfx_scenes_captured>=(active_postfx_inputs?512u:22u) ||
       (atmosphere_scenes_captured<3 && !gameplay_environment_frame && !active_postfx_inputs) || !material_capture_frame ||
       context.current_frame!=material_capture_frame || context.current_primitive_type!=8 || context.current_indexed ||
       context.current_index_count!=3 || context.current_vertex_ucode_hash!=0x11215C54F02E6FF6ull ||
       context.current_geometry.vertex_binding_count!=1 || context.current_geometry.vertex_fetch_constants[0]!=95 ||
       context.current_geometry.vertex_size_bytes[0]!=72 ||
       (context.current_textures.used_fetch_mask!=1 && context.current_textures.used_fetch_mask!=3) ||
       !context.read_current_vertex_state || !context.read_current_pixel_constants) return;
    rex::graphics::NativeGuestVertexState state{};
    rex::graphics::NativeGuestShaderConstants pixel_low{},pixel_mid{},pixel_high{};
    const uint32_t requested_pixel_low[]={0,1,2,3,4,5,6,255};
    const uint32_t requested_pixel_mid[]={53,54};
    const uint32_t requested_pixel_high[]={128,129,130,254};
    if(!context.read_current_vertex_state(context.command_context,nullptr,0,&state) ||
       !context.read_current_pixel_constants(context.command_context,requested_pixel_low,
           std::size(requested_pixel_low),&pixel_low) ||
       !context.read_current_pixel_constants(context.command_context,requested_pixel_mid,
           std::size(requested_pixel_mid),&pixel_mid) ||
       !context.read_current_pixel_constants(context.command_context,requested_pixel_high,
           std::size(requested_pixel_high),&pixel_high) ||
       pixel_low.constant_count!=std::size(requested_pixel_low) ||
       pixel_mid.constant_count!=std::size(requested_pixel_mid) ||
       pixel_high.constant_count!=std::size(requested_pixel_high)) return;
    for(uint32_t i=0;i<pixel_low.constant_count;++i)
        if(pixel_low.constant_indices[i]!=requested_pixel_low[i]) return;
    for(uint32_t i=0;i<pixel_mid.constant_count;++i)
        if(pixel_mid.constant_indices[i]!=requested_pixel_mid[i]) return;
    for(uint32_t i=0;i<pixel_high.constant_count;++i)
        if(pixel_high.constant_indices[i]!=requested_pixel_high[i]) return;
    std::vector<uint8_t> vertices(72);
    if(!ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.vertex_guest_bases[0],vertices.data(),vertices.size())) return;
    if(REXCVAR_GET(native_title_postfx_inputs)) {
        const auto* cpu=active_postfx_inputs;
        if(!cpu)throw Error(ErrorCode::invalid_input,"Postfx adapter has no CPU inputs");
        vertices.assign(cpu->vertices.begin(),cpu->vertices.end());
        size_t row=0;
        for(auto* batch:{&pixel_low,&pixel_mid,&pixel_high})for(uint32_t i=0;i<batch->constant_count;++i,++row)
            std::copy(cpu->pixel[row].begin(),cpu->pixel[row].end(),batch->constant_bits[i]);
        state.rb_color_mask=cpu->raster[0];state.rb_depthcontrol=cpu->raster[1];state.rb_colorcontrol=cpu->raster[2];
        state.rb_alpha_ref_bits=cpu->raster[3];state.rb_blendcontrol[0]=cpu->raster[4];
        state.rb_color_info[0]=cpu->raster[5];state.rb_depth_info=cpu->raster[6];state.rb_surface_info=cpu->raster[7];
        std::copy(cpu->viewport.begin(),cpu->viewport.end(),state.dynamic_viewport);
    }
    const uint32_t texture_count=(active_postfx_inputs?active_postfx_inputs->texture_mask:context.current_textures.used_fetch_mask)==3?2:1;
    uint32_t native_texture_mask=0;
    std::array<TexturePacket,2> textures;
    std::optional<TexturePacket> guest_scene_resolve;
    std::array<std::array<uint32_t,6>,2> texture_fetches{};
    for(uint32_t i=0;i<texture_count;++i) {
        if(active_postfx_inputs)texture_fetches[i]=active_postfx_inputs->fetch[i];
        else std::copy_n(context.current_textures.fetch_dwords[i],6,texture_fetches[i].begin());
        if(active_postfx_inputs && !postfx_scenes_captured && !i &&
           !CompactNativeMeasurementDiagnostics() && std::getenv("THPS_NATIVE_RETAIN_GUEST_SCENE_RESOLVE"))
            guest_scene_resolve=copy_title_texture(texture_fetches[i],
                [](void*,uint32_t address,void* out,size_t size){return Read(reinterpret_cast<void*>(1),address,out,size);},nullptr);
        const auto* cpu=active_postfx_inputs;
        if(cpu) {
            auto prepared=i==1 && context.current_pixel_ucode_hash==0xB483156AEF85FDEAull?
                TitlePostfxTexture{prepare_title_exposure_bootstrap(*cpu),false}:
                prepare_title_postfx_texture(*cpu,i,false,nullptr,nullptr);
            textures[i]=std::move(prepared.texture);native_texture_mask|=uint32_t(prepared.native)<<i;
        } else {
            textures[i]=copy_title_texture(texture_fetches[i],
                [](void*,uint32_t address,void* out,size_t size){return Read(reinterpret_cast<void*>(1),address,out,size);},nullptr);
        }
    }
    const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
    const std::string stem="postfx-scene-order-"+std::to_string(gpu_order);
    if(guest_scene_resolve) {
        auto path=root/("guest-scene-resolve-frame-"+std::to_string(context.current_frame)+".rgba.pending");
        std::ofstream guest(path,std::ios::binary|std::ios::trunc);
        guest.write(reinterpret_cast<const char*>(guest_scene_resolve->rgba.data()),guest_scene_resolve->rgba.size());
        guest.close();if(!guest)throw Error(ErrorCode::invalid_input,"Guest scene resolve write");
        std::filesystem::rename(path,path.parent_path()/path.stem());
        std::ofstream metadata(root/("guest-scene-resolve-frame-"+std::to_string(context.current_frame)+".json"));
        metadata<<"{\"frame\":"<<context.current_frame<<",\"order\":"<<gpu_order
            <<",\"width\":"<<guest_scene_resolve->width<<",\"height\":"<<guest_scene_resolve->height
            <<",\"row_bytes\":"<<guest_scene_resolve->row_bytes<<",\"bytes\":"<<guest_scene_resolve->rgba.size()<<"}\n";
        metadata.close();if(!metadata)throw Error(ErrorCode::invalid_input,"Guest scene resolve metadata write");
    }
    if(!CompactNativeMeasurementDiagnostics()) {
        auto binary=root/(stem+".bin.pending");std::ofstream payload(binary,std::ios::binary|std::ios::trunc);
        payload.write(reinterpret_cast<const char*>(vertices.data()),vertices.size());
        for(uint32_t i=0;i<texture_count;++i)
            payload.write(reinterpret_cast<const char*>(textures[i].rgba.data()),textures[i].rgba.size());
        payload.close();if(!payload) throw Error(ErrorCode::invalid_input,"Postfx scene payload write");
        std::filesystem::rename(binary,root/(stem+".bin"));
        auto json=root/(stem+".json.pending");std::ofstream out(json);
        out<<"{\"frame\":"<<context.current_frame<<",\"order\":"<<gpu_order
           <<",\"primitive\":8,\"vertex_bytes\":72,\"vertex_stride\":24"
           <<",\"vertex_shader\":"<<context.current_vertex_ucode_hash
           <<",\"pixel_shader\":"<<context.current_pixel_ucode_hash<<",\"textures\":[";
        for(uint32_t i=0;i<texture_count;++i) {if(i)out<<',';const auto& t=textures[i];out<<"{\"fetch\":"<<i
           <<",\"bytes\":"<<t.rgba.size()<<",\"width\":"<<t.width<<",\"height\":"<<t.height
           <<",\"row_bytes\":"<<t.row_bytes<<",\"format\":"<<uint32_t(t.format)
           <<",\"min_filter\":"<<uint32_t(t.min_filter)<<",\"mag_filter\":"<<uint32_t(t.mag_filter)
           <<",\"address_u\":"<<uint32_t(t.address_u)<<",\"address_v\":"<<uint32_t(t.address_v)<<",\"fetch_dwords\":[";
           for(uint32_t word=0;word<6;++word){if(word)out<<',';out<<texture_fetches[i][word];}out<<"]}";}
        out<<"],\"pixel_constants\":[";
        for(const auto* batch:{&pixel_low,&pixel_mid,&pixel_high}) for(uint32_t i=0;i<batch->constant_count;++i) {
            if(i || batch!=&pixel_low)out<<',';out<<"{\"index\":"<<batch->constant_indices[i]<<",\"bits\":[";
            for(uint32_t word=0;word<4;++word){if(word)out<<',';out<<batch->constant_bits[i][word];}out<<"]}";}
        out<<"],\"pixel_c255_bits\":[";for(uint32_t word=0;word<4;++word){if(word)out<<',';out<<pixel_low.constant_bits[7][word];}
        out<<"],\"viewport\":[";for(uint32_t i=0;i<6;++i){if(i)out<<',';out<<state.dynamic_viewport[i];}
        out<<"],\"raster\":{\"color_mask\":"<<state.rb_color_mask<<",\"depth_control\":"<<state.rb_depthcontrol
           <<",\"color_control\":"<<state.rb_colorcontrol<<",\"alpha_reference_bits\":"<<state.rb_alpha_ref_bits
           <<",\"blend_control\":"<<state.rb_blendcontrol[0]<<"},\"attachments\":{\"color0\":"<<state.rb_color_info[0]
           <<",\"depth\":"<<state.rb_depth_info<<",\"surface\":"<<state.rb_surface_info<<"}}\n";out.close();
        if(!out) throw Error(ErrorCode::invalid_input,"Postfx scene metadata write");
    }
    const char* pixel_name=nullptr;
    switch(context.current_pixel_ucode_hash) {
    case 0xFE4C9B95A407AD0Aull:pixel_name="postfx_downsample.frag.spv";break;
    case 0x6EA4B85B45D0E13Cull:pixel_name="postfx_blur_h.frag.spv";break;
    case 0x56C9906C9805B191ull:pixel_name="postfx_blur_v.frag.spv";break;
    case 0x9214AF3A8F5F1948ull:pixel_name="postfx_modulate.frag.spv";break;
    case 0xB483156AEF85FDEAull:pixel_name="postfx_exposure.frag.spv";break;
    case 0x1044AFD5C9BF3823ull:pixel_name="postfx_brightpass.frag.spv";break;
    case 0x1B890C65197D3C74ull:pixel_name="postfx_cutoff.frag.spv";break;
    case 0x946979CF1B08E7E3ull:pixel_name="postfx_color_transform.frag.spv";break;
    case 0x1A446F06C114E88Cull:pixel_name="postfx_dof_composite.frag.spv";break;
    default:break;
    }
    // The single-pass DoF composite only publishes through the CPU-prepare
    // route; the legacy compact diagnostic graph has no slot for it, so the
    // diagnostic mode keeps the pre-composite behaviour (no late capture).
    const bool dof_composite_diagnostic=
        context.current_pixel_ucode_hash==0x1A446F06C114E88Cull && !active_postfx_inputs;
    const bool material_leading=!first_scene_capture_frame && !first_textured_scene_capture_frame;
    if(!postfx_scenes_captured)
        compact_postfx_graph=material_leading || context.current_pixel_ucode_hash==0x1044AFD5C9BF3823ull;
    const bool late_color_transform=material_leading &&
        context.current_pixel_ucode_hash==0x946979CF1B08E7E3ull;
    const bool compact_color_transform=compact_postfx_graph &&
        context.current_pixel_ucode_hash==0x946979CF1B08E7E3ull;
    const bool capture_postfx=pixel_name && !dof_composite_diagnostic &&
        (active_postfx_inputs || (compact_postfx_graph ? postfx_scenes_captured<=13 || compact_color_transform
                          : postfx_scenes_captured>=5));
    if(capture_postfx) {
        PostfxCapture capture;capture.frame=context.current_frame;capture.order=CpuAllocatedPacketOrder(gpu_order);
        // The material-leading graph omits classic exposure (stage 156) and
        // cutoff (184): its first draw is bright-pass (158), and color
        // transform still occupies the authored terminal slot (186).
        const bool gameplay_cutoff=compact_postfx_graph &&
            context.current_pixel_ucode_hash==0x1B890C65197D3C74ull;
        if(active_postfx_inputs){capture.cpu_geometry=true;capture.native_texture_mask=native_texture_mask;}
        else if(!compact_postfx_graph && postfx_scenes_captured<5)
            capture.exposure_prefix_index=postfx_scenes_captured;
        else capture.graph_index=compact_postfx_graph?
            (compact_color_transform?16:gameplay_cutoff?15:postfx_scenes_captured+1):postfx_scenes_captured-5;
        capture.material_leading=!active_postfx_inputs && compact_postfx_graph;
        capture.vertex_shader_hash=context.current_vertex_ucode_hash;capture.pixel_shader_hash=context.current_pixel_ucode_hash;
        std::copy(vertices.begin(),vertices.end(),capture.guest_vertices.begin());
        for(uint32_t i=0;i<texture_count;++i) capture.textures.push_back(std::move(textures[i]));
        for(const auto* batch:{&pixel_low,&pixel_mid,&pixel_high}) for(uint32_t i=0;i<batch->constant_count;++i) {
            std::array<uint32_t,4> bits{};std::copy_n(batch->constant_bits[i],4,bits.begin());
            capture.pixel_constants[batch->constant_indices[i]]=bits;
        }
        capture.raster={state.rb_color_mask,state.rb_depthcontrol,state.rb_colorcontrol,
                        state.rb_alpha_ref_bits,state.rb_blendcontrol[0]};
        auto packet=adapt_postfx_capture(std::move(capture),
            LoadNativeShader("postfx_downsample.vert.spv",context.current_vertex_ucode_hash),
            LoadNativeShader(pixel_name,context.current_pixel_ucode_hash));
        if(active_postfx_inputs) {
            packet.postfx_source_draws=title_postfx_source_draws(*active_postfx_inputs);
            packet.postfx_graph=title_postfx_graph_inputs(*active_postfx_inputs);
            if(context.current_pixel_ucode_hash==0xB483156AEF85FDEAull)
                packet.exposure_history=title_exposure_history(*active_postfx_inputs);
            if(!active_postfx_packet)throw Error(ErrorCode::unsupported,"Postfx packet was not prepared on CPU");
            packet=bind_title_postfx_packet(*active_postfx_packet,packet);
        }
        const bool accepted=PublishPacket(packet,root/("live-postfx-"+std::to_string(gpu_order)+".ndraw"),
            active_postfx_inputs?save_title_packet:save_postfx_capture);
        if(active_postfx_inputs && accepted)
            WriteCpuPostfxPacket(*active_postfx_inputs,active_postfx_packet,CpuFrameAssemblyEnabled()?"compared":"published",context.current_frame);
    }
    if(!CompactNativeMeasurementDiagnostics())std::filesystem::rename(root/(stem+".json.pending"),root/(stem+".json"));
    ++postfx_scenes_captured;
    if(!CompactNativeMeasurementDiagnostics())REXLOG_INFO("native postfx scene capture: frame={} order={} vertex_bytes={} texture_count={}",
        context.current_frame,gpu_order,vertices.size(),texture_count);
}
void CaptureSkyScene(const rex::graphics::NativeGuestOutputProbeContext& context) {
    const auto minimum_scene_order=REXCVAR_GET(native_title_live_scene_min_order);
    const bool world_only_anchor=!material_capture_frame && first_scene_capture_frame==context.current_frame &&
        first_textured_scene_capture_frame==context.current_frame && first_scene_capture_order==minimum_scene_order &&
        first_textured_scene_capture_order==first_scene_capture_order+1 && gpu_order>first_textured_scene_capture_order;
    if(world_only_anchor) {
        material_capture_frame=context.current_frame;
        const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
        auto marker=root/"material-capture-frame.json.pending";std::ofstream frame(marker);
        frame<<"{\"frame\":"<<material_capture_frame<<"}\n";frame.close();
        if(!frame) throw Error(ErrorCode::invalid_input,"World-only capture frame write");
        std::filesystem::rename(marker,root/"material-capture-frame.json");
    }
    if(sky_capture_frame==context.current_frame || !material_capture_frame ||
       context.current_frame!=material_capture_frame || context.current_primitive_type!=6 ||
       !context.current_indexed || context.current_vertex_ucode_hash!=0xD29F793A3627368Full ||
       context.current_pixel_ucode_hash!=0x871053C761F556B8ull ||
       context.current_geometry.vertex_binding_count!=1 || context.current_textures.used_fetch_mask!=1 ||
       !context.read_current_vertex_state || !context.read_current_pixel_constants) return;
    const uint32_t vertex_low[]={0,1,2,3,4};
    const uint32_t vertex_high[]={177,178,224,225,226,227,254,255};
    const uint32_t pixel_indices[]={0,152,153,255};
    rex::graphics::NativeGuestVertexState state{};
    rex::graphics::NativeGuestVertexState high_state{};
    rex::graphics::NativeGuestShaderConstants pixel_state{};
    if(!context.read_current_vertex_state(context.command_context,vertex_low,std::size(vertex_low),&state) ||
       state.captured_vertex_fetch_count!=1 || state.constant_count!=std::size(vertex_low) ||
       !context.read_current_vertex_state(context.command_context,vertex_high,std::size(vertex_high),&high_state) ||
       high_state.captured_vertex_fetch_count!=1 || high_state.constant_count!=std::size(vertex_high) ||
       !context.read_current_pixel_constants(context.command_context,pixel_indices,std::size(pixel_indices),&pixel_state) ||
       pixel_state.constant_count!=std::size(pixel_indices)) return;
    std::vector<uint8_t> indices(context.current_geometry.index_size_bytes);
    std::vector<uint8_t> vertices(context.current_geometry.vertex_size_bytes[0]);
    if(indices.empty() || vertices.empty() || vertices.size()%20 ||
       !ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.index_guest_base,indices.data(),indices.size()) ||
       !ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.vertex_guest_bases[0],vertices.data(),vertices.size())) return;
    std::array<uint32_t,6> fetch{};std::copy_n(context.current_textures.fetch_dwords[0],6,fetch.begin());
    if(REXCVAR_GET(native_title_scene_inputs) && !CompactNativeMeasurementDiagnostics()) {
        std::ofstream out(std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path()/"scene-fog-inputs.jsonl",std::ios::app);
        out<<"{\"frame\":"<<context.current_frame<<",\"order\":"<<gpu_order<<",\"fetch\":[";
        for(size_t i=0;i<fetch.size();++i){if(i)out<<',';out<<fetch[i];}
        out<<"],\"pixel_constants\":[";
        for(uint32_t i=0;i<pixel_state.constant_count;++i) {
            if(i)out<<',';out<<"["<<pixel_state.constant_indices[i];
            for(auto word:pixel_state.constant_bits[i])out<<','<<word;
            out<<']';
        }
        out<<"],\"depth_target\":"<<state.rb_depth_info<<",\"surface\":"<<state.rb_surface_info<<"}\n";
    }
    auto depth_input=NativeFogDepthDescriptor(context);auto texture=std::move(depth_input.texture);
    const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
    const auto stem="sky-scene-order-"+std::to_string(gpu_order);
    if(!CompactNativeMeasurementDiagnostics()) {
        auto binary=root/(stem+".bin.pending");std::ofstream payload(binary,std::ios::binary|std::ios::trunc);
        payload.write(reinterpret_cast<const char*>(indices.data()),indices.size());
        payload.write(reinterpret_cast<const char*>(vertices.data()),vertices.size());
        payload.write(reinterpret_cast<const char*>(texture.rgba.data()),texture.rgba.size());payload.close();
        if(!payload) throw Error(ErrorCode::invalid_input,"Sky scene payload write");
        std::filesystem::rename(binary,root/(stem+".bin"));
        auto json=root/(stem+".json.pending");std::ofstream out(json);
        out<<"{\"frame\":"<<context.current_frame<<",\"order\":"<<gpu_order
           <<",\"primitive\":6,\"index_element_size\":"<<context.current_index_element_size
           <<",\"index_bytes\":"<<indices.size()<<",\"vertex_bytes\":"<<vertices.size()
           <<",\"vertex_stride\":20,\"fetch\":95,\"texture\":{\"bytes\":"<<texture.rgba.size()
           <<",\"width\":"<<texture.width<<",\"height\":"<<texture.height<<",\"row_bytes\":"<<texture.row_bytes
           <<",\"format\":"<<uint32_t(texture.format)<<",\"min_filter\":"<<uint32_t(texture.min_filter)
           <<",\"mag_filter\":"<<uint32_t(texture.mag_filter)<<",\"address_u\":"<<uint32_t(texture.address_u)
           <<",\"address_v\":"<<uint32_t(texture.address_v)<<"},\"constants\":[";
        bool first_constant=true;
        for(const auto* batch:{&state,&high_state}) for(uint32_t i=0;i<batch->constant_count;++i) {
            if(!first_constant)out<<',';first_constant=false;out<<"{\"index\":"<<batch->constant_indices[i]<<",\"bits\":[";
            for(uint32_t word=0;word<4;++word){if(word)out<<',';out<<batch->constant_bits[i][word];}out<<"]}";}
        out<<"],\"pixel_constants\":[";
        for(uint32_t i=0;i<pixel_state.constant_count;++i) {if(i)out<<',';out<<"{\"index\":"<<pixel_state.constant_indices[i]<<",\"bits\":[";
            for(uint32_t word=0;word<4;++word){if(word)out<<',';out<<pixel_state.constant_bits[i][word];}out<<"]}";}
        out<<"],\"viewport\":[";for(uint32_t i=0;i<6;++i){if(i)out<<',';out<<state.dynamic_viewport[i];}
        out<<"],\"raster\":{\"color_mask\":"<<state.rb_color_mask<<",\"depth_control\":"<<state.rb_depthcontrol
           <<",\"color_control\":"<<state.rb_colorcontrol<<",\"alpha_reference_bits\":"<<state.rb_alpha_ref_bits
           <<",\"blend_control\":"<<state.rb_blendcontrol[0]<<"}}\n";out.close();
        if(!out) throw Error(ErrorCode::invalid_input,"Sky scene metadata write");
    }
    const auto index_bytes=indices.size(),vertex_bytes=vertices.size(),texture_bytes=texture.rgba.size();
    SceneSkyCapture capture;capture.native_depth=true;capture.frame=context.current_frame;capture.order=gpu_order;
    capture.depth_resolve_order=active_scene_inputs->owned->preceding_resolve->operation.order;
    capture.vertex_shader_hash=context.current_vertex_ucode_hash;capture.pixel_shader_hash=context.current_pixel_ucode_hash;
    capture.guest_indices=std::move(indices);capture.guest_vertices=std::move(vertices);capture.texture=std::move(texture);
    for(const auto* batch:{&state,&high_state}) for(uint32_t i=0;i<batch->constant_count;++i){std::array<uint32_t,4> bits{};
        std::copy_n(batch->constant_bits[i],4,bits.begin());capture.vertex_constants[batch->constant_indices[i]]=bits;}
    for(uint32_t i=0;i<pixel_state.constant_count;++i){std::array<uint32_t,4> bits{};
        std::copy_n(pixel_state.constant_bits[i],4,bits.begin());capture.pixel_constants[pixel_state.constant_indices[i]]=bits;}
    std::copy_n(state.dynamic_viewport,6,capture.viewport.begin());capture.primitive=context.current_primitive_type;
    capture.index_element_size=context.current_index_element_size;capture.vertex_fetch=context.current_geometry.vertex_fetch_constants[0];
    capture.color_mask=state.rb_color_mask;capture.depth_control=state.rb_depthcontrol;capture.color_control=state.rb_colorcontrol;
    capture.alpha_reference_bits=state.rb_alpha_ref_bits;capture.blend_control=state.rb_blendcontrol[0];
    auto packet=adapt_scene_sky_capture(BindSceneGeometry(std::move(capture)),
        LoadNativeShader("scene_fog.vert.spv",context.current_vertex_ucode_hash),
        LoadNativeShader("scene_fog_native.frag.spv",context.current_pixel_ucode_hash));
    PublishPacket(packet,root/"live-scene-sky.ndraw",save_scene_sky_capture);
    if(!CompactNativeMeasurementDiagnostics())std::filesystem::rename(root/(stem+".json.pending"),root/(stem+".json"));
    sky_capture_frame=context.current_frame;
    if(!CompactNativeMeasurementDiagnostics())REXLOG_INFO("native sky scene capture: frame={} order={} index_bytes={} vertex_bytes={} texture_bytes={}",
        context.current_frame,gpu_order,index_bytes,vertex_bytes,texture_bytes);
}
void VerifyCpuOperationFrame();
void FinishLiveFrame() {
    if(!gpu_frame || frame_draws.empty()) return;
    VerifyCpuOperationFrame();
    auto path=std::filesystem::path(REXCVAR_GET(native_title_live_directory))/("frame-"+std::to_string(gpu_frame)+".json");
    if(!CompactNativeMeasurementDiagnostics()) {
        auto temp=path;temp+=".pending";std::ofstream out(temp);
        out<<"{\"frame\":"<<gpu_frame<<",\"draws\":[";
        for(size_t i=0;i<frame_draws.size();++i) {
            const auto& draw=frame_draws[i];if(i) out<<',';
            out<<"{\"order\":"<<draw.order<<",\"oracle\":"<<draw.oracle<<",\"file\":\""<<draw.file<<"\",\"primitive\":"<<draw.primitive<<",\"count\":"<<draw.count<<",\"bindings\":"<<draw.bindings<<",\"base\":"<<draw.base<<",\"indexed\":"<<(draw.indexed?"true":"false")
               <<",\"scene_token\":"<<draw.scene_token<<",\"scene_inputs_enabled\":"<<(draw.scene_inputs_enabled?"true":"false")
               <<",\"scene_input_joined\":"<<(draw.scene_input_joined?"true":"false")
               <<",\"vertex_state_probe\":"<<(draw.vertex_state_probe?"true":"false")
               <<",\"raw_sq_vs_const\":"<<draw.raw_sq_vs_const
               <<",\"vertex_probe_zero_request_failure\":"<<draw.vertex_probe_zero_request_failure
               <<",\"vertex_shader\":"<<draw.vertex_shader<<",\"pixel_shader\":"<<draw.pixel_shader
               <<",\"index_element_size\":"<<draw.index_element_size<<",\"index_base\":"<<draw.index_base<<",\"index_size\":"<<draw.index_size
               <<",\"vertex_streams\":[";
            for(uint32_t binding=0;binding<draw.bindings && binding<4;++binding) {
                if(binding) out<<',';
                out<<"{\"fetch\":"<<draw.vertex_fetch[binding]<<",\"base\":"<<draw.vertex_base[binding]<<",\"size\":"<<draw.vertex_size[binding]<<"}";
            }
            out<<"],\"texture_mask\":"<<draw.texture_mask<<",\"textures\":[";
            bool first_texture=true;
            for(uint32_t fetch=0;fetch<32;++fetch) if(draw.texture_mask&(uint32_t(1)<<fetch)) {
                if(!first_texture) out<<',';first_texture=false;
                out<<"{\"fetch\":"<<fetch<<",\"dwords\":[";
                for(uint32_t word=0;word<6;++word) {if(word) out<<',';out<<draw.textures[fetch][word];}
                out<<"]}";
            }
            out<<"],\"attachment_inert\":"<<(draw.attachment_inert?"true":"false")<<",\"color_mask\":"<<draw.color_mask<<",\"depth_control\":"<<draw.depth_control<<",\"clear\":\""<<draw.clear<<"\",\"transfer\":\""<<draw.transfer<<"\",\"color_target\":"<<draw.color_target<<",\"depth_target\":"<<draw.depth_target<<",\"surface\":"<<draw.surface<<",\"unconditional\":"<<(draw.unconditional?"true":"false")<<"}";
        }
        out<<"]}\n";out.close();if(!out) throw Error(ErrorCode::invalid_input,"Live frame manifest write");
        std::filesystem::rename(temp,path);
    }
    // Called at the oracle presentation callback after command consumption.
    // A mid-frame stop or marker cannot certify this complete source census.
    frame_suppression.finish(gpu_order,frame_takeover.marker,CurrentTakeoverMarker());
    std::ofstream suppression(path.parent_path().parent_path()/"suppression-frames.log",std::ios::app);
    suppression<<format_suppression_frame(frame_suppression);
    suppression.close();
    if(!suppression)throw Error(ErrorCode::invalid_input,"Completed suppression frame write");
}


struct DeviceState {
    TitleShaderConstants state;
    TitleRasterState raster;
    bool failed=false;
    uint64_t updates=0;
    unsigned reports=0;
    unsigned attempts[2]{};
};
// Streams are isolated until the title's cross-thread publication order is recovered.
std::map<std::pair<uint32_t,uintptr_t>,DeviceState> devices;
// Gamma is a complete property upload, unlike the incremental per-thread
// constants/raster stream above. Publish only after the retail upload returns;
// snapshots carry no GPU-completion or frame-ownership claim.
std::map<uint32_t,TitleGammaState> device_gamma;
bool Read(void* physical,uint32_t address,void* out,size_t size) {
    auto* thread=rex::runtime::ThreadState::Get();
    if(!thread || !thread->memory() || !size || uint64_t(address)+size>0x100000000ull) return false;
    auto* memory=thread->memory();
    auto* heap=physical?memory->GetPhysicalHeap():memory->LookupHeap(address);
    if(physical && uint64_t(address)+size>0x20000000) return false;
    if(!heap || heap->QueryRangeAccess(address,address+uint32_t(size)-1)==rex::memory::PageAccess::kNoAccess) return false;
    auto* data=physical?memory->TranslatePhysical<const uint8_t*>(address):memory->TranslateVirtual<const uint8_t*>(address);
    if(!data) return false;
    std::memcpy(out,data,size);return true;
}
uint32_t Word(uint64_t address) {
    uint8_t bytes[4];
    if(address>UINT32_MAX || !Read(nullptr,uint32_t(address),bytes,4)) throw Error(ErrorCode::invalid_input,"metadata read");
    return uint32_t(bytes[0])<<24|uint32_t(bytes[1])<<16|uint32_t(bytes[2])<<8|bytes[3];
}
std::mutex emission_mutex;
TitleOperationStream emission_stream;
bool emission_failure_reported=false;
struct CpuEmissionScope;
thread_local CpuEmissionScope* active_emission=nullptr;
void ReportEmissionFailure(const std::exception& e) {
    const bool first=!emission_failure_reported;
    emission_failure_reported=true;
    emission_stream.reject();
    if(first) {
        const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
        std::ofstream(root/"cpu-operation-failure.txt")<<e.what()<<'\n';
        std::ofstream(root/"live-stop.json")<<"{\"reason\":\"cpu_operation_order_rejected\"}\n";
        REXLOG_WARN("native CPU operation order: rejected {}",e.what());
    }
}
struct CpuEmissionScope {
    PPCContext& context;
    TitleOperationIdentity call,indexed;
    CpuEmissionScope* previous=nullptr;
    uint32_t primitive=0,count=0,emitted=0,allocations=0,failed_allocations=0;
    bool active=false,returned=false,unqualified_partial=false;
    CpuEmissionScope(PPCContext& ctx,uint32_t entry):context(ctx) {
        if(!REXCVAR_GET(native_title_operation_order) || !NativeTitleLiveEnabled() || live_finished)return;
        const uint64_t minimum=EffectiveMinimumSceneFrame();
        if(live_gpu_frame.load(std::memory_order_acquire)<(minimum>2?minimum-2:minimum))return;
        std::lock_guard lock(emission_mutex);
        try {
            if(active_emission)throw Error(ErrorCode::unsupported,"Nested CPU operation emission is unqualified");
            const auto frame=copy_title_frame_identity(ctx.r3.u32,Read,nullptr);
            call=emission_stream.begin(frame,reinterpret_cast<uintptr_t>(rex::runtime::ThreadState::Get()),entry);
            previous=active_emission;active_emission=this;active=true;
            primitive=ctx.r4.u32;count=entry==0x823B4710?ctx.r7.u32:entry==0x823B4308?ctx.r6.u32:ctx.r5.u32;
            if(entry==0x823B4710 || entry==0x823B4308) {
                // Source always emits the <=65535 direct path. Larger draws
                // split using a topology table; query/conditional paths remain
                // outside this bounded stream. Reject instead of guessing.
                uint8_t query=0,flags=0;
                if(!Read(nullptr,frame.device+11915,&query,1) || !Read(nullptr,frame.device+10808,&flags,1))
                    throw Error(ErrorCode::invalid_input,"CPU direct draw emission flags unavailable");
                const auto shape=title_direct_operation_shape(entry,primitive,count,query,flags);
                const auto emitted_call=emission_stream.emit(call,shape);
                if(shape.indexed)indexed=emitted_call;
                emitted=1;
            } else if(entry==0x823BB778) {
                emission_stream.seal(call);
                if(CpuFrameAssemblyEnabled()) {
                    std::lock_guard frame_lock(cpu_frame_mutex);
                    if(CpuFrameRequested(frame)) {
                        const auto sealed=cpu_frames.seal(frame,emission_stream.sealed_cpu_events(frame),emission_stream.complete(frame));
                        if(sealed)WriteCpuFrameSummary("sealed",*sealed);
                    }
                }
            }
            else if(entry!=0x823B3DF8 && entry!=0x823BA238 && entry!=0x823BA7D8 && entry!=0x823BC4B8) {
                if(emission_stream.complete(frame))
                    throw Error(ErrorCode::unsupported,("CPU draw entry emission path is unqualified entry="+
                        std::to_string(entry)+" caller="+std::to_string(uint32_t(ctx.lr))).c_str());
                // The initial partial interval cannot bind or close a native
                // frame. Retain unsupported warmup calls without inventing
                // emissions; a real present return starts strict full tracking.
                unqualified_partial=true;
                if(!CompactNativeMeasurementDiagnostics()) {
                    std::ofstream out(std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path()/
                        "cpu-partial-unqualified.jsonl",std::ios::app);
                    out<<"{\"device\":"<<frame.device<<",\"present_count\":"<<frame.present_count
                       <<",\"call\":"<<call.call<<",\"entry\":"<<entry<<",\"caller\":"<<uint32_t(ctx.lr)<<"}\n";
                    out.close();if(!out)throw Error(ErrorCode::submit,"CPU partial call receipt write");
                }
            }
        } catch(const std::exception& e){ReportEmissionFailure(e);}
    }
    void finish() noexcept {
        if(!active)return;
        std::lock_guard lock(emission_mutex);
        try {
            if(!returned)throw Error(ErrorCode::invalid_input,"CPU operation unwound before return");
            if(call.entry==0x823BB778)
                emission_stream.returned_present(call,copy_title_frame_identity(call.frame.device,Read,nullptr));
        } catch(const std::exception& e){ReportEmissionFailure(e);}
        active_emission=previous;active=false;
    }
    ~CpuEmissionScope(){finish();}
};
void ObserveCpuAllocation(uint32_t device,uint32_t caller,bool success) noexcept {
    auto* scope=active_emission;if(!scope || scope->unqualified_partial)return;
    std::lock_guard lock(emission_mutex);
    try {
        if(scope->call.frame.device!=device)throw Error(ErrorCode::invalid_input,"CPU allocation device changed");
        if(!title_operation_allocation_emits(caller))return;
        ++scope->allocations;if(!success)++scope->failed_allocations;
        emit_title_operation_allocation(emission_stream,scope->call,caller,success,scope->primitive,scope->count,scope->emitted);
    } catch(const std::exception& e){ReportEmissionFailure(e);}
}
TitleAllocationOrder allocation_order;
thread_local const TitleAllocatedOperation* active_allocated_operation=nullptr;
void WriteCpuAllocation(const char* name,const TitleAllocatedOperation& owned,uint64_t frame) {
    if(CompactNativeMeasurementDiagnostics())return;
    const auto& id=owned.operation;
    std::ofstream out(std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path()/name,std::ios::app);
    out<<"{\"frame\":"<<frame<<",\"device\":"<<id.frame.device<<",\"present_count\":"<<id.frame.present_count
       <<",\"call\":"<<id.call<<",\"entry\":"<<id.entry<<",\"segment\":"<<id.segment<<",\"order\":"<<id.order
       <<",\"base\":"<<owned.base<<",\"bytes\":"<<owned.bytes<<",\"primitive\":"<<owned.shape.primitive
       <<",\"count\":"<<owned.shape.count<<"}\n";
    out.close();if(!out)throw Error(ErrorCode::submit,"CPU allocation receipt write");
}
std::optional<TitleOperationIdentity> PublishCpuAllocation(uint32_t device,uint32_t caller,uint32_t allocation,uint32_t words) noexcept {
    if(!REXCVAR_GET(native_title_allocation_order) || !allocation || live_finished || !active_emission ||
       (caller!=0x823B40B8 && caller!=0x823BAD8C))return {};
    std::lock_guard lock(emission_mutex);
    try {
        const auto& scope=*active_emission;
        if(scope.call.frame.device!=device)throw Error(ErrorCode::invalid_input,"CPU allocation device differs");
        const auto id=emission_stream.last_emission(scope.call);
        const auto shape=id.entry==0x823BA7D8?TitleOperationShape{false,false,8,3}:
            TitleOperationShape{false,false,scope.primitive&63,scope.count};
        allocation_order.publish(id,shape,allocation,words);
        const uint32_t physical=(allocation&0x1ffffffe)+(((allocation>>20)+512)&0x1000);
        WriteCpuAllocation("cpu-allocation-inputs.jsonl",{id,shape,physical,words*4},0);
        return id;
    } catch(const std::exception& e){ReportEmissionFailure(e);return {};}
}
struct CpuAllocationJoin {
    std::optional<TitleAllocatedOperation> owned;
    const TitleAllocatedOperation* previous=active_allocated_operation;
    CpuAllocationJoin(const rex::graphics::NativeGuestOutputProbeContext& context,bool full) {
        active_allocated_operation=nullptr;
        if(!REXCVAR_GET(native_title_allocation_order) || context.current_indexed)return;
        std::lock_guard lock(emission_mutex);
        try {
            const TitleOperationShape shape{false,false,context.current_primitive_type,context.current_index_count};
            if(context.current_geometry.vertex_binding_count==1)
                owned=allocation_order.consume(context.current_geometry.vertex_guest_bases[0],
                    context.current_geometry.vertex_size_bytes[0],shape);
            // BA238's point helper emits twelve commands per allocation. It is
            // checked by the complete operation stream, not this one-draw queue.
            if(full && !owned && shape!=TitleOperationShape{false,false,1,1}) {
                const auto id=emission_stream.direct(context.current_frame,gpu_order,shape);
                if(!CompactNativeMeasurementDiagnostics()) {
                    std::ofstream out(std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path()/"cpu-direct-joins.jsonl",std::ios::app);
                    out<<"{\"frame\":"<<context.current_frame<<",\"device\":"<<id.frame.device<<",\"present_count\":"<<id.frame.present_count
                       <<",\"call\":"<<id.call<<",\"entry\":"<<id.entry<<",\"order\":"<<id.order
                       <<",\"primitive\":"<<shape.primitive<<",\"count\":"<<shape.count<<"}\n";
                    out.close();if(!out)throw Error(ErrorCode::submit,"CPU direct operation receipt write");
                }
            }
            if(full && owned) {
                emission_stream.bind_allocated(owned->operation,context.current_frame,gpu_order,shape);
                WriteCpuAllocation("cpu-allocation-joins.jsonl",*owned,context.current_frame);
                active_allocated_operation=&*owned;
            }
        } catch(const std::exception& e){active_allocated_operation=previous;ReportEmissionFailure(e);throw;}
    }
    ~CpuAllocationJoin(){active_allocated_operation=previous;}
};
void WriteCpuPostfx(const char* name,const TitlePostfxInputs& input,uint64_t frame) {
    if(CompactNativeMeasurementDiagnostics())return;
    const auto& id=input.operation;
    std::ofstream out(std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path()/name,std::ios::app);
    out<<"{\"frame\":"<<frame<<",\"device\":"<<id.frame.device<<",\"present_count\":"<<id.frame.present_count
       <<",\"call\":"<<id.call<<",\"order\":"<<id.order<<",\"texture_mask\":"<<input.texture_mask;
    const auto array=[&](const auto& values){out<<'[';for(size_t i=0;i<values.size();++i){if(i)out<<',';out<<+values[i];}out<<']';};
    out<<",\"sources\":[";
    for(size_t slot=0;slot<input.sources.size();++slot) {
        if(slot)out<<',';
        if(!input.sources[slot]){out<<"null";continue;}
        const auto& source=*input.sources[slot];const auto& resolve=source.resolve;
        out<<"{\"resolve_call\":"<<resolve.operation.call<<",\"resolve_order\":"<<resolve.operation.order
           <<",\"present_count\":"<<resolve.operation.frame.present_count
           <<",\"producer_call\":"<<(source.postfx_producer?source.postfx_producer->call:0)
           <<",\"producer_order\":"<<(source.postfx_producer?source.postfx_producer->order:0)
           <<",\"words\":";array(resolve.words);out<<",\"bounds\":";array(resolve.bounds);out<<'}';
    }
    out<<"],\"vertices\":";array(input.vertices);out<<",\"raster\":";array(input.raster);out<<",\"viewport_bits\":[";
    for(size_t i=0;i<input.viewport.size();++i){if(i)out<<',';out<<std::bit_cast<uint32_t>(input.viewport[i]);}
    out<<"],\"constants\":[";for(size_t i=0;i<input.pixel.size();++i){if(i)out<<',';array(input.pixel[i]);}
    out<<"],\"fetch\":[";for(size_t i=0;i<input.fetch.size();++i){if(i)out<<',';array(input.fetch[i]);}
    out<<"],\"shader_words\":["<<input.vertex_code.size()<<','<<input.pixel_code.size()
       <<"],\"shader_fingerprints\":["<<title_shader_word_fingerprint(input.vertex_code)<<','
       <<title_shader_word_fingerprint(input.pixel_code)<<"]}\n";
    out.close();if(!out)throw Error(ErrorCode::submit,"CPU postfx receipt write");
}
void WriteCpuPostfxPacket(const TitlePostfxInputs& input,const PreparedTitlePostfxPacket* prepared,
    const char* stage,uint64_t frame,const std::string& rejection) {
    if(CompactNativeMeasurementDiagnostics())return;
    const auto& id=input.operation;
    std::ofstream out(std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path()/"cpu-postfx-packets.jsonl",std::ios::app);
    out<<"{\"stage\":"<<std::quoted(stage)<<",\"frame\":"<<frame<<",\"device\":"<<id.frame.device
       <<",\"present_count\":"<<id.frame.present_count<<",\"call\":"<<id.call<<",\"order\":"<<id.order
       <<",\"prepared\":"<<(prepared?"true":"false")<<",\"rejection\":"<<std::quoted(rejection);
    if(prepared) {
        const auto& p=prepared->packet;size_t texels=0;for(const auto& t:p.textures)texels+=t.bytes().size();
        out<<",\"packet_bytes\":"<<title_scene_packet_bytes(p)<<",\"native_texture_mask\":"<<p.native_texture_mask
           <<",\"texel_bytes\":"<<texels<<",\"shader_words\":["<<p.vertex_shader.source_words.size()<<','<<p.pixel_shader.source_words.size()<<']'
           <<",\"shader_fingerprints\":["<<title_shader_word_fingerprint(p.vertex_shader.source_words)<<','
           <<title_shader_word_fingerprint(p.pixel_shader.source_words)<<']';
    }
    out<<"}\n";out.close();if(!out)throw Error(ErrorCode::submit,"CPU postfx packet receipt write");
}
struct CpuPostfxJoin {
    std::optional<TitlePostfxInputs> owned;
    std::optional<PreparedTitlePostfxPacket> prepared;
    const TitlePostfxInputs* previous=active_postfx_inputs;
    const PreparedTitlePostfxPacket* previous_packet=active_postfx_packet;
    CpuPostfxJoin(const rex::graphics::NativeGuestOutputProbeContext& context,bool full) {
        active_postfx_inputs=nullptr;active_postfx_packet=nullptr;
        if(!REXCVAR_GET(native_title_postfx_inputs) || !active_allocated_operation)return;
        try {
            const auto& allocation=*active_allocated_operation;
            if(allocation.operation.entry!=0x823B3DF8 || allocation.shape!=TitleOperationShape{false,false,8,3} || allocation.bytes!=72)return;
            {std::lock_guard lock(mutex);auto it=postfx_inputs_pending.find(allocation.operation.call);
             if(it==postfx_inputs_pending.end())throw Error(ErrorCode::invalid_input,"CPU postfx pending input unavailable");
             postfx_input_bytes-=it->second.byte_size();owned=std::move(it->second.inputs);
             prepared=std::move(it->second.prepared);postfx_inputs_pending.erase(it);}
            if(!full)return;
            if(owned->operation!=allocation.operation)throw Error(ErrorCode::invalid_input,"CPU postfx allocation identity differs");
            TitlePostfxInputs oracle;oracle.operation=allocation.operation;
            if(!Read(reinterpret_cast<void*>(1),allocation.base,oracle.vertices.data(),oracle.vertices.size()))
                throw Error(ErrorCode::invalid_input,"GPU postfx geometry oracle unavailable");
            rex::graphics::NativeGuestVertexState state{};
            if(!context.read_current_vertex_state || !context.read_current_vertex_state(context.command_context,nullptr,0,&state))
                throw Error(ErrorCode::invalid_input,"GPU postfx state oracle unavailable");
            oracle.raster={state.rb_color_mask,state.rb_depthcontrol,state.rb_colorcontrol,state.rb_alpha_ref_bits,
                state.rb_blendcontrol[0],state.rb_color_info[0],state.rb_depth_info,state.rb_surface_info};
            std::copy_n(state.dynamic_viewport,6,oracle.viewport.begin());
            if(!context.current_vertex_ucode || !context.current_pixel_ucode || context.current_vertex_ucode_dword_count>16384 || context.current_pixel_ucode_dword_count>16384)
                throw Error(ErrorCode::invalid_input,"GPU postfx shader oracle unavailable");
            oracle.vertex_code.assign(context.current_vertex_ucode,context.current_vertex_ucode+context.current_vertex_ucode_dword_count);
            oracle.pixel_code.assign(context.current_pixel_ucode,context.current_pixel_ucode+context.current_pixel_ucode_dword_count);
            const bool depth_blend=title_shader_word_fingerprint(oracle.pixel_code)==0xC8D7FEE7518BCA91ull;
            for(uint32_t first=0;first<14;) {
                const uint32_t count=std::min(8u,14-first);std::array<uint32_t,8> indices{};
                for(uint32_t i=0;i<count;++i)indices[i]=depth_blend && first+i==0?52:TitlePostfxInputs::constants[first+i];
                rex::graphics::NativeGuestShaderConstants constants{};
                if(!context.read_current_pixel_constants || !context.read_current_pixel_constants(context.command_context,
                   indices.data(),count,&constants) || constants.constant_count!=count)
                    throw Error(ErrorCode::invalid_input,"GPU postfx constants oracle unavailable");
                for(uint32_t i=0;i<count;++i) {
                    if(constants.constant_indices[i]!=indices[i])
                        throw Error(ErrorCode::invalid_input,"GPU postfx constant index differs");
                    std::copy_n(constants.constant_bits[i],4,oracle.pixel[first+i].begin());
                }
                first+=count;
            }
            oracle.texture_mask=context.current_textures.used_fetch_mask;
            for(size_t stage=0;stage<2;++stage)if(oracle.texture_mask&(1u<<stage))
                std::copy_n(context.current_textures.fetch_dwords[stage],6,oracle.fetch[stage].begin());
            WriteCpuPostfx("cpu-postfx-oracle.jsonl",oracle,context.current_frame);
            verify_title_postfx_inputs(*owned,oracle);
            for(size_t slot=0;slot<owned->sources.size();++slot)if(owned->sources[slot]) {
                const auto& source=*owned->sources[slot];const auto& resolve=source.resolve;
                // Previous-frame exposure history is still captured diagnostic input.
                if(resolve.operation.frame!=owned->operation.frame)continue;
                const auto it=postfx_resolve_oracles.find(resolve.operation.call);
                if(it==postfx_resolve_oracles.end() || it->second.frame!=context.current_frame ||
                   it->second.operation!=resolve.operation || !it->second.cpu_owned)
                    throw Error(ErrorCode::invalid_input,"CPU postfx resolve completion identity");
                const auto& completed=it->second;
                for(size_t i=0;i<resolve.words.size();++i)
                    if(completed.registers.at(TitleResolveInputs::registers[i])!=resolve.words[i])
                        throw Error(ErrorCode::invalid_input,"CPU postfx completed resolve differs");
                const auto color1=completed.registers.find(TitleResolveInputs::color1_register);
                verify_title_resolve_color1_info(resolve,color1==completed.registers.end()?
                    std::nullopt:std::optional<uint32_t>(color1->second));
                const auto layout=decode_title_texture(owned->fetch[slot]);
                if(completed.address!=layout.address || completed.length<layout.source_bytes)
                    throw Error(ErrorCode::invalid_input,"CPU postfx completed source range");
                if(source.postfx_producer) {
                    const auto producer=postfx_producer_oracles.find(source.postfx_producer->call);
                    if(producer==postfx_producer_oracles.end() || producer->second!=*source.postfx_producer)
                        throw Error(ErrorCode::invalid_input,"CPU postfx source producer not verified");
                }
            }
            // Producer completion only proves same-frame postfx linkage. CPU
            // work for the new frame can precede scene-capture rearm, so retire
            // older generations here rather than at the scene boundary.
            std::erase_if(postfx_producer_oracles,[&](const auto& entry) {
                return context.current_frame>0 && entry.second.frame.present_count<context.current_frame-1;
            });
            if(postfx_producer_oracles.size()>=512 || !postfx_producer_oracles.emplace(owned->operation.call,owned->operation).second)
                throw Error(ErrorCode::backpressure,"CPU postfx producer oracle budget/duplicate");
            WriteCpuPostfx("cpu-postfx-joins.jsonl",*owned,context.current_frame);
            active_postfx_inputs=&*owned;
            active_postfx_packet=prepared?&*prepared:nullptr;
        } catch(const std::exception& e){active_postfx_inputs=previous;active_postfx_packet=previous_packet;
            std::lock_guard lock(emission_mutex);ReportEmissionFailure(e);throw;}
    }
    ~CpuPostfxJoin(){active_postfx_inputs=previous;active_postfx_packet=previous_packet;}
};
uint64_t CpuAllocatedPacketOrder(uint64_t oracle) {
    if(!REXCVAR_GET(native_title_allocation_order))return oracle;
    const auto* owned=active_allocated_operation;
    if(!owned || owned->operation.order!=oracle)
        throw Error(ErrorCode::invalid_input,"CPU packet allocation/order unavailable");
    return owned->operation.order;
}
void VerifyCpuAllocatedPacket(const DrawPacket& packet) {
    if(!active_allocated_operation)return;
    const auto& owned=*active_allocated_operation;
    if(packet.draw_id!=owned.operation.order || packet.frame_id!=gpu_frame)
        throw Error(ErrorCode::invalid_input,"Native packet replaced CPU allocation order");
    WriteCpuAllocation("cpu-allocation-packets.jsonl",owned,packet.frame_id);
}
void CompareCpuFramePacket(const DrawPacket& packet) {
    const TitleOperationIdentity* id=nullptr;
    if(active_scene_inputs && active_scene_inputs->owned && active_scene_inputs->owned->operation)
        id=&*active_scene_inputs->owned->operation;
    else if(active_postfx_inputs)id=&active_postfx_inputs->operation;
    else if(active_allocated_operation)id=&active_allocated_operation->operation;
    if(!id)throw Error(ErrorCode::invalid_input,"Published packet has no CPU operation identity");
    const auto frame=id->frame;
    {
        std::lock_guard lock(cpu_frame_mutex);
        if(CpuFrameRequested(frame))cpu_frames.compare(*id,packet);
    }
    // Scene and postfx packets already bind their operation to the exact GPU
    // order. Use that independently verified interval as the close cohort so
    // frames without a UI draw can still close and retire.
    if(CpuFrameRequested(frame))FrameBoundary([&](auto& join){join.bind(packet.frame_id,frame);});
}
void VerifyCpuFrameClose(const TitleFrameClose& close) {
    if(!REXCVAR_GET(native_title_allocation_order))return;
    std::lock_guard lock(emission_mutex);
    try {emission_stream.verify_close(close.frame,close.title_frame,close.last_order);}
    catch(const std::exception& e){ReportEmissionFailure(e);throw;}
}
TitleOperationIdentity CurrentCpuIndexed(TitleFrameIdentity frame) {
    std::lock_guard lock(emission_mutex);
    if(emission_stream.failed())
        throw Error(ErrorCode::invalid_input,"CPU indexed emission identity unavailable: stream failed");
    if(!active_emission)
        throw Error(ErrorCode::invalid_input,"CPU indexed emission identity unavailable: no active scope");
    if(active_emission->indexed.frame!=frame)
        throw Error(ErrorCode::invalid_input,("CPU indexed emission identity unavailable: frame mismatch requested_device="+
            std::to_string(frame.device)+" requested_present="+std::to_string(frame.present_count)+
            " operation_device="+std::to_string(active_emission->indexed.frame.device)+
            " operation_present="+std::to_string(active_emission->indexed.frame.present_count)).c_str());
    if(!active_emission->indexed.order)
        throw Error(ErrorCode::invalid_input,("CPU indexed emission identity unavailable: zero ordinal entry="+
            std::to_string(active_emission->call.entry)+" primitive="+std::to_string(active_emission->primitive)+
            " count="+std::to_string(active_emission->count)).c_str());
    return active_emission->indexed;
}
void FlushCpuOperations() noexcept;
void VerifyCpuOperationFrame() {
    if(!REXCVAR_GET(native_title_operation_order))return;
    std::lock_guard lock(emission_mutex);
    std::vector<TitleOperationShape> shapes;
    for(const auto& draw:frame_draws)shapes.push_back({draw.indexed,!draw.transfer.empty(),draw.primitive,draw.count});
    const auto& events=emission_stream.verify(gpu_frame,shapes);
    if(!CompactNativeMeasurementDiagnostics()) {
        const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
        std::ofstream out(root/"cpu-operation-stream.jsonl",std::ios::app);
        for(const auto& e:events) {
            const auto& id=e.identity;
            out<<"{\"frame\":"<<gpu_frame<<",\"device\":"<<id.frame.device<<",\"present_count\":"<<id.frame.present_count
               <<",\"call\":"<<id.call<<",\"entry\":"<<id.entry<<",\"segment\":"<<id.segment<<",\"order\":"<<id.order
               <<",\"indexed\":"<<(e.shape.indexed?"true":"false")<<",\"resolve\":"<<(e.shape.resolve?"true":"false")
               <<",\"primitive\":"<<e.shape.primitive<<",\"count\":"<<e.shape.count<<"}\n";
        }
        out.close();if(!out)throw Error(ErrorCode::submit,"CPU operation stream receipt write");
    }
    REXLOG_INFO("native CPU operation order: verified frame={} operations={} CPU-device={} CPU-count={}",
        gpu_frame,events.size(),events.front().identity.frame.device,events.front().identity.frame.present_count);
    FlushCpuOperations();
}
// CPU call journal only. API entry/return is not one guaranteed GPU command:
// routines can skip, split, nest, or emit resolve draws. Keep both sequence
// points and the owner interval without assigning GPU frame/order or bypass.
struct CpuOperationRecord {
    TitleFrameIdentity frame;
    uint64_t begin=0,end=0,parent=0,thread=0,f1=0,cpu_call=0;
    uint32_t emissions=0,allocations=0,failed_allocations=0;
    uint32_t entry=0,caller=0,write_before=0,write_after=0,present_after=0,result=0;
    std::array<uint32_t,8> args{};
    bool returned=false,read_failed=false;
};
std::mutex operation_mutex,operation_output_mutex;
std::vector<CpuOperationRecord> operation_records;
uint64_t operation_serial=0,operation_count=0,operation_rejected=0;
thread_local uint64_t operation_parent=0;
struct CpuOperationScope {
    PPCContext& context;
    CpuOperationRecord record;
    CpuEmissionScope emission;
    uint64_t previous=0;
    bool active=false;
    CpuOperationScope(PPCContext& ctx,uint32_t entry):context(ctx),emission(ctx,entry) {
        if(!REXCVAR_GET(native_title_operation_audit) || !NativeTitleLiveEnabled() || live_finished)return;
        const uint64_t minimum=EffectiveMinimumSceneFrame();
        if(live_gpu_frame.load(std::memory_order_acquire)<(minimum>2?minimum-2:minimum))return;
        std::lock_guard lock(operation_mutex);
        if(operation_records.size()>=16384){++operation_rejected;return;}
        try {
            record.frame=copy_title_frame_identity(ctx.r3.u32,Read,nullptr);
            record.write_before=Word(uint64_t(ctx.r3.u32)+40);
            record.entry=entry;record.caller=uint32_t(ctx.lr);
            record.args={ctx.r3.u32,ctx.r4.u32,ctx.r5.u32,ctx.r6.u32,ctx.r7.u32,ctx.r8.u32,ctx.r9.u32,ctx.r10.u32};
            record.f1=ctx.f1.u64;record.thread=reinterpret_cast<uintptr_t>(rex::runtime::ThreadState::Get());
            record.parent=previous=operation_parent;record.begin=++operation_serial;
            operation_parent=record.begin;active=true;++operation_count;
        } catch(...) {++operation_rejected;}
    }
    void returned() noexcept {record.returned=true;emission.returned=true;}
    void finish() noexcept {
        emission.finish();
        if(!active)return;
        std::lock_guard lock(operation_mutex);
        try {
            record.present_after=copy_title_frame_identity(record.frame.device,Read,nullptr).present_count;
            record.write_after=Word(uint64_t(record.frame.device)+40);
        } catch(...) {record.read_failed=true;++operation_rejected;}
        record.cpu_call=emission.call.call;record.emissions=emission.emitted;
        record.allocations=emission.allocations;record.failed_allocations=emission.failed_allocations;
        record.result=context.r3.u32;record.end=++operation_serial;
        try {operation_records.push_back(record);}catch(...){++operation_rejected;}
        operation_parent=previous;active=false;
    }
    ~CpuOperationScope(){finish();}
};
void FlushCpuOperations() noexcept {
    if(!REXCVAR_GET(native_title_operation_audit))return;
    try {
        std::lock_guard output_lock(operation_output_mutex);
        std::vector<CpuOperationRecord> records;uint64_t rejected=0,count=0,serial=0;
        {std::lock_guard lock(operation_mutex);records.swap(operation_records);
         rejected=operation_rejected;count=operation_count;serial=operation_serial;}
        const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
        // The per-call journal has no consumer: nothing in tools/ or the
        // receipt path reads it, and the audited facts a qualification needs are
        // the operation stream and the summary, both written below regardless.
        // At one line per CPU call it is the single largest artifact a long
        // route produces - about 700 MB over a 720 second run - so it is opt-in
        // rather than default. It stays available for debugging.
        static const bool retain_journal=[] {
            const auto* value=std::getenv("THPS_NATIVE_CPU_CALL_JOURNAL");
            return value && std::string_view(value)=="1";
        }();
        if(!CompactNativeMeasurementDiagnostics() && retain_journal) {
            std::ofstream out(root/"cpu-operation-calls.jsonl",std::ios::app);
            for(const auto& r:records) {
                out<<"{\"begin\":"<<r.begin<<",\"end\":"<<r.end<<",\"parent\":"<<r.parent
                   <<",\"cpu_call\":"<<r.cpu_call<<",\"emissions\":"<<r.emissions<<",\"allocations\":"<<r.allocations<<",\"failed_allocations\":"<<r.failed_allocations
                   <<",\"thread\":"<<r.thread<<",\"entry\":"<<r.entry<<",\"caller\":"<<r.caller
                   <<",\"device\":"<<r.frame.device<<",\"present_count\":"<<r.frame.present_count
                   <<",\"present_after\":"<<r.present_after<<",\"write_before\":"<<r.write_before
                   <<",\"write_after\":"<<r.write_after<<",\"result\":"<<r.result<<",\"f1_bits\":"<<r.f1
                   <<",\"returned\":"<<(r.returned?"true":"false")<<",\"read_failed\":"<<(r.read_failed?"true":"false")<<",\"args\":[";
                for(size_t i=0;i<r.args.size();++i){if(i)out<<',';out<<r.args[i];}out<<"]}\n";
            }
            out.close();if(!out)throw Error(ErrorCode::submit,"CPU operation journal write");
        }
        std::ofstream summary(root/"cpu-operation-summary.json",std::ios::trunc);
        summary<<"{\"calls\":"<<count<<",\"sequence\":"<<serial<<",\"rejected\":"<<rejected<<",\"capacity\":16384}\n";
        summary.close();if(!summary)throw Error(ErrorCode::submit,"CPU operation summary write");
    } catch(const std::exception& e){REXLOG_WARN("native CPU operation audit: {}",e.what());}
}
DeviceState* Admit(uint32_t device) {
    if(!device) return nullptr;
    auto* thread=rex::runtime::ThreadState::Get();
    if(!thread) return nullptr;
    const auto key=std::make_pair(device,reinterpret_cast<uintptr_t>(thread));
    auto found=devices.find(key);
    if(found==devices.end()) {
        if(devices.size()>=16) return nullptr;
        found=devices.try_emplace(key).first;
    }
    auto& entry=found->second;
    if(entry.failed) return nullptr;
    return &entry;
}
struct IndexedConstantAudit {
    TitleFrameIdentity frame;
    uintptr_t thread=0;
    uint32_t entered=0,prepared=0,verified=0,rejected=0,mismatched=0;
    uint32_t null_pixel=0,variant[2]{},unchanged=0,incompatible=0,vertex_defaults=0,pixel_defaults=0;
    bool reported=false;
};
// Diagnostic ownership check only: no GPU label, queue publication, draw
// suppression or persistent shader-binding claim follows from this census.
std::vector<IndexedConstantAudit> indexed_constant_audits;
struct IndexedConstantSnapshot {
    size_t census=0;
    TitleIndexedConstants owned;
};
}
std::optional<IndexedConstantSnapshot> BeginIndexedConstantAudit(uint32_t device) noexcept {
    if(!REXCVAR_GET(native_title_indexed_constants_audit) || !REXCVAR_GET(native_title_constant_order) ||
       !NativeTitleLiveEnabled())return {};
    const uint64_t minimum=EffectiveMinimumSceneFrame();
    // GPU progress merely arms the diagnostic. It does not label any CPU
    // interval or assume a counter offset. The first interval may be partial.
    if(live_gpu_frame.load(std::memory_order_acquire)<(minimum>2?minimum-2:minimum))return {};
    std::lock_guard lock(mutex);
    IndexedConstantAudit* census=nullptr;
    try {
        const auto frame=copy_title_frame_identity(device,Read,nullptr);
        const auto thread=reinterpret_cast<uintptr_t>(rex::runtime::ThreadState::Get());
        auto found=std::find_if(indexed_constant_audits.begin(),indexed_constant_audits.end(),
            [&](const auto& item){return item.frame==frame && item.thread==thread;});
        if(found==indexed_constant_audits.end()) {
            if(indexed_constant_audits.size()>=4)return {};
            indexed_constant_audits.push_back({frame,thread});found=std::prev(indexed_constant_audits.end());
        }
        census=&*found;
        if(census->reported || census->entered>=4096)return {};
        ++census->entered;
        auto* entry=Admit(device);
        if(!entry)throw Error(ErrorCode::unsupported,"Indexed constant tracker unavailable");
        auto owned=prepare_title_indexed_constants(device,entry->state,Read,
            [](void*,uint32_t address,void* out,size_t size){return Read(reinterpret_cast<void*>(1),address,out,size);},nullptr);
        ++census->prepared;
        if(!owned.pixel_shader)++census->null_pixel;
        if(owned.vertex_variant)++census->variant[*owned.vertex_variant];else ++census->unchanged;
        census->incompatible+=owned.incompatible;
        census->vertex_defaults+=owned.vertex_defaults;census->pixel_defaults+=owned.pixel_defaults;
        return IndexedConstantSnapshot{size_t(found-indexed_constant_audits.begin()),std::move(owned)};
    } catch(const std::exception& e) {
        if(census && ++census->rejected<=3)
            REXLOG_WARN("native indexed constants: prepare rejected device={:08X} present_count={} reason={}",
                device,census->frame.present_count,e.what());
    }
    return {};
}
void FinishIndexedConstantAudit(const IndexedConstantSnapshot& snapshot) noexcept {
    std::lock_guard lock(mutex);
    auto& census=indexed_constant_audits.at(snapshot.census);
    try {
        if(census.thread!=reinterpret_cast<uintptr_t>(rex::runtime::ThreadState::Get()) ||
           census.frame!=copy_title_frame_identity(census.frame.device,Read,nullptr))
            throw Error(ErrorCode::invalid_input,"CPU interval/thread changed within indexed call");
        auto* actual=Admit(census.frame.device);
        if(!actual)throw Error(ErrorCode::unsupported,"Indexed constant tracker failed during original call");
        if(const auto difference=snapshot.owned.constants.first_difference(actual->state))
            throw Error(ErrorCode::invalid_input,("Shader word/ownership mismatch at "+std::to_string(*difference)).c_str());
        ++census.verified;
    } catch(const std::exception& e) {
        if(++census.mismatched<=3)
            REXLOG_WARN("native indexed constants: return rejected device={:08X} present_count={} reason={}",
                census.frame.device,census.frame.present_count,e.what());
    }
}
void ReportIndexedConstantAudit(uint32_t device) noexcept {
    if(!REXCVAR_GET(native_title_indexed_constants_audit) || !NativeTitleLiveEnabled())return;
    std::lock_guard lock(mutex);
    try {
        const auto frame=copy_title_frame_identity(device,Read,nullptr);
        const auto thread=reinterpret_cast<uintptr_t>(rex::runtime::ThreadState::Get());
        for(size_t i=0;i<indexed_constant_audits.size();++i) {
            auto& c=indexed_constant_audits[i];
            if(c.reported || c.frame!=frame || c.thread!=thread)continue;
            std::ofstream out(std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path()/
                "indexed-constant-audit.jsonl",std::ios::app);
            out<<"{\"device\":"<<device<<",\"present_count\":"<<frame.present_count
               <<",\"thread\":"<<thread<<",\"first_observed_interval\":"<<(i==0?"true":"false")
               <<",\"full_interval_claimed\":false"
               <<",\"entered\":"<<c.entered<<",\"prepared\":"<<c.prepared<<",\"verified\":"<<c.verified
               <<",\"rejected\":"<<c.rejected<<",\"mismatched\":"<<c.mismatched
               <<",\"null_pixel\":"<<c.null_pixel<<",\"variant0_updates\":"<<c.variant[0]
               <<",\"variant1_updates\":"<<c.variant[1]<<",\"unchanged\":"<<c.unchanged
               <<",\"incompatible\":"<<c.incompatible<<",\"vertex_defaults\":"<<c.vertex_defaults
               <<",\"pixel_defaults\":"<<c.pixel_defaults<<",\"limit_reached\":"<<(c.entered==4096?"true":"false")<<"}\n";
            out.close();if(!out)throw Error(ErrorCode::submit,"Indexed constant audit receipt write");
            c.reported=true;
            REXLOG_INFO("native indexed constants: CPU interval={} entered={} verified={} rejected={} mismatched={}",
                frame.present_count,c.entered,c.verified,c.rejected,c.mismatched);
        }
    } catch(const std::exception& e) {REXLOG_WARN("native indexed constants: report rejected {}",e.what());}
}
namespace {
namespace {
std::map<uint32_t,TitleSceneInputs> scene_inputs_pending;
uint32_t scene_input_token=0;
TitleSceneClearHistory cpu_scene_clear_history;
size_t scene_input_bytes=0,scene_packet_bytes=0;
size_t scene_input_peak=0,scene_packet_peak=0,scene_owned_peak=0,scene_count_peak=0;
size_t ScenePacketBytes(const TitleSceneInputs& input) {return input.packet?title_scene_packet_bytes(*input.packet):0;}
void RecordSceneQueuePeak() {
    scene_input_peak=std::max(scene_input_peak,scene_input_bytes-scene_packet_bytes);
    scene_packet_peak=std::max(scene_packet_peak,scene_packet_bytes);
    scene_owned_peak=std::max(scene_owned_peak,scene_input_bytes);
    scene_count_peak=std::max(scene_count_peak,scene_inputs_pending.size());
}
uint64_t scene_input_prepared=0,scene_input_rejected=0,scene_input_joined=0,scene_input_failed=0;
std::atomic<uint64_t> scene_archive_records=0,scene_archive_charged=0,scene_archive_failures=0;
// Requires `mutex`. Extracted from the teardown report so a live run can show the
// same counters. A run whose scene inputs are all rejected never completes a
// frame, so `scene-input-summary.json`, written at capture teardown, is exactly
// the file that cannot be reached when those counters matter. This is what made
// an unconditional rejection invisible for a whole session.
void WriteSceneInputCounters(const std::filesystem::path& path) {
    std::ofstream out(path);
    out<<"{\"prepared\":"<<scene_input_prepared<<",\"rejected\":"<<scene_input_rejected<<",\"joined\":"<<scene_input_joined
       <<",\"original_input_budget\":"<<uint64_t(REXCVAR_GET(native_title_scene_archive_mib))*1024*1024
       <<",\"original_input_records\":"<<scene_archive_records.load()
       <<",\"original_input_charged_bytes\":"<<scene_archive_charged.load()
       <<",\"original_input_failures\":"<<scene_archive_failures.load()
       <<",\"end_failures\":"<<scene_input_failed<<",\"pending\":"<<scene_inputs_pending.size()<<",\"pending_bytes\":"<<scene_input_bytes
       <<",\"pending_packet_bytes\":"<<scene_packet_bytes
       <<",\"peak_input_bytes\":"<<scene_input_peak<<",\"peak_packet_bytes\":"<<scene_packet_peak
       <<",\"peak_owned_bytes\":"<<scene_owned_peak<<",\"peak_count\":"<<scene_count_peak
       <<",\"component_limit\":"<<title_scene_queue_component_limit
       <<",\"texture_cache_bytes\":"<<scene_texture_cache.bytes()<<",\"texture_cache_hits\":"<<scene_texture_cache.hits()
       <<",\"texture_cache_misses\":"<<scene_texture_cache.misses()<<"}\n";
}
// Requires `mutex`. Throttled to one write a second, which is cheap enough to sit
// on the rejection path and frequent enough to read from a live run.
void ReportSceneInputCountersWhileRunning() {
    static std::chrono::steady_clock::time_point next{};
    const auto now=std::chrono::steady_clock::now();
    if(now<next)return;
    next=now+std::chrono::seconds(1);
    WriteSceneInputCounters(std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path()/"scene-input-counters.json");
}
uint32_t scene_input_last_consumed=0;
thread_local uint32_t scene_preparing_token=UINT32_MAX;
TitleFinalizedVertexShaderLibrary finalized_vertex_shaders;
// Some depth draws declare the fetch-95 position stream with a six-word stride
// while the geometry is a nine-word stream. The declaration and the buffer
// disagree, the shape check passes for either stride (the byte counts divide
// both ways), and the misread surfaces only as non-finite coordinates inside
// clipping. The CPU-owned index span proves which stream the buffer is: accept
// nine words only when the declared stride cannot span the observed vertices
// and nine words matches them exactly. Retail's own wide producer exists for
// one such program; this covers the rest of the family without hardcoding a
// stride, which the family spans at 8, 9 and 12 words.
bool WidenScenePositionStride(TitleShaderResources& resources,std::span<const uint8_t> bytes,
    const TitleSceneIndices* indices,uint32_t endian) {
    // Every return names itself. This function declined silently through two deploy cycles and
    // the only record was the absence of its acceptance line, which cannot distinguish five
    // different reasons. The same instrument that closed the postfx class, for the same reason.
    // It takes the span as a parameter because the guard below it runs before the span exists.
    size_t declared_log=0,candidates_log=0;
    const auto decline=[&](const char* reason,uint64_t span) {
        static uint32_t declines=0;
        if(declines++<4096)REXLOG_INFO("native CPU position stride declined: {} bytes={} span={} endian={} declared={} candidates={}",
            reason,bytes.size(),span,endian,declared_log,candidates_log);
        return false;
    };
    if(bytes.empty() || !indices || endian>3)return decline("no bytes, no indices, or bad endian",0);
    // The observed span, not the raster clamp register: an index sequence can
    // address fewer vertices than the clamp allows.
    uint64_t vertices=0;
    for(const auto& triangle:indices->triangles)
        for(auto index:triangle)vertices=std::max(vertices,uint64_t(index)+1);
    if(!vertices)return decline("no span",0);
    // The geometry states the stride the buffer actually is, and the declaration
    // is the only other authority. They disagree when a fetch is declared with
    // the stride of a different member of its family, which no size check can
    // catch: a buffer divides by both strides, so the misread is silent and
    // surfaces only as non-finite coordinates inside clipping. The family spans
    // 8, 9 and 12 words, so the correction is derived here rather than named.
    //
    // The largest multiple of four that tiles the buffer and still covers the span. When the
    // buffer is exactly the span - the common case - that is bytes.size()/vertices, which is
    // what this always was, and it remains the largest candidate because bytes.size()/span is
    // itself a multiple of four when it divides exactly. The case that was missing is a buffer
    // holding *more* vertices than this draw indexes: bytes.size()/vertices is then not an
    // integer, the exact-multiple test returned false, and the declared stride stood even
    // though it left fewer vertices than the draw's own indices name - which the index check
    // then reported as "triangle exceeds vertex stream", a true statement about a stream that
    // was measured with the wrong stride.
    // Every multiple of four that tiles the buffer and still covers the span, largest first.
    // Which one is taken is decided below by the same criterion the evidence test applies - the
    // stride that decodes as numbers - because assuming the largest was right is something the
    // old rule did only by accident: when the buffer is exactly the span there is one
    // candidate, and "largest" and "the one that reads numbers" cannot disagree.
    std::vector<size_t> candidates;
    for(size_t candidate=12;candidate*vertices<=bytes.size();candidate+=4)
        if(bytes.size()%candidate==0 && candidate<=255*4)candidates.push_back(candidate);
    candidates_log=candidates.size();
    if(candidates.empty())return decline("no candidate tiles the buffer and covers the span",vertices);
    const TitleVertexFetch* selected=nullptr;
    for(const auto& fetch:resources.fetches)
        if(fetch.fetch==95 && fetch.offset_words==0 && fetch.format==57 && !fetch.mini) {
            if(selected)return decline("more than one position fetch declaration",vertices);
            selected=&fetch;
        }
    const auto word=[](const uint8_t* p,uint32_t order) {
        uint32_t value=uint32_t(p[0])|uint32_t(p[1])<<8|uint32_t(p[2])<<16|uint32_t(p[3])<<24;
        if(order==1)return ((value&0x00ff00ffu)<<8)|((value&0xff00ff00u)>>8);
        if(order==2)return std::byteswap(value);
        if(order==3)return (value<<16)|(value>>16);
        return value;
    };
    const auto all_finite=[&](size_t stride) {
        // A stride whose span runs past the buffer cannot be this buffer's stride, and saying so
        // is not an optimisation: without it the decode below reads past the end, which is the
        // same unbounded read the attribute reader had, and it is precisely the case this
        // function exists for. The declared stride of every draw that still refuses is in that
        // state - 36 bytes over a span of 132 in a 3168-byte buffer - so this test was answering
        // from bytes outside the buffer and then declining to act.
        if(stride*vertices>bytes.size())return false;
        for(size_t vertex=0;vertex<vertices;++vertex)
            for(size_t component=0;component<3;++component)
                if(!std::isfinite(std::bit_cast<float>(word(bytes.data()+vertex*stride+component*4,endian))))
                    return false;
        return true;
    };
    size_t derived=candidates.back();
    // A buffer longer than the span can divide by both strides by coincidence,
    // so decode both ways and require the declared one to be non-finite
    // everywhere while the derived one is finite everywhere.
    //
    // A stride that cannot tile the buffer is not a stride for it, and the
    // derived one is then the only candidate - no decoding can add anything. The
    // decode check is needed only when both strides tile the buffer by
    // coincidence, which is the case it was written for. Admitting those draws
    // needed the operation stream's cumulative event guard raised first: it was
    // the tightest of the three bounds and this route crossed it.
    const size_t declared_stride=size_t(selected->stride_words)*4;
    declared_log=declared_stride;
    if(!all_finite(derived)) {
        // Largest first, so the tightest stride that reads as numbers wins. The declared stride
        // is never a candidate: when it reads as numbers the evidence test below bails anyway.
        derived=0;
        for(auto it=candidates.rbegin();it!=candidates.rend();++it)
            if(*it!=declared_stride && all_finite(*it)) {derived=*it;break;}
        if(!derived)return decline("no candidate decodes as numbers",vertices);
    }
    if(bytes.size()%declared_stride==0 &&
       (!all_finite(derived) || all_finite(declared_stride)))
        return decline(!all_finite(derived)
            // Neither stride reads as numbers: this buffer does not hold the span at any
            // candidate, the capture is short of what the draw reads, and no stride fixes it.
            ? "no candidate reads as numbers, declared included"
            // The declared stride reads as numbers, so for this draw it is not wrong, and
            // whatever refused the draw was something else.
            : "the declared stride reads as numbers",vertices);
    const uint32_t derived_words=uint32_t(derived/4);
    if(!selected)return decline("no fetch 95 at offset 0 format 57 non-mini",vertices);
    if(selected->stride_words==derived_words)return decline("the declared stride already is the selected one",vertices);
    const uint32_t declared_words=selected->stride_words;
    for(auto& fetch:resources.fetches)
        if(fetch.fetch==95 && fetch.offset_words==0 && fetch.format==57 && !fetch.mini)
            fetch.stride_words=derived_words;
    for(auto& vertex:resources.vertices)if(vertex.fetch==95)vertex.stride_words=derived_words;
    static uint32_t reports=0;
    if(reports++<4096)REXLOG_INFO("native CPU derived position stride: vertices={} bytes={} declared_words={} derived_words={}",
        vertices,bytes.size(),declared_words,derived_words);
    return true;
}
void SelectCpuWideDepthProducer(TitleSceneInputs& input) {
    // The retail 42FB depth variant is a producer-owned 4A38 command copy
    // with fetch95 stride changed from six to nine words. Select it before
    // staging only when the CPU-owned index span and vertex byte count prove
    // the 36-byte stream, and this object has one recorded producer output.
    constexpr uint64_t baseline_fingerprint=1376292376183286350ull;
    constexpr uint64_t finalized_fingerprint=4824832909030319241ull;
    if(!input.pixel_code.empty() || input.vertex_variant || input.primitive!=6 ||
       (input.index_count!=214 && input.index_count!=241) || input.vertex_code.size()!=30 ||
       title_shader_word_fingerprint(input.vertex_code)!=baseline_fingerprint || !input.index_sequence)
        return;
    uint64_t vertices=0;
    for(const auto& triangle:input.index_sequence->triangles)
        for(auto index:triangle)vertices=std::max(vertices,uint64_t(index)+1);
    const bool exact_geometry=vertices && vertices*36==input.vertices[1].bytes.size();
    auto selected=exact_geometry?finalized_vertex_shaders.unique_finalized(
        input.shader_state.vertex_shader,input.vertex_variant,input.vertex_code):std::nullopt;
    const bool exact_source=selected && title_shader_word_fingerprint(*selected)==finalized_fingerprint;
    static uint32_t reports=0;
    if(reports++<64)REXLOG_INFO("native CPU wide-depth producer: present_count={} order={} indices={} vertices={} bytes={} exact_geometry={} exact_source={}",
        input.frame.present_count,input.operation?input.operation->order:0,input.index_count,vertices,
        input.vertices[1].bytes.size(),exact_geometry,exact_source);
    if(!exact_source)return;
    input.vertex_code=std::move(*selected);++input.vertex_producer_selections;
}
bool EmitSceneMarker(PPCContext& ctx,uint8_t* base,uint32_t device,std::span<const uint32_t> words) {
    if(!device || device>UINT32_MAX-52 || words.empty() || words.size()>6)
        throw Error(ErrorCode::invalid_input,"Scene marker arguments");
    auto write=Word(uint64_t(device)+40);
    if(uint64_t(write)+words.size()*4>Word(uint64_t(device)+48)) {
        struct Preserve {
            PPCContext& ctx;PPCContext saved;
            explicit Preserve(PPCContext& c):ctx(c){std::memcpy(&saved,&ctx,sizeof(ctx));}
            ~Preserve(){std::memcpy(&ctx,&saved,sizeof(ctx));}
        } saved(ctx);
        ctx.r3.u64=device;__imp__sub_823B5ED8(ctx,base);write=ctx.r3.u32;
    }
    if((write&3) || uint64_t(write)+words.size()*4>UINT32_MAX ||
       uint64_t(write)+words.size()*4>Word(uint64_t(device)+48))
        throw Error(ErrorCode::invalid_input,"Scene marker command watermark");
    std::array<uint8_t,24> readable{};
    if(!Read(nullptr,write+4,readable.data(),words.size()*4))
        throw Error(ErrorCode::invalid_input,"Scene marker command range");
    auto* memory=rex::runtime::ThreadState::Get()->memory();
    const auto writable=[&](uint32_t first,uint32_t last) {
        auto* heap=memory->LookupHeap(first);
        return heap && (uint32_t(heap->QueryRangeAccess(first,last))&2u);
    };
    if(!writable(write+4,write+uint32_t(words.size())*4+3) || !writable(device+40,device+43))
        throw Error(ErrorCode::invalid_input,"Scene marker write access");
    const auto store=[&](uint32_t address,uint32_t value) {
        *memory->TranslateVirtual<volatile uint32_t*>(address)=__builtin_bswap32(value);
    };
    for(size_t i=0;i<words.size();++i)store(write+uint32_t(i+1)*4,words[i]);
    store(device+40,write+uint32_t(words.size())*4);
    return true;
}
}
struct ScenePreparationScope {
    uint32_t previous=scene_preparing_token;
    explicit ScenePreparationScope(uint32_t token){scene_preparing_token=token;}
    ~ScenePreparationScope(){scene_preparing_token=previous;}
};
void PrepareSceneShaderInputs(TitleSceneInputs& owned,bool publish_cpu_outcome) {
    owned.packet.reset();owned.packet_rejection.clear();owned.no_op=TitleSceneNoOpReason::none;
    owned.shaders.reset();owned.positions.reset();owned.attributes.reset();owned.textures={};owned.unavailable_textures=0;
    owned.vertex_resources={};owned.pixel_resources={};
    owned.vertex_resources=analyze_title_shader_resources(owned.vertex_code);
    if(!owned.pixel_code.empty())owned.pixel_resources=analyze_title_shader_resources(owned.pixel_code);
    if(!owned.pixel_resources->vertices.empty())
        throw Error(ErrorCode::unsupported,"Scene pixel-stage vertex fetch resources");
    const auto renderer=std::filesystem::path(REXCVAR_GET(native_title_live_renderer)).parent_path();
    static const TitleSceneShaderLibrary shaders(renderer/"scene-sources",REXCVAR_GET(native_title_shader_directory),
        title_scene_shader_recipes(),renderer);
    owned.shaders=shaders.select(owned.vertex_code,owned.pixel_code,owned.raster.get(TitleRasterState::mode_control));
    if(!CompactNativeMeasurementDiagnostics() && REXCVAR_GET(native_title_fd00_fetch_probe) && owned.operation && owned.shaders &&
       owned.shaders->pixel_file=="ground_reflection.frag.spv" &&
       (owned.pixel_resources->texture_mask&(1u<<5))) {
        static std::mutex probe_mutex;
        const auto directory=std::filesystem::path(REXCVAR_GET(native_title_live_directory));
        if(directory.empty())throw Error(ErrorCode::invalid_input,"FD00 fetch probe requires live directory");
        const uint32_t word4=owned.fetch_words[5*6+4];
        const uint32_t bits=(word4>>12)&0x3ffu;
        const int32_t bias_steps=(bits&0x200u)?int32_t(bits)-1024:int32_t(bits);
        std::lock_guard lock(probe_mutex);
        std::ofstream out(directory.parent_path()/"fd00-fetch5-descriptors.jsonl",std::ios::app);
        out<<"{\"device\":"<<owned.frame.device<<",\"present_count\":"<<owned.frame.present_count
           <<",\"cpu_order\":"<<owned.operation->order<<",\"fetch5_words\":[";
        for(size_t i=0;i<6;++i){if(i)out<<',';out<<owned.fetch_words[5*6+i];}
        out<<"],\"lod_bias_steps\":"<<bias_steps<<"}\n";
        out.close();
        if(!out)throw Error(ErrorCode::submit,"FD00 fetch probe write");
    }
    // A translated vertex program exports the guest's own position and reads the
    // guest register image, so neither CPU stream is consumed by the draw. Skip
    // them rather than let a stream the draw never reads reject it: a position
    // declaration whose stride does not divide the captured buffer is a real
    // defect for a hand-authored adapter and irrelevant here.
    const bool translated_vertex=owned.shaders &&
        owned.shaders->vertex_file.rfind("retail_vertex_",0)==0;
    if(owned.shaders && !translated_vertex)WidenScenePositionStride(owned.vertex_resources.edit(),owned.vertices[1].bytes,
        owned.index_sequence.get(),owned.fetch_words[95*2+1]&3);
    if(owned.shaders && !translated_vertex)owned.positions=prepare_title_scene_positions(owned.vertex_resources,owned.vertices[1].bytes,owned.fetch_words[95*2+1]&3);
    if(owned.shaders && !translated_vertex)owned.attributes=prepare_title_scene_attributes(owned.vertex_resources,
        {owned.vertices[0].bytes,owned.vertices[1].bytes},{owned.fetch_words[94*2+1]&3,owned.fetch_words[95*2+1]&3});
    if(owned.shaders)owned.unavailable_textures=owned.shaders->optional_asset_mask&~owned.shaders->asset_mask;
    // Filled for every slot the recipe's mask names *or* the guest actually bound. The recipe
    // mask is a hand-written row field; a nonzero fetch constant is the guest saying it bound
    // something here, and the two disagree. The packet builds from the draw's fetch list, so a
    // slot the mask omits but the guest bound left the capture null and the packet refused
    // with "asset unavailable" - which is how 168 draws stood still while every other class in
    // the sweep was cleared. The fetch words are already here; no new state needed.
    // The recipe's mask, plus every slot this draw's pixel program reads. `pixel_resources`
    // is the resource set the packet builds its fetch list from, so this is exactly the set
    // the packet will ask for - no wider. An earlier version of this filled every slot with a
    // nonzero fetch, which is a superset: it cleared the same 168 refusals but prepared
    // textures the packet never read, and the run cost showed it (sealed 56 -> 41,
    // scene_max 716 -> 697).
    // The recipe's mask, plus every fetch the pixel resource list names - and that list is
    // exactly what the packet iterates when it builds its textures. `texture_mask` is not the
    // same set: it is the post-effect side's mask, and filling from it left 162 refusals
    // standing while the broader "any nonzero fetch" rule cleared them at a visible run cost.
    //
    // **The mask arm is gone (R-B).** It is measured redundant: over the 7,715 retained draws
    // of `out/v2011-live-candidate` the recipe's `asset_mask` is equal to the pixel fetch set
    // on 7,070 and a strict *subset* on the other 645, and names a slot the fetch set does not
    // have on **zero**. The 645 extra bits are the reserved high bindings (`0xc000`, `0x1000`,
    // `0x8000`), never an asset the mask knows and the microcode does not. So the mask could
    // only ever add slots the fetch list already had, and the derivation stands alone.
    // Reproduce with `tools/native_asset_mask_audit.py`; the audit fails closed, so a single
    // draw where the mask names an uncovered slot blocks the replacement.
    if(owned.shaders)for(uint32_t slot=0;slot<14;++slot)
        if(std::any_of(owned.pixel_resources->textures.begin(),owned.pixel_resources->textures.end(),
                       [slot](const auto& texture){return texture.fetch==int(slot);})) {
        std::array<uint32_t,6> fetch{};std::copy_n(owned.fetch_words.begin()+slot*6,6,fetch.begin());
        try {owned.textures[slot]=scene_texture_cache.prepare(fetch,
            [](void*,uint32_t a,void* p,size_t n){return Read(reinterpret_cast<void*>(1),a,p,n);},nullptr);}
        catch(const Error& e) {
            // Preserve the indexed token for unsupported candidates;
            // any native consumer of this missing asset must reject.
            if(e.code==ErrorCode::backpressure)throw;
            owned.unavailable_textures|=1u<<slot;
        }
    }
    ++owned.packet_preparations;
    try {
        auto result=prepare_title_scene_packet(owned);owned.no_op=result.no_op;
        if(result.packet)owned.packet=std::make_shared<const DrawPacket>(std::move(*result.packet));
        else if(result.no_op==TitleSceneNoOpReason::none)owned.packet_rejection="unqualified empty scene result";
    } catch(const Error& e) {
        if(e.code==ErrorCode::backpressure)throw;
        using R=TitleRasterState;
        owned.packet_rejection=std::string(e.what())+" raster={surface="+
            std::to_string(owned.raster.get(R::surface))+",color="+
            std::to_string(owned.raster.get(R::color_target))+",depth="+
            std::to_string(owned.raster.get(R::depth_target))+",mode="+
            std::to_string(owned.raster.get(R::mode_control))+",depth_control="+
            std::to_string(owned.raster.get(R::depth_control))+",color_mask="+
            std::to_string(owned.raster.get(R::color_mask))+",color_control="+
            std::to_string(owned.raster.get(R::color_control))+",blend_control="+
            std::to_string(owned.raster.get(R::blend_control))+"}";
    }
    if(publish_cpu_outcome && REXCVAR_GET(native_title_clear_inputs) && owned.operation)
        cpu_scene_clear_history.outcome(*owned.operation,owned.no_op);
    if(publish_cpu_outcome && owned.operation) {
        if(uint32_t(owned.no_op)<title_close_sites.no_op_recorded.size())
            ++title_close_sites.no_op_recorded[uint32_t(owned.no_op)];
        if(owned.no_op!=TitleSceneNoOpReason::none) {
            // A no-op is recorded where the outcome is decided, but compared where the GPU
            // draw is handled, and those are two different callbacks. This says whether the
            // recording site has the scope the comparison needs, which decides whether the
            // fix belongs here or in the dispatch that never reaches the draw.
            static std::atomic_uint32_t shown{0};
            if(shown.fetch_add(1)<24)
                REXLOG_INFO("native scene no-op recorded: order={} reason={} gpu_frame={} gpu_order={} "
                    "scope={} armed={} prepared={} rejection={}",
                    owned.operation->order,uint32_t(owned.no_op),gpu_frame,gpu_order,
                    active_scene_inputs!=nullptr,marked_scene_gate_active.load(),owned.packet_preparations,
                    owned.packet_rejection.empty()?"none":owned.packet_rejection);
        }
        StageCpuFramePacket(*owned.operation,TitleCpuPacketRole::scene,owned.packet,owned.no_op,
            owned.packet_rejection);
    }
}
uint32_t BeginSceneInputs(PPCContext& ctx,uint8_t* base) noexcept {
    if(!REXCVAR_GET(native_title_scene_inputs) || !REXCVAR_GET(native_title_constant_order) ||
       !NativeTitleLiveEnabled() || live_finished)return UINT32_MAX;
    const uint64_t minimum=EffectiveMinimumSceneFrame();
    if(live_gpu_frame.load(std::memory_order_acquire)<(minimum>2?minimum-2:minimum))return UINT32_MAX;
    uint32_t token=UINT32_MAX;
    try {
#ifndef REX_NATIVE_GUEST_ORDERED_DRAW_TOKEN_VERSION
        throw Error(ErrorCode::unsupported,"Scene inputs require SDK ordered draw token");
#else
        {
            std::lock_guard lock(mutex);
            // The token is a 32-bit identifier end to end - it is stored whole in
            // the ordered marker word, used as the pending map key and read back
            // whole - so the space is the 32-bit one and the guard only has to
            // keep it from handing out a value a live input still holds. It was
            // 32768, which a complete cretepark run exceeds: the run prepares
            // about 2400 inputs per frame and keeps going as long as frames are
            // accepted. The queue depth below is the bound that protects memory
            // and it stays; this run peaked at 1644 of its 4096.
            if(scene_input_token_exhausted(scene_input_token) || scene_inputs_pending.size()>=4096) {
                std::string detail="Scene input queue count budget token=";
                detail+=std::to_string(scene_input_token);
                detail+=" pending="+std::to_string(scene_inputs_pending.size());
                throw Error(ErrorCode::backpressure,detail.c_str());
            }
            auto* state=Admit(ctx.r3.u32);
            if(!state)throw Error(ErrorCode::unsupported,"Scene CPU constant state unavailable");
            auto owned=copy_title_scene_inputs(ctx.r3.u32,ctx.r4.u32,ctx.r5.u32,ctx.r6.u32,ctx.r7.u32,
                state->state,state->raster,Read,[](void*,uint32_t a,void* p,size_t n){return Read(reinterpret_cast<void*>(1),a,p,n);},nullptr);
            owned.anisotropic_override=CurrentSdkAnisotropicOverride();
            if(REXCVAR_GET(native_title_operation_order))owned.operation=CurrentCpuIndexed(owned.frame);
            owned.preceding_resolve=last_cpu_resolve;
            if(REXCVAR_GET(native_title_clear_inputs)) {
                if(!owned.operation)throw Error(ErrorCode::invalid_input,"CPU scene clear operation unavailable");
                owned.preceding_clear=cpu_scene_clear_history.begin(*owned.operation);
            }
            SelectCpuWideDepthProducer(owned);
            PrepareSceneShaderInputs(owned,true);
            const auto packet_bytes=ScenePacketBytes(owned),total=owned.byte_size();
            if(!title_scene_queue_fits(scene_input_bytes-scene_packet_bytes,scene_packet_bytes,total-packet_bytes,packet_bytes))
                throw Error(ErrorCode::backpressure,"Scene input/packet queue component budget");
            token=++scene_input_token;scene_input_bytes+=total;scene_packet_bytes+=packet_bytes;
            scene_inputs_pending.emplace(token,std::move(owned));RecordSceneQueuePeak();
        }
        // Publish ownership before its ordered marker can be consumed. The
        // retail body remains intact; its scope terminator prevents a skipped
        // draw from assigning this token to a later equal geometry tuple.
        uint32_t physical=0;
        {std::lock_guard lock(mutex);physical=scene_inputs_pending.at(token).indices.address;}
        const std::array<uint32_t,6> marker={0xc0041000u,0x54485038u,token,ctx.r4.u32,physical,ctx.r7.u32};
        EmitSceneMarker(ctx,base,ctx.r3.u32,marker);
        {std::lock_guard lock(mutex);++scene_input_prepared;}
        ReportSceneInputCountersWhileRunning();
        return token;
#endif
    } catch(const std::exception& e) {
        std::lock_guard lock(mutex);
        if(auto found=scene_inputs_pending.find(token);found!=scene_inputs_pending.end()) {
            scene_input_bytes-=found->second.byte_size();scene_packet_bytes-=ScenePacketBytes(found->second);scene_inputs_pending.erase(found);
        }
        const auto rejected=++scene_input_rejected;
        ReportSceneInputCountersWhileRunning();
        if(rejected<=8) {
            REXLOG_WARN("native scene inputs: prepare rejected {}",e.what());
            const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
            std::ofstream out(root/"scene-input-rejections.jsonl",std::ios::app);
            out<<"{\"ordinal\":"<<rejected<<",\"reason\":"<<std::quoted(e.what())<<"}\n";
        }
    }
    return UINT32_MAX;
}
void FinalizeSceneVertexShader(uint32_t shader,uint32_t destination,uint32_t variant,uint32_t caller) noexcept {
    if(!REXCVAR_GET(native_title_scene_inputs) || !REXCVAR_GET(native_title_constant_order) ||
       !NativeTitleLiveEnabled() || live_finished)return;
    if(caller!=0x823C2858u && caller!=0x823C26B4u)return;
    std::lock_guard lock(mutex);
    auto found=scene_inputs_pending.find(scene_preparing_token);
    try {
        if(scene_preparing_token==UINT32_MAX) {
            const auto count=title_vertex_shader_variant_words(shader,variant,Read,nullptr);
            auto baseline=copy_title_vertex_shader_variant(shader,variant,count,Read,
                [](void*,uint32_t a,void* p,size_t n){return Read(reinterpret_cast<void*>(1),a,p,n);},nullptr);
            auto words=copy_title_vertex_shader_output(shader,variant,count,destination,Read,nullptr);
            finalized_vertex_shaders.update(shader,variant,baseline,words);
            static uint32_t outside_serial=0;
            const auto serial=++outside_serial;
            if(serial<=64) {
                const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
                std::ofstream out(root/"scene-vertex-finalizations-outside.jsonl",std::ios::app);
                out<<"{\"serial\":"<<serial<<",\"shader_object\":"<<shader<<",\"destination\":"<<destination
                   <<",\"variant\":"<<variant<<",\"caller\":"<<caller<<",\"words\":"<<count
                   <<",\"before_fingerprint\":"<<title_shader_word_fingerprint(baseline)
                   <<",\"after_fingerprint\":"<<title_shader_word_fingerprint(words)<<"}\n";
                if(!out)throw Error(ErrorCode::submit,"Out-of-scope shader finalization receipt");
            }
            return;
        }
        if(found==scene_inputs_pending.end())throw Error(ErrorCode::invalid_input,"Scene shader finalized after token consumption");
        auto& input=found->second;
        // A mode transition may also prepare the other vertex variant. It
        // cannot replace the variant selected for this indexed CPU draw.
        if(shader!=input.shader_state.vertex_shader || variant!=input.vertex_variant)return;
        if(input.frame!=copy_title_frame_identity(input.frame.device,Read,nullptr))
            throw Error(ErrorCode::invalid_input,"Scene shader finalization CPU interval changed");
        auto words=copy_title_vertex_shader_output(shader,variant,uint32_t(input.vertex_code.size()),destination,Read,nullptr);
        const auto before=title_shader_word_fingerprint(input.vertex_code),after=title_shader_word_fingerprint(words);
        size_t changed=0;for(size_t i=0;i<words.size();++i)changed+=words[i]!=input.vertex_code[i];
        finalized_vertex_shaders.update(shader,variant,input.vertex_code,words);
        static uint32_t serial=0,retained=0;const auto id=++serial;
        const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
        const bool retain=changed && retained<8;
        if(retain) {
            ++retained;
            for(bool patched:{false,true}) {
                const auto& code=patched?words:input.vertex_code;
                const auto path=root/("scene-vertex-finalization-"+std::to_string(id)+(patched?"-after.source":"-before.source"));
                std::ofstream out(path,std::ios::binary);
                for(auto word:code)for(unsigned byte=0;byte<4;++byte)out.put(char(word>>(byte*8)));
                if(!out)throw Error(ErrorCode::submit,"Scene shader finalization source receipt");
            }
        }
        if(changed) {
            auto next=input;next.vertex_code=std::move(words);
            PrepareSceneShaderInputs(next,true);
            const auto old_size=input.byte_size(),new_size=next.byte_size();
            const auto old_packet=ScenePacketBytes(input),new_packet=ScenePacketBytes(next);
            if(!title_scene_queue_fits(scene_input_bytes-scene_packet_bytes-(old_size-old_packet),
                                      scene_packet_bytes-old_packet,new_size-new_packet,new_packet))
                throw Error(ErrorCode::backpressure,"Scene shader finalization input budget");
            scene_input_bytes=scene_input_bytes-old_size+new_size;scene_packet_bytes=scene_packet_bytes-old_packet+new_packet;
            input=std::move(next);RecordSceneQueuePeak();
        }
        ++input.vertex_finalizations;
        if(!CompactNativeMeasurementDiagnostics()) {
            std::ofstream out(root/"scene-vertex-finalizations.jsonl",std::ios::app);
            out<<"{\"serial\":"<<id<<",\"token\":"<<scene_preparing_token<<",\"device\":"<<input.frame.device
               <<",\"present_count\":"<<input.frame.present_count<<",\"shader_object\":"<<shader<<",\"destination\":"<<destination
               <<",\"variant\":"<<variant<<",\"caller\":"<<caller<<",\"index_count\":"<<input.index_count
               <<",\"words\":"<<input.vertex_code.size()<<",\"before_fingerprint\":"<<before<<",\"after_fingerprint\":"<<after
               <<",\"changed_words\":"<<changed<<",\"source_retained\":"<<(retain?"true":"false")<<"}\n";
            if(!out)throw Error(ErrorCode::submit,"Scene shader finalization receipt");
        }
    } catch(const std::exception& e) {
        if(found!=scene_inputs_pending.end())found->second.vertex_finalization_failed=true;
        ++scene_input_failed;REXLOG_WARN("native scene inputs: vertex finalization rejected token={} {}",scene_preparing_token,e.what());
    }
}
void EndSceneInputs(PPCContext& ctx,uint8_t* base,uint32_t device,uint32_t token) noexcept {
    if(token==UINT32_MAX)return;
    try {const std::array<uint32_t,3> marker={0xc0011000u,0x54485039u,token};EmitSceneMarker(ctx,base,device,marker);}
    catch(const std::exception& e) {std::lock_guard lock(mutex);++scene_input_failed;REXLOG_WARN("native scene inputs: end rejected {}",e.what());}
}
void ApplySceneRaster(const TitleRasterState& owned,rex::graphics::NativeGuestVertexState& state,uint64_t& words,bool verify=true) {
    using R=TitleRasterState;
    for(auto [field,value]:std::initializer_list<std::pair<R::Field,uint32_t*>>{
        {R::surface,&state.rb_surface_info},{R::color_target,&state.rb_color_info[0]},
        {R::color1,&state.rb_color_info[1]},{R::color2,&state.rb_color_info[2]},{R::color3,&state.rb_color_info[3]},
        {R::depth_target,&state.rb_depth_info},{R::color_mask,&state.rb_color_mask},
        {R::depth_control,&state.rb_depthcontrol},{R::color_control,&state.rb_colorcontrol},
        {R::mode_control,&state.rb_modecontrol},{R::alpha_reference,&state.rb_alpha_ref_bits},
        {R::blend_control,&state.rb_blendcontrol[0]},{R::blend1,&state.rb_blendcontrol[1]},
        {R::blend2,&state.rb_blendcontrol[2]},{R::blend3,&state.rb_blendcontrol[3]},
        {R::stencil_reference,&state.rb_stencilrefmask},{R::index_offset,&state.vgt_indx_offset},
        {R::min_index,&state.vgt_min_vtx_indx},{R::max_index,&state.vgt_max_vtx_indx},
        {R::clip_control,&state.pa_cl_clip_cntl},{R::raster_control,&state.pa_su_sc_mode_cntl},
        {R::vte_control,&state.pa_cl_vte_cntl},{R::vertex_control,&state.pa_su_vtx_cntl},
        {R::window_offset,&state.pa_sc_window_offset},
        {R::xscale,&state.guest_viewport_bits[0]},{R::xoffset,&state.guest_viewport_bits[1]},
        {R::yscale,&state.guest_viewport_bits[2]},{R::yoffset,&state.guest_viewport_bits[3]},
        {R::zscale,&state.guest_viewport_bits[4]},{R::zoffset,&state.guest_viewport_bits[5]}}) {
        const auto cpu=owned.get(field);
        if(verify && cpu!=*value)throw Error(ErrorCode::invalid_input,("Scene CPU/GPU raster mismatch field="+
            std::to_string(field)+" cpu="+std::to_string(cpu)+" gpu="+std::to_string(*value)).c_str());
        *value=cpu;++words;
    }
}
void ApplySceneViewport(const TitleViewportState& owned,rex::graphics::NativeGuestVertexState& state,uint64_t& values,bool verify=true) {
    // Explicit current native capture policy: 1x, D3D half-pixel convention,
    // conventional targets, float24 packed into half of the host depth range.
    if(verify && (state.render_target_path!=0 || state.resolution_scale[0]!=1 || state.resolution_scale[1]!=1 || !state.half_pixel_offset))
        throw Error(ErrorCode::unsupported,"Scene viewport oracle policy differs from native policy");
    const auto floats=[&](const auto& cpu,float* gpu) {
        for(size_t i=0;i<cpu.size();++i) {
            if(verify && std::bit_cast<uint32_t>(cpu[i])!=std::bit_cast<uint32_t>(gpu[i]))
                throw Error(ErrorCode::invalid_input,"Scene CPU/GPU viewport float mismatch");
            gpu[i]=cpu[i];++values;
        }
    };
    const auto integers=[&](const auto& cpu,auto* gpu) {
        for(size_t i=0;i<cpu.size();++i) {
            if(verify && int64_t(cpu[i])!=int64_t(gpu[i]))throw Error(ErrorCode::invalid_input,"Scene CPU/GPU viewport integer mismatch");
            gpu[i]=cpu[i];++values;
        }
    };
    integers(owned.viewport_offset,state.host_viewport_offset);integers(owned.viewport_extent,state.host_viewport_extent);
    const std::array<float,2> depth={state.host_z_min,state.host_z_max};
    if(verify && (depth[0]!=owned.viewport[4] || depth[1]!=owned.viewport[5]))
        throw Error(ErrorCode::invalid_input,"Scene CPU/GPU viewport depth mismatch");
    state.host_z_min=owned.viewport[4];state.host_z_max=owned.viewport[5];values+=2;
    floats(owned.ndc_scale,state.ndc_scale);floats(owned.ndc_offset,state.ndc_offset);
    floats(owned.viewport,state.dynamic_viewport);
    integers(owned.scissor_offset,state.scissor_offset);integers(owned.scissor_extent,state.scissor_extent);
    integers(owned.scissor_offset,state.dynamic_scissor_offset);integers(owned.scissor_extent,state.dynamic_scissor_extent);
}
void ReportSceneIdentityFailure(const TitleSceneInputs& input,const rex::graphics::NativeGuestOutputProbeContext& context,
    uint64_t order,uint32_t token) {
    static unsigned reports=0;if(reports++>=8)return;
    const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
    std::ofstream out(root/"scene-input-rejects.jsonl",std::ios::app);
    out<<"{\"frame\":"<<context.current_frame<<",\"order\":"<<order<<",\"token\":"<<token
       <<",\"cpu_frame\":"<<input.frame.present_count<<",\"prepared_pair\":"<<(input.shaders?"true":"false")
       <<",\"prepared_hashes\":["<<(input.shaders?input.shaders->vertex.source_hash:0)<<','
       <<(input.shaders?input.shaders->pixel.source_hash:0)<<']'
       <<",\"shader_object\":"<<input.shader_state.vertex_shader<<",\"vertex_variant\":"<<input.vertex_variant
       <<",\"vertex_producer_selections\":"<<input.vertex_producer_selections
       <<",\"primitive\":["<<input.primitive<<','<<context.current_primitive_type<<"],\"count\":["<<input.index_count<<','<<context.current_index_count
       <<"],\"index_element\":["<<input.index_element<<','<<context.current_index_element_size<<"],\"index_address\":["<<input.indices.address<<','<<context.current_geometry.index_guest_base
       <<"],\"index_bytes\":["<<input.indices.bytes.size()<<','<<context.current_geometry.index_size_bytes<<"],\"bindings\":"<<context.current_geometry.vertex_binding_count
       <<",\"stages\":[";
    for(unsigned pixel=0;pixel<2;++pixel) {
        const auto& cpu=pixel?input.pixel_code:input.vertex_code;
        const auto* words=pixel?context.current_pixel_ucode:context.current_vertex_ucode;
        const auto count=pixel?context.current_pixel_ucode_dword_count:context.current_vertex_ucode_dword_count;
        const auto hash=pixel?context.current_pixel_ucode_hash:context.current_vertex_ucode_hash;
        if(count>16384 || (count && !words))throw Error(ErrorCode::invalid_input,"Rejected scene shader diagnostic bounds");
        const std::span<const uint32_t> gpu(words,count);
        size_t first=0;while(first<std::min(cpu.size(),gpu.size()) && cpu[first]==gpu[first])++first;
        if(pixel)out<<',';
        out<<"{\"gpu_hash\":"<<hash<<",\"cpu_words\":"<<cpu.size()<<",\"gpu_words\":"<<gpu.size()<<",\"first_difference\":"<<first<<'}';
        for(bool native:{false,true}) {
            const auto data=native?std::span(cpu):gpu;
            const auto name="scene-reject-"+std::to_string(token)+(native?"-cpu":"-gpu")+(pixel?".frag.source":".vert.source");
            std::ofstream code(root/name,std::ios::binary);
            for(uint32_t word:data)for(unsigned byte=0;byte<4;++byte)code.put(char(word>>(byte*8)));
            if(!code)throw Error(ErrorCode::submit,"Rejected scene shader diagnostic write");
        }
    }
    out<<"]}\n";if(!out)throw Error(ErrorCode::submit,"Rejected scene identity diagnostic write");
}
void RetainUnsupportedSceneShaders(const TitleSceneInputs& input,
    const rex::graphics::NativeGuestOutputProbeContext& context,uint64_t order,uint32_t token) {
    static std::mutex capture_mutex;
    static std::set<std::pair<uint64_t,uint64_t>> retained;
    std::lock_guard lock(capture_mutex);
    const auto key=std::pair{context.current_vertex_ucode_hash,context.current_pixel_ucode_hash};
    if(retained.contains(key) || retained.size()>=64)return;
    const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path()/"unsupported-scene-sources";
    std::filesystem::create_directories(root);
    const auto retain=[&](uint64_t hash,bool pixel,std::span<const uint32_t> words) {
        if(!hash || words.empty())return;
        std::ostringstream name;name<<std::hex<<std::setfill('0')<<std::setw(16)<<hash
            <<(pixel?".frag.source":".vert.source");
        std::ofstream out(root/name.str(),std::ios::binary|std::ios::trunc);
        for(uint32_t word:words)for(unsigned byte=0;byte<4;++byte)out.put(char(word>>(byte*8)));
        out.close();if(!out)throw Error(ErrorCode::submit,"Unsupported scene shader source write");
    };
    retain(key.first,false,input.vertex_code);retain(key.second,true,input.pixel_code);
    std::ofstream out(root/"receipt.jsonl",std::ios::app);
    out<<"{\"frame\":"<<context.current_frame<<",\"order\":"<<order<<",\"token\":"<<token
       <<",\"vertex_hash\":"<<key.first<<",\"pixel_hash\":"<<key.second
       <<",\"vertex_words\":"<<input.vertex_code.size()<<",\"pixel_words\":"<<input.pixel_code.size()
       <<",\"vertex_fingerprint\":"<<title_shader_word_fingerprint(input.vertex_code)
       <<",\"pixel_fingerprint\":"<<title_shader_word_fingerprint(input.pixel_code)
       // Live texture mask so a generated recipe gets the adapter's asset_mask.
       <<",\"texture_mask\":"<<context.current_textures.used_fetch_mask<<"}\n";
    out.close();if(!out)throw Error(ErrorCode::submit,"Unsupported scene shader receipt write");
    retained.insert(key);
}
void RetainCf63Evidence(const TitleSceneInputs& input,
    const rex::graphics::NativeGuestOutputProbeContext& context,uint64_t order,uint32_t token) {
    constexpr uint64_t vertex_hash=0xCF63C4DAC689BAE8ull;
    constexpr uint64_t pixel_hash=0x1E237FE2F03436E4ull;
    if(context.current_vertex_ucode_hash!=vertex_hash || context.current_pixel_ucode_hash!=pixel_hash)return;
    static std::mutex capture_mutex;
    static unsigned retained=0;
    std::lock_guard lock(capture_mutex);
    if(retained>=4)return;
    constexpr std::array<uint32_t,8> vertex_constants={216,217,218,219,224,225,226,227};
    constexpr std::array<uint32_t,23> pixel_constants={0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,155,177,178,179,180,181,182,243};
    constexpr std::array<uint32_t,2> pixel_constants_high={254,255};
    std::ostringstream json;
    json<<"{\"schema\":1,\"frame\":"<<context.current_frame<<",\"order\":"<<order
        <<",\"token\":"<<token<<",\"vertex_hash\":"<<vertex_hash<<",\"pixel_hash\":"<<pixel_hash;
    const auto constants=[&](const char* name,const auto& indices,bool pixel) {
        json<<",\""<<name<<"\":[";
        for(size_t i=0;i<indices.size();++i) {
            if(i)json<<',';
            json<<"{\"index\":"<<indices[i];
            try {
                const auto bits=pixel?input.shader_state.constants.pixel(indices[i]):input.shader_state.constants.vertex(indices[i]);
                json<<",\"bits\":[";
                for(size_t word=0;word<bits.size();++word){if(word)json<<',';json<<bits[word];}
                json<<']';
            } catch(const Error&) {json<<",\"unavailable\":true";}
            json<<'}';
        }
        json<<']';
    };
    constants("vertex_constants",vertex_constants,false);
    constants("pixel_constants",pixel_constants,true);
    constants("pixel_constants_high",pixel_constants_high,true);
    json<<",\"loop_constant\":{\"id\":31,\"control_index\":39";
    try {
        const uint32_t loop=input.shader_state.constants.control(39);
        json<<",\"word\":"<<loop<<",\"count\":"<<(loop&255)<<",\"start\":"<<((loop>>8)&255)
            <<",\"step\":"<<int32_t(int8_t(loop>>16));
    } catch(const Error&) {json<<",\"unavailable\":true";}
    json<<"},\"textures\":[";
    const uint32_t mask=input.vertex_resources->texture_mask|input.pixel_resources->texture_mask;
    bool first=true;
    for(uint32_t fetch=0;fetch<14;++fetch)if(mask&(1u<<fetch)) {
        if(!first)json<<',';first=false;
        std::array<uint32_t,6> words{};std::copy_n(input.fetch_words.begin()+fetch*6,6,words.begin());
        json<<"{\"fetch\":"<<fetch<<",\"descriptor\":[";
        for(size_t i=0;i<words.size();++i){if(i)json<<',';json<<words[i];}
        json<<']';
        try {
            const auto layout=decode_title_texture(words);
            json<<",\"width\":"<<layout.texture.width<<",\"height\":"<<layout.texture.height
                <<",\"layers\":"<<layout.texture.array_layers()<<",\"dimension\":"<<uint32_t(layout.texture.dimension)
                <<",\"format\":"<<uint32_t(layout.texture.format);
        } catch(const Error&) {json<<",\"layout_unavailable\":true";}
        json<<'}';
    }
    json<<"]}\n";
    const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
    std::filesystem::create_directories(root);
#if defined(_WIN32)
    std::ofstream out(root/"cf63-1e23-evidence.jsonl",std::ios::app);out<<json.str();out.close();
    if(!out)throw Error(ErrorCode::submit,"CF63/1E23 evidence write");
#else
    const auto path=root/"cf63-1e23-evidence.jsonl";
    const int fd=open(path.c_str(),O_WRONLY|O_CREAT|O_APPEND|O_CLOEXEC,0600);
    if(fd<0)throw Error(ErrorCode::submit,"CF63/1E23 evidence open");
    const auto payload=json.str();size_t written=0;
    while(written<payload.size()) {
        const auto amount=write(fd,payload.data()+written,payload.size()-written);
        if(amount<=0){close(fd);throw Error(ErrorCode::submit,"CF63/1E23 evidence write");}
        written+=size_t(amount);
    }
    if(close(fd))throw Error(ErrorCode::submit,"CF63/1E23 evidence close");
#endif
    ++retained;
}
SceneInputScope::SceneInputScope(const rex::graphics::NativeGuestOutputProbeContext& context,uint64_t draw_order)
    :original(context),order(draw_order) {
    if(!REXCVAR_GET(native_title_scene_inputs) || !context.current_indexed)return;
#ifdef REX_NATIVE_GUEST_ORDERED_DRAW_TOKEN_VERSION
    token=context.current_ordered_draw_token;
#endif
    if(token==UINT32_MAX) {
        // Ordered markers exist only while the opted-in capture runs. After
        // StopNativeTitleCapture the title keeps drawing, so a missing token is
        // expected there; during the capture it is a real marker gap.
        if(order && !live_finished.load(std::memory_order_acquire))
            throw Error(ErrorCode::unsupported,"Scene indexed draw has no CPU token");
        return;
    }
    {
        std::lock_guard lock(mutex);
        auto found=scene_inputs_pending.find(token);
        if(found==scene_inputs_pending.end() || token<=scene_input_last_consumed)
            throw Error(ErrorCode::invalid_input,"Scene CPU token missing/reused/reordered");
        scene_input_last_consumed=token;scene_input_bytes-=found->second.byte_size();scene_packet_bytes-=ScenePacketBytes(found->second);
        owned=std::move(found->second);scene_inputs_pending.erase(found);
    }
    auto& input=*owned;
    if(input.shaders && input.shaders->vertex.source_hash==0xDE49B6743186CEB8ull &&
       input.shaders->pixel.source_hash==0x15941A9C1062510Full &&
       input.anisotropic_override!=CurrentSdkAnisotropicOverride())
        throw Error(ErrorCode::invalid_input,"Scene anisotropy override changed after CPU packet preparation");
    if(context.current_vertex_ucode_dword_count>16384 ||
       (context.current_vertex_ucode_dword_count && !context.current_vertex_ucode))
        throw Error(ErrorCode::invalid_input,"Scene GPU vertex shader bounds");
    const std::span<const uint32_t> gpu_vertex(context.current_vertex_ucode,context.current_vertex_ucode_dword_count);
    if(input.vertex_code.size()!=gpu_vertex.size() || !std::equal(input.vertex_code.begin(),input.vertex_code.end(),gpu_vertex.begin())) {
        std::optional<std::vector<uint32_t>> selected;
        {std::lock_guard lock(mutex);selected=finalized_vertex_shaders.select(
            input.shader_state.vertex_shader,input.vertex_variant,gpu_vertex);}
        if(selected) {
            auto next=input;next.vertex_code=std::move(*selected);++next.vertex_producer_selections;
            // GPU selection may recompute a candidate, but the CPU interval
            // has advanced and its staged packet must remain immutable.
            PrepareSceneShaderInputs(next,false);input=std::move(next);
            static uint32_t producer_selection_reports=0;
            if(producer_selection_reports++<64) {
                const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
                std::ofstream out(root/"scene-vertex-producer-selections.jsonl",std::ios::app);
                out<<"{\"frame\":"<<context.current_frame<<",\"order\":"<<order<<",\"token\":"<<token
                   <<",\"shader_object\":"<<input.shader_state.vertex_shader<<",\"variant\":"<<input.vertex_variant
                   <<",\"source_hash\":"<<context.current_vertex_ucode_hash
                   <<",\"fingerprint\":"<<title_shader_word_fingerprint(input.vertex_code)
                   <<",\"words\":"<<input.vertex_code.size()<<"}\n";
                if(!out)throw Error(ErrorCode::submit,"Scene producer selection receipt");
            }
        }
    }
#if defined(REX_NATIVE_GUEST_SHADER_CONTROL_VERSION) && REX_NATIVE_GUEST_SHADER_CONTROL_VERSION == 1
    rex::graphics::NativeGuestShaderControl control_oracle{};
    if(!context.read_current_shader_control ||
       !context.read_current_shader_control(context.command_context,&control_oracle))
        throw Error(ErrorCode::unsupported,"Scene shader control oracle unavailable");
    input.shader_state.constants.verify_control(control_oracle.words);
#else
    throw Error(ErrorCode::unsupported,"Scene shader controls require the matched SDK oracle");
#endif
    if(REXCVAR_GET(native_title_operation_order) && order) {
        if(!input.operation)throw Error(ErrorCode::invalid_input,"Scene CPU operation identity missing");
        std::lock_guard lock(emission_mutex);
        emission_stream.bind_indexed(*input.operation,context.current_frame,order,
            {true,false,context.current_primitive_type,context.current_index_count});
    }
    if(input.vertex_finalization_failed)throw Error(ErrorCode::invalid_input,"Scene shader finalization failed");
    if(input.shaders && (input.shaders->vertex.source_hash!=context.current_vertex_ucode_hash ||
       (!input.pixel_code.empty() && input.shaders->pixel.source_hash!=context.current_pixel_ucode_hash))) {
        ReportSceneIdentityFailure(input,context,order,token);
        throw Error(ErrorCode::invalid_input,"Scene prepared shader semantic identity differs from oracle");
    }
    const auto& oracle_geometry=context.current_geometry;
    const auto equal=[](const auto& words,const uint32_t* actual,uint32_t count) {
        return actual && words.size()==count && std::equal(words.begin(),words.end(),actual);
    };
    if(input.primitive!=context.current_primitive_type || input.index_count!=context.current_index_count ||
       input.indices.address!=oracle_geometry.index_guest_base ||
       input.indices.bytes.size()!=oracle_geometry.index_size_bytes ||
       !equal(input.vertex_code,context.current_vertex_ucode,context.current_vertex_ucode_dword_count) ||
       (!input.pixel_code.empty() && !equal(input.pixel_code,context.current_pixel_ucode,context.current_pixel_ucode_dword_count))) {
        ReportSceneIdentityFailure(input,context,order,token);
        throw Error(ErrorCode::invalid_input,"Scene CPU token shader/geometry identity mismatch");
    }
    if(!input.shaders) {
        RetainUnsupportedSceneShaders(input,context,order,token);
        RetainCf63Evidence(input,context,order,token);
    }
#if defined(REX_NATIVE_GUEST_INDEX_STATE_VERSION) && REX_NATIVE_GUEST_INDEX_STATE_VERSION == 1
    const auto& index=context.current_index_state;
    const uint32_t expected_size=(input.index_count*(input.index_element/2))|(input.index_endian<<30);
    const uint32_t expected_draw=(input.index_count<<16)|input.primitive|(input.index_element==4?2048u:0u);
    if(!index.valid || index.dma_base!=input.indices.address || index.dma_size!=expected_size ||
       index.draw_initiator!=expected_draw || index.reset_index!=input.raster.get(TitleRasterState::index_reset))
        throw Error(ErrorCode::invalid_input,"Scene CPU index command metadata differs from oracle");
#else
    throw Error(ErrorCode::unsupported,"Scene CPU indices require raw SDK index-state oracle");
#endif
    geometry.index_guest_base=input.indices.address;
    geometry.index_size_bytes=uint32_t(input.indices.bytes.size());
    if(input.vertex_resources->vertices.empty() || input.vertex_resources->vertices.size()>2)
        throw Error(ErrorCode::unsupported,"Scene CPU shader vertex resource count");
    for(const auto& resource:input.vertex_resources->vertices) {
        if(resource.fetch<94 || resource.fetch>95)
            throw Error(ErrorCode::unsupported,"Scene CPU shader vertex resource range");
        const auto& stream=input.vertices[resource.fetch-94];
        const auto binding=geometry.vertex_binding_count++;
        geometry.vertex_fetch_constants[binding]=resource.fetch;
        geometry.vertex_guest_bases[binding]=stream.address;
        geometry.vertex_size_bytes[binding]=uint32_t(stream.bytes.size());
    }
    textures.used_fetch_mask=input.vertex_resources->texture_mask|input.pixel_resources->texture_mask;
    for(uint32_t fetch=0;fetch<32;++fetch)if(textures.used_fetch_mask&(1u<<fetch))
        std::copy_n(input.fetch_words.begin()+fetch*6,6,textures.fetch_dwords[fetch]);
    if(geometry.vertex_binding_count!=oracle_geometry.vertex_binding_count ||
       textures.used_fetch_mask!=context.current_textures.used_fetch_mask)
        throw Error(ErrorCode::invalid_input,"Scene CPU shader resource plan differs from oracle");
    for(uint32_t i=0;i<geometry.vertex_binding_count;++i)
        if(geometry.vertex_fetch_constants[i]!=oracle_geometry.vertex_fetch_constants[i] ||
           geometry.vertex_guest_bases[i]!=oracle_geometry.vertex_guest_bases[i] ||
           geometry.vertex_size_bytes[i]!=oracle_geometry.vertex_size_bytes[i])
            throw Error(ErrorCode::invalid_input,"Scene CPU vertex resource metadata differs from oracle");
    rex::graphics::NativeGuestVertexState state{};
    if(!context.read_current_vertex_state ||
       !context.read_current_vertex_state(context.command_context,nullptr,0,&state) ||
       state.vgt_indx_offset || !state.unconditional ||
       state.captured_vertex_fetch_count!=geometry.vertex_binding_count ||
       (input.pixel_code.empty() && (state.rb_color_mask || context.current_textures.used_fetch_mask)))
        throw Error(ErrorCode::unsupported,"Scene CPU token draw state outside scope");
    target_oracle=DrawPacket::AttachmentTarget{state.rb_surface_info,state.rb_color_info[0],state.rb_depth_info};
    ApplySceneRaster(input.raster,state,raster_words);
    ApplySceneViewport(input.viewport,state,viewport_values);
    const auto verify=[](const TitleSceneRange& range) {
        std::vector<uint8_t> actual(range.bytes.size());
        if(!Read(reinterpret_cast<void*>(1),range.address,actual.data(),actual.size()) || actual!=range.bytes)
            throw Error(ErrorCode::invalid_input,"Scene CPU geometry differs at consumption");
    };
    verify(input.indices);
    for(uint32_t i=0;i<geometry.vertex_binding_count;++i) {
        const auto fetch=geometry.vertex_fetch_constants[i];
        if(fetch<94 || fetch>95 || state.vertex_fetch_indices[i]!=fetch ||
           !std::equal(state.vertex_fetch_words[i],state.vertex_fetch_words[i]+2,input.fetch_words.begin()+fetch*2))
            throw Error(ErrorCode::invalid_input,"Scene CPU vertex descriptor mismatch");
        const auto& stream=input.vertices[fetch-94];
        if(stream.address!=geometry.vertex_guest_bases[i] || stream.bytes.size()!=geometry.vertex_size_bytes[i])
            throw Error(ErrorCode::invalid_input,"Scene CPU vertex range mismatch");
        verify(stream);
    }
    for(uint32_t fetch=0;fetch<32;++fetch)if(context.current_textures.used_fetch_mask&(1u<<fetch))
        if(!std::equal(context.current_textures.fetch_dwords[fetch],context.current_textures.fetch_dwords[fetch]+6,
                       input.fetch_words.begin()+fetch*6))
            throw Error(ErrorCode::invalid_input,"Scene CPU texture descriptor mismatch");
    if(input.vertex_finalizations && !CompactNativeMeasurementDiagnostics()) {
        // Warm-up draws have no frame census order. Preserve the exact patched
        // token's successful source/geometry join even in that interval.
        const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
        std::ofstream out(root/"scene-vertex-finalization-joins.jsonl",std::ios::app);
        out<<"{\"frame\":"<<context.current_frame<<",\"order\":"<<order<<",\"token\":"<<token
           <<",\"device\":"<<input.frame.device<<",\"present_count\":"<<input.frame.present_count
           <<",\"vertex_source\":"<<context.current_vertex_ucode_hash<<",\"pixel_source\":"<<context.current_pixel_ucode_hash
           <<",\"vertex_fingerprint\":"<<title_shader_word_fingerprint(input.vertex_code)
           <<",\"vertex_words\":"<<input.vertex_code.size()<<",\"index_count\":"<<input.index_count
           <<",\"finalizations\":"<<input.vertex_finalizations<<"}\n";
        if(!out)throw Error(ErrorCode::submit,"Scene shader finalization join receipt");
    }
    // Retain the immutable pre-submit snapshot only AFTER the independent GPU
    // token, source, raster, viewport and geometry joins above. An archive error
    // rejects this draw and poisons retention for the execution; do not turn a
    // partial archive into a successful capture by silently dropping records.
    const auto archive_mib=REXCVAR_GET(native_title_scene_archive_mib);
    if(order && (archive_mib || scene_archive_records.load())) {
        if(scene_archive_failures.load())throw Error(ErrorCode::invalid_input,"Original scene archive already failed");
        try {
            const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
            static const auto archive_root=root;
            static const auto archive_budget=uint64_t(archive_mib)*1024*1024;
            if(root!=archive_root || uint64_t(archive_mib)*1024*1024!=archive_budget)
                throw Error(ErrorCode::invalid_input,"Original scene archive configuration changed");
            static std::unique_ptr<TitleSceneArchiveWriter> archive;
            if(!archive)archive=std::make_unique<TitleSceneArchiveWriter>(root/"original-scene-inputs",archive_budget);
            original_input_file=archive->save(input,context.current_frame,order,token).lexically_relative(root).string();
            scene_archive_records.store(archive->records());scene_archive_charged.store(archive->charged_bytes());
        } catch(...) {++scene_archive_failures;throw;}
    }
    {std::lock_guard lock(mutex);++scene_input_joined;}
    previous=active_scene_inputs;active_scene_inputs=this;
}
SceneInputScope::~SceneInputScope() {
    if(!owned)return;
    active_scene_inputs=previous;
    if(!order || CompactNativeMeasurementDiagnostics())return;
    try {
        const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
        std::ofstream out(root/"scene-input-joins.jsonl",std::ios::app);
        out<<"{\"frame\":"<<original.current_frame<<",\"order\":"<<order<<",\"token\":"<<token
           <<",\"original_input_file\":"<<std::quoted(original_input_file)
           <<",\"device\":"<<owned->frame.device<<",\"present_count\":"<<owned->frame.present_count
           <<",\"cpu_call\":"<<(owned->operation?owned->operation->call:0)
           <<",\"cpu_order\":"<<(owned->operation?owned->operation->order:0)
           <<",\"prepared_order\":"<<(owned->packet?owned->packet->draw_id:0)
           <<",\"owned_bytes\":"<<owned->byte_size()<<",\"geometry_reads\":"<<geometry_reads
           <<",\"constant_vectors\":"<<constant_vectors<<",\"raster_words\":"<<raster_words<<",\"viewport_values\":"<<viewport_values
           <<",\"raster\":"<<owned->raster.get(TitleRasterState::raster_control)
           <<",\"color_control\":"<<owned->raster.get(TitleRasterState::color_control)
           <<",\"alpha_reference_bits\":"<<owned->raster.get(TitleRasterState::alpha_reference)
           <<",\"depth_control\":"<<owned->raster.get(TitleRasterState::depth_control)
           <<",\"blend_control\":["<<owned->raster.get(TitleRasterState::blend_control)
           <<','<<owned->raster.get(TitleRasterState::blend1)<<','<<owned->raster.get(TitleRasterState::blend2)
           <<','<<owned->raster.get(TitleRasterState::blend3)<<']'
           <<",\"color_mask\":"<<owned->raster.get(TitleRasterState::color_mask)
           <<",\"ndc_scale\":["<<CapturePoseFloats(owned->viewport.ndc_scale)<<']'
           <<",\"ndc_offset\":["<<CapturePoseFloats(owned->viewport.ndc_offset)<<']'
           <<",\"viewport\":["<<CapturePoseFloats(owned->viewport.viewport)<<']'
           <<",\"shader_pair_prepared\":"<<(owned->shaders?"true":"false")<<",\"shader_loads\":"<<shader_loads
           <<",\"texture_reads\":"<<texture_reads<<",\"texture_source_bytes\":"<<texture_bytes
           <<",\"texture_consumed_mask\":"<<texture_mask<<",\"texture_unavailable_mask\":"<<owned->unavailable_textures
           <<",\"depth_descriptor_reads\":"<<depth_descriptor_reads<<",\"texture_asset_mask\":"<<(owned->shaders?owned->shaders->asset_mask:0)
           <<",\"vertex_finalizations\":"<<owned->vertex_finalizations
           <<",\"vertex_producer_selections\":"<<owned->vertex_producer_selections
           <<",\"index_input_bindings\":"<<index_input_bindings
           <<",\"target_surface\":"<<(owned->packet && owned->packet->attachment_target?owned->packet->attachment_target->surface:0)
           <<",\"target_color\":"<<(owned->packet && owned->packet->attachment_target?owned->packet->attachment_target->color:0)
           <<",\"target_depth\":"<<(owned->packet && owned->packet->attachment_target?owned->packet->attachment_target->depth:0)
           <<",\"depth_resolve_order\":"<<(owned->packet?owned->packet->depth_resolve_order:0)
           <<",\"depth_resolve_call\":"<<(owned->packet && owned->packet->depth_resolve_order?owned->preceding_resolve->operation.call:0)
           <<",\"prepared_clear_order\":"<<(owned->packet?owned->packet->initial_clear_order:0)
           <<",\"prepared_clear_call\":"<<(owned->preceding_clear?owned->preceding_clear->clear.operation.call:0)
           <<",\"prepared_clear_no_ops\":"<<(owned->preceding_clear?owned->preceding_clear->no_ops.size():0)
           <<",\"packet_preparations\":"<<owned->packet_preparations
           <<",\"packet_prepared\":"<<(owned->packet?"true":"false")
           <<",\"packet_rejection\":"<<std::quoted(owned->packet_rejection)
           <<",\"packet_comparisons\":"<<packet_comparisons
           <<",\"no_op_reason\":"<<uint32_t(owned->no_op)<<",\"no_op_comparisons\":"<<no_op_comparisons
           <<",\"packet_bytes\":"<<(owned->packet?title_scene_packet_bytes(*owned->packet):0)
           <<",\"attribute_bindings\":"<<attribute_bindings
           <<",\"attribute_fields\":"<<(owned->attributes?owned->attributes->fields.size():0)
           <<",\"attribute_fingerprint\":"<<(owned->attributes?owned->attributes->fingerprint:0)
           <<",\"position_bindings\":"<<position_bindings
           <<",\"position_stride\":"<<(owned->positions?owned->positions->stride:0)
           <<",\"position_endian\":"<<(owned->positions?owned->positions->endian:0)
           <<",\"position_count\":"<<(owned->positions?owned->positions->values.size():0)
           <<",\"position_fingerprint\":"<<(owned->positions?owned->positions->fingerprint:0)
           <<",\"cpu_vertex_queries\":"<<cpu_vertex_queries<<",\"cpu_pixel_queries\":"<<cpu_pixel_queries
           <<",\"index_element\":"<<owned->index_element<<",\"index_endian\":"<<owned->index_endian
           <<",\"index_address\":"<<owned->indices.address<<",\"index_count\":"<<owned->index_count
           <<",\"index_primitive\":"<<owned->primitive
           <<",\"index_offset\":"<<owned->index_sequence->index_offset
           <<",\"index_min\":"<<owned->index_sequence->min_index<<",\"index_max\":"<<owned->index_sequence->max_index
#if defined(REX_NATIVE_GUEST_INDEX_STATE_VERSION) && REX_NATIVE_GUEST_INDEX_STATE_VERSION == 1
           <<",\"index_oracle\":["<<original.current_index_state.dma_base<<','<<original.current_index_state.dma_size
           <<','<<original.current_index_state.draw_initiator<<','<<original.current_index_state.reset_index<<']'
#endif
           <<",\"index_reset\":"<<owned->index_sequence->reset_register
           <<",\"index_raster_control\":"<<owned->index_sequence->raster_control
           <<",\"index_restart_count\":"<<owned->index_sequence->restart_count
           <<",\"index_triangles\":"<<owned->index_sequence->triangles.size()
           <<",\"index_triangle_fingerprint\":"<<owned->index_sequence->fingerprint
           <<",\"resource_metadata_values\":"<<resource_metadata_values
           <<",\"shader_texture_mask\":"<<textures.used_fetch_mask<<",\"vertex_resource_plan\":[";
        for(size_t i=0;i<owned->vertex_resources->vertices.size();++i) {
            const auto& resource=owned->vertex_resources->vertices[i];if(i)out<<',';
            out<<"{\"fetch\":"<<resource.fetch<<",\"stride_words\":"<<resource.stride_words<<'}';
        }
        out<<']'
           <<",\"vertex_source\":"<<(owned->shaders?owned->shaders->vertex.source_hash:0)
           <<",\"pixel_source\":"<<(owned->shaders?owned->shaders->pixel.source_hash:0)
           <<",\"null_pixel\":"<<(owned->pixel_code.empty()?"true":"false")
           <<",\"vertex_words\":"<<owned->vertex_code.size()<<",\"pixel_words\":"<<owned->pixel_code.size()
           <<",\"vertex_fingerprint\":"<<title_shader_word_fingerprint(owned->vertex_code)
           <<",\"pixel_fingerprint\":"<<title_shader_word_fingerprint(owned->pixel_code)
           <<",\"depth_export_independent\":"<<(owned->viewport.depth_export_independent?"true":"false")<<",\"failed\":"<<(failed?"true":"false")
           <<",\"packet_file_set_at_callback_return\":"<<(!frame_draws.empty() && frame_draws.back().order==order &&
                 !frame_draws.back().file.empty()?"true":"false")<<",\"textures\":[";
        bool comma=false;
        for(uint32_t slot=0;slot<14;++slot)if(texture_mask&(1u<<slot)) {
            const auto& t=*owned->textures[slot];if(comma)out<<',';comma=true;
            out<<"{\"fetch\":"<<slot<<",\"bytes\":"<<t.texture.bytes().size()<<",\"fingerprint\":"<<t.fingerprint<<'}';
        }
        out<<"],\"shader_control_words\":[";
        for(uint32_t i=0;i<TitleShaderConstants::control_count;++i) {
            if(i)out<<',';out<<owned->shader_state.constants.control(i);
        }
        out<<"]}\n";
        out.close();if(!out)throw Error(ErrorCode::submit,"Scene input join receipt write");
    } catch(const std::exception& e) {REXLOG_WARN("native scene inputs: receipt rejected {}",e.what());}
}
bool ReadSceneGeometry(void* physical,uint32_t address,void* output,size_t bytes) {
    auto* scope=active_scene_inputs;
    if(!scope)return Read(physical,address,output,bytes);
    const auto& input=*scope->owned;
    for(const auto* range:{&input.indices,&input.vertices[0],&input.vertices[1]})
        if(range->address==address && range->bytes.size()==bytes) {
            std::memcpy(output,range->bytes.data(),bytes);++scope->geometry_reads;return true;
        }
    scope->failed=true;throw Error(ErrorCode::invalid_input,"Scene geometry read outside owned ranges");
}
// Scene adapters receive a fresh CPU projection. SDK-only usage masks, host
// primitive/conversion metadata and parser conditionality are not projected.
// The untouched frame census and scope admission keep their original oracle.
bool ReadSceneVertexState(void* command,const uint32_t* indices,uint32_t count,rex::graphics::NativeGuestVertexState* result) {
    auto* scope=active_scene_inputs;
    if(!scope || command!=scope->original.command_context || !result)return false;
    try {
        if(count>8 || (count && !indices))throw Error(ErrorCode::invalid_input,"Scene vertex query shape");
        rex::graphics::NativeGuestVertexState next{};
        uint64_t projected=0;
        ApplySceneRaster(scope->owned->raster,next,projected,false);
        ApplySceneViewport(scope->owned->viewport,next,projected,false);
        next.render_target_path=0;next.resolution_scale[0]=next.resolution_scale[1]=1;next.half_pixel_offset=true;
        const auto& geometry=scope->geometry;
        next.vertex_fetch_count=next.captured_vertex_fetch_count=geometry.vertex_binding_count;
        for(uint32_t i=0;i<geometry.vertex_binding_count;++i) {
            const auto fetch=geometry.vertex_fetch_constants[i];
            next.vertex_fetch_indices[i]=fetch;
            std::copy_n(scope->owned->fetch_words.begin()+fetch*2,2,next.vertex_fetch_words[i]);
        }
        next.constant_count=count;
        for(uint32_t i=0;i<count;++i) {
            next.constant_indices[i]=indices[i];
            const auto bits=scope->owned->shader_state.constants.vertex(indices[i]);
            std::copy(bits.begin(),bits.end(),next.constant_bits[i]);
        }
        // The SDK never receives the address of the CPU result. Its state is
        // evidence only, and no oracle field is copied into the projection.
        rex::graphics::NativeGuestVertexState oracle{};
        if(!scope->original.read_current_vertex_state(command,indices,count,&oracle) || oracle.constant_count!=count)
            throw Error(ErrorCode::invalid_input,"Scene GPU vertex constant query");
        ApplySceneRaster(scope->owned->raster,oracle,scope->raster_words);
        ApplySceneViewport(scope->owned->viewport,oracle,scope->viewport_values);
        if(oracle.vertex_fetch_count!=next.vertex_fetch_count || oracle.captured_vertex_fetch_count!=next.captured_vertex_fetch_count)
            throw Error(ErrorCode::invalid_input,"Scene CPU vertex resource state count mismatch");
        scope->resource_metadata_values+=2;
        for(uint32_t i=0;i<geometry.vertex_binding_count;++i) {
            if(oracle.vertex_fetch_indices[i]!=next.vertex_fetch_indices[i] ||
               !std::equal(next.vertex_fetch_words[i],next.vertex_fetch_words[i]+2,oracle.vertex_fetch_words[i]))
                throw Error(ErrorCode::invalid_input,"Scene CPU vertex resource state mismatch");
            scope->resource_metadata_values+=3;
        }
        for(uint32_t i=0;i<count;++i) {
            if(oracle.constant_indices[i]!=next.constant_indices[i] ||
               !std::equal(next.constant_bits[i],next.constant_bits[i]+4,oracle.constant_bits[i]))
                throw Error(ErrorCode::invalid_input,"Scene CPU/GPU vertex constant mismatch");
            ++scope->constant_vectors;
        }
        *result=next;++scope->cpu_vertex_queries;return true;
    } catch(const std::exception& e) {scope->failed=true;REXLOG_WARN("native scene inputs: vertex constants rejected token={} {}",scope->token,e.what());*result={};return false;}
}
bool ReadScenePixelConstants(void* command,const uint32_t* indices,uint32_t count,rex::graphics::NativeGuestShaderConstants* result) {
    auto* scope=active_scene_inputs;
    if(!scope || command!=scope->original.command_context || !result)return false;
    try {
        if(count>8 || (count && !indices))throw Error(ErrorCode::invalid_input,"Scene pixel query shape");
        rex::graphics::NativeGuestShaderConstants next{};next.constant_count=count;
        for(uint32_t i=0;i<count;++i) {
            next.constant_indices[i]=indices[i];
            const auto bits=scope->owned->shader_state.constants.pixel(indices[i]);
            std::copy(bits.begin(),bits.end(),next.constant_bits[i]);
        }
        rex::graphics::NativeGuestShaderConstants oracle{};
        if(!scope->original.read_current_pixel_constants || !scope->original.read_current_pixel_constants(command,indices,count,&oracle) || oracle.constant_count!=count)
            throw Error(ErrorCode::invalid_input,"Scene GPU pixel constant query");
        for(uint32_t i=0;i<count;++i) {
            if(oracle.constant_indices[i]!=next.constant_indices[i] ||
               !std::equal(next.constant_bits[i],next.constant_bits[i]+4,oracle.constant_bits[i]))
                throw Error(ErrorCode::invalid_input,"Scene CPU/GPU pixel constant mismatch");
            ++scope->constant_vectors;
        }
        *result=next;++scope->cpu_pixel_queries;return true;
    } catch(const std::exception& e) {scope->failed=true;REXLOG_WARN("native scene inputs: pixel constants rejected token={} {}",scope->token,e.what());*result={};return false;}
}
void ReportSceneInputs() {
    if(!REXCVAR_GET(native_title_scene_inputs))return;
    std::lock_guard lock(mutex);
    WriteSceneInputCounters(std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path()/"scene-input-summary.json");
    // The coordinator can stop before the next unrequested frame is consumed.
    scene_inputs_pending.clear();scene_input_bytes=scene_packet_bytes=0;
}
}
void ObserveDirty(uint32_t device,uint64_t dirty,uint32_t destination,uint32_t bank) noexcept {
    if(!REXCVAR_GET(native_title_constant_order)) return;
    std::lock_guard lock(mutex);
    auto* entry=Admit(device);if(!entry) return;
    auto& state=entry->state;
    auto& failed=entry->failed;auto& updates=entry->updates;
    try {
        if(destination!=16384 && destination!=17408) throw Error(ErrorCode::unsupported,"unknown bank destination");
        const bool pixel=destination==17408;
        if(uint64_t(device)+(pixel?5888:1792)!=bank) throw Error(ErrorCode::unsupported,"unexpected CPU bank");
        state.load_dirty_bank(pixel,dirty,bank,Read,nullptr);++updates;
    } catch(const std::exception& e) {failed=true;state.reset();REXLOG_WARN("native constant order: dirty rejected {}",e.what());}
}
void ObserveDefaults(uint32_t device,uint32_t metadata,uint32_t source) noexcept {
    if(!REXCVAR_GET(native_title_constant_order)) return;
    std::lock_guard lock(mutex);
    auto* entry=Admit(device);if(!entry) return;
    auto& state=entry->state;
    auto& failed=entry->failed;auto& updates=entry->updates;
    try {
        const uint32_t relative=Word(uint64_t(metadata)+20);
        if(!relative) return;
        const uint64_t block=uint64_t(metadata)+relative;
        const uint32_t size=Word(block+24);
        if(size>65536 || block+32+size>0x100000000ull) throw Error(ErrorCode::invalid_input,"default bounds");
        std::vector<uint8_t> records(size);
        if(size && !Read(nullptr,uint32_t(block+32),records.data(),size)) throw Error(ErrorCode::invalid_input,"default records read");
        state.load_defaults(records,source,Read,reinterpret_cast<void*>(1));++updates;
    } catch(const std::exception& e) {failed=true;state.reset();REXLOG_WARN("native constant order: defaults rejected {}",e.what());}
}
void ObserveRaster(uint32_t device,uint64_t dirty,uint32_t destination,uint32_t source) noexcept {
    if(!REXCVAR_GET(native_title_constant_order)) return;
    std::lock_guard lock(mutex);
    auto* entry=Admit(device);if(!entry) return;
    auto& raster=entry->raster;auto& failed=entry->failed;
    try {
        raster.emit(destination,dirty,source,Read,nullptr);
        entry->state.emit_control(destination,dirty,source,Read,nullptr);
    }
    catch(const std::exception& e) {failed=true;raster.reset();entry->state.reset();REXLOG_WARN("native raster/control order: rejected {}",e.what());}
}
uint32_t WindowMode(uint32_t device) noexcept {
    uint8_t flags=0;
    if(!REXCVAR_GET(native_title_constant_order) || uint64_t(device)+10808>UINT32_MAX ||
       !Read(nullptr,device+10808,&flags,1)) return UINT32_MAX;
    return flags;
}
void ObserveWindow(uint32_t device,std::array<uint32_t,4> bounds,uint32_t before) noexcept {
    if(!REXCVAR_GET(native_title_constant_order)) return;
    std::lock_guard lock(mutex);
    auto* entry=Admit(device);if(!entry) return;
    const auto after=WindowMode(device);
    entry->raster.window(bounds,before==after && before!=UINT32_MAX && !(before&0x30));
}
uint64_t BeginGamma(uint32_t device) noexcept {
    if(!REXCVAR_GET(native_title_constant_order) || !device) return 0;
    std::lock_guard lock(mutex);
    try {
        if(!device_gamma.contains(device) && device_gamma.size()>=16)
            throw Error(ErrorCode::backpressure,"Title gamma device budget");
        return device_gamma[device].begin();
    } catch(const std::exception& e) {REXLOG_WARN("native title gamma: rejected {}",e.what());}
    return 0;
}
void FinishGamma(uint32_t device,uint64_t token,std::optional<TitleGammaRamp> ramp) noexcept {
    if(!token)return;
    std::lock_guard lock(mutex);
    try {
        auto& state=device_gamma.at(device);state.complete(token,std::move(ramp));
        REXLOG_INFO("native title gamma: completed device={:08X} update={} owned={} source=cpu_table",
            device,token,state.snapshot().has_value());
    } catch(const std::exception& e) {REXLOG_WARN("native title gamma: rejected {}",e.what());}
}
static const std::optional<TitleGammaRamp>& GammaSnapshot(uint32_t device) {
    static const std::optional<TitleGammaRamp> unknown;
    const auto found=device_gamma.find(device);
    return found==device_gamma.end()?unknown:found->second.snapshot();
}
static DrawPacket AssembleNativeTitleUi(uint32_t device,const PendingTitleUiDraw& pending,
    const TitleShaderConstants& constants,const TitleRasterState& raster,
    const std::optional<std::array<uint32_t,256>>& gamma,
    std::array<std::array<uint32_t,6>,2>& fetches) {
    if(pending.vertex_shader!=Word(uint64_t(device)+12420) || pending.pixel_shader!=Word(uint64_t(device)+12416))
        throw Error(ErrorCode::invalid_input,"Shader selection changed during native UI preparation");
    if(!gamma)throw Error(ErrorCode::unsupported,"Title UI has no owned table gamma");
    DrawPacket packet;bind_title_raster(packet,raster);bind_ui_constants(packet,constants);
    packet.gamma_ramp_256=*gamma;
    auto geometry=pending.geometry;bind_ui_geometry(packet,std::move(geometry));
    if(packet.stride==36){packet.pixel_constants.resize(256);packet.pixel_constants[255]=constants.pixel(255);}
    for(unsigned stage=0;stage<(packet.stride==36?2u:1u);++stage) {
        auto& fetch=fetches[stage];
        for(size_t i=0;i<fetch.size();++i)fetch[i]=Word(uint64_t(device)+1024+stage*24+i*4);
        auto texture=copy_title_texture(fetch,Read,reinterpret_cast<void*>(1));
        for(size_t i=0;i<fetch.size();++i)if(fetch[i]!=Word(uint64_t(device)+1024+stage*24+i*4))
            throw Error(ErrorCode::invalid_input,"Texture descriptor changed during native UI preparation");
        packet.textures.push_back(std::move(texture));
    }
    bind_title_ui_shaders(packet,pending.vertex_shader,pending.pixel_shader,Read,
        [](void*,uint32_t address,void* out,size_t size){return Read(reinterpret_cast<void*>(1),address,out,size);},
        nullptr,REXCVAR_GET(native_title_shader_directory));
    validate_packet(packet,false);return packet;
}
static void VerifyTitleFrame(uint32_t device,const TitleFrameIdentity& owned) {
    if(owned!=copy_title_frame_identity(device,Read,nullptr))
        throw Error(ErrorCode::invalid_input,"Title present interval changed during UI preparation");
}
static void JoinTitleFrame(const TitleFrameIdentity& owned,uint64_t frame,uint64_t order,uint64_t generation) {
    // Called under mutex after the allocation and inputs have matched. Keep
    // CPU ownership separate from the GPU label assigned to the wire packet.
    if(!title_frame_join.admit(owned,frame))
        throw Error(ErrorCode::invalid_input,"Title UI CPU/GPU frame identity conflict");
    if(REXCVAR_GET(native_title_live_full_pass))FrameBoundary([&](auto& join){if(CpuFrameRequested(frame)){join.bind(frame,owned);++title_close_sites.bind_ok;}});
    if(!CompactNativeMeasurementDiagnostics())REXLOG_INFO("native title frame: verified frame={} order={} generation={} device={:08X} present_count={} source=cpu_interval",
        frame,order,generation,owned.device,owned.present_count);
}
std::optional<TitleFrameIdentity> BeginTitlePresent(uint32_t device,uint32_t caller) noexcept {
    if(!NativeTitleLiveEnabled() || !REXCVAR_GET(native_title_live_full_pass) || live_finished)return {};
    try {
        const auto key=copy_title_frame_identity(device,Read,nullptr);
        const bool requested=FrameBoundary([&](auto& join){if(!CpuFrameRequested(key))return false;join.begin(key,caller);return true;});
        if(requested)return key;
        return {};
    } catch(const std::exception& e) {RecordMarkedSceneFailure("present_begin",e);
        REXLOG_WARN("native title present: begin rejected {}",e.what());return {};}
}
void EndTitlePresent(TitleFrameIdentity key) noexcept {
    try {
        const auto after=copy_title_frame_identity(key.device,Read,nullptr);
        ++title_close_sites.return_calls;
        const auto close=FrameBoundary([&](auto& join)->std::optional<TitleFrameClose> {
            if(!CpuFrameRequested(key))return {};return join.returned(key,after.present_count);});
        if(close){++title_close_sites.return_close;} else {++title_close_sites.return_empty;}
        if(close && !live_finished){++title_close_sites.publish_calls;PublishFrameClose(*close);++title_close_sites.publish_ok;}
    } catch(const std::exception& e) {RecordMarkedSceneFailure("present_return",e);
        REXLOG_WARN("native title present: return rejected {}",e.what());}
}
std::optional<PendingTitlePostfxDraw> BeginNativePostfxDraw(uint32_t device,const UiSubmitRequest& request) noexcept {
    if(!REXCVAR_GET(native_title_postfx_inputs) || !NativeTitleLiveEnabled() || live_finished ||
       request.topology!=8 || request.vertex_count!=3 || request.stride!=24)return {};
    const uint64_t minimum=EffectiveMinimumSceneFrame();
    if(live_gpu_frame.load(std::memory_order_acquire)<(minimum>2?minimum-2:minimum))return {};
    try {
        PendingTitlePostfxDraw next;next.frame=copy_title_frame_identity(device,Read,nullptr);
        if(!request.vertices || !Read(nullptr,request.vertices,next.vertices.data(),next.vertices.size()))
            throw Error(ErrorCode::invalid_input,"CPU postfx submit geometry unavailable");
        return next;
    } catch(const std::exception& e){std::lock_guard lock(emission_mutex);ReportEmissionFailure(e);return {};}
}
void PrepareCpuPostfx(uint32_t device,PendingTitlePostfxDraw& pending) noexcept {
    try {
        std::lock_guard lock(mutex);auto* state=Admit(device);
        if(!state || pending.frame.device!=device)throw Error(ErrorCode::invalid_input,"CPU postfx state unavailable");
        pending.inputs=copy_title_postfx_inputs(pending.frame,pending.vertices,state->state,state->raster,Read,
            [](void*,uint32_t address,void* out,size_t size){return Read(reinterpret_cast<void*>(1),address,out,size);},nullptr);
        postfx_resolve_history.prepare(*pending.inputs);
    } catch(const std::exception& e){std::lock_guard lock(emission_mutex);ReportEmissionFailure(e);}
}
void PublishCpuPostfx(PendingTitlePostfxDraw& pending,const std::optional<TitleOperationIdentity>& operation,uint32_t allocation) noexcept {
    if(!allocation || live_finished)return;
    try {
        if(!operation || operation->frame!=pending.frame || !pending.inputs)
            throw Error(ErrorCode::invalid_input,"CPU postfx preparation/allocation unavailable");
        OwnedPostfxInputs owned;owned.inputs=std::move(*pending.inputs);owned.inputs.operation=*operation;
        try {
            const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_renderer)).parent_path();
            static const TitleSceneShaderLibrary shaders(root/"postfx-sources",REXCVAR_GET(native_title_shader_directory),
                title_postfx_shader_recipes(),root);
            owned.prepared=prepare_title_postfx_packet(owned.inputs,shaders);
        } catch(const std::exception& e) {owned.rejection=e.what();}
        const auto bytes=owned.byte_size();
        std::lock_guard lock(mutex);
        if(postfx_inputs_pending.size()>=256 || postfx_input_bytes>16*1024*1024 ||
           bytes>16*1024*1024-postfx_input_bytes || postfx_inputs_pending.contains(operation->call))
            throw Error(ErrorCode::backpressure,"CPU postfx pending input budget/duplicate");
        postfx_resolve_history.record_postfx(owned.inputs);
        WriteCpuPostfx("cpu-postfx-inputs.jsonl",owned.inputs,0);
        WriteCpuPostfxPacket(owned.inputs,owned.prepared?&*owned.prepared:nullptr,"allocated",0,owned.rejection);
        if(CpuFrameAssemblyEnabled())StageCpuFramePacket(*operation,TitleCpuPacketRole::postfx,
            owned.prepared?std::make_shared<const DrawPacket>(owned.prepared->packet):nullptr,
            TitleSceneNoOpReason::none,owned.rejection);
        postfx_inputs_pending.emplace(operation->call,std::move(owned));postfx_input_bytes+=bytes;
    } catch(const std::exception& e){std::lock_guard lock(emission_mutex);ReportEmissionFailure(e);}
}
std::optional<PendingTitleUiDraw> BeginNativeTitleDraw(uint32_t device,const UiSubmitRequest& request) noexcept {
    if(!REXCVAR_GET(native_title_constant_order) ||
       (request.caller_lr!=0x8234fd14 && request.caller_lr!=0x82372fe4 && request.caller_lr!=0x82371868)) return {};
    if(live_finished) return {};
    if(NativeTitleLiveEnabled()) {
        if(REXCVAR_GET(native_title_live_full_pass)) {
            const auto minimum_frame=EffectiveMinimumSceneFrame();
            if(minimum_frame && live_gpu_frame.load(std::memory_order_acquire)<minimum_frame) return {};
            if(request.stride==36) live_started=true;
            if(!live_started && !REXCVAR_GET(native_title_live_from_clear)) return {};
        } else if(request.vertex_count!=4 || request.stride!=(REXCVAR_GET(native_title_live_dual)?36u:28u)) return {};
    }
    std::lock_guard lock(mutex);
    auto* entry=Admit(device);if(!entry) return {};
    const unsigned family=request.stride==36?1:0;
    if(entry->attempts[family]>=(NativeTitleLiveEnabled()?4096u:4u)) return {};
    ++entry->attempts[family];
    try {
        PendingTitleUiDraw pending;
        pending.title_frame=copy_title_frame_identity(device,Read,nullptr);
        pending.vertex_shader=Word(uint64_t(device)+12420);pending.pixel_shader=Word(uint64_t(device)+12416);
        pending.geometry=copy_title_ui_geometry(request,Read,nullptr);
        pending.pre_submit_requested=true;
        try {
        const auto state=prepare_title_ui_state(device,request.stride,entry->state,entry->raster,Read,
            [](void*,uint32_t address,void* out,size_t size){return Read(reinterpret_cast<void*>(1),address,out,size);},nullptr);
        pending.packet=AssembleNativeTitleUi(device,pending,state.constants,state.raster,GammaSnapshot(device),pending.fetch);
        VerifyTitleFrame(device,pending.title_frame);
        } catch(const std::exception& e) {
            pending.packet.reset();
            // Keep the allocation scope so a rejected title packet leaves a
            // FIFO rejection record instead of becoming a GPU-capture fallback.
            REXLOG_WARN("native title draw: pre-submit rejected {}",e.what());
        }
        return pending;
    } catch(const std::exception& e) {REXLOG_WARN("native title draw: begin rejected {}",e.what());return {};}
}
void PrepareNativeTitleDraw(uint32_t device,PendingTitleUiDraw& owned) noexcept {
    if(!REXCVAR_GET(native_title_constant_order)) return;
    std::lock_guard lock(mutex);
    auto* entry=Admit(device);
    if(!entry || entry->reports>=(NativeTitleLiveEnabled()?8192u:8u)) {owned.packet.reset();return;}
    ++entry->reports;
    try {
        VerifyTitleFrame(device,owned.title_frame);
        std::array<std::array<uint32_t,6>,2> observed_fetch{};
        const auto observed=AssembleNativeTitleUi(device,owned,entry->state,entry->raster,GammaSnapshot(device),observed_fetch);
        VerifyTitleFrame(device,owned.title_frame);
        if(!owned.pre_submit_requested) {
            // Indexed submissions enter after their own state preparation.
            // Preserve that producer and keep its provenance distinct.
            owned.packet=observed;owned.fetch=observed_fetch;return;
        }
        if(!owned.packet)throw Error(ErrorCode::invalid_input,"Native UI has no pre-submit inputs");
        if(observed_fetch!=owned.fetch || !same_draw_packet(*owned.packet,observed))
            throw Error(ErrorCode::invalid_input,"Pre-submit UI inputs differ from the retail state flush");
        owned.pre_submit_verified=true;
        if(!CompactNativeMeasurementDiagnostics())REXLOG_INFO("native title draw: verified source=pre_submit state_oracle=pre_allocation stride={} vertices={} indices={} textures={}",
            owned.packet->stride,owned.packet->vertices.size()/owned.packet->stride,
            owned.packet->indices.size(),owned.packet->textures.size());
    } catch(const std::exception& e) {
        owned.packet.reset();
        REXLOG_WARN("native constant order: unavailable {}",e.what());
    }
}
void FinishNativeTitleDraw(const PendingTitleUiDraw& pending) noexcept {
    if(!NativeTitleLiveEnabled()) REXLOG_INFO("native title draw: completed allocation_seen={} allocation_succeeded={} packet_owned={} packet_transferred={} original_suppressed=false",
        pending.allocation_seen,pending.allocation_succeeded,pending.packet.has_value(),pending.packet_transferred);
}
bool NativeTitleLiveEnabled() noexcept {return !REXCVAR_GET(native_title_live_directory).empty();}
bool NativeTakeoverAllows(bool clear,bool owned_draw,uint64_t order) noexcept {
    if(CpuFrameAssemblyEnabled())
        return frame_takeover.allows_cpu(clear,owned_draw,order,gpu_order,current_draw_packet_owned);
    return frame_takeover.allows_marker(gpu_frame,order,clear,owned_draw);
}
bool NativeFullFrameTakeoverCandidate(const rex::graphics::NativeGuestOutputProbeContext& context,uint64_t order) noexcept {
    if(context.current_primitive_type==6 && context.current_indexed) {
        const bool plain_depth=context.current_vertex_ucode_hash==0x4A38EF3E53965DEAull &&
            context.current_geometry.vertex_binding_count==1 && !context.current_textures.used_fetch_mask;
        const bool plain_depth_42fb=context.current_vertex_ucode_hash==0x42FB43A9CF72C756ull &&
            (context.current_pixel_ucode_hash==0 || context.current_pixel_ucode_hash==0xA182991C9EEE2B83ull) &&
            context.current_geometry.vertex_binding_count==1 && !context.current_textures.used_fetch_mask;
        const bool textured_depth=(context.current_vertex_ucode_hash==0xA302D8E66E30062Cull ||
            context.current_vertex_ucode_hash==0x7AA3E7438F0570A9ull ||
            context.current_vertex_ucode_hash==0x96F25390C28C87E3ull) &&
            (context.current_pixel_ucode_hash==0xA182991C9EEE2B83ull ||
             context.current_pixel_ucode_hash==0x93AA152E704C802Aull) &&
            context.current_geometry.vertex_binding_count==2 && context.current_textures.used_fetch_mask==1;
        if(plain_depth || plain_depth_42fb || textured_depth) return true;
        if(context.current_vertex_ucode_hash==0xD29F793A3627368Full &&
           context.current_pixel_ucode_hash==0x12F19B8755C3166Eull && context.current_geometry.vertex_binding_count==1) return true;
        if(context.current_vertex_ucode_hash==0xDE49B6743186CEB8ull &&
           context.current_pixel_ucode_hash==0x15941A9C1062510Full && context.current_geometry.vertex_binding_count==1 &&
           context.current_textures.used_fetch_mask==1) return true;
        const bool opaque=context.current_vertex_ucode_hash==0xA6C61FE21ED264EEull && context.current_pixel_ucode_hash==0x737360EDE3DFF6C4ull;
        const bool blended=context.current_vertex_ucode_hash==0x0A56446023493031ull && context.current_pixel_ucode_hash==0x83EDDE918C18FD73ull;
        const bool four_uv=context.current_vertex_ucode_hash==0x71C205B096F13FA5ull && context.current_pixel_ucode_hash==0xADEE3761092EE0BBull;
        const bool five_uv=context.current_vertex_ucode_hash==0x1A1DAC5EAE5A0774ull && context.current_pixel_ucode_hash==0x66CEEE9EC0308680ull;
        const bool steady=context.current_vertex_ucode_hash==0xA302D8E66E30062Cull && context.current_pixel_ucode_hash==0xB866EEB4542EC5FCull;
        const bool steady_alt=context.current_vertex_ucode_hash==0x7AA3E7438F0570A9ull && context.current_pixel_ucode_hash==0x2F3A906149E98635ull;
        const bool steady_four_uv=context.current_vertex_ucode_hash==0x7E9C57C0BC4E0556ull && context.current_pixel_ucode_hash==0xA4EEA080BDF23326ull;
        const bool steady_five_uv=context.current_vertex_ucode_hash==0x96F25390C28C87E3ull && context.current_pixel_ucode_hash==0x575A9FD6956A075Dull;
        const bool compact_lit=context.current_vertex_ucode_hash==0x1A807CB5CAF9350Eull && context.current_pixel_ucode_hash==0xB6CE960981B58CC2ull;
        const bool simple_lit=context.current_vertex_ucode_hash==0x7AA3E7438F0570A9ull &&
            (context.current_pixel_ucode_hash==0xC7D3012D35182136ull || context.current_pixel_ucode_hash==0xDB8B041AD72C44A9ull);
        const bool reflective=context.current_vertex_ucode_hash==0xBAB3EAA3371DBD7Bull && context.current_pixel_ucode_hash==0xA2300AF1AA66DC54ull;
        const bool cinematic=context.current_vertex_ucode_hash==0x1CBFF704987E8BC9ull && context.current_pixel_ucode_hash==0xFBB69C4CC944E9F2ull;
        const bool late_material=context.current_vertex_ucode_hash==0x163FF9EE2835ADADull && context.current_pixel_ucode_hash==0x61C1D654D2652D28ull;
        const bool late_environment=context.current_vertex_ucode_hash==0x0C9C861F0B07F49Bull && context.current_pixel_ucode_hash==0x31D59E40C95A7A55ull;
        const bool six_layer_environment=context.current_vertex_ucode_hash==0x0C9C861F0B07F49Bull && context.current_pixel_ucode_hash==0xDD13F86BD7D13E4Cull;
        const bool cube_wide_material=context.current_vertex_ucode_hash==0xE12F4482848FA2F0ull &&
            context.current_pixel_ucode_hash==0x4485E858BBC173A8ull;
        const bool dual_highlight_material=context.current_vertex_ucode_hash==0xEF0E19B166E9EA75ull &&
            context.current_pixel_ucode_hash==0xD58BE2A06833FAE1ull;
        const bool four_texture_sh_material=context.current_vertex_ucode_hash==0x117ED964325D72C4ull &&
            context.current_pixel_ucode_hash==0x227EEA26D1AC808Dull;
        const bool dual_highlight_wide_material=context.current_vertex_ucode_hash==0xA67094102B3B810Aull &&
            context.current_pixel_ucode_hash==0x9F781E6360A65514ull;
        const bool six_texture_vertex_lit=context.current_vertex_ucode_hash==0x65D8783091AD4366ull &&
            context.current_pixel_ucode_hash==0x0AF2B9D7B734C549ull;
        const bool eight_texture_wide_material=context.current_vertex_ucode_hash==0x1B0C072A3A86CE60ull &&
            context.current_pixel_ucode_hash==0xBAD1922EB0997980ull;
        const bool late_gameplay_lit=context.current_vertex_ucode_hash==0xF660E2C6F8C25B8Cull &&
            context.current_pixel_ucode_hash==0x633E98AB4B7DC314ull;
        const bool shadow_composite=context.current_vertex_ucode_hash==0x12BC3257E2AF3736ull && context.current_pixel_ucode_hash==0x326FD5E95C5B994Dull;
        const bool steady_family=steady || steady_alt || steady_four_uv || steady_five_uv;
        const uint32_t material_mask=reflective?0x201F:cinematic?0x200F:simple_lit?(context.current_pixel_ucode_hash==0xC7D3012D35182136ull?0x2001:0x2000):compact_lit?0x7:steady_family?(steady_five_uv?0x201F:(steady_four_uv?0x200F:0x2007)):
            (five_uv?0xE01F:(four_uv?0xE00F:0xE007));
        if(material_capture_frame==context.current_frame &&
           (opaque || blended || four_uv || five_uv || steady_family || compact_lit || simple_lit || reflective || cinematic) &&
           context.current_geometry.vertex_binding_count==2 && context.current_textures.used_fetch_mask==material_mask) return true;
        if(material_capture_frame==context.current_frame && late_material && context.current_geometry.vertex_binding_count==1 &&
           context.current_textures.used_fetch_mask==127) return true;
        if(material_capture_frame==context.current_frame && context.current_geometry.vertex_binding_count==1 &&
           context.current_textures.used_fetch_mask==7 &&
           ((context.current_vertex_ucode_hash==0x117ED964325D72C4ull &&
             context.current_pixel_ucode_hash==0xB6CC68F1C11CCFBEull) ||
            (context.current_vertex_ucode_hash==0x0C9C861F0B07F49Bull &&
             context.current_pixel_ucode_hash==0x2E359DDF8C8FB2F0ull))) return true;
        if(material_capture_frame==context.current_frame &&
           context.current_vertex_ucode_hash==0x96B14AFDAFF78D48ull &&
           context.current_pixel_ucode_hash==0x47A1169829F2BB5Aull &&
           context.current_geometry.vertex_binding_count==1 &&
           context.current_geometry.vertex_fetch_constants[0]==95 &&
           context.current_textures.used_fetch_mask==0xC007u) return true;
        if(material_capture_frame==context.current_frame &&
           context.current_vertex_ucode_hash==0xF32F76C4903921CAull &&
           context.current_pixel_ucode_hash==0xC9661314B76C117Bull &&
           context.current_geometry.vertex_binding_count==1 &&
           context.current_geometry.vertex_fetch_constants[0]==95 &&
           context.current_textures.used_fetch_mask==0xC01Fu) return true;
        if(material_capture_frame==context.current_frame &&
           context.current_vertex_ucode_hash==0x835D5FD9597702F5ull &&
           context.current_pixel_ucode_hash==0xD5C9F298D804D1DAull &&
           context.current_geometry.vertex_binding_count==1 &&
           context.current_geometry.vertex_fetch_constants[0]==95 &&
           context.current_textures.used_fetch_mask==0xC00Fu) return true;
        if(material_capture_frame==context.current_frame &&
           context.current_vertex_ucode_hash==0xD8A7C6C9422B5728ull &&
           context.current_pixel_ucode_hash==0xD9F534C4C36B03E2ull &&
           context.current_geometry.vertex_binding_count==1 &&
           context.current_geometry.vertex_fetch_constants[0]==95 &&
           context.current_textures.used_fetch_mask==0xC1FFu) return true;
        if(material_capture_frame==context.current_frame &&
           context.current_vertex_ucode_hash==0x59529EEA22EB82BEull &&
           context.current_pixel_ucode_hash==0xCA585AB18310A237ull &&
           context.current_geometry.vertex_binding_count==1 &&
           context.current_geometry.vertex_fetch_constants[0]==95 &&
           context.current_textures.used_fetch_mask==0xC7FFu) return true;
        if(material_capture_frame==context.current_frame &&
           context.current_vertex_ucode_hash==0x24A752FF1236C93Eull &&
           context.current_pixel_ucode_hash==0x318B598C9CCBAA80ull &&
           context.current_geometry.vertex_binding_count==1 &&
           context.current_geometry.vertex_fetch_constants[0]==95 &&
           context.current_textures.used_fetch_mask==0x07FFu) return true;
        if(material_capture_frame==context.current_frame &&
           context.current_vertex_ucode_hash==0x24A752FF1236C93Eull &&
           context.current_pixel_ucode_hash==0xEFA6F49617EB0165ull &&
           context.current_geometry.vertex_binding_count==1 &&
           context.current_geometry.vertex_fetch_constants[0]==95 &&
           context.current_textures.used_fetch_mask==0x007Fu) return true;
        if(material_capture_frame==context.current_frame && (late_environment || late_gameplay_lit) && context.current_geometry.vertex_binding_count==1 &&
           context.current_textures.used_fetch_mask==15) return true;
        if(material_capture_frame==context.current_frame && six_layer_environment && context.current_geometry.vertex_binding_count==1 &&
           context.current_textures.used_fetch_mask==63) return true;
        if(material_capture_frame==context.current_frame && cube_wide_material && context.current_geometry.vertex_binding_count==1 &&
           context.current_textures.used_fetch_mask==0x01ffu) return true;
        if(material_capture_frame==context.current_frame && dual_highlight_material && context.current_geometry.vertex_binding_count==1 &&
           context.current_textures.used_fetch_mask==0x000fu) return true;
        if(material_capture_frame==context.current_frame && four_texture_sh_material && context.current_geometry.vertex_binding_count==1 &&
           context.current_textures.used_fetch_mask==0x000fu) return true;
        if(material_capture_frame==context.current_frame && dual_highlight_wide_material && context.current_geometry.vertex_binding_count==1 &&
           context.current_textures.used_fetch_mask==0x01ffu) return true;
        if(material_capture_frame==context.current_frame && six_texture_vertex_lit && context.current_geometry.vertex_binding_count==1 &&
           context.current_textures.used_fetch_mask==0x003fu) return true;
        if(material_capture_frame==context.current_frame && eight_texture_wide_material && context.current_geometry.vertex_binding_count==1 &&
           context.current_textures.used_fetch_mask==0x00ffu) return true;
        if(material_capture_frame==context.current_frame && shadow_composite && context.current_geometry.vertex_binding_count==1 &&
           context.current_textures.used_fetch_mask==49152) return true;
        if(context.current_vertex_ucode_hash==0xD29F793A3627368Full &&
           context.current_pixel_ucode_hash==0x871053C761F556B8ull && context.current_geometry.vertex_binding_count==1 &&
           context.current_textures.used_fetch_mask==1) return true;
        if((context.current_vertex_ucode_hash==0xBAFD836703B3EE5Aull ||
            context.current_vertex_ucode_hash==0x59F026591AE87B4Bull) &&
           context.current_pixel_ucode_hash==0xB1D8A40AFFC1CE16ull && context.current_geometry.vertex_binding_count==1 &&
           context.current_textures.used_fetch_mask==3) return true;
    }
    const bool implemented_postfx=context.current_pixel_ucode_hash==0xFE4C9B95A407AD0Aull ||
        context.current_pixel_ucode_hash==0x6EA4B85B45D0E13Cull || context.current_pixel_ucode_hash==0x56C9906C9805B191ull ||
        context.current_pixel_ucode_hash==0x9214AF3A8F5F1948ull || context.current_pixel_ucode_hash==0xB483156AEF85FDEAull ||
        context.current_pixel_ucode_hash==0x1044AFD5C9BF3823ull || context.current_pixel_ucode_hash==0x1B890C65197D3C74ull ||
        context.current_pixel_ucode_hash==0x946979CF1B08E7E3ull ||
        context.current_pixel_ucode_hash==0x1A446F06C114E88Cull;
    return implemented_postfx && context.current_primitive_type==8 && !context.current_indexed &&
        context.current_index_count==3 && context.current_vertex_ucode_hash==0x11215C54F02E6FF6ull &&
        context.current_geometry.vertex_binding_count==1 && context.current_geometry.vertex_fetch_constants[0]==95 &&
        context.current_geometry.vertex_size_bytes[0]==72 &&
        (context.current_textures.used_fetch_mask==1 || context.current_textures.used_fetch_mask==3);
}
void RecordSuppression(const char* kind,uint64_t frame,uint64_t order) noexcept {
    if(CompactNativeMeasurementDiagnostics())return;
    try {
        std::ofstream out(std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path()/"suppression-events.log",std::ios::app);
        out<<kind<<' '<<frame<<' '<<order<<'\n';
    } catch(...) {}
}
std::optional<LiveIndexed> BeginTitleIndexed(const PPCContext& ctx) noexcept {
    if(!NativeTitleLiveEnabled() || !REXCVAR_GET(native_title_live_full_pass) ||
       !REXCVAR_GET(native_title_live_from_clear) || live_finished ||
       ctx.r4.u32!=13 || ctx.r7.u32!=4 || ctx.r5.u32 || ctx.r3.u32>UINT32_MAX-12420) return {};
    const auto minimum=EffectiveMinimumSceneFrame();
    if(live_gpu_frame.load(std::memory_order_acquire)<(minimum>2?minimum-2:minimum)) return {};
    try {
        const uint32_t device=ctx.r3.u32,index_object=Word(uint64_t(device)+12164);
        const auto title_frame=copy_title_frame_identity(device,Read,nullptr);
        if(!index_object || index_object>UINT32_MAX-32) throw Error(ErrorCode::invalid_input,"Indexed object bounds");
        const uint32_t index_header=Word(index_object),element=index_header&0x80000000u?4u:2u;
        const uint32_t index_base=(Word(uint64_t(index_object)+24)&0x1fffffffu)+0x1000u;
        const uint32_t index_size=Word(uint64_t(index_object)+28)&0x0fffffffu;
        if(uint64_t(ctx.r6.u32)*element+ctx.r7.u32*element>index_size)
            throw Error(ErrorCode::invalid_input,"Indexed title subrange bounds");
        // Retail stream zero is physical fetch 95 at these two device words.
        const uint32_t fetch0=Word(uint64_t(device)+1784),fetch1=Word(uint64_t(device)+1788);
        const uint32_t vertex_base=fetch0&~3u,vertex_size=((fetch1>>2)&0xffffffu)*4u;
        const uint32_t vertex_endian=fetch1&3u;
        if((fetch0&3)!=3 || vertex_endian>3) throw Error(ErrorCode::unsupported,"Indexed title vertex descriptor");
        const uint32_t vertex_object=Word(uint64_t(device)+12420),pixel_object=Word(uint64_t(device)+12416);
        if(!vertex_object || !pixel_object) throw Error(ErrorCode::unsupported,"Indexed title shader objects missing");
        // Stride is finally qualified by the selected shader source below;
        // try only the two independently supported UI layouts.
        std::optional<PendingTitleUiDraw> pending;uint32_t admitted_stride=0,admitted_endian=0;bool ambiguous=false;
        for(uint32_t candidate_stride:{28u,36u}) for(uint32_t index_endian=0;index_endian<4;++index_endian) {
            try {
                const TitleIndexRange indices{index_base,index_size,ctx.r6.u32,ctx.r7.u32,element,index_endian,ctx.r4.u32};
                const std::array<TitleVertexRange,1> streams={{{vertex_base,vertex_size,candidate_stride,vertex_endian}}};
                auto candidate=copy_title_indexed_geometry(indices,streams,
                    [](void*,uint32_t address,void* out,size_t size){return Read(reinterpret_cast<void*>(1),address,out,size);},nullptr);
                if(candidate.indices!=std::vector<uint32_t>({0,1,3,3,1,2})) continue;
                PendingTitleUiDraw draw;draw.vertex_shader=vertex_object;draw.pixel_shader=pixel_object;
                draw.title_frame=title_frame;
                draw.geometry.stride=candidate_stride;draw.geometry.vertices=std::move(candidate.streams[0].bytes);
                draw.geometry.indices=std::move(candidate.indices);PrepareNativeTitleDraw(device,draw);
                if(!draw.packet) continue;
                if(pending) {ambiguous=true;continue;}
                pending=std::move(draw);admitted_stride=candidate_stride;admitted_endian=index_endian;
            } catch(const Error&) {}
        }
        if(ambiguous) throw Error(ErrorCode::unsupported,"Ambiguous indexed title layout");
        if(!pending) throw Error(ErrorCode::unsupported,"Indexed title geometry outside qualified quad");
        LiveIndexed owned;owned.primitive=ctx.r4.u32;owned.count=ctx.r7.u32;owned.element=element;owned.fetch=95;
        owned.index={index_base+ctx.r6.u32*element,ctx.r7.u32*element};
        owned.vertex={vertex_base,admitted_stride*4};
        owned.pending=std::move(*pending);
        if(!CompactNativeMeasurementDiagnostics())REXLOG_INFO("native title indexed: owned primitive={} count={} element={} index_endian={} stride={} index={:08X}+{} vertex={:08X}+{}",
            owned.primitive,owned.count,owned.element,admitted_endian,admitted_stride,
            owned.index.guest_base,owned.index.size_bytes,owned.vertex.guest_base,owned.vertex.size_bytes);
        return owned;
    } catch(const std::exception& e) {REXLOG_WARN("native title indexed: begin rejected {}",e.what());return {};}
}
void PublishTitleIndexed(LiveIndexed&& owned) noexcept {
    try {
        std::lock_guard lock(mutex);
        if(live_indexed_count>=512) throw Error(ErrorCode::backpressure,"Live indexed capacity");
        owned.token=++live_indexed_token;
        const auto key=std::make_pair(owned.index.guest_base,owned.vertex.guest_base);
        live_indexed_pending[key].push_back(std::move(owned));++live_indexed_count;
    } catch(const std::exception& e) {REXLOG_WARN("native title indexed: publication rejected {}",e.what());}
}
void PrepareTitleIndexed(const rex::graphics::NativeGuestOutputProbeContext& context) noexcept {
    if(!context.upload_current_ranges_disjoint_incremental) return;
    std::vector<rex::graphics::NativeGuestMemoryRange> ranges;
    std::vector<uint64_t> tokens;
    {
        std::lock_guard lock(mutex);ranges.reserve(live_indexed_count*2);tokens.reserve(live_indexed_count);
        for(const auto& [key,entries]:live_indexed_pending) for(const auto& owned:entries) {
            ranges.push_back(owned.index);ranges.push_back(owned.vertex);tokens.push_back(owned.token);
        }
    }
    if(ranges.empty() || ranges.size()>1024) return;
    std::sort(tokens.begin(),tokens.end());
    rex::graphics::NativeGuestDisjointUploadCensus result{};
    const bool prepared=context.upload_current_ranges_disjoint_incremental(context.command_context,
        ranges.data(),ranges.size(),true,&result) && result.failed_ranges==0 && !result.limit_exceeded;
    std::lock_guard lock(mutex);
    for(auto& [key,entries]:live_indexed_pending) for(auto& owned:entries)
        if(std::binary_search(tokens.begin(),tokens.end(),owned.token)) owned.prepared=prepared;
}
void JoinTitleIndexed(const rex::graphics::NativeGuestOutputProbeContext& context) noexcept {
    if(!context.current_indexed || context.current_geometry.vertex_binding_count!=1) return;
    LiveIndexed owned;
    {
        std::lock_guard lock(mutex);
        const auto key=std::make_pair(context.current_geometry.index_guest_base,context.current_geometry.vertex_guest_bases[0]);
        auto found=live_indexed_pending.find(key);
        if(found==live_indexed_pending.end() || found->second.empty()) return;
        owned=std::move(found->second.front());found->second.pop_front();--live_indexed_count;
        if(found->second.empty()) live_indexed_pending.erase(found);
    }
    if(!owned.prepared || !owned.pending.packet || context.current_primitive_type!=owned.primitive ||
       context.current_index_count!=owned.count || context.current_index_element_size!=owned.element ||
       context.current_geometry.index_size_bytes!=owned.index.size_bytes ||
       context.current_geometry.vertex_fetch_constants[0]!=owned.fetch ||
       context.current_geometry.vertex_size_bytes[0]<owned.vertex.size_bytes || !context.census_current_geometry_disjoint) return;
    auto expected=context.current_geometry;expected.index_size_bytes=owned.index.size_bytes;expected.vertex_size_bytes[0]=owned.vertex.size_bytes;
    rex::graphics::NativeGuestDisjointDrawCensus proof{};
    if(!context.census_current_geometry_disjoint(context.command_context,owned.index.guest_base,
       owned.index.size_bytes,&expected,&proof) || !proof.fully_covered || !proof.exact || proof.stale_ranges ||
       proof.requested_ranges!=2 || proof.covered_ranges!=2) return;
    auto& packet=*owned.pending.packet;
    if(packet.vertex_shader.source_hash!=context.current_vertex_ucode_hash ||
       packet.pixel_shader.source_hash!=context.current_pixel_ucode_hash) return;
    if(gpu_order>=188) {
        if(!context.gamma_ramp_256_valid || !std::equal(packet.gamma_ramp_256.begin(),
            packet.gamma_ramp_256.end(),context.gamma_ramp_256)) return;
    }
    for(size_t stage=0;stage<packet.textures.size();++stage)
        if(std::memcmp(owned.pending.fetch[stage].data(),context.current_textures.fetch_dwords[stage],24)) return;
    try {
        std::lock_guard lock(mutex);packet.frame_id=context.current_frame;packet.draw_id=gpu_order;
        packet.resource_generation=++live_generation;
        JoinTitleFrame(owned.pending.title_frame,packet.frame_id,packet.draw_id,packet.resource_generation);
        const auto name="frame-"+std::to_string(packet.frame_id)+"-draw-"+std::to_string(packet.draw_id)+".ntp";
        const auto path=std::filesystem::path(REXCVAR_GET(native_title_live_directory))/name;
        PublishPacket(packet,path,save_title_packet);
        frame_draws.back().file=name;owned.pending.packet_transferred=true;
        if(!CompactNativeMeasurementDiagnostics())REXLOG_INFO("native title indexed: published frame={} order={} generation={} exact_staging=true original_suppressed=false",
            packet.frame_id,packet.draw_id,packet.resource_generation);
    } catch(const std::exception& e) {REXLOG_WARN("native title indexed: join rejected {}",e.what());}
}
std::optional<TitleResolveInputs> PrepareCpuResolve(const PPCContext& ctx) noexcept {
    if(!REXCVAR_GET(native_title_resolve_inputs) || !active_emission || live_finished || uint32_t(ctx.lr)!=0x823BCE94)return {};
    try {
        if(active_emission->call.entry!=0x823BC4B8 || active_emission->call.frame.device!=ctx.r3.u32)
            throw Error(ErrorCode::invalid_input,"CPU resolve allocation scope unavailable");
        std::lock_guard lock(mutex);
        auto* state=Admit(ctx.r3.u32);
        if(!state)throw Error(ErrorCode::invalid_input,"CPU resolve raster state unavailable");
        auto owned=copy_title_resolve_inputs(ctx.r3.u32,ctx.r19.u32,Word(uint64_t(ctx.r1.u32)+124),
            {ctx.r23.s32,ctx.r24.s32,ctx.r22.s32,ctx.r21.s32},state->raster,Read,nullptr,
            kTransferColor1Oracle);
        owned.operation=active_emission->call;
        return owned;
    } catch(const std::exception& e) {std::lock_guard lock(emission_mutex);ReportEmissionFailure(e);return {};}
}
void PublishCpuResolve(TitleResolveInputs owned,uint32_t allocation) noexcept {
    if(!allocation || live_finished)return;
    try {
        {std::lock_guard lock(emission_mutex);owned.operation=emission_stream.last_emission(owned.operation);}
        std::lock_guard lock(mutex);
        if(cpu_resolve_pending.size()>=512 || !cpu_resolve_pending.emplace(owned.operation.call,owned).second)
            throw Error(ErrorCode::backpressure,"CPU resolve queue capacity/duplicate");
        postfx_resolve_history.record_resolve(owned);
        last_cpu_resolve=std::move(owned);
    } catch(const std::exception& e) {std::lock_guard lock(emission_mutex);ReportEmissionFailure(e);}
}
void BindCpuResolve(FogTransferOracle& transfer) {
    if(!REXCVAR_GET(native_title_resolve_inputs))return;
    try {
        TitleOperationIdentity id;
        {std::lock_guard lock(emission_mutex);id=emission_stream.resolve(transfer.frame,transfer.order);}
        TitleResolveInputs owned;
        {std::lock_guard lock(mutex);auto it=cpu_resolve_pending.find(id.call);
         if(it==cpu_resolve_pending.end() || it->second.operation!=id)
             throw Error(ErrorCode::invalid_input,"CPU resolve payload identity unavailable");
         owned=std::move(it->second);cpu_resolve_pending.erase(it);}
        std::array<uint32_t,TitleResolveInputs::count> values{};
        if(transfer.registers.size()!=values.size()+owned.color1_info.has_value())
            throw Error(ErrorCode::invalid_input,"CPU resolve oracle size");
        for(size_t i=0;i<values.size();++i)values[i]=transfer.registers.at(TitleResolveInputs::registers[i]);
        verify_title_resolve_inputs(owned,TitleResolveInputs::registers,values);
        const auto color1=transfer.registers.find(TitleResolveInputs::color1_register);
        verify_title_resolve_color1_info(owned,color1==transfer.registers.end()?
            std::nullopt:std::optional<uint32_t>(color1->second));
        // Preserve GPU written-range/completion evidence separately; every
        // input subsequently used by native fog now comes from the CPU copy.
        transfer.registers.clear();
        for(size_t i=0;i<values.size();++i)transfer.registers.emplace(TitleResolveInputs::registers[i],owned.words[i]);
        if(owned.color1_info)transfer.registers.emplace(TitleResolveInputs::color1_register,*owned.color1_info);
        transfer.cpu_owned=true;transfer.operation=owned.operation;
        // Completed resolves are consumed only by postfx draws in their GPU
        // frame. Retiring older frames at insertion keeps continuous capture
        // bounded even when CPU preparation leads scene-capture rearm.
        std::erase_if(postfx_resolve_oracles,[&](const auto& entry) {
            return entry.second.frame<transfer.frame;
        });
        if(postfx_resolve_oracles.size()>=512 || !postfx_resolve_oracles.emplace(owned.operation.call,transfer).second)
            throw Error(ErrorCode::backpressure,"CPU postfx resolve oracle budget/duplicate");
        if(!CompactNativeMeasurementDiagnostics()) {
            std::ofstream out(std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path()/"cpu-resolve-inputs.jsonl",std::ios::app);
            out<<"{\"frame\":"<<transfer.frame<<",\"order\":"<<id.order<<",\"call\":"<<id.call
               <<",\"device\":"<<id.frame.device<<",\"present_count\":"<<id.frame.present_count<<",\"bounds\":[";
            for(size_t i=0;i<owned.bounds.size();++i){if(i)out<<',';out<<owned.bounds[i];}
            out<<"],\"registers\":[";
            for(size_t i=0;i<values.size();++i){if(i)out<<',';out<<'['<<TitleResolveInputs::registers[i]<<','<<owned.words[i]<<']';}
            if(owned.color1_info)out<<",["<<TitleResolveInputs::color1_register<<','<<*owned.color1_info<<']';
            out<<"]}\n";out.close();if(!out)throw Error(ErrorCode::submit,"CPU resolve input receipt write");
        }
    } catch(const std::exception& e) {std::lock_guard lock(emission_mutex);ReportEmissionFailure(e);throw;}
}
// Measurement (native_clear_census): every clear the title's own clear routine emits, with its rectangle, flags and values, whether or not the
// oracle path that consumes them is on. Eight decimals of a clear that covers the whole target is how a frame is blackened without a draw.
void LogTitleClearProbe(const PPCContext& ctx) noexcept {
    try {
        TitleClearInput input;
        if(!TitleClearScope::probe(ctx.r3.u32,ctx.r1.u32,uint32_t(ctx.lr),ctx.r4.u32,ctx.r5.u32,ctx.r28.s32)) return;
        input.bounds={ctx.r22.s32,ctx.r19.s32,ctx.r20.s32,ctx.r21.s32};
        input.depth=float(ctx.f30.f64);input.bias=float(ctx.f31.f64);
        for(unsigned c=0;c<4;++c) input.color[c]=std::bit_cast<float>(Word(uint64_t(ctx.r29.u32)+4*c));
        REXLOG_INFO("native clear census: title clear target={} bounds=({},{}..{},{}) +bias={:.2f} depth={:.3f} colour=({:.3f},{:.3f},{:.3f},{:.3f}) "
                    "flags={:08X} stencil={} queued={}", input.target, input.bounds[0], input.bounds[1], input.bounds[2], input.bounds[3], input.bias,
                    input.depth, input.color[0], input.color[1], input.color[2], input.color[3], input.flags, input.stencil,
                    thps::native_scene_draw::QueuedCount());
    } catch(...) {
    }
}
std::optional<PendingTitleClear> PrepareTitleClear(const PPCContext& ctx) noexcept {
    if(REXCVAR_GET(native_clear_census)) LogTitleClearProbe(ctx);
    if(!NativeTitleLiveEnabled() || !REXCVAR_GET(native_title_live_full_pass) || live_finished) return {};
    if(REXCVAR_GET(native_title_allocation_order) && !active_emission)return {};
    TitleClearInput input;
    if(!TitleClearScope::claim(ctx.r3.u32,ctx.r1.u32,uint32_t(ctx.lr),ctx.r4.u32,ctx.r5.u32,ctx.r28.s32,input)) return {};
    try {
        input.bounds={ctx.r22.s32,ctx.r19.s32,ctx.r20.s32,ctx.r21.s32};
        input.depth=float(ctx.f30.f64);input.bias=float(ctx.f31.f64);
        for(unsigned c=0;c<4;++c) input.color[c]=std::bit_cast<float>(Word(uint64_t(ctx.r29.u32)+4*c));
        PendingTitleClear pending{input,{}};
        if(REXCVAR_GET(native_title_clear_inputs)) {
            if(!active_emission)throw Error(ErrorCode::invalid_input,"CPU clear emission scope unavailable");
            std::lock_guard lock(mutex);auto* state=Admit(ctx.r3.u32);
            if(!state)throw Error(ErrorCode::invalid_input,"CPU clear raster state unavailable");
            pending.inputs=copy_title_clear_inputs(active_emission->call.frame,input,state->raster,Read,nullptr);
        }
        return pending;
    } catch(const std::exception& e) {
        if(REXCVAR_GET(native_title_clear_inputs)){std::lock_guard lock(emission_mutex);ReportEmissionFailure(e);}
        REXLOG_WARN("native title clear: preparation rejected {}",e.what());return {};
    }
}
void WriteCpuClear(const char*,const TitleClearInputs&,uint64_t);
void PublishTitleClear(const PendingTitleClear& pending,uint32_t allocation,std::optional<TitleOperationIdentity> operation) noexcept {
    const auto& input=pending.input;
    if(!allocation || (REXCVAR_GET(native_title_allocation_order) && !operation)) return;
    try {
        std::lock_guard lock(mutex);
        if(live_clear_count>=512) throw Error(ErrorCode::backpressure,"Live clear capacity");
        const uint32_t physical=(allocation&0x1ffffffe)+(((allocation>>20)+512)&0x1000);
        auto inputs=pending.inputs;
        if(REXCVAR_GET(native_title_clear_inputs)) {
            if(!inputs || !operation || inputs->operation.frame!=operation->frame)
                throw Error(ErrorCode::invalid_input,"CPU clear publication identity unavailable");
            inputs->operation=*operation;WriteCpuClear("cpu-clear-inputs.jsonl",*inputs,0);
            cpu_scene_clear_history.cleared(*inputs);
        }
        live_clears[physical].push_back({input,++live_generation,operation,std::move(inputs)});++live_clear_count;
        static unsigned reports=0;
        if(reports++<8) REXLOG_INFO("native title clear: prepared base={:08X} flags={} stencil={} target={} bounds={},{},{},{} bias={} depth={}",
            physical,input.flags,input.stencil,input.target,input.bounds[0],input.bounds[1],input.bounds[2],input.bounds[3],input.bias,input.depth);
    } catch(const std::exception& e) {
        if(REXCVAR_GET(native_title_clear_inputs)){std::lock_guard lock(emission_mutex);ReportEmissionFailure(e);}
        REXLOG_WARN("native title clear: publication rejected {}",e.what());
    }
}
void JoinCpuClear(const rex::graphics::NativeGuestOutputProbeContext&,const LiveClear&);
void JoinTitleClear(const rex::graphics::NativeGuestOutputProbeContext& context) {
    if(context.current_indexed || context.current_primitive_type!=8 || context.current_index_count!=3 ||
       context.current_geometry.vertex_binding_count!=1) return;
    LiveClear owned;
    {
        std::lock_guard lock(mutex);
        auto found=live_clears.find(context.current_geometry.vertex_guest_bases[0]);
        if(found==live_clears.end() || found->second.empty()) return;
        owned=found->second.front();found->second.pop_front();--live_clear_count;
        if(found->second.empty()) live_clears.erase(found);
    }
    if(REXCVAR_GET(native_title_allocation_order) && (!owned.operation || !active_allocated_operation ||
       *owned.operation!=active_allocated_operation->operation))
        throw Error(ErrorCode::invalid_input,"CPU clear payload allocation identity differs");
    if(REXCVAR_GET(native_title_clear_inputs)){JoinCpuClear(context,owned);return;}
    // A full-target command is admitted only after independent source/staging
    // identity and the audited clear semantics agree. No SDK clear is invoked.
    rex::graphics::NativeGuestVertexState state{};
    rex::graphics::NativeGuestVertexPayload payload{};
    rex::graphics::NativeGuestRetainedClearPayload retained{};
    const bool state_ok=context.read_current_vertex_state && context.read_current_vertex_state(context.command_context,nullptr,0,&state);
    bool payload_ok=context.read_current_vertex_payload && context.read_current_vertex_payload(context.command_context,&payload);
    const bool retained_ok=!payload_ok && context.read_current_retained_clear_payload &&
        context.read_current_retained_clear_payload(context.command_context,&retained);
    if(retained_ok) {
        payload.guest_base=retained.guest_base;payload.size_bytes=84;payload.stride_bytes=28;
        payload.vertex_count=3;payload.fetch_constant=0;payload.endian=retained.descriptor_1&3;
        std::copy_n(retained.bytes,84,payload.bytes);payload_ok=true;
    }
    static unsigned reports=0;
    if(reports++<8) REXLOG_INFO("native title clear: join state={} payload={} capture={} fetch={:08X},{:08X} shaders={:016X},{:016X} depth={:08X} stencil={:08X}",
        state_ok,payload_ok,context.current_vertex_payload_capture_serial,state.vertex_fetch_words[0][0],state.vertex_fetch_words[0][1],
        context.current_vertex_ucode_hash,context.current_pixel_ucode_hash,state.rb_depthcontrol,state.rb_stencilrefmask);
    if(!state_ok || !payload_ok) return;
    const auto bytes=owned.input.vertex_bytes();
    if(owned.input.target!=0 || owned.input.stencil!=0 || payload.size_bytes!=84 || payload.stride_bytes!=28 ||
       payload.vertex_count!=3 || payload.fetch_constant!=0 || payload.endian!=2 ||
       payload.guest_base!=context.current_geometry.vertex_guest_bases[0] ||
       std::memcmp(bytes.data(),payload.bytes,84) ||
       state.captured_vertex_fetch_count!=1 || state.vertex_fetch_indices[0]!=0 ||
       state.vertex_fetch_words[0][0]!=(payload.guest_base|3u) ||
       state.vertex_fetch_words[0][1]!=(0x10000000u|(21u<<2)|2u) ||
       (retained_ok && (retained.descriptor_0!=state.vertex_fetch_words[0][0] || retained.descriptor_1!=state.vertex_fetch_words[0][1])) ||
       state.host_primitive_type!=8 || context.current_textures.used_fetch_mask ||
       state.resolution_scale[0]!=1 || state.resolution_scale[1]!=1) return;
    thps8::native_render::RetailClearSnapshot s;
    s.vertex_shader=context.current_vertex_ucode_hash;s.pixel_shader=context.current_pixel_ucode_hash;
    s.draw_serial=context.current_vertex_payload_capture_serial;s.capture_serial=payload.draw_serial;
    if(retained_ok) {
        s.payload_kind=thps8::native_render::RetailClearPayloadKind::kProvenStaging;s.capture_serial=0;
        s.staging_proof={uint32_t(retained.source),retained.current_draw_serial,retained.original_upload_serial,
            retained.original_upload_draw_serial,retained.buffer_generation,retained.registration_serial,
            retained.page_write_sequence,retained.guest_base,retained.descriptor_0,retained.descriptor_1};
    }
    s.width=state.scissor_extent[0];s.height=state.scissor_extent[1];
    s.primitive=context.current_primitive_type;s.vertex_count=context.current_index_count;
    s.host_vertex_shader_type=state.host_vertex_shader_type;s.processed_index_buffer_type=state.processed_index_buffer_type;
    s.indexed=context.current_indexed;s.index_offset=state.vgt_indx_offset;s.min_index=state.vgt_min_vtx_indx;s.max_index=state.vgt_max_vtx_indx;
    s.fetch_count=state.vertex_fetch_count;s.fetch_type=state.vertex_fetch_words[0][0]&3;
    s.fetch_endian=payload.endian;s.payload_size=84;s.stride=28;s.payload=bytes;
    s.rb_modecontrol=state.rb_modecontrol;s.rb_surface_info=state.rb_surface_info;
    std::copy_n(state.rb_color_info,4,s.rb_color_info.begin());std::copy_n(state.rb_blendcontrol,4,s.rb_blendcontrol.begin());
    s.rb_color_mask=state.rb_color_mask;s.rb_colorcontrol=state.rb_colorcontrol;s.rb_depth_info=state.rb_depth_info;
    s.rb_depthcontrol=state.rb_depthcontrol;s.rb_stencilrefmask=state.rb_stencilrefmask;
    s.vte=state.pa_cl_vte_cntl;s.clip=state.pa_cl_clip_cntl;s.vertex_control=state.pa_su_vtx_cntl;
    s.sc_mode=state.pa_su_sc_mode_cntl;s.window_offset=state.pa_sc_window_offset;s.half_pixel_offset=state.half_pixel_offset;
    s.scissor_x=state.scissor_offset[0];s.scissor_y=state.scissor_offset[1];
    s.scissor_width=state.scissor_extent[0];s.scissor_height=state.scissor_extent[1];s.unconditional=state.unconditional;
    thps8::native_render::RetailClearCommand command;
    if(!thps8::native_render::RecognizeRetailClear(s,command) || command.msaa_samples>2) return;
    TitleFrameClear clear{gpu_frame,CpuAllocatedPacketOrder(gpu_order),owned.generation,command.width,command.height,command.msaa_samples};
    for(unsigned c=0;c<4;++c) clear.value.color[c]=uint8_t(owned.input.color[c]*255);
    clear.value.depth=owned.input.depth;clear.value.stencil=uint8_t(owned.input.stencil);
    const auto name="frame-"+std::to_string(gpu_frame)+"-clear-"+std::to_string(gpu_order)+".ntc";
    if(!CompactNativeMeasurementDiagnostics())
        save_title_clear(clear,std::filesystem::path(REXCVAR_GET(native_title_live_directory))/name);
    frame_draws.back().clear=name;
    if(!CompactNativeMeasurementDiagnostics())REXLOG_INFO("native title clear: owned frame={} order={} generation={} flags={} original_suppressed=false",
        gpu_frame,gpu_order,owned.generation,owned.input.flags);
}
void WriteCpuClear(const char* name,const TitleClearInputs& input,uint64_t frame) {
    if(CompactNativeMeasurementDiagnostics())return;
    const auto& id=input.operation;const auto& in=input.input;
    std::ofstream out(std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path()/name,std::ios::app);
    const auto array=[&](const auto& values){out<<'[';for(size_t i=0;i<values.size();++i){if(i)out<<',';out<<+values[i];}out<<']';};
    out<<"{\"frame\":"<<frame<<",\"device\":"<<id.frame.device<<",\"present_count\":"<<id.frame.present_count
       <<",\"call\":"<<id.call<<",\"order\":"<<id.order<<",\"flags\":"<<in.flags<<",\"stencil\":"<<in.stencil<<",\"target\":"<<in.target
       <<",\"bounds\":";array(in.bounds);out<<",\"color_bits\":[";
    for(size_t i=0;i<4;++i){if(i)out<<',';out<<std::bit_cast<uint32_t>(in.color[i]);}
    out<<"],\"depth_bits\":"<<std::bit_cast<uint32_t>(in.depth)<<",\"bias_bits\":"<<std::bit_cast<uint32_t>(in.bias)
       <<",\"vertices\":";array(in.vertex_bytes());out<<",\"raster\":";array(input.words);
    out<<",\"viewport_bits\":[";for(size_t i=0;i<6;++i){if(i)out<<',';out<<std::bit_cast<uint32_t>(input.viewport.viewport[i]);}
    out<<"],\"scissor_offset\":";array(input.viewport.scissor_offset);out<<",\"scissor_extent\":";array(input.viewport.scissor_extent);
    out<<",\"shader_fingerprints\":["<<title_shader_word_fingerprint(input.vertex_code)<<','<<title_shader_word_fingerprint(input.active_pixel_code())<<"],\"shader_words\":[27,"<<input.active_pixel_code().size()
       <<"],\"loaded_pixel_fingerprint\":"<<title_shader_word_fingerprint(input.pixel_code)<<"}\n";
    out.close();if(!out)throw Error(ErrorCode::submit,"CPU clear receipt write");
}
void JoinCpuClear(const rex::graphics::NativeGuestOutputProbeContext& context,const LiveClear& owned) {
    try {
        if(!owned.inputs || !owned.operation || owned.inputs->operation!=*owned.operation || !active_allocated_operation ||
           *owned.operation!=active_allocated_operation->operation || active_allocated_operation->bytes!=84)
            throw Error(ErrorCode::invalid_input,"CPU clear consumed allocation identity");
        rex::graphics::NativeGuestVertexState state{};
        const bool state_ok=context.read_current_vertex_state && context.read_current_vertex_state(context.command_context,nullptr,0,&state);
        const auto& input=*owned.inputs;
        const size_t ps_words=input.active_pixel_code().size();
        // Attribute the exact route before refusing it, including absent stage
        // spans. A historical shader hash is not proof that a stage ran.
        if(!CompactNativeMeasurementDiagnostics()) {
            std::ofstream out(std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path()/"cpu-clear-route.jsonl",std::ios::app);
            out<<"{\"frame\":"<<context.current_frame<<",\"order\":"<<input.operation.order<<",\"call\":"<<input.operation.call
               <<",\"state_ok\":"<<state_ok<<",\"unconditional\":"<<state.unconditional
               <<",\"primitive\":"<<state.host_primitive_type<<",\"vertex_type\":"<<state.host_vertex_shader_type
               <<",\"index_type\":"<<state.processed_index_buffer_type<<",\"scale\":["<<state.resolution_scale[0]<<','<<state.resolution_scale[1]
               <<"],\"half_pixel\":"<<state.half_pixel_offset<<",\"fetch_count\":"<<state.captured_vertex_fetch_count
               <<",\"fetch_index\":"<<state.vertex_fetch_indices[0]<<",\"texture_mask\":"<<context.current_textures.used_fetch_mask
               <<",\"fetch\":["<<state.vertex_fetch_words[0][0]<<','<<state.vertex_fetch_words[0][1]
               <<"],\"allocation_base\":"<<active_allocated_operation->base<<",\"shader_present\":["<<bool(context.current_vertex_ucode)<<','<<bool(context.current_pixel_ucode)
               <<"],\"shader_words\":["<<context.current_vertex_ucode_dword_count<<','<<context.current_pixel_ucode_dword_count
               <<"],\"expected_pixel_words\":"<<ps_words<<",\"mode\":"<<state.rb_modecontrol<<"}\n";
            out.close();if(!out)throw Error(ErrorCode::submit,"CPU clear route receipt write");
        }
        if(!state_ok || !state.unconditional || state.host_primitive_type!=8 || state.host_vertex_shader_type || state.processed_index_buffer_type ||
           state.resolution_scale[0]!=1 || state.resolution_scale[1]!=1 || !state.half_pixel_offset ||
           state.captured_vertex_fetch_count!=1 || state.vertex_fetch_indices[0]!=0 || context.current_textures.used_fetch_mask ||
           state.vertex_fetch_words[0][0]!=(active_allocated_operation->base|3u) || state.vertex_fetch_words[0][1]!=0x10000056 ||
           !context.current_vertex_ucode || bool(context.current_pixel_ucode)!=bool(ps_words) ||
           context.current_vertex_ucode_dword_count!=27 || context.current_pixel_ucode_dword_count!=ps_words)
            throw Error(ErrorCode::invalid_input,"CPU clear GPU oracle route unavailable; see cpu-clear-route.jsonl");
        std::array<uint8_t,84> vertices{};
        if(!Read(reinterpret_cast<void*>(1),active_allocated_operation->base,vertices.data(),vertices.size()))
            throw Error(ErrorCode::invalid_input,"CPU clear GPU geometry oracle unavailable");
        const std::array<uint32_t,17> words={state.rb_surface_info,state.rb_color_info[0],state.rb_depth_info,
            state.pa_sc_window_offset,state.rb_color_mask,
            state.rb_depthcontrol,state.rb_blendcontrol[0],state.rb_colorcontrol,state.pa_cl_clip_cntl,state.pa_su_sc_mode_cntl,
            state.pa_cl_vte_cntl,state.pa_su_vtx_cntl,state.rb_modecontrol,state.vgt_indx_offset,state.vgt_min_vtx_indx,state.vgt_max_vtx_indx,
            state.rb_stencilrefmask};
        if(!CompactNativeMeasurementDiagnostics()) {
            std::ofstream out(std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path()/"cpu-clear-oracle.jsonl",std::ios::app);
            const auto array=[&](const auto& values){out<<'[';for(size_t i=0;i<values.size();++i){if(i)out<<',';out<<+values[i];}out<<']';};
            out<<"{\"frame\":"<<context.current_frame<<",\"order\":"<<input.operation.order<<",\"call\":"<<input.operation.call<<",\"vertices\":";
            array(vertices);out<<",\"raster\":";array(words);out<<",\"viewport_bits\":[";
            for(size_t i=0;i<6;++i){if(i)out<<',';out<<std::bit_cast<uint32_t>(state.dynamic_viewport[i]);}
            out<<"],\"scissor_offset\":";array(std::span(state.scissor_offset));out<<",\"scissor_extent\":";array(std::span(state.scissor_extent));
            out<<",\"shader_fingerprints\":["<<title_shader_word_fingerprint({context.current_vertex_ucode,27})<<','
               <<title_shader_word_fingerprint({context.current_pixel_ucode,ps_words})<<"],\"shader_words\":[27,"<<ps_words<<"]}\n";
            out.close();if(!out)throw Error(ErrorCode::submit,"CPU clear oracle receipt write");
        }
        verify_title_clear_inputs(input,vertices,words,{context.current_vertex_ucode,27},{context.current_pixel_ucode,ps_words},
            {state.dynamic_viewport,6},{state.scissor_offset[0],state.scissor_offset[1]},{state.scissor_extent[0],state.scissor_extent[1]});
        WriteCpuClear("cpu-clear-joins.jsonl",input,context.current_frame);
        last_cpu_clear=std::make_pair(context.current_frame,input);
        // Step 2 slice 1: hand the guest's own clear colour to the presenter, which has nothing else to show with no
        // title draw wired yet. Published here because this is where the state is verified, not guessed.
        thps::guest_clear::Publish(input.input.color[0],input.input.color[1],input.input.color[2],input.input.color[3]);
        clear_no_ops.clear();
    } catch(const std::exception& e){std::lock_guard lock(emission_mutex);ReportEmissionFailure(e);throw;}
}
namespace {
void BindCpuClearInitialization(DrawPacket& packet) {
    if(!REXCVAR_GET(native_title_clear_inputs) || !last_cpu_clear || last_cpu_clear->first!=packet.frame_id ||
       last_cpu_clear->second.operation.order+clear_no_ops.size()+1!=packet.draw_id)return;
    try {
    auto* scope=active_scene_inputs;
    if(!scope || !scope->owned)throw Error(ErrorCode::invalid_input,"CPU clear initialization scene input unavailable");
    const auto& in=*scope->owned;
    bind_title_clear_initialization(packet,last_cpu_clear->second,in.frame,in.raster.get(TitleRasterState::surface),
        in.raster.get(TitleRasterState::color_target),in.raster.get(TitleRasterState::depth_target),clear_no_ops);
    if(!CompactNativeMeasurementDiagnostics()) {
        std::ofstream out(std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path()/"cpu-clear-initializations.jsonl",std::ios::app);
        out<<"{\"frame\":"<<packet.frame_id<<",\"order\":"<<packet.draw_id<<",\"clear_order\":"<<last_cpu_clear->second.operation.order
           <<",\"call\":"<<last_cpu_clear->second.operation.call<<",\"target\":"<<last_cpu_clear->second.input.target
           <<",\"no_op_count\":"<<clear_no_ops.size()
           <<",\"width\":"<<packet.width<<",\"height\":"<<packet.height<<",\"samples\":"<<packet.samples
           <<",\"depth_bits\":"<<std::bit_cast<uint32_t>(packet.initial_clear->depth)<<",\"stencil\":"<<+packet.initial_clear->stencil<<"}\n";
        out.close();if(!out)throw Error(ErrorCode::submit,"CPU clear initialization receipt write");
    }
    } catch(const std::exception& e){std::lock_guard lock(emission_mutex);ReportEmissionFailure(e);throw;}
}
} // namespace
void CaptureFullscreenColor(const rex::graphics::NativeGuestOutputProbeContext& context) {
    constexpr uint64_t vertex_shader=0x0A6D1DD7767FDF27ull;
    constexpr uint64_t pixel_shader=0x2E372EA28CC404B7ull;
    if(gpu_order!=200) return;
    if(context.current_indexed || context.current_primitive_type!=8 ||
       context.current_index_count!=3 || context.current_geometry.vertex_binding_count!=1 ||
       context.current_vertex_ucode_hash!=vertex_shader || context.current_pixel_ucode_hash!=pixel_shader ||
       context.current_textures.used_fetch_mask || !context.current_vertex_payload_capture_serial ||
       !context.read_current_vertex_state || !context.read_current_vertex_payload) return;
    rex::graphics::NativeGuestVertexState state{};
    rex::graphics::NativeGuestVertexPayload payload{};
    rex::graphics::NativeGuestRetainedClearPayload retained{};
    const bool state_ok=context.read_current_vertex_state(context.command_context,nullptr,0,&state);
    bool payload_ok=context.read_current_vertex_payload(context.command_context,&payload);
    const bool retained_ok=!payload_ok && context.read_current_retained_clear_payload &&
        context.read_current_retained_clear_payload(context.command_context,&retained);
    if(retained_ok) {
        payload.guest_base=retained.guest_base;payload.size_bytes=84;payload.stride_bytes=28;
        payload.vertex_count=3;payload.fetch_constant=0;payload.endian=retained.descriptor_1&3;
        std::copy_n(retained.bytes,84,payload.bytes);payload_ok=true;
    }
    rex::graphics::NativeGuestVertexState state_after{};
    const bool guest_copy_ok=!payload_ok &&
        ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.vertex_guest_bases[0],payload.bytes,84) &&
        context.read_current_vertex_state(context.command_context,nullptr,0,&state_after) &&
        state_after.vertex_fetch_words[0][0]==state.vertex_fetch_words[0][0] &&
        state_after.vertex_fetch_words[0][1]==state.vertex_fetch_words[0][1];
    if(guest_copy_ok) {
        payload.guest_base=context.current_geometry.vertex_guest_bases[0];payload.size_bytes=84;payload.stride_bytes=28;
        payload.vertex_count=3;payload.fetch_constant=0;payload.endian=state.vertex_fetch_words[0][1]&3;payload_ok=true;
    }
    if(!state_ok || !payload_ok) return;
    const bool payload_proof=guest_copy_ok?bool(context.current_vertex_payload_capture_serial):retained_ok?
        retained.current_draw_serial==context.current_vertex_payload_capture_serial && retained.original_upload_serial &&
        retained.buffer_generation && retained.registration_serial && retained.page_write_sequence &&
        ((retained.source==rex::graphics::NativeGuestClearPayloadSource::kFreshStaging &&
          retained.original_upload_draw_serial==retained.current_draw_serial) ||
         (retained.source==rex::graphics::NativeGuestClearPayloadSource::kRetainedStaging &&
          retained.original_upload_draw_serial<retained.current_draw_serial)):
        payload.draw_serial==context.current_vertex_payload_capture_serial && payload.write_seq;
    if(!payload_proof ||
       payload.guest_base!=context.current_geometry.vertex_guest_bases[0] || payload.size_bytes!=84 ||
       payload.stride_bytes!=28 || payload.vertex_count!=3 || payload.fetch_constant!=0 || payload.endian!=2 ||
       state.captured_vertex_fetch_count!=1 || state.vertex_fetch_indices[0]!=0 ||
       state.vertex_fetch_words[0][0]!=(payload.guest_base|3u) ||
       state.vertex_fetch_words[0][1]!=(0x10000000u|(21u<<2)|2u) ||
       (retained_ok && (retained.descriptor_0!=state.vertex_fetch_words[0][0] || retained.descriptor_1!=state.vertex_fetch_words[0][1])) ||
       state.host_primitive_type!=8 || state.host_vertex_shader_type!=0 || state.processed_index_buffer_type!=0 ||
       state.vgt_indx_offset || state.vgt_min_vtx_indx ||
       (state.vgt_max_vtx_indx!=0xffff && state.vgt_max_vtx_indx!=0xffffff) ||
       state.resolution_scale[0]!=1 || state.resolution_scale[1]!=1 || !state.unconditional ||
       state.pa_cl_vte_cntl!=0x300 || (state.pa_cl_clip_cntl!=0x10000 && state.pa_cl_clip_cntl!=0x90000) ||
       state.pa_su_sc_mode_cntl!=0x10000 || state.pa_sc_window_offset || !state.half_pixel_offset ||
       (state.pa_su_vtx_cntl&~uint32_t(0x3f)) || (state.pa_su_vtx_cntl&1) ||
       state.scissor_offset[0] || state.scissor_offset[1] || state.scissor_extent[0]!=1040 || state.scissor_extent[1]!=584 ||
       state.rb_modecontrol!=4 || (state.rb_color_mask!=0xf && state.rb_color_mask!=0xffff) ||
       (state.rb_colorcontrol&16) || state.rb_color_info[0] ||
       (state.rb_surface_info&0x3fff)!=1040 || ((state.rb_surface_info>>16)&3)!=1) return;
    const auto read=[&](uint32_t vertex,uint32_t component) {
        const auto at=vertex*28+component*4;
        return std::bit_cast<float>(uint32_t(payload.bytes[at])<<24|uint32_t(payload.bytes[at+1])<<16|
                                    uint32_t(payload.bytes[at+2])<<8|payload.bytes[at+3]);
    };
    std::array<float,4> color{};for(uint32_t c=0;c<4;++c) color[c]=read(0,3+c);
    const float depth=read(0,2);
    if(!std::isfinite(depth) || depth<0 || depth>1) return;
    uint32_t corners=0;
    for(uint32_t vertex=0;vertex<3;++vertex) {
        const float x=read(vertex,0),y=read(vertex,1);
        if((x!=-0.5f && x!=1039.5f) || (y!=-0.5f && y!=583.5f) || read(vertex,2)!=depth) return;
        const uint32_t corner=(x!=-0.5f)|(uint32_t(y!=-0.5f)<<1);
        if(corners&(1u<<corner)) return;corners|=1u<<corner;
        for(uint32_t c=0;c<4;++c) if(read(vertex,3+c)!=color[c] || !std::isfinite(color[c])) return;
    }
    auto factor=[](uint32_t raw)->DrawPacket::BlendFactor {
        switch(raw) {case 0:return DrawPacket::BlendFactor::zero;case 1:return DrawPacket::BlendFactor::one;
        case 4:return DrawPacket::BlendFactor::source_color;case 5:return DrawPacket::BlendFactor::inverse_source_color;
        case 6:return DrawPacket::BlendFactor::source_alpha;case 7:return DrawPacket::BlendFactor::inverse_source_alpha;
        case 8:return DrawPacket::BlendFactor::destination_color;case 9:return DrawPacket::BlendFactor::inverse_destination_color;
        case 10:return DrawPacket::BlendFactor::destination_alpha;case 11:return DrawPacket::BlendFactor::inverse_destination_alpha;
        case 16:return DrawPacket::BlendFactor::source_alpha_saturate;default:throw Error(ErrorCode::unsupported,"Fullscreen color blend factor");}
    };
    auto operation=[](uint32_t raw)->DrawPacket::BlendOperation {
        switch(raw) {case 0:return DrawPacket::BlendOperation::add;case 1:return DrawPacket::BlendOperation::subtract;
        case 4:return DrawPacket::BlendOperation::reverse_subtract;case 2:return DrawPacket::BlendOperation::minimum;
        case 3:return DrawPacket::BlendOperation::maximum;default:throw Error(ErrorCode::unsupported,"Fullscreen color blend operation");}
    };
    auto compare=[](uint32_t raw)->DrawPacket::Compare {
        switch(raw) {case 7:return DrawPacket::Compare::always;case 1:return DrawPacket::Compare::less;
        case 3:return DrawPacket::Compare::less_equal;case 4:return DrawPacket::Compare::greater;
        default:throw Error(ErrorCode::unsupported,"Fullscreen color comparison");}
    };
    DrawPacket packet;packet.abi=DrawPacket::Abi::authored_color_v1;packet.frame_id=context.current_frame;packet.draw_id=gpu_order;
    {std::lock_guard lock(mutex);packet.resource_generation=++live_generation;}
    packet.vertex_shader=LoadNativeShader("bringup.vert.spv",vertex_shader);
    packet.pixel_shader=LoadNativeShader("bringup.frag.spv",pixel_shader);
    packet.width=1040;packet.height=584;packet.samples=2;packet.stride=28;
    packet.viewport={0,0,1040,584,0,1};packet.scissor={0,0,1040,584};
    packet.vertices.resize(4*packet.stride);
    for(uint32_t corner=0;corner<4;++corner) {
        const std::array<float,7> vertex={corner&1?1.f:-1.f,corner&2?1.f:-1.f,depth,color[0],color[1],color[2],color[3]};
        std::memcpy(packet.vertices.data()+corner*packet.stride,vertex.data(),packet.stride);
    }
    packet.indices={0,1,2,2,1,3};packet.color_write_mask=15;
    const auto depth_control=state.rb_depthcontrol,color_control=state.rb_colorcontrol,blend=state.rb_blendcontrol[0];
    packet.depth_test=depth_control&2;packet.depth_write=depth_control&4;packet.depth_compare=compare(depth_control>>4&7);
    if(color_control&8) return;
    packet.blend=true;
    packet.color_blend={factor(blend&31),factor(blend>>8&31),operation(blend>>5&7)};
    packet.alpha_blend={factor(blend>>16&31),factor(blend>>24&31),operation(blend>>21&7)};
    const auto path=std::filesystem::path(REXCVAR_GET(native_title_live_directory))/
        ("frame-"+std::to_string(packet.frame_id)+"-draw-"+std::to_string(packet.draw_id)+".ntp");
    PublishPacket(packet,path,save_title_packet);frame_draws.back().file=path.filename().string();
    if(!CompactNativeMeasurementDiagnostics())REXLOG_INFO("native fullscreen color: published frame={} order={} rgba={},{},{},{} depth={} blend={:08X} provenance={}",
        packet.frame_id,packet.draw_id,color[0],color[1],color[2],color[3],depth,blend,
        guest_copy_ok?"synchronous_guest_copy":retained_ok?"retained_staging":"fresh_staging");
}
void PublishLivePacket(PendingTitleUiDraw& pending,uint32_t allocation,std::optional<TitleOperationIdentity> operation) noexcept {
    if(!NativeTitleLiveEnabled() || !pending.pre_submit_requested || !allocation) return;
    try {
        std::lock_guard lock(mutex);
        try {VerifyTitleFrame(pending.title_frame.device,pending.title_frame);}
        catch(const std::exception& e) {
            pending.packet.reset();
            REXLOG_WARN("native title draw: pre-submit rejected {}",e.what());
        }
        if(REXCVAR_GET(native_title_allocation_order) && (!operation || operation->frame!=pending.title_frame))
            throw Error(ErrorCode::invalid_input,"CPU UI allocation interval unavailable");
        const bool rejected=!pending.packet || !pending.pre_submit_verified;
        size_t bytes=rejected?0:pending.packet->vertices.size();
        if(!rejected)for(const auto& texture:pending.packet->textures) bytes+=texture.rgba.size();
        if(live_count>=512 || bytes>128*1024*1024-live_bytes)
            throw Error(ErrorCode::backpressure,"Live title handoff capacity");
        const uint32_t physical=(allocation&0x1ffffffe)+(((allocation>>20)+512)&0x1000);
        auto& entries=live_pending[physical];
        entries.emplace_back();
        if(rejected) {
            entries.back().rejected=true;++live_count;
            REXLOG_WARN("native title draw: retained rejected pre-submit allocation={:08X}",physical);
            return;
        }
        if(REXCVAR_GET(native_title_allocation_order))pending.packet->draw_id=operation->order;
        entries.back().operation=operation;
        pending.packet->resource_generation=++live_generation;
        if(CpuFrameAssemblyEnabled()) {
            if(!operation)throw Error(ErrorCode::invalid_input,"CPU frame UI allocation unavailable");
            StageCpuFramePacket(*operation,TitleCpuPacketRole::ui,std::make_shared<const DrawPacket>(*pending.packet));
        }
        if(!CompactNativeMeasurementDiagnostics())REXLOG_INFO("native title draw: publication generation={} source=pre_submit verified=true device={:08X} present_count={}",
            live_generation,pending.title_frame.device,pending.title_frame.present_count);
        entries.back().title_frame=pending.title_frame;
        entries.back().fetch=pending.fetch;entries.back().packet=std::move(*pending.packet);
        pending.packet.reset();pending.packet_transferred=true;++live_count;live_bytes+=bytes;
    } catch(const std::exception& e) {RecordMarkedSceneFailure("gpu_join",e);
        REXLOG_WARN("native live handoff: rejected {}",e.what());}
}
void CaptureGpuJoinedUi(const rex::graphics::NativeGuestOutputProbeContext& context) {
    if(gpu_join_ui_captured>=256 || !material_capture_frame || context.current_frame!=material_capture_frame ||
       postfx_scenes_captured<15 || context.current_indexed || context.current_primitive_type!=13 ||
       !context.current_index_count || context.current_index_count%4 || context.current_index_count>128 ||
       context.current_geometry.vertex_binding_count!=1 ||
       context.current_geometry.vertex_fetch_constants[0]!=95 || context.current_textures.used_fetch_mask!=1 ||
       context.current_vertex_ucode_hash!=0xDD3D2FB34BD5D585ull ||
       context.current_pixel_ucode_hash!=0x9567C79307ACC6F5ull ||
       !context.read_current_vertex_state || !context.gamma_ramp_256_valid) return;
    const size_t vertex_count=context.current_index_count;
    const size_t vertex_bytes=vertex_count*28;
    if(context.current_geometry.vertex_size_bytes[0]<vertex_bytes) return;
    rex::graphics::NativeGuestVertexPayload payload{};
    const bool fresh=context.current_vertex_payload_capture_serial && context.read_current_vertex_payload &&
        vertex_bytes<=sizeof(payload.bytes) &&
        context.read_current_vertex_payload(context.command_context,&payload);
    std::vector<uint8_t> raw(vertex_bytes);
    const bool guest_copy=!fresh && ReadSceneGeometry(reinterpret_cast<void*>(1),
        context.current_geometry.vertex_guest_bases[0],raw.data(),raw.size());
    if(fresh) std::copy_n(payload.bytes,vertex_bytes,raw.data());
    if((!fresh && !guest_copy) || (fresh &&
       (payload.draw_serial!=context.current_vertex_payload_capture_serial || !payload.write_seq)) ||
       (fresh && (payload.size_bytes!=vertex_bytes || payload.stride_bytes!=28 ||
        payload.vertex_count!=vertex_count || payload.fetch_constant!=95 || payload.endian!=2 ||
        payload.guest_base!=context.current_geometry.vertex_guest_bases[0])))
        throw Error(ErrorCode::invalid_input,"GPU-joined UI payload proof");
    const uint32_t requested[]={154,255};rex::graphics::NativeGuestVertexState state{};
    if(!context.read_current_vertex_state(context.command_context,requested,std::size(requested),&state) ||
       state.constant_count!=2 || state.constant_indices[0]!=154 || state.constant_indices[1]!=255 ||
       state.rb_color_mask>15 || state.resolution_scale[0]!=1 || state.resolution_scale[1]!=1)
        throw Error(ErrorCode::invalid_input,"GPU-joined UI state proof");
    if(guest_copy) {
        std::vector<uint8_t> stable(vertex_bytes);
        if(!ReadSceneGeometry(reinterpret_cast<void*>(1),context.current_geometry.vertex_guest_bases[0],stable.data(),stable.size()) ||
           stable!=raw)
            throw Error(ErrorCode::invalid_input,"GPU-joined UI stable copy proof");
    }
    const auto compare=[](uint32_t raw) {
        switch(raw) {case 7:return DrawPacket::Compare::always;case 1:return DrawPacket::Compare::less;
        case 3:return DrawPacket::Compare::less_equal;case 4:return DrawPacket::Compare::greater;}
        throw Error(ErrorCode::unsupported,"GPU-joined UI comparison");
    };
    const auto factor=[](uint32_t raw) {
        switch(raw) {case 0:return DrawPacket::BlendFactor::zero;case 1:return DrawPacket::BlendFactor::one;
        case 4:return DrawPacket::BlendFactor::source_color;case 5:return DrawPacket::BlendFactor::inverse_source_color;
        case 6:return DrawPacket::BlendFactor::source_alpha;case 7:return DrawPacket::BlendFactor::inverse_source_alpha;
        case 8:return DrawPacket::BlendFactor::destination_color;case 9:return DrawPacket::BlendFactor::inverse_destination_color;
        case 10:return DrawPacket::BlendFactor::destination_alpha;case 11:return DrawPacket::BlendFactor::inverse_destination_alpha;
        case 16:return DrawPacket::BlendFactor::source_alpha_saturate;}
        throw Error(ErrorCode::unsupported,"GPU-joined UI blend factor");
    };
    const auto operation=[](uint32_t raw) {
        switch(raw) {case 0:return DrawPacket::BlendOperation::add;case 1:return DrawPacket::BlendOperation::subtract;
        case 4:return DrawPacket::BlendOperation::reverse_subtract;case 2:return DrawPacket::BlendOperation::minimum;
        case 3:return DrawPacket::BlendOperation::maximum;}
        throw Error(ErrorCode::unsupported,"GPU-joined UI blend operation");
    };
    UiGeometry geometry;geometry.stride=28;geometry.vertices.resize(vertex_bytes);
    geometry.indices.reserve(vertex_count/4*6);
    for(uint32_t base=0;base<vertex_count;base+=4)
        for(const uint32_t index:{0u,1u,3u,3u,1u,2u}) geometry.indices.push_back(base+index);
    for(size_t offset=0;offset<vertex_bytes;offset+=4) {
        const auto* bytes=raw.data()+offset;
        const uint32_t word=uint32_t(bytes[0])<<24|uint32_t(bytes[1])<<16|uint32_t(bytes[2])<<8|bytes[3];
        std::memcpy(geometry.vertices.data()+offset,&word,4);
    }
    DrawPacket packet;bind_ui_geometry(packet,std::move(geometry));
    packet.width=1040;packet.height=584;packet.samples=2;
    packet.viewport={0,0,float(packet.width),float(packet.height),0,1};
    packet.ndc_scale={1,-1,1,0};packet.ndc_offset={1.f/packet.width,1.f/packet.height,0,0};
    packet.scissor={int32_t(state.scissor_offset[0]),int32_t(state.scissor_offset[1]),
        int32_t(state.scissor_offset[0]+state.scissor_extent[0]),
        int32_t(state.scissor_offset[1]+state.scissor_extent[1])};
    packet.scissor[0]=std::clamp(packet.scissor[0],0,int32_t(packet.width));
    packet.scissor[1]=std::clamp(packet.scissor[1],0,int32_t(packet.height));
    packet.scissor[2]=std::clamp(packet.scissor[2],packet.scissor[0],int32_t(packet.width));
    packet.scissor[3]=std::clamp(packet.scissor[3],packet.scissor[1],int32_t(packet.height));
    packet.vertex_constants.resize(256);std::copy_n(state.constant_bits[0],4,packet.vertex_constants[154].begin());
    std::copy_n(state.constant_bits[1],4,packet.vertex_constants[255].begin());
    std::array<uint32_t,6> fetch{};std::copy_n(context.current_textures.fetch_dwords[0],6,fetch.begin());
    packet.textures.push_back(copy_title_texture(fetch,
        [](void*,uint32_t address,void* out,size_t size){return Read(reinterpret_cast<void*>(1),address,out,size);},nullptr));
    const auto depth=state.rb_depthcontrol,color=state.rb_colorcontrol,blend=state.rb_blendcontrol[0];
    packet.depth_test=depth&2;packet.depth_write=depth&4;packet.depth_compare=compare(depth>>4&7);
    packet.alpha_test=color&8;packet.alpha_compare=compare(color&7);
    packet.alpha_reference=std::bit_cast<float>(state.rb_alpha_ref_bits);
    packet.blend=true;packet.color_write_mask=uint8_t(state.rb_color_mask);
    packet.color_blend={factor(blend&31),factor(blend>>8&31),operation(blend>>5&7)};
    packet.alpha_blend={factor(blend>>16&31),factor(blend>>24&31),operation(blend>>21&7)};
    bind_prepared_title_ui_shaders(packet,context.current_vertex_ucode_hash,context.current_pixel_ucode_hash,
        REXCVAR_GET(native_title_shader_directory));
    packet.frame_id=context.current_frame;packet.draw_id=gpu_order;packet.resource_generation=++live_generation;
    std::copy_n(context.gamma_ramp_256,packet.gamma_ramp_256.size(),packet.gamma_ramp_256.begin());
    validate_packet(packet,false);
    const auto name="frame-"+std::to_string(packet.frame_id)+"-draw-"+std::to_string(packet.draw_id)+".ntp";
    PublishPacket(packet,std::filesystem::path(REXCVAR_GET(native_title_live_directory))/name,save_title_packet);
    frame_draws.back().file=name;++gpu_join_ui_captured;
    if(!CompactNativeMeasurementDiagnostics())REXLOG_INFO("native GPU-joined UI: published frame={} order={} generation={} exact_staging=true",
        packet.frame_id,packet.draw_id,packet.resource_generation);
}
void StopNativeTitleCapture(uint64_t boundary_frame) {
    live_finished=true;
    // Dump beside the transport summary: "memfd_packets=0" needs the site census standing
    // next to it to say which of the four producers never fired.
    REXLOG_INFO("native close site census: bind_ok={} presentation_ran={} consume_calls={} consume_close={} "
        "consume_empty={} presentation_close={} presentation_empty={} return_calls={} return_close={} "
        "return_empty={} publish_calls={} publish_ok={} no_op_calls={} no_op_unrequested={} no_op_no_assembly={} no_op_compared={}",
        title_close_sites.bind_ok.load(),title_close_sites.presentation_ran.load(),
        title_close_sites.consume_calls.load(),title_close_sites.consume_close.load(),
        title_close_sites.consume_empty.load(),title_close_sites.presentation_close.load(),
        title_close_sites.presentation_empty.load(),title_close_sites.return_calls.load(),
        title_close_sites.return_close.load(),title_close_sites.return_empty.load(),
        title_close_sites.publish_calls.load(),title_close_sites.publish_ok.load(),
        title_close_sites.no_op_calls.load(),title_close_sites.no_op_unrequested.load(),
        title_close_sites.no_op_no_assembly.load(),title_close_sites.no_op_compared.load());
    {
        std::string recorded,verified;
        for(size_t i=0;i<title_close_sites.no_op_recorded.size();++i) {
            const auto r=title_close_sites.no_op_recorded[i].load(),v=title_close_sites.no_op_verified[i].load();
            if(!r && !v)continue;
            recorded+=std::to_string(i)+":"+std::to_string(r)+" ";
            verified+=std::to_string(i)+":"+std::to_string(v)+" ";
        }
        REXLOG_INFO("native no-op reason census: recorded=[{}] verified=[{}]",recorded,verified);
    }
    // An identity write/close failure still runs the normal owned shutdown;
    // its separate failure marker makes this acknowledgement non-certifying.
    StopTitleOutputIdentity();
    ReportSceneInputs();
    FlushCpuOperations();
    {std::lock_guard lock(cpu_frame_mutex);cpu_frames=TitleCpuFrames{};}
    {std::lock_guard lock(emission_mutex);allocation_order.clear();}
    {std::lock_guard lock(mutex);live_pending.clear();live_clears.clear();live_indexed_pending.clear();cpu_resolve_pending.clear();last_cpu_resolve.reset();postfx_resolve_history={};postfx_resolve_oracles.clear();postfx_producer_oracles.clear();postfx_inputs_pending.clear();postfx_input_bytes=0;last_cpu_clear.reset();clear_no_ops.clear();
     live_indexed_count=live_clear_count=live_count=live_bytes=0;}
    const auto root=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path();
    const auto pending=root/"native-capture-stopped.pending";
    {std::ofstream out(pending,std::ios::trunc);out<<boundary_frame<<'\n';
     if(!out)throw Error(ErrorCode::submit,"Native capture stop acknowledgement");}
    std::filesystem::rename(pending,root/"native-capture-stopped");
    const auto transport_pending=root/"native-packet-transport-summary.pending";
    {std::ofstream out(transport_pending,std::ios::trunc);out<<"memfd_packets="<<fd_packets_published.load()
        <<" file_fallbacks="<<packet_file_fallbacks.load()<<'\n';if(!out)throw Error(ErrorCode::submit,"Native packet transport summary");}
    std::filesystem::rename(transport_pending,root/"native-packet-transport-summary");
}
void FailAndStopTitleOutputIdentity(const std::exception& error,uint64_t boundary_frame) noexcept {
    // Stack unwinding has released the callback's frame/packet locks. Invalidate
    // before cleanup: even an I/O failure while stopping must not leave a flushed
    // row selectable by the SDK's subsequent post-publication observer.
    FailTitleOutputIdentity(error);
    try {StopNativeTitleCapture(boundary_frame);}
    catch(...) {
        // StopTitleOutputIdentity can report its own failure but never calls
        // StopNativeTitleCapture, so cleanup does not recursively re-enter here.
        // A missing stop acknowledgement remains a failure for the harness.
        try {REXLOG_WARN("native output identity: owned cleanup failed after callback rejection");}
        catch(...) {}
    }
}
bool NativeTitleGpuJoin(const rex::graphics::NativeGuestOutputProbeContext& original_context,void*) noexcept {
    auto context=original_context;
    try {ObserveNativeCapturePose(context);}
    catch(...) {
        std::lock_guard lock(capture_pose_mutex);
        capture_pose_gate.Invalidate(context.current_frame);
        capture_scene_frame.store(0,std::memory_order_release);
    }
    if(!NativeTitleLiveEnabled() || live_finished) return false;
    live_gpu_frame.store(context.current_frame,std::memory_order_release);
    try {
        if(!CheckTitleOutputIdentityCapability()) {
            StopNativeTitleCapture(context.current_frame);return false;
        }
        RecordTitlePoseCameraWitness(original_context);
        // A stopped consumer must release this draw immediately. Waiting for a
        // new frame can strand the producer behind thousands of socket retries.
        const auto done=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path()/"live-complete.json";
        if(native_consumer_exited.load() || std::filesystem::exists(done) || std::filesystem::exists(done.parent_path()/"live-stop.json")) {
            StopNativeTitleCapture(context.current_frame);
            return false;
        }
        const bool presentation=context.backend==rex::graphics::NativeGuestOutputBackend::kVulkan &&
            !context.current_draw_valid && !context.current_draw_prepare && !context.current_transfer_valid &&
            context.command_context && context.clear_guest_output && context.resolve_draw_shaders;
        const auto pose_allows_source_pair=[&] {
            std::lock_guard lock(capture_pose_mutex);
            return capture_pose_gate.AllowsCapture(context.current_frame);
        };
        const bool watching_scene_pair=REXCVAR_GET(native_title_live_scene_pair_gate) &&
           marked_scene_pair_watch_active.load(std::memory_order_acquire) &&
           !marked_scene_gate_active.load(std::memory_order_acquire) &&
           !marked_scene_waiting_for_boundary.load(std::memory_order_acquire);
        if(!watching_scene_pair)marked_scene_pair_pose_join.Reset();
        const bool matching_scene_pair=watching_scene_pair && context.current_draw_valid &&
           native_scene_pair_triggers_capture(context.current_vertex_ucode_hash,context.current_pixel_ucode_hash,
               context.current_textures.used_fetch_mask,context.current_primitive_type,context.current_indexed,
               context.current_geometry.vertex_binding_count,
               REXCVAR_GET(native_title_live_scene_pair_gate_target),context.current_index_count);
        if(matching_scene_pair) {
            marked_scene_pair_vertex=context.current_vertex_ucode_hash;
            marked_scene_pair_pixel=context.current_pixel_ucode_hash;
            marked_scene_pair_texture_mask=context.current_textures.used_fetch_mask;
        }
        // F114 precedes the first A564/83ED witness in the retained scene.
        // ObserveNativeCapturePose above may qualify that same frame later;
        // do not require the source pair itself to occur after the skater.
        if(watching_scene_pair && marked_scene_pair_pose_join.Observe(
               context.current_frame,matching_scene_pair,pose_allows_source_pair()) &&
           (REXCVAR_GET(native_title_live_scene_pair_delay_frames)==0 ||
            !marked_scene_pair_triggered.exchange(true,std::memory_order_acq_rel))) {
            pose_witness_gate_frame.store(context.current_frame,std::memory_order_release);
            REXLOG_INFO("native scene pair gate: frame={} vertex={:016X} pixel={:016X} fetch_mask={:04X}",
                context.current_frame,marked_scene_pair_vertex,marked_scene_pair_pixel,
                marked_scene_pair_texture_mask);
            const auto delay=std::min(REXCVAR_GET(native_title_live_scene_pair_delay_frames),120u);
            if(delay) {
                const auto boundary=native_scene_pair_delayed_boundary(context.current_frame,delay);
                marked_scene_pair_delayed_frame.store(boundary,std::memory_order_release);
                REXLOG_INFO("native scene pair gate: deferred boundary_frame={} delay={}",boundary,delay);
            } else ArmNativeSceneCaptureAfterMark("source-pair");
        }
        if(presentation) {
            auto delayed=marked_scene_pair_delayed_frame.load(std::memory_order_acquire);
            if(delayed && context.current_frame>=delayed &&
               marked_scene_pair_delayed_frame.compare_exchange_strong(delayed,0,std::memory_order_acq_rel)) {
                REXLOG_INFO("native scene pair gate: delayed arm boundary_frame={} source_frame={}",
                    context.current_frame,pose_witness_gate_frame.load(std::memory_order_acquire));
                ArmNativeSceneCaptureAfterMark("source-pair");
            }
        }
        if(presentation && marked_scene_waiting_for_boundary.exchange(false,std::memory_order_acq_rel)) {
            const auto minimum=native_scene_frame_after_mark_floor(context.current_frame,
                REXCVAR_GET(native_title_live_scene_post_mark_min_frame));
            // A mark deliberately begins a new capture lifetime in the middle
            // of a running title. Drop pre-gate close and packet cohorts before
            // CPU tracking is armed; the two-frame lead repopulates both from
            // one coherent presentation interval.
            {
                std::lock_guard lock(frame_close_mutex);
                frame_close_join=TitleFrameCloseJoin{};
                frame_close_failed=false;
            }
            {
                std::lock_guard lock(cpu_frame_mutex);
                cpu_frames=TitleCpuFrames{};
            }
            marked_minimum_scene_frame.store(minimum,std::memory_order_release);
            marked_scene_gate_active.store(true,std::memory_order_release);
            REXLOG_INFO("native scene mark gate: boundary_frame={} armed_frame={}",context.current_frame,minimum);
        }
        bool marked_boundary_closed_prior=false;
        if(native_scene_boundary_closes_prior_frame(
               marked_scene_gate_active.load(std::memory_order_acquire),presentation,
               context.current_frame,gpu_frame,!frame_draws.empty(),gpu_frame_closed)) {
            REXLOG_INFO("native scene mark gate: closing prior_frame={} at boundary_frame={} draws={}",
                gpu_frame,context.current_frame,frame_draws.size());
            FinishLiveFrame();gpu_frame_closed=true;marked_boundary_closed_prior=true;
            if(!RecordTitleOutputSwap(context,gpu_frame,gpu_order,!frame_draws.empty())) {
                StopNativeTitleCapture(context.current_frame);return false;
            }
            std::optional<TitleFrameCloseJoin::Status> waiting;
            const auto close=FrameBoundary([&](auto& join)->std::optional<TitleFrameClose> {
                if(!CpuFrameRequested(gpu_frame))return {};
                auto result=join.consumed(gpu_frame,gpu_order);
                if(!result)waiting=join.status(gpu_frame);
                return result;});
            if(waiting)RecordMarkedSceneCloseWait(gpu_frame,context.current_frame,*waiting);
            if(close)PublishFrameClose(*close);
        }
        if(context.current_frame>=EffectiveMinimumSceneFrame()) MaybeStartNativeCoordinator();
        const auto renderer_request=std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path()/"native-renderer-request";
        if(std::filesystem::exists(renderer_request) && !renderer_started.load()) StartNativeTitleRendererImpl();
        if(context.current_draw_prepare) {PrepareTitleIndexed(context);return false;}
        const bool full=REXCVAR_GET(native_title_live_full_pass) &&
            context.current_frame>=EffectiveMinimumSceneFrame();
        if(full && gpu_frame!=context.current_frame) {
            if(gpu_frame && !frame_draws.empty() && !gpu_frame_closed) {
                if(!marked_scene_gate_active.load(std::memory_order_acquire))
                    throw Error(ErrorCode::invalid_input,"Missing oracle presentation boundary");
                REXLOG_INFO("native scene mark gate: discarded incomplete frame={} draws={}",gpu_frame,frame_draws.size());
            }
            ResetSceneCaptureForNextFrame(context.current_frame);
            frame_draws.clear();last_scene_transfer.reset();gpu_frame=context.current_frame;gpu_order=0;gpu_frame_closed=false;
            frame_suppression={};frame_suppression.frame=gpu_frame;
            frame_takeover={REXCVAR_GET(native_title_live_takeover),CurrentTakeoverMarker()};
        }
        if(full && context.current_transfer_valid) {
            FrameDraw transfer{};transfer.order=++gpu_order;transfer.transfer="edram_copy_resolve";
            frame_draws.push_back(std::move(transfer));
#if defined(REX_NATIVE_GUEST_TRANSFER_STATE_VERSION) && REX_NATIVE_GUEST_TRANSFER_STATE_VERSION >= 1
            FogTransferOracle oracle{gpu_frame,gpu_order,context.current_transfer_written_address,context.current_transfer_written_length,{}};
            constexpr auto capacity=sizeof(context.current_transfer_register_indices)/sizeof(context.current_transfer_register_indices[0]);
            for(uint32_t i=0;i<context.current_transfer_register_count && i<capacity;++i)
                oracle.registers.emplace(context.current_transfer_register_indices[i],context.current_transfer_register_words[i]);
            BindCpuResolve(oracle);last_scene_transfer=std::move(oracle);
#endif
            if(REXCVAR_GET(native_title_scene_inputs) && gpu_order<=4096 && !CompactNativeMeasurementDiagnostics()) {
#if defined(REX_NATIVE_GUEST_TRANSFER_STATE_VERSION) && REX_NATIVE_GUEST_TRANSFER_STATE_VERSION >= 1
                std::ofstream out(std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path()/"scene-transfer-oracle.jsonl",std::ios::app);
                constexpr auto capacity=sizeof(context.current_transfer_register_indices)/sizeof(context.current_transfer_register_indices[0]);
                out<<"{\"frame\":"<<gpu_frame<<",\"order\":"<<gpu_order<<",\"execution_registers\":"<<(context.current_transfer_register_count==capacity?"true":"false")<<",\"registers\":[";
                for(size_t i=0;i<context.current_transfer_register_count && i<capacity;++i) {
                    if(i)out<<',';out<<'['<<context.current_transfer_register_indices[i]<<','<<context.current_transfer_register_words[i]<<']';
                }
                out<<"],\"written_address\":"<<context.current_transfer_written_address<<",\"written_length\":"<<context.current_transfer_written_length<<"}\n";
#endif
            }
            return false;
        }
        if(!context.current_draw_valid) {
            // v308 supplies these capabilities only from IssueSwap's output
            // refresh callback. Empty draw/prepare/transfer contexts are not
            // interpreted as presentation by their absence alone.
            //
            // The guard below is a six-term conjunction and the close that factory never
            // produces lives inside it. When it declines, say which term declined: a frame
            // whose presentation block never runs is indistinguishable in the transport from
            // one whose close was refused, and only one of those is a transport question.
            {
                // Five counters, because "the presentation block never ran" has five different
                // causes and the transport cannot tell them apart. `full` is the live-pass
                // switch, `!current_draw_valid` is this branch's own entry, and the last three
                // separate "the guard declined" from "the guard passed and the close that
                // followed was refused" - the recorder only speaks in the last case.
                static std::atomic_uint64_t calls{0},entries{0},invalid{0},invalid_full{0},declines{0},ran{0};
                ++calls;
                if(!context.current_draw_valid) {
                    ++invalid;
                    const bool backend_vulkan=context.backend==rex::graphics::NativeGuestOutputBackend::kVulkan;
                    const bool guard=!marked_boundary_closed_prior && backend_vulkan && context.command_context &&
                        context.clear_guest_output && context.resolve_draw_shaders;
                    if(full)++invalid_full;
                    if(full && !guard) {
                        if(declines.fetch_add(1)<32)
                            REXLOG_INFO("native presentation decline: frame={} gpu_frame={} marked_closed_prior={} "
                                "backend_vulkan={} command_context={} clear_guest_output={} resolve_draw_shaders={} "
                                "frame_draws={}",
                                context.current_frame,gpu_frame,marked_boundary_closed_prior,backend_vulkan,
                                bool(context.command_context),bool(context.clear_guest_output),
                                bool(context.resolve_draw_shaders),frame_draws.size());
                    }
                    if(full && guard)++ran;
                    if(entries.fetch_add(1)<8)
                        REXLOG_INFO("native presentation entry: frame={} full={} guard={} invalid_total={}",
                            context.current_frame,full,guard,invalid.load());
                } else if(full) {
                    if(calls.load()%4096==0)
                        REXLOG_INFO("native presentation census: calls={} invalid={} invalid_full={} declines={} ran={}",
                            calls.load(),invalid.load(),invalid_full.load(),declines.load(),ran.load());
                }
            }
            if(full && !marked_boundary_closed_prior &&
               context.backend==rex::graphics::NativeGuestOutputBackend::kVulkan &&
               context.command_context && context.clear_guest_output && context.resolve_draw_shaders) {
                if(gpu_frame_closed) {
                    const Error error(ErrorCode::invalid_input,"Duplicate oracle presentation boundary");
                    if(TitleOutputIdentitySelected(gpu_frame) && !frame_draws.empty()) {
                        FailTitleOutputIdentity(error);StopNativeTitleCapture(context.current_frame);return false;
                    }
                    throw error;
                }
                FinishLiveFrame();gpu_frame_closed=true;
                if(!RecordTitleOutputSwap(context,gpu_frame,gpu_order,!frame_draws.empty())) {
                    StopNativeTitleCapture(context.current_frame);return false;
                }
                // The presentation site is the one that actually produces a close, and it
                // used to return a bare nullopt with no record. Reuse the mark gate's
                // recorder so a frame that does not close says which of the join's terms was
                // short - frames, active, completed, present, has_key - instead of leaving
                // `memfd_packets=0` to be explained by inference.
                std::optional<TitleFrameCloseJoin::Status> waiting;
                ++title_close_sites.presentation_ran;
                const auto close=FrameBoundary([&](auto& join)->std::optional<TitleFrameClose> {
                    if(!CpuFrameRequested(gpu_frame)){waiting=join.status(gpu_frame);return {};}
                    ++title_close_sites.consume_calls;
                    auto result=join.consumed(gpu_frame,gpu_order);
                    if(result){++title_close_sites.consume_close;} else {++title_close_sites.consume_empty;waiting=join.status(gpu_frame);}
                    return result;});
                if(close){++title_close_sites.presentation_close;} else {++title_close_sites.presentation_empty;}
                if(waiting)RecordMarkedSceneCloseWait(gpu_frame,context.current_frame,*waiting);
                if(close){++title_close_sites.publish_calls;PublishFrameClose(*close);++title_close_sites.publish_ok;}
            }
            return false;
        }
        if(full && gpu_frame_closed)throw Error(ErrorCode::invalid_input,"Draw after oracle presentation boundary");
        current_draw_packet_owned=false;
        current_draw_no_op_owned=false;
        current_draw_publish_calls=0;current_draw_publish_frame=0;current_draw_publish_order=0;
        current_draw_publish_requested=false;current_draw_publish_gpu_frame=0;current_draw_publish_gpu_order=0;
        current_draw_authorise_gpu_frame=0;current_draw_authorise_gpu_order=0;
        if(full) {
            if(frame_draws.size()>=4096) throw Error(ErrorCode::backpressure,"Live frame draw budget");
            FrameDraw draw{};
            draw.order=++gpu_order;draw.oracle=context.current_vertex_payload_capture_serial;
            draw.primitive=context.current_primitive_type;draw.count=context.current_index_count;
            draw.bindings=context.current_geometry.vertex_binding_count;draw.base=context.current_geometry.vertex_guest_bases[0];
            draw.indexed=context.current_indexed;draw.vertex_shader=context.current_vertex_ucode_hash;draw.pixel_shader=context.current_pixel_ucode_hash;
#ifdef REX_NATIVE_GUEST_ORDERED_DRAW_TOKEN_VERSION
            draw.scene_token=context.current_ordered_draw_token;
#endif
            draw.scene_inputs_enabled=REXCVAR_GET(native_title_scene_inputs);
            draw.index_element_size=context.current_index_element_size;draw.index_base=context.current_geometry.index_guest_base;
            draw.index_size=context.current_geometry.index_size_bytes;draw.texture_mask=context.current_textures.used_fetch_mask;
            for(uint32_t binding=0;binding<4;++binding) {
                draw.vertex_fetch[binding]=context.current_geometry.vertex_fetch_constants[binding];
                draw.vertex_base[binding]=context.current_geometry.vertex_guest_bases[binding];
                draw.vertex_size[binding]=context.current_geometry.vertex_size_bytes[binding];
            }
            for(uint32_t fetch=0;fetch<32;++fetch) for(uint32_t word=0;word<6;++word)
                draw.textures[fetch][word]=context.current_textures.fetch_dwords[fetch][word];
#if defined(REX_NATIVE_GUEST_VERTEX_PROBE_DIAGNOSTIC_VERSION) && REX_NATIVE_GUEST_VERTEX_PROBE_DIAGNOSTIC_VERSION==1
            // Retain SDK draw evidence before any title-side join can reject.
            draw.raw_sq_vs_const=original_context.current_vertex_probe_diagnostic.raw_sq_vs_const;
            draw.vertex_probe_zero_request_failure=
                original_context.current_vertex_probe_diagnostic.zero_request_failure;
#endif
            frame_draws.push_back(std::move(draw));
        }
        CpuAllocationJoin allocation_join(original_context,full);
        if(!full && allocation_join.owned && allocation_join.owned->operation.entry==0x823BA7D8) {
            // Drain prewarm clear generations with their consumed allocation;
            // an older same-address snapshot must not survive into full capture.
            std::lock_guard lock(mutex);
            auto it=live_clears.find(allocation_join.owned->base);
            if(it!=live_clears.end() && !it->second.empty() &&
               it->second.front().operation==allocation_join.owned->operation) {
                it->second.pop_front();--live_clear_count;
                if(it->second.empty())live_clears.erase(it);
            }
        }
        CpuPostfxJoin postfx_join(original_context,full);
        SceneInputScope scene_inputs(original_context,full?gpu_order:0);
        if(full)frame_draws.back().scene_input_joined=bool(scene_inputs.owned);
        if(scene_inputs.owned) {
            context.current_geometry=scene_inputs.geometry;
            context.current_textures=scene_inputs.textures;
            context.current_primitive_type=scene_inputs.owned->primitive;
            context.current_index_count=scene_inputs.owned->index_count;
            context.current_index_element_size=scene_inputs.owned->index_element;
            context.read_current_vertex_state=ReadSceneVertexState;
            context.read_current_pixel_constants=ReadScenePixelConstants;
            if(const auto& shaders=scene_inputs.owned->shaders) {
                context.current_vertex_ucode_hash=shaders->vertex.source_hash;
                // A mode5 stage has no guest pixel source. Preserve the raw
                // retained oracle hash only in the untouched frame census.
                context.current_pixel_ucode_hash=shaders->pixel.source_hash;
            }
        }
        if(full && original_context.read_current_vertex_state) {
            rex::graphics::NativeGuestVertexState state{};
            if(original_context.read_current_vertex_state(original_context.command_context,nullptr,0,&state)) {
                frame_draws.back().vertex_state_probe=true;
                auto& draw=frame_draws.back();draw.color_mask=state.rb_color_mask;draw.depth_control=state.rb_depthcontrol;
                draw.color_target=state.rb_color_info[0];draw.depth_target=state.rb_depth_info;draw.surface=state.rb_surface_info;
                draw.unconditional=state.unconditional;
                // This is attachment-only evidence. Original query and other
                // nonattachment effects still execute on the reference path.
                draw.attachment_inert=state.rb_color_mask==0 && !(state.rb_depthcontrol&5u);
            }
        }
        if(full) {AuditSceneGeometry(context);CensusSceneCandidate(context);CensusAlternateAtmosphere(context);}
        if(full) CaptureFirstScene(context);
        if(full) CaptureConstantColorScene(context);
        if(full) CaptureFirstTexturedScene(context);
        if(full) CaptureDepthScene(context);
        if(full) CaptureEnvironmentScene(context);
        if(full) CaptureGroundScene(context);
        if(full) CaptureShadowLayeredScene(context);
        if(full) CaptureGameplayTexturedScene(context);
        if(full) CaptureFirstMaterialScene(context);
        if(full) CaptureSkyScene(context);
        if(full) CaptureAtmosphereScene(context);
        if(full) CapturePostfxScene(context);
        if(full) JoinTitleClear(context);
        if(full) JoinTitleIndexed(context);
        if(full) CaptureFullscreenColor(context);
        // Clear and indexed joins establish ownership before this point.
        // Non-indexed UI ownership is established below only after its FIFO,
        // shader, texture and optional fresh-staging identities all agree.
        const bool native_full_frame_draw=full && !current_draw_no_op_owned &&
            NativeFullFrameTakeoverCandidate(context,gpu_order);
        const bool native_ui_order=gpu_order && gpu_order<4096;
        const bool native_indexed_ui=full && context.current_indexed && native_ui_order &&
            context.current_vertex_ucode_hash==0xDD3D2FB34BD5D585ull &&
            context.current_pixel_ucode_hash==0x9567C79307ACC6F5ull && !frame_draws.back().file.empty();
        if(full && (native_indexed_ui || native_full_frame_draw || !frame_draws.back().clear.empty())) {
            const bool clear=!frame_draws.back().clear.empty();
            const auto role=clear?SuppressionRole::clear:native_indexed_ui?SuppressionRole::ui:
                context.current_primitive_type==8?SuppressionRole::postfx:SuppressionRole::scene;
            const bool suppress=NativeTakeoverAllows(clear,native_indexed_ui || native_full_frame_draw,gpu_order);
            // The marker owns only its explicitly declared preceding clear;
            // other reference-path clears are outside that ownership claim.
            if(!clear || (frame_takeover.marker.clear && gpu_order+1==frame_takeover.marker.first))
                frame_suppression.record(role,suppress);
            if(!suppress) {
                // A candidate the marker does not own. It is counted, so the coverage proof will
                // report a gap, and naming it is the only way to say which side is short: the
                // marker's range comes from the title graph's validated scene..ui path, while
                // `NativeFullFrameTakeoverCandidate` is a predicate on shader identity with no
                // range in it at all. Those are two descriptions of one set, and this line says
                // where they disagree.
                static uint32_t gaps=0;
                const auto m=frame_takeover.marker;
                // `NativeTakeoverAllows` has two paths and they ask different questions. The CPU
                // path consults no marker at all - it wants a requested takeover, a non-clear
                // owned draw, order==current_order and an owned packet - and `order` and
                // `current_order` are the same variable there, so it reduces to packet ownership.
                // Naming only the marker's terms said "another frame" for gaps that path never
                // looks at, which is how I came to guard on a condition the suppression does not
                // use and zeroed every candidate in the frame.
                const bool cpu=CpuFrameAssemblyEnabled();
                const bool owned_draw=native_indexed_ui||native_full_frame_draw;
                const char* why=cpu?(!frame_takeover.requested?"cpu: takeover not requested":
                        clear?"cpu: this is a clear":
                        !owned_draw?"cpu: not a candidate for takeover":
                        !current_draw_packet_owned?"cpu: packet not owned":
                        "cpu: no term explains this")
                    :(!frame_takeover.requested?"takeover not requested":
                        !m.valid()?"marker absent or out of range":
                        m.frame!=gpu_frame?"marker is another frame":
                        (clear||owned_draw)?"order outside the marker range":
                        "neither clear nor a full-frame candidate");
                if(gaps++<256)REXLOG_INFO("native title takeover gap: {} frame={} order={} marker=[{},{}] "
                    "marker_frame={} requested={} clear={} owned={} packet_owned={} ui={} role={} "
                    "vertex={:016x} pixel={:016x} primitive={} indexed={} bindings={} fetch_mask={:#x} "
                    "element={} count={} pub_calls={} pub={}/{} pub_requested={} pub_gpu={}/{} "
                    "authorise_gpu={}/{}",
                    why,gpu_frame,gpu_order,m.first,m.last,m.frame,frame_takeover.requested,clear,
                    owned_draw,current_draw_packet_owned,native_indexed_ui,static_cast<unsigned>(role),
                    context.current_vertex_ucode_hash,context.current_pixel_ucode_hash,
                    context.current_primitive_type,context.current_indexed,
                    context.current_geometry.vertex_binding_count,context.current_textures.used_fetch_mask,
                    context.current_index_element_size,context.current_index_count,
                    current_draw_publish_calls,current_draw_publish_frame,current_draw_publish_order,
                    current_draw_publish_requested,current_draw_publish_gpu_frame,
                    current_draw_publish_gpu_order,current_draw_authorise_gpu_frame,
                    current_draw_authorise_gpu_order);
            }
            if(suppress) {
                const char* kind=clear?"clear":"draw";
                RecordSuppression(kind,gpu_frame,gpu_order);
                if(!CompactNativeMeasurementDiagnostics())REXLOG_INFO("native title takeover: suppressed {} frame={} order={}",kind,gpu_frame,gpu_order);
                return true;
            }
        }
        if(context.current_indexed || context.current_primitive_type!=13 || context.current_geometry.vertex_binding_count!=1) return false;
        std::optional<LiveEntry> entry;
        {
            std::lock_guard lock(mutex);
            auto found=live_pending.find(context.current_geometry.vertex_guest_bases[0]);
            if(found!=live_pending.end() && !found->second.empty()) {
                entry=std::move(found->second.front());found->second.pop_front();
                if(found->second.empty()) live_pending.erase(found);
                --live_count;live_bytes-=entry->packet.vertices.size();
                for(const auto& texture:entry->packet.textures) live_bytes-=texture.rgba.size();
            }
        }
        if(!entry) {
            // The title allocation FIFO is authoritative when it owns this
            // draw. A second GPU capture would invent another generation for
            // the same frame/order. Use this diagnostic capture only when no
            // title packet exists; a rejected title join must remain rejected.
            if(full) try {CaptureGpuJoinedUi(context);}
            catch(const std::exception& e) {
                std::ofstream out(std::filesystem::path(REXCVAR_GET(native_title_live_directory)).parent_path()/"gpu-ui-error.log",std::ios::app);
                out<<context.current_frame<<' '<<gpu_order<<' '<<e.what()<<'\n';
            }
            return false;
        }
        if(entry->rejected)throw Error(ErrorCode::invalid_input,"Title pre-submit preparation rejected this allocation");
        auto& packet=entry->packet;
        if(packet.vertex_shader.source_hash!=context.current_vertex_ucode_hash ||
           packet.pixel_shader.source_hash!=context.current_pixel_ucode_hash ||
           packet.vertices.size()!=size_t(context.current_index_count)*packet.stride)
            throw Error(ErrorCode::invalid_input,"Live draw allocation identity mismatch");
        for(size_t stage=0;stage<packet.textures.size();++stage)
            if(std::memcmp(entry->fetch[stage].data(),context.current_textures.fetch_dwords[stage],24))
                throw Error(ErrorCode::invalid_input,"Live texture selection mismatch");
        // Fresh staging is checked whenever available. The selected attachment
        // oracle requires it; subsequent owned draws use their FIFO allocation
        // identity plus exact selected shader and texture descriptors.
        rex::graphics::NativeGuestVertexPayload payload{};
        const bool fresh=context.current_index_count==4 && context.current_vertex_payload_capture_serial &&
            context.read_current_vertex_payload && context.read_current_vertex_payload(context.command_context,&payload);
        if(!fresh && !full) return false;
        if(fresh) {
            if(payload.draw_serial!=context.current_vertex_payload_capture_serial || payload.size_bytes!=packet.vertices.size() ||
               payload.stride_bytes!=packet.stride || payload.endian!=2)
                throw Error(ErrorCode::invalid_input,"Live staging shape mismatch");
            for(size_t i=0;i<packet.vertices.size();++i)
                if(payload.bytes[i^3]!=packet.vertices[i]) throw Error(ErrorCode::invalid_input,"Live staging bytes mismatch");
        }
        if(full && REXCVAR_GET(native_title_allocation_order)) {
            if(!entry->operation || !active_allocated_operation ||
               *entry->operation!=active_allocated_operation->operation ||
               packet.draw_id!=CpuAllocatedPacketOrder(gpu_order))
                throw Error(ErrorCode::invalid_input,"CPU UI packet allocation identity/order differs");
        } else packet.draw_id=full?gpu_order:payload.draw_serial;
        packet.frame_id=context.current_frame;
        if(full) {
            if(!context.gamma_ramp_256_valid) throw Error(ErrorCode::invalid_input,"Live UI presentation gamma ramp missing");
            if(!std::equal(packet.gamma_ramp_256.begin(),packet.gamma_ramp_256.end(),context.gamma_ramp_256))
                throw Error(ErrorCode::invalid_input,"Title-owned gamma differs from GPU oracle");
            if(!CompactNativeMeasurementDiagnostics())REXLOG_INFO("native title gamma: verified frame={} order={} generation={} source=cpu_table",
                packet.frame_id,packet.draw_id,packet.resource_generation);
        }
        {std::lock_guard lock(mutex);JoinTitleFrame(entry->title_frame,packet.frame_id,packet.draw_id,packet.resource_generation);}
        const auto name=full?("frame-"+std::to_string(packet.frame_id)+"-draw-"+std::to_string(packet.draw_id)+".ntp"):
            ("title-"+std::to_string(packet.draw_id)+".ntp");
        const auto path=std::filesystem::path(REXCVAR_GET(native_title_live_directory))/name;
        const bool accepted=PublishPacket(packet,path,save_title_packet);
        if(full) frame_draws.back().file=name;
        if(!CompactNativeMeasurementDiagnostics())REXLOG_INFO("native live handoff: {} frame={} serial={} generation={} bytes={} path={}",
            accepted?(CpuFrameAssemblyEnabled()?"compared":"published"):"not_requested",
            packet.frame_id,packet.draw_id,packet.resource_generation,packet.vertices.size(),path.string());
        if(full && native_ui_order) {
            const bool suppress=NativeTakeoverAllows(false,true,gpu_order);
            frame_suppression.record(SuppressionRole::ui,suppress);
            if(suppress) {
                RecordSuppression("draw",gpu_frame,gpu_order);
                if(!CompactNativeMeasurementDiagnostics())REXLOG_INFO("native title takeover: suppressed draw frame={} order={}",gpu_frame,gpu_order);
                return true;
            }
        }
    } catch(const std::exception& e) {
        if(REXCVAR_GET(native_title_output_identity))FailAndStopTitleOutputIdentity(e,context.current_frame);
        REXLOG_WARN("native live handoff: rejected {}",e.what());
    } catch(...) {
        // Preserve the prior noexcept behavior for an unknown exception when
        // identity capture is disabled; opted-in failures end their capture.
        if(!REXCVAR_GET(native_title_output_identity))std::terminate();
        class UnknownCallbackError final : public std::exception {
            const char* what() const noexcept override {return "Unknown native output callback failure";}
        } error;
        FailAndStopTitleOutputIdentity(error,context.current_frame);
    }
    return false;
}
}
std::optional<uint64_t> thps::native_renderer::NativeTitleOutputCaptureCohort(
    uint64_t output_swap_serial) noexcept {
    // The observer runs after this producer's publication. No mailbox/UI
    // thread reads this non-atomic lifetime or attempts to reselect a cohort.
    if(!REXCVAR_GET(native_title_output_identity) || live_finished.load(std::memory_order_acquire))return {};
    return title_output_identity.capture_cohort(output_swap_serial);
}
void thps::native_renderer::ResetNativeCapturePose(float x,float y,float z) noexcept {
    capture_pose_active.store(false,std::memory_order_release);
    std::lock_guard lock(capture_pose_mutex);
    capture_pose_gate.Disable();
    try {
        std::array<float,3> camera{};
        std::array<float,9> basis{};
        if(!ParseCapturePoseFloats(REXCVAR_GET(native_capture_pose_camera),camera)||
           !ParseCapturePoseFloats(REXCVAR_GET(native_capture_pose_basis),basis)||
           !capture_pose_gate.Reset({x,y,z},camera,basis)) {
            REXLOG_WARN("native capture pose: disabled; finite target, expected camera XYZ and nonzero model basis rows are required");
            return;
        }
        REXLOG_INFO("native capture pose: reset target={},{},{} expected_camera={} expected_basis={} required_frames={}",
            x,y,z,CapturePoseFloats(camera),CapturePoseFloats(basis),CapturePoseGate::kRequiredFrames);
        capture_pose_active.store(true,std::memory_order_release);
    } catch(...) {capture_pose_gate.Disable();}
}
bool thps::native_renderer::NativeCapturePoseReady() noexcept {
    if(!capture_pose_active.load(std::memory_order_acquire))return false;
    std::lock_guard lock(capture_pose_mutex);
    return capture_pose_gate.ready();
}
bool thps::native_renderer::NativeCaptureSceneReady() noexcept {
    if(!REXCVAR_GET(native_title_pose_witness))return false;
    const auto observed=capture_scene_frame.load(std::memory_order_acquire);
    const auto current=capture_latest_gpu_frame.load(std::memory_order_acquire);
    return CaptureSceneWitnessRecent(observed,current);
}
void thps::native_renderer::ArmNativeSceneCaptureAfterMark(std::string_view name) {
    const auto observed=live_gpu_frame.load(std::memory_order_acquire);
    if(REXCVAR_GET(native_title_live_scene_pair_gate) && name!="source-pair") {
        marked_scene_pair_watch_active.store(true,std::memory_order_release);
        REXLOG_INFO("native scene pair gate: watching after '{}' observed_frame={}",name,observed);
        return;
    }
    marked_scene_waiting_for_boundary.store(true,std::memory_order_release);
    REXLOG_INFO("native scene mark gate: '{}' observed_frame={} waiting_for_boundary=true",name,observed);
}
extern "C" REX_FUNC(sub_823B52A0) {
    const auto operation_device=ctx.r3.u32,operation_caller=uint32_t(ctx.lr),operation_words=ctx.r4.u32;
    if(operation_caller==0x823BCE94) {
        const auto& route_path=REXCVAR_GET(native_title_resolve_route_probe_path);
        const bool arm_source1=REXCVAR_GET(native_title_live_source1_mark);
        if(arm_source1 || !route_path.empty()) {
            try {
                const auto source=thps::native_renderer::Word(uint64_t(ctx.r1.u32)+124);
                const auto frame=thps::native_renderer::live_gpu_frame.load(std::memory_order_acquire);
                if(!route_path.empty()) {
                    static std::mutex route_mutex;
                    static uint64_t last_source1=UINT64_MAX,last_heartbeat=UINT64_MAX;
                    std::lock_guard lock(route_mutex);
                    if(source==1 ? frame!=last_source1 : frame/100!=last_heartbeat) {
                        std::ofstream out(route_path,std::ios::app);
                        if(out) {
                            out<<frame<<' '<<source<<' '<<ctx.r19.u32<<'\n';
                            if(source==1)last_source1=frame;
                            else last_heartbeat=frame/100;
                        }
                    }
                }
                if(arm_source1 && source==1 &&
                   frame>=REXCVAR_GET(native_title_live_source1_min_frame)) {
                    static std::atomic_bool source1_mark_armed=false;
                    if(!source1_mark_armed.exchange(true,std::memory_order_acq_rel))
                        thps::native_renderer::ArmNativeSceneCaptureAfterMark("source1-resolve");
                }
            } catch(const std::exception&) {
                // A malformed guest pointer must not alter the original call.
            }
        }
    }
    // Owner-source call 823B40B4 follows dirty/default state emission and
    // precedes VB allocation and draw-command construction for this scope.
    auto* pending=thps::native_renderer::NativeTitleDrawScope::Claim(ctx.r3.u32,uint32_t(ctx.lr),ctx.r4.u32,ctx.r5.u32,ctx.r1.u32);
    if(pending) thps::native_renderer::PrepareNativeTitleDraw(ctx.r3.u32,*pending);
    const auto clear=thps::native_renderer::PrepareTitleClear(ctx);
    auto resolve=thps::native_renderer::PrepareCpuResolve(ctx);
    auto* postfx=thps::native_renderer::NativePostfxScope::claim(ctx.r3.u32,ctx.r1.u32,uint32_t(ctx.lr),ctx.r4.u32,ctx.r5.u32);
    if(postfx)thps::native_renderer::PrepareCpuPostfx(ctx.r3.u32,*postfx);
    __imp__sub_823B52A0(ctx,base);
    thps::native_renderer::ObserveCpuAllocation(operation_device,operation_caller,ctx.r3.u32!=0);
    const auto allocated=thps::native_renderer::PublishCpuAllocation(operation_device,operation_caller,ctx.r3.u32,operation_words);
    if(postfx)thps::native_renderer::PublishCpuPostfx(*postfx,allocated,ctx.r3.u32);
    if(resolve) thps::native_renderer::PublishCpuResolve(std::move(*resolve),ctx.r3.u32);
    if(clear) thps::native_renderer::PublishTitleClear(*clear,ctx.r3.u32,allocated);
    if(pending) {
        pending->allocation_succeeded=ctx.r3.u32!=0;
        thps::native_renderer::PublishLivePacket(*pending,ctx.r3.u32,allocated);
    }
}
extern "C" REX_FUNC(sub_823BB778) {
    thps::native_renderer::CpuOperationScope operation(ctx,0x823BB778);
    thps::native_renderer::ReportIndexedConstantAudit(ctx.r3.u32);
    const auto present=thps::native_renderer::BeginTitlePresent(ctx.r3.u32,uint32_t(ctx.lr));
    // Retain the complete owner routine: swap emission, flush, EDRAM retrain,
    // buffer acquire, fence wait and present counter update. A throw/unwind
    // does not publish a successful CPU return.
    __imp__sub_823BB778(ctx,base);
    operation.returned();
    if(present)thps::native_renderer::EndTitlePresent(*present);
    operation.finish();thps::native_renderer::FlushCpuOperations();
}
extern "C" REX_FUNC(sub_823BA7D8) {
    thps::native_renderer::CpuOperationScope operation(ctx,0x823BA7D8);
    thps::native_renderer::TitleClearScope scope(ctx.r3.u32,ctx.r1.u32,ctx.r4.u32,ctx.r8.u32);
    __imp__sub_823BA7D8(ctx,base);
    operation.returned();
}
extern "C" REX_FUNC(sub_82359E88) {
#if defined(THPS_PERF_DIAGNOSTICS)
    // One definition for this address, doing both jobs: the census body that used to be its own
    // `REX_HOOK_RAW` and the stale-nested-state-flag fix below.
    thps::d3d_census::hook_sub_82359E88(ctx,base);
#endif
    const uint32_t object=ctx.r3.u32;
    const uint32_t state=object?REX_LOAD_U32(object+20):0;
    const uint32_t flags=state?REX_LOAD_U32(state+304):0;
    if(state && (flags&0x200u)) {
        const uint32_t owner=REX_LOAD_U32(state+300);
        const uint32_t nested=owner?REX_LOAD_U32(owner+4):0;
        if(!nested) {
            static std::atomic<bool> reported=false;
            if(!reported.exchange(true,std::memory_order_relaxed))
                REXLOG_WARN("native title state: cleared stale 82359E88 nested-state flag");
            REX_STORE_U32(state+304,flags&~0x200u);
        }
    }
    __imp__sub_82359E88(ctx,base);
}
#if !defined(THPS_NATIVE_REPLACEMENT)
// Provided by `title_replacement_hooks.cpp` when the native replacement path is compiled, which is
// the product build. This copy carries the capture scopes and is the diagnostic build's.
extern "C" REX_FUNC(sub_823B4710) {
#if defined(THPS_PERF_DIAGNOSTICS)
    // The census body first, in the place its own `REX_HOOK_RAW` occupied. It notes the draw and
    // emits the ordered-draw token; when `guest_d3d_suppress_draws` is set it asks for the guest
    // call to be skipped, which is what its early `return` used to mean. Suppressing skips the
    // capture around the call too, because there is no call to capture.
    if(thps::d3d_census::hook_sub_823B4710(ctx,base))return;
#endif
    thps::native_renderer::CpuOperationScope operation(ctx,0x823B4710);
    const uint32_t device=ctx.r3.u32;
    const auto scene_token=thps::native_renderer::BeginSceneInputs(ctx,base);
    thps::native_renderer::ScenePreparationScope scene_preparation(scene_token);
    const auto constants=thps::native_renderer::BeginIndexedConstantAudit(ctx.r3.u32);
    auto owned=thps::native_renderer::BeginTitleIndexed(ctx);
    if(owned) thps::native_renderer::PublishTitleIndexed(std::move(*owned));
    __imp__sub_823B4710(ctx,base);
    operation.returned();
    if(constants)thps::native_renderer::FinishIndexedConstantAudit(*constants);
    thps::native_renderer::EndSceneInputs(ctx,base,device,scene_token);
}
extern "C" REX_FUNC(sub_823C1C98) {
    const uint32_t shader=ctx.r3.u32,destination=ctx.r4.u32,variant=ctx.r7.u32,caller=uint32_t(ctx.lr);
    __imp__sub_823C1C98(ctx,base);
    thps::native_renderer::FinalizeSceneVertexShader(shader,destination,variant,caller);
}
extern "C" REX_FUNC(sub_823C1B28) {
    thps::native_renderer::ObserveDirty(ctx.r3.u32,ctx.r4.u64,ctx.r5.u32,ctx.r6.u32);
    __imp__sub_823C1B28(ctx,base);
}
extern "C" REX_FUNC(sub_823C26D8) {
    thps::native_renderer::ObserveDefaults(ctx.r3.u32,ctx.r4.u32,ctx.r5.u32);
    __imp__sub_823C26D8(ctx,base);
}

extern "C" REX_FUNC(sub_823C1788) {
#if defined(THPS_PERF_DIAGNOSTICS)
    thps::d3d_census::hook_sub_823C1788(ctx,base);
#endif
    thps::native_renderer::ObserveRaster(ctx.r3.u32,ctx.r4.u64,ctx.r5.u32,ctx.r6.u32);
    __imp__sub_823C1788(ctx,base);
}

extern "C" REX_FUNC(sub_823C50B8) {
    using namespace thps::native_renderer;
    const auto device=ctx.r3.u32,source=ctx.r4.u32;
    const auto token=BeginGamma(device);
    std::optional<TitleGammaRamp> ramp;
    if(token)try {ramp=copy_title_gamma(source,Read,nullptr);}
    catch(const std::exception& e) {REXLOG_WARN("native title gamma: rejected {}",e.what());}
    __imp__sub_823C50B8(ctx,base);
    FinishGamma(device,token,std::move(ramp));
}
extern "C" REX_FUNC(sub_823C5198) {
    const auto device=ctx.r3.u32;
    const auto token=thps::native_renderer::BeginGamma(device);
    __imp__sub_823C5198(ctx,base);
    thps::native_renderer::FinishGamma(device,token,{});
}

extern "C" REX_FUNC(sub_823B6618) {
    const auto device=ctx.r3.u32;
    const std::array<uint32_t,4> bounds={ctx.r4.u32,ctx.r5.u32,ctx.r6.u32,ctx.r7.u32};
    const auto mode=thps::native_renderer::WindowMode(device);
    __imp__sub_823B6618(ctx,base);
    thps::native_renderer::ObserveWindow(device,bounds,mode);
}

extern "C" REX_FUNC(sub_823B3DF8) {
    thps::native_renderer::CpuOperationScope operation(ctx,0x823B3DF8);
    __imp__sub_823B3DF8(ctx,base);
    operation.returned();
}

extern "C" REX_FUNC(sub_823B4308) {
#if defined(THPS_PERF_DIAGNOSTICS)
    if(thps::d3d_census::hook_sub_823B4308(ctx,base))return;
#endif
    thps::native_renderer::CpuOperationScope operation(ctx,0x823B4308);
    __imp__sub_823B4308(ctx,base);
    operation.returned();
}
#endif  // !THPS_NATIVE_REPLACEMENT

extern "C" REX_FUNC(sub_823BA238) {
    thps::native_renderer::CpuOperationScope operation(ctx,0x823BA238);
    __imp__sub_823BA238(ctx,base);
    operation.returned();
}

extern "C" REX_FUNC(sub_823BC4B8) {
#if defined(THPS_PERF_DIAGNOSTICS)
    thps::d3d_census::hook_sub_823BC4B8(ctx,base);
#endif
    thps::native_renderer::CpuOperationScope operation(ctx,0x823BC4B8);
    __imp__sub_823BC4B8(ctx,base);
    operation.returned();
}

extern "C" REX_FUNC(sub_823C8D28) {
    thps::native_renderer::CpuOperationScope operation(ctx,0x823C8D28);
    __imp__sub_823C8D28(ctx,base);
    operation.returned();
}
