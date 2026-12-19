// Stress8DSP.cpp — the Stress-8 stereo compressor engine.
//
// Every comment here describes FUNCTION only (house de-brand rule: no
// vendor/product/circuit provenance anywhere in shipped code). The signal
// flow, control laws and threading contract are documented on the class in
// Stress8DSP.h; this file is the per-sample implementation.
//
// Real-time contract: process() allocates nothing and takes no locks — every
// buffer (the oversampling stage, the chunk temps, the audio-path bands) is
// armed in prepare(). The block is sliced into <=kChunkSamples pieces so an
// arbitrarily large host block can never overflow the oversampler's
// initProcessing() size; every stage is a streaming filter / level follower,
// so the render is identical to a single whole-block call.

#include "Stress8DSP.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr double kPi = 3.14159265358979323846;

double dbToLinear(double db) { return std::pow(10.0, db / 20.0); }

double linearToDb(double lin) {
  return 20.0 * std::log10(lin > 1e-12 ? lin : 1e-12);
}

// The always-on input-stage soft clipper: clamp to +/-2, then a fifth-order
// odd polynomial that maps +/-2 onto about +/-1 with unity gain for small
// signals (a gentle, symmetric saturation — the engine's input character).
double softClip(double x) {
  const double c = x < -2.0 ? -2.0 : (x > 2.0 ? 2.0 : x);
  const double c2 = c * c;
  return ((c2 * 0.01618172839506173 - 0.18962962962962962) * c2 + 1.0) * c;
}

// The shaped colors' per-mode PRE-DRIVE into the waveshaper: the shapers sit
// post-compressor, where the signal is ~linear at nominal levels, so the
// pre-drive pushes the nominal peaks into the shaper knee — the saturation
// the colors exist for. Calibrated at the nominal operating point (unity
// drive, 1:1, a -6 dBFS sine). (The unit tests measure the harmonic
// dominance + the level match.)
constexpr double kDist2PreDrive = 1.5;
constexpr double kDist3PreDrive = 2.5;
constexpr double kGritPreDrive = 2.2;
constexpr double kXfmrPreDrive = 2.0;
constexpr double kClassAPreDrive = 2.4;
// Per-mode output LEVEL-MATCHING trims, measured at the same operating point
// so switching colors does not jump in volume; the ModeSwitchLevelMatched
// test pins +/-0.5 dB RMS at the fixed -6 dBFS test signal.
constexpr double kDist2OutTrim = 0.696;
constexpr double kDist3OutTrim = 0.397;
constexpr double kGritOutTrim = 0.453;
constexpr double kXfmrOutTrim = 0.582;
constexpr double kClassAOutTrim = 0.907;

// Grit: the bias kink at zero (the positive/negative slope pair — the
// asymmetry is the even-order knob) into a hard odd limit (the rational
// asymptote at +/-1).
constexpr double kGritPosSlope = 1.6;
constexpr double kGritNegSlope = 0.45;
constexpr double kGritLimitGain = 2.5;

// Transformer: the rational hysteresis-family curve x/(1 + b*x^2) around a
// squared-bias operating point (the even-order knob), plus the low-end
// control: a one-pole low-pass blended into the output, its weight lifted at
// quiet levels and sagging below unity once the drive follower says the
// stage is driven.
constexpr double kXfmrBias = 0.8;
constexpr double kXfmrCurveB = 0.35;
constexpr double kXfmrCurveNorm = 1.18;
constexpr double kXfmrBassHz = 140.0;       // low-end one-pole cutoff
constexpr double kXfmrFolTauSeconds = 0.1;  // drive-follower time constant
constexpr double kXfmrDriveRef = 0.25;      // follower level read as "driven"
constexpr double kXfmrBassLift = 0.35;      // quiet-level low-end blend
constexpr double kXfmrBassSag = 1.6;        // driven-level sag depth

// Class A: the fifth-order odd polynomial (unity small-signal slope), a soft
// odd limit keeping it bounded, then the one-pole stabilizing smoother (its
// cutoff is quoted at the base rate; the coefficient is derived at the
// oversampled rate in updateCoefs).
constexpr double kClassAPolyC3 = -0.55;
constexpr double kClassAPolyC5 = 0.25;
constexpr double kClassALimitLevel = 1.35;
constexpr double kClassASmoothHz = 12000.0;

// FET dynamics law: the fast attack ladder (the knob's range scaled into the
// sub-millisecond region), the quicker recovery, and the narrower knee.
constexpr double kFetAtkScale = 0.1;
constexpr double kFetRelScale = 0.35;
constexpr double kFetKneeWidthDb = 2.0;

// Program dynamics law: the secondary (recovery) pole stretches with the
// reduction depth over the threshold — tau_rel *= 1 + k*GR.
constexpr double kProgramStretchPerDb = 0.06;

// Lift dynamics law: the inverted knee — below the threshold the gain RISES
// toward the max lift over the span; at/above the threshold it passes unity.
constexpr double kLiftMaxDb = 9.0;
constexpr double kLiftSpanDb = 24.0;

// AtMod dynamics law: the slow LFO modulating the envelope speeds (the
// pumping). Depth scales both the attack and the release step.
constexpr double kAtModRateHz = 0.5;
constexpr double kAtModDepth = 0.8;

// RMS detector detent: the mean-square one-pole feeding the sqrt magnitude.
constexpr double kRmsTauSeconds = 0.05;

