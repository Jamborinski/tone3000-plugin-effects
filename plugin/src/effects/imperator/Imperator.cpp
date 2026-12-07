#include "Imperator.h"

#include <algorithm>

#include "juce_core/juce_core.h"

void Imperator::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
  setParams(params_);
  reset();
}

void Imperator::reset() {
  chans_.fill(ChannelState{});
  // Snap the de-zipper ramps on (re)prepare -- no startup glide from a stale
  // gain (same discipline as the source volume stage).
  for (auto& st : chans_) st.volSm = volTarget_;
}

void Imperator::setLane(int lane) { lane_ = lane; }

void Imperator::setCircuit(const Circuit& c) {
  circuit_ = c;
  setParams(params_);
}

// One-pole high-pass in DC-blocker form: y = a * (y_prev + x - x_prev).
// a = 1 / (1 + 1/(2 pi f rc)) with rc = 1/(2 pi f) -> a = sr / (sr + 2 pi f).
float Imperator::hpf1(float x, float a, float& prev, float& y) {
  const float out = a * (y + x - prev);
  prev = x;
  y = out;
  return out;
}

// Two-piece op-amp rail saturation: below the knee the signal passes UNCHANGED
// (the real op-amp is clean until it approaches its ceiling), then a tanh knee
// approaches the ceiling asymptotically. The positive and negative
// ceilings/knees differ by the (mode-gated) swing asymmetry; knee < ceiling on
// both sides so the tanh span is positive.
float Imperator::railSaturate(float v, float railP, float kneeP, float railN, float kneeN) {
  if (v >= 0.0f) {
    if (v <= kneeP) return v;
    const float span = railP - kneeP;
    return kneeP + span * std::tanh((v - kneeP) / span);
  }
  if (v >= -kneeN) return v;
  const float span = railN - kneeN;
  return -kneeN - span * std::tanh((-v - kneeN) / span);
}

static float poleCoef(double hz, double sr) {
  return static_cast<float>(sr / (sr + 2.0 * juce::MathConstants<double>::pi * hz));
}

// Low-pass increment for y += a * (x - y), with the pole solved so the
// DIGITAL -3 dB point lands exactly at hz. The naive smoother coefficient
// a = 1 - exp(-2 pi f / sr) only tracks the analog corner for f << sr: its
// realized -3 dB point sits above the nominal f, and above ~sr/3.2 it never
// reaches -3 dB at all (the response floors above 0.707 before Nyquist).
// Solving |H|^2 = 1/2 for the pole p = 1 - a at w = 2 pi f / sr gives
// p^2 + p (2 cos w - 4) + 1 = 0 -> p = (2 - cos w) - sin(w/2) sqrt(2(3 -
// cos w)) (the minus root; the sin^2 half-angle form avoids cancellation
// at small w). Corners at or above Nyquist are flat across the band: fall
// back to the smoother coefficient (a -> 1).
static float lpCoef(double hz, double sr) {
  const double w = 2.0 * juce::MathConstants<double>::pi * hz / sr;
  if (w >= juce::MathConstants<double>::pi)
    return static_cast<float>(1.0 - std::exp(-w));
  const double cosW = std::cos(w);
  const double pole =
      (2.0 - cosW) - std::sin(0.5 * w) * std::sqrt(2.0 * (3.0 - cosW));
  return static_cast<float>(1.0 - pole);
}

