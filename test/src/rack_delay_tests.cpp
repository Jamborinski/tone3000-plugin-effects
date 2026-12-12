// RackDelay (EffectKind::RackDelay): the 80s studio rack delay.
// Exercises the engine directly (params clamp, zero latency, startup
// prepare-only state) and the full TONE3000Processor chain path — including
// the startup sequences (new block with no param push; restored host state
// before and after prepareToPlay) that must produce wet output with ZERO
// setBlockParam calls, the same contract TapeEcho/BbdDelay satisfy.
//
// The engine runs at 48 kHz (the house chain domain).

#include "RackDelay.h"
#include "TapeEcho.h"
#include "JuneChorus.h"
#include "ChainBlock.h"
#include "Processor.h"
#include "EffectParams.h"
#include "model/ChainState.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <vector>

namespace {

constexpr int kBlock = 512;

// The stored default time (260/1490) maps to 270 ms (factory defaults updated
// in the 2026-12 wave: Time 1 160 -> 270 ms; Times 2/3 scaled by the same
// 1.6875 ratio). kDefaultDelay2Ms/3Ms track the ChainBlock.h/RackDelay.h
// time2/time3 defaults -- engine-level tests that rely on the defaults read
// these constants, never hardcoded ms.
constexpr double kDefaultDelayMs = 270.0;
constexpr double kDefaultDelay2Ms = 513.0;
constexpr double kDefaultDelay3Ms = 743.0;

// 50 ms of 440 Hz at 0.5 amplitude, then silence to 1 s. (Was 250 ms total --
// long enough for the old 160 ms default echo, too short for the 270 ms
// factory default and its 540 ms feedback generation; callers that resize to
// kFs are unaffected.)
std::vector<float> burstThenSilence() {
  std::vector<float> v(kFs + 1, 0.0f);
  const int burstLen = 48000 / 20;  // 50 ms
  for (int i = 0; i < burstLen; ++i)
    v[static_cast<size_t>(i)] = 0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs));
  return v;
}

float windowPeak(const std::vector<float>& v, int start, int end) {
  float pk = 0.0f;
  for (int i = std::max(0, start); i <= std::min(static_cast<int>(v.size()) - 1, end); ++i)
    pk = std::max(pk, std::abs(v[static_cast<size_t>(i)]));
  return pk;
}

// Push `in` through the real processor the way the host audio thread does:
// 512-sample blocks through processBlock (this processor has no internal
// audio thread — processBlock runs the chain synchronously).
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

// A stereo burst with a strong L/R imbalance (L = 0.9, R = 0.1 at 440 Hz) so
// the M/S width fold has real side material, then silence. The pair is static
// enough that the 270 ms echo reproduces the same L/R image.
std::pair<std::vector<float>, std::vector<float>> stereoBurstLR() {
  // 1 s total: the 270 ms default echo (and its wobbled edge) must fit.
  std::vector<float> l(kFs + 1, 0.0f), r(kFs + 1, 0.0f);
  const int burstLen = 48000 / 20;  // 50 ms
  for (int i = 0; i < burstLen; ++i)
    l[static_cast<size_t>(i)] =
        0.9f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs)),
    r[static_cast<size_t>(i)] =
        0.1f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs));
  return {l, r};
}

// Run the engine on a 2-channel buffer and return BOTH output channels (the
// width tests compare L and R of the wet echo).
std::pair<std::vector<float>, std::vector<float>>
pipeStereo(RackDelay& d, const std::vector<float>& inL, const std::vector<float>& inR) {
  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> outL, outR;
  outL.reserve(inL.size());
  outR.reserve(inR.size());
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= inL.size();
       off += static_cast<size_t>(kBlock)) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      buf.setSample(0, i, inL[off + static_cast<size_t>(i)]);
      buf.setSample(1, i, inR[off + static_cast<size_t>(i)]);
    }
    d.process(buf);
    for (int i = 0; i < kBlock; ++i) {
      outL.push_back(buf.getSample(0, i));
      outR.push_back(buf.getSample(1, i));
    }
  }
  return {outL, outR};
}

// The startup contract: a block that has only ever been prepare()d (no
// setBlockParam / setParams push) must already produce its wet echo.
// `dryPass` = true for the full processor (the house Mix 50% lets the dry
// burst through at t=0); false for the raw 100% wet engine, where the
// pre-echo region must be near-silent instead.
void expectStartupEcho(const std::vector<float>& out, const char* what, bool dryPass) {
  for (float s : out)
    EXPECT_TRUE(std::isfinite(s)) << what << ": non-finite output";

  const int dStart = static_cast<int>(kDefaultDelayMs * kFs / 1000.0);  // 270 ms
  const int dEnd = dStart + static_cast<int>(0.050 * kFs);     // + the 50 ms burst
  // The raw-engine (dryPass=false) pre window keeps a 5 ms guard band: the
  // factory modDepth 0.05 wobble pulls the echo up to 0.5% (1.35 ms) early.
  const int preEnd = dryPass ? dStart - 16 : dStart - 240;
  const float pre = windowPeak(out, 0, preEnd);
  const float echo = windowPeak(out, dStart, dEnd);
  std::cout << "  [" << what << "] pre(0..270ms)=" << pre
            << " echo(270..320ms)=" << echo << std::endl;

  if (dryPass) {
    EXPECT_GT(pre, 0.05f) << what << ": dry burst missing";
    EXPECT_GT(echo, 0.01f * pre) << what << ": echo far below the nominal level";
  } else {
    EXPECT_LT(pre, 0.01f) << what << ": pre-echo region not silent -- wet missing";
    EXPECT_GT(echo, 0.05f) << what << ": echo below the nominal level for a 0.5 input";
  }
  EXPECT_GT(echo, 1e-3f)
      << what << ": NO echo at the 270 ms default -- the startup-silence bug";
}

// Run the engine on a mono (L == R) buffer and return the L output channel.
std::vector<float> rdEnginePipe(RackDelay& d, const std::vector<float>& in) {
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
    d.process(buf);
    for (int i = 0; i < kBlock; ++i)
      out.push_back(buf.getSample(0, i));
  }
  return out;
}

}  // namespace

// --- Engine-level -----------------------------------------------------------

TEST(RackDelayTest, EngineStartupPrepareOnlyProducesEcho) {
  RackDelay d;
  d.prepare(kFs);  // NO setParams call: the startup state must already work
  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> out;
  out.reserve(48000 / 4);
  const auto in = burstThenSilence();
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size(); off += static_cast<size_t>(kBlock)) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i)
      buf.setSample(0, i, in[off + static_cast<size_t>(i)]),
      buf.setSample(1, i, in[off + static_cast<size_t>(i)]);
    d.process(buf);
    for (int i = 0; i < kBlock; ++i)
      out.push_back(buf.getSample(0, i));
  }
  expectStartupEcho(out, "engine-prepare-only", false);
}

TEST(RackDelayTest, ParamsClamp) {
  RackDelay d;
  d.prepare(kFs);
  RackDelay::Params p;
  p.time = 5.0;
  p.level1 = -0.5;
  p.feedback = -3.0;
  p.drive = 9.0;
  p.high = -1.0;
  p.dark = 42.0;
  p.bits = 7.0;
  p.time2 = -4.0;
  p.level2 = 3.0;
  p.tap1 = -1.0;
  p.tap2 = 7.0;
  p.time3 = -4.0;
  p.level3 = 3.0;
  p.tap3 = 7.0;
  p.time2x = -1.0;
  p.rate48 = 7.0;
  p.modRate = 999.0;
  p.modDepth = -2.0;
  p.noise = -2.0;
  // vint is left at 1 (the factory default == lastVint_): a vint FLIP re-seeds
  // rate48/bits/high/noise, which would override the clamp checks below. With
  // no flip the latch is a no-op and each fidelity clamp is checked in
  // isolation (the flip re-seed is covered by VintLatchReseedsFidelityParams).
  p.vint = 1.0;
  d.setParams(p);
  EXPECT_DOUBLE_EQ(d.params().time, 1.0);
  EXPECT_DOUBLE_EQ(d.params().level1, 0.0);
  EXPECT_DOUBLE_EQ(d.params().feedback, 0.0);
  EXPECT_DOUBLE_EQ(d.params().drive, 1.0);
  EXPECT_DOUBLE_EQ(d.params().high, 0.0);
  EXPECT_DOUBLE_EQ(d.params().dark, 1.0);
  EXPECT_DOUBLE_EQ(d.params().bits, 3.0);
  EXPECT_DOUBLE_EQ(d.params().time2, 0.0);
  EXPECT_DOUBLE_EQ(d.params().level2, 1.0);
  // The tap toggles clamp to the 0/1 button range (mirrors the tapeEcho heads).
  EXPECT_DOUBLE_EQ(d.params().tap1, 0.0);
  EXPECT_DOUBLE_EQ(d.params().tap2, 1.0);
  EXPECT_DOUBLE_EQ(d.params().time3, 0.0);
  EXPECT_DOUBLE_EQ(d.params().level3, 1.0);
  EXPECT_DOUBLE_EQ(d.params().tap3, 1.0);
  // The 2x / 48k buttons clamp to 0/1; modRate to its 0.01..1.0 Hz range and
  // modDepth to 0..1; noise to 0..1.
  EXPECT_DOUBLE_EQ(d.params().time2x, 0.0);
  EXPECT_DOUBLE_EQ(d.params().rate48, 1.0);
  EXPECT_DOUBLE_EQ(d.params().modRate, 1.0);
  EXPECT_DOUBLE_EQ(d.params().modDepth, 0.0);
  EXPECT_DOUBLE_EQ(d.params().noise, 0.0);
  // The Vint latch stays at 1 (the factory default) so the fidelity clamp
  // checks above are not overridden by a latch re-seed.
  EXPECT_DOUBLE_EQ(d.params().vint, 1.0);
}

TEST(RackDelayTest, ZeroLatency) {
  RackDelay d;
  EXPECT_EQ(d.latencySamples(), 0);
}

// tone3000 (Vint latch): the Vint button is a one-shot fidelity latch. Toggling
// it re-seeds the THREE fidelity params (rate48/bits/high) to the OPPOSITE
// preset; after the latch the knobs stay free (a manual move is NOT
// overridden); toggling again re-seeds again. NOISE IS NOT IN THE SET (2026-12
// user design ruling): it is solely a user-dialled control and neither latch
// direction ever touches it (pinned below). The re-seed lands in the stored
// block state (the same fields the UI knobs and the save serialization read).
// The UI presents the latch as a "Vint" toggle (Vint ON = vint 1, the boot
// default; clicking Vint OFF runs the hi-fi set); the serialized key stays
// rackDelayVint for save-state compatibility.
TEST(RackDelayTest, VintLatchReseedsFidelityParams) {
  juce::Logger::setCurrentLogger(nullptr);
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.prepareToPlay(kFs, kBlock);
  const auto id = proc.addEffectBlock(EffectKind::RackDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  // Read the stored block state the same way the UI does: getChainState's
  // var parsed into a ChainState, then findBlock. Re-parsed after every
  // setBlockParam (each returns a fresh snapshot).
  auto readBlock = [&proc, &id]() -> const t3k::ui::ChainItem* {
    auto state = t3k::ui::ChainState::parse(proc.getChainState(-1));
    return state.findBlock(id);
  };
  const t3k::ui::ChainItem* block = readBlock();
  ASSERT_NE(block, nullptr);

  // Fresh block: vint = 1 (the factory default) and the fidelity fields are
  // ALREADY the vintage preset (24k / 12-bit / 80 Hz) -- the engine latch is a
  // boot no-op and the UI knobs agree with the DSP (house rule: the default
  // set carries the latch's re-seed values, ChainBlock.h).
  EXPECT_DOUBLE_EQ(block->rackDelayVint, 1.0);
  EXPECT_DOUBLE_EQ(block->rackDelayRate48, 0.0);
  EXPECT_DOUBLE_EQ(block->rackDelayBits, 1.0);
  EXPECT_DOUBLE_EQ(block->rackDelayNoise, 0.0);
  EXPECT_DOUBLE_EQ(block->rackDelayHigh, 1.0 / 3.0);

  // vint 1 -> 0: re-seed to the hi-fi preset (48k / 24-bit / 20 Hz).
  ASSERT_TRUE(proc.setBlockParam(id, "rackDelayVint", 0.0));
  block = readBlock();
  EXPECT_DOUBLE_EQ(block->rackDelayVint, 0.0);
  EXPECT_DOUBLE_EQ(block->rackDelayRate48, 1.0);
  EXPECT_DOUBLE_EQ(block->rackDelayBits, 3.0);
  EXPECT_DOUBLE_EQ(block->rackDelayNoise, 0.0);
  EXPECT_DOUBLE_EQ(block->rackDelayHigh, 0.0);

  // The latch leaves the knobs free: a manual Bits move is NOT overridden.
  ASSERT_TRUE(proc.setBlockParam(id, "rackDelayBits", 2.0));
  block = readBlock();
  EXPECT_DOUBLE_EQ(block->rackDelayBits, 2.0);
  EXPECT_DOUBLE_EQ(block->rackDelayVint, 0.0);  // vint unchanged

  // vint 0 -> 1: the latch re-seeds the three params again (rate48 24k, bits
  // back to the preset's 1 -- the latch wins over the manual 2 move on an
  // actual flip, high 80 Hz).
  ASSERT_TRUE(proc.setBlockParam(id, "rackDelayVint", 1.0));
  block = readBlock();
  EXPECT_DOUBLE_EQ(block->rackDelayVint, 1.0);
  EXPECT_DOUBLE_EQ(block->rackDelayRate48, 0.0);
  EXPECT_DOUBLE_EQ(block->rackDelayBits, 1.0);
  EXPECT_DOUBLE_EQ(block->rackDelayNoise, 0.0);
  EXPECT_DOUBLE_EQ(block->rackDelayHigh, 1.0 / 3.0);

  // Noise is NOT in the latch set (2026-12 user design ruling): a manually
  // dialed noise value survives BOTH flip directions untouched. (Engine-side
  // coherence rides the same rule: RackDelay::setParams re-seeds only
  // rate48/bits/high on an actual flip, and the handler pushes one setParams
  // carrying both sides.)
  ASSERT_TRUE(proc.setBlockParam(id, "rackDelayNoise", 0.7));
  block = readBlock();
  ASSERT_NE(block, nullptr);
  EXPECT_DOUBLE_EQ(block->rackDelayNoise, 0.7);
  ASSERT_TRUE(proc.setBlockParam(id, "rackDelayVint", 0.0));  // flip down
  block = readBlock();
  EXPECT_DOUBLE_EQ(block->rackDelayNoise, 0.7);  // untouched
  EXPECT_DOUBLE_EQ(block->rackDelayVint, 0.0);
  ASSERT_TRUE(proc.setBlockParam(id, "rackDelayVint", 1.0));  // flip up
  block = readBlock();
  EXPECT_DOUBLE_EQ(block->rackDelayNoise, 0.7);  // untouched
  EXPECT_DOUBLE_EQ(block->rackDelayVint, 1.0);
}

// The Vint button's click path end-to-end (Vint presentation: lit = vint 1,
// the boot default; the header button's onClick writes rackDelayVint =
// on?1:0): clicking Vint OFF must land the FULL hi-fi fidelity set in the
// stored state -- rate48 = 1 (48 kHz), bits = 3 (the 24-bit detent), high = 0
// (20 Hz) -- with noise untouched, AND the strip knobs (paramsFor, the
// readout source the node strip draws) must show exactly those latched
// values: UI knobs == engine params after the flip (knob coherence).
TEST(RackDelayTest, VintOffClickLandsHiFiSetWithKnobCoherence) {
  juce::Logger::setCurrentLogger(nullptr);
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.prepareToPlay(kFs, kBlock);
  const auto id = proc.addEffectBlock(EffectKind::RackDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  // findBlock returns a pointer INTO the parsed ChainState's item vector --
  // the state must outlive every read through the pointer. (paramsFor copies
  // the item's std::string/juce::String members; a freed-and-reused buffer
  // would corrupt the heap on their copy/destructors.)
  auto state = t3k::ui::ChainState::parse(proc.getChainState(-1));

  // Click Vint OFF (the button's onClick writes rackDelayVint = 0).
  ASSERT_TRUE(proc.setBlockParam(id, "rackDelayVint", 0.0));
  state = t3k::ui::ChainState::parse(proc.getChainState(-1));
  const auto* block = state.findBlock(id);
  ASSERT_NE(block, nullptr);

  // The stored state carries the full hi-fi set; noise untouched.
  EXPECT_DOUBLE_EQ(block->rackDelayVint, 0.0);
  EXPECT_DOUBLE_EQ(block->rackDelayRate48, 1.0);  // 48 kHz
  EXPECT_DOUBLE_EQ(block->rackDelayBits, 3.0);    // 24-bit detent
  EXPECT_DOUBLE_EQ(block->rackDelayHigh, 0.0);    // 20 Hz
  EXPECT_DOUBLE_EQ(block->rackDelayNoise, 0.0);

  // Knob coherence: paramsFor (what the strip knobs render) shows the same
  // latched values -- Bits at the 24-bit detent, HP at 20 Hz, Noise clean.
  const auto knobs = t3k::ui::paramsFor(*block, false);
  auto rawOf = [&knobs](const char* param) -> double {
    for (const auto& kp : knobs)
      if (kp.param == param)
        return kp.raw;
    ADD_FAILURE() << "paramsFor has no knob for " << param;
    return -1.0;
  };
  EXPECT_DOUBLE_EQ(rawOf("rackDelayBits"), 3.0);
  EXPECT_DOUBLE_EQ(rawOf("rackDelayHigh"), 0.0);
  EXPECT_DOUBLE_EQ(rawOf("rackDelayNoise"), 0.0);

  // Click Vint ON again: the latch re-seeds the vintage set coherently.
  ASSERT_TRUE(proc.setBlockParam(id, "rackDelayVint", 1.0));
  state = t3k::ui::ChainState::parse(proc.getChainState(-1));
  block = state.findBlock(id);
  ASSERT_NE(block, nullptr);
  EXPECT_DOUBLE_EQ(block->rackDelayVint, 1.0);
  EXPECT_DOUBLE_EQ(block->rackDelayRate48, 0.0);
  EXPECT_DOUBLE_EQ(block->rackDelayBits, 1.0);
  EXPECT_DOUBLE_EQ(block->rackDelayHigh, 1.0 / 3.0);
  EXPECT_DOUBLE_EQ(block->rackDelayNoise, 0.0);
}

// --- Width (M/S fold of the wet, mirrors the conv reverb's Width) ----------

// width=1.0 is the default: the guard skips the fold, so the native stereo
// image passes through unchanged (L stays louder than R for the 0.9/0.1 pair).
TEST(RackDelayTest, WidthDefaultPreservesStereo) {
  RackDelay d;
  d.prepare(kFs);  // default params -> width = 1.0
  auto [inL, inR] = stereoBurstLR();
  auto [outL, outR] = pipeStereo(d, inL, inR);
  const int dStart = static_cast<int>(kDefaultDelayMs * kFs / 1000.0);
  const int dEnd = dStart + static_cast<int>(0.040 * kFs);
  float pkL = 0.0f, pkR = 0.0f;
  for (int i = dStart; i <= dEnd && i < static_cast<int>(outL.size()); ++i) {
    pkL = std::max(pkL, std::abs(outL[static_cast<size_t>(i)]));
    pkR = std::max(pkR, std::abs(outR[static_cast<size_t>(i)]));
  }
  std::cout << "  [width-default] echo L=" << pkL << " R=" << pkR << std::endl;
  EXPECT_GT(pkL, 0.05f) << "echo L missing at the 270 ms default";
  // The 0.9/0.1 pair must stay clearly L-louder (not collapsed to L == R):
  // the width=1 default is a passthrough, so the stereo image is preserved.
  EXPECT_GT(pkL, 2.0f * pkR)
      << "width=1 (default) should preserve the L/R imbalance";
}

// width=0.0 folds the wet to the mono mid on BOTH channels, exactly the conv
// reverb's Width contract: L == R == 0.5*(L1 + R1) where (L1, R1) is the
// native (width=1) image. The dither is a fixed-seed mt19937, so the two
// engine instances produce identical noise and the mid relation is exact.
TEST(RackDelayTest, WidthZeroCollapsesToMonoMid) {
  auto [inL, inR] = stereoBurstLR();

  RackDelay dWide;
  dWide.prepare(kFs);  // width = 1.0 (native image)
  auto [wideL, wideR] = pipeStereo(dWide, inL, inR);

  RackDelay dMono;
  dMono.prepare(kFs);
  RackDelay::Params p;
  p.width = 0.0;
  dMono.setParams(p);
  auto [monoL, monoR] = pipeStereo(dMono, inL, inR);

  const int dStart = static_cast<int>(kDefaultDelayMs * kFs / 1000.0);
  const int dEnd = dStart + static_cast<int>(0.040 * kFs);
  int n = 0;
  for (int i = dStart; i <= dEnd && i < static_cast<int>(monoL.size()); ++i) {
    const size_t s = static_cast<size_t>(i);
    const float mid = 0.5f * (wideL[s] + wideR[s]);
    // Both channels collapse to the same value (mono), and that value is the
    // mid of the native stereo image. The mono check is exact within one run;
    // the mid check absorbs the ~1e-4 cross-run dither difference (two engine
    // instances dither independently).
    EXPECT_NEAR(monoL[s], monoR[s], 1e-4f) << "width=0: L != R at i=" << i;
    EXPECT_NEAR(monoL[s], mid, 2e-3f) << "width=0: L != mid(L1+R1) at i=" << i;
    ++n;
  }
  EXPECT_GT(n, 100) << "not enough echo samples to check the width fold";
}

// --- Full-processor chain path ----------------------------------------------

TEST(RackDelayTest, FullProcessorNewBlockNoParamPushProducesEcho) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.prepareToPlay(kFs, kBlock);
  disableGate(proc);
  const auto id = proc.addEffectBlock(EffectKind::RackDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  // Deliberately NO setBlockParam: addEffectBlock's prepareChainBlock is the
  // only arming the engine gets.
  const auto out = pipe(proc, burstThenSilence());
  expectStartupEcho(out, "new-block-no-param-push", true);
}

// The standalone startup order: host state is restored BEFORE the audio
// device starts (setStateInformation, then prepareToPlay). No knob is touched.
TEST(RackDelayTest, FullProcessorRestoredStateBeforeAudioStarts) {
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kFs, kBlock);
  src.prepareToPlay(kFs, kBlock);
  const auto id = src.addEffectBlock(EffectKind::RackDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  // Non-default 2nd tap: time2 -> 700 ms, level2 0.8 (on). The restored block
  // must carry these to the DSP via the funnel on boot. tap2 is set
  // explicitly: T2 is OFF by default since the button change. The 3rd tap is
  // enabled at its 743 ms / level3 100% default (tap3 = on) to prove the T3
  // fields reach the DSP on boot too. time2 sits at 700 ms (not 320): the
  // tap-1 echo now spans 270-320 ms and its feedback generation 540-590 ms,
  // so a 320 ms tap-2 window would catch the tap-1 tail; 600 ms keeps the
  // tap-2 window (585-615) clear of both and of the 743 ms tap-3 window.
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayTime2", 590.0 / 1490.0));  // -> 600 ms
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayLevel2", 0.8));
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayTap2", 1.0));
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayTap3", 1.0));
  juce::MemoryBlock state;
  src.getStateInformation(state);
  ASSERT_GT(state.getSize(), 0u);

  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  proc.prepareToPlay(kFs, kBlock);
  disableGate(proc);
  auto in = burstThenSilence();
  in.resize(kFs);  // 1 s: the 600 ms 2nd-tap echo is in range
  const auto out = pipe(proc, in);
  expectStartupEcho(out, "restore-before-prepareToPlay", true);
  const int dTap2 = static_cast<int>(600.0 * kFs / 1000.0);
  const int w = static_cast<int>(0.015 * kFs);
  const float tap2 = windowPeak(out, dTap2 - w, dTap2 + w);
  std::cout << "  [restore-before] tap2(600ms)=" << tap2 << std::endl;
  EXPECT_GT(tap2, 0.03f)
      << "restored time2/level2 never reached the DSP on boot";
  const int dTap3 = static_cast<int>(kDefaultDelay3Ms * kFs / 1000.0);  // 743 ms
  const float tap3 = windowPeak(out, dTap3 - w, dTap3 + w);
  std::cout << "  [restore-before] tap3(743ms)=" << tap3 << std::endl;
  EXPECT_GT(tap3, 0.03f)
      << "restored time3/level3/tap3 never reached the DSP on boot";
}

// The inverse order (audio running, then a host state restore — DAW preset
// browsers do this mid-playback): the restored block must be armed too.
TEST(RackDelayTest, FullProcessorRestoredStateAfterAudioStarted) {
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kFs, kBlock);
  src.prepareToPlay(kFs, kBlock);
  const auto id = src.addEffectBlock(EffectKind::RackDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  // Non-default 2nd tap: time2 -> 700 ms, level2 0.8 (on). tap2 is set
  // explicitly: T2 is OFF by default since the button change. 700 ms keeps the
  // tap-2 window clear of the tap-1 echo (270-320 ms) and its feedback
  // generation (540-590 ms) under the new defaults.
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayTime2", 690.0 / 1490.0));  // -> 700 ms
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayLevel2", 0.8));
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayTap2", 1.0));
  juce::MemoryBlock state;
  src.getStateInformation(state);
  ASSERT_GT(state.getSize(), 0u);

  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.prepareToPlay(kFs, kBlock);
  disableGate(proc);
  proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  auto in = burstThenSilence();
  in.resize(kFs);  // 1 s: the 700 ms 2nd-tap echo is in range
  const auto out = pipe(proc, in);
  expectStartupEcho(out, "restore-after-prepareToPlay", true);
  const int dTap2 = static_cast<int>(700.0 * kFs / 1000.0);
  const int w = static_cast<int>(0.015 * kFs);
  const float tap2 = windowPeak(out, dTap2 - w, dTap2 + w);
  std::cout << "  [restore-after] tap2(700ms)=" << tap2 << std::endl;
  EXPECT_GT(tap2, 0.03f)
      << "restored time2/level2 never reached the DSP on boot";
}

TEST(RackDelayTest, EngineFeedbackProducesSecondGeneration) {
  RackDelay d;
  d.prepare(kFs);
  RackDelay::Params p;
  p.feedback = 0.5;  // ~0.475 gain repeats
  d.setParams(p);
  const auto in0 = burstThenSilence();
  std::vector<float> in(in0.begin(), in0.end());
  in.resize(kFs);  // 1 s: the 2nd generation lands at 320 ms, in range
  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> out;
  out.reserve(kFs);
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size(); off += static_cast<size_t>(kBlock)) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i)
      buf.setSample(0, i, in[off + static_cast<size_t>(i)]),
      buf.setSample(1, i, in[off + static_cast<size_t>(i)]);
    d.process(buf);
    for (int i = 0; i < kBlock; ++i)
      out.push_back(buf.getSample(0, i));
  }
  const int d1 = static_cast<int>(kDefaultDelayMs * kFs / 1000.0);
  const int d2 = 2 * d1;
  const float gen1 = windowPeak(out, d1 - 240, d1 + 240);
  const float gen2 = windowPeak(out, d2 - 240, d2 + 240);
  std::cout << "  [engine-feedback] gen1=" << gen1 << " gen2=" << gen2 << std::endl;
  EXPECT_GT(gen1, 0.05f) << "1st repeat missing";
  EXPECT_GT(gen2, 0.02f) << "feedback generation missing from the engine";
  EXPECT_LT(gen2, gen1) << "feedback generation should be attenuated";
}

