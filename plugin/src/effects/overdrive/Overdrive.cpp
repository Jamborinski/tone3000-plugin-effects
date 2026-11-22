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
      "Screamer 808", "Screamer 9", "Boss BD-2", "Boss SD-1", "Boss DS-1",
      "Rodent", "MXR Distortion",
      "Big Fuzz", "Fuzz Face", "Treble Boost", "Nashville Drive"};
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
      {"Screamer 808", 4.5f, 0.75f, 6.0f, 1.0f, 16000.f,  900.f, 0.f, false, false, false,
       0.f, 0.f, 0.45f, 8000.f, 0.9999f, 0.f},
      {"Screamer 9",    4.5f, 0.80f, 7.0f, 1.2f, 18000.f, 1150.f, 0.f, false, false, false,
       0.f, 0.f, 0.48f, 8500.f, 0.9999f, 0.f},
      {"Boss BD-2",      3.0f, 1.00f, 8.0f, 1.5f, 20000.f, 1200.f, 0.f, false, false, false,
       0.f, 0.f, 0.52f, 9000.f, 0.9999f, 0.f},
      {"Boss SD-1",      2.5f, 1.10f, 12.0f, 2.5f, 16000.f,  900.f, 0.f, false, false, false,
       0.f, 0.f, 0.45f, 8000.f, 0.9999f, 0.f},
      {"Boss DS-1",      2.8f, 0.90f, 14.0f, 2.8f, 15000.f,  800.f, 0.f, false, false, false,
       0.f, 0.f, 0.55f, 7500.f, 0.9999f, 0.f},
      {"Rodent",      2.9f, 0.90f, 13.0f, 2.6f, 12000.f,  600.f, 2.5f, true, false, false,
       0.f, 0.f, 0.55f, 6000.f, 0.9999f, 0.f},
      {"MXR Distortion", 2.3f, 0.95f, 18.0f, 3.6f, 14000.f,  700.f, 0.f, false, false, false,
       0.f, 0.f, 0.60f, 7000.f, 0.9999f, 0.f},
      {"Big Fuzz",       2.0f, 1.05f, 18.0f, 4.8f, 11000.f,  380.f, 0.f, false, false, true,
       0.f, 0.f, 0.62f, 6000.f, 0.9999f, 0.f},
      {"Fuzz Face",      1.8f, 1.10f, 20.0f, 5.5f, 12000.f,  500.f, 0.f, false, false, true,
       0.f, 0.f, 0.65f, 6500.f, 0.9999f, 0.f},
      {"Treble Boost",   4.5f, 1.0f,  1.0f, 0.0f, 16000.f, 16000.f, 0.f, false, false, false,
       0.f, 0.f, 1.0f, 16000.f, 0.9999f, 4.0f},
      // Mode 10 ("Nashville Drive" / ODR-1) runs its OWN pipeline (processOdr1);
      // this PedalDef is a placeholder so pedal() stays in-bounds. Its fields are
      // never read by the ODR-1 path.
      {"Nashville Drive", 4.5f, 1.0f,  1.0f, 0.0f, 16000.f, 16000.f, 0.f, false, false, false,
       0.f, 0.f, 1.0f, 16000.f, 0.9999f, 0.f},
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
  odrCore_.assign(4 * kMaxChannels, 0.0f);
  odrShelf_.assign(8 * kMaxChannels, 0.0f);
  toneStackS_.assign(12 * kMaxChannels, 0.0f);
  setParams(params_);
}

