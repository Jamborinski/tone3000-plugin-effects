---
type: "Reference"
title: "June Chorus"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-14T21:58:30.558Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-14T21:58:30.558Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-3298ff36d854c63ed1ba12d5
    resource: repo://plugin/include/effects/junechorus/JuneChorus.h
  - id: openwiki-source-a126d8723372c450843e2b66
    resource: repo://plugin/src/effects/bbdchorus/BbdChorus.cpp
  - id: openwiki-source-0990ca38da8cea2f8bdadb74
    resource: repo://plugin/src/effects/junechorus/JuneChorus.cpp
  - id: openwiki-source-188eb58cae406426dba902dc
    resource: repo://plugin/src/Processor.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-906b35776f47040ec6806bce
    resource: repo://plugin/src/ProcessorState.cpp
  - id: openwiki-source-e57b45326a18fab8a4fe2253
    resource: repo://plugin/ui/core/Help.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-c181f978df7f65c97221e13e
    resource: repo://test/src/all_params_sweep_tests.cpp
  - id: openwiki-source-d22b1d0f31a2e73a84ee2ed1
    resource: repo://test/src/junechorus_tests.cpp
---

# June Chorus

`EffectKind::JuneChorus` — a dual-voice studio chorus ("June-60" is the
internal effect designation). Engine:
`plugin/{include,src}/effects/junechorus/JuneChorus.{h,cpp}`. Since the
2026-12-14 mode wave (commit 09608e78) it carries a 9-mode character axis
under the same mode-wave contract as BBD Delay / Tape Echo / Rack Delay —
with one engine-specific ruling: **zero entry seeds** (no knob ever moves
on a mode change; see "Mode wave").

## Engine (mode 0 law — bit-identical to the pre-wave chain)

Two independent chorus voices, each a circular delay line (**7 ms base**)
read at a triangle-LFO-swept position with linear interpolation +
integrated DC block, then a 1-pole low-pass (cutoff⁴ rolloff). The engine
runs the voice pair per channel side:

- **Voice 1**: 0.5 Hz — L phase +1.0 / R phase −1.0
- **Voice 2**: 0.83 Hz — L phase −1.0 / R phase +1.0

Each voice is gated by its own enable + DC block, summed into the wet at
the **1.4 wet gain**. Like the other model-less effects, `process()`
replaces the buffer with the WET chorus sum (no dry+wet internal mix) —
the block's input-gain / Mix / Out-gain machinery blends against the dry
copy; power/bypass is the enabled flag + wet fade, not a param.

The delay READ path is also the output path (read → LP → voice out; the
feedback write is `in + smoothFb·lastOut`, capped at 0.6), so any
character placed on the read hits the first signal, not just recirculation.

## Mode wave (2026-12-14)

`enum Mode` (`JuneChorus.h:64-83`) is an **append-only save contract** —
ints are never renumbered (no mode machinery ever existed in this engine,
so every index was free; verified by git history). `kNumModes = 9`,
display-only `modeName()` with `juce::jlimit` clamping, and `jlimit`
clamps on every load path:

| # | Mode | Character law (hard-skip branch; knobs are overlays, never moved) |
|---|------|------|
| 0 | Standard | Pre-wave law, bit-identical (golden digest pinned) |
| 1 | Ensemble | Voice 2 forced on in-mode, LFO phase decorrelation + rate detune (`kEnsembleRateDetune`), depth floor 0.45 |
| 2 | Wide | House M/S side gain boosted to `g = 2·width + 1.0` on the wet + inter-voice time spread |
| 3 | Warped | Deterministic two-LFO irrational beat walk (`kWarpedBeatRatio`), bounded ±`kWarpMaxSamples` = 420 smp, one-pole `kWarpedTauSec`, L/R-opposed, depth floor |
| 4 | Doubler | **Static double-track**: forced voice 2 (in-phase law), 14-sample constant spread (`kDoublerSpreadSamples`, `JuneChorus.cpp:306`), gain imbalance 0.7; NO rate floor (tuning r1: the ≥4 Hz floor on a 7–20 ms delay WAS audio-rate vibrato — user ground truth) |
| 5 | Throb | **Wet-bus output pump**: downward-only envelope at 2.75 Hz, depth 0.75 (swing 0.25..1.0) applied post-M/S to the whole wet (`JuneChorus.cpp:520-534`), engine-side normalization `kThrobMakeup = 1/(1−depth/2)` (`JuneChorus.h:228`) so AM character is level-neutral |
| 6 | Grit | Feedback-write saturation in unit-gain form `softClipUnit(x, kGritWriteDrive=2.0)` (`JuneChorus.cpp:103-104`), feedback floor `kGritFbFloor`, coarse wet output stage (fold + quantise + makeup) so the FIRST signal is audibly coarse |
| 7 | LoFi | ZOH sample-and-hold on the read path (`kLoFiZohDiv` = 2 → 24 kHz at 48 kHz), ~8-bit read quantiser (`kLoFiQuantScale`), tone knob rides a dark ceiling `min(user, kLoFiToneCeil)` |
| 8 | Sub | **Static body first, slow swell as overlay**: forced voice 2 in-phase + 12-sample constant spread (`kSubSpreadSamples`, `JuneChorus.cpp:308`) for immediate beating, plus rate ×`kSubRateScale` (0.5) and depth floor (tuning r1: half-rate motion alone is invisible in short bursts) |

**Zero-seed ruling**: unlike the delay waves, NO mode transition ever
moves a user knob — character rides mode-internal always-on floors
(`max(user, floor)` / `min(user, ceil)` whole-term selects in `setParams`,
`JuneChorus.cpp:242-267`) and hard-skip branch swaps. The `lastMode_`
latch mechanics remain: latch updated AFTER the live-edge check
(`JuneChorus.cpp:215-218`), `reset()` re-syncs (`:160`),
`setParamsFromState()` pre-syncs it so a restore never fires the edge
(`:192`); the live edge calls `resetModeDynamics()` for mode-gated state
(warp walk, ZOH counter, throb phase). Mode constants glide with 5 ms
ramps; every stage hard-skips at settled endpoints so mode 0 is exact.

**Level parity**: `kJuneChorusModeTrimDb[9]` (`ChainBlock.h:1232`) is
surgical — every entry exactly 0.0f or ≤ −3 dB, measured at factory dials:
Standard 0 · Ensemble 0 · **Wide −4.0** · Warped 0 · Doubler 0 · Throb 0
(raw −3.97 fixed engine-side via `kThrobMakeup`, never by a positive
trim) · Grit 0 · **LoFi −5.25** · **Sub −3.0** (forced-V2 body).
`kJuneChorusTrimTauSec = 0.05` (`:1255`); the applier (`:1271`) runs
post-engine/pre-mix in `Processor.cpp` (snap-on-prepare `:820-823`,
application `:1931`).

**Invariants pinned by tests**: mode-0 golden digest **`0xff692303`**
(factory dials, seed 0x5EED1234) and churn digest **`0x7c6619d2`**
(cycle modes 1..8 → reset → Standard, bit-identical). The engine has no
PRNG — determinism needs no reseed hook.

## Lane law (mirrors TapeEcho)

- A **2-channel buffer is the mono-chain mode**: the input is never routed
  or split — the engine feeds the channels' **average** to BOTH side voice
  pairs (each carries its own LFO phase law) and combines the two WET
  outputs with the house M/S law (below). Width therefore decorrelates the
  two anti-phase chorus voices on the wet of an averaged input.
- A **1-channel buffer is a stereo-chain lane**: `setLane(lane)` picks the
  L/R voice pair (side 0 / side 1), so the two lanes of a stereo chain get
  the opposite LFO phases — that phase offset IS the stereo width there;
  the `width` param is never read on a 1ch lane.

The 2ch `width` param applies the house M/S curve it shares with BbdChorus
(M = (w0+w1)/2, S = (w0−w1)/2, out = M ± g·S with g = 2·width:
0 = mono, 0.5 = stock/unity, 1 = extended) as a side gain **on the wet
only** — the dry path is untouched. `g` is smoothed toward the param
with a one-pole (τ = 5 ms) and the param is clamped exactly like
BbdChorus's width stage. In Wide mode the branch boosts the same law to
`g = 2·width + 1.0` (`JuneChorus.cpp` side-gain site).

## Params

