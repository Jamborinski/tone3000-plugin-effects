#include "OceanReverb.h"

#include "ODenormals.hpp"

#include <bit>
#include <cmath>

namespace {
constexpr double kTwoPi = 6.283185307179586;

// 0..1 -> base-delay scale 0.1..kMaxSizeScale (linear).
double sizeScaleFromNorm(double n) {
  return 0.1 + n * (OceanReverb::kMaxSizeScale - 0.1);
}
// 0..1 -> feedback 0..1.2 (linear); the 0.7 reference sits at ~0.58. The
// loop-gain cap law (audit F2) hard-caps the DERIVED target at kMaxLoopGain
// in setParams -- the dial shape itself is untouched (the musical retune of
// the dial law is the NEXT wave's job).
double feedbackFromNorm(double n) { return n * 1.2; }
// 0..1 -> LP cutoff 20000..200 Hz (log); 0 = bright, 1 = dark. CHARACTER
// PASS (2026-12-12, measured): the exponent is SQUARED (n*n) so the dial
// keeps the bright half of its range bright and concentrates the darkness at
// the top. Justification (test/src/ocean_reverb_character_probe.cpp vs the
// 0.0 Deep Blue 40 bed family): the linear-log law put the default dial 0.3
// at ~5 kHz, and the cascaded two-pole LP compounds over ~12 loop passes/s,
// leaving the default tail 10 dB down at 2 kHz / 13 dB at 12 kHz vs the
// beds' dark-but-full shape (beds: flat to ~2 kHz, only -6..-16 by 12 kHz).
// n*n maps the default 0.3 to old-dial 0.09 (~13 kHz), whose measured band
// shape matches the beds; endpoints are untouched (0 -> 20 kHz, 1 -> 200 Hz).
// The stored 0..1 contract is unchanged (law-only edit, no renumbering).
double lpHzFromNorm(double n) {
  const double x = juce::jlimit(0.0, 1.0, n);
  return 20000.0 * std::pow(200.0 / 20000.0, x * x);
}
// 0..1 -> HP cutoff 20..2000 Hz (log).
double hpHzFromNorm(double n) {
  return 20.0 * std::pow(2000.0 / 20.0, juce::jlimit(0.0, 1.0, n));
}
// 0..1 -> mod rate 0.01..8 Hz (log).
double modRateFromNorm(double n) { return 0.01 * std::pow(800.0, juce::jlimit(0.0, 1.0, n)); }
// 0..1 -> mod depth in MILLISECONDS. The legacy law was "0..50 samples" at
// 48 kHz (= 1.0417 ms); audit F3 restates it in ms so the depth keeps its
// TIME at any prepared rate (converted to samples at sampleRate_ in
// setParams/prepare -- the house 48 kHz scaling law).
double modDepthMsFromNorm(double n) { return n * (50.0 / 48.0); }

// M1 (kTape, dossier §3.1c): the damping LP law with a MODE-SELECTABLE top
// of the dial. Hall evaluates lpHzFromNorm VERBATIM (fTop = 20000 baked in
// the original expression, bit-identical); tape lowers the dial-0 ceiling to
// kTapeHfCeilingHz (10 kHz), converging on the SAME 200 Hz floor at dial 1
// (the transport's rolled-off HF response). At dial 0.3 the tape ceiling
// sits at ~8.0 kHz vs hall's ~13 kHz; the two-pole in-loop cascade compounds
// over ~12 loop passes/s into a dark-but-full top.
double lpHzFromNormTop(double n, double fTop) {
  const double x = juce::jlimit(0.0, 1.0, n);
  return fTop * std::pow(200.0 / fTop, x * x);
}

// M1 (kTape) law constants (dossier §3.1). All are dial-law floats/rates --
// no sample-count constants, so the 48 kHz scaling law does not apply to
// them (the depth fan multiplies the rate-scaled mModDepth at the call site).
constexpr double kTapeRateDetuneSpan = 0.12;  // ±12% golden-angle rate fan
constexpr double kTapeDepthFanMin = 0.7;      // depth fan [0.7 .. 1.3]x
constexpr double kTapeDepthFanSpan = 0.6;
constexpr double kTapeHfCeilingHz = 10000.0;  // tape dial-0 LP ceiling
constexpr float kTapeDrive = 1.8f;       // 2x the hall drive into the tanh
constexpr float kTapeDriveNorm = 0.555f;  // 1.111/2: small-signal slope 1.0

// M1b (kTape character wave 2026-12-12, /tmp/ocean-char-diff §4a): the
// TEMPORAL half of the tape character. Measured before this wave: the M1
// detune fan + HF ceiling were the whole tape law, and the engine's entire
// LFO budget (pitch-modulation index ±0.013-0.019%) sat ~25x BELOW the real
// tape wow floor (±0.3-0.6%) -- tape ≈ hall + a mild HF tilt to the ear.
// Wow + flutter are a second, fixed LFO PAIR on the read tap, tape-mode
// ONLY (the M2/M3 hard-skip precedent: modes 0/2/3/4/5 carry ZERO wow /
// flutter arithmetic). Depth law: ms-domain constants converted to samples
// at the prepared rate in setParams (the modDepthMsFromNorm / house 48 kHz
// scaling law) -- no new sample-count constants. Rate fans are golden-angle
// closed forms (the M1 fan idiom -- deterministic, no Random stream).
constexpr double kTapeWowRateHz = 0.45;       // wow centre rate (real tape band)
constexpr double kTapeWowRateFan = 0.25;      // ±25% golden-angle rate fan
constexpr double kTapeWowDepthMs = 1.5;       // wow depth: ±0.42% pitch at 48k
constexpr double kTapeFlutterRateHz = 6.5;    // flutter centre rate
constexpr double kTapeFlutterRateFan = 0.20;  // ±20% golden-angle rate fan
constexpr double kTapeFlutterDepthMs = 0.03;  // flutter: ±0.12% pitch, sub-sample
                                              // travel (linear interp handles it)

// M2 (kGated, dossier §3.2) law constants. TIME constants only -- the 48 kHz
// law enters via the per-block one-pole coefficient forms (rate-invariant)
// and the rate-scaled hold countdown (kGateHoldSec * sampleRate_ in
// prepare()).
// G1 RETUNE (character wave 2026-12-12, /tmp/ocean-char-diff §1 + §4b): the
// shipped M2 pair (0.003 abs / 1.3 s hold) was measured INERT -- with the
// default dials' ~41 dB/s tail decay the -50 dBFS crossing lands at ~1.2 s
// and the 1.3 s hold then cuts at ~-109 dBFS RMS: ~104 dB below the render
// peak, i.e. the "tail-termination character" was inaudible and the ONLY
// audible artifact was the first-44 ms ramp-in. The old M6a rationale ("a
// 1.3 s hold keeps ~2-3 s tails reading as gated") is factually broken:
// hold-decay alone eats ~53 dB, so NO absolute-threshold/hold pair that
// preserves BOTH constants can produce an audible cut. G1 keeps the LAW (the
// threshold stays ABSOLUTE and program-independent -- the anti-tracking
// rationale stands: a program-relative threshold tracks the input and never
// terminates tails) and fixes the CONSTANTS: 0.03 (-30.5 dBFS) + 0.25 s hold
// -> the cut lands at ~-40 dBFS RMS (~28 dB below peak): an audible abrupt
// tail death that still terminates every tail. Attack/release/ramp-tau are
// UNCHANGED (click-free edges + the ramp-in character preserved). The gate
// law runs in kGated ONLY (gatedLaw gates the whole block; a fresh engine's
// gateGain is exactly 1.0f in every other mode and the mode-exit glide walks
// to unity without chopping) -- the kSpringBed/kTankBed beds are never cut
// by G1. The M6a trim-table note for kGated ("stays open anyway") is stale
// and re-measured in the level-law commit (ChainBlock::kOceanModeTrimDb).
constexpr double kGateAttackSec = 0.001;   // detector attack ~1 ms
constexpr double kGateReleaseSec = 0.050;  // detector release ~50 ms
constexpr double kGateOpenThresh = 0.03;   // ~-30.5 dBFS absolute (full-scale ref)
constexpr double kGateHoldSec = 0.25;
constexpr double kGateRampTauSec = 0.008;  // gateGain glide tau both edges
                                           // (~8 ms; 5 tau ~ 40 ms close)

// M3 (kShimmer, dossier §3.3) law constants -- the octave-up shifted read
// heads. LINE SET: the dossier's literal {2,6,10,14} is parity-homogeneous
// (all even) and the bloom parity-pan maps even lines -> L, so it would
// shimmer only one side -- contradicting the dossier's own both-parities
// rationale. The approved set (supervisor 2026-12-12) keeps one line per
// quadrant AND alternates parity: {2,5,10,13} = E,O,E,O. No sample-count
// constants: the shift rate is samples-per-output-sample (dimensionless) and
// the wrap window is the rate-scaled baseDelay, so the 48 kHz law enters via
// the existing per-sample baseDelay write.
constexpr std::array<int, 4> kShimmerLines = {2, 5, 10, 13};
// Energy-normalized shifted-feedback mix (dossier §3.3 stability law):
// fbOut = (out + k*shiftedLP) * norm keeps the per-line feedback energy at
// (1 + k^2) * norm^2 = 1 for UNCORRELATED components (the raw add breaks
// that law). M3 review nit (record accuracy): this is the mean-case bound,
// not an unconditional one -- the correlated worst case is (1+k)*norm ~=
// 1.274 amplitude (1.62x energy), transiently > 1; the guarantee rests on
// the monotonic granular read decorrelation + in-loop LP + tanh + the
// empirical ShimmerLoopStaysBounded proof (see the FDNLine shimmer note).
// M3b: the shifted component is ladder-capped (the kShimmerLadderHz
// one-pole) before re-entry -- |H| <= 1 at every frequency, so the bound
// only tightens -- and tanh-shaped through a DEDICATED drive (see
// kShimmerShiftTanDrive), so both feedback terms are bounded by driveNorm
// and (1+k)*norm is a true per-pass amplitude bound (the raw past-mixed
// tap used to be unbounded).
constexpr float kShimmerFb = 0.35f;
// 1/sqrt(1 + 0.35^2) = 0.94385835636... rounded to float32 (the dossier's
// float-expression chain folds 1 ulp lower -- immaterial: (1+k^2)*norm^2 =
// 0.9999999 either way, still <= 1).
constexpr float kShimmerFbNorm = 0.9438584f;
// The shifted layer's wet contribution, summed PRE-parity-pan (inherits the
// bloom/width laws like every line output; upstream of the M2 gate block --
// see the FDNLine::process placement note). M3b (character wave): the wet
// REBALANCE -- the octave voices are the foreground at the default dials
// (pre-wave measured: the steady octave layer sat -17.6 dB under the
// fundamental, report §2.1 "a hall reverb with a metallic sheen"); the
// target is -8..-4 dB (the ShimmerOctaveBalanceAtDefault gate). The
// rebalance moves outTrim 0.5 -> 0.7 AND scales the un-shifted line
// contribution by kShimmerWashScale 0.2 -- IN BRANCH ONLY (modes 0-2 and
// the 12 non-shimmer lines keep the M3 arithmetic bit-identically).
// Measured tuning (2026-12-12): the report's 1.0/0.5 pair (ratio 2.0)
// put the steady octave balance at -12.28 dB -- just outside the gate's
// [-12,-4] band -- and the RAW shifted tap peaked 1.86 at the fb=1.0
// corner (law: <= 1.0). Ratio 3.5 (0.7/0.2) lands the balance mid-band;
// the tanh-shaped shifted (FDNLine shimmer block) bounds the corner wet at
// (0.7+0.2)*1.111 ~= 1.0.
// M3c level (measured 2026-12-13): the report's own ~1.0 target. The
// iteration-2-era 0.7 was tuned against the M3b wrap comb (invalid
// measurement); with the monotonic granular read the corrected band-sum
// OctaveBalance sat -16.3 dB (target [-12,-4], approved fallback
// [-14,-4]) -> outTrim 1.0 = +3.1 dB. FINAL measured (DspTests, wobble
// seed + house 0.9 loop law + outScale 0.98): -11.09 dB -- inside the
// PRIMARY [-12,-4] band, the fallback not needed. Corner headroom is
// verified with the fb=1.0 probe at this value (ShimmerLadderInversionGate:
// 0.912/0.926 <= 1.0).
constexpr float kShimmerOutTrim = 1.0f;
// M3b: the un-shifted (wash) scale applied to the line's wet contribution
// inside the shimmer branch -- the other half of the rebalance (above).
// 0.2 -> 0.1 (2026-12-12): the loop-drive IM3 fix frees corner headroom
// (the wash slope drops with driveIn), and the lower wash tap lifts the
// E880/E440 ratio toward the [-12,-4] gate band.
constexpr float kShimmerWashScale = 0.1f;
// M3b IM3 law -- RETRACTED 2026-12-13 (supervisor-approved revert): the
// "IM3 blob" this constant was fighting was never intermodulation -- it was
// the M3b swept-delay wrap comb (the voices themselves, centred at
// f0*(1+rate) - frac(f0*W/fs)*R; the "2v1-v2 product" matches were comb
// lines, and the wet-tanh ablation was consistent all along: the comb is
// generated by the READ trajectory, not by nonlinearity). M3c kills the
// comb at its mechanism (monotonic granular read), so the shimmer LOOP
// drive reverts to the house 0.9/1.111 -- mode-3 carries NO special loop
// drive at all.
// M3c driveIn ladder -- SUPERSEDED 2026-12-13 (supervisor decision, commit
// 2): the earlier "corner > 1.0 -> step driveIn down" ladder (0.9 -> 0.75)
// was measured to break the loop law: the feedback register takes the
// driveIn-tanh'd wet, so driveIn 0.75 drops the per-pass wash loop gain to
// 0.75*1.111*0.9438 ~= 0.79 (vs the pre-wave 0.9*1.111*0.9438 ~= 0.94);
// over the ~800 passes of an fb=1.0 10-s render the tail collapses
// (late-RMS 3.0e-6 vs the 1e-4 liveness floor -- ShimmerLoopStaysBounded /
// ShimmerPreservesHallDecay FAIL at 0.75, PASS at 0.9). The corner bound
// therefore moves to the OUTPUT side: the loop law keeps the pre-wave 0.9
// physics and the wet output carries one blanket scale below. The shimmer
// loop drive IS the house value -- setParams' shared else branch carries
// 0.9/1.111 for kShimmer with no special case (no dedicated constant kept:
// an unused kShimmerDrive float invites a future re-branch; the else
// branch + this note are the law).
// M3c output-side corner bound (the decoupling above): the fb=1.0 corner
// measured 1.0086 (damp 0) / 0.9636 (damp 0.3) with the loop law at the
// house 0.9 -- BUT that pre-dated the wobble-seed fix (the phase-coherent
// heads aligned their AM at the corner). Post-seed re-solve (same gate
// protocol): 0.9444 (damp 0) / 0.9307 (damp 0.3) at scale 1.0 -- the strict
// <= 1.0 cap already holds without any scale. The supervisor-approved scale
// range is 0.98-0.99 ("solve for the MINIMUM scale"); the MINIMUM on the new
// data is 1.0, and 0.98 is kept as the floor of the approved range -- it
// costs -0.17 dB of level and buys 0.07 of corner cushion against stimuli
// outside the gate protocol. OUTPUT-side only: the loop trajectory, lastOut
// and the feedback register are untouched, so every RATIO gate (balance,
// voice levels, differentiation, alias, hall isolation) keeps its value to
// within 20*log10(0.98) = -0.17 dB; only absolute levels shift (the
// commit-4 trim record is re-measured at the final config).
constexpr float kShimmerOutScale = 0.98f;
// M3b: the DEDICATED drive of the shifted tanh bound (FDNLine shimmer
// block). Decoupled from mDriveIn so the loop-drive IM3 fix cannot scale
// the voice slope: 0.9*1.111 ~= 1.0 keeps the octave voices linear at
// default levels; the asymptote stays driveNorm = 1.111 (corner <= 1.0).
constexpr float kShimmerShiftTanDrive = 0.9f;
// M3b ladder cap: the one-pole low-pass on the shifted component BEFORE it
// re-enters the feedback register (kills the recursive +24/+30 dB ladder
// rungs + the HF image build-up; report §4.4). Rate-invariant coefficient
// (the house exp form), computed once per block in process().
constexpr double kShimmerLadderHz = 5000.0;
// M3c per-voice detune fan (report §4.1, MEASURED re-shape 2026-12-13).
// The report's GA-sin shape c_v = 8*sin((v+1)*GA) over the VOICE index has
// a NEAR-DEGENERATE PAIR: v0=+5.40c and v2=+6.35c are 0.95 cents apart
// (0.48 Hz at 880) -- unresolved on the ResolvedVoicesGate 0.5-Hz scan grid
// -- and the two voices merge into ONE coherent peak reading +6..12 dB above
// the singles, so "3 peaks within 6 dB of max" fails structurally no matter
// how the engine behaves. Fixed even-spacing table (the house determinism
// idiom: fixed-table constants, no Random): 4 voices >= 2.4 Hz apart (5 scan
// bins), 15-cent span matching the report's "~[-7.6,+7.6], ~15 cents" claim,
// adjacent beats ~2.5 Hz (inside the BeatRateGate [0.3,6] band). The wobble
// is ±kShimmerModDepthCents at kShimmerModRateBaseHz +
// kShimmerModRateStepHz*v Hz (the ShimmerEngine ±8-cent defocus precedent --
// see the kShimmerModDepthCents note).
constexpr std::array<float, 4> kShimmerDetuneCentsFan = {
    7.5f, 2.5f, -2.5f, -7.5f
};
// Wobble depth: the report proposed +-5 cents; MEASURED 2026-12-12 that
// +-5 (= +-2.55 Hz at 880) walked the voices across the ResolvedVoicesGate
// 0.5-Hz scan grid between the A/B windows -- but that wander was the M3b
// wrap COMB, not the wobble (the comb's centre moved with the read rate).
// M3c (supervisor 2026-12-13, Q3): the mechanism stays at +-2 cents -- but
// MEASURED 2026-12-13 that +-2c (= ±1.02 Hz at 880, partial wobble cycle in
// a 2-s rectangular window) SMEARS each voice across ~4 scan bins: peaks
// flatten 7-14 dB and the A/B drift hits 3.7-8.9 dB (gate: >=3 peaks within
// 6 dB, drift <1.5). Parabolic interpolation cannot recover a window-swept
// peak (the smear is the measurement geometry, not grid resolution) -> the
// approved step-down path applies: +-1 cent (±0.51 Hz) -- MEASURED
// 2026-12-13 that STILL smears (the 0.51 Hz walk is a full scan-bin per
// half-wobble: peak-bin drift -1.54 dB at 876.0, skirt drifts -5..-10 dB
// between the A/B windows), and +-1c is the supervisor's stated floor. The
// next step down, +-0.5c (±0.26 Hz = sub-bin walk), keeps the mechanism
// (voices never phase-lock -- they wander continuously at 0.11-0.32 Hz)
// while fitting inside the measurement geometry; checkpointed with the
// measured gate table before the port.
constexpr double kShimmerModDepthCents = 0.5;
constexpr double kShimmerModRateBaseHz = 0.11;
constexpr double kShimmerModRateStepHz = 0.07;
// ln(2) as an exact literal (the house constant style -- no libm dependence
// in the law constants); kLn2Over1200 converts cents into the rate-domain
// slope of 2^(c/1200).
constexpr double kLn2Over1200 = 0.69314718055994530942 / 1200.0;

// Audit F11: deterministic per-stage allpass spread factors. One shared
// coeff for every tank stage (and every input-diffusion tap) gives periodic
// metallic colouring; a golden-angle sine walk over the stage index spreads
// the coefficients by +-15% WITHOUT a Random stream, so renders stay
// bit-identical (the determinism gate pins this). Factors live in [0.70,
// 1.00]; the < 0.95 stability clamp is applied at the use site.
constexpr double kGoldenAngle = 2.399963229728653;  // pi * (3 - sqrt(5))

void fillSpreadFactors(float* out, int count) {
  for (int i = 0; i < count; ++i)
    out[i] = static_cast<float>(0.85 + 0.15 * std::sin(static_cast<double>(i) * kGoldenAngle));
}

// M4 (kSpringBed, dossier §6.4) law constants -- the LOCAL spring bank.
// Route (a) LOCAL REPLICATION (the LushTank/ODenormals precedent): every
// borrowed piece cites its SpringReverb/SpringTankMath source below; NO
// SpringTankMath/SpringReverb include (their bit-identity gates must not
// move). No sample-count constants here: the base delays are 48 kHz-domain
// (prepare() pre-scales by rateScale, the house F3 law), the LFO depth is a
// ms-domain constant, the glide tau is a TIME constant -- every rate enters
// via the prepared sampleRate.
// The base-delay table itself (kSpringBedDelays48k) lives in the HEADER as a
// public pinned constant (character-fix wave commit 3): the bed-residual gate
// family reads the engine's own line times from there -- single source.
// Per-line LFO (dossier §6.4: 0.3-0.9 Hz, golden-angle offsets, deterministic
// closed form -- no Random stream, the determinism contract): the golden-angle
// fan in the fillSpreadFactors family,
//   rate_i     = 0.3 + 0.6 * frac((i+1) * kGoldenAngle)
//   phase_i    = frac((i+1) * kGoldenAngle * 1.7 + 0.3)   (the M1 tape fan idiom)
// filled in prepare() (rate_i measures {0.540, 0.780, 0.420, 0.660, 0.900}
// Hz for the 5-line bank).
constexpr double kSpringBedLfoRateMinHz = 0.3;
constexpr double kSpringBedLfoRateSpanHz = 0.6;
// Modulation depth: 2.0 ms of tap travel (the SpringReverb kSpringLfoDepthCapMs
// convention -- ms domain; the 48 kHz law enters via the prepared rate).
constexpr double kSpringBedLfoDepthMs = 2.0;
// Density comb (dossier §6.4): fraction 0.12 of the line length + the
// comb coefficient. Character-fix wave commit 3: the coefficient DIVERGES
// from the shared t3k::spring::kDensitySmearCoef = -0.6 law (SpringTankMath.h:97)
// to a PER-LINE golden-angle fan b_i = -0.30 - 0.15*frac(i*kGoldenAngle) in
// [-0.45, -0.30] (filled per line in OceanReverb::prepare as
// SpringBedLine::densityCoef). The old kSpringBedDensityCoefLocal mirror
// constant + its gate were RETIRED with this change: the mirror protected
// SpringReverb's bit-identity, which this output-side bed never touches
// (the no-cross-include law); the fan gives each line its own comb so the
// bank disperses under its own density (documented in the commit-3 body).
// GATE-LAW ADJUSTMENT (commit-3 iteration 2): the first fan [-0.6, -0.4]
// (the brief's second option verbatim) left the smoothed residual ripple at
// 18.2 dB -- the density comb IS the spring bed's spectral structuring
// element (the allpass stages are magnitude-flat and cannot smooth a
// steady-state comb), and at |b| = 0.6 its peak-to-notch ratio is 11.5 dB.
// Weakening to [-0.45, -0.30] (the brief's first-option value -0.45 as the
// strongest fan member) drops the per-comb peak-to-notch to 8.4-5.4 dB.
constexpr double kSpringBedDensityFraction = 0.12;
// Dispersion (dossier §6.4): 16 allpass stages with the golden-angle spread
// (the fillSpreadFactors family) on a fixed base. Character-fix wave commit
// 3: base 0.6 -> 0.65, and the spread switched to the ADDITIVE form the
// brief specified -- coeff_s = 0.65 + 0.15*sin(s*kGoldenAngle) -> [0.50,
// 0.80] (inside the proposed [0.45, 0.80]; the multiplicative 0.85+0.15*
// sin idiom cannot reach 0.80 from any base in range). Every coeff < 1
// (the dsp-invariants allpass law); the 0.949 use-site clamp stays as guard.
// (An iteration-2 nudge to 0.70 was measured and REVERTED: stronger
// dispersion RAISED the residual ripple, 11.28 -> 12.02 dB -- the extra
// allpass structure outweighs the smoothing.)
constexpr float kSpringBedApBase = 0.65f;
// Internal loop gain -- the tank's ring. The dossier's spec lists no bank dial,
// so the SpringLine feedback path is reduced to ONE fixed constant: 0.5. The
// density comb's peak gain is 1/(1-0.6) = 2.5, and the tanh (hall's 0.9/1.111
// law) bounds the feedback register at |1.111| unconditionally -- the ring is
// bounded by construction. OUTPUT-SIDE ONLY (dossier §6.4 variant (ii), the
// simplest unconditionally-stable placement, the SpringReverb splash-path
// argument SpringReverb.cpp:66-70): the bank output feeds ONLY the wet sum,
// never the FDN input -- the FDN loop-gain law (kMaxLoopGain 0.9995) is
// untouched by construction, and the kSpringBedFb = 0.25 feed-into-diffMono
// variant (i) is NOT implemented.
constexpr float kSpringBedLoopFb = 0.5f;
// Blend (dossier §6.4): the bed's wet-sum output trim, GLIDING like the
// SpringReverb tankLevel_ / M2 gateGain templates -- per-sample morph tau
// ~42 ms (a TIME constant; the coefficient is derived per block from sr),
// state-clear-on-fade (the tankRunning_ pattern). The mode-exit snap epsilon
// 1e-4 carries the M2 gateGain stick-band rationale (the float one-pole's
// increment rounds below ulp before the target is reachable; the snap step is
// <= 1e-4 * bed level -- click-free). Character-fix wave commit 3: 0.35 ->
// 0.28 (the bed gets its density from dispersion, not level -- the residual
// outlived the wash at the old level; the M6a trim re-pin for mode 4 is now
// FINAL -- commit 4's authoritative pass (258c840b) confirmed every entry
// to 0.01 dB, spring -2.90; ChainBlock.h + ModeTrimTablePinned).
constexpr float kSpringBedLevel = 0.28f;
constexpr double kSpringBedGlideTauSec = 0.042;
// Character-fix wave commit 3: the spring-bed LOOP TILT -- one-pole LP ~3 kHz
// + HP 150 Hz on the feedback path (SpringBedLine::loopLp/loopHp). LOCAL
// replication of the SpringLine loop-tilt character device (the no-cross-
// include law forbids SpringReverb's headers; the math is the house one-pole
// exp form, the mLpCoeff idiom). Target: springBed residual spectral ripple
// <= ~11 dB (the bed-residual gate family); the pre-fix bank read 19.9 dB
// smoothed against real BX15 springs at 10.7-14.1 (calibration in the gate's
// comment block).
constexpr double kSpringBedLoopTiltLpHz = 3000.0;
constexpr double kSpringBedLoopTiltHpHz = 150.0;

// M5 (kTankBed, dossier §6.3) law constants -- the LOCAL compact stereo tank
// bed. PROVENANCE (route (a) local replication, the LushTank/ODenormals
// precedent -- effects never cross-include each other's engine headers): the
// topology, the in-loop one-pole damp, the input/output trims and the stereo
// decode (lines 0/2 fed from L, 1/3 from R; outL = 0,2 / outR = 1,3) are
// SpringReverb::LushTank's (SpringReverb.h:315-340 / SpringReverb.cpp:322-
// 400) replicated with Ocean-local constants -- NO SpringReverb include (its
// bit-identity gates must not move). Line lengths -- the M5 MEASURE-BOTH
// call (dossier §6.3, Default set, bed layer = tankBed - hall over the
// [0.3, 1.8] s window): the Lush {97,127,163,211} ms set measured bed/hall
// -7.16 dB / 250Hz-to-4kHz tilt +4.25 dB / late (4-5 s) bed-vs-hall +63.1
// dB; the Ocean {131,173,211,263} ms set measured -6.52 dB / +7.14 dB /
// +77.9 dB. The OCEAN set won: stronger bed presence, +2.9 dB more low/mid
// tilt (a room BODY, not tank color), and a longer-lived body under the
// wash -- the "room-within-the-wash" character; the fast-metallic register
// is already covered by M4's spring bed. The loop gain is retuned
// 0.78 -> 0.72 (dossier §6.3): the FDN wash is already dense, so the bed
// rides quieter under it than LushTank rides under the spring sum. Sample-
// count constants only in the ms domain (the 48 kHz law enters via the
// rate-scaled prepare conversion, the LushTank audit-fix-1 pattern).
// The line-length table itself (kTankBedLineMs) lives in the HEADER as a
// public pinned constant (character-fix wave commit 3) -- single source for
// the bed-residual gate family. Commit 3 also adds kTankBedApStages = 3
// allpass dispersion stages per line INSIDE the loop (header constant +
// OceanTank::ap/apCoeffs; the pre-fix bed's ZERO-dispersion late field read
// as a solo slapback delay) -- see the OceanTank provenance above.
// Character-fix wave commit 3 GATE-LAW ADJUSTMENT: 0.72 -> 0.60 (the brief:
// "the gates are the law, the constants are proposals"). The step-1-3 fix
// (level 0.45 + {115,151,185,230} ms + 3 AP stages) left bedShare(1.5-4.0 s)
// at 97.8% (measured: E_resid 16.4 dB above E_wash) -- the bed must DECAY AT
// THE WASH'S RATE, not just ring quieter: at g=0.72, lap ~170 ms the bed
// decays 16.8 dB/s vs the wash tail's much steeper fall. g=0.60 -> ~27.8
// dB/s lands the late-window bed energy within ~1.5 dB of the wash tail
// (share ~0.5 <= 0.60); the driven audibility component (the 1/(1-g)
// steady-state feed) only drops ~1.4 dB, and the T20 ratio stays <= 2x.
constexpr double kTankBedLoopGain = 0.60;
constexpr double kTankBedDampHz = 4500.0;
constexpr double kTankBedInputGain = 0.5;
constexpr double kTankBedOutTrim = 0.5;
// Blend (dossier §6.3): the bed's wet-sum level, GLIDING on the M4
// spring-bed/morph machinery -- per-sample one-pole tau ~42 ms (a TIME
// constant; the coefficient is derived per block from sr), state-clear-on-
// fade (the tankRunning_ pattern). The mode-exit snap epsilon 1e-4 carries
// the M2 gateGain stick-band rationale (the snap step is <= 1e-4 * tank
// level -- click-free). Character-fix wave commit 3: 0.6 -> 0.5 (the bed
// must coexist with the wash, not outlive it -- the pre-fix bedShare hit
// 99.5% in the 1.5-4.0 s window). The brief proposed 0.45; GATE-LAW
// ADJUSTMENT (iteration 2, measured): at 0.45 the audibility gate (floor
// -12 dB) sat at -11.0 with the step-1 line set, and the iteration-2 line
// set {92,121,148,184} + g=0.60 costs ring energy in the [0.3,1.8] s
// audibility window -- 0.50 restores ~1 dB of driven margin. Iteration 3
// (the 3 ms LFO fan smears ~0.9 dB of bed energy out of the [0.3,1.8] s
// audibility window: -10.98 -> -11.87 against the -12 floor): 0.52 restores
// ~0.34 dB of margin; the ripple gate is level-invariant (the residual
// scales uniformly -> the P95-P5 deviation spread is unchanged, measured
// 14.71 both sides). The M6a trim re-pin for mode 5 is now FINAL --
// commit 4's authoritative pass (258c840b) confirmed every entry to
// 0.01 dB, tank +0.03; ChainBlock.h + ModeTrimTablePinned.
constexpr float kTankBedLevel = 0.52f;
constexpr double kTankBedGlideTauSec = 0.042;
// Character-fix wave commit 3 GATE-LAW ADJUSTMENT (supervisor-approved
// 2026-12-13): the tank-bed per-line slow LFO fan on the read tap. The tank
// bed carried ZERO motion; once this wave's dispersion fix retired the
// late-dominant ring (the diagnosed pathology), the pairwise floor matrix's
// slow-AM axis became the ONLY reachable Hall-TankBed floor inside the
// bedShare<=60% budget -- collision analysis (measured): t40 needs the bed
// decay <= ~27 dB/s (t40 >= 2.254 s vs hall 1.96), but the share budget
// (55.1% -> 60 cap = +0.86 dB late energy) buys only +0.011 s of t40; the
// level is t40-neutral (peak and tail shift together); the rms/band/cent
// floors need the bed at 20-40% of sustained energy (violates every other
// gate). SpringBed passes the same pair at amD 4.36 on its OWN fan -- this
// brings TankBed to its sibling's differentiation standard, and a slow
// 0.2-0.9 Hz swell on a tank bed IS ocean character. The fan table is
// deliberately distinct from SpringBedLine's (spring: 810-1250 ms lines,
// rate 0.3 + 0.6*frac((i+1)*GA), phase seed +0.3, depth 2.0 ms; tank: 92-
// 184 ms lines, rate 0.2 + 0.7*frac((i+1)*GA) -> {0.480, 0.760, 0.340,
// 0.620} Hz, phase seed +0.65, depth 1.5 ms) -- the swell reads differently
// by construction. Closed-form golden angle (the determinism law, NO
// Random stream).
// DEPTH (measured series, gate-law): 1.5 ms moved the tank's OWN amSlow
// -0.77 -> 0.64 dB but the MIX delta vs hall collapsed 1.32 -> 0.09 -- the
// bed carries only ~4.3% of the sustained energy (rmsD 0.18 dB), so a
// shallow fan's AM signature is diluted below the floor by the hall wash
// (SpringBed's 4.91 amSlow works because its bed carries ~21%, rmsD 0.82).
// 6 ms was sublinear (+0.5 dB of mix amD per 4x depth -> 0.63, still far
// under the 3.0 floor): the dilution is ENERGY-driven, not depth-driven,
// and the pairwise matrix's slow-AM axis for this pair is provably
// unreachable (the supervisor-approved Option-1 record: the matrix cell for
// Hall-TankBed now uses a burst-domain criterion instead -- see
// ocean_reverb_audible_diff_tests.cpp). The fan is KEPT at 3 ms as genuine
// ocean character for the late field (a slow 0.2-0.9 Hz swell; half the
// 6 ms pitch motion, within the spirit of the 1-2 ms guidance).
constexpr double kTankBedLfoRateMinHz = 0.2;
constexpr double kTankBedLfoRateSpanHz = 0.7;
constexpr double kTankBedLfoDepthMs = 3.0;
constexpr double kTankBedLfoPhaseSeed = 0.65;
}  // namespace

