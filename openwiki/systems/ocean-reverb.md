---
type: "Reference"
title: "Ocean Reverb System"
description: "The EffectKind::OceanReverb block: the 16-line orthonormal Sylvester-Hadamard FDN, the audit-wave house laws (48 kHz scaling, loop-gain cap, M/S width landmark, bloom decorrelation, NaN recovery, same-rate re-prepare, baseDelay write law), the bed-measured squared damping law, the Deep Blue 40 character-probe provenance, the no-modes/presets UI contract, and the CPU/test contracts."
tags: [reverb, oceanreverb, dsp, fdn, character-pass]
openwiki_generated: true
verified:
  - by: openwiki/0.9.0
    at: 2026-12-12T22:34:16.000Z
sources:
  - id: openwiki-source-5d8e0728fd747442abfe
    resource: repo://plugin/include/effects/oceanreverb/OceanReverb.h
  - id: openwiki-source-1e1bc9db85e7e3d99e1a
    resource: repo://plugin/src/effects/oceanreverb/OceanReverb.cpp
  - id: openwiki-source-5f59c654ccddf6f823d2
    resource: repo://test/src/ocean_reverb_effect_tests.cpp
  - id: openwiki-source-08a6b98741b7b456b389
    resource: repo://test/src/ocean_reverb_character_probe.cpp
  - id: openwiki-source-60f6cd28166223e5e57f
    resource: repo://test/src/reverb_ceiling_p0_tests.cpp
  - id: openwiki-source-623ecd3f431965938f68
    resource: repo://test/src/effect_ui_scale_tests.cpp
  - id: openwiki-source-aa768884d9ef311b32e9
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-c0273551a9686575f6fd
    resource: repo://plugin/ui/views/gallery/EffectParams.cpp
  - id: openwiki-source-28151f4ca341197fac33
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-ec9edcb94f265fe2cbf7
    resource: repo://plugin/src/ProcessorState.cpp
  - id: openwiki-source-25f3d5c6914d54593f8a
    resource: repo://plugin/ui/model/ChainState.cpp
  - id: openwiki-source-403cd22643c2878d5cd9
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-9244ca2bda6d752966a0
    resource: repo://script/test-dsp.sh
  - id: openwiki-source-a9605d7f28a71bdd2d87
    resource: repo://plugin/ui/testbed/TileShot.cpp
  - id: openwiki-source-baf50f0f694360874cbc
    resource: repo://plugin/ui/testbed/SelfTests.cpp
generated: { by: "pi", at: "2026-12-12T22:34:16.000Z" }
---

# Ocean Reverb

`EffectKind::OceanReverb` — a wide Feedback Delay Network wash.
Engine: `plugin/include/effects/oceanreverb/OceanReverb.h` +
`plugin/src/effects/oceanreverb/OceanReverb.cpp`. Architecture:
per-channel input-diffusion allpasses → **16 delay lines** mixed through
a **signed orthonormal Sylvester-Hadamard** diffusion matrix
(`h(r,c) = (−1)^popcount(r&c) / √16`, `OceanReverb.cpp:66-75`) → per-line
LFO-modulated delay + allpass tank + two-pole LP + one-pole HP + tanh
soft-clip → bloom-weighted even/odd line panning → M/S width reshape.
Like the other model-less effects, `process()` replaces the buffer's dry
with the WET reverb sum — the block's surrounding input-gain/EQ/Mix/Out-Gain
machinery blends against the dry copy ("Wet Only" = Mix at 100%).
**Zero latency**: every stage is causal (no look-ahead, no oversampling).
Parameter smoothing is **20 ms** (`kSmoothTimeSec = 0.020f`,
OceanReverb.h:336 — per-sample `SmoothedValue` targets set per block).
Threading law like SpringReverb/Chorus: `prepare()` sizes the delay lines
and Hadamard matrix; `setParams()` on the message thread under
`chainMutex` precomputes per-block targets; `process()` on the audio
thread with zero allocation. All Params store 0..1 (fraction01 scale) —
human-facing units are derived inside `setParams()` so the stored value
never escapes the clamp (round-trip gate in
`test/src/effect_ui_scale_tests.cpp`).

**NO MODE AXIS.** OceanReverb has one engine law; the mode-split audit was
**REJECTED** — the preset bar is the shipped character path (5 factory
presets, NodeView.cpp:4192-4228). The node-strip mode line is a static
"Ocean Reverb" label with a truthful tooltip (NodeView.cpp:1775-1780,
:2322-2326), and preset capture writes **10 keys, no mode key**
(NodeView.cpp:4019-4035).

