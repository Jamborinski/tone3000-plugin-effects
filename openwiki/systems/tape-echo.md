---
type: effect-engine
title: Tape Echo effect
description: The TapeEcho block — a three-head tape delay (1x/1.9x/2.75x read heads, 40-500 ms Time scale, wow & flutter, generation loss, age-driven noise and splice dropouts) with a parallel SpringReverb tank in Standard or Tape mode — and its chain/UI integration.
tags: [tape-echo, spring-reverb, delay, reverb, effect, dsp, ui]
verified:
  - by: openwiki/0.9.0
    at: 2026-11-29T23:01:03.384Z
sources:
  - id: openwiki-source-cae28cd39989113d05981d35
    resource: repo://plugin/include/effects/springreverb/SpringReverb.h
  - id: openwiki-source-b1ce19049c4177b4bbd6b633
    resource: repo://plugin/include/effects/tapeecho/TapeEcho.h
  - id: openwiki-source-a301af578b480472c83fab60
    resource: repo://plugin/src/effects/springreverb/SpringReverb.cpp
  - id: openwiki-source-a30eb182b4a0f7aa927011d0
    resource: repo://plugin/src/effects/tapeecho/TapeEcho.cpp
  - id: openwiki-source-2cc0983ddb88288e69accf75
    resource: repo://plugin/ui/core/KnobScale.h
  - id: openwiki-source-d806f0d9a2546c7efd4d27ac
    resource: repo://plugin/ui/views/gallery/EffectParams.cpp
  - id: openwiki-source-7fb62e48416333f990bd3d93
    resource: repo://plugin/ui/views/gallery/EffectTile.cpp
generated: { by: "pi", at: "2026-11-29T23:01:03.384Z" }
---

# Tape Echo

`TapeEcho` (`EffectKind::TapeEcho`) is a model-less `ChainBlockType::EFFECT`
block: a three-head tape-delay model plus a mechanical spring-tank reverb
(`SpringReverb`) in parallel. The source of truth is
`plugin/include/effects/tapeecho/TapeEcho.h` with the DSP in
`plugin/src/effects/tapeecho/TapeEcho.cpp`; the spring engine lives in
`plugin/include/effects/springreverb/SpringReverb.h` +
`plugin/src/effects/springreverb/SpringReverb.cpp`.

## Tape loop: three heads, one tape

The three read heads share a single tape: the same write sample is pushed
into all three `juce::dsp::DelayLine` instances, and each head pops it back
at its own (modulated) delay. The head spacings are fixed multipliers of the
base delay: Head1 = 1x, Head2 = 1.9x, Head3 = 2.75x
(`TapeEcho.cpp` sets `baseDelay_[1] = baseDelay_[0] * 1.9f` and
`baseDelay_[2] = baseDelay_[0] * 2.75f`). Routing is a 3-bit mask
(`headMask_`) driven by the H1/H2/H3 toggles; which head leads in sync mode
(`syncLead_`) is the highest-priority active head.

### Time scale and capacity

The base delay is the **Time** knob on a 40-500 ms scale
(`scales::tapeEchoRateMs()` in `plugin/ui/core/KnobScale.h`; knob left =
fast). At max, Head3 = 2.75 × 500 ms = 1375 ms, so the delay lines are
allocated for `kMaxCapacityMs = 1500.0` ms (72,064 samples @48 kHz plus the
interpolation window) to cover Head-3 max plus the max wobble depth (3% of
the base delay) plus sync margin; reads clamp to `capacity_ - 8`.

### Time-domain modelling

- **Wow & flutter**: three LFOs (0.05 / 0.7 / 4.3 Hz) summed into a ±1
  wave, scaled by the Wow knob, modulating the read position.
- **Generation loss + saturation**: the feedback path runs through a 1-pole
  LPF (age-scaled coefficient) and an `intensity^2` gain curve (~1.2 at max —
  the top can self-oscillate, deliberately).
- **Noise bed**: hum sine (50/60 Hz, the Hum toggle), lowpassed rumble, and
  lowpassed hiss, scaled by the Noise knob (+0..60 dB over a quiet bed) and
  an age factor.
