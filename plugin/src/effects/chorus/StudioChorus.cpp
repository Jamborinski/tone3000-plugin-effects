// StudioChorus.cpp
// come from Choroboros (EsotericShadow, GPLv3) modulated-delay chorus core.

#include "StudioChorus.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr double kTwoPi = 6.283185307179586;
constexpr double kPi = 3.14159265358979323846;
}  // namespace

//==============================================================================
// StudioChorus
//==============================================================================
void StudioChorus::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;

  // Ring-buffer sizing: 40 ms max delay + the 5th-order interpolation window.
  // 40 ms (not the old 30 ms) so the full 2..35 ms Delay-knob base is usable
  // (35 ms base + up to ~10 ms Depth term) without clamping. At 192 kHz this is
  // 7680 + 8 = 7688 -> 8192, which is exactly kMaxRingSize (no growth).
  maxDelaySamples_ = static_cast<int>(std::ceil(sampleRate_ * 0.040));
  const int needed = maxDelaySamples_ + 8;
  int size = 1;
  while (size < needed && size < static_cast<int>(kMaxRingSize))
    size <<= 1;
  bufferSize_ = std::max(2, size);
  bufferMask_ = bufferSize_ - 1;
  // Defensive: keep the Lagrange-5th fractional read (which needs ~2 samples
  // ahead of i0) from wrapping past the ring at very high sample rates.
  // No-op at 192 kHz (5760 < 8192 - 8).
  maxDelaySamples_ = std::min(maxDelaySamples_, bufferSize_ - 8);

  // Allocate (reuse) the biquad coefficient objects, then prepare the filters.
  hpfCoeffs_ =
      juce::dsp::IIR::Coefficients<float>::makeHighPass(sampleRate_, 1000.0, 0.7071f);
  wetHpfCoeffs_ =
      juce::dsp::IIR::Coefficients<float>::makeHighPass(sampleRate_, 300.0, 0.7071f);
  vinLpCoeffs_ =
      juce::dsp::IIR::Coefficients<float>::makeLowPass(sampleRate_, 4000.0, 0.7071f);
  juce::dsp::ProcessSpec spec;
  spec.sampleRate = sampleRate_;
  spec.maximumBlockSize = 1024;
  spec.numChannels = 1;
  for (auto& f : hpf_) {
    f.coefficients = hpfCoeffs_;
    f.prepare(spec);
  }
  for (auto& f : wetHpf_) {
    f.coefficients = wetHpfCoeffs_;
    f.prepare(spec);
  }
  for (auto& f : vinLp_) {
    f.coefficients = vinLpCoeffs_;
    f.prepare(spec);
  }

  for (auto& buf : ring_)
    buf.fill(0.0f);

  // Pre-allocate the mode-kernel scratch (generous max block; process() never
  // allocates). Covers the 4096-sample test blocks and any JUCE audio block.
  wetScratchL_.assign(16384, 0.0f);
  wetScratchR_.assign(16384, 0.0f);

  activeMode_ = juce::jlimit(0, kNumModes - 1, params_.studioChorusMode);
  switching_ = false;
  fade_ = 1.0f;

  setParams(params_);
  reset();
  prepared_ = true;
}

void StudioChorus::reset() {
  for (auto& buf : ring_)
    buf.fill(0.0f);
  for (auto& wp : writePos_)
    wp = 0;
  for (auto& ph : lfoPhase_)
    ph = 0.0f;
  vibPhase_ = 0.0f;
  for (auto& c : centreSmooth_)
    c = 0.0f;
  for (auto& b : bloomMem_)
    b = 0.0f;
  vinVcaMem_ = 0.0f;
  heldL_ = 0.0f;
  heldR_ = 0.0f;
  for (auto& f : hpf_)
    f.reset();
  for (auto& f : wetHpf_)
    f.reset();
  for (auto& f : vinLp_)
    f.reset();
}

