#pragma once

// Experimental admission of whole natural main iterations. This neither
// changes guest delta nor skips/repeats guest simulation or rendering phases.
#if defined(THPS_FIXED_ITERATION_EXPERIMENT)
#include "fixed_tick_coordinator.h"
#include "fixed_iteration_input_cache.h"
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc.h>
#include <rex/system/xthread.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <optional>
#include <thread>

REXCVAR_DEFINE_BOOL(fixed_iteration_pacing, false, "Guest",
                   "EXPERIMENTAL: pace whole natural main iterations at 60 Hz; "
                   "does not replace guest simulation delta")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_BOOL(observed_iteration_input_cache, false, "Guest",
                   "EXPERIMENTAL: reuse controller packets within admitted "
                   "natural iterations; requires fixed_iteration_pacing and "
                   "changes poll-driven replay timing")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace thps8::fixed_iteration {
inline std::atomic<scheduler::CoordinatorOwner> owner{0};
struct State {
  std::optional<scheduler::FixedTickCoordinator> coordinator;
  scheduler::TickTicket ticket{};
  input::ObservedIterationInputCache inputs;
  input::ObservedMainIteration input_token{};
  std::uint64_t input_hits = 0, input_samples = 0, input_bypasses = 0;
  std::uint64_t waits = 0, yields = 0;
  unsigned depth = 0;
  bool disabled = false;
};
inline thread_local State state;

inline void RetireInput() noexcept {
  if (state.input_token.iteration) {
    (void)state.inputs.End(state.input_token);
    state.input_token = {};
  }
}

inline scheduler::Nanoseconds Now() noexcept {
  return static_cast<scheduler::Nanoseconds>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::steady_clock::now().time_since_epoch()).count());
}

// Construct before retail execution so a nested call cannot claim a boundary.
// Complete only after retail and the existing title-state dispatch return.
class Boundary {
 public:
  explicit Boundary(std::uint64_t caller) noexcept
      : eligible_(caller == 0x8222AB0C && state.depth == 0) {
    ++state.depth;
    participating_ = eligible_ && state.coordinator.has_value() &&
                     !state.disabled;
    // Timing/service dispatch at the boundary is outside the admitted body.
    if (eligible_) RetireInput();
  }
  ~Boundary() {
    --state.depth;
    if (participating_ && !completed_) {
      // An unwind cannot establish that the natural iteration completed.
      state.disabled = true;
      RetireInput();
    }
  }
  Boundary(const Boundary&) = delete;
  Boundary& operator=(const Boundary&) = delete;

  // Deliberately not noexcept: CheckTitleTermination's SDK Exit unwind must
  // escape this host wait just as it does the SDK's own blocking primitives.
  void Complete(PPCContext& context) {
    if (!eligible_ || state.disabled || !REXCVAR_GET(fixed_iteration_pacing) ||
        !rex::system::XThread::IsInThread()) return;
    auto* const thread = rex::system::XThread::GetCurrentThread();
    if (!thread || !thread->is_guest_thread()) return;
    const auto token = reinterpret_cast<scheduler::CoordinatorOwner>(thread);
    auto expected = scheduler::CoordinatorOwner{0};
    if (!owner.compare_exchange_strong(expected, token) && expected != token)
      return;
    participating_ = true;
    struct Restore {
      PPCContext& context;
      PPCContext saved;
      ~Restore() { context = saved; }
    } restore{context, context};

    if (!state.coordinator) {
      // The first observed iteration has no admission ticket and is uncredited.
      state.coordinator.emplace(token, Now());
    } else if (!state.ticket.serial ||
               state.coordinator->CompleteAt(token, state.ticket,
                   scheduler::Completion::Executed, Now()) !=
                   scheduler::TransitionStatus::Accepted) {
      state.disabled = true;
      completed_ = true;
      return;
    }
    state.ticket = {};
    const auto snapshot = state.coordinator->Snapshot();
    if (snapshot.yield_requested) {
      rex::system::XThread::CheckTitleTermination();
      std::this_thread::yield();
      ++state.yields;
    }
    for (;;) {
      rex::system::XThread::CheckTitleTermination();
      const auto now = Now();
      // The coordinator's publication-named API is used ONLY as a fresh idle
      // admission observation here. Retail publication already ran inside the
      // completed natural iteration; this neither permits nor suppresses it.
      const auto observation = state.coordinator->ObserveForPublication(token, now);
      if (observation.status == scheduler::PublicationStatus::Debt) {
        // Reuse this exact host sample. Only Begin reserves the next iteration;
        // observing debt alone never grants a ticket or advances execution.
        const auto decision = state.coordinator->Begin(token, now, false);
        if (decision.status != scheduler::BeginStatus::Ready) {
          state.disabled = true;
          completed_ = true;
          return;
        }
        state.ticket = decision.ticket;
        if (REXCVAR_GET(observed_iteration_input_cache)) {
          const input::ObservedMainIteration input_token{
              token, decision.ticket.iteration};
          if (state.inputs.Begin(input_token)) state.input_token = input_token;
        }
        const auto& s = decision.scheduler;
        if (s.executed_tick == 0 || s.executed_tick % 120 == 0) {
          try {
            REXLOG_INFO("fixed-iteration-pacing: elapsed_ns={} executed={} "
                      "target={} debt={} waits={} yields={} "
                      "contract=natural_iterations_not_fixed_simulation_delta",
                      now - s.epoch_ns, s.executed_tick, s.target_tick,
                      s.debt_ticks, state.waits, state.yields);
            if (REXCVAR_GET(observed_iteration_input_cache)) {
              REXLOG_INFO("observed-iteration-input: iteration={} hits={} "
                          "samples={} bypasses={} "
                          "contract=natural_iteration_first_successful_packet_"
                          "or_failure_not_tick_indexed_replay",
                          decision.ticket.iteration, state.input_hits,
                          state.input_samples, state.input_bypasses);
            }
          } catch (...) {
            // Logging alone is optional; no termination check is in this try.
          }
        }
        completed_ = true;
        return;
      }
      if (observation.status != scheduler::PublicationStatus::Allowed) {
        state.disabled = true;
        completed_ = true;
        return;
      }
      const auto remaining = observation.next_host_deadline_ns > now
          ? observation.next_host_deadline_ns - now : 1;
      // Short bounded waits keep title termination cooperative. No elapsed
      // debt is discarded, and every admission still executes retail once.
      std::this_thread::sleep_for(std::chrono::nanoseconds(
          std::min<scheduler::Nanoseconds>(remaining, 1'000'000)));
      ++state.waits;
    }
  }
 private:
  bool eligible_ = false, participating_ = false, completed_ = false;
};
}  // namespace thps8::fixed_iteration
#endif
