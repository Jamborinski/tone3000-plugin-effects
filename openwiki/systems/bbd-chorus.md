---
type: "Reference"
title: "BBD Chorus"
openwiki_generated: true
generated: { by: "pi", at: "2026-12-15T23:48:46.680Z" }
verified:
  - by: openwiki/0.9.0
    at: 2026-12-15T23:48:46.680Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-390a91d8a8e804df9064d506
    resource: repo://plugin/include/effects/bbdchorus/BbdChorus.h
  - id: openwiki-source-36b018aee910cd1d3f5cedd2
    resource: repo://plugin/include/effects/bbdchorus/lfos.h
  - id: openwiki-source-86a7d7c660cec0f642ce0142
    resource: repo://plugin/src/effects/bbdchorus/bbd.cpp
  - id: openwiki-source-a126d8723372c450843e2b66
    resource: repo://plugin/src/effects/bbdchorus/BbdChorus.cpp
  - id: openwiki-source-b7114d2c5eb3e341a5d2bdaa
    resource: repo://plugin/src/effects/bbdchorus/lfos.cpp
  - id: openwiki-source-c181f978df7f65c97221e13e
    resource: repo://test/src/all_params_sweep_tests.cpp
  - id: openwiki-source-cbfd7c9269d929e96fa96515
    resource: repo://test/src/bbd_chorus_tests.cpp
---

# BBD Chorus

`EffectKind::BbdChorus` — a BBD chorus: three bucket-brigade delay lines
(phases 0, ⅓, ⅔) under slow/fast LFO clock modulation, with the house M/S
width law, Clarity/Clean grain surfaces, and a 9-mode character axis.
The DSP is a derived work from an open-source ensemble-chorus engine with
the BBD line model after C. Raffel (DAFX 2010); attribution lives in the
source-file headers only (`plugin/include/effects/bbdchorus/BbdChorus.h`,
`bbd.h`, `bbd.cpp`) — per user ruling 2026-12-14 the wiki carries no
license-label or notice-file gap content.

## Layout

Host class + ported cores under
`plugin/{include,src}/effects/bbdchorus/`: `BbdChorus` (host, param
funnel), `chorus` (full ensemble chorus), `bbd` (bucket-brigade line),
`lfos` (per-LFO modulation incl. ensemble detune), `dsp` (shared helpers).

## Bit-identity gating (the guard pattern)

Off-state renders must be bit-identical to the pre-effect signal. The
ensemble detune is gated by constant selection: `rndamt == 0` skips every
detune path (`lfos.h`) — detune applies ±2%·rndamt per LFO, redrawn every
50–200 ms and slewed. With the detune knob at 0, a render-compare against
a bypassed chain matches bit-for-bit. This is the repo's guard-pattern
catalog discipline: off-states are proven by rendering, not by reading code.
Mode 0 (kStandard) renders the pre-wave chain bit-identically through the
same hard-skip discipline (see Mode wave below).

## Mode wave (2026-12-14, commit 0498fe96)

`bbdChorusMode` (int 0..8, `BbdChorus::kNumModes = 9`, append-only — never
renumbered) appended LAST in the engine Params and the 16-field positional
packer, riding all five carriers (ChainBlock field + packer →
ProcessorState save/load with `jlimit(0,8)` + factory fallback 0 →
ProcessorChain row/copy/ValueTree/zero-seed setter + BOTH whitelists
`isEffectParam` and `isDiscreteEffect` → ChainState clamped parse →
NodeView UI). Modes:

| # | Mode | Character (hard-skip, zero-seed) |
|---|------|----------------------------------|
| 0 | Standard | bit-identical default; golden digest pinned |
| 1 | Ensemble | static inter-line clock spread (beating from sample 1) + depth floor 0.45 + engine-side makeup +4.0 dB |
| 2 | Wide | M/S side gain `g = 2·width + 1.0` on wet (ramped, hard-skip); trim −4.0 dB |
| 3 | Warped | deterministic golden-ratio two-LFO beat walk on the clock mod, L/R-opposed, no PRNG |
| 4 | Doubler | STATIC double-track: constant read-offset {0,5,10} stages + gain imbalance + makeup +3.5 dB; NO rate floor (sub-25 ms law) |
| 5 | Throb | wet-bus downward-only pump ~2.75 Hz + engine-side `kThrobMakeup = 1/(1−d/2)` |
| 6 | Warm | (replaced Grit per user ruling) creamy unit-gain `softClipUnit` write saturation, drive 2.0, under a 6 kHz warmth one-pole + regen floor 0.3 |
| 7 | Damped | (replaced LoFi per user ruling) per-generation cubic ease-out write damper driven by LpfFreq (400 Hz..12 kHz) + forced grain floor 1.0 + noise floor 0.35; ZOH/quantise removed |
| 8 | Chip | grain forced 1 + clock-feedthrough/noise floors (max stair-step charge-transfer character) |

