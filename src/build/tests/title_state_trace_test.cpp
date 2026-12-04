#include "title_state_spine.h"
#include "title_state_trace.h"

#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

using namespace thps8::state;
constexpr WriterToken kWriter = WriterToken::FromOpaqueIdentity(0x1000);

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

void TestEnumWireNamesAreCompleteAndStable() {
  Check(StableName(EventKind::SnapshotPublished) == "snapshot_published" &&
            StableName(EventKind::InvalidObservation) == "invalid_observation",
        "event-kind boundary names are stable");
  for (std::size_t index = 0; index < kStateDomainCount; ++index) {
    Check(!StableName(static_cast<StateDomain>(index)).empty(),
          "every state domain has a wire name");
  }
  for (const auto reason : kHistoryResetReasons) {
    Check(!StableName(reason).empty(),
          "every history reset reason has a wire name");
  }
  Check(StableName(DiagnosticCode::None) == "none" &&
            StableName(DiagnosticCode::ObservationAfterShutdown) ==
                "observation_after_shutdown",
        "diagnostic boundary names are stable");
  bool rejected = false;
  try {
    (void)StableName(static_cast<EventKind>(255));
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  Check(rejected, "unknown enum values fail closed");
}

void TestDeterministicEventSerialization() {
  TitleStateSpine spine(kWriter);
  Check(spine.Reduce(PhaseObservation{TitlePhase::Frontend}, kWriter).accepted,
        "fixture observation accepted");
  const auto trace = spine.Read({});
  const TraceIdentity identity{"build-abc", "media:ntsc-u", "fixture+phase"};
  const auto first = SerializeTitleStateTrace(identity, trace);
  const auto second = SerializeTitleStateTrace(identity, trace);
  Check(first == second, "same trace serializes byte identically");
  Check(first.find("\"version\":1") != std::string::npos &&
            first.find("\"snapshot_generation_before\":") !=
                std::string::npos &&
            first.find("\"snapshot_generation_after\":") !=
                std::string::npos &&
            first.find("\"history_generation\":") != std::string::npos,
        "ledger fields include format and generation contract");
  Check(first.find("detail") == std::string::npos &&
            first.find("0x") == std::string::npos,
        "free-form details and pointers are absent");
}

void TestGapIsExplicitAndCarriesResyncGenerations() {
  TitleStateSpine spine(kWriter, 1);
  Check(spine.Reduce(PhaseObservation{TitlePhase::Frontend}, kWriter).accepted,
        "first observation accepted");
  Check(spine.Reduce(PhaseObservation{TitlePhase::Gameplay}, kWriter).accepted,
        "second observation accepted");
  const auto serialized = SerializeTitleStateTrace(
      {"build-1", "media-1", "gap-fixture"}, spine.Read({1}));
  Check(serialized.find("\"record\":\"gap\"") != std::string::npos &&
            serialized.find("\"next_after_resync\":") != std::string::npos &&
            serialized.find("\"snapshot_generation\":") !=
                std::string::npos,
        "bounded trace loss is an explicit resync record");
}

void TestIdentityCannotContainHostDataOrPointers() {
  TraceRead trace;
  bool path_rejected = false;
  try {
    (void)SerializeTitleStateTrace(
        {"/home/user/build", "media-1", "fixture-1"}, trace);
  } catch (const std::invalid_argument&) {
    path_rejected = true;
  }
  bool pointer_rejected = false;
  try {
    (void)SerializeTitleStateTrace(
        {"build-1", "0x7ffc1234", "fixture-1"}, trace);
  } catch (const std::invalid_argument&) {
    pointer_rejected = true;
  }
  Check(path_rejected && pointer_rejected,
        "identity fields refuse private paths and pointer-shaped values");
}

void EmitLedgerFixture() {
  TitleStateSpine spine(kWriter);
  Check(spine.Reduce(PhaseObservation{TitlePhase::Frontend}, kWriter).accepted,
        "fixture phase observation accepted");
  Check(spine
            .Reduce(IdentityObservation{StateDomain::Camera,
                                        DomainIdentity{0x1234}},
                    kWriter)
            .accepted,
        "fixture camera identity accepted");
  Check(spine
            .Reduce(HistoryResetObservation{
                        HistoryResetReason::SourceInvalidated},
                    kWriter)
            .accepted,
        "fixture source invalidation accepted");

  std::cout << SerializeTitleStateTrace(
      {"build-ledger-fixture", "media-ledger-fixture",
       "trace-ledger-parity"},
      spine.Read({}));
}

}  // namespace

int main(int argc, char** argv) {
  if (argc == 2 && std::string_view(argv[1]) == "--emit-ledger-fixture") {
    EmitLedgerFixture();
    return 0;
  }
  if (argc != 1) {
    std::cerr << "usage: " << argv[0] << " [--emit-ledger-fixture]\n";
    return 2;
  }

  TestEnumWireNamesAreCompleteAndStable();
  TestDeterministicEventSerialization();
  TestGapIsExplicitAndCarriesResyncGenerations();
  TestIdentityCannotContainHostDataOrPointers();
  std::cout << "title state trace tests passed\n";
  return 0;
}
