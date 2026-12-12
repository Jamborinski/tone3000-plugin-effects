---
type: "Reference"
title: "June Chorus"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-07T04:14:01.544Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-07T04:14:01.544Z
sources:
  - id: openwiki-source-3298ff36d854c63ed1ba12d5
    resource: repo://plugin/include/effects/junechorus/JuneChorus.h
  - id: openwiki-source-0990ca38da8cea2f8bdadb74
    resource: repo://plugin/src/effects/junechorus/JuneChorus.cpp
  - id: openwiki-source-e592877ce1adba0c2539910f
    resource: repo://plugin/ui/NativeUi.cmake
  - id: openwiki-source-135fd5475ae3ef858ee7c33d
    resource: repo://test/src/rack_delay_tests.cpp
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

- **Voice 1**: 0.5 Hz — L phase 1.0 / R phase 0.0
- **Voice 2**: 0.83 Hz — L phase 0.0 / R phase 1.0

Each voice is gated by its own enable + DC block, summed into the wet at
the **1.4 wet gain**. Like the other model-less effects, `process()`
replaces the buffer with the WET chorus sum (no dry+wet internal mix) —
the block's input-gain / Mix / Out-gain machinery blends against the dry
copy; power/bypass is the enabled flag + wet fade, not a param.

## Lane law (mirrors TapeEcho)

- A **2-channel buffer is the mono-chain mode**: both channels carry the
  same signal, so the engine is fed their average through the LEFT voice
  pair and the result is written identically to both channels (the mono
  lane must never split into a stereo image).
- A **1-channel buffer is a stereo-chain lane**: `setLane(lane)` picks the
  L/R voice pair (side 0 / side 1), so the two lanes of a stereo chain get
  the opposite LFO phases — that phase offset IS the stereo width.

The M/S width curve (0 = mono, 0.5 = stock/unity, 1 = extended) lives in
BbdChorus, not here: JuneChorus's `width` param is state-compat only and
inert on every buffer path — the stereo-chain width is the two lanes' LFO
phase offset above, not a side-gain stage.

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

The JuneChorus tests live in **`test/src/rack_delay_tests.cpp`**
(family `JuneChorusTest`, 3 TESTs; run with the `*Chorus*` filter) — a
historical home quirk: the family sits in the rack-delay test file.
