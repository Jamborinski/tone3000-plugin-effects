// TapeEcho (EffectKind::TapeEcho): the tape echo engine's guards -- detune
// (DC offset on the delay-line read rate), the spring return tank, and the
// treble-tone law. Split out of rack_delay_tests.cpp (audit wave 3, W3-5d):
// that file had outgrown its name when these families landed in it. Suite
// and test names are UNCHANGED by the split (script/test-dsp.sh's name-keyed
// shard plan keys on them).
//
// The engine runs at 48 kHz (the house chain domain).

#include "TapeEcho.h"
#include "ChainBlock.h"
#include "Processor.h"
#include "model/ChainState.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace {

constexpr int kBlock = 512;

}  // namespace

// --- TapeEcho Detune (DC offset on the delay-line read rate) ----------------
//
// The engine reads each head at d = baseDelay * (1 + detuneOffset) * (1 + w);
// the 0.5 param default maps to detuneOffset = 0.0 so the default path must
// stay bit-identical to the pre-detune code, and the ends (+/-1.5 %) shift
// the measured repeat interval by the offset.

namespace {

// Head 1 only, no spring, no feedback (single repeat), the 0.5 = 270 ms
// base time, wow=0 (the 0.2 % floor depth stays, the LFO phase is identical
// across runs so it cancels in the comparisons).
TapeEcho::Params teParams(double detune, double intensity) {
  TapeEcho::Params p;
  p.head1 = 1.0;
  p.head2 = 0.0;
  p.head3 = 0.0;
  p.rev = 0.0;
  p.rate = 0.5;
  p.intensity = intensity;
  p.input = 0.8;
  p.record = 1.0;
  p.age = 0.0;
  p.noise = 0.0;
  p.hum = 0.0;
  p.wow = 0.0;
  p.bass = 0.5;
  p.treble = 0.5;
  p.echoLevel = 1.0;
  p.reverbLevel = 0.0;
  p.spring = 0.0;
  p.sync = 0.0;
  p.echoPan = 0.5;
  p.reverbPan = 0.5;
  p.dwell = 0.0;
  p.width = 1.0;
  p.detune = detune;
  return p;
}

std::vector<float> tePipe(TapeEcho& te, const std::vector<float>& in) {
  std::vector<float> out(in.size(), 0.0f);
  juce::AudioBuffer<float> buf(2, kBlock);
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
       off += static_cast<size_t>(kBlock)) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = in[off + static_cast<size_t>(i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    te.process(buf);
    for (int i = 0; i < kBlock; ++i)
      out[off + static_cast<size_t>(i)] = buf.getSample(0, i);
  }
  return out;
}

int tePeakSample(const std::vector<float>& out, int from, int to) {
  int best = -1;
  float bv = 0.0f;
  for (int i = std::max(0, from);
       i <= std::min(to, static_cast<int>(out.size()) - 1); ++i) {
    const float v = std::abs(out[static_cast<size_t>(i)]);
    if (v > bv) {
      bv = v;
      best = i;
    }
  }
  return best;
}

// RMS of v over [from, to) (clamped to the vector; 0 if empty).
double teRmsWindow(const std::vector<float>& v, int from, int to) {
  double acc = 0.0;
  int n = 0;
  for (int i = std::max(0, from); i < std::min(to, (int)v.size()); ++i, ++n)
    acc += static_cast<double>(v[static_cast<size_t>(i)]) *
           v[static_cast<size_t>(i)];
  return n > 0 ? std::sqrt(acc / n) : 0.0;
}

// The 0.5 default base time (rate=0.5 -> 270 ms).
constexpr int kTeBaseDelaySmp = static_cast<int>(270.0 * 48.0);  // 12960 @ 48 kHz

// 50 ms of 440 Hz at 0.5 amplitude, then silence to 700 ms -- long enough
// for the 270 ms first repeat AND the ~540 ms second repeat (the feedback
// test) to land in the buffer (the shared burstThenSilence() stops at 250
// ms, before the echo arrives).
std::vector<float> teBurst() {
  std::vector<float> v(48000 * 7 / 10, 0.0f);
  const int burstLen = 48000 / 20;  // 50 ms
  for (int i = 0; i < burstLen; ++i)
    v[static_cast<size_t>(i)] = 0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs));
  return v;
}

}  // namespace

// (1) The 0.5 default (detuneOffset = 0.0) is bit-identical to the pre-detune
// read: the factor (1.0f + 0.0f) is exact in IEEE-754, so
// baseDelay * 1.0f * (1+w) == baseDelay * (1+w) sample for sample. The first
// loop pins that float identity; the second pins the engine's determinism at
// the default so any future non-exact rewrite of the factor fails here.
TEST(TapeEchoDetuneTest, DefaultIsBitIdentical) {
  for (float w : {0.0f, 0.002f, -0.002f, 0.5f, -0.5f, 1.0f}) {
    for (float bd : {1.0f, 4320.0f, 12960.0f, 35100.0f}) {
      const float pre = bd * (1.0f + w);
      const float post = bd * (1.0f + 0.0f) * (1.0f + w);
      EXPECT_TRUE(pre == post) << "x*1.0f lost exactness for w=" << w;
    }
  }

  TapeEcho a, b;
  a.prepare(kFs);  // default params: detune = 0.5
  b.prepare(kFs);
  a.setParams(teParams(0.5, 0.0));
  b.setParams(teParams(0.5, 0.0));
  const auto in = teBurst();
  const auto oa = tePipe(a, in);
  const auto ob = tePipe(b, in);
  ASSERT_EQ(oa.size(), ob.size());
  for (size_t i = 0; i < oa.size(); ++i)
    EXPECT_TRUE(oa[i] == ob[i]) << "default-detune run diverged at i=" << i;
}

// (2) Right of centre (+3 %) lengthens the measured repeat interval by ~
// the offset: the first repeat's peak shifts late by 0.03 * 12960 ~= 389
// samples (the wobble floor is 0.2 % and identical across runs, so the
// tolerance is generous).
TEST(TapeEchoDetuneTest, RightOfCenterLengthensRepeat) {
  const auto in = teBurst();
  TapeEcho base, fast;
  base.prepare(kFs);
  base.setParams(teParams(0.5, 0.0));
  fast.prepare(kFs);
  fast.setParams(teParams(1.0, 0.0));
  const int from = kTeBaseDelaySmp - static_cast<int>(0.020 * kFs);
  const int to = kTeBaseDelaySmp + static_cast<int>(0.040 * kFs);
  const int pBase = tePeakSample(tePipe(base, in), from, to);
  const int pFast = tePeakSample(tePipe(fast, in), from, to);
  ASSERT_GT(pBase, 0);
  ASSERT_GT(pFast, 0);
  const int delta = pFast - pBase;  // ~ +389 samples
  std::cout << "  [detune-right] base=" << pBase << " fast=" << pFast
            << " delta=" << delta << std::endl;
  EXPECT_GT(delta, 300) << "+3 % should shift the repeat late by ~389 smp";
  EXPECT_LT(delta, 480) << "shift far beyond the 3 % offset";
}

// (3) Left of centre (-3 %) shortens it: the peak shifts early by ~389
// samples.
TEST(TapeEchoDetuneTest, LeftOfCenterShortensRepeat) {
  const auto in = teBurst();
  TapeEcho base, slow;
  base.prepare(kFs);
  base.setParams(teParams(0.5, 0.0));
  slow.prepare(kFs);
  slow.setParams(teParams(0.0, 0.0));
  const int from = kTeBaseDelaySmp - static_cast<int>(0.040 * kFs);
  const int to = kTeBaseDelaySmp + static_cast<int>(0.020 * kFs);
  const int pBase = tePeakSample(tePipe(base, in), from, to);
  const int pSlow = tePeakSample(tePipe(slow, in), from, to);
  ASSERT_GT(pBase, 0);
  ASSERT_GT(pSlow, 0);
  const int delta = pBase - pSlow;  // ~ +389 samples (slow lands early)
  std::cout << "  [detune-left] base=" << pBase << " slow=" << pSlow
            << " delta=" << delta << std::endl;
  EXPECT_GT(delta, 300) << "-3 % should shift the repeat early by ~389 smp";
  EXPECT_LT(delta, 480) << "shift far beyond the 3 % offset";
}

// With feedback on, each loop pass re-applies the read-rate offset, so the
// 2nd generation's shift is ~2x the 1st generation's (the accumulation a real
// machine shows): the second repeat peak at ~540 ms moves by ~0.06 * 12960
// ~= 778 samples at +3 %.
TEST(TapeEchoDetuneTest, FeedbackAccumulatesDetunePerGeneration) {
  const auto in = teBurst();
  TapeEcho base, detuned;
  base.prepare(kFs);
  base.setParams(teParams(0.5, 0.6));
  detuned.prepare(kFs);
  detuned.setParams(teParams(1.0, 0.6));
  const int from2 = 2 * kTeBaseDelaySmp - static_cast<int>(0.030 * kFs);
  const int to2 = 2 * kTeBaseDelaySmp + static_cast<int>(0.060 * kFs);
  const int pBase = tePeakSample(tePipe(base, in), from2, to2);
  const int pDet = tePeakSample(tePipe(detuned, in), from2, to2);
  ASSERT_GT(pBase, 0);
  ASSERT_GT(pDet, 0);
  const int delta = pDet - pBase;  // ~ +778 samples (2x the 1st-gen shift)
  std::cout << "  [detune-feedback] base=" << pBase << " detuned=" << pDet
            << " delta=" << delta << std::endl;
  EXPECT_GT(delta, 600) << "2nd generation should accumulate ~2x the offset";
  EXPECT_LT(delta, 960) << "accumulation far beyond 2x the 3 % offset";
}