// The gain-law soft knee (dBFS): the THRESHOLD knob sets the point, the knee
// width is fixed around it (the FET law narrows it — see kneeWidthDb_).
constexpr double kGainKneeWidthDb = 6.0;
// The gain floor (-60 dB) and the meter floors.
constexpr double kGainFloorLin = 0.001;
constexpr double kMeterFloorDb = -60.0;

} // namespace

// ---------------------------------------------------------------------------
// RBJ coefficient writers (biquad). High-pass, low-pass and peaking EQ,
// normalised so a0 == 1. A degenerate frequency/Q yields a passthrough.
// ---------------------------------------------------------------------------
void Stress8DSP::biquadHighPass(Biquad& b, double fs, double f0, double q) {
  if (f0 <= 0.0 || q <= 0.0 || f0 >= fs * 0.5) {
    b.b0 = 1.0; b.b1 = 0.0; b.b2 = 0.0; b.a1 = 0.0; b.a2 = 0.0;
    return;
  }
  const double w0 = 2.0 * kPi * f0 / fs;
  const double cw = std::cos(w0);
  const double sw = std::sin(w0);
  const double alpha = sw / (2.0 * q);
  const double a0 = 1.0 + alpha;
  b.b0 = (1.0 + cw) * 0.5 / a0;
  b.b1 = -(1.0 + cw) / a0;
  b.b2 = (1.0 + cw) * 0.5 / a0;
  b.a1 = -2.0 * cw / a0;
  b.a2 = (1.0 - alpha) / a0;
}

void Stress8DSP::biquadLowPass(Biquad& b, double fs, double f0, double q) {
  if (f0 <= 0.0 || q <= 0.0 || f0 >= fs * 0.5) {
    b.b0 = 1.0; b.b1 = 0.0; b.b2 = 0.0; b.a1 = 0.0; b.a2 = 0.0;
    return;
  }
  const double w0 = 2.0 * kPi * f0 / fs;
  const double cw = std::cos(w0);
  const double sw = std::sin(w0);
  const double alpha = sw / (2.0 * q);
  const double a0 = 1.0 + alpha;
  b.b0 = (1.0 - cw) * 0.5 / a0;
  b.b1 = (1.0 - cw) / a0;
  b.b2 = (1.0 - cw) * 0.5 / a0;
  b.a1 = -2.0 * cw / a0;
  b.a2 = (1.0 - alpha) / a0;
}

void Stress8DSP::biquadPeaking(Biquad& b, double fs, double f0, double gainDb,
                               double q) {
  if (f0 <= 0.0 || q <= 0.0 || f0 >= fs * 0.5) {
    b.b0 = 1.0; b.b1 = 0.0; b.b2 = 0.0; b.a1 = 0.0; b.a2 = 0.0;
    return;
  }
  const double A = std::pow(10.0, gainDb / 40.0);
  const double w0 = 2.0 * kPi * f0 / fs;
  const double cw = std::cos(w0);
  const double sw = std::sin(w0);
  const double alpha = sw / (2.0 * q);
  const double a0 = 1.0 + alpha / A;
  b.b0 = (1.0 + alpha * A) / a0;
  b.b1 = -2.0 * cw / a0;
  b.b2 = (1.0 - alpha * A) / a0;
  b.a1 = -2.0 * cw / a0;
  b.a2 = (1.0 - alpha / A) / a0;
}

// RBJ low/high shelf, alpha = sin(w0)/(2Q) — the JUCE IIRCoefficients
// makeLowShelf/makeHighShelf structure (the same shelf family the studio-comp
// PostEq rides), in double precision. NOTE the low branch's b2 carries
// MINUS (A-1)*cos(w0): that sign is what puts the shelf's DC gain at A^2
// (the linear gain) -- a plus there turns the band into a corner resonator.
void Stress8DSP::biquadShelf(Biquad& b, double fs, double f0, double gainDb,
                             double q, bool high) {
  if (f0 <= 0.0 || q <= 0.0 || f0 >= fs * 0.5) {
    b.b0 = 1.0; b.b1 = 0.0; b.b2 = 0.0; b.a1 = 0.0; b.a2 = 0.0;
    return;
  }
  const double A = std::pow(10.0, gainDb / 40.0);
  const double w0 = 2.0 * kPi * f0 / fs;
  const double cw = std::cos(w0);
  const double sw = std::sin(w0);
  const double alpha = sw / (2.0 * q);
  const double sqA2a = 2.0 * std::sqrt(A) * alpha;
  double b0, b1, b2, a0, a1, a2;
  if (high) {
    b0 =  A * ((A + 1.0) + (A - 1.0) * cw + sqA2a);
    b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cw);
    b2 =  A * ((A + 1.0) + (A - 1.0) * cw - sqA2a);
    a0 =      (A + 1.0) - (A - 1.0) * cw + sqA2a;
    a1 =  2.0 * ((A - 1.0) - (A + 1.0) * cw);
    a2 =      (A + 1.0) - (A - 1.0) * cw - sqA2a;
  } else {
    b0 =  A * ((A + 1.0) - (A - 1.0) * cw + sqA2a);
    b1 =  2.0 * A * ((A - 1.0) - (A + 1.0) * cw);
    b2 =  A * ((A + 1.0) - (A - 1.0) * cw - sqA2a);
    a0 =      (A + 1.0) + (A - 1.0) * cw + sqA2a;
    a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cw);
    a2 =      (A + 1.0) + (A - 1.0) * cw - sqA2a;
  }
  const double inv = 1.0 / a0;
  b.b0 = b0 * inv; b.b1 = b1 * inv; b.b2 = b2 * inv;
  b.a1 = a1 * inv; b.a2 = a2 * inv;
}

