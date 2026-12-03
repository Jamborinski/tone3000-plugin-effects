---
type: effect-engine
title: TL Chorus (dual-voice studio chorus)
description: The TLChorus block — a dual-voice studio chorus (circular delay + triangle-LFO-swept read + 1-pole LP), the 0.5/0.83 Hz voice pair with opposite L/R LFO phases for stereo width, the mono-chain vs stereo-lane law, and its chain/UI wiring + tests.
tags: [tl-chorus, chorus, effect, dsp, ui, width]
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-980e39e1eb5a54c56a8a94b2
    resource: repo://plugin/include/effects/tlchorus/TLChorus.h
  - id: openwiki-source-568bab15597b8906f7153e9d
    resource: repo://plugin/src/effects/tlchorus/TLChorus.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-135fd5475ae3ef858ee7c33d
    resource: repo://test/src/rack_delay_tests.cpp
generated: { by: "pi", at: "2026-12-03T07:31:42.284Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-03T07:31:42.284Z
---

# TL Chorus (dual-voice studio chorus)

`TLChorus` (`EffectKind::TLChorus`, kind string `"tlChorus"`) is a
model-less `ChainBlockType::EFFECT` block: a **dual-voice studio chorus**.
The source of truth is `plugin/include/effects/tlchorus/TLChorus.h` with the
engine in `plugin/src/effects/tlchorus/TLChorus.cpp`.

## The engine

Each voice is a **circular delay line** (7 ms base, `kDelayMs = 7.0`) read at a
**triangle-LFO-swept position** with **linear interpolation** and an
**integrated DC block**, then a **1-pole low-pass** with a `cutoff^4` rolloff
(`kLpCutoff = 0.95`). The LFO walks ±1 at `4 * rateHz` steps per second
(`TLChorus::nextLfo`); the read offset is `(lfo * 0.3 + 0.4) * delaySamples` —
the LFO sweeps ±30% around +40% of the base delay (`processVoice`,
`repo://plugin/src/effects/tlchorus/TLChorus.cpp`). The delay line is a
preallocated `std::vector` (allocated in `prepare`), so `process` runs with
zero allocation on the audio thread.

There are **two voices**:

- **Voice 1** at **0.5 Hz** (L phase 1.0 / R phase 0.0) — on by default
  (`chorus1Enable = 1.0`).
- **Voice 2** at **0.83 Hz** (L phase 0.0 / R phase 1.0) — off by default
  (`chorus2Enable = 0.0`).

Each voice is gated by its own enable flag + DC block (`kDcCutoff = 0.01`),
summed into the wet, and scaled by the fixed **`kWetGain = 1.4`**. The phase
law is set in `setParams()`: `voices_[0][0].lfoPhase = 1.0` (L, voice 1),
`voices_[1][0].lfoPhase = -1.0` (R, voice 1), and the mirror for voice 2 — so
the two channels of a stereo chain run the **opposite LFO phases**, and that
phase offset is the **stereo width**.

The **rate params are a straight-Hz face**: the stored 0..1 value *is* the LFO
Hz (floored at 0.05 Hz so a 0 detent still wobbles — a 0 Hz LFO would freeze
the read position mid-line). The defaults 0.5 / 0.83 sit exactly on the
0.5 / 0.83 Hz voices.

## The wet-only law and the lane law

`process()` **replaces the buffer with the wet chorus sum** — no internal
dry+wet mix. The block's surrounding input-gain / Mix / Out-gain machinery
blends this wet against the dry copy the chain already made (the house law,
same as the other model-less effects). The wet is denorm-guarded and clamped
to ±10.

The **lane law mirrors TapeEcho**:

- A **2-channel buffer is the mono-chain mode** — both channels carry the same
  signal, so the engine is fed their **average** through the **LEFT voice
  pair** (side 0) and the result is written **identically** to both channels.
  The mono lane never splits into a stereo image.
- A **1-channel buffer is a stereo-chain lane** — `setLane(lane)` picks the L/R
  voice pair (side 0 / side 1), so the two lanes of a stereo chain get the
  opposite LFO phases, which is the width.

## Threading and wiring

Like TapeEcho/BbdDelay: `prepare()` (from `prepareToPlay`) sizes the delay
lines; `setParams()` on the message thread under `chainMutex` precomputes the
LFO step sizes + enable flags; `process()` on the audio thread with zero
allocation.

Chain plumbing: `ChainBlock.h` adds `EffectKind::TLChorus` (kind string
`"tlChorus"`) and the four params `tlChorusC1Enable / C2Enable / C1Rate /
C2Rate` (ORDER MUST MATCH `TLChorus::Params`, positional — the same
positional-order hazard the Rack ReVerb hiss bug came from);
`ProcessorChain.cpp` carries the `setBlockParam`/serialize keys
(`tlChorusC1Enable`, …). The UI (gallery tile, node strip, Add menu, Help,
icon) is standard effect plumbing.

## Tests

`test/src/rack_delay_tests.cpp` — `TLChorusTest` (3 tests):
`WetIsNonSilentWhenChorus1On` (the wet output is non-silent with voice 1 on),
`WetIsSilentWhenBothVoicesOff` (both gates off → silent), and
`RateChangesTheWet` (moving `chorus1Rate` changes the LFO step so the read
pointer walks at a different rate → the wet changes).
