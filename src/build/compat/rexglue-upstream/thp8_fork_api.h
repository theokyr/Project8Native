// The fork SDK's runtime-facing names (rex::Runtime, rex::memory::Memory, rex::runtime::ThreadState,
// rex::system::XThread, rex::thread::current_thread_id, xeKeSetEvent, ...) on the upstream SDK.
//
// Only the upstream generation sees this directory (CMakeLists.txt, THPS_P8_SDK_GENERATION). Each fork header
// the game includes (rex/runtime.h, rex/system/xthread.h, ...) is a one-line forward to this file, so the
// game's sources keep their includes and their call sites. Where the upstream shape differs too much to forward
// (the app class, input drivers, the DPC delivery thread, MMIO), the game source has an upstream branch under
// THPS_P8_SDK_UPSTREAM instead (merge doc 7.6.2).
//
// The mapping (fork -> upstream):
//   rex::memory::Memory                    -> rex::kernel::GuestAddressSpace (same method names)
//   rex::Runtime::instance()               -> a facade over the process TitleRuntime (Runtime below)
//   runtime->memory()/function_dispatcher()-> rex::kernel::GetAddressSpace / GetFunctionDispatcher
//   runtime->kernel_state()->TerminateTitle-> TitleRuntime::GetTitleExit().TerminateTitle()
//   runtime->graphics_system()             -> always null: the product loads no graphics driver, and the
//                                             emulated-GPU probe paths it fed are not ported (7.x triage)
//   rex::runtime::ThreadState              -> rex::kernel::ThreadState (+ the fork's accessor names)
//   rex::system::XThread                   -> rex::kernel::KernelThread (+ the fork's accessor names)
//   rex::thread::current_thread_id()       -> the calling guest thread's handle, else the host thread id (the fork
//                                             set it to the guest handle on guest threads too)
//   xeKeSetEvent / xeKeWaitForSingleObject -> rex::kernel::xboxkrnl::KeSetEvent / KeWaitForSingleObject by guest
//                                             address (the object table creates the native object on first use)
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

#include <rex/kernel/function_dispatcher.h>
#include <rex/kernel/heap.h>
#include <rex/kernel/object/object_table.h>
#include <rex/kernel/thread_registry.h>
#include <rex/kernel/object/event_object.h>
#include <rex/kernel/object/kernel_thread.h>
#include <rex/kernel/runtime_access.h>
#include <rex/kernel/thread_state.h>
#include <rex/kernel/title_exit.h>
#include <rex/kernel/title_runtime.h>
#include <rex/kernel/types/status.h>
#include <rex/kernel/xboxkrnl.h>
#include <rex/memory.h>
#include <rex/memory/virtual_memory.h>
#include <rex/types.h>

namespace rex::memory {
// A class rather than an alias because game headers forward-declare `class Memory`. Never constructed: the
// accessors below view the runtime's GuestAddressSpace through it, which adds no data.
class Memory : public rex::kernel::GuestAddressSpace {
 public:
  Memory() = delete;
};
inline Memory* AsForkMemory(rex::kernel::GuestAddressSpace* space) { return static_cast<Memory*>(space); }
}  // namespace rex::memory

namespace rex::runtime {

using rex::kernel::FunctionExchangeResult;

// A class for the same reason as Memory (game headers forward-declare it); views the runtime's dispatcher.
class FunctionDispatcher : public rex::kernel::FunctionDispatcher {
 public:
  FunctionDispatcher() = delete;
};

// The fork's accessor names over the upstream thread state. Never constructed: Get() views the bound
// rex::kernel::ThreadState through this type, which adds no data and no virtual functions.
class ThreadState : public rex::kernel::ThreadState {
 public:
  ThreadState() = delete;
  static ThreadState* Get() { return static_cast<ThreadState*>(rex::kernel::ThreadState::Get()); }
  rex::memory::Memory* memory() const { return rex::memory::AsForkMemory(GetAddressSpace()); }
  ::PPCContext* context() const { return GetContext(); }
  std::uint32_t thread_id() const { return GetThreadID(); }
};

}  // namespace rex::runtime

