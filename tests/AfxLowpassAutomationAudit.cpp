// SPDX-License-Identifier: AGPL-3.0-only
// Retained independent D3.1 sound-quality regression. Compile with C++20 and -I
// source. It failed the original D3 implementation at 2d577f3 and must pass the
// repaired TPT SVF kernel.
#include "core/AfxKernel.h"
#include <algorithm>
#include <cmath>
#include <iostream>

int main() {
    bool failed = false;
    for (unsigned mode = 0; mode < 4; ++mode) {
        aion::afx::StereoLowpassKernel kernel;
        kernel.prepare(48000.0);
        kernel.configure(20.0f, 20000.0f, 0.5f, 10.0f);
        kernel.setTargets(mode == 1 || mode == 3 ? 20000.0f : 20.0f, 0.707f);
        kernel.reset();
        double inputPeak = 0, outputPeak = 0, maximumStep = 0;
        float previous = 0;
        unsigned peakFrame = 0;
        for (unsigned n = 0; n < 96000; ++n) {
            if (mode == 2 && n % 1920 == 0)
                kernel.setTargets((n / 1920) % 2 ? 20000.0f : 20.0f, 0.707f);
            if (mode == 3 && n == 4800) kernel.setTargets(20.0f, 0.707f);
            float left = n < 24000
                ? static_cast<float>(0.1 * std::sin(n * 0.31) + 0.03 * std::cos(n * 0.11)) : 0;
            float right = 0;
            inputPeak = std::max(inputPeak, std::abs(double(left)));
            kernel.process(left, right);
            if (!std::isfinite(left) || right != 0) failed = true;
            if (std::abs(double(left)) > outputPeak) {
                outputPeak = std::abs(double(left));
                peakFrame = n;
            }
            maximumStep = std::max(maximumStep, std::abs(double(left) - previous));
            previous = left;
        }
        const char* names[] = {"static-low", "static-high", "alternating-40ms", "one-downward-edit"};
        std::cout << names[mode] << " inputPeak=" << inputPeak << " outputPeak=" << outputPeak
                  << " maxStep=" << maximumStep << " peakFrame=" << peakFrame << '\n';
        // This deterministic non-resonant, low-level input has >17 dB headroom.
        // A live edit must not consume all that headroom and drive the Engine's
        // full-scale clamp. This is a sound-quality bound, not an old-PCM oracle.
        if (inputPeak > 0.131 || outputPeak >= 1.0) failed = true;
    }
    if (failed) std::cerr << "FAIL: low-pass editing creates a full-scale burst from a quiet non-resonant signal\n";
    return failed ? 1 : 0;
}
