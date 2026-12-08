// cabinet_tests.cpp — DSP contract for IRCabinet (the two-slot IR cabinet).
//
// Ground truth: each slot runs the house IR law end to end (JUCE energy
// normalise, factor 0.125/sqrt of the hottest channel's sum-of-squares,
// zero latency at every length). The block's wet is
//   out = (1-b)*A*gA + b*B*gB
// with b (Blend) and the per-slot gain multipliers smoothed on a 5 ms
// sample-rate-anchored ramp (house SmoothedValue idiom). An empty slot
// contributes silence, so a block with no IRs loaded is a silent wet and the
// chain's Mix yields the dry path — the same contract as ConvolutionReverb.
//
// Unit IRs: a single 0.125 tap per channel gives the JUCE normalise factor
// exactly 1.0 on each channel, so the wet is exactly 0.125 * input with no
// hidden scale — the cleanest identity for the zero-latency, blend, gain and
// phase-invert laws.

#include <gtest/gtest.h>
#include "IRCabinet.h"
#include "Processor.h"
#include "StateSizeBlob.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <cmath>
#include <memory>
#include <vector>

namespace {

void Fill(juce::AudioBuffer<float>& buf, float v) {
  for (int c = 0; c < buf.getNumChannels(); ++c)
    juce::FloatVectorOperations::fill(buf.getWritePointer(c), v,
                                      static_cast<int>(buf.getNumSamples()));
}

// Single 0.125 tap per channel: JUCE factor exactly 1.0 -> wet = 0.125*input.
juce::AudioBuffer<float> UnitDeltaIr() {
  juce::AudioBuffer<float> ir(2, 1);
  Fill(ir, 0.125f);
  return ir;
}

// A `len`-sample IR with one 0.125 tap at `tapAt` (silence elsewhere). The
// trailing zeros don't change the JUCE normalise factor (sum-of-squares is
// still 0.125^2), so the wet law holds; the length just gives realign() a
// non-degenerate correlation window.
juce::AudioBuffer<float> UnitDeltaIrWithTail(int len, int tapAt) {
  juce::AudioBuffer<float> ir(2, len);
  ir.clear();
  ir.setSample(0, tapAt, 0.125f);
  ir.setSample(1, tapAt, 0.125f);
  return ir;
}

// Deterministic band-limited noise burst (LCG white noise through a 9-tap
// boxcar, decaying envelope). The smoothing matters: a real IR is
// band-limited, so adjacent samples correlate and the 1/8-decimated coarse
// pass still sees a shift that is NOT a multiple of 8; white noise would
// decorrelate under decimation and the coarse peak would be random.
std::vector<float> NoiseBurst(int len, unsigned seed, float dc, float amp) {
  std::vector<float> raw(len), v(len);
  unsigned x = seed;
  for (int i = 0; i < len; ++i) {
    x = x * 1103515245u + 12345u;
    raw[i] = ((float)((x >> 9) & 0xffff) / 32768.0f) - 1.0f;
  }
  const int w = 9;
  for (int i = 0; i < len; ++i) {
    float s = 0.0f;
    for (int k = -(w / 2); k <= w / 2; ++k) {
      const int j = i + k;
      if (j >= 0 && j < len)
        s += raw[j];
    }
    v[i] = dc + amp * (s / (float)w) * std::exp(-i / 600.0f);
  }
  return v;
}

juce::AudioBuffer<float> StereoFromMono(const std::vector<float>& m) {
  juce::AudioBuffer<float> buf(2, static_cast<int>(m.size()));
  juce::FloatVectorOperations::copy(buf.getWritePointer(0), m.data(),
                                    static_cast<int>(m.size()));
  juce::FloatVectorOperations::copy(buf.getWritePointer(1), m.data(),
                                    static_cast<int>(m.size()));
  return buf;
}

}  // namespace

// No IR in either slot: the wet is silence (the chain's mix then yields the
// dry path). The block must not corrupt the input buffer with stale data.
TEST(IrCabinet, NoIrIsInertSilence) {
  IRCabinet cab;
  cab.prepare(48000.0);
  juce::AudioBuffer<float> buf(2, 512);
  Fill(buf, 0.5f);
  cab.process(buf);
  for (int c = 0; c < 2; ++c)
    for (int i = 0; i < buf.getNumSamples(); ++i)
      EXPECT_NEAR(buf.getSample(c, i), 0.0f, 1e-6f);
}

// Zero latency: with a unit delta IR in slot A, blend fully A and unity gain,
// sample 0 of the very first pass already carries the wet (0.125 * input).
TEST(IrCabinet, ZeroLatencySlotAwet) {
  IRCabinet cab;
  ASSERT_TRUE(cab.loadBuffer(0, UnitDeltaIr(), 48000.0, false));
  cab.prepare(48000.0);
  cab.setBlend(0.0);      // slot A only (the prepare default — no ramp)
  cab.setSlotLevel(0, 0.5);  // unity (0 dB) — the prepare default, no ramp
  EXPECT_TRUE(cab.hasIr(0));
  EXPECT_FALSE(cab.hasIr(1));
  juce::AudioBuffer<float> buf(2, 256);
  Fill(buf, 1.0f);
  cab.process(buf);
  EXPECT_NEAR(buf.getSample(0, 0), 0.125f, 1e-4f);
  EXPECT_NEAR(buf.getSample(1, 0), 0.125f, 1e-4f);
}

// Blend law with slot B empty: b=0 -> A only, b=1 -> silence (empty B),
// b=0.5 -> half of A. The blend is smoothed (5 ms), so a full block is
// processed and the SETTLED (last) sample is checked.
TEST(IrCabinet, BlendLawEmptySlotB) {
  IRCabinet cab;
  ASSERT_TRUE(cab.loadBuffer(0, UnitDeltaIr(), 48000.0, false));
  cab.prepare(48000.0);
  cab.setSlotLevel(0, 0.5);
  const int n = 4800;  // ~20 time constants: fully settle the 5 ms exponential ramp
  juce::AudioBuffer<float> buf(2, n);

  cab.setBlend(0.0);
  Fill(buf, 1.0f);
  cab.process(buf);
  EXPECT_NEAR(buf.getSample(0, n - 1), 0.125f, 1e-4f);

  cab.setBlend(1.0);
  Fill(buf, 1.0f);
  cab.process(buf);
  EXPECT_NEAR(buf.getSample(0, n - 1), 0.0f, 1e-6f);

  cab.setBlend(0.5);
  Fill(buf, 1.0f);
  cab.process(buf);
  EXPECT_NEAR(buf.getSample(0, n - 1), 0.0625f, 1e-4f);
}