void StudioChorus::setParams(const Params& in) {
  Params p = in;
  p.studioChorusMode = juce::jlimit(0, kNumModes - 1, p.studioChorusMode);
  auto clamp01 = [](double& x) { x = juce::jlimit(0.0, 1.0, x); };
  clamp01(p.studioChorusRate);
  clamp01(p.studioChorusDepth);
  clamp01(p.studioChorusOffset);
  clamp01(p.studioChorusWidth);
  clamp01(p.studioChorusColor);
  clamp01(p.studioChorusTone);
  clamp01(p.studioChorusInput);
  clamp01(p.studioChorusOutput);
  clamp01(p.studioChorusPan);
  clamp01(p.studioChorusDelay);
  clamp01(p.studioChorusHpf);
  params_ = p;

  const double sr = sampleRate_;
  const double ms = sr / 1000.0;

  // --- LFO: rate 0..1 -> 0.01..20 Hz (log); amplitude = depth*0.5; offset 0..180.
  const double rateHz = 0.01 * std::pow(2000.0, p.studioChorusRate);
  const double incMain = kTwoPi * rateHz / sr;
  lfoInc_[0] = static_cast<float>(incMain);  // Standard/Subtle/Vintage/Wide/Ensemble
  lfoInc_[1] = static_cast<float>(incMain);  // Deep stage-2 (decorrelated copy)
  lfoInc_[2] = static_cast<float>(incMain);
  lfoInc_[3] = static_cast<float>(incMain);
  lfoAmp_ = static_cast<float>(0.5 * p.studioChorusDepth);
  offsetRad_ = static_cast<float>(kPi * p.studioChorusOffset);
  offsetNorm_ = static_cast<float>(0.5 * p.studioChorusOffset);  // 0..0.5 of a cycle

  // Ensemble secondary vibrato: a fast ~5-6 Hz LFO, Rate scales it (4..8 Hz).
  const double vibHz = 4.0 + 4.0 * p.studioChorusRate;
  vibInc_ = static_cast<float>(kTwoPi * vibHz / sr);

  // --- Base/centre delay: studioChorusDelay 0..1 -> 2..35 ms (log). This
  //     REPLACES the old fixed per-mode base (Standard/Vintage 8 ms, etc.); the
  //     per-mode Depth term below is ADDED ON TOP, so the Delay knob is the
  //     base/pre-delay and Depth is the amount of wobble around it. Default
  //     0.5 -> 2*sqrt(17.5) = 8.37 ms ~= the old 8 ms base (sound preserved).
  const double delayMs = 2.0 * std::pow(17.5, p.studioChorusDelay);

  // --- Per-mode centre delay + max excursion (samples). Every mode's delay
  //     scales with Depth (the 9 controls stay alive in every mode).
  //  Standard: delayMs + 10*depth ms centre, 20 ms * (0.5*depth) excursion.
  centreTarget_[0] = static_cast<float>((delayMs + 10.0 * p.studioChorusDepth) * ms);
  excursion_[0] = static_cast<float>(20.0 * ms);
  //  Subtle: transparent micro-detune (delayMs base, 2 ms * depth term).
  centreTarget_[1] = static_cast<float>((delayMs + 2.0 * p.studioChorusDepth) * ms);
  excursion_[1] = static_cast<float>((2.0 + 4.0 * p.studioChorusDepth) * ms);
  //  Deep: deep two-stage (delayMs + 8*depth ms centre per stage, 8..20 ms exc).
  centreTarget_[2] = static_cast<float>((delayMs + 8.0 * p.studioChorusDepth) * ms);
  excursion_[2] = static_cast<float>((8.0 + 12.0 * p.studioChorusDepth) * ms);
  //  Vintage: BBD (delayMs + 8*depth ms centre, 4..12 ms excursion).
  centreTarget_[3] = static_cast<float>((delayMs + 8.0 * p.studioChorusDepth) * ms);
  excursion_[3] = static_cast<float>((4.0 + 8.0 * p.studioChorusDepth) * ms);
  //  Wide: quadrature (delayMs + 6*depth ms centre, 6..14 ms excursion).
  centreTarget_[4] = static_cast<float>((delayMs + 6.0 * p.studioChorusDepth) * ms);
  excursion_[4] = static_cast<float>((6.0 + 8.0 * p.studioChorusDepth) * ms);
  //  Ensemble: tri-chorus (delayMs + 8*depth ms centre, 4..10 ms excursion).
  centreTarget_[5] = static_cast<float>((delayMs + 8.0 * p.studioChorusDepth) * ms);
  excursion_[5] = static_cast<float>((4.0 + 6.0 * p.studioChorusDepth) * ms);

  // ~3 ms one-pole smoothing on the centre delay (kills read-pointer zippers).
  centreAlpha_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.003 * sr)));
  for (int m = 0; m < kNumModes; ++m)
    centreSmooth_[static_cast<std::size_t>(m)] = centreTarget_[static_cast<std::size_t>(m)];

  // --- Tone: input HPF, 80..8000 Hz (log), Q=0.707. (shared by all modes)
  const double hpfHz = 80.0 * std::pow(100.0, p.studioChorusTone);
  hpfCoeffs_ =
      juce::dsp::IIR::Coefficients<float>::makeHighPass(sr, static_cast<float>(hpfHz), 0.7071f);
  for (auto& f : hpf_)
    f.coefficients = hpfCoeffs_;

  // Wet high-pass (low-cut / bass-mono crossover): studioChorusHpf 0..1 ->
  // 20..500 Hz (log), applied to the modulated WET so sub-bass stays dry and
  // phase-coherent. 0 -> 20 Hz = a no-op (every mode, incl. the old Subtle-only
  // HP, now rides this knob). Coefficients swap here; the biquad's own state is
  // preserved, so a live sweep is zipper-free.
  const double wetHpHz = 20.0 * std::pow(25.0, p.studioChorusHpf);  // 20..500 Hz
  wetHpfCoeffs_ =
      juce::dsp::IIR::Coefficients<float>::makeHighPass(sr, static_cast<float>(wetHpHz), 0.7071f);
  for (auto& f : wetHpf_)
    f.coefficients = wetHpfCoeffs_;

  // Vintage post-delay low-pass: the lossy BBD bandwidth (darkens as Tone falls).
  const double vinLpHz = 1500.0 + 6500.0 * p.studioChorusTone;  // 1.5k..8k Hz
  vinLpCoeffs_ =
      juce::dsp::IIR::Coefficients<float>::makeLowPass(sr, static_cast<float>(vinLpHz), 0.7071f);
  for (auto& f : vinLp_)
    f.coefficients = vinLpCoeffs_;

  // --- Color: wet LP "bloom"; cutoff DROPS as color rises (dark bloom).
  const double bloom = std::pow(p.studioChorusColor, 1.6);
  const double bloomCutoff = 18000.0 - (18000.0 - 2600.0) * bloom;  // 18k -> 2.6k
  bloomOnePole_ = static_cast<float>(std::exp(-kTwoPi * bloomCutoff / sr));
  bloomWetBlend_ = static_cast<float>(0.48 * bloom);
  bloomGain_ = static_cast<float>(1.0 + 0.05 * bloom);

  // --- Deep: damped feedback in the loop, scaled by Color (always < 1 -> decays).
  deepFeedback_ = static_cast<float>(0.15 + 0.70 * p.studioChorusColor);  // 0.15..0.85

  // --- Vintage: tanh soft-sat (Color) + slow companding VCA in the loop.
  vinSatDrive_ = static_cast<float>(1.0 + 2.5 * p.studioChorusColor);  // 1..3.5 drive
  vinVcaLevel_ = static_cast<float>(0.7 + 0.3 * (1.0 - p.studioChorusColor));  // 0.7..1.0
  // ~5 ms slow envelope follower -> analog companding feel.
  vinVcaCoef_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.005 * sr)));

  // --- Width: 0..1 -> 0..2.0 side gain. Gains: 0..1 -> 0..2.0 (0.5 = unity).
  sideGain_ = static_cast<float>(2.0 * p.studioChorusWidth);
  inputGain_ = static_cast<float>(2.0 * p.studioChorusInput);
  outputGain_ = static_cast<float>(2.0 * p.studioChorusOutput);

  // --- Pan: 0..1 -> -1..1 constant-power (sqrt) balance.
  panL_ = static_cast<float>(std::sqrt(1.0 - p.studioChorusPan));
  panR_ = static_cast<float>(std::sqrt(p.studioChorusPan));

  // --- Click-free mode switch: detect a topology change, arm the ~8 ms
  //     crossfade. LFO phase is intentionally NOT reset (stays continuous).
  const int newMode = p.studioChorusMode;
  if (newMode != activeMode_) {
    activeMode_ = newMode;
    switching_ = true;
    fade_ = 0.0f;
    fadeInc_ = static_cast<float>(1.0 / (0.008 * sr));  // ~8 ms ramp
  }
}

