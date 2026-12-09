---
type: system
title: AmpHead Tone Stack Fidelity Pipeline
description: How the amphead block's 36 tonestack styles model real amp tone stacks — closed-form circuit polynomials with the degenerate-corner dispatcher guard, the noon-relative ratio fit with exact-only factor stripping, the three stability gates with raw fallback, RAW dry-at-noon transparency, weak-knob boost calibration, pop-safe crossfades, the per-circuit Fitted/Static voicing modes with the asymmetric pot law, and the guard tests that enforce the user-ratified voicing law.
tags: [amphead, tonestack, dsp, fitting, stability-gates, guards, nam]
verified:
  - by: openwiki/0.9.0
    at: 2026-12-09T01:07:48.161Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-fee178d153a5a005066f5b57
    resource: repo://plugin/include/effects/amphead/AmpHeadAmpCircuits.h
  - id: openwiki-source-00c6e65d7b69dba7bda52dbd
    resource: repo://plugin/include/effects/amphead/AmpHeadBiquad.h
  - id: openwiki-source-4b7299086fd19b533f664b9d
    resource: repo://plugin/include/effects/amphead/AmpHeadToneStack.h
  - id: openwiki-source-d77aa0012a71e655f23ec3c6
    resource: repo://plugin/src/effects/amphead/AmpHeadAmpCircuits.cpp
  - id: openwiki-source-38a1506844d163e02031eb52
    resource: repo://plugin/src/effects/amphead/AmpHeadStaticCircuits.h
  - id: openwiki-source-7a3c11cd64bc8d6de4397623
    resource: repo://plugin/src/effects/amphead/AmpHeadToneStack.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-49b2b4ed65b6d66ac0ec98e5
    resource: repo://test/src/amphead_degenerate_corner_tests.cpp
  - id: openwiki-source-742bed51beb8d239119f3645
    resource: repo://test/src/amphead_tone_direction_tests.cpp
  - id: openwiki-source-b1a2aa9d4ad4f507b6120a5c
    resource: repo://tools/gen_static_circuits.cpp
generated: { by: "pi", at: "2026-12-09T01:07:48.161Z" }
---

# AmpHead Tone Stack Fidelity Pipeline

## Role and ownership

`AmpHeadToneStack` is a `ChainBlock` member (plugin/include/ChainBlock.h:691) that
provides pot-driven tonal shaping for the NAM amp block. It offers 36 styles —
`kNumStyles = kNumCircuits + 1` = Generic + 35 closed-form modelled real tonestacks
(plugin/include/effects/amphead/AmpHeadToneStack.h:41-43). The bass/mid/treble pot
parameters default to noon (5.0) and the style/pre/enabled/static flags live on the
chain row (plugin/src/ProcessorChain.cpp:2056-2059). Two update paths: `updateGeneric()`
(a neutral 3-band EQ — LowShelf 100 Hz Q0.8 ±9 dB, Bell 1 kHz Q1 ±10 dB, HighShelf
3.5 kHz Q0.8 ±10 dB, per-sample lerp with a ~5 ms constant, band active at
|gain| ≥ 0.05 dB) and `updateCircuit()` (the closed-form fidelity pipeline below).

## Circuit model and noon-relative ratio fitting

Circuit responses come from closed-form component polynomials evaluated by
`computeCircuit(id, bass, mid, treb, …)` (plugin/include/effects/amphead/AmpHeadAmpCircuits.h:71;
implementation plugin/src/effects/amphead/AmpHeadAmpCircuits.cpp:93-120).
`computeCircuit` carries the **degenerate-corner guard**: it evaluates once via a
static dispatch helper and, if the numerator polynomial is all-exactly-zero, floors
every pot position below `kDegeneratePotFloor` (1e-3, AmpHeadAmpCircuits.cpp:36-40 —
a numerics choice, not a voicing choice: the anchored corner shape is
epsilon-invariant over [1e-6, 0.05]) and re-evaluates ONCE. This cures the exact
silence the log tapers produced at the all-min (0,0,0) corner in 9 dropdown
circuits (plus latent crte on its bass=0/treb=0 face); the guard fires only at the
enumerated degenerate sets, so off-corner coefficients stay byte-identical
(27b697ee; pinned by test/src/amphead_degenerate_corner_tests.cpp).
The tables were modelled from the Tone Stack Lab preset library
(slightlytechnical.rs — nodal-analysis solves of real stacks, 39 presets traced from
factory schematics) as the user's documented starting point, with deliberate
adjustments for models that did not work or needed more/less emphasis.