// Per-slot gain law: 0.5 = unity (0 dB) -> 0.125; 1.0 = +24 dB (x16) -> 2.0.
// The gain multiplier is smoothed, so the settled (last) sample is checked.
TEST(IrCabinet, GainLaw) {
  IRCabinet cab;
  ASSERT_TRUE(cab.loadBuffer(0, UnitDeltaIr(), 48000.0, false));
  cab.prepare(48000.0);
  cab.setBlend(0.0);
  const int n = 4800;
  juce::AudioBuffer<float> buf(2, n);

  cab.setSlotLevel(0, 0.5);  // 0 dB
  Fill(buf, 1.0f);
  cab.process(buf);
  EXPECT_NEAR(buf.getSample(0, n - 1), 0.125f, 1e-4f);

  cab.setSlotLevel(0, 1.0);  // +24 dB = x10^(24/20) = x15.8489 (not x16)
  Fill(buf, 1.0f);
  cab.process(buf);
  EXPECT_NEAR(buf.getSample(0, n - 1),
              0.125f * juce::Decibels::decibelsToGain(24.0f), 1e-3f);
}

// Phase invert: the sign flip is baked into the stored IR at load, so the
// wet is negated (no added latency — the zero-latency equivalent of the
// Cabinetron Phase-Time, whose delay was deliberately not ported).
TEST(IrCabinet, PhaseInvert) {
  IRCabinet cab;
  ASSERT_TRUE(cab.loadBuffer(0, UnitDeltaIr(), 48000.0, true));
  cab.prepare(48000.0);
  cab.setBlend(0.0);
  cab.setSlotLevel(0, 0.5);
  juce::AudioBuffer<float> buf(2, 256);
  Fill(buf, 1.0f);
  cab.process(buf);
  EXPECT_NEAR(buf.getSample(0, 0), -0.125f, 1e-4f);
  EXPECT_NEAR(buf.getSample(1, 0), -0.125f, 1e-4f);
}

// Quad -> stereo downmix at load: L = (c0+c2)/sqrt(2), R = (c1+c3)/sqrt(2).
// c0 and c2 each carry a tap (so L is strictly positive) while the R pair is
// all zero (so R is exactly zero).
TEST(IrCabinet, QuadDownmixLaw) {
  IRCabinet cab;
  const int n = 64;
  juce::AudioBuffer<float> ir(4, n);
  ir.clear();
  const float tap = 0.125f * std::sqrt(2.0f);
  ir.setSample(0, 0, tap);
  ir.setSample(2, 0, tap);
  ASSERT_TRUE(cab.loadBuffer(0, ir, 48000.0, false));
  EXPECT_EQ(cab.rawChannelCount(0), 4);
  cab.prepare(48000.0);
  cab.setBlend(0.0);
  cab.setSlotLevel(0, 0.5);

  juce::AudioBuffer<float> buf(2, 4);
  Fill(buf, 0.5f);
  cab.process(buf);
  EXPECT_NEAR(buf.getSample(1, 0), 0.0f, 1e-7);  // R = (c1+c3)/sqrt(2) = 0
  EXPECT_GT(buf.getSample(0, 0), 0.0f);          // L = (c0+c2)/sqrt(2) > 0
}

// Mono input buffer (dual-mono lane): the L kernel runs it; both a 1-channel
// feed and the wet must stay finite and equal to the L-law value.
TEST(IrCabinet, MonoInput) {
  IRCabinet cab;
  ASSERT_TRUE(cab.loadBuffer(0, UnitDeltaIr(), 48000.0, false));
  cab.prepare(48000.0);
  cab.setBlend(0.0);
  cab.setSlotLevel(0, 0.5);
  juce::AudioBuffer<float> buf(1, 256);
  Fill(buf, 1.0f);
  cab.process(buf);
  EXPECT_NEAR(buf.getSample(0, 0), 0.125f, 1e-4f);
}

// Both slots loaded: at the settled blend the two wets combine linearly. With
// identical unit-delta IRs in both slots and unity gains, any blend yields the
// same 0.125 wet (the two are indistinguishable), which pins the linearity of
// the combine (no cross-term, no double-count).
TEST(IrCabinet, BothSlotsLoadedLinearity) {
  IRCabinet cab;
  ASSERT_TRUE(cab.loadBuffer(0, UnitDeltaIr(), 48000.0, false));
  ASSERT_TRUE(cab.loadBuffer(1, UnitDeltaIr(), 48000.0, false));
  cab.prepare(48000.0);
  cab.setSlotLevel(0, 0.5);
  cab.setSlotLevel(1, 0.5);
  const int n = 1024;
  juce::AudioBuffer<float> buf(2, n);
  for (double b : {0.0, 0.5, 1.0}) {
    cab.setBlend(b);
    Fill(buf, 1.0f);
    cab.process(buf);
    EXPECT_NEAR(buf.getSample(0, n - 1), 0.125f, 1e-4f);
    EXPECT_NEAR(buf.getSample(1, n - 1), 0.125f, 1e-4f);
  }
}

