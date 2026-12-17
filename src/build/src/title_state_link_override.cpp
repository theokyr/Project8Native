#include "resource_retirement_trace.h"
#include "camera_assignment_capture.h"
#include "fixed_iteration_runtime.h"
#include "main_iteration_termination.h"
#include "retail_capture_ui.h"
#include "deterministic_guest_delta_runtime.h"
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
#include "main_iteration_phase_runtime.h"
#include "task_dispatch_census_runtime.h"
#include "main_owner_callback_census_runtime.h"
#include "main_owner_message_census_runtime.h"
#include "render_handoff_census_runtime.h"
#include "render_job_range_census_runtime.h"
#include "fixed_iteration_input_runtime.h"
#include "core_physics_clock_runtime.h"
#include "core_displacement_census_runtime.h"
#include "collision_query_census_runtime.h"
#include "triangle_primitive_census_runtime.h"
#include "collector_publication_census_runtime.h"
#include "query_consumption_census_runtime.h"
#include "collector_writer_census_runtime.h"
#include "collector_orientation_census_runtime.h"
#include "core_reconstruction_census_runtime.h"
REX_EXTERN(__imp__sub_820DA1A8);
REX_EXTERN(__imp__sub_82453BE0);
REX_EXTERN(__imp__sub_8245E280);
REX_EXTERN(__imp__sub_82200FD0);
REX_EXTERN(__imp__sub_820E5048);
REX_EXTERN(__imp__sub_8221BC60);
REX_EXTERN(__imp__sub_8248D6B8);
REX_EXTERN(__imp__sub_82458198);
REX_EXTERN(__imp__sub_824A5C08);
REX_EXTERN(__imp__sub_824A4C30);
REX_EXTERN(__imp__sub_820F6978);
#include "physics_sibling_clock_runtime.h"
#include "rotation_matrix_census_runtime.h"
#include "finalizer_matrix_census_runtime.h"
#include "matrix_writer_window_runtime.h"
REX_EXTERN(__imp__sub_820FD300);
REX_EXTERN(__imp__sub_820CE408);
REX_EXTERN(__imp__sub_820CD950);
REX_EXTERN(__imp__sub_82113C28);
REX_EXTERN(__imp__sub_821F0860);
REX_EXTERN(__imp__sub_821F0338);
REX_EXTERN(__imp__sub_823602F8);
REX_EXTERN(__imp__sub_8235E308);
REX_EXTERN(__imp__sub_8235C798);
REX_EXTERN(__imp__sub_8235C590);
REX_EXTERN(__imp__sub_8235A888);
REX_EXTERN(__imp__sub_8235A878);
REX_EXTERN(__imp__sub_822367D8);
REX_EXTERN(__imp__sub_82237818);
REX_EXTERN(__imp__sub_82233F28);
REX_EXTERN(__imp__sub_822380D8);
REX_EXTERN(__imp__sub_82141998);
REX_EXTERN(__imp__sub_823ABCE8);
REX_EXTERN(__imp__sub_8221E440);
REX_EXTERN(__imp__sub_820FC990);
REX_EXTERN(__imp__sub_820D7C08);
#endif
#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
#include "retail_ui_probe_log.h"
#endif
#include "camera_collector_capture.h"
#include "camera_lifecycle_capture.h"
#include "camera_registry_producer_capture.h"
#include "frontend_readiness_witness_capture.h"
#include "loading_screen_transition_capture.h"
#include "level_launch_capture.h"
#include "level_launch_followup_capture.h"
#include "level_launch_core_capture.h"
#include "level_launch_v55_branch_capture.h"
#include "main_handoff_capture.h"
#include "main_loop_lifetime_capture.h"
#include "main_tail_task_visit_capture.h"
#include "manager_slot_transfer_v56.h"
#include "notify_bail_done_v58_capture.h"
#include "restart_level_v57_request.h"
#include "dispatch_window_v73_probe.h"
#include "movie_updater_capture.h"
#include "pause_setter_capture.h"
#include "skater_lifetime_capture.h"
#include "title_state_hooks.h"
#include "viewport_registry_membership_v59.h"
#include "producer_allocator_capture_v63.h"
#include "thp8_seed_guest_load.h"
#include "native_exit.h"
#include "native_exit_guest.h"
#include "guest_call.h"
#include "live_pc_sampler.h"
#include "native_runtime_core.h"
#include "guest_critical_region.h"
#include "irql_gate.h"
#include "device_idle_signal.h"

#include "native_presenter_lifetime.h"

#include <chrono>
#include <thread>


#include <rex/hook.h>
#include <rex/cvar.h>
#include <rex/audio/downmix.h>
#include <rex/memory.h>
#include <rex/ppc.h>
#include <rex/system/function_dispatcher.h>
#include <rex/runtime.h>

#include "device_bind_sync.h"
#include "job_arena.h"
#include "guest_clear_color.h"
#include "ui_atlas_probe.h"
#include "ui_batch_snapshot.h"
#include "ui_state_probe.h"
#include "ui_texture_object.h"
#include "menu_draw_census.h"
#include "job_history.h"
#include "queued_present_fifo.h"
#include "render_pass_manager.h"
#include "ring_registration.h"
#include <rex/system/mmio_handler.h>
REX_EXTERN(__imp__sub_8235CBC0);
#include <rex/ppc/stack.h>
#include <rex/system/thread_state.h>
#include <rex/system/xthread.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <atomic>
#include <vector>
#include <cstring>

// C++ linkage matches the declaration emitted by [[entrypoint.midasm_hook]].
void ThpsP8JobDrainTerminationSafePoint() {
  thps8::main_iteration::CheckJobDrainTermination<rex::system::XThread>();
}

void ThpsP8CoreStateSelector(PPCRegister &component, PPCRegister &selector) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::core_clock::runtime::ObserveStateSelector(component.u32, selector.u32);
#else
  (void)component;
  (void)selector;
#endif
}



void ThpsP8RenderHandoffSnapshotBegin(PPCRegister &sp, PPCRegister &dst, PPCRegister &src, PPCRegister &bytes, PPCRegister &lock, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::render_handoff::runtime::SnapshotCopyBegin(sp.u32, dst.u32, src.u32, bytes.u32, lock.u32, fpscr.csr);
#else
  (void)sp; (void)dst; (void)src; (void)bytes; (void)lock; (void)fpscr;
#endif
}

void ThpsP8RenderHandoffSnapshotCommit(PPCRegister &sp, PPCRegister &global_base, PPCRegister &value, PPCRegister &lock, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::render_handoff::runtime::SnapshotCopyCommit(sp.u32, global_base.u32, value.u32, lock.u32, fpscr.csr);
#else
  (void)sp; (void)global_base; (void)value; (void)lock; (void)fpscr;
#endif
}

void ThpsP8RenderHandoffSnapshotAdoptBegin(PPCRegister &sp, PPCRegister &dst, PPCRegister &src, PPCRegister &bytes, PPCRegister &global_base, PPCRegister &lock, PPCRegister &active, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::render_handoff::runtime::AdoptionCopyBegin(sp.u32, dst.u32, src.u32, bytes.u32, global_base.u32, lock.u32, active.u32, fpscr.csr);
#else
  (void)sp; (void)dst; (void)src; (void)bytes; (void)global_base; (void)lock; (void)active; (void)fpscr;
#endif
}

void ThpsP8RenderHandoffSnapshotAdoptCommit(PPCRegister &sp, PPCRegister &active, PPCRegister &zero, PPCRegister &lock, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::render_handoff::runtime::AdoptionCopyCommit(sp.u32, active.u32, zero.u32, lock.u32, fpscr.csr);
#else
  (void)sp; (void)active; (void)zero; (void)lock; (void)fpscr;
#endif
}

void ThpsP8RenderHandoffListBegin(PPCRegister &sp, PPCRegister &manager, PPCRegister &head, PPCRegister &zero, PPCRegister &lock, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::render_handoff::runtime::ListCopyBegin(sp.u32, manager.u32, head.u32, zero.u32, lock.u32, fpscr.csr);
#else
  (void)sp; (void)manager; (void)head; (void)zero; (void)lock; (void)fpscr;
#endif
}

void ThpsP8NoteRenderListPublished();   // native_runtime_core.cpp: guest_main_publish_wait_on=1's wake
void ThpsP8RenderHandoffListCommit(PPCRegister &sp, PPCRegister &manager, PPCRegister &head, PPCRegister &lock, PPCFPSCRRegister &fpscr) {
  ThpsP8NoteRenderListPublished();
#if defined(THPS_RESOURCE_RETIREMENT_DIAGNOSTICS)
  thps::retirement_trace::Record(thps::retirement_trace::Op::ListPublished, sp.u32, manager.u32, head.u32);
#endif
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::render_handoff::runtime::ListCopyCommit(sp.u32, manager.u32, head.u32, lock.u32, fpscr.csr);
#else
  (void)sp; (void)manager; (void)head; (void)lock; (void)fpscr;
#endif
}

void ThpsP8RenderHandoffListTakeBegin(PPCRegister &sp, PPCRegister &manager, PPCRegister &head, PPCRegister &zero, PPCRegister &lock, PPCFPSCRRegister &fpscr) {
#if defined(THPS_RESOURCE_RETIREMENT_DIAGNOSTICS)
  thps::retirement_trace::Record(thps::retirement_trace::Op::ListTakeBegin, sp.u32, manager.u32, head.u32);
#endif
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::render_handoff::runtime::TakeCopyBegin(sp.u32, manager.u32, head.u32, zero.u32, lock.u32, fpscr.csr);
#else
  (void)sp; (void)manager; (void)head; (void)zero; (void)lock; (void)fpscr;
#endif
}

void ThpsP8NoteRenderListTaken();   // guest_ring_wait.h: guest_ring_wait_await_take's wake
void ThpsP8RenderHandoffListTakeCommit(PPCRegister &sp, PPCRegister &manager, PPCRegister &zero, PPCRegister &lock, PPCFPSCRRegister &fpscr) {
  ThpsP8NoteRenderListTaken();
#if defined(THPS_RESOURCE_RETIREMENT_DIAGNOSTICS)
  thps::retirement_trace::Record(thps::retirement_trace::Op::ListTakeCommit, sp.u32, manager.u32);
#endif
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::render_handoff::runtime::TakeCopyCommit(sp.u32, manager.u32, zero.u32, lock.u32, fpscr.csr);
#else
  (void)sp; (void)manager; (void)zero; (void)lock; (void)fpscr;
#endif
}

void ThpsP8RenderHandoffAllocatorRotate(PPCRegister &allocator, PPCRegister &newslot, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::render_handoff::runtime::AllocatorReuse(allocator.u32, newslot.u32, fpscr.csr);
#else
  (void)allocator; (void)newslot; (void)fpscr;
#endif
}

void ThpsP8RenderHandoffAllocatorDestroy(PPCRegister &allocator, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::render_handoff::runtime::AllocatorInvalidate(allocator.u32, 1, fpscr.csr);
#else
  (void)allocator; (void)fpscr;
#endif
}

void ThpsP8RenderHandoffAllocatorInitialize(PPCRegister &allocator, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::render_handoff::runtime::AllocatorInvalidate(allocator.u32, 2, fpscr.csr);
#else
  (void)allocator; (void)fpscr;
#endif
}

void ThpsP8RenderJobRangeAllocateBegin(PPCRegister &sp, PPCRegister &allocator, PPCRegister &requested, PPCRegister &alignment, PPCRegister &manager, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::render_job_range::runtime::AllocateBegin(sp.u32, allocator.u32, requested.u32, alignment.u32, manager.u32, fpscr.csr, &sp);
#else
  (void)sp; (void)allocator; (void)requested; (void)alignment; (void)manager; (void)fpscr;
#endif
}

void ThpsP8RenderJobRangeReserved(PPCRegister &sp, PPCRegister &allocator, PPCRegister &returned, PPCRegister &rounded, PPCRegister &oldcursor, PPCRegister &newcursor, PPCRegister &slot_bytes, PPCRegister &total, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::render_job_range::runtime::Reserved(sp.u32, allocator.u32, returned.u32, rounded.u32, oldcursor.u32, newcursor.u32, slot_bytes.u32, total.u32, fpscr.csr, &sp);
#else
  (void)sp; (void)allocator; (void)returned; (void)rounded; (void)oldcursor; (void)newcursor; (void)slot_bytes; (void)total; (void)fpscr;
#endif
}

void ThpsP8RenderJobRangeAllocated(PPCRegister &sp, PPCRegister &returned, PPCRegister &manager, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::render_job_range::runtime::Allocated(sp.u32, returned.u32, manager.u32, fpscr.csr, &sp);
#else
  (void)sp; (void)returned; (void)manager; (void)fpscr;
#endif
}

void ThpsP8RenderJobRangePublished(PPCRegister &sp, PPCRegister &job, PPCRegister &manager, PPCFPSCRRegister &fpscr) {
#if defined(THPS_RESOURCE_RETIREMENT_DIAGNOSTICS)
  thps::retirement_trace::Record(thps::retirement_trace::Op::JobPublished, sp.u32, job.u32, manager.u32);
#endif
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::render_job_range::runtime::Published(sp.u32, job.u32, manager.u32, fpscr.csr, &sp);
#else
  (void)sp; (void)job; (void)manager; (void)fpscr;
#endif
}

void ThpsP8RenderJobRangeRead(PPCRegister &sp, PPCRegister &job, PPCRegister &stack_cursor, PPCRegister &remaining, PPCRegister &manager, PPCRegister &active, PPCFPSCRRegister &fpscr) {
#if defined(THPS_RESOURCE_RETIREMENT_DIAGNOSTICS)
  thps::retirement_trace::Record(thps::retirement_trace::Op::JobRead, sp.u32, job.u32, manager.u32, remaining.u32);
#endif
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::render_job_range::runtime::Read(sp.u32, job.u32, stack_cursor.u32, remaining.u32, manager.u32, active.u32, fpscr.csr, &sp);
#else
  (void)sp; (void)job; (void)stack_cursor; (void)remaining; (void)manager; (void)active; (void)fpscr;
#endif
}

void ThpsP8RenderHandoffConsumerCall(PPCContext& ctx, std::uint8_t* base) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::render_handoff::runtime::ConsumerScope handoff(ctx);
  thps8::render_job_range::runtime::ConsumerScope job_range(ctx);
#endif
  __imp__sub_8235CBC0(ctx, base);
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  handoff.Complete(ctx);
#endif
}

void ThpsP8MainMessagePeer0Selected(PPCRegister &sp, PPCRegister &child, PPCRegister &peer, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::main_owner_message::runtime::Observe(thps8::main_owner_message::runtime::Phase::Selected, 0,
      sp.u32, child.u32, peer.u32, 0, 0, 0, fpscr.csr);
#else
  (void)sp; (void)child; (void)peer; (void)fpscr;
#endif
}

void ThpsP8MainMessagePeer0Prepared(PPCRegister &sp, PPCRegister &child, PPCRegister &destination, PPCRegister &source, PPCRegister &size, PPCRegister &size_register, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::main_owner_message::runtime::Observe(thps8::main_owner_message::runtime::Phase::Prepared, 0,
      sp.u32, child.u32, destination.u32, source.u32, size.u32, size_register.u32, fpscr.csr);
#else
  (void)sp; (void)child; (void)destination; (void)source; (void)size; (void)size_register; (void)fpscr;
#endif
}

void ThpsP8MainMessagePeer0Returned(PPCRegister &sp, PPCRegister &child, PPCRegister &size, PPCRegister &peer, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::main_owner_message::runtime::Observe(thps8::main_owner_message::runtime::Phase::Returned, 0,
      sp.u32, child.u32, size.u32, peer.u32, 0, 0, fpscr.csr);
#else
  (void)sp; (void)child; (void)size; (void)peer; (void)fpscr;
#endif
}

void ThpsP8MainMessagePeer0Reset(PPCRegister &sp, PPCRegister &child, PPCRegister &peer, PPCRegister &base_word, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::main_owner_message::runtime::Observe(thps8::main_owner_message::runtime::Phase::Reset, 0,
      sp.u32, child.u32, peer.u32, base_word.u32, 0, 0, fpscr.csr);
#else
  (void)sp; (void)child; (void)peer; (void)base_word; (void)fpscr;
#endif
}

void ThpsP8MainMessagePeer0Advance(PPCRegister &sp, PPCRegister &child, PPCRegister &cursor, PPCRegister &size, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::main_owner_message::runtime::Observe(thps8::main_owner_message::runtime::Phase::Advance, 0,
      sp.u32, child.u32, cursor.u32, size.u32, 0, 0, fpscr.csr);
#else
  (void)sp; (void)child; (void)cursor; (void)size; (void)fpscr;
#endif
}

void ThpsP8MainMessagePeer1Selected(PPCRegister &sp, PPCRegister &child, PPCRegister &peer, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::main_owner_message::runtime::Observe(thps8::main_owner_message::runtime::Phase::Selected, 1,
      sp.u32, child.u32, peer.u32, 0, 0, 0, fpscr.csr);
#else
  (void)sp; (void)child; (void)peer; (void)fpscr;
#endif
}

void ThpsP8MainMessagePeer1Prepared(PPCRegister &sp, PPCRegister &child, PPCRegister &destination, PPCRegister &source, PPCRegister &size, PPCRegister &size_register, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::main_owner_message::runtime::Observe(thps8::main_owner_message::runtime::Phase::Prepared, 1,
      sp.u32, child.u32, destination.u32, source.u32, size.u32, size_register.u32, fpscr.csr);
#else
  (void)sp; (void)child; (void)destination; (void)source; (void)size; (void)size_register; (void)fpscr;
#endif
}

void ThpsP8MainMessagePeer1Returned(PPCRegister &sp, PPCRegister &child, PPCRegister &size, PPCRegister &peer, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::main_owner_message::runtime::Observe(thps8::main_owner_message::runtime::Phase::Returned, 1,
      sp.u32, child.u32, size.u32, peer.u32, 0, 0, fpscr.csr);
#else
  (void)sp; (void)child; (void)size; (void)peer; (void)fpscr;
#endif
}

void ThpsP8MainMessagePeer1Reset(PPCRegister &sp, PPCRegister &child, PPCRegister &peer, PPCRegister &base_word, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::main_owner_message::runtime::Observe(thps8::main_owner_message::runtime::Phase::Reset, 1,
      sp.u32, child.u32, peer.u32, base_word.u32, 0, 0, fpscr.csr);
#else
  (void)sp; (void)child; (void)peer; (void)base_word; (void)fpscr;
#endif
}

void ThpsP8MainMessagePeer1Advance(PPCRegister &sp, PPCRegister &child, PPCRegister &cursor, PPCRegister &size, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::main_owner_message::runtime::Observe(thps8::main_owner_message::runtime::Phase::Advance, 1,
      sp.u32, child.u32, cursor.u32, size.u32, 0, 0, fpscr.csr);
#else
  (void)sp; (void)child; (void)cursor; (void)size; (void)fpscr;
#endif
}

void ThpsP8MainMessageHandlerPredicate(PPCRegister &sp, PPCRegister &mask,
    PPCRegister &flags, PPCRegister &handler, PPCRegister &message, PPCRegister &next,
    PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::main_owner_message::runtime::HandlerPredicate(sp.u32, mask.u32,
      flags.u32, handler.u32, message.u32, next.u32, fpscr.csr);
#else
  (void)sp; (void)mask; (void)flags; (void)handler; (void)message; (void)next; (void)fpscr;
#endif
}

void ThpsP8MainMessageHandlerUserdata(PPCRegister &sp, PPCRegister &userdata,
    PPCRegister &handler, PPCRegister &message, PPCRegister &next,
    PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::main_owner_message::runtime::HandlerUserdata(sp.u32, userdata.u32,
      handler.u32, message.u32, next.u32, fpscr.csr);
#else
  (void)sp; (void)userdata; (void)handler; (void)message; (void)next; (void)fpscr;
#endif
}

void ThpsP8MainMessageHandlerSelected(PPCRegister &sp, PPCRegister &argument,
    PPCRegister &handler, PPCRegister &target, PPCRegister &message, PPCRegister &next,
    PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::main_owner_message::runtime::HandlerSelected(sp.u32, argument.u32,
      handler.u32, target.u32, message.u32, next.u32, fpscr.csr);
#else
  (void)sp; (void)argument; (void)handler; (void)target; (void)message; (void)next; (void)fpscr;
#endif
}

void ThpsP8MainMessageHandlerReturned(PPCRegister &sp, PPCRegister &result,
    PPCRegister &message, PPCRegister &next, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::main_owner_message::runtime::HandlerReturned(sp.u32, result.u32,
      message.u32, next.u32, fpscr.csr);
#else
  (void)sp; (void)result; (void)message; (void)next; (void)fpscr;
#endif
}

void ThpsP8MainOwnerVirtual(PPCRegister &sp, PPCRegister &owner,
    PPCRegister &target, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::main_owner_callback::runtime::Virtual(sp.u32, owner.u32, target.u32, fpscr.csr);
#else
  (void)sp; (void)owner; (void)target; (void)fpscr;
#endif
}

void ThpsP8TaskDispatchSelected(PPCRegister &sp, PPCRegister &task,
    PPCRegister &target, PPCRegister &mask, PPCRegister &owner,
    PPCRegister &next_task, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::task_dispatch::runtime::Selected(sp.u32, task.u32, target.u32,
      mask.u32, owner.u32, next_task.u32, fpscr.csr);
#else
  (void)sp; (void)task; (void)target; (void)mask; (void)owner; (void)next_task; (void)fpscr;
#endif
}

void ThpsP8TaskDispatchReturned(PPCRegister &sp, PPCRegister &owner,
    PPCRegister &mask, PPCRegister &next_task, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::task_dispatch::runtime::Returned(sp.u32, owner.u32, mask.u32,
      next_task.u32, fpscr.csr);
#else
  (void)sp; (void)owner; (void)mask; (void)next_task; (void)fpscr;
#endif
}

void ThpsP8MatrixWriterDispatchBegin(PPCRegister &sp, PPCRegister &argument,
    PPCRegister &target, PPCRegister &component, PPCRegister &owner,
    PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::matrix_writer_window::runtime::DispatchBegin(
      sp.u32, argument.u32, target.u32, component.u32, owner.u32, fpscr.csr);
#else
  (void)sp; (void)argument; (void)target; (void)component; (void)owner; (void)fpscr;
#endif
}

void ThpsP8MatrixWriterDispatchReturn(PPCRegister &sp, PPCRegister &component,
    PPCRegister &owner, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::matrix_writer_window::runtime::DispatchReturn(
      sp.u32, component.u32, owner.u32, fpscr.csr);
#else
  (void)sp; (void)component; (void)owner; (void)fpscr;
#endif
}

void ThpsP8CollectorWriterArm(PPCRegister &sp, PPCRegister &query,
    PPCRegister &cache, PPCRegister &aggregate, PPCRegister &segment,
    PPCRegister &collector, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::collector_writer::runtime::Arm(sp.u32, query.u32, cache.u32,
      aggregate.u32, segment.u32, collector.u32, fpscr.csr);
#else
  (void)sp; (void)query; (void)cache; (void)aggregate; (void)segment;
  (void)collector; (void)fpscr;
#endif
}

void ThpsP8CollectorWriterScratch(PPCRegister &sp, PPCRegister &collector,
    PPCRegister &fraction, PPCRegister &hit, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::collector_writer::runtime::Scratch(
      sp.u32, collector.u32, fraction.u32, hit.u32, fpscr.csr);
  thps8::collector_orientation::runtime::Scratch(
      sp.u32, collector.u32, fraction.u32, hit.u32, fpscr.csr);
#else
  (void)sp; (void)collector; (void)fraction; (void)hit; (void)fpscr;
#endif
}

void ThpsP8CollectorOrientationType(PPCRegister &sp, PPCRegister &collector,
    PPCRegister &fraction, PPCRegister &hit, PPCRegister &record,
    PPCRegister &type, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::collector_orientation::runtime::Type(
      sp.u32, collector.u32, fraction.u32, hit.u32, record.u32, type.u32, fpscr.csr);
#else
  (void)sp; (void)collector; (void)fraction; (void)hit; (void)record; (void)type; (void)fpscr;
#endif
}

void ThpsP8CollectorOrientationDecision(PPCRegister &sp, PPCRegister &collector,
    PPCRegister &fraction, PPCRegister &hit, PPCRegister &dot,
    PPCRegister &threshold, PPCCRRegister &cr6, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::collector_orientation::runtime::Decision(
      sp.u32, collector.u32, fraction.u32, hit.u32, dot.u64, threshold.u64,
      cr6.raw(), fpscr.csr);
#else
  (void)sp; (void)collector; (void)fraction; (void)hit; (void)dot; (void)threshold;
  (void)cr6; (void)fpscr;
#endif
}

void ThpsP8QueryConsumption(PPCRegister &sp, PPCRegister &query,
    PPCRegister &cache, PPCRegister &scalar, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::query_consumption::runtime::Consumed(
      sp.u32, query.u32, cache.u32, scalar.u64, fpscr.csr);
  thps8::collector_writer::runtime::Consumed(
      sp.u32, query.u32, cache.u32, fpscr.csr);
#else
  (void)sp; (void)query; (void)cache; (void)scalar; (void)fpscr;
#endif
}

void ThpsP8CoreReconstructionSeed(PPCRegister &sp, PPCRegister &component,
    PPCRegister &destination, PPCRegister &matrix, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::core_reconstruction::runtime::Seed(
      sp.u32, component.u32, destination.u32, matrix.u32, fpscr.csr);
  thps8::matrix_writer_window::runtime::ReconstructionStore(
      false, sp.u32, component.u32, destination.u32, matrix.u32, fpscr.csr);
#else
  (void)sp; (void)component; (void)destination; (void)matrix; (void)fpscr;
#endif
}

void ThpsP8CoreReconstructionCopied(PPCRegister &sp, PPCRegister &component,
    PPCRegister &destination, PPCRegister &matrix, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::core_reconstruction::runtime::Copied(
      sp.u32, component.u32, destination.u32, matrix.u32, fpscr.csr);
  thps8::matrix_writer_window::runtime::ReconstructionStore(
      true, sp.u32, component.u32, destination.u32, matrix.u32, fpscr.csr);
#else
  (void)sp; (void)component; (void)destination; (void)matrix; (void)fpscr;
#endif
}

void ThpsP8FinalizerMatrixBefore(PPCRegister &sp, PPCRegister &component,
    PPCRegister &matrix, PPCRegister &axis, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::finalizer_matrix::runtime::Before(
      sp.u32, component.u32, matrix.u32, axis.u32, fpscr.csr);
#else
  (void)sp; (void)component; (void)matrix; (void)axis; (void)fpscr;
#endif
}

void ThpsP8FinalizerMatrixNormalized(PPCRegister &sp, PPCRegister &component,
    PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::finalizer_matrix::runtime::Normalized(sp.u32, component.u32, fpscr.csr);
#else
  (void)sp; (void)component; (void)fpscr;
#endif
}

void ThpsP8FinalizerMatrixRepaired(PPCRegister &sp, PPCRegister &component,
    PPCRegister &predicate, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::finalizer_matrix::runtime::Repaired(
      sp.u32, component.u32, predicate.u32, fpscr.csr);
#else
  (void)sp; (void)component; (void)predicate; (void)fpscr;
#endif
}

void ThpsP8FinalizerMatrixPublished(PPCRegister &sp, PPCRegister &component,
    PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::finalizer_matrix::runtime::Published(sp.u32, component.u32, fpscr.csr);
  thps8::matrix_writer_window::runtime::FinalizerPublished(
      sp.u32, component.u32, fpscr.csr);
#else
  (void)sp; (void)component; (void)fpscr;
#endif
}

void ThpsP8CollectorDispatch(PPCRegister &sp, PPCRegister &a3,
    PPCRegister &a4, PPCRegister &a5, PPCRegister &context,
    PPCRegister &record, PPCRegister &collector, PPCRegister &target,
    PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::collector_publication::runtime::BeforeDispatch(sp.u32, a3.u32,
      a4.u32, a5.u32, context.u32, record.u32, collector.u32, target.u32, fpscr.csr);
  thps8::collector_writer::runtime::Selected(
      sp.u32, a3.u32, a4.u32, a5.u32, target.u32, fpscr.csr);
#else
  (void)sp; (void)a3; (void)a4; (void)a5; (void)context;
  (void)record; (void)collector; (void)target; (void)fpscr;
#endif
}

void ThpsP8CollectorDispatchReturned(PPCRegister &sp, PPCRegister &context,
    PPCRegister &record, PPCRegister &collector) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::collector_publication::runtime::AfterDispatch(
      sp.u32, context.u32, record.u32, collector.u32);
#else
  (void)sp; (void)context; (void)record; (void)collector;
#endif
}

void ThpsP8CollectorFinalStore(PPCRegister &sp, PPCRegister &collector,
    PPCRegister &fraction, PPCRegister &hit, PPCRegister &ultimate,
    PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::collector_publication::runtime::AfterStore(
      sp.u32, collector.u32, fraction.u32, hit.u32, ultimate.u32, fpscr.csr);
  thps8::collector_writer::runtime::Published(
      sp.u32, collector.u32, fraction.u32, hit.u32, ultimate.u32, fpscr.csr);
  thps8::collector_orientation::runtime::Published(
      sp.u32, collector.u32, fraction.u32, hit.u32, ultimate.u32, fpscr.csr);
#else
  (void)sp; (void)collector; (void)fraction; (void)hit; (void)ultimate; (void)fpscr;
#endif
}

void ThpsP8TrianglePrimitiveInput(PPCRegister &sp, PPCRegister &out,
    PPCRegister &segment, PPCRegister &child, PPCRegister &hit,
    PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::triangle_primitive::runtime::Before(
      sp.u32, out.u32, segment.u32, child.u32, hit.u32, fpscr.csr);
#else
  (void)sp; (void)out; (void)segment; (void)child; (void)hit; (void)fpscr;
#endif
}

void ThpsP8TrianglePrimitiveOutput(PPCRegister &sp, PPCRegister &out,
    PPCRegister &segment, PPCRegister &child, PPCRegister &hit,
    PPCRegister &result, PPCRegister &predicate, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::triangle_primitive::runtime::After(
      sp.u32, out.u32, segment.u32, child.u32, hit.u32,
      result.u32, predicate.u32, fpscr.csr);
#else
  (void)sp; (void)out; (void)segment; (void)child; (void)hit;
  (void)result; (void)predicate; (void)fpscr;
#endif
}

void ThpsP8TraversalFilterSelected(PPCRegister &sp, PPCRegister &context,
    PPCRegister &key, PPCRegister &a3, PPCRegister &a4, PPCRegister &a5,
    PPCRegister &a6, PPCRegister &a7, PPCRegister &target) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::collision_query::traversal::runtime::Selected(
      thps8::collision_query::traversal::Kind::Filter,
      sp.u32, context.u32, key.u32, a3.u32, a4.u32, a5.u32, a6.u32, a7.u32, target.u32);
