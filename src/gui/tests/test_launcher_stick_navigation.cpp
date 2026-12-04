#include "../src/launcher_stick_navigation.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string_view>

namespace {

void Check(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "launcher_stick_navigation_test: " << message << '\n';
    std::exit(1);
  }
}

using namespace thps;

bool Emits(const std::optional<LauncherNavigationEvent>& event,
           LauncherStickDeviceId device,
           LauncherNavigationDirection direction) {
  return event == LauncherNavigationEvent{device, direction};
}

LauncherStickNavigationPolicy::TimePoint At(std::int64_t milliseconds) {
  return LauncherStickNavigationPolicy::TimePoint{
      std::chrono::milliseconds{milliseconds}};
}

void OwnershipIsExplicitAndConnectionIsInert() {
  LauncherStickNavigationPolicy policy;
  Check(!policy.ObserveLeftAxis(7, LauncherStickAxis::Horizontal, 32767),
        "an unknown current-process device cannot navigate");
  policy.ConnectGamepad(0);
  Check(!policy.ObserveLeftAxis(0, LauncherStickAxis::Vertical, 32767),
        "the invalid zero device identity is never admitted");

  policy.ConnectGamepad(7);
  Check(!policy.ObserveLeftAxis(7, LauncherStickAxis::Horizontal, 0),
        "connection alone does not invent a navigation step");
  Check(!policy.ObserveLeftAxis(7, static_cast<LauncherStickAxis>(99), 32767),
        "an invalid axis is fail-closed and does not mutate stick state");
  Check(Emits(policy.ObserveLeftAxis(
                  7, LauncherStickAxis::Horizontal, 32767),
              7, LauncherNavigationDirection::Right),
        "an admitted device can navigate");

  policy.ConnectGamepad(7);
  Check(!policy.ObserveLeftAxis(7, LauncherStickAxis::Horizontal, 32767),
        "a duplicate connection preserves the held-direction latch");
  Check(!policy.DisconnectGamepad(99) && policy.DisconnectGamepad(7) &&
            !policy.DisconnectGamepad(7),
        "disconnect removes exactly one admitted device");
  policy.ConnectGamepad(7);
  Check(Emits(policy.ObserveLeftAxis(
                  7, LauncherStickAxis::Horizontal, 32767),
              7, LauncherNavigationDirection::Right),
        "reconnection begins with clean centered state");
}

void ThresholdsAreExactAndHysteretic() {
  constexpr auto engage =
      static_cast<std::int16_t>(LauncherStickNavigationPolicy::kEngageThreshold);
  constexpr auto below_engage = static_cast<std::int16_t>(engage - 1);
  constexpr auto release =
      static_cast<std::int16_t>(LauncherStickNavigationPolicy::kReleaseThreshold);
  constexpr auto above_release = static_cast<std::int16_t>(release + 1);

  LauncherStickNavigationPolicy policy;
  policy.ConnectGamepad(1);
  Check(!policy.ObserveLeftAxis(1, LauncherStickAxis::Horizontal,
                                below_engage),
        "one count below engage is inert");
  Check(Emits(policy.ObserveLeftAxis(
                  1, LauncherStickAxis::Horizontal, engage),
              1, LauncherNavigationDirection::Right),
        "the exact engage threshold emits one step");
  Check(!policy.ObserveLeftAxis(1, LauncherStickAxis::Horizontal, 32767) &&
            !policy.ObserveLeftAxis(1, LauncherStickAxis::Horizontal,
                                    above_release) &&
            !policy.ObserveLeftAxis(1, LauncherStickAxis::Horizontal, engage),
        "a held direction and hysteresis-band jitter never refire");
  Check(!policy.ObserveLeftAxis(1, LauncherStickAxis::Horizontal, release),
        "the exact release threshold rearms without firing");
  Check(Emits(policy.ObserveLeftAxis(
                  1, LauncherStickAxis::Horizontal, engage),
              1, LauncherNavigationDirection::Right),
        "a rearmed stick emits on its next excursion");
  Check(!policy.ObserveLeftAxis(1, LauncherStickAxis::Horizontal, 0) &&
            Emits(policy.ObserveLeftAxis(
                      1, LauncherStickAxis::Horizontal, engage),
                  1, LauncherNavigationDirection::Right),
        "centering also rearms exactly once");
}

