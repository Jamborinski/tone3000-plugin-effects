---
type: audio-effect
title: June Chorus
description: The June Chorus dual-voice chorus block — per-voice circular-delay + triangle-LFO + 1-pole-LP DSP, 13 parameters, a node-strip 7x2 layout with M1/M2 voice toggles, and a Lucide June-60 icon.
tags: [june-chorus, chorus, dual-voice, modulatory, node-strip]
verified:
  - by: openwiki/0.9.0
    at: 2026-12-06T06:54:19.032Z
sources:
  - id: openwiki-source-3298ff36d854c63ed1ba12d5
    resource: repo://plugin/include/effects/junechorus/JuneChorus.h
  - id: openwiki-source-0990ca38da8cea2f8bdadb74
    resource: repo://plugin/src/effects/junechorus/JuneChorus.cpp
  - id: openwiki-source-662a719979ab4536c76a7da5
    resource: repo://plugin/ui/core/AudioIcon.h
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-96a66b2bd9f2d129bdd5346c
    resource: repo://research/icons/juneChorus.svg
generated: { by: "pi", at: "2026-12-03T19:42:21.606Z" }
---

# June Chorus

June Chorus is a `ChainBlockType::EFFECT` block (`EffectKind::JuneChorus`) implementing a **dual-voice studio chorus** modeled on the TC Electronic June-60. It is **wet-only**: `process()` replaces the buffer with the wet chorus sum, and the block's surrounding Mix / In / Out machinery blends it against the dry copy the chain already made. Power/bypass is the block's `enabled` flag + wet fade, not a parameter.

## DSP per voice

Each of the two voices is an independent chain (`JuneChorus::Voice`):

- a **circular delay line** (preallocated in `prepare()` for `kMaxDelayMs = 20 ms` so the Time knob never reallocates),
- read at a **triangle-LFO-swept** position (`nextLfo`: ±1 at 4·rate steps/s) with **linear interpolation** + an integrated DC term,
- a **1-pole low-pass** with `cutoff^4` rolloff,
- a per-voice **feedback** tap (`lastOut`), and
- a per-voice **DC block** on the wet sum (`dcBlocks_`, 0.01 cutoff).

The engine runs the voice pair **per channel side**: `voices_[side][voice]`, where side 0 = the L LFO phases (c1 1.0 / c2 0.0) and side 1 = the R phases (c1 0.0 / c2 1.0). Voice 1 defaults to 0.5 Hz and voice 2 to 0.83 Hz. The enabled voices are gated by their own enable + DC block and summed into the wet at the fixed `kWetGain = 1.4`.

## Lane law

Mirrors TapeEcho. A **2-channel buffer is the mono-chain mode** — both channels carry the same signal, so the engine is fed their average through the LEFT voice pair and the result is written identically to both channels (the mono lane must never split into a stereo image). A **1-channel buffer is a stereo-chain lane** — `setLane(lane)` picks the L/R voice pair (side 0/1); the opposite LFO phases between the two lanes are the stereo width.

## Parameters (13)

All stored normalised 0..1 (`JuneChorus::Params`):

| Param | Default | Law |
|-------|---------|-----|
| `chorus1Enable` / `chorus2Enable` | 1.0 / 0.0 | Voice 1/2 on/off (the M1/M2 toggles) |
| `chorus1Rate` / `chorus2Rate` | 0.5 / 0.83 | Straight-Hz face (0.5 = 0.5 Hz, 0.83 = 0.83 Hz) |
| `depth` | 0.5 | `modAmt = depth*0.6`; `pairCoef = 1 − 2·modAmt` (0.5 reproduces the original 0.3 LFO amount) |
| `c1Time` / `c2Time` | 0.35 | `timeMs = 1.0 + time·(120/7)` → 7.0 ms at 0.35 (per-voice base delay) |
| `c1Tone` / `c2Tone` | 0.87 | `cutoff = 0.682 + 0.308·tone` → 0.95 at 0.87 (per-voice 1-pole LP) |
| `feedback` | 0.0 | `fb = feedback·0.6` (0 = off) |
| `width` | 0.5 | M/S side gain `g = 2·width`: 0 = mono, 0.5 = stock, 1 = extended |
| `c1Level` / `c2Level` | 0.5 | Per-voice gain `= 2·level` (0.5 = 0 dB, 0 = mute, 1 = +6 dB) |

Mix / In / Out are the block's standard gain machinery, not `Params` fields.

## Sample-accurate smoothing

`setParams()` (message thread) writes only **targets**; `process()` (audio thread) converges the smoothed values per sample with a 5 ms first-order lag (`smoothRate_ = 1 − exp(−1/(tau·sr))`). This covers depth, per-voice delay (`delayTarget`/`delaySamples`), per-voice tone (`cutoffTarget`/`smoothCutoff`), feedback, width, and per-voice gain. At steady state the smoothed values equal the targets, so the tonal character is bit-identical to the unsmoothed path. This removes the click a hard `setParams()` step used to inject — worst on the Tone knob, where the 1-pole coefficient `p = cutoff^4` changes steeply.

## Depth read-index wrap (stability)

The LFO offset `(nextLfo()·modAmt + (1 − 2·modAmt)) · delaySamples` goes **negative** when `modAmt > 1/3` (depth > ~0.556), so `readPos = writePos + |offset|` can exceed the delay-line length. The read index is **modular-wrapped** (`readPos %= length; if (readPos < 0) readPos += length;`) so high Depth can no longer read out of bounds — which previously produced NaN, tripped the per-voice finite-output guard, and silenced the whole block (recoverable only via `reset()`/a new block).

## Mid-side width

After the chorus, a mid-side stage: `M = (L+R)/2`, `S = (L−R)/2`, `g = 2·width`, `L' = M + g·S`, `R' = M − g·S`. `g = 0` (width 0) is mono, `g = 1` (width 0.5) is the stock chorus, and `g = 2` (width 1) is an extended spread (side ≈ 2×, compensated by Mix/Out).

## UI: node-strip 7x2 + M1/M2

In the node strip (`NodeView::layoutStripKnobs`), June Chorus is the only **7-column × 2-row** face (`kMaxKnobs = 14`; the `juneChorusStrip && n == 14` branch is placed before the generic `n >= 12` path so it wins). The strip height grows by a `juneBand` (`kh + 26`) so row 2 fits. Layout:

- Row 1: Mix · M1 Rate · M1 Time · M2 Rate · M2 Time · Depth · Width
- Row 2: In · M1 lvl · M1 Tone · M2 lvl · M2 Tone · Fb · Out

The M1/M2 voice toggles reuse the strip's `tapA_`/`tapB_` buttons in the header row, wired to `chorus1Enable`/`chorus2Enable` in `refreshModeLine` (the `k == "juneChorus"` case).

## Icon

June Chorus uses a dedicated **Lucide June-60** icon (`research/icons/juneChorus.svg` + `node/juneChorus.svg`, generated into `AudioIcons.h` as `kJuneChorus`/`kJuneChorusNode` and mapped in `AudioIcon.h`): a pedal outline + top bar + two small center switches (M1/M2) + a round footswitch, all `stroke-width=2` Lucide strokes. The generic chorus art (`chorus.svg`) is left untouched for the other chorus blocks.

## Tests

`DspTests` covers June Chorus via `*Chorus*`: wet-is-silent-when-both-voices-off, per-voice level mute, a 300k-sample stability test (no-NaN + non-silent at extreme depth/time), the per-knob no-click sweep (maxDelta < 0.4), and the mono/stock/extended width ratios (|L−R| RMS ≈ 0 / 0.898 / 1.796).
