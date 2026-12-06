---
type: effect-system
title: UniMod univibe effect system
description: The UniMod block — a clean-room grey-box uni-vibe optical-modulation effect (staggered photonic cells, vactrol-modeled LDRs, Chor/Vib modes, drama-tuned character guards, Fat toggle) with its node-strip UI and registration surface.
tags: [effect, univibe, optical, modulation, vactrol, dsp]
verified:
  - by: openwiki/0.9.0
    at: 2026-12-06T06:54:19.032Z
sources:
  - id: openwiki-source-e4365ca02a1b8951032d1dbc
    resource: repo://plugin/include/effects/unimod/UniMod.h
  - id: openwiki-source-b7df18b6d21a22dab7962371
    resource: repo://plugin/src/effects/unimod/UniMod.cpp
  - id: openwiki-source-e57b45326a18fab8a4fe2253
    resource: repo://plugin/ui/core/Help.cpp
  - id: openwiki-source-7fb62e48416333f990bd3d93
    resource: repo://plugin/ui/views/gallery/EffectTile.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-9ca51dd53221d41fe629bd89
    resource: repo://research/icons/uni-mod.svg
  - id: openwiki-source-4b8e7dce368774e92d99ea30
    resource: repo://test/CMakeLists.txt
  - id: openwiki-source-55bd89f0f26c0e7600b5552b
    resource: repo://test/src/uni_mod_drama_probe.cpp
  - id: openwiki-source-e64abcf08d0a00570997e629
    resource: repo://test/src/uni_mod_tests.cpp
generated: { by: "pi", at: "2026-12-05T23:52:38.436Z" }
---

# UniMod univibe effect system

`UniMod` (`EffectKind::UniMod`, kind string `"uniMod"`, category Modulation)
is the optical-modulation effect: a grey-box model of the uni-vibe-style
photocell rotary simulator — a swept phase/volume character from lamp-driven
LDRs, not a naive phaser.

**Provenance (clean-room, zero GPL-bound attribution):** the concept was
researched from public literature (the DAFx-19 grey-box univibe paper, Geofex
"Technology of the Univibe", SPIE 2012/2013) — the GPL-3 reference
implementation was deliberately NOT copied (naive 4-stage all-pass phaser,
unnormalized wet/dry, no tests); patents are expired and the shipping name
"Uni-Mod" avoids the registered "Uni-Vibe" mark. Shipping strings are
brand-free (Help de-brand wave); the engine cites the literature by
author/year only.

## Engine core

Four cascaded photonic cells with **staggered capacitor sets**
(Cp {0.015 µ, 0.22 µ, 470 p, 0.0047 µ}) each loaded by a **finite CDC**
(10×Cp) — the finite control impedance is what produces the sweeping
shelf/throb character; cell poles α≈0.98 / β≈1.10 folded. LDRs are
real-time **pre-warped bilinear** at the control rate (period 64 samples,
control τ 8 ms), driven by the **S6 vactrol law** `R = A/If^1.4 + B` with
asymmetric release/recovery (**12 ms fall / 250 ms rise**, scaled by
`1.25 − 0.5·lightness`), thermal lag τ = 60 ms with `kLfoBleed = 0.65`, and
the **S1 Table-1 calibration** swinging the CdS cells 6–12 kΩ → 2.6–4.2 MΩ
(`R = Rb + (Rd−Rb)(1+I/0.05)^−1.4`, per-cell Rb {8k, 12k, 6k, 9.5k} /
Rd {2.6M, 4.2M, 3M, 3.6M}). Key engine constants: loop gain
`g = −κe(α+β) = −1.8909`, R6 = 22 k, speed law `0.05·152^(s^0.746)` Hz
(noon ≈ 0.998 Hz, range 0–7.6 Hz), `lfoAmp = 0.3 + 0.7·rate/7.6`, lamp bias
gain 0.35, and the **sqrt-family clipper** `y = x/√(1+(s·w·x)²)` with
`s = 2·drive` (drive = 0 is bit-transparent — chosen over tanh for the
transparent endpoint).

## Modes and the mixer law

**Chorus** sums wet + dry with `kChorusDryMax = 0.6` (the measured optimum:
notch −21.6 dB, throb 95 %/137 % at Feedback 0/1, sweep ratio ×16);
**Vibrato** is wet-only through the `kVibratoAtten ≈ 0.176` divider, with an
internal post-divider **`kVibMakeup = 5.0`** so the chain-level Chorus↔Vib
loudness delta stays ≤ ~1 dB (the divider law itself is untouched — the
mode-level guard measures the chain surface, not the engine). The mode
blend `modeLive_` glides (~1 s); **Match** is inert in Vibrato (pinned).

### Invariants from the mode bugs

- **The parenthesis bug class:** `modeLive_ += smoothCoef_ * ((params_.mode>0)?1.0:0.0) - modeLive_;`
  collapsed due to operator precedence (mode weight ~0.0026 → the mode was
  sonically inert). Fixed to
  `modeLive_ += smoothCoef_ * (((params_.mode>0)?1.0:0.0) - modeLive_);`
  with three guards: `ModeMixerLevelLaw` (RMS gap > 3 dB between modes),
  `MatchIsInertInVibrato` (< 1e-6), `ModeGlideConverges` (same-absolute-window
  comparison — glide lands on the seeded mode within 1e-4 dB).