#else
  (void)sp; (void)context; (void)key; (void)a3; (void)a4; (void)a5;
  (void)a6; (void)a7; (void)target;
#endif
}
void ThpsP8TraversalFilterReturned(PPCRegister &sp, PPCRegister &context,
    PPCRegister &key, PPCRegister &result) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::collision_query::traversal::runtime::Returned(
      thps8::collision_query::traversal::Kind::Filter,
      sp.u32, context.u32, key.u32, result.u32);
#else
  (void)sp; (void)context; (void)key; (void)result;
#endif
}

void ThpsP8TraversalProviderSelected(PPCRegister &sp, PPCRegister &context,
    PPCRegister &key, PPCRegister &a3, PPCRegister &a4, PPCRegister &a5,
    PPCRegister &a6, PPCRegister &a7, PPCRegister &target) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::collision_query::traversal::runtime::Selected(
      thps8::collision_query::traversal::Kind::Provider,
      sp.u32, context.u32, key.u32, a3.u32, a4.u32, a5.u32, a6.u32, a7.u32, target.u32);
#else
  (void)sp; (void)context; (void)key; (void)a3; (void)a4; (void)a5;
  (void)a6; (void)a7; (void)target;
#endif
}
void ThpsP8TraversalProviderReturned(PPCRegister &sp, PPCRegister &context,
    PPCRegister &key, PPCRegister &result) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::collision_query::traversal::runtime::Returned(
      thps8::collision_query::traversal::Kind::Provider,
      sp.u32, context.u32, key.u32, result.u32);
#else
  (void)sp; (void)context; (void)key; (void)result;
#endif
}

void ThpsP8TraversalChild20Selected(PPCRegister &sp, PPCRegister &context,
    PPCRegister &key, PPCRegister &a3, PPCRegister &a4, PPCRegister &a5,
    PPCRegister &a6, PPCRegister &a7, PPCRegister &target) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::collision_query::traversal::runtime::Selected(
      thps8::collision_query::traversal::Kind::Child20,
      sp.u32, context.u32, key.u32, a3.u32, a4.u32, a5.u32, a6.u32, a7.u32, target.u32);
#else
  (void)sp; (void)context; (void)key; (void)a3; (void)a4; (void)a5;
  (void)a6; (void)a7; (void)target;
#endif
}
void ThpsP8TraversalChild20Returned(PPCRegister &sp, PPCRegister &context,
    PPCRegister &key, PPCRegister &result) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::collision_query::traversal::runtime::Returned(
      thps8::collision_query::traversal::Kind::Child20,
      sp.u32, context.u32, key.u32, result.u32);
#else
  (void)sp; (void)context; (void)key; (void)result;
#endif
}

void ThpsP8TraversalChild24Selected(PPCRegister &sp, PPCRegister &context,
    PPCRegister &key, PPCRegister &a3, PPCRegister &a4, PPCRegister &a5,
    PPCRegister &a6, PPCRegister &a7, PPCRegister &target) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::collision_query::traversal::runtime::Selected(
      thps8::collision_query::traversal::Kind::Child24,
      sp.u32, context.u32, key.u32, a3.u32, a4.u32, a5.u32, a6.u32, a7.u32, target.u32);
#else
  (void)sp; (void)context; (void)key; (void)a3; (void)a4; (void)a5;
  (void)a6; (void)a7; (void)target;
#endif
}
void ThpsP8TraversalChild24Returned(PPCRegister &sp, PPCRegister &context,
    PPCRegister &key, PPCRegister &result) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::collision_query::traversal::runtime::Returned(
      thps8::collision_query::traversal::Kind::Child24,
      sp.u32, context.u32, key.u32, result.u32);
#else
  (void)sp; (void)context; (void)key; (void)result;
#endif
}

void ThpsP8TraversalFeedback(PPCRegister &sp, PPCRegister &context,
    PPCRegister &key, PPCRegister &collector) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::collision_query::traversal::runtime::Feedback(
      sp.u32, context.u32, key.u32, collector.u32);
#else
  (void)sp; (void)context; (void)key; (void)collector;
#endif
}

void ThpsP8CollisionRawSelected(PPCRegister &query, PPCRegister &target) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::collision_query::runtime::RawSelected(query.u32, target.u32);
#else
  (void)query;
  (void)target;
#endif
}
void ThpsP8CollisionShapeSelected(PPCRegister &object, PPCRegister &segment,
                                 PPCRegister &candidate, PPCRegister &collector,
                                 PPCRegister &target) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::collision_query::runtime::ShapeSelected(
      object.u32, segment.u32, candidate.u32, collector.u32, target.u32);
#else
  (void)object;
  (void)segment;
  (void)candidate;
  (void)collector;
  (void)target;
#endif
}

void ThpsP8DisplacementOperands(PPCRegister &component, PPCVRegister &velocity,
                               PPCVRegister &delta) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::displacement::runtime::Before(component.u32, velocity, delta);
#else
  (void)component;
  (void)velocity;
  (void)delta;
#endif
}
void ThpsP8DisplacementResult(PPCRegister &component, PPCVRegister &result,
                             PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  if (REXCVAR_GET(core_displacement_census))
    thps8::displacement::runtime::After(component.u32, result, fpscr.getcsr());
#else
  (void)component;
  (void)result;
  (void)fpscr;
#endif
}

// Manifest callbacks exist in every build; experiment-OFF is an exact no-op.
void ThpsP8AdjustmentLoadedDelta(PPCRegister &component, PPCRegister &delta) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::sibling_clock::runtime::Loaded(
      thps8::sibling_clock::Kind::Adjustment, component.u32, delta);
#else
  (void)component;
  (void)delta;
#endif
}
void ThpsP8RotationMatrixScalar(PPCRegister &sp, PPCRegister &axis,
                              PPCRegister &component, PPCRegister &active_word,
                              PPCRegister &delta, PPCRegister &rate,
                              PPCRegister &angle, PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::rotation_matrix::runtime::ScalarInput(sp.u32, axis.u32, component.u32,
      active_word.u32, delta.u64, rate.u64, angle.u64, fpscr.csr);
#else
  (void)sp; (void)axis; (void)component; (void)active_word;
  (void)delta; (void)rate; (void)angle; (void)fpscr;
#endif
}
void ThpsP8RotationMatrixInput(PPCRegister &sp, PPCRegister &axis,
                             PPCRegister &component, PPCRegister &active_word,
                             PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::rotation_matrix::runtime::MatrixInput(sp.u32, axis.u32, component.u32,
      active_word.u32, fpscr.csr);
  thps8::matrix_writer_window::runtime::RotationInput(
      sp.u32, axis.u32, component.u32, active_word.u32, fpscr.csr);
#else
  (void)sp; (void)axis; (void)component; (void)active_word; (void)fpscr;
#endif
}
void ThpsP8RotationMatrixOutput(PPCRegister &sp, PPCRegister &axis,
                              PPCRegister &component, PPCRegister &active_word,
                              PPCFPSCRRegister &fpscr) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::rotation_matrix::runtime::MatrixOutput(sp.u32, axis.u32, component.u32,
      active_word.u32, fpscr.csr);
#else
  (void)sp; (void)axis; (void)component; (void)active_word; (void)fpscr;
#endif
}
void ThpsP8RotationLoadedDelta(PPCRegister &component, PPCRegister &delta) {
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::sibling_clock::runtime::Loaded(
      thps8::sibling_clock::Kind::Rotation, component.u32, delta);
#else
  (void)component;
  (void)delta;
#endif
}
#include <bit>
#include <limits>
#include <cmath>
#include <stdexcept>
#include <string_view>

// Defined at the end of this file; dumps the stage-0 guest texture object once.
// thps::ui_texture::DumpOnce is called from the UI batch probe below.

REX_EXTERN(__imp__sub_823979A8);
REX_EXTERN(__imp__sub_82189530);
REX_EXTERN(__imp__sub_822DE058);
REX_EXTERN(__imp__sub_822DF638);
REX_EXTERN(__imp__sub_822DF100);
REX_EXTERN(__imp__sub_82304420);
REX_EXTERN(__imp__sub_823044B8);
REX_EXTERN(__imp__sub_82291BF8);
REX_EXTERN(__imp__sub_823230F0);
REX_EXTERN(__imp__sub_82322E98);
REX_EXTERN(__imp__sub_823223A0);
REX_EXTERN(__imp__sub_82324028);
REX_EXTERN(__imp__sub_82323190);
REX_EXTERN(__imp__sub_82323E38);
REX_EXTERN(__imp__sub_823240A0);
REX_EXTERN(__imp__sub_8234ADE8);
REX_EXTERN(__imp__sub_823990A0);
REX_EXTERN(__imp__sub_8239A1F0);
REX_EXTERN(__imp__sub_8235E018);
REX_EXTERN(__imp__sub_8235E0B8);
REX_EXTERN(__imp__sub_82324C18);
REX_EXTERN(__imp__sub_8217DD38);
REX_EXTERN(__imp__sub_8222A918);
REX_EXTERN(__imp__sub_8219DF60);
REX_EXTERN(__imp__sub_821C6840);
REX_EXTERN(__imp__sub_8217CF98);
REX_EXTERN(__imp__sub_8217DBE0);
REX_EXTERN(__imp__sub_8217D3C0);
REX_EXTERN(__imp__sub_822B5A78);
REX_EXTERN(__imp__sub_8217D258);
REX_EXTERN(__imp__sub_8217F700);
REX_EXTERN(__imp__sub_8219E128);
REX_EXTERN(__imp__sub_821DECD0);
REX_EXTERN(__imp__sub_8217E458);
REX_EXTERN(__imp__sub_822109A0);
REX_EXTERN(__imp__sub_8220EBC8);
REX_EXTERN(__imp__sub_8220EF50);
REX_EXTERN(__imp__sub_8220E258);
REX_EXTERN(__imp__sub_82228628);
REX_EXTERN(__imp__sub_82211B90);
REX_EXTERN(__imp__sub_82214768);
REX_EXTERN(__imp__sub_82214A50);
REX_EXTERN(__imp__sub_821FAC60);
REX_EXTERN(__imp__sub_822A4628);
REX_EXTERN(__imp__sub_82213B18);
REX_EXTERN(__imp__sub_8239D940);
REX_EXTERN(__imp__sub_8217C0D0);
REX_EXTERN(__imp__sub_821AA2D8);
REX_EXTERN(__imp__sub_821AADF8);
REX_EXTERN(__imp__sub_822A2B28);
REX_EXTERN(__imp__sub_822CD808);
REX_EXTERN(__imp__sub_822CD838);
REX_EXTERN(__imp__sub_822CD860);

namespace {

void CallOriginalPauseSetter(void *, void *guest_context, std::uint8_t *base) {
  __imp__sub_82189530(*static_cast<PPCContext *>(guest_context), base);
}

bool ReadCheckedGuestRange(void *, std::uint32_t address, void *destination,
                           std::size_t size) {
  auto *thread = rex::runtime::ThreadState::Get();
  if (thread == nullptr || thread->memory() == nullptr ||
      destination == nullptr || size == 0 ||
      size - 1 > std::numeric_limits<std::uint32_t>::max() - address) {
    return false;
  }
  auto *memory = thread->memory();
  const auto end = address + static_cast<std::uint32_t>(size - 1);
  auto *heap = memory->LookupHeap(address);
  if (heap == nullptr || heap->QueryRangeAccess(address, end) ==
                             rex::memory::PageAccess::kNoAccess) {
    return false;
  }
  const auto *source = memory->TranslateVirtual<const std::uint8_t *>(address);
  if (source == nullptr)
    return false;
  std::memcpy(destination, source, size);
  return true;
}

bool ReadCheckedGuestByte(void *context, std::uint32_t address,
                          std::uint8_t *value) {
  return ReadCheckedGuestRange(context, address, value, sizeof(*value));
}

void ObservePauseSetter(void *, thps8::pause::PauseSetterObservation value) {
  thps8::hooks::TitleStateHooks::ObserveLinkedPauseSetter(value);
}

void CallOriginalMovieUpdater(void *, void *guest_context, std::uint8_t *base) {
  __imp__sub_822DE058(*static_cast<PPCContext *>(guest_context), base);
}

void ObserveMovieUpdater(void *, thps8::movie::MovieUpdaterObservation value,
                         thps8::movie::BoundaryOwnerToken producer_owner) {
  thps8::hooks::TitleStateHooks::ObserveLinkedMovieUpdater(value,
                                                           producer_owner);
}

void CallOriginalRegistryInsert(void *, void *guest_context,
                                std::uint8_t *base) {
  __imp__sub_822DF638(*static_cast<PPCContext *>(guest_context), base);
}

void CallOriginalRegistryRemove(void *, void *guest_context,
                                std::uint8_t *base) {
  __imp__sub_822DF100(*static_cast<PPCContext *>(guest_context), base);
}

void ObserveSkaterRegistry(void *,
                           thps8::skater::RegistryObservation observation,
                           thps8::skater::PrivateRegistryEnvelope envelope) {
  thps8::hooks::TitleStateHooks::ObserveLinkedSkaterRegistry(observation,
                                                             envelope);
}

std::uintptr_t CurrentGuestProducer() noexcept {
  if (!rex::system::XThread::IsInThread())
    return 0;
  auto *thread = rex::system::XThread::GetCurrentThread();
  return thread != nullptr && thread->is_guest_thread()
             ? reinterpret_cast<std::uintptr_t>(thread)
             : 0;
}

#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
using thps8::retail_ui::CaptureMenuReason;
using thps8::retail_ui::kCaptureFreeSkateReadyCreate;
using thps8::retail_ui::kCaptureIntroMovieCreate;
std::atomic_bool g_capture_menu_enabled{false};
std::atomic_bool g_capture_free_skate_ready_created{false};
std::atomic<std::uint32_t> g_capture_intro_movie_anchor{0};

void RevokeCaptureMenuLifecycle(std::uint32_t script) noexcept {
  if (thps8::retail_ui::CaptureMenuLifecycleRevokesReady(script))
    g_capture_free_skate_ready_created.store(false, std::memory_order_release);
  if (thps8::retail_ui::CaptureMenuLifecycleRevokesIntroMovie(script))
    g_capture_intro_movie_anchor.store(0, std::memory_order_release);
}

bool ReadCaptureMenuWord(std::uint32_t base, std::uint32_t offset,
                         std::uint32_t &value) noexcept {
  const auto address = std::uint64_t{base} + offset;
  if (base == 0 || (base & 3u) != 0 || address > UINT32_MAX - 3u)
    return false;
  std::array<std::uint8_t, 4> bytes{};
  if (!ReadCheckedGuestRange(nullptr, static_cast<std::uint32_t>(address),
                            bytes.data(), bytes.size()))
    return false;
  value = (std::uint32_t{bytes[0]} << 24) | (std::uint32_t{bytes[1]} << 16) |
          (std::uint32_t{bytes[2]} << 8) | bytes[3];
  return true;
}

thps8::retail_ui::CaptureMenuVmReturnState ReadCaptureMenuVmReturn(
    std::uint32_t vm, bool before) noexcept {
  thps8::retail_ui::CaptureMenuVmReturnState state;
  if (!ReadCaptureMenuWord(vm, 0xD8u, state.script))
    return state;
  if (before && state.script != kCaptureFreeSkateReadyCreate &&
      state.script != kCaptureIntroMovieCreate)
    return state;
  if (!ReadCaptureMenuWord(vm, 0x38u, state.depth) ||
      !ReadCaptureMenuWord(vm, 0x10u, state.pc))
    return state;
  // Diagnostic admission cap, not a claim about the retail stack capacity.
  if (state.depth > thps8::retail_ui::kCaptureMenuVmDepthLimit)
    return state;
  if (before && state.depth != 0) {
    std::uint32_t frames = 0;
    if (!ReadCaptureMenuWord(vm, 0xA4u, frames) || frames == 0 ||
        (frames & 3u) != 0)
      return state;
    const auto frame = std::uint64_t{frames} +
                       std::uint64_t{state.depth - 1u} * 52u;
    if (frame > UINT32_MAX - 11u ||
        !ReadCaptureMenuWord(static_cast<std::uint32_t>(frame), 0,
                             state.parent_script) ||
        !ReadCaptureMenuWord(static_cast<std::uint32_t>(frame), 8u,
                             state.parent_pc))
      return state;
  }
  state.valid = true;
  return state;
}

void PublishCaptureMenuVmCompletion(std::uint32_t script,
                                    std::uintptr_t owner) noexcept {
  if (script == kCaptureFreeSkateReadyCreate) {
    g_capture_free_skate_ready_created.store(true, std::memory_order_release);
    return;
  }
  // Caching completion recreates the same QB ID with movie-control callbacks.
  // Retain only this completed incarnation; subsequent reads must match it.
  const auto anchor = thps8::retail_ui::Capture(
      &ReadCheckedGuestRange, nullptr, 0xDA9DFEC0u);
  if (anchor.lookup_status == thps8::retail_ui::Status::Complete &&
      anchor.element.status == thps8::retail_ui::Status::Complete &&
      anchor.element.id == 0xDA9DFEC0u && anchor.element.address != 0 &&
      CurrentGuestProducer() == owner) {
    g_capture_intro_movie_anchor.store(anchor.element.address,
                                       std::memory_order_release);
  }
}

struct CaptureMenuObservation {
  const char *name = "unknown";
  std::uint32_t target = 0;
  std::uint32_t ancestor = 0;
  thps8::retail_ui::Status lookup = thps8::retail_ui::Status::Unavailable;
  thps8::retail_ui::Status element = thps8::retail_ui::Status::Unavailable;
  thps8::retail_ui::Status ancestry = thps8::retail_ui::Status::Unavailable;
  std::size_t focus_count = 0;
  bool active_focus = false;
  bool ready_latch = false;
  std::uint32_t intro_movie_anchor = 0;
  bool intro_movie_identity = false;
  bool ready = false;
  CaptureMenuReason reason = CaptureMenuReason::NoGuestOwner;
};
std::array<std::atomic<std::uint32_t>, 5> g_capture_menu_log_states{};

const char *CaptureMenuReasonName(CaptureMenuReason reason) noexcept {
  switch (reason) {
  case CaptureMenuReason::NoGuestOwner: return "no-guest-owner";
  case CaptureMenuReason::Lookup: return "lookup";
  case CaptureMenuReason::Element: return "element";
  case CaptureMenuReason::Identity: return "identity";
  case CaptureMenuReason::Hierarchy: return "hierarchy";
  case CaptureMenuReason::Suppressed: return "suppressed";
  case CaptureMenuReason::Ancestry: return "ancestry";
  case CaptureMenuReason::AncestorMissing: return "ancestor-missing";
  case CaptureMenuReason::Focus: return "focus";
  case CaptureMenuReason::ReadyLatch: return "ready-create-not-observed";
  case CaptureMenuReason::OwnerChanged: return "owner-changed";
  case CaptureMenuReason::Ready: return "ready";
  case CaptureMenuReason::IntroMovieStage: return "intro-movie-create-not-observed";
  case CaptureMenuReason::IntroMovieLifetime: return "intro-movie-anchor-replaced";
  }
  return "unknown";
}

void LogCaptureMenuObservation(thps8::retail_ui::CaptureMenu menu,
                               const CaptureMenuObservation &observation) {
  const auto index = static_cast<std::size_t>(menu);
  if (index >= g_capture_menu_log_states.size())
    return;
  const auto state = 1u + static_cast<std::uint32_t>(observation.reason) +
                     (observation.ready ? 256u : 0u);
  if (g_capture_menu_log_states[index].exchange(state,
          std::memory_order_relaxed) == state) {
    return;
  }
  REXLOG_INFO("[capture-menu] gate={} ready={} reason={} target={:08X} "
              "lookup={} element={} ancestry={} focus_count={} "
              "active_focus={} ready_latch={} intro_movie_latch={} "
              "intro_movie_identity={}",
              observation.name, observation.ready,
              CaptureMenuReasonName(observation.reason), observation.target,
              thps8::retail_ui::StatusName(observation.lookup),
              thps8::retail_ui::StatusName(observation.element),
              thps8::retail_ui::StatusName(observation.ancestry),
              observation.focus_count, observation.active_focus,
              observation.ready_latch, observation.intro_movie_anchor != 0,
              observation.intro_movie_identity);
}

void CaptureMenuSnapshot(thps8::retail_ui::CaptureMenu menu,
                         CaptureMenuObservation &observation) noexcept {
  const auto snapshot = thps8::retail_ui::Capture(
      &ReadCheckedGuestRange, nullptr, observation.target);
  observation.lookup = snapshot.lookup_status;
  observation.element = snapshot.element.status;
  observation.ancestry = snapshot.ancestry_status;
  observation.focus_count = snapshot.focus_count;
  const auto evidence = thps8::retail_ui::EvaluateCaptureMenuSnapshot(
      menu, snapshot, observation.ready_latch, observation.intro_movie_anchor);
  observation.active_focus = evidence.active_focus;
  observation.intro_movie_identity = evidence.intro_movie_identity;
  observation.ready = evidence.ready;
  observation.reason = evidence.reason;
}
#endif

std::uint64_t CallOriginalFrontendWitness(void *, void *guest_context,
                                          std::uint8_t *base) {
  auto &context = *static_cast<PPCContext *>(guest_context);
  __imp__sub_8219DF60(context, base);
  return context.r3.u64;
}

void ObserveFrontendWitness(
    void *context, thps8::frontend_readiness::WitnessEvidence evidence,
    thps8::frontend_readiness::ProducerToken producer) noexcept {
  auto &lease = *static_cast<
      thps8::hooks::TitleStateHooks::FrontendWitnessProducerLease *>(context);
  thps8::hooks::TitleStateHooks::ObserveLinkedFrontendWitness(lease, evidence,
                                                              producer);
}

void CallOriginalLoadingScreenShow(void *, void *guest_context,
                                   std::uint8_t *base) {
  __imp__sub_82304420(*static_cast<PPCContext *>(guest_context), base);
}

void CallOriginalLoadingScreenHide(void *, void *guest_context,
                                   std::uint8_t *base) {
  __imp__sub_823044B8(*static_cast<PPCContext *>(guest_context), base);
}

void ObserveLoadingScreen(void *,
                          thps8::loading_screen::Observation observation,
                          thps8::loading_screen::BoundaryOwnerToken producer) {
  thps8::hooks::TitleStateHooks::ObserveLinkedLoadingScreen(observation,
                                                            producer);
}

thread_local thps8::level_launch_v55_branch::Capture
    g_level_launch_v55_branch_capture;
thread_local std::array<
    thps8::hooks::TitleStateHooks::LevelLaunchProducerLease *,
    thps8::level_launch_v55_branch::Capture::kMaxScopeDepth>
    g_level_launch_v55_branch_leases{};
thread_local std::size_t g_level_launch_v55_branch_lease_depth = 0;

struct LevelLaunchOriginalContext {
  thps8::hooks::TitleStateHooks::LevelLaunchProducerLease *lease = nullptr;
};

bool ObserveLevelLaunchV55Branch(
    void *context,
    thps8::level_launch_v55_branch::Observation observation,
    thps8::level_launch_v55_branch::ProducerToken producer) noexcept {
  auto &lease = *static_cast<
      thps8::hooks::TitleStateHooks::LevelLaunchProducerLease *>(context);
  return thps8::hooks::TitleStateHooks::ObserveLinkedLevelLaunchV55Branch(
      lease, observation, producer);
}

void AccumulateLevelLaunchV55BranchCapture(
    thps8::hooks::TitleStateHooks::LevelLaunchProducerLease &lease,
    const thps8::level_launch_v55_branch::CaptureCounters &before,
    std::size_t before_depth) noexcept {
  thps8::hooks::TitleStateHooks::AccumulateLinkedLevelLaunchV55BranchCapture(
      lease, before, g_level_launch_v55_branch_capture.SnapshotCounters(),
      before_depth, g_level_launch_v55_branch_capture.ActiveDepth());
}

void CallOriginalLevelLaunch(void *original_context, void *guest_context,
                             std::uint8_t *base,
                             std::uint32_t manager,
                             std::uint32_t requested_level_id) {
  auto &original = *static_cast<LevelLaunchOriginalContext *>(original_context);
  auto &lease = *original.lease;
  auto &context = *static_cast<PPCContext *>(guest_context);
  context.r3.u32 = manager;
  context.r4.u32 = requested_level_id;
  if (!lease) {
    __imp__sub_8217CF98(context, base);
    return;
  }
  auto before = g_level_launch_v55_branch_capture.SnapshotCounters();
  auto before_depth = g_level_launch_v55_branch_capture.ActiveDepth();
  auto scope = g_level_launch_v55_branch_capture.OpenScope(
      guest_context, base, CurrentGuestProducer());
  AccumulateLevelLaunchV55BranchCapture(lease, before, before_depth);
  if (!scope) {
    __imp__sub_8217CF98(context, base);
    return;
  }
  g_level_launch_v55_branch_leases[g_level_launch_v55_branch_lease_depth++] =
      &lease;
  try {
    __imp__sub_8217CF98(context, base);
  } catch (...) {
    g_level_launch_v55_branch_leases[--g_level_launch_v55_branch_lease_depth] =
        nullptr;
    before = g_level_launch_v55_branch_capture.SnapshotCounters();
    before_depth = g_level_launch_v55_branch_capture.ActiveDepth();
    scope.CloseFault();
    AccumulateLevelLaunchV55BranchCapture(lease, before, before_depth);
    throw;
  }
  g_level_launch_v55_branch_leases[--g_level_launch_v55_branch_lease_depth] =
      nullptr;
  before = g_level_launch_v55_branch_capture.SnapshotCounters();
  before_depth = g_level_launch_v55_branch_capture.ActiveDepth();
  (void)scope.CloseNormal(&lease, &ObserveLevelLaunchV55Branch);
  AccumulateLevelLaunchV55BranchCapture(lease, before, before_depth);
}

void ObserveLevelLaunch(
    void *context, thps8::level_launch::Observation observation,
    thps8::level_launch::BoundaryOwnerToken producer) {
  auto &lease = *static_cast<
      thps8::hooks::TitleStateHooks::LevelLaunchProducerLease *>(context);
  thps8::hooks::TitleStateHooks::ObserveLinkedLevelLaunch(lease, observation,
                                                          producer);
}

std::uint64_t CallOriginalLevelLaunchV55Branch(void *, void *guest_context,
                                               std::uint8_t *base) {
  auto &context = *static_cast<PPCContext *>(guest_context);
  __imp__sub_822B5A78(context, base);
  return context.r3.u64;
}

void CallOriginalLevelLaunchFollowup(void *, void *guest_context,
                                     std::uint8_t *base) {
  __imp__sub_8217DBE0(*static_cast<PPCContext *>(guest_context), base);
}

void ObserveLevelLaunchFollowup(
    void *context, thps8::level_launch_followup::Observation observation,
    thps8::level_launch_followup::BoundaryOwnerToken producer) {
  auto &lease = *static_cast<
      thps8::hooks::TitleStateHooks::LevelLaunchFollowupProducerLease *>(
      context);
  thps8::hooks::TitleStateHooks::ObserveLinkedLevelLaunchFollowup(
      lease, observation, producer);
}

void CallOriginalLevelLaunchCore(void *, void *guest_context,
                                 std::uint8_t *base) {
  __imp__sub_8217D3C0(*static_cast<PPCContext *>(guest_context), base);
}

void CallOriginalManagerSlotTransferV56(void *, void *guest_context,
                                        std::uint8_t *base) {
  __imp__sub_8217D258(*static_cast<PPCContext *>(guest_context), base);
}

thread_local thps8::restart_level_v57::Capture g_restart_level_v57_capture;
thread_local std::size_t g_restart_level_v57_outer_wrapper_depth = 0;
thread_local thps8::dispatch_window_v73::Capture g_dispatch_window_v73_capture;
thread_local bool g_authored_menu_run_script_active = false;

void CallOriginalDispatchWindowV73Outer(void *, void *guest_context,
                                        std::uint8_t *base) {
  __imp__sub_8217E458(*static_cast<PPCContext *>(guest_context), base);
}
void CallOriginalDispatchWindowV73Dispatch(void *, void *guest_context,
                                           std::uint8_t *base) {
  __imp__sub_822109A0(*static_cast<PPCContext *>(guest_context), base);
}
bool ObserveDispatchWindowV73(void *context,
    thps8::dispatch_window_v73::Observation observation,
    thps8::dispatch_window_v73::ProducerToken producer) noexcept {
  auto &lease=*static_cast<thps8::hooks::TitleStateHooks::DispatchWindowV73ProducerLease*>(context);
  return thps8::hooks::TitleStateHooks::ObserveLinkedDispatchWindowV73(lease,observation,producer);
}
void AccumulateDispatchWindowV73Capture(
    thps8::hooks::TitleStateHooks::DispatchWindowV73ProducerLease &lease,
    const thps8::dispatch_window_v73::CaptureCounters &before,
    std::size_t before_depth) noexcept {
  thps8::hooks::TitleStateHooks::AccumulateLinkedDispatchWindowV73Capture(
      lease,before,g_dispatch_window_v73_capture.SnapshotCounters(),before_depth,
      g_dispatch_window_v73_capture.ActiveDepth());
}

void CallOriginalRestartLevelV57Outer(void *, void *guest_context,
                                      std::uint8_t *base) {
  __imp__sub_8217F700(*static_cast<PPCContext *>(guest_context), base);
}

void CallOriginalRestartLevelV57Consumer(void *, void *guest_context,
                                         std::uint8_t *base) {
  __imp__sub_8219E128(*static_cast<PPCContext *>(guest_context), base);
}

bool ObserveRestartLevelV57(
    void *context, thps8::restart_level_v57::Observation observation,
    thps8::restart_level_v57::ProducerToken producer) noexcept {
  auto &lease = *static_cast<
      thps8::hooks::TitleStateHooks::RestartLevelV57ProducerLease *>(context);
  return thps8::hooks::TitleStateHooks::ObserveLinkedRestartLevelV57(
      lease, observation, producer);
}

void AccumulateRestartLevelV57Capture(
    thps8::hooks::TitleStateHooks::RestartLevelV57ProducerLease &lease,
    const thps8::restart_level_v57::CaptureCounters &before,
    std::size_t before_depth) noexcept {
  thps8::hooks::TitleStateHooks::AccumulateLinkedRestartLevelV57Capture(
      lease, before, g_restart_level_v57_capture.SnapshotCounters(),
      before_depth, g_restart_level_v57_capture.ActiveDepth());
}

thread_local thps8::notify_bail_done_v58::CaptureCounters
    g_notify_bail_done_v58_capture;
thread_local std::size_t g_notify_bail_done_v58_wrapper_depth = 0;

std::uint64_t CallOriginalNotifyBailDoneV58(void *, void *guest_context,
                                            std::uint8_t *base) {
  auto &context = *static_cast<PPCContext *>(guest_context);
  __imp__sub_821DECD0(context, base);
  return context.r3.u64;
}

bool ObserveNotifyBailDoneV58(
    void *context, thps8::notify_bail_done_v58::Observation observation,
    thps8::notify_bail_done_v58::ProducerToken producer) noexcept {
  auto &lease = *static_cast<thps8::hooks::TitleStateHooks::
      NotifyBailDoneV58ProducerLease *>(context);
  return thps8::hooks::TitleStateHooks::ObserveLinkedNotifyBailDoneV58(
      lease, observation, producer);
}

void AccumulateNotifyBailDoneV58Capture(
    thps8::hooks::TitleStateHooks::NotifyBailDoneV58ProducerLease &lease,
    const thps8::notify_bail_done_v58::CaptureCounters &before) noexcept {
  thps8::hooks::TitleStateHooks::AccumulateLinkedNotifyBailDoneV58Capture(
      lease, before, g_notify_bail_done_v58_capture);
}

bool ObserveManagerSlotTransferV56(
    void *context, thps8::manager_slot_transfer_v56::Observation observation,
    thps8::manager_slot_transfer_v56::ProducerToken producer) {
  auto &lease = *static_cast<thps8::hooks::TitleStateHooks::
      ManagerSlotTransferV56ProducerLease *>(context);
  return thps8::hooks::TitleStateHooks::ObserveLinkedManagerSlotTransferV56(
      lease, observation, producer);
}

void ObserveLevelLaunchCore(
    void *context, thps8::level_launch_core::Observation observation,
    thps8::level_launch_core::BoundaryOwnerToken producer) {
  auto &lease = *static_cast<
      thps8::hooks::TitleStateHooks::LevelLaunchCoreProducerLease *>(context);
  thps8::hooks::TitleStateHooks::ObserveLinkedLevelLaunchCore(
      lease, observation, producer);
}

void CallOriginalCameraAssignment(void *, void *guest_context,
                                  std::uint8_t *base) {
  __imp__sub_82291BF8(*static_cast<PPCContext *>(guest_context), base);
}

void CallOriginalViewportCreate(void *, void *guest_context,
                                std::uint8_t *base) {
  __imp__sub_823230F0(*static_cast<PPCContext *>(guest_context), base);
}

void CallRetailRegistryProducer(void *, void *guest_context,
                                std::uint8_t *base) {
  __imp__sub_82322E98(*static_cast<PPCContext *>(guest_context), base);
}

void ObserveCameraRegistryProducer(
    void *opaque, thps8::camera_registry_producer::Observation observation,
    std::uint32_t private_owner,
    thps8::camera_registry_producer::BoundaryOwnerToken producer) {
  auto &lease = *static_cast<thps8::hooks::TitleStateHooks::
      ViewportRegistryMembershipV59ProducerLease *>(opaque);
  thps8::hooks::TitleStateHooks::
      ObserveLinkedCameraRegistryProducerWithV59Lease(
          lease, observation, private_owner, producer);
}

struct RegistryProducerCompositeContext {
  std::uint32_t descriptor = 0;
  thps8::camera_registry_producer::Caller legacy_caller =
      thps8::camera_registry_producer::Caller::Unknown;
  std::uintptr_t producer = 0;
  thps8::hooks::TitleStateHooks::ViewportRegistryMembershipV59ProducerLease
      *lease = nullptr;
};

struct RegistryV63SinkContext {
  thps8::hooks::TitleStateHooks::ViewportRegistryMembershipV59ProducerLease
      *lease = nullptr;
  thps8::viewport_registry_membership_v59::Observation observation{};
  thps8::viewport_registry_membership_v59::PrivateInsertion insertion{};
  std::uintptr_t producer = 0;
};

void CallCompositeRegistryProducer(void *opaque, void *guest_context,
                                   std::uint8_t *base) {
  const auto &saved = *static_cast<RegistryProducerCompositeContext *>(opaque);
  thps8::camera_registry_producer::CaptureOps ops{
      .original = &CallRetailRegistryProducer,
      .read = &ReadCheckedGuestRange,
  };
  if (saved.lease != nullptr && *saved.lease) {
    ops.observation_context = saved.lease;
    ops.observe = &ObserveCameraRegistryProducer;
  }
  thps8::camera_registry_producer::CaptureRegistryProducer(
      ops, guest_context, base, saved.descriptor, saved.legacy_caller,
      saved.producer);
}

void ObserveViewportRegistryMembershipV59(
    void *opaque, thps8::viewport_registry_membership_v59::Observation value,
    thps8::viewport_registry_membership_v59::PrivateInsertion insertion,
    thps8::viewport_registry_membership_v59::ProducerToken producer) noexcept {
  auto &lease = *static_cast<thps8::hooks::TitleStateHooks::
      ViewportRegistryMembershipV59ProducerLease *>(opaque);
  thps8::hooks::TitleStateHooks::
      ObserveLinkedViewportRegistryMembershipV59Insertion(
          lease, value, insertion, producer);
}

void RetainViewportRegistryMembershipV59(
    void *opaque, thps8::viewport_registry_membership_v59::Observation value,
    thps8::viewport_registry_membership_v59::PrivateInsertion insertion,
    thps8::viewport_registry_membership_v59::ProducerToken producer) noexcept {
  auto &sink = *static_cast<RegistryV63SinkContext *>(opaque);
  sink.observation = value;
  sink.insertion = insertion;
  sink.producer = producer;
}

void CallOriginalViewportRetire(void *, void *guest_context,
                                std::uint8_t *base) {
  __imp__sub_823223A0(*static_cast<PPCContext *>(guest_context), base);
}

void CallOriginalCameraClear(void *, void *guest_context, std::uint8_t *base) {
  __imp__sub_82324028(*static_cast<PPCContext *>(guest_context), base);
}

void CallOriginalCameraCollector(void *, void *guest_context,
                                 std::uint8_t *base) {
  __imp__sub_82323190(*static_cast<PPCContext *>(guest_context), base);
}

void CallOriginalCollectorTeardown(void *, void *guest_context,
                                   std::uint8_t *base) {
  __imp__sub_82323E38(*static_cast<PPCContext *>(guest_context), base);
}

void CallOriginalCollectorDestructor(void *, void *guest_context,
                                     std::uint8_t *base) {
  __imp__sub_823240A0(*static_cast<PPCContext *>(guest_context), base);
}

void CallOriginalCollectorDerivedDestructor(void *, void *guest_context,
                                            std::uint8_t *base) {
  __imp__sub_8234ADE8(*static_cast<PPCContext *>(guest_context), base);
}

void CallOriginalCollectorAllocator(void *, void *guest_context,
                                    std::uint8_t *base) {
  __imp__sub_823990A0(*static_cast<PPCContext *>(guest_context), base);
}

void CallOriginalProducerAllocator(void *, void *guest_context,
                                   std::uint8_t *base) {
  __imp__sub_8239A1F0(*static_cast<PPCContext *>(guest_context), base);
}

std::uintptr_t ResultPointer(void *, const void *guest_context) {
  return static_cast<const PPCContext *>(guest_context)->r3.u32;
}

std::uint32_t AllocateSeedSystemHeap(void *opaque, std::uint32_t size) noexcept {
  auto *memory = static_cast<rex::memory::Memory *>(opaque);
  return memory != nullptr ? memory->SystemHeapAlloc(size) : 0;
}

void FreeSeedSystemHeap(void *opaque, std::uint32_t address) noexcept {
  auto *memory = static_cast<rex::memory::Memory *>(opaque);
  if (memory != nullptr)
    memory->SystemHeapFree(address);
}

struct CollectorSinkContext {
  thps8::hooks::TitleStateHooks::ViewportRegistryMembershipV59ProducerLease
      *lease = nullptr;
};

void ObserveCompositeCollectorBatch(
    void *opaque, thps8::camera_collector::SweepObservation sweep,
    std::span<const thps8::camera_collector::PrivateRemovalEnvelope> removals,
    std::uintptr_t producer) noexcept {
  auto &sinks = *static_cast<CollectorSinkContext *>(opaque);
  if (sinks.lease != nullptr && *sinks.lease) {
    thps8::hooks::TitleStateHooks::ObserveLinkedCameraCollectorWithV59Lease(
        *sinks.lease, sweep, removals, producer);
    thps8::hooks::TitleStateHooks::
        ObserveLinkedViewportRegistryMembershipV59Collector(
            *sinks.lease, removals, producer);
    thps8::hooks::TitleStateHooks::ObserveLinkedAllocatorReuseV63Collector(
        *sinks.lease, removals, producer);
  }
}

std::uint32_t ResultR3(void *guest_context) {
  return static_cast<PPCContext *>(guest_context)->r3.u32;
}

void ObserveCameraLifecycle(void *,
                            thps8::camera_lifecycle::Observation observation,
                            std::uint32_t private_owner,
                            thps8::camera_continuity::CheckedSlot private_pre,
                            thps8::camera_continuity::CheckedSlot private_post,
                            std::uint32_t private_requested,
                            thps8::camera_continuity::BoundaryOwner producer) {
  thps8::hooks::TitleStateHooks::ObserveLinkedCameraContinuity(
      observation, private_owner, private_pre, private_post, private_requested,
      producer);
}

thps8::camera_lifecycle::CaptureOps
LifecycleOps(thps8::camera_lifecycle::OriginalCall original) {
  return {.original = original,
          .read = &ReadCheckedGuestRange,
          .result_register = &ResultR3,
          .sink = &ObserveCameraLifecycle};
}

} // namespace

