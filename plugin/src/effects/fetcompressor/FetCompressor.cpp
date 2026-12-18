#include "FetCompressor.h"

namespace {
constexpr double kTwoPi = 6.283185307179586;

// 0..1 -> 20 Hz..1.2 kHz (log) -- the side-chain HPF face.
double scHpHzFromNorm(double n) {
  return 20.0 * std::pow(1200.0 / 20.0, juce::jlimit(0.0, 1.0, n));
}
// 0..1 -> 3 kHz..20 kHz (log) -- the side-chain LPF face (-12 dB/oct).
double scLpHzFromNorm(double n) {
  return 3000.0 * std::pow(20000.0 / 3000.0, juce::jlimit(0.0, 1.0, n));
}
// 0..1 -> 30 Hz..16 kHz (log) -- the semiparametric band centre face.
double scBandHzFromNorm(double n) {
  return 30.0 * std::pow(16000.0 / 30.0, juce::jlimit(0.0, 1.0, n));
}
// 0..1 -> -12..+12 dB (linear) band gain.
double scBandGainDbFromNorm(double n) {
  return -12.0 + 24.0 * juce::jlimit(0.0, 1.0, n);
}
}  // namespace

//==============================================================================
// The two-axis contract: preset table + detect-mode names
//==============================================================================
const char* FetCompressor::presetName(int preset) {
  static const char* const kNames[kNumPresets] = {
      "Studio", "Vocal", "Fat Bass", "SnareSnap", "Pump", "AllFET"};
  return kNames[static_cast<size_t>(juce::jlimit(0, kNumPresets - 1, preset))];
}

const char* FetCompressor::presetBlurb(int preset) {
  static const char* const kBlurbs[kNumPresets] = {
      "The classic FET glue -- smooth 4:1 squash, transparent tone",
      "Forward and smooth -- 8:1 with lifted presence and a touch of drive",
      "Slow and fat -- long attack and release with a low-shelf boost",
      "Snap -- fastest attack, 20:1 clamp, mid bump, quick recovery",
      "The breathing pump -- slow attack, fastest release, deep threshold",
      "All button -- flat response plus the FET saturator in full voice"};
  return kBlurbs[static_cast<size_t>(juce::jlimit(0, kNumPresets - 1, preset))];
}

// The detect-mode names in the ENGINE's mode order (the process() detect
// switch is authoritative): Linked = L+R one detector, Dual = per-channel,
// Reversed = cross-driven, Mid = 0.5(L+R), Side = 0.8660254(L-R).
const char* FetCompressor::detectModeName(int mode) {
  static const char* const kNames[kNumDetect] = {
      "Linked", "Dual", "Reversed", "Mid", "Side"};
  return kNames[static_cast<size_t>(juce::jlimit(0, kNumDetect - 1, mode))];
}

// The circuit-mode names (the fetMode axis; engine-truth, APPEND-ONLY order).
const char* FetCompressor::circuitModeName(int mode) {
  static const char* const kNames[kNumCircuitModes] = {
      "Classic", "Feed", "RMS", "Hard", "Auto", "Pre-Sat", "Clean", "Smooth"};
  return kNames[static_cast<size_t>(juce::jlimit(0, kNumCircuitModes - 1, mode))];
}

const char* FetCompressor::circuitModeBlurb(int mode) {
  static const char* const kBlurbs[kNumCircuitModes] = {
      // Classic:
      "the shipped circuit -- feedback detector, 6 dB soft knee, FET saturation stage",
      // Feed:
      "feedforward detection -- the detector reads the input only: program-independent and cleaner",
      // RMS:
      "RMS detection -- an averaged envelope: thicker and more program-dependent (opto-like)",
      // Hard:
      "hard knee -- zero knee width: GR = over x (1 - 1/R) above the threshold",
      // Auto:
      "program-dependent release -- deeper gain reduction stretches the release up to 6x",
      // Pre-Sat:
      "saturation BEFORE the gain cell -- the detector hears the saturated signal",
      // Clean:
      "transparent hi-fi -- feedforward detection, soft knee, no saturation (Sat is inert here)",
      // Smooth:
      "gentle glue -- feedforward + program-dependent release, no saturation: never colors, never pumps"};
  return kBlurbs[static_cast<size_t>(juce::jlimit(0, kNumCircuitModes - 1, mode))];
}