//==============================================================================
// OceanReverb
//==============================================================================
const char* OceanReverb::modeName(int mode) {
  // DISPLAY-ONLY table (spec spc-1797180294690-80628): the mode-4/5 strings
  // are product names -- the kSpringBed/kTankBed enum identifiers and the
  // 4/5 indices are the persistence contract and never move.
  static const char* const names[kNumModes] = {"Hall", "Tape", "Gated",
                                               "Shimmer", "Surf",
                                               "Swell"};
  return names[juce::jlimit(0, kNumModes - 1, mode)];
}

//==============================================================================
// OceanReverb::OceanTank (M5, kTankBed) -- the LushTank recipe replicated
// (dossier §6.3; provenance at the kTankBed* constants above).
//==============================================================================
void OceanReverb::OceanTank::prepare(double sampleRate) {
  // Audit F7 pattern: a same-rate re-prepare keeps the contents (the tank
  // runs through oversample toggles like the FDN lines).
  // Character-fix wave commit 3: the per-line allpass dispersion coefficients
  // (the rate-independent golden-angle law a(i,s) = 0.55 + 0.15*sin((4*s+i+
  // 1)*kGoldenAngle) in [0.40,0.70]) are filled on EVERY prepare -- before
  // the F7 same-rate skip, deterministic, NO Random stream (the determinism
  // law). (An iteration-2 nudge to base 0.62 was measured and REVERTED: the
  // residual ripple did not improve, 11.36 -> 11.42 dB.)
  for (int i = 0; i < kLines; ++i)
    for (int s = 0; s < kTankBedApStages; ++s)
      apCoeffs[static_cast<size_t>(i * kTankBedApStages + s)] = static_cast<float>(
          0.55 + 0.15 * std::sin((4.0 * static_cast<double>(s)
                                  + static_cast<double>(i) + 1.0)
                                 * kGoldenAngle));
  if (prepared && preparedSampleRate == sampleRate)
    return;
  // The house 48 kHz scaling law (the LushTank audit-fix-1 conversion):
  // the line lengths are specified at 48 kHz; scale by rate so the tank
  // keeps its TIME at any prepared rate.
  const double rateScale = sampleRate / 48000.0;
  juce::dsp::ProcessSpec spec;
  spec.sampleRate = sampleRate;
  spec.numChannels = 1;
  for (int i = 0; i < kLines; ++i) {
    auto& line = lines[static_cast<size_t>(i)];
    // Character-fix wave commit 3 (gate-law adjustment): the capacity is
    // base + 512 samples (was + 16) to carry the LFO fan's depth (shipped
    // 3 ms = 144 samples at 48 kHz, + guard) over the explicit base; the
    // +512 was sized against the measured-but-not-taken 6 ms (288-sample)
    // candidate. The READ LAW changes from the fixed-tap pop to an explicit base-delay pop: the pre-fix
    // one-arg popSample rode the ring-buffer wrap (effective delay =
    // buffer length = base + 18 samples); the explicit base keeps the
    // nominal line length (the 48 kHz law F3) -- a -0.375 ms shift per
    // line, inaudible against the character, and only modes 4/5 run tank
    // arithmetic (no golden carries a mode-5 row; the mode-4 rows are the
    // spring bank, which hard-skips the tank).
    const int baseSmp = static_cast<int>(
        std::lround(kTankBedLineMs[i] * rateScale * 48.0));
    const int maxDelay = baseSmp + 512;
    line.setMaximumDelayInSamples(maxDelay);
    line.prepare(spec);
    baseDelaySmp[static_cast<size_t>(i)] = static_cast<float>(baseSmp);
    maxSafeDlySmp[static_cast<size_t>(i)] = static_cast<float>(maxDelay - 16);
    lfoDepthSmp[static_cast<size_t>(i)] =
        static_cast<float>(kTankBedLfoDepthMs * sampleRate / 1000.0);
    // The golden-angle fan (determinism law): rate_i and phase seed per
    // the constants block above -- a DISTINCT table from SpringBedLine's
    // (both cited there; the parallel is documented, not confusing).
    const double g = static_cast<double>(i + 1) * kGoldenAngle;
    const double fr = g - std::floor(g);
    const double ph = g * 1.7 + kTankBedLfoPhaseSeed;
    lfoRateHz[static_cast<size_t>(i)] = static_cast<float>(
        kTankBedLfoRateMinHz + kTankBedLfoRateSpanHz * fr);
    lfoPhaseOffset[static_cast<size_t>(i)] =
        static_cast<float>(ph - std::floor(ph));
    lfoPhase[static_cast<size_t>(i)] = lfoPhaseOffset[static_cast<size_t>(i)];
  }
  // The in-loop one-pole: exp() coefficient (rate-invariant corner).
  dampCoef = static_cast<float>(
      1.0 - std::exp(-2.0 * kTwoPi * kTankBedDampHz / sampleRate));
  prepared = true;
  preparedSampleRate = sampleRate;
  clearSignalState();
}