// ---------------------------------------------------------------------------
// SmoothBand: the audio-path tunable bands (the StudioComp PostEq pattern).
// ---------------------------------------------------------------------------

void Stress8DSP::SmoothBand::arm(double fs) {
  tauCoef = 1.0 - std::exp(-1.0 / (kTauSeconds * fs));
}

void Stress8DSP::SmoothBand::designCoefs(double fs) {
  switch (kind) {
    case BandKind::HighPass:
      Stress8DSP::biquadHighPass(biquad, fs, smoothA, 0.7071067811865476);
      break;
    case BandKind::LowShelf:
      Stress8DSP::biquadShelf(biquad, fs, smoothA, smoothB, 0.7071067811865476,
                              false);
      break;
    case BandKind::Peak:
      Stress8DSP::biquadPeaking(biquad, fs, smoothA, smoothB, smoothC);
      break;
    case BandKind::HighShelf:
      Stress8DSP::biquadShelf(biquad, fs, smoothA, smoothB, 0.7071067811865476,
                              true);
      break;
  }
}

double Stress8DSP::SmoothBand::process(double fs, double x, double targetA,
                                       double targetB, double targetC,
                                       bool active) {
  // One-pole glides: the frequency target freezes at <= 0 (the HPF's Off
  // state keeps its last design point); the gain/Q targets always glide.
  if (targetA > 0.0) smoothA += tauCoef * (targetA - smoothA);
  smoothB += tauCoef * (targetB - smoothB);
  smoothC += tauCoef * (targetC - smoothC);
  blend += tauCoef * ((active ? 1.0 : 0.0) - blend);
  // Re-derive the coefficients only when a smoothed value's bits moved (the
  // last-applied cache: a settled band never re-designs per sample).
  if (smoothA != lastA || smoothB != lastB || smoothC != lastC) {
    lastA = smoothA;
    lastB = smoothB;
    lastC = smoothC;
    designCoefs(fs);
  }
  if (!active && blend <= kOffBlend) {
    blend = 0.0;
    return x;  // true bypass: the biquad does not run at all
  }
  const double y = biquad.process(x);
  return blend * y + (1.0 - blend) * x;
}

// ---------------------------------------------------------------------------
// prepare / reset / setParams
// ---------------------------------------------------------------------------
void Stress8DSP::prepare(double sampleRate) {
  sampleRate_ = sampleRate;
  oversampler_.initProcessing(static_cast<size_t>(kChunkSamples));
  // Arm the audio-path bands (the slot kinds are fixed; the glide rate needs
  // the rate).
  for (int ch = 0; ch < 2; ++ch) {
    audioHpf_[ch].kind = BandKind::HighPass;
    audioHpf_[ch].arm(sampleRate);
    postEq_[ch][0].kind = BandKind::LowShelf;
    postEq_[ch][1].kind = BandKind::Peak;
    postEq_[ch][2].kind = BandKind::HighShelf;
    postEq_[ch][0].arm(sampleRate);
    postEq_[ch][1].arm(sampleRate);
    postEq_[ch][2].arm(sampleRate);
  }
  updateCoefs();
  reset();
  prepared_ = true;
}

void Stress8DSP::reset() {
  for (auto& b : detHpf_) b.reset();
  for (auto& b : detEq_) b.reset();
  for (auto& b : detLpf_) b.reset();
  envLevel_.fill(0.0);
  envSec_.fill(0.0);
  dcX1_.fill(0.0);
  dcY1_.fill(0.0);
  rmsSq_.fill(0.0);
  fbPrev_.fill(0.0);
  xfmrLp_.fill(0.0);
  xfmrFol_.fill(0.0);
  classASm_.fill(0.0);
  atModPhase_ = 0.0;
  oversampler_.reset();
  // The audio-path bands snap onto the CURRENT targets (a fresh block has no
  // history to glide from) and their biquad states clear.
  snapAudioBands();
  grMeterDb_.store(0.0f, std::memory_order_relaxed);
  inMeterDb_.store(static_cast<float>(kMeterFloorDb), std::memory_order_relaxed);
  outMeterDb_.store(static_cast<float>(kMeterFloorDb), std::memory_order_relaxed);
}

// Snap every audio-path band onto the current parameter targets (prepare /
// reset: no ramp). The HPF's Off state parks its design point at the bottom
// of the law so the first enable glides from a sane frequency.
void Stress8DSP::snapAudioBands() {
  const bool lowOn = std::fabs(eqLowDb_) > 0.05;
  const bool midOn = std::fabs(eqMidDb_) > 0.05;
  const bool highOn = std::fabs(eqHighDb_) > 0.05;
  for (int ch = 0; ch < 2; ++ch) {
    audioHpf_[ch].snapTo(hpfOn_ ? hpfHz_ : stress8::kS8HpfLoHz, 0.0, 0.0, hpfOn_);
    audioHpf_[ch].designCoefs(sampleRate_);
    audioHpf_[ch].resetState();
    postEq_[ch][0].snapTo(eqLowHz_, eqLowDb_, 0.0, lowOn);
    postEq_[ch][0].designCoefs(sampleRate_);
    postEq_[ch][0].resetState();
    postEq_[ch][1].snapTo(eqMidHz_, eqMidDb_, eqMidQ_, midOn);
    postEq_[ch][1].designCoefs(sampleRate_);
    postEq_[ch][1].resetState();
    postEq_[ch][2].snapTo(eqHighHz_, eqHighDb_, 0.0, highOn);
    postEq_[ch][2].designCoefs(sampleRate_);
    postEq_[ch][2].resetState();
  }
}

