#include "Timotheos.h"

#include <algorithm>

#include "juce_core/juce_core.h"

void Timotheos::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
  setParams(params_);
  reset();
}

void Timotheos::reset() { chans_.fill(ChannelState{}); }

void Timotheos::setLane(int lane) { lane_ = lane; }

void Timotheos::setCircuit(const Circuit& c) {
  circuit_ = c;
  setParams(params_);
}

// One-pole high-pass in DC-blocker form: y = a * (y_prev + x - x_prev).
// a = sr / (sr + 2 pi f).
float Timotheos::hpf1(float x, float a, float& prev, float& y) {
  const float out = a * (y + x - prev);
  prev = x;
  y = out;
  return out;
}

static float poleCoef(double hz, double sr) {
  return static_cast<float>(sr / (sr + 2.0 * juce::MathConstants<double>::pi * hz));
}

// One-pole LOW-pass coefficient for the y += a * (x - y) form, with the
// pole solved so the DIGITAL -3 dB point lands exactly at hz: the naive
// smoother coefficient a = 1 - exp(-2 pi f / sr) only tracks the analog
// corner for f << sr (at the ~15.6 kHz bright treble endpoint on a 48 kHz
// clock it realized only -1.8 dB, never reaching -3 dB), while solving
// |H|^2 = 1/2 for p = 1 - a at w = 2 pi f / sr gives p = (2 - cos w) -
// sin(w/2) sqrt(2(3 - cos w)) (minus root; the sin^2 half-angle form
// avoids cancellation at small w). Corners at or above Nyquist are flat
// across the band: fall back to the smoother coefficient (a -> 1).
// (poleCoef is the matching DC-blocker HIGH-pass coefficient; the two
// forms are NOT interchangeable -- feeding poleCoef to a low-pass inverts
// the corner.)
static float lpCoef(double hz, double sr) {
  const double w = 2.0 * juce::MathConstants<double>::pi * hz / sr;
  if (w >= juce::MathConstants<double>::pi)
    return static_cast<float>(1.0 - std::exp(-w));
  const double cosW = std::cos(w);
  const double pole =
      (2.0 - cosW) - std::sin(0.5 * w) * std::sqrt(2.0 * (3.0 - cosW));
  return static_cast<float>(1.0 - pole);
}

// Diode clipper with UNIT SMALL-SIGNAL SLOPE and per-polarity knee (Vt)
// mismatch: y = (vc/knee) * tanh(knee*t + kneeQ*g^2) with t = v/vc and
// g = t^2/(1+t^2) in [0,1). The slope at the origin is exactly 1 (y ~= v) --
// the real feedback stage is linear until the diode conducts -- saturating at
// the clamp asymptote vc/knee, whose height orders the switch positions
// (Soft lowest, Open highest). The even offset `kneeQ * g^2` shifts the
// positive polarity's knee later and the negative polarity's earlier -- the
// one-sided character of the real Hard position (a strongly one-sided
// single-diode circuit approximated by a mismatched pair) -- vanishing at the
// origin (no static DC) and leaving both clamp levels untouched; a clamp-LEVEL
// split instead would add the level/DC shift the real feedback clipper does
// not have. Sign consistency of the tanh argument (so the clamps can never
// invert) holds for any knee > (3*sqrt(3)/16) * kneeQ ~ 0.325*kneeQ (the max
// of g^2/|t|), which every position satisfies.
static float clipDiode(float v, float vc, float knee, float kneeQ) {
  const float t = v / vc;
  const float g = t * t / (1.0f + t * t);
  return (vc / knee) * std::tanh(knee * t + kneeQ * g * g);
}

// Op-amp output-rail saturation: DEAD LINEAR until railKneeW volts before the
// rail, a short parabolic knee (C1-continuous at both ends), then a HARD clamp
// at the rail -- a real output transistor saturating, not a tanh from the
// origin (which compressed signals far below the level where the real op-amp
// stays linear). The asymmetry carries the real circuit's direction: the
// POSITIVE rail is the lower one (the bias sits above mid-supply, so the
// positive side clips first). Conceptually the rails sit on BOTH op-amp
// stages; stage 2 doubles stage 1's swing, so this single normalized clamp
// after stage 2 dominates both.
static float railClip(float x, float railP, float railN, float kneeW) {
  const float L = x >= 0.0f ? railP : railN;
  const float ax = std::fabs(x);
  float y;
  if (ax <= L - kneeW) {
    y = ax;  // linear region -- exact, no coloration
  } else if (ax >= L + kneeW) {
    y = L;   // hard clamp at the rail
  } else {
    const float d = ax - (L - kneeW);  // parabolic soft knee
    y = ax - d * d / (4.0f * kneeW);
  }
  return x >= 0.0f ? y : -y;
}

