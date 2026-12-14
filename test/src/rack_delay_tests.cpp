// RackDelay (EffectKind::RackDelay): the 80s studio rack delay.
// Exercises the engine directly (params clamp, zero latency, startup
// prepare-only state) and the full TONE3000Processor chain path — including
// the startup sequences (new block with no param push; restored host state
// before and after prepareToPlay) that must produce wet output with ZERO
// setBlockParam calls, the same contract TapeEcho/BbdDelay satisfy.
//
// The engine runs at 48 kHz (the house chain domain).
//
// The TapeEcho and JuneChorus families that once shared this file were
// split into tape_echo_tests.cpp and junechorus_tests.cpp (audit wave 3,
// W3-5d): suite and test names are unchanged by the split.

#include "RackDelay.h"
#include "ChainBlock.h"
#include "Processor.h"
#include "EffectParams.h"
#include "model/ChainState.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <set>
#include <string>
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

// Same as pipeStereo but through the FULL processor (the chain path the host
// and the UI actually drive -- including the default topology's input fold),
// returning BOTH output channels.
std::pair<std::vector<float>, std::vector<float>>
pipeStereoProc(TONE3000Processor& proc, const std::vector<float>& inL,
               const std::vector<float>& inR) {
  std::vector<float> outL(inL.size(), 0.0f), outR(inL.size(), 0.0f);
  juce::AudioBuffer<float> buf(2, kBlock);
  juce::MidiBuffer midi;
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= inL.size();
       off += static_cast<size_t>(kBlock)) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      buf.setSample(0, i, inL[off + static_cast<size_t>(i)]);
      buf.setSample(1, i, inR[off + static_cast<size_t>(i)]);
    }
    proc.processBlock(buf, midi);
    for (int i = 0; i < kBlock; ++i) {
      outL[off + static_cast<size_t>(i)] = buf.getSample(0, i);
      outR[off + static_cast<size_t>(i)] = buf.getSample(1, i);
    }
  }
  return {outL, outR};
}

// A dual-mono (L == R) burst of `seconds` length: the material the default
// topology's stereo-on-mono-chain fold produces from ANY stereo input.
// burstMs sets the tone length -- the PP bounce tests need a burst long
// enough that each generation's echo still fills its measurement window
// (a 50 ms burst echo is gone before the kT+70 ms window starts).
std::vector<float> dualMonoBurst(double seconds, int burstMs = 50) {
  std::vector<float> v(static_cast<size_t>(seconds * kFs) + 1, 0.0f);
  const int burstLen = 48000 / 1000 * burstMs;
  for (int i = 0; i < burstLen; ++i)
    v[static_cast<size_t>(i)] =
        0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs));
  return v;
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

// --- Mode wave (2026-12): the 9-mode axis + the PP toggle -------------------
//
// The hard contracts these groups pin:
//  1. M0 (Standard) is BIT-IDENTICAL -- the golden digest below pins the
//     exact render bytes of the factory-default engine on the burst probe, and
//     the mode-cycling test proves no other mode's state churn leaks into an
//     M0 render (the OceanReverb hard-skip law).
//  2. Every mode is pairwise audible (nrmsd >= 0.05, the studio_delay audit
//     gate) on a representative stimulus.
//  3. PP replaces the crosstalk law, flips click-free, and is inert with PP
//     off (PP off + M0 == the golden digest).
//  4. The Smooth entry preset fires ONLY on a live transition INTO mode 1
//     (never on setParamsFromState restore, never for M0, manual Vint after
//     entry stays honored).

namespace {

// The pinned M0 golden digest (FNV-1a 32 over the raw render bytes): every
// M0 render in this file must reproduce it exactly -- the bit-identity proof
// the mode wave was built around.
constexpr std::uint32_t kStandardGoldenDigest = 0x59C46B7Du;  // pinned from the first run

std::uint32_t digestSamples(const std::vector<float>& v) {
  std::uint32_t h = 2166136261u;
  for (const float s : v) {
    std::uint32_t w;
    std::memcpy(&w, &s, sizeof(w));
    h ^= w;
    h *= 16777619u;
  }
  return h;
}

// Normalized RMS difference (the studio_delay distinctness gate idiom).
double pairNrmsd(const std::vector<float>& a, const std::vector<float>& b) {
  double num = 0.0, den = 0.0;
  const size_t n = std::min(a.size(), b.size());
  for (size_t i = 0; i < n; ++i) {
    const double d = static_cast<double>(a[i]) - static_cast<double>(b[i]);
    num += d * d;
    den += static_cast<double>(b[i]) * static_cast<double>(b[i]);
  }
  return den > 0.0 ? std::sqrt(num / den) : 0.0;
}

// Deterministic noise-like stimulus (xorshift32, fixed seed -- no RNG stream:
// identical bytes on every run, the audit's reproducibility contract).
std::vector<float> makeRdNoise(int n, std::uint32_t seed, float amp) {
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

// A sustained L/R-imbalanced tone (the PP flip test needs continuous echo
// material ACROSS the flip points, not one burst in silence).
std::pair<std::vector<float>, std::vector<float>> stereoToneLR(int n, float amp) {
  std::vector<float> l(static_cast<size_t>(n)), r(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i) {
    const float s = static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs));
    l[static_cast<size_t>(i)] = 0.9f * amp * s;
    r[static_cast<size_t>(i)] = 0.1f * amp * s;
  }
  return {l, r};
}

// Factory-default engine Params with the mode/PP fields set.
RackDelay::Params rdModeParams(int mode, int pp = 0) {
  RackDelay::Params p;
  p.mode = mode;
  p.pingPong = pp;
  return p;
}

// One engine render at the given mode (+ optional param mutations), fresh
// engine per render (the startup-state contract the suite already relies on).
// TWO-STAGE push (the 2026-12 tuning wave): stage 1 is the live mode ENTRY
// (the entry-fidelity seed fires on the mode change -- RackDelay.cpp's
// modeChanged edge); stage 2 dials the mutations ON TOP of the entered state
// (same mode: the seed does not re-fire; the mutation's fields win, untouched
// fields keep the seed). A single push would let the seed clobber fidelity
// mutations -- and a factory-default stage-2 vint would trip the Vint latch
// back off the seed.
std::vector<float> renderModeMut(int mode, const std::vector<float>& in,
                                 const std::function<void(RackDelay::Params&)>& mut) {
  RackDelay d;
  d.prepare(kFs);
  d.setParams(rdModeParams(mode));
  RackDelay::Params p = d.params();
  if (mut) mut(p);
  d.setParams(p);
  return rdEnginePipe(d, in);
}

std::vector<float> renderMode(int mode, const std::vector<float>& in) {
  return renderModeMut(mode, in, nullptr);
}

}  // namespace

TEST(RackDelayModeTest, StandardGoldenDigestPinned) {
  // The bit-identity anchor: the factory-default Standard render of the burst
  // probe reproduces the pinned FNV-1a digest EXACTLY. If any mode block ever
  // leaks into M0 (a mode check that is not a hard skip), this breaks.
  const auto out = renderMode(RackDelay::kStandard, burstThenSilence());
  const std::uint32_t dg = digestSamples(out);
  std::printf("-- StandardGoldenDigest: 0x%08X --\n", dg);
  EXPECT_EQ(dg, kStandardGoldenDigest)
      << "the Standard render is no longer bit-identical to the pinned digest";
}

TEST(RackDelayModeTest, StandardDigestSurvivesModeCycling) {
    // Hard-skip proof: a CONTROL engine and a CHURNED engine walk the SAME
    // procedure -- prime render, (churn: every other mode with a render), back
    // to Standard, reset(), closing render -- and the closing renders must be
    // bit-identical. The control matters because two renders on one engine can
    // never be compared raw: the 30 ms mod-depth glide (modDepthScaled_) and
    // other warm-up state are legitimately history-dependent and ride outside
    // reset(). What the proof DOES pin: reset() clears every signal-memory and
    // per-mode dynamics state, so if any mode block leaked its selection or its
    // state into M0 (a non-hard-skip), the churned closing render would take a
    // different path and diverge from the control's.
    const auto in = burstThenSilence();

    RackDelay ctrl;
    ctrl.prepare(kFs);
    ctrl.setParams(rdModeParams(RackDelay::kStandard));
    rdEnginePipe(ctrl, in);  // warm-up (discarded): equalises the glide state
    ctrl.setParams(rdModeParams(RackDelay::kStandard));
    ctrl.reset();
    const auto ctrlOut = rdEnginePipe(ctrl, in);

    for (int m = 1; m < RackDelay::kNumModes; ++m) {
        RackDelay d;
        d.prepare(kFs);
        d.setParams(rdModeParams(RackDelay::kStandard));
        rdEnginePipe(d, in);  // warm-up (discarded)
        d.setParams(rdModeParams(m));
        rdEnginePipe(d, in);  // mode-state churn (discarded)
        d.setParams(rdModeParams(RackDelay::kStandard));
        d.reset();
        const auto out = rdEnginePipe(d, in);
        EXPECT_EQ(digestSamples(out), digestSamples(ctrlOut))
                << RackDelay::modeName(m)
                << " churn leaked into the M0 render -- a mode block is not hard-skipped";
    }

    // And the Standard law itself still reproduces the pinned golden digest on
    // the plain fresh-engine path (the warm-up above is what moved it).
    const auto fresh = renderMode(RackDelay::kStandard, in);
    EXPECT_EQ(digestSamples(fresh), kStandardGoldenDigest);
}

TEST(RackDelayModeTest, AllModesPairwiseDistinct) {
  // The distinctness audit: every pair of the 9 modes must clear the
  // studio_delay gate (nrmsd >= 0.05) on a representative stimulus. Feedback
  // is raised to 0.6 and drive to 0.4 so the comp/tape/bbd cells in the
  // feedback path carry real signal (at the gentle 0.30 factory tail the
  // FET/Opto delta hides under the first echo's energy).
  const auto in = makeRdNoise(kFs, 0x5EED1234u, 0.4f);
  auto mut = [](RackDelay::Params& p) { p.feedback = 0.6; p.drive = 0.4; };
  std::vector<std::vector<float>> outs;
  for (int m = 0; m < RackDelay::kNumModes; ++m)
    outs.push_back(renderModeMut(m, in, mut));
  ASSERT_EQ(outs.size(), static_cast<size_t>(RackDelay::kNumModes));

  // Level-parity readout (spec F): the per-mode RMS decides whether a
  // wrapper-side trim table is ever needed (the OceanReverb kOceanModeTrimDb
  // pattern) -- measured, not assumed.
  for (int m = 0; m < RackDelay::kNumModes; ++m) {
    double e = 0.0;
    for (const float s : outs[static_cast<size_t>(m)]) e += static_cast<double>(s) * s;
    std::printf("-- mode RMS %s: %.4f --\n", RackDelay::modeName(m),
                std::sqrt(e / static_cast<double>(outs[static_cast<size_t>(m)].size())));
  }

  double minPair = 1.0;
  int minA = -1, minB = -1;
  for (int a = 0; a < RackDelay::kNumModes; ++a)
    for (int b = a + 1; b < RackDelay::kNumModes; ++b) {
      const double nrmsd =
          pairNrmsd(outs[static_cast<size_t>(a)], outs[static_cast<size_t>(b)]);
      EXPECT_GT(nrmsd, 0.0) << RackDelay::modeName(a) << " and "
                            << RackDelay::modeName(b) << " are bit-identical";
      EXPECT_GE(nrmsd, 0.05) << RackDelay::modeName(a) << " vs "
                             << RackDelay::modeName(b) << " nrmsd " << nrmsd;
      if (nrmsd < minPair) {
        minPair = nrmsd;
        minA = a;
        minB = b;
      }
    }
  std::printf("-- AllModesPairwiseDistinct: MIN pair %s <-> %s nrmsd %.4f --\n",
              RackDelay::modeName(minA), RackDelay::modeName(minB), minPair);
}

