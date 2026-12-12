---
type: "Reference"
title: "Spring Reverb System"
description: "The EffectKind::SpringReverb block: the 4-mode selector and its save contract, the character-pass laws, the musical modulation retune, the Classic 964db018 bit-identity gate, the Tape real-tank window, the Lush Hadamard FDN tank, the shared SpringTankMath.h law, the TapeEcho spring-return integration, and the CPU/test contracts."
tags: [reverb, springreverb, dsp, modes, bit-identity, tapeecho]
openwiki_generated: true
verified:
  - by: openwiki/0.9.0
    at: 2026-12-12T22:35:42.169Z
sources:
  - id: openwiki-source-efd73ee147f5a6f156bd8ffe
    resource: repo://plugin/include/effects/spring/SpringTankMath.h
  - id: openwiki-source-cae28cd39989113d05981d35
    resource: repo://plugin/include/effects/springreverb/SpringReverb.h
  - id: openwiki-source-b1ce19049c4177b4bbd6b633
    resource: repo://plugin/include/effects/tapeecho/TapeEcho.h
  - id: openwiki-source-3fd56d4ac6cdcd53aebd94bb
    resource: repo://plugin/src/effects/rackreverb/reverbbuffer.cpp
  - id: openwiki-source-a301af578b480472c83fab60
    resource: repo://plugin/src/effects/springreverb/SpringReverb.cpp
  - id: openwiki-source-a30eb182b4a0f7aa927011d0
    resource: repo://plugin/src/effects/tapeecho/TapeEcho.cpp
  - id: openwiki-source-906b35776f47040ec6806bce
    resource: repo://plugin/src/ProcessorState.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-eb6e55b68712208f16dad484
    resource: repo://test/src/reverb_ceiling_p0_tests.cpp
  - id: openwiki-source-af785d96133474fe1a0f8b6c
    resource: repo://test/src/spring_reverb_bx15_probe.cpp
  - id: openwiki-source-acb248903e8ec00bd0f2f5ed
    resource: repo://test/src/spring_reverb_effect_tests.cpp
generated: { by: "pi", at: "2026-12-12T22:35:42.169Z" }
---

# Spring Reverb

`EffectKind::SpringReverb` — a standalone four-mode spring reverb.
Engine: `plugin/include/effects/springreverb/SpringReverb.h` +
`plugin/src/effects/springreverb/SpringReverb.cpp`, with the tank math
shared from `plugin/include/effects/spring/SpringTankMath.h`
(namespace `t3k::spring`). Like the other model-less effects,
`process()` replaces the buffer's dry with the WET spring sum — the
block's surrounding input-gain/EQ/Mix/Out-Gain machinery blends against
the dry copy ("Wet Only" = Mix at 100%). **Zero latency**: every stage
is causal (no look-ahead, no oversampling). Threading law like
Chorus/Delay: `prepare()` sizes the lines; `setParams()` on the message
thread under `chainMutex` precomputes per-coil state; `process()` on the
audio thread with zero allocation. All Params store 0..1 (fraction01
scale) — human-facing units are derived inside `setParams()` so the
stored value never escapes the clamp (round-trip gate in
`test/src/effect_ui_scale_tests.cpp`).

## Mode selector & the save contract (exact)

`enum Mode` (SpringReverb.h:59-67), `kNumModes = 4`:

| value | name | law |
|---|---|---|
| 0 | `kStandard` | the modern character pass (boom/splash/envelope) |
| 1 | `kTape` | the tape derived-constant reshape on the modern law |
| 2 | `kClassic` | the pre-character-pass law of 964db018 (bit-identity gated) |
| 3 | `kLush` | the modern law + a compact stereo tank mixed underneath |

**SAVE CONTRACT (header verbatim): 0/1 are the historical persisted
values (`springReverbMode`) and their behaviours; never renumber or
repurpose them.** `springReverbMode` is the single user-facing mode
axis; save writes it (ProcessorState.cpp:549), load clamps to
0..kNumModes-1 with default 0 (:1104). The per-preset `mode` field in
Params is the same 0..3 axis.

## Character pass (Standard law)