void EveryDirectionAndSignedExtremeAreHandled() {
  constexpr auto engage =
      static_cast<std::int16_t>(LauncherStickNavigationPolicy::kEngageThreshold);
  constexpr auto release =
      static_cast<std::int16_t>(LauncherStickNavigationPolicy::kReleaseThreshold);
  struct Case {
    LauncherStickAxis axis;
    std::int16_t engage_value;
    std::int16_t release_value;
    LauncherNavigationDirection direction;
  };
  constexpr std::array cases{
      Case{LauncherStickAxis::Vertical, static_cast<std::int16_t>(-engage),
           static_cast<std::int16_t>(-release),
           LauncherNavigationDirection::Up},
      Case{LauncherStickAxis::Vertical, engage, release,
           LauncherNavigationDirection::Down},
      Case{LauncherStickAxis::Horizontal, static_cast<std::int16_t>(-engage),
           static_cast<std::int16_t>(-release),
           LauncherNavigationDirection::Left},
      Case{LauncherStickAxis::Horizontal, engage, release,
           LauncherNavigationDirection::Right},
  };

  LauncherStickDeviceId device = 10;
  for (const Case& test : cases) {
    LauncherStickNavigationPolicy policy;
    policy.ConnectGamepad(device);
    Check(Emits(policy.ObserveLeftAxis(
                    device, test.axis, test.engage_value),
                device, test.direction),
          "all four directions engage at the exact symmetric threshold");
    Check(!policy.ObserveLeftAxis(device, test.axis, test.release_value) &&
              Emits(policy.ObserveLeftAxis(
                        device, test.axis, test.engage_value),
                    device, test.direction),
          "all four directions release and rearm at the exact symmetric threshold");
    ++device;
  }

  LauncherStickNavigationPolicy negative_extreme;
  negative_extreme.ConnectGamepad(20);
  Check(Emits(negative_extreme.ObserveLeftAxis(
                  20, LauncherStickAxis::Horizontal, -32768),
              20, LauncherNavigationDirection::Left),
        "the signed-negative extreme is widened before magnitude calculation");

  struct ReversalCase {
    LauncherStickAxis owned_axis;
    LauncherStickAxis orthogonal_axis;
    std::int16_t first_value;
    std::int16_t opposite_value;
    LauncherNavigationDirection first_direction;
    LauncherNavigationDirection opposite_direction;
  };
  constexpr std::array reversals{
      ReversalCase{LauncherStickAxis::Horizontal, LauncherStickAxis::Vertical,
                   engage, static_cast<std::int16_t>(-engage),
                   LauncherNavigationDirection::Right,
                   LauncherNavigationDirection::Left},
      ReversalCase{LauncherStickAxis::Horizontal, LauncherStickAxis::Vertical,
                   static_cast<std::int16_t>(-engage), engage,
                   LauncherNavigationDirection::Left,
                   LauncherNavigationDirection::Right},
      ReversalCase{LauncherStickAxis::Vertical, LauncherStickAxis::Horizontal,
                   engage, static_cast<std::int16_t>(-engage),
                   LauncherNavigationDirection::Down,
                   LauncherNavigationDirection::Up},
      ReversalCase{LauncherStickAxis::Vertical, LauncherStickAxis::Horizontal,
                   static_cast<std::int16_t>(-engage), engage,
                   LauncherNavigationDirection::Up,
                   LauncherNavigationDirection::Down},
  };

  device = 21;
  for (const ReversalCase& test : reversals) {
    LauncherStickNavigationPolicy policy;
    policy.ConnectGamepad(device);
    Check(!policy.ObserveLeftAxis(device, test.orthogonal_axis, release) &&
              Emits(policy.ObserveLeftAxis(device, test.owned_axis,
                                           test.first_value),
                    device, test.first_direction) &&
              Emits(policy.ObserveLeftAxis(device, test.owned_axis,
                                           test.opposite_value),
                    device, test.opposite_direction),
          "every owned axis may reverse directly when the orthogonal axis is released");
    ++device;
  }
}