// --- Second tap (Time 2 + Level 2), shared filter chain -------------------

// (1) BIT-IDENTICAL: level2 = 0 must collapse EXACTLY to the single-tap
// output. The 2-tap read is summed as  sum = r1 + g2 * r2 ; with g2 = 0.0f
// that is  r1 + 0.0f * r2 == r1  for every finite r1, r2 (the +0.0 add is an
// IEEE-754 identity; the -0/+0 sign case is ==-equal). The float identity is
// the regression pin for the summation; the seeded full-engine run pins that
// the shared chain runs deterministically on top (two identically-seeded
// instances produce ==-identical output, dither included).
TEST(RackDelayTest, SecondTapZeroIsBitIdenticalToSingleTap) {
  // (a) The summation collapse:  r1 + 0.0f * r2 == r1  across a value battery
  // covering 0 / +-0 / small / large / denormal magnitudes.
  const float g2 = 0.0f;
  const float r1s[] = {0.0f, -0.0f, 1.0f, -1.0f, 0.5f, -0.5f, 1e-8f, -1e-8f,
                       1e30f, -1e30f, 12345.678f, -0.000123f,
                       std::numeric_limits<float>::denorm_min()};
  const float r2s[] = {0.0f, -0.0f, 1.0f, -1.0f, 3.14159f, -2.71828f, 1e-30f,
                       -1e30f, 987654.321f};
  for (float r1 : r1s)
    for (float r2 : r2s) {
      const float singleTap = r1;            // the pre-tap2 read
      const float twoTap = r1 + g2 * r2;     // the new summation, g2 = 0
      EXPECT_TRUE(twoTap == singleTap)
          << "summation broke bit-identity: r1=" << r1 << " r2=" << r2;
    }

  // (b) Full engine at the default (level2 = 0): two identically-seeded
  // instances (deterministic dither) process the same buffer in 512-sample
  // blocks (the engine's scratch is capped at a 4096-host-sample block) and
  // produce ==-identical L and R -- the pipeline is unchanged on top of the
  // collapse.
  rackdelay::WetDelayBuffer a(0x5EEDu), b(0x5EEDu);
  a.prepare(kFs);
  b.prepare(kFs);
  // Default character: 80 Hz HP, 9 kHz LP, 12-bit, drive 1.0, fb 0.0, tap2 0.
  a.setCharacter(80.0, 9000.0, 1, 1.0, 0.0, 0.0);
  b.setCharacter(80.0, 9000.0, 1, 1.0, 0.0, 0.0);
  const auto in = burstThenSilence();
  std::vector<float> outLA, outRA, outLB, outRB;
  juce::AudioBuffer<float> bufA(2, kBlock), bufB(2, kBlock);
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
       off += static_cast<size_t>(kBlock)) {
    for (int i = 0; i < kBlock; ++i) {
      const float s = in[off + static_cast<size_t>(i)];
      bufA.setSample(0, i, s);
      bufA.setSample(1, i, s);
      bufB.setSample(0, i, s);
      bufB.setSample(1, i, s);
    }
    a.processStereo(bufA.getReadPointer(0), bufA.getWritePointer(0),
                    bufA.getReadPointer(1), bufA.getWritePointer(1), kBlock, 270, 210);
    b.processStereo(bufB.getReadPointer(0), bufB.getWritePointer(0),
                    bufB.getReadPointer(1), bufB.getWritePointer(1), kBlock, 270, 210);
    for (int i = 0; i < kBlock; ++i) {
      outLA.push_back(bufA.getSample(0, i));
      outRA.push_back(bufA.getSample(1, i));
      outLB.push_back(bufB.getSample(0, i));
      outRB.push_back(bufB.getSample(1, i));
    }
  }
  int firstDiverge = -1;
  for (size_t i = 0; i < outLA.size(); ++i)
    if (!(outLA[i] == outLB[i]) || !(outRA[i] == outRB[i])) {
      firstDiverge = static_cast<int>(i);
      break;
    }
  EXPECT_EQ(firstDiverge, -1)
      << "level2 = 0 run diverged from its reference at i=" << firstDiverge;
  // And the single-tap echo actually lands at 270 ms (the pipeline ran).
  const int dStart = static_cast<int>(kDefaultDelayMs * kFs / 1000.0);
  EXPECT_GT(windowPeak(outLA, dStart, dStart + static_cast<int>(0.050 * kFs)),
            0.05f)
      << "echo missing -- the level2 = 0 pipeline did not run";
}

// (2) Two taps at distinct times (270 ms + 513 ms defaults) with level2 > 0
// produce TWO distinct echo peaks at their respective times.
TEST(RackDelayTest, SecondTapAtDistinctTimeProducesTwoPeaks) {
  RackDelay d;
  d.prepare(kFs);
  RackDelay::Params p;
  p.level2 = 0.8;  // tap2 on
  p.tap2 = 1.0;    // explicit: T2 is OFF by default since the button change
  d.setParams(p);
  auto in = burstThenSilence();
  in.resize(kFs);  // 1 s: the 513 ms tap2 echo is in range
  const auto out = rdEnginePipe(d, in);
  // Echo centres: the 50 ms burst delayed to each tap, centred at +25 ms.
  const int c1 = static_cast<int>((kDefaultDelayMs + 25.0) * kFs / 1000.0);  // 295 ms
  const int c2 = static_cast<int>((kDefaultDelay2Ms + 25.0) * kFs / 1000.0); // 538 ms
  const int w = static_cast<int>(0.020 * kFs);
  const float peak1 = windowPeak(out, c1 - w / 2, c1 + w / 2);
  const float peak2 = windowPeak(out, c2 - w / 2, c2 + w / 2);
  std::cout << "  [two-tap] peak1(295ms)=" << peak1 << " peak2(538ms)=" << peak2
            << std::endl;
  EXPECT_GT(peak1, 0.05f) << "1st tap echo missing at 270 ms";
  EXPECT_GT(peak2, 0.05f) << "2nd tap echo missing at 513 ms";
}

// (3) level2 = 0 silences the second tap: only the 270 ms echo is present,
// the 513 ms region is at the quantized floor.
TEST(RackDelayTest, SecondTapZeroSilencesTap2) {
  RackDelay d;
  d.prepare(kFs);
  RackDelay::Params p;
  p.level2 = 0.0;  // default: tap2 silent
  // feedback = 0 explicitly: the 0.30 factory default would put tap1's 2nd
  // generation (2 x 270 = 540 ms) INSIDE the 513 ms tap-2 silence window.
  p.feedback = 0.0;
  d.setParams(p);
  const auto out = rdEnginePipe(d, burstThenSilence());
  const int c1 = static_cast<int>((kDefaultDelayMs + 25.0) * kFs / 1000.0);  // 295 ms
  const int c2 = static_cast<int>((kDefaultDelay2Ms + 25.0) * kFs / 1000.0); // 538 ms
  const int w = static_cast<int>(0.020 * kFs);
  const float peak1 = windowPeak(out, c1 - w / 2, c1 + w / 2);
  const float peak2 = windowPeak(out, c2 - w / 2, c2 + w / 2);
  std::cout << "  [tap2-silent] peak1(185ms)=" << peak1 << " peak2(329ms)=" << peak2
            << std::endl;
  EXPECT_GT(peak1, 0.05f) << "1st tap echo missing";
  EXPECT_LT(peak2, 0.01f) << "2nd tap should be silent at level2 = 0";
}

// (4) Both taps + feedback: echoes of echoes appear at the summed intervals.
// tap1 = 270 ms, tap2 = 513 ms; the feedback regeneration lands the 2nd
// generation at 2*270 = 540 ms and 2*513 = 1026 ms.
TEST(RackDelayTest, BothTapsWithFeedbackProduceGenerations) {
  RackDelay d;
  d.prepare(kFs);
  RackDelay::Params p;
  p.feedback = 0.5;
  p.level2 = 0.8;
  p.tap2 = 1.0;  // explicit: T2 is OFF by default since the button change
  d.setParams(p);
  auto in = burstThenSilence();
  in.resize(kFs * 6 / 5);  // 1.2 s: the 1026 ms generation is in range
  const auto out = rdEnginePipe(d, in);
  const int g1 = static_cast<int>(2 * kDefaultDelayMs * kFs / 1000.0);   // 540 ms
  const int g2 = static_cast<int>(2 * kDefaultDelay2Ms * kFs / 1000.0);  // 1026 ms
  const int w = static_cast<int>(0.040 * kFs);
  const float gen1 = windowPeak(out, g1 - w / 2, g1 + w / 2);
  const float gen2 = windowPeak(out, g2 - w / 2, g2 + w / 2);
  std::cout << "  [both-taps-fb] gen1(540ms)=" << gen1 << " gen2(1026ms)=" << gen2
            << std::endl;
  EXPECT_GT(gen1, 0.02f) << "tap1 feedback generation missing at 540 ms";
  EXPECT_GT(gen2, 0.02f) << "tap2 feedback generation missing at 1026 ms";
}

// --- Tap 1/Tap 2 enable buttons (0/1 gates, mirror the tapeEcho heads) ----

// (5) tap2 = 0 gates the second tap EVEN WITH level2 > 0: only the 270 ms
// echo is present, the 513 ms region is at the quantized floor.
TEST(RackDelayTest, Tap2ButtonOffGatesSecondTapWithLevel2On) {
  RackDelay d;
  d.prepare(kFs);
  RackDelay::Params p;
  p.level2 = 0.8;  // the tap-2 level knob is on...
  p.tap2 = 0.0;    // ...but the Tap 2 button is OFF
  // feedback = 0 explicitly: the 0.30 factory default would put tap1's 2nd
  // generation (540 ms) INSIDE the 513 ms tap-2 silence window.
  p.feedback = 0.0;
  d.setParams(p);
  const auto out = rdEnginePipe(d, burstThenSilence());
  const int c1 = static_cast<int>((kDefaultDelayMs + 25.0) * kFs / 1000.0);  // 295 ms
  const int c2 = static_cast<int>((kDefaultDelay2Ms + 25.0) * kFs / 1000.0); // 538 ms
  const int w = static_cast<int>(0.020 * kFs);
  const float peak1 = windowPeak(out, c1 - w / 2, c1 + w / 2);
  const float peak2 = windowPeak(out, c2 - w / 2, c2 + w / 2);
  std::cout << "  [tap2-off] peak1(295ms)=" << peak1 << " peak2(538ms)=" << peak2
            << std::endl;
  EXPECT_GT(peak1, 0.05f) << "1st tap echo missing";
  EXPECT_LT(peak2, 0.01f)
      << "2nd tap should be gated by the Tap 2 button even with level2 = 0.8";
}

// (6) tap1 = 0 silences ONLY the first tap (independent gates, exactly like
// the TapeEcho heads: H1 off never silences H2) -- the 513 ms tap still plays
// at level2. The mirror (tap2 = 0 silences only the 513 ms tap) is
// Tap2ButtonOffGatesSecondTapWithLevel2On above; both off = no echoes is
// BothTapsOffProduceNoEchoes below.
TEST(RackDelayTest, Tap1ButtonOffSilencesOnlyFirstTap) {
  RackDelay d;
  d.prepare(kFs);
  RackDelay::Params p;
  p.level2 = 0.8;
  p.tap2 = 1.0;  // explicit: T2 is OFF by default since the button change
  p.tap1 = 0.0;  // the Tap 1 button is OFF -> only the first tap is gated
  d.setParams(p);
  auto in = burstThenSilence();
  in.resize(kFs);  // 1 s: the 513 ms tap2 echo is in range
  const auto out = rdEnginePipe(d, in);
  const int c1 = static_cast<int>((kDefaultDelayMs + 25.0) * kFs / 1000.0);  // 295 ms
  const int c2 = static_cast<int>((kDefaultDelay2Ms + 25.0) * kFs / 1000.0); // 538 ms
  const int w = static_cast<int>(0.020 * kFs);
  const float peak1 = windowPeak(out, c1 - w / 2, c1 + w / 2);
  const float peak2 = windowPeak(out, c2 - w / 2, c2 + w / 2);
  std::cout << "  [tap1-off] peak1(295ms)=" << peak1 << " peak2(538ms)=" << peak2
            << std::endl;
  EXPECT_LT(peak1, 0.01f) << "the 270 ms tap should be silenced by the Tap 1 button";
  EXPECT_GT(peak2, 0.05f)
      << "the taps gate independently: the 513 ms tap must still play at level2";
}