void Overdrive::reset() {
  std::fill(toneLp_.begin(), toneLp_.end(), 0.0f);
  std::fill(toneBiq_.begin(), toneBiq_.end(), 0.0f);
  std::fill(hp_.begin(), hp_.end(), 0.0f);
  std::fill(postLp_.begin(), postLp_.end(), 0.0f);
  std::fill(postDelta_.begin(), postDelta_.end(), 0.0f);
  std::fill(odrCore_.begin(), odrCore_.end(), 0.0f);
  std::fill(odrShelf_.begin(), odrShelf_.end(), 0.0f);
  std::fill(toneStackS_.begin(), toneStackS_.end(), 0.0f);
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
    // Tone 1-pole LP: for tone-stack modes (0,1,2,3,4,7) the core LP is fixed
    // at the brightest cutoff (a light neutral smoothing) so the TONE STACK is
    // the only tone mechanism. For the other modes the cutoff slides toneHi
    // (bright) -> toneLo (dark) as TONE rises.
    const int m0 = params_.mode;
    const bool toneStackMode = (m0 == 0 || m0 == 1 || m0 == 2 || m0 == 3 || m0 == 4 || m0 == 7);
    const float fc = toneStackMode ? def_->toneHiHz
                                   : def_->toneHiHz * std::pow(def_->toneLoHz / def_->toneHiHz, t);
    toneAlpha_ = 1.0f - std::exp(-2.0f * pi * fc / sr);
    // Post tone LP: a light per-pedal post colour.
    postAlpha_ = 1.0f - std::exp(-2.0f * pi * def_->postToneHz / sr);
    // 3-band HP (M-Dist): a fixed 300 Hz pole; the tone knob sets the blend.
    hpAlpha_ = 1.0f - std::exp(-2.0f * pi * 300.0f / sr);
    // Resonant tone biquad (RAT): a low-pass whose cutoff is driven by the TONE
    // knob (500 Hz dark -> 5 kHz bright), Q from the pedal. This is the RAT's
    // "filter" control — the tone stack is unity for the RAT (see below).
    const float ratFc = 500.0f * std::pow(10.0f, t);  // 500 (dark) .. 5000 (bright) — brightens as TONE rises
    const float w0 = 2.0f * pi * ratFc / sr;
    const float sn = std::sin(w0), cs = std::cos(w0);
    const float al = sn / (2.0f * def_->toneQ);
    const float a0inv = 1.0f / (1.0f + al);
    biqB0_ = (1.0f - cs) * 0.5f * a0inv;
    biqB1_ = (1.0f - cs) * a0inv;
    biqB2_ = (1.0f - cs) * 0.5f * a0inv;
    biqA1_ = -2.0f * cs * a0inv;
    biqA2_ = (1.0f - al) * a0inv;
  }

  // ---- ODR-1 "Nashville Drive" (mode 10) coefficient chain ----
  // Drive knob -> the 4558 core-drive feedback coeff d, mapped linearly over a
  // STABLE range (|d|<1 keeps the 2-pole state-feedback loop stable). The measured
  // tolerance law d = (0.36t-0.48)/0.35 spans [-1.371, -0.343], so the low end
  // is clamped to -0.85 for stability (pole at -d stays inside the unit circle).
  odrd_ = -0.85f + 0.55f * static_cast<float>(params_.drive);      // [-0.85, -0.30]
  odrDriveGain_ = 1.0f + 2.0f * static_cast<float>(params_.drive); // [1, 3]
  // Voltage fixed at 4.5 V (u = v/9 = 0.5): the headroom-gate boundary. The
  // stage-17 voltage soft-clip gate (u>0.5) is closed here -> k/m unused.
  odrU_ = 0.5f;
  odrK_ = std::max(0.0f, 0.8f - 0.6f * (odrU_ - 0.55f) / 0.45f);
  odrM_ = 1.0f + 6.0f * (0.5f - odrU_);
  if (sampleRate_ > 0.0) {
    // SPECTRUM (Tone knob): fitted to the REAL pedal's measured AC tone-map
    // (the reference "tone-maps", ODR-1, sweep of all 11 SPECTRUM positions).
    // It is a MONOTONIC treble boost (SPECTRUM=0 = base, =max = full), NOT a
    // V-shape: the measured delta SPECTRUM 0->max at fixed drive is a broad
    // low-mid bump (~+5.3 dB @ ~300 Hz) + an upper-mid rise (~+6 dB @ 2.5 kHz)
    // + a treble peak (~+21 dB @ 9-10 kHz, rolling off past 12 kHz). Three
    // peaking filters scaled linearly by SPECTRUM reproduce it (RMSE 1.5 dB over
    // the 31 measured points). JUCE's IIRCoefficients factories take the gain in
    // dB (stable by construction). The fourth slot is unity (bypass).
    const float spec = static_cast<float>(params_.tone);   // [0,1], monotonic
    // JUCE's makePeakFilter nulls the numerator at 0 dB gain (a NULL filter that
    // kills the signal), so use a unity biquad when the scaled gain is ~0 — this
    // is what made SPECTRUM=0 silent.
    auto odrPeak = [&](double f, float q, float g) {
      return (std::abs(g) < 0.01f) ? Biquad{1.0f, 0.0f, 0.0f, 0.0f, 0.0f}
                                   : odrBiquad(juce::IIRCoefficients::makePeakFilter(sampleRate_, f, q, g));
    };
    odrLfShelf_ = odrPeak(300.0,  0.6f, spec * 5.3f);   // low-mid bump, 0..+5.3 dB
    odrHfShelf_ = odrPeak(9000.0, 1.0f, spec * 21.0f);  // treble peak, 0..+21 dB
    odrAp1_ = odrPeak(2500.0, 0.7f, spec * 6.0f);       // upper-mid, 0..+6 dB
    odrAp2_ = odrBiquad(juce::IIRCoefficients(1.0, 0.0, 0.0, 1.0, 0.0, 0.0));  // unity (spare slot)
    odrSpecMakeup_ = 1.0f;   // no compensation: the peaks ADD gain; the -30 dBu feed has headroom
  }

  // ---- Per-mode TONE STACK (the measured tone-control curve) ----
  // A 3-biquad shelf/peak EQ fitted to each pedal's measured tone map
  // (the reference tone-maps), scaled so TONE=0 -> dark, TONE=1 -> bright (all
  // knobs, including the RAT's resonant-LP filter). Unity for no-tone modes
  // (6, 8, 9).
  {
    auto uni = [&](int i) { toneStack_[i] = Biquad{1.0f, 0.0f, 0.0f, 0.0f, 0.0f}; };
    uni(0); uni(1); uni(2);
    const int m = params_.mode;
    const bool toneActive =
        (m == 0 || m == 1 || m == 2 || m == 3 || m == 4 || m == 7);  // RAT (5) uses the resonant LP; 6,8,9 no tone
    if (toneActive && sampleRate_ > 0.0) {
      const float s = t;  // all tone knobs: TONE=0 dark, TONE=1 bright
      float lf = 0, lg = 0, hf = 0, hg = 0, mf = 0, mq = 0.7071f, mg = 0;
      switch (m) {
        case 0:         lf = 0;   lg = 0;   hf = 800;  hg = 1.6; mf = 0;    mq = 0.7071f; mg = 0;  break; // TS-808: high shelf 800 Hz (measured +16 dB; JUCE shelf hot -> /10)
        case 1:         lf = 500; lg = 0;   hf = 800;  hg = 1.6; mf = 0;    mq = 0.7071f; mg = 0;  break; // TS-9: high shelf 800 Hz +16 dB
        case 2:         lf = 0;   lg = 0;   hf = 1200; hg = 2.4; mf = 0;    mq = 0.7071f; mg = 0;  break; // BD-2: high shelf 1200 Hz +24 dB
        case 3:         lf = 0;   lg = 0;   hf = 800;  hg = 1.6; mf = 0;    mq = 0.7071f; mg = 0;  break; // SD-1: high shelf 800 Hz +16 dB
        case 4:         lf = 400; lg = 0;   hf = 2500; hg = 2.8; mf = 0;    mq = 0.7071f; mg = 0;  break; // DS-1: high shelf 2500 Hz +28 HF (no low shelf - JUCE makeLowShelf broken for neg gain)
        case 7:         lf = 200; lg = 4.0; hf = 5000; hg = 2.8; mf = 0; mq = 0.7071f; mg = 0; break; // Big Fuzz: warm (LF shelf 200 Hz +4 dB) + HF shelf
        default: break;
      }
      if (lg != 0.0f) {
        const float lgS = lg * s;
        // JUCE makeLowShelf is stable; it nulls the numerator at 0 dB (a NULL
        // filter), so use a unity biquad when the scaled gain is ~0.
        toneStack_[0] = (std::abs(lgS) < 0.01f)
            ? Biquad{1.0f, 0.0f, 0.0f, 0.0f, 0.0f}
            : odrBiquad(juce::IIRCoefficients::makeLowShelf(sampleRate_, lf, 0.7071, (double)lgS));
      }
      {
        const float hgS = hg * s;
        toneStack_[1] = (std::abs(hgS) < 0.01f)
            ? Biquad{1.0f, 0.0f, 0.0f, 0.0f, 0.0f}
            : odrBiquad(juce::IIRCoefficients::makeHighShelf(sampleRate_, hf, 0.7071, (double)hgS));
      }
      if (mg != 0.0f) {
        const float mgS = mg * s;
        // JUCE's makePeakFilter nulls the numerator at 0 dB gain (a NULL filter
        // that kills the signal), so use a unity biquad when the gain is ~0.
        toneStack_[2] = (std::abs(mgS) < 0.01f)
            ? Biquad{1.0f, 0.0f, 0.0f, 0.0f, 0.0f}
            : odrBiquad(juce::IIRCoefficients::makePeakFilter(sampleRate_, mf, mq, mgS));
      }
    }
    // Fuzz Face (mode 8): a FIXED bright HF shelf (not TONE-controlled) to make
    // it bright and spitty (vs the Big Fuzz's warm/scooped character).
    if (m == 8 && sampleRate_ > 0.0) {
      toneStack_[1] = odrBiquad(juce::IIRCoefficients::makeHighShelf(sampleRate_, 4000.0, 0.7071, 3.0));
    }
  }

  // Treble Boost (mode 9): a clean high-shelf treble boost (500 Hz up). The
  // Drive knob sets the boost amount (0 = flat, 1 = +18 dB). The TONE knob is a
  // TILT: noon (0.5) = flat, left (0.0) = bright (bass cut + treble boost),
  // right (1.0) = dark (bass boost + treble cut). No DC law, no clip.
  if (def_->boostGain > 0.0f && sampleRate_ > 0.0) {
    const float boostDb = 18.0f * static_cast<float>(params_.drive);
    trebleBoost_ = odrBiquad(juce::IIRCoefficients::makeHighShelf(sampleRate_, 500.0, 0.7071, (double)boostDb));
    // Tilt: a low peak (200 Hz) + high peak (3000 Hz) that move in opposite
    // directions. tilt = (0.5 - TONE) * 2 -> [-1, 1], 0 at noon. Uses
    // makePeakFilter (works for both + and - gains, unlike makeLowShelf).
    const float tilt = (0.5f - t) * 2.0f;
    const float lfGain = -tilt * 6.0f;  // TONE=0 -> -6 dB (bass cut), TONE=1 -> +6 dB (bass boost)
    const float hfGain = tilt * 6.0f;   // TONE=0 -> +6 dB (treble boost), TONE=1 -> -6 dB (treble cut)
    toneStack_[0] = (std::abs(lfGain) < 0.01f)
        ? Biquad{1.0f, 0.0f, 0.0f, 0.0f, 0.0f}
        : odrBiquad(juce::IIRCoefficients::makePeakFilter(sampleRate_, 200.0, 0.7071, (double)lfGain));
    toneStack_[1] = (std::abs(hfGain) < 0.01f)
        ? Biquad{1.0f, 0.0f, 0.0f, 0.0f, 0.0f}
        : odrBiquad(juce::IIRCoefficients::makePeakFilter(sampleRate_, 3000.0, 0.7071, (double)hfGain));
    toneStack_[2] = Biquad{1.0f, 0.0f, 0.0f, 0.0f, 0.0f};  // no mid peak for the tilt
  }
}