Measured against the BX15 beds (`test/src/spring_reverb_bx15_probe.cpp`):
size-scaled density combs with cross-coupled lines (each line driven
partly by the previous line's output — the smeared, metallic stereo
character), the loop-damping split into a tanh soft-clip, a shared LF
**boom resonator** on the mid drive, a per-coil ting (**splash**)
bandpass **outside the loop**, and a level **envelope** modulating the
damping and the output saturation. `kMaxCoils` ≤ 7
(`t3k::spring::kMaxCoils`).

## Musical modulation law (Standard/Lush retune)

- **Rate**: `kSpringModRateMaxHz = 8.0` — the norm²·8 Hz law keeps the
  FULL dial inside the spring-drift band (10% → 0.08 Hz, 50% → 2 Hz,
  100% → 8 Hz). The legacy law put 25-100 Hz (audio-rate tremolo, not
  spring wobble) at/above mid-dial.
- **Depth cap**: `kSpringLfoDepthCapMs = 2.0` — LFO-modulated tap travel
  is limited to 2 ms (rate-scale aware, converted to samples at the
  prepared rate) instead of up to 0.5·baseDelay (±8 ms default, ±16.7 ms
  max — the tap slewed faster than real time: extreme FM wobble). Gated
  on the LFO actually moving and applied to the derived depth target in
  `setParams`; the rate-0 frozen offset is static character, pinned by
  the Classic goldens' prepare-time glide snap and by
  `RateScalingEqualDuration`.
- **Detune span**: `kSpringDetuneSpanRetuned = 0.25` — the raw ±4%
  per-coil LFO draw scales to ±1% on the retuned modes (at musical
  rates the wider scatter read as random chorusing). **Classic keeps
  the full ±4%** and the legacy 25-100 Hz law verbatim — the vintage
  tremolo top end is a documented quirk of the gated recipe.

## Classic — the 964db018 bit-identity gate

Classic is the pre-character-pass law (fixed 223/307 density combs,
single one-pole damping, symmetric tanh), **bit-identity gated against
commit 964db018**. Gate design
(`test/src/spring_reverb_effect_tests.cpp:1096-1240`): goldens were
produced by rendering the exact spec through 964db018's SpringReverb in
a temporary worktree with DspTests' exact flags, then re-rendered
through HEAD's mode 2 — all digests matched bit-for-bit for **both the
plain Classic law and the tapeClamps request**. Scope: impulse + LCG
noise-burst renders at three param sets (A mid, B hot/large, C
small/damped) × L/R = **12 golden digests**, 2 s (`kGateSamples =
96000`), `kGateSeed = 0xC1A51C`. Params set EXPLICITLY on both sides
(964's NSDMI modRate was 0.05, HEAD's is 0.0 — the LAW must match, not
the defaults). Stereo in/out only: the character pass added the mono
lane-group coil split (a post-964 correctness change Classic keeps);
the stereo path is the shared law. The old equivalence
"TapeEcho spring=1 == 964's mode 1" is deliberately retired — the gate
pins the shared recipe with the window unset.

## Tape — the real-tank window

`kTape` is the tape derived-constant reshape on the modern law. Its
size maps linearly across the **real-tank window**
`kTapeTankWindowMinSmp = 1500` / `kTapeTankWindowMaxSmp = 4000`
(SpringReverb.h:85-86, specified at 48 kHz, rate-scaled) — the block's
own real-tank default. Engine-internal request fields (NOT persisted,
NOT on the ChainBlock face, never set by the public block — only
TapeEcho sets them):

- `tapeClamps` (SpringReverb.h:131): apply the Tape derived-constant
  clamps (tape feedback, 2-3 coils, 0-24 stages, LFO off) on top of the
  CURRENT mode's law.
- `tapeDelayWindowMinSmp`/`tapeDelayWindowMaxSmp` (:145-146): when BOTH
  are > 0 and the tape clamps are active, the tape base delay clamps the
  rate-scaled sizeToSamples length to [min, max] (base-rate samples)
  INSTEAD of the shared 0.40× / [400, 800] tape recipe.