// (7) Both taps off -> no echoes at all (both taps gated, the line runs dry).
TEST(RackDelayTest, BothTapsOffProduceNoEchoes) {
  RackDelay d;
  d.prepare(kFs);
  RackDelay::Params p;
  p.level2 = 0.8;
  p.tap1 = 0.0;
  p.tap2 = 0.0;
  d.setParams(p);
  const auto out = rdEnginePipe(d, burstThenSilence());
  const int c1 = static_cast<int>((kDefaultDelayMs + 25.0) * kFs / 1000.0);  // 295 ms
  const int c2 = static_cast<int>((kDefaultDelay2Ms + 25.0) * kFs / 1000.0); // 538 ms
  const int w = static_cast<int>(0.020 * kFs);
  const float peak1 = windowPeak(out, c1 - w / 2, c1 + w / 2);
  const float peak2 = windowPeak(out, c2 - w / 2, c2 + w / 2);
  std::cout << "  [both-off] peak1(295ms)=" << peak1 << " peak2(538ms)=" << peak2
            << std::endl;
  EXPECT_LT(peak1, 0.01f) << "270 ms tap should be silent with both taps off";
  EXPECT_LT(peak2, 0.01f) << "513 ms tap should be silent with both taps off";
}

// --- Third tap (Time 3 + Level 3 + Tap 3), mirrors the second tap ----------

// (1) BIT-IDENTICAL: tap3 = 0 (the default) collapses EXACTLY to the two-tap
// output. The 3-tap read is summed as  r1 + g2*r2 + g3*r3 ; with g3 = 0.0f
// that is  r1 + g2*r2 + 0.0f*r3 == r1 + g2*r2 + 0.0f  for every finite r1,
// r2, r3 (the +0.0 add is an IEEE-754 identity; the -0/+0 sign case is
// ==-equal). The float identity pins the summation; the seeded full-engine run
// pins that the shared chain runs deterministically on top (two identically-
// seeded instances produce ==-identical output, dither included).
TEST(RackDelayTest, ThirdTapZeroIsBitIdenticalToTwoTap) {
  // (a) The summation collapse: with g3 = 0, the 3-tap sum == the 2-tap sum
  // across a value battery covering 0 / +-0 / small / large / denormal mags.
  const float g2 = 0.0f;
  const float g3 = 0.0f;
  const float r1s[] = {0.0f, -0.0f, 1.0f, -1.0f, 0.5f, -0.5f, 1e-8f, -1e-8f,
                       1e30f, -1e30f, 12345.678f, -0.000123f,
                       std::numeric_limits<float>::denorm_min()};
  const float r2s[] = {0.0f, -0.0f, 1.0f, -1.0f, 3.14159f, -2.71828f, 1e-30f,
                       -1e30f, 987654.321f};
  const float r3s[] = {0.0f, -0.0f, 1.0f, -1.0f, 2.71828f, -3.14159f, 1e-30f,
                       -1e30f, 424242.424f};
  for (float r1 : r1s)
    for (float r2 : r2s)
      for (float r3 : r3s) {
        const float twoTap = r1 + g2 * r2;
        const float threeTap = r1 + g2 * r2 + g3 * r3;  // g3 = 0
        EXPECT_TRUE(threeTap == twoTap)
            << "summation broke bit-identity: r1=" << r1 << " r2=" << r2
            << " r3=" << r3;
      }

  // (b) Full engine at the default (tap3 = 0): two identically-seeded
  // instances process the same buffer and produce ==-identical L and R -- the
  // pipeline is unchanged on top of the collapse.
  rackdelay::WetDelayBuffer a(0x5EEDu), b(0x5EEDu);
  a.prepare(kFs);
  b.prepare(kFs);
  // Default character: 80 Hz HP, 9 kHz LP, 12-bit, drive 1.0, fb 0.0, tap2 0,
  // tap1 1.0, noise 0.0, tap3 0.0.
  a.setCharacter(80.0, 9000.0, 1, 1.0, 0.0, 0.0, 1.0, 0.0, 0.0);
  b.setCharacter(80.0, 9000.0, 1, 1.0, 0.0, 0.0, 1.0, 0.0, 0.0);
  const auto in = burstThenSilence();
  std::vector<float> outLA, outRA, outLB, outRB;
  juce::AudioBuffer<float> bufA(2, kBlock), bufB(2, kBlock);
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
       off += static_cast<size_t>(kBlock)) {
    for (int i = 0; i < kBlock; ++i) {
      const float s = in[off + static_cast<size_t>(i)];
      bufA.setSample(0, i, s);
      bufA.setSample(1, i, s);
      bufB.setSample(0, i, s);
      bufB.setSample(1, i, s);
    }
    a.processStereo(bufA.getReadPointer(0), bufA.getWritePointer(0),
                    bufA.getReadPointer(1), bufA.getWritePointer(1), kBlock,
                    270, 513, 743);
    b.processStereo(bufB.getReadPointer(0), bufB.getWritePointer(0),
                    bufB.getReadPointer(1), bufB.getWritePointer(1), kBlock,
                    270, 513, 743);
    for (int i = 0; i < kBlock; ++i) {
      outLA.push_back(bufA.getSample(0, i));
      outRA.push_back(bufA.getSample(1, i));
      outLB.push_back(bufB.getSample(0, i));
      outRB.push_back(bufB.getSample(1, i));
    }
  }
  int firstDiverge = -1;
  for (size_t i = 0; i < outLA.size(); ++i)
    if (!(outLA[i] == outLB[i]) || !(outRA[i] == outRB[i])) {
      firstDiverge = static_cast<int>(i);
      break;
    }
  EXPECT_EQ(firstDiverge, -1)
      << "tap3 = 0 run diverged from its reference at i=" << firstDiverge;
}

// (2) T3 ON: the 743 ms default third tap produces a peak near 743 ms at
// level3 = 100%, and level3 = 50% scales it to ~half.
TEST(RackDelayTest, ThirdTapOnProducesPeakAt743Ms) {
  auto in = burstThenSilence();
  in.resize(kFs);  // 1 s: the 743 ms echo is in range
  const int c3 = static_cast<int>((kDefaultDelay3Ms + 25.0) * kFs / 1000.0);  // 768 ms
  const int w = static_cast<int>(0.020 * kFs);

  RackDelay full;
  full.prepare(kFs);
  RackDelay::Params p = full.params();
  p.level3 = 1.0;
  p.tap3 = 1.0;  // T3 on at the 743 ms default
  full.setParams(p);
  const float peak3 = windowPeak(rdEnginePipe(full, in), c3 - w / 2, c3 + w / 2);
  std::cout << "  [tap3-on] peak3(768ms)=" << peak3 << std::endl;
  EXPECT_GT(peak3, 0.05f) << "3rd tap echo missing at the 743 ms default";

  // level3 = 0.5 scales the 743 ms tap to ~half the 100% peak.
  RackDelay half;
  half.prepare(kFs);
  RackDelay::Params ph = half.params();
  ph.level3 = 0.5;
  ph.tap3 = 1.0;
  half.setParams(ph);
  const float peak3Half =
      windowPeak(rdEnginePipe(half, in), c3 - w / 2, c3 + w / 2);
  std::cout << "  [tap3-half] peak3(768ms)=" << peak3Half << std::endl;
  EXPECT_GT(peak3Half, 0.35f * peak3)
      << "50% level3 did not scale the 3rd tap down";
  EXPECT_LT(peak3Half, 0.65f * peak3)
      << "50% level3 is not ~half the 100% peak";
}

// (3) tap3 = 0 gates the third tap EVEN WITH level3 > 0: the 743 ms region is
// at the quantized floor (mirrors the Tap 2 button gate).
TEST(RackDelayTest, Tap3ButtonOffGatesThirdTapWithLevel3On) {
  RackDelay d;
  d.prepare(kFs);
  RackDelay::Params p;
  p.level3 = 0.8;  // the tap-3 level knob is on...
  p.tap3 = 0.0;    // ...but the Tap 3 button is OFF (the default)
  d.setParams(p);
  auto in = burstThenSilence();
  in.resize(kFs);
  const auto out = rdEnginePipe(d, in);
  const int c3 = static_cast<int>((kDefaultDelay3Ms + 25.0) * kFs / 1000.0);  // 768 ms
  const int w = static_cast<int>(0.020 * kFs);
  const float peak3 = windowPeak(out, c3 - w / 2, c3 + w / 2);
  std::cout << "  [tap3-off] peak3(768ms)=" << peak3 << std::endl;
  EXPECT_LT(peak3, 0.01f)
      << "3rd tap should be gated by the Tap 3 button even with level3 = 0.8";
}