`updateCircuit()` expresses every pot position as a **noon-relative ratio**
(plugin/src/effects/amphead/AmpHeadToneStack.cpp:822-919):

- `E(s) = H_cur(s)/H_noon(s) = [N_cur·D_noon]/[D_cur·N_noon]` — at noon `E == 1`
  (flat, no EQ); moving a knob applies the deviation from the amp's noon voice.
- The s-domain polynomials are max-abs normalized first: the closed-form models span
  ~1e-5 to ~1e12 and would break the root-finder unnormalized.
- A 1 kHz unity anchor re-pins level movement ("knobs move tone, not volume").
  Consequence, by design: a pot's absolute level rise can be redistributed into
  apparent movement in other bands (anchor-redistribution — classified informational
  in the guard, not a defect).

## The numerical contract: exact-only factor stripping

`stripCommonSpowerS` (AmpHeadToneStack.cpp:111-149) removes shared `s^k` and `s=∞`
factors from the ratio using a **bitwise `== 0.0` exact test only** (call site and
contract comment at :866-873). This is a proven-defect-class boundary: a
relative-epsilon strip (1e-9·max) was the root cause of the measured LF-dominance of
treble pots across 34/35 circuits — with coefficient spans of ~1e16–1e28, "relatively
small" stripped terms still dominated |E(jω)| after bilinear warp (a 4.9e-12-relative
s⁴ term contributed ~7674 vs the kept s¹ term's ~6283 at 1 kHz), and the strip even
deleted a genuine HF roll-off pole (ftmb bass-min). Fixed in bf3d8991; the exact
strip preserves E(s) exactly.

Why the strips exist at all: a shared `s^k` factor (DC pole/zero pair) leaves a
near-cancelling pair at z≈+1 whose residual pole can land slightly outside the unit
circle — invisible to the impulse gate but pumped to 1.5e5× within a second under a
real signal (Dumble rock, mid=0); a shared `s=∞` factor leaves one at z=−1 and flips
Schur-Cohn by ulps (5d8/dmbr raw fallback) (AmpHeadToneStack.cpp:69-109).

## Stability gates and raw fallback

Every ratio IIR — main and deviation paths — must pass three gates
(AmpHeadToneStack.cpp:163-290, applied at :904-910 and :422-424):

