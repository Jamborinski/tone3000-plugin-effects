---
type: "Reference"
title: "BBD Delay"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-15T23:48:46.680Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-15T23:48:46.680Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-645fcec1d0779d4d397d8ec7
    resource: repo://plugin/include/effects/bbd_delay/BbdDelay.h
  - id: openwiki-source-3a8701ed22bc5c7624748478
    resource: repo://plugin/include/effects/bbd_delay/engine/biquad_bank.hpp
  - id: openwiki-source-329a4a1c047ef8ee5e5ee079
    resource: repo://plugin/src/effects/bbd_delay/BbdDelay.cpp
  - id: openwiki-source-188eb58cae406426dba902dc
    resource: repo://plugin/src/Processor.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-e57b45326a18fab8a4fe2253
    resource: repo://plugin/ui/core/Help.cpp
  - id: openwiki-source-d806f0d9a2546c7efd4d27ac
    resource: repo://plugin/ui/views/gallery/EffectParams.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-c181f978df7f65c97221e13e
    resource: repo://test/src/all_params_sweep_tests.cpp
  - id: openwiki-source-f514a843572cda6eeb25fe5f
    resource: repo://test/src/bbd_delay_tests.cpp
---

# BBD Delay

`EffectKind::BbdDelay` — a modelled BBD analog delay: a delay line with the
time-warble, high-frequency loss and saturation of a BBD analog device.
Described here by in-repo identifiers only. Since 2026-12-14 the block carries
a 9-mode wave, T1–T3 multitaps and a 2-row strip (commit `b8186cf4`).

## Signal flow and contract

The wet signal is the delayed (echo) path ONLY — the house Mix on the block
blends it against the dry copy (the wet-only output contract shared by the
effect blocks). Per-sample path (`plugin/include/effects/bbd_delay/`):

input → write allpass (coloration, grain-gated) → delay-line write
(+ accumulating BBD noise, grain-gated) → mod generator (slow wow LFO +
slew-limited fast jitter) → 64-tap windowed-sinc fractional read (+ tap
reads on the same kernel with the shared mod) → S&H grain hold (virtual
clock) → feedback tap (MAIN interpolated read only, × the 0.99-capped
feedback gain) → lowpass damper bank (tone = brightness; 0 = dark/400 Hz,
cubic ease-out tone→bank map) → normalized soft-clip (dirt) → mode stages
(hard-skipped whole-term branches) → stereo width (Haas lane offset) → wet
out (mode trims ride wrapper-side, never in the engine).

Threading: `prepare()` (from `prepareToPlay`) sizes the line and arms the
modulation state; `setParams()` runs on the message thread under
`chainMutex`; `process()` runs on the audio thread with zero allocation.
The block builds on the shared engine cores: `engine/coeff_store.hpp`,
`allpass.hpp`, `modulation.hpp`, `delay_kernel.hpp`, `biquad_bank.hpp`.
The engine is fully deterministic (fixed xorshift seeds `0x1234ABCD` /
`0x1234`) — golden-digest tests need no reseed hook (unlike TapeEcho's
spring tank).

## Modes: the 9-mode wave (live since 2026-12-14)

`kNumModes = 9`, `bbdDelayMode` is the persisted save contract. The old
modes 0..3 were BORN DEAD (commit `90114231` never wired `mode` into the
signal path; no UI surface wrote it; no factory preset contained a BbdDelay
block; every load fallback is 0) — scout evidence established the dead ints
were never shipped/persisted with meaning, so rewiring was save-safe and the
indices were free. `modeName()` is display-only.

