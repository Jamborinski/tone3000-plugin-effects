---
type: "Reference"
title: "Rack Reverb — 21-mode algorithmic reverb engine"
description: "The EffectKind::RackReverb system: wrapper level law (kModeInputScale/kModeGain/postGainBound), the global Early knob law, the vendored wet-reverb core (comb/tank/early stages, per-channel stereo field), freeze latch, sample-rate paths, CPU guards, the 2026-12-16 bit-identity CPU-optimization series (steady-state caches, pass fusion, RNG hoist, FDN dedup/interleave), and the wetness-restoration invariants for modes 0/2/4/16."
tags: [reverb, dsp, rackreverb, stereo-field, level-law, early-knob-law, guards, cpu-optimization, bit-identity]
verified:
  - by: openwiki/0.9.0
    at: 2026-12-16T16:25:55.214Z
sources:
  - id: openwiki-source-467ec9851958d7f76fab3f7e
    resource: repo://plugin/CMakeLists.txt
  - id: openwiki-source-9ea5485af88b8a22e30ffee3
    resource: repo://plugin/include/effects/rackreverb/RackReverb.h
  - id: openwiki-source-34c91b087b21dcfdd536ddf0
    resource: repo://plugin/include/effects/rackreverb/reverbbuffer.h
  - id: openwiki-source-5186bd24a441e7b192a3ced3
    resource: repo://plugin/src/effects/rackreverb/RackReverb.cpp
  - id: openwiki-source-3fd56d4ac6cdcd53aebd94bb
    resource: repo://plugin/src/effects/rackreverb/reverbbuffer.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-e978ad510517ea8df9f682c9
    resource: repo://test/src/rack_reverb_tests.cpp
  - id: openwiki-source-eb6e55b68712208f16dad484
    resource: repo://test/src/reverb_ceiling_p0_tests.cpp
  - id: openwiki-source-d4bd04f9a0c0694509e3ef11
    resource: repo://THIRD-PARTY-NOTICES.md
generated: { by: "pi", at: "2026-12-16T16:25:55.214Z" }
---

# Rack Reverb

`EffectKind::RackReverb` — the 21-mode algorithmic rack reverb built on
the vendored wet-reverb core. Wrapper:
`plugin/src/effects/rackreverb/RackReverb.cpp`; engine core:
`reverbbuffer.cpp` (namespace `wetverbbuf`,
`plugin/include/effects/rackreverb/reverbbuffer.h`).

## Core & attribution

**21 modes** run on a **24 kHz / 12-bit vendored wet-reverb core**
(`reverbbuffer`, extended in-tree). The core's origin attribution ships
in `THIRD-PARTY-NOTICES.md` (kept MIT block, verbatim: Ronald Klarenbeek).
The "Yonie" string may appear in the codebase **ONLY** as that MIT
attribution name — everywhere else it was genericized (the buffer's
namespace is `wetverbbuf`). The 140-plate family de-branding pass
dropped the vendor name from RackReverb.cpp prose comments while keeping
the measurement provenance — re-verified 2026-12-16: `EMT140` survives
only inside `research/ir-refs/` provenance path references
(RackReverb.cpp:129, :268).

## Signal path & level law (wrapper)

- Per mode, the wrapper **pre-scales the input** (`kModeInputScale`,
  RackReverb.cpp:482) before the engine and **post-scales the wet
  output** (`kModeGain`, RackReverb.cpp:444); the product matches the
  pre-audit calibration drive point so the engine sees the level it was
  calibrated at (calibration comment block, RackReverb.cpp:397-436).
- `postGainBound(x, knee, span)` (RackReverb.cpp:577) is the wrapper-level
  soft ceiling on whatever still gets out; per the fix-wave follow-up it
  uses **generous per-mode ceilings** (`clamp(2×natural@0dBFS, 1.5, 10)`,
  knee at 0.8× ceiling) so the bound only acts on pathological material,
  not on calibrated renders.
- Mode switching is smoothed by the **75 ms mode-gain glide**
  (`kModeGainGlideSeconds = 0.075`, RackReverb.cpp:594), applied to
  the same scale factors that enter `process()`.
