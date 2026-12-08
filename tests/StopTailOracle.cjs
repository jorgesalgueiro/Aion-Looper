'use strict';
// SPDX-License-Identifier: AGPL-3.0-only
// Independent per-sample oracle for a bridge STOP/STOP ALL/CLEAR output tail.
//
// The product pins the last audible per-track output when STOP/CLEAR interrupts
// a live full-preset bank bridge, then fades that value linearly over the
// established 5 ms fade before the shared MASTER gain and soft output ceiling.
// This module derives each expected stereo sample from that pinned owner value;
// it never scans the capture for its loudest/last sample. The same functions are
// used by the connected acceptance test and by StopTailOracleTests.cjs, so the
// adversarial no-fade / 100 ms cases are rejected by the exact acceptance code.
const KNEE = 0.95;
const CEILING = 0.98;

function softLimit(value) {
    if (!Number.isFinite(value)) return 0;
    const x = Math.fround(value);
    const knee = Math.fround(KNEE);
    const width = Math.fround(CEILING - KNEE);
    const magnitude = Math.abs(x);
    if (magnitude <= knee) return x;
    const excess = Math.fround(magnitude - knee);
    const limited = Math.fround(knee + Math.fround(width * excess) / Math.fround(excess + width));
    return x < 0 ? -limited : limited;
}

// Shared Engine output law: the track fade is float, then MASTER is a double
// multiply cast back to float before the static ceiling.
function sharedOutput(owner, master) {
    return softLimit(Math.fround(Math.fround(owner) * Math.fround(master)));
}

function expectedTail(context) {
    const frames = context.fadeFrames ?? 240;
    const left = new Float32Array(frames);
    const right = new Float32Array(frames);
    for (let k = 0; k < frames; ++k) {
        // C++ float(--remaining) / float(length): both operands are floats.
        const gain = Math.fround((frames - 1 - k) / frames);
        left[k] = sharedOutput(Math.fround(context.fromLeft * gain), context.master ?? 1);
        right[k] = sharedOutput(Math.fround(context.fromRight * gain), context.master ?? 1);
    }
    return { left, right, frames };
}

// Returns [] only when every expected sample, the exact zero endpoint and all
// subsequent silence are present at the independently supplied tail start.
function tailFailures(data, context) {
    const failures = [];
    const frames = data.frames ?? data.left.length;
    const fadeFrames = context.fadeFrames ?? 240;
    const silenceFrames = context.silenceFrames ?? 240;
    const tolerance = context.tolerance ?? 1e-6;
    const tailStart = context.tailStart;
    const master = context.master ?? 1;
    // Reject malformed/non-finite evidence before arithmetic: NaN comparisons
    // against a tolerance are false and must never turn a corrupt capture green.
    if (!Number.isSafeInteger(frames) || frames < 1 ||
        data.left.length !== frames || data.right.length !== frames) {
        return ['capture channel lengths do not match its frame count'];
    }
    if (!Number.isSafeInteger(fadeFrames) || fadeFrames < 1 ||
        !Number.isSafeInteger(silenceFrames) || silenceFrames < 0 ||
        !Number.isFinite(master) || !Number.isFinite(tolerance) || tolerance < 0) {
        return ['tail context has invalid fade/silence lengths, master or tolerance'];
    }
    for (let n = 0; n < frames; ++n) {
        if (!Number.isFinite(data.left[n]) || !Number.isFinite(data.right[n])) {
            return ['capture contains a non-finite stereo sample at frame ' + n];
        }
    }
    if (!Number.isSafeInteger(tailStart) || tailStart < 1) {
        return ['tail start is not a positive integer: ' + tailStart];
    }
    if (!Number.isFinite(context.fromLeft) || !Number.isFinite(context.fromRight)) {
        return ['tail owner is not finite'];
    }
    if (Math.max(Math.abs(context.fromLeft), Math.abs(context.fromRight)) <= 1e-4) {
        return ['tail owner is silent; the fade cannot be verified'];
    }
    if (frames < tailStart + fadeFrames + silenceFrames) {
        return ['capture is too short for the tail and silence window: ' +
            JSON.stringify({ frames, tailStart, fadeFrames, silenceFrames })];
    }
    // The sample immediately before the tail is the pinned owner value through
    // the same MASTER/output law. This independently validates the owner anchor.
    const anchorLeft = sharedOutput(context.fromLeft, master);
    const anchorRight = sharedOutput(context.fromRight, master);
    if (Math.abs(data.left[tailStart - 1] - anchorLeft) > tolerance ||
        Math.abs(data.right[tailStart - 1] - anchorRight) > tolerance) {
        failures.push('sample before the tail is not the pinned wet owner: ' + JSON.stringify({
            actualLeft: data.left[tailStart - 1], expectedLeft: anchorLeft,
            actualRight: data.right[tailStart - 1], expectedRight: anchorRight }));
    }
    const expected = expectedTail({ ...context, fadeFrames });
    let worst = 0, worstAt = -1, worstChannel = '';
    for (let k = 0; k < fadeFrames; ++k) {
        const leftError = Math.abs(data.left[tailStart + k] - expected.left[k]);
        const rightError = Math.abs(data.right[tailStart + k] - expected.right[k]);
        if (leftError > worst) { worst = leftError; worstAt = k; worstChannel = 'left'; }
        if (rightError > worst) { worst = rightError; worstAt = k; worstChannel = 'right'; }
    }
    if (worst > tolerance) {
        failures.push('tail sample ' + worstAt + ' (' + worstChannel + ') differs from the 5 ms owner fade: ' +
            JSON.stringify({ worst, expected: worstChannel === 'left' ? expected.left[worstAt] : expected.right[worstAt],
                actual: worstChannel === 'left' ? data.left[tailStart + worstAt] : data.right[tailStart + worstAt] }));
    }
    const endpoint = tailStart + fadeFrames - 1;
    if (Math.abs(data.left[endpoint]) > 1e-9 || Math.abs(data.right[endpoint]) > 1e-9) {
        failures.push('last fade sample is not exact silence: ' +
            JSON.stringify({ left: data.left[endpoint], right: data.right[endpoint] }));
    }
    let latePeak = 0, lateCount = 0;
    for (let n = tailStart + fadeFrames; n < frames; ++n) {
        const peak = Math.max(Math.abs(data.left[n]), Math.abs(data.right[n]));
        if (peak > 1e-9) { ++lateCount; latePeak = Math.max(latePeak, peak); }
    }
    if (lateCount) {
        failures.push('post-tail samples are not silent: ' + JSON.stringify({ latePeak, lateCount }));
    }
    return failures;
}

