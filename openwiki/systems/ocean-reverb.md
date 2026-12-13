---
type: "Reference"
title: "Ocean Reverb System"
description: "The EffectKind::OceanReverb block: the SIX-mode axis (kHall..kTankBed, frozen never-renumbered contract), the 16-line orthonormal Sylvester-Hadamard FDN core and the audit-wave house laws (48 kHz scaling, loop-gain cap, M/S width landmark, bloom decorrelation, NaN recovery, same-rate re-prepare, baseDelay write law, squared damping law), the per-mode laws (Tape detune/drive/HF ceiling, Gated tail-termination state machine, Shimmer true-octave shift heads, SpringBed local spring bank, TankBed local stereo tank), the digest-isolation discipline, the wrapper-side per-mode trim table, the six factory presets, the Deep Blue 40 provenance, and the CPU/test contracts."
tags: [reverb, oceanreverb, dsp, fdn, modes, character-pass]
openwiki_generated: true
verified:
  - by: openwiki/0.9.0
    at: 2026-12-12T22:35:42.169Z
sources:
  - id: openwiki-source-e2fb14576702431774114c7c
    resource: repo://plugin/include/ChainBlock.h
  - id: openwiki-source-a96c3e6a6062309e86c426ba
    resource: repo://plugin/include/effects/oceanreverb/OceanReverb.h
  - id: openwiki-source-0863da961afe27f7704110e8
    resource: repo://plugin/src/effects/oceanreverb/OceanReverb.cpp
  - id: openwiki-source-fd29254520bef2ca5ddb33d0
    resource: repo://plugin/src/ProcessorChain.cpp
  - id: openwiki-source-188eb58cae406426dba902dc
    resource: repo://plugin/src/Processor.cpp
  - id: openwiki-source-906b35776f47040ec6806bce
    resource: repo://plugin/src/ProcessorState.cpp
  - id: openwiki-source-d806f0d9a2546c7efd4d27ac
    resource: repo://plugin/ui/views/gallery/EffectParams.cpp
  - id: openwiki-source-7fb62e48416333f990bd3d93
    resource: repo://plugin/ui/views/gallery/EffectTile.cpp
  - id: openwiki-source-89d86f0570b08befb438b56a
    resource: repo://plugin/ui/views/nodeview/NodeView.cpp
  - id: openwiki-source-20c83d572d97ba03f654862b
    resource: repo://plugin/ui/model/ChainState.cpp
  - id: openwiki-source-efd73ee147f5a6f156bd8ffe
    resource: repo://plugin/include/effects/spring/SpringTankMath.h
  - id: openwiki-source-a301af578b480472c83fab60
    resource: repo://plugin/src/effects/springreverb/SpringReverb.cpp
  - id: openwiki-source-fbe20d668cd183c9fb53adb2
    resource: repo://script/test-dsp.sh
  - id: openwiki-source-34a79a04e9ddbb2ab43b3d18
    resource: repo://test/src/effect_ui_scale_tests.cpp
  - id: openwiki-source-4a494432d2d6a0f7b324c1af
    resource: repo://test/src/ocean_reverb_character_probe.cpp
  - id: openwiki-source-4cb316e553c5910540cb01e2
    resource: repo://test/src/ocean_reverb_effect_tests.cpp
  - id: openwiki-source-eb6e55b68712208f16dad484
    resource: repo://test/src/reverb_ceiling_p0_tests.cpp
generated: { by: "pi", at: "2026-12-12T22:35:42.169Z" }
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
(OceanReverb.h:115-130) with `kNumModes = 6`, persisted as the
`oceanReverbMode` int, clamped 0..kNumModes−1 on every load path.

**Mode-split history:** the treatment-era audit **REJECTED** a mode axis
(one engine law, the preset bar carrying the characters) — then the USER
commissioned the axis with added/tweaked DSP **plus both engine-blend
hybrids** ("why not do both", dossier 70480777 §5/§6). Waves M0-M6a
(7808d866 .. aa27bfcd) landed it append-only: every mode value, once
frozen, is **never renumbered or repurposed** (the SpringReverb.h save-
contract pattern); modes 4/5 widened the axis APPEND-ONLY (values 0-3
never move; all clamps/menus/loops are kNumModes-driven — verified, none
hardcoded).

