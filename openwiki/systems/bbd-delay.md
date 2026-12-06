---
type: effect-block
title: BBD Delay block
description: The BBD Delay effect block — a reference BBD (bucket-brigade) analog delay engine with an 8-knob parameter set, lane-aware 1-channel stereo width, and its integration into the chain and UI.
tags: [bbd-delay, effect-block, delay, analog-emulation, stereo-width]
verified:
  - by: openwiki/0.9.0
    at: 2026-12-05T23:52:38.436Z
sources:
  - id: openwiki-source-645fcec1d0779d4d397d8ec7
    resource: repo://plugin/include/effects/bbd_delay/BbdDelay.h
  - id: openwiki-source-3a8701ed22bc5c7624748478
    resource: repo://plugin/include/effects/bbd_delay/engine/biquad_bank.hpp
  - id: openwiki-source-bc556f35abab9d35a22c3bdd
    resource: repo://plugin/include/effects/bbd_delay/engine/delay_kernel.hpp
  - id: openwiki-source-329a4a1c047ef8ee5e5ee079
    resource: repo://plugin/src/effects/bbd_delay/BbdDelay.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-f514a843572cda6eeb25fe5f
    resource: repo://test/src/bbd_delay_tests.cpp
generated: { by: "pi", at: "2026-12-05T23:52:38.436Z" }
---

# BBD Delay block

`BbdDelay` is a `ChainBlock` effect (`EffectKind::BbdDelay`, dir `plugin/.../effects/bbd_delay/`). It emulates a BBD (bucket-brigade) analog delay: a delay line with the time-warble, high-frequency loss, and saturation characteristic of BBD analog devices. The block is **wet-only** — `process()` writes the delayed (echo) copy to the buffer, and the surrounding per-block Mix blends it against the dry signal (the same wet-only contract as the other effect blocks). `kNumModes` is 4, but the signal path does not consume `mode` — all four modes render bit-identically (documented-dead, P7; kept for preset compatibility).

## Signal flow (modes 0/1)

Per sample, per lane:

1. **Write allpass** (coloration) — a 5-stage cascaded allpass applied to the input before it is written to the line; `grain` scales its coefficients (0 = true bypass).
2. **Delay-line read** — a 64-tap windowed-sinc fractional-delay FIR pair reads the line at `delaySamples` + the mod-generator perturbation + the per-lane Haas shift; the read then passes through the S&H grain hold (virtual clock every `kVirtualClockDiv` = 4 samples → a 12 kHz hold at 48 kHz, blended with the interpolated read by `grain`). The 12 kHz hold keeps the S&H images (clock ± f) out of the 3–8 kHz harsh band — a 6 kHz hold put them at only −13.8 dB under the carrier and read as tinny (user m01008); pinned by `ShHoldImagesStayOutOfTheHarshBand`.
3. **Feedback tap** — the interpolated read is scaled by the feedback gain (the S&H hold stays out of the loop: strict LTI stability).
4. **Lowpass damper bank** — 16 monotonic RBJ Butterworth lowpasses (Q = 1/√2), cutoff geometric 400 Hz → 12 kHz; `tone` = brightness selects the entry (0 = dark/damped, 1 = bright). Separate banks for L and R.
5. **Soft-clip** — `tanh(x·4·drive)·0.1` saturation on the feedback path; `dirt` is the drive (0 = bypass).
6. **Write** — the (colored, damped, clipped) feedback plus the grain-gated accumulating BBD noise is written back to the line.
7. **Wet output** — the read is trimmed by `kWetLevel` (a nominal-level gain, not a boost) and clamped to ±10 with a finite check.

## The 8 knobs