void Timotheos::setParams(const Params& pIn) {
  Params p = pIn;
  p.drive = juce::jlimit(0.0, 1.0, p.drive);
  p.bass = juce::jlimit(0.0, 1.0, p.bass);
  p.tone = juce::jlimit(0.0, 1.0, p.tone);
  p.level = juce::jlimit(0.0, 1.0, p.level);
  p.clip = juce::jlimit(0.0,
                        static_cast<double>(kNumClipModes - 1),
                        static_cast<double>(std::lround(p.clip)));
  p.supply = juce::jlimit(0.0,
                          static_cast<double>(kNumSupplies - 1),
                          static_cast<double>(std::lround(p.supply)));
  params_ = p;

  const Circuit& c = circuit_;
  const double sr = sampleRate_;

  // --- Coupled Drive/Bass gain network. Drive grows the drive leg; Bass
  // loads the SAME divider, so Bass lowers the stage's plateau gain as well
  // as deepening its LF cut (the coupling -- one network, not two EQs). The
  // drive term vanishes at drive = 0, leaving unity (transparent) gain.
  const double zf = c.driveSpan * std::pow(p.drive, c.driveExp);
  const double zg = 1.0 + c.bassLoad * std::pow(p.bass, c.bassExp);
  gMid_ = static_cast<float>(1.0 + zf / zg);
  // LF corner rises with Bass and the shunt depth grows with it: more Bass
  // diverts more low/mid energy to ground ahead of the gain stage. The depth
  // is bounded below 1, so the LF gain factor stays in (0, 1] -- the real
  // passive network asymptotes toward unity gain and never phase-inverts.
  const double fBass =
      c.bassCornerLo * std::pow(c.bassCornerHi / c.bassCornerLo, p.bass);
  aBass_ = lpCoef(fBass, sr);
  bassCut_ =
      static_cast<float>(c.bassCutDepth * std::pow(p.bass, c.bassExp));

  // --- Three-position diode clipper, clamp heights (vc/knee) in the real
  // switch's ORDER: Soft = LOWEST clamp with the gentlest knee (its diode
  // pair conducts earliest); Open = HIGHEST clamp with the HARDEST knee
  // (cleanest at low level, most distorted as the level rises); Hard = clamp
  // near Soft with the large per-polarity knee mismatch (one-sided even-
  // harmonic folding). The unit-slope clip law makes gMid_ the exact plateau
  // gain; the mode constants are selected here (message thread).
  double vc, knee, kneeQ;
  switch (static_cast<int>(p.clip)) {
    case 0:  // Hard (one-sided knee mismatch)
      vc = c.hardVc;
      knee = c.hardKnee;
      kneeQ = c.hardAsym;
      break;
    case 2:  // Soft (near-symmetric pair, earliest conduction)
      vc = c.softVc;
      knee = c.softKnee;
      kneeQ = c.softAsym;
      break;
    default:  // Open (highest threshold, hardest knee)
      vc = c.openVc;
      knee = c.openKnee;
      kneeQ = c.openAsym;
      break;
  }
  vc_ = static_cast<float>(vc);
  knee_ = static_cast<float>(knee);
  kneeQ_ = static_cast<float>(kneeQ);

  // --- Output-stage rails: ratiometric with the Supply select -- the window
  // scales with the rail voltage while the asym RATIO stays fixed (the bias
  // moves with the rail), POSITIVE side lower so it clips first. At
  // supply = 0 (9 V) the factor is exactly 1, so the default reproduces the
  // fixed-rail numbers.
  const double rail = c.railSat * (1.0 + c.supplyRailSlope * 3.0 * p.supply);
  railP_ = static_cast<float>(rail * (1.0 - c.railAsym));
  railN_ = static_cast<float>(rail * (1.0 + c.railAsym));
  railW_ = static_cast<float>(c.railKneeW);

  // --- Passive treble cut: one-pole low-pass whose corner is composed from
  // the rheostat POT LAW (wiper jumpered to the far end, so the series R
  // follows RpotMax*x/(x+1)): most of the cut loads into the first third of
  // rotation, unlike a geometric corner interpolation. The ~15.6 kHz /
  // ~647 Hz endpoints are held; the law's coefficient is solved from them.
  const double kPot = 2.0 * (c.toneCornerHi / c.toneCornerLo - 1.0);
  const double fTone =
      c.toneCornerHi / (1.0 + kPot * p.tone / (p.tone + 1.0));
  aTone_ = lpCoef(fTone, sr);

  // --- Drive-keyed HF pole in the gain stage: an own RC pair whose corner
  // slides from bright (drive = 0) down to dull (drive = 1), so the top
  // smooths as the drive is cranked instead of going fizzy.
  const double dPoleSpan = c.drivePoleHiHz / c.drivePoleLoHz - 1.0;
  const double fDrv =
      c.drivePoleHiHz / (1.0 + dPoleSpan * std::pow(p.drive, c.driveExp));
  aDrv_ = lpCoef(fDrv, sr);

  // --- Second stage: fixed gain with an HF CUT shelf (gain falls from g2 to
  // unity above the corner), coefficients.
  g2_ = static_cast<float>(c.stage2Gain);
  boost_ = static_cast<float>(c.stage2HfBoost);
  aS2_ = lpCoef(c.stage2HfHz, sr);

  // --- Level: audio-taper position law (unity around 1 o'clock after the
  // trim) x the output makeup.
  levelGain_ = static_cast<float>(
      c.levelTrim * std::pow(10.0, 2.0 * p.level - 2.0));

  // --- Remaining one-pole coefficients (message thread; process() only
  // multiplies).
  aIn_ = poleCoef(c.inputHpfHz, sr);
  aDc_ = poleCoef(c.dcBlockHz, sr);
}