| value | name | law |
|---|---|---|
| 0 | `kHall` | the treatment-era FDN wash — bit-identical to the pre-mode-axis engine (golden-digest gated) |
| 1 | `kTape` | wow/flutter detune spread + pre-feedback drive + 10 kHz HF ceiling |
| 2 | `kGated` | post-FDN −50 dBFS tail-termination gate state machine |
| 3 | `kShimmer` | four octave-up shift-read heads + energy-normalized shifted feedback |
| 4 | `kSpringBed` | local 3-line spring bank hybrid mixed under the wash (output-side only) |
| 5 | `kTankBed` | local compact stereo tank hybrid mixed under the wash (output-side only) |

The five state places carry the mode key with the block everywhere:
`ChainBlock.h` (`int oceanReverbMode = 0;` appended LAST in the
`oceanReverbParams()` positional packer — order is load-bearing),
`ProcessorChain.cpp` (BlockRow field + JSON packer + `isEffectParam` +
`isDiscreteEffect` + `setBlockParam` branch with the kNumModes−1 round
clamp), `ProcessorState.cpp` (setProperty save / clamped getProperty
load, missing key → 0), `ui/model/ChainState.{h,cpp}` (field + spring-
clamp parse idiom). `presetCapture` writes `oceanReverbMode` as the
**first** captured key (NodeView.cpp:4027), so the 11-key ocean capture
set pins the mode.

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

Measured (gates, revert-sensitive — a tape law stubbed to hall measures
the neutral value and FAILS): max-diff vs hall 0.044..0.515 across the
four gate knob sets; 8k/12k late-tail Goertzel deltas **−5.5 / −3.4 dB**
while 500 Hz/2k stay full (+0.2/+1.1); 440 Hz wash (H2+H3)/H1 **2.31×**
hall; L/R late-tail envelope cross-correlation drops 0.9046 vs hall
0.9359 at equal bloom (the detune breaks unison). No in-engine trim: the
burst-protocol tail-RMS delta (−2.9 dB) sat inside the ±3 dB rule; the
house continuous reference later measured −1.96 dB → the WRAPPER trim
table owns the level (below).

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
- **Open threshold 0.003 (~−50 dBFS), ABSOLUTE by design** — this is the
  gate's **tail-termination character**: a program-dependent threshold
  would track the input and never terminate tails. The first ~40 ms
  ramp-in (8 ms tau, 5 tau) is by design; preset tuning — not an engine
  change — is the lever (documented in the OceanReverb.cpp law comment).
- **Hold 1.3 s**: `gateHoldSamples = lround(1.3·sr)` in prepare — a TIME
  constant; the house 48 kHz law enters via the rate.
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
transparent); post-release drop **−144.8 dB** (the cut never lands early
— release = detector-replica lastOpen + 1.3 s); both edges derivative-
gated (release 1.8e-6 vs hall 2.0e-6; re-open 0.0699 vs 0.0728); mode
exits BIT-IDENTICAL to pure-hall after 0.3 s (convDiff = 0); max-diff vs
hall 0.251/0.161/0.063/0.262.

## Mode 3 — Shimmer (true octave-up shift heads)

Commit 8b4e4689. Four octave-up fractional shift READ heads over the FDN
+ an energy-normalized shifted-feedback mix.

- **Shifted lines {2, 5, 10, 13}** — DEVIATION (approved): the dossier's
  literal {2,6,10,14} is parity-homogeneous (all even) and the bloom
  parity-pan maps even → L, so it would shimmer ONE SIDE ONLY — the
  approved set keeps one line per quadrant AND alternates E,O,E,O.
- **True octave-up 2× read** — DEVIATION (approved, loud): the dossier's
  0.5 samples/sample is a FIFTH-up at best and fails its own
  440/880-from-220 gate; the gate forced the true octave. `shiftPhase`
  (double, F9 pattern) advances 1.0 sample/output sample; read delay
  `s = W − (shiftPhase mod W)` with W = the line's current (rate-scaled)
  baseDelay, so the read source index advances **+2 samples per output
  sample** (2× time compression = +1 octave; verified against a reference
  sweep before implementing). No second LFO — the shifted index derives
  from the SAME per-sample baseDelay write, inheriting the wash's LFO
  motion.