- **No per-mode trim table:** the engine's intentional 18.8 dB Chorus↔Vib
  gap is absorbed by the divider+makeup; audible-surface spread was 0.03 dB
  (chord) / 2.8 dB (sine), so the guard is
  `UniModChain.ModeLevelLawPerProbe` (±3 dB of the mode mean +
  peak cap; split out of the old ModeLevelLawWithinThreeDbAtDefaults in the
  2026-12-05 per-case wave, assertions identical) — precedent: RackReverb
  ships 21 modes with no table.
- **Cold-start-at-target-params probe law:** engine probes must `setParams`
  BEFORE `prepare` so the LFO phase is exactly `frac((t+1)·rate/fs)` and the
  LDR trajectory is the periodic steady state (documented in the drama
  probe's header).

## Character tuning and guards

The drama wave replaced the generic click-index/6σ torture metrics (they do
not transfer to phase effects — the modulation IS the signal) with:
amplitude-invariance, no-impulse (max|Δ| < 8× jump-RMS), interior==full
jump-RMS within 10 %, drama guards (notch ≤ −18 dB, sweep ≥ 8:1, throb ≥
60 %/100 %, ≥ 2 notches), an absolute **peak ceiling < −1.0 dBFS** across a
knob-sweep grid in both modes, and the chain-mode level law (cap −2.25 dBFS
— the old −3.0 dBFS pass value was a destructive-null accident; the
constructive, phase-cancellation-limited steady-state throb legitimately
busts it, with measured justification in the test comment).

**Top-end rework (P3):** drive at high Intensity used to fold the phase
trajectory and choke the travel; fixed with **dynamic bias compensation** —
`lift = kTopEndBiasGain(1.0)·pow(iDrive, kTopEndBiasCurve=20.0)·max(0,
swing−bias)` added to the lamp DC bias (UniMod.cpp:134-145). Curve 20 was
measured (6/12 break `SpeedDiv2HalvesTheModulationRate` via fold
harmonics); the gate is ≈0 at the default Intensity 0.65, so defaults stay
bit-near-identical. Result: travel ratios ×9.7–12.1 → ×22.3–30.3, woMax
8582 → 11185 Hz, woMin extended down, Vib phase-dev 181 → 236.8°; pinned by
`TopEndCornerTravelExtendsAtMaxIntensity` (ratio ≥ ×18, woMax ≥ 10 kHz,
woMin ≤ 600 Hz).

## The Fat toggle (and its audibility ceiling)

`uniModBig` (display **"Fat"**, internal identifiers unchanged — display-only
rename rule) strengthens the character via constant-select gating
`m = (big>0) ? kBigX : 1.0f`, so **Fat = off is bit-identical** (proven by
render-compare, 12 cases). Constants: `kBigAmpMul = 1.6` (1.8–2.2 rejected —
measured throb collapse 8.0/6.6 vs 10.0 dB pp because lamp saturation
shrinks the relative swing), `kBigDryMax = 0.8` kept (higher kills throb and
risks the ceiling; lower makes Chorus quieter), plus `kBigVibMakeup = 6.5`
(UniMod.h:278, select at UniMod.cpp:334) because Fat-on Vibrato was
measured QUIETER (−0.65…−1.15 dB) — now +0.50…+1.52 dB engine /
+0.62…+1.40 dB full-wet. Default-boost constants: `kLfoAmpFloor = 1.04`,
`kSharedIntensityCurve = 0.83`.

**Honest ceiling (measured, physics not tuning):** the chain blend is
`m = mix²`, so at the default Mix = 0.5 the engine carries only 0.25×
weight and the Fat surface delta is ~+0.31 dB RMS — below perceptual bold;
the documented lever for more presence is the **Mix knob** (full-wet shows
the difference clearly). Low-intensity Vib depth rises 159° → 213°
phase-deviation pp and throb 9.6 → 11.2 dB pp at Intensity 0.25.

## UI

Node strip: 12 knobs in a 2-row grid of 6 (Speed · Intensity · Swirl ·
Drive · Match · Tone / Feedback · Spread · Width) plus the **4-button tap
row Chor | Vib | /2 | Fat** — the strip needed the overflow-wrap layout
(the tapD 0×0 invisible-button bug class). `SpeedDiv2` halves the modulation
rate (pinned). Gallery tile: 9-knob face with the Fat label widened to 40 px.
Icon: `research/icons/uni-mod.svg` (+ node variant) — Lucide-style stroke
console art (faceplate, corner screws, knobs, slide switch, jack row,
5-pin connector), regenerated into `AudioIcons.h` by the generator.
Registration follows the ~15-point surface documented in
`param-chain-wiring.md`.

## Tests

`test/src/uni_mod_tests.cpp` (28 TESTs: param laws, mode guards, Fat
bit-identity, persistence round-trip, top-end pin, SpeedDiv2) +
`test/src/uni_mod_drama_probe.cpp` (8 TESTs — diagnostic sweep tables to
std::cout in house style + the asserted drama guards pinning the tuned
character so it cannot regress silently). Both are in `test/CMakeLists.txt`
and swept by `AllParamsSweep`.
