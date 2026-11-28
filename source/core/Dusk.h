// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "DuskSettings.h"
#include <atomic>
#include <cstddef>
#include <memory>
#include <span>
namespace aion {
// K / Dusk native prepared component. Four compact feedback lines, up to eight
// seeded grains from a three-second mono history, Haunt frequency shifting,
// cross-feedback Shimmer and a serial stereo autopanner. Worker prepares all
// storage; the callback only performs fixed work.
class Dusk {
public:
 Dusk() noexcept;
 ~Dusk();
 Dusk(const Dusk&)=delete;
 Dusk& operator=(const Dusk&)=delete;
 bool prepare(double sampleRate,const DuskSettings&,std::uint32_t seed=0x9e3779b9u,
              const std::atomic<bool>* cancelled=nullptr) noexcept;
 bool set(const DuskSettings&) noexcept;
 bool process(std::span<const float> left,std::span<const float> right,
              std::span<float> outLeft,std::span<float> outRight) noexcept;
 void reset() noexcept;
 const DuskSettings& settings() const noexcept;
 double sampleRate() const noexcept;
 static std::size_t preparationBytes(double,const DuskSettings&) noexcept;
private:
 friend struct DuskAuditAccess;
 struct State;
 std::unique_ptr<State> state;
};
}
