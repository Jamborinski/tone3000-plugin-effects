#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <cmath>

/**
 * UniMod: an ensemble-style opto phase-modulation effect ("Uni-Mod"), a
 * grey-box model built from published prior art cited by author/year/paper-id
 * only (DAFx-19 paper 31, a Geofex technology article on the optical ensemble
 * pedal, Parker & D'Angelo DAFx-13 vactrol resistance law). Clean-room: the
 * constants are tuned here, nothing is copied from any existing repo.
 *
 * Signal chain (per channel, wet only -- the chain does the dry blend):
 *   input -> asymmetric soft clipper (Drive) -> DC block -> 4 cascaded
 *   opto phase stages -> mode mixer (Chorus adds an internal dry leg,
 *   Vibrato runs wet-only through the 47k/220k ~-15 dB divider) -> Tone
 *   (shared Chorus/Tremolo design, noon bit-transparent) -> M/S Width ->
 *   wet out. Feedback recirculates the phase-stack output through a unit
 *   delay back into the stack input (loop gain hard-capped < 1).
 *
 * Phase stages: each stage is the S1 (grey-box paper) LDR/capacitor cell:
 *   Cp[n] staggered cell caps {0.015e-6, 0.22e-6, 470e-12, 0.0047e-6} F --
 *   the staggering is what creates the characteristic double-beat; a finite
 *   CDC (DC-block/"chorus" cap, ~10x Cp) per stage is ESSENTIAL (ideal
 *   all-pass is wrong for this effect: the finite CDC makes the sweeping
 *   high shelf that produces the throb). Per stage:
 *     wo  = (CDC + Cp)/(Rn*Cp*CDC)      (Rn = R_LDR + R6)
 *     Hcn = alpha*(kappaC*wo + s)/(wo + s)   (non-inverting leg)
 *     Hen = -beta*kappaE*wo/(wo + s)         (inverting leg)
 *     Hn  = Hcn + Hen,  kappaC + kappaE = 1.
 *   NOTE: with kappaC + kappaE = 1, summing Hcn + Hen WITHOUT the inverting
 *   beta leg gives Hn == 1 identically (dead); the beta leg carries the
 *   sign, which is what makes the section a live phase-shelf.
 * Discretised by bilinear transform pre-warped at wo; coefficients are
 * rebuilt at CONTROL RATE (every kControlPeriod = 64 samples) from the
 * smoothed LDR resistances and linearly interpolated between updates (the
 * LFO tops out at 7.6 Hz, so control rate is inaudible and avoids a
 * per-sample tan()/exp() storm).
 *
 * Lamp/LDR model: one shared LFO + lamp core for both channels. Drive
 * d(t) = Swirl(DC bias) + Intensity * lfoAmp(rate) * sin(phase) (lfoAmp
 * RISES with rate -- the original's Speed x Intensity coupling). A thermal
 * first-order integrator on d^2 (incandescent inertia) feeds a CdS
 * power-law resistance curve rescaled to the S1 Table-1 calibration swing
 * (~6-12 k bright .. 2.6-4.2 M dark per stage, per-stage mismatch like
 * unmatched cells), with S6-style asymmetric dynamics (fast light-up, slow
 * darkening, tau scaled by light level). Spread = per-channel LDR mismatch
 * (static curve offset + tiny thermal detune); Spread = 0 is bit-identical
 * between the two channels.
 *
 * Threading, like Chorus/StudioChorus: prepare() sizes everything from the
 * sample rate; setParams() on the message thread (plain scalar writes,
 * RT-safe); process() on the audio thread with ZERO allocation.
 * latencySamples() = 0 (house zero-latency law; no delay lines here).
 */
class UniMod {
 public:
  static constexpr int kMaxChannels = 2;
  static constexpr int kNumStages = 4;
  // LFO coefficients are rebuilt every kControlPeriod samples and linearly
  // interpolated in between (control-rate scheme; see class comment).
  static constexpr int kControlPeriod = 64;

  // Speed law: rateHz = kSpeedFloorHz * pow(kSpeedRatio, pow(s, kSpeedCurve)).
  // kSpeedCurve is tuned so noon (s = 0.5) lands at ~1 Hz while the ends hit
  // the original's 0.05..7.6 Hz range exactly.
  static constexpr double kSpeedFloorHz = 0.05;
  static constexpr double kSpeedCeilHz = 7.6;
  static constexpr double kSpeedCurve = 0.746;