1. `longImpulseStable` — the definitive test: a 20000-sample impulse that detects
   divergence and bounds the peak. Algebraic pre-tests must NOT veto it (the JUCE
   `juryStable` input-reversal false-negatives on bilinearToIir's descending powers).
2. `schurCohnStableZ` — algebraic pole check, corroborating only.
3. `sustainedStable` — a 1 kHz sine run (N=16384): reject if the tail exceeds
   1.03·|H(1 kHz)|. The impulse gate is residue-weighted and blind to slow
   divergence; the sustained vote catches it (dmbr at (1,1,1): impulse tail 0.0149
   passes, but sustained grows +6.7% by 8k samples to 4.2e9× by 490k). Added in
   bf3d8991 after the exact strip exposed two slow-divergence positions the impulse
   gate missed; grid-wide it routes 573 fast-divergence positions (already caught by
   the impulse gate) plus exactly the 2 slow ones to fallback.

A rejected ratio routes that knob position to the **raw fallback** (stable per
Routh-Hurwitz construction). Four circuits — 5e3b, 5e3n, eser, dmbj — diverge at
EVERY position and are permanently raw.

## The noon rule and RAW dry-at-noon

User-ratified hard spec: **at noon the tonestack controls are flat and must not
affect the NAM model at all**; only positions beyond/under noon may affect the
response. The four permanently-raw circuits violated this audibly (anchored H_noon
≠ identity: measured noon coloration 1.088/1.091/1.149/2.525 worst-|y−x|).

Fix (44cca5b3, user-delegated decision ① of the 8-item tonestack list): in the raw
branch of `updateCircuit()`, when all three pots quantize into the noon bin using
the SAME `kWeakKnobGateQuant` binning the weak-knob gate uses (no second noon
definition), `iirOrder = 0` → `process()` passes the buffer through untouched →
output == input **bit-exactly** (AmpHeadToneStack.cpp:920-950). Measured after:
0.0 for all four circuits; worst clean stack unchanged (2.05e-5, neve). Engage/
disengage is pop-safe: circuit styles ALWAYS crossfade (see below), so leaving the
dry state crossfades passthrough → new filter (:631-646). Non-noon raw-fallback
behavior is unchanged.

## Weak-knob boost and the deviation filter

The weak-knob deviation filter is `D_k = E_k − 1 = (b_Ek − a_Ek)/a_Ek`, computed in
the Z-DOMAIN from E_k's IIR coefficients so it shares E_k's denominator — stable
exactly where E_k is stable (AmpHeadToneStack.cpp:375-464, `computeDeviationIir`;
same gate trio at :422-424).

`kWeakKnobBoosts` (:353-359) scales a band's deviation by `K = target /
measured-max-move` (targets ~2.5 dB treble / ~4 dB mid — "comparable to healthy
pots"). History matters: the table was calibrated against the squashed
(pre-strip-fix) responses; once the fidelity restoration made the true moves
1.92–23 dB, 18 of 19 entries over-amplified 2–7× past target (dc30 composite
reached +20.6 dB @ 12 kHz vs ~2.5 dB intent) and their stale gains multiplied the
deviation filter's zero-state charging transient into pop bursts of 1.64–2.32×.
Recalibration in bf3d8991 reduced the table to ONE entry — `{"dc30", 2, 2.5/1.92}` —
with bursts back to main-filter-only (0.85–1.18×, under the 1.5× cap).

Stability verdicts are cached per `kWeakKnobBoosts` row and re-made only when the
band's quantized position changes (`kWeakKnobGateQuant = 64`,
AmpHeadToneStack.h:178-188) — the gates (20000-sample impulse + O(n²) Schur-Cohn
deflation) would otherwise run on every knob tick (3b102a76).

## Pop safety

A raw coefficient swap under a loaded DF-II line pumps the slow pole into an audible
burst (measured ~10× broadband / ~2× at 1 kHz on the worst circuits). Therefore:

- Circuit-style parameter changes ALWAYS crossfade old→new over ~20 ms with a
  smoothstep, capturing the old filter + its live delay-line state
  (`startCircuitCrossfade`, AmpHeadToneStack.cpp:563-596) — including transitions
  out of the dry RAW-at-noon state. The whole system (main + deviations) crossfades
  as a unit.
- `prepare()`/`restore()` call `updateCircuit()` directly and `resetState()`
  afterwards (instant, no crossfade).
- The Generic stack lerps coefficients per-sample (~5 ms, sample-rate independent)
  via the shared `amphead::lerpCoefs` helper with an exact-snap threshold
  (plugin/include/effects/amphead/AmpHeadBiquad.h:113-131; ff03c6df).
- `test/src/amphead_knob_pop_tests.cpp` caps worst bursts at 1.5× (the aria
  +26 dB anchor-charging transient went 5.33× → 1.32× with the smoothstep shape,
  bf3d8991 — no cap retune).

## Static voicing mode (Fitted / Static)

Every circuit style offers two voicing modes, selected per block
(`ampToneStackStatic`, wired exactly like `ampToneStackPre`: ChainBlock
member, preset property, `setBlockParam` handling; ValueTree property
`"static"`, **absent = Fitted** so every existing preset keeps its
behaviour):

- **Fitted** (default) — the exact pipeline above, unchanged.
- **Static** — a circuit-informed SIMPLIFIED generalized voicing: THREE
  characteristic RBJ bands per circuit (low/mid/high; shelf or bell, each
  with its own centre freq, Q and per-side gains) derived ONCE from that
  circuit's closed-form model, driven by the existing bass/mid/treble knobs
  with an **asymmetric piecewise pot law**: below noon the band gain
  interpolates 0 → `downGainDb`, above noon 0 → `upGainDb` (both through 0
  at v = 5, so noon transparency stays exact **by construction**). The
  per-side gains exist because the anchored pot movements are ASYMMETRIC —
  the 1 kHz anchor redistributes level (e.g. fpjr treble −24.8/+1.5 dB) —
  and the old symmetric ±G law was minimax-limited against them. Realized
  as unconditionally-stable biquads reusing the `amphead::lerpCoefs`
  smoothing (5 ms) plus a 20 ms smoothstep mode crossfade that runs both
  engines in parallel — worst burst on a Fitted↔Static switch measured
  1.00× (the entering engine's zero-state transient stays fully masked).

The band table lives in plugin/src/effects/amphead/AmpHeadStaticCircuits.h,
generated by `tools/gen_static_circuits.cpp` (standalone; links the circuit
TUs without JUCE): per pot, a least-squares grid fit of a shelf/bell
candidate against BOTH pot extremes' anchored deviation curves with
SEPARATE per-side gains (the v=0 curve fits `downGainDb`, the v=10 curve
`upGainDb` — the side errors separate because a soloed pot's band is the
only active band), searched inside the pot's characteristic region with a
±30 dB per-side span (the exact pipeline's anchored movements run past
−28 dB, brwn treble-0). A bounded **corner-stack safety valve** then guards
the joint corners: independent per-pot fits can stack overlapping bands
into a corner beyond anything the exact pipeline realizes (aria all-max ran
+30 and +28.8 dB low shelves both engaged at 40 Hz — +58 dB static vs the
circuit's +4 dB); when a corner stack overshoots 25 dB, the extreme-side
gains scale until the stack lands at fitted ± cap (fires on aria only).
`test/src/amphead_static_table_tests.cpp` guards table integrity (row order
== dropdown order, inactive pots carry identity bands, every active pot got
a band, bands inside the runtime RBJ envelope with a ±30 dB gain cap).

Static is an **approximation by design** — interaction-heavy stacks (FMV
mid-scoop etc.) are approximated with the three knobs, NOT exactly
reproduced; chasing fidelity with more bands was explicitly out of scope.
The asymmetric law cut the flagged circuits (>6 dB offline character-probe
error) from **16 to 2**: fpjr 13.3→1.0, brwn 17.1→4.5, eser 13.4→4.0,
5e3b/5e3n 15.3→2.7, 5e2 14.5→3.1, 5f2a 12.2→3.9, 5d8 12.5→3.1, dmbj
11.4→3.4, mig100h 11.4→1.3, hwtt 9.2→2.0, bone 10.5→3.8, mig60 6.7→1.1,
ftb 6.4→1.9. The two remainders are fundamental 3-band limits, reported
not forced: **bnch 10.0 dB** (the Fitted model carries a narrow −15 dB trap
at 449 Hz at mid-0 — no smooth shelf/bell tracks it) and **aria 11.6 dB**
(interaction-heavy: solo lifts of +26/+29 dB cancel to ~+4 dB in the joint
all-max corner, which no per-pot 3-band assignment can reproduce; the
corner trim lands its worst corner at the 25 dB cap). Runtime
Static-vs-Fitted deviation (sample circuits, corners included): ftmb 12.5,
eser 20.0, aria 25.0, dmbj 19.7 dB — all under the 35 dB wiring-regression
cap. Direction signs 160/160.

Generic ignores the mode (it is already the neutral generalized engine); the
UI toggle (a CycleToggle "Voicing: Fitted/Static" next to the circuit style
picker in the node view) is hidden there. Guards alongside the Fitted
contract (`test/src/amphead_static_voicing_tests.cpp`): bit-exact noon
transparency on all 35 circuits, band dominance on the reduced bands (each
end checked against ITS side's gain sign; the band centre dominates the far
edge), ValueTree round-trip + migration; pop-freeness in
`amphead_knob_pop_tests.cpp` (`StaticModeSwitchNoPop` worst 1.00×;
`StaticKnobJumpNoPop` covers noon→extreme AND the **noon-crossing** 0→10
jump — the asymmetric law's new failure mode, worst 1.43× under the 1.5×
cap); persistence in `amp_persist_tests.cpp`.

**The (0,0,0) corner — found during this work, fixed in the dispatcher
(27b697ee):** pre-fix, 9 dropdown circuits' closed-form numerator collapsed
to all-zero at the all-min corner (the log tapers zero the wiper-to-rail
pot sections every numerator monomial carries), so the Fitted pipeline
output exact silence there — the existing guards sweep knobs individually
and never reached the corner. The generated dispatcher now floors every pot
position below `kDegeneratePotFloor` (1e-3) and re-evaluates once when the
numerator is all-exactly-zero; the companion guard suite
(`amphead_degenerate_corner_tests.cpp`) pins the closed-form census, the
non-silence at the corner, and golden byte-identity off-corner. The Static
fidelity report keeps its non-finite skip as a safety net; it no longer
fires.

## Guard test and the voicing law

`test/src/amphead_tone_direction_tests.cpp` (bd670436) is the enforcement point for
the user-ratified product specs. The law: **right of noon the high frequencies
dominate; left of noon the reverse** — per pot, the characteristic band dominates,
the signed direction flips at BOTH extremes (not mirrored magnitudes; real tapers
are asymmetric), secondary character is preserved (a treble pot that also lifts mids
or trims lows is correct — Vox-type circuits included), and no pot is dead at an
extreme (minimum effect ≥ 0.5 dB).

Hard assertions across all 36 stacks × active pots (knobs 0/10, probes 40/250/1k/4k/
12 kHz):

- `tiltHL = move(12 kHz) − move(40 Hz)` ≥ +1.0 dB at knob 10 and ≤ −1.0 dB at knob 0
  for treble; bass mirrored (0.25 dB flip deadband). Tightest passes: dc30
  −1.50/+1.83, brwn/mig60 bass −1.77/−1.75.
- Bass absolute dominance ≥ +1.0 dB at both extremes.
- `NoonIsTransparent` (:225): clean stacks hard-assert max|y−x| < 1e-3 over 8192
  noise samples; the remaining bounded tiers (5d8/dmbr ≤ 0.1 near-cancellation;
  brwn/hwtt/bone/bnch ≤ 1e-3 inaudible) print classified
  `NOON-TRANSPARENCY-EXCEPTION` lines EVERY run plus
  `NOON-TRANSPARENCY-FIXED-CANDIDATE` hints when a cap is now over-tight (:257-267)
  — violations are never silent.
- `AbsoluteDominanceClassificationReport` (:416) is informational: treble/mid
  absolute dominance cannot be hard-asserted while a single 1 kHz unity anchor
  exists (26/34 treble pots would fail for normalization reasons alone).
- Discrimination proven twice: reverting the strip fix fails the guard across 15+
  circuits and all four rule types; disabling the dry-at-noon bypass fails the
  tightened noon assertion at exactly the pre-fix values.

Source-character findings documented in-test (validated against Tone Stack Lab
ground truth, node-for-node): the tilt pot's INVERTED law (knob 10 = dark;
`tilt-active-classic`, ~2e-5 dB match), bnch.mid's effectively-off bottom (raw
network moves 0.13 dB; engages 7.5→10), plus bone.mid seesaw, hwtt.mid rheostat
level, dmbj.mid RAW cut-depth, svt.treb 4k presence peak, eser.bass RAW at knob 0.

## Known limits and pending follow-ups

- Static ratio deviations are a **linear EQ over the finished NAM capture**: they
  reproduce the tonestack's filter character, not the in-loop gain-stage/clipping
  interaction. No ratio-based approach can; that is the practicality boundary of the
  design.
- Classification state post-bf3d8991: fitting artifacts = **zero remaining**;
  26 (module) / 28 (sweep) margins are anchor-redistribution (by design); the rest
  are documented source character.
- **SOS (biquad-cascade) realization** is the deferred architectural follow-up: the
  direct-form high-order DF-II from ~1e28-span polynomials is the shared root of the
  raw-fallback class and the near-cancellation noon pumping (5d8/dmbr at −22 dB).
  An SOS cascade would let those circuits realize their ratio path; the sustained
  gate is a conditioning guard, not a cure.
- The anchor itself (pivot-aware reworking vs keep-1 kHz) remains an open product
  question; keeping 1 kHz + the tilt-as-voicing-law is the current decision.
