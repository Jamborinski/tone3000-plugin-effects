---
type: "Reference"
title: "Effects systems map"
description: "The 36 EffectKinds mapped to families, engine directories, and wiki pages, with the persistence-contract enum and the Timotheos clip permutation."
tags: [effects-map, reference, effect-kinds, routing]
verified:
  - by: openwiki/0.9.0
    at: 2026-12-21T01:36:00.016Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-5b698207f2cdacda582203ca
    resource: repo://plugin/include/effects/ampspring/AmpSpringDSP.h
  - id: openwiki-source-f3cd32295afbe764312069d6
    resource: repo://plugin/include/effects/c1chorus/C1Chorus.h
  - id: openwiki-source-bf96acd1df7b85a128b0bb8a
    resource: repo://plugin/include/effects/compressor/Compressor.h
  - id: openwiki-source-55cca1862380beb1c0358b46
    resource: repo://plugin/include/effects/delay/Delay.h
  - id: openwiki-source-9b7dbfaee199654bc5e74661
    resource: repo://plugin/include/effects/eptape/EpTapeDSP.h
  - id: openwiki-source-a96c3e6a6062309e86c426ba
    resource: repo://plugin/include/effects/oceanreverb/OceanReverb.h
  - id: openwiki-source-283997223c45550cf7f00a97
    resource: repo://plugin/include/effects/overdrive/Overdrive.h
  - id: openwiki-source-cae28cd39989113d05981d35
    resource: repo://plugin/include/effects/springreverb/SpringReverb.h
  - id: openwiki-source-d7453f8d409b0c39705afc9a
    resource: repo://plugin/include/effects/studiocompressor/StudioCompressor.h
  - id: openwiki-source-ab65d210c0da726dfeee04cc
    resource: repo://plugin/include/effects/timotheos/Timotheos.h
  - id: openwiki-source-a8540157acb6ebd19a0b793f
    resource: repo://plugin/src/effects/studiocompressor/StudioCompressor.cpp
  - id: openwiki-source-bd7cb93005bcd0c5f2a4130f
    resource: repo://plugin/src/effects/timotheos/Timotheos.cpp
  - id: openwiki-source-188eb58cae406426dba902dc
    resource: repo://plugin/src/Processor.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-0490e4977561f96691e5608f
    resource: repo://plugin/ui/core/AddMenuCategories.h
  - id: openwiki-source-91b4ff9757dfba3f149ba6d5
    resource: repo://plugin/ui/testbed/SelfTests.cpp
  - id: openwiki-source-7fb62e48416333f990bd3d93
    resource: repo://plugin/ui/views/gallery/EffectTile.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-949fdcdad6535ec560064216
    resource: repo://test/src/node_model_tests.cpp
generated: { by: "pi", at: "2026-12-21T01:36:00.016Z" }
---

# Effects systems map

The **36 EffectKinds**, their families, engine directories, and wiki
pages. Engines are described by their in-repo identifiers only.

## The enum is stable

`plugin/include/ChainBlock.h:65`:

```
enum class EffectKind { Delay, Chorus, Tremolo, Compressor, FetCompressor,
  Reverb, Convolution, Cabinet, Wave, Volume, StudioDelay, Overdrive,
  RetroReverb, SpringReverb, OceanReverb, BbdDelay, StudioReverb,
  StudioCompressor, TapeEcho, JuneChorus, BbdChorus, RackDelay,
  RackReverb, StudioChorus, UniMod, Imperator, Timotheos, EchoBoost,
  AmpTremolo, Vibrato, Phaser, AutoWah, C1Chorus, Stress8, AmpSpring,
  EpTape };
```

The order is the persistence contract — stored state references kinds by
position/name (`effectKindToString`/`effectKindFromString`), so the enum
never reorders. New kinds are APPENDED AT THE END: `EpTape` (2026-12-20,
kind string `"eptape"` in both map directions, `ChainBlock.h:101`/`:139`)
is the newest tail entry, after `AmpSpring` (2026-12-20, kind string
`"ampspring"` in both map directions, `ChainBlock.h:99`/`:136`), which
follows `Stress8` (2026-12-18, kind string `"stress8"` in both map
directions, `ChainBlock.h:98`/`:135`), which follows `C1Chorus`
(2026-12-17, kind string `"c1Chorus"` in both map directions,
`ChainBlock.h:96`/`:132`), which follows `AutoWah` (2026-12-15, kind string
`"autowah"`). Every kind has an engine directory under
`plugin/include/effects/` (e.g. `studio_delay/`, `bbdchorus/`, `rackdelay/`,
`tremolo/`, `overdrive/`, `amptremolo/` — header-only; `vibrato/` —
`Vibrato.h` + `VDenormals.hpp` with the implementation in
`plugin/src/effects/vibrato/Vibrato.cpp`; `phaser/` — `Phaser.h` +
`PhDenormals.hpp` with the implementation in
`plugin/src/effects/phaser/Phaser.cpp`; `autowah/` — `AutoWah.h` +
`AWDenormals.hpp` with the implementation in
`plugin/src/effects/autowah/AutoWah.cpp`; `c1chorus/` — `C1Chorus.h` +
`C1Denormals.hpp` with the implementation in
`plugin/src/effects/c1chorus/C1Chorus.cpp`; `stress8/` — `Stress8DSP.h` +
`Stress8Ranges.h` with the implementation in
`plugin/src/effects/stress8/Stress8DSP.cpp`; `ampspring/` — `AmpSpringDSP.h`
+ `AmpSpringRanges.h` with the implementation in
`plugin/src/effects/ampspring/AmpSpringDSP.cpp`; `eptape/` — `EpTapeDSP.h`
+ `EpTapeRanges.h` with the implementation in
`plugin/src/effects/eptape/EpTapeDSP.cpp`).

