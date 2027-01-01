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
std::size_t legacyFullPresetCount() noexcept;
std::size_t fullPresetCount() noexcept;
const FullPresetRecord& fullPresetAt(std::size_t index) noexcept;
const FullPresetRecord* findFullPreset(std::string_view name) noexcept;
// Presentation grouping for factory FULL presets (existing reference catalog
// plus curated musical presets).
std::string_view fullPresetGroup(std::string_view name) noexcept;
// Public loop FULL PRESET admission. Curated musical recipes (including the
// curated "Lo-Fi Tape" no-V recipe) take precedence over a same-named legacy
// reference record; other legacy records compile through their explicit fields.
FullPresetCompileResult compileFullPreset(std::string_view name,const FullPresetCompileInput&) noexcept;
// Compile one legacy reference record explicitly without public name-collision
// resolution. Retains legacy "Lo-Fi Tape" ZGCQDATFOVBK for reference parity and
// saved legacy state/data compatibility while public recall uses the curated
// recipe. Never use this for new public name-based preset admission.
FullPresetCompileResult compileLegacyFullPreset(const FullPresetRecord& record,
 const FullPresetCompileInput&) noexcept;
FullPresetFieldMapping classifyFullPresetField(const FullPresetField&) noexcept;
// Factory availability projection for the message-thread UI/CLI listing path.
// compileFullPreset still runs directly for admission; this cache only answers
// "which factory names are ready at this compile input". The catalog, mapping
// tables and schema are compile-time immutable, so the bounded last-input cache
// needs no runtime catalog-revision key: a changed build starts with an empty
// cache. refresh() rebuilds on any bitwise BPM change or seed/voicing change.
struct FullPresetAvailabilityEntry {
 const FullPresetRecord* record=nullptr;
 FullPresetStatus status=FullPresetStatus::invalid;
 std::string_view reason{};
};
class FullPresetAvailabilityCache {
public:
 // Bounded fixed storage. The current catalog has 31 records; refresh()
 // returns false rather than truncating if a future catalog exceeds this.
 static constexpr std::size_t capacity=64;
 bool refresh(const FullPresetCompileInput& input) noexcept;
 void invalidate() noexcept {valid_=false;count_=0;}
 bool valid() const noexcept {return valid_;}
 const FullPresetAvailabilityEntry* data() const noexcept {return entries_.data();}
 std::size_t size() const noexcept {return count_;}
 // Test/diagnostic counters only; they never affect emitted availability.
 std::uint64_t refreshCount() const noexcept {return refreshCount_;}
 std::uint64_t compileCount() const noexcept {return compileCount_;}
private:
 std::array<FullPresetAvailabilityEntry,capacity> entries_{};
 FullPresetCompileInput input_{};
 std::size_t count_=0;
 bool valid_=false;
 std::uint64_t refreshCount_=0;
 std::uint64_t compileCount_=0;
};
// Exact reference rule: only empty names or names starting with "Loop " may be replaced.
constexpr bool shouldReplaceLoopName(std::string_view current) noexcept {return current.empty()||current.starts_with("Loop ");}
}