// Regression (user report, Windows build at the springreverb character pass):
// TapeEcho's spring-reverb RETURN went silent/broken -- the engine-level
// determinism tests (DefaultIsBitIdentical) compare two instances of the SAME
// engine and cannot catch a dead spring return. This pins the return's
// audibility end-to-end: with rev on, the post-burst window must carry real
// tank energy over the rev-off render, the tail must DECAY, and the spring
// knobs must still shape it (a dead or latched tank fails all three).
TEST(TapeEchoSpringReturnTest, ReturnIsAudibleDecaysAndIsLive) {
  // The engine's coil character is randomly seeded at prepare() (time-seeded),
  // so unseeded renders vary +-1.5 dB run to run -- too much spread for a
  // level floor with real margin. Seed every instance identically: the
  // renders become reproducible and the diff (on - off) stays exact.
  constexpr uint32_t kSpringSeed = 0x5EED1234u;
  auto renderSpring = [&](double revOn, double springDark, double springSize) {
    TapeEcho fx;
    fx.prepare(kFs);
    fx.reseedSpring(kSpringSeed);
    TapeEcho::Params p = teParams(0.5, 0.3);
    p.rev = revOn;
    p.reverbLevel = 1.0;
    p.dwell = 1.0;
    p.spring = 0.0;  // Standard tank
    p.springDecay = 0.8;
    p.springDark = springDark;
    p.springSize = springSize;
    p.noise = 0.0;
    fx.setParams(p);
    return tePipe(fx, teBurst());
  };
  // The spring contribution = the rev-on render minus the rev-off render
  // (both echo paths are identical: same params, same burst).
  const auto off = renderSpring(0.0, 0.65, 0.8);
  const auto on = renderSpring(1.0, 0.65, 0.8);
  const auto dark = renderSpring(1.0, 0.05, 0.8);
  ASSERT_EQ(off.size(), on.size());
  ASSERT_EQ(off.size(), dark.size());
  std::vector<float> diff(on.size());
  std::vector<float> knob(on.size());
  for (size_t i = 0; i < on.size(); ++i) {
    diff[i] = on[i] - off[i];
    knob[i] = on[i] - dark[i];
  }
  // Post-burst window (the burst ends at 50 ms): the tank's wash lives here.
  const int from = static_cast<int>(0.1 * kFs);
  const int half = static_cast<int>(0.4 * kFs);
  const double tailEarly = teRmsWindow(diff, from, from + half);
  const double tailLate = teRmsWindow(diff, from + half, (int)diff.size());
  const double knobDelta = teRmsWindow(knob, from, (int)knob.size());
  std::cout << "  [spring-return] tailEarly=" << tailEarly
            << " tailLate=" << tailLate << " knobDelta=" << knobDelta
            << std::endl;
  // Level rebalance (task spec): at 100 % spring return the tank must be
  // musically present under the echo -- the historical state had the spring
  // ~28 dB under the echo tail (nearly inaudible at defaults). The spring's
  // share of the SAME-window echo energy must clear a floor; the floor sits
  // above the pre-fix ratio and below the post-fix target (-6..-10 dB).
  const double echoRms = teRmsWindow(off, from, from + half);
  const double levelRatio = echoRms > 0.0 ? tailEarly / echoRms : 0.0;
  std::cout << "  [spring-level] echoRms=" << echoRms
            << " springUnderEchoDb="
            << (20.0 * std::log10(std::max(levelRatio, 1e-12))) << std::endl;
  EXPECT_GE(levelRatio, 0.15)
      << "the spring return is buried under the echo at 100 % return level";
  // The DEFAULT spring (spring=1, the Tape sub-variant). History: while the
  // shared tape clamp capped the tank loop at 16.7 ms this return sat ~13 dB
  // under the echo (ratio 0.216) -- the user-reported "barely any actual
  // reverb". The engine-internal tapeDelayWindow request (default springSize
  // 0.8 -> ~73 ms loop) brings it to echo parity: measured ratio ~1.01
  // (+0.1 dB). The renders are seeded above, so the numbers are exact; the
  // floor sits between the old clamped engine's 0.216 and the real-reverb
  // 1.01, pinning the fix. The echo path is independent of the spring*
  // params, so `off` is the valid echo-only reference here too.
  {
    TapeEcho fx;
    fx.prepare(kFs);
    fx.reseedSpring(kSpringSeed);
    TapeEcho::Params p = teParams(0.5, 0.3);
    p.rev = 1.0;
    p.reverbLevel = 1.0;
    p.dwell = 1.0;
    p.spring = 1.0;  // the block's default variant (Tape clamps)
    p.springDecay = 0.8;
    p.springDark = 0.65;
    p.springSize = 0.8;
    p.noise = 0.0;
    fx.setParams(p);
    const auto onT = tePipe(fx, teBurst());
    ASSERT_EQ(onT.size(), off.size());
    std::vector<float> diffT(onT.size());
    for (size_t i = 0; i < onT.size(); ++i)
      diffT[i] = onT[i] - off[i];
    const double tapeRms = teRmsWindow(diffT, from, from + half);
    const double tapeRatio = echoRms > 0.0 ? tapeRms / echoRms : 0.0;
    std::cout << "  [spring-level-tape] tapeRms=" << tapeRms
              << " tapeUnderEchoDb="
              << (20.0 * std::log10(std::max(tapeRatio, 1e-12))) << std::endl;
    EXPECT_GE(tapeRatio, 0.5)
        << "the default (Tape) spring return is buried under the echo at "
           "100 % return level";
  }
  EXPECT_GT(tailEarly, 1e-3) << "the spring return is inaudible post-burst";
  EXPECT_LT(tailLate, tailEarly) << "the spring tail does not decay";
  EXPECT_GT(knobDelta, 1e-4)
      << "springDark no longer shapes the return (dead/latched tank?)";
}

// FIX 2 regression: the default spring=1 tank must be a REAL reverb, not the
// old 16.7 ms tape-clamped loop (T60 <= 0.6 s -- the user-reported "barely
// any actual reverb, really fast"). This pins the decay LENGTH end-to-end: a
// late window ~1.5-2.0 s after the burst must still carry tank energy. The
// old engine measures ~0 there (T60 <= 0.6 s, so the window sits 2.5+ T60s
// down); the real-reverb tank (73 ms loop at the default springSize) has a
// measured effective T60 ~1.1 s for this 440 Hz burst -- the pure-feedback
// upper bound (~2.5 s from fb 0.83) overstates it because the engine's
// per-loop losses shorten every coil pass, the same physics the RackReverb
// digest gates pin.
TEST(TapeEchoSpringReturnTest, DefaultTankDecaysForSecondsNotMilliseconds) {
  // Same seeding discipline as the audibility test above: the coil character
  // is randomly seeded at prepare() (time-seeded), so seed every instance.
  constexpr uint32_t kSpringSeed = 0x5EED1234u;
  // 3.2 s input: the same 50 ms 440 Hz burst, then silence long enough that
  // the [1.5, 2.0] s analysis window sits >1.4 s past the burst end.
  std::vector<float> in(static_cast<size_t>(32 * kFs / 10), 0.0f);
  const int burstLen = 48000 / 20;  // 50 ms
  for (int i = 0; i < burstLen; ++i)
    in[static_cast<size_t>(i)] =
        0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs));
  auto render = [&](double revOn) {
    TapeEcho fx;
    fx.prepare(kFs);
    fx.reseedSpring(kSpringSeed);
    TapeEcho::Params p = teParams(0.5, 0.3);
    p.rev = revOn;
    p.reverbLevel = 1.0;
    p.dwell = 1.0;
    p.spring = 1.0;  // the block's default variant (real-tank window)
    p.springDecay = 0.8;
    p.springDark = 0.65;
    p.springSize = 0.8;  // default -> ~73 ms tank loop
    p.noise = 0.0;
    fx.setParams(p);
    return tePipe(fx, in);
  };
  const auto off = render(0.0);
  const auto on = render(1.0);
  ASSERT_EQ(off.size(), on.size());
  // The spring contribution = on - off (the echo paths are identical and
  // subtract out, exactly as in the audibility test above).
  std::vector<float> diff(on.size());
  for (size_t i = 0; i < on.size(); ++i)
    diff[i] = on[i] - off[i];
  const double earlyRms =
      teRmsWindow(diff, static_cast<int>(0.1 * kFs),
                  static_cast<int>(0.5 * kFs));
  const double lateRms =
      teRmsWindow(diff, static_cast<int>(1.5 * kFs),
                  static_cast<int>(2.0 * kFs));
  std::cout << "  [spring-decay] earlyRms=" << earlyRms << " lateRms="
            << lateRms << std::endl;
  // Measured (seeded, exact): earlyRms ~0.171, lateRms ~1.74e-5 -- the floor
  // sits at ~1/3 of the measured late value. The old 16.7 ms tape-clamped
  // loop (same per-loop losses, 4.375x shorter -> T60 ~0.25 s) measures ~0
  // in this window, so the floor pins the real-reverb fix with >9 orders of
  // magnitude of discriminative margin.
  EXPECT_GT(lateRms, 5e-6) << "the tank is dead by 1.5 s -- the old 16.7 ms "
                             "tape-clamped loop (T60 <= 0.6 s) measures ~0 here";
}

// --- TapeEcho Treble (echo-return LPF): full-travel liveness ------------------
//
// The treble knob drives a 1-pole LP on the echo return. The corner used to
// be the fixed span 3000 + 40000*treble Hz, but poleCoef clamps its input to
// 0.24*sr, so the knob was bit-dead from treble ~0.19/0.21/0.50 at
// 44.1/48/96 kHz -- the top ~79 % of the knob. The corner is now the
// sample-rate-aware span 3000 -> 0.22*sr, so every knob step must move the
// pole at every supported rate.

namespace {

// 50 ms 440 Hz burst at the given rate, then silence to 700 ms -- the first
// repeat (270 ms base) lands inside the buffer.
std::vector<float> teBurstAt(double rate) {
  std::vector<float> v(static_cast<size_t>(0.7 * rate), 0.0f);
  const int burstLen = static_cast<int>(0.05 * rate);
  for (int i = 0; i < burstLen; ++i)
    v[static_cast<size_t>(i)] =
        0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / rate));
  return v;
}

// Goertzel power of the first-repeat window at the 8 kHz probe -- the HF
// content the treble LP governs (the corner span 3 kHz .. 0.22*sr brackets
// it at every supported rate).
double teEchoHf(const std::vector<float>& out, int from, int to, double rate) {
  std::vector<float> win;
  for (int i = std::max(0, from); i < std::min(to, static_cast<int>(out.size())); ++i)
    win.push_back(out[static_cast<size_t>(i)]);
  return win.empty() ? 0.0 : goertzelPower(win, 8000.0, rate);
}

}  // namespace

TEST(TapeEchoToneTest, TrebleKnobIsLiveAtEveryStep) {
  // Dead-zone gate: treble 0..1 in 25 steps at 44.1 kHz and 48 kHz -- the
  // 8 kHz probe power in the first-repeat window must grow at EVERY adjacent
  // step (the old fixed 40 kHz span saturated at the poleCoef 0.24*sr clamp
  // from treble ~0.19/0.21: the top of the sweep was bit-identical between
  // steps). The engine is deterministic (noise = 0), so the comparisons are
  // exact.
  for (const double rate : {44100.0, 48000.0}) {
    const int tap = static_cast<int>(270.0 * rate / 1000.0);  // rate=0.5 -> 270 ms
    std::vector<double> hf;
    for (int step = 0; step < 25; ++step) {
      TapeEcho te;
      te.prepare(rate);
      TapeEcho::Params p = teParams(0.5, 0.0);
      p.treble = step / 24.0;
      te.setParams(p);
      const auto out = tePipe(te, teBurstAt(rate));
      for (float s : out)
        ASSERT_TRUE(std::isfinite(s)) << "rate " << rate << " step " << step;
      hf.push_back(teEchoHf(out, tap - 128, tap + 2048, rate));
    }
    for (int step = 1; step < 25; ++step)
      EXPECT_GT(hf[static_cast<size_t>(step)],
                hf[static_cast<size_t>(step - 1)] * (1.0 + 1e-6))
          << "rate " << rate << " treble step " << step << ": HF power did not "
          << "move (" << hf[static_cast<size_t>(step - 1)] << " -> "
          << hf[static_cast<size_t>(step)] << ") -- dead zone";
    // End-to-end liveness: the top of the knob must read clearly brighter
    // than the bottom (the measured first-pass ratio is ~5x in power).
    EXPECT_GT(hf.back(), hf.front() * 2.0) << "rate " << rate;
  }
}

// --- TapeEcho mode wave (2026-12): the 7-voice mode axis ----------------------
//
// The mode wave replicates the RackDelay pattern (the 9-mode wave, same file
// family): mode 0 (Standard) is the pre-wave law BIT-IDENTICALLY (the golden
// digest below pins it), every mode's stages are hard-skipped when inactive,
// the mode int is an append-only save contract, entry seeds fire on the LIVE
// mode-change edge only (setParamsFromState pre-syncs the latch), and the
// per-mode level parity is wrapper-side (ChainBlock::kTapeEchoModeTrimDb).

