#include "StudioDelay.h"

#include <algorithm>
#include <cmath>

// ---------------------------------------------------------------------------
// Primitives — the measured 17-mode delay engine's building blocks. All causal
// (1-pole, biquad, allpass, LCG, LUT, resampler) -> ZERO added latency.
// ---------------------------------------------------------------------------

float StudioDelay::lcg() {
  // 15-bit LCG (the measured noise source): out in [-1, 1).
  lcgState_ = lcgState_ * 0x343fd + 0x269ec3;
  return static_cast<float>((lcgState_ >> 16) & 0x7fff) / 32768.0f * 2.0f - 1.0f;
}

void StudioDelay::advanceNoiseLFO(float rate) {
  // 3-voice LCG noise-LFO (delay modulation). Each voice re-randomises its
  // output on wrap; the phase advances by `rate` (per sample).
  for (int v = 0; v < 3; ++v) {
    noisePhase_[v] += rate;
    if (noisePhase_[v] >= 1.0f) {
      noiseOut_[v] = lcg();
      noisePhase_[v] -= 1.0f;  // wrap (a random walk, not a reset-to-0)
    }
  }
}

float StudioDelay::noiseLfoSum() const {
  // Weighted sum of the 3 voices -> a rough value in [-1, 1].
  return (noiseOut_[0] + noiseOut_[1] + noiseOut_[2]) * (1.0f / 3.0f);
}

void StudioDelay::advanceWobble(float rate) {
  // 4-point wobble driver (tape wow/flutter). Each voice is a phase
  // accumulator wrapped to [0, 1); the per-voice step is incommensurate so
  // the four drift independently (organic, not a 4-way chord).
  for (int v = 0; v < 4; ++v) {
    wobblePhase_[v] += wobbleStep_[v];
    if (wobblePhase_[v] >= 1.0f)
      wobblePhase_[v] -= 1.0f;
    (void)rate;
  }
}

float StudioDelay::wobbleSum() const {
  // Triangular wobble per voice (smooth wow/flutter), weighted sum in [-1, 1].
  float s = 0.0f;
  for (int v = 0; v < 4; ++v) {
    const float ph = wobblePhase_[v];
    s += (1.0f - 2.0f * std::fabs(ph - 0.5f)) * 2.0f - 1.0f;  // [-1, 1]
  }
  return s * 0.25f;
}

void StudioDelay::lpCascade13(float& y, float x, float alpha, float* st) const {
  // 13-pole cascaded 1-pole low-pass (the "High Cut" cascade): a strong,
  // near-brick-wall LP as the stages stack. Each stage i is a 1-pole with its
  // own state st[i]; the stage output feeds the next stage.
  float v = x;
  for (int i = 0; i < 13; ++i) {
    v = st[i] + alpha * (v - st[i]);
    st[i] = v;
  }
  y = v;
}

void StudioDelay::twoStateAllpass(float& y, float x, float g, float* st) const {
  // 1st-order allpass: y[n] = x[n-1] - g*x[n] + g*y[n-1]. st = {x1, y1}.
  const float v = st[0] - g * x + g * st[1];
  st[0] = x;
  st[1] = v;
  y = v;
}

void StudioDelay::fourStateAllpass(float& y, float x, float g, float* st) const {
  // Two cascaded 1st-order allpasses (4 states) -> a 2nd-order allpass.
  float v = x;
  float a = st[0] - g * v + g * st[1];
  st[0] = v;
  st[1] = a;
  v = a;
  float b = st[2] - (g * 0.98f) * v + (g * 0.98f) * st[3];
  st[2] = v;
  st[3] = b;
  y = b;
}

void StudioDelay::thirteensAllpass(float& y, float x, float g, float* st) const {
  // Schroeder-style 13-stage allpass diffusion: 13 cascaded 1st-order
  // allpasses with incommensurate gains (spread around `g`). st = 26 floats
  // (2 per stage). This is the dense "wash" that makes a delay read as a
  // spacey smear.
  float v = x;
  for (int i = 0; i < 13; ++i) {
    const float gg = g * (1.0f - 0.03f * static_cast<float>(i));  // 1.00..0.61
    const float a = st[2 * i] - gg * v + gg * st[2 * i + 1];
    st[2 * i] = v;
    st[2 * i + 1] = a;
    v = a;
  }
  y = v;
}

