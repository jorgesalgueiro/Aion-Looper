// SPDX-License-Identifier: AGPL-3.0-only
#include "LoopBank.h"
namespace aion {
bool LoopBank::setDusk(unsigned id, const DuskSettings &settings, std::uint32_t request,
                       std::uint64_t clearEpoch, bool checkEpoch, bool midi, std::uint16_t mask) noexcept {
    if (id >= trackCount || (!request && !midi) || !mask || (mask & ~0x1ff) || !validDuskSettings(settings) ||
        (checkEpoch && clearEpoch != tracks[id].clearEpoch) ||
        tracks[id].info.duskSettingsRevision == UINT64_MAX)
        return false;
    auto &owner = (*dusks)[id];
    if (!owner.sampleRate())
        return false;
    auto candidate = tracks[id].info.dusk;
    if (!patchDuskSettings(candidate, settings, mask))
        return false;
    if (!owner.set(candidate))
        return false;
    cancelEffectsRestore(id);
    auto &info = tracks[id].info;
    info.dusk = candidate;
    if (!midi)
        info.duskRequest = request;
    ++info.duskSettingsRevision;
    return true;
}
void LoopBank::resetDusk(unsigned id) noexcept {
    if (id >= trackCount)
        return;
    (*dusks)[id].reset();
}
Stereo LoopBank::tickDusk(unsigned id, Stereo input) noexcept {
    float l = input.left, r = input.right;
    const float il[1]{input.left}, ir[1]{input.right};
    if ((*dusks)[id].process(std::span<const float>(il, 1), std::span<const float>(ir, 1),
                             std::span<float>(&l, 1), std::span<float>(&r, 1)))
        return {l, r};
    return input;
}
} // namespace aion
