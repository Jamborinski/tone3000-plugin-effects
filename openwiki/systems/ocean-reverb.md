---
type: "Reference"
title: "Ocean Reverb System"
description: "The EffectKind::OceanReverb block: the SIX-mode axis (kHall..kTankBed frozen; display names Hall/Tape/Gated/Shimmer/Surf/Swell), the 16-line orthonormal Sylvester-Hadamard FDN core and the audit-wave house laws (48 kHz scaling, loop-gain cap, M/S width landmark, bloom decorrelation, NaN recovery, same-rate re-prepare, baseDelay write law, squared damping law), the per-mode character laws measured after the character-fix wave (Tape wow/flutter + drive + HF ceiling, Gated audible tail cut, Shimmer monotonic-granular octave voices, Surf 5-line dispersed spring bed, Swell 4-line dispersed tank bed with slow swell), the digest-isolation discipline with its WAVE-ADDENDUM re-cut protocol, the audible-differentiation matrix, the FINAL wrapper-side trim table, the seven factory presets (leading Default row + six characters), the Deep Blue 40 provenance, and the CPU/test contracts."
tags: [reverb, oceanreverb, dsp, fdn, modes, character-pass]
openwiki_generated: true
verified:
  - by: openwiki/0.9.0
    at: 2026-12-15T23:48:46.680Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-a96c3e6a6062309e86c426ba
    resource: repo://plugin/include/effects/oceanreverb/OceanReverb.h
  - id: openwiki-source-0863da961afe27f7704110e8
    resource: repo://plugin/src/effects/oceanreverb/OceanReverb.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-906b35776f47040ec6806bce
    resource: repo://plugin/src/ProcessorState.cpp
  - id: openwiki-source-d806f0d9a2546c7efd4d27ac
    resource: repo://plugin/ui/views/gallery/EffectParams.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-fbe20d668cd183c9fb53adb2
    resource: repo://script/test-dsp.sh
  - id: openwiki-source-94f77ed5ecf463cbdef3a35c
    resource: repo://test/src/ocean_reverb_audible_diff_tests.cpp
  - id: openwiki-source-4a494432d2d6a0f7b324c1af
    resource: repo://test/src/ocean_reverb_character_probe.cpp
  - id: openwiki-source-4cb316e553c5910540cb01e2
    resource: repo://test/src/ocean_reverb_effect_tests.cpp
  - id: openwiki-source-eb6e55b68712208f16dad484
    resource: repo://test/src/reverb_ceiling_p0_tests.cpp
generated: { by: "pi", at: "2026-12-15T23:48:46.680Z" }
---

# Ocean Reverb

`EffectKind::OceanReverb` — a **six-mode** wide-reverb system built on a
16-line Feedback Delay Network wash. Engine:
`plugin/include/effects/oceanreverb/OceanReverb.h` +
`plugin/src/effects/oceanreverb/OceanReverb.cpp`. FDN core architecture:
per-channel input-diffusion allpasses → **16 delay lines** mixed through
a **signed orthonormal Sylvester-Hadamard** diffusion matrix
(`h(r,c) = (−1)^popcount(r&c) / √16`, `buildMatrix`, OceanReverb.cpp:311) →
per-line LFO-modulated delay + allpass tank + two-pole LP + one-pole HP +
tanh soft-clip → bloom-weighted even/odd line panning → M/S width
reshape, with the mode-dependent layers (spring bank, tank) mixed
**output-side only** under/over the wash. Like the other model-less
effects, `process()` replaces the buffer's dry with the WET reverb sum —
the block's surrounding input-gain/EQ/Mix/Out-Gain machinery blends
against the dry copy ("Wet Only" = Mix at 100%). **Zero latency**: every
stage is causal (no look-ahead, no oversampling). Parameter smoothing is
**20 ms** (`kSmoothTimeSec = 0.020f`, OceanReverb.h:698 — per-sample
`SmoothedValue` targets set per block). Threading law like SpringReverb:
`prepare()` sizes the delay lines and Hadamard matrix; `setParams()` on
the message thread under `chainMutex` precomputes per-block targets;
`process()` on the audio thread with zero allocation. All Params store
0..1 (fraction01 scale) — human-facing units are derived inside
`setParams()` so the stored value never escapes the clamp (round-trip
gate in `test/src/effect_ui_scale_tests.cpp`).

## Mode axis & the save contract (exact)

OceanReverb is now a **six-mode system**: `enum Mode`
`{ kHall=0, kTape=1, kGated=2, kShimmer=3, kSpringBed=4, kTankBed=5 }`
(OceanReverb.h:124 ff.) with `kNumModes = 6`, persisted as the
`oceanReverbMode` int, clamped 0..kNumModes−1 on every load path.

**Display names**: the UI shows `OceanReverb::modeName()`
(OceanReverb.cpp:471 — the single table `{"Hall","Tape","Gated","Shimmer",
"Surf","Swell"}`); modes 4/5 carry the product names **Surf/Swell** (spec
spc-1797180294690-80628). The rename is DISPLAY-ONLY: the enum
identifiers `kSpringBed`/`kTankBed` and the persisted indices 4/5 never
move (saved projects and factory presets load identically). Pinned by
`ModeDisplayRenameIsDisplayOnly` (strings + `static_cast<int>` index
asserts + absence of the old strings) and `ModeClampAndNames`.

**Mode-split history:** the treatment-era audit **REJECTED** a mode axis
(one engine law, the preset bar carrying the characters) — then the USER
commissioned the axis with added/tweaked DSP **plus both engine-blend
hybrids** ("why not do both", dossier 70480777 §5/§6). Waves M0-M6a
(7808d866 .. aa27bfcd) landed it append-only: every mode value, once
frozen, is **never renumbered or repurposed** (the SpringReverb.h save-
contract pattern); modes 4/5 widened the axis APPEND-ONLY (values 0-3
never move; all clamps/menus/loops are kNumModes-driven — verified, none
hardcoded). The **character-fix wave** (94cc14c3 .. 6377cf23, 2026-12-13)
then rewrote what the modes SOUND like — tape wow/flutter + the audible
G1 gate, the monotonic-granular shimmer, the dispersed Surf/Swell beds,
the FINAL trim table, and the Surf/Swell display rename — without moving
a single axis value.

| value | name | law |
|---|---|---|
| 0 | `kHall` | the treatment-era FDN wash — bit-identical to the pre-mode-axis engine (golden-digest gated) |
| 1 | `kTape` | tape-echo saturation: wow+flutter LFO pair (real pitch motion) + detune spread + pre-feedback drive + 10 kHz HF ceiling |
| 2 | `kGated` | post-FDN audible tail cut (G1: −30.5 dBFS threshold, 0.25 s hold) |
| 3 | `kShimmer` | monotonic-granular 2× octave voices (four resolved detuned heads) + energy-normalized shifted feedback |
| 4 | `kSpringBed` — shown as **Surf** | local 5-line dispersed spring bed + loop tilt under the wash (output-side only) |
| 5 | `kTankBed` — shown as **Swell** | local 4-line dispersed tank bed (3 AP stages/line) + slow LFO swell (output-side only) |

The five state places carry the mode key with the block everywhere:
`ChainBlock.h` (`int oceanReverbMode = 0;` appended LAST in the
`oceanReverbParams()` positional packer — order is load-bearing),
`ProcessorChain.cpp` (BlockRow field + JSON packer + `isEffectParam` +
`isDiscreteEffect` + `setBlockParam` branch with the kNumModes−1 round
clamp), `ProcessorState.cpp` (setProperty save / clamped getProperty
load, missing key → 0), `ui/model/ChainState.{h,cpp}` (field + spring-
clamp parse idiom). `presetCapture` writes `oceanReverbMode` as the
**first** captured key (ocean capture branch; anchors move with kind
additions), so the 11-key ocean capture set pins the mode.