// Auto phase-align: IR B's transient is 96 samples after IR A's. Loading B
// (both slots filled + autoAlign on) runs realign(), which cross-correlates
// the transients and trims B's 96 pre-onset samples so the two unit deltas
// are coherent (both taps at index 0). The blended wet is then exactly
// 0.125*input (no delay, no comb). If the align failed (B's tap still at 96),
// the wet is 0.0625*(in[n]+in[n-96]) -- a large per-sample error.
TEST(IrCabinet, AutoPhaseAlignCoherentBlend) {
  IRCabinet cab;
  ASSERT_TRUE(cab.loadBuffer(0, UnitDeltaIrWithTail(1000, 0), 48000.0, false));
  ASSERT_TRUE(cab.loadBuffer(1, UnitDeltaIrWithTail(1096, 96), 48000.0, false));
  EXPECT_EQ(cab.lastAlignOffset(), 96);
  cab.prepare(48000.0);
  cab.setSlotLevel(0, 0.5);
  cab.setSlotLevel(1, 0.5);
  cab.setBlend(0.5);
  const int n = 4000;
  juce::AudioBuffer<float> in(2, n), buf(2, n);
  uint32_t seed = 12345;
  auto noise = [&]() {
    seed = seed * 1664525u + 1013904223u;
    return (float)(seed / 4294967296.0) * 2.0f - 1.0f;
  };
  for (int i = 0; i < n; ++i) {
    const float s = noise();
    in.setSample(0, i, s);
    in.setSample(1, i, s);
    buf.setSample(0, i, s);
    buf.setSample(1, i, s);
  }
  cab.process(buf);
  float maxErr = 0.0f;
  for (int i = 96; i < n; ++i)
    maxErr = std::max(maxErr, std::abs(buf.getSample(0, i) - 0.125f * in.getSample(0, i)));
  EXPECT_LT(maxErr, 1e-3f);
}

// Auto phase-align + auto-polarity: IR B is 96 samples after A AND negated
// (96 samples = 2 ms, within the 3 ms align cap). realign() trims the
// 96-sample offset AND flips B's polarity (the peak correlation is negative),
// so the blend is coherent and in-polarity -> the wet is again exactly
// 0.125*input.
TEST(IrCabinet, AutoPhaseAlignPolarity) {
  IRCabinet cab;
  ASSERT_TRUE(cab.loadBuffer(0, UnitDeltaIrWithTail(1000, 0), 48000.0, false));
  auto negB = UnitDeltaIrWithTail(1096, 96);
  for (int c = 0; c < 2; ++c) {
    float* p = negB.getWritePointer(c);
    for (int i = 0; i < 1096; ++i)
      p[i] = -p[i];
  }
  ASSERT_TRUE(cab.loadBuffer(1, negB, 48000.0, false));
  EXPECT_EQ(cab.lastAlignOffset(), 96);
  cab.prepare(48000.0);
  cab.setSlotLevel(0, 0.5);
  cab.setSlotLevel(1, 0.5);
  cab.setBlend(0.5);
  const int n = 4000;
  juce::AudioBuffer<float> in(2, n), buf(2, n);
  uint32_t seed = 67890;
  auto noise = [&]() {
    seed = seed * 1664525u + 1013904223u;
    return (float)(seed / 4294967296.0) * 2.0f - 1.0f;
  };
  for (int i = 0; i < n; ++i) {
    const float s = noise();
    in.setSample(0, i, s);
    in.setSample(1, i, s);
    buf.setSample(0, i, s);
    buf.setSample(1, i, s);
  }
  cab.process(buf);
  float maxErr = 0.0f;
  for (int i = 96; i < n; ++i)
    maxErr = std::max(maxErr, std::abs(buf.getSample(0, i) - 0.125f * in.getSample(0, i)));
  EXPECT_LT(maxErr, 1e-3f);
}

// Export: the blended, normalised IR is written as a .wav that re-reads to
// the expected value. Two identical unit-delta IRs, blend 0.5, unity gains
// -> the export is a 1-sample 2ch buffer of 0.125 (the JUCE factor is 1.0).
TEST(IrCabinet, ExportBlendedIrWritesWav) {
  IRCabinet cab;
  ASSERT_TRUE(cab.loadBuffer(0, UnitDeltaIr(), 48000.0, false));
  ASSERT_TRUE(cab.loadBuffer(1, UnitDeltaIr(), 48000.0, false));
  cab.prepare(48000.0);
  cab.setSlotLevel(0, 0.5);
  cab.setSlotLevel(1, 0.5);
  cab.setBlend(0.5);
  const juce::File tmp =
      juce::File::getSpecialLocation(juce::File::tempDirectory)
          .getChildFile("t3k_cab_export_test.wav");
  tmp.deleteFile();
  juce::String err;
  // 0.0 = auto rate (the engine picks the higher loaded IR's rate = 48000);
  // 24 = the requested bit depth (the block path passes the source's captured
  // depth; the engine default is 24).
  const juce::String out = cab.exportBlendedIr(tmp, 0.0, 24, &err);
  ASSERT_FALSE(out.isEmpty()) << err.toRawUTF8();
  ASSERT_TRUE(tmp.existsAsFile());
  juce::AudioFormatManager mgr;
  mgr.registerBasicFormats();
  juce::AudioBuffer<float> back;
  bool readOk = false;
  {
    std::unique_ptr<juce::AudioFormatReader> r(mgr.createReaderFor(tmp));
    ASSERT_NE(r, nullptr);
    EXPECT_NEAR(r->sampleRate, 48000.0, 1.0);  // auto rate = the IR's rate
    EXPECT_EQ((int)r->bitsPerSample, 24);      // the requested bit depth
    const int ch = juce::jlimit(1, 4, (int)r->numChannels);
    back = juce::AudioBuffer<float>(ch, (int)r->lengthInSamples);
    readOk = r->read(&back, 0, back.getNumSamples(), 0, true, true);
  }
  ASSERT_TRUE(readOk);
  EXPECT_EQ(back.getNumChannels(), 2);
  EXPECT_EQ(back.getNumSamples(), 1);
  EXPECT_NEAR(back.getSample(0, 0), 0.125f, 1e-2f);
  EXPECT_NEAR(back.getSample(1, 0), 0.125f, 1e-2f);
  tmp.deleteFile();
}

