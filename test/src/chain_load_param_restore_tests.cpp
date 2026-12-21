// Chain-load param-restore funnel guards (the applyBlockSettings restore
// path in TONE3000Processor::applyBlockSettings, plugin/src/ProcessorState.cpp).
//
// A loaded chain must arm every engine with its SAVED params on boot, with
// ZERO setBlockParam calls after setStateInformation -- the same startup
// contract the Rack Delay boot-param test pins. Two engines had gaps in the
// restore funnel:
//
//   TREMOLO: the funnel pushed no tremolo.setParams() at all, so a loaded
//   chain ran the LFO at the engine's own defaults (rateHz 5.0 / depth 0.5)
//   until the user moved a knob.
//   DELAY: the funnel pushed only the first 3 of the 13 Delay::Params fields
//   ({timeMs, feedback, damping}), so the loaded spread/mode/sig values were
//   lost and -- the safety-critical one -- the scaffold DC blocker stayed
//   disarmed (dcBlock = false), letting DC accumulate in the feedback loop.
//
// Both are now restored through the full param structs, matching the
// live-path conversions. These tests measure the LOADED values in the output
// (not a knob touch) and would fail against the pre-fix funnel.
//
// The engine runs at 48 kHz (the house chain domain).

#include "ChainBlock.h"
#include "Processor.h"
#include "model/ChainState.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

namespace {

constexpr int kBlock = 512;

// Push `in` through the real processor the way the host audio thread does:
// 512-sample blocks through processBlock (this processor has no internal
// audio thread -- processBlock runs the chain synchronously). Returns L.
std::vector<float> pipe(TONE3000Processor& proc, const std::vector<float>& in) {
  std::vector<float> out(in.size(), 0.0f);
  juce::AudioBuffer<float> buf(2, kBlock);
  juce::MidiBuffer midi;
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size(); off += static_cast<size_t>(kBlock)) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = in[off + static_cast<size_t>(i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    proc.processBlock(buf, midi);
    for (int i = 0; i < kBlock; ++i)
      out[off + static_cast<size_t>(i)] = buf.getSample(0, i);
  }
  return out;
}

auto disableGate = [](TONE3000Processor& proc) {
  if (auto* v = proc.getParameters().getRawParameterValue("gateEnabled"))
    *v = 0.0f;
};

// Push a mono `in` through the real processor and return BOTH output channels
// (the delay-spread test compares the L and R echo timing).
std::pair<std::vector<float>, std::vector<float>>
pipeStereo(TONE3000Processor& proc, const std::vector<float>& in) {
  std::vector<float> outL(in.size(), 0.0f), outR(in.size(), 0.0f);
  juce::AudioBuffer<float> buf(2, kBlock);
  juce::MidiBuffer midi;
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size(); off += static_cast<size_t>(kBlock)) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i)
      buf.setSample(0, i, in[off + static_cast<size_t>(i)]),
      buf.setSample(1, i, in[off + static_cast<size_t>(i)]);
    proc.processBlock(buf, midi);
    for (int i = 0; i < kBlock; ++i) {
      outL[off + static_cast<size_t>(i)] = buf.getSample(0, i);
      outR[off + static_cast<size_t>(i)] = buf.getSample(1, i);
    }
  }
  return {outL, outR};
}

// Peak of |out| in 4 ms bins over [start, end) -- a coarse amplitude envelope
// of a steady tone whose gain the tremolo wobbles.
std::vector<float> peakEnv(const std::vector<float>& out, int start, int end, int bin) {
  std::vector<float> env;
  for (int s = start; s + bin <= end; s += bin) {
    float pk = 0.0f;
    for (int i = s; i < s + bin; ++i)
      pk = std::max(pk, std::abs(out[static_cast<size_t>(i)]));
    env.push_back(pk);
  }
  return env;
}

}  // namespace

// --- TREMOLO: loaded rate/depth must reach the DSP on boot ---------------
//
// A saved chain with a NON-DEFAULT tremolo (rate 2.0 Hz, depth 0.8 -- the
// engine defaults are 5.0 Hz / 0.5) is restored with zero knob touches. The
// output's amplitude envelope is measured: its min/max ratio reads the depth
// and its LFO cycle count reads the rate. Both must reflect the LOADED
// values, not the DSP defaults the pre-fix funnel left in place.
//
//   depth 0.8 -> amp in [0.2, 1.0] -> env min/max ~ 0.20
//   depth 0.5 -> amp in [0.5, 1.0] -> env min/max ~ 0.50   (the pre-fix bug)
//   rate  2 Hz over a ~0.9 s window -> ~3 zero-crossings
//   rate  5 Hz over the same window -> ~9 zero-crossings   (the pre-fix bug)
TEST(ChainLoadParamRestoreTest, TremoloLoadedParamsRestoreOnBoot) {
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kFs, kBlock);
  src.prepareToPlay(kFs, kBlock);
  const auto id = src.addEffectBlock(EffectKind::Tremolo, "left", 0);
  ASSERT_FALSE(id.empty());
  // Non-default, measurably off the engine defaults; full wet (Mix 100%) so
  // the dry path can't mask the modulation depth.
  ASSERT_TRUE(src.setBlockParam(id, "tremoloRateHz", 2.0));
  ASSERT_TRUE(src.setBlockParam(id, "tremoloDepth", 0.8));
  ASSERT_TRUE(src.setBlockParam(id, "mix", 1.0));
  juce::MemoryBlock state;
  src.getStateInformation(state);
  ASSERT_GT(state.getSize(), 0u);

  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  proc.prepareToPlay(kFs, kBlock);  // NO setBlockParam from here on
  disableGate(proc);

  // A steady 440 Hz tone at 0.5 for ~1 s (a multiple of the 512 block). The
  // envelope is the tremolo's amp(t) = 1 - depth*(0.5 + 0.5*wave), tone flat.
  const int frames = 93 * kBlock;  // 47616 = 0.992 s
  const auto in = makeSine(frames, 440.0, 0.5f);
  const auto out = pipe(proc, in);
  ASSERT_EQ(out.size(), in.size());

  // Skip the first 100 ms: the depth one-pole (~10 ms) is fully ramped and
  // the LFO phase is settled, so the envelope is steady after that.
  const int bin = static_cast<int>(0.004 * kFs);          // 4 ms bins (192 smp)
  const int start = static_cast<int>(0.100 * kFs);        // 4800
  const auto env = peakEnv(out, start, static_cast<int>(out.size()), bin);
  ASSERT_GE(env.size(), 100u) << "not enough envelope to analyse";

  float eMax = 0.0f, eMin = 1.0f;
  double mean = 0.0;
  for (float e : env) {
    eMax = std::max(eMax, e);
    eMin = std::min(eMin, e);
    mean += e;
  }
  mean /= static_cast<double>(env.size());
  const float ratio = eMin / (eMax > 0.0f ? eMax : 1.0f);

  // LFO cycle count from the zero-crossings of (bin - mean): ~2 per cycle.
  int zc = 0;
  for (size_t i = 1; i < env.size(); ++i) {
    const float a = env[i - 1] - static_cast<float>(mean);
    const float b = env[i] - static_cast<float>(mean);
    if ((a < 0.0f && b >= 0.0f) || (a >= 0.0f && b < 0.0f)) ++zc;
  }
  const double windowSec = static_cast<double>(env.size()) * bin / kFs;
  const double estRate = 0.5 * zc / windowSec;  // (zc/2 cycles) / window

  std::cout << "  [tremolo-restore] envMin/Max=" << ratio
            << " zc=" << zc << " estRate=" << estRate << " Hz"
            << "  (loaded 2.0 Hz / depth 0.8; pre-fix 5.0 Hz / 0.5)" << std::endl;

  // Output is alive and the modulation is present.
  EXPECT_GT(eMax, 0.3f) << "loaded tremolo output too quiet";
  // DEPTH: ratio ~0.20 for the loaded 0.8; the pre-fix default 0.5 gives ~0.50.
  EXPECT_LT(ratio, 0.35f)
      << "envelope min/max reads depth ~0.5 (the DSP default) not the loaded 0.8";
  // RATE: estRate ~2.0 for the loaded 2 Hz; the pre-fix default 5 Hz reads ~5.
  EXPECT_GT(estRate, 1.0) << "LFO not oscillating at a 2 Hz-ish rate";
  EXPECT_LT(estRate, 3.5)
      << "LFO rate reads ~5 Hz (the DSP default) not the loaded 2 Hz";
}