**Mode isolation law (both hybrids + gate + shimmer):** an inactive
mode's block is **hard-skipped** — not even a `×0.0f` multiply — so every
other mode carries ZERO arithmetic from it and stays bit-identical (a
fresh engine's gate level / bank level / tank level / gateGain start at
exactly 1.0f / 0 / 0 / 1.0f). The isolation is pinned by the digest
gates below, wave by wave.

## Hall (mode 0) — the shared FDN laws

Mode 0 is the treatment-era engine, kept **bit-identical** behind the
mode hooks (every mode-0 evaluation path is untouched original expression
text). The house laws below govern the FDN core every mode shares.

### 48 kHz scaling law (audit F3)

Every sample-count constant is **specified at 48 kHz** and scaled by
`sampleRate_/48000` in prepare()/setParams() (the SpringTankMath.h
convention), so chain oversampling never retimes the engine: the
base-delay table is pre-scaled ONCE in prepare() into `scaledBaseDelays`;
the delay-line capacity is `lround(kMaxDelaySamples · rateScale)`
(`kMaxDelaySamples = 40000` at 48 kHz, OceanReverb.h:104); mod depth is
restated in **milliseconds** and converted to samples at the prepared
rate, keeping its TIME under oversampling. The mode constants follow the
same law (spring-bank base delays, tank line ms, the Gated hold — see
each mode section). Pinned by `RateScalingEqualDuration`.

### Loop-gain cap law (audit F2/F2b)

The FDN feedback is hard-capped at `kMaxLoopGain = 0.9995`
(OceanReverb.h:108) for EVERY dial value
(`mCompFb = jmin(feedbackFromNorm(p.feedback), kMaxLoopGain)`). The old
√2 matrix scale that rode on the feedback path (max loop gain 1.413 — a
saturated distortion oscillator) is **GONE**: with kNumLines ==
kFdnOrder == 16 the Sylvester-Hadamard matrix is orthonormal exactly as
built, mixing is energy-preserving, and the loop gain alone bounds the
decay. The √2 level compensation moved to **output normalisation only**
(`mWetNorm = √2 / √(kFdnOrder·0.5)`). The per-line tanh soft-clip
(`tanhSat(out·0.9)·1.111`) is the second line of defence. Pinned by
`LoopGainCappedForEveryDial` (mode 0) and
`LoopGainCappedForEveryDialModes1to3` (the dial-grid cap law extended to
modes 1-3, APPENDED so the mode-0 pin stays untouched).

### M/S width landmark law + bloom decorrelation law (audit F4)

**Width (spread)** is the M/S width knob with Spring's tapered piecewise
law, derived per block: `wg = 2w` below unity, `wg = 1 + (w − 0.5)`
above — landmarks **0 = mono, 0.5 = unity (reshape SKIPPED,
bit-transparent), 1 = extended (wg = 1.5)**. Display name "Width"
(EffectParams.cpp); the **persisted id stays `oceanSpread`** (display-only
rename, values-never-touched law).

**Bloom** is an INDEPENDENT decorrelation amount — it scales the even/odd
line **parity panning** (`gain = 0.5 ± bloom·0.5·panDir`) and is NOT
multiplied with spread. The lane hint flips the image so two lanes of a
stereo chain mirror; inert in mono-chain mode. Display name "Bloom";
persisted id stays `oceanBloom`. Defaults 0.5/0.5 across the five sources
of truth (OceanReverb.h NSDMI, ChainBlock.h, ProcessorChain.cpp
BlockRow, ProcessorState.cpp load fallbacks, ChainState.cpp UI parse).
Pinned by `WidthIsMSReshape` and `BloomIsLiveDecorrelation`.

### Damping law — squared exponent (Wave B, bed-measured)

`lpHzFromNorm` uses a **squared exponent**: `20000 · (200/20000)^(x²)`
(OceanReverb.cpp:32). Endpoints untouched (dial 0 → 20 kHz, dial 1 →
200 Hz); the edit moved the DEFAULT dial 0.3 from ~5 kHz to ~13 kHz so
the cascaded two-pole LP matches the reference beds' dark-but-full shape
(measured tail band deltas vs dial 0: 2 kHz −13.5 → −7.6 dB, 8 kHz −17.5
→ −7.0, 12 kHz −29.3 → −16.0). Pinned by the REVERT-SENSITIVE
`DampingLawSquaredBandShape` plus `DampingIsLiveAcrossRange`.

### NaN-recovery law (audit F1)