void FetCompressor::setCircuitMode(int mode) {
  const int m = juce::jlimit(0, kNumCircuitModes - 1, mode);
  if (m == circuitMode_)
    return;
  circuitMode_ = m;
  // The detector semantics differ between circuits (feedback vs feedforward,
  // peak vs RMS envelope, pre- vs post-gain saturation): re-seed both
  // detectors on EVERY mode change (the bypass/All re-entry edge) so the new
  // mode's law never starts on the old mode's frozen envelope. The 2 ms
  // applied-gain glide in process() absorbs the level step; the envelope at
  // its silence floor reads -140 dBFS in the GR law, so the attack ramps the
  // gain in instead of stamping a transient.
  detA_.reseed();
  detB_.reseed();
}

// PINNED preset table (ratio/threshold/attack/release/sag/scHp/scLp/body/mid/
// presence/sat). Detent-legal by construction: every ratio is k/5, every
// attack/release is k/6. Preset 0 (Studio) == the Params defaults; the
// threshold of each classic-ratio row equals that ratio's re-base baseline
// (4:1 -> 4/9 = -24 dB, 8:1 -> 5/9 = -18 dB, 20:1 -> 7/9 = -6 dB) EXCEPT
// Pump, which deliberately sits below its 4:1 baseline (3/9 = -30 dB) --
// the deeper threshold is the pumping character, and the row is the
// push-order discriminator in the tests (threshold pushed AFTER ratio, or
// the re-base would clobber it to 4/9). AllFET parks at the 5/9 All baseline.
FetCompressor::Preset11 FetCompressor::presetForMode(int preset) {
  static const Preset11 kTable[kNumPresets] = {
      //  ratio   threshold  attack    release   sag    scHp   scLp  body  mid    pres   sat
      {0.2, 4.0 / 9.0, 4.0 / 6.0, 3.0 / 6.0, 0.00, 0.393, 1.0, 0.5, 0.5, 0.50, 0.50},  // Studio
      {0.4, 5.0 / 9.0, 3.0 / 6.0, 3.0 / 6.0, 0.00, 0.55,  1.0, 0.5, 0.5, 0.60, 0.60},  // Vocal
      {0.4, 5.0 / 9.0, 6.0 / 6.0, 5.0 / 6.0, 0.00, 0.60,  1.0, 0.7, 0.5, 0.50, 0.50},  // Fat Bass
      {0.8, 7.0 / 9.0, 0.0,       1.0 / 6.0, 0.00, 0.393, 1.0, 0.5, 0.7, 0.50, 0.68},  // SnareSnap
      {0.2, 3.0 / 9.0, 6.0 / 6.0, 0.0,       0.25, 0.393, 1.0, 0.5, 0.5, 0.50, 0.60},  // Pump
      {1.0, 5.0 / 9.0, 4.0 / 6.0, 3.0 / 6.0, 0.00, 0.393, 1.0, 0.5, 0.5, 0.50, 0.75},  // AllFET
  };
  return kTable[static_cast<size_t>(juce::jlimit(0, kNumPresets - 1, preset))];
}

//==============================================================================
// Biquad (RBJ cookbook)
//==============================================================================
void FetCompressor::Biquad::setLowPass(double sr, double hz) noexcept {
  const double w0 = kTwoPi * std::min(hz, sr * 0.49) / sr;
  const double sn = std::sin(w0), cs = std::cos(w0);
  const double a = sn / (2.0 * 1.0);  // Q = 1 (Butterworth-ish 2-pole)
  const double a0 = 1.0 + a;
  setTarget(static_cast<float>((1.0 - cs) / (2.0 * a0)),
            static_cast<float>((1.0 - cs) / a0),
            static_cast<float>((1.0 - cs) / (2.0 * a0)),
            static_cast<float>(-2.0 * cs / a0),
            static_cast<float>((1.0 - a) / a0));
}