// --- AMP TREMOLO: loaded rate/depth/style must reach the DSP on boot -------
//
// Same contract as the Tremolo guard above: a saved chain with a NON-DEFAULT
// AmpTremolo (style 0 Blackface, rate 1.5 Hz, depth 0.9 -- the engine defaults
// are 4.0 Hz / 0.5) is restored with zero knob touches. Blackface is
// cut-only (gain = 1 - depth*pow(env, 1.8), env in [0,1]), so the envelope
// min/max ratio reads the depth directly and the cycle count reads the rate:
//
//   depth 0.9 -> amp in [0.1, 1.0] -> env min/max ~ 0.1-0.25
//   depth 0.5 -> amp in [0.5, 1.0] -> env min/max ~ 0.5    (the default)
//   rate 1.5 Hz over a ~0.84 s window -> ~1.3 cycles
//   rate 4.0 Hz over the same window -> ~3.4 cycles        (the default)
TEST(ChainLoadParamRestoreTest, AmpTremoloLoadedParamsRestoreOnBoot) {
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kFs, kBlock);
  src.prepareToPlay(kFs, kBlock);
  const auto id = src.addEffectBlock(EffectKind::AmpTremolo, "left", 0);
  ASSERT_FALSE(id.empty());
  // Non-default rate/depth/GAIN; full wet (Mix 100%) so the dry path can't
  // mask the modulation. Style 0 is the default but is set explicitly so the
  // test pins the style field's restore path too. The +12 dB gain (within
  // the widened -24..+24 In/Out window) pins the gain field's restore path,
  // which the audio analysis below cannot see (gain is level, not depth/rate).
  ASSERT_TRUE(src.setBlockParam(id, "ampTremoloStyle", 0));
  ASSERT_TRUE(src.setBlockParam(id, "ampTremoloRateHz", 1.5));
  ASSERT_TRUE(src.setBlockParam(id, "ampTremoloDepth", 0.9));
  ASSERT_TRUE(src.setBlockParam(id, "ampTremoloGainDb", 12.0));
  ASSERT_TRUE(src.setBlockParam(id, "mix", 1.0));
  juce::MemoryBlock state;
  src.getStateInformation(state);
  ASSERT_GT(state.getSize(), 0u);

  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  proc.prepareToPlay(kFs, kBlock);  // NO setBlockParam from here on
  disableGate(proc);

  // GAIN restore pin: the saved ampTremoloGainDb survives the restore funnel
  // (ProcessorState.cpp's jlimit into kMinGainDb..kMaxGainDb) and reaches the
  // resync row the tile reads back.
  {
    const auto st = t3k::ui::ChainState::parse(proc.getChainState(-1));
    const t3k::ui::ChainItem* b = nullptr;
    for (const auto& it : st.chain)
      if (it.isEffect && it.effectKind == "ampTremolo")
        b = &it;
    ASSERT_NE(b, nullptr) << "the restored chain lost the amp tremolo block";
    EXPECT_DOUBLE_EQ(b->ampTremoloGainDb, 12.0)
        << "the loaded +12 dB makeup gain did not survive the state round-trip";
  }

  // A steady 440 Hz tone at 0.5 for ~1 s (a multiple of the 512 block).
  const int frames = 93 * kBlock;  // 47616 = 0.992 s
  const auto in = makeSine(frames, 440.0, 0.5f);
  const auto out = pipe(proc, in);
  ASSERT_EQ(out.size(), in.size());

  // Skip the first 150 ms: the depth one-pole (~10 ms) and the blackface
  // envelope smoother (12/50 ms) are fully settled by then.
  const int bin = static_cast<int>(0.004 * kFs);   // 4 ms bins
  const int start = static_cast<int>(0.150 * kFs); // 7200
  const auto env = peakEnv(out, start, static_cast<int>(out.size()), bin);
  ASSERT_GE(env.size(), 100u) << "not enough envelope to analyse";

  float eMax = 0.0f, eMin = 1.0f;
  double mean = 0.0;
  for (float e : env) {
    eMax = std::max(eMax, e);
    eMin = std::min(eMin, e);
    mean += e;
  }
  mean /= static_cast<double>(env.size());
  const float ratio = eMin / (eMax > 0.0f ? eMax : 1.0f);

  // LFO cycle count from the zero-crossings of (bin - mean): ~2 per cycle.
  int zc = 0;
  for (size_t i = 1; i < env.size(); ++i) {
    const float a = env[i - 1] - static_cast<float>(mean);
    const float b = env[i] - static_cast<float>(mean);
    if ((a < 0.0f && b >= 0.0f) || (a >= 0.0f && b < 0.0f)) ++zc;
  }
  const double windowSec = static_cast<double>(env.size()) * bin / kFs;
  const double estRate = 0.5 * zc / windowSec;  // (zc/2 cycles) / window

  std::cout << "  [amp-tremolo-restore] envMin/Max=" << ratio << " zc=" << zc
            << " estRate=" << estRate << " Hz"
            << "  (loaded 1.5 Hz / depth 0.9; defaults 4.0 Hz / 0.5)" << std::endl;

  // Output is alive and the modulation is present.
  EXPECT_GT(eMax, 0.3f) << "loaded amp tremolo output too quiet";
  // DEPTH: ratio ~0.1-0.25 for the loaded 0.9; the default 0.5 gives ~0.5.
  EXPECT_LT(ratio, 0.35f)
      << "envelope min/max reads depth ~0.5 (the default) not the loaded 0.9";
  // RATE: estRate ~1.5 for the loaded 1.5 Hz; the default 4 Hz reads ~4.
  EXPECT_GT(estRate, 0.8) << "LFO not oscillating at a 1.5 Hz-ish rate";
  EXPECT_LT(estRate, 2.8)
      << "LFO rate reads ~4 Hz (the default) not the loaded 1.5 Hz";
}