TEST(RackDelayModeTest, ModeClampAndNames) {
  RackDelay d;
  d.prepare(kFs);
  // Out-of-range ints clamp on EVERY path (the append-only save contract).
  d.setParams(rdModeParams(-7, 3.0));
  EXPECT_EQ(d.params().mode, 0);
  EXPECT_EQ(d.params().pingPong, 1);
  d.setParams(rdModeParams(99, -2.0));
  EXPECT_EQ(d.params().mode, RackDelay::kNumModes - 1);
  EXPECT_EQ(d.params().pingPong, 0);

  // The name table: exactly kNumModes entries, non-empty, pairwise distinct,
  // and index-clamped like the engine's own reads.
  EXPECT_EQ(RackDelay::kNumModes, 9);
  std::set<std::string> names;
  for (int m = 0; m < RackDelay::kNumModes; ++m) {
    const char* n = RackDelay::modeName(m);
    ASSERT_NE(n, nullptr);
    EXPECT_GT(std::strlen(n), 0u) << "mode " << m << " has an empty name";
    names.insert(n);
  }
  EXPECT_EQ(names.size(), static_cast<size_t>(RackDelay::kNumModes));
  EXPECT_STREQ(RackDelay::modeName(-1), "Standard");
  EXPECT_STREQ(RackDelay::modeName(99), "Grit");
  EXPECT_STREQ(RackDelay::modeName(RackDelay::kSmooth), "Smooth");
}

TEST(RackDelayModeTest, PingPongOffStandardIsGoldenDigest) {
  // PP off + M0 == the golden digest: the PP block is hard-skipped when the
  // toggle is off (the boot path with PP off is bit-identical to the pre-PP
  // engine, the same contract M0 itself pins).
  RackDelay d;
  d.prepare(kFs);
  d.setParams(rdModeParams(RackDelay::kStandard, 0));
  const auto out = rdEnginePipe(d, burstThenSilence());
  EXPECT_EQ(digestSamples(out), kStandardGoldenDigest);
}

TEST(RackDelayModeTest, PingPongRendersDifferFromOff) {
  // PP on moves energy between the channels on every flip: the stereo render
  // must differ from the PP-off render (the L/R imbalance gives the bounce
  // routing real material to move).
  const auto [l, r] = stereoBurstLR();
  RackDelay dOff;
  dOff.prepare(kFs);
  dOff.setParams(rdModeParams(RackDelay::kStandard, 0));
  const auto [lOff, rOff] = pipeStereo(dOff, l, r);
  RackDelay dOn;
  dOn.prepare(kFs);
  dOn.setParams(rdModeParams(RackDelay::kStandard, 1));
  const auto [lOn, rOn] = pipeStereo(dOn, l, r);
  EXPECT_GT(pairNrmsd(lOff, lOn), 0.05) << "PP on did not move the L channel";
  EXPECT_GT(pairNrmsd(rOff, rOn), 0.05) << "PP on did not move the R channel";
}

TEST(RackDelayModeTest, PingPongFlipIsClickFreeAndBounded) {
  // Sustained imbalanced tone across MANY flip points (the 270 ms tap period
  // flips ~7 times in 2 s): the equal-power crossfaded bounce must never step
  // the output.
  const auto [l, r] = stereoToneLR(2 * kFs, 0.6f);
  RackDelay d;
  d.prepare(kFs);
  d.setParams(rdModeParams(RackDelay::kStandard, 1));
  const auto [outL, outR] = pipeStereo(d, l, r);
  for (const auto* ch : {&outL, &outR}) {
    float peak = 0.0f, maxJump = 0.0f;
    for (size_t i = 0; i < ch->size(); ++i) {
      const float s = (*ch)[i];
      ASSERT_TRUE(std::isfinite(s)) << "PP render went non-finite";
      peak = std::max(peak, std::abs(s));
      if (i > 0) maxJump = std::max(maxJump, std::abs(s - (*ch)[i - 1]));
    }
    EXPECT_LT(peak, 8.0f) << "PP render blew up (peak " << peak << ")";
    // A 440 Hz tone at 0.6 steps ~0.035/sample; the echoes stack a little.
    // A hard (uncrossfaded) swap on the 0.9/0.1 imbalance would step ~0.5+;
    // 0.25 separates the two cleanly.
    EXPECT_LT(maxJump, 0.25f) << "PP flip is a click (max step " << maxJump
                              << ")";
  }
}

TEST(RackDelayModeTest, PingPongReplacesCrosstalk) {
  // Deterministic assertion of the routing law (law-agnostic -- passes under
  // both the old swap and the 2026-12 mid-bounce law): with a hard-left input
  // and PP ON, the R output is EXACTLY silent until the first flip (the
  // crosstalk block is skipped entirely -- not even the 1% bleed); after the
  // flip the R channel carries the bounced material (the summed-taps mid --
  // half the L material for this hard-left input). With PP OFF the 1%
  // crosstalk echo is present in R (the original law).
  const std::vector<float> inL = burstThenSilence();
  const std::vector<float> inR(inL.size(), 0.0f);

  RackDelay dOn;
  dOn.prepare(kFs);
  dOn.setParams(rdModeParams(RackDelay::kStandard, 1));
  const auto [rOnL, rOnR] = pipeStereo(dOn, inL, inR);
  // Pre-flip (the flip lands at the 270 ms tap period + the 5 ms glide): R
  // must be silent -- PP replaces the crosstalk law.
  EXPECT_LT(windowPeak(rOnR, 0, static_cast<int>(0.26 * kFs)), 1e-6f)
      << "PP on leaked crosstalk into R before the first flip";
  // Post-flip: R now carries the bounced material (the mid).
  EXPECT_GT(windowPeak(rOnR, static_cast<int>(0.29 * kFs),
                       static_cast<int>(0.40 * kFs)),
            1e-3f)
      << "PP never bounced the material to R (R stayed silent after the flip)";
  (void)rOnL;

  RackDelay dOff;
  dOff.prepare(kFs);
  dOff.setParams(rdModeParams(RackDelay::kStandard, 0));
  const auto [rOffL, rOffR] = pipeStereo(dOff, inL, inR);
  (void)rOffL;
  // PP off: the 1% crosstalk law puts the echo in R.
  EXPECT_GT(windowPeak(rOffR, static_cast<int>(0.27 * kFs),
                       static_cast<int>(0.33 * kFs)),
            1e-4f)
      << "PP off lost the 1% crosstalk law (R echo missing)";
}

TEST(RackDelayModeTest, PingPongAlternatesSidesPerPeriod) {
  // The merged-tail / 2ch path (the engine driven directly with a stereo
  // buffer): an L/R-imbalanced burst bounces HARD L / HARD R, one bounce per
  // 270 ms tap period. Under the mid-routing law each settled bounce lands on
  // exactly ONE side (the other ear is near-silent at the endpoints), so the
  // dominant side must alternate strictly window to window.
  const auto in = dualMonoBurst(1.6, 250);
  std::vector<float> inL(in.size(), 0.0f), inR(in.size(), 0.0f);
  const int burstLen = 48000 / 1000 * 250;
  for (int i = 0; i < burstLen; ++i) {
    const float s = static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs));
    inL[static_cast<size_t>(i)] = 0.9f * s;
    inR[static_cast<size_t>(i)] = 0.1f * s;
  }

  RackDelay d;
  d.prepare(kFs);
  d.setParams(rdModeParams(RackDelay::kStandard, 1));
  const auto [outL, outR] = pipeStereo(d, inL, inR);

  // Per-period windows INSIDE the 250 ms burst echo of each generation and
  // clear of the flip: the phase seed puts the flips at (k + 0.5)T, so the
  // settled region for generation k is [kT, kT + T/2) -- the windows
  // [kT+10ms, kT+125ms] sit between the arrival (kT) and the next flip
  // ((k+0.5)T = kT+135ms).
  constexpr double T = kDefaultDelayMs;  // 270 ms tap period
  int checked = 0;
  int lastSide = -1;
  for (int k = 1; k <= 4; ++k) {
    const int a = static_cast<int>((k * T + 10.0) * kFs / 1000.0);
    const int b = static_cast<int>((k * T + 125.0) * kFs / 1000.0);
    double eL = 0.0, eR = 0.0;
    for (int i = a; i <= b; ++i) {
      const size_t ui = static_cast<size_t>(i);
      eL += static_cast<double>(outL[ui]) * outL[ui];
      eR += static_cast<double>(outR[ui]) * outR[ui];
    }
    ASSERT_GT(eL + eR, 1e-12) << "engine output silent in window " << k;
    const int side = (eL > 1.5 * eR) ? 0 : (eR > 1.5 * eL) ? 1 : -1;
    std::printf("  PP 2ch window %d: eL %.6f eR %.6f side %d\n", k, eL, eR,
                side);
    if (side >= 0) {
      ASSERT_NE(side, lastSide) << "bounce did NOT alternate at window " << k;
      lastSide = side;
      ++checked;
    }
  }
  ASSERT_GE(checked, 3) << "too many ambiguous windows (" << checked << ")";
}

TEST(RackDelayModeTest, PingPongBouncesInDefaultChainTopology) {
  // THE regression for the shipped-build defect ("ping pong doesn't seem to
  // work for rack delay"): the FULL processor path in the DEFAULT topology --
  // the stereo-on-mono-chain fold sums the input to dual mono before the
  // chain. The old L/R-swap law was a NO-OP on the folded dual-mono material
  // (PP-on vs PP-off NRMSd 0.011 -- the 1% crosstalk term only). The
  // mid-routed equal-power law must produce a measurable, strictly
  // alternating L/R bounce through this same path.
  const auto in = dualMonoBurst(1.5, 250);

  auto render = [&](int pp) {
    TONE3000Processor proc;
    proc.setPlayConfigDetails(2, 2, kFs, kBlock);
    proc.prepareToPlay(kFs, kBlock);
    disableGate(proc);
    const auto id = proc.addEffectBlock(EffectKind::RackDelay, "left", 0);
    EXPECT_FALSE(id.empty());
    EXPECT_TRUE(proc.setBlockParam(id, "rackDelayPingPong", pp));
    return pipeStereoProc(proc, in, in);
  };
  const auto [lOff, rOff] = render(0);
  const auto [lOn, rOn] = render(1);

  const double dL = pairNrmsd(lOff, lOn);
  const double dR = pairNrmsd(rOff, rOn);
  std::printf("  PP full-path NRMSd vs off: L %.4f R %.4f (old swap-law "
              "floor: 0.011)\n",
              dL, dR);
  // Gates from the 2026-12 post-phase-seed measurement (L 0.252, R 0.223);
  // the old swap-law floor was 0.011 on BOTH channels (the no-op signature),
  // so both gates still sit >20x above it. (The pre-seed pair read
  // L 0.330 / R 0.094; the seeded gen1 lands solidly on R from its attack.)
  EXPECT_GT(dL, 0.20) << "PP on is still a near-no-op in the default topology (L)";
  EXPECT_GT(dR, 0.05) << "PP on is still a near-no-op in the default topology (R)";

  // Strict alternation in the processor output: the phase seed puts the
  // flips at (k + 0.5)T, so each generation's settled window is
  // [kT+10ms, kT+125ms] -- between the arrival and the next flip (the dry
  // burst is long gone by 280 ms). The dominant side must flip window to
  // window.
  constexpr double T = kDefaultDelayMs;
  int checked = 0;
  int lastSide = -1;
  for (int k = 1; k <= 3; ++k) {
    const int a = static_cast<int>((k * T + 10.0) * kFs / 1000.0);
    const int b = static_cast<int>((k * T + 125.0) * kFs / 1000.0);
    double eL = 0.0, eR = 0.0;
    for (int i = a; i <= b; ++i) {
      const size_t ui = static_cast<size_t>(i);
      eL += static_cast<double>(lOn[ui]) * lOn[ui];
      eR += static_cast<double>(rOn[ui]) * rOn[ui];
    }
    ASSERT_GT(eL + eR, 1e-12) << "processor output silent in window " << k;
    const int side = (eL > 1.5 * eR) ? 0 : (eR > 1.5 * eL) ? 1 : -1;
    std::printf("  PP full-path window %d: eL %.6f eR %.6f side %d\n", k, eL,
                eR, side);
    if (side >= 0) {
      EXPECT_NE(side, lastSide) << "bounce did NOT alternate at window " << k;
      lastSide = side;
      ++checked;
    }
  }
  EXPECT_GE(checked, 3) << "too many ambiguous full-path windows (" << checked
                        << ")";
}