  // Tone: the shared Chorus/Tremolo design (NOON = bit-transparent).
  static constexpr double kToneMid = 0.5;
  static constexpr double kToneDarkFmin = 1200.0;  // darkest LP corner (Hz)
  static constexpr double kToneBrightDb = 18.0;    // brightest shelf boost (dB)
  static constexpr double kToneShelfF = 2500.0;    // bright shelf corner (Hz)

  // Clipper (asymmetric soft saturation; drive = 0 is bit-transparent).
  static constexpr double kClipSlope = 2.0;   // soft-knee slope at full drive
  static constexpr double kClipAsym = 0.45;   // 0 = symmetric, 1 = extreme asym

  // Phase-cell values (S1, Table 1 region). CDC = kCdcRatio * Cp per stage.
  static constexpr double kStageCapF[kNumStages] = {0.015e-6, 0.22e-6,
                                                    470e-12, 0.0047e-6};
  static constexpr double kCdcRatio = 10.0;  // CDC/Cp (~10x Cp region)
  // Leg gains. The folded section Hn(s) = alpha*(s - z)/(s + wo) with
  // z = wo*(beta*kappaE - alpha*kappaC)/alpha has per-stage magnitude range
  // [alpha*min(1, z/wo), alpha*max(1, z/wo)]: with the old beta = 1.10 the
  // range was [0.911, 0.98] -- near-unity, so the 4-stage stack could never
  // dip to the match-trimmed dry level and the chorus notches bottomed out
  // around -14 dB no matter how far the LFO swept (2026-12 drama probe).
  // beta = 0.70 puts z/wo ~ 0.56: the stack can now reach ~0.55 in the
  // LF-shelf region, deep enough for <-20 dB cancellation notches against
  // the 0.5 dry leg, while the phase swing (180 deg -> 0 deg per stage) and
  // the |H| <= alpha loop-gain bound are unchanged.
  // alpha = 0.90 (was 0.98): the 4-stage stack's loudest instantaneous gain
  // is alpha^4 (0.92 -> 0.66, -1.4 dB); the deeper throb's constructive
  // crests then sit under the recalibrated in-chain no-clip guard. The LF
  // shelf that sets the notch interference level, alpha*(1-kappaE) -
  // kappaE*beta, is ~unchanged (0.551 -> 0.554), so the <-20 dB cancellation
  // notches survive; the loop-gain bound kMaxFeedback*alpha^4 = 0.64 keeps
  // FeedbackMaxStaysBounded strictly stable. (Measured: alpha 0.94 -> 0.90
  // moved the in-chain chord peak only -0.05 dB -- the crest is
  // phase-cancellation-limited, not gain-limited; see the mode-level guard
  // comment for the full arithmetic.)
  static constexpr double kLegAlpha = 0.90;    // non-inverting leg gain
  static constexpr double kLegBetaInv = 0.70;  // inverting leg gain
  static constexpr double kR6Ohms = 22000.0;   // fixed series leg resistor
  // wo stability clamp: the bilinear pole stays strictly inside the unit
  // circle for any wo in this band (m = tan(wo*T/2) finite and positive).
  static constexpr double kWoMinHz = 0.1;
  static constexpr double kWoMaxHz = 20000.0;  // further clamped to 0.4*fs

  // LDR static law: R(I) = Rb + (Rd - Rb)*pow(1 + I/kCellI50, -kCellGamma)
  // (CdS power law, rescaled to the S1 per-stage calibration swing; per-stage
  // mismatch like unmatched LDRs).
  static constexpr double kCellGamma = 1.4;
  static constexpr double kCellI50 = 0.05;
  static constexpr double kStageBrightOhm[kNumStages] = {8.0e3, 12.0e3, 6.0e3, 9.5e3};
  static constexpr double kStageDarkOhm[kNumStages] = {2.6e6, 4.2e6, 3.0e6, 3.6e6};
  static constexpr double kStageMismatch[kNumStages] = {-0.02, 0.01, 0.0, 0.015};