// F-F mixed-rate export: slot A at 44.1 kHz, slot B at 48 kHz, exported at
// the auto rate (48 kHz, the higher). This is the path that exercises the
// Lanczos export resampler (the same-rate ExportBlendedIrWritesWav test
// returns the IR untouched). Resampled A is lround(1000*48000/44100) = 1088
// samples; B passes through at 1000; the export length is the max (1088).
//
// Beyond the finite/survived pins this DISCRIMINATES Lanczos from the old
// linear interpolation. Slot A's 0.125 tap at input sample 100 maps to output
// time 100*48000/44100 = 108.84; the vendored dsp::LanczosResampler evaluates
// its kernel one sample behind that mapping (verified: a tap at input 0 peaks
// at output 1, and the windowed sinc's zeros at integer offsets keep the lag
// exact — no smearing), so the blended main lobe peaks at 110 at
// ~0.5*0.125*0.99 = 0.062 (0.5 = the blend; measured 0.0621). The old linear
// path's in-window peak sits at 109 with only 0.5*0.125*0.86 = 0.054, so the
// pinned band [0.057, 0.066] fails it by ~6%. Position is pinned +/-1 sample
// around the measured 110 (no exact equality: the kernel's sub-sample phase
// is an implementation detail); a rate-ratio inversion would peak near 93 and
// any gross timing error leaves the window. The window excludes slot B's
// un-resampled 0.125 tap at exactly 100, whose blended 0.0625 peak would
// otherwise dominate the argmax.
TEST(IrCabinet, ExportBlendedIrMixedRateResamples) {
  IRCabinet cab;
  ASSERT_TRUE(cab.loadBuffer(0, UnitDeltaIrWithTail(1000, 100), 44100.0, false));
  ASSERT_TRUE(cab.loadBuffer(1, UnitDeltaIrWithTail(1000, 100), 48000.0, false));
  cab.prepare(48000.0);
  cab.setSlotLevel(0, 0.5);
  cab.setSlotLevel(1, 0.5);
  cab.setBlend(0.5);
  const juce::File tmp =
      juce::File::getSpecialLocation(juce::File::tempDirectory)
          .getChildFile("t3k_cab_export_mixedrate.wav");
  tmp.deleteFile();
  juce::String err;
  const juce::String out = cab.exportBlendedIr(tmp, 0.0, 24, &err);
  ASSERT_FALSE(out.isEmpty()) << err.toRawUTF8();
  ASSERT_TRUE(tmp.existsAsFile());
  juce::AudioFormatManager mgr;
  mgr.registerBasicFormats();
  juce::AudioBuffer<float> back;
  bool readOk = false;
  {
    std::unique_ptr<juce::AudioFormatReader> r(mgr.createReaderFor(tmp));
    ASSERT_NE(r, nullptr);
    EXPECT_NEAR(r->sampleRate, 48000.0, 1.0);  // auto rate = the higher IR's
    EXPECT_EQ((int)r->lengthInSamples, 1088);  // lround(1000 * 48000 / 44100)
    const int ch = juce::jlimit(1, 4, (int)r->numChannels);
    EXPECT_EQ(ch, 2);
    back = juce::AudioBuffer<float>(ch, (int)r->lengthInSamples);
    readOk = r->read(&back, 0, back.getNumSamples(), 0, true, true);
    bool allFinite = true;
    float peak = 0.0f;
    for (int c = 0; c < back.getNumChannels(); ++c)
      for (int i = 0; i < back.getNumSamples(); ++i) {
        const float v = back.getSample(c, i);
        allFinite = allFinite && std::isfinite(v);
        const float a = std::abs(v);
        if (a > peak) peak = a;
      }
    EXPECT_TRUE(allFinite);
    EXPECT_GT(peak, 0.0f);  // the resampled tap survived

    // Lanczos-vs-linear discriminator (see the comment above): the resampled
    // slot-A tap must peak near 110 at band-limited amplitude. Windowed away
    // from sample 100 so slot B's pass-through delta can't dominate.
    int winPeakIdx = -1;
    float winPeak = 0.0f;
    for (int i = 106; i <= 112; ++i)
      for (int c = 0; c < back.getNumChannels(); ++c) {
        const float a = std::abs(back.getSample(c, i));
        if (a > winPeak) {
          winPeak = a;
          winPeakIdx = i;
        }
      }
    EXPECT_GE(winPeakIdx, 109);  // measured 110 (108.84 + the kernel's 1-sample lag), +/-1
    EXPECT_LE(winPeakIdx, 111);
    EXPECT_GT(winPeak, 0.057f);  // linear would leave only ~0.054 here
    EXPECT_LT(winPeak, 0.066f);  // ~6% above the measured 0.0621 Lanczos peak
  }
  ASSERT_TRUE(readOk);
  tmp.deleteFile();
}

// --- Per-IR post-chain (user m02588/m02628): pan / HP / Punch. A mid-range
// SINE is used (not a delta) because the full-open 24 kHz smooth-LP + 20 Hz HP
// smear a delta; a 100 Hz–1 kHz sine sits in the passband so only the param
// under test moves the output.
static juce::AudioBuffer<float> MakeSine(int ch, int n, double rate, double freq) {
  juce::AudioBuffer<float> buf(ch, n);
  for (int c = 0; c < ch; ++c)
    for (int i = 0; i < n; ++i)
      buf.setSample(c, i, (float)std::sin(2.0 * M_PI * freq * i / rate));
  return buf;
}
static double Rms(const juce::AudioBuffer<float>& b, int ch) {
  double s = 0.0;
  const float* d = b.getReadPointer(ch);
  const int n = b.getNumSamples();
  for (int i = 0; i < n; ++i)
    s += (double)d[i] * d[i];
  return std::sqrt(s / (double)n);
}

// m03705: the per-IR Level (±24 dB) attenuates the slot's wet level. At the
// bottom (0.0 = -24 dB) the output is ~1/15.8 of the unity (0.5) level.
TEST(IrCabinet, PerIrLevelAttenuates) {
  IRCabinet cab;
  ASSERT_TRUE(cab.loadBuffer(0, UnitDeltaIr(), 48000.0, false));
  cab.prepare(48000.0);
  cab.setSlotLevel(0, 0.5);  // unity (0 dB)
  cab.setBlend(0.0);
  juce::AudioBuffer<float> unity = MakeSine(2, 4800, 48000.0, 1000.0);
  cab.process(unity);
  const double base = Rms(unity, 0);
  // Warmup: settle the gain SmoothedValue (5 ms ≈ 240-sample TC; 2400 = 10τ).
  cab.setSlotLevel(0, 0.0);  // bottom = -24 dB
  juce::AudioBuffer<float> warm = MakeSine(2, 2400, 48000.0, 1000.0);
  cab.process(warm);
  juce::AudioBuffer<float> in = MakeSine(2, 4800, 48000.0, 1000.0);
  cab.process(in);
  const double low = Rms(in, 0);
  EXPECT_GT(base, 0.05);
  EXPECT_LT(low, 0.1 * base);  // -24 dB ≈ 1/15.8, well below 10% of unity
}

