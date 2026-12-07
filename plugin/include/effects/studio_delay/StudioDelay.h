#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

/**
 * Studio Delay: a ChainBlockType::EFFECT block (EffectKind::StudioDelay).
 *
 * A 20-mode multi-mode studio delay. Like the Delay block it is model-less:
 * it produces the block's wet signal (the echo + diffusion) in place and the
 * surrounding In / EQ / Mix / Out machinery does the rest. process() replaces
 * the dry in the buffer with the wet; the block's Mix blends it against the
 * dry copy.
 *
 * Engine: one feedback comb per channel is the body (each ring carries a
 * decaying echo train e[n] = x[n] + fb * e[n - D], the tap D behind the write
 * head is the wet). Every mode builds its character around that body with a
 * different set of feedback-loop stages and a different tap-modulation law:
 *
 *   0  Digital    clean comb + 3-voice LCG noise-LFO delay modulation +
 *                 13-pole LP cascade (tone) + Schroeder allpass diffusion;
 *                 signature: always-on triangle-LFO tap wobble (the rack
 *                 wobble law) at half-period L/R offset -- the "clean but
 *                 not Quartz" anchor
 *   1  Pitch      the tap rides a polyphase fractional resampler whose read
 *                 phase advances at the Mod Rate -> pitch-modulated echo;
 *                 signature: the resampler waver runs ALWAYS-ON at a base
 *                 depth (Mod adds depth on top) -- the "warped pitch" mode
 *   2  BBD        the `fc ∝ 1/T` time<->tone law (longer = darker; persistent
 *                 per-channel 1-pole state; the Tone knob darkens the law's
 *                 reference above noon); signature: S&H grain hold (12 kHz,
 *                 wet-only) + write-side accumulating chip noise + clock
 *                 feedthrough
 *   3  Grain Waver (ex PitchDuck)  BBD line + the always-on resampler
 *                 pitch-waver (Wave 4: an audible base glide at Mod=0);
 *                 the side-chain duck is now global (Duck = dip depth)
 *   4  FET        resonant biquad LP tone (the brightest knee of the clean
 *                 family) + noise-LFO tap modulation (clean, no saturation);
 *                 signature (Wave 6): the GENERIC FET compressor's four-amp
 *                 sum IN the loop -- fast peak pair + slow energy pair off
 *                 the feedback tap, the JFET parabolic GR law (soft knee,
 *                 ratio-set ceiling), downward only; small signals pass
 *                 below the knee untouched (the user decision: the thinnest
 *                 remaining concept -- the old static Haas widening -- is
 *                 retired with it)
 *   5  Tape       4-point wobble (wow/flutter) on the tap + exp-quant soft-
 *                 clip saturation (unity small-signal slope); signature: NAB
 *                 head+core law (E -> tanh -> D) + 3-LFO tape wow (0.05/0.7/
 *                 4.3 Hz) + light hiss bed -- all always-on
 *   6  BBD Squash (ex BBDuck)  BBD line + tape-family saturation/wobble;
 *                 signature: BBD grain (Wave 4: coarser, crushed) + NE570-
 *                 style compander pump (dual envelope, downward-companding;
 *                 Wave 4: deeper at defaults) -- the breathing character
 *                 that separates it from BBD
 *   7  Bloom      resonant biquad LP tone + density-gated 13+4 allpass
 *                 diffusion + a level follower in the loop; signature:
 *                 reverse-gate-flavoured inverted-envelope gain (fast-vs-slow
 *                 envelope mismatch: onset dip, decay bloom, unity at steady
 *                 state) + Wave 4: an always-on gentle wet-side diffusion
 *                 smear (the swell's identity survives steady state)
 *   8  Drifter    resonant biquad LP + noise modulation; signature: organic
 *                 band-limited random-walk tap drift + a quiet half-time
 *                 ghost tap (the dub lattice) -- always-on
 *   9  LoFi       noise-LFO trio + soft-knee level follower + the darkest
 *                 full-range cascade damping; signature: DIGITAL lo-fi --
 *                 24 kHz hold + 12-bit quantize + TPDF dither
 *   10 Worn Tape (ex DuckTape)  tape family + gate envelope + density-gated
 *                 diffusion; signature: the Tape transport chain with a
 *                 DEEPER wow depth, splice dropouts and a louder hiss bed
 *   11 Opto       resonant biquad LP tone (brightest of the warm family) +
 *                 density-gated allpass diffusion; signature (Wave 6): the
 *                 GENERIC OPTICAL compressor's detector law IN the loop (the
 *                 same law source mode 18 runs: x^2 power metric -> fast LED
 *                 -> slow cell -> soft GR, downward only) -- the measured-
 *                 weakest voice rebuilt; the 13-bit quantise + crosstalk
 *                 bleed are RETIRED from this mode (LoFi mode 9 keeps the
 *                 quantise law; the crosstalk law lives on in WetDelayBuffer)
 *   12 Shiny Tape (ex ChromeTape)  resonant biquad LP tone + a wet-only
 *                 metallic resonant peak (2.5 kHz; kept out of the feedback
 *                 loop for stability); signature (Wave 4 chrome-tape
 *                 character): extended-HF gloss + the 3137 Hz ring-mod
 *                 reframed as bias-oscillator leak (depth scales with Comp) +
 *                 asymmetric chrome saturation (higher knees than the old
 *                 rail clip) + clock feedthrough ticks
 *   13 Lush       resample-tap fractional modulation + resonant biquad LP
 *                 tone + density-gated diffusion; signature: normalised
 *                 companding VCA in the loop (unity at the reference level,
 *                 compresses above) -- fatter than Pitch
 *   14 Phase      signature: LFO-driven first-order allpass ladder in a
 *                 PARALLEL blend (|H|=1 per section -> bounded), always-on at
 *                 defaults; diffSize scales the section count (2/4); Mod and
 *                 Density deepen the coefficient sweep
 *   15 Crystal    13-pole cascade tone (half-wave) + sparse noise-LFO trio;
 *                 signature: a glassy +3.5 dB crystal peak -- zero
 *                 grain/noise, the audible opposite of BBD/LoFi. Wave 4:
 *                 the read is the engine-wide continuous linear readAt (the
 *                 Lagrange-5 kernel's moving-read variance measured as the
 *                 dominant Mod-on HF noise source), and the Mod waver runs
 *                 at reduced depth (kSigQuartzModWeight) through a smoothed
 *                 source (kSigModSmoothMs): a gentle waver, not heavy FM
 *   16 Analog     resonant biquad LP tone (warmest of the warm family);
 *                 signature: capstan-style cutoff wobble on the warm biquad
 *                 + gentle unity-small-signal saturation
 *   17 Tremolo    generic tone + noise-LFO tap modulation; signature:
 *                 triangle-LFO amplitude gate on the wet at the Mod Rate
 *                 (the engine's first amplitude modulator) -- Mod Depth
 *                 scales the depth over an always-on base
 *   18 Opto Tape  generic tone; the Wave-3 optical detector core is KEPT
 *                 VERBATIM (Compressor_Opto detectorOpto: power x^2 metric
 *                 -> fast LED -> slow cell -> soft GR squeezing hot material
 *                 program-dependently IN the loop, gr <= 1 -> loop gain
 *                 <= fb < 1 at the clamp); Wave 6 ADDS the wet-side-only
 *                 tape character at Tape strengths (NAB head+core saturation
 *                 + 3-LFO wow on the tap + hiss bed -- the mode-5 laws,
 *                 no dropouts/chrome ring/BBD grain): the optical body over
 *                 a tape transport
 *   19 TranceGate generic tone; signature: a rate-locked 8-step gate
 *                 pattern (one cycle per Mod Rate period) x the side-chain
 *                 dip (the duck stage's 3-band detector via sidechainLevel)
 *                 through a hard attack/release envelope; the Duck knob is
 *                 the gate DEPTH (always-on base + knob)
 *
 * The DENSITY axis (0..4) is the mode's sub-variant selector: 0 = the main
 * shape, 1-3 = formula-tuned light/medium shapes (a subtle depth/width bump),
 * 4 = the wide/double shape (doubled diffusion voices + deeper modulation).
 *
 * Primitives are all self-contained and causal (1-pole, biquad, allpass,
 * LCG, LUT, resampler) -> ZERO added latency (the zero-latency law). The
 * soft-clip / level-follower / ducking stages keep their loop gain < 1 so
 * every mode stays stable (the allpass-loop-stability law).
 *
 * Threading, like Delay: prepare() from prepareToPlay sizes the rings + LUTs;
 * setParams() on the message thread under chainMutex; process() on the audio
 * thread with zero allocation (all state pre-allocated in prepare()).
 */