| idx | id | name | family (menu-only) | entry seed | character (hard-skipped stages) |
|----:|----|------|--------------------|------------|--------------------------------|
| 0 | kStandard | Standard | Standard | none | the original BBD law, bit-identical (M0 golden digest) |
| 1 | kChip | Chip | Character | modDepth 0.4 | slower virtual clock (div 6, 8 kHz hold) + clock feed-through; `kChipGrainFloor = 0.5` S&H floor keeps it chip-like at Grain 0% |
| 2 | kWarped | Warped | Motion | modDepth 1.0 | organic random-walk pitch wander (±40 samples, τ 0.09 s) over the wow sine, L/R lanes decoupled |
| 3 | kPump | Pump | Drive | feedback 0.55 | NE570-style slow compandor (~0.8 Hz) pumping the feedback gain, downward-only (click-free) |
| 4 | kDoubler | Doubler | Motion | none | two detuned ensemble voices ±0.7% locked to the main time |
| 5 | kGrit | Grit | Drive | feedback 0.5 | write-path fold (drive 3.5, foldT 0.24) + wet-output coarse clip/quant stage in a musical band |
| 6 | kSplice | Splice | Character | feedback 0.6 | splice dropouts (~2/s deep notches) + print-through ghost on the write |
| 7 | kLoFi | LoFi | Character | tone 0.35 | 24 kHz ZOH + ~8-bit quantisation on the wet read |
| 8 | kWarm | Warm | Character | modDepth 0.3 | always-on 6 kHz warmth LPF + slope-limited `softClipWarm` at max(dirt, 0.4) |

**Mode laws (the wave pattern proven on RackDelay/TapeEcho):** every mode
stage is a hard-skipped whole-term branch swap (original code in the else
branch, never multiply-by-0); Standard renders the pre-wave chain
bit-identically — FNV-1a golden digest `0x78D0095C` (first pinned
`0x19320A11`; re-pinned by the user-requested damper retune below). Entry
seeds fire ONLY on the live mode-change edge (`lastMode_` latch, updated
after the check; `reset()` re-syncs); `setParamsFromState()` pre-syncs the
latch (restore funnel — a saved-state load never re-seeds) and the
ProcessorState engine push uses it. Display-only menu categories:
Standard {0} · Character {1,6,7,8} · Motion {2,4} · Drive {3,5}.

**Grain/Dirt are NEVER entry-seeded** (user ruling 2026-12-14): selecting a
mode never moves those knobs; modes carry character via mode-internal
always-on floors instead (Chip S&H floor, Grit drive floor, Warm clip floor)
so all 9 modes stay audibly distinct on a clean canvas (grain 0/dirt 0) —
pairwise nrmsd ≥ 0.05 on both dial laws (measured mins 0.172 raised / 0.152
clean-canvas). The Grain/Dirt knobs remain user overlays that deepen on top.

## Multitaps (T1–T3, spine feature)

Params (all five carriers, positional appends after `dirt`): `bbdDelayTime2`
(default 0.2 ≈ 400 ms), `bbdDelayTime3` (0.3 ≈ 600 ms), `bbdDelayLevel2/3`
(1.0), `bbdDelayTap1` (default 1 — on), `bbdDelayTap2/3` (default 0 — off).
Taps work in EVERY mode including Standard. Laws: tap reads use the same
windowed-sinc kernel with the shared mod offset (zero extra line memory);
tap terms are hard-skipped when their toggle is off, and all-off collapses
to the main read exactly (mode-0 digest bit-identity); **T1 gates the main
read's contribution to the wet output only** — feedback/recirculation is
unaffected, so T1-off mutes the main voice while T2/T3 tails stay audible
(toggle transitions use the one-pole glide law for click-free; rest states
are exact). **Feedback stays on the main interpolated read only** — taps
never feed back, preserving the LTI stability bound
`|loop| ≤ 0.99·|damper|·|FIR| < 1`.

## The dirt-clip law (normalized since 2026-12-14)

`softClip(x, d) = tanh(x·g)/g` with `g = 4·d` — the SAME tanh curve
normalized to UNIT small-signal gain, so Dirt shapes saturation without
killing the loop; `dirt = 0` is an exact identity (early return). The old
law `tanh(x·4d)·0.1` had small-signal slope `0.4·d`: at Dirt 0.2 (a seed
value Chip used to set) the feedback write lost ~22 dB/pass → loop gain
≈0.03·fb → repeats died in one pass at ANY feedback position (user-reported;
reproduced through the full processor and at pre-wave HEAD — pre-existing,
not a wave regression). Fixed with `FeedbackIsLiveThroughCarrier` as the
permanent gate.

## The damper tone map (cubic ease-out since 2026-12-14)