TEST(IrCabinet, PerIrFilterAttenuatesLow) {
  IRCabinet cab;
  ASSERT_TRUE(cab.loadBuffer(0, UnitDeltaIr(), 48000.0, false));
  cab.prepare(48000.0);
  cab.setSlotLevel(0, 0.5);
  cab.setBlend(0.0);
  juce::AudioBuffer<float> noFilter = MakeSine(2, 4800, 48000.0, 100.0);
  cab.process(noFilter);
  const double base = Rms(noFilter, 0);  // cabHpA=0.0 (default) → open
  cab.setSlotHighpass(0, 1.0);  // max → 5 kHz HP (strong low-cut)
  juce::AudioBuffer<float> withFilter = MakeSine(2, 4800, 48000.0, 100.0);
  cab.process(withFilter);
  const double filtered = Rms(withFilter, 0);
  EXPECT_GT(base, 0.05);
  EXPECT_LT(filtered, 0.1 * base);  // 100 Hz is far below the raised HP corner
}

TEST(IrCabinet, PerIrPunchAddsReference) {
  IRCabinet cab;
  ASSERT_TRUE(cab.loadBuffer(0, UnitDeltaIr(), 48000.0, false));
  cab.prepare(48000.0);
  cab.setSlotLevel(0, 0.5);
  cab.setBlend(0.0);
  juce::AudioBuffer<float> noPunch = MakeSine(2, 4800, 48000.0, 500.0);
  cab.process(noPunch);
  const double base = Rms(noPunch, 0);
  cab.setSlotPunch(0, 1.0);  // full → the close-mic reference IR is blended in
  juce::AudioBuffer<float> withPunch = MakeSine(2, 4800, 48000.0, 500.0);
  cab.process(withPunch);
  const double punch = Rms(withPunch, 0);
  EXPECT_GT(base, 0.05);
  EXPECT_GT(punch, 1.2 * base);  // the in-phase reference adds energy
}

// Max |sample| over the whole buffer — a click/reset spike shows up here.
static double BlockMax(const juce::AudioBuffer<float>& b) {
  double m = 0.0;
  for (int c = 0; c < b.getNumChannels(); ++c)
    for (int i = 0; i < b.getNumSamples(); ++i)
      m = std::max(m, static_cast<double>(std::abs(b.getReadPointer(c)[i])));
  return m;
}

// m03413: changing a per-IR knob mid-stream must not click. The fix is that
// rebuildFilters re-sets the IIR coefficients WITHOUT reset() (the delay-line
// state carries across), so the output transitions smoothly. A reset() click
// would spike the very next block far above the steady state.
TEST(IrCabinet, KnobChangeNoTransient) {
  IRCabinet cab;
  ASSERT_TRUE(cab.loadBuffer(0, UnitDeltaIr(), 48000.0, false));
  cab.prepare(48000.0);
  cab.setSlotLevel(0, 0.5);
  cab.setBlend(0.0);
  auto block = [&]() { return MakeSine(2, 256, 48000.0, 1000.0); };
  double steady = 0.0;
  for (int i = 0; i < 8; ++i) { auto b = block(); cab.process(b); steady = BlockMax(b); }
  ASSERT_GT(steady, 1e-4);
  for (int k = 0; k < 5; ++k) {
    switch (k) {
      case 0: cab.setSlotSmooth(0, 0.3);  break;
      case 1: cab.setSlotHighpass(0, 0.8); break;
      case 2: cab.setSlotLevel(0, 0.3);   break;
      case 3: cab.setSlotPunch(0, 0.5);   break;
      case 4: cab.setSlotPhaseTime(0, 1.0);  break;
    }
    auto b = block();
    cab.process(b);
    const double after = BlockMax(b);
    EXPECT_LT(after, 3.0 * (steady + 1e-6))
        << "knob " << k << " click: after=" << after << " steady=" << steady;
  }
}

// The rebuildFilters coefficient-snapshot race smoke: message-thread param
// moves (each swaps the BandCoeffs snapshot under stateLock_) interleaved
// with audio-thread process() blocks (each publishes the snapshot onto the
// Filters once per block). Single-threaded here, so it is a best-effort
// crash/finite-output smoke of the swap-then-publish path, not a TSan race
// detector: a stale/dangling Coefficients Ptr published mid-stream (the old
// direct-assign race) or a null-snapshot deref would crash or emit NaN.
TEST(IrCabinet, FilterParamHammerNoCrash) {
  IRCabinet cab;
  ASSERT_TRUE(cab.loadBuffer(0, UnitDeltaIr(), 48000.0, false));
  cab.prepare(48000.0);
  cab.setSlotLevel(0, 0.5);
  cab.setBlend(0.0);
  unsigned seed = 1;
  auto rnd = [&]() {
    seed = seed * 1103515245u + 12345u;
    return (double)((seed >> 16) & 0x7fff) / 32767.0;
  };
  for (int k = 0; k < 200; ++k) {
    // Interleave the per-IR message-thread setters (all of which route
    // through rebuildFilters' snapshot swap) with process() blocks.
    cab.setSlotSmooth(0, rnd());
    cab.setSlotHighpass(0, rnd());
    cab.setSlotLowpass(0, rnd());
    cab.setSlotEqLow(0, rnd());
    cab.setSlotEqMid(0, rnd());
    cab.setSlotEqHigh(0, rnd());
    cab.setSlotPan(0, rnd());
    cab.setSlotPunch(0, rnd());
    juce::AudioBuffer<float> b = MakeSine(2, 256, 48000.0, 1000.0);
    cab.process(b);
    for (int c = 0; c < 2; ++c)
      for (int i = 0; i < b.getNumSamples(); ++i)
        ASSERT_TRUE(std::isfinite(b.getSample(c, i)))
            << "non-finite output at k=" << k << " c=" << c << " i=" << i;
  }
  // The knobs moved off their defaults: the wet must still track the input
  // (no stuck filter state / dead chain after the hammer run).
  cab.setSlotParams(0, 0.5, 1.0, 1.0, 0.0, 0.5, 0.5, 0.5, 0.0);
  cab.setSlotLevel(0, 0.5);
  cab.setBlend(0.0);
  auto settle = MakeSine(2, 4800, 48000.0, 1000.0);
  cab.process(settle);
  EXPECT_GT(Rms(settle, 0), 1e-4);
}