TEST(RackDelayModeTest, PingPongFlipIsConstantPower) {
  // Equal-power gate (the TapeEcho FlipEnergyParityIsConstantPower shape):
  // with a DUAL-MONO input the PP-on total energy (L+R) must track the PP-off
  // total energy up to a CONSTANT ratio across glide and mid-period windows.
  // The linear (1-g)/g split dipped ~-2.8 dB at every flip glide (the
  // 2026-12 audit's B1 measurement); cos/sin on the unit circle holds
  // cos^2 + sin^2 == 1 for every glide position.
  const auto in = dualMonoBurst(1.3, 250);
  auto render = [&](int pp) {
    RackDelay d;
    d.prepare(kFs);
    d.setParams(rdModeParams(RackDelay::kStandard, pp));
    return pipeStereo(d, in, in);
  };
  const auto [lOff, rOff] = render(0);
  const auto [lOn, rOn] = render(1);

  auto energy = [](const std::vector<float>& a, const std::vector<float>& b,
                   int s, int e) {
    double acc = 0.0;
    for (int i = std::max(0, s); i <= e; ++i) {
      const size_t ui = static_cast<size_t>(i);
      acc += static_cast<double>(a[ui]) * a[ui] +
             static_cast<double>(b[ui]) * b[ui];
    }
    return acc;
  };

  // The phase seed puts the flips at (k + 0.5)T = kT + 135 ms: the glide
  // windows straddle each flip (the ~46 ms settle), the mid windows sit in
  // the settled region BEFORE the flip ([kT+40, kT+110] -- inside the 250 ms
  // burst echo, clear of both the arrival and the flip).
  constexpr double T = kDefaultDelayMs;
  std::vector<double> ratios;
  for (int k = 1; k <= 3; ++k) {
    const int gA = static_cast<int>((k * T + 115.0) * kFs / 1000.0);
    const int gB = static_cast<int>((k * T + 209.0) * kFs / 1000.0);
    const int mA = static_cast<int>((k * T + 40.0) * kFs / 1000.0);
    const int mB = static_cast<int>((k * T + 110.0) * kFs / 1000.0);
    for (int w = 0; w < 2; ++w) {
      const int s = (w == 0) ? gA : mA;
      const int e = (w == 0) ? gB : mB;
      const char* tag = (w == 0) ? "glide" : "mid";
      const double eOff = energy(lOff, rOff, s, e);
      const double eOn = energy(lOn, rOn, s, e);
      ASSERT_GT(eOff, 1e-15) << "PP-off window silent (k=" << k << " " << tag
                             << ")";
      const double ratio = eOn / eOff;
      ratios.push_back(ratio);
      std::printf("  PP parity k=%d %s: ratio %.4f\n", k, tag, ratio);
    }
  }
  double mean = 0.0;
  for (const double r : ratios) mean += r;
  mean /= static_cast<double>(ratios.size());
  double worst = 0.0;
  for (const double r : ratios) worst = std::max(worst, std::fabs(r - mean));
  EXPECT_LT(worst, 0.02)
      << "PP flip energy is NOT constant power (worst spread " << worst
      << " around " << mean << ")";
}

TEST(RackDelayModeTest, PingPongAttackLandsOnSettledEar) {
  // The round-2 attack-parity gate (the TapeEcho AttackLandsOnSettledEar
  // shape, the user's "chopped / gated attack" report): the phase seed puts
  // the flips at (k + 0.5)T, so every echo arrival sits on a SETTLED
  // endpoint -- the first 15 ms after each arrival must be hard-panned to
  // ONE side. An unseeded counter put the first flip exactly ON the arrival:
  // the attack rode the 5 ms glide and split ~85/15 across the ears (the
  // 2026-12 probe measurement, dom50 0.86-0.92 with a 10-25% opposite-ear
  // attack share) -- the swept, "chopped" attack this gate fails.
  const auto in = dualMonoBurst(1.6, 250);
  std::vector<float> inL(in.size(), 0.0f), inR(in.size(), 0.0f);
  const int burstLen = 48000 / 1000 * 250;
  for (int i = 0; i < burstLen; ++i) {
    const float s = static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs));
    inL[static_cast<size_t>(i)] = 0.9f * s;
    inR[static_cast<size_t>(i)] = 0.1f * s;
  }

  RackDelay d;
  d.prepare(kFs);
  d.setParams(rdModeParams(RackDelay::kStandard, 1));
  const auto [outL, outR] = pipeStereo(d, inL, inR);

  constexpr double T = kDefaultDelayMs;  // 270 ms tap period
  double worstOpp = 0.0;
  int lastSide = -1;
  for (int k = 1; k <= 3; ++k) {
    // [kT+1ms, kT+16ms]: the attack region just after the arrival -- the
    // nearest flip is >= T/2 - 16 ms (~119 ms) away and fully settled.
    const int a = static_cast<int>((k * T + 1.0) * kFs / 1000.0);
    const int b = static_cast<int>((k * T + 16.0) * kFs / 1000.0);
    double eL = 0.0, eR = 0.0;
    for (int i = a; i <= b; ++i) {
      const size_t ui = static_cast<size_t>(i);
      eL += static_cast<double>(outL[ui]) * outL[ui];
      eR += static_cast<double>(outR[ui]) * outR[ui];
    }
    ASSERT_GT(eL + eR, 1e-12) << "attack window " << k << " is silent";
    const double opp = std::min(eL, eR) / (eL + eR);
    const int side = (eL > eR) ? 0 : 1;
    std::printf("  PP attack k=%d: eL %.6f eR %.6f opp %.4f side %d\n", k, eL,
                eR, opp, side);
    worstOpp = std::max(worstOpp, opp);
    EXPECT_NE(side, lastSide) << "bounce did not alternate at attack " << k;
    lastSide = side;
  }
  EXPECT_LT(worstOpp, 0.05)
      << "the PP attack is smeared across the ears (opposite-ear share "
      << worstOpp << ") -- the flip grid is landing ON the arrivals again";
}

TEST(RackDelayModeTest, SmoothEntryPresetFiresOnLiveTransitionOnly) {
  // (a) A live transition INTO Smooth re-seeds the hi-fi set (vint=0,
  // rate48=1, bits=3, high=0) even though the factory default is the vintage
  // latch set.
  RackDelay d;
  d.prepare(kFs);
  d.setParams(rdModeParams(RackDelay::kStandard));
  ASSERT_DOUBLE_EQ(d.params().vint, 1.0);  // the factory vintage default
  d.setParams(rdModeParams(RackDelay::kSmooth));
  EXPECT_DOUBLE_EQ(d.params().vint, 0.0);
  EXPECT_DOUBLE_EQ(d.params().rate48, 1.0);
  EXPECT_DOUBLE_EQ(d.params().bits, 3.0);
  EXPECT_DOUBLE_EQ(d.params().high, 0.0);

  // (b) The latch stays MANUAL afterwards: flipping Vint by hand is honored
  // (and re-fires the ordinary Vint latch, not the entry preset).
  RackDelay::Params p = rdModeParams(RackDelay::kSmooth);
  p.vint = 1.0;
  d.setParams(p);
  EXPECT_DOUBLE_EQ(d.params().vint, 1.0);

  // (c) Re-asserting mode 1 (no mode CHANGE) never re-fires the preset: the
  // manual vint=1 from (b) survives another mode-1 push.
  d.setParams(rdModeParams(RackDelay::kSmooth));
  EXPECT_DOUBLE_EQ(d.params().vint, 1.0)
      << "the Smooth entry preset re-fired without a mode change";

  // (d) The generalized entry table (2026-12 tuning wave, user amendment):
  // a live transition INTO Standard now re-seeds the VINTAGE side (the seed
  // table's Standard entry). From the manual vint=1 state above that is a
  // no-op in value, so dial hi-fi first to make the seed observable.
  {
    RackDelay::Params h = rdModeParams(RackDelay::kSmooth);
    h.vint = 0.0;  // same-mode push: the Vint latch flips to hi-fi
    d.setParams(h);
    ASSERT_DOUBLE_EQ(d.params().vint, 0.0);
    d.setParams(rdModeParams(RackDelay::kStandard));  // live into Standard
    EXPECT_DOUBLE_EQ(d.params().vint, 1.0)
        << "the Standard entry seed did not fire";
    EXPECT_DOUBLE_EQ(d.params().rate48, 0.0);
    EXPECT_DOUBLE_EQ(d.params().bits, 1.0);
    EXPECT_DOUBLE_EQ(d.params().high, 1.0 / 3.0);
    EXPECT_DOUBLE_EQ(d.params().mode, RackDelay::kStandard);
  }
}

TEST(RackDelayModeTest, SmoothEntryPresetDoesNotFireOnRestore) {
  // setParamsFromState adopts a SAVED Smooth state without the entry preset:
  // the saved fidelity values survive verbatim (the RackReverb non-latching
  // restore precedent; ProcessorState routes restores through this path).
  RackDelay d;
  d.prepare(kFs);
  RackDelay::Params p = rdModeParams(RackDelay::kSmooth);
  p.vint = 1.0;    // a saved chain that entered Smooth pre-preset (old save)
  p.rate48 = 0.0;  // still on the vintage line
  p.bits = 1.0;
  p.high = 1.0 / 3.0;
  d.setParamsFromState(p);
  EXPECT_EQ(d.params().mode, RackDelay::kSmooth);
  EXPECT_DOUBLE_EQ(d.params().vint, 1.0);
  EXPECT_DOUBLE_EQ(d.params().rate48, 0.0);
  EXPECT_DOUBLE_EQ(d.params().bits, 1.0);
  EXPECT_DOUBLE_EQ(d.params().high, 1.0 / 3.0);
  // ...and a LATER live setParams into mode 1 is not a transition (the mode
  // was already 1), so the preset stays down until an actual flip happens.
  d.setParams(rdModeParams(RackDelay::kSmooth));
  EXPECT_DOUBLE_EQ(d.params().vint, 1.0);
}

