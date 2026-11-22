#include "Overdrive.h"

#include <algorithm>
#include <cmath>

// ---------------------------------------------------------------------------
// Overdrive — the 12-pedal drive multimeter's shared sub-engine pipeline.
// All primitives are causal (1-pole, biquad, hard clip, delta IIR) -> ZERO
// added latency.
// ---------------------------------------------------------------------------

float Overdrive::drivePoly(float x) {
  // The "drive" S-curve (the master gain-vs-knob law), Horner form, clamped to
  // [0, 1]:  p(x) = 8.08e-5 + x·(0.0294 + x·(0.2789 + x·(−0.1057
  //                + x·(−0.1237 + x·0.9217))))
  x = juce::jlimit(0.0f, 1.0f, x);
  float p = 0.00008084625f + x * (0.02939130f + x * (0.27890638f
      + x * (-0.10574111f + x * (-0.12371781f + x * 0.92173171f))));
  if (p > 1.0f) p = 1.0f;
  if (p < 1e-4f) p = 0.0f;
  return p;
}

float Overdrive::mirrorPoly(float x) {
  // The "mirror" complement: q(x) = 1 − p(1−x) (a rising curve, low→high).
  x = juce::jlimit(0.0f, 1.0f, x);
  return 1.0f - drivePoly(1.0f - x);
}

const char* Overdrive::modeName(int index) {
  static const char* names[kNumModes] = {
      "808-Scream", "9-Scream", "B-Drive", "O-Drive", "S-Drive",
      "One-Distortion", "BAT-Distortion", "XXL-Distortion", "M-Distortion",
      "F-Fuzz", "M-Fuzz", "T-Boost"};
  return names[juce::jlimit(0, kNumModes - 1, index)];
}

const Overdrive::PedalDef& Overdrive::pedal(int mode) {
  // Per-pedal coefficient sets (the character of each pedal). The shared
  // pipeline (clip -> drive -> tone -> outGain -> postTone -> post) is the
  // same for every pedal; only these seeds differ.
  static const PedalDef kPedals[kNumModes] = {
      // name           clipT pre  dmax  softK hiHz    loHz    Q    res 3bd fz
      //                b1   b2   outG  postHz    postG   boost
      // Character spread (low->high drive): B-Drive (clean) .. 808/9/S/O (light-mid)
      // .. M-Dist (mid-high) .. BAT/One-Dist (high) .. XXL (very high) .. F/M-Fuzz
      // (deep fuzz). softK is the saturation depth, clipT the hard ceiling,
      // driveMax the input push -- together they make the pedals genuinely
      // distinct (the user's "some should sound a LOT more overdriven").
      // The preGain is calibrated FOR the +12 dBu internal feed (kInternalInputDb):
      // it's halved vs a line-unity feed so the net drive breaks up more than a
      // clean pedal without flattening the per-pedal character.
      {"808-Scream",     4.5f, 0.75f, 6.0f, 1.0f, 16000.f,  900.f, 0.f, false, false, false,
       0.f, 0.f, 0.45f, 8000.f, 0.9999f, 0.f},
      {"9-Scream",       4.5f, 0.80f, 7.0f, 1.2f, 18000.f, 1150.f, 0.f, false, false, false,
       0.f, 0.f, 0.48f, 8500.f, 0.9999f, 0.f},
      {"B-Drive",        4.5f, 0.65f, 4.0f, 0.7f, 20000.f, 1200.f, 0.f, false, false, false,
       0.f, 0.f, 0.52f, 9000.f, 0.9999f, 0.f},
      {"O-Drive",        4.0f, 0.85f, 8.0f, 1.5f, 15000.f,  800.f, 0.f, false, false, false,
       0.f, 0.f, 0.45f, 7000.f, 0.9999f, 0.f},
      {"S-Drive",        4.3f, 0.80f, 7.0f, 1.2f, 16000.f,  900.f, 0.f, false, false, false,
       0.f, 0.f, 0.45f, 8000.f, 0.9999f, 0.f},
      {"One-Distortion", 2.8f, 0.90f, 14.0f, 2.8f, 15000.f,  800.f, 0.f, false, false, false,
       0.f, 0.f, 0.55f, 7500.f, 0.9999f, 0.f},
      {"BAT-Distortion", 2.9f, 0.90f, 13.0f, 2.6f, 12000.f,  600.f, 2.5f, true, false, false,
       0.f, 0.f, 0.55f, 6000.f, 0.9999f, 0.f},
      {"XXL-Distortion", 2.3f, 0.95f, 18.0f, 3.6f, 14000.f,  700.f, 0.f, false, false, false,
       0.f, 0.f, 0.60f, 7000.f, 0.9999f, 0.f},
      {"M-Distortion",   3.2f, 0.85f, 11.0f, 2.2f, 18000.f,  800.f, 0.f, false, true, false,
       0.f, 0.f, 0.50f, 8000.f, 0.9999f, 0.f},
      {"F-Fuzz",         1.8f, 1.10f, 20.0f, 5.5f, 12000.f,  500.f, 0.f, false, false, true,
       0.f, 0.f, 0.65f, 6500.f, 0.9999f, 0.f},
      {"M-Fuzz",         2.0f, 1.05f, 18.0f, 4.8f, 11000.f,  380.f, 0.f, false, false, true,
       0.f, 0.f, 0.62f, 6000.f, 0.9999f, 0.f},
      {"T-Boost",        4.5f, 1.0f,  1.0f, 0.0f, 16000.f, 16000.f, 0.f, false, false, false,
       0.f, 0.f, 1.0f, 16000.f, 0.9999f, 4.0f},
  };
  return kPedals[juce::jlimit(0, kNumModes - 1, mode)];
}