void Imperator::setParams(const Params& pIn) {
  Params p = pIn;
  p.drive = juce::jlimit(0.0, 1.0, p.drive);
  p.tone = juce::jlimit(0.0, 1.0, p.tone);
  p.presence = juce::jlimit(0.0, 1.0, p.presence);
  p.volume = juce::jlimit(0.0, 1.0, p.volume);
  p.clipMode = juce::jlimit(0.0,
                            static_cast<double>(kNumClipModes - 1),
                            static_cast<double>(std::lround(p.clipMode)));
  p.supply = juce::jlimit(0.0,
                          static_cast<double>(kNumSupplies - 1),
                          static_cast<double>(std::lround(p.supply)));
  params_ = p;

  const Circuit& c = circuit_;
  const double sr = sampleRate_;
  const int mode = static_cast<int>(p.clipMode);

  // --- Stage 1: frequency-dependent non-inverting gain with feedback drive.
  // The real stage's gain is Av(s) = 1 + Z_upper(s)/Z_lower(s): DC gain is 1
  // and the excess gain (Av - 1) only appears above the feedback-ladder
  // corner, while the Z_upper HF pole walks down as drive rises (the drive
  // resistance grows, so the shunt cap's corner falls toward the top octave).
  // Model: LINEAR drive law for the HF excess gain (the drive pot is linear
  // in resistance -> gain roughly linear in the knob, no exponent), split as
  //   y = x + excess * LP(HPF(x))
  // where HPF is the ladder high-pass and LP the drive-keyed HF pole. The
  // drive-keyed makeup gain is a separate multiplier applied AFTER the
  // stage-1 rails (the real makeup divider hangs off the op-amp output pin).
  const double g1Hf = 1.0 + c.stage1GainK * p.drive;  // linear-in-gain drive law
  s1Excess_ = static_cast<float>(g1Hf - 1.0);
  const double mkFrac =
      juce::jlimit(0.0, 1.0, (p.drive - c.makeupOnset) / (1.0 - c.makeupOnset));
  makeupGain_ = static_cast<float>(
      1.0 + (c.makeupMax - 1.0) * std::pow(mkFrac, c.makeupExp));
  // HF pole corner: fc = 1/(2 pi R_leg C) walks with drive; interpolate
  // geometrically from max (drive 0) down to min (drive 1).
  const double hfPoleHz =
      c.stage1HfPoleMaxHz *
      std::pow(c.stage1HfPoleMinHz / c.stage1HfPoleMaxHz, p.drive);

  // --- Rail saturation: two-piece identity+knee map, scaled by the supply
  // select (9/12/18 V -> ceiling grows supplyRailSlope per volt above 9 V).
  // The swing asymmetry is a FIXED ceiling offset and is scaled to ZERO in
  // hard-clip mode: the shunt clipper loads the output stage there and both
  // ceilings collapse toward symmetry (loaded-output-stage model). The
  // identity-region knees sit railKneeMargin (fraction of the base rail)
  // below each ceiling. Rails run in EVERY mode at both op-amp outputs.
  const double rail = c.railSat * (1.0 + c.supplyRailSlope * 3.0 * p.supply);
  const double asym = (mode == 2) ? 0.0 : c.railAsym;
  const float marginR = static_cast<float>(c.railKneeMargin * rail);
  railP_ = static_cast<float>(rail * (1.0 + asym));
  railN_ = static_cast<float>(rail * (1.0 - asym));
  railKneeP_ = railP_ - marginR;
  railKneeN_ = railN_ - marginR;

  // --- Stage-2 clipper select.
  clipMode_ = mode;
  softVc_ = static_cast<float>(c.softClipVc);
  softKneeW_ = static_cast<float>(c.softClipKneeW);
  softResid_ = static_cast<float>(c.softClipResid);
  hardVc_ = static_cast<float>(c.hardClipVc);
  hardKnee_ = static_cast<float>(c.hardClipKnee);

  // --- Passive tone / presence / volume.
  // Recover the volume KNOB POSITION from the stored audio-taper gain
  // (g = 10^(1.8 (pos - 1))) so the pot-loading term keys on position, not
  // gain. Tone: the corner walks with the knob (dark end = toneLpfHz, bright
  // end = toneLpfHz * span) and the cut deepens with knob position; at low
  // positions the pot BODY (~100 k) loads the tone node harder, adding cut
  // depth -- reproduced as an extra depth term keyed on knob position.
  const double volPos =
      juce::jlimit(0.0, 1.0, 1.0 + std::log10(std::max(p.volume, 1e-4)) / 1.8);
  const double volLoad = 1.0 - volPos;  // 1 at CCW, 0 at max
  const double toneCornerHz = c.toneLpfHz * std::pow(c.toneCornerSpan, p.tone);
  cutAmt_ = static_cast<float>(juce::jlimit(0.0, 0.97,
      (1.0 - p.tone) * c.toneCutMax + volLoad * (1.0 - p.tone) * c.toneVolLoadDepth));
  // Presence: hi-cut RELEASE. At CCW the cut cap shunts the output directly
  // (the stock dark voicing); turning it up series-isolates the cap, leaving
  // only a residual cut. The knob removes cut; it never boosts above the
  // direct path.
  const double presCut =
      c.presenceCutMax + (c.presenceCutMin - c.presenceCutMax) * p.presence;
  presCutAmt_ = static_cast<float>(presCut);
  volTarget_ = static_cast<float>(p.volume * c.outputTrim);

  // --- One-pole coefficients (message thread; process() only multiplies).
  aIn_ = poleCoef(c.inputHpfHz, sr);
  aDc_ = poleCoef(c.dcBlockHz, sr);
  aHp2_ = poleCoef(c.stage2HpfHz, sr);
  aDc2_ = poleCoef(c.dcBlockHz, sr);
  aOutHp_ = poleCoef(c.outputHpfHz, sr);
  aS1Lad_ = poleCoef(c.stage1LadderHz, sr);
  aS1Hf_ = lpCoef(hfPoleHz, sr);
  aTone_ = lpCoef(toneCornerHz, sr);
  aPres_ = lpCoef(c.presenceLpfHz, sr);
  // 5 ms de-zipper ramp on the volume gain (steady-state taper unchanged).
  aVol_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.005 * sr)));
}