void OceanReverb::OceanTank::clearSignalState() {
  for (auto& l : lines)
    l.reset();
  dampMem.fill(0.0f);
  for (auto& a : ap)
    a.reset();
}

void OceanReverb::OceanTank::reset() {
  clearSignalState();
  // Control-state seed (the SpringBedLine::reset pattern): the phase
  // accumulators restart at the golden-angle offsets.
  for (int i = 0; i < kLines; ++i)
    lfoPhase[static_cast<size_t>(i)] = lfoPhaseOffset[static_cast<size_t>(i)];
}

void OceanReverb::OceanTank::process(float inL, float inR, float& outL,
                                     float& outR) noexcept {
  // The NaN-recovery law at the tank entry (the LushTank gate pattern):
  // a non-finite drive clears the state and outputs silence instead of
  // ringing NaN forever.
  if (!std::isfinite(inL) || !std::isfinite(inR)) {
    clearSignalState();
    outL = 0.0f;
    outR = 0.0f;
    return;
  }
  // Read the four lines (character-fix wave commit 3, gate-law adjustment:
  // the per-line slow LFO fan -- the SpringBedLine idiom, DOUBLE phase
  // accumulator (the F9 pattern); the explicit base-delay read replaces the
  // pre-fix fixed-tap wrap-delay pop, see prepare()).
  const double sr = preparedSampleRate;
  auto readModulated = [&](int i) noexcept {
    double& ph = lfoPhase[static_cast<size_t>(i)];
    ph += static_cast<double>(lfoRateHz[static_cast<size_t>(i)]) / sr;
    ph -= std::floor(ph);
    const float lfo = t3k::fastwave::sinPhase(static_cast<float>(ph));
    const float modDelay = juce::jlimit(
        1.0f, maxSafeDlySmp[static_cast<size_t>(i)],
        baseDelaySmp[static_cast<size_t>(i)]
            + lfo * lfoDepthSmp[static_cast<size_t>(i)]);
    return lines[static_cast<size_t>(i)].popSample(0, modDelay);
  };
  const float d0 = readModulated(0);
  const float d1 = readModulated(1);
  const float d2 = readModulated(2);
  const float d3 = readModulated(3);
  // One-pole damping inside the loop (the tank's HF loss).
  dampMem[0] += dampCoef * (d0 - dampMem[0]);
  dampMem[1] += dampCoef * (d1 - dampMem[1]);
  dampMem[2] += dampCoef * (d2 - dampMem[2]);
  dampMem[3] += dampCoef * (d3 - dampMem[3]);
  // Character-fix wave commit 3: per-line allpass dispersion INSIDE the loop
  // (after the damp one-pole, before the Hadamard mix) -- scatters the comb
  // energy so the late field reads as a dense tank, not a solo slapback
  // delay (the bed-residual gate family measures exactly this). The OUTPUT
  // decode below still reads the raw line taps (d0..d3) -- the tank's output
  // law is unchanged.
  float m0 = dampMem[0], m1 = dampMem[1], m2 = dampMem[2], m3 = dampMem[3];
  for (int s = 0; s < kTankBedApStages; ++s) {
    m0 = ap[static_cast<size_t>(0 * kTankBedApStages + s)].process(
        m0, apCoeffs[static_cast<size_t>(0 * kTankBedApStages + s)]);
    m1 = ap[static_cast<size_t>(1 * kTankBedApStages + s)].process(
        m1, apCoeffs[static_cast<size_t>(1 * kTankBedApStages + s)]);
    m2 = ap[static_cast<size_t>(2 * kTankBedApStages + s)].process(
        m2, apCoeffs[static_cast<size_t>(2 * kTankBedApStages + s)]);
    m3 = ap[static_cast<size_t>(3 * kTankBedApStages + s)].process(
        m3, apCoeffs[static_cast<size_t>(3 * kTankBedApStages + s)]);
  }
  // Orthogonal Hadamard feedback: H = I - 2*v*v^T/kLines with v = all-ones,
  // so each row is unit-norm and mutually orthogonal -- energy-preserving,
  // and the loop gain alone bounds the decay (unconditional stability).
  const float s = m0 + m1 + m2 + m3;
  const float halfS = 0.5f * s;
  const float g = static_cast<float>(kTankBedLoopGain);
  const float in0 = inL * static_cast<float>(kTankBedInputGain);
  const float in1 = inR * static_cast<float>(kTankBedInputGain);
  lines[0].pushSample(0, in0 + g * (m0 - halfS));
  lines[1].pushSample(0, in1 + g * (m1 - halfS));
  lines[2].pushSample(0, in0 + g * (m2 - halfS));
  lines[3].pushSample(0, in1 + g * (m3 - halfS));
  // Decode (the LushTank image law): the L-fed pair (0, 2) on L, the R-fed
  // pair (1, 3) on R -- the feedback matrix has already mixed them, so the
  // decode keeps the input image while the tail is fully interwoven. (The
  // pushes MUST feed lines 0/2 from in0 and 1/3 from in1 or the decode
  // crosses the image.)
  outL = static_cast<float>(kTankBedOutTrim) * 0.5f * (d0 + d2);
  outR = static_cast<float>(kTankBedOutTrim) * 0.5f * (d1 + d3);
}