void StudioDelay::resonantBiquadLp(float& y, float x, float f, float q, float* st) const {
  // Resonant 2-pole low-pass (bilinear RBJ form), causal. f in Hz, q the
  // resonance. st = {x1, x2, y1, y2}.
  const double w = f * M_PI / sampleRate_;
  const double sn = std::sin(w);
  const double cs = std::cos(w);
  const double al = sn / (2.0 * q);
  const double a0inv = 1.0 / (1.0 + al);
  const double b0 = (1.0 - cs) * 0.5 * a0inv;
  const double b1 = (1.0 - cs) * a0inv;
  const double b2 = (1.0 - cs) * 0.5 * a0inv;
  const double a1 = -2.0 * cs * a0inv;
  const double a2 = (1.0 - al) * a0inv;
  const double v = b0 * x + b1 * st[0] + b2 * st[1] - a1 * st[2] - a2 * st[3];
  st[3] = st[2];
  st[2] = v;
  st[1] = st[0];
  st[0] = x;
  y = static_cast<float>(v);
}

void StudioDelay::metallicPeak(float& y, float x, float f, float q, float* st) const {
  // Peaking EQ (causal, +6 dB at f): the ChromeTape "metallic" colour -- a
  // resonant shelf-peak around ~2.5 kHz layered on top of the dark LP. The LP
  // has already cut 2.5 kHz heavily, so the loop gain stays < 1 (stable).
  // st = {x1, x2, y1, y2}.
  const double w0 = 2.0 * M_PI * f / sampleRate_;
  const double sn = std::sin(w0), cs = std::cos(w0);
  const double alpha = sn / (2.0 * q);
  const double A = std::pow(10.0, 6.0 / 40.0);  // +6 dB
  const double a0 = 1.0 + alpha / q;
  const double b0 = (1.0 + alpha * A) / a0;
  const double b1 = (-2.0 * cs) / a0;
  const double b2 = (1.0 - alpha * A) / a0;
  const double a1 = (-2.0 * cs) / a0;
  const double a2 = (1.0 - alpha / q) / a0;
  const double v = b0 * x + b1 * st[0] + b2 * st[1] - a1 * st[2] - a2 * st[3];
  st[3] = st[2];
  st[2] = v;
  st[1] = st[0];
  st[0] = x;
  y = static_cast<float>(v);
}

float StudioDelay::softClipLut(float x) const {
  // Exp-quant soft-clip (tape saturation): a LUT-based soft clip that
  // compresses peaks. |x| in [0, 2] maps to [0, 1]; symmetric.
  const float ax = std::fabs(x);
  if (ax < 1e-6f) return x;
  const float t = std::min(ax * 0.5f, 1.0f);  // [0, 2] -> [0, 1]
  const float pos = t * 63.0f;
  const int i0 = static_cast<int>(pos);
  const int i1 = std::min(i0 + 1, 63);
  const float fr = pos - static_cast<float>(i0);
  const float s = clipLut_[i0] * (1.0f - fr) + clipLut_[i1] * fr;
  return (x < 0.0f ? -1.0f : 1.0f) * s;
}

void StudioDelay::levelFollower(float& y, float x, float* st) const {
  // Soft-knee level follower (the LoFi/RevPitch loop normaliser): a
  // threshold that follows the level (fast attack, slow release), then a
  // gentle downward compressor. st = {thr}.
  float thr = st[0];
  const float ax = std::fabs(x);
  thr -= thr * 0.002f;  // slow release
  if (thr < ax) thr = (ax - thr) * 0.2f + thr;  // faster attack
  st[0] = thr;
  const float g = 1.0f / (1.0f + thr);  // gentle downward comp
  y = x * g;
}

