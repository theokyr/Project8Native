#include "retail_ui_text_batch.h"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <optional>

namespace {
using thps8::retail_ui::TextBatchThreadGate;
using thps8::retail_ui::TextBatchOwners;
using thps8::retail_ui::TextQuadOwner;

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "retail_ui_text_batch_test: " << message << '\n';
    std::exit(1);
  }
}
void Same(TextQuadOwner actual, TextQuadOwner expected, const char* message) {
  Check(actual.known() && actual.primitive == expected.primitive &&
            actual.draw == expected.draw, message);
}
void Unknown(const TextBatchOwners& owners, uint32_t count, const char* message) {
  for (uint32_t i = 0; i < count; i += 4)
    Check(!owners.Owner(i).known(), message);
}

void MultiplePrimitivesAndActiveSubmit() {
  TextBatchOwners owners;
  owners.Begin(0x1000, 0);
  owners.Finish(8);
  const auto first = owners.Owner(0);
  Check(first.primitive == 0x1000 && first.known(), "first invocation assigned");
  Same(owners.Owner(4), first, "first range has one invocation");
  owners.Begin(0x2000, 8);
  owners.BeforeSubmit(12);
  const auto second = owners.Owner(8);
  Check(second.primitive == 0x2000 && second.known() && second.draw != first.draw,
        "active suffix attributed before draw return");
  Same(owners.Owner(0), first, "prior prefix survives second draw");
  owners.BeforeSubmit(12);
  Same(owners.Owner(8), second, "repeated submit does not change invocation");
  owners.Finish(16);
  Same(owners.Owner(12), second, "return records remaining active suffix");
  Check(!owners.Owner(16).known(), "end offset is excluded");
  Check(!owners.Owner(1).known(), "non-quad offset is excluded");
}

void RepeatedFlushAndPrepare() {
  TextBatchOwners owners;
  owners.Begin(0x3000, 0);
  owners.BeforeSubmit(4);
  const auto owner = owners.Owner(0);
  owners.AfterFlush(0);
  Check(!owners.Owner(0).known(), "flush clears submitted labels");
  owners.BeforeSubmit(8);
  Same(owners.Owner(4), owner, "same draw continues after first flush");
  owners.AfterFlush(0);
  owners.BeforeSubmit(4);
  Same(owners.Owner(0), owner, "same draw continues after second flush");
  // Prepare only sets the guest scratch pointer. It has no tracker event and
  // must not discard this nonzero batch when the following draw appends.
  owners.Finish(4);
  owners.Begin(0x4000, 4);
  owners.Finish(8);
  Same(owners.Owner(0), owner, "nonzero prepare preserves prior owner");
  Check(owners.Owner(4).primitive == 0x4000, "append after prepare has new owner");
  owners.AfterFlush(0);
  owners.AfterFlush(0);
  owners.Begin(0x5000, 0);
  owners.Finish(4);
  Check(owners.Owner(0).primitive == 0x5000, "empty flush allows next draw");
}

void UnknownPrefixAndPointerReuse() {
  TextBatchOwners owners;
  owners.Begin(0x1000, 8);
  owners.Finish(12);
  Unknown(owners, 8, "late attachment does not claim existing prefix");
  const auto first = owners.Owner(8);
  Check(first.known(), "late attachment can claim observed suffix");
  owners.Begin(0x1000, 12);
  owners.Finish(16);
  const auto reused = owners.Owner(12);
  Check(reused.known() && reused.primitive == first.primitive && reused.draw != first.draw,
        "reused primitive address has distinct draw serial");
  owners.BeforeSubmit(16);
  Same(owners.Owner(8), first, "no-active submit preserves observed prefix");
  Same(owners.Owner(12), reused, "no-active submit preserves newest range");
  owners.BeforeSubmit(20);
  Unknown(owners, 20, "unobserved no-active append invalidates labels");
  owners.Begin(0x2000, 20);
  owners.Finish(24);
  Unknown(owners, 20, "unknown prefix stays unknown after resynchronization");
  Check(owners.Owner(20).primitive == 0x2000, "new suffix recovers separately");
}