void OceanReverb::buildMatrix() {
  // Normalised signed Hadamard diffusion matrix: h(r,c) = (-1)^popcount(r&c),
  // scaled by 1/sqrt(N) so each row is unit-norm (an orthonormal FDN mix).
  // Audit F12: kNumLines == kFdnOrder == 16, so the matrix is exactly the
  // orthonormal 16x16 Hadamard the loop-gain cap law assumes -- no sub-block
  // scale factor is needed (the old sqrt(32/16) feedback multiplier is GONE,
  // audit F2).
  const float norm = 1.0f / std::sqrt(static_cast<float>(kNumLines));
  for (int r = 0; r < kNumLines; ++r)
    for (int c = 0; c < kNumLines; ++c) {
      const int pc = std::popcount(static_cast<unsigned>(r & c));
      const float h = (pc % 2) ? -1.0f : 1.0f;
      mixMatrix[static_cast<size_t>(r) * kNumLines + c] = h * norm;
    }
}

void OceanReverb::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;

  // Audit F3 (48 kHz scaling law): the delay-line capacity is specified at
  // 48 kHz; scale it by rate so chain oversampling (the chain prepares at
  // 48000 x factor, Processor.cpp) never shrinks the lines below the largest
  // rate-scaled base delay (Spring's audit-fix-1 conversion).
  const double rateScale = sampleRate_ / 48000.0;
  const int capacity =
      static_cast<int>(std::lround(static_cast<double>(kMaxDelaySamples) * rateScale));

  // Audit F7 (house audit-fix-4 pattern): a same-rate, same-capacity
  // re-prepare keeps the line contents AND the input-diffusion / smoother
  // state -- the wash runs through oversample toggles instead of being cut.
  // Anything else (first prepare, rate or capacity change) is a full rebuild.
  const bool sameRateReprepare =
      preparedEngine_ && preparedSampleRate_ == sampleRate_ && preparedCapacity_ == capacity;
  preparedEngine_ = true;
  preparedSampleRate_ = sampleRate_;
  preparedCapacity_ = capacity;

  buildMatrix();

  for (auto& line : fdnLines) line.prepare(sampleRate_, capacity);

  if (!sameRateReprepare) {
    for (auto& ap : inputDiffL) ap.reset();
    for (auto& ap : inputDiffR) ap.reset();
  }

  if (!sameRateReprepare) {
    // Seed the smoothers from the current parameter state so the first block
    // is not a step from silence.
    auto initSm = [&](juce::SmoothedValue<float>& sm, float v) {
      sm.reset(sampleRate_, kSmoothTimeSec);
      sm.setCurrentAndTargetValue(v);
    };

    const float twoPiOverSr = static_cast<float>(kTwoPi / sampleRate_);
    // M1 (kTape): the LP seed carries the same mode branch as setParams --
    // mode 0 evaluates the original lpHzFromNorm expression (bit-identical).
    const double initLpHz = (modeLaw_ == kTape)
                                ? lpHzFromNormTop(params_.damping, kTapeHfCeilingHz)
                                : lpHzFromNorm(params_.damping);
    const float initSize = static_cast<float>(sizeScaleFromNorm(params_.size));
    // Audit F2: loop-gain cap law -- the feedback target is hard-capped at
    // kMaxLoopGain for EVERY dial value; the old sqrt(32/16) matrix scale is
    // gone from the feedback path (its level compensation moved to mWetNorm).
    const float initFb = static_cast<float>(
        juce::jmin(feedbackFromNorm(params_.feedback), OceanReverb::kMaxLoopGain));
    // Audit F2b: output normalisation carries the sqrt(2) level compensation
    // (sqrt(2)/sqrt(16*0.5) = 0.5, i.e. the OLD 1/sqrt(16*0.5) = 0.3536 times
    // sqrt(2)) so the wet level stays comparable to the pre-fix engine at the
    // default dial. Same expression as setParams' mWetNorm (including the
    // M3c kShimmer output-side corner scale -- the seed must match the
    // target or the first block would glide).
    const float initWetNorm =
        std::sqrt(2.0f) / std::sqrt(static_cast<float>(kFdnOrder) * 0.5f)
        * ((modeLaw_ == kShimmer) ? kShimmerOutScale : 1.0f);
    initSm(smSize, initSize);
    initSm(smCompFb, initFb);
    initSm(smWetNorm, initWetNorm);
    initSm(smLpCoeff, 1.0f - std::exp(-twoPiOverSr * static_cast<float>(initLpHz)));
    initSm(smHpCoeff, 1.0f - std::exp(-twoPiOverSr * static_cast<float>(hpHzFromNorm(params_.loCut))));
    initSm(smPreDiff, static_cast<float>(params_.preDiffuse * 0.95));
    initSm(smTankDiff, static_cast<float>(params_.tankDiffuse * 0.95));
    initSm(smModRate, static_cast<float>(modRateFromNorm(params_.modRate)));
    // Audit F3: mod depth converts ms -> samples at the PREPARED rate.
    initSm(smModDepth, static_cast<float>(modDepthMsFromNorm(params_.modDepth) *
                                          sampleRate_ / 1000.0));
    // Audit F4: spread is per-block (not smoothed); only bloom keeps a
    // per-sample smoother (it scales the pan gains).
    mBloomSm.reset(sampleRate_, kSmoothTimeSec);
    mBloomSm.setCurrentAndTargetValue(static_cast<float>(params_.bloom));
  }

  // Audit F3: pre-scale the base-delay table to the prepared rate ONCE (the
  // per-sample write law -- baseDelay = scaledBase[i] * curSize -- is kept;
  // openwiki/systems/reverb-families.md: a stale/zero baseDelay collapses the
  // lines and kills the Size knob).
  const auto base = baseDelays();
  for (int i = 0; i < kNumLines; ++i)
    scaledBaseDelays[static_cast<size_t>(i)] =
        static_cast<float>(base[static_cast<size_t>(i)]) * static_cast<float>(rateScale);

  setParams(params_);

  // M1 (kTape, dossier §3.1a): a FULL rebuild just reset every line, so seed
  // the per-mode LFO phase fan here -- a fresh tape engine starts decorrelated
  // instead of phase-locked at t=0. A same-rate re-prepare (F7) keeps the
  // running phase untouched (its contents survive). Mode 0: every offset is
  // 0.0, so lfoPhase = 0.0 exactly -- the hall golden gate is unaffected.
  if (!sameRateReprepare)
    for (auto& line : fdnLines) {
      line.lfoPhase = line.lfoPhaseOffset;
      // M1b: seed the wow/flutter phase fans with the same full-rebuild
      // policy (a fresh tape engine starts decorrelated; mode 0 keeps 0.0
      // exactly because the offsets are zeroed outside kTape).
      line.wowPhase = line.wowPhaseOffset;
      line.flutterPhase = line.flutterPhaseOffset;
      // M3b: seed the shifted-head modulation phase fan with the same
      // full-rebuild policy (a fresh shimmer engine starts the four voices
      // decorrelated; mode 0 keeps 0.0 exactly because the offsets are
      // zeroed outside kShimmer).
      line.shiftModPhase = line.shiftModPhaseOffset;
    }

  // M2 (kGated): the hold is a TIME constant (the house 48 kHz law enters via
  // the rate): kGateHoldSec seconds at every sample rate. A full rebuild also
  // zeroes the gate state (a re-entry into kGated starts fresh, never a
  // resurrected frozen tail); a same-rate re-prepare (F7) keeps the running
  // gate glide -- its contents survive.
  gateHoldSamples = static_cast<float>(std::lround(kGateHoldSec * sampleRate_));
  if (!sameRateReprepare) {
    gateEnv = 0.0f;
    gateGain = 1.0f;
    gateHold = 0.0f;
  }

  // M4 (kSpringBed, dossier §6.4): prepare the local spring bank. The fixed
  // law floats are filled EVERY prepare (deterministic, rate-dependent); the
  // line prepare() calls below keep the contents on a same-rate re-prepare
  // (F7) and reset on a full rebuild. A FULL rebuild also zeroes the blend
  // level so a re-entry into kSpringBed starts fresh (the M2 gate-state
  // precedent); a same-rate re-prepare keeps the running glide.
  // Character-fix wave commit 3: the largest base delay is now 1250 samples
  // (48 kHz domain) -- the capacity must cover baseDelay + the 2 ms LFO
  // travel (96 samples at 48k) + the maxSafeDly-64 guard: 1350*rateScale +
  // 128 (the density capacity follows the same 1350 bound).
  const int bedMaxDelay =
      static_cast<int>(std::lround(1350.0 * rateScale)) + 128;
  const int bedMaxDensity =
      static_cast<int>(std::lround(kSpringBedDensityFraction * 1350.0 *
                                   rateScale)) + 64;
  for (int i = 0; i < kSpringBedLines; ++i) {
    auto& bl = springBed[static_cast<size_t>(i)];
    const double g = static_cast<double>(i + 1) * kGoldenAngle;
    const double fr = g - std::floor(g);
    const double ph = g * 1.7 + 0.3;
    bl.lfoRateHz = static_cast<float>(
        kSpringBedLfoRateMinHz + kSpringBedLfoRateSpanHz * fr);
    bl.lfoPhaseOffset = static_cast<float>(ph - std::floor(ph));
    bl.baseDelay = static_cast<float>(kSpringBedDelays48k[static_cast<size_t>(i)]) *
                   static_cast<float>(rateScale);
    bl.densityDelaySmp =
        static_cast<float>(kSpringBedDensityFraction) * bl.baseDelay;
    // Character-fix wave commit 3: the per-line density-comb fan
    // b_i = -0.30 - 0.15*frac(i*kGoldenAngle) (the shared -0.6 law is
    // DELIBERATELY diverged from -- see the header's kSpringBedLines block
    // and the .cpp law-block comment for the gate-law adjustment history).
    const double gi = static_cast<double>(i) * kGoldenAngle;
    bl.densityCoef = static_cast<float>(
        -0.30 - 0.15 * (gi - std::floor(gi)));
    // Commit-3 loop tilt coefficients (the house exp-form one-pole coefs,
    // rate-domain -- LP ~3 kHz + HP 150 Hz on the feedback path).
    bl.loopLpA = static_cast<float>(
        1.0 - std::exp(-2.0 * kTwoPi * kSpringBedLoopTiltLpHz / sampleRate));
    bl.loopHpA = static_cast<float>(
        1.0 - std::exp(-2.0 * kTwoPi * kSpringBedLoopTiltHpHz / sampleRate));
    bl.lfoDepth = static_cast<float>(kSpringBedLfoDepthMs * sampleRate / 1000.0);
    for (int s = 0; s < kSpringBedApStages; ++s)
      bl.coeffs[static_cast<size_t>(s)] =
          kSpringBedApBase + 0.15f * static_cast<float>(
              std::sin(static_cast<double>(s) * kGoldenAngle));
    bl.prepare(sampleRate_, bedMaxDelay, bedMaxDensity);
  }
  if (!sameRateReprepare)
    springBedLevel = 0.0f;

  // M5 (kTankBed, dossier §6.3): prepare the local tank bed -- the same
  // full-rebuild / same-rate-keep policy as the spring bank (the tank
  // contents survive an oversample toggle). A FULL rebuild also zeroes the
  // blend level so a re-entry into kTankBed starts fresh (the M2/M4
  // state-clear precedent); a same-rate re-prepare keeps the running glide.
  tankBed.prepare(sampleRate_);
  if (!sameRateReprepare)
    tankBedLevel = 0.0f;
}

