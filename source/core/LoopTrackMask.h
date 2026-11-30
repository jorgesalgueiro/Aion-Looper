// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <cstdint>
namespace aion {
using LoopTrackMask=std::uint32_t;
inline constexpr unsigned loopTrackMaskCount=20;
inline constexpr LoopTrackMask allLoopTracks=(LoopTrackMask{1}<<loopTrackMaskCount)-1;
constexpr LoopTrackMask singleLoopTrack(unsigned track) noexcept {
 return track<loopTrackMaskCount?LoopTrackMask{1}<<track:0;
}
constexpr bool validLoopTrackMask(LoopTrackMask tracks) noexcept {
 return tracks!=0&&(tracks&~allLoopTracks)==0;
}
constexpr bool includesLoopTrack(LoopTrackMask tracks,unsigned track) noexcept {
 return (tracks&singleLoopTrack(track))!=0;
}
}