| Knob | Param | Role |
|------|-------|------|
| Time | `time` 0..1 | delay in ms (0–2 s); readout via `scales::bbdDelayTimeMs()`. Live knob moves glide the target over the house 24 ms law (`kTimeSlewMs`, matching Delay/StudioDelay); a cold engine snaps. Cold-start fix (2026-12): `prepare()` calls `setParams()` **before** `prepared_` is set, which used to leave `delayGoalSamples_` uncomputed — `reset()` then snapped to a stale 480-sample (10.15 ms) goal and the block appeared to have *no delay* until the Time knob was moved; the impulse now lands at the full Time setting on a cold engine |
| Feedback | `feedback` 0..1 | loop gain; the 0–100 % face maps linearly to 0→0.99 (hard cap) |
| Tone | `tone` 0..1 | brightness: lowpass damper-bank index (0 = dark/400 Hz, 1 = bright/12 kHz) |
| Grain | `grain` 0..1 | gates the allpass coloration, the S&H hold blend and the chip noise (0 = clean digital bypass, 1 = full BBD grain) |
| ModRate | `modRate` 0..1 | warble rate: slow wow 0.5–8 Hz (dominant) + jitter update rate |
| Mod | `modDepth` 0..1 | warble depth (read-position perturbation amplitude, ≈4 smp max) |
| Width | `width` 0..1 | Haas sample offset (0 → 0, 1 → ~0.5 ms L/R split) |
| Dirt | `dirt` 0..1 | soft-clip drive (0 = clean) |

Factory defaults (2026-12 wave): Time 0.135 (270 ms), Feedback 0.30, Grain 0.0, Dirt 0.0, and Mix 0.5 — BbdDelay was removed from the chain's 100 %-wet special case (`ProcessorChain.cpp`) so the Mix knob applies at defaults.

## Zero-latency + wet-only

`latencySamples()` returns 0. The read window is causal — the 64-tap FIR only touches already-written samples, and a centering offset (`kCenteringOffset = 31`) compensates the FIR's inherent 31.5-sample group delay (residual +0.5 samples, no look-ahead). `process()` is wet-only and allocates nothing; all state is pre-allocated in `prepare()` (which sizes the line to `2·sampleRate + 256`).

## Stereo width (1-channel lanes)

The chain runs each block as two 1-channel instances, so the width is a **Haas sample offset**, not a cross-feed: the L and R lanes read the delay line `±haasOff` samples apart (`kMaxHaasSamples·width`, ~0.5 ms at width=1), so the mono lanes produce genuinely different L/R wet. See the [stereo width/spread lane system](stereo-width-lanes.md).

## Faithfulness + zero attribution

The DSP models the BBD character (windowed-sinc fractional read, monotonic Butterworth damper bank, tanh saturation law, S&H grain, accumulating noise, wow/flutter warble). The source carries no vendor or plugin names — the block is documented purely as an analog BBD delay.

## Integration

- **ChainBlock.h** — a `bbdDelayParams()` mirror + a `BbdDelay bbdDelay` member.
- **Processor.cpp** — `prepareBlockForChainRate()` + process dispatch.
- **ProcessorChain.cpp** — setParams routing, defaults, mix, ser read/write.
- **ProcessorState.cpp** — ser save/restore + re-arm.
- **CMake** — `plugin/CMakeLists.txt` + `test/CMakeLists.txt`.
- **UI** — the palette add-menu (`AddTile.cpp`) + `paramsFor()` (`EffectParams.cpp`).

## Tests

`test/src/bbd_delay_tests.cpp` (`BbdDelayTest.*`): param clamping, zero-latency, prepare, finite/non-zero output, mod-LUT size, biquad-bank stability (all 16), a stable feedback tail (~11 repeats at the top of the knob), live Time/Tone/Grain/ModRate/Mod/Width/Dirt, stereo independence, unity-gain read path, a full-processor audio-pipe repeat test, impulse repeats at factory defaults in every mode (`ImpulseRepeatsAtFactoryDefaultsEveryMode`), the live Time-jump house-glide landing (`LiveTimeJumpLandsOnGoalWithinHouseGlide`), and the S&H harsh-band image guard (`ShHoldImagesStayOutOfTheHarshBand`).