void StudioChorus::process(juce::AudioBuffer<float>& buffer) {
  if (!prepared_ || sampleRate_ <= 0.0)
    return;

  const int numChannels = buffer.getNumChannels();
  const int numSamples = buffer.getNumSamples();
  const bool isStereo = numChannels > 1;

  const float* inL = buffer.getReadPointer(0);
  const float* inR = isStereo ? buffer.getReadPointer(1) : inL;
  float* outL = buffer.getWritePointer(0);
  float* outR = isStereo ? buffer.getWritePointer(1) : outL;

  // Scratch for the mode kernels (pre-width WET): pre-allocated in prepare().
  // Defensively grow only if a caller hands us an unexpectedly large block.
  if (static_cast<int>(wetScratchL_.size()) < numSamples) {
    wetScratchL_.resize(static_cast<std::size_t>(numSamples), 0.0f);
    wetScratchR_.resize(static_cast<std::size_t>(numSamples), 0.0f);
  }
  float* wetLs = wetScratchL_.data();
  float* wetRs = wetScratchR_.data();

  switch (activeMode_) {
    case 1: processSubtle(inL, inR, wetLs, wetRs, numSamples); break;
    case 2: processDeep(inL, inR, wetLs, wetRs, numSamples); break;
    case 3: processVintage(inL, inR, wetLs, wetRs, numSamples); break;
    case 4: processWide(inL, inR, wetLs, wetRs, numSamples); break;
    case 5: processEnsemble(inL, inR, wetLs, wetRs, numSamples); break;
    default: processStandard(inL, inR, wetLs, wetRs, numSamples); break;
  }

  for (int i = 0; i < numSamples; ++i) {
    float wetL = wetLs[static_cast<std::size_t>(i)];
    float wetR = wetRs[static_cast<std::size_t>(i)];

    // --- Click-free mode switch: crossfade against the last-held wet sample.
    if (switching_) {
      fade_ += fadeInc_;
      if (fade_ >= 1.0f) {
        fade_ = 1.0f;
        switching_ = false;
      }
      const float f = fade_;
      wetL = (1.0f - f) * heldL_ + f * wetL;
      wetR = (1.0f - f) * heldR_ + f * wetR;
    }
    heldL_ = wetL;
    heldR_ = wetR;

    // --- Width: mid-side spread on the stereo wet (inert on a mono channel).
    if (isStereo) {
      const float m = 0.5f * (wetL + wetR);
      const float s = 0.5f * (wetL - wetR);
      wetL = m + sideGain_ * s;
      wetR = m - sideGain_ * s;
    }

    // --- Output gain + constant-power pan (wet only).
    wetL *= outputGain_ * panL_;
    wetR *= outputGain_ * panR_;

    // --- Safety clamp (no NaN / runaway).
    wetL = std::isfinite(wetL) ? juce::jlimit(-10.0f, 10.0f, wetL) : 0.0f;
    wetR = std::isfinite(wetR) ? juce::jlimit(-10.0f, 10.0f, wetR) : 0.0f;

    outL[i] = wetL;
    if (isStereo)
      outR[i] = wetR;
  }
}

