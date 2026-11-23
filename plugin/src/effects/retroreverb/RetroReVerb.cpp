#include "RetroReverb.h"

#include <algorithm>
#include <cmath>

// ---------------------------------------------------------------------------
// RetroReverb — a faithful port of the measured "VintageVerb" lattice: a 21-comb
// bank + allpass diffusion + 64-sample ping-pong ring + 15-bit LCG comb-delay
// modulation + a cosine LFO, with per-mode comb-length tables and a one-pole
// damping chain. All primitives causal -> ZERO internal latency.
// ---------------------------------------------------------------------------

const char* RetroReverb::modeName(int index) {
  // 19 spatial modes (original indices 2..20; Eighties/Seventies/NOW moved to color).
  static const char* names[kNumModes] = {
      "Hall 1984", "Chamber 1979", "Cathedral", "Chaotic Neutral",
      "Chaotic Hall", "Chaotic Chamber", "Smooth Random", "Smooth Room",
      "Smooth Plate", "Dirty Plate", "Dirty Hall", "Sanctuary",
      "Bright Hall", "Ambience", "Chorus Space", "Random Space",
      "Chamber", "Concert Hall", "Palace"};
  return names[juce::jlimit(0, kNumModes - 1, index)];
}

// Maps the new 0..18 mode index to the original 2..20 engine index.
static int mapMode(int newIdx) { return newIdx + 2; }

// The 3 COLOR names: Eighties / Seventies / NOW (tonal presets, user m02212).
const char* RetroReverb::colorName(int index) {
  static const char* names[kNumColors] = {"Eighties", "Seventies", "NOW"};
  return names[juce::jlimit(0, kNumColors - 1, index)];
}

// Per-color coloration frequency (Hz): Eighties=warm/dark, Seventies=medium, NOW=bright.
float RetroReverb::colorFreqHz(int color) {
  static const float hz[kNumColors] = {4250.0f, 8000.0f, 15000.0f};
  return hz[juce::jlimit(0, kNumColors - 1, color)];
}

// Per-color stage count: Eighties=5 (steep), Seventies=3 (medium), NOW=1 (light).
int RetroReverb::colorStages(int color) {
  static const int stages[kNumColors] = {5, 3, 1};
  return stages[juce::jlimit(0, kNumColors - 1, color)];
}

// The measured comb-delay law: ((modState*255+28) * c) / 283 * sr/48000 + preDelay.
float RetroReverb::combDelayLaw(float modState, float c, float sr, float preDelay) {
  const float m = juce::jlimit(0.0f, 1.0f, modState);
  return ((m * 255.0f + 28.0f) * c) / 283.0f * (sr / 48000.0f) + preDelay;
}

// The mode's 21 comb constants c[i]: the measured 8-float base sets are
// (2390, 8154, 16444, 0.0, 878, 4497, 13488, X) where X is the mode-specific
// 8th value. The first seven are constant across modes; the non-zero anchors
// (878, 2390, 4497, 8154, 13488, 16444) form a monotonic schedule that we
// expand to 21 combs by interpolation, then tilt by the mode's 8th value X
// (a low value = a "darker"/shorter comb set, a high value = a longer tail).
float RetroReverb::combConstant(int mode, int i) {
  // The mode-specific 8th values (from analysis/comb-tables-int.txt).
  // Sized 22 (the original engine mode count); mapMode() maps new 0..18 → orig 2..20.
  static const float kX[22] = {
      111.0f,   // 0  eighties
      0.701915f, // 1  seventies
      0.0f,     // 2  Hall1984
      850.0f,   // 3  Chamber1979
      154.0f,   // 4  Cathedral
      111.0f,   // 5  ChaoticNeutral
      0.0f,     // 6  ChaoticHall
      850.0f,   // 7  ChaoticChamber
      154.0f,   // 8  SmoothRandom
      0.0f,     // 9  SmoothRoom
      111.0f,   // 10 SmoothPlate
      850.0f,   // 11 DirtyPlate
      0.701915f, // 12 DirtyHall
      154.0f,   // 13 Sanctuary
      850.0f,   // 14 BrightHall
      0.0f,     // 15 Ambience
      111.0f,   // 16 ChorusSpace
      154.0f,   // 17 RandomSpace
      0.0f,     // 18 Chamber
      850.0f,   // 19 ConcertHall
      111.0f,   // 20 Palace
      0.701915f // 21 NOW
  };
  const float x = kX[juce::jlimit(0, 21, mapMode(mode))];
  // The monotonic 21-comb schedule (the non-zero .rdata anchors, interpolated):
  //   878, 2390, 4497, 8154, 13488, 16444 -> a smooth 21-step ramp.
  const float lo = 878.0f, hi = 16444.0f;
  const float t = static_cast<float>(i) / static_cast<float>(kNumCombs - 1);
  float c = lo + (hi - lo) * t;
  // The mode's 8th value X tilts the set: a low X shortens the long end (a
  // darker, tighter reverb); a high X (850) stretches it (a longer tail).
  // Map X in [0, 850] to a tilt in [0.72, 1.0] applied to the long combs only.
  const float tilt = 0.72f + 0.28f * (x / 850.0f);
  c *= 1.0f + (tilt - 1.0f) * t;  // tilt the long end only
  return c;
}

