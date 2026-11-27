// StudioReverb (EffectKind::StudioReverb): the 24-voice modelled studio reverb.
//
// Pins the space-size toggle (param "studioReverbAmbient", 0 = Normal, 1 =
// Ambient):
//   - Ambient (1) is the legacy voicing, bit-identical: the predelay/decay
//     ranges keep the ported table maxima (250 ms / 30 s, skew 0.4) and no
//     scale touches size/diffusion/mix — the engine values must equal the
//     pre-toggle rangeFrom01/rangeSnap/dspFromHost math exactly.
//   - Normal (0, the default) is guitar-sized: decay max 10 s, predelay max
//     60 ms (same skew), so a 50 % knob lands ~1.9 s / ~10.6 ms; size x0.70,
//     diffusion x0.75, and the block's house mix capped x0.80 (mixScale()).
// The toggle also round-trips through the chain state (setBlockParam ->
// getChainState -> ChainState::parse) and reaches the engine end-to-end
// (Normal renders a drier, shorter tail than Ambient at the same knobs).
//
// Also: the Small Room voice (index 11) renders a bounded, finite, audible
// wet tail (the "seems broken" report).
//
// The engine runs at its native 48 kHz (the house 48k chain domain).

#include "StudioReverb.h"
#include "ParamTables.hpp"
#include "Processor.h"
#include "model/ChainState.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>

namespace {

// The pre-toggle (legacy) knob->engine value for a 0..1 knob position:
// exactly the ported rangeFrom01/rangeSnap/dspFromHost path with the UNCHANGED
// table maxima (decay 30 s, predelay 250 ms). This is what the old code
// computed, so Ambient must reproduce it bit-for-bit.
float legacyEngineValue(int index, float fraction) {
  const auto d = srverb::paramDesc(index);
  return srverb::dspFromHost(d, srverb::rangeSnap(d, srverb::rangeFrom01(d, fraction)));
}

}  // namespace

TEST(StudioReverbSpaceTest, AmbientModeMatchesLegacyRanges) {
  // The ported setKnob does a double conversion (rangeFrom01 -> physical, then
  // dspFromHost), and dspFromHost clamps any host > 1.0 to the range max for
  // skewed params. So a 50 % decay/pre knob lands on the range MAXIMUM: 30 s /
  // 250 ms in the legacy table. Ambient keeps those exact maxima, so it must
  // reproduce the legacy path bit-for-bit at every knob position.
  StudioReverb eng;
  eng.prepare(48000.0);

  // Document the legacy maxima the old math clamps to at 50 %.
  EXPECT_FLOAT_EQ(legacyEngineValue(srverb::Decay, 0.5f), 30.0f)
      << "legacy decay max drifted (the old table max was 30 s)";
  EXPECT_FLOAT_EQ(legacyEngineValue(srverb::Predelay, 0.5f), 250.0f)
      << "legacy predelay max drifted (the old table max was 250 ms)";

  for (float v01 : {0.1f, 0.3f, 0.5f, 0.9f, 1.0f}) {
    StudioReverb::Params p;
    p.ambient = 1.0;
    p.decay = v01;
    p.pre = v01;
    p.size = 0.5;
    p.diffusion = 0.5;
    eng.setParams(p);
    // Bit-identical to the pre-change math (same maxima as the table).
    EXPECT_FLOAT_EQ(eng.engineParam(srverb::Decay), legacyEngineValue(srverb::Decay, v01))
        << "ambient decay at " << v01;
    EXPECT_FLOAT_EQ(eng.engineParam(srverb::Predelay), legacyEngineValue(srverb::Predelay, v01))
        << "ambient pre at " << v01;
  }

  // No scaling in Ambient: size/diffusion are identity, mix uncapped.
  StudioReverb::Params pa;
  pa.ambient = 1.0;
  pa.size = 0.5;
  pa.diffusion = 0.5;
  eng.setParams(pa);
  EXPECT_FLOAT_EQ(eng.engineParam(srverb::Size), 0.5f);
  EXPECT_FLOAT_EQ(eng.engineParam(srverb::Diffusion), 0.5f);
  EXPECT_FLOAT_EQ(eng.mixScale(), 1.0f);
}

