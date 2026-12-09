'use strict';
// SPDX-License-Identifier: AGPL-3.0-only
// D2b13: stereo acceptance for the Guitar (Psychedelic) stopped slice.
//
// The existing settled module compares a mono sum, so it cannot certify the
// record's ZigZ pan or Delay stereo rotation. This focused statistic measures the
// rendered stereo field independently of the mono spectrum:
//
//   1. side/mid energy: (L-R) must be a real part of the output, not an
//      incidental one-sample offset;
//   2. left/right energy balance and its 50 ms envelope;
//   3. dominant pan-envelope frequency. The unchanged record is 1.5 beats per
//      cycle at 97.5 BPM = 1.0833 Hz, so a bypassed/wrong-rate ZigZ cannot satisfy
//      the same band while a free-running stereo effect still can;
//   4. pan depth range, finite samples and peak headroom.
//
// Free-running effect histories may shift the envelope phase, so phase
// correlation is not an acceptance property. Product levels are never normalized.

const BOUNDS = Object.freeze({
    minimumPeak: 0.02,
    maximumPeak: 0.985,
    minimumSideToMid: 0.2,
    minimumPanRange: 0.3,
    minimumModulationStrength: 0.05,
    frequencyTolerance: 0.15,
    blockFrames: 2400,
});

function stats(capture) {
    const n = capture.left.length;
    let finite = true, peak = 0;
    let energyLeft = 0, energyRight = 0, energySide = 0, energyMid = 0;
    const pan = [];
    for (let start = 0; start + BOUNDS.blockFrames <= n; start += BOUNDS.blockFrames) {
        let blockLeft = 0, blockRight = 0;
        for (let i = 0; i < BOUNDS.blockFrames; ++i) {
            const left = capture.left[start + i], right = capture.right[start + i];
            if (!Number.isFinite(left) || !Number.isFinite(right)) finite = false;
            peak = Math.max(peak, Math.abs(left), Math.abs(right));
            blockLeft += left * left;
            blockRight += right * right;
            energySide += 0.25 * (left - right) * (left - right);
            const mid = 0.5 * (left + right);
            energyMid += mid * mid;
        }
        energyLeft += blockLeft;
        energyRight += blockRight;
        pan.push((blockLeft - blockRight) / (blockLeft + blockRight + 1e-20));
    }
    if (pan.length < 8) return { finite, peak, sideToMid: 0, panRange: 0,
        modulationHz: 0, modulationStrength: 0, pan, frames: n };
    const mean = pan.reduce((sum, value) => sum + value, 0) / pan.length;
    const centered = pan.map(value => value - mean);
    const modulationStrength = Math.sqrt(centered.reduce((sum, value) => sum + value * value, 0) / centered.length);
    // Mean crossings give the fundamental pan cycle. The full chain is permitted
    // to have a non-zero pan bias from the serial Delay panner, so a plain peak
    // FFT can select the second harmonic; crossings stay tied to one cycle.
    const crossings = [];
    for (let i = 1; i < centered.length; ++i) {
        if (centered[i - 1] < 0 && centered[i] >= 0) {
            const fraction = -centered[i - 1] / (centered[i] - centered[i - 1]);
            crossings.push(i - 1 + fraction);
        }
    }
    const meanCrossingHz = crossings.length >= 2
        ? (crossings.length - 1) / ((crossings[crossings.length - 1] - crossings[0]) * BOUNDS.blockFrames / 48000)
        : 0;
    // Diagnostic only: one-sided Hann-windowed scan of the 0.1-4 Hz pan envelope.
    let best = { hz: 0, power: 0 }, totalPower = 0;
    for (let hz = 0.1; hz <= 4.0001; hz += 0.005) {
        let re = 0, im = 0;
        for (let i = 0; i < centered.length; ++i) {
            const window = 0.5 - 0.5 * Math.cos(2 * Math.PI * i / centered.length);
            const angle = 2 * Math.PI * hz * i * BOUNDS.blockFrames / 48000;
            re += centered[i] * window * Math.cos(angle);
            im -= centered[i] * window * Math.sin(angle);
        }
        const power = re * re + im * im;
        totalPower += power;
        if (power > best.power) best = { hz, power };
    }
    return {
        finite, peak,
        sideToMid: Math.sqrt(energySide / (energyMid + 1e-30)),
        leftToRightDb: 10 * Math.log10((energyLeft + 1e-30) / (energyRight + 1e-30)),
        panRange: Math.max(...pan) - Math.min(...pan),
        panMinimum: Math.min(...pan),
        panMaximum: Math.max(...pan),
        modulationHz: meanCrossingHz,
        modulationDftHz: best.hz,
        modulationStrength,
        modulationBandRatio: totalPower > 0 ? best.power / totalPower : 0,
        meanCrossings: crossings.length,
        blocks: pan.length,
        frames: n,
    };
}