bool thps8::retail_ui::CaptureMenuReady(CaptureMenu menu) noexcept {
#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
  const auto route = CaptureMenuRouteFor(menu);
  if (route.target == 0)
    return false;
  CaptureMenuObservation observation;
  observation.name = route.name;
  observation.target = route.target;
  observation.ancestor = route.ancestor;
  observation.ready_latch =
      g_capture_free_skate_ready_created.load(std::memory_order_acquire);
  observation.intro_movie_anchor =
      g_capture_intro_movie_anchor.load(std::memory_order_acquire);
  const auto owner = CurrentGuestProducer();
  if (owner != 0) {
    g_capture_menu_enabled.store(true, std::memory_order_release);
    CaptureMenuSnapshot(menu, observation);
    if (observation.ready && CurrentGuestProducer() != owner) {
      observation.ready = false;
      observation.reason = CaptureMenuReason::OwnerChanged;
    }
  }
  LogCaptureMenuObservation(menu, observation);
  return observation.ready;
#else
  (void)menu;
  return false;
#endif
}

extern "C" REX_FUNC(sub_8219DF60) {
  // Only the natural frontend caller is eligible for witness capture. All
  // other callers, and the exact caller when diagnostics are unavailable,
  // remain an unobserved exactly-once retail call.
  const std::uint32_t link_register = ctx.lr;
  if (link_register !=
      thps8::frontend_readiness::kNaturalWitnessLinkRegister) {
    __imp__sub_8219DF60(ctx, base);
    return;
  }

  auto lease =
      thps8::hooks::TitleStateHooks::AcquireLinkedFrontendWitnessProducer();
  if (!lease) {
    __imp__sub_8219DF60(ctx, base);
    return;
  }

  // Snapshot the volatile receiver and equality-only guest identity while the
  // producer lease is live. The installed hooks owner owns checked pre-reads,
  // its epoch-local capture state, the sole retail invocation, scalar result
  // classification, and synchronous ingress.
  const std::uint32_t entry_receiver = ctx.r3.u32;
  const auto producer = CurrentGuestProducer();
  const auto result =
      thps8::hooks::TitleStateHooks::CaptureLinkedFrontendWitness(
          lease,
          {.read = &ReadCheckedGuestRange,
           .original = &CallOriginalFrontendWitness,
           .observation_context = &lease,
           .observe = &ObserveFrontendWitness},
          &ctx, base, link_register, entry_receiver, producer);
  // The helper's only post-retail context access extracts r3 into `result`.
  // Restore that exact 64-bit scalar after diagnostic host work.
  ctx.r3.u64 = result;
}

extern "C" REX_FUNC(sub_821AADF8) {
  thps8::hooks::TitleStateHooks::RunLinkedControllerPreferencesSerializer(
      &__imp__sub_821AADF8, ctx, base);
}

extern "C" REX_FUNC(sub_821AA2D8) {
  thps8::hooks::TitleStateHooks::
      RunLinkedAuthoritativeControllerPreferencesLoad(
          &__imp__sub_821AA2D8, ctx, base);
}

extern "C" REX_FUNC(sub_8222A918) {
  // The sole generated owner calls from LR 0x82091DC8. Reduce volatile guest
  // state to closed, pointer-free classes before retail begins; the adapter
  // invokes the import exactly once and does not reread ctx or base afterward.
  const auto caller =
      ctx.lr == 0x82091DC8u
          ? thps8::main_loop_lifetime::CallerClass::ExpectedOwner
          : thps8::main_loop_lifetime::CallerClass::Other;
  const auto producer = CurrentGuestProducer();
  const auto relation =
      producer == 0
          ? thps8::main_loop_lifetime::OwnerRelation::ZeroIdentity
          : thps8::main_loop_lifetime::OwnerRelation::UnresolvedGuest;
  thps8::main_loop_lifetime::CaptureAroundOriginal(
      caller, relation, [&] { __imp__sub_8222A918(ctx, base); });
}

extern "C" REX_FUNC(sub_821FAC60) {
  // Snapshot closed caller/owner evidence before retail can mutate volatile
  // guest state. Publish readiness only after the exactly-once import returns.
  // The seed adapter calls this import directly, so it cannot recurse here.
  const auto return_address = ctx.lr;
  const auto entry_owner = CurrentGuestProducer();
  __imp__sub_821FAC60(ctx, base);
  const auto retail_result = ctx;
  const auto return_owner = CurrentGuestProducer();
  thps8::hooks::TitleStateHooks::ExecuteLinkedPendingSeedAfterRetail(
      return_address, entry_owner, return_owner, ctx, base);
  // Nested guest calls may modify every volatile register plus FPSCR. Retail's
  // complete post-original result remains the wrapper's externally visible
  // result regardless of seed success or failure.
  ctx = retail_result;
}

extern "C" REX_FUNC(sub_8239D940) {
  const auto return_address = ctx.lr;
  __imp__sub_8239D940(ctx, base);
  const auto result = ctx.r3.u64;
  // Ordinary file opens are byte-for-byte pass-through. Only an inner open
  // reached through the stacked seed LoadPak scope can escape before the
  // generated caller dereferences a null handle.
  thps8::thp8_seed_guest::EscapeFailedOpenForActiveSeed(return_address,
                                                           result);
  ctx.r3.u64 = result;
}

extern "C" REX_FUNC(sub_823979A8) {
  const auto boundary_caller = ctx.lr;
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::fixed_iteration::Boundary pacing(ctx.lr);
#endif
  // Every strong override preserves retail execution before attempting to
  // acquire diagnostic production admission. A sealed/missing sink therefore
  // changes only observation, never title behavior.
  const auto thread = CurrentGuestProducer();
  __imp__sub_823979A8(ctx, base);
  // Benchmark determinism: force the just-published scaled frame delta before
  // the consumer chain reads it. Default-off; see deterministic_guest_delta.h.
  thps8::deterministic_delta::runtime::AfterTimingUpdater();
  // This strong override exists only in diagnostics builds. Reaching it on
  // the active A918 TLS scope proves that the previously unresolved guest is
  // the same thread executing the established Main boundary. Repeated
  // boundaries are an idempotent observation of that one scope.
  (void)thps8::main_loop_lifetime::ResolveCurrentScopeAsBoundaryOwner();
  const auto task_visit =
      thps8::main_tail_task_visit::CloseIntervalAtBoundary(thread);
  if (task_visit.completed) {
    const auto disposition =
        thps8::hooks::TitleStateHooks::ObserveLinkedMainTailTaskVisitCompleted(
            task_visit.evidence);
    thps8::main_tail_task_visit::CompleteCaptureReport(disposition);
  }
  (void)thps8::hooks::TitleStateHooks::DispatchLinked(ctx, base);
  thps8::main_iteration::CheckTermination<rex::system::XThread>(boundary_caller,
                                                            ctx);
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  if (boundary_caller == 0x8222AB0C)
    thps8::matrix_writer_window::runtime::EndIteration(
        thps8::fixed_iteration::state.ticket.iteration);
  thps8::main_iteration_phase::NaturalIterationBoundary(boundary_caller);
  pacing.Complete(ctx);
#endif
}

#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
extern "C" REX_FUNC(sub_820FC990) {
  thps8::core_clock::runtime::Scope scope(ctx.lr, ctx.r3.u32);
  __imp__sub_820FC990(ctx, base);
  scope.Complete();
}

extern "C" REX_FUNC(sub_820F6978) {
  thps8::displacement::runtime::Scope witness(ctx.lr, ctx.r3.u32);
  thps8::collision_query::runtime::ChildScope queries(ctx.lr, ctx.r3.u32);
  __imp__sub_820F6978(ctx, base);
}

extern "C" REX_FUNC(sub_820E5048) {
  thps8::collision_query::runtime::QueryScope query(ctx.lr, ctx.r3.u32);
  __imp__sub_820E5048(ctx, base);
  query.Complete(ctx.r3.u32);
}

extern "C" REX_FUNC(sub_8221BC60) {
  thps8::collision_query::runtime::BodyScope body(ctx.lr, ctx.r3.u32);
  thps8::query_consumption::runtime::Scope consumption(ctx);
  thps8::collector_writer::runtime::Scope writers(ctx);
  __imp__sub_8221BC60(ctx, base);
  writers.Complete(ctx);
  consumption.Complete(ctx);
}

extern "C" REX_FUNC(sub_820DA1A8) {
  thps8::core_reconstruction::runtime::Scope reconstruction(ctx);
  thps8::matrix_writer_window::runtime::ReconstructionScope writer_reconstruction(ctx);
  __imp__sub_820DA1A8(ctx, base);
  writer_reconstruction.Complete(ctx);
  reconstruction.Complete(ctx);
}

extern "C" REX_FUNC(sub_8248D6B8) {
  thps8::collision_query::runtime::ShapeScope shape(ctx);
  __imp__sub_8248D6B8(ctx, base);
}

extern "C" REX_FUNC(sub_82458198) {
  thps8::collision_query::traversal::runtime::LeafScope leaf(ctx);
  __imp__sub_82458198(ctx, base);
  leaf.Complete();
}

extern "C" REX_FUNC(sub_824A5C08) {
  thps8::collision_query::traversal::runtime::SetupScope setup(ctx);
  __imp__sub_824A5C08(ctx, base);
  setup.Complete();
}

extern "C" REX_FUNC(sub_824A4C30) {
  thps8::collision_query::traversal::runtime::FrameScope frame(ctx);
  __imp__sub_824A4C30(ctx, base);
  frame.Complete();
}

extern "C" REX_FUNC(sub_82453BE0) {
  thps8::collector_publication::runtime::PrimitiveEntering();
  thps8::triangle_primitive::runtime::Scope primitive(ctx);
  __imp__sub_82453BE0(ctx, base);
  primitive.Complete(ctx);
  thps8::collector_publication::runtime::AcceptPrimitive(primitive);
}

extern "C" REX_FUNC(sub_8245E280) {
  thps8::collector_publication::runtime::ChildScope child(ctx);
  __imp__sub_8245E280(ctx, base);
  child.Complete(ctx);
}

extern "C" REX_FUNC(sub_82200FD0) {
  thps8::collector_publication::runtime::CallbackScope callback(ctx);
  thps8::collector_writer::runtime::CallbackScope writer_callback(ctx);
  thps8::collector_orientation::runtime::Scope orientation(ctx);
  __imp__sub_82200FD0(ctx, base);
  orientation.Complete(ctx);
  writer_callback.Complete(ctx);
  callback.Complete(ctx);
}

extern "C" REX_FUNC(sub_820CE408) {
  thps8::sibling_clock::runtime::Scope scope(
      thps8::sibling_clock::Kind::Adjustment, ctx.lr, ctx.r3.u32);
  __imp__sub_820CE408(ctx, base);
  scope.Complete();
}

extern "C" REX_FUNC(sub_820CD950) {
  thps8::sibling_clock::runtime::AdjustmentHelperScope scope(ctx.lr, ctx.r3.u32);
  __imp__sub_820CD950(ctx, base);
}

extern "C" REX_FUNC(sub_82113C28) {
  thps8::sibling_clock::runtime::Scope scope(
      thps8::sibling_clock::Kind::Rotation, ctx.lr, ctx.r3.u32);
  thps8::rotation_matrix::runtime::Scope matrix(ctx);
  __imp__sub_82113C28(ctx, base);
  matrix.Complete(ctx);
  scope.Complete();
}

extern "C" REX_FUNC(sub_820FD300) {
  thps8::finalizer_matrix::runtime::Scope finalizer(ctx);
  thps8::matrix_writer_window::runtime::FinalizerScope writer_finalizer(ctx);
  __imp__sub_820FD300(ctx, base);
  writer_finalizer.Complete(ctx);
  finalizer.Complete(ctx);
}

extern "C" REX_FUNC(sub_820D7C08) {
  thps8::core_clock::runtime::AfterRetailGates(ctx.lr, ctx.r3.u32);
  __imp__sub_820D7C08(ctx, base);
}

extern "C" REX_FUNC(sub_8221E440) {
  thps8::collision_query::runtime::ObjectVisitScope query_visit(ctx.lr, ctx.r3.u32);
  thps8::sibling_clock::ObjectUpdateBoundary clock_boundary(
      thps8::core_clock::runtime::sibling_certificate);
  thps8::main_iteration_phase::ObserveObjectUpdateEntry(ctx.lr, ctx.r3.u32);
  thps8::matrix_writer_window::runtime::VisitScope writer_visit(ctx);
  __imp__sub_8221E440(ctx, base);
  writer_visit.Complete(ctx);
}

extern "C" REX_FUNC(sub_823ABCE8) {
  thps8::fixed_iteration::PollObservedInput(ctx, base, &__imp__sub_823ABCE8);
}

extern "C" REX_FUNC(sub_823602F8) {
  thps8::render_job_range::runtime::CacheMainAtSnapshotEntry(ctx);
  thps8::render_handoff::runtime::SnapshotPublishScope handoff(ctx);
  __imp__sub_823602F8(ctx, base);
  handoff.Complete(ctx);
  thps8::render_job_range::runtime::FlushAtSnapshotReturn(ctx);
}

extern "C" REX_FUNC(sub_8235E308) {
  thps8::render_handoff::runtime::SnapshotAdoptScope handoff(ctx);
  __imp__sub_8235E308(ctx, base);
  handoff.Complete(ctx);
}

extern "C" REX_FUNC(sub_8235C798) {
  thps8::render_handoff::runtime::ListPublishScope handoff(ctx);
  __imp__sub_8235C798(ctx, base);
  handoff.Complete(ctx);
}

extern "C" REX_FUNC(sub_8235C590) {
  thps8::render_job_range::runtime::BuildScope build(ctx);
  __imp__sub_8235C590(ctx, base);
  build.Complete(ctx);
}

extern "C" REX_FUNC(sub_8235A888) {
  thps8::render_handoff::runtime::ListTakeScope handoff(ctx);
  __imp__sub_8235A888(ctx, base);
  handoff.Complete(ctx);
}

extern "C" REX_FUNC(sub_8235A878) {
  thps8::render_handoff::runtime::ListDiscardScope handoff(ctx);
  __imp__sub_8235A878(ctx, base);
  handoff.Complete(ctx);
}

extern "C" REX_FUNC(sub_822367D8) {
  thps8::main_owner_callback::runtime::Scope callback(0x822367D8, ctx);
  __imp__sub_822367D8(ctx, base);
  callback.Complete(ctx);
}

extern "C" REX_FUNC(sub_82237818) {
  thps8::main_owner_callback::runtime::Scope callback(0x82237818, ctx);
  __imp__sub_82237818(ctx, base);
  callback.Complete(ctx);
}

extern "C" REX_FUNC(sub_822380D8) {
  thps8::main_owner_message::runtime::DispatchRun dispatch(ctx);
  __imp__sub_822380D8(ctx, base);
  dispatch.Complete(ctx);
}

extern "C" REX_FUNC(sub_82233F28) {
  thps8::main_owner_callback::runtime::ChildScope child(ctx);
  thps8::main_owner_message::runtime::ChildRun messages(ctx);
  __imp__sub_82233F28(ctx, base);
  messages.Complete(ctx);
  child.Complete(ctx);
}

extern "C" REX_FUNC(sub_821F0860) {
  thps8::main_iteration_phase::PhaseListScope phase(ctx.lr);
  thps8::task_dispatch::runtime::ListScope dispatch(ctx.lr, ctx);
  __imp__sub_821F0860(ctx, base);
  dispatch.Complete(ctx);
}

extern "C" REX_FUNC(sub_821F0338) {
  thps8::task_dispatch::runtime::TraversalScope dispatch(ctx);
  __imp__sub_821F0338(ctx, base);
  dispatch.Complete(ctx);
}

extern "C" REX_FUNC(sub_82141998) {
  const auto caller = ctx.lr;
  std::uint32_t callback = 0;
  const bool readable =
      thps8::main_iteration_phase::ShouldCaptureTask(caller) &&
      thps8::main_iteration_phase::ReadTaskCallback(ctx.r3.u32, &callback);
  thps8::main_iteration_phase::PhaseTaskScope phase(caller, callback, readable);
  __imp__sub_82141998(ctx, base);
}
#endif

extern "C" REX_FUNC(sub_8235E018) {
  // The sole generated caller uses LR 0x8235C8C4. Save only its closed caller
  // class and the equality-only guest-thread token before retail can mutate
  // volatile state. The normal-return tap uses those saved host scalars and
  // never re-reads ctx or base after the exactly-once import call.
  const auto caller = thps8::main_handoff::ClassifyAckCaller(ctx.lr);
  const auto thread = CurrentGuestProducer();
  thps8::main_handoff::CaptureAckEnter(caller, thread);
  __imp__sub_8235E018(ctx, base);
  thps8::main_handoff::CaptureAckReturn(caller, thread);
}

extern "C" REX_FUNC(sub_8235E0B8) {
  // Only lock-free diagnostics-private composition precedes retail. The sole
  // import call remains original-first; a completed pointer-free observation
  // crosses into the bounded hooks ingress only after retail returns.
  const auto thread = CurrentGuestProducer();
  thps8::main_handoff::CaptureCoordinatorEnter(thread);
  __imp__sub_8235E0B8(ctx, base);
  const auto result = thps8::main_handoff::CaptureCoordinatorReturn(thread);
  if (result.completed) {
    thps8::main_tail_task_visit::BeginInterval(thread);
    const auto disposition =
        thps8::hooks::TitleStateHooks::ObserveLinkedMainHandoffCompleted(
            result.evidence);
    thps8::main_handoff::CompleteCaptureReport(disposition);
  }
}

extern "C" REX_FUNC(sub_82324C18) {
  // The sole generated caller uses LR 0x8222AB04. Retain only that closed
  // caller class and the equality-only thread relation before retail mutates
  // volatile guest state; neither value is exposed in evidence.
  const auto caller =
      ctx.lr == 0x8222AB04u
          ? thps8::main_tail_task_visit::TaskCaller::ExpectedMainTail
          : thps8::main_tail_task_visit::TaskCaller::Unknown;
  const auto thread = CurrentGuestProducer();
  thps8::main_tail_task_visit::TaskEnter(caller, thread);
  __imp__sub_82324C18(ctx, base);
  thps8::main_tail_task_visit::TaskReturn(caller, thread);
}

extern "C" REX_FUNC(sub_8217DD38) {
  // The only proven Main-tail caller is LR 0x8222AB08. Capture its closed
  // caller class and equality-only thread relation before retail; the normal
  // return tap uses only those saved host scalars and never re-reads ctx.
  const auto caller =
      ctx.lr == 0x8222AB08u
          ? thps8::main_tail_task_visit::OpaqueCaller::ExpectedMainTail
          : thps8::main_tail_task_visit::OpaqueCaller::Unknown;
  const auto thread = CurrentGuestProducer();
  thps8::main_tail_task_visit::OpaqueScanEnter(caller, thread);
  __imp__sub_8217DD38(ctx, base);
  thps8::main_tail_task_visit::OpaqueScanReturn(caller, thread);
}

extern "C" REX_FUNC(sub_82189530) {
  const std::uint32_t owner = ctx.r3.u32;
  const std::uint8_t requested = static_cast<std::uint8_t>(ctx.r4.u32);
  const auto caller = thps8::pause::ClassifyPauseCaller(ctx.lr);
  thps8::pause::CapturePauseSetterAfterOriginal(
      {.original = &CallOriginalPauseSetter,
       .read = &ReadCheckedGuestByte,
       .observe = &ObservePauseSetter},
      &ctx, base, owner, requested, caller);
}

extern "C" REX_FUNC(sub_822DE058) {
  // Retain volatile ingress facts before retail execution. The capture helper
  // invokes the import first and exactly once, then performs only checked
  // diagnostic reads using these anonymized scalar facts.
  const std::uint32_t owner = ctx.r3.u32;
  const std::uint8_t caller_state = static_cast<std::uint8_t>(ctx.r4.u32);
  const auto caller = thps8::movie::ClassifyMovieCaller(ctx.lr);
  // Capture the equality-only producer identity before retail execution. It
  // travels beside the pointer-free observation and is never serialized.
  thps8::movie::BoundaryOwnerToken producer_owner = 0;
  if (rex::system::XThread::IsInThread()) {
    auto *thread = rex::system::XThread::GetCurrentThread();
    if (thread != nullptr && thread->is_guest_thread()) {
      producer_owner = reinterpret_cast<std::uintptr_t>(thread);
    }
  }
  thps8::movie::CaptureMovieUpdaterAfterOriginal(
      {.original = &CallOriginalMovieUpdater,
       .read = &ReadCheckedGuestRange,
       .observe = &ObserveMovieUpdater},
      &ctx, base, owner, caller_state, producer_owner, caller);
}

extern "C" REX_FUNC(sub_822DF638) {
  // Retain volatile ABI facts before retail mutates the registry, then let the
  // shared capture adapter call retail exactly once and inspect only checked
  // post-state. The resulting evidence remains diagnostic-only.
  const std::uint32_t manager = ctx.r3.u32;
  const std::uint32_t object = ctx.r4.u32;
  const std::uint32_t requested_key = ctx.r5.u32;
  const auto caller = thps8::skater::ClassifyRegisterCaller(ctx.lr);
  const auto producer = CurrentGuestProducer();
  thps8::skater::CaptureRegistryOperationAfterOriginal(
      {.original = &CallOriginalRegistryInsert,
       .read = &ReadCheckedGuestRange,
       .observe = &ObserveSkaterRegistry},
      &ctx, base, manager, object, requested_key, producer, caller);
}

