#include "resource_retirement_trace.h"
#include "title_state_product_bridge.h"
#include "fixed_iteration_runtime.h"
#include "main_iteration_termination.h"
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

#include "frontend_readiness_witness_capture.h"
#include "thp8_seed_guest_load.h"
#include "native_exit.h"
#include "native_exit_guest.h"
#include "flight_recorder.h"
#if defined(THPS_NATIVE_REPLACEMENT)
#include "native_scene_draw.h"
#endif
#if defined(THPS_UI_GEOMETRY_DIAGNOSTICS)
#include "retail_ui_probe_log.h"
#endif

#include <rex/hook.h>
#include <rex/cvar.h>
#include <rex/audio/downmix.h>
#include <rex/memory.h>
#include <rex/ppc.h>

#include "job_arena.h"
REX_EXTERN(__imp__sub_8235CBC0);
#include <rex/ppc/stack.h>
#include <rex/system/kernel_state.h>
#include <rex/system/thread_state.h>
#include <rex/system/xthread.h>

#include <array>
#include <bit>
#if defined(__x86_64__)
#include <immintrin.h>
#endif
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>

REXCVAR_DEFINE_BOOL(guest_safe_point_fast, false, "Native",
                    "The job spins' termination safe point (every pass of sub_821E6928 and sub_823760D0) tests the two stop flags first "
                    "and returns when neither is set, instead of resolving the current thread each pass (a measurable share of the main thread's CPU "
                    "a heavy frame).");

REXCVAR_DEFINE_BOOL(guest_safe_point_pause, true, "Native",
                    "The job spins' termination safe point pauses the core (_mm_pause) each pass, so a spinning main thread or job wait gives its "
                    "SMT sibling (the presenter, a converter) the core's issue slots (the presenter's co-run cost is a "
                    "busy sibling).");