**14 fields**, all stored normalised 0..1 — with two deliberate
exceptions: the **LFO rates are a straight Hz face** (the stored value IS
the Hz, floored at 0.05) so the defaults 0.5 / 0.83 sit exactly on the
voice rates; and `mode` (int 0..8) is **appended LAST** to `Params`
(`JuneChorus.h:106-109`) because the positional packer order in
`ChainBlock.h` must match. Voice 1 enable is `chorus1Enable` (0/1).

`juneChorusMode` rides all five carriers: `ChainBlock.h` field + packer
(mode LAST) → `ProcessorState.cpp` save `:439` / load `:1007` with
`jlimit(0, kNumModes-1)` + factory fallback 0 → `ProcessorChain.cpp` row
default `:1994` / copy `:2405` / ValueTree `:2904` / `setBlockParam` with
clamp / **both whitelists** (`isEffectParam` `:3600` AND
`isDiscreteEffect` `:3626`) → `ChainState.h/.cpp` clamped parse → NodeView.

## UI & threading

Node strip **7×2** (14 knobs, `juneChorusStrip` branch, `NodeView.cpp:3510`,
`:3656`) with the two voice-enable toggles — now labelled **Voice 1 /
Voice 2** (the 2026-12-14 help rename freed the word "mode" for the new
axis) — riding the shared tapA_/tapB_ TextButtons. The strip's mode line
shows `modeName(mode)` + voice summary and opens the display-only family
menu (`ModeTableEntry`, `NodeView.cpp:4087`): Standard {0} ·
Ensemble {1,2} · Motion {3,4,8} · Character {5,6,7}, with blurbs; no
third-party product names anywhere. Presets: the June factory table ships
**Factory / Ensemble / Grit** with `juneChorusMode` FIRST (the bbdDelay
rule, `NodeView.cpp:4885-4901`), and `presetCapture` records the same key
order (`:4503-4508`). Icon `research/icons/juneChorus.svg` (registered as
`kJuneChorus` / `kJuneChorusNode` in AudioIcons.h). Threading like
TapeEcho/BbdDelay: `prepare()` from `prepareToPlay` sizes the delay lines;
`setParams()` on the message thread under `chainMutex` precomputes LFO
step sizes + enable flags; `process()` on the audio thread with zero
allocation.

## Tests

The JuneChorus tests live in **`test/src/junechorus_tests.cpp`** —
**43 TESTs**: the original 24 (`JuneChorusTest` ×4, `JuneChorusPerVoiceTest`
×3, `JuneChorusWidthTest` ×4, `JuneChorusSweepTest` ×9,
`JuneChorusStabilityTest` ×1, `JuneChorusLevelTest` ×3, split out of
`rack_delay_tests.cpp` in the 2026-12-12 wave-3 suite split) plus the
19-test `JuneChorusModeTest` battery from the mode wave: golden digest +
churn isolation, pairwise distinctness on BOTH raised-dial and clean-canvas
probes (nrmsd ≥ 0.05), bounded/finite at fb-max in all modes, clamp + name
pins, the no-seed pin (no knob field changes on any live transition),
click-free flips (< 0.5 at 110 Hz — the pre-wave LFO-phase endpoint law
snaps read position at 440 Hz by design), trim surgical + ±3 dB parity,
`FeedbackIsLiveThroughCarrier` (real `TONE3000Processor` + `setBlockParam`
path), and the audition-domain perceptual guards measured in the user's
regime (100% mix, short bursts, feedback pushed): Warped pitch-motion
(≥5× sustained / burst cents), Grit first-output THD + carrier ring/sustain
liveness, Throb within-burst AM depth (≥0.20, ≥3× std — tuning r1 moved
the pump to the wet bus after "sounds the same as Standard"), Ensemble
mono-sum ratio + best-lag spread, Doubler double-tracked-not-vibrato
(cents calm ≤2× std + burst thickness ≥1.15), Sub burst thickness ≥1.15 +
motion-rate band 0.25..0.75×. The all-params sweep carries a JuneChorus
`KindSpec` row with `intModeAxis` + companion rows pairing the M2-gated
knobs with `juneChorusC2Enable = 1.0` (`all_params_sweep_tests.cpp:175`,
test macro `:807`).