void FetCompressor::Biquad::setHighPass(double sr, double hz) noexcept {
  const double w0 = kTwoPi * std::min(hz, sr * 0.49) / sr;
  const double sn = std::sin(w0), cs = std::cos(w0);
  const double a = sn / (2.0 * 1.0);  // Q = 1
  const double a0 = 1.0 + a;
  setTarget(static_cast<float>((1.0 + cs) / (2.0 * a0)),
            static_cast<float>(-(1.0 + cs) / a0),
            static_cast<float>((1.0 + cs) / (2.0 * a0)),
            static_cast<float>(-2.0 * cs / a0),
            static_cast<float>((1.0 - a) / a0));
}

void FetCompressor::Biquad::setPeaking(double sr, double hz, double gainDb,
                                       double q) noexcept {
  const double w0 = kTwoPi * std::min(hz, sr * 0.49) / sr;
  const double sn = std::sin(w0), cs = std::cos(w0);
  const double A = std::pow(10.0, gainDb / 40.0);
  const double a = sn / (2.0 * q);
  const double a0 = 1.0 + a / A;
  setTarget(static_cast<float>((1.0 + a * A) / a0),
            static_cast<float>(-2.0 * cs / a0),
            static_cast<float>((1.0 - a * A) / a0),
            static_cast<float>(-2.0 * cs / a0),
            static_cast<float>((1.0 - a / A) / a0));
}

void FetCompressor::Biquad::setShelf(double sr, double hz, double gainDb, double q,
                                     bool high) noexcept {
  // RBJ Audio-EQ-Cookbook low shelf: exact identity at 0 dB and stable
  // (poles well inside the unit circle). The digital high shelf is the low
  // shelf mirrored z -> -z (flip the signs of b1 and a1) -- but that mirror
  // moves a shelf at f0 to (sr/2 - f0), so compute the low shelf at the
  // mirrored center (sr/2 - hz) to land the high shelf at hz. (The earlier
  // analog-prototype bilinear form was the identity at 0 dB in exact math but
  // put a double pole ON the unit circle, marginally unstable in float32.)
  const double center = high ? (sr * 0.5 - hz) : hz;
  const double w0 = 2.0 * juce::MathConstants<double>::pi * center / sr;
  const double c = std::cos(w0);
  const double A = std::pow(10.0, gainDb / 40.0);
  const double sA = std::sqrt(A);
  const double alpha = std::sin(w0) / (2.0 * q);
  double b0 = A * ((A + 1.0) - (A - 1.0) * c + 2.0 * sA * alpha);
  double b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * c);
  double b2 = A * ((A + 1.0) - (A - 1.0) * c - 2.0 * sA * alpha);
  const double a0 = (A + 1.0) + (A - 1.0) * c + 2.0 * sA * alpha;
  double a1 = -2.0 * ((A - 1.0) + (A + 1.0) * c);
  const double a2 = (A + 1.0) + (A - 1.0) * c - 2.0 * sA * alpha;
  if (high) { b1 = -b1; a1 = -a1; }  // z -> -z mirror: gain at Nyquist
  setTarget(static_cast<float>(b0 / a0), static_cast<float>(b1 / a0),
            static_cast<float>(b2 / a0), static_cast<float>(a1 / a0),
            static_cast<float>(a2 / a0));
}

void FetCompressor::Biquad::setMid(double sr, double hz, double gainDb,
                                   double q) noexcept {
  // RBJ peaking bell (same math as setPeaking), but writes the TARGETS so
  // process() ramps toward them (zipper-free, like the shelves). At 0 dB
  // (A=1) b0=1, b1=a1, b2=a2 -> the exact identity: true bypass.
  const double w0 = kTwoPi * std::min(hz, sr * 0.49) / sr;
  const double sn = std::sin(w0), cs = std::cos(w0);
  const double A = std::pow(10.0, gainDb / 40.0);
  const double a = sn / (2.0 * q);
  const double a0 = 1.0 + a / A;
  setTarget(static_cast<float>((1.0 + a * A) / a0),
            static_cast<float>(-2.0 * cs / a0),
            static_cast<float>((1.0 - a * A) / a0),
            static_cast<float>(-2.0 * cs / a0),
            static_cast<float>((1.0 - a / A) / a0));
}

