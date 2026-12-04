// The player's global operator new / delete on the upstream SDK: plain malloc / free, as on the fork.
//
// Upstream links rexglue_host_alloc_stub.cpp into every SDK library and into the executable (rexglue_configure_target ->
// rexglue_link_host_allocator). Its operator new calls rex::memory::detail::NewBlock in librexbase: a 16-byte header, a
// thread-local tag read and six relaxed atomic read-modify-writes on two process-wide counter blocks (live /
// total bytes and counts) plus two peak loads with a compare-exchange loop, four more RMWs in DeleteBlock. Every SDK library reaches
// operator new through its GOT (R_X86_64_GLOB_DAT, no -Bsymbolic), so the executable's definition is the one the whole
// process uses - the renderer, the presenter, the converter pool, the walk's native code, libstdc++ itself.
// Host microbenchmark (upstream-port-perf-2026-11-17.md): a new/delete pair 5.6 -> 18.7 ns on one thread, and 5.8 -> 519 ns
// a thread with 4 threads allocating at once (the counters' cache lines bounce between cores); the fork used glibc directly.
//
// recomp/build/CMakeLists.txt takes the stub out of thps_p8 and compiles this file instead (upstream generation only,
// THPS_P8_UPSTREAM_PLAIN_HOST_ALLOC, default ON). Safe because nothing pairs a block across the two allocators: every
// operator new and delete in the process resolve here, and HostAlloc / HostFree (the header-based raw API) have no caller
// outside librexbase's own host_alloc.cpp. What is lost: rex::memory::GetHostStats no longer counts operator new blocks
// (no caller in the SDK or the game) and the Debug-only block checks (Release builds skip them anyway).
//
// Kept out of compat/rexglue-upstream/*.cpp (the compat static library's glob): an archive member defining operator new
// would be pulled or not depending on link order; here it is a source of the executable itself.
#include <cstddef>
#include <cstdlib>
#include <new>

namespace {

[[gnu::always_inline]] inline void* Allocate(std::size_t size, std::size_t align, bool can_throw) {
  if (size == 0) size = 1;
  for (;;) {
    void* block = nullptr;
    if (align <= __STDCPP_DEFAULT_NEW_ALIGNMENT__) {
      block = std::malloc(size);
    } else if (::posix_memalign(&block, align, size) != 0) {
      block = nullptr;
    }
    if (block) return block;
    const std::new_handler handler = std::get_new_handler();
    if (!handler) {
      if (can_throw) throw std::bad_alloc();
      return nullptr;
    }
    if (can_throw) {
      handler();
    } else {
      try {
        handler();
      } catch (...) {
        return nullptr;
      }
    }
  }
}

}  // namespace

void* operator new(std::size_t size) { return Allocate(size, 0, true); }
void* operator new[](std::size_t size) { return Allocate(size, 0, true); }
void* operator new(std::size_t size, std::align_val_t align) { return Allocate(size, static_cast<std::size_t>(align), true); }
void* operator new[](std::size_t size, std::align_val_t align) { return Allocate(size, static_cast<std::size_t>(align), true); }
void* operator new(std::size_t size, const std::nothrow_t&) noexcept { return Allocate(size, 0, false); }
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept { return Allocate(size, 0, false); }
void* operator new(std::size_t size, std::align_val_t align, const std::nothrow_t&) noexcept {
  return Allocate(size, static_cast<std::size_t>(align), false);
}
void* operator new[](std::size_t size, std::align_val_t align, const std::nothrow_t&) noexcept {
  return Allocate(size, static_cast<std::size_t>(align), false);
}

void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete[](void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::align_val_t) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::align_val_t) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t, std::align_val_t) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::size_t, std::align_val_t) noexcept { std::free(ptr); }
void operator delete(void* ptr, const std::nothrow_t&) noexcept { std::free(ptr); }
void operator delete[](void* ptr, const std::nothrow_t&) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::align_val_t, const std::nothrow_t&) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::align_val_t, const std::nothrow_t&) noexcept { std::free(ptr); }