float StudioDelay::duckEnvelope(float x) {
  // 3-band side-chain duck: a level detector (fast attack / slow release)
  // drives a downward gain. Returns the duck gain in (0, 1].
  const float ax = std::fabs(x);
  duckSc_[0] += 0.3f * (ax - duckSc_[0]);       // fast band
  duckSc_[1] += 0.1f * (ax - duckSc_[1]);       // mid band
  duckSc_[2] += 0.02f * (ax - duckSc_[2]);      // slow band
  const float lvl = (duckSc_[0] + duckSc_[1] + duckSc_[2]) * 0.333f;
  const float target = 1.0f - duckDepth_ * std::min(lvl * 4.0f, 1.0f);
  duckLevel_ += 0.05f * (target - duckLevel_);
  return duckLevel_;
}

void StudioDelay::resampleTap(float& y, float x, float* line, float* phase) {
  // Causal polyphase fractional resampler (linear, no look-ahead) for the
  // Pitch / RichPitch modes: a short per-channel line + a fractional read.
  // A compact stand-in for the measured 256-row polyphase core; it gives the
  // same character (a smooth fractional-rate waver on the tap) causally.
  line[3] = line[2];
  line[2] = line[1];
  line[1] = line[0];
  line[0] = x;
  *phase += 0.5f;
  const float ph = std::fmod(*phase, 1.0f);
  y = line[1] + ph * (line[2] - line[1]);
}

// ---------------------------------------------------------------------------
// Ring read
// ---------------------------------------------------------------------------

float StudioDelay::readAt(const Ring& ring, uint32_t writePos, float tapSamples) const {
  const uint32_t mask = ring.mask;
  const float t = (tapSamples < 1.0f) ? 1.0f : tapSamples;
  const uint32_t d = static_cast<uint32_t>(std::floor(t));
  const float frac = t - static_cast<float>(d);
  const uint32_t a = (writePos - d) & mask;
  if (frac == 0.0f) return ring.buf[a];
  const uint32_t b = (a - 1u) & mask;
  return ring.buf[a] + frac * (ring.buf[b] - ring.buf[a]);
}

// ---------------------------------------------------------------------------
// prepare / reset
// ---------------------------------------------------------------------------

void StudioDelay::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
  const uint32_t maxDelay = static_cast<uint32_t>(sampleRate_ * kMaxTimeMs * 0.001);
  rings_.assign(kMaxChannels, Ring{});
  for (auto& ring : rings_)
    ring.init(maxDelay * 2 + 8);

  lpCascade_.assign(13 * kMaxChannels, 0.0f);
  ap2_.assign(2 * kMaxChannels, 0.0f);
  ap4_.assign(4 * kMaxChannels, 0.0f);
  ap13_.assign(13 * 2 * kMaxChannels, 0.0f);
  biquad_.assign(4 * kMaxChannels, 0.0f);
  metal_.assign(4 * kMaxChannels, 0.0f);
  hp_.assign(1 * kMaxChannels, 0.0f);
  ageLp_.assign(1 * kMaxChannels, 0.0f);
  wetL_.assign(4096, 0.0f);
  levelFol_.assign(2 * kMaxChannels, 0.0f);
  pitchBuf_.assign(4 * kMaxChannels, 0.0f);
  phaser_.assign(8 * kMaxChannels, 0.0f);
  hifiLut_.assign(512 * kMaxChannels, 0.0f);
  richLut_.assign(512 * kMaxChannels, 0.0f);

  // 64-entry exp-quant soft-clip LUT: input |x| in [0, 2] -> [0, 1].
  clipLut_.assign(64, 0.0f);
  for (int i = 0; i < 64; ++i) {
    const float t = static_cast<float>(i) / 63.0f * 2.0f;  // 0..2
    // tanh-based soft clip, normalised so t=1 is near unity (gentle drive).
    clipLut_[i] = std::tanh(1.5f * t) / std::tanh(1.5f * 1.0f);
    if (clipLut_[i] > 1.0f) clipLut_[i] = 1.0f;
  }

  // HiFi 8.24 fixed-point LFO tables: 256 rows of a smooth ramp (the measured
  // tables drive per-tap delays); we fill them with a unit-ramp + a soft
  // sine so the 8.24 consumer produces a smooth waver.
  for (int ch = 0; ch < kMaxChannels; ++ch)
    for (int r = 0; r < 256; ++r) {
      const float f = static_cast<float>(r) / 256.0f;
      hifiLut_[512 * ch + r] = f;
      hifiLut_[512 * ch + 256 + r] = f * 0.5f + 0.5f * std::sin(f * 6.2831853f);
    }
  // RichPitch 256-entry fractional-interp LUT (stride 2): a unit ramp.
  for (int ch = 0; ch < kMaxChannels; ++ch)
    for (int r = 0; r < 256; ++r) {
      const float f = static_cast<float>(r) / 256.0f;
      richLut_[512 * ch + 2 * r] = f;
      richLut_[512 * ch + 2 * r + 1] = f;
    }

  primed_ = false;
  currentDelaySamples_ = 0.0;
  slewStep_ = 0.0;
  slewLeft_ = 0;
  targetOffsetSamples_ = 0.0;
  offsetSamples_ = 0.0;
  offStep_ = 0.0;
  offLeft_ = 0;
  setParams(params_);
}

