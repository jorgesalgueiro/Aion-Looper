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
bool patchZigZSettings(ZigZSettings& target,const ZigZSettings& source,std::uint16_t mask) noexcept {
 if(mask&~0xfu)return false;
 auto next=target;
 for(unsigned p=0;p<3;++p)if(mask&(1u<<p))next.values[p]=source.values[p];
 if(mask&8u)next.enabled=source.enabled;
 next.preset=(mask&7u)==7u?source.preset:0;
 if(!validZigZSettings(next))return false;
 target=next;return true;
}
bool applyZigZPreset(ZigZSettings& s,unsigned id) noexcept {
 if(!id||id>zigZPresetValues.size()||!validZigZSettings(s))return false;
 s.values=zigZPresetValues[id-1];s.preset=static_cast<std::uint8_t>(id);return true;
}
}