A non-finite host sample is treated as silence at the **engine gate
BEFORE the input-diffusion allpasses** so the poison can never latch in
their state, and a line fed a non-finite sample clears its signal state
while keeping baseDelay/lfoPhase. The TankBed adds a **second entry gate**
of the same pattern at the tank input (a non-finite drive is treated as
silence there and the tank state clears — poison can never latch through
the tank's feedback loop). Pinned by `NonFiniteInputRecovers` +
`GatedPoisonRecoveryRingsFreshBurst` / `SpringBedPoisonRecoveryRingsFreshBurst`
/ `TankBedPoisonRecoveryRingsFreshBurst`.

### Same-rate re-prepare preservation (audit F7)

A re-prepare with unchanged rate AND capacity keeps the line contents and
the input-diffusion/smoother state (the `sameRateReprepare` flag +
`FDNLine::prepare` early-return) — the wash runs through oversample
toggles instead of being cut. The hybrids follow the same law: a
same-rate re-prepare keeps the running spring-bank/tank state (their
glide survives), while `reset()` and the full-rebuild prepare zero ALL
mode state (gate hold + glide, bank lines, tank lines + shiftPhase).
Pinned by `SameRateRepreparePreservesTail`.

### Per-sample baseDelay write law

FDN line delays are written **EVERY sample**:
`fdnLines[i].baseDelay = scaledBaseDelays[i] · curSize`. Leaving
`baseDelay` at 0 collapses the lines to ~1 sample and **kills the Size
knob** — pinned by the `SizeChangesResponse` guard. Any future FDN work
must keep the per-sample base-delay assignment. (The Shimmer shift heads
and the tank/bank read points derive from this write — see their
sections.)

## Mode 1 — Tape (wow/flutter detune spread, drive, HF ceiling)

Commit 9d4eb737. Law constants live in the OceanReverb.cpp anon
namespace, **all closed-form golden-angle walks — no Random stream**
(determinism carries; `TapeModeLiveFiniteDeterministic` pins
bit-identical fresh engines):

- **Per-line LFO detune spread**: `tapeRateOff[i] = 1 + 0.12·sin(i·GA)`
  (REPLACES the hall `lfoOffsets()` rate table for tape lines; hall keeps
  its own), `tapePhaseOff[i] = frac(i·GA)` seeded into lfoPhase by
  reset()/full-rebuild prepare (mode 0 offsets are 0.0 → lfoPhase = 0.0
  exactly), `tapeDepthFac[i] = 0.7 + 0.6·frac(i·GA·1.7 + 0.3)`
  multiplying the shared mModDepth. Tables selected ONCE PER BLOCK in
  process(); FDNLine gained `lfoPhaseOffset`.
- **Pre-feedback drive**: `kTapeDrive = 1.8` / `kTapeDriveNorm = 0.555`
  (OceanReverb.cpp:67-68; hall passes 0.9/1.111 verbatim) — unity
  small-signal slope, soft-clip onset ~0.55. **Loop-gain law holds**: the
  tanh bounds the feedback register at driveNorm, which tape LOWERS
  (0.555 < 1.111), so the per-line output bound can only shrink; the
  kMaxLoopGain cap on mCompFb is untouched.
- **HF ceiling**: the `lpHzFromNormTop(n, fTop)` twin — hall calls the
  original `lpHzFromNorm` VERBATIM; tape calls it with
  `kTapeHfCeilingHz = 10000` (OceanReverb.cpp:66), converging on the SAME
  200 Hz floor at dial 1. Branch in setParams + the prepare() smoother
  seed only.

- **Wow + Flutter pair (character wave, 94cc14c3)**: the audit measured
  the static ±12% rate fan at a ±0.019% pitch-modulation index — ~25×
  below real tape wow (±0.3-0.6%), i.e. tape differed from hall only by
  an HF tilt. The fix adds a per-line **wow LFO (0.45 Hz, ±25%
  golden-angle rate fan, 1.5 ms depth ≈ ±0.42% pitch-mod)** + **flutter
  (6.5 Hz, ±20% fan, 0.03 ms ≈ ±0.12%)**, double accumulators,
  tape-mode-only hard-skip (modes 0/2/3/4/5 carry ZERO extra arithmetic).
  Pinned by `OceanAudibleDiffTest.TapeTemporalWowGate` (0.3-0.7 Hz
  envelope-AM delta ≥ +6 dB vs hall; probe sidebands ±0.45 Hz ≥ hall+6 dB).

Measured (gates, revert-sensitive — a tape law stubbed to hall measures
the neutral value and FAILS): max-diff vs hall 0.044..0.515 across the
four gate knob sets; 8k/12k late-tail Goertzel deltas **−5.5 / −3.4 dB**
while 500 Hz/2k stay full (+0.2/+1.1); 440 Hz wash (H2+H3)/H1 **2.31×**
hall; L/R late-tail envelope cross-correlation drops 0.9046 vs hall
0.9359 at equal bloom (the detune breaks unison). No in-engine trim: the
burst-protocol tail-RMS delta sat inside the ±3 dB rule; the FINAL
house sustained pass measured −2.68 dB → the WRAPPER trim table owns the
level (+2.68, below).

## Mode 2 — Gated (tail-termination state machine)

Commit cb54e440. **Placement: POST-FDN on the wet sum, after wetNorm,
before the M/S reshape** (wg==1.0 bit-transparency landmark intact);
outside the feedback loop by construction — the FDN keeps circulating and
only the OUTPUT is chopped, so the detector reads the pre-gate wet (the
gate never starves itself) and the pre-gate wet is bit-identical to the
hall render at equal knobs (the gates exploit this identity).

- **Detector**: one-pole peak (attack **1 ms**, release **50 ms**) over
  max(|L|,|R|); coefficients computed per-block from the time constants
  (rate-invariant forms).
- **Open threshold 0.03 (~−30.5 dBFS), ABSOLUTE by design (G1, character
  wave 94cc14c3)** — this is the gate's **tail-termination character**: a
  program-dependent threshold would track the input and never terminate
  tails. The old M2 pair (0.003 = −50 dBFS + 1.3 s hold) was measured
  INERT BY CONSTRUCTION: the cut landed at ~−109 dBFS RMS (~60 dB below
  audibility) and the documented rationale was factually broken — the M2
  doc was rewritten with the measured G1 rationale. The first ~40 ms
  ramp-in (8 ms tau, 5 tau) is by design; preset tuning around the cut
  is the musical lever (documented in the OceanReverb.cpp law comment).
- **Hold 0.25 s (G1)**: `gateHoldSamples = lround(0.25·sr)` in prepare —
  a TIME constant; the house 48 kHz law enters via the rate. (The old
  1.3 s hold let the tail decay past audibility before the cut ever
  landed.)
- **Click-free glides**: gateGain one-pole, tau **8 ms** both edges
  (~5-8 ms open, ~40 ms close).
- **Mode-exit glide**: outside kGated the target forces 1.0 (a leaving
  mode never chops); at unity the state snaps and zeroes so re-entry
  starts fresh. **Deviation from the dossier's 1e-6 snap epsilon (loud):
  the float one-pole STICKS at 1 − ~2.3e-5** (the increment rounds below
  ulp(1)/2), so the epsilon is **1e-4** (snap step ≤ 1e-4·level,
  click-free, pinned by the derivative gates); post-snap output is
  bit-identical to hall.

Measured: held tail tracks hall at eqDiff 2.6e-6 (the held window is
transparent); the G1 cut is AUDIBLE —
`OceanAudibleDiffTest.GatedAudibleActionGate` pins ∃ 100 ms window where
hall RMS > −60 dBFS AND gated−hall < −12 dB (the old −144.8 dB
post-release drop was the inert gate's record — 104 dB below the peak,
never heard; the M2 max-diff numbers were re-measured and re-pinned at
94cc14c3 — see that commit body); both edges derivative-gated (the glide
laws are threshold/hold-independent — attack, release and ramp taus are
UNCHANGED by G1); mode exits BIT-IDENTICAL to pure-hall after 0.3 s
(convDiff = 0).

## Mode 3 — Shimmer (monotonic-granular octave voices)

Commits 8b4e4689 (the mode) + de4bc4e9 (the character-wave mechanism
replacement). Four octave-up voices over the FDN + an energy-normalized
shifted-feedback mix — now produced by a **monotonic granular 2× read**,
not the swept delay.

- **Shifted lines {2, 5, 10, 13}** (`kShimmerLines`,
  OceanReverb.cpp:128) — DEVIATION (approved): the dossier's literal
  {2,6,10,14} is parity-homogeneous (all even) and the bloom parity-pan
  maps even → L, so it would shimmer ONE SIDE ONLY — the approved set
  keeps one line per quadrant AND alternates E,O,E,O. The fan walks the
  VOICE index (0..3) into these lines.
- **Mechanism history (de4bc4e9 — the record)**: the original swept-delay
  read (`s = W − (shiftPhase mod W)`) carried a wrap-phase STAIRCASE —
  every sweep wrap drops the read age by W samples = a phase step
  frac(f₀·W/fs) cycles, producing a PM comb at f₀(1+rate) −
  frac(f₀·W/fs)·R (smoking-gun sim: W=2400 → 440·W/fs = 22.0 INTEGER →
  one clean 882.751 Hz tone; W=2462.05 → frac 0.5697 → comb at 871.58,
  engine capture agreed to 0.02 Hz). For music the mapping smears each
  component up to ~19.6 Hz — it cannot produce resolved voices. Pre-wave,
  an accidental 2-pop read drag made a clean 880 out-voice PLUS a 1309
  shift comb — two dissonant combs a fifth apart = the user's "really
  weird (not like a shimmer)". An interim IM3 (intermodulation) theory
  was RETRACTED by ablation (the wet tanh contributes ~0.8 dB; the comb
  survives with the wet path fully linear). The replacement:
  **monotonic 2× read pointers on the 4 heads** (no age sawtooth → no
  wrap phase step), **rampRange/2 offset equal-power crossfade** between
  the dual heads (a W/2 variant was tested and rejected — leaks its
  B-wrap step, −19 dB in sim), and the dead-line fix (false pops / 3-pop
  drift read unwritten slots).
- **Detune law**: EVEN fan {+7.5, +2.5, −2.5, −7.5} cents per head (the
  diagnosis report's golden-angle-sin fan was proven degenerate — two
  voices landed 0.95c = 0.48 Hz apart, unresolved on a 0.5-Hz scan grid),
  plus ±0.5c wobble at 0.11-0.32 Hz per head with golden-angle phase
  offsets **seeded in setParams** (the offsets were dead code until
  de4bc4e9 — only reset() consumed them — shipping phase-coherent
  wobble; the never-phase-locked law is now real). Voices resolve at
  {876.25, 878.50, 881.36, 883.49} Hz from a 440 stimulus (prediction
  {876.20, 878.72, 881.28, 883.80}).
- **Stability + headroom (the core contract)**: energy-normalized mix
  `lastOut = (out + kShimmerFb·shifted)·kShimmerFbNorm` with
  `kShimmerFb = 0.35`, `kShimmerFbNorm = 0.9438584`
  (OceanReverb.cpp:143/147) — unchanged. Loop drive stays at the house
  `mDriveIn = 0.9` (a driveIn step-down to 0.75 was REFUTED by
  measurement: per-pass wash loop gain 0.79 vs 0.94 collapses the tail —
  `ShimmerLoopStaysBounded` + `ShimmerPreservesHallDecay` fail). Corner
  headroom is bounded OUTPUT-side instead: `kShimmerOutScale = 0.98` on
  the wet norm (:217; corners 0.912/0.926 ≤ 1.0 STRICT — the pre-wave
  corner was 1.075). Dedicated `kShimmerShiftTanDrive = 0.9` (:222)
  decouples the wet shifted tanh from the loop drive (voice slope/knee
  independent), and a one-pole ~5 kHz LP sits on the shifted component
  before it re-enters feedback (the recursive octave ladder — the
  pre-wave damp=0 inversion +6.7 dB and >0 dBFS corner — is gone: −1.3 dB
  and 0.912/0.926).
- **Wet rebalance**: `kShimmerOutTrim = 1.0` (:173) with the non-shifted
  wash contribution scaled by `kShimmerWashScale = 0.1` (:179) inside
  the shimmer branch — the octave layer now sits INSIDE the primary
  band-sum window [−12,−4] dB (measured −11.09) instead of −17.6 dB
  under a full wash, with modes 0-2 hard-skipped (bit-identity
  untouched).

Measured (gates, all revert-sensitive): OctaveBalance band-sum **−11.09**
∈ [−12,−4] + hall isolation −62.01 < −60; ResolvedVoices ≥3-within-12 dB
+ drift 0.71 < 1.5 (Hann+parabolic; the φ-spread physics
E(φ)=(3+cos φ)/8 documents the weak 4th voice); BeatRate proximity gaps
tone 1.45 / pluck 1.02 dB < 6 ([0.3,6] floor kept — the artifact
taxonomy is in the gate comment); AntiAlias −43.2/−90.8/−81.3 ≤ −15
(pre-wave −5.6); LadderInversion −6.3 < +3 + corners 0.912/0.926 ≤ 1.0;
AudibleDifferentiation 0.699× ≥ 0.2×; `ShimmerLoopStaysBounded` +
`ShimmerPreservesHallDecay` pass at the ORIGINAL thresholds (loop law
restored). Level: RMS(S) 0.079 = −0.54 dB vs pre-wave 0.0846 → the
wrapper trim owns it (+0.74 FINAL).

## Mode 4 — Surf (kSpringBed, local dispersed spring bed)

Commits b6a8be1c + the fidelity fix 7ac9ebfe + the character-wave rebuild
64d2b50c. First hybrid (dossier §6.4 Candidate B), shown as **Surf**: a
**local 5-line dispersed spring bed mixed UNDER the wash, output-side
only** — the bed NEVER feeds the FDN input (§6.4 variant (ii), the
simplest unconditionally-stable route; the FDN's kMaxLoopGain cap law is
untouched by construction).

- **Line lengths**: 5 lines, `kSpringBedDelays48k[i] = lround(700 +
  550·frac((i+1)·φ))` ms @48k — a public pinned HEADER constant and the
  single source for the bed-residual gate family (rate-scaled in
  prepare()). The pre-fix 3-line {701, 887, 1087} measured a 15.4 dB
  residual ripple vs the real BX15's 9.7 — too few combs to disperse.
- **Per-line LFO 0.3-0.9 Hz** via golden-angle spread of the rate band
  (0.3 + 0.6·frac((i+1)·GA) → {0.540, 0.780, 0.420, 0.660, 0.900} Hz),
  closed-form deterministic phase offsets — no Random stream.
- **Dispersion (64d2b50c)**: `kSpringBedApBase = 0.65`
  (OceanReverb.cpp:334) with an ADDITIVE law toward 0.80 over
  `kSpringBedApStages = 16` stages (the diagnosis brief's base+range
  product could not reach 0.80 multiplicatively — documented deviation);
  the density comb fraction stays 0.12 of line length with a per-line
  coefficient fan `b_i = −0.30 − 0.15·frac(i·GA)` ∈ [−0.45, −0.30] (a
  flat −0.45 measured with NO ripple effect — the fan is kept for the
  density walk); tanh drive 0.9/1.111 (the hall saturation law reused);
  **loop tilt**: one-pole ~3 kHz LP + 150 Hz HP in the bed loop (LOCAL
  replication, no-cross-include law) — the pre-fix bed measured
  dark-hollow (250 Hz hump, −18.3 dB @500 Hz) over a bright wash.
- **Fixed loop feedback `kSpringBedLoopFb = 0.5`** (OceanReverb.cpp:345)
  — FLAGGED DEVIATION: §6.4 lists no bank loop dial; the SpringLine
  feedback was reduced to one constant. Chosen because the tanh bounds
  the register at 1.111 unconditionally → bounded by construction.
- **Blend**: bed driven by the FDN wet-sum mid (post-parity-pan,
  pre-gate), added into the wet sum at `kSpringBedLevel = 0.28`
  (OceanReverb.cpp:357; pre-fix 0.35) with a per-sample one-pole morph
  (tau 42 ms, the glide template); mode-exit snap when level < 1e-4 →
  level 0 + clearSignalState on every bed line (re-entry starts fresh);
  fresh engine at level 0 → modes 0-3 carry ZERO bed arithmetic
  (hard-skip).
- **Route (a) LOCAL REPLICATION** (§6.2, LushTank/ODenormals precedent):
  NO SpringTankMath/SpringReverb ENGINE includes (the no-cross-include
  law); the SpringLine recipe (modulated delay → resonant density comb →
  allpass chain → tanh, SpringReverb.cpp:193 ff.) is reduced to
  Ocean-local constants with a provenance comment. The mirrored-density
  test `SpringBedDensityCoefMirrorMatchesSharedLaw` (vs
  `t3k::spring::kDensitySmearCoef`, SpringTankMath.h:97) was **RETIRED at
  64d2b50c** — it protected a bit-identity the output-side bed never
  touched, and the divergence is now measured by the bed-residual gate
  family instead. Character-pass extras (DC block, splash, multi-band
  damping, asymmetry) deliberately NOT replicated per spec.
- **Character-wave result**: residual ripple **11.28 dB** (denser than
  the real BX15 anchor 12.92-15.20 on the wave's estimator; gate cap
  15.5 = BX15 worst + 0.3); bedShare(1.5-4 s) 33.35%, balance-window
  36.09% ∈ [15,45]; echo contrast 12.15 < 16; audibility −2.48 dB
  (floor −12).

### The Step-0 comb fidelity fix (7ac9ebfe, reviewer Finding 1)

What M4 first shipped was a **feedforward 2-tap smear**: the density comb
popped a SECOND TAP OF THE MAIN delay line and wrote `densityDelay` but
never read it (dead state) — not the cited SpringLine topology. The real
recipe (SpringReverb.cpp:241-259) is a **resonant feedback comb**:
`y = out + b·d; push(y); out = d − b·y` (the comb pops its OWN delay).
Fix option B (fidelity): one line — the tap now reads `densityDelay`;
sizing, clear, and the algebra were already correct for this form.
Numbers after the fix: audible bed/hall **−2.37 dB** (was −4.80 pre-fix —
the resonant comb is LOUDER than the smear; floor −12); distinctness min
0.0569; glide ramp 1.21e-4; worst-case 10 s peak 0.755 (was 0.836);
level delta +1.87 dB (print-only — the wrapper table owns levels). The
modes 0-3 isolation goldens are UNCHANGED by the fix (the bank is
exclusive to mode 4).

## Mode 5 — Swell (kTankBed, local dispersed tank bed)

Commit 3bac7c9e + the character-wave rebuild 64d2b50c. Second hybrid
(dossier §6.3 Candidate A, the Lush analog), shown as **Swell**: a
**local compact stereo tank bed mixed UNDER the FDN wash**, route (a)
local replication — no SpringReverb/SpringTankMath engine includes;
provenance comments cite the Lush tank
(SpringReverb.h:315-340 / SpringReverb.cpp:322-400).

- **OceanTank**: 4 delay lines, lengths **{92, 121, 148, 184} ms @48k**
  (`kTankBedLineMs` — a public pinned HEADER constant and the single
  source for the bed-residual gate family; rate-scaled in prepare()),
  one-pole LP **INSIDE the loop per line at 4500 Hz** (`kTankBedDampHz`),
  **orthogonal Hadamard feedback H = I − 2vvᵀ/4** (v = all-ones; rows
  unit-norm + mutually orthogonal → energy-preserving → the loop gain
  alone bounds the decay), **loop gain 0.60** (`kTankBedLoopGain`,
  OceanReverb.cpp:405 — re-tuned 0.78→0.72→0.60), input gain 0.5, out
  trim 0.5, plus the character-wave additions: **3 allpass dispersion
  stages per line INSIDE the loop** (`kTankBedApStages = 3`, coeffs
  a_i = 0.55 + 0.15·sin((4s+i+1)·φ) ∈ [0.40, 0.70]) and a **3 ms
golden-angle LFO swell fan** (`kTankBedLfoDepthMs = 3.0`, explicit
  base-delay read; the capacity +512 was sized against the measured-but-
  not-taken 6 ms candidate — the fan was proven dead for differentiation
  by dilution, kept as character).
- **Line-set choice — MEASURED, both sets** (bed layer = tankBed − hall
  over [0.3, 1.8] s, Default gate set): Lush {97,127,163,211} ms →
  bed/hall −7.16 dB, 250 Hz→4 kHz tilt +4.25 dB, late(4-5 s) bed-vs-hall
  +63.1 dB; **Ocean {131,173,211,263} ms → −6.52 dB, +7.14 dB, +77.9
  dB**. CHOSE THE OCEAN SET: stronger bed (+0.64 dB), +2.9 dB more
  low/mid tilt — a room BODY under the wash rather than tank colour — and
  a longer-lived body = the "room-within-the-wash" character; the fast
  metallic register is already covered by mode 4's spring bed. (The
  justification + numbers live in the kTankBed law-block comment.)
  **Character-wave rescale (64d2b50c)**: the Ocean set was shortened to
  {92, 121, 148, 184} ms — the ring TIME was the failure (the bed
  outlived the wash ~2.7×), and the ≥90 ms fusion floor is kept.