// ---------------------------------------------------------------------------
// prepare / reset
// ---------------------------------------------------------------------------

void Overdrive::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
  toneLp_.assign(kMaxChannels, 0.0f);
  toneBiq_.assign(4 * kMaxChannels, 0.0f);
  hp_.assign(kMaxChannels, 0.0f);
  postLp_.assign(kMaxChannels, 0.0f);
  postDelta_.assign(kMaxChannels, 0.0f);
  setParams(params_);
}

void Overdrive::reset() {
  std::fill(toneLp_.begin(), toneLp_.end(), 0.0f);
  std::fill(toneBiq_.begin(), toneBiq_.end(), 0.0f);
  std::fill(hp_.begin(), hp_.end(), 0.0f);
  std::fill(postLp_.begin(), postLp_.end(), 0.0f);
  std::fill(postDelta_.begin(), postDelta_.end(), 0.0f);
}

// ---------------------------------------------------------------------------
// setParams — the knob -> coefficient chain
// ---------------------------------------------------------------------------

void Overdrive::setParams(const Params& p) {
  params_ = p;
  params_.drive = juce::jlimit(0.0, 1.0, p.drive);
  params_.tone = juce::jlimit(0.0, 1.0, p.tone);
  params_.level = juce::jlimit(0.0, 1.0, p.level);
  params_.mode = juce::jlimit(0, kNumModes - 1, p.mode);
  def_ = &pedal(params_.mode);

  const float d = static_cast<float>(params_.drive);
  const float t = static_cast<float>(params_.tone);

  // The overdrive push: driveGain = 1 + drivePoly(drive)·(driveMax − 1). At
  // drive=0 the gain is 1.0 (clean, no drive); at drive=1 it is driveMax
  // (heavy, deep into the master clip).
  driveGain_ = 1.0f + drivePoly(d) * (def_->driveMax - 1.0f);
  // The fixed +12 dBu internal feed: the user's interface is set to +12 dBu, so
  // the pedal is driven at that line level internally (the In knob stays unity).
  inputTrimGain_ = std::pow(10.0f, static_cast<float>(kInternalInputDb) / 20.0f);
  // Per-pedal soft-clip saturation (the tanh K) + its 1/tanh(K) normalization.
  softClipK_ = def_->softK;
  softClipInv_ =
      (softClipK_ > 1e-3f) ? 1.0f / static_cast<float>(std::tanh(softClipK_)) : 1.0f;
  // Level knob: 0..1 -> 0..2 gain (default 0.5 = 1.0 unity).
  levelGain_ = 2.0f * static_cast<float>(params_.level);

  if (sampleRate_ > 0.0) {
    const float sr = static_cast<float>(sampleRate_);
    const float pi = static_cast<float>(M_PI);
    // Tone 1-pole LP: cutoff slides toneHi (bright) -> toneLo (dark).
    const float fc = def_->toneHiHz * std::pow(def_->toneLoHz / def_->toneHiHz, t);
    toneAlpha_ = 1.0f - std::exp(-2.0f * pi * fc / sr);
    // Post tone LP: a light per-pedal post colour.
    postAlpha_ = 1.0f - std::exp(-2.0f * pi * def_->postToneHz / sr);
    // 3-band HP (M-Dist): a fixed 300 Hz pole; the tone knob sets the blend.
    hpAlpha_ = 1.0f - std::exp(-2.0f * pi * 300.0f / sr);
    // Resonant tone biquad (BAT): an RBJ low-pass at 1.5 kHz, Q from the pedal.
    const float w0 = 2.0f * pi * 1500.0f / sr;
    const float sn = std::sin(w0), cs = std::cos(w0);
    const float al = sn / (2.0f * def_->toneQ);
    const float a0inv = 1.0f / (1.0f + al);
    biqB0_ = (1.0f - cs) * 0.5f * a0inv;
    biqB1_ = (1.0f - cs) * a0inv;
    biqB2_ = (1.0f - cs) * 0.5f * a0inv;
    biqA1_ = -2.0f * cs * a0inv;
    biqA2_ = (1.0f - al) * a0inv;
  }
}

