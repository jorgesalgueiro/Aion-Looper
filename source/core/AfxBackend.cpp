// SPDX-License-Identifier: AGPL-3.0-only
#include "core/AfxBackend.h"
#include <algorithm>
#include <cmath>
namespace aion::afx {
namespace {
constexpr std::string_view backendIds[] = {"none", stereoGainBackendId, stereoLowpassBackendId};
constexpr std::string_view backendProcessors[] = {"", stereoGainProcessorName, stereoLowpassProcessorName};
constexpr std::uint32_t backendVersions[] = {0, stereoGainBackendVersion, stereoLowpassBackendVersion};

Resolution& report(Resolution& resolution, DescriptorStatus status, std::string detail) {
    resolution.status = status;
    resolution.detail = std::move(detail);
    return resolution;
}
const Parameter* findParameter(const EffectCandidate& candidate, std::string_view name) {
    for (const auto& parameter : candidate.parameters)
        if (parameter.name == name) return &parameter;
    return nullptr;
}
bool hasDecision(const Parameter& parameter, std::string_view decision) {
    for (const auto& item : parameter.decisions)
        if (item == decision) return true;
    return false;
}
// Only the decisions `decodeParameter` can record are understood here. Anything
// new is a schema the native kernel cannot map, so it fails closed rather than
// being silently ignored.
bool knownDecision(std::string_view decision) {
    constexpr std::string_view known[] = {
        "missing_step", "missing_min", "missing_max", "missing_default",
        "degenerate_range", "min_exceeds_max", "default_out_of_range",
        "non_positive_step", "conflicting_min_alias", "conflicting_max_alias"};
    for (auto item : known) if (item == decision) return true;
    return false;
}
struct Domain {
    std::string_view name;
    float minimum, maximum, step;
};
constexpr Domain stereoGainDomains[] = {
    {"gain", stereoGainMinimum, stereoGainMaximum, stereoGainStep},
    {"pan", stereoPanMinimum, stereoPanMaximum, stereoPanStep}};
constexpr Domain stereoLowpassDomains[] = {
    {"cutoff", stereoLowpassMinimumCutoff, stereoLowpassMaximumCutoff, stereoLowpassCutoffStep},
    {"resonance", stereoLowpassMinimumResonance, stereoLowpassMaximumResonance,
     stereoLowpassResonanceStep}};
constexpr unsigned stereoGainParameterCount = 2;
constexpr unsigned stereoLowpassParameterCount = 2;
static_assert(stereoGainParameterCount == StereoGainKernel::parameterCount,
              "gain descriptor count follows the kernel");
static_assert(stereoLowpassParameterCount == StereoLowpassKernel::parameterCount,
              "low-pass descriptor count follows the kernel");
static_assert(stereoGainParameterCount <= parameterCapacity, "gain descriptors fit the fixed slots");
static_assert(stereoLowpassParameterCount <= parameterCapacity, "low-pass descriptors fit the fixed slots");
const Domain* domainsOf(Backend backend) noexcept {
    switch (backend) {
    case Backend::stereoGain: return stereoGainDomains;
    case Backend::stereoLowpass: return stereoLowpassDomains;
    default: return nullptr;
    }
}
bool finite(float value) { return std::isfinite(value); }
template <std::size_t N>
bool validText(const std::array<char, N>& value, bool required) noexcept {
    const auto text = textOf(value);
    if (text.size() == N || (required && text.empty())) return false;
    for (unsigned char byte : text) if (byte < 0x20 || byte == 0x7F) return false;
    return true;
}
bool reservedIdentity(std::string_view text) noexcept {
    constexpr std::string_view names[] = {"compressor", "delay", "distortion", "fuzz", "overdrive",
        "machineReverb", "arpDelay", "dusk", "harmony", "griz", "zigZ", "eq", "reverb"};
    for (auto name : names) if (text == name) return true;
    return false;
}
bool insideBackend(const AudioEffect& effect) noexcept {
    const unsigned count = backendParameterCount(effect.backend);
    const Domain* domains = domainsOf(effect.backend);
    if (!domains || count == 0) return false;
    if (effect.parameterCount != count) return false;
    for (unsigned i = 0; i < count; ++i) {
        const auto& domain = domains[i];
        const float low = effect.minimum[i], high = effect.maximum[i];
        if (!finite(low) || !finite(high)) return false;
        if (!(low < high)) return false;
        if (low < domain.minimum || high > domain.maximum) return false;
        for (unsigned track = 0; track < trackCapacity; ++track) {
            const float value = effect.values[track][i];
            if (!finite(value)) return false;
            if (value < low || value > high) return false;
        }
    }
    return true;
}
}
std::string_view backendId(Backend backend) noexcept {
    const auto index = static_cast<std::size_t>(backend);
    return index < std::size(backendIds) ? backendIds[index] : std::string_view{};
}
std::string_view backendProcessorName(Backend backend) noexcept {
    const auto index = static_cast<std::size_t>(backend);
    return index < std::size(backendProcessors) ? backendProcessors[index] : std::string_view{};
}
std::uint32_t backendVersion(Backend backend) noexcept {
    const auto index = static_cast<std::size_t>(backend);
    return index < std::size(backendVersions) ? backendVersions[index] : 0;
}
std::string_view toString(Backend backend) noexcept { return backendId(backend); }
bool backendFromId(std::string_view id, Backend& out) noexcept {
    if (id == stereoGainBackendId) { out = Backend::stereoGain; return true; }
    if (id == stereoLowpassBackendId) { out = Backend::stereoLowpass; return true; }
    out = Backend::none;
    return false;
}
unsigned backendParameterCount(Backend backend) noexcept {
    switch (backend) {
    case Backend::stereoGain: return stereoGainParameterCount;
    case Backend::stereoLowpass: return stereoLowpassParameterCount;
    default: return 0;
    }
}
std::string_view backendParameterName(Backend backend, unsigned index) noexcept {
    const unsigned count = backendParameterCount(backend);
    const Domain* domains = domainsOf(backend);
    if (!domains || index >= count) return {};
    return domains[index].name;
}
KernelKind kernelKind(Backend backend) noexcept {
    switch (backend) {
    case Backend::stereoGain: return KernelKind::stereoGain;
    case Backend::stereoLowpass: return KernelKind::stereoLowpass;
    default: return KernelKind::none;
    }
}
std::string_view toString(DescriptorStatus status) noexcept {
    switch (status) {
    case DescriptorStatus::ready: return "ready";
    case DescriptorStatus::noPayload: return "no_payload";
    case DescriptorStatus::legacyOnly: return "legacy_only";
    case DescriptorStatus::unknownBackend: return "unknown_backend";
    case DescriptorStatus::unsupportedVersion: return "unsupported_version";
    case DescriptorStatus::processorMismatch: return "processor_mismatch";
    case DescriptorStatus::ambiguousSchema: return "ambiguous_schema";
    case DescriptorStatus::missingParameter: return "missing_parameter";
    case DescriptorStatus::unexpectedParameter: return "unexpected_parameter";
    case DescriptorStatus::missingDefault: return "missing_default";
    case DescriptorStatus::missingRange: return "missing_range";
    case DescriptorStatus::emptyRange: return "empty_range";
    case DescriptorStatus::defaultOutOfRange: return "default_out_of_range";
    case DescriptorStatus::notFinite: return "not_finite";
    case DescriptorStatus::outsideBackendRange: return "outside_backend_range";
    case DescriptorStatus::invalidStep: return "invalid_step";
    case DescriptorStatus::identityTooLong: return "identity_too_long";
    }
    return "unknown";
}
bool descriptorReady(DescriptorStatus status) noexcept { return status == DescriptorStatus::ready; }

Resolution resolveEffect(const EffectCandidate& candidate, char letter, bool enabled) {
    Resolution resolution;
    auto& effect = resolution.effect;
    assignText(effect.id, candidate.id);
    assignText(effect.displayName, candidate.name);
    assignText(effect.color, candidate.color);
    effect.letter = letter;
    // Every accepted effect starts at the file's own default, one independent
    // state per track. The importer may request the original disabled default.
    for (auto& track : effect.tracks) {
        track.enabled = enabled;
        track.values.fill(0.0f);
    }
    if (candidate.id.empty() || candidate.id.size() > nameBytes)
        report(resolution, DescriptorStatus::identityTooLong,
               "effect identity must be 1.." + std::to_string(nameBytes) + " bytes");
    if (!resolution.detail.empty()) return resolution;
    if (candidate.declaredBackend.empty())
        return report(resolution,
                      candidate.hasWorkletSource ? DescriptorStatus::legacyOnly : DescriptorStatus::noPayload,
                      candidate.hasWorkletSource
                          ? "only an opaque JavaScript worklet source is declared; native execution is unsupported"
                          : "no nativeBackend and no worklet source");
    Backend backend = Backend::none;
    if (!backendFromId(candidate.declaredBackend, backend))
        return report(resolution, DescriptorStatus::unknownBackend,
                      "unknown native backend '" + candidate.declaredBackend + "'");
    effect.backend = backend;
    effect.version = candidate.backendVersion.value_or(backendVersion(backend));
    if (candidate.processorName != backendProcessorName(backend))
        return report(resolution, DescriptorStatus::processorMismatch,
                      "processorName '" + candidate.processorName + "' does not identify the '" +
                          std::string(backendId(backend)) + "' kernel");
    if (effect.version != backendVersion(backend))
        return report(resolution, DescriptorStatus::unsupportedVersion,
                      "backend version " + std::to_string(effect.version) + " is not compiled in");
    // Exactly the backend's controls, in any source order, but no substitutes.
    const unsigned parameterCount = backendParameterCount(backend);
    const Domain* domains = domainsOf(backend);
    if (!domains || parameterCount == 0)
        return report(resolution, DescriptorStatus::unknownBackend,
                      "backend '" + std::string(backendId(backend)) + "' has no compiled control schema");
    if (candidate.parameters.size() < parameterCount)
        return report(resolution, DescriptorStatus::missingParameter,
                      "the backend needs " + std::to_string(parameterCount) +
                          " controls, the file declares " + std::to_string(candidate.parameters.size()));
    if (candidate.parameters.size() > parameterCount)
        return report(resolution, DescriptorStatus::unexpectedParameter,
                      "the backend maps exactly " + std::to_string(parameterCount) +
                          " controls, the file declares " + std::to_string(candidate.parameters.size()));
    for (const auto& parameter : candidate.parameters) {
        bool known = false;
        for (unsigned i = 0; i < parameterCount; ++i) known |= domains[i].name == parameter.name;
        if (!known)
            return report(resolution, DescriptorStatus::unexpectedParameter,
                          "control '" + parameter.name + "' has no native mapping");
    }
    for (unsigned index = 0; index < parameterCount; ++index) {
        const auto& domain = domains[index];
        const auto* parameter = findParameter(candidate, domain.name);
        if (!parameter)
            return report(resolution, DescriptorStatus::missingParameter,
                          "control '" + std::string(domain.name) + "' is required by the backend");
        for (const auto& decision : parameter->decisions) {
            if (!knownDecision(decision))
                return report(resolution, DescriptorStatus::ambiguousSchema,
                              "control '" + std::string(domain.name) + "' has an unsupported schema note '" +
                                  decision + "'");
        }
        if (hasDecision(*parameter, "conflicting_min_alias") || hasDecision(*parameter, "conflicting_max_alias"))
            return report(resolution, DescriptorStatus::ambiguousSchema,
                          "control '" + std::string(domain.name) + "' declares conflicting range spellings");
        if (!parameter->defaultValue)
            return report(resolution, DescriptorStatus::missingDefault,
                          "control '" + std::string(domain.name) + "' has no defaultValue");
        if (!parameter->min || !parameter->max)
            return report(resolution, DescriptorStatus::missingRange,
                          "control '" + std::string(domain.name) + "' needs min and max");
        const double low = *parameter->min, high = *parameter->max, start = *parameter->defaultValue;
        if (!std::isfinite(low) || !std::isfinite(high) || !std::isfinite(start))
            return report(resolution, DescriptorStatus::notFinite,
                          "control '" + std::string(domain.name) + "' has a non-finite descriptor");
        if (!(low < high))
            return report(resolution, DescriptorStatus::emptyRange,
                          "control '" + std::string(domain.name) + "' must have min < max");
        if (start < low || start > high)
            return report(resolution, DescriptorStatus::defaultOutOfRange,
                          "control '" + std::string(domain.name) + "' defaultValue is outside its range");
        if (low < domain.minimum || high > domain.maximum)
            return report(resolution, DescriptorStatus::outsideBackendRange,
                          "control '" + std::string(domain.name) + "' range exceeds the native domain [" +
                              std::to_string(domain.minimum) + "," + std::to_string(domain.maximum) + "]");
        auto& spec = effect.parameters[index];
        assignText(spec.name, domain.name);
        spec.fileLabel = !parameter->label.empty();
        assignText(spec.label, spec.fileLabel ? std::string_view(parameter->label)
                                              : std::string_view(domain.name));
        spec.minimum = static_cast<float>(low);
        spec.maximum = static_cast<float>(high);
        spec.defaultValue = static_cast<float>(start);
        if (parameter->step) {
            const double step = *parameter->step;
            if (!std::isfinite(step) || !(step > 0) || step > high - low)
                return report(resolution, DescriptorStatus::invalidStep,
                              "control '" + std::string(domain.name) + "' has an unusable step");
            spec.step = static_cast<float>(step);
            spec.fileStep = true;
        } else {
            spec.step = std::min(domain.step, spec.maximum - spec.minimum);
        }
        for (auto& track : effect.tracks) track.values[index] = spec.defaultValue;
    }
    effect.parameterCount = static_cast<std::uint8_t>(parameterCount);
    if (!validEffectSpec(effect))
        return report(resolution, DescriptorStatus::ambiguousSchema,
                      "resolved descriptor is not a valid native effect");
    return resolution;
}

BackendCatalog backendCatalog() {
    BackendCatalog catalog;
    catalog.entries.push_back({std::string(stereoGainBackendId), std::string(stereoGainProcessorName), true});
    catalog.entries.push_back({std::string(stereoLowpassBackendId), std::string(stereoLowpassProcessorName), true});
    return catalog;
}

bool validEffectSpec(const EffectSpec& effect) noexcept {
    AudioEffect audio;
    audio.active = true;
    audio.letter = effect.letter;
    audio.backend = effect.backend;
    audio.instance = effect.instance;
    audio.parameterCount = effect.parameterCount;
    for (unsigned i = 0; i < parameterCapacity; ++i) {
        audio.minimum[i] = effect.parameters[i].minimum;
        audio.maximum[i] = effect.parameters[i].maximum;
    }
    for (unsigned track = 0; track < trackCapacity; ++track) {
        audio.values[track] = effect.tracks[track].values;
        audio.enabled[track] = effect.tracks[track].enabled;
    }
    if (effect.version != backendVersion(effect.backend)) return false;
    if (effect.instance == 0) return false;
    if (!validText(effect.id, true) || !validText(effect.displayName, true) || !validText(effect.color, false)) return false;
    if (reservedIdentity(textOf(effect.id)) || reservedIdentity(textOf(effect.displayName))) return false;
    const unsigned parameterCount = backendParameterCount(effect.backend);
    const Domain* domains = domainsOf(effect.backend);
    if (!domains || parameterCount == 0) return false;
    if (effect.parameterCount != parameterCount) return false;
    for (unsigned i = 0; i < parameterCapacity; ++i) {
        const auto& parameter = effect.parameters[i];
        if (i >= parameterCount) {
            // Unused slots stay empty; a slot the backend does not map must not
            // carry a substitute control.
            if (textOf(parameter.name).size() != 0) return false;
            continue;
        }
        if (!validText(parameter.name, true) || !validText(parameter.label, false)) return false;
        if (textOf(parameter.name) != domains[i].name) return false;
        if (!finite(parameter.defaultValue) || parameter.defaultValue < parameter.minimum ||
            parameter.defaultValue > parameter.maximum) return false;
        if (!finite(parameter.step) || !(parameter.step > 0) ||
            parameter.step > parameter.maximum - parameter.minimum) return false;
    }
    if (effect.letter && signalChainCodes.find(effect.letter) != std::string_view::npos) return false;
    if (effect.letter && (effect.letter < 'A' || effect.letter > 'Z')) return false;
    return insideBackend(audio);
}

bool sameIdentity(const EffectSpec& a, const EffectSpec& b) noexcept {
    return textOf(a.id) == textOf(b.id);
}

std::uint32_t letterBit(char letter) noexcept {
    if (letter < 'A' || letter > 'Z') return 0;
    return 1u << static_cast<unsigned>(letter - 'A');
}

RegistrySnapshot snapshotOf(const std::array<EffectSpec, effectCapacity>& effects, std::uint8_t count,
                            std::uint64_t revision) noexcept {
    RegistrySnapshot snapshot;
    snapshot.revision = revision;
    snapshot.count = count < effectCapacity ? count : static_cast<std::uint8_t>(effectCapacity);
    for (unsigned i = 0; i < snapshot.count; ++i) {
        const auto& spec = effects[i];
        auto& audio = snapshot.effects[i];
        audio.active = true;
        audio.letter = spec.letter;
        audio.backend = spec.backend;
        audio.instance = spec.instance;
        audio.parameterCount = spec.parameterCount;
        for (unsigned p = 0; p < parameterCapacity; ++p) {
            audio.minimum[p] = spec.parameters[p].minimum;
            audio.maximum[p] = spec.parameters[p].maximum;
        }
        for (unsigned track = 0; track < trackCapacity; ++track) {
            audio.values[track] = spec.tracks[track].values;
            audio.enabled[track] = spec.tracks[track].enabled;
        }
        snapshot.letterMask |= letterBit(spec.letter);
    }
    return snapshot;
}

bool validSnapshot(const RegistrySnapshot& snapshot) noexcept {
    if (snapshot.count > effectCapacity) return false;
    std::uint32_t mask = 0;
    for (unsigned i = 0; i < snapshot.count; ++i) {
        const auto& effect = snapshot.effects[i];
        if (!effect.active) return false;
        if (effect.letter < 'A' || effect.letter > 'Z') return false;
        // A file-defined letter must be free: the built-in dispatch owns its own
        // letters and a custom effect may never shadow them.
        if (signalChainCodes.find(effect.letter) != std::string_view::npos) return false;
        for (unsigned j = 0; j < i; ++j)
            if (snapshot.effects[j].letter == effect.letter) return false;
        if (!insideBackend(effect)) return false;
        mask |= letterBit(effect.letter);
    }
    if (mask != snapshot.letterMask) return false;
    for (unsigned i = snapshot.count; i < effectCapacity; ++i) {
        const auto& effect = snapshot.effects[i];
        if (effect.active || effect.letter || effect.instance) return false;
    }
    return true;
}
}