int Overdrive::latencySamples() const { return 0; }  // all causal -> zero latency

// ---------------------------------------------------------------------------
// process — the shared pipeline dispatch
// ---------------------------------------------------------------------------

void Overdrive::process(juce::AudioBuffer<float>& buffer) {
  if (sampleRate_ <= 0.0 || def_ == nullptr) return;
  // Mode 12 (the ODR-1 "Nashville Drive") runs its own pipeline; the 12 shared
  // modes below are untouched and stay bit-identical.
  if (params_.mode == kOdr1Mode) { processOdr1(buffer); return; }
  const int numChannels = juce::jmin(buffer.getNumChannels(), kMaxChannels);
  const int numSamples = buffer.getNumSamples();
  const float clipT = def_->clipT;
  const float preGain = def_->preGain;
  const float bias1 = def_->bias1, bias2 = def_->bias2;
  const float outGain = def_->outGain;
  const float postG = def_->postG;
  const bool isBoost = def_->boostGain > 0.0f;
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
        // T-Boost: a clean high-shelf treble boost (500 Hz up). The Drive knob
        // sets the boost amount (0 = flat, 1 = +18 dB); the TONE knob is a tilt
        // (noon=flat, left=bright, right=dark); the Level knob is a clean
        // output volume. No DC law, no clipping.
        float* st = &toneStackS_[12 * static_cast<size_t>(ch)];  // [x1,x2,y1,y2]
        const float b0 = trebleBoost_.b0, b1 = trebleBoost_.b1, b2 = trebleBoost_.b2;
        const float a1 = trebleBoost_.a1, a2 = trebleBoost_.a2;
        const float y = b0 * x + b1 * st[0] + b2 * st[1] - a1 * st[2] - a2 * st[3];
        st[1] = st[0]; st[0] = x; st[3] = st[2]; st[2] = y;
        out[i] = y * levelGain_;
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

      // Per-mode TONE STACK: the measured tone-control curve (3 biquads: low
      // shelf, high shelf, mid peak). Unity for no-tone modes.
      for (int i = 0; i < 3; ++i) {
        const float b0 = toneStack_[i].b0, b1 = toneStack_[i].b1, b2 = toneStack_[i].b2;
        const float a1 = toneStack_[i].a1, a2 = toneStack_[i].a2;
        float* st = &toneStackS_[12 * static_cast<size_t>(ch) + 4 * i];  // [x1,x2,y1,y2]
        const float y = b0 * x + b1 * st[0] + b2 * st[1] - a1 * st[2] - a2 * st[3];
        st[1] = st[0]; st[0] = x; st[3] = st[2]; st[2] = y;
        x = y;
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

// ---------------------------------------------------------------------------
// ODR-1 "Nashville Drive" (mode 12) — the measured engine pipeline
// ---------------------------------------------------------------------------

// Copy a JUCE IIRCoefficients (a0-normalised {b0,b1,b2,a1,a2}) into the compact
// Biquad the ODR-1 pipeline runs. JUCE's factories are stable by construction.
Overdrive::Biquad Overdrive::odrBiquad(const juce::IIRCoefficients& c) {
  Biquad b;
  b.b0 = c.coefficients[0];
  b.b1 = c.coefficients[1];
  b.b2 = c.coefficients[2];
  b.a1 = c.coefficients[3];  // layout is {b0,b1,b2,a1,a2} (a0 normalised away)
  b.a2 = c.coefficients[4];
  return b;
}

Overdrive::Biquad Overdrive::shelfBiquad(bool low, double sr, double freq, double Q, double gainDb) {
  // Stable "Constant 0 dBm Gain" shelf (matches JUCE makeHighShelf/makeLowShelf):
  // A = sqrt(10^(g/20)) = 10^(g/40). The skirt (DC for a high shelf) is boosted
  // by A (~+8 dB for a +16 dB shelf); the opposite end reaches g dB. The RBJ
  // "Constant Skirt Gain" variant (DC-neutral) is unstable (pole at z=1), so this
  // is the best stable approximation of the measured tone-control curves.
  const double A = std::sqrt(std::pow(10.0, gainDb / 20.0));
  const double am1 = A - 1.0, ap1 = A + 1.0;
  const double w = 2.0 * M_PI * freq / sr;
  const double co = std::cos(w), sn = std::sin(w);
  const double be = sn * std::sqrt(A) / Q;
  double b0, b1, b2, a0, a1, a2;
  if (low) {
    b0 = A * (ap1 - am1 * co + be);
    b1 = A * 2.0 * (am1 - ap1 * co);
    b2 = A * (ap1 - am1 * co - be);
    a0 = ap1 + am1 * co + be;
    a1 = -2.0 * (am1 + ap1 * co);  // matches JUCE makeLowShelf (NOT am1-ap1*co)
    a2 = ap1 + am1 * co - be;
  } else {
    b0 = A * (ap1 + am1 * co + be);
    b1 = A * -2.0 * (am1 + ap1 * co);
    b2 = A * (ap1 + am1 * co - be);
    a0 = ap1 - am1 * co + be;
    a1 = 2.0 * (am1 - ap1 * co);
    a2 = ap1 - am1 * co - be;
  }
  Biquad b;
  b.b0 = (float)(b0 / a0); b.b1 = (float)(b1 / a0); b.b2 = (float)(b2 / a0);
  b.a1 = (float)(a1 / a0); b.a2 = (float)(a2 / a0);
  return b;
}

void Overdrive::processOdr1(juce::AudioBuffer<float>& buffer) {
  if (sampleRate_ <= 0.0) return;
  const int numChannels = juce::jmin(buffer.getNumChannels(), kMaxChannels);
  const int numSamples = buffer.getNumSamples();
  // The fixed headroom make-up chain (voltageSwitch=0, bass-cut off): the measured
  // constants 0.65543 · 0.07 · 10 · 1.15543 · 7.12, scaled by u = v/9.
  const float makeUp = 0.65543f * 0.07f * 10.0f * 1.15543f * 7.12f * odrU_;
  const bool doVoltageClip = odrU_ > 0.5f;
  const float kneeScale = 100.0f * odrK_;

  // DFII biquad: y = b0*x + d1; d1 = b1*x - a1*y + d2; d2 = b2*x - a2*y.
  const auto biquad = [](const Biquad& bq, float x, float& d1, float& d2) {
    const float y = bq.b0 * x + d1;
    d1 = bq.b1 * x - bq.a1 * y + d2;
    d2 = bq.b2 * x - bq.a2 * y;
    return y;
  };

  for (int ch = 0; ch < numChannels; ++ch) {
    float* out = buffer.getWritePointer(ch);
    const size_t coreBase = 4 * static_cast<size_t>(ch);
    const size_t shelfBase = 8 * static_cast<size_t>(ch);
    float& cA = odrCore_[coreBase + 0];
    float& cS2 = odrCore_[coreBase + 1];
    float& cS3 = odrCore_[coreBase + 2];
    float& cS4 = odrCore_[coreBase + 3];

    for (int i = 0; i < numSamples; ++i) {
      // +12 dBu internal feed (same as the 12 shared modes) + the drive push +
      // the +8 dB ODR-1 input trim (A/B'd against the NAM ODR-1 reference).
      float x = out[i] * inputTrimGain_ * odrDriveGain_;

      // Core drive (the 4558-opamp 2-pole state-feedback + atan soft-clip):
      //   s2 = in;  w = in - A;  y = atan(2w);
      //   A  = 0.5*d*y + d*s3 + d*s2 + d*s4;
      //   out = w/(6.5d+1)   (d<0 -> compressor mode; the measured law).
      cS2 = x;
      const float w = x - cA;
      const float y = std::atan(2.0f * w);
      cA = 0.5f * y * odrd_ + odrd_ * cS3 + odrd_ * cS2 + odrd_ * cS4;
      x = (odrd_ <= 0.0f) ? (w / (6.5f * odrd_ + 1.0f)) : (odrd_ * 3.5f * w);
      cS3 = cS4;
      cS4 = cS2;

      // SPECTRUM V-shape: LF shelf -> HF shelf -> AP1 -> AP2, then the make-up.
      x = biquad(odrLfShelf_, x, odrShelf_[shelfBase + 0], odrShelf_[shelfBase + 1]);
      x = biquad(odrHfShelf_, x, odrShelf_[shelfBase + 2], odrShelf_[shelfBase + 3]);
      x = biquad(odrAp1_, x, odrShelf_[shelfBase + 4], odrShelf_[shelfBase + 5]);
      x = biquad(odrAp2_, x, odrShelf_[shelfBase + 6], odrShelf_[shelfBase + 7]);
      x *= odrSpecMakeup_;

      // Fixed headroom make-up chain + the u = v/9 scale.
      x *= makeUp;

      // Voltage soft-clip (stage 17): only when u > 0.5 (closed at u = 0.5).
      if (doVoltageClip)
        x = std::atan(kneeScale * x) / kneeScale * odrM_;

      // Level knob + the fixed working-level normaliser.
      out[i] = x * levelGain_ * odrNormalize_;
    }
  }
}
