# Existing native Drive contract

Codex supporting analysis, 17 December 2026. Observed source checkpoint:
`fee95fc74edeb42bd023473b1549978d1849a546`.

This records the existing track implementation for the input-FX work. It does
not introduce another Drive kind selector, new presets or backend URI choices.
The current `native:drive` input slice is scoped to the existing **T / Distortion**
kind. Overdrive and Fuzz remain separate capabilities to account for as inputs
gain the full track effect set; an EQ/Compressor/Delay/Distortion subset does not
establish that complete requirement. Input editing belongs in each input's tab
inside Effects Controls; Reverse is excluded from input effects.

## Kinds and controls already present on tracks

`source/core/DriveSettings.h` defines these stable enum ordinals and track letters.
The five stored values have different names and bounds depending on the kind.

| Kind | Ordinal / letter | Named controls | Untouched default values |
| --- | --- | --- | --- |
| Distortion | 0 / T | amount, shape, tone, volume, mix | 40, 0.5, 4000, 0.8, 1 |
| Overdrive | 1 / O | drive, reserved, tone, volume, mix | 8, 0, 6000, 0.9, 1 |
| Fuzz | 2 / F | gain, bias, tone, volume, mix | 45, 0, 3000, 0.5, 1 |

Distortion amount is 0–100, shape 0–1 and tone 200–20000 Hz. Overdrive drive is
0–50 and tone 100–10000 Hz. Its second stored value is reserved, has no control
name and is exactly zero; `setDriveControl` rejects edits to that slot. Fuzz gain
is 1–50, bias −0.5–0.5 and tone 100–10000 Hz. All three kinds use volume 0–1.5
and mix 0–1. These are native validation bounds; GUI steps do not redefine them.

## Preset and compatibility details

- The existing libraries contain six Distortion, six Overdrive and five Fuzz
  presets. Names and values come from `DriveSettings.cpp`; this work adds none.
- Preset IDs in the core helpers are one-based. Zero is custom/untouched state,
  not the named Distortion preset `default`.
- Untouched Distortion defaults differ from that named `default` preset:
  untouched amount/tone are **40 / 4000 Hz**, while named `default` uses
  **35 / 5000 Hz**. Both use shape 0.5, volume 0.8 and mix 1.
- Applying a preset preserves enabled/bypassed state. An accepted manual edit,
  including an equal-value edit, clears the named-preset marker.
- A nonzero preset marker is valid only when all five values exactly match its
  existing preset. Invalid kinds, controls, preset IDs and nonfinite/out-of-range
  edits reject atomically in the tested core helpers.
- Existing `DistortionSettings` and the Distortion kind of `DriveSettings` agree
  exactly on untouched values and all six named preset names/values.

## Independent supporting check

`build/agent-automation/check_drive_contract.py` exported the four settings
sources from the immutable checkpoint above and compiled them in an isolated
Windows native test program. It passed **272 assertions** covering all three
kinds and 17 presets, defaults/endpoints, preset-enable preservation, equal-value
edits, reserved Overdrive storage, malformed edits and legacy T compatibility.

Retained source hashes, build/check logs and results are in
`build/drive-contract-support/8b89942df84c43b79e9eafebb490fdf9/evidence.json`.
The check did not edit the implementation worker's files or run its integration
suites. It does not establish input DSP audio, real-time ownership, saved-project
round trips, device/listening quality or the in-progress backend's acceptance.
