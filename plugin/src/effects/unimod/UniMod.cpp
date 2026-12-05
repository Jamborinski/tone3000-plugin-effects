#include "UniMod.h"

#include <juce_core/juce_core.h>

#include <cmath>

namespace {
constexpr double kTwoPi = 6.283185307179586;
}  // namespace

const char* UniMod::modeName(int mode) {
  switch (juce::jlimit(0, kNumModes - 1, mode)) {
    case 1:
      return "Vibrato";
    default:
      return "Chorus";
  }
}

UniMod::Params UniMod::presetForMode(int mode) {
  // The reference (stock-ish) preset. Both modes share one table -- the mode
  // mixer is an engine-internal network -- so the preset only differs in the
  // mode field itself.
  Params p;
  p.mode = juce::jlimit(0, kNumModes - 1, mode);
  return p;
}

bool UniMod::modeChanged(const Params& a, const Params& b) {
  return juce::jlimit(0, kNumModes - 1, a.mode) !=
         juce::jlimit(0, kNumModes - 1, b.mode);
}

void UniMod::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
  // kappaC + kappaE = 1; the stage feed is g = alpha*(kappaC - 1) - beta*kappaE
  //                                 = -kappaE*(alpha + beta).
  const double kappaE = kCdcRatio / (1.0 + kCdcRatio);
  stageFeed_ = -kappaE * (kLegAlpha + kLegBetaInv);
  smoothCoef_ = 1.0 - std::exp(-1.0 / (kControlTauMs * 0.001 * sampleRate_));
  reset();
  // Seed the smoothed targets from the current params so prepare() -> process()
  // does not glide in from stale zeros.
  speedLive_ = params_.speed;
  intensityLive_ = params_.intensity;
  swirlLive_ = params_.swirl;
  driveLive_ = params_.drive;
  matchLive_ = params_.match;
  toneLive_ = params_.tone;
  feedbackLive_ = params_.feedback;
  spreadLive_ = params_.spread;
  widthLive_ = 2.0 * params_.width;  // widthLive_ stores the SIDE GAIN (noon 1x)
  modeLive_ = (params_.mode > 0) ? 1.0 : 0.0;
  // Seed the first control point for both channels, then make coefFrom_ match
  // so the initial per-sample lerp starts AT the seeded coefficients instead
  // of gliding up from zero.
  updateControlPoint(0, 0.0);
  updateControlPoint(1, 0.0);
  for (int c = 0; c < kMaxChannels; ++c)
    for (int n = 0; n < kNumStages; ++n)
      for (int k = 0; k < 2; ++k) coefFrom_[c][n][k] = coefTo_[c][n][k];
}

void UniMod::reset() {
  lfoPhase_ = 0.0;
  sampleCounter_ = 0;
  std::fill(thermal_, thermal_ + kMaxChannels, 0.0);
  for (int c = 0; c < kMaxChannels; ++c) {
    for (int n = 0; n < kNumStages; ++n) {
      ldrR_[c][n] = kStageDarkOhm[n];  // start dark (unlit cell)
      stageXPrev_[c][n] = 0.0;
      stageY_[c][n] = 0.0;
      for (int k = 0; k < 2; ++k) {
        coefFrom_[c][n][k] = 0.0;
        coefTo_[c][n][k] = 0.0;
      }
    }
    dcPrevOut_[c] = 0.0;
    dcPrevIn_[c] = 0.0;
    fbMem_[c] = 0.0;
    toneLp_[c] = 0.0;
    toneSh_[c] = 0.0;
  }
}

void UniMod::setLane(int lane) { lane_ = (lane > 0) ? 1 : 0; }

