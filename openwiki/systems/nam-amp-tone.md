---
type: Reference
title: NAM Amp tone stack
description: How the NAM Amp block's selectable tone stack realizes per-circuit EQ — the relative-to-noon ratio, the 1 kHz unity anchor, the common-s-factor strip, the dual stability gate, the true-exponential knob tapers, the knob-pop crossfade, the weak-knob deviation boost, and the post tone-stack 5-band graphic EQ with its on/off bypass and LC/HC cut knobs.
tags: [amp-head, tone-stack, iir, eq, stability, dsp]
verified:
  - by: openwiki/0.9.0
    at: 2026-11-24T17:11:29.908Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-fee178d153a5a005066f5b57
    resource: repo://plugin/include/effects/amphead/AmpHeadAmpCircuits.h
  - id: openwiki-source-e1cc8a969c1b2c818030cc94
    resource: repo://plugin/include/effects/amphead/AmpHeadGraphicEq.h
  - id: openwiki-source-e0b85baeac97146b87b648dc
    resource: repo://plugin/include/effects/amphead/AmpHeadPowerTone.h
  - id: openwiki-source-d77aa0012a71e655f23ec3c6
    resource: repo://plugin/src/effects/amphead/AmpHeadAmpCircuits.cpp
  - id: openwiki-source-54ef421882f65ac8457e4d01
    resource: repo://plugin/src/effects/amphead/AmpHeadAmpCircuitsAmps.cpp
  - id: openwiki-source-c71178784d527c64aee588e5
    resource: repo://plugin/src/effects/amphead/AmpHeadAmpCircuitsOther.cpp
  - id: openwiki-source-acae5a0bb2e611527607ea2b
    resource: repo://plugin/src/effects/amphead/AmpHeadCircuitMasks.h
  - id: openwiki-source-5212c579fc63e955b265fd2b
    resource: repo://plugin/src/effects/amphead/AmpHeadGraphicEq.cpp
  - id: openwiki-source-5948a9eee91b376c2007a1e7
    resource: repo://plugin/src/effects/amphead/AmpHeadPowerTone.cpp
  - id: openwiki-source-7a3c11cd64bc8d6de4397623
    resource: repo://plugin/src/effects/amphead/AmpHeadToneStack.cpp
  - id: openwiki-source-188eb58cae406426dba902dc
    resource: repo://plugin/src/Processor.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-9392e8198103d40dbab021a0
    resource: repo://test/src/amphead_knob_pop_tests.cpp
  - id: openwiki-source-08c31db2ec4b79a7448fda9b
    resource: repo://test/src/amphead_knob_tests.cpp
  - id: openwiki-source-39eccaff3763d01906c97bca
    resource: repo://tools/gen_amp_circuits.py
generated: { by: "pi", at: "2026-11-24T17:11:29.908Z" }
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
2. **`AmpHeadToneStack`** — the selectable tone stack (below); runs pre- or
   post-model depending on its `isPre()` flag.
3. **`AmpHeadGraphicEq`** — a 5-band graphic EQ (100 / 300 / 1k / 3k / 10k) plus
   low/high cut filters and an on/off bypass (below).
4. **`AmpHeadPowerTone`** — the presence/depth stage (below).
5. **`AmpHeadEnhancer`** — a dry/wet + thickness/body/brilliance post stage.

`AmpHeadBiquad` is the shared RBJ Audio-EQ-Cookbook biquad (TDF2, zero-allocation,
per-channel `z1[2]/z2[2]` state) used by the tone stack's Generic path and the
presence/depth stage.

## The tone stack (`AmpHeadToneStack`)

