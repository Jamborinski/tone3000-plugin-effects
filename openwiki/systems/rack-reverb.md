---
type: "Reference"
title: "Rack Reverb — 21-mode algorithmic reverb engine"
description: "The EffectKind::RackReverb system: wrapper level law (kModeInputScale/kModeGain/postGainBound), the global Early knob law, the vendored wet-reverb core (comb/tank/early stages, per-channel stereo field), freeze latch, sample-rate paths, CPU guards, and the wetness-restoration invariants for modes 0/2/4/16."
tags: [reverb, dsp, rackreverb, stereo-field, level-law, early-knob-law, guards]
verified:
  - by: openwiki/0.9.0
    at: 2026-12-11T14:21:55.211Z
sources:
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
generated: { by: "pi", at: "2026-12-11T14:21:55.211Z" }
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
dropped the vendor name from RackReverb.cpp comments while keeping the
measurement provenance.

## Signal path & level law (wrapper)

- Per mode, the wrapper **pre-scales the input** (`kModeInputScale`,
  RackReverb.cpp:406) before the engine and **post-scales the wet
  output** (`kModeGain`); the product matches the pre-audit calibration
  drive point so the engine sees the level it was calibrated at
  (RackReverb.cpp:308-326).
- `postGainBound(x, knee, span)` (RackReverb.cpp:501) is the wrapper-level
  soft ceiling on whatever still gets out; per the fix-wave follow-up it
  uses **generous per-mode ceilings** (`clamp(2×natural@0dBFS, 1.5, 10)`,
  knee at 0.8× ceiling) so the bound only acts on pathological material,
  not on calibrated renders.
- Mode switching is smoothed by the **75 ms mode-gain glide**
  (`kModeGainGlideSeconds = 0.075`, RackReverb.cpp:514-518), applied to
  the same scale factors that enter `process()`.
- Preset re-seeds are clamped into the UI knob domain `[0,1]` before use
  (audit B3, RackReverb.cpp:267), and state restore is non-latching (a
  restored save must not re-fire the Vint/drive latches).

## Stereo field, decorrelation & wetness

- **Per-channel late field (C1):** comb banks are fed per channel with a
  near-Nyquist safety average (`combInL/R = 0.5*(x[n]+x[n-1])`), so a
  hard-panned input reaches both banks and the wet image no longer
  mono-collapses.
- **Gated mono re-injection (fix S1):** feeding the per-channel banks raw
  turned uncorrelated stereo into two independent echo machines
  (audible ping-pong at higher width). A mono re-injection gated by
  one-pole |input| envelopes restores correlated mono behavior at the
  center (hybrid comb-mixture / tank-deviation feeds;
  reverbbuffer.cpp:26, 1005, 1214, 1310, gate envelopes 1516-1521).
- **Wetness restoration (2026-12-10, modes 0 + 16 only):**
  - **Room (0):** the trusted level anchor is restored — net gain
    `kModeGain[0] = 1.185482` with `kModeInputScale[0] = 1.0`
    (RackReverb.cpp:360-406 comments). The s-group net (8.36) ran the
    uncorrelated peak at 7.34 FS at the user level and the standalone
    device hard-clipped it; the restore drops it to ~1.25 FS (clip
    eliminated at every master level) at the cost of Room sitting ~17 dB
    below hot modes (glide-smoothed; matches the trusted build).
  - **Rich Plate (16):** `earlyFeedMono_` (reverbbuffer.h:1508-1516,
    1725) restores the **mono-sourced early feed** (the C3 per-channel
    early feed was the measured de-glue carrier): uncorrelated crest
    13.23 → 10.80 toward the trusted 8.33 anchor, body +8.2 dB. Mode 16
    therefore leaves the hard-pan *early*-image guard leg (late field
    untouched).
  - **Extension — Chamber (2) + Ambient (4)** (2026-12-11, commit
    7a4451b0): the same mono-sourced early feed, extended by
    measurement with **pre-registered thresholds** (written before the
    flip data: at the preset Early position, crest ≤ −1.0 dB *or* body
    ≥ +2.0 dB *or* erDb ≤ −0.5 dB, with no worse-axis violation and no
    clip blowup). Chamber gained crest −2.5 / body +7.1 dB, Ambient body
    +4.5 / erDb −4.6 dB; the other 17 modes stayed per-channel
    bit-identically (Concert Hall failed the no-worse-axis rule; Room is
    level-anchor-fixed; Springs have no early field). Per-mode gating is
    the preset-table field `m.earlyFeedMono` (RackReverb.cpp:788, wired
    at :1001). Documented trades: modes 2+4 join 16 on the
    `HardPanEarlyFieldFollowsImage` skip list (late field still tracks),
    and Chamber's uncorrelated clip rate rises 14.5% → 50.8% at the user
    level. Guard: `EarlyFeedMonoExtensionStaysGlued`
    (rack_reverb_tests.cpp:3787), red-at-9a604dbe / green-at-fix.
  - Guard: `WetnessRestoreStaysInDaeBand` (rack_reverb_tests.cpp:3673),
    red-at-HEAD / green-at-fix, with the user authorization quote in the
    test and in every re-pin comment.