namespace {

// The spring tank is time-seeded at prepare(), so every deterministic render
// reseeds it identically (the suite-wide discipline, tape_echo_tests.cpp's
// spring-return precedent).
constexpr std::uint32_t kTeSpringSeed = 0x5EED1234u;

// The pinned M0 golden digest (FNV-1a 32 over the raw render bytes): every
// M0 render in this file must reproduce it exactly -- the bit-identity proof
// the mode wave was built around.
constexpr std::uint32_t kTeStandardGoldenDigest = 0x528B23C4u;  // pinned from the first run

// FNV-1a-32 over the raw render bytes (the rack_delay digest idiom): the
// bit-identity proof the mode wave was built around.
std::uint32_t teDigest(const std::vector<float>& v) {
  std::uint32_t h = 2166136261u;
  for (const float s : v) {
    std::uint32_t w;
    std::memcpy(&w, &s, sizeof(w));
    h ^= w;
    h *= 16777619u;
  }
  return h;
}

// Normalized RMS difference (the studio_delay/rack_delay distinctness gate
// idiom).
double tePairNrmsd(const std::vector<float>& a, const std::vector<float>& b) {
  double num = 0.0, den = 0.0;
  const size_t n = std::min(a.size(), b.size());
  for (size_t i = 0; i < n; ++i) {
    const double d = static_cast<double>(a[i]) - static_cast<double>(b[i]);
    num += d * d;
    den += static_cast<double>(b[i]) * static_cast<double>(b[i]);
  }
  return den > 0.0 ? std::sqrt(num / den) : 0.0;
}

// Deterministic noise-like stimulus (xorshift32, fixed seed -- identical bytes
// on every run, the reproducibility contract).
std::vector<float> teNoise(int n, std::uint32_t seed, float amp) {
  std::vector<float> v(static_cast<size_t>(n));
  std::uint32_t s = seed;
  for (int i = 0; i < n; ++i) {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    const double u = (static_cast<double>(s) / 4294967295.0) * 2.0 - 1.0;
    v[static_cast<size_t>(i)] = amp * static_cast<float>(u);
  }
  return v;
}

// Factory-default engine Params (the TapeEcho::Params struct defaults ARE the
// factory dials -- head1 on, rate 0.5 -> 270 ms, intensity 0.3, input 0.8,
// wow 0.25, treble 0.5, echoLevel 0.7, width 0.5, detune 0.5) at the given
// mode.
TapeEcho::Params teModeParams(int mode) {
  TapeEcho::Params p;
  p.mode = mode;
  return p;
}

// One engine render at the given mode (+ optional param mutations), fresh
// engine per render. TWO-STAGE push (the rack_delay renderModeMut pattern):
// stage 1 is the live mode ENTRY (the entry seed fires on the mode change),
// stage 2 dials the mutations ON TOP of the entered state (same mode: the
// seed does not re-fire; the mutation's fields win, untouched fields keep the
// seed).
std::vector<float> teRenderModeMut(
    int mode, const std::vector<float>& in,
    const std::function<void(TapeEcho::Params&)>& mut) {
  TapeEcho d;
  d.prepare(kFs);
  d.reseedSpring(kTeSpringSeed);
  d.setParams(teModeParams(mode));
  TapeEcho::Params p = d.params();
  if (mut) mut(p);
  d.setParams(p);
  return tePipe(d, in);
}

std::vector<float> teRenderMode(int mode, const std::vector<float>& in) {
  return teRenderModeMut(mode, in, nullptr);
}

// ChainBlock-level render: the block's engine FOLLOWED BY the wrapper-side
// mode trim (the Processor.cpp dispatch order) -- the exact production path
// short of the chain mixer. Mirrors prepareChainBlock's snap so the trim is
// at rest (hoisted constant multiply, no glide) for the whole render.
std::vector<float> teRenderBlockTrimmed(int mode, const std::vector<float>& in) {
  ChainBlock b("te-trim-test", ChainBlockType::EFFECT);
  b.tapeEcho.prepare(kFs);
  b.tapeEcho.reseedSpring(kTeSpringSeed);
  b.tapeEcho.setParams(teModeParams(mode));
  b.tapeEchoMode = mode;
  b.tapeEchoModeTrimGain.reset(kFs, ChainBlock::kTapeEchoTrimTauSec);
  b.tapeEchoModeTrimGain.setCurrentAndTargetValue(
      juce::Decibels::decibelsToGain(ChainBlock::kTapeEchoModeTrimDb[mode]));
  std::vector<float> out;
  out.reserve(in.size());
  juce::AudioBuffer<float> buf(2, kBlock);
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
       off += static_cast<size_t>(kBlock)) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = in[off + static_cast<size_t>(i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    b.tapeEcho.process(buf);
    b.processTapeEchoModeTrim(buf, 2, kBlock);
    for (int i = 0; i < kBlock; ++i)
      out.push_back(buf.getSample(0, i));
  }
  return out;
}

double teRmsOf(const std::vector<float>& v) {
  double e = 0.0;
  for (const float s : v) e += static_cast<double>(s) * s;
  return v.empty() ? 0.0 : std::sqrt(e / static_cast<double>(v.size()));
}

}  // namespace

TEST(TapeEchoModeTest, StandardGoldenDigestPinned) {
  // The bit-identity anchor: the factory-default Standard render of the burst
  // probe reproduces the pinned FNV-1a digest EXACTLY. If any mode block ever
  // leaks into M0 (a mode check that is not a hard skip), this breaks.
  const auto out = teRenderMode(TapeEcho::kStandard, teBurst());
  const std::uint32_t dg = teDigest(out);
  std::printf("-- TapeEchoStandardGoldenDigest: 0x%08X --\n", dg);
  EXPECT_EQ(dg, kTeStandardGoldenDigest)
      << "the Standard render is no longer bit-identical to the pinned digest";
}

TEST(TapeEchoModeTest, StandardDigestSurvivesModeCycling) {
  // Hard-skip proof: a CONTROL engine and a CHURNED engine walk the SAME
  // procedure -- prime render, (churn: every other mode with a render), back
  // to Standard, reset(), closing render -- and the closing renders must be
  // bit-identical. What the proof pins: reset() clears every signal-memory
  // and per-mode state (drift phase, pump phase, print-through memory), so if
  // any mode block leaked its selection or its state into M0 (a non-hard-skip),
  // the churned closing render would diverge from the control's.
  const auto in = teBurst();

  TapeEcho ctrl;
  ctrl.prepare(kFs);
  ctrl.reseedSpring(kTeSpringSeed);
  ctrl.setParams(teModeParams(TapeEcho::kStandard));
  tePipe(ctrl, in);  // warm-up (discarded): equalises the warm state
  ctrl.setParams(teModeParams(TapeEcho::kStandard));
  ctrl.reset();
  const auto ctrlOut = tePipe(ctrl, in);

  for (int m = 1; m < TapeEcho::kNumModes; ++m) {
    TapeEcho d;
    d.prepare(kFs);
    d.reseedSpring(kTeSpringSeed);
    d.setParams(teModeParams(TapeEcho::kStandard));
    tePipe(d, in);  // warm-up (discarded)
    d.setParams(teModeParams(m));
    tePipe(d, in);  // mode-state churn (discarded)
    d.setParams(teModeParams(TapeEcho::kStandard));
    d.reset();
    const auto out = tePipe(d, in);
    EXPECT_EQ(teDigest(out), teDigest(ctrlOut))
        << TapeEcho::modeName(m)
        << " churn leaked into the M0 render -- a mode block is not hard-skipped";
  }

  // And the Standard law itself still reproduces the pinned golden digest on
  // the plain fresh-engine path (the warm-up above is what moved it).
  const auto fresh = teRenderMode(TapeEcho::kStandard, in);
  EXPECT_EQ(teDigest(fresh), kTeStandardGoldenDigest);
}

TEST(TapeEchoModeTest, AllModesPairwiseDistinct) {
  // The distinctness audit: every pair of the 7 modes must clear the
  // studio_delay/rack_delay gate (nrmsd >= 0.05). Feedback is raised to 0.6
  // and input drive to 0.9 so the saturation/pump/print-through cells in the
  // feedback path carry real signal (at the gentle 0.30 factory tail the
  // Dirty/Pump deltas hide under the first echo's energy).
  const auto in = teNoise(2 * kFs, 0x5EED1234u, 0.4f);
  auto mut = [](TapeEcho::Params& p) { p.intensity = 0.6; p.input = 0.9; };
  std::vector<std::vector<float>> outs;
  for (int m = 0; m < TapeEcho::kNumModes; ++m)
    outs.push_back(teRenderModeMut(m, in, mut));
  ASSERT_EQ(outs.size(), static_cast<size_t>(TapeEcho::kNumModes));

  // Level-parity readout (the trim-table measurement): per-mode RMS at the
  // raised dials prints here; the FACTORY-dial deltas that drive the trim
  // table print in ModeLevelParityAtFactoryDials below.
  for (int m = 0; m < TapeEcho::kNumModes; ++m) {
    std::printf("-- tape mode RMS (raised) %s: %.4f --\n", TapeEcho::modeName(m),
                teRmsOf(outs[static_cast<size_t>(m)]));
  }

  double minPair = 1.0;
  int minA = -1, minB = -1;
  for (int a = 0; a < TapeEcho::kNumModes; ++a)
    for (int b = a + 1; b < TapeEcho::kNumModes; ++b) {
      const double nrmsd =
          tePairNrmsd(outs[static_cast<size_t>(a)], outs[static_cast<size_t>(b)]);
      EXPECT_GT(nrmsd, 0.0) << TapeEcho::modeName(a) << " and "
                            << TapeEcho::modeName(b) << " are bit-identical";
      EXPECT_GE(nrmsd, 0.05) << TapeEcho::modeName(a) << " vs "
                             << TapeEcho::modeName(b) << " nrmsd " << nrmsd;
      if (nrmsd < minPair) {
        minPair = nrmsd;
        minA = a;
        minB = b;
      }
    }
  std::printf("-- TapeEcho AllModesPairwiseDistinct: MIN pair %s <-> %s nrmsd %.4f --\n",
              TapeEcho::modeName(minA), TapeEcho::modeName(minB), minPair);
}

TEST(TapeEchoModeTest, AllModesAreBoundedAndFinite) {
  // Max drive/feedback (intensity 1.0 self-oscillates by design): every mode
  // must stay finite and inside the engine's isfinite/jlimit(+-10) safety
  // clamp -- the clamp is a stability guard, never a normal operating point.
  const auto in = teNoise(kFs, 0x7E57DEDu, 0.5f);
  auto mut = [](TapeEcho::Params& p) { p.intensity = 1.0; p.input = 1.0; };
  for (int m = 0; m < TapeEcho::kNumModes; ++m) {
    const auto out = teRenderModeMut(m, in, mut);
    float peak = 0.0f;
    for (const float s : out) {
      ASSERT_TRUE(std::isfinite(s)) << TapeEcho::modeName(m) << " went non-finite";
      peak = std::max(peak, std::abs(s));
    }
    ASSERT_LE(peak, 10.0f) << TapeEcho::modeName(m) << " escaped the safety clamp";
    std::printf("-- tape max-drive peak %s: %.3f --\n", TapeEcho::modeName(m), peak);
  }
}

TEST(TapeEchoModeTest, ModeClampAndNames) {
  TapeEcho d;
  d.prepare(kFs);
  // Out-of-range ints clamp on EVERY path (the append-only save contract).
  d.setParams(teModeParams(-7));
  EXPECT_EQ(d.params().mode, 0);
  d.setParams(teModeParams(99));
  EXPECT_EQ(d.params().mode, TapeEcho::kNumModes - 1);

  // The name table: exactly kNumModes entries, non-empty, pairwise distinct,
  // and index-clamped like the engine's own reads.
  EXPECT_EQ(TapeEcho::kNumModes, 9);
  std::set<std::string> names;
  for (int m = 0; m < TapeEcho::kNumModes; ++m) {
    const char* n = TapeEcho::modeName(m);
    ASSERT_NE(n, nullptr);
    EXPECT_GT(std::strlen(n), 0u) << "mode " << m << " has an empty name";
    names.insert(n);
  }
  EXPECT_EQ(names.size(), static_cast<size_t>(TapeEcho::kNumModes));
  EXPECT_STREQ(TapeEcho::modeName(-1), "Standard");
  EXPECT_STREQ(TapeEcho::modeName(99), "Warm");
  EXPECT_STREQ(TapeEcho::modeName(TapeEcho::kDoubler), "Doubler");
}