## 48 kHz scaling law (audit F3)

Every sample-count constant is **specified at 48 kHz** and scaled by
`sampleRate_/48000` in prepare()/setParams() (the SpringTankMath.h
convention), so chain oversampling (the chain prepares at 48000 × factor)
never retimes the engine:

- the base-delay table is pre-scaled ONCE in prepare() into
  `scaledBaseDelays` (`OceanReverb.cpp:149-156`);
- the delay-line capacity is `lround(kMaxDelaySamples · rateScale)`
  (`OceanReverb.cpp:89-90`, `kMaxDelaySamples = 40000` at 48 kHz,
  OceanReverb.h:93-95);
- mod depth is restated in **milliseconds** (`modDepthMsFromNorm`,
  OceanReverb.cpp:47) and converted to samples at the prepared rate
  (`OceanReverb.cpp:207-209`), keeping its TIME under oversampling.

Pinned by `RateScalingEqualDuration` (ocean_reverb_effect_tests.cpp:351).

## Loop-gain cap law (audit F2/F2b)

The FDN feedback is hard-capped at `kMaxLoopGain = 0.9995`
(OceanReverb.h:98) for EVERY dial value:
`mCompFb = jmin(feedbackFromNorm(p.feedback), kMaxLoopGain)`
(`OceanReverb.cpp:216-219`). The old √2 = `sqrt(32/16)` matrix scale that
rode on the feedback path (max loop gain 1.413 — a saturated distortion
oscillator above dial ~0.589) is **GONE**: with kNumLines == kFdnOrder == 16
the Sylvester-Hadamard matrix is orthonormal exactly as built
(`buildMatrix`, OceanReverb.cpp:66-80), mixing is energy-preserving, and
the loop gain alone bounds the decay. The √2 level compensation moved to
**output normalisation only** (`mWetNorm = √2 / √(kFdnOrder·0.5)`,
OceanReverb.cpp:221-223). The per-line tanh soft-clip
(`tanhSat(out·0.9)·1.111`, OceanReverb.h:281) is the second line of
defence. Pinned by `LoopGainCappedForEveryDial` (:316) and
`DerivedConstants` (:147 — re-recorded in Wave A; the OLD >1.0 feedback
assertion WAS the √2 bug).

## M/S width landmark law + bloom decorrelation law (audit F4)

**Width (spread)** is the M/S width knob with Spring's tapered piecewise
law, derived per block (OceanReverb.cpp:256-258):
`wg = 2w` below unity (`w ≤ 0.5`), `wg = 1 + (w − 0.5)` above — so the
three landmarks hold exactly: **0 = mono, 0.5 = unity (reshape SKIPPED,
bit-transparent), 1 = extended (wg = 1.5)**. The reshape
(`outL/R = mid ± wg·side`, OceanReverb.cpp:346-353) is a no-op on mono
buffers and at `wg == 1`. Display name "Width"
(EffectParams.cpp:645-651, Help.cpp:306); the **persisted id stays
`oceanSpread`** (display-only rename, values-never-touched law).

**Bloom** is an INDEPENDENT decorrelation amount — it scales the even/odd
line **parity panning** (`gain = 0.5 ± bloom·0.5·panDir`,
OceanReverb.cpp:327-344) and is NOT multiplied with spread (the old
`spread·bloom` product made the default output mono and left spread inert).
The lane hint flips the image so two lanes of a stereo chain mirror; inert
in mono-chain mode. Display name "Bloom" (Help.cpp:307); persisted id
stays `oceanBloom`. Defaults are 0.5/0.5 (unity width, live decorrelation)
across the **five sources of truth**: OceanReverb.h NSDMI, ChainBlock.h
:1445-1459, ProcessorChain.cpp:2030-2033 (BlockRow), ProcessorState.cpp
:1106-1116 (load fallbacks), ChainState.cpp:585-594 (UI parse defaults).

Pinned by `WidthIsMSReshape` (:413) and `BloomIsLiveDecorrelation` (:477,
live-vs-inert epsilon 1e-9f).

## Damping law — squared exponent (Wave B, bed-measured)