**Dispatch law (the fallback trap):** the process dispatch in
`plugin/src/Processor.cpp` ends in a bare `else` that runs the Tremolo
engine (`block->tremolo.process(buffer)`). Every kind — new ones included —
needs an explicit `else if (block->effectKind == …)` branch BEFORE that
fallback; `EpTape` rides at `Processor.cpp:2012` (its prepare/latency arm
at `:541` — latency is always 0, every stage causal), `AmpSpring` rides at
`Processor.cpp:2004` (its prepare/latency arm
at `:536` — latency is always 0, every stage causal), `Stress8` rides at
`Processor.cpp:1977` (its `prepare` arm at `:907`), `C1Chorus` rides at
`Processor.cpp:1963` (its `prepare` arm at `:899` — the peak-meter store that
used to ride its process arm was removed with the meter in `0b514c17`),
`AutoWah` rides at `Processor.cpp:1944` (its `prepare` arm at `:896`),
`Phaser` rides at `Processor.cpp:1942` (its `prepare` arm `:895`), `Vibrato`
rides at `Processor.cpp:1940` (its `prepare` at `:894`), `AmpTremolo` at
`:1997` (prepare `:869`). A new kind without an explicit branch silently
renders through Tremolo.

**Add-menu law:** both add menus build from ONE shared table
(`plugin/ui/core/AddMenuCategories.h` — seven categories: Utility, Delays,
Reverb, Modulation, Dynamics, Drive, Amp) holding 37 leaves: the 36
EffectKinds plus the NAM Amp tile (a `ChainBlockType` surface, not an
`EffectKind`). A kind missing from every category is not addable; the
UiTestbed inventory pins assert the counts per category
(`{2, 6, 8, 11, 4, 4, 2}` at `SelfTests.cpp:1404` — Delays 6 with `eptape`
the last leaf right after `rackDelay`, total 37 at `SelfTests.cpp:1428`
and `:1469`; the palette pin is 37 at `node_model_tests.cpp:90` with
`eptape` in Delays, old pins 36/35/34/33/32/31/30
recorded in the in-test comments). Vibrato, Phaser, AutoWah, C1Chorus,
Stress8, AmpSpring and EpTape each have dedicated help keys
(`addEffectVibrato`,
`addEffectPhaser`, `addEffectAutoWah`, `addEffectC1Chorus`,
`addEffectStress8`, `addEffectAmpSpring`, `addEffectEpTape` — EP Tape is
the 6th Delays leaf, right after Rack Delay); AmpTremolo still reuses the
Tremolo add-help key (no dedicated copy yet).

## Delay family

| Kind | Engine dir | Page |
|---|---|---|
| Delay | `delay/` (house feedback delay, model-less; shares the dir with `RackDelay.h` + `WetDelayBuffer.h`) | [rack-delay](rack-delay.md) |
| StudioDelay | `studio_delay/` | [studio-delay](studio-delay.md) |
| RackDelay | `rackdelay/` | [rack-delay](rack-delay.md) |
| TapeEcho | `tapeecho/` | [tape-echo](tape-echo.md) |
| BbdDelay | `bbd_delay/` | [bbd-delay](bbd-delay.md) |
| EpTape | `eptape/` (stereo tape echo — tape preamp Early/Late × fractional multi-head delay line, varispeed wobble, sound-on-sound loop; added 2026-12-20) | [ep-tape](ep-tape.md) |

## Chorus & modulation family

