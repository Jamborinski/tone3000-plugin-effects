---
type: "Reference"
title: "NAM Amp tone stack"
openwiki_generated: true
verified:
  - by: openwiki/0.9.0
    at: 2026-11-21T22:44:40.931Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-fee178d153a5a005066f5b57
    resource: repo://plugin/include/effects/amphead/AmpHeadAmpCircuits.h
  - id: openwiki-source-e0b85baeac97146b87b648dc
    resource: repo://plugin/include/effects/amphead/AmpHeadPowerTone.h
  - id: openwiki-source-d77aa0012a71e655f23ec3c6
    resource: repo://plugin/src/effects/amphead/AmpHeadAmpCircuits.cpp
  - id: openwiki-source-acae5a0bb2e611527607ea2b
    resource: repo://plugin/src/effects/amphead/AmpHeadCircuitMasks.h
  - id: openwiki-source-5948a9eee91b376c2007a1e7
    resource: repo://plugin/src/effects/amphead/AmpHeadPowerTone.cpp
  - id: openwiki-source-7a3c11cd64bc8d6de4397623
    resource: repo://plugin/src/effects/amphead/AmpHeadToneStack.cpp
  - id: openwiki-source-188eb58cae406426dba902dc
    resource: repo://plugin/src/Processor.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-39eccaff3763d01906c97bca
    resource: repo://tools/gen_amp_circuits.py
generated: { by: "pi", at: "2026-11-20T17:14:09.938Z" }
---

# NAM Amp tone stack

The **NAM Amp** block is a NAM model with an amp-head control chain bolted on: an
input filter, a selectable tone stack, a 5-band graphic EQ, a presence/depth
stage, and an enhancer. It exists so a neural amp model can be shaped the way a
real amp head is — with tone pots, a graphic EQ, and presence/depth — without
baking those stages into the model.

## Block type and engine sharing

The block is `ChainBlockType::NAM_AMP` (id `"namamp"`). It drives the **same**
`namEngine` as a plain NAM block: `isNamLikeBlock(type)` is true for both `NAM`
and `NAM_AMP`, and every engine site (load, prepare, process, state) keys off that
helper, so a NAM Amp block loads and runs a model exactly like a NAM block does.
The amp-head modules are the extra state that distinguishes it; they are inert on
any other block type.

A block becomes a NAM Amp block via the chain snapshot's `params.namAmp` flag
(`ChainState` parse), which sets `effectKind = "namamp"` and reads the `amp*`
parameters.

## The amp-head control chain

The amp-head modules live in `plugin/include/effects/amphead/` (impls in
`plugin/src/effects/amphead/`). In the post-chain they run in a fixed order, each
gated by its own `isActive()`:

1. **`AmpHeadInputFilter`** — a pre-model input stage.
2. **`AmpHeadToneStack`** — the selectable tone stack (below).
3. **`AmpHeadGraphicEq`** — a 5-band graphic EQ (100 / 300 / 1k / 3k / 10k) plus
   low/high cuts.
4. **`AmpHeadPowerTone`** — the presence/depth stage (below).
5. **`AmpHeadEnhancer`** — a dry/wet + thickness/body/brilliance post stage.

`AmpHeadBiquad` is the shared RBJ Audio-EQ-Cookbook biquad (TDF2, zero-allocation,
per-channel `z1[2]/z2[2]` state) used by the tone stack's Generic path and the
presence/depth stage.

## The tone stack (`AmpHeadToneStack`)

The tone stack is selectable from a dropdown of **29 entries**: a **Generic**
3-band EQ at index 0 (the default — the plain tone control a regular NAM block
loads: low shelf / bell / high shelf via `amphead::Biquad`, flat at knob 5, full
boost at 10), followed by **28 real amp-head tone circuits** (Fender-family,
Marshall, Vox, Hiwatt, Dumble, Sovtek, ...). Circuit ids are short and
**brand-free** (e.g. `5f6a`, `mars`, `vox`, `dmbj`); the display names in the
dropdown are likewise generic.

### The circuits

Each circuit is a linear time-invariant transfer function `H(s) = N(s)/D(s)`
whose coefficients depend on the three pot positions (bass / mid / treble). The
three band knobs map 1:1 to those pots (knob 0..10 → pot 0..1). The topologies are
pure arithmetic (no `Math.*`, no `**`), so they port to C++ directly; the 28
`computeXxx(bass, mid, treb)` functions live in `AmpHeadAmpCircuits{,Fender,Amps,
Other}.cpp` (split across translation units because a few — the 1073-style and the
Dumble ones — have very deep coefficient-expression trees that are slow to compile
as one unit). Orders range from 4th to 8th.