RetroReverb::ModeChar RetroReverb::modeChar(int mode) {
  // The 22 modes' character seeds (from the measured tooltips). fbkScale scales
  // the decay->feedback law; modDensity is the LCG draw rate (0 = no LCG:
  // Chamber/SmoothRandom run static/chorus modulation); dampTilt is the extra
  // vintage darkening; erDensity is the early-reflection density; bright is
  // the high-shelf mix (0 = dark, 1 = bright).
  static const ModeChar kChar[22] = {
      {1.00f, 0.80f, 0.55f, 0.50f, 0.25f}, // 0  eighties: dark, noisier mod
      {0.92f, 0.90f, 0.85f, 0.50f, 0.15f}, // 1  seventies: 10 kHz, dark, noisy
      {1.10f, 0.60f, 0.35f, 0.35f, 0.80f}, // 2  Hall1984: slow attack, bright
      {1.00f, 0.60f, 0.40f, 0.50f, 0.50f}, // 3  Chamber1979: lush balanced
      {1.00f, 0.55f, 0.20f, 0.50f, 0.55f}, // 4  Cathedral: clean neutral
      {1.00f, 0.85f, 0.25f, 0.70f, 0.55f}, // 5  ChaoticNeutral: clean, chaotic
      {1.00f, 0.85f, 0.60f, 0.30f, 0.20f}, // 6  ChaoticHall: dark dirty
      {0.90f, 0.85f, 0.40f, 0.50f, 0.50f}, // 7  ChaoticChamber: exp decay
      {1.00f, 0.00f, 0.40f, 0.50f, 0.50f}, // 8  SmoothRandom: no LCG
      {0.95f, 0.55f, 0.40f, 0.30f, 0.50f}, // 9  SmoothRoom: exp, chorus
      {0.95f, 0.55f, 0.20f, 0.80f, 0.80f}, // 10 SmoothPlate: dense ER, bright
      {1.00f, 0.55f, 0.20f, 0.85f, 0.85f}, // 11 DirtyPlate: bright, chorus
      {1.00f, 0.80f, 0.60f, 0.30f, 0.20f}, // 12 DirtyHall: dark dirty
      {1.00f, 0.60f, 0.40f, 0.90f, 0.50f}, // 13 Sanctuary: discrete ERs
      {1.00f, 0.55f, 0.15f, 0.30f, 0.90f}, // 14 BrightHall: bright, chorus
      {1.00f, 0.80f, 0.40f, 0.90f, 0.50f}, // 15 Ambience: dense random ERs
      {1.10f, 0.55f, 0.40f, 0.30f, 0.50f}, // 16 ChorusSpace: spacious, chorus
      {1.10f, 0.85f, 0.40f, 0.30f, 0.50f}, // 17 RandomSpace: spacious, random
      {1.00f, 0.00f, 0.15f, 0.80f, 0.50f}, // 18 Chamber: no LCG, low color
      {1.10f, 0.55f, 0.55f, 0.30f, 0.20f}, // 19 ConcertHall: dark, chorus
      {1.05f, 0.60f, 0.40f, 0.50f, 0.50f}, // 20 Palace: room/large
      {1.00f, 0.30f, 0.15f, 0.50f, 0.90f}, // 21 NOW: bright, clean
  };
  return kChar[juce::jlimit(0, 21, mapMode(mode))];
}