//==============================================================================
// FetCompressor
//==============================================================================
void FetCompressor::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
  // Zipper-free tone-shelf turns: a ~10 ms per-sample coefficient ramp.
  const float mu = static_cast<float>(1.0 - std::exp(-1.0 / (0.010 * sampleRate_)));
  for (ShelfPair* t : {&shelfL_, &shelfR_}) {
    t->lo.mu = mu;
    t->mid.mu = mu;
    t->hi.mu = mu;
  }
  // The SC filters ramp their coefficient turns the same way: the setters
  // write the targets, process() ramps the live coefficients toward them.
  for (Detector* d : {&detA_, &detB_}) {
    d->hp.mu = mu;
    d->lp.mu = mu;
    d->band.mu = mu;
  }
  setParams(params_);
  // Fresh init / sample-rate change: clear every detector, envelope and
  // filter state and re-seed the smoothed threshold at its target (no ramp
  // from a stale value). The SC tuning survives: reset() copies
  // targets -> live and the SC setters keep the targets current.
  reset();
}

void FetCompressor::reset() {
  detA_.reset();
  detB_.reset();
  shelfL_.reset();
  shelfR_.reset();
  // Re-seed the applied threshold at its target and idle the GR meter: a
  // fresh init must not ramp the threshold from a stale value.
  thrSmoothDb_ = thrDb_;
  grMeterDb_ = 0.0f;
  // Re-seed the applied gain and the saturation crossfade at their idle /
  // target values (fresh-detector GR = 1 on the first sample, so seeding
  // unity carries no startup transient; the crossfade starts at the
  // current mode's path).
  grSmoothL_ = grSmoothR_ = 1.0f;
  satMix_ = bypassMode_ ? 0.0f : 1.0f;
  preSatMix_ = (circuitMode_ == kCircuitPreSat) ? 1.0f : 0.0f;
  lastGrDb_ = 0.0f;
}

void FetCompressor::updateBiquads(Detector& d) const {
  // Bandwidth narrows as the band gain rises:
  // Q = 1 + 2 * (gainDb + 12) / 24  ->  Q 1 (at -12/+0..-12) .. 3 (at +12).
  const double q = 1.0 + 2.0 * (scBandGainDb_ + 12.0) / 24.0;
  d.hp.setHighPass(sampleRate_, scHpHz_);
  d.lp.setLowPass(sampleRate_, scLpHz_);
  d.band.setPeaking(sampleRate_, scBandHz_, scBandGainDb_, q);
}

