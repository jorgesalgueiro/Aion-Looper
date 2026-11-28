// SPDX-License-Identifier: AGPL-3.0-only
#include "core/Engine.h"
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <thread>
static thread_local bool watch = false;
static unsigned heap = 0;
void *operator new(std::size_t n) {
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
static void check(bool b, const char *why) {
    if (!b) {
        std::cerr << why << '\n';
        std::exit(1);
    }
}
using namespace aion;
static void run(double rate, unsigned block) {
    auto a = std::make_unique<Engine>(), b = std::make_unique<Engine>();
    for (auto *e : {a.get(), b.get()}) {
        e->prepare(rate, 16384);
        e->setMonitoring(false);
        e->setAutoPlay(false);
        e->enableDuskMidi(true);
        check(e->enqueue({0, 1}) && e->enqueueLoop({LoopAction::record, 0, 1, e->generation()}),
              "paired capture");
    }
    MidiSettings bindings;
    bindings.enabled = true;
    for (unsigned p = 0; p < 8; ++p)
        bindings.bindings[MidiSettings::duskBase + p] = midiBinding(2, 40 + p);
    check(b->configureMidi(bindings), "bindings");
    std::array<float, 128> al{}, ar{}, bl{}, br{};
    float *ac[]{al.data(), ar.data()}, *bc[]{bl.data(), br.data()};
    double signal = 0;
    unsigned stage = 99;
    auto render = [&](bool capture = false, std::span<const MidiEvent> events = {}, bool compare = true) {
        const auto clock = a->clock();
        for (unsigned i = 0; i < block; ++i) {
            al[i] = bl[i] = capture ? float(.12 * std::sin((clock + i) * .071)) : 0;
            ar[i] = br[i] = capture ? float(.08 * std::cos((clock + i) * .039)) : 0;
        }
        watch = true;
        a->process(ac, 2, block, {}, true);
        b->process(bc, 2, block, events, true);
        watch = false;
        check(!heap, "zero callback heap");
        if (compare)
            for (unsigned i = 0; i < block; ++i) {
                signal = std::max(signal, std::abs(double(al[i])));
                if (std::abs(al[i] - bl[i]) > 1e-6 || std::abs(ar[i] - br[i]) > 1e-6)
                    std::cerr << "rate=" << rate << " block=" << block << " stage=" << stage
                              << " clock=" << clock << " sample=" << i << " L=" << al[i] << '/' << bl[i]
                              << " rev=" << a->inspectAudioThread().track.duskSettingsRevision << '/'
                              << b->inspectAudioThread().track.duskSettingsRevision << '\n';
                check(std::abs(al[i] - bl[i]) <= 1e-6 && std::abs(ar[i] - br[i]) <= 1e-6,
                      "sample-offset mapped/learned stereo PCM equals ordinary command");
            }
    };
    for (unsigned n = 0; n < 4096 / block; ++n)
        render(true);
    for (auto *e : {a.get(), b.get()})
        check(e->enqueueLoop({LoopAction::finish, 0, 2, e->generation()}), "finish");
    for (unsigned n = 0; n < 5000; ++n) {
        render(false, {}, false);
        if (a->inspectAudioThread().track.state == LoopState::stopped &&
            b->inspectAudioThread().track.state == LoopState::stopped)
            break;
        check(n < 4999, "finalization");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    for (auto *e : {a.get(), b.get()}) {
        LoopCommand c{LoopAction::dusk, 0, 3, e->generation()};
        c.dusk.enabled = true;
        c.duskCheckEpoch = false;
        check(e->enqueueLoop(c) && e->enqueueLoop({LoopAction::play, 0, 4, e->generation()}),
              "enable and play");
    }
    render();
    unsigned receipt = 10;
    for (bool learn : {false, true})
        for (unsigned p = 0; p < 8; ++p) {
            stage = p + (learn ? 8 : 0);
            const unsigned offset = p % 3 == 0 ? 0 : p % 3 == 1 ? 17 : block - 1, cc = learn ? 85 : 40;
            if (learn) {
                bindings.bindings[MidiSettings::duskBase + p] = 0;
                bindings.learnTarget = static_cast<int>(MidiSettings::duskBase + p);
                bindings.learnGeneration = b->generation();
                ++bindings.learnToken;
                check(b->configureMidi(bindings), "learn config");
            }
            LoopCommand c{LoopAction::dusk, 0, receipt++, a->generation()};
            c.frame = a->clock() + offset;
            c.dusk = a->inspectAudioThread().track.dusk;
            check(setDuskControl(c.dusk, p, duskMidiValue(p, cc)), "mapped parameter");
            c.duskMask = static_cast<std::uint16_t>(1u << p);
            c.duskCheckEpoch = false;
            check(a->enqueueLoop(c), "scheduled command");
            std::array<MidiEvent, 2> events{
                {{0, 177, static_cast<std::uint8_t>(40 + p), 0, 3},
                 {offset, 177, static_cast<std::uint8_t>(40 + p), static_cast<std::uint8_t>(cc), 3}}};
            render(false, std::span(events).subspan(learn ? 0 : 1));
            for (unsigned n = 0; n < static_cast<unsigned>(rate * .04) / block + 2; ++n)
                render();
            check(a->inspectAudioThread().track.dusk == b->inspectAudioThread().track.dusk,
                  "exact audio-owned values");
            // The standalone message owner consumes captured Learn results even without
            // an editor. Model that bounded consumer; eight unattended learns fill the
            // deliberately seven-entry queue and correctly reject the eighth capture.
            MidiLearnResult learned;
            while (b->popMidiLearn(learned)) {
            }
        }
    check(signal > .001, "audible nonzero PCM compared");
    b->enableDuskMidi(false);
    const auto old = b->inspectAudioThread().track.dusk;
    const MidiEvent event{17, 177, 40, 0, 3};
    render(false, {&event, 1});
    check(b->inspectAudioThread().track.dusk == old, "restore fencing rejects MIDI");
    std::cout << "PASS Dusk MIDI PCM " << rate << '/' << block
              << " all eight controls/mapped/learned/offsets; zero callback heap\n";
}
int main() {
    for (double rate : {8000., 48000.})
        for (unsigned block : {64u, 128u})
            run(rate, block);
}