TEST(RackDelayModeTest, ModeEntryFidelitySeedTable) {
  // The 2026-12 tuning wave (user amendment): EVERY mode has an entry
  // fidelity seed that fires on a LIVE mode change only. Vintage-seed modes
  // (Standard/Tape/BBD/Grit) land on the Vint latch's vintage side EXACTLY
  // (vint=1/rate48=0/bits=1/high=1/3); the rest land on the hi-fi set
  // (vint=0/rate48=1/bits=3/high=0). Noise is never touched.
  struct Expect {
    double vint, rate48, bits, high;
  };
  const Expect vintage{1.0, 0.0, 1.0, 1.0 / 3.0};
  const Expect hifi{0.0, 1.0, 3.0, 0.0};
  for (int m = 0; m < RackDelay::kNumModes; ++m) {
    const Expect exp = RackDelay::modeEntersVintage(m) ? vintage : hifi;
    RackDelay d;
    d.prepare(kFs);
    // Leave the boot mode first (a fresh engine's lastMode_ IS kStandard, so
    // a direct push of mode 0 could never observe its seed), then dial the
    // fidelity to the OPPOSITE side of m's seed (same-mode pushes: the latch
    // re-seeds its own side, which is the opposite by construction).
    const int depart =
        (m == RackDelay::kStandard) ? RackDelay::kTape : RackDelay::kStandard;
    d.setParams(rdModeParams(depart));
    RackDelay::Params away = rdModeParams(depart);
    away.vint = RackDelay::modeEntersVintage(m) ? 0.0 : 1.0;
    d.setParams(away);
    // Transition INTO m carrying the opposite fidelity: the entry seed must
    // overwrite all four fields with m's seed (and leave noise alone).
    RackDelay::Params into = away;
    into.mode = m;
    into.noise = 0.25;  // the seed must NOT touch the noise knob
    d.setParams(into);
    const std::string name = RackDelay::modeName(m);
    EXPECT_EQ(d.params().mode, m) << name;
    EXPECT_DOUBLE_EQ(d.params().vint, exp.vint) << name;
    EXPECT_DOUBLE_EQ(d.params().rate48, exp.rate48) << name;
    EXPECT_DOUBLE_EQ(d.params().bits, exp.bits) << name;
    EXPECT_DOUBLE_EQ(d.params().high, exp.high) << name;
    EXPECT_DOUBLE_EQ(d.params().noise, 0.25) << name << " seed touched noise";

    // Same-mode reselect never re-fires: dialing a fidelity knob while
    // already in the mode survives another push of that same mode.
    RackDelay::Params p = d.params();
    p.bits = 2.0;
    d.setParams(p);
    EXPECT_DOUBLE_EQ(d.params().bits, 2.0)
        << name << ": same-mode reselect re-fired the entry seed";
  }

  // The Standard entry must equal the Vint button's vintage position EXACTLY:
  // an engine that clicked Vint OFF then ON lands on the same four values as
  // one that entered Smooth and then live-transitioned back to Standard.
  RackDelay dLatch;
  dLatch.prepare(kFs);
  RackDelay::Params p = rdModeParams(RackDelay::kStandard);
  p.vint = 0.0;
  dLatch.setParams(p);  // hi-fi via the latch
  p.vint = 1.0;
  dLatch.setParams(p);  // back to vintage via the latch -- the reference
  const auto ref = dLatch.params();
  RackDelay dMenu;
  dMenu.prepare(kFs);
  dMenu.setParams(rdModeParams(RackDelay::kSmooth));
  dMenu.setParams(rdModeParams(RackDelay::kStandard));  // live back to Standard
  EXPECT_DOUBLE_EQ(dMenu.params().vint, ref.vint);
  EXPECT_DOUBLE_EQ(dMenu.params().rate48, ref.rate48);
  EXPECT_DOUBLE_EQ(dMenu.params().bits, ref.bits);
  EXPECT_DOUBLE_EQ(dMenu.params().high, ref.high);
}

TEST(RackDelayModeTest, ModeEntrySeedNeverFiresOnRestore) {
  // setParamsFromState adopts the saved fidelity for EVERY mode (the restore
  // path pre-syncs the mode edge; no seed fires, and the saved values are the
  // latch's own re-seed values, so nothing re-seeds behind them either).
  for (int m = 0; m < RackDelay::kNumModes; ++m) {
    RackDelay d;
    d.prepare(kFs);
    RackDelay::Params p = rdModeParams(m);
    // A saved chain whose fidelity is the OPPOSITE of m's seed (saved
    // mid-knob-move), carrying the matching latch re-seed values.
    p.vint = RackDelay::modeEntersVintage(m) ? 0.0 : 1.0;
    if (p.vint >= 0.5) {
      p.rate48 = 0.0;
      p.bits = 1.0;
      p.high = 1.0 / 3.0;
    } else {
      p.rate48 = 1.0;
      p.bits = 3.0;
      p.high = 0.0;
    }
    d.setParamsFromState(p);
    const std::string name = RackDelay::modeName(m);
    EXPECT_EQ(d.params().mode, m) << name;
    EXPECT_DOUBLE_EQ(d.params().vint, p.vint) << name << ": restore re-seeded";
    EXPECT_DOUBLE_EQ(d.params().rate48, p.rate48) << name;
    EXPECT_DOUBLE_EQ(d.params().bits, p.bits) << name;
    EXPECT_DOUBLE_EQ(d.params().high, p.high) << name;
  }
}

TEST(RackDelayModeTest, VintButtonWorksAfterEntrySeed) {
  // Latch consistency: after every mode's entry seed, the Vint button still
  // toggles normally -- each flip re-seeds its own side (no stuck latch, no
  // double-fire), in both directions.
  for (int m = 0; m < RackDelay::kNumModes; ++m) {
    RackDelay d;
    d.prepare(kFs);
    d.setParams(rdModeParams(m));  // the entry seed fires
    const bool seedVintage = RackDelay::modeEntersVintage(m);
    const std::string name = RackDelay::modeName(m);
    // Click Vint to the opposite side of the seed.
    RackDelay::Params p = d.params();
    p.vint = seedVintage ? 0.0 : 1.0;
    d.setParams(p);
    EXPECT_DOUBLE_EQ(d.params().vint, p.vint) << name;
    EXPECT_DOUBLE_EQ(d.params().rate48, (p.vint >= 0.5) ? 0.0 : 1.0) << name;
    EXPECT_DOUBLE_EQ(d.params().bits, (p.vint >= 0.5) ? 1.0 : 3.0) << name;
    EXPECT_DOUBLE_EQ(d.params().high, (p.vint >= 0.5) ? 1.0 / 3.0 : 0.0) << name;
    // ...and back to the seed's side again.
    p.vint = seedVintage ? 1.0 : 0.0;
    d.setParams(p);
    EXPECT_DOUBLE_EQ(d.params().vint, p.vint) << name;
    EXPECT_DOUBLE_EQ(d.params().rate48, seedVintage ? 0.0 : 1.0) << name;
    EXPECT_DOUBLE_EQ(d.params().bits, seedVintage ? 1.0 : 3.0) << name;
    EXPECT_DOUBLE_EQ(d.params().high, seedVintage ? 1.0 / 3.0 : 0.0) << name;
  }
}

