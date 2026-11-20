#pragma once
#include <cmath>
#include <juce_core/juce_core.h>

/**
 * Shared RBJ (Audio EQ Cookbook) second-order IIR biquad for the "NAM Amp
 * Head" control modules (AmpHeadInputFilter / AmpHeadToneStack /
 * AmpHeadGraphicEq / AmpHeadEnhancer). Mirrors the private Biquad inside
 * plugin/include/BlockEq.h so the coefficient math stays in one place across
 * the amp-head modules.
 *
 * Zero-allocation audio path: coefficients are computed on the message thread
 * (under chainMutex) and processSample() is a pure TDF2 recurrence with per-
 * channel state — no heap traffic per sample.
 */
namespace amphead {

enum class RbjType { LowCut, LowShelf, Bell, HighShelf, HighCut };

struct Biquad {
  float b0{1.0f}, b1{0.0f}, b2{0.0f}, a1{0.0f}, a2{0.0f};  // normalized (a0 == 1)
  float z1[2]{0.0f, 0.0f}, z2[2]{0.0f, 0.0f};              // TDF2 state per channel

  inline float processSample(float x, int ch) noexcept {
    const float y = b0 * x + z1[ch];
    z1[ch] = b1 * x - a1 * y + z2[ch];
    z2[ch] = b2 * x - a2 * y;
    return y;
  }
  void resetState() { z1[0] = z1[1] = z2[0] = z2[1] = 0.0f; }
};

/** RBJ Audio EQ Cookbook coefficients. `freqHz` is clamped to Nyquist-adjacent;
    `q` is clamped to [0.1, 10]. Keeps exact sync with BlockEq::updateBand. */
inline void makeRbj(RbjType type, double freqHz, double gainDb, double q,
                    double sampleRate, Biquad& out) {
  const double sr = sampleRate > 1.0 ? sampleRate : 48000.0;
  const double maxFreq = sr * 0.49;
  const double f = freqHz < 20.0 ? 20.0 : (freqHz > maxFreq ? maxFreq : freqHz);
  const double A = std::pow(10.0, gainDb / 40.0);
  const double omega = 2.0 * juce::MathConstants<double>::pi * f / sr;
  const double sn = std::sin(omega);
  const double cs = std::cos(omega);
  const double qc = q < 0.1 ? 0.1 : (q > 10.0 ? 10.0 : q);
  const double alpha = sn / (2.0 * qc);
  const double sqrtA = std::sqrt(A);

  double b0 = 1.0, b1 = 0.0, b2 = 0.0, a0 = 1.0, a1 = 0.0, a2 = 0.0;
  switch (type) {
    case RbjType::LowCut:  // highpass
      b0 = (1.0 + cs) * 0.5;
      b1 = -(1.0 + cs);
      b2 = (1.0 + cs) * 0.5;
      a0 = 1.0 + alpha;
      a1 = -2.0 * cs;
      a2 = 1.0 - alpha;
      break;
    case RbjType::HighCut:  // lowpass
      b0 = (1.0 - cs) * 0.5;
      b1 = 1.0 - cs;
      b2 = (1.0 - cs) * 0.5;
      a0 = 1.0 + alpha;
      a1 = -2.0 * cs;
      a2 = 1.0 - alpha;
      break;
    case RbjType::Bell:
      b0 = 1.0 + alpha * A;
      b1 = -2.0 * cs;
      b2 = 1.0 - alpha * A;
      a0 = 1.0 + alpha / A;
      a1 = -2.0 * cs;
      a2 = 1.0 - alpha / A;
      break;
    case RbjType::LowShelf:
      b0 = A * ((A + 1.0) - (A - 1.0) * cs + 2.0 * sqrtA * alpha);
      b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cs);
      b2 = A * ((A + 1.0) - (A - 1.0) * cs - 2.0 * sqrtA * alpha);
      a0 = (A + 1.0) + (A - 1.0) * cs + 2.0 * sqrtA * alpha;
      a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cs);
      a2 = (A + 1.0) + (A - 1.0) * cs - 2.0 * sqrtA * alpha;
      break;
    case RbjType::HighShelf:
      b0 = A * ((A + 1.0) + (A - 1.0) * cs + 2.0 * sqrtA * alpha);
      b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cs);
      b2 = A * ((A + 1.0) + (A - 1.0) * cs - 2.0 * sqrtA * alpha);
      a0 = (A + 1.0) - (A - 1.0) * cs + 2.0 * sqrtA * alpha;
      a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cs);
      a2 = (A + 1.0) - (A - 1.0) * cs - 2.0 * sqrtA * alpha;
      break;
  }

  const double norm = 1.0 / a0;
  out.b0 = static_cast<float>(b0 * norm);
  out.b1 = static_cast<float>(b1 * norm);
  out.b2 = static_cast<float>(b2 * norm);
  out.a1 = static_cast<float>(a1 * norm);
  out.a2 = static_cast<float>(a2 * norm);
}

}  // namespace amphead