class StudioDelay {
 public:
  static constexpr int kMaxChannels = 2;
  static constexpr int kNumModes = 20;
  static const char* modeName(int index) {
    // Display names only -- the mode INTS are the save-compat contract and
    // never move (the family menu, the mode-cycle button and the display-name
    // pins all read this table).
    // Wave 6 renames (display-only; the mode ints never move): 4 "HiFi" ->
    // "FET", 11 "Sheen" -> "Opto", 18 "Opto" -> "Opto Tape".
    static const char* names[20] = {"Digital",     "Pitch",      "BBD",
                                    "Grain Waver", "FET",        "Tape",
                                    "BBD Squash",  "Bloom",      "Drifter",
                                    "LoFi",        "Worn Tape",  "Opto",
                                    "Shiny Tape",  "Lush",       "Phase",
                                    "Crystal",     "Analog",     "Tremolo",
                                    "Opto Tape",   "Trance Gate"};
    return names[juce::jlimit(0, kNumModes - 1, index)];
  }
  static constexpr double kMinTimeMs = 5.0;
  static constexpr double kMaxTimeMs = 10000.0;   // internal engine max (10 s)
  static constexpr double kKnobMaxTimeMs = 1000.0; // the free-time knob's max (1 s)
  static constexpr double kMinFeedback = 0.0;
  static constexpr double kMaxFeedback = 0.9;
  static constexpr double kMinTone = 0.0;    // 0 = bright, 1 = dark (high-cut)
  static constexpr double kMaxTone = 1.0;
  static constexpr double kMinSpread = 0.0;  // 0 = L/R same time
  static constexpr double kMaxSpread = 1.0;  // 1 = L 0.5x, R 1.5x the base time
  static constexpr double kSpreadDepth = 0.5;
  // Stereo width of the wet (M/S fold, scheme (a) -- the RackDelay law):
  // 0 = mono mid on both channels, 0.5 = native (the w != 1 guard skips the
  // fold, bit-identical), 1 = extended (2x side gain).
  static constexpr double kMinWidth = 0.0, kMaxWidth = 1.0;
  // Air: wet-side high-shelf sparkle on the repeats (OUT of the feedback
  // loop): fixed corner, shelf gain = air * 6 dB (0..+6); air == 0 skips the
  // stage bit-identically (the Width w!=1.0 guard pattern).
  static constexpr double kMinAir = 0.0, kMaxAir = 1.0;
  static constexpr float kAirShelfHz = 8000.0f;  // the fixed shelf corner
  static constexpr float kAirShelfQ = 0.707f;    // RBJ shelf Q (maximally flat)
  static constexpr double kMinMod = 0.0;    // 0 = no delay modulation
  static constexpr double kMaxMod = 1.0;
  static constexpr double kMinDensity = 0.0;
  static constexpr double kMaxDensity = 4.0; // 0..4 sub-variant (4 = wide)
  static constexpr double kMinDucking = 0.0;
  static constexpr double kMaxDucking = 1.0;
  static constexpr double kMinEqLow = 0.0, kMaxEqLow = 1.0;
  static constexpr double kMinDiffSize = 0.0, kMaxDiffSize = 1.0;
  static constexpr double kMinColorDrive = 0.0, kMaxColorDrive = 1.0;
  static constexpr double kMinColorAge = 0.0, kMaxColorAge = 1.0;
  static constexpr int kNumStyles = 5;  // Single/Dual/Ratio/PingPong/Quad (user m02502)
  // Modulation rate face: 0..1 -> Hz on a log law (kMinModHz..kMaxModHz).
  static constexpr double kMinModHz = 0.05;
  static constexpr double kMaxModHz = 20.0;
  static double modRateHz(double n) {
    const double t = juce::jlimit(0.0, 1.0, n);
    return kMinModHz * std::pow(kMaxModHz / kMinModHz, t);
  }
  // Full-depth tap wobble in ms (the noise-LFO / wobble depth at Mod = 1).
  static constexpr double kModWobbleMs = 6.0;
  // DC blocker corner (dcBlock, armed in the production chain): the
  // Delay.cpp one-pole form with a longer tail than the Delay chip's 80 Hz
  // (r ~ 0.996 at 48 kHz, inside the 0.995..0.997 band) so the loop's DC
  // decays without audibly thinning the bass.
  static constexpr double kDcBlockHz = 32.0;
  // Tap A-D time offsets as a fraction of the base delay (the 4-tap multi-tap).
  static constexpr double kTapAFrac = 0.50;
  static constexpr double kTapBFrac = 0.33;
  static constexpr double kTapCFrac = 1.50;
  static constexpr double kTapDFrac = 2.00;
  static constexpr float  kTapMix = 0.15f;   // each enabled tap's mix gain
  // BBD `fc ∝ 1/T` law constants (modes 2/3/6; the delay/Delay.cpp pattern):
  // the loop tone cutoff tracks 2*pi*fcRef*T, so longer delays get
  // proportionally darker repeats. kBBDToneDarken: how far the Tone knob
  // pulls the reference down above noon (half-wave) -- 0.75 keeps 25% of the
  // reference (about a quarter of the cutoff) at tone=1. The law itself is
  // the mode's character floor and is always on, like the Delay chip law.
  // (Ear-check flag: the 0.75 depth is an aesthetic choice.)
  static constexpr double kBBDToneRefHz = 5000.0;
  static constexpr double kBBDToneRefMs = 250.0;
  static constexpr double kBBDToneDarken = 0.75;

