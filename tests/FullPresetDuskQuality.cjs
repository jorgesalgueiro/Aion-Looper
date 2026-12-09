'use strict';
// SPDX-License-Identifier: AGPL-3.0-only
// D2b11.1: history-tolerant musical correctness predicate for Dusk-active
// connected full presets.
//
// Dusk keeps a multi-second grain/input history, so a state-restored manual
// branch and two full-preset adoptions legitimately differ sample-for-sample.
// Exact waveform identity is not a product requirement (owner sound-quality
// priority). This module replaces only that forced sample fidelity with three
// level-invariant properties measured on the settled tail of two source-aligned
// stereo captures:
//
//   1. one-octave spectral shape - what the EQ shelf/cuts, Reverb damp and Dusk
//      shimmer/grain do to the source. A quiet or equal-loudness wrong chain
//      still has the wrong tone.
//   2. 50 ms log-RMS envelope dynamics - the amplitude of the settled level
//      movement matches. Heavy compression or leveling shrinks it; an
//      independent Dusk grain history only changes its phase, so correlation is
//      recorded as a diagnostic and not used as a bound.
//   3. crest-factor agreement - heavy compression cannot hide behind an equal
//      RMS once settled peaks are compared.
//
// The sample maximum and earlier envelope diagnostics remain in the connected
// test as honest historical diagnostics; they are not used as acceptance here.
// Level matching is a TEST-FIXTURE operation for negatives only. Product levels
// and positive branches are never normalized.

const assert = require('assert');

const BOUNDS = Object.freeze({
    lateLevelRatio: 1.05,
    maxBandDb: 2.0,
    rmsBandDb: 1.0,
    envelopeVariationDb: 1.0,
    crestDb: 1.0,
    minimumFrames: 48000,
});

// The synthetic program fundamentals are 440/610 Hz, so the analyzed tonal
// bands start at 250 Hz. Below that, Dusk's grain/shimmer modulation sidebands
// legitimately move with independently accumulated history even when the two
// branches carry identical settings; those sub-250 Hz bands are not a settings
// difference and are excluded from the tone bound.
const OCTAVE_EDGES = [250, 500, 1000, 2000, 4000, 8000, 16000];
const SAMPLE_RATE = 48000;
const FFT_SIZE = 2048;
const FFT_HOP = 1024;
const ENVELOPE_BLOCK = 2400; // 50 ms at 48 kHz
const SETTLED_TAIL = 100000;

function settledWindow(a, b, clip) {
    const start = Math.max(a.sourceAtStart, b.sourceAtStart);
    const end = Math.min(a.sourceAtStart + a.left.length, b.sourceAtStart + b.left.length, clip.length);
    assert(end - start > BOUNDS.minimumFrames, 'settled comparison needs at least one second of overlap');
    const lateOffset = Math.min(SETTLED_TAIL, Math.floor((end - start) * 0.6));
    return { start, end, lateStart: start + lateOffset, frames: end - start - lateOffset };
}

