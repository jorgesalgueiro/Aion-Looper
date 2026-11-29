// SPDX-License-Identifier: AGPL-3.0-only
#include "GrizSettings.h"
#include <cmath>
namespace aion {
bool validGrizSettings(const GrizSettings& s) noexcept {
 for(unsigned p=0;p<s.values.size();++p){const auto& c=grizControls[p];const double v=s.values[p];
  if(!std::isfinite(v)||v<c.minimum)return false;
  if(p==7){if(v>5)return false;}else if(v>c.maximum)return false;
 }
 if(s.values[1]!=std::floor(s.values[1])||s.values[1]>3)return false;
 if(s.values[5]!=std::floor(s.values[5])||s.values[5]>2)return false;
 if(s.preset>grizPresetValues.size())return false;
 return !s.preset||s.values==grizPresetValues[s.preset-1];
}
bool setGrizControl(GrizSettings& s,unsigned p,double value) noexcept {
 if(p>=s.values.size()||!std::isfinite(value)||!validGrizSettings(s))return false;
 const auto& c=grizControls[p];if(value<c.minimum||value>c.maximum)return false;
 if((p==1||p==5)&&value!=std::floor(value))return false;
 s.values[p]=value==0?0:value;s.preset=0;return true;
}
bool applyGrizPreset(GrizSettings& s,unsigned id) noexcept {
 if(!id||id>grizPresetValues.size()||!validGrizSettings(s))return false;
 s.values=grizPresetValues[id-1];s.preset=static_cast<std::uint8_t>(id);return true;
}
bool patchGrizSettings(GrizSettings& target,const GrizSettings& source,std::uint16_t mask) noexcept {
 if(mask&~0x1ffu)return false;
 auto next=target;for(unsigned p=0;p<9;++p)if(mask&(1u<<p))next.values[p]=source.values[p];
 if(mask&0x200u)next.enabled=source.enabled;
 next.preset=(mask&0x1ffu)==0x1ffu?source.preset:0;
 if(!validGrizSettings(next))return false;
 target=next;return true;
}
}
