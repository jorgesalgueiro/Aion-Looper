// SPDX-License-Identifier: AGPL-3.0-only
// AFX D1 processor integration: the shared native RPC/state owner for imported,
// file-defined effects. No DSP lives here: the message owner prepares, the
// shared Engine command installs, and the audio callback renders the compiled
// kernel. This file only validates/persists/decodes product-facing input.
#include "plugin/Processor.h"
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
namespace {
juce::String afxNumber(float value) {
    char text[64]{};
    const auto result = std::to_chars(std::begin(text), std::end(text), value,
                                    std::chars_format::general, std::numeric_limits<float>::max_digits10);
    return juce::String::fromUTF8(text, static_cast<int>(result.ptr - text));
}
template <std::size_t N>
juce::String afxText(const std::array<char, N>& value) {
    return juce::String::fromUTF8(value.data(), static_cast<int>(aion::afx::textOf(value).size()));
}
juce::String afxBackendText(aion::afx::Backend backend) {
    const auto id = aion::afx::backendId(backend);
    return juce::String::fromUTF8(id.data(), static_cast<int>(id.size()));
}
juce::String afxProcessorText(aion::afx::Backend backend) {
    const auto id = aion::afx::backendProcessorName(backend);
    return juce::String::fromUTF8(id.data(), static_cast<int>(id.size()));
}
const char* afxInstallStatusText(aion::AfxInstallStatus status) {
    switch (status) {
    case aion::AfxInstallStatus::ready: return "ready";
    case aion::AfxInstallStatus::cancelled: return "cancelled";
    case aion::AfxInstallStatus::stale: return "stale";
    case aion::AfxInstallStatus::busy: return "busy";
    case aion::AfxInstallStatus::failed: return "failed";
    }
    return "unknown";
}
const char* valueStatusText(aion::AfxValueStatus status) {
    switch (status) {
    case aion::AfxValueStatus::ready: return "ready";
    case aion::AfxValueStatus::pastDeadline: return "past_deadline";
    case aion::AfxValueStatus::staleIdentity: return "stale_identity";
    case aion::AfxValueStatus::invalidValue: return "invalid_value";
    case aion::AfxValueStatus::cancelled: return "cancelled";
    case aion::AfxValueStatus::staleGeneration: return "stale_generation";
    }
    return "unknown";
}
bool afxPropertyNumber(const juce::ValueTree& tree, const juce::Identifier& key, double& out) {
    const auto text = tree.getProperty(key).toString();
    if (text.isEmpty() || text.length() > 64) return false;
    const auto bytes = text.toStdString();
    char* end = nullptr;
    errno = 0;
    const double value = std::strtod(bytes.c_str(), &end);
    if (end != bytes.c_str() + bytes.size() || errno != 0 || !std::isfinite(value)) return false;
    out = value;
    return true;
}
bool afxPropertyInteger(const juce::ValueTree& tree, const juce::Identifier& key, long& out) {
    const auto text = tree.getProperty(key).toString();
    if (text.isEmpty() || text.length() > 12 || !text.containsOnly("0123456789")) return false;
    const auto bytes = text.toStdString();
    char* end = nullptr;
    errno = 0;
    const long value = std::strtol(bytes.c_str(), &end, 10);
    if (end != bytes.c_str() + bytes.size() || errno != 0 || value < 0) return false;
    out = value;
    return true;
}
bool afxExactProperties(const juce::ValueTree& tree, std::initializer_list<const char*> expected) {
    if (tree.getNumProperties() != static_cast<int>(expected.size())) return false;
    for (const auto* name : expected) {
        bool found = false;
        for (int i = 0; i < tree.getNumProperties(); ++i) found |= tree.getPropertyName(i).toString() == name;
        if (!found) return false;
    }
    return true;
}
// A control descriptor as persisted: the resolved schema, its provenance and the
// accepted value. Reading requires the exact canonical order (gain, pan) so the
// audio mapping never depends on object iteration order.
bool afxReadParameter(const juce::ValueTree& tree, unsigned index, aion::afx::ParameterSpec& spec, float& value) {
    if (!tree.hasType("Parameter")) return false;
    if (!afxExactProperties(tree, {"name", "label", "min", "max", "default", "step", "value", "fromFile", "stepFromFile"}))
        return false;
    const auto expected = index == 0 ? "gain" : "pan";
    const auto name = tree.getProperty("name").toString();
    if (name != expected) return false;
    const auto label = tree.getProperty("label").toString();
    if (label.getNumBytesAsUTF8() > static_cast<int>(aion::afx::labelBytes)) return false;
    double minimum = 0, maximum = 0, defaultValue = 0, step = 0, stored = 0;
    if (!afxPropertyNumber(tree, "min", minimum) || !afxPropertyNumber(tree, "max", maximum) ||
        !afxPropertyNumber(tree, "default", defaultValue) || !afxPropertyNumber(tree, "step", step) ||
        !afxPropertyNumber(tree, "value", stored))
        return false;
    const auto fromFile = tree.getProperty("fromFile").toString();
    const auto stepFromFile = tree.getProperty("stepFromFile").toString();
    if ((fromFile != "0" && fromFile != "1") || (stepFromFile != "0" && stepFromFile != "1")) return false;
    aion::afx::assignText(spec.name, name.toStdString());
    aion::afx::assignText(spec.label, label.toStdString());
    spec.minimum = static_cast<float>(minimum);
    spec.maximum = static_cast<float>(maximum);
    spec.defaultValue = static_cast<float>(defaultValue);
    spec.step = static_cast<float>(step);
    spec.fileLabel = fromFile == "1";
    spec.fileStep = stepFromFile == "1";
    value = static_cast<float>(stored);
    return std::isfinite(value);
}
}
void AionProcessor::serviceAfx() {
    std::lock_guard guard(midiSettingsMutex);
    afxOwner.service();
    // Publish the committed routing mask for chain admission. Audio still
    // validates every chain against its own installed registry.
    engine.admitAfxLetters(afxOwner.letterMask());
    if (!afxRestorePending || afxOwner.pending()) return;
    if (afxRestoreSubmitted) {
        afxRestoreSubmitted = false;
        afxRestorePending = false;
        afxRestoreFailed = afxOwner.lastAudioStatus() != aion::AfxInstallStatus::ready;
        return;
    }
    if (!engine.generation()) return; // Not prepared yet: retry on the next tick.
    const auto outcome = afxOwner.replaceAll(afxSettings.specs, afxSettings.count);
    if (outcome.status == aion::AfxEditStatus::queued) {
        afxRestoreSubmitted = true;
        return;
    }
    if (outcome.status == aion::AfxEditStatus::noChange) {
        afxRestorePending = false;
        afxRestoreFailed = false;
        return;
    }
    afxRestorePending = false;
    afxRestoreFailed = true;
}
void AionProcessor::afxSnapshot(juce::DynamicObject& object) {
    std::lock_guard guard(midiSettingsMutex);
    juce::Array<juce::var> effects;
    for (unsigned i = 0; i < afxOwner.count(); ++i) {
        const auto* spec = afxOwner.at(i);
        if (!spec) break;
        auto* item = new juce::DynamicObject;
        item->setProperty("id", afxText(spec->id));
        item->setProperty("name", afxText(spec->displayName));
        item->setProperty("letter", juce::String::charToString(spec->letter));
        item->setProperty("backend", afxBackendText(spec->backend));
        item->setProperty("processor", afxProcessorText(spec->backend));
        item->setProperty("version", static_cast<int>(spec->version));
        item->setProperty("instance", static_cast<juce::int64>(spec->instance));
        item->setProperty("enabled", spec->enabled);
        auto* values = new juce::DynamicObject;
        auto* parameters = new juce::DynamicObject;
        for (unsigned p = 0; p < spec->parameterCount; ++p) {
            const auto& parameter = spec->parameters[p];
            const auto name = juce::String::fromUTF8(parameter.name.data(), static_cast<int>(aion::afx::textOf(parameter.name).size()));
            values->setProperty(name, spec->values[p]);
            auto* detail = new juce::DynamicObject;
            detail->setProperty("label", afxText(parameter.label));
            detail->setProperty("min", parameter.minimum);
            detail->setProperty("max", parameter.maximum);
            detail->setProperty("default", parameter.defaultValue);
            detail->setProperty("step", parameter.step);
            detail->setProperty("fileLabel", parameter.fileLabel);
            detail->setProperty("fileStep", parameter.fileStep);
            parameters->setProperty(name, juce::var(detail));
        }
        item->setProperty("values", juce::var(values));
        item->setProperty("parameters", juce::var(parameters));
        effects.add(juce::var(item));
    }
    object.setProperty("afx", juce::var(effects));
    object.setProperty("afxCount", static_cast<int>(afxOwner.count()));
    object.setProperty("afxLetterMask", static_cast<int>(afxOwner.letterMask()));
    object.setProperty("afxRevision", static_cast<juce::int64>(afxOwner.revision()));
    object.setProperty("afxPending", afxOwner.pending());
    object.setProperty("afxPendingValue", afxOwner.pendingValues());
    object.setProperty("afxValueRevision", static_cast<juce::int64>(afxOwner.valueRevision()));
    object.setProperty("afxValueStatus", juce::String(valueStatusText(afxOwner.lastValueAudioStatus())));
    object.setProperty("afxLastValueFailure", juce::String::fromUTF8(afxOwner.lastValueFailure().c_str()));
    object.setProperty("afxRestorePending", afxRestorePending);
    object.setProperty("afxRestoreFailed", afxRestoreFailed);
    object.setProperty("afxLastStatus", juce::String(afxInstallStatusText(afxOwner.lastAudioStatus())));
    object.setProperty("afxLastFailure", juce::String::fromUTF8(afxOwner.lastFailure().c_str()));
}
bool AionProcessor::afxRequest(const juce::var& request, juce::DynamicObject& result) {
    const auto fail = [&](const char* why) { result.setProperty("error", why); return false; };
    std::lock_guard guard(midiSettingsMutex);
    // Consume a ready receipt first so a status query and an edit decision both
    // describe the latest committed registry, never a stale one.
    serviceAfx();
    auto* object = request.getDynamicObject();
    if (!object) return fail("Expected afx request object");
    const auto action = request.getProperty("action", "status").toString();
    if (action == "status" || action == "list") {
        afxSnapshot(result);
        return true;
    }
    if (action == "cancel") {
        afxOwner.cancel();
        afxRestorePending = false;
        afxRestoreSubmitted = false;
        afxRestoreFailed = false;
        result.setProperty("cancelled", true);
        return true;
    }
    const auto generation = request.getProperty("generation", {});
    if (!generation.isInt() || static_cast<int>(generation) != static_cast<int>(engine.generation()))
        return fail("Audio generation changed");
    const auto report = [&](const aion::AfxImportOutcome& outcome) {
        result.setProperty("afxStatus", juce::String(aion::toString(outcome.status).data(),
                                                     static_cast<int>(aion::toString(outcome.status).size())));
        if (!outcome.effectId.empty()) result.setProperty("effectId", juce::String::fromUTF8(outcome.effectId.c_str()));
        if (outcome.suggestedLetter) result.setProperty("suggestedLetter", juce::String::charToString(outcome.suggestedLetter));
        if (outcome.request) result.setProperty("requestId", static_cast<juce::int64>(outcome.request));
        if (outcome.status == aion::AfxEditStatus::queued || outcome.status == aion::AfxEditStatus::noChange) return true;
        result.setProperty("error", juce::String::fromUTF8(outcome.detail.c_str()));
        return false;
    };
    if (action == "import") {
        const auto document = request.getProperty("document", {});
        if (!document.isString()) return fail("Expected .afx document text");
        const auto text = document.toString();
        if (text.getNumBytesAsUTF8() > static_cast<int>(aion::afx::defaultLimits.documentBytes))
            return fail(".afx document exceeds the byte limit");
        char letter = 0;
        if (object->hasProperty("letter")) {
            const auto requested = request.getProperty("letter", {}).toString();
            if (requested.length() != 1) return fail("Expected a single chain letter");
            letter = static_cast<char>(requested[0]);
            if (letter >= 'a' && letter <= 'z') letter = static_cast<char>(letter - 'a' + 'A');
            if (letter < 'A' || letter > 'Z') return fail("Expected a single chain letter");
        }
        bool enabled = true;
        if (object->hasProperty("enabled")) {
            const auto value = request.getProperty("enabled", {});
            if (!value.isBool()) return fail("Expected a boolean enabled flag");
            enabled = static_cast<bool>(value);
        }
        return report(afxOwner.import(text.toStdString(), letter, enabled));
    }
    if (action == "set") {
        const auto id = request.getProperty("id", {});
        if (!id.isString()) return fail("Expected an effect identity");
        const auto* spec = afxOwner.find(id.toString().toStdString());
        if (!spec) return fail("Unknown effect identity");
        const auto values = request.getProperty("values", {});
        if (!values.isObject()) return fail("Expected a values object");
        const auto* valueObject = values.getDynamicObject();
        if (!valueObject) return fail("Expected a values object");
        std::array<float, aion::afx::parameterCapacity> next{};
        for (unsigned p = 0; p < spec->parameterCount; ++p) {
            const auto name = juce::String::fromUTF8(
                spec->parameters[p].name.data(), static_cast<int>(aion::afx::textOf(spec->parameters[p].name).size()));
            const auto value = valueObject->getProperty(juce::Identifier(name));
            if (!(value.isDouble() || value.isInt() || value.isInt64())) return fail("Expected a numeric control value");
            next[p] = static_cast<float>(static_cast<double>(value));
        }
        bool enabled = spec->enabled;
        if (object->hasProperty("enabled")) {
            const auto value = request.getProperty("enabled", {});
            if (!value.isBool()) return fail("Expected a boolean enabled flag");
            enabled = static_cast<bool>(value);
        }
        // Sample offset from the first sample of the next callback. The anchor is
        // audio-owned end of the last completed callback, published separately
        // from lossy telemetry. Audio may still advance after this read; such a
        // deadline race is rejected rather than silently clamped.
        std::uint64_t offset = 0;
        if (object->hasProperty("offset")) {
            const auto value = request.getProperty("offset", {});
            if (!(value.isInt() || value.isInt64() || value.isDouble()))
                return fail("Expected an integral sample offset");
            const double number = static_cast<double>(value);
            if (!std::isfinite(number) || number < 0 ||
                number > static_cast<double>(aion::afx::maxScheduleOffset) || std::floor(number) != number)
                return fail("Sample offset outside the admitted range");
            offset = static_cast<std::uint64_t>(number);
        }
        const std::uint64_t frame = engine.afxScheduleAnchor() + offset;
        const auto outcome = afxOwner.scheduleValues(id.toString().toStdString(), next, enabled, frame);
        result.setProperty("afxStatus", juce::String(aion::toString(outcome.status).data(),
                                                     static_cast<int>(aion::toString(outcome.status).size())));
        result.setProperty("frame", static_cast<juce::int64>(outcome.frame));
        if (outcome.request) result.setProperty("requestId", static_cast<juce::int64>(outcome.request));
        if (outcome.status == aion::AfxEditStatus::queued) return true;
        result.setProperty("error", juce::String::fromUTF8(outcome.detail.c_str()));
        return false;
    }
    return fail("Unknown afx action");
}
void AionProcessor::saveAfx(juce::ValueTree& state) const {
    juce::ValueTree bank("AfxRegistry");
    bank.setProperty("version", 1, nullptr);
    for (unsigned i = 0; i < afxOwner.count(); ++i) {
        const auto* spec = afxOwner.at(i);
        if (!spec) break;
        juce::ValueTree effect("Effect");
        effect.setProperty("id", afxText(spec->id), nullptr);
        effect.setProperty("name", afxText(spec->displayName), nullptr);
        effect.setProperty("letter", juce::String::charToString(spec->letter), nullptr);
        effect.setProperty("backend", afxBackendText(spec->backend), nullptr);
        effect.setProperty("processor", afxProcessorText(spec->backend), nullptr);
        effect.setProperty("version", static_cast<int>(spec->version), nullptr);
        effect.setProperty("instance", static_cast<juce::int64>(spec->instance), nullptr);
        effect.setProperty("enabled", spec->enabled ? 1 : 0, nullptr);
        for (unsigned p = 0; p < spec->parameterCount; ++p) {
            const auto& parameter = spec->parameters[p];
            juce::ValueTree stored("Parameter");
            stored.setProperty("name", juce::String::fromUTF8(
                parameter.name.data(), static_cast<int>(aion::afx::textOf(parameter.name).size())), nullptr);
            stored.setProperty("label", afxText(parameter.label), nullptr);
            stored.setProperty("min", afxNumber(parameter.minimum), nullptr);
            stored.setProperty("max", afxNumber(parameter.maximum), nullptr);
            stored.setProperty("default", afxNumber(parameter.defaultValue), nullptr);
            stored.setProperty("step", afxNumber(parameter.step), nullptr);
            stored.setProperty("value", afxNumber(spec->values[p]), nullptr);
            stored.setProperty("fromFile", parameter.fileLabel ? 1 : 0, nullptr);
            stored.setProperty("stepFromFile", parameter.fileStep ? 1 : 0, nullptr);
            effect.appendChild(stored, nullptr);
        }
        bank.appendChild(effect, nullptr);
    }
    state.removeChild(state.getChildWithName("AfxRegistry"), nullptr);
    state.appendChild(bank, nullptr);
}
bool AionProcessor::readAfx(const juce::ValueTree& state, AfxRestored& restored) {
    restored = {};
    const auto stored = state.getChildWithName("AfxRegistry");
    if (!stored.isValid()) return true; // Legacy session: no file-defined effects.
    unsigned count = 0;
    for (const auto& child : state) if (child.hasType("AfxRegistry")) ++count;
    if (count != 1 || !stored.hasType("AfxRegistry")) return false;
    if (!afxExactProperties(stored, {"version"}) || stored.getProperty("version").toString() != "1") return false;
    if (stored.getNumChildren() > static_cast<int>(aion::afx::effectCapacity)) return false;
    for (const auto& child : stored) {
        if (restored.count >= aion::afx::effectCapacity) return false;
        if (!child.hasType("Effect")) return false;
        if (!afxExactProperties(child, {"id", "name", "letter", "backend", "processor", "version", "instance", "enabled"}))
            return false;
        aion::afx::EffectSpec spec;
        const auto id = child.getProperty("id").toString();
        const auto name = child.getProperty("name").toString();
        if (id.isEmpty() || id.getNumBytesAsUTF8() > static_cast<int>(aion::afx::nameBytes)) return false;
        if (name.getNumBytesAsUTF8() > static_cast<int>(aion::afx::nameBytes)) return false;
        const auto letter = child.getProperty("letter").toString();
        if (letter.length() != 1) return false;
        const auto code = static_cast<char>(letter[0]);
        if (code < 'A' || code > 'Z') return false;
        if (aion::signalChainCodes.find(code) != std::string_view::npos) return false;
        aion::afx::Backend backend = aion::afx::Backend::none;
        const auto backendText = child.getProperty("backend").toString();
        if (!aion::afx::backendFromId(backendText.toStdString(), backend)) return false;
        if (child.getProperty("processor").toString() != afxProcessorText(backend)) return false;
        long version = 0, instance = 0;
        if (!afxPropertyInteger(child, "version", version) || !afxPropertyInteger(child, "instance", instance)) return false;
        if (version != static_cast<long>(aion::afx::backendVersion(backend))) return false;
        // Bounded instance identity: a persisted serial, never an unbounded count.
        if (instance < 1 || instance > 1000000L) return false;
        const auto enabledText = child.getProperty("enabled").toString();
        if (enabledText != "0" && enabledText != "1") return false;
        aion::afx::assignText(spec.id, id.toStdString());
        aion::afx::assignText(spec.displayName, name.toStdString());
        spec.letter = code;
        spec.backend = backend;
        spec.version = static_cast<std::uint32_t>(version);
        spec.instance = static_cast<std::uint32_t>(instance);
        spec.enabled = enabledText == "1";
        spec.parameterCount = static_cast<std::uint8_t>(aion::afx::StereoGainKernel::parameterCount);
        if (child.getNumChildren() != static_cast<int>(spec.parameterCount)) return false;
        int index = 0;
        for (const auto& parameter : child) {
            if (index >= static_cast<int>(spec.parameterCount)) return false;
            if (!afxReadParameter(parameter, static_cast<unsigned>(index), spec.parameters[index], spec.values[index]))
                return false;
            ++index;
        }
        for (unsigned earlier = 0; earlier < restored.count; ++earlier)
            if (restored.specs[earlier].letter == spec.letter ||
                aion::afx::sameIdentity(restored.specs[earlier], spec)) return false;
        if (!aion::afx::validEffectSpec(spec)) return false;
        restored.specs[restored.count++] = spec;
        restored.letterMask |= aion::afx::letterBit(spec.letter);
    }
    return true;
}
