---
type: effect-block
title: BBD Delay block
description: The BBD Delay effect block — a reference BBD (bucket-brigade) analog delay engine with an 8-knob parameter set, lane-aware 1-channel stereo width, and its integration into the chain and UI.
tags: [bbd-delay, effect-block, delay, analog-emulation, stereo-width]
verified:
  - by: openwiki/0.9.0
    at: 2026-11-27T00:27:56.399Z
sources:
  - id: openwiki-source-645fcec1d0779d4d397d8ec7
    resource: repo://plugin/include/effects/bbd_delay/BbdDelay.h
  - id: openwiki-source-3a8701ed22bc5c7624748478
    resource: repo://plugin/include/effects/bbd_delay/engine/biquad_bank.hpp
  - id: openwiki-source-bc556f35abab9d35a22c3bdd
    resource: repo://plugin/include/effects/bbd_delay/engine/delay_kernel.hpp
  - id: openwiki-source-329a4a1c047ef8ee5e5ee079
    resource: repo://plugin/src/effects/bbd_delay/BbdDelay.cpp
generated: { by: "pi", at: "2026-11-27T00:27:56.399Z" }
---

# BBD Delay block

`BbdDelay` is a `ChainBlock` effect (`EffectKind::BbdDelay`, dir `plugin/.../effects/bbd_delay/`). It emulates a BBD (bucket-brigade) analog delay: a delay line with the time-warble, high-frequency loss, and saturation characteristic of BBD analog devices. The block is **wet-only** — `process()` writes the delayed (echo) copy to the buffer, and the surrounding per-block Mix blends it against the dry signal (the same wet-only contract as the other effect blocks). `kNumModes` is 4, but only modes 0/1 (the BBD core) are implemented; modes 2/3 are stubbed.

## Signal flow (modes 0/1)

Per sample, per lane:

1. **Write allpass** (coloration) — a 5-stage cascaded allpass applied to the input before it is written to the line; `grain` scales its coefficients (0 = true bypass).
2. **Delay-line read** — a 64-tap FIR fractional-delay interpolator reads the line at `delaySamples` + the mod-generator perturbation + the per-lane Haas shift; a 16-tap post-filter follows.
3. **Feedback tap** — the read is scaled by the feedback gain.
4. **Biquad damping bank** — 16 RHP-zero biquads (15° steps); `tone` selects the active bank entry and the damping amount. Separate banks for L and R.
5. **Soft-clip** — `tanh(x·4·drive)·0.1` saturation on the feedback path; `dirt` is the drive (0 = bypass).
6. **Write** — the (colored, damped, clipped) feedback is written back to the line.
7. **Wet output** — the read is trimmed by `kWetLevel` (a nominal-level gain, not a boost) and clamped to ±10 with a finite check.

## The 8 knobs

| Knob | Param | Role |
|------|-------|------|
| Time | `time` 0..1 | delay in ms (0–2 s); readout via `scales::bbdDelayTimeMs()` |
| Feedback | `feedback` 0..1 | loop gain; the 0–100 % face maps linearly to 0→0.99 (hard cap) |
| Tone | `tone` 0..1 | biquad-bank index + damping (`0.3 − tone·0.25`) |
| Grain | `grain` 0..1 | gates the allpass coloration (0 = bypass, 1 = full BBD smear) |
| ModRate | `modRate` 0..1 | BBD warble rate |
| Mod | `modDepth` 0..1 | BBD warble depth (read-position perturbation amplitude) |
| Width | `width` 0..1 | Haas sample offset (0 → 0, 1 → ~0.5 ms L/R split) |
| Dirt | `dirt` 0..1 | soft-clip drive (0 = clean) |

## Zero-latency + wet-only

`latencySamples()` returns 0. The read window is causal — the 64-tap FIR only touches already-written samples, and a centering offset (`kCenteringOffset = 31`) compensates the FIR's inherent 31.5-sample group delay (residual +0.5 samples, no look-ahead). `process()` is wet-only and allocates nothing; all state is pre-allocated in `prepare()` (which sizes the line to `2·sampleRate + 256`).

## Stereo width (1-channel lanes)

The chain runs each block as two 1-channel instances, so the width is a **Haas sample offset**, not a cross-feed: the L and R lanes read the delay line `±haasOff` samples apart (`kMaxHaasSamples·width`, ~0.5 ms at width=1), so the mono lanes produce genuinely different L/R wet. See the [stereo width/spread lane system](stereo-width-lanes.md).

## Faithfulness + zero attribution

The DSP reproduces the analyzed BBD math (the interpolation lobe, the RHP-zero damping bank, the tanh saturation law). The source carries no vendor or plugin names — the block is documented purely as an analog BBD delay.

## Integration

- **ChainBlock.h** — a `bbdDelayParams()` mirror + a `BbdDelay bbdDelay` member.
- **Processor.cpp** — `prepareBlockForChainRate()` + process dispatch.
- **ProcessorChain.cpp** — setParams routing, defaults, mix, ser read/write.
- **ProcessorState.cpp** — ser save/restore + re-arm.
- **CMake** — `plugin/CMakeLists.txt` + `test/CMakeLists.txt`.
- **UI** — the palette add-menu (`AddTile.cpp`) + `paramsFor()` (`EffectParams.cpp`).

## Tests

`test/src/bbd_delay_tests.cpp` (`BbdDelayTest.*`): param clamping, zero-latency, prepare, finite/non-zero output, mod-LUT size, biquad-bank stability (all 16), a stable feedback tail (~11 repeats at the top of the knob), live Time/Tone/Grain/ModRate/Mod/Width/Dirt, stereo independence, unity-gain read path, and a full-processor audio-pipe repeat test.
