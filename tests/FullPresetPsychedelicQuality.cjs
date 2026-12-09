'use strict';
// SPDX-License-Identifier: AGPL-3.0-only
// D2b13: connected musical acceptance for Guitar (Psychedelic).
//
// The record runs ZigZ -> Delay -> Reverb with free-running LFO/echo/tail state.
// A capture that starts a few milliseconds apart legitimately reaches the same
// settings at a different modulation/tail phase; the owner sound-quality policy
// explicitly does not require sample-for-sample phase identity. Exact native
// mapping is already proven separately at 1e-6 through the public full-preset
// transaction and independent manual oracle. The connected branches therefore
// use phase-insensitive criteria:
//
//   1. overall and settled level agreement (a wrong chain/gain changes both);
//   2. 50 ms envelope-dynamics agreement (compression/leveling changes it);
//   3. crest-factor agreement (heavy compression cannot hide behind RMS);
//   4. a gross octave-band shape guard. It is deliberately wider than the
//      phase-aligned Rock/Acoustic bounds because ZigZ/Delay phase can move a
//      short settled spectrum by a few dB; it still rejects wrong-effect states.
//
// Stereo width/route is gated separately by FullPresetStereoQuality.cjs, and the
// wrong-state negatives must fail this same combined predicate.

const DuskQuality = require('./FullPresetDuskQuality.cjs');

const BOUNDS = Object.freeze({
    overallLevelRatio: 1.1,
    lateLevelRatio: 1.1,
    maxBandDb: 4.0,
    rmsBandDb: 2.0,
    envelopeVariationDb: 0.2,
    crestDb: 1.0,
});

function stats(a, b, clip) {
    const musical = DuskQuality.stats(a, b, clip);
    const { start, end, lateStart } = DuskQuality.settledWindow(a, b, clip);
    let energyA = 0, energyB = 0, lateA = 0, lateB = 0;
    for (let p = start; p < end; ++p) {
        const ia = p - a.sourceAtStart, ib = p - b.sourceAtStart;
        energyA += a.left[ia] * a.left[ia] + a.right[ia] * a.right[ia];
        energyB += b.left[ib] * b.left[ib] + b.right[ib] * b.right[ib];
        if (p >= lateStart) {
            lateA += a.left[ia] * a.left[ia] + a.right[ia] * a.right[ia];
            lateB += b.left[ib] * b.left[ib] + b.right[ib] * b.right[ib];
        }
    }
    const rmsA = Math.sqrt(energyA / (2 * (end - start)) + 1e-30);
    const rmsB = Math.sqrt(energyB / (2 * (end - start)) + 1e-30);
    const lateRmsA = Math.sqrt(lateA / (2 * (end - lateStart)) + 1e-30);
    const lateRmsB = Math.sqrt(lateB / (2 * (end - lateStart)) + 1e-30);
    return { ...musical, overallRmsA: rmsA, overallRmsB: rmsB,
        overallLevelRatio: Math.max(rmsA, rmsB) / Math.min(rmsA, rmsB),
        lateLevelRatio: Math.max(lateRmsA, lateRmsB) / Math.min(lateRmsA, lateRmsB) };
}

function failures(measured) {
    if (!measured) return ['psychedelic settled statistics are missing'];
    const out = [];
    if (!(measured.overallLevelRatio <= BOUNDS.overallLevelRatio))
        out.push('overall level ratio ' + measured.overallLevelRatio);
    if (!(measured.lateLevelRatio <= BOUNDS.lateLevelRatio))
        out.push('late level ratio ' + measured.lateLevelRatio);
    if (!(measured.maxBandDb <= BOUNDS.maxBandDb))
        out.push('gross octave-band shape ' + measured.maxBandDb + ' dB');
    if (!(measured.rmsBandDb <= BOUNDS.rmsBandDb))
        out.push('gross octave-band RMS ' + measured.rmsBandDb + ' dB');
    if (!(measured.envelopeVariationDb <= BOUNDS.envelopeVariationDb))
        out.push('envelope-dynamics difference ' + measured.envelopeVariationDb + ' dB');
    if (!(measured.crestDb <= BOUNDS.crestDb))
        out.push('crest-factor difference ' + measured.crestDb + ' dB');
    return out;
}

module.exports = { BOUNDS, stats, failures };
