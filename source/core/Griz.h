// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "GrizSettings.h"
#include <atomic>
#include <cstddef>
#include <memory>
#include <span>
namespace aion {
class Griz {
public:
 Griz() noexcept;~Griz();Griz(const Griz&)=delete;Griz& operator=(const Griz&)=delete;
 bool prepare(double sampleRate,const GrizSettings&,const std::atomic<bool>* cancelled=nullptr) noexcept;
 bool set(const GrizSettings&) noexcept;
 bool process(std::span<const float> left,std::span<const float> right,std::span<float> outLeft,std::span<float> outRight) noexcept;
 void reset() noexcept;
 const GrizSettings& settings() const noexcept;
 double sampleRate() const noexcept;
 static std::size_t preparationBytes(double) noexcept;
private:
 struct State;std::unique_ptr<State> state;
};
}