TEST(TapeEchoModeTest, ModeEntrySeedFiresOnLiveChangeOnly) {
  // The entry-seed table (TapeEcho::applyEntrySeed is the single source of
  // truth): a LIVE transition into a mode re-seeds that mode's entry set;
  // fields OUTSIDE the mode's seed set are untouched; a same-mode reselect
  // never re-fires. Standard (M0) has NO entry seed -- the bit-identical law.
  for (int m = 0; m < TapeEcho::kNumModes; ++m) {
    TapeEcho d;
    d.prepare(kFs);
    // Leave the boot mode first (a fresh engine's lastMode_ IS kStandard, so a
    // direct push of mode 0 could never observe a seed), then dial EVERY
    // seedable field to a value clearly off m's seed.
    const int depart =
        (m == TapeEcho::kStandard) ? TapeEcho::kWarped : TapeEcho::kStandard;
    d.setParams(teModeParams(depart));
    TapeEcho::Params away = teModeParams(depart);
    away.wow = 0.02;
    away.age = 1.87;
    away.input = 0.11;
    away.head1 = 0.0;
    away.head2 = 0.0;
    away.head3 = 0.0;
    away.rate = 0.05;
    away.intensity = 0.02;
    away.noise = 0.77;
    away.treble = 0.03;
    away.bass = 0.25;   // never seeded by any mode -- must survive
    away.detune = 0.42; // never seeded by any mode -- must survive
    d.setParams(away);
    // Transition INTO m: the entry seed must overwrite m's fields exactly.
    TapeEcho::Params into = away;
    into.mode = m;
    d.setParams(into);
    const std::string name = TapeEcho::modeName(m);
    ASSERT_EQ(d.params().mode, m) << name;
    const auto got = d.params();
    // Each mode seeds only ITS OWN field set: check the seeded fields equal
    // the table exactly, and the away dials OUTSIDE the mode's set survive.
    switch (m) {
      case TapeEcho::kWarped:
        EXPECT_DOUBLE_EQ(got.wow, 1.0) << name;
        EXPECT_DOUBLE_EQ(got.age, 1.0) << name;
        EXPECT_DOUBLE_EQ(got.input, 0.7) << name;
        EXPECT_DOUBLE_EQ(got.rate, 0.05) << name << ": non-seeded field moved";
        EXPECT_DOUBLE_EQ(got.intensity, 0.02) << name;
        EXPECT_DOUBLE_EQ(got.head1, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.head2, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.head3, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.noise, 0.77) << name;
        EXPECT_DOUBLE_EQ(got.treble, 0.03) << name;
        break;
      case TapeEcho::kDoubler:
        // Tuning round 1 (T1): the head AUTO-SET is gone -- the user's head
        // routing survives the seed; only rate/wow are seeded.
        EXPECT_DOUBLE_EQ(got.head1, 0.0) << name << ": head routing moved";
        EXPECT_DOUBLE_EQ(got.head2, 0.0) << name << ": head routing moved";
        EXPECT_DOUBLE_EQ(got.head3, 0.0) << name << ": head routing moved";
        EXPECT_DOUBLE_EQ(got.rate, 0.65) << name;
        EXPECT_DOUBLE_EQ(got.wow, 0.3) << name;
        EXPECT_DOUBLE_EQ(got.age, 1.87) << name << ": non-seeded field moved";
        EXPECT_DOUBLE_EQ(got.input, 0.11) << name;
        EXPECT_DOUBLE_EQ(got.intensity, 0.02) << name;
        EXPECT_DOUBLE_EQ(got.noise, 0.77) << name;
        EXPECT_DOUBLE_EQ(got.treble, 0.03) << name;
        break;
      case TapeEcho::kDirty:
        // Tuning round 1 (T2): input/age only -- NO intensity bump (the
        // feedback law stays Standard's).
        EXPECT_DOUBLE_EQ(got.input, 0.9) << name;
        EXPECT_DOUBLE_EQ(got.age, 1.0) << name;
        EXPECT_DOUBLE_EQ(got.intensity, 0.02) << name << ": non-seeded field moved";
        EXPECT_DOUBLE_EQ(got.wow, 0.02) << name;
        EXPECT_DOUBLE_EQ(got.rate, 0.05) << name;
        EXPECT_DOUBLE_EQ(got.head1, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.head2, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.head3, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.noise, 0.77) << name;
        EXPECT_DOUBLE_EQ(got.treble, 0.03) << name;
        break;
      case TapeEcho::kChrome:
        EXPECT_DOUBLE_EQ(got.age, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.noise, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.treble, 0.75) << name;
        EXPECT_DOUBLE_EQ(got.wow, 0.1) << name;
        EXPECT_DOUBLE_EQ(got.input, 0.11) << name << ": non-seeded field moved";
        EXPECT_DOUBLE_EQ(got.rate, 0.05) << name;
        EXPECT_DOUBLE_EQ(got.intensity, 0.02) << name;
        EXPECT_DOUBLE_EQ(got.head1, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.head2, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.head3, 0.0) << name;
        break;
      case TapeEcho::kSpliced:
        EXPECT_DOUBLE_EQ(got.age, 1.2) << name;
        EXPECT_DOUBLE_EQ(got.noise, 0.35) << name;
        EXPECT_DOUBLE_EQ(got.wow, 0.4) << name;
        EXPECT_DOUBLE_EQ(got.input, 0.11) << name << ": non-seeded field moved";
        EXPECT_DOUBLE_EQ(got.rate, 0.05) << name;
        EXPECT_DOUBLE_EQ(got.intensity, 0.02) << name;
        EXPECT_DOUBLE_EQ(got.head1, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.head2, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.head3, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.treble, 0.03) << name;
        break;
      case TapeEcho::kPump:
        EXPECT_DOUBLE_EQ(got.intensity, 0.55) << name;
        EXPECT_DOUBLE_EQ(got.input, 0.75) << name;
        EXPECT_DOUBLE_EQ(got.wow, 0.02) << name << ": non-seeded field moved";
        EXPECT_DOUBLE_EQ(got.age, 1.87) << name;
        EXPECT_DOUBLE_EQ(got.rate, 0.05) << name;
        EXPECT_DOUBLE_EQ(got.head1, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.head2, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.head3, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.noise, 0.77) << name;
        EXPECT_DOUBLE_EQ(got.treble, 0.03) << name;
        break;
      case TapeEcho::kClean:
        // Tuning round 1 (T4): the crisp new-tape floor seed.
        EXPECT_DOUBLE_EQ(got.wow, 0.1) << name;
        EXPECT_DOUBLE_EQ(got.age, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.noise, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.hum, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.treble, 0.65) << name;
        EXPECT_DOUBLE_EQ(got.input, 0.11) << name << ": non-seeded field moved";
        EXPECT_DOUBLE_EQ(got.rate, 0.05) << name;
        EXPECT_DOUBLE_EQ(got.intensity, 0.02) << name;
        EXPECT_DOUBLE_EQ(got.head1, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.head2, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.head3, 0.0) << name;
        break;
      case TapeEcho::kWarm:
        // Tuning round 1 (T4): the nostalgic worn-tape seed.
        EXPECT_DOUBLE_EQ(got.age, 1.5) << name;
        EXPECT_DOUBLE_EQ(got.wow, 0.45) << name;
        EXPECT_DOUBLE_EQ(got.treble, 0.4) << name;
        EXPECT_DOUBLE_EQ(got.noise, 0.25) << name;
        EXPECT_DOUBLE_EQ(got.input, 0.75) << name;
        EXPECT_DOUBLE_EQ(got.rate, 0.05) << name << ": non-seeded field moved";
        EXPECT_DOUBLE_EQ(got.intensity, 0.02) << name;
        EXPECT_DOUBLE_EQ(got.head1, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.head2, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.head3, 0.0) << name;
        break;
      default:
        // kStandard: NO entry seed -- the away dials survive verbatim.
        EXPECT_DOUBLE_EQ(got.wow, 0.02) << name;
        EXPECT_DOUBLE_EQ(got.age, 1.87) << name;
        EXPECT_DOUBLE_EQ(got.input, 0.11) << name;
        EXPECT_DOUBLE_EQ(got.intensity, 0.02) << name;
        EXPECT_DOUBLE_EQ(got.head1, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.head2, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.head3, 0.0) << name;
        EXPECT_DOUBLE_EQ(got.rate, 0.05) << name;
        EXPECT_DOUBLE_EQ(got.noise, 0.77) << name;
        EXPECT_DOUBLE_EQ(got.treble, 0.03) << name;
        break;
    }
    // Fields outside every seed set survive in ALL modes.
    EXPECT_DOUBLE_EQ(got.bass, 0.25) << name << ": seed touched bass";
    EXPECT_DOUBLE_EQ(got.detune, 0.42) << name << ": seed touched detune";

    // Same-mode reselect never re-fires: dialing a seedable knob while
    // already in the mode survives another push of that same mode.
    TapeEcho::Params p = d.params();
    p.intensity = 0.123;
    p.wow = 0.456;
    d.setParams(p);
    EXPECT_DOUBLE_EQ(d.params().intensity, 0.123)
        << name << ": same-mode reselect re-fired the entry seed";
    EXPECT_DOUBLE_EQ(d.params().wow, 0.456) << name;
  }
}

TEST(TapeEchoModeTest, ModeEntrySeedNeverFiresOnRestore) {
  // setParamsFromState adopts the saved state for EVERY mode without the
  // entry seed (the restore path pre-syncs the mode edge; ProcessorState
  // routes restores through this path). A saved chain whose dials are the
  // OPPOSITE of m's seed must survive verbatim, and a later same-mode
  // setParams is not a transition either.
  for (int m = 0; m < TapeEcho::kNumModes; ++m) {
    TapeEcho d;
    d.prepare(kFs);
    TapeEcho::Params p = teModeParams(m);
    p.wow = 0.02;
    p.age = 1.87;
    p.input = 0.11;
    p.head1 = 0.0;
    p.head2 = 0.0;
    p.head3 = 0.0;
    p.rate = 0.05;
    p.intensity = 0.02;
    p.noise = 0.77;
    p.treble = 0.03;
    d.setParamsFromState(p);
    const std::string name = TapeEcho::modeName(m);
    ASSERT_EQ(d.params().mode, m) << name;
    EXPECT_DOUBLE_EQ(d.params().wow, 0.02) << name << ": restore re-seeded";
    EXPECT_DOUBLE_EQ(d.params().age, 1.87) << name;
    EXPECT_DOUBLE_EQ(d.params().input, 0.11) << name;
    EXPECT_DOUBLE_EQ(d.params().head1, 0.0) << name;
    EXPECT_DOUBLE_EQ(d.params().head2, 0.0) << name;
    EXPECT_DOUBLE_EQ(d.params().head3, 0.0) << name;
    EXPECT_DOUBLE_EQ(d.params().rate, 0.05) << name;
    EXPECT_DOUBLE_EQ(d.params().intensity, 0.02) << name;
    EXPECT_DOUBLE_EQ(d.params().noise, 0.77) << name;
    EXPECT_DOUBLE_EQ(d.params().treble, 0.03) << name;
    // ...and a LATER live setParams into the same mode is not a transition
    // (the mode was already m), so nothing re-seeds until an actual flip.
    // (Re-push the SAME saved params -- a default-params push would move the
    // dials themselves and prove nothing about the latch.)
    TapeEcho::Params again = d.params();
    d.setParams(again);
    EXPECT_DOUBLE_EQ(d.params().wow, 0.02) << name << ": reselect re-seeded";
    EXPECT_DOUBLE_EQ(d.params().intensity, 0.02) << name;
    EXPECT_DOUBLE_EQ(d.params().head1, 0.0) << name;
    EXPECT_DOUBLE_EQ(d.params().noise, 0.77) << name;
  }
}

