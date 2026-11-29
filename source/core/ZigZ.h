// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "ZigZSettings.h"
#include <atomic>
#include <cstddef>
#include <memory>
#include <span>
namespace aion {
// Z / zigZ PAN: triangle LFO into a serial stereo panner. Rate is beats per
// cycle and follows the supplied tempo; Phase positions the initial waveform.
// Live Phase edits restart the LFO at the current sample, matching the reference
// replace-at-now baseline rather than a continuously adjustable offset.
class ZigZ {
public:
 ZigZ() noexcept;
 ~ZigZ();
 ZigZ(const ZigZ&)=delete;
 ZigZ& operator=(const ZigZ&)=delete;
 bool prepare(double sampleRate,const ZigZSettings&,const std::atomic<bool>* cancelled=nullptr) noexcept;
 bool set(const ZigZSettings&) noexcept;
 void setBpm(double bpm) noexcept;
 bool process(std::span<const float> left,std::span<const float> right,
              std::span<float> outLeft,std::span<float> outRight) noexcept;
 void reset() noexcept;
 const ZigZSettings& settings() const noexcept;
 double sampleRate() const noexcept;
 static std::size_t preparationBytes(double) noexcept;
private:
 struct State;
 std::unique_ptr<State> state;
};
}