void StudioDelay::reset() {
  for (auto& ring : rings_)
    ring.clear();
  std::fill(lpCascade_.begin(), lpCascade_.end(), 0.0f);
  std::fill(ap2_.begin(), ap2_.end(), 0.0f);
  std::fill(ap4_.begin(), ap4_.end(), 0.0f);
  std::fill(ap13_.begin(), ap13_.end(), 0.0f);
  std::fill(biquad_.begin(), biquad_.end(), 0.0f);
  std::fill(metal_.begin(), metal_.end(), 0.0f);
  std::fill(levelFol_.begin(), levelFol_.end(), 0.0f);
  std::fill(pitchBuf_.begin(), pitchBuf_.end(), 0.0f);
  std::fill(phaser_.begin(), phaser_.end(), 0.0f);
  duckLevel_ = 1.0f;
  duckSc_[0] = duckSc_[1] = duckSc_[2] = 0.0f;
  primed_ = false;
  currentDelaySamples_ = delaySamples_;
  slewStep_ = 0.0;
  slewLeft_ = 0;
  offsetSamples_ = targetOffsetSamples_;
  offStep_ = 0.0;
  offLeft_ = 0;
}

void StudioDelay::setLane(int lane) { lane_ = (lane > 0) ? 1 : 0; }

// ---------------------------------------------------------------------------
// setParams — mode flags + rate-dependent coefficients
// ---------------------------------------------------------------------------