  // Lamp dynamics: thermal integrator on drive power + S6 asymmetric cell
  // dynamics (falling resistance = light-up is fast; rising = darkening slow;
  // both scale down as light rises).
  static constexpr double kLampTauMs = 60.0;
  static constexpr double kLdrTauFallMs = 12.0;
  static constexpr double kLdrTauRiseMs = 250.0;
  // Swirl -> DC lamp bias. The bias must ride high enough that the lamp
  // drive d = bias + lfoAmp*sin stays (mostly) UNIPOLAR: power = d^2 folds
  // at zero, and a zero-crossing drive makes the light ripple 2x-dominant
  // (the envelope then tracks 2x the LFO rate -- the real unit throbs at the
  // set rate; pinned by SpeedDiv2HalvesTheModulationRate). 4*bias/amp >= 2
  // keeps the 1f component at least 2x the fold harmonic: at the defaults
  // (swirl 0.25, ~1 Hz) bias = 0.4 vs amp ~0.7.
  static constexpr double kLampBiasGain = 1.6;  // Swirl knob -> DC drive
  // Top-end unipolar bias compensation (task #8, user-approved structural
  // change). The symmetric sine drive folds at the dark peak once
  // swing = iDrive*lfoAmp exceeds the Swirl bias: power = d^2 then has two
  // short zero-crossing dips per cycle instead of one wide dark window, and
  // the slow darkening dynamics (kLdrTauRiseMs) cannot track them -- the
  // cells never reach their dark calibration, so raising intensity lifted
  // woMin (+21-22% for a naive +10% drive-ceiling attempt) and COMPRESSED
  // the corner travel (ratios fell from x9.7-12.1 to x8.4-10.7). The fix is
  // a dynamic bias lift that cancels the fold deficit, gated by a high power
  // of the effective drive intensity so the tuned default (i = 0.65, where
  // mild folding is part of the calibrated character) barely moves:
  //   lift = kTopEndBiasGain * pow(iDrive, kTopEndBiasCurve)
  //          * max(0, swing - bias)
  // At i = 1.0 (gain 1.0) the drive is exactly unipolar (d_min = 0): one
  // wide deep dark window per cycle (dark peak tracked -> woMin travel
  // preserved or extended) and a 2x brighter crest (woMax extended). At
  // i = 0.65 the gate is ~0.7^20 = 0.0008 (nil), and even at i = 0.9 it is
  // 0.914^20 = 0.17 -- the exponent is steep ON PURPOSE: curves 6 and 12
  // moved the i = 0.9 operating point enough to break the envelope-rate law
  // pinned by SpeedDiv2HalvesTheModulationRate (fold-harmonic content grew);
  // 20 keeps that guard green with >10x margin while leaving i = 1.0 exactly
  // unipolar (gate = 1 there regardless of the exponent). Pinned by
  // UniModTest.TopEndCornerTravelExtendsAtMaxIntensity.
  static constexpr double kTopEndBiasGain = 1.0;   // fold-deficit cancellation
  static constexpr double kTopEndBiasCurve = 20.0;  // top-end gate exponent
  // Lamp drive amplitude law: lfoAmp = floor + gain*rate/7.6. The FLOOR IS
  // >1 on purpose: the original's Speed->lamp-current coupling is strong and
  // non-orthogonal, and the CdS cell only travels its calibration swing
  // (Rb..Rd) for light of order 1+ (I50 = 0.05, gamma 1.4 -> light ~0.7 puts
  // R within ~2% of Rb). A 0.39x floor left the defaults with R stuck at
  // 0.5-0.8 MOhm, every stage corner below the audio band, and no in-band
  // notch at all (2026-12 drama probe: deepest 'notch' was the 80 Hz DC-block
  // skirt at the grid edge).
  // 1.04 (2026-12 Big wave): the slight overall default boost -- scales the
  // swing ~4% at every rate, every law shape preserved. Full re-measurement
  // (with the kSharedIntensityCurve 0.83 step) ran the whole guard list green:
  // drama notch -20.8 dB / sweep x17 / 2 notches, throb 98.7%/143.5%, div2
  // envelope ratio x40 at /2, mode-level + 42-render grid, click/torture,
  // vib loudness/depth, neutral, top-end travel (x21.9-29.8).
  static constexpr double kLfoAmpFloor = 1.04;    // lfoAmp at rate -> 0
  static constexpr double kLfoAmpRateGain = 0.5;  // extra at rate -> 7.6 Hz
  // Intensity->drive curve (user feedback m00148 "tad stronger" / m00155
  // "vibrato bites earlier"). pow(i, k) with k<1 lifts the effective drive
  // intensity above the raw knob value across the travel while leaving i=1.0
  // at exactly 1.0 -- no new top-end folding. Chorus uses kSharedIntensity-
  // Curve; Vibrato layers the gentler kVibIntensityCurve on top so its depth
  // bites at lower intensity. Blended by modeLive_ (click-free); the DC
  // lamp-bias term is left unscaled so the unipolar-drive law (4*bias/amp>=2)
  // still holds at the Chorus default. Pinned by UniModVibrato.DepthBites-
  // EarlierAtMidIntensity and the Drama trio (Chorus op-point) guards.
  // 0.83 (2026-12 Big wave): the default-boost second step (+~1.5% effective
  // drive below the top end; pow(1,k)=1 keeps i=1.0 exactly pinned, so the
  // top-end travel guard is structurally untouched).
  static constexpr double kSharedIntensityCurve = 0.83;
  static constexpr double kVibIntensityCurve = 0.70;
  // Fraction of the instantaneous drive power that BYPASSES the lamp thermal
  // integrator (the CdS cell has millisecond-range dynamics of its own, not
  // just lamp inertia). 0 = pure-integrator law, 1 = no thermal stage.
  static constexpr double kLfoBleed = 0.65;

