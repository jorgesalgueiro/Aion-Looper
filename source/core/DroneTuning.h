// SPDX-License-Identifier: AGPL-3.0-only
// Preserved reference drone tuning and scale table. Shared by the analog voice
// bank and the spectral freeze foundation so both map notes through the same
// stable scale IDs and tuning references.
#pragma once
#include <cmath>
#include <cstdint>

namespace aion {

// Preserved reference scale table (resources/ui/Modules/effects.js). Intervals
// are semitones from C2 (MIDI 36). `a4` retunes the A4 reference while `rootHz`
// pins the C2 root: these are different operations and keep their old meanings.
struct DroneScaleData { const float* intervals; unsigned count; float a4; float rootHz; };
inline constexpr float droneScale0[] = {0, 12, 24};
inline constexpr float droneScale1[] = {0, 4, 7, 12};
inline constexpr float droneScale2[] = {0, 3, 7, 12};
inline constexpr float droneScale3[] = {0, 7, 12};
inline constexpr float droneScale4[] = {0, 2, 4, 7, 9};
inline constexpr float droneScale5[] = {0, 3, 5, 7, 10};
inline constexpr float droneScale6[] = {0, 2, 4, 6, 8, 10};
inline constexpr float droneScale7[] = {0, 3, 6, 9};
inline constexpr float droneScale8[] = {0, 4, 7, 11};
inline constexpr float droneScale9[] = {0, 3, 7, 10};
inline constexpr float droneScale10[] = {0, 1, 5, 7, 8};
inline constexpr float droneScale11[] = {0, 1, 4, 5, 7, 8, 11};
inline constexpr float droneScale12[] = {0, 2, 3, 5, 7, 8, 10};
inline constexpr float droneScale13[] = {0, 2, 4, 5, 7, 9, 11};
inline constexpr float droneScale14[] = {-12, 0, 12};
inline constexpr float droneScale15[] = {0, 5, 12};
inline constexpr float droneScale16[] = {0, 7};
inline constexpr float droneScale17[] = {0, 4, 7, 10};
inline constexpr float droneScale18[] = {0, 3, 6, 10};
inline constexpr float droneScale19[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
inline constexpr float droneScale20[] = {0, 2.04f, 3.86f, 4.98f, 7.02f, 8.84f, 10.88f};
inline constexpr float droneScale21[] = {0, 2, 4, 7, 9};
inline constexpr float droneScale22[] = {0, 2, 4, 6, 7, 9, 11};
inline constexpr float droneScale23[] = {0, 7, 12};
inline constexpr float droneScale24[] = {0, 2.04f, 3.86f, 5.51f, 7.02f, 8.41f, 9.69f, 10.88f};
inline constexpr float droneScale25[] = {0, 1, 3, 5, 6, 8, 10};
inline constexpr float droneScale26[] = {0, 1, 6, 7, 11};
inline constexpr float droneScale27[] = {0, 3, 4, 7, 8, 11};
inline constexpr float droneScale28[] = {0, 2, 3, 5, 6, 8, 9, 11};
inline constexpr float droneScale29[] = {0, 7, 12};
inline constexpr float droneScale30[] = {0, 7, 12};
inline constexpr float droneScale31[] = {0, 1, 2, 6, 7, 8};
inline constexpr float droneScale32[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
inline constexpr float droneScale33[] = {0, 2, 3.5f, 5, 7, 9, 10.5f};
inline constexpr float droneScale34[] = {0, 1, 3.5f, 5, 7, 8, 11};
inline constexpr float droneScale35[] = {0, .5f, 1, 1.5f, 2, 2.5f, 3, 3.5f, 4, 4.5f, 5, 5.5f, 6, 6.5f, 7, 7.5f, 8, 8.5f, 9, 9.5f, 10, 10.5f, 11, 11.5f};
inline constexpr float droneScale36[] = {0, 1.46f, 2.93f, 4.39f, 5.85f, 7.32f, 8.78f, 10.24f, 11.71f};
inline constexpr float droneScale37[] = {0, 1.26f, 2.53f, 3.79f, 5.05f, 6.32f, 7.58f, 8.84f, 10.11f, 11.37f};
inline constexpr DroneScaleData droneScaleTable[] = {
    {droneScale0, 3, 0, 0}, {droneScale1, 4, 0, 0}, {droneScale2, 4, 0, 0}, {droneScale3, 3, 0, 0},
    {droneScale4, 5, 0, 0}, {droneScale5, 5, 0, 0}, {droneScale6, 6, 0, 0}, {droneScale7, 4, 0, 0},
    {droneScale8, 4, 0, 0}, {droneScale9, 4, 0, 0}, {droneScale10, 5, 0, 0}, {droneScale11, 7, 0, 0},
    {droneScale12, 7, 0, 0}, {droneScale13, 7, 0, 0}, {droneScale14, 3, 0, 0}, {droneScale15, 3, 0, 0},
    {droneScale16, 2, 0, 0}, {droneScale17, 4, 0, 0}, {droneScale18, 4, 0, 0}, {droneScale19, 12, 0, 0},
    {droneScale20, 7, 432, 0}, {droneScale21, 5, 528, 0}, {droneScale22, 7, 444, 0}, {droneScale23, 3, 0, 111},
    {droneScale24, 8, 0, 111}, {droneScale25, 7, 666, 0}, {droneScale26, 5, 432, 0}, {droneScale27, 6, 666, 0},
    {droneScale28, 8, 666, 0}, {droneScale29, 3, 436, 0}, {droneScale30, 3, 444, 0}, {droneScale31, 6, 440, 0},
    {droneScale32, 12, 466, 0}, {droneScale33, 7, 440, 0}, {droneScale34, 7, 432, 0}, {droneScale35, 24, 440, 0},
    {droneScale36, 9, 0, 121}, {droneScale37, 10, 432, 0}};
inline constexpr unsigned droneScaleTableCount = sizeof(droneScaleTable) / sizeof(droneScaleTable[0]);
inline const DroneScaleData* droneScaleAt(unsigned index) noexcept {
    return index < droneScaleTableCount ? &droneScaleTable[index] : nullptr;
}
inline double dronePitchRatio(double semitones) noexcept { return std::exp2(semitones / 12.0); }
// Exact reference note->frequency: rootHz pins C2, a4 retunes A4, otherwise 440.
inline double droneFrequency(unsigned scale, double midiNote) noexcept {
    if (const auto* entry = droneScaleAt(scale)) {
        if (entry->rootHz > 0) return static_cast<double>(entry->rootHz) * dronePitchRatio(midiNote - 36.0);
        if (entry->a4 > 0) return static_cast<double>(entry->a4) * dronePitchRatio(midiNote - 69.0);
    }
    return 440.0 * dronePitchRatio(midiNote - 69.0);
}

} // namespace aion
