#pragma once
// SPDX-License-Identifier: AGPL-3.0-only
// Minimal REAPER project text for the single-loop export slice. This is a pure
// message-thread formatter: no audio, filesystem or session state is touched.
//
// REAPER's RPP reader is line oriented. A token can be bare, or quoted with a
// single, double or backtick quote. There is no C-style backslash escape: a
// backslash inside a token is literal (verified against REAPER 7.82, which
// round-trips "A\B C" unchanged). Embedded quotes are therefore preserved by
// selecting a quote character that does not occur in the value. Newlines cannot
// occur in one RPP token; this formatter emits the two visible characters "\n".
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>
namespace aion::reaper {
struct SingleLoopProject {
    std::string trackName;
    double bpm = 120.0;
    double sampleRate = 48000.0;
    std::uint64_t lengthFrames = 0;
    std::uint64_t startOffsetFrames = 0;
    std::string mediaFilename;
};
// One committed stopped loop in a complete-performance project. Each track gets
// its own item at the project origin; the Start phase stays a source offset, so
// every loop keeps its full committed cycle and phase without a shared timeline.
struct PerformanceTrack {
    std::string trackName;
    std::uint64_t lengthFrames = 0;
    std::uint64_t startOffsetFrames = 0;
    std::string mediaFilename;
    // Captured committed mixer state. The formatter clamps defensive values to
    // the native ranges: linear gain 0..2 (1 = unity) and pan 0..10, mapped to
    // REAPER's -1..+1 stereo pan with 0 = centre. Mute and solo are emitted as
    // the two flags of the track-scope MUTESOLO token.
    double volume = 1.0;
    double pan = 5.0;
    bool muted = false;
    bool solo = false;
};
struct PerformanceProject {
    double bpm = 120.0;
    double sampleRate = 48000.0;
    std::vector<PerformanceTrack> tracks; // Slot order; never re-sorted here.
};
inline bool finitePositive(double value) noexcept {
    return std::isfinite(value) && value > 0.0;
}
// Shortest stable decimal with the requested fractional bound. No locale is
// consulted, so Windows and Linux produce identical project bytes.
inline std::string decimalText(double value, int maxDecimals) {
    if (!std::isfinite(value)) return {};
    char buffer[96]{};
    const auto converted = std::to_chars(buffer, buffer + sizeof buffer, value,
                                         std::chars_format::fixed, maxDecimals);
    if (converted.ec != std::errc{}) return {};
    std::string text(buffer, converted.ptr);
    while (!text.empty() && text.back() == '0') text.pop_back();
    if (!text.empty() && text.back() == '.') text.pop_back();
    if (text == "-0") text = "0";
    return text;
}
// REAPER track gain and pan are emitted as two decimal tokens. Values outside
// the native ranges are clamped rather than refused, matching the product rule;
// non-finite values cannot be represented and are rejected by the formatter.
inline std::string performanceGainText(double volume) {
    return decimalText(std::clamp(volume, 0.0, 2.0), 6);
}
inline std::string performancePanText(double pan) {
    return decimalText(std::clamp((pan - 5.0) / 5.0, -1.0, 1.0), 6);
}
inline std::string secondsText(std::uint64_t frames, double sampleRate) {
    if (!finitePositive(sampleRate)) return {};
    return decimalText(static_cast<double>(frames) / sampleRate, 9);
}
// Multiline values cannot be represented by an RPP line token. The assignment
// requires newline handling, so emit the conventional visible escape rather
// than silently dropping or splitting the name.
inline std::string singleLineText(std::string_view value, bool& ok) {
    std::string out;
    out.reserve(value.size());
    for (std::size_t i = 0; i < value.size(); ++i) {
        const char c = value[i];
        if (c == '\0') { ok = false; return {}; }
        if (c == '\r') {
            if (i + 1 < value.size() && value[i + 1] == '\n') ++i;
            out += "\\n";
        } else if (c == '\n') {
            out += "\\n";
        } else {
            out.push_back(c);
        }
    }
    ok = true;
    return out;
}
// RPP strings are never backslash escaped. Prefer a delimiter that is absent;
// a bare token is valid only when it has no whitespace and does not start with a
// quote character.
inline bool quoteToken(std::string_view value, std::string& out, std::string& error) {
    bool ok = false;
    const auto text = singleLineText(value, ok);
    if (!ok) { error = "name contains a NUL byte"; return false; }
    if (text.empty()) { out = "\"\""; return true; }
    for (const char delimiter : {'"', '\'', '`'}) {
        if (text.find(delimiter) == std::string::npos) {
            out.push_back(delimiter);
            out += text;
            out.push_back(delimiter);
            return true;
        }
    }
    const bool whitespace = text.find(' ') != std::string::npos || text.find('\t') != std::string::npos;
    const bool startsWithQuote = text.front() == '"' || text.front() == '\'' || text.front() == '`';
    if (!whitespace && !startsWithQuote) { out = text; return true; }
    error = "name contains every REAPER quote character and cannot be one .rpp token";
    return false;
}
// Deterministic and portable: ASCII letters, digits, dash and underscore are
// retained; every other byte becomes one underscore. The two-digit track prefix
// makes names from different slots distinct, and the 48-byte bound keeps the
// project/media pair well inside platform path limits.
inline std::string mediaStem(unsigned trackIndex, std::string_view name) {
    std::string safe;
    bool separator = false;
    for (const unsigned char c : name) {
        const bool keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
            || (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (keep) {
            safe.push_back(static_cast<char>(c));
            separator = false;
        } else if (!separator && !safe.empty()) {
            safe.push_back('_');
            separator = true;
        }
    }
    while (!safe.empty() && (safe.back() == '_' || safe.back() == '.')) safe.pop_back();
    if (safe.empty()) safe = "loop";
    if (safe.size() > 48) safe.resize(48);
    while (!safe.empty() && safe.back() == '_') safe.pop_back();
    if (safe.empty()) safe = "loop";
    char prefix[16]{};
    std::snprintf(prefix, sizeof prefix, "loop-%02u-", trackIndex + 1u);
    return std::string(prefix) + safe;
}
inline bool safeMediaFilename(std::string_view name) {
    return !name.empty() && name.find('\0') == std::string_view::npos
        && name.find_first_of("\\/:*?\"<>|") == std::string_view::npos;
}
inline bool buildProject(const SingleLoopProject& project, std::string& text, std::string& error) {
    if (!finitePositive(project.bpm)) { error = "session tempo is unavailable"; return false; }
    if (!finitePositive(project.sampleRate)) { error = "session sample rate is unavailable"; return false; }
    if (!project.lengthFrames) { error = "loop has no committed audio"; return false; }
    if (project.startOffsetFrames > project.lengthFrames) {
        error = "loop start offset exceeds its committed length"; return false;
    }
    if (!safeMediaFilename(project.mediaFilename)) {
        error = "media filename is not a safe relative file name"; return false;
    }
    std::string name, fileName;
    if (!quoteToken(project.trackName, name, error)) return false;
    if (!quoteToken(project.mediaFilename, fileName, error)) return false;
    const auto length = secondsText(project.lengthFrames, project.sampleRate);
    const auto offset = secondsText(project.startOffsetFrames, project.sampleRate);
    if (length.empty() || offset.empty()) { error = "loop timing is invalid"; return false; }
    text.clear();
    text += "<REAPER_PROJECT 0.1 \"7.0\" 0\n";
    text += "  TEMPO " + decimalText(project.bpm, 6) + " 4 4 0\n";
    text += "  SAMPLERATE " + decimalText(project.sampleRate, 3) + " 0 0\n";
    text += "  <TRACK\n";
    text += "    NAME " + name + "\n";
    text += "    <ITEM\n";
    // A single committed loop is placed at the project origin. The loop's
    // playback start phase is preserved as REAPER's take start offset; LOOP 1
    // makes the item wrap one complete cycle from that source offset.
    text += "      POSITION 0\n";
    text += "      LENGTH " + length + "\n";
    text += "      LOOP 1\n";
    text += "      NAME " + name + "\n";
    text += "      SOFFS " + offset + "\n";
    text += "      <SOURCE WAVE\n";
    text += "        FILE " + fileName + "\n";
    text += "      >\n";
    text += "    >\n";
    text += "  >\n";
    text += ">\n";
    return true;
}
// Completed master-take formatter. Every supplied track is a linear stereo
// recording sharing one exact frame range: the performed master mix and its
// aligned EXP INPUT / EXP ALL stems. Each item starts at sample 0 (POSITION 0,
// SOFFS 0, LOOP 0) with the exact media length. Media paths are relative file
// names beside the .rpp. All tracks are validated before text is emitted.
struct MasterPerformanceTrack {
    std::string trackName;
    std::uint64_t lengthFrames = 0;
    std::string mediaFilename;
};
struct MasterPerformanceProject {
    double bpm = 120.0;
    double sampleRate = 48000.0;
    std::vector<MasterPerformanceTrack> tracks;
};
inline bool buildMasterPerformanceProject(const MasterPerformanceProject& project,
                                          std::string& text, std::string& error) {
    if (!finitePositive(project.bpm)) { error = "session tempo is unavailable"; return false; }
    if (!finitePositive(project.sampleRate)) { error = "take sample rate is unavailable"; return false; }
    if (project.tracks.empty()) { error = "saved RECORD MASTER take has no audio"; return false; }
    struct Formatted { std::string name, file, length; };
    std::vector<Formatted> formatted;
    formatted.reserve(project.tracks.size());
    std::vector<std::string> rawFiles;
    rawFiles.reserve(project.tracks.size());
    for (std::size_t index = 0; index < project.tracks.size(); ++index) {
        const auto& track = project.tracks[index];
        if (!track.lengthFrames) {
            error = "master take track " + std::to_string(index + 1) + " has no audio";
            return false;
        }
        if (!safeMediaFilename(track.mediaFilename)) {
            error = "master take track " + std::to_string(index + 1)
                + " media filename is not a safe relative file name";
            return false;
        }
        for (const auto& earlier : rawFiles) {
            if (earlier == track.mediaFilename) {
                error = "master take track " + std::to_string(index + 1)
                    + " media filename is duplicated";
                return false;
            }
        }
        Formatted entry;
        if (!quoteToken(track.trackName, entry.name, error)) return false;
        if (!quoteToken(track.mediaFilename, entry.file, error)) return false;
        entry.length = secondsText(track.lengthFrames, project.sampleRate);
        if (entry.length.empty()) {
            error = "master take track " + std::to_string(index + 1) + " timing is invalid";
            return false;
        }
        rawFiles.push_back(track.mediaFilename);
        formatted.push_back(std::move(entry));
    }
    text.clear();
    text += "<REAPER_PROJECT 0.1 \"7.0\" 0\n";
    text += "  TEMPO " + decimalText(project.bpm, 6) + " 4 4 0\n";
    text += "  SAMPLERATE " + decimalText(project.sampleRate, 3) + " 0 0\n";
    for (const auto& track : formatted) {
        text += "  <TRACK\n";
        text += "    NAME " + track.name + "\n";
        text += "    <ITEM\n";
        text += "      POSITION 0\n";
        text += "      LENGTH " + track.length + "\n";
        text += "      LOOP 0\n";
        text += "      NAME " + track.name + "\n";
        text += "      SOFFS 0\n";
        text += "      <SOURCE WAVE\n";
        text += "        FILE " + track.file + "\n";
        text += "      >\n";
        text += "    >\n";
        text += "  >\n";
    }
    text += ">\n";
    return true;
}
// Complete-performance formatter. It emits one TRACK/ITEM per supplied loop in
// vector order (the processor supplies slot order) with media paths relative to
// the .rpp file. Every track is validated before the first byte is emitted, so a
// refused project never leaves a partially formatted string.
inline bool buildPerformanceProject(const PerformanceProject& project, std::string& text,
                                    std::string& error) {
    if (!finitePositive(project.bpm)) { error = "session tempo is unavailable"; return false; }
    if (!finitePositive(project.sampleRate)) { error = "session sample rate is unavailable"; return false; }
    if (project.tracks.empty()) { error = "session has no committed stopped loops"; return false; }
    struct Formatted {
        std::string name, file, length, offset, gain, pan;
        bool muted = false, solo = false;
    };
    std::vector<Formatted> formatted;
    formatted.reserve(project.tracks.size());
    std::vector<std::string> rawFiles;
    rawFiles.reserve(project.tracks.size());
    for (std::size_t index = 0; index < project.tracks.size(); ++index) {
        const auto& track = project.tracks[index];
        if (!track.lengthFrames) {
            error = "loop " + std::to_string(index + 1) + " has no committed audio";
            return false;
        }
        if (track.startOffsetFrames > track.lengthFrames) {
            error = "loop " + std::to_string(index + 1) + " start offset exceeds its committed length";
            return false;
        }
        if (!safeMediaFilename(track.mediaFilename)) {
            error = "loop " + std::to_string(index + 1) + " media filename is not a safe relative file name";
            return false;
        }
        for (const auto& earlier : rawFiles) {
            if (earlier == track.mediaFilename) {
                error = "loop " + std::to_string(index + 1) + " media filename is duplicated";
                return false;
            }
        }
        Formatted entry;
        if (!quoteToken(track.trackName, entry.name, error)) return false;
        if (!quoteToken(track.mediaFilename, entry.file, error)) return false;
        entry.length = secondsText(track.lengthFrames, project.sampleRate);
        entry.offset = secondsText(track.startOffsetFrames, project.sampleRate);
        if (entry.length.empty() || entry.offset.empty()) {
            error = "loop " + std::to_string(index + 1) + " timing is invalid";
            return false;
        }
        if (!std::isfinite(track.volume)) {
            error = "loop " + std::to_string(index + 1) + " volume is invalid";
            return false;
        }
        if (!std::isfinite(track.pan)) {
            error = "loop " + std::to_string(index + 1) + " pan is invalid";
            return false;
        }
        entry.gain = performanceGainText(track.volume);
        entry.pan = performancePanText(track.pan);
        if (entry.gain.empty() || entry.pan.empty()) {
            error = "loop " + std::to_string(index + 1) + " mixer state is invalid";
            return false;
        }
        entry.muted = track.muted;
        entry.solo = track.solo;
        rawFiles.push_back(track.mediaFilename);
        formatted.push_back(std::move(entry));
    }
    text.clear();
    text += "<REAPER_PROJECT 0.1 \"7.0\" 0\n";
    text += "  TEMPO " + decimalText(project.bpm, 6) + " 4 4 0\n";
    text += "  SAMPLERATE " + decimalText(project.sampleRate, 3) + " 0 0\n";
    for (const auto& track : formatted) {
        text += "  <TRACK\n";
        text += "    NAME " + track.name + "\n";
        // REAPER 7.82 reads the two-token VOLPAN form with the project-default
        // pan law (D_PANLAW=-1) and normalizes it to `-1 -1 1` on save. The
        // source form is therefore the existing gain/pan mapping, unchanged.
        text += "    VOLPAN " + track.gain + " " + track.pan + "\n";
        // Track mixer state is MUTESOLO with mute and solo flags. The older bare
        // MUTE token is item state: REAPER ignored it at track scope, leaving
        // B_MUTE=0 (verified by opening the previous export in REAPER 7.82).
        text += "    MUTESOLO " + std::string(track.muted ? "1" : "0") + " "
            + std::string(track.solo ? "1" : "0") + " 0\n";
        text += "    <ITEM\n";
        text += "      POSITION 0\n";
        text += "      LENGTH " + track.length + "\n";
        text += "      LOOP 1\n";
        text += "      NAME " + track.name + "\n";
        text += "      SOFFS " + track.offset + "\n";
        text += "      <SOURCE WAVE\n";
        text += "        FILE " + track.file + "\n";
        text += "      >\n";
        text += "    >\n";
        text += "  >\n";
    }
    text += ">\n";
    return true;
}
// Admission mirror of the processor check. Kept pure so every LoopState can be
// exercised deterministically without allocating a recording/finalizing take.
inline bool loopExportable(int state, std::uint64_t length, std::uint64_t waveformId,
                           bool stopPending, bool stuttering, bool finalizationFailed,
                           double startDelay, std::string& error) {
    // 3 == LoopState::stopped. Other values are intentionally opaque here.
    if (state == 0) { error = "loop is empty"; return false; }
    if (state == 1) { error = "loop is recording"; return false; }
    if (state == 2) { error = "loop is playing; stop it before export"; return false; }
    if (state == 6) { error = "loop is finalizing"; return false; }
    if (state != 3) { error = "loop is not committed and stopped"; return false; }
    if (!length || !waveformId) { error = "loop is empty or uncommitted"; return false; }
    if (stopPending) { error = "loop has a pending stop"; return false; }
    if (stuttering) { error = "loop is stuttering"; return false; }
    if (finalizationFailed) { error = "loop finalization failed"; return false; }
    if (!std::isfinite(startDelay) || startDelay < 0.0 || startDelay > 1.0) {
        error = "loop start offset is invalid"; return false;
    }
    error.clear();
    return true;
}
// Complete-performance admission. A genuinely unused slot (empty state with no
// retained clip/metadata and no transient work) is skipped, because every default
// session has far more slots than recorded loops. Any other state must satisfy the
// single-loop contract; a stopped-but-uncommitted slot is therefore refused, not
// silently omitted, and an armed/recording/finalizing/playing slot aborts the
// whole performance export before a destination is touched.
inline bool performanceLoopExportable(int state, std::uint64_t length, std::uint64_t waveformId,
                                      bool stopPending, bool stuttering, bool finalizationFailed,
                                      double startDelay, bool& include, std::string& error) {
    include = false;
    if (state == 0 && !length && !waveformId && !stopPending && !stuttering
        && !finalizationFailed) {
        error.clear();
        return true;
    }
    include = true;
    return loopExportable(state, length, waveformId, stopPending, stuttering,
        finalizationFailed, startDelay, error);
}
} // namespace aion::reaper
