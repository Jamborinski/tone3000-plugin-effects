---
type: effect-system
title: Studio Delay effect system
description: The Studio Delay block — a 17-mode modelled studio delay (biquad-filter, BBD, tape, pitch and ducking families) with the 2026-12 correctness wave (2pi corner fix, noon transparency, Tone revival, BBD fc/T law, unity tape clip, Q<1 stability rule) and its T1-T4 tap-button UI.
tags: [effect, delay, studio-delay, bbd, tape, dsp]
verified:
  - by: openwiki/0.9.0
    at: 2026-12-07T04:03:07.360Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-20ccbc7b2e0e740ecdc75d17
    resource: repo://plugin/include/effects/studio_delay/StudioDelay.h
  - id: openwiki-source-2967745298cd95aee61b0fdb
    resource: repo://plugin/src/effects/studio_delay/StudioDelay.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-fd75a3058aa51eb11f055ab2
    resource: repo://plugin/ui/views/nodeview/StudioDelayKnobSpecs.h
  - id: openwiki-source-772b9af726ffc9290c13d3d6
    resource: repo://test/src/studio_delay_audit_probe.cpp
  - id: openwiki-source-f7314a6753252640f3c29f89
    resource: repo://test/src/studio_delay_tests.cpp
generated: { by: "pi", at: "2026-12-05T23:52:38.436Z" }
---

# Studio Delay effect system

`StudioDelay` (`EffectKind::StudioDelay`, kind string `"studioDelay"`) is a
**17-mode modelled studio delay** (`kNumModes = 17`): modes 0=Digital,
1=Pitch, 2=BBD, 3=PitchDuck, 4=HiFi, 5=Tape, 6=BBDuck, 7=RevPitch, 8=Ghost,
9=LoFi, 10=TapeDuck, 11=Clarity, 12=ChromeTape, 13=RichPitch, 14=PhaserDDL,
15=Quartz, 16=Analog. Seven modes ride biquad filter banks; the per-mode
laws are **contracts pinned by tests**, not suggestions —
`All17ModesAreBoundedAndFinite` sweeps every mode at 48 kHz with
mod+density+ducking on and asserts |out| < 1e4.

## The 2026-12 correctness wave

- **2π corner fix (P1):** biquad corner frequencies use
  `w = 2.0 * M_PI * f / sampleRate_` (StudioDelay.cpp:112/137). The former
  `π·f/sr` left **all 7 biquad modes one octave dark** (−11.6…−13.2 dB AT
  the designed corner; e.g. HiFi 8 kHz pass/repeat −35.0 → −14.7 dB after).
- **Noon transparency (P5):** Digital/Quartz ride a half-wave alpha law —
  the factory preset's first echo no longer collapses (α¹³ 0.513 → 1.0).
- **Tone revival (P3):** the Tone knob was bit-inert in modes 1, 2, 3, 5,
  6, 10, 14; now live everywhere (maxdiff 0 → ~0.09; Tone = 0 stays
  bit-transparent).
- **BBD fc ∝ 1/T law (P4):** the BBD-family modes (2/3/6) carry the
  `bbdLawNorm_` proportional-to-time darkness law ported from the
  `Delay.cpp` pattern (the analysis report's "bbdchorus pattern" did not
  exist — grep-verified); 1000 ms settings now darken −23…−29 dB instead of
  staying flat at −9.21.
- **Unity tape clip (P6):** `clipLut_[i] = tanh(1.5·t)/1.5` (StudioDelay.cpp:260)
  — the former clip added +4.4 dB of makeup, so fb = 0.9 loops GREW
  (1.32×/repeat); with the unity clip they decay strictly. ChromeTape's
  metallic peak is now wet-only (+12.5 dB measured vs the +6 dB docs).
- **Cutoff table (P2):** `fc(tone) = bright + (floor − bright)·tone`, noons
  4400–6600 Hz (HiFi 6600 Q 0.7 … Ghost 4400 Q 0.8), floors 800–1200 Hz,
  warm-family ordering preserved at every Tone position.

## Stability rules (house)

- **Loop gain < 1 everywhere — including biquad modes where the clip slope
  multiplies Q.** Trimming brightness exposed modes 11/12/13
  (Clarity/ChromeTape/RichPitch) violating the rule: Q = 1.0 × 1.155 clip
  slope = **1.04 > 1**, masked by the dark corner pre-fix, rang 24–36× after
  brightening → Q trimmed to **0.9** (−0.6 dB bump, ear-flagged).
- Feedback is clamped to `kMaxFeedback = 0.9` (StudioDelay.h:82).
- The tone cascade `toneAlpha = 1 − 0.1·toneDark` must stay GENTLE — an
  aggressive alpha (~0.475) hits ~5e-7 peak and turns Tone into a brick
  wall (the first ModKnobWaversTheTap failure).

## Params and wiring traps

`StudioDelay::Params` is a **positional aggregate**: the
`ChainBlock::studioDelayParams()` mirror MUST match field order exactly —
mode is an **int** mid-struct and `modRate` is **0..1 normalised, NOT Hz**;
a mismatched order silently mis-wires every knob. The test `render()`
helper must return channel-0 samples in order (not interleaved) or a
single-sample dirac echo reads as 0. Zero-latency: all modes are causal
(delay lines + LCG noise-LFO + wobble + allpass diffusion), no look-ahead.

## UI

The node strip carries **T1–T4 tap buttons** (params `studioDelayTapA..D`)
in the highlight-only house style matching RackDelay (plain labels, lit/
unlit, no ": On/Off" suffixes). The mode menu presents four groups —
**Digital / Mod / Analog / Duck** (TapeDuck rides Duck) — display-only
grouping and renames that never shift the mode ints.

## Tests

`test/src/studio_delay_tests.cpp` (16 TESTs) pins every wave item with
fails-pre-fix demonstrations (8 new cases), plus the bounded/family sweeps
and the `StudioDelaySonicProbe` material harness. Standing probe rule from
this file's history: `juce::AudioBuffer<float>` is **not zero-initialized**
— any test feeding an engine must write (or zero) every sample the engine
will read, or heap-garbage NaNs propagate into later, unrelated failures.