  // Feedback: hard loop-gain cap (StudioDelay's shipped allpass cap value);
  // the recirculation passes a unit delay so there is no delay-free loop.
  static constexpr double kMaxFeedback = 0.98;

  // Mode mixer attenuations. Chorus = wet + internal dry (the 100k/100k
  // network); Match trims the internal dry amplitude (notch depth). Vibrato =
  // wet only through the 47k/220k divider (~0.176 linear, ~-15 dB).
  // 0.6 (not 1.0): the 100k/100k network's unity dry share put the throb's
  // dark-cell crest at -2.3 dBFS in-chain; 0.6 keeps the stack-vs-dry
  // interference notches (stack sweeps ~0.09..0.66 through the dry level:
  // deepest -21.6 dB, throb 95%/137% at fb 0/1, sweep x16) with crest
  // headroom under the recalibrated -2.25 dBFS mode-level guard (measured
  // max -2.64 dBFS). See UniModChain.ModeLevelLawPerProbe for the full
  // crest-budget arithmetic.
  static constexpr double kChorusDryMax = 0.6;
  static constexpr double kVibratoAtten = 0.176;
  // Vibrato-side makeup trim (spec spc-1796434645975-34888). The -15 dB
  // 47k/220k divider above (kVibratoAtten) is original-unit law and stays
  // EXACTLY; this is a SEPARATE post-divider gain that compensates the
  // chain-level loudness delta between the two modes. Measured (in-chain
  // render at defaults; mix=0.5 -> out = 0.75*dry + 0.25*engine, the
  // Processor.cpp m=mix^2 law): pre-trim the vib-cho RMS delta was chord
  // -0.47 dB, guitar-ish -0.64 dB, sine-4k -1.43 dB. The dry-dominated chain
  // compresses the engine-side ~17.5 dB vibrato deficit (divider + HF
  // rolloff) to a -1.43 dB chain delta on the worst probe (sine-4k), so the
  // trim needed is larger than a naive engine level-match. g=5.0 (with the
  // kSharedIntensityCurve/kVibIntensityCurve depth curves above) brings
  // sine-4k to ~-0.87 dB and every probe within 1.0 dB with margin, while
  // 0.176*5.0 = 0.88 keeps the vibrato wet BELOW unity (preserves the
  // attenuated wet-only character the divider exists for) and holds the chord
  // vibrato peak ~-3.1 dBFS (0.85 dB under the -2.25 mode-level guard).
  // Pinned by UniModVibrato.LoudnessDeltaWithinOneDb.
  static constexpr double kVibMakeup = 5.0;