extern "C" REX_FUNC(sub_822DF100) {
  const std::uint32_t manager = ctx.r3.u32;
  const std::uint32_t object = ctx.r4.u32;
  const auto caller = thps8::skater::ClassifyUnregisterCaller(ctx.lr);
  const auto producer = CurrentGuestProducer();
  thps8::skater::CaptureRegistryOperationAfterOriginal(
      {.original = &CallOriginalRegistryRemove,
       .read = &ReadCheckedGuestRange,
       .observe = &ObserveSkaterRegistry},
      &ctx, base, manager, object, 0, producer, caller);
}

extern "C" REX_FUNC(sub_82304420) {
  const auto caller = thps8::loading_screen::ClassifyCaller(ctx.lr);
  const auto producer = CurrentGuestProducer();
  thps8::loading_screen::CaptureAfterOriginal(
      {.original = &CallOriginalLoadingScreenShow,
       .read = &ReadCheckedGuestRange,
       .observe = &ObserveLoadingScreen},
      &ctx, base, thps8::loading_screen::Operation::Show, caller, producer);
}

extern "C" REX_FUNC(sub_823044B8) {
  const auto caller = thps8::loading_screen::ClassifyCaller(ctx.lr);
  const auto producer = CurrentGuestProducer();
  thps8::loading_screen::CaptureAfterOriginal(
      {.original = &CallOriginalLoadingScreenHide,
       .read = &ReadCheckedGuestRange,
       .observe = &ObserveLoadingScreen},
      &ctx, base, thps8::loading_screen::Operation::Hide, caller, producer);
}

extern "C" REX_FUNC(sub_8217CF98) {
  const std::uint32_t saved_lr = ctx.lr;
  const std::uint32_t saved_manager = ctx.r3.u32;
  const std::uint32_t saved_level_id = ctx.r4.u32;
  const auto producer = CurrentGuestProducer();
  auto lease =
      thps8::hooks::TitleStateHooks::AcquireLinkedLevelLaunchProducer();
  LevelLaunchOriginalContext original_context{.lease = &lease};
  thps8::level_launch::CaptureOps ops{
      .original_context = &original_context,
      .original = &CallOriginalLevelLaunch,
      .read = &ReadCheckedGuestRange,
      .counters = lease.CaptureCounters(),
  };
  if (lease) {
    ops.observation_context = &lease;
    ops.observe = &ObserveLevelLaunch;
  }
  thps8::level_launch::CaptureAroundOriginal(
      ops, &ctx, base, saved_manager, saved_level_id,
      thps8::level_launch::ClassifyCaller(saved_lr), producer);
}

extern "C" REX_FUNC(sub_822B5A78) {
  const std::uint32_t saved_lr = ctx.lr;
  const std::uint64_t saved_input_r3 = ctx.r3.u64;
  (void)saved_input_r3;
  if (g_level_launch_v55_branch_lease_depth == 0) {
    __imp__sub_822B5A78(ctx, base);
    return;
  }
  auto &lease = *g_level_launch_v55_branch_leases[
      g_level_launch_v55_branch_lease_depth - 1];
  const auto before =
      g_level_launch_v55_branch_capture.SnapshotCounters();
  const auto before_depth = g_level_launch_v55_branch_capture.ActiveDepth();
  // The helper executes the distinct retail import exactly once, observes the
  // full returned r3 only against the exact top V51 context/base frame, and
  // returns that opaque value without restoring or otherwise changing ABI
  // state produced by retail.
  (void)thps8::level_launch_v55_branch::CaptureAroundOriginal(
      g_level_launch_v55_branch_capture, nullptr,
      &CallOriginalLevelLaunchV55Branch, &ctx, base, saved_lr);
  AccumulateLevelLaunchV55BranchCapture(lease, before, before_depth);
}

extern "C" REX_FUNC(sub_8217DBE0) {
  const auto producer = CurrentGuestProducer();
  auto lease =
      thps8::hooks::TitleStateHooks::AcquireLinkedLevelLaunchFollowupProducer();
  thps8::level_launch_followup::CaptureOps ops{
      .original = &CallOriginalLevelLaunchFollowup,
      .read = &ReadCheckedGuestRange,
      .counters = lease.CaptureCounters(),
  };
  if (lease) {
    ops.observation_context = &lease;
    ops.observe = &ObserveLevelLaunchFollowup;
  }
  thps8::level_launch_followup::CaptureAroundOriginal(ops, &ctx, base,
                                                       producer);
}

extern "C" REX_FUNC(sub_8217D3C0) {
  const std::uint32_t saved_lr = ctx.lr;
  const std::uint64_t saved_r3 = ctx.r3.u64;
  const std::uint64_t saved_r4 = ctx.r4.u64;
  const std::uint64_t saved_r5 = ctx.r5.u64;
  const std::uint64_t saved_r6 = ctx.r6.u64;
  const std::uint64_t saved_r7 = ctx.r7.u64;
  const std::uint64_t saved_r8 = ctx.r8.u64;
  const std::uint64_t saved_r9 = ctx.r9.u64;
  const std::uint64_t saved_r10 = ctx.r10.u64;
  const auto producer = CurrentGuestProducer();
  auto lease =
      thps8::hooks::TitleStateHooks::AcquireLinkedLevelLaunchCoreProducer();
  thps8::level_launch_core::CaptureOps ops{
      .original = &CallOriginalLevelLaunchCore,
      .counters = lease.CaptureCounters(),
  };
  if (lease) {
    ops.observation_context = &lease;
    ops.observe = &ObserveLevelLaunchCore;
  }
  ctx.lr = saved_lr;
  ctx.r3.u64 = saved_r3;
  ctx.r4.u64 = saved_r4;
  ctx.r5.u64 = saved_r5;
  ctx.r6.u64 = saved_r6;
  ctx.r7.u64 = saved_r7;
  ctx.r8.u64 = saved_r8;
  ctx.r9.u64 = saved_r9;
  ctx.r10.u64 = saved_r10;
  thps8::level_launch_core::CaptureAroundOriginal(
      ops, &ctx, base, saved_lr, producer);
}

extern "C" REX_FUNC(sub_8217D258) {
  // Retain only the exact direct-caller LR and volatile scalar inputs before
  // retail. CaptureAroundOriginal owns the one distinct import call and does
  // not write guest context, so every full PPCContext mutation made by retail
  // remains visible to its caller.
  const std::uint32_t saved_lr = ctx.lr;
  const std::uint32_t saved_manager = ctx.r3.u32;
  const std::uint32_t saved_proposed = ctx.r4.u32;
  const auto producer = CurrentGuestProducer();
  auto lease = thps8::hooks::TitleStateHooks::
      AcquireLinkedManagerSlotTransferV56Producer();
  thps8::manager_slot_transfer_v56::CaptureCounters counters{};
  thps8::manager_slot_transfer_v56::CaptureOps ops{
      .original = &CallOriginalManagerSlotTransferV56,
      .read = &ReadCheckedGuestRange,
  };
  if (lease) {
    ops.observation_context = &lease;
    ops.observe = &ObserveManagerSlotTransferV56;
  }
  try {
    thps8::manager_slot_transfer_v56::CaptureAroundOriginal(
        ops, &ctx, base, saved_manager, saved_proposed,
        thps8::manager_slot_transfer_v56::ClassifyCaller(saved_lr), producer,
        counters);
  } catch (...) {
    thps8::hooks::TitleStateHooks::
        AccumulateLinkedManagerSlotTransferV56Capture(lease, counters);
    throw;
  }
  thps8::hooks::TitleStateHooks::
      AccumulateLinkedManagerSlotTransferV56Capture(lease, counters);
}

extern "C" REX_FUNC(sub_8217F700) {
  // Keep the producer lease alive across retail, sink publication, and capture
  // counter publication. The component owns the one original call and never
  // writes guest context, preserving every retail PPCContext result exactly.
  const std::uint32_t saved_lr = ctx.lr;
  const auto producer = CurrentGuestProducer();
  auto lease =
      thps8::hooks::TitleStateHooks::AcquireLinkedRestartLevelV57Producer();
  const auto before = g_restart_level_v57_capture.SnapshotCounters();
  const auto before_depth = g_restart_level_v57_capture.ActiveDepth();
  const bool accounting_root = g_restart_level_v57_outer_wrapper_depth++ == 0;
  try {
    thps8::restart_level_v57::CaptureOuterOriginal(
        g_restart_level_v57_capture, nullptr,
        &CallOriginalRestartLevelV57Outer, &ctx, base, saved_lr, producer,
        lease ? static_cast<void *>(&lease) : nullptr,
        lease ? &ObserveRestartLevelV57 : nullptr);
  } catch (...) {
    --g_restart_level_v57_outer_wrapper_depth;
    if (accounting_root)
      AccumulateRestartLevelV57Capture(lease, before, before_depth);
    throw;
  }
  --g_restart_level_v57_outer_wrapper_depth;
  // Only the outermost linked invocation publishes the shared TLS delta;
  // nested outer wrappers use their own leases for record publication but are
  // already included in this interval and must not double-count counters.
  if (accounting_root)
    AccumulateRestartLevelV57Capture(lease, before, before_depth);
}

extern "C" REX_FUNC(sub_8217E458) {
  const auto producer=CurrentGuestProducer();
  auto lease=thps8::hooks::TitleStateHooks::AcquireLinkedDispatchWindowV73Producer();
  const auto before=g_dispatch_window_v73_capture.SnapshotCounters();
  const auto before_depth=g_dispatch_window_v73_capture.ActiveDepth();
  const bool accounting_root=before_depth==0;
  try {
    thps8::dispatch_window_v73::CaptureOuterOriginal(
        g_dispatch_window_v73_capture,nullptr,&CallOriginalDispatchWindowV73Outer,
        &ctx,base,producer,lease?static_cast<void*>(&lease):nullptr,
        lease?&ObserveDispatchWindowV73:nullptr);
  } catch (...) {
    if(accounting_root)AccumulateDispatchWindowV73Capture(lease,before,before_depth);
    throw;
  }
  if(accounting_root)AccumulateDispatchWindowV73Capture(lease,before,before_depth);
}

extern "C" REX_FUNC(sub_8220EBC8) {
#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
  if (g_capture_menu_enabled.load(std::memory_order_acquire) &&
      CurrentGuestProducer() != 0)
    RevokeCaptureMenuLifecycle(ctx.r4.u32);
#endif
  __imp__sub_8220EBC8(ctx, base);
}

extern "C" REX_FUNC(sub_8220EF50) {
#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
  if (g_capture_menu_enabled.load(std::memory_order_acquire) &&
      CurrentGuestProducer() != 0)
    RevokeCaptureMenuLifecycle(ctx.r4.u32);
#endif
  __imp__sub_8220EF50(ctx, base);
}

extern "C" REX_FUNC(sub_8220E258) {
#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
  const auto link_register = static_cast<std::uint32_t>(ctx.lr);
  const auto vm = ctx.r3.u32;
  std::uintptr_t owner = 0;
  thps8::retail_ui::CaptureMenuVmReturnState before;
  if (g_capture_menu_enabled.load(std::memory_order_acquire) &&
      link_register == 0x8220FB34u) {
    owner = CurrentGuestProducer();
    if (owner != 0)
      before = ReadCaptureMenuVmReturn(vm, true);
  }
#endif
  __imp__sub_8220E258(ctx, base);
#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
  if (before.valid && CurrentGuestProducer() == owner) {
    const auto retail_result = ctx;
    const auto after = ReadCaptureMenuVmReturn(vm, false);
    if (thps8::retail_ui::CaptureMenuVmCompleted(link_register, before, after)) {
      PublishCaptureMenuVmCompletion(before.script, owner);
      const bool anchor = before.script == kCaptureIntroMovieCreate &&
          g_capture_intro_movie_anchor.load(std::memory_order_acquire) != 0;
      REXLOG_INFO("[capture-menu] vm-complete key={:08X} caller={:08X} "
                  "depth={}->{} anchor={}", before.script,
                  before.depth != 0 ? before.parent_script : 0u,
                  before.depth, after.depth, anchor);
    }
    ctx = retail_result;
  }
#endif
}

extern "C" REX_FUNC(sub_822109A0) {
  const auto lr=ctx.lr;const auto key=ctx.r3.u32;
  const auto entry_owner=CurrentGuestProducer();
#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
  if (g_capture_menu_enabled.load(std::memory_order_acquire) && entry_owner != 0)
    RevokeCaptureMenuLifecycle(key);
#endif
  const auto ui_tree_destroy_token =
      thps8::hooks::IsAuthoredSettingsStateDestroyScript(key)
          ? thps8::hooks::TitleStateHooks::
                CaptureLinkedUiTreeDestroyBeforeRetail(key, entry_owner)
          : std::nullopt;
  if(g_dispatch_window_v73_capture.ActiveDepth()!=0){
    thps8::dispatch_window_v73::CallDispatchOriginal(
        g_dispatch_window_v73_capture,nullptr,&CallOriginalDispatchWindowV73Dispatch,
        &ctx,base,lr,key);
  } else {
    auto lease=thps8::hooks::TitleStateHooks::AcquireLinkedDispatchWindowV73Producer();
    const auto before=g_dispatch_window_v73_capture.SnapshotCounters();
    const auto before_depth=g_dispatch_window_v73_capture.ActiveDepth();
    try { thps8::dispatch_window_v73::CallDispatchOriginal(
        g_dispatch_window_v73_capture,nullptr,&CallOriginalDispatchWindowV73Dispatch,
        &ctx,base,lr,key); }
    catch(...){AccumulateDispatchWindowV73Capture(lease,before,before_depth);throw;}
    AccumulateDispatchWindowV73Capture(lease,before,before_depth);
  }
  const auto retail_result=ctx;
  const auto return_owner=CurrentGuestProducer();
  constexpr std::uint32_t kCycleWindowSizeScript = 0x6008670Eu;
  constexpr std::uint32_t kCycleMonitorScript = 0x75687C48u;
  constexpr std::uint32_t kCycleFullscreenScript = 0x512BDB2Au;
  constexpr std::uint32_t kCycleOutputFitScript = 0xA036290Cu;
  constexpr std::uint32_t kSettingsBackScript = 0x70492CA4u;
  constexpr std::uint32_t kCreateDirtyDialogScript = 0xDA00181Cu;
  constexpr std::uint32_t kApplyScript = 0x20095D99u;
  constexpr std::uint32_t kDiscardScript = 0xD6958A37u;
  constexpr std::uint32_t kContinueScript = 0x99621A2Fu;
  constexpr std::uint32_t kExitSettingsScript = 0xBE3D0F35u;
  const bool settings_menu_script =
      key == thps8::hooks::kSettingsMenuCreateScript ||
      key == thps8::hooks::kAboutMenuCreateScript ||
      key == thps8::hooks::kDisplayMenuCreateScript ||
      key == thps8::hooks::kGraphicsMenuCreateScript ||
      key == thps8::hooks::kAudioMenuCreateScript ||
      key == thps8::hooks::kControlsMenuCreateScript ||
      key == thps8::hooks::kProfilesMenuCreateScript ||
      thps8::hooks::IsAuthoredSettingsStateDestroyScript(key) ||
      key == thps8::hooks::kControlsMenuToggleRumbleScript ||
      key == thps8::hooks::kDisplayMenuToggleTrickStringScript ||
      key == thps8::hooks::kDisplayMenuDecrementBrightnessScript ||
      key == thps8::hooks::kDisplayMenuIncrementBrightnessScript ||
      key == thps8::hooks::kSettingsMenuOpenProfilesScript ||
      key == thps8::hooks::kSettingsMenuTogglePerformanceScript ||
      key == kCycleWindowSizeScript ||
      key == kCycleMonitorScript || key == kCycleFullscreenScript ||
      key == kCycleOutputFitScript ||
      key == kSettingsBackScript || key == kCreateDirtyDialogScript ||
      key == kApplyScript || key == kDiscardScript ||
      key == kContinueScript || key == kExitSettingsScript ||
      key == thps8::hooks::kRestartRequiredDialogScript ||
      key == thps8::hooks::kRestartNowScript ||
      key == thps8::hooks::kRestartLaterScript ||
      key == thps8::hooks::kRestartReviewScript ||
      key == thps8::hooks::kRestartReviewBackScript ||
      key == thps8::hooks::kRestartUnavailableDialogScript ||
      key == thps8::hooks::kRevisionConflictDialogScript ||
      key == thps8::hooks::kSaveFailedDialogScript ||
      key == thps8::hooks::kDurabilityUncertainDialogScript ||
      key == thps8::hooks::kApplyRecoveryContinueScript;
  if (g_authored_menu_run_script_active) {
    if (settings_menu_script) {
      thps8::hooks::TitleStateHooks::
          ObserveLinkedSettingsMenuScriptAfterRetail(
              key, entry_owner, return_owner, ctx, base,
              !thps8::hooks::IsAuthoredSettingsStateLifecycleScript(key),
              ui_tree_destroy_token);
    }
  } else if (key == thps8::hooks::kPauseOptionsCreateScript ||
             key == thps8::hooks::kPauseOptionsDestroyScript ||
             settings_menu_script) {
    struct ActivationScope final {
      ActivationScope() noexcept { g_authored_menu_run_script_active = true; }
      ~ActivationScope() { g_authored_menu_run_script_active = false; }
    } scope;
    if (key == thps8::hooks::kPauseOptionsCreateScript) {
      thps8::hooks::TitleStateHooks::
          ObserveLinkedPauseOptionsCreateAfterRetail(
              entry_owner, return_owner, ctx, base);
    } else if (key == thps8::hooks::kPauseOptionsDestroyScript) {
      thps8::hooks::TitleStateHooks::
          ObserveLinkedPauseOptionsDestroyAfterRetail(
              entry_owner, return_owner, ctx, base);
    } else {
      thps8::hooks::TitleStateHooks::
          ObserveLinkedSettingsMenuScriptAfterRetail(
              key, entry_owner, return_owner, ctx, base, false,
              ui_tree_destroy_token);
    }
    // Authored follow-up guest calls may mutate every register. The original
    // script's complete post-retail result remains authoritative.
    ctx=retail_result;
  }
  // The native exit's row (native_exit.h): after the stock options pages are built.
  thps::native_exit::AfterRunScript(key, ctx, base);
}

extern "C" REX_FUNC(sub_82228628) {
  const auto event = ctx.r4.u32;
  const auto target = ctx.r5.u32;
  const bool settings_candidate =
      thps8::input::IsProvenSettingsInputCandidate(event, target);
  const auto entry_owner =
      settings_candidate ? CurrentGuestProducer() : std::uintptr_t{0};
  if (settings_candidate) {
    thps8::hooks::TitleStateHooks::ObserveLinkedSettingsMenuEventBeforeRetail(
        event, target, entry_owner);
  }
  __imp__sub_82228628(ctx, base);
  if (thps::native_exit::IsWatchedEvent(event, target))
    thps::native_exit::AfterMenuEvent(event, target);
  if (!settings_candidate)
    return;
  const auto retail_result = ctx;
  const auto return_owner = CurrentGuestProducer();
  thps8::hooks::TitleStateHooks::ObserveLinkedSettingsMenuEventAfterRetail(
      event, target, entry_owner, return_owner, ctx, base);
#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
  thps8::hooks::TitleStateHooks::ReadLinkedSettingsUiForDiagnostic(
      event, target, entry_owner, return_owner,
      [](std::uint32_t captured_event, std::uint32_t captured_target) noexcept {
        thps8::retail_ui::LogSnapshot(captured_event, captured_target,
                                     &ReadCheckedGuestRange);
      });
#endif
  // Presentation may mutate every register. Retail's complete post-call
  // context remains authoritative to the generated caller.
  ctx = retail_result;
}

extern "C" REX_FUNC(sub_8219E128) {
  const std::uint32_t saved_lr = ctx.lr;
  if (g_restart_level_v57_outer_wrapper_depth != 0) {
    // An admitted outer lease spans this nested call and will publish the
    // complete TLS delta after retail returns.
    thps8::restart_level_v57::CallConsumerOriginal(
        g_restart_level_v57_capture, nullptr,
        &CallOriginalRestartLevelV57Consumer, &ctx, base, saved_lr);
    return;
  }

  // Preserve transparent accounting for consumer traffic outside a qualified
  // outer scope without attributing it to a RestartLevel transaction.
  auto lease =
      thps8::hooks::TitleStateHooks::AcquireLinkedRestartLevelV57Producer();
  const auto before = g_restart_level_v57_capture.SnapshotCounters();
  const auto before_depth = g_restart_level_v57_capture.ActiveDepth();
  try {
    thps8::restart_level_v57::CallConsumerOriginal(
        g_restart_level_v57_capture, nullptr,
        &CallOriginalRestartLevelV57Consumer, &ctx, base, saved_lr);
  } catch (...) {
    AccumulateRestartLevelV57Capture(lease, before, before_depth);
    throw;
  }
  AccumulateRestartLevelV57Capture(lease, before, before_depth);
}

extern "C" REX_FUNC(sub_821DECD0) {
  // Snapshot all evidence-classified inputs at wrapper entry. The component
  // owns exactly one call through the distinct import and this wrapper never
  // restores PPCContext, so every retail mutation (including full-width r3)
  // remains visible to the caller.
  const std::uint64_t saved_lr = ctx.lr;
  const std::uint64_t saved_r3 = ctx.r3.u64;
  const std::uint64_t saved_r4 = ctx.r4.u64;
  const auto producer = CurrentGuestProducer();
  auto lease =
      thps8::hooks::TitleStateHooks::AcquireLinkedNotifyBailDoneV58Producer();
  const auto before = g_notify_bail_done_v58_capture;
  const bool accounting_root = g_notify_bail_done_v58_wrapper_depth++ == 0;
  thps8::notify_bail_done_v58::CaptureOps ops{
      .original = &CallOriginalNotifyBailDoneV58,
  };
  if (lease) {
    ops.observation_context = &lease;
    ops.observe = &ObserveNotifyBailDoneV58;
  }
  try {
    (void)thps8::notify_bail_done_v58::CaptureAroundOriginal(
        ops, &ctx, base, saved_lr, saved_r3, saved_r4, producer,
        g_notify_bail_done_v58_capture);
  } catch (...) {
    --g_notify_bail_done_v58_wrapper_depth;
    if (accounting_root)
      AccumulateNotifyBailDoneV58Capture(lease, before);
    throw;
  }
  --g_notify_bail_done_v58_wrapper_depth;
  // Nested wrappers publish their own evidence through their own leases, but
  // their counter changes are already included in the outermost TLS delta.
  if (accounting_root)
    AccumulateNotifyBailDoneV58Capture(lease, before);
}

extern "C" REX_FUNC(sub_82291BF8) {
  // Exact void ABI: retain only ingress facts before capture. The helper owns
  // checked pre-read -> one retail import -> checked post-read -> sink, and
  // this wrapper never writes result registers.
  const std::uint32_t owner = ctx.r3.u32;
  const std::uint32_t requested_camera = ctx.r4.u32;
  const auto caller = thps8::camera_lifecycle::ClassifyAssignmentCaller(ctx.lr);
  const auto producer = CurrentGuestProducer();
  thps8::camera_lifecycle::CaptureAssignment(
      LifecycleOps(&CallOriginalCameraAssignment), &ctx, base, owner,
      requested_camera, caller, producer);
}

extern "C" REX_FUNC(sub_823230F0) {
  const auto caller = thps8::camera_lifecycle::ClassifyCreateCaller(ctx.lr);
  const auto producer = CurrentGuestProducer();
  thps8::camera_lifecycle::CaptureCreate(
      LifecycleOps(&CallOriginalViewportCreate), &ctx, base, caller, producer);
}

extern "C" REX_FUNC(sub_82322E98) {
  // V59 is the outer capture and the existing V26 capture is its composite
  // original. Consequently both diagnostics observe the same authoritative
  // retail transaction and exactly one call reaches the distinct import.
  const std::uint32_t descriptor = ctx.r3.u32;
  const std::uint64_t saved_lr = ctx.lr;
  const std::uint64_t saved_r4 = ctx.r4.u64;
  const auto legacy_caller =
      thps8::camera_registry_producer::ClassifyCaller(ctx.lr);
  const auto producer = CurrentGuestProducer();
  auto lease = thps8::hooks::TitleStateHooks::
      AcquireLinkedViewportRegistryMembershipV59Producer();
  constexpr std::uint32_t kPoolGlobal = 0x829713A8u;
  std::uint32_t encoded_pool = 0;
  const bool canonical =
      saved_lr == thps8::viewport_registry_membership_v59::kCanonicalCallerLr &&
      thps8::viewport_registry_membership_v59::ClassifyRequest(saved_r4) ==
          thps8::viewport_registry_membership_v59::RequestClass::Insert;
  const bool pool_read = lease && canonical && ReadCheckedGuestRange(
      nullptr, kPoolGlobal, &encoded_pool, sizeof(encoded_pool));
  const std::uint32_t pool = pool_read ? std::byteswap(encoded_pool) : 0;
  thps8::producer_allocator_capture_v63::ScopeTicket allocator_scope{};
  thps8::producer_allocator_capture_v63::Counters allocator_before{};
  const bool allocator_scope_attempted = lease && canonical && pool_read && pool != 0;
  if (allocator_scope_attempted)
  {
    allocator_before = thps8::producer_allocator_capture_v63::ThreadCounters();
    allocator_scope = thps8::producer_allocator_capture_v63::BeginScope(
        pool, true);
  }
  RegistryProducerCompositeContext composite{descriptor, legacy_caller,
                                              producer, &lease};
  thps8::viewport_registry_membership_v59::CaptureOps ops{
      .original_context = &composite,
      .original = &CallCompositeRegistryProducer,
      .read = &ReadCheckedGuestRange,
  };
  RegistryV63SinkContext sink{.lease = &lease};
  if (lease) {
    ops.sink_context = &sink;
    ops.sink = &RetainViewportRegistryMembershipV59;
  }
  thps8::viewport_registry_membership_v59::CaptureAroundOriginal(
      ops, &ctx, base, descriptor, saved_lr, saved_r4, producer);
  auto allocator = allocator_scope_attempted
      ? thps8::producer_allocator_capture_v63::EndScope(allocator_scope)
      : thps8::producer_allocator_capture_v63::ScopeSnapshot{};
  const auto allocator_after = allocator_scope_attempted
      ? thps8::producer_allocator_capture_v63::ThreadCounters()
      : allocator_before;
#define V63_DELTA(field)                                                     \
  allocator.counters.field = allocator_after.field - allocator_before.field
  V63_DELTA(calls); V63_DELTA(complete); V63_DELTA(null_results);
  V63_DELTA(foreign); V63_DELTA(missing_scope); V63_DELTA(nested);
  V63_DELTA(duplicate); V63_DELTA(overflow); V63_DELTA(order);
  V63_DELTA(original_threw);
#undef V63_DELTA
  thps8::hooks::TitleStateHooks::ObserveLinkedAllocatorReuseV63Producer(
      lease, allocator, sink.observation, sink.insertion, producer,
      allocator_scope_attempted);
}

// Declared rather than included: the header that defines this cvar also defines the hooks that
// replace the D3D surface, and including it here would define them twice.
REXCVAR_DECLARE(bool, guest_native_d3d_submit);


REXCVAR_DEFINE_BOOL(guest_native_job_census, false, "Guest",
                    "Histogram the job function pointers dispatched by sub_8239F020, and log every render job whose "
                    "object or +308 resource is null regardless of call index.");