// --- AMP TREMOLO STYLE: the restored style must reach the DSP on boot ------
//
// The style FIELD is the non-default here (1 = Tweed; the engine default is
// 0 = Blackface). prepare() runs AFTER the restore funnel pushes params
// (ProcessorState.cpp) and prepareToPlay prepares again -- so a prepare()
// that wiped style_ would boot the saved chain as Blackface. The
// discriminator is the Tweed shaper's even-order signature: the bias-
// modulated tanh(drive*x + bias) generates a 2nd harmonic at 880 Hz, while
// Blackface is a pure time-varying GAIN (no harmonics). Measured separation
// at these params (standalone replication of the engine paths): Tweed
// 880/440 = -31.6 dB vs Blackface -135.7 dB -- the -60 dB threshold below
// has ~28 dB of margin on the good side and ~75 dB on the wipe side, so
// this test FAILS against the style-wipe behavior by a landslide.
TEST(ChainLoadParamRestoreTest, AmpTremoloStyleRestoresOnBoot) {
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kFs, kBlock);
  src.prepareToPlay(kFs, kBlock);
  const auto id = src.addEffectBlock(EffectKind::AmpTremolo, "left", 0);
  ASSERT_FALSE(id.empty());
  // Style 1 (Tweed) + depth 0.9 for a strong nonlinear signature; rate stays
  // at the 4.0 Hz default so the style field is the pinned variable. Full wet
  // (Mix 100%) so the dry path can't mask the shaper.
  ASSERT_TRUE(src.setBlockParam(id, "ampTremoloStyle", 1));
  ASSERT_TRUE(src.setBlockParam(id, "ampTremoloDepth", 0.9));
  ASSERT_TRUE(src.setBlockParam(id, "mix", 1.0));
  juce::MemoryBlock state;
  src.getStateInformation(state);
  ASSERT_GT(state.getSize(), 0u);

  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  proc.prepareToPlay(kFs, kBlock);  // NO setBlockParam from here on
  disableGate(proc);

  // A steady 440 Hz tone at 0.5 for ~1 s (a multiple of the 512 block).
  const int frames = 93 * kBlock;  // 47616 = 0.992 s
  const auto in = makeSine(frames, 440.0, 0.5f);
  const auto out = pipe(proc, in);
  ASSERT_EQ(out.size(), in.size());

  // Settled window (skip 150 ms: the depth one-pole ~10 ms is fully ramped).
  const int start = static_cast<int>(0.150 * kFs);
  const std::vector<float> win(out.begin() + start, out.end());
  const double p440 = goertzelPower(win, 440.0);
  const double p880 = goertzelPower(win, 880.0);
  ASSERT_GT(p440, 1e-6) << "booted amp tremolo output too quiet to analyse";
  const double harmDb = 10.0 * std::log10(std::max(p880, 1e-30) / p440);
  std::cout << "  [amp-tremolo-style] 880/440 = " << harmDb
            << " dB  (Tweed ~ -32 dB; Blackface ~ -136 dB)" << std::endl;
  // STYLE: the booted engine must render Tweed's 2nd harmonic. A wiped style
  // (Blackface, pure gain) reads ~ -136 dB and fails this by ~75 dB.
  EXPECT_GT(harmDb, -60.0)
      << "booted engine renders no 2nd harmonic: the restored style was wiped "
         "to Blackface instead of the saved Tweed";
}

// --- DELAY: the loaded 13-field param struct must reach the DSP on boot ----
//
// The pre-fix funnel pushed only the first 3 of the 13 Delay::Params fields
// ({timeMs, feedback, damping}), so the loaded spread/mode/sig values were
// dropped and -- the safety-critical one -- the scaffold DC blocker stayed
// disarmed (dcBlock = false). The fix restores all 13 fields through
// block.delayParams(). Two complementary observables pin it:
//
//   (1) FULL PROCESSOR (the true regression guard): a saved chain with a
//   non-default spread (0.5) is restored with zero knob touches and fed a
//   stereo burst. spread=0.5 on a 300 ms time splits the taps (L at
//   base-75 ms, R at base+75 ms), so the L and R echoes land ~150 ms apart.
//   Pre-fix the 3-field path left spread = 0, so L and R echoed in phase.
//   The chain's own PostDC removes any DC offset from the output, which is
//   why the spread timing -- not a DC level -- is the robust funnel signal.
//
//   (2) ENGINE STRUCT: the exact call the fixed funnel makes,
//   block.delay.setParams(block.delayParams()), is reproduced on a bare
//   ChainBlock carrying the loaded fields, and the struct the DSP receives
//   is asserted to arm the DC blocker (dcBlock = true) and carry the loaded
//   mode/spread/time -- the fields the 3-field init left at their defaults
//   (dcBlock = false, mode = 0, spread = 0).
TEST(ChainLoadParamRestoreTest, DelayLoadedParamsRestoreOnBoot) {
  // (1) Full processor: the loaded SPREAD reaches the DSP on boot.
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kFs, kBlock);
  src.prepareToPlay(kFs, kBlock);
  const auto id = src.addEffectBlock(EffectKind::Delay, "left", 0);
  ASSERT_FALSE(id.empty());
  // Non-default mode + sig values + full wet. The old funnel dropped
  // mode/sig/dcBlock; the fix restores all 13 fields.
  ASSERT_TRUE(src.setBlockParam(id, "delayTimeMs", 300.0));
  ASSERT_TRUE(src.setBlockParam(id, "delayFeedback", 0.35));
  ASSERT_TRUE(src.setBlockParam(id, "delayMode", 2));      // BBD (non-default)
  ASSERT_TRUE(src.setBlockParam(id, "delaySpread", 0.5));  // non-default sig
  ASSERT_TRUE(src.setBlockParam(id, "mix", 1.0));
  juce::MemoryBlock state;
  src.getStateInformation(state);
  ASSERT_GT(state.getSize(), 0u);

  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  proc.prepareToPlay(kFs, kBlock);  // NO setBlockParam from here on
  disableGate(proc);

  // A 50 ms mono burst, then silence (500 ms total). Pure wet (mix=1):
  // the L echo lands at 300-75 = 225 ms, the R echo at 300+75 = 375 ms with
  // the loaded spread 0.5; pre-fix (spread 0) both land at 300 ms.
  std::vector<float> in(48000 / 2, 0.0f);  // 500 ms
  const int burst = 48000 / 20;             // 50 ms
  for (int i = 0; i < burst; ++i)
    in[static_cast<size_t>(i)] =
        0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs));
  const auto [outL, outR] = pipeStereo(proc, in);
  ASSERT_EQ(outL.size(), in.size());
  ASSERT_EQ(outR.size(), in.size());

  auto peakTime = [](const std::vector<float>& v, int from, int to) {
    int best = -1;
    float bv = 0.0f;
    for (int i = from; i <= to && i < static_cast<int>(v.size()); ++i) {
      const float a = std::abs(v[static_cast<size_t>(i)]);
      if (a > bv) {
        bv = a;
        best = i;
      }
    }
    return best;
  };
  const int from = static_cast<int>(0.100 * kFs);
  const int to = static_cast<int>(0.600 * kFs);
  const int tL = peakTime(outL, from, to);
  const int tR = peakTime(outR, from, to);
  const int deltaMs = (tR - tL) * 1000 / kFs;
  std::cout << "  [delay-restore] Lpeak=" << tL * 1000.0 / kFs << " ms"
            << " Rpeak=" << tR * 1000.0 / kFs << " ms delta=" << deltaMs
            << " ms  (loaded spread 0.5 -> ~150; pre-fix 0 -> ~0)" << std::endl;
  ASSERT_GT(tL, 0) << "no L echo in the window";
  ASSERT_GT(tR, 0) << "no R echo in the window";
  EXPECT_GT(deltaMs, 100)
      << "L and R echoes land together -- the loaded spread never reached the DSP";

  // (2) Engine struct: the exact call the fixed funnel makes arms dcBlock and
  // carries the loaded mode/spread/time.
  ChainBlock blk("delay-restore", ChainBlockType::EFFECT);
  blk.delayTimeMs = 300.0;
  blk.delayFeedback = 0.35;
  blk.delayMode = 2;
  blk.delaySpread = 0.5;
  blk.delay.prepare(kFs);
  blk.delay.setParams(blk.delayParams());  // exactly what applyBlockSettings does
  const auto& dp = blk.delay.params();
  std::cout << "  [delay-dsp] dcBlock=" << dp.dcBlock << " mode=" << dp.mode
            << " spread=" << dp.spread << " timeMs=" << dp.timeMs << std::endl;
  EXPECT_TRUE(dp.dcBlock) << "the DSP param struct does not arm the DC blocker";
  EXPECT_EQ(dp.mode, 2) << "loaded BBD mode did not reach the DSP struct";
  EXPECT_DOUBLE_EQ(dp.spread, 0.5) << "loaded spread did not reach the DSP struct";
  EXPECT_DOUBLE_EQ(dp.timeMs, 300.0) << "loaded time did not reach the DSP struct";
}