void Stress8DSP::setParams(const Params& p) {
  params_ = p;
  params_.ratio = std::clamp(p.ratio, 0, kNumRatios - 1);
  params_.detectorMode = std::clamp(p.detectorMode, 0, kNumDetectorModes - 1);
  params_.audioMode = std::clamp(p.audioMode, 0, kNumAudioModes - 1);
  params_.dynamicsMode = std::clamp(p.dynamicsMode, 0, kNumDynamicsModes - 1);
  updateCoefs();
}

void Stress8DSP::updateCoefs() {
  const double fs = sampleRate_ > 0.0 ? sampleRate_ : 48000.0;
  trimGain_ = dbToLinear(stress8::s8InputTrimDb(params_.inputTrim));
  driveGain_ = dbToLinear(stress8::s8InputGainDb(params_.inputGain));
  // Unity-at-defaults normalization: the soft clipper is small-signal unity,
  // so the quiet-signal chain gain ahead of the gain law is exactly
  // driveGain_ -- dividing the AUDIO path by it makes the reference
  // operating point (any quiet input at the 0 dB trim) render unity at ANY
  // drive setting (defaults included: Out = 0 dB means true 0 dB). The
  // DETECTOR path keeps the driven level: the threshold references the
  // driven signal, which is what makes higher drive engage compression.
  driveNorm_ = 1.0 / driveGain_;
  const double atkMs = stress8::s8AttackMs(params_.attack);
  const double relMs = stress8::s8ReleaseMs(params_.release);
  detectorMode_ = std::clamp(params_.detectorMode, 0, kNumDetectorModes - 1);
  audioMode_ = std::clamp(params_.audioMode, 0, kNumAudioModes - 1);
  dynamicsMode_ = std::clamp(params_.dynamicsMode, 0, kNumDynamicsModes - 1);
  dynFet_ = (dynamicsMode_ == 1);
  dynProgram_ = (dynamicsMode_ == 2);
  dynLift_ = (dynamicsMode_ == 3);
  dynAtMod_ = (dynamicsMode_ == 4);
  // The FET law scales both envelope times into the fast region and narrows
  // the knee (the punchy curve); every other law runs the knob's raw times.
  const double atkMsEff = dynFet_ ? atkMs * kFetAtkScale : atkMs;
  const double relMsEff = dynFet_ ? relMs * kFetRelScale : relMs;
  // Retention poles: exp(-1 / (time_seconds * fs)) — a one-pole that covers
  // ~63% of the way in the stated time.
  atkCoef_ = std::exp(-1.0 / (std::max(0.005, atkMsEff) * 0.001 * fs));
  relCoef_ = std::exp(-1.0 / (std::max(5.0, relMsEff) * 0.001 * fs));
  kneeWidthDb_ = dynFet_ ? kFetKneeWidthDb : kGainKneeWidthDb;
  outputGainLin_ = dbToLinear(stress8::s8OutputGainDb(params_.outputGain));
  ratioIndex_ = std::clamp(params_.ratio, 0, kNumRatios - 1);
  ratioR_ = stress8::kS8RatioValues[ratioIndex_];
  useHpf_ = stress8::s8DetectorModeUsesHpf(detectorMode_);
  useEmph_ = stress8::s8DetectorModeUsesEmph(detectorMode_);
  useLpf_ = stress8::s8DetectorModeUsesLpf(detectorMode_);
  useRms_ = stress8::s8DetectorModeIsRms(detectorMode_);
  useMs_ = stress8::s8DetectorModeIsMs(detectorMode_);
  useFeedback_ = stress8::s8DetectorModeIsFeedback(detectorMode_);
  useShaped_ = stress8::s8AudioModeIsShaped(audioMode_);
  // The 10:1 character uses the dual-stage (program-dependent) release, and
  // so does the Program law at every ratio (its whole point is the depth-
  // stretched recovery).
  optoDualStage_ = (ratioR_ >= 10.0 && ratioR_ < 20.0) || dynProgram_;
  // Dual-stage secondary release: a slower pole than the main release (the
  // opto character's slow, program-dependent recovery). Documented approx of
  // the reference behaviour.
  secRelCoef_ = std::pow(relCoef_, 0.25);
  // The RMS detector's mean-square pole + the AtMod LFO increment.
  rmsTauCoef_ = std::exp(-1.0 / (kRmsTauSeconds * fs));
  atModInc_ = kAtModRateHz / fs;
  // The transformer low-end control coefficients (base rate).
  xfmrLpCoef_ = std::exp(-2.0 * kPi * kXfmrBassHz / fs);
  xfmrFolCoef_ = std::exp(-1.0 / (kXfmrFolTauSeconds * fs));
  // The Class A smoother runs at the oversampled rate (4x).
  classASmCoef_ = std::exp(-2.0 * kPi * kClassASmoothHz / (4.0 * fs));
  // The gain-law threshold (dBFS) — the THRESHOLD knob's law.
  thresholdDb_ = stress8::s8ThresholdDb(params_.threshold);
  // Audio-path band targets (the SmoothBands glide toward these per sample).
  hpfHz_ = stress8::s8HpfHz(params_.hpf);
  hpfOn_ = hpfHz_ > 0.0;
  eqLowHz_ = stress8::s8EqLowFreqHz(params_.eqLowFreq);
  eqLowDb_ = stress8::s8EqGainDb(params_.eqLowGain);
  eqMidHz_ = stress8::s8EqMidFreqHz(params_.eqMidFreq);
  eqMidDb_ = stress8::s8EqGainDb(params_.eqMidGain);
  eqMidQ_ = stress8::s8EqMidQ(params_.eqMidQ);
  eqHighHz_ = stress8::s8EqHighFreqHz(params_.eqHighFreq);
  eqHighDb_ = stress8::s8EqGainDb(params_.eqHighGain);
  eqAnyActive_ = std::fabs(eqLowDb_) > 0.05 || std::fabs(eqMidDb_) > 0.05 ||
                 std::fabs(eqHighDb_) > 0.05;

  // Detector filter coefficients. Both channels get the same coefficients;
  // the filter STATE stays per-channel (set in reset()).
  if (useHpf_) {
    biquadHighPass(detHpf_[0], fs, 100.0, 0.7071);
    biquadHighPass(detHpf_[1], fs, 100.0, 0.7071);
  }
  if (useEmph_) {
    biquadPeaking(detEq_[0], fs, 6000.0, 6.0, 1.2);
    biquadPeaking(detEq_[1], fs, 6000.0, 6.0, 1.2);
  }
  if (useLpf_) {
    biquadLowPass(detLpf_[0], fs, stress8::kS8ScLpfHz, 0.7071);
    biquadLowPass(detLpf_[1], fs, stress8::kS8ScLpfHz, 0.7071);
  }
}

