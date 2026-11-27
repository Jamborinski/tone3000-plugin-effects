// StudioReverb (EffectKind::StudioReverb): the 24-voice modelled studio reverb.
//
// Pins the space-size toggle (param "studioReverbAmbient", 0 = Normal, 1 =
// Ambient) and the 0..1 -> DSP knob chain (the host coordinate goes straight
// into dspFromHost — no rangeFrom01 pre-conversion, which used to clamp the
// skewed decay/predelay to their range max across most of the knob):
//   - Ambient (1) is the legacy voicing: the predelay/decay ranges keep the
//     ported table maxima (250 ms / 30 s, skew 0.4) and no scale touches
//     size/diffusion/mix.
//   - Normal (0, the default) is guitar-sized: decay 0.2–10 s, predelay
//     0–60 ms (same skew), so a 50 % knob lands ~1.93 s / ~10.6 ms; size
//     x0.70, diffusion x0.75, and the block's house mix capped x0.80
//     (mixScale()).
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

// The knob->engine value for a 0..1 knob position: the host chain exactly as
// setKnob applies it — the 0..1 knob is the host coordinate and dspFromHost
// does the two cv round trips (snap lives inside cvFrom01). maxOverride
// retunes the predelay/decay range cap per mode (0 = the table max).
float engineValueAt(int index, float v01, float maxOverride = 0.0f) {
  srverb::ParamDesc d = srverb::paramDesc(index);
  if (maxOverride > 0.0f) d.max = maxOverride;
  return srverb::dspFromHost(d, v01);
}

}  // namespace

TEST(StudioReverbSpaceTest, KnobSweepIsContinuous) {
  // The fixed chain sweeps continuously in both modes (the old double
  // conversion pinned the 50 % knob to the range max). Pinned from the skew
  // curve: 0.5^(1/0.4) of the range span plus min.
  // 50 %: Big decay 0.2 + 29.8*0.176777 ≈ 5.468 s, Nor 0.2 + 9.8*0.176777 ≈
  //       1.932 s; Big pre 250*0.176777 ≈ 44.19 ms, Nor 60*0.176777 ≈ 10.61 ms.
  // Endpoints: 0 % -> min (0.2 s / 0 ms), 100 % -> per-mode max.
  auto decayPreAt = [&](float v01, float ambient, float& dec, float& pre) {
    StudioReverb e;
    e.prepare(48000.0);
    StudioReverb::Params q;
    q.ambient = ambient;
    q.decay = v01;
    q.pre = v01;
    e.setParams(q);
    dec = e.engineParam(srverb::Decay);
    pre = e.engineParam(srverb::Predelay);
  };

  float dec = 0.0f, pre = 0.0f;

  decayPreAt(0.5f, 1.0f, dec, pre);
  EXPECT_NEAR(dec, 5.468f, 0.05f) << "Big 50 % decay (expected ≈5.47 s)";
  EXPECT_NEAR(pre, 44.19f, 0.5f) << "Big 50 % predelay (expected ≈44.2 ms)";

  decayPreAt(0.5f, 0.0f, dec, pre);
  EXPECT_NEAR(dec, 1.932f, 0.05f) << "Nor 50 % decay (expected ≈1.93 s)";
  EXPECT_NEAR(pre, 10.61f, 0.5f) << "Nor 50 % predelay (expected ≈10.6 ms)";

  decayPreAt(0.0f, 1.0f, dec, pre);
  EXPECT_NEAR(dec, 0.2f, 1e-4f) << "Big 0 % decay must be the range min";
  EXPECT_NEAR(pre, 0.0f, 1e-4f) << "Big 0 % predelay must be the range min";

  decayPreAt(0.0f, 0.0f, dec, pre);
  EXPECT_NEAR(dec, 0.2f, 1e-4f) << "Nor 0 % decay must be the range min";
  EXPECT_NEAR(pre, 0.0f, 1e-4f) << "Nor 0 % predelay must be the range min";

  decayPreAt(1.0f, 1.0f, dec, pre);
  EXPECT_NEAR(dec, 30.0f, 1e-3f) << "Big 100 % decay must be the per-mode max";
  EXPECT_NEAR(pre, 250.0f, 1e-2f) << "Big 100 % predelay must be the per-mode max";

  decayPreAt(1.0f, 0.0f, dec, pre);
  EXPECT_NEAR(dec, 10.0f, 1e-3f) << "Nor 100 % decay must be the per-mode max";
  EXPECT_NEAR(pre, 60.0f, 1e-2f) << "Nor 100 % predelay must be the per-mode max";

  // Strictly increasing through the sweep (no flat clamp plateau).
  auto isIncreasing = [&](float ambient) {
    float prevDec = -1.0f, prevPre = -1.0f;
    for (int i = 0; i <= 10; ++i) {
      const float v01 = static_cast<float>(i) / 10.0f;
      float dec2 = 0.0f, pre2 = 0.0f;
      decayPreAt(v01, ambient, dec2, pre2);
      if (dec2 < prevDec) return false;
      if (i > 0 && (dec2 == prevDec || pre2 <= prevPre)) return false;
      prevDec = dec2;
      prevPre = pre2;
    }
    return true;
  };
  EXPECT_TRUE(isIncreasing(1.0f)) << "Big sweep is not strictly increasing";
  EXPECT_TRUE(isIncreasing(0.0f)) << "Nor sweep is not strictly increasing";
}