With the window fields UNSET (0/0), `kClassic + tapeClamps` keeps the
964db018 shared [400, 800] tape recipe **byte-identical** (the
ClassicTapeClamps gate); `kTape` never rides that path — its
unset-window default is the real-tank window.

## Lush — the Hadamard FDN tank

`kLush` = the modern law + a compact stereo tank mixed underneath at a
gliding level. Tank constants are deliberately **SpringReverb-local**
(the same rule as the character-pass constants — SpringTankMath.h's
values are bit-identity-gated for RackReverb's SpringStage and must not
change): `kTankLineMs[4] = {97, 127, 163, 211}` ms at 48 kHz (prime-ish,
rate-scaled in prepare), `kTankLoopGain = 0.78` with the **orthogonal
Hadamard matrix** → unconditionally stable loop with a several-second
lush tail, `kTankDampHz = 4500` one-pole in-loop HF loss. The tank's
push sources match its decode contract (image preservation — the audit
wave-1 LushTank push/decode fix); input feed and output trims sit the
tank UNDER the spring sum.

## Shared SpringTankMath.h law

`SpringTankMath.h` (namespace `t3k::spring`) is consumed by BOTH
SpringReverb and RackReverb's SpringStage (`reverbbuffer.cpp:282`,
:307 reference the shared density-delay constants). Its values are
**bit-identity-gated for RackReverb's SpringStage** — changing them
breaks the RackReverb goldens, so new voicing constants live
effect-local. **All sample-count constants are specified at 48 kHz and
scaled by `sampleRate_/48000`** in prepare()/setParams() so
oversampling (the chain prepares at 48000 × factor) does not retime the
spring — the same conversion RackReverb's SpringStage does.

## TapeEcho spring-return integration

TapeEcho's `spring` knob drives the spring as a REAL reverb tank
(TapeEcho.cpp:211-236): `sp.mode = kClassic` with
`sp.tapeClamps = (p.spring >= 0.5)`, the real-tank window
`kTapeTankWindowMinSmp/MaxSmp` (:215-216), size mapped from the tank
length (:227), resonance/damping/stages from the tape face
(:228-230), `modRate = 0.05` (:235). The engine-internal
`tapeClamps` = feedback clamp [0.70, 0.88], 2-3 coils (:187). Why the
window exists: the shared [400, 800] recipe capped the loop at 16.7 ms
(T60 0.1-0.6 s — "barely any actual reverb") and saturated the Size
knob above ~49% (SpringReverb.h:134-141). The spring return carries
`kSpringReturnMakeup = 2.0` (`reverbLevelGain_ = reverbLevel × 2.0`,
TapeEcho.cpp:153-154), and the `reseedSpring(seed)` seam forwards to
`SpringReverb::reseedSprings` (TapeEcho.h:95) so preset loads re-roll
the coil character. The TapeEcho treble law lives on the
[tape-echo](tape-echo.md) page.

## UI

Node strip: the `srStrip` band condition includes `springReverb`
(NodeView.cpp:1588); the mode line shows
`SpringReverb::modeName(b.springReverbMode)` (:1773-1774); the preset
bar carries **5 factory spring presets with the mode pinned per
preset** (:2312-2314; the branch also carries `oceanReverb` since the
2026-12-12 Ocean treatment); icon `custom_icons::kFxSpringReverb` (:324).

## CPU ceilings & tests

Spring budget is the **2× reverb ceiling** (D2 law):
`kSpringCeilingUs = kReverbCeilingUs * 2.0` with `kReverbCeilingUs =
90.0` (reverb_ceiling_p0_tests.cpp:251-252) → ~180 µs/block, enforced
at BENCHMARK tier (`script/test-dsp.sh`); per-mode guards
`SpringReverbModeCpuBaseline` / `SpringReverbModeCpuGuard` (:455/:491).
Test contract: **32 TESTs** in `test/src/spring_reverb_effect_tests.cpp`
(all `SpringReverbTest` — liveness probes, the Classic golden gate,
rate-scaling, mode laws) plus the BX15 measurement probe. Decay-law
guards assert the decay law, never a silence floor.