- **Wrap-granularity law** (documented in-code, steering 2026-12-12):
  the s-discontinuity recurs **every W OUTPUT samples** (~51-113 ms at
  default Size — smooth; ~2.5-5.5 ms at Size≈0 — **buzzy**). The musical
  octave-layer gate runs at default Size; **presets pin a mid/high Size**
  (Shimmer Drift, below).
- **Stability (the core contract)**: the raw add would scale the per-line
  feedback energy by (1+k)² = 1.8225 in the correlated worst case and
  break the kMaxLoopGain law. Energy-normalized mix:
  `lastOut = (out + kShimmerFb·shifted)·kShimmerFbNorm` with
  `kShimmerFb = 0.35`, `kShimmerFbNorm = 0.9438584` (OceanReverb.cpp:107-111;
  the correctly-rounded float32 of 1/√(1+0.35²) = 0.94385836 — the
  dossier's float-expression chain folds 1 ulp lower, immaterial).
  **Stability record (M6a nit-fixed, exact):** the
  (1+k²)·norm² = 1 bound is the **uncorrelated mean case**; the
  correlated worst case is (1+k)·norm ≈ **1.274 amplitude (1.62× energy),
  transiently > 1** — the guarantee rests on age-sweep decorrelation +
  the in-loop two-pole LP (the octave stack only builds while the
  damping dial leaves headroom) + tanh as second line of defence + the
  empirical proofs `ShimmerLoopStaysBounded` (worst-case dials, 10 s:
  all finite, peak < 100, decay 0.0713 → 0.0124 (4 s) → 0.0028 (8 s), no
  saturation-oscillator signature) and
  `LoopGainCappedForEveryDialModes1to3`.
- **Wet**: the shifted layer at `kShimmerOutTrim = 0.5` summed
  PRE-parity-pan (inherits the bloom/width laws), placed upstream of the
  gate block (the laws never co-run — mutually exclusive modes — so the
  gated detector's pre-gate-wet == hall identity is unaffected).

Measured: octave-layer energy ratio (440+880)/220 **×1658 over hall**
(9.23e-6 → 1.53e-2; bands ×491/×111 vs the ×2.0/×1.5 floors); decay
late/early ratio 0.430 vs hall 0.728 = 0.59× — "a factor of hall", NOT
halved (measured at the max-tail config where the law is stressed; at
default feedback the late window sits under the measurable floor —
deviation flagged); default level delta −2.0 dB burst-protocol → wrapper
table owns it (+0.20).

## Mode 4 — SpringBed (local spring bank hybrid)

Commits b6a8be1c + the fidelity fix 7ac9ebfe. First hybrid (dossier
§6.4 Candidate B): a **local 3-line spring bank mixed UNDER the wash,
output-side only** — the bank NEVER feeds the FDN input (§6.4 variant
(ii), the simplest unconditionally-stable route; the FDN's kMaxLoopGain
cap law is untouched by construction).

- **Line lengths {701, 887, 1087} samples @48k** (near-primes in the
  §6.4 700-1100 window, rate-scaled in prepare()).
- **Per-line LFO 0.3-0.9 Hz** via golden-angle spread of the rate band
  (0.3 + 0.6·frac((i+1)·GA) → {0.540, 0.780, 0.420} Hz), closed-form
  deterministic phase offsets — no Random stream.
- **Density comb fraction 0.12 of line length**; **12 golden-angle
  allpass dispersion stages**, coeff spread 0.6·(0.85 + 0.15·sin(i·GA))
  → [0.42, 0.60]; tanh drive 0.9/1.111 (the hall saturation law reused).
- **Fixed loop feedback `kSpringBedLoopFb = 0.5`** (OceanReverb.cpp:174)
  — FLAGGED DEVIATION: §6.4 lists no bank loop dial; the SpringLine
  feedback was reduced to one constant. Chosen because the tanh bounds
  the register at 1.111 unconditionally → bounded by construction (the
  gate-5 worst-case 10 s render peaks 0.755 post-fix).
- **Blend**: bank driven by the FDN wet-sum mid (post-parity-pan,
  pre-gate), added into the wet sum at `kSpringBedLevel = 0.35` with a
  per-sample one-pole morph (tau 42 ms, the glide template); mode-exit
  snap when level < 1e-4 → level 0 + clearSignalState on every bank line
  (re-entry starts fresh); fresh engine at level 0 → modes 0-3 carry
  ZERO bank arithmetic (hard-skip).
- **Route (a) LOCAL REPLICATION** (§6.2, LushTank/ODenormals precedent):
  NO SpringTankMath/SpringReverb ENGINE includes (the no-cross-include
  law); the SpringLine recipe (modulated delay → resonant density comb →
  allpass chain → tanh, SpringReverb.cpp:193 ff.) is reduced to
  Ocean-local constants with a provenance comment. The mirrored density
  coefficient is pinned test-side against the shared
  `t3k::spring::kDensitySmearCoef` (SpringTankMath.h:97) by
  `SpringBedDensityCoefMirrorMatchesSharedLaw` — a test-only include;
  the house rule targets ENGINE includes. Character-pass extras (DC
  block, splash, multi-band damping, asymmetry) deliberately NOT
  replicated per spec.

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

## Mode 5 — TankBed (local stereo tank hybrid)

Commit 3bac7c9e. Second hybrid (dossier §6.3 Candidate A, the Lush
analog): a **local compact stereo tank bed mixed UNDER the FDN wash**,
route (a) local replication — no SpringReverb/SpringTankMath engine
includes; provenance comments cite the Lush tank
(SpringReverb.h:315-340 / SpringReverb.cpp:322-400).

- **OceanTank**: 4 delay lines, lengths **{131, 173, 211, 263} ms @48k**
  (`kTankBedLineMs`, OceanReverb.cpp:205, rate-scaled), one-pole LP
  **INSIDE the loop per line at 4500 Hz** (`kTankBedDampHz`),
  **orthogonal Hadamard feedback H = I − 2vvᵀ/4** (v = all-ones; rows
  unit-norm + mutually orthogonal → energy-preserving → the loop gain
  alone bounds the decay), **loop gain 0.72** (`kTankBedLoopGain`), input
  gain 0.5, out trim 0.5.
- **Line-set choice — MEASURED, both sets** (bed layer = tankBed − hall
  over [0.3, 1.8] s, Default gate set): Lush {97,127,163,211} ms →
  bed/hall −7.16 dB, 250 Hz→4 kHz tilt +4.25 dB, late(4-5 s) bed-vs-hall
  +63.1 dB; **Ocean {131,173,211,263} ms → −6.52 dB, +7.14 dB, +77.9
  dB**. CHOSE THE OCEAN SET: stronger bed (+0.64 dB), +2.9 dB more
  low/mid tilt — a room BODY under the wash rather than tank colour — and
  a longer-lived body = the "room-within-the-wash" character; the fast
  metallic register is already covered by mode 4's spring bed. (The
  justification + numbers live in the kTankBed law-block comment.)
- **NaN gate at the tank entry** (the Lush pattern): a non-finite drive
  is treated as silence there and the tank state clears.
- **Blend**: `tankTarget_ = 0.6` in mode, per-sample morph tau ~42 ms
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
decay. Level delta +11.94 dB burst-protocol — a POST-BURST late-field
excess (the bed rings after the input stops) that the house sustained
reference dilutes to +0.05 dB (see the trim table).

## Digest discipline (the isolation record)

Every mode wave pinned the PREVIOUS modes' renders with **FNV-1a golden
digests that are NEVER re-cut** — a divergence means the new wave broke
bit-identity:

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

## Per-mode trim table (M6a, wrapper-side)

House multi-mode level law (AGENTS.md, StudioCompLevelTest template):
one fixed reference (sine + pluck train) through every mode; per-mode
trim in the **WRAPPER, not the engine** — engine-side trim was a STOP
condition because the engine's renders are digest-pinned (the isolation
goldens above, never re-cut).

