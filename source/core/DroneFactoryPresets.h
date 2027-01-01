// SPDX-License-Identifier: AGPL-3.0-only
// Preserved reference factory drone synth presets (resources/ui/Modules/effects.js
// DRONE_PRESETS, read-only reference data). The shared native snapshot, CLI and
// drone card recall all derive from this single catalog. Goth Pad uses a longer gate and
// adjusted level for the native envelopes. Enum parameters retain their reference text for snapshot
// output while the number is the native enum index applied internally.
#pragma once
#include <cstddef>
#include <string_view>

namespace aion {

struct DroneFactoryPresetParam {
    const char* key;
    const char* text; // Non-null for enum parameters: reference text shown in the catalog.
    double number;    // Numeric value, or native enum index when text is non-null.
};
struct DroneFactoryPreset {
    const char* name;
    const char* group;
    const DroneFactoryPresetParam* params;
    std::size_t count;
};

inline constexpr DroneFactoryPresetParam dronePresetInit[] = {
    {"volume", nullptr, 0.25},
    {"detune", nullptr, 5},
    {"unison", nullptr, 0.3},
    {"subMix", nullptr, 0.5},
    {"noiseMix", nullptr, 0},
    {"cutoff", nullptr, 1200},
    {"res", nullptr, 5},
    {"envMod", nullptr, 500},
    {"attack", nullptr, 0.05},
    {"decay", nullptr, 0.2},
    {"sustain", nullptr, 0.8},
    {"release", nullptr, 0.5},
    {"punch", nullptr, 0},
    {"fmAmt", nullptr, 0},
    {"lfoRate", nullptr, 1},
    {"lfoDepth", nullptr, 0},
    {"glide", nullptr, 0.1},
    {"filterType", "lowpass", 0},
    {"osc1Type", "triangle", 1},
    {"osc2Type", "sawtooth", 2},
};

inline constexpr DroneFactoryPresetParam dronePresetGothPad[] = {
    {"volume", nullptr, 0.55},
    {"rate", nullptr, 1},
    {"detune", nullptr, 22},
    {"unison", nullptr, 0.6},
    {"subMix", nullptr, 0.35},
    {"noiseMix", nullptr, 0.03},
    {"cutoff", nullptr, 700},
    {"res", nullptr, 3},
    {"envMod", nullptr, 80},
    {"attack", nullptr, 1.5},
    {"decay", nullptr, 1.2},
    {"sustain", nullptr, 1},
    {"release", nullptr, 3},
    {"lfoRate", nullptr, 0.15},
    {"lfoDepth", nullptr, 180},
    {"glide", nullptr, 0.8},
    {"filterType", "lowpass", 0},
    {"osc1Type", "sawtooth", 2},
    {"osc2Type", "triangle", 1},
};

inline constexpr DroneFactoryPresetParam dronePresetWitchLead[] = {
    {"volume", nullptr, 0.35},
    {"detune", nullptr, 35},
    {"unison", nullptr, 0.55},
    {"subMix", nullptr, 0.5},
    {"noiseMix", nullptr, 0.08},
    {"cutoff", nullptr, 2400},
    {"res", nullptr, 14},
    {"envMod", nullptr, -400},
    {"attack", nullptr, 0.04},
    {"decay", nullptr, 0.25},
    {"sustain", nullptr, 0.65},
    {"release", nullptr, 0.5},
    {"lfoRate", nullptr, 5},
    {"lfoDepth", nullptr, 120},
    {"glide", nullptr, 0.15},
    {"filterType", "lowpass", 0},
    {"osc1Type", "sawtooth", 2},
    {"osc2Type", "sawtooth", 2},
};

inline constexpr DroneFactoryPresetParam dronePresetSummitDrone[] = {
    {"volume", nullptr, 0.6},
    {"detune", nullptr, 15},
    {"unison", nullptr, 0.5},
    {"subMix", nullptr, 0.9},
    {"noiseMix", nullptr, 0.05},
    {"cutoff", nullptr, 400},
    {"res", nullptr, 2},
    {"envMod", nullptr, 0},
    {"drive", nullptr, 80},
    {"attack", nullptr, 2},
    {"decay", nullptr, 1},
    {"sustain", nullptr, 1},
    {"release", nullptr, 4},
    {"lfoRate", nullptr, 0.1},
    {"lfoDepth", nullptr, 20},
    {"glide", nullptr, 0.1},
    {"filterType", "lowpass", 0},
    {"osc1Type", "sawtooth", 2},
    {"osc2Type", "square", 3},
    {"rate", nullptr, 1},
};

inline constexpr DroneFactoryPresetParam dronePresetCinematic[] = {
    {"volume", nullptr, 0.35},
    {"detune", nullptr, 8},
    {"unison", nullptr, 0.5},
    {"subMix", nullptr, 0.45},
    {"noiseMix", nullptr, 0.02},
    {"cutoff", nullptr, 750},
    {"res", nullptr, 4},
    {"envMod", nullptr, 250},
    {"attack", nullptr, 0.5},
    {"decay", nullptr, 1},
    {"sustain", nullptr, 0.9},
    {"release", nullptr, 2},
    {"lfoRate", nullptr, 2},
    {"lfoDepth", nullptr, 80},
    {"glide", nullptr, 0.3},
    {"filterType", "lowpass", 0},
    {"osc1Type", "sawtooth", 2},
    {"osc2Type", "sawtooth", 2},
};

inline constexpr DroneFactoryPresetParam dronePresetDeepSpace[] = {
    {"volume", nullptr, 0.3},
    {"detune", nullptr, 12},
    {"unison", nullptr, 0.4},
    {"subMix", nullptr, 0.6},
    {"noiseMix", nullptr, 0.08},
    {"cutoff", nullptr, 350},
    {"res", nullptr, 6},
    {"envMod", nullptr, 100},
    {"attack", nullptr, 2.5},
    {"decay", nullptr, 1.5},
    {"sustain", nullptr, 1},
    {"release", nullptr, 5},
    {"lfoRate", nullptr, 0.05},
    {"lfoDepth", nullptr, 100},
    {"glide", nullptr, 0.5},
    {"filterType", "lowpass", 0},
    {"osc1Type", "sawtooth", 2},
    {"osc2Type", "triangle", 1},
};

inline constexpr DroneFactoryPresetParam dronePresetAnxiety[] = {
    {"volume", nullptr, 0.25},
    {"detune", nullptr, 50},
    {"unison", nullptr, 0.35},
    {"subMix", nullptr, 0},
    {"noiseMix", nullptr, 0.15},
    {"cutoff", nullptr, 3000},
    {"res", nullptr, 20},
    {"envMod", nullptr, 0},
    {"attack", nullptr, 0.02},
    {"decay", nullptr, 0.15},
    {"sustain", nullptr, 0.4},
    {"release", nullptr, 0.25},
    {"lfoRate", nullptr, 18},
    {"lfoDepth", nullptr, 600},
    {"glide", nullptr, 0},
    {"filterType", "notch", 3},
    {"osc1Type", "sawtooth", 2},
    {"osc2Type", "sawtooth", 2},
};

inline constexpr DroneFactoryPresetParam dronePresetDarkKick[] = {
    {"volume", nullptr, 0.95},
    {"detune", nullptr, 0},
    {"unison", nullptr, 0},
    {"subMix", nullptr, 0.8},
    {"noiseMix", nullptr, 0.02},
    {"cutoff", nullptr, 80},
    {"res", nullptr, 1},
    {"envMod", nullptr, 4000},
    {"attack", nullptr, 0.001},
    {"decay", nullptr, 0.3},
    {"sustain", nullptr, 0},
    {"release", nullptr, 0.2},
    {"punch", nullptr, 250},
    {"fmAmt", nullptr, 0},
    {"lfoRate", nullptr, 0},
    {"lfoDepth", nullptr, 0},
    {"glide", nullptr, 0},
    {"filterType", "lowpass", 0},
    {"osc1Type", "sine", 0},
    {"osc2Type", "sine", 0},
};

inline constexpr DroneFactoryPresetParam dronePresetSynTom[] = {
    {"volume", nullptr, 0.85},
    {"detune", nullptr, 3},
    {"unison", nullptr, 0},
    {"subMix", nullptr, 0.7},
    {"noiseMix", nullptr, 0.02},
    {"cutoff", nullptr, 120},
    {"res", nullptr, 2},
    {"envMod", nullptr, 600},
    {"attack", nullptr, 0.001},
    {"decay", nullptr, 0.4},
    {"sustain", nullptr, 0},
    {"release", nullptr, 0.4},
    {"punch", nullptr, 400},
    {"fmAmt", nullptr, 20},
    {"lfoRate", nullptr, 0},
    {"lfoDepth", nullptr, 0},
    {"glide", nullptr, 0},
    {"filterType", "lowpass", 0},
    {"osc1Type", "sine", 0},
    {"osc2Type", "triangle", 1},
};

inline constexpr DroneFactoryPresetParam dronePresetIndusCymbal[] = {
    {"volume", nullptr, 0.7},
    {"detune", nullptr, 50},
    {"unison", nullptr, 0.2},
    {"subMix", nullptr, 0},
    {"noiseMix", nullptr, 0.6},
    {"cutoff", nullptr, 4000},
    {"res", nullptr, 2},
    {"envMod", nullptr, 0},
    {"attack", nullptr, 0.001},
    {"decay", nullptr, 1},
    {"sustain", nullptr, 0.2},
    {"release", nullptr, 1.5},
    {"punch", nullptr, 0},
    {"fmAmt", nullptr, 4500},
    {"lfoRate", nullptr, 12},
    {"lfoDepth", nullptr, 500},
    {"glide", nullptr, 0},
    {"filterType", "highpass", 1},
    {"osc1Type", "square", 3},
    {"osc2Type", "sawtooth", 2},
    {"noiseType", "white", 0},
};

inline constexpr DroneFactoryPresetParam dronePresetMetalCrash[] = {
    {"volume", nullptr, 0.6},
    {"detune", nullptr, 45},
    {"unison", nullptr, 0.25},
    {"subMix", nullptr, 0},
    {"noiseMix", nullptr, 0.8},
    {"cutoff", nullptr, 2500},
    {"res", nullptr, 8},
    {"envMod", nullptr, 2000},
    {"attack", nullptr, 0.01},
    {"decay", nullptr, 1},
    {"sustain", nullptr, 0.1},
    {"release", nullptr, 2},
    {"punch", nullptr, 100},
    {"fmAmt", nullptr, 3000},
    {"lfoRate", nullptr, 8},
    {"lfoDepth", nullptr, 0},
    {"glide", nullptr, 0},
    {"filterType", "highpass", 1},
    {"osc1Type", "square", 3},
    {"osc2Type", "square", 3},
    {"noiseType", "white", 0},
};

inline constexpr DroneFactoryPresetParam dronePresetNoiseHat[] = {
    {"volume", nullptr, 0.6},
    {"detune", nullptr, 0},
    {"unison", nullptr, 0},
    {"subMix", nullptr, 0},
    {"noiseMix", nullptr, 0.9},
    {"cutoff", nullptr, 6000},
    {"res", nullptr, 1},
    {"envMod", nullptr, -2000},
    {"attack", nullptr, 0.001},
    {"decay", nullptr, 0.1},
    {"sustain", nullptr, 0},
    {"release", nullptr, 0.08},
    {"punch", nullptr, 0},
    {"fmAmt", nullptr, 1000},
    {"lfoRate", nullptr, 0},
    {"lfoDepth", nullptr, 0},
    {"glide", nullptr, 0},
    {"filterType", "highpass", 1},
    {"osc1Type", "sine", 0},
    {"osc2Type", "sine", 0},
    {"noiseType", "white", 0},
};

inline constexpr DroneFactoryPresetParam dronePresetIndustrialSnare[] = {
    {"volume", nullptr, 0.85},
    {"detune", nullptr, 0},
    {"unison", nullptr, 0},
    {"subMix", nullptr, 0.3},
    {"noiseMix", nullptr, 0.85},
    {"cutoff", nullptr, 700},
    {"res", nullptr, 1},
    {"envMod", nullptr, 3500},
    {"drive", nullptr, 100},
    {"attack", nullptr, 0.001},
    {"decay", nullptr, 0.2},
    {"sustain", nullptr, 0},
    {"release", nullptr, 0.25},
    {"punch", nullptr, 600},
    {"fmAmt", nullptr, 800},
    {"lfoRate", nullptr, 0},
    {"lfoDepth", nullptr, 0},
    {"filterType", "lowpass", 0},
    {"osc1Type", "sine", 0},
    {"osc2Type", "sine", 0},
    {"noiseType", "white", 0},
};

inline constexpr DroneFactoryPresetParam dronePresetDataStream[] = {
    {"volume", nullptr, 0.4},
    {"detune", nullptr, 0},
    {"unison", nullptr, 0.1},
    {"subMix", nullptr, 0},
    {"noiseMix", nullptr, 0.9},
    {"cutoff", nullptr, 12000},
    {"res", nullptr, 5},
    {"envMod", nullptr, 0},
    {"attack", nullptr, 0.001},
    {"decay", nullptr, 0.1},
    {"sustain", nullptr, 0},
    {"release", nullptr, 0.05},
    {"punch", nullptr, 0},
    {"fmAmt", nullptr, 2000},
    {"lfoRate", nullptr, 0},
    {"lfoDepth", nullptr, 0},
    {"glide", nullptr, 0},
    {"filterType", "highpass", 1},
    {"osc1Type", "sine", 0},
    {"osc2Type", "sine", 0},
};

inline constexpr DroneFactoryPresetParam dronePresetHappyKick[] = {
    {"volume", nullptr, 0.9},
    {"detune", nullptr, 0},
    {"unison", nullptr, 0},
    {"subMix", nullptr, 0.8},
    {"noiseMix", nullptr, 0},
    {"cutoff", nullptr, 100},
    {"res", nullptr, 1},
    {"envMod", nullptr, 5000},
    {"attack", nullptr, 0.001},
    {"decay", nullptr, 0.2},
    {"sustain", nullptr, 0},
    {"release", nullptr, 0.2},
    {"punch", nullptr, 300},
    {"fmAmt", nullptr, 0},
    {"lfoRate", nullptr, 0},
    {"lfoDepth", nullptr, 0},
    {"glide", nullptr, 0},
    {"filterType", "lowpass", 0},
    {"osc1Type", "sine", 0},
    {"osc2Type", "sine", 0},
};

inline constexpr DroneFactoryPresetParam dronePresetHappySnare[] = {
    {"volume", nullptr, 0.8},
    {"detune", nullptr, 0},
    {"unison", nullptr, 0},
    {"subMix", nullptr, 0.2},
    {"noiseMix", nullptr, 0.8},
    {"cutoff", nullptr, 2000},
    {"res", nullptr, 2},
    {"envMod", nullptr, 1000},
    {"attack", nullptr, 0.001},
    {"decay", nullptr, 0.2},
    {"sustain", nullptr, 0},
    {"release", nullptr, 0.2},
    {"punch", nullptr, 100},
    {"fmAmt", nullptr, 200},
    {"lfoRate", nullptr, 0},
    {"lfoDepth", nullptr, 0},
    {"glide", nullptr, 0},
    {"filterType", "highpass", 1},
    {"osc1Type", "triangle", 1},
    {"osc2Type", "sine", 0},
    {"noiseType", "white", 0},
};

inline constexpr DroneFactoryPresetParam dronePresetHappyHihat[] = {
    {"volume", nullptr, 0.6},
    {"detune", nullptr, 0},
    {"unison", nullptr, 0},
    {"subMix", nullptr, 0},
    {"noiseMix", nullptr, 0.9},
    {"cutoff", nullptr, 6000},
    {"res", nullptr, 1},
    {"envMod", nullptr, -1000},
    {"attack", nullptr, 0.001},
    {"decay", nullptr, 0.1},
    {"sustain", nullptr, 0},
    {"release", nullptr, 0.05},
    {"punch", nullptr, 0},
    {"fmAmt", nullptr, 0},
    {"lfoRate", nullptr, 0},
    {"lfoDepth", nullptr, 0},
    {"glide", nullptr, 0},
    {"filterType", "highpass", 1},
    {"osc1Type", "sine", 0},
    {"osc2Type", "sine", 0},
    {"noiseType", "white", 0},
};

inline constexpr DroneFactoryPresetParam dronePresetHappyTom[] = {
    {"volume", nullptr, 0.8},
    {"detune", nullptr, 5},
    {"unison", nullptr, 0},
    {"subMix", nullptr, 0.6},
    {"noiseMix", nullptr, 0},
    {"cutoff", nullptr, 300},
    {"res", nullptr, 2},
    {"envMod", nullptr, 800},
    {"attack", nullptr, 0.001},
    {"decay", nullptr, 0.3},
    {"sustain", nullptr, 0},
    {"release", nullptr, 0.4},
    {"punch", nullptr, 150},
    {"fmAmt", nullptr, 50},
    {"lfoRate", nullptr, 0},
    {"lfoDepth", nullptr, 0},
    {"glide", nullptr, 0},
    {"filterType", "lowpass", 0},
    {"osc1Type", "sine", 0},
    {"osc2Type", "triangle", 1},
};

inline constexpr DroneFactoryPresetParam dronePresetColdBass[] = {
    {"volume", nullptr, 0.5},
    {"detune", nullptr, 8},
    {"unison", nullptr, 0.15},
    {"subMix", nullptr, 0.9},
    {"noiseMix", nullptr, 0},
    {"cutoff", nullptr, 280},
    {"res", nullptr, 6},
    {"envMod", nullptr, 400},
    {"attack", nullptr, 0.01},
    {"decay", nullptr, 0.2},
    {"sustain", nullptr, 0.8},
    {"release", nullptr, 0.2},
    {"punch", nullptr, 100},
    {"fmAmt", nullptr, 0},
    {"lfoRate", nullptr, 0.2},
    {"lfoDepth", nullptr, 20},
    {"glide", nullptr, 0.05},
    {"filterType", "lowpass", 0},
    {"osc1Type", "sawtooth", 2},
    {"osc2Type", "square", 3},
};

inline constexpr DroneFactoryPresetParam dronePresetDoppelganger[] = {
    {"volume", nullptr, 0.3},
    {"detune", nullptr, 18},
    {"unison", nullptr, 0.5},
    {"subMix", nullptr, 0.45},
    {"noiseMix", nullptr, 0.25},
    {"cutoff", nullptr, 550},
    {"res", nullptr, 10},
    {"envMod", nullptr, 500},
    {"attack", nullptr, 1},
    {"decay", nullptr, 0.6},
    {"sustain", nullptr, 0.8},
    {"release", nullptr, 3},
    {"lfoRate", nullptr, 0.08},
    {"lfoDepth", nullptr, 250},
    {"glide", nullptr, 0.6},
    {"filterType", "lowpass", 0},
    {"osc1Type", "square", 3},
    {"osc2Type", "square", 3},
};

inline constexpr DroneFactoryPresetParam dronePresetAcidRain[] = {
    {"volume", nullptr, 0.35},
    {"detune", nullptr, 10},
    {"unison", nullptr, 0.2},
    {"subMix", nullptr, 0.35},
    {"noiseMix", nullptr, 0},
    {"cutoff", nullptr, 900},
    {"res", nullptr, 24},
    {"envMod", nullptr, 1800},
    {"attack", nullptr, 0.01},
    {"decay", nullptr, 0.15},
    {"sustain", nullptr, 0.5},
    {"release", nullptr, 0.15},
    {"lfoRate", nullptr, 7},
    {"lfoDepth", nullptr, 500},
    {"glide", nullptr, 0.12},
    {"filterType", "lowpass", 0},
    {"osc1Type", "square", 3},
    {"osc2Type", "sawtooth", 2},
};

inline constexpr DroneFactoryPresetParam dronePresetHappyPluck[] = {
    {"volume", nullptr, 0.4},
    {"detune", nullptr, 3},
    {"unison", nullptr, 0.15},
    {"subMix", nullptr, 0.1},
    {"noiseMix", nullptr, 0},
    {"cutoff", nullptr, 1500},
    {"res", nullptr, 4},
    {"envMod", nullptr, 2000},
    {"attack", nullptr, 0.01},
    {"decay", nullptr, 0.2},
    {"sustain", nullptr, 0},
    {"release", nullptr, 0.3},
    {"punch", nullptr, 20},
    {"fmAmt", nullptr, 0},
    {"lfoRate", nullptr, 1},
    {"lfoDepth", nullptr, 0},
    {"glide", nullptr, 0},
    {"filterType", "lowpass", 0},
    {"osc1Type", "triangle", 1},
    {"osc2Type", "sine", 0},
};

inline constexpr DroneFactoryPresetParam dronePresetBrokenCircuit[] = {
    {"volume", nullptr, 0.4},
    {"detune", nullptr, 50},
    {"unison", nullptr, 0.25},
    {"subMix", nullptr, 0},
    {"noiseMix", nullptr, 0.25},
    {"cutoff", nullptr, 1400},
    {"res", nullptr, 22},
    {"envMod", nullptr, -1000},
    {"attack", nullptr, 0.01},
    {"decay", nullptr, 0.15},
    {"sustain", nullptr, 0.4},
    {"release", nullptr, 0.15},
    {"punch", nullptr, 0},
    {"fmAmt", nullptr, 1000},
    {"lfoRate", nullptr, 45},
    {"lfoDepth", nullptr, 1800},
    {"glide", nullptr, 0},
    {"filterType", "bandpass", 2},
    {"osc1Type", "square", 3},
    {"osc2Type", "triangle", 1},
};

// Model-specific factory sounds. The original 23 reference presets above stay
// verbatim in exact order and remain Analog; these appended entries carry an
// explicit model parameter and a per-model group via the native catalog.
inline constexpr DroneFactoryPresetParam dronePresetPulseKick[] = {
    {"model", "kick", 1}, {"volume", nullptr, 0.9}, {"pan", nullptr, 0}, {"drive", nullptr, 12},
    {"strike", nullptr, 0.62}, {"pitchAmount", nullptr, 26}, {"pitchDecay", nullptr, 0.028},
    {"ampDecay", nullptr, 0.32}, {"tone", nullptr, 0.52}, {"brightness", nullptr, 0.55},
    {"variation", nullptr, 0.15}, {"noiseMix", nullptr, 0.02},
};
inline constexpr DroneFactoryPresetParam dronePresetSubKick[] = {
    {"model", "kick", 1}, {"volume", nullptr, 0.95}, {"pan", nullptr, 0}, {"drive", nullptr, 6},
    {"strike", nullptr, 0.35}, {"pitchAmount", nullptr, 40}, {"pitchDecay", nullptr, 0.045},
    {"ampDecay", nullptr, 0.75}, {"tone", nullptr, 0.28}, {"brightness", nullptr, 0.35},
    {"variation", nullptr, 0.08}, {"noiseMix", nullptr, 0.0},
};
inline constexpr DroneFactoryPresetParam dronePresetIndustrialKick[] = {
    {"model", "kick", 1}, {"volume", nullptr, 0.88}, {"pan", nullptr, 0}, {"drive", nullptr, 55},
    {"strike", nullptr, 0.85}, {"pitchAmount", nullptr, 22}, {"pitchDecay", nullptr, 0.018},
    {"ampDecay", nullptr, 0.24}, {"tone", nullptr, 0.78}, {"brightness", nullptr, 0.8},
    {"variation", nullptr, 0.45}, {"noiseMix", nullptr, 0.08}, {"noiseType", "white", 0},
};
inline constexpr DroneFactoryPresetParam dronePresetTightKick[] = {
    {"model", "kick", 1}, {"volume", nullptr, 0.85}, {"pan", nullptr, 0}, {"drive", nullptr, 18},
    {"strike", nullptr, 0.72}, {"pitchAmount", nullptr, 30}, {"pitchDecay", nullptr, 0.012},
    {"ampDecay", nullptr, 0.14}, {"tone", nullptr, 0.66}, {"brightness", nullptr, 0.65},
    {"variation", nullptr, 0.12}, {"noiseMix", nullptr, 0.02},
};
inline constexpr DroneFactoryPresetParam dronePresetWarehouseKick[] = {
    {"model", "kick", 1}, {"volume", nullptr, 0.92}, {"pan", nullptr, 0}, {"drive", nullptr, 35},
    {"strike", nullptr, 0.55}, {"pitchAmount", nullptr, 34}, {"pitchDecay", nullptr, 0.032},
    {"ampDecay", nullptr, 0.48}, {"tone", nullptr, 0.46}, {"brightness", nullptr, 0.5},
    {"variation", nullptr, 0.3}, {"noiseMix", nullptr, 0.02},
};
inline constexpr DroneFactoryPresetParam dronePresetNoiseSnare[] = {
    {"model", "snare", 2}, {"volume", nullptr, 0.85}, {"pan", nullptr, 0}, {"drive", nullptr, 15},
    {"strike", nullptr, 0.7}, {"pitchAmount", nullptr, 18}, {"pitchDecay", nullptr, 0.025},
    {"ampDecay", nullptr, 0.22}, {"tone", nullptr, 0.58}, {"brightness", nullptr, 0.65},
    {"variation", nullptr, 0.2}, {"modal", nullptr, 0.45}, {"noiseMix", nullptr, 0.85},
    {"noiseType", "white", 0},
};
inline constexpr DroneFactoryPresetParam dronePresetIndustrialSnareModel[] = {
    {"model", "snare", 2}, {"volume", nullptr, 0.88}, {"pan", nullptr, 0}, {"drive", nullptr, 50},
    {"strike", nullptr, 0.82}, {"pitchAmount", nullptr, 24}, {"pitchDecay", nullptr, 0.018},
    {"ampDecay", nullptr, 0.28}, {"tone", nullptr, 0.72}, {"brightness", nullptr, 0.8},
    {"variation", nullptr, 0.4}, {"modal", nullptr, 0.6}, {"noiseMix", nullptr, 0.9},
    {"noiseType", "white", 0},
};
inline constexpr DroneFactoryPresetParam dronePresetRimShot[] = {
    {"model", "snare", 2}, {"volume", nullptr, 0.8}, {"pan", nullptr, 0}, {"drive", nullptr, 10},
    {"strike", nullptr, 0.9}, {"pitchAmount", nullptr, 14}, {"pitchDecay", nullptr, 0.01},
    {"ampDecay", nullptr, 0.09}, {"tone", nullptr, 0.85}, {"brightness", nullptr, 0.75},
    {"variation", nullptr, 0.22}, {"modal", nullptr, 0.25}, {"noiseMix", nullptr, 0.45},
    {"noiseType", "white", 0},
};
inline constexpr DroneFactoryPresetParam dronePresetDeepSnare[] = {
    {"model", "snare", 2}, {"volume", nullptr, 0.86}, {"pan", nullptr, 0}, {"drive", nullptr, 22},
    {"strike", nullptr, 0.6}, {"pitchAmount", nullptr, 20}, {"pitchDecay", nullptr, 0.035},
    {"ampDecay", nullptr, 0.34}, {"tone", nullptr, 0.42}, {"brightness", nullptr, 0.45},
    {"variation", nullptr, 0.25}, {"modal", nullptr, 0.7}, {"noiseMix", nullptr, 0.7},
    {"noiseType", "brown", 2},
};
inline constexpr DroneFactoryPresetParam dronePresetTapeSnare[] = {
    {"model", "snare", 2}, {"volume", nullptr, 0.82}, {"pan", nullptr, 0}, {"drive", nullptr, 30},
    {"strike", nullptr, 0.65}, {"pitchAmount", nullptr, 16}, {"pitchDecay", nullptr, 0.03},
    {"ampDecay", nullptr, 0.2}, {"tone", nullptr, 0.5}, {"brightness", nullptr, 0.55},
    {"variation", nullptr, 0.5}, {"modal", nullptr, 0.5}, {"noiseMix", nullptr, 0.75},
    {"noiseType", "pink", 1},
};
inline constexpr DroneFactoryPresetParam dronePresetIronBell[] = {
    {"model", "metallic", 3}, {"volume", nullptr, 0.78}, {"pan", nullptr, 0}, {"drive", nullptr, 8},
    {"strike", nullptr, 0.45}, {"pitchAmount", nullptr, 14}, {"pitchDecay", nullptr, 0.03},
    {"ampDecay", nullptr, 1.6}, {"tone", nullptr, 0.62}, {"brightness", nullptr, 0.55},
    {"variation", nullptr, 0.15}, {"modal", nullptr, 0.7},
};
inline constexpr DroneFactoryPresetParam dronePresetFoundryPlate[] = {
    {"model", "metallic", 3}, {"volume", nullptr, 0.8}, {"pan", nullptr, 0}, {"drive", nullptr, 25},
    {"strike", nullptr, 0.7}, {"pitchAmount", nullptr, 8}, {"pitchDecay", nullptr, 0.02},
    {"ampDecay", nullptr, 0.85}, {"tone", nullptr, 0.72}, {"brightness", nullptr, 0.65},
    {"variation", nullptr, 0.3}, {"modal", nullptr, 0.88},
};
inline constexpr DroneFactoryPresetParam dronePresetAnvilStrike[] = {
    {"model", "metallic", 3}, {"volume", nullptr, 0.88}, {"pan", nullptr, 0}, {"drive", nullptr, 35},
    {"strike", nullptr, 0.95}, {"pitchAmount", nullptr, 18}, {"pitchDecay", nullptr, 0.015},
    {"ampDecay", nullptr, 0.42}, {"tone", nullptr, 0.82}, {"brightness", nullptr, 0.85},
    {"variation", nullptr, 0.28}, {"modal", nullptr, 0.6},
};
inline constexpr DroneFactoryPresetParam dronePresetScrapMetal[] = {
    {"model", "metallic", 3}, {"volume", nullptr, 0.75}, {"pan", nullptr, 0}, {"drive", nullptr, 48},
    {"strike", nullptr, 0.8}, {"pitchAmount", nullptr, 12}, {"pitchDecay", nullptr, 0.025},
    {"ampDecay", nullptr, 0.6}, {"tone", nullptr, 0.68}, {"brightness", nullptr, 0.7},
    {"variation", nullptr, 0.85}, {"modal", nullptr, 0.95},
};
inline constexpr DroneFactoryPresetParam dronePresetMoonGong[] = {
    {"model", "metallic", 3}, {"volume", nullptr, 0.8}, {"pan", nullptr, 0}, {"drive", nullptr, 12},
    {"strike", nullptr, 0.5}, {"pitchAmount", nullptr, 10}, {"pitchDecay", nullptr, 0.04},
    {"ampDecay", nullptr, 2.4}, {"tone", nullptr, 0.48}, {"brightness", nullptr, 0.45},
    {"variation", nullptr, 0.2}, {"modal", nullptr, 0.9},
};
inline constexpr DroneFactoryPresetParam dronePresetFrozenCloud[] = {
    {"model", "texture", 4}, {"volume", nullptr, 0.35}, {"pan", nullptr, 0}, {"drive", nullptr, 4},
    {"tone", nullptr, 0.45}, {"brightness", nullptr, 0.45}, {"attack", nullptr, 0.8},
    {"decay", nullptr, 1.5}, {"sustain", nullptr, 0.85}, {"release", nullptr, 2.2},
    {"textureMorph", nullptr, 0.25}, {"textureMotion", nullptr, 0.22}, {"textureGrain", nullptr, 0.55},
    {"variation", nullptr, 0.15},
};
inline constexpr DroneFactoryPresetParam dronePresetGlassChoir[] = {
    {"model", "texture", 4}, {"volume", nullptr, 0.32}, {"pan", nullptr, 0}, {"drive", nullptr, 6},
    {"tone", nullptr, 0.78}, {"brightness", nullptr, 0.65}, {"attack", nullptr, 0.35},
    {"decay", nullptr, 1.0}, {"sustain", nullptr, 0.8}, {"release", nullptr, 1.8},
    {"textureMorph", nullptr, 0.72}, {"textureMotion", nullptr, 0.18}, {"textureGrain", nullptr, 0.28},
    {"variation", nullptr, 0.1},
};
inline constexpr DroneFactoryPresetParam dronePresetTapeDrift[] = {
    {"model", "texture", 4}, {"volume", nullptr, 0.4}, {"pan", nullptr, 0}, {"drive", nullptr, 18},
    {"tone", nullptr, 0.38}, {"brightness", nullptr, 0.35}, {"attack", nullptr, 0.12},
    {"decay", nullptr, 0.8}, {"sustain", nullptr, 0.7}, {"release", nullptr, 1.2},
    {"textureMorph", nullptr, 0.45}, {"textureMotion", nullptr, 0.48}, {"textureGrain", nullptr, 0.7},
    {"variation", nullptr, 0.4},
};
inline constexpr DroneFactoryPresetParam dronePresetGranularStorm[] = {
    {"model", "texture", 4}, {"volume", nullptr, 0.38}, {"pan", nullptr, 0}, {"drive", nullptr, 28},
    {"tone", nullptr, 0.62}, {"brightness", nullptr, 0.78}, {"attack", nullptr, 0.05},
    {"decay", nullptr, 0.5}, {"sustain", nullptr, 0.65}, {"release", nullptr, 0.9},
    {"textureMorph", nullptr, 0.58}, {"textureMotion", nullptr, 0.85}, {"textureGrain", nullptr, 0.2},
    {"variation", nullptr, 0.65},
};
inline constexpr DroneFactoryPresetParam dronePresetDustMotes[] = {
    {"model", "texture", 4}, {"volume", nullptr, 0.3}, {"pan", nullptr, 0}, {"drive", nullptr, 8},
    {"tone", nullptr, 0.52}, {"brightness", nullptr, 0.5}, {"attack", nullptr, 0.45},
    {"decay", nullptr, 1.2}, {"sustain", nullptr, 0.55}, {"release", nullptr, 1.5},
    {"textureMorph", nullptr, 0.15}, {"textureMotion", nullptr, 0.65}, {"textureGrain", nullptr, 0.88},
    {"variation", nullptr, 0.55},
};
inline constexpr DroneFactoryPresetParam dronePresetHandDrum[] = {
    {"model", "natural", 5}, {"volume", nullptr, 0.82}, {"pan", nullptr, 0}, {"drive", nullptr, 8},
    {"strike", nullptr, 0.65}, {"pitchAmount", nullptr, 16}, {"pitchDecay", nullptr, 0.03},
    {"ampDecay", nullptr, 0.45}, {"tone", nullptr, 0.55}, {"brightness", nullptr, 0.62},
    {"variation", nullptr, 0.28}, {"modal", nullptr, 0.5}, {"noiseMix", nullptr, 0.45},
    {"noiseType", "pink", 1},
};
inline constexpr DroneFactoryPresetParam dronePresetWoodBlock[] = {
    {"model", "natural", 5}, {"volume", nullptr, 0.8}, {"pan", nullptr, 0}, {"drive", nullptr, 4},
    {"strike", nullptr, 0.86}, {"pitchAmount", nullptr, 6}, {"pitchDecay", nullptr, 0.012},
    {"ampDecay", nullptr, 0.11}, {"tone", nullptr, 0.8}, {"brightness", nullptr, 0.72},
    {"variation", nullptr, 0.16}, {"modal", nullptr, 0.78}, {"noiseMix", nullptr, 0.3},
    {"noiseType", "white", 0},
};
inline constexpr DroneFactoryPresetParam dronePresetFrameDrum[] = {
    {"model", "natural", 5}, {"volume", nullptr, 0.84}, {"pan", nullptr, 0}, {"drive", nullptr, 10},
    {"strike", nullptr, 0.52}, {"pitchAmount", nullptr, 20}, {"pitchDecay", nullptr, 0.045},
    {"ampDecay", nullptr, 0.75}, {"tone", nullptr, 0.38}, {"brightness", nullptr, 0.48},
    {"variation", nullptr, 0.24}, {"modal", nullptr, 0.36}, {"noiseMix", nullptr, 0.58},
    {"noiseType", "brown", 2},
};
inline constexpr DroneFactoryPresetParam dronePresetLogDrum[] = {
    {"model", "natural", 5}, {"volume", nullptr, 0.85}, {"pan", nullptr, 0}, {"drive", nullptr, 12},
    {"strike", nullptr, 0.74}, {"pitchAmount", nullptr, 12}, {"pitchDecay", nullptr, 0.02},
    {"ampDecay", nullptr, 0.22}, {"tone", nullptr, 0.66}, {"brightness", nullptr, 0.68},
    {"variation", nullptr, 0.32}, {"modal", nullptr, 0.84}, {"noiseMix", nullptr, 0.35},
    {"noiseType", "pink", 1},
};
inline constexpr DroneFactoryPresetParam dronePresetTaikoSkin[] = {
    {"model", "natural", 5}, {"volume", nullptr, 0.86}, {"pan", nullptr, 0}, {"drive", nullptr, 14},
    {"strike", nullptr, 0.7}, {"pitchAmount", nullptr, 18}, {"pitchDecay", nullptr, 0.03},
    {"ampDecay", nullptr, 0.55}, {"tone", nullptr, 0.5}, {"brightness", nullptr, 0.6},
    {"variation", nullptr, 0.3}, {"modal", nullptr, 0.58}, {"noiseMix", nullptr, 0.5},
    {"noiseType", "brown", 2},
};

inline constexpr DroneFactoryPreset droneFactoryPresets[] = {
    {"Init", "Ambient/Drone", dronePresetInit, sizeof(dronePresetInit) / sizeof(dronePresetInit[0])},
    {"Goth Pad", "Ambient/Drone", dronePresetGothPad, sizeof(dronePresetGothPad) / sizeof(dronePresetGothPad[0])},
    {"Witch Lead", "Ambient/Drone", dronePresetWitchLead, sizeof(dronePresetWitchLead) / sizeof(dronePresetWitchLead[0])},
    {"Summit Drone", "Ambient/Drone", dronePresetSummitDrone, sizeof(dronePresetSummitDrone) / sizeof(dronePresetSummitDrone[0])},
    {"Cinematic", "Ambient/Drone", dronePresetCinematic, sizeof(dronePresetCinematic) / sizeof(dronePresetCinematic[0])},
    {"Deep Space", "Ambient/Drone", dronePresetDeepSpace, sizeof(dronePresetDeepSpace) / sizeof(dronePresetDeepSpace[0])},
    {"Anxiety", "Ambient/Drone", dronePresetAnxiety, sizeof(dronePresetAnxiety) / sizeof(dronePresetAnxiety[0])},
    {"Dark Kick", "Rhythm/Perc", dronePresetDarkKick, sizeof(dronePresetDarkKick) / sizeof(dronePresetDarkKick[0])},
    {"Syn Tom", "Rhythm/Perc", dronePresetSynTom, sizeof(dronePresetSynTom) / sizeof(dronePresetSynTom[0])},
    {"Indus Cymbal", "Rhythm/Perc", dronePresetIndusCymbal, sizeof(dronePresetIndusCymbal) / sizeof(dronePresetIndusCymbal[0])},
    {"Metal Crash", "Rhythm/Perc", dronePresetMetalCrash, sizeof(dronePresetMetalCrash) / sizeof(dronePresetMetalCrash[0])},
    {"Noise Hat", "Rhythm/Perc", dronePresetNoiseHat, sizeof(dronePresetNoiseHat) / sizeof(dronePresetNoiseHat[0])},
    {"Industrial Snare", "Rhythm/Perc", dronePresetIndustrialSnare, sizeof(dronePresetIndustrialSnare) / sizeof(dronePresetIndustrialSnare[0])},
    {"Data Stream", "Rhythm/Perc", dronePresetDataStream, sizeof(dronePresetDataStream) / sizeof(dronePresetDataStream[0])},
    {"Happy Kick", "Rhythm/Perc", dronePresetHappyKick, sizeof(dronePresetHappyKick) / sizeof(dronePresetHappyKick[0])},
    {"Happy Snare", "Rhythm/Perc", dronePresetHappySnare, sizeof(dronePresetHappySnare) / sizeof(dronePresetHappySnare[0])},
    {"Happy Hihat", "Rhythm/Perc", dronePresetHappyHihat, sizeof(dronePresetHappyHihat) / sizeof(dronePresetHappyHihat[0])},
    {"Happy Tom", "Rhythm/Perc", dronePresetHappyTom, sizeof(dronePresetHappyTom) / sizeof(dronePresetHappyTom[0])},
    {"Cold Bass", "Bass/Lead", dronePresetColdBass, sizeof(dronePresetColdBass) / sizeof(dronePresetColdBass[0])},
    {"Doppelganger", "Bass/Lead", dronePresetDoppelganger, sizeof(dronePresetDoppelganger) / sizeof(dronePresetDoppelganger[0])},
    {"Acid Rain", "Bass/Lead", dronePresetAcidRain, sizeof(dronePresetAcidRain) / sizeof(dronePresetAcidRain[0])},
    {"Happy Pluck", "Bass/Lead", dronePresetHappyPluck, sizeof(dronePresetHappyPluck) / sizeof(dronePresetHappyPluck[0])},
    {"Broken Circuit", "FX/Other", dronePresetBrokenCircuit, sizeof(dronePresetBrokenCircuit) / sizeof(dronePresetBrokenCircuit[0])},
    {"Pulse Kick", "Kick", dronePresetPulseKick, sizeof(dronePresetPulseKick) / sizeof(dronePresetPulseKick[0])},
    {"Sub Kick", "Kick", dronePresetSubKick, sizeof(dronePresetSubKick) / sizeof(dronePresetSubKick[0])},
    {"Industrial Kick", "Kick", dronePresetIndustrialKick, sizeof(dronePresetIndustrialKick) / sizeof(dronePresetIndustrialKick[0])},
    {"Tight Kick", "Kick", dronePresetTightKick, sizeof(dronePresetTightKick) / sizeof(dronePresetTightKick[0])},
    {"Warehouse Kick", "Kick", dronePresetWarehouseKick, sizeof(dronePresetWarehouseKick) / sizeof(dronePresetWarehouseKick[0])},
    {"Noise Snare", "Snare", dronePresetNoiseSnare, sizeof(dronePresetNoiseSnare) / sizeof(dronePresetNoiseSnare[0])},
    {"Industrial Clang", "Snare", dronePresetIndustrialSnareModel, sizeof(dronePresetIndustrialSnareModel) / sizeof(dronePresetIndustrialSnareModel[0])},
    {"Rim Shot", "Snare", dronePresetRimShot, sizeof(dronePresetRimShot) / sizeof(dronePresetRimShot[0])},
    {"Deep Snare", "Snare", dronePresetDeepSnare, sizeof(dronePresetDeepSnare) / sizeof(dronePresetDeepSnare[0])},
    {"Tape Snare", "Snare", dronePresetTapeSnare, sizeof(dronePresetTapeSnare) / sizeof(dronePresetTapeSnare[0])},
    {"Iron Bell", "Metal", dronePresetIronBell, sizeof(dronePresetIronBell) / sizeof(dronePresetIronBell[0])},
    {"Foundry Plate", "Metal", dronePresetFoundryPlate, sizeof(dronePresetFoundryPlate) / sizeof(dronePresetFoundryPlate[0])},
    {"Anvil Strike", "Metal", dronePresetAnvilStrike, sizeof(dronePresetAnvilStrike) / sizeof(dronePresetAnvilStrike[0])},
    {"Scrap Metal", "Metal", dronePresetScrapMetal, sizeof(dronePresetScrapMetal) / sizeof(dronePresetScrapMetal[0])},
    {"Moon Gong", "Metal", dronePresetMoonGong, sizeof(dronePresetMoonGong) / sizeof(dronePresetMoonGong[0])},
    {"Frozen Cloud", "Texture", dronePresetFrozenCloud, sizeof(dronePresetFrozenCloud) / sizeof(dronePresetFrozenCloud[0])},
    {"Glass Choir", "Texture", dronePresetGlassChoir, sizeof(dronePresetGlassChoir) / sizeof(dronePresetGlassChoir[0])},
    {"Tape Drift", "Texture", dronePresetTapeDrift, sizeof(dronePresetTapeDrift) / sizeof(dronePresetTapeDrift[0])},
    {"Granular Storm", "Texture", dronePresetGranularStorm, sizeof(dronePresetGranularStorm) / sizeof(dronePresetGranularStorm[0])},
    {"Dust Motes", "Texture", dronePresetDustMotes, sizeof(dronePresetDustMotes) / sizeof(dronePresetDustMotes[0])},
    {"Hand Drum", "Natural", dronePresetHandDrum, sizeof(dronePresetHandDrum) / sizeof(dronePresetHandDrum[0])},
    {"Wood Block", "Natural", dronePresetWoodBlock, sizeof(dronePresetWoodBlock) / sizeof(dronePresetWoodBlock[0])},
    {"Frame Drum", "Natural", dronePresetFrameDrum, sizeof(dronePresetFrameDrum) / sizeof(dronePresetFrameDrum[0])},
    {"Log Drum", "Natural", dronePresetLogDrum, sizeof(dronePresetLogDrum) / sizeof(dronePresetLogDrum[0])},
    {"Taiko Skin", "Natural", dronePresetTaikoSkin, sizeof(dronePresetTaikoSkin) / sizeof(dronePresetTaikoSkin[0])},
};
inline constexpr std::size_t droneFactoryPresetCount = sizeof(droneFactoryPresets) / sizeof(droneFactoryPresets[0]);

inline const DroneFactoryPreset* findDroneFactoryPreset(std::string_view name) noexcept {
    for (const auto& preset : droneFactoryPresets)
        if (name == preset.name) return &preset;
    return nullptr;
}

} // namespace aion
