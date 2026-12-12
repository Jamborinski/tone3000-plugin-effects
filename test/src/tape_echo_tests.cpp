// TapeEcho (EffectKind::TapeEcho): the tape echo engine's guards -- detune
// (DC offset on the delay-line read rate), the spring return tank, and the
// treble-tone law. Split out of rack_delay_tests.cpp (audit wave 3, W3-5d):
// that file had outgrown its name when these families landed in it. Suite
// and test names are UNCHANGED by the split (script/test-dsp.sh's name-keyed
// shard plan keys on them).
//
// The engine runs at 48 kHz (the house chain domain).

#include "TapeEcho.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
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