  // Big toggle (UniMod::Params::big, stateful int like speedDiv2, default 0):
  // greatly strengthens the effect in BOTH modes. Every Big coefficient is
  // gated as a CONSTANT SELECT read from the raw int (`m = (big > 0) ? kBigX
  // : 1.0` -- the speedDiv2 raw-read precedent, no smoothing), and x * 1.0 is
  // exact in IEEE-754, so Big=off renders are BIT-IDENTICAL to the pre-Big
  // engine (all Big=off guards keep their measured margins by construction).
  // kBigAmpMul scales the WHOLE lamp drive (bias + lift + swing) uniformly:
  // light rides higher toward the CdS bright rail (power-law compression
  // bounds the excursion) in both modes, while the unipolar envelope law
  // 4*bias/amp >= 2 and the i=1.0 top-end d_min=0 unipolarity are both
  // SCALE-INVARIANT (ratios and the exact zero of d_min do not move under a
  // uniform drive scale) -- the SpeedDiv2 envelope and TopEndCornerTravel
  // laws survive structurally. Pinned Big=off by
  // SpeedDiv2HalvesTheModulationRate /
  // TopEndCornerTravelExtendsAtMaxIntensity.
  // 1.6 (fat wave, 2026-12): raised from 1.4 for audibility at the default
  // Mix=0.5 block blend (m=mix^2 -> the engine carries only 0.25 of the
  // surface amplitude). MEASURED (engine, chord probe, Big0->Big1 RMS):
  // intensity 0.25/0.65/1.0 = +1.35/+1.88/+1.43 dB at 1.6 (was +1.47/+1.58/
  // +1.44 at 1.4); surface (algebraic 0.75*dry+0.25*engine blend, validated
  // against the real chain within 0.012 dB) +0.24/+0.33/+0.20 dB. The throb
  // envelope at the default intensity stays neutral (10.2 vs 10.0 dB pp at
  // 1.6; 1.8-2.0 would trade it away -- 8.0/6.6 -- lamp saturation shrinks
  // the RELATIVE swing at mid-high intensity), while the low-intensity
  // vibrato depth grows (phase-deviation pp 159->213 deg at intensity 0.25).
  static constexpr double kBigAmpMul = 1.6;
  // kBigDryMax replaces kChorusDryMax while Big is on (Chorus internal dry
  // leg only). MEASURED (Big tuning table, 2026-12): a TALLER dry leg deepens
  // the stack-vs-dry interference notches (0.8: deepest -41.5 dB vs -21.2 at
  // 0.6) and holds the throb envelope (96.7% vs 98.2 baseline); the dry leg
  // IS the interference partner -- shrinking it (the first guess, 0.35-0.45)
  // SHALLOWED both (-13.3 dB / 56%). The taller crest stays under the -1.0
  // dBFS absolute grid ceiling (worst Big=on grid peak -1.64 dBFS). Vibrato
  // has no dry leg, so Big carries Vibrato through kBigAmpMul.
  static constexpr double kBigDryMax = 0.8;
  // kBigVibMakeup replaces kVibMakeup on the Vibrato wet path while Big is on
  // (same post-divider trim precedent as kVibMakeup; the divider law
  // kVibratoAtten itself stays EXACT). MEASURED (fat wave, 2026-12): the
  // deeper Big drive SPREADS vibrato energy into sidebands, so Big-on
  // Vibrato rendered QUIETER than Big-off (engine RMS -1.35..-1.66 dB at
  // 1.6/1.4 across intensities) -- part of why the toggle read as "nothing
  // happening". 6.5 (+2.28 dB over kVibMakeup) makes Big-on Vibrato never
  // quieter than Big-off at any intensity (engine RMS delta +0.50..+1.52 dB
  // guitar, +0.62..+1.14 dB chord at kBigAmpMul=1.6) while 0.176*6.5 = 1.14
  // puts the Big-on vibrato wet just above unity -- a deliberate toggle-gated
  // trim that only cancels the depth-induced sideband spreading (the Big-off
  // character constraint 0.176*5.0 = 0.88 < 1 is untouched).
  static constexpr double kBigVibMakeup = 6.5;

  // Spread: per-channel LDR mismatch -- static curve offset + thermal detune.
  // 0 = both channels run the identical computation (bit-identical).
  static constexpr double kSpreadCurveOff = 0.05;
  static constexpr double kSpreadTauDetune = 0.04;

  // Control-target smoothing (anti-click stack): one-pole ~8 ms on every
  // continuous target read by process().
  static constexpr double kControlTauMs = 8.0;

  // Mode index range.
  static constexpr int kNumModes = 2;

  struct Params {
    double speed = 0.5;       // 0..1 -> 0.05..7.6 Hz (log-ish, noon ~1 Hz)
    double intensity = 0.65;  // 0..1 LFO depth into the lamp drive
    double swirl = 0.25;      // 0..1 STATIC lamp drive bias (Keen's trim pot)
    double drive = 0.5;       // 0..1 clipper amount (0 = transparent, noon = mild)
    double match = 0.5;       // 0..1 internal dry/wet trim (notch depth)
    double tone = 0.5;        // 0..1 (0.5 = noon = bit-transparent)
    double feedback = 0.0;    // 0..1 resonance (loop gain capped < 1)
    double spread = 0.5;      // 0..1 L/R LDR mismatch (0 = bit-identical)
    double width = 0.5;       // 0..1 M/S side gain (0.5 = noon = transparent)
    int mode = 0;             // 0 = Chorus, 1 = Vibrato
    int speedDiv2 = 0;        // 0 = /1, 1 = /2 sub-octave
    int big = 0;              // 0 = normal, 1 = Big (greatly strengthened)
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  /** Lane hint: 0 = LEFT side of the channel pair, 1 = RIGHT side (same
      convention as Chorus/Tremolo; decides which side gets which spread
      mismatch sign). */
  void setLane(int lane);
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const { return 0; }