// ---------------------------------------------------------------------------
// The gain laws: detector envelope magnitude (linear) -> applied gain.
// The Feed/FET/Program/AtMod laws share the C1-continuous soft knee around
// the THRESHOLD knob's set point (the FET law narrows the knee); the Lift law
// is the inverted knee (quiet lifted, loud passed). 1:1 is a hard bypass for
// every law (the saturation path is untouched).
// ---------------------------------------------------------------------------
double Stress8DSP::gainLaw(double envMag) const {
  if (ratioR_ <= 1.0) return 1.0;
  const double envDb = linearToDb(envMag);
  if (dynLift_) {
    // The inverted knee: below the threshold the gain rises toward the max
    // lift over the span; at/above it the signal passes at unity.
    const double below = thresholdDb_ - envDb;
    if (below <= 0.0) return 1.0;
    const double t = below / kLiftSpanDb;
    return dbToLinear(kLiftMaxDb * (t < 1.0 ? t : 1.0));
  }
  const double halfK = kneeWidthDb_ * 0.5;
  const double oneMinusInvR = 1.0 - 1.0 / ratioR_;
  const double thr = thresholdDb_;
  double redDb;
  if (envDb >= thr + halfK) {
    // Above the knee: the full ratio.
    redDb = oneMinusInvR * (envDb - thr);
  } else if (envDb > thr - halfK) {
    // In the knee: a quadratic that meets both outer regions with equal slope.
    const double d = (envDb - thr) + halfK; // 0 .. knee width
    redDb = oneMinusInvR * d * d / (2.0 * kneeWidthDb_);
  } else {
    redDb = 0.0;
  }
  double gain = dbToLinear(-redDb);
  if (gain < kGainFloorLin) gain = kGainFloorLin;
  if (gain > 1.0) gain = 1.0;
  return gain;
}

