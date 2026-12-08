'use strict';
// SPDX-License-Identifier: AGPL-3.0-only
// Focused failing-then-passing check for the shared STOP/CLEAR tail oracle.
// Synthetic captures only: no product PCM, GUI or audio device is involved.
const assert = require('assert');
const { expectedTail, mutateTail, tailFailures, sharedOutput } = require('./StopTailOracle.cjs');

const fadeFrames = 240;
const silenceFrames = 480;
const tailStart = 64;
// Long enough to represent the retained 100 ms adversarial fade (4,800 frames).
const frames = tailStart + 4800 + silenceFrames;
const context = {
    tailStart, fadeFrames, silenceFrames, sampleRate: 48000, master: 1.0,
    fromLeft: 0.71, fromRight: -0.37, tolerance: 1e-6
};

const base = (() => {
    const left = new Float32Array(frames);
    const right = new Float32Array(frames);
    for (let n = 0; n < tailStart; ++n) {
        left[n] = Math.fround(0.2 * Math.sin(n * 0.13));
        right[n] = Math.fround(-0.15 * Math.sin(n * 0.17));
    }
    left[tailStart - 1] = sharedOutput(context.fromLeft, context.master);
    right[tailStart - 1] = sharedOutput(context.fromRight, context.master);
    const tail = expectedTail(context);
    for (let k = 0; k < fadeFrames; ++k) { left[tailStart + k] = tail.left[k]; right[tailStart + k] = tail.right[k]; }
    return { left, right, frames };
})();

// The exact current acceptance oracle must accept the correct tail.
assert.deepStrictEqual(tailFailures(base, context), [], 'correct 5 ms owner fade is accepted');

// Reconstruct the retained circular predicate (lastNonzero plus "some" prior
// samples) to show why it cannot be the acceptance code: it accepts both broken
// tails that the per-sample oracle must reject.
const legacyCircularAccept = data => {
    let lastNonzero = -1;
    for (let n = 0; n < data.frames; ++n) {
        if (Math.max(Math.abs(data.left[n]), Math.abs(data.right[n])) > 1e-8) lastNonzero = n;
    }
    if (data.frames - (lastNonzero + 1) < 240) return false;
    let count = 0;
    for (let n = Math.max(0, lastNonzero - 239); n <= lastNonzero; ++n) {
        if (Math.max(Math.abs(data.left[n]), Math.abs(data.right[n])) > 1e-8) ++count;
    }
    return count > 0;
};

const rejected = [];
for (const mode of ['no-fade', 'wide-fade', 'late', 'wrong-owner', 'wrong-anchor', 'endpoint', 'resume']) {
    const mutant = mutateTail(base, context, mode);
    const failures = tailFailures(mutant, context);
    assert(failures.length > 0, mode + ' must be rejected by the per-sample oracle');
    rejected.push(mode);
    if (mode === 'no-fade' || mode === 'wide-fade') {
        assert(legacyCircularAccept(mutant), mode + ' was accepted by the retained circular predicate');
    }
    if (mode === 'no-fade') assert(failures.some(f => /differs from the 5 ms owner fade/.test(f)), 'no-fade reports the fade mismatch');
    if (mode === 'wide-fade') assert(failures.some(f => /differs from the 5 ms owner fade/.test(f)), '100 ms fade reports the fade mismatch');
    if (mode === 'endpoint') assert(failures.some(f => /not exact silence/.test(f)), 'endpoint reports non-zero last sample');
    if (mode === 'resume') assert(failures.some(f => /not silent/.test(f)), 'resume reports post-tail output');
    if (mode === 'wrong-anchor') assert(failures.some(f => /pinned wet owner/.test(f)), 'wrong anchor is named');
}

// The positive control rebuilt through mutateTail() must still pass.
assert.deepStrictEqual(tailFailures(mutateTail(base, context, 'correct'), context), [], 'rebuilt correct tail is accepted');
// Every sample is checked: a one-ulp-scale disturbance in the middle must fail.
const disturbed = mutateTail(base, context, 'correct');
disturbed.left[tailStart + 100] = Math.fround(disturbed.left[tailStart + 100] + 2e-6);
assert(tailFailures(disturbed, context).length > 0, 'a 2e-6 middle-tail error is rejected');
// The owner anchor is independently checked against the shared output law.
assert.strictEqual(base.left[tailStart - 1], sharedOutput(context.fromLeft, 1.0), 'anchor uses the shared output law');

console.log('PASS StopTailOracle: correct fade accepted; rejected ' + rejected.join('/') +
    '; retained circular predicate accepts no-fade and 100 ms fades; 2e-6 perturbation rejected');

// Corrupt numerical evidence must fail before comparisons: NaN makes ordinary
// abs(error)>tolerance comparisons false and otherwise silently looks valid.
for (const channel of ['left', 'right']) {
    for (const index of [0, tailStart - 1, tailStart + 100, tailStart + fadeFrames - 1,
        tailStart + fadeFrames, frames - 1]) {
        for (const value of [NaN, Infinity, -Infinity]) {
            const bad = mutateTail(base, context, 'correct');
            bad[channel][index] = value;
            assert(tailFailures(bad, context).length > 0,
                channel + ' non-finite sample at ' + index + ' must be rejected');
        }
    }
}
for (const channel of ['left', 'right']) {
    const bad = mutateTail(base, context, 'correct');
    bad[channel] = bad[channel].slice(0, tailStart);
    assert(tailFailures(bad, context).length > 0, 'short ' + channel + ' capture must be rejected');
}
for (const field of ['master', 'tolerance', 'fadeFrames', 'silenceFrames']) {
    assert(tailFailures(base, { ...context, [field]: NaN }).length > 0,
        'non-finite ' + field + ' context must be rejected');
}
assert(tailFailures(base, { ...context, fadeFrames: 0 }).length > 0, 'zero-length fade is invalid');
console.log('PASS StopTailOracle finite/shape guards: both channels, anchor/tail/endpoint/silence and context');
