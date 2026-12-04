// The fork SDK's guest-call helpers on the upstream SDK: rex::CallFrame, rex::ppc::stack_push / stack_push_string /
// stack_guard (fork rex/ppc/stack.h, rex/hook.h) and rex::ppc::GuestToHostFunction (fork rex/ppc/function.h).
// rex::ppc::ImportFunction is upstream's (rex/ppc/call.h): same call shape, and a CallFrame converts to the
// PPCContext& it takes.
#pragma once

#include <cstdint>
#include <cstring>
#include <type_traits>
#include <utility>

#include <rex/kernel/thread_state.h>
#include <rex/logging/log_category.h>
#include <rex/ppc/call.h>
#include <rex/ppc/context.h>
#include <rex/types.h>

namespace rex {

// A side call's own register file: copies only r1, r13 and the FPSCR from the hook's context and hands the FPSCR
// back, as the fork's CallFrame did.
struct CallFrame {
  PPCContext ctx;
  PPCContext& parent_;

  explicit CallFrame(PPCContext& parent) : parent_(parent) {
    ctx.r1 = parent.r1;
    ctx.r13 = parent.r13;
    ctx.fpscr = parent.fpscr;
  }
  ~CallFrame() { parent_.fpscr = ctx.fpscr; }
  operator PPCContext&() { return ctx; }
  CallFrame(const CallFrame&) = delete;
  CallFrame& operator=(const CallFrame&) = delete;
};

}  // namespace rex

namespace rex::ppc {

// stack_bounds_check is upstream's (rex/ppc/call.h): the same PCR limit, checked only while r1 is inside the thread's stack.
inline constexpr std::uint32_t stack_align(std::uint32_t size) { return (size + 7u) & ~7u; }

template <typename T>
  requires std::is_arithmetic_v<T>
inline std::uint32_t stack_push(PPCContext& ctx, std::uint8_t* base, T value) {
  const std::uint32_t new_r1 = ctx.r1.u32 - stack_align(sizeof(T));
  stack_bounds_check(ctx, base, new_r1);
  ctx.r1.u32 = new_r1;
  if constexpr (sizeof(T) == 1) {
    std::memcpy(base + new_r1, &value, 1);
  } else {
    using U = std::conditional_t<sizeof(T) == 2, std::uint16_t,
                                 std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t>>;
    U raw;
    std::memcpy(&raw, &value, sizeof(T));
    if constexpr (sizeof(T) == 2) raw = __builtin_bswap16(raw);
    if constexpr (sizeof(T) == 4) raw = __builtin_bswap32(raw);
    if constexpr (sizeof(T) == 8) raw = __builtin_bswap64(raw);
    std::memcpy(base + new_r1, &raw, sizeof(T));
  }
  return new_r1;
}

inline std::uint32_t stack_push_string(PPCContext& ctx, std::uint8_t* base, const char* str) {
  const std::uint32_t len = static_cast<std::uint32_t>(std::strlen(str)) + 1;
  const std::uint32_t new_r1 = ctx.r1.u32 - stack_align(len);
  stack_bounds_check(ctx, base, new_r1);
  ctx.r1.u32 = new_r1;
  std::memcpy(base + new_r1, str, len);
  return new_r1;
}

inline std::uint32_t stack_push(PPCContext& ctx, std::uint8_t* base, const void* data, std::uint32_t len) {
  const std::uint32_t new_r1 = ctx.r1.u32 - stack_align(len);
  stack_bounds_check(ctx, base, new_r1);
  ctx.r1.u32 = new_r1;
  std::memcpy(base + new_r1, data, len);
  return new_r1;
}

// Restores r1 on scope exit.
class stack_guard {
  PPCContext& ctx_;
  std::uint32_t saved_r1_;

 public:
  explicit stack_guard(PPCContext& ctx) : ctx_(ctx), saved_r1_(ctx.r1.u32) {}
  stack_guard() : stack_guard(*GetBoundThread().ctx) {}
  ~stack_guard() { ctx_.r1.u32 = saved_r1_; }
  stack_guard(const stack_guard&) = delete;
  stack_guard& operator=(const stack_guard&) = delete;
};

// The fork's implicit-context overloads: the calling guest thread's register file and membase.
template <typename T>
  requires std::is_arithmetic_v<T>
inline std::uint32_t stack_push(T value) {
  const BoundThread bound = GetBoundThread();
  return stack_push(*bound.ctx, bound.base, value);
}
inline std::uint32_t stack_push_string(const char* str) {
  const BoundThread bound = GetBoundThread();
  return stack_push_string(*bound.ctx, bound.base, str);
}
inline std::uint32_t stack_push(const void* data, std::uint32_t len) {
  const BoundThread bound = GetBoundThread();
  return stack_push(*bound.ctx, bound.base, data, len);
}

// The fork's GuestToHostFunction: call recompiled code from host code on the calling guest thread. Returns T{} on a
// thread with no guest state, as the fork did (upstream's HostToGuestCall asserts instead).
template <typename T, typename... TArgs>
T GuestToHostFunction(PPCFunc* func, TArgs&&... argv) {
  if (func == nullptr || rex::kernel::ThreadState::Get() == nullptr) {
    if constexpr (std::is_void_v<T>) {
      return;
    } else {
      return T{};
    }
  }
  return HostToGuestCall<T>(func, std::forward<TArgs>(argv)...);
}

}  // namespace rex::ppc

// The fork's rex/ppc.h exported these at global scope.
using rex::ppc::GuestToHostFunction;
using rex::ppc::ImportFunction;