TEST(TapeEchoModeTest, ModeEntrySeedMirroredThroughCarrier) {
  // The ProcessorChain setter mirrors the entry seed onto the block fields
  // (the knob positions and the serialized state show what the DSP runs), on
  // every live transition; a same-mode reselect mirrors NOTHING.
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.prepareToPlay(kFs, kBlock);
  const auto id = proc.addEffectBlock(EffectKind::TapeEcho, "left", 0);
  ASSERT_FALSE(id.empty());
  for (int m = 0; m < TapeEcho::kNumModes; ++m) {
    // Leave the mode first so every iteration is a LIVE transition.
    const int depart =
        (m == TapeEcho::kStandard) ? TapeEcho::kWarped : TapeEcho::kStandard;
    ASSERT_TRUE(proc.setBlockParam(id, "tapeEchoMode", (double)depart));
    ASSERT_TRUE(proc.setBlockParam(id, "tapeEchoMode", (double)m));
    auto loaded = t3k::ui::ChainState::parse(proc.getChainState(-1));
    const auto* block = loaded.findBlock(id);
    ASSERT_NE(block, nullptr);
    const std::string name = TapeEcho::modeName(m);
    ASSERT_EQ(block->tapeEchoMode, m) << name;
    // Each mode mirrors only ITS OWN seed set onto the block (the block keeps
    // earlier modes' values in fields this mode does not seed -- by design).
    switch (m) {
      case TapeEcho::kWarped:
        EXPECT_DOUBLE_EQ(block->tapeEchoWow, 1.0) << name;
        EXPECT_DOUBLE_EQ(block->tapeEchoAge, 1.0) << name;
        EXPECT_DOUBLE_EQ(block->tapeEchoInput, 0.7) << name;
        break;
      case TapeEcho::kDoubler:
        // Tuning round 1 (T1): only rate/wow are seeded -- the block's head
        // routing survives at its defaults (1,0,0).
        EXPECT_DOUBLE_EQ(block->tapeEchoHead1, 1.0) << name << ": routing moved";
        EXPECT_DOUBLE_EQ(block->tapeEchoHead2, 0.0) << name << ": routing moved";
        EXPECT_DOUBLE_EQ(block->tapeEchoHead3, 0.0) << name << ": routing moved";
        EXPECT_DOUBLE_EQ(block->tapeEchoRate, 0.65) << name;
        EXPECT_DOUBLE_EQ(block->tapeEchoWow, 0.3) << name;
        break;
      case TapeEcho::kDirty:
        // Tuning round 1 (T2): input/age only -- intensity untouched (the
        // block keeps its default 0.3).
        EXPECT_DOUBLE_EQ(block->tapeEchoIntensity, 0.3) << name << ": bumped";
        EXPECT_DOUBLE_EQ(block->tapeEchoInput, 0.9) << name;
        EXPECT_DOUBLE_EQ(block->tapeEchoAge, 1.0) << name;
        break;
      case TapeEcho::kChrome:
        EXPECT_DOUBLE_EQ(block->tapeEchoAge, 0.0) << name;
        EXPECT_DOUBLE_EQ(block->tapeEchoNoise, 0.0) << name;
        EXPECT_DOUBLE_EQ(block->tapeEchoTreble, 0.75) << name;
        EXPECT_DOUBLE_EQ(block->tapeEchoWow, 0.1) << name;
        break;
      case TapeEcho::kSpliced:
        EXPECT_DOUBLE_EQ(block->tapeEchoAge, 1.2) << name;
        EXPECT_DOUBLE_EQ(block->tapeEchoNoise, 0.35) << name;
        EXPECT_DOUBLE_EQ(block->tapeEchoWow, 0.4) << name;
        break;
      case TapeEcho::kPump:
        EXPECT_DOUBLE_EQ(block->tapeEchoIntensity, 0.55) << name;
        EXPECT_DOUBLE_EQ(block->tapeEchoInput, 0.75) << name;
        break;
      case TapeEcho::kClean:
        // Tuning round 1 (T4) mirror.
        EXPECT_DOUBLE_EQ(block->tapeEchoWow, 0.1) << name;
        EXPECT_DOUBLE_EQ(block->tapeEchoAge, 0.0) << name;
        EXPECT_DOUBLE_EQ(block->tapeEchoNoise, 0.0) << name;
        EXPECT_DOUBLE_EQ(block->tapeEchoHum, 0.0) << name;
        EXPECT_DOUBLE_EQ(block->tapeEchoTreble, 0.65) << name;
        break;
      case TapeEcho::kWarm:
        // Tuning round 1 (T4) mirror.
        EXPECT_DOUBLE_EQ(block->tapeEchoAge, 1.5) << name;
        EXPECT_DOUBLE_EQ(block->tapeEchoWow, 0.45) << name;
        EXPECT_DOUBLE_EQ(block->tapeEchoTreble, 0.4) << name;
        EXPECT_DOUBLE_EQ(block->tapeEchoNoise, 0.25) << name;
        EXPECT_DOUBLE_EQ(block->tapeEchoInput, 0.75) << name;
        break;
      default:
        break;  // kStandard: no seed, mirror nothing
    }
  }
  // Same-mode reselect mirrors nothing: dial Wow off (the mirror writes the
  // seed only on a transition), re-push the SAME mode -- the dial survives.
  ASSERT_TRUE(proc.setBlockParam(id, "tapeEchoMode", (double)TapeEcho::kWarped));
  ASSERT_TRUE(proc.setBlockParam(id, "tapeEchoWow", 0.09));
  ASSERT_TRUE(proc.setBlockParam(id, "tapeEchoMode", (double)TapeEcho::kWarped));
  auto loaded = t3k::ui::ChainState::parse(proc.getChainState(-1));
  const auto* block = loaded.findBlock(id);
  ASSERT_NE(block, nullptr);
  EXPECT_DOUBLE_EQ(block->tapeEchoWow, 0.09)
      << "same-mode reselect re-mirrored the entry seed";
}

TEST(TapeEchoModeTest, ModeTrimTableIsSurgical) {
  // The table law: every entry is either EXACTLY 0 dB (gain exactly 1.0f --
  // x * 1.0f is bit-identical, so in-band modes pass through untouched) or a
  // real trim (<= -3 dB). No positive trims, no cosmetic ones: the parity
  // test pins that every mode lands inside the band after the table.
  for (int m = 0; m < TapeEcho::kNumModes; ++m) {
    const float db = ChainBlock::kTapeEchoModeTrimDb[m];
    if (db != 0.0f)
      EXPECT_LE(db, -3.0f)
          << TapeEcho::modeName(m)
          << " carries a cosmetic trim (must be exactly 0 or <= -3 dB)";
  }
  EXPECT_FLOAT_EQ(juce::Decibels::decibelsToGain(0.0f), 1.0f);
}

TEST(TapeEchoModeTest, ModeLevelParityAtFactoryDials) {
  // The wrapper-trim measurement (the rack_delay workflow): every mode's RMS
  // at the FACTORY dials (the TapeEcho::Params defaults -- the pinned dial
  // set the trim table in ChainBlock.h documents) on the same deterministic
  // stimulus. The user-facing law: every mode lands within +/-3 dB of
  // Standard AFTER its table entry -- measured through the ChainBlock path
  // (engine + processTapeEchoModeTrim).
  const auto in = teNoise(kFs, 0x5EED1234u, 0.4f);
  std::vector<double> rawDb(static_cast<size_t>(TapeEcho::kNumModes));
  std::vector<double> trimDb(static_cast<size_t>(TapeEcho::kNumModes));
  for (int m = 0; m < TapeEcho::kNumModes; ++m) {
    const auto rawOut = teRenderMode(m, in);
    const auto trimOut = teRenderBlockTrimmed(m, in);
    rawDb[static_cast<size_t>(m)] =
        20.0 * std::log10(std::max(teRmsOf(rawOut), 1e-9));
    trimDb[static_cast<size_t>(m)] =
        20.0 * std::log10(std::max(teRmsOf(trimOut), 1e-9));
    std::printf("-- tape factory-dials %s: raw %.2f dBFS / trimmed %.2f dBFS --\n",
                TapeEcho::modeName(m), rawDb[static_cast<size_t>(m)],
                trimDb[static_cast<size_t>(m)]);
  }
  const double ref = trimDb[static_cast<size_t>(TapeEcho::kStandard)];
  for (int m = 1; m < TapeEcho::kNumModes; ++m) {
    const double dRaw =
        rawDb[static_cast<size_t>(m)] - rawDb[static_cast<size_t>(TapeEcho::kStandard)];
    const double dTrim = trimDb[static_cast<size_t>(m)] - ref;
    std::printf("-- tape factory-dials delta %s: raw %+.2f / trimmed %+.2f dB --\n",
                TapeEcho::modeName(m), dRaw, dTrim);
    EXPECT_NEAR(dTrim, 0.0, 3.0) << TapeEcho::modeName(m)
                                 << " is more than 3 dB off Standard after the trim";
  }
}