function fftInPlace(re, im) {
    const n = re.length;
    for (let i = 1, j = 0; i < n; ++i) {
        let bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            let t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    for (let size = 2; size <= n; size <<= 1) {
        const angle = -2 * Math.PI / size, wr = Math.cos(angle), wi = Math.sin(angle);
        for (let base = 0; base < n; base += size) {
            let cr = 1, ci = 0;
            for (let k = 0; k < size / 2; ++k) {
                const ar = re[base + k], ai = im[base + k];
                const br = re[base + k + size / 2] * cr - im[base + k + size / 2] * ci;
                const bi = re[base + k + size / 2] * ci + im[base + k + size / 2] * cr;
                re[base + k] = ar + br; im[base + k] = ai + bi;
                re[base + k + size / 2] = ar - br; im[base + k + size / 2] = ai - bi;
                const next = cr * wr - ci * wi;
                ci = cr * wi + ci * wr; cr = next;
            }
        }
    }
}

function bandPowers(data, offset, frames) {
    const power = new Float64Array(FFT_SIZE / 2 + 1), hann = new Float64Array(FFT_SIZE);
    for (let i = 0; i < FFT_SIZE; ++i) hann[i] = 0.5 - 0.5 * Math.cos(2 * Math.PI * i / FFT_SIZE);
    let blocks = 0;
    for (let p = offset; p + FFT_SIZE <= offset + frames; p += FFT_HOP) {
        const re = new Float64Array(FFT_SIZE), im = new Float64Array(FFT_SIZE);
        for (let i = 0; i < FFT_SIZE; ++i) {
            const index = p - data.sourceAtStart + i;
            re[i] = (data.left[index] + data.right[index]) * 0.5 * hann[i];
        }
        fftInPlace(re, im);
        for (let k = 1; k <= FFT_SIZE / 2; ++k) power[k] += re[k] * re[k] + im[k] * im[k];
        ++blocks;
    }
    assert(blocks >= 8, 'settled spectrum needs enough 2048-frame blocks');
    const bands = [];
    for (let b = 0; b + 1 < OCTAVE_EDGES.length; ++b) {
        const first = Math.max(1, Math.round(OCTAVE_EDGES[b] * FFT_SIZE / SAMPLE_RATE));
        const last = Math.max(first + 1, Math.round(OCTAVE_EDGES[b + 1] * FFT_SIZE / SAMPLE_RATE));
        let energy = 0;
        for (let k = first; k < last && k <= FFT_SIZE / 2; ++k) energy += power[k];
        bands.push(energy / blocks);
    }
    return bands;
}

function settledEnvelope(data, offset, frames) {
    const out = [];
    for (let p = offset; p + ENVELOPE_BLOCK <= offset + frames; p += ENVELOPE_BLOCK) {
        let energy = 0;
        for (let i = 0; i < ENVELOPE_BLOCK; ++i) {
            const index = p - data.sourceAtStart + i;
            energy += data.left[index] * data.left[index] + data.right[index] * data.right[index];
        }
        out.push(Math.sqrt(energy / (ENVELOPE_BLOCK * 2)) + 1e-12);
    }
    return out;
}

function crestDb(data, offset, frames) {
    let peak = 0, energy = 0;
    for (let p = offset; p < offset + frames; ++p) {
        const index = p - data.sourceAtStart;
        peak = Math.max(peak, Math.abs(data.left[index]), Math.abs(data.right[index]));
        energy += data.left[index] * data.left[index] + data.right[index] * data.right[index];
    }
    return 20 * Math.log10(peak / (Math.sqrt(energy / (2 * frames)) + 1e-12) + 1e-12);
}

function stats(a, b, clip) {
    const { lateStart, frames } = settledWindow(a, b, clip);
    const bandsA = bandPowers(a, lateStart, frames), bandsB = bandPowers(b, lateStart, frames);
    const totalA = bandsA.reduce((sum, value) => sum + value, 0);
    const totalB = bandsB.reduce((sum, value) => sum + value, 0);
    assert(totalA > 0 && totalB > 0, 'settled spectrum has nonzero band energy on both sides');
    const shape = bandsA.map((value, index) =>
        10 * Math.log10(value / totalA + 1e-30) - 10 * Math.log10(bandsB[index] / totalB + 1e-30));
    // Removing the mean makes this a TONE comparison; the connected test still
    // applies the separate real late-level bound to positive branches.
    const mean = shape.reduce((sum, value) => sum + value, 0) / shape.length;
    const centered = shape.map(value => value - mean);
    const envelopeA = settledEnvelope(a, lateStart, frames);
    const envelopeB = settledEnvelope(b, lateStart, frames);
    const envelopeFrames = Math.min(envelopeA.length, envelopeB.length);
    assert(envelopeFrames >= 8, 'settled envelope needs enough 50 ms blocks');
    const logA = envelopeA.slice(0, envelopeFrames).map(value => Math.log(value));
    const logB = envelopeB.slice(0, envelopeFrames).map(value => Math.log(value));
    const meanA = logA.reduce((sum, value) => sum + value, 0) / envelopeFrames;
    const meanB = logB.reduce((sum, value) => sum + value, 0) / envelopeFrames;
    let covariance = 0, varianceA = 0, varianceB = 0;
    for (let i = 0; i < envelopeFrames; ++i) {
        const x = logA[i] - meanA, y = logB[i] - meanB;
        covariance += x * y; varianceA += x * x; varianceB += y * y;
    }
    return { frames,
        maxBandDb: Math.max(...centered.map(Math.abs)),
        rmsBandDb: Math.sqrt(centered.reduce((sum, value) => sum + value * value, 0) / centered.length),
        bandDb: centered,
        // Diagnostic only: independent Dusk grain history can put the 50 ms
        // envelope modulation out of phase, so a correlation is not an
        // acceptance property.
        envelopeCorr: covariance / Math.sqrt((varianceA + 1e-30) * (varianceB + 1e-30)),
        envelopeFrames,
        // Phase-insensitive dynamics: the amplitude of the settled 50 ms level
        // movement. Heavy compression shrinks it; a different grain history of
        // the same settings does not.
        envelopeVariationDb: Math.abs(
            Math.sqrt(varianceA / envelopeFrames) - Math.sqrt(varianceB / envelopeFrames)) * 8.685889638065035,
        crestDb: Math.abs(crestDb(a, lateStart, frames) - crestDb(b, lateStart, frames)) };
}

// Level match for TEST-FIXTURE negatives at equal settled RMS. Never call this
// on a positive/product branch: it would delete the real loudness contract.
function matchSettledLevel(reference, capture, clip) {
    const { lateStart, frames } = settledWindow(reference, capture, clip);
    const energy = data => {
        let sum = 0;
        for (let p = lateStart; p < lateStart + frames; ++p) {
            const index = p - data.sourceAtStart;
            sum += data.left[index] * data.left[index] + data.right[index] * data.right[index];
        }
        return sum;
    };
    const gain = Math.sqrt(energy(reference) / (energy(capture) + 1e-30));
    assert(Number.isFinite(gain) && gain > 0, 'test-only level match gain is finite');
    return { ...capture,
        left: capture.left.map(value => value * gain),
        right: capture.right.map(value => value * gain),
        levelMatchGain: gain };
}

function failures(musical) {
    assert(musical, 'Dusk-active acceptance requires settled musical stats');
    const out = [];
    if (!(musical.maxBandDb <= BOUNDS.maxBandDb))
        out.push('settled octave-band shape ' + musical.maxBandDb + ' dB');
    if (!(musical.rmsBandDb <= BOUNDS.rmsBandDb))
        out.push('settled octave-band RMS ' + musical.rmsBandDb + ' dB');
    if (!(musical.envelopeVariationDb <= BOUNDS.envelopeVariationDb))
        out.push('settled envelope-dynamics difference ' + musical.envelopeVariationDb + ' dB');
    if (!(musical.crestDb <= BOUNDS.crestDb))
        out.push('settled crest-factor difference ' + musical.crestDb + ' dB');
    return out;
}

module.exports = { BOUNDS, settledWindow, stats, matchSettledLevel, failures };