void DiagonalCenteringNeverPromotesCachedAxes() {
  LauncherStickNavigationPolicy horizontal_first;
  horizontal_first.ConnectGamepad(30);
  Check(Emits(horizontal_first.ObserveLeftAxis(
                  30, LauncherStickAxis::Horizontal, 24000),
              30, LauncherNavigationDirection::Right) &&
            !horizontal_first.ObserveLeftAxis(
                30, LauncherStickAxis::Vertical, -32768),
        "a diagonal excursion retains its first horizontal owner");
  Check(!horizontal_first.ObserveLeftAxis(
            30, LauncherStickAxis::Horizontal, 0) &&
            !horizontal_first.ObserveLeftAxis(
                30, LauncherStickAxis::Vertical, -24000) &&
            !horizontal_first.ObserveLeftAxis(
                30, LauncherStickAxis::Vertical, 0),
        "X-first centering and diagonal jitter emit no cached vertical step");
  Check(Emits(horizontal_first.ObserveLeftAxis(
                  30, LauncherStickAxis::Vertical, -24000),
              30, LauncherNavigationDirection::Up),
        "a fresh excursion works after both axes have released");

  LauncherStickNavigationPolicy vertical_first;
  vertical_first.ConnectGamepad(31);
  Check(Emits(vertical_first.ObserveLeftAxis(
                  31, LauncherStickAxis::Horizontal, 24000),
              31, LauncherNavigationDirection::Right) &&
            !vertical_first.ObserveLeftAxis(
                31, LauncherStickAxis::Vertical, -32768),
        "the opposite centering permutation begins from the same diagonal");
  Check(!vertical_first.ObserveLeftAxis(
            31, LauncherStickAxis::Vertical, 0) &&
            !vertical_first.ObserveLeftAxis(
                31, LauncherStickAxis::Horizontal, 15000) &&
            !vertical_first.ObserveLeftAxis(
                31, LauncherStickAxis::Horizontal, 0),
        "Y-first centering and hysteresis-band jitter emit no phantom step");
  Check(Emits(vertical_first.ObserveLeftAxis(
                  31, LauncherStickAxis::Horizontal, -24000),
              31, LauncherNavigationDirection::Left),
        "the Y-first path also rearms only after both axes release");

  LauncherStickNavigationPolicy blocked_reversal;
  blocked_reversal.ConnectGamepad(32);
  Check(Emits(blocked_reversal.ObserveLeftAxis(
                  32, LauncherStickAxis::Vertical, 24000),
              32, LauncherNavigationDirection::Down) &&
            !blocked_reversal.ObserveLeftAxis(
                32, LauncherStickAxis::Horizontal, 24000) &&
            !blocked_reversal.ObserveLeftAxis(
                32, LauncherStickAxis::Vertical, -24000) &&
            !blocked_reversal.ObserveLeftAxis(
                32, LauncherStickAxis::Horizontal, 0),
        "an orthogonal center event cannot promote a cached owned-axis reversal");
  Check(!blocked_reversal.ObserveLeftAxis(
            32, LauncherStickAxis::Vertical, 0) &&
            Emits(blocked_reversal.ObserveLeftAxis(
                      32, LauncherStickAxis::Vertical, -24000),
                  32, LauncherNavigationDirection::Up),
        "a blocked diagonal reversal requires full release and a fresh excursion");
}

void DevicesRemainIndependent() {
  LauncherStickNavigationPolicy policy;
  policy.ConnectGamepad(40);
  policy.ConnectGamepad(50);
  Check(Emits(policy.ObserveLeftAxis(
                  40, LauncherStickAxis::Vertical, 32767),
              40, LauncherNavigationDirection::Down) &&
            Emits(policy.ObserveLeftAxis(
                      50, LauncherStickAxis::Vertical, -32768),
                  50, LauncherNavigationDirection::Up),
        "two connected pads own independent direction latches");
  Check(!policy.ObserveLeftAxis(40, LauncherStickAxis::Vertical, 32767) &&
            !policy.ObserveLeftAxis(50, LauncherStickAxis::Vertical, -32768),
        "neither held pad refires");
  Check(policy.DisconnectGamepad(40) &&
            !policy.ObserveLeftAxis(40, LauncherStickAxis::Vertical, 0) &&
            !policy.ObserveLeftAxis(50, LauncherStickAxis::Vertical, -32768),
        "disconnecting one pad neither admits it nor rearms the other");
  Check(!policy.ObserveLeftAxis(50, LauncherStickAxis::Vertical, 0) &&
            Emits(policy.ObserveLeftAxis(
                      50, LauncherStickAxis::Vertical, 32767),
                  50, LauncherNavigationDirection::Down),
        "the surviving pad rearms and reverses independently");
}