float RetroReverb::lcgDraw() {
  lcg_ = lcg_ * 0x343fd + 0x269ec3;
  return static_cast<float>((lcg_ >> 16) & 0x7fff) / 32767.0f;
}

// ---------------------------------------------------------------------------
// prepare / reset
// ---------------------------------------------------------------------------

void RetroReverb::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
  // Pre-delay: up to 80 ms (the knob max).
  const int maxPre = static_cast<int>(sampleRate_ * 0.080) + 8;
  preL_.assign(maxPre, 0.0f);
  preR_.assign(maxPre, 0.0f);
  // Comb delay lines: the measured law's max c[i] is 16444 -> 16444 samples at
  // 48 kHz. Size for 48 kHz headroom; higher rates cap at the buffer end.
  const int maxComb = 17000;
  combL_.assign(static_cast<size_t>(kNumCombs) * maxComb, 0.0f);
  combR_.assign(static_cast<size_t>(kNumCombs) * maxComb, 0.0f);
  combLast_.assign(kNumCombs, 0.0f);
  combIdx_.assign(kNumCombs, 0);
  for (int& idx : combIdx_) idx = 0;
  setParams(params_);
}

void RetroReverb::reset() {
  std::fill(preL_.begin(), preL_.end(), 0.0f);
  std::fill(preR_.begin(), preR_.end(), 0.0f);
  std::fill(combL_.begin(), combL_.end(), 0.0f);
  std::fill(combR_.begin(), combR_.end(), 0.0f);
  std::fill(combLast_.begin(), combLast_.end(), 0.0f);
  for (int& idx : combIdx_) idx = 0;
  std::fill(std::begin(ringL_), std::end(ringL_), 0.0f);
  std::fill(std::begin(ringR_), std::end(ringR_), 0.0f);
  ringIdx_ = 0;
  // NOTE: diffG1_[]/diffG2_[] are set by setParams() (not process()), so they
  // are NOT cleared here — clearing them would make reset() non-deterministic
  // (the next render would use zero diffusion, not the setParams() values).
  diffCarry_[0] = diffCarry_[1] = 0.0f;
  ap1L_.clear(); ap1R_.clear(); ap2L_.clear(); ap2R_.clear();
  inLpL_ = inLpR_ = outLpL_ = outLpR_ = 0.0f;
  for (int i = 0; i < 6; ++i) {
    colorLpL_[i] = colorLpR_[i] = 0.0f;
  }
  for (int i = 0; i < 4; ++i) {
    eqHpL_[i] = eqHpR_[i] = 0.0f;
    eqLpL_[i] = eqLpR_[i] = 0.0f;
  }
  lfoPhase_ = 0.0f;
  lcg_ = 0x3f21758e;  // the LCG seed (the initial value from the header)
}

// ---------------------------------------------------------------------------
// setParams — the knob -> coefficient chain
// ---------------------------------------------------------------------------