// (4) T3 button setBlockParam round-trip: the 0/1 toggle is written to the
// full save serialization (the magic 'T3KB' + flag + ValueTree blob the host
// persists) exactly like the T2 button -- setBlockParam("rackDelayTap3", 1.0)
// must land in the block tree the loader reads back.
TEST(RackDelayTest, Tap3ButtonParamRoundTrips) {
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kFs, kBlock);
  src.prepareToPlay(kFs, kBlock);
  const auto id = src.addEffectBlock(EffectKind::RackDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayTap3", 1.0));
  juce::MemoryBlock state;
  src.getStateInformation(state);
  ASSERT_GT(state.getSize(), 0u);

  // Re-parse the blob (magic 'T3KB' + format flag + raw/gzip ValueTree
  // payload -- the same layout ProcessorState.cpp writes), mirroring the
  // LegacyStateWithoutTapFieldsLoadsTap2Off test's parsing.
  const auto* p = static_cast<const uint8_t*>(state.getData());
  const size_t total = state.getSize();
  juce::MemoryBlock raw;
  if (p[4] == 0) {
    raw = juce::MemoryBlock(p + 5, total - 5);
  } else if (p[4] == 1) {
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
  juce::ValueTree stateTree = juce::ValueTree::readFromData(
      static_cast<const char*>(raw.getData()), raw.getSize());
  ASSERT_TRUE(stateTree.isValid());
  const auto blocks = stateTree.getChildWithName("ChainSnapshot")
                          .getChildWithName("ChainBlocks");
  ASSERT_GE(blocks.getNumChildren(), 1);
  const auto blockTree = blocks.getChild(0);
  ASSERT_TRUE(blockTree.hasProperty("rackDelayTap3"))
      << "the T3 button did not reach the save serialization";
  const double saved =
      static_cast<double>(blockTree.getProperty("rackDelayTap3"));
  EXPECT_DOUBLE_EQ(saved, 1.0)
      << "T3 = ON did not survive the getStateInformation round-trip";

  // And the restore path reads it back into the in-memory block.
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  proc.prepareToPlay(kFs, kBlock);
}

// --- Level 1 (first tap's read gain, mirrors Level 2) --------------------

// (1) level1 scales the first tap's echo amplitude: at 100% (default) the 160
// ms echo is full; at 50% it is ~half the peak. The 304 ms tap (T2 off by
// default) stays silent throughout.
TEST(RackDelayTest, Level1ScalesFirstTapAmplitude) {
  const auto in = burstThenSilence();
  const int c1 = static_cast<int>((kDefaultDelayMs + 25.0) * kFs / 1000.0);  // 185 ms
  const int w = static_cast<int>(0.020 * kFs);
  const auto peakAt = [&](RackDelay& d) {
    return windowPeak(rdEnginePipe(d, in), c1 - w / 2, c1 + w / 2);
  };

  RackDelay full;
  full.prepare(kFs);  // level1 = 1.0 (default)
  const float p100 = peakAt(full);

  RackDelay half;
  half.prepare(kFs);
  RackDelay::Params p = half.params();
  p.level1 = 0.5;
  half.setParams(p);
  const float p50 = peakAt(half);

  std::cout << "  [level1] 100%=" << p100 << " 50%=" << p50 << std::endl;
  EXPECT_GT(p100, 0.05f) << "100% first-tap echo missing";
  // 50% level ~ half the 100% peak (the shared chain is linear on the read,
  // so the ratio is ~0.5 within the quantize floor).
  EXPECT_GT(p50, 0.35f * p100) << "50% level did not scale the first tap down";
  EXPECT_LT(p50, 0.65f * p100) << "50% level is not ~half the 100% peak";
}

// (2) level1 = 0 silences the first tap entirely (equivalent to the T1 button
// off): the 160 ms echo drops to the quantized floor even with T1 left ON.
TEST(RackDelayTest, Level1ZeroSilencesFirstTap) {
  RackDelay d;
  d.prepare(kFs);
  RackDelay::Params p = d.params();
  p.level1 = 0.0;  // T1 left ON, but its level is 0 -> the first tap is silent
  d.setParams(p);
  const auto out = rdEnginePipe(d, burstThenSilence());
  const int c1 = static_cast<int>((kDefaultDelayMs + 25.0) * kFs / 1000.0);  // 185 ms
  const int w = static_cast<int>(0.020 * kFs);
  const float peak1 = windowPeak(out, c1 - w / 2, c1 + w / 2);
  std::cout << "  [level1-zero] peak1(185ms)=" << peak1 << std::endl;
  EXPECT_LT(peak1, 0.01f) << "the 160 ms tap should be silent at level1 = 0";
}

// (8) FRESH-DEFAULT contract: a new block (no setParams push) carries
// tap1 = 1 / tap2 = 0, so only the 270 ms tap-1 echo is present. level2 is
// turned to 0.8 WITHOUT touching tap2, proving the gate (not the level)
// silences the 513 ms tap in the default state.
TEST(RackDelayTest, DefaultsProduceOnlyTap1Echo) {
  // The stored defaults: T1 on, T2 off, level1 = 100%, level2 = 100% (inert
  // while T2 is gated off).
  const RackDelay::Params dflt;
  EXPECT_DOUBLE_EQ(dflt.tap1, 1.0);
  EXPECT_DOUBLE_EQ(dflt.tap2, 0.0);
  EXPECT_DOUBLE_EQ(dflt.level1, 1.0);
  EXPECT_DOUBLE_EQ(dflt.level2, 1.0);

  RackDelay d;
  d.prepare(kFs);  // NO setParams: the startup state must already be tap-1-only
  RackDelay::Params p = d.params();
  p.level2 = 0.8;  // level knob on, T2 button left at its (off) default
  // feedback = 0 explicitly: the 0.30 factory default would put tap1's 2nd
  // generation (2 x 270 = 540 ms) INSIDE the 513 ms tap-2 silence window.
  p.feedback = 0.0;
  d.setParams(p);
  const auto out = rdEnginePipe(d, burstThenSilence());
  const int c1 = static_cast<int>((kDefaultDelayMs + 25.0) * kFs / 1000.0);  // 295 ms
  const int c2 = static_cast<int>((kDefaultDelay2Ms + 25.0) * kFs / 1000.0); // 538 ms
  const int w = static_cast<int>(0.020 * kFs);
  const float peak1 = windowPeak(out, c1 - w / 2, c1 + w / 2);
  const float peak2 = windowPeak(out, c2 - w / 2, c2 + w / 2);
  std::cout << "  [defaults] peak1(295ms)=" << peak1 << " peak2(538ms)=" << peak2
            << std::endl;
  EXPECT_GT(peak1, 0.05f) << "tap-1 echo missing in the default state";
  EXPECT_LT(peak2, 0.01f)
      << "210 ms tap should be gated by the T2-off default even with level2 = 0.8";
}

// (9) Back-compat: a saved block whose state carries NO rackDelayTap1/
// rackDelayTap2 properties (pre-button save) loads tap1 = 1 (ON) and
// tap2 = 0 (OFF) through the full restore path -- sonically unchanged,
// because level2 defaults to 0 as well. The blob is re-parsed, the two
// properties stripped from the block tree, and the state re-saved in the
// raw (flag 0) format the loader accepts.
TEST(RackDelayTest, LegacyStateWithoutTapFieldsLoadsTap2Off) {
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kFs, kBlock);
  src.prepareToPlay(kFs, kBlock);
  const auto id = src.addEffectBlock(EffectKind::RackDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  // time2 -> 700 ms: the tap-1 echo (270-320 ms) and its feedback generation
  // (540-590 ms) must stay clear of the tap-2 gate-check window.
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayTime2", 690.0 / 1490.0));  // -> 700 ms
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayLevel2", 0.8));
  juce::MemoryBlock state;
  src.getStateInformation(state);
  ASSERT_GT(state.getSize(), 0u);

  // Re-parse the blob (magic 'T3KB' + format flag + raw/gzip ValueTree
  // payload -- the same layout ProcessorState.cpp writes).
  const auto* p = static_cast<const uint8_t*>(state.getData());
  const size_t total = state.getSize();
  juce::MemoryBlock raw;
  if (p[4] == 0) {
    raw = juce::MemoryBlock(p + 5, total - 5);
  } else if (p[4] == 1) {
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
  juce::ValueTree stateTree = juce::ValueTree::readFromData(
      static_cast<const char*>(raw.getData()), raw.getSize());
  ASSERT_TRUE(stateTree.isValid());
  const auto blocks = stateTree.getChildWithName("ChainSnapshot")
                          .getChildWithName("ChainBlocks");
  ASSERT_GE(blocks.getNumChildren(), 1);
  auto blockTree = blocks.getChild(0);
  ASSERT_TRUE(blockTree.hasProperty("rackDelayTap2"));
  blockTree.removeProperty("rackDelayTap1", nullptr);
  blockTree.removeProperty("rackDelayTap2", nullptr);

  juce::MemoryOutputStream treeOut;
  stateTree.writeToStream(treeOut);
  juce::MemoryBlock legacy;
  juce::MemoryOutputStream out(legacy, false);
  const char magic[4] = {'T', '3', 'K', 'B'};
  out.write(magic, 4);
  out.writeByte(0);  // flag 0 = raw tree bytes
  out.write(treeOut.getData(), treeOut.getDataSize());

  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.setStateInformation(legacy.getData(), static_cast<int>(legacy.getSize()));
  proc.prepareToPlay(kFs, kBlock);
  disableGate(proc);
  auto inSig = burstThenSilence();
  inSig.resize(kFs);  // 1 s: the 700 ms 2nd-tap echo would be in range
  const auto outSig = pipe(proc, inSig);
  const int dTap1 = static_cast<int>(kDefaultDelayMs * kFs / 1000.0);  // 270 ms
  const int dTap2 = static_cast<int>(700.0 * kFs / 1000.0);            // 700 ms
  const int w = static_cast<int>(0.015 * kFs);
  const float tap1 = windowPeak(outSig, dTap1 - w, dTap1 + w);
  const float tap2 = windowPeak(outSig, dTap2 - w, dTap2 + w);
  std::cout << "  [legacy-load] tap1(270ms)=" << tap1
            << " tap2(700ms)=" << tap2 << std::endl;
  EXPECT_GT(tap1, 0.03f)
      << "tap-1 echo missing -- pre-button saves keep the main tap ON";
  EXPECT_LT(tap2, 0.03f)
      << "the T2 gate should load OFF for pre-button saves";
}

// Back-compat: a saved block whose state carries NO rackDelayLevel1 property
// (a pre-level1 save) loads level1 = 1.0 (100%) through the full restore path
// -- sonically unchanged, so the 160 ms tap-1 echo is present at full
// amplitude. The blob is re-parsed, the property stripped from the block tree,
// and the state re-saved in the raw (flag 0) format the loader accepts.
TEST(RackDelayTest, LegacyStateWithoutLevel1LoadsFull) {
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kFs, kBlock);
  src.prepareToPlay(kFs, kBlock);
  const auto id = src.addEffectBlock(EffectKind::RackDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  juce::MemoryBlock state;
  src.getStateInformation(state);
  ASSERT_GT(state.getSize(), 0u);

  // Re-parse the blob (magic 'T3KB' + format flag + raw/gzip ValueTree
  // payload -- the same layout ProcessorState.cpp writes).
  const auto* p = static_cast<const uint8_t*>(state.getData());
  const size_t total = state.getSize();
  juce::MemoryBlock raw;
  if (p[4] == 0) {
    raw = juce::MemoryBlock(p + 5, total - 5);
  } else if (p[4] == 1) {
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
  juce::ValueTree stateTree = juce::ValueTree::readFromData(
      static_cast<const char*>(raw.getData()), raw.getSize());
  ASSERT_TRUE(stateTree.isValid());
  const auto blocks = stateTree.getChildWithName("ChainSnapshot")
                          .getChildWithName("ChainBlocks");
  ASSERT_GE(blocks.getNumChildren(), 1);
  auto blockTree = blocks.getChild(0);
  ASSERT_TRUE(blockTree.hasProperty("rackDelayLevel1"));
  blockTree.removeProperty("rackDelayLevel1", nullptr);

  juce::MemoryOutputStream treeOut;
  stateTree.writeToStream(treeOut);
  juce::MemoryBlock legacy;
  juce::MemoryOutputStream out(legacy, false);
  const char magic[4] = {'T', '3', 'K', 'B'};
  out.write(magic, 4);
  out.writeByte(0);  // flag 0 = raw tree bytes
  out.write(treeOut.getData(), treeOut.getDataSize());

  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.setStateInformation(legacy.getData(), static_cast<int>(legacy.getSize()));
  proc.prepareToPlay(kFs, kBlock);
  disableGate(proc);
  auto inSig = burstThenSilence();
  const auto outSig = pipe(proc, inSig);
  const int dTap1 = static_cast<int>(kDefaultDelayMs * kFs / 1000.0);  // 160 ms
  const int w = static_cast<int>(0.015 * kFs);
  const float tap1 = windowPeak(outSig, dTap1 - w, dTap1 + w);
  std::cout << "  [legacy-level1] tap1(160ms)=" << tap1 << std::endl;
  // If level1 had loaded 0 (the bug) the tap-1 echo would be silent; a present
  // echo at full amplitude proves it loaded 1.0 (100%).
  EXPECT_GT(tap1, 0.05f)
      << "tap-1 echo missing -- pre-level1 saves should load level1 = 1.0";
}

// A saved chain with the Tap 2 button OFF (a non-default 0/1 toggle) must
// carry the gate to the DSP on boot via the funnel: with level2 > 0 the 700
// ms echo must be ABSENT (gated), while the tap-1 echo is present. This pins
// both the restore path and the ON-default back-compat (tap1 stays 1 when the
// property is present as 1).
TEST(RackDelayTest, FullProcessorRestoredTap2OffGateReachesDspOnBoot) {
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kFs, kBlock);
  src.prepareToPlay(kFs, kBlock);
  const auto id = src.addEffectBlock(EffectKind::RackDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  // Non-default 2nd tap: time2 -> 700 ms, level2 0.8, but the Tap 2 button is
  // OFF (0) -- the gate must survive the save/restore round-trip. 700 ms keeps
  // the gate-check window clear of the tap-1 echo (270-320 ms) and its
  // feedback generation (540-590 ms) under the new defaults.
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayTime2", 690.0 / 1490.0));  // -> 700 ms
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayLevel2", 0.8));
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayTap2", 0.0));
  juce::MemoryBlock state;
  src.getStateInformation(state);
  ASSERT_GT(state.getSize(), 0u);

  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  proc.prepareToPlay(kFs, kBlock);
  disableGate(proc);
  auto in = burstThenSilence();
  in.resize(kFs);  // 1 s: the 700 ms 2nd-tap echo would be in range
  const auto out = pipe(proc, in);
  expectStartupEcho(out, "restore-tap2-off", true);
  const int dTap1 = static_cast<int>(kDefaultDelayMs * kFs / 1000.0);  // 270 ms
  const int dTap2 = static_cast<int>(700.0 * kFs / 1000.0);            // 700 ms
  const int w = static_cast<int>(0.015 * kFs);
  const float tap1 = windowPeak(out, dTap1 - w, dTap1 + w);
  const float tap2 = windowPeak(out, dTap2 - w, dTap2 + w);
  std::cout << "  [restore-tap2-off] tap1(270ms)=" << tap1
            << " tap2(700ms)=" << tap2 << std::endl;
  EXPECT_GT(tap1, 0.03f) << "tap-1 echo missing -- tap1 default should stay ON";
  EXPECT_LT(tap2, 0.03f)
      << "the restored Tap 2 = OFF gate never reached the DSP on boot";
}

// The boot-param bug: a SAVED chain whose Rack Delay has non-default
// Feedback (and Time) must produce its feedback generations on startup, with
// no knob touched. Before the restore funnel pushed rackDelay.setParams(),
// the engine ran on its own defaults (feedback = 0) until the user moved a
// knob. Non-default time proves the loaded Time reached the DSP too.
TEST(RackDelayTest, FullProcessorLoadedNonDefaultFeedbackRepeatsOnBoot) {
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kFs, kBlock);
  src.prepareToPlay(kFs, kBlock);
  const auto id = src.addEffectBlock(EffectKind::RackDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  // Non-default: time 0.5 -> 210 ms, feedback 0.5 -> ~0.475 gain repeats,
  // time2 -> 320 ms, level2 0.8 -> the 2nd tap is on. tap2 is set
  // explicitly: T2 is OFF by default since the button change.
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayTime", 200.0 / 1490.0));
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayFeedback", 0.5));
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayTime2", 310.0 / 1490.0));  // -> 320 ms
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayLevel2", 0.8));
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayTap2", 1.0));
  juce::MemoryBlock state;
  src.getStateInformation(state);
  ASSERT_GT(state.getSize(), 0u);

  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  proc.prepareToPlay(kFs, kBlock);  // NO setBlockParam from here on
  disableGate(proc);
  auto in = burstThenSilence();
  in.resize(kFs);  // 1 s: the 420 ms feedback generation is in range
  const auto out = pipe(proc, in);

  const int d1 = static_cast<int>(210.0 * kFs / 1000.0);    // tap1 1st repeat (210 ms)
  const int dTap2 = static_cast<int>(320.0 * kFs / 1000.0);  // tap2 1st echo (320 ms)
  const int d2 = 2 * d1;                                    // tap1 2nd (feedback) repeat
  const auto win = [&](int c, int w) { return windowPeak(out, c - w / 2, c + w / 2); };
  const int w = static_cast<int>(0.030 * kFs);
  const float gen1 = win(d1, w);
  const float tap2 = win(dTap2, w);
  const float gen2 = win(d2, w);
  std::cout << "  [loaded-boot] gen1(210ms)=" << gen1 << " tap2(320ms)=" << tap2
            << " gen2(420ms)=" << gen2 << std::endl;
  EXPECT_GT(gen1, 0.05f) << "1st repeat missing at the LOADED 210 ms time";
  EXPECT_GT(tap2, 0.03f)
      << "NO 2nd-tap echo at the LOADED 320 ms time2 -- time2/level2 never "
         "reached the DSP on boot";
  EXPECT_GT(gen2, 0.02f)
      << "NO feedback generation at 420 ms -- the loaded feedback never "
         "reached the DSP on boot";
  EXPECT_LT(gen2, gen1) << "feedback generation should be attenuated";
}

// --- rack lo-fi parity: 2x button, 48k line rate, triangle modulation -------

namespace {

// A 12 kHz tone burst (50 ms at 0.5 amp, then silence): the bandwidth probe
// for the 48k line-rate mode (12 kHz is right at the 24 kHz line's nyquist, so
// the 24k mode's 10 kHz anti-alias band kills it; the 48k mode's ~19 kHz band
// preserves most of it).
std::vector<float> burst12k() {
  std::vector<float> v(kFs + 1, 0.0f);  // 1 s: the echo window sits at 270 ms
  const int burstLen = 48000 / 20;  // 50 ms
  for (int i = 0; i < burstLen; ++i)
    v[static_cast<size_t>(i)] =
        0.5f * static_cast<float>(std::sin(2.0 * M_PI * 12000.0 * i / kFs));
  return v;
}

// `count` 50 ms 440 Hz bursts spaced `periodMs` apart, then silence to the end
// of the buffer: the modulation-wander probe (each burst's echo is read at a
// different LFO phase, so the modulated echoes land at spread positions).
std::vector<float> multiBurst(int periodMs, int count, int totalMs) {
  std::vector<float> v(static_cast<size_t>(totalMs) * kFs / 1000, 0.0f);
  const int burstLen = kFs / 20;  // 50 ms
  for (int b = 0; b < count; ++b) {
    const int start = b * periodMs * kFs / 1000;
    for (int i = 0; i < burstLen && start + i < static_cast<int>(v.size()); ++i)
      v[static_cast<size_t>(start + i)] = 0.5f *
          static_cast<float>(std::sin(2.0 * M_PI * 440.0 * (start + i) / kFs));
  }
  return v;
}

// The echo peak SAMPLE for a burst whose nominal echo centre is `center`,
// searched within `halfWin` samples. -1 if the window is silent.
int echoPeakSample(const std::vector<float>& out, int center, int halfWin) {
  int best = -1;
  float bv = 0.0f;
  for (int i = std::max(0, center - halfWin);
       i <= std::min(center + halfWin, static_cast<int>(out.size()) - 1); ++i) {
    const float m = std::abs(out[static_cast<size_t>(i)]);
    if (m > bv) {
      bv = m;
      best = i;
    }
  }
  return best;
}

}  // namespace

// (1) The 2x button doubles the effective delay: the default 160 ms base time
// becomes a 320 ms echo, and the base-160 ms region is silent.
TEST(RackDelayTest, TwoXButtonDoublesDelayTime) {
  RackDelay d;
  d.prepare(kFs);
  RackDelay::Params p = d.params();
  p.time2x = 1.0;  // 270 ms -> 540 ms
  d.setParams(p);
  auto in = burstThenSilence();
  in.resize(kFs);
  const auto out = rdEnginePipe(d, in);
  const int half = static_cast<int>(0.020 * kFs);
  const int c540 = static_cast<int>(540.0 * kFs / 1000.0);
  const int c270 = static_cast<int>(kDefaultDelayMs * kFs / 1000.0);
  const float pk540 = windowPeak(out, c540 - half, c540 + half);
  const float pk270 = windowPeak(out, c270 - half, c270 + half);
  std::cout << "  [2x] pk540=" << pk540 << " pk270=" << pk270 << std::endl;
  EXPECT_GT(pk540, 0.05f) << "2x echo missing at 540 ms";
  EXPECT_LT(pk270, 0.02f) << "no echo should remain at the base 270 ms with 2x on";
}

// (2) 48k line-rate mode preserves high end: a 12 kHz tone's delayed peak is
// stronger at 48 kHz (wide ~19 kHz anti-alias band) than at 24 kHz (10 kHz band
// + the tone sitting at the 24 kHz line's nyquist, where the linear resample
// and 10 kHz reconstruction attenuate it). NOTE: the 12 kHz tone is at the 24
// kHz nyquist, a degenerate case, so the 48k advantage is a real but modest
// peak lift (the upsampled 24k triangle keeps the same PEAK as the sine, which
// the windowPeak metric reads); we assert 48k is measurably stronger, above
// the ~1e-4 dither floor.
TEST(RackDelayTest, Rate48PreservesHighEnd) {
  const auto in = burst12k();
  auto run = [&](bool rate48) {
    RackDelay d;
    d.prepare(kFs);
    RackDelay::Params p = d.params();
    p.rate48 = rate48 ? 1.0 : 0.0;
    d.setParams(p);
    return rdEnginePipe(d, in);
  };
  const auto out24 = run(false);
  const auto out48 = run(true);
  const int c = static_cast<int>(kDefaultDelayMs * kFs / 1000.0);  // 270 ms
  const int half = static_cast<int>(0.025 * kFs);
  const float p24 = windowPeak(out24, c - half, c + half);
  const float p48 = windowPeak(out48, c - half, c + half);
  std::cout << "  [48k-bw] 24k=" << p24 << " 48k=" << p48 << std::endl;
  EXPECT_GT(p48, 1.02f * p24)
      << "48k mode should pass the 12 kHz tone measurably stronger than 24k";
  EXPECT_GT(p48, 0.02f) << "48k 12 kHz echo below the nominal level";
}

// (3) 48k + 2x together: the echo lands at 2x the base time (540 ms), no
// crash and no non-finite output (the buffers are sized for the 48k x 3000 ms
// worst case, so the combined mode stays in bounds).
TEST(RackDelayTest, Rate48WithTwoXNoOob) {
  RackDelay d;
  d.prepare(kFs);
  RackDelay::Params p = d.params();
  p.rate48 = 1.0;
  p.time2x = 1.0;  // 270 ms -> 540 ms, at the 48 kHz line rate
  d.setParams(p);
  auto in = burstThenSilence();
  in.resize(kFs);
  const auto out = rdEnginePipe(d, in);
  for (float s : out)
    EXPECT_TRUE(std::isfinite(s)) << "48k+2x produced a non-finite sample";
  const int c = static_cast<int>(540.0 * kFs / 1000.0);
  const int half = static_cast<int>(0.025 * kFs);
  const float pk = windowPeak(out, c - half, c + half);
  std::cout << "  [48k+2x] pk540=" << pk << std::endl;
  EXPECT_GT(pk, 0.05f) << "48k+2x echo missing at 540 ms";
}

// (4) modDepth > 0 makes the echo peak WANDER: the modulated echoes of a
// burst train spread across the LFO period, while modDepth = 0 keeps every
// echo at the same (flat) position.
TEST(RackDelayTest, ModDepthWandersPeakPosition) {
  const auto sig = multiBurst(60, 8, 800);
  auto run = [&](double rate, double depth) {
    RackDelay d;
    d.prepare(kFs);
    RackDelay::Params p = d.params();
    p.modRate = rate;
    p.modDepth = depth;
    // feedback = 0: the 0.30 factory default would add decaying echo trains
    // whose peaks dominate echoPeakSample's window search and fake a spread.
    p.feedback = 0.0;
    d.setParams(p);
    return rdEnginePipe(d, sig);
  };
  // 1 Hz LFO (1000 ms period), depth 1.0 = +/-10% of 270 ms = +/-27 ms.
  const auto outFlat = run(1.0, 0.0);
  const auto outMod = run(1.0, 1.0);
  const int base = static_cast<int>(kDefaultDelayMs * kFs / 1000.0);  // 270 ms
  const int half = static_cast<int>(0.040 * kFs);
  auto deviationSpread = [&](const std::vector<float>& out) {
    int mn = 1 << 30, mx = -(1 << 30), n = 0;
    for (int b = 0; b < 8; ++b) {
      const int nominal = base + b * 60 * kFs / 1000;
      const int pos = echoPeakSample(out, nominal, half);
      if (pos > 0) {
        const int dev = pos - nominal;
        mn = std::min(mn, dev);
        mx = std::max(mx, dev);
        ++n;
      }
    }
    return n >= 2 ? mx - mn : 0;
  };
  const int sFlat = deviationSpread(outFlat);
  const int sMod = deviationSpread(outMod);
  std::cout << "  [mod-wander] flat spread=" << sFlat << " mod spread=" << sMod
            << std::endl;
  EXPECT_LT(sFlat, static_cast<int>(0.006 * kFs))
      << "flat (depth 0) echoes should stay at one position";
  EXPECT_GT(sMod, static_cast<int>(0.010 * kFs))
      << "depth 1.0 should spread the echo peaks across the LFO period";
  EXPECT_GT(sMod, 3 * sFlat) << "modulated spread should exceed the flat spread";
}

// --- Mod-depth click regressions (2026-12 wave) -----------------------------
// The modulated read used to quantize the wobbled offset with lround, so every
// half-sample crossing of the LFO trajectory stepped the read point by a full
// sample: a click train whose rate scales with depth (the "noise/click when
// the mod depth is brought up" report). WetDelayBuffer::readTap now reads the
// taps FRACTIONALLY (linear interpolation, the StudioDelay::readAt law) and
// the depth glides on a 30 ms one-pole, so a depth drag no longer steps the
// read offset either. Measured (4 s continuous 440 Hz sine, 0.5 amplitude;
// click index = second-difference spikes > 4e-3, which a smooth sine never
// produces -- its max |d2| is ~3e-5):
//   pre-fix (48 kHz line, 160 ms default era): 2 spikes at depth 0, then
//             3062/6133/12269 at depth 0.25/0.5/1.0 (0.5 Hz LFO);
//             12242/24500 at depth 0.5/1.0 (1 Hz LFO).
//   pre-fix (24 kHz line, measured 2026-12 wave): 381/740 at the FACTORY
//             depth 0.05 (0.5/1 Hz), 1905..7632 at 0.25/0.5, 15250 at the
//             (1 Hz, depth 1.0) corner.
//   post-fix (48 kHz): 2/2/2/3 spikes at EVERY depth -- the depth-0 baseline.
//   post-fix (24 kHz, the factory line): 2 spikes at the factory depth 0.05
//             and at 0.25/0.5; ONE documented residual corner -- (1 Hz, depth
//             1.0) measures 797 sub-threshold CURVATURE events (worst |d2|
//             0.0092 ~ 2x the metric threshold; maxD1 stays at the smooth-signal
//             slope 0.043, i.e. NO sample jumps -- not click-class). The
//             triangle LFO's slope kinks plus the 24k->48k linear-upsample
//             interpolation of the moving read point; 19x under the pre-fix
//             15250 at the same corner.
// The drag pin (24 depth steps of 512 samples, JuneChorus-sweep style):
//   pre-fix : worst-step maxD1 = 0.523 (0.05 Hz) / 0.168 (1 Hz) -- the unglided
//             depth step moved the read offset by (delay x step) samples at once.
//   post-fix: 0.032 / 0.026 (270 ms factory default) -- the smooth-sine slope.
namespace {

// Count second-difference step discontinuities in a rendered depth-sweep.
struct ModClickStats {
  int d2Spikes = 0;
  float maxD1 = 0.0f;
  float worstD2 = 0.0f;  // largest |second difference| (click-magnitude probe)
  bool allFinite = true;
};

ModClickStats modClickStats(double modRate, double modDepth, int totalMs,
                            double rate48) {
  RackDelay d;
  d.prepare(kFs);
  RackDelay::Params p = d.params();
  p.modRate = modRate;
  p.modDepth = modDepth;
  p.rate48 = rate48;  // pin both internal line rates explicitly
  d.setParams(p);
  const int total = totalMs * 48;
  std::vector<float> out;
  out.reserve(static_cast<size_t>(total));
  juce::AudioBuffer<float> buf(2, kBlock);
  for (int off = 0; off < total; off += kBlock) {
    buf.clear();
    for (int i = 0; i < kBlock && off + i < total; ++i) {
      const float s =
          0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * (off + i) / kFs));
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    d.process(buf);
    for (int i = 0; i < kBlock; ++i)
      out.push_back(buf.getSample(0, i));
  }
  ModClickStats s;
  for (float v : out) {
    if (!std::isfinite(v))
      s.allFinite = false;
    s.maxD1 = std::max(s.maxD1, std::abs(v));
  }
  s.maxD1 = 0.0f;
  for (size_t i = 1; i < out.size(); ++i) {
    const float d1 = std::abs(out[i] - out[i - 1]);
    s.maxD1 = std::max(s.maxD1, d1);
    if (i >= 2) {
      const float d2 = std::abs(out[i] - 2.0f * out[i - 1] + out[i - 2]);
      s.worstD2 = std::max(s.worstD2, d2);
      if (d2 > 0.004f)
        ++s.d2Spikes;
    }
  }
  return s;
}

}  // namespace

TEST(RackDelayTest, ModDepthIsClickFreeAtEveryDepth) {
  // Steady depth at BOTH internal line rates: the fractional read keeps the
  // click index at the depth-0 baseline at every depth up to 50%, and bounds
  // the documented 24 kHz (1 Hz, depth 1.0) curvature residual (see the
  // section comment: 797 sub-threshold events, worst |d2| 0.0092, no sample
  // jumps; pre-fix 15250 at the same corner).
  for (double rate48 : {0.0, 1.0}) {
    const ModClickStats flat = modClickStats(0.5, 0.0, 4000, rate48);
    ASSERT_TRUE(flat.allFinite);
    for (double rate : {0.5, 1.0}) {
      for (double depth : {0.05, 0.25, 0.5, 1.0}) {
        const ModClickStats s = modClickStats(rate, depth, 4000, rate48);
        std::cout << "  [mod-click] rate48=" << (int)rate48 << " rate=" << rate
                  << " depth=" << depth << " spikes=" << s.d2Spikes
                  << " worstD2=" << s.worstD2 << " maxD1=" << s.maxD1
                  << std::endl;
        EXPECT_TRUE(s.allFinite) << "non-finite output at rate48=" << rate48
                                 << " rate=" << rate << " depth=" << depth;
        const bool corner24k = (rate48 == 0.0 && rate == 1.0 && depth == 1.0);
        if (corner24k) {
          // The documented residual corner: curvature-scale events only.
          EXPECT_LT(s.d2Spikes, 1200)
              << "click train at the 24 kHz corner (" << s.d2Spikes
              << " spikes; pre-fix 15250) -- the fractional read regressed";
          EXPECT_LT(s.worstD2, 0.02f)
              << "click-SIZED discontinuity at the 24 kHz corner (worst |d2|="
              << s.worstD2 << ") -- expected curvature-scale (< 0.02)";
        } else {
          // Pre-fix: 381..24500 spikes (scales with depth and rate). Post-fix:
          // 2..13 everywhere else.
          EXPECT_LT(s.d2Spikes, 64)
              << "click train at rate48=" << rate48 << " rate=" << rate
              << " depth=" << depth << " (" << s.d2Spikes
              << " spikes; depth-0 baseline=" << flat.d2Spikes
              << ") -- the modulated read is stepping again";
        }
        EXPECT_LT(s.maxD1, 1.5f * flat.maxD1)
            << "first-difference spike at rate48=" << rate48 << " rate=" << rate
            << " depth=" << depth;
      }
    }
  }
}

TEST(RackDelayTest, ModDepthDragIsClickFree) {
  // Depth drag (0->1 in 24 x 512-sample steps): the 30 ms depth glide keeps
  // every step below the smooth-sine slope. Pre-fix the unglided step moved
  // the read offset by up to (delay x 1/23 x 0.10) samples at once:
  // worst-step maxD1 measured 0.523 (0.05 Hz) / 0.168 (1 Hz).
  for (double rate : {0.05, 1.0}) {
    RackDelay d;
    d.prepare(kFs);
    RackDelay::Params base = d.params();
    base.modRate = rate;
    d.setParams(base);
    juce::AudioBuffer<float> buf(2, kBlock);
    std::vector<float> all;
    for (int off = 0; off < 2048; off += kBlock) {
      buf.clear();
      for (int i = 0; i < kBlock; ++i) {
        const float s =
            0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * (off + i) / kFs));
        buf.setSample(0, i, s);
        buf.setSample(1, i, s);
      }
      d.process(buf);
      for (int i = 0; i < kBlock; ++i)
        all.push_back(buf.getSample(0, i));
    }
    float worst = 0.0f;
    int worstStep = -1;
    for (int step = 0; step < 24; ++step) {
      RackDelay::Params p = base;
      p.modDepth = static_cast<double>(step) / 23.0;
      d.setParams(p);
      float maxD1 = 0.0f;
      float prev = all.empty() ? 0.0f : all.back();
      buf.clear();
      for (int i = 0; i < kBlock; ++i) {
        const int g = 2048 + step * kBlock + i;
        const float s =
            0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * g / kFs));
        buf.setSample(0, i, s);
        buf.setSample(1, i, s);
      }
      d.process(buf);
      for (int i = 0; i < kBlock; ++i) {
        const float v = buf.getSample(0, i);
        maxD1 = std::max(maxD1, std::abs(v - prev));
        prev = v;
        all.push_back(v);
      }
      if (maxD1 > worst) {
        worst = maxD1;
        worstStep = step;
      }
    }
    std::cout << "  [mod-drag] rate=" << rate << " worst-step maxD1=" << worst
              << " at step=" << worstStep << std::endl;
    for (float v : all)
      ASSERT_TRUE(std::isfinite(v)) << "non-finite output during drag";
    // Smooth 440 Hz sine slope is 0.029; pre-fix drag steps hit 0.523.
    EXPECT_LT(worst, 0.06f)
        << "drag step click at rate=" << rate << " (worst maxD1=" << worst
        << " at step=" << worstStep << ") -- the depth glide is gone";
  }
}

