---
type: "Reference"
title: "Studio Reverb (24-voice modelled reverb block)"
openwiki_generated: true
verified:
  - by: openwiki/0.9.0
    at: 2026-11-28T05:26:54.449Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-a39b5bf3f0c2579fe0c85ecb
    resource: repo://plugin/include/effects/studioreverb/StudioReverb.h
  - id: openwiki-source-b81d64eb49508d1843cd096c
    resource: repo://plugin/src/effects/studioreverb/engine/EngineConfigTables.cpp
  - id: openwiki-source-2e9c3b61befbb3c97dbac048
    resource: repo://plugin/src/effects/studioreverb/engine/legacy/DattorroTank.cpp
  - id: openwiki-source-7bf419e66554e92ea8a4e0f0
    resource: repo://plugin/src/effects/studioreverb/engine/ParamTables.hpp
  - id: openwiki-source-0fb5ab4eaeb790ad1e1e6b27
    resource: repo://plugin/src/effects/studioreverb/engine/SREngineCore.hpp
  - id: openwiki-source-6922f44ba66fcb22426ea8b8
    resource: repo://plugin/src/effects/studioreverb/StudioReVerb.cpp
  - id: openwiki-source-188eb58cae406426dba902dc
    resource: repo://plugin/src/Processor.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-906b35776f47040ec6806bce
    resource: repo://plugin/src/ProcessorState.cpp
  - id: openwiki-source-7fb62e48416333f990bd3d93
    resource: repo://plugin/ui/views/gallery/EffectTile.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-05dcef769cd0433b1611a35e
    resource: repo://test/src/studio_reverb_small_room_wild_tests.cpp
  - id: openwiki-source-af825eacb752860ea9313dd9
    resource: repo://test/src/studio_reverb_state_restore_tests.cpp
  - id: openwiki-source-ccb8fb926b1af7486149bed6
    resource: repo://test/src/studio_reverb_sweep_tests.cpp
generated: { by: "pi", at: "2026-11-28T05:26:54.449Z" }
---

# Studio Reverb (24-voice modelled reverb block)

The Studio ReVerb block is a 24-voice modelled reverb added to the chain. It is
registered as `EffectKind::StudioReverb` (chain string `"studioreverb"`) and follows
the house effect-block contract: params live in `plugin/include/ChainBlock.h`,
serialization and param dispatch in `plugin/src/ProcessorChain.cpp`, prepare/process
in `plugin/src/Processor.cpp`, and the DSP in `plugin/src/effects/studioreverb/`.

## Params and state

The block carries 13 params: `studioReverbMode` (0..23, voice), `studioReverbSpace`
(0/1/2, space voicing), and 11 0..1 knobs (Decay, Pre, Size, Diffuse, LoCut, HiCut,
Tone, Width, ModRate, ModDepth, Duck). All 13 are stored through the four state
places (Processor param tree, ProcessorChain row, ChainState, and preset capture).

## Space voicing (Tight / Normal / Lush)

`plugin/src/effects/studioreverb/StudioReVerb.cpp` defines three `SpaceTuning`
constants that scale the voice tables:

| Mode   | Index | preMax | decayMax | mixScale | sizeScale | diffuseScale |
|--------|-------|--------|----------|----------|-----------|--------------|
| Tight  | 0     | 60 ms  | 10 s     | 0.80     | 0.70      | 0.75         |
| Normal | 1     | 80 ms  | 12 s     | 0.85     | 0.78      | 0.82         |
| Lush   | 2     | 250 ms | 30 s     | 1.00     | 1.00      | 1.00         |

Normal is the default. `mixScale` caps the house mix applied in
`plugin/src/Processor.cpp`; the pre/decay maxima cap the skewed knob ranges;
size/diffusion are scaled before reaching the engine.

## Knob mapping (host 0..1 -> DSP)

Skewed params (Decay, Predelay) take the host 0..1 value **straight into
`dspFromHost`** — no `rangeFrom01` pre-conversion. An earlier double conversion
clamped the sweep to the range max across most of the knob. Measured 50% pins:
Tight 1.932 s / 10.61 ms, Normal 2.286 s / 14.14 ms, Lush 5.468 s / 44.19 ms.
Endpoints: 0.2 s / 0 ms up to 30 s / 250 ms (Lush) and 10 s / 60 ms (Tight).

## Per-voice mod re-seeding

On a `studioReVerbMode` change, `ProcessorChain` `updateBlockParam` re-seeds the
block's `modRate`/`modDepth` params to the selected voice's factory 0..1 values
(via `rangeTo01`). New blocks start at voice 0's values. Knob writes after a mode
change are kept, and state restore does not clobber them. This fixes the wild
5 Hz / default-0.4 wobble that previously overrode every voice's calm factory mod
(and made Small Room, voice 11, sound modulated).

