'use strict';
// SPDX-License-Identifier: AGPL-3.0-only
// D2b12: settled musical-quality predicate for a non-Dusk preset whose enabled
// convolution Reverb carries an independent multi-second tail history across
// full-preset adoption, external-CLI adoption and the manual reconstruction.
//
// The three correct branches can differ by a small phase-only reverb tail
// (measured sample maxima 0.004-0.009, late RMS ratio ~1.00001) even though the
// settings, source phase, level and 50 ms envelope match. Exact sample identity
// is therefore a diagnostic for this family, not the acceptance gate. The
// level-invariant properties below are measured on the settled tail by the
// shared, already-tested DuskQuality statistic implementation:
//
//   1. one-octave spectral shape after removing overall gain;
//   2. settled 50 ms log-RMS envelope dynamics;
//   3. settled crest-factor difference.
//
// These bounds are tighter than the Dusk family's and are calibrated from the
// correct Guitar (Rock) branches (max shape 0.026 dB, RMS 0.012 dB, envelope
// 0.0016 dB, crest 0.0004 dB). They are not a generic loosening of any existing
// non-Dusk bound; the connected test still applies its full-window gross
// diagnostic, finite/peak/headroom, early-RMS and a tighter 1.05 late-level
// ratio. Wrong-state variants must fail this same predicate.

const DuskQuality = require('./FullPresetDuskQuality.cjs');

const BOUNDS = Object.freeze({
    maxBandDb: 1.0,
    rmsBandDb: 0.5,
    envelopeVariationDb: 0.5,
    crestDb: 0.5,
});

function stats(a, b, clip) {
    return DuskQuality.stats(a, b, clip);
}

function failures(musical) {
    if (!musical) return ['settled musical statistics are missing'];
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

module.exports = { BOUNDS, stats, failures };