- **NaN gate at the tank entry** (the Lush pattern): a non-finite drive
  is treated as silence there and the tank state clears.
- **Blend**: `tankTarget_ = 0.52` in mode (OceanReverb.cpp:428; pre-fix
  0.6), per-sample morph tau ~42 ms
  (the M4 glide template, mirrored locally per house style); state-clear
  on fade (the tankRunning_ pattern); level 0 → the tank block is
  HARD-SKIPPED (not even a multiply) — every other mode carries ZERO tank
  arithmetic.
- **Placement + the coupled-by-placement seam (M5 review F1)**:
  post-FDN-wet-sum, PRE-M2-gate, OUTPUT-SIDE ONLY — the tank never feeds
  the FDN input, so the gated detector's pre-gate identity chain stays
  valid. The tank is a PARALLEL layer to the spring bed (the tank mixes
  under the wash, never under the bed): in steady state both read the
  SAME pre-layer wet tap (pure kTankBed skips the bank — springBedLevel
  is exactly 0), but during a kSpringBed ↔ kTankBed switch TRANSIENT each
  layer momentarily sees the other's glide residual (decays over the
  exit glide, snaps home ≤ 1e-4). **Coupled-by-placement, ACCEPTED
  because the bed modes are exclusive** (comment at the injection point).