// ---------------------------------------------------------------------------
// The 4x-oversampled saturation of one chunk (every shaped color).
// ---------------------------------------------------------------------------
void Stress8DSP::processDistChunk(int len, int numCh) {
  const float* inPtrs[2] = {compBuf_[0].data(), compBuf_[1].data()};
  juce::dsp::AudioBlock<const float> upIn(inPtrs, 2, static_cast<size_t>(len));
  juce::dsp::AudioBlock<float> up = oversampler_.processSamplesUp(upIn);
  const size_t upLen = up.getNumSamples();
  // Per-mode pre-drive + level-match trim (the constants above carry the
  // calibration notes).
  double pre = kDist2PreDrive;
  double outTrim = kDist2OutTrim;
  switch (audioMode_) {
    case 2: pre = kDist3PreDrive; outTrim = kDist3OutTrim; break;
    case 3: pre = kGritPreDrive; outTrim = kGritOutTrim; break;
    case 4: pre = kXfmrPreDrive; outTrim = kXfmrOutTrim; break;
    case 5: pre = kClassAPreDrive; outTrim = kClassAOutTrim; break;
    default: break;  // 1: Dist 2 (the defaults above)
  }
  const double dist3Norm = std::tanh(1.45);
  for (int ch = 0; ch < 2; ++ch) {
    float* d = up.getChannelPointer(ch);
    for (size_t i = 0; i < upLen; ++i) {
      // The pre-drive puts the nominal peak into the shaper knee; the
      // out-trim level-matches the color against the other modes (see the
      // constants above).
      const double x = static_cast<double>(d[i]) * pre;
      double y;
      switch (audioMode_) {
        case 1: {
          // Dist 2: asymmetric — a squared bias then a tanh. The bias
          // coefficient is the even-order knob: 0.6 puts the asymmetric
          // transfer deep enough into the knee that the 2nd harmonic
          // DOMINATES (the tests pin it).
          const double biased = x + 0.6 * x * x;
          y = std::tanh(1.15 * biased) * outTrim;
          break;
        }
        case 2:
          // Dist 3: symmetric tanh (odd-order colouration).
          y = std::tanh(1.45 * x) / dist3Norm * outTrim;
          break;
        case 3: {
          // Grit: the bias kink at zero (the slope pair is the even-order
          // knob) into a hard odd limit (the rational asymptote at +/-1).
          const double u = (x >= 0.0 ? kGritPosSlope : kGritNegSlope) * x;
          const double gu = kGritLimitGain * u;
          y = gu / std::sqrt(1.0 + gu * gu) * outTrim;
          break;
        }
        case 4: {
          // Transformer: the rational hysteresis-family curve around a
          // squared-bias operating point (the even-order knob).
          const double u = x + kXfmrBias * x * x;
          y = u / (1.0 + kXfmrCurveB * u * u) * kXfmrCurveNorm * outTrim;
          break;
        }
        default: {  // 5: Class A
          // The fifth-order odd polynomial (dense, smooth
          // saturation), the soft odd limit keeping it bounded, then the
          // one-pole stabilizing smoother (at the oversampled rate).
          const double x2 = x * x;
          const double p = x * (1.0 + kClassAPolyC3 * x2 + kClassAPolyC5 * x2 * x2);
          const double q = p / (1.0 + std::fabs(p) / kClassALimitLevel);
          classASm_[ch] = (1.0 - classASmCoef_) * q + classASmCoef_ * classASm_[ch];
          y = classASm_[ch] * outTrim;
          break;
        }
      }
      d[i] = static_cast<float>(y);
    }
  }
  float* outPtrs[2] = {postBuf_[0].data(), postBuf_[1].data()};
  juce::dsp::AudioBlock<float> downOut(outPtrs, 2, static_cast<size_t>(len));
  oversampler_.processSamplesDown(downOut);

  // A 5 Hz first-order DC block per channel on every asymmetric color (the
  // bias stages leave an offset; this removes it without touching the audio
  // band).
  if (audioMode_ == 1 || audioMode_ == 3 || audioMode_ == 4) {
    const double R = std::exp(-2.0 * kPi * 5.0 / sampleRate_);
    for (int ch = 0; ch < numCh; ++ch) {
      for (int i = 0; i < len; ++i) {
        const double x = postBuf_[ch][i];
        const double y = R * dcY1_[ch] + x - dcX1_[ch];
        dcX1_[ch] = x;
        dcY1_[ch] = y;
        postBuf_[ch][i] = static_cast<float>(y);
      }
    }
  }

  // The transformer's low-end control (base rate): a one-pole low-pass
  // blended into the output — lifted at quiet levels, sagging below unity
  // once the drive follower says the stage is driven.
  if (audioMode_ == 4) {
    for (int ch = 0; ch < numCh; ++ch) {
      for (int i = 0; i < len; ++i) {
        const double y = postBuf_[ch][i];
        xfmrLp_[ch] = (1.0 - xfmrLpCoef_) * y + xfmrLpCoef_ * xfmrLp_[ch];
        xfmrFol_[ch] = (1.0 - xfmrFolCoef_) * std::fabs(y) + xfmrFolCoef_ * xfmrFol_[ch];
        const double drive = std::min(1.0, xfmrFol_[ch] / kXfmrDriveRef);
        postBuf_[ch][i] = static_cast<float>(
            y + kXfmrBassLift * (1.0 - kXfmrBassSag * drive) * xfmrLp_[ch]);
      }
    }
  }
}