## Early knob law (2026-12-10)

The Early knob is **not** a raw 0..1 blend gain anymore. The single
shared mapping `RackReverb::earlyKnobLaw(position, designEarly)`
(RackReverb.cpp:306-341) converts knob position → engine early gain,
with the mode's design reference `d = presetTable(m).earlyLevel`:

- `position ≤ d` (or `d ≥ 1`): **identity** — every preset position is a
  fixed point, so all 21 presets keep their exact design early/late gain
  and the low-knob feel is unchanged (bit-identical renders at/below d).
- `position > d`: `d + (gMax − d)·u²`, `u = (p − d)/(1 − d)`,
  `gMax = min(1, max(2d, kEarlyLawFloor))` with `kEarlyLawFloor = 0.10`
  (:311) — full scale lands at **2× design (+6 dB)** instead of the old
  linear excursion that ran +20..26 dB past the design ratio on
  low-preset modes (the "sounds like the dry at max Early" complaint).
  The 0.10 floor gives the comb-less Spring rows (design early 0) a
  bounded ER presence at full scale.

**Routing contract:** every gain derivation goes through the law — knob
path (`remapFromFields`, RackReverb.cpp:725-727) and preset path
(`loadPreset`, :760) — while `clampForEngine`/`fieldsAtPreset` stay in
knob-position domain and `morphTgt_[4]` receives the already-lawed
`earlyLevel_`. Measured effect: max-Early erDb drops up to −7.8 dB
toward the design balance, clip rate collapses on 15/21 modes, erDb at
preset unchanged on all 21. Guards: `EarlyKnobLawMappingTable`
(rack_reverb_tests.cpp:3899) and `EarlyKnobMaxStaysInDesignBand` (:3974,
21 modes, uncorrelated pink, bands preset+6 dB / −18 dB absolute /
late-audible). The law move re-pinned `FreezeDefaultOffBitIdentity`
v4-mode6-spring `0xfbf483a7e262b5fa → 0x88f96763a11473a4` (default
early 0.22 on a zero-design Spring now laws to 0.00484); the other 8
digest variants stayed bit-identical.
- **C2 per-comb damping:** the in-loop bandpass corner scales with comb
  delay length (`fc_c = fc_master·(D_min/D_c)^0.25`,
  reverbbuffer.cpp:19-22, 46) — longer combs ring darker, smearing the
  metallic equalized-comb-peaks without shortening T60.
- **Stimulus-methodology invariant:** mirror-correlated stimuli (L==R)
  are **blind to per-channel feed changes** (`combInL == monoIn` exactly
  on identical inputs), which is how the C3 dryness regression passed
  every guard. Stereo-image and decorrelation guards must render with
  **uncorrelated stimuli** (independent per-channel noise):
  `HardPanLateFieldFollowsImage` (rack_reverb_tests.cpp:3306),
  `NearNyquistCombFeedSuppressed` (:3350),
  `HardPanEarlyFieldFollowsImage` (:3826).

## Freeze latch (Wave D)

