#pragma once

#if defined(THPS_RESOURCE_RETIREMENT_DIAGNOSTICS)
#include "resource_retirement_trace.h"
#include "resource_job_region_scan.h"
#include <cstring>
#include <rex/hook.h>
#include <rex/cvar.h>
#include <rex/system/thread_state.h>
#include <rex/types.h>

REXCVAR_DEFINE_BOOL(guest_resource_retirement_guard, false, "Guest",
    "Experimental shops unload: close new mesh borrows and drain CPU/GPU leases");

namespace thps::retirement_trace {
Journal journal;
CpuRetirementBarrier barrier;
OwnerRetirementState owner_state;
std::atomic<std::uint64_t> shops_region{0};
thread_local CpuRetirementBarrier::Ticket taking;
thread_local CpuRetirementBarrier::Discard discarding;
RegionUse PublishedMaterials(std::uint32_t head) noexcept {
  const auto region = shops_region.load();
  auto* thread = rex::runtime::ThreadState::Get();
  if (!thread || !region) return {false, false, 0};
  auto read = [thread](std::uint32_t a, std::uint32_t& v) {
        if (a < 0x80000000u || a > 0xD0000000u - 4) return false;
        std::uint32_t raw;
        std::memcpy(&raw, thread->memory()->TranslateVirtual<const void*>(a), 4);
        v = rex::byte_swap(raw);
        return true;
      };
  const auto begin = static_cast<std::uint32_t>(region >> 32);
  const auto end = static_cast<std::uint32_t>(region);
  // Validate the complete graph before modifying this Main-owned list.
  // Zero type takes AA00's empty dispatch path. Nodes, links and flags stay
  // intact; only new mesh borrows from the closing owner are disabled.
  return ClassifyMaterialRegion(head, begin, end,
      REXCVAR_GET(guest_resource_retirement_guard) && owner_state.Closed(), read,
      [thread](std::uint32_t packet, std::uint32_t word) {
        if (packet < 0xA0000000u || packet > 0xD0000000u - 4) return false;
        const auto raw = rex::byte_swap(word);
        std::memcpy(thread->memory()->TranslateVirtual<void*>(packet), &raw, 4);
        return true;
      });
}
void Record(Op op, std::uint32_t sp, std::uint32_t a, std::uint32_t b,
            std::uint32_t c, std::uint32_t d) noexcept {
  switch (op) {
    case Op::JobPublished: barrier.Build(); break;
    case Op::ListPublished: {
      const auto use = PublishedMaterials(b);
      c = (use.valid ? 2u : 0u) | (use.used ? 1u : 0u) | (use.closed ? 4u : 0u);
      d = use.nodes;
      if (owner_state.Closed() && !use.valid)
        Record(Op::ScanInvalid, sp, b, use.address, use.failure, use.detail);
      barrier.Publish(b != 0, !use.valid || use.used);
      break;
    }
    case Op::ListTakeBegin: taking = barrier.TakeBegin(b != 0); break;
    case Op::ListTakeCommit: barrier.TakeCommit(taking); break;
    case Op::DiscardBegin: discarding = barrier.DiscardBegin(); break;
    case Op::DiscardEnd: barrier.DiscardEnd(discarding); break;
    default: break;
  }
  const auto index = journal.reserved.fetch_add(1, std::memory_order_relaxed);
  if (index >= kCapacity) return;  // Overflow invalidates a complete trace.
  auto& e = journal.events[index];
  e.op = static_cast<std::uint32_t>(op);
  e.sp = sp; e.a = a; e.b = b; e.c = c; e.d = d;
  e.committed.store(index + 1, std::memory_order_release);
}
}  // namespace thps::retirement_trace

REX_HOOK_RAW(sub_821FC8B0) {
  REX_FUNC_PROLOGUE();
  using namespace thps::retirement_trace;
  const auto asset = ctx.r4.u32;
  __imp__sub_821FC8B0(ctx, base);
  // V983/V988 descriptor: output allocation +0, capacity +4, owner CRC +16.
  if (REX_LOAD_U32(asset + 16) == 0x320B8558u) {
    const auto begin = REX_LOAD_U32(asset);
    const auto size = REX_LOAD_U32(asset + 4);
    const auto end = std::uint64_t{begin} + size;
    const bool valid = begin >= 0x80000000u && size && end <= 0xD0000000u;
    shops_region.store(valid ? (std::uint64_t{begin} << 32) | end : 0);
    Record(Op::AssetRegion, ctx.r1.u32, asset, begin, size, 0x320B8558u);
  }
}

REX_HOOK_RAW(sub_821FC7D8) {
  REX_FUNC_PROLOGUE();
  using namespace thps::retirement_trace;
  const auto asset = ctx.r6.u32;
  const bool success = (ctx.r3.u32 & 0xFFu) == 0;
  const auto before = owner_state.BeforeLoadCompletion();
  __imp__sub_821FC7D8(ctx, base);
  if (success && REX_LOAD_U32(asset + 16) == 0x320B8558u &&
      REX_LOAD_U8(asset + 236)) {
    owner_state.LoadCompleted(before);
    Record(Op::AssetReady, ctx.r1.u32, asset);
  }
}

