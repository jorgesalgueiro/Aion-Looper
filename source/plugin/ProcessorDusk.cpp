// SPDX-License-Identifier: AGPL-3.0-only
#include "plugin/Processor.h"
#include <charconv>
#include <cmath>
#include <limits>
#include <type_traits>
namespace {
juce::String name(std::string_view s) { return juce::String::fromUTF8(s.data(), static_cast<int>(s.size())); }
template <class T> bool number(const juce::var &v, T &result) {
    if constexpr (std::is_floating_point_v<T>) {
        if (v.isDouble() || v.isInt() || v.isInt64()) {
            result = static_cast<T>(static_cast<double>(v));
            return true;
        }
    }
    const auto s = v.toString().toStdString();
    T value{};
    const auto r = std::from_chars(s.data(), s.data() + s.size(), value);
    if (r.ec != std::errc{} || r.ptr != s.data() + s.size())
        return false;
    result = value;
    return true;
}
juce::String exact(double x) {
    char b[64];
    const auto r = std::to_chars(b, b + sizeof(b), x, std::chars_format::general,
                                 std::numeric_limits<double>::max_digits10);
    return juce::String::fromUTF8(b, static_cast<int>(r.ptr - b));
}
juce::var value(const aion::DuskSettings &s) {
    auto *o = new juce::DynamicObject;
    o->setProperty("enabled", s.enabled);
    o->setProperty("preset", s.preset ? name(aion::duskPresetNames[s.preset - 1]) : juce::String());
    auto *v = new juce::DynamicObject;
    for (unsigned p = 0; p < 8; ++p)
        v->setProperty(name(aion::duskControls[p].name), s.values[p]);
    o->setProperty("values", juce::var(v));
    return juce::var(o);
}
} // namespace
void AionProcessor::serviceDusk() {
    // Message-owner only, under the existing recursive settings mutex. Audio
    // publishes exact typed values/revisions; no JSON or result queue on audio.
    if (latest.generation != engine.generation())
        return;
    for (unsigned id = 0; id < duskSettings.size(); ++id) {
        auto &p = duskPending[id];
        const auto &audio = latest.tracks[id];
        if (p.request) {
            if (p.generation != engine.generation() || audio.clearEpoch > p.epoch ||
                latest.lastRequestId >= p.request ||
                (audio.duskRequest == p.request && audio.duskSettingsRevision > p.revision)) {
                duskAccepted[id] =
                    p.generation == engine.generation() &&
                    (p.clearing ? audio.clearEpoch > p.epoch
                                : audio.clearEpoch == p.epoch && audio.duskRequest == p.request &&
                                      audio.duskSettingsRevision > p.revision);
                if (!duskRestorePending && !effectsRestore.active && !duskRestoreFailed)
                    duskSettings[id] = audio.dusk;
                p = {};
            } else if (!p.clearing && !duskRestorePending && !effectsRestore.active) {
                auto merged = audio.dusk;
                if (aion::patchDuskSettings(merged, duskSettings[id], p.mask))
                    duskSettings[id] = merged;
            }
        } else if (!duskRestorePending && !effectsRestore.active && !duskRestoreFailed) {
            duskSettings[id] = audio.dusk;
            duskAccepted[id] = true;
        }
    }
}
void AionProcessor::duskCleared(unsigned track, bool all, std::uint32_t request) {
    for (unsigned id = 0; id < duskSettings.size(); ++id)
        if (all || id == track) {
            duskSettings[id] = {};
            duskLastRequest[id] = request;
            duskAccepted[id] = false;
            noteAcceptedTargetIntent(id);
            duskPending[id] = {request,
                               engine.generation(),
                               latest.tracks[id].clearEpoch,
                               latest.tracks[id].duskSettingsRevision,
                               0,
                               true};
        }
    duskRestoreFailed = false;
}
void AionProcessor::duskSnapshot(juce::DynamicObject &out, unsigned id) {
    std::lock_guard guard(midiSettingsMutex);
    out.setProperty("dusk", value(duskSettings[id]));
    const bool pending = duskPending[id].request || duskRestorePending || effectsRestore.active;
    out.setProperty("duskBusy", pending);
    out.setProperty("duskPending", pending);
    out.setProperty("duskRequestId", static_cast<juce::int64>(duskLastRequest[id]));
    out.setProperty("duskFailed", duskRestoreFailed);
    out.setProperty("duskReady", meterPrepared() && !pending && !duskRestoreFailed && duskAccepted[id]);
}
bool AionProcessor::duskRequest(const juce::var &request, juce::DynamicObject &out) {
    const auto fail = [&](const char *why) {
        out.setProperty("error", why);
        return false;
    };
    std::lock_guard guard(midiSettingsMutex);
    serviceDusk();
    const auto raw = request.getProperty("track", {});
    if (!raw.isInt() || static_cast<int>(raw) < 0 ||
        static_cast<unsigned>(static_cast<int>(raw)) >= duskSettings.size())
        return fail("Invalid Dusk track");
    const auto id = static_cast<unsigned>(static_cast<int>(raw));
    const auto action = request.getProperty("action", "get").toString();
    if (action == "get") {
        duskSnapshot(out, id);
        return true;
    }
    const auto gen = request.getProperty("generation", {}), expires = request.getProperty("expiresAt", {});
    double deadline = 0;
    const double now = static_cast<double>(juce::Time::currentTimeMillis());
    if (!(expires.isInt() || expires.isInt64() || expires.isDouble()) || !number(expires, deadline) ||
        !std::isfinite(deadline) || deadline < now || deadline > now + 5000)
        return fail("Dusk command expired");
    if (!gen.isInt() || static_cast<int>(gen) != static_cast<int>(engine.generation()) ||
        latest.generation != engine.generation() || !meterPrepared())
        return fail("Audio generation changed");
    if (effectsRestore.active || duskRestorePending || eqRestorePending || compressorRestorePending ||
        chainRestorePending || arpRestorePending || driveRestorePending || delayRestorePending ||
        reverbRestorePending || duskPending[id].request)
        return fail("Wait for effects restore/edit/clear acknowledgement");
    if (duskRestoreFailed && action != "reset")
        return fail("Dusk restore failed; load a valid state or Reset to recover");
    auto next = duskRestoreFailed ? latest.tracks[id].dusk : duskSettings[id];
    std::uint16_t mask = 0;
    if (action == "enable" || action == "toggle") {
        const auto b = request.getProperty("enabled", {});
        if (action == "enable" && !b.isBool())
            return fail("Expected Dusk boolean");
        next.enabled = action == "toggle" ? !next.enabled : static_cast<bool>(b);
        mask = 0x100;
    } else if (action == "reset") {
        const bool enabled = next.enabled;
        next = {};
        next.enabled = enabled;
        mask = 0xff;
    } else if (action == "preset") {
        const auto preset = request.getProperty("preset", {});
        if (!preset.isString())
            return fail("Expected Dusk preset name");
        unsigned p = 0;
        for (; p < aion::duskPresetNames.size() && preset.toString() != name(aion::duskPresetNames[p]); ++p) {
        }
        if (!aion::applyDuskPreset(next, p + 1))
            return fail("Unknown Dusk preset");
        mask = 0xff;
    } else if (action == "set") {
        const auto parameter = request.getProperty("parameter", {}), v = request.getProperty("value", {});
        double n = 0;
        if (!parameter.isString() || !(v.isInt() || v.isInt64() || v.isDouble()) || !number(v, n))
            return fail("Expected Dusk numeric parameter/value");
        unsigned p = 0;
        for (; p < 8 && parameter.toString() != name(aion::duskControls[p].name); ++p) {
        }
        if (!aion::setDuskControl(next, p, n))
            return fail("Invalid Dusk parameter/value");
        mask = static_cast<std::uint16_t>(1u << p);
    } else
        return fail("Unknown Dusk action");
    if (nextRequest == UINT32_MAX)
        return fail("Dusk request IDs exhausted");
    aion::LoopCommand command{aion::LoopAction::dusk, id, nextRequest + 1, engine.generation()};
    command.dusk = next;
    command.duskClearEpoch = latest.tracks[id].clearEpoch;
    command.duskMask = mask;
    if (!engine.enqueueLoop(command))
        return fail("Dusk command queue is full");
    duskSettings[id] = next;
    duskRestoreFailed = false;
    duskLastRequest[id] = lastOrdinaryRequest = ++nextRequest;
    duskAccepted[id] = false;
    noteAcceptedTargetIntent(id);
    duskPending[id] = {nextRequest,
                       engine.generation(),
                       command.duskClearEpoch,
                       latest.tracks[id].duskSettingsRevision,
                       mask,
                       false};
    out.setProperty("queued", true);
    out.setProperty("requestId", static_cast<juce::int64>(nextRequest));
    duskSnapshot(out, id);
    return true;
}
void AionProcessor::saveDusks(juce::ValueTree &state) {
    std::lock_guard guard(midiSettingsMutex);
    serviceDusk();
    juce::ValueTree bank("LoopDusks");
    bank.setProperty("version", 1, nullptr);
    for (unsigned id = 0; id < duskSettings.size(); ++id) {
        const auto &s = duskSettings[id];
        juce::ValueTree row("Dusk");
        row.setProperty("track", static_cast<int>(id), nullptr);
        row.setProperty("enabled", s.enabled, nullptr);
        row.setProperty("preset", static_cast<int>(s.preset), nullptr);
        for (unsigned p = 0; p < 8; ++p)
            row.setProperty(name(aion::duskControls[p].name), exact(s.values[p]), nullptr);
        bank.appendChild(row, nullptr);
    }
    state.removeChild(state.getChildWithName("LoopDusks"), nullptr);
    state.appendChild(bank, nullptr);
}
bool AionProcessor::readDusks(const juce::ValueTree &state, DuskBank &out) {
    DuskBank bank{};
    const auto stored = state.getChildWithName("LoopDusks");
    if (!stored.isValid()) {
        out = bank;
        return true;
    }
    unsigned count = 0;
    for (const auto &child : state)
        if (child.hasType("LoopDusks"))
            ++count;
    if (count != 1 || stored.getProperty("version").toString() != "1" ||
        stored.getNumChildren() != static_cast<int>(bank.size()))
        return false;
    std::array<bool, aion::LoopBank::trackCount> seen{};
    for (const auto &row : stored) {
        unsigned id = 0, preset = 0;
        if (!row.hasType("Dusk") || row.getNumChildren() || !number(row.getProperty("track"), id) ||
            id >= bank.size() || seen[id] || !number(row.getProperty("preset"), preset) || preset > 8)
            return false;
        seen[id] = true;
        auto &s = bank[id];
        const auto b = row.getProperty("enabled").toString();
        if (b != "0" && b != "1")
            return false;
        s.enabled = b == "1";
        s.preset = static_cast<std::uint8_t>(preset);
        for (unsigned p = 0; p < 8; ++p)
            if (!number(row.getProperty(name(aion::duskControls[p].name)), s.values[p]))
                return false;
        if (!aion::validDuskSettings(s))
            return false;
    }
    out = bank;
    return true;
}
