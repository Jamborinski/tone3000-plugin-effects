---
type: "Reference"
title: "Effects systems map"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-07T21:43:29.279Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-09T22:11:11.926Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-390a91d8a8e804df9064d506
    resource: repo://plugin/include/effects/bbdchorus/BbdChorus.h
  - id: openwiki-source-bf96acd1df7b85a128b0bb8a
    resource: repo://plugin/include/effects/compressor/Compressor.h
  - id: openwiki-source-55cca1862380beb1c0358b46
    resource: repo://plugin/include/effects/delay/Delay.h
  - id: openwiki-source-de3c5ee2bd5f3612ee4c0dec
    resource: repo://plugin/include/effects/imperator/Imperator.h
  - id: openwiki-source-283997223c45550cf7f00a97
    resource: repo://plugin/include/effects/overdrive/Overdrive.h
  - id: openwiki-source-20ccbc7b2e0e740ecdc75d17
    resource: repo://plugin/include/effects/studio_delay/StudioDelay.h
  - id: openwiki-source-d7453f8d409b0c39705afc9a
    resource: repo://plugin/include/effects/studiocompressor/StudioCompressor.h
  - id: openwiki-source-a39b5bf3f0c2579fe0c85ecb
    resource: repo://plugin/include/effects/studioreverb/StudioReverb.h
  - id: openwiki-source-ab65d210c0da726dfeee04cc
    resource: repo://plugin/include/effects/timotheos/Timotheos.h
  - id: openwiki-source-a8540157acb6ebd19a0b793f
    resource: repo://plugin/src/effects/studiocompressor/StudioCompressor.cpp
  - id: openwiki-source-bd7cb93005bcd0c5f2a4130f
    resource: repo://plugin/src/effects/timotheos/Timotheos.cpp
  - id: openwiki-source-7fb62e48416333f990bd3d93
    resource: repo://plugin/ui/views/gallery/EffectTile.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
---

# Effects systems map

The **28 EffectKinds**, their families, engine directories, and wiki
pages. Engines are described by their in-repo identifiers only.

## The enum is stable

`plugin/include/ChainBlock.h:51`:

```
enum class EffectKind { Delay, Chorus, Tremolo, Compressor, FetCompressor,
  Reverb, Convolution, Cabinet, Wave, Volume, StudioDelay, Overdrive,
  RetroReverb, SpringReverb, OceanReverb, BbdDelay, StudioReverb,
  StudioCompressor, TapeEcho, JuneChorus, BbdChorus, RackDelay,
  RackReverb, StudioChorus, UniMod, Imperator, Timotheos, EchoBoost };
```

The order is the persistence contract — stored state references kinds by
position/name (`effectKindToString`/`effectKindFromString`), so the enum
never reorders. Every kind has an engine directory under
`plugin/include/effects/` (e.g. `studio_delay/`, `bbdchorus/`,
`rackdelay/`, `tremolo/`, `overdrive/`).

## Delay family

