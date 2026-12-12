#include "StudioDelay.h"

#include <algorithm>
#include <cmath>

// ---------------------------------------------------------------------------
// Primitives — the 20-mode delay engine's building blocks. All causal
// (1-pole, biquad, allpass, LCG, LUT, resampler) -> ZERO added latency.
// ---------------------------------------------------------------------------

float StudioDelay::lcg() {
  // 15-bit LCG (the noise source): out in [-1, 1).
  lcgState_ = lcgState_ * 0x343fd + 0x269ec3;
  return static_cast<float>((lcgState_ >> 16) & 0x7fff) / 32768.0f * 2.0f - 1.0f;
}

void StudioDelay::advanceNoiseLFO(float rate) {
  // 3-voice LCG noise-LFO (delay modulation). The phase advances by `rate`
  // per sample; on wrap the voice's target re-randomises and the output
  // LINEARLY INTERPOLATES prev -> target across the wrap period (see
  // noiseLfoSum), so the LFO sweeps CONTINUOUSLY at the Mod Rate instead of
  // stepping once per wrap. (The pre-wave step-only output was constant
  // between wraps -- at the default 1 Hz rate the first wrap was ~20 s away,
  // so the Mod knob was bit-dead in every noise-LFO mode.)
  for (int v = 0; v < 3; ++v) {
    noisePhase_[v] += rate;
    if (noisePhase_[v] >= 1.0f) {
      noisePrev_[v] = noiseOut_[v];
      noiseOut_[v] = lcg();
      noisePhase_[v] -= 1.0f;  // wrap (a random walk, not a reset-to-0)
    }
  }
}

void StudioDelay::seedNoiseLFO() {
  // Deterministic start (prepare() AND reset() call it, so a reset instance
  // renders identically to a fresh one): each voice begins mid-walk -- prev
  // and target are two independent LCG draws -- and the phases stagger by
  // 1/3 so the three voices never wrap in unison. The LFO is therefore
  // already moving at sample 0 (the pre-wave all-zero voices held the LFO at
  // a constant 0 until the first wrap -- the "Mod is dead" half of the bug).
  lcgState_ = 0x269ec3;
  for (int v = 0; v < 3; ++v) {
    noisePrev_[v] = lcg();
    noiseOut_[v] = lcg();
    noisePhase_[v] = static_cast<float>(v) / 3.0f;
  }
}

