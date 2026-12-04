#pragma once
#include "renderer.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>

namespace thps::native_renderer {
// Used only by explicit duration measurement. The legacy frame-count path
// retains its existing stop condition. Callers supply steady-clock times so
// this policy never sleeps or mistakes wall-clock changes for progress.
class StreamMeasurement {
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    using Seconds = std::chrono::seconds;

    StreamMeasurement(Seconds duration, Seconds acquisition_timeout, Seconds completion_grace)
        : duration_(duration), acquisition_timeout_(acquisition_timeout), grace_(completion_grace) {
        if(duration <= Seconds::zero() || duration > Seconds(600) ||
           acquisition_timeout <= Seconds::zero() || acquisition_timeout > Seconds(600) ||
           completion_grace <= Seconds::zero() || completion_grace > Seconds(120))
            throw Error(ErrorCode::invalid_input, "Invalid native stream measurement limits");
    }

    void begin_frame(Time now) {
        if(active_ || finished_)
            throw Error(ErrorCode::invalid_input, "Native measurement frame already active or finished");
        observe(now);
        check_grace(now);
        acquisition_deadline_ = add(now, acquisition_timeout_);
        active_ = true;
        closed_ = false;
        frame_presentation_.reset();
    }

    // Measurement expiry is not a receive timeout. An already requested frame
    // may finish within the separately bounded grace; absent/late closes fail.
    Time frame_deadline() const {
        if(!active_)
            throw Error(ErrorCode::invalid_input, "Native measurement has no requested frame");
        return start_ ? std::min(acquisition_deadline_, add(*end_, grace_))
                      : acquisition_deadline_;
    }

    // Call only after the real packet count/hash and CPU close have verified.
    void close_frame(Time now) {
        if(!active_ || closed_)
            throw Error(ErrorCode::invalid_input, "Native measurement close has no open frame");
        observe(now);
        if(now > frame_deadline())
            throw Error(ErrorCode::timeout, "Native measurement frame acquisition deadline");
        closed_ = true;
    }

    // A primer does not call this method. Only a completed native presentation
    // starts the interval; start_time/end_time throw before that first one.
    void presented(Time now) {
        if(!active_ || !closed_ || frame_presentation_)
            throw Error(ErrorCode::invalid_input, "Native measurement presentation lacks a unique closed frame");
        observe(now);
        check_grace(now);
        if(!start_) {
            const auto end = add(now, duration_);
            (void)add(end, grace_);
            start_ = now;
            end_ = end;
        }
        frame_presentation_ = now;
        ++presentations_;
    }

    // Call after bounded artifact writes, before arming another frame or
    // sending the existing end/reply handshake. This is the only success
    // transition: idle time, a partial frame or artifact IO cannot qualify it.
    // Only an explicitly identified exposure primer may omit presentation,
    // and it must precede the first native presentation.
    bool complete_frame(Time now, bool priming = false) {
        if(!active_ || !closed_ ||
           (priming ? (start_ || frame_presentation_) : !frame_presentation_))
            throw Error(ErrorCode::invalid_input, "Native measurement completion lacks a closed presented frame");
        observe(now);
        check_grace(now);
        finished_ = frame_presentation_ && *frame_presentation_ >= *end_;
        active_ = false;
        return finished_;
    }

    bool started() const noexcept { return start_.has_value(); }
    bool finished() const noexcept { return finished_; }
    uint64_t presentations() const noexcept { return presentations_; }
    Time start_time() const {
        if(!start_)throw Error(ErrorCode::invalid_input, "Native measurement has not presented");
        return *start_;
    }
    Time end_time() const {
        if(!end_)throw Error(ErrorCode::invalid_input, "Native measurement has not presented");
        return *end_;
    }

private:
    static Time add(Time time, Seconds duration) {
        if(time > Time::max() - duration)
            throw Error(ErrorCode::invalid_input, "Native measurement clock overflow");
        return time + duration;
    }
    void observe(Time now) {
        if(last_observation_ && now < *last_observation_)
            throw Error(ErrorCode::invalid_input, "Native measurement clock regressed");
        last_observation_ = now;
    }
    void check_grace(Time now) const {
        if(end_ && now > add(*end_, grace_))
            throw Error(ErrorCode::timeout, "Native measurement completion grace expired");
    }
    Seconds duration_, acquisition_timeout_, grace_;
    Time acquisition_deadline_{};
    std::optional<Time> start_, end_, last_observation_, frame_presentation_;
    uint64_t presentations_ = 0;
    bool active_ = false, closed_ = false, finished_ = false;
};

// Both archive and execution writers use the same zero-based cohort ordinal,
// including the exposure primer. An absent sample count preserves the legacy
// archive-first/all and execution-all behavior. No environment parsing here.
class StreamArtifactPolicy {
public:
    StreamArtifactPolicy(std::optional<uint32_t> sample_count, bool archive_all, bool measurement)
        : sample_count_(sample_count), archive_all_(archive_all) {
        if((sample_count && (!*sample_count || *sample_count > 64)) ||
           (sample_count && archive_all) ||
           (measurement && (sample_count != 2 || archive_all)))
            throw Error(ErrorCode::invalid_input, "Conflicting or unbounded native stream artifact policy");
    }
    bool archive(uint64_t cohort_ordinal) const noexcept {
        return sample_count_ ? cohort_ordinal < *sample_count_ : archive_all_ || cohort_ordinal == 0;
    }
    bool execution(uint64_t cohort_ordinal) const noexcept {
        return !sample_count_ || cohort_ordinal < *sample_count_;
    }
private:
    std::optional<uint32_t> sample_count_;
    bool archive_all_;
};
}
