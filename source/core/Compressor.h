// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace aion {
struct CompressorParameter { std::string_view name; float initial,minimum,maximum; };
// Append-only original effect parameter order; gain is linear, not dB.
inline constexpr std::array<CompressorParameter,7> compressorParameters{{
    {"threshold",-16,-100,0},{"ratio",4,1,20},{"knee",10,0,40},
    {"attack",.01f,0,1},{"release",.15f,.01f,1},{"gain",2,0,20},{"mix",1,0,1}
}};
using CompressorValues=std::array<float,compressorParameters.size()>;
constexpr CompressorValues compressorDefaults() noexcept {
    CompressorValues result{};
    for(std::size_t i=0;i<result.size();++i)result[i]=compressorParameters[i].initial;
    return result;
}
bool validCompressorValues(const CompressorValues&) noexcept;
inline constexpr std::array<std::string_view,11> compressorPresetNames{{
    "default","modern","drums","guitar","vocals","soft","hard","sustain",
    "parallel-crush","gentle-glide","snap"
}};
// Original applyCompressorPreset computes makeup; it does NOT use preset.gain.
// IDs 1..11; zero is custom. Invalid IDs leave output untouched.
bool compressorPreset(unsigned id,CompressorValues&) noexcept;

// Fixed-storage DSP/automation kernel, used by each loop's native C effect. Adapted
// Web Audio detector/curve/envelope: see Compressor.cpp and the BSD notice.
// One owner only. Fixed storage; prepare/reset/targets/process never allocate.
// Call with 0 (silence), 1 (mono duplicated to stereo), or 2 input channels.
// Input and matching output may alias. Arbitrary subdivisions retain the
// original 128-frame parameter and 32-frame envelope clocks on the supplied
// global render timeline. Source restarts do not reset this persistent owner.
// Controls emulate original currentTime=frame/rate timestamps, including the
// one-sample ceil boundary of a-rate events after a binary time round-trip.
class Compressor {
public:
    bool prepare(double sampleRate,const CompressorValues& = compressorDefaults(),std::uint64_t firstFrame=0) noexcept;
    // Snapshot update: retarget changed fields. Explicit setTarget is a gesture
    // and restarts automation even when the requested destination repeats.
    bool setTargets(const CompressorValues&) noexcept;
    bool setTarget(std::size_t parameter,float value) noexcept;
    void reset(std::uint64_t firstFrame=0) noexcept; // Fresh graph at stored targets; clears delay/envelope.
    // Live effects-bank enable: fill the fixed lookahead from the last `count`
    // pre-compressor samples (ring order, `write` is the next slot) and prime the
    // detector/gain to the recent-window peak. The caller prepares/resets first;
    // steady-state timing and controls are unchanged while the first output
    // remains continuous and starts at the continuous steady level instead of a
    // unity-gain makeup overshoot at a zero crossing.
    void primeDelay(const float* left,const float* right,unsigned write,unsigned count) noexcept;
    // Live chain insertion/removal. The wet read latency moves linearly between
    // zero and the fixed lookahead over a bounded rate-scaled transition while the
    // wet coefficient moves between the dry-equivalent unity gain and the steady
    // wet gain. The dry path keeps its steady weight; for mix=1 the transition is
    // a single wet path, so opposing content cannot cancel as in a blind dry/wet
    // crossfade. Reversing during a transition keeps the current position, so a
    // rapid remove/reinsert stays continuous. Fixed storage, no allocation.
    void beginTransitionIn(unsigned totalFrames=0) noexcept;
    // A live full-preset change to the stages BEFORE this compressor changes its
    // input while the 6 ms lookahead still holds the old signal. Glide the delay
    // tap from zero to the steady lookahead over the established 0.5 s structural
    // time, keeping the detector/gain history: the new input is used immediately
    // and the old delayed input cannot switch in at one sample.
    void beginPreStageHandoff() noexcept;
    bool isPrepared() const noexcept { return prepared; }
    void beginTransitionOut(unsigned totalFrames=0) noexcept;
    // D2b5.9 manual bypass/engage dezipper: retarget an in-flight or steady
    // transition to a short rate-scaled length while preserving the current
    // wet-tap position, so a manual checkbox toggle cannot jump in level or
    // latency. The chain insertion/removal glide keeps its own longer length.
    void retargetTransition(int direction,unsigned totalFrames) noexcept;
    // Endpoint invariant shared by begin/retarget/reverse: a transition is active
    // only while a positive distance remains, its step stays inside [0,total] and
    // an inactive direction parks its step on the endpoint it already reached.
    // Prevents a zero-distance reversal from reporting remaining underflow or a
    // progress value outside [0,1].
    void normalizeTransition() noexcept;
    unsigned manualTransitionFrames() const noexcept { return manualTransitionTotal; }
    void cancelTransition() noexcept;
    bool transitioning() const noexcept { return transitionActive; }
    bool transitionOut() const noexcept { return transitionActive && transitionDirection < 0; }
    unsigned transitionTotalFrames() const noexcept { return transitionTotal; }
    double transitionPositionValue() const noexcept {
        if(!transitionTotal)return transitionDirection<0?1.0:0.0;
        const double q=double(transitionStep)/double(transitionTotal);
        return q<0.0?0.0:q>1.0?1.0:q; // Never expose progress outside [0,1].
    }
    unsigned transitionRemainingFrames() const noexcept {
        if(!transitionActive)return 0;
        return transitionDirection>0?transitionTotal-transitionStep:transitionStep;
    }
    void process(const float* left,const float* right,unsigned channels,
                 float* outLeft,float* outRight,std::size_t frames) noexcept;
    unsigned latencyFrames() const noexcept { return delayFrames; }
    float reductionDb() const noexcept { return meteringGain; }
    const CompressorValues& targets() const noexcept { return target; }
private:
    void retarget(std::size_t,float) noexcept;
    float automationTarget(std::size_t p) const noexcept { return p<7?target[p]:1-target[6]; }
    float audioRate(std::size_t) noexcept;
    void configure(const CompressorValues&) noexcept;
    void envelope() noexcept;
    float kneeCurve(float x,float k) const noexcept;
    float saturate(float x,float k) const noexcept;
    float kAtSlope(float desired) const noexcept;
    std::array<std::array<float,1024>,2> delay{};
    CompressorValues target=compressorDefaults();
    std::array<float,8> last{},start{}; // independent dry GainNode at index 7
    std::array<std::uint64_t,8> changedAt{};
    struct AudioRateState { std::array<float,4> lane{}; float base=0,next=0; unsigned phase=0; };
    std::array<AudioRateState,3> audioRates{};
    std::array<float,3> oldBoundary{};
    std::array<bool,3> deferredBoundary{};
    std::array<float,4> smoothingSteps{};
    float controlStep=0;
    std::uint64_t frame=0;
    float rate=48000,detectorAverage=0,compressorGain=1,meteringGain=1,meteringRelease=0;
    float maxAttackDiff=-1,scaledDesired=0,envelopeRate=0;
    float threshold=-1,linearThreshold=-1,kneeDb=-1,ratio=-1,slope=-1;
    float kneeThreshold=-1,dbKneeThreshold=-1,dbYKneeThreshold=-1,knee=-1;
    float postGain=1,attackFrames=1,satReleaseFrames=1;
    std::array<float,5> releaseCurve{};
    unsigned readIndex=0,writeIndex=256,delayFrames=256;
    // Bounded live insertion/removal transition (see the public methods).
    unsigned transitionTotal=0;
    unsigned defaultTransitionTotal=0,manualTransitionTotal=0;
    unsigned transitionStep=0; // Exact sample clock: 0 = dry tap, total = steady lookahead.
    int transitionDirection=0;   // +1 insertion, -1 removal.
    bool transitionActive=false;
    bool prepared=false,firstProcess=true;
};
}
