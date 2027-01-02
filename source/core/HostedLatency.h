// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "core/StereoFrame.h"
#include <cstdint>
#include <vector>
namespace aion {
// Owner-approved D6 bounded alignment delay. All delay storage is allocated on
// the stopped prepare/construction boundary; tick() never allocates, frees,
// locks or performs I/O. A chain reporting more than this bound is rejected by
// the message owner and quarantined by the audio owner rather than growing
// unbounded monitoring latency.
inline constexpr int hostedInputMaxLatencySamples=4096;
inline constexpr std::uint32_t hostedInputDelayCapacitySamples=
    static_cast<std::uint32_t>(hostedInputMaxLatencySamples+1);
class StereoDelayRing {
public:
    // Off-audio allocation only. Safe to call again on reconfigure to reset
    // history for the new prepare generation.
    void prepare(int maximumDelayFrames) {
        const auto frames=std::clamp(maximumDelayFrames,0,hostedInputMaxLatencySamples);
        length_=static_cast<std::size_t>(frames)+1u;
        try{
            left_.assign(length_,0.0f);
            right_.assign(length_,0.0f);
        }catch(...){
            left_.clear();
            right_.clear();
            length_=0;
        }
        resetHistory();
    }
    // O(1) invalidation: stale samples are never read before being overwritten.
    void resetHistory() noexcept {
        write_=0;
        written_=0;
    }
    std::size_t capacity() const noexcept {return length_;}
    // Writes the current input sample and returns the input delayed by `delay`
    // frames. Unknown pre-roll reads as zero until that many samples have been
    // written since prepare/resetHistory.
    Stereo tick(float left,float right,std::uint32_t delay) noexcept {
        if(length_==0)return {left,right};
        if(delay>=length_)delay=static_cast<std::uint32_t>(length_-1u);
        left_[write_]=left;
        right_[write_]=right;
        Stereo output{};
        if(delay==0){
            output={left,right};
        }else if(written_>=delay){
            const auto index=(write_+length_-static_cast<std::size_t>(delay))%length_;
            output={left_[index],right_[index]};
        }
        if(++write_>=length_)write_=0;
        if(written_<length_)++written_;
        return output;
    }
private:
    std::vector<float> left_,right_;
    std::size_t length_=0,write_=0,written_=0;
};
} // namespace aion
