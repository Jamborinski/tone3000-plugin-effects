---
type: "Reference"
title: "BBD Delay"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-07T04:14:01.544Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-07T04:14:01.544Z
sources:
  - id: openwiki-source-645fcec1d0779d4d397d8ec7
    resource: repo://plugin/include/effects/bbd_delay/BbdDelay.h
  - id: openwiki-source-329a4a1c047ef8ee5e5ee079
    resource: repo://plugin/src/effects/bbd_delay/BbdDelay.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-f514a843572cda6eeb25fe5f
    resource: repo://test/src/bbd_delay_tests.cpp
---

# BBD Delay

`EffectKind::BbdDelay` — a modelled BBD analog delay: a delay line with the
time-warble, high-frequency loss and saturation of a BBD analog device.
Described here by in-repo identifiers only.

## Signal flow and contract

The wet signal is the delayed (echo) path ONLY — the house Mix on the block
blends it against the dry copy (the wet-only output contract shared by the
effect blocks). Per-sample path
(`plugin/include/effects/bbd_delay/BbdDelay.h`):

input → write allpass (coloration, grain-gated) → delay-line write
(+ accumulating BBD noise, grain-gated) → mod generator (slow wow LFO +
slew-limited fast jitter) → 64-tap windowed-sinc fractional read → S&H
grain hold (virtual clock) → feedback tap → lowpass damper bank (tone =
brightness; 0 = dark/400 Hz, applied to the feedback) → soft-clip (dirt) →
stereo width (Haas lane offset) → wet out.

Threading: `prepare()` (from `prepareToPlay`) sizes the line and arms the
modulation state; `setParams()` runs on the message thread under
`chainMutex`; `process()` runs on the audio thread with zero allocation.
The block builds on the shared engine cores: `engine/coeff_store.hpp`,
`allpass.hpp`, `modulation.hpp`, `delay_kernel.hpp`, `biquad_bank.hpp`.

## Modes are documented-dead (P7)

`kNumModes = 4`, but modes 0..3 are DOCUMENTED-DEAD: the signal path does
not consume `mode`, so all four render bit-identically today. They are kept
for state/preset compatibility pending a product decision — do NOT delete
or wire without one. The AllParamsSweep mode-distinctness check flags this
honestly rather than hiding it.

## The Time-knob law (P8)

A live Time-knob move glides the delay target over a FIXED house glide:
`kTimeSlewMs = 24.0`, matching the rack Delay (`Delay.h kTimeSlewMs =
24.0`) and Studio Delay (`sampleRate * 0.024`) laws exactly — a linear ramp
from the current live position to the new goal, click-free, never
teleporting. A COLD engine (no samples processed since prepare/reset) still
snaps, so set-then-render flows are exact and renders at rest stay
bit-identical. The regression note is preserved in the header: the original
P8 shipped a 0.25 samples/sample RATE cap (borrowed from a Chorus LFO-edge
slew) that, across this block's 2 s range, took 7.2 s to settle a
2000→200 ms move — "sounds completely broken with no actual delay."

## Virtual clock (P4c) and the grain law

The fractional read is held between ticks every `kVirtualClockDiv = 4`
samples (12 kHz hold at 48 kHz), and the held↔interpolated blend is gated
by the Grain knob (blend law with no gain stages, per lessons.md:8).
`grain = 0` → pure interpolated read — an exact, bit-identical bypass of
the S&H. The hold rate is a measured law: a 6 kHz hold put the first S&H
images at −13.8 dB under the carrier in the 5–7 kHz harsh band ("tinny");
at 12 kHz the images sit at 11–13 kHz, ≤ −20 dB under the carrier, out of
the harsh band. Pinned by `ShHoldImagesStayOutOfTheHarshBand`.

## BBD noise (P4a)

One deterministic draw per sample added at the WRITE, so it recirculates
and the tails get progressively noisier like a real chip. Scaled by grain
and by sqrt(1−g²) so the ACCUMULATED steady-state floor stays at
`kBbdNoiseAmp`/√3·kWet ≈ −57 dBFS at every feedback setting — at or below
the sibling BbdChorus's measured −54 dBFS ceiling. `grain = 0` → clean
digital silence.

## Levels, headroom, width

- `kWetLevel = 0.85`: the read path is a near-0 dB windowed-sinc pair (P1),
  so a single-pass echo lands at ≈ input level; 0.85 keeps sustained
  74%-feedback repeat-train buildup below the house 1.0 peak ceiling. (The
  old 1.8 existed solely to compensate the read lobe's ≈ −19 dB of darkness
  and clipped at 3.73 under the old 8× boost.)
- `kDelayLineHeadroom = 256` samples on top of 2·sampleRate when sizing the
  2 s line: covers the 64-tap FIR ±31 window, the ±4-sample mod
  perturbation, and write margin, so the read never wraps into the current
  write position.
- Haas width: `kMaxHaasSamples = 12` (≈0.25 ms per side ≈ 0.5 ms L/R split,
  inside the Haas precedence window); width=0 → both lanes read the same
  position.

## UI

The node strip uses the 6-column tapeEcho variant: 18 knobs laid out over
three rows (`NodeView.cpp`, "3rd row (n > 16: tapeEcho's 18 knobs)"), with
the strip band reserved in the node-stack layout (`bbdBand`).

## Tests

43 TESTs in `test/src/bbd_delay_tests.cpp` covering the laws above (S&H
images, cold-snap vs live-glide, noise floor, wet level, mode
bit-identity).
