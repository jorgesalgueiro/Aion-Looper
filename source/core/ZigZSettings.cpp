// SPDX-License-Identifier: AGPL-3.0-only
#include "ZigZSettings.h"
#include <cmath>
namespace aion {
bool validZigZSettings(const ZigZSettings& s) noexcept {
 for(unsigned p=0;p<s.values.size();++p)if(!std::isfinite(s.values[p])||s.values[p]<zigZControls[p].minimum||s.values[p]>zigZControls[p].maximum)return false;
 if(s.preset>zigZPresetValues.size())return false;
 return !s.preset||s.values==zigZPresetValues[s.preset-1];
}
bool setZigZControl(ZigZSettings& s,unsigned p,double value) noexcept {
 if(p>=s.values.size()||!std::isfinite(value)||value<zigZControls[p].minimum||value>zigZControls[p].maximum||!validZigZSettings(s))return false;
 s.values[p]=value==0?0:value;s.preset=0;return true;
}
bool applyZigZPreset(ZigZSettings& s,unsigned id) noexcept {
 if(!id||id>zigZPresetValues.size()||!validZigZSettings(s))return false;
 s.values=zigZPresetValues[id-1];s.preset=static_cast<std::uint8_t>(id);return true;
}
}
