// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "core/Engine.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
namespace aion {
enum class FullPresetStatus : std::uint8_t {ready,needsDecision,invalid};
struct FullPresetField {std::uint8_t effect;std::string_view name;double number;std::string_view text;};
struct FullPresetRecord {std::string_view name,chain;std::uint32_t activeMask;std::string_view rawJson;const FullPresetField* fields=nullptr;std::size_t fieldCount=0;};
struct FullPresetCompileInput {double bpm=120;std::uint32_t seed=1;};
struct FullPresetCompileResult {FullPresetStatus status=FullPresetStatus::invalid;LoopFxSettings settings{};std::string_view reason{};};
constexpr std::uint32_t fullPresetEffectBit(unsigned index) noexcept {return index<13?1u<<index:0;}
inline constexpr std::array<std::string_view,13> fullPresetEffectNames{{"eq","compressor","reverb","dusk","delay","distortion","fuzz","overdrive","machineReverb","arpDelay","zigZ","griz","harmony"}};
std::size_t fullPresetCount() noexcept;
const FullPresetRecord& fullPresetAt(std::size_t index) noexcept;
const FullPresetRecord* findFullPreset(std::string_view name) noexcept;
FullPresetCompileResult compileFullPreset(std::string_view name,const FullPresetCompileInput&) noexcept;
// Exact reference rule: only empty names or names starting with "Loop " may be replaced.
constexpr bool shouldReplaceLoopName(std::string_view current) noexcept {return current.empty()||current.starts_with("Loop ");}
}
