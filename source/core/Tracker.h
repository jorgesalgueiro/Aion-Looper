#pragma once
// Native tracker: one row per musical bar, loop-target columns only.
// The message owner edits a bounded song; the audio owner walks it with the
// native sample clock and applies loop commands at the exact row sample.
// Drone and sampler columns of the original .trk schema are deliberately not
// represented here; their follow-on work needs the accepted sampler base.
#include "core/DroneBank.h" // DroneTripleBuffer (wait-free snapshot handoff)
#include "core/LoopBank.h"
#include "core/SpscQueue.h"
#include "core/SyncClock.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>
namespace aion {
inline constexpr unsigned trackerLoopColumns = LoopBank::trackCount; // Stable loop columns 0..19.
inline constexpr unsigned trackerMaxPatterns = 64;
inline constexpr unsigned trackerMaxRows = 512;
inline constexpr unsigned trackerMaxPlaylist = 512;
inline constexpr std::size_t trackerCellCapacity =
    static_cast<std::size_t>(trackerMaxPatterns) * trackerMaxRows * trackerLoopColumns;

enum class TrackerCommand : std::uint8_t { none = 0, on, off, mut, unm, lop };

inline const char* trackerCommandName(TrackerCommand command) noexcept {
    switch (command) {
        case TrackerCommand::on: return "ON";
        case TrackerCommand::off: return "OFF";
        case TrackerCommand::mut: return "MUT";
        case TrackerCommand::unm: return "UNM";
        case TrackerCommand::lop: return "LOP";
        default: return "---";
    }
}
inline bool parseTrackerCommand(const char* text, TrackerCommand& out) noexcept {
    if (text == nullptr) return false;
    if (!std::strcmp(text, "---")) { out = TrackerCommand::none; return true; }
    if (!std::strcmp(text, "ON")) { out = TrackerCommand::on; return true; }
    if (!std::strcmp(text, "OFF")) { out = TrackerCommand::off; return true; }
    if (!std::strcmp(text, "MUT")) { out = TrackerCommand::mut; return true; }
    if (!std::strcmp(text, "UNM")) { out = TrackerCommand::unm; return true; }
    if (!std::strcmp(text, "LOP")) { out = TrackerCommand::lop; return true; }
    return false;
}
// Compact one-character cell encoding used by native state and bridge payloads.
inline char trackerCommandCode(TrackerCommand command) noexcept {
    switch (command) {
        case TrackerCommand::on: return 'N';
        case TrackerCommand::off: return 'F';
        case TrackerCommand::mut: return 'M';
        case TrackerCommand::unm: return 'U';
        case TrackerCommand::lop: return 'L';
        default: return '.';
    }
}
inline bool parseTrackerCommandCode(char code, TrackerCommand& out) noexcept {
    switch (code) {
        case '.': out = TrackerCommand::none; return true;
        case 'N': out = TrackerCommand::on; return true;
        case 'F': out = TrackerCommand::off; return true;
        case 'M': out = TrackerCommand::mut; return true;
        case 'U': out = TrackerCommand::unm; return true;
        case 'L': out = TrackerCommand::lop; return true;
        default: return false;
    }
}
struct TrackerPattern {
    std::uint16_t rows = 16;
    // rows * trackerLoopColumns, row-major. Empty means a fresh all-empty grid.
    std::vector<std::uint8_t> cells;
    void resize(std::uint16_t nextRows) {
        rows = std::clamp<std::uint16_t>(nextRows, 1, trackerMaxRows);
        cells.assign(static_cast<std::size_t>(rows) * trackerLoopColumns, 0);
    }
    TrackerCommand at(unsigned row, unsigned column) const noexcept {
        if (row >= rows || column >= trackerLoopColumns) return TrackerCommand::none;
        const auto index = static_cast<std::size_t>(row) * trackerLoopColumns + column;
        return index < cells.size() ? static_cast<TrackerCommand>(cells[index]) : TrackerCommand::none;
    }
    bool set(unsigned row, unsigned column, TrackerCommand command) noexcept {
        if (row >= rows || column >= trackerLoopColumns) return false;
        const auto index = static_cast<std::size_t>(row) * trackerLoopColumns + column;
        if (index >= cells.size()) return false;
        cells[index] = static_cast<std::uint8_t>(command);
        return true;
    }
    bool valid() const noexcept {
        if (rows < 1 || rows > trackerMaxRows
            || cells.size() != static_cast<std::size_t>(rows) * trackerLoopColumns)
            return false;
        for (const auto cell : cells)
            if (cell > static_cast<std::uint8_t>(TrackerCommand::lop)) return false;
        return true;
    }
};
struct TrackerSong {
    std::vector<TrackerPattern> patterns;
    std::vector<std::uint16_t> playlist;
    // Mirrors TrackerManager.init()/normalizePlaylist: at least one pattern and
    // one playlist entry, and only in-range pattern indices survive.
    void ensureDefaults() {
        if (!patterns.empty()) {
            bool normalized = !playlist.empty();
            for (const auto index : playlist)
                if (index >= patterns.size()) { normalized = false; break; }
            if (normalized) return; // Post-commit adoption must stay allocation-free.
        }
        if (patterns.empty()) {
            TrackerPattern pattern;
            pattern.resize(16);
            patterns.push_back(std::move(pattern));
        }
        std::vector<std::uint16_t> normalized;
        normalized.reserve(playlist.size());
        for (const auto index : playlist)
            if (index < patterns.size()) normalized.push_back(index);
        if (normalized.empty()) normalized.push_back(0);
        playlist = std::move(normalized);
    }
    bool valid() const noexcept {
        if (patterns.empty() || patterns.size() > trackerMaxPatterns) return false;
        if (playlist.empty() || playlist.size() > trackerMaxPlaylist) return false;
        for (const auto& pattern : patterns)
            if (!pattern.valid()) return false;
        for (const auto index : playlist)
            if (index >= patterns.size()) return false;
        return true;
    }
};
// POD audio view. Triple-buffered, so the audio owner never allocates or locks.
struct TrackerSnapshot {
    std::uint32_t revision = 0;
    std::uint32_t generation = 0;
    std::uint16_t patternCount = 0;
    std::uint16_t playlistLength = 0;
    std::uint16_t selectedPattern = 0;
    std::uint8_t mode = 0; // 0 song, 1 pattern
    std::array<std::uint16_t, trackerMaxPlaylist> playlist{};
    std::array<std::uint16_t, trackerMaxPatterns> rows{};
    std::array<std::uint32_t, trackerMaxPatterns> offsets{};
    std::array<std::uint8_t, trackerCellCapacity> cells{};
    TrackerCommand at(unsigned pattern, unsigned row, unsigned column) const noexcept {
        if (pattern >= patternCount || pattern >= trackerMaxPatterns) return TrackerCommand::none;
        if (row >= rows[pattern] || column >= trackerLoopColumns) return TrackerCommand::none;
        const auto base = static_cast<std::size_t>(offsets[pattern]);
        const auto index = base + static_cast<std::size_t>(row) * trackerLoopColumns + column;
        return index < cells.size() ? static_cast<TrackerCommand>(cells[index]) : TrackerCommand::none;
    }
};
// Detached compile into caller-provided storage. Returns false (leaving the
// snapshot unpublished by the caller) for malformed/oversized songs.
inline bool compileTrackerSnapshot(const TrackerSong& song, bool songMode,
                                   unsigned selectedPattern, std::uint32_t revision,
                                   std::uint32_t generation, TrackerSnapshot& out) noexcept {
    if (!song.valid()) return false;
    out.revision = revision;
    out.generation = generation;
    out.patternCount = static_cast<std::uint16_t>(song.patterns.size());
    out.playlistLength = static_cast<std::uint16_t>(song.playlist.size());
    out.selectedPattern = static_cast<std::uint16_t>(
        std::min<std::size_t>(selectedPattern, song.patterns.size() - 1));
    out.mode = songMode ? 0 : 1;
    out.rows.fill(0);
    out.offsets.fill(0);
    out.playlist.fill(0);
    std::fill(out.cells.begin(), out.cells.end(), std::uint8_t{0});
    std::size_t offset = 0;
    for (std::size_t p = 0; p < song.patterns.size(); ++p) {
        const auto& pattern = song.patterns[p];
        out.rows[p] = pattern.rows;
        out.offsets[p] = static_cast<std::uint32_t>(offset);
        for (std::size_t i = 0; i < pattern.cells.size(); ++i) out.cells[offset + i] = pattern.cells[i];
        offset += static_cast<std::size_t>(pattern.rows) * trackerLoopColumns;
    }
    for (std::size_t i = 0; i < song.playlist.size(); ++i) out.playlist[i] = song.playlist[i];
    return true;
}
struct TrackerView {
    bool playing = false;
    std::uint8_t mode = 0;
    std::uint16_t pattern = 0, row = 0, playlistIndex = 0, rows = 0;
    std::uint32_t revision = 0;
};
// Audio-owner playback. Start requests arrive through a small SPSC queue; a
// cancellation epoch rejects every start admitted before a stop/panic.
class TrackerPlayback {
public:
    TrackerPlayback() : snapshotStorage(std::make_unique<std::array<TrackerSnapshot, 3>>()) {}
    void prepare(double sampleRate, std::uint32_t generation) noexcept {
        rate = std::isfinite(sampleRate) && sampleRate > 0 ? sampleRate : 48000.0;
        playbackGeneration = generation;
        playing = false;
        started = false;
        nextRowFrame = 0;
        row = playlistIndex = selected = 0;
        mode = 0;
        viewRevision = 0;
        publishedRows = viewRow = viewPlaylistIndex = 0;
        currentPattern = 0;
        currentSnapshot = nullptr;
        TrackerStart discard{};
        while (starts.pop(discard)) {}
        cancellation.fetch_add(1, std::memory_order_release);
        seenCancellation = cancellation.load(std::memory_order_acquire);
        seenReset = resetEpoch.load(std::memory_order_acquire);
    }
    // Message owner only. Writes the complete snapshot into the unpublished
    // triple-buffer slot; a failed compile leaves the visible song unchanged.
    TrackerSnapshot& writeSnapshot() noexcept { return snapshotStorage->operator[](writeIndex()); }
    void publishSnapshot() noexcept { publishSlot(); }
    bool canRequestStart() const noexcept { return starts.canPush(); }
    bool requestStart(std::uint32_t generation, bool songMode, unsigned pattern,
                      unsigned startRow = 0, unsigned startPlaylist = 0,
                      bool resumeRow = false, bool resumePlaylist = false) noexcept {
        TrackerStart request{};
        request.generation = generation;
        request.epoch = cancellation.load(std::memory_order_acquire);
        request.mode = songMode ? 0 : 1;
        request.pattern = static_cast<std::uint16_t>(std::min<unsigned>(pattern, 0xffffu));
        request.row = static_cast<std::uint16_t>(std::min<unsigned>(startRow, 0xffffu));
        request.playlist = static_cast<std::uint16_t>(std::min<unsigned>(startPlaylist, 0xffffu));
        request.resumeRow = resumeRow;
        request.resumePlaylist = resumePlaylist;
        return starts.push(request);
    }
    void requestPause() noexcept { cancellation.fetch_add(1, std::memory_order_release); }
    void requestStop() noexcept {
        resetEpoch.fetch_add(1, std::memory_order_relaxed);
        cancellation.fetch_add(1, std::memory_order_release);
    }
    // Reset position plus cancel; direct audio-owner stop keeps the bank safe.
    void cancel(bool resetPosition = true) noexcept {
        playing = false; started = false; nextRowFrame = 0; currentSnapshot = nullptr;
        if (resetPosition) {
            row = playlistIndex = 0;
            viewRow = viewPlaylistIndex = 0;
            currentPattern = 0;
            publishedRows = 0;
            viewRevision = 0;
        }
    }
    // Panic also rejects starts already admitted but not yet consumed.
    void cancelAll() noexcept { cancellation.fetch_add(1, std::memory_order_release); cancel(true); }
    bool isPlaying() const noexcept { return playing; }
    TrackerView view() const noexcept {
        TrackerView result{};
        result.playing = playing;
        result.mode = mode;
        result.pattern = currentPattern;
        // While stopped the internal cursor addresses the next row/playlist
        // entry, matching the reference pause/resume position; during playback
        // the UI highlights the row that just executed.
        result.row = playing ? viewRow : row;
        result.playlistIndex = playing ? viewPlaylistIndex : playlistIndex;
        result.rows = publishedRows;
        result.revision = viewRevision;
        return result;
    }
    // Consume transport intents at the start of one callback. The cancellation
    // epoch is an audio-visible stop fence: stop/pause/restore increments it
    // before publishing a replacement song, and every start/row rechecks it.
    void beginBlock(std::uint64_t frame, LoopBank& loops) noexcept {
        observeCancellation();
        TrackerStart request{};
        while (starts.pop(request)) {
            if (request.generation == 0 || request.generation != playbackGeneration) continue;
            const auto currentCancellation = cancellation.load(std::memory_order_acquire);
            if (request.epoch != currentCancellation) continue;
            start(frame, request, loops, currentCancellation);
        }
    }
    // One bounded row check per sample. At most one row (20 columns) executes
    // per sample; a badly late row realigns instead of flooding stale events.
    // `apply` lets the Engine route events through its complete audio-owner
    // action path (count-in, MIDI ownership) instead of the bare LoopBank call.
    using Apply = bool (*)(void*, LoopAction, unsigned, double) noexcept;
    void tick(std::uint64_t frame, LoopBank& loops, void* context = nullptr, Apply apply = nullptr) noexcept {
        observeCancellation();
        if (!playing || !startedReady(frame)) return;
        if (static_cast<double>(frame) + 1e-9 < nextRowFrame) return;
        const auto sync = loops.syncView();
        if (static_cast<double>(frame) - nextRowFrame >= rowFrames(sync))
            nextRowFrame = static_cast<double>(frame);
        const auto& snap = readSnapshot();
        // A stop/restore that raced this snapshot read must win before any row
        // command executes. If the snapshot was published after the stop, its
        // publication also carries the cancellation epoch through to this load.
        if (observeCancellation()) return;
        if (!playing || !startedReady(frame)) return;
        if (static_cast<double>(frame) - nextRowFrame >= rowFrames(loops.syncView()))
            nextRowFrame = static_cast<double>(frame);
        executeRow(frame, snap, loops, context, apply);
        if (playing) nextRowFrame += rowFrames(loops.syncView());
    }
private:
    struct TrackerStart {
        std::uint32_t generation = 0, epoch = 0;
        std::uint16_t pattern = 0, row = 0, playlist = 0;
        std::uint8_t mode = 0;
        bool resumeRow = false, resumePlaylist = false;
    };
    enum class CancellationChange : std::uint8_t { none, pause, reset };
    CancellationChange observeCancellationChange() noexcept {
        const auto current = cancellation.load(std::memory_order_acquire);
        if (current == seenCancellation) return CancellationChange::none;
        seenCancellation = current;
        const auto currentReset = resetEpoch.load(std::memory_order_acquire);
        const bool reset = currentReset != seenReset;
        seenReset = currentReset;
        return reset ? CancellationChange::reset : CancellationChange::pause;
    }
    // At a block/tick/row-entry boundary a pause stops before the row starts;
    // stop/restore also resets the retained row and playlist cursors.
    bool observeCancellation() noexcept {
        const auto change = observeCancellationChange();
        if (change == CancellationChange::none) return false;
        cancel(change == CancellationChange::reset);
        return true;
    }
    std::uint32_t writeIndex() const noexcept { return writeSlot; }
    void publishSlot() noexcept {
        const unsigned previous = middle.exchange(writeSlot | dirtyFlag, std::memory_order_acq_rel);
        writeSlot = previous & indexMask;
    }
    const TrackerSnapshot& readSnapshot() noexcept {
        const unsigned observed = middle.load(std::memory_order_acquire);
        if (observed & dirtyFlag) {
            const unsigned previous = middle.exchange(readSlot, std::memory_order_acq_rel);
            readSlot = previous & indexMask;
        }
        return (*snapshotStorage)[readSlot];
    }
    bool startedReady(std::uint64_t frame) const noexcept { return started && frame >= startFrame; }
    double rowFrames(const SyncView& sync) const noexcept {
        // Unchanged reference schedule clamps one row/bars duration to >= 0.1 s.
        const double bpm = std::clamp(std::isfinite(sync.settings.bpm) ? sync.settings.bpm : 120.0, 10.0, 999.0);
        const double beats = static_cast<double>(std::max(1u, sync.settings.numerator));
        const double seconds = std::max(0.1, (60.0 / bpm) * beats);
        return std::max(1.0, seconds * rate);
    }
    void start(std::uint64_t frame, const TrackerStart& request, LoopBank& loops,
               std::uint32_t expectedEpoch) noexcept {
        const auto& snap = readSnapshot();
        if (cancellation.load(std::memory_order_acquire) != expectedEpoch
            || request.epoch != expectedEpoch
            || request.generation != playbackGeneration) return;
        if (snap.patternCount == 0 || snap.generation != playbackGeneration) return;
        mode = request.mode;
        selected = static_cast<std::uint16_t>(std::min<unsigned>(request.pattern, snap.patternCount - 1));
        if (!request.resumePlaylist)
            playlistIndex = static_cast<std::uint16_t>(std::min<unsigned>(request.playlist,
                snap.playlistLength ? snap.playlistLength - 1 : 0));
        else if (snap.playlistLength)
            playlistIndex = std::min<std::uint16_t>(playlistIndex,
                static_cast<std::uint16_t>(snap.playlistLength - 1));
        else
            playlistIndex = 0;
        if (!request.resumeRow) row = request.row;
        playing = true;
        started = false;
        const auto sync = loops.syncView();
        if (sync.settings.mode != SyncMode::off) {
            // Reference TrackerManager.togglePlay -> SyncManager.getNextGridTime:
            // origin on the native sync clock, 30 ms minimum lead, bar grid.
            const double bpm = std::clamp(std::isfinite(sync.settings.bpm) ? sync.settings.bpm : 120.0, 10.0, 999.0);
            const double beats = static_cast<double>(std::max(1u, sync.settings.numerator));
            const double secondsPerBar = (60.0 / bpm) * beats;
            if (std::isfinite(secondsPerBar) && secondsPerBar > 0.0) {
                const double now = static_cast<double>(frame) / rate;
                const double origin = sync.origin / rate;
                const double steps = std::max(0.0, std::ceil((now + 0.03 - origin) / secondsPerBar));
                const double target = origin + steps * secondsPerBar;
                startFrame = SyncClock::deadline(std::max(now, target) * rate);
            } else {
                startFrame = frame;
            }
        } else {
            startFrame = SyncClock::deadline(static_cast<double>(frame) + rate * 0.05);
        }
        if (startFrame < frame) startFrame = frame;
        nextRowFrame = static_cast<double>(startFrame);
        started = true;
        currentSnapshot = &snap;
        currentPattern = mode == 0
            ? (playlistIndex < snap.playlistLength ? snap.playlist[playlistIndex] : 0)
            : snap.selectedPattern;
        if (currentPattern >= snap.patternCount) currentPattern = 0;
        if (row >= snap.rows[currentPattern]) row = 0;
        publishedRows = currentPattern < snap.patternCount ? snap.rows[currentPattern] : 0;
        viewRow = row;
        viewPlaylistIndex = playlistIndex;
        viewRevision = snap.revision;
    }
    void executeRow(std::uint64_t frame, const TrackerSnapshot& snap, LoopBank& loops,
                    void* context, Apply apply) noexcept {
        currentSnapshot = &snap;
        if (observeCancellation()) return;
        if (snap.patternCount == 0 || snap.generation != playbackGeneration) { cancel(true); return; }
        // A live SONG/PATTERN mode edit reaches the next row without
        // restarting playback, matching the reference schedule() read.
        mode = snap.mode;
        unsigned pattern = mode == 0
            ? (playlistIndex < snap.playlistLength ? snap.playlist[playlistIndex] : 0)
            : snap.selectedPattern;
        if (pattern >= snap.patternCount) pattern = 0;
        const auto patternRows = std::max<std::uint16_t>(1, snap.rows[pattern]);
        if (row >= patternRows) row = 0;
        currentPattern = static_cast<std::uint16_t>(pattern);
        viewRow = row;
        viewPlaylistIndex = playlistIndex;
        publishedRows = patternRows;
        viewRevision = snap.revision;
        bool loopRow = false;
        bool pauseAfterRow = false;
        const auto observeRowCancellation = [&]() noexcept -> bool {
            const auto change = observeCancellationChange();
            if (change == CancellationChange::reset) { cancel(true); return true; }
            if (change == CancellationChange::pause) pauseAfterRow = true;
            return false;
        };
        for (unsigned column = 0; column < trackerLoopColumns; ++column) {
            const auto command = snap.at(pattern, row, column);
            if (command == TrackerCommand::none) continue;
            if (observeRowCancellation()) return;
            if (command == TrackerCommand::lop) { loopRow = true; continue; }
            applyCommand(command, column, loops, context, apply);
        }
        (void)frame;
        // Pause is row-atomic: once a row has started, finish its columns and
        // advance past it before stopping so resume never replays applied cells.
        // A concurrent stop/restore still aborts immediately and clears cursors.
        if (observeRowCancellation()) return;
        if (loopRow) {
            row = 0;
            if (mode == 0) playlistIndex = 0;
        } else {
            ++row;
            if (row >= patternRows) {
                row = 0;
                if (mode == 0) {
                    ++playlistIndex;
                    if (playlistIndex >= snap.playlistLength) playlistIndex = 0;
                }
            }
        }
        if (pauseAfterRow) cancel(false);
    }
    static void applyCommand(TrackerCommand command, unsigned track, LoopBank& loops,
                             void* context, Apply apply) noexcept {
        if (track >= LoopBank::trackCount) return;
        const auto view = loops.trackView(track);
        const auto run = [&](LoopAction action, double value) noexcept {
            return apply ? apply(context, action, track, value) : loops.apply(action, track, static_cast<float>(value));
        };
        switch (command) {
            case TrackerCommand::on:
                // Exact original Loop conditions: restart a playing loop, play
                // anything but a recording one, then always unmute if muted.
                if (view.state == LoopState::playing) (void)run(LoopAction::trackerRestart, 0);
                else if (view.state != LoopState::recording) (void)run(LoopAction::trackerPlay, 0);
                if (view.muted) (void)run(LoopAction::mute, 0);
                break;
            case TrackerCommand::off:
                // Row time is the event deadline: the native immediate stop
                // applies here regardless of sync mode, matching Loop.stop(rowTime).
                if (view.state == LoopState::playing || view.state == LoopState::overdubbing)
                    (void)run(LoopAction::stopImmediate, 0);
                break;
            case TrackerCommand::mut:
                if (!view.muted) (void)run(LoopAction::mute, 1);
                break;
            case TrackerCommand::unm:
                if (view.muted) (void)run(LoopAction::mute, 0);
                break;
            default: break;
        }
    }
    static constexpr unsigned dirtyFlag = 0x80000000u, indexMask = 0x3u;
    std::unique_ptr<std::array<TrackerSnapshot, 3>> snapshotStorage;
    std::atomic<unsigned> middle{0};
    unsigned writeSlot = 1, readSlot = 2; // Message writer / audio reader.
    double rate = 48000.0;
    std::uint32_t playbackGeneration = 0;
    SpscQueue<TrackerStart, 8> starts;
    std::atomic<std::uint32_t> cancellation{0};
    std::atomic<std::uint32_t> resetEpoch{0}; // Message thread only; counters avoid lost stop/reset.
    std::uint32_t seenCancellation = 0, seenReset = 0;
    const TrackerSnapshot* currentSnapshot = nullptr;
    bool playing = false, started = false;
    std::uint8_t mode = 0;
    std::uint16_t row = 0, playlistIndex = 0, selected = 0, currentPattern = 0, publishedRows = 0;
    std::uint16_t viewRow = 0, viewPlaylistIndex = 0;
    std::uint64_t startFrame = 0;
    double nextRowFrame = 0;
    std::uint32_t viewRevision = 0;
};
} // namespace aion
