---
type: effect-engine
title: Rack ReVerb effect
description: The RackReverb block — a 16-mode algorithmic reverb on a vendored, extended WetReverb 24 kHz/12-bit engine (comb + allpass + early reflections) with a figure-8 HallTank, spring stage, FDN shimmer, LowMidFill, matched dither, a Vint hi-fi/vintage latch, per-mode level normalization, and a 7-family mode menu — and its chain/UI integration.
tags: [rack-reverb, reverb, dattorro, tank, dither, effect, dsp, ui]
sources:
  - id: openwiki-source-rackrev-1
    resource: repo://plugin/include/effects/rackreverb/RackReverb.h
  - id: openwiki-source-rackrev-2
    resource: repo://plugin/src/effects/rackreverb/RackReverb.cpp
  - id: openwiki-source-rackrev-3
    resource: repo://plugin/include/effects/rackreverb/reverbbuffer.h
  - id: openwiki-source-rackrev-4
    resource: repo://plugin/src/effects/rackreverb/reverbbuffer.cpp
  - id: openwiki-source-rackrev-5
    resource: repo://test/src/rack_reverb_tests.cpp
  - id: openwiki-source-rackrev-6
    resource: repo://test/src/reverb_mix_parity_tests.cpp
generated: { by: "pi", at: "2026-12-02T06:46:00.000Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-02T06:43:24.244Z
---

# Rack ReVerb

`RackReverb` (`EffectKind::RackReverb`, kind string `"rackreverb"`) is a
model-less `ChainBlockType::EFFECT` block: a 16-mode algorithmic reverb with
an 80s digital-rack character. The source of truth is
`plugin/include/effects/rackreverb/RackReverb.h` with the wrapper DSP in
`plugin/src/effects/rackreverb/RackReverb.cpp`; the core engine is
`plugin/include/effects/rackreverb/reverbbuffer.h` +
`plugin/src/effects/rackreverb/reverbbuffer.cpp` — a vendored, extended port
of the WetReverb VST3 core (`Yonie::ReverbBuffer`, MIT, cloned at
`third_party/WetReverb/`, gitignored; attribution header retained in the
vendored files).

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
per-mode morph level in the 18-field mode table:

- **HallTank** — a Dattorro-style figure-8 cross-coupled tank: per line,
  modulated allpass → delay → 12-allpass density cascade → static allpass →
  delay, with per-line random-walk LFOs on the read taps (bounded: 12 Hz
  rate, depth 2.5) and a slow mode-smear LFO. The tank loop runs at a
  **per-mode `tankLoopGain`** (unit-gain allpasses have no intrinsic decay):
  Hall 0.65, Modal Plate 0.075, Concert Hall 0.80, 140 Plate 0.30 (after the
  2026-12-01 swell tame, commit 2c588b1). Realized decays: Modal Plate
  ~1.5 s, 140 Plate ~3.2 s.
- **Spring stage** — a 2-loop digital spring for the Spring family rows
  (B15 Spring is null-matched to a NEVO BX15 3.5 s spring).
- **FDN shimmer** and **LowMidFill** — a 250 Hz peaking stage that closes the
  comb low-mid dip on the null-tuned rows (e.g. Rich Chamber, Concert Hall).

## The 16-mode table

`MODES` in `RackReverb.cpp` carries 18 fields per row (preDelayMs /
hfDampHz / numCombs / feedback / allpassFb / earlyPattern / earlyLevel /
lateLevel / baseDelayMs / fillLevel / dark / hp / fdnLevel / shimmerLevel /
hallTankLevel / springLevel / sizeLevel / tankLoopGain):

| idx | mode | family | idx | mode | family |
|---|---|---|---|---|---|
| 0 | Room | Room | 8 | Warm Plate | Plate |
| 1 | Plate | Plate | 9 | Rich Chamber | Chamber |
| 2 | Chamber | Chamber | 10 | Concert Hall | Hall |
| 3 | Cathedral | Cathedral | 11 | 140 Plate | Plate |
| 4 | Ambient | Ambience | 12 | Cathedral Space | Cathedral |
| 5 | Hall | Hall | 13 | Deep Ambience | Ambience |
| 6 | Spring | Spring | 14 | B15 Spring | Spring |
| 7 | Modal Plate | Plate | 15 | Small Room | Room |

Rows 0–6 are the 7 base modes; rows 7–15 are the tuned tier, seven of them
IR-null-matched against reference beds in `research/ir-refs/` (the user's
CD Plate A/B beds, 224XL Rich Chamber / Concert Hall sets, NEVO BX15 spring,
Ambience/Chamber packs). **Mode is a preset-loader**: changing it re-seeds
the nine mapped DSP fields; knobs stay free afterward. The UI mode menu is
**7 family columns** (Room / Plate / Chamber / Hall / Cathedral / Ambience /
Spring) via the `ContextMenu` Column/RowBox layout; the Plate column order is
Plate / Modal Plate / 140 Plate / Warm Plate (modes 1/7/11/8).

## Vint latch (hi-fi default)

HI-FI is the default state: **48 kHz internal / 24-bit / clean floor / 20 Hz
HP**. The **Vint** button (param `rackReVerbVint`, beside the 24k button)
reseeds the four fidelity params on an actual 0↔1 flip: vintage = rate48 0 /
12-bit / noise 0 / HP 80 Hz; hi-fi = the default set. The reseed is
`lastVint_`-guarded (a no-op toggle or a later manual knob move is not
overridden). RackDelay carries the mirror latch (`rackDelayHifi`). Guarded by
`VintLatchReseedsFidelityParams` in both test suites.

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

## Level normalization and mix parity

`kModeGain[16]` in `RackReverb::process()` (post M/S fold, pre return)
probe-flattened all 16 modes to a common baseline (mean −34.2566 dBFS on a
1.5 s pink-noise + 3.5 s tail broadband probe) with a **−4.0 dB attenuation
clamp** (12-bit dither-floor protection; mode 10 Concert Hall lands +1.89 dB
above mean as the clamp residual), plus a user perceptual nudge of **+2.5 dB
on modes 1 and 8** (Plate / Warm Plate, A/B at 100% mix, 3bbee34). Gated by
`RackReverb.ModeRmsWithin2Db` per-mode targets. `kWetScale` (1.0) is a
documented global wet-scale seam; `ReverbMixParity.FourEngineMixParity`
proves Rack is within 0.25 dB of the Retro/Conv mix reference at mix
0.25/0.5/0.75 — all four reverb blocks share the chain-level `m = mix^2`
taper at `plugin/src/Processor.cpp:1648` (Studio's `mixScale` 0.85 in Normal
mode is by design).

## IR null-matching harness

`research/ir-refs/` (gitignored) holds the tuning evidence: reference IR bed
packs (96 kHz float32 stereo WAVs), `ir_null.py` (pure-stdlib: 0.5 s windows,
10 octave bands 31.5 Hz–16 kHz via Goertzel, per-band null depth vs rendered
modes), the deterministic `DumpModeIrs` dumper (`setDitherSeed(12345u)`; 16
rendered mode IRs in `research/ir-refs/rendered/`), and per-batch residual
notes (`residuals-*.md`, `BATCH-REPORT-*.md`). The **16 kHz band is excluded**
from tuning targets (24k→48k transition-band imaging + dither artifact, not
LPF-addressable). Known structural limits: pure-tank rows bypass the comb
low-end rolloff (a sub-bass wall a 1-pole HP cannot reach) and comb low-mid
dips are only partially LPF-addressable — hence LowMidFill.

## Chain / UI integration

Standard effect plumbing: `ChainBlock.h` params + `rackReverbParams()`
funnel, `ProcessorChain.cpp` `setBlockParam`/serialize keys
(`rackReverbMode`, `rackReVerbDecay/Damp/Pre/Diffuse/Size/Dark/Hp/Bits/
Noise/Drive/Width/Rate48/ModRate/ModDepth/Hifi`, …), `ProcessorState.cpp`
load/restore, `ChainState.h/.cpp` UI state. The strip is an 18-knob 2×9 grid
(15 effect knobs + Mix/In/Out) with the 24k + Vint header buttons; the
gallery tile shows the first four knobs. The panel row-2 band budget in
`NodeView::resized()` includes `rackreverb` (the second-row clipping fix).

## Tests

`test/src/rack_reverb_tests.cpp` (13 tests): seven bit-identity gates
(early style / FDN / shimmer / HallTank / spring / LowMidFill / Modal Plate,
maxdiff = 0 at gate level 0), `DumpModeIrs` + `DumpDarkTankSweeps`
deterministic renderers, `PlateT60Swell` (T60 + swell gates),
`VintHissStaysLowAcrossKnobMove`, `ModeRmsWithin2Db`,
`VintLatchReseedsFidelityParams`. `test/src/reverb_mix_parity_tests.cpp`:
`ReverbMixParity.FourEngineMixParity`.