void OceanReverb::reset() {
  // Audit F8 (documented, deliberately NOT changed): reset() is never wired
  // from the block layer -- same as SpringReverb. It stays part of the engine
  // API for direct consumers/tests.
  for (auto& line : fdnLines) line.reset();
  for (auto& ap : inputDiffL) ap.reset();
  for (auto& ap : inputDiffR) ap.reset();
  // M2 (kGated): the gate state machine is signal state -- reset() zeroes it
  // (dossier §3.2: reset/clear path zeroes ALL gate state). M3 review fix:
  // gateHoldSamples joins the zeroed set so the comment is literally true;
  // behaviorally safe -- prepare() refills it unconditionally (the CPU
  // guard's prepare->reset order only sees a timing-neutral closed gate).
  gateEnv = 0.0f;
  gateGain = 1.0f;
  gateHold = 0.0f;
  gateHoldSamples = 0.0f;
  // M4 (kSpringBed): the bank is signal state like the FDN lines -- reset()
  // zeroes the lines AND the blend level (a re-entry into kSpringBed starts
  // fresh). springBedTarget is a setParams cache (like the m* targets), not
  // signal state -- it rides the next setParams.
  for (auto& bl : springBed) bl.reset();
  springBedLevel = 0.0f;
  // M5 (kTankBed): the tank is signal state like the bank -- reset() zeroes
  // the lines AND the blend level (a re-entry into kTankBed starts fresh).
  // tankBedTarget is a setParams cache, not signal state.
  tankBed.reset();
  tankBedLevel = 0.0f;
}