  // --- Wave 1 per-mode SIGNATURE constants (always-on character). ----------
  // House law: a signature stage runs unconditionally at engine defaults;
  // the Mod/Density knobs MODULATE these signatures' depth, they never create
  // them. Sources are the repo's other engines (named per constant group).
  // Digital: triangle-LFO tap wobble (the WetDelayBuffer triangle law), at a
  // half-period L/R offset (the gentle stereo-width character).
  static constexpr double kSigDigitalTriHz = 0.23;
  static constexpr double kSigDigitalTriMs = 0.12;
  // Pitch family (Pitch/Grain Waver/Lush): the resampler waver's always-on
  // base depth; Mod adds kModWobbleMs on top of it. Wave 4: the base is
  // scaled per mode by kSigWaverBase/kSigLushWaverBase -- the raw 0.35 ms
  // base measured inaudible (±~6 samples of arrival deviation; Pitch at
  // Mod=0 read as Digital). The shared law (amp = base + modDepth) is
  // untouched; Lush's deeper base is also its measurable differential
  // against Pitch (a common-mode waver cancels in the pair difference).
  static constexpr double kSigPitchBaseMs = 0.35;
  static constexpr double kSigWaverBase = 7.0;       // Pitch
  static constexpr double kSigGrainWaverBase = 10.5;  // Grain Waver (deeper glide)
  static constexpr double kSigLushWaverBase = 9.0;   // Lush (deeper glide)
  // Wave 5: Grain Waver gets its OWN deeper base. The user ear-check at
  // Mod=0: BBD (2) and Grain Waver (3) sounded similar -- the shared grain
  // bed (kBBDGrainBlend on both) masked the x7 base glide (~8 cents). The
  // brand is "crushed BBD grain + always-on pitch glide" and the glide must
  // be heard FIRST at Mod=0, so mode 3 alone steps up to x10.5; raising 3
  // alone (not the shared base) keeps the 1<->3 differential growing (the
  // Wave-4 common-mode lesson: equal weights cancel between similar modes).
  // Wave 6 (mode 4 rebuild): the HiFi Haas offset (kSigHaasMs) is RETIRED
  // with the mode's Haas-widening signature -- FET's identity is the in-loop
  // compressor below.
  // FET (Wave 6, mode 4): the GENERIC FET compressor's detector shape IN the
  // loop (the Compressor_Fet detectorFet four-amp sum at fixed emulation
  // times -- the same extraction precedent mode 18's optical detector set):
  // a FAST peak pair (fixed 0.5 ms attack, ~10% of the "dialed" release --
  // the transient clamp/punch) + a SLOW energy pair (power metric magF^2,
  // sqrt-recovered -- the held body), both fed from the FEEDBACK tap (the
  // classic detects the already-compressed level: "sweets and warms, but
  // not as accurate"), blended 50/50, through the JFET parabolic GR law
  // (the public fetLawDb shape: parabolic entry across the knee, zero slope
  // at the ratio-set ceiling). The knee is RE-ANCHORED deeper than the
  // published 6 dB (the mode-18 fixed-depth precedent) so the voice has
  // real squeeze in a delay loop; the slow leg carries the classic's
  // program-dependent ratio swell (up to +3 dB the deeper the body is
  // gripped). Downward only (gr <= 1) + unity below the knee (the
  // hot-signal gating, the mode-18 precedent) -> the loop gain stays
  // <= fb < 1 at the clamp. Both GR curves are static functions of the
  // detector level -> LUT-built in prepare() (the clipLut_ precedent; no
  // log10/pow per sample).
  // TUNING (measured, the sweep at the Wave-6 report): the published law's
  // detent values (ratio 4, threshold -18 dB, release ~100 ms) left FET and
  // Opto (11) reading 0.107 nrmsd on the musical stimulus -- BELOW the
  // Digital-family 0.15 floor (DigitalFamilyDistinctOnMusicalMaterial): two
  // quasi-static compressors on sustained harmonic material converge. The
  // deeper/earlier/faster law (ratio 12, -20.9 dB knee, 60 ms release ->
  // fast-pair release 6 ms) lifts the pair to 0.202 (35% above the floor)
  // and keeps every other family pair up with it; the shape is untouched
  // (parabolic entry, ratio-set ceiling, 50/50 blend, feedback tap, swell).
  // STRENGTH PASS (the ear-check: the FET voice "could be stronger"): the
  // threshold drops to 0.06 (more of the program crosses into compression --
  // still above the 0.05 probe amplitude, so the exact-unity small-signal
  // gate is untouched) and the release doubles to 120 ms (the audible pump/
  // swell: the burst early/late 0.669 -> 0.570). Measured: hot-signal gain
  // -11.4 -> -14.2 dB, hot/quiet ratio 4.84 -> 3.54, FET<->Opto 0.202 ->
  // 0.239 (moves AWAY from the Opto family, toward the floor's safe side).
  // The ratio/knee/attacks are untouched -- the sweep showed ratio 20/30
  // moves the ceiling <0.3 dB (the parabolic entry dominates) and a slower
  // slow-leg charge WEAKENS the squeeze.
  static constexpr double kSigFetThreshold = 0.06;   // the detector knee (linear)
  static constexpr double kSigFetRatio = 12.0;       // the squeeze ceiling 18*(1-1/12) = 16.5 dB
  static constexpr double kSigFetKneeDb = 18.0;      // re-anchored parabolic knee
  static constexpr double kSigFetFastAtkMs = 0.5;    // the law's fixed fast-pair attack
  static constexpr double kSigFetReleaseMs = 120.0;  // the "dialed" release (slow pair)
  static constexpr double kSigFetSlowAtkMs = 10.0;   // slow-pair charge (house TC)
  // The GR-curve LUTs: n = level/threshold over [0, kSigFetLutMax], linear
  // interpolation (the curves are smooth; the 0.0625 n-resolution is finer
  // than the envelope's own ripple).
  static constexpr double kSigFetLutMax = 32.0;
  static constexpr int kSigFetLutSize = 512;
  // Wave 5 digital-family warmth (axis A of the family two-axis dose map):
  // a gentle even-order colouration whisper (y + k*(y^2 - mean)) on the two
  // natural warm carriers -- FET (Wave 6 repurpose: the HiFi dose kept as
  // the dirt-ladder rung under the new compressor voice) and Bloom (warmth
  // under the swell). The slow one-pole mean tracker (kSigWarmthTrackHz)
  // removes the DC term so the stage is level-transparent at small signal;
  // the depth k is per mode (warmK_, setParams). Fences: tonal colour ONLY
  // -- no transport character (no hiss/wow/grain/waver), and the harmonic
  // dirt stays far below Analog's (the dirt ladder).
  static constexpr double kSigWarmthTrackHz = 25.0;
  static constexpr double kSigFetWarmthK = 0.10;
  static constexpr double kSigBloomWarmthK = 0.13;
  // FET edge colour (the compressor voice's "fast and edgy" signature): a
  // wet-side soft-clip on the odd-order curve, tanh(k*y)/k -- unity slope at
  // zero (the small-signal gate stays exact: the cubic term is ~k^2*y^2/3, so
  // the 0.05-amp probes read within hundredths of a dB), odd-order harmonics
  // at hot levels (the "fast discrete edge" character, described generically
  // -- no product names). Wet-side only, out of the loop (the stability law;
  // the tapeCoreStep tanh precedent). The dose is the strength pass's ladder
  // ballast: the deeper detector pins the train quieter (less warmth deviance
  // = less dirt), and the edge's harmonics + gentle level taming lift the
  // rung back into the (Opto x1.05, Bloom /1.05) window -- measured 0.00061
  // at k=3.25 (k=2.5 undershoots the Opto fence, k=3.5 crowds Bloom).
  static constexpr double kSigFetColorK = 3.25;
  // Wave-7 program-dependent makeup (the user ear-check on the strength
  // build: "the repeats volume wise are getting squashed a bit" -- measured:
  // the in-loop detector's first-pass squeeze parks the WHOLE echo train a
  // constant ~-10 dB under Digital at equal settings, while the per-echo
  // slope stays at the fb law). The sweep showed an OUTPUT-TIME-ONLY key
  // lifts echo-1 alone (+1.6 dB at k=2.0, echoes 2+ literally unchanged):
  // the squash is baked in at the first recirculating write and later
  // echoes recirculate at unity gain, so the key must carry MEMORY --
  // (1 - g) rides fetMkEnv_, a fast-follow/slow-release envelope, and the
  // wet gain is 1 + k * env. Wet-side, OUT of the loop (the stability law:
  // the loop write is untouched, so CompressorVoicesStayStableAtMaxFb and
  // the makeup cannot recirculate), and EXACTLY unity when the detector is
  // gated (g == 1 -> env stays 0 -> 1 + k*0 == 1: quiet material and the
  // exact-unity small-signal gate are untouched -- a flat static wet gain
  // would boost quiet echoes and break the transparency story, so the lift
  // follows how hard the detector is gripping). Placed AFTER the colour
  // stages: a linear post-colour gain leaves the dirt-ladder ratio
  // (H2+H3)/H1 scale-invariant. Wave-7 chosen dose: 0.6, MATCHED to
  // kSigOptoMakeupK -- the FET<->Opto musical pair is the matrix's tightest
  // fence and nrmsd depends on the RELATIVE lift: FET lifted alone converges
  // the pair (0.6 alone -> 0.0993, 0.9 alone -> 0.0897, both under the 0.15
  // floor; 0.9/0.6 asymmetric -> 0.1436 FAIL), while matched 0.6/0.6 holds
  // 0.1797-0.2039 (>= 19% margin). Measured lift at 0.6: the echo train
  // -9.9..-9.8 -> -6.9..-8.3 dB vs Digital (+1.6..+3.0), hot sustained
  // -16.8 -> -13.4 dB; the quietGain/hotGain/ratio/early-late pins document
  // the rest.
  static constexpr double kSigFetMakeupK = 0.6;
  // The makeup memory's release TC: 2000 ms -- long enough that the lift
  // spans the audible echo train (echoes 2+ are the point: +0.2..+0.6 dB
  // over 1200 ms across echoes 1-6) and the burst pin's late window
  // (1.6-1.9 s after the burst) keeps margin (early/late 0.668 at 2000 vs
  // 0.716 at 1200, bound 0.8); the steady-state hot gain is
  // release-independent (the equilibrium charge is the same), so the
  // hot-side pins do not move.
  static constexpr double kSigFetMakeupRelMs = 2000.0;
  // Opto silky-smoothness (mode 18, between its two parents): the tape stack
  // already differentiates 18 from Tape (5) in transport; the optical
  // smoothness whisper (the warmthStep even-order law at a gentle dose) keeps
  // 18 from collapsing into 11 as the shared detector strengthens. Wet-side,
  // after the tape stack; small-signal transparent (the warmthStep law).
  static constexpr double kSigOptoTapeWarmthK = 0.12;
  // Tape transport (the TapeEcho 3-LFO wow/flutter law: 0.05 Hz wow + 0.7 Hz
  // + 4.3 Hz flutter, weights 0.57/0.29/0.14). Worn Tape runs a DEEPER fault
  // (the bed + dropouts must make it != Tape at Duck=0).
  static constexpr double kSigTapeWowHz[3] = {0.05, 0.7, 4.3};
  static constexpr double kSigTapeWowWeight[3] = {0.57, 0.29, 0.14};
  static constexpr double kSigTapeWowMs = 0.25;
  // Worn Tape wow depth: kept inside the ±16-sample echo window the dirac pins
  // measure in (SharedBranchToneDeepensAboveNoon) -- a deeper transport fault
  // parks the echo outside the window. The Tape-vs-Worn-Tape separation comes
  // from the per-voice wow PHASE offset (seedSignatureState) + the 10x bed +
  // dropouts instead (two different wow trajectories decorrelate the noise
  // drive far beyond what a bed-amplitude ratio can: nrmsd gate 0.05).
  static constexpr double kSigTapeWowDuckMs = 0.29;
  // Tape hiss bed (the TapeEcho noise-bed law: white -> 1-pole -> gain) and
  // splice dropouts (TapeEcho: LCG-triggered 5-30 ms notches, -12 dB floor,
  // 0.25 glide) -- Worn Tape only. Wave 2: the bed corner 3 kHz -> 2.4 kHz and
  // both amps halved/quartered (the user ear-check: the 3 kHz white bed read
  // as background hiss, not tape character) -- the bed stays audible as a
  // low, dark rumble-hiss (TapeNoiseBedIsAlwaysOn keeps a 38x margin).
  static constexpr double kSigHissHz = 2400.0;
  static constexpr double kSigTapeBedAmp = 1.5e-4;
  static constexpr double kSigTapeBedDuckAmp = 1.2e-3;
  static constexpr double kSigTapeDropPerSec = 0.01;
  // Tape head+core law (the Delay.cpp tapeCoreStep law): NAB emphasis E (zero
  // 750 Hz / pole 3180 Hz) -> tanh core (gain 1.25) -> exact de-emphasis D,
  // plus the ~15 kHz ceiling blended at kSigTapeCeilMix (the blend keeps a
  // dirac echo-1 inside the TapeSaturationIsUnityAtSmallSignal tolerance).
  static constexpr double kSigNabZeroHz = 750.0;
  static constexpr double kSigNabPoleHz = 3180.0;
  static constexpr double kSigTapeCoreGain = 1.25;
  static constexpr double kSigTapeCeilHz = 15000.0;
  static constexpr double kSigTapeCeilMix = 0.2;
  // BBD family (modes 2/3/6): S&H grain hold at kSigBBDClockDiv (12 kHz at
  // 48 kHz -- the BbdDelay kVirtualClockDiv law; the hold stays OUT of the
  // feedback loop, wet-only, per the BbdDelay stability lesson), write-side
  // accumulating xorshift noise (the BbdDelay P4a law, sqrt(1-fb^2)-scaled so
  // the floor stays ~constant at any feedback) and the bbdchorus clock
  // feedthrough charge-injection impulse.
  static constexpr int kSigBBDClockDiv = 4;
  // Grain blend: the held share of the wet read. Kept <= 0.45 so the worst-case
  // tick-miss still passes 55% of a dirac through -- the BbdLawCouplesTimeToTone
  // pin measures an echo-1 peak through this stage (BbdDelay's own grain knob
  // reaches 1.0, but it has no dirac-peak pin). Wave 4: BBD Squash (6) runs a
  // coarser 0.60 blend of its own (the crushed-grain half of its texture split
  // from Grain Waver); BBD (2) keeps the shared 0.45 (the dirac pin).
  static constexpr double kBBDGrainBlend = 0.45;
  static constexpr double kSigBBDGrainSquashBlend = 0.60;  // mode 6 only
  // Wave 5: Grain Waver (3) runs its own slightly-coarser blend (0.52, the
  // "crushed" half of its brand between BBD's 0.45 and Squash's 0.60). The
  // user ear-check: at Mod=0 BBD and Grain Waver sounded similar -- the
  // shared grain bed masked the base glide even after the deeper
  // kSigGrainWaverBase waver (measured: base 10.5 alone moved the 2<->3
  // Mod=0 nrmsd only +0.012/+0.002 on noise/sustained -- the bed dominates;
  // the blend moves it on ALL stimuli). Mode 3-only, so the dirac pin
  // (which measures mode 2 through the shared 0.45) is untouched.
  static constexpr double kSigBBDGrainWaverBlend = 0.52;  // mode 3 only
  // Wave 2: the write-noise amp 2e-3 -> 1.2e-3 and the source now rides a
  // kSigBBDNoiseLpHz one-pole (the user ear-check: the raw xorshift white
  // read as HF hiss in BBD/Grain Waver/BBD Squash) -- darker chip grit, still an
  // accumulating floor on silence (BbdSignatureNoiseFloorAccumulatesOnSilence).
  static constexpr double kSigBBDNoiseAmp = 1.2e-3;
  static constexpr double kSigBBDNoiseLpHz = 3000.0;
  // Clock feedthrough: the charge-injection tick per grain clock. Wave 2:
  // 3.16e-4 -> 1.0e-4 (the 12 kHz / 6 kHz tick rate read as HF background
  // fizz in BBD/Grain Waver/BBD Squash/Shiny Tape; the tick stays -- the pins
  // BbdSignatureNoiseFloorAccumulatesOnSilence /
  // ChromeTapeFeedthroughTicksOnSilence keep >1e-6 rms on silence).
  static constexpr double kSigClockFeedthrough = 1.0e-4;
  // BBD Squash (ex BBDuck) compander pump (the bbdchorus compressor/expander
  // law, downward only): fast-vs-slow envelope mismatch = the NE570
  // breathing. Wave 4: 15/250 -> 10/400 ms -- a deeper, slower-breathing pump
  // that is clearly audible at defaults (measured ripple 2.7x -> 4.0x window
  // rms ratio), separating it from Grain Waver's texture.
  static constexpr double kSigBBDDuckFastMs = 10.0;
  static constexpr double kSigBBDDuckSlowMs = 400.0;
  // Bloom reverse-gate envelope: gain = 1 + k*(slowEnv - fastEnv) -- dips
  // at an onset, blooms through a decay (the dub reverse-throw flavour);
  // steady state converges to EXACTLY unity (the BiquadNoon pin). Wave 4:
  // k 0.30 -> 0.55 and the slow TCs 400/900 -> 110/420 ms -- at the old
  // depth/TCs the swell never tracked the 300 ms default rhythm (the user
  // ear-check: "Bloom ~ Digital even with Mod up"; the sustained-tone nrmsd
  // vs Digital measured 0.287). The envelope still reads transparent at
  // steady state; the identity now also carries the wet smear below.
  static constexpr double kSigRevEnvK = 0.55;
  static constexpr double kSigRevEnvFastAttackMs = 5.0;
  static constexpr double kSigRevEnvFastReleaseMs = 60.0;
  static constexpr double kSigRevEnvSlowAttackMs = 110.0;
  static constexpr double kSigRevEnvSlowReleaseMs = 420.0;
  // Wave 4: Bloom's always-on wet-side diffusion smear -- a 4-state allpass
  // (|H|=1, level-safe) after the envelope gain, so the repeats stay diffuse
  // and lush even when the swell flattens at steady state.
  static constexpr double kSigBloomSmearFeedback = 0.9;
  // Drifter: organic band-limited random walk (the StudioChorus organic law:
  // deterministic white fill, 64-wide moving-average smoothing, peak
  // renormalised) drifting the tap, plus the quiet half-time ghost tap.
  static constexpr double kSigGhostDriftMs = 0.30;
  static constexpr double kSigGhostHz = 0.21;  // table traversal rate
  static constexpr double kSigGhostTapLevel = 0.045;
  // LoFi digital lo-fi (the WetDelayBuffer law: 2x companding gain + TPDF
  // dither around the quantise grid, ditherAmp = 0.5/levels) -- LoFi keeps
  // the 12-bit + 24 kHz hold staircase as ITS identity. Wave 6: the 13-bit
  // "Clarity/Sheen" rung (kSigClarityLevels) and the L<->R crosstalk bleed
  // (kSigCrosstalk) are RETIRED with the mode-11 rebuild (Sheen -> the
  // optical Opto voice); the quantise/dither laws stay for LoFi, and the
  // crosstalk law lives on in WetDelayBuffer (RackDelay).
  static constexpr int kSigLoFiDiv = 2;       // 24 kHz hold at 48 kHz
  static constexpr double kSigLoFiLevels = 4096.0;    // 12-bit
  // Wave 5 warmth whisper for Crystal (Wave 6: Sheen's 0.20 dose retired
  // with the mode-11 rebuild -- Opto's colouration is now the in-loop
  // optical detector and the dirt ladder was re-placed by measurement).
  // Crystal stays surgical: the smallest dose in the family and the stage
  // is tonal -- zero grain/noise/transport. The dose is inaudible AS dirt;
  // it is measurable colouration (the dirt ladder keeps the rungs ordered).
  static constexpr double kSigCrystalWarmthK = 0.05;
  // Wave 6: mode 11 "Opto" REPURPOSES the retired Sheen warmth slot -- the
  // in-loop optical detector alone measures 0.00000 on the dirt ladder (a
  // static GR on steady material adds no harmonics), and the ladder must
  // place every mode strictly (AnalogDirtLadderStaysInsideTheFence). The
  // whisper keeps a rung between Bloom and Analog and adds the family's
  // always-on chord-band colouration under the optical squeeze (the dose is
  // an ear-check flag; the re-placed ladder is measured at the pin).
  // Strength pass: 0.15 -> 0.18 -- the deeper detector (depth 0.5) pins the
  // train quieter (less warmth deviance = less dirt) and would drop the rung
  // under Crystal's; the slightly richer whisper restores the measured
  // 0.00044 rung (Crystal x1.05 = 0.00041 < 0.00044 < FET x1/1.05 = 0.00058).
  static constexpr double kSigOptoWarmthK = 0.18;
  // Shiny Tape (ex ChromeTape), Wave 4 chrome-tape character: the bias-
  // oscillator leak (the 3137 Hz ring-mod, inharmonic prime-ish rate -- its
  // DEPTH scales with Comp/colorDrive: kSigChromeBiasFloor + colorDrive),
  // the extended-HF gloss shelf, the asymmetric chrome saturation (higher
  // polarity-dependent knees than the old symmetric 0.8 rail, same 1.6
  // ceiling) and the clock feedthrough ticks (slower than the BBD grain
  // clock). No hiss bed -- that is Tape's territory.
  static constexpr double kSigChromeRingHz = 3137.0;
  static constexpr double kSigChromeRingDepth = 0.03;
  static constexpr double kSigChromeBiasFloor = 0.5;   // ring depth at Comp=0
  static constexpr double kSigChromeGlossHz = 6800.0;  // HF gloss shelf pole
  static constexpr double kSigChromeGlossMix = 0.32;   // gloss shelf depth
  static constexpr double kSigChromeKneePos = 1.0;     // + knee (asymmetric)
  static constexpr double kSigChromeKneeNeg = 0.8;     // - knee (magnitude)
  static constexpr double kSigChromeClipCeiling = 1.6; // shared asymptote
  static constexpr int kSigChromeClockDiv = 8;
  // Analog: capstan-style cutoff wobble on the warm biquad (the Delay.cpp
  // magnetic capstan coupling idea, run at a fixed rate so the character is
  // always-on) + gentle saturation (unity small-signal slope). Wave 5: the
  // user ear-check asked for "a bit warmer/dirtier (but not dirty to the point
  // of BBD or tape)" -- three wet-side doses, all inside the fence (no hiss
  // bed, no transport wow beyond the existing capstan, no BBD grain):
  //   - the low-mid BODY boost: a one-pole lowpass copy mixed in (the
  //     chromeGloss_ shelf law mirrored -- the metallicPeak coefficient set
  //     MEASURED as an inverting cut at 280 Hz/Q0.8, so the body rides a
  //     one-pole instead: +~1.6 dB at 220 Hz, ~0 dB above 1 kHz);
  //   - the even-order warmth whisper (warmthStep, the FET/Bloom law at a
  //     smaller k -- the 2nd-harmonic "warmth" tanh's odd order cannot give);
  //   - sat gain 1.2 -> 1.65: the harmonic dirt ~x1.9 (tanh order-3), the
  //     measured (H2+H3)/H1 stays clearly below Squash's 0.0098 (dirt ladder).
  static constexpr double kSigAnalogWowHz = 0.17;
  static constexpr double kSigAnalogWowDepth = 0.08;
  static constexpr double kSigAnalogSatGain = 1.6;
  static constexpr double kSigAnalogBodyHz = 300.0;
  static constexpr double kSigAnalogBodyMix = 0.30;
  static constexpr double kSigAnalogWarmthK = 0.10;
  // Phase: the LFO-driven allpass ladder (SRFilters firstOrderAllPass law,
  // H(z) = (c + z^-1)/(1 + c*z^-1)) in a PARALLEL blend -- |H| = 1 per section
  // keeps the blend bounded and the loop untouched. diffSize scales the
  // section count (the Wave 0 2/4 law); Mod and Density deepen the sweep.
  static constexpr double kSigPhaserHz = 0.31;
  static constexpr double kSigPhaserMix = 0.5;
  static constexpr double kSigPhaserACenter = 0.72;
  static constexpr double kSigPhaserDepth = 0.18;
  static constexpr double kSigPhaserDepthPerMod = 0.20;
  static constexpr double kSigPhaserDepthPerDensity = 0.02;
  // Crystal (Quartz): the glassy crystal peak (wet-only peaking, the
  // metallicPeak law) -- zero grain/noise by design. Wave 4: deeper and
  // sharper (the identity gate: Crystal must not read as Digital at Mod=0;
  // the measured 10 kHz sparkle ratio went 1.5x -> 2.5x, the pin's floor is
  // 1.1x). The Lagrange-5 read is GONE (Wave 4: the moving-read kernel
  // variance measured as the dominant Mod-on noise source; every mode reads
  // through readAt now).
  static constexpr double kSigQuartzPeakHz = 10000.0;
  static constexpr double kSigQuartzPeakQ = 1.8;
  static constexpr double kSigQuartzPeakDb = 3.5;
  // Wave 5: the quartz OVERTONE -- a second, narrower in-band peak below the
  // 10 kHz sparkle. The family ear-check: the 10 kHz peak is out of band for
  // harmonic material (chord partials top ~3.5 kHz), so Crystal read ==
  // Digital there; a real quartz plate carries overtone structure, and the
  // in-band overtone is Crystal's spectral signature (surgical: LTI peak only,
  // zero grain/noise, the brand fence). metal2_ holds its state (metal_ is
  // busy with the 10 kHz peak in this mode).
  static constexpr double kSigQuartzOvertoneHz = 3150.0;
  static constexpr double kSigQuartzOvertoneQ = 2.8;
  static constexpr double kSigQuartzOvertoneDb = 9.0;
  // Lush: normalised companding VCA (the NE570 flavour): g = (1+ref)/
  // (1+thr) -- unity at the reference level, compresses above, lifts the
  // quietest material gently. Loop gain <= 0.9*(1+ref) < 1 at the fb clamp
  // (Wave 4: ref 0.05 -> 0.09 -- the breathing is audible at defaults;
  // 0.9*1.09 = 0.981 stays under 1). The in-loop release also slowed (~42 ms)
  // so the pump tracks the phrase, not the cycle.
  static constexpr double kSigRichCompRef = 0.09;
  // Wave 2 modulation-source smoothing (the user ear-check: the Pitch-family
  // and Quartz Mod read noisy/harsh). ONE-SHOT one-pole on the modulation
  // SOURCE before it reaches the tap -- the ConvolutionReverb tap-read law
  // (kModTapTauMs = 5.0 ms, ConvolutionReverb.h:189; the one-pole-on-the-
  // layer-sum variant that killed the re-emitted transient edges, the
  // layer-FEED one-pole being the dead variant). It passes the waver band
  // (mod rates <= 20 Hz) and strips the signal-rate artefacts: the resampler
  // `rs` carries the dry signal's FULL bandwidth into the tap (audio-rate
  // tap jitter = harshness on noise/percussive material), and the Quartz
  // noise-LFO re-target kinks tick at high ModRate. 5 ms -> ~32 Hz corner.
  static constexpr double kSigModSmoothMs = 5.0;
  // Crystal Mod depth weight: the noise-LFO waver at full kModWobbleMs depth
  // (288 samples at mod=1) is a heavy in-loop FM (sideband splatter on the
  // glassy crystal peak = the "harsh" read). Wave 4: 0.5 -> 0.3 -- with the
  // Lagrange-5 read gone (readAt everywhere) this closes the Mod-on HF-noise
  // gate: Crystal's 15 kHz+ band floor now measures BELOW Digital's at both
  // Mod=0.5 and Mod=1 (was +6.4% hfRatio over Digital; now within +0.7%).
  // ModIsLive keeps its >0.01 relRms margin with room to spare.
  static constexpr double kSigQuartzModWeight = 0.3;

