// SPDX-License-Identifier: AGPL-3.0-only
#include "LoopBank.h"
namespace aion {
bool LoopBank::setGriz(unsigned id,const GrizSettings& settings,std::uint32_t request,std::uint64_t clearEpoch,bool checkEpoch,bool midi,std::uint16_t mask) noexcept {
 if(id>=trackCount||(!request&&!midi)||!validGrizSettings(settings)||(mask&~0x3ffu)||(checkEpoch&&clearEpoch!=tracks[id].clearEpoch))return false;
 auto next=tracks[id].info.griz;
 for(unsigned p=0;p<9;++p)if(mask&(1u<<p))next.values[p]=settings.values[p];
 if(mask&0x200u)next.enabled=settings.enabled;
 next.preset=(mask&0x1ffu)==0x1ffu?settings.preset:0;
 if(!validGrizSettings(next))return false;
 auto& owner=(*grizs)[id];if(!owner.sampleRate()||!owner.set(next))return false;
 auto& info=tracks[id].info;info.griz=next;info.grizRequest=request;++info.grizSettingsRevision;return true;
}
void LoopBank::resetGriz(unsigned id) noexcept {
 if(id>=trackCount)return;
 (*grizs)[id].reset();auto& info=tracks[id].info;info.grizRequest=0;++info.grizSettingsRevision;
}
Stereo LoopBank::tickGriz(unsigned id,Stereo input) noexcept {
 float l=input.left,r=input.right;const float il[1]{input.left},ir[1]{input.right};
 if((*grizs)[id].process(std::span<const float>(il,1),std::span<const float>(ir,1),std::span<float>(&l,1),std::span<float>(&r,1)))return {l,r};
 return input;
}
}