void FetCompressor::setParams(const Params& p) {
  // Mode-class edge detection (audit: frozen-detector re-entry): captured
  // BEFORE the mode members are recomputed below.
  const bool wasBypass = bypassMode_;
  const bool wasAll = allMode_;
  params_ = p;
  // Clamp every stored param to 0..1 (the round-trip gate's clamp range).
  params_.ratio = juce::jlimit(kMinParam, kMaxParam, p.ratio);
  params_.threshold = juce::jlimit(kMinParam, kMaxParam, p.threshold);
  params_.attack = juce::jlimit(kMinParam, kMaxParam, p.attack);
  params_.release = juce::jlimit(kMinParam, kMaxParam, p.release);
  params_.sag = juce::jlimit(kMinParam, kMaxParam, p.sag);
  params_.scHp = juce::jlimit(kMinParam, kMaxParam, p.scHp);
  params_.scLp = juce::jlimit(kMinParam, kMaxParam, p.scLp);
  params_.scBand = juce::jlimit(kMinParam, kMaxParam, p.scBand);
  params_.scBandGain = juce::jlimit(kMinParam, kMaxParam, p.scBandGain);
  params_.detect = juce::jlimit(kMinParam, kMaxParam, p.detect);
  params_.body = juce::jlimit(kMinParam, kMaxParam, p.body);
  params_.mid = juce::jlimit(kMinParam, kMaxParam, p.mid);
  params_.presence = juce::jlimit(kMinParam, kMaxParam, p.presence);
  params_.sat = juce::jlimit(kMinParam, kMaxParam, p.sat);

  ratioIdx_ = ratioIndexFromNorm(params_.ratio);
  atkIdx_ = atkRelIndexFromNorm(params_.attack);
  relIdx_ = atkRelIndexFromNorm(params_.release);
  detectIdx_ = detectIndexFromNorm(params_.detect);
  allMode_ = (ratioIdx_ == kNumRatios - 1);
  bypassMode_ = (ratioIdx_ == 0);  // 1:1: the compression circuit is off
  ratio_ = static_cast<float>((allMode_ || bypassMode_)
                                  ? kRatios[1]
                                  : kRatios[static_cast<size_t>(ratioIdx_ - 1)]);
  thrDb_ = static_cast<float>((allMode_ || bypassMode_)
                                  ? 0.0
                                  : thresholdDbFromNorm(params_.threshold));

  // Mode-entry re-seed (frozen-detector fix): during bypass/All the
  // detector envelope froze at its last (possibly hot) value and
  // thrSmoothDb_ kept ramping toward the 0 dB bypass threshold, so
  // re-entering a compressing detent stamped a spurious GR (decaying over
  // the release) onto whatever the frozen state held. On entry into a
  // COMPRESSING detent: fresh detector memory, the applied threshold at
  // its target, and the smoothed applied gain at unity -- re-entry starts
  // clean and the attack ramps the GR in (env at the silence floor reads
  // -140 dBFS in the GR law, so there is no spike).
  if (!allMode_ && !bypassMode_ && (wasBypass || wasAll)) {
    detA_.reseed();
    detB_.reseed();
    thrSmoothDb_ = thrDb_;
    grSmoothL_ = grSmoothR_ = 1.0f;
  }
  // Fresh-engine seed: before the first process() there is no prior audio
  // to protect, so setParams SEEDS the saturation crossfade at its target
  // (a ramp would stamp a transient on the opening samples -- e.g. the
  // bypass-identity test measures sample-exact unity).
  if (!started_) {
    satMix_ = bypassMode_ ? 0.0f : 1.0f;
    preSatMix_ = (circuitMode_ == kCircuitPreSat) ? 1.0f : 0.0f;
    grSmoothL_ = grSmoothR_ = 1.0f;
  }

  sagMs_ = kMaxSagMs * params_.sag;
  scHpHz_ = scHpHzFromNorm(params_.scHp);
  scLpHz_ = scLpHzFromNorm(params_.scLp);
  scBandHz_ = scBandHzFromNorm(params_.scBand);
  scBandGainDb_ = scBandGainDbFromNorm(params_.scBandGain);

  bodyDb_ = shelfDbFromNorm(params_.body);
  midDb_ = shelfDbFromNorm(params_.mid);
  presDb_ = shelfDbFromNorm(params_.presence);
  satIn_ = static_cast<float>(std::pow(10.0, 2.0 * kSatMaxDb * (params_.sat - 0.5) / 20.0));

  if (sampleRate_ <= 0.0)
    return;  // not prepared yet; process() is a no-op until prepare().

  const double invSr = 1.0 / sampleRate_;
  // The one-pole detector form: coef = 1 - exp(-1/(t*sr)).
  atkCoef_ = static_cast<float>(1.0 - std::exp(-invSr / (kAttackMs[static_cast<size_t>(atkIdx_)] * 0.001)));
  relCoef_ = static_cast<float>(1.0 - std::exp(-invSr / (kReleaseMs[static_cast<size_t>(relIdx_)] * 0.001)));
  // Sag 0 = direct (no smoothing); above 0 the detector's reading is
  // one-pole delayed by the dialed ms (detector-side only: zero host latency).
  sagCoef_ = (sagMs_ <= 0.0)
                ? 0.0f
                : static_cast<float>(1.0 - std::exp(-invSr / (sagMs_ * 0.001)));
  // Applied-threshold smoothing (~8 ms one-pole): the threshold knob is a
  // continuous face, so process() ramps thrSmoothDb_ toward thrDb_ per
  // sample. Ratio/attack/release are detent-quantised; their one-sample
  // gain steps are absorbed by the applied-gain one-pole below instead.
  thrCoef_ = static_cast<float>(1.0 - std::exp(-invSr / kThrSmoothSec));
  // Detent-step suppression (~2 ms one-pole, faster than every release
  // coefficient so real dynamics pass through): the applied gain AND the
  // saturation-path crossfade share this coefficient (see process()).
  gainSmoothCoef_ = static_cast<float>(1.0 - std::exp(-invSr / kGainSmoothSec));

  updateBiquads(detA_);
  updateBiquads(detB_);

  // Tone: Body (low shelf, 180 Hz) -> Mid (peaking, 850 Hz) -> Presence
  // (high shelf, 3.2 kHz). At 0 dB each stage is the exact identity, so all
  // three at noon = true bypass.
  for (ShelfPair* t : {&shelfL_, &shelfR_}) {
    t->lo.setShelf(sampleRate_, kBodyHz, bodyDb_, kShelfQ, false);
    t->mid.setMid(sampleRate_, kMidHz, midDb_, kMidQ);
    t->hi.setShelf(sampleRate_, kPresenceHz, presDb_, kShelfQ, true);
  }
}

