#include "native_renderer/stream_measurement.h"
#include <cstdlib>
#include <iostream>
#include <limits>

using namespace thps::native_renderer;
using namespace std::chrono_literals;
using Time = StreamMeasurement::Time;

static Time at(std::chrono::milliseconds value) { return Time{} + value; }
static void check(bool value, const char* message) {
    if(!value) { std::cerr << message << '\n'; std::exit(1); }
}
template<class F> static void rejects(F&& action, const char* message) {
    bool rejected = false;
    try { action(); } catch(const Error&) { rejected = true; }
    check(rejected, message);
}
static void first_presentation(StreamMeasurement& policy) {
    policy.begin_frame(at(0ms));
    policy.close_frame(at(1s));
    policy.presented(at(2s));
    check(!policy.complete_frame(at(2s)), "first presentation starts, not completes, measurement");
}

int main() {
    // Acquisition and priming time must never contribute to native duration.
    StreamMeasurement primer(10s, 60s, 5s);
    rejects([&] { primer.start_time(); }, "start unavailable before native presentation");
    rejects([&] { primer.end_time(); }, "end unavailable before native presentation");
    primer.begin_frame(at(0ms));
    primer.close_frame(at(50s));
    rejects([&] { primer.complete_frame(at(70s)); }, "unpresented first frame requires explicit priming");
    check(!primer.complete_frame(at(70s), true) && !primer.started() && primer.presentations() == 0,
          "closed exposure primer is excluded even when rendering exceeds acquisition time");
    primer.begin_frame(at(70s));
    primer.close_frame(at(120s));
    primer.presented(at(140s));
    rejects([&] { primer.complete_frame(at(140s), true); }, "presented native frame cannot be labeled priming");
    check(primer.start_time() == at(140s) && primer.end_time() == at(150s),
          "clock starts at actual first native presentation");
    check(!primer.complete_frame(at(140s)) && primer.presentations() == 1,
          "primer does not increment native presentation count");
    primer.begin_frame(at(140s));
    check(primer.frame_deadline() == at(155s), "drain grace caps acquisition beyond measurement end");
    primer.close_frame(at(151s));
    primer.presented(at(154s));
    check(primer.complete_frame(at(155s)) && primer.finished() && primer.presentations() == 2,
          "frame requested before expiry completes within separate grace");
    rejects([&] { primer.begin_frame(at(155s)); }, "finished stream cannot arm another frame");
    rejects([&] { primer.complete_frame(at(155s)); }, "completion is not repeatable");

    // Duration expiry while receiving is not itself a successful termination.
    StreamMeasurement partial(10s, 30s, 5s);
    first_presentation(partial);
    partial.begin_frame(at(3s));
    check(partial.frame_deadline() == at(17s), "duration end is not the receive deadline");
    rejects([&] { partial.complete_frame(at(13s)); }, "elapsed duration cannot certify a missing close");
    rejects([&] { partial.presented(at(13s)); }, "missing close cannot be replaced by a presentation");
    partial.close_frame(at(14s));
    partial.presented(at(15s));
    check(partial.complete_frame(at(15s)), "same already requested frame may finish after duration expiry");

    StreamMeasurement acquisition(10s, 3s, 20s);
    first_presentation(acquisition);
    acquisition.begin_frame(at(3s));
    check(acquisition.frame_deadline() == at(6s), "short acquisition timeout remains independent");
    rejects([&] { acquisition.close_frame(at(6001ms)); }, "missing packets are not granted the whole duration");

    // A valid close ends acquisition; renderer work is governed by drain grace.
    StreamMeasurement render(10s, 3s, 5s);
    first_presentation(render);
    render.begin_frame(at(3s));
    render.close_frame(at(6s));
    render.presented(at(12s));
    check(render.complete_frame(at(13s)), "closed frame rendering may exceed acquisition deadline");

    // Disk IO crossing the deadline cannot inflate the presentation interval.
    StreamMeasurement io(10s, 30s, 5s);
    first_presentation(io);
    io.begin_frame(at(3s));
    io.close_frame(at(10s));
    io.presented(at(11999ms));
    check(!io.complete_frame(at(13s)), "artifact IO does not turn an early presentation into duration coverage");
    io.begin_frame(at(13s));
    io.close_frame(at(14s));
    io.presented(at(15s));
    check(io.complete_frame(at(16s)) && io.presentations() == 3,
          "one subsequent boundary presentation can complete within remaining grace");

    StreamMeasurement late_close(10s, 30s, 5s);
    first_presentation(late_close);
    late_close.begin_frame(at(3s));
    rejects([&] { late_close.close_frame(at(17001ms)); }, "close beyond completion grace fails");
    StreamMeasurement late_present(10s, 30s, 5s);
    first_presentation(late_present);
    late_present.begin_frame(at(3s));
    late_present.close_frame(at(4s));
    rejects([&] { late_present.presented(at(17001ms)); }, "presentation beyond completion grace fails");
    StreamMeasurement late_write(10s, 30s, 5s);
    first_presentation(late_write);
    late_write.begin_frame(at(3s));
    late_write.close_frame(at(4s));
    late_write.presented(at(12s));
    rejects([&] { late_write.complete_frame(at(17001ms)); }, "artifact writing cannot extend the drain bound");
    StreamMeasurement exact_grace(10s, 30s, 5s);
    first_presentation(exact_grace);
    exact_grace.begin_frame(at(3s));
    exact_grace.close_frame(at(17s));
    exact_grace.presented(at(17s));
    check(exact_grace.complete_frame(at(17s)), "exact close, presentation and grace boundary is inclusive");

    StreamMeasurement order(10s, 30s, 5s);
    rejects([&] { order.frame_deadline(); }, "no receive deadline without a request");
    rejects([&] { order.close_frame(at(0ms)); }, "unsolicited close rejected");
    order.begin_frame(at(1s));
    rejects([&] { order.begin_frame(at(2s)); }, "overlapping requested frames rejected");
    rejects([&] { order.close_frame(at(0ms)); }, "backdated close rejected");
    order.close_frame(at(2s));
    rejects([&] { order.close_frame(at(3s)); }, "duplicate close rejected");
    order.presented(at(3s));
    rejects([&] { order.presented(at(4s)); }, "duplicate presentation rejected");
    rejects([&] { order.complete_frame(at(2s)); }, "backdated artifact completion rejected");
    check(!order.complete_frame(at(4s)), "valid chronology remains accepted");
    order.begin_frame(at(5s));
    order.close_frame(at(6s));
    rejects([&] { order.complete_frame(at(14s)); }, "unpresented frame after measurement start is not a primer");
    rejects([&] { order.complete_frame(at(14s), true); }, "explicit priming cannot hide an unpresented measured frame");

    for(const auto duration : {0s, -1s, 601s})
        rejects([&] { StreamMeasurement bad(duration, 30s, 5s); }, "invalid duration rejected");
    for(const auto acquisition_limit : {0s, -1s, 601s})
        rejects([&] { StreamMeasurement bad(10s, acquisition_limit, 5s); }, "invalid acquisition timeout rejected");
    for(const auto grace : {0s, -1s, 121s})
        rejects([&] { StreamMeasurement bad(10s, 30s, grace); }, "invalid completion grace rejected");
    StreamMeasurement overflow(10s, 30s, 5s);
    rejects([&] { overflow.begin_frame(Time::max()); }, "clock overflow rejected");
    StreamMeasurement end_overflow(10s, 30s, 5s);
    end_overflow.begin_frame(Time::max() - 40s);
    end_overflow.close_frame(Time::max() - 10s);
    rejects([&] { end_overflow.presented(Time::max() - 9s); }, "measurement end cannot wrap into the past");
    StreamMeasurement grace_overflow(10s, 30s, 5s);
    grace_overflow.begin_frame(Time::max() - 40s);
    grace_overflow.close_frame(Time::max() - 13s);
    rejects([&] { grace_overflow.presented(Time::max() - 12s); }, "completion grace cannot wrap into the past");

    const StreamArtifactPolicy legacy(std::nullopt, false, false);
    const StreamArtifactPolicy legacy_all(std::nullopt, true, false);
    const StreamArtifactPolicy measured(2, false, true);
    const StreamArtifactPolicy bounded(3, false, false);
    for(uint64_t ordinal : {uint64_t(0), uint64_t(1), uint64_t(2), uint64_t(3),
                           uint64_t(64), std::numeric_limits<uint64_t>::max()}) {
        check(legacy.archive(ordinal) == (ordinal == 0) && legacy.execution(ordinal),
              "absent sample count preserves legacy frame-count artifact behavior");
        check(legacy_all.archive(ordinal) && legacy_all.execution(ordinal),
              "legacy archive-all remains available outside measurement");
        check(measured.archive(ordinal) == (ordinal < 2) && measured.execution(ordinal) == (ordinal < 2),
              "one bounded selector retains the primer and first native cohort only");
        check(bounded.archive(ordinal) == (ordinal < 3) && bounded.execution(ordinal) == (ordinal < 3),
              "explicit nonmeasurement sample count remains bounded");
    }
    for(const uint32_t count : {0u, 65u, std::numeric_limits<uint32_t>::max()})
        rejects([&] { StreamArtifactPolicy bad(count, false, false); }, "invalid sample count rejected");
    for(const auto count : {std::optional<uint32_t>{}, std::optional<uint32_t>{1}, std::optional<uint32_t>{3}})
        rejects([&] { StreamArtifactPolicy bad(count, false, true); }, "measurement requires exactly two explicit samples");
    rejects([] { StreamArtifactPolicy bad(2, true, true); }, "measurement rejects archive-all conflict");
    rejects([] { StreamArtifactPolicy bad(std::nullopt, true, true); }, "archive-all cannot bypass explicit samples");
    rejects([] { StreamArtifactPolicy bad(3, true, false); }, "legacy explicit sampling rejects conflicting archive-all");
    std::cout << "native stream measurement: duration, close, grace, chronology and bounded artifacts verified\n";
}