// ---------------------------------------------------------------------------
// One chunk: detector -> gain law -> audio mode -> makeup -> write back.
// ---------------------------------------------------------------------------
void Stress8DSP::processChunk(juce::AudioBuffer<float>& buffer, int start,
                              int len, int numCh, float& blockMinGain,
                              float& blockMaxIn, float& blockMaxOut) {
  // The chunk is a slice of the host buffer: offset the working pointers so
  // each chunk reads/writes its OWN samples. The scratch buffers below
  // (compBuf_/postBuf_) are chunk-local and stay indexed from 0.
  float* ptr[2] = {buffer.getWritePointer(0, start),
                   numCh > 1 ? buffer.getWritePointer(1, start) : nullptr};

  // Envelope update for one envelope slot (single-stage, or dual-stage on
  // the 10:1 / Program characters). `slot` is 0 for the shared (linked)
  // envelope, else the channel index. `atkMul`/`relMul` are the AtMod
  // slow-LFO factors scaling the attack and release speeds (both 1.0 for
  // every other law).
  auto updateEnv = [&](int slot, double mag, double atkMul, double relMul) {
    // A non-finite detector sample (upstream NaN/inf) must never enter the
    // one-pole followers: a NaN here latches envLevel_/envSec_ forever
    // (NaN*x + NaN = NaN), silently killing compression until reset.
    if (!std::isfinite(mag)) mag = 0.0f;
    if (optoDualStage_) {
      double secTau = (mag <= envSec_[slot]) ? secRelCoef_ : atkCoef_;
      if (dynProgram_ && mag <= envSec_[slot]) {
        // Program: the recovery pole stretches with the reduction depth over
        // the threshold (tau_rel *= 1 + k*GR) — deeper reduction, slower
        // recovery.
        const double overDb =
            std::max(0.0, linearToDb(envLevel_[slot]) - thresholdDb_);
        const double stretch = 1.0 + kProgramStretchPerDb * overDb;
        secTau = 1.0 - (1.0 - secRelCoef_) / stretch;
      }
      const double secStep = std::min(1.0, (1.0 - secTau) * relMul);
      envSec_[slot] = secStep * mag + (1.0 - secStep) * envSec_[slot];
      if (envSec_[slot] < 1e-15) envSec_[slot] = 0.0;
      if (mag > envLevel_[slot]) {
        const double atkStep = std::min(1.0, (1.0 - atkCoef_) * atkMul);
        envLevel_[slot] = atkStep * mag + (1.0 - atkStep) * envLevel_[slot];
      } else {
        // Falling: blend toward the slower of the instantaneous level and the
        // secondary follower (the program-dependent recovery).
        const double target = (mag <= envSec_[slot]) ? envSec_[slot] : mag;
        envLevel_[slot] = 0.5 * target + 0.5 * envLevel_[slot];
      }
      if (envLevel_[slot] < 1e-15) envLevel_[slot] = 0.0;
    } else {
      const double tau = (mag <= envLevel_[slot]) ? relCoef_ : atkCoef_;
      const double mul = (mag <= envLevel_[slot]) ? relMul : atkMul;
      const double step = std::min(1.0, (1.0 - tau) * mul);
      envLevel_[slot] = step * mag + (1.0 - step) * envLevel_[slot];
      if (envLevel_[slot] < 1e-15) envLevel_[slot] = 0.0;
    }
  };

  for (int i = 0; i < len; ++i) {
    // AtMod: the slow LFO modulates the envelope speeds ANTI-PHASE (attack
    // fast while release slow, and back) — the pumping. In-phase modulation
    // of both speeds would be quasi-statically invariant (the envelope's
    // equilibrium depends on the speed RATIO, not the scale); the anti-phase
    // pair shifts the rise/fall balance, so the applied gain breathes at the
    // LFO rate. Phase wraps at one turn.
    double atkMul = 1.0, relMul = 1.0;
    if (dynAtMod_) {
      const double s = kAtModDepth * std::sin(2.0 * kPi * atModPhase_);
      atkMul = 1.0 + s;
      relMul = std::max(0.1, 1.0 - s);
      atModPhase_ += atModInc_;
      if (atModPhase_ >= 1.0) atModPhase_ -= 1.0;
    }
    double c[2] = {0.0, 0.0};
    double det[2] = {0.0, 0.0};
    for (int ch = 0; ch < numCh; ++ch) {
      const double x = ptr[ch][i];
      const double ax = std::fabs(x);
      if (ax > blockMaxIn) blockMaxIn = static_cast<float>(ax);
      // The input redesign's chain order: the Input trim FIRST, then the
      // Gain drive into the clipper (a negative trim simply feeds the
      // clipper a quieter signal).
      const double xd = (x * trimGain_) * driveGain_;
      c[ch] = softClip(xd);
      if (useFeedback_) {
        // Feedback detection: the envelope taps the POST-GAIN level (the
        // previous sample's output magnitude — a one-sample-delayed loop).
        // The gain law settles where the OUTPUT sits at the threshold: the
        // auto-leveling topology (gentler, program-dependent).
        det[ch] = fbPrev_[ch];
        continue;
      }
      // Feedforward detector: clone the driven, clipped input, then the
      // optional side-chain shaping.
      double d = c[ch];
      if (useHpf_) d = detHpf_[ch].process(d);
      if (useEmph_) d = detEq_[ch].process(d);
      if (useLpf_) d = detLpf_[ch].process(d);
      if (useRms_) {
        // RMS detection: the mean-square one-pole feeds the sqrt magnitude —
        // the envelope follows the level's energy, not its peaks.
        rmsSq_[ch] = (1.0 - rmsTauCoef_) * (d * d) + rmsTauCoef_ * rmsSq_[ch];
        d = std::sqrt(rmsSq_[ch]);
      }
      det[ch] = d;
    }

    double gain[2] = {1.0, 1.0};
    if (useMs_ && numCh > 1) {
      // M/S detection: the mid/side matrix feeds TWO envelopes and each side
      // gets its own gain — a side transient ducks the side without dragging
      // the mid down (the linked law's max-merge generalizes to per-side).
      const double mid = 0.5 * (det[0] + det[1]);
      const double side = 0.5 * (det[1] - det[0]);
      updateEnv(0, std::fabs(mid), atkMul, relMul);
      updateEnv(1, std::fabs(side), atkMul, relMul);
      const double gM = gainLaw(envLevel_[0]);
      const double gS = gainLaw(envLevel_[1]);
      gain[0] = gM;
      gain[1] = gS;
      const double compMid = mid * gM;
      const double compSide = side * gS;
      compBuf_[0][i] = static_cast<float>((compMid + compSide) * driveNorm_);
      compBuf_[1][i] = static_cast<float>((compMid - compSide) * driveNorm_);
      if (gM < blockMinGain) blockMinGain = static_cast<float>(gM);
      if (gS < blockMinGain) blockMinGain = static_cast<float>(gS);
    } else if (numCh > 1) {
      // Stereo is linked by default: one envelope driven by the louder
      // channel's detector level, one gain applied to both (the image stays
      // put under compression).
      const double mag = std::max(std::fabs(det[0]), std::fabs(det[1]));
      updateEnv(0, mag, atkMul, relMul);
      const double g = gainLaw(envLevel_[0]);
      gain[0] = gain[1] = g;
      // driveNorm_: the audio path's unity normalization (see updateCoefs);
      // the detector above ran on the UNnormalized driven level.
      compBuf_[0][i] = static_cast<float>(c[0] * g * driveNorm_);
      compBuf_[1][i] = static_cast<float>(c[1] * g * driveNorm_);
      if (g < blockMinGain) blockMinGain = static_cast<float>(g);
    } else {
      for (int ch = 0; ch < numCh; ++ch) {
        updateEnv(ch, std::fabs(det[ch]), atkMul, relMul);
        const double g = gainLaw(envLevel_[ch]);
        gain[ch] = g;
        compBuf_[ch][i] = static_cast<float>(c[ch] * g * driveNorm_);
        if (g < blockMinGain) blockMinGain = static_cast<float>(g);
      }
    }

    if (useFeedback_) {
      // Store the post-gain magnitude the next sample's detector reads.
      for (int ch = 0; ch < numCh; ++ch)
        fbPrev_[ch] = std::fabs(c[ch] * gain[ch]);
    }
  }

  // (1) The tunable audio-path HPF, in place on the compressed buffer and
  // BEFORE the audio character (rumble never reaches the saturation stage).
  // A settled Off band (blend at the floor on every live channel) skips the
  // pass entirely.
  bool hpfSkip = !hpfOn_;
  for (int ch = 0; ch < numCh && hpfSkip; ++ch)
    if (audioHpf_[ch].blend != 0.0) hpfSkip = false;
  if (!hpfSkip) {
    for (int ch = 0; ch < numCh; ++ch) {
      SmoothBand& band = audioHpf_[ch];
      for (int i = 0; i < len; ++i) {
        compBuf_[ch][i] = static_cast<float>(
            band.process(sampleRate_, compBuf_[ch][i], hpfOn_ ? hpfHz_ : 0.0,
                         0.0, 0.0, hpfOn_));
      }
    }
  }
  // The oversampling stage is 2-channel; feed it a duplicated mono channel
  // (AFTER the HPF, so the mirror carries the filtered signal).
  if (numCh == 1 && useShaped_)
    for (int i = 0; i < len; ++i) compBuf_[1][i] = compBuf_[0][i];

  // (2) The color shaper (every shaped mode runs the oversampled stage).
  if (useShaped_) processDistChunk(len, numCh);

  // (3) Write back: the post EQ (low shelf -> mid peak -> high shelf), then
  // the makeup gain. A fully settled flat EQ skips the band passes.
  const bool lowOn = std::fabs(eqLowDb_) > 0.05;
  const bool midOn = std::fabs(eqMidDb_) > 0.05;
  const bool highOn = std::fabs(eqHighDb_) > 0.05;
  bool eqSkip = !eqAnyActive_;
  for (int ch = 0; ch < numCh && eqSkip; ++ch)
    for (int band = 0; band < 3 && eqSkip; ++band)
      if (postEq_[ch][band].blend != 0.0) eqSkip = false;
  for (int ch = 0; ch < numCh; ++ch) {
    const float* src = useShaped_ ? postBuf_[ch].data() : compBuf_[ch].data();
    for (int i = 0; i < len; ++i) {
      double y = src[i];
      if (!eqSkip) {
        y = postEq_[ch][0].process(sampleRate_, y, eqLowHz_, eqLowDb_, 0.0,
                                   lowOn);
        y = postEq_[ch][1].process(sampleRate_, y, eqMidHz_, eqMidDb_, eqMidQ_,
                                   midOn);
        y = postEq_[ch][2].process(sampleRate_, y, eqHighHz_, eqHighDb_, 0.0,
                                   highOn);
      }
      y *= outputGainLin_;
      if (!std::isfinite(y)) y = 0.0;
      ptr[ch][i] = static_cast<float>(y);
      const double ay = std::fabs(y);
      if (ay > blockMaxOut) blockMaxOut = static_cast<float>(ay);
    }
  }
}

