---
type: "Reference"
title: "Studio Delay"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-12T19:16:20.376Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-12T19:16:20.376Z
sources:
  - id: openwiki-source-20ccbc7b2e0e740ecdc75d17
    resource: repo://plugin/include/effects/studio_delay/StudioDelay.h
  - id: openwiki-source-2967745298cd95aee61b0fdb
    resource: repo://plugin/src/effects/studio_delay/StudioDelay.cpp
  - id: openwiki-source-fd75a3058aa51eb11f055ab2
    resource: repo://plugin/ui/views/nodeview/StudioDelayKnobSpecs.h
  - id: openwiki-source-772b9af726ffc9290c13d3d6
    resource: repo://test/src/studio_delay_audit_probe.cpp
  - id: openwiki-source-f7314a6753252640f3c29f89
    resource: repo://test/src/studio_delay_tests.cpp
---

# Studio Delay

`EffectKind::StudioDelay` — the 20-mode modelled studio delay: families,
compressor voices, makeup, Duck, and the audit infrastructure that keeps
every mode measurably distinct. Engine:
`plugin/include/effects/studio_delay/StudioDelay.h` +
`plugin/src/effects/studio_delay/StudioDelay.cpp`; strip law:
`plugin/ui/views/nodeview/StudioDelayKnobSpecs.h`.

## The 20 modes & families

`kNumModes = 20` (StudioDelay.h:142). **Mode INTs are the save-compat
contract** — display renames never touch them.

| Family | Modes |
|---|---|
| **Digital** | 0 Digital · 4 FET · 7 Bloom · 11 Opto · 15 Crystal |
| **Motion** | 1 Pitch · 8 Drifter · 13 Lush · 14 Phase · 17 Tremolo |
| **Analog** | 2 BBD · 5 Tape · 12 Shiny Tape · 16 Analog · 18 Opto Tape |
| **Texture** | 3 Grain Waver · 6 BBD Squash · 9 LoFi · 10 Worn Tape · 19 Trance Gate |

## Compressor voices

- **Mode 4 FET**: generic FET law **in-loop** — parabolic JFET knee,
  downward-only, `kSigFetThreshold = 0.06`, `kSigFetRatio = 12`
  (squeeze ceiling 18·(1−1/12) ≈ 16.5 dB), `kSigFetReleaseMs = 120`
  (StudioDelay.h:286-290).
- **Modes 11 + 18 share the generic optical cell**: `kSigOptoDepth =
  0.5`, `kSigOptoReleaseMs = 800` (cell recovery, opto slow —
  StudioDelay.h:623-625).
- **Mode 18 adds a wet-side-only tape stack at Tape strengths** (own-knee
  core 1.7 vs Tape's 1.25, 3-LFO wow, bed 1.5e-4) **after the loop
  write** → loop gain ≤ 1 (stability pinned).

## Makeup & quiet-signal law

Engagement-memory makeup: `wet·(1 + k·env)` with **k = 0.6**
(`kSigFetMakeupK` / `kSigOptoMakeupK`, fast-follow / slow-release env —
StudioDelay.h:347, 640), matched across siblings because asymmetric
makeup collapsed the distinctness floors. **Quiet signals are EXACTLY
unity**: the detector gate `n ≤ 1 → gr = 1`.

## Tap law (Wave-1: taps out of the loop)

Taps A-D are summed onto the **wet OUTPUT after the loop write** — they
no longer recirculate inside the feedback loop. Pre-fix, the tap sum
multiplied the loop gain by (1 + Σ enabled tapMix) = **1.6× fb** (4 taps
× 0.15) / **2.2× fb** (style 4 doubles the tap mix to 0.30) — runaway
above fb 0.625 / 0.455 with no output clamp. The taps are a **clean
feed-forward read** of the ring (not re-colored by the in-loop EQ
stages); `kTapMix = 0.15` per enabled tap (StudioDelay.h:208; the
style-4 doubling at StudioDelay.cpp:1228). Pinned by
`TapsStayOutOfTheFeedbackLoop` (studio_delay_tests.cpp:212 — 5 styles ×
13 feedback steps, phase-aligned frequency response, bounded-crest law).

## Global Duck & knobs

Duck is **global** (all modes except Trance Gate 19, where Duck = gate
depth). Knob set: **Feedback, Stereo Offset** (0 = mono / 0.5 = unity /
1 = extended, `w = 2·width` law shared with RackDelay), **Mod Depth, Mod
Rate, Rep LPF, Rep HPF, Diffusion, Smear, Comp, Soft**.

## The audit infrastructure (fences)

`test/src/studio_delay_audit_probe.cpp` renders the matrices, the dirt
ladder, stability checks, and the gallery WAVs; `AllModesAreBoundedAnd
Finite` (studio_delay_tests.cpp:153). Fences:

- **Dirt ladder strict ×1.05** monotonic separation.
- **190-pair musical nrmsd ≥ 0.05** (family floors ≥ 0.15).
- **`peakCoefficients` realised dB is (f, Q)-dependent ×0.22…×2.46 —
  always measure realised**, never trust nominal (low-f/low-Q "boost"
  inverts to cut).

## Standing rules (house laws the mode must obey)

- Biquad corner `w = 2πf/sr`; loops **< unity** (`kMaxFeedback = 0.9`
  (:162) — safe because the taps sum on the wet output, see the tap
  law; allpass ≤ 0.98, gentle tone cascade).
- `Params` **positional aggregate** + ChainBlock mirror.
- Unity tape soft-clip `tanh(1.5t)/1.5` (mode 12 keeps its own
  asymmetric chrome knee +1.0/−0.8).
- BBD `fc ∝ 1/T`; resampler modes **{1, 3, 13}**.
- **Continuous interpolated delay reads** (integer-quantised taps caused
  the Wave-2 clickiness).
- Real one-pole DC blocker; **zero-latency** contract.

## Tests

**61 TESTs** in `test/src/studio_delay_tests.cpp` (plus the audit probe's
own benches, BENCHMARK tier).