`lpHzFromNorm` uses a **squared exponent**:
`20000 · (200/20000)^(x²)` (OceanReverb.cpp:32-35). The endpoints are
untouched (dial 0 → 20 kHz, dial 1 → 200 Hz); the edit moved the DEFAULT
dial 0.3 from ~5 kHz to ~13 kHz so the cascaded two-pole LP (~12 loop
passes/s) matches the reference beds' dark-but-full shape. Measured tail
band deltas vs dial 0: 2 kHz −13.5 → −7.6 dB, 8 kHz −17.5 → −7.0,
12 kHz −29.3 → −16.0. The stored 0..1 contract is unchanged (law-only
edit, no renumbering). Pinned by the REVERT-SENSITIVE gate
`DampingLawSquaredBandShape` (:802 — −6 dB floors on the 8k/12k bands;
a linearized revert measures −11.5/−10.9) plus
`DampingIsLiveAcrossRange` (:750 — the 0 > 0.5 > 1 late-tail HF ordering).

## NaN-recovery law (audit F1)

A non-finite host sample is treated as silence at the **engine gate BEFORE
the input-diffusion allpasses** (OceanReverb.cpp:290-294) so the poison
can never latch in their state, and a line fed a non-finite sample clears
its signal state while keeping baseDelay/lfoPhase
(`FDNLine::process` isfinite check + `clearSignalState`, OceanReverb.h
FDNLine). Pinned by `NonFiniteInputRecovers` (:538).

## Same-rate re-prepare preservation (audit F7)

A re-prepare with unchanged rate AND capacity keeps the line contents and
the input-diffusion/smoother state (the `sameRateReprepare` flag,
OceanReverb.cpp:92-99 + `FDNLine::prepare` early-return) — the wash runs
through oversample toggles instead of being cut. Pinned by
`SameRateRepreparePreservesTail` (:562).

## Per-sample baseDelay write law (migrated from reverb-families.md)

FDN line delays are written **EVERY sample**:
`fdnLines[i].baseDelay = scaledBaseDelays[i] · curSize`
(OceanReverb.cpp:280-284). Leaving `baseDelay` at 0 collapses the lines to
~1 sample and **kills the Size knob** — pinned by the `SizeChangesResponse`
guard (:247). Any future FDN work must keep the per-sample base-delay
assignment.

## Character probe & Deep Blue 40 bed provenance (Wave B)

`test/src/ocean_reverb_character_probe.cpp`
(`OceanReverbCharacterProbe.CharacterMetrics`, default tier) is the
OceanReverb analogue of the BX15 spring probe — but the BX15 SPRING beds
are the WRONG character reference (Ocean is a lush wide FDN wash), so the
reference family is the deep/large hall beds. Measured against
`research/ir-refs/0.0 Deep Blue 40/` — **9 beds, 48 kHz 32-bit float
stereo; MACHINE-LOCAL / UNTRACKED: the .wav files are not in git, so this
provenance is for THIS machine only and the law it encodes must NEVER be
claimed clone-portable.** Bed numbers: avg band shape 125H −2.1 / 1kH −1.6
/ 4kH −5.1 / 8kH −3.1 / 12k −5.8 dB (peak-band-normalised), crest
+22.2..+25.6 dB, per-bed T60 0.7-6.7 s (median ~2.1 s), T3 0.2-0.3 s.
Character: dark-but-FULL — flat low-mids, gentle HF roll-off (NO
spring-style cliff), long sustained tails; dark ABOVE 4 kHz, not AT it.
The engine is fully deterministic (golden-angle spread table, no Random
stream — `DeterminismBitIdentical` :625), so probe runs are apples-to-
apples character diffs with no reseed hook.

## UI (node strip first — the primary UI)

- **Node strip**: the `srStrip` two-row band includes `oceanReverb`
  (NodeView.cpp:1586-1588). The mode line is the static "Ocean Reverb"
  label (:1775-1780) and the preset-bar tooltip is re-worded so it never
  promises a mode menu (:2322-2326).
- **Preset bar**: the chrome branch (:2314) carries **5 factory ocean
  presets** (pure recomputation — `OceanReverb::setParams` is stateless
  per call, SpringReverb precedent — non-latching; NodeView.cpp:4192-4228):

  | preset | size | feedback | damping | loCut | preDiff | tankDiff | modRate | modDepth | width | bloom |
  |---|---|---|---|---|---|---|---|---|---|---|
  | Bright Wash | 0.45 | 0.62 | 0.12 | 0.08 | 0.60 | 0.50 | 0.45 | 0.06 | 0.50 | 0.70 |
  | Console Bed | 0.60 | 0.66 | 0.72 | 0.22 | 0.70 | 0.60 | 0.35 | 0.05 | 0.35 | 0.25 |
  | Lush Bloom | 0.70 | 0.78 | 0.30 | 0.10 | 0.65 | 0.55 | 0.40 | 0.12 | 0.75 | 0.90 |
  | Mid Plate | 0.55 | 0.60 | 0.40 | 0.15 | 0.65 | 0.53 | 0.50 | 0.08 | 0.55 | 0.45 |
  | Deep Sea | 0.85 | 0.82 | 0.50 | 0.18 | 0.72 | 0.62 | 0.30 | 0.10 | 1.00 | 0.60 |