Measured: bed −6.52 dB vs the wash (floor −12); wet image preserved on
BOTH channels (rmsL 0.00348 / rmsR 0.00386, |L/R balance| −0.89 dB < 6,
L/R corr 0.332 > 0) — the gate is ADAPTED from the strict Lush zero-form
because OceanReverb mono-collapses its drive (audit F5; deviation
flagged in the gate comment); worst case 10 s peak 0.669 < 100; the
worstcase tank-layer gate is a **GROWTH GUARD, not a decay assertion**
(bedLateRms 0.0102 < bedEarlyRms 0.0187): at feedback=1.0 the FDN's
0.9995-cap tail keeps DRIVING the tank for the whole window, so the bed
layer tracks that slow tail (−5.3 dB), not the tank's own ~16 dB/s loop
decay. Level history: the +11.94 dB burst-protocol delta was a
POST-BURST late-field excess the house sustained protocol dilutes to
parity — and the late-field excess is now DISPERSED AWAY (bedShare-late
99.48% → 47.74%). The FINAL sustained pass measured −0.03 dB → trim
+0.03.

**Character-wave result (64d2b50c)**: bedShare(1.5-4 s) **99.48% →
47.74%** (the pre-fix late field WAS a solo 4-tap slapback — zero
dispersion stages, IOI CV 3.39, residual peak 328 ms); balance-window
73.56% → 19.11%; bed T20 ratio 1.4 → 1.0 (≤ 2× wash); echo contrast
14.82 < 16; residual ripple 14.71 ≤ the BX15-anchor cap 15.5; audibility
−11.53 dB (floor −12). The Hall−Swell pair is differentiated by the
tank-cell burst-domain criterion (see the audible-differentiation
section) — the sustained-loop domain is provably blind to a ~4%-energy
bed by dilution.

## Digest discipline (the isolation record)

Every mode wave pinned the PREVIOUS modes' renders with **FNV-1a golden
digests** — a divergence means the new wave broke bit-identity:

