// OceanReverb (EffectKind::OceanReverb) vs the measured "0.0 Deep Blue 40"
// deep-hall beds: the character-pass probe (the OceanReverb analogue of
// spring_reverb_bx15_probe.cpp -- but the BX15 SPRING beds are the WRONG
// character reference here: OceanReverb is a lush wide FDN wash, so the
// reference family is the deep/large hall beds the house itself tuned
// RackReverb's "Ocean Hall" mode against).
//
// Renders a full-scale impulse (identical on both channels, the effect
// tests' render() convention) through the engine at default params plus
// representative extremes and measures the SAME properties the IR analysis
// measures on the beds (spectral bands normalised to the peak band, crest in
// 200 ms..2 s, -3 dB half-life), so the numbers line up with the reference
// line below.
//
// Reference beds (MEASURED 2026-12-12 on this machine from
// research/ir-refs/0.0 Deep Blue 40/ -- 9 beds, 48 kHz 32-bit float stereo;
// MACHINE-LOCAL / UNTRACKED: the .wav files are not in git, so this line is
// provenance for THIS machine only and the law it encodes must NEVER be
// claimed clone-portable -- .pi/lessons.md machine-local caveat):
//   avg band shape (energy-averaged L/R, peak-band-normalised):
//     125H:-2.1 250H:-3.6 500H:-1.3 1kH:-1.6 2kH:-3.7 4kH:-5.1 8kH:-3.1 12k:-5.8
//   crest +22.2..+25.6 dB sustained; per-bed T60 (EDT fit) 0.7-6.7 s
//   (median ~2.1 s per BATCH-REPORT-oceanhall.md); T3 0.2-0.3 s.
//   Character: dark-but-FULL -- flat low-mids (125 Hz..2 kHz within ~5 dB of
//   peak), gentle HF roll-off (NO spring-style -34/-62 dB cliff at 4/8 kHz),
//   long sustained tails. The 12 kHz band is the steepest (-5.8 avg,
//   individually -7..-21): the beds are dark ABOVE 4 kHz, not AT 4 kHz.
//
// The metric code mirrors test/src/spring_reverb_bx15_probe.cpp (magBin/
// report) so the two harnesses stay comparable. One convention difference:
// the bed T3/T60 were anchored at the PEAK 100 ms window (the beds carry a
// ~184 ms direct-sound pre-delay), while the engine impulse peaks at ~0 ms
// (the input-diffusion allpasses add only a few samples), so the engine T3
// here is directly comparable to the bed T3 column as printed.
//
// The engine is FULLY DETERMINISTIC (no Random stream -- the tank/input
// spread factors are a fixed golden-angle table, audit F11), so a before/
// after run of this probe is an apples-to-apples character diff without any
// reseed hook (unlike the Spring probe's reseedSprings call).
#include "OceanReverb.h"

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
// OceanReverb and return channel 0.
std::vector<float> impulseResponse(const OceanReverb::Params& p, int durSec, int fs) {
  const int N = fs * durSec;
  OceanReverb d;
  d.prepare(static_cast<double>(fs));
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

TEST(OceanReverbCharacterProbe, CharacterMetrics) {
  const int fs = 48000;

  // Default character (the stock knob position).
  {
    OceanReverb::Params p;  // defaults
    const std::vector<float> out = impulseResponse(p, 5, fs);
    for (float s : out) ASSERT_TRUE(std::isfinite(s));
    ASSERT_GT(peakOf(out), 1e-4f) << "the tank must ring";
    report("OceanReverb default ", out, fs);
  }

  // Long-wash character: big tank, feedback up toward the loop-gain cap,
  // damping open -- the config closest to the sustained Deep Blue beds.
  {
    OceanReverb::Params p;
    p.size = 0.8;
    p.feedback = 0.85;
    p.damping = 0.25;
    const std::vector<float> out = impulseResponse(p, 10, fs);
    for (float s : out) ASSERT_TRUE(std::isfinite(s));
    ASSERT_GT(peakOf(out), 1e-4f) << "the wash must ring";
    report("OceanReverb longwash", out, fs);
  }

  // Dark deep character: the beds' "deep, dark hall" side -- damping past the
  // midpoint, medium feedback.
  {
    OceanReverb::Params p;
    p.damping = 0.6;
    p.feedback = 0.7;
    const std::vector<float> out = impulseResponse(p, 6, fs);
    for (float s : out) ASSERT_TRUE(std::isfinite(s));
    ASSERT_GT(peakOf(out), 1e-4f) << "the tank must ring";
    report("OceanReverb darkdeep", out, fs);
  }

  // Bright small character: the opposite extreme -- short tank, low feedback,
  // damping near open.
  {
    OceanReverb::Params p;
    p.size = 0.3;
    p.feedback = 0.4;
    p.damping = 0.1;
    const std::vector<float> out = impulseResponse(p, 5, fs);
    for (float s : out) ASSERT_TRUE(std::isfinite(s));
    ASSERT_GT(peakOf(out), 1e-4f) << "the tank must ring";
    report("OceanReverb brightsm", out, fs);
  }

  printf("\n--- 0.0 Deep Blue 40 beds (avg of 9 IRs, energy-averaged L/R, "
         "peak-band-normalised; MACHINE-LOCAL, untracked) ---\n");
  printf("  dur=0.7-6.1s pk=158-184ms crest=+22..+26dB  T3=0.2-0.3s  T60=0.7-6.7s (median ~2.1s)\n");
  printf("  125H:-2.1 250H:-3.6 500H:-1.3 1kH:-1.6 2kH:-3.7 4kH:-5.1 8kH:-3.1 12k:-5.8\n");
}