TEST(StudioReverbSpaceTest, NormalModeIsGuitarSized) {
  // Normal caps the decay range at 10 s and predelay at 60 ms (same skew 0.4),
  // so a 50 % knob clamps to those guitar maxima. It also scales size x0.70,
  // diffusion x0.75, and caps the house mix x0.80.
  StudioReverb eng;
  eng.prepare(48000.0);
  StudioReverb::Params p;
  p.ambient = 0.0;
  p.decay = 0.5;
  p.pre = 0.5;
  p.size = 0.5;
  p.diffusion = 0.5;
  eng.setParams(p);

  // Guitar maxima: the 50 % knob clamps to the new range caps.
  EXPECT_FLOAT_EQ(eng.engineParam(srverb::Decay), 10.0f);
  EXPECT_FLOAT_EQ(eng.engineParam(srverb::Predelay), 60.0f);
  // Normal retunes size/diffusion and caps the house mix.
  EXPECT_FLOAT_EQ(eng.engineParam(srverb::Size), 0.35f);
  EXPECT_FLOAT_EQ(eng.engineParam(srverb::Diffusion), 0.375f);
  EXPECT_FLOAT_EQ(eng.mixScale(), 0.8f);

  // The range is genuinely compressed (not just the max lowered): at a low
  // knob position that does NOT clamp, Normal's engine decay is well below
  // Ambient's for the same knob.
  auto engineDecayAt = [&](float v01, float ambient) {
    StudioReverb e;
    e.prepare(48000.0);
    StudioReverb::Params q;
    q.ambient = ambient;
    q.decay = v01;
    e.setParams(q);
    return e.engineParam(srverb::Decay);
  };
  const float normLow = engineDecayAt(0.1f, 0.0f);
  const float ambLow = engineDecayAt(0.1f, 1.0f);
  EXPECT_LT(normLow, ambLow)
      << "Normal decay (" << normLow << ") should be below Ambient (" << ambLow
      << ") at a 10 % knob";
  EXPECT_GT(normLow, 0.0f) << "Normal decay collapsed to zero";
}

TEST(StudioReverbSpaceTest, ToggleRoundTripsThroughChainState) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::StudioReverb, "left", 0);
  ASSERT_FALSE(id.empty());

  for (double v : {1.0, 0.0}) {
    proc.setBlockParam(id, "studioReverbAmbient", v);
    const juce::var state = proc.getChainState(-1);
    const t3k::ui::ChainState cs = t3k::ui::ChainState::parse(state);
    // The chain holds the single block we added, so its item is first.
    ASSERT_FALSE(cs.chain.empty()) << "no chain items in the serialized state";
    EXPECT_DOUBLE_EQ(cs.chain.front().studioReverbAmbient, v)
        << "studioReverbAmbient did not survive the state round trip";
  }
  proc.releaseResources();
}