void UniMod::setParams(const Params& p) {
  // Plain scalar writes (message thread; process() reads them -- the same
  // locking-free pattern as Delay/Chorus/Tremolo). Continuous targets are
  // one-pole smoothed in process(); the ints are read as-is.
  params_ = p;
  params_.speed = juce::jlimit(0.0, 1.0, p.speed);
  params_.intensity = juce::jlimit(0.0, 1.0, p.intensity);
  params_.swirl = juce::jlimit(0.0, 1.0, p.swirl);
  params_.drive = juce::jlimit(0.0, 1.0, p.drive);
  params_.match = juce::jlimit(0.0, 1.0, p.match);
  params_.tone = juce::jlimit(0.0, 1.0, p.tone);
  params_.feedback = juce::jlimit(0.0, 1.0, p.feedback);
  params_.spread = juce::jlimit(0.0, 1.0, p.spread);
  params_.width = juce::jlimit(0.0, 1.0, p.width);
  params_.mode = juce::jlimit(0, kNumModes - 1, p.mode);
  params_.speedDiv2 = juce::jlimit(0, 1, p.speedDiv2);
  params_.big = juce::jlimit(0, 1, p.big);
}

double UniMod::spreadCurveMul(int ch) const {
  // Static per-channel offset on each cell's resistance curve (unmatched LDRs).
  const double side = ((lane_ + ch) >= 1) ? 1.0 : -1.0;
  return 1.0 + kSpreadCurveOff * spreadLive_ * side;
}

double UniMod::spreadTauMul(int ch) const {
  // Tiny thermal detune per side (spread > 0 splits the lamp inertia).
  const double side = ((lane_ + ch) >= 1) ? 1.0 : -1.0;
  return 1.0 + kSpreadTauDetune * spreadLive_ * side;
}