extern "C" REX_FUNC(sub_8239A1F0) {
  const auto lr = ctx.lr;
  const auto size = ctx.r4.u32;
  (void)thps8::producer_allocator_capture_v63::CaptureObjectAllocation(
      {.original = &CallOriginalProducerAllocator,
       .read_result = &ResultPointer},
      &ctx, base, ctx.lr, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
  auto *thread = rex::runtime::ThreadState::Get();
  auto *memory = thread != nullptr ? thread->memory() : nullptr;
  ctx.r3.u64 = thps8::thp8_seed_guest::TryAllocateFallbackForActiveSeed(
      lr, ctx.r3.u32, size, memory, &AllocateSeedSystemHeap,
      &FreeSeedSystemHeap);

  // Bounded diagnostic, inside the override this app already owns rather than a second definition of
  // the same address. `sub_8239A1F0` is the title's object allocator (the `r4` this reads as `size`),
  // and the frame loop that calls it dereferences the result three calls later - so when that result is
  // zero, the question is whether the allocator failed or the caller asked for something impossible.
  // Not gated on a cvar: a declared-but-not-bound `REXCVAR_DECLARE` in this translation unit reads
  // its default instead of the value the defining header sets, which made this probe silently
  // inert. Four lines, once, is bounded on its own.
  // Leak or burst? `sub_8234AD38` stores this result into a job's `+308` with no null check, so a zero here
  // becomes the null resource that `sub_8236F898` later dereferences. A **leak** drains the pool through the
  // session and the transition is merely when it runs out; a **burst** allocates faster than completions
  // return, which real hardware also hits. The rate line separates them: a leak's null fraction climbs, a
  // burst's nulls cluster at the transition with none before it.
  static std::atomic<std::uint32_t> probe_calls{0};
  static std::atomic<std::uint32_t> probe_nulls{0};
  const std::uint32_t call_index = probe_calls.fetch_add(1, std::memory_order_relaxed) + 1;
  // Crash B, allocation side: which caller gets memory from this allocator that is NOT one of its pool blocks. The collector that faults in the sweep's free is
  // at 0x300C2000, outside the pool [allocator+1448, allocator+1452); naming the caller and size here says whether the object came from this allocator at all.
  if (ctx.r3.u32 != 0u) {
    const std::uint32_t allocator = REX_LOAD_U32(0x829713A8u);
    if (allocator != 0u && allocator < 0xFFFF0000u) {
      const std::uint32_t low = REX_LOAD_U32(allocator + 1448u), high = REX_LOAD_U32(allocator + 1452u);
      if (low != 0u && high > low && (ctx.r3.u32 < low || ctx.r3.u32 >= high)) {
        const std::uint64_t n = thps::allocator_observer::g_foreign_allocs.fetch_add(1, std::memory_order_relaxed) + 1;
        if (n <= 24u)
          REXLOG_WARN("object allocator: foreign block #{} obj={:08X} size={} lr={:08X} r5={:08X} r6={:08X} pool=[{:08X},{:08X})", n, ctx.r3.u32, size, lr,
                      ctx.r5.u32, ctx.r6.u32, low, high);
      }
    }
  }
  // Report the seed's fallback heap once, if it ever served an allocation: it allocates from the guest system heap, not the engine pool, and an object from there
  // cannot be freed by the sweep's engine free - which is exactly crash B's shape.
  {
    static std::atomic<std::uint32_t> reported_seed{0};
    if (thps8::thp8_seed_guest::g_seed_fallback_count.load(std::memory_order_relaxed) != 0u &&
        reported_seed.fetch_add(1, std::memory_order_relaxed) == 0u)
      REXLOG_WARN("object allocator: the seed fallback heap served {} allocations (last obj={:08X} lr={:08X})",
                  thps8::thp8_seed_guest::g_seed_fallback_count.load(std::memory_order_relaxed),
                  thps8::thp8_seed_guest::g_seed_fallback_address.load(std::memory_order_relaxed),
                  thps8::thp8_seed_guest::g_seed_fallback_lr.load(std::memory_order_relaxed));
  }
  if (ctx.r3.u32 == 0) {
    probe_nulls.fetch_add(1, std::memory_order_relaxed);
    static std::atomic<std::uint32_t> logged{0};
    if (logged.fetch_add(1, std::memory_order_relaxed) < 4) {
      REXLOG_INFO("object allocator: returned NULL for size={} (lr={:08X}, r5={:08X}, r6={:08X})", size,
                  lr, ctx.r5.u32, ctx.r6.u32);
    }
  }
  if (REXCVAR_GET(guest_native_job_census) && call_index % 4096 == 0) {
    const std::uint32_t nulls = probe_nulls.load(std::memory_order_relaxed);
    REXLOG_INFO("pool probe: calls={} nulls={} rate={:.3f}%", call_index, nulls,
                call_index == 0 ? 0.0 : 100.0 * double(nulls) / double(call_index));
  }
}

REX_EXTERN(__imp__sub_8234DFF8);
REX_EXTERN(__imp__sub_823B61C0);
REX_EXTERN(__imp__KeSetEvent);
REX_EXTERN(__imp__KeDelayExecutionThread);
REX_EXTERN(__imp__sub_821E5FB0);
REX_EXTERN(__imp__sub_823A9E68);
REX_EXTERN(__imp__NtWaitForSingleObjectEx);
REX_EXTERN(__imp__sub_8234E200);
REX_EXTERN(__imp__sub_823A9DE8);
REX_EXTERN(__imp__sub_8234E020);
REX_EXTERN(__imp__sub_8234ABE0);
REX_EXTERN(__imp__sub_8239A460);
REX_EXTERN(__imp__sub_823BC3D8);
REX_EXTERN(__imp__sub_823BC4B8);
REX_EXTERN(__imp__sub_823B42A8);
REX_EXTERN(__imp__sub_823B28B0);
REX_EXTERN(__imp__sub_8234F300);
// Defined in native_presenter_lifetime.cpp; declared so begin can dump beside the mark captures.
REXCVAR_DECLARE(std::string, native_mark_capture_dir);

REX_EXTERN(__imp__sub_8234F2C8);
REX_EXTERN(__imp__sub_8234FCA0);
REX_EXTERN(__imp__sub_823B2CE0);
REX_EXTERN(__imp__sub_8234AA98);
REX_EXTERN(__imp__sub_8234AB00);
REX_EXTERN(__imp__sub_8234ADE8);
REX_EXTERN(__imp__sub_8234AB70);
REX_EXTERN(__imp__sub_8234ADA8);
REX_EXTERN(__imp__sub_8234AD38);
REX_EXTERN(__imp__sub_8234AB70);
REX_EXTERN(__imp__sub_8239F020);
REX_EXTERN(__imp__sub_8236F898);
REX_EXTERN(__imp__sub_823AA258);
REX_EXTERN(__imp__sub_8234E200);

// The sampler's switch lives here rather than in the sampler header, because `REXCVAR_GET` cannot name a
// cvar through a namespace and the header's own translation units would each need it qualified.
REXCVAR_DEFINE_STRING(native_title_dual_color_job_probe_path, "", "Native",
                     "Write one line per dual-color render job: count, branch, job, vtable, slot10.");

REXCVAR_DEFINE_BOOL(guest_native_pc_sampler, false, "Guest",
                    "Sample the main guest thread's call site every 10 ms and report a histogram, plus the "
                    "KeDelayExecutionThread callers. Diagnostic only.");

namespace thps::live_sampler {
bool Wanted() { return REXCVAR_GET(guest_native_pc_sampler); }
}  // namespace thps::live_sampler

REX_EXTERN(__imp__sub_823B4E38);

// The registration itself (g_graphics_interrupt) lives in native_runtime_core.h: the completion path is core.
using thps::native_runtime::g_graphics_interrupt;

REXCVAR_DEFINE_BOOL(guest_native_vblank_consumer, false, "Guest",
                    "Call the vblank consumer sub_82397570 every tick, which advances the frame counters "
                    "at 0x82970A00/0x82970A08 that the present path paces on.");

REXCVAR_DEFINE_BOOL(guest_native_job_identity, false, "Guest",
                    "Log each submitted job's template words and the worker pulse result, bounded. "
                    "Diagnostic only.");

// The interrupt source.
//
// The emulated plugin delivered `{source, user_data}` on a guest thread through the function dispatcher,
// at the display's refresh rate. With no graphics system that never happens and a per-frame render that
// waits on the interrupt never runs. This reproduces the delivery from a host timer at 60 Hz, posting the
// call into the guest-call pump so it executes on a bound guest thread (where the thread state is valid)
// rather than on the timer thread - the same property the plugin had, which dispatched from its own GPU
// thread.
REXCVAR_DEFINE_BOOL(guest_native_vblank_source_1, false, "Guest",
                    "Also deliver the graphics interrupt with source 1, the variant the command "
                    "processor uses for its own events, at every vblank.");

REXCVAR_DEFINE_BOOL(guest_native_vblank_interrupt, false, "Guest",
                    "Deliver the registered graphics interrupt at 60 Hz from a host timer, the way the "
                    "emulated plugin did, so per-frame code that waits on it can run.");

namespace {

// The interrupt-status register and its delivery flag live in native_runtime_core.h (the completion path is core).
using thps::native_runtime::g_vblank_running;
using thps::native_runtime::kGraphicsInterruptStatus;

// An MMIO-read census.
//
// The interrupt-status register at `0x7FD06544` was found by reading the handler, not by watching traffic.
// This registers the whole MMIO window so the next register the title polls is found the other way round:
// every distinct address that comes through, with a count, bounded so it stays readable. A read returns 0
// unless the address is the interrupt-status register, which keeps the behaviour above intact.
REXCVAR_DEFINE_BOOL(guest_native_mmio_census, false, "Guest",
                    "Register the whole MMIO window and log the distinct addresses the title polls, "
                    "together with counts. Diagnostic only.");

struct MmioCensusEntry {
  std::uint32_t address;
  std::uint32_t reads;
  std::uint32_t writes;
};

std::mutex g_mmio_census_mutex;
std::vector<MmioCensusEntry> g_mmio_census;
std::atomic<std::uint32_t> g_mmio_census_total{0};

void NoteMmioAccess(std::uint32_t address, bool write) {
  std::lock_guard lock(g_mmio_census_mutex);
  for (auto& entry : g_mmio_census) {
    if (entry.address == address) {
      (write ? entry.writes : entry.reads) += 1;
      return;
    }
  }
  g_mmio_census.push_back({address, write ? 0u : 1u, write ? 1u : 0u});
  if (g_mmio_census.size() <= 64) {
    REXLOG_INFO("mmio census: first {:08X} seen ({})", address, write ? "write" : "read");
  }
}

std::uint32_t ReadMmioCensus(void*, void*, std::uint32_t address) {
  NoteMmioAccess(address, false);
  g_mmio_census_total.fetch_add(1, std::memory_order_relaxed);
  if (address == kGraphicsInterruptStatus) {
    return g_vblank_running.load(std::memory_order_relaxed) ? 1u : 0u;
  }
  return 0u;
}

void WriteMmioCensus(void*, void*, std::uint32_t address, std::uint32_t) {
  NoteMmioAccess(address, true);
}

void RegisterMmioCensus() {
  static std::atomic<bool> registered{false};
  if (registered.exchange(true, std::memory_order_acq_rel)) {
    return;
  }
  auto* mmio = rex::runtime::MMIOHandler::global_handler();
  if (mmio == nullptr) {
    return;
  }
  const bool ok = mmio->RegisterRange(0x7F000000u, 0xFFFFFFFFu, 0x01000000u, nullptr,
                                      &ReadMmioCensus, &WriteMmioCensus);
  REXLOG_INFO("mmio census: whole window registered ({})", ok ? "ok" : "failed");
}

void ReportMmioCensus() {
  std::lock_guard lock(g_mmio_census_mutex);
  REXLOG_INFO("mmio census: {} distinct addresses, {} total accesses", g_mmio_census.size(),
              g_mmio_census_total.load(std::memory_order_relaxed));
  for (const auto& entry : g_mmio_census) {
    REXLOG_INFO("  mmio {:08X}: reads={} writes={}", entry.address, entry.reads, entry.writes);
  }
}

void StartVblankInterruptSource() {
  if (g_vblank_running.exchange(true, std::memory_order_acq_rel)) {
    return;
  }
  std::thread([] {
    using clock = std::chrono::steady_clock;
    std::atomic<std::uint32_t> delivered{0};
    auto next = clock::now();
    while (g_vblank_running.load(std::memory_order_relaxed)) {
      next += std::chrono::microseconds(16667);  // 60 Hz
      std::this_thread::sleep_until(next);
      const std::uint32_t callback = g_graphics_interrupt.callback.load(std::memory_order_acquire);
      if (callback == 0) {
        continue;
      }
      // Raise the graphics interrupt-status bit the handler tests.
      //
      // `sub_823B4E38`'s normal-interrupt path reads the MMIO word at `0x7FD06544` and returns
      // immediately when bit 0 is clear - which is why delivering the interrupt alone changed nothing:
      // the handler never reached its own signalling branch. Everything it does lives after that test:
      // it increments the vblank counter at `user_data+15124`, snapshots it into `+15128` and clears the
      // swap-pending word at `*(user_data+10772)+4` when the pending count at `+15132` reaches zero, and
      // calls the registered frame callback at `+15120` with `{counter, *(user_data+15136), 0}`.
      //
      // The emulated command processor raised that bit. With no GPU nothing does, so the native source
      // raises it here, through the same MMIO handler the recompiled load goes through.
      // The status bit itself is supplied by the registered range above, not by a store: a load through
      // the MMIO handler consults the device model, so a store into memory would not be seen.
      const std::uint32_t user_data = g_graphics_interrupt.user_data.load(std::memory_order_acquire);
      thps::guest_call::Post([callback, user_data, &delivered] {
        auto* runtime = rex::Runtime::instance();
        auto* dispatcher = runtime != nullptr ? runtime->function_dispatcher() : nullptr;
        ::PPCFunc* function = dispatcher != nullptr ? dispatcher->GetFunction(callback) : nullptr;
        if (function == nullptr) {
          return;
        }
        // Complete the flips that have been issued, before the interrupt tells the guest about them.
        //
        // The wait loop is `while (*(u64)0x82970A10 < *(u32)0x82779C04)`, so the counter must reach the
        // deadline the guest wrote. On the 360 the GPU advances it here, at the vertical blank, for flips
        // issued earlier - not at the present call - and doing it at the present call is what made the
        // wait circular. This runs on a guest thread (the pump), and the store is big-endian like every
        // other guest word.
        // Source 0 is the normal vblank interrupt.
        rex::ppc::GuestToHostFunction<void>(function, 0u, user_data);
        // The vblank consumer itself, every tick.
        //
        // `sub_82397570` is the callback the graphics handler signals, and it is what advances the two
        // 64-bit counters at `0x82970A00` and `0x82970A08`. `sub_82397698` - the "time in frames" accessor
        // the present path paces on - reads **`0x82970A08`**, and `sub_82327EE0`'s frame-rate lock ends in
        // `while (sub_82397698() < *(u64)(0x82779BF8))`, so with that counter static the render thread
        // parks there (verified: a stack sample of the render thread at `recomp.48.cpp:14190`). The
        // handler only signals the consumer when its pending count reaches zero, so it ran exactly once.
        // Driving it at the refresh rate is what a vertical blank does on hardware.
        // Driven here rather than through the guest-call pump: the pump only drains when the main thread
        // reaches its input poll, and when that thread is busy the tick starves and the pacing counter
        // stops - the fix then works or not depending on timing. The consumer's own body is 40 lines that
        // increment two 64-bit counters and store a timebase delta, so the tick performs the same stores
        // directly, through the runtime's memory, which is what a vertical blank does on hardware.
        if (REXCVAR_GET(guest_native_vblank_consumer)) {
          if (auto* runtime = rex::Runtime::instance(); runtime != nullptr) {
            if (auto* memory = runtime->memory(); memory != nullptr) {
              const auto bump = [&](std::uint32_t address) {
                auto* p = memory->TranslateVirtual<std::uint8_t*>(address);
                if (p == nullptr) return;
                std::uint64_t value = 0;
                for (int i = 0; i < 8; ++i) value = (value << 8) | p[i];
                value += 1;
                for (int i = 0; i < 8; ++i) p[i] = std::uint8_t(value >> (56 - 8 * i));
              };
              bump(0x82970A00u);   // the two counters the vblank consumer advances
              bump(0x82970A08u);   // <- what sub_82397698 reads, i.e. the present path's pacing timer
            }
          }
        }
        if (REXCVAR_GET(guest_native_vblank_source_1)) {
          // What the source-1 branch has to signal: it calls `*(*(user_data+10772)+16)` with the
          // argument at `+20`. Logged because a null there leaves the branch with nothing to do.
          static std::atomic<std::uint32_t> source_1_logged{0};
          if (source_1_logged.fetch_add(1, std::memory_order_relaxed) < 4) {
            std::uint32_t sub_callback = 0, sub_parameter = 0, structure = 0;
            if (auto* thread = rex::runtime::ThreadState::Get(); thread != nullptr) {
              auto* memory = thread->memory();
              const auto read = [&](std::uint32_t address, std::uint32_t& out) {
                const auto* p = memory->TranslateVirtual<const std::uint8_t*>(address);
                if (p == nullptr) return;
                out = (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) |
                      (std::uint32_t(p[2]) << 8) | std::uint32_t(p[3]);
              };
              read(user_data + 10772u, structure);
              if (structure != 0) {
                read(structure + 16u, sub_callback);
                read(structure + 20u, sub_parameter);
              }
            }
            REXLOG_INFO("source-1 branch: sub-structure={:08X} r30(callback)={:08X} parameter={}",
                        structure, sub_callback, sub_parameter);
          }
          rex::ppc::GuestToHostFunction<void>(function, 1u, user_data);
        }
        const std::uint32_t n = delivered.fetch_add(1, std::memory_order_relaxed) + 1;
        if (n == 1 || n % 600 == 0) {
          // These run on a guest thread (the pump), which is the only place `ThreadState::Get()` is
          // valid: the vblank source itself is a plain host thread, so sampling from there silently read
          // nothing - which is why an earlier flag-transition count came back as zero.
      // Job-queue occupancy: the free count and the first four bucket counts. Insert pops a free entry and
      // decrements the count, so a queue whose buckets only grow is a queue whose jobs are never retired.
      if (REXCVAR_GET(guest_native_job_identity)) {
        static std::atomic<std::uint32_t> last_state{0xFFFFFFFFu};
        static std::atomic<std::uint32_t> samples{0};
        if (auto* thread = rex::runtime::ThreadState::Get(); thread != nullptr) {
          auto* memory = thread->memory();
          const auto read = [&](std::uint32_t address) -> std::uint32_t {
            const auto* p = memory->TranslateVirtual<const std::uint8_t*>(address);
            if (p == nullptr) return 0;
            return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) |
                   (std::uint32_t(p[2]) << 8) | std::uint32_t(p[3]);
          };
          // `-2106392576 + 7992` is `0x82730000 + 0x1F38`, not `0x82739F38` - the earlier probe read the
          // wrong page and reported a permanently empty queue.
          const std::uint32_t queue = 0x82731F38u;
          const std::uint32_t free_head = read(queue + 20u);
          const std::uint32_t free_count = read(queue + 24u);
          const std::uint32_t b0 = read(queue + 52u), b1 = read(queue + 56u);
          const std::uint32_t b2 = read(queue + 60u), b3 = read(queue + 64u);
          const std::uint32_t state = (free_count & 0xFFFFu) | ((b0 + b1 + b2 + b3) << 16);
          if (state != last_state.exchange(state, std::memory_order_acq_rel) &&
              samples.fetch_add(1, std::memory_order_relaxed) < 30) {
            REXLOG_INFO("job queue: free_head={} free_count={} buckets={}/{}/{}/{}", free_head, free_count,
                        b0, b1, b2, b3);
          }
        }
      }
      // The two loading flags, sampled at every vblank: transitions only, so the flap is a short list
      // rather than a flood.
      {
        static std::atomic<std::uint32_t> last_state{0xFFFFFFFFu};
        static std::atomic<std::uint32_t> transitions{0};
        if (auto* thread = rex::runtime::ThreadState::Get(); thread != nullptr) {
          auto* memory = thread->memory();
          const auto* up = memory->TranslateVirtual<const std::uint8_t*>(0x82778F98u);
          const auto* visible = memory->TranslateVirtual<const std::uint8_t*>(0x82778F99u);
          if (up != nullptr && visible != nullptr) {
            const std::uint32_t state = (std::uint32_t(up[0]) << 8) | std::uint32_t(visible[0]);
            const std::uint32_t previous = last_state.exchange(state, std::memory_order_acq_rel);
            if (state != previous) {
              const std::uint32_t n = transitions.fetch_add(1, std::memory_order_relaxed) + 1;
              if (n <= 40) {
                REXLOG_INFO("loading flags: transition {} -> up={} visible={}", n, up[0], visible[0]);
              }
            }
          }
        }
      }
          // Read back the handler's own bookkeeping, to see whether it took its signalling branch: the
          // vblank counter it increments at `user_data+15124`, the frame callback it would call at
          // `+15120`, and the pending count it decrements at `+15132`. All three live after the MMIO test
          // that used to return early.
          std::uint32_t counter = 0, frame_callback = 0, pending = 0;
          if (auto* thread = rex::runtime::ThreadState::Get(); thread != nullptr) {
            auto* memory = thread->memory();
            const std::uint32_t base_address = user_data;
            const auto load = [&](std::uint32_t offset, std::uint32_t& out) {
              const auto* p = memory->TranslateVirtual<const std::uint8_t*>(base_address + offset);
              if (p == nullptr) return;
              out = (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) |
                    (std::uint32_t(p[2]) << 8) | std::uint32_t(p[3]);
            };
            load(15124u, counter);
            load(15120u, frame_callback);
            load(15132u, pending);
          }
          REXLOG_INFO("graphics interrupt: delivered vblank {} (callback {:08X}, source 0); handler "
                      "state: vblank_counter={} frame_callback={:08X} pending={}", n, callback, counter,
                      frame_callback, pending);
          if (REXCVAR_GET(guest_native_mmio_census) && (n == 600 || n == 3000)) {
            ReportMmioCensus();
          }
        }
      });
    }
  }).detach();
}

}  // namespace

// The registration's evidence. The registration itself (VdSetGraphicsInterruptCallback) is core and lives in
// native_runtime_core.cpp; these two observers are called from it and never change guest state.
//
// Before the core registers the status register: the MMIO census, when its cvar is set.
void thps::native_runtime::ObserveGraphicsRegistrationBefore(PPCContext& ctx, std::uint8_t* base) {
  (void)ctx;
  (void)base;
  if (REXCVAR_GET(guest_native_mmio_census)) {
    RegisterMmioCensus();
  }
}

// After the core registration: the legacy host-timer source, for A/B against the delivery thread. The host tick is
// retired while the delivery thread owns interrupts: two sources writing the same counters is exactly the torn
// read-modify-write this replaced. `guest_native_vblank_interrupt` remains for A/B, but it is not the default.
void thps::native_runtime::ObserveGraphicsRegistrationAfter(PPCContext& ctx, std::uint8_t* base) {
  (void)ctx;
  (void)base;
  if (REXCVAR_GET(guest_native_vblank_interrupt) && !thps::native_runtime::DeliveryThreadEnabled()) {
    thps::native_runtime::RegisterGraphicsInterruptStatus();
    StartVblankInterruptSource();
  }
}

  // The ring, recorded rather than guessed.
//
// "PM4 = 0" is a gate, and until now it rested on an argument: with no GPU plugin there is no command
// processor, so nothing consumes the ring. That is not a measurement. The title still builds packets in
// guest memory - `sub_823A1F28` runs its body because suppressing it entirely drained the class pools - so
// the only honest number is whether the **ring write pointer advances**.
//
// `VdInitializeRingBuffer` gives the ring's guest pointer and size; `VdEnableRingBufferRPtrWriteBack` gives
// the address the command processor is supposed to write the consumed position to. Both are recorded here
// (the SDK's no-plugin handlers are no-ops, so nothing else observes them), which yields the two addresses a
// sampler needs: the ring base, and the write pointer the guest keeps.
//
// `VdSetGraphicsInterruptCallback` sets `g_graphics_interrupt`; this fills `g_ring`. Nothing is delivered or
// written from here, so retail behaviour is unchanged.

extern "C" REX_FUNC(__imp__VdInitializeRingBuffer) {
  thps::ring::Instance().base.store(ctx.r3.u32, std::memory_order_release);
  thps::ring::Instance().size_log2.store(ctx.r4.u32, std::memory_order_release);
  static std::atomic<std::uint32_t> logged{0};
  if (logged.fetch_add(1, std::memory_order_relaxed) < 4) {
    REXLOG_INFO("ring: VdInitializeRingBuffer ptr={:08X} size_log2={} ({} dwords)", ctx.r3.u32, ctx.r4.u32,
                ctx.r4.u32 < 32 ? (1u << ctx.r4.u32) : 0u);
  }
}

extern "C" REX_FUNC(__imp__VdEnableRingBufferRPtrWriteBack) {
  thps::ring::Instance().write_back.store(ctx.r3.u32, std::memory_order_release);
  thps::ring::Instance().write_back_size_log2.store(ctx.r4.u32, std::memory_order_release);
  static std::atomic<std::uint32_t> logged{0};
  if (logged.fetch_add(1, std::memory_order_relaxed) < 4) {
    REXLOG_INFO("ring: VdEnableRingBufferRPtrWriteBack address={:08X} size_log2={}", ctx.r3.u32, ctx.r4.u32);
  }
}


// Does the delivered interrupt actually reach guest code?
//
// The callback the title registered is `sub_823B4E38`. Counting it proves whether the host-side delivery
// lands in the guest's own interrupt handler, which is the difference between "the interrupt is being
// sent" and "the interrupt is being received".
extern "C" REX_FUNC(sub_823B4E38) {
  static std::atomic<std::uint32_t> calls{0};
  const std::uint32_t n = calls.fetch_add(1, std::memory_order_relaxed) + 1;
  if (n == 1 || n % 600 == 0) {
    // Ask the MMIO handler the same question the body will ask, from the same thread: whether the
    // interrupt-status word is covered by a range and what a load through it returns. If this answers but
    // the registered callback is never entered, the body is not reaching the load; if it does not answer,
    // the range is not the one the body consults.
    std::uint32_t value = 0xDEADBEEFu;
    bool loaded = false;
    bool covered = false;
    if (auto* mmio = rex::runtime::MMIOHandler::global_handler(); mmio != nullptr) {
      covered = mmio->LookupRange(kGraphicsInterruptStatus) != nullptr;
      loaded = mmio->CheckLoad(kGraphicsInterruptStatus, &value);
    }
    REXLOG_INFO("graphics interrupt handler: sub_823B4E38 call {} (r3={}); mmio covered={} loaded={} "
                "value={:08X}", n, ctx.r3.u32, covered, loaded, value);
  }
  // Before and after the body: the value the handler's own MMIO test will see, and the counter it
  // increments only when that test passes. Bounded to the first calls, which is where it stalls.
  std::uint32_t mmio_value = 0xDEADBEEFu;
  if (auto* mmio = rex::runtime::MMIOHandler::global_handler(); mmio != nullptr) {
    (void)mmio->CheckLoad(kGraphicsInterruptStatus, &mmio_value);
  }
  const auto read_counter = [](std::uint32_t user_data) {
    std::uint32_t value = 0;
    if (auto* thread = rex::runtime::ThreadState::Get(); thread != nullptr) {
      const auto* p = thread->memory()->TranslateVirtual<const std::uint8_t*>(user_data + 15124u);
      if (p != nullptr) {
        value = (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) |
                std::uint32_t(p[3]);
      }
    }
    return value;
  };
  const std::uint32_t counter_before = read_counter(ctx.r4.u32);
  __imp__sub_823B4E38(ctx, base);
  const std::uint32_t counter_after = read_counter(ctx.r4.u32);
  if (n <= 12) {
    REXLOG_INFO("graphics interrupt handler: call {} mmio_value={:08X} counter {} -> {}", n, mmio_value,
                counter_before, counter_after);
  }
}

REX_EXTERN(__imp__sub_82397570);

// What the vblank actually wakes.
//
// `sub_823B4E38` calls the callback registered at `user_data+15120` with `{vblank_count,
// *(user_data+15136), 0}`, and the title registered `0x82397570` there. Counting it says whether the
// handler's signalling branch reaches its consumer, and therefore whether the vblank now wakes anything.
extern "C" REX_FUNC(sub_82397570) {
  static std::atomic<std::uint32_t> calls{0};
  const std::uint32_t n = calls.fetch_add(1, std::memory_order_relaxed) + 1;
  if (n == 1 || n % 600 == 0) {
    REXLOG_INFO("vblank consumer: sub_82397570 call {} (r3={} r4={:08X})", n, ctx.r3.u32, ctx.r4.u32);
  }
  __imp__sub_82397570(ctx, base);
}

// The queued present (sub_823B61C0) is core: see native_runtime_core.cpp.

// A non-invasive kernel wait census.
//
// Replacing `__imp__KeWaitForSingleObject` outright would break every guest wait, because the symbol the
// guest calls *is* the implementation. The runtime also exports the underlying `HostToGuestFunction`
// trampoline as a weak symbol, so the override can log and then call that - the waits behave exactly as
// before. Declared by its mangled name because the trampoline's type is an SDK-internal template.
extern "C" void
_ZN3rex3ppc19HostToGuestFunctionITnDaXadL_ZNS_6kernel8xboxkrnl27KeWaitForSingleObject_entryENS_9MappedPtrIvEEjjjNS4_INS_12endian_storeImLSt6endian4321EEEEEEEEEvR10PPCContextPh(
    PPCContext&, std::uint8_t*);
extern "C" void
_ZN3rex3ppc19HostToGuestFunctionITnDaXadL_ZNS_6kernel8xboxkrnl16KeSetEvent_entryENS_9MappedPtrINS_6system8X_KEVENTEEEjjEEEEvR10PPCContextPh(
    PPCContext&, std::uint8_t*);

REXCVAR_DEFINE_BOOL(guest_native_kernel_wait_census, false, "Guest",
                    "Log the kernel objects the title waits on and the events it sets, with callers. "
                    "Diagnostic only, bounded, and it calls the original wait.");

namespace {

std::mutex g_wait_census_mutex;
std::vector<std::array<std::uint32_t, 3>> g_wait_census;

void NoteKernelWait(std::uint32_t object, std::uint32_t caller, std::uint32_t kind) {
  std::lock_guard lock(g_wait_census_mutex);
  for (auto& entry : g_wait_census) {
    if (entry[0] == object && entry[2] == kind) {
      entry[1] = caller;
      return;
    }
  }
  if (g_wait_census.size() < 96) {
    g_wait_census.push_back({object, caller, kind});
    // The thread is the point: the two threads that matter are the claim/prepare thread and the walk thread, and a
    // WAIT on one with a SET on the other is the handoff being looked for.
    REXLOG_INFO("kernel wait census: {} object={:08X} caller={:08X} thread={:08X}",
                kind == 0 ? "WAIT" : "SET", object, caller,
                static_cast<std::uint32_t>(rex::thread::current_thread_id()));
  }
}

}  // namespace

extern "C" REX_FUNC(__imp__KeWaitForSingleObject) {
  if (REXCVAR_GET(guest_native_kernel_wait_census)) {
    NoteKernelWait(ctx.r3.u32, ctx.lr, 0);
  }
  _ZN3rex3ppc19HostToGuestFunctionITnDaXadL_ZNS_6kernel8xboxkrnl27KeWaitForSingleObject_entryENS_9MappedPtrIvEEjjjNS4_INS_12endian_storeImLSt6endian4321EEEEEEEEEvR10PPCContextPh(
      ctx, base);
}

extern "C" REX_FUNC(__imp__KeSetEvent) {
  if (REXCVAR_GET(guest_native_kernel_wait_census)) {
    NoteKernelWait(ctx.r3.u32, ctx.lr, 1);
  }
  _ZN3rex3ppc19HostToGuestFunctionITnDaXadL_ZNS_6kernel8xboxkrnl16KeSetEvent_entryENS_9MappedPtrINS_6system8X_KEVENTEEEjjEEEEvR10PPCContextPh(
      ctx, base);
}

// The GPU-idle wait: `sub_823CA300`.
//
// The kernel wait census named the object - a KEVENT embedded at `argument + 32`, waited on with a short
// relative timeout and `WaitReason 3` - and the body says what it is: on `STATUS_TIMEOUT` (258) it
// force-flushes by calling `sub_823BB5F0` and then `sub_823BB778`, the present path, and loops. That is a
// BlockUntilIdle loop, waiting for the GPU to reach a point in the ring, and with no GPU nothing ever sets
// the event - so it times out forever, forcing a flush each time. Those forced flushes are the handful of
// presents the log has been showing.
//
// With no GPU all the work is already done, so the honest answer is that the fence has retired: the event
// is signalled before the body runs, so the wait completes immediately and the body takes its success path
// (reset the event, check the pending word, return) instead of the flush path. Only the wait is answered -
// the body still runs, per the keep-the-body rule.
// `sub_823CA300` is a BlockUntilIdle loop: it waits on a KEVENT at `argument + 32` with `WaitReason 3` and
// a short timeout, and on `STATUS_TIMEOUT` it force-flushes through the present path and loops. Signalling
// that event from here with a *copied* PPCContext was tried and removed: it corrupts the event object, and
// the damage surfaces later as about a million `read of guest 0x00000024` violations on a worker thread -
// a storm that is also the likeliest cause of the 14.6 GB memory event. The wait is entered once per
// process, so answering it never moved the frame loop anyway; with `guest_native_vblank_consumer` the pacing
// counter advances at the refresh rate and this loop no longer parks.