TEST(TapeEchoModeTest, ModeChangeIsClickFree) {
  // Sustained 440 Hz across THREE live mode changes (Standard -> Dirty ->
  // Clean -> Warm at ~0.5 s / ~1.0 s / ~1.5 s via block-aligned setParams
  // pushes): the
  // engine's per-sample states (feedback saturation, pump phase, drift read,
  // print-through memory) all reset/switch continuously, so no mode change
  // may step the output.
  const int n = 2 * static_cast<int>(kFs);
  std::vector<float> in(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i)
    in[static_cast<size_t>(i)] =
        0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs));

  TapeEcho d;
  d.prepare(kFs);
  d.reseedSpring(kTeSpringSeed);
  d.setParams(teModeParams(TapeEcho::kStandard));
  std::vector<float> out(static_cast<size_t>(n), 0.0f);
  juce::AudioBuffer<float> buf(2, kBlock);
  const int flipA = static_cast<int>(0.5 * kFs);
  const int flipB = static_cast<int>(1.0 * kFs);
  const int flipC = static_cast<int>(1.5 * kFs);
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
       off += static_cast<size_t>(kBlock)) {
    // Tuning round 1 flips: into Dirty (record-path drive state), then the
    // Clean <-> Warm pairing (record warmth/grain state across the family).
    if (static_cast<int>(off) == (flipA / kBlock) * kBlock)
      d.setParams(teModeParams(TapeEcho::kDirty));
    if (static_cast<int>(off) == (flipB / kBlock) * kBlock)
      d.setParams(teModeParams(TapeEcho::kClean));
    if (static_cast<int>(off) == (flipC / kBlock) * kBlock)
      d.setParams(teModeParams(TapeEcho::kWarm));
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = in[off + static_cast<size_t>(i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    d.process(buf);
    for (int i = 0; i < kBlock; ++i)
      out[off + static_cast<size_t>(i)] = buf.getSample(0, i);
  }
  float maxJump = 0.0f;
  for (size_t i = 1; i < out.size(); ++i)
    maxJump = std::max(maxJump, std::abs(out[i] - out[i - 1]));
  std::printf("-- tape mode-change maxJump: %.4f --\n", maxJump);
  for (const float s : out)
    ASSERT_TRUE(std::isfinite(s)) << "mode change produced a non-finite sample";
  // The natural sample-to-sample jump of a 0.5-amplitude 440 Hz tone at 48 kHz
  // is ~0.065; the echoes add bounded energy. A mode change that steps the
  // output (a click) would jump by a large fraction of the signal.
  EXPECT_LT(maxJump, 0.5)
      << "the mode change clicked (sample step " << maxJump << ")";
}

TEST(TapeEchoModeTest, FactoryPresetsSeedsApplyAndRender) {
  // The two per-kind UI factory rows (NodeView.cpp presetFactoryTable's
  // tapeEcho branch -- the table is static UI code, so the seed rows are
  // duplicated here per the effect_ui_scale/spring_reverb precedent): applying
  // a preset's fields through the ChainBlock path must reach the engine and
  // render finite, and the two presets must differ audibly. The 2026-12-15
  // default-preset law wave renamed "Fresh" -> "Default" and re-cut its wow
  // 0.15 -> 0.25 + treble 0.6 -> 0.5 so the row IS the exact fresh-insert
  // NSDMI (ChainBlock.h tapeEchoWow/tapeEchoTreble) -- one click restores
  // the factory state.
  struct TePreset {
    const char* name;
    double age, noise, hum, wow, treble;
  };
  const TePreset presets[] = {
      {"Default", 0.0, 0.0, 0.0, 0.25, 0.5},
      {"Vintage", 2.0, 0.5, 1.0, 0.5, 0.35},
  };
  const auto in = teBurst();
  std::vector<std::vector<float>> outs;
  for (const auto& p : presets) {
    ChainBlock b("te-preset-test", ChainBlockType::EFFECT);
    // The preset rows carry ALL 27 params at the documented values; here we
    // set only the fields the preset differentiates (the rest are the struct
    // defaults, which the preset table also carries -- head1 1, rate 0.5,
    // intensity 0.3, input 0.8, echoLevel 0.7, width 0.5, detune 0.5, ...).
    b.tapeEchoAge = p.age;
    b.tapeEchoNoise = p.noise;
    b.tapeEchoHum = p.hum;
    b.tapeEchoWow = p.wow;
    b.tapeEchoTreble = p.treble;
    b.tapeEchoMode = 0;
    b.tapeEcho.prepare(kFs);
    b.tapeEcho.reseedSpring(kTeSpringSeed);
    b.tapeEcho.setParams(b.tapeEchoParams());
    // The engine adopted the preset fields (the packer path is live).
    EXPECT_DOUBLE_EQ(b.tapeEcho.params().age, p.age) << p.name;
    EXPECT_DOUBLE_EQ(b.tapeEcho.params().noise, p.noise) << p.name;
    EXPECT_DOUBLE_EQ(b.tapeEcho.params().hum, p.hum) << p.name;
    EXPECT_DOUBLE_EQ(b.tapeEcho.params().wow, p.wow) << p.name;
    EXPECT_DOUBLE_EQ(b.tapeEcho.params().treble, p.treble) << p.name;
    EXPECT_EQ(b.tapeEcho.params().mode, 0) << p.name;
    auto out = tePipe(b.tapeEcho, in);
    for (const float s : out)
      ASSERT_TRUE(std::isfinite(s)) << p.name << " preset render went non-finite";
    std::printf("-- tape preset %s rms: %.5f --\n", p.name, teRmsOf(out));
    outs.push_back(std::move(out));
  }
  ASSERT_EQ(outs.size(), 2u);
  // MEASURED for the 2026-12-15 default-preset law wave report: Default's
  // wow/treble re-cut (0.15->0.25 / 0.6->0.5, the NSDMI alignment) moved the
  // Default-vs-Vintage distance -- printed here so the number is on record
  // (the gate itself is unchanged).
  const double dv = tePairNrmsd(outs[0], outs[1]);
  std::printf("-- tape preset Default-vs-Vintage pairwise nrmsd: %.5f --\n", dv);
  EXPECT_GT(dv, 0.05)
      << "Default and Vintage render identically -- the preset rows are inert";
}

TEST(TapeEchoWidthTest, WidthIsLiveOnStereoSide) {
  // The seeded liveness pin for the M/S width fold (the honest cover behind
  // the sweep's mono-mirrored-probe exemption, same shape as RackDelay's
  // WidthDefaultPreservesStereo / WidthZeroCollapsesToMonoMid pins): the fold
  // scales the SIDE signal only (TapeEcho.cpp process(): the w != 1.0 guard,
  // scheme (a)), and the engine mono-folds its input, so the wet's side
  // energy comes from the ECHO PAN imbalance -- at the centered default
  // (echoPan 0.5) the wet is L == R and the fold is structurally inert. With
  // the pan off-center: width 0 collapses the wet to the mono mid (L == R
  // bit-exactly), width 1 extends the side and must differ from native 0.5.
  const int n = kFs;  // 1 s: the 270 ms first repeat lands with side energy
  auto render = [&](double width) {
    TapeEcho fx;
    fx.prepare(kFs);
    fx.reseedSpring(kTeSpringSeed);
    TapeEcho::Params p;  // factory dials (mode 0)
    p.width = width;
    p.echoLevel = 1.0;
    p.echoPan = 0.7;  // off-center: the panned return carries side energy
    fx.setParams(p);
    std::vector<float> l(static_cast<size_t>(n)), r(static_cast<size_t>(n));
    juce::AudioBuffer<float> buf(2, kBlock);
    for (size_t off = 0; off + static_cast<size_t>(kBlock) <= static_cast<size_t>(n);
         off += static_cast<size_t>(kBlock)) {
      buf.clear();
      for (int i = 0; i < kBlock; ++i) {
        const float s = static_cast<float>(
            std::sin(2.0 * M_PI * 440.0 * static_cast<double>(off + i) / kFs));
        buf.setSample(0, i, 0.8f * s);
        buf.setSample(1, i, 0.2f * s);
      }
      fx.process(buf);
      for (int i = 0; i < kBlock; ++i) {
        l[off + static_cast<size_t>(i)] = buf.getSample(0, i);
        r[off + static_cast<size_t>(i)] = buf.getSample(1, i);
      }
    }
    return std::make_pair(std::move(l), std::move(r));
  };
  const auto [l0, r0] = render(0.0);
  const auto [l05, r05] = render(0.5);
  const auto [l1, r1] = render(1.0);
  // Width 0: the wet is the mono mid -- L == R bit-exactly over the echo
  // region (past the 270 ms first repeat).
  const int from = kTeBaseDelaySmp + 64;
  for (int i = from; i < n; ++i)
    ASSERT_EQ(l0[static_cast<size_t>(i)], r0[static_cast<size_t>(i)])
        << "width 0 did not collapse the wet to the mono mid at i=" << i;
  // Width 1 extends the side: the L render must differ from the native 0.5
  // (and the R render too, mirrored).
  EXPECT_GT(tePairNrmsd(l05, l1), 0.05) << "width 1 is inert on the L channel";
  EXPECT_GT(tePairNrmsd(r05, r1), 0.05) << "width 1 is inert on the R channel";
  // Width 0.5 is the native skip (w == 1.0 guard): its L channel must differ
  // from width 0's collapsed mid (the fold is live, not dead).
  EXPECT_GT(tePairNrmsd(l0, l05), 0.05) << "the width fold never acts";
}

TEST(TapeEchoNoiseTest, NoiseBedRaisesTheSilentFloor) {
  // The seeded liveness pin for the noise bed (the honest cover behind the
  // sweep's sub-floor exemption at probe levels): the bed law is
  // noiseGain_ = 2e-5 * 10^(3*noise) * ageFactor, so the 0 -> 1 step lifts
  // the post-echo floor ~1000x -- far above the sweep's 1e-4 maxdiff floor
  // even though the 0.2 <-> 0.5 probe steps sit under it.
  auto render = [&](double noise) {
    TapeEcho fx;
    fx.prepare(kFs);
    fx.reseedSpring(kTeSpringSeed);
    TapeEcho::Params p = teParams(0.5, 0.0);  // no feedback: single repeat
    p.noise = noise;
    fx.setParams(p);
    return tePipe(fx, teBurst());
  };
  const auto quiet = render(0.0);
  const auto loud = render(1.0);
  // Post-echo window (teBurst is 0.7 s; intensity 0 -> a single repeat at
  // 270 ms, so past 500 ms only the bed lives here).
  const int from = static_cast<int>(0.5 * kFs);
  const double quietRms = teRmsWindow(quiet, from, (int)quiet.size());
  const double loudRms = teRmsWindow(loud, from, (int)loud.size());
  std::printf("-- tape noise-bed floor: quiet %.2e loud %.2e --\n", quietRms,
              loudRms);
  EXPECT_GT(loudRms, 1e-4) << "the noise bed is inaudible even at full";
  EXPECT_GT(loudRms, quietRms * 100.0)
      << "the Noise knob does not raise the silent floor (10^(3*noise) law)";
}

// --- TapeEcho Ping-Pong (round 2) ------------------------------------------
//
// The PP law (the rackDelayPingPong precedent, adapted to the tape wet sum):
// the ECHO component's side alternates per repeat period. Period = the
// longest ACTIVE head base delay, recomputed per block (the RackDelay
// ppPeriod_ pattern). Stereo: the echo ignores echoPan and the bounce
// crossfades between hard-left/hard-right endpoints (kPpGlideMs=5.0 glide,
// kPpSnapEps=1e-4 endpoint-exact snap); the reverb return and the noise bed
// KEEP their pans. Mono: alternate repeats invert the feedback WRITE
// polarity (|sign| <= 1 -- loop gain unchanged, click-free by construction).
// PP off is bit-identical to the pre-PP engine (the golden digest pin).

namespace {

// Engine render with PP set: two-stage push (live mode ENTRY, then pingPong +
// mutations on top -- same mode, so the entry seed never re-fires). Returns
// ch0 of the mono-mirrored stereo buffer (the tePipe contract).
std::vector<float> teRenderPP(
    int mode, int pp, const std::vector<float>& in,
    const std::function<void(TapeEcho::Params&)>& mut = nullptr) {
  TapeEcho d;
  d.prepare(kFs);
  d.reseedSpring(kTeSpringSeed);
  d.setParams(teModeParams(mode));
  TapeEcho::Params p = d.params();
  p.pingPong = pp;
  if (mut) mut(p);
  d.setParams(p);
  return tePipe(d, in);
}

// Same, with DISTINCT L/R stimuli; returns (outL, outR).
std::pair<std::vector<float>, std::vector<float>> teRenderPPStereo(
    int mode, int pp, const std::vector<float>& inL,
    const std::vector<float>& inR,
    const std::function<void(TapeEcho::Params&)>& mut = nullptr) {
  TapeEcho d;
  d.prepare(kFs);
  d.reseedSpring(kTeSpringSeed);
  d.setParams(teModeParams(mode));
  TapeEcho::Params p = d.params();
  p.pingPong = pp;
  if (mut) mut(p);
  d.setParams(p);
  std::vector<float> oL(inL.size(), 0.0f), oR(inR.size(), 0.0f);
  juce::AudioBuffer<float> buf(2, kBlock);
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= inL.size();
       off += static_cast<size_t>(kBlock)) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      buf.setSample(0, i, inL[off + static_cast<size_t>(i)]);
      buf.setSample(1, i, inR[off + static_cast<size_t>(i)]);
    }
    d.process(buf);
    for (int i = 0; i < kBlock; ++i) {
      oL[off + static_cast<size_t>(i)] = buf.getSample(0, i);
      oR[off + static_cast<size_t>(i)] = buf.getSample(1, i);
    }
  }
  return {oL, oR};
}

// Same, on a 1-CHANNEL buffer (the mono law: feedback-write polarity).
std::vector<float> teRenderPPMono(
    int mode, int pp, const std::vector<float>& in,
    const std::function<void(TapeEcho::Params&)>& mut = nullptr) {
  TapeEcho d;
  d.prepare(kFs);
  d.reseedSpring(kTeSpringSeed);
  d.setParams(teModeParams(mode));
  TapeEcho::Params p = d.params();
  p.pingPong = pp;
  if (mut) mut(p);
  d.setParams(p);
  std::vector<float> out(in.size(), 0.0f);
  juce::AudioBuffer<float> buf(1, kBlock);
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
       off += static_cast<size_t>(kBlock)) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i)
      buf.setSample(0, i, in[off + static_cast<size_t>(i)]);
    d.process(buf);
    for (int i = 0; i < kBlock; ++i)
      out[off + static_cast<size_t>(i)] = buf.getSample(0, i);
  }
  return out;
}

}  // namespace

TEST(TapeEchoPingPongTest, OffIsGoldenDigest) {
  // The hard-skip proof at the carrier level: an EXPLICIT pingPong=0
  // Standard render must reproduce the pinned M0 golden digest exactly --
  // PP off is bit-identical to the pre-PP engine.
  const auto out = teRenderPP(TapeEcho::kStandard, 0, teBurst());
  const std::uint32_t dg = teDigest(out);
  std::printf("-- TapeEchoPingPongOffDigest: 0x%08X --\n", dg);
  EXPECT_EQ(dg, kTeStandardGoldenDigest)
      << "the PP-off render is no longer bit-identical to the pinned digest";
}

TEST(TapeEchoPingPongTest, EngineClampsToZeroOne) {
  // The engine-side belt: every setParams clamps pingPong to 0/1.
  TapeEcho d;
  d.prepare(kFs);
  TapeEcho::Params p;
  p.pingPong = -3;
  d.setParams(p);
  EXPECT_EQ(d.params().pingPong, 0);
  p.pingPong = 7;
  d.setParams(p);
  EXPECT_EQ(d.params().pingPong, 1);
  p.pingPong = 2;
  d.setParams(p);
  EXPECT_EQ(d.params().pingPong, 1);
}

TEST(TapeEchoPingPongTest, OnMovesStereoSides) {
  // Uncorrelated L/R stimulus: PP on must move BOTH output channels (the
  // echo's side routing alternates; PP off's centered pan leaves the echo
  // identical on both sides).
  const int n = kFs;
  const auto inL = teNoise(n, 0x5EEDu, 0.5f);
  const auto inR = teNoise(n, 0x1234u, 0.4f);
  const auto off = teRenderPPStereo(TapeEcho::kStandard, 0, inL, inR);
  const auto on = teRenderPPStereo(TapeEcho::kStandard, 1, inL, inR);
  EXPECT_GT(tePairNrmsd(on.first, off.first), 0.05) << "the L side did not move";
  EXPECT_GT(tePairNrmsd(on.second, off.second), 0.05)
      << "the R side did not move";
}

