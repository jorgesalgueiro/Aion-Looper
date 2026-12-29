// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "../../third_party/audiofft/AudioFFT.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <span>
#include <vector>

namespace aion {

// One finite analysis window, then bounded additive synthesis. Prepare an idle
// instance on a worker. The render owner alone calls gate() and next().
// No borrowed audio, FFT workspace or plugin state survives preparation.
class SpectralDrone {
public:
    static constexpr std::size_t frames = 8192;
    static constexpr std::size_t capacity = 24;
    struct Stereo { float left, right; };

    // An empty right span means mono. Stereo channels share frequencies but
    // retain independent complex amplitudes, including opposite polarity.
    bool prepare(std::span<const float> left, std::span<const float> right, double rate) {
        *this = {};
        if (!std::isfinite(rate) || rate < 8000 || rate > 192000 ||
            left.size() != frames || (!right.empty() && right.size() != frames)) return false;
        audiofft::AudioFFT fft;
        fft.init(frames);
        constexpr auto bins = frames / 2 + 1;
        std::vector<float> input(frames), lr(bins), li(bins), rr(bins), ri(bins);
        const auto analyse = [&](std::span<const float> src, auto& re, auto& im) {
            double mean = 0;
            for (float x : src) {
                if (!std::isfinite(x) || std::abs(x) > 16) return false;
                mean += x;
            }
            mean /= frames;
            for (std::size_t i = 0; i < frames; ++i) {
                const double window = 0.5 - 0.5 * std::cos(tau * static_cast<double>(i) / frames);
                input[i] = static_cast<float>((src[i] - mean) * window);
            }
            fft.fft(input.data(), re.data(), im.data());
            return true;
        };
        if (!analyse(left, lr, li)) return false;
        if (right.empty()) { rr = lr; ri = li; }
        else if (!analyse(right, rr, ri)) return false;

        std::vector<double> magnitude(bins);
        for (std::size_t k = 1; k < bins; ++k)
            magnitude[k] = std::hypot(std::hypot(lr[k], li[k]), std::hypot(rr[k], ri[k]));
        const double strongest = *std::max_element(magnitude.begin(), magnitude.end());
        const double floor = std::max(strongest * 0.001, frames * 0.25e-6);
        for (std::size_t k = 1; k + 1 < bins; ++k) {
            const double a = magnitude[k-1], b = magnitude[k], c = magnitude[k+1];
            if (b < floor || b < a || b <= c) continue;
            // Hann three-bin interpolation keeps sustained tones off the FFT grid.
            const double bin = static_cast<double>(k) + 2.0 * (c - a) / (a + 2.0 * b + c);
            const double hz = bin * rate / frames;
            if (hz < 20 || hz > std::min(20000.0, rate * 0.49)) continue;
            std::size_t pos = 0;
            while (pos < count && partials[pos].strength >= b) ++pos;
            if (pos == capacity) continue;
            if (count < capacity) ++count;
            for (auto j = count - 1; j > pos; --j) partials[j] = partials[j-1];
            const double angle = tau * bin / frames;
            partials[pos] = {b, std::cos(angle), std::sin(angle), lr[k], li[k], rr[k], ri[k]};
        }
        if (!count) return false;
        // Bound each channel even when every partial lines up. Never boost
        // quiet recordings to the ceiling.
        double l = 0, r = 0;
        for (std::size_t i = 0; i < count; ++i) {
            const auto& p = partials[i];
            l += std::hypot(p.lr, p.li);
            r += std::hypot(p.rr, p.ri);
        }
        scale = std::min(4.0 / frames, 0.8 / std::max(l, r));
        ramp = 1.0 / std::round(rate * 0.01);
        return true;
    }

    void gate(bool on) noexcept { target = on && count ? 1.0 : 0.0; }
    Stereo next() noexcept {
        level = target > level ? std::min(target, level + ramp) : std::max(target, level - ramp);
        if (level == 0) return {};
        double l = 0, r = 0;
        for (std::size_t i = 0; i < count; ++i) {
            auto& p = partials[i];
            l += p.lr * p.x - p.li * p.y;
            r += p.rr * p.x - p.ri * p.y;
            const double x = p.x * p.cosine - p.y * p.sine;
            p.y = p.y * p.cosine + p.x * p.sine;
            p.x = x;
        }
        return {static_cast<float>(l * scale * level), static_cast<float>(r * scale * level)};
    }

private:
    static constexpr double tau = 2.0 * std::numbers::pi;
    struct Partial {
        double strength, cosine, sine, lr, li, rr, ri;
        double x = 1, y = 0;
    };
    std::array<Partial, capacity> partials{};
    std::size_t count = 0;
    double target = 0, level = 0, ramp = 0, scale = 0;
};

} // namespace aion