Mechanism (ChainBlock.h ~:1470-1548 — `kOceanModeTrimDb` table,
`kOceanTrimTauSec = 0.05`, `oceanModeTrimGain`, `processOceanModeTrim`;
applied in Processor.cpp's dispatch loop ~:1890-1898 right after
`oceanReverb.process` — **post-engine / pre-post-EQ / pre-mix**, INSIDE
the dispatch loop before downstream blocks and the mix stage; snapped in
prepareChainBlock ~:784-792): the trim semantics follow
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

| mode | pre-trim delta vs hall | trim applied |
|---|---|---|
| Hall | 0.00 (reference) | 0.00 |
| Tape | −1.96 | +1.96 |
| Gated | −0.00 (gate held open; the continuous program bridges the pluck gaps) | 0.00 (by design) |
| Shimmer | −0.20 | +0.20 |
| Spring Bed | +2.72 | −2.72 |
| Tank Bed | +0.05 (sustained) | −0.05 |

Tank's +11.94 dB is the post-burst late-field excess the sustained-program
RMS dilutes to parity — the trim law is the **SUSTAINED level** per house
rule; the late-field tail is deliberately **UNTRIMMED** (character, not
error), and a late-field trim variant is the documented follow-up IF the
user perceives a tail jump on mode switch. **kGated stays at 0 BY
DESIGN**: its pre-gate wash is bit-identical to hall's (the M2 identity
chain — the parity gate measures −0.00 dB) and gate chopping makes raw
RMS comparisons meaningless (M4-reviewer rule). Post-trim parity: **every
mode within 0.06 dB of hall** (gate ±0.5 dB, `ModesLevelParityAfterTrim`);
`ModeTrimTablePinned` fails on editing a value without re-measuring. The
trim **glide** is click-smoothed by design (the 50 ms
`LinearSmoothedValue`); the glide gate is being re-pinned to the
hall→SpringBed pair in the closeout follow-up — the original gate's spike
arithmetic was computed against the provisional −11.94 tank trim, and
with the shipped −0.05 a hard step passes under its threshold, so at the
re-pin it no longer discriminates (queued fix, M6a-review honesty flag).

