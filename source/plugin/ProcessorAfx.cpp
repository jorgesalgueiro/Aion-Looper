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
    case aion::AfxValueStatus::staleTrack: return "stale_track";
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
// A control descriptor as persisted: the resolved schema, its provenance and,
// for version-1 state only, the single legacy accepted value. Reading requires
// the exact canonical order of the effect's backend so the audio mapping never
// depends on object iteration order. Version 2 stores values per track in
// `Tracks`.
bool afxReadParameter(const juce::ValueTree& tree, aion::afx::Backend backend, unsigned index,
                      aion::afx::ParameterSpec& spec, float* value, bool expectValue) {
    if (!tree.hasType("Parameter")) return false;
    if (expectValue) {
        if (!afxExactProperties(tree, {"name", "label", "min", "max", "default", "step", "value", "fromFile", "stepFromFile"}))
            return false;
    } else {
        if (!afxExactProperties(tree, {"name", "label", "min", "max", "default", "step", "fromFile", "stepFromFile"}))
            return false;
    }
    const auto expected = aion::afx::backendParameterName(backend, index);
    if (expected.empty()) return false;
    const auto name = tree.getProperty("name").toString();
    if (name != juce::String::fromUTF8(expected.data(), static_cast<int>(expected.size()))) return false;
    const auto label = tree.getProperty("label").toString();
    if (label.getNumBytesAsUTF8() > static_cast<int>(aion::afx::labelBytes)) return false;
    double minimum = 0, maximum = 0, defaultValue = 0, step = 0;
    if (!afxPropertyNumber(tree, "min", minimum) || !afxPropertyNumber(tree, "max", maximum) ||
        !afxPropertyNumber(tree, "default", defaultValue) || !afxPropertyNumber(tree, "step", step))
        return false;
    if (expectValue && value) {
        double stored = 0;
        if (!afxPropertyNumber(tree, "value", stored)) return false;
        *value = static_cast<float>(stored);
        if (!std::isfinite(*value)) return false;
    }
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
    return true;
}
}
const char* AionProcessor::afxImportStageText(AfxImportStage stage) noexcept {
    switch (stage) {
    case AfxImportStage::none: return "none";
    case AfxImportStage::choosing: return "choosing";
    case AfxImportStage::queued: return "queued";
    case AfxImportStage::ready: return "ready";
    case AfxImportStage::refused: return "refused";
    case AfxImportStage::cancelled: return "cancelled";
    case AfxImportStage::needsDecision: return "needs_decision";
    }
    return "none";
}
void AionProcessor::serviceAfx() {
    std::lock_guard guard(midiSettingsMutex);
    // A completed native picker is an import intent like any other: it is read
    // and validated here, off audio, and submitted through the same owner.
    serviceAfxPicker();
    closeAfxChooser();
    afxOwner.service();
    // Resolve this import's own caption only from the owner's exact receipt.
    // Admission (`queued`) is never terminal and a busy/deferred transaction
    // keeps the pending stage instead of being reported as a refusal.
    serviceAfxImportLocked();
    // A pending chain-letter decision is message-owner state too: retire it on a
    // reconfigure/host-load/new-picker authority change and keep its available
    // letters current when another import changes the registry.
    serviceAfxDecisionLocked();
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
    // A scheduled value/toggle edit can still own its exact audio receipt here
    // (the audio callback has not retired it yet). That is a transient owner
    // state, not a failed registry restore: keep the validated host intent and
    // retry on the next service point instead of silently dropping the load.
    if (outcome.status == aion::AfxEditStatus::busy) return;
    if (outcome.status == aion::AfxEditStatus::noChange) {
        afxRestorePending = false;
        afxRestoreFailed = false;
        return;
    }
    afxRestorePending = false;
    afxRestoreFailed = true;
}
juce::String AionProcessor::afxBoundedText(const juce::String& text, int maxBytes) {
    if (maxBytes <= 0 || text.getNumBytesAsUTF8() <= maxBytes) return text;
    juce::String bounded(text);
    while (bounded.isNotEmpty() && bounded.getNumBytesAsUTF8() > maxBytes)
        bounded = bounded.dropLastCharacters(1);
    return bounded;
}
void AionProcessor::publishAfxImportLocked(AfxImportStage stage, std::uint64_t generation,
                                           std::uint32_t request, const juce::String& reason,
                                           const juce::String& effect, char letter) {
    afxImport.stage = stage;
    afxImport.generation = generation;
    afxImport.request = request;
    afxImport.reason = afxBoundedText(reason, 96);
    afxImport.effect = afxBoundedText(effect, 64);
    afxImport.letter = letter;
    if (++afxImport.serial == 0) afxImport.serial = 1;
}
void AionProcessor::retireAfxImportFeedbackLocked() {
    if (afxImport.stage == AfxImportStage::none) return;
    afxImport.stage = AfxImportStage::none;
    afxImport.generation = 0;
    afxImport.request = 0;
    afxImport.reason.clear();
    afxImport.effect.clear();
    afxImport.letter = 0;
    if (++afxImport.serial == 0) afxImport.serial = 1;
}
void AionProcessor::serviceAfxImportLocked() {
    if (afxImport.stage == AfxImportStage::none) return;
    const auto generation = engine.generation();
    if (afxImport.stage == AfxImportStage::choosing) {
        // The chooser intent itself is fenced by serviceAfxPicker. A reconfigure
        // retires it without inventing a terminal claim for the abandoned choice.
        if (afxImport.generation != generation) retireAfxImportFeedbackLocked();
        return;
    }
    if (afxImport.stage == AfxImportStage::needsDecision) {
        // The decision owns this pending stage; serviceAfxDecisionLocked retires
        // both records together when its authority is gone.
        if (afxImport.generation != generation) retireAfxImportFeedbackLocked();
        return;
    }
    if (afxImport.stage != AfxImportStage::queued) return;
    if (afxImport.generation != generation) {
        // The generation that would have installed this document is gone; its
        // pending caption must not survive as a ready claim.
        retireAfxImportFeedbackLocked();
        return;
    }
    // Busy deferral remains pending. Only the exact terminal receipt for this
    // import's own install request may resolve it.
    if (afxOwner.pending()) return;
    if (!afxImport.request || afxOwner.lastInstallRequest() != afxImport.request) {
        // A newer unrelated install (external CLI, host restore or a superseding
        // chooser) owns the owner's latest receipt. This claim can never become
        // ready and must not borrow that receipt.
        retireAfxImportFeedbackLocked();
        return;
    }
    const auto request = afxImport.request;
    const auto effect = afxImport.effect;
    char letter = afxImport.letter;
    if (const auto* spec = afxOwner.find(effect.toStdString())) letter = spec->letter;
    switch (afxOwner.lastAudioStatus()) {
    case aion::AfxInstallStatus::ready:
        publishAfxImportLocked(AfxImportStage::ready, generation, request, "ready", effect, letter);
        break;
    case aion::AfxInstallStatus::cancelled:
        publishAfxImportLocked(AfxImportStage::cancelled, generation, request, "cancelled", effect, letter);
        break;
    case aion::AfxInstallStatus::stale:
        retireAfxImportFeedbackLocked();
        break;
    case aion::AfxInstallStatus::busy:
    case aion::AfxInstallStatus::failed:
        publishAfxImportLocked(AfxImportStage::refused, generation, request,
                               juce::String::fromUTF8(afxOwner.lastFailure().data(), static_cast<int>(afxOwner.lastFailure().size())), effect, letter);
        break;
    }
}
void AionProcessor::retireAfxDecisionLocked() {
    if (!afxDecision.active) return;
    afxDecision.active = false;
    afxDecision.document.clear();
    afxDecision.effect.clear();
    afxDecision.letters.clear();
    afxDecision.reason.clear();
    afxDecision.requested = 0;
    afxDecision.suggested = 0;
    afxDecision.generation = 0;
    afxDecision.restoreEpoch = 0;
    afxDecision.token = 0;
    afxDecision.enabled = false;
    if (++afxDecision.serial == 0) afxDecision.serial = 1;
}
bool AionProcessor::createAfxDecisionLocked(const std::string& document,
                                            const aion::AfxImportOutcome& outcome,
                                            bool enabled, unsigned token) {
    // Only one supported single-effect document whose requested letter is
    // occupied reaches this point. Keep the exact validated bytes: a later file
    // edit can never change what the user confirms.
    auto letters = afxOwner.availableLetters();
    if (letters.empty()) return false;
    afxDecision.active = true;
    afxDecision.document = document;
    afxDecision.effect = outcome.effectId;
    afxDecision.requested = outcome.requestedLetter;
    afxDecision.suggested = letters.find(outcome.suggestedLetter) != std::string::npos
                                ? outcome.suggestedLetter
                                : letters.front();
    afxDecision.letters = std::move(letters);
    afxDecision.reason = "letter_in_use";
    afxDecision.enabled = enabled;
    afxDecision.generation = engine.generation();
    afxDecision.restoreEpoch = afxPickerRestoreEpoch;
    afxDecision.token = token;
    if (++afxDecision.serial == 0) afxDecision.serial = 1;
    return true;
}
bool AionProcessor::refreshAfxDecisionLettersLocked() {
    auto letters = afxOwner.availableLetters();
    if (letters == afxDecision.letters) return false;
    afxDecision.letters = std::move(letters);
    afxDecision.suggested = afxDecision.letters.empty() ? 0 : afxDecision.letters.front();
    if (++afxDecision.serial == 0) afxDecision.serial = 1;
    return true;
}
void AionProcessor::publishAfxDecisionStageLocked(const juce::String& reason) {
    // The decision stage is presentation for an import that has NOT been
    // admitted. It carries no install request and makes no success claim.
    publishAfxImportLocked(AfxImportStage::needsDecision, engine.generation(), 0, reason,
                           juce::String::fromUTF8(afxDecision.effect.c_str()));
}
void AionProcessor::serviceAfxDecisionLocked() {
    if (!afxDecision.active) return;
    // All writers are message-thread operations under midiSettingsMutex; a new
    // chooser/cancel/host load retires this record directly. Re-check the
    // captured authority anyway so a stale record can never outlive it.
    if (afxDecision.generation != engine.generation() ||
        afxDecision.restoreEpoch != afxPickerRestoreEpoch ||
        afxDecision.token != afxChooserToken) {
        const auto effect = juce::String::fromUTF8(afxDecision.effect.c_str());
        retireAfxDecisionLocked();
        if (afxImport.stage == AfxImportStage::needsDecision) retireAfxImportFeedbackLocked();
        return;
    }
    // A transient owner transaction is not a decision failure; confirmation
    // revalidates it. Do not rewrite the choice while the user is interacting.
    if (afxOwner.pending() || afxOwner.pendingValues()) return;
    if (afxOwner.find(afxDecision.effect) != nullptr) {
        // The identity appeared while the choice waited. Replacing it here would
        // silently ignore the chosen letter, so the stale decision is retired and
        // the user can start a normal same-identity import.
        const auto effect = juce::String::fromUTF8(afxDecision.effect.c_str());
        retireAfxDecisionLocked();
        publishAfxImportLocked(AfxImportStage::refused, engine.generation(), 0, "identity_exists", effect);
        return;
    }
    if (afxOwner.count() >= aion::afx::effectCapacity) {
        const auto effect = juce::String::fromUTF8(afxDecision.effect.c_str());
        retireAfxDecisionLocked();
        publishAfxImportLocked(AfxImportStage::refused, engine.generation(), 0, "capacity", effect);
        return;
    }
    if (!refreshAfxDecisionLettersLocked()) return;
    afxDecision.reason = afxDecision.letters.empty() ? "no_free_letter" : "letter_changed";
    if (afxDecision.letters.empty()) {
        const auto effect = juce::String::fromUTF8(afxDecision.effect.c_str());
        retireAfxDecisionLocked();
        publishAfxImportLocked(AfxImportStage::refused, engine.generation(), 0, "no_free_letter", effect);
        return;
    }
    publishAfxDecisionStageLocked(afxDecision.reason);
}
void AionProcessor::serviceAfxPicker() {
    // serviceAfx holds midiSettingsMutex, so the host-load epoch read here is
    // coherent with setStateInformation. It can also be entered from a host
    // prepare thread: only the message thread may destroy the dialog object.
    juce::String path;
    bool enabled = false, cancelled = false, retired = false;
    unsigned token = 0;
    {
        std::lock_guard picker(afxPickerMutex);
        // A host state load or a reconfigure supersedes an intent captured under
        // the old authority. Retire it before consuming a selection, and never
        // publish that abandoned selection's status.
        const bool live = afxPickerOpen || !afxPickerPath.isEmpty();
        if (live && (afxChooserGeneration != engine.generation() ||
                     afxChooserRestoreEpoch != afxPickerRestoreEpoch)) {
            retireAfxChooserLocked();
            closeAfxChooserLocked();
            afxPickerSeen = afxPickerSerial;
            retired = true;
        } else if (afxPickerCancelled) {
            // The native dialog completed with no file (OS Cancel). That is a
            // terminal stage, but a superseded authority still publishes nothing.
            afxPickerCancelled = false;
            afxPickerSeen = afxPickerSerial;
            if (afxChooserGeneration != engine.generation() ||
                afxChooserRestoreEpoch != afxPickerRestoreEpoch)
                retired = true;
            else
                cancelled = true;
        } else {
            if (afxPickerSeen == afxPickerSerial) return;
            // Keep a completed selection queued until the committed owner is idle:
            // an install/value receipt or a host restore still owns the transaction,
            // and consuming the path early would drop it as a transient busy refusal.
            if (afxRestorePending || afxOwner.pending() || afxOwner.pendingValues()) return;
            afxPickerSeen = afxPickerSerial;
            path = afxPickerPath;
            enabled = afxPickerEnabled;
            token = afxChooserToken;
            afxPickerPath.clear();
        }
    }
    if (retired) {
        retireAfxImportFeedbackLocked();
        return;
    }
    if (cancelled) {
        // Only this chooser's own pending import becomes cancelled; a terminal
        // caption from an earlier import is left untouched as history.
        if (afxImport.stage == AfxImportStage::choosing || afxImport.stage == AfxImportStage::queued)
            publishAfxImportLocked(AfxImportStage::cancelled, afxImport.generation,
                                   afxImport.request, "cancelled", afxImport.effect, afxImport.letter);
        return;
    }
    if (path.isEmpty()) return;
    aion::AfxImportOutcome outcome;
    std::string document;
    if (!afxImportFile(path, 0, enabled, outcome, &document)) {
        afxPickerMessage = juce::String::fromUTF8(outcome.detail.c_str());
        publishAfxImportLocked(AfxImportStage::refused, engine.generation(), 0,
                               juce::String::fromUTF8(outcome.detail.c_str()));
        return;
    }
    afxPickerMessage = juce::String(aion::toString(outcome.status).data(),
                                    static_cast<int>(aion::toString(outcome.status).size()));
    const auto effect = juce::String::fromUTF8(outcome.effectId.c_str());
    if (outcome.status == aion::AfxEditStatus::needsDecision) {
        // One supported effect whose requested letter is occupied: retain the
        // exact validated bytes and ask the user for an explicit free letter.
        // This is still an intent; nothing is admitted or audible yet.
        if (createAfxDecisionLocked(document, outcome, enabled, token)) {
            publishAfxDecisionStageLocked("letter_in_use");
        } else {
            publishAfxImportLocked(AfxImportStage::refused, engine.generation(), 0,
                                   "no_free_letter", effect);
        }
        return;
    }
    if (outcome.status == aion::AfxEditStatus::queued) {
        // Admission only. The exact install receipt settles ready/refused later.
        publishAfxImportLocked(AfxImportStage::queued, engine.generation(), outcome.request,
                               "queued", effect);
    } else {
        publishAfxImportLocked(AfxImportStage::refused, engine.generation(), 0,
                               juce::String::fromUTF8(outcome.detail.c_str()), effect);
    }
}
void AionProcessor::retireAfxChooserLocked() noexcept {
    // A new token makes every queued completion stale before the dialog is
    // destroyed, so a late callback can never release a newer chooser's state.
    if (!++afxChooserToken) ++afxChooserToken;
    afxPickerOpen = false;
    afxPickerPath.clear();
    afxPickerEnabled = false;
    afxPickerCancelled = false; // An unserviced OS Cancel cannot outlive its intent.
    ++afxPickerSerial; // Retire an unconsumed completed selection as well.
}
void AionProcessor::closeAfxChooserLocked() noexcept {
    // Deleting the FileChooser aborts the native selection. The dialog is a UI
    // object: a host prepare thread retires the intent and lets the message
    // service close it on its next tick.
    afxChooserNeedsClose = afxChooser != nullptr;
}
void AionProcessor::closeAfxChooser() {
    if (!juce::MessageManager::existsAndIsCurrentThread()) return;
    std::unique_ptr<juce::FileChooser> closing;
    {
        std::lock_guard picker(afxPickerMutex);
        if (!afxChooserNeedsClose) return;
        afxChooserNeedsClose = false;
        closing = std::move(afxChooser);
    }
    // Native dialog teardown can dispatch nested messages/completions. Never
    // hold the non-recursive picker mutex across that reentrant boundary.
    closing.reset();
}
unsigned AionProcessor::beginAfxChooser(bool enabled) {
    closeAfxChooser();
    // The recursive settings mutex keeps the published feedback serial coherent
    // with the snapshot; a chooser never opens without a visible chooser stage.
    std::lock_guard guard(midiSettingsMutex);
    std::lock_guard picker(afxPickerMutex);
    if (afxPickerOpen) return 0;
    // A new chooser supersedes any pending letter decision from a completed
    // selection; its exact validated document is discarded, never imported.
    retireAfxDecisionLocked();
    // Message-thread caller: a completion that was retired for a host thread can
    // be closed here, and the new intent supersedes any unserviced selection.
    afxPickerPath.clear();
    afxPickerCancelled = false;
    ++afxPickerSerial;
    if (!++afxChooserToken) ++afxChooserToken;
    afxPickerOpen = true;
    afxPickerEnabled = enabled;
    afxChooserGeneration = engine.generation();
    afxChooserRestoreEpoch = afxPickerRestoreEpoch;
    publishAfxImportLocked(AfxImportStage::choosing, afxChooserGeneration);
    return afxChooserToken;
}
void AionProcessor::launchAfxChooser(unsigned token) {
    const auto alive = afxPickerAlive;
    afxChooser = std::make_unique<juce::FileChooser>(
        "Import .afx effect", juce::File::getSpecialLocation(juce::File::userHomeDirectory), "*.afx;*.json");
    afxChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                            [this, alive, token](const juce::FileChooser& chooser) {
        if (!alive->load(std::memory_order_acquire)) return;
        completeAfxChooser(token, chooser.getResult());
    });
}
void AionProcessor::completeAfxChooser(unsigned token, const juce::File& selected) {
    std::lock_guard picker(afxPickerMutex);
    // An abandoned/superseded intent touches neither the committed registry nor a
    // newer chooser's open state.
    if (!token || token != afxChooserToken || !afxPickerOpen) return;
    afxPickerOpen = false;
    const auto path = selected.getFullPathName();
    if (path.isEmpty() || !selected.existsAsFile()) {
        // OS Cancel (or an unusable selection) is terminal, not an import. The
        // message service publishes the cancelled stage under its own lock.
        afxPickerCancelled = true;
        ++afxPickerSerial;
        return;
    }
    afxPickerPath = path;
    ++afxPickerSerial;
}
void AionProcessor::cancelAfxChooser(bool userCancel) {
  {
    std::lock_guard guard(midiSettingsMutex);
    std::lock_guard picker(afxPickerMutex);
    // A pending import stage belongs to this authority even after the dialog
    // completed (and after the message thread destroyed it): an explicit cancel
    // must be able to retire it and publish the cancelled caption.
    const bool live = afxPickerOpen || !afxPickerPath.isEmpty() || afxChooser || afxChooserNeedsClose ||
                      afxImport.stage == AfxImportStage::choosing || afxImport.stage == AfxImportStage::queued ||
                      afxDecision.active;
    if (!live) {
        // Lifecycle cancellation (reload/editor close) must not revive an old
        // caption for the next document. An explicit cancel with nothing pending
        // leaves the last terminal caption as history.
        if (!userCancel) retireAfxImportFeedbackLocked();
        return;
    }
    retireAfxChooserLocked();
    closeAfxChooserLocked();
    if (userCancel) {
        // A pending chooser/decision becomes cancelled; an already terminal
        // caption belongs to a completed import and is not rewritten by this
        // gesture. A queued install may already be audible with an unread ready
        // receipt. Its exact terminal fact, rather than cancellation intent, owns
        // feedback.
        if (afxImport.stage == AfxImportStage::choosing || afxImport.stage == AfxImportStage::needsDecision)
            publishAfxImportLocked(AfxImportStage::cancelled, afxImport.generation,
                                   afxImport.request, "cancelled", afxImport.effect, afxImport.letter);
        retireAfxDecisionLocked();
    } else {
        retireAfxDecisionLocked();
        retireAfxImportFeedbackLocked();
    }
  }
    closeAfxChooser();
}
bool AionProcessor::cancelAfxDecisionScoped(const juce::var& request, juce::DynamicObject& result) {
    // D2.5: a decision-specific gesture names the exact serial, stable chooser
    // token and audio generation it was rendered with. This runs from the request
    // boundary BEFORE ordinary service, so a pending newer selection cannot be
    // consumed first. A matching decision is retired; a stale one is refused
    // without touching the picker, the registry, a restore or a newer decision.
    std::lock_guard guard(midiSettingsMutex);
    result.setProperty("ok", false);
    const auto fail = [&](const char* why) { result.setProperty("error", why); return false; };
    const auto decisionValue = request.getProperty("decision", {});
    const auto tokenValue = request.getProperty("token", {});
    const auto generationValue = request.getProperty("generation", {});
    if (!(decisionValue.isInt() || decisionValue.isInt64())) return fail("Expected a decision serial");
    if (!(tokenValue.isInt() || tokenValue.isInt64())) return fail("Expected a decision token");
    if (!(generationValue.isInt() || generationValue.isInt64())) return fail("Expected an audio generation");
    const auto serial = static_cast<juce::int64>(decisionValue);
    const auto token = static_cast<juce::int64>(tokenValue);
    const auto renderedGeneration = static_cast<juce::int64>(generationValue);
    if (!afxDecision.active || serial <= 0 || token <= 0 ||
        static_cast<std::uint64_t>(serial) != afxDecision.serial ||
        static_cast<std::uint64_t>(token) != afxDecision.token ||
        renderedGeneration != static_cast<juce::int64>(afxDecision.generation) ||
        afxDecision.generation != engine.generation() ||
        afxDecision.restoreEpoch != afxPickerRestoreEpoch ||
        afxDecision.token != afxChooserToken)
        return fail("The letter decision is no longer current");
    // Matching decision only. No picker/dialog, registry transaction, restore
    // state, committed effect or newer feedback is touched.
    const auto generationNow = engine.generation();
    retireAfxDecisionLocked();
    if (afxImport.stage == AfxImportStage::needsDecision)
        publishAfxImportLocked(AfxImportStage::cancelled, generationNow, 0, "cancelled");
    result.setProperty("ok", true);
    result.setProperty("cancelled", true);
    result.setProperty("decision", serial);
    return true;
}
unsigned AionProcessor::beginAfxChooserForTest(bool enabled) { return beginAfxChooser(enabled); }
void AionProcessor::completeAfxChooserForTest(unsigned token, const juce::String& path) {
    completeAfxChooser(token, juce::File(path));
}
bool AionProcessor::afxChooserOpenForTest() {
    std::lock_guard picker(afxPickerMutex);
    return afxPickerOpen;
}
bool AionProcessor::afxImportFile(const juce::String& path, char letter, bool enabled,
                                  aion::AfxImportOutcome& outcome, std::string* document) {
    outcome = {};
    outcome.status = aion::AfxEditStatus::invalid;
    if (path.isEmpty() || path.getNumBytesAsUTF8() > 4096) {
        outcome.detail = "invalid_path";
        return false;
    }
    juce::File file(path);
    if (!juce::File::isAbsolutePath(path)) file = juce::File::getCurrentWorkingDirectory().getChildFile(path);
    if (!file.existsAsFile()) {
        outcome.detail = "file_not_found";
        return false;
    }
    const juce::int64 size = file.getSize();
    if (size <= 0) {
        outcome.detail = "empty_document";
        return false;
    }
    if (size > static_cast<juce::int64>(aion::afx::defaultLimits.documentBytes)) {
        outcome.detail = "document_too_large";
        return false;
    }
    juce::MemoryBlock bytes;
    if (!file.loadFileAsData(bytes) || bytes.getSize() == 0) {
        outcome.detail = "file_read_failed";
        return false;
    }
    if (bytes.getSize() > aion::afx::defaultLimits.documentBytes) {
        outcome.detail = "document_too_large";
        return false;
    }
    const auto* data = static_cast<const char*>(bytes.getData());
    const auto count = static_cast<int>(bytes.getSize());
    if (!juce::CharPointer_UTF8::isValidString(data, count)) {
        outcome.detail = "invalid_utf8";
        return false;
    }
    const auto text = juce::String::fromUTF8(data, count);
    if (text.getNumBytesAsUTF8() > static_cast<int>(aion::afx::defaultLimits.documentBytes)) {
        outcome.detail = "document_too_large";
        return false;
    }
    // Exactly the same bounded owner call as the raw document action; the file
    // route adds no second parser and no side channel. The exact bytes are
    // retained for a letter decision before any admission is attempted.
    if (document) *document = text.toStdString();
    outcome = afxOwner.import(text.toStdString(), letter, enabled);
    return true;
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
        item->setProperty("color", afxText(spec->color));
        // One ordered descriptor list is the presentation authority. The UI reads
        // this array (never object key order) so a file name/label can never
        // become a JavaScript prototype key or an implicit control.
        juce::Array<juce::var> parameterList;
        auto* values = new juce::DynamicObject;
        auto* parameterMap = new juce::DynamicObject;
        std::array<juce::String, aion::afx::parameterCapacity> names{};
        for (unsigned p = 0; p < spec->parameterCount; ++p) {
            const auto& parameter = spec->parameters[p];
            const auto name = juce::String::fromUTF8(parameter.name.data(), static_cast<int>(aion::afx::textOf(parameter.name).size()));
            names[p] = name;
            values->setProperty(name, spec->tracks[0].values[p]);
            auto* detail = new juce::DynamicObject;
            detail->setProperty("name", name);
            detail->setProperty("label", afxText(parameter.label));
            detail->setProperty("min", parameter.minimum);
            detail->setProperty("max", parameter.maximum);
            detail->setProperty("default", parameter.defaultValue);
            detail->setProperty("step", parameter.step);
            detail->setProperty("fileLabel", parameter.fileLabel);
            detail->setProperty("fileStep", parameter.fileStep);
            parameterList.add(juce::var(detail));
            auto* stored = new juce::DynamicObject;
            stored->setProperty("label", afxText(parameter.label));
            stored->setProperty("min", parameter.minimum);
            stored->setProperty("max", parameter.maximum);
            stored->setProperty("default", parameter.defaultValue);
            stored->setProperty("step", parameter.step);
            stored->setProperty("fileLabel", parameter.fileLabel);
            stored->setProperty("fileStep", parameter.fileStep);
            parameterMap->setProperty(name, juce::var(stored));
        }
        // Per-track state: ordered values in the same descriptor order plus the
        // track's own enable flag. No file text is used as a key.
        juce::Array<juce::var> trackList;
        for (unsigned track = 0; track < aion::afx::trackCapacity; ++track) {
            auto* state = new juce::DynamicObject;
            auto* byName = new juce::DynamicObject;
            juce::Array<juce::var> ordered;
            for (unsigned p = 0; p < spec->parameterCount; ++p) {
                byName->setProperty(names[p], spec->tracks[track].values[p]);
                ordered.add(juce::var(static_cast<double>(spec->tracks[track].values[p])));
            }
            state->setProperty("values", juce::var(byName));
            state->setProperty("ordered", juce::var(ordered));
            state->setProperty("enabled", spec->tracks[track].enabled);
            trackList.add(juce::var(state));
        }
        item->setProperty("values", juce::var(values));
        item->setProperty("enabled", spec->tracks[0].enabled);
        item->setProperty("parameterList", juce::var(parameterList));
        item->setProperty("parameters", juce::var(parameterMap));
        item->setProperty("tracks", juce::var(trackList));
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
    object.setProperty("afxLastValueRequest", static_cast<juce::int64>(afxOwner.lastValueRequest()));
    object.setProperty("afxLastValueFrame", static_cast<juce::int64>(afxOwner.lastValueAppliedFrame()));
    object.setProperty("afxRestorePending", afxRestorePending);
    object.setProperty("afxRestoreFailed", afxRestoreFailed);
    object.setProperty("afxLastStatus", juce::String(afxInstallStatusText(afxOwner.lastAudioStatus())));
    object.setProperty("afxLastRequest", static_cast<juce::int64>(afxOwner.lastInstallRequest()));
    object.setProperty("afxLastFailure", juce::String::fromUTF8(afxOwner.lastFailure().data(), static_cast<int>(afxOwner.lastFailure().size())));
    object.setProperty("afxPickerMessage", afxPickerMessage);
    // D2.3 sequence-owned import feedback. The presenter renders these bounded
    // fields with textContent; `serial` changes exactly when a native stage does,
    // and ready/refused always name the import's own request and generation.
    object.setProperty("afxImportSerial", static_cast<juce::int64>(afxImport.serial));
    object.setProperty("afxImportStage", juce::String(afxImportStageText(afxImport.stage)));
    object.setProperty("afxImportGeneration", static_cast<juce::int64>(afxImport.generation));
    object.setProperty("afxImportRequest", static_cast<juce::int64>(afxImport.request));
    object.setProperty("afxImportReason", afxImport.reason);
    object.setProperty("afxImportEffect", afxImport.effect);
    object.setProperty("afxImportLetter", afxImport.letter ? juce::String::charToString(afxImport.letter) : juce::String());
    // D2.4 pending chain-letter decision. The exact validated document is never
    // published: the GUI receives only bounded identity/availability text and the
    // serial that fences its explicit confirmation against a refreshed decision.
    object.setProperty("afxDecisionSerial", static_cast<juce::int64>(afxDecision.serial));
    object.setProperty("afxDecisionToken", static_cast<juce::int64>(afxDecision.token));
    object.setProperty("afxDecisionActive", afxDecision.active);
    object.setProperty("afxDecisionGeneration", static_cast<juce::int64>(afxDecision.generation));
    object.setProperty("afxDecisionEffect", juce::String::fromUTF8(afxDecision.effect.c_str()));
    object.setProperty("afxDecisionRequested",
                       afxDecision.requested ? juce::String::charToString(afxDecision.requested) : juce::String());
    object.setProperty("afxDecisionSuggested",
                       afxDecision.suggested ? juce::String::charToString(afxDecision.suggested) : juce::String());
    object.setProperty("afxDecisionLetters", juce::String::fromUTF8(afxDecision.letters.c_str()));
    object.setProperty("afxDecisionReason", afxDecision.reason);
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
        // The request boundary already retired the picker as an explicit user
        // cancellation (and published that stage); cancel the owned transactions
        // without overwriting a completed import's terminal caption.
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
        if (outcome.requestedLetter) result.setProperty("requestedLetter", juce::String::charToString(outcome.requestedLetter));
        if (outcome.suggestedLetter) result.setProperty("suggestedLetter", juce::String::charToString(outcome.suggestedLetter));
        if (outcome.request) result.setProperty("requestId", static_cast<juce::int64>(outcome.request));
        if (outcome.status == aion::AfxEditStatus::queued || outcome.status == aion::AfxEditStatus::noChange) return true;
        result.setProperty("error", juce::String::fromUTF8(outcome.detail.c_str()));
        return false;
    };
    char letter = 0;
    if (object->hasProperty("letter")) {
        const auto requested = request.getProperty("letter", {}).toString();
        if (requested.length() != 1) return fail("Expected a single chain letter");
        const auto code = requested[0];
        if (!((code >= 'A' && code <= 'Z') || (code >= 'a' && code <= 'z')))
            return fail("Expected a single ASCII chain letter");
        letter = static_cast<char>(code);
        if (letter >= 'a' && letter <= 'z') letter = static_cast<char>(letter - 'a' + 'A');
        if (letter < 'A' || letter > 'Z') return fail("Expected a single chain letter");
    }
    if (action == "confirmLetter") {
        // D2.4 explicit confirmation of one pending single-effect decision. All
        // validation, revalidation and submission happen under one lock: no
        // other import can take the letter between the check and admission, and
        // the committed registry is not touched before the audio receipt.
        if (!object->hasProperty("letter") || letter == 0) return fail("Expected a free chain letter");
        const auto decisionValue = request.getProperty("decision", {});
        if (!(decisionValue.isInt() || decisionValue.isInt64())) return fail("Expected a decision serial");
        const auto decisionSerial = static_cast<juce::int64>(decisionValue);
        if (!afxDecision.active || decisionSerial <= 0 ||
            static_cast<std::uint64_t>(decisionSerial) != afxDecision.serial)
            return fail("The letter decision is no longer current");
        // The GUI sends the stable chooser token it rendered. Keep the token
        // optional for existing callers, but when present it must match: a
        // gesture for an older decision can never confirm a newer one.
        if (object->hasProperty("token")) {
            const auto tokenValue = request.getProperty("token", {});
            if (!(tokenValue.isInt() || tokenValue.isInt64()))
                return fail("Expected a decision token");
            const auto token = static_cast<juce::int64>(tokenValue);
            if (token <= 0 || static_cast<std::uint64_t>(token) != afxDecision.token)
                return fail("The letter decision is no longer current");
        }
        if (afxDecision.generation != engine.generation() ||
            afxDecision.restoreEpoch != afxPickerRestoreEpoch ||
            afxDecision.token != afxChooserToken) {
            retireAfxDecisionLocked();
            if (afxImport.stage == AfxImportStage::needsDecision) retireAfxImportFeedbackLocked();
            return fail("The letter decision is no longer current");
        }
        if (afxOwner.pending() || afxOwner.pendingValues()) {
            // Ownership belongs to another transaction: keep the decision but
            // report that confirmation must be retried, not refuse the import.
            afxDecision.reason = "busy";
            publishAfxDecisionStageLocked("busy");
            result.setProperty("afxStatus", "busy");
            result.setProperty("error", "transaction_pending");
            return false;
        }
        if (afxOwner.find(afxDecision.effect) != nullptr) {
            const auto effect = juce::String::fromUTF8(afxDecision.effect.c_str());
            retireAfxDecisionLocked();
            publishAfxImportLocked(AfxImportStage::refused, engine.generation(), 0, "identity_exists", effect);
            return fail("That effect identity already exists; import it again to replace it");
        }
        auto available = afxOwner.availableLetters();
        if (available.find(letter) == std::string::npos) {
            // Refresh the availability projection atomically. The previous serial
            // is fenced so the GUI's stale selection cannot be reconfirmed.
            if (available.empty()) {
                const auto effect = juce::String::fromUTF8(afxDecision.effect.c_str());
                retireAfxDecisionLocked();
                publishAfxImportLocked(AfxImportStage::refused, engine.generation(), 0, "no_free_letter", effect);
                return fail("No free chain letter is available");
            }
            afxDecision.letters = std::move(available);
            afxDecision.suggested = afxDecision.letters.front();
            afxDecision.reason = "letter_unavailable";
            if (++afxDecision.serial == 0) afxDecision.serial = 1;
            publishAfxDecisionStageLocked("letter_unavailable");
            return fail("That chain letter is no longer available");
        }
        if (afxOwner.count() >= aion::afx::effectCapacity) {
            const auto effect = juce::String::fromUTF8(afxDecision.effect.c_str());
            retireAfxDecisionLocked();
            publishAfxImportLocked(AfxImportStage::refused, engine.generation(), 0, "capacity", effect);
            return fail("The effect registry is full");
        }
        const auto outcome = afxOwner.import(afxDecision.document, letter, afxDecision.enabled);
        if (outcome.status == aion::AfxEditStatus::queued) {
            const auto effect = juce::String::fromUTF8(outcome.effectId.c_str());
            const auto requestId = outcome.request;
            retireAfxDecisionLocked();
            publishAfxImportLocked(AfxImportStage::queued, engine.generation(), requestId, "queued", effect, letter);
            result.setProperty("afxStatus", "queued");
            result.setProperty("effectId", effect);
            result.setProperty("letter", juce::String::charToString(letter));
            result.setProperty("requestId", static_cast<juce::int64>(requestId));
            return true;
        }
        if (outcome.status == aion::AfxEditStatus::busy) {
            afxDecision.reason = "busy";
            publishAfxDecisionStageLocked("busy");
            result.setProperty("afxStatus", "busy");
            result.setProperty("error", juce::String::fromUTF8(outcome.detail.c_str()));
            return false;
        }
        if (outcome.status == aion::AfxEditStatus::needsDecision) {
            refreshAfxDecisionLettersLocked();
            afxDecision.reason = "letter_in_use";
            publishAfxDecisionStageLocked("letter_in_use");
            result.setProperty("error", juce::String::fromUTF8(outcome.detail.c_str()));
            return false;
        }
        const auto effect = juce::String::fromUTF8(outcome.effectId.c_str());
        const auto detail = juce::String::fromUTF8(outcome.detail.c_str());
        retireAfxDecisionLocked();
        publishAfxImportLocked(AfxImportStage::refused, engine.generation(), 0, detail, effect);
        result.setProperty("afxStatus", juce::String(aion::toString(outcome.status).data(),
                                                    static_cast<int>(aion::toString(outcome.status).size())));
        result.setProperty("error", detail);
        return false;
    }
    if (action == "import") {
        const auto document = request.getProperty("document", {});
        if (!document.isString()) return fail("Expected .afx document text");
        const auto text = document.toString();
        if (text.getNumBytesAsUTF8() > static_cast<int>(aion::afx::defaultLimits.documentBytes))
            return fail(".afx document exceeds the byte limit");
        // The raw API keeps its historical default: an import is enabled unless
        // the caller asks otherwise. The generated GUI explicitly requests the
        // original disabled default instead of changing this legacy behaviour.
        bool enabled = true;
        if (object->hasProperty("enabled")) {
            const auto value = request.getProperty("enabled", {});
            if (!value.isBool()) return fail("Expected a boolean enabled flag");
            enabled = static_cast<bool>(value);
        }
        return report(afxOwner.import(text.toStdString(), letter, enabled));
    }
    if (action == "importFile") {
        // Path route for the CLI and the picker. The document itself never travels
        // through the bounded RPC envelope, and the native read enforces the same
        // document byte limit, UTF-8 and nonempty rules as the raw action.
        const auto path = request.getProperty("path", {});
        if (!path.isString()) return fail("Expected a .afx file path");
        bool enabled = true;
        if (object->hasProperty("enabled")) {
            const auto value = request.getProperty("enabled", {});
            if (!value.isBool()) return fail("Expected a boolean enabled flag");
            enabled = static_cast<bool>(value);
        }
        aion::AfxImportOutcome outcome;
        if (!afxImportFile(path.toString(), letter, enabled, outcome)) {
            result.setProperty("afxStatus", "invalid");
            result.setProperty("error", juce::String::fromUTF8(outcome.detail.c_str()));
            return false;
        }
        return report(outcome);
    }
    if (action == "choose") {
        // Native ASCII-style chooser. Only the path crosses back to the message
        // service; no file text, parsing or allocation happens on audio.
        bool enabled = false; // Original imported effects start disabled/off.
        if (object->hasProperty("enabled")) {
            const auto value = request.getProperty("enabled", {});
            if (!value.isBool()) return fail("Expected a boolean enabled flag");
            enabled = static_cast<bool>(value);
        }
        const auto token = beginAfxChooser(enabled);
        if (!token) return fail("A .afx chooser is already open");
        try {
            launchAfxChooser(token);
        } catch (...) {
            cancelAfxChooser(); // Never leave a half-owned open intent.
            return fail("Could not open the .afx file chooser");
        }
        result.setProperty("picker", true);
        return true;
    }
    if (action == "set") {
        const auto id = request.getProperty("id", {});
        if (!id.isString()) return fail("Expected an effect identity");
        const auto* spec = afxOwner.find(id.toString().toStdString());
        if (!spec) return fail("Unknown effect identity");
        // Optional exact loop target. Absent keeps the documented legacy
        // all-track value; a present target must be a real track index and can
        // never be interpreted as another effect or another loop.
        unsigned track = aion::afx::allTracks;
        if (object->hasProperty("track")) {
            const auto value = request.getProperty("track", {});
            if (!value.isInt()) return fail("Expected an integral loop track");
            const int target = static_cast<int>(value);
            if (target < 0 || target >= static_cast<int>(aion::afx::trackCapacity))
                return fail("Loop track outside 0..19");
            track = static_cast<unsigned>(target);
        }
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
        // Absent enable flag keeps this target's own state, not another track's.
        const auto& target = track == aion::afx::allTracks ? spec->tracks[0] : spec->tracks[track];
        bool enabled = target.enabled;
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
        const auto outcome = afxOwner.scheduleValues(id.toString().toStdString(), next, enabled, frame, track);
        result.setProperty("afxStatus", juce::String(aion::toString(outcome.status).data(),
                                                     static_cast<int>(aion::toString(outcome.status).size())));
        result.setProperty("frame", static_cast<juce::int64>(outcome.frame));
        if (track != aion::afx::allTracks) result.setProperty("track", static_cast<int>(track));
        if (outcome.request) result.setProperty("requestId", static_cast<juce::int64>(outcome.request));
        if (outcome.status == aion::AfxEditStatus::queued) return true;
        result.setProperty("error", juce::String::fromUTF8(outcome.detail.c_str()));
        return false;
    }
    return fail("Unknown afx action");
}
void AionProcessor::saveAfx(juce::ValueTree& state) const {
    juce::ValueTree bank("AfxRegistry");
    // Version 2: per-track values plus validated presentation data. Version 1
    // sessions (one global value) remain readable and are seeded onto every
    // track on load; they are never rewritten as if they had been per-track.
    bank.setProperty("version", 2, nullptr);
    for (unsigned i = 0; i < afxOwner.count(); ++i) {
        const auto* spec = afxOwner.at(i);
        if (!spec) break;
        juce::ValueTree effect("Effect");
        effect.setProperty("id", afxText(spec->id), nullptr);
        effect.setProperty("name", afxText(spec->displayName), nullptr);
        effect.setProperty("color", afxText(spec->color), nullptr);
        effect.setProperty("letter", juce::String::charToString(spec->letter), nullptr);
        effect.setProperty("backend", afxBackendText(spec->backend), nullptr);
        effect.setProperty("processor", afxProcessorText(spec->backend), nullptr);
        effect.setProperty("version", static_cast<int>(spec->version), nullptr);
        effect.setProperty("instance", static_cast<juce::int64>(spec->instance), nullptr);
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
            stored.setProperty("fromFile", parameter.fileLabel ? 1 : 0, nullptr);
            stored.setProperty("stepFromFile", parameter.fileStep ? 1 : 0, nullptr);
            effect.appendChild(stored, nullptr);
        }
        juce::ValueTree tracks("Tracks");
        for (unsigned track = 0; track < aion::afx::trackCapacity; ++track) {
            juce::ValueTree node("Track");
            node.setProperty("index", static_cast<int>(track), nullptr);
            node.setProperty("enabled", spec->tracks[track].enabled ? 1 : 0, nullptr);
            for (unsigned p = 0; p < spec->parameterCount; ++p) {
                juce::ValueTree value("Value");
                value.setProperty("name", juce::String::fromUTF8(
                    spec->parameters[p].name.data(),
                    static_cast<int>(aion::afx::textOf(spec->parameters[p].name).size())), nullptr);
                value.setProperty("value", afxNumber(spec->tracks[track].values[p]), nullptr);
                node.appendChild(value, nullptr);
            }
            tracks.appendChild(node, nullptr);
        }
        effect.appendChild(tracks, nullptr);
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
    if (!afxExactProperties(stored, {"version"})) return false;
    const auto versionText = stored.getProperty("version").toString();
    // Version 1 is the D1 session-wide form: its one accepted value seeds every
    // track. Version 2 stores each track's accepted value and enable state.
    if (versionText != "1" && versionText != "2") return false;
    const bool perTrack = versionText == "2";
    if (stored.getNumChildren() > static_cast<int>(aion::afx::effectCapacity)) return false;
    for (const auto& child : stored) {
        if (restored.count >= aion::afx::effectCapacity) return false;
        if (!child.hasType("Effect")) return false;
        if (perTrack) {
            if (!afxExactProperties(child, {"id", "name", "color", "letter", "backend", "processor", "version", "instance"}))
                return false;
        } else if (!afxExactProperties(child, {"id", "name", "letter", "backend", "processor", "version", "instance", "enabled"})) {
            return false;
        }
        aion::afx::EffectSpec spec;
        const auto id = child.getProperty("id").toString();
        const auto name = child.getProperty("name").toString();
        if (id.isEmpty() || id.getNumBytesAsUTF8() > static_cast<int>(aion::afx::nameBytes)) return false;
        if (name.getNumBytesAsUTF8() > static_cast<int>(aion::afx::nameBytes)) return false;
        if (perTrack) {
            const auto color = child.getProperty("color").toString();
            if (color.getNumBytesAsUTF8() > static_cast<int>(aion::afx::labelBytes)) return false;
            aion::afx::assignText(spec.color, color.toStdString());
        }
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
        aion::afx::assignText(spec.id, id.toStdString());
        aion::afx::assignText(spec.displayName, name.toStdString());
        spec.letter = code;
        spec.backend = backend;
        spec.version = static_cast<std::uint32_t>(version);
        spec.instance = static_cast<std::uint32_t>(instance);
        spec.parameterCount = static_cast<std::uint8_t>(aion::afx::backendParameterCount(backend));
        if (perTrack) {
            if (child.getNumChildren() != static_cast<int>(spec.parameterCount) + 1) return false;
            for (unsigned p = 0; p < spec.parameterCount; ++p)
                if (!afxReadParameter(child.getChild(static_cast<int>(p)), backend, p, spec.parameters[p], nullptr, false))
                    return false;
            const auto tracks = child.getChild(static_cast<int>(spec.parameterCount));
            if (!tracks.hasType("Tracks") || tracks.getNumProperties() != 0) return false;
            if (tracks.getNumChildren() != static_cast<int>(aion::afx::trackCapacity)) return false;
            for (unsigned track = 0; track < aion::afx::trackCapacity; ++track) {
                const auto node = tracks.getChild(static_cast<int>(track));
                if (!node.hasType("Track") || !afxExactProperties(node, {"index", "enabled"})) return false;
                long index = -1;
                if (!afxPropertyInteger(node, "index", index) || index != static_cast<long>(track)) return false;
                const auto enabledText = node.getProperty("enabled").toString();
                if (enabledText != "0" && enabledText != "1") return false;
                spec.tracks[track].enabled = enabledText == "1";
                if (node.getNumChildren() != static_cast<int>(spec.parameterCount)) return false;
                for (unsigned p = 0; p < spec.parameterCount; ++p) {
                    const auto value = node.getChild(static_cast<int>(p));
                    if (!value.hasType("Value") || !afxExactProperties(value, {"name", "value"})) return false;
                    const auto valueName = value.getProperty("name").toString();
                    if (valueName.toStdString() != std::string(aion::afx::textOf(spec.parameters[p].name))) return false;
                    double number = 0;
                    if (!afxPropertyNumber(value, "value", number)) return false;
                    spec.tracks[track].values[p] = static_cast<float>(number);
                }
            }
        } else {
            const auto enabledText = child.getProperty("enabled").toString();
            if (enabledText != "0" && enabledText != "1") return false;
            if (child.getNumChildren() != static_cast<int>(spec.parameterCount)) return false;
            std::array<float, aion::afx::parameterCapacity> values{};
            for (unsigned p = 0; p < spec.parameterCount; ++p)
                if (!afxReadParameter(child.getChild(static_cast<int>(p)), backend, p, spec.parameters[p], &values[p], true))
                    return false;
            const bool enabled = enabledText == "1";
            for (auto& track : spec.tracks) {
                track.values = values;
                track.enabled = enabled;
            }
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