// The render loop's tail decides whether another frame happens.
//
// `sub_8234EA58` loops while `sub_823A9DE8(device, 0)` returns non-zero. That function is a thin wrapper over
// `sub_823AC5C0`, which waits on the device's worker event and returns the wait's status: `0` (success, the
// event was signalled) ends the loop, and any other value keeps it. So a signalled event - a job pulse, or a
// completion - stops the render thread until something restarts it, and with no GPU nothing does.
//
// With no GPU there is always another frame to draw, so the native answer is "keep looping". Kept behind a
// cvar because it changes how long the thread runs rather than what a frame contains.
// Default off, and it should stay off. The loop tail already returns 258 (STATUS_TIMEOUT) - a timeout, which
// `sub_8234EA58` treats as "keep looping" - so forcing the result non-zero when it is 0 does not add frames,
// it removes the only pacing the loop has: measured at **1.76 million** forced hits in three seconds, with the
// presenter opening a swapchain on iteration after iteration.
REXCVAR_DEFINE_BOOL(guest_native_render_loop_continue, false, "Guest",
                    "Force the render loop's tail to keep looping when its wait reports success. Harmful: it "
                    "removes the loop's pacing. Kept only for the record of that measurement.");

extern "C" REX_FUNC(sub_823A9DE8) {
  __imp__sub_823A9DE8(ctx, base);
  if (REXCVAR_GET(guest_native_render_loop_continue)) {
    static std::atomic<std::uint32_t> kept{0};
    static std::mutex mutex;
    static std::map<std::uint32_t, std::uint32_t> sites;
    const std::uint32_t caller = ctx.lr;
    if (ctx.r3.u32 == 0) {
      ctx.r3.u64 = 1;   // keep looping
      const std::uint32_t n = kept.fetch_add(1, std::memory_order_relaxed) + 1;
      if (n == 1 || n % 600 == 0) {
        REXLOG_INFO("render loop: kept the loop going ({})", n);
      }
    }
    // Which loop is being kept alive: several functions call this tail, and only one of them is the render
    // thread's body loop.
    std::lock_guard lock(mutex);
    if (sites.size() < 12 && sites.find(caller & 0xFFFFFFFCu) == sites.end()) {
      sites[caller & 0xFFFFFFFCu] = 1;
      REXLOG_INFO("render loop: tail called from {:08X} (result {})", caller, ctx.r3.u32);
    }
  }
}

// Does the render loop's first call return?
//
// `sub_8234EA58`'s loop runs `sub_8234E020`, then `sub_8234E680`, then `sub_8234E200`. The last two are never
// entered while the loop's tail keeps being reached, so the first one is the candidate. Logging entry and
// return, paired, says whether it returns at all.
extern "C" REX_FUNC(sub_8234E020) {
  static std::atomic<std::uint32_t> entries{0}, returns{0};
  const std::uint32_t entry = entries.fetch_add(1, std::memory_order_relaxed) + 1;
  if (entry <= 6 || entry % 600 == 0) {
    REXLOG_INFO("render loop first call: entry {} (entered {} / returned {})", entry, entry,
                returns.load(std::memory_order_relaxed));
  }
  __imp__sub_8234E020(ctx, base);
  returns.fetch_add(1, std::memory_order_relaxed);
  if (entry <= 6) {
    REXLOG_INFO("render loop first call: entry {} returned", entry);
  }
}

// Does the render thread's loop exit?
//
// `sub_8234EA58` calls `sub_823AA258` after its loop ends. The loop's three calls are entered in a 22 ms burst
// at startup and then never again, while its tail reports STATUS_TIMEOUT (258), which should keep looping - so
// this says whether the loop left by its exit path or whether the loop body stopped being reached some other
// way.
extern "C" REX_FUNC(sub_823AA258) {
  static std::atomic<std::uint32_t> exits{0};
  const std::uint32_t n = exits.fetch_add(1, std::memory_order_relaxed) + 1;
  if (n <= 4) {
    REXLOG_INFO("render loop: exit path taken ({} times)", n);
  }
  __imp__sub_823AA258(ctx, base);
}

// The render gate (sub_8234E200) is core: see native_runtime_core.cpp. Keep it in the core unit, so a change to this
// file cannot leave a build with no gate armed.

// Which object reaches the render pass with a null `+308`, and who handed it over.
//
// `sub_8234ABE0` does `r31 = r3; r3 = *(r31+308); sub_8236F898(r3)`, and `sub_8236F898`'s first act is
// `*(r30+32)` - so a null `object+308` is the whole storm. Logging the object, its field at `+24` and `+308`, and
// the caller's return address names the chain: which structure is being drawn and which function built it.
// The virtual dispatch that faults at `*(vtable+40)`.
//

extern "C" REX_FUNC(sub_8234ABE0) {
  thps::render_workload::NoteNode();
  // The walk, checked against the arena.
  //
  // The pass calls this once per list node, in order, so consecutive calls are the chain. Jobs are allocated from
  // their own region now, which makes any node outside that region wrong by construction - and the node *before* it
  // is the one whose `+4` pointed there. The constructor clears `+0`, `+48`, `+140`, `+144` and `+308` but **not
  // `+4`**, which is exactly the field the walk reads as "next", so a recycled block's stale word is a live suspect.
  if (REXCVAR_GET(guest_native_job_census) && thps::job_arena::Active()) {
    static thread_local std::uint32_t previous = 0;
    static thread_local std::uint32_t recent[8] = {};
    static thread_local int recent_index = 0;
    const std::uint32_t node = ctx.r3.u32;
    const auto read32 = [base](std::uint32_t address) -> std::uint32_t {
      return (std::uint32_t(base[address]) << 24) | (std::uint32_t(base[address + 1]) << 16) |
             (std::uint32_t(base[address + 2]) << 8) | std::uint32_t(base[address + 3]);
    };
    // The vtable, not the arena: after the job arena split the population, a pool job is legitimately outside the
    // arena, so an address test reports noise. `+0 == 0x82017138` is what a constructed job carries, so a node without
    // it is the anomaly whatever region it lives in.
    const std::uint32_t vtable = read32(node);
    if (vtable != 0x82017138u) {
      static std::atomic<std::uint32_t> logged{0};
      if (logged.fetch_add(1, std::memory_order_relaxed) < 6) {
        const std::uint32_t previous_next = previous != 0 ? read32(previous + 4u) : 0u;
        char chain[256];
        int written = 0;
        for (int i = 0; i < 8; ++i) {
          const std::uint32_t value = recent[(recent_index + i) % 8];
          written += std::snprintf(chain + written, sizeof(chain) - written, "%08X%s", value,
                                   i == 7 ? "" : " -> ");
          if (written >= static_cast<int>(sizeof(chain)) - 16) break;
        }
        REXLOG_INFO("walk non-job: node={:08X} vtable={:08X} arena=[{:08X},{:08X}) previous={:08X} "
                    "previous[+4]={:08X} previous_is_job={} previous_vtable={:08X} chain={}", node, vtable,
                    thps::job_arena::Low().load(std::memory_order_relaxed),
                    thps::job_arena::High().load(std::memory_order_relaxed), previous, previous_next,
                    previous != 0 && read32(previous) == 0x82017138u,
                    previous != 0 ? read32(previous) : 0u,
                    chain);
      }
    }
    recent[recent_index % 8] = node;
    ++recent_index;
    previous = node;
  }
  // Any null `+308`, not just the first eight calls - the eight-call prefix above misses the transition entirely,
  // which is why the null was reported only by the fault handler and never in the census.
  if (REXCVAR_GET(guest_native_job_census)) {
    const auto read32 = [base](std::uint32_t address) -> std::uint32_t {
      return (std::uint32_t(base[address]) << 24) | (std::uint32_t(base[address + 1]) << 16) |
             (std::uint32_t(base[address + 2]) << 8) | std::uint32_t(base[address + 3]);
    };
    const std::uint32_t object = ctx.r3.u32;
    const std::uint32_t field_308 = object != 0 ? read32(object + 308u) : 0u;
    {
      std::lock_guard lock(thps::job_history::Mutex());
      auto& entry = thps::job_history::Slot(object);
      ++entry.visits;
      entry.visit_lr = ctx.lr;
      entry.visit_thread = thps::job_history::CurrentThread();
      entry.visit_flags = object != 0 ? read32(object + 24u) : 0u;
      entry.visit_frame = static_cast<std::uint32_t>(thps::native_presenter::PresentedFrames());
    }
    // The faulting condition is both halves: `+308 == 0` *and* `(+24 & 0x1800) == 0`, because a job whose flags are
    // set skips the dereference entirely. Dumping on `+308 == 0` alone reported prepared jobs as if they faulted -
    // `visit_24=00001814` with `fill_calls=0` is exactly that case, and it does not crash.
    const bool unprepared = (read32(object + 24u) & 0x1800u) == 0u;
    if (object == 0 || (field_308 == 0 && unprepared)) {
      {
        // The history line. One dump answers which constructor built this job, whether a filler ever ran on it, what
        // it was given, and what it left behind.
        std::lock_guard lock(thps::job_history::Mutex());
        const auto& entry = thps::job_history::Slot(object);
        static std::atomic<std::uint32_t> dumped{0};
        if (dumped.fetch_add(1, std::memory_order_relaxed) < 4) {
          REXLOG_INFO("job history: {}", thps::job_history::Format(entry).c_str());
        }
      }
      // The manager the render pass is walking, stashed by its own hook, plus that manager's list. A poisoned
      // entry (no vtable, fill pattern at +4) means the pass is walking a slot nothing wrote - which is what a
      // list whose count assumes a GPU-filled entry looks like.
      const std::uint32_t manager = thps::render_workload::CurrentManager();
      if (manager != 0) {
        const std::uint32_t list = read32(manager + 100u);
        const std::uint32_t count = list != 0 ? read32(list + 4u) : 0u;
        REXLOG_INFO("render list: manager={:08X} [+100]={:08X} count={} head0={:08X} head1={:08X} "
                    "list+0={:08X} list+8={:08X}", manager, list, count, list != 0 ? read32(list) : 0u,
                    list != 0 ? read32(list + 4u) : 0u, list != 0 ? read32(list) : 0u,
                    list != 0 ? read32(list + 8u) : 0u);
      }
      static std::atomic<std::uint32_t> nulls{0};
      if (nulls.fetch_add(1, std::memory_order_relaxed) < 12) {
        // Everything that identifies the structure and its provenance: the vtable/class word at +0, the flags at
        // +24, the sentinel at +304, the bytes around +308 (so an adjacent field is not mistaken for it) and the
        // caller. A creator that was meant to run leaves its product in one of these.
        REXLOG_INFO("render job NULL: object={:08X} [+0]={:08X} [+4]={:08X} [+8]={:08X} [+24]={:08X} "
                    "[+300]={:08X} [+304]={:08X} [+308]={:08X} [+312]={:08X} [+316]={:08X} caller={:08X}",
                    object, object != 0 ? read32(object) : 0u, object != 0 ? read32(object + 4u) : 0u,
                    object != 0 ? read32(object + 8u) : 0u, object != 0 ? read32(object + 24u) : 0u,
                    object != 0 ? read32(object + 300u) : 0u, object != 0 ? read32(object + 304u) : 0u,
                    field_308, object != 0 ? read32(object + 312u) : 0u,
                    object != 0 ? read32(object + 316u) : 0u, ctx.lr);
        // A window wide enough to tell vertex data from poison. A cooked vertex carries xyz at +0..+8, the normal
        // 0/0/1 at +12..+20, zero at +24 and the colour at +28 - and 0x80808080 is this title's *default vertex
        // colour*, not a free fill. So if this block is vertex memory the words show floats and a colour at +28 on a
        // stride boundary, and the job interpretation is simply wrong.
        char window[512];
        int written = 0;
        for (int offset = -32; offset <= 96; offset += 4) {
          const std::uint32_t address = object + static_cast<std::uint32_t>(offset);
          const std::uint32_t word = read32(address);
          written += std::snprintf(window + written, sizeof(window) - written, "%+d:%08X ",
                                   offset, word);
          if (written >= static_cast<int>(sizeof(window)) - 16) break;
        }
        REXLOG_INFO("render job window: {}", window);
      }
    }
  }
  static std::atomic<std::uint32_t> calls{0};
  const std::uint32_t n = calls.fetch_add(1, std::memory_order_relaxed) + 1;
  if (n <= 8) {
    const auto read32 = [base](std::uint32_t address) -> std::uint32_t {
      return (std::uint32_t(base[address]) << 24) | (std::uint32_t(base[address + 1]) << 16) |
             (std::uint32_t(base[address + 2]) << 8) | std::uint32_t(base[address + 3]);
    };
    const std::uint32_t object = ctx.r3.u32;
    const std::uint32_t field_308 = read32(object + 308u);
    REXLOG_INFO("render object: call {} object={:08X} [+24]={:08X} [+308]={:08X} caller={:08X}", n, object,
                read32(object + 24u), field_308, ctx.lr);
    if (field_308 == 0) {
      // The null case is the storm: name it, bounded, with enough of the object to identify it.
      static std::atomic<std::uint32_t> nulls{0};
      if (nulls.fetch_add(1, std::memory_order_relaxed) < 6) {
        REXLOG_INFO("render object NULL +308: object={:08X} [+0]={:08X} [+4]={:08X} [+24]={:08X} [+260]={:08X} "
                    "[+304]={:08X} caller={:08X}", object, read32(object), read32(object + 4u),
                    read32(object + 24u), read32(object + 260u), read32(object + 304u), ctx.lr);
      }
    }
  }
  __imp__sub_8234ABE0(ctx, base);
}

// The fault itself: `sub_8236F898` dereferences its first argument at `+0x20`.
//
// It has four call sites, so hooking the function - rather than one caller - is what names the one that passes
// null. Logged bounded, with the caller's return address.
extern "C" REX_FUNC(sub_8236F898) {
  if (ctx.r3.u32 == 0) {
    static std::atomic<std::uint32_t> nulls{0};
    if (nulls.fetch_add(1, std::memory_order_relaxed) < 8) {
      REXLOG_INFO("sub_8236F898 called with a NULL object from caller {:08X} (r4={:08X} r5={:08X} r6={:08X})",
                  ctx.lr, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
    }
  }
  __imp__sub_8236F898(ctx, base);
}


// Guest critical sections hold the same lock interrupt delivery takes - see guest_critical_region.h.
extern "C" void
_ZN3rex3ppc19HostToGuestFunctionITnDaXadL_ZNS_6kernel8xboxkrnl27KeRaiseIrqlToDpcLevel_entryEvEEEEvR10PPCContextPh(
    PPCContext&, std::uint8_t*);
extern "C" void
_ZN3rex3ppc19HostToGuestFunctionITnDaXadL_ZNS_6kernel8xboxkrnl17KfRaiseIrql_entryEjEEEEvR10PPCContextPh(
    PPCContext&, std::uint8_t*);
extern "C" void
_ZN3rex3ppc19HostToGuestFunctionITnDaXadL_ZNS_6kernel8xboxkrnl17KfLowerIrql_entryEjEEEEvR10PPCContextPh(
    PPCContext&, std::uint8_t*);
extern "C" void
_ZN3rex3ppc19HostToGuestFunctionITnDaXadL_ZNS_6kernel8xboxkrnl23KfAcquireSpinLock_entryENS_9MappedPtrINS_12endian_storeIjLSt6endian4321EEEEEEEEEvR10PPCContextPh(
    PPCContext&, std::uint8_t*);
extern "C" void
_ZN3rex3ppc19HostToGuestFunctionITnDaXadL_ZNS_6kernel8xboxkrnl23KfReleaseSpinLock_entryENS_9MappedPtrINS_12endian_storeIjLSt6endian4321EEEEEjEEEEvR10PPCContextPh(
    PPCContext&, std::uint8_t*);
extern "C" void
_ZN3rex3ppc19HostToGuestFunctionITnDaXadL_ZNS_6kernel8xboxkrnl35KeAcquireSpinLockAtRaisedIrql_entryENS_9MappedPtrINS_12endian_storeIjLSt6endian4321EEEEEEEEEvR10PPCContextPh(
    PPCContext&, std::uint8_t*);
extern "C" void
_ZN3rex3ppc19HostToGuestFunctionITnDaXadL_ZNS_6kernel8xboxkrnl37KeReleaseSpinLockFromRaisedIrql_entryENS_9MappedPtrINS_12endian_storeIjLSt6endian4321EEEEEEEEEvR10PPCContextPh(
    PPCContext&, std::uint8_t*);

extern "C" REX_FUNC(__imp__KeRaiseIrqlToDpcLevel) {
  thps::guest_critical::Enter();
  const std::uint8_t irql_before = thps::irql_gate::ReadIrql(ctx);
  _ZN3rex3ppc19HostToGuestFunctionITnDaXadL_ZNS_6kernel8xboxkrnl27KeRaiseIrqlToDpcLevel_entryEvEEEEvR10PPCContextPh(ctx, base);
  thps::irql_gate::Observe(irql_before, thps::irql_gate::ReadIrql(ctx), ctx.lr);
}

extern "C" REX_FUNC(__imp__KfRaiseIrql) {
  thps::guest_critical::Enter();
  const std::uint8_t irql_before = thps::irql_gate::ReadIrql(ctx);
  _ZN3rex3ppc19HostToGuestFunctionITnDaXadL_ZNS_6kernel8xboxkrnl17KfRaiseIrql_entryEjEEEEvR10PPCContextPh(ctx, base);
  thps::irql_gate::Observe(irql_before, thps::irql_gate::ReadIrql(ctx), ctx.lr);
}

extern "C" REX_FUNC(__imp__KfLowerIrql) {
  const std::uint8_t irql_before = thps::irql_gate::ReadIrql(ctx);
  _ZN3rex3ppc19HostToGuestFunctionITnDaXadL_ZNS_6kernel8xboxkrnl17KfLowerIrql_entryEjEEEEvR10PPCContextPh(ctx, base);
  thps::irql_gate::Observe(irql_before, thps::irql_gate::ReadIrql(ctx), ctx.lr);
  thps::guest_critical::Leave();
}

namespace {
// Which lock, which thread.
//
// The claim/prepare thread and the walk thread do not order through a KeWait/KeSetEvent - the wait census shows
// neither of them - so if they order at all it is through a spinlock or a critical section. Naming the lock each one
// takes is the answer either way: a shared lock is the handoff, and no shared lock proves there is none and the
// ordering must be a polled flag or a frame index.
//
// Bounded to the first 32 distinct (kind, lock, thread) triples, so it cannot flood a run.
void NoteLock(const char* kind, std::uint32_t lock_address, std::uint32_t caller) {
  static std::mutex mutex;
  static std::vector<std::array<std::uint32_t, 3>> seen;
  const std::uint32_t thread = static_cast<std::uint32_t>(rex::thread::current_thread_id());
  std::lock_guard guard(mutex);
  for (const auto& entry : seen) {
    if (entry[0] == lock_address && entry[1] == thread) return;
  }
  if (seen.size() >= 32) return;
  seen.push_back({lock_address, thread, caller});
  REXLOG_INFO("lock census: {} lock={:08X} thread={:08X} caller={:08X}", kind, lock_address, thread, caller);
}
}  // namespace

extern "C" REX_FUNC(__imp__KfAcquireSpinLock) {
  NoteLock("acq", ctx.r3.u32, ctx.lr);
  thps::guest_critical::Enter();
  const std::uint8_t irql_before = thps::irql_gate::ReadIrql(ctx);
  _ZN3rex3ppc19HostToGuestFunctionITnDaXadL_ZNS_6kernel8xboxkrnl23KfAcquireSpinLock_entryENS_9MappedPtrINS_12endian_storeIjLSt6endian4321EEEEEEEEEvR10PPCContextPh(ctx, base);
  thps::irql_gate::Observe(irql_before, thps::irql_gate::ReadIrql(ctx), ctx.lr);
}

extern "C" REX_FUNC(__imp__KfReleaseSpinLock) {
  NoteLock("rel", ctx.r3.u32, ctx.lr);
  const std::uint8_t irql_before = thps::irql_gate::ReadIrql(ctx);
  _ZN3rex3ppc19HostToGuestFunctionITnDaXadL_ZNS_6kernel8xboxkrnl23KfReleaseSpinLock_entryENS_9MappedPtrINS_12endian_storeIjLSt6endian4321EEEEEjEEEEvR10PPCContextPh(ctx, base);
  thps::irql_gate::Observe(irql_before, thps::irql_gate::ReadIrql(ctx), ctx.lr);
  thps::guest_critical::Leave();
}

extern "C" REX_FUNC(__imp__KeAcquireSpinLockAtRaisedIrql) {
  NoteLock("acq_irql", ctx.r3.u32, ctx.lr);
  thps::guest_critical::Enter();
  const std::uint8_t irql_before = thps::irql_gate::ReadIrql(ctx);
  _ZN3rex3ppc19HostToGuestFunctionITnDaXadL_ZNS_6kernel8xboxkrnl35KeAcquireSpinLockAtRaisedIrql_entryENS_9MappedPtrINS_12endian_storeIjLSt6endian4321EEEEEEEEEvR10PPCContextPh(ctx, base);
  thps::irql_gate::Observe(irql_before, thps::irql_gate::ReadIrql(ctx), ctx.lr);
}

extern "C" REX_FUNC(__imp__KeReleaseSpinLockFromRaisedIrql) {
  NoteLock("rel_irql", ctx.r3.u32, ctx.lr);
  const std::uint8_t irql_before = thps::irql_gate::ReadIrql(ctx);
  _ZN3rex3ppc19HostToGuestFunctionITnDaXadL_ZNS_6kernel8xboxkrnl37KeReleaseSpinLockFromRaisedIrql_entryENS_9MappedPtrINS_12endian_storeIjLSt6endian4321EEEEEEEEEvR10PPCContextPh(ctx, base);
  thps::irql_gate::Observe(irql_before, thps::irql_gate::ReadIrql(ctx), ctx.lr);
  thps::guest_critical::Leave();
}

// Which job is running.
//
// `sub_8239F020` is the job dispatcher: `job = *(r3 + 20)`, then it loads `fn = *(job + 0)`, `r3 = *(job + 4)` and
// `r4 = *(job + 8)` and calls `fn`. A histogram of `fn` with counts, reported once a second, means a job that only
// appears at a transition is visible as a new entry - which is how the 0x24 fault at frame 15,842 will be named.

namespace {

std::mutex g_job_mutex;
std::map<std::uint32_t, std::uint64_t> g_job_counts;
std::atomic<std::uint32_t> g_job_new{0};

}  // namespace

extern "C" REX_FUNC(sub_8239F020) {
  if (REXCVAR_GET(guest_native_job_census)) {
    const auto read32 = [base](std::uint32_t address) -> std::uint32_t {
      return (std::uint32_t(base[address]) << 24) | (std::uint32_t(base[address + 1]) << 16) |
             (std::uint32_t(base[address + 2]) << 8) | std::uint32_t(base[address + 3]);
    };
    const std::uint32_t job = read32(ctx.r3.u32 + 20u);
    if (job != 0) {
      const std::uint32_t fn = read32(job);
      std::lock_guard lock(g_job_mutex);
      auto& count = g_job_counts[fn];
      if (count++ == 0) {
        g_job_new.fetch_add(1, std::memory_order_relaxed);
        REXLOG_INFO("job census: new job fn={:08X} (arg1={:08X} arg2={:08X})", fn, read32(job + 4u),
                    read32(job + 8u));
      }
    }
  }
  __imp__sub_8239F020(ctx, base);
}

// The job's life in four steps, so a missing step is visible rather than inferred.
//
// `sub_8234AA98` allocates 312 bytes from the pool, `sub_8234AB70` constructs the job (its base constructor
// writes `+24 = 0` and the constructor writes `+308 = 0`), and only `sub_8234AD38` / `sub_8234ADA8` ever fill
// `+308`. The render pass then calls `sub_8234ABE0`, which reads `+24 & 0x1800`: **non-zero skips the call**, so
// a zero flag word is what sends the job down the `sub_8236F898(*(job+308))` path - and that faults when `+308`
// was never filled.
//
// Logging the pointer at each step answers the only question left: did the faulting job reach the filler?
namespace {
void RecordConstruction(std::uint32_t job, std::uint32_t lr, thps::job_history::Ctor kind,
                        std::uint32_t flags_after) {
  std::lock_guard lock(thps::job_history::Mutex());
  auto& entry = thps::job_history::Slot(job);
  entry.ctor = kind;
  entry.ctor_lr = lr;
  entry.ctor_thread = thps::job_history::CurrentThread();
  entry.ctor_frame = static_cast<std::uint32_t>(thps::native_presenter::PresentedFrames());
  entry.ctor_flags_after = flags_after;
}
}  // namespace

extern "C" REX_FUNC(sub_8234AB70) {
  const std::uint32_t job = ctx.r3.u32;
  __imp__sub_8234AB70(ctx, base);
  if (REXCVAR_GET(guest_native_job_census)) {
    const auto read32 = [base](std::uint32_t address) -> std::uint32_t {
      return (std::uint32_t(base[address]) << 24) | (std::uint32_t(base[address + 1]) << 16) |
             (std::uint32_t(base[address + 2]) << 8) | std::uint32_t(base[address + 3]);
    };
    RecordConstruction(job, ctx.lr, thps::job_history::Ctor::k8234AB70, read32(job + 24u));
  }
}

extern "C" REX_FUNC(sub_8234ADE8) {
  const std::uint32_t job = ctx.r3.u32;
  __imp__sub_8234ADE8(ctx, base);
  if (REXCVAR_GET(guest_native_job_census)) {
    const auto read32 = [base](std::uint32_t address) -> std::uint32_t {
      return (std::uint32_t(base[address]) << 24) | (std::uint32_t(base[address + 1]) << 16) |
             (std::uint32_t(base[address + 2]) << 8) | std::uint32_t(base[address + 3]);
    };
    RecordConstruction(job, ctx.lr, thps::job_history::Ctor::k8234ADE8, read32(job + 24u));
  }
}

extern "C" REX_FUNC(sub_8234AB00) {
  const std::uint32_t job = ctx.r3.u32;
  __imp__sub_8234AB00(ctx, base);
  if (REXCVAR_GET(guest_native_job_census)) {
    const auto read32 = [base](std::uint32_t address) -> std::uint32_t {
      return (std::uint32_t(base[address]) << 24) | (std::uint32_t(base[address + 1]) << 16) |
             (std::uint32_t(base[address + 2]) << 8) | std::uint32_t(base[address + 3]);
    };
    RecordConstruction(job, ctx.lr, thps::job_history::Ctor::k8234AB00, read32(job + 24u));
  }
}

namespace {
void RecordFill(std::uint32_t job, std::uint32_t lr, bool alt, std::uint32_t arg4, std::uint32_t arg5,
                std::uint32_t arg6, std::uint32_t caller_r3, std::uint32_t result) {
  std::lock_guard lock(thps::job_history::Mutex());
  auto& entry = thps::job_history::Slot(job);
  ++entry.fill_calls;
  (alt ? entry.fill_8234ADA8 : entry.fill_8234AD38) += 1;
  entry.fill_lr = lr;
  entry.fill_thread = thps::job_history::CurrentThread();
  entry.fill_frame = static_cast<std::uint32_t>(thps::native_presenter::PresentedFrames());
  entry.fill_arg4 = arg4;
  entry.fill_arg5 = arg5;
  entry.fill_arg6 = arg6;
  entry.fill_caller_r3 = caller_r3;
  entry.fill_result = result;
}
}  // namespace

extern "C" REX_FUNC(sub_8234AD38) {
  const std::uint32_t job = ctx.r3.u32;
  // Captured at entry: after the body returns, `ctx.lr` is whatever the callee restored, which is not the caller's
  // return address when the callee is reached indirectly.
  const std::uint32_t entry_lr = ctx.lr;
  const std::uint32_t arg5 = ctx.r5.u32, arg6 = ctx.r6.u32;
  const std::uint32_t caller_r3 = ctx.r3.u32;
  __imp__sub_8234AD38(ctx, base);
  if (REXCVAR_GET(guest_native_job_census)) {
    const auto read32 = [base](std::uint32_t address) -> std::uint32_t {
      return (std::uint32_t(base[address]) << 24) | (std::uint32_t(base[address + 1]) << 16) |
             (std::uint32_t(base[address + 2]) << 8) | std::uint32_t(base[address + 3]);
    };
    // `+308` after the call is the branch outcome: non-zero means the filler produced a resource, zero means it left
    // without one - which is the case that decides fault A.
    RecordFill(job, entry_lr, false, arg5, arg6, 0, caller_r3, read32(job + 308u));
  }
}

extern "C" REX_FUNC(sub_8234ADA8) {
  const std::uint32_t job = ctx.r3.u32;
  // Captured at entry: after the body returns, `ctx.lr` is whatever the callee restored, which is not the caller's
  // return address when the callee is reached indirectly.
  const std::uint32_t entry_lr = ctx.lr;
  const std::uint32_t arg5 = ctx.r5.u32, arg6 = ctx.r6.u32;
  const std::uint32_t caller_r3 = ctx.r3.u32;
  __imp__sub_8234ADA8(ctx, base);
  if (REXCVAR_GET(guest_native_job_census)) {
    const auto read32 = [base](std::uint32_t address) -> std::uint32_t {
      return (std::uint32_t(base[address]) << 24) | (std::uint32_t(base[address + 1]) << 16) |
             (std::uint32_t(base[address + 2]) << 8) | std::uint32_t(base[address + 3]);
    };
    RecordFill(job, entry_lr, true, arg5, arg6, 0, caller_r3, read32(job + 308u));
  }
}

// Is a job released while it is still linked?
//
// `sub_8239A460` is the pool free - the exact mirror of the allocator `sub_8239A1F0`: same critical section at
// `0x82970000+4696`, same class lookup, same tail call. A job is 312 bytes from that pool, so a free of a block the
// render pass can still reach from `manager+100` is the use-after-free seen as `+4 = 0x80808080` on a node the pass
// then walks.
//
// Each argument is tested against the live list rather than guessing which register carries the block: a match is
// the evidence, and the caller LR says which path released it.
extern "C" REX_FUNC(sub_8239A460) {
  const std::uint32_t args[4] = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32};
  const std::uint32_t manager = thps::render_workload::LastManager();
  if (manager != 0) {
    const auto read32 = [base](std::uint32_t address) -> std::uint32_t {
      return (std::uint32_t(base[address]) << 24) | (std::uint32_t(base[address + 1]) << 16) |
             (std::uint32_t(base[address + 2]) << 8) | std::uint32_t(base[address + 3]);
    };
    std::uint32_t node = read32(manager + 100u);
    int index = 0;
    while (node != 0 && index < 4096) {
      for (int a = 0; a < 4; ++a) {
        if (args[a] == node) {
          static std::atomic<std::uint32_t> logged{0};
          if (logged.fetch_add(1, std::memory_order_relaxed) < 8) {
            REXLOG_INFO("free while linked: node={:08X} arg{}={:08X} index={} manager={:08X} caller={:08X} "
                        "flags={:08X} resource={:08X}", node, a, args[a], index, manager, ctx.lr,
                        read32(node + 24u), read32(node + 308u));
          }
        }
      }
      node = read32(node + 4u);
      ++index;
      if (node == 0x80808080u) break;
    }
  }
  if (REXCVAR_GET(guest_native_job_census)) {
    // Does this hook see the pool at all, and does it ever see a job? `*(arg+0) == 0x82017138` is the job vtable,
    // so a job argument is identifiable without guessing which register carries the block.
    static std::atomic<std::uint32_t> logged{0};
    if (logged.fetch_add(1, std::memory_order_relaxed) < 8) {
      const auto peek = [base](std::uint32_t address) -> std::uint32_t {
        if (address == 0) return 0;
        return (std::uint32_t(base[address]) << 24) | (std::uint32_t(base[address + 1]) << 16) |
               (std::uint32_t(base[address + 2]) << 8) | std::uint32_t(base[address + 3]);
      };
      REXLOG_INFO("pool free: args={:08X},{:08X},{:08X},{:08X} arg0[0]={:08X} arg1[0]={:08X} caller={:08X}",
                  args[0], args[1], args[2], args[3], peek(args[0]), peek(args[1]), ctx.lr);
    }
  }
  __imp__sub_8239A460(ctx, base);
}

