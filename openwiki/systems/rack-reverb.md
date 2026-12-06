---
type: effect-engine
title: Rack ReVerb effect
description: The RackReverb block — a 21-mode algorithmic reverb on a vendored, extended WetReverb 24 kHz/12-bit engine (comb + allpass + early reflections) with a figure-8 HallTank, spring stage, FDN shimmer, LowMidFill, per-mode comb PEQ/taper/HF-shelf/drive spectral levers, user LFO layers on comb/tank/spring, matched dither, a Vint hi-fi/vintage latch, per-mode level normalization, and an 8-family mode menu — and its chain/UI integration.
tags: [rack-reverb, reverb, dattorro, tank, dither, effect, dsp, ui]
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-34c91b087b21dcfdd536ddf0
    resource: repo://plugin/include/effects/rackreverb/reverbbuffer.h
  - id: openwiki-source-5186bd24a441e7b192a3ced3
    resource: repo://plugin/src/effects/rackreverb/RackReverb.cpp
  - id: openwiki-source-3fd56d4ac6cdcd53aebd94bb
    resource: repo://plugin/src/effects/rackreverb/reverbbuffer.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-6cba583f516ee2df641b3ff8
    resource: repo://plugin/ui/widgets/ContextMenu.h
  - id: openwiki-source-05bc4e9ecb164c5cb44b90ca
    resource: repo://research/ir-refs/ir_null.py
  - id: openwiki-source-e978ad510517ea8df9f682c9
    resource: repo://test/src/rack_reverb_tests.cpp
  - id: openwiki-source-b821a1ed01429c1ecf769165
    resource: repo://test/src/reverb_mix_parity_tests.cpp