void Imperator::process(juce::AudioBuffer<float>& buffer) {
  const int numChannels = juce::jmin(buffer.getNumChannels(), kMaxChannels);
  const int numSamples = buffer.getNumSamples();
  if (numChannels <= 0 || numSamples <= 0)
    return;

  const float excess = s1Excess_;
  const float makeup = makeupGain_;
  const float railP = railP_, railN = railN_;
  const float kneeP = railKneeP_, kneeN = railKneeN_;
  const int mode = clipMode_;
  const float sVc = softVc_, sKneeW = softKneeW_, sRes = softResid_;
  const float hVc = hardVc_, hKnee = hardKnee_;
  const float cut = cutAmt_, presCut = presCutAmt_;
  const float volTgt = volTarget_;
  const float aIn = aIn_, aDc = aDc_, aHp2 = aHp2_, aDc2 = aDc2_,
              aOutHp = aOutHp_, aS1Lad = aS1Lad_, aS1Hf = aS1Hf_,
              aTone = aTone_, aPres = aPres_, aVol = aVol_;
  const float s2Gain = -static_cast<float>(circuit_.stage2Gain);
  const float oneMinusSRes = 1.0f - sRes;
  const float softTanhAmp = oneMinusSRes * sVc;  // tanh-term amplitude

  for (int ch = 0; ch < numChannels; ++ch) {
    float* data = buffer.getWritePointer(ch);
    ChannelState& st = chans_[static_cast<std::size_t>(ch % kMaxChannels)];

    for (int i = 0; i < numSamples; ++i) {
      // Input coupling HPF (removes DC + sub-audio before the gain stage).
      float x = hpf1(data[i], aIn, st.inPrev, st.inY);

      // --- Stage 1: frequency-dependent non-inverting gain into the rails.
      // The unity path passes the signal unchanged; the excess gain rides the
      // feedback-ladder HPF then the drive-keyed HF pole (both keyed on the
      // message thread). Two-piece rails clip IC_A's raw output pin (identity
      // below the knee, tanh to the ceiling); the drive-keyed makeup divider
      // then scales what the pin already produced -- the physical order.
      const float lad = hpf1(x, aS1Lad, st.s1HpPrev, st.s1HpY);
      st.s1HfY += aS1Hf * (lad - st.s1HfY);
      float v = railSaturate(x + excess * st.s1HfY, railP, kneeP, railN, kneeN);
      v *= makeup;

      // Inter-stage DC block.
      v = hpf1(v, aDc, st.dcPrev, st.dcY);

      // --- Stage 2: inverting high-gain stage with the feedback clipper.
      // The input HPF mirrors the coupling cap; the clipper limits the
      // feedback swing. Signal order matches the source: clip (mode 1) or
      // pass (modes 0/2) -> pin-7 rails in EVERY mode -> DC block -> shunt
      // clip (mode 2 only, after the rails and DC block).
      v = hpf1(v, aHp2, st.hp2Prev, st.hp2Y);
      v *= s2Gain;
      if (mode == 1) {
        // Soft feedback clipper: identity-slope-at-origin tanh knee PLUS a
        // residual growth slope above it -- the real diode network never fully
        // flattens (past the clamp the output keeps rising with the input at
        // the feedback-divider ratio ~0.68), so hot notes push through instead
        // of dying at a pure asymptote. Map: f(u) = sRes*u + (1-sRes)*sVc*
        // tanh(u/sVc) -- slope 1 at the origin, slope sRes at large u.
        // A C-inf gate (1 - exp(-(u/w)^2)) holds the map at IDENTITY below
        // the knee level so quiet signals are not pre-compressed.
        const float u = std::fabs(v);
        const float t = u / sVc;
        const float compressed = softTanhAmp * std::tanh(t) + u * sRes;
        const float deficit = u - compressed;  // >= 0
        const float q = u / sKneeW;
        const float gate = 1.0f - std::exp(-(q * q));
        const float mag = u - deficit * gate;
        v = v >= 0.0f ? mag : -mag;
      }
      // Pin-7 rails (op-amp output ceiling), every mode; in hard-clip mode
      // the asymmetry is already gated off in setParams.
      v = railSaturate(v, railP, kneeP, railN, kneeN);

      // Post-rail DC block (removes any rectified step from asymmetric clip).
      v = hpf1(v, aDc2, st.dc2Prev, st.dc2Y);

      if (mode == 2) {
        // Hard shunt clipper AFTER the rails + DC block (the 1S1588 pair sits
        // at the tone-stack node downstream of the op-amp): sharp tanh knee
        // approaching a shunt clamp; C-inf smooth for the chain oversampler.
        v = hVc * std::tanh(hKnee * (v / hVc));
      }

      // --- Passive tone: knob-position-dependent treble-cut blend around a
      // low-pass whose corner walks with the knob.
      st.toneY += aTone * (v - st.toneY);
      v = v * (1.0f - cut) + st.toneY * cut;

      // --- Presence: hi-cut RELEASE -- blend toward the low-passed path by
      // the cut amount (default CCW = deepest cut; the knob isolates it).
      st.presY += aPres * (v - st.presY);
      v = v * (1.0f - presCut) + st.presY * presCut;

      // --- Volume: audio-taper stored gain x trim, de-zipper smoothed
      // (per-channel state), then the ~0.16 Hz output bleed HPF.
      st.volSm += aVol * (volTgt - st.volSm);
      v *= st.volSm;
      data[i] = hpf1(v, aOutHp, st.outHpPrev, st.outHpY);
    }
  }
}