// The render-job arena (sub_8234AA98) is core: see native_runtime_core.cpp.

// The guest's clear colour, taken from the packet builder that emits it.
//
// `sub_823BC3D8(state, packet_cursor)` writes the clear's PM4 register sequence and appends the colour it reads from
// `*(state + 12432)`. That field is the clear colour the guest itself is about to put in the packet, so publishing it
// needs no probe, no PM4 parse and no emulated GPU - which matters because the existing clear recovery
// (`JoinCpuClear`) is driven by the guest-output probe and never runs with no plugin, which is why nothing native had a
// clear colour to show.
//
// Read-only: the body runs untouched, and the value is only recorded for the presenter to present.
extern "C" REX_FUNC(sub_823BC3D8) {
  const std::uint32_t state = ctx.r3.u32;
  // Is the clear colour an argument or a state field? D3D's Clear takes it as an argument, and the recompiled body
  // emits a fixed register block then appends `*(state+12432)`; a constant 0xFFFFFFFF from that field is as likely to
  // be a colour write mask as a white clear. Logging the entry registers distinguishes "argument" from "state" in one
  // run: an argument that varies per screen shows up here, a state field that is always all-ones does not.
  if (state != 0) {
    static std::mutex arg_mutex;
    static std::vector<std::uint32_t> args_seen;
    static std::atomic<std::uint32_t> calls{0};
    const std::uint32_t n = calls.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 6) {
      REXLOG_INFO("clear builder args: state={:08X} a2={:08X} a3={:08X} a4={:08X} a5={:08X} a6={:08X} a7={:08X} "
                  "caller={:08X}", state, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32,
                  ctx.r9.u32, ctx.lr);
    }
    std::lock_guard guard(arg_mutex);
    for (const std::uint32_t arg : {ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, ctx.r9.u32}) {
      if (std::find(args_seen.begin(), args_seen.end(), arg) == args_seen.end() && args_seen.size() < 24) {
        args_seen.push_back(arg);
        REXLOG_INFO("clear builder distinct arg {} = {:08X}", args_seen.size(), arg);
      }
    }
  }
  __imp__sub_823BC3D8(ctx, base);
  if (state != 0) {
    const auto read32 = [base](std::uint32_t address) -> std::uint32_t {
      return (std::uint32_t(base[address]) << 24) | (std::uint32_t(base[address + 1]) << 16) |
             (std::uint32_t(base[address + 2]) << 8) | std::uint32_t(base[address + 3]);
    };
    const std::uint32_t argb = read32(state + 12432u);
    // **Not** published as a clear colour: this is the default-state block's colour write mask, and this function is a
    // callee of the resolve that performs the real clear, so publishing here would overwrite the resolve's colour with
    // an all-ones mask. Logged to confirm it is constant; see the sub_823BC4B8 hook for the colour that is used.
    // Distinct values, not the first four calls: the question is whether the guest clears to several colours per pass
    // or to one, and a call-counted log answers that only by accident.
    static std::mutex distinct_mutex;
    static std::vector<std::uint32_t> distinct;
    {
      std::lock_guard guard(distinct_mutex);
      if (std::find(distinct.begin(), distinct.end(), argb) == distinct.end() && distinct.size() < 8) {
        distinct.push_back(argb);
        REXLOG_INFO("guest clear: state={:08X} distinct colour {} = {:08X} -> r={} g={} b={} a={}", state,
                    distinct.size(), argb, (argb >> 16) & 0xFF, (argb >> 8) & 0xFF, argb & 0xFF,
                    (argb >> 24) & 0xFF);
      }
    }
  }
}

// The guest's clear colour, from the resolve that performs the clear.
//
// On the 360 a clear happens as part of `D3DDevice_Resolve`, so `sub_823BC4B8` is the real entry point - not the
// default-state emitter `sub_823BC3D8`, which is one of its callees and whose `+12432` is a colour *write mask*.
// Decompiled ABI (frame_end_submit.cpp):
//   sub_823BC4B8(device, flags, source_rect, texture, point, level, slice,
//                const float *clear_color, float clear_z, clear_stencil, parameters)
// so the colour arrives in `r10`: a pointer to four floats at most call sites, null where the resolve does not clear.
// The end-of-frame call passes `{0,0,0,0}` at flags 0; the bloom/warp/shadow passes pass their own colours and
// `flags = 256`. Because the end-of-frame clear carries flags 0, the trigger here is **a supplied colour pointer**, and
// the flags are logged rather than used as the only gate.
//
// Read-only: the pointer is dereferenced and published, and the body then runs untouched.
// The resolve's clear-colour evidence: the distinct colours, logged. The publish itself is core, in
// native_runtime_core.cpp, which calls this only after publishing a colour it has decoded.
void thps::native_runtime::ObserveResolveClear(PPCContext& ctx, std::uint8_t* base) {
  (void)base;
  const std::uint32_t colour_pointer = ctx.r10.u32;
  const std::uint32_t flags = ctx.r4.u32;
  auto* runtime = rex::Runtime::instance();
  auto* memory = runtime != nullptr ? runtime->memory() : nullptr;
  if (memory == nullptr) return;
  const auto* p = memory->TranslateVirtual<const std::uint8_t*>(colour_pointer);
  if (p == nullptr) return;
  const auto read_be_float = [&](int index) -> float {
    const std::uint32_t bits = (std::uint32_t(p[index * 4]) << 24) | (std::uint32_t(p[index * 4 + 1]) << 16) |
                               (std::uint32_t(p[index * 4 + 2]) << 8) | std::uint32_t(p[index * 4 + 3]);
    float value = 0.f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
  };
  const float r = read_be_float(0), g = read_be_float(1), b = read_be_float(2), a = read_be_float(3);
  static std::mutex resolve_mutex;
  static std::vector<std::uint32_t> distinct;
  const std::uint32_t packed = thps::guest_clear::Current();
  std::lock_guard guard(resolve_mutex);
  if (std::find(distinct.begin(), distinct.end(), packed) == distinct.end() && distinct.size() < 12) {
    distinct.push_back(packed);
    REXLOG_INFO("resolve clear: distinct {} flags={} colour=({:.3f},{:.3f},{:.3f},{:.3f}) ptr={:08X}",
                distinct.size(), flags, r, g, b, a, colour_pointer);
  }
}

// Ask the guest what the texture is, instead of decoding its header.
//
// `sub_823B28B0(texture, level, description)` is the guest's own texture level-describe thunk (it forwards to
// `sub_823B19C8`, which reads the extent and writes width at desc+24, height at desc+28, format at desc+0). Decoding those
// header dwords by hand went wrong twice - the fetch constant's layout is not the object's - so the arithmetic is applied
// by the guest itself and only the resulting struct is read. The description buffer comes from the system heap so the
// callee has a guest-writable page, and the calling context is saved and restored around the call.
void DescribeGuestTexture(rex::memory::Memory* memory, std::uint8_t* base, std::uint32_t texture,
                          std::uint32_t* out_description) {
  static std::uint32_t description = 0;
  if (memory == nullptr || texture == 0 || out_description == nullptr) return;
  if (description == 0) description = memory->SystemHeapAlloc(64);
  if (description == 0) return;
  auto* thread = rex::runtime::ThreadState::Get();
  if (thread != nullptr && thread->context() != nullptr) {
    PPCContext& guest_ctx = *thread->context();
    const PPCContext saved = guest_ctx;
    guest_ctx.r3.u64 = texture;
    guest_ctx.r4.u64 = 0;
    guest_ctx.r5.u64 = description;
    __imp__sub_823B28B0(guest_ctx, base);
    guest_ctx = saved;
  }
  const auto* p = memory->TranslateVirtual<const std::uint8_t*>(description);
  if (p == nullptr) return;
  for (int i = 0; i < 8; ++i) {
    const auto* q = p + i * 4;
    out_description[i] = (std::uint32_t(q[0]) << 24) | (std::uint32_t(q[1]) << 16) |
                         (std::uint32_t(q[2]) << 8) | std::uint32_t(q[3]);
  }
}

// DrawPrimitiveUP: where the title's 2D and UI geometry actually goes.
//
// The text renderer emits `text_vertex { x, y, z, w, colour, u, v }` quads into a global batch and flushes them, and
// `sub_823B42A8(device, type, count, vertices, stride)` is the immediate-mode entry it ends in - decompiled from
// `inline_il_8236E2B8.cpp` as `void sub_823B42A8(void *device, u32 type, u32 count, const fade_vertex *vertices,
// u32 stride)`. It had **no hook in the player build**: `retail_ui_draw_bridge.cpp` hooks it, but that file compiles only
// under THPS_UI_GEOMETRY_DIAGNOSTICS, which the player configuration turns off. That is why nothing appeared at the
// indexed and non-indexed entries: the UI path is neither of those.
//
// Counts, not just the first few calls: the value of this census is whether small batches exist, so the index/vertex
// count of each call is recorded in a histogram and reported every second alongside the draw totals.
// (native_rect_panels and the UI text append are core: native_runtime_core.cpp. This is the diagnostic body.)

// The UI draw's evidence (census, probes, logs). Called from the core UI hook (native_runtime_core.cpp) before its
// own append; it never appends and never calls the original.
void thps::native_runtime::ObserveUiUp(PPCContext& ctx, std::uint8_t* base) {
  // Read D3D's pending-state slots here, at DrawPrimitiveUP's own entry, before the body runs and commits them.
  //
  // The separate `sub_823B3DF8` override fires once per run while DrawPrimitiveUP runs ~108,000 times, so that hook cannot see
  // the per-draw state - most likely the recompiled body reaches the commit through `__imp__sub_823B3DF8` or an inlined copy, which
  // bypasses a `REX_FUNC` override. Reading the same slots from the entry we already override has no reachability question: this
  // frame runs for every draw by construction, and the pending blocks are still uncommitted at this point, which is exactly the
  // state the draw is about to use.
  if (auto* probe_runtime = rex::Runtime::instance();
      probe_runtime != nullptr && probe_runtime->memory() != nullptr) {
    auto* probe_memory = probe_runtime->memory();
    const auto* probe_device = probe_memory->TranslateVirtual<const std::uint8_t*>(ctx.r3.u32);
    thps::ui_state::ProbeCommit(probe_device, ctx.lr, probe_memory);
    // Also sample the register shadow these masks select from, for one panel and one text draw. The diff between the two is the
    // per-batch state, independent of which dirty bit means what.
    if (probe_device != nullptr && ctx.r6.u32 != 0) {
      const auto* probe_vertices = probe_memory->TranslateVirtual<const std::uint8_t*>(ctx.r6.u32);
      thps::ui_state::ProbeShadow(probe_device, thps::ui_state::IsTextLike(probe_vertices, ctx.r5.u32), probe_memory);
    }
  }
  {
    static std::atomic<std::uint64_t> calls{0};
    static std::atomic<std::uint64_t> vertices_total{0};
    static std::atomic<std::uint32_t> small_calls{0};   // <= 64 vertices: glyph/sprite scale
    static std::atomic<std::uint32_t> distinct_types{0};
    static std::mutex type_mutex;
    static std::vector<std::uint32_t> types;
    const std::uint32_t count = ctx.r5.u32;
    calls.fetch_add(1, std::memory_order_relaxed);
    vertices_total.fetch_add(count, std::memory_order_relaxed);
    if (count != 0 && count <= 64) small_calls.fetch_add(1, std::memory_order_relaxed);
    {
      std::lock_guard guard(type_mutex);
      if (std::find(types.begin(), types.end(), ctx.r4.u32) == types.end() && types.size() < 12) {
        types.push_back(ctx.r4.u32);
        REXLOG_INFO("ui up: new primitive type {} = {} (count {} stride {} vertices {:08X})", types.size(),
                    ctx.r4.u32, count, ctx.r7.u32, ctx.r6.u32);
      }
    }
    // Snapshot the live batch for the presenter: the batch is transient, so it has to be copied while the draw is here.
    if (ctx.r4.u32 == 13u && count != 0 && (count % 4u) == 0u && count <= 4096u) {
      auto* runtime = rex::Runtime::instance();
      auto* memory = runtime != nullptr ? runtime->memory() : nullptr;
      const auto* source = (memory != nullptr && ctx.r6.u32 != 0)
                               ? memory->TranslateVirtual<const std::uint8_t*>(ctx.r6.u32)
                               : nullptr;
      if (source != nullptr) {
        // The sheet this draw samples. A text flush publishes it before its body reaches this draw (the flush hook above, from the
        // decomp's own chain). Any other draw has no flush, and takes the stage-0 bind the SetTexture hook recorded.
        const std::uint32_t flush_sheet = thps::ui_texture::GetCurrentBatch();
        if (flush_sheet != 0) {
          // The premise under the batch sheet, counted rather than assumed: the stage-0 bind the SetTexture hook recorded should be
          // the sheet the flush computed. A disagreement means some bind reaches the device without that hook.
          static std::atomic<std::uint32_t> text_draws{0};
          static std::atomic<std::uint32_t> stage0_agrees{0};
          if (thps::ui_texture::Resource().load(std::memory_order_relaxed) == flush_sheet)
            stage0_agrees.fetch_add(1, std::memory_order_relaxed);
          const std::uint32_t n = text_draws.fetch_add(1, std::memory_order_relaxed) + 1;
          if (n % 512u == 0u)
            REXLOG_INFO("text draws: {} sampled, stage-0 bind agreed with the flush sheet on {}", n,
                        stage0_agrees.load(std::memory_order_relaxed));
        }
        // Measurement: the device state words a text draw runs under, with its first vertex's alpha and its sheet. Each distinct
        // combination is logged once (up to 64), so the state-to-alpha mapping is a table rather than an impression. The state
        // object is the one sub_82366DA8 writes (*(0x827F3B50) + 6680), and the compare and control words are the render-state
        // map's cache offsets 176, 192 and 400.
        if (flush_sheet != 0 && memory != nullptr) {
          const auto guest_word = [memory](std::uint32_t address) -> std::uint32_t {
            const auto* q = memory->TranslateVirtual<const std::uint8_t*>(address);
            if (q == nullptr) return 0;
            return (std::uint32_t(q[0]) << 24) | (std::uint32_t(q[1]) << 16) | (std::uint32_t(q[2]) << 8) | std::uint32_t(q[3]);
          };
          const std::uint32_t state_object = guest_word(0x827F3B50u);
          const std::array<std::uint32_t, 6> text_key{guest_word(state_object + 6680u), guest_word(state_object + 176u),
                                                      guest_word(state_object + 192u), guest_word(state_object + 400u),
                                                      std::uint32_t(source[16]), flush_sheet};
          static std::mutex text_state_mutex;
          static std::vector<std::array<std::uint32_t, 6>> text_states;
          std::lock_guard text_guard(text_state_mutex);
          if (text_states.size() < 64 && std::find(text_states.begin(), text_states.end(), text_key) == text_states.end()) {
            text_states.push_back(text_key);
            REXLOG_INFO("text state: blend={:08X} cmp176={:08X} b192={:08X} ctrl400={:08X} vertex_alpha={:02X} sheet={:08X} "
                        "count={}", text_key[0], text_key[1], text_key[2], text_key[3], text_key[4], text_key[5], count);
          }
        }
        const auto* device = memory->TranslateVirtual<const std::uint8_t*>(ctx.r3.u32);
        // The panel-versus-text state diff lives in its own translation unit: this file is large, and brace-counted text edits
        // in it broke three builds. A plain call keeps probe failures local.
        thps::ui_state::Probe(thps::ui_state::IsTextLike(source, count), device);
      }
    }
    // One full sample, the foothold draw: the first small batch with its first vertex words.
    static std::atomic<std::uint32_t> sampled{0};
    if (count != 0 && count <= 64 && sampled.fetch_add(1, std::memory_order_relaxed) < 2) {
      auto* runtime = rex::Runtime::instance();
      auto* memory = runtime != nullptr ? runtime->memory() : nullptr;
      const auto* v = (memory != nullptr && ctx.r6.u32 != 0)
                          ? memory->TranslateVirtual<const std::uint8_t*>(ctx.r6.u32)
                          : nullptr;
      if (v != nullptr) {
        const auto rd = [&](int index) -> std::uint32_t {
          const auto* p2 = v + index * 4;
          return (std::uint32_t(p2[0]) << 24) | (std::uint32_t(p2[1]) << 16) | (std::uint32_t(p2[2]) << 8) |
                 std::uint32_t(p2[3]);
        };
        REXLOG_INFO("ui up sample: type={} count={} stride={} verts={:08X} caller={:08X} v0..v7="
                    "{:08X} {:08X} {:08X} {:08X} {:08X} {:08X} {:08X} {:08X}", ctx.r4.u32, count, ctx.r7.u32,
                    ctx.r6.u32, ctx.lr, rd(0), rd(1), rd(2), rd(3), rd(4), rd(5), rd(6), rd(7));
        thps::ui_atlas::ProbeOnce(memory, ctx.r3.u32);
        thps::ui_texture::DumpOnce(memory);
        {
          std::uint32_t description[8] = {};
          DescribeGuestTexture(memory, base, thps::ui_texture::Resource().load(std::memory_order_relaxed),
                               description);
          REXLOG_INFO("ui texture desc: format={:08X} width={} height={} | words {:08X} {:08X} {:08X} {:08X} "
                      "{:08X} {:08X} {:08X} {:08X}", description[0], description[6], description[7],
                      description[0], description[1], description[2], description[3], description[4],
                      description[5], description[6], description[7]);
        }
      }
    }
    (void)distinct_types;
    // Per-second report from the same thread that counts, so a rate is visible without a log flood.
    static std::uint64_t last_calls = 0;
    const std::uint64_t now = calls.load(std::memory_order_relaxed);
    const std::uint64_t previous = last_calls;
    if (now != previous && (now / 64) != (previous / 64)) {
      last_calls = now;
      REXLOG_INFO("ui up census: calls={} vertices={} small={}", now,
                  vertices_total.load(std::memory_order_relaxed), small_calls.load(std::memory_order_relaxed));
    }
  }
}

// D3D's pending-state commit, observed read-only at entry.
//
// `sub_823B42A8` (DrawPrimitiveUP) calls this first, and its body is where the lazy-state model becomes visible: it loads five
// pending pointers from the device at `+0, +8, +16, +24, +32`, copies each non-null one into a device shadow through
// `sub_823C1B28` / `sub_823C28D8` / `sub_823C1560`, and clears the pointer afterwards. A non-null pointer is therefore a dirty
// bit, which is exactly the mask the per-batch state needs - and peeking at the pending block gives the layout of whatever set
// it. Read-only: the body runs unchanged.
REX_EXTERN(__imp__sub_823B3DF8);
extern "C" REX_FUNC(sub_823B3DF8) {
  if (auto* runtime = rex::Runtime::instance(); runtime != nullptr && runtime->memory() != nullptr) {
    auto* memory = runtime->memory();
    thps::ui_state::ProbeCommit(memory->TranslateVirtual<const std::uint8_t*>(ctx.r3.u32), ctx.lr, memory);
  }
  __imp__sub_823B3DF8(ctx, base);
}

// The text draw, and the vtable slot that binds the font's texture.
//
// `sub_8234F300` is the title's text string draw, and `restart_batch` calls
// `self->vtable->flush()` then `self->vtable->begin()`. **`begin` is what binds the font's texture** - so the title's own
// answer to "which texture is the font" is `*(*(self) + 12)`, and `data_827E4B88` is the font whose texture it binds.
//
// The vtable and its slots live at fixed guest addresses, so one run names the function and a permanent hook can follow.
extern "C" REX_FUNC(sub_8234F300) {
  {
    static std::atomic<std::uint32_t> logged{0};
    const std::uint32_t self = ctx.r3.u32;
    if (self != 0 && logged.fetch_add(1, std::memory_order_relaxed) < 3) {
      auto* runtime = rex::Runtime::instance();
      auto* memory = runtime != nullptr ? runtime->memory() : nullptr;
      const auto* object = memory != nullptr ? memory->TranslateVirtual<const std::uint8_t*>(self) : nullptr;
      const auto read32 = [memory](std::uint32_t address) -> std::uint32_t {
        if (memory == nullptr) return 0;
        const auto* p = memory->TranslateVirtual<const std::uint8_t*>(address);
        if (p == nullptr) return 0;
        return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) |
               std::uint32_t(p[3]);
      };
      if (object != nullptr) {
        const std::uint32_t vtable = read32(self);
        REXLOG_INFO("text draw: self={:08X} vtable={:08X} begin(+12)={:08X} flush(+20)={:08X} "
                    "face(+32)={:08X} font_global(827E4B88)={:08X}", self, vtable, read32(vtable + 12u),
                    read32(vtable + 20u), read32(self + 32u), read32(0x827E4B88u));
      }
    }
  }
  __imp__sub_8234F300(ctx, base);
}

// `begin(self)` (sub_8234F2C8) binds no texture. Its only callee, sub_82366DA8, is a switch on `*(self+20)` that selects one
// 32-bit state word and stores it through sub_823B9240 when it differs. The sheet of a text batch is decided in flush, below.
extern "C" REX_FUNC(sub_8234F2C8) {
  __imp__sub_8234F2C8(ctx, base);
}

// `flush(self)` (sub_8234FCA0) decides the sheet of the text batch it draws, and the decomp gives the chain exactly:
//   face  = *(0x827E4B88) when that word is non-zero, else *(self+32)     lwz r30,19336(r29) / lwz r30,32(r3)
//   sheet = *(*(face+0x20098)+28)                                         lwzx r11,r30,r11 (0x20098) / lwz r4,28(r11)
// The body then calls sub_82374C28(stage 0, sheet), which calls SetTexture(device, 0, sheet) whenever its per-stage cache
// differs, and finally DrawPrimitiveUP(device, QUADLIST, count, 0x827DDB80, 28). So the draw the body reaches samples `sheet`.
// The chain is computed by the core flush hook (native_runtime_core.cpp), before the body runs, and published for exactly
// that draw. This observer logs it; it neither publishes nor calls the original.
void thps::native_runtime::ObserveTextFlush(PPCContext& ctx, std::uint8_t* base, std::uint32_t face,
                                            std::uint32_t chain, std::uint32_t sheet) {
  (void)base;
  const std::uint32_t self = ctx.r3.u32;
  auto* flush_runtime = rex::Runtime::instance();
  auto* flush_memory = flush_runtime != nullptr ? flush_runtime->memory() : nullptr;
  const auto guest32 = [flush_memory](std::uint32_t address) -> std::uint32_t {
    const auto* q = flush_memory != nullptr ? flush_memory->TranslateVirtual<const std::uint8_t*>(address) : nullptr;
    if (q == nullptr) return 0;
    return (std::uint32_t(q[0]) << 24) | (std::uint32_t(q[1]) << 16) | (std::uint32_t(q[2]) << 8) | std::uint32_t(q[3]);
  };
  {
    static std::atomic<std::uint32_t> flush_logged{0};
    if (flush_logged.fetch_add(1, std::memory_order_relaxed) < 24) {
      REXLOG_INFO("text flush: self={:08X} face={:08X} chain={:08X} sheet={:08X} stage0={:08X} sheet_fetch={:08X} {:08X} {:08X}",
                  self, face, chain, sheet, thps::ui_texture::Resource().load(std::memory_order_relaxed),
                  sheet != 0 ? guest32(sheet + 0x1Cu) : 0u, sheet != 0 ? guest32(sheet + 0x20u) : 0u,
                  sheet != 0 ? guest32(sheet + 0x24u) : 0u);
    }
  }
}

// The gate block's unique witness.
//
// `sub_8234DFF8` has exactly one caller in the whole image - line 13971 of `thps_p8_recomp.104.cpp`,
// inside the one-shot display-init block that opens the render gate at `0x827F0000`. A count of this
// function is therefore a count of "did the gate block run", with no ambiguity, unlike `sub_8234DF28`
// which has 23 callers. Debugger readings disagreed with in-process ones about whether the block runs, so
// the only trustworthy witness is one that runs in the process, at the process's own speed.
// The witness itself (NoteDeviceInitialised, Start) is core, in native_runtime_core.cpp. These two observers log around
// it. They are sampled on the calls the logs have always covered (the first and every twentieth).
namespace {
std::atomic<bool> g_gate_sampled{false};
}  // namespace

void thps::native_runtime::ObserveGateBlockBefore(PPCContext& ctx, std::uint8_t* base) {
  static std::atomic<std::uint32_t> calls{0};
  const std::uint32_t n = calls.fetch_add(1, std::memory_order_relaxed) + 1;
  g_gate_sampled.store(n == 1 || n % 20 == 0, std::memory_order_relaxed);
  if (!g_gate_sampled.load(std::memory_order_relaxed)) return;
  const auto guest_u8 = [base](std::uint32_t address) -> std::uint8_t { return base[address]; };
  const auto guest_u32 = [base](std::uint32_t address) -> std::uint32_t {
    std::uint32_t raw = 0;
    std::memcpy(&raw, base + address, sizeof(raw));
    return __builtin_bswap32(raw);
  };
  // `lr` proves the call came from the block (the return address after its call site is 0x82329064),
  // and the surrounding words show where a stored 1 actually lands if the offset is not what the
  // disassembly implies.
  REXLOG_INFO("gate block: call {} lr={:08X} latch8={} latch16={} latch32={} gate={} state={:08X}", n,
              ctx.lr, unsigned(guest_u8(0x82779C10u)),
              unsigned([&] { std::uint16_t v = 0; std::memcpy(&v, base + 0x82779C10u, 2);
                             return __builtin_bswap16(v); }()),
              guest_u32(0x82779C10u), unsigned(guest_u8(0x827F0000u)),
              guest_u32(0x827F3B50u));
  for (std::uint32_t address = 0x82779C00u; address <= 0x82779C20u; address += 4) {
    REXLOG_INFO("  around latch {:08X} = {:08X}", address, guest_u32(address));
  }
}

void thps::native_runtime::ObserveGateBlockAfter(PPCContext&, std::uint8_t* base) {
  if (!g_gate_sampled.load(std::memory_order_relaxed)) return;
  const auto guest_u8 = [base](std::uint32_t address) -> std::uint8_t { return base[address]; };
  const auto guest_u32 = [base](std::uint32_t address) -> std::uint32_t {
    std::uint32_t raw = 0;
    std::memcpy(&raw, base + address, sizeof(raw));
    return __builtin_bswap32(raw);
  };
  REXLOG_INFO("gate block: after body: latch={} gate={} state={:08X} state_word={}",
              unsigned(guest_u8(0x82779C10u)), unsigned(guest_u8(0x827F0000u)),
              guest_u32(0x827F3B50u),
              guest_u32(guest_u32(0x827F3B50u) + 176u));
}

extern "C" REX_FUNC(sub_823223A0) {
  const auto caller = thps8::camera_lifecycle::ClassifyRetireCaller(ctx.lr);
  const auto producer = CurrentGuestProducer();
  thps8::camera_lifecycle::CaptureLogicalRetire(
      LifecycleOps(&CallOriginalViewportRetire), &ctx, base, caller, producer);
}

extern "C" REX_FUNC(sub_82324028) {
  // Adapter tests prove composition when this override is entered. The RoleC
  // occurrence is collector-only only inside the exact sub_823240A0 bracket;
  // stage plus this inner LR is deliberately insufficient.
  const std::uint32_t owner = ctx.r3.u32;
  const std::uint32_t lr = ctx.lr;
  const auto producer = CurrentGuestProducer();
  if (thps8::camera_collector::IsCollectorDestructorClear(owner, lr)) {
    CallOriginalCameraClear(nullptr, &ctx, base);
    thps8::camera_collector::NoteCollectorDestructorClear(owner, lr);
    return;
  }
  thps8::camera_lifecycle::CaptureClearHelper(
      LifecycleOps(&CallOriginalCameraClear), &ctx, base, owner, lr, producer);
  if (lr == thps8::camera_collector::kCollectorClearLr)
    thps8::camera_collector::NoteCollectorClear(owner, lr);
}

extern "C" REX_FUNC(sub_82323190) {
  const auto caller = thps8::camera_collector::ClassifyCaller(ctx.lr);
  const auto producer = CurrentGuestProducer();
  auto lease = thps8::hooks::TitleStateHooks::
      AcquireLinkedViewportRegistryMembershipV59Producer();
  CollectorSinkContext sinks{&lease};
  thps8::camera_collector::CaptureOps ops{
      .original = &CallOriginalCameraCollector,
      .read = &ReadCheckedGuestRange,
  };
  if (lease) {
    ops.sink_context = &sinks;
    ops.batch_sink = &ObserveCompositeCollectorBatch;
  }
  // CaptureSweep owns the one retail call even when diagnostics have no live
  // owner. The lease, when present, spans both scans and every nested hook.
  thps8::camera_collector::CaptureSweep(ops, &ctx, base, caller, producer);
}

extern "C" REX_FUNC(sub_82323E38) {
  const std::uint32_t lr = ctx.lr;
  if (lr != thps8::camera_collector::kCollectorTeardownLr) {
    __imp__sub_82323E38(ctx, base);
    return;
  }
  thps8::camera_collector::CaptureTeardown(
      {.original = &CallOriginalCollectorTeardown,
       .read = &ReadCheckedGuestRange},
      &ctx, base, ctx.r3.u32, lr);
}