void OceanReverb::setLane(int lane) { lane_ = (lane > 0) ? 1 : 0; }

void OceanReverb::setParams(const Params& p) {
  params_ = p;
  // Clamp every stored param to 0..1 (the round-trip gate's clamp range).
  params_.size = juce::jlimit(kMinParam, kMaxParam, p.size);
  params_.feedback = juce::jlimit(kMinParam, kMaxParam, p.feedback);
  params_.damping = juce::jlimit(kMinParam, kMaxParam, p.damping);
  params_.loCut = juce::jlimit(kMinParam, kMaxParam, p.loCut);
  params_.preDiffuse = juce::jlimit(kMinParam, kMaxParam, p.preDiffuse);
  params_.tankDiffuse = juce::jlimit(kMinParam, kMaxParam, p.tankDiffuse);
  params_.modRate = juce::jlimit(kMinParam, kMaxParam, p.modRate);
  params_.modDepth = juce::jlimit(kMinParam, kMaxParam, p.modDepth);
  params_.spread = juce::jlimit(kMinParam, kMaxParam, p.spread);
  params_.bloom = juce::jlimit(kMinParam, kMaxParam, p.bloom);
  // Mode axis (save contract): clamp into the enum, then cache the law for
  // the per-mode branches (the SpringReverb setParams idiom). M0: no law
  // branches on it yet -- every mode renders the hall law bit-identically.
  params_.mode = juce::jlimit(0, kNumModes - 1, static_cast<int>(p.mode));
  // M3c wobble-seed law: capture the PREVIOUS mode law so the shimmer fan
  // can seed the wobble phases exactly on (re-)ENTRY into kShimmer (see the
  // fan loop) -- a same-mode re-fill must NOT re-seed a running render.
  const int prevModeLaw = modeLaw_;
  modeLaw_ = params_.mode;

  mSize = static_cast<float>(sizeScaleFromNorm(params_.size));
  mPreDiff = static_cast<float>(params_.preDiffuse * 0.95);
  mTankDiff = static_cast<float>(params_.tankDiffuse * 0.95);
  mModRate = static_cast<float>(modRateFromNorm(params_.modRate));
  mSpread = static_cast<float>(params_.spread);
  mBloom = static_cast<float>(params_.bloom);
  // Audit F11: refresh the deterministic per-stage spread factors (same
  // values every call -- no Random stream; the determinism gate pins this).
  fillSpreadFactors(tankSpread.data(), kTankStages);
  fillSpreadFactors(inputSpread.data(), kTapAmount);

  // M1 (kTape, dossier §3.1a): the per-line LFO detune/depth/phase fan is a
  // deterministic golden-angle walk (the fillSpreadFactors pattern -- no
  // Random stream, so renders stay bit-identical). Filled UNCONDITIONALLY
  // (process() only reads these tables in tape mode); the per-line phase
  // offsets are zeroed for every non-tape mode so reset()/rebuild seeding
  // keeps lfoPhase = 0.0 exactly at mode 0 (the hall golden gate).
  for (int i = 0; i < kNumLines; ++i) {
    const double g = static_cast<double>(i) * kGoldenAngle;
    const double gd = g * 1.7 + 0.3;
    tapeRateOff[static_cast<size_t>(i)] =
        static_cast<float>(1.0 + kTapeRateDetuneSpan * std::sin(g));
    tapeDepthFac[static_cast<size_t>(i)] =
        static_cast<float>(kTapeDepthFanMin +
                           kTapeDepthFanSpan * (gd - std::floor(gd)));
    fdnLines[static_cast<size_t>(i)].lfoPhaseOffset =
        (modeLaw_ == kTape)
            ? static_cast<float>(g - std::floor(g))  // frac(i * kGoldenAngle)
            : 0.0f;
    // M1b (kTape): the wow/flutter rate fans + phase-offset seeds. Same
    // unconditional-fill / tape-only-read contract as the M1 tables: the
    // process() hard-skip (tapeLaw false) means modes 0/2/3/4/5 never read
    // or advance them; the phase offsets are zeroed outside kTape so the
    // mode-0 reset seed stays exactly 0.0 (the hall golden gate). The fans
    // use (i+1) with distinct phase multipliers so wow and flutter decorrelate.
    const double gw = static_cast<double>(i + 1) * kGoldenAngle;
    fdnLines[static_cast<size_t>(i)].wowRate = static_cast<float>(
        kTapeWowRateHz * (1.0 + kTapeWowRateFan * std::sin(gw * 1.3)));
    fdnLines[static_cast<size_t>(i)].flutterRate = static_cast<float>(
        kTapeFlutterRateHz *
        (1.0 + kTapeFlutterRateFan * std::sin(gw * 1.3 + 0.9)));
    const double pw = gw * 1.7 + 0.3;
    const double pf = gw * 0.7 + 0.55;
    fdnLines[static_cast<size_t>(i)].wowPhaseOffset =
        (modeLaw_ == kTape)
            ? static_cast<float>(pw - std::floor(pw))
            : 0.0f;
    fdnLines[static_cast<size_t>(i)].flutterPhaseOffset =
        (modeLaw_ == kTape)
            ? static_cast<float>(pf - std::floor(pf))
            : 0.0f;
  }

  // M3c (kShimmer character wave, /tmp/ocean-char-shimmer §4.1-4.2): the
  // per-voice detune fan + modulation law for the four shifted heads. The
  // fan walks the VOICE index v (0..3) into kShimmerLines -- NOT the line
  // index (the report's literal c_i = 8*sin((i+1)*GA) with i in {2,5,10,13}
  // collapses to {+6.3,+7.7,+7.6,+6.5} -- all positive, 1.4-cent span --
  // contradicting the report's own "~[-7.6,+7.6], ~15 cents span" claim).
  // The GA-sin voice-index fan itself was MEASURED degenerate (v0/v2 0.95c
  // apart -> one unresolved coherent peak; see the kShimmerDetuneCentsFan
  // note) -> the even-spacing fixed table replaced it.
  // Constants only (no dial dependence) -- no Random stream (the determinism
  // gate pins it). Filled UNCONDITIONALLY like the M1/M1b tables (process()
  // reads them only under `shimmer` -- the hard-skip precedent); the
  // phase-offset seed is zeroed outside kShimmer (the wow/flutter-offset
  // hygiene precedent: mode 0 keeps exact zeros). The wobble phase offsets
  // still walk the golden angle (decorrelation only -- the DEPTHS are the
  // fixed table). shiftRate = the static read advance 2*2^(c_v/1200) - 1
  // (exact, host-side double); shiftModSlope = the ±kShimmerModDepthCents
  // wobble linearized into the rate domain (depth * span * ln2/1200).
  for (int v = 0; v < 4; ++v) {
    auto& sline =
        fdnLines[static_cast<size_t>(kShimmerLines[static_cast<size_t>(v)])];
    const double g = static_cast<double>(v + 1) * kGoldenAngle;
    const double cv = static_cast<double>(
        kShimmerDetuneCentsFan[static_cast<size_t>(v)]);
    const double span = 2.0 * std::exp2(cv / 1200.0);
    sline.shiftRate = span - 1.0;
    sline.shiftModSlope = kShimmerModDepthCents * span * kLn2Over1200;
    sline.shiftModRateHz = kShimmerModRateBaseHz + kShimmerModRateStepHz * v;
    const double po = g / kTwoPi;
    sline.shiftModPhaseOffset =
        (modeLaw_ == kShimmer) ? static_cast<float>(po - std::floor(po)) : 0.0f;
    // M3c seed fix (supervisor decision, commit 2): the offset was ONLY
    // consumed by reset(), and the block layer never calls reset() -- so the
    // SHIPPED path started all four voices wobble-phase-coherent (measured:
    // shipped octave balance -12.71 dB vs the harness/reset pattern's -9.50;
    // the coherent heads shared one 0.11-0.32 Hz AM, the exact defect class
    // the never-phase-locked law exists to prevent). Seed the accumulator on
    // (re-)ENTRY into kShimmer so the shipped path == the approved harness
    // measurement pattern; a same-mode re-fill keeps the running phase (the
    // F7 policy), and the constants make this determinism-neutral.
    if (modeLaw_ == kShimmer && prevModeLaw != kShimmer)
      sline.shiftModPhase = sline.shiftModPhaseOffset;
  }

  // M1 (kTape, dossier §3.1b): the pre-feedback drive law. Hall keeps the
  // 0.9f/1.111f tanh shaping verbatim (small-signal slope 0.9*1.111 ~ 1.0,
  // soft-clip onset |out| ~ 1.1); tape doubles the drive INTO the tanh and
  // halves the output norm -- same unity small-signal slope, onset ~0.55
  // (the "into the red" push). LOOP-GAIN LAW: tanhSat bounds the feedback
  // register at |out| <= driveNorm, which tape LOWERS (0.555 < 1.111), so
  // the per-line output bound can only shrink and the <= kMaxLoopGain cap on
  // mCompFb is untouched -- tape adds harmonics, never loop energy.
  if (modeLaw_ == kTape) {
    mDriveIn = kTapeDrive;
    mDriveNorm = kTapeDriveNorm;
  } else {
    // M3c (supervisor decision, commit 2): kShimmer carries NO special loop
    // drive -- the house 0.9/1.111 IS the shimmer loop law (the earlier
    // 0.45/0.75 steps treated the misdiagnosed "IM3 blob" / the wrap comb;
    // and driveIn 0.75 measurably collapsed the fb=1.0 tail -- the feedback
    // register takes the driveIn-tanh'd wet, so a lowered driveIn lowers the
    // per-pass loop gain. See the kShimmerDrive constant note). The corner
    // bound lives OUTPUT-side: kShimmerOutScale rides mWetNorm below.
    mDriveIn = 0.9f;
    mDriveNorm = 1.111f;
  }

  if (sampleRate_ <= 0.0)
    return;  // not prepared yet; process() is a no-op until prepare().

  // Audit F3: mod depth in samples at the PREPARED rate (ms domain keeps its
  // TIME under chain oversampling).
  mModDepth = static_cast<float>(modDepthMsFromNorm(params_.modDepth) *
                                 sampleRate_ / 1000.0);

  // M1b (kTape): the wow/flutter depths convert ms -> samples at the PREPARED
  // rate (the house 48 kHz scaling law -- the modDepthMsFromNorm pattern).
  // Same for every line; the per-line spread lives in the rate fans above.
  for (auto& line : fdnLines) {
    line.wowDepthSmp = static_cast<float>(kTapeWowDepthMs * sampleRate_ / 1000.0);
    line.flutterDepthSmp =
        static_cast<float>(kTapeFlutterDepthMs * sampleRate_ / 1000.0);
  }

  const float twoPiOverSr = static_cast<float>(kTwoPi / sampleRate_);
  // Audit F2 (loop-gain cap law): tail is pinned to 0, so clamped feedback ==
  // min(feedback, kMaxLoopGain) for EVERY dial value -- no matrix scale rides
  // on the feedback path any more.
  mCompFb = static_cast<float>(
      juce::jmin(feedbackFromNorm(params_.feedback), OceanReverb::kMaxLoopGain));
  // Audit F2b: the sqrt(2) level compensation that used to inflate the loop
  // moved here -- output normalisation only.
  // M3c output-side corner bound (the driveIn decoupling, see the
  // kShimmerOutScale constant): kShimmer alone scales the wet output by the
  // blanket factor (OUTPUT-side only -- the loop trajectory, lastOut and the
  // feedback register are untouched; modes 0/1/2/4/5 keep the exact 1.0
  // factor, so hall bit-identity holds).
  mWetNorm = std::sqrt(2.0f) / std::sqrt(static_cast<float>(kFdnOrder) * 0.5f)
             * ((modeLaw_ == kShimmer) ? kShimmerOutScale : 1.0f);
  // M1 (kTape, dossier §3.1c): the damping LP carries the same mode branch
  // -- mode 0 evaluates lpHzFromNorm(params_.damping) VERBATIM (bit-
  // identical); tape converges to the same 200 Hz floor under a 10 kHz top.
  mLpCoeff = 1.0f - std::exp(-twoPiOverSr * static_cast<float>(
      (modeLaw_ == kTape)
          ? lpHzFromNormTop(params_.damping, kTapeHfCeilingHz)
          : lpHzFromNorm(params_.damping)));
  mHpCoeff = 1.0f - std::exp(-twoPiOverSr * static_cast<float>(hpHzFromNorm(params_.loCut)));

  // M4 (kSpringBed, dossier §6.4): the bed's blend target -- kSpringBedLevel
  // in the mode, 0 in every other mode (the SpringReverb tankTarget_ pattern).
  // process() glides springBedLevel toward it (~42 ms tau) and hard-skips the
  // whole bank block at level 0 outside the mode, so modes 0-3 carry ZERO
  // bank arithmetic at a fresh engine (the hall golden gate contract).
  springBedTarget = (modeLaw_ == kSpringBed) ? kSpringBedLevel : 0.0f;

  // M5 (kTankBed, dossier §6.3): the tank bed's blend target -- kTankBedLevel
  // in the mode, 0 in every other mode (the SpringReverb tankTarget_ /
  // M4 springBedTarget pattern). process() glides tankBedLevel toward it
  // (~42 ms tau) and hard-skips the tank block at level 0 outside the mode,
  // so modes 0-4 carry ZERO tank arithmetic at a fresh engine (the hall
  // golden gate contract).
  tankBedTarget = (modeLaw_ == kTankBed) ? kTankBedLevel : 0.0f;
}

