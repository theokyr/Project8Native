#pragma once

#include <cstddef>
#include <cstdint>

namespace thps8::producer_allocator_capture_v63 {

constexpr std::uint64_t kCanonicalLinkRegister = 0x8234AACCu;
constexpr std::uint32_t kCanonicalSize = 312u;
constexpr std::uint32_t kCanonicalR5 = 1u;
constexpr std::uint32_t kCanonicalR6 = 0u;
constexpr std::size_t kMaximumScopeDepth = 4;

enum class State : std::uint8_t {
  None,
  Complete,
  NullResult,
  Foreign,
  MissingScope,
  Nested,
  Duplicate,
  Overflow,
  Order,
  OriginalThrew,
};

struct Counters {
  std::uint64_t calls = 0;
  std::uint64_t complete = 0;
  std::uint64_t null_results = 0;
  std::uint64_t foreign = 0;
  std::uint64_t missing_scope = 0;
  std::uint64_t nested = 0;
  std::uint64_t duplicate = 0;
  std::uint64_t overflow = 0;
  std::uint64_t order = 0;
  std::uint64_t original_threw = 0;
};

struct ScopeTicket {
  std::uint64_t id = 0;
  State rejected = State::None;
  [[nodiscard]] explicit operator bool() const noexcept { return id != 0; }
};

struct ScopeSnapshot {
  State state = State::None;
  std::uintptr_t allocation = 0;
  Counters counters{};
  bool active = false;
};

// The outer producer wrapper opens a scope only after it has accepted its
// canonical context and checked/BE-decoded a nonzero pool. Four nested producer
// scopes are retained per thread; a fifth is rejected without disturbing them.
[[nodiscard]] ScopeTicket BeginScope(std::uint32_t expected_pool,
                                     bool canonical_context_accepted) noexcept;

// Snapshot is synchronous and valid while the ticket remains the top scope.
// Ending a non-top or stale ticket records an order failure and changes no
// stack state. A successfully ended scope is popped.
[[nodiscard]] ScopeSnapshot SnapshotScope(ScopeTicket ticket) noexcept;
[[nodiscard]] ScopeSnapshot EndScope(ScopeTicket ticket) noexcept;
[[nodiscard]] Counters ThreadCounters() noexcept;

using OriginalCall = void (*)(void *original_context, void *guest_context,
                              std::uint8_t *base);
using ReadResult = std::uintptr_t (*)(void *result_context,
                                     const void *guest_context);

struct CaptureOps {
  void *original_context = nullptr;
  OriginalCall original = nullptr;
  void *result_context = nullptr;
  ReadResult read_result = nullptr;
};

// Owns exactly one original call. Guards and diagnostics never skip retail.
// Only after a normal return is r3 sampled through read_result; this component
// never writes, copies, restores, or synthesizes guest context/registers.
[[nodiscard]] State CaptureObjectAllocation(
    const CaptureOps &ops, void *guest_context, std::uint8_t *base,
    std::uint64_t link_register, std::uint32_t pool, std::uint32_t size,
    std::uint32_t r5, std::uint32_t r6);

} // namespace thps8::producer_allocator_capture_v63