// Adversarial captures keep the real pre-tail region and rebuild only the tail.
// 'correct' is the positive control; every other mode must be rejected by
// tailFailures(), including a level-matched hard cut and a 100 ms fade.
function mutateTail(data, context, mode) {
    const left = Float32Array.from(data.left);
    const right = Float32Array.from(data.right);
    const frames = data.frames ?? left.length;
    const tailStart = context.tailStart;
    const fadeFrames = context.fadeFrames ?? 240;
    const master = context.master ?? 1;
    const ownerLeft = sharedOutput(context.fromLeft, master);
    const ownerRight = sharedOutput(context.fromRight, master);
    const expected = expectedTail({ ...context, fadeFrames });
    const silence = () => {
        for (let n = tailStart; n < frames; ++n) { left[n] = 0; right[n] = 0; }
    };
    if (mode === 'correct') {
        silence();
        for (let k = 0; k < fadeFrames; ++k) { left[tailStart + k] = expected.left[k]; right[tailStart + k] = expected.right[k]; }
    } else if (mode === 'no-fade') {
        silence();
        for (let k = 0; k < fadeFrames; ++k) { left[tailStart + k] = ownerLeft; right[tailStart + k] = ownerRight; }
    } else if (mode === 'wide-fade') {
        const wide = Math.max(fadeFrames * 20, Math.round((context.sampleRate ?? 48000) * 0.1));
        silence();
        for (let k = 0; k < wide && tailStart + k < frames; ++k) {
            const gain = Math.fround((wide - 1 - k) / wide);
            left[tailStart + k] = sharedOutput(Math.fround(context.fromLeft * gain), master);
            right[tailStart + k] = sharedOutput(Math.fround(context.fromRight * gain), master);
        }
    } else if (mode === 'late') {
        silence();
        for (let k = 0; k < fadeFrames && tailStart + 1 + k < frames; ++k) {
            left[tailStart + 1 + k] = expected.left[k];
            right[tailStart + 1 + k] = expected.right[k];
        }
    } else if (mode === 'wrong-owner') {
        silence();
        const other = expectedTail({ ...context, fromLeft: context.fromLeft * 1.05, fromRight: context.fromRight * 1.05, fadeFrames });
        for (let k = 0; k < fadeFrames; ++k) { left[tailStart + k] = other.left[k]; right[tailStart + k] = other.right[k]; }
    } else if (mode === 'wrong-anchor') {
        left[tailStart - 1] = Math.fround(left[tailStart - 1] * 0.5);
        right[tailStart - 1] = Math.fround(right[tailStart - 1] * 0.5);
    } else if (mode === 'endpoint') {
        silence();
        for (let k = 0; k < fadeFrames; ++k) { left[tailStart + k] = expected.left[k]; right[tailStart + k] = expected.right[k]; }
        left[tailStart + fadeFrames - 1] = 1e-4;
    } else if (mode === 'resume') {
        for (let k = 0; k < fadeFrames; ++k) { left[tailStart + k] = expected.left[k]; right[tailStart + k] = expected.right[k]; }
        silence();
        for (let k = 0; k < fadeFrames; ++k) { left[tailStart + k] = expected.left[k]; right[tailStart + k] = expected.right[k]; }
        left[tailStart + fadeFrames] = 0.001;
    } else {
        throw new Error('unknown tail mutation ' + mode);
    }
    return { left, right, frames };
}

module.exports = { KNEE, CEILING, softLimit, sharedOutput, expectedTail, tailFailures, mutateTail };
