// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// AFX D1 backend catalog and file-defined descriptor adapter.
//
// A `.afx` file does not ship executable DSP. It declares a *backend* id and a
// parameter schema; a compiled, dependency-free native kernel implements the
// audio, and this adapter maps the file's descriptors onto that kernel. The same
// resolved descriptors feed the audio mapping today and the generated controls
// in the later UI slice, so there is exactly one schema authority.
//
// Everything here runs off the audio thread except the noexcept predicates.
// Nothing here executes JavaScript, reads files inside `process`, or keeps
// `std::string` in the audio-visible snapshot.
#include "core/AfxDefinition.h"
#include "core/AfxKernel.h"
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace aion::afx {
inline constexpr std::string_view stereoGainBackendId = "aion.afx.stereo-gain.v1";
inline constexpr std::string_view stereoGainProcessorName = "AfxStereoGainProcessor";
inline constexpr std::uint32_t stereoGainBackendVersion = 1;
inline constexpr std::string_view stereoLowpassBackendId = "aion.afx.stereo-lowpass.v1";
inline constexpr std::string_view stereoLowpassProcessorName = "AfxStereoLowpassProcessor";
inline constexpr std::uint32_t stereoLowpassBackendVersion = 1;
// Fixed capacities. Eight registered file-defined effects per session is a
// storage bound, not a statement about which effects a file may define: adding
// a backend id compiles a new kernel and leaves this list untouched.
inline constexpr unsigned effectCapacity = 8;
inline constexpr unsigned parameterCapacity = 2;
// D2: every accepted effect owns one value/enable state per loop track. This is
// the same 20-track bank the rest of the product uses; LoopBank asserts the two
// constants stay equal instead of silently writing a partial track set.
inline constexpr unsigned trackCapacity = 20;
inline constexpr std::uint8_t allTracks = 0xFF; // legacy unscoped edits
inline constexpr std::size_t nameBytes = 64;
inline constexpr std::size_t labelBytes = 64;

enum class Backend : std::uint8_t {none = 0, stereoGain = 1, stereoLowpass = 2};
std::string_view backendId(Backend) noexcept;
std::string_view backendProcessorName(Backend) noexcept;
std::uint32_t backendVersion(Backend) noexcept;
bool backendFromId(std::string_view id, Backend& out) noexcept;
std::string_view toString(Backend) noexcept;
// Canonical control schema for a compiled backend. The persisted control name
// is always this name, never a file-supplied string, and the DSP kernel receives
// the same order the descriptor adapter validated.
unsigned backendParameterCount(Backend) noexcept;
std::string_view backendParameterName(Backend, unsigned index) noexcept;
KernelKind kernelKind(Backend) noexcept;

// Why a parsed candidate could or could not become prepared native DSP. D0's
// planning verdict answers "is the bundle publishable"; this answers "does the
// declared schema actually map onto a compiled kernel". Both are required.
enum class DescriptorStatus : std::uint8_t {
    ready,
    noPayload,            // neither nativeBackend nor worklet source
    legacyOnly,           // workletCode/nativeWorkletCode only: never executed natively
    unknownBackend,       // declared backend id is not compiled in
    unsupportedVersion,   // declared backend version differs from the compiled one
    processorMismatch,    // processorName differs from the backend's kernel identity
    ambiguousSchema,      // conflicting min/minValue or max/maxValue spellings
    missingParameter,     // the backend needs a control the file does not declare
    unexpectedParameter,  // the file declares a control the backend cannot map
    missingDefault,       // no defaultValue: a control needs a start value
    missingRange,         // no min or max in either spelling
    emptyRange,           // minimum == maximum or minimum > maximum
    defaultOutOfRange,    // defaultValue outside [min,max]
    notFinite,            // NaN/Inf in any descriptor number
    outsideBackendRange,  // the file's range exceeds the kernel's admissible domain
    invalidStep,          // step <= 0 or larger than the declared range
    identityTooLong       // caller-supplied parse limits exceeded the native identity bound
};
std::string_view toString(DescriptorStatus) noexcept;
bool descriptorReady(DescriptorStatus) noexcept;

struct ParameterSpec {
    std::array<char, labelBytes + 1> name{};
    std::array<char, labelBytes + 1> label{};
    float minimum = 0, maximum = 0, defaultValue = 0, step = 0;
    bool fileLabel = false;   // label came from the file (else it falls back to name)
    bool fileStep = false;    // step came from the file (else the backend default)
};

// Prepared, message-thread-owned description of one imported effect. The chain
// letter is routing, `id` is identity, `displayName` is presentation; a rename
// replaces the same identity instead of creating a second effect. Values and the
// enable state are per loop track (D2); a legacy unscoped edit writes every
// track, exactly like the pre-D2 session-wide value.
struct TrackState {
    std::array<float, parameterCapacity> values{};
    bool enabled = true;
    bool operator==(const TrackState&) const noexcept = default;
};
struct EffectSpec {
    std::array<char, nameBytes + 1> id{};
    std::array<char, nameBytes + 1> displayName{};
    // File-supplied presentation color. Opaque bounded text: the UI may only use
    // a strictly validated #hex subset as CSS, and state round-trips the rest
    // without executing or discarding it.
    std::array<char, nameBytes + 1> color{};
    char letter = 0;
    Backend backend = Backend::none;
    std::uint32_t version = 1;
    // Bumped whenever the imported identity/schema changes, so audio can tell a
    // replacement (which resets a kernel) from a value edit (which ramps).
    std::uint32_t instance = 1;
    std::uint8_t parameterCount = 0;
    std::array<ParameterSpec, parameterCapacity> parameters{};
    // Current control values in backend canonical order (gain, pan), one state
    // per track. TrackState is kept small so the whole spec stays a bounded POD.
    std::array<TrackState, trackCapacity> tracks{};
};

struct Resolution {
    DescriptorStatus status = DescriptorStatus::ready;
    std::string detail;     // stable machine-readable reason, never presented as HTML
    EffectSpec effect{};
};

// Map one parsed candidate onto compiled native DSP. `letter` is assigned by the
// caller from the D0 plan; 0 leaves it unassigned (planning failure).
Resolution resolveEffect(const EffectCandidate&, char letter, bool enabled = true);

// D0 planner view: the backend catalog now advertises the one implemented kernel.
BackendCatalog backendCatalog();
bool validEffectSpec(const EffectSpec&) noexcept;
bool sameIdentity(const EffectSpec&, const EffectSpec&) noexcept;

// Compact audio-visible registry. No strings and no allocation: an SPSC request
// queue copy and the LoopBank install path only need fixed values. Every effect
// carries one value/enable slot per track; `track` on an edit selects one exact
// target or the documented legacy all-track broadcast.
struct AudioEffect {
    bool active = false;
    char letter = 0;
    Backend backend = Backend::none;
    std::uint32_t instance = 0;
    std::uint8_t parameterCount = 0;
    std::array<float, parameterCapacity> minimum{};
    std::array<float, parameterCapacity> maximum{};
    std::array<std::array<float, parameterCapacity>, trackCapacity> values{};
    std::array<bool, trackCapacity> enabled{};
};
struct RegistrySnapshot {
    std::uint8_t count = 0;
    std::array<AudioEffect, effectCapacity> effects{};
    std::uint32_t letterMask = 0;
    std::uint64_t revision = 0;
};
RegistrySnapshot snapshotOf(const std::array<EffectSpec, effectCapacity>&, std::uint8_t count,
                            std::uint64_t revision) noexcept;
bool validSnapshot(const RegistrySnapshot&) noexcept;
std::uint32_t letterBit(char) noexcept;

// Result of one scheduled control edit applied to the audio-owned registry. A
// replacement (new instance) or a removed letter is `staleIdentity`; a value
// outside the installed declared range is `invalidValue`. Neither mutates audio.
enum class ValueApply : std::uint8_t {ready, staleIdentity, invalidValue};

// Largest admitted future offset from the next callback start, in samples. The
// queue and the message transaction are bounded, so an edit may not name an
// arbitrarily distant sample.
inline constexpr std::uint64_t maxScheduleOffset = 32768;

// Bounded text helpers shared by the adapter, the state owner and its callers.
template <std::size_t N>
void assignText(std::array<char, N>& out, std::string_view text) noexcept {
    const auto size = text.size() < N - 1 ? text.size() : N - 1;
    for (std::size_t i = 0; i < size; ++i) out[i] = text[i];
    for (std::size_t i = size; i < N; ++i) out[i] = 0;
}
template <std::size_t N>
std::string_view textOf(const std::array<char, N>& value) noexcept {
    std::size_t size = 0;
    while (size < N && value[size]) ++size;
    return {value.data(), size};
}
}