// C++ linkage matches the declaration emitted by [[entrypoint.midasm_hook]].
void ThpsP8JobDrainTerminationSafePoint() {
  static const bool pause = REXCVAR_GET(guest_safe_point_pause);
#if defined(__x86_64__)
  if (pause) _mm_pause();
#else
  if (pause) __builtin_arm_yield();
#endif
  // guest_safe_point_fast: the full check exits only when the process stop is requested or the title is terminating (and the thread is
  // a running guest thread), so with neither flag set it does nothing; the thread's kernel state is resolved once and both flags read.
  static const bool fast = REXCVAR_GET(guest_safe_point_fast);
  thread_local rex::system::KernelState* kernel = nullptr;
  if (fast) {
    if (kernel != nullptr && !thps8::main_iteration::process_stop.requested() && !kernel->is_terminating_title()) return;
    if (kernel == nullptr && rex::system::XThread::IsInThread())
      if (auto* const thread = rex::system::XThread::GetCurrentThread(); thread != nullptr && thread->is_guest_thread())
        kernel = thread->kernel_state();
  }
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
  thps::flight::Note(thps::flight::kJobRead, 0, job.u32, remaining.u32, manager.u32);
#if defined(THPS_NATIVE_REPLACEMENT)
  thps::native_scene_draw::TraceMark("job", job.u32, remaining.u32, manager.u32);
#endif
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

REX_EXTERN(__imp__sub_821FAC60);
REX_EXTERN(__imp__sub_8219DF60);
REX_EXTERN(__imp__sub_821C6840);
REX_EXTERN(__imp__sub_822109A0);
REX_EXTERN(__imp__sub_82228628);
REX_EXTERN(__imp__sub_82211B90);
REX_EXTERN(__imp__sub_82214768);
REX_EXTERN(__imp__sub_82214A50);
REX_EXTERN(__imp__sub_82213B18);
REX_EXTERN(__imp__sub_822A4628);
REX_EXTERN(__imp__sub_823979A8);
REX_EXTERN(__imp__sub_8239D940);
REX_EXTERN(__imp__sub_8239A1F0);
REX_EXTERN(__imp__sub_823990A0);
REX_EXTERN(__imp__sub_8217C0D0);
REX_EXTERN(__imp__sub_821AA2D8);
REX_EXTERN(__imp__sub_821AADF8);
REX_EXTERN(__imp__sub_822A2B28);
REX_EXTERN(__imp__sub_822CD808);
REX_EXTERN(__imp__sub_822CD838);
REX_EXTERN(__imp__sub_822CD860);

namespace {

std::uintptr_t CurrentGuestProducer() noexcept {
  if (!rex::system::XThread::IsInThread())
    return 0;
  auto* thread = rex::system::XThread::GetCurrentThread();
  return thread != nullptr && thread->is_guest_thread()
             ? reinterpret_cast<std::uintptr_t>(thread)
             : 0;
}

std::uint64_t CallOriginalFrontendWitness(void*, void* guest_context,
                                          std::uint8_t* base) {
  auto& context = *static_cast<PPCContext*>(guest_context);
  __imp__sub_8219DF60(context, base);
  return context.r3.u64;
}

void ObserveFrontendWitness(
    void* context, thps8::frontend_readiness::WitnessEvidence evidence,
    thps8::frontend_readiness::ProducerToken producer) noexcept {
  auto& lease = *static_cast<
      thps8::hooks::TitleStateHooks::FrontendWitnessProducerLease*>(context);
  thps8::hooks::TitleStateHooks::ObserveLinkedFrontendWitness(lease, evidence,
                                                              producer);
}

bool ReadCheckedGuestRange(void*, std::uint32_t address, void* destination,
                           std::size_t size) {
  auto* thread = rex::runtime::ThreadState::Get();
  if (thread == nullptr || thread->memory() == nullptr ||
      destination == nullptr || size == 0 ||
      size - 1 > std::numeric_limits<std::uint32_t>::max() - address) {
    return false;
  }
  auto* memory = thread->memory();
  const auto end = address + static_cast<std::uint32_t>(size - 1);
  auto* heap = memory->LookupHeap(address);
  if (heap == nullptr || heap->QueryRangeAccess(address, end) ==
                             rex::memory::PageAccess::kNoAccess) {
    return false;
  }
  const auto* source = memory->TranslateVirtual<const std::uint8_t*>(address);
  if (source == nullptr)
    return false;
  std::memcpy(destination, source, size);
  return true;
}

std::uint32_t AllocateSeedSystemHeap(void* opaque,
                                     std::uint32_t size) noexcept {
  auto* memory = static_cast<rex::memory::Memory*>(opaque);
  return memory != nullptr ? memory->SystemHeapAlloc(size) : 0;
}

void FreeSeedSystemHeap(void* opaque, std::uint32_t address) noexcept {
  auto* memory = static_cast<rex::memory::Memory*>(opaque);
  if (memory != nullptr)
    memory->SystemHeapFree(address);
}

thread_local bool g_authored_menu_run_script_active = false;

}  // namespace

extern "C" REX_FUNC(sub_8219DF60) {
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
  ctx.r3.u64 = result;
}

extern "C" REX_FUNC(sub_821FAC60) {
  const auto return_address = ctx.lr;
  const auto entry_owner = CurrentGuestProducer();
  __imp__sub_821FAC60(ctx, base);
  const auto retail_result = ctx;
  const auto return_owner = CurrentGuestProducer();
  thps8::hooks::TitleStateHooks::ExecuteLinkedPendingSeedAfterRetail(
      return_address, entry_owner, return_owner, ctx, base);
  ctx = retail_result;
}

extern "C" REX_FUNC(sub_8239D940) {
  const auto return_address = ctx.lr;
  __imp__sub_8239D940(ctx, base);
  const auto result = ctx.r3.u64;
  thps8::thp8_seed_guest::EscapeFailedOpenForActiveSeed(return_address,
                                                        result);
  ctx.r3.u64 = result;
}

extern "C" REX_FUNC(sub_823979A8) {
  const auto boundary_caller = ctx.lr;
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
  thps8::fixed_iteration::Boundary pacing(ctx.lr);
#endif
  __imp__sub_823979A8(ctx, base);
  // Benchmark determinism: force the just-published scaled frame delta before
  // the consumer chain reads it. Default-off; see deterministic_guest_delta.h.
  thps8::deterministic_delta::runtime::AfterTimingUpdater();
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

extern "C" REX_FUNC(sub_821AADF8) {
  thps8::hooks::TitleStateHooks::RunLinkedControllerPreferencesSerializer(
      &__imp__sub_821AADF8, ctx, base);
}

extern "C" REX_FUNC(sub_821AA2D8) {
  thps8::hooks::TitleStateHooks::
      RunLinkedAuthoritativeControllerPreferencesLoad(
          &__imp__sub_821AA2D8, ctx, base);
}

extern "C" REX_FUNC(sub_8239A1F0) {
  const auto return_address = ctx.lr;
  const auto size = ctx.r4.u32;
  __imp__sub_8239A1F0(ctx, base);
  auto* thread = rex::runtime::ThreadState::Get();
  auto* memory = thread != nullptr ? thread->memory() : nullptr;
  ctx.r3.u64 = thps8::thp8_seed_guest::TryAllocateFallbackForActiveSeed(
      return_address, ctx.r3.u32, size, memory, &AllocateSeedSystemHeap,
      &FreeSeedSystemHeap);
}

// Crash B: the title's engine free, which is also the free the collector sweep's deleting destructor `sub_8234ADE8` reaches. Two allocations in this build do not
// come from the engine pool, and each has to go back to the heap that served it, or the free reads a block header that is not there:
//   - a seed-package allocation, served from the guest system heap by TryAllocateFallbackForActiveSeed (above), and
//   - a render job, served from the same kind of system heap by `guest_native_job_arena` (native_runtime_core.cpp) at 0x300C2000 and a page at a time.
// The job case was crash B: obj=300C2000, block=300C1FF0, owner=0, the dispatch through the null owner faults at guest address 0. Routing by the arena the
// allocator recorded keeps the title's own free for every pool block and changes only the blocks this build took out of the pool.
extern "C" REX_FUNC(sub_823990A0) {
  const std::uint32_t object = ctx.r4.u32;
  if (thps8::thp8_seed_guest::ConsumeFallbackFree(object))
    return;
  if (object != 0u && thps::job_arena::Contains(object)) {
    auto *thread = rex::runtime::ThreadState::Get();
    auto *memory = thread != nullptr ? thread->memory() : nullptr;
    if (memory != nullptr) {
      static std::atomic<std::uint32_t> logged{0};
      if (logged.fetch_add(1, std::memory_order_relaxed) < 8u) {
        REXLOG_INFO("job arena: freed job={:08X} through the system heap it was allocated from (the engine pool header is not there - this was crash B)",
                    object);
      }
      memory->SystemHeapFree(object);
      return;
    }
  }
  __imp__sub_823990A0(ctx, base);
}

extern "C" REX_FUNC(sub_822109A0) {
  const auto key = ctx.r3.u32;
  const auto entry_owner = CurrentGuestProducer();
  const auto ui_tree_destroy_token =
      thps8::hooks::IsAuthoredSettingsStateDestroyScript(key)
          ? thps8::hooks::TitleStateHooks::
                CaptureLinkedUiTreeDestroyBeforeRetail(key, entry_owner)
          : std::nullopt;
  __imp__sub_822109A0(ctx, base);
  const auto retail_result = ctx;
  const auto return_owner = CurrentGuestProducer();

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
      thps8::hooks::TitleStateHooks::ObserveLinkedSettingsMenuScriptAfterRetail(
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
      thps8::hooks::TitleStateHooks::ObserveLinkedPauseOptionsCreateAfterRetail(
          entry_owner, return_owner, ctx, base);
    } else if (key == thps8::hooks::kPauseOptionsDestroyScript) {
      thps8::hooks::TitleStateHooks::ObserveLinkedPauseOptionsDestroyAfterRetail(
          entry_owner, return_owner, ctx, base);
    } else {
      thps8::hooks::TitleStateHooks::ObserveLinkedSettingsMenuScriptAfterRetail(
          key, entry_owner, return_owner, ctx, base, false,
          ui_tree_destroy_token);
    }
    ctx = retail_result;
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
  ctx = retail_result;
}

namespace thps8::hooks {
namespace {

struct SeedGuestCallContext {
  std::uint8_t* base;
  rex::CallFrame frame;
  std::optional<rex::ppc::stack_guard> guard;

  SeedGuestCallContext(PPCContext& parent, std::uint8_t* guest_base)
      : base(guest_base), frame(parent) {
    guard.emplace(frame.ctx);
  }
};

bool SeedPushZeroed(void* opaque, std::size_t size,
                    std::uint32_t* address) noexcept {
  if (!opaque || !address || size != 16)
    return false;
  auto& call = *static_cast<SeedGuestCallContext*>(opaque);
  try {
    std::array<std::uint8_t, 16> zero{};
    *address = rex::ppc::stack_push(call.frame.ctx, call.base, zero.data(),
                                    zero.size());
    return *address != 0;
  } catch (...) {
    return false;
  }
}

bool SeedPushString(void* opaque, std::string_view value,
                    std::uint32_t* address) noexcept {
  if (!opaque || !address ||
      (value != thp8_seed_guest::kPakBasename &&
       value != thp8_seed_guest::kRootQb &&
       value != thp8_seed_guest::kOptionsQb)) {
    return false;
  }
  auto& call = *static_cast<SeedGuestCallContext*>(opaque);
  try {
    *address =
        rex::ppc::stack_push_string(call.frame.ctx, call.base, value.data());
    return *address != 0;
  } catch (...) {
    return false;
  }
}

bool SeedInvoke(void* opaque, std::uint32_t address,
                std::span<const std::uint32_t> args) noexcept {
  if (!opaque)
    return false;
  auto& call = *static_cast<SeedGuestCallContext*>(opaque);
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

bool SeedInvokeLoadPak(void* opaque, std::span<const std::uint32_t> args,
                       bool* accepted) noexcept {
  if (!opaque || !accepted || args.size() != 2)
    return false;
  auto& call = *static_cast<SeedGuestCallContext*>(opaque);
  try {
    rex::ppc::stack_guard invocation_guard(call.frame.ctx);
    std::array<std::uint8_t, 0x70> invocation_frame{};
    (void)rex::ppc::stack_push(call.frame.ctx, call.base,
                               invocation_frame.data(),
                               invocation_frame.size());
    struct Invocation final {
      SeedGuestCallContext* call;
      std::uint32_t params;
      std::uint32_t script;
      std::uint32_t result = 0;
    } invocation{&call, args[0], args[1]};
    const auto local_frame = call.frame.ctx;
    const bool returned = thp8_seed_guest::InvokeScopedLoadPak(
        &invocation, +[](void* opaque) {
          auto& load = *static_cast<Invocation*>(opaque);
          rex::ppc::ImportFunction<std::uint32_t(std::uint32_t,
                                                 std::uint32_t)>
              fn{__imp__sub_821FAC60};
          load.result = fn(load.call->frame, load.call->base, load.params,
                           load.script);
        });
    if (!returned) {
      call.frame.ctx = local_frame;
      return false;
    }
    *accepted = invocation.result != 0;
    return true;
  } catch (...) {
    return false;
  }
}

bool SeedInvokeLoadQb(void* opaque,
                      std::span<const std::uint32_t> args) noexcept {
  if (!opaque || args.size() != 2)
    return false;
  auto& call = *static_cast<SeedGuestCallContext*>(opaque);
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

bool SeedRead(void*, std::uint32_t address, void* destination,
              std::size_t size) noexcept {
  return ReadCheckedGuestRange(nullptr, address, destination, size);
}

void SeedRestoreStack(void* opaque) noexcept {
  if (opaque)
    static_cast<SeedGuestCallContext*>(opaque)->guard.reset();
}

}  // namespace

std::optional<bool> CallLinkedGuestPredicate(
    void*, const guest::QueryPredicate& query,
    const guest::GuestExecutionFrame& execution_frame) {
  if (query.predicate != guest::Predicate::IsFrontend ||
      !execution_frame.Complete()) {
    return std::nullopt;
  }
  auto& parent = *static_cast<PPCContext*>(execution_frame.parent_context);
  auto* const base =
      reinterpret_cast<std::uint8_t*>(execution_frame.guest_base);
  rex::CallFrame call_frame(parent);
  rex::ppc::stack_guard guard(call_frame.ctx);
  std::array<std::uint8_t, 0x70> scratch{};
  (void)rex::ppc::stack_push(call_frame.ctx, base, scratch.data(),
                             scratch.size());
  rex::ppc::ImportFunction<std::uint32_t(std::uint32_t, std::uint32_t)>
      predicate{__imp__sub_821C6840};
  return predicate(call_frame, base, 0u, 0u) != 0;
}

std::optional<bool> CallLinkedGuestRumble(
    void*, std::optional<bool> desired,
    const guest::GuestExecutionFrame& execution_frame) {
  if (!execution_frame.Complete())
    return std::nullopt;

  constexpr std::uint32_t kManagerSlot = 0x8276F3DCu;
  constexpr std::uint32_t kRumbleOffset = 68u;
  std::uint32_t encoded_manager = 0;
  if (!ReadCheckedGuestRange(nullptr, kManagerSlot, &encoded_manager,
                             sizeof(encoded_manager))) {
    return std::nullopt;
  }
  const auto manager = std::byteswap(encoded_manager);
  if (manager == 0 ||
      manager > std::numeric_limits<std::uint32_t>::max() - kRumbleOffset) {
    return std::nullopt;
  }

  const auto read_rumble = [manager]() -> std::optional<bool> {
    std::uint8_t value = 0;
    if (!ReadCheckedGuestRange(nullptr, manager + kRumbleOffset, &value,
                               sizeof(value)) ||
        value > 1u) {
      return std::nullopt;
    }
    return value != 0;
  };
  const auto observed = read_rumble();
  if (!observed || !desired)
    return observed;

  try {
    auto& parent =
        *static_cast<PPCContext*>(execution_frame.parent_context);
    auto* const base =
        reinterpret_cast<std::uint8_t*>(execution_frame.guest_base);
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

std::optional<float> CallLinkedHostOutputGain(
    void*, std::optional<float> desired,
    const guest::GuestExecutionFrame& execution_frame) {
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

std::optional<bool> CallLinkedGuestSubtitles(
    void*, GuestSubtitlesRequest request,
    const guest::GuestExecutionFrame& execution_frame) {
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
    auto& parent = *static_cast<PPCContext*>(execution_frame.parent_context);
    auto* const base =
        reinterpret_cast<std::uint8_t*>(execution_frame.guest_base);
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

std::optional<bool> CallLinkedGuestTrickString(
    void*, GuestTrickStringRequest request,
    const guest::GuestExecutionFrame& execution_frame) {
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
    auto& parent = *static_cast<PPCContext*>(execution_frame.parent_context);
    auto* const base =
        reinterpret_cast<std::uint8_t*>(execution_frame.guest_base);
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

GuestBrightnessResult CallLinkedGuestBrightness(
    void*, GuestBrightnessRequest request,
    const guest::GuestExecutionFrame& execution_frame) {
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
    auto& parent = *static_cast<PPCContext*>(execution_frame.parent_context);
    auto* const base =
        reinterpret_cast<std::uint8_t*>(execution_frame.guest_base);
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
    const auto invoke = [&](auto& function, auto... args) {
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

std::optional<thp8_seed_guest::Receipt> CallLinkedRecompUiSeed(
    void*, thp8_seed_guest::PackageId package,
    const guest::GuestExecutionFrame& execution_frame) {
  if ((package != thp8_seed_guest::PackageId::RecompUiSeed &&
       package != thp8_seed_guest::PackageId::RecompUiSeedLoadOnly &&
       package != thp8_seed_guest::PackageId::RecompUiSeedRegisterLoaded &&
       package != thp8_seed_guest::PackageId::RecompUiSeedActivateRegistered) ||
      !execution_frame.Complete()) {
    return std::nullopt;
  }
  try {
    auto& parent =
        *static_cast<PPCContext*>(execution_frame.parent_context);
    auto* const base =
        reinterpret_cast<std::uint8_t*>(execution_frame.guest_base);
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
    void*, std::uint32_t script,
    const guest::GuestExecutionFrame& execution_frame) {
  if (!execution_frame.Complete())
    return false;
  try {
    auto& parent =
        *static_cast<PPCContext*>(execution_frame.parent_context);
    auto* const base =
        reinterpret_cast<std::uint8_t*>(execution_frame.guest_base);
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
    TitleStateHooks& hooks, bool install_diagnostic_dispatcher) {
  if (install_diagnostic_dispatcher)
    return InstallStatus::InvalidFunctionTable;
  return hooks.InstallLinkedOverride(&__imp__sub_823979A8, 0, nullptr);
}

}  // namespace thps8::hooks