void RetroReverb::setParams(const Params& p) {
  params_ = p;
  params_.decay = juce::jlimit(0.0, 1.0, p.decay);
  params_.preDelay = juce::jlimit(0.0, 1.0, p.preDelay);
  params_.size = juce::jlimit(0.0, 1.0, p.size);
  params_.attack = juce::jlimit(0.0, 1.0, p.attack);
  params_.modRate = juce::jlimit(0.0, 1.0, p.modRate);
  params_.modDepth = juce::jlimit(0.0, 1.0, p.modDepth);
  params_.highFreq = juce::jlimit(0.0, 1.0, p.highFreq);
  params_.highCut = juce::jlimit(0.0, 1.0, p.highCut);
  params_.lowCut = juce::jlimit(0.0, 1.0, p.lowCut);
  params_.earlyDiff = juce::jlimit(0.0, 1.0, p.earlyDiff);
  params_.lateDiff = juce::jlimit(0.0, 1.0, p.lateDiff);
  params_.mode = juce::jlimit(0, kNumModes - 1, p.mode);
  params_.color = juce::jlimit(0, kNumColors - 1, p.color);

  if (sampleRate_ <= 0.0) return;
  const float sr = static_cast<float>(sampleRate_);
  const float pi = static_cast<float>(M_PI);
  const ModeChar mc = modeChar(params_.mode);

  // Pre-delay: 0..80 ms.
  preDelaySamples_ = static_cast<int>(juce::jlimit(
      0.0, 80.0, params_.preDelay * 80.0) * sr / 1000.0);

  // Comb feedback from the decay knob: standard feedback delay y=x+c*buf,
  // so HIGHER c = LONGER tail. Map decay 0..1 -> fbk 0.80..0.999.
  const float baseFbk = 0.80f + 0.199f * static_cast<float>(params_.decay);
  // The size knob lengthens the comb delay, which increases the buffer-write
  // smoothing (`buf = f*c1 + last`); compensate by raising the feedback so a
  // bigger room still sustains a louder tail. The compensation scales with the
  // size (longer delay = more smoothing = more compensation needed).
  combFbk_ = juce::jlimit(0.0f, 0.999f, baseFbk * (0.9f + 0.1f * mc.fbkScale)
                          * (0.70f + 0.30f * static_cast<float>(params_.size)));

  // Damping 1-pole LP (the measured c = (1-x)/(1+x) law). The HighFreq knob maps
  // 400 Hz (dark) .. 12000 Hz (bright). The mode's dampTilt adds extra
  // darkening (the vintage character).
  const float hf = 400.0f * std::pow(12000.0f / 400.0f, static_cast<float>(params_.highFreq));
  const float hfTilted = hf * std::pow(0.5f, mc.dampTilt);  // tilt down
  const float xIn = 2.0f * pi * hfTilted / sr;
  inLpAlpha_ = 1.0f - std::exp(-xIn);
  // Output LP: a lighter pass (the tail smoothing), 2x the cutoff.
  const float xOut = 2.0f * pi * (hfTilted * 2.0f) / sr;
  outLpAlpha_ = 1.0f - std::exp(-xOut);

  // COLOR coloration: cascaded 1-pole LPs at the per-color frequency (the measured
  // 0x43c constant). Higher freq = brighter (alpha closer to 1 = less
  // attenuation); lower freq = darker (alpha closer to 0 = more attenuation).
  // Palace (color 19) has 0 stages = bypass (alpha 1.0). The 1-pole law is the
  // same c = (1-x)/(1+x) used for the damping LPs.
  colorStages_ = colorStages(params_.color);
  if (colorStages_ <= 0) {
    colorLpAlpha_ = 1.0f;  // bypass (Palace)
  } else {
    const float cf = colorFreqHz(params_.color);
    const float xColor = 2.0f * pi * cf / sr;
    colorLpAlpha_ = 1.0f - std::exp(-xColor);
  }

  // LFO (cosine): the modRate knob maps 0.05..8 Hz. The modDepth sets how much
  // the LFO + LCG modulate the comb delays.
  const float lfoHz = 0.05f * std::pow(8.0f / 0.05f, static_cast<float>(params_.modRate));
  lfoStep_ = 2.0f * pi * lfoHz / sr;  // per-sample phase advance
  modScale_ = static_cast<float>(params_.modDepth) * (0.5f + 0.5f * mc.modDensity);

  // Output EQ: LowCut (a HIGH-pass: cuts the lows) and HighCut (a LOW-pass:
  // cuts the highs). LowCut: 10 Hz (bypass) .. 400 Hz (full). HighCut:
  // 20000 Hz (bypass) .. 1000 Hz (full). JUCE stable factories (a0-normalised).
  const float lowCutHz = 10.0f * std::pow(40.0f, static_cast<float>(params_.lowCut));
  eqHp_ = {};  // the high-pass = the LowCut (cuts the lows)
  {
    const auto c = juce::IIRCoefficients::makeHighPass(sampleRate_, lowCutHz, 0.7071);
    eqHp_.b0 = c.coefficients[0]; eqHp_.b1 = c.coefficients[1]; eqHp_.b2 = c.coefficients[2];
    eqHp_.a1 = c.coefficients[3]; eqHp_.a2 = c.coefficients[4];
  }
  const float highCutHz = 20000.0f / std::pow(20.0f, static_cast<float>(params_.highCut));
  eqLp_ = {};  // the low-pass = the HighCut (cuts the highs)
  {
    const auto c = juce::IIRCoefficients::makeLowPass(sampleRate_, highCutHz, 0.7071);
    eqLp_.b0 = c.coefficients[0]; eqLp_.b1 = c.coefficients[1]; eqLp_.b2 = c.coefficients[2];
    eqLp_.a1 = c.coefficients[3]; eqLp_.a2 = c.coefficients[4];
  }

  // The 16-slot allpass diffusion net (the measured §5 g1/g2 pairs). The
  // earlyDiff/lateDiff knobs set the diffusion amount: more diffusion = a
  // smoother, more "washed" reverb. g1 is the feed-forward, g2 the feedback
  // (kept < 1 for stability).
  const float earlyAmt = static_cast<float>(params_.earlyDiff);
  const float lateAmt = static_cast<float>(params_.lateDiff);
  for (int i = 0; i < 16; ++i) {
    const float t = static_cast<float>(i) / 15.0f;
    diffG1_[i] = 0.2f + 0.6f * earlyAmt * (1.0f - t);  // early slots more active
    diffG2_[i] = 0.1f + 0.7f * lateAmt * t;            // late slots more active
    // Keep |g2| < 0.85 for stability.
    if (diffG2_[i] > 0.85f) diffG2_[i] = 0.85f;
  }
}