namespace {
// Advance one LFO phase accumulator by its per-sample increment and wrap to
// [0,1). Called per sample from the mode kernels (phase continuity across
// mode switches is preserved because lfoPhase_ is never reset in setParams).
inline void advancePhase(float& ph, float inc) {
  ph += inc;
  ph -= std::floor(ph);
}
}  // namespace

//--------------------------------------------------------------------------
// Mode 0: Standard -- the reference single-tap sin-LFO pipeline (as-is).
//   One per-sample loop: the shared LFO phase advances ONCE per sample and
//   both L and R read it (R rotated by Offset) -- identical to the original.
//--------------------------------------------------------------------------
void StudioChorus::processStandard(const float* inL, const float* inR, float* outL,
                                   float* outR, int n) {
  const float maxDelay = static_cast<float>(maxDelaySamples_);

  auto tap = [&](int idx, int ch, float x, float ph) -> float {
    const float s = hpf_[static_cast<std::size_t>(ch)].processSample(x) * inputGain_;
    ring_[static_cast<std::size_t>(idx)][static_cast<std::size_t>(writePos_[static_cast<std::size_t>(idx)])] = s;
    writePos_[static_cast<std::size_t>(idx)] =
        (writePos_[static_cast<std::size_t>(idx)] + 1) & bufferMask_;
    float d = centreSmooth_[0] + excursion_[0] * lfoValue(0, ph) * lfoAmp_;
    d = std::max(0.0f, std::min(maxDelay, d));
    float y = applyBloom(idx, readLagrange(idx, d));
    y = wetHpf_[static_cast<std::size_t>(ch)].processSample(y);  // low-cut the wet
    return y;
  };

  for (int i = 0; i < n; ++i) {
    centreSmooth_[0] += centreAlpha_ * (centreTarget_[0] - centreSmooth_[0]);
    advancePhase(lfoPhase_[0], lfoInc_[0]);
    outL[i] = tap(0, 0, inL[i], lfoPhase_[0]);
    outR[i] = tap(1, 1, inR[i], rotPhase(lfoPhase_[0]));
  }
}

