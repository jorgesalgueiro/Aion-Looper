// SPDX-License-Identifier: AGPL-3.0-only
#include "Engine.h"
namespace aion {
bool Engine::applyGrizMidi(unsigned track,unsigned control,unsigned cc) noexcept {
 if(track>=LoopBank::trackCount||control>=grizControls.size()||cc>127||!grizMidiEnabled()||transactionOwnsTrack(track))return false;
 const auto old=loops.trackView(track);auto settings=old.griz;
 if(!setGrizControl(settings,control,grizMidiValue(control,cc)))return false;
 return loops.setGriz(track,settings,0,old.clearEpoch,true,true,static_cast<std::uint16_t>(1u<<control));
}
}