- Preset re-seeds are clamped into the UI knob domain `[0,1]` before use
  (audit B3), and state restore is non-latching (a restored save must not
  re-fire the Vint/drive latches).

## Stereo field, decorrelation & wetness

- **Per-channel late field (C1):** comb banks are fed per channel with a
  near-Nyquist safety average (`combInL/R = 0.5*(x[n]+x[n-1])`), so a
  hard-panned input reaches both banks and the wet image no longer
  mono-collapses.
- **Gated mono re-injection (fix S1):** feeding the per-channel banks raw
  turned uncorrelated stereo into two independent echo machines
  (audible ping-pong at higher width). A mono re-injection gated by
  one-pole |input| envelopes restores correlated mono behavior at the
  center (hybrid comb-mixture / tank-deviation feeds; reverbbuffer.cpp
  `processStereo` late-field section, gate envelopes on the one-pole
  |input| followers).
- **Wetness restoration (2026-12-10, modes 0 + 16 only):**
  - **Room (0):** the trusted level anchor is restored — net gain
    `kModeGain[0] = 1.185482` with `kModeInputScale[0] = 1.0`. The
    s-group net (8.36) ran the uncorrelated peak at 7.34 FS at the user
    level and the standalone device hard-clipped it; the restore drops it
    to ~1.25 FS (clip eliminated at every master level) at the cost of
    Room sitting ~17 dB below hot modes (glide-smoothed; matches the
    trusted build).
  - **Rich Plate (16):** `earlyFeedMono_` (reverbbuffer.h) restores the
    **mono-sourced early feed** (the C3 per-channel early feed was the
    measured de-glue carrier): uncorrelated crest 13.23 → 10.80 toward
    the trusted 8.33 anchor, body +8.2 dB. Mode 16 therefore leaves the
    hard-pan *early*-image guard leg (late field untouched).
  - **Extension — Chamber (2) + Ambient (4)** (2026-12-11, commit
    7a4451b0): the same mono-sourced early feed, extended by measurement
    with **pre-registered thresholds** (written before the flip data: at
    the preset Early position, crest ≤ −1.0 dB *or* body ≥ +2.0 dB *or*
    erDb ≤ −0.5 dB, with no worse-axis violation and no clip blowup).
    Chamber gained crest −2.5 / body +7.1 dB, Ambient body +4.5 / erDb
    −4.6 dB; the other 17 modes stayed per-channel bit-identically
    (Concert Hall failed the no-worse-axis rule; Room is level-anchor-
    fixed; Springs have no early field). Per-mode gating is the
    preset-table field `m.earlyFeedMono` (wired in `applyToEngine`).
    Documented trades: modes 2+4 join 16 on the
    `HardPanEarlyFieldFollowsImage` skip list (late field still tracks),
    and Chamber's uncorrelated clip rate rises 14.5% → 50.8% at the user
    level. Guard: `EarlyFeedMonoExtensionStaysGlued`
    (rack_reverb_tests.cpp:3810), red-at-9a604dbe / green-at-fix.
  - Guard: `WetnessRestoreStaysInDaeBand` (rack_reverb_tests.cpp:3674),
    red-at-HEAD / green-at-fix, with the user authorization quote in the
    test and in every re-pin comment.

## Early knob law (2026-12-10, ceiling shrunk 2026-12-11)

The Early knob is **not** a raw 0..1 blend gain anymore. The single
shared mapping `RackReverb::earlyKnobLaw(position, designEarly)`
(RackReverb.cpp:355) converts knob position → engine early gain, with the
mode's design reference `d = presetTable(m).earlyLevel`:

- `position ≤ d` (or `d ≥ 1`): **identity** — every preset position is a
  fixed point, so all 21 presets keep their exact design early/late gain
  and the low-knob feel is unchanged (bit-identical renders at/below d).
