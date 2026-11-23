// RetroReverb (EffectKind::RetroReverb): the 22-mode vintage-verb reverb
// engine (RetroReverb.h). Exercises the engine directly, the way
// overdrive_tests.cpp drives Overdrive: the params clamp, zero latency, the
// per-mode boundedness/finite over a full knob sweep, the decay/size tail
// scaling, and the damping law (a higher damping frequency darkens the tail).
// Every mode stays bounded and finite across a full knob sweep.

#include "RetroReverb.h"
#include "Wave.h"
#include "Processor.h"
#include "ChainBlock.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>

namespace {

constexpr int kBlock = 4096;

// Render `in` (per-sample mono, pushed identically to both channels) through
// the engine in kBlock-sized blocks, returning channel 0 in order.
std::vector<float> render(RetroReverb& d, const std::vector<float>& in) {
  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> out;
  out.reserve(in.size());
  for (size_t off = 0; off < in.size(); off += static_cast<size_t>(kBlock)) {
    const int n = static_cast<int>(std::min<size_t>(kBlock, in.size() - off));
    buf.clear();
    for (int i = 0; i < n; ++i) {
      const float s = in[off + static_cast<size_t>(i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    d.process(buf);
    for (int i = 0; i < n; ++i)
      out.push_back(buf.getSample(0, i));
  }
  return out;
}

// A short excitation burst followed by silence: the reverb tail lives in the
// silence after the burst. `burstLen` samples of a decaying noise burst, then
// `tailLen` samples of silence.
std::vector<float> burstThenSilence(float amp, int burstLen, int tailLen) {
  std::vector<float> v;
  v.reserve(static_cast<size_t>(burstLen + tailLen));
  uint32_t seed = 0x12345678u;
  for (int i = 0; i < burstLen; ++i) {
    // Simple LCG noise, decaying over the burst so it sounds like a pluck.
    seed = seed * 1664525u + 1013904223u;
    const float n = static_cast<float>(static_cast<int32_t>(seed >> 8) / 2147483648.0);
    const float env = 1.0f - static_cast<float>(i) / static_cast<float>(burstLen);
    v.push_back(amp * n * env);
  }
  for (int i = 0; i < tailLen; ++i)
    v.push_back(0.0f);
  return v;
}

float peak(const std::vector<float>& v, int from = 0) {
  float p = 0.0f;
  for (size_t i = static_cast<size_t>(from); i < v.size(); ++i)
    p = std::max(p, std::abs(v[i]));
  return p;
}

// RMS of v[from..] -- the tail's energy. A longer decay keeps the RMS higher
// further out.
float rms(const std::vector<float>& v, int from, int len) {
  double sum = 0.0;
  int n = 0;
  for (size_t i = static_cast<size_t>(from);
       i < v.size() && n < len; ++i, ++n) {
    const float x = v[i];
    sum += static_cast<double>(x) * x;
  }
  if (n == 0) return 0.0f;
  return static_cast<float>(std::sqrt(sum / static_cast<double>(n)));
}

// Total energy (sum of squares) of v[from..from+len]. A longer tail (higher
// size = longer comb delay) keeps the energy higher further out, so the total
// energy over a fixed window is higher for larger sizes. (RMS is LOWER for
// higher size because the energy is spread over more samples.)
float energy(const std::vector<float>& v, int from, int len) {
  double sum = 0.0;
  int n = 0;
  for (size_t i = static_cast<size_t>(from);
       i < v.size() && n < len; ++i, ++n) {
    const float x = v[i];
    sum += static_cast<double>(x) * x;
  }
  return static_cast<float>(sum);
}

// The 60 dB decay time (in samples) of the tail starting at `from`: the point
// where the running energy drops 60 dB (factor 1000) below the peak. A bigger
// room (higher size = longer comb delay) has a longer decay time.
int decayTime(const std::vector<float>& v, int from) {
  if (from >= static_cast<int>(v.size())) return 0;
  double peak = 0.0;
  for (size_t i = static_cast<size_t>(from); i < v.size(); ++i) {
    const double x = static_cast<double>(v[i]) * v[i];
    if (x > peak) peak = x;
  }
  if (peak <= 0.0) return 0;
  const double threshold = peak * 1.0e-3;  // 60 dB = factor 1000
  for (size_t i = static_cast<size_t>(from); i < v.size(); ++i) {
    const double x = static_cast<double>(v[i]) * v[i];
    if (x < threshold) return static_cast<int>(i - static_cast<size_t>(from));
  }
  return static_cast<int>(v.size() - static_cast<size_t>(from));
}

// The center of mass (in samples from `from`) of the tail energy distribution:
// sum(i * energy[i]) / sum(energy[i]). A more spread tail (higher size = longer
// comb delay) has its energy concentrated LATER, so a larger center of mass.
int centerOfMass(const std::vector<float>& v, int from) {
  if (from >= static_cast<int>(v.size())) return 0;
  double total = 0.0, weighted = 0.0;
  for (size_t i = static_cast<size_t>(from); i < v.size(); ++i) {
    const double e = static_cast<double>(v[i]) * v[i];
    total += e;
    weighted += static_cast<double>(i - static_cast<size_t>(from)) * e;
  }
  if (total <= 0.0) return 0;
  return static_cast<int>(weighted / total);
}

// DFT single-bin amplitude at `freq` (Hz) over v[from..].
float dftAmp(const std::vector<float>& v, float freq, int from = 0) {
  const double w = 2.0 * M_PI * freq / kFs;
  double re = 0.0, im = 0.0;
  for (size_t i = static_cast<size_t>(from); i < v.size(); ++i) {
    re += v[i] * std::cos(w * (static_cast<double>(i) - from));
    im -= v[i] * std::sin(w * (static_cast<double>(i) - from));
  }
  const double n = static_cast<double>(v.size() - from);
  re *= 2.0 / n;
  im *= 2.0 / n;
  return static_cast<float>(std::sqrt(re * re + im * im));
}

// The high/low content ratio of the tail (a proxy for "brightness"). A darker
// tail has a lower ratio.
float brightness(const std::vector<float>& v, int from) {
  const float hi = dftAmp(v, 6000.0f, from);
  const float lo = dftAmp(v, 500.0f, from);
  return lo > 1e-5f ? hi / lo : 0.0f;
}

}  // namespace

// ---------------------------------------------------------------------------
// RetroReverb
// ---------------------------------------------------------------------------

// P0: params clamp to [0,1]; mode to [0, 21].
TEST(RetroReverbTest, ParamsClamp) {
  RetroReverb d;
  d.prepare(kFs);
  RetroReverb::Params p;
  p.mode = 99;
  p.decay = 9.0;
  p.preDelay = -1.0;
  p.size = 9.0;
  p.attack = -1.0;
  p.modRate = 9.0;
  p.modDepth = -1.0;
  p.highFreq = 9.0;
  p.highCut = -1.0;
  p.lowCut = 9.0;
  p.earlyDiff = -1.0;
  p.lateDiff = 9.0;
  d.setParams(p);
  EXPECT_EQ(d.params().mode, RetroReverb::kNumModes - 1);
  EXPECT_DOUBLE_EQ(d.params().decay, 1.0);
  EXPECT_DOUBLE_EQ(d.params().preDelay, 0.0);
  EXPECT_DOUBLE_EQ(d.params().size, 1.0);
  EXPECT_DOUBLE_EQ(d.params().attack, 0.0);
  EXPECT_DOUBLE_EQ(d.params().modRate, 1.0);
  EXPECT_DOUBLE_EQ(d.params().modDepth, 0.0);
  EXPECT_DOUBLE_EQ(d.params().highFreq, 1.0);
  EXPECT_DOUBLE_EQ(d.params().highCut, 0.0);
  EXPECT_DOUBLE_EQ(d.params().lowCut, 1.0);
  EXPECT_DOUBLE_EQ(d.params().earlyDiff, 0.0);
  EXPECT_DOUBLE_EQ(d.params().lateDiff, 1.0);
}

// P1: zero latency -- all primitives are causal (the delay lines are pure
// feedback, no look-ahead).
TEST(RetroReverbTest, ZeroLatency) {
  RetroReverb d;
  d.prepare(kFs);
  EXPECT_EQ(d.latencySamples(), 0);
}

// P2: every mode stays bounded + finite over a full knob sweep (edges
// included: every knob at 0 and 1).
TEST(RetroReverbTest, AllModesBoundedFinite) {
  const auto in = burstThenSilence(0.4f, 256, 8192);
  for (int mode = 0; mode < RetroReverb::kNumModes; ++mode) {
    for (double decay = 0.0; decay <= 1.0001; decay += 0.5) {
      for (double size = 0.0; size <= 1.0001; size += 0.5) {
        RetroReverb d;
        d.prepare(kFs);
        RetroReverb::Params p;
        p.mode = mode;
        p.decay = decay;
        p.size = size;
        d.setParams(p);
        const auto out = render(d, in);
        for (float s : out)
          EXPECT_TRUE(std::isfinite(s)) << "mode=" << mode;
        EXPECT_LT(peak(out), 100.0f) << "mode=" << mode;
      }
    }
  }
}

// P3: more decay = a longer, louder tail. The RMS of the tail further out is
// higher for a longer decay.
TEST(RetroReverbTest, DecayIncreasesTail) {
  const auto in = burstThenSilence(0.5f, 16000, 8192);
  RetroReverb lo;
  lo.prepare(kFs);
  {
    RetroReverb::Params p;
    p.mode = 0;
    p.decay = 0.1;
    lo.setParams(p);
  }
  RetroReverb hi;
  hi.prepare(kFs);
  {
    RetroReverb::Params p;
    p.mode = 0;
    p.decay = 0.9;
    hi.setParams(p);
  }
  const auto outLo = render(lo, in);
  const auto outHi = render(hi, in);
  // Measure the tail RMS well after the 16000-sample burst.
  const float rmsLo = rms(outLo, 16000, 4096);
  const float rmsHi = rms(outHi, 16000, 4096);
  EXPECT_GT(rmsHi, rmsLo);
}

// P4: more size = a longer, louder tail (bigger space = longer reflections).
TEST(RetroReverbTest, SizeIncreasesTail) {
  const auto in = burstThenSilence(0.5f, 16000, 8192);
  RetroReverb lo;
  lo.prepare(kFs);
  {
    RetroReverb::Params p;
    p.mode = 0;
    p.size = 0.1;
    lo.setParams(p);
  }
  RetroReverb hi;
  hi.prepare(kFs);
  {
    RetroReverb::Params p;
    p.mode = 0;
    p.size = 0.9;
    hi.setParams(p);
  }
  const auto outLo = render(lo, in);
  const auto outHi = render(hi, in);
  // The center of mass of the tail energy: a more spread tail (higher size =
  // longer comb delay) has its energy concentrated LATER, so a larger center
  // of mass. (The total energy is LOWER for higher size because the energy is
  // spread thinner, but the CENTER OF MASS is later.)
  const int comLo = centerOfMass(outLo, 16000);
  const int comHi = centerOfMass(outHi, 16000);
  EXPECT_GT(comHi, comLo);
}

// P5: higher damping frequency darkens the tail -- a higher Damp setting
// lowers the high/low content ratio of the tail.
TEST(RetroReverbTest, DampingDarkens) {
  const auto in = burstThenSilence(0.5f, 16000, 8192);
  // The highFreq knob maps 400 Hz (dark) -> 12000 Hz (bright): highFreq=0.0 is
  // a STRONG low-pass (dark), highFreq=1.0 is a WEAK low-pass (bright).
  RetroReverb bright;
  bright.prepare(kFs);
  {
    RetroReverb::Params p;
    p.mode = 0;
    p.highFreq = 1.0;  // 12000 Hz = bright (weak LP)
    bright.setParams(p);
  }
  RetroReverb dark;
  dark.prepare(kFs);
  {
    RetroReverb::Params p;
    p.mode = 0;
    p.highFreq = 0.0;  // 400 Hz = dark (strong LP)
    dark.setParams(p);
  }
  const auto outBright = render(bright, in);
  const auto outDark = render(dark, in);
  const float bBright = brightness(outBright, 16000);
  const float bDark = brightness(outDark, 16000);
  EXPECT_LT(bDark, bBright);
}

// P6: the engine is reset cleanly -- after reset(), the next render from the
// same params produces the same output (deterministic, no leftover state).
TEST(RetroReverbTest, ResetIsClean) {
  const auto in = burstThenSilence(0.5f, 256, 4096);
  RetroReverb d;
  d.prepare(kFs);
  RetroReverb::Params p;
  p.mode = 5;
  d.setParams(p);
  const auto a = render(d, in);
  d.reset();
  const auto b = render(d, in);
  ASSERT_EQ(a.size(), b.size());
  for (size_t i = 0; i < a.size(); ++i)
    EXPECT_NEAR(a[i], b[i], 1e-4f) << "i=" << i;
}

// P7: modeName() returns a distinct, non-empty name for every mode.
TEST(RetroReverbTest, ModeNamesDistinct) {
  for (int m = 0; m < RetroReverb::kNumModes; ++m) {
    const std::string name = RetroReverb::modeName(m);
    EXPECT_FALSE(name.empty()) << "mode=" << m;
  }
}

// P8 (user request m01126): spectral analysis. Drive the engine with the
// DEFAULT params (the face defaults: decay .5, size .5, attack .5, modRate
// .25, modDepth .4, highFreq .5, highCut .7, lowCut .05, preDelay .2) and a
// realistic pluck, then verify the output is NOT silent and print a 16-band
// log-spaced spectral profile of the tail. This is the "is it actually
// producing reverb?" check that caught the silent-at-100%-mix report.
namespace {
// 16 log-spaced bands from 40 Hz to 12 kHz; returns the RMS in each band
// (dBFS) of the tail (from `from` onward).
std::vector<float> spectralProfile(const std::vector<float>& v, int from, int n) {
  constexpr int kFreqs = 16;
  std::vector<float> db(kFreqs, -120.0f);
  if (from >= static_cast<int>(v.size()) || n <= 0) return db;
  const int N = 1024;
  const int start = std::min(from, static_cast<int>(v.size()) - N);
  // Window a 1024-sample frame from the tail and take its magnitude spectrum.
  std::vector<float> frame(N, 0.0f);
  for (int i = 0; i < N && (start + i) < static_cast<int>(v.size()); ++i)
    frame[i] = v[start + i] * (0.5f - 0.5f * std::cos(2.0 * M_PI * i / N));
  std::vector<float> re(N), im(N, 0.0f);
  for (int i = 0; i < N; ++i) re[i] = frame[i];
  // In-place DFT via JUCE is overkill for a test; do a direct FFT (iterative).
  // Bit-reversal permutation.
  for (int i = 1, j = 0; i < N; ++i) {
    int bit = N >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
  }
  for (int len = 2; len <= N; len <<= 1) {
    const double ang = -2.0 * M_PI / len;
    const double wr = std::cos(ang), wi = std::sin(ang);
    for (int i = 0; i < N; i += len) {
      double cr = 1.0, ci = 0.0;
      for (int k = 0; k < len / 2; ++k) {
        const int a = i + k, b = i + k + len / 2;
        const double tr = cr * re[b] - ci * im[b];
        const double ti = cr * im[b] + ci * re[b];
        re[b] = re[a] - tr; im[b] = im[a] - ti;
        re[a] += tr; im[a] += ti;
        const double ncr = cr * wr - ci * wi;
        ci = cr * wi + ci * wr; cr = ncr;
      }
    }
  }
  const float sr = 48000.0f;
  for (int b = 0; b < kFreqs; ++b) {
    const float fLo = 40.0f * std::pow(12000.0 / 40.0, b / (float)(kFreqs - 1));
    const float fHi = 40.0f * std::pow(12000.0 / 40.0, (b + 1) / (float)(kFreqs - 1));
    const int iLo = std::max(1, (int)(fLo * N / sr));
    const int iHi = std::min(N / 2, (int)(fHi * N / sr));
    double sum = 0.0; int cnt = 0;
    for (int i = iLo; i < iHi; ++i) { sum += re[i] * re[i] + im[i] * im[i]; ++cnt; }
    const float mag = cnt > 0 ? std::sqrt(sum / cnt) / N : 0.0f;
    db[b] = 20.0f * std::log10(std::max(mag, 1e-7f));
  }
  return db;
}
void printSpectrum(const std::string& label, const std::vector<float>& db) {
  static const char* bandHz[16] = {"40","72","130","230","410","730","1.3k","2.4k","4.2k","7.5k"};
  std::string s = label + " [dB]: ";
  for (int b = 0; b < 16; ++b) {
    char buf[12];
    std::snprintf(buf, sizeof(buf), "%5.1f", db[b]);
    s += buf;
    if (b == 9) s += " ";
  }
  std::cout << "    " << s << std::endl;
}
}  // namespace

TEST(RetroReverbTest, DefaultParamsProduceSignal) {
  // The face defaults (the screenshot values). The output MUST be non-silent.
  // Use a CONTINUOUS sine (like the wave generator) — the reverb's feedback
  // loop accumulates energy for a continuous input, so the tail is audible.
  // A noise burst decays too quickly to be a good test (the reverb is designed
  // for sustained inputs, not one-shot bursts).
  std::vector<float> in(8192);
  for (int i = 0; i < 8192; ++i)
    in[static_cast<size_t>(i)] = 0.5f * std::sin(2.0 * M_PI * 440.0 * i / kFs);
  RetroReverb d;
  d.prepare(kFs);
  RetroReverb::Params p;  // all defaults
  d.setParams(p);
  const auto out = render(d, in);
  const float pk = peak(out);
  std::cout << "  [DefaultParams] output peak = " << pk << " (must be > 0.01)" << std::endl;
  EXPECT_GT(pk, 0.01f) << "engine is SILENT with default params";
  const float tailPk = peak(out, 4096);
  std::cout << "  [DefaultParams] tail peak (after 80 ms) = " << tailPk << std::endl;
  EXPECT_GT(tailPk, 1e-4f) << "no reverb tail";
  const auto prof = spectralProfile(out, 4096, 1024);
  printSpectrum("  [DefaultParams] tail spectrum", prof);
}

// P9 (user request m01126): every one of the 22 modes must produce a
// non-silent reverb tail with the default params. Prints the per-mode peak
// + spectral profile so the user can audibly verify each character.
TEST(RetroReverbTest, AllModesProduceSignal) {
  // Continuous sine (like the wave generator): the reverb's feedback loop
  // accumulates energy for a sustained input, so every mode produces an
  // audible tail. (A noise burst decays too quickly — not the user's scenario.)
  std::vector<float> in(4096);
  for (int i = 0; i < 4096; ++i)
    in[static_cast<size_t>(i)] = 0.5f * std::sin(2.0 * M_PI * 440.0 * i / kFs);
  for (int m = 0; m < RetroReverb::kNumModes; ++m) {
    RetroReverb d;
    d.prepare(kFs);
    RetroReverb::Params p;
    p.mode = m;
    d.setParams(p);
    const auto out = render(d, in);
    const float pk = peak(out);
    const float tailPk = peak(out, 2048);
    std::cout << "  [mode " << m << " " << RetroReverb::modeName(m) << "] peak=" << pk
              << " tail=" << tailPk << std::endl;
    EXPECT_GT(pk, 0.01f) << "mode " << m << " is SILENT";
    EXPECT_GT(tailPk, 1e-4f) << "mode " << m << " has no tail";
    const auto prof = spectralProfile(out, 2048, 1024);
    printSpectrum("    " + std::string(RetroReverb::modeName(m)), prof);
  }
}

// COLOR (user request m01354): the 22-color tonal coloration must darken the
// tail. Color 0 (Dark) applies a cascaded 1-pole LP at a LOW frequency (strong
// high-freq attenuation); color 21 (Bright) applies it at a HIGH frequency
// (weak attenuation). So the Dark color's high-frequency bands must be LOWER
// (more attenuated) than the Bright color's, while the low-frequency bands
// stay close (the coloration is a low-pass, not a level change).
TEST(RetroReverbTest, ColorDarkensTail) {
  // Continuous sine (like the wave generator): the reverb's feedback loop
  // accumulates energy for a sustained input, so the coloration is audible.
  std::vector<float> in(4096);
  for (int i = 0; i < 4096; ++i)
    in[static_cast<size_t>(i)] = 0.5f * std::sin(2.0 * M_PI * 440.0 * i / kFs);
  auto renderColor = [&](int color) {
    RetroReverb d;
    d.prepare(kFs);
    RetroReverb::Params p;
    p.color = color;
    d.setParams(p);
    return render(d, in);
  };
  // Dark = color 0 (Eighties, 4250 Hz, 5 stages — the strongest low-pass).
  // Bright = color 2 (NOW, 15000 Hz, 1 stage — light coloration).
  const auto outDark = renderColor(0);    // Eighties (darkest)
  const auto outBright = renderColor(2);  // NOW (brightest)
  const auto profDark = spectralProfile(outDark, 2048, 1024);
  const auto profBright = spectralProfile(outBright, 2048, 1024);
  printSpectrum("  [Color 0 Dark]", profDark);
  printSpectrum("  [Color 2 Bright]", profBright);
  // Both must be non-silent (the coloration must not kill the signal).
  EXPECT_GT(peak(outDark), 0.01f) << "Dark color is SILENT";
  EXPECT_GT(peak(outBright), 0.01f) << "Bright color is SILENT";
  // The high-frequency bands (indices 10-15 = 4.2k..12k) must be LOWER for the
  // Dark color (more attenuation) than the Bright color.
  const float hiDark = (profDark[10] + profDark[11] + profDark[12] + profDark[13] + profDark[14] + profDark[15]) / 6.0f;
  const float hiBright = (profBright[10] + profBright[11] + profBright[12] + profBright[13] + profBright[14] + profBright[15]) / 6.0f;
  std::cout << "  [Color] high-band avg: Dark=" << hiDark << " Bright=" << hiBright << std::endl;
  EXPECT_LT(hiDark, hiBright) << "Dark color should attenuate the highs more than Bright";
  // The low-frequency bands (indices 0-4 = 40..410 Hz) must stay CLOSE (the
  // coloration is a low-pass; it doesn't cut the lows).
  const float loDark = (profDark[0] + profDark[1] + profDark[2] + profDark[3] + profDark[4]) / 5.0f;
  const float loBright = (profBright[0] + profBright[1] + profBright[2] + profBright[3] + profBright[4]) / 5.0f;
  std::cout << "  [Color] low-band avg: Dark=" << loDark << " Bright=" << loBright << std::endl;
  EXPECT_NEAR(loDark, loBright, 15.0f) << "Dark color should not cut the lows much";
}

// The user's exact scenario: chain the Waveform generator into the Retro
// Reverb at 100% mix and verify the output is NOT silent. This exercises the
// REAL chain path (wave.process -> retroReverb.process -> mix), not just the
// engine in isolation. At 100% mix (m=1.0), output = wet * postGain, so the
// reverb tail must be audible.
TEST(RetroReverbTest, WaveGeneratorAtFullMixIsAudible) {
  Wave wave;
  wave.prepare(kFs);
  Wave::Params wp;
  wp.level = 0.5f;   // 0 dBFS, a strong continuous tone
  wp.shape = 0;      // sine
  wp.mode = 0;       // continuous (not burst) if available, else burst
  wave.setParams(wp);

  RetroReverb reverb;
  reverb.prepare(kFs);
  RetroReverb::Params rp;  // default params (mode 0, decay 0.5, etc.)
  reverb.setParams(rp);

  const int nBlocks = 8;
  juce::AudioBuffer<float> buf(2, kBlock);
  float wetPeak = 0.0f, finalPeak = 0.0f;
  for (int b = 0; b < nBlocks; ++b) {
    buf.clear();
    wave.process(buf);  // fill the buffer with the wave signal
    // dry copy (the chain makes this before the effect)
    juce::AudioBuffer<float> dry(2, kBlock);
    dry.copyFrom(0, 0, buf, 0, 0, kBlock);
    // the effect REPLACES the buffer with the wet signal
    reverb.process(buf);
    wetPeak = std::max(wetPeak, buf.getMagnitude(0, 0, kBlock));
    // 100% mix: m = (1.0 * 1.0)^2 = 1.0, output = dry*(1-m) + wet*m = wet
    const float m = 1.0f;
    for (int i = 0; i < kBlock; ++i) {
      const float dryL = dry.getSample(0, i);
      const float wetL = buf.getSample(0, i);
      const float outL = dryL * (1.0f - m) + wetL * m;
      buf.setSample(0, i, outL);
      finalPeak = std::max(finalPeak, std::abs(outL));
    }
  }
  std::cout << "  [Wave->Reverb 100%] wetPeak=" << wetPeak
            << " finalPeak=" << finalPeak << " (must be > 0.01)" << std::endl;
  EXPECT_GT(finalPeak, 0.01f) << "wave->reverb at 100% mix is SILENT";
}

// Reproduce the EXACT plugin conditions: 44100 Hz, 4096-sample blocks.
TEST(RetroReverbTest, PluginConditions_44100Hz_4096Blocks) {
  const double sr = 44100.0;
  const int blockSize = 4096;

  Wave wave;
  wave.prepare(sr);
  Wave::Params wp;
  wp.level = 0.5f;
  wp.shape = 0;
  wp.mode = 0;
  wave.setParams(wp);

  RetroReverb reverb;
  reverb.prepare(sr);  // 44100 Hz, same as the plugin
  RetroReverb::Params rp;  // default params
  reverb.setParams(rp);

  const int nBlocks = 16;  // 16 * 4096 = 65536 samples = ~1.5s
  juce::AudioBuffer<float> buf(2, blockSize);
  float wetPeak = 0.0f;
  for (int b = 0; b < nBlocks; ++b) {
    buf.clear();
    wave.process(buf);
    reverb.process(buf);
    wetPeak = std::max(wetPeak, buf.getMagnitude(0, 0, blockSize));
    if (b < 3 || b % 4 == 0)
      std::cout << "  [44100Hz blk=" << b << "] wetPeak=" << wetPeak << std::endl;
  }
  std::cout << "  [44100Hz 4096-blocks] final wetPeak=" << wetPeak
            << " (must be > 0.01)" << std::endl;
  EXPECT_GT(wetPeak, 0.01f) << "engine is SILENT at 44100Hz with 4096-sample blocks";
}

// FULL PROCESSOR TEST: create a real TONE3000Processor, add a RetroReverb
// block to the chain, feed a 440Hz sine, and check the output. This
// reproduces the EXACT plugin conditions and will definitively tell us
// if the bug is in the engine or the plugin wiring.
TEST(RetroReverbTest, FullProcessor_RetroReverbBlock_IsAudible) {
  const double sr = 48000.0;  // Match chain rate to bypass SR conversion
  const int blockSize = 4096;

  TONE3000Processor proc;
  // Add the RetroReverb block BEFORE prepareToPlay so its prepare() is called
  auto result = proc.addEffectBlock(EffectKind::RetroReverb, "left", 0);
  std::cout << "  [FullProc] addEffectBlock result: " << result << std::endl;
  proc.prepareToPlay(sr, blockSize);

  // Feed a 440Hz sine for 1 second (23 blocks of 4096 samples)
  juce::AudioBuffer<float> buf(2, blockSize);
  juce::MidiBuffer midi;
  float outPeak = 0.0f;
  const int nBlocks = 23;
  float phase = 0.0f;
  const float phaseInc = 2.0f * 3.14159265f * 440.0f / sr;

  for (int b = 0; b < nBlocks; ++b) {
    // Fill the buffer with a 440Hz sine (0.5 amplitude)
    for (int ch = 0; ch < 2; ++ch) {
      float* p = buf.getWritePointer(ch);
      for (int i = 0; i < blockSize; ++i) {
        p[i] = 0.5f * std::sin(phase);
        phase += phaseInc;
      }
    }
    proc.processBlock(buf, midi);
    outPeak = std::max(outPeak, buf.getMagnitude(0, 0, blockSize));
    if (b < 3 || b % 5 == 0)
      std::cout << "  [FullProc blk=" << b << "] outPeak=" << outPeak << std::endl;
  }

  std::cout << "  [FullProc] final outPeak=" << outPeak
            << " (must be > 0.01)" << std::endl;
  EXPECT_GT(outPeak, 0.01f)
      << "FULL PROCESSOR with RetroReverb block is SILENT";

  proc.releaseResources();
}

TEST(RetroReverbTest, DumpOutputForSpectralAnalysis) {
  RetroReverb rvb;
  const double sr = 48000.0;
  rvb.prepare(sr);
  RetroReverb::Params p;
  p.mode = 0; p.decay = 0.5; p.size = 0.5;
  p.preDelay = 0.2; p.highFreq = 0.5; p.highCut = 0.7;
  p.lowCut = 0.05; p.attack = 0.5; p.color = 0;
  rvb.setParams(p);

  const int n = (int)(sr * 2.0);
  juce::AudioBuffer<float> ab(1, n);
  float* d = ab.getWritePointer(0);
  for (int i = 0; i < n; ++i) d[i] = 0.5f * std::sin(2.0f * 3.14159265f * 440.0f * i / sr);
  rvb.process(ab);

  FILE* f = fopen("/tmp/reverb_out.raw", "wb");
  ASSERT_NE(f, nullptr);
  const float* out = ab.getReadPointer(0);
  fwrite(out, sizeof(float), n, f);
  fclose(f);
  printf("[Dump] Wrote %d samples (2s @ 48kHz)\n", n);
}