void UniMod::updateControlPoint(int ch, double phase) {
  // --- shared lamp/LFO core, sampled at this control point -----------------
  double rateHz = speedToHz(speedLive_);
  if (params_.speedDiv2 > 0) rateHz *= 0.5;
  // lfoAmp RISES with rate (the original's Speed x Intensity coupling: the
  // throb deepens toward the fast end instead of fading away).
  const double lfoAmp =
      kLfoAmpFloor + kLfoAmpRateGain * rateHz / kSpeedCeilHz;
  // Intensity->drive curve (m00148/m00155): pow(i,k), k<1, lifts effective
  // drive above the raw knob across the travel but leaves i=1.0 at exactly
  // 1.0 (no new top-end folding). Chorus sees kSharedIntensityCurve; Vibrato
  // the gentler kVibIntensityCurve so depth bites earlier; blended by
  // modeLive_ (click-free). The DC bias term is left unscaled (unipolar law).
  const double iShared = std::pow(intensityLive_, kSharedIntensityCurve);
  const double iVib = std::pow(intensityLive_, kVibIntensityCurve);
  const double iDrive = iShared + modeLive_ * (iVib - iShared);
  // Top-end unipolar bias compensation (kTopEndBiasGain comment in UniMod.h):
  // cancel the dark-peak fold deficit (swing above the Swirl bias) gated by
  // pow(iDrive, kTopEndBiasCurve), so at max intensity the lamp drive is
  // unipolar (d_min = 0) -- one wide deep dark window per cycle instead of
  // two untrackable zero-crossing dips. At the default intensity the gate is
  // ~0.7^20 (nil) and at i = 0.9 only 0.17, so the calibrated character
  // below the top end is preserved (see kTopEndBiasCurve comment).
  const double swing = iDrive * lfoAmp;
  const double bias = kLampBiasGain * swirlLive_;
  const double lift = kTopEndBiasGain * std::pow(iDrive, kTopEndBiasCurve) *
                      std::max(0.0, swing - bias);
  // Big: uniform scale on the whole drive (kBigAmpMul comment in UniMod.h) --
  // both modes strengthened; unipolar ratios and the i=1.0 d_min = 0 exact
  // zero are scale-invariant. Big=off multiplies by exactly 1.0 (bit-identical).
  const double bigMul = (params_.big > 0) ? kBigAmpMul : 1.0;
  const double d = bigMul * (bias + lift + swing * std::sin(kTwoPi * phase));
  const double power = d * d;

  // Thermal stage: first-order integrator on drive POWER (incandescent
  // inertia -- the lamp responds to the average, not the instantaneous
  // drive). Spread detunes tau a few % per side.
  const double tauLamp = kLampTauMs * 0.001 * spreadTauMul(ch);
  const double thermalCoef =
      1.0 - std::exp(-kControlPeriod / (tauLamp * sampleRate_));
  thermal_[ch] += thermalCoef * (power - thermal_[ch]);
  // A pure thermal path would gut the 7.6 Hz throb (tau 60 ms is a ~2.7 Hz
  // corner), so the fast component of the drive power bleeds through: the
  // CdS cell has millisecond-range dynamics of its own, not just lamp
  // inertia. (kLfoBleed, UniMod.h: 0 keeps the pure-integrator law, 1 removes
  // the thermal stage entirely.)
  const double light = thermal_[ch] + kLfoBleed * (power - thermal_[ch]);

  // Light level in 0..1 (half at I50) -- scales the cell dynamics (S6:
  // brighter light, faster cell).
  const double lightness = light / (light + kCellI50);
  const double curveMul = spreadCurveMul(ch);

  const double periodOverSr =
      static_cast<double>(kControlPeriod) / sampleRate_;
  for (int n = 0; n < kNumStages; ++n) {
    // --- CdS static law, rescaled to the S1 Table-1 per-stage swing --------
    const double rBright = kStageBrightOhm[n] * (1.0 + kStageMismatch[n]);
    const double rDark = kStageDarkOhm[n] * (1.0 + kStageMismatch[n]);
    const double target = curveMul *
                          (rBright + (rDark - rBright) *
                                         std::pow(1.0 + light / kCellI50, -kCellGamma));
    // --- S6 asymmetric dynamics: resistance FALLING (lighting up) is fast,
    // rising (darkening) is slow; both speed up as the light rises. --------
    const double tauMs =
        (target < ldrR_[ch][n] ? kLdrTauFallMs : kLdrTauRiseMs) *
        (1.25 - 0.5 * lightness);
    const double rCoef = 1.0 - std::exp(-periodOverSr / (tauMs * 0.001));
    ldrR_[ch][n] += rCoef * (target - ldrR_[ch][n]);

    // --- pre-warped bilinear one-pole at wo --------------------------------
    // wo = (CDC + Cp)/(Rn*Cp*CDC); with CDC = r*Cp and Rn = R_LDR + R6 this
    // reduces to (1 + r)/(r*Rn*Cp).
    const double rn = ldrR_[ch][n] + kR6Ohms;
    double wo = (1.0 + kCdcRatio) / (kCdcRatio * rn * kStageCapF[n]);
    // Stability clamp: m = tan(wo/(2*fs)) stays finite and positive for any
    // wo below 2*fs, so the pole (1-m)/(1+m) is strictly inside the unit
    // circle across the whole LDR swing.
    const double woMax = kTwoPi * juce::jmin(kWoMaxHz, 0.4 * sampleRate_);
    wo = juce::jlimit(kTwoPi * kWoMinHz, woMax, wo);
    const double m = std::tan(0.5 * wo / sampleRate_);
    const double b = m / (1.0 + m);            // b0 = b1 of the one-pole LP
    const double a1 = (m - 1.0) / (1.0 + m);   // |a1| < 1 always
    coefFrom_[ch][n][0] = coefTo_[ch][n][0];
    coefFrom_[ch][n][1] = coefTo_[ch][n][1];
    coefTo_[ch][n][0] = b;
    coefTo_[ch][n][1] = a1;
  }
}

