// SPDX-License-Identifier: AGPL-3.0-only
#include "Engine.h"
namespace aion {
bool Engine::applyZigZMidi(unsigned track,unsigned control,unsigned cc) noexcept {
 if(track>=LoopBank::trackCount||control>=zigZControls.size()||cc>127||!zigZMidiEnabled()||transactionBlocksEdit(track))return false;
 const auto old=loops.trackView(track);auto settings=old.zigZ;const double value=zigZControls[control].minimum+(cc/127.0)*(zigZControls[control].maximum-zigZControls[control].minimum);
 if(!setZigZControl(settings,control,value))return false;
 return loops.setZigZ(track,settings,0,old.clearEpoch,true,true,static_cast<std::uint16_t>(1u<<control));
}
}
