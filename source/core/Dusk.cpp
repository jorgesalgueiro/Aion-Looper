// SPDX-License-Identifier: AGPL-3.0-only
#include "Dusk.h"
#include "../../third_party/signalsmith-hilbert/hilbert.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <new>
#include <optional>
#include <vector>
namespace aion {
namespace {
constexpr double pi = 3.14159265358979323846;
constexpr std::array<unsigned, 4> tapBase{1109, 1453, 1777, 2213};
constexpr unsigned windowSize = 1024, maxGrains = 8, quantum = 128;
float clean(float x) noexcept { return std::isfinite(x) ? std::clamp(x, -1e6f, 1e6f) : 0.f; }
struct Ramp {
    double value = 0, target = 0, step = 0;
    unsigned remaining = 0;
    void reset(double x) noexcept {
        value = target = x;
        step = 0;
        remaining = 0;
    }
    void set(double x, unsigned frames) noexcept {
        if (x == target)
            return;
        target = x;
        remaining = std::max(1u, frames);
        step = (target - value) / double(remaining);
    }
    double next() noexcept {
        const double out = value;
        if (remaining) {
            if (!--remaining)
                value = target;
            else
                value += step;
        }
        return out;
    }
};
struct Shifter {
    // Signalsmith Audio / Geraint Luff, pinned unmodified 0BSD kernel. Its sole
    // channel state vector is constructed only in prepare; reset is fixed order.
    std::optional<signalsmith::hilbert::HilbertIIR<double>> hilbert;
    unsigned norm = 0;
    double c = 1, s = 0;
    void prepare(double sr) {
        hilbert.emplace(sr, 1);
        reset();
    }
    void reset() noexcept {
        if (hilbert)
            hilbert->reset();
        norm = 0;
        c = 1;
        s = 0;
    }
    float process(float x, double cd, double sd) noexcept {
        const auto analytic = (*hilbert)(clean(x));
        const double nc = c * cd - s * sd, ns = s * cd + c * sd;
        c = nc;
        s = ns;
        if (++norm >= 64) {
            norm = 0;
            const double amp = c * c + s * s;
            if (amp > 0) {
                const double inv = 1.0 / std::sqrt(amp);
                c *= inv;
                s *= inv;
            }
        }
        return clean(float(analytic.real() * c - analytic.imag() * s));
    }
};
struct Grain {
    bool active = false;
    double pos = 0;
    float speed = 1;
    unsigned life = 0, maxLife = 1;
};
double wrapPos(double p, std::size_t n) noexcept {
    if (!std::isfinite(p))
        return 0;
    const double d = double(n);
    p = std::fmod(p, d);
    if (p < 0)
        p += d;
    return p >= d ? 0 : p;
}
float readLinear(const std::vector<float> &b, double pos, std::size_t valid = SIZE_MAX) noexcept {
    if (b.empty())
        return 0;
    const auto n = b.size();
    pos = wrapPos(pos, n);
    const auto i = static_cast<std::size_t>(pos), j = (i + 1) % n;
    const float f = float(pos - double(i));
    const float a = i < valid ? b[i] : 0.f, c = j < valid ? b[j] : 0.f;
    return a + f * (c - a);
}
float saturate(float x) noexcept { // bounded quality repair for the reference rational
    if (!std::isfinite(x))
        return 0;
    x = std::clamp(x, -3.f, 3.f);
    const float x2 = x * x;
    return x * (27.f + x2) / (27.f + 9.f * x2);
}
} // namespace
struct Dusk::State {
    double sr = 48000;
    DuskSettings settings{};
    std::uint32_t seed = 1;
    std::array<std::vector<float>, 4> tank;
    std::array<unsigned, 4> taps{};
    unsigned write = 0, tankValid = 0;
    std::vector<float> history;
    unsigned historyWrite = 0, historyValid = 0;
    std::array<float, windowSize> window{};
    std::array<Grain, maxGrains> grains{};
    std::array<Shifter, 2> shifters{};
    Ramp feedback, grainMix, grainSize, haunt, shimmer, verbMix, panSpeed, panDepth, enable, shiftEnable,
        activity, panEnable;
    double feedbackTarget = 0, matrixFeedback = 0, matrixShimmer = 0, panPhase = 0;
    std::uint64_t rng = 1, sampleCounter = 0;
    unsigned quantumPos = 0;
    double spawnAccum = 0;
    bool asleep = false;
    unsigned rampFrames = 1;
    double cosDt = 1, sinDt = 0;
    void deriveTargets() noexcept {
        const double time = std::clamp(settings.values[0], 10.0, 5000.0);
        double mean = 0;
        for (auto tap : taps)
            mean += tap;
        mean /= 4;
        feedbackTarget = std::pow(.001, mean / (time * sr * .001));
        const double shim = settings.values[4] * .12, norm = std::hypot(feedbackTarget, 2 * shim),
                     scale = norm > 0 ? feedbackTarget / norm : 0;
        matrixFeedback = feedbackTarget * scale;
        matrixShimmer = shim * scale;
    }
    void resetRamps() noexcept {
        feedback.reset(matrixFeedback);
        grainMix.reset(settings.values[1]);
        grainSize.reset(settings.values[2]);
        haunt.reset(settings.values[3]);
        shimmer.reset(matrixShimmer);
        verbMix.reset(settings.values[5]);
        panSpeed.reset(settings.values[6]);
        panDepth.reset(settings.values[7]);
        enable.reset(settings.enabled ? 1. : 0.);
        shiftEnable.reset(settings.values[3] > 1 ? 1. : 0.);
        activity.reset(settings.values[1] >= .001 || settings.values[5] >= .001 ? 1. : 0.);
        panEnable.reset(settings.values[6] > .0001 ? 1. : 0.);
    }
    void clearAudio() noexcept {
        write = tankValid = historyWrite = historyValid = 0;
        grains = {};
        for (auto &s : shifters)
            s.reset();
        panPhase = 0;
        sampleCounter = 0;
        quantumPos = 0;
        spawnAccum = 0;
        rng = seed;
        asleep = !settings.enabled;
        resetRamps();
    }
    void prepare(double rate) {
        sr = rate;
        rampFrames = static_cast<unsigned>(std::ceil(.02 * sr));
        const double scale = sr / 48000.0;
        unsigned maxTap = 8;
        for (unsigned i = 0; i < 4; ++i) {
            taps[i] = std::max(8u, static_cast<unsigned>(std::floor(double(tapBase[i]) * scale)));
            maxTap = std::max(maxTap, taps[i]);
        }
        const auto ring = static_cast<std::size_t>(maxTap) + 4;
        for (auto &t : tank)
            t.assign(ring, 0.f);
        history.assign(static_cast<std::size_t>(std::ceil(3.0 * sr)), 0.f);
        for (auto &s : shifters)
            s.prepare(sr);
        for (unsigned i = 0; i < windowSize; ++i)
            window[i] = float(.5 * (1. - std::cos(2 * pi * double(i) / double(windowSize - 1))));
        deriveTargets();
        clearAudio();
    }
    double rand01() noexcept {
        rng ^= rng << 13;
        rng ^= rng >> 7;
        rng ^= rng << 17;
        return double(rng >> 11) / double(1ull << 53);
    }
    void spawn(double sizeNow) noexcept {
        if (grains.empty())
            return;
        const double chance = (.0005 * (44100.0 / sr)) / (sizeNow + .1);
        spawnAccum += chance * double(quantum);
        const auto whole = std::floor(spawnAccum);
        spawnAccum -= whole;
        const auto attempts = static_cast<unsigned>(std::min(double(maxGrains), whole));
        for (unsigned attempt = 0; attempt < attempts; ++attempt) {
            unsigned slot = maxGrains;
            for (unsigned i = 0; i < maxGrains; ++i)
                if (!grains[i].active) {
                    slot = i;
                    break;
                }
            if (slot == maxGrains)
                break;
            auto &g = grains[slot];
            const double offset = 100.0 + rand01() * (double(history.size()) * .8 * sizeNow);
            g.pos = wrapPos(double(historyWrite) - offset, history.size());
            const double life = (2000.0 + rand01() * 4000.0 * sizeNow) * sr / 48000.0;
            g.maxLife = static_cast<unsigned>(std::max(32.0, life));
            g.life = g.maxLife;
            g.speed = float(.5 + rand01());
            g.active = true;
        }
    }
    void process(float inL, float inR, float &outL, float &outR) noexcept {
        inL = clean(inL);
        inR = clean(inR);
        if (asleep && !settings.enabled) {
            outL = inL;
            outR = inR;
            return;
        }
        const double amount = enable.next();
        const double gm = grainMix.next(), gs = grainSize.next(), ha = haunt.next(), sh = shimmer.next(),
                     vm = verbMix.next(), ps = panSpeed.next(), pd = panDepth.next(), fb = feedback.next();
        const float inMono = (inL + inR) * .5f;
        const double active = activity.next(), panAmount = panEnable.next(), shifted = shiftEnable.next();
        const bool dryOnly = active == 0 && activity.target == 0;
        float wetBaseL = inL, wetBaseR = inR;
        if (!dryOnly) {
            if (++quantumPos >= quantum) {
                quantumPos = 0;
                if (gm > .001)
                    spawn(gs);
            }
            float grainOut = 0;
            if (gm > .001) {
                for (auto &g : grains)
                    if (g.active) {
                        const float s = readLinear(history, g.pos, historyValid);
                        const unsigned wi = std::min(
                            windowSize - 1u, static_cast<unsigned>((double(g.life) / double(g.maxLife)) *
                                                                   double(windowSize - 1)));
                        grainOut += s * window[wi];
                        g.pos = wrapPos(g.pos + g.speed, history.size());
                        if (!--g.life)
                            g.active = false;
                    }
                history[historyWrite] = std::isfinite(inMono) ? inMono : 0.f;
                if (++historyWrite >= history.size())
                    historyWrite = 0;
                if (historyValid < history.size())
                    ++historyValid;
            }
            float wet = inMono + grainOut * float(gm);
            float l = wet * .5f, r = wet * .5f;
            if (shifted > 0 || shiftEnable.remaining) {
                if ((sampleCounter & 31) == 0 || sampleCounter == 0) {
                    const double dt = 2 * pi * ha / sr;
                    cosDt = std::cos(dt);
                    sinDt = std::sin(dt);
                }
                const float a = shifters[0].process(l, cosDt, sinDt),
                            b = shifters[1].process(r, cosDt, sinDt);
                l = float(l + shifted * (a - l));
                r = float(r + shifted * (b - r));
            }
            const float dO0 = readLinear(tank[0], double(write) - double(taps[0]), tankValid);
            const float dO1 = readLinear(tank[1], double(write) - double(taps[1]), tankValid);
            const float dO2 = readLinear(tank[2], double(write) - double(taps[2]), tankValid);
            const float dO3 = readLinear(tank[3], double(write) - double(taps[3]), tankValid);
            const float s0 = dO0 + dO1 + dO2 + dO3, s1 = -dO0 + dO1 - dO2 + dO3, s2 = -dO0 - dO1 + dO2 + dO3,
                        s3 = dO0 - dO1 - dO2 + dO3;
            // Cached coefficient endpoints have matrix gain hypot(f,2*shim)<1.
            // Their common-duration linear ramps stay inside that convex stable bound.
            const float shim = float(sh), f = float(fb);
            const float t0 = l + s0 * f * .5f + s3 * shim, t1 = r + s1 * f * .5f + s2 * shim,
                        t2 = l + s2 * f * .5f - s1 * shim, t3 = r + s3 * f * .5f - s0 * shim;
            const float d0 = saturate(t0), d1 = saturate(t1), d2 = saturate(t2), d3 = saturate(t3);
            tank[0][write] = d0;
            tank[1][write] = d1;
            tank[2][write] = d2;
            tank[3][write] = d3;
            if (++write >= tank[0].size())
                write = 0;
            if (tankValid < tank[0].size())
                ++tankValid;
            const float verbL = dO0 + dO2, verbR = dO1 + dO3;
            wetBaseL = inMono * (1.f - float(vm)) + verbL * float(vm);
            wetBaseR = inMono * (1.f - float(vm)) + verbR * float(vm);
            wetBaseL = float(inL + active * (wetBaseL - inL));
            wetBaseR = float(inR + active * (wetBaseR - inR));
        }
        float pan = 0;
        if (panAmount > 0 || panEnable.target > 0) {
            panPhase += 2 * pi * ps / sr;
            if (panPhase > 2 * pi)
                panPhase -= 2 * pi;
            pan = float(pd * std::sin(panPhase) * panAmount);
        } else
            panPhase = 0;
        // StereoPanner's stereo law: center is exact unity, either hard pan folds
        // both channels into that side rather than discarding the other channel.
        const double angle = (pan <= 0 ? double(pan) + 1 : double(pan)) * pi * .5;
        const float pannedL = pan == 0  ? wetBaseL
                              : pan < 0 ? float(wetBaseL + wetBaseR * std::cos(angle))
                                        : float(wetBaseL * std::cos(angle));
        const float pannedR = pan == 0  ? wetBaseR
                              : pan < 0 ? float(wetBaseR * std::sin(angle))
                                        : float(wetBaseR + wetBaseL * std::sin(angle));
        outL = float(double(inL) + (double(pannedL) - double(inL)) * amount);
        outR = float(double(inR) + (double(pannedR) - double(inR)) * amount);
        ++sampleCounter;
        if (!settings.enabled && enable.value == 0)
            clearAudio();
    }
};
Dusk::Dusk() noexcept = default;
Dusk::~Dusk() = default;
bool Dusk::prepare(double rate, const DuskSettings &s, std::uint32_t seed,
                   const std::atomic<bool> *cancelled) noexcept {
    if (!std::isfinite(rate) || rate < 8000 || rate > 384000 || !validDuskSettings(s) ||
        (cancelled && cancelled->load(std::memory_order_acquire)))
        return false;
    try {
        auto next = std::make_unique<State>();
        next->settings = s;
        next->seed = seed ? seed : 1;
        next->prepare(rate);
        if (cancelled && cancelled->load(std::memory_order_acquire))
            return false;
        state = std::move(next);
        return true;
    } catch (const std::bad_alloc &) {
        return false;
    }
}
bool Dusk::set(const DuskSettings &s) noexcept {
    if (!state || !validDuskSettings(s))
        return false;
    const auto previous = state->settings;
    state->settings = s;
    if (previous.values[0] != s.values[0] || previous.values[4] != s.values[4]) {
        state->deriveTargets();
        state->feedback.set(state->matrixFeedback, state->rampFrames);
        state->shimmer.set(state->matrixShimmer, state->rampFrames);
    }
    if (previous.values[1] != s.values[1])
        state->grainMix.set(s.values[1], state->rampFrames);
    if (previous.values[2] != s.values[2])
        state->grainSize.set(s.values[2], state->rampFrames);
    if (previous.values[3] != s.values[3]) {
        state->haunt.set(s.values[3], state->rampFrames);
        state->shiftEnable.set(s.values[3] > 1 ? 1. : 0., state->rampFrames);
    }
    if (previous.values[5] != s.values[5])
        state->verbMix.set(s.values[5], state->rampFrames);
    if (previous.values[1] != s.values[1] || previous.values[5] != s.values[5])
        state->activity.set(s.values[1] >= .001 || s.values[5] >= .001 ? 1. : 0., state->rampFrames);
    if (previous.values[6] != s.values[6])
        state->panSpeed.set(s.values[6], state->rampFrames);
    if (previous.values[6] != s.values[6])
        state->panEnable.set(s.values[6] > .0001 ? 1. : 0., state->rampFrames);
    if (previous.values[7] != s.values[7])
        state->panDepth.set(s.values[7], state->rampFrames);
    if (previous.enabled != s.enabled) {
        if (s.enabled && state->asleep) {
            state->clearAudio();
            state->enable.reset(0);
            state->asleep = false;
        }
        state->enable.set(s.enabled ? 1. : 0., state->rampFrames);
    }
    return true;
}
bool Dusk::process(std::span<const float> left, std::span<const float> right, std::span<float> outLeft,
                   std::span<float> outRight) noexcept {
    if (left.size() != right.size() || left.size() != outLeft.size() || left.size() != outRight.size())
        return false;
    for (std::size_t i = 0; i < left.size(); ++i) {
        const float il = clean(left[i]), ir = clean(right[i]);
        float l = il, r = ir;
        if (state)
            state->process(il, ir, l, r);
        outLeft[i] = clean(l);
        outRight[i] = clean(r);
    }
    return true;
}
void Dusk::reset() noexcept {
    if (state)
        state->clearAudio();
}
const DuskSettings &Dusk::settings() const noexcept {
    static const DuskSettings empty{};
    return state ? state->settings : empty;
}
double Dusk::sampleRate() const noexcept { return state ? state->sr : 0; }
std::size_t Dusk::preparationBytes(double rate, const DuskSettings &) noexcept {
    if (!std::isfinite(rate) || rate < 8000 || rate > 384000)
        return 0;
    unsigned maxTap = 8;
    const double scale = rate / 48000.0;
    for (unsigned t : tapBase)
        maxTap = std::max(maxTap, static_cast<unsigned>(std::floor(double(t) * scale)));
    return (std::size_t(maxTap + 4) * 4 + std::size_t(std::ceil(3.0 * rate)) + windowSize) * sizeof(float) +
           sizeof(State) + 4096;
}
} // namespace aion