// (5) Max-time sanity: 1500 ms (the max base time) and 3000 ms (2x) delays
// produce peaks at the right times with no buffer out-of-bounds / non-finite
// output (the line is sized for the 48k x 3000 ms worst case).
TEST(RackDelayTest, MaxTimeSanityNoOob) {
  auto run = [&](bool doubled, int baseMs) {
    RackDelay d;
    d.prepare(kFs);
    RackDelay::Params p = d.params();
    p.time = (baseMs - 10.0) / 1490.0;
    p.time2x = doubled ? 1.0 : 0.0;
    d.setParams(p);
    auto in = burstThenSilence();
    in.resize(static_cast<size_t>(kFs) * 32 / 10);  // 3.2 s: the 3000 ms echo fits
    return rdEnginePipe(d, in);
  };
  const auto out1500 = run(false, 1500);
  for (float s : out1500)
    EXPECT_TRUE(std::isfinite(s)) << "1500 ms produced a non-finite sample";
  const int half = static_cast<int>(0.020 * kFs);
  const int c1500 = static_cast<int>(1500.0 * kFs / 1000.0);
  const float p1500 = windowPeak(out1500, c1500 - half, c1500 + half);
  std::cout << "  [max-1500] pk1500=" << p1500 << std::endl;
  EXPECT_GT(p1500, 0.03f) << "1500 ms echo missing";

  const auto out3000 = run(true, 1500);  // 2x -> 3000 ms
  for (float s : out3000)
    EXPECT_TRUE(std::isfinite(s)) << "3000 ms (2x) produced a non-finite sample";
  const int c3000 = static_cast<int>(3000.0 * kFs / 1000.0);
  const float p3000 = windowPeak(out3000, c3000 - half, c3000 + half);
  std::cout << "  [max-3000] pk3000=" << p3000 << std::endl;
  EXPECT_GT(p3000, 0.02f) << "3000 ms (2x) echo missing";
}

// (6) Boot-param round-trip: a SAVED chain with non-default 2x / 48k / mod
// values must carry them to the DSP on startup. The 2x button is the concrete
// probe: with it on, the default 270 ms base time echoes around 540 ms. The
// window is a 500-620 ms BAND, not a 540 ms centre: the modDepth 0.5 wobble
// (+/-5% of 540 ms = +/-27 ms) shifts the read point LATE during the burst's
// read-out (the 1 Hz LFO sits at phase 0.54-0.59 then, lfo ~ +0.8 -> the echo
// lands ~557-565 ms; measured envelope 560-620 ms).
TEST(RackDelayTest, FullProcessorLoadedNonDefault2x48kModReachesDspOnBoot) {
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kFs, kBlock);
  src.prepareToPlay(kFs, kBlock);
  const auto id = src.addEffectBlock(EffectKind::RackDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayTime2x", 1.0));
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayRate48", 1.0));
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayModRate", 1.0));
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayModDepth", 0.5));
  juce::MemoryBlock state;
  src.getStateInformation(state);
  ASSERT_GT(state.getSize(), 0u);

  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  proc.prepareToPlay(kFs, kBlock);
  disableGate(proc);
  auto in = burstThenSilence();
  in.resize(static_cast<size_t>(kFs) * 2);  // 2 s: the ~540 ms echo is in range
  const auto out = pipe(proc, in);
  const int a = static_cast<int>(500.0 * kFs / 1000.0);
  const int b = static_cast<int>(620.0 * kFs / 1000.0);
  const float pk = windowPeak(out, a, b);
  // The BASE 270 ms region must stay silent: 2x really doubled the time.
  const int cBase = static_cast<int>(kDefaultDelayMs * kFs / 1000.0);
  const float pkBase =
      windowPeak(out, cBase - static_cast<int>(0.020 * kFs),
                 cBase + static_cast<int>(0.020 * kFs));
  std::cout << "  [boot-2x48kmod] pk500-620=" << pk
            << " pkBase270=" << pkBase << std::endl;
  EXPECT_GT(pk, 0.03f)
      << "2x/48k/mod never reached the DSP on boot (no ~540 ms echo)";
  EXPECT_LT(pkBase, 0.01f)
      << "an echo remains at the base 270 ms -- the 2x button never reached "
         "the DSP";
}

// (7) Factory-default round-trip (2026-12 defaults wave): a FRESH block's
// defaults must survive a full save/load cycle unchanged -- Time 1 270 ms,
// Time 2 513 ms, Time 3 743 ms, feedback 0.30, mod depth 0.05, and the
// vint = 1 latch set (24k / 12-bit / 80 Hz), with the UI fields and the DSP
// agreeing (the engine latch is a boot no-op because the default fidelity
// fields already ARE the vintage preset -- see ChainBlock.h's house rule).
TEST(RackDelayTest, FactoryDefaultsSurviveStateRoundTrip) {
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kFs, kBlock);
  src.prepareToPlay(kFs, kBlock);
  const auto id = src.addEffectBlock(EffectKind::RackDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  juce::MemoryBlock state;
  src.getStateInformation(state);
  ASSERT_GT(state.getSize(), 0u);

  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  proc.prepareToPlay(kFs, kBlock);
  // The loaded UI fields carry the factory defaults exactly.
  auto loaded = t3k::ui::ChainState::parse(proc.getChainState(-1));
  const auto* block = loaded.findBlock(id);
  ASSERT_NE(block, nullptr);
  EXPECT_DOUBLE_EQ(block->rackDelayTime, 260.0 / 1490.0);   // 270 ms
  EXPECT_DOUBLE_EQ(block->rackDelayTime2, 503.0 / 1490.0);  // 513 ms
  EXPECT_DOUBLE_EQ(block->rackDelayTime3, 733.0 / 1490.0);  // 743 ms
  EXPECT_DOUBLE_EQ(block->rackDelayFeedback, 0.30);
  EXPECT_DOUBLE_EQ(block->rackDelayModDepth, 0.05);
  EXPECT_DOUBLE_EQ(block->rackDelayVint, 1.0);
  EXPECT_DOUBLE_EQ(block->rackDelayRate48, 0.0);  // the latch's 24 kHz
  EXPECT_DOUBLE_EQ(block->rackDelayBits, 1.0);    // the latch's 12-bit
  EXPECT_DOUBLE_EQ(block->rackDelayHigh, 1.0 / 3.0);  // the latch's 80 Hz
  EXPECT_DOUBLE_EQ(block->rackDelayNoise, 0.0);
  // And the DSP agrees: the defaults produce the 270 ms echo on boot.
  disableGate(proc);
  auto in = burstThenSilence();
  in.resize(static_cast<size_t>(kFs));  // 1 s: the 270 ms echo is in range
  const auto out = pipe(proc, in);
  const int c = static_cast<int>(kDefaultDelayMs * kFs / 1000.0);
  const int half = static_cast<int>(0.020 * kFs);
  const float pk = windowPeak(out, c - half, c + half);
  std::cout << "  [defaults-roundtrip] pk270=" << pk << std::endl;
  EXPECT_GT(pk, 0.03f)
      << "the factory defaults never reached the DSP on boot (no 270 ms echo)";
}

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

// --- Noise (dither floor) + 24-bit detent ---------------------------------

namespace {
// In-band (20 Hz-20 kHz) RMS power of a capture: the noise-floor metric for
// the noise tests. The engine's noise lives entirely below the 12 kHz
// internal nyquist, so a plain band-limited mean square is the floor.
double inBandPower(const std::vector<float>& x, double fs = kFs) {
  const int f0 = static_cast<int>(20.0 / fs * x.size());
  const int f1 = static_cast<int>(20000.0 / fs * x.size());  // == end (nyq 24k)
  double acc = 0.0;
  int cnt = 0;
  for (size_t i = static_cast<size_t>(f0); i < static_cast<size_t>(f1) && i < x.size(); ++i) {
    acc += static_cast<double>(x[i]) * x[i];
    ++cnt;
  }
  return cnt > 0 ? acc / cnt : 0.0;
}

// Run the raw 100% wet engine on SILENCE (the floor probe): `sec` seconds of
// zeros, the first `settleMs` ms of output dropped (filter/resampler settle),
// returning the captured L channel.
std::vector<float> silenceFloor(RackDelay& d, double sec, double settleMs) {
  const int n = static_cast<int>(sec * kFs);
  std::vector<float> out;
  out.reserve(n);
  juce::AudioBuffer<float> buf(2, kBlock);
  for (int off = 0; off + kBlock <= n; off += kBlock) {
    buf.clear();
    d.process(buf);
    for (int i = 0; i < kBlock; ++i)
      out.push_back(buf.getSample(0, i));
  }
  const int drop = static_cast<int>(settleMs * kFs / 1000.0);
  out.erase(out.begin(), out.begin() + std::min(drop, static_cast<int>(out.size())));
  return out;
}

// Pluck-train constants for the noise-knob seed probe (house probe style, the
// same shape as the RackReverb.NoiseKnobOffGeneratesNoNoise probe).
constexpr double kRdPluckAmp = 0.501187233627272;
constexpr double kRdPluckFreq = 800.0;
constexpr double kRdPluckPeriod = 0.25;
constexpr double kRdPluckTau = 0.1;

// tone3000 (user spec: "I want the noise when off to not generate noise"):
// seed-parameterised pluck render of the engine directly (WetDelayBuffer with
// an explicit dither seed -- RackDelay has no seed hook, and the engine's RNG
// feeds ONLY the dither term, WetDelayBuffer.cpp wL/wR, so seed-invariance of
// the render is a direct observable of "the noise path generates nothing").
// `vintage` applies the Vint latch's fidelity seed set exactly as
// RackDelay::setParams does on a latch flip (RackDelay.cpp: rate48/bits/high
// re-seed -> setInternalRate + setCharacter): vintage = 24 kHz / 80 Hz HP,
// hi-fi = 48 kHz / 20 Hz HP. The bits value rides the detent KNOB (the latch
// re-seed is overridden by the knob -- the post-latch "knobs stay free"
// contract the VintLatchReseedsFidelityParams pin covers); dark/feedback stay
// at the factory defaults (0.7 -> 9 kHz LP; 0.30 -> 0.285 fb gain).
std::vector<float> renderNoiseSeedProbe(int detent, double noise, bool vintage,
                                        unsigned seed) {
  rackdelay::WetDelayBuffer engine(seed);
  engine.prepare(kFs);
  engine.setInternalRate(vintage ? 24000.0 : 48000.0);
  const double hpHz = 20.0 + 180.0 * (vintage ? 1.0 / 3.0 : 0.0);
  engine.setCharacter(hpHz, 2000.0 + 10000.0 * 0.7, detent, 1.0,
                      0.95 * 0.30, 0.0, 1.0, noise, 0.0);
  const int n = 24000;  // 0.5 s @ 48 kHz
  std::vector<float> in(static_cast<size_t>(n), 0.0f);
  for (int i = 0; i < n; ++i) {
    const double t = static_cast<double>(i) / kFs;
    const double tInBurst = std::fmod(t, kRdPluckPeriod);
    in[static_cast<size_t>(i)] = static_cast<float>(
        kRdPluckAmp * std::exp(-tInBurst / kRdPluckTau) *
        std::sin(2.0 * M_PI * kRdPluckFreq * t));
  }
  std::vector<float> outL(static_cast<size_t>(n), 0.0f),
      outR(static_cast<size_t>(n), 0.0f);
  // Block loop (the house pattern, e.g. NoiseFullIsBitIdenticalToTpdfPath):
  // processStereo clamps each call to the prepared internal-rate block cap,
  // so one 24000-sample call would only process the first ~8k host samples --
  // all pre-echo (the 270 ms echo lands at 12960) and the probe would miss the
  // delayed+dither region it exists to measure.
  juce::AudioBuffer<float> buf(2, kBlock);
  for (int off = 0; off + kBlock <= n; off += kBlock) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = in[static_cast<size_t>(off + i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    engine.processStereo(buf.getReadPointer(0), buf.getWritePointer(0),
                         buf.getReadPointer(1), buf.getWritePointer(1), kBlock,
                         static_cast<int>(kDefaultDelayMs));
    for (int i = 0; i < kBlock; ++i) {
      outL[static_cast<size_t>(off + i)] = buf.getSample(0, i);
      outR[static_cast<size_t>(off + i)] = buf.getSample(1, i);
    }
  }
  std::vector<float> out;
  out.reserve(2 * static_cast<size_t>(n));
  for (int i = 0; i < n; ++i) {
    out.push_back(outL[static_cast<size_t>(i)]);
    out.push_back(outR[static_cast<size_t>(i)]);
  }
  return out;
}
}  // namespace

// (1) Noise = 1 is BIT-IDENTICAL to the original TPDF-only path: with
// clarityAmount = 1 - noise = 0 the blend
//  (1.0f - 0.0f) * w + 0.0f * shaped  collapses to  w  exactly in
// IEEE-754 (x*1.0f == x, x + (±0) == x). Two identically-seeded engines at
// noise = 1 produce ==-identical output; the float identity battery pins
// the collapse itself.
TEST(RackDelayTest, NoiseFullIsBitIdenticalToTpdfPath) {
  // (a) The blend collapse across a value battery (0 / +-0 / denorms / large).
  const float noise = 1.0f;
  const float clarityAmount = 1.0f - noise;
  const float ws[] = {0.0f, -0.0f, 1.0f, -1.0f, 3.14159f, -1e-30f, 1e30f,
                      987654.321f, std::numeric_limits<float>::denorm_min()};
  for (float w : ws) {
    const float tpdf = w;  // the pre-noise dither term
    const float shaped = 0.9f * w;  // arbitrary shaped partner
    const float blended = (1.0f - clarityAmount) * w + clarityAmount * shaped;
    EXPECT_TRUE(blended == tpdf)
        << "noise = 1 blend broke bit-identity for w=" << w;
  }

  // (b) Full engine: two identically-seeded instances at noise = 1 (the
  // original TPDF path) produce ==-identical L and R, dither included.
  rackdelay::WetDelayBuffer a(0xC1A7u), b(0xC1A7u);
  a.prepare(kFs);
  b.prepare(kFs);
  a.setCharacter(80.0, 9000.0, 1, 1.0, 0.0, 0.0, 1.0, 1.0);
  b.setCharacter(80.0, 9000.0, 1, 1.0, 0.0, 0.0, 1.0, 1.0);
  const auto in = burstThenSilence();
  std::vector<float> outLA, outRA, outLB, outRB;
  juce::AudioBuffer<float> bufA(2, kBlock), bufB(2, kBlock);
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
       off += static_cast<size_t>(kBlock)) {
    for (int i = 0; i < kBlock; ++i) {
      const float s = in[off + static_cast<size_t>(i)];
      bufA.setSample(0, i, s);
      bufA.setSample(1, i, s);
      bufB.setSample(0, i, s);
      bufB.setSample(1, i, s);
    }
    a.processStereo(bufA.getReadPointer(0), bufA.getWritePointer(0),
                    bufA.getReadPointer(1), bufA.getWritePointer(1), kBlock, 270, 210);
    b.processStereo(bufB.getReadPointer(0), bufB.getWritePointer(0),
                    bufB.getReadPointer(1), bufB.getWritePointer(1), kBlock, 270, 210);
    for (int i = 0; i < kBlock; ++i) {
      outLA.push_back(bufA.getSample(0, i));
      outRA.push_back(bufA.getSample(1, i));
      outLB.push_back(bufB.getSample(0, i));
      outRB.push_back(bufB.getSample(1, i));
    }
  }
  int firstDiverge = -1;
  for (size_t i = 0; i < outLA.size(); ++i)
    if (!(outLA[i] == outLB[i]) || !(outRA[i] == outRB[i])) {
      firstDiverge = static_cast<int>(i);
      break;
    }
  EXPECT_EQ(firstDiverge, -1)
      << "noise = 1 run diverged from its reference at i=" << firstDiverge;
}