  // --- Wave 3 signature constants (modes 17-19). ---------------------------
  // Tremolo (17): the engine's FIRST amplitude modulator -- a triangle LFO
  // at the Mod Rate gates the wet gain (the bbdchorus lfos triangle law,
  // run as an amplitude gate instead of a tap driver). House law: the
  // character is always-on -- Mod Depth scales the depth over a modest base
  // (the mode must sound like Tremolo at Mod=0).
  static constexpr double kSigTremBaseDepth = 0.45;
  // Opto (18; Wave 6: mode 11 "Opto" shares this law + these constants):
  // the OPTO compressor's detector law (plugin/include/effects/
  // compressor/opto/Compressor_Opto.h detectorOpto): a fast LED follows the
  // signal POWER (x^2 -- the real photocell metric), a slow cell follows the
  // LED (charge = attack, recovery = release -- the optical lag), and the GR
  // curve is the optical cell's soft family re-anchored at a fixed depth. Downward
  // only (gr <= 1) -> the loop gain stays <= fb < 1 at the clamp.
  static constexpr double kSigOptoLedMs = 1.0;      // the Compressor's 1 ms LED
  static constexpr double kSigOptoAttackMs = 10.0;  // cell charge (opto-ish)
  // STRENGTH PASS (the ear-check: the optical voice "could be stronger"):
  // depth 0.3 -> 0.5 and release 300 -> 450 ms. Measured: hot-signal gain
  // -7.6 -> -10.5 dB, burst early/late 0.550 -> 0.435 (longer optical memory
  // = the audible swell), chord pump unchanged in shape. The threshold stays
  // 0.12 (the sweep showed 0.09/0.08 deepen the steady-state squeeze but drag
  // FET<->Opto under the family floor -- the two compressors converge -- and
  // drop the Opto dirt rung under Crystal's); depth 0.6 was measured too deep
  // (FET<->Opto 0.164, 10% over the floor). The silky colour whisper rises
  // 0.15 -> 0.18 to hold the dirt rung in the (Crystal x1.05, FET /1.05)
  // window as the deeper detector pins the train quieter (measured 0.00044).
  // WAVE-7 (the ear-check: "opto still isnt really compressing much"): release
  // 450 -> 800 ms. At 450 the cell recovers between ~300 ms-spaced repeats, so
  // the squeeze was a flat one-time squash per echo; at 800 the cell holds
  // charge ACROSS the train and each repeat is squeezed deeper than the last
  // (echo-3..6 measured 2.5-7.8 dB deeper than the 450 profile; the burst
  // early/late pin deepened 0.435 -> 0.607 = the audible program dependence).
  // Depth 0.6/0.7/0.8 and threshold 0.10 were re-swept on top of the Wave-7
  // matched makeup and REJECTED: depth 0.6+ drops the Opto dirt rung under
  // Crystal's (x0.90/x0.74/x0.62 vs the x1.05 fence) and eats the FET<->Opto
  // margin (0.1696 alone; 0.1539 combined with release 600); threshold 0.10
  // -> rung x0.82 + the pair at 0.1504 (0.3% margin). Release is ladder-safe
  // by construction: the steady-state cell equilibrium is the LED level
  // regardless of the release coefficient, so rung 11 measures 0.00043-0.00044
  // across releases 450-1000. Release 1000 was rejected too: the train tail
  // goes effectively silent (-26 dB under Digital) and the margins shrink
  // (pair 0.1740, early/late 0.671).
  static constexpr double kSigOptoReleaseMs = 800.0;  // cell recovery (opto slow)
  static constexpr double kSigOptoThreshold = 0.12;   // linear cell-level knee
  static constexpr double kSigOptoDepth = 0.5;        // GR curve coefficient
  // Wave-7 program-dependent makeup for the SHARED optical detector (modes
  // 11 + 18; the user ear-check: "once it starts compressing on repeats it
  // will also need a slight volume bump to them" -- measured: the optical
  // repeats sit -10..-14 dB under Digital at equal settings). Same law as
  // kSigFetMakeupK: wet-side, out of the loop, engagement MEMORY (1 - g
  // riding optoMkEnv_, fast-follow/slow-release -- see the kSigFetMakeupK
  // note for why an output-time-only key misses the echo train), exactly
  // unity while the cell is below the knee (nn <= 1 -> g == 1 -> env 0).
  // The optical g is the smoothest detector in the engine (800 ms cell), so
  // the lift rides the swell without jitter. Wave-7 chosen dose: 0.6, MATCHED
  // to kSigFetMakeupK (the pair fence is relative-lift driven -- see that
  // note). Measured: echo-1 +1.6 dB vs the shipped profile while the deeper
  // release-800 cell parks echo-3..6 5-8 dB down = the squeeze stays audible
  // and the first repeats get the user's "slight volume bump".
  static constexpr double kSigOptoMakeupK = 0.6;
  // The makeup memory's release TC (see kSigFetMakeupRelMs): matched 2000.
  static constexpr double kSigOptoMakeupRelMs = 2000.0;
  // Opto Tape (18) core detune: mode 18 runs the shared tapeCoreStep law at
  // its OWN core gain, deeper than the Tape/Worn 1.25 -- the same soft-knee
  // shape at a different knee point is a DIFFERENT realised colour (rounder,
  // denser), which is the point: 18's tape character must not read as Tape's.
  // Unity small-signal is structural (tanh(k*x)/k has slope 1 at zero for any
  // k), so the TapeSaturationIsUnityAtSmallSignal law holds for any detune.
  static constexpr double kSigOptoTapeCoreGain = 1.7;
  // Trance Gate (19): the Duck family's RHYTHMIC gate -- a rate-locked
  // 8-step pattern (one cycle per Mod Rate period -> 8 chops per cycle) x
  // the side-chain dip (the duck stage's 3-band detector via sidechainLevel)
  // through a hard attack/release envelope. Duck-knob decision (documented):
  // the Duck knob maps to gate DEPTH -- always-on base + knob, like every
  // other signature -- so the knob stays LIVE in this mode (grey-out set is
  // 3/6/10/19, not 3/6/10).
  static constexpr double kSigTranceBaseDepth = 0.5;
  static constexpr double kSigTrancePattern[8] = {1.0, 0.0, 0.65, 0.0,
                                                  0.9, 0.25, 0.75, 0.0};
  static constexpr double kSigTranceAtkMs = 1.0;  // hard-ish gate envelope
  static constexpr double kSigTranceRelMs = 5.0;