The tone stack is selectable from a dropdown of **36 entries**: a **Generic**
3-band EQ at index 0 (the default — the plain tone control a regular NAM block
loads: low shelf / bell / high shelf via `amphead::Biquad`, flat at knob 5, full
boost at 10), followed by **35 real amp-head tone circuits** (Fender-family,
Marshall, Vox, Hiwatt, Dumble, Sovtek, ...). The 35 are ordered by **family** in
the dropdown: Fender (Blackface → Modern → Blond → Brownface → Tweed) → D Style
→ Marshall → Bogner → RUS → Vox-style (VX Chime + Peerless 30) → Hiwatt → Orange
(Tangy 15) → Hi-gain → Bass → Other. Circuit ids are short and **brand-free**
(e.g. `5f6a`, `b45`, `p50`, `vox`, `dmbj`); the display names in the dropdown are
likewise generic, with one deliberate exception — the `mars` circuit reads
**Brit 800**.

### The circuits

Each circuit is a linear time-invariant transfer function `H(s) = N(s)/D(s)`
whose coefficients depend on the three pot positions (bass / mid / treble). The
three band knobs map 1:1 to those pots (knob 0..10 → pot 0..1). The topologies are
pure arithmetic (no `Math.*`, no `**`), so they port to C++ directly; the 35
`computeXxx(bass, mid, treb)` functions live in `AmpHeadAmpCircuits{,Fender,Amps,
Other}.cpp` (split across translation units because a few — the 1073-style and the
Dumble ones — have very deep coefficient-expression trees that are slow to compile
as one unit). Orders range from **3rd** (Peavey 5150) to 8th.

**The 35-circuit family.** Most circuits are **FMV** (Fender Middle-Vintage
3-band) or **FTB** (Fender 2-pot, fixed mid) constant variants — the same netlist
with different R/C values, which is how real amp tone stacks differ from one
another. The ten most recent additions, from verified netlists, are:

| id   | name            | amp               | topology                    |
|------|-----------------|-------------------|-----------------------------|
| b45  | Brit 45         | JTM45             | FMV                         |
| bpex | Brit Plexi      | 1959 Super Lead   | FMV                         |
| slo  | Super Hi-Gain   | SLO-100           | FMV                         |
| bgn  | Bogged OD       | Bogner Ecstasy    | FMV                         |
| ad15 | Tangy 15        | Orange AD15       | FMV                         |
| prn  | BF PRN          | Princeton AA1164  | FTB (fixed 6.8k mid)        |
| dc30 | Peerless 30     | Matchless DC30    | FTB (fixed 18k mid)         |
| p50  | Pea50 Hi-Gain   | Peavey 5150       | FMV + 47k mid shunt         |
| rect | Rec Hi-Gain     | Mesa Dual Rect Red| FMV + presence shunt        |
| svt  | Amped Bass      | Ampeg SVT '72     | Baxandall 2-pot             |

The `prn`, `dc30`, and `svt` circuits have **no mid pot** (2-pot), so their
`activeBands` mask is **5** (bass + treble) and the mid knob is greyed out in the
UI; the rest are 3-band (mask **7**). The `p50`, `rect`, and `svt` topologies are
**exact closed forms** of their distinct netlists (the 5150 mid shunt, the Mesa
post-stack presence shunt, and the Ampeg Baxandall), derived symbolically and
verified to 0.000 dB against a numeric MNA solve; the other seven are constant
swaps of the verified FMV/FTB bodies.

**Knob tapers.** The pot-position tapers are **true-exponential audio tapers**:
`taperLog(p, x) = (b^x − 1)/(b − 1)` with `b = ((1−p)/p)²`, and
`taperRevLog(p, x) = 1 − taperLog(p, 1−x)`; `taperLinear(x) = x`. This replaced the
earlier dead-zone piecewise-linear approximation, so a 10A (log) knob at the
physical centre (x = 0.5) now sits at ~10 % of the pot range, as a real audio
taper does, rather than the old approximation's position.

### Relative-to-noon EQ

The knobs read **flat at noon**. The applied EQ is the circuit's response
*relative to its own noon response*:

```
E(s) = H_current(s) / H_noon(s) = [N_cur · D_noon] / [D_cur · N_noon]
```

At noon `E(s) == 1` (0 dB at every frequency); moving a knob applies the deviation
from the amp's noon voice (bass down cuts the low end, treble up boosts the highs,
etc.).