float FetCompressor::detect(Detector& d, float drive) noexcept {
  // 1:1 bypass: no gain reduction at all (the compression circuit is off).
  if (bypassMode_) {
    d.grPrev = 1.0f;
    grMeterDb_ = 0.0f;
    return 1.0f;
  }
  // (a) DETECTION TAP. Classic/RMS/Hard/Auto/Pre-Sat are FEEDBACK: the
  // detector reads the already-compressed signal (the previous sample's
  // applied GR; one-sample delay, causal). Feed/Clean/Smooth are
  // FEEDFORWARD: the detector reads the INPUT level only (grPrev excluded
  // from detection) -- program-independent, the cleaner law.
  const bool feedforward = circuitMode_ == kCircuitFeed ||
                           circuitMode_ == kCircuitClean ||
                           circuitMode_ == kCircuitSmooth;
  float x = feedforward ? drive : drive * d.grPrev;

  // Sag (Loose): one-pole delay of the detector's internal reading.
  if (sagCoef_ > 0.0f) {
    d.sagPrev += sagCoef_ * (x - d.sagPrev);
    x = d.sagPrev;
  }

  // Side-chain EQ (detection path only -- the main path never sees it).
  const float eq = d.hp.process(d.lp.process(d.band.process(x)));

  // Auto-mode release stretch: the release coefficient DIVIDES by up to
  // kAutoRelStretch at full program depth -- deeper GR -> longer release
  // (a smooth 1/(1 + (stretch-1)*depth) law; the depth reads the PREVIOUS
  // sample's GR, one sample of lag, causal). The coefficient is ~1/time at
  // these values, so /6 stretches the release time ~6x at >= 12 dB GR.
  float relCoefEff = relCoef_;
  if (circuitMode_ == kCircuitAuto || circuitMode_ == kCircuitSmooth) {
    const float depth = juce::jmin(1.0f, lastGrDb_ / kAutoRelDepthDb);
    relCoefEff /= 1.0f + (kAutoRelStretch - 1.0f) * depth;
  }

  // Rectify + one-pole attack/release envelope. RMS mode smooths the
  // SQUARED signal (the same one-pole coefficient form, attack/release
  // semantics preserved) and reads sqrt -- the averaged envelope gives the
  // thicker, program-dependent (opto-like) behaviour.
  float mag;
  if (circuitMode_ == kCircuitRms) {
    const float m2 = eq * eq;
    const float coef = (m2 > d.envSq) ? atkCoef_ : relCoefEff;
    d.envSq += coef * (m2 - d.envSq);
    mag = std::sqrtf(d.envSq);
  } else {
    mag = std::fabsf(eq);
    const float coef = (mag > d.env) ? atkCoef_ : relCoefEff;
    d.env += coef * (mag - d.env);
  }

  // GR law over the ratio-tied threshold, read against the PER-SAMPLE-SMOOTHED
  // threshold (thrSmoothDb_, ramped in process()) so a fast knob turn is
  // zipper-free. Hard mode: knee width 0 -- GR = over * (1 - 1/R) above the
  // threshold (softKneeGrDb's k parameterised to zero; Classic keeps k=6
  // exactly). "All" never reaches here: process() skips detection entirely
  // in All mode.
  const float envDb = 20.0f * std::log10f(d.env + 1e-7f);
  const float overDb = envDb - thrSmoothDb_;
  float grDb;
  if (circuitMode_ == kCircuitHard) {
    const float a = 1.0f - 1.0f / ratio_;
    grDb = (overDb > 0.0f) ? overDb * a : 0.0f;
  } else {
    grDb = softKneeGrDb(overDb, ratio_);
  }

  // (b) PROGRAM-DEPENDENT SWELL -- the deeper the detector, the more extra
  // GR on the held body (up to +3 dB); brief peaks stay at the selected
  // ratio. Feed-forward ONLY: the feedback tap below carries the base GR
  // without the swell, because swelling inside the feedback loop raises the
  // loop gain to (1-1/R)*(1+3/12) > 1 at 8:1 and up, and the gain
  // reduction limit-cycles (audible pumping) instead of settling.
  const float swellDb = static_cast<float>(kMaxSwellDb) * std::min(1.0f, grDb / 12.0f);
  const float gr = std::pow(10.0f, -(grDb + swellDb) * 0.05f);
  d.grPrev = std::pow(10.0f, -grDb * 0.05f);  // feedback tap: base GR only
  lastGrDb_ = grDb;  // the Auto/Smooth release law reads this next sample
  // GR meter (StudioCompressor parity): the most recent sample's applied
  // reduction in dB (-60..0, 0 = idle). In Dual/Reversed the last detector
  // to run wins.
  grMeterDb_ = juce::jmax(-60.0f, -(grDb + swellDb));
  return gr;
}