  struct Params {
    double timeMs = 300.0;    // base echo time
    double feedback = 0.5;    // echo decay per pass
    double tone = 0.5;        // high-cut on the feedback (0 = bright, 1 = dark)
    double spread = 0.0;      // 0 = L/R same time; 1 = L 0.5x, R 1.5x
    double mod = 0.0;         // noise-LFO / wobble DEPTH (0 = off)
    double modRate = 0.5;     // 0..1 -> Hz (modRateHz)
    int mode = 0;             // 0..19 (kNumModes)
    double density = 0.0;     // 0..4 sub-variant (4 = wide)
    double ducking = 0.0;     // 0..1 side-chain duck depth -- Wave 4: GLOBAL
                              // (every mode except Trance Gate, where it is
                              // the gate depth); 0 = bit-transparent
    double eqLow = 0.0;       // 0..1 high-pass blend on the repeats (EQ Low)
    double diffSize = 0.5;    // 0..1 allpass diffusion size (4-state .. 13-stage)
    double colorDrive = 0.0;  // 0..1 soft-clip drive on the repeats (COLOR Drive)
    double colorAge = 0.0;    // 0..1 delay-dependent darkening (COLOR Age)
    int style = 0;           // 0=Single, 1=Dual, 2=Ratio, 3=PingPong, 4=Quad
    bool tapA = false;       // Taps A-D: 4 extra taps at related times
    bool tapB = false;
    bool tapC = false;
    bool tapD = false;
    bool dcBlock = false;     // armed in the production chain (ChainBlock::
                              // studioDelayParams), off in the standalone
                              // engine so the pure math stays pinnable
    double width = 0.5;       // 0..1 stereo width of the wet (M/S fold, scheme
                              // (a)): 0 = mono mid (L == R), 0.5 = native
                              // stereo (bit-identical), 1 = extended (2x side).
                              // APPENDED before air: the aggregate is positional.
    double air = 0.0;         // 0..1 wet-side high-shelf sparkle on the repeats
                              // (Air): 0 = off (bit-identical), 1 = +6 dB at the
                              // kAirShelfHz corner. APPENDED LAST: the aggregate
                              // is positional (ChainBlock::studioDelayParams).
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  /** Lane hint: 0 = left side of the pair, 1 = right. Keeps the spread split
      consistent in mono-chain vs stereo-chain mode (see Delay::setLane). */
  void setLane(int lane);
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const;
  const Params& params() const { return params_; }