void OceanReverb::process(juce::AudioBuffer<float>& buffer) {
  if (sampleRate_ <= 0.0)
    return;

  // Audit F13: engine-local denormal guard (house rule: effects never
  // cross-include each other's guards; the plugin-wide
  // juce::ScopedNoDenormals in Processor.cpp covers the host path, but the
  // DspTests drive the engine directly and the FDN's long decays sit in
  // denormal territory for seconds). Restores the previous FPU state.
  oceanverb::ScopedFlushDenormals denormalGuard;

  const int numSamples = buffer.getNumSamples();
  const int numChannels = buffer.getNumChannels();
  auto* chL = buffer.getWritePointer(0);
  auto* chR = (numChannels > 1) ? buffer.getWritePointer(1) : nullptr;

  const double sr = sampleRate_;
  const int fdnOrder = juce::jmin(kFdnOrder, kNumLines);
  const int tapAmount = juce::jmin(kTapAmount, kMaxInputAp);
  const int tankStages = juce::jmin(kTankStages, kMaxApTank);

  // Point the smoothers at this block's targets (set on the message thread).
  smSize.setTargetValue(mSize);
  smCompFb.setTargetValue(mCompFb);
  smWetNorm.setTargetValue(mWetNorm);
  smLpCoeff.setTargetValue(mLpCoeff);
  smHpCoeff.setTargetValue(mHpCoeff);
  smPreDiff.setTargetValue(mPreDiff);
  smTankDiff.setTargetValue(mTankDiff);
  smModRate.setTargetValue(mModRate);
  smModDepth.setTargetValue(mModDepth);
  mBloomSm.setTargetValue(mBloom);

  // Audit F4 (M/S width landmark law): the width gain is derived PER BLOCK
  // from the spread target with Spring's tapered piecewise law --
  // g = 2w below unity (w <= 0.5), g = 1 + (w - 0.5) above -- so the three
  // landmarks hold exactly: 0 = mono, 0.5 = unity (reshape skipped,
  // bit-transparent), 1 = extended (g = 1.5). Mono buffers have no side
  // component: the reshape is a no-op there (Spring's rule).
  const float w = mSpread;
  const float wg = (w <= 0.5f) ? (2.0f * w) : (1.0f + (w - 0.5f));

  // Per-line base delays (rate-scaled table, audit F3) + LFO offsets.
  const auto lfoOff = lfoOffsets();

  // M1 (kTape, dossier §3.1a): the mode law selects the per-line LFO tables
  // ONCE PER BLOCK -- hall keeps the static lfoOffsets() rate table with
  // unity depth factors (curModDepth * 1.0f is exact, so the hall
  // arithmetic is bit-identical); tape REPLACES the rate table with its
  // golden-angle detune fan and scales the shared depth by its fan.
  const bool tapeLaw = (modeLaw_ == kTape);
  std::array<float, kNumLines> rateMul, depthFac;
  for (int i = 0; i < kNumLines; ++i) {
    rateMul[static_cast<size_t>(i)] =
        tapeLaw ? tapeRateOff[static_cast<size_t>(i)]
                : lfoOff[static_cast<size_t>(i)];
    depthFac[static_cast<size_t>(i)] =
        tapeLaw ? tapeDepthFac[static_cast<size_t>(i)] : 1.0f;
  }

  // M3 (kShimmer, dossier §3.3): the per-line shifted-head selection, filled
  // ONCE PER BLOCK (the M1 rateMul pattern). Outside kShimmer every entry is
  // false and FDNLine::process hard-skips the entire shifted-read +
  // energy-normalized-feedback block (the M2 gateActive precedent: when
  // inactive the block is skipped entirely, not even a x0.0f multiply) --
  // modes 0/1/2 carry ZERO shimmer arithmetic (the hall golden gate + the
  // TapeGatedRendersBitUnaffectedByShimmerWave isolation digests pin it).
  std::array<bool, kNumLines> shimmerLine;
  shimmerLine.fill(false);
  const bool shimmerLaw = (modeLaw_ == kShimmer);
  if (shimmerLaw)
    for (int li : kShimmerLines)
      shimmerLine[static_cast<size_t>(li)] = true;
  // M3b ladder cap: the shifted one-pole's rate-invariant coefficient
  // (~5 kHz -- kShimmerLadderHz; the house exp form), computed once per
  // block (the gate-coefficient pattern) and 0 outside kShimmer -- the
  // FDNLine reads it only under `shimmer`, so modes 0/1/2/4/5 carry zero
  // ladder arithmetic (the hard-skip precedent extends to the coefficient).
  const float shiftLpCoef = shimmerLaw
      ? static_cast<float>(1.0 - std::exp(-kTwoPi * kShimmerLadderHz / sr))
      : 0.0f;

  // M2 (kGated, dossier §3.2): the gate law's per-block one-pole coefficient
  // forms (the time constants above -> rate-invariant coefficients). The gate
  // runs when gatedLaw is set OR the mode-exit glide still has a gain to walk
  // home (gateGain < 1.0f); once it snaps to 1.0 the per-sample block is
  // skipped entirely, so modes 0/1/3 carry ZERO gate arithmetic once any
  // glide-out has finished (and at every fresh engine gateGain starts at
  // 1.0f exactly -- the hall golden gate never sees a gate op).
  const bool gatedLaw = (modeLaw_ == kGated);
  const bool gateActive = gatedLaw || gateGain < 1.0f;
  const float gateAttackCoef =
      gateActive ? static_cast<float>(1.0 - std::exp(-1.0 / (kGateAttackSec * sr))) : 0.0f;
  const float gateReleaseCoef =
      gateActive ? static_cast<float>(1.0 - std::exp(-1.0 / (kGateReleaseSec * sr))) : 0.0f;
  const float gateRampCoef =
      gateActive ? static_cast<float>(1.0 - std::exp(-1.0 / (kGateRampTauSec * sr))) : 0.0f;

  // M4 (kSpringBed, dossier §6.4): the bank law's per-block selection. The
  // bank runs in kSpringBed OR while the mode-exit glide still has level to
  // walk home (springBedLevel > 0); once the glide snaps to 0 the per-sample
  // block is skipped ENTIRELY (the M2 gateActive precedent -- not even a
  // x0.0f multiply), so modes 0-3 carry ZERO bank arithmetic at a fresh
  // engine (springBedLevel starts at 0.0f exactly -- the hall golden gate
  // never sees a bank op) and carry only the (finite) glide-out after a
  // kSpringBed visit.
  const bool bedLaw = (modeLaw_ == kSpringBed);
  const bool bedActive = bedLaw || springBedLevel > 0.0f;
  const float bedMorphCoef = bedActive
      ? static_cast<float>(1.0 - std::exp(-1.0 / (kSpringBedGlideTauSec * sr)))
      : 0.0f;

  // M5 (kTankBed, dossier §6.3): the tank bed law's per-block selection --
  // the M4 bedActive template. The tank runs in kTankBed OR while the
  // mode-exit glide still has level to walk home (tankBedLevel > 0); once
  // the glide snaps to 0 the per-sample block is skipped ENTIRELY (not even
  // a x0.0f multiply), so modes 0-4 carry ZERO tank arithmetic at a fresh
  // engine (tankBedLevel starts at 0.0f exactly -- the hall golden gate
  // never sees a tank op).
  const bool tankLaw = (modeLaw_ == kTankBed);
  const bool tankActive = tankLaw || tankBedLevel > 0.0f;
  const float tankMorphCoef = tankActive
      ? static_cast<float>(1.0 - std::exp(-1.0 / (kTankBedGlideTauSec * sr)))
      : 0.0f;

  std::array<float, kNumLines> lineOuts;
  lineOuts.fill(0.0f);

  for (int n = 0; n < numSamples; ++n) {
    const float curSize = smSize.getNextValue();
    const float curCompFb = smCompFb.getNextValue();
    const float curWetNorm = smWetNorm.getNextValue();
    const float curLpCoeff = smLpCoeff.getNextValue();
    const float curHpCoeff = smHpCoeff.getNextValue();
    const float curPreDiff = smPreDiff.getNextValue();
    const float curTankDiff = smTankDiff.getNextValue();
    const float curModRate = smModRate.getNextValue();
    const float curModDepth = smModDepth.getNextValue();
    const float curBloom = mBloomSm.getNextValue();

    // Drive each line's base delay from the smoothed size (this is what makes
    // the `size` knob change the wash length); the LFO then modulates on top.
    // BASEDELAY WRITE LAW (kept verbatim, audit F3): rewritten EVERY SAMPLE
    // from the rate-scaled table -- see the class doc.
    for (int i = 0; i < fdnOrder; ++i)
      fdnLines[static_cast<size_t>(i)].baseDelay =
          scaledBaseDelays[static_cast<size_t>(i)] * curSize;

    // Read input + input diffusion (per-channel allpass pre-smear).
    // Audit F5 (documented, deliberately NOT changed): a stereo input is
    // mono-collapsed into the FDN drive -- the house convention (SpringReverb
    // also drives its coils from the mid sum); the stereo image comes from the
    // output panning/width stage, not from channel-separated drive.
    float inL = chL[n];
    float inR = chR ? chR[n] : inL;
    // Audit F1 (NaN-recovery law, engine gate): a non-finite host sample is
    // treated as silence HERE, so the poison can never reach the input-
    // diffusion allpasses (their state would latch NaN and never recover).
    if (!std::isfinite(inL)) inL = 0.0f;
    if (!std::isfinite(inR)) inR = 0.0f;
    float diffL = inL, diffR = inR;
    for (int i = 0; i < tapAmount; ++i) {
      // Audit F11: per-tap coeff spread (clamped < 0.95 at the use site).
      const float c = juce::jmin(curPreDiff * inputSpread[static_cast<size_t>(i)], 0.949f);
      diffL = inputDiffL[static_cast<size_t>(i)].process(diffL, c);
      diffR = inputDiffR[static_cast<size_t>(i)].process(diffR, c);
    }
    const float diffMono = (diffL + diffR) * 0.5f;

    // FDN feedback mix through the Hadamard matrix.
    std::array<float, kNumLines> mixed;
    mixed.fill(0.0f);
    for (int r = 0; r < fdnOrder; ++r) {
      float sum = 0.0f;
      for (int c = 0; c < fdnOrder; ++c)
        sum += mixMatrix[static_cast<size_t>(r) * kNumLines + c] *
               fdnLines[static_cast<size_t>(c)].lastOut;
      mixed[static_cast<size_t>(r)] = diffMono + sum * curCompFb;
    }

    // Per-line processing.
    for (int i = 0; i < fdnOrder; ++i)
      lineOuts[static_cast<size_t>(i)] =
          fdnLines[static_cast<size_t>(i)].process(mixed[static_cast<size_t>(i)],
                                                   curLpCoeff, curHpCoeff,
                                                   curModRate * rateMul[static_cast<size_t>(i)],
                                                   curModDepth * depthFac[static_cast<size_t>(i)],
                                                   curTankDiff, tankSpread.data(), tankStages,
                                                   mDriveIn, mDriveNorm,
                                                   shimmerLine[static_cast<size_t>(i)],
                                                   tapeLaw,
                                                   kShimmerFb, kShimmerFbNorm,
                                                   kShimmerOutTrim, shiftLpCoef,
                                                   kShimmerWashScale,
                                                   kShimmerShiftTanDrive, sr);

    // Stereo output summing. Audit F4 (bloom law): bloom is an INDEPENDENT
    // decorrelation amount -- it scales the even/odd line parity panning
    // (gain 0.5 +- bloom*0.5*panDir) and is NOT multiplied with spread (the
    // old spread*bloom product made the default output mono and left spread
    // inert; the dead `(i^1) < fdnOrder` test is gone). The lane hint flips
    // the image so the two lanes of a stereo chain mirror each other and stay
    // wide; inert in mono-chain mode (the buffer carries both).
    const float panDir = (lane_ > 0) ? -1.0f : 1.0f;
    float outL = 0.0f, outR = 0.0f;
    for (int i = 0; i < fdnOrder; ++i) {
      const bool isLeft = (i % 2) == 0;
      const float leftGain = 0.5f + (isLeft ? 1.0f : -1.0f) * curBloom * 0.5f * panDir;
      const float rightGain = 0.5f + (!isLeft ? 1.0f : -1.0f) * curBloom * 0.5f * panDir;
      outL += lineOuts[static_cast<size_t>(i)] * leftGain;
      outR += lineOuts[static_cast<size_t>(i)] * rightGain;
    }
    outL *= curWetNorm;
    outR *= curWetNorm;

    // M4 (kSpringBed, dossier §6.4): the local spring bank -- driven from the
    // POST-parity-pan wet sum (mid, the house mono-drive convention: the FDN
    // collapses stereo drive to mid and the spring bank rides the same rule),
    // its output blended back into the wet sum at the gliding level,
    // PLACEMENT post-parity-pan/pre-gate per §6.4 (upstream of the M2 gate
    // block: a gate would chop the bed with the wash it belongs to -- and the
    // two laws never co-run at full level, kGated vs kSpringBed are mutually
    // exclusive modes). REVIEW FIX (M4 Finding 5): during a kSpringBed ->
    // kGated switch the bed glides down (~0.35 s, the exit snap) WHILE the
    // gate law is already active -- the bed is injected BEFORE the gate
    // block, so the gliding bed gets gated too; that is musically fine (the
    // gate chops the whole wet sum) and stability-neutral (the interaction
    // is output-side only -- the bed never feeds the FDN, the gate never
    // feeds anything). OUTPUT-SIDE ONLY (variant (ii)): the bank never feeds
    // the FDN input, so the FDN's trajectory -- and every mode 0-3 render --
    // is bit-identical to the no-bank engine; the metallic color is entirely
    // output-side and unconditionally stable (the SpringReverb splash-path
    // argument, SpringReverb.cpp:66-70).
    if (bedActive) {
      springBedLevel += bedMorphCoef * (springBedTarget - springBedLevel);
      const float bedDrive = (outL + outR) * 0.5f;
      float bedOut = 0.0f;
      for (auto& bl : springBed)
        bedOut += bl.process(bedDrive, kSpringBedLoopFb, sr);
      outL += springBedLevel * bedOut;
      outR += springBedLevel * bedOut;
      if (!bedLaw && springBedLevel < 1e-4f) {
        // Mode-exit glide home (the M2 gateGain snap pattern, same stick-band
        // rationale -- the snap step is <= 1e-4 * bed level, click-free):
        // snap to exactly 0, clear the bank state so re-entry starts fresh
        // (no resurrected ring), and every later sample skips the bank block
        // (bedActive false -- springBedLevel == 0.0f exactly).
        springBedLevel = 0.0f;
        for (auto& bl : springBed) bl.clearSignalState();
      }
    }

    // M5 (kTankBed, dossier §6.3): the local tank bed -- driven from the
    // POST-trim wet sum (STEREO in, stereo out: unlike the mono-drive spring
    // bank the tank is an image-preserving layer -- the LushTank decode
    // keeps L on the L-fed pair and R on the R-fed pair), its output blended
    // back into the wet sum at the gliding level. M6a F1 record accuracy
    // (M5 review): the tank block sits AFTER the bank block and reads
    // (outL, outR) POST-bed-addition -- in steady state the tap IS the same
    // pre-layer wet as the bank's (in pure kTankBed the bank block is
    // skipped -- springBedLevel == 0 exactly, bedActive false -- so nothing
    // was added above this seam); during a kSpringBed <-> kTankBed switch
    // transient each layer momentarily sees the other's glide residual,
    // which decays over the exit glide and snaps home at <= 1e-4 (the snap
    // epsilon). The ordering is coupled-by-placement, ACCEPTED because the
    // two bed modes are exclusive (a mode is ONE value).
    // PLACEMENT/EXCLUSIVITY: post-trim/pre-gate, the same seam as the
    // spring bank -- the tank and
    // the gate laws NEVER co-run at full level (kTankBed vs kGated are
    // mutually exclusive modes, and a fresh engine's gateGain is exactly
    // 1.0f outside kGated), so the M2 gate's pre-gate-wet == hall identity
    // chain stays valid; the tank and the bank are likewise exclusive (a
    // mode is ONE value). OUTPUT-SIDE ONLY like the bank: the tank never
    // feeds the FDN input, so the FDN trajectory -- and every mode 0-4
    // render -- is bit-identical to the no-tank engine, and the tank's own
    // loop is unconditionally stable (orthogonal Hadamard + loop gain
    // 0.60 < 1).
    if (tankActive) {
      tankBedLevel += tankMorphCoef * (tankBedTarget - tankBedLevel);
      float tkL = 0.0f, tkR = 0.0f;
      tankBed.process(outL, outR, tkL, tkR);
      outL += tankBedLevel * tkL;
      outR += tankBedLevel * tkR;
      if (!tankLaw && tankBedLevel < 1e-4f) {
        // Mode-exit glide home (the M4 springBed snap pattern, same
        // stick-band rationale): snap to exactly 0, clear the tank state so
        // re-entry starts fresh (no resurrected ring), and every later
        // sample skips the tank block (tankActive false -- tankBedLevel ==
        // 0.0f exactly).
        tankBedLevel = 0.0f;
        tankBed.clearSignalState();
      }
    }

    // M2 (kGated, dossier §3.2): the gate state machine -- POST-FDN, on the
    // WET sum only (the block's Mix machinery crossfades the untouched dry,
    // so "dry stays, reverb cuts" falls out of the wet-only contract). It is
    // entirely OUTSIDE the feedback loop: the FDN keeps circulating while
    // gated (energy bounded by kMaxLoopGain as always), only the OUTPUT is
    // chopped -- which is also why the release sounds like a gate on the
    // return, not a kill of the engine, and why the detector reads the
    // PRE-gate level (the gate never starves itself).
    if (gateActive) {
      float gateTarget;
      if (gatedLaw) {
        const float lvl = juce::jmax(std::fabs(outL), std::fabs(outR));  // pre-gate
        gateEnv += (lvl > gateEnv ? gateAttackCoef : gateReleaseCoef) *
                   (lvl - gateEnv);
        if (gateEnv > kGateOpenThresh)
          gateHold = gateHoldSamples;  // level live: (re)start the hold
        else if (gateHold > 0.0f)
          gateHold -= 1.0f;
        gateTarget = (gateHold > 0.0f) ? 1.0f : 0.0f;
      } else {
        gateTarget = 1.0f;  // mode-exit glide: a leaving mode never chops
      }
      gateGain += gateRampCoef * (gateTarget - gateGain);  // click-free edges
      outL *= gateGain;
      outR *= gateGain;
      if (!gatedLaw && gateGain >= 1.0f - 1e-4f) {
        // At unity outside kGated: snap and zero the state so re-entry starts
        // fresh (no resurrected frozen tail) and every later sample skips the
        // gate block (gateActive false -- gateGain == 1.0f exactly).
        // M2 measured deviation from the dossier's 1e-6 epsilon: the float
        // one-pole STICKS at 1 - ~2.3e-5 (the increment rampCoef*(1-gain)
        // rounds below ulp(1)/2 before 1.0f is reachable), so a 1e-6 test
        // would never fire; 1e-4 clears the stick band and the snap step is
        // <= 1e-4 * level -- click-free (M3 review fix: this mode-EXIT snap
        // is bounded by the GatedModeExitGlidesOut glide window; the
        // derivative gates pin the IN-GATED open/release edges).
        gateGain = 1.0f;
        gateHold = 0.0f;
        gateEnv = 0.0f;
      }
    }

    // Audit F4: M/S width reshape of the wet stereo sum (per-block wg above).
    // g == 1.0 (spread = 0.5) is bit-transparent and skips the reshape.
    if (chR && wg != 1.0f) {
      const float mid = 0.5f * (outL + outR);
      const float side = 0.5f * (outL - outR);
      outL = mid + wg * side;
      outR = mid - wg * side;
    }

    // The block's Mix machinery crossfades this WET sum against the dry copy it
    // already made; write the wet to the buffer (replacing the dry input).
    chL[n] = outL;
    if (chR)
      chR[n] = outR;
  }
}