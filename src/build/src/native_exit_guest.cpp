// The guest half of the native exit (native_exit.h).
//
// Guest functions used, all called exactly as the title's own callers do:
//   sub_82209720(name, buffer, 0)   the QB parser LoadQB reaches after reading a file (sub_82207260); it relocates the
//                                   buffer's records in place and links them into the global symbol table, so the
//                                   buffer must outlive the process: it is a system-heap block that is never freed.
//   sub_822109A0(script, 0, ...)    RunScript, the synchronous runner the UI states' create scripts come through
//                                   (called through __imp__ so the bridge's own override does not see the nested call).
// The symbol table read is the seed loader's (thp8_seed_guest_load.cpp): table pointer 0x8274A4B4, bucket key & 0x7FFF,
// entry +2 type, +4 key, +16 next.
#include "native_exit_guest.h"

#include "native_exit.h"
#include "native_exit_qb.h"

#include <rex/memory.h>
#include <rex/ppc.h>
#include <rex/ppc/stack.h>
#include <rex/system/thread_state.h>

#include <array>
#include <cstring>
#include <limits>

REX_EXTERN(__imp__sub_822109A0);
REX_EXTERN(__imp__sub_82209720);

namespace thps::native_exit {
namespace {

constexpr std::uint32_t kGlobalSymbolTablePointer = 0x8274A4B4u;
constexpr std::uint32_t kMaxChain = 4096;

struct Frame {
  PPCContext* context;
  std::uint8_t* base;
};

rex::memory::Memory* GuestMemory() noexcept {
  auto* thread = rex::runtime::ThreadState::Get();
  return thread != nullptr ? thread->memory() : nullptr;
}

bool ReadU32(std::uint32_t address, std::uint32_t& value) noexcept {
  auto* memory = GuestMemory();
  if (memory == nullptr || (address & 3u) != 0u || address > std::numeric_limits<std::uint32_t>::max() - 3u)
    return false;
  auto* heap = memory->LookupHeap(address);
  if (heap == nullptr || heap->QueryRangeAccess(address, address + 3u) == rex::memory::PageAccess::kNoAccess)
    return false;
  const auto* source = memory->TranslateVirtual<const std::uint8_t*>(address);
  if (source == nullptr) return false;
  value = (std::uint32_t{source[0]} << 24) | (std::uint32_t{source[1]} << 16) | (std::uint32_t{source[2]} << 8) |
          std::uint32_t{source[3]};
  return true;
}

SymbolLookup Lookup(void*, std::uint32_t key) {
  using State = SymbolLookup::State;
  std::uint32_t table = 0;
  if (!ReadU32(kGlobalSymbolTablePointer, table) || table == 0 || (table & 3u) != 0u) return {State::Unreadable};
  std::uint32_t node = 0;
  if (!ReadU32(table + ((key << 2) & 0x1FFFCu), node)) return {State::Unreadable};
  for (std::uint32_t steps = 0; node != 0; ++steps) {
    if (steps == kMaxChain || (node & 3u) != 0u || node > std::numeric_limits<std::uint32_t>::max() - 20u)
      return {State::Unreadable};
    std::uint32_t entry_key = 0, head = 0;
    if (!ReadU32(node + 4u, entry_key) || !ReadU32(node, head)) return {State::Unreadable};
    if (entry_key == key) return {State::Found, static_cast<std::uint8_t>((head >> 8) & 0xFFu), node};
    if (!ReadU32(node + 16u, node)) return {State::Unreadable};
  }
  return {State::Missing};
}

std::optional<std::uint32_t> Parse(void*, void* opaque) {
  auto& frame = *static_cast<Frame*>(opaque);
  auto* memory = GuestMemory();
  if (memory == nullptr) return std::nullopt;
  const auto size = static_cast<std::uint32_t>(kQb.size());
  const std::uint32_t buffer = memory->SystemHeapAlloc(size);
  if (buffer == 0) return std::nullopt;
  auto* host = memory->TranslateVirtual<std::uint8_t*>(buffer);
  if (host == nullptr) return std::nullopt;
  std::memcpy(host, kQb.data(), size);
  try {
    rex::CallFrame call(*frame.context);
    rex::ppc::stack_guard guard(call.ctx);
    std::array<std::uint8_t, 0x70> scratch{};
    (void)rex::ppc::stack_push(call.ctx, frame.base, scratch.data(), scratch.size());
    const std::uint32_t name = rex::ppc::stack_push_string(call.ctx, frame.base, kQbSourcePath);
    rex::ppc::ImportFunction<void(std::uint32_t, std::uint32_t, std::uint32_t)> parse{__imp__sub_82209720};
    parse(call, frame.base, name, buffer, 0u);
  } catch (...) {
    // The buffer stays allocated: the parse may have linked part of it into the table.
    return std::nullopt;
  }
  return buffer;
}

bool RunScript(void*, void* opaque, std::uint32_t script) {
  auto& frame = *static_cast<Frame*>(opaque);
  try {
    rex::CallFrame call(*frame.context);
    rex::ppc::stack_guard guard(call.ctx);
    std::array<std::uint8_t, 0x70> scratch{};
    (void)rex::ppc::stack_push(call.ctx, frame.base, scratch.data(), scratch.size());
    rex::ppc::ImportFunction<void(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t,
                                  std::uint32_t)>
        run{__imp__sub_822109A0};
    run(call, frame.base, script, 0u, 0u, 0u, 0u, 0u);
    return true;
  } catch (...) {
    return false;
  }
}

}  // namespace

void AfterRunScript(std::uint32_t script, PPCContext& context, std::uint8_t* base) noexcept {
  if (!IsWatchedScript(script) || base == nullptr) return;
  const auto retail_result = context;
  Frame frame{&context, base};
  GuestOps guest;
  guest.lookup = &Lookup;
  guest.parse = &Parse;
  guest.run_script = &RunScript;
  Instance().AfterScript(script, &frame, guest);
  // The authored calls may change every register; the generated caller sees retail's own result.
  context = retail_result;
}

void AfterMenuEvent(std::uint32_t event, std::uint32_t target) noexcept {
  Instance().AfterEvent(event, target);
}

}  // namespace thps::native_exit