void RepeatDelayAndCadenceAreExactAndBounded() {
  LauncherStickNavigationPolicy policy;
  policy.ConnectGamepad(60);
  Check(Emits(policy.ObserveLeftAxis(
                  60, LauncherStickAxis::Vertical, 32767, At(100)),
              60, LauncherNavigationDirection::Down),
        "the first excursion emits immediately with its producing device");
  Check(!policy.PollRepeat(At(499)),
        "repeat remains idle one millisecond before the initial deadline");
  Check(Emits(policy.PollRepeat(At(500)), 60,
              LauncherNavigationDirection::Down),
        "repeat emits at the exact initial deadline");
  Check(!policy.PollRepeat(At(599)),
        "repeat remains idle one millisecond before the cadence deadline");
  Check(Emits(policy.PollRepeat(At(600)), 60,
              LauncherNavigationDirection::Down),
        "repeat emits at the exact cadence deadline");

  Check(Emits(policy.PollRepeat(At(2000)), 60,
              LauncherNavigationDirection::Down) &&
            !policy.PollRepeat(At(2000)) && !policy.PollRepeat(At(2099)) &&
            Emits(policy.PollRepeat(At(2100)), 60,
                  LauncherNavigationDirection::Down),
        "a delayed poll emits once and rebases without a catch-up burst");
}

void CenterAndJitterHaveDeliberateRepeatSemantics() {
  LauncherStickNavigationPolicy policy;
  policy.ConnectGamepad(61);
  Check(Emits(policy.ObserveLeftAxis(
                  61, LauncherStickAxis::Horizontal, 24000, At(100)),
              61, LauncherNavigationDirection::Right) &&
            !policy.ObserveLeftAxis(
                61, LauncherStickAxis::Horizontal, 30000, At(250)) &&
            Emits(policy.PollRepeat(At(500)), 61,
                  LauncherNavigationDirection::Right),
        "held-direction jitter does not postpone the original repeat deadline");

  Check(!policy.ObserveLeftAxis(
            61, LauncherStickAxis::Horizontal, 0, At(510)) &&
            !policy.PollRepeat(At(5000)),
        "centering cancels every future repeat for that excursion");
  Check(Emits(policy.ObserveLeftAxis(
                  61, LauncherStickAxis::Horizontal, 24000, At(5000)),
              61, LauncherNavigationDirection::Right) &&
            !policy.PollRepeat(At(5399)) &&
            Emits(policy.PollRepeat(At(5400)), 61,
                  LauncherNavigationDirection::Right),
        "a fresh post-center excursion receives a fresh initial delay");
}

void DirectionalReleaseCancelsWithoutPromotingADiagonal() {
  LauncherStickNavigationPolicy policy;
  policy.ConnectGamepad(65);
  Check(Emits(policy.ObserveLeftAxis(
                  65, LauncherStickAxis::Horizontal, 24000, At(100)),
              65, LauncherNavigationDirection::Right) &&
            !policy.ObserveLeftAxis(
                65, LauncherStickAxis::Vertical, -30000, At(200)) &&
            !policy.ObserveLeftAxis(
                65, LauncherStickAxis::Horizontal,
                static_cast<std::int16_t>(
                    LauncherStickNavigationPolicy::kReleaseThreshold),
                At(250)) &&
            !policy.PollRepeat(At(1000)),
        "releasing the owned component cancels repeat while the diagonal latch remains");
  Check(!policy.ObserveLeftAxis(
            65, LauncherStickAxis::Vertical, -30000, At(1100)) &&
            !policy.PollRepeat(At(2000)),
        "a cached orthogonal component is never promoted into repeat ownership");
  Check(!policy.ObserveLeftAxis(
            65, LauncherStickAxis::Vertical, 0, At(2100)) &&
            Emits(policy.ObserveLeftAxis(
                      65, LauncherStickAxis::Vertical, -24000, At(2200)),
                  65, LauncherNavigationDirection::Up),
        "the orthogonal direction becomes eligible only after full release and a fresh excursion");
}