TEST(StudioReverbSpaceTest, AmbientKeepsTableMaxima) {
  // Ambient keeps the ported table maxima (decay 30 s, predelay 250 ms) with
  // no scale on size/diffusion/mix: the engine values follow the continuous
  // host chain at the ORIGINAL maxima.
  StudioReverb eng;
  eng.prepare(48000.0);

  for (float v01 : {0.1f, 0.3f, 0.5f, 0.9f, 1.0f}) {
    StudioReverb::Params p;
    p.ambient = 1.0;
    p.decay = v01;
    p.pre = v01;
    p.size = 0.5;
    p.diffusion = 0.5;
    eng.setParams(p);
    EXPECT_FLOAT_EQ(eng.engineParam(srverb::Decay), engineValueAt(srverb::Decay, v01))
        << "ambient decay at " << v01;
    EXPECT_FLOAT_EQ(eng.engineParam(srverb::Predelay), engineValueAt(srverb::Predelay, v01))
        << "ambient pre at " << v01;
  }

  // The 50 % knob is the continuous skew midpoint, NOT the clamped max.
  StudioReverb::Params pm;
  pm.ambient = 1.0;
  pm.decay = 0.5;
  pm.pre = 0.5;
  eng.setParams(pm);
  EXPECT_NEAR(eng.engineParam(srverb::Decay), 5.468f, 0.05f);
  EXPECT_NEAR(eng.engineParam(srverb::Predelay), 44.19f, 0.5f);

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
  // so the sweep is continuous over 0.2–10 s / 0–60 ms and the 50 % knob lands
  // ≈1.93 s / ≈10.6 ms. It also scales size x0.70, diffusion x0.75, and caps
  // the house mix x0.80.
  StudioReverb eng;
  eng.prepare(48000.0);
  StudioReverb::Params p;
  p.ambient = 0.0;
  p.decay = 0.5;
  p.pre = 0.5;
  p.size = 0.5;
  p.diffusion = 0.5;
  eng.setParams(p);

  // Guitar-sized continuous sweep: the 50 % knob lands at the skew midpoint.
  EXPECT_NEAR(eng.engineParam(srverb::Decay), 1.932f, 0.05f)
      << "Nor 50 % decay (expected ≈1.93 s)";
  EXPECT_NEAR(eng.engineParam(srverb::Predelay), 10.61f, 0.5f)
      << "Nor 50 % predelay (expected ≈10.6 ms)";
  // Normal retunes size/diffusion and caps the house mix.
  EXPECT_FLOAT_EQ(eng.engineParam(srverb::Size), 0.35f);
  EXPECT_FLOAT_EQ(eng.engineParam(srverb::Diffusion), 0.375f);
  EXPECT_FLOAT_EQ(eng.mixScale(), 0.8f);

  // The range is genuinely compressed (not just the max lowered): at a low
  // knob position Normal's engine decay is well below Ambient's for the same
  // knob.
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