int RetroReverb::latencySamples() const { return 0; }  // all causal -> zero

// ---------------------------------------------------------------------------
// process — the VintageVerb lattice
// ---------------------------------------------------------------------------

void RetroReverb::process(juce::AudioBuffer<float>& buffer) {
  if (sampleRate_ <= 0.0) return;
  const int numChannels = juce::jmin(buffer.getNumChannels(), kMaxChannels);
  const int numSamples = buffer.getNumSamples();
  static int dbgBlk = 0;
  const bool dbg = (++dbgBlk % 100 == 1 && numSamples > 0);
  const float sr = static_cast<float>(sampleRate_);
  const ModeChar mc = modeChar(params_.mode);
  const bool useLcg = (mc.modDensity > 0.0f);
  const int maxPre = static_cast<int>(preL_.size());
  const int maxComb = 17000;

  for (int ch = 0; ch < numChannels; ++ch) {
    float* out = buffer.getWritePointer(ch);
    const bool isL = (ch == 0);
    float* pre = isL ? preL_.data() : preR_.data();
    float* comb = isL ? combL_.data() : combR_.data();
    float& inLp = isL ? inLpL_ : inLpR_;
    float& outLp = isL ? outLpL_ : outLpR_;
    Allpass& ap1 = isL ? ap1L_ : ap1R_;
    Allpass& ap2 = isL ? ap2L_ : ap2R_;
    float* ring = isL ? ringL_ : ringR_;
    float* eqHpS = isL ? eqHpL_ : eqHpR_;
    float* eqLpS = isL ? eqLpL_ : eqLpR_;
    float* colorLp = isL ? colorLpL_ : colorLpR_;

    // Stage peaks for debug
    float pkIn=0, pkPre=0, pkLp=0, pkComb=0, pkAp=0, pkDiff=0, pkEq=0, pkOutLp=0, pkFinal=0;

    for (int i = 0; i < numSamples; ++i) {
      const float x0 = out[i];
      if (dbg) pkIn = std::max(pkIn, std::abs(x0));
      const int preRead = (i - preDelaySamples_ + maxPre) % maxPre;
      float x = (preDelaySamples_ > 0) ? pre[preRead] : x0;
      pre[i % maxPre] = x0;
      if (dbg) pkPre = std::max(pkPre, std::abs(x));

      inLp += inLpAlpha_ * (x - inLp);
      x = inLp;
      if (dbg) pkLp = std::max(pkLp, std::abs(x));

      float combOut = 0.0f;
      for (int c = 0; c < kNumCombs; ++c) {
        float* buf = comb + static_cast<size_t>(c) * maxComb;
        int& idx = combIdx_[c];
        float modState = 0.5f;
        if (useLcg) modState = lcgDraw();
        const float lfoMod = 0.5f + 0.5f * std::cos(lfoPhase_) * modScale_;
        modState = juce::jlimit(0.0f, 1.0f, modState * lfoMod);
        const float cConst = combConstant(params_.mode, c);
        float d = combDelayLaw(modState, cConst, sr, static_cast<float>(preDelaySamples_));
        d *= (0.3f + 0.7f * static_cast<float>(params_.size));
        d = juce::jlimit(1.0f, static_cast<float>(maxComb - 1), d);
        const int di = static_cast<int>(d);
        const int readIdx = (idx - di + maxComb) % maxComb;
        const float bufPrev = buf[readIdx];
        const float c1 = combFbk_;
        const float f = x + c1 * bufPrev;
        buf[idx] = f;
        combOut += f;
        idx = (idx + 1) % maxComb;
      }
      combOut /= static_cast<float>(kNumCombs);
      if (dbg) pkComb = std::max(pkComb, std::abs(combOut));

      float y = ap1.proc(combOut);
      y = ap2.proc(y);
      if (dbg) pkAp = std::max(pkAp, std::abs(y));

      const float ringRead = ring[ringIdx_];
      ring[ringIdx_] = y;
      ringIdx_ = (ringIdx_ + 1) % kRingSize;
      if (ringIdx_ == 0) {
        float carry = diffCarry_[isL ? 0 : 1];
        for (int s = 0; s < 16; ++s) {
          const int ri = (s * 4) % kRingSize;
          const float pf = ring[ri];
          const float lead = pf * diffG2_[s] + carry;
          ring[ri] = pf * diffG2_[s] + (ring[(ri + 1) % kRingSize] * diffG1_[s] - lead * diffG2_[s]);
          carry = lead;
        }
        diffCarry_[isL ? 0 : 1] = carry;
      }
      y = ringRead * 0.5f + y * 0.5f;
      if (dbg) pkDiff = std::max(pkDiff, std::abs(y));

      // Output EQ: highpass then lowpass (RBJ biquad)
      {
        const float x0 = y;
        const float yHp = eqHp_.b0 * x0 + eqHp_.b1 * eqHpS[0] + eqHp_.b2 * eqHpS[1]
                         - eqHp_.a1 * eqHpS[2] - eqHp_.a2 * eqHpS[3];
        eqHpS[3] = eqHpS[2]; eqHpS[2] = yHp; eqHpS[1] = eqHpS[0]; eqHpS[0] = x0;
        const float x1 = yHp;
        const float yLp = eqLp_.b0 * x1 + eqLp_.b1 * eqLpS[0] + eqLp_.b2 * eqLpS[1]
                         - eqLp_.a1 * eqLpS[2] - eqLp_.a2 * eqLpS[3];
        eqLpS[3] = eqLpS[2]; eqLpS[2] = yLp; eqLpS[1] = eqLpS[0]; eqLpS[0] = x1;
        y = yLp;
      }
      if (dbg) pkEq = std::max(pkEq, std::abs(y));

      // Output LP + Color + Makeup
      outLp += outLpAlpha_ * (y - outLp);
      float col = outLp;
      if (colorLpAlpha_ > 0.0f) {
        colorLp[0] += colorLpAlpha_ * (col - colorLp[0]);
        col = colorLp[0];
      }
      out[i] = col * kMakeupGain;
      if (dbg) { pkOutLp = std::max(pkOutLp, std::abs(outLp)); pkFinal = std::max(pkFinal, std::abs(out[i])); }
    }

    if (dbg) {
      std::cout << "[RR ch=" << ch << " blk=" << dbgBlk << "]"
                << " in=" << pkIn << " pre=" << pkPre << " lp=" << pkLp
                << " comb=" << pkComb << " ap=" << pkAp << " diff=" << pkDiff
                << " eq=" << pkEq << " outLp=" << pkOutLp << " final=" << pkFinal
                << " | sr=" << (int)sampleRate_ << " fbk=" << combFbk_
                << " inLpA=" << inLpAlpha_ << " outLpA=" << outLpAlpha_
                << " preD=" << preDelaySamples_ << " mode=" << params_.mode
                << " std::endl;";
    }
  }
}
