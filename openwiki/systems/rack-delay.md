---
type: effect-engine
title: Rack Delay effect
description: The RackDelay block — a 24 kHz companded multi-tap delay (SDE-3000-inspired) with a 3 s circular line, 8/12/16/24-bit quantization, user-dialled dither Noise (OFF = silent), three toggleable taps, 48k mode, 2x time, triangle-LFO modulation, HP/Dark shelving, M/S Width, and Feedback — and its chain/UI integration.
tags: [rack-delay, delay, companding, dither, effect, dsp, ui]
sources:
  - id: openwiki-source-2ed73ffcbf62e8042da9452a
    resource: repo://plugin/include/effects/rackdelay/WetDelayBuffer.h
  - id: openwiki-source-e6ddc64cd6088d75af275ee4
    resource: repo://plugin/src/effects/rackdelay/RackDelay.cpp
  - id: openwiki-source-616d339e56c3fefe8c1e8815
    resource: repo://plugin/src/effects/rackdelay/WetDelayBuffer.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-906b35776f47040ec6806bce
    resource: repo://plugin/src/ProcessorState.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-135fd5475ae3ef858ee7c33d
    resource: repo://test/src/rack_delay_tests.cpp
generated: { by: "pi", at: "2026-12-05T23:52:38.436Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-06T06:54:19.032Z
---

# Rack Delay

`RackDelay` (`EffectKind::RackDelay`, kind string `"rackDelay"`) is a
model-less `ChainBlockType::EFFECT` block: a companded 24 kHz delay line in
the style of the Roland SDE-3000, with three independently toggleable taps.
The source of truth is `plugin/include/effects/rackdelay/RackDelay.h` with
the DSP in `plugin/src/effects/rackdelay/RackDelay.cpp`; the delay-line
engine is `plugin/include/effects/rackdelay/WetDelayBuffer.h` +
`plugin/src/effects/rackdelay/WetDelayBuffer.cpp` (namespace `rackdelay`,
derived from the yonie/wetdelay 24 kHz companded delay architecture — the
one retained provenance comment).

## The 24 kHz circular line

The wet signal is processed at a **24 kHz internal rate** (default) on a
3 second circular line (144 000 samples/channel), then resampled back to the
host rate:

- **Anti-alias:** 1-pole at 10 kHz on the way down (19 kHz in 48k mode),
  1-pole reconstruction on the way up.
- **Resampling:** linear interpolation at both ends (four
  `juce::dsp::LinearResampler`s, ratio from the current internal rate).
- **Crosstalk:** 1 % L↔R bleed, applied with simultaneous temporaries so the
  two channels see each other's *previous* value (matching the reference
  implementation bit-for-bit).
- **Shelving:** 1-pole HP (20–200 Hz, default 80) and LP "Dark"
  (2–12 kHz, default 9 k) after the taps, before quantization.

`setInternalRate()` re-arms the anti-alias filters and clears the line when
the rate changes (the stored samples are in a different time unit).

## Companding, bits, and the Noise control

The wet line is 2×-companded and quantized to an N-bit grid (the **Bits**
knob: detents 8 / 12 / 16 / 24, default 12) with dither:

- **24-bit** is the transparent mode: the engine is float32 (24-bit mantissa),
  so a 2^24-step grid adds no audible quantization and no floor.
- **Noise** (0–100 %, default **0 %**) blends the dither: 0 % = **OFF —
  generates nothing** (user spec), 100 % = the full TPDF floor. The blend
  `((1-clarity)*white + clarity*shaped)` is IEEE-exact at both endpoints; the
  100 % end is test-locked bit-identical to the original TPDF path. Noise is
  a **pure user parameter**: the Vint latch no longer writes it in either
  direction (removed 2026-12; an invariance pin holds the noise setting
  across latch toggles).

  **Noise OFF is now truly silent (user spec, 2026-12-05, the RackReverb
  task #33 mirror):** investigation confirmed the identical leak — at knob=0
  the dither blend fell back to *shaped* dither (`w − lp(w)` ≈
  0.055·`ditherAmp`) of RNG-driven hiss, a noise bed at coarse detents
  (pre-fix seeddiff at knob=0 up to 1.94e-3 at 8-bit, 2.98e-8 even at
  24-bit), although code comments called knob=0 the "clean floor". Fix in
  `WetDelayBuffer.cpp`: the dither term is gated to exact `0.0f` when
  `noise_ <= 0` (the noise>0 path is bit-identical to the pre-gate code —
  FNV-64 checksums of knob 0.5/1.0 renders match pre/post on all 8 latch ×
  detent rows; the inherent quantizer grid is untouched — it belongs to the
  bits knob). Frozen by pin `RackDelayTest.NoiseKnobOffGeneratesNoNoise`:
  seed-A vs seed-B renders at knob=0 are **bit-identical** across 4 detents
  × {hi-fi, vintage} (RNG must not reach the output) plus a knob-alive
  guard; fails-pre-fix demonstrated (8/8 rows). The two dither-era floor
  tests (`NoiseZeroLowersInBandFloor`, `DefaultParamsProduceCleanFloor`)
  now assert the new exact-zero behavior — their "> 10 dB floor drop"
  guards predate the knob's OFF semantics.

## Taps: T1 / T2 / T3

Three read heads share the one line. Each tap reads the line **fractionally**
(`WetDelayBuffer::readTap`: linear interpolation between the two bracketing
samples — the StudioDelay `readAt` law; the old integer `lround` read stepped
the read point a full sample at every half-sample LFO crossing, a click train
that scaled with the mod depth), gated by its toggle button and scaled by its
level, and the three are **summed before**
crosstalk → HP → Dark → quantization:

```cpp
delayedL = tap1Gain_ * bufferL_[readPos]
       +  tap2Gain_ * bufferL_[readPos2]
       +  tap3Gain_ * bufferL_[readPos3];
```

Defaults: Time 1 = 270 ms, Time 2 = 513 ms, Time 3 = 743 ms (Times 2/3 are
the old 304/440 ms scaled by the Time-1 160→270 ms ratio 1.6875); levels
100 %; feedback 30 %; mod depth 5 %; **Vint ON** (the 24 kHz / 12-bit / 80 Hz
vintage floor — the engine defaults and the ChainBlock defaults carry the
latch's re-seed set, so a fresh block boots vintage with the UI knobs already
showing it and the latch a no-op at boot); **T2 and T3 off by default** (T1
on). A disabled tap contributes exactly
`+0.0f`, so the default path is bit-identical to the pre-T3 (and pre-T2)
path — each tap is locked by a two-identically-seeded-engine `==` test.

## 48k, 2x, and modulation

- **48k** doubles the internal rate to 48 kHz (anti-alias moves to 19 kHz) —
  the SDE-3000's full-fidelity mode.
- **2x** doubles every tap's time (the SDE's long-time mode); both compose
  (48k + 2x is safe — the line was sized for 3 s at 48 kHz).