// ---------------------------------------------------------------------------
// process: slice the block, run each chunk, publish the per-block meters.
// ---------------------------------------------------------------------------
void Stress8DSP::process(juce::AudioBuffer<float>& buffer) {
  if (!prepared_ || sampleRate_ <= 0.0 || buffer.getNumSamples() == 0)
    return;
  const int numCh = std::min(2, buffer.getNumChannels());
  const int numSamples = buffer.getNumSamples();

  float blockMinGain = 1.0f;
  float blockMaxIn = 0.0f;
  float blockMaxOut = 0.0f;
  for (int start = 0; start < numSamples; start += kChunkSamples) {
    const int len = std::min(kChunkSamples, numSamples - start);
    processChunk(buffer, start, len, numCh, blockMinGain, blockMaxIn,
                 blockMaxOut);
  }

  grMeterDb_.store(
      static_cast<float>(std::max(kMeterFloorDb, linearToDb(blockMinGain))),
      std::memory_order_relaxed);
  inMeterDb_.store(
      static_cast<float>(std::max(kMeterFloorDb, linearToDb(blockMaxIn))),
      std::memory_order_relaxed);
  outMeterDb_.store(
      static_cast<float>(std::max(kMeterFloorDb, linearToDb(blockMaxOut))),
      std::memory_order_relaxed);
}

int Stress8DSP::latencySamples() const {
  if (!prepared_ || !useShaped_) return 0;
  return static_cast<int>(std::lround(oversampler_.getLatencyInSamples()));
}