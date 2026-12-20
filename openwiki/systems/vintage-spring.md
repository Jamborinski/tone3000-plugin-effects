---
type: "System"
title: "Vintage Spring — stereo spring reverb (AmpSpring)"
description: "The AmpSpring block: a model-based stereo spring-tank reverb with three selector axes (8 tank characters, 5 preamp voices, 3 mix modes), a bipolar Dwell input, a user drift modulator, a four-line wash bed, inter-channel spill, M/S width, subtractive ducking, and K-weighted loudness matching — plus its stability contract, save contract, and 38-test behavioral gate."
tags: [ampspring, vintage-spring, reverb, spring, dsp, effect]
verified:
  - by: openwiki/0.9.0
    at: 2026-12-20T17:29:24.114Z
sources:
  - id: openwiki-source-5b698207f2cdacda582203ca
    resource: repo://plugin/include/effects/ampspring/AmpSpringDSP.h
  - id: openwiki-source-4b17dd880e1822767fea1e5b
    resource: repo://plugin/include/effects/ampspring/AmpSpringRanges.h
  - id: openwiki-source-76bd8c9568ef6b3be61982f1
    resource: repo://plugin/src/effects/ampspring/AmpSpringDSP.cpp
  - id: openwiki-source-316aeb9fcc4298967f9bc816
    resource: repo://test/src/amp_spring_tests.cpp
generated: { by: "pi", at: "2026-12-20T17:29:24.114Z" }
---

# Vintage Spring — stereo spring reverb (AmpSpring)

**Vintage Spring** (EffectKind `AmpSpring`, kind string `"ampspring"`) is a
stereo spring-reverb block: a preamp drive stage feeding a model-based
spring-tank reverb with a wash bed, inter-channel spill, M/S width, an
optional ducking stage, and a post EQ. It is the second spring block in the
family (the other is the four-mode `SpringReverb`); see
[reverb-families](reverb-families.md) for the family context and
[effects-map](effects-map.md) for its place in the inventory. The engine is
`plugin/src/effects/ampspring/AmpSpringDSP.cpp` with the shared law/contract
table in `plugin/include/effects/ampspring/AmpSpringRanges.h` and the engine
declaration in `AmpSpringDSP.h`.

Every continuous control is stored and moved as a normalized **0..1 face**;
the engine maps faces to real units through the `ampspring::as*` law
evaluators and the UI readouts invert the same laws, so there is ONE
spelling of every face→unit law (`AmpSpringRanges.h`). The discrete choices
(tank model, preamp voice, mix mode) are plain **int indices** into name
tables — the ints are the save-compat contract and are **append-only /
never renumbered**; renaming a display name never moves a model. Anti-drift
`static_assert`s pin every law endpoint, axis count, and factory default to
fixed literals, so a law that drifts from the DSP fails the build instead of
silently mis-displaying.

## Signal flow

The wet path, in order (`AmpSpringDSP.cpp` process):

1. **Dwell input gain** — `driveGain_ = dbToLinear(asDriveDb(face))`, a
   bipolar −24..+24 dB raw gain (centre face = 0 dB). It rides **raw** (no
   output normalization), so unity sits at the 0 dB centre and a cut truly
   attenuates. It feeds only the wet path (see *The Dwell input* below).
2. **Preamp stack** (five voices) — Dwell gain → envelope-following **sag**
   (fast + slow amplitude envelopes; the level droops with sustain) → pre-EQ
   (the HPF/LPF tone controls) → **clipper** → HPF → LPF. The clipper is the
   house fifth-order odd polynomial `preClip`, or the asymmetric
   `preClipAsym` for the FET voice. Each voice owns a tone + clipping law
   (see *The three selector axes*).
3. **Excitation / strike** — a per-model strike gain (a piecewise-linear dB
   law plus a per-model offset) sets how hard the signal drives the tank.
   Fast-vs-slow excitation envelopes feed the tank loop's **attack gate**
   (extra low-frequency damping relief while the transient is live, so the
   strike ring stays alive without a low-end thump).