void ReversalResetsTheInitialDelay() {
  LauncherStickNavigationPolicy policy;
  policy.ConnectGamepad(62);
  Check(Emits(policy.ObserveLeftAxis(
                  62, LauncherStickAxis::Horizontal, 24000, At(100)),
              62, LauncherNavigationDirection::Right) &&
            Emits(policy.ObserveLeftAxis(
                      62, LauncherStickAxis::Horizontal, -24000, At(400)),
                  62, LauncherNavigationDirection::Left),
        "a direct reversal emits immediately");
  Check(!policy.PollRepeat(At(799)) &&
            Emits(policy.PollRepeat(At(800)), 62,
                  LauncherNavigationDirection::Left),
        "a reversal cancels the old deadline and starts a new initial delay");
}

void DisconnectAndReconnectResetRepeatState() {
  LauncherStickNavigationPolicy policy;
  policy.ConnectGamepad(63);
  Check(Emits(policy.ObserveLeftAxis(
                  63, LauncherStickAxis::Vertical, -24000, At(100)),
              63, LauncherNavigationDirection::Up) &&
            policy.DisconnectGamepad(63) && !policy.PollRepeat(At(500)),
        "disconnect cancels a pending repeat");

  policy.ConnectGamepad(63);
  Check(!policy.PollRepeat(At(1000)) &&
            Emits(policy.ObserveLeftAxis(
                      63, LauncherStickAxis::Vertical, -24000, At(1000)),
                  63, LauncherNavigationDirection::Up) &&
            !policy.PollRepeat(At(1399)) &&
            Emits(policy.PollRepeat(At(1400)), 63,
                  LauncherNavigationDirection::Up),
        "reconnect begins centered and a new excursion gets a fresh delay");
}

void LatestProducingDeviceOwnsRepeat() {
  LauncherStickNavigationPolicy policy;
  policy.ConnectGamepad(70);
  policy.ConnectGamepad(71);
  Check(Emits(policy.ObserveLeftAxis(
                  70, LauncherStickAxis::Vertical, 24000, At(100)),
              70, LauncherNavigationDirection::Down) &&
            Emits(policy.ObserveLeftAxis(
                      71, LauncherStickAxis::Horizontal, -24000, At(300)),
                  71, LauncherNavigationDirection::Left),
        "a later excursion transfers repeat ownership to its producing pad");
  Check(!policy.PollRepeat(At(500)) && !policy.PollRepeat(At(699)) &&
            Emits(policy.PollRepeat(At(700)), 71,
                  LauncherNavigationDirection::Left),
        "ownership transfer cancels the old deadline and resets the new one");
  Check(!policy.ObserveLeftAxis(
            71, LauncherStickAxis::Horizontal, 0, At(710)) &&
            !policy.PollRepeat(At(5000)),
        "releasing the repeat owner does not resurrect another held pad");

  Check(!policy.ObserveLeftAxis(
            70, LauncherStickAxis::Vertical, 0, At(5000)) &&
            Emits(policy.ObserveLeftAxis(
                      70, LauncherStickAxis::Vertical, 24000, At(5100)),
                  70, LauncherNavigationDirection::Down) &&
            !policy.PollRepeat(At(5499)) &&
            Emits(policy.PollRepeat(At(5500)), 70,
                  LauncherNavigationDirection::Down),
        "the previous pad must rearm before it can own repeat again");
}

LauncherScrollPolicy::TimePoint ScrollAt(std::int64_t milliseconds) {
  return LauncherScrollPolicy::TimePoint{
      std::chrono::milliseconds{milliseconds}};
}