void InvalidCounts() {
  const TextBatchOwners::Count invalid[] = {
      std::nullopt, 1u, 6u, 1025u, 1028u, std::numeric_limits<uint32_t>::max()};
  for (auto bad : invalid) {
    TextBatchOwners entry;
    entry.Begin(0x1000, bad);
    entry.Finish(4);
    Unknown(entry, 4, "invalid entry cannot assign owner");

    TextBatchOwners submit;
    submit.Begin(0x1000, 0);
    submit.BeforeSubmit(4);
    submit.BeforeSubmit(bad);
    Unknown(submit, 1024, "invalid submit clears all labels");
    submit.Finish(8);
    Unknown(submit, 8, "invalid submit poisons rest of invocation");

    TextBatchOwners finish;
    finish.Begin(0x1000, 0);
    finish.Finish(bad);
    Unknown(finish, 1024, "invalid return cannot expose labels");
    finish.Begin(0x2000, 0);
    finish.Finish(4);
    Check(finish.Owner(0).primitive == 0x2000, "new valid draw recovers");
  }
  TextBatchOwners zero_primitive;
  zero_primitive.Begin(0, 0);
  zero_primitive.Finish(4);
  Unknown(zero_primitive, 4, "zero primitive is not an owner");
}

void RegressionAndFailedFlush() {
  TextBatchOwners owners;
  owners.Begin(0x1000, 0);
  owners.BeforeSubmit(8);
  owners.BeforeSubmit(4);
  Unknown(owners, 8, "unwitnessed count regression clears prefix");
  owners.Finish(12);
  Unknown(owners, 12, "regression invalidates active invocation");
  owners.Begin(0x2000, 12);
  owners.BeforeSubmit(16);
  owners.AfterFlush(4);
  owners.Finish(8);
  Unknown(owners, 16, "nonzero flush return invalidates active invocation");
  owners.Begin(0x3000, 8);
  owners.BeforeSubmit(12);
  owners.AfterFlush(std::nullopt);
  owners.Finish(16);
  Unknown(owners, 16, "unreadable flush return invalidates invocation");
}

void NestedDrawRecovery() {
  TextBatchOwners owners;
  owners.Begin(0x1000, 0);
  owners.BeforeSubmit(4);
  owners.Begin(0x2000, 4);
  owners.BeforeSubmit(8);
  Unknown(owners, 8, "nested draw invalidates batch ownership");
  owners.Finish(8);
  owners.AfterFlush(0);
  owners.BeforeSubmit(4);
  owners.Finish(8);
  Unknown(owners, 8, "outer invocation stays unknown after nested return and flush");
  owners.Begin(0x3000, 8);
  owners.Finish(12);
  Unknown(owners, 8, "nested batch prefix remains unknown");
  Check(owners.Owner(8).primitive == 0x3000, "new top-level draw recovers");
  owners.Finish(12);
  Unknown(owners, 12, "unmatched return invalidates state");
}

void CapacityAndEmptyDraw() {
  TextBatchOwners owners;
  owners.Begin(0x1000, 0);
  owners.BeforeSubmit(1024);
  const auto owner = owners.Owner(0);
  for (uint32_t i = 0; i < 1024; i += 4)
    Same(owners.Owner(i), owner, "full capacity retains all 256 owners");
  Check(!owners.Owner(1024).known(), "capacity endpoint excluded");
  Check(!owners.Owner(std::numeric_limits<uint32_t>::max()).known(),
        "large offset cannot index storage");
  owners.AfterFlush(0);
  owners.Finish(0);
  owners.Begin(0x2000, 0);
  owners.Finish(0);
  Unknown(owners, 1024, "empty or spaces-only draw creates no owners");
}
void AbortAndThreadGate() {
  TextBatchOwners owners;
  owners.Begin(0x1000, 0);
  owners.BeforeSubmit(4);
  owners.Abort();
  Unknown(owners, 4, "unwind discards prior attribution");
  owners.BeforeSubmit(8);
  Unknown(owners, 8, "unwind cannot attribute a future suffix to abandoned draw");
  owners.Begin(0x2000, 8);
  owners.Finish(12);
  Check(owners.Owner(8).primitive == 0x2000, "new draw can recover after unwind");

  TextBatchThreadGate gate;
  Check(!gate.Contended(), "thread gate starts uncontended");
  gate.Observe(7); gate.Observe(7);
  Check(!gate.Contended(), "same writer remains admissible");
  gate.Observe(8); gate.Observe(7);
  Check(gate.Contended(), "second writer poisons attribution permanently");
  TextBatchThreadGate unknown;
  unknown.Observe(0); unknown.Observe(7);
  Check(unknown.Contended(), "unknown writer cannot recover to attribution");
}
}  // namespace

int main() {
  MultiplePrimitivesAndActiveSubmit();
  RepeatedFlushAndPrepare();
  UnknownPrefixAndPointerReuse();
  InvalidCounts();
  RegressionAndFailedFlush();
  NestedDrawRecovery();
  CapacityAndEmptyDraw();
  AbortAndThreadGate();
  std::cout << "retail_ui_text_batch_test: passed\n";
}