//--------------------------------------------------------------------------
// Mode 1: Subtle -- parabolic LFO, low excursion, L/R decorrelated, wet HP.
//--------------------------------------------------------------------------
void StudioChorus::processSubtle(const float* inL, const float* inR, float* outL,
                                 float* outR, int n) {
  const float maxDelay = static_cast<float>(maxDelaySamples_);

  auto tap = [&](int idx, int ch, float x, float base) -> float {
    const float s = hpf_[static_cast<std::size_t>(ch)].processSample(x) * inputGain_;
    ring_[static_cast<std::size_t>(idx)][static_cast<std::size_t>(writePos_[static_cast<std::size_t>(idx)])] = s;
    writePos_[static_cast<std::size_t>(idx)] =
        (writePos_[static_cast<std::size_t>(idx)] + 1) & bufferMask_;
    // Parabolic (1-cos) main LFO + a slower quarter-cycle-shifted copy so L and
    // R (which already differ via the Offset rotation) never lock.
    float slowPh = base + 0.25f;
    slowPh -= std::floor(slowPh);
    const float lfo = (lfoValue(1, base) + 0.5f * lfoValue(1, slowPh)) * lfoAmp_;
    float d = centreSmooth_[1] + excursion_[1] * lfo;
    d = std::max(0.0f, std::min(maxDelay, d));
    float y = applyBloom(idx, readLagrange(idx, d));
    y = wetHpf_[static_cast<std::size_t>(ch)].processSample(y);  // keep lows dry
    return y;
  };

  for (int i = 0; i < n; ++i) {
    centreSmooth_[1] += centreAlpha_ * (centreTarget_[1] - centreSmooth_[1]);
    advancePhase(lfoPhase_[0], lfoInc_[0]);
    outL[i] = tap(0, 0, inL[i], lfoPhase_[0]);
    outR[i] = tap(1, 1, inR[i], rotPhase(lfoPhase_[0]));
  }
}

//--------------------------------------------------------------------------
// Mode 2: Deep -- cascaded two-stage series delay, rounded-triangle LFO,
//          damped feedback in the loop.
//--------------------------------------------------------------------------
void StudioChorus::processDeep(const float* inL, const float* inR, float* outL,
                               float* outR, int n) {
  const float maxDelay = static_cast<float>(maxDelaySamples_);
  const float fb = deepFeedback_;

  // One stage: write HP'd `x` to s1, read r1; feed (r1 + damped loop feedback)
  // to s2, read the output. LFOs: s1 = lfoPhase_[0], s2 = lfoPhase_[1].
  auto stage = [&](int s1, int s2, int ch, float x, float prevOut, int i) -> float {
    const float sx = hpf_[static_cast<std::size_t>(ch)].processSample(x) * inputGain_;
    ring_[static_cast<std::size_t>(s1)][static_cast<std::size_t>(writePos_[static_cast<std::size_t>(s1)])] = sx;
    writePos_[static_cast<std::size_t>(s1)] =
        (writePos_[static_cast<std::size_t>(s1)] + 1) & bufferMask_;
    const float ph1 = (ch == 0) ? lfoPhase_[0] : rotPhase(lfoPhase_[0]);
    float d1 = centreSmooth_[2] + excursion_[2] * lfoValue(2, ph1);
    d1 = std::max(0.0f, std::min(maxDelay, d1));
    const float r1 = readLagrange(s1, d1);

    const float fbIn = (i > 0) ? fb * prevOut : 0.0f;
    ring_[static_cast<std::size_t>(s2)][static_cast<std::size_t>(writePos_[static_cast<std::size_t>(s2)])] = r1 + fbIn;
    writePos_[static_cast<std::size_t>(s2)] =
        (writePos_[static_cast<std::size_t>(s2)] + 1) & bufferMask_;
    const float ph2 = (ch == 0) ? lfoPhase_[1] : rotPhase(lfoPhase_[1]);
    float d2 = centreSmooth_[2] + excursion_[2] * lfoValue(2, ph2);
    d2 = std::max(0.0f, std::min(maxDelay, d2));
    float y = applyBloom(s2, readLagrange(s2, d2));
    y = wetHpf_[static_cast<std::size_t>(ch)].processSample(y);  // low-cut the wet
    return y;
  };

  for (int i = 0; i < n; ++i) {
    centreSmooth_[2] += centreAlpha_ * (centreTarget_[2] - centreSmooth_[2]);
    advancePhase(lfoPhase_[0], lfoInc_[0]);
    advancePhase(lfoPhase_[1], lfoInc_[1]);
    outL[i] = stage(0, 2, 0, inL[i], (i > 0) ? outL[i - 1] : 0.0f, i);
    outR[i] = stage(1, 3, 1, inR[i], (i > 0) ? outR[i - 1] : 0.0f, i);
  }
}