`BiquadBank::setTone` maps tone → one of the 16-entry Butterworth damper
cutoffs (400 Hz → 12 kHz) with a cubic ease-out `15·(1−(1−t)³)` instead of
linear `tone·15`. Endpoints exact and bit-identical (tone 0 = dark, tone 1 =
bright); the factory mid lands at idx 13 (~7.6 kHz) instead of idx 8
(~2.45 kHz, which ate −9.3 dB at 4 kHz per pass and bit −13 dB on the first
recirculation vs the −0.9..−2.5 dB sibling band). Hardware-anchored
character law: repeat LEVEL holds, COLOR degrades per generation (−3.5 dB/pass
at 8 kHz at the factory position).

## Warped / Grit character passes (2026-12-14)

- **Warped:** `kWarpMaxSamples = 40`, one-pole τ 0.09 s, seed modDepth 1.0 →
  sustained pitch wander 9.7× Standard, 200 ms-pluck wander 3.5×, L/R echo
  best-lag correlation 1.000 → 0.432 (genuine decorrelation). Guards:
  `WarpedWalkMovesPitchClearlyMoreThanStandard`,
  `WarpedWandersAudiblyOnShortBursts`. Slew cap (0.25 smp/sample) and
  one-pole continuity keep it click-free.
- **Grit:** the character must hit the FIRST echo (at 100% mix with bursts
  the first echo is the entire signal): write-path fold softened (drive 3.5,
  foldT 0.24) + a wet-output `gritWetStage()` (drive 0.8, foldT 0.26,
  makeup 2.1 ≈ unity linear gain, 64-step quant grid) in the musical band —
  first-echo THD ~12% (458× Standard, two-sided guard ≥5× and ≤20%), repeats
  ~20% (was 45% at fb ≥ 0.5), loudness level-matched (mean-rectified pluck
  +1.8 dB; one-sided "never louder" fb-grid guard 0.3–0.9). Guard:
  `GritStaysMusicalAndLevelMatchedAcrossFeedback`. Aliases by design, stays
  bounded (fb-max gates both dial passes).

## The Time-knob law (P8)

A live Time-knob move glides the delay target over a FIXED house glide:
`kTimeSlewMs = 24.0`, matching the rack Delay (`Delay.h kTimeSlewMs =
24.0`) and Studio Delay (`sampleRate * 0.024`) laws exactly — a linear ramp
from the current live position to the new goal, click-free, never
teleporting. A COLD engine (no samples processed since prepare/reset) still
snaps, so set-then-render flows are exact and renders at rest stay
bit-identical. Tap times glide under the same discipline. The regression
note is preserved in the header: the original P8 shipped a 0.25
samples/sample RATE cap that took 7.2 s to settle a 2000→200 ms move.

## Virtual clock (P4c) and the grain law

The fractional read is held between ticks every `kVirtualClockDiv = 4`
samples (12 kHz hold at 48 kHz), and the held↔interpolated blend is gated
by the Grain knob (blend law with no gain stages, per lessons.md:8).
`grain = 0` → pure interpolated read — an exact, bit-identical bypass of the
S&H. Chip mode rides its own `kChipGrainFloor = 0.5` inside the mode branch
(and its div-6 clock) so the mode keeps its staircase at Grain 0% without
touching the base law. The hold rate is a measured law: a 6 kHz hold put the
first S&H images at −13.8 dB under the carrier in the 5–7 kHz harsh band
("tinny"); at 12 kHz the images sit at 11–13 kHz, ≤ −20 dB under the
carrier. Pinned by `ShHoldImagesStayOutOfTheHarshBand`.

## BBD noise (P4a)

One deterministic draw per sample added at the WRITE, so it recirculates
and the tails get progressively noisier like a real chip. Scaled by grain
and by sqrt(1−g²) so the ACCUMULATED steady-state floor stays at
`kBbdNoiseAmp`/√3·kWet ≈ −57 dBFS at every feedback setting — at or below
the sibling BbdChorus's measured −54 dBFS ceiling. `grain = 0` → clean
digital silence.

## Levels, headroom, width

- `kWetLevel = 0.85`: the read path is a near-0 dB windowed-sinc pair (P1);
  0.85 keeps sustained repeat-train buildup below the house 1.0 peak ceiling.
  (The old 1.8 existed solely to compensate the read lobe's ≈ −19 dB of
  darkness and clipped at 3.73 under the old 8× boost.)
- `kDelayLineHeadroom = 256` samples on top of 2·sampleRate when sizing the
  2 s line: covers the 64-tap FIR ±31 window, the ±4-sample mod
  perturbation, and write margin, so the read never wraps into the current
  write position. Tap reads share the same line and window.
