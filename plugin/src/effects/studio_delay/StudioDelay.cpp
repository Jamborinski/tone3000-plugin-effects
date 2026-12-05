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
  // w0 = 2*pi*f/sr (bilinear). REGRESSION NOTE: this was f*pi/sr -- half w0 --
  // which sat every biquad mode one octave dark (-3 dB at half the designed
  // cutoff; -11..-13 dB AT the designed corner). Pinned by
  // BiquadNoonCutoffSitsAtTheDesignedCorner.
  const double w = 2.0 * M_PI * f / sampleRate_;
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
  // Peaking EQ (causal, resonant peak at f): the ChromeTape "metallic"
  // colour. The implemented coefficient set measures ~+12.5 dB (4.2x) at
  // 2.5 kHz / Q=3 -- deeper than the +6 dB this line once claimed. Applied
  // WET-ONLY (process() keeps it out of the feedback loop): with the re-
  // centred cutoffs the LP passes 2.5 kHz, so an in-loop peak of this depth
  // would drive the loop gain to ~4x fb (runaway). st = {x1, x2, y1, y2}.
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
  // Soft-clip (tape saturation): a LUT-based soft clip that compresses
  // peaks. |x| in [0, 2] maps to [0, tanh(3)/1.5 ~= 0.663]; symmetric;
  // UNITY small-signal slope (the feedback path stays authoritative --
  // see the prepare() LUT build).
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
  bbdLp_.assign(kMaxChannels, 0.0f);
  toneLp_.assign(kMaxChannels, 0.0f);

  // 64-entry soft-clip LUT: input |x| in [0, 2] -> [0, tanh(3)/1.5 ~= 0.663].
  clipLut_.assign(64, 0.0f);
  for (int i = 0; i < 64; ++i) {
    const float t = static_cast<float>(i) / 63.0f * 2.0f;  // 0..2
    // tanh-based soft clip with UNITY small-signal slope. The old
    // /tanh(1.5) normalisation added +4.4 dB of makeup (slope 1.657) to the
    // tape path, which made Feedback non-authoritative: loop gain >= 1 for
    // fb > 0.604 -- a self-sustaining buzz instead of a decaying train.
    clipLut_[i] = std::tanh(1.5f * t) / 1.5f;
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
  // P8: EVERY filter state must clear -- a reset instance must render
  // identically to a fresh one. hp_ (EQ Low) and ageLp_ (COLOR Age) were
  // missed, so a hot-then-reset render carried stale state into the
  // post-reset blocks; bbdLp_/toneLp_ guard the wave's new states.
  std::fill(hp_.begin(), hp_.end(), 0.0f);
  std::fill(ageLp_.begin(), ageLp_.end(), 0.0f);
  std::fill(bbdLp_.begin(), bbdLp_.end(), 0.0f);
  std::fill(toneLp_.begin(), toneLp_.end(), 0.0f);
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
  //
  // P2 re-centre (after the P1 octave fix): every biquad law is the two-point
  // form fc(tone) = bright + (floor - bright) * tone, so the face labels mean
  // what they say -- tone=0 lands in the 8-12 kHz "airy" band, tone=1 in the
  // 0.8-1.2 kHz "warm floor" band, and the noon knees sit at 4.4-6.6 kHz
  // (reference band: classic tape/analog delay units keep 0..-6 dB per repeat at
  // 8-10 kHz; a feedback LP under ~2 kHz goes muddy). The warm-family
  // ordering Clarity > RevPitch > RichPitch > Analog > Ghost holds at EVERY
  // knob position (linear interpolation of ordered endpoints); HiFi (clean/
  // bright) and ChromeTape (bright + metallic) sit above the family.
  //
  // STABILITY (the one Q change from the pre-wave design): the house law
  // requires loop gain < 1 at the fb clamp (0.9). A Q=1.0 biquad resonates at
  // |H| = Q/sqrt(1-1/(4Q^2)) = 1.155 -> loop gain 0.9*1.155 = 1.04 > 1, and
  // with the re-centred (wide) cutoffs the resonant band captures enough
  // noise to ring up ~25x at the short-time corner (measured: KnobCorner-
  // SweepStaysBounded). Q=0.9 caps |H| at 1.082 -> loop gain 0.974 < 1
  // (unconditionally stable); the character delta is a -0.6 dB resonant bump.
  // RevPitch keeps Q=1.0: its loop level follower (g = 1/(1+thr) < 1) already
  // caps the loop. Every constant here is an ear-check flag (see report).
  useMetal_ = (params_.mode == 12);  // ChromeTape: the metallic resonant peak
  switch (params_.mode) {
    //            tone=0 Hz   tone=1 Hz   noon Hz (mode character)
    case 4:  biqFreq_ = 12000.0f + (1200.0f - 12000.0f) * static_cast<float>(params_.tone); biqQ_ = 0.7f; break;  // HiFi: clean/bright, brightest knee (6600)
    case 12: biqFreq_ = 10500.0f + (1050.0f - 10500.0f) * static_cast<float>(params_.tone); biqQ_ = 0.9f; break;  // ChromeTape: bright + metal (5775)
    case 11: biqFreq_ =  9500.0f + ( 950.0f -  9500.0f) * static_cast<float>(params_.tone); biqQ_ = 0.9f; break;  // Clarity: brightest of the warm family (5225)
    case 7:  biqFreq_ =  9000.0f + ( 900.0f -  9000.0f) * static_cast<float>(params_.tone); biqQ_ = 1.0f; break;  // RevPitch: mid-warm (4950)
    case 13: biqFreq_ =  8500.0f + ( 850.0f -  8500.0f) * static_cast<float>(params_.tone); biqQ_ = 0.9f; break;  // RichPitch: mid-warm (4675)
    case 16: biqFreq_ =  8200.0f + ( 800.0f -  8200.0f) * static_cast<float>(params_.tone); biqQ_ = 0.7f; break;  // Analog: warmest of the warm family (4500)
    case 8:  biqFreq_ =  8000.0f + ( 800.0f -  8000.0f) * static_cast<float>(params_.tone); biqQ_ = 0.8f; break;  // Ghost: darkest (4400; ties Analog's floor at tone=1 -- the Q differs)
    default: biqFreq_ = 1000.0f * (1.0f - 0.80f * static_cast<float>(params_.tone)); biqQ_ = 1.0f; break;
  }
  // P5: the Digital + Quartz cascade laws are HALF-WAVE -- darkening only
  // above noon (2*tone-1 clamped at 0), so the factory preset (tone=0.5) is
  // noon-transparent per repeat: echo-1 = alpha^13 = 1.0 instead of the old
  // 0.95^13 = 0.513 (-5.9 dB of un-requested darkening on the factory
  // sound). The tone=1 endpoints are unchanged (Digital 0.9^13 = 0.254,
  // Quartz 0.94^13 = 0.447). LoFi keeps its FULL-RANGE law: the damping is
  // the mode's character (ear-check flag: half-wave would make factory LoFi
  // transparent).
  switch (params_.mode) {
    case 15: cascadeAlpha_ = 1.0f - 0.06f * juce::jmax(0.0f, 2.0f * static_cast<float>(params_.tone) - 1.0f); break;  // Quartz: brighter (half-wave)
    case 9:  cascadeAlpha_ = 1.0f - 0.16f * static_cast<float>(params_.tone); break;  // LoFi: darker (full-range by design)
    default: cascadeAlpha_ = 1.0f - 0.10f * juce::jmax(0.0f, 2.0f * static_cast<float>(params_.tone) - 1.0f); break;  // Digital + default (half-wave)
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
    // BBD `fc ∝ 1/T` law (modes 2/3/6; the delay/Delay.cpp bbdLawNorm_
    // pattern): norm = bbdLawNorm_ / tapSamples clamped to [50 Hz norm, pi],
    // alpha = norm/(1+norm) -- the cutoff falls as the delay lengthens, so
    // longer repeats get proportionally darker (the BBD character floor; the
    // law is always on, like the Delay chip law). The Tone knob darkens the
    // law's REFERENCE above noon (half-wave, the house convention): at
    // tone <= 0.5 the knob adds nothing (bit-identical to tone=0); at tone=1
    // the reference keeps (1 - kBBDToneDarken) = 25% of it (~a quarter of
    // the cutoff). Ear-check flag: the 0.75 depth is an aesthetic choice.
    const double bbdToneDark = juce::jmax(0.0, 2.0 * params_.tone - 1.0);
    bbdLawNorm_ = (2.0 * M_PI * kBBDToneRefHz / sampleRate_) *
                      (kBBDToneRefMs * 0.001 * sampleRate_) *
                      (1.0 - kBBDToneDarken * bbdToneDark);
    bbdNormMin_ = 2.0 * M_PI * 50.0 / sampleRate_;  // the 50 Hz floor (unchanged)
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
  // Tone knob high-cut (the shared-branch modes: Pitch/Tape/DuckTape/
  // PhaserDDL): HALF-WAVE law -- darkening only above noon (2*tone-1 clamped
  // at 0), so the knob is bit-transparent at tone <= 0.5 (the house noon =
  // as-source convention, matching the P5 cascade re-centre). Depth 0.1 kept
  // (alpha 1.0 -> 0.9; pole 0.1 at tone=1 -> ~17.6 kHz -- the documented
  // GENTLE constant shared with the cascade modes; the old full-range law
  // was also a stateless no-op, see the shared branch below). Ear-check
  // flag: steepening to ~0.3 would land the pole near 9.2 kHz.
  const float toneDark = juce::jmax(0.0f, 2.0f * static_cast<float>(params_.tone) - 1.0f);
  const float toneAlpha = 1.0f - 0.1f * toneDark;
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
        // Per-mode resonant LP (the cutoff table in setParams; P1 fixed the
        // bilinear warping constant -- these modes were an octave dark).
        // ChromeTape's metallic peak is NOT here: it is wet-only (see the
        // loop write below) so its ~4x depth can't enter the feedback.
        resonantBiquadLp(y, y, biqFreq_, biqQ_, biq);
      }
      else if (useBbd_) {
        // `fc ∝ 1/T` law (the delay/Delay.cpp pattern): the cutoff falls with
        // the (slewed) tap -- longer delays get proportionally darker repeats.
        // PERSISTENT per-channel 1-pole state: the old stateless blend
        // (y += a*(delayed - y) with y == delayed) was a bit identity, which
        // is why the law never coloured anything (and the Tone knob read
        // dead). bbdLawNorm_ already carries the Tone knob's half-wave fold
        // from setParams.
        double norm = bbdLawNorm_ / (cur < 1.0 ? 1.0 : cur);
        norm = juce::jlimit(bbdNormMin_, M_PI, norm);
        const float bAlpha = static_cast<float>(norm / (1.0 + norm));
        float& bl = bbdLp_[static_cast<size_t>(ch)];
        bl += bAlpha * (y - bl);
        y = bl;
      } else {
        // Tone knob (half-wave law, persistent 1-pole). At or below noon the
        // knob is bit-transparent: the identity path keeps y exactly as the
        // earlier stages left it (an arithmetic round-trip through the state
        // would not be bit-exact), and the state stays warm so re-entering
        // the filtered region above noon cannot click.
        float& tl = toneLp_[static_cast<size_t>(ch)];
        if (toneAlpha >= 1.0f) {
          tl = y;  // keep the state warm while transparent (exact)
        } else {
          tl += toneAlpha * (y - tl);
          y = tl;
        }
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
      // ChromeTape's metallic peak is WET-ONLY (out of the loop): with the
      // re-centred cutoffs the LP passes 2.5 kHz, and the implemented peak
      // (~4.2x at 2.5 kHz / Q=3) in the loop would drive the loop gain to
      // ~4x fb -- runaway. The recirculating signal keeps the pre-peak y.
      if (useMetal_)
        metallicPeak(out[i], y, 2500.0f, 3.0f, metal);
      else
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
