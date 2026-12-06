---
type: effect-system
title: BBD Chorus effect system
description: The BBD Chorus block — a port of jpcima/ensemble-chorus (BSL-1.0) with a 6-line bucket-brigade engine — covering its signal chain, parameter laws, the 2026-12 audio-defect wave (Clarity liveness, onset blowup, ensemble detune, authenticity noise/rails), and the inherited upstream delay-geometry conventions.
tags: [effect, bbd, chorus, bucket-brigade, dsp, analog-modeling]
verified:
  - by: openwiki/0.9.0
    at: 2026-12-06T06:54:19.032Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-390a91d8a8e804df9064d506
    resource: repo://plugin/include/effects/bbdchorus/BbdChorus.h
  - id: openwiki-source-86a7d7c660cec0f642ce0142
    resource: repo://plugin/src/effects/bbdchorus/bbd.cpp
  - id: openwiki-source-b7114d2c5eb3e341a5d2bdaa
    resource: repo://plugin/src/effects/bbdchorus/lfos.cpp
  - id: openwiki-source-906b35776f47040ec6806bce
    resource: repo://plugin/src/ProcessorState.cpp
  - id: openwiki-source-cbfd7c9269d929e96fa96515
    resource: repo://test/src/bbd_chorus_tests.cpp
generated: { by: "pi", at: "2026-12-05T23:52:38.436Z" }
---

# BBD Chorus effect system

BBD Chorus is a TONE3000 effect block ported from **jpcima/ensemble-chorus**
(BSL-1.0, pinned upstream `59baeb86b8851f521bc8162e22e3f15061662cc3`) — the
same upstream convention family the Studio Chorus BBD laws reference. It
models a 6-line bucket-brigade chorus with slow/fast clock LFO pairs,
regeneration, wave select, anti-alias and output LPFs.

## Signal chain

Per line: sample-and-hold **grain** read (the value is held/quantized between
clock ticks — this held read *is* the BBD grain) blended with a
linearly-interpolated fractional read; cubic waveshaper; compressor (envelope
follower driving the divider); expander. The Clean toggle (default ON) routes
the signal down a gain stage into the grain stage and makes it up afterwards,
with shaper/noise off — under Clean, **Clarity stays live** (it is *not*
overridden; see the migration note below). Line routing gains: lines fed by
both L|R get 0.70710678 at input and routing so summed lines stay at unity.

## Parameter laws

- **Delay**: 0..1 → design delay `nstages/(2·clock)`; clock clamped by the
  knob range. The ACTUAL line delay is one full lap ≈ **2× the design value**
  — an upstream jpcima convention, inherited deliberately (see below).
- **Stages**: 0..1 → 5 detents 512/1024/2048/4096/8192
  (`stagesFromParam`).
- **Detune/rndamt**: with rndamt > 0 each LFO's detune target is redrawn
  every 50–200 ms (per-LFO randomized) within ±2% (`maxDet = 0.02·rndamt`)
  and slewed through a ~20 ms one-pole (`slew = ts·50`), so redraws glide
  instead of stepping — a true ensemble wander rather than the old per-sample
  noise. rndamt = 0 leaves `f_hz` exact and the render bit-identical.
- **Width**: M/S side gain on the wet signal.
- **Clean**: 0/1 toggle, default ON.

## The 2026-12 audio-defect wave

- **Clarity was bit-inert at defaults**: the engine carried
  `if (params_.clean>0.5) cl=1.0;` — with Clean default ON, Clarity did
  nothing. The override was deleted so Clarity controls interpolation+LPF
  under Clean too. Because old saves encoded the override sound, saves now
  carry a **`bbdChorusClarityLiveV1`** marker (ProcessorState.cpp:411): for
  saves with the marker the restore-time clean→clarity remap is a no-op;
  legacy saves (no marker) are still remapped so they sound as they were
  saved with.
- **Onset blowup fixed**: the compressor divider had a 1e-5 floor, so a
  silence-to-signal onset drove the divider into a ~55–65 ms later +51…+68 dB
  burst (engine impulse +51.3 dB, wrapper-defaults +67.6 dB). Fix:
  `kCompressorDividerFloor = 0.01` (bbd.cpp:20) plus a `bbdin` clamp to ±4
  (bbd.cpp:179). Result: impulse −32.7 dB, wrapper-defaults −25.7 dB, max-regen
  peak 8.92 → −0.376, **steady-state bit-identical**, regen repeats monotonic.
  A pure additive-average refinement was rejected because +0.01 added to the
  average eroded the h3 character by 35.9% — below the >40% drop gate
  `CleanToggleReducesOddHarmonics` requires (noted at bbd.cpp:174).
- **AGC gulp investigated, not "fixed"**: the post-transient level dip was an
  impulse-crest artifact — real 8-kick material shows ±0.2 dB.
- **Authenticity layers**: clock-feedthrough impulse ~−70 dBFS per write tick
  (MN3200-class charge injection, bbd.cpp:22); per-stage noise scaled by
  quarter-power `(nstages/1024)^0.25` (bbd.cpp:150) — the wave's first sqrt
  law still spread idle noise linearly because the expander squares the
  floor; the quarter-power law keeps "more delay time = more noise" at half
  the slope (idle floor −118…−93.5 dBFS region); rail soft-clip linear below
  `kRailKnee = 0.8`, tanh-saturating to ±`kRailAsymptote = 1.6` (bbd.cpp:27-28).
- **Delay geometry verified innocent**: the "actual delay ≈ 2× design" and
  the 4096/8192 detent travel quirks were checked against upstream
  (`/2` convention shared with jpcima) — inherited convention, documentation
  fix only; the per-detent table lives at `bbdChorusDelay` in ChainBlock.h.

## Tests

`test/src/bbd_chorus_tests.cpp` (12 TESTs) is the guard suite: bit-identity /
hash pins (rndamt=0 renders unchanged by the ensemble machinery),
`CleanToggleReducesOddHarmonics` (>40% drop), onset/regen ceiling guards, and
the parameter-law tests. The suite sits in the standing DspTests baseline
regime documented in `/openwiki/build-and-ops/dsp-test-suite.md`.