// The spring mode is a discrete enum field on the ChainBlock face, restored
// with a clamp (ProcessorState.cpp's springReverbMode branch). A Lush block
// loaded at a non-default mode must survive the full state round-trip and
// report it on the UI resync path with ZERO setBlockParam calls after boot.
TEST(ChainLoadParamRestoreTest, SpringReverbLoadedModeRestoreOnBoot) {
  // (1) Full processor: the saved Lush-mode spring block comes back on boot.
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kFs, kBlock);
  src.prepareToPlay(kFs, kBlock);
  const auto id = src.addEffectBlock(EffectKind::SpringReverb, "left", 0);
  ASSERT_FALSE(id.empty());
  // Non-default mode (Lush = 3) + non-default knobs + full wet.
  ASSERT_TRUE(src.setBlockParam(id, "springReverbMode", 3.0));
  ASSERT_TRUE(src.setBlockParam(id, "springSize", 0.6));
  ASSERT_TRUE(src.setBlockParam(id, "springResonance", 0.75));
  ASSERT_TRUE(src.setBlockParam(id, "mix", 1.0));
  juce::MemoryBlock state;
  src.getStateInformation(state);
  ASSERT_GT(state.getSize(), 0u);

  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  proc.prepareToPlay(kFs, kBlock);  // NO setBlockParam from here on
  disableGate(proc);

  // The restored chain reports the loaded mode + knobs on the resync path.
  const auto st = t3k::ui::ChainState::parse(proc.getChainState(-1));
  const t3k::ui::ChainItem* b = nullptr;
  for (const auto& it : st.chain)
    if (it.isEffect && it.effectKind == "springReverb")
      b = &it;
  ASSERT_NE(b, nullptr) << "the restored chain lost the spring block";
  EXPECT_EQ(b->springReverbMode, 3)
      << "the loaded Lush mode did not survive the state round-trip";
  EXPECT_DOUBLE_EQ(b->springSize, 0.6)
      << "the loaded spring size did not survive the state round-trip";
  EXPECT_DOUBLE_EQ(b->springResonance, 0.75)
      << "the loaded spring resonance did not survive the state round-trip";

  // (2) Engine struct: the exact call the restore funnel makes carries the
  // loaded mode into the DSP param struct, and the engine-internal tapeClamps
  // + tape-delay-window requests stay OFF on the public path (only TapeEcho
  // sets them).
  ChainBlock blk("spring-restore", ChainBlockType::EFFECT);
  blk.springReverbMode = 3;
  blk.springSize = 0.6;
  blk.springResonance = 0.75;
  blk.springReverb.prepare(kFs);
  blk.springReverb.setParams(blk.springReverbParams());  // exactly what applyBlockSettings does
  const auto& sp = blk.springReverb.params();
  EXPECT_EQ(sp.mode, SpringReverb::kLush)
      << "the loaded Lush mode did not reach the DSP struct";
  EXPECT_DOUBLE_EQ(sp.size, 0.6) << "loaded spring size did not reach the DSP struct";
  EXPECT_DOUBLE_EQ(sp.resonance, 0.75)
      << "loaded spring resonance did not reach the DSP struct";
  EXPECT_FALSE(sp.tapeClamps)
      << "tapeClamps is engine-internal: the public block must never set it";
  EXPECT_DOUBLE_EQ(sp.tapeDelayWindowMinSmp, 0.0)
      << "the tape-delay window is engine-internal: the public block must "
         "never set it (default 0/0 = the shared 964db018 tape recipe)";
  EXPECT_DOUBLE_EQ(sp.tapeDelayWindowMaxSmp, 0.0)
      << "the tape-delay window is engine-internal: the public block must "
         "never set it (default 0/0 = the shared 964db018 tape recipe)";
}

// ---------------------------------------------------------------------------
// Audit W2-6: the default-mirror alignment pin.
//
// House law: one parameter's default must agree across every mirror -- the
// engine constants (Delay::kRate*DefaultHz), the ChainBlock fresh-block row,
// the ProcessorState load fallback, and the ChainState parse fallback -- so
// a fresh block and a missing-key load land on the same value. The audit
// found drift (the stale 5.0 rate trio, compRatio 3 vs 4, compThresholdDb
// -32 vs -18, cabBlend 0 vs 0.5, juneChorusWidth 1 vs 0.5, the bbdChorus
// retunes, studioDelayStyle 0 vs 1, studioReverbSpace 2 vs 1, the stale
// studioCompressor struct trio); all are aligned now. This table-driven pin
// holds the line: for every audited param, the ChainBlock row default, the
// ProcessorState load fallback (a key-stripped save) and the ChainState
// parse fallback (params nulled) must all equal the fresh-block value.
// ---------------------------------------------------------------------------

