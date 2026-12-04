#include "input_epoch.h"

#include <cstdlib>
#include <iostream>
#include <thread>

namespace {

using namespace thps8::input;

void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "input_epoch_test: " << message << '\n';
    std::exit(1);
  }
}

const SemanticActionState* FindAction(const Snapshot& snapshot,
                                      std::uint32_t id) {
  for (const auto& action : snapshot->semantic_actions) {
    if (action.action.value == id) {
      return &action;
    }
  }
  return nullptr;
}

TickInput TickWithLevel(Tick tick, bool active, std::int32_t value = 1) {
  TickInput input;
  input.tick = tick;
  input.semantic_levels.push_back(
      {.action = ActionId{17}, .value = value, .active = active});
  return input;
}

void ImmutableEpochAndCatchUpEdges() {
  InputEpochTimeline timeline(100, 8);
  const auto press = timeline.Publish(TickWithLevel(100, true));
  Check(press.accepted, "first consecutive tick is accepted");
  Check(press.snapshot == timeline.Current(),
        "every poll in a tick observes the same immutable snapshot");
  const auto* pressed = FindAction(press.snapshot, 17);
  Check(pressed && pressed->active && pressed->pressed && !pressed->released,
        "activation produces exactly one press edge");

  const auto held_one = timeline.Publish(TickWithLevel(101, true));
  const auto held_two = timeline.Publish(TickWithLevel(102, true));
  Check(held_one.accepted && held_two.accepted,
        "multiple simulation ticks can publish during one render catch-up");
  Check(!FindAction(held_one.snapshot, 17)->pressed &&
            !FindAction(held_two.snapshot, 17)->pressed,
        "catch-up ticks do not duplicate a held press edge");

  TickInput release;
  release.tick = 103;  // omission means inactive
  const auto released = timeline.Publish(release);
  const auto* release_edge = FindAction(released.snapshot, 17);
  Check(release_edge && release_edge->released && !release_edge->active,
        "an omitted held action produces one release edge");
  TickInput after_release;
  after_release.tick = 104;
  const auto quiet = timeline.Publish(after_release);
  Check(FindAction(quiet.snapshot, 17) == nullptr,
        "the following tick does not duplicate the release edge");
  Check(press.snapshot->semantic_actions.front().pressed,
        "later ticks cannot mutate an older epoch");

  TickInput short_tap;
  short_tap.tick = 105;
  short_tap.semantic_levels = {{.action = ActionId{21},
                                .active = false,
                                .pressed_latched = true,
                                .released_latched = true}};
  const auto tapped = timeline.Publish(short_tap);
  const auto* tap = FindAction(tapped.snapshot, 21);
  Check(tap && !tap->active && tap->pressed && tap->released,
        "a complete between-tick tap retains both semantic edges");
  TickInput after_tap;
  after_tap.tick = 106;
  const auto tap_quiet = timeline.Publish(after_tap);
  Check(FindAction(tap_quiet.snapshot, 21) == nullptr,
        "latched tap edges appear in exactly one catch-up tick");
}

void DeviceEpochsAndCanonicalHash() {
  InputEpochTimeline first;
  TickInput connect;
  connect.tick = 0;
  connect.semantic_levels = {{.action = ActionId{9}, .value = -22, .active = true},
                             {.action = ActionId{3}, .value = 1, .active = true}};
  connect.device_transitions = {
      {.device = 40, .connected = true, .source_sequence = 7},
      {.device = 8, .connected = true, .source_sequence = 8}};
  connect.contributing_devices = {40, 8};
  connect.replay = {.format_version = 2,
                    .source_sequence_begin = 7,
                    .source_sequence_end = 9,
                    .content_identity_hash = 0xc0117e17,
                    .build_identity_hash = 0xb017d,
                    .rng_state_hash = 0x1234,
                    .async_commit_hash = 0x5678};
  const auto connected = first.Publish(connect);
  Check(connected.accepted && connected.snapshot->device_epoch == 2,
        "each effective connection transition advances the device epoch");
  Check(connected.snapshot->devices[0].device == 8 &&
            connected.snapshot->semantic_actions[0].action.value == 3 &&
            connected.snapshot->contributing_devices[0] == 8,
        "unordered producer sets are canonicalized in the snapshot");

  InputEpochTimeline second;
  TickInput equivalent = connect;
  equivalent.semantic_levels = {connect.semantic_levels[1],
                                connect.semantic_levels[0]};
  equivalent.contributing_devices = {8, 40};
  const auto same = second.Publish(equivalent);
  Check(same.accepted && same.snapshot->deterministic_hash ==
                             connected.snapshot->deterministic_hash,
        "canonical input and replay metadata produce a stable hash");

  TickInput disconnect;
  disconnect.tick = 1;
  disconnect.device_transitions = {
      {.device = 8, .connected = false, .source_sequence = 9}};
  disconnect.replay.source_sequence_begin = 9;
  disconnect.replay.source_sequence_end = 10;
  const auto gone = first.Publish(disconnect);
  Check(gone.accepted && gone.snapshot->device_epoch == 3 &&
            !gone.snapshot->devices[0].connected,
        "disconnect advances and records the connection epoch");
  TickInput reconnect;
  reconnect.tick = 2;
  reconnect.device_transitions = {
      {.device = 8, .connected = true, .source_sequence = 10}};
  reconnect.contributing_devices = {8};
  reconnect.replay.source_sequence_begin = 10;
  reconnect.replay.source_sequence_end = 11;
  const auto back = first.Publish(reconnect);
  Check(back.accepted && back.snapshot->device_epoch == 4 &&
            back.snapshot->devices[0].connection_epoch == 4,
        "reconnect creates a distinct device lifetime epoch");
}