- **Fresh-block re-arm**: landing a new Ocean block re-pushes
  `oceanSize` post-splice (ProcessorChain.cpp:473, :508-513) — the
  documented fresh-block law (benign today only because NSDMI == row
  defaults; the re-arm keeps it authoritative).
- **Testbed**: the gallery tile shot covers the ocean defaults
  (TileShot.cpp:259-260); the selftest asserts the strip shows the static
  mode line + visible preset bar + a tooltip that promises no mode menu
  (SelfTests.cpp:5621-5669). `ChainRoundTrip.OceanFactoryPresetSeedsApplyAndRender`
  (effect_ui_scale_tests.cpp:635) pins the preset seeds through the real
  state path.

## Shared math & cross-integration

The engine consumes the shared `FastWaveTables` (`tanhSat`, `sinPhase` —
max abs err 1.47e-6 / 1.19e-6 vs std) and carries a **local** denormal
guard (`ODenormals.hpp`, `ScopedFlushDenormals` — the house
never-cross-include rule; protects direct engine consumers like DspTests,
OceanReverb.cpp:232-238). The M/S width law is the same tapered piecewise
Spring uses; the LFO phase accumulator is double per line with detuned
per-line rate offsets (`lfoOffsets()`, OceanReverb.h) so the motion never
repeats. Per-stage allpass coefficients use a deterministic golden-angle
spread walk in [0.70, 1.00] with the 0.949 stability clamp at the use
site (`fillSpreadFactors`, OceanReverb.cpp:49-61) — no Random stream, so
renders stay bit-identical.

## CPU ceilings & tests

Ocean budget (Wave D, reverb_ceiling_p0_tests.cpp): worst-case config
`oceanReverbWorstCaseParams()` = size 1.0 / feedback 1.0 / damping 0.0
(:556-563); measured 2026-12-12 (this machine, GCC O2 RelWithDebInfo):
clean warm avg **61.4 µs**/block (p95 63.5), loaded runs avg 82.0, batch
page-in outlier max 267.1 (scheduler artifact — the same class
RackReverbModeCpuGuard documents). Cap policy mirrors RackReverb (house
keep-efficient relaxation): `kOceanReverbCeilingUs = 250` (3× the worst
observed avg) / `kOceanReverbSpikeUs = 1100` (4× the worst observed max),
:595-596; guard headroom ≈ 4.2×. `ReverbCeiling.OceanReverbCpuBaseline` /
`OceanReverbCpuGuard` are registered in the **BENCHMARK_TESTS** tier of
`script/test-dsp.sh` (:122-126).

Test contract: **20 TESTs** in `test/src/ocean_reverb_effect_tests.cpp`
(all `OceanReverbTest`): ParamsClamp, ZeroLatency, DerivedConstants,
AllKnobsBoundedFinite (full knob sweep, **no exemptions** — Ocean has no
inert mode), TailIsAudible, FeedbackIncreasesTail, SizeChangesResponse,
ModIsLive, FullScaleBlockIsFinite, LoopGainCappedForEveryDial,
RateScalingEqualDuration, WidthIsMSReshape, BloomIsLiveDecorrelation,
NonFiniteInputRecovers, SameRateRepreparePreservesTail,
DeterminismBitIdentical, SizeStepIsSmoothed, MaxTailRingsForSeconds,
DampingIsLiveAcrossRange, DampingLawSquaredBandShape — plus the default-
tier `OceanReverbCharacterProbe.CharacterMetrics`. Decay-law guards
assert the decay law, never a silence floor (`MaxTailRingsForSeconds`:
late/early RMS ratio 0.73 vs the 0.25 bound — the 0.9995 cap barely
decays, so a ratio bound catches a click's collapse-to-zero).

Budget note (cross-link): the [reverb-families](reverb-families.md) page
keeps the Spring and Retro budget notes; the FDN write law that lived
there now lives on this page.