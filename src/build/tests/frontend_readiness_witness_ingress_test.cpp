#include "frontend_readiness_witness_ingress.h"

#include <cstdlib>
#include <iostream>

namespace fr = thps8::frontend_readiness;

namespace {

void Check(bool condition, const char *message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

fr::WitnessEvidence Evidence(bool value) {
  return {.disposition = value ? fr::WitnessDisposition::CapturedTrue
                               : fr::WitnessDisposition::CapturedFalse,
          .exact_candidate = true,
          .stable_owner_state = true,
          .receiver_matches_state = true,
          .canonical_result = true,
          .value = value};
}

void TestFirstCandidateImmutableAndAccounting() {
  constexpr fr::BoundaryOwnerToken owner = 0x111;
  fr::WitnessIngress ingress(owner);
  const auto first = ingress.Submit(Evidence(true), owner);
  const auto second = ingress.Submit(Evidence(false), owner);
  Check(first.status == fr::AdmissionStatus::Accepted && first.sequence == 1 &&
            second.status == fr::AdmissionStatus::Full &&
            second.sequence == 0 && ingress.Pending(),
        "capacity one retains the first candidate immutably");
  auto before = ingress.Counters();
  Check(before.submissions == 2 && before.accepted == 1 &&
            before.full_losses == 1 && before.rejected_closed == 0 &&
            before.pending == 1 && before.transport_losses == 1 &&
            before.shutdown_censored == 0 && before.losses == 1 &&
            before.submission_partition_valid &&
            before.retention_balance_valid && before.producer_partition_valid,
        "pending accounting equations are explicit and exact");

  const auto wrong = ingress.Drain(0x222);
  Check(wrong.status == fr::DrainStatus::WrongBoundaryOwner && !wrong.witness &&
            ingress.Pending(),
        "foreign boundary owner cannot consume evidence");
  const auto drained = ingress.Drain(owner);
  Check(drained.status == fr::DrainStatus::Drained && drained.witness &&
            drained.witness->sequence == 1 && drained.witness->evidence.value &&
            drained.witness->producer_class == fr::ProducerClass::SameOwner &&
            !ingress.Pending(),
        "bound owner consumes the immutable first candidate");
  const auto empty = ingress.Drain(owner);
  Check(empty.status == fr::DrainStatus::Empty && !empty.witness,
        "empty bound drain is explicit");
  const auto after = ingress.Counters();
  Check(after.drain_calls == 3 && after.wrong_owner_drains == 1 &&
            after.empty_drains == 1 && after.drained == 1 &&
            after.producer_same == 1 && after.producer_other == 0 &&
            after.producer_zero == 0 && after.pending == 0 &&
            after.submission_partition_valid && after.retention_balance_valid &&
            after.producer_partition_valid,
        "drain and producer partitions remain exact");
}

void TestProducerClassificationConsumes() {
  constexpr fr::BoundaryOwnerToken owner = 0x111;
  {
    fr::WitnessIngress ingress(owner);
    (void)ingress.Submit(Evidence(true), 0x222);
    const auto result = ingress.Drain(owner);
    Check(result.status == fr::DrainStatus::Drained && result.witness &&
              result.witness->producer_class == fr::ProducerClass::OtherOwner &&
              !ingress.Pending(),
          "other producer is classified and consumed, not retained forever");
    const auto c = ingress.Counters();
    Check(c.producer_other == 1 && c.producer_partition_valid &&
              c.retention_balance_valid,
          "other-owner classification participates in equations");
  }
  {
    fr::WitnessIngress ingress(owner);
    (void)ingress.Submit(Evidence(false), 0);
    const auto result = ingress.Drain(owner);
    Check(result.status == fr::DrainStatus::Drained && result.witness &&
              result.witness->producer_class == fr::ProducerClass::ZeroOwner &&
              !ingress.Pending(),
          "zero producer is classified and consumed");
    const auto c = ingress.Counters();
    Check(c.producer_zero == 1 && c.producer_partition_valid,
          "zero-owner classification participates in equation");
  }
}

void TestClosePreservesPendingAndRejectsNew() {
  constexpr fr::BoundaryOwnerToken owner = 0x111;
  fr::WitnessIngress ingress(owner);
  (void)ingress.Submit(Evidence(true), owner);
  ingress.Close();
  ingress.Close();
  Check(ingress.Closed() && ingress.Pending(),
        "close is idempotent and preserves accepted pending evidence");
  const auto rejected = ingress.Submit(Evidence(false), owner);
  Check(rejected.status == fr::AdmissionStatus::Closed,
        "closed ingress rejects new candidates");
  const auto drained = ingress.Drain(owner);
  Check(drained.status == fr::DrainStatus::Drained && drained.witness,
        "pending evidence remains drainable after close");
  const auto c = ingress.Counters();
  Check(c.submissions == 2 && c.accepted == 1 && c.rejected_closed == 1 &&
            c.transport_losses == 1 && c.shutdown_censored == 0 &&
            c.losses == 1 && c.drained == 1 && c.pending == 0 &&
            c.submission_partition_valid && c.retention_balance_valid &&
            c.producer_partition_valid,
        "closed-path loss and retention equations close exactly");
}

void TestShutdownCancellationIsExplicitAndIdempotent() {
  constexpr fr::BoundaryOwnerToken owner = 0x111;
  fr::WitnessIngress ingress(owner);
  (void)ingress.Submit(Evidence(true), 0xDEADBEEF);
  Check(ingress.CloseAndCancelForShutdown(),
        "first shutdown close explicitly censors pending evidence");
  Check(!ingress.CloseAndCancelForShutdown(),
        "repeated shutdown close is idempotent");
  Check(ingress.Closed() && !ingress.Pending(),
        "shutdown cancellation seals admission and clears pending");
  const auto rejected = ingress.Submit(Evidence(false), owner);
  Check(rejected.status == fr::AdmissionStatus::Closed,
        "shutdown-cancelled ingress remains sealed");
  const auto counters = ingress.Counters();
  Check(
      counters.submissions == 2 && counters.accepted == 1 &&
          counters.rejected_closed == 1 && counters.transport_losses == 1 &&
          counters.shutdown_censored == 1 && counters.losses == 2 &&
          counters.drained == 0 && counters.pending == 0 &&
          counters.producer_same == 0 && counters.producer_other == 0 &&
          counters.producer_zero == 0 && counters.submission_partition_valid &&
          counters.retention_balance_valid && counters.producer_partition_valid,
      "shutdown censorship is separate from transport loss and closes every "
      "equation");

  fr::WitnessIngress empty(owner);
  Check(!empty.CloseAndCancelForShutdown() &&
            !empty.CloseAndCancelForShutdown(),
        "empty shutdown close is idempotent and censors nothing");
  const auto empty_counters = empty.Counters();
  Check(empty_counters.shutdown_censored == 0 && empty_counters.losses == 0 &&
            empty_counters.submission_partition_valid &&
            empty_counters.retention_balance_valid &&
            empty_counters.producer_partition_valid,
        "empty shutdown close preserves zero accounting");
}

void TestUnboundIngressCannotDrain() {
  fr::WitnessIngress ingress(0);
  (void)ingress.Submit(Evidence(true), 0x111);
  const auto result = ingress.Drain(0x111);
  Check(result.status == fr::DrainStatus::WrongBoundaryOwner &&
            ingress.Pending(),
        "unbound ingress cannot invent owner authority");
}

} // namespace

int main() {
  TestFirstCandidateImmutableAndAccounting();
  TestProducerClassificationConsumes();
  TestClosePreservesPendingAndRejectsNew();
  TestShutdownCancellationIsExplicitAndIdempotent();
  TestUnboundIngressCannotDrain();
  std::cout << "frontend readiness witness ingress tests passed\n";
}