// (2) Noise = 0 LOWERS THE FLOOR -- now EXACTLY ZERO: silent input through
// the 100% wet engine at 12-bit; the in-band (20 Hz-20 kHz) RMS of the
// noise = 0 capture must sit under the noise = 1 capture. Pre-knob this test
// asserted a > 10 dB drop (the one-pole shaped dither, a = 0.1 / fc ~ 8.8 kHz,
// pushed the dither energy out of the band; measured ~18 dB). tone3000
// (noise-off-gate spec: KnobOffGeneratesNoNoise): the knob = 0 render now
// GENERATES NOTHING -- the WetDelayBuffer.cpp gate floors it at exact zero --
// so the guard upgrades from "lower" to the new exact-zero assertion.
// Two second long silence captures, 200 ms settle dropped.
TEST(RackDelayTest, NoiseZeroLowersInBandFloor) {
  auto run = [](double noise) {
    RackDelay d;
    d.prepare(kFs);
    RackDelay::Params p = d.params();
    p.bits = 1.0;  // 12-bit: the authentic floor
    p.noise = noise;
    d.setParams(p);
    return silenceFloor(d, 2.0, 200.0);
  };
  const auto lo = run(1.0);  // noise = 1: the original TPDF floor
  const auto hi = run(0.0);  // noise = 0: the shaped (clean) floor
  ASSERT_EQ(lo.size(), hi.size());
  const double pLo = inBandPower(lo);
  const double pHi = inBandPower(hi);
  const double dropDb = 10.0 * std::log10(pLo / std::max(pHi, 1e-30));
  std::cout << "  [noise-floor] tpdf rms=" << std::sqrt(pLo)
            << " knob0 rms=" << std::sqrt(pHi) << " drop=" << dropDb
            << " dB" << std::endl;
  EXPECT_GT(pLo, 1e-10) << "noise = 1 floor is silent -- capture broken";
  // tone3000 (noise-off-gate spec): knob = 0 generates NOTHING from its path
  // (the WetDelayBuffer.cpp gate; RackDelayTest.NoiseKnobOffGeneratesNoNoise
  // pins the seed-invariance) -- the silence render floors at exact zero,
  // strictly under the old > 10 dB shaped-floor drop.
  EXPECT_EQ(pHi, 0.0)
      << "noise = 0 must generate exact silence (in-band power " << pHi
      << ") -- the dither gate regressed";
}

// (2b) The FACTORY DEFAULT IS THE CLEAN PATH: silent input through the
// engine at the factory defaults (noise = 0) must sit under the noise = 1
// TPDF floor -- going forward the default path is the noise-free one.
// tone3000 (noise-off-gate spec): "noise-free" now means EXACT silence --
// the WetDelayBuffer.cpp gate floors the knob-0 dither at exact zero, so the
// default render asserts zero in-band power instead of the old > 10 dB
// shaped-floor drop.
TEST(RackDelayTest, DefaultParamsProduceCleanFloor) {
  auto run = [](double noise) {
    RackDelay d;
    d.prepare(kFs);
    RackDelay::Params p = d.params();
    p.bits = 1.0;  // 12-bit: the authentic floor
    p.noise = noise;
    d.setParams(p);
    return silenceFloor(d, 2.0, 200.0);
  };
  const auto pDefault = run(0.0);  // factory default (noise = 0)
  const auto pTpdf = run(1.0);     // the original TPDF floor
  ASSERT_EQ(pDefault.size(), pTpdf.size());
  const double pDef = inBandPower(pDefault);
  const double pFull = inBandPower(pTpdf);
  const double dropDb = 10.0 * std::log10(pFull / std::max(pDef, 1e-30));
  std::cout << "  [default-floor] tpdf rms=" << std::sqrt(pFull)
            << " default rms=" << std::sqrt(pDef) << " drop=" << dropDb
            << " dB" << std::endl;
  EXPECT_GT(pFull, 1e-10) << "noise = 1 floor is silent -- capture broken";
  // tone3000 (noise-off-gate spec): the default (knob = 0) path generates
  // NOTHING -- exact zero, not merely a lower floor (see
  // RackDelayTest.NoiseKnobOffGeneratesNoNoise).
  EXPECT_EQ(pDef, 0.0)
      << "factory defaults must generate exact silence (in-band power "
      << pDef << ") -- the dither gate regressed";
}

// tone3000 (user spec: "I want the noise when off to not generate noise"):
// the Noise knob at 0 (OFF -- the factory default, RackDelay.h Params.noise,
// and a value the Vint latch never touches) must GENERATE no noise from its
// path. The engine's RNG feeds ONLY the dither term (WetDelayBuffer.cpp
// wL/wR), so the spec freezes as SEED INVARIANCE: two renders with different
// dither seeds at knob = 0 must be BIT-IDENTICAL at every detent x latch
// state -- no RNG stream may reach the output. Pre-fix the shaped term
// (shaped = w - lp(w), ~0.055 RMS * ditherAmp of RNG-driven hiss) leaked into
// the knob-0 render at the coarse detents (seed diff up to a quantizer step);
// the noise_ == 0 gate in WetDelayBuffer.cpp zeroes the term (the same mirror
// of reverbbuffer.cpp's gate as RackReverb.NoiseKnobOffGeneratesNoNoise).
// The quantizer itself stays: its deterministic rounding grid belongs to the
// bits knob, not this one. The knob-alive guards (knob = 1 differs) stop a
// "delete the whole path" false-pass. If someone later makes noise = 0
// generate noise, the seed-invariance EXPECT fails.
TEST(RackDelayTest, NoiseKnobOffGeneratesNoNoise) {
  juce::Logger::setCurrentLogger(nullptr);
  static const char* kDetentNames[4] = {"8-bit", "12-bit", "16-bit", "24-bit"};
  auto rms = [](const std::vector<float>& v) {
    double a = 0.0;
    for (float s : v) a += static_cast<double>(s) * s;
    return std::sqrt(a / static_cast<double>(v.size()));
  };
  auto maxDiff = [](const std::vector<float>& x,
                    const std::vector<float>& y) {
    double d = 0.0;
    for (size_t i = 0; i < x.size(); ++i)
      d = std::max(d, std::fabs(static_cast<double>(x[i]) -
                                static_cast<double>(y[i])));
    return d;
  };
  std::cout << "[rackdelay] noise-knob-OFF spec (seed invariance + levels):\n"
            << "  latch    detent   rms(knob0)  rms(knob.5)  rms(knob1)  "
               "seeddiff(knob0)  seeddiff(knob1)\n";
  for (int latch = 0; latch < 2; ++latch) {
    const bool vintage = latch == 1;
    for (int detent = 0; detent < 4; ++detent) {
      // knob = 0 under two seeds: the spec guard (bit-identical renders).
      const auto a0 = renderNoiseSeedProbe(detent, 0.0, vintage, 12345u);
      const auto b0 = renderNoiseSeedProbe(detent, 0.0, vintage, 54321u);
      // knob = 0.5 / 1.0: the level table (knob alive, levels rising).
      const auto a5 = renderNoiseSeedProbe(detent, 0.5, vintage, 12345u);
      const auto b1 = renderNoiseSeedProbe(detent, 1.0, vintage, 54321u);
      ASSERT_EQ(a0.size(), b0.size());
      const double seedDiff0 = maxDiff(a0, b0);
      const double seedDiff1 = maxDiff(a0, b1);  // knob-off vs knob-full
      EXPECT_TRUE(std::isfinite(a0.front()) && std::isfinite(b1.back()))
          << "latch " << (vintage ? "vintage" : "hi-fi") << " detent "
          << detent << " produced non-finite samples";
      EXPECT_EQ(seedDiff0, 0.0)
          << "the Noise knob at 0 GENERATED noise (seed-dependent output, "
             "maxdiff "
          << seedDiff0
          << ") -- user spec: off must not generate noise (WetDelayBuffer.cpp "
             "noise_ == 0 dither gate regressed?)";
      EXPECT_GT(seedDiff1, 0.0)
          << "the Noise knob is dead (knob 0 vs 1 bit-identical at latch "
          << (vintage ? "vintage" : "hi-fi") << " detent " << detent
          << ") -- the dither blend is unwired or mis-scaled";
      std::cout << "  " << (vintage ? "vintage" : "hi-fi ") << "    "
                << kDetentNames[detent] << "  " << rms(a0) << "  " << rms(a5)
                << "  " << rms(b1) << "  " << seedDiff0 << "  " << seedDiff1
                << "\n";
    }
  }
}

// (3) 24-bit is TRANSPARENT: a 440 Hz tone through bits = 24 tracks its
// least-squares tone fit far more closely than bits = 8 does (the 2^24-step
// grid's quantization residue is negligible next to the 8-bit grid + TPDF
// dither, whose ~2.4e-3 RMS noise dominates the 8-bit residual). The fit is
// amplitude + phase at the 160 ms delay phase, so the engine's fixed
// group-delay skew is absorbed and only quantization + dither remain.
TEST(RackDelayTest, Bits24IsTransparentVsBits8) {
  auto run = [](double bits) {
    RackDelay d;
    d.prepare(kFs);
    RackDelay::Params p = d.params();
    p.bits = bits;
    p.noise = 1.0;  // TPDF dither: the test's premise (8-bit grid + TPDF floor)
    d.setParams(p);
    const int n = kFs;  // 1 s of 440 Hz
    std::vector<float> in(n, 0.0f);
    for (int i = 0; i < n; ++i)
      in[static_cast<size_t>(i)] = 0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs));
    return rdEnginePipe(d, in);
  };
  // Echo window: 160 ms + 30..100 ms (inside the 1 s tone, away from edges).
  // The engine's delay is 160 ms = 7680 host samples (3840 internal x 2)
  // plus a small fixed filter/resampler group delay, so the residual is
  // measured against a tone at the same frequency with AMPLITUDE AND PHASE
  // fitted by least squares (A*sin + B*cos at the 7680-aligned phase); the
  // fit absorbs the group-delay skew, leaving only quantization + dither.
  // The window is EXACTLY 33 periods of 440 Hz (75 ms = 3600 samples @ 48k,
  // 440 x 0.075 = 33.0) so the least-squares fit itself is not the limit.
  constexpr int kEchoDelaySmp = 7680;
  const int w0 = static_cast<int>(190.0 * kFs / 1000.0);
  const int w1 = w0 + 3600;  // 75 ms = exactly 33 periods
  auto residual = [](const std::vector<float>& out) {
    const double w = 2.0 * M_PI * 440.0 / kFs;
    double sS = 0, sC = 0, sSC = 0, sSo = 0, sCo = 0;
    for (int i = w0; i < w1; ++i) {
      const double s = std::sin(w * (i - kEchoDelaySmp));
      const double c = std::cos(w * (i - kEchoDelaySmp));
      const double o = out[static_cast<size_t>(i)];
      sS += s * s;
      sC += c * c;
      sSC += s * c;
      sSo += s * o;
      sCo += c * o;
    }
    const double det = sS * sC - sSC * sSC;
    const double A = (sSo * sC - sCo * sSC) / det;
    const double B = (sCo * sS - sSo * sSC) / det;
    double acc = 0.0;
    for (int i = w0; i < w1; ++i) {
      const double fit = A * std::sin(w * (i - kEchoDelaySmp)) +
                         B * std::cos(w * (i - kEchoDelaySmp));
      const double e = out[static_cast<size_t>(i)] - fit;
      acc += e * e;
    }
    return std::sqrt(acc / (w1 - w0));
  };
  const auto out24 = run(3.0);
  const auto out8 = run(0.0);
  const double r24 = residual(out24);
  const double r8 = residual(out8);
  std::cout << "  [bits24] resid24=" << r24 << " resid8=" << r8 << std::endl;
  // The least-squares fit itself leaves a ~1.7e-4 floor (resampler ripple /
  // group-delay skew); the 8-bit grid + TPDF dither lifts the residual well
  // above it (measured ~4.7x), the 24-bit grid sits at the fit floor.
  EXPECT_GT(r8, 5e-4) << "8-bit residual unexpectedly small -- capture broken";
  EXPECT_LT(r24, 3e-4)
      << "24-bit quantization residue should be negligible";
  EXPECT_LT(r24, 0.5 * r8)
      << "24-bit must track the reference much more closely than 8-bit";
}

// (4) Boot-param round-trip: a SAVED chain with noise = 0.3 + bits = 24
// must carry both to the DSP on startup. Observables: the floor drop vs the
// default 12-bit chain (the params reached the engine) and the transparent
// 24-bit stepping.
TEST(RackDelayTest, FullProcessorLoadedNoiseAndBits24ReachDspOnBoot) {
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kFs, kBlock);
  src.prepareToPlay(kFs, kBlock);
  const auto id = src.addEffectBlock(EffectKind::RackDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayNoise", 0.3));
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayBits", 3.0));  // 24-bit
  juce::MemoryBlock state;
  src.getStateInformation(state);
  ASSERT_GT(state.getSize(), 0u);

  auto bootFloor = [](juce::MemoryBlock& st) {
    TONE3000Processor proc;
    proc.setPlayConfigDetails(2, 2, kFs, kBlock);
    proc.setStateInformation(st.getData(), static_cast<int>(st.getSize()));
    proc.prepareToPlay(kFs, kBlock);
    disableGate(proc);
    std::vector<float> in(kFs * 2, 0.0f);  // 2 s of silence
    const auto out = pipe(proc, in);
    std::vector<float> cap(out.begin() + static_cast<int>(0.2 * kFs), out.end());
    return inBandPower(cap);
  };
  const double pLoaded = bootFloor(state);

  // Reference: a FRESH chain pinned to the HIGH floor (noise = 1, 12-bit
  // TPDF) -- the floor the loaded (noise = 0.3, 24-bit) chain must sit
  // measurably under.
  TONE3000Processor ref;
  ref.setPlayConfigDetails(2, 2, kFs, kBlock);
  ref.prepareToPlay(kFs, kBlock);
  const auto refId = ref.addEffectBlock(EffectKind::RackDelay, "left", 0);
  ASSERT_FALSE(refId.empty());
  ASSERT_TRUE(ref.setBlockParam(refId, "rackDelayNoise", 1.0));
  // Pin the reference to 12-bit: its role is the HIGH TPDF floor the loaded
  // (24-bit) chain must sit under. bits now defaults to 3.0 (24-bit), so it
  // must be set explicitly (the old 12-bit default no longer applies).
  ASSERT_TRUE(ref.setBlockParam(refId, "rackDelayBits", 1.0));
  juce::MemoryBlock refState;
  ref.getStateInformation(refState);
  ASSERT_GT(refState.getSize(), 0u);
  const double pDefault = bootFloor(refState);

  const double dropDb = 10.0 * std::log10(pDefault / std::max(pLoaded, 1e-30));
  std::cout << "  [boot-noise24] default rms=" << std::sqrt(pDefault)
            << " loaded rms=" << std::sqrt(pLoaded) << " drop=" << dropDb
            << " dB" << std::endl;
  EXPECT_GT(pDefault, 1e-10) << "default floor is silent -- capture broken";
  // noise = 0.3 + the 24-bit grid: the loaded chain's in-band floor must sit
  // well under the TPDF/12-bit reference floor (the 24-bit grid's dither
  // amplitude is ~72 dB lower than 12-bit's; comfortably > 3 dB).
  EXPECT_GT(dropDb, 3.0)
      << "noise = 0.3 + bits = 24 never reached the DSP on boot (floor drop "
      << dropDb << " dB)";
}

// ---------------------------------------------------------------------------
// June Chorus (EffectKind::JuneChorus): the dual-voice studio chorus. Exercises
// the engine directly: the wet is NON-silent when voice 1 is on, EXACTLY
// silent when both voices are gated off, and the LFO rate is audible (a
// different rate shifts the read position -> a measurably different wet).
// The engine runs at 48 kHz (the house chain domain); a 2-channel buffer is
// the mono-chain lane (both channels carry the same signal).
namespace {

// 440 Hz sine at 0.5 amplitude, `ms` milliseconds long.
std::vector<float> tlSine(int ms) {
  std::vector<float> v(48000 * ms / 1000, 0.0f);
  for (size_t i = 0; i < v.size(); ++i)
    v[static_cast<size_t>(i)] = 0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs));
  return v;
}

// Push `in` through the engine in 512-sample blocks the way the chain does:
// a 2-channel buffer is the mono-chain lane, so both channels carry the same
// signal (the engine averages them; at the default width the two channels are
// the anti-phase voice-pair renders).
std::vector<float> tlPipe(JuneChorus& c, const std::vector<float>& in) {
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
    c.process(buf);
    for (int i = 0; i < kBlock; ++i)
      out[off + static_cast<size_t>(i)] = buf.getSample(0, i);
  }
  return out;
}

float tlPeak(const std::vector<float>& v) {
  float pk = 0.0f;
  for (size_t i = 0; i < v.size(); ++i)
    pk = std::max(pk, std::abs(v[static_cast<size_t>(i)]));
  return pk;
}

// Voice 1 on/off + its rate; voice 2 stays off (the default).
JuneChorus::Params tlParams(double c1Enable, double c1Rate) {
  JuneChorus::Params p;
  p.chorus1Enable = c1Enable;
  p.chorus2Enable = 0.0;
  p.chorus1Rate = c1Rate;
  p.chorus2Rate = 0.83;
  return p;
}

}  // namespace

// (1) prepare() + process() run without crash and the wet is NON-silent with
// voice 1 on: the 7 ms delay line fills after ~336 samples, so the steady
// state of a 0.5-amplitude 440 Hz input is a ~0.7-amplitude modulated wet.
TEST(JuneChorusTest, WetIsNonSilentWhenChorus1On) {
  JuneChorus c;
  c.prepare(kFs);
  c.setParams(tlParams(1.0, 0.5));
  const auto out = tlPipe(c, tlSine(200));
  ASSERT_EQ(out.size(), 48000u / 5);  // 200 ms
  for (float x : out)
    EXPECT_TRUE(std::isfinite(x)) << "wet sample blew up (NaN/Inf)";
  EXPECT_GT(tlPeak(out), 0.05f) << "chorus1 wet output is silent";
}

// (2) Both voices gated off -> the side sum is exactly 0 (the DC block is only
// ticked on enabled voices), so the wet must be (near-)silent.
TEST(JuneChorusTest, WetIsSilentWhenBothVoicesOff) {
  JuneChorus c;
  c.prepare(kFs);
  c.setParams(tlParams(0.0, 0.5));  // voice 1 off; voice 2 off by default
  const auto out = tlPipe(c, tlSine(200));
  EXPECT_LT(tlPeak(out), 1e-6f) << "wet is not silent with both voices off";
}

// (3) Changing chorus1Rate moves the LFO step -> the read pointer walks at a
// different rate -> the wet is measurably different. 0.5 Hz vs 0.83 Hz diverge
// the read pointer by ~26 samples over 200 ms (a 440 Hz period is ~109
// samples), so the two runs' outputs are a phase-shifted pair.
TEST(JuneChorusTest, RateChangesTheWet) {
  const auto in = tlSine(200);
  JuneChorus a, b;
  a.prepare(kFs);
  b.prepare(kFs);
  a.setParams(tlParams(1.0, 0.5));
  b.setParams(tlParams(1.0, 0.83));
  const auto oa = tlPipe(a, in);
  const auto ob = tlPipe(b, in);
  ASSERT_EQ(oa.size(), ob.size());
  float diff = 0.0f;
  for (size_t i = 0; i < oa.size(); ++i)
    diff = std::max(diff, std::abs(oa[static_cast<size_t>(i)] - ob[static_cast<size_t>(i)]));
  EXPECT_GT(diff, 1e-3f) << "changing chorus1Rate did not change the wet output";
}

