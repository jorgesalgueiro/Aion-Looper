// SPDX-License-Identifier: AGPL-3.0-only
// Per-sampler regular effect chain state. The sampler owns its own bounded
// settings/runtime so a sampler chain can never touch a loop, input or drone
// chain. The chain order uses the same append-only SignalChain routing text as
// regular loop tracks; unsupported known letters remain canonical metadata and
// are ignored by the bounded sampler DSP (never silently dropped).
#pragma once
#include "CompressorSettings.h"
#include "DelaySettings.h"
#include "DriveSettings.h"
#include "DuskSettings.h"
#include "EqSettings.h"
#include "GrizSettings.h"
#include "ReverbSettings.h"
#include "SignalChain.h"
#include "ZigZSettings.h"
#include <array>
#include <cstdint>
#include <string_view>

namespace aion {
// Regular effects the native sampler audio owner can render through the shared
// loop kernels. Reverse is a separate pre-FX source control, like loop tracks.
inline constexpr std::string_view samplerSupportedEffectCodes{"QCTFODBKZG"};

inline constexpr bool samplerEffectSupported(char code) noexcept {
    return samplerSupportedEffectCodes.find(code) != std::string_view::npos;
}

// New samplers and legacy state missing chain data receive the regular loop
// default chain restricted to the sampler-supported effect set. Explicitly
// empty chains remain exact bypass and custom saved chains stay verbatim.
inline constexpr SignalChain defaultSamplerSignalChain() noexcept {
    SignalChain chain;
    chain.codes = {};
    chain.size = 0;
    for (const char code : defaultSignalChain)
        if (samplerEffectSupported(code) && chain.size < chain.codes.size())
            chain.codes[chain.size++] = code;
    return chain;
}
inline constexpr SignalChain defaultSamplerChain = defaultSamplerSignalChain();

struct SamplerFxSettings {
    SignalChain chain = defaultSamplerChain; // Explicitly cleared empty stays exact bypass.
    EqSettings equalizer{};
    CompressorSettings compressor{};
    DriveBank drives = defaultDriveBank();
    DelaySettings delay{};
    ReverbSettings reverb{};
    DuskSettings dusk{};
    ZigZSettings zigZ{};
    GrizSettings griz{};
    // Non-destructive chain Reverse: mirrors source playback without changing
    // the immutable stored clip. Distinct from the destructive sampler transform.
    bool reverse = false;
    // Message owner bumps this for every accepted edit; the audio owner applies
    // one coherent snapshot exactly once.
    std::uint32_t revision = 0;
    bool operator==(const SamplerFxSettings&) const noexcept = default;
};

inline bool validSamplerFxSettings(const SamplerFxSettings& fx) noexcept {
    if (fx.chain.size > fx.chain.codes.size()) return false;
    if (fx.chain.size) {
        if (!validSignalChain(fx.chain)) return false;
    } else {
        for (const char code : fx.chain.codes) if (code) return false;
    }
    for (unsigned i = 0; i < fx.chain.codes.size(); ++i)
        if (i >= fx.chain.size && fx.chain.codes[i]) return false;
    if (fx.reverb.engine != ReverbEngine::convolution) return false;
    return validEqSettings(fx.equalizer) && validCompressorSettings(fx.compressor)
        && validDriveBank(fx.drives) && validDelaySettings(fx.delay)
        && validReverbSettings(fx.reverb) && validDuskSettings(fx.dusk)
        && validZigZSettings(fx.zigZ) && validGrizSettings(fx.griz);
}
} // namespace aion
