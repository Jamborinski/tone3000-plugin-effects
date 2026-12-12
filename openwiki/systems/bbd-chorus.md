---
type: "Reference"
title: "BBD Chorus"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-07T04:14:01.544Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-07T04:14:01.544Z
sources:
  - id: openwiki-source-1b616c524d822ae0df49f6a6
    resource: repo://plugin/include/effects/bbdchorus/bbd.h
  - id: openwiki-source-390a91d8a8e804df9064d506
    resource: repo://plugin/include/effects/bbdchorus/BbdChorus.h
  - id: openwiki-source-36b018aee910cd1d3f5cedd2
    resource: repo://plugin/include/effects/bbdchorus/lfos.h
  - id: openwiki-source-a126d8723372c450843e2b66
    resource: repo://plugin/src/effects/bbdchorus/BbdChorus.cpp
  - id: openwiki-source-b7114d2c5eb3e341a5d2bdaa
    resource: repo://plugin/src/effects/bbdchorus/lfos.cpp
  - id: openwiki-source-cbfd7c9269d929e96fa96515
    resource: repo://test/src/bbd_chorus_tests.cpp
---

# BBD Chorus

`EffectKind::BbdChorus` — an ensemble-chorus BBD chorus port. The DSP is a
derived work under **BSL-1.0**, with the BBD line model after C. Raffel
(MIT, DAFX 2010); attribution lives in the source-file headers
(`plugin/include/effects/bbdchorus/BbdChorus.h`, `bbd.h`, `bbd.cpp`). Note:
`THIRD-PARTY-NOTICES.md` currently covers only the wet-delay/reverb MIT
components — the BSL-1.0 entry is a tracked gap.

## Layout

Host class + ported cores under
`plugin/{include,src}/effects/bbdchorus/`: `BbdChorus` (host, param
funnel), `chorus` (full ensemble chorus), `bbd` (bucket-brigade line),
`lfos` (per-LFO modulation incl. ensemble detune), `dsp` (shared helpers).

## Bit-identity gating (the guard pattern)

Off-state renders must be bit-identical to the pre-effect signal. The
ensemble detune is gated by constant selection: `rndamt == 0` skips every
detune path (`lfos.h`) — detune applies ±2%·rndamt per LFO, redrawn every
50–200 ms and slewed. With the detune knob at 0, a render-compare against
a bypassed chain matches bit-for-bit. This is the repo's guard-pattern
catalog discipline: off-states are proven by rendering, not by reading code.

## Param maps worth knowing

- `stages`: 5 detents — 512/1024/2048/4096/8192.
- `wave`: 5 detents — Sine/Square/Saw/Ramp/Triangle.
- `delay`: design delay is nstages/(2·clock), but the ACTUAL line delay is
  one full lap ≈ 2× the design value (upstream convention); the per-detent
  table lives in `ChainBlock.h` (`bbdChorusDelay`).
- `mix`: wet gain is sqrt(mix) (0.5 → 0.707); the dry copy is the block Mix.
- `regen`: BBD line regen 0..0.5.

## Shared laws with sibling effects

- `width` is the M/S law's home: 0 = mono, 0.5 = stock/unity, 1 = extended
  (side gain on the WET only). JuneChorus applies the same landmarks to its
  2ch wet — decorrelated from an averaged input (two anti-phase voice
  pairs), not side-gained from split inputs.
- `clarity` is the one documented Clarity law: grain amount (1 − clarity)
  plus a wet LPF swept 24 kHz → 6 kHz exponentially (`BbdChorus.cpp
  applyParams`). 0 = full lo-fi grain, 1 = clean smoothed line.
- `clean` (default ON) is a gain-stage toggle: it steps down into the grain
  stage, makes up after, and turns shaper/noise off — Clarity is NOT
  overridden and stays live under Clean.

## Tests

25 TESTs in `test/src/bbd_chorus_tests.cpp` (family `BbdChorusTest`):
no-clipping-at-defaults, every knob-moves-the-sound coverage, and the
off-state render-compare guards.