 private:
  struct Ring {
    std::vector<float> buf;
    uint32_t size = 0, mask = 0, write = 0;
    void init(uint32_t minSize) {
      uint32_t n = 1;
      while (n < minSize) n <<= 1;
      size = n;
      mask = n - 1;
      buf.assign(static_cast<size_t>(n), 0.0f);
      write = 0;
    }
    void clear() {
      std::fill(buf.begin(), buf.end(), 0.0f);
      write = 0;
    }
  };

  // Fractional ring read (linear interp between the two samples behind the
  // live write head); exactly the integer tap at a whole-number position.
  float readAt(const Ring& ring, uint32_t writePos, float tapSamples) const;

  // --- Primitives (see the class comment for what each does) ---
  float lcg();                        // 15-bit LCG, out in [-1, 1) (mutates lcgState_)
  void advanceNoiseLFO(float rate);        // 3-voice LCG noise-LFO
  float noiseLfoSum() const;               // weighted sum of the 3 voices
  void advanceWobble(float rate);          // 4-point tape wobble driver
  float wobbleSum() const;                 // weighted sum of the 4 voices
  // Filters (all causal):
  void lpCascade13(float& y, float x, float alpha, float* state) const;
  void twoStateAllpass(float& y, float x, float g, float* state) const;
  void fourStateAllpass(float& y, float x, float g, float* state) const;
  void thirteensAllpass(float& y, float x, float g, float* state) const;
  void resonantBiquadLp(float& y, float x, float f, float q, float* state) const;
  void metallicPeak(float& y, float x, const double* coef,
                    float* state) const;  // coef = {b0, b1, b2, a1, a2}
  // Peaking-EQ coefficients (the RBJ law). metallicPeak runs per-sample, so
  // its sin/cos/pow live HERE (precomputed in prepare), not in the audio path.
  void peakCoefficients(float f, float q, double dbGain, double* coef) const;
  // Wave 1 signature helpers:
  void phaserAllpass(float& y, float x, float c, float* state) const;  // |H|=1
  float tapeCoreStep(float x, int ch);          // NAB E -> tanh -> D (double state)
  float warmthStep(float y, int ch);            // Wave 5 even-order warmth whisper
  static float quantizeDither(float x, float levels, float dither);  // WetDelayBuffer law
  static float ditherPair(uint32_t& rng);       // TPDF (two uniform draws)
  static float xorshiftUnit(uint32_t& s);       // BbdDelay-law noise, [-1, 1)
  float softClipLut(float x) const;        // exp-quant soft clip (LUT)
  void levelFollower(float& y, float x, float* state) const;  // soft-knee
  float sidechainLevel(float x);           // 3-band side-chain level detector
                                           // (the duck stage's bands; shared
                                           // by duckEnvelope and Trance Gate)
  float duckEnvelope(float x);             // 3-band side-chain duck gain
  // Pitch: a causal polyphase fractional resampler (linear, no look-ahead).
  // `line` is a 4-float per-channel delay line, `phase` a 1-float phase that
  // advances by `phaseStep` per sample (the Mod Rate; the pre-wave fixed
  // 0.5-per-sample ramp made ModRate dead in these modes).
  void resampleTap(float& y, float x, float* line, float* phase, float phaseStep);
  void seedNoiseLFO();                   // deterministic noise-LFO start
  // (shared by prepare() and reset() so a reset instance renders
  //  identically to a fresh one)
  void seedSignatureState();             // Wave 1: deterministic signature start
                                         // (prepare() AND reset())
  void buildOrganicTable();              // Wave 1: one-shot organic walk table
                                         // (prepare() only -- the table never
                                         //  re-fills, the StudioChorus law)