// m03705/m03447: the per-IR Filter + Smooth must be a true bypass at their
// no-effect defaults (Filter 0.5 = open, Smooth 1.0 = no smoothing) even when
// the other per-IR knobs are moved. Moving one off-default changes the output;
// returning it restores the exact pre-move output (per-band bypass, not an
// all-or-nothing gate).
TEST(IrCabinet, FilterAndSmoothBypassAtDefaults) {
  IRCabinet cab;
  ASSERT_TRUE(cab.loadBuffer(0, UnitDeltaIr(), 48000.0, false));
  cab.prepare(48000.0);
  cab.setSlotLevel(0, 0.5);
  cab.setBlend(0.0);
  // A 10 kHz sine: the narrow LP (0.0 → 200 Hz LP) kills it, the open
  // LP (1.0, the no-effect default → the band bypasses itself) passes it.
  auto block = [&]() { return MakeSine(2, 4800, 48000.0, 10000.0); };
  // Moved off-default: the 200 Hz LP attenuates the 10 kHz sine.
  cab.setSlotLowpass(0, 0.0);
  auto bMoved = block(); cab.process(bMoved);
  const double moved = Rms(bMoved, 0);
  // Back to the no-effect default: the band bypass → the 10 kHz sine passes.
  cab.setSlotLowpass(0, 1.0);
  auto bBack = block(); cab.process(bBack);
  const double back = Rms(bBack, 0);
  EXPECT_GT(back, 0.05);
  EXPECT_GT(back, 1.2 * moved);  // the bypassed output >> the filtered output
}

// m04652: the live "PhaseTime" 0-3 ms delay line (setSlotPhaseTime) delays the
// slot's wet in the audio path immediately — no reload. 0 ms = true bypass
// (the output is unchanged); 1 ms = 48 samples at 48k (the output is delayed
// by 48 samples). A user-approved latency exception.
TEST(IrCabinet, PhaseTimeDelaysWet) {
  IRCabinet cab;
  ASSERT_TRUE(cab.loadBuffer(0, UnitDeltaIr(), 48000.0, false));
  cab.prepare(48000.0);
  cab.setSlotLevel(0, 0.5);
  cab.setBlend(0.0);
  const int n = 512;
  auto block = [&]() { return MakeSine(2, n, 48000.0, 1000.0); };
  // 0 ms = true bypass: the output matches the no-delay reference.
  cab.setSlotPhaseTime(0, 0.0);
  for (int i = 0; i < 8; ++i) { auto b = block(); cab.process(b); }
  auto b0 = block(); cab.process(b0);
  // 1 ms = 48 samples at 48k: the output is delayed by 48 samples.
  cab.setSlotPhaseTime(0, 1.0);
  for (int i = 0; i < 8; ++i) { auto b = block(); cab.process(b); }
  auto b1 = block(); cab.process(b1);
  // The delayed output should match the no-delay output shifted by 48 samples.
  const int delay = 48;
  for (int i = delay; i < n; ++i)
    EXPECT_NEAR(b1.getReadPointer(0)[i], b0.getReadPointer(0)[i - delay], 1e-3)
        << "sample " << i << ": delayed=" << b1.getReadPointer(0)[i]
        << " ref=" << b0.getReadPointer(0)[i - delay];
  // Back to 0 ms: the output matches the no-delay reference again.
  cab.setSlotPhaseTime(0, 0.0);
  for (int i = 0; i < 8; ++i) { auto b = block(); cab.process(b); }
  auto b2 = block(); cab.process(b2);
  for (int i = 0; i < n; ++i)
    EXPECT_NEAR(b2.getReadPointer(0)[i], b0.getReadPointer(0)[i], 1e-3);
}

// --- Audit regressions -----------------------------------------------------

// The per-slot Level survives prepare(): the preset-load / rate-change path
// re-prepares the engine, and prepare() must re-seed each gain smoother from
// the slot's stored Level mirror instead of snapping to unity (0 dB).
TEST(IrCabinet, SlotLevelSurvivesPrepare) {
  IRCabinet cab;
  ASSERT_TRUE(cab.loadBuffer(0, UnitDeltaIr(), 48000.0, false));
  cab.prepare(48000.0);
  cab.setSlotLevel(0, 1.0);  // +24 dB — off the unity default
  cab.prepare(48000.0);      // the re-prepare that used to wipe it
  cab.setBlend(0.0);
  const int n = 4800;
  juce::AudioBuffer<float> buf(2, n);
  Fill(buf, 1.0f);
  cab.process(buf);
  // +24 dB survived: 0.125 * 10^(24/20). A unity re-seed would give 0.125.
  const float expected = 0.125f * juce::Decibels::decibelsToGain(24.0f);
  EXPECT_NEAR(buf.getSample(0, n - 1), expected, 1e-3f)
      << "per-slot Level lost across prepare()";
  // And the mirror tracks the knob both ways: back to -24 dB, re-prepare.
  cab.setSlotLevel(0, 0.0);
  cab.prepare(48000.0);
  Fill(buf, 1.0f);  // process() replaced the buffer with the wet above
  cab.process(buf);
  const float expectedLow = 0.125f * juce::Decibels::decibelsToGain(-24.0f);
  EXPECT_NEAR(buf.getSample(0, n - 1), expectedLow, 1e-3f);
}