void FetCompressor::process(juce::AudioBuffer<float>& buffer) {
  if (sampleRate_ <= 0.0)
    return;
  started_ = true;

  const int numSamples = buffer.getNumSamples();
  const int numChannels = buffer.getNumChannels();
  auto* chL = buffer.getWritePointer(0);
  auto* chR = (numChannels > 1) ? buffer.getWritePointer(1) : nullptr;

  for (int n = 0; n < numSamples; ++n) {
    // Applied-threshold smoothing: one pole toward the target (setParams),
    // advanced ONCE per sample here -- not in detect() -- so Dual mode
    // ramps at the same rate as the single-detector modes.
    thrSmoothDb_ += thrCoef_ * (thrDb_ - thrSmoothDb_);

    const float L = chL[n];
    const float R = chR ? chR[n] : L;

    // Pre-Sat circuit variation: the soft-clip saturator runs BEFORE the gain
    // cell -- detection AND gain see the saturated signal, and the output
    // stage is NOT re-saturated (the satMix stage below stays off in this
    // mode). Make-up per the existing non-All sat law (kSatMake) folded into
    // the SAME ~2 ms crossfade as the saturation itself: a bare switch would
    // stamp the shaper's 0.75/kClipC core-gain step on the output in ONE
    // sample, so the input path glides dry <-> saturated with the applied-
    // gain coefficient. Clean/Smooth bypass the output saturation stage
    // entirely (Sat is inert there); every other circuit keeps the shipped
    // output-stage law.
    const bool preSat = (circuitMode_ == kCircuitPreSat);
    const bool satStageOff =
        bypassMode_ || preSat || circuitMode_ == kCircuitClean ||
        circuitMode_ == kCircuitSmooth;
    preSatMix_ += gainSmoothCoef_ * ((preSat ? 1.0f : 0.0f) - preSatMix_);
    const float driveL =
        L + preSatMix_ * (softClip(L * satIn_) * kSatMake - L);
    const float driveR =
        R + preSatMix_ * (softClip(R * satIn_) * kSatMake - R);

    float grL = 1.0f, grR = 1.0f;
    if (allMode_) {
      // "All" is flat GR by construction: skip detection ENTIRELY (the CPU
      // early-out -- the SC EQ, envelope and GR law would all be wasted
      // work). Keep the feedback taps neutral so a mode switch re-enters
      // clean and idle the GR meter: the saturation stage below is the
      // entire output path (output == saturation-only).
      detA_.grPrev = detB_.grPrev = 1.0f;
      grMeterDb_ = 0.0f;
    } else {
      switch (detectIdx_) {
        case 0:  // Linked: the full L+R sum drives one detector (6 dB hotter
                 // than Mid -- the linked-detector level the FET class uses).
          grL = grR = detect(detA_, driveL + driveR);
          break;
        case 1:  // Dual: per-channel detectors.
          grL = detect(detA_, driveL);
          grR = detect(detB_, driveR);
          break;
        case 2:  // Reversed: the detectors cross-drive (L's GR from R, and back).
          grL = detect(detB_, driveR);
          grR = detect(detA_, driveL);
          break;
        case 3:  // Mid-Only: 0.5(L+R) (the k3 DFT constant 0.5).
          grL = grR = detect(detA_, kMidScale * (driveL + driveR));
          break;
        case 4:  // Side-Only: 0.8660254(L-R) (the k3 DFT constant sqrt(3)/2).
          grL = grR = detect(detA_, kSideScale * (driveL - driveR));
          break;
      }
    }

    // Detent-step suppression: the APPLIED gain one-poles toward the raw
    // detector gain (kGainSmoothSec ~2 ms -- faster than every release
    // coefficient, so real compression dynamics pass through; the pole only
    // absorbs the one-sample step a ratio/attack/release/mode detent change
    // would otherwise stamp on the output).
    grSmoothL_ += gainSmoothCoef_ * (grL - grSmoothL_);
    grSmoothR_ += gainSmoothCoef_ * (grR - grSmoothR_);

    float oL = driveL * grSmoothL_;
    float oR = driveR * grSmoothR_;
    // Sat: drive the non-compression stage through the BOUNDED shaper
    // (softClip: the 0.75/0.85 linear core into the tanh shoulder, ceiling
    // 1.0). All mode keeps the shaper bare (the distortion is the feature;
    // its ceiling is exactly 1.0); the other modes undo the core gain with
    // kSatMake, so noon is a transparent pass BELOW the knee with a bounded
    // soft top above it (ceiling kSatMake * 1.0).
    // The bypass boundary is a CROSSFADE, not a switch: satMix_ glides
    // 0 (dry path) <-> 1 (saturated path) with the same step-smoothing
    // coefficient as the applied gain, so a mode detent change cannot step
    // the output where the two paths differ (above the clip knee / off-noon
    // Sat -- below the knee at noon Sat the saturated path IS the exact
    // identity, so the crossfade is inaudible there by construction). Once
    // satMix_ converges to 0 the shaper is skipped entirely (bypass stays
    // cheap). The circuit axis rides the same glide: Pre-Sat moved the
    // shaper to the INPUT (its make-up glides with presatMake_ below),
    // Clean/Smooth bypass the output stage entirely (Sat is inert there).
    // The All-vs-non-All make-up difference (kSatMake, <= +1.08 dB,
    // only where the shaper engages) is deliberately NOT smoothed: it is
    // part of the All button's designed character and an order of magnitude
    // below the GR step the gain glide absorbs on the same detent change.
    satMix_ += gainSmoothCoef_ * ((satStageOff ? 0.0f : 1.0f) - satMix_);
    if (satStageOff && satMix_ < 1e-6f)
      satMix_ = 0.0f;  // snap the converged tail so the off paths skip the shaper
    if (preSat && preSatMix_ > 1.0f - 1e-6f)
      preSatMix_ = 1.0f;  // snap the converged Pre-Sat input path
    if (satMix_ > 0.0f) {
      const float makeUp = allMode_ ? 1.0f : kSatMake;
      oL += satMix_ * (softClip(oL * satIn_) * makeUp - oL);
      if (chR)
        oR += satMix_ * (softClip(oR * satIn_) * makeUp - oR);
    }
    // Tone: Body -> Mid -> Presence, post-compression.
    oL = shelfL_.hi.process(shelfL_.mid.process(shelfL_.lo.process(oL)));
    if (chR)
      oR = shelfR_.hi.process(shelfR_.mid.process(shelfR_.lo.process(oR)));

    chL[n] = oL;
    if (chR)
      chR[n] = oR;
  }
}