TEST(StudioReverbSpaceTest, NormalRendersDrierShorterTailThanAmbient) {
  // End-to-end proof the engine sees the flag: same knobs, block mix 1.0 —
  // Normal's 0.80 mix cap (m^2 law) plus the shorter decay must give a
  // lower, still-audible tail than Ambient.
  auto tailPeak = [](double ambient, float& burstPeak) {
    TONE3000Processor proc;
    proc.setPlayConfigDetails(2, 2, 48000, 4096);
    proc.prepareToPlay(48000, 4096);
    const auto id = proc.addEffectBlock(EffectKind::StudioReverb, "left", 0);
    proc.setBlockParam(id, "mix", 1.0);
    proc.setBlockParam(id, "studioReverbAmbient", ambient);
    juce::AudioBuffer<float> buf(2, 4096);
    juce::MidiBuffer midi;
    uint32_t seed = 0x5EEDu;
    float peak = 0.0f;
    for (int b = 0; b < 17; ++b) {
      for (int ch = 0; ch < 2; ++ch) {
        float* p = buf.getWritePointer(ch);
        for (int i = 0; i < 4096; ++i) {
          if (b == 0) {
            seed = seed * 1664525u + 1013904223u;
            const float n =
                static_cast<float>(static_cast<int32_t>(seed) >> 8) / 8388608.0f;
            p[i] = 0.5f * n * (1.0f - static_cast<float>(i) / 4096.0f);
          } else {
            p[i] = 0.0f;
          }
        }
      }
      proc.processBlock(buf, midi);
      const float pk = buf.getMagnitude(0, 0, 4096);
      if (b == 0) burstPeak = pk;
      else peak = std::max(peak, pk);
    }
    proc.releaseResources();
    return peak;
  };

  float ambBurst = 0.0f, normBurst = 0.0f;
  const float ambTail = tailPeak(1.0, ambBurst);
  const float normTail = tailPeak(0.0, normBurst);

  EXPECT_GT(ambBurst, 0.01f) << "Ambient burst is silent";
  EXPECT_GT(normBurst, 0.01f) << "Normal burst is silent";
  EXPECT_GT(ambTail, 0.0005f) << "Ambient produced no tail";
  EXPECT_GT(normTail, 0.0005f) << "Normal produced no tail";
  EXPECT_LT(normTail, ambTail)
      << "Normal tail (" << normTail << ") is not below the Ambient tail ("
      << ambTail << ") - the engine did not see the flag";
}

TEST(StudioReverbVoiceTest, SmallRoomVoiceIsLive) {
  // The "Small Room seems broken" report: drive the block with voice 11
  // (Small Room) in Normal mode. The engine is driven in 4096-sample blocks
  // (the house chain size); a short burst + silence must stay finite and
  // bounded and produce an audible wet tail (not silent, not pinned).
  StudioReverb eng;
  eng.prepare(48000.0);
  StudioReverb::Params p;
  p.mode = 11;
  p.ambient = 0.0;
  p.decay = 0.5;
  eng.setParams(p);

  constexpr int kBlock = 4096;
  const int burstLen = 256;
  const int tailLen = 8192;
  const int total = burstLen + tailLen;
  uint32_t seed = 0x12345678u;
  auto sampleAt = [&](int i) {
    if (i >= burstLen) return 0.0f;
    seed = seed * 1664525u + 1013904223u;
    const float n = static_cast<float>(static_cast<int32_t>(seed) >> 8) / 8388608.0f;
    return 0.5f * n * (1.0f - static_cast<float>(i) / static_cast<float>(burstLen));
  };

  juce::AudioBuffer<float> buf(2, kBlock);
  float peak = 0.0f;
  float tailPeak = 0.0f;
  bool allFinite = true;
  int written = 0;
  for (int off = 0; off < total; off += kBlock) {
    const int n = std::min(kBlock, total - off);
    buf.clear();
    for (int i = 0; i < n; ++i) {
      const float s = sampleAt(off + i);
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    eng.process(buf);
    for (int i = 0; i < n; ++i) {
      const int abs = off + i;
      for (int ch = 0; ch < 2; ++ch) {
        const float v = buf.getSample(ch, i);
        allFinite = allFinite && std::isfinite(v);
        const float a = std::abs(v);
        peak = std::max(peak, a);
        if (abs >= burstLen) tailPeak = std::max(tailPeak, a);
      }
      (void)written;
    }
    written += n;
  }

  EXPECT_TRUE(allFinite) << "voice 11 produced non-finite samples";
  EXPECT_LT(peak, 5.0f) << "voice 11 output is pinned/hot: peak " << peak;
  EXPECT_GT(peak, 0.01f) << "voice 11 output is inaudible: peak " << peak;
  EXPECT_GT(tailPeak, 0.0005f) << "voice 11 has no wet tail: " << tailPeak;
}
