#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace thps::native_renderer {

constexpr bool CaptureSceneWitnessRecent(uint64_t observed,uint64_t current) noexcept {
    return observed&&current>=observed&&current-observed<=2;
}

// A capture fixture witness, not a general gameplay-state or simulation gate.
// All values come from one exact A564/83ED GPU draw. The adapter consumes
// c216..219 for model coordinates, c220..223 for world/shadow coordinates,
// c224..227 for clip coordinates, and pixel c243 for camera position.
struct CapturePoseSample {
    uint64_t frame=0;
    std::array<float,48> vertex_constants{}; // c216..227, row-major
    std::array<float,3> camera{};
};

class CapturePoseGate {
public:
    static constexpr uint32_t kRequiredFrames=8;
    static constexpr float kPositionTolerance=0.05f;
    static constexpr float kCameraTolerance=0.05f;
    static constexpr float kStableTolerance=1.0e-4f;

    bool Reset(std::array<float,3> position,std::array<float,3> camera,
               std::array<float,9> basis) noexcept {
        *this=CapturePoseGate{};
        if(!Finite(position)||!Finite(camera)||!NormalizeBasis(basis))return false;
        target_=position;expected_camera_=camera;expected_basis_=basis;
        configured_=true;
        return true;
    }

    void Disable() noexcept {*this=CapturePoseGate{};}
    bool configured() const noexcept {return configured_;}
    bool ready() const noexcept {return configured_&&streak_>=kRequiredFrames;}
    uint32_t streak() const noexcept {return streak_;}
    const CapturePoseSample& latest() const noexcept {return latest_;}
    // Legacy captures have no configured pose contract. Opt-in fixtures must
    // have a qualified witness in the exact source-pair frame, not merely the
    // previous frame's ready bit while the current witness is still missing.
    bool AllowsCapture(uint64_t frame) const noexcept {
        return !configured_||(ready()&&latest_.frame==frame);
    }

    // Called for every GPU callback, including frames without the selected
    // shader. Missing an entire witness frame cannot leave a stale ready bit.
    void AdvanceFrame(uint64_t frame) noexcept {
        if(!configured_)return;
        if(frame<latest_gpu_frame_ ||
           (has_sample_&&frame>latest_.frame&&frame-latest_.frame>1))streak_=0;
        latest_gpu_frame_=frame;
    }

    void Invalidate(uint64_t frame) noexcept {
        if(!configured_)return;
        latest_={};latest_.frame=frame;has_sample_=true;streak_=0;
    }

    // At most the first exact shader draw per frame supplies the witness.
    // Repeated draw callbacks cannot manufacture eight stable frames.
    void Observe(const CapturePoseSample& sample) noexcept {
        if(!configured_)return;
        AdvanceFrame(sample.frame);
        if(has_sample_&&sample.frame==latest_.frame)return;
        const bool consecutive=has_sample_&&sample.frame>latest_.frame&&
            sample.frame-latest_.frame==1;
        latest_=sample;has_sample_=true;
        if(!MatchesReference(sample)){streak_=0;return;}
        if(!consecutive||streak_==0||!Stable(sample,anchor_)) {
            anchor_=sample;streak_=1;
        } else streak_=std::min(streak_+1,kRequiredFrames);
    }

private:
    template<size_t N> static bool Finite(const std::array<float,N>& values) noexcept {
        for(const auto value:values)if(!std::isfinite(value))return false;
        return true;
    }
    static bool Close(float a,float b) noexcept {
        return std::abs(a-b)<=kStableTolerance+
            kStableTolerance*std::max(std::abs(a),std::abs(b));
    }
    static bool NormalizeBasis(std::array<float,9>& basis) noexcept {
        if(!Finite(basis))return false;
        for(size_t row=0;row<3;++row) {
            const auto at=row*3;
            const float length=std::hypot(basis[at],basis[at+1],basis[at+2]);
            if(!std::isfinite(length)||length<1.0e-8f)return false;
            for(size_t lane=0;lane<3;++lane)basis[at+lane]/=length;
        }
        return true;
    }
    bool MatchesReference(const CapturePoseSample& sample) const noexcept {
        if(!Finite(sample.vertex_constants)||!Finite(sample.camera))return false;
        if(std::hypot(sample.vertex_constants[12]-target_[0],sample.vertex_constants[13]-target_[1],
                      sample.vertex_constants[14]-target_[2])>kPositionTolerance||
           std::hypot(sample.camera[0]-expected_camera_[0],sample.camera[1]-expected_camera_[1],
                      sample.camera[2]-expected_camera_[2])>kCameraTolerance)return false;
        std::array<float,9> basis{};
        for(size_t row=0;row<3;++row)for(size_t lane=0;lane<3;++lane)
            basis[row*3+lane]=sample.vertex_constants[row*4+lane];
        if(!NormalizeBasis(basis))return false;
        for(size_t lane=0;lane<basis.size();++lane)
            if(!Close(basis[lane],expected_basis_[lane]))return false;
        return true;
    }
    static bool Stable(const CapturePoseSample& a,const CapturePoseSample& b) noexcept {
        for(size_t i=0;i<a.vertex_constants.size();++i)
            if(!Close(a.vertex_constants[i],b.vertex_constants[i]))return false;
        for(size_t i=0;i<a.camera.size();++i)
            if(!Close(a.camera[i],b.camera[i]))return false;
        return true;
    }
    bool configured_=false,has_sample_=false;
    uint32_t streak_=0;
    uint64_t latest_gpu_frame_=0;
    std::array<float,3> target_{},expected_camera_{};
    std::array<float,9> expected_basis_{};
    CapturePoseSample latest_{},anchor_{};
};
}