**1 kHz unity anchor.** The pot positions carry a large *absolute* level swing on
top of their tone shape (a pot's voltage-divider gain moves with its position),
and in the relative ratio that leak shows up as the 1 kHz — therefore overall —
level moving with the knob: turning bass down cut the lows *and* boosted
everything else (louder), and up did the opposite; treble had the same disease.
`unityAnchorScale` (line 231) multiplies `b[]` by `1/|H(1 kHz)|` so every knob
position is pinned to unity at 1 kHz — knobs move tone, not overall level. At noon
`E == 1` so `|H(1 kHz)| == 1` and the anchor is a no-op (noon stays exactly flat,
measured to ~1e-9 across the band). The scale is numerator-only, so it cannot move
a pole (the stability-gate result computed before the scale stays valid), and it
removes only the level term — the analyzed curve relative to the 1 kHz anchor is
untouched.

### Realization

`E(s)` is `2(n-1)`-order (up to 14th for the highest-order circuits). Before the
bilinear transform, `stripCommonSpowerS` removes **exact common factors of s**
from the ratio (and, on the fallback path, the raw) polynomials: a shared `s^k`
(a DC pole/zero pair) maps to a near-cancelling pair at `z~+1` whose residual
pole can land just *outside* the unit circle — invisible to `longImpulseStable`
(residue ~1e-6) but pumped to 1.5e5x within a second under a real signal (Dumble
rock, mid=0); a shared `s=∞` factor (both top coefficients zero) maps to a pole
*on* the unit circle at `z=-1` that flips Schur-Cohn by a few ulps between
adjacent knob positions (5d8/dmbr raw fallback). The strips are exact (`E(s)` is
unchanged) and trim only the **common** case — a lone trailing zero in the
denominator is a genuine marginal pole and is kept.

The block bilinear-transforms the result into a **zero-latency, zero-allocation
direct-form IIR** (`y[n]` contains `b[0]·x[n]` directly); delay lines are sized to
16. Coefficients are precomputed on the message thread (`updateCircuit`), so the
audio path is only the IIR recursion (≤14 MACs/sample/channel). The realized order
is recorded as `iirOrder = n-1` (an `n`-coefficient denominator is `(n-1)`-order),
and the high-order slots `aCoeffs[n..]`/`bCoeffs[n..]` are zeroed after each
transform so a later lower-order fallback can never read a stale coefficient left
by a higher-order one (reading a stale `a[n]` injects a spurious pole and diverges
the filter to NaN).

**Stability guard.** `E(s)` inherits `H_noon`'s zeros as poles, so a circuit whose
noon response has a right-half-plane zero yields an unstable ratio. The gate is
`longImpulseStable` **and** `schurCohnStableZ`:
- `longImpulseStable` drives a 20000-sample impulse through the realized IIR at
  message-thread time and accepts it only if the response stays finite (cutoff at
  1e17) *and* decays — a stable filter's impulse tail (last 500 samples) is well
  below its peak, a slow instability is still at its peak — requiring
  `tail(500) < 0.5·peak`. It is residue-weighted, so it is **blind** to a
  near-cancelling pole/zero pair whose pole sits just outside the unit circle
  (the `z~+1` residual integrator, `|p|~1.00003`: the impulse stays ~1e-6 while a
  real signal grows per sample).
- `schurCohnStableZ` is an algebraic all-roots-inside-unit-circle test (no
  root-finding) that sees the pole location directly; it catches exactly the case
  the impulse test misses.

Both gates run on the ratio path; a failed vote routes to the raw `H_current`
(the amp's voice, not flat-centered), which is gated by the same two tests; only
if that also fails does the block run dry (flat passthrough). The earlier gate
(`juryStable || (polesInsideUnitCircle && impulse)`) was removed: `juryStable`
tested the reciprocal polynomial (a coefficient-orientation bug) and
`polesInsideUnitCircle`'s Durand-Kerner failed to converge on the order-4..15
denominators, so both false-rejected stable filters and silently dropped several
circuits to the dry path (dead tone knobs).

### Knob-pop control

A knob move changes the IIR coefficients. Swapping them in place under a loaded
direct-form-II delay line bursts the slow poles (a ~10× broadband click, worst on
the 15th-order stacks). The fix is two-fold, both on the message thread:

- **Circuit stacks** (the 35 real circuits): `startCircuitCrossfade()` captures the
  old coefficient set + delay-line state, switches to the new coefficients with a
  zeroed line, and blends old→new over **~20 ms** in `process()`. A crossfade (not
  a coefficient lerp) is used because an intermediate 15th-order IIR coefficient
  set can itself be unstable and diverge; blending two *realized* filters is safe.
- **Generic path** (the index-0 3-band biquad EQ): the biquad coefficients are
  smoothed **per sample** toward their target with a 5 ms time constant
  (`coefLerp = 1 − e^{−1/(0.005·sr)}`), safe for 2nd-order.

`test/src/amphead_knob_pop_tests.cpp` (`AmpHeadToneStackTest.KnobSweepNoPop`)
asserts a 5 ms burst after a 5→0 / 5→10 knob jump stays under 1.5× the steady
level (pre-fix it was ~10×).

### Weak-knob deviation boost

A few circuits' real netlists make a band knob barely move the response (e.g.
dmbj treble 0.08 dB, 5e3b/5e3n treble 0.29 dB, dc30 treble 0.06 dB). Pot-position
extrapolation was rejected (unstable at the needed gain, and asymmetric), so the
boost is a **per-knob deviation amplification**: the total response is
`E(x) + Σ_k (K_k − 1)·D_k(x)`, where `E` is the main relative-to-noon ratio (which
already includes the weak knob at 1×) and `D_k` is that knob's individual
deviation-from-noon IIR. The weak knob's contribution is thus scaled 1×→K× while
the healthy knobs' contributions (in `E`) are untouched; `K = targetDb /
measuredMaxMove` (treble target 2.5 dB, mid 4.0 dB). `kWeakKnobBoosts[]`
(line 257) lists the affected (circuit, band, K) triples;
`computeDeviationIir` (line 292) builds each `D_k` in the **z-domain**
(`b[i] = bE[i] − aE[i]`, `a = aE` — sharing `E_k`'s denominator, so it is stable
exactly where `E_k` is) and cascades a **narrow 1 kHz notch** into it so
`D_k(1 kHz) = 0` exactly (a magnitude-only anchor leaves a phase residual, `e^{jφ}
− 1 ≈ jφ`, that the `(K−1)` gain would otherwise amplify past the 5 % 1-kHz test
threshold). `setupWeakKnobDeviations` (line 561) is called from `update()`.

**Regression tests.** `test/src/amphead_knob_tests.cpp` compiles the real
`AmpHeadToneStack` and the circuit translation units and has two guards:
- `AmpHeadToneStackTest.ActiveBandKnobsAffectOutput` — for every circuit it
  resets the other bands to noon, then asserts each active-band knob moves the
  steady-state output by more than **0.1%** (a dead filter is *exactly* 0%).
  Catches any circuit that regresses to the dry passthrough.
- `AmpHeadToneStackTest.OneKLevelConstantAcrossKnobs` — asserts the 1 kHz level
  stays within **5%** of the noon reference for every active band at 0/10 across
  all circuits. Guards the unity anchor (and the deviation-boost notch) against
  level-coupling regressions.

`test/src/amphead_tone_report.cpp` (`AmpHeadToneReport.FullSweepPerFrequency`)
sweeps every stack × band across the full knob range and measures steady-state
gain at 40/250/1000/4000/12000 Hz, hard-failing on a dead active band and flagging
weak ones (<0.5 dB).

## Graphic EQ, on/off bypass, and LC/HC cuts (`AmpHeadGraphicEq`)

The 5-band graphic EQ (100 / 300 / 1k / 3k / 10k, each a 0-10 → ±10 dB RBJ Bell)
sits post tone-stack. Two controls extend it:

- **On/off bypass.** An `ampGraphicEqOn` param (default on, plumbed through
  `ProcessorChain` + `ChainState` like `ampToneStackEnabled`) gates the whole
  stage: `AmpHeadGraphicEq::isEnabled()`/`setEnabled()`, and `isActive()` is
  `enabled && anyActive`, so `Processor.cpp`'s existing `if (isActive())` gate
  bypasses the EQ with no extra wiring. When off, the UI greys the 5 sliders +
  the "Graphic EQ" label + the power toggle.
- **Low cut / high cut.** Two 2nd-order Butterworth (Q = 0.707) filters
  (`RbjType::LowCut` / `RbjType::HighCut`) at the extremes. The UI knobs use a
  **log taper** over the remaining travel with a **2 % off-deadzone** at each
  end: LC is 20 Hz (Off) → 300 Hz (Off at the 0–2 % bottom), HC is 2 kHz →
  20 kHz (Off at the 98–100 % top), clockwise = brighter. `setLowCutoffHz` /
  `setHighCutoffHz` (0 = off) compute the target biquad; because the filters are
  applied every sample, the coefficients are **smoothed per sample** toward the
  target with a 5 ms time constant (`cutLerp`) so engage/bypass at the extremes is
  click-free (a passthrough when off is a no-op, so the smoothing is inaudible).
  `anyActive` counts the cuts when their cutoff is > 0 Hz.

## Presence / depth (`AmpHeadPowerTone`)

A separate, always-**post** EQ stage independent of the tone stack: a 0-10
**presence** knob (1st-order high shelf, corner and gain scaled by the position)
and a 0-10 **depth** knob (low shelf + resonant bell + a gentle low roll-off), both
flat at 0. Per-tonestack behavior comes from an **8-profile archetype table**
(`american_clean`, `vintage_tweed`, `boutique_smooth`, `brit_crunch`,
`brit_headroom`, `brit_chime`, `modern_tight`, `neutral_studio`) — each profile sets
the presence corner range / max gain and the depth center / Q / max gain, and the
35 circuits map onto these profiles by id rather than 35 hand-tuned entries.

## Strip face

The NodeView strip for a selected NAM Amp block shows, top to bottom:

- A combined **`Tonestack: <name>`** header button — clicking it opens the
  multi-column dropdown of all 36 tone stacks (a `ContextMenu` with a `columns`
  parameter; the amp list uses **3 columns** — `NodeView::openTypeMenu` passes
  `showStripMenu(..., 3, 156)` — filled column-major for the 36-entry list).
- A **Load NAM** file button (the shared OS file picker via `LocalFiles`) and an
  **EQ Pos** pre/post toggle, in the same row as the header.
- A **2-row-of-5** knob layout: top row **Gain / Mix / Out / LC / HC**, bottom row
  **Depth / Bass / Mid / Treb / Pres** (the `In` knob is relabelled `Gain`; LC/HC
  are the new cut knobs). The 5th knob (LC/HC) fills the white space ahead of the
  graphic EQ, and the NAM Amp keeps the full 44 px knob face (the `>8`-knobs
  auto-shrink to 32 px skips this strip).
- A 5-band **graphic-EQ slider column** (100 / 300 / 1k / 3k / 10k) with dB
  readouts, a centred **`Graphic EQ`** label + **power on/off** toggle above it,
  and an **Alt+click** on any slider that resets that band to 0 dB.

## Invariants

- Zero-latency, zero-allocation audio path (the tone circuits and presence/depth are
  IIR/biquad recursions with precomputed coefficients; knob changes are
  crossfaded/smoothed, never swapped in place under a loaded delay line).
- Noon is flat for the tone stack; 0 is flat for presence/depth and the graphic EQ;
  the cut filters are passthrough (bypassed) in their off-deadzones.
- The amp-head modules are inert on non-NAM-Amp blocks; the engine sharing is
  exclusively via `isNamLikeBlock`.