namespace {

// Parse the saved state blob (magic 'T3KB' + format flag + raw/gzip
// ValueTree payload -- the layout ProcessorState.cpp writes; the same
// surgery the rack_delay legacy-load tests established).
juce::ValueTree parseStateBlob(const juce::MemoryBlock& state) {
  const auto* p = static_cast<const uint8_t*>(state.getData());
  const size_t total = state.getSize();
  juce::MemoryBlock raw;
  if (p[4] == 0) {
    raw = juce::MemoryBlock(p + 5, total - 5);
  } else {
    int64_t rawSize = 0;
    for (int i = 0; i < 8; ++i)
      rawSize |= static_cast<int64_t>(p[5 + i]) << (8 * i);
    juce::MemoryInputStream in(p + 13, total - 13, false);
    juce::GZIPDecompressorInputStream gz(
        &in, false, juce::GZIPDecompressorInputStream::zlibFormat, rawSize);
    juce::MemoryOutputStream decompressed(rawSize > 0 ? rawSize : 256);
    decompressed.writeFromInputStream(gz, -1);
    raw = decompressed.getMemoryBlock();
  }
  return juce::ValueTree::readFromData(
      static_cast<const char*>(raw.getData()), raw.getSize());
}

// Strip `keys` from every block node under ChainSnapshot (both lanes) and
// re-emit as a raw (flag 0) blob the loader accepts. A block whose keys are
// stripped loads entirely through its ProcessorState fallbacks.
juce::MemoryBlock stripBlockKeys(const juce::ValueTree& state,
                                 std::initializer_list<const char*> keys) {
  juce::ValueTree tree = state.createCopy();
  const auto snapshot = tree.getChildWithName("ChainSnapshot");
  for (const auto* laneName : {"ChainBlocks", "RightChainBlocks"}) {
    auto lane = snapshot.getChildWithName(laneName);
    for (int i = 0; i < lane.getNumChildren(); ++i) {
      auto block = lane.getChild(i);
      for (const char* key : keys)
        block.removeProperty(juce::Identifier(key), nullptr);
    }
  }
  juce::MemoryOutputStream treeOut;
  tree.writeToStream(treeOut);
  juce::MemoryBlock blob;
  juce::MemoryOutputStream out(blob, false);
  const char magic[4] = {'T', '3', 'K', 'B'};
  out.write(magic, 4);
  out.writeByte(0);  // flag 0 = raw tree bytes
  out.write(treeOut.getData(), treeOut.getDataSize());
  return blob;
}

// One audited parameter: the block kind that carries it, the effectKind
// string + row/params key, the fresh-block value every mirror must agree
// on, and how to read it back off a parsed ChainItem.
struct DefaultPin {
  EffectKind kind;
  const char* kindName;
  const char* key;
  double expected;
  std::function<double(const t3k::ui::ChainItem&)> read;
};

const DefaultPin kDefaultPins[] = {
    {EffectKind::Delay, "delay", "delayMmRateHz", Delay::kRateMmDefaultHz,
     [](const t3k::ui::ChainItem& it) { return it.delayMmRateHz; }},
    {EffectKind::Delay, "delay", "delayMagRateHz", Delay::kRateWobbleDefaultHz,
     [](const t3k::ui::ChainItem& it) { return it.delayMagRateHz; }},
    {EffectKind::Delay, "delay", "delayRateHz", Delay::kRateModDefaultHz,
     [](const t3k::ui::ChainItem& it) { return it.delayRateHz; }},
    {EffectKind::StudioDelay, "studioDelay", "studioDelayStyle", 1.0,
     [](const t3k::ui::ChainItem& it) {
       return static_cast<double>(it.studioDelayStyle);
     }},
    {EffectKind::Compressor, "compressor", "compRatio", 4.0,
     [](const t3k::ui::ChainItem& it) { return it.compRatio; }},
    {EffectKind::Compressor, "compressor", "compThresholdDb", -18.0,
     [](const t3k::ui::ChainItem& it) { return it.compThresholdDb; }},
    {EffectKind::JuneChorus, "juneChorus", "juneChorusWidth", 0.5,
     [](const t3k::ui::ChainItem& it) { return it.juneChorusWidth; }},
    {EffectKind::BbdChorus, "bbdChorus", "bbdChorusDelay", 0.12,
     [](const t3k::ui::ChainItem& it) { return it.bbdChorusDelay; }},
    {EffectKind::BbdChorus, "bbdChorus", "bbdChorusAA", 0.4,
     [](const t3k::ui::ChainItem& it) { return it.bbdChorusAA; }},
    {EffectKind::BbdChorus, "bbdChorus", "bbdChorusLpfFreq", 0.4,
     [](const t3k::ui::ChainItem& it) { return it.bbdChorusLpfFreq; }},
    {EffectKind::BbdChorus, "bbdChorus", "bbdChorusClean", 1.0,
     [](const t3k::ui::ChainItem& it) { return it.bbdChorusClean; }},
    // C-1 Chorus (C-1 wave): the contract defaults the fresh block must
    // carry through every mirror (the engine NSDMI is the same anchor --
    // c1_chorus_tests.cpp FactoryDefaultRowMatchesFreshInsert pins it).
    {EffectKind::C1Chorus, "c1Chorus", "c1ChorusLevel", 0.5,
     [](const t3k::ui::ChainItem& it) { return it.c1ChorusLevel; }},
    {EffectKind::C1Chorus, "c1Chorus", "c1ChorusMode", 0.0,
     [](const t3k::ui::ChainItem& it) {
       return static_cast<double>(it.c1ChorusMode);
     }},
    {EffectKind::C1Chorus, "c1Chorus", "c1ChorusIntensity", 0.5,
     [](const t3k::ui::ChainItem& it) { return it.c1ChorusIntensity; }},
    {EffectKind::C1Chorus, "c1Chorus", "c1ChorusVibDepth", 0.5,
     [](const t3k::ui::ChainItem& it) { return it.c1ChorusVibDepth; }},
    {EffectKind::C1Chorus, "c1Chorus", "c1ChorusVibRate", 0.5,
     [](const t3k::ui::ChainItem& it) { return it.c1ChorusVibRate; }},
    {EffectKind::C1Chorus, "c1Chorus", "c1ChorusStereoSpread", 1.0,
     [](const t3k::ui::ChainItem& it) { return it.c1ChorusStereoSpread; }},
    {EffectKind::Cabinet, "cabinet", "cabBlend", 0.5,
     [](const t3k::ui::ChainItem& it) { return it.cabBlend; }},
    {EffectKind::StudioReverb, "studioreverb", "studioReverbSpace", 1.0,
     [](const t3k::ui::ChainItem& it) { return it.studioReverbSpace; }},
    {EffectKind::StudioCompressor, "studioCompressor", "studioCompressorRatio",
     1.0, [](const t3k::ui::ChainItem& it) { return it.studioCompressorRatio; }},
    {EffectKind::StudioCompressor, "studioCompressor", "studioCompressorAttack",
     1.0, [](const t3k::ui::ChainItem& it) { return it.studioCompressorAttack; }},
    {EffectKind::StudioCompressor, "studioCompressor", "studioCompressorRelease",
     1.0, [](const t3k::ui::ChainItem& it) { return it.studioCompressorRelease; }},
    // Amp Tremolo: the fully-wet mix default -- addEffectBlock's fully-wet
    // kinds list in ProcessorChain.cpp. Mix is the block-level rail: the
    // three mirrors are the ChainBlock row (row.mix synced from
    // mixNormalized), the ProcessorState load fallback (getProperty("mix",
    // 1.0f)) and the ChainState parse fallback (BlockParams::mix = 1).
    {EffectKind::AmpTremolo, "ampTremolo", "mix", 1.0,
     [](const t3k::ui::ChainItem& it) { return it.params.mix; }},
    // FET Compressor three-axis contract: the circuit mode, the DETECT knob
    // and the factory-preset label default to 0 (Classic / Linked / Studio)
    // across every mirror (the ChainBlock row, the ProcessorState load
    // fallback, the ChainState parse fallback;
    // fet_compressor_effect_tests.cpp PresetReseedContract pins preset 0 ==
    // the Params defaults).
    {EffectKind::FetCompressor, "fetCompressor", "fetMode", 0.0,
     [](const t3k::ui::ChainItem& it) {
       return static_cast<double>(it.fetMode);
     }},
    {EffectKind::FetCompressor, "fetCompressor", "fetDetect", 0.0,
     [](const t3k::ui::ChainItem& it) {
       return it.fetDetect;
     }},
    {EffectKind::FetCompressor, "fetCompressor", "fetPreset", 0.0,
     [](const t3k::ui::ChainItem& it) {
       return static_cast<double>(it.fetPreset);
     }},
    // Stress-8: the fresh-insert defaults across every mirror (the
    // C1Chorus/FetCompressor pattern -- the ChainBlock row, the
    // ProcessorState load fallback and the ChainState parse fallback).
    // Stress-8 sits in addEffectBlock's fully-wet mixNormalized list
    // (ProcessorChain.cpp), so the mix pin guards that list the way the
    // AmpTremolo row above does. The input-side pins are the 2026-12 input
    // redesign's contract: the trim centres on 0 dB and the Gain drive
    // inserts at +14 dB (loudness at defaults is deliberately NOT unity).
    {EffectKind::Stress8, "stress8", "stress8InputTrim", 0.5,
     [](const t3k::ui::ChainItem& it) { return it.stress8InputTrim; }},
    {EffectKind::Stress8, "stress8", "stress8InputGain", stress8::kS8GainDefaultFace,
     [](const t3k::ui::ChainItem& it) { return it.stress8InputGain; }},
    {EffectKind::Stress8, "stress8", "stress8Threshold", 0.55,
     [](const t3k::ui::ChainItem& it) { return it.stress8Threshold; }},
    {EffectKind::Stress8, "stress8", "stress8Attack", 0.5,
     [](const t3k::ui::ChainItem& it) { return it.stress8Attack; }},
    {EffectKind::Stress8, "stress8", "stress8Release", 0.5,
     [](const t3k::ui::ChainItem& it) { return it.stress8Release; }},
    {EffectKind::Stress8, "stress8", "stress8OutputGain", 0.5,
     [](const t3k::ui::ChainItem& it) { return it.stress8OutputGain; }},
    // Legacy save-compat field: the engine ALWAYS links; the face defaults
    // to 1.0 (linked) and no control writes it any more.
    {EffectKind::Stress8, "stress8", "stress8StereoLink", 1.0,
     [](const t3k::ui::ChainItem& it) { return it.stress8StereoLink; }},
    {EffectKind::Stress8, "stress8", "stress8Hpf", 0.0,
     [](const t3k::ui::ChainItem& it) { return it.stress8Hpf; }},
    {EffectKind::Stress8, "stress8", "stress8Ratio", 0.0,
     [](const t3k::ui::ChainItem& it) {
       return static_cast<double>(it.stress8Ratio);
     }},
    {EffectKind::Stress8, "stress8", "stress8DetectorMode", 0.0,
     [](const t3k::ui::ChainItem& it) {
       return static_cast<double>(it.stress8DetectorMode);
     }},
    {EffectKind::Stress8, "stress8", "stress8AudioMode", 0.0,
     [](const t3k::ui::ChainItem& it) {
       return static_cast<double>(it.stress8AudioMode);
     }},
    {EffectKind::Stress8, "stress8", "stress8DynamicsMode", 0.0,
     [](const t3k::ui::ChainItem& it) {
       return static_cast<double>(it.stress8DynamicsMode);
     }},
    {EffectKind::Stress8, "stress8", "stress8EqLowGain", 0.5,
     [](const t3k::ui::ChainItem& it) { return it.stress8EqLowGain; }},
    {EffectKind::Stress8, "stress8", "stress8EqLowFreq", 0.465,
     [](const t3k::ui::ChainItem& it) { return it.stress8EqLowFreq; }},
    {EffectKind::Stress8, "stress8", "stress8EqMidGain", 0.5,
     [](const t3k::ui::ChainItem& it) { return it.stress8EqMidGain; }},
    {EffectKind::Stress8, "stress8", "stress8EqMidFreq", 0.5,
     [](const t3k::ui::ChainItem& it) { return it.stress8EqMidFreq; }},
    {EffectKind::Stress8, "stress8", "stress8EqMidQ", 0.143,
     [](const t3k::ui::ChainItem& it) { return it.stress8EqMidQ; }},
    {EffectKind::Stress8, "stress8", "stress8EqHighGain", 0.5,
     [](const t3k::ui::ChainItem& it) { return it.stress8EqHighGain; }},
    {EffectKind::Stress8, "stress8", "stress8EqHighFreq", 0.667,
     [](const t3k::ui::ChainItem& it) { return it.stress8EqHighFreq; }},
    {EffectKind::Stress8, "stress8", "mix", 1.0,
     [](const t3k::ui::ChainItem& it) { return it.params.mix; }},
    // AmpSpring: the fresh-insert defaults across every mirror (the
    // Stress-8 pattern -- the ChainBlock row, the ProcessorState load
    // fallback and the ChainState parse fallback). AmpSpring is a REVERB:
    // the 2026-12 mix law keeps every delay/reverb kind out of the
    // fully-wet list, so the mix pin guards the 50% fresh-insert law.
    // The 17-carrier pack's defaults are the quiet/unity operating point
    // (In centred at 0 dB -- the house bipolar law, filters off, no
    // pre-delay, mid tension/decay, widest width, no ducking, mid bell
    // centred, no presence, volume centred) on
    // the Surf tank (the factory default model, kASModelDefault), with the
    // user modulator OFF (rate 0 / depth 0 -- the fresh-insert sound is the
    // pre-modulator sound, ModOffIsByteIdentical pins it).
    {EffectKind::AmpSpring, "ampspring", "ampSpringDrive", 0.5,
     [](const t3k::ui::ChainItem& it) { return it.ampSpringDrive; }},
    {EffectKind::AmpSpring, "ampspring", "ampSpringHpf", 0.0,
     [](const t3k::ui::ChainItem& it) { return it.ampSpringHpf; }},
    {EffectKind::AmpSpring, "ampspring", "ampSpringLpf", 1.0,
     [](const t3k::ui::ChainItem& it) { return it.ampSpringLpf; }},
    {EffectKind::AmpSpring, "ampspring", "ampSpringPreampType", 2.0,
     [](const t3k::ui::ChainItem& it) {
       return static_cast<double>(it.ampSpringPreampType);
     }},
    {EffectKind::AmpSpring, "ampspring", "ampSpringPredelay", 0.0,
     [](const t3k::ui::ChainItem& it) { return it.ampSpringPredelay; }},
    {EffectKind::AmpSpring, "ampspring", "ampSpringTension", 0.5,
     [](const t3k::ui::ChainItem& it) { return it.ampSpringTension; }},
    {EffectKind::AmpSpring, "ampspring", "ampSpringDecay", 0.5,
     [](const t3k::ui::ChainItem& it) { return it.ampSpringDecay; }},
    {EffectKind::AmpSpring, "ampspring", "ampSpringExcitation", 0.35,
     [](const t3k::ui::ChainItem& it) { return it.ampSpringExcitation; }},
    {EffectKind::AmpSpring, "ampspring", "ampSpringWidth", 1.0,
     [](const t3k::ui::ChainItem& it) { return it.ampSpringWidth; }},
    {EffectKind::AmpSpring, "ampspring", "ampSpringDucking", 0.0,
     [](const t3k::ui::ChainItem& it) { return it.ampSpringDucking; }},
    {EffectKind::AmpSpring, "ampspring", "ampSpringMid", 0.5,
     [](const t3k::ui::ChainItem& it) { return it.ampSpringMid; }},
    {EffectKind::AmpSpring, "ampspring", "ampSpringPresence", 0.0,
     [](const t3k::ui::ChainItem& it) { return it.ampSpringPresence; }},
    {EffectKind::AmpSpring, "ampspring", "ampSpringVolume", 0.5,
     [](const t3k::ui::ChainItem& it) { return it.ampSpringVolume; }},
    {EffectKind::AmpSpring, "ampspring", "ampSpringModel", 7.0,
     [](const t3k::ui::ChainItem& it) {
       return static_cast<double>(it.ampSpringModel);
     }},
    {EffectKind::AmpSpring, "ampspring", "ampSpringMixMode", 1.0,
     [](const t3k::ui::ChainItem& it) {
       return static_cast<double>(it.ampSpringMixMode);
     }},
    {EffectKind::AmpSpring, "ampspring", "ampSpringModRate", 0.0,
     [](const t3k::ui::ChainItem& it) { return it.ampSpringModRate; }},
    {EffectKind::AmpSpring, "ampspring", "ampSpringModDepth", 0.0,
     [](const t3k::ui::ChainItem& it) { return it.ampSpringModDepth; }},
    // EP Tape: the fresh-insert defaults across every mirror (the AmpSpring
    // pattern -- the ChainBlock row, the ProcessorState load fallback and the
    // ChainState parse fallback). EP Tape is a DELAY-family kind, so the 2026-12
    // mix law keeps it out of the fully-wet list and the block-level Mix 50%
    // law rides EveryDelayAndReverbKindSeedsFreshMixAtFiftyPercent's KindPin
    // list, NOT this pack -- these 15 rows pin the ENGINE carriers at the
    // quiet/unity operating point (270 ms delay, no feedback, -3 dB record,
    // full echo volume, tone centred, 6.2 IPS, silent bed, no ducking, clean
    // tape, trims centred, half engine wet, Echo mode, Early preamp). The faces
    // are the eptape:: constants: the NSDMI defaults and the pins are the SAME
    // double, and the delay (260/1490) + varispeed faces are not clean decimals
    // a literal could pin exactly.
    {EffectKind::EpTape, "eptape", "epTapeDelay", eptape::kEpDelayDefaultFace,
     [](const t3k::ui::ChainItem& it) { return it.epTapeDelay; }},
    {EffectKind::EpTape, "eptape", "epTapeSustain", eptape::kEpSustainDefaultFace,
     [](const t3k::ui::ChainItem& it) { return it.epTapeSustain; }},
    {EffectKind::EpTape, "eptape", "epTapeRecord", eptape::kEpRecordDefaultFace,
     [](const t3k::ui::ChainItem& it) { return it.epTapeRecord; }},
    {EffectKind::EpTape, "eptape", "epTapeVolume", eptape::kEpVolumeDefaultFace,
     [](const t3k::ui::ChainItem& it) { return it.epTapeVolume; }},
    {EffectKind::EpTape, "eptape", "epTapeBass", eptape::kEpBassDefaultFace,
     [](const t3k::ui::ChainItem& it) { return it.epTapeBass; }},
    {EffectKind::EpTape, "eptape", "epTapeTreble", eptape::kEpTrebleDefaultFace,
     [](const t3k::ui::ChainItem& it) { return it.epTapeTreble; }},
    {EffectKind::EpTape, "eptape", "epTapeVarispeed", eptape::kEpVarispeedDefaultFace,
     [](const t3k::ui::ChainItem& it) { return it.epTapeVarispeed; }},
    {EffectKind::EpTape, "eptape", "epTapeNoise", eptape::kEpNoiseDefaultFace,
     [](const t3k::ui::ChainItem& it) { return it.epTapeNoise; }},
    {EffectKind::EpTape, "eptape", "epTapeDucking", eptape::kEpDuckingDefaultFace,
     [](const t3k::ui::ChainItem& it) { return it.epTapeDucking; }},
    {EffectKind::EpTape, "eptape", "epTapeAge", eptape::kEpAgeDefaultFace,
     [](const t3k::ui::ChainItem& it) { return it.epTapeAge; }},
    {EffectKind::EpTape, "eptape", "epTapeInGain", eptape::kEpInDefaultFace,
     [](const t3k::ui::ChainItem& it) { return it.epTapeInGain; }},
    {EffectKind::EpTape, "eptape", "epTapeOutGain", eptape::kEpOutDefaultFace,
     [](const t3k::ui::ChainItem& it) { return it.epTapeOutGain; }},
    {EffectKind::EpTape, "eptape", "epTapeMix", eptape::kEpMixDefaultFace,
     [](const t3k::ui::ChainItem& it) { return it.epTapeMix; }},
    {EffectKind::EpTape, "eptape", "epTapeMid", eptape::kEpMidDefaultFace,
     [](const t3k::ui::ChainItem& it) { return it.epTapeMid; }},
    {EffectKind::EpTape, "eptape", "epTapeWow", eptape::kEpWowDefaultFace,
     [](const t3k::ui::ChainItem& it) { return it.epTapeWow; }},
    {EffectKind::EpTape, "eptape", "epTapeFlutter", eptape::kEpFlutterDefaultFace,
     [](const t3k::ui::ChainItem& it) { return it.epTapeFlutter; }},
    {EffectKind::EpTape, "eptape", "epTapeMode",
     static_cast<double>(eptape::kEpModeDefault),
     [](const t3k::ui::ChainItem& it) {
       return static_cast<double>(it.epTapeMode);
     }},
    {EffectKind::EpTape, "eptape", "epTapePreampType",
     static_cast<double>(eptape::kEpPreampTypeDefault),
     [](const t3k::ui::ChainItem& it) {
       return static_cast<double>(it.epTapePreampType);
     }},
    // The playback-head routing toggles (the TapeEcho head precedent): the
    // factory law is H1 on, H2/H3 off -- the pre-heads single-head state.
    {EffectKind::EpTape, "eptape", "epTapeHead1", eptape::kEpHead1Default,
     [](const t3k::ui::ChainItem& it) { return it.epTapeHead1; }},
    {EffectKind::EpTape, "eptape", "epTapeHead2", eptape::kEpHead2Default,
     [](const t3k::ui::ChainItem& it) { return it.epTapeHead2; }},
    {EffectKind::EpTape, "eptape", "epTapeHead3", eptape::kEpHead3Default,
     [](const t3k::ui::ChainItem& it) { return it.epTapeHead3; }},
    // No "mix" pin here on purpose: the load/parse fallbacks are deliberately
    // kind-agnostic at 100% wet (see the comment in
    // EveryDelayAndReverbKindSeedsFreshMixAtFiftyPercent); the fresh-insert
    // 50% law is pinned there via the KindPin list instead.
};

// The row value for one param key off a live processor's chain state.
juce::var rowParamValue(TONE3000Processor& proc, const char* kindName,
                        const char* key) {
  const juce::var state = proc.getChainState(-1);
  for (const auto* laneKey : {"chain", "chainRight"})
    if (const auto* lane = state[laneKey].getArray())
      for (const auto& item : *lane)
        if (item["effectKind"].toString() == juce::String(kindName))
          return item["params"][key];
  return {};
}

}  // namespace

