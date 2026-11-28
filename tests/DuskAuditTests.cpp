// SPDX-License-Identifier: AGPL-3.0-only
#include "../source/core/Dusk.cpp"
#include "core/Engine.h"
#include <cstdlib>
#include <iostream>
#include <limits>
#include <thread>
// Track only the calling audio thread. Immutable capture finalization allocates
// on the worker concurrently; a process-global flag falsely counts that legal
// work as callback allocation. Other production PCM tests use this same scope.
static thread_local bool watch = false;
static unsigned heap = 0;
static int failCountdown = -1;
void *operator new(std::size_t n) {
    if (failCountdown >= 0 && failCountdown-- == 0)
        throw std::bad_alloc();
    if (watch)
        ++heap;
    if (auto p = std::malloc(n ? n : 1))
        return p;
    throw std::bad_alloc();
}
void *operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void *p) noexcept {
    if (watch && p)
        ++heap;
    std::free(p);
}
void operator delete[](void *p) noexcept { ::operator delete(p); }
void operator delete(void *p, std::size_t) noexcept { ::operator delete(p); }
void operator delete[](void *p, std::size_t) noexcept { ::operator delete(p); }
static void check(bool ok, const char *why) {
    if (!ok) {
        std::cerr << why << '\n';
        std::exit(1);
    }
}
namespace aion {
struct DuskAuditAccess {
    static void mark(Dusk &d) {
        d.state->history[19] = .375f;
        d.state->tank[0][11] = .625f;
    }
    static bool retained(const Dusk &d) {
        return d.state->history[19] == .375f && d.state->tank[0][11] == .625f;
    }
    static double feedback(const Dusk &d) { return d.state->feedbackTarget; }
    static double meanDelay(const Dusk &d) {
        double sum = 0;
        for (auto n : d.state->taps)
            sum += n;
        return sum / 4;
    }
};
} // namespace aion
int main(int argc, char **argv) {
    check(argc == 2, "CASE required");
    const std::string_view mode = argv[1];
    aion::DuskSettings s;
    s.enabled = true;
    if (mode == "dry") {
        s.values[1] = s.values[5] = s.values[6] = 0;
        aion::Dusk d;
        check(d.prepare(48000, s), "prepare dry");
        std::array<float, 64> l{}, r{}, ol{}, orr{};
        l.fill(.2f);
        r.fill(-.1f);
        watch = true;
        d.process(l, r, ol, orr);
        watch = false;
        check(ol == l && orr == r, "centered fully dry stereo must be exact unity");
    } else if (mode == "reset") {
        aion::Dusk d;
        check(d.prepare(384000, s), "prepare reset");
        aion::DuskAuditAccess::mark(d);
        watch = true;
        d.reset();
        watch = false;
        check(aion::DuskAuditAccess::retained(d),
              "audio reset must invalidate metadata without scanning histories");
        std::array<float, 128> z{}, l{}, r{};
        for (unsigned n = 0; n < 10000; ++n) {
            watch = true;
            d.process(z, z, l, r);
            watch = false;
            check(l == z && r == z, "lazy reset hides old PCM through history wrap");
        }
    } else if (mode == "rate") {
        for (double rate : {8000., 48000., 96000., 384000.}) {
            aion::Dusk d;
            check(d.prepare(rate, s), "prepare rate");
            const double expected =
                std::pow(.001, aion::DuskAuditAccess::meanDelay(d) / (s.values[0] * rate * .001));
            check(std::abs(aion::DuskAuditAccess::feedback(d) - expected) < 1e-12,
                  "Time feedback uses actual sample-rate-scaled tank delays");
        }
    } else if (mode == "clear") {
        auto bank = std::make_unique<aion::LoopBank>();
        bank->prepare(16384, 40, 8000);
        check(bank->setDusk(0, s, 1, 0, false), "enable K");
        check(bank->apply(aion::LoopAction::clear, 0), "clear K");
        check(bank->duskOwner(0)->settings() == bank->trackView(0).dusk,
              "DEL must align DSP and reset metadata");
    } else if (mode == "numeric") {
        for (bool enabled : {false, true}) {
            s.enabled = enabled;
            aion::Dusk d;
            check(d.prepare(8000, s), "prepare numeric");
            std::array<float, 64> l{}, r{}, ol{}, orr{};
            l.fill(std::numeric_limits<float>::max());
            r = l;
            watch = true;
            d.process(l, r, ol, orr);
            watch = false;
            for (unsigned i = 0; i < 64; ++i)
                check(std::isfinite(ol[i]) && std::isfinite(orr[i]) && std::abs(ol[i]) <= 1e6f &&
                          std::abs(orr[i]) <= 1e6f,
                      "extreme input remains finite/bounded before mono/filter history");
        }
    } else if (mode == "spectrum") {
        for (double rate : {44100., 48000., 96000.})
            for (double carrier : {200., 1000., 8000.}) {
                aion::Shifter sh;
                sh.prepare(rate);
                const double shift = carrier == 200 ? 100 : 300, cd = std::cos(2 * aion::pi * shift / rate),
                             sd = std::sin(2 * aion::pi * shift / rate);
                double ar = 0, ai = 0, br = 0, bi = 0;
                for (unsigned n = 0; n < static_cast<unsigned>(rate); ++n) {
                    const float out =
                        sh.process(float(.2 * std::sin(2 * aion::pi * carrier * n / rate)), cd, sd);
                    if (n >= static_cast<unsigned>(rate / 2)) {
                        const double p = 2 * aion::pi * n / rate;
                        ar += out * std::cos(p * (carrier + shift));
                        ai += out * std::sin(p * (carrier + shift));
                        br += out * std::cos(p * (carrier - shift));
                        bi += out * std::sin(p * (carrier - shift));
                    }
                }
                const double db =
                    20 * std::log10((std::hypot(ar, ai) + 1e-15) / (std::hypot(br, bi) + 1e-15));
                std::cout << rate << ' ' << carrier << " rejection=" << db << '\n';
                check(db >= 30, "Haunt image rejection >=30 dB across declared interior band");
            }
    } else if (mode == "stop") {
        for (unsigned block : {64u, 128u}) {
            auto e = std::make_unique<aion::Engine>();
            e->prepare(8000, 16384);
            e->setMonitoring(false);
            e->setAutoPlay(false);
            std::array<float, 128> l{}, r{};
            float *ch[]{l.data(), r.data()};
            auto pump = [&](bool input = false) {
                for (unsigned i = 0; i < block; ++i) {
                    l[i] = input ? float(.2 * std::sin((e->clock() + i) * .071)) : 0;
                    r[i] = input ? .1f : 0;
                }
                watch = true;
                e->process(ch, 2, block, {}, true);
                watch = false;
            };
            check(e->enqueue({0, 1}) && e->enqueueLoop({aion::LoopAction::record, 0, 1, e->generation()}),
                  "record");
            for (unsigned n = 0; n < 32; ++n)
                pump(true);
            check(e->enqueueLoop({aion::LoopAction::finish, 0, 2, e->generation()}), "finish");
            for (unsigned n = 0; n < 100; ++n)
                pump();
            aion::LoopCommand c{aion::LoopAction::dusk, 0, 3, e->generation()};
            c.dusk = s;
            c.duskCheckEpoch = false;
            check(e->enqueueLoop(c) && e->enqueueLoop({aion::LoopAction::play, 0, 4, e->generation()}),
                  "play wet");
            for (unsigned n = 0; n < 100; ++n)
                pump();
            check(e->enqueueLoop({aion::LoopAction::stopImmediate, 0, 5, e->generation()}), "stop");
            for (unsigned n = 0; n < 100; ++n)
                pump();
            for (unsigned i = 0; i < block; ++i)
                check(l[i] == 0 && r[i] == 0, "STOP must not leak K tail after source gate closes");
        }
    } else if (mode == "oom") {
        unsigned failed = 0;
        for (int n = 0; n < 24; ++n) {
            aion::Dusk d, oracle;
            check(d.prepare(8000, s) && oracle.prepare(8000, s), "OOM original graphs");
            failCountdown = n;
            const bool prepared = d.prepare(48000, s);
            failCountdown = -1;
            if (prepared)
                break;
            ++failed;
            check(d.sampleRate() == 8000, "failed preparation retains old rate/owner");
            std::array<float, 64> in{}, l{}, r{}, a{}, b{};
            in.fill(.1f);
            watch = true;
            d.process(in, in, l, r);
            oracle.process(in, in, a, b);
            watch = false;
            check(l == a && r == b, "every allocation failure preserves old PCM");
        }
        check(failed >= 8, "covered state, tank, history and Hilbert allocations");
    } else if (mode == "smooth") {
        s.values[1] = s.values[5] = s.values[6] = 0;
        aion::Dusk d;
        check(d.prepare(8000, s), "smooth prepare");
        float previous = .2f;
        for (unsigned n = 0; n < 3000; ++n) {
            if (n == 100)
                s.values[5] = .4;
            if (n == 500)
                s.values[5] = 0;
            if (n == 900)
                s.values[6] = 5;
            if (n == 1600)
                s.values[6] = 0;
            if (n == 1900)
                s.values[3] = 300;
            if (n == 2300)
                s.values[3] = 0;
            watch = true;
            check(d.set(s), "live settings");
            float il = .2f, ir = -.1f, l = 0, r = 0;
            d.process({&il, 1}, {&ir, 1}, {&l, 1}, {&r, 1});
            watch = false;
            check(std::abs(l - previous) < .01f, "dry/mono and pan-zero changes remain crossfaded");
            previous = l;
        }
    } else
        check(false, "unknown CASE");
    check(!heap, "audit callback heap operations");
    std::cout << "PASS Dusk audit " << mode << '\n';
}