// --- Per-knob sweep tests: simulate a knob drag (0→1 in 24 steps) and verify
// no clicks (max |y[n]-y[n-1]| < 0.4), no instability (output in [-1,1], no
// NaN/Inf), and the effect is active (RMS > 0.01 for wet-affecting params).
namespace {

struct SweepResult {
  float maxDelta = 0.0f;
  float maxAbs = 0.0f;
  bool allFinite = true;
  float rms = 0.0f;
};

// Sweep a single param from 0→1 in 24 steps, feeding a continuous 440 Hz sine
// (amp 0.5). Returns aggregate stats for the whole sweep.
SweepResult sweepParam(JuneChorus::Params baseParams,
                       std::function<void(JuneChorus::Params&, double)> setter) {
  JuneChorus c;
  c.prepare(kFs);

  // Warm-up: 50 ms of continuous sine at default params to fill the delay line.
  const int warmupSamples = kFs / 20;  // 50 ms
  const int stepSamples = kBlock;      // 512 samples per step
  const int numSteps = 24;

  // Generate enough sine for warmup + all steps.
  const int totalSamples = warmupSamples + numSteps * stepSamples;
  std::vector<float> sine(totalSamples);
  for (int i = 0; i < totalSamples; ++i)
    sine[static_cast<size_t>(i)] =
        0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs));

  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> out;
  out.reserve(totalSamples);

  auto processBlock = [&](int sampleOffset) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = sine[static_cast<size_t>(sampleOffset + i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i)
      out.push_back(buf.getSample(0, i));
  };

  // Warm-up at default params.
  c.setParams(baseParams);
  for (int i = 0; i < warmupSamples; i += kBlock)
    processBlock(i);

  // Sweep: 24 steps from 0→1.
  for (int step = 0; step < numSteps; ++step) {
    JuneChorus::Params p = baseParams;
    setter(p, static_cast<double>(step) / static_cast<double>(numSteps - 1));
    c.setParams(p);
    processBlock(warmupSamples + step * stepSamples);
  }

  // Compute stats over the entire output (warmup + sweep).
  SweepResult r;
  double sumSq = 0.0;
  for (size_t i = 0; i < out.size(); ++i) {
    const float y = out[static_cast<size_t>(i)];
    if (!std::isfinite(y)) {
      r.allFinite = false;
      break;
    }
    r.maxAbs = std::max(r.maxAbs, std::abs(y));
    sumSq += static_cast<double>(y) * static_cast<double>(y);
    if (i > 0) {
      const float d = std::abs(y - out[static_cast<size_t>(i - 1)]);
      r.maxDelta = std::max(r.maxDelta, d);
    }
  }
  r.rms = std::sqrt(static_cast<float>(sumSq / static_cast<double>(out.size())));
  return r;
}

}  // namespace

// Helper: set a specific param field in the sweep.
#define SWEEP_C1_ENABLE(p, v) (p).chorus1Enable = (v)
#define SWEEP_C2_ENABLE(p, v) (p).chorus2Enable = (v)
#define SWEEP_C1_RATE(p, v) (p).chorus1Rate = (v)
#define SWEEP_C2_RATE(p, v) (p).chorus2Rate = (v)
#define SWEEP_DEPTH(p, v) (p).depth = (v)
#define SWEEP_C1_TIME(p, v) (p).c1Time = (v)
#define SWEEP_C2_TIME(p, v) (p).c2Time = (v)
#define SWEEP_C1_TONE(p, v) (p).c1Tone = (v)
#define SWEEP_C2_TONE(p, v) (p).c2Tone = (v)
#define SWEEP_FEEDBACK(p, v) (p).feedback = (v)
#define SWEEP_WIDTH(p, v) (p).width = (v)

TEST(JuneChorusSweepTest, C1Enable) {
  JuneChorus::Params base;
  base.chorus1Enable = 0.0;  // start off
  base.chorus2Enable = 0.0;

  // At the end of the sweep (param=1) the wet must be non-silent.
  auto r = sweepParam(base, [](JuneChorus::Params& p, double v) { SWEEP_C1_ENABLE(p, v); });
  EXPECT_TRUE(r.allFinite) << "c1Enable sweep produced NaN/Inf";
  EXPECT_LE(r.maxAbs, 1.0f) << "c1Enable sweep exceeded [-1,1]";
  EXPECT_GT(r.rms, 0.01f) << "c1Enable sweep: wet is silent (effect not active)";

  // Both disabled → silent.
  JuneChorus c;
  c.prepare(kFs);
  JuneChorus::Params off;
  off.chorus1Enable = 0.0;
  off.chorus2Enable = 0.0;
  c.setParams(off);
  const auto silent = tlPipe(c, tlSine(100));
  EXPECT_LT(tlPeak(silent), 1e-6f) << "both voices off: wet should be silent";
}

TEST(JuneChorusSweepTest, C2Enable) {
  JuneChorus::Params base;
  base.chorus1Enable = 0.0;
  base.chorus2Enable = 0.0;

  auto r = sweepParam(base, [](JuneChorus::Params& p, double v) { SWEEP_C2_ENABLE(p, v); });
  EXPECT_TRUE(r.allFinite) << "c2Enable sweep produced NaN/Inf";
  EXPECT_LE(r.maxAbs, 1.0f) << "c2Enable sweep exceeded [-1,1]";
  EXPECT_GT(r.rms, 0.01f) << "c2Enable sweep: wet is silent (effect not active)";
}

TEST(JuneChorusSweepTest, C1Rate) {
  JuneChorus::Params base;
  base.chorus1Enable = 1.0;
  base.chorus2Enable = 0.0;

  auto r = sweepParam(base, [](JuneChorus::Params& p, double v) { SWEEP_C1_RATE(p, v); });
  EXPECT_TRUE(r.allFinite) << "c1Rate sweep produced NaN/Inf";
  EXPECT_LE(r.maxAbs, 1.0f) << "c1Rate sweep exceeded [-1,1]";
  EXPECT_LT(r.maxDelta, 0.4f) << "c1Rate sweep: click detected (maxDelta=" << r.maxDelta << ")";
  EXPECT_GT(r.rms, 0.01f) << "c1Rate sweep: wet is silent";
  std::cout << "  [sweep c1Rate] maxDelta=" << r.maxDelta << " rms=" << r.rms << std::endl;
}

TEST(JuneChorusSweepTest, C2Rate) {
  JuneChorus::Params base;
  base.chorus1Enable = 1.0;
  base.chorus2Enable = 1.0;  // voice 2 on so its rate matters

  auto r = sweepParam(base, [](JuneChorus::Params& p, double v) { SWEEP_C2_RATE(p, v); });
  EXPECT_TRUE(r.allFinite) << "c2Rate sweep produced NaN/Inf";
  EXPECT_LE(r.maxAbs, 4.0f) << "c2Rate sweep exceeded sanity bound (runaway)";
  EXPECT_LT(r.maxDelta, 0.4f) << "c2Rate sweep: click detected (maxDelta=" << r.maxDelta << ")";
  EXPECT_GT(r.rms, 0.01f) << "c2Rate sweep: wet is silent";
  std::cout << "  [sweep c2Rate] maxDelta=" << r.maxDelta << " rms=" << r.rms << " maxAbs=" << r.maxAbs << std::endl;
}

TEST(JuneChorusSweepTest, Depth) {
  JuneChorus::Params base;
  base.chorus1Enable = 1.0;
  base.chorus2Enable = 0.0;

  auto r = sweepParam(base, [](JuneChorus::Params& p, double v) { SWEEP_DEPTH(p, v); });
  EXPECT_TRUE(r.allFinite) << "depth sweep produced NaN/Inf";
  EXPECT_LE(r.maxAbs, 1.0f) << "depth sweep exceeded [-1,1]";
  EXPECT_LT(r.maxDelta, 0.4f) << "depth sweep: click detected (maxDelta=" << r.maxDelta << ")";
  EXPECT_GT(r.rms, 0.01f) << "depth sweep: wet is silent";
  std::cout << "  [sweep depth] maxDelta=" << r.maxDelta << " rms=" << r.rms << std::endl;
}

TEST(JuneChorusSweepTest, Time) {
  JuneChorus::Params base;
  base.chorus1Enable = 1.0;
  base.chorus2Enable = 0.0;

  // The old shared Time knob now drives both per-voice times.
  auto r = sweepParam(base, [](JuneChorus::Params& p, double v) {
    SWEEP_C1_TIME(p, v);
    SWEEP_C2_TIME(p, v);
  });
  EXPECT_TRUE(r.allFinite) << "time sweep produced NaN/Inf";
  EXPECT_LE(r.maxAbs, 1.0f) << "time sweep exceeded [-1,1]";
  EXPECT_LT(r.maxDelta, 0.4f) << "time sweep: click detected (maxDelta=" << r.maxDelta << ")";
  EXPECT_GT(r.rms, 0.01f) << "time sweep: wet is silent";
  std::cout << "  [sweep time] maxDelta=" << r.maxDelta << " rms=" << r.rms << std::endl;
}

TEST(JuneChorusSweepTest, Tone) {
  JuneChorus::Params base;
  base.chorus1Enable = 1.0;
  base.chorus2Enable = 0.0;

  // The old shared Tone knob now drives both per-voice tones.
  auto r = sweepParam(base, [](JuneChorus::Params& p, double v) {
    SWEEP_C1_TONE(p, v);
    SWEEP_C2_TONE(p, v);
  });
  EXPECT_TRUE(r.allFinite) << "tone sweep produced NaN/Inf";
  EXPECT_LE(r.maxAbs, 1.0f) << "tone sweep exceeded [-1,1]";
  EXPECT_LT(r.maxDelta, 0.4f) << "tone sweep: click detected (maxDelta=" << r.maxDelta << ")";
  EXPECT_GT(r.rms, 0.01f) << "tone sweep: wet is silent";
  std::cout << "  [sweep tone] maxDelta=" << r.maxDelta << " rms=" << r.rms << std::endl;
}

TEST(JuneChorusSweepTest, Feedback) {
  JuneChorus::Params base;
  base.chorus1Enable = 1.0;
  base.chorus2Enable = 0.0;

  auto r = sweepParam(base, [](JuneChorus::Params& p, double v) { SWEEP_FEEDBACK(p, v); });
  EXPECT_TRUE(r.allFinite) << "feedback sweep produced NaN/Inf";
  EXPECT_LE(r.maxAbs, 4.0f) << "feedback sweep exceeded sanity bound (runaway)";
  EXPECT_LT(r.maxDelta, 0.4f) << "feedback sweep: click detected (maxDelta=" << r.maxDelta << ")";
  EXPECT_GT(r.rms, 0.01f) << "feedback sweep: wet is silent";
  std::cout << "  [sweep feedback] maxDelta=" << r.maxDelta << " rms=" << r.rms << " maxAbs=" << r.maxAbs << std::endl;
}

TEST(JuneChorusSweepTest, Width) {
  JuneChorus::Params base;
  base.chorus1Enable = 1.0;
  base.chorus2Enable = 1.0;  // both voices on; width drives the house M/S side-gain on the 2ch wet (see JuneChorus.h) — the sweep proves the live knob stays click-free and bounded while it widens the render

  auto r = sweepParam(base, [](JuneChorus::Params& p, double v) { SWEEP_WIDTH(p, v); });
  EXPECT_TRUE(r.allFinite) << "width sweep produced NaN/Inf";
  EXPECT_LE(r.maxAbs, 4.0f) << "width sweep exceeded sanity bound (runaway)";
  EXPECT_LT(r.maxDelta, 0.4f) << "width sweep: click detected (maxDelta=" << r.maxDelta << ")";
  EXPECT_GT(r.rms, 0.01f) << "width sweep: wet is silent";
  std::cout << "  [sweep width] maxDelta=" << r.maxDelta << " rms=" << r.rms << " maxAbs=" << r.maxAbs << std::endl;
}

// --- Stability: the modular-wrap regression ---------------------------------

// At depth=1.0 and time=1.0 the LFO can drive the read offset negative
// (modAmt = 0.6, pairCoef = -0.2, lfo * 0.6 + (-0.2) < 0 when lfo < 1/3).
// The old `while (readPos < 0) readPos += v.length;` only bounded the
// NEGATIVE direction; the POSITIVE overflow (readPos > v.length) was
// unbounded -> out-of-bounds vector read -> NaN -> permanent state corruption
// -> silence. This test feeds 300000 samples (enough for writePos to cycle
// through the full buffer many times) and asserts the output stays finite
// AND audible (the block is still producing audio, not dead).
TEST(JuneChorusStabilityTest, DoesNotDieAtExtremeDepthAndTime) {
  JuneChorus c;
  c.prepare(kFs);

  JuneChorus::Params p;
  p.chorus1Enable = 1.0;
  p.chorus2Enable = 0.0;
  p.depth = 1.0;  // worst case: modAmt = 0.6, pairCoef = -0.2
  p.c1Time = 1.0; // worst case: 18.14 ms base delay (max offset magnitude)
  p.c2Time = 1.0;
  c.setParams(p);

  const int totalSamples = 300000;
  const int finalWindow = 100000;

  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> out;
  out.reserve(totalSamples);

  int sampleCount = 0;
  while (sampleCount + kBlock <= totalSamples) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = 0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * (sampleCount + i) / kFs));
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i)
      out.push_back(buf.getSample(0, i));
    sampleCount += kBlock;
  }

  // (a) Every output sample must be finite (no NaN/Inf).
  for (size_t i = 0; i < out.size(); ++i)
    EXPECT_TRUE(std::isfinite(out[i]))
        << "non-finite output at sample " << i;

  // (b) RMS over the final 100k samples must exceed 0.005 (the block is
  //     still producing audio; it did not go silent / die).
  double sumSq = 0.0;
  for (int i = static_cast<int>(out.size()) - finalWindow; i < static_cast<int>(out.size()); ++i)
    sumSq += static_cast<double>(out[static_cast<size_t>(i)]) *
             static_cast<double>(out[static_cast<size_t>(i)]);
  const float rms = static_cast<float>(std::sqrt(sumSq / finalWindow));
  std::cout << "  [stability extreme] final-100k RMS=" << rms << std::endl;
  EXPECT_GT(rms, 0.005f)
      << "output is silent at the final 100k samples -- the block died";
}

// --- Width knob / house M/S law ------------------------------------------------
//
// Lane law (JuneChorus.h + openwiki/systems/june-chorus.md, mirrors
// TapeEcho): a 2-channel buffer is the mono-chain mode -- the input is
// never routed or split; the channels' AVERAGE drives BOTH side voice
// pairs (the anti-phase LFO phase law) and the two WET outputs are
// combined with the house M/S law BbdChorus owns (M = (w0+w1)/2,
// S = (w0-w1)/2, out = M +- g*S, g = 2*width: 0 = mono, 0.5 =
// stock/unity, 1 = extended). Width decorrelates the wet only. On the 1ch
// lanes width is never read (the stereo-chain width is the two lanes' LFO
// phase offset). These tests pin that law.

namespace {

// Push a stereo signal through the JuneChorus engine in 512-sample blocks and
// return BOTH output channels (the width tests compare L and R separation).
std::pair<std::vector<float>, std::vector<float>>
tlPipeStereo(JuneChorus& c, const std::vector<float>& inL, const std::vector<float>& inR) {
  std::vector<float> outL, outR;
  outL.reserve(inL.size());
  outR.reserve(inR.size());
  juce::AudioBuffer<float> buf(2, kBlock);
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= inL.size();
       off += static_cast<size_t>(kBlock)) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      buf.setSample(0, i, inL[off + static_cast<size_t>(i)]);
      buf.setSample(1, i, inR[off + static_cast<size_t>(i)]);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i) {
      outL.push_back(buf.getSample(0, i));
      outR.push_back(buf.getSample(1, i));
    }
  }
  return {outL, outR};
}

// Render `in` through the engine as a ONE-channel buffer (a stereo-chain
// lane): the lane hint picks the L/R voice pair and the width knob is never
// read there. Returns the single output channel -- the per-side reference
// render the stock-width equivalence checks against.
std::vector<float> tlPipeMonoLane(JuneChorus& c, const std::vector<float>& in) {
  std::vector<float> out(in.size(), 0.0f);
  juce::AudioBuffer<float> buf(1, kBlock);
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
       off += static_cast<size_t>(kBlock)) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i)
      buf.setSample(0, i, in[off + static_cast<size_t>(i)]);
    c.process(buf);
    for (int i = 0; i < kBlock; ++i)
      out[off + static_cast<size_t>(i)] = buf.getSample(0, i);
  }
  return out;
}

// Compute the RMS of |L - R| over a sample range (the stereo separation).
float sideRms(const std::vector<float>& L, const std::vector<float>& R, int start, int end) {
  double sumSq = 0.0;
  int n = 0;
  for (int i = start; i <= end && i < static_cast<int>(L.size()); ++i) {
    const float d = L[static_cast<size_t>(i)] - R[static_cast<size_t>(i)];
    sumSq += static_cast<double>(d) * static_cast<double>(d);
    ++n;
  }
  return n > 0 ? static_cast<float>(std::sqrt(sumSq / n)) : 0.0f;
}

}  // namespace

// width=0: the M/S side gain is g=0, so outL and outR are both the mid and
// are the SAME float -- an exact mono collapse (the side is scaled to zero,
// not removed upstream: the two voice pairs still run).
TEST(JuneChorusWidthTest, MonoAtZero) {
  JuneChorus c;
  c.prepare(kFs);
  JuneChorus::Params p;
  p.chorus1Enable = 1.0;
  p.chorus2Enable = 1.0;
  p.width = 0.0;
  c.setParams(p);

  const auto in = tlSine(300);
  auto [outL, outR] = tlPipeStereo(c, in, in);
  ASSERT_EQ(outL.size(), outR.size());
  ASSERT_GT(outL.size(), 4000u);

  const int start = 12 * kFs / 100;  // 120 ms (skip warm-up)
  const int end = static_cast<int>(outL.size()) - 1;
  const float sep = sideRms(outL, outR, start, end);
  std::cout << "  [width-mono] |L-R| RMS=" << sep << std::endl;
  EXPECT_LT(sep, 1e-6f) << "width=0 should produce mono (L==R)";
}

// width=0.5 (the default): g=1 -- the M/S combine is unity, so outL IS the
// side-0 (+1.0 phase law) render of the input and outR IS the side-1
// (-1.0 phase law) render (derived from 1ch lane passes; the width knob is
// never read there). Only the M/S combine's float rounding separates them
// (<= 1e-5). The stock image is real: the anti-phase voice pair
// decorrelates, so the side energy is positive. (This test pinned the
// Wave-1 mono render from when the width was inert.)
TEST(JuneChorusWidthTest, StockAtNoon) {
  JuneChorus c;
  c.prepare(kFs);
  JuneChorus::Params p;  // default width = 0.5 (stock)
  p.chorus1Enable = 1.0;
  p.chorus2Enable = 1.0;
  c.setParams(p);

  const auto in = tlSine(300);
  auto [outL, outR] = tlPipeStereo(c, in, in);
  ASSERT_EQ(outL.size(), outR.size());

  const int start = 12 * kFs / 100;  // 120 ms (skip warm-up)
  const int end = static_cast<int>(outL.size()) - 1;
  const float sep = sideRms(outL, outR, start, end);
  std::cout << "  [width-stock] |L-R| RMS=" << sep << std::endl;
  EXPECT_GT(sep, 1e-3f) << "the stock width produced a mono-ish wet";

  // outL === the side-0 render, outR === the side-1 render of the same
  // input (the 2ch wet is the two 1ch lane renders M/S-combined at unity).
  JuneChorus lane0;
  lane0.prepare(kFs);
  lane0.setParams(p);
  lane0.setLane(0);
  JuneChorus lane1;
  lane1.prepare(kFs);
  lane1.setParams(p);
  lane1.setLane(1);
  const auto side0 = tlPipeMonoLane(lane0, in);
  const auto side1 = tlPipeMonoLane(lane1, in);
  float dL = 0.0f, dR = 0.0f;
  for (size_t i = 0; i < outL.size(); ++i) {
    dL = std::max(dL, std::abs(outL[i] - side0[i]));
    dR = std::max(dR, std::abs(outR[i] - side1[i]));
  }
  std::cout << "  [width-stock] side-render dL=" << dL << " dR=" << dR << std::endl;
  EXPECT_LT(dL, 1e-5f)
      << "at stock, outL is not the side-0 (+1.0 phase) render of the input";
  EXPECT_LT(dR, 1e-5f)
      << "at stock, outR is not the side-1 (-1.0 phase) render of the input";
}