TEST(ChainLoadParamRestoreTest, AuditedDefaultsAgreeAcrossEveryMirror) {
  // The engine constants the delay mirrors cite (the single source of truth).
  EXPECT_DOUBLE_EQ(Delay::kRateMmDefaultHz, 0.8);
  EXPECT_DOUBLE_EQ(Delay::kRateWobbleDefaultHz, 1.0);
  EXPECT_DOUBLE_EQ(Delay::kRateModDefaultHz, 1.5);

  for (const auto& pin : kDefaultPins) {
    const juce::String label(juce::String(pin.kindName) + "." + pin.key);

    // (1) The ChainBlock fresh-block row: a fresh block's row reports its
    // declaration-site default.
    TONE3000Processor src;
    src.setPlayConfigDetails(2, 2, kFs, kBlock);
    src.prepareToPlay(kFs, kBlock);
    const auto id = src.addEffectBlock(pin.kind, "left", 0);
    ASSERT_FALSE(id.empty()) << label;
    const juce::var fresh = rowParamValue(src, pin.kindName, pin.key);
    ASSERT_TRUE(fresh.isInt() || fresh.isDouble())
        << label << " missing from the fresh row";
    EXPECT_DOUBLE_EQ(static_cast<double>(fresh), pin.expected)
        << label << ": the ChainBlock row default drifted";

    // (2) The ProcessorState load fallback: strip the key from the save,
    // reload -- the restored block must land on the same value.
    juce::MemoryBlock stateBlob;
    src.getStateInformation(stateBlob);
    ASSERT_GT(stateBlob.getSize(), 0u) << label;
    const auto stripped = stripBlockKeys(parseStateBlob(stateBlob), {pin.key});
    TONE3000Processor proc;
    proc.setPlayConfigDetails(2, 2, kFs, kBlock);
    proc.setStateInformation(stripped.getData(), static_cast<int>(stripped.getSize()));
    proc.prepareToPlay(kFs, kBlock);
    const juce::var loaded = rowParamValue(proc, pin.kindName, pin.key);
    ASSERT_TRUE(loaded.isInt() || loaded.isDouble())
        << label << " missing after the stripped load";
    EXPECT_DOUBLE_EQ(static_cast<double>(loaded), pin.expected)
        << label << ": the ProcessorState load fallback drifted from the "
               "fresh-block default (a missing-key save must equal a fresh block)";

    // (3) The ChainState parse fallback: rebuild the item WITHOUT its
    // params (this tree's var property access is read-only, so the item is
    // reconstructed rather than mutated) -- every parse fallback fires.
    juce::var st = src.getChainState(-1);
    juce::Array<juce::var> chain;
    if (auto* lane = st["chain"].getArray())
      for (const auto& item : *lane) {
        if (item["effectKind"].toString() != juce::String(pin.kindName)) {
          chain.add(item);
          continue;
        }
        auto obj = std::make_unique<juce::DynamicObject>();
        if (auto* srcObj = item.getDynamicObject())
          for (const auto& prop : srcObj->getProperties())
            if (prop.name.toString() != "params")
              obj->setProperty(prop.name, prop.value);
        chain.add(juce::var(obj.release()));
      }
    if (auto* top = st.getDynamicObject())
      top->setProperty("chain", juce::var(chain));
    const auto parsed = t3k::ui::ChainState::parse(st);
    const t3k::ui::ChainItem* found = nullptr;
    for (const auto& it : parsed.chain)
      if (it.isEffect && it.effectKind == pin.kindName)
        found = &it;
    ASSERT_NE(found, nullptr) << label << " lost in the parse";
    EXPECT_DOUBLE_EQ(pin.read(*found), pin.expected)
        << label << ": the ChainState parse fallback drifted from the "
               "fresh-block default";
  }
}