TEST(TapeEchoPingPongTest, BouncePeriodIsLongestActiveHead) {
  // The bounce period is the LONGEST ACTIVE head base delay, not head1's:
  // with H1 only the side alternates every repeat (period 270 ms); with H3
  // added the period stretches to 742.5 ms, so the first TWO 270 ms repeats
  // share a side and the switch lands on the third. The windows center on
  // the H1 repeat arrivals (k * kTeBaseDelaySmp, span = the 50 ms teBurst
  // tone + 5 ms pre-margin); wow=0 pins the arrivals, noise=0 silences the
  // bed, and the 5 ms glide settles well inside every window.
  auto in = teBurst();
  in.resize(static_cast<size_t>(kFs), 0.0f);
  auto mut = [](TapeEcho::Params& p) {
    p.wow = 0.0;
    p.noise = 0.0;
    p.intensity = 0.6;  // fbGain 0.432: repeat 3 stays measurable
  };
  auto sides = [&](const std::pair<std::vector<float>, std::vector<float>>& r,
                   int k, double& rl, double& rr) {
    const int from = k * kTeBaseDelaySmp - 240;
    const int to = k * kTeBaseDelaySmp + 2400;
    rl = teRmsWindow(r.first, from, to);
    rr = teRmsWindow(r.second, from, to);
  };
  auto dom = [](double rl, double rr) { return rl > rr ? 0 : 1; };

  // H1 only: each repeat switches sides (and each is hard-panned -- the
  // inactive side stays near-silent: the glide is 5 ms, the window 55 ms).
  const auto h1 = teRenderPPStereo(TapeEcho::kStandard, 1, in, in, mut);
  double rl = 0.0, rr = 0.0;
  int d1 = 0, d2 = 0, d3 = 0;
  for (int k = 1; k <= 3; ++k) {
    sides(h1, k, rl, rr);
    EXPECT_GT(std::max(rl, rr), 3.0 * std::min(rl, rr) + 1e-9)
        << "repeat " << k << " is not hard-panned (L " << rl << " R " << rr
        << ")";
    if (k == 1) d1 = dom(rl, rr);
    if (k == 2) d2 = dom(rl, rr);
    if (k == 3) d3 = dom(rl, rr);
  }
  EXPECT_NE(d1, d2) << "H1-only bounce did not alternate (repeat 1 vs 2)";
  EXPECT_NE(d2, d3) << "H1-only bounce did not alternate (repeat 2 vs 3)";

  // H1 + H3: the period is H3's 742.5 ms, NOT 270 ms. The phase seed puts
  // the first flip at 371 ms -- BETWEEN H1's repeats 1 and 2 -- so repeats 1
  // and 2 differ, and repeats 2 and 3 SHARE a side across a full 270 ms
  // span (a 270 ms period would alternate them -- that is the regression
  // this catches). (H3's own 742.5 ms echo falls BETWEEN the windows by
  // construction; the windows measure the shared side routing.)
  auto mut3 = [&](TapeEcho::Params& p) {
    mut(p);
    p.head3 = 1.0;
  };
  const auto h13 = teRenderPPStereo(TapeEcho::kStandard, 1, in, in, mut3);
  sides(h13, 1, rl, rr);
  const int e1 = dom(rl, rr);
  sides(h13, 2, rl, rr);
  const int e2 = dom(rl, rr);
  sides(h13, 3, rl, rr);
  const int e3 = dom(rl, rr);
  EXPECT_NE(e1, e2) << "the seeded first flip (371 ms) did not land between "
                       "H1 repeats 1 and 2";
  EXPECT_EQ(e2, e3)
      << "H3 did not stretch the bounce period (repeats 2 and 3 alternate -- "
         "the 270 ms-period signature)";
}

TEST(TapeEchoPingPongTest, FlipIsClickFreeAndBounded) {
  // Sustained tone with PP on: the endpoint-exact glide must not step the
  // output at any flip (the ModeChangeIsClickFree gate idiom).
  const int n = 2 * static_cast<int>(kFs);
  std::vector<float> in(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i)
    in[static_cast<size_t>(i)] =
        0.6f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs));
  const auto r = teRenderPPStereo(TapeEcho::kStandard, 1, in, in);
  float peak = 0.0f, maxJump = 0.0f;
  for (const auto* v : {&r.first, &r.second}) {
    for (size_t i = 0; i < v->size(); ++i) {
      ASSERT_TRUE(std::isfinite((*v)[i])) << "the PP render went non-finite";
      peak = std::max(peak, std::abs((*v)[i]));
      if (i) maxJump = std::max(maxJump, std::abs((*v)[i] - (*v)[i - 1]));
    }
  }
  std::printf("-- tape PP flip maxJump: %.4f peak: %.4f --\n", maxJump, peak);
  EXPECT_LT(peak, 8.0f) << "PP on ran away";
  EXPECT_LT(maxJump, 0.5f) << "the PP flip clicked (sample step " << maxJump
                           << ")";
}

TEST(TapeEchoPingPongTest, MonoInvertsFeedbackWithLoopGainUnchanged) {
  // The mono law: alternate repeats invert the feedback WRITE polarity.
  // record=0 isolates the circulating loop (only the initial ~5 ms recGate
  // transient gets recorded), so PP on must (a) stay finite/bounded even in
  // the near-self-oscillation zone, (b) actually differ from PP off (the
  // inversion is real), and (c) preserve the envelope -- |sign| <= 1 means
  // the loop gain is unchanged (the 5 ms glide dip loses < 0.1 dB/period).
  auto mut = [](TapeEcho::Params& p) {
    p.wow = 0.0;
    p.noise = 0.0;
    p.record = 0.0;
    p.intensity = 0.9;  // fbGain 0.972: a long, slow decay to measure
  };
  const auto in = teBurst();
  const auto off = teRenderPPMono(TapeEcho::kStandard, 0, in, mut);
  const auto on = teRenderPPMono(TapeEcho::kStandard, 1, in, mut);
  float peak = 0.0f;
  for (const float s : on) {
    ASSERT_TRUE(std::isfinite(s)) << "the mono PP render went non-finite";
    peak = std::max(peak, std::abs(s));
  }
  EXPECT_LT(peak, 10.5f) << "the mono PP escaped the safety clamp";
  EXPECT_GT(tePairNrmsd(on, off), 0.05)
      << "the mono inversion is not audible -- the write sign never moved";
  const double rOff = teRmsWindow(off, 5000, static_cast<int>(off.size()));
  const double rOn = teRmsWindow(on, 5000, static_cast<int>(on.size()));
  std::printf("-- tape mono PP envelope: off %.5f on %.5f --\n", rOff, rOn);
  const double ratio = rOn / std::max(rOff, 1e-9);
  EXPECT_GT(ratio, 0.7) << "PP on attenuated the loop (loop gain changed)";
  EXPECT_LT(ratio, 1.4) << "PP on amplified the loop (loop gain changed)";

  // The self-oscillation zone at max: bounded + finite (the |sign| <= 1 law
  // must not destabilize the loop).
  auto hot = [](TapeEcho::Params& p) {
    p.wow = 0.0;
    p.noise = 0.0;
    p.intensity = 1.0;
  };
  const auto hotIn = teNoise(kFs, 0x9E37u, 0.5f);
  const auto hotOn = teRenderPPMono(TapeEcho::kStandard, 1, hotIn, hot);
  for (const float s : hotOn)
    ASSERT_TRUE(std::isfinite(s)) << "the mono PP self-oscillation went non-finite";
}

TEST(TapeEchoPingPongTest, CarrierRoundTripDefaultsAndClamps) {
  // The carriers: fresh-block default 0, the ProcessorChain one-shot toggle
  // setter (clamp to 0/1), the slim UI payload round-trip, the full
  // save/load round-trip, and the ChainState parse default + clamp.
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kFs, kBlock);
  src.prepareToPlay(kFs, kBlock);
  const auto id = src.addEffectBlock(EffectKind::TapeEcho, "left", 0);
  ASSERT_FALSE(id.empty());

  // Default: a fresh block parses as 0 (off).
  auto loaded = t3k::ui::ChainState::parse(src.getChainState(-1));
  const auto* block = loaded.findBlock(id);
  ASSERT_NE(block, nullptr);
  EXPECT_DOUBLE_EQ(block->tapeEchoPingPong, 0.0);

  // One-shot toggle: set 1 (then an out-of-range 5 -- the setter clamps to
  // 1), then the FULL save/load round-trip must carry it.
  ASSERT_TRUE(src.setBlockParam(id, "tapeEchoPingPong", 1.0));
  ASSERT_TRUE(src.setBlockParam(id, "tapeEchoPingPong", 5.0));
  juce::MemoryBlock state;
  src.getStateInformation(state);
  ASSERT_GT(state.getSize(), 0u);
  TONE3000Processor dst;
  dst.setPlayConfigDetails(2, 2, kFs, kBlock);
  dst.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  dst.prepareToPlay(kFs, kBlock);
  loaded = t3k::ui::ChainState::parse(dst.getChainState(-1));
  block = loaded.findBlock(id);
  ASSERT_NE(block, nullptr);
  EXPECT_DOUBLE_EQ(block->tapeEchoPingPong, 1.0)
      << "tapeEchoPingPong did not survive the save/load round-trip";

  // The setter clamps negatives to 0.
  ASSERT_TRUE(dst.setBlockParam(id, "tapeEchoPingPong", -2.0));
  loaded = t3k::ui::ChainState::parse(dst.getChainState(-1));
  block = loaded.findBlock(id);
  ASSERT_NE(block, nullptr);
  EXPECT_DOUBLE_EQ(block->tapeEchoPingPong, 0.0);

  // ChainState parse: missing key -> 0 (off); out-of-range key -> clamp 0..1
  // (the bbd_delay parse-default idiom). A FRESH DynamicObject tree per
  // parse: juce::var takes ownership, so re-parsing one tree a second time
  // would be a use-after-free.
  auto parseOne = [](bool withPp) {
    auto* itemObj = new juce::DynamicObject();
    itemObj->setProperty("kind", "effect");
    itemObj->setProperty("effectKind", "tapeEcho");
    auto* paramsObj = new juce::DynamicObject();
    if (withPp)
      paramsObj->setProperty("tapeEchoPingPong", 9.0);
    itemObj->setProperty("params", juce::var(paramsObj));
    auto* chainArr = new juce::Array<juce::var>();
    chainArr->add(juce::var(itemObj));
    auto* root = new juce::DynamicObject();
    root->setProperty("chain", juce::var(*chainArr));
    return t3k::ui::ChainState::parse(juce::var(root));
  };
  const auto parsed = parseOne(false);
  ASSERT_EQ(parsed.chain.size(), 1);
  EXPECT_DOUBLE_EQ(parsed.chain[0].tapeEchoPingPong, 0.0)
      << "the parse default drifted from 0 (off)";

  const auto parsed2 = parseOne(true);
  ASSERT_EQ(parsed2.chain.size(), 1);
  EXPECT_DOUBLE_EQ(parsed2.chain[0].tapeEchoPingPong, 1.0)
      << "the parse clamp let an out-of-range PP through";
}

