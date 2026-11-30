// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "core/Engine.h"
#include "core/ArpSettings.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
namespace aion {
enum class FullPresetStatus : std::uint8_t {ready,needsDecision,invalid};
struct FullPresetField {std::uint8_t effect;std::string_view name;double number;std::string_view text;};
struct FullPresetRecord {std::string_view name,chain;std::uint32_t activeMask;std::string_view rawJson;const FullPresetField* fields=nullptr;std::size_t fieldCount=0;};
struct FullPresetCompileInput {double bpm=120;std::uint32_t seed=1;ArpVoicing voicing=ArpVoicing::original;};
enum class FullPresetFieldStatus : std::uint8_t {mapped,unusedByReference,needsDecision,deferred,invalid};
struct FullPresetFieldMapping {FullPresetFieldStatus status=FullPresetFieldStatus::invalid;unsigned index=0;std::string_view reason{};};
// On failure settings/arp remain defaults. source and blockingField identify the
// original intent without exposing a partially compiled candidate.
struct FullPresetCompileResult {
 FullPresetStatus status=FullPresetStatus::invalid;LoopFxSettings settings{};ArpSettings arp{};
 std::string_view reason{};const FullPresetRecord* source=nullptr;const FullPresetField* blockingField=nullptr;
};
constexpr std::uint32_t fullPresetEffectBit(unsigned index) noexcept {return index<13?1u<<index:0;}
inline constexpr std::array<std::string_view,13> fullPresetEffectNames{{"eq","compressor","reverb","dusk","delay","distortion","fuzz","overdrive","machineReverb","arpDelay","zigZ","griz","harmony"}};
std::size_t fullPresetCount() noexcept;
const FullPresetRecord& fullPresetAt(std::size_t index) noexcept;
const FullPresetRecord* findFullPreset(std::string_view name) noexcept;
FullPresetCompileResult compileFullPreset(std::string_view name,const FullPresetCompileInput&) noexcept;
FullPresetFieldMapping classifyFullPresetField(const FullPresetField&) noexcept;
// Exact reference rule: only empty names or names starting with "Loop " may be replaced.
constexpr bool shouldReplaceLoopName(std::string_view current) noexcept {return current.empty()||current.starts_with("Loop ");}
}