| gate | digests | captured from |
|---|---|---|
| `HallModeIsBitIdenticalToPreModeAxisGolden` (kHallGoldens) | 4 knob configs (Default/A/B/C incl. a mono spread=0/bloom=0 edge) × 2 s, per-channel | the PRE-EDIT binary at 176ae957, recorded BEFORE any engine edit |
| `TapeGatedRendersBitUnaffectedByShimmerWave` | 16 (4 gate sets × modes 1/2 × L/R) | cb54e440, pre-M3 |
| `Modes0to3RendersBitUnaffectedBySpringBedWave` | 16 (modes 0-3 × 4 gate sets) | 8b4e4689, pre-M4 |
| `Modes0to4RendersBitUnaffectedByTankBedWave` (kTankBedIsolationGoldens) | 20 (modes 0-4 × 4 gate sets) | the post-Fix-1 base (b6a8be1c + 7ac9ebfe), via a temporary print test |

**The stash-and-print method**: a temporary print test dumps the digests;
uncommitted engine edits are STASHED during the capture (the honest
provenance wording — an earlier "timestamp-verified capture-before-edit"
claim was reworded by M4-review Finding 2 when it was found to describe a
capture that never happened that way). **Never loosen a gate to make a
digest pass** — fix the table against the raw capture line.

**Two real catches** (the discipline earning its keep): the M4 capture
transcription dropped a `c` (capture `0x4fec56405fa32557` vs table
`0x4FE56405FA32557`) — the isolation gate failed, the engine was fine,
fixed against the raw capture line; the M5 transcription dropped a `B`
(actual `0x6A45B35FB76D1264` vs pinned `0x6A45B35F76D1264`) — caught by
the isolation gate, same fix path.

**Re-cut protocol (character wave, 2026-12-13)**: the never-re-cut law
protects mode 0 and every mode a wave does NOT intentionally change.
When a wave deliberately changes a pinned mode's render (a character
fix), the affected rows are legitimately re-recorded as the new baseline
with the rationale documented — the WAVE-ADDENDUM series: commit 1
(94cc14c3) re-cut the mode-1/2 rows (tape wow/flutter + the G1 gate),
commit 2 (de4bc4e9) the mode-3 rows of both bed tables (the shimmer
rebuild), commit 3 (64d2b50c) the four mode-4 rows (the SpringBed
rebuild; **no mode-5 rows exist** — verified). The hall golden (mode 0)
was never re-cut by any wave, and `Modes0to4RendersBitUnaffectedByTankBedWave`
keeps pinning the unaffected rows across the re-cuts.

## Per-mode trim table (M6a, wrapper-side)

House multi-mode level law (AGENTS.md, StudioCompLevelTest template):
one fixed reference (sine + pluck train) through every mode; per-mode
trim in the **WRAPPER, not the engine** — engine-side trim was a STOP
condition because the engine's renders are digest-pinned (the isolation
goldens above, never re-cut).

Mechanism (ChainBlock.h ocean trim section — `kOceanModeTrimDb` table,
`kOceanTrimTauSec = 0.05`, `oceanModeTrimGain`, `processOceanModeTrim`;
applied in Processor.cpp's dispatch loop right after
`oceanReverb.process` — **post-engine / pre-post-EQ / pre-mix**, INSIDE
the dispatch loop before downstream blocks and the mix stage; snapped in
prepareChainBlock): the trim semantics follow
`StudioCompressor::kModeTrimDb` — named dB table, **50 ms** ramp constant,
snap on prepare/reset, per-block retarget, at-rest hoisted constant
multiply — but with two honest differences from StudioComp: **placement**
(the chain layer's dispatch loop, not inside the effect class — the
reason is the digest-pinned engine: engine-side trim was a STOP condition)
and the **smoother idiom** (ocean uses `juce::LinearSmoothedValue`, the
chain-layer idiom matching `swapWetMuteGain`/`wetFadeGain`; StudioComp
uses its own one-pole `studiocomp::SmoothedValue` — same 50 ms constant +
snap/retarget/hoist semantics, both click-free).
Mode-driven from the persisted `oceanReverbMode`: no new persisted param,
no engine CPU. Hall's 0 dB entry is exactly 1.0f → hall renders pass
through the trim **bit-identical** (the digests never see the trim — it
is downstream of the pinned engine). Defensive note: `processOceanModeTrim`
scales channels 0/1 only — correct under the stereo-lane contract; a
future multi-channel dispatch must remember the trim.

**DEVIATION FLAGGED LOUDLY (M6a):** the wave prints (burst +
windowed-tail protocol: tape −2.9 / shimmer −2.0 / spring +1.87 / tank
+11.94 dB) do **NOT** transfer to the house continuous reference.
Measured on the house protocol (sine + pluck train, full-render RMS,
wet-only, real processor path — `ModesLevelParityAfterTrim`):

| mode | pre-trim delta vs hall (FINAL) | trim applied |
|---|---|---|
| Hall | 0.00 (reference) | 0.00 |
| Tape | −2.68 | +2.68 |
| Gated | −0.00 (gate held open; the continuous program bridges the pluck gaps) | 0.00 (by design) |
| Shimmer | −0.74 | +0.74 |
| Surf (kSpringBed) | +2.90 | −2.90 |
| Swell (kTankBed) | −0.03 | +0.03 |

The table above is the **FINAL authoritative pin** (258c840b): measured
with the trim table temporarily ZEROED at the wave head on the house
sustained protocol — the character wave's level changes (tape wow/flutter
cost, the shimmer rebalance, the bed rebuilds, the G1 cut) replaced every
M6a-era provisional value (tape +1.96 / shimmer +0.20 / spring −2.72 /
tank −0.05), each confirmed to 0.01 dB in the zeroed-table re-measure.