// realign() is idempotent: the decision is re-derived from the PRISTINE
// copies, so re-loading the same IRs (or re-running realign() — what the
// Align toggle does) reaches the SAME offset + polarity flags instead of
// acting on data a previous run already trimmed / flipped.
TEST(IrCabinet, RealignIdempotent) {
  IRCabinet cab;
  ASSERT_TRUE(cab.loadBuffer(0, UnitDeltaIrWithTail(1000, 0), 48000.0, false));
  auto negB = UnitDeltaIrWithTail(1096, 96);
  for (int c = 0; c < 2; ++c) {
    float* p = negB.getWritePointer(c);
    for (int i = 0; i < 1096; ++i)
      p[i] = -p[i];
  }
  ASSERT_TRUE(cab.loadBuffer(1, negB, 48000.0, false));
  ASSERT_EQ(cab.lastAlignOffset(), 96);
  ASSERT_TRUE(cab.phaseInverted(1));
  ASSERT_FALSE(cab.phaseInverted(0));
  const double secB = cab.irSeconds(1);  // (1096-96)/48000 after the trim
  // Re-load the same IRs (the restore / re-load path): realign must reach
  // the SAME decision, not re-derive against the mutated working data.
  ASSERT_TRUE(cab.loadBuffer(0, UnitDeltaIrWithTail(1000, 0), 48000.0, false));
  ASSERT_TRUE(cab.loadBuffer(1, negB, 48000.0, false));
  EXPECT_EQ(cab.lastAlignOffset(), 96);
  EXPECT_TRUE(cab.phaseInverted(1));
  EXPECT_FALSE(cab.phaseInverted(0));
  EXPECT_DOUBLE_EQ(cab.irSeconds(1), secB);
  // And an explicit re-run (what the Align toggle does) is a no-op: the
  // stored decision matches, nothing is re-trimmed or re-flipped.
  cab.realign();
  cab.realign();
  EXPECT_EQ(cab.lastAlignOffset(), 96);
  EXPECT_TRUE(cab.phaseInverted(1));
  EXPECT_FALSE(cab.phaseInverted(0));
  EXPECT_DOUBLE_EQ(cab.irSeconds(1), secB);
}

// A Phase Time change while processing must not step the delay line — the
// read pointer jumping 0 -> 1 ms (48 samples at 48 kHz) is a click. The
// delay now RAMPS per sample toward the target, so the output's max
// first-difference (the KnobChangeNoTransient pattern, measured on the
// delayed signal) stays near the steady slew across the move. The input is
// ONE continuous sine sliced into blocks — MakeSine restarts the phase per
// block, whose own seam would mask a delay-line step. 1532 Hz puts the
// 48-sample step at ~1.53 periods (mid-cycle, a visible jump); 1000/1100 Hz
// would land near a whole period and hide it.
TEST(IrCabinet, PhaseTimeChangeNoStepDiscontinuity) {
  IRCabinet cab;
  ASSERT_TRUE(cab.loadBuffer(0, UnitDeltaIr(), 48000.0, false));
  cab.prepare(48000.0);
  cab.setSlotLevel(0, 0.5);
  cab.setBlend(0.0);
  const int n = 512, blocks = 12;
  juce::AudioBuffer<float> src(2, n * blocks);
  for (int c = 0; c < 2; ++c)
    for (int i = 0; i < n * blocks; ++i)
      src.setSample(c, i,
                   (float)std::sin(2.0 * juce::MathConstants<double>::pi *
                                   1532.0 * i / 48000.0));
  // Max first-difference of the output, including the seam against the
  // previous block's last sample.
  auto maxFirstDiff = [](const juce::AudioBuffer<float>& b, double prevLast) {
    double m = std::abs((double)b.getSample(0, 0) - prevLast);
    const float* p = b.getReadPointer(0);
    for (int i = 1; i < b.getNumSamples(); ++i)
      m = std::max(m, (double)std::abs(p[i] - p[i - 1]));
    return m;
  };
  juce::AudioBuffer<float> work(2, n);
  double prevLast = 0.0, steady = 0.0;
  for (int k = 0; k < 8; ++k) {
    work.copyFrom(0, 0, src.getReadPointer(0) + k * n, n);
    work.copyFrom(1, 0, src.getReadPointer(1) + k * n, n);
    cab.process(work);
    steady = std::max(steady, maxFirstDiff(work, prevLast));
    prevLast = work.getSample(0, n - 1);
  }
  ASSERT_GT(steady, 1e-4);
  // The move: 0 -> 1 ms (48 samples at 48k). The ramped delay keeps the
  // output continuous: no first-difference above ~3x the steady slew (an
  // un-smoothed step would jump ~8x it at this frequency).
  cab.setSlotPhaseTime(0, 1.0);
  for (int k = 8; k < blocks; ++k) {
    work.copyFrom(0, 0, src.getReadPointer(0) + k * n, n);
    work.copyFrom(1, 0, src.getReadPointer(1) + k * n, n);
    cab.process(work);
    const double after = maxFirstDiff(work, prevLast);
    EXPECT_LT(after, 3.0 * (steady + 1e-9))
        << "block " << k << ": phase-time step discontinuity after=" << after
        << " steady=" << steady;
    prevLast = work.getSample(0, n - 1);
  }
}

// realign()'s coarse pass is decimated 1/8, so its peak alone could only ever
// land on a multiple of 8. A true offset that is NOT a multiple of ds (100
// here — the coarse pass can only answer 96 or 104) must still be found
// exactly: only the full-rate fine pass can produce it.
TEST(IrCabinet, RealignFindsOffsetNotMultipleOfDownsample) {
  const int len = 2048, shift = 100;
  const auto a = NoiseBurst(len, 7u, 0.0f, 0.6f);
  // B = the same burst delayed `shift` samples behind leading silence.
  std::vector<float> b(len, 0.0f);
  for (int i = shift; i < len; ++i)
    b[i] = a[i - shift];
  IRCabinet cab;
  ASSERT_TRUE(cab.loadBuffer(0, StereoFromMono(a), 48000.0, false));
  ASSERT_TRUE(cab.loadBuffer(1, StereoFromMono(b), 48000.0, false));
  EXPECT_EQ(cab.lastAlignOffset(), shift)
      << "coarse-only 8x quantisation cannot express a non-multiple-of-8 offset";
  // The trim committed on the later slot (B): 100 leading samples dropped.
  EXPECT_DOUBLE_EQ(cab.irSeconds(1), (double)(len - shift) / 48000.0);
  EXPECT_FALSE(cab.phaseInverted(1));  // same-sign IRs: no polarity flip
}

