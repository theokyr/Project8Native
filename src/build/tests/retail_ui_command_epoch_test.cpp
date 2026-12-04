#include "retail_ui_command_epoch.h"

#include <cstdlib>
#include <iostream>
#include <limits>

namespace {
using namespace thps8::retail_ui;

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "retail_ui_command_epoch_test: " << message << '\n';
    std::exit(1);
  }
}
ArenaEpoch Ready(UiCommandEpochs& epochs, uint32_t arena, uint32_t slot = 0) {
  const auto token = epochs.BeginReset(arena, slot);
  epochs.FinishReset(token);
  Check(epochs.Current(token), "completed reset creates current epoch");
  return token;
}
UiCommandRecord Record(ArenaEpoch commands, ArenaEpoch clones,
                       uint32_t command = 0x3000) {
  UiCommandRecord record;
  record.command = command;
  record.head = 0x4000;
  record.observation = 19;
  record.commands = commands;
  record.clones = clones;
  record.scope = Status::Complete;
  record.count = 1;
  record.members[0] = {0x4000, {Status::Complete,
      {0x5000, 0x6000, 0x7000, 0x8000, PrimitiveRole::TextShadow, 3}}};
  return record;
}
void Missing(const UiCommandEpochs& epochs, uint32_t command, uint32_t head,
             const char* message) {
  UiCommandRecord out;
  out.generation = 999;
  out.count = 7;
  Check(!epochs.Claim(command, head, out), message);
  Check(out.generation == 0 && out.count == 0, "failed claim clears output");
}

void ResetLifecycleAndRequiredEpochs() {
  UiCommandEpochs epochs;
  Check(!epochs.Current({}) && !epochs.Epoch(0x1000, 0).serial,
        "unseen arena is not current");
  Missing(epochs, 0, 0, "zero claim cannot find default record");
  const auto commands = Ready(epochs, 0x1000);
  auto record = Record(commands, {});
  Check(!epochs.Publish(record), "clone epoch is required");
  const auto clones = Ready(epochs, 0x2000);
  record = Record({}, clones);
  Check(!epochs.Publish(record), "command epoch is required");
  record = Record(commands, clones);
  Check(epochs.Publish(record) != 0, "both epochs admit publication");
  const auto pending = epochs.BeginReset(0x1000, 0);
  Check(!epochs.Current(commands) && !epochs.Current(pending),
        "begin reset invalidates old and pending epochs immediately");
  Missing(epochs, record.command, record.head, "pending reset invalidates records");
  epochs.FinishReset(commands);
  Check(!epochs.Current(commands) && !epochs.Current(pending),
        "stale completion cannot activate pending epoch");
  epochs.FinishReset(pending);
  Check(epochs.Current(pending), "matching completion activates reset");
  const auto abandoned = epochs.BeginReset(0x2000, 0);
  const auto replacement = epochs.BeginReset(0x2000, 0);
  epochs.FinishReset(abandoned);
  Check(!epochs.Current(abandoned) && !epochs.Current(replacement),
        "superseded reset completion stays invalid");
  epochs.FinishReset(replacement);
  Check(epochs.Current(replacement), "replacement reset can complete");
}

void ImmutableClaimsAndAddressReuse() {
  UiCommandEpochs epochs;
  auto commands = Ready(epochs, 0x1000);
  auto clones = Ready(epochs, 0x2000);
  auto record = Record(commands, clones);
  const auto first = epochs.Publish(record);
  Check(first != 0, "first generation assigned");
  record.members[0].original.member.id = 0;
  UiCommandRecord out;
  for (unsigned i = 0; i < 3; ++i) {
    Check(epochs.Claim(0x3000, 0x4000, out) && out.generation == first &&
              out.observation == 19 && out.members[0].original.member.id == 0x7000,
          "repeated claims preserve immutable publication");
    out.members[0].original.member.id = 1;
  }
  Missing(epochs, 0x3000, 0x4004, "head mismatch is not a match");
  Missing(epochs, 0x3004, 0x4000, "command mismatch is not a match");
  clones = Ready(epochs, 0x2000);
  Missing(epochs, 0x3000, 0x4000, "clone slot reuse invalidates prior record");
  const auto second = epochs.Publish(Record(commands, clones));
  Check(second > first, "same pointers after clone reset have new generation");
  commands = Ready(epochs, 0x1000);
  Missing(epochs, 0x3000, 0x4000, "command slot reuse invalidates prior record");
  const auto third = epochs.Publish(Record(commands, clones));
  Check(third > second, "same pointers after command reset have new generation");
  epochs.Cancel(second);
  Check(epochs.Claim(0x3000, 0x4000, out) && out.generation == third,
        "stale cancellation cannot erase replacement generation");
  epochs.Cancel(third);
  Missing(epochs, 0x3000, 0x4000, "cancellation removes exact generation");
  const auto before_invalidate = commands.serial;
  epochs.Invalidate();
  epochs.FinishReset(commands);
  Check(!epochs.Current(commands), "unwind invalidation rejects stale completion");
  commands = Ready(epochs, 0x1000);
  Check(commands.serial > before_invalidate && commands.serial > third,
        "invalidation never reuses token or publication serials");
}