- `position > d`: `d + (gMax − d)·u²`, `u = (p − d)/(1 − d)`,
  `gMax = min(1, max(1.5d, kEarlyLawFloor))` with `kEarlyLawFloor = 0.10`
  (:328) — full scale lands at **1.5× design (+3.5 dB)** (shrunk from the
  original 2×/+6 dB on user directive "I want early to be a more
  finetuning control"), instead of the pre-law linear excursion that ran
  +20..26 dB past the design ratio on low-preset modes (the "sounds like
  the dry at max Early" complaint). The 0.10 floor gives the comb-less
  Spring rows (design early 0) a bounded ER presence at full scale.

**Preset Early cap 0.20 (2026-12-11):** every MODES row's `earlyLevel` is
capped at 0.20 (single-field edits; `earlyPat` and all other fields
untouched). Ten rows came down: Room 0 (0.26), Chamber 2 (0.22),
Cathedral 3 (0.30), Ambient 4 (0.25), Hall 5 (0.22), Rich Chamber 9
(0.42), Concert Hall 10 (0.45), Small Room 15 (0.26), Rich Plate 16
(0.40), Medium Hall 19 (0.30); rows already at/below 0.20 (incl. Deep
Ambience 13 and Ocean Hall 17 at exactly 0.20) are unchanged. Two capped
values were earlier user-requested characters (Rich Chamber 9's 0.42 and
Rich Plate 16's 0.40, both from the 2026-12-02 A/B passes) overridden by
the newer directive — documented veto window for post-retest. On a capped
row, full-scale Early now lands at 1.5 × 0.20 = **0.30 gain**. Measured
at the new preset positions (esweep, uncorrelated): erDb tail-forward on
every capped mode (Rich Chamber −18.4→−22.3, Concert Hall −19.6→−20.8,
Room −15.0→−15.9), clip rates drop hard (Rich Plate 57.3%→29.0%, Concert
Hall 17.5%→0.8%), with a flagged side effect on modes 2/4/9/16/19: the
wet signal is quieter at fixed stimulus level, so peak/RMS ratios tick up
slightly (level, not dryness).

**Routing contract:** every gain derivation goes through the law — knob
path (`remapFromFields`, RackReverb.cpp:760-762) and preset path
(`loadPreset`) — while `clampForEngine`/`fieldsAtPreset` stay in
knob-position domain and `morphTgt_[4]` receives the already-lawed
`earlyLevel_`. Guards: `EarlyKnobLawMappingTable`
(rack_reverb_tests.cpp:3964) and `EarlyKnobMaxStaysInDesignBand` (:4047,
21 modes, uncorrelated pink, bands re-pinned to the 1.5× ceiling /
−18 dB absolute / late-audible). The law moves re-pinned
`FreezeDefaultOffBitIdentity` v4-mode6-spring `0xfbf483a7e262b5fa →
0x88f96763a11473a4` (default early 0.22 on a zero-design Spring laws to
0.00484); the other 8 digest variants stayed bit-identical.
- **C2 per-comb damping:** the in-loop bandpass corner scales with comb
  delay length (`fc_c = fc_master·(D_min/D_c)^0.25`) — longer combs ring
  darker, smearing the metallic equalized-comb-peaks without shortening
  T60.
- **Stimulus-methodology invariant:** mirror-correlated stimuli (L==R)
  are **blind to per-channel feed changes** (`combInL == monoIn` exactly
  on identical inputs), which is how the C3 dryness regression passed
  every guard. Stereo-image and decorrelation guards must render with
  **uncorrelated stimuli** (independent per-channel noise):
  `HardPanLateFieldFollowsImage` (rack_reverb_tests.cpp:3307),
  `NearNyquistCombFeedSuppressed` (:3351),
  `HardPanEarlyFieldFollowsImage` (:4187).

## Freeze latch (Wave D)

`Params.frozen` (RackReverb.h:85) latches a **snapshot-loop hold**: the
wet tail is held at a stable level while the input is muted, with
click-free onset/release and a 60 s stability guard on the worst feedback
mode (`Freeze60sStabilityWorstFeedbackMode`,
rack_reverb_tests.cpp:5014). Default-off is bit-identical to the
pre-mechanism renders (`FreezeDefaultOffBitIdentity`, :4542). The
parameter is deliberately **not persisted** and has **no UI surface**
(reachable via ChainBlock `rackReverbFreeze` / `setBlockParam`). The
freeze crossfade pass fuses with the width-fold + gain passes when armed
(see the CPU-optimization series below); the fused triple path is pinned
by `FreezeWidthFusedTripleDigest` (:5666, added 2026-12-16). Freeze hold
CPU is separately capped (`FreezeHoldCpuUnderCap`, :5295).

## Sample-rate paths

- The internal core runs at 24 kHz (vintage) / 48 kHz (hi-fi branch);
  the host rate is clamped to ≥ 22050 Hz (reverbbuffer.cpp
  `prepare`/sizing) and the upsampler output cap was raised so a legal
  22.05 kHz host cannot starve it.
- **Wave E steep AA cascade:** the hi-fi path arms a steep
  anti-alias/reconstruct cascade (`hiFiAAL`, armed at the host rate;
  `armLP()` valid only while fc < fs/2) on the host > 48 kHz regime where
  resampling folds ultrasonic content into the audible band. ≤ 48 kHz
  renders are unchanged; pinned by `VintagePathDigestBitIdentity`
  (rack_reverb_tests.cpp:5480) and `NearNyquistFoldSuppressedHiFi96k`
  (:5709).
- A rate flip (24 kHz header click) re-prepares rate-dependent geometry
  (the audit's P1: without it a fresh 48 kHz block kept 24 kHz geometry);
  pinned by
  `Header24kClickFlipsRate48WithLitAndLatchCoherence` (:1341).
- **Resampler note (2026-12-16 audit):** at ratio exactly 1.0 (48 kHz
  host + hi-fi default) both `LinearResampler` stages are **unit delays,
  not identities** (frac is exactly 0.0 every step — no double-precision
  drift; net engine path = 2-sample delay), and the AA/reconstruction
  one-poles run unconditionally. A "ratio-1.0 bypass" would therefore be
  definitionally non-identity — the feasibility study dropped it (<0.1 µs
  prize, ±inf/−0.0f proof burden).

## Engine safety (Wave A)

- Scoped FTZ|DAZ denormal guard (`RBDenormals.hpp`,
  reverbbuffer.cpp:7 include, `ScopedFlushDenormals` at the top of
  `processStereo`) around the comb/FDN/HallTank/SpringStage paths.
- `saturateWet` soft-knee saturation (tanh-based) replaces the hard ±2
  clip on the wet output (reverbbuffer.cpp:1510-1511).
- The live mode morph glides **all 14 morph targets** — the audit's P0
  left spring/fill levels frozen, silencing Spring/B15 modes on a live
  mode switch.

## Performance & CPU guard

`kRackReverbCeilingUs = 335.0` (reverb_ceiling_p0_tests.cpp:367) — the
house "3× measured worst" law. **As of 2026-12-16 the measured worst is
~71 µs/block** (was ~110 µs before the CPU-optimization series below);
the cap keeps its headroom unchanged (`RackReverbModeCpuBaseline` /
`RackReverbModeCpuGuard`, reverb_ceiling_p0_tests.cpp:335/370). Freeze
hold CPU is separately capped (`FreezeHoldCpuUnderCap`,
rack_reverb_tests.cpp:5295). Measurement protocol: blk=128, 48 kHz host,
stereo, `std::chrono` around `process()`; the dev machine (AMD 9950X3D)
is **bimodal ±2.5 µs run-to-run on the same binary** — A/B comparisons
must interleave runs and compare medians/clusters, never single shots.

## CPU-optimization series (2026-12-15/16, `eda24da2`..`13dcd86f`)

Nine commits under a strict identity contract (user ruling 2026-12-15:
"sonically transparent is acceptable"; earlier ruling: bit-identical
only — the series ran under the stricter standard except the one
sanctioned state-stream change). **Every engine commit is bit-identical
except the RNG hoist**, whose constant-noise renders are bit-identical
and whose automation divergence is pinned+re-recorded. Zero existing pin
rows were edited all series; suite end-state 2045 ran / 2038 passed /
0 failed / 7 pre-existing skips.

| Commit | Change | Identity class |
|---|---|---|
| `eda24da2` | pre-delay + per-comb `setDelay` recomputation cached behind bit-equality keys (the damping-cache law extended) | bit-identical (reviewed) |
| `192b9819` | settled-glide skips: wrapper one-poles (`modeScale_`, `modeGain_`) skip update+snap only at bitwise equality; `taperGainPre[MAX_COMBS]` hoisted per call | bit-identical (reviewed) |
| `964910a8` | wrapper pass fusion: crossfade+width-fold+gain fused on armed paths only (`w != 1.0f && freezeMixes` → triple; `w != 1.0f` → fold+gain); default `w == 1.0f` digest path structurally unchanged | bit-identical (reviewed) |
| `fe1c91ce` + `c5c02299` | quantizer RNG/dither chain hoisted under `quantDitherArmed = (noise_ > 0)` per call | **state-stream** — pin-first + documented re-record |
| `65ccc554` | FDN `LfoFrame` dedup (8 unique sin/sample shared by both chains) + group wobble/readPos hoist + spring coil-LFO depth-0 skip | bit-identical (reviewed) |
| `6fd8e1cf` | `processStereoPair` interleaves the two serial 64-line FDN chains (plain scalar, zero-FMA objdump-verified) | bit-identical (reviewed) |
| `2afcb2fb` | coverage pins: FDN/spring-modDepth/mode-16-taper/freeze-triple digest rows (additions only, +186/−0) | test-only |
| `13dcd86f` | `assert(&left != &right)` distinctness guard in `processStereoPair` | hygiene |

**The RNG-hoist contract (the one digest-moving change):** the full
chain (4× mt19937 draws, `lpL_`/`lpR_` shaping one-poles, dither blend,
matched-dither `ditherLpL/R` residual, floor add) runs only when
`noise_ > 0`. Constant-noise renders stay bit-identical — all 15
pre-existing pin rows pass unchanged, and the new
`NoiseAutomationDigestBitIdentity` (rack_reverb_tests.cpp:4718) proves
the noise0-held and noise1-held scenarios reproduce the v0-default /
v1-noise1 pin hashes exactly. Only noise-automation renders crossing
zero diverge — hidden RNG-state continuity + frozen dither-LP residual
(statistically identical noise). `NoiseAutomationDigestBitIdentity` was
committed with its PRE-hoist hashes first (`fe1c91ce`), then re-recorded
under the house workflow: old→new table + justification in the test
comment (`0x93f4c5bb729df81a → 0xf75089ab706e63c2`,
`0xf8d2c43994ee5e34 → 0x224d0c788dcb0800`).

**Measured CPU (interleaved medians, µs/block @128, series-start ≈ →
final):** Room 9.1→6.5 (−28%), Plate 12.9→9.7 (−25%), Chamber 12.1→9.1
(−25%), Cathedral 80→45.3 (−44%), Spring ~25.5→19.3 (−24%), B15 Spring
28→21.7 (−22%), Concert Hall 49.1→36.3 (−26%), Rich Chamber 109.6→69.1
(−37%), Rich Plate 108.9→70.9 (−35%), Ocean Hall 110.2→70.6 (−36%),
Large Hall 106→70.4 (−34%), Medium Hall 110.4→71.0 (−36%), 140 Plate
~39→36.8 (−8%). The FDN family's win is dominated by the chain
interleave; the light/mid modes by the steady-state caches + RNG hoist.

**Closed negative results (measured, reverted, never committed):**
1. **Fast-sin substitution is a dead end on this build.** A ≤4-ulp fast
   sin (the prototype measured max 1 ulp over 2.16B check points, and all
   digest pins absorbed it bit-identically — the 12-bit quantizer grid
   swallows sub-ULP perturbations) still **regressed +3.6..+11.2 µs/block**
   on every mode with active hot sin: glibc `sinf` runs ~8.68 ns (~30
   cycles) via runtime-IFUNC dispatch, while exact-double Cody-Waite
   reduction + polynomial floors at ~50+ cycles on baseline x86-64 with
   FMA forbidden (no `-march`, flags untouchable). Do not attempt sin
   replacement in these TUs again.
2. **Comb-bank interleaving is null on Zen4.** The ~15-20-cycle
   independent comb chains are **throughput-bound** — the OoO window
   (~320-entry ROB) already overlaps them; only the accumulator adds are
   loop-carried. Pair interleave measured flat (sum-of-medians −0.096 µs
   across 21 modes), quad interleave regressed +0.2..+2.0 µs (register
   pressure/spills). Contrast: the FDN's 64-deep **serial** chain is
   latency-bound (~512-768 cycles/sample/channel) — that is where
   interleaving won ~17-31 µs.

**Standing gates for future RackReverb CPU work:** no compiler-flag
changes on rackreverb TUs (no `-fast-math`/`-Ofast` — breaks the
bit-identity law; no `-march`/`-mfma` — baseline SSE2 cannot contract,
and flag changes could silently alter scalar codegen elsewhere); no-FMA
discipline verified via objdump (zero `vfmadd`/`vfmsub` in
`reverbbuffer.cpp.o`); the NaN-catching comb clamp branch
(`if (!(fbSample > -4.0f && fbSample < 4.0f)) fbSample = 0.0f;`,
reverbbuffer.h:339) stays **verbatim** — min/max/SIMD-blend rewrites
change NaN semantics (banned category; the bit-identical select-blend
form is only acceptable if SIMD is ever justified); CPU A/B = interleaved
runs + medians (bimodal machine); direct-engine harnesses must call
`setDitherSeed` (the ctor seeds the RNG with `random_device` — noise>0
renders are nondeterministic without the seam); bit-identity claims are
gated on every pinned digest row passing with zero edits.

**Cumulative-equality proof (2026-12-16):** all six new pin scenarios
render **bit-identically on the pre-series baseline `9f91d3c0`** (built in
a separate worktree) — the entire optimization series is invisible to
static-parameter renders. The series also passed per-wave blind-spot
probes (width automation, mid-glide mode switches, freeze
engage/hold/release, >8192 chunk boundaries, 44.1 kHz, FDN mode-switch
automation, spring depth glides, dither-seeded noise renders).

## Tests & guards

**77 TESTs** in `test/src/rack_reverb_tests.cpp` (RackReverb ×52 +
RackReVerb ×25 — the capitalization quirk is real), including
`NoiseKnobOffGeneratesNoNoise` (:1139, seed-invariance pin — with the
noise knob off output must not vary with RNG seed), the decorrelation
and wetness guards (`WetnessRestoreStaysInDaeBand` :3674,
`EarlyFeedMonoExtensionStaysGlued` :3810), the Early-knob-law guards
(`EarlyKnobLawMappingTable` :3964, `EarlyKnobMaxStaysInDesignBand`
:4047), the 14-TEST Freeze suite (`Freeze60sStabilityWorstFeedbackMode`
:5014, `FreezeHoldCpuUnderCap` :5295, `FreezeWidthFusedTripleDigest`
:5666), `PostGainPeakWithinBound` (:4407), `EarlyStyleBitIdentity`, and
the digest family: `FreezeDefaultOffBitIdentity` (:4542, 9 rows),
`NoiseAutomationDigestBitIdentity` (:4718, 4 rows — the RNG-hoist
contract), `VintagePathDigestBitIdentity` (:5480, 6 rows),
`FdnSpringTaperDigestPins` (:5549 — mode-17 FDN wobble branch, mode-3
zero-wobble branch, mode-6 spring modDepth 0.5 live-sin path, mode-16
live combTaper 0.6 + second FDN row), `SpringModDepthAutomationDigest`
(:5645, modDepth 0→0.5→0 glide). `test/src/reverb_ceiling_p0_tests.cpp`
adds 8 TESTs (convolver cost, rack-reverb per-mode CPU baseline/guard,
and the spring-reverb CPU baseline/guard pair).

## UI

- **15-knob face** + mode combo; node strip is an **18-knob 2×9** (the
  `srStrip` band condition in NodeView.cpp includes `rackreverb`; the
  mode/help branch groups rackreverb with retroreverb/studioreverb).
- Mode menu: **8-family column** — Room / Plate / Modal Plate / Chamber /
  Hall / Cathedral / Ambience / Spring.
- **24k + Vint header buttons** follow the house latch patterns: the
  `writeInv` complement pattern and the Vint hi-fi-first law (the
  vintage character is the lit/default state). Save/restore captures the
  Vint state without re-firing the latch (audit B9).
- The UI was untouched by the 2026-12-15/16 CPU-optimization series (no
  UI commits; engine+tests only).
