#include "producer_allocator_capture_v63.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace capture = thps8::producer_allocator_capture_v63;
namespace {

void Check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

struct Guest {
  std::array<std::uint64_t, 8> registers{};
};

struct Harness {
  int calls = 0;
  bool throw_original = false;
  bool reenter = false;
  bool reenter_foreign = false;
  capture::State nested_state = capture::State::None;
  std::uint32_t pool = 0xCAFEu;
  Guest *guest = nullptr;
};

std::uintptr_t Result(void *, const void *guest_context) {
  return static_cast<const Guest *>(guest_context)->registers[3];
}

void Original(void *opaque, void *guest_context, std::uint8_t *base) {
  auto &h = *static_cast<Harness *>(opaque);
  ++h.calls;
  auto &guest = *static_cast<Guest *>(guest_context);
  guest.registers[0] ^= 0x1111222233334444ull;
  guest.registers[3] = 0xABCDEF01u;
  guest.registers[7] ^= reinterpret_cast<std::uintptr_t>(base);
  if (h.reenter) {
    h.reenter = false;
    h.nested_state = capture::CaptureObjectAllocation(
        {.original_context = &h, .original = &Original, .read_result = &Result},
        guest_context, base, capture::kCanonicalLinkRegister, h.pool,
        h.reenter_foreign ? capture::kCanonicalSize - 1
                          : capture::kCanonicalSize,
        capture::kCanonicalR5, capture::kCanonicalR6);
  }
  if (h.throw_original)
    throw std::runtime_error("retail throw");
}

capture::CaptureOps Ops(Harness &h) {
  return {.original_context = &h, .original = &Original,
          .read_result = &Result};
}

capture::State Call(Harness &h, Guest &guest,
                    std::uint64_t lr = capture::kCanonicalLinkRegister,
                    std::uint32_t pool = 0xCAFEu,
                    std::uint32_t size = capture::kCanonicalSize,
                    std::uint32_t r5 = capture::kCanonicalR5,
                    std::uint32_t r6 = capture::kCanonicalR6) {
  return capture::CaptureObjectAllocation(Ops(h), &guest,
                                          reinterpret_cast<std::uint8_t *>(8),
                                          lr, pool, size, r5, r6);
}

void TestCompleteNullAndTransparency() {
  Guest guest{{1, 2, 3, 4, 5, 6, 7, 8}};
  Harness h{.guest = &guest};
  const std::uintptr_t unrelated_outer_marker = 0xDE5C0123u;
  Check(unrelated_outer_marker != reinterpret_cast<std::uintptr_t>(&guest),
        "regression setup keeps outer marker unrelated to guest context");
  const bool canonical_outer_accepted = unrelated_outer_marker == 0xDE5C0123u;
  const auto ticket = capture::BeginScope(h.pool, canonical_outer_accepted);
  Check(Call(h, guest) == capture::State::Complete && h.calls == 1,
        "accepted unrelated outer context permits canonical allocation");
  const auto live = capture::SnapshotScope(ticket);
  Check(live.active && live.state == capture::State::Complete &&
            live.allocation == 0xABCDEF01u && live.counters.calls == 1 &&
            live.counters.complete == 1,
        "result and exact counters are visible before scope end");
  Check(guest.registers[0] == (1 ^ 0x1111222233334444ull) &&
            guest.registers[3] == 0xABCDEF01u && guest.registers[7] == 0,
        "all retail context mutations remain untouched");
  Check(capture::EndScope(ticket).state == capture::State::Complete,
        "complete scope ends synchronously");

  Guest null_guest{};
  Harness null_h{.guest = &null_guest};
  auto null_ops = Ops(null_h);
  null_ops.read_result = [](void *, const void *) -> std::uintptr_t { return 0; };
  const auto null_ticket = capture::BeginScope(null_h.pool, true);
  Check(capture::CaptureObjectAllocation(
            null_ops, &null_guest, nullptr, capture::kCanonicalLinkRegister,
            null_h.pool, capture::kCanonicalSize, capture::kCanonicalR5,
            capture::kCanonicalR6) == capture::State::NullResult &&
            null_h.calls == 1,
        "normal null retail result is explicit");
  Check(capture::EndScope(null_ticket).state == capture::State::NullResult,
        "null result survives through scope end");
}

void TestEveryGuardAndDuplicate() {
  struct Variant { std::uint64_t lr; std::uint32_t pool, size, r5, r6; };
  const Variant variants[] = {
      {capture::kCanonicalLinkRegister + (1ull << 32), 0xCAFEu, 312, 1, 0},
      {capture::kCanonicalLinkRegister, 0xCAFFu, 312, 1, 0},
      {capture::kCanonicalLinkRegister, 0xCAFEu, 311, 1, 0},
      {capture::kCanonicalLinkRegister, 0xCAFEu, 312, 0, 0},
      {capture::kCanonicalLinkRegister, 0xCAFEu, 312, 1, 1},
  };
  for (const auto &v : variants) {
    Guest guest{};
    Harness h{.guest = &guest};
    const auto ticket = capture::BeginScope(h.pool, true);
    Check(Call(h, guest, v.lr, v.pool, v.size, v.r5, v.r6) ==
              capture::State::Foreign && h.calls == 1,
          "each exact guard rejects independently after one retail call");
    (void)capture::EndScope(ticket);
  }

  Guest guest{};
  Harness h{.guest = &guest};
  auto ticket = capture::BeginScope(h.pool, true);
  Check(Call(h, guest) == capture::State::Complete &&
            Call(h, guest) == capture::State::Duplicate && h.calls == 2,
        "duplicate capture remains diagnostic and calls retail again once");
  const auto duplicate = capture::EndScope(ticket);
  Check(duplicate.state == capture::State::Duplicate &&
            duplicate.counters.complete == 1 &&
            duplicate.counters.duplicate == 1 && duplicate.counters.calls == 2,
        "duplicate accounting retains the prior complete observation");

}

void TestForeignCallsDoNotPoisonCapture() {
  Guest guest{};
  Harness h{.guest = &guest};
  auto ticket = capture::BeginScope(h.pool, true);

  Check(Call(h, guest, capture::kCanonicalLinkRegister, h.pool,
             capture::kCanonicalSize - 1) == capture::State::Foreign,
        "foreign call before exact capture is diagnostic");
  Check(capture::SnapshotScope(ticket).state == capture::State::None,
        "foreign call before capture does not become terminal");
  Check(Call(h, guest) == capture::State::Complete,
        "exact call still captures after foreign traffic");
  Check(Call(h, guest, capture::kCanonicalLinkRegister + 4, h.pool) ==
            capture::State::Foreign,
        "foreign call after exact capture is diagnostic");
  Check(Call(h, guest, capture::kCanonicalLinkRegister, h.pool + 1) ==
            capture::State::Foreign,
        "multiple foreign calls remain independently diagnostic");

  const auto live = capture::SnapshotScope(ticket);
  Check(live.state == capture::State::Complete &&
            live.allocation == 0xABCDEF01u && live.counters.foreign == 3 &&
            live.counters.complete == 1 && live.counters.calls == 4,
        "foreign traffic preserves the completed terminal observation");
  Check(Call(h, guest) == capture::State::Duplicate,
        "second exact call after foreign traffic is a true duplicate");
  const auto ended = capture::EndScope(ticket);
  Check(ended.state == capture::State::Duplicate &&
            ended.counters.foreign == 3 && ended.counters.complete == 1 &&
            ended.counters.duplicate == 1 && ended.counters.calls == 5 &&
            h.calls == 5,
        "exact duplicate rejects capture while every invocation calls retail once");
}

void TestMissingNestedDepthAndOrder() {
  Guest guest{};
  Harness h{.guest = &guest};
  Check(Call(h, guest) == capture::State::MissingScope && h.calls == 1,
        "missing scope still calls retail exactly once");

  h = {.reenter = true, .pool = 0xCAFEu, .guest = &guest};
  auto ticket = capture::BeginScope(h.pool, true);
  Check(Call(h, guest) == capture::State::Complete && h.calls == 2 &&
            h.nested_state == capture::State::Nested,
        "reentrant capture is explicit and each invocation owns one retail call");
  auto nested = capture::EndScope(ticket);
  Check(nested.counters.nested == 1 && nested.counters.complete == 1 &&
            nested.counters.calls == 2,
        "nested and outer completion counters are both retained");

  h = {.reenter = true, .reenter_foreign = true, .pool = 0xCAFEu,
       .guest = &guest};
  ticket = capture::BeginScope(h.pool, true);
  Check(Call(h, guest) == capture::State::Complete && h.calls == 2 &&
            h.nested_state == capture::State::Foreign,
        "nonmatching reentrant call is foreign rather than nested");
  const auto foreign_nested = capture::EndScope(ticket);
  Check(foreign_nested.state == capture::State::Complete &&
            foreign_nested.counters.foreign == 1 &&
            foreign_nested.counters.nested == 0 &&
            foreign_nested.counters.complete == 1 &&
            foreign_nested.counters.calls == 2,
        "foreign reentry is count-only and preserves the exact completion");

  std::array<capture::ScopeTicket, capture::kMaximumScopeDepth> tickets{};
  for (auto &entry : tickets)
    entry = capture::BeginScope(1, true);
  const auto overflow = capture::BeginScope(1, true);
  Check(!overflow && capture::SnapshotScope(overflow).state ==
                         capture::State::Overflow &&
            capture::EndScope(overflow).state == capture::State::Overflow,
        "fifth TLS producer scope fails bounded with synchronous result");
  Check(capture::SnapshotScope(tickets.front()).state == capture::State::Order,
        "non-top snapshot is an order failure");
  Check(capture::EndScope(tickets.front()).state == capture::State::Order,
        "non-top end cannot disturb the stack");
  for (std::size_t i = tickets.size(); i-- > 0;)
    Check(capture::EndScope(tickets[i]).state != capture::State::Order,
          "four retained scopes end in LIFO order");
  Check(capture::ThreadCounters().overflow >= 1 &&
            capture::ThreadCounters().order >= 2,
        "overflow and order states are observable in thread counters");
}

void TestInvalidScopeAndThrowingRetail() {
  Guest guest{};
  Harness h{.guest = &guest};
  struct Invalid { std::uint32_t pool; bool accepted; };
  for (const Invalid invalid : {
           Invalid{0, true}, Invalid{h.pool, false}}) {
    const auto ticket = capture::BeginScope(invalid.pool, invalid.accepted);
    Check(Call(h, guest) == capture::State::Foreign,
          "invalid outer scope authority stays foreign");
    (void)capture::EndScope(ticket);
  }

  h.throw_original = true;
  const auto ticket = capture::BeginScope(h.pool, true);
  const int before = h.calls;
  bool threw = false;
  try {
    Call(h, guest);
  } catch (const std::runtime_error &) {
    threw = true;
  }
  const auto result = capture::EndScope(ticket);
  Check(threw && h.calls == before + 1 &&
            result.state == capture::State::OriginalThrew &&
            result.counters.original_threw == 1 &&
            result.counters.calls == result.counters.original_threw,
        "retail exception propagates after exactly one call and clears TLS state");
}

void TestThrowingNoiseHasExclusiveOutcome() {
  Guest guest{};
  Harness h{.throw_original = true, .guest = &guest};
  auto ticket = capture::BeginScope(h.pool, true);
  bool threw = false;
  try {
    (void)Call(h, guest, capture::kCanonicalLinkRegister, h.pool,
               capture::kCanonicalSize - 1);
  } catch (const std::runtime_error &) {
    threw = true;
  }
  auto result = capture::EndScope(ticket);
  Check(threw && result.state == capture::State::None &&
            result.counters.calls == 1 && result.counters.foreign == 0 &&
            result.counters.original_threw == 1,
        "throwing foreign call records only OriginalThrew without poisoning scope");

  h = {.guest = &guest};
  ticket = capture::BeginScope(h.pool, true);
  Check(Call(h, guest) == capture::State::Complete,
        "exact capture completes before throwing noise");
  h.throw_original = true;
  threw = false;
  try {
    (void)Call(h, guest, capture::kCanonicalLinkRegister + 4, h.pool);
  } catch (const std::runtime_error &) {
    threw = true;
  }
  Check(threw && capture::SnapshotScope(ticket).state == capture::State::Complete,
        "throwing foreign call after capture preserves completion");
  try {
    (void)Call(h, guest);
  } catch (const std::runtime_error &) {
  }
  result = capture::EndScope(ticket);
  Check(result.state == capture::State::OriginalThrew &&
            result.counters.calls == 3 && result.counters.complete == 1 &&
            result.counters.foreign == 0 && result.counters.duplicate == 0 &&
            result.counters.original_threw == 2 &&
            result.counters.calls == result.counters.complete +
                                         result.counters.original_threw,
        "throwing duplicate records only OriginalThrew and poisons the scope");
}

} // namespace

int main() {
  TestCompleteNullAndTransparency();
  TestEveryGuardAndDuplicate();
  TestForeignCallsDoNotPoisonCapture();
  TestMissingNestedDepthAndOrder();
  TestInvalidScopeAndThrowingRetail();
  TestThrowingNoiseHasExclusiveOutcome();
  std::cout << "producer allocator capture V63 tests passed\n";
}