- **Modulation:** a shared triangle LFO (rate 0.01–1.0 Hz log scale, default
  0.05 Hz; depth 0–100 % = ±10 % of each tap's time, default 5 %) wanders all
  three taps coherently, with a 30 ms one-pole depth glide so a depth drag
  never steps the read offset. At 100 % depth and 1 Hz this is ≈ ±100 cent
  vibrato — the SDE-3000's "subtle to pitch shifting" range.

## Feedback and Width

**Feedback** (0–95 %, default 30 % = a gentle decaying tail; 0 = a single
repeat) re-injects the summed
tap output into the line after the quantizer, so repeats accumulate the
companded character per generation. **Width** is a wet-only M/S fold
(`m = 0.5(L+R); s = 0.5(L−R); L = m + w·s; R = m − w·s`, guarded by
`w != 1.0` so the default is bit-identical), shared in scale with the
convolution reverb's width.

## Panel and node strip

18 knobs in a 2×9 grid (the `n==18` branch of
`NodeView::layoutStripKnobs`):

- Row 1: Mix · In · Out · Time 1 · Time 2 · Time 3 · Feedback · HP · Dark
- Row 2: Bits · Width · Drive · Level 1 · Level 2 · Level 3 · Mod Rate ·
  Mod Depth · Noise

The mode line carries the readout ("T1" … "T1+T2+T3" / "No taps") plus six
persistent buttons — **24k · Vint · T1 · T2 · T3 · 2x**:

- **24k** switches the internal line rate (lit when in 24 kHz mode = the
  default); its click was a dead no-op (writing the raw button state to the
  param the lit-state reads inversely) and is fixed with the `writeInv`
  complement-write pattern — the same class as Rack Reverb's 24k.
- **Vint** is the fidelity latch, presented VINTAGE-first: lit at boot
  (vintage = the factory default, `rackDelayVint = 1.0`), clicking it off
  lands the hi-fi set (48 kHz / 24-bit / 20 Hz HP). An earlier "Hifi"
  relabel lit inversely to the param and its click wrote the already-held
  value — the boot-click no-op; reverted 2026-12 and pinned by
  `RackDelayTest.VintOffClickLandsHiFiSetWithKnobCoherence`.
- The serialized key stays `rackDelayVint` through the relabel round-trip
  (display-only rename rule).

Note the `studioDelayFace_` / `tapeFace_` flags are reset at the top of
`rebuildStripKnobs()`; forgetting that leaked Studio Delay's 10-column
reflow into Rack Delay after a block switch.

## Chain and UI wiring

Like every effect: ~16–22 registration sites (grep an existing param name,
e.g. `time2`, for the authoritative list). The load-bearing one is the
param-restore funnel: `TONE3000Processor::applyBlockSettings`
(`plugin/src/ProcessorState.cpp:~950`) pushes `setParams` per effect at
chain load — Rack Delay was the only effect missing from it when shipped,
which loaded saved chains with factory defaults (see
`param-chain-wiring.md`). `RackDelay::prepare()` also re-applies
`params_` + `reset()` so boot order can never strand the DSP.

## Tests

`test/src/rack_delay_tests.cpp` (71 TESTs; family filter
`RackDelay*:Detune*:StripKnob*:StripGalleryParity.*:*Delay*:*TapeEcho*`):
bit-identity endpoints (taps off, noise endpoints, width 100 %), the
in-band floor drop, 24-bit transparency, the boot-restore funnel,
48k/2x/mod behavior, the 18-knob grid parity, the click-free tap guards
(`ModDepthIsClickFreeAtEveryDepth`, `ModDepthDragIsClickFree` — fractional
readTap + 30 ms depth glide + OOB clamp; the pre-fix integer read stepped a
full sample at every half-sample LFO crossing, a click train scaling with
depth, impulse spike 12269 → clean, fails-pre-fix demonstrated), and the
latch contract (`VintOffClickLandsHiFiSetWithKnobCoherence`,
`VintLatchReseedsFidelityParams`). The noise-off guarantee pin
`RackDelayTest.NoiseKnobOffGeneratesNoNoise` (seed-invariance at knob=0
across detents × latch states) freezes the OFF-is-silent spec.