  const Params& params() const { return params_; }

  /** Speed knob law (normalised 0..1 -> Hz). Shared by the tests and (later)
      the UI readout scale. */
  static double speedToHz(double norm) {
    return kSpeedFloorHz *
           std::pow(kSpeedCeilHz / kSpeedFloorHz, std::pow(norm, kSpeedCurve));
  }

  static const char* modeName(int mode);
  static Params presetForMode(int mode);
  static bool modeChanged(const Params& a, const Params& b);

 private:
  // One control-rate rebuild of the lamp core + all stage coefficients for
  // one channel (called every kControlPeriod samples, phase = current LFO
  // phase). Also copies coefTo_ into coefFrom_ so the per-sample lerp glides
  // from the previous control point into the new one.
  void updateControlPoint(int ch, double phase);

  // Static per-channel spread mismatch helpers.
  double spreadCurveMul(int ch) const;
  double spreadTauMul(int ch) const;

  double sampleRate_ = 48000.0;
  Params params_;
  int lane_ = 0;

  // Smoothed control targets (one-pole, ~kControlTauMs; setParams only writes
  // params_, process() glides the live scalars toward them).
  double speedLive_ = 0.5, intensityLive_ = 0.65, swirlLive_ = 0.25,
         driveLive_ = 0.5, matchLive_ = 0.5, toneLive_ = 0.5,
         feedbackLive_ = 0.0, spreadLive_ = 0.5,
         widthLive_ = 1.0,  // stores the SIDE GAIN (noon = 1x), not the knob
         modeLive_ = 0.0;  // 0 = Chorus .. 1 = Vibrato (crossfaded, click-free)
  double smoothCoef_ = 0.0;

  // Shared LFO + lamp core.
  double lfoPhase_ = 0.0;
  int64_t sampleCounter_ = 0;  // control-period boundary carrier across blocks
  double thermal_[kMaxChannels] = {0.0, 0.0};   // lamp thermal integrator (power)
  double ldrR_[kMaxChannels][kNumStages] = {{}};  // smoothed cell resistances

  // Control-rate section coefficients per channel per stage: {b0(=b1), a1}
  // of the pre-warped bilinear one-pole; per-sample lerp coefFrom_ -> coefTo_.
  double coefFrom_[kMaxChannels][kNumStages][2] = {{{}}};
  double coefTo_[kMaxChannels][kNumStages][2] = {{{}}};

  // Per-sample audio state.
  double stageXPrev_[kMaxChannels][kNumStages] = {{}};  // one-pole x[n-1]
  double stageY_[kMaxChannels][kNumStages] = {{}};     // one-pole y[n-1]
  double dcPrevOut_[kMaxChannels] = {0.0, 0.0};        // DC-block state
  double dcPrevIn_[kMaxChannels] = {0.0, 0.0};
  double fbMem_[kMaxChannels] = {0.0, 0.0};            // unit-delay feedback
  double toneLp_[kMaxChannels] = {0.0, 0.0};
  double toneSh_[kMaxChannels] = {0.0, 0.0};

  // Stage feed coefficient g = -kappaE*(alpha + beta), kappaC + kappaE = 1.
  double stageFeed_ = 0.0;

  // TEST-ONLY (drama probe): bitmask of cascade stages that run in
  // process(); all 4 set = production behaviour. The probe uses it to
  // measure per-stage modulation contribution by disabling one stage.
  int stageMask_ = (1 << kNumStages) - 1;

  // TEST-ONLY introspection hook for the drama probe (test/src/
  // uni_mod_drama_probe.cpp): reads engine internals (LDR resistances,
  // stage mask); the engine itself never uses it.
  friend class UniModDramaProbeAccess;

  // TEST-ONLY introspection hook for the corner-travel measurement
  // (test/src/uni_mod_tests.cpp, UniModTravelProbeAccess): the per-stage wo
  // band (corner travel) is a property of the LDR resistance trajectory,
  // which is not observable from the audio output -- the top-end travel
  // guard reads it directly. The engine itself never uses it.
  friend class UniModTravelProbeAccess;
};