void DuplicatePublicationPoisonsEpoch() {
  UiCommandEpochs epochs;
  auto commands = Ready(epochs, 0x1000);
  const auto clones = Ready(epochs, 0x2000);
  Check(epochs.Publish(Record(commands, clones)) != 0, "publish first command");
  Check(epochs.Publish(Record(commands, clones, 0x3004)) != 0,
        "publish neighboring command in same epoch");
  auto duplicate = Record(commands, clones);
  duplicate.head = 0x4004;
  Check(!epochs.Publish(duplicate), "duplicate live command is not an update");
  Check(!epochs.Current(commands), "duplicate poisons command epoch");
  Missing(epochs, 0x3004, 0x4000, "poison invalidates neighboring records too");
  epochs.FinishReset(commands);
  Check(!epochs.Current(commands), "stale finish cannot revive poisoned epoch");
  Check(!epochs.Publish(Record(commands, clones, 0x3008)),
        "poison blocks further publication until new reset");
  commands = Ready(epochs, 0x1000);
  Check(epochs.Publish(Record(commands, clones)) != 0,
        "new completed reset recovers poisoned arena");
}

void BoundsAndEviction() {
  UiCommandEpochs epochs;
  auto commands = Ready(epochs, 0x1000);
  const auto clones = Ready(epochs, 0x2000);
  auto record = Record(commands, clones);
  record.command = 0;
  Check(!epochs.Publish(record), "null command rejected");
  record = Record(commands, clones);
  record.head = 0;
  Check(!epochs.Publish(record), "null head rejected");
  record = Record(commands, clones);
  record.count = record.members.size() + 1;
  Check(!epochs.Publish(record), "member count overflow rejected");
  record.count = std::numeric_limits<size_t>::max();
  Check(!epochs.Publish(record), "maximal member count rejected");
  for (uint32_t i = 0; i < 8; ++i)
    Check(epochs.Publish(Record(commands, clones, 0x3000 + i * 4)) != 0,
          "bounded table admits eight distinct live publications");
  UiCommandRecord out;
  for (uint32_t i = 0; i < 8; ++i)
    Check(epochs.Claim(0x3000 + i * 4, 0x4000, out),
          "all retained publications remain independently claimable");
  Check(!epochs.Publish(Record(commands, clones, 0x3020)),
        "ninth live publication fails closed instead of evicting tombstone");
  Check(!epochs.Current(commands) && !epochs.Current(clones),
        "record capacity overflow invalidates both epochs");
  for (uint32_t i = 0; i < 9; ++i)
    Missing(epochs, 0x3000 + i * 4, 0x4000,
            "capacity overflow invalidates all old and attempted claims");
  Check(!epochs.Publish(Record(commands, clones)),
        "forgotten live command cannot be republished using old epochs");
  epochs.FinishReset(commands);
  epochs.FinishReset(clones);
  Check(!epochs.Publish(Record(commands, clones)),
        "stale reset completion cannot admit evicted duplicate");
  commands = Ready(epochs, 0x1000);
  Check(!epochs.Publish(Record(commands, clones)),
        "one fresh epoch cannot recover overflow publication");
  const auto fresh_clones = Ready(epochs, 0x2000);
  Check(epochs.Publish(Record(commands, fresh_clones)) != 0,
        "both fresh resets permit recycled command address");
  epochs.Invalidate();
  for (uint32_t i = 0; i < 16; ++i) Ready(epochs, 0x1000 + i * 4);
  Check(!epochs.BeginReset(0x9000, 0).serial,
        "arena table exhaustion rejects new reset");
  Check(!epochs.Epoch(0x1000, 0).serial, "arena exhaustion fails closed globally");
  commands = Ready(epochs, 0x1000);
  Check(!epochs.BeginReset(0, 0).serial && !epochs.Current(commands),
        "null arena reset fails closed");
  commands = Ready(epochs, 0x1000);
  Check(!epochs.BeginReset(0x1000, 8).serial && !epochs.Current(commands),
        "out-of-range slot reset fails closed");
  Ready(epochs, 0x1000, 7);
}