  // --- State ---
  std::vector<Ring> rings_;
  double sampleRate_ = 0.0;
  double delaySamples_ = 0.0;        // target delay time (samples)
  double currentDelaySamples_ = 0.0; // actual tap (slewed toward the target)
  double slewStep_ = 0.0;
  int slewLeft_ = 0;
  bool primed_ = false;
  double targetOffsetSamples_ = 0.0; // L/R half-offset (spread), target
  double offsetSamples_ = 0.0;       // actual offset (slewed)
  double offStep_ = 0.0;
  int offLeft_ = 0;
  int lane_ = 0;
  // DC blocker state (the real per-channel one-pole, the Delay.cpp form):
  //   y[n] = (1-a)*y[n-1] + (1-a/2)*(x[n] - x[n-1]),  a = dcA_.
  // The pre-wave `(1-a)*delayed` was a stateless ~0.99 scalar gain -- it
  // removed no DC. dcA_ is set in setParams when dcBlock is armed.
  float dcY1_[kMaxChannels] = {0.0f, 0.0f};
  float dcX1_[kMaxChannels] = {0.0f, 0.0f};
  double dcA_ = 0.0;
  Params params_;

  // Per-mode stage flags (set in setParams; see the class comment).
  bool useCascade_ = false;   // 13-pole LP tone (Digital/LoFi/Quartz)
  bool useBiquad_ = false;    // resonant LP (FET/Drifter/Opto/ChromeTape/
                              // Lush/Analog/Bloom)
  bool useBbd_ = false;       // 1/T time<->tone law (BBD/Grain Waver/BBD Squash)
  bool useTapeSat_ = false;   // exp-quant soft-clip LUT (Tape/BBD Squash/Worn Tape)
  bool useWobble_ = false;    // 4-pt wobble driver (Tape/BBD Squash/Worn Tape)
  bool useDuck_ = false;      // side-chain ducking -- Wave 4: GLOBAL (every
                              // mode except Trance Gate 19; the depth guard
                              // keeps 0 bit-transparent)
  bool useLevelFol_ = false;  // loop level follower (LoFi/Bloom)
  bool useResample_ = false;  // polyphase resample tap (Pitch/Grain Waver/Lush;
                              // Wave 1: always-on base waver, Wave 4: per-mode
                              // base scaling, Mod adds depth)
  bool diffusionOn_ = false;  // allpass diffusion (density > 0)
  float duckDepth_ = 0.0f;
  // Per-mode tone constants (set in setParams): the 7 biquad modes each get
  // their OWN cutoff + resonance (not one shared filter), and the 3 cascade
  // modes each get their OWN 1-pole alpha, so the personalities separate.
  // Digital/Quartz cascade laws are HALF-WAVE (darkening only above noon ->
  // the factory preset is noon-transparent per repeat); LoFi keeps its
  // full-range law (the damping is the mode's character).
  float biqFreq_ = 1000.0f;    // per-mode biquad LP cutoff (Hz)
  float biqQ_ = 1.0f;          // per-mode biquad LP resonance
  float cascadeAlpha_ = 0.95f; // per-mode cascade 1-pole alpha
  float hpAlpha_ = 0.0f;    // 1-pole HP coeff (100 Hz pole, EQ Low)
  // BBD law (modes 2/3/6, set in setParams -- the delay/Delay.cpp bbdLawNorm_
  // pattern): norm = bbdLawNorm_ / tapSamples clamped to [bbdNormMin_, pi];
  // alpha = norm / (1 + norm). Both are sample-rate aware.
  double bbdLawNorm_ = 0.0;
  double bbdNormMin_ = 0.0;

  uint32_t lcgState_ = 0x269ec3;     // LCG seed (the 15-bit LCG)
  // 3-voice noise-LFO (delay modulation; Digital/LoFi/Quartz/Pitch family):
  // each voice LINEARLY INTERPOLATES between its previous and current random
  // value across its wrap period -- a continuous random-walk LFO at the Mod
  // Rate. (The pre-wave step-only output sat constant between wraps: at the
  // default 1 Hz rate the first wrap was ~20 s away, so Mod was bit-dead.)
  // seedNoiseLFO() gives every instance a deterministic, already-moving start.
  float noiseOut_[3] = {0, 0, 0};
  float noisePrev_[3] = {0, 0, 0};
  float noisePhase_[3] = {0, 0, 0};
  // 4-point tape wobble driver (wow/flutter; Tape/BBD Squash/Worn Tape family).
  float wobbleOut_[4] = {0, 0, 0, 0};
  float wobblePhase_[4] = {0, 0, 0, 0};
  float wobbleStep_[4] = {0, 0, 0, 0};

  // Filter state (per channel): 13-pole LP cascade (13 states), 2-state allpass
  // (2 states), 4-state allpass (4 states), 13-stage allpass (13 states),
  // resonant biquad LP (2 states). L/R pairs.
  std::vector<float> lpCascade_;   // 13 * 2
  std::vector<float> ap2_;         // 2 * 2
  std::vector<float> ap4_;         // 4 * 2
  std::vector<float> ap13_;        // 13 * 2
  std::vector<float> biquad_;      // 4 per channel (x1, x2, y1, y2)
  std::vector<float> metal_;       // 4 per channel (ChromeTape peaking-EQ state)
  std::vector<float> metal2_;      // 4 per channel (Wave 5: Quartz overtone
                                   // peaking-EQ state -- metal_ is busy with
                                   // the 10 kHz peak in mode 15)
  std::vector<float> bbdLp_;       // 1 per channel (BBD fc~1/T law 1-pole state)
  std::vector<float> toneLp_;      // 1 per channel (Tone-knob 1-pole state)
  std::vector<float> hp_;        // 1 per channel (EQ Low high-pass state)
  std::vector<float> airBiq_;    // 4 per channel (x1, x2, y1, y2) -- Air shelf
  bool airOn_ = false;           // Air stage gate (params_.air > 0; 0 skips the
                                 // shelf bit-identically, the Width guard law)
  float airB0_ = 1.0f, airB1_ = 0.0f, airB2_ = 0.0f;  // RBJ high-shelf coeffs
  float airA1_ = 0.0f, airA2_ = 0.0f;  // (setParams; rate-dependent, normalized)
  std::vector<float> ageLp_;     // 1 per channel (COLOR Age low-pass state)
  std::vector<float> wetL_;     // numSamples (STYLE MS/Single recombine)
  std::vector<float> clipLut_;     // 64-entry soft-clip LUT (unity small-signal slope)
  std::vector<float> levelFol_;    // 2 * 2 (threshold state)
  float duckLevel_ = 1.0f;         // side-chain duck envelope state (1.0 = no
                                   // ducking; matches reset() so a fresh and a
                                   // reset instance start identical)
  float duckSc_[3] = {0, 0, 0};    // 3-band side-chain level states
  // Pitch resampler: a small causal polyphase line (delay + phase).
  std::vector<float> pitchBuf_;    // 2 * 4 (a short per-channel resample line)
  float pitchPhase_[2] = {0, 0};
  float rsPhaseStep_ = 0.0f;       // resample read-phase step per sample
                                   // (modRateHz/sampleRate; set in setParams)
  // Phaser ladder (Phase): 4 allpass sections (2 states each) per channel.
  std::vector<float> phaser_;      // 2 * 8
  // Wave 4 signature state: Shiny Tape HF-gloss one-pole + Bloom wet smear.
  std::vector<float> chromeGloss_; // 1 * 2 (gloss lowpass state per channel)
  std::vector<float> bloomAp_;     // 4 * 2 (Bloom 4-state allpass per channel)
  // Wave 5: even-order warmth mean tracker (the warmthStep modes; seeded by
  // seedSignatureState in prepare() AND reset()).
  std::vector<float> warmMean_;    // 1 per channel (slow mean of y^2)
  std::vector<float> analogBody_;  // 1 per channel (Analog low-mid body one-pole)