// This must not share the generated sub_8234ADE8 symbol. Its vtable slot is
// transactionally redirected while generated direct calls retain retail.
extern "C" REX_FUNC(LinkedCollectorDestructorDispatcherWrapper) {
  const std::uint32_t lr = ctx.lr;
  auto transaction =
      thps8::hooks::TitleStateHooks::AcquireLinkedDispatcherWrapperTransaction(
          lr);
  // Only the collector's derived deleting-destructor vcall may establish the
  // outer private bracket.
  if (lr != thps8::camera_collector::kCollectorDerivedDestructorLr) {
    __imp__sub_8234ADE8(ctx, base);
    transaction.RetailReturned();
    return;
  }
  thps8::camera_collector::CaptureDerivedDestructor(
      {.original = &CallOriginalCollectorDerivedDestructor}, &ctx, base,
      ctx.r3.u32, ctx.r4.u32, lr);
  transaction.RetailReturned();
}

// The corrected derived destructor invokes this base destructor directly at
// LR 0x8234AE28. A strong linked adapter is required for the nested bracket;
// the dispatcher slot at 0x823240A0 is deliberately left untouched.
extern "C" REX_FUNC(sub_823240A0) {
  const std::uint32_t lr = ctx.lr;
  if (lr != thps8::camera_collector::kCollectorDestructorLr) {
    __imp__sub_823240A0(ctx, base);
    return;
  }
  thps8::camera_collector::CaptureDestructor(
      {.original = &CallOriginalCollectorDestructor}, &ctx, base, ctx.r3.u32,
      lr);
}

extern "C" REX_FUNC(sub_823990A0) {
  const std::uint32_t lr = ctx.lr;
  if (thps8::thp8_seed_guest::ConsumeFallbackFree(ctx.r4.u32))
    return;
  if (lr == thps8::camera_collector::kCollectorObjectFreeLr) {
    thps8::camera_collector::CaptureObjectFree(
        {.original = &CallOriginalCollectorAllocator}, &ctx, base,
        ctx.r3.u32, ctx.r4.u32, lr);
    return;
  }
  if (lr != thps8::camera_collector::kCollectorAllocatorLr) {
    __imp__sub_823990A0(ctx, base);
    return;
  }
  thps8::camera_collector::CaptureAllocator(
      {.original = &CallOriginalCollectorAllocator}, &ctx, base, ctx.r3.u32,
      ctx.r4.u32, lr);
}

namespace thps8::hooks {

namespace {

struct SeedGuestCallContext {
  std::uint8_t *base;
  rex::CallFrame frame;
  std::optional<rex::ppc::stack_guard> guard;

  SeedGuestCallContext(PPCContext &parent, std::uint8_t *guest_base)
      : base(guest_base), frame(parent) {
    guard.emplace(frame.ctx);
  }
};

bool SeedPushZeroed(void *opaque, std::size_t size,
                    std::uint32_t *address) noexcept {
  if (!opaque || !address || size != 16)
    return false;
  auto &call = *static_cast<SeedGuestCallContext *>(opaque);
  try {
    std::array<std::uint8_t, 16> zero{};
    *address = rex::ppc::stack_push(call.frame.ctx, call.base, zero.data(),
                                    zero.size());
    return *address != 0;
  } catch (...) {
    return false;
  }
}

bool SeedPushString(void *opaque, std::string_view value,
                    std::uint32_t *address) noexcept {
  if (!opaque || !address ||
      (value != thp8_seed_guest::kPakBasename &&
       value != thp8_seed_guest::kRootQb &&
       value != thp8_seed_guest::kOptionsQb))
    return false;
  auto &call = *static_cast<SeedGuestCallContext *>(opaque);
  try {
    *address =
        rex::ppc::stack_push_string(call.frame.ctx, call.base, value.data());
    return *address != 0;
  } catch (...) {
    return false;
  }
}

bool SeedInvoke(void *opaque, std::uint32_t address,
                std::span<const std::uint32_t> args) noexcept {
  if (!opaque)
    return false;
  auto &call = *static_cast<SeedGuestCallContext *>(opaque);
  try {
    rex::ppc::stack_guard invocation_guard(call.frame.ctx);
    std::array<std::uint8_t, 0x70> invocation_frame{};
    (void)rex::ppc::stack_push(call.frame.ctx, call.base,
                               invocation_frame.data(),
                               invocation_frame.size());
    if (address == thp8_seed_guest::kCStructConstruct && args.size() == 1) {
      rex::ppc::ImportFunction<void(std::uint32_t)> fn{__imp__sub_82211B90};
      fn(call.frame, call.base, args[0]);
      return true;
    }
    if (address == thp8_seed_guest::kCStructAddString && args.size() == 3) {
      rex::ppc::ImportFunction<void(std::uint32_t, std::uint32_t,
                                    std::uint32_t)>
          fn{__imp__sub_82214768};
      fn(call.frame, call.base, args[0], args[1], args[2]);
      return true;
    }
    if (address == thp8_seed_guest::kCStructAddChecksum && args.size() == 3) {
      rex::ppc::ImportFunction<void(std::uint32_t, std::uint32_t,
                                    std::uint32_t)>
          fn{__imp__sub_82214A50};
      fn(call.frame, call.base, args[0], args[1], args[2]);
      return true;
    }
    if (address == thp8_seed_guest::kCStructDestroy && args.size() == 1) {
      rex::ppc::ImportFunction<void(std::uint32_t)> fn{__imp__sub_82213B18};
      fn(call.frame, call.base, args[0]);
      return true;
    }
    if (address == thp8_seed_guest::kRunScript && args.size() == 6) {
      rex::ppc::ImportFunction<void(std::uint32_t, std::uint32_t,
                                    std::uint32_t, std::uint32_t,
                                    std::uint32_t, std::uint32_t)>
          fn{__imp__sub_822109A0};
      fn(call.frame, call.base, args[0], args[1], args[2], args[3], args[4],
         args[5]);
      return true;
    }
  } catch (...) {
    return false;
  }
  return false;
}

bool SeedInvokeLoadPak(void *opaque, std::span<const std::uint32_t> args,
                       bool *accepted) noexcept {
  if (!opaque || !accepted || args.size() != 2)
    return false;
  auto &call = *static_cast<SeedGuestCallContext *>(opaque);
  try {
    rex::ppc::stack_guard invocation_guard(call.frame.ctx);
    std::array<std::uint8_t, 0x70> invocation_frame{};
    (void)rex::ppc::stack_push(call.frame.ctx, call.base,
                               invocation_frame.data(),
                               invocation_frame.size());
    struct Invocation final {
      SeedGuestCallContext *call;
      std::uint32_t params;
      std::uint32_t script;
      std::uint32_t result = 0;
    } invocation{&call, args[0], args[1]};
    const auto local_frame = call.frame.ctx;
    const bool returned = thp8_seed_guest::InvokeScopedLoadPak(
        &invocation, +[](void *opaque) {
          auto &load = *static_cast<Invocation *>(opaque);
          rex::ppc::ImportFunction<std::uint32_t(std::uint32_t, std::uint32_t)>
              fn{__imp__sub_821FAC60};
          load.result = fn(load.call->frame, load.call->base, load.params,
                           load.script);
        });
    if (!returned) {
      // The private sentinel unwinds generated LoadPak before its normal PPC
      // epilogue. Re-establish this invocation's local frame so the existing
      // invocation guard, CStruct finalizer, and outer stack guard can retire
      // in their normal order.
      call.frame.ctx = local_frame;
      return false;
    }
    *accepted = invocation.result != 0;
    return true;
  } catch (...) {
    return false;
  }
}

bool SeedInvokeLoadQb(void *opaque,
                      std::span<const std::uint32_t> args) noexcept {
  if (!opaque || args.size() != 2)
    return false;
  auto &call = *static_cast<SeedGuestCallContext *>(opaque);
  try {
    rex::ppc::stack_guard invocation_guard(call.frame.ctx);
    std::array<std::uint8_t, 0x70> invocation_frame{};
    (void)rex::ppc::stack_push(call.frame.ctx, call.base,
                               invocation_frame.data(),
                               invocation_frame.size());
    rex::ppc::ImportFunction<void(std::uint32_t, std::uint32_t)> fn{
        __imp__sub_822A4628};
    fn(call.frame, call.base, args[0], args[1]);
    return true;
  } catch (...) {
    return false;
  }
}

bool SeedRead(void *, std::uint32_t address, void *destination,
              std::size_t size) noexcept {
  return ReadCheckedGuestRange(nullptr, address, destination, size);
}

void SeedRestoreStack(void *opaque) noexcept {
  if (opaque)
    static_cast<SeedGuestCallContext *>(opaque)->guard.reset();
}

} // namespace

std::optional<bool>
CallLinkedGuestPredicate(void *, const guest::QueryPredicate &query,
                         const guest::GuestExecutionFrame &execution_frame) {
  if (query.predicate != guest::Predicate::IsFrontend ||
      !execution_frame.Complete()) {
    return std::nullopt;
  }

  // The drain lends this adapter the exact proven Main-XThread boundary
  // frame. Copy its two addresses before doing any guest work; neither the
  // envelope nor its parent/base fields may be observed after retail runs.
  auto &parent =
      *static_cast<PPCContext *>(execution_frame.parent_context);
  auto *const base =
      reinterpret_cast<std::uint8_t *>(execution_frame.guest_base);
  rex::CallFrame call_frame(parent);
  rex::ppc::stack_guard guard(call_frame.ctx);
  std::array<std::uint8_t, 0x70> scratch{};
  (void)rex::ppc::stack_push(call_frame.ctx, base, scratch.data(),
                             scratch.size());
  rex::ppc::ImportFunction<std::uint32_t(std::uint32_t, std::uint32_t)>
      predicate{__imp__sub_821C6840};
  const auto result = predicate(call_frame, base, 0u, 0u);
  return result != 0;
}

std::optional<bool>
CallLinkedGuestRumble(void *, std::optional<bool> desired,
                      const guest::GuestExecutionFrame &execution_frame) {
  if (!execution_frame.Complete())
    return std::nullopt;

  constexpr std::uint32_t kManagerSlot = 0x8276F3DCu;
  constexpr std::uint32_t kRumbleOffset = 68u;
  std::uint32_t encoded_manager = 0;
  if (!ReadCheckedGuestRange(nullptr, kManagerSlot, &encoded_manager,
                             sizeof(encoded_manager)))
    return std::nullopt;
  const auto manager = std::byteswap(encoded_manager);
  if (manager == 0 ||
      manager > std::numeric_limits<std::uint32_t>::max() - kRumbleOffset)
    return std::nullopt;

  const auto read_rumble = [manager]() -> std::optional<bool> {
    std::uint8_t value = 0;
    if (!ReadCheckedGuestRange(nullptr, manager + kRumbleOffset, &value,
                               sizeof(value)) ||
        value > 1u)
      return std::nullopt;
    return value != 0;
  };
  const auto observed = read_rumble();
  if (!observed || !desired)
    return observed;

  try {
    auto &parent =
        *static_cast<PPCContext *>(execution_frame.parent_context);
    auto *const base =
        reinterpret_cast<std::uint8_t *>(execution_frame.guest_base);
    rex::CallFrame call_frame(parent);
    rex::ppc::stack_guard guard(call_frame.ctx);
    std::array<std::uint8_t, 0x70> scratch{};
    (void)rex::ppc::stack_push(call_frame.ctx, base, scratch.data(),
                               scratch.size());
    rex::ppc::ImportFunction<void(std::uint32_t, std::uint32_t,
                                  std::uint32_t)>
        set_rumble{__imp__sub_8217C0D0};
    set_rumble(call_frame, base, manager, 0u, *desired ? 1u : 0u);
  } catch (...) {
    return std::nullopt;
  }
  return read_rumble();
}

std::optional<float>
CallLinkedHostOutputGain(void *, std::optional<float> desired,
                         const guest::GuestExecutionFrame &execution_frame) {
  if (!execution_frame.Complete())
    return std::nullopt;
  const auto valid = [](float value) {
    return std::isfinite(value) && value >= 0.0f && value <= 1.0f;
  };
  const float before = rex::audio::GetOutputGain();
  if (!valid(before))
    return std::nullopt;
  if (!desired)
    return before;
  if (!valid(*desired))
    return std::nullopt;
  rex::audio::SetOutputGain(*desired);
  const float observed = rex::audio::GetOutputGain();
  return valid(observed) ? std::optional<float>{observed} : std::nullopt;
}

std::optional<bool>
CallLinkedGuestSubtitles(void *, GuestSubtitlesRequest request,
                         const guest::GuestExecutionFrame &execution_frame) {
  const bool known_kind = request.kind == SubtitlesCallKind::Read ||
      request.kind == SubtitlesCallKind::UserWrite ||
      request.kind == SubtitlesCallKind::RollbackExactBaseline;
  if (!known_kind || !execution_frame.Complete() ||
      (request.kind == SubtitlesCallKind::Read &&
       (request.desired || request.exact_baseline)) ||
      (request.kind == SubtitlesCallKind::UserWrite &&
       (!request.desired || request.exact_baseline)) ||
      (request.kind == SubtitlesCallKind::RollbackExactBaseline &&
       (!request.desired || !request.exact_baseline ||
        request.desired != request.exact_baseline)))
    return std::nullopt;

  constexpr std::uint32_t kRootSlot = 0x82731994u;
  constexpr std::uint32_t kFlag = 462u;
  const auto read_pointer = [](std::uint32_t address)
      -> std::optional<std::uint32_t> {
    std::uint32_t encoded = 0;
    if (!ReadCheckedGuestRange(nullptr, address, &encoded, sizeof(encoded)))
      return std::nullopt;
    const auto pointer = std::byteswap(encoded);
    return pointer != 0 && (pointer & 3u) == 0
        ? std::optional<std::uint32_t>{pointer} : std::nullopt;
  };
  const auto root = read_pointer(kRootSlot);
  if (!root || *root > std::numeric_limits<std::uint32_t>::max() - 0x20u)
    return std::nullopt;
  const auto nested = read_pointer(*root + 0x20u);
  if (!nested || *nested > std::numeric_limits<std::uint32_t>::max() - 4u)
    return std::nullopt;
  const auto owner = read_pointer(*nested + 4u);
  if (!owner || *owner > std::numeric_limits<std::uint32_t>::max() - 8u)
    return std::nullopt;
  const auto bits = read_pointer(*owner + 8u);
  if (!bits || *bits > std::numeric_limits<std::uint32_t>::max() - 56u)
    return std::nullopt;
  std::uint32_t word = 0;
  if (!ReadCheckedGuestRange(nullptr, *bits + 56u, &word, sizeof(word)))
    return std::nullopt;

  try {
    auto &parent = *static_cast<PPCContext *>(execution_frame.parent_context);
    auto *const base =
        reinterpret_cast<std::uint8_t *>(execution_frame.guest_base);
    rex::CallFrame call_frame(parent);
    rex::ppc::stack_guard guard(call_frame.ctx);
    std::array<std::uint8_t, 0x70> scratch{};
    (void)rex::ppc::stack_push(call_frame.ctx, base, scratch.data(),
                               scratch.size());
    if (request.kind != SubtitlesCallKind::RollbackExactBaseline) {
      rex::ppc::ImportFunction<std::uint32_t(std::uint32_t, std::uint32_t)>
          in_net_game{__imp__sub_822A2B28};
      if (in_net_game(call_frame, base, 0u, 0u) != 0)
        return std::nullopt;
    }
    rex::ppc::ImportFunction<std::uint32_t(std::uint32_t, std::uint32_t)>
        get_flag{__imp__sub_822CD808};
    const auto read_logical = [&]() {
      return get_flag(call_frame, base, *owner, kFlag) == 0;
    };
    const bool before = read_logical();
    if (request.kind == SubtitlesCallKind::Read)
      return before;
    rex::ppc::ImportFunction<void(std::uint32_t, std::uint32_t)> set_flag{
        *request.desired ? __imp__sub_822CD860 : __imp__sub_822CD838};
    set_flag(call_frame, base, *owner, kFlag);
    const bool after = read_logical();
    return after == *request.desired ? std::optional<bool>{after}
                                     : std::nullopt;
  } catch (...) {
    return std::nullopt;
  }
}

std::optional<bool>
CallLinkedGuestTrickString(void *, GuestTrickStringRequest request,
                           const guest::GuestExecutionFrame &execution_frame) {
  if (!IsValidTrickStringRequest(request) || !execution_frame.Complete())
    return std::nullopt;

  constexpr std::uint32_t kRootSlot = 0x82731994u;
  constexpr std::uint32_t kFlag = 417u;
  const auto read_pointer = [](std::uint32_t address)
      -> std::optional<std::uint32_t> {
    std::uint32_t encoded = 0;
    if (!ReadCheckedGuestRange(nullptr, address, &encoded, sizeof(encoded)))
      return std::nullopt;
    const auto pointer = std::byteswap(encoded);
    return pointer != 0 && (pointer & 3u) == 0
        ? std::optional<std::uint32_t>{pointer} : std::nullopt;
  };
  const auto root = read_pointer(kRootSlot);
  if (!root || *root > std::numeric_limits<std::uint32_t>::max() - 0x20u)
    return std::nullopt;
  const auto nested = read_pointer(*root + 0x20u);
  if (!nested || *nested > std::numeric_limits<std::uint32_t>::max() - 4u)
    return std::nullopt;
  const auto owner = read_pointer(*nested + 4u);
  if (!owner || *owner > std::numeric_limits<std::uint32_t>::max() - 8u)
    return std::nullopt;
  const auto bits = read_pointer(*owner + 8u);
  if (!bits || *bits > std::numeric_limits<std::uint32_t>::max() - 52u)
    return std::nullopt;
  std::uint32_t word = 0;
  if (!ReadCheckedGuestRange(nullptr, *bits + 52u, &word, sizeof(word)))
    return std::nullopt;

  try {
    auto &parent = *static_cast<PPCContext *>(execution_frame.parent_context);
    auto *const base =
        reinterpret_cast<std::uint8_t *>(execution_frame.guest_base);
    rex::CallFrame call_frame(parent);
    rex::ppc::stack_guard guard(call_frame.ctx);
    std::array<std::uint8_t, 0x70> scratch{};
    (void)rex::ppc::stack_push(call_frame.ctx, base, scratch.data(),
                               scratch.size());
    rex::ppc::ImportFunction<std::uint32_t(std::uint32_t, std::uint32_t)>
        get_flag{__imp__sub_822CD808};
    const auto read_logical = [&]() {
      return get_flag(call_frame, base, *owner, kFlag) == 0;
    };
    const bool before = read_logical();
    if (request.kind == TrickStringCallKind::Read)
      return before;
    rex::ppc::ImportFunction<void(std::uint32_t, std::uint32_t)> set_flag{
        *request.desired ? __imp__sub_822CD860 : __imp__sub_822CD838};
    set_flag(call_frame, base, *owner, kFlag);
    const bool after = read_logical();
    return after == *request.desired ? std::optional<bool>{after}
                                     : std::nullopt;
  } catch (...) {
    return std::nullopt;
  }
}

GuestBrightnessResult
CallLinkedGuestBrightness(void *, GuestBrightnessRequest request,
                          const guest::GuestExecutionFrame &execution_frame) {
  if (!IsValidBrightnessRequest(request) || !execution_frame.Complete())
    return {};

  constexpr std::uint32_t kSymbolTableSlot = 0x8274A4B4u;
  constexpr std::uint32_t kBrightnessKey = 0x96FE2558u;
  constexpr std::uint8_t kIntegerType = 1u;
  constexpr std::uint32_t kMenuAdjustBrightness = 0xB8285B17u;
  constexpr std::uint32_t kRollbackBrightnessStep = 0xCA83D444u;
  constexpr std::uint32_t kLeft = 0x85981897u;
  constexpr std::uint32_t kRight = 0x4B358AEBu;
  const auto read_u32 = [](std::uint32_t address)
      -> std::optional<std::uint32_t> {
    std::uint32_t encoded = 0;
    if ((address & 3u) != 0u ||
        !ReadCheckedGuestRange(nullptr, address, &encoded, sizeof(encoded)))
      return std::nullopt;
    return std::byteswap(encoded);
  };
  const auto read_brightness = [&]() -> std::optional<int> {
    const auto table = read_u32(kSymbolTableSlot);
    if (!table || *table == 0 || (*table & 3u) != 0u)
      return std::nullopt;
    std::uint32_t wanted = kBrightnessKey;
    for (std::size_t aliases = 0; aliases < 8; ++aliases) {
      const auto first = read_u32(*table + ((wanted << 2) & 0x1FFFCu));
      if (!first)
        return std::nullopt;
      std::uint32_t node = *first;
      for (std::size_t links = 0; node != 0 && links < 4096; ++links) {
        if ((node & 3u) != 0u ||
            node > std::numeric_limits<std::uint32_t>::max() - 16u)
          return std::nullopt;
        const auto checksum = read_u32(node + 4u);
        if (!checksum)
          return std::nullopt;
        if (*checksum == wanted) {
          std::uint8_t type = 0;
          if (!ReadCheckedGuestRange(nullptr, node + 2u, &type,
                                     sizeof(type)))
            return std::nullopt;
          const auto value = read_u32(node + 12u);
          if (!value)
            return std::nullopt;
          if (type == kIntegerType && *value <= 10u)
            return static_cast<int>(*value);
          if (type != thp8_seed_guest::kQbKeySymbolType)
            return std::nullopt;
          wanted = *value;
          break;
        }
        const auto next = read_u32(node + 16u);
        if (!next)
          return std::nullopt;
        node = *next;
      }
      if (node == 0)
        return std::nullopt;
    }
    return std::nullopt;
  };

  const auto before = read_brightness();
  if (!before)
    return {};
  if (request.kind == BrightnessCallKind::Read)
    return {BrightnessCallStatus::Verified, before};
  const int desired = *request.desired;
  if (*before == desired)
    return {BrightnessCallStatus::Verified, before};

  try {
    auto &parent = *static_cast<PPCContext *>(execution_frame.parent_context);
    auto *const base =
        reinterpret_cast<std::uint8_t *>(execution_frame.guest_base);
    rex::CallFrame call_frame(parent);
    rex::ppc::stack_guard outer_guard(call_frame.ctx);
    rex::ppc::ImportFunction<void(std::uint32_t)> construct{
        __imp__sub_82211B90};
    rex::ppc::ImportFunction<void(std::uint32_t)> destroy{
        __imp__sub_82213B18};
    rex::ppc::ImportFunction<void(std::uint32_t, std::uint32_t,
                                  std::uint32_t)>
        add_checksum{__imp__sub_82214A50};
    rex::ppc::ImportFunction<void(std::uint32_t, std::uint32_t,
                                  std::uint32_t, std::uint32_t,
                                  std::uint32_t, std::uint32_t)>
        run_script{__imp__sub_822109A0};
    const auto invoke = [&](auto &function, auto... args) {
      rex::ppc::stack_guard invocation_guard(call_frame.ctx);
      std::array<std::uint8_t, 0x70> scratch{};
      (void)rex::ppc::stack_push(call_frame.ctx, base, scratch.data(),
                                 scratch.size());
      function(call_frame, base, args...);
    };
    struct DriveResult {
      bool reached = false;
      std::optional<int> observed;
    };
    const auto drive = [&](int start, int target,
                           std::uint32_t script) -> DriveResult {
      std::array<std::uint8_t, 16> object_bytes{};
      const auto object = rex::ppc::stack_push(call_frame.ctx, base,
                                                object_bytes.data(),
                                                object_bytes.size());
      bool constructed = false;
      bool destruction_attempted = false;
      int observed = start;
      try {
        invoke(construct, object);
        constructed = true;
        const auto direction = target < start ? kLeft : kRight;
        invoke(add_checksum, object, 0u, direction);
        for (std::size_t step = 0; step < 10 && observed != target; ++step) {
          invoke(run_script, script, object, 0u, 0u, 0u, 0u);
          const auto reread = read_brightness();
          if (!reread ||
              (direction == kLeft && *reread != observed - 1) ||
              (direction == kRight && *reread != observed + 1))
            throw std::runtime_error("brightness callback readback mismatch");
          observed = *reread;
        }
        destruction_attempted = true;
        invoke(destroy, object);
        return {observed == target, observed};
      } catch (...) {
        if (constructed && !destruction_attempted) {
          destruction_attempted = true;
          try {
            invoke(destroy, object);
          } catch (...) {
          }
        }
        return {false, read_brightness()};
      }
    };
    const auto mutation_script =
        request.kind == BrightnessCallKind::UserWrite
            ? kMenuAdjustBrightness
            : kRollbackBrightnessStep;
    const auto changed = drive(*before, desired, mutation_script);
    if (changed.reached)
      return {BrightnessCallStatus::Verified, changed.observed};
    if (changed.observed && *changed.observed == *before)
      return {BrightnessCallStatus::Unavailable, changed.observed};
    if (changed.observed) {
      const auto restored =
          drive(*changed.observed, *before, kRollbackBrightnessStep);
      if (restored.reached)
        return {BrightnessCallStatus::Unavailable, restored.observed};
      return {BrightnessCallStatus::MutationRestoreRequired,
              restored.observed ? restored.observed : changed.observed};
    }
    return {BrightnessCallStatus::MutationRestoreRequired, std::nullopt};
  } catch (...) {
    return {};
  }
}

std::optional<thp8_seed_guest::Receipt>
CallLinkedRecompUiSeed(void *, thp8_seed_guest::PackageId package,
                       const guest::GuestExecutionFrame &execution_frame) {
  if ((package != thp8_seed_guest::PackageId::RecompUiSeed &&
       package != thp8_seed_guest::PackageId::RecompUiSeedLoadOnly &&
       package !=
           thp8_seed_guest::PackageId::RecompUiSeedRegisterLoaded &&
       package !=
           thp8_seed_guest::PackageId::RecompUiSeedActivateRegistered) ||
      !execution_frame.Complete())
    return std::nullopt;
  try {
    auto &parent =
        *static_cast<PPCContext *>(execution_frame.parent_context);
    auto *const base =
        reinterpret_cast<std::uint8_t *>(execution_frame.guest_base);
    SeedGuestCallContext call(parent, base);
    const thp8_seed_guest::Ops ops{
        &call, &SeedPushZeroed, &SeedPushString, &SeedInvoke,
        &SeedInvokeLoadPak, &SeedInvokeLoadQb, &SeedRead, &SeedRestoreStack};
    return thp8_seed_guest::Execute(package, ops);
  } catch (...) {
    return std::nullopt;
  }
}

bool CallLinkedGuestScript(
    void *, std::uint32_t script,
    const guest::GuestExecutionFrame &execution_frame) {
  if (!execution_frame.Complete())
    return false;
  try {
    auto &parent =
        *static_cast<PPCContext *>(execution_frame.parent_context);
    auto *const base =
        reinterpret_cast<std::uint8_t *>(execution_frame.guest_base);
    rex::CallFrame call_frame(parent);
    rex::ppc::stack_guard guard(call_frame.ctx);
    std::array<std::uint8_t, 0x70> scratch{};
    (void)rex::ppc::stack_push(call_frame.ctx, base, scratch.data(),
                               scratch.size());
    rex::ppc::ImportFunction<void(std::uint32_t, std::uint32_t,
                                  std::uint32_t, std::uint32_t,
                                  std::uint32_t, std::uint32_t)>
        run_script{__imp__sub_822109A0};
    run_script(call_frame, base, script, 0u, 0u, 0u, 0u, 0u);
    return true;
  } catch (...) {
    return false;
  }
}

bool CallLinkedGuestOutputText(
    void*, std::string_view label,
    const guest::GuestExecutionFrame& execution_frame) {
  if (!execution_frame.Complete() || label.empty() || label.size() > 64)
    return false;
  for (const unsigned char character : label)
    if (character < 0x20 || character > 0x7e)
      return false;
  try {
    auto& parent = *static_cast<PPCContext*>(execution_frame.parent_context);
    auto* const base =
        reinterpret_cast<std::uint8_t*>(execution_frame.guest_base);
    rex::CallFrame call_frame(parent);
    rex::ppc::stack_guard outer_guard(call_frame.ctx);
    std::array<char, 65> text{};
    std::memcpy(text.data(), label.data(), label.size());
    const auto text_address =
        rex::ppc::stack_push_string(call_frame.ctx, base, text.data());
    std::array<std::uint8_t, 16> object_bytes{};
    const auto object = rex::ppc::stack_push(
        call_frame.ctx, base, object_bytes.data(), object_bytes.size());
    if (!text_address || !object)
      return false;
    rex::ppc::ImportFunction<void(std::uint32_t)> construct{
        __imp__sub_82211B90};
    rex::ppc::ImportFunction<void(std::uint32_t)> destroy{
        __imp__sub_82213B18};
    rex::ppc::ImportFunction<void(std::uint32_t, std::uint32_t,
                                  std::uint32_t)>
        add_string{__imp__sub_82214768};
    rex::ppc::ImportFunction<void(std::uint32_t, std::uint32_t,
                                  std::uint32_t, std::uint32_t,
                                  std::uint32_t, std::uint32_t)>
        run_script{__imp__sub_822109A0};
    const auto invoke = [&](auto& function, auto... args) {
      rex::ppc::stack_guard invocation_guard(call_frame.ctx);
      std::array<std::uint8_t, 0x70> scratch{};
      (void)rex::ppc::stack_push(call_frame.ctx, base, scratch.data(),
                               scratch.size());
      function(call_frame, base, args...);
    };
    bool constructed = false;
    bool destruction_attempted = false;
    try {
      invoke(construct, object);
      constructed = true;
      // Fixed authored script and parameter, never a caller-selected command.
      invoke(add_string, object, 0xC844F1E2u, text_address);  // output_text
      invoke(run_script, 0x7A215660u, object, 0u, 0u, 0u, 0u);
      destruction_attempted = true;
      invoke(destroy, object);
      return true;
    } catch (...) {
      if (constructed && !destruction_attempted) {
        destruction_attempted = true;
        try {
          invoke(destroy, object);
        } catch (...) {
        }
      }
      return false;
    }
  } catch (...) {
    return false;
  }
}


std::optional<bool> ReadLinkedHostOutputFit() {
  const auto* const registered = rex::cvar::GetFlagInfo("present_letterbox");
  if (!registered)
    return std::nullopt;
  const auto registered_type = registered->type;
  if (registered_type != rex::cvar::FlagType::Boolean)
    return std::nullopt;
  return rex::cvar::Query<bool>("present_letterbox");
}

InstallStatus InstallLinkedTitleStateOverride(
    TitleStateHooks &hooks, bool install_diagnostic_dispatcher) {
  if (!install_diagnostic_dispatcher)
    return hooks.InstallLinkedOverride(&__imp__sub_823979A8, 0, nullptr);
  return hooks.InstallLinkedOverride(&__imp__sub_823979A8,
                                     kCollectorDestructorAddress,
                                     &LinkedCollectorDestructorDispatcherWrapper);
}

} // namespace thps8::hooks