int Overdrive::latencySamples() const { return 0; }  // all causal -> zero latency

// ---------------------------------------------------------------------------
// process — the shared pipeline dispatch
// ---------------------------------------------------------------------------

void Overdrive::process(juce::AudioBuffer<float>& buffer) {
  if (sampleRate_ <= 0.0 || def_ == nullptr) return;
  const int numChannels = juce::jmin(buffer.getNumChannels(), kMaxChannels);
  const int numSamples = buffer.getNumSamples();
  const float clipT = def_->clipT;
  const float preGain = def_->preGain;
  const float bias1 = def_->bias1, bias2 = def_->bias2;
  const float outGain = def_->outGain;
  const float postG = def_->postG;
  const bool isBoost = def_->boostGain > 0.0f;
  const float boostGain = def_->boostGain;
  const float toneT = static_cast<float>(params_.tone);

  for (int ch = 0; ch < numChannels; ++ch) {
    float* out = buffer.getWritePointer(ch);
    float& toneState = toneLp_[static_cast<size_t>(ch)];
    float* biq = &toneBiq_[4 * static_cast<size_t>(ch)];
    float& hps = hp_[static_cast<size_t>(ch)];
    float& postState = postLp_[static_cast<size_t>(ch)];
    float& deltaPrev = postDelta_[static_cast<size_t>(ch)];

    for (int i = 0; i < numSamples; ++i) {
      float x = out[i];

      if (isBoost) {
        // T-Boost: y = 0.99·x + 0.01 (the 0.99/0.01 law), then the fixed boost
        // gain, then the level knob. No drive/tone (no knobs on the pedal).
        x = (0.99f * x + 0.01f) * boostGain * levelGain_;
        out[i] = x;
        continue;
      }

      // Drive push (stage A): the internal +12 dBu feed + the overdrive gain
      // from the drive polynomial.
      x = (x * inputTrimGain_ * preGain) * driveGain_;
      // Per-pedal soft-clip (the warm saturation character): tanh(x·K)/tanh(K).
      // Higher K squashes harder (fuzz); low K is a gentle warm bend (clean drive).
      if (softClipK_ > 1e-3f) x = std::tanh(x * softClipK_) * softClipInv_;
      // The per-pedal overdrive ceiling: symmetric hard clamp.
      if (x > clipT) x = clipT;
      else if (x < -clipT) x = -clipT;
      x -= bias1;

      // Tone stage (stage B): 1-pole LP / resonant biquad / 3-band / fuzz.
      if (def_->resonant) {
        // BAT: a resonant biquad low-pass (the resonator).
        const float v = biqB0_ * x + biqB1_ * biq[0] + biqB2_ * biq[1]
                      - biqA1_ * biq[2] - biqA2_ * biq[3];
        biq[3] = biq[2]; biq[2] = v; biq[1] = biq[0]; biq[0] = x;
        x = v;
      } else if (def_->fuzz) {
        // Fuzz: a hard soft-clip transfer (tanh), then the tone LP.
        x = std::tanh(x * 3.0f) / std::tanh(3.0f);
        toneState += toneAlpha_ * (x - toneState);
        x = toneState;
      } else if (def_->threeBand) {
        // M-Dist: 3-band. A low-scoop HP (more at tone=1) + the tone LP.
        hps += hpAlpha_ * (x - hps);
        x -= (2.0f * toneT) * hps;
        toneState += toneAlpha_ * (x - toneState);
        x = toneState;
      } else {
        // Plain 1-pole tone LP.
        toneState += toneAlpha_ * (x - toneState);
        x = toneState;
      }

      x *= outGain;

      // Post tone (stage C): a light per-pedal LP.
      postState += postAlpha_ * (x - postState);
      x = postState;
      x -= bias2;

      // POST: the delta first-order IIR smoother. y = (x − p) + G·p where p is
      // the previous INPUT; near-unity on AC, a gentle DC-removing character.
      const float xin = x;
      x = (xin - deltaPrev) + postG * deltaPrev;
      deltaPrev = xin;

      // Level knob.
      out[i] = x * levelGain_;
    }
  }
}
