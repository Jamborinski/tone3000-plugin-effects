---
type: "Reference"
title: "June Chorus"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-12T19:16:20.376Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-12T19:16:20.376Z
sources:
  - id: openwiki-source-3298ff36d854c63ed1ba12d5
    resource: repo://plugin/include/effects/junechorus/JuneChorus.h
  - id: openwiki-source-a126d8723372c450843e2b66
    resource: repo://plugin/src/effects/bbdchorus/BbdChorus.cpp
  - id: openwiki-source-0990ca38da8cea2f8bdadb74
    resource: repo://plugin/src/effects/junechorus/JuneChorus.cpp
  - id: openwiki-source-662a719979ab4536c76a7da5
    resource: repo://plugin/ui/core/AudioIcon.h
  - id: openwiki-source-2901ea56ec500847a7febc71
    resource: repo://plugin/ui/core/AudioIcons.h
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-d22b1d0f31a2e73a84ee2ed1
    resource: repo://test/src/junechorus_tests.cpp
---

# June Chorus

`EffectKind::JuneChorus` — a dual-voice studio chorus ("June-60" is the
internal effect designation). Engine:
`plugin/{include,src}/effects/junechorus/JuneChorus.{h,cpp}`.

## Engine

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
with a one-pole (τ = 5 ms, `JuneChorus.h:137`, coefficient computed in
`prepare`, `JuneChorus.cpp:99`), and the param is clamped exactly like
BbdChorus's width stage (`JuneChorus.cpp:201`).

## Params

13 fields, all stored normalised 0..1 — with one deliberate exception:
the **LFO rates are a straight Hz face** (the stored value IS the Hz,
floored at 0.05) so the defaults 0.5 / 0.83 sit exactly on the voice
rates. Voice 1 enable is `chorus1Enable` (0/1).

## UI & threading

Node strip **7×2** with M1/M2 toggles (tapA_/tapB_); icon
`research/icons/juneChorus.svg` (registered as `kJuneChorus` /
`kJuneChorusNode` in AudioIcons.h). Threading like TapeEcho/BbdDelay:
`prepare()` from `prepareToPlay` sizes the delay lines; `setParams()` on
the message thread under `chainMutex` precomputes LFO step sizes + enable
flags; `process()` on the audio thread with zero allocation.

## Tests

The JuneChorus tests live in **`test/src/junechorus_tests.cpp`**
(24 TESTs across `JuneChorusTest` ×4, `JuneChorusPerVoiceTest` ×3,
`JuneChorusWidthTest` ×4, `JuneChorusSweepTest` ×9,
`JuneChorusStabilityTest` ×1, `JuneChorusLevelTest` ×3; run with the
`JuneChorus*` or `*Chorus*` filter). They were split out of
`rack_delay_tests.cpp` in the 2026-12-12 wave-3 suite split — that file
keeps only the RackDelay family.
