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
  // sample. Ratio/attack/release are detent-quantised (no smoothing).
  thrCoef_ = static_cast<float>(1.0 - std::exp(-invSr / kThrSmoothSec));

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
  // (a) FEEDBACK DETECTION -- the detector reads the already-compressed
  // signal (the previous sample's applied GR; one-sample delay, causal).
  float x = drive * d.grPrev;

  // Sag (Loose): one-pole delay of the detector's internal reading.
  if (sagCoef_ > 0.0f) {
    d.sagPrev += sagCoef_ * (x - d.sagPrev);
    x = d.sagPrev;
  }

  // Side-chain EQ (detection path only -- the main path never sees it).
  const float eq = d.hp.process(d.lp.process(d.band.process(x)));

  // Rectify + one-pole attack/release envelope.
  const float mag = std::fabsf(eq);
  const float coef = (mag > d.env) ? atkCoef_ : relCoef_;
  d.env += coef * (mag - d.env);

  // GR law: the 6 dB quadratic soft knee (softKneeGrDb -- C1, zero GR at
  // the threshold, the FULL (1 - 1/R) slope above the knee) over the
  // ratio-tied threshold, read against the PER-SAMPLE-SMOOTHED threshold
  // (thrSmoothDb_, ramped in process()) so a fast knob turn is zipper-free.
  // "All" never reaches here: process() skips detection entirely in All mode.
  const float envDb = 20.0f * std::log10f(d.env + 1e-7f);
  const float grDb = softKneeGrDb(envDb - thrSmoothDb_, ratio_);

  // (b) PROGRAM-DEPENDENT SWELL -- the deeper the detector, the more extra
  // GR on the held body (up to +3 dB); brief peaks stay at the selected
  // ratio. Feed-forward ONLY: the feedback tap below carries the base GR
  // without the swell, because swelling inside the feedback loop raises the
  // loop gain to (1-1/R)*(1+3/12) > 1 at 8:1 and up, and the gain
  // reduction limit-cycles (audible pumping) instead of settling.
  const float swellDb = static_cast<float>(kMaxSwellDb) * std::min(1.0f, grDb / 12.0f);
  const float gr = std::pow(10.0f, -(grDb + swellDb) * 0.05f);
  d.grPrev = std::pow(10.0f, -grDb * 0.05f);  // feedback tap: base GR only
  // GR meter (StudioCompressor parity): the most recent sample's applied
  // reduction in dB (-60..0, 0 = idle). In Dual/Reversed the last detector
  // to run wins.
  grMeterDb_ = juce::jmax(-60.0f, -(grDb + swellDb));
  return gr;
}

void FetCompressor::process(juce::AudioBuffer<float>& buffer) {
  if (sampleRate_ <= 0.0)
    return;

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
          grL = grR = detect(detA_, L + R);
          break;
        case 1:  // Dual: per-channel detectors.
          grL = detect(detA_, L);
          grR = detect(detB_, R);
          break;
        case 2:  // Reversed: the detectors cross-drive (L's GR from R, and back).
          grL = detect(detB_, R);
          grR = detect(detA_, L);
          break;
        case 3:  // Mid-Only: 0.5(L+R) (the k3 DFT constant 0.5).
          grL = grR = detect(detA_, kMidScale * (L + R));
          break;
        case 4:  // Side-Only: 0.8660254(L-R) (the k3 DFT constant sqrt(3)/2).
          grL = grR = detect(detA_, kSideScale * (L - R));
          break;
      }
    }

    float oL = L * grL;
    float oR = R * grR;
    // Sat: drive the non-compression stage through the BOUNDED shaper
    // (softClip: the 0.75/0.85 linear core into the tanh shoulder, ceiling
    // 1.0). All mode keeps the shaper bare (the distortion is the feature;
    // its ceiling is exactly 1.0); the other modes undo the core gain with
    // kSatMake, so noon is a transparent pass BELOW the knee with a bounded
    // soft top above it (ceiling kSatMake * 1.0).
    if (bypassMode_) {
      // 1:1: the compression circuit is off (no GR, no drive, no Sat). The
      // signal passes through the tone EQ only.
    } else if (allMode_) {
      oL = softClip(oL * satIn_);
      oR = softClip(oR * satIn_);
    } else {
      oL = softClip(oL * satIn_) * kSatMake;
      oR = softClip(oR * satIn_) * kSatMake;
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