Tank's +11.94 dB burst print was the post-burst late-field excess the
sustained-program RMS dilutes to parity — the trim law is the
**SUSTAINED level** per house rule; the late-field tail was deliberately
**UNTRIMMED** (character, not error). The character wave then dispersed
the excess away at the source (bedShare-late 99.48% → 47.74%), and the
FINAL sustained measurement is −0.03 dB → trim +0.03. **kGated stays at
0 BY DESIGN**: its pre-gate wash is bit-identical to hall's (the M2
identity chain — the parity gate measures −0.00 dB) and gate chopping
makes raw RMS comparisons meaningless (M4-reviewer rule) — re-verified
post-G1 with measurement prints (continuous-program delta −0.0001 dB;
stopped-burst late window: floor −430 dBFS vs hall's −71.4 dBFS ringing —
the gate now bites audibly, so a static trim would fight its duty cycle).
Post-trim parity: **every mode within 0.06 dB of hall** (gate ±0.5 dB,
`ModesLevelParityAfterTrim`); `ModeTrimTablePinned` fails on editing a
value without re-measuring. The trim **glide** is click-smoothed by
design (the 50 ms `LinearSmoothedValue`), and the glide gate
**discriminates as of the FINAL table**: pinned to the hall→Surf pair
(the largest |Δtrim| = 2.90 dB) with the arithmetic re-derived at commit
4 — measured discrimination proof: glide maxDeriv **8.07e-05** (~124×
under the 1e-2 threshold) vs the simulated hard step **0.142** (14× over
→ caught). The M6a history stands: the original gate's spike arithmetic
had been computed against the provisional −11.94 tank trim and went
VACUOUS at the re-pin — the re-pin-sensitivity law (any trim re-pin must
re-derive the glide gate's discrimination arithmetic) is its lesson.

## Factory presets (seven: Default + six, one per mode)

`presetFactoryTable("oceanReverb")` (ocean preset branch; the Default row
sits at ~NodeView.cpp:5277 — anchors move with kind additions; the six
curated rows date from aa27bfcd): the five mode-0-pinned M0 seeds re-cut
into **SIX presets, one per mode**, **plus the leading "Default" row added
2026-12-15 per the Default-row law** (11 keys == the fresh-insert NSDMI
exact: mode 0, size 0.50, feedback 0.58, damping 0.30, loCut 0.10,
preDiffuse 0.65, tankDiffuse 0.53, modRate 0.48, modDepth 0.08, spread
0.50, bloom 0.50 — one click returns the block to its exact fresh state;
excluded from the pairwise character matrix, the same convention as
vibrato/phaser), each pinning its mode via the `oceanReverbMode` key
(display+apply only —
`OceanReverb::setParams` is stateless per call, the RackReverb/spring
precedent; non-latching):

| preset | mode | size | fb | damp | loCut | preDiff | tankDiff | modRate | modDepth | spread | bloom |
|---|---|---|---|---|---|---|---|---|---|---|---|
| **Default** | 0 Hall | 0.50 | 0.58 | 0.30 | 0.10 | 0.65 | 0.53 | 0.48 | 0.08 | 0.50 | 0.50 |
| Bright Wash | 0 Hall | 0.45 | 0.62 | 0.12 | 0.08 | 0.60 | 0.50 | 0.45 | 0.06 | 0.50 | 0.70 |
| Analog Tide | 1 Tape | 0.60 | 0.66 | 0.55 | 0.15 | 0.70 | 0.58 | 0.30 | 0.10 | 0.45 | 0.35 |
| Gated Sea | 2 Gated | 0.65 | 0.75 | 0.35 | 0.12 | 0.65 | 0.55 | 0.55 | 0.12 | 0.80 | 0.60 |
| Shimmer Drift | 3 Shimmer | 0.62 | 0.68 | 0.28 | 0.10 | 0.60 | 0.50 | 0.65 | 0.10 | 0.70 | 0.75 |
| Spring Tide | 4 Surf | 0.58 | 0.70 | 0.45 | 0.14 | 0.62 | 0.52 | 0.40 | 0.15 | 0.60 | 0.50 |
| Harbor Room | 5 Swell | 0.72 | 0.72 | 0.42 | 0.18 | 0.66 | 0.58 | 0.35 | 0.08 | 0.85 | 0.55 |

Rationale per row (code comments, updated for the character wave): Analog
Tide's darker damping (0.55) rides the tape law's HF ceiling; Gated Sea
picks a big body (long feedback 0.75) before the G1 cut (−30.5 dBFS after
the 0.25 s hold) — the cut IS the character, musical knobs around it,
never fighting it in the seed; **Shimmer Drift's MID/HIGH size (0.62) is
kept as a wash-body pin** — the original wrap-granularity rationale was
superseded by the monotonic-granular read (buffer-scale/Size-invariant;
the reworded rationale lives at effect_ui_scale_tests.cpp); Spring Tide's
feedback (0.70) keeps the Surf bed alive (the bed is driven by the wash —
a live wash = the dense rippling bed); Harbor Room's wider spread (0.85)
+ larger size (0.72) give the deep diffuse Swell bed its
room-within-the-wash scale. **Commit-4 sanity (2026-12-13)**: all six
seeds render finite/audible/deterministic against the new engine laws;
NO values changed (none contradicted a new law); preset NAMES unchanged
(product-language law — Spring Tide/Harbor Room stay).

**Naming rule**: names are product language only (the house feedback
rule — the BX15 incident: no internal research/measurement vocabulary, no
mode-family names). Pinned by
`ChainRoundTrip.OceanFactoryPresetSeedsApplyAndRender`
(effect_ui_scale_tests.cpp): SEVEN seeds (Default + six) mirrored
row-for-row against the NodeView table (Default added 2026-12-15; the
pairwise character matrix excludes index 0 with rationale — a defaults row
is legitimately close to gentle characters), each seed's mode asserted
through the engine's Params, the 11-key capture set (oceanReverbMode
first), every seed renders finite + audible.

## Character probe & Deep Blue 40 bed provenance (Wave B)

`test/src/ocean_reverb_character_probe.cpp`
(`OceanReverbCharacterProbe.CharacterMetrics`, default tier) is the
OceanReverb analogue of the BX15 spring probe — but the BX15 SPRING beds
are the WRONG character reference (Ocean is a lush wide FDN wash), so the
reference family is the deep/large hall beds. Measured against
`research/ir-refs/0.0 Deep Blue 40/` — **9 beds, 48 kHz 32-bit float
stereo; MACHINE-LOCAL / UNTRACKED: the .wav files are not in git, so this
provenance is for THIS machine only and the law it encodes must NEVER be
claimed clone-portable.** Bed numbers: avg band shape 125H −2.1 / 1kH
−1.6 / 4kH −5.1 / 8kH −3.1 / 12k −5.8 dB (peak-band-normalised), crest
+22.2..+25.6 dB, per-bed T60 0.7-6.7 s (median ~2.1 s), T3 0.2-0.3 s.
Character: dark-but-FULL — flat low-mids, gentle HF roll-off (NO
spring-style cliff), long sustained tails; dark ABOVE 4 kHz, not AT it.
The engine is fully deterministic (golden-angle spread tables, no Random
stream — `DeterminismBitIdentical`), so probe runs are apples-to-apples
character diffs with no reseed hook. (The probe characterizes the Hall
core; the mode laws ride on top.)

## UI (node strip first — the primary UI)

- **Node strip**: the `srStrip` two-row band includes `oceanReverb`; the
  mode line reads `OceanReverb::modeName(b.oceanReverbMode)`
  (NodeView.cpp:1784 — now showing **Surf/Swell** for modes 4/5 through
  the single display table); the mode menu is the generic modeTable path
  (oceanReverb entry :3730+, kNumModes-driven, six rows) and the chrome
  tooltip truthfully promises the mode menu; per-mode hover text in the
  `oc[]` modeBlurb table (NodeView.cpp:211-217 — re-cut for the
  character wave: tape-echo saturation + wow/flutter, the audible G1 cut
  with its −30.5 dBFS/0.25 s numbers, lush detuned octave voices, dense
  rippling Surf bed, deep diffuse Swell bed with slow swell). The
  EffectTile tooltip is BUILT FROM `modeName()` (EffectTile.cpp:1324 —
  the nit pass removed the last hardcoded name copy).
- **Gallery tile**: the ocean mode combo ("Ocean: <name>") + compact
  cycle button wired to setBlockParam with a local mirror, **full-tile
  AND compact bounds branches** (unlike spring — whose combo never got a
  bounds branch, a latent gap — ocean ships with real bounds),
  setBlock() resync (uniMod precedent), compact icon exclusion.
- **Preset bar**: seven factory ocean presets (the table above; Default
  first); `presetCapture` writes `oceanReverbMode` first.
- **Fresh-block re-arm**: landing a new Ocean block re-pushes `oceanSize`
  post-splice (ProcessorChain.cpp) — the documented fresh-block law.
