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

#include <juce_audio_formats/juce_audio_formats.h>

#include <cmath>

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
  cab.setSlotGain(0, 0.5);  // unity (0 dB) — the prepare default, no ramp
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
  cab.setSlotGain(0, 0.5);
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

  cab.setSlotGain(0, 0.5);  // 0 dB
  Fill(buf, 1.0f);
  cab.process(buf);
  EXPECT_NEAR(buf.getSample(0, n - 1), 0.125f, 1e-4f);

  cab.setSlotGain(0, 1.0);  // +24 dB = x10^(24/20) = x15.8489 (not x16)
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
  cab.setSlotGain(0, 0.5);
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
  cab.setSlotGain(0, 0.5);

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
  cab.setSlotGain(0, 0.5);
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
  cab.setSlotGain(0, 0.5);
  cab.setSlotGain(1, 0.5);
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
  cab.setSlotGain(0, 0.5);
  cab.setSlotGain(1, 0.5);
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
  cab.setSlotGain(0, 0.5);
  cab.setSlotGain(1, 0.5);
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
  cab.setSlotGain(0, 0.5);
  cab.setSlotGain(1, 0.5);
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