namespace rex::system {

class KernelState;
using X_KEVENT = rex::kernel::X_KEVENT;

// The fork's XThread names over rex::kernel::KernelThread. Never constructed (the DPC delivery thread is a
// KernelThread with a host function on this SDK, interrupt_dpc.h); GetCurrentThread() views the calling thread
// through this type, which adds no data.
class XThread : public rex::kernel::KernelThread {
 public:
  XThread() = delete;
  static bool IsInThread() { return rex::kernel::KernelThread::IsInThread(); }
  static XThread* GetCurrentThread() {
    return static_cast<XThread*>(rex::kernel::KernelThread::GetCallingThread());
  }
  // The fork's CheckTitleTermination: leave through the thread's stop unwind when the title is stopping.
  static void CheckTitleTermination() { rex::kernel::KernelThread::CheckStop(); }
  bool is_guest_thread() const { return IsGuestThread(); }
  bool main_thread() const { return IsMainThread(); }
  bool is_running() const { return IsRunning(); }
  std::uint32_t thread_id() const { return GetThreadID(); }
  std::uint32_t handle() const { return GetHandle(); }
  rex::runtime::ThreadState* thread_state() {
    return static_cast<rex::runtime::ThreadState*>(GetThreadState());
  }
  rex::memory::Memory* memory() const { return rex::memory::AsForkMemory(GetAddressSpace()); }
  KernelState* kernel_state() const;
};

// The fork's KernelState, reduced to what the game calls on it.
class KernelState {
 public:
  explicit KernelState(rex::kernel::TitleRuntime& title) : title_(title) {}
  // The fork's KernelState::TerminateTitle: stop every guest thread and end the title.
  void TerminateTitle() { title_.GetTitleExit().TerminateTitle(); }
  // The fork's is_terminating_title, asked from the calling guest thread (its only caller, the safe point): whether
  // that thread must leave (title terminating, or the thread asked to stop) - upstream's KernelThread::IsStopPending.
  bool is_terminating_title() const { return rex::kernel::KernelThread::IsStopPending(); }
  rex::kernel::TitleRuntime& title() const { return title_; }

 private:
  rex::kernel::TitleRuntime& title_;
};

}  // namespace rex::system

namespace rex::graphics {
// The fork's GraphicsSystem as the game's call sites name it. The product loads no graphics driver, so
// Runtime::graphics_system() is always null and no instance exists; the declarations keep the guarded call
// sites compiling.
class GraphicsSystem {
 public:
  GraphicsSystem() = delete;
  void SetInterruptCallback(std::uint32_t callback, std::uint32_t user_data);
};
}  // namespace rex::graphics

namespace rex {

// The fork's rex::Runtime, as a facade over the process TitleRuntime. instance() is null until the app binds the
// launched title (ThpsP8App::OnTitleLaunch) and after it unbinds it.
class Runtime {
 public:
  static Runtime* instance();
  // Binds the facade to the loaded title (the app, in OnTitleLaunch) or unbinds it (nullptr).
  static void Bind(rex::kernel::TitleRuntime* title);

  rex::kernel::TitleRuntime& title() const { return *title_; }
  rex::memory::Memory* memory() const { return memory_; }
  rex::runtime::FunctionDispatcher* function_dispatcher() const { return dispatcher_; }
  rex::system::KernelState* kernel_state() const { return kernel_state_; }
  rex::graphics::GraphicsSystem* graphics_system() const { return nullptr; }
  std::uint8_t* virtual_membase() const { return memory_ ? memory_->GetVirtualMembase() : nullptr; }
  std::filesystem::path user_data_root() const;
  std::filesystem::path game_data_root() const;

 private:
  Runtime() = default;
  rex::kernel::TitleRuntime* title_ = nullptr;
  rex::memory::Memory* memory_ = nullptr;
  rex::runtime::FunctionDispatcher* dispatcher_ = nullptr;
  rex::system::KernelState* kernel_state_ = nullptr;
};

}  // namespace rex

namespace rex::thread {
// The fork's current_thread_id(): the guest thread handle on a guest thread (the fork set it there), else the
// host thread's system id. Only compared for equality and printed.
std::uint32_t current_thread_id();
std::uint32_t current_thread_system_id();
}  // namespace rex::thread

namespace rex::kernel::xboxkrnl {
// The fork's host-pointer forms; upstream takes the guest address.
std::uint32_t xeKeSetEvent(rex::kernel::X_KEVENT* event, std::uint32_t increment, std::uint32_t wait);
std::uint32_t xeKeWaitForSingleObject(void* object, std::uint32_t wait_reason, std::uint32_t processor_mode,
                                      std::uint32_t alertable, std::uint64_t* timeout);
}  // namespace rex::kernel::xboxkrnl