void UniMod::process(juce::AudioBuffer<float>& buffer) {
  if (sampleRate_ <= 0.0) return;
  const int numChannels = juce::jmin(buffer.getNumChannels(), kMaxChannels);
  const int numSamples = buffer.getNumSamples();
  if (numSamples <= 0) return;

  const double invSr = 1.0 / sampleRate_;
  // DC block: 80 Hz one-pole, unity gain at Nyquist (y = K*(x - xPrev) + R*yPrev).
  const double dcR = std::exp(-kTwoPi * 80.0 * invSr);
  const double dcK = 0.5 * (1.0 + dcR);

  // Tone (the shared Chorus/Tremolo design; NOON = bit-transparent by
  // construction: lpCoef = 1.0 and shelfGain = 0.0 there). Recomputed per
  // block from the smoothed target; the smoothing itself is per-sample.
  const double v = toneLive_;
  const double wDark = (v <= kToneMid) ? v / kToneMid : 0.0;
  const double fcDark = kToneDarkFmin * (1.0 + 39.0 * wDark * wDark);
  const double lpCoef =
      (v >= kToneMid) ? 1.0 : 1.0 - std::exp(-kTwoPi * fcDark * invSr);
  const double gDb =
      (v >= kToneMid) ? kToneBrightDb * (v - kToneMid) / kToneMid : 0.0;
  const double shelfGain =
      (gDb > 0.0) ? std::pow(10.0, gDb / 20.0) - 1.0 : 0.0;
  const double shelfCoef = 1.0 - std::exp(-kTwoPi * kToneShelfF * invSr);

  // M/S width: noon side gain = 1x. At noon (or on a 1-channel buffer) the
  // transform is skipped entirely, so the no-width path is bit-identical.
  const double sideGain = widthLive_;  // smoothed side gain (noon = 1.0)
  const bool applyMs = (numChannels == 2) && (sideGain != 1.0);

  constexpr double invPeriod = 1.0 / static_cast<double>(kControlPeriod);

  for (int i = 0; i < numSamples; ++i) {
    const int64_t c = sampleCounter_ + i;

    // --- smoothed control targets (one-pole ~8 ms; click-free automation) --
    speedLive_ += smoothCoef_ * (params_.speed - speedLive_);
    intensityLive_ += smoothCoef_ * (params_.intensity - intensityLive_);
    swirlLive_ += smoothCoef_ * (params_.swirl - swirlLive_);
    driveLive_ += smoothCoef_ * (params_.drive - driveLive_);
    matchLive_ += smoothCoef_ * (params_.match - matchLive_);
    toneLive_ += smoothCoef_ * (params_.tone - toneLive_);
    feedbackLive_ += smoothCoef_ * (params_.feedback - feedbackLive_);
    spreadLive_ += smoothCoef_ * (params_.spread - spreadLive_);
    widthLive_ += smoothCoef_ * (2.0 * params_.width - widthLive_);
    modeLive_ += smoothCoef_ * (((params_.mode > 0) ? 1.0 : 0.0) - modeLive_);

    // --- shared LFO phase (speedDiv2 halves the advance; phase continuous) --
    double rateHz = speedToHz(speedLive_);
    if (params_.speedDiv2 > 0) rateHz *= 0.5;
    lfoPhase_ += rateHz * invSr;
    if (lfoPhase_ >= 1.0) lfoPhase_ -= std::floor(lfoPhase_);

    // --- control-rate coefficient rebuild at the period boundary -----------
    const int within = static_cast<int>(c) & (kControlPeriod - 1);
    if (within == 0) {
      updateControlPoint(0, lfoPhase_);
      updateControlPoint(1, lfoPhase_);
    }
    const double f = within * invPeriod;

    // Clipper scale for this sample (asymmetric soft saturation; drive = 0
    // gives s = 0 -> y = x exactly, so the low end is bit-transparent).
    const double s = kClipSlope * driveLive_;

    double mixed[kMaxChannels] = {0.0, 0.0};

    for (int ch = 0; ch < numChannels; ++ch) {
      const double x = static_cast<double>(buffer.getSample(ch, i));

      // Asymmetric clipper: y = x / sqrt(1 + (s*w*x)^2) with w weighting the
      // two half-waves differently (even/odd colour mix).
      const double wgt = (x >= 0.0) ? s * (1.0 + kClipAsym)
                                    : s * (1.0 - kClipAsym);
      const double sx = wgt * x;
      const double clip = x / std::sqrt(1.0 + sx * sx);

      // DC block (one-pole HP; the dry tap for the mode mixer is taken
      // post-clipper/post-DC-block -- the clean-room equivalent of the
      // original's preamp dry tap, and pre-stack by construction).
      const double dcy = dcK * (clip - dcPrevIn_[ch]) + dcR * dcPrevOut_[ch];
      dcPrevIn_[ch] = clip;
      dcPrevOut_[ch] = dcy;

      // Feedback: the stack output recirculates through a UNIT DELAY into
      // the stack input (no delay-free loop). Loop gain <= kMaxFeedback *
      // (per-stage |H| <= kLegAlpha)^4 < 1 -> bounded at every knob edge.
      const double fbGain = kMaxFeedback * feedbackLive_;
      double stackIn = dcy + fbGain * fbMem_[ch];

      // 4 cascaded phase stages: y = alpha*x + g*LP(x), LP the pre-warped
      // one-pole with per-sample-interpolated control-rate coefficients.
      for (int n = 0; n < kNumStages; ++n) {
        if (((stageMask_ >> n) & 1) == 0) continue;  // test-only stage skip
        const double b =
            coefFrom_[ch][n][0] + (coefTo_[ch][n][0] - coefFrom_[ch][n][0]) * f;
        const double a1 =
            coefFrom_[ch][n][1] + (coefTo_[ch][n][1] - coefFrom_[ch][n][1]) * f;
        const double lp =
            b * (stackIn + stageXPrev_[ch][n]) - a1 * stageY_[ch][n];
        stageXPrev_[ch][n] = stackIn;
        stageY_[ch][n] = lp;
        stackIn = kLegAlpha * stackIn + stageFeed_ * lp;
      }
      fbMem_[ch] = stackIn;  // unit-delay state for the next sample

      // Mode mixer: Chorus = wet + Match-trimmed internal dry (the 100k/100k
      // network; Match trims the internal dry/wet ratio = notch depth),
      // Vibrato = wet only through the 47k/220k (~-15 dB) divider, plus the
      // post-divider kVibMakeup trim (spec spc-1796434645975-34888; the
      // divider law kVibratoAtten itself is untouched). modeLive_ crossfades
      // the two networks click-free on a mode switch.
      // The -15 dB Vibrato divider is original-unit law; kVibMakeup is a
      // separate makeup gain that balances the AUDIBLE surface -- the in-chain
      // render after the Mix blend -- so the modes sit within 1.0 dB at
      // defaults (engine level the modes still sit ~18.8 dB apart). Pinned by
      // UniModChain.ModeLevelLawWithinThreeDbAtDefaults and
      // UniModVibrato.LoudnessDeltaWithinOneDb.
      const double dryMax = (params_.big > 0) ? kBigDryMax : kChorusDryMax;
      const double chorusOut = stackIn + matchLive_ * dryMax * dcy;
      // Big-on swaps in kBigVibMakeup (kBigVibMakeup comment in UniMod.h):
      // the deeper drive spreads vibrato energy into sidebands, so the
      // unchanged kVibMakeup would render Big-on QUIETER than Big-off; the
      // Big-gated trim recovers the deficit. Constant select on the raw int
      // (Big=off multiplies by exactly kVibMakeup -> bit-identical).
      const double vibMakeup = (params_.big > 0) ? kBigVibMakeup : kVibMakeup;
      const double vibOut = stackIn * kVibratoAtten * vibMakeup;
      double mix = chorusOut + (vibOut - chorusOut) * modeLive_;

      // Tone (per channel; exact unity at noon).
      double& lpSt = toneLp_[ch];
      double& shSt = toneSh_[ch];
      lpSt += lpCoef * (mix - lpSt);
      const double low = lpSt;
      shSt += shelfCoef * (low - shSt);
      mixed[ch] = low + shelfGain * (low - shSt);
    }

    // M/S width on the stereo pair (skipped at noon = bit-transparent).
    if (applyMs) {
      const double mid = 0.5 * (mixed[0] + mixed[1]);
      const double side = 0.5 * (mixed[0] - mixed[1]);
      buffer.setSample(0, i, static_cast<float>(mid + sideGain * side));
      buffer.setSample(1, i, static_cast<float>(mid - sideGain * side));
    } else {
      for (int ch = 0; ch < numChannels; ++ch)
        buffer.setSample(ch, i, static_cast<float>(mixed[ch]));
    }
  }
  sampleCounter_ += numSamples;
}