generated: { by: "pi", at: "2026-12-06T03:53:03.635Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-06T06:54:19.032Z
---

# Rack ReVerb

`RackReverb` (`EffectKind::RackReverb`, kind string `"rackreverb"`) is a
model-less `ChainBlockType::EFFECT` block: a **21-mode** algorithmic reverb
with an 80s digital-rack character. The source of truth is
`plugin/include/effects/rackreverb/RackReverb.h` with the wrapper DSP in
`plugin/src/effects/rackreverb/RackReverb.cpp`; the core engine is
`plugin/include/effects/rackreverb/reverbbuffer.h` +
`plugin/src/effects/rackreverb/reverbbuffer.cpp` — a vendored, extended port
of the WetReverb VST3 core (`Yonie::ReverbBuffer`, MIT, cloned at
`third_party/WetReverb/`, gitignored; attribution header retained in the
vendored files). `kNumModes = 21`; the default mode is Hall (index 5).

## The 24 kHz engine

The base engine (inherited from WetReverb) runs the wet signal at a
**24 kHz internal rate** with **12-bit TPDF quantization** (48 kHz / 24-bit in
hi-fi): 1-pole anti-alias on the way down (10 kHz; 19 kHz in 48k mode) and
reconstruction on the way up, a **parallel comb bank** (4–12 slots, re-armed
per mode from `numCombs` + `baseDelayMs`), a **series allpass** network, an
**early-reflection stage** (patterns 0–4), and 100% wet output. The wrapper
chunks `process()` into <= 8192-sample pieces because the engine clamps
`processStereo` to `maxHost = 8192` (the engine is stateful, so chunking is
sample-identical to one long call).

Extension stages added over the original WetReverb core, each gated by a
per-mode morph level in the mode table:

- **HallTank** — a Dattorro-style figure-8 cross-coupled tank: per line,
  modulated allpass → delay → 12-allpass density cascade → static allpass →
  delay, with per-line random-walk LFOs on the read taps (bounded: 12 Hz rate,
  depth 2.5) and a slow mode-smear LFO (depth 2.0 after the 2026-12-02 beep
  tame). An **ap2b diffusion** stage was added to kill the standing-wave
  "beeping" in the pure-tank tails. The tank loop runs at a **per-mode
  `tankLoopGain`** (unit-gain allpasses have no intrinsic decay): e.g. Modal
  Plate 0.075 (dead tail), Lush Plate 0.182 (living ripple, after the
  de-lush pass), Concert Hall 0.50, 140 Plate 0.30.
- **Spring stage** — a digital spring for the Spring family rows. The
  2026-12-02 de-delay pass made it more coil-like: 4–5 coils (kCoils 0.50–0.62),
  kSpread ~0.95, fewer allpass smoothing stages (kStages ~0.03), kDamping 0.30
  for a metallic top. B15 Spring is null-matched to a NEVO BX15 spring.
- **FDN shimmer**, **LowMidFill** (a 250 Hz peaking stage that closes the
  comb low-mid dip on the null-tuned rows), and per-mode **spectral levers**:
  a comb-feedback PEQ (`combPeakHz/Q/Db`), a comb gain taper (`combTaper`),
  a post-tank HF shelf (`tankHfShelfHz/Db`), and a drive amount. These let the
  Rich Plate (mode 16) and 140 Plate (mode 20) carry a rich-plate hybrid
  recipe (3 kHz comb PEQ, taper, HF sparkle shelf, drive).

## Modulation (user LFO layers)

The `modRate`/`modDepth` knobs drive **three additive LFO layers** (all
bit-identical at `modDepth` 0): the **comb read-tap LFO** (peak = 8% of the
base delay, so the wobble is strong on long hall combs and gentle on short
plate combs — the fixed 8-sample peak was replaced as it was inaudible), a
**tank read-tap LFO** (55-sample peak, capped by the `kModHeadroom` 64-sample
read slack), and a **spring loop-delay LFO** (5% of the coil delay). The mod
knobs are applied unconditionally in `setParams()` (free character controls,
like bits/noise/drive/width), so they work in the pure-preset state; the
per-mode `combModRate/combModDepth` table values are now legacy. Guarded by
`RackReVerb.ModulationLivePerMode` (all 21 modes respond).

## The 21-mode table

`MODES` in `RackReverb.cpp` carries a variable-length row (base fields
preDelayMs / hfDampHz / numCombs / feedback / allpassFb / earlyPattern /
earlyLevel / lateLevel / baseDelayMs / baseDelayScale / dark / hp / fdnLevel /
shimmerLevel / hallTankLevel / springLevel / fillLevel / tankLoopGain /
tankDelayScale / combModRate / combModDepth / fdnLfoLevel / stereoSpread, plus
the trailing spectral levers combPeakHz/Q/Db / combTaper / tankHfShelfHz/Db /
drive on the hybrid-plate rows):

| idx | mode | family column | idx | mode | family column |
|---|---|---|---|---|---|
| 0 | Room | Room | 11 | Lush Plate | Modal Plate |
| 1 | Plate | Plate | 12 | Cathedral Space | Cathedral |
| 2 | Chamber | Chamber | 13 | Deep Ambience | Ambience |
| 3 | Cathedral | Cathedral | 14 | B15 Spring | Spring |
| 4 | Ambient | Ambience | 15 | Small Room | Room |
| 5 | Hall | Hall | 16 | Rich Plate | Modal Plate |
| 6 | Spring | Spring | 17 | Ocean Hall | Hall |
| 7 | Modal Plate | Modal Plate | 18 | Large Hall | Hall |
| 8 | Warm Plate | Plate | 19 | Medium Hall | Hall |
| 9 | Rich Chamber | Chamber | 20 | 140 Plate | Modal Plate |
| 10 | Concert Hall | Hall | | | |

Rows 0–6 are the 7 base modes; rows 7–20 are the tuned tier, most of them
IR-null-matched against reference beds in `research/ir-refs/` (224XL Rich
Chamber/Concert Hall/Room/Plate sets, EMT 140 plate, NEVO BX15 spring, the
user's "0.0 Deep Blue"/"0.1 Large Hall"/"0.2 Medium Hall" hall packs, and the
CD Plate A/B beds). **Mode is a preset-loader**: changing it re-seeds the
mapped DSP fields; knobs stay free afterward. The UI mode menu is an
**8-column family layout** via the `ContextMenu` Column/RowBox: Room {0,15},
Plate {1,8} (comb plates), **Modal Plate {7,11,16,20}** (tank/modal plates),
Chamber {2,9}, Hall {5,10,17,18,19}, Cathedral {3,12}, Ambience {4,13},
Spring {6,14}. The 2026-12-02 differentiation passes pushed the near-identical
pairs to distinct poles: the four alternate halls (Concert/Ocean/Large/Medium)
to separate size/character extremes, Ambient vs Deep Ambience to
bright/airy vs dark/dense, Cathedral vs Cathedral Space to bright/grand vs
dark/massive, and Modal Plate (short/bright/dead) vs Lush Plate
(long/dark/living).

## Vint latch and the 24k button (hi-fi default)

HI-FI is the default state: **48 kHz internal / 24-bit / clean floor / 20 Hz
HP**. The **Vint** button (param `rackReverbVint`, beside the 24k button)
reseeds the four fidelity params on an actual 0↔1 flip: vintage = rate48 0 /
12-bit / noise 0 / HP 80 Hz; hi-fi = the default set. The reseed is
`lastVint_`-guarded (a no-op toggle or a later manual knob move is not
overridden). RackDelay carries the mirror latch (`rackDelayVint`), presented
vintage-first there (lit = vintage = its boot default). Guarded by
`VintLatchReseedsFidelityParams` in both test suites.

**The 24k header button was dead (fixed 2026-12):** its lit state reads
`rackReverbRate48 < 0.5` (lit = 24 kHz vintage) but its click wrote the raw
button state straight to the param — from either polarity it wrote the value
the param already held, a no-op in BOTH directions (the same class as
RackDelay's pre-fix 24k). Fix: the `writeInv` complement-write pattern
(exact RackDelay mirror, `NodeView.cpp` rackReverb branch). The Vint latch
was audited clean in the same pass (lit = `vint >= 0.5`, direct write
agrees; the latch cross-writes rate48/bits/noise/hp coherently and 24k's
light re-derives correctly after it). Proof standard: the param-contract pin
`RackReverb.Header24kClickFlipsRate48WithLitAndLatchCoherence` drives the
real `setBlockParam`/ChainState path with a negative control reproducing the
pre-fix no-op — because DspTests excludes GUI sources, a UI-layer revert is
not gtest-visible; screenshots cover the presentation layer.

## Matched dither and the hiss bug

The 12-bit TPDF dither is low-passed by a per-channel 1-pole (`ditherLpL/R`)
armed at the **same cutoff as the dark LPF**, so the dither floor tracks the
dark setting instead of staying full-spectrum (the fix for the "noisy when
dark below 9 kHz" listening finding). A separate, later 8–12 kHz hiss was a
**param-ordering bug**, not a dither bug: `ChainBlock::rackReverbParams()`
built `RackReverb::Params` in the wrong positional order (emitted
`{.., size, bits, noise, dark, hp, ..}` vs the struct's
`{.., size, dark, hp, bits, noise, ..}`), swapping dark↔bits and hp↔noise — a
dark < 9 kHz value landed in the bits slot and selected 8-bit quantization.
Fixed in b2886c3; regression test `VintHissStaysLowAcrossKnobMove`.

**The "dead" noise-knob verdict (fix wave, 2026-12-05):** the per-kind sweep
once flagged `rackReverbNoise` as dead (zero output delta at the default
detent). Root cause: not a wiring bug — at the default **24-bit detent** the
blend is sub-floor by construction (the dither-amplitude law
`ditherAmp = 0.5/levels` ≈ 3e-8). Proven live at coarse detents: the seeded
pin `RackReverb.NoiseFloorBlendIsLiveAtCoarseDetents` measures per-detent
blend deltas of 2.32e-3 / 1.45e-4 / 9.1e-6 / 5.96e-8 across 8/12/16/24-bit,
and the sweep companion runs the kind at the 8-bit detent. Engine untouched.

**Noise OFF is now truly silent (user spec, 2026-12-05, task #33):** the
"dead" verdict's follow-up investigation found a real leak one level down —
at knob=0 the dither blend fell back to *shaped* dither (`w − lp(w)` ≈
0.055·`ditherAmp`) of RNG-driven hiss, audible as a noise bed at coarse
detents (up to 2.3e-3 at 8-bit) and in the vintage latch, although code
comments called knob=0 the "clean floor". Fix in `reverbbuffer.cpp`: the
dither term is gated to exact `0.0f` when `noise_ <= 0` (the noise>0 path is
bit-identical to the pre-gate code; knob=1 levels unchanged bit-for-bit; the
inherent 12-bit TPDF dither is untouched — it is vintage character, not the
knob). Frozen by pin `RackReverb.NoiseKnobOffGeneratesNoNoise`: seed-A vs
seed-B renders at knob=0 are **bit-identical** across 4 detents × {hi-fi,
vintage} (RNG must not reach the output) plus a knob-alive guard;
fails-pre-fix demonstrated (8/8 rows). The two dither-era tests
(`VintHissStaysLowAcrossKnobMove`, `DumpDarkTankSweeps`' `renderDarkSweep`)
now run with the knob explicitly ON — their guards were written when the
dither was always on. `WetDelayBuffer`/`rackDelayNoise` carried the identical leak semantics and
was fixed + pinned the same way (`RackDelayTest.NoiseKnobOffGeneratesNoNoise`,
2026-12-05; see systems/rack-delay.md).

## Level normalization and mix parity

`kModeGain[21]` in `RackReverb::process()` (post M/S fold, pre return)
probe-flattened all 21 modes to a common baseline (mean −34.2566 dBFS on a
1.5 s pink-noise + 3.5 s tail broadband probe) with a **−4.0 dB attenuation
clamp** (12-bit dither-floor protection), plus user **perceptual nudges**
after A/B listening at 100% mix: **+5.0 dB on modes 1 and 8** (Plate / Warm
Plate — a concentrated pure-tank tail has higher crest peaks the ear weighs
more than an equal-RMS Schroeder tail), **+2.5 dB on mode 20** (140 Plate),
and **−5.0 dB on mode 7** (Modal Plate, which read too loud). Gated by
`RackReverb.ModeRmsWithin2Db` per-mode targets. `kWetScale` (1.0) is a
documented global wet-scale seam; `ReverbMixParity.FourEngineMixParity`
proves Rack is within 0.25 dB of the Retro/Conv mix reference at mix
0.25/0.5/0.75 — all four reverb blocks share the chain-level `m = mix^2`
taper at `plugin/src/Processor.cpp:1648` (Studio's `mixScale` 0.85 in Normal
mode is by design).

## IR null-matching harness

`research/ir-refs/` holds the tuning evidence — the `/research/*` ignore rule
still tracks 29 files (batch reports, the Python tools, demo packs) while the
IR bed packs themselves are machine-local (untracked): reference IR bed
packs (48/96 kHz float32 stereo WAVs), `ir_null.py` / `ir_mean_residual.py`
(pure-stdlib: 0.5 s windows, 10 octave bands 31.5 Hz–16 kHz via Goertzel,
per-band null depth vs rendered modes), the deterministic `DumpModeIrs` dumper
(`setDitherSeed(12345u)`; 21 rendered mode IRs in
`research/ir-refs/rendered/`), and per-batch residual notes
(`residuals-*.md`, `BATCH-REPORT-*.md`). The **16 kHz band is excluded** from
tuning targets (24k→48k transition-band imaging + dither artifact, not
LPF-addressable). Known structural limits: pure-tank rows bypass the comb
low-end rolloff (a sub-bass wall a 1-pole HP cannot reach) and comb low-mid
dips are only partially LPF-addressable — hence LowMidFill. The
`ir-mode-tuning` skill (`.pi/skills/ir-mode-tuning/SKILL.md`) documents the
repeatable tune-a-mode-against-IRs pipeline. The 2026-12-05 fix wave made the
law tests load captures from this directory at runtime via the `T3K_REPO_DIR`
compile definition (PlateFamily/ReverbQuality/SpringCompare): absent files
skip rows gracefully, but PlateFamily's decay law requires ≥3 of its 5 EMT140
family files present, so that law fails on machines without the captures.

## Chain / UI integration

Standard effect plumbing: `ChainBlock.h` params + `rackReverbParams()`
funnel, `ProcessorChain.cpp` `setBlockParam`/serialize keys
(`rackReverbMode`, `rackReverbDecay/Damp/Pre/Diffuse/Size/Dark/Hp/Bits/
Noise/Drive/Width/Rate48/ModRate/ModDepth/Vint`, …), `ProcessorState.cpp`
load/restore, `ChainState.h/.cpp` UI state. The strip is an 18-knob 2×9 grid
(15 effect knobs + Mix/In/Out) with the 24k + Vint header buttons; the
gallery tile shows the first four knobs. The panel row-2 band budget in
`NodeView::resized()` includes `rackreverb` (the second-row clipping fix).

## Tests

`test/src/rack_reverb_tests.cpp` (28 TESTs: RackReVerb 23 + RackReverb 5):
bit-identity gates (early style /
FDN / shimmer / HallTank / spring / LowMidFill / Modal Plate, maxdiff = 0 at
gate level 0), `DumpModeIrs` + `DumpDarkTankSweeps` deterministic renderers,
`PlateT60Swell` (T60 + swell gates), `TailAutocorrelation` (no discrete
>100 ms delay on the pure-tank rows), `HallFingerprint` (T60 / brightness /
early-field per hall), `ModulationLivePerMode`, `VintHissStaysLowAcrossKnobMove`,
`ModeRmsWithin2Db`, `VintLatchReseedsFidelityParams`, and the 24k contract
pin `RackReverb.Header24kClickFlipsRate48WithLitAndLatchCoherence` (negative
control + corrected-rule flips + lit coherence + no-cross-write audit), and
the noise-floor pin `RackReverb.NoiseFloorBlendIsLiveAtCoarseDetents`
(per-detent blend table across 8/12/16/24-bit), and the noise-off guarantee
pin `RackReverb.NoiseKnobOffGeneratesNoNoise` (seed-invariance at knob=0).
`test/src/reverb_mix_parity_tests.cpp`: `ReverbMixParity.FourEngineMixParity`.