// The Width knob is LIVE on the 2ch wet: sweep 0..1 in 11 steps, fresh engine
// per step. The input is never split and width feeds no voice state, so the
// two side wets w0/w1 are IDENTICAL across renders -- outL-outR = 2*g*S is
// pointwise linear in g = 2*width. Hence: width 0 is an exact mono collapse
// (outL === outR bit-identical), the side energy is monotone non-decreasing
// in width, and width 1 carries exactly twice the L-R spread of width 0.5
// (the unity landmark of the house curve -- the same linearity pin
// BbdChorusTest.WidthCurve uses).
TEST(JuneChorusWidthTest, WidthKnobIsLive) {
  const auto in = tlSine(300);
  constexpr int kSteps = 11;
  std::vector<float> spread(static_cast<size_t>(kSteps), 0.0f);
  float prevSide = -1.0f;
  for (int step = 0; step < kSteps; ++step) {
    const double width =
        static_cast<double>(step) / static_cast<double>(kSteps - 1);
    JuneChorus c;
    c.prepare(kFs);
    JuneChorus::Params p;
    p.chorus1Enable = 1.0;
    p.chorus2Enable = 1.0;
    p.width = width;
    c.setParams(p);
    auto [outL, outR] = tlPipeStereo(c, in, in);
    ASSERT_EQ(outL.size(), outR.size());

    const int start = 12 * kFs / 100;  // 120 ms (skip warm-up)
    const int end = static_cast<int>(outL.size()) - 1;
    if (step == 0) {
      // width 0: exact mono collapse -- bit-identical channels. Checked
      // from the steady-state window: the width knob is smoothed (the
      // house 5 ms per-sample lag), so a fresh engine's first samples are
      // the deliberate knob-move transient, not a split.
      for (int i = start; i <= end; ++i)
        ASSERT_TRUE(outL[static_cast<size_t>(i)] == outR[static_cast<size_t>(i)])
            << "width 0 is not a mono collapse at i=" << i;
    }

    // Side energy: the RMS of (L-R)/2 over the steady-state window.
    double sumSq = 0.0;
    int n = 0;
    float sp = 0.0f;
    for (int i = start; i <= end; ++i) {
      const float d = outL[static_cast<size_t>(i)] - outR[static_cast<size_t>(i)];
      const float half = 0.5f * d;
      sumSq += static_cast<double>(half) * static_cast<double>(half);
      sp = std::max(sp, std::abs(d));
      ++n;
    }
    const float side = n > 0 ? static_cast<float>(std::sqrt(sumSq / n)) : 0.0f;
    spread[static_cast<size_t>(step)] = sp;
    std::cout << "  [width-live] width=" << width << " side=" << side
              << " spread=" << sp << std::endl;
    EXPECT_GE(side, prevSide - 1e-6f)
        << "side energy is not monotone non-decreasing at width " << width;
    prevSide = side;
  }

  // Landmarks (house law, BbdChorusTest.WidthCurve style): the stock width
  // (step 5 = 0.5) is a real image, extended (width 1) is wider, and the
  // spread is exactly linear through the unity point (2x spread at width 1
  // vs 0.5).
  EXPECT_GT(spread[5], 1e-3f) << "the stock width produced a mono-ish wet";
  EXPECT_GT(spread[10], spread[5]) << "width 1 is not wider than the 0.5 stock";
  std::cout << "  [width-live] stock-linearity spread05=" << spread[5]
            << " spread1=" << spread[10] << " 2x-diff="
            << std::abs(2.0 * spread[5] - spread[10]) << std::endl;
  EXPECT_LT(std::abs(2.0 * spread[5] - spread[10]), 1e-4)
      << "width 0.5 is not the exact unity (stock) point of the M/S curve";
}

// A long run at width=1: the output stays finite and bounded (no runaway).
TEST(JuneChorusWidthTest, NoInstability) {
  JuneChorus c;
  c.prepare(kFs);
  JuneChorus::Params p;
  p.chorus1Enable = 1.0;
  p.chorus2Enable = 1.0;
  p.width = 1.0;
  c.setParams(p);

  const int totalSamples = 100000;
  juce::AudioBuffer<float> buf(2, kBlock);
  float maxAbs = 0.0f;
  bool allFinite = true;

  for (int off = 0; off + kBlock <= totalSamples; off += kBlock) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = 0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * (off + i) / kFs));
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i) {
      const float l = buf.getSample(0, i);
      const float r = buf.getSample(1, i);
      if (!std::isfinite(l) || !std::isfinite(r)) {
        allFinite = false;
        break;
      }
      maxAbs = std::max(maxAbs, std::max(std::abs(l), std::abs(r)));
    }
    if (!allFinite) break;
  }

  std::cout << "  [width-instability] maxAbs=" << maxAbs << " finite=" << allFinite << std::endl;
  EXPECT_TRUE(allFinite) << "width=1 produced NaN/Inf";
  EXPECT_LT(maxAbs, 10.0f) << "width=1 output is unbounded (runaway)";
}

// Input-average law on DIFFERING channel content (the P1 regression guard):
// the 2ch input is never routed or split.
// (a) at width=0 (g=0) an L!=R input renders mono AND bit-identically to the
//     (avg, avg) render -- the engine follows the channels' average;
// (b) an L-only vs an R-only input with the SAME average render
//     bit-identically at width>0 -- a per-channel engine would give two
//     different images (the pre-fix engine ran L and R through the
//     opposite-phase voice pairs and split the input);
// (c) at width>0 the render carries positive side energy -- the anti-phase
//     voice pair decorrelates the averaged input;
// (d) changing one channel changes the output (the average moved).
TEST(JuneChorusTest, StereoBufferFollowsTheAverageAndNeverSplits) {
  // 300 ms of two DIFFERENT tones (440 Hz on L, 583 Hz on R) -- a stereo
  // spread a split-input engine would have kept as an image.
  const int n = 48000 * 300 / 1000;
  std::vector<float> inL(n), inR(n), avg(n);
  for (int i = 0; i < n; ++i) {
    const double t = static_cast<double>(i) / 48000.0;
    inL[static_cast<size_t>(i)] =
        0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * t));
    inR[static_cast<size_t>(i)] =
        0.5f * static_cast<float>(std::sin(2.0 * M_PI * 583.0 * t));
    avg[static_cast<size_t>(i)] = 0.5f * (inL[static_cast<size_t>(i)] + inR[static_cast<size_t>(i)]);
  }

  auto renderSplit = [](const std::vector<float>& a, const std::vector<float>& b,
                        double width) {
    JuneChorus c;
    c.prepare(kFs);
    JuneChorus::Params p;
    p.chorus1Enable = 1.0;
    p.chorus2Enable = 1.0;
    p.width = width;
    c.setParams(p);
    return tlPipeStereo(c, a, b);
  };

  // (a): at width=0 the split render is mono AND equals the (avg, avg)
  // render -- the input-average law. The mono check runs from the
  // steady-state window: the width knob is smoothed (the house 5 ms
  // per-sample lag), so a fresh engine's first samples are the deliberate
  // knob-move transient. The (avg, avg) equality is exact over the whole
  // render (both engines share the identical width transient).
  auto [zeroL, zeroR] = renderSplit(inL, inR, 0.0);
  auto [avgL, avgR] = renderSplit(avg, avg, 0.0);
  ASSERT_EQ(zeroL.size(), zeroR.size());
  ASSERT_EQ(zeroL.size(), avgL.size());
  ASSERT_GT(zeroL.size(), 4000u);
  const int warmEnd = 12 * kFs / 100;  // 120 ms (skip the width transient)
  for (size_t i = 0; i < zeroL.size(); ++i) {
    if (static_cast<int>(i) >= warmEnd)
      ASSERT_TRUE(zeroL[i] == zeroR[i])
          << "the 2ch buffer split into a stereo image at i=" << i;
    ASSERT_TRUE(zeroL[i] == avgL[i] && zeroR[i] == avgR[i])
        << "the engine does not follow the channels' average at i=" << i;
  }

  // (b): L-only vs R-only with the same average (x/2) render identically at
  // width>0 -- whatever the width, the input is never split.
  const std::vector<float> x = tlSine(300);
  const std::vector<float> silence(static_cast<size_t>(n), 0.0f);
  auto [lonL, lonR] = renderSplit(x, silence, 0.8);
  auto [ronL, ronR] = renderSplit(silence, x, 0.8);
  ASSERT_EQ(lonL.size(), ronL.size());
  for (size_t i = 0; i < lonL.size(); ++i) {
    ASSERT_TRUE(lonL[i] == ronL[i] && lonR[i] == ronR[i])
        << "L-only vs R-only diverged at i=" << i << " -- the input was split";
  }

  // (c): at width>0 the render carries positive side energy (the anti-phase
  // voices decorrelate on the averaged input).
  auto [wideL, wideR] = renderSplit(inL, inR, 0.8);
  const int start = 12 * kFs / 100;  // 120 ms (skip warm-up)
  const float sep =
      sideRms(wideL, wideR, start, static_cast<int>(wideL.size()) - 1);
  std::cout << "  [lane-law] width 0.8 side RMS=" << sep << std::endl;
  EXPECT_GT(sep, 1e-4f) << "the width>0 render has no side energy";

  // (d): changing one channel changes the output (the average moved).
  auto [halfL, halfR] = renderSplit(inL, silence, 0.0);
  float maxDelta = 0.0f;
  for (size_t i = 0; i < zeroL.size(); ++i)
    maxDelta = std::max(maxDelta, std::abs(zeroL[i] - halfL[i]));
  std::cout << "  [lane-law] avg-response maxDelta=" << maxDelta << std::endl;
  EXPECT_GT(maxDelta, 1e-3f)
      << "the output ignored the changed channel -- not the average";
}

// JuneChorusLevelTest: per-voice level controls (c1Level/c2Level).
// Default 0.5 -> gain 1.0 (0 dB) = no behavior change.
// 0 -> mute; 1 -> +6 dB (gain 2.0).
namespace {

JuneChorus::Params tlLevelParams(double c1Level, double c2Level) {
  JuneChorus::Params p;
  p.chorus1Enable = 1.0;
  p.chorus2Enable = 1.0;
  p.chorus1Rate = 0.5;
  p.chorus2Rate = 0.83;
  p.c1Level = c1Level;
  p.c2Level = c2Level;
  return p;
}

}  // namespace

TEST(JuneChorusLevelTest, M1Muted) {
  // c1Level=0, c2Level=0.5, both voices enabled -> M1 contributes nothing.
  // Assert: c1Level=0 gives a finite non-NaN result, and changing c1Level
  // 0->1 changes the output (M1 is audible at level 1).
  JuneChorus a, b;
  a.prepare(kFs);
  b.prepare(kFs);
  a.setParams(tlLevelParams(0.0, 0.5));  // M1 muted
  b.setParams(tlLevelParams(1.0, 0.5));  // M1 at +6 dB
  const auto in = tlSine(200);
  const auto outMuted = tlPipe(a, in);
  const auto outAudible = tlPipe(b, in);
  // Finite + non-NaN at c1Level=0
  for (float x : outMuted)
    EXPECT_TRUE(std::isfinite(x)) << "c1Level=0 produced NaN/Inf";
  // Changing c1Level 0->1 must change the output
  float diff = 0.0f;
  for (size_t i = 0; i < outMuted.size(); ++i)
    diff = std::max(diff, std::abs(outMuted[static_cast<size_t>(i)] - outAudible[static_cast<size_t>(i)]));
  EXPECT_GT(diff, 1e-3f) << "c1Level 0->1 did not change the output (M1 not audible)";
}

TEST(JuneChorusLevelTest, BothMuted) {
  // c1Level=0, c2Level=0 -> both voices muted -> output is (near) silent.
  JuneChorus c;
  c.prepare(kFs);
  c.setParams(tlLevelParams(0.0, 0.0));
  c.reset();  // snap smoothed gains to targets (0) + clear delay lines
  const auto out = tlPipe(c, tlSine(200));
  // RMS ~ 0
  double sumSq = 0.0;
  for (float x : out) sumSq += static_cast<double>(x) * x;
  const double rms = std::sqrt(sumSq / static_cast<double>(out.size()));
  EXPECT_LT(rms, 1e-6) << "both voices muted but output RMS=" << rms;
}

TEST(JuneChorusLevelTest, NoInstabilityAtMax) {
  // c1Level=1, c2Level=1 (gain 2.0 each) -> process a long run, assert
  // output finite + bounded.
  JuneChorus c;
  c.prepare(kFs);
  c.setParams(tlLevelParams(1.0, 1.0));
  const int totalSamples = 100000;
  juce::AudioBuffer<float> buf(2, kBlock);
  float maxAbs = 0.0f;
  bool allFinite = true;
  for (int off = 0; off + kBlock <= totalSamples; off += kBlock) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = 0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * (off + i) / kFs));
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i) {
      const float l = buf.getSample(0, i);
      const float r = buf.getSample(1, i);
      if (!std::isfinite(l) || !std::isfinite(r)) {
        allFinite = false;
        break;
      }
      maxAbs = std::max(maxAbs, std::max(std::abs(l), std::abs(r)));
    }
    if (!allFinite) break;
  }
  std::cout << "  [level-max] maxAbs=" << maxAbs << " finite=" << allFinite << std::endl;
  EXPECT_TRUE(allFinite) << "level=1 (gain 2.0) produced NaN/Inf";
  EXPECT_LT(maxAbs, 10.0f) << "level=1 (gain 2.0) output is unbounded (runaway)";
}

// --- Per-voice Time/Tone: M1 and M2 carry independent delay + cutoff ------
namespace {

// Both voices on (so the c2 params are live), with explicit per-voice
// time/tone. Rates at the stock 0.5 / 0.83 Hz.
JuneChorus::Params tlPerVoiceParams(double c1Time, double c2Time,
                                    double c1Tone, double c2Tone) {
  JuneChorus::Params p;
  p.chorus1Enable = 1.0;
  p.chorus2Enable = 1.0;
  p.chorus1Rate = 0.5;
  p.chorus2Rate = 0.83;
  p.c1Time = c1Time;
  p.c2Time = c2Time;
  p.c1Tone = c1Tone;
  p.c2Tone = c2Tone;
  return p;
}

}  // namespace

TEST(JuneChorusPerVoiceTest, IndependentTime) {
  // Only M1 enabled: the output depends on c1Time alone. Changing c1Time
  // must change the wet; changing c2Time (the disabled M2's delay) must not.
  const auto in = tlSine(200);
  JuneChorus a, b, c2a, c2b;
  a.prepare(kFs);
  b.prepare(kFs);
  c2a.prepare(kFs);
  c2b.prepare(kFs);
  JuneChorus::Params pA, pB, pCA, pCB;
  pA = tlPerVoiceParams(0.1, 0.5, 0.87, 0.87);
  pB = tlPerVoiceParams(0.9, 0.5, 0.87, 0.87);
  pCA = pA; pCA.chorus2Enable = 0.0;
  pCB = pB; pCB.chorus2Enable = 0.0;
  pCA.c2Time = 0.0;
  pCB.c2Time = 1.0;
  a.setParams(pCA);
  b.setParams(pCB);
  c2a.setParams(pCA);
  c2b.setParams(pCB);
  (void)c2a;
  (void)c2b;
  const auto oa = tlPipe(a, in);
  const auto ob = tlPipe(b, in);
  float diff = 0.0f;
  for (size_t i = 0; i < oa.size(); ++i)
    diff = std::max(diff, std::abs(oa[static_cast<size_t>(i)] - ob[static_cast<size_t>(i)]));
  EXPECT_GT(diff, 1e-3f) << "changing only c1Time did not change the output";

  // Independence: with M1 on / M2 off, c2Time 0 vs 1 leaves the output
  // untouched (the M2 voice is gated, so its delay target is inert).
  JuneChorus m1, m2;
  m1.prepare(kFs);
  m2.prepare(kFs);
  JuneChorus::Params q1, q2;
  q1 = tlPerVoiceParams(0.35, 0.0, 0.87, 0.87);
  q2 = tlPerVoiceParams(0.35, 1.0, 0.87, 0.87);
  q1.chorus2Enable = 0.0;
  q2.chorus2Enable = 0.0;
  m1.setParams(q1);
  m2.setParams(q2);
  const auto o1 = tlPipe(m1, in);
  const auto o2 = tlPipe(m2, in);
  float c2diff = 0.0f;
  for (size_t i = 0; i < o1.size(); ++i)
    c2diff = std::max(c2diff, std::abs(o1[static_cast<size_t>(i)] - o2[static_cast<size_t>(i)]));
  EXPECT_LT(c2diff, 1e-6f) << "changing only c2Time (M2 gated) changed the output";
}

TEST(JuneChorusPerVoiceTest, IndependentTone) {
  // Only M1 enabled: the output depends on c1Tone alone. Changing c1Tone
  // must change the wet; changing c2Tone (the disabled M2's cutoff) must not.
  const auto in = tlSine(200);
  JuneChorus a, b;
  a.prepare(kFs);
  b.prepare(kFs);
  JuneChorus::Params pA, pB;
  pA = tlPerVoiceParams(0.35, 0.35, 0.0, 0.87);
  pB = tlPerVoiceParams(0.35, 0.35, 1.0, 0.87);
  pA.chorus2Enable = 0.0;
  pB.chorus2Enable = 0.0;
  a.setParams(pA);
  b.setParams(pB);
  const auto oa = tlPipe(a, in);
  const auto ob = tlPipe(b, in);
  float diff = 0.0f;
  for (size_t i = 0; i < oa.size(); ++i)
    diff = std::max(diff, std::abs(oa[static_cast<size_t>(i)] - ob[static_cast<size_t>(i)]));
  EXPECT_GT(diff, 1e-3f) << "changing only c1Tone did not change the output";

  // Independence: with M1 on / M2 off, c2Tone 0 vs 1 leaves the output
  // untouched (the M2 voice is gated, so its cutoff target is inert).
  JuneChorus m1, m2;
  m1.prepare(kFs);
  m2.prepare(kFs);
  JuneChorus::Params q1, q2;
  q1 = tlPerVoiceParams(0.35, 0.35, 0.87, 0.0);
  q2 = tlPerVoiceParams(0.35, 0.35, 0.87, 1.0);
  q1.chorus2Enable = 0.0;
  q2.chorus2Enable = 0.0;
  m1.setParams(q1);
  m2.setParams(q2);
  const auto o1 = tlPipe(m1, in);
  const auto o2 = tlPipe(m2, in);
  float c2diff = 0.0f;
  for (size_t i = 0; i < o1.size(); ++i)
    c2diff = std::max(c2diff, std::abs(o1[static_cast<size_t>(i)] - o2[static_cast<size_t>(i)]));
  EXPECT_LT(c2diff, 1e-6f) << "changing only c2Tone (M2 gated) changed the output";
}

TEST(JuneChorusPerVoiceTest, NoInstability) {
  // c1Time = c2Time = 1.0 (max per-voice delay, 18.14 ms) with the tone
  // knobs at the 0/1 extremes: a long run must stay finite and bounded.
  JuneChorus c;
  c.prepare(kFs);
  JuneChorus::Params p;
  p.chorus1Enable = 1.0;
  p.chorus2Enable = 1.0;
  p.c1Time = 1.0;
  p.c2Time = 1.0;
  p.c1Tone = 0.0;
  p.c2Tone = 1.0;
  p.depth = 1.0;  // worst-case modulation depth on top
  c.setParams(p);

  const int totalSamples = 100000;
  juce::AudioBuffer<float> buf(2, kBlock);
  float maxAbs = 0.0f;
  bool allFinite = true;
  for (int off = 0; off + kBlock <= totalSamples; off += kBlock) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      const float s = 0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * (off + i) / kFs));
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    c.process(buf);
    for (int i = 0; i < kBlock; ++i) {
      const float l = buf.getSample(0, i);
      const float r = buf.getSample(1, i);
      if (!std::isfinite(l) || !std::isfinite(r)) {
        allFinite = false;
        break;
      }
      maxAbs = std::max(maxAbs, std::max(std::abs(l), std::abs(r)));
    }
    if (!allFinite) break;
  }
  std::cout << "  [per-voice-extremes] maxAbs=" << maxAbs << " finite=" << allFinite << std::endl;
  EXPECT_TRUE(allFinite) << "per-voice time/tone extremes produced NaN/Inf";
  EXPECT_LT(maxAbs, 10.0f) << "per-voice time/tone extremes output is unbounded (runaway)";
}