- **Splice dropouts**: random short gain notches on the playback path,
  probability age-scaled (Old > Used > New); the Age knob is a 3-detent
  0/1/2 scale (New/Used/Old) via `scales::tapeEchoAge()`.
- **Record path**: tanh drive from the Drive (input) knob, with a Record
  feed toggle gated by a ~5 ms 1-pole to stay click-free.

### Tempo sync

Sync mode swaps the free Time knob for an 11-detent table in beats
(`kSyncDetents`: 1/4, d1/8, 1/8, 1/16, d1/16, t1/8, 1/32, d1/32, 1/8+, 1/8-,
1/16+). The base delay is derived from the host BPM (a 120 BPM fallback is
used until the processor pushes a real playhead bpm via `setHostBpm()`) and
clamped to `kHead1MaxMs = 500.0` ms, following the Time scale ceiling; the
heads keep their 1 / 1.9 / 2.75 ratios around the synced base.

## Spring tank: SpringReverb (Standard / Tape)

`SpringReverb` models a mechanical spring tank as up to 7 cross-coupled
spring lines; each line is: modulated delay → density comb → allpass
dispersion chain → one-pole damping → tanh soft-clip. The density comb uses
the original's fixed delays (223 / 307 samples, alternating per coil); the
allpass coefficients are randomized per coil (seedable via
`reseedSprings()` for deterministic test runs).

- **Standard mode (0)**: full parameter range — size 0..1 → 50..4000 base
  delay samples, up to 256 dispersion stages, LFO rate 0..100 Hz
  (quadratic), depth 0..0.5 of the base delay.
- **Tape mode (1)**: a small, dark, fast character — base delay clamped to
  400-800 samples (≈8-17 ms @48 k), feedback pinned to 0.70-0.88, coils to
  2-3, dispersion remapped from 1..256 to a **0-24 stage** scale (the null
  sweep bounded the safe allpass depth), and the per-coil delay LFO forced
  off (rate = depth = 0 — the wobble read as a "modulated" spring).

The `spring` param of TapeEcho selects the mode (0 Standard, 1 Tape). The
Tape Echo tile's spring drive, size, decay, dark, and diffuse knobs map to
the SpringReverb params; Dark/Diffuse are hidden from the face (the spring is
tuned enough) and ride at their 0.65 / 0.60 defaults, staying live in the
state/gate/DSP machinery.

Like the other model-less effects, `process()` replaces the dry in the
buffer with the WET sum (echo + spring); the block's surrounding input-gain /
EQ / Mix / Out-gain machinery blends wet against the dry copy. Power/bypass
is the block's enabled flag + wet fade, not a param.

## Chain/UI integration

- **Face (10 knobs)**: `paramsFor()` in
  `plugin/ui/views/gallery/EffectParams.cpp` returns Time, Feedback, Drive,
  Bass, Treble, Echo, Rev, Wow, Age, Noise for the tile; E Pan, R Pan, and
  Dwell are face-off (the 10-param cap) and ride the node strip.
- **Routing toggles (5)**: `EffectTile.cpp` wires H1, H2, H3, Rev, and Sync
  as toggle buttons reading/writing `block_.tapeEchoHead1/2/3`,
  `tapeEchoRev`, `tapeEchoSync`.
- **Param plumbing**: all TapeEcho params are stored 0..1 (Age 0/1/2,
  Sync-mode Rate as a 0..10 detent) on `Params`; human-facing units (ms, Hz,
  gains) are derived inside `setParams()` so stored values never escape
  their clamps — the round-trip gate in
  `test/src/effect_ui_scale_tests.cpp` enforces this.
- **Threading**: `prepare()` from `prepareToPlay` sizes the delay lines;
  `setParams()` on the message thread under `chainMutex` precomputes
  per-sample state; `process()` on the audio thread with zero allocation
  (the spring I/O scratch is a 1-sample stack buffer referencing a
  preallocated array).
- **Lanes**: `setLane()` picks the L/R share of the panned returns in
  stereo-chain mode (inert in mono-chain mode), using the constant-power
  balance law L = √(1-p), R = √(p).
