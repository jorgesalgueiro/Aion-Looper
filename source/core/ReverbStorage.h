// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "PlateReverb.h"
#include "Reverb.h"
#include "LoopTrackMask.h"
#include <optional>

namespace aion {
// Internal convolution ownership layer, following Aion's DelayStorage pattern.
// Audio owner: request/cancel/poll/controls/process. Sole worker: serviceWorker.
// Construction, destruction, prepareStopped/releaseStopped require BOTH owners
// quiescent. LoopBank binds this owner to the per-track B chain seam; product
// GUI/CLI/state/MIDI and the Machine engine remain unconnected.
// FFT credits: HiFi-LoFi AudioFFT / Takuya Ooura, retained in CREDITS.md.
class ReverbStorage {
public:
    static constexpr unsigned trackCount = 20, capacity = 40;
    static_assert(trackCount==loopTrackMaskCount);
    static constexpr std::size_t defaultBudget = 256u * 1024u * 1024u;
    struct View {
        bool active = false, pending = false, failed = false, transitioning = false;
        std::uint64_t installation = 0; // per-track adoption counter shared by bank/single installs
        std::uint32_t seed = 0;
    };
    using Bank = std::array<ReverbSettings, trackCount>;
    struct Completion { std::uint32_t installed = 0, failed = 0; bool bankInstalled = false, bankFailed = false; };
    explicit ReverbStorage(std::size_t byteBudget = defaultBudget);
    ReverbStorage(const ReverbStorage&) = delete;
    ReverbStorage& operator=(const ReverbStorage&) = delete;
    bool prepareStopped(double sampleRate) noexcept;
    void releaseStopped() noexcept;
    // Includes temporary stereo IR and full new stereo graph. A reservation is
    // held through retirement/reclamation, not released at audio cancellation.
    static std::size_t reservationBytes(double sampleRate, const ReverbSettings&) noexcept;
    bool request(unsigned track, const ReverbSettings&, std::uint32_t seed) noexcept;
    // All-or-nothing selected set (default: legacy full bank). Disabled members
    // publish no slot and fade old -> dry at commit. Nonmember ordinary work is
    // independent; cancellation of a member invalidates the whole selected set.
    bool requestBank(const Bank&,LoopTrackMask tracks=allLoopTracks) noexcept;
 bool readyForTrack(unsigned track) const noexcept;
    bool canRequestBank(const Bank&,LoopTrackMask tracks=allLoopTracks) const noexcept;
    enum class BankStatus { none, pending, ready, failed };
    BankStatus bankStatus() const noexcept;
    bool prepareBankCommit() noexcept;
    void commitBank() noexcept; // Same audio owner, immediately after successful prepare.
    void cancelBank() noexcept;
    void cancel(unsigned track) noexcept;
    void clear(unsigned track) noexcept;
    void clearAll() noexcept;
    void reset(unsigned track) noexcept; // retain current graph, discard all history/pending work
    Completion poll(bool deferBank = false) noexcept;
    // Continuous controls 0/1/4/5 only; shape controls 2/3 need a new request.
    // Per-control revision fences replay only edits accepted AFTER a request.
    bool setControl(unsigned track, unsigned control, double value) noexcept;
    bool setEnabled(unsigned track, bool enabled) noexcept;
    // Complete accepted live settings for the current graph. Requires an active
    // owner and rejects a shape change atomically; both pinned transition owners
    // receive the live values while each retains its own prepared shape.
    bool set(unsigned track, const ReverbSettings&) noexcept;
    bool process(unsigned track, std::span<const float> left, std::span<const float> right,
                 std::span<float> outLeft, std::span<float> outRight) noexcept;
    bool tick(unsigned track, float left, float right, float& outLeft, float& outRight) noexcept;
    bool hasOwner(unsigned track) const noexcept { return track < trackCount && (active[track] || previous[track]); }
    View view(unsigned track) const noexcept;
    const Reverb* graph(unsigned track) const noexcept; // audio-only borrow, never mutate/retain across lifecycle calls
    const PlateReverb* plateGraph(unsigned track) const noexcept; // machine-engine borrow
    std::size_t reservedBytes() const noexcept; // audio-only conservative reservation, not RSS
    void serviceWorker() noexcept;
private:
    enum class Phase : unsigned { free, queued, preparing, ready, failed, active, retired };
    static_assert(std::atomic<Phase>::is_always_lock_free);
    static_assert(std::atomic<bool>::is_always_lock_free);
    static constexpr std::array<unsigned, 4> liveControls{0, 1, 4, 5};
    struct Intent {
        std::array<std::uint64_t, 5> revisions{};
        std::array<double, 4> values{};
        std::array<double, 6> plateValues{};
        std::array<std::uint64_t, 6> plateRevisions{};
        bool enabled = false;
    };
    struct Slot {
        std::atomic<Phase> phase{Phase::free};
        std::atomic<bool> cancelled{false};
        unsigned track = 0;
        std::size_t bytes = 0;
        std::uint32_t seed = 0;
        std::uint64_t request = 0;
        ReverbSettings settings{};
        std::array<std::uint64_t, 5> revisions{};
        std::array<std::uint64_t, 6> plateRevisions{};
        bool bankMember = false; // immutable from queued publication through retirement
        std::optional<Reverb> graph; // worker constructs/retires, audio exclusively owns ready/active
        std::optional<PlateReverb> plate; // machine-engine graph
    };
    std::unique_ptr<std::array<Slot, capacity>> slots;
    std::array<Slot*, trackCount> active{}, pending{}, previous{};
    std::array<Slot*, trackCount> bankSlots{};
    bool bankActive = false, bankPrepared = false;
    LoopTrackMask bankTracks=0;
    bool collectBankSlots(const Bank&,LoopTrackMask,std::array<Slot*, trackCount>&) const noexcept;
    void pollBank(Completion&) noexcept;
    std::array<unsigned, trackCount> remaining{};
    std::array<bool, trackCount> failed{};
    std::array<std::uint64_t, trackCount> installations{};
    std::array<Intent, trackCount> intents{};
    std::array<std::array<float, 128>, 4> scratch{};
    const std::size_t budget;
    double rate = 0;
    unsigned cursor = 0, fadeFrames = 0;
    std::uint64_t serial = 0;
};
}