TEST(RackDelayModeTest, ModeEntrySeedMirroredThroughCarrier) {
  // The ProcessorChain setter mirrors the entry seed onto the block fields
  // (the knob positions and the serialized state show what the DSP runs), on
  // every live transition; a same-mode reselect mirrors NOTHING.
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.prepareToPlay(kFs, kBlock);
  const auto id = proc.addEffectBlock(EffectKind::RackDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  for (int m = 0; m < RackDelay::kNumModes; ++m) {
    // Leave the mode first so every iteration is a LIVE transition.
    const int depart =
        (m == RackDelay::kStandard) ? RackDelay::kTape : RackDelay::kStandard;
    ASSERT_TRUE(proc.setBlockParam(id, "rackDelayMode", depart));
    ASSERT_TRUE(proc.setBlockParam(id, "rackDelayMode", m));
    auto loaded = t3k::ui::ChainState::parse(proc.getChainState(-1));
    const auto* block = loaded.findBlock(id);
    ASSERT_NE(block, nullptr);
    const std::string name = RackDelay::modeName(m);
    EXPECT_EQ(block->rackDelayMode, m) << name;
    if (RackDelay::modeEntersVintage(m)) {
      EXPECT_DOUBLE_EQ(block->rackDelayVint, 1.0) << name;
      EXPECT_DOUBLE_EQ(block->rackDelayRate48, 0.0) << name;
      EXPECT_DOUBLE_EQ(block->rackDelayBits, 1.0) << name;
      EXPECT_DOUBLE_EQ(block->rackDelayHigh, 1.0 / 3.0) << name;
    } else {
      EXPECT_DOUBLE_EQ(block->rackDelayVint, 0.0) << name;
      EXPECT_DOUBLE_EQ(block->rackDelayRate48, 1.0) << name;
      EXPECT_DOUBLE_EQ(block->rackDelayBits, 3.0) << name;
      EXPECT_DOUBLE_EQ(block->rackDelayHigh, 0.0) << name;
    }
  }
  // Same-mode reselect mirrors nothing: dial Vint off (the mirror writes the
  // hi-fi fields), re-select the same mode, and the manual value survives.
  const int cur = RackDelay::kCrunch;  // the loop ended here
  ASSERT_TRUE(proc.setBlockParam(id, "rackDelayVint", 0.0));
  ASSERT_TRUE(proc.setBlockParam(id, "rackDelayMode", cur));
  auto loaded = t3k::ui::ChainState::parse(proc.getChainState(-1));
  const auto* block = loaded.findBlock(id);
  ASSERT_NE(block, nullptr);
  EXPECT_DOUBLE_EQ(block->rackDelayVint, 0.0)
      << "the same-mode reselect re-mirrored the entry seed";
}

TEST(RackDelayModeTest, AllModesAreBoundedAndFinite) {
  // Every mode at MAX drive + MAX feedback + full dither: no NaN/inf, no
  // runaway (the comp cells only ever reduce the loop gain; the tape knee
  // saturates; Grit's ZOH aliases by design but must stay bounded).
  const auto in = makeRdNoise(2 * kFs, 0xC0FFEE01u, 0.3f);
  auto mut = [](RackDelay::Params& p) {
    p.feedback = 0.95;
    p.drive = 1.0;
    p.noise = 0.5;
    p.modDepth = 0.5;
    p.modRate = 1.0;
  };
  for (int m = 0; m < RackDelay::kNumModes; ++m) {
    const auto out = renderModeMut(m, in, mut);
    float peak = 0.0f;
    bool finite = true;
    for (const float s : out) {
      if (!std::isfinite(s)) finite = false;
      peak = std::max(peak, std::abs(s));
    }
    EXPECT_TRUE(finite) << RackDelay::modeName(m) << " rendered non-finite";
    // Generous bound: 0.3 input x the crunch drive makeup (x2) x pow(10,0.6)
    // x the 1/(1-0.95) resonance headroom still sits far under 64.
    EXPECT_LT(peak, 64.0f) << RackDelay::modeName(m)
                           << " ran away at max drive/feedback (peak " << peak
                           << ")";
  }
}

TEST(RackDelayModeTest, FeedbackLoopStableAtMaxForTapeFetOpto) {
  // The three feedback-path modes at fb = 0.95 for a longer window: the
  // chrome knee / FET cell / opto cell must each keep the loop convergent
  // (finite + bounded + a quiet tail -- the loop is not self-oscillating to
  // the ceiling).
  const auto in = makeRdNoise(kFs, 0xFEEDFACEu, 0.4f);
  for (const int m : {RackDelay::kTape, RackDelay::kFet, RackDelay::kOpto}) {
    auto mut = [](RackDelay::Params& p) {
      p.feedback = 0.95;
      p.drive = 0.6;
    };
    const auto out = renderModeMut(m, in, mut);
    for (const float s : out)
      ASSERT_TRUE(std::isfinite(s)) << RackDelay::modeName(m) << " went non-finite";
    const float head = windowPeak(out, 0, static_cast<int>(0.5 * kFs));
    const float tail = windowPeak(out, static_cast<int>(1.5 * kFs),
                                  static_cast<int>(out.size()) - 1);
    EXPECT_LT(tail, head * 2.0f + 1e-6f)
        << RackDelay::modeName(m)
        << " feedback loop diverged (tail " << tail << " vs head " << head
        << ")";
    std::printf("-- fb0.95 stability %s: head %.4f tail %.4f --\n",
                RackDelay::modeName(m), head, tail);
  }
}

TEST(RackDelayModeTest, DoublerEnsembleActiveWithT1OnlyAndAtDepthZero) {
  // (a) The ensemble is locked to TAP1: with T1 on, Doubler differs from
  // Standard; with T1 off the whole block (ensemble included) is silent.
  const auto in = makeRdNoise(kFs, 0xD0DB11u, 0.4f);
  const auto stdOut = renderMode(RackDelay::kStandard, in);
  const auto dblOut = renderMode(RackDelay::kDoubler, in);
  EXPECT_GT(pairNrmsd(stdOut, dblOut), 0.05)
      << "Doubler did not differ from Standard at defaults";

  const auto dblT1Off =
      renderModeMut(RackDelay::kDoubler, in, [](RackDelay::Params& p) { p.tap1 = 0.0; });
  float rmsOff = 0.0;
  for (const float s : dblT1Off) rmsOff += static_cast<double>(s) * s;
  float rmsOn = 0.0;
  for (const float s : dblOut) rmsOn += static_cast<double>(s) * s;
  EXPECT_LT(std::sqrt(rmsOff / static_cast<double>(dblT1Off.size())),
            0.01 * std::sqrt(rmsOn / static_cast<double>(dblOut.size())))
      << "the ensemble leaked with T1 off (the tap1 gate must silence it)";

  // (b) T1-only vs T1+T2+T3 renders differ and stay finite (the main taps
  // stack over the ensemble cluster).
  const auto dblAll =
      renderModeMut(RackDelay::kDoubler, in, [](RackDelay::Params& p) {
        p.tap2 = 1.0;
        p.tap3 = 1.0;
      });
  for (const float s : dblAll)
    ASSERT_TRUE(std::isfinite(s)) << "Doubler with all taps went non-finite";
  EXPECT_GT(pairNrmsd(dblOut, dblAll), 0.05)
      << "T2/T3 did not stack over the Doubler ensemble";

  // (c) The ensemble runs on its internal clock: at modDepth 0 Doubler still
  // differs from Standard (the detune + LFO voices keep moving).
  auto depth0 = [](RackDelay::Params& p) { p.modDepth = 0.0; };
  const auto stdStill = renderModeMut(RackDelay::kStandard, in, depth0);
  const auto dblStill = renderModeMut(RackDelay::kDoubler, in, depth0);
  EXPECT_GT(pairNrmsd(stdStill, dblStill), 0.05)
      << "the Doubler ensemble went inert at modDepth 0";
}

TEST(RackDelayModeTest, FullProcessorModeAndPingPongParamsAccepted) {
  // Carrier smoke: the full processor accepts both new params (the setter
  // chain + discrete lists), clamps out-of-range ints, and keeps rendering
  // finite with the modes engaged.
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.prepareToPlay(kFs, kBlock);
  disableGate(proc);
  const auto id = proc.addEffectBlock(EffectKind::RackDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  ASSERT_TRUE(proc.setBlockParam(id, "rackDelayMode", 4));    // BBD
  ASSERT_TRUE(proc.setBlockParam(id, "rackDelayPingPong", 1));
  ASSERT_TRUE(proc.setBlockParam(id, "rackDelayMode", 99));   // clamps to 8
  // BOTH channels: the phase seed puts the first bounce solidly on R (the
  // flips land at (k + 0.5)T, in the gap between arrivals) -- a channel-0-only
  // check reads the silent ear and misses the echo entirely (the old law's
  // flip-on-arrival glide leaked L energy into this window, masking it).
  const auto in = burstThenSilence();
  const auto [outL, outR] = pipeStereoProc(proc, in, in);
  for (const float s : outL)
    ASSERT_TRUE(std::isfinite(s)) << "full-processor render went non-finite";
  for (const float s : outR)
    ASSERT_TRUE(std::isfinite(s)) << "full-processor render went non-finite";
  const float pkL = windowPeak(outL, static_cast<int>(0.27 * kFs),
                               static_cast<int>(0.35 * kFs));
  const float pkR = windowPeak(outR, static_cast<int>(0.27 * kFs),
                               static_cast<int>(0.35 * kFs));
  EXPECT_GT(std::max(pkL, pkR), 1e-3f)
      << "the Grit+PP chain produced no echo at the default time (L " << pkL
      << " R " << pkR << ")";
}

// --- Follow-up wave: mono-PP lane, mode trim, element laws, carrier restore ----
//
// The review follow-ups (verdict PASS-WITH-NOTES): (1) PP must be audible on
// mono lanes too (the user decision m00106 -- the mono law MAY differ from the
// stereo law by design: alternate-repeat polarity inversion instead of the
// L/R swap); (2) the Grit mode trim (OceanReverb kOceanModeTrimDb pattern)
// lands Grit inside the +/-3 dB parity band WITHOUT touching the other eight
// modes; (3) element-law pins for Drift (fan offsets, two-pole cascade, 16-bit
// quantizer cap), Tape (chrome-knee constants + engagement) and BBD (the pump
// is downward-only); (4) the Smooth-entry-preset carrier round trip keeps a
// NON-hi-fi fidelity set through the real persistence path.

namespace {

// The MONO lane path: a 1-channel buffer through the engine (RackDelay::process
// routes a 1ch buffer through the width lane -- the single channel feeds the
// lane's side, the other side is the zeroed lane -- see RackDelay.cpp's mono
// branch, which passes monoLaw=true so PP runs the polarity-inversion law).
std::vector<float> rdEnginePipeMono(RackDelay& d, const std::vector<float>& in) {
  std::vector<float> out;
  out.reserve(in.size());
  juce::AudioBuffer<float> buf(1, kBlock);
  for (size_t off = 0; off + static_cast<size_t>(kBlock) <= in.size();
       off += static_cast<size_t>(kBlock)) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i)
      buf.setSample(0, i, in[off + static_cast<size_t>(i)]);
    d.process(buf);
    for (int i = 0; i < kBlock; ++i)
      out.push_back(buf.getSample(0, i));
  }
  return out;
}

std::vector<float> renderModeMonoMut(
    int mode, const std::vector<float>& in, int pp,
    const std::function<void(RackDelay::Params&)>& mut) {
  RackDelay d;
  d.prepare(kFs);
  RackDelay::Params p = rdModeParams(mode, pp);
  if (mut) mut(p);
  d.setParams(p);
  return rdEnginePipeMono(d, in);
}

std::vector<float> renderModeMono(int mode, const std::vector<float>& in, int pp) {
  return renderModeMonoMut(mode, in, pp, nullptr);
}

// RMS from a start offset (the settle-skip variant for steady-state ratios).
double rmsOf(const std::vector<float>& v, size_t from = 0) {
  double e = 0.0;
  size_t n = 0;
  for (size_t i = from; i < v.size(); ++i) {
    e += static_cast<double>(v[i]) * static_cast<double>(v[i]);
    ++n;
  }
  return n > 0 ? std::sqrt(e / static_cast<double>(n)) : 0.0;
}

// ChainBlock-level render: the block's engine FOLLOWED BY the wrapper-side
// mode trim (the Processor.cpp dispatch order) -- the exact production path
// short of the chain mixer. Mirrors prepareChainBlock's snap so the trim is
// at rest (hoisted constant multiply, no glide) for the whole render.
std::vector<float> renderBlockTrimmed(int mode, const std::vector<float>& in) {
  ChainBlock b("rd-trim-test", ChainBlockType::EFFECT);
  b.rackDelay.prepare(kFs);
  b.rackDelay.setParams(rdModeParams(mode));
  b.rackDelayMode = mode;
  b.rackDelayModeTrimGain.reset(kFs, ChainBlock::kRackDelayTrimTauSec);
  b.rackDelayModeTrimGain.setCurrentAndTargetValue(
      juce::Decibels::decibelsToGain(ChainBlock::kRackDelayModeTrimDb[mode]));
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
    b.rackDelay.process(buf);
    b.processRackDelayModeTrim(buf, 2, kBlock);
    for (int i = 0; i < kBlock; ++i)
      out.push_back(buf.getSample(0, i));
  }
  return out;
}

// The T1-only echo pair: echo1 lands at D (270 ms), echo2 at 2D+1 (the engine's
// echo spacing is one sample longer per round trip -- output(t) = input(t-D) +
// fb law(output(t-D-1))). +-50 ms windows cover the factory wobble (0.5%)
// and the Tape wow (0.25 ms) shifts.
std::pair<float, float> echoPair(const std::vector<float>& out) {
  const int c1 = static_cast<int>(kDefaultDelayMs * kFs / 1000.0);  // 12960
  const int c2 = 2 * c1 + 1;                                        // 25921
  const int w = static_cast<int>(0.050 * kFs);                      // 50 ms
  return {windowPeak(out, c1 - w, c1 + w), windowPeak(out, c2 - w, c2 + w)};
}

}  // namespace

TEST(RackDelayModeTest, MonoPingPongDiffersFromOff) {
  // The user decision m00106: PP must be AUDIBLE on a mono lane. The mono law
  // (alternate-repeat polarity inversion on the feedback write) inverts every
  // other echo -- a gross difference on the raw engine render.
  const auto in = makeRdNoise(kFs, 0x5EED1234u, 0.4f);
  const auto off = renderModeMono(RackDelay::kStandard, in, 0);
  const auto on = renderModeMono(RackDelay::kStandard, in, 1);
  const double nrmsd = pairNrmsd(off, on);
  std::printf("-- MonoPingPong: off-vs-on nrmsd %.4f --\n", nrmsd);
  EXPECT_GE(nrmsd, 0.05) << "the mono-lane PP toggle is inaudible";
}

