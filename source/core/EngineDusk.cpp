// SPDX-License-Identifier: AGPL-3.0-only
#include "Engine.h"
namespace aion {
bool Engine::applyDuskMidi(unsigned track, unsigned p, unsigned cc) noexcept {
    if (track >= LoopBank::trackCount || p >= 8 || cc > 127 || !duskMidiEnabled() ||
        coordinatedDuskBank.load(std::memory_order_acquire) || pendingArpBank.active)
        return false;
    const auto old = loops.trackView(track);
    auto candidate = old.dusk;
    if (!setDuskControl(candidate, p, duskMidiValue(p, cc)))
        return false;
    return loops.setDusk(track, candidate, old.duskRequest, old.clearEpoch, true, true,
                         static_cast<std::uint16_t>(1u << p));
}
} // namespace aion
