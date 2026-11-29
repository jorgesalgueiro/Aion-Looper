// SPDX-License-Identifier: AGPL-3.0-only
#include "LoopBank.h"
namespace aion {
bool LoopBank::setZigZ(unsigned id,const ZigZSettings& settings,std::uint32_t request,std::uint64_t clearEpoch,bool checkEpoch,bool midi,std::uint16_t mask) noexcept {
 if(id>=trackCount||(!request&&!midi)||!validZigZSettings(settings)||(mask&~0xfu)||(checkEpoch&&clearEpoch!=tracks[id].clearEpoch))return false;
 auto next=tracks[id].info.zigZ;
 for(unsigned p=0;p<3;++p)if(mask&(1u<<p))next.values[p]=settings.values[p];
 if(mask&8u)next.enabled=settings.enabled;
 next.preset=(mask&7u)==7u?settings.preset:0;
 if(!validZigZSettings(next))return false;
 auto& owner=(*zigzs)[id];if(!owner.sampleRate()||!owner.set(next))return false;
 owner.setBpm(sync.settings.bpm);
 auto& info=tracks[id].info;info.zigZ=next;info.zigZRequest=request;++info.zigZSettingsRevision;return true;
}
void LoopBank::resetZigZ(unsigned id) noexcept {
 if(id>=trackCount)return;
 (*zigzs)[id].reset();auto& info=tracks[id].info;info.zigZRequest=0;++info.zigZSettingsRevision;
}
Stereo LoopBank::tickZigZ(unsigned id,Stereo input) noexcept {
 float l=input.left,r=input.right;const float il[1]{input.left},ir[1]{input.right};
 if((*zigzs)[id].process(std::span<const float>(il,1),std::span<const float>(ir,1),std::span<float>(&l,1),std::span<float>(&r,1)))return {l,r};
 return input;
}
}