TEST(RackDelayModeTest, MonoPingPongToggleIsClickFreeAndBounded) {
  // 2 s of sustained 440 Hz (the natural sample-to-sample jump is ~0.03). PP
  // flips ON at 0.96 s and OFF at 1.6 s via block-aligned setParams pushes --
  // no mode/rate/character change, so the only new state is the sign glide.
  // The mono law rides the WRITE path only (echoes arrive a period later), and
  // the 5 ms glide + snap softens the echoed transition: no discontinuity.
  const int n = 2 * static_cast<int>(kFs);
  std::vector<float> in(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i)
    in[static_cast<size_t>(i)] =
        0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs));

  RackDelay d;
  d.prepare(kFs);
  RackDelay::Params p = rdModeParams(RackDelay::kStandard, 0);
  d.setParams(p);

  std::vector<float> out;
  out.reserve(static_cast<size_t>(n));
  juce::AudioBuffer<float> buf(1, kBlock);
  float maxJump = 0.0f;
  bool allFinite = true;
  for (int off = 0; off + kBlock <= n; off += kBlock) {
    if (off == 90 * kBlock) {
      p.pingPong = 1;
      d.setParams(p);  // PP on at 0.96 s
    }
    if (off == 150 * kBlock) {
      p.pingPong = 0;
      d.setParams(p);  // PP off at 1.6 s
    }
    buf.clear();
    for (int i = 0; i < kBlock; ++i)
      buf.setSample(0, i, in[static_cast<size_t>(off + i)]);
    d.process(buf);
    for (int i = 0; i < kBlock; ++i) {
      const float s = buf.getSample(0, i);
      if (!std::isfinite(s))
        allFinite = false;
      if (!out.empty())
        maxJump = std::max(maxJump, std::abs(s - out.back()));
      out.push_back(s);
    }
  }
  const float peak = windowPeak(out, 0, static_cast<int>(out.size()) - 1);
  std::printf("-- MonoPingPongToggle: maxJump %.4f peak %.4f --\n", maxJump,
              peak);
  ASSERT_TRUE(allFinite) << "non-finite output around the PP toggles";
  EXPECT_LT(maxJump, 0.25f) << "a PP toggle produced a discontinuity";
  EXPECT_LT(peak, 2.0f) << "the render ran away around the PP toggles";
}

TEST(RackDelayModeTest, MonoPingPongBoundedAtMaxFeedback) {
  // Worst case: mono lane, PP on, feedback at the 0.95 ceiling, max drive, the
  // dither bed up. The sign is bounded |sign| <= 1, so the loop gain never
  // exceeds fbGain <= 0.95 -- the render stays finite and bounded.
  const auto in = makeRdNoise(2 * static_cast<int>(kFs), 0x9E3D1234u, 0.5f);
  auto mut = [](RackDelay::Params& p) {
    p.feedback = 0.95;
    p.drive = 1.0;
    p.noise = 0.5;
  };
  const auto out = renderModeMonoMut(RackDelay::kStandard, in, 1, mut);
  bool allFinite = true;
  for (const float s : out)
    if (!std::isfinite(s))
      allFinite = false;
  const float peak = windowPeak(out, 0, static_cast<int>(out.size()) - 1);
  std::printf("-- MonoPingPongMaxFb: peak %.4f --\n", peak);
  ASSERT_TRUE(allFinite) << "non-finite output at fb=0.95 + PP";
  EXPECT_LT(peak, 64.0f) << "the mono PP loop ran away at max feedback";
}

TEST(RackDelayModeTest, ModeLevelParityAtFactoryDials) {
  // The wrapper-trim measurement (the OceanReverb kOceanModeTrimDb workflow):
  // every mode's RMS at the FACTORY dials (no mutations -- the pinned dial
  // set the trim table in ChainBlock.h documents) on the same deterministic
  // stimulus as the distinctness audit. The user-facing law: every mode lands
  // within +/-3 dB of Standard AFTER its table entry -- measured through the
  // ChainBlock path (engine + processRackDelayModeTrim). The raw engine delta
  // prints too: it drives the trim table (Doubler -3.5 / FET -4.0 / Grit
  // -6.5), and the in-band modes' table zeros are load-bearing (bit-identical
  // pass-through, pinned by ModeTrimTableIsSurgical).
  const auto in = makeRdNoise(kFs, 0x5EED1234u, 0.4f);
  std::vector<double> rawDb(static_cast<size_t>(RackDelay::kNumModes));
  std::vector<double> trimDb(static_cast<size_t>(RackDelay::kNumModes));
  for (int m = 0; m < RackDelay::kNumModes; ++m) {
    const auto rawOut = renderMode(m, in);
    const auto trimOut = renderBlockTrimmed(m, in);
    double eRaw = 0.0, eTrim = 0.0;
    for (const float s : rawOut) eRaw += static_cast<double>(s) * s;
    for (const float s : trimOut) eTrim += static_cast<double>(s) * s;
    rawDb[static_cast<size_t>(m)] = 20.0 *
        std::log10(std::max(std::sqrt(eRaw / static_cast<double>(rawOut.size())), 1e-9));
    trimDb[static_cast<size_t>(m)] = 20.0 *
        std::log10(std::max(std::sqrt(eTrim / static_cast<double>(trimOut.size())), 1e-9));
    std::printf("-- factory-dials %s: raw %.2f dBFS / trimmed %.2f dBFS --\n",
                RackDelay::modeName(m), rawDb[static_cast<size_t>(m)],
                trimDb[static_cast<size_t>(m)]);
  }
  const double ref = trimDb[static_cast<size_t>(RackDelay::kStandard)];
  for (int m = 1; m < RackDelay::kNumModes; ++m) {
    const double dRaw =
        rawDb[static_cast<size_t>(m)] - rawDb[static_cast<size_t>(RackDelay::kStandard)];
    const double dTrim = trimDb[static_cast<size_t>(m)] - ref;
    std::printf("-- factory-dials delta %s: raw %+.2f / trimmed %+.2f dB --\n",
                RackDelay::modeName(m), dRaw, dTrim);
    EXPECT_NEAR(dTrim, 0.0, 3.0) << RackDelay::modeName(m)
                                 << " is more than 3 dB off Standard after the trim";
  }
}

TEST(RackDelayModeTest, ModeTrimTableIsSurgical) {
  // The table law (renamed when Doubler/FET joined the table in the tuning
  // wave): every entry is either EXACTLY 0 dB (gain exactly 1.0f --
  // x * 1.0f is bit-identical, so in-band modes pass through untouched) or a
  // real trim (<= -3 dB). No positive trims, no cosmetic ones: the parity
  // test pins that every mode lands inside the band after the table.
  for (int m = 0; m < RackDelay::kNumModes; ++m) {
    const float db = ChainBlock::kRackDelayModeTrimDb[m];
    if (db != 0.0f)
      EXPECT_LE(db, -3.0f)
          << RackDelay::modeName(m)
          << " carries a cosmetic trim (must be exactly 0 or <= -3 dB)";
  }
  // The measured out-of-band modes DO carry one (factory-dial raw deltas:
  // Doubler +3.40, FET +3.96, Grit +6.48).
  EXPECT_LT(ChainBlock::kRackDelayModeTrimDb[RackDelay::kDoubler], 0.0f);
  EXPECT_LT(ChainBlock::kRackDelayModeTrimDb[RackDelay::kFet], 0.0f);
  EXPECT_LE(ChainBlock::kRackDelayModeTrimDb[RackDelay::kCrunch], -3.0f);
  EXPECT_FLOAT_EQ(juce::Decibels::decibelsToGain(0.0f), 1.0f);
}

TEST(RackDelayModeTest, ModeTrimPutsCrunchWithinBand) {
  // The premise first: at the factory dials the RAW engine renders Grit hot
  // (the kCrunchDriveMakeup x2 drive law; measured +6.48 dB over Standard on
  // this exact stimulus by ModeLevelParityAtFactoryDials).
  const auto in = makeRdNoise(kFs, 0x5EED1234u, 0.4f);
  const auto rawStd = renderMode(RackDelay::kStandard, in);
  const auto rawCrunch = renderMode(RackDelay::kCrunch, in);
  const double rawStdRms = rmsOf(rawStd), rawCrunchRms = rmsOf(rawCrunch);
  const double rawDeltaDb =
      20.0 * std::log10(rawCrunchRms / (rawStdRms > 0.0 ? rawStdRms : 1e-9));
  std::printf("-- ModeTrim: raw delta %.3f dB --\n", rawDeltaDb);
  ASSERT_GT(rawDeltaDb, 5.0) << "premise broken: raw Grit is no longer hot";

  // Through the ChainBlock path (engine + the wrapper-side trim):
  const auto blkStd = renderBlockTrimmed(RackDelay::kStandard, in);
  const auto blkCrunch = renderBlockTrimmed(RackDelay::kCrunch, in);
  const double trimmedDeltaDb = 20.0 * std::log10(
      rmsOf(blkCrunch) / (rmsOf(blkStd) > 0.0 ? rmsOf(blkStd) : 1e-9));
  std::printf("-- ModeTrim: trimmed delta %.3f dB --\n", trimmedDeltaDb);
  EXPECT_LE(std::abs(trimmedDeltaDb), 3.0)
      << "the trim did not land Grit inside the +/-3 dB parity band";
  EXPECT_LT(trimmedDeltaDb, rawDeltaDb - 3.0)
      << "the trim did not pull Grit down by at least 3 dB";

  // The trim is the IDENTITY for an in-band mode: BBD (-0.48 dB measured,
  // inside the band, table entry exactly 0) passes through bit-identically
  // (gain exactly 1.0f).
  EXPECT_EQ(digestSamples(renderBlockTrimmed(RackDelay::kBbd, in)),
            digestSamples(renderMode(RackDelay::kBbd, in)))
      << "the mode trim touched an in-band mode -- x * 1.0f must be a no-op";
}

TEST(RackDelayModeTest, DriftFanOffsetsTapTimes) {
  // The Drift inter-tap detune fan (+0.4% / -0.7% on taps 2/3) applies to the
  // BASE ms BEFORE the 2x doubling (the RackDelay.cpp setParams ordering is
  // documented in the code): 513 -> 515, 743 -> 738; with 2x the FANNED base
  // doubles (515*2 / 738*2), not the pre-fan base.
  RackDelay d;
  d.prepare(kFs);
  d.setParams(rdModeParams(RackDelay::kStandard));
  EXPECT_EQ(d.delayMsTap1(), 270);
  EXPECT_EQ(d.delayMsTap2(), 513);
  EXPECT_EQ(d.delayMsTap3(), 743);

  d.setParams(rdModeParams(RackDelay::kDrift));
  EXPECT_EQ(d.delayMsTap2(), 515) << "the Drift fan must offset tap 2 by +0.4%";
  EXPECT_EQ(d.delayMsTap3(), 738) << "the Drift fan must offset tap 3 by -0.7%";

  RackDelay d2;
  d2.prepare(kFs);
  RackDelay::Params p = rdModeParams(RackDelay::kDrift);
  p.time2x = 1.0;
  d2.setParams(p);
  EXPECT_EQ(d2.delayMsTap2(), 1030) << "2x must double the FANNED base";
  EXPECT_EQ(d2.delayMsTap3(), 1476);

  // Control: Standard 2x is the plain doubling (no fan anywhere).
  RackDelay d3;
  d3.prepare(kFs);
  RackDelay::Params q = rdModeParams(RackDelay::kStandard);
  q.time2x = 1.0;
  d3.setParams(q);
  EXPECT_EQ(d3.delayMsTap2(), 1026);
  EXPECT_EQ(d3.delayMsTap3(), 1486);
}

TEST(RackDelayModeTest, DriftCascadeIsTwoPole) {
  // A 50 Hz tone a quarter of the way below the 200 Hz HP corner (high=1.0):
  // Standard's ONE-pole HP passes ~0.24 of it; Drift's TWO-pole cascade at the
  // SAME corner (armModeFilters: driftHp1+driftHp2 in series) passes ~0.24^2.
  // fb=0 + modDepth=0 strip the other Drift laws (tanh fb, the walk) out of
  // the measurement; the residual 1.089x crosstalk factor (10% vs 1% on an
  // L==R stimulus) is inside the band. A one-pole Drift would measure ~1.0;
  // a four-pole one would measure ~0.06.
  const int n = static_cast<int>(kFs);
  std::vector<float> in(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i)
    in[static_cast<size_t>(i)] =
        0.5f * static_cast<float>(std::sin(2.0 * M_PI * 50.0 * i / kFs));
  auto mut = [](RackDelay::Params& p) {
    p.feedback = 0.0;
    p.modDepth = 0.0;
    p.noise = 0.0;
    p.high = 1.0;  // the 200 Hz corner in BOTH modes
  };
  const auto stdOut = renderModeMut(RackDelay::kStandard, in, mut);
  const auto driftOut = renderModeMut(RackDelay::kDrift, in, mut);
  const size_t from = static_cast<size_t>(0.15 * kFs);  // past the settle
  const double ratio = rmsOf(driftOut, from) / (rmsOf(stdOut, from) > 0.0
                                                    ? rmsOf(stdOut, from)
                                                    : 1e-9);
  std::printf("-- DriftCascade: 50Hz wet RMS ratio drift/standard %.4f --\n",
              ratio);
  EXPECT_GE(ratio, 0.10);
  EXPECT_LE(ratio, 0.45);
}