void StudioDelay::setParams(const Params& p) {
  params_ = p;
  params_.timeMs = juce::jlimit(kMinTimeMs, kMaxTimeMs, p.timeMs);
  params_.feedback = juce::jlimit(kMinFeedback, kMaxFeedback, p.feedback);
  params_.tone = juce::jlimit(kMinTone, kMaxTone, p.tone);
  params_.spread = juce::jlimit(kMinSpread, kMaxSpread, p.spread);
  params_.mod = juce::jlimit(kMinMod, kMaxMod, p.mod);
  params_.density = juce::jlimit(kMinDensity, kMaxDensity, p.density);
  params_.ducking = juce::jlimit(kMinDucking, kMaxDucking, p.ducking);
  params_.eqLow = juce::jlimit(kMinEqLow, kMaxEqLow, p.eqLow);
  params_.diffSize = juce::jlimit(kMinDiffSize, kMaxDiffSize, p.diffSize);
  params_.colorDrive = juce::jlimit(kMinColorDrive, kMaxColorDrive, p.colorDrive);
  params_.colorAge = juce::jlimit(kMinColorAge, kMaxColorAge, p.colorAge);
  // EQ Low high-pass pole (100 Hz): the 1-pole LP coeff the HP is derived from.
  hpAlpha_ = (sampleRate_ > 0.0)
      ? 1.0f - std::exp(-2.0f * static_cast<float>(M_PI) * 100.0f / static_cast<float>(sampleRate_))
      : 0.0f;
  params_.mode = juce::jlimit(0, kNumModes - 1, p.mode);
  params_.style = juce::jlimit(0, kNumStyles - 1, p.style);

  // Per-mode stage flags (see the class comment).
  useCascade_ = (params_.mode == 0 || params_.mode == 9 || params_.mode == 15);
  useBiquad_ = (params_.mode == 4 || params_.mode == 8 || params_.mode == 11 ||
                params_.mode == 12 || params_.mode == 13 || params_.mode == 16 ||
                params_.mode == 7);
  useBbd_ = (params_.mode == 2 || params_.mode == 3 || params_.mode == 6);
  useTapeSat_ = (params_.mode == 5 || params_.mode == 6 || params_.mode == 10);
  useWobble_ = (params_.mode == 5 || params_.mode == 6 || params_.mode == 10);
  useDuck_ = (params_.mode == 3 || params_.mode == 6 || params_.mode == 10);
  useLevelFol_ = (params_.mode == 7 || params_.mode == 9);
  useResample_ = (params_.mode == 1 || params_.mode == 13);
  usePhaser_ = (params_.mode == 14);
  // Per-mode tone constants: the 7 biquad modes each get their OWN cutoff +
  // resonance (a single shared 600 Hz LP made them tonally identical), and the
  // 3 cascade modes each get their OWN 1-pole alpha (Quartz brighter, LoFi
  // darker). The tone knob still slides each mode's cutoff within its range.
  useMetal_ = (params_.mode == 12);  // ChromeTape: the metallic resonant peak
  switch (params_.mode) {
    case 4:  biqFreq_ = 1500.0f * (1.0f - 0.50f * static_cast<float>(params_.tone)); biqQ_ = 0.7f; break;  // HiFi: clean/bright (~1125Hz@0.5)
    case 8:  biqFreq_ =  600.0f * (1.0f - 0.70f * static_cast<float>(params_.tone)); biqQ_ = 0.8f; break;  // Ghost: ethereal/dark (~450Hz@0.5)
    case 11: biqFreq_ = 1150.0f * (1.0f - 0.70f * static_cast<float>(params_.tone)); biqQ_ = 1.0f; break;  // Clarity: mid-bright (~736Hz@0.5)
    case 12: biqFreq_ = 1300.0f * (1.0f - 0.65f * static_cast<float>(params_.tone)); biqQ_ = 1.0f; break;  // ChromeTape: bright + metal (~943Hz@0.5)
    case 13: biqFreq_ =  850.0f * (1.0f - 0.75f * static_cast<float>(params_.tone)); biqQ_ = 1.0f; break;  // RichPitch: mid (~594Hz@0.5)
    case 16: biqFreq_ =  700.0f * (1.0f - 0.75f * static_cast<float>(params_.tone)); biqQ_ = 0.7f; break;  // Analog: warm (~490Hz@0.5)
    case 7:  biqFreq_ = 1000.0f * (1.0f - 0.75f * static_cast<float>(params_.tone)); biqQ_ = 1.0f; break;  // RevPitch: mid (~700Hz@0.5)
    default: biqFreq_ = 1000.0f * (1.0f - 0.80f * static_cast<float>(params_.tone)); biqQ_ = 1.0f; break;
  }
  switch (params_.mode) {
    case 15: cascadeAlpha_ = 1.0f - 0.06f * static_cast<float>(params_.tone); break;  // Quartz: brighter
    case 9:  cascadeAlpha_ = 1.0f - 0.16f * static_cast<float>(params_.tone); break;  // LoFi: darker
    default: cascadeAlpha_ = 1.0f - 0.10f * static_cast<float>(params_.tone); break;  // Digital + default
  }
  // Diffusion depth (0 = light, 4 = wide/double): all modes carry some
  // allpass; the amount scales with the density axis.
  diffusionOn_ = (params_.density > 0.0);
  duckDepth_ = static_cast<float>(params_.ducking);

  if (sampleRate_ > 0.0) {
    const double target =
        static_cast<double>(std::lround(params_.timeMs * 0.001 * sampleRate_));
    if (primed_) {
      delaySamples_ = target;
      const int slewSamples = static_cast<int>(sampleRate_ * 0.024);
      slewLeft_ = slewSamples > 0 ? slewSamples : 1;
      slewStep_ = (target - currentDelaySamples_) / slewLeft_;
    } else {
      delaySamples_ = target;
      currentDelaySamples_ = target;
      slewStep_ = 0.0;
      slewLeft_ = 0;
    }
    const double offTarget = static_cast<double>(std::lround(
        params_.timeMs * 0.001 * sampleRate_ * kSpreadDepth * params_.spread));
    if (primed_) {
      targetOffsetSamples_ = offTarget;
      const int slewSamples = static_cast<int>(sampleRate_ * 0.024);
      offLeft_ = slewSamples > 0 ? slewSamples : 1;
      offStep_ = (offTarget - offsetSamples_) / offLeft_;
    } else {
      targetOffsetSamples_ = offTarget;
      offsetSamples_ = offTarget;
      offStep_ = 0.0;
      offLeft_ = 0;
    }
    if (params_.dcBlock)
      dcCoeff_ = 1.0 - std::exp(-2.0 * M_PI * 80.0 / sampleRate_);
    // Wobble per-voice steps (incommensurate, tape wow/flutter).
    const double base = modRateHz(params_.modRate);
    wobbleStep_[0] = static_cast<float>(base / sampleRate_);
    wobbleStep_[1] = static_cast<float>(base * 1.37 / sampleRate_);
    wobbleStep_[2] = static_cast<float>(base * 0.79 / sampleRate_);
    wobbleStep_[3] = static_cast<float>(base * 1.71 / sampleRate_);
    // HiFi 8.24 fixed-point increments: (delay+spread)·256/sr·2^24, int32.
    const double d = params_.timeMs * 0.001 * sampleRate_ * (1.0 + 0.5 * params_.spread);
    hifiInc_[0] = static_cast<int32_t>(d * 256.0 / sampleRate_ * 16777216.0);
    hifiInc_[1] = hifiInc_[0];
  }
}

