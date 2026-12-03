// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Offline .afx definition evidence, bounded parsing and read-only registration
// planning. Nothing here runs on the audio thread: parsing allocates and reads
// text, planning copies registry entries. The parser deliberately lives in the
// JUCE-free DSP core so the model is testable without the plugin layer; a later
// JUCE/plugin importer can hand the same text to this core entry point instead
// of growing a second JSON path in the presentation.
//
// D0 scope: parse validity is NOT native DSP compatibility. A legacy
// workletCode/nativeWorkletCode is opaque JavaScript source evidence, never
// executable native DSP. Plans are verdicts only; there is no apply/publish
// entry point and no live registry, preset or audio state is touched.
#include "core/SignalChain.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
namespace aion::afx {
// Predeclared hard bounds. documentBytes is checked before reading, depth and
// node count before descent/publication, and every string/effect/parameter
// limit while decoding. A caller may pass tighter limits (tests exercise the
// exact boundaries); no path grows storage past a declared limit.
struct Limits {
    std::size_t documentBytes=65536;      // whole .afx text
    std::size_t jsonStringBytes=65536;    // one JSON string scalar
    std::size_t effectNameBytes=64;       // stable effect identity
    std::size_t labelBytes=64;            // control label / presentation colour
    std::size_t codeBytes=8;              // raw chain-code text (first letter used)
    std::size_t processorNameBytes=128;   // opaque source processor identity
    std::size_t backendIdBytes=64;        // declared native backend id
    std::size_t libraryNameBytes=64;      // preset-library key/target
    std::size_t workletSourceBytes=32768; // retained only as size + hash
    unsigned depth=24;                    // nested container levels
    unsigned nodes=4096;                  // JSON values in one document
    unsigned effects=16;                  // custom effects in one bundle
    unsigned parameters=64;               // parameters in one effect
    unsigned libraryEntries=256;          // entries across one library object
};
inline constexpr Limits defaultLimits{};

enum class ParseErrorCode : std::uint8_t {
    none,tooLarge,malformedJson,unsupportedShape,limitExceeded,
    invalidType,invalidValue,duplicateKey,duplicateParameter,duplicateEffect
};
std::string_view toString(ParseErrorCode) noexcept;
struct ParseError {
    ParseErrorCode code=ParseErrorCode::none;
    std::size_t offset=0;
    std::string detail;
};

// Resolved parameter descriptor. defaultValue/min/max/step stay optional so a
// missing field is reported instead of invented: the original custom panel
// interpolates an absent min/max/step as the literal string "undefined".
struct Parameter {
    std::string name;
    std::string label;                    // empty => control falls back to name
    std::optional<double> defaultValue;
    std::optional<double> min,max,step;
    bool minFromAlias=false;              // value came from minValue
    bool maxFromAlias=false;              // value came from maxValue
    std::vector<std::string> notes;       // documented normalizations
    std::vector<std::string> decisions;   // schema ambiguities, no silent rewrite
};

// Parse-time evidence for one effect. `id` is the stable identity (an explicit
// `id` when the file supplies one, otherwise the source name with a documented
// fallback note); `name` is display text only. Neither is the chain letter,
// which planning assigns separately.
struct EffectCandidate {
    std::string id;
    std::string name;
    std::string requestedCode;            // raw source `code`
    char requestedLetter=0;               // uppercase first ASCII letter, 0 if none
    std::string processorName;
    std::string color;
    std::string declaredBackend;          // optional D1 native backend id
    std::optional<std::uint32_t> backendVersion; // optional declared backend version
    bool hasWorkletSource=false;
    std::size_t workletSourceBytes=0;
    std::uint64_t workletSourceHash=0;    // FNV-1a 64 reference, not a checksum gate
    std::vector<Parameter> parameters;
    std::vector<std::string> notes;
};

enum class DefinitionKind : std::uint8_t {single,bundle};
// Bundle library payloads are reported, never merged. Native all-or-nothing
// validation differs from the reference loader's sequential partial merging.
struct LibraryReference {
    enum class Kind : std::uint8_t {chainPresets,globalPresets,effectPresets};
    enum class Status : std::uint8_t {referenceOnly,deferredOwnerDecision,unknownTarget};
    Kind kind=Kind::chainPresets;
    std::string name;
    std::size_t entries=0;
    Status status=Status::referenceOnly;
};
struct Definition {
    DefinitionKind kind=DefinitionKind::single;
    std::vector<EffectCandidate> effects;
    std::vector<LibraryReference> libraries;
    bool hasNativeWorkletCode=false;
    std::size_t nativeWorkletCodeBytes=0;
    std::uint64_t nativeWorkletCodeHash=0;
    std::vector<std::string> notes;
};
struct ParseResult {
    bool ok=false;
    ParseError error;
    Definition definition;                // empty unless ok
};
// Parse one document. Malformed JSON, a limit breach, a duplicate identity or
// parameter, or a scalar of the wrong type rejects the whole document: a bundle
// is never partially decoded. Unknown JSON keys are ignored for forward
// compatibility; duplicate JSON keys are rejected (JSON object key order and
// duplicates would otherwise silently change identity).
ParseResult parseDefinition(std::string_view document, const Limits& limits=defaultLimits);

// How a candidate could execute. Parsing never decides this; a file is not
// "ready" because its JSON parsed.
enum class Compatibility : std::uint8_t {
    available,            // declared backend supplied as implemented by the caller
    unavailable,          // declared backend unknown or supplied as unimplemented
    legacyWorklet,        // only opaque JavaScript AudioWorklet source
    noPayload,            // neither backend nor worklet source
    processorMismatch     // backend known, but source processorName differs
};
std::string_view toString(Compatibility) noexcept;
struct BackendEntry {
    std::string id;
    std::string processorName;            // empty => identity not enforced
    bool implemented=false;               // D0 product code supplies none
};
struct BackendCatalog {std::vector<BackendEntry> entries;};
Compatibility compatibilityOf(const EffectCandidate&,const BackendCatalog&) noexcept;

// Read-only registry view supplied by the caller. builtinLetters defaults to the
// existing native chain catalog; adding a file-defined letter outside it is the
// D1 seam and must not require redefining that catalog as a file-format limit.
struct RegistryEntry {std::string id;char letter=0;};
struct RegistryView {
    std::string_view builtinLetters=signalChainCodes;
    std::string_view reservedLetters{};    // extra unavailable letters (e.g. H)
    std::string_view freeLetters="ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    std::vector<std::string> reservedNames{}; // factory effect identities
    std::vector<RegistryEntry> customEffects{};
    unsigned maxCustomEffects=64;
};

enum class PlanStatus : std::uint8_t {ready,needsDecision,unsupported,rejected};
enum class MemberStatus : std::uint8_t {ready,needsDecision,unsupported,rejected};
std::string_view toString(PlanStatus) noexcept;
std::string_view toString(MemberStatus) noexcept;

struct PlannedEffect {
    std::string id;
    char requestedLetter=0;
    char assignedLetter=0;                // 0 => none assigned
    char suggestedLetter=0;               // single-effect interactive conflict
    Compatibility compatibility=Compatibility::noPayload;
    MemberStatus status=MemberStatus::rejected;
    bool replacesExisting=false;
    bool letterReassigned=false;
    std::vector<std::string> reasons;      // stable machine-readable prefixes
};
struct RegistrationPlan {
    PlanStatus status=PlanStatus::rejected;
    bool publishable=false;               // planning verdict only; nothing is applied
    std::size_t customEffectCount=0;      // registry count after applying the plan
    std::vector<PlannedEffect> effects;   // one per parsed candidate, file order
    std::vector<std::string> reasons;
};
// Whole-document verdict: any rejected member rejects; otherwise any unsupported
// member makes the bundle unsupported; schema ambiguities make it needsDecision.
// A bundle is never partially publishable. RegistryView/BackendCatalog are
// const and are not modified.
RegistrationPlan planRegistration(const Definition&,const RegistryView&,
                                  const BackendCatalog& = BackendCatalog{});
}