  // --- Wave 1 signature state (all pre-allocated; seeded deterministically
  // by seedSignatureState() in prepare() AND reset() -- the fresh==reset law).
  // Per-mode signature coefficient taps laws (set in setParams).
  float digTriStep_ = 0.0f;      // Digital triangle phase step (Hz/sr)
  float digTriSamp_ = 0.0f;      // Digital triangle depth (samples)
  float pitchBaseSamp_ = 0.0f;   // Pitch-family always-on wobble base (samples)
  float warmK_ = 0.0f;           // Wave 5 warmth depth (modes 4/7/11/15/16/18; setParams)
  float tapeCoreG_ = static_cast<float>(kSigTapeCoreGain);  // tape-core gain (mode-18 detune; setParams)
  float warmMeanA_ = 0.0f;       // Wave 5 warmth mean-tracker one-pole (setParams)
  float analogBodyA_ = 0.0f;     // Wave 5 Analog body one-pole coeff (setParams)
  float tapeWowSamp_ = 0.0f;     // Tape 3-LFO wow depth (samples; mode-scaled)
  double tapeWowInc_[3] = {0, 0, 0};  // TapeEcho 0.05/0.7/4.3 Hz rates
  float organicStep_ = 0.0f;     // Drifter organic-table traversal step
  float ghostDriftSamp_ = 0.0f;  // Drifter drift depth (samples)
  double ringModInc_ = 0.0;      // ChromeTape ring-mod phase step
  int bbdClockDiv_ = 4;          // BBD S&H hold divisor (BbdDelay law)
  int chromeClockDiv_ = 8;       // ChromeTape feedthrough divisor
  int lofiDiv_ = 2;              // LoFi 24 kHz hold divisor
  float bbdNoiseAmpS_ = 0.0f;    // BBD write noise: kBBDNoiseAmp*sqrt(1-fb^2)
  float tapeCeilAlpha_ = 1.0f;   // 15 kHz tape-ceiling 1-pole
  float hissCoef_ = 0.0f;        // 3 kHz hiss-bed 1-pole
  float tapeBedAmp_ = 0.0f;      // bed gain (Tape vs Worn Tape)
  double notchProb_ = 0.0;       // dropout trigger probability per sample
  uint32_t notchThreshold_ = 0;  // probability as a uint32 threshold
  // NAB shelf coefficients (the Delay.cpp tapeCoreStep law; doubles -- the
  // b/a spread is ~1e-9, finer than float).
  double tEb0_ = 1.0, tEb1_ = 0.0, tEa1_ = 0.0;  // E (zero 750, pole 3180)
  double tDb0_ = 1.0, tDb1_ = 0.0, tDa1_ = 0.0;  // D = 1/E
  float revFastA_ = 0, revRelA_ = 0;   // Bloom fast envelope coefficients
  float revSlowA_ = 0, revSlowRelA_ = 0;  // Bloom slow envelope coefficients
  float compFastA_ = 0, compSlowA_ = 0;   // BBD Squash compander envelope coefficients
  float phaserInc_ = 0.0f;       // Phase LFO phase step
  float phaserDepth_ = 0.0f;     // Phase coefficient swing (Mod/Density-added)
  // Wave 2 modulation-source smoothing (kSigModSmoothMs one-pole coefficient,
  // the ConvolutionReverb kModTapTauMs law): applied to the resampler `rs`
  // (Pitch/Grain Waver/Lush) and to the Crystal noise-LFO tap source.
  float modSmoothA_ = 0.0f;
  float glossA_ = 0.0f;           // Shiny Tape HF-gloss pole (kSigChromeGlossHz)
  float rsSmooth_[2] = {0.0f, 0.0f};   // per-channel rs smoother state
  float lfoSmooth_[2] = {0.0f, 0.0f};  // per-channel Quartz LFO smoother state
  // Mod-knob tap depth scale for the noise-LFO branch: 1.0 everywhere except
  // Quartz (kSigQuartzModWeight), set in setParams.
  float lfoSideScale_ = 1.0f;
  // BBD write-noise source one-pole (kSigBBDNoiseLpHz) -- per-channel state
  // (the xorshift stream is shared; the LP colours each channel's draw).
  float bbdNoiseLpA_ = 0.0f;
  float bbdNoiseLp_[2] = {0.0f, 0.0f};
  double analogWowInc_ = 0.0;    // Analog capstan cutoff-wobble step
  float lofiDitherAmp_ = 0.0f;   // WetDelayBuffer dither amps (0.5/levels)
  // Phases / counters / envelopes:
  float digTriPhase_[2] = {0.0f, 0.5f};  // Digital triangle (half-period L/R)
  std::array<float, 1024> organicTable_ {};  // Drifter band-limited random walk
  float organicPhase_[2] = {0.0f, 0.37f};    // per-channel walk positions
  double tapeWowPhase_[2][3] = {{0, 0, 0}, {0, 0, 0}};  // Tape 3-LFO phases
  double tapeCoreSt_[2][4] = {{0, 0, 0, 0}, {0, 0, 0, 0}};  // NAB E/D state
  float tapeCeilSt_[2] = {0.0f, 0.0f};
  float hissSt_[2] = {0.0f, 0.0f};
  uint32_t bedRng_ = 0x9e3779b9u;   // TapeEcho-law LCG (bed + dropouts)
  uint32_t notchRng_ = 0x5bf03635u;
  int notchRem_[2] = {0, 0};
  float notchTgt_[2] = {1.0f, 1.0f};
  float notchCur_[2] = {1.0f, 1.0f};
  float revEnvF_[2] = {0.0f, 0.0f};  // Bloom fast/slow envelopes
  float revEnvS_[2] = {0.0f, 0.0f};
  int bbdShCnt_ = 0;                 // shared BBD virtual clock (BbdDelay law)
  float bbdHold_[2] = {0.0f, 0.0f};  // held read per channel
  uint32_t bbdNoiseSt_ = 0x1234abclu;  // BBD write-noise xorshift state
  float compFast_[2] = {0.0f, 0.0f};   // BBD Squash compander envelopes
  float compSlow_[2] = {0.0f, 0.0f};
  int lofiCnt_ = 0;                  // shared LoFi 24 kHz clock
  float lofiHold_[2] = {0.0f, 0.0f};
  uint32_t lofiRng_ = 0xabcdef01u;   // LoFi dither RNG
  float ringPhase_[2] = {0.0f, 0.25f};  // ChromeTape ring-mod phases
  int chromeCnt_ = 0;                // ChromeTape feedthrough counter
  float phaserPhase_[2] = {0.0f, 0.0f};  // Phase LFO phases
  // Phase ladder: cos/sin of the per-section LFO offsets (0.9*s rad),
  // precomputed in prepare -- the per-sample path does one float sin/cos pair
  // and an angle-addition blend instead of a double cos per section.
  std::array<double, 4> phaserCosOff_ = {0, 0, 0, 0};
  std::array<double, 4> phaserSinOff_ = {0, 0, 0, 0};
  // metallicPeak coefficient sets (ChromeTape 2.5k/Q3/+6dB, Quartz
  // 10k/Q1.2/+2dB), precomputed in prepare -- the peaks are per-mode
  // constants, so no sin/cos/pow belongs in the audio path.
  std::array<double, 5> chromePeakCoef_ = {0, 0, 0, 0, 0};
  std::array<double, 5> quartzPeakCoef_ = {0, 0, 0, 0, 0};
  // Wave 5 metallicPeak coefficient set (Quartz overtone), precomputed in
  // prepare -- same CPU law. (Wave 6: the Sheen gloss set retired with the
  // mode-11 rebuild.)
  std::array<double, 5> quartzOverCoef_ = {0, 0, 0, 0, 0};
  float analogWowPhase_[2] = {0.0f, 0.0f};  // Analog cutoff-wobble phases
  float richThr_[2] = {0.0f, 0.0f};  // Lush compander threshold state
  // Wave 3 signature state (modes 17-19; seeded by seedSignatureState()).
  float tremPhase_[2] = {0.0f, 0.0f};    // Tremolo triangle phase (L/R sync)
  float optoLed_[2] = {0.0f, 0.0f};      // Opto LED (power follower)
  float optoCell_[2] = {0.0f, 0.0f};     // Opto cell (optical lag)
  // Wave-7 makeup memory (the wet-side program-dependent makeup's
  // engagement envelope; seeded 0 by seedSignatureState()): (1 - g) with a
  // fast-follow/slow-release one-pole -- the lift persists across the echo
  // train instead of dying with the output-time gain.
  float fetMkEnv_[2] = {0.0f, 0.0f};
  float optoMkEnv_[2] = {0.0f, 0.0f};
  float trancePhase_[2] = {0.0f, 0.0f};  // Trance Gate pattern phase
  float tranceEnv_[2] = {1.0f, 1.0f};    // Trance Gate hard envelope (open)
  float gateStep_ = 0.0f;      // Tremolo/Trance Gate phase step (Hz/sr)
  float tremDepth_ = 0.0f;     // Tremolo gate depth (base + Mod-scaled)
  float tranceDepth_ = 0.0f;   // Trance Gate depth (base + Duck-scaled)
  float optoLedA_ = 0.0f, optoAtkA_ = 0.0f, optoRelA_ = 0.0f;
  float optoInvThr_ = 0.0f;
  // Wave-7 makeup-memory release one-poles (the slow leg; the fast leg is
  // an instant follow of the smoothed gain -- see the detector blocks).
  float fetMkRelA_ = 0.0f, optoMkRelA_ = 0.0f;
  float tranceAtkA_ = 0.0f, tranceRelA_ = 0.0f;
  // Wave 6 FET detector (mode 4): the four-amp-sum envelopes + the feedback
  // tap's previous gain; the GR curves are LUT-built in prepare().
  float fetFast_[2] = {0.0f, 0.0f};    // fast pair (peak clamp)
  float fetSlow_[2] = {0.0f, 0.0f};    // slow pair (energy meter, power domain)
  float fetGrPrev_[2] = {1.0f, 1.0f};  // feedback tap: last applied gain
  std::vector<float> fetGrFastLut_;    // fast-leg GR curve over n
  std::vector<float> fetGrSlowLut_;    // slow-leg GR curve incl. the ratio swell
  float fetFastAtkA_ = 0.0f, fetFastRelA_ = 0.0f;
  float fetSlowAtkA_ = 0.0f, fetSlowRelA_ = 0.0f;
  float fetInvThr_ = 0.0f;
  // The GR-curve LUT lookup (linear interp over n; unity at/below the knee).
  float fetGrAt(const std::vector<float>& lut, float n) const;
};