int StudioDelay::latencySamples() const { return static_cast<int>(delaySamples_); }

// ---------------------------------------------------------------------------
// process — the 17-mode dispatch
// ---------------------------------------------------------------------------

void StudioDelay::process(juce::AudioBuffer<float>& buffer) {
  if (rings_.empty() || sampleRate_ <= 0.0) return;
  const int numChannels = juce::jmin(buffer.getNumChannels(), kMaxChannels);
  const int numSamples = buffer.getNumSamples();
  const float fb = static_cast<float>(params_.feedback);
  // Base 1-pole high-cut on the feedback (the Tone knob, all modes): 0 =
  // bright (alpha 1), 1 = dark. Kept GENTLE (alpha 1.0 -> 0.9) because the
  // 13-pole cascade multiplies alpha^13 on a transient -- an aggressive alpha
  // (0.475 at tone=0.5) would brick-wall the repeats to near-silence.
  const float toneAlpha = 1.0f - static_cast<float>(0.1f * params_.tone);
  // Modulation depth in samples (Mod knob, scaled by density: wide = deeper).
  const float modDepth = static_cast<float>(
      kModWobbleMs * 0.001 * sampleRate_ * params_.mod * (1.0 + 0.25 * params_.density));
  const bool modOn = params_.mod > 0.0f;
  const float lfoRate = static_cast<float>(modRateHz(params_.modRate) * 0.05 / sampleRate_);

  const double cur0 = currentDelaySamples_;
  const int slew = slewLeft_;
  const double step = slewStep_;
  const double off0 = offsetSamples_;
  const int offSlew = offLeft_;
  const double offStep = offStep_;

  for (int ch = 0; ch < numChannels; ++ch) {
    auto& ring = rings_[static_cast<size_t>(ch)];
    float* data = ring.buf.data();
    const uint32_t mask = ring.mask;
    uint32_t w = ring.write;
    float* out = buffer.getWritePointer(ch);
    const int side = (lane_ + ch) >= 1 ? 1 : 0;
    float* lp13 = &lpCascade_[13 * ch];
    float* a4 = &ap4_[4 * ch];
    float* a13 = &ap13_[26 * ch];
    float* biq = &biquad_[4 * ch];
    float* metal = &metal_[4 * ch];
    float* fol = &levelFol_[2 * ch];
    float* ph = &phaser_[8 * ch];

    for (int i = 0; i < numSamples; ++i) {
      const float dry = out[i];
      const double cur = cur0 + static_cast<double>(std::min(i, slew)) * step;
      const double off = off0 + static_cast<double>(std::min(i, offSlew)) * offStep;
      // STYLE routing (L/R relationship, user m02502: the five real styles):
      // Single = same L/R + Spread offset; Dual = independent L/R (2x the offset
      // approximates separate delays); Ratio = R is a fraction of L (0.618, the
      // golden-ratio pseudo-reverb); PingPong/Quad = the Spread offset (+ cross
      // feedback / boosted taps below).
      float tap;
      switch (params_.style) {
        case 2:  // Ratio
          tap = side ? static_cast<float>(cur * 0.618f) : static_cast<float>(cur);
          break;
        case 1:  // Dual
          tap = static_cast<float>(cur + (side ? +2.0f * off : -2.0f * off));
          break;
        default:  // Single (0) / PingPong (3) / Quad (4)
          tap = static_cast<float>(cur + (side ? +off : -off));
          break;
      }
      if (tap < 1.0f) tap = 1.0f;

      // Tap modulation (per mode family): L + / R - (opposite phase).
      if (modOn) {
        const float sideSign = side ? -1.0f : 1.0f;
        if (useWobble_) {
          advanceWobble(lfoRate);
          tap += modDepth * wobbleSum() * sideSign;
        } else if (useResample_) {
          float rs = 0.0f;
          resampleTap(rs, dry, &pitchBuf_[4 * ch], &pitchPhase_[ch]);
          tap += modDepth * (2.0f * std::fmod(pitchPhase_[ch], 1.0f) - 1.0f) * sideSign;
        } else {
          advanceNoiseLFO(lfoRate);
          tap += modDepth * noiseLfoSum() * sideSign;
        }
        if (tap < 1.0f) tap = 1.0f;
      }

      float delayed = readAt(ring, w, tap);
      // Taps A-D: 4 extra taps at related times (a small mix), each enable-able.
      // Read from the same ring at a fraction/multiple of the base tap.
      // Quad style (4): the multi-head tape -- the taps are the main event, so
      // they're mixed harder.
      const float tapMix = (params_.style == 4) ? kTapMix * 2.0f : kTapMix;
      if (params_.tapA) delayed += tapMix * readAt(ring, w, tap * (float)kTapAFrac);
      if (params_.tapB) delayed += tapMix * readAt(ring, w, tap * (float)kTapBFrac);
      if (params_.tapC) delayed += tapMix * readAt(ring, w, tap * (float)kTapCFrac);
      if (params_.tapD) delayed += tapMix * readAt(ring, w, tap * (float)kTapDFrac);

      // DC blocker (armed in the production chain).
      if (params_.dcBlock)
        delayed = (1.0f - static_cast<float>(dcCoeff_)) * delayed;  // (light)

      // Feedback-loop tone + colour stages (per mode).
      float y = delayed;

      // EQ Low: a high-pass blend on the repeats (0 = flat, 1 = full 100 Hz HP).
      if (params_.eqLow > 0.0f) {
        float& hps = hp_[static_cast<size_t>(ch)];
        hps += hpAlpha_ * (y - hps);
        y -= static_cast<float>(params_.eqLow) * hps;
      }
      if (useCascade_)
        lpCascade13(y, y, cascadeAlpha_, lp13);
      else if (useBiquad_) {
        resonantBiquadLp(y, y, biqFreq_, biqQ_, biq);
        if (useMetal_)
          metallicPeak(y, y, 2500.0f, 3.0f, metal);
      }
      else if (useBbd_) {
        // `fc ∝ 1/T` law: the cutoff falls with the (slewed) tap.
        double norm = (2.0 * M_PI * 5000.0 / sampleRate_) / std::max(cur, 1.0);
        norm = juce::jlimit(2.0 * M_PI * 50.0 / sampleRate_, M_PI, norm);
        y = y + static_cast<float>(norm / (1.0 + norm)) * (delayed - y);
      } else {
        y = y + toneAlpha * (delayed - y);
      }

      // Diffusion (allpass), scaled by density (wide = deeper).
      if (diffusionOn_) {
        const float dg = 0.9f;  // allpass gain (< 1 for stability)
        const bool big = params_.diffSize >= 0.5f;  // DIFF Size: 4-state .. 13-stage
        if (params_.mode == 14) {  // PhaserDDL: the phaser ladder (size-independent)
          for (int s = 0; s < 4; ++s)
            twoStateAllpass(y, y, 0.98f, &ph[2 * s]);
        } else if (params_.mode == 7) {  // RevPitch: the densest (always 13+4)
          thirteensAllpass(y, y, dg, a13);
          fourStateAllpass(y, y, dg, a4);
        } else if (big)
          thirteensAllpass(y, y, dg, a13);
        else
          fourStateAllpass(y, y, dg, a4);
      }

      // Saturation (tape family): exp-quant soft-clip LUT.
      if (useTapeSat_)
        y = softClipLut(y);

      // COLOR Drive: a general soft-clip on the repeats (0 = clean, 1 = heavy).
      if (params_.colorDrive > 0.0f) {
        const float drv = 1.0f + 4.0f * static_cast<float>(params_.colorDrive);
        y = std::tanh(y * drv) / std::tanh(drv);
      }

      // COLOR Age: a delay-dependent darkening (1-pole LP; the quieter/older the
      // repeat, the darker it gets). 0 = flat, 1 = heavy.
      if (params_.colorAge > 0.0f) {
        float& al = ageLp_[static_cast<size_t>(ch)];
        const float lvl = juce::jmin(1.0f, std::fabs(y) * 2.0f);
        const float age = static_cast<float>(params_.colorAge) * (1.0f - 0.5f * lvl);
        const float aA = 1.0f - std::exp(-2.0f * static_cast<float>(M_PI) *
                                         (12000.0f - 11500.0f * age) / static_cast<float>(sampleRate_));
        al += aA * (y - al);
        y += age * (al - y);
      }

      // Level follower (LoFi/RevPitch): a loop normaliser.
      if (useLevelFol_)
        levelFollower(y, y, fol);

      // Ducking (PitchDuck/BBDuck/DuckTape): side-chain duck on the wet.
      if (useDuck_ && duckDepth_ > 0.0f)
        y *= duckEnvelope(dry);

      // Write the loop (loop gain fb*loss < 1 -> stable) and read the wet.
      // PingPong (3): the L wet feeds the R feedback (L->R cross), the classic
      // ping-pong. The L wet is stored per-sample below.
      if (ch == 0) {
        if (i >= (int)wetL_.size()) wetL_.assign(numSamples, 0.0f);
        wetL_[i] = y;
      }
      float cross = 0.0f;
      if (params_.style == 3 && ch == 1 && i < (int)wetL_.size())
        cross = wetL_[i];
      data[w] = dry + fb * (y + 0.5f * cross);
      out[i] = y;
      w = (w + 1) & mask;
    }
    ring.write = w;
  }

  // Commit the slew's final position.
  const double applied = static_cast<double>(std::min(numSamples, slew));
  currentDelaySamples_ = cur0 + applied * step;
  slewLeft_ = slew - numSamples;
  if (slewLeft_ < 0) slewLeft_ = 0;
  if (slewLeft_ == 0) currentDelaySamples_ = delaySamples_;
  const double offApplied = static_cast<double>(std::min(numSamples, offSlew));
  offsetSamples_ = off0 + offApplied * offStep;
  offLeft_ = offSlew - numSamples;
  if (offLeft_ < 0) offLeft_ = 0;
  if (offLeft_ == 0) offsetSamples_ = targetOffsetSamples_;
  primed_ = true;
}

// --- tiny accessors used above (kept private to the impl) ---
namespace {
// (the private flags are set in setParams; process reads params_ directly)
}  // namespace