- Haas width: `kMaxHaasSamples = 12` (≈0.25 ms per side ≈ 0.5 ms L/R split,
  inside the Haas precedence window); width=0 → both lanes read the same
  position.

## Mode trim (wrapper-side level parity)

`kBbdDelayModeTrimDb[9]` in `plugin/include/ChainBlock.h` — all entries
`0.0f` (measured factory-dial deltas sit within ±3 dB: max Chip −2.69,
Grit +1.93), law: every entry exactly 0.0f or a real trim ≤ −3 dB. Applied
post-engine/pre-mix by `processBbdDelayModeTrim` in `Processor.cpp` with a
`LinearSmoothedValue` (τ = `kBbdDelayTrimTauSec` = 0.05 s) and snap-on-
prepare; engine renders never see trims (digests stay pinned).

## Persistence (five carriers)

16 params ride all five carriers: `bbdDelayMode` + Time/Feedback/Tone/
ModRate/ModDepth/Width/Grain/Dirt + the 6 tap params (Time2/Time3/Level2/
Level3/Tap2/Tap3) + Tap1 — ChainBlock.h fields + positional packer (ORDER
comments), ProcessorState save/load (jlimit clamps, factory-default
fallbacks; engine push via `setParamsFromState`), ProcessorChain row
default/copy/property-push + BOTH whitelists (`isEffectParam` AND
`isDiscreteEffect` for mode/toggles) + setter chain (mode setter mirrors
`applyEntrySeed` onto block fields only on live transitions), ui/model/
ChainState parse, NodeView UI. The stale BlockRow BBD defaults
(time 0.5/fb 0.4/grain 1.0) were aligned to engine defaults
(0.135/0.3/0.0) during the wave. Per-kind presets: Default + Chip
(renamed from "Factory" per the 2026-12-15 Default-row law — values
unchanged, == the fresh-insert NSDMI; `presetCapture`/`presetFactoryTable`,
mode key FIRST).

## UI

The node strip is a 2-row face (`NodeView.cpp`): `bbdDelayBand = kh + 26`
height term, `kMaxKnobs = 15`, explicit-cell 8+7 layout — row 1
Mix · In · Out · Time · Time2 · Time3 · Feedback · Tone, row 2 ModRate ·
Mod · Spread · Grain · Dirt · Lvl2 · Lvl3 (`bbdDelayStripSpecs()` is the
single build/resync source). Header toggles T1/T2/T3 beside the mode line
("modeName · tap summary", e.g. "Chip · T2+T3"); the mode button opens the
4-column family menu (display-only categories) with per-mode blurbs
(no third-party product names). Default/Chip preset bar (first row renamed
from "Factory" per the 2026-12-15 Default-row law). 7 new help keys
(mode/Time2/Time3/Lvl2/Lvl3/T2/T3). The gallery face keeps its 8-knob
layout (label renamed "Fb" → "Feedback"); a live testbed scenario
`node-bbd-feedback-knob` pins the strip knob-drag → stored-param path.

## Tests

69 TESTs in `test/src/bbd_delay_tests.cpp` (BbdDelayTest + BbdDelayModeTest):
golden digest + churn isolation, pairwise distinctness on both dial laws
(raised and clean-canvas), bounded/finite at fb-max in all modes, clamp +
name pins (kNumModes == 9), entry-seed gates (live-fire / never-on-restore /
never-on-reselect / anti-seed for grain+dirt / carrier mirror), surgical +
parity trim gates, click-free mode-change and tap-toggle gates, tap
liveness (T1-off keeps T2/T3 audible), `FeedbackIsLiveThroughCarrier`,
`RepeatCountVsFeedbackBench` (monotonicity at factory + audioned settings),
and the perceptual guards (`WarpedWalkMovesPitchClearlyMoreThanStandard`,
`WarpedWandersAudiblyOnShortBursts`,
`GritFirstEchoIsAudiblyCoarseVsStandard`,
`GritSaturatesAudiblyAtFactoryFeedback`,
`GritStaysMusicalAndLevelMatchedAcrossFeedback`). The AllParamsSweep
KindSpec runs modeCount 9 with `intModeAxis = true` and companion rows for
the gated tap params.