void RightStickScrollIsAnalogueAndBounded() {
  LauncherScrollPolicy scroll;
  scroll.ObserveRightVertical(5, 32767);
  Check(scroll.Poll(ScrollAt(0)) == 0.0f,
        "an unadmitted device cannot scroll");
  scroll.ConnectGamepad(0);
  scroll.ObserveRightVertical(0, 32767);
  Check(scroll.Poll(ScrollAt(10)) == 0.0f,
        "the invalid zero device is never admitted");
  scroll.ConnectGamepad(5);

  Check(scroll.Poll(ScrollAt(100)) == 0.0f,
        "a centred stick scrolls nothing");
  scroll.ObserveRightVertical(5, 8000);
  Check(scroll.Poll(ScrollAt(116)) == 0.0f && scroll.Poll(ScrollAt(132)) == 0.0f,
        "the deadzone edge is exclusive");

  scroll.ObserveRightVertical(5, 32767);
  Check(scroll.Poll(ScrollAt(200)) == 0.0f,
        "the first poll after engagement only starts the clock");
  const float full = scroll.Poll(ScrollAt(216));
  Check(full > 17.0f && full < 18.0f,
        "full deflection moves kMaxSpeed * 16 ms (about 17.6 dp)");

  scroll.ObserveRightVertical(5, -32767);
  const float up = scroll.Poll(ScrollAt(232));
  Check(up < 0.0f && -up > 17.0f, "pushing up scrolls up, symmetrically");
  scroll.ObserveRightVertical(5, -32768);
  Check(scroll.Poll(ScrollAt(248)) < 0.0f,
        "the signed extreme is handled without overflow");

  scroll.ObserveRightVertical(5, 16000);
  const float half = scroll.Poll(ScrollAt(264));
  Check(half > 0.0f && half < full * 0.5f,
        "a half deflection scrolls well under half speed (squared response)");

  scroll.ObserveRightVertical(5, 32767);
  (void)scroll.Poll(ScrollAt(280));
  const float stalled = scroll.Poll(ScrollAt(10000));
  Check(stalled > 0.0f && stalled < 56.0f,
        "a stalled loop is clamped to one 50 ms step, not a giant jump");
  Check(scroll.Poll(ScrollAt(9000)) == 0.0f,
        "a clock that goes backwards produces no movement");

  scroll.ObserveRightVertical(5, 0);
  Check(scroll.Poll(ScrollAt(10100)) == 0.0f, "release stops at once");
  scroll.ObserveRightVertical(5, 32767);
  Check(scroll.Poll(ScrollAt(20000)) == 0.0f,
        "re-engaging after idle does not integrate the idle gap");
}

void RightStickDevicesAreIndependent() {
  LauncherScrollPolicy scroll;
  scroll.ConnectGamepad(1);
  scroll.ConnectGamepad(2);
  scroll.ConnectGamepad(1);
  scroll.ObserveRightVertical(1, 12000);
  scroll.ObserveRightVertical(2, -32767);
  (void)scroll.Poll(ScrollAt(0));
  Check(scroll.Poll(ScrollAt(16)) < 0.0f,
        "the pad deflected furthest drives the scroll");
  Check(scroll.DisconnectGamepad(2) && !scroll.DisconnectGamepad(2),
        "disconnect removes exactly one device");
  scroll.ObserveRightVertical(1, 12000);
  (void)scroll.Poll(ScrollAt(100));
  Check(scroll.Poll(ScrollAt(116)) > 0.0f,
        "the remaining pad keeps working after the other leaves");
  Check(scroll.DisconnectGamepad(1), "last pad leaves");
  Check(scroll.Poll(ScrollAt(200)) == 0.0f, "no pads, no scrolling");
}

}  // namespace

int main() {
  RightStickScrollIsAnalogueAndBounded();
  RightStickDevicesAreIndependent();
  OwnershipIsExplicitAndConnectionIsInert();
  ThresholdsAreExactAndHysteretic();
  EveryDirectionAndSignedExtremeAreHandled();
  DiagonalCenteringNeverPromotesCachedAxes();
  DevicesRemainIndependent();
  RepeatDelayAndCadenceAreExactAndBounded();
  CenterAndJitterHaveDeliberateRepeatSemantics();
  DirectionalReleaseCancelsWithoutPromotingADiagonal();
  ReversalResetsTheInitialDelay();
  DisconnectAndReconnectResetRepeatState();
  LatestProducingDeviceOwnsRepeat();
  return 0;
}
