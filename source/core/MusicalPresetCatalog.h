// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "core/ArpSettings.h"
#include "core/CompressorSettings.h"
#include "core/DelaySettings.h"
#include "core/DriveSettings.h"
#include "core/DuskSettings.h"
#include "core/EqSettings.h"
#include "core/GrizSettings.h"
#include "core/ReverbSettings.h"
#include "core/SignalChain.h"
#include "core/ZigZSettings.h"
#include "core/InputMixer.h"
#include "core/SamplerFxSettings.h"
#include <array>
#include <cstddef>
#include <string_view>

namespace aion {
// Curated musical factory presets shared by loop, input, drone and sampler FX.
// These are FX/order/enable recipes only: synth notes, samples, mixer/routing,
// transport and media are never part of a full preset.
enum class MusicalPresetTarget : std::uint8_t { loop, input, drone, sampler };
struct MusicalPresetInfo {
    std::string_view name;
    std::string_view group;
    std::string_view order; // canonical loop/input order (Q C A T F O D B K Z G)
};
struct MusicalPresetSettings {
    EqSettings equalizer{};
    CompressorSettings compressor{};
    ArpSettings arp{};
    DriveBank drives{};
    DelaySettings delay{};
    ReverbSettings reverb{};
    DuskSettings dusk{};
    ZigZSettings zigZ{};
    GrizSettings griz{};
    bool operator==(const MusicalPresetSettings&) const noexcept = default;
};
inline constexpr std::string_view inputDefaultChainOrder{"QCATFODBKZG"};
std::size_t musicalPresetCount() noexcept;
const MusicalPresetInfo* musicalPresets() noexcept;
const MusicalPresetInfo* findMusicalPreset(std::string_view name) noexcept;
const MusicalPresetSettings* musicalPresetSettings(std::string_view name) noexcept;
// Target-adapted canonical order. Drone/sampler omit A (Arp Delay is not
// exposed by their regular UI), V is never included. Returns an empty chain if
// unknown.
SignalChain musicalPresetOrder(std::string_view name, MusicalPresetTarget target) noexcept;
// True when an input native-only order names a curated musical input order or
// a representable legacy factory chain order. Chain-preset recall for these
// orders changes native order only and preserves existing hosted placements;
// arbitrary typed native-only chains retain their historical manual semantics.
bool isFactoryInputChainOrder(std::string_view order) noexcept;
// Native default input chain: 11 real native placements in order
// QCATFODBKZG, every effect bypassed so a fresh input is neutral.
InputFxChain defaultInputFxChain() noexcept;
InputFxChain musicalPresetInputChain(std::string_view name) noexcept;
bool buildMusicalPresetSampler(std::string_view name, SamplerFxSettings& out) noexcept;
// True only for the curated presets above (not the legacy 21 reference ones).
bool isMusicalPreset(std::string_view name) noexcept;
}