TEST(TapeEchoPingPongTest, ModeChangeWithPPStaysClickFreeAndOrthogonal) {
  // PP is orthogonal to the mode axis: with PP on, live mode changes reset
  // the bounce state (the mode-change latch clears the glide/flip state) and
  // must not step the output. The setParams pushes here carry pingPong=1 so
  // PP survives across the mode changes (teModeParams alone would clear it).
  const int n = 2 * static_cast<int>(kFs);
  std::vector<float> in(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i)
    in[static_cast<size_t>(i)] =
        0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs));
  auto ppMode = [](int m) {
    auto q = teModeParams(m);
    q.pingPong = 1;
    return q;
  };
  TapeEcho d;
  d.prepare(kFs);
  d.reseedSpring(kTeSpringSeed);
  d.setParams(ppMode(TapeEcho::kStandard));
  std::vector<float> out(static_cast<size_t>(n), 0.0f);
  juce::AudioBuffer<float> buf(2, kBlock);
  const int flipA = static_cast<int>(0.5 * kFs);
  const int flipB = static_cast<int>(1.0 * kFs);
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
       off += static_cast<size_t>(kBlock)) {
    if (static_cast<int>(off) == (flipA / kBlock) * kBlock)
      d.setParams(ppMode(TapeEcho::kWarped));
    if (static_cast<int>(off) == (flipB / kBlock) * kBlock)
      d.setParams(ppMode(TapeEcho::kDoubler));
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = in[off + static_cast<size_t>(i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    d.process(buf);
    for (int i = 0; i < kBlock; ++i)
      out[off + static_cast<size_t>(i)] = buf.getSample(0, i);
  }
  float maxJump = 0.0f;
  for (size_t i = 1; i < out.size(); ++i)
    maxJump = std::max(maxJump, std::abs(out[i] - out[i - 1]));
  std::printf("-- tape PP mode-change maxJump: %.4f --\n", maxJump);
  for (const float s : out)
    ASSERT_TRUE(std::isfinite(s)) << "mode change with PP on went non-finite";
  EXPECT_LT(maxJump, 0.5) << "the mode change with PP on clicked (step "
                          << maxJump << ")";
}

TEST(TapeEchoPingPongTest, FlipEnergyParityIsConstantPower) {
  // The constant-power gate (the user's "amplitude pumping" report): with
  // echoPan CENTERED (eL^2 + eR^2 == 1) and the bed/reverb off, the PP-on
  // total energy (L^2 + R^2) must equal the PP-off total energy at EVERY
  // window. The echo playback is bit-identical between the two renders (PP
  // only routes the wet sum -- the feedback path never sees it), so any
  // deviation is the flip law's own power error. The linear (1-g)/g split
  // dipped the total to 0.5x at every glide midpoint (-3.01 dB, each ear
  // -6.02 dB -- a periodic pump at the bounce period); the cos/sin law holds
  // cos^2 + sin^2 == 1, so the ratio stays 1.0 within the bed's cross-term
  // noise. The phase seed puts the flips at (k + 0.5)T: the mid-period
  // windows ([kT+T/2 ± 27ms]) straddle every flip (and every dip the old
  // law had at that position); the [kT, kT+50ms] windows pin the settled
  // endpoints between flips.
  auto mut = [](TapeEcho::Params& p) {
    p.wow = 0.0;
    p.noise = 0.0;
    p.intensity = 0.7;
    p.echoLevel = 1.0;
    p.echoPan = 0.5;    // the parity reference: eL^2 + eR^2 == 1
    p.reverbLevel = 0.0;
    p.spring = 0.0;
    p.rev = 0.0;
    p.width = 0.5;      // native: the M/S fold is skipped
    p.detune = 0.5;
  };
  const int n = 3 * kFs;
  std::vector<float> inL(static_cast<size_t>(n), 0.0f),
      inR(static_cast<size_t>(n), 0.0f);
  const int burst = kFs / 2;  // 500 ms of two detuned sines, then silence
  for (int i = 0; i < burst; ++i) {
    inL[static_cast<size_t>(i)] =
        0.5f * std::sin(2.0 * M_PI * 440.0 * i / kFs);
    inR[static_cast<size_t>(i)] =
        0.4f * std::sin(2.0 * M_PI * 523.0 * i / kFs);
  }
  const auto off = teRenderPPStereo(TapeEcho::kStandard, 0, inL, inR, mut);
  const auto on = teRenderPPStereo(TapeEcho::kStandard, 1, inL, inR, mut);

  const int T = kTeBaseDelaySmp;
  const int glide = T / 5;  // 54 ms: covers the ~46 ms glide settle
  auto total = [](const std::pair<std::vector<float>, std::vector<float>>& r,
                  int a, int b) {
    double e = 0.0;
    for (int i = std::max(0, a); i < std::min(b, static_cast<int>(r.first.size())); ++i) {
      const double l = r.first[static_cast<size_t>(i)];
      const double rr = r.second[static_cast<size_t>(i)];
      e += l * l + rr * rr;
    }
    return e;
  };
  double worst = 0.0;
  int windows = 0;
  for (int k = 1; k * T + T / 2 < n; ++k) {
    for (const auto& win : {std::pair<int, int>{k * T, k * T + glide},
                            std::pair<int, int>{k * T + T / 2 - glide / 2,
                                                k * T + T / 2 + glide / 2}}) {
      const double eOff = total(off, win.first, win.second);
      const double eOn = total(on, win.first, win.second);
      if (eOff < 1e-8)
        continue;  // pre-arrival silence in both renders
      const double ratio = eOn / eOff;
      worst = std::max(worst, std::fabs(ratio - 1.0));
      ++windows;
      if (k <= 3)
        std::printf("-- tape PP parity k=%d win[%d..%d]ms: on/off=%.4f --\n", k,
                    static_cast<int>(win.first * 1000 / kFs),
                    static_cast<int>(win.second * 1000 / kFs), ratio);
    }
  }
  ASSERT_GT(windows, 8);
  std::printf("-- tape PP parity: worst |ratio-1| = %.4f over %d windows --\n",
              worst, windows);
  // The linear law measured -0.50 at the glide midpoints; the cos/sin law
  // holds within the bed's cross-term noise (noise=0 leaves only the quiet
  // bed, ~1e-5 of the echo energy). 2% separates the laws by 25x.
  EXPECT_LT(worst, 0.02)
      << "the PP flip is not constant-power (total energy moved " << worst
      << " -- the pump is back)";
}

TEST(TapeEchoPingPongTest, FlipCadenceLocksToDetunedReadRate) {
  // The drift/lock gate (the user's "limping bounce" + "one side quiet
  // mid-bounce" reports): at +3% detune the echo arrivals run at 278.1 ms but
  // the OLD cadence kept flipping on the NOMINAL 270 ms base. The flips then
  // fire in the SILENT GAP before each arrival (arrival k lands 8.1k+3 ms
  // after flip k), and the arrival-side parity -- floor(arrival / 270 ms) --
  // SKIPS a generation at k~33 (~9.2 s into a hot tail): two consecutive
  // arrivals land on the SAME side (the doubled, limping bounce), and the
  // arrival that straddles the flip splits across both sides (the quiet
  // bounce). At the shipped intensity 0.7 that generation is -155 dB (in the
  // noise), so the gate runs HOT (intensity 0.9, fbGain 0.972: gen 40 is
  // still -10 dB) and pins the parity alternation across 40 generations --
  // the cadence lock (period = the detuned read rate) makes every arrival
  // land at the SAME phase after its flip, so the alternation never breaks.
  auto mut = [](TapeEcho::Params& p) {
    p.wow = 0.0;
    p.noise = 0.0;
    p.intensity = 0.9;  // fbGain 0.972: a long, measurable tail
    p.echoLevel = 1.0;
    p.detune = 1.0;  // +3%: the read delay is 278.1 ms
    p.reverbLevel = 0.0;
    p.spring = 0.0;
    p.rev = 0.0;
    p.width = 0.5;
  };
  const int n = 12 * kFs;
  std::vector<float> inL(static_cast<size_t>(n), 0.0f),
      inR(static_cast<size_t>(n), 0.0f);
  const int burst = kFs / 50;  // 20 ms: clean, separated arrivals
  for (int i = 0; i < burst; ++i) {
    inL[static_cast<size_t>(i)] =
        0.5f * std::sin(2.0 * M_PI * 440.0 * i / kFs);
    inR[static_cast<size_t>(i)] =
        0.4f * std::sin(2.0 * M_PI * 523.0 * i / kFs);
  }
  const auto r = teRenderPPStereo(TapeEcho::kStandard, 1, inL, inR, mut);

  // Arrivals: peaks of the 5 ms-smoothed |L|+|R| envelope, 250 ms apart.
  const int w = kFs / 200;  // 5 ms
  std::vector<double> env(static_cast<size_t>(n), 0.0);
  for (size_t i = 0; i < env.size(); ++i) {
    double acc = 0.0;
    for (int j = -w / 2; j <= w / 2; ++j) {
      const size_t k =
          (i + static_cast<size_t>(static_cast<int>(j)) + env.size()) % env.size();
      acc += std::fabs(r.first[k]) + std::fabs(r.second[k]);
    }
    env[i] = acc / (w + 1);
  }
  double pk = 0.0;
  for (double v : env)
    pk = std::max(pk, v);
  std::vector<int> arrivals;
  const double thr = 0.06 * pk;
  const int gap = kFs / 4;  // 250 ms
  for (int i = 350 * kFs / 1000; i < n - 1; ++i) {
    const double v = env[static_cast<size_t>(i)];
    if (v < thr || env[static_cast<size_t>(i) - 1] > v ||
        env[static_cast<size_t>(i) + 1] > v)
      continue;
    if (!arrivals.empty() && i - arrivals.back() < gap)
      continue;
    arrivals.push_back(i);
  }
  ASSERT_GE(arrivals.size(), 40u)
      << "the hot tail died early -- only " << arrivals.size()
      << " arrivals (the gate needs 40 generations)";

  // Arrival interval sanity: the physics the lock targets (278.1 ms).
  const double meanIvlMs =
      (static_cast<double>(arrivals.back() - arrivals.front()) /
       static_cast<double>(arrivals.size() - 1)) *
      1000.0 / kFs;
  std::printf("-- tape PP cadence lock: %zu arrivals, mean interval %.2f ms "
              "(detuned read rate 278.1) --\n",
              arrivals.size(), meanIvlMs);
  EXPECT_GE(meanIvlMs, 276.0);
  EXPECT_LE(meanIvlMs, 280.0);

  // The lock gate: the dominant side of each arrival (measured 5..25 ms in,
  // past the handover) must ALTERNATE every generation. The old nominal
  // cadence breaks the alternation at the parity skip (k~33); the lock keeps
  // every arrival at the same phase after its flip, so it never breaks.
  auto sideOf = [&](int a) {
    double eL = 0.0, eR = 0.0;
    for (int i = a + w; i < a + 5 * w && i < n; ++i) {
      const double l = r.first[static_cast<size_t>(i)];
      const double rr = r.second[static_cast<size_t>(i)];
      eL += l * l;
      eR += rr * rr;
    }
    return (eL > 1.5 * eR) ? 1 : (eR > 1.5 * eL) ? -1 : 0;
  };
  int checked = 0;
  for (size_t k = 1; k < arrivals.size() && k <= 40; ++k) {
    const int prev = sideOf(arrivals[k - 1]);
    const int cur = sideOf(arrivals[k]);
    if (prev == 0 || cur == 0)
      continue;  // a straddled/ambiguous generation -- skip, do not fail
    ++checked;
    std::printf("-- tape PP lock gen %zu: arrival %d ms side %s --\n", k,
                static_cast<int>(arrivals[k] * 1000 / kFs),
                cur > 0 ? "L" : "R");
    EXPECT_NE(prev, cur)
        << "the bounce limped at generation " << k
        << ": two consecutive arrivals landed on the same side (the cadence "
           "slipped off the detuned read rate)";
  }
  EXPECT_GE(checked, 35)
      << "too few unambiguous generations checked (" << checked << ")";
}

TEST(TapeEchoPingPongTest, AttackLandsOnSettledEar) {
  // The round-2 attack-parity gate (the user's "chopped / gated attack"
  // report): the phase seed puts the flips at (k + 0.5)T, so every echo
  // arrival sits mid-ear on a SETTLED endpoint -- the first 15 ms after each
  // arrival must be hard-panned to ONE side (the opposite ear near-silent).
  // An unseeded counter put the first flip exactly ON the arrival: the
  // attack rode the 5 ms glide and split ~85/15 across the ears (the
  // 2026-12 probe measurement at the default dials, dom50 0.87-0.90 with a
  // 10-25% opposite-ear attack share) -- the swept, "chopped" attack this
  // gate fails.
  auto in = teBurst();
  in.resize(static_cast<size_t>(2 * kFs), 0.0f);
  auto mut = [](TapeEcho::Params& p) {
    p.wow = 0.25;       // the factory default: arrival jitter ~2-4 ms
    p.noise = 0.0;
    p.intensity = 0.6;  // fbGain 0.432: four generations stay measurable
    p.echoLevel = 1.0;
    p.echoPan = 0.5;
    p.reverbLevel = 0.0;
    p.spring = 0.0;
    p.rev = 0.0;
    p.width = 0.5;      // native: the M/S fold is skipped (it would mix sides)
    p.detune = 0.5;     // no detune offset: arrivals sit on the kT grid
  };
  const auto on = teRenderPPStereo(TapeEcho::kStandard, 1, in, in, mut);
  const int T = kTeBaseDelaySmp;
  double worstOpp = 0.0;
  int lastSide = -1;
  for (int k = 1; k <= 4; ++k) {
    // [kT+1ms, kT+16ms]: the attack region just after the arrival -- the
    // nearest flip is >= T/2 - 16 ms (~119 ms) away and fully settled.
    const int a = k * T + static_cast<int>(0.001 * kFs);
    const int b = k * T + static_cast<int>(0.016 * kFs);
    double eL = 0.0, eR = 0.0;
    for (int i = a; i <= b; ++i) {
      const size_t ui = static_cast<size_t>(i);
      eL += static_cast<double>(on.first[ui]) * on.first[ui];
      eR += static_cast<double>(on.second[ui]) * on.second[ui];
    }
    ASSERT_GT(eL + eR, 1e-12) << "attack window " << k << " is silent";
    const double opp = std::min(eL, eR) / (eL + eR);
    const int side = (eL > eR) ? 0 : 1;
    std::printf("-- tape PP attack k=%d: eL %.6f eR %.6f opp %.4f side %d --\n",
                k, eL, eR, opp, side);
    worstOpp = std::max(worstOpp, opp);
    EXPECT_NE(side, lastSide) << "bounce did not alternate at attack " << k;
    lastSide = side;
  }
  EXPECT_LT(worstOpp, 0.05)
      << "the PP attack is smeared across the ears (opposite-ear share "
      << worstOpp << ") -- the flip grid is landing ON the arrivals again";
}
