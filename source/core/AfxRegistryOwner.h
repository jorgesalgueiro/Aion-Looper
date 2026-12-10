// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// AFX D1 message-thread registry owner.
//
// The owner is the sole producer and consumer of the file-defined effect
// registry transaction: it parses/plans/resolves off the audio thread, submits a
// fixed snapshot through the Engine's bounded queue, and commits only after the
// audio acknowledgement names the exact generation, request and revision it
// submitted. A cancelled/failed/stale receipt rolls the whole intent back to the
// last audible registry; there is never a partial publication.
//
// D1 deliberately has no unregister command: a chain letter, once assigned, is
// stable routing for the lifetime of the session. Reloading a different state
// (which restores the registry and the chains together) is how a session drops
// an effect. That keeps saved chains from ever pointing at a released letter.
#include "core/AfxBackend.h"
#include "core/Engine.h"
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace aion {
enum class AfxEditStatus : std::uint8_t {queued, needsDecision, unsupported, invalid, busy, noChange};
std::string_view toString(AfxEditStatus) noexcept;

struct AfxImportOutcome {
    AfxEditStatus status = AfxEditStatus::invalid;
    std::string detail;       // stable machine-readable reason (never HTML)
    std::string effectId;     // identity the document would create/replace
    char requestedLetter = 0; // file code that was occupied (needsDecision only)
    char suggestedLetter = 0; // free letter offered when the choice is interactive
    std::uint32_t request = 0;
};

// One scheduled control edit submission. `frame` is the absolute engine sample
// the caller derived from the audio-published anchor (see AFX_IMPORT.md); the
// value is not published in `committed` before its audio receipt.
struct AfxValueOutcome {
    AfxEditStatus status = AfxEditStatus::invalid;
    std::string detail;
    std::uint32_t request = 0;
    std::uint64_t frame = 0;
};

class AfxRegistryOwner {
public:
    explicit AfxRegistryOwner(Engine& backend) noexcept : engine(backend) {}
    ~AfxRegistryOwner() { engine.cancelAfxInstall(); engine.cancelAfxValueEdits(); }
    AfxRegistryOwner(const AfxRegistryOwner&) = delete;
    AfxRegistryOwner& operator=(const AfxRegistryOwner&) = delete;

    // One `.afx` document. `letter` 0 uses the file's letter when free and asks
    // the caller otherwise; an explicit letter resolves a single-effect conflict.
    AfxImportOutcome import(std::string_view document, char letter = 0, bool enabled = true);
    // Value/toggle edit of a committed effect. Identity, letter and schema stay.
    AfxImportOutcome setValues(std::string_view id,
                               const std::array<float, afx::parameterCapacity>& values,
                               bool enabled);
    // D1.1/D2: schedule one control edit at an absolute engine sample frame.
    // `track` 0..19 targets exactly that loop; `afx::allTracks` is the documented
    // legacy unscoped edit that writes every track's state. The owner stays busy
    // until the exact audio receipt; `committed` values do not change before it.
    // `frame` comes from the caller's audio-published anchor.
    AfxValueOutcome scheduleValues(std::string_view id,
                                   const std::array<float, afx::parameterCapacity>& values,
                                   bool enabled, std::uint64_t frame,
                                   unsigned track = afx::allTracks);
    // Retire every not-yet-serviced edit while keeping ownership of one whose
    // receipt may still arrive ready (an already audible edit still commits).
    void cancelValues() noexcept;
    bool pendingValues() const noexcept { return hasPendingValue; }
    std::uint64_t valueRevision() const noexcept { return committedValueRevision; }
    AfxValueStatus lastValueAudioStatus() const noexcept { return lastValueStatus; }
    const std::string& lastValueFailure() const noexcept { return lastValueFailureReason; }
    // Host restore: replace the whole committed set with validated prepared specs
    // and publish it as one transaction (or reject it before touching anything).
    AfxImportOutcome replaceAll(const std::array<afx::EffectSpec, afx::effectCapacity>&, std::uint8_t count);
    // D2b31-1: adopt a registry installed by the one project audio boundary.
    // Non-submitting; exact audio revision/letter mask are supplied by the
    // accepted ProjectOpenResult. No heap work and no new transaction.
    void adoptCommitted(const std::array<afx::EffectSpec, afx::effectCapacity>&, std::uint8_t count,
                        std::uint64_t revision, std::uint32_t letterMask) noexcept;

    // Sole consumer. Message thread only; never blocks and never waits for audio.
    void service() noexcept;
    void cancel() noexcept;
    bool pending() const noexcept { return pendingRequest != 0; }

    std::uint8_t count() const noexcept { return committedCount; }
    const afx::EffectSpec* at(unsigned index) const noexcept {
        return index < committedCount ? &committed[index] : nullptr;
    }
    const afx::EffectSpec* find(std::string_view id) const noexcept;
    std::uint32_t letterMask() const noexcept;
    // D2.4 availability projection for an interactive single-effect letter
    // choice: A-Z minus the built-in chain alphabet and every committed custom
    // letter. This mirrors the planner's conflict rule; it is NOT a resolver.
    // `import(document, explicitLetter, ...)` remains the sole authority and is
    // re-run (with the current registry) when the user confirms a choice.
    std::string availableLetters() const;
    std::uint64_t revision() const noexcept { return committedRevision; }
    AfxInstallStatus lastAudioStatus() const noexcept { return lastStatus; }
    // Exact terminal evidence for the latest completed install/value transaction.
    // A presenter reports a request as applied only when its own request id
    // matches and the status is ready; a later request never borrows an older
    // result and an older receipt never confirms a newer one.
    std::uint32_t lastInstallRequest() const noexcept { return lastInstallRequestId; }
    std::uint32_t lastValueRequest() const noexcept { return lastValueRequestId; }
    std::uint64_t lastValueAppliedFrame() const noexcept { return lastValueFrame; }
    std::string_view lastFailure() const noexcept { return std::string_view(lastFailureReason.data()); }

private:
    using Registry = std::array<afx::EffectSpec, afx::effectCapacity>;
    AfxImportOutcome admit(const afx::Definition&, char letter, bool enabled);
    bool submit() noexcept;
    bool differs() const noexcept;
    static int indexOf(const Registry&, std::uint8_t count, std::string_view id) noexcept;
    static bool sameRegistry(const Registry&, std::uint8_t, const Registry&, std::uint8_t) noexcept;

    Engine& engine;
    Registry committed{};
    std::uint8_t committedCount = 0;
    std::uint64_t committedRevision = 0;
    Registry intent{};
    std::uint8_t intentCount = 0;
    std::uint32_t pendingRequest = 0, pendingGeneration = 0;
    bool pendingCancellation = false;
    std::uint64_t pendingRevision = 0;
    std::uint32_t nextRequest = 1, nextRevision = 1;
    AfxInstallStatus lastStatus = AfxInstallStatus::failed;
    std::uint32_t lastInstallRequestId = 0, lastValueRequestId = 0;
    std::uint64_t lastValueFrame = 0;
    // One outstanding scheduled edit. The id is copied so a later registry
    // replacement cannot redirect the commit; imports/restores are busy until
    // this receipt arrives.
    struct PendingValue {
        std::array<char, afx::nameBytes + 1> id{};
        std::array<float, afx::parameterCapacity> values{};
        bool enabled = true;
        unsigned track = afx::allTracks;
        std::uint32_t request = 0, generation = 0, instance = 0;
        std::uint64_t transaction = 0, frame = 0;
    } pendingValue{};
    bool hasPendingValue = false;
    std::uint64_t nextValueTransaction = 1, committedValueRevision = 0;
    AfxValueStatus lastValueStatus = AfxValueStatus::ready;
    std::string lastValueFailureReason{"idle"};
    // Fixed-size terminal reason: adoptCommitted runs after the audio commit and
    // must never allocate. 63 bytes cover every current stable reason token.
    std::array<char, 64> lastFailureReason{"idle"};
    void setFailureReason(std::string_view) noexcept;
    void commitValue(const AfxValueResult&) noexcept;
};
}