//--------------------------------------------------------------------------
// Mode 3: Vintage -- BBD: asymmetric warble LFO, pre-HP + dark post-LP,
//          tanh soft-sat + slow companding VCA in the loop.
//--------------------------------------------------------------------------
void StudioChorus::processVintage(const float* inL, const float* inR, float* outL,
                                  float* outR, int n) {
  const float maxDelay = static_cast<float>(maxDelaySamples_);
  const float satDen = std::tanh(vinSatDrive_);

  auto tap = [&](int idx, int ch, float x, float base) -> float {
    const float s = hpf_[static_cast<std::size_t>(ch)].processSample(x) * inputGain_;  // pre-delay HP
    ring_[static_cast<std::size_t>(idx)][static_cast<std::size_t>(writePos_[static_cast<std::size_t>(idx)])] = s;
    writePos_[static_cast<std::size_t>(idx)] =
        (writePos_[static_cast<std::size_t>(idx)] + 1) & bufferMask_;
    const float lfo = lfoValue(3, base) * lfoAmp_;
    float d = centreSmooth_[3] + excursion_[3] * lfo;
    d = std::max(0.0f, std::min(maxDelay, d));
    float y = readLagrange(idx, d);

    // Analog dirt: tanh soft-saturation (Color), then dark post-delay LP (Tone).
    y = std::tanh(y * vinSatDrive_) / satDen;
    y = vinLp_[static_cast<std::size_t>(ch)].processSample(y);

    // Slow companding VCA: an envelope follower ducks the level (BBD pump).
    float& vcaMem = bloomMem_[static_cast<std::size_t>(idx)];
    const float env = std::abs(y);
    vcaMem += vinVcaCoef_ * (env - vcaMem);
    y *= vinVcaLevel_ * (1.0f - 0.25f * std::min(1.0f, vcaMem * 4.0f));
    y = wetHpf_[static_cast<std::size_t>(ch)].processSample(y);  // low-cut the wet
    return y;
  };

  for (int i = 0; i < n; ++i) {
    centreSmooth_[3] += centreAlpha_ * (centreTarget_[3] - centreSmooth_[3]);
    advancePhase(lfoPhase_[0], lfoInc_[0]);
    outL[i] = tap(0, 0, inL[i], lfoPhase_[0]);
    outR[i] = tap(1, 1, inR[i], rotPhase(lfoPhase_[0]));
  }
}

//--------------------------------------------------------------------------
// Mode 4: Wide -- quadrature 4-tap cross-mix, mono-safe (L-R cancels).
//   mid  = tap0 + tap2  (phases 0/180, complementary -> stable centre)
//   side = tap1 + tap3  (phases 90/270, complementary -> wide, cancels in mono)
//   L = mid + side, R = mid - side  =>  L+R = 2*mid (no comb, sums to mono).
//--------------------------------------------------------------------------
void StudioChorus::processWide(const float* inL, const float* /*inR*/, float* outL,
                               float* outR, int n) {
  const float maxDelay = static_cast<float>(maxDelaySamples_);

  // Drive all 4 taps from the LEFT input (identical source -> mono-safe); the
  // right input is intentionally unused.
  auto write = [&](int idx, const float* in) {
    for (int i = 0; i < n; ++i) {
      float x = hpf_[0].processSample(in[i]);
      x *= inputGain_;
      ring_[static_cast<std::size_t>(idx)][static_cast<std::size_t>(writePos_[static_cast<std::size_t>(idx)])] = x;
      writePos_[static_cast<std::size_t>(idx)] =
          (writePos_[static_cast<std::size_t>(idx)] + 1) & bufferMask_;
    }
  };
  write(0, inL);
  write(1, inL);
  write(2, inL);
  write(3, inL);

  auto rd = [&](int idx, float ph) {
    float d = centreSmooth_[4] + excursion_[4] * lfoValue(0, ph);
    d = std::max(0.0f, std::min(maxDelay, d));
    return applyBloom(idx, readLagrange(idx, d));
  };

  for (int i = 0; i < n; ++i) {
    centreSmooth_[4] += centreAlpha_ * (centreTarget_[4] - centreSmooth_[4]);
    advancePhase(lfoPhase_[0], lfoInc_[0]);

    float ph0 = lfoPhase_[0];
    float ph1 = ph0 + 0.25f; ph1 -= std::floor(ph1);
    float ph2 = ph0 + 0.50f; ph2 -= std::floor(ph2);
    float ph3 = ph0 + 0.75f; ph3 -= std::floor(ph3);

    const float a = rd(0, ph0);  // phase 0
    const float b = rd(2, ph2);  // phase 180
    const float c = rd(1, ph1);  // phase 90
    const float e = rd(3, ph3);  // phase 270

    const float mid = a + b;    // 0/180 complementary -> stable centre
    const float side = c + e;   // 90/270 complementary -> wide, cancels in mono
    outL[i] = wetHpf_[0].processSample(mid + side);   // low-cut the wet
    outR[i] = wetHpf_[1].processSample(mid - side);   // low-cut the wet
  }
}