## Factory presets (six, one per mode)

`presetFactoryTable("oceanReverb")` (NodeView.cpp:4214-4229, aa27bfcd):
the five mode-0-pinned M0 seeds re-cut into **SIX presets, one per mode**,
each pinning its mode via the `oceanReverbMode` key (display+apply only —
`OceanReverb::setParams` is stateless per call, the RackReverb/spring
precedent; non-latching):

| preset | mode | size | fb | damp | loCut | preDiff | tankDiff | modRate | modDepth | spread | bloom |
|---|---|---|---|---|---|---|---|---|---|---|---|
| Bright Wash | 0 Hall | 0.45 | 0.62 | 0.12 | 0.08 | 0.60 | 0.50 | 0.45 | 0.06 | 0.50 | 0.70 |
| Analog Tide | 1 Tape | 0.60 | 0.66 | 0.55 | 0.15 | 0.70 | 0.58 | 0.30 | 0.10 | 0.45 | 0.35 |
| Gated Sea | 2 Gated | 0.65 | 0.75 | 0.35 | 0.12 | 0.65 | 0.55 | 0.55 | 0.12 | 0.80 | 0.60 |
| Shimmer Drift | 3 Shimmer | 0.62 | 0.68 | 0.28 | 0.10 | 0.60 | 0.50 | 0.65 | 0.10 | 0.70 | 0.75 |
| Spring Tide | 4 Spring Bed | 0.58 | 0.70 | 0.45 | 0.14 | 0.62 | 0.52 | 0.40 | 0.15 | 0.60 | 0.50 |
| Harbor Room | 5 Tank Bed | 0.72 | 0.72 | 0.42 | 0.18 | 0.66 | 0.58 | 0.35 | 0.08 | 0.85 | 0.55 |

Rationale per row (code comments): Analog Tide's darker damping (0.55)
rides the tape law's HF ceiling; Gated Sea picks a big body (long
feedback 0.75) before the fixed −50 dBFS hold terminates it — the hold
IS the character, musical knobs around it, never fighting it in the seed;
**Shimmer Drift's MID/HIGH size (0.62) pins the wrap-granularity law**
(small Size → buzzy wrap artifacts every W samples — the M3 code
comment); Spring Tide's feedback (0.70) keeps the bank alive (the bank is
driven by the wash — a live wash = the metallic bed); Harbor Room's wider
spread (0.85) + larger size (0.72) give the room-within-the-wash scale.

