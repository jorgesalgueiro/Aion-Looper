# Licensing and provenance

The human-readable [credits index](../CREDITS.md) names reused code and its
authors, distinguishes adaptations from research references, and ships with
installations/packages alongside the full notices. Update it whenever code,
coefficients, presets, IR material or Faust implementations are reused.

The project owner has selected **AGPL-3.0-only** for project-owned Aion-Looper
code. See the repository's [LICENSE](../LICENSE) for the GNU Affero General
Public License version 3. This grant covers code the owner has authority to
license; it does not change third-party code, asset or SDK licenses.

## Why AGPL-3.0

The pinned JUCE 9.0.4 modules are available under AGPLv3 or a separate JUCE EULA.
Using the AGPL route fits the project's free/open-source goal without assuming a
commercial JUCE license. GPL-2.0-only would not be compatible with that route.

Recipients may use, study, modify and redistribute the covered software under
the license. Distribution requires the corresponding source and applicable
notices; modified software supporting remote network interaction also has the
source-offer requirement in section 13. Neither free pricing nor open-source
licensing removes dependency, source-delivery or notice obligations.

Primary sources:

- [Pinned JUCE license](https://github.com/juce-framework/JUCE/blob/9.0.4/LICENSE.md)
- [GNU AGPL version 3](https://www.gnu.org/licenses/agpl-3.0.en.html)
- [GNU license compatibility](https://www.gnu.org/licenses/license-compatibility.en.html)

## Original assets and remaining release checks

- `resources/ui` retains the original Ascii-Looper GPL-2.0 notices and `LICENSE`.
  The extracted methods in `resources/native/loop-view.js` retain their provenance.
  Reference files are unchanged. GPL-2.0-only does not automatically become AGPLv3:
  confirm copyright ownership/permission for any necessary additional grant or a
  compatible separation before claiming the combined application is cleared.
  The user's selection above does not authorize relicensing anyone else's work.
- CLAP extensions are upstream MIT-licensed; retain their notices.
- K / Dusk reuses Signalsmith Audio / Geraint Luff's unmodified 0BSD Hilbert IIR,
  pinned at `9e42e09714c8215d51eaa1b52a3d54ae8dd2a3a3`. Source, hashes and
  upstream LICENSE/README/SUPPORT remain in third_party/signalsmith-hilbert.
  CMake install and the preview-package helper include the complete 0BSD notice;
  CREDITS.md names the author, role and Aion's separate integration code.
- The internal convolution kernel reuses unmodified AudioFFT from pinned
  FFTConvolver commit `f2cdeb04c42141d2caec19ca4f137398b2a76b85` under MIT.
  Its portable Ooura implementation has an additional author permission and
  attribution notice. Both are retained and included by install/package rules;
  see `third_party/audiofft/README.md` and `third_party/notices/AudioFFT-Ooura.txt`.
  No external reverb presets or measured IR recordings have been copied.
- The isolated compressor DSP adapts Chromium/Blink's BSD-licensed compressor
  and AudioParam timeline algorithms. The pinned revision, modifications and full
  notices are retained under `third_party/notices`; CMake installation and the
  preview package helper include those notices. A portable scalar logarithm
  adapts AMD's BSD-licensed non-FMA algorithm; its separate full notice is also
  retained and packaged. This adds portable C++ source,
  not a Chromium runtime dependency. Faust was evaluated, but no Faust code or
  compiler dependency is included in this slice. See [COMPRESSOR_MIGRATION.md](COMPRESSOR_MIGRATION.md).
- Applicable JUCE, CLAP SDK/helpers, Windows VST3, ASIO, WebView2 and platform SDK
  notices and redistribution terms still apply. Any later effect/time-stretch
  dependencies require their own compatibility review.
- Local preview package rules include the project AGPL text and applicable
  dependency notices under `share/licenses`. Notice inclusion is not a completed
  rights/dependency audit or a certification of release readiness.

Active Windows/Linux delivery is Standalone only. VST3/LV2/CLAP are
opt-in/deferred and their notices apply when included. Signing,
installer work and dependency compatibility remain distribution acceptance gates.