| Kind | Engine dir | Page |
|---|---|---|
<!-- openwiki: broken internal link [/openwiki/systems/rack-delay.md] link "/openwiki/systems/rack-delay.md" is root-absolute, which no real consumer resolves against the repository root (not a coding agent reading the page, not GitHub's Markdown renderer, not a local viewer); use a path relative to this file instead. Fix the href or restore the target, then delete this comment. -->
| Delay | `delay/` (house feedback delay, model-less; shares the dir with `RackDelay.h` + `WetDelayBuffer.h`) | [rack-delay](/openwiki/systems/rack-delay.md) |
<!-- openwiki: broken internal link [/openwiki/systems/studio-delay.md] link "/openwiki/systems/studio-delay.md" is root-absolute, which no real consumer resolves against the repository root (not a coding agent reading the page, not GitHub's Markdown renderer, not a local viewer); use a path relative to this file instead. Fix the href or restore the target, then delete this comment. -->
| StudioDelay | `studio_delay/` | [studio-delay](/openwiki/systems/studio-delay.md) |
<!-- openwiki: broken internal link [/openwiki/systems/rack-delay.md] link "/openwiki/systems/rack-delay.md" is root-absolute, which no real consumer resolves against the repository root (not a coding agent reading the page, not GitHub's Markdown renderer, not a local viewer); use a path relative to this file instead. Fix the href or restore the target, then delete this comment. -->
| RackDelay | `rackdelay/` | [rack-delay](/openwiki/systems/rack-delay.md) |
<!-- openwiki: broken internal link [/openwiki/systems/tape-echo.md] link "/openwiki/systems/tape-echo.md" is root-absolute, which no real consumer resolves against the repository root (not a coding agent reading the page, not GitHub's Markdown renderer, not a local viewer); use a path relative to this file instead. Fix the href or restore the target, then delete this comment. -->
| TapeEcho | `tapeecho/` | [tape-echo](/openwiki/systems/tape-echo.md) |
<!-- openwiki: broken internal link [/openwiki/systems/bbd-delay.md] link "/openwiki/systems/bbd-delay.md" is root-absolute, which no real consumer resolves against the repository root (not a coding agent reading the page, not GitHub's Markdown renderer, not a local viewer); use a path relative to this file instead. Fix the href or restore the target, then delete this comment. -->
| BbdDelay | `bbd_delay/` | [bbd-delay](/openwiki/systems/bbd-delay.md) |

## Chorus & modulation family

| Kind | Engine dir | Page |
|---|---|---|
<!-- openwiki: broken internal link [/openwiki/systems/studio-chorus.md] link "/openwiki/systems/studio-chorus.md" is root-absolute, which no real consumer resolves against the repository root (not a coding agent reading the page, not GitHub's Markdown renderer, not a local viewer); use a path relative to this file instead. Fix the href or restore the target, then delete this comment. -->
| Chorus | `chorus/` | [studio-chorus](/openwiki/systems/studio-chorus.md) |
<!-- openwiki: broken internal link [/openwiki/systems/studio-chorus.md] link "/openwiki/systems/studio-chorus.md" is root-absolute, which no real consumer resolves against the repository root (not a coding agent reading the page, not GitHub's Markdown renderer, not a local viewer); use a path relative to this file instead. Fix the href or restore the target, then delete this comment. -->
| StudioChorus | `chorus/` core | [studio-chorus](/openwiki/systems/studio-chorus.md) |
<!-- openwiki: broken internal link [/openwiki/systems/june-chorus.md] link "/openwiki/systems/june-chorus.md" is root-absolute, which no real consumer resolves against the repository root (not a coding agent reading the page, not GitHub's Markdown renderer, not a local viewer); use a path relative to this file instead. Fix the href or restore the target, then delete this comment. -->
| JuneChorus | `junechorus/` | [june-chorus](/openwiki/systems/june-chorus.md) |
<!-- openwiki: broken internal link [/openwiki/systems/bbd-chorus.md] link "/openwiki/systems/bbd-chorus.md" is root-absolute, which no real consumer resolves against the repository root (not a coding agent reading the page, not GitHub's Markdown renderer, not a local viewer); use a path relative to this file instead. Fix the href or restore the target, then delete this comment. -->
| BbdChorus | `bbdchorus/` | [bbd-chorus](/openwiki/systems/bbd-chorus.md) |
<!-- openwiki: broken internal link [/openwiki/systems/uni-mod.md] link "/openwiki/systems/uni-mod.md" is root-absolute, which no real consumer resolves against the repository root (not a coding agent reading the page, not GitHub's Markdown renderer, not a local viewer); use a path relative to this file instead. Fix the href or restore the target, then delete this comment. -->
| UniMod | `unimod/` | [uni-mod](/openwiki/systems/uni-mod.md) |
| Tremolo | `tremolo/` | documented via this map + source (`effects/tremolo/`) |

## Compression family

| Kind | Engine dir | Page |
|---|---|---|
<!-- openwiki: broken internal link [/openwiki/systems/compressor.md] link "/openwiki/systems/compressor.md" is root-absolute, which no real consumer resolves against the repository root (not a coding agent reading the page, not GitHub's Markdown renderer, not a local viewer); use a path relative to this file instead. Fix the href or restore the target, then delete this comment. -->
| Compressor | `compressor/` (five laws) | [compressor](/openwiki/systems/compressor.md) |
<!-- openwiki: broken internal link [/openwiki/systems/compressor.md] link "/openwiki/systems/compressor.md" is root-absolute, which no real consumer resolves against the repository root (not a coding agent reading the page, not GitHub's Markdown renderer, not a local viewer); use a path relative to this file instead. Fix the href or restore the target, then delete this comment. -->
| FetCompressor | `fetcompressor/` | [compressor](/openwiki/systems/compressor.md) |
<!-- openwiki: broken internal link [/openwiki/systems/studio-compressor.md] link "/openwiki/systems/studio-compressor.md" is root-absolute, which no real consumer resolves against the repository root (not a coding agent reading the page, not GitHub's Markdown renderer, not a local viewer); use a path relative to this file instead. Fix the href or restore the target, then delete this comment. -->
| StudioCompressor | `studiocompressor/` (eight characters, MC-2-class multi-comp engine) | [studio-compressor](/openwiki/systems/studio-compressor.md) |

## Reverb family

| Kind | Engine dir | Page |
|---|---|---|
<!-- openwiki: broken internal link [/openwiki/systems/studio-reverb.md] link "/openwiki/systems/studio-reverb.md" is root-absolute, which no real consumer resolves against the repository root (not a coding agent reading the page, not GitHub's Markdown renderer, not a local viewer); use a path relative to this file instead. Fix the href or restore the target, then delete this comment. -->
| StudioReverb | `studioreverb/` | [studio-reverb](/openwiki/systems/studio-reverb.md) |
<!-- openwiki: broken internal link [/openwiki/systems/rack-reverb.md] link "/openwiki/systems/rack-reverb.md" is root-absolute, which no real consumer resolves against the repository root (not a coding agent reading the page, not GitHub's Markdown renderer, not a local viewer); use a path relative to this file instead. Fix the href or restore the target, then delete this comment. -->
| RackReverb | `rackreverb/` | [rack-reverb](/openwiki/systems/rack-reverb.md) |
<!-- openwiki: broken internal link [/openwiki/systems/reverb-families.md] link "/openwiki/systems/reverb-families.md" is root-absolute, which no real consumer resolves against the repository root (not a coding agent reading the page, not GitHub's Markdown renderer, not a local viewer); use a path relative to this file instead. Fix the href or restore the target, then delete this comment. -->
| Reverb / RetroReverb / SpringReverb / OceanReverb | `reverb/`, `retroreverb/`, `springreverb/`, `oceanreverb/` | [reverb-families](/openwiki/systems/reverb-families.md) |
<!-- openwiki: broken internal link [/openwiki/systems/ir-convolution.md] link "/openwiki/systems/ir-convolution.md" is root-absolute, which no real consumer resolves against the repository root (not a coding agent reading the page, not GitHub's Markdown renderer, not a local viewer); use a path relative to this file instead. Fix the href or restore the target, then delete this comment. -->
| Convolution | `conv/` | [ir-convolution](/openwiki/systems/ir-convolution.md) |

## Drive family

| Kind | Engine dir | Page |
|---|---|---|
| Imperator | `imperator/` | documented via this map + source |
| Timotheos | `timotheos/` | documented via this map + source |
| EchoBoost | `echoboost/` | documented via this map + source |

All three expose `Clip` (Open/Soft/Hard) and `Supply` (9V/12V/18V) as
`CycleToggle` strips in the gallery tile and node view. Timotheos clip is a
**storage/display permutation**: display order Open/Soft/Hard maps to stored
ints 1/2/0 through mirrored swap tables in `EffectTile.cpp` and
`NodeView.cpp` (the mode line routes through the same tables), so the save
contract and the clip-order fidelity pins never move. Timotheos `Supply`
scales the saturation rail window (`supplyRailSlope = 0.148`,
`plugin/src/effects/timotheos/Timotheos.cpp`): peak amplitude rises
monotonically 3.196 (9V) < 4.615 (12V) < 6.033 (18V) at Drive 4.0, and the
scaling factor is exactly 1 at the first stop, so a default project renders
bit-identically before and after the param existed.

## Tone & utility

| Kind | Engine dir | Page |
|---|---|---|
<!-- openwiki: broken internal link [/openwiki/systems/nam-amp-tone.md] link "/openwiki/systems/nam-amp-tone.md" is root-absolute, which no real consumer resolves against the repository root (not a coding agent reading the page, not GitHub's Markdown renderer, not a local viewer); use a path relative to this file instead. Fix the href or restore the target, then delete this comment. -->
| Cabinet | `cabinet/` | [nam-amp-tone](/openwiki/systems/nam-amp-tone.md) |
<!-- openwiki: broken internal link [/openwiki/systems/nam-amp-tone.md] link "/openwiki/systems/nam-amp-tone.md" is root-absolute, which no real consumer resolves against the repository root (not a coding agent reading the page, not GitHub's Markdown renderer, not a local viewer); use a path relative to this file instead. Fix the href or restore the target, then delete this comment. -->
| Wave | `wave/` | [nam-amp-tone](/openwiki/systems/nam-amp-tone.md) (tone-chain context) |
| Volume | `volume/` | documented via this map + source |
| Overdrive | `overdrive/` | documented via this map + source (mode nicknames are defaults-table keys, kept by de-brand ruling) |

<!-- openwiki: broken internal link [/openwiki/systems/effects-invariants.md] link "/openwiki/systems/effects-invariants.md" is root-absolute, which no real consumer resolves against the repository root (not a coding agent reading the page, not GitHub's Markdown renderer, not a local viewer); use a path relative to this file instead. Fix the href or restore the target, then delete this comment. -->
Cross-cutting pages: [effects-invariants](/openwiki/systems/effects-invariants.md)
(DSP contracts every engine preserves),
<!-- openwiki: broken internal link [/openwiki/systems/stereo-width-lanes.md] link "/openwiki/systems/stereo-width-lanes.md" is root-absolute, which no real consumer resolves against the repository root (not a coding agent reading the page, not GitHub's Markdown renderer, not a local viewer); use a path relative to this file instead. Fix the href or restore the target, then delete this comment. -->
[stereo-width-lanes](/openwiki/systems/stereo-width-lanes.md) (the shared
<!-- openwiki: broken internal link [/openwiki/systems/presets-persistence.md] link "/openwiki/systems/presets-persistence.md" is root-absolute, which no real consumer resolves against the repository root (not a coding agent reading the page, not GitHub's Markdown renderer, not a local viewer); use a path relative to this file instead. Fix the href or restore the target, then delete this comment. -->
width laws), [presets-persistence](/openwiki/systems/presets-persistence.md)
(state compatibility).