// --- EP TAPE: the 8+8 wave's three new carriers ride save -> restore -------
//
// epTapeMid / epTapeWow / epTapeFlutter are APPENDED carriers (positional
// save contract). This pins the non-default round trip: a saved chain with
// the three faces at distinctive non-default values restores them bit-exact
// with zero knob touches (the AuditedDefaultsAgreeAcrossEveryMirror test
// above pins the DEFAULT-face side of the same carriers).
TEST(ChainLoadParamRestoreTest, EpTapeMidWowFlutterCarriersRoundTrip) {
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kFs, kBlock);
  src.prepareToPlay(kFs, kBlock);
  const auto id = src.addEffectBlock(EffectKind::EpTape, "left", 0);
  ASSERT_FALSE(id.empty());
  // Distinctive non-default faces: mid cut hard, wow off, flutter maxed.
  ASSERT_TRUE(src.setBlockParam(id, "epTapeMid", 0.10));
  ASSERT_TRUE(src.setBlockParam(id, "epTapeWow", 0.00));
  ASSERT_TRUE(src.setBlockParam(id, "epTapeFlutter", 0.90));
  juce::MemoryBlock state;
  src.getStateInformation(state);
  ASSERT_GT(state.getSize(), 0u);

  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  proc.prepareToPlay(kFs, kBlock);  // NO setBlockParam from here on

  struct Carrier {
    const char* key;
    double expected;
  };
  const Carrier carriers[] = {
      {"epTapeMid", 0.10}, {"epTapeWow", 0.00}, {"epTapeFlutter", 0.90},
  };
  for (const auto& c : carriers) {
    const juce::var v = rowParamValue(proc, "eptape", c.key);
    ASSERT_TRUE(v.isInt() || v.isDouble())
        << c.key << " missing from the restored row";
    EXPECT_DOUBLE_EQ(static_cast<double>(v), c.expected)
        << c.key << ": the appended carrier did not survive save -> restore";
  }
}