`Params.frozen` (RackReverb.h:85) latches a **snapshot-loop hold**: the
wet tail is held at a stable level while the input is muted, with
click-free onset/release and a 60 s stability guard on the worst
feedback mode (`Freeze60sStabilityWorstFeedbackMode`,
rack_reverb_tests.cpp:4488). Default-off is bit-identical to the
pre-mechanism renders (`FreezeDefaultOffBitIdentity`, :4171). The
parameter is deliberately **not persisted** and has **no UI surface**
(reachable via ChainBlock `rackReverbFreeze` / `setBlockParam`).

## Sample-rate paths

- The internal core runs at 24 kHz (vintage) / 48 kHz (hi-fi branch);
  the host rate is clamped to ≥ 22050 Hz (reverbbuffer.cpp:567) and the
  upsampler output cap was raised so a legal 22.05 kHz host cannot starve
  it (:643-647).
- **Wave E steep AA cascade:** the hi-fi path arms a steep
  anti-alias/reconstruct cascade (`hiFiAAL`, armed at the host rate,
  reverbbuffer.cpp:506, 664, 1487; `armLP()` valid only while
  fc < fs/2, reverbbuffer.h:93) on the host > 48 kHz regime where
  resampling folds ultrasonic content into the audible band. ≤ 48 kHz
  renders are unchanged; pinned by `VintagePathDigestBitIdentity`
  (rack_reverb_tests.cpp:4858) and `NearNyquistFoldSuppressedHiFi96k`
  (:4887).
- A rate flip (24 kHz header click) re-prepares rate-dependent geometry
  (the audit's P1: without it a fresh 48 kHz block kept 24 kHz geometry);
  pinned by
  `Header24kClickFlipsRate48WithLitAndLatchCoherence`.

## Engine safety (Wave A)

- Scoped FTZ|DAZ denormal guard (`RBDenormals.hpp`,
  reverbbuffer.cpp:7) around the comb/FDN/HallTank/SpringStage paths.
- `saturateWet` soft-knee saturation (tanh-based) replaces the hard
  ±2 clip on the wet output (reverbbuffer.cpp:1397-1398).
- The live mode morph glides **all 14 morph targets** (reverbbuffer.cpp
  :880, :1577) — the audit's P0 left spring/fill levels frozen, silencing
  Spring/B15 modes on a live mode switch.

## Performance & CPU guard

`kRackReverbCeilingUs = 335.0` (reverb_ceiling_p0_tests.cpp:366) — the
house "3× measured worst" law; measured worst is ~110 µs/block across
the 21-mode baseline (`RackReverbModeCpuBaseline` /
`RackReverbModeCpuGuard`, reverb_ceiling_p0_tests.cpp:334/369). Freeze
hold CPU is separately capped (`FreezeHoldCpuUnderCap`,
rack_reverb_tests.cpp:4769).

## Tests & guards

**69 TESTs** in `test/src/rack_reverb_tests.cpp`, including
`NoiseKnobOffGeneratesNoNoise` (seed-invariance pin — with the noise
knob off output must not vary with RNG seed), the decorrelation and
wetness guards above, the Early-knob-law guards
(`EarlyKnobLawMappingTable` :3899, `EarlyKnobMaxStaysInDesignBand`
:3974), `EarlyFeedMonoExtensionStaysGlued` (:3787), the Freeze suite
(:4171-4769), `PostGainPeakWithinBound` (:4036), and
`EarlyStyleBitIdentity` (:1442).
`test/src/reverb_ceiling_p0_tests.cpp` adds 6 TESTs (convolver cost,
per-mode CPU baseline/guard).

## UI

- **15-knob face** + mode combo; node strip is an **18-knob 2×9**
  (the `srStrip` band condition in NodeView.cpp includes `rackreverb`,
  e.g. NodeView.cpp:1585, 2282).
- Mode menu: **8-family column** — Room / Plate / Modal Plate / Chamber /
  Hall / Cathedral / Ambience / Spring.
- **24k + Vint header buttons** follow the house latch patterns: the
  `writeInv` complement pattern and the Vint hi-fi-first law (the
  vintage character is the lit/default state). Save/restore captures the
  Vint state without re-firing the latch (audit B9).
