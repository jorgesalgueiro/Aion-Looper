// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <array>
#include <cstdint>
#include <string_view>
namespace aion {
struct ZigZControl {std::string_view name;double initial,minimum,maximum,step;};
inline constexpr std::array<ZigZControl,3> zigZControls{{
 {"rate",4,.05,32,.05},{"depth",.7,0,1,.01},{"phase",0,0,1,.01}
}};
using ZigZValues=std::array<double,3>;
constexpr ZigZValues zigZDefaults() noexcept {return {4,.7,0};}
constexpr double zigZMidiValue(unsigned p,unsigned cc) noexcept {const auto& c=zigZControls[p];return c.minimum+(cc/127.0)*(c.maximum-c.minimum);}
inline constexpr std::array<std::string_view,7> zigZPresetNames{
 "default","slow-pan","fast-chop","offset-mid","subtle-sway","tremolo-pulse","wide-drift"};
inline constexpr std::array<ZigZValues,7> zigZPresetValues{{
 {4,.7,0},{.5,.8,0},{.25,1,0},{2,1,.5},{8,.3,0},{6,.9,0},{.2,.6,.25}
}};
struct ZigZSettings {
 ZigZValues values=zigZDefaults();
 bool enabled=false;
 std::uint8_t preset=0;
 bool operator==(const ZigZSettings&)const noexcept=default;
};
bool validZigZSettings(const ZigZSettings&) noexcept;
bool patchZigZSettings(ZigZSettings&,const ZigZSettings&,std::uint16_t mask) noexcept;
bool setZigZControl(ZigZSettings&,unsigned,double) noexcept;
bool applyZigZPreset(ZigZSettings&,unsigned) noexcept;
}