void Timotheos::process(juce::AudioBuffer<float>& buffer) {
  const int numChannels = juce::jmin(buffer.getNumChannels(), kMaxChannels);
  const int numSamples = buffer.getNumSamples();
  if (numChannels <= 0 || numSamples <= 0)
    return;

  const float gMid = gMid_;
  const float bassCut = bassCut_;
  const float vc = vc_, knee = knee_, kneeQ = kneeQ_;
  const float railP = railP_, railN = railN_, railW = railW_;
  const float boost = boost_, g2 = g2_, level = levelGain_;
  const float aIn = aIn_, aDc = aDc_, aBass = aBass_, aTone = aTone_,
              aS2 = aS2_, aDrv = aDrv_;

  for (int ch = 0; ch < numChannels; ++ch) {
    float* data = buffer.getWritePointer(ch);
    ChannelState& st = chans_[static_cast<std::size_t>(ch % kMaxChannels)];

    for (int i = 0; i < numSamples; ++i) {
      // Input coupling HPF (removes DC + sub-audio before the gain stage).
      float x = hpf1(data[i], aIn, st.inPrev, st.inY);

      // --- Coupled gain stage with feed-forward bass cut: the LF content
      // (bassY) is shunted by an amount that grows with Bass, and the
      // remainder sees the plateau gain. More Bass raises the corner, deepens
      // the shunt AND loads the divider (gMid falls), so the same Drive
      // setting interacts with Bass -- one network, not two EQs. The shunt
      // depth is bounded below 1, so the LF gain factor (1 - bassCut) stays
      // in (0, 1]: the cut asymptotes toward unity like the real passive
      // network and can never phase-invert, and "up" is still provably always
      // more cut.
      st.bassY += aBass * (x - st.bassY);
      const float xsh = x - bassCut * st.bassY;

      // --- Diode clipper in the feedback stage's pragmatic form: the real
      // output is Vin + Vf(clamped) -- the clip envelope rides on the input
      // and the input-referred clip threshold scales with the gain setting.
      // The static shaper keeps that character via a linear Vin feedthrough
      // term plus a clamp on the GAIN portion (gMid - 1) * xsh: the clip-onset
      // at the stage input is vc / (knee * (gMid - 1)), which falls as Drive
      // rises and rises as Bass loads the divider. Below the knee the clipper
      // has unit slope, so the stage's plateau gain is exactly gMid. Per-
      // polarity knee mismatch folds even harmonics (Hard's one-sided
      // signature).
      float v =
          xsh + clipDiode((gMid - 1.0f) * xsh, vc, knee, kneeQ);

      // --- Drive-keyed HF pole: the corner slides down with Drive, dulling
      // the top as the drive is cranked.
      st.drY += aDrv * (v - st.drY);
      v = st.drY;

      // Post-clipper DC block.
      v = hpf1(v, aDc, st.dcPrev, st.dcY);

      // --- Passive treble cut: pure one-pole low-pass (its own insertion
      // character, including the gentle top rolloff at tone = 0).
      st.toneY += aTone * (v - st.toneY);
      v = st.toneY;

      // --- Second stage: fixed gain with an HF CUT shelf (gain g2 at DC,
      // unity above the corner), then the asymmetric output rails (dead-
      // linear + parabolic knee + hard clamp, positive side first).
      st.s2Y += aS2 * (v - st.s2Y);
      v = g2 * (v - boost * (v - st.s2Y));
      v = railClip(v, railP, railN, railW);

      // --- Level (audio-taper position law x trim).
      data[i] = v * level;
    }
  }
}