// Owner-bound facts from the V984/V990 resource and vtable captures.
// Drop/destruction remain original. The default-off experiment closes new
// mesh borrows at publication and defers readiness; it never forces readiness
// or changes the swap counter.
REX_HOOK_RAW(sub_821FF1C8) {
  REX_FUNC_PROLOGUE();
  using namespace thps::retirement_trace;
  const auto object = ctx.r3.u32;
  const auto owner = REX_LOAD_U32(object + 8);
  const bool shops = owner == 0x320B8558u;
  if (shops) owner_state.Close();
  if (shops) Record(Op::DropBegin, ctx.r1.u32, object, owner,
                    REX_LOAD_U32(0x82970A14u), REX_LOAD_U32(object + 16));
  __imp__sub_821FF1C8(ctx, base);
  if (shops) Record(Op::DropEnd, ctx.r1.u32, object, owner,
                    REX_LOAD_U32(object + 52), REX_LOAD_U32(object + 16));
}

REX_HOOK_RAW(sub_821F40F0) {
  REX_FUNC_PROLOGUE();
  using namespace thps::retirement_trace;
  const auto object = ctx.r3.u32;
  const auto owner = REX_LOAD_U32(object + 8);
  __imp__sub_821F40F0(ctx, base);
  if (owner == 0x320B8558u && ctx.r3.u32)
    Record(Op::Ready, ctx.r1.u32, object, owner,
           REX_LOAD_U32(0x82970A14u), ctx.r3.u32);
  if (owner == 0x320B8558u && ctx.r3.u32 &&
      REXCVAR_GET(guest_resource_retirement_guard) &&
      (!barrier.Quiescent() ||
       !owner_state.GpuRetired(REX_LOAD_U64(0x82970A10u)))) {
    ctx.r3.u64 = 0;
    if (owner == 0x320B8558u)
      Record(Op::Deferred, ctx.r1.u32, object, owner,
             REX_LOAD_U32(0x82970A14u));
  }
}

REX_HOOK_RAW(sub_8234E680) {
  REX_FUNC_PROLOGUE();
  using namespace thps::retirement_trace;
  const auto ticket = barrier.PhaseBegin();
  Record(Op::PhaseBegin, ctx.r1.u32, static_cast<std::uint32_t>(ticket));
  __imp__sub_8234E680(ctx, base);
  if (ticket & 1) {
    const auto swap = REX_LOAD_U64(0x82970A10u);
    owner_state.LastCpuUse(swap);
    Record(Op::LastOwnerCpuUse, ctx.r1.u32, static_cast<std::uint32_t>(ticket),
           static_cast<std::uint32_t>(swap >> 32), static_cast<std::uint32_t>(swap));
  }
  Record(Op::PhaseEnd, ctx.r1.u32, static_cast<std::uint32_t>(ticket));
  barrier.PhaseEnd(ticket);
}

// AA00 tests A8F8's low-byte result before any visibility/material dispatch.
// A later unclassified publication may arrive after disposal, so its lease
// alone cannot make it safe. Enforce the owner's closed admission state here
// too, before the original predicate can dereference a material. Unknown
// command layouts are withheld only until that owner's successful reload.
// The build excludes the perf census which otherwise owns this symbol.
REX_HOOK_RAW(sub_8235A8F8) {
  REX_FUNC_PROLOGUE();
  using namespace thps::retirement_trace;
  const auto region = shops_region.load();
  const auto packet = ctx.r3.u32;
  const auto use = ClosedCommandUse(
      REXCVAR_GET(guest_resource_retirement_guard) && owner_state.Closed(),
      packet, static_cast<std::uint32_t>(region >> 32),
      static_cast<std::uint32_t>(region),
      [base](std::uint32_t a, std::uint32_t& value) {
        if (a < 0x80000000u || a > 0xD0000000u - 4) return false;
        value = REX_LOAD_U32(a);
        return true;
      });
  if (RejectClosedCommand(use)) {
    Record(Op::CommandRejected, ctx.r1.u32, packet, use.address,
           use.failure, use.detail);
    ctx.r3.u64 = 0;
    return;
  }
  __imp__sub_8235A8F8(ctx, base);
}

REX_HOOK_RAW(sub_821FF220) {
  REX_FUNC_PROLOGUE();
  using namespace thps::retirement_trace;
  const auto object = ctx.r3.u32;
  const auto owner = REX_LOAD_U32(object + 8);
  const bool shops = owner == 0x320B8558u;
  if (shops) Record(Op::DisposeBegin, ctx.r1.u32, object, owner,
                    REX_LOAD_U32(0x82970A14u), REX_LOAD_U32(object + 16));
  __imp__sub_821FF220(ctx, base);
  if (shops) Record(Op::DisposeEnd, ctx.r1.u32, object, owner);
}

REX_HOOK_RAW(sub_8234ABE0) {
  REX_FUNC_PROLOGUE();
  const auto job = ctx.r3.u32;
  const auto caller = ctx.lr;
  __imp__sub_8234ABE0(ctx, base);
  if (caller == 0x8235D05Cu)
    thps::retirement_trace::Record(thps::retirement_trace::Op::JobConsumed,
                                  ctx.r1.u32, job);
}

// The fixed-iteration observer already owns this symbol when compiled in.
#if !defined(THPS_FIXED_ITERATION_EXPERIMENT)
REX_HOOK_RAW(sub_8235A878) {
  REX_FUNC_PROLOGUE();
  using namespace thps::retirement_trace;
  const auto manager = ctx.r3.u32;
  Record(Op::DiscardBegin, ctx.r1.u32, manager,
         REX_LOAD_U32(manager + 96), REX_LOAD_U32(manager + 100));
  __imp__sub_8235A878(ctx, base);
  Record(Op::DiscardEnd, ctx.r1.u32, manager);
}
#endif
#endif