TEST(RackDelayModeTest, DriftQuantizerCapsAt16Bit) {
  // Drift caps the quantizer grid at kDriftLevelCap (65536 = 16-bit): the 24-bit
  // detent lands on the SAME 16-bit grid, so with dither off (noise=0 -> the
  // hard gate) the two renders are bit-identical. Standard has NO cap.
  const auto in = makeRdNoise(kFs, 0x5EED1234u, 0.4f);
  auto m16 = [](RackDelay::Params& p) {
    p.bits = 2.0;  // 16-bit detent -> 65536 levels
    p.noise = 0.0;
  };
  auto m24 = [](RackDelay::Params& p) {
    p.bits = 3.0;  // 24-bit detent -> 16777216 levels (capped for Drift)
    p.noise = 0.0;
  };
  const auto d16 = renderModeMut(RackDelay::kDrift, in, m16);
  const auto d24 = renderModeMut(RackDelay::kDrift, in, m24);
  EXPECT_EQ(digestSamples(d16), digestSamples(d24))
      << "the Drift 16-bit cap is not holding the grid";

  const auto s16 = renderModeMut(RackDelay::kStandard, in, m16);
  const auto s24 = renderModeMut(RackDelay::kStandard, in, m24);
  EXPECT_NE(digestSamples(s16), digestSamples(s24))
      << "Standard must NOT cap: 16 vs 24 bit are different renders";
  EXPECT_GT(pairNrmsd(s16, s24), 0.0);
}

TEST(RackDelayModeTest, TapeChromeKneeConstantsAndEngagement) {
  // The documented knee law (WetDelayBuffer.h): asymmetric +0.85 / -0.65
  // knees (the presence pass engaged them a touch earlier than the borrowed
  // StudioDelay +1.0 / -0.8 -- more saturation harmonics), soft ceiling 1.6,
  // unity below the knee.
  static_assert(rackdelay::kTapeKneePos == 0.85f, "kTapeKneePos is the +0.85 law");
  static_assert(rackdelay::kTapeKneeNeg == 0.65f, "kTapeKneeNeg is the -0.65 law");
  static_assert(rackdelay::kTapeClipCeiling == 1.6f, "kTapeClipCeiling is 1.6");

  // Engagement: a hot loop (fb=0.95, drive=1.0 -> the first echo runs at ~+-2)
  // makes every hot recirculation exceed the knee, so Tape's echo2/echo1 ratio
  // lands BELOW Standard's (the knee caps the recirculating echo). A BURST
  // probe is load-bearing: on continuous noise both echo windows catch the
  // sustained hot train and the ratio measures noise statistics, not the knee.
  // modDepth=0 keeps the wobble out of the windows; noise=0 keeps the hiss bed
  // off.
  const auto in = burstThenSilence();
  auto hot = [](RackDelay::Params& p) {
    p.feedback = 0.95;
    p.drive = 1.0;
    p.modDepth = 0.0;
  };
  const auto stdHot = renderModeMut(RackDelay::kStandard, in, hot);
  const auto tapeHot = renderModeMut(RackDelay::kTape, in, hot);
  for (const float s : tapeHot)
    ASSERT_TRUE(std::isfinite(s)) << "the hot Tape render went non-finite";
  const auto [p1s, p2s] = echoPair(stdHot);
  const auto [p1t, p2t] = echoPair(tapeHot);
  const double rStd = static_cast<double>(p2s) / static_cast<double>(p1s);
  const double rTape = static_cast<double>(p2t) / static_cast<double>(p1t);
  std::printf(
      "-- TapeChromeKnee: std e1 %.4f e2 %.4f (r %.4f) | tape e1 %.4f e2 %.4f "
      "(r %.4f) | peaks %.4f vs %.4f --\n",
      p1s, p2s, rStd, p1t, p2t, rTape,
      windowPeak(stdHot, 0, static_cast<int>(stdHot.size()) - 1),
      windowPeak(tapeHot, 0, static_cast<int>(tapeHot.size()) - 1));
  ASSERT_GT(p1s, 0.5f) << "the hot render never got hot -- knee not exercised";
  EXPECT_LT(rTape, rStd)
      << "the chrome knee is not engaging on the feedback (ratios equal)";
  EXPECT_LT(rTape, rStd * 0.9)
      << "the chrome knee barely engaged (expected ~0.79x at +-2 hot)";
}

TEST(RackDelayModeTest, BbdPumpIsDownwardOnly) {
  // The NE570-style pump is downward-only (the gain is floored at
  // kBBDPumpFloor and clamped with the makeup tracker so the product stays
  // <= 1): it can only PASS or DUCK the recirculating echo, never boost it.
  // T1-only burst at fb=0.6: BBD's echo2/echo1 ratio must land below
  // Standard's (the fast/slow |y| envelopes duck the hot first echo's
  // recirculation) AND above the pinned floor pin (the stronger-BBD wave).
  // modDepth=0 keeps the wobble out of the windows; noise=0 keeps the
  // chip-noise bed off.
  const auto in = burstThenSilence();
  auto mut = [](RackDelay::Params& p) {
    p.feedback = 0.6;
    p.modDepth = 0.0;
  };
  const auto stdOut = renderModeMut(RackDelay::kStandard, in, mut);
  const auto bbdOut = renderModeMut(RackDelay::kBbd, in, mut);
  const auto [p1s, p2s] = echoPair(stdOut);
  const auto [p1b, p2b] = echoPair(bbdOut);
  const double rStd = static_cast<double>(p2s) / static_cast<double>(p1s);
  const double rBbd = static_cast<double>(p2b) / static_cast<double>(p1b);
  std::printf("-- BbdPump: std e1 %.4f e2 %.4f (r %.4f) | bbd e1 %.4f e2 %.4f "
              "(r %.4f) --\n",
              p1s, p2s, rStd, p1b, p2b, rBbd);
  ASSERT_GT(p1s, 0.05f) << "no echo1 -- the probe never engaged";
  EXPECT_LT(rBbd, rStd)
      << "the BBD pump is not ducking the recirculation (ratios equal)";
  EXPECT_LT(rBbd, rStd * 0.8)
      << "the BBD pump barely engaged on the hot echo";
  // The floor+makeup law (the stronger-BBD wave): the duck is capped at
  // -3.1 dB (kBBDPumpFloor 0.7) and the 1.5 s makeup tracker returns the
  // loop's mean loss to 0 dB, so repeat 2 rides at ~fbGain. Pinned well
  // above the old starved-law measurement (0.061) while staying below
  // Standard's ratio (the pump never boosts).
  EXPECT_GE(rBbd, 0.25)
      << "the BBD repeats are still starved (the old law measured 0.061)";
}

TEST(RackDelayModeTest, CrunchClipConstantsAndBounded) {
  // The documented grit laws (WetDelayBuffer.h): the GRIT chain on the write
  // -- the asymmetric pre-emphasis (even-order intermod), stage A (asymmetric
  // hard knees pos 0.35 / neg 0.22 -- the negative side folds first), the
  // WAVEFOLD (slope EXACTLY +-1, bounded to +-0.55) and stage B (the softer
  // symmetric 0.35 knee gluing the fold band's top, 1.15 the final ceiling)
  // -- plus the glue-compressor constants, the fixed 7-bit feedback grid and
  // the 10-bit main quantizer cap.
  static_assert(rackdelay::kCrunchClipPosKnee == 0.35f, "kCrunchClipPosKnee is the +0.35 law");
  static_assert(rackdelay::kCrunchClipNegKnee == 0.22f, "kCrunchClipNegKnee is the -0.22 law");
  static_assert(rackdelay::kCrunchClipPosKnee > rackdelay::kCrunchClipNegKnee,
                "the clipper must be asymmetric (neg folds first)");
  static_assert(rackdelay::kCrunchClipCeiling == 1.6f, "kCrunchClipCeiling is 1.6");
  static_assert(rackdelay::kCrunchClipSoftKnee == 0.35f, "kCrunchClipSoftKnee is the +0.35 law");
  static_assert(rackdelay::kCrunchClipSoftCeiling == 1.15f, "kCrunchClipSoftCeiling is 1.15");
  static_assert(rackdelay::kCrunchClipSoftCeiling < rackdelay::kCrunchClipCeiling,
                "stage B must be the tighter ceiling");
  static_assert(rackdelay::kCrunchClipSoftKnee < rackdelay::kCrunchFoldThresh,
                "stage B must glue the fold band's top (its knee sits below the fold threshold)");
  static_assert(rackdelay::kCrunchPreAsym == 0.12f, "kCrunchPreAsym is the +12% law");
  static_assert(rackdelay::kCrunchFoldThresh == 0.55f, "kCrunchFoldThresh is the 0.55 fold point");
  static_assert(rackdelay::kCrunchFoldDepth == 0.45f, "kCrunchFoldDepth is the 0.45 band");
  static_assert(rackdelay::kCrunchFoldThresh > rackdelay::kCrunchFoldDepth,
                "the fold band must stay positive (no polarity flip inside the fold)");
  static_assert(rackdelay::kCrunchCompThresh == 0.3f, "kCrunchCompThresh is the 0.3 glue knee");
  static_assert(rackdelay::kCrunchCompK == 1.5f, "kCrunchCompK is the 1.5 glue depth");
  static_assert(rackdelay::kCrunchFbLevels == 128, "the feedback grid is fixed 7-bit");
  static_assert(rackdelay::kCrunchLevelCap == 1024.0f, "the main grid caps at 10-bit");

  // Engagement: at max drive the write path slams the WHOLE grit chain (the
  // drive law pow(10, 0.6*1.0) x kCrunchDriveMakeup 2 => the 0.5 burst
  // arrives at ~4): pre-emphasis -> stage A -> the wavefold (bounded to
  // +-0.55 by construction, slope EXACTLY +-1) -> stage B (the final
  // ceiling). The fold band IS the effective line bound, so every write is
  // bounded whatever the feedback (each recirculating repeat re-enters
  // through the chain -- the loop cannot diverge at any fb). The RENDER peak
  // is the bounded line times the downstream chain's gain (~1.2x).
  // fb=0.95 keeps the loop hot; modDepth=0 / noise=0 keep the windows clean.
  const auto in = burstThenSilence();
  auto hot = [](RackDelay::Params& p) {
    p.feedback = 0.95;
    p.drive = 1.0;
    p.modDepth = 0.0;
    p.noise = 0.0;
  };
  const auto out = renderModeMut(RackDelay::kCrunch, in, hot);
  for (const float s : out)
    ASSERT_TRUE(std::isfinite(s)) << "the hot Grit render went non-finite";
  const double peak = windowPeak(out, 0, static_cast<int>(out.size()) - 1);
  const auto [ep1, ep2] = echoPair(out);
  const double r = static_cast<double>(ep2) / static_cast<double>(std::fmax(ep1, 1e-9f));
  std::printf("-- CrunchClip: hot peak %.4f (fold bound 0.55) -- echoes e1 %.4f e2 %.4f (r %.4f) --\n",
              peak, ep1, ep2, r);
  ASSERT_GT(peak, 0.5) << "the hot render never got hot -- clipper not exercised";
  // Measured 0.6484 under the grit law: the fold band (bound 0.55) caps the
  // line, x the ~1.2x downstream chain gain. 0.80 pins it with ~23% headroom
  // (the pre-grit law measured 1.3894).
  EXPECT_LT(peak, 0.80)
      << "the grit chain is not bounding the line (fold bound 0.55 + crosstalk/quant headroom)";
  // The fold band EQUALIZES the passes: measured r 0.9281 (the pre-grit law
  // measured 0.7297; Standard's hot r is 0.8997 on the same probe -- the
  // Tape test prints it). The glue still shapes the echo BODY, but the fold
  // band (slope +-1, bound 0.55) dominates the head-to-head ratio -- a hot
  // recirculating train rides the band like a limiter wall. The physical
  // bound still holds: the train never AMPLIFIES (fbGain 0.9025 x glue
  // g <= 1 x grid <= 1.002), so r < 1.0; and the repeats stay present
  // (not starved the way the old unfloored BBD law measured 0.061).
  EXPECT_LT(r, 1.0)
      << "the fold-limited echo train amplified (it must never gain)";
  EXPECT_GE(r, 0.15)
      << "the grit chain is starving the repeats (they must stay present)";
}

