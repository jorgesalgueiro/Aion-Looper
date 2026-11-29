// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>
namespace aion {
struct GrizControl {std::string_view name;std::string_view label;double initial,minimum,maximum,step;};
inline constexpr std::array<GrizControl,9> grizControls{{
 {"rate","Rate",4,.1,20,.1},{"wave","Wave",1,0,3,1},{"depth","Depth",.8,0,1,.01},
 {"bias","Bias",.5,0,1,.01},{"drive","Drive",10,1,50,.1},{"vcfMode","Mode",0,0,2,1},
 {"makeup","Makeup",1,0,4,.1},{"slewLimit","Slew",0,0,1,.01},{"mix","Mix",1,0,1,.01}
}};
using GrizValues=std::array<double,9>;
constexpr GrizValues grizDefaults() noexcept {return {4,1,.8,.5,10,0,1,0,1};}
inline constexpr std::array<std::string_view,6> grizPresetNames{
 "default","slow-grind","fast-chop","bandpass-sweep","stutter","vinyl-crackle"};
inline constexpr std::array<GrizValues,6> grizPresetValues{{
 {4,1,.8,.5,10,0,1,0,1},{.5,3,1,.2,30,1,1,0,1},{12,3,1,.5,5,0,1,0,1},
 {2,0,.9,.5,20,2,1,0,.8},{8,3,1,.8,15,0,1,0,1},{16,1,.4,.3,8,1,1.2,5,.7}
}};
struct GrizSettings {
 GrizValues values=grizDefaults();
 bool enabled=false;
 std::uint8_t preset=0;
 bool operator==(const GrizSettings&)const noexcept=default;
};
bool validGrizSettings(const GrizSettings&) noexcept;
bool setGrizControl(GrizSettings&,unsigned,double) noexcept;
bool applyGrizPreset(GrizSettings&,unsigned) noexcept;
bool patchGrizSettings(GrizSettings&,const GrizSettings&,std::uint16_t mask) noexcept;
constexpr double grizMidiValue(unsigned p,unsigned cc) noexcept {const auto& c=grizControls[p];double v=c.minimum+(cc/127.0)*(c.maximum-c.minimum);if(p==1||p==5)v=std::floor(v+.5);return v;}
}