**Zero-seed ruling:** no mode change ever moves a user knob — character
rides mode-internal always-on floors (`max(user, floor)` / `min(user, ceil)`
whole-term selects on `*Eff` copies in setParams) + hard-skip branch swaps.
The `lastMode_` latch updates AFTER the live-edge check; `reset()` re-syncs;
`setParamsFromState()` pre-syncs (restore never fires the edge); the live
edge calls `resetModeDynamics()`, which snaps transition ramps to exact
hard-skip endpoints so mode 0 stays bit-identical. Damped/Chip force grain
IN-MODE (overriding Clean's grain→0 per the forced-voice precedent).

**Digests:** mode-0 golden RE-CUT `0x17427f84` → `0x7a240ca0` — deliberate,
documented in-test: factory `lpfFreq` default raised 0.3 → 0.4 (8.3 kHz) so
the AA knob is audible (measured AA-high/low HF ratio 1.10× at 0.3 vs
4.29× at 0.4; user chose the raise). Churn self-consistent at `0xf257fd48`.

**Level parity / trims:** `kBbdChorusModeTrimDb[9]` = ALL 0.0f — the
surgical law (0.0f or ≤ −3 dB) held because the quiet modes (Ensemble
−1.64/+0.92, Doubler worst +2.22) were fixed ENGINE-side via
`kEnsembleMakeup`/`kDoublerMakeup`, never by positive trims; tau 0.05 s,
snap-on-prepare, applied post-engine/pre-mix in `Processor.cpp`.

**Drift reconciliation (same commit):** engine NSDMI defaults now equal the
chain defaults everywhere (delay 0.12, regen 0.08, slowRate 0.35, fastRate
0.3, aa 0.4, lpfFreq 0.4, lpfQ 0.65), stale BlockRow literals and comments
fixed (regen is a 0..0.2 engine cap), and the fresh-block post-splice re-arm
push closes the arming gap (SpringReverb/OceanReverb pattern).

**UI:** mode line + display-only 4-column family menu (Standard {0} ·
Ensemble {1,2,4} · Motion {3,5} · Character {6,7,8}); the Clean toggle keeps
the tapA header slot; presets Default/Ensemble/Warm carry the mode key
FIRST (16 params; the first row was renamed from "Factory" per the
2026-12-15 Default-row law — values unchanged, == the fresh-insert NSDMI
16/16); the node-cell border REFERENCES June Chorus's blue
constant in `NodeModel.cpp` (cannot drift).

**Distinctness:** pairwise nrmsd minima — raised-dial 0.2987, clean-canvas
0.0565 (gate 0.05). Known probe note: Standard-vs-Wide measures 0.0481 on a
mono L==R canvas — Wide is a stereo side-gain character; audition in stereo.

## Param maps worth knowing

- `stages`: 5 detents — 512/1024/2048/4096/8192.
- `wave`: 5 detents — Sine/Square/Saw/Ramp/Triangle.
- `delay`: design delay is nstages/(2·clock), but the ACTUAL line delay is
  one full lap ≈ 2× the design value (upstream convention); the per-detent
  table lives in `ChainBlock.h` (`bbdChorusDelay`).
- `mix`: wet gain is sqrt(mix) (0.5 → 0.707); the dry copy is the block Mix.
- `regen`: scaled to engine 0..0.2 (knob 1.0 = 0.2; runaway was measured at
  0.35/0.5 — the stale "0..0.5" comments were corrected 2026-12-14).
- Factory defaults (post-reconciliation, engine NSDMI == every chain mirror):
  delay 0.12, regen 0.08, slowRate 0.35, fastRate 0.3, aa 0.4, lpfFreq 0.4,
  lpfQ 0.65; verified by
  `ChainLoadParamRestoreTest.AuditedDefaultsAgreeAcrossEveryMirror`.

## Shared laws with sibling effects

- `width` is the M/S law's home: 0 = mono, 0.5 = stock/unity, 1 = extended
  (side gain on the WET only). JuneChorus and TapeEcho cite the same
  landmarks. Wide mode adds `g = 2·width + 1.0` at the same law site
  (ramped entry, hard-skip outside the mode).
- `clarity` is the one documented Clarity law: grain amount (1 − clarity)
  plus a wet LPF swept 24 kHz → 6 kHz exponentially (`BbdChorus.cpp
  applyParams`). 0 = full lo-fi grain, 1 = clean smoothed line.
- `clean` (default ON) is a gain-stage toggle: it steps down into the grain
  stage, makes up after, and turns shaper/noise off — Clarity is NOT
  overridden and stays live under Clean.

## Tests

`test/src/bbd_chorus_tests.cpp`: the 25 TESTs of family `BbdChorusTest`
(no-clipping-at-defaults, every-knob-liveness, off-state render-compare)
plus the 17-test `BbdChorusModeTest` battery — golden digest + churn,
pairwise distinctness (raised AND clean-canvas), bounded/finite at regen-max
in all modes, clamp+name pins, zero-seed latch, click-free, trim-surgical +
±3 dB parity, Warm/Damped character guards with measured signatures (Warm h3
saturation 127× Standard; Damped HF ratio 0.2125 with no ZOH steps), and the
AA liveness guards (`AAAKnobIsAudibleAtFactoryDefaults` ratio 4.286×;
`AAKnobCommitIsLiveThroughCarrierPath` + a UiTestbed strip-drag scenario —
the knob path is ground truth, not carrier-level setBlockParam alone).
The all-params sweep carries a BbdChorus KindSpec row with intModeAxis=9.