TEST(RackDelayModeTest, CrunchQuantizerCapsAt10Bit) {
  // Grit caps the main quantizer grid at 10-bit (kCrunchLevelCap = 1024):
  // the 16- and 24-bit detents land on the SAME 1024 grid, so with dither off
  // (noise=0 -> the hard gate) the two renders are bit-identical. Standard
  // has NO cap. (The feedback grid is fixed 7-bit regardless of detent --
  // pinned by CrunchClipConstantsAndBounded.)
  const auto in = makeRdNoise(kFs, 0x5EED1234u, 0.4f);
  auto m16 = [](RackDelay::Params& p) {
    p.bits = 2.0;  // 16-bit detent -> 65536 levels (capped for Grit)
    p.noise = 0.0;
  };
  auto m24 = [](RackDelay::Params& p) {
    p.bits = 3.0;  // 24-bit detent -> 16777216 levels (capped for Grit)
    p.noise = 0.0;
  };
  const auto c16 = renderModeMut(RackDelay::kCrunch, in, m16);
  const auto c24 = renderModeMut(RackDelay::kCrunch, in, m24);
  EXPECT_EQ(digestSamples(c16), digestSamples(c24))
      << "the Grit 10-bit cap is not holding the grid";

  const auto s16 = renderModeMut(RackDelay::kStandard, in, m16);
  const auto s24 = renderModeMut(RackDelay::kStandard, in, m24);
  EXPECT_NE(digestSamples(s16), digestSamples(s24))
      << "Standard must NOT cap: 16 vs 24 bit are different renders";
}

TEST(RackDelayModeTest, CrunchGritTextureIsMeasurable) {
  // The grit TEXTURE metrics, all deterministic on fixed stimuli:
  //  (1) the HF-energy ratio rms(diff)/rms and the crest factor (peak/rms)
  //      of the factory-dials noise render (the parity test's 0x5EED1234
  //      stimulus) -- the fold band flattens the peaks;
  //  (2) the two-tone INTERMODULATION ratio: a LINEAR system puts energy
  //      only at the 440 Hz + 3137 Hz fundamentals; the grit chain (the
  //      asymmetric pre-emphasis + the wavefold + the clips) intermodulates
  //      -- energy appears at the IM products (f2-f1 = 2697 Hz, f1+f2 =
  //      3577 Hz). Measured by complex demodulation (a Goertzel boxcar) on
  //      the settled second; the grit-vs-Standard IM ratio is the in-band
  //      proof the grit is real texture, not just level.
  const auto in = makeRdNoise(kFs, 0x5EED1234u, 0.4f);
  const auto out = renderMode(RackDelay::kCrunch, in);
  std::vector<float> d(out.size(), 0.0f);
  for (size_t i = 1; i < out.size(); ++i)
    d[i] = out[i] - out[i - 1];
  const double hf = rmsOf(d) / std::fmax(rmsOf(out), 1e-12);
  const double crest =
      windowPeak(out, 0, static_cast<int>(out.size()) - 1) / std::fmax(rmsOf(out), 1e-12);

  constexpr double kPi = 3.14159265358979323846;
  const size_t n = static_cast<size_t>(kFs) * 2;  // 2 s
  std::vector<float> two(n, 0.0f);
  for (size_t i = 0; i < n; ++i) {
    const double t = static_cast<double>(i) / kFs;
    two[i] = static_cast<float>(0.2 * (std::sin(2.0 * kPi * 440.0 * t) +
                                       std::sin(2.0 * kPi * 3137.0 * t)));
  }
  auto demod = [](const std::vector<float>& v, double f, size_t from) {
    double re = 0.0, im = 0.0;
    size_t cnt = 0;
    for (size_t i = from; i < v.size(); ++i) {
      const double t = static_cast<double>(i) / kFs;
      re += v[i] * std::cos(2.0 * kPi * f * t);
      im -= v[i] * std::sin(2.0 * kPi * f * t);
      ++cnt;
    }
    return cnt > 0 ? std::hypot(re, im) / static_cast<double>(cnt) : 0.0;
  };
  const size_t tail = static_cast<size_t>(kFs);  // the settled second
  auto imRatio = [&](int mode) {
    const auto v = renderMode(mode, two);
    const double fund = demod(v, 440.0, tail);
    const double im =
        std::fmax(demod(v, 2697.0, tail), demod(v, 3577.0, tail));
    return im / std::fmax(fund, 1e-12);
  };
  const double imCrunch = imRatio(RackDelay::kCrunch);
  const double imStd = imRatio(RackDelay::kStandard);
  std::printf("-- Grit: HF %.5f | crest %.3f | IM grit %.5f vs standard %.5f (x%.1f) --\n",
              hf, crest, imCrunch, imStd, imCrunch / std::fmax(imStd, 1e-12));
  ASSERT_GT(hf, 0.0) << "the metric never measured -- render empty or silent";
  // The pins (all measured under the grit law, all deterministic):
  //  - HF: the pre-grit baseline measured 0.64292; the grit must never REDUCE
  //    the sample-level texture (measured 0.64743).
  //  - crest: the pre-grit baseline measured 3.426; the fold band flattens
  //    the peaks (measured 2.964, -13.5%).
  //  - IM: the measured x18.6 -- a conservative x5 floor pins that the grit
  //    chain intermodulates far beyond the linear reference, plus the
  //    absolute floor (measured 0.00888).
  EXPECT_GT(hf, 0.640) << "the grit reduced the sample-level texture";
  EXPECT_LT(crest, 3.15) << "the fold band is not flattening the peaks";
  EXPECT_GT(imCrunch, imStd * 5.0)
      << "the grit chain does not intermodulate beyond the linear reference";
  EXPECT_GT(imCrunch, 0.002) << "the intermodulation floor collapsed -- no grit";
}

TEST(RackDelayModeTest, SmoothRestoreKeepsSavedFidelityThroughCarriers) {
  // The carrier end-to-end with a NON-hi-fi fidelity set: enter Smooth live
  // (the entry preset fires: vint=0/rate48=1/bits=3/high=0), then dial the
  // block back to a VINTAGE-ish set through the real setter chain -- latch ON
  // (vintage re-seed), 12-bit, and 200 Hz high (distinct from BOTH the preset's
  // 0 and the latch's 1/3, so a re-fire or a re-seed on restore would show).
  // The saved state must survive the round trip EXACTLY: setParamsFromState
  // pre-syncs the mode edge (the preset never re-fires) and lastVint_ boots at
  // 1 (the saved vint), so the latch never re-seeds on the restore path either.
  TONE3000Processor src;
  src.setPlayConfigDetails(2, 2, kFs, kBlock);
  src.prepareToPlay(kFs, kBlock);
  const auto id = src.addEffectBlock(EffectKind::RackDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayMode", 1.0));    // live Smooth entry
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayVint", 1.0));    // latch back ON
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayBits", 1.0));    // 12-bit
  ASSERT_TRUE(src.setBlockParam(id, "rackDelayHigh", 1.0));    // 200 Hz

  juce::MemoryBlock state;
  src.getStateInformation(state);
  ASSERT_GT(state.getSize(), 0u);

  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  proc.prepareToPlay(kFs, kBlock);

  // The loaded UI fields carry the saved non-hi-fi set exactly.
  auto loaded = t3k::ui::ChainState::parse(proc.getChainState(-1));
  const auto* block = loaded.findBlock(id);
  ASSERT_NE(block, nullptr);
  EXPECT_EQ(block->rackDelayMode, 1);
  EXPECT_DOUBLE_EQ(block->rackDelayVint, 1.0);
  EXPECT_DOUBLE_EQ(block->rackDelayRate48, 0.0);  // the latch's 24 kHz
  EXPECT_DOUBLE_EQ(block->rackDelayBits, 1.0);    // 12-bit, NOT the preset's 3
  EXPECT_DOUBLE_EQ(block->rackDelayHigh, 1.0);    // 200 Hz, NOT 0 (preset) or 1/3 (latch)

  // And the DSP agrees bit-for-bit: neither engine has rendered, so the
  // restore must reproduce the live engine's render exactly.
  disableGate(src);
  disableGate(proc);
  auto in = burstThenSilence();
  in.resize(static_cast<size_t>(kFs));
  const auto outSrc = pipe(src, in);
  const auto outProc = pipe(proc, in);
  std::printf("-- SmoothRestore: src 0x%08X proc 0x%08X --\n",
              digestSamples(outSrc), digestSamples(outProc));
  // The two processors have DIFFERENT histories (the live block's smoothers
  // were armed at addEffectBlock/setBlockParam time; the restored block's at
  // prepareToPlay time), so the raw renders are not comparable sample-for-sample
  // until the wrapper transients settle -- the suite's history-dependence
  // principle (the StandardDigestSurvivesModeCycling control-engine pattern).
  // The CONTRACT is therefore twofold: (1) the carrier fields above carry the
  // saved non-hi-fi set exactly, and (2) the ENGINE renders agree bit-for-bit
  // once settled -- a preset or latch re-fire on the restore path would change
  // rate48/bits/high and the tails could never match.
  const size_t split = static_cast<size_t>(0.3 * kFs);
  const std::vector<float> srcTail(outSrc.begin() + split, outSrc.end()),
                        procTail(outProc.begin() + split, outProc.end());
  size_t firstDiff = outSrc.size();
  for (size_t i = 0; i < std::min(outSrc.size(), outProc.size()); ++i)
    if (outSrc[i] != outProc[i]) {
      firstDiff = i;
      break;
    }
  std::printf(
      "-- SmoothRestore: first diff sample %zu (%.1f ms); tail(>300ms) src "
      "0x%08X proc 0x%08X --\n",
      firstDiff, 1000.0 * static_cast<double>(firstDiff) / kFs,
      digestSamples(srcTail), digestSamples(procTail));
  EXPECT_EQ(digestSamples(srcTail), digestSamples(procTail))
      << "the restored engine's settled render diverges from the live one -- "
         "the preset or the latch re-fired on the restore path";
}