| Kind | Engine dir | Page |
|---|---|---|
| Chorus | `chorus/` | [studio-chorus](studio-chorus.md) |
| StudioChorus | `chorus/` core | [studio-chorus](studio-chorus.md) |
| JuneChorus | `junechorus/` | [june-chorus](june-chorus.md) |
| BbdChorus | `bbdchorus/` | [bbd-chorus](bbd-chorus.md) |
| C1Chorus | `c1chorus/` (dedicated classic 512-stage BBD chorus ensemble — the 2026-12 eight-mode lineup behind a display-only two-family menu (Chorus 0/2/3/4, Vibrato 1/5/6/7), single-intensity-knob law, vibrato dry-mute, dry-left/wet-right spread) | [c1-chorus](c1-chorus.md) |
| UniMod | `unimod/` | [uni-mod](uni-mod.md) |
| Vibrato | `vibrato/` (dedicated pitch vibrato — Classic/Tape/Modern/Random family menu, capped feedback) | [vibrato](vibrato.md) |
| Phaser | `phaser/` (dedicated 4-mode allpass-chain phaser — Classic/Deep/Modern/Drift, bipolar feedback, wet-only, latency 0) | [phaser](phaser.md) |
| AutoWah | `autowah/` (dedicated 4-mode envelope filter — Vowel/Throat/Quack/Swell × Up/Down, log drive law, TPT SVF, Quack default, wet-only, latency 0) | [autowah](autowah.md) |
| Tremolo | `tremolo/` | documented via this map + source (`effects/tremolo/`) |
| AmpTremolo | `amptremolo/` (header-only; vintage tube-amp tremolo — Optical/Bias/Harmonic styles) | [amp-tremolo](amp-tremolo.md) |

## Compression family

| Kind | Engine dir | Page |
|---|---|---|
| Compressor | `compressor/` (five laws) | [compressor](compressor.md) |
| FetCompressor | `fetcompressor/` | [compressor](compressor.md) |
| StudioCompressor | `studiocompressor/` (eight characters, MC-2-class multi-comp engine) | [studio-compressor](studio-compressor.md) |
| Stress8 | `stress8/` (dual-axis dynamics compressor — six oversampled color modes × five dynamics laws, eight detector shapes, tunable HPF + 3-band post EQ, 7-row factory preset set; added 2026-12-18) | [stress-8](stress-8.md) |

## Reverb family

| Kind | Engine dir | Page |
|---|---|---|
| StudioReverb | `studioreverb/` | [studio-reverb](studio-reverb.md) |
| RackReverb | `rackreverb/` | [rack-reverb](rack-reverb.md) |
| Reverb / RetroReverb | `reverb/`, `retroreverb/` | [reverb-families](reverb-families.md) |
| SpringReverb | `springreverb/` | [spring-reverb](spring-reverb.md) |
| AmpSpring | `ampspring/` (display name **Vintage Spring** — model-based stereo spring-tank DSP: 8 tank characters × 5 preamp voices (Clean/Tube/FET/Germ/HiFi) × 3 mix modes (Pre/Verb/Duck), bipolar Dwell input gain (−24..+24, centre 0 dB), Mod Rate/Depth drift LFO (off at the factory), K-weighted loudness-matched across all 8 models; added 2026-12-20) | [vintage-spring](vintage-spring.md) |
| OceanReverb | `oceanreverb/` (six-mode axis: Hall/Tape/Gated/Shimmer/Surf/Swell — display names via `OceanReverb::modeName()`; enums `kSpringBed`/`kTankBed` and indices 4/5 unchanged — on a 16-line Hadamard FDN) | [ocean-reverb](ocean-reverb.md) |
| Convolution | `conv/` | [ir-convolution](ir-convolution.md) |

## Drive family

| Kind | Engine dir | Page |
|---|---|---|
| Imperator | `imperator/` | documented via this map + source |
| Timotheos | `timotheos/` | documented via this map + source |
| EchoBoost | `echoboost/` | documented via this map + source |

All three expose `Clip` (Open/Soft/Hard) and `Supply` (9V/12V/18V) as
`CycleToggle` strips in the gallery tile and node view. Timotheos clip is a
**storage/display permutation**: display order Open/Soft/Hard maps to
stored ints 1/2/0 through mirrored swap tables in `EffectTile.cpp`
(`kTimotheosClipStored`/`kTimotheosClipCellOfStored`,
`EffectTile.cpp:73-74`) and `NodeView.cpp` (the mode line routes through
the same tables), so the save contract and the clip-order fidelity pins
never move. Timotheos `Supply` scales the saturation rail window
(`supplyRailSlope = 0.148`, `plugin/src/effects/timotheos/Timotheos.cpp`):
peak amplitude rises monotonically 3.196 (9V) < 4.615 (12V) < 6.033 (18V)
at Drive 4.0, and the scaling factor is exactly 1 at the first stop, so a
default project renders bit-identically before and after the param existed.

## Tone & utility

| Kind | Engine dir | Page |
|---|---|---|
| Cabinet | `cabinet/` | [nam-amp-tone](nam-amp-tone.md) |
| Wave | `wave/` | [nam-amp-tone](nam-amp-tone.md) (tone-chain context) |
| Volume | `volume/` | documented via this map + source |
| Overdrive | `overdrive/` | documented via this map + source (mode nicknames are defaults-table keys, kept by de-brand ruling) |

Cross-cutting pages: [effects-invariants](effects-invariants.md)
(DSP contracts every engine preserves),
[stereo-width-lanes](stereo-width-lanes.md) (the shared
width laws), [presets-persistence](presets-persistence.md)
(state compatibility).
