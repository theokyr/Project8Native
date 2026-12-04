// See thp8_fork_api.h.
#include "thp8_fork_api.h"

#include <atomic>
#include <memory>

#include <sys/syscall.h>
#include <unistd.h>

#include <rex/logging/log_category.h>
#include <rex/path_settings.h>
#include <rex/kernel/title_paths.h>

namespace rex {
namespace {
// One title per process (TitleApp launches it fresh each time); the facade is rebuilt on each bind.
std::atomic<Runtime*> g_instance{nullptr};
}  // namespace

Runtime* Runtime::instance() { return g_instance.load(std::memory_order_acquire); }

void Runtime::Bind(rex::kernel::TitleRuntime* title) {
  // The previous facade is leaked on purpose: guest and host threads may still hold its pointer while a
  // title unloads, and it is a few words.
  if (title == nullptr) {
    g_instance.store(nullptr, std::memory_order_release);
    return;
  }
  auto* facade = new Runtime();
  facade->title_ = title;
  facade->memory_ = rex::memory::AsForkMemory(&rex::kernel::GetAddressSpace(*title));
  facade->dispatcher_ = static_cast<rex::runtime::FunctionDispatcher*>(&rex::kernel::GetFunctionDispatcher(*title));
  facade->kernel_state_ = new rex::system::KernelState(*title);
  g_instance.store(facade, std::memory_order_release);
}

std::filesystem::path Runtime::user_data_root() const { return rex::GetPathSettings().user_root.Get(); }

std::filesystem::path Runtime::game_data_root() const { return title_->GetTitlePaths().game_root.Get(); }

}  // namespace rex

namespace rex::system {
KernelState* XThread::kernel_state() const {
  auto* runtime = rex::Runtime::instance();
  return runtime ? runtime->kernel_state() : nullptr;
}
}  // namespace rex::system

namespace rex::graphics {
void GraphicsSystem::SetInterruptCallback(std::uint32_t, std::uint32_t) {}
}  // namespace rex::graphics

namespace rex::thread {
std::uint32_t current_thread_system_id() { return static_cast<std::uint32_t>(::syscall(SYS_gettid)); }

std::uint32_t current_thread_id() {
  if (rex::kernel::KernelThread::IsInThread()) {
    if (auto* thread = rex::kernel::KernelThread::GetCallingThread(); thread != nullptr) {
      return thread->GetHandle();
    }
  }
  return current_thread_system_id();
}
}  // namespace rex::thread

namespace rex::kernel::xboxkrnl {
namespace {
std::uint32_t GuestAddressOf(const void* host) {
  auto* runtime = rex::Runtime::instance();
  if (runtime == nullptr || runtime->memory() == nullptr) return 0;
  return runtime->memory()->HostToGuestVirtual(host);
}
}  // namespace

std::uint32_t xeKeSetEvent(rex::kernel::X_KEVENT* event, std::uint32_t increment, std::uint32_t wait) {
  const std::uint32_t address = GuestAddressOf(event);
  return address ? KeSetEvent(address, increment, wait) : 0;
}

std::uint32_t xeKeWaitForSingleObject(void* object, std::uint32_t wait_reason, std::uint32_t processor_mode,
                                      std::uint32_t alertable, std::uint64_t* timeout) {
  const std::uint32_t address = GuestAddressOf(object);
  return address ? KeWaitForSingleObject(address, wait_reason, processor_mode, alertable, timeout)
                 : X_STATUS_ABANDONED_WAIT_0;
}
}  // namespace rex::kernel::xboxkrnl
