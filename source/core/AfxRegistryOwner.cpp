// SPDX-License-Identifier: AGPL-3.0-only
#include "core/AfxRegistryOwner.h"
#include <algorithm>
#include <cmath>
#include <new>
#include <vector>
namespace aion {
namespace {
const std::vector<std::string>& factoryEffectNames() {
    // Factory identities the reference loader refuses to shadow. Kept as
    // identities, never as the chain-letter alphabet.
    static const std::vector<std::string> names = {
        "compressor", "delay", "distortion", "fuzz", "overdrive", "machineReverb",
        "arpDelay", "dusk", "harmony", "griz", "zigZ", "eq", "reverb"};
    return names;
}
char upperLetter(char code) noexcept {
    return code >= 'a' && code <= 'z' ? static_cast<char>(code - 'a' + 'A') : code;
}
std::string_view installStatusText(AfxInstallStatus status) noexcept {
    switch (status) {
    case AfxInstallStatus::ready: return "ready";
    case AfxInstallStatus::cancelled: return "cancelled";
    case AfxInstallStatus::stale: return "stale";
    case AfxInstallStatus::busy: return "busy";
    case AfxInstallStatus::failed: return "failed";
    }
    return "unknown";
}
bool sameSchema(const afx::EffectSpec& a, const afx::EffectSpec& b) noexcept {
    if (a.backend != b.backend || a.version != b.version || a.parameterCount != b.parameterCount) return false;
    for (unsigned i = 0; i < afx::parameterCapacity; ++i) {
        const auto& p = a.parameters[i];
        const auto& q = b.parameters[i];
        if (afx::textOf(p.name) != afx::textOf(q.name)) return false;
        if (afx::textOf(p.label) != afx::textOf(q.label)) return false;
        if (p.minimum != q.minimum || p.maximum != q.maximum) return false;
        if (p.defaultValue != q.defaultValue || p.step != q.step) return false;
        if (p.fileLabel != q.fileLabel || p.fileStep != q.fileStep) return false;
    }
    return true;
}
}
std::string_view toString(AfxEditStatus status) noexcept {
    switch (status) {
    case AfxEditStatus::queued: return "queued";
    case AfxEditStatus::needsDecision: return "needs_decision";
    case AfxEditStatus::unsupported: return "unsupported";
    case AfxEditStatus::invalid: return "invalid";
    case AfxEditStatus::busy: return "busy";
    case AfxEditStatus::noChange: return "no_change";
    }
    return "unknown";
}
AfxImportOutcome AfxRegistryOwner::import(std::string_view document, char letter, bool enabled) try {
    AfxImportOutcome outcome;
    if (pendingRequest) {
        outcome.status = AfxEditStatus::busy;
        outcome.detail = "transaction_pending";
        return outcome;
    }
    const auto parsed = afx::parseDefinition(document);
    if (!parsed.ok) {
        outcome.status = AfxEditStatus::invalid;
        outcome.detail = "parse_" + std::string(afx::toString(parsed.error.code));
        return outcome;
    }
    return admit(parsed.definition, letter, enabled);
} catch (const std::bad_alloc&) {
    // Admission allocates only in local preparation, before submit transfers a
    // fixed snapshot. A failed parse/plan/resolve must remain a failed command.
    AfxImportOutcome outcome;
    outcome.status = AfxEditStatus::invalid;
    outcome.detail = "out_of_memory";
    return outcome;
}
AfxImportOutcome AfxRegistryOwner::admit(const afx::Definition& definition, char letter, bool enabled) {
    AfxImportOutcome outcome;
    if (!definition.libraries.empty()) {
        outcome.status = AfxEditStatus::unsupported;
        outcome.detail = "library_payload_not_imported";
        return outcome;
    }
    if (definition.effects.empty()) {
        outcome.status = AfxEditStatus::invalid;
        outcome.detail = "no_effects";
        return outcome;
    }
    if (letter && definition.effects.size() != 1) {
        outcome.status = AfxEditStatus::invalid;
        outcome.detail = "explicit_letter_requires_single_effect";
        return outcome;
    }
    afx::RegistryView view;
    view.builtinLetters = signalChainCodes;
    view.reservedNames = factoryEffectNames();
    view.maxCustomEffects = afx::effectCapacity;
    for (unsigned i = 0; i < committedCount; ++i)
        view.customEffects.push_back({std::string(afx::textOf(committed[i].id)), committed[i].letter});
    const auto plan = afx::planRegistration(definition, view, afx::backendCatalog());
    if (plan.status == afx::PlanStatus::rejected) {
        outcome.status = AfxEditStatus::invalid;
        outcome.detail = "plan_rejected";
        for (const auto& reason : plan.reasons) outcome.detail += ";" + reason;
        return outcome;
    }
    for (std::size_t i = 0; i < plan.effects.size(); ++i) {
        if (plan.effects[i].status != afx::MemberStatus::unsupported) continue;
        outcome.status = AfxEditStatus::unsupported;
        outcome.effectId = definition.effects[i].id;
        outcome.detail = "member_unsupported";
        for (const auto& reason : plan.effects[i].reasons) outcome.detail += ";" + reason;
        return outcome;
    }
    Registry next = committed;
    auto count = committedCount;
    for (std::size_t i = 0; i < definition.effects.size(); ++i) {
        const auto& candidate = definition.effects[i];
        const auto& member = plan.effects[i];
        const int existing = indexOf(next, count, candidate.id);
        char assigned = 0;
        if (existing >= 0) {
            // A replacement keeps the letter that already routes it: the chain
            // letter is routing, not identity, and re-lettering would strand
            // every saved chain that names it.
            assigned = next[static_cast<unsigned>(existing)].letter;
        } else if (letter) {
            assigned = upperLetter(letter);
        } else if (member.assignedLetter) {
            assigned = member.assignedLetter;
        } else if (member.suggestedLetter) {
            outcome.status = AfxEditStatus::needsDecision;
            outcome.detail = "letter_in_use";
            outcome.effectId = candidate.id;
            outcome.suggestedLetter = member.suggestedLetter;
            return outcome;
        } else {
            outcome.status = AfxEditStatus::invalid;
            outcome.detail = "no_free_letter";
            outcome.effectId = candidate.id;
            return outcome;
        }
        if (assigned < 'A' || assigned > 'Z') {
            outcome.status = AfxEditStatus::invalid;
            outcome.detail = "invalid_letter";
            outcome.effectId = candidate.id;
            return outcome;
        }
        if (signalChainCodes.find(assigned) != std::string_view::npos) {
            outcome.status = AfxEditStatus::invalid;
            outcome.detail = "builtin_letter";
            outcome.effectId = candidate.id;
            return outcome;
        }
        for (unsigned j = 0; j < count; ++j) {
            if (next[j].letter != assigned) continue;
            if (afx::textOf(next[j].id) == candidate.id) continue;
            outcome.status = AfxEditStatus::invalid;
            outcome.detail = "letter_conflict";
            outcome.effectId = candidate.id;
            return outcome;
        }
        const auto resolution = afx::resolveEffect(candidate, assigned, enabled);
        if (!afx::descriptorReady(resolution.status)) {
            outcome.status = AfxEditStatus::unsupported;
            outcome.effectId = candidate.id;
            outcome.detail = std::string(afx::toString(resolution.status)) +
                             (resolution.detail.empty() ? "" : ":" + resolution.detail);
            return outcome;
        }
        auto spec = resolution.effect;
        if (existing >= 0) {
            const auto& old = next[static_cast<unsigned>(existing)];
            spec.instance = old.instance;
            if (!sameSchema(old, spec)) ++spec.instance;
            next[static_cast<unsigned>(existing)] = spec;
        } else {
            if (count >= afx::effectCapacity) {
                outcome.status = AfxEditStatus::invalid;
                outcome.detail = "capacity";
                outcome.effectId = candidate.id;
                return outcome;
            }
            spec.instance = 1;
            next[count++] = spec;
        }
        outcome.effectId = std::string(afx::textOf(spec.id));
    }
    intent = next;
    intentCount = count;
    if (!submit()) {
        intent = committed;
        intentCount = committedCount;
        outcome.status = AfxEditStatus::invalid;
        outcome.detail = engine.generation() ? "engine_rejected" : "engine_not_prepared";
        return outcome;
    }
    outcome.status = AfxEditStatus::queued;
    outcome.request = pendingRequest;
    return outcome;
}
AfxImportOutcome AfxRegistryOwner::setValues(std::string_view id,
                                             const std::array<float, afx::parameterCapacity>& values,
                                             bool enabled) {
    AfxImportOutcome outcome;
    outcome.effectId = std::string(id);
    if (pendingRequest) {
        outcome.status = AfxEditStatus::busy;
        outcome.detail = "transaction_pending";
        return outcome;
    }
    const int existing = indexOf(committed, committedCount, id);
    if (existing < 0) {
        outcome.status = AfxEditStatus::invalid;
        outcome.detail = "unknown_effect";
        return outcome;
    }
    auto spec = committed[static_cast<unsigned>(existing)];
    for (unsigned i = 0; i < afx::parameterCapacity; ++i) {
        const auto& parameter = spec.parameters[i];
        const float value = values[i];
        if (!std::isfinite(value) || value < parameter.minimum || value > parameter.maximum) {
            outcome.status = AfxEditStatus::invalid;
            outcome.detail = "value_out_of_range";
            return outcome;
        }
    }
    spec.values = values;
    spec.enabled = enabled;
    Registry next = committed;
    next[static_cast<unsigned>(existing)] = spec;
    if (sameRegistry(next, committedCount, committed, committedCount)) {
        outcome.status = AfxEditStatus::noChange;
        return outcome;
    }
    intent = next;
    intentCount = committedCount;
    if (!submit()) {
        intent = committed;
        intentCount = committedCount;
        outcome.status = AfxEditStatus::invalid;
        outcome.detail = engine.generation() ? "engine_rejected" : "engine_not_prepared";
        return outcome;
    }
    outcome.status = AfxEditStatus::queued;
    outcome.request = pendingRequest;
    return outcome;
}
AfxImportOutcome AfxRegistryOwner::replaceAll(const std::array<afx::EffectSpec, afx::effectCapacity>& specs,
                                              std::uint8_t count) {
    AfxImportOutcome outcome;
    if (pendingRequest) {
        outcome.status = AfxEditStatus::busy;
        outcome.detail = "transaction_pending";
        return outcome;
    }
    if (count > afx::effectCapacity) {
        outcome.status = AfxEditStatus::invalid;
        outcome.detail = "capacity";
        return outcome;
    }
    Registry next{};
    for (unsigned i = 0; i < count; ++i) {
        if (!afx::validEffectSpec(specs[i])) {
            outcome.status = AfxEditStatus::invalid;
            outcome.detail = "invalid_spec";
            return outcome;
        }
        for (unsigned j = 0; j < i; ++j)
            if (next[j].letter == specs[i].letter || afx::sameIdentity(next[j], specs[i])) {
                outcome.status = AfxEditStatus::invalid;
                outcome.detail = "duplicate_identity_or_letter";
                return outcome;
            }
        next[i] = specs[i];
    }
    if (sameRegistry(next, count, committed, committedCount)) {
        outcome.status = AfxEditStatus::noChange;
        return outcome;
    }
    intent = next;
    intentCount = count;
    if (!submit()) {
        intent = committed;
        intentCount = committedCount;
        outcome.status = AfxEditStatus::invalid;
        outcome.detail = engine.generation() ? "engine_rejected" : "engine_not_prepared";
        return outcome;
    }
    outcome.status = AfxEditStatus::queued;
    outcome.request = pendingRequest;
    return outcome;
}
void AfxRegistryOwner::service() noexcept {
    AfxInstallResult result{};
    while (engine.popAfxInstallResult(result)) {
        if (!pendingRequest || result.requestId != pendingRequest) continue; // cancelled/older
        if (result.generation != pendingGeneration) {
            pendingRequest = 0;
            intent = committed;
            intentCount = committedCount;
            lastStatus = AfxInstallStatus::stale;
            lastFailureReason = "generation_changed";
            continue;
        }
        pendingRequest = 0;
        if (result.status == AfxInstallStatus::ready && result.transaction == pendingRevision) {
            committed = intent;
            committedCount = intentCount;
            committedRevision = pendingRevision;
            engine.admitAfxLetters(result.letterMask);
            lastStatus = AfxInstallStatus::ready;
            lastFailureReason = "ready";
        } else {
            // Whole-document rollback: the previously audible registry, its
            // routing and its values stay exactly as they were.
            intent = committed;
            intentCount = committedCount;
            lastStatus = result.status;
            lastFailureReason = std::string(installStatusText(result.status));
        }
    }
    if (pendingRequest && pendingGeneration != engine.generation()) {
        // A host reconfigure retired the generation. Audio keeps its registry;
        // keep the intent and republish it into the new generation instead of
        // silently dropping an accepted edit.
        pendingRequest = 0;
        if (pendingCancellation) {
            intent = committed;
            intentCount = committedCount;
        }
        lastStatus = AfxInstallStatus::stale;
        lastFailureReason = "generation_changed";
    }
    if (!pendingRequest && engine.generation() && differs()) submit();
}
void AfxRegistryOwner::cancel() noexcept {
    engine.cancelAfxInstall();
    // Audio may already have installed this intent. Keep its ownership until
    // the terminal receipt: ready commits the audible fact; cancelled rolls
    // back. Discarding the request here would also strand Engine's queue slot.
    pendingCancellation = pendingRequest != 0;
    if (!pendingRequest) {
        intent = committed;
        intentCount = committedCount;
    }
    lastStatus = AfxInstallStatus::cancelled;
    lastFailureReason = "cancelled";
}
bool AfxRegistryOwner::submit() noexcept {
    if (pendingRequest || !engine.generation()) return false;
    afx::RegistrySnapshot snapshot = afx::snapshotOf(intent, intentCount, nextRevision);
    if (!afx::validSnapshot(snapshot)) return false;
    AfxInstallRequest request{};
    request.snapshot = snapshot;
    request.generation = engine.generation();
    request.requestId = nextRequest;
    // The transaction token is the owner's own registry revision, echoed back by
    // the audio owner; the result's `revision` is the audio registry revision
    // that install produced. They are different sequences on purpose.
    request.transaction = snapshot.revision;
    if (!engine.enqueueAfxInstall(request)) return false;
    pendingRequest = request.requestId;
    pendingCancellation = false;
    pendingGeneration = request.generation;
    pendingRevision = snapshot.revision;
    if (++nextRequest == 0) nextRequest = 1;
    ++nextRevision;
    return true;
}
bool AfxRegistryOwner::differs() const noexcept { return !sameRegistry(intent, intentCount, committed, committedCount); }
const afx::EffectSpec* AfxRegistryOwner::find(std::string_view id) const noexcept {
    const auto index = indexOf(committed, committedCount, id);
    return index < 0 ? nullptr : &committed[static_cast<unsigned>(index)];
}
std::uint32_t AfxRegistryOwner::letterMask() const noexcept {
    std::uint32_t mask = 0;
    for (unsigned i = 0; i < committedCount; ++i) mask |= afx::letterBit(committed[i].letter);
    return mask;
}
int AfxRegistryOwner::indexOf(const Registry& registry, std::uint8_t count, std::string_view id) noexcept {
    for (unsigned i = 0; i < count; ++i)
        if (afx::textOf(registry[i].id) == id) return static_cast<int>(i);
    return -1;
}
bool AfxRegistryOwner::sameRegistry(const Registry& a, std::uint8_t aCount, const Registry& b,
                                    std::uint8_t bCount) noexcept {
    if (aCount != bCount) return false;
    for (unsigned i = 0; i < aCount; ++i) {
        if (afx::textOf(a[i].id) != afx::textOf(b[i].id)) return false;
        if (afx::textOf(a[i].displayName) != afx::textOf(b[i].displayName)) return false;
        if (a[i].letter != b[i].letter || a[i].enabled != b[i].enabled) return false;
        if (a[i].instance != b[i].instance) return false;
        if (!sameSchema(a[i], b[i])) return false;
        if (a[i].values != b[i].values) return false;
    }
    return true;
}
}