- **Testbed**: the selftest ocean block (SelfTests.cpp:5622 ff.) pins the
  six-mode strip: fresh block reads "Hall", the menu tooltip is truthful,
  the menu carries the **six** mode rows reading
  Hall/Tape/Gated/Shimmer/**Surf/Swell** (the joined-string pin at
  SelfTests.cpp:5695-5697), picking Shimmer re-labels the
  strip, and the preset bar stays visible. `TileShot --list` carries the
  `oceanReverb` tile state (TileShot.cpp:259); **no ocean goldens exist
  in `plugin/ui/testbed/goldens/`** (the treatment-era wave shipped none;
  a golden is a deliberately approved human baseline — none was created
  by the mode waves or the M6b verification pass).

## Shared math & cross-integration

The engine consumes the shared `FastWaveTables` (`tanhSat`, `sinPhase` —
max abs err 1.47e-6 / 1.19e-6 vs std) and carries a **local** denormal
guard (`ODenormals.hpp`, `ScopedFlushDenormals` — the house
never-cross-include rule; protects direct engine consumers like DspTests).
The M/S width law is the same tapered piecewise Spring uses; the LFO
phase accumulator is double per line with detuned per-line rate offsets
(hall: `lfoOffsets()`; tape: the §Mode-1 detune spread) so the motion
never repeats. Per-stage allpass coefficients use a deterministic
golden-angle spread walk in [0.70, 1.00] with the 0.949 stability clamp
at the use site — no Random stream, so renders stay bit-identical. The
spring bed and tank are LOCAL replications of the SpringReverb recipes
(no cross-includes). The `kDensitySmearCoef` mirror-pin test was RETIRED
at 64d2b50c — it protected a bit-identity the output-side beds never
touched, and the bed-residual gate family now measures the divergence
(see Mode 4). The beds' dispersion laws are engine-local: Surf = additive
AP law toward 0.80 × 16 stages + the density-coefficient fan; Swell =
3 AP stages per line inside the loop.

## CPU ceilings & tests

Six-mode bench (reverb_ceiling_p0_tests.cpp, warm per-mode loop,
worst-case config `oceanReverbWorstCaseParams(mode)`, blk128 stereo
48 kHz, this machine) — **COMMIT-4 character-wave record (2026-12-13,
head 64d2b50c)**: **Hall 84.2** / **Tape 76.2** / **Gated 66.0** /
**Shimmer 71.4** / **Surf (kSpringBed) 92.2** / **Swell (kTankBed) 72.7**
µs/block avg; guard headroom **2.7-3.8×** vs the 250 µs ceiling (worst:
Surf 92.2 → 2.71×); worst steady max ~101 µs (Hall, vs the 1100 µs spike
cap). The wave's fixed-structure adds (tape wow/flutter, the
monotonic-granular shimmer, the 5-line spring + dispersed 4-line tank
beds) moved the per-mode averages up from the 2026-12-12 band (~60-74 µs;
the dials still move coefficients, not work). **The 83 µs keep-threshold
(250/3) is a derivation of the ORIGINAL 61 µs-era baseline — Surf's 92.2
exceeds it; the governing guard is the absolute 250 µs cap, which every
mode clears with ≥ 2.7×.** The caps are KEPT:
`kOceanReverbCeilingUs = 250` / `kOceanReverbSpikeUs = 1100`; the
baseline test is PRINT-ONLY (no exact pins — it cannot drift). Guards
`ReverbCeiling.OceanReverbModeCpuBaseline` / `OceanReverbModeCpuGuard`
are registered in the **BENCHMARK_TESTS** tier of `script/test-dsp.sh`
(:120-125).

Test contract (as of 6377cf23): **70 TESTs** in
`test/src/ocean_reverb_effect_tests.cpp` (all `OceanReverbTest`) +
**3 `OceanAudibleDiffTest`s** in `test/src/ocean_reverb_audible_diff_tests.cpp`
+ the default-tier `OceanReverbCharacterProbe.CharacterMetrics`.
Composition: the 20 treatment-era law tests (unchanged at mode 0), the
hall golden gate + `ModeClampAndNames` (pins the Surf/Swell display
names) + `ModeDisplayRenameIsDisplayOnly` (strings + index static_asserts
+ absence of the old strings), the tape/gated/shimmer/bed mode-law gates
(every threshold measured-then-pinned, revert-sensitive; the density-coef
mirror check is RETIRED), the **six shimmer character gates**
(`ShimmerOctaveBalanceAtDefault`, `ShimmerResolvedVoicesGate`,
`ShimmerBeatRateGate`, `ShimmerAntiAliasImageGate`,
`ShimmerLadderInversionGate`, `ShimmerAudibleDifferentiationVsHall`)
alongside the stability proofs (`ShimmerLoopStaysBounded`,
`ShimmerPreservesHallDecay`), the **five bed gates**
(`BedResidualSpectralRippleUnderBx15Anchor`, `BedShareLateFieldUnder60Pct`,
`BedDecayWithin2xWashT20`, `NoDiscreteEarlyRepeatsInBedResidual`,
`BedShareBalanceWindowFifteenToForteFivePct`), the **three audible-diff
gates** (`TapeTemporalWowGate`, `GatedAudibleActionGate`,
`PairwiseFloorMatrix`), the four digest-isolation gates (WAVE-ADDENDUM
re-cut protocol above), and the three wrapper-trim gates
(`ModeTrimTablePinned`, `ModesLevelParityAfterTrim`,
`ModeTrimGlideIsClickFree`). Full DspTests state at 6377cf23:
**1755 ran / 1748 passed / 7 skipped / 0 failed**. Decay-law guards
assert the decay law, never a silence floor (`MaxTailRingsForSeconds`:
late/early RMS ratio vs the 0.25 bound — the 0.9995 cap barely decays, so
a ratio bound catches a click's collapse-to-zero); the gated family
documents its intentional truncation (the G1 cut) without asserting
silence.

## Audible-differentiation law (character wave)

The user complaint "not hearing a lot of difference between hall tape and
gated" became a permanent gate family: **every mode pair must be audibly
different**, measured in the domain where each mode's character lives.

- **Pairwise floor matrix** (`PairwiseFloorMatrix`): every pair meets ≥1
  of {RMS Δ ≥ 3 dB, band Δ ≥ 2 dB, centroid Δ ≥ 10%, slow-AM Δ ≥ 3 dB,
  t40 Δ ≥ 15%} on the deterministic loop stimulus. Two principled
  exemptions: **gatedOk** — pairs touching Gated are judged by the
  audible-action criterion instead (gate chopping makes sustained
  statistics meaningless — the M4-reviewer rule); **tank-cell** — the
  Hall−Swell pair is judged by a **burst-domain** criterion because the
  sustained-loop domain is provably blind to a ~4%-energy bed (the
  dilution law, all derived in-gate: the bed carries 4.3% of sustained
  energy; the AM fan scales sublinearly at +0.5 dB per 4× depth; the t40
  budget collides with the bedShare cap — and the pair's ONLY pre-fix
  carrier was the pathology the fix killed, the 1.85 s solo slapback ring
  passing t40).
- **Tank-cell criterion** (revert-sensitive by construction): bedRms/hallRms
  over [0.3, 1.8] s ≥ −12 dB floor (measured −9.60) AND bedShareLate
  (1.5-4.0 s) ≥ 25% (measured 49.15). The **negative control runs through
  the same code path**: hall scored through the tank-cell measurement gives
  audDelta −257.69 dB / bedShareLate 0.00% → BOTH FAIL. A criterion that
  passes on hall is not a differentiation criterion — the window is the
  EARLIEST passing one with ≥2 dB margin, not the most extreme.
- The tape and gated lanes carry their own positive gates:
  `TapeTemporalWowGate` (0.3-0.7 Hz envelope-AM delta ≥ +6 dB vs hall;
  probe sidebands ±0.45 Hz ≥ hall+6 dB) and `GatedAudibleActionGate`
  (∃ 100 ms window: hall RMS > −60 dBFS AND gated−hall < −12 dB).

Budget note (cross-link): the [reverb-families](reverb-families.md) page
keeps the Spring and Retro budget notes; the FDN write law that lived
there now lives on this page.