void InvalidTicksAreAtomicAndFailLoud() {
  InputEpochTimeline timeline;
  TickInput valid;
  valid.tick = 0;
  Check(timeline.Publish(valid).accepted, "baseline tick is accepted");
  const auto before = timeline.Current();

  TickInput skipped;
  skipped.tick = 2;
  const auto rejected_tick = timeline.Publish(skipped);
  Check(!rejected_tick.accepted &&
            rejected_tick.diagnostic == DiagnosticCode::TickOutOfOrder &&
            timeline.Current() == before,
        "a skipped tick fails without publishing partial state");

  TickInput duplicate_action;
  duplicate_action.tick = 1;
  duplicate_action.semantic_levels = {
      {.action = ActionId{5}, .active = true},
      {.action = ActionId{5}, .active = false}};
  Check(timeline.Publish(duplicate_action).diagnostic ==
            DiagnosticCode::DuplicateAction,
        "ambiguous semantic levels fail loudly");

  TickInput bad_replay;
  bad_replay.tick = 1;
  bad_replay.replay.source_sequence_begin = 9;
  bad_replay.replay.source_sequence_end = 9;
  Check(timeline.Publish(bad_replay).diagnostic ==
            DiagnosticCode::InvalidReplaySequenceRange,
        "invalid replay sequence coverage fails loudly");

  TickInput disconnected_contributor;
  disconnected_contributor.tick = 1;
  disconnected_contributor.contributing_devices = {99};
  Check(timeline.Publish(disconnected_contributor).diagnostic ==
            DiagnosticCode::ContributorDisconnected,
        "a disconnected producing device cannot enter replay metadata");
  Check(timeline.Current() == before,
        "all validation completes before timeline state is committed");

  InputEpochTimeline devices;
  TickInput connect;
  connect.tick = 0;
  connect.device_transitions = {
      {.device = 7, .connected = true, .source_sequence = 4}};
  connect.replay.source_sequence_begin = 4;
  connect.replay.source_sequence_end = 5;
  Check(devices.Publish(connect).accepted,
        "device sequence fixture is accepted");
  TickInput stale;
  stale.tick = 1;
  stale.device_transitions = {
      {.device = 7, .connected = false, .source_sequence = 4}};
  stale.replay.source_sequence_begin = 4;
  stale.replay.source_sequence_end = 5;
  Check(devices.Publish(stale).diagnostic ==
            DiagnosticCode::DeviceSequenceOutOfOrder,
        "device source ordering remains monotonic across tick boundaries");
}

void BoundedHistoryReportsGapAndResync() {
  InputEpochTimeline timeline(20, 2);
  for (Tick tick = 20; tick != 23; ++tick) {
    TickInput input;
    input.tick = tick;
    Check(timeline.Publish(input).accepted, "history fixture publishes");
  }
  const auto gap = timeline.Read({.next = 1});
  Check(gap.gap.has_value() && gap.gap->requested == 1 &&
            gap.gap->oldest_available == 2 &&
            gap.gap->next_after_resync == 4 &&
            gap.gap->resync_snapshot == timeline.Current() &&
            gap.cursor.next == 4 && gap.snapshots.empty(),
        "eviction is an explicit gap with an immutable latest resync epoch");

  const auto retained = timeline.Read({.next = 2}, 1);
  Check(!retained.gap && retained.snapshots.size() == 1 &&
            retained.snapshots[0]->input_generation == 2 &&
            retained.cursor.next == 3,
        "bounded reads advance a generation cursor without loss");
  Check(timeline.TailCursor().next == 4,
        "tail cursor attaches after the latest published epoch");
}

void WrongWriterCannotPublish() {
  InputEpochTimeline timeline;
  DiagnosticCode diagnostic = DiagnosticCode::None;
  std::thread other([&] {
    TickInput input;
    input.tick = 0;
    diagnostic = timeline.Publish(input).diagnostic;
  });
  other.join();
  Check(diagnostic == DiagnosticCode::WrongWriter && !timeline.Current(),
        "only the simulation owner thread may publish an epoch");
}

}  // namespace

int main() {
  ImmutableEpochAndCatchUpEdges();
  DeviceEpochsAndCanonicalHash();
  InvalidTicksAreAtomicAndFailLoud();
  BoundedHistoryReportsGapAndResync();
  WrongWriterCannotPublish();
  return 0;
}