// --- EP TAPE: the head-wave's three routing toggles ride save -> restore ----
//
// epTapeHead1/2/3 are APPENDED carriers (positional save contract). This
// pins the non-default round trip: a saved chain with all three heads on
// restores them bit-exact with zero knob touches (the
// AuditedDefaultsAgreeAcrossEveryMirror test above pins the DEFAULT-face
// side: H1 on, H2/H3 off).
TEST(ChainLoadParamRestoreTest, EpTapeHeadCarriersRoundTrip) {
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kFs, kBlock);
  src.prepareToPlay(kFs, kBlock);
  const auto id = src.addEffectBlock(EffectKind::EpTape, "left", 0);
  ASSERT_FALSE(id.empty());
  // Distinctive non-default routing: H1 off, H2 + H3 on.
  ASSERT_TRUE(src.setBlockParam(id, "epTapeHead1", 0.0));
  ASSERT_TRUE(src.setBlockParam(id, "epTapeHead2", 1.0));
  ASSERT_TRUE(src.setBlockParam(id, "epTapeHead3", 1.0));
  juce::MemoryBlock state;
  src.getStateInformation(state);
  ASSERT_GT(state.getSize(), 0u);

  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  proc.prepareToPlay(kFs, kBlock);  // NO setBlockParam from here on

  struct Carrier {
    const char* key;
    double expected;
  };
  const Carrier carriers[] = {
      {"epTapeHead1", 0.0}, {"epTapeHead2", 1.0}, {"epTapeHead3", 1.0},
  };
  for (const auto& c : carriers) {
    const juce::var v = rowParamValue(proc, "eptape", c.key);
    ASSERT_TRUE(v.isInt() || v.isDouble())
        << c.key << " missing from the restored row";
    EXPECT_DOUBLE_EQ(static_cast<double>(v), c.expected)
        << c.key << ": the appended head carrier did not survive save -> restore";
  }
}

// --- EP TAPE: the modes wave's two extended int axes ride save -> restore --
//
// epTapeMode / epTapePreampType grew append-only (3 topologies -> 10 modes,
// 2 -> 9 preamp characters). This pins a NON-DEFAULT appended value on BOTH
// axes surviving the round trip bit-exact (the restore clamps read the
// kNum constants, so they auto-extend; the legacy default values are pinned
// by AuditedDefaultsAgreeAcrossEveryMirror).
TEST(ChainLoadParamRestoreTest, EpTapeAxisCarriersRoundTrip) {
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kFs, kBlock);
  src.prepareToPlay(kFs, kBlock);
  const auto id = src.addEffectBlock(EffectKind::EpTape, "left", 0);
  ASSERT_FALSE(id.empty());
  // Distinctive appended values: Dub (mode 7) + Modern (preamp 6).
  ASSERT_TRUE(src.setBlockParam(id, "epTapeMode", 7.0));
  ASSERT_TRUE(src.setBlockParam(id, "epTapePreampType", 6.0));
  juce::MemoryBlock state;
  src.getStateInformation(state);
  ASSERT_GT(state.getSize(), 0u);

  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  proc.prepareToPlay(kFs, kBlock);  // NO setBlockParam from here on

  struct Carrier {
    const char* key;
    double expected;
  };
  const Carrier carriers[] = {
      {"epTapeMode", 7.0}, {"epTapePreampType", 6.0},
  };
  for (const auto& c : carriers) {
    const juce::var v = rowParamValue(proc, "eptape", c.key);
    ASSERT_TRUE(v.isInt() || v.isDouble())
        << c.key << " missing from the restored row";
    EXPECT_DOUBLE_EQ(static_cast<double>(v), c.expected)
        << c.key << ": the extended axis value did not survive save -> restore";
  }
}

TEST(ChainLoadParamRestoreTest, EveryDelayAndReverbKindSeedsFreshMixAtFiftyPercent) {
  // The user's 2026-12-17 mix law: EVERY delay and reverb kind defaults its
  // block Mix to 50% on fresh insert. The seed lives in one place -- the
  // fully-wet kinds ternary in ProcessorChain.cpp addEffectBlock -- and this
  // test is the fresh-insert side of the law: it pins the serialized row
  // (mirror 1 of the audited-defaults structure above) for all fourteen kinds,
  // so re-adding any of them to the fully-wet list fails here.
  // The kind-agnostic load/parse fallbacks (ProcessorState getProperty("mix",
  // 1.0f), ChainState parse BlockParams::mix = 1) are NOT checked here: they
  // deliberately stay kind-agnostic at 100% wet -- the same pre-existing
  // pattern every balanced kind (Delay, OceanReverb, ...) already lives
  // with. Real saves always write "mix", so the fallbacks only fire on
  // hand-crafted or corrupt state.
  struct KindPin {
    EffectKind kind;
    const char* kindName;  // must match effectKindToString (ChainBlock.h)
  };
  const KindPin kinds[] = {
      // Delays.
      {EffectKind::Delay, "delay"},
      {EffectKind::StudioDelay, "studioDelay"},
      {EffectKind::BbdDelay, "bbdDelay"},
      {EffectKind::TapeEcho, "tapeEcho"},
      {EffectKind::RackDelay, "rackDelay"},
      {EffectKind::EpTape, "eptape"},
      // Reverbs.
      {EffectKind::Reverb, "reverb"},
      {EffectKind::Convolution, "convolution"},
      {EffectKind::RetroReverb, "retroreverb"},
      {EffectKind::SpringReverb, "springReverb"},
      {EffectKind::OceanReverb, "oceanReverb"},
      {EffectKind::StudioReverb, "studioreverb"},
      {EffectKind::RackReverb, "rackreverb"},
      {EffectKind::AmpSpring, "ampspring"},
  };
  for (const auto& pin : kinds) {
    TONE3000Processor proc;
    proc.setPlayConfigDetails(2, 2, kFs, kBlock);
    proc.prepareToPlay(kFs, kBlock);
    const auto id = proc.addEffectBlock(pin.kind, "left", 0);
    ASSERT_FALSE(id.empty()) << pin.kindName;
    const juce::var mix = rowParamValue(proc, pin.kindName, "mix");
    ASSERT_TRUE(mix.isInt() || mix.isDouble())
        << pin.kindName << " missing its mix from the fresh row";
    EXPECT_DOUBLE_EQ(static_cast<double>(mix), 0.5)
        << pin.kindName << ": the 2026-12-17 mix law -- every delay and "
               "reverb kind must fresh-insert at Mix 50%";
  }
}