### Relative-to-noon EQ

The knobs read **flat at noon**. The applied EQ is the circuit's response
*relative to its own noon response*:

```
E(s) = H_current(s) / H_noon(s) = [N_cur · D_noon] / [D_cur · N_noon]
```

At noon `E(s) == 1` (0 dB at every frequency); moving a knob applies the deviation
from the amp's noon voice (bass down cuts the low end, treble up boosts the highs,
etc.). No peak-gain normalization is applied — the raw deviation *is* the EQ, so the
effect is not compressed.

### Realization

`E(s)` is `2(n-1)`-order (up to 14th for the highest-order circuits). The block
bilinear-transforms it into a **zero-latency, zero-allocation direct-form IIR**
(`y[n]` contains `b[0]·x[n]` directly); delay lines are sized to 16. Coefficients
are precomputed on the message thread (`updateCircuit`), so the audio path is only
the IIR recursion (≤14 MACs/sample/channel). The realized order is recorded as
`iirOrder = n-1` (an `n`-coefficient denominator is `(n-1)`-order), and the
high-order slots `aCoeffs[n..]`/`bCoeffs[n..]` are zeroed after each transform so a
later lower-order fallback can never read a stale coefficient left by a higher-order
one (reading a stale `a[n]` injects a spurious pole and diverges the filter to NaN).

**Stability guard.** `E(s)` inherits `H_noon`'s zeros as poles, so a circuit whose
noon response has a right-half-plane zero yields an unstable ratio. The gate is
`longImpulseStable` alone: it drives a 20000-sample impulse through the realized
IIR at message-thread time and accepts it only if the response stays finite
(cutoff at 1e17) *and* decays — a stable filter's impulse tail (last 500 samples)
is well below its peak, while a slow instability is still at its peak — so it
requires `tail(500) < 0.5·peak`. If the ratio fails, the block falls back to the
raw `H_current` (the amp's voice, not flat-centered), gated by the same test; only
if that also fails does it run dry (flat passthrough). The earlier gate
(`juryStable || (polesInsideUnitCircle && impulse)`) was removed: `juryStable`
tested the reciprocal polynomial (a coefficient-orientation bug) and
`polesInsideUnitCircle`'s Durand-Kerner failed to converge on the order-4..15
denominators, so both false-rejected stable filters and silently dropped several
circuits to the dry path (dead tone knobs).

**Regression test.** `test/src/amphead_knob_tests.cpp`
(`AmpHeadToneStackTest.ActiveBandKnobsAffectOutput`) compiles the real
`AmpHeadToneStack` and the circuit translation units and asserts, for every
circuit, that each active-band knob moves the steady-state output by more than 2%
— catching any circuit that regresses to the dry passthrough.

## Presence / depth (`AmpHeadPowerTone`)

A separate, always-**post** EQ stage independent of the tone stack: a 0-10
**presence** knob (1st-order high shelf, corner and gain scaled by the position)
and a 0-10 **depth** knob (low shelf + resonant bell + a gentle low roll-off), both
flat at 0. Per-tonestack behavior comes from an **8-profile archetype table**
(`american_clean`, `vintage_tweed`, `boutique_smooth`, `brit_crunch`,
`brit_headroom`, `brit_chime`, `modern_tight`, `neutral_studio`) — each profile sets
the presence corner range / max gain and the depth center / Q / max gain, and the
28 circuits map onto these profiles by id rather than 28 hand-tuned entries.

## Strip face

The NodeView strip for a selected NAM Amp block shows, top to bottom:

- A combined **`Tonestack: <name>`** header button — clicking it opens the
  multi-column dropdown of all 29 tone stacks (a `ContextMenu` with a `columns`
  parameter; the amp list uses 2 columns).
- A **Load NAM** file button (the shared OS file picker via `LocalFiles`) and an
  **EQ Pos** pre/post toggle, in the same row as the header.
- The knob row **In / Bass / Mid / Treb / Pres / Depth / Out / Mix**.
- A 5-band **graphic-EQ slider row** (100 / 300 / 1k / 3k / 10k) with dB readouts.

## Invariants

- Zero-latency, zero-allocation audio path (the tone circuits and presence/depth are
  IIR/biquad recursions with precomputed coefficients).
- Noon is flat for the tone stack; 0 is flat for presence/depth and the graphic EQ.
- The amp-head modules are inert on non-NAM-Amp blocks; the engine sharing is
  exclusively via `isNamLikeBlock`.
