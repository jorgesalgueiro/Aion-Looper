// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <array>
#include <cstdint>
#include <string_view>
namespace aion {
// K / Dusk: four-line feedback reverb, up to eight grains from a three-second
// mono history, Haunt frequency shifting, cross-feedback Shimmer and a serial
// stereo autopanner. Controls and preset values are the unchanged reference.
struct DuskControl {std::string_view name;double initial,minimum,maximum,step;};
inline constexpr std::array<DuskControl,8> duskControls{{
 {"time",1500,10,5000,10},{"grainMix",.2,0,1,.01},{"grainSize",.5,.01,1,.01},
 {"haunt",0,0,880,1},{"shimmer",0,0,1,.01},{"verbMix",.4,0,1,.01},
 {"panSpeed",0,0,5,.1},{"panDepth",.8,0,1,.1}
}};
using DuskValues=std::array<double,8>;
inline constexpr std::array<std::string_view,8> duskPresetNames{
 "default","shimmer-pad","ghost-choir","horror-drone",
 "glitch-verb","deep-space","eerie-whisper","frozen-texture"};
constexpr DuskValues duskDefaults() noexcept {DuskValues v{};for(unsigned p=0;p<v.size();++p)v[p]=duskControls[p].initial;return v;}
constexpr double duskMidiValue(unsigned p,unsigned cc) noexcept {return duskControls[p].minimum+(cc/127.0)*(duskControls[p].maximum-duskControls[p].minimum);}
inline constexpr std::array<DuskValues,8> duskPresetValues{{
 {1500,.2,.5,0,0,.4,0,.8},
 {1400,0,.5,0,.7,.7,0,.8},
 {980,.3,.8,413,0,.5,0,.8},
 {2500,0,.9,200,0,.5,.1,.8},
 {537,.8,.1,60,.3,.4,0,.8},
 {4000,.1,.9,50,.1,.6,0,.8},
 {700,.15,.6,300,.4,.55,.05,.8},
 {3500,.05,.95,80,.2,.65,.02,.6}
}};
struct DuskSettings {
 DuskValues values=duskDefaults();
 bool enabled=false;
 std::uint8_t preset=0; // zero is Custom; 1..8 are the named presets.
 bool operator==(const DuskSettings&)const noexcept=default;
};
bool validDuskSettings(const DuskSettings&) noexcept;
bool setDuskControl(DuskSettings&,unsigned,double) noexcept;
bool applyDuskPreset(DuskSettings&,unsigned) noexcept;
bool patchDuskSettings(DuskSettings&,const DuskSettings&,std::uint16_t mask) noexcept;
}