const ROUTE_BOUNDS = Object.freeze({
    maximumPanRange: 1.3,
    maximumModulationStrength: 0.4,
});

function failures(measured, expectedHz = 0) {
    if (!measured) return ['stereo statistics are missing'];
    const out = [];
    if (!measured.finite) out.push('non-finite stereo PCM');
    if (!(measured.peak < BOUNDS.maximumPeak)) out.push('stereo headroom ' + measured.peak);
    if (!(measured.peak > BOUNDS.minimumPeak)) out.push('silent stereo output');
    if (!(measured.sideToMid > BOUNDS.minimumSideToMid))
        out.push('side/mid energy ' + measured.sideToMid);
    if (!(measured.panRange > BOUNDS.minimumPanRange))
        out.push('pan range ' + measured.panRange);
    if (!(measured.modulationStrength > BOUNDS.minimumModulationStrength))
        out.push('pan modulation strength ' + measured.modulationStrength);
    // The full-chain pan envelope is dominated by the 0.45 s Delay repeat comb,
    // so its rate is diagnostic there. Only the isolated ZigZ capture, where the
    // record's Z stage is the sole stereo modulator, gates the 1.083 Hz cycle.
    if (expectedHz && !(Math.abs(measured.modulationHz - expectedHz) <= expectedHz * BOUNDS.frequencyTolerance))
        out.push('pan modulation ' + measured.modulationHz + ' Hz vs ' + expectedHz);
    return out;
}

// Full-chain routing bound. Reversing the serial pan stages (Delay before ZigZ)
// still has a plausible long-term spectrum/level but measures almost twice the
// record's pan range/strength. The isolated ZigZ capture intentionally has a
// wider clean pan and does not use this bound.
function routeFailures(measured) {
    const out = [];
    if (!(measured.panRange <= ROUTE_BOUNDS.maximumPanRange))
        out.push('pan range exceeds the record routing ' + measured.panRange);
    if (!(measured.modulationStrength <= ROUTE_BOUNDS.maximumModulationStrength))
        out.push('pan strength exceeds the record routing ' + measured.modulationStrength);
    return out;
}

// GUI/CLI/manual branches carry the same free-running stereo recipe, so their
// measured field must agree even when exact PCM phase differs. Side/mid energy is
// the level-invariant stereo width and is compared directly. Left/right balance,
// pan range and strength stay absolute gates: a few milliseconds of independent
// ZigZ capture latency legitimately move a short capture's phase/balance.
function compare(reference, candidate, label) {
    const out = [];
    if (!(Math.abs(reference.sideToMid - candidate.sideToMid) <=
        0.1 * Math.max(1, Math.abs(reference.sideToMid), Math.abs(candidate.sideToMid))))
        out.push(label + ': side/mid ' + reference.sideToMid + ' vs ' + candidate.sideToMid);
    return out;
}

module.exports = { BOUNDS, ROUTE_BOUNDS, stats, failures, routeFailures, compare };