Both the mode-change path and the restore path call the same
`ChainBlock::studioReVerbSeedVoiceMod()` helper (single source of truth; maps the
current mode to its voice's factory `modRate`/`modDepth` via `srverb::rangeTo01`).

## State persistence

The ValueTree state path (`plugin/src/ProcessorState.cpp`) persists
`studioReVerbMode/Decay/Pre/Size/Diffusion/LoCut/HiCut/Tone/Width/Duck` +
`Space` on save, and reads them back with `jlimit` (former defaults as
fallbacks) on load, immediately followed by `studioReVerbSeedVoiceMod()`
before `setParams`. `modRate`/`modDepth` are **deliberately not persisted** —
mod is the voice's built-in and every restore re-seeds it, so a stale wild value
from a pre-voicing save cannot survive a load.

This fixed a silent-voice-loss bug: the state path previously persisted only
`studioReverbSpace`, so every restore fell back to the `ChainBlock` defaults
(mode 0 + voice-0 factory mod 1.51 Hz / 0.37) — a saved Small Room came back as
a wobbling Plate.

## Voice list (24)

Combo order: Plate, Vintage Plate, Gold Plate, Dark Plate, Surf '63 Spring, Bright
Hall, Hall, Cathedral, 78 Digital, 79 Chamber, Large Chamber, Small Room, Medium
Room, Live Room, Tiled Room, Ambience, 80s Gated, Reverse Taps, Black Hole, Deep
Blue Day, Nonlinear Small, Nonlinear Medium, Nonlinear Large, Nonlinear Huge.

## Engine and latency

`SREngineCore` (`plugin/src/effects/studioreverb/engine/SREngineCore.hpp`) is zero
host latency: `getLatencySamples() == 0` and in-place `process`.
`processBlock` clips input to 8192-sample blocks — test renders must respect that
(mod-knob liveness needs 0.75 s settle renders, `kModRenderLen = 36000`).

## UI

- Gallery tile (`plugin/ui/views/gallery/EffectTile.cpp`): 2-row knob strip, mode
  combo, and a 3-state space cycle button beside it.
- Node strip (`plugin/ui/views/nodeview/NodeView.cpp`): `[mode] [space] [Presets]
  [Default] [Save] [Delete]`; the space button carries a per-mode help tooltip.

## Mode smear

Mode smear is a per-voice delay-read wander (the tank's read pointer drifts by
`depthSamples` at `rateHz`), applied by `DattorroTank::setModeSmear` (depth
clamped 0..512 samples, rate 0.001..5 Hz, active only when depth > 1e-3) and
configured from `kModeSmearByName` in
`plugin/src/effects/studioreverb/engine/EngineConfigTables.cpp`. It is engine
calibration, independent of the ModRate/ModDepth knobs; an unlisted name or
depth 0 is bit-null (off). `SRVERB_MODESMEAR="depthSamp,rateHz"` overrides for
rebuild-free sweeps. Current rows: Ambience {80, 2.5}, Vintage Gold Plate
{40, 2.5}, Deep Blue Day {100, 2.0}, Small Drum Room {0, 0}.

Voice 11 (Small Room) mode smear is intentionally disabled ({0, 0}; it was
{300, 2.5}) — a user-approved calm-room product decision. The 300-sample @
2.5 Hz wander read as "wild" on bright tones (a 440 Hz cycle is ~109 samples,
so ±300 samples is ±17 rad of phase modulation); measured spectral sidebands
at 440 ± 2.5 Hz were 2.49x the carrier with smear on and 0.70x (unmodulated
baseline) with it off.

## Tests

`test/src/studio_reverb_sweep_tests.cpp` renders all 24 voices x 3 space modes x 11
knobs and asserts `KnobsAreLiveAndBounded` (0/0.25/0.5/0.75/1 sweeps, 1e-5 rel-L2
liveness margin, `|x| < 1.5` finiteness) plus `TailDecaysAfterBurst`; all 151
tests pass.

`test/src/studio_reverb_state_restore_tests.cpp` (suite `StudioReverbStateRestore`,
4 tests) covers the state path: `VoiceAndKnobsRoundTripState` (mode 11 + knobs
survive a real `getStateInformation` blob round trip),
`StaleWildModInStateIsReseeded` (a pre-voicing 0.25/0.4 snapshot comes back with
the voice's factory mod), `LegacyStateRestoresVoiceZeroBuiltInMod` (bare block
trees keep working), and `SmallRoomFactoryModIsCalmVsWild` (differential render:
voice 11 factory mod LFO swing 4.6e-10 — silent — vs 7.7e-3 for the old restored
state).