void CaptureAdmissionAndHeldCopies() {
  UiCommandEpochs epochs;
  auto commands = Ready(epochs, 0x1000);
  const auto clones = Ready(epochs, 0x2000);
  Check(!epochs.Live(0) && !epochs.AdmitCapture(0) &&
            !epochs.Live(999) && !epochs.AdmitCapture(999),
        "unknown generations are neither live nor capture eligible");
  const auto first = epochs.Publish(Record(commands, clones));
  Check(first && epochs.Live(first), "published generation is live");
  UiCommandRecord held;
  Check(epochs.Claim(0x3000, 0x4000, held), "claim can be held by caller");
  Check(epochs.AdmitCapture(first), "first capture admitted");
  Check(!epochs.AdmitCapture(first) && epochs.Live(first),
        "repeat capture rejected without invalidating command");
  UiCommandRecord replay;
  Check(epochs.Claim(0x3000, 0x4000, replay) && replay.generation == held.generation &&
            replay.head == held.head && replay.count == held.count &&
            replay.members[0].original.member.id == held.members[0].original.member.id,
        "capture admission preserves replay identity and immutable membership");
  epochs.Cancel(first);
  Check(!epochs.Live(held.generation) && !epochs.AdmitCapture(held.generation),
        "cancellation rejects held copy liveness and capture");
  const auto second = epochs.Publish(Record(commands, clones, 0x3100));
  Check(second > first && epochs.Live(second) && epochs.AdmitCapture(second) &&
            !epochs.AdmitCapture(second),
        "new publication receives independent one-time capture admission");
  Check(epochs.Claim(0x3100, 0x4000, held), "hold next allocation record");
  const auto pending = epochs.BeginReset(0x1000, 0);
  Check(!epochs.Live(held.generation) && !epochs.AdmitCapture(held.generation),
        "begin reset invalidates held generation immediately");
  epochs.FinishReset(pending);
  commands = pending;
  const auto third = epochs.Publish(Record(commands, clones));
  Check(third > second && epochs.Live(third) && epochs.AdmitCapture(third),
        "fresh reset publication can capture again");
  epochs.Cancel(third);
  Check(!epochs.Publish(Record(commands, clones)) && !epochs.Current(commands),
        "cancelled address retains tombstone and cannot be republished before reset");
  epochs.Invalidate();
  Check(!epochs.Live(third) && !epochs.AdmitCapture(third),
        "global invalidation also rejects capture and liveness");
}

void CloneMatching() {
  auto record = Record({}, {});
  auto match = MatchClone(record, 0x4000);
  Check(match.status == Status::Complete && match.member.primitive == 0x5000 &&
            match.member.element == 0x6000 && match.member.id == 0x7000 &&
            match.member.parent == 0x8000 && match.member.index == 3 &&
            match.member.role == PrimitiveRole::TextShadow,
        "clone match preserves full original identity and shadow role");
  record.count = 3;
  record.members[1] = {0x4004, {Status::Complete,
      {0x5004, 0x6004, 0x7004, 0x8004, PrimitiveRole::TextPrimary, 4}}};
  record.members[2] = {0x4008, {Status::Complete,
      {0x5008, 0x6008, 0x7008, 0x8008, PrimitiveRole::Sprite, 0}}};
  Check(MatchClone(record, 0x4004).member.role == PrimitiveRole::TextPrimary &&
            MatchClone(record, 0x4008).member.role == PrimitiveRole::Sprite,
        "primary and sprite roles remain distinct");
  Check(MatchClone(record, 0).status == Status::Missing &&
            MatchClone(record, 0x9999).status == Status::Missing,
        "zero and absent clones are missing");
  record.members[0].original = {};
  Check(MatchClone(record, 0x4000).status == Status::Unavailable,
        "unknown original remains unknown");
  record.scope = Status::Partial;
  match = MatchClone(record, 0x4004);
  Check(match.status == Status::Partial && !match.member.primitive,
        "partial scope cannot leak plausible member attribution");
  record.scope = Status::Complete;
  record.members[0] = record.members[1];
  match = MatchClone(record, 0x4004);
  Check(match.status == Status::Malformed && !match.member.primitive,
        "duplicate clone keys reject even identical original records");
  record.count = record.members.size() + 1;
  Check(MatchClone(record, 0x4008).status == Status::Malformed,
        "clone matching bounds count before reading array");
  record.count = 0;
  Check(MatchClone(record, 0x4008).status == Status::Missing,
        "empty scope ignores stale storage beyond count");
}
}  // namespace

int main() {
  ResetLifecycleAndRequiredEpochs();
  ImmutableClaimsAndAddressReuse();
  DuplicatePublicationPoisonsEpoch();
  BoundsAndEviction();
  CaptureAdmissionAndHeldCopies();
  CloneMatching();
  std::cout << "retail UI command epoch tests passed\n";
}