4. **Spring tank** — a recirculating delay line (`kTankLineMask = 8191`,
   8192 samples per channel) through a per-model cascade of damping /
   saturation / filter sections (`kTankRows`), with **loop gain** (decay),
   **tension** (loop length: higher = shorter, brighter), low-frequency
   **beat-pair** resonances, a fixed ~96 Hz **transport modulation** (the
   spring's inherent "living" wobble), and the user **drift modulator** on
   the read offset (see *The drift modulator*).
5. **Wash bed** — four recirculating lines (`kNumWashLines = 4`) with an
   orthogonal (energy-preserving) feedback matrix, fed from above the rumble
   band so the bed adds diffuse tail without low-end mud; it shares the
   pre-delay and post path.
6. **Inter-channel spill** — a small previous-sample cross-feed between the
   two channels (`kSpillScale = 0.10`) for width/blend; the stability guard
   pulls the loop gain down so `loopGain + spill` stays below unity.
7. **Pre-delay** — a write-then-read line (`kPreLineMask = 16383`), causal.
8. **M/S width** — the Width knob drives an M/S side-gain on the stereo wet
   pair (0 = mono wet, centre = unity image, 10 = widest); the two tank
   cores are identical (no inter-core detune).
9. **Ducking** (Duck mode only) — a subtractive feedforward stage: a
   sidechain line (`kDuckLineMask = 511`) carries the dry input, an envelope
   runs on it, and the duck is SUBTRACTED from the wet (`out = wet − duck`),
   so the reverb ducks under the dry rather than being replaced by it.
10. **Post EQ** — five sections (`kPostSections = 5`): HPF, LPF, a bipolar
    Mid bell, a unipolar Presence peak, and Volume (see *Post EQ*).
11. **Loudness trims** — a per-model output trim and a per-mix-mode trim
    applied last (see *Loudness matching*).

## The three selector axes (save contract)

**Tank model** (`ampSpringModel`, int 0..7, `kASNumModels = 8`): eight
spring-tank characters — `Zing / Drone / Clank / Bark / Glint / Tick / Tink /
Surf` — each a row of the `kTankRows` cascade/damping/saturation table
named for its measured cascade signature. **Surf (slot 7) is the factory
default** (`kASModelDefault = 7`). The ints are append-only; the four
originals are 0..3 and the later variants 4..7.

**Preamp voice** (`ampSpringPreampType`, int 0..4, `kASNumPreampTypes = 5`):
the stored ints are `0 = Tube`, `1 = Germ` (the two frozen original voices),
then `2 = Clean`, `3 = FET`, `4 = HiFi` appended. The **selector displays**
them in the order Clean / Tube / FET / Germ / HiFi through the
`kASPreampDisplayOrder = {2,0,3,1,4}` swap table (the Timotheos clip-
permutation precedent), so saved states keep their stored ints and old
projects load identically. **Clean (stored 2) is the factory default**
(`kASPreampTypeDefault = 2`). Each voice owns a tone + clipping law: Tube =
soft compressing even-order grit; Germ = tighter, faster, more aggressive;
Clean = light warm saturation; FET = tight sharp asymmetric edges; HiFi =
near-linear, the least colouration.

**Mix mode** (`ampSpringMixMode`, int 0..2, `kASNumMixModes = 3`): `Pre`
(the preamp distortion path only — the tank, pre-delay and ducking stages
are bypassed and their state left untouched, so switching back resumes
mid-tail), `Verb` (the spring-tank reverb; the Ducking knob is inert), and
`Duck` (Verb with the envelope-ducking stage engaged).

## The Dwell input

The input-gain control is displayed as **Dwell** but keeps the internal key
`ampSpringDrive` (the save contract). Its law is the house bipolar In
convention — `kASDrive = Linear{−24, +24}`, centre face = 0 dB — mirroring
the Stress-8 input trim. It is a **wet-path-only** control: `driveGain_`
multiplies the signal into the preamp→tank chain, while the dry passthrough
is the raw input blended by the block Mix, so a Dwell cut attenuates the
reverb only, never the dry. Because the law changed from the block's earlier
unipolar drive, a **marker-gated load migration** remaps saved faces
(affine, preserving every saved dB) for states written before the change;
states carrying the marker, and fresh inserts (centre 0 dB), are untouched.

## The drift modulator

A user-controllable **Mod Rate / Mod Depth** pair adds a slow sine on the
tank read offset — musical spring "breathing" layered on top of the fixed
~96 Hz transport modulation (which stays exactly as shipped). Rate law
`asModRateHz = face² · 8 Hz` (square-skewed: 10% → 0.08 Hz, 50% → 2 Hz,
100% → 8 Hz — fine control at the slow end, never audio-rate); depth law
`asModDepthMs = face · 2 ms` (linear, capped at the house few-ms spring
travel). **Both faces default to 0 (OFF)**, so the factory render is
untouched: the `ModOffIsByteIdentical` test pins the default-render digest
and the mod is provably inert at defaults.

## Post EQ

Five post sections. The **Mid** is a bipolar peaking bell at 800 Hz, Q 1.0,
swept −12..+12 dB (centre = 0 dB). **Presence** is a unipolar 0..+6 dB peak
at 2.8 kHz — a different band and a different law from Mid, so the two own
disjoint territory (no overlap). **HPF** is 20..800 Hz (face 0 = Off, log
taper); **LPF** is 300..18000 Hz (face 1 = Off, log taper); **Volume** is the output trim, −12..+12 dB (centre = 0 dB). All five are
wet-output post-filter stages.

## Loudness matching

The engine's per-model output trims are calibrated at the factory operating
point so a quiet sine renders at unity RMS, and all eight tank models are
**level-matched on the BS.1770 K-weighted (perceptual) loudness bar** —
a gated K-LKFS spread of **< 0.3 dB** across the eight models (A-weighted
Leq and Z-weighted RMS are secondary printed checks). The trim is an
overall gain, so matching never alters a model's spectral character. The
`RealMaterialLoudnessMatchedAtDefaults` test pins this bar.

## Stability & invariants

- **Loop stability:** the recirculating loop gain (self-feedback + inter-
  channel spill) is held below unity at **every** frequency, so no knob
  extreme can drive a limit cycle (`StabilityAtExtremes` sweeps the corners;
  the spill is accounted for by pulling the loop gain down).
- **Zero allocation:** `processBlock`/`process` performs no heap allocation,
  no locks, no IO, no String construction — everything is allocated in
  prepare (`NoAllocationInProcess`).
- **Block-size & chunk invariance:** renders are invariant to block size /
  chunking (`ChunkingIsInvariant`).
- **Non-finite guard:** non-finite inputs are sanitized at the engine
  boundary (`NonFiniteInputGuard`).
- **Choice clamping:** discrete axes clamp to their valid ranges
  (`ChoiceClamping`); the Dwell law is pinned bipolar (`InIsBipolarHouseLaw`).

## Persistence

The save contract is int-stable: tank model int 0..7 (Surf = 7 default),
preampType int 0..4 with the display-order swap table (Clean = stored 2
default), mixMode int 0..2 (Verb = 1 default), and the `ampSpringDrive` key
(Dwell) with its marker-gated migration. Every continuous control is a
0..1 face. Missing keys parse onto the factory defaults on every load path
(ChainBlock NSDMI, ProcessorChain, ProcessorState, ChainState, the engine
Params NSDMI, and the "Default" preset row all agree — pinned by the
defaults-agree audit).

## Test contract

`AmpSpringTest` — **38 tests** (`test/src/amp_spring_tests.cpp`):
`ControlLawsMatchTheDocumentedTables`, `DecayTimePerTankModel`,
`DecayKnobSetsTheDampingSlope`, `TensionShortensTheLoop`,
`RealMaterialLoudnessMatchedAtDefaults`,
`MidKnobBellsTheMidBandAndIsNeutralAtCentre`, `ModOffIsByteIdentical`,
`ModKnobLawsAndLiveness`, `ModStableAtExtremes`, `ModeSwitchLevelMatched`,
`MixModeContract`, `DriveRaisesHarmonics`, `InIsBipolarHouseLaw`,
`PreampVoiceHarmonicOrder`, `PreampVoicePersistenceRoundTrip`,
`PreampDisplayOrderTable`, `PredelayShiftsTheWet`, `WidthLaws`,
`ChunkingIsInvariant`, `ChoiceClamping`, `NonFiniteInputGuard`,
`MetersTrackActivity`, `NoAllocationInProcess`, `StabilityAtExtremes`,
`WashBedFillsTheTailUnderTheSpringBed`, `LowEndCleanliness`,
`SpillCrossFeedsTheQuietChannel`, `LfPairRingsInTheEarlyTail`,
`DuckingIsSubtractiveNotReplacement`, `ClampBoundsTheTransientThrob`,
`FlutterModulationRateLaws`, `FlutterSidebandsAtTheDecodedRate`,
`FlutterIsDeterministic`, `FlutterNoClickOnTensionGlide`,
`MultiPitchArtifactBelowThreshold`, `AttackCleanlinessBelowThreshold`,
`MetallicTimbreBelowThreshold`, `RingModIMDBelowThreshold`.

The behavioral floors (the last eight) guard the artifact classes this
effect was tuned against: low-end cleanliness, early-tail LF-pair rings,
transient throb clamping, the modulation-rate/sideband/determinism/click
flutter contract, and the multi-pitch / attack / metallic / ring-mod IMD
thresholds. The byte-identity gate (`ModOffIsByteIdentical`) and the
K-weighted loudness bar (`RealMaterialLoudnessMatchedAtDefaults`) are the
two regression pins that must not move without an owner ruling.

## Relationships

- [spring-reverb](spring-reverb.md) — the other spring block (four-mode
  engine-law selector); Vintage Spring is the model-based tank DSP.
- [reverb-families](reverb-families.md) — the spring/Ocean/Retro family
  laws; Vintage Spring is listed as a spring-family member.
- [effects-map](effects-map.md) — the 35-EffectKind inventory (AmpSpring is
  the newest tail entry, Reverb family, 36 add-menu leaves).
- [ocean-reverb](ocean-reverb.md) / [studio-reverb](studio-reverb.md) —
  sibling reverb blocks sharing the house wash-bed / M-S-width idioms.