// F6 (mean-subtracted correlation): a DC offset inflates every lag's raw
// sum, and the DC x noise cross terms (dc x each window's sample mean) then
// swamp the small true-shift peak — the argmax lands wherever those
// residuals fall. Both IRs here are a DC-biased stationary noise bed (the
// recording's bias); slot B is the same bed shifted 96 samples, rolled so
// both windows stay stationary (a zero-padded onset would add an edge step
// that dominates the mean-subtracted correlation instead). Only the
// mean-subtracted correlation resolves the shift: un-normalised, this pair
// aligns at a bogus lag (the test's premise — verified against the raw
// metric, which lands far from 96).
TEST(IrCabinet, RealignMeanSubtractionIgnoresDcOffset) {
  const int len = 2048, shift = 96;
  std::vector<float> a(len), b(len);
  unsigned x = 1u;
  for (int i = 0; i < len; ++i) {
    x = x * 1103515245u + 12345u;
    const float n = ((float)((x >> 9) & 0xffff) / 32768.0f) - 1.0f;
    a[i] = 0.9f + 0.05f * n;  // DC-dominated bed
  }
  for (int i = 0; i < len; ++i)
    b[i] = a[((i - shift) % len + len) % len];
  IRCabinet cab;
  ASSERT_TRUE(cab.loadBuffer(0, StereoFromMono(a), 48000.0, false));
  ASSERT_TRUE(cab.loadBuffer(1, StereoFromMono(b), 48000.0, false));
  EXPECT_EQ(cab.lastAlignOffset(), shift)
      << "DC offset swamped the correlation (F6 mean subtraction regressed?)";
  EXPECT_DOUBLE_EQ(cab.irSeconds(1), (double)(len - shift) / 48000.0);
  EXPECT_FALSE(cab.phaseInverted(1));  // same-sign IRs: no polarity flip
}

// Chain level: toggling cabAutoAlign back ON re-runs realign() for the IRs
// already loaded (ProcessorChain.cpp setBlockParam "cabAutoAlign"), so the
// stored decision (the trimmed slot length in the state) applies even though
// both IRs were loaded while Align was OFF.
TEST(CabinetAlignToggle, EnableRerunsRealignOnLoadedIrs) {
  const int len = 2048, shift = 100;
  const auto a = NoiseBurst(len, 7u, 0.0f, 0.6f);
  std::vector<float> b(len, 0.0f);
  for (int i = shift; i < len; ++i)
    b[i] = a[i - shift];
  // Fixture WAVs: the chain loads IRs from files, so the bursts ride a temp
  // WAV each (mono 24-bit, the house writer pattern).
  auto writeWav = [](const char* name, const std::vector<float>& m) {
    const juce::File wav(juce::File::getSpecialLocation(juce::File::tempDirectory)
                             .getChildFile(name));
    wav.deleteFile();
    juce::WavAudioFormat fmt;
    auto stream = wav.createOutputStream();
    if (stream == nullptr)
      return juce::File();
    // This JUCE build's writer takes OWNERSHIP of the stream.
    auto base = std::unique_ptr<juce::OutputStream>(stream.release());
    juce::AudioFormatWriterOptions opts;
    opts = opts.withSampleRate(48000.0).withNumChannels(1).withBitsPerSample(24);
    if (auto writer = fmt.createWriterFor(base, opts); writer != nullptr) {
      juce::AudioBuffer<float> buf(1, static_cast<int>(m.size()));
      juce::FloatVectorOperations::copy(buf.getWritePointer(0), m.data(),
                                        static_cast<int>(m.size()));
      writer->writeFromAudioSampleBuffer(buf, 0, static_cast<int>(m.size()));
      return wav;
    }
    return juce::File();
  };
  const juce::File fileA = writeWav("t3k-cab-align-toggle-a.wav", a);
  const juce::File fileB = writeWav("t3k-cab-align-toggle-b.wav", b);
  ASSERT_TRUE(fileA.existsAsFile());
  ASSERT_TRUE(fileB.existsAsFile());

  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000.0, 512);
  proc.prepareToPlay(48000.0, 512);
  const auto id = proc.addEffectBlock(EffectKind::Cabinet, "left", 0);
  ASSERT_FALSE(id.empty());
  // Align OFF while loading: neither load may run realign().
  ASSERT_TRUE(proc.setBlockParam(id, "cabAutoAlign", 0.0));
  const auto loadA = proc.loadCabinetIr(id, 0, fileA);
  ASSERT_TRUE(loadA["error"].isVoid()) << loadA["error"].toString();
  const auto loadB = proc.loadCabinetIr(id, 1, fileB);
  ASSERT_TRUE(loadB["error"].isVoid()) << loadB["error"].toString();

  auto cabSecondsB = [&]() -> double {
    juce::MemoryBlock blob;
    proc.getStateInformation(blob);
    const juce::ValueTree tree = parseFlagAwareStateBlob(blob);
    if (!tree.isValid()) {
      ADD_FAILURE() << "state blob did not parse";
      return -1.0;
    }
    const juce::ValueTree row = tree
                                      .getChildWithName("ChainSnapshot")
                                      .getChildWithName("ChainBlocks")
                                      .getChildWithProperty("id", juce::String(id));
    if (!row.isValid()) {
      ADD_FAILURE() << "cabinet block row missing from ChainSnapshot/ChainBlocks";
      return -1.0;
    }
    return static_cast<double>(row.getProperty("cabSecondsB"));
  };
  // Untouched: slot B still carries its full length (no align ran).
  EXPECT_DOUBLE_EQ(cabSecondsB(), (double)len / 48000.0);
  // Toggle ON: the re-run trims slot B's 100 leading pre-onset samples.
  ASSERT_TRUE(proc.setBlockParam(id, "cabAutoAlign", 1.0));
  EXPECT_DOUBLE_EQ(cabSecondsB(), (double)(len - shift) / 48000.0)
      << "toggling cabAutoAlign ON did not re-run realign()";
}