float StudioDelay::noiseLfoSum() const {
  // Weighted sum of the 3 interpolated voices -> a smooth value in [-1, 1]
  // (each voice is prev + phase*(target - prev); both endpoints are LCG
  // draws in [-1, 1), so the interpolation stays in band).
  float s = 0.0f;
  for (int v = 0; v < 3; ++v)
    s += noisePrev_[v] + noisePhase_[v] * (noiseOut_[v] - noisePrev_[v]);
  return s * (1.0f / 3.0f);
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

void StudioDelay::peakCoefficients(float f, float q, double dbGain,
                                  double* coef) const {
  // Peaking EQ coefficients (causal, resonant peak at f): the ChromeTape
  // "metallic" colour and the Quartz "glassy" crystal peak. The implemented
  // coefficient set at +6 dB / 2.5 kHz / Q=3 measures ~+12.5 dB (4.2x) --
  // deeper than the nominal A. Applied WET-ONLY (process() keeps it out of
  // the feedback loop): with the re-centred cutoffs the LP passes 2.5 kHz, so
  // an in-loop peak of this depth would drive the loop gain to ~4x fb
  // (runaway). Precomputed in prepare() -- the audio path must not pay the
  // per-sample sin/cos/pow (Wave-1 CPU law). coef = {b0, b1, b2, a1, a2}.
  const double w0 = 2.0 * M_PI * f / sampleRate_;
  const double sn = std::sin(w0), cs = std::cos(w0);
  const double alpha = sn / (2.0 * q);
  const double A = std::pow(10.0, dbGain / 40.0);  // peak depth (dB)
  const double a0 = 1.0 + alpha / q;
  coef[0] = (1.0 + alpha * A) / a0;
  coef[1] = (-2.0 * cs) / a0;
  coef[2] = (1.0 - alpha * A) / a0;
  coef[3] = (-2.0 * cs) / a0;
  coef[4] = (1.0 - alpha / q) / a0;
}

void StudioDelay::metallicPeak(float& y, float x, const double* coef,
                              float* st) const {
  // Apply the precomputed peaking-EQ coefficients (see peakCoefficients).
  // st = {x1, x2, y1, y2}.
  const double v = coef[0] * x + coef[1] * st[0] + coef[2] * st[1] -
                   coef[3] * st[2] - coef[4] * st[3];
  st[3] = st[2];
  st[2] = v;
  st[1] = st[0];
  st[0] = x;
  y = static_cast<float>(v);
}

void StudioDelay::phaserAllpass(float& y, float x, float c, float* st) const {
  // First-order allpass, the SRFilters firstOrderAllPass law:
  // H(z) = (c + z^-1) / (1 + c*z^-1) -- |H| = 1 at EVERY frequency (passive by
  // construction: the Phase ladder's stability law, and why the wet-side
  // parallel blend can never raise the output above (1 + mix)*|y|). st = {x1, y1}.
  const float v = c * x + st[0] - c * st[1];
  st[0] = x;
  st[1] = v;
  y = v;
}

float StudioDelay::tapeCoreStep(float x, int ch) {
  // NAB head+core law (the Delay.cpp tapeCoreStep law): emphasis E (bilinear
  // 1-pole shelf, zero 750 Hz / pole 3180 Hz) -> tanh core (tapeCoreG_ gentle
  // drive -- kSigTapeCoreGain, detuned to kSigOptoTapeCoreGain in mode 18 so
  // its realised tape colour differs from Tape's) -> exact de-emphasis D = 1/E.
  // The shelf state AND coefficients are doubles (the b/a spread is ~1e-9,
  // finer than float -- the Delay.cpp lesson); the tanh core runs on the float
  // in between. Unity small-signal (E.D cancel exactly in the linear regime;
  // the tanh slope is 1 at 0 for ANY core gain) -- the
  // TapeSaturationIsUnityAtSmallSignal pin.
  double* tc = tapeCoreSt_[static_cast<size_t>(ch)];
  const double e = tEb0_ * x + tEb1_ * tc[0] - tEa1_ * tc[1];
  tc[0] = x;
  tc[1] = static_cast<float>(e);  // hand the float core a float
  const float y = std::tanh(tapeCoreG_ * tc[1]) / tapeCoreG_;
  const double d = tDb0_ * y + tDb1_ * tc[2] - tDa1_ * tc[3];
  tc[2] = y;
  tc[3] = d;
  return static_cast<float>(d);
}

float StudioDelay::fetGrAt(const std::vector<float>& lut, float n) const {
  // Wave 6 FET GR-curve lookup: linear interpolation over the prepare()-built
  // LUT. Unity EXACTLY at/below the knee (the hot-signal gating -- bit-exact,
  // not interpolated); above kSigFetLutMax the curve has flattened into its
  // ceiling, so the last entry is the clamp (the ratio-set soft ceiling).
  if (n <= 1.0f) return 1.0f;
  const float fi = juce::jlimit(
      0.0f, static_cast<float>(kSigFetLutSize - 1),
      n * (static_cast<float>(kSigFetLutSize - 1) / static_cast<float>(kSigFetLutMax)));
  const int i = static_cast<int>(fi);
  const int j = (i + 1 < kSigFetLutSize) ? i + 1 : i;
  const float f = fi - static_cast<float>(i);
  return lut[static_cast<size_t>(i)] * (1.0f - f) + lut[static_cast<size_t>(j)] * f;
}

float StudioDelay::warmthStep(float y, int ch) {
  // Wave-5 even-order warmth whisper (the family warmth dose -- warmK_ is
  // per-mode in setParams: FET/Bloom/Opto/Crystal/Analog): the squared term minus its slow
  // mean IS the even-order (2nd-harmonic) colouration; the one-pole mean
  // tracker (kSigWarmthTrackHz corner) removes the DC term so the stage adds
  // no offset and reads level-transparent at small signal (the steady-probe
  // pins are untouched: k*y^2 ~ 1e-5 at the 0.05-amp probe level). Wet-only,
  // out of the loop (the stability law); bounded because k is tiny and the
  // loop itself is clamped upstream.
  const float sq = y * y;
  float& m = warmMean_[static_cast<size_t>(ch)];
  const float dev = sq - m;
  m += warmMeanA_ * dev;
  return y + warmK_ * dev;
}

float StudioDelay::quantizeDither(float x, float levels, float dither) {
  // The WetDelayBuffer quantise law: 2x companding gain around the grid +
  // TPDF dither (ditherAmp = 0.5/levels), floor-round to the grid.
  return std::floor((x * 2.0f + dither) * levels + 0.5f) / (levels * 2.0f);
}

float StudioDelay::ditherPair(uint32_t& rng) {
  // TPDF: the sum of two uniform [-0.5, 0.5) draws (the WetDelayBuffer dither
  // law), from a dedicated xorshift stream -- never the noise-LFO LCG, whose
  // draw sequence the Wave 0 pins depend on.
  rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
  const float a = static_cast<float>(rng & 0xffffu) / 65535.0f - 0.5f;
  rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
  const float b = static_cast<float>(rng & 0xffffu) / 65535.0f - 0.5f;
  return a + b;
}

float StudioDelay::xorshiftUnit(uint32_t& s) {
  // The BbdDelay P4a xorshift32 law: u in [-1, 1).
  s ^= s << 13;
  s ^= s >> 17;
  s ^= s << 5;
  return static_cast<float>(static_cast<int32_t>(s >> 8)) * (1.0f / 8388608.0f) - 1.0f;
}

void StudioDelay::seedSignatureState() {
  // Deterministic Wave 1 signature start -- prepare() AND reset() call this,
  // so a reset instance renders identically to a fresh one (the house
  // fresh==reset law). Also clears the two Wave 0-era phase accumulators that
  // reset() used to miss (pitchPhase_, wobblePhase_): a hot-then-reset render
  // must not carry stale modulation phase (the same class of bug as the P8
  // hp_/ageLp_ miss).
  digTriPhase_[0] = 0.0f;
  digTriPhase_[1] = 0.5f;  // half-period L/R offset = the width character
  organicPhase_[0] = 0.0f;
  organicPhase_[1] = 0.37f;  // decorrelated per-channel walks
    for (int c = 0; c < 2; ++c) {
      // Worn Tape runs the same 3-LFO transport with a PER-VOICE phase offset
      // (the measured Tape-vs-Worn-Tape differentiator: two different wow
      // trajectories decorrelate the noise drive far beyond what the 10x bed
      // amplitude ratio can -- the nrmsd gate is 0.05). Wave 6: Opto Tape
      // (18) gets its OWN offset for the same reason -- it shares the tape
      // laws + bed with Tape (5) at the same strengths, and the shared wow
      // trajectory measured the pair down to 0.0511 on noise (the gate floor);
      // a distinct transport phase decorrelates the read modulation.
      const double wowOff = (params_.mode == 10) ? 0.31
                            : (params_.mode == 18) ? 0.13 : 0.0;
      const double wowOff2 = (params_.mode == 10) ? 0.17
                             : (params_.mode == 18) ? 0.29 : 0.0;
      const double wowOff3 = (params_.mode == 10) ? 0.43
                             : (params_.mode == 18) ? 0.41 : 0.0;
      tapeWowPhase_[static_cast<size_t>(c)][0] = wowOff;
      tapeWowPhase_[static_cast<size_t>(c)][1] = wowOff2;
      tapeWowPhase_[static_cast<size_t>(c)][2] = wowOff3;
    for (int k = 0; k < 4; ++k) tapeCoreSt_[static_cast<size_t>(c)][k] = 0.0;
    tapeCeilSt_[static_cast<size_t>(c)] = 0.0f;
    hissSt_[static_cast<size_t>(c)] = 0.0f;
    notchRem_[static_cast<size_t>(c)] = 0;
    notchTgt_[static_cast<size_t>(c)] = 1.0f;
    notchCur_[static_cast<size_t>(c)] = 1.0f;
    revEnvF_[static_cast<size_t>(c)] = 0.0f;
    revEnvS_[static_cast<size_t>(c)] = 0.0f;
    bbdHold_[static_cast<size_t>(c)] = 0.0f;
    compFast_[static_cast<size_t>(c)] = 0.0f;
    compSlow_[static_cast<size_t>(c)] = 0.0f;
    lofiHold_[static_cast<size_t>(c)] = 0.0f;
    ringPhase_[static_cast<size_t>(c)] = (c == 0) ? 0.0f : 0.25f;
    chromeGloss_[static_cast<size_t>(c)] = 0.0f;
    phaserPhase_[static_cast<size_t>(c)] = 0.0f;
    analogWowPhase_[static_cast<size_t>(c)] = 0.0f;
    warmMean_[static_cast<size_t>(c)] = 0.0f;  // Wave 5 warmth tracker
    analogBody_[static_cast<size_t>(c)] = 0.0f;  // Wave 5 Analog body
    richThr_[static_cast<size_t>(c)] = 0.0f;
    pitchPhase_[static_cast<size_t>(c)] = 0.0f;
    rsSmooth_[static_cast<size_t>(c)] = 0.0f;
    lfoSmooth_[static_cast<size_t>(c)] = 0.0f;
    bbdNoiseLp_[static_cast<size_t>(c)] = 0.0f;
    // Wave 3 (modes 17-19): the gate/envelope states start from their
    // neutral open value (the Trance Gate envelope seeds OPEN so the first
    // chop is a real chop, not a fade-in from silence).
    tremPhase_[static_cast<size_t>(c)] = 0.0f;
    optoLed_[static_cast<size_t>(c)] = 0.0f;
    optoCell_[static_cast<size_t>(c)] = 0.0f;
    fetMkEnv_[static_cast<size_t>(c)] = 0.0f;  // Wave-7 makeup memory: idle
    optoMkEnv_[static_cast<size_t>(c)] = 0.0f;
    // Wave 6 FET detector: the envelopes start empty and the feedback tap
    // starts fully open (the fresh==reset law).
    fetFast_[static_cast<size_t>(c)] = 0.0f;
    fetSlow_[static_cast<size_t>(c)] = 0.0f;
    fetGrPrev_[static_cast<size_t>(c)] = 1.0f;
    trancePhase_[static_cast<size_t>(c)] = 0.0f;
    tranceEnv_[static_cast<size_t>(c)] = 1.0f;
  }
  bedRng_ = 0x9e3779b9u;
  notchRng_ = 0x5bf03635u;
  bbdNoiseSt_ = 0x1234abclu;
  lofiRng_ = 0xabcdef01u;
  bbdShCnt_ = 0;
  lofiCnt_ = 0;
  chromeCnt_ = 0;
  for (int v = 0; v < 4; ++v) wobblePhase_[static_cast<size_t>(v)] = 0.0f;
}

void StudioDelay::buildOrganicTable() {
  // The StudioChorus organic law (one deterministic fill in prepare(); never
  // re-filled in process()/reset() -- reset() only re-seeds the read
  // positions): white fill from a fixed local xorshift seed, circular 64-wide
  // moving-average smoothing, peak renormalised -> a band-limited random walk
  // reproducible across runs (the Drifter drift table).
  constexpr int kSize = 1024;
  constexpr int kMaWidth = 64;
  uint32_t s = 0x5EEDu;
  for (int i = 0; i < kSize; ++i) {
    s ^= s << 13; s ^= s >> 17; s ^= s << 5;
    organicTable_[static_cast<size_t>(i)] =
        static_cast<float>(static_cast<int32_t>(s)) * (1.0f / 2147483648.0f);
  }
  std::array<float, kSize> smoothed {};
  float run = 0.0f;
  for (int i = 0; i < kMaWidth; ++i)
    run += organicTable_[static_cast<size_t>(i)];
  for (int i = 0; i < kSize; ++i) {
    smoothed[static_cast<size_t>(i)] = run / static_cast<float>(kMaWidth);
    run += organicTable_[static_cast<size_t>((i + kMaWidth) & (kSize - 1))] -
           organicTable_[static_cast<size_t>(i)];
  }
  float peak = 0.0f;
  for (float v : smoothed) peak = std::max(peak, std::fabs(v));
  const float invPeak = peak > 0.0f ? 1.0f / peak : 0.0f;
  for (int i = 0; i < kSize; ++i)
    organicTable_[static_cast<size_t>(i)] =
        smoothed[static_cast<size_t>(i)] * invPeak;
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
  // Soft-knee level follower (the LoFi/Bloom loop normaliser): a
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

float StudioDelay::sidechainLevel(float x) {
  // 3-band side-chain level detector (the duck stage's bands): fast/mid/slow
  // one-poles on |x|, averaged to [-0, 1]. Extracted verbatim from
  // duckEnvelope so the Trance Gate (19) can reuse the SAME detector with a
  // gating law instead of the smooth duck law (Wave 3).
  const float ax = std::fabs(x);
  duckSc_[0] += 0.3f * (ax - duckSc_[0]);       // fast band
  duckSc_[1] += 0.1f * (ax - duckSc_[1]);       // mid band
  duckSc_[2] += 0.02f * (ax - duckSc_[2]);      // slow band
  return (duckSc_[0] + duckSc_[1] + duckSc_[2]) * 0.333f;
}

float StudioDelay::duckEnvelope(float x) {
  // 3-band side-chain duck: a level detector (fast attack / slow release)
  // drives a downward gain. Returns the duck gain in (0, 1].
  const float lvl = sidechainLevel(x);
  const float target = 1.0f - duckDepth_ * std::min(lvl * 4.0f, 1.0f);
  duckLevel_ += 0.05f * (target - duckLevel_);
  return duckLevel_;
}

void StudioDelay::resampleTap(float& y, float x, float* line, float* phase,
                              float phaseStep) {
  // Causal polyphase fractional resampler (linear, no look-ahead) for the
  // Pitch / Lush modes: a short per-channel line + a fractional read.
  // A compact stand-in for the full 256-row polyphase core; it gives the
  // same character (a smooth fractional-rate waver on the tap) causally.
  // The read phase advances by `phaseStep` per sample -- the caller passes
  // modRateHz/sampleRate (the pre-wave FIXED 0.5-per-sample ramp wrapped
  // every 2 samples, so ModRate was bit-dead here), and the caller SUMS the
  // resampled output into the tap modulation (it used to be discarded).
  line[3] = line[2];
  line[2] = line[1];
  line[1] = line[0];
  line[0] = x;
  *phase += phaseStep;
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
  metal2_.assign(4 * kMaxChannels, 0.0f);  // Wave 5: Quartz overtone state
  hp_.assign(1 * kMaxChannels, 0.0f);
  airBiq_.assign(4 * kMaxChannels, 0.0f);
  ageLp_.assign(1 * kMaxChannels, 0.0f);
  wetL_.assign(4096, 0.0f);
  levelFol_.assign(2 * kMaxChannels, 0.0f);
  pitchBuf_.assign(4 * kMaxChannels, 0.0f);
  phaser_.assign(8 * kMaxChannels, 0.0f);
  bbdLp_.assign(kMaxChannels, 0.0f);
  chromeGloss_.assign(1 * kMaxChannels, 0.0f);  // Wave 4: Shiny Tape HF gloss
  bloomAp_.assign(4 * kMaxChannels, 0.0f);      // Wave 4: Bloom wet smear
  warmMean_.assign(kMaxChannels, 0.0f);         // Wave 5: warmth mean tracker
  analogBody_.assign(kMaxChannels, 0.0f);       // Wave 5: Analog body one-pole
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
  seedNoiseLFO();
  buildOrganicTable();
  seedSignatureState();

  // Wave 6: the FET GR curves (mode 4) -- the detector law's static shape,
  // LUT-built here per the house CPU law (the clipLut_ precedent; no
  // log10/pow per sample): the fast leg is the bare JFET parabola; the slow
  // leg folds in the program-dependent ratio swell (the classic's "+3 dB
  // after the transient", 3*log10(n) capped at 1 decade).
  fetGrFastLut_.assign(kSigFetLutSize, 1.0f);
  fetGrSlowLut_.assign(kSigFetLutSize, 1.0f);
  {
    const double kneeDb = kSigFetKneeDb;
    const double ceilingDb = kneeDb * (1.0 - 1.0 / kSigFetRatio);
    for (int i = 0; i < kSigFetLutSize; ++i) {
      const double n =
          static_cast<double>(i) / (kSigFetLutSize - 1) * kSigFetLutMax;
      if (n <= 1.0) continue;  // below the knee: unity (hot-signal gating)
      const double overDb = 20.0 * std::log10(n);
      const double t = std::clamp(overDb / kneeDb, 0.0, 1.0);
      const double shape = 1.0 - (1.0 - t) * (1.0 - t);
      const double grFast = std::pow(10.0, -ceilingDb * shape * 0.05);
      const double extraDb = 3.0 * std::clamp(std::log10(n), 0.0, 1.0);
      fetGrFastLut_[static_cast<size_t>(i)] = static_cast<float>(grFast);
      fetGrSlowLut_[static_cast<size_t>(i)] =
          static_cast<float>(grFast * std::pow(10.0, -extraDb * 0.05));
    }
  }

  // Wave-1 CPU law: the per-mode CONSTANT filter coefficients are precomputed
  // here -- metallicPeak (ChromeTape/Quartz) and the Phase ladder offsets
  // run per-sample, so no sin/cos/pow belongs in the audio path.
  peakCoefficients(2500.0f, 3.0f, 6.0, chromePeakCoef_.data());
  peakCoefficients(static_cast<float>(kSigQuartzPeakHz),
                   static_cast<float>(kSigQuartzPeakQ), kSigQuartzPeakDb,
                   quartzPeakCoef_.data());
  // Wave 5: the family-mode spectral signature + the Analog warmth tilt.
  // (Wave 6: the Sheen gloss set retired with the mode-11 rebuild.)
  peakCoefficients(static_cast<float>(kSigQuartzOvertoneHz),
                   static_cast<float>(kSigQuartzOvertoneQ),
                   kSigQuartzOvertoneDb, quartzOverCoef_.data());
  for (int s = 0; s < 4; ++s) {
    const double off = 0.9 * static_cast<double>(s);  // rad, section LFO offset
    phaserCosOff_[static_cast<size_t>(s)] = std::cos(off);
    phaserSinOff_[static_cast<size_t>(s)] = std::sin(off);
  }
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
  std::fill(metal2_.begin(), metal2_.end(), 0.0f);
  std::fill(levelFol_.begin(), levelFol_.end(), 0.0f);
  std::fill(pitchBuf_.begin(), pitchBuf_.end(), 0.0f);
  std::fill(phaser_.begin(), phaser_.end(), 0.0f);
  std::fill(bloomAp_.begin(), bloomAp_.end(), 0.0f);
  std::fill(warmMean_.begin(), warmMean_.end(), 0.0f);
  std::fill(analogBody_.begin(), analogBody_.end(), 0.0f);
  // P8: EVERY filter state must clear -- a reset instance must render
  // identically to a fresh one. hp_ (EQ Low) and ageLp_ (COLOR Age) were
  // missed, so a hot-then-reset render carried stale state into the
  // post-reset blocks; bbdLp_/toneLp_ guard the wave's new states.
  std::fill(hp_.begin(), hp_.end(), 0.0f);
  std::fill(airBiq_.begin(), airBiq_.end(), 0.0f);
  std::fill(ageLp_.begin(), ageLp_.end(), 0.0f);
  std::fill(bbdLp_.begin(), bbdLp_.end(), 0.0f);
  std::fill(toneLp_.begin(), toneLp_.end(), 0.0f);
  // DC blocker state (the real one-pole carries y1/x1 per channel) + the
  // noise-LFO reseed: a reset instance must render identically to a fresh
  // one, and prepare() seeds the same deterministic walk.
  dcY1_[0] = dcY1_[1] = 0.0f;
  dcX1_[0] = dcX1_[1] = 0.0f;
  seedNoiseLFO();
  // Wave 1: every signature-phase/counter/RNG/envelope state clears here (the
  // house fresh==reset law) -- seedSignatureState() also clears the two
  // Wave 0-era phase accumulators reset() used to miss.
  seedSignatureState();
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
  params_.width = juce::jlimit(kMinWidth, kMaxWidth, p.width);
  params_.air = juce::jlimit(kMinAir, kMaxAir, p.air);
  // Air stage gate: air == 0 skips the wet-side shelf bit-identically (the
  // Width w!=1.0 guard pattern), so the default is a no-op on every pin.
  airOn_ = params_.air > 0.0;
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
  // Wave 4: Duck is GLOBAL -- the side-chain multiplies the wet level in
  // every mode (the duckDepth_ > 0 guard keeps depth 0 bit-transparent).
  // Trance Gate (19) is the one exception: its Duck knob IS the gate depth
  // (tranceDepth_ below), and case 19 consumes sidechainLevel() directly --
  // sharing the duckSc_ detector state with duckEnvelope() would advance the
  // detector twice per sample, and a second global multiply would double-dip
  // the level on top of the chop (measured: the gate slams to ~0.24x instead
  // of the gate-depth ~0.62x).
  useDuck_ = (params_.mode != 19);
  useLevelFol_ = (params_.mode == 7 || params_.mode == 9);
  // Wave 1: Grain Waver (3) joins the resampler family -- its signature is the
  // always-on pitch-waver on top of the BBD line (it must differ from BBD at
  // Duck=0).
  useResample_ = (params_.mode == 1 || params_.mode == 3 || params_.mode == 13);
  // (The pre-wave usePhaser_/useMetal_ flags are gone: Wave 1 dispatches the
  // per-mode signature stages through the mode switch in process(), and the
  // flags were write-only state -- the audit's dead-code finding.)
  // Per-mode tone constants: the 7 biquad modes each get their OWN cutoff +
  // resonance (a single shared 600 Hz LP made them tonally identical), and the
  // 3 cascade modes each get their OWN 1-pole alpha (Quartz brighter, LoFi
  // darker). The tone knob still slides each mode's cutoff within its range.
  //
  // P2 re-centre (after the P1 octave fix): every biquad law is the two-point
  // form fc(tone) = bright + (floor - bright) * tone, so the face labels mean
  // what they say -- tone=0 lands in the 8-12 kHz "airy" band, tone=1 in the
  // 0.8-1.2 kHz "warm floor" band, and the noon knees sit at 4.4-6.6 kHz
  // (reference band: classic tape/analog delay units keep 0..-6 dB per
  // repeat at 8-10 kHz; a feedback LP under ~2 kHz goes muddy). The warm-family
  // ordering Opto > Bloom > Lush > Analog > Drifter holds at EVERY
  // knob position (linear interpolation of ordered endpoints); FET (clean/
  // bright) and ChromeTape (bright + metallic) sit above the family.
  //
  // STABILITY (the one Q change from the pre-wave design): the house law
  // requires loop gain < 1 at the fb clamp (0.9). A Q=1.0 biquad resonates at
  // |H| = Q/sqrt(1-1/(4Q^2)) = 1.155 -> loop gain 0.9*1.155 = 1.04 > 1, and
  // with the re-centred (wide) cutoffs the resonant band captures enough
  // noise to ring up ~25x at the short-time corner (measured: KnobCorner-
  // SweepStaysBounded). Q=0.9 caps |H| at 1.082 -> loop gain 0.974 < 1
  // (unconditionally stable); the character delta is a -0.6 dB resonant bump.
  // Bloom keeps Q=1.0: its loop level follower (g = 1/(1+thr) < 1) already
  // caps the loop. Every constant here is an ear-check flag (see report).
  switch (params_.mode) {
    //            tone=0 Hz   tone=1 Hz   noon Hz (mode character)
    case 4:  biqFreq_ = 12000.0f + (1200.0f - 12000.0f) * static_cast<float>(params_.tone); biqQ_ = 0.7f; break;  // FET: clean/bright, brightest knee (6600)
    case 12: biqFreq_ = 10500.0f + (1050.0f - 10500.0f) * static_cast<float>(params_.tone); biqQ_ = 0.9f; break;  // ChromeTape: bright + metal (5775)
    case 11: biqFreq_ =  9500.0f + ( 950.0f -  9500.0f) * static_cast<float>(params_.tone); biqQ_ = 0.9f; break;  // Opto: brightest of the warm family (5225)
    case 7:  biqFreq_ =  9000.0f + ( 900.0f -  9000.0f) * static_cast<float>(params_.tone); biqQ_ = 1.0f; break;  // Bloom: mid-warm (4950)
    case 13: biqFreq_ =  8500.0f + ( 850.0f -  8500.0f) * static_cast<float>(params_.tone); biqQ_ = 0.9f; break;  // Lush: mid-warm (4675)
    case 16: biqFreq_ =  8200.0f + ( 800.0f -  8200.0f) * static_cast<float>(params_.tone); biqQ_ = 0.7f; break;  // Analog: warmest of the warm family (4500)
    case 8:  biqFreq_ =  8000.0f + ( 800.0f -  8000.0f) * static_cast<float>(params_.tone); biqQ_ = 0.8f; break;  // Drifter: darkest (4400; ties Analog's floor at tone=1 -- the Q differs)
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
      dcA_ = 1.0 - std::exp(-2.0 * M_PI * kDcBlockHz / sampleRate_);
    // Wobble per-voice steps (incommensurate, tape wow/flutter).
    const double base = modRateHz(params_.modRate);
    // Resample read-phase step (Pitch/Lush): the resampler's fractional
    // read walks at the Mod Rate directly (the pre-wave fixed 0.5-per-sample
    // ramp ignored the knob).
    rsPhaseStep_ = static_cast<float>(base / sampleRate_);
    // Wave 2 modulation-source smoothing (the ConvolutionReverb kModTapTauMs
    // one-pole law, 5 ms -> ~32 Hz corner): tames the signal-rate artefacts
    // the resampler `rs` and the Quartz noise-LFO carry into the tap.
    modSmoothA_ = static_cast<float>(
        1.0 - std::exp(-1.0 / (0.001 * kSigModSmoothMs * sampleRate_)));
    // Wave 4: the Shiny Tape HF-gloss pole (kSigChromeGlossHz), precomputed
    // here so process() derives no coefficients (the house law).
    glossA_ = static_cast<float>(
        1.0 - std::exp(-2.0f * static_cast<float>(M_PI) *
                       static_cast<float>(kSigChromeGlossHz) /
                       static_cast<float>(sampleRate_)));
    // Quartz runs the noise-LFO Mod waver at reduced depth (see the constant;
    // Wave 4 cut it again -- the moving-read HF artefact gate).
    lfoSideScale_ = (params_.mode == 15)
                        ? static_cast<float>(kSigQuartzModWeight)
                        : 1.0f;
    // BBD write-noise source LP (Wave 2: the raw xorshift white read as HF
    // hiss; 3 kHz keeps the chip grit, drops the fizz).
    bbdNoiseLpA_ = static_cast<float>(
        1.0 - std::exp(-2.0 * static_cast<float>(M_PI) *
                       static_cast<float>(kSigBBDNoiseLpHz) /
                       static_cast<float>(sampleRate_)));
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
    // --- Wave 1 signature coefficients: EVERY stage law is precomputed here;
    // process() never derives a coefficient (the no-allocation / no-per-sample-
    // trig-beyond-existing-laws house law). ---
    digTriStep_ = static_cast<float>(kSigDigitalTriHz / sampleRate_);
    digTriSamp_ =
        static_cast<float>(kSigDigitalTriMs * 0.001 * sampleRate_);
    // Wave 4: per-mode waver-base scaling -- the shared law in process()
    // (amp = pitchBaseSamp_ + modDepth when Mod is on) is untouched; only
    // this mode's ALWAYS-ON base depth moves. The old base (±~6 samples of
    // arrival deviation) was inaudible, so Pitch/Grain Waver/Lush read as
    // Digital at Mod=0; kSigWaverBase x puts the glide clearly audible
    // (~±8 cents at 1 Hz). Lush gets the deeper kSigLushWaverBase x -- it is
    // the fatter, more-motion sibling, and the differential also keeps Lush
    // measurable-distinct from Pitch (a common-mode waver cancels in the
    // Lush-vs-Pitch difference while the denominators grow).
    // Wave 5: Grain Waver (3) gets its own deeper base (kSigGrainWaverBase)
    // -- at Mod=0 its x7 glide was masked by the grain bed it shares with
    // BBD (the user ear-check: 2 and 3 sounded similar); the brand is
    // "crushed grain + always-on glide" and the glide must lead. Mode 1 keeps
    // x7, so the 1<->3 differential grows instead of common-mode cancelling.
    pitchBaseSamp_ =
        static_cast<float>(kSigPitchBaseMs * 0.001 * sampleRate_ *
                           (params_.mode == 13
                                ? kSigLushWaverBase
                                : (params_.mode == 3 ? kSigGrainWaverBase
                                                     : kSigWaverBase)));
    // Wave 5: the warmth whisper depth is a per-mode constant -- the family's
    // two warm carriers (FET/Bloom), Crystal at the smallest dose (keeps the
    // dirt ladder monotonic) and Analog (its own smaller k). Wave 6: mode 11
    // left the list (the optical rebuild; its colouration is the in-loop
    // detector, and the ladder was re-placed by measurement).
    switch (params_.mode) {
      case 4:  warmK_ = static_cast<float>(kSigFetWarmthK);    break;
      case 7:  warmK_ = static_cast<float>(kSigBloomWarmthK);   break;
      case 11: warmK_ = static_cast<float>(kSigOptoWarmthK);    break;
      case 15: warmK_ = static_cast<float>(kSigCrystalWarmthK); break;
      case 16: warmK_ = static_cast<float>(kSigAnalogWarmthK);  break;
      case 18: warmK_ = static_cast<float>(kSigOptoTapeWarmthK); break;
      default: warmK_ = 0.0f;                                   break;
    }
    // The mode-18 tape-core detune (rounder/denser knee than Tape's 1.25 --
    // 18's tape colour must not read as Tape's); Tape/Worn keep the shared
    // constant. Unity small-signal is structural for any gain.
    tapeCoreG_ = static_cast<float>(params_.mode == 18 ? kSigOptoTapeCoreGain
                                                       : kSigTapeCoreGain);
    warmMeanA_ = static_cast<float>(
        1.0 - std::exp(-2.0 * M_PI * kSigWarmthTrackHz / sampleRate_));
    analogBodyA_ = static_cast<float>(
        1.0 - std::exp(-2.0 * M_PI * kSigAnalogBodyHz / sampleRate_));
    tapeWowSamp_ = static_cast<float>(
        (params_.mode == 10 ? kSigTapeWowDuckMs : kSigTapeWowMs) *
        0.001 * sampleRate_);
    for (int v = 0; v < 3; ++v)
      tapeWowInc_[v] = kSigTapeWowHz[v] / sampleRate_;
    organicStep_ = static_cast<float>(kSigGhostHz / sampleRate_);
    ghostDriftSamp_ =
        static_cast<float>(kSigGhostDriftMs * 0.001 * sampleRate_);
    ringModInc_ = kSigChromeRingHz / sampleRate_;
    analogWowInc_ = kSigAnalogWowHz / sampleRate_;
    phaserInc_ = static_cast<float>(kSigPhaserHz / sampleRate_);
    phaserDepth_ = static_cast<float>(
        kSigPhaserDepth + kSigPhaserDepthPerMod * params_.mod +
        kSigPhaserDepthPerDensity * params_.density);
    tapeCeilAlpha_ = static_cast<float>(
        1.0 - std::exp(-2.0 * M_PI * kSigTapeCeilHz / sampleRate_));
    hissCoef_ = static_cast<float>(
        1.0 - std::exp(-2.0 * M_PI * kSigHissHz / sampleRate_));
    tapeBedAmp_ = static_cast<float>(
        params_.mode == 10 ? kSigTapeBedDuckAmp : kSigTapeBedAmp);
    notchProb_ = params_.mode == 10 ? kSigTapeDropPerSec / sampleRate_ : 0.0;
    notchThreshold_ = static_cast<uint32_t>(notchProb_ * 4294967296.0);
    // The BBD write-noise amplitude: sqrt(1-fb^2)-scaled (the BbdDelay law)
    // so the recirculated floor stays ~constant at every feedback.
    bbdNoiseAmpS_ = static_cast<float>(
        kSigBBDNoiseAmp *
        std::sqrt(std::max(0.0, 1.0 - params_.feedback * params_.feedback)));
    // Bloom envelope one-poles (asymmetric attack/release; the levelFollower
    // TC style).
    revFastA_ = 1.0f - std::exp(
        -1.0f / (0.001 * kSigRevEnvFastAttackMs * sampleRate_));
    revRelA_ = 1.0f - std::exp(
        -1.0f / (0.001 * kSigRevEnvFastReleaseMs * sampleRate_));
    revSlowA_ = 1.0f - std::exp(
        -1.0f / (0.001 * kSigRevEnvSlowAttackMs * sampleRate_));
    revSlowRelA_ = 1.0f - std::exp(
        -1.0f / (0.001 * kSigRevEnvSlowReleaseMs * sampleRate_));
    // BBD Squash compander envelopes (the bbdchorus TC style).
    compFastA_ = 1.0f - std::exp(-1.0f / (0.001 * kSigBBDDuckFastMs * sampleRate_));
    compSlowA_ = 1.0f - std::exp(-1.0f / (0.001 * kSigBBDDuckSlowMs * sampleRate_));
    // WetDelayBuffer dither amps (0.5/levels).
    lofiDitherAmp_ = static_cast<float>(0.5 / kSigLoFiLevels);
    // --- Wave 3 signature coefficients (modes 17-19) ---
    // Tremolo + Trance Gate share the gate-rate step: one pattern cycle per
    // Mod Rate period (the same modRateHz law every other LFO rides).
    gateStep_ = static_cast<float>(base / sampleRate_);
    // Tremolo depth: the always-on base + the Mod knob up to full gate.
    tremDepth_ = static_cast<float>(
        kSigTremBaseDepth + (1.0 - kSigTremBaseDepth) * params_.mod);
    // Trance Gate depth: the always-on base + the Duck knob (the documented
    // Duck-knob mapping for this mode -- the knob scales how hard the
    // side-chain closes the pattern gate).
    tranceDepth_ = static_cast<float>(
        kSigTranceBaseDepth + (1.0 - kSigTranceBaseDepth) * params_.ducking);
    // Opto cell ballistics (the Compressor_Opto detectorOpto coefficient
    // style: 1 ms LED, asymmetric charge/recovery one-poles).
    optoLedA_ = static_cast<float>(
        1.0 - std::exp(-1.0 / (0.001 * kSigOptoLedMs * sampleRate_)));
    optoAtkA_ = static_cast<float>(
        1.0 - std::exp(-1.0 / (0.001 * kSigOptoAttackMs * sampleRate_)));
    optoRelA_ = static_cast<float>(
        1.0 - std::exp(-1.0 / (0.001 * kSigOptoReleaseMs * sampleRate_)));
    optoInvThr_ = static_cast<float>(1.0 / kSigOptoThreshold);
    // Wave-7 makeup-memory release one-poles (the engagement envelope's slow
    // leg; the fast leg is an instant follow of the smoothed gain -- see the
    // detector blocks). kSig{Fet,Opto}MakeupK = 0 leaves the wet lines
    // exactly x * 1.0f == x regardless of the envelopes' state.
    fetMkRelA_ = static_cast<float>(
        1.0 - std::exp(-1.0 / (0.001 * kSigFetMakeupRelMs * sampleRate_)));
    optoMkRelA_ = static_cast<float>(
        1.0 - std::exp(-1.0 / (0.001 * kSigOptoMakeupRelMs * sampleRate_)));
    // Wave 6 FET detector ballistics (the Compressor_Fet fixed emulation
    // times: the fast pair at 0.5 ms attack + ~10% of the "dialed" release
    // clamped per the law; the slow pair at the house TCs). The GR curves
    // themselves are static -> prepare() LUTs them (the CPU law).
    fetFastAtkA_ = static_cast<float>(
        1.0 - std::exp(-1.0 / (0.001 * kSigFetFastAtkMs * sampleRate_)));
    const float fetFastRel = juce::jlimit(
        0.002f, static_cast<float>(kSigFetReleaseMs),
        static_cast<float>(kSigFetReleaseMs) * 0.1f);
    fetFastRelA_ = static_cast<float>(
        1.0 - std::exp(-1.0 / (0.001 * fetFastRel * sampleRate_)));
    fetSlowAtkA_ = static_cast<float>(
        1.0 - std::exp(-1.0 / (0.001 * kSigFetSlowAtkMs * sampleRate_)));
    fetSlowRelA_ = static_cast<float>(
        1.0 - std::exp(-1.0 / (0.001 * kSigFetReleaseMs * sampleRate_)));
    fetInvThr_ = static_cast<float>(1.0 / kSigFetThreshold);
    // Trance Gate hard-ish envelope (fast attack, faster-than-duck release).
    tranceAtkA_ = static_cast<float>(
        1.0 - std::exp(-1.0 / (0.001 * kSigTranceAtkMs * sampleRate_)));
    tranceRelA_ = static_cast<float>(
        1.0 - std::exp(-1.0 / (0.001 * kSigTranceRelMs * sampleRate_)));
    // NAB shelf coefficients (the Delay.cpp tapeCoreStep law; doubles -- the
    // b/a spread is ~1e-9, finer than float).
    {
      const double ka = 1.0 / (4.0 * M_PI * kSigNabZeroHz);  // zero (750 Hz)
      const double kb = 1.0 / (4.0 * M_PI * kSigNabPoleHz);  // pole (3180 Hz)
      // E(s) = (s/w1 + 1)/(s/w2 + 1), w1 = 2pi*750 (zero), w2 = 2pi*3180.
      tEb0_ = (1.0 + ka) / (1.0 + kb);
      tEb1_ = (1.0 - ka) / (1.0 + kb);
      tEa1_ = (1.0 - kb) / (1.0 + kb);
      // D = 1/E: zero and pole swap places.
      tDb0_ = (1.0 + kb) / (1.0 + ka);
      tDb1_ = (1.0 - ka) / (1.0 + ka);
      tDa1_ = (1.0 - kb) / (1.0 + ka);
    }
    // Air shelf coefficients (RBJ high-shelf at the fixed kAirShelfHz corner,
    // shelf gain = air * 6 dB): precomputed here per the house law (process
    // derives no coefficients). Wet-side, so the feedback loop's gain cannot
    // move -- stability is trivial at every knob corner.
    const float shelfDb = static_cast<float>(params_.air) * 6.0f;
    const float shelfA = std::pow(10.0f, shelfDb / 40.0f);
    const float shelfW0 = 2.0f * static_cast<float>(M_PI) * kAirShelfHz /
                         static_cast<float>(sampleRate_);
    const float shelfCw = std::cos(shelfW0), shelfSw = std::sin(shelfW0);
    const float shelfAlpha = shelfSw / (2.0f * kAirShelfQ);
    const float shelfSa = std::sqrt(shelfA);
    const float shelfA0 = (shelfA + 1.0f) - (shelfA - 1.0f) * shelfCw +
                          2.0f * shelfSa * shelfAlpha;
    airB0_ = (shelfA * ((shelfA + 1.0f) + (shelfA - 1.0f) * shelfCw +
                        2.0f * shelfSa * shelfAlpha)) /
             shelfA0;
    airB1_ = (-2.0f * shelfA * ((shelfA - 1.0f) + (shelfA + 1.0f) * shelfCw)) /
             shelfA0;
    airB2_ = (shelfA * ((shelfA + 1.0f) + (shelfA - 1.0f) * shelfCw -
                        2.0f * shelfSa * shelfAlpha)) /
             shelfA0;
    airA1_ = (2.0f * ((shelfA - 1.0f) - (shelfA + 1.0f) * shelfCw)) / shelfA0;
    airA2_ = ((shelfA + 1.0f) - (shelfA - 1.0f) * shelfCw -
              2.0f * shelfSa * shelfAlpha) /
             shelfA0;
  }
}

int StudioDelay::latencySamples() const { return static_cast<int>(delaySamples_); }

// ---------------------------------------------------------------------------
// process — the 20-mode dispatch
// ---------------------------------------------------------------------------

void StudioDelay::process(juce::AudioBuffer<float>& buffer) {
  if (rings_.empty() || sampleRate_ <= 0.0) return;
  const int numChannels = juce::jmin(buffer.getNumChannels(), kMaxChannels);
  const int numSamples = buffer.getNumSamples();
  const float fb = static_cast<float>(params_.feedback);
  // Tone knob high-cut (the shared-branch modes: Pitch/Tape/Worn Tape/
  // Phase): HALF-WAVE law -- darkening only above noon (2*tone-1 clamped
  // at 0), so the knob is bit-transparent at tone <= 0.5 (the house noon =
  // as-source convention, matching the P5 cascade re-centre). Depth 0.3
  // (Wave 0): the old 0.1 left the tone=1 pole at ~17.6 kHz -- above the
  // audible band a repeat lives in -- so the knob read weak above noon;
  // 0.3 lands the pole near 9.2 kHz (the source comment's own ear-flag).
  // Half-wave transparency below noon is unchanged (pinned behavior for the
  // biquad/cascade/BBD laws too).
  const float toneDark = juce::jmax(0.0f, 2.0f * static_cast<float>(params_.tone) - 1.0f);
  const float toneAlpha = 1.0f - 0.3f * toneDark;
  // Modulation depth in samples (Mod knob, scaled by density: wide = deeper).
  const float modDepth = static_cast<float>(
      kModWobbleMs * 0.001 * sampleRate_ * params_.mod * (1.0 + 0.25 * params_.density));
  const bool modOn = params_.mod > 0.0f;
  // Noise-LFO / resample phase law (Wave 0): the LFO advances at
  // modRateHz DIRECTLY -- the old *0.05 made the default rate (1 Hz) a
  // 0.05 Hz wrap, i.e. the Mod knob bit-dead in 12/17 modes at the default
  // ModRate. At modRate=0.5 each voice re-targets once per second and
  // interpolates between targets: a slow, musical random-walk vibrato.
  const float lfoRate = static_cast<float>(modRateHz(params_.modRate) / sampleRate_);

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
    float* airq = &airBiq_[4 * ch];  // Air shelf state (x1, x2, y1, y2)
    float* metal = &metal_[4 * ch];
    float* metal2 = &metal2_[4 * ch];  // Wave 5: Quartz overtone state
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
      const float sideSign = side ? -1.0f : 1.0f;
      if (useResample_) {
        // Pitch/Grain Waver/Lush (Wave 0 law, Wave 1 extension): the
        // resampler's read phase advances at the Mod Rate (rsPhaseStep_ =
        // modRateHz/sampleRate) and its resampled output rs IS SUMMED into
        // the tap modulation; the triangle term is the rate-driven LFO
        // (smooth -- no wrap click). Wave 1: the waver is an ALWAYS-ON
        // signature -- the base depth (pitchBaseSamp_, Wave 4 per-mode
        // scaled) runs at mod = 0 (the mode's character), and the Mod knob
        // adds modDepth-scale depth on top (it modulates the signature, it
        // does not create it).
        float rs = 0.0f;
        resampleTap(rs, dry,
                    &pitchBuf_[static_cast<size_t>(4 * ch)], &pitchPhase_[ch],
                    rsPhaseStep_);
        // Wave 2: band-limit `rs` before it reaches the tap (the
        // ConvolutionReverb kModTapTauMs one-pole law, kSigModSmoothMs).
        // `rs` is the resampled DRY -- it carries the signal's FULL bandwidth
        // into the tap, so on noise/percussive material the waver jittered at
        // audio rate (the "noisy/harsh" Mod ear-check). The one-pole passes
        // the waver band (mod rates <= 20 Hz) and strips the signal-rate
        // artefacts; the slow rs envelope (the pitch-waver character) rides
        // through. The tri term is already smooth and stays untouched.
        float& rsSm = rsSmooth_[static_cast<size_t>(ch)];
        rsSm += modSmoothA_ * (rs - rsSm);
        const float frac = std::fmod(pitchPhase_[ch], 1.0f);
        const float tri = 1.0f - 4.0f * std::fabs(frac - 0.5f);  // [-1, 1]
        const float wob = 0.5f * (tri + rsSm);
        const float amp = pitchBaseSamp_ + (modOn ? modDepth : 0.0f);
        // Wave 2 (the continuous-read law): the tap modulation is SMOOTH --
        // no integer quantisation. The Wave-1 integer steps repositioned the
        // whole echo read in +/-1-sample jumps; every step was a timing
        // discontinuity = a periodic tick whose rate scaled with the wobble
        // slew (the user ear-check: "periodic clickiness", not grain). The
        // continuous read is the repo's proven fix for exactly this class --
        // WetDelayBuffer.cpp:211-217 ("The linear interpolation removes the
        // jumps") and BbdDelay's continuous wow read (BbdDelay.cpp:189-199).
        // A smooth read is constant-envelope FM: the wow character survives,
        // the ticks are gone. The dirac pins that measured the old exact-read
        // law (TapeSaturationIsUnityAtSmallSignal,
        // SharedBranchToneDeepensAboveNoon) carry documented floor retunes;
        // the exact-read pins that survive the split (FactoryNoonEcho1Intact,
        // TapeFeedbackStaysAuthoritativeAtMaxFb) pass unchanged.
        tap += sideSign * (amp * wob);
      } else if (modOn) {
        if (useWobble_) {
          advanceWobble(lfoRate);
          tap += modDepth * wobbleSum() * sideSign;
        } else {
          advanceNoiseLFO(lfoRate);
          float lfo = noiseLfoSum();
          // Wave 2 (Quartz, mode 15): smooth the noise-LFO tap source through
          // the same kSigModSmoothMs one-pole (the ConvolutionReverb
          // kModTapTauMs law) -- the LCG voices' re-target kinks tick at high
          // ModRate -- and run it at half depth (kSigQuartzModWeight): the
          // full 288-sample waver is a heavy in-loop FM whose sideband
          // splatter on the glassy crystal peak read as "noisy/harsh". Half
          // weight keeps a clearly audible deep waver at a quarter of the FM
          // index. The other noise-LFO modes keep the raw law (their Mod was
          // not flagged).
          if (params_.mode == 15) {
            float& sm = lfoSmooth_[static_cast<size_t>(ch)];
            sm += modSmoothA_ * (lfo - sm);
            lfo = sm;
          }
          tap += modDepth * lfoSideScale_ * lfo * sideSign;
        }
      }
      // Wave 1: per-mode ALWAYS-ON signature tap laws (signature stages are
      // not gated behind Mod/Density/Duck -- those knobs modulate depth, they
      // never create the character).
      switch (params_.mode) {
        case 0: {  // Digital: triangle-LFO tap wobble (the WetDelayBuffer
                   // triangle law) -- the "clean but not Quartz" anchor; the
                   // half-period L/R phase offset (seedSignatureState) gives
                   // the gentle stereo-width character.
          digTriPhase_[static_cast<size_t>(ch)] += digTriStep_;
          if (digTriPhase_[static_cast<size_t>(ch)] >= 1.0f)
            digTriPhase_[static_cast<size_t>(ch)] -= 1.0f;
          const float fr = digTriPhase_[static_cast<size_t>(ch)];
          // Wave 2: CONTINUOUS triangle (the continuous-read law above --
          // the integer steps were the periodic tick). +/- kSigDigitalTriMs
          // samples of smooth triangle wobble, half-period L/R.
          tap += digTriSamp_ * (1.0f - 4.0f * std::fabs(fr - 0.5f));
          break;
        }
        case 5:
        case 10:
        case 18: {  // Tape transport: the TapeEcho 3-LFO wow/flutter (0.05 Hz
                    // wow + 0.7 Hz + 4.3 Hz flutter, weights 0.57/0.29/0.14),
                    // always on. Worn Tape runs the deeper kSigTapeWowDuckMs
                    // depth (tapeWowSamp_, set in setParams). Wave 6: Opto
                    // Tape (18) runs the same transport at the Tape depth --
                    // the tap is a read-position modulation (gain-neutral),
                    // so the loop-write law above is untouched (the
                    // stability law).
          float wow = 0.0f;
          for (int v = 0; v < 3; ++v) {
            tapeWowPhase_[static_cast<size_t>(ch)][v] += tapeWowInc_[v];
            if (tapeWowPhase_[static_cast<size_t>(ch)][v] >= 1.0)
              tapeWowPhase_[static_cast<size_t>(ch)][v] -= 1.0;
            // float sin (Wave-1 CPU law): the product is integer-quantised
            // below, so float-precision wow is indistinguishable here.
            wow += kSigTapeWowWeight[v] *
                   std::sin(2.0f * static_cast<float>(M_PI) *
                            tapeWowPhase_[static_cast<size_t>(ch)][v]);
          }
          // Wave 2: CONTINUOUS wow (the continuous-read law above -- the
          // integer steps were the periodic tick, worst on the 4.3 Hz flutter
          // at up to ~45 steps/s).
          tap += sideSign * tapeWowSamp_ * wow;
          break;
        }
        case 8: {  // Drifter: organic band-limited random-walk drift (the
                   // StudioChorus organic law; per-channel walk positions,
                   // decorrelated by the 0.37 seed offset).
          organicPhase_[static_cast<size_t>(ch)] += organicStep_;
          if (organicPhase_[static_cast<size_t>(ch)] >= 1.0f)
            organicPhase_[static_cast<size_t>(ch)] -= 1.0f;
          const float op = organicPhase_[static_cast<size_t>(ch)] * 1024.0f;
          const int oi = static_cast<int>(op) & 1023;
          const float ofr = op - static_cast<float>(oi);
          const float ov =
              organicTable_[static_cast<size_t>(oi)] * (1.0f - ofr) +
              organicTable_[static_cast<size_t>((oi + 1) & 1023)] * ofr;
          // SMOOTH fractional drift (the measured law, Wave 1): Drifter's
          // resonant biquad (Q=0.8) turns INTEGER-step phase discontinuities
          // into peak overshoot (+1.5 dB at the BiquadNoon steady-sine probe
          // -- measured), while a smooth drift is constant-envelope FM. Drifter
          // carries no impulsive (dirac-peak) pin, so the smooth read is safe
          // here; the dirac-pin modes keep integer steps (see case 0/5/10).
          tap += sideSign * ghostDriftSamp_ * ov;
          break;
        }
        default:
          break;
      }
      if (tap < 1.0f) tap = 1.0f;

      // Wave 4: every mode reads through the same continuous linear readAt.
      // Quartz's Lagrange-5 read (Wave 1) measured as the dominant Mod-on
      // noise source: the 5th-order kernel's variance modulates at the moving
      // read point on wideband material (HF excess +6.4% over Digital at
      // Mod=0.5); readAt's kernel variance is the engine-wide floor every
      // other mode already shares (within +0.7% after the kSigQuartzModWeight
      // cut). At whole-number taps the two laws are bit-identical, so Mod=0
      // is unchanged.
      float delayed = readAt(ring, w, tap);
      // Taps A-D: 4 extra taps at related times (a small mix), each enable-able.
      // Read from the same ring at a fraction/multiple of the base tap -- but
      // summed into the WET OUTPUT at the end of the cell (after the loop
      // write below), NOT into this recirculating read: the tap fracs
      // (0.50/0.33/1.50/2.00) all phase-align at f = 100/T Hz, so an in-loop
      // tap sum multiplies the loop gain by (1 + sum of the enabled tapMix)
      // -- 1.6x (Single) / 2.2x (Quad) -- and the loop runs away for
      // fb >= 0.625 / 0.455 (kMaxFeedback 0.9 is reachable and there is no
      // output clamp). Out of the loop the taps are a pure feed-forward mix
      // and the stability law (fb*loss < 1) holds at every knob corner.
      // Quad style (4): the multi-head tape -- the taps are the main event,
      // so they're mixed harder.
      float tapWet = 0.0f;
      if (params_.tapA || params_.tapB || params_.tapC || params_.tapD) {
        const float tapMix = (params_.style == 4) ? kTapMix * 2.0f : kTapMix;
        if (params_.tapA) tapWet += tapMix * readAt(ring, w, tap * (float)kTapAFrac);
        if (params_.tapB) tapWet += tapMix * readAt(ring, w, tap * (float)kTapBFrac);
        if (params_.tapC) tapWet += tapMix * readAt(ring, w, tap * (float)kTapCFrac);
        if (params_.tapD) tapWet += tapMix * readAt(ring, w, tap * (float)kTapDFrac);
      }

      // DC blocker (armed in the production chain): a REAL per-channel
      // one-pole (the Delay.cpp:405-413 form) -- the old `(1-a)*delayed`
      // was a stateless ~0.99 scalar gain that removed no DC.
      if (params_.dcBlock) {
        const float a = static_cast<float>(dcA_);
        const float ny = (1.0f - a) * dcY1_[static_cast<size_t>(ch)] +
                         (1.0f - 0.5f * a) * (delayed - dcX1_[static_cast<size_t>(ch)]);
        dcY1_[static_cast<size_t>(ch)] = ny;
        dcX1_[static_cast<size_t>(ch)] = delayed;
        delayed = ny;
      }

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
        // signature switch below) so its ~4x depth can't enter the feedback.
        // Analog (Wave 1): capstan-style cutoff wobble -- the LFO sways the
        // cutoff +/- kSigAnalogWowDepth at kSigAnalogWowHz (the Delay.cpp
        // magnetic capstan coupling idea at a FIXED rate: an always-on
        // running-machine character). Q=0.7 keeps |H| <= Q at any sway
        // (passive -- the loop law holds).
        float f = biqFreq_;
        if (params_.mode == 16) {
          analogWowPhase_[static_cast<size_t>(ch)] +=
              static_cast<float>(analogWowInc_);
          if (analogWowPhase_[static_cast<size_t>(ch)] >= 1.0f)
            analogWowPhase_[static_cast<size_t>(ch)] -= 1.0f;
          f *= 1.0f + static_cast<float>(kSigAnalogWowDepth) *
                          std::sin(2.0f * static_cast<float>(M_PI) *
                                   analogWowPhase_[static_cast<size_t>(ch)]);
        }
        resonantBiquadLp(y, y, f, biqQ_, biq);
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

      // Diffusion (allpass), scaled by density (wide = deeper). Phase's
      // ladder is NOT here: Wave 1 moved it to the wet-side parallel blend
      // (always-on at defaults; the in-loop version was density-gated, which
      // is half of why it was bit-identical to Digital). Mode 14 now takes
      // the generic 4-vs-13 law like every other mode.
      if (diffusionOn_) {
        const float dg = 0.9f;  // allpass gain (< 1 for stability)
        const bool big = params_.diffSize >= 0.5f;  // DIFF Size: 4-state .. 13-stage
        if (params_.mode == 7) {  // Bloom (Wave 0): honors the
                                         // 4-vs-13 law like the other modes --
                                         // the dense 13+4 stack only at the big
                                         // size, the 4-state ladder below it
                                         // (the old hardcoded 13+4 ignored the
                                         // knob).
          if (big) {
            thirteensAllpass(y, y, dg, a13);
            fourStateAllpass(y, y, dg, a4);
          } else {
            fourStateAllpass(y, y, dg, a4);
          }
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

      // Level follower (LoFi/Bloom): a loop normaliser.
      if (useLevelFol_)
        levelFollower(y, y, fol);

      // Lush (Wave 1): normalised companding VCA (the NE570 flavour):
      // g = (1+ref)/(1+thr) -- unity at the reference level (the steady
      // probes read transparent), compresses above, lifts the quietest
      // material gently -- the "fatter than Pitch" character. In-loop but
      // passive: g <= 1+ref = 1.05 -> loop gain <= 0.9*1.05 < 1 at the clamp.
      if (params_.mode == 13) {
        const float ax = std::fabs(y);
        float thr = richThr_[static_cast<size_t>(ch)];
        // Wave 4: ~42 ms release (was ~10 ms) -- the compander breathes
        // audibly at defaults instead of tracking the level invisibly fast.
        thr -= thr * 0.0008f;
        if (thr < ax) thr = (ax - thr) * 0.2f + thr;
        richThr_[static_cast<size_t>(ch)] = thr;
        y *= (1.0f + static_cast<float>(kSigRichCompRef)) / (1.0f + thr);
      }

      // FET (Wave 6, mode 4): the GENERIC FET compressor's four-amp sum IN
      // the LOOP (the Compressor_Fet detectorFet shape at fixed emulation
      // times): a FAST peak pair (the transient clamp/punch) + a SLOW energy
      // pair (power metric, sqrt-recovered -- the held body), both fed from
      // the FEEDBACK tap (detection runs on the already-compressed level --
      // the classic's softer-than-feed-forward settle), blended 50/50, through
      // the JFET parabolic GR law (the fetLawDb shape: parabolic entry, zero
      // slope at the ratio-set ceiling -- re-anchored deeper, the mode-18
      // fixed-depth precedent) with the slow leg's program-dependent ratio
      // swell (up to +3 dB the deeper the body is gripped). The curves are
      // static functions of the detector level -> LUT lookups (prepare()).
      // Downward only (g <= 1) and EXACTLY unity below the knee (the
      // hot-signal gating, the mode-18 precedent) -> the loop gain stays
      // <= fb < 1 at the clamp.
      if (params_.mode == 4) {
        const float mag = std::fabs(y) *
                          juce::jmin(1.0f, fetGrPrev_[static_cast<size_t>(ch)]);
        float& fE = fetFast_[static_cast<size_t>(ch)];
        fE += (mag > fE ? fetFastAtkA_ : fetFastRelA_) * (mag - fE);
        float& lE = fetSlow_[static_cast<size_t>(ch)];
        const float powF = mag * mag;
        lE += (powF > lE ? fetSlowAtkA_ : fetSlowRelA_) * (powF - lE);
        const float nF = (fE + 1e-6f) * fetInvThr_;
        const float nL =
            (std::sqrt(std::max(lE, 1e-12f)) + 1e-6f) * fetInvThr_;
        const float g =
            0.5f * (fetGrAt(fetGrFastLut_, nF) + fetGrAt(fetGrSlowLut_, nL));
        y *= g;
        fetGrPrev_[static_cast<size_t>(ch)] = g;
        // Wave-7 makeup memory: the squash is baked in at the first
        // recirculating write and later echoes recirculate at unity gain, so
        // an output-time-only key would miss them -- (1 - g) rides a
        // fast-follow/slow-release envelope (kSigFetMakeupRelMs) that carries
        // the lift across the echo train. Exactly 0 while the detector is
        // gated (g == 1) -> quiet material never charges it.
        float& mE = fetMkEnv_[static_cast<size_t>(ch)];
        const float mTgt = 1.0f - g;
        mE = (mTgt > mE) ? mTgt : mE + fetMkRelA_ * (mTgt - mE);
      }

      // Opto (Wave 3, mode 18; Wave 6: mode 11 "Opto" shares the law + the
      // constants): the OPTO compressor's detector law in the
      // LOOP (the Compressor_Opto detectorOpto law): a fast LED follows the
      // signal POWER (x^2 -- the photocell metric), a slow cell follows the
      // LED (charge = attack, recovery = release -- the optical lag), and
      // the GR curve is the optical cell's soft family. Downward only (gr <= 1), so
      // the loop gain stays <= fb < 1 at the clamp (the allpass-loop-
      // stability law). Hot material is squeezed program-dependently; quiet
      // material passes below the knee untouched.
      if (params_.mode == 11 || params_.mode == 18) {
        const float pw = y * y;
        optoLed_[static_cast<size_t>(ch)] +=
            optoLedA_ * (pw - optoLed_[static_cast<size_t>(ch)]);
        if (optoLed_[static_cast<size_t>(ch)] > optoCell_[static_cast<size_t>(ch)])
          optoCell_[static_cast<size_t>(ch)] +=
              optoAtkA_ * (optoLed_[static_cast<size_t>(ch)] -
                           optoCell_[static_cast<size_t>(ch)]);
        else
          optoCell_[static_cast<size_t>(ch)] +=
              optoRelA_ * (optoLed_[static_cast<size_t>(ch)] -
                           optoCell_[static_cast<size_t>(ch)]);
        const float nn =
            (std::sqrt(std::max(optoCell_[static_cast<size_t>(ch)], 1e-12f)) +
             1e-6f) * optoInvThr_;
        // Wave-7: the applied gain keys the wet-side program-dependent
        // makeup (case 11/18); the loop write above already used the
        // compressed y, so the makeup cannot recirculate.
        float gOpto = 1.0f;
        if (nn > 1.0f) {
          gOpto = 1.0f / (1.0f + (nn - 1.0f) *
                                      static_cast<float>(kSigOptoDepth));
          y *= gOpto;
        }
        // Makeup memory (the FET note applies): (1 - g) rides a
        // fast-follow/slow-release envelope so the lift persists across the
        // echo train; exactly 0 while the cell stays below the knee.
        float& mE = optoMkEnv_[static_cast<size_t>(ch)];
        const float mTgt = 1.0f - gOpto;
        mE = (mTgt > mE) ? mTgt : mE + optoMkRelA_ * (mTgt - mE);
      }

      // Ducking -- Wave 4 GLOBAL: side-chain duck on the wet in every mode
      // (useDuck_ excludes only Trance Gate 19; the depth guard keeps 0
      // bit-transparent -- the sidechainLevel() state is shared with case 19,
      // so running both there would double-advance the detector).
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
      // BBD family (Wave 1): accumulating chip noise ADDED AT THE WRITE (the
      // BbdDelay P4a law) so it recirculates and the tails get progressively
      // noisier; sqrt(1-fb^2)-scaled (precomputed in setParams) so the
      // accumulated floor stays ~constant at every feedback.
      float loopFeed = y + 0.5f * cross;
      if (useBbd_) {
        // Wave 2: the write-noise source rides a one-pole (kSigBBDNoiseLpHz,
        // per-channel state; the xorshift stream stays shared) -- the raw
        // white read as HF hiss in BBD/Grain Waver/BBD Squash; 3 kHz keeps the chip
        // grit. The accumulating-floor law is unchanged (the pins measure a
        // floor, not a spectrum).
        float& nl = bbdNoiseLp_[static_cast<size_t>(ch)];
        nl += bbdNoiseLpA_ * (xorshiftUnit(bbdNoiseSt_) - nl);
        loopFeed += nl * bbdNoiseAmpS_;
      }
      data[w] = dry + fb * loopFeed;
      // Wave 1: per-mode ALWAYS-ON wet signature stages (OUT of the feedback
      // loop -- the stability law; the loop write above is the pre-wave law
      // plus the BBD write noise). Every mode's signature is its documented
      // personality made audible at engine defaults; the Mod/Density knobs
      // modulate depth, they never create the character.
      float wet = y;
      switch (params_.mode) {
        case 2:
        case 3:
        case 6: {
          // BBD: S&H grain hold (the BbdDelay P4c law -- held between virtual
          // clock ticks, blended DIRECTLY; the hold stays OUT of the feedback
          // loop per the BbdDelay stability lesson) + clock feedthrough (the
          // bbdchorus charge-injection impulse per clock edge).
          const bool tick = (++bbdShCnt_ >= bbdClockDiv_);
          if (tick) {
            bbdShCnt_ = 0;
            bbdHold_[static_cast<size_t>(ch)] = wet;
          }
          // Wave 4: BBD Squash (6) runs a coarser, more crushed grain (its
          // own blend) so the two BBD-family chains don't share one texture.
          // Wave 5: Grain Waver (3) gets its own 0.52 blend too (the user
          // ear-check: at Mod=0 the SHARED bed masked its glide -- the glide
          // must be heard first); BBD (2) keeps the shared kBBDGrainBlend.
          const float gb = (params_.mode == 6)
                               ? static_cast<float>(kSigBBDGrainSquashBlend)
                               : (params_.mode == 3
                                      ? static_cast<float>(kSigBBDGrainWaverBlend)
                                      : static_cast<float>(kBBDGrainBlend));
          wet = gb * bbdHold_[static_cast<size_t>(ch)] + (1.0f - gb) * wet;
          if (tick) wet += static_cast<float>(kSigClockFeedthrough);
          if (params_.mode == 6) {
            // BBD Squash: the NE570 compander pump (the bbdchorus compressor/
            // expander law, downward only): the fast-vs-slow envelope
            // mismatch IS the breathing -- g = min(1, slow/max(fast, floor))
            // <= 1 (passive); a steady level drives g -> 1.
            const float ax = std::fabs(wet);
            compFast_[static_cast<size_t>(ch)] +=
                compFastA_ * (ax - compFast_[static_cast<size_t>(ch)]);
            compSlow_[static_cast<size_t>(ch)] +=
                compSlowA_ * (ax - compSlow_[static_cast<size_t>(ch)]);
            wet *= std::min(1.0f,
                            compSlow_[static_cast<size_t>(ch)] /
                                std::max(compFast_[static_cast<size_t>(ch)], 1e-3f));
          }
          break;
        }
        case 4: {
          // FET: the Wave-5 warmth whisper repurposed (axis-A dose -- a touch
          // of even-order body under the FET squeeze; the family dirt ladder
          // keeps FET above Digital and far below Analog) + the edge colour
          // (the "fast and edgy" compressor signature): wet-side soft-clip
          // tanh(k*y)/k -- odd-order harmonics at hot levels, unity slope at
          // zero (the small-signal gate stays exact), out of the loop (the
          // stability law).
          wet = warmthStep(wet, ch);
          wet = std::tanh(static_cast<float>(kSigFetColorK) * wet) /
                static_cast<float>(kSigFetColorK);
          // Wave-7 program-dependent makeup (the header's kSigFetMakeupK
          // note): the engagement-memory envelope (fetMkEnv_) -- EXACTLY
          // unity at the gated small signal (env == 0), lifting the hot
          // echoes the in-loop squeeze parked under the sibling modes.
          // Wet-side, after the colour stages (a linear post-colour gain
          // leaves the dirt ratio scale-invariant), OUT of the loop (the
          // stability law).
          wet *= 1.0f + static_cast<float>(kSigFetMakeupK) *
                            fetMkEnv_[static_cast<size_t>(ch)];
          break;
        }
        case 11: {
          // Opto (Wave 6): the repurposed warmth whisper (the in-loop optical
          // detector alone measures 0.00000 on the dirt ladder -- a static GR
          // on steady material adds no harmonics); the dose keeps the rung
          // between Bloom and Analog. Wet-only, out of the loop (the
          // stability law); the detector core above is untouched.
          wet = warmthStep(wet, ch);
          // Wave-7 program-dependent makeup (the shared optical detector's
          // engagement memory, kSigOptoMakeupK): exactly unity while the
          // cell is below the knee (env == 0); wet-side, out of the loop.
          wet *= 1.0f + static_cast<float>(kSigOptoMakeupK) *
                            optoMkEnv_[static_cast<size_t>(ch)];
          break;
        }
        case 5:
        case 10:
        case 18: {
          // Tape: the NAB head+core law (the Delay.cpp tapeCoreStep law:
          // E shelf -> tanh core -> D = 1/E; unity small-signal) + the 15 kHz
          // ceiling (blended -- the dirac tolerance) + the hiss bed (the
          // TapeEcho noise-bed law). Worn Tape adds the splice dropouts and
          // runs the louder bed (so it differs from Tape at Duck=0). Wave 6:
          // Opto Tape (18) runs the SAME stack at its OWN core detune
          // (tapeCoreG_ = kSigOptoTapeCoreGain -- a different realised knee,
          // not Tape's character) plus a gentle optical-smoothness whisper
          // under it -- wet-side only, AFTER the loop write above: the
          // optical detector core is untouched (the loop gain law) and
          // neither the saturation nor the bed can recirculate (the
          // wet-side-only fence; the OptoTapeTapeStackIsWetSideOnly pin).
          wet = tapeCoreStep(wet, ch);
          float& cs = tapeCeilSt_[static_cast<size_t>(ch)];
          cs += tapeCeilAlpha_ * (wet - cs);
          wet += static_cast<float>(kSigTapeCeilMix) * (cs - wet);
          bedRng_ = bedRng_ * 1664525u + 1013904223u;
          const float white =
              static_cast<float>(bedRng_ >> 8) / 8388607.5f - 1.0f;
          hissSt_[static_cast<size_t>(ch)] +=
              hissCoef_ * (white - hissSt_[static_cast<size_t>(ch)]);
          wet += hissSt_[static_cast<size_t>(ch)] * tapeBedAmp_;
          if (params_.mode == 10) {
            // Splice dropouts (the TapeEcho law): LCG-triggered 5-30 ms
            // notches, depth floor -12 dB (0.2512), 0.25 glide.
            if (notchRem_[static_cast<size_t>(ch)] > 0) {
              --notchRem_[static_cast<size_t>(ch)];
              if (notchRem_[static_cast<size_t>(ch)] == 0)
                notchTgt_[static_cast<size_t>(ch)] = 1.0f;
            } else if (notchProb_ > 0.0 &&
                       (notchRng_ = notchRng_ * 1664525u + 1013904223u) <
                           notchThreshold_) {
              const int ms = 5 + static_cast<int>(notchRng_ % 26u);
              notchRem_[static_cast<size_t>(ch)] = std::max(
                  1, static_cast<int>(ms * sampleRate_ / 1000.0));
              notchTgt_[static_cast<size_t>(ch)] =
                  0.2512f +
                  0.7488f * static_cast<float>((notchRng_ >> 16) & 0xffu) / 255.0f;
            }
            notchCur_[static_cast<size_t>(ch)] +=
                0.25f * (notchTgt_[static_cast<size_t>(ch)] -
                         notchCur_[static_cast<size_t>(ch)]);
            wet *= notchCur_[static_cast<size_t>(ch)];
          }
          if (params_.mode == 18)
            // The optical-smoothness whisper (mode 18 only -- Tape/Worn carry
            // no warmth): the silky even-order dose between 18's two parents,
            // on top of the (detuned) tape core. Small-signal transparent by
            // the warmthStep law; silence stays bit-identical (y=0 -> 0).
            wet = warmthStep(wet, ch);
          if (params_.mode == 18)
            // Wave-7 program-dependent makeup (kSigOptoMakeupK -- the shared
            // optical detector's engagement memory): exactly unity while the
            // cell is below the knee (env == 0); wet-side, AFTER the tape
            // stack (the stack's small-signal unity law is untouched -- the
            // makeup is linear and inert at quiet), out of the loop.
            wet *= 1.0f + static_cast<float>(kSigOptoMakeupK) *
                              optoMkEnv_[static_cast<size_t>(ch)];
          break;
        }
        case 7: {
          // Bloom: the reverse-gate-flavoured inverted envelope -- the
          // fast-vs-slow envelope mismatch drives the gain (dip at an onset,
          // bloom through a decay: the dub reverse-throw swell). Steady state
          // converges to EXACTLY unity (both envelopes see the same mean), so
          // the steady-probe pins read transparent. Wet-only, clamped [0.5,1.5].
          const float ax = std::fabs(wet);
          const float eF = revEnvF_[static_cast<size_t>(ch)];
          const float eS = revEnvS_[static_cast<size_t>(ch)];
          revEnvF_[static_cast<size_t>(ch)] =
              eF + (ax > eF ? revFastA_ : revRelA_) * (ax - eF);
          revEnvS_[static_cast<size_t>(ch)] =
              eS + (ax > eS ? revSlowA_ : revSlowRelA_) * (ax - eS);
          const float g = 1.0f + static_cast<float>(kSigRevEnvK) *
                                    (revEnvS_[static_cast<size_t>(ch)] -
                                     revEnvF_[static_cast<size_t>(ch)]);
          wet *= std::min(1.5f, std::max(0.5f, g));
          // Wave 5: the warmth whisper rides under the swell (before the
          // smear, so the diffusion colours the warmed signal -- Bloom is the
          // family's warm-carrier lane; the swell law above is untouched).
          wet = warmthStep(wet, ch);
          // Wave 4: always-on gentle wet-side diffusion smear (4-state
          // allpass, |H|=1 -- level-safe). The envelope gain alone converges
          // to unity at steady state, which measured as "Bloom ~ Digital" on
          // sustained material; the smear keeps the repeats diffuse and lush
          // even when the swell flattens (no hiss/grain/waver -- the Digital
          // family's clean-but-swelling lane).
          fourStateAllpass(wet, wet, static_cast<float>(kSigBloomSmearFeedback),
                           &bloomAp_[4 * ch]);
          break;
        }
        case 8: {
          // Drifter: the quiet half-time ghost tap (the dub lattice -- a low
          // copy of the line read at half the tap, so every echo grows a
          // faster ghost under it).
          wet += static_cast<float>(kSigGhostTapLevel) *
                 readAt(ring, w, tap * 0.5f);
          break;
        }
        case 9: {
          // LoFi: DIGITAL lo-fi -- the 24 kHz hold + 12-bit quantise + TPDF
          // dither (the WetDelayBuffer law; the hold is wet-only, the loop
          // stays clean digital).
          const bool tick = (++lofiCnt_ >= lofiDiv_);
          if (tick) {
            lofiCnt_ = 0;
            lofiHold_[static_cast<size_t>(ch)] = wet;
          }
          wet = quantizeDither(lofiHold_[static_cast<size_t>(ch)],
                               static_cast<float>(kSigLoFiLevels),
                               ditherPair(lofiRng_) * lofiDitherAmp_);
          break;
        }
        case 12: {
          // Shiny Tape: the chrome-tape character -- metallic peak (wet-only,
          // the pre-wave law -- with the re-centred cutoffs the LP passes
          // 2.5 kHz, and the implemented ~4.2x peak in the loop would drive
          // the loop gain to ~4x fb) + extended-HF gloss + bias-oscillator
          // leak + asymmetric chrome saturation + clock feedthrough ticks.
          metallicPeak(wet, wet, chromePeakCoef_.data(), metal);
          // Wave 4: extended-HF gloss -- a first-order shelf at kSigChromeGlossHz
          // (+kSigChromeGlossMix of the wet-minus-lowpassed): the chrome-tape
          // sheen. NO hiss bed (that is Tape's territory).
          {
            float& gl = chromeGloss_[static_cast<size_t>(ch)];
            gl += glossA_ * (wet - gl);
            wet += static_cast<float>(kSigChromeGlossMix) * (wet - gl);
          }
          ringPhase_[static_cast<size_t>(ch)] +=
              static_cast<float>(ringModInc_);
          if (ringPhase_[static_cast<size_t>(ch)] >= 1.0f)
            ringPhase_[static_cast<size_t>(ch)] -= 1.0f;
          // Wave 4: the 3137 Hz ring-mod reframed as BIAS-OSCILLATOR LEAK --
          // same frequency, but the depth scales with Comp/colorDrive so it
          // reads as bias bleed rather than a fixed chorus; kSigChromeBiasFloor
          // keeps a little of it at colorDrive = 0 (the always-on house law).
          const float ringDepth =
              static_cast<float>(kSigChromeRingDepth) *
              (static_cast<float>(kSigChromeBiasFloor) +
               static_cast<float>(params_.colorDrive));
          wet *= 1.0f + ringDepth *
                            std::sin(2.0f * static_cast<float>(M_PI) *
                                     ringPhase_[static_cast<size_t>(ch)]);
          const float ax = std::fabs(wet);
          // Wave 4: asymmetric chrome saturation -- polarity-dependent knees
          // (HIGHER than the old symmetric 0.8 rail: +kSigChromeKneePos /
          // -kSigChromeKneeNeg) into the shared kSigChromeClipCeiling; the
          // asymmetry adds the even-order chrome colouration.
          const float knee =
              (wet >= 0.0f) ? static_cast<float>(kSigChromeKneePos)
                            : static_cast<float>(kSigChromeKneeNeg);
          if (ax > knee) {
            const float ceil = static_cast<float>(kSigChromeClipCeiling);
            const float over = (ax - knee) / (ceil - knee);
            const float yy = knee + (ceil - knee) * std::tanh(over);
            wet = (wet < 0.0f) ? -yy : yy;
          }
          if (++chromeCnt_ >= chromeClockDiv_) {
            chromeCnt_ = 0;
            wet += static_cast<float>(kSigClockFeedthrough);
          }
          break;
        }
        case 14: {
          // Phase: the LFO-driven allpass ladder in a PARALLEL blend --
          // every section is |H| = 1 (SRFilters firstOrderAllPass law), so the
          // blend is bounded (<= 1 + kSigPhaserMix) and the loop is untouched;
          // diffSize scales the section count (the Wave 0 2/4 law), Mod and
          // Density deepen the coefficient sweep (phaserDepth_, setParams).
          phaserPhase_[static_cast<size_t>(ch)] += phaserInc_;
          if (phaserPhase_[static_cast<size_t>(ch)] >= 1.0f)
            phaserPhase_[static_cast<size_t>(ch)] -= 1.0f;
          const int sections = (params_.diffSize >= 0.5f) ? 4 : 2;
          // Wave-1 CPU law: ONE float sin/cos pair per sample + the
          // angle-addition identity against the precomputed per-section
          // offsets (prepare), instead of a double cos per section per sample.
          const float phTh = 2.0f * static_cast<float>(M_PI) *
                             phaserPhase_[static_cast<size_t>(ch)];
          const float phSn = std::sin(phTh), phCs = std::cos(phTh);
          float v = wet;
          for (int s = 0; s < sections; ++s) {
            const double c = juce::jlimit(
                0.08, 0.97,
                kSigPhaserACenter -
                    static_cast<double>(phaserDepth_) *
                        (static_cast<double>(phCs) *
                                 phaserCosOff_[static_cast<size_t>(s)] -
                         static_cast<double>(phSn) *
                                 phaserSinOff_[static_cast<size_t>(s)]));
            phaserAllpass(v, v, static_cast<float>(c), ph + 2 * s);
          }
          wet += static_cast<float>(kSigPhaserMix) * v;
          break;
        }
        case 15: {
          // Quartz: the glassy crystal peaks (wet-only peaking) -- zero
          // grain/noise by design, the surgical opposite of BBD/LoFi. Wave 5:
          // the warmth whisper (half FET's k -- tonal only, still surgical)
          // THEN the 10 kHz sparkle + the in-band quartz overtone (the 10 kHz
          // peak is out of band for harmonic material; crystal plates carry
          // overtone structure). LTI peaks only: still zero grain/noise.
          wet = warmthStep(wet, ch);
          metallicPeak(wet, wet, quartzPeakCoef_.data(), metal);
          metallicPeak(wet, wet, quartzOverCoef_.data(), metal2);
          break;
        }
        case 16: {
          // Analog: Wave 5 -- the even-order warmth whisper (the 2nd-harmonic
          // "warmth" tanh's odd order cannot give) INTO the deeper saturation
          // (unity small-signal slope -- tanh(gx)/g; distinct from Drifter: no
          // shimmer/drift, from Tape: no tape-law bed) INTO the low-mid BODY
          // boost -- the body rides POST-saturation on purpose: a one-pole
          // lowpass copy mixed in (the chromeGloss_ shelf law mirrored) costs
          // no tanh drive, so the dirt ladder keeps Analog clearly under
          // Squash's 0.0098 while the body still adds the warm 200-400 Hz
          // weight. No hiss bed, no transport wow beyond the existing capstan,
          // no BBD grain (fences).
          wet = warmthStep(wet, ch);
          wet = std::tanh(static_cast<float>(kSigAnalogSatGain) * wet) /
                static_cast<float>(kSigAnalogSatGain);
          float& body = analogBody_[static_cast<size_t>(ch)];
          body += analogBodyA_ * (wet - body);
          wet += static_cast<float>(kSigAnalogBodyMix) * body;
          break;
        }
        case 17: {
          // Tremolo (Wave 3): the engine's first AMPLITUDE modulator -- a
          // triangle LFO at the Mod Rate gates the wet gain (the bbdchorus
          // lfos triangle law run as an amplitude gate). Always-on: at
          // Mod=0 the base depth (kSigTremBaseDepth) still pulses; the Mod
          // knob scales it to a full gate. Amplitude-domain and continuous
          // (no tap steps -> no click trains, the Wave-2A law).
          tremPhase_[static_cast<size_t>(ch)] += gateStep_;
          if (tremPhase_[static_cast<size_t>(ch)] >= 1.0f)
            tremPhase_[static_cast<size_t>(ch)] -= 1.0f;
          const float fr = tremPhase_[static_cast<size_t>(ch)];
          const float tri = 1.0f - 4.0f * std::fabs(fr - 0.5f);  // [-1, 1]
          // gate in [1 - depth, 1]: triangle lows close, highs open.
          wet *= 1.0f - 0.5f * tremDepth_ * (1.0f - tri);
          break;
        }
        case 19: {
          // Trance Gate (Wave 3): the Duck family's RHYTHMIC gate -- a
          // rate-locked 8-step pattern (one cycle per Mod Rate period) x the
          // side-chain dip (the duck stage's 3-band detector via
          // sidechainLevel) through a hard attack/release envelope (the dub/
          // trance chop). The Duck knob is the gate DEPTH (tranceDepth_,
          // setParams); the pattern chop itself is always-on, so the mode
          // sounds like Trance Gate at Duck=0. Wet-side (out of the loop):
          // the loop write above is untouched -> stability trivial.
          trancePhase_[static_cast<size_t>(ch)] += gateStep_;
          if (trancePhase_[static_cast<size_t>(ch)] >= 1.0f)
            trancePhase_[static_cast<size_t>(ch)] -= 1.0f;
          const int patStep =
              static_cast<int>(trancePhase_[static_cast<size_t>(ch)] * 8.0f) & 7;
          const float pat = static_cast<float>(kSigTrancePattern[patStep]);
          const float scDip =
              std::min(sidechainLevel(dry) * 4.0f, 1.0f);
          const float target = pat * (1.0f - tranceDepth_ * scDip);
          float& env = tranceEnv_[static_cast<size_t>(ch)];
          env += (target > env ? tranceAtkA_ : tranceRelA_) * (target - env);
          wet *= env;
          break;
        }
        default:
          break;  // no wet signature: the loop value IS the wet
      }
      // Taps A-D join the wet HERE -- after the signature stages and the
      // loop write (out of the feedback loop; see the read site above) -- and
      // before Air, so the shelf colours the taps like the rest of the
      // repeats. The character difference vs the old in-loop sum: the taps no
      // longer recirculate through the EQ/LP/colour stages, they are a clean
      // feed-forward read of the (stable) loop content.
      wet += tapWet;
      // Air: wet-side RBJ high-shelf on the repeats (OUT of the feedback loop
      // -- the same stability law as the Wave-1 signature stages; the loop
      // write above is untouched). Mode-independent: all 20 modes get the
      // sparkle. air == 0 skips the stage bit-identically (the airOn_ gate).
      if (airOn_) {
        const float yn = airB0_ * wet + airB1_ * airq[0] + airB2_ * airq[1] -
                         airA1_ * airq[2] - airA2_ * airq[3];
        airq[1] = airq[0];
        airq[0] = wet;
        airq[3] = airq[2];
        airq[2] = yn;
        wet = yn;
      }
      out[i] = wet;
      w = (w + 1) & mask;
    }
    ring.write = w;
  }

  // Stereo WIDTH of the wet (M/S fold, scheme (a) -- the RackDelay.cpp law
  // verbatim): w = 2*width, so the guard skips the fold exactly at width=0.5
  // (native stereo, bit-identical to the pre-width path); width=0 collapses to
  // the mono mid on both channels, width=1 doubles the side. Post-stereo-sum,
  // a couple of mul/adds per sample pair (no allocation); mono lanes inert.
  if (numChannels > 1) {
    const float w = 2.0f * static_cast<float>(params_.width);
    if (w != 1.0f) {
      float* const outL = buffer.getWritePointer(0);
      float* const outR = buffer.getWritePointer(1);
      for (int i = 0; i < numSamples; ++i) {
        const float l = outL[i], r = outR[i];
        const float m = 0.5f * (l + r);
        const float s = 0.5f * (l - r);
        outL[i] = m + w * s;
        outR[i] = m - w * s;
      }
    }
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