**Naming rule**: names are product language only (the house feedback
rule — the BX15 incident: no internal research/measurement vocabulary, no
mode-family names). Pinned by
`ChainRoundTrip.OceanFactoryPresetSeedsApplyAndRender`
(effect_ui_scale_tests.cpp): six seeds updated row-for-row against the
NodeView table, each seed's mode asserted through the engine's Params,
the 11-key capture set (oceanReverbMode first), every seed renders
finite + audible.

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
  (NodeView.cpp:1784 — the treatment-era static "Ocean Reverb" label is
  gone); the mode menu is the generic modeTable path (oceanReverb entry
  :3733, kNumModes-driven, six rows) and the chrome tooltip truthfully
  promises the mode menu; per-mode hover text in the `oc[]` modeBlurb
  table (truthful copy, no developer wave tags).
- **Gallery tile**: the ocean mode combo ("Ocean: <name>") + compact
  cycle button wired to setBlockParam with a local mirror, **full-tile
  AND compact bounds branches** (unlike spring — whose combo never got a
  bounds branch, a latent gap — ocean ships with real bounds),
  setBlock() resync (uniMod precedent), compact icon exclusion.
- **Preset bar**: six factory ocean presets (the table above);
  `presetCapture` writes `oceanReverbMode` first.
- **Fresh-block re-arm**: landing a new Ocean block re-pushes `oceanSize`
  post-splice (ProcessorChain.cpp) — the documented fresh-block law.
- **Testbed**: the selftest ocean block (SelfTests.cpp:5622 ff.) pins the
  six-mode strip: fresh block reads "Hall", the menu tooltip is truthful,
  the menu carries the **six** mode rows, picking Shimmer re-labels the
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
spring bank and tank are LOCAL replications of the SpringReverb recipes
(no cross-includes; the one shared constant, `kDensitySmearCoef`, is
mirror-pinned test-side — see Mode 4).

## CPU ceilings & tests

Six-mode bench (reverb_ceiling_p0_tests.cpp, M5 warm per-mode loop,
worst-case config `oceanReverbWorstCaseParams(mode)`, blk128 stereo
48 kHz, this machine): **Hall 65.3** (with a one-off cold-ish max 148.5
on the first-measured mode — the documented scheduler/page-in artifact;
p95 73.3) / **Tape 61.1** / **Gated 61.4** / **Shimmer 63.3** /
**Spring Bed 74.2** (steady max 78.7) / **Tank Bed 63.3** (steady max
79.4) µs/block avg. Spring Bed remains the worst mode — the bank costs
~+9-11 µs/block, **4.3 µs under the 83 µs keep-threshold (250/3)**; the
tank costs only ~+2 µs over hall (no allpass cascade, no tanh).
**Re-check trigger: any mode exceeding 83 µs avg** — not triggered, so
the caps are KEPT: `kOceanReverbCeilingUs = 250` /
`kOceanReverbSpikeUs = 1100`. Guards
`ReverbCeiling.OceanReverbModeCpuBaseline` / `OceanReverbModeCpuGuard`
are registered in the **BENCHMARK_TESTS** tier of `script/test-dsp.sh`
(:120-125).

Test contract (as of aa27bfcd): **59 TESTs** in
`test/src/ocean_reverb_effect_tests.cpp` (all `OceanReverbTest`) — the
20 treatment-era law tests (unchanged at mode 0), the hall golden gate +
`ModeClampAndNames`, the density-coef mirror check, 5 Tape + 7 Gated (+1
poison-recovery hardening) + 8 Shimmer + 6 SpringBed + 7 TankBed mode
gates (every threshold measured-then-pinned, revert-sensitive), the four
digest-isolation gates, and the 3 wrapper-trim gates — plus the
default-tier `OceanReverbCharacterProbe.CharacterMetrics`. Decay-law
guards assert the decay law, never a silence floor
(`MaxTailRingsForSeconds`: late/early RMS ratio vs the 0.25 bound — the
0.9995 cap barely decays, so a ratio bound catches a click's
collapse-to-zero).

Budget note (cross-link): the [reverb-families](reverb-families.md) page
keeps the Spring and Retro budget notes; the FDN write law that lived
there now lives on this page.