//--------------------------------------------------------------------------
// Mode 5: Ensemble -- 3-voice tri-chorus per channel + fast vibrato.
//   L voices on rings 0/1/2, R voices on rings 3/4/5; 120-degree main LFO
//   offsets + a shared fast vibrato LFO. Light LP tames the 3-voice sum.
//--------------------------------------------------------------------------
void StudioChorus::processEnsemble(const float* inL, const float* inR, float* outL,
                                   float* outR, int n) {
  const float maxDelay = static_cast<float>(maxDelaySamples_);
  const float vibExc = 0.5f * lfoAmp_;  // small vibrato on top of the main LFO

  // One channel: 3 parallel taps at 120-degree (1/3 cycle) main-LFO offsets,
  // summed, with the shared fast vibrato on every voice.
  auto channel = [&](int base, int ch, float x, float vib) -> float {
    const float s = hpf_[static_cast<std::size_t>(ch)].processSample(x) * inputGain_;
    float sum = 0.0f;
    for (int v = 0; v < 3; ++v) {
      const int idx = base + v;  // L:0,1,2  R:3,4,5
      ring_[static_cast<std::size_t>(idx)][static_cast<std::size_t>(writePos_[static_cast<std::size_t>(idx)])] = s;
      writePos_[static_cast<std::size_t>(idx)] =
          (writePos_[static_cast<std::size_t>(idx)] + 1) & bufferMask_;
      float ph = lfoPhase_[0] + (v * 0.3333333f);
      if (ch != 0)
        ph = rotPhase(ph);
      ph -= std::floor(ph);
      float d = centreSmooth_[5] + excursion_[5] * lfoValue(0, ph) + vib;
      d = std::max(0.0f, std::min(maxDelay, d));
      sum += readLagrange(idx, d);
    }
    float y = applyBloom(base, 0.5f * sum);  // 3-voice normalisation + light bloom
    y = wetHpf_[static_cast<std::size_t>(ch)].processSample(y);  // low-cut the wet
    return y;
  };

  for (int i = 0; i < n; ++i) {
    centreSmooth_[5] += centreAlpha_ * (centreTarget_[5] - centreSmooth_[5]);
    advancePhase(lfoPhase_[0], lfoInc_[0]);
    advancePhase(vibPhase_, vibInc_);
    const float vib = std::sin(kTwoPi * vibPhase_) * vibExc;
    outL[i] = channel(0, 0, inL[i], vib);
    outR[i] = channel(3, 1, inR[i], vib);
  }
}

