// SPDX-License-Identifier: AGPL-3.0-only
#include "DuskSettings.h"
#include <cmath>
namespace aion {
bool patchDuskSettings(DuskSettings &s, const DuskSettings &patch, std::uint16_t mask) noexcept {
    if (!mask || (mask & ~0x1ff) || !validDuskSettings(s) || !validDuskSettings(patch))
        return false;
    auto next = s;
    if ((mask & 0xff) == 0xff) {
        next.values = patch.values;
        next.preset = patch.preset;
    } else
        for (unsigned p = 0; p < 8; ++p)
            if (mask & (1u << p)) {
                next.values[p] = patch.values[p];
                next.preset = 0;
            }
    if (mask & 0x100)
        next.enabled = patch.enabled;
    if (!validDuskSettings(next))
        return false;
    s = next;
    return true;
}
bool validDuskSettings(const DuskSettings &s) noexcept {
    for (unsigned p = 0; p < s.values.size(); ++p)
        if (!std::isfinite(s.values[p]) || s.values[p] < duskControls[p].minimum ||
            s.values[p] > duskControls[p].maximum)
            return false;
    if (s.preset > duskPresetValues.size())
        return false;
    return !s.preset || s.values == duskPresetValues[s.preset - 1];
}
bool setDuskControl(DuskSettings &s, unsigned p, double value) noexcept {
    if (p >= s.values.size() || !std::isfinite(value) || value < duskControls[p].minimum ||
        value > duskControls[p].maximum || !validDuskSettings(s))
        return false;
    s.values[p] = value == 0 ? 0 : value;
    s.preset = 0;
    return true;
}
bool applyDuskPreset(DuskSettings &s, unsigned id) noexcept {
    if (!id || id > duskPresetValues.size() || !validDuskSettings(s))
        return false;
    s.values = duskPresetValues[id - 1];
    s.preset = static_cast<std::uint8_t>(id);
    return true;
}
} // namespace aion
