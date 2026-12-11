// SpringReverb (EffectKind::SpringReverb) vs the measured BX15 spring beds:
// the character-pass A/B probe. Renders a full-scale impulse through the
// engine (identical on both channels, the effect tests' render() convention)
// and measures the SAME properties the IR analysis measures on the beds
// (spectral bands normalised to the peak band, crest in 200 ms..2 s, -3 dB
// half-life), so the numbers line up with the reference line printed by
// spring_ir_test.cpp (avg of 30 BX15 NEVO IRs, peak-normalised):
//   125H:-4.2 250H:-11.2 500H:-3.0 1kH:-10.3 2kH:-12.4 4kH:-34.0 8kH:-62.2 12k:-70.2
// Ground truth: research/ir-refs/Springs/NEVO - AKG BX15/ (23 beds);
// spectral humps 125 Hz (-4.2 dB) & 500 Hz (-3.0 dB), 250 Hz notch (-11.2),
// -34 dB @ 4 kHz, -62 dB @ 8 kHz, crest 17-27 dB sustained.
//
// The metric code mirrors test/src/spring_ir_test.cpp (magBin/report) so the
// two harnesses stay comparable. The engine is reseeded for determinism, so
// a before/after run of this probe is an apples-to-apples character diff.
#include "SpringReverb.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace {

float peakOf(const std::vector<float>& v) {
  float p = 0.0f;
  for (float s : v) p = std::max(p, std::abs(s));
  return p;
}

double magBin(const float* x, int N, int fs, double f) {
  const double w = 2.0 * M_PI * f / fs;
  double re = 0.0, im = 0.0;
  for (int n = 0; n < N; ++n) { re += x[n] * std::cos(w * n); im -= x[n] * std::sin(w * n); }
  return std::sqrt(re * re + im * im) / N;
}

void report(const char* label, const std::vector<float>& out, int fs) {
  int N = static_cast<int>(out.size());
  float peak = 0; int pk = 0;
  for (int i = 0; i < N; ++i) { float a = std::abs(out[i]); if (a > peak) { peak = a; pk = i; } }
  float pk_ms = static_cast<float>(pk) / fs * 1000.0f;
  // Crest factor (200 ms..2 s)
  int t0 = 0.2f * fs, t1 = std::min(2 * fs, N);
  float sp = 0, sq = 0;
  for (int i = t0; i < t1; ++i) { float a = std::abs(out[i]); if (a > sp) sp = a; sq += out[i] * out[i]; }
  float sr = std::sqrt(sq / static_cast<float>(std::max(1, t1 - t0)));
  float crest = 20.0f * std::log10f(sp / (sr + 1e-15f));
  // Half-life: -3 dB, 100 ms windows
  int win = fs / 10;
  int max_wins = std::min(N, 50 * win) / win;
  float max_lvl = 0;
  for (int w = 0; w < std::min(10, max_wins); ++w) {
    float s = 0; for (int i = w * win; i < (w + 1) * win && i < N; ++i) s += out[i] * out[i];
    float r = std::sqrt(s / win); if (r > max_lvl) max_lvl = r;
  }
  float t3 = -1;
  for (int w = 0; w < max_wins; ++w) {
    float s = 0; for (int i = w * win; i < (w + 1) * win && i < N; ++i) s += out[i] * out[i];
    float r = std::sqrt(s / win);
    if (r < max_lvl * 0.707f) { t3 = w * 0.1f; break; }
  }
  const double freqs[] = {125, 250, 500, 1000, 2000, 4000, 8000, 12000};
  double raw[8]; for (int i = 0; i < 8; ++i) raw[i] = magBin(out.data(), N, fs, freqs[i]);
  double mx = 1e-15; for (int i = 0; i < 8; ++i) mx = std::max(mx, raw[i]);
  const char* lbls[] = {"125H", "250H", "500H", "1kH", "2kH", "4kH", "8kH", "12k"};
  printf("%s  dur=%5.1fs pk=%5.0fms crest=%+5.1fdB T3=%.2fs  ", label, N / static_cast<float>(fs), pk_ms, crest, t3);
  for (int i = 0; i < 8; ++i) printf("%s:%+5.1f ", lbls[i], 20.0 * std::log10(raw[i] / mx));
  printf("\n");
}

// Render a 1-sample full-scale impulse (both channels) through a prepared
// SpringReverb and return channel 0.
std::vector<float> impulseResponse(const SpringReverb::Params& p, int durSec, int fs) {
  const int N = fs * durSec;
  SpringReverb d;
  d.prepare(static_cast<double>(fs));
  d.reseedSprings(0x5eed1234u);  // deterministic across before/after runs
  d.setParams(p);
  juce::AudioBuffer<float> buf(2, N);
  buf.clear();
  buf.setSample(0, 0, 1.0f);
  buf.setSample(1, 0, 1.0f);
  d.process(buf);
  std::vector<float> out(static_cast<size_t>(N));
  for (int i = 0; i < N; ++i) out[static_cast<size_t>(i)] = buf.getSample(0, i);
  return out;
}

}  // anonymous

TEST(SpringReverbBX15Probe, CharacterMetrics) {
  const int fs = 48000;

  // Default character (the stock knob position).
  {
    SpringReverb::Params p;  // defaults
    const std::vector<float> out = impulseResponse(p, 5, fs);
    for (float s : out) ASSERT_TRUE(std::isfinite(s));
    ASSERT_GT(peakOf(out), 1e-4f) << "the tank must ring";
    report("SpringReverb default ", out, fs);
  }

  // Long-wash character: high resonance (decaying: feedback < 1), open
  // damping, big tank -- the config closest to the sustained BX15 beds.
  {
    SpringReverb::Params p;
    p.size = 0.8;
    p.resonance = 0.8;
    p.coupling = 0.0;
    p.damping = 0.15;
    const std::vector<float> out = impulseResponse(p, 10, fs);
    for (float s : out) ASSERT_TRUE(std::isfinite(s));
    ASSERT_GT(peakOf(out), 1e-4f) << "the wash must ring";
    report("SpringReverb longwash", out, fs);
  }

  printf("\n--- BX15 beds (avg of 30 IRs, normalised to peak) ---\n");
  printf("  dur= 4.4-20s pk= 28-162ms crest=17-27dB  T6=0.10-0.20s  T60=6.3-7.0s (non-exponential)\n");
  printf("  125H:-4.2 250H:-11.2 500H:-3.0 1kH:-10.3 2kH:-12.4 4kH:-34.0 8kH:-62.2 12k:-70.2\n");
}