//==============================================================================
float StudioChorus::readLagrange(int idx, float delaySamples) const {
  const float* buf = ring_[static_cast<std::size_t>(idx)].data();
  const int writePos = writePos_[static_cast<std::size_t>(idx)];

  // Read position: `delaySamples` behind the current write position.
  float readPos = static_cast<float>(writePos) - delaySamples;
  while (readPos < 0.0f)
    readPos += static_cast<float>(bufferSize_);
  // NaN guard: static_cast<int>(NaN) is undefined behaviour in C++.
  if (!(readPos >= 0.0f))
    readPos = 0.0f;

  const int i0 = static_cast<int>(readPos);
  const float u = readPos - static_cast<float>(i0);  // fractional part in [0,1)

  // 6 taps for 5th-order Lagrange: x[-2]..x[+3] relative to i0.
  const int idx2[6] = {(i0 - 2) & bufferMask_, (i0 - 1) & bufferMask_,
                       i0 & bufferMask_,       (i0 + 1) & bufferMask_,
                       (i0 + 2) & bufferMask_, (i0 + 3) & bufferMask_};
  float s[6];
  for (int k = 0; k < 6; ++k)
    s[k] = buf[static_cast<std::size_t>(idx2[k])];

  float result = 0.0f;
  for (int k = 0; k < 6; ++k) {
    float weight = 1.0f;
    const float xi = static_cast<float>(k - 2);  // node position
    for (int j = 0; j < 6; ++j) {
      if (k == j)
        continue;
      const float xj = static_cast<float>(j - 2);
      weight *= (u - xj) / (xi - xj);
    }
    result += weight * s[k];
  }
  return result;
}

float StudioChorus::lfoValue(int shape, float phase) {
  // phase in [0,1); return a value in roughly [-1,1].
  const double a = kTwoPi * phase;
  switch (shape) {
    case 1: {  // parabolic (1 - cos): rounded, flat bottom
      const float v = 1.0f - static_cast<float>(std::cos(a));  // 0..2
      return v - 1.0f;  // -> [-1,1]
    }
    case 2: {  // rounded triangle: triangle softened with a same-period sine
      const float t = 1.0f - 4.0f * std::fabs(phase - 0.5f);  // triangle in [-1,1]
      return 0.6f * t + 0.4f * static_cast<float>(std::sin(a));
    }
    case 3: {  // asymmetric (non-50% duty) "warble": slow rise, fast fall
      float t;
      if (phase < 0.7f)
        t = phase / 0.7f;
      else
        t = 1.0f - (phase - 0.7f) / 0.3f;  // 0..1
      return 2.0f * t - 1.0f;  // -> [-1,1]
    }
    default:  // 0 = sine
      return static_cast<float>(std::sin(a));
  }
}

const char* StudioChorus::modeName(int m) {
  switch (juce::jlimit(0, kNumModes - 1, m)) {
    case 0: return "Standard";
    case 1: return "Subtle";
    case 2: return "Deep";
    case 3: return "Vintage";
    case 4: return "Wide";
    default: return "Ensemble";
  }
}

StudioChorus::Params StudioChorus::presetForMode(int m) {
  // [Rate, Depth, Offset, Width, Color, Tone, Input, Output, Pan, Delay, Hpf]
  // Delay maps to the mode's natural base (2*17.5^u ms): Standard/Vintage/
  // Ensemble 8 ms -> 0.5, Subtle 2 ms -> 0.0, Deep 12 ms -> 0.63, Wide 10 ms
  // -> 0.56. Hpf = 0.0 (20 Hz) = bypass for every mode (no behaviour change).
  static const double kPresets[kNumModes][11] = {
      {0.30, 0.50, 0.50, 0.70, 0.50, 0.50, 0.50, 0.50, 0.50, 0.50, 0.0}, // 0 Standard
      {0.18, 0.22, 0.50, 0.60, 0.55, 0.55, 0.50, 0.50, 0.50, 0.00, 0.0}, // 1 Subtle
      {0.10, 0.85, 0.50, 0.75, 0.40, 0.45, 0.50, 0.50, 0.50, 0.63, 0.0}, // 2 Deep
      {0.35, 0.55, 0.55, 0.65, 0.25, 0.30, 0.50, 0.50, 0.50, 0.50, 0.0}, // 3 Vintage
      {0.30, 0.60, 0.90, 1.00, 0.50, 0.50, 0.50, 0.50, 0.50, 0.56, 0.0}, // 4 Wide
      {0.55, 0.45, 0.50, 0.80, 0.60, 0.55, 0.50, 0.50, 0.50, 0.50, 0.0}, // 5 Ensemble
  };
  const double* p = kPresets[juce::jlimit(0, kNumModes - 1, m)];
  Params out;
  out.studioChorusRate = p[0];
  out.studioChorusDepth = p[1];
  out.studioChorusOffset = p[2];
  out.studioChorusWidth = p[3];
  out.studioChorusColor = p[4];
  out.studioChorusTone = p[5];
  out.studioChorusInput = p[6];
  out.studioChorusOutput = p[7];
  out.studioChorusPan = p[8];
  out.studioChorusDelay = p[9];
  out.studioChorusHpf = p[10];
  return out;
}
