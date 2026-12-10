// StudioReverb (EffectKind::StudioReverb): the 25-voice modelled studio reverb.
//
// Pins the 3-state space selector (param "studioReverbSpace", 0 = Tight,
// 1 = Normal the default, 2 = Lush) and the 0..1 -> DSP knob chain (the host
// coordinate goes straight into dspFromHost — no rangeFrom01 pre-conversion,
// which used to clamp the skewed decay/predelay to their range max across
// most of the knob):
//   - Lush (2) is the legacy voicing: the predelay/decay ranges keep the
//     ported table maxima (250 ms / 30 s, skew 0.4) and no scale touches
//     size/diffusion/mix.
//   - Normal (1, the default) is guitar-sized: decay 0.2–12 s, predelay
//     0–80 ms (same skew), so a 50 % knob lands ~2.286 s / ~14.14 ms; size
//     x0.78, diffusion x0.82, and the block's house mix capped x0.85
//     (mixScale()).
//   - Tight (0) is the smallest guitar room: decay 0.2–10 s, predelay
//     0–60 ms (same skew), so a 50 % knob lands ~1.932 s / ~10.61 ms; size
//     x0.70, diffusion x0.75, house mix capped x0.80.
// The selector also round-trips through the chain state (setBlockParam ->
// getChainState -> ChainState::parse) and reaches the engine end-to-end
// (Tight renders a drier, shorter tail than Normal, Normal shorter than
// Lush, at the same knobs).
//
// Also: the Small Room voice (index 11) renders a bounded, finite, audible
// wet tail (the "seems broken" report).
//
// The engine runs at its native 48 kHz (the house 48k chain domain).

#include "StudioReverb.h"
#include "ParamTables.hpp"
#include "PresetCalibration.hpp"  // srverb::factoryVoices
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
// retunes the predelay/decay range cap per space mode (0 = the table max).
float engineValueAt(int index, float v01, float maxOverride = 0.0f) {
  srverb::ParamDesc d = srverb::paramDesc(index);
  if (maxOverride > 0.0f) d.max = maxOverride;
  return srverb::dspFromHost(d, v01);
}

}  // namespace

TEST(StudioReverbSpaceTest, KnobSweepIsContinuous) {
  // The fixed chain sweeps continuously in all three space modes (the old
  // double conversion pinned the 50 % knob to the range max). Pinned from
  // the skew curve: 0.5^(1/0.4) of the range span plus min.
  // 50 %: Lush decay 0.2 + 29.8*0.176777 ≈ 5.468 s, Nor 0.2 + 11.8*0.176777
  //       ≈ 2.286 s, Tgt 0.2 + 9.8*0.176777 ≈ 1.932 s; Lush pre
  //       250*0.176777 ≈ 44.19 ms, Nor 80*0.176777 ≈ 14.14 ms,
  //       Tgt 60*0.176777 ≈ 10.61 ms.
  // Endpoints: 0 % -> min (0.2 s / 0 ms), 100 % -> per-mode max.
  auto decayPreAt = [&](float v01, int space, float& dec, float& pre) {
    StudioReverb e;
    e.prepare(48000.0);
    StudioReverb::Params q;
    q.space = space;
    q.decay = v01;
    q.pre = v01;
    e.setParams(q);
    dec = e.engineParam(srverb::Decay);
    pre = e.engineParam(srverb::Predelay);
  };

  float dec = 0.0f, pre = 0.0f;

  decayPreAt(0.5f, 2, dec, pre);
  EXPECT_NEAR(dec, 5.468f, 0.05f) << "Lush 50 % decay (expected ≈5.47 s)";
  EXPECT_NEAR(pre, 44.19f, 0.5f) << "Lush 50 % predelay (expected ≈44.2 ms)";

  decayPreAt(0.5f, 1, dec, pre);
  EXPECT_NEAR(dec, 2.286f, 0.05f) << "Normal 50 % decay (expected ≈2.29 s)";
  EXPECT_NEAR(pre, 14.14f, 0.5f) << "Normal 50 % predelay (expected ≈14.1 ms)";

  decayPreAt(0.5f, 0, dec, pre);
  EXPECT_NEAR(dec, 1.932f, 0.05f) << "Tight 50 % decay (expected ≈1.93 s)";
  EXPECT_NEAR(pre, 10.61f, 0.5f) << "Tight 50 % predelay (expected ≈10.6 ms)";

  for (int space = 0; space < 3; ++space) {
    decayPreAt(0.0f, space, dec, pre);
    EXPECT_NEAR(dec, 0.2f, 1e-4f) << "space " << space << " 0 % decay must be the range min";
    EXPECT_NEAR(pre, 0.0f, 1e-4f) << "space " << space << " 0 % predelay must be the range min";
  }

  decayPreAt(1.0f, 2, dec, pre);
  EXPECT_NEAR(dec, 30.0f, 1e-3f) << "Lush 100 % decay must be the per-mode max";
  EXPECT_NEAR(pre, 250.0f, 1e-2f) << "Lush 100 % predelay must be the per-mode max";

  decayPreAt(1.0f, 1, dec, pre);
  EXPECT_NEAR(dec, 12.0f, 1e-3f) << "Normal 100 % decay must be the per-mode max";
  EXPECT_NEAR(pre, 80.0f, 1e-2f) << "Normal 100 % predelay must be the per-mode max";

  decayPreAt(1.0f, 0, dec, pre);
  EXPECT_NEAR(dec, 10.0f, 1e-3f) << "Tight 100 % decay must be the per-mode max";
  EXPECT_NEAR(pre, 60.0f, 1e-2f) << "Tight 100 % predelay must be the per-mode max";

  // Strictly increasing through the sweep in every space mode (no flat
  // clamp plateau).
  auto isIncreasing = [&](int space) {
    float prevDec = -1.0f, prevPre = -1.0f;
    for (int i = 0; i <= 10; ++i) {
      const float v01 = static_cast<float>(i) / 10.0f;
      float dec2 = 0.0f, pre2 = 0.0f;
      decayPreAt(v01, space, dec2, pre2);
      if (dec2 < prevDec) return false;
      if (i > 0 && (dec2 == prevDec || pre2 <= prevPre)) return false;
      prevDec = dec2;
      prevPre = pre2;
    }
    return true;
  };
  EXPECT_TRUE(isIncreasing(2)) << "Lush sweep is not strictly increasing";
  EXPECT_TRUE(isIncreasing(1)) << "Normal sweep is not strictly increasing";
  EXPECT_TRUE(isIncreasing(0)) << "Tight sweep is not strictly increasing";
}

TEST(StudioReverbSpaceTest, LushKeepsTableMaxima) {
  // Lush keeps the ported table maxima (decay 30 s, predelay 250 ms) with
  // no scale on size/diffusion/mix: the engine values follow the continuous
  // host chain at the ORIGINAL maxima.
  StudioReverb eng;
  eng.prepare(48000.0);

  for (float v01 : {0.1f, 0.3f, 0.5f, 0.9f, 1.0f}) {
    StudioReverb::Params p;
    p.space = 2;
    p.decay = v01;
    p.pre = v01;
    p.size = 0.5;
    p.diffusion = 0.5;
    eng.setParams(p);
    EXPECT_FLOAT_EQ(eng.engineParam(srverb::Decay), engineValueAt(srverb::Decay, v01))
        << "lush decay at " << v01;
    EXPECT_FLOAT_EQ(eng.engineParam(srverb::Predelay), engineValueAt(srverb::Predelay, v01))
        << "lush pre at " << v01;
  }

  // The 50 % knob is the continuous skew midpoint, NOT the clamped max.
  StudioReverb::Params pm;
  pm.space = 2;
  pm.decay = 0.5;
  pm.pre = 0.5;
  eng.setParams(pm);
  EXPECT_NEAR(eng.engineParam(srverb::Decay), 5.468f, 0.05f);
  EXPECT_NEAR(eng.engineParam(srverb::Predelay), 44.19f, 0.5f);

  // No scaling in Lush: size/diffusion are identity, mix uncapped.
  StudioReverb::Params pa;
  pa.space = 2;
  pa.size = 0.5;
  pa.diffusion = 0.5;
  eng.setParams(pa);
  EXPECT_FLOAT_EQ(eng.engineParam(srverb::Size), 0.5f);
  EXPECT_FLOAT_EQ(eng.engineParam(srverb::Diffusion), 0.5f);
  EXPECT_FLOAT_EQ(eng.mixScale(), 1.0f);
}

TEST(StudioReverbSpaceTest, NormalModeIsGuitarSized) {
  // Normal caps the decay range at 12 s and predelay at 80 ms (same skew
  // 0.4), so the sweep is continuous over 0.2–12 s / 0–80 ms and the 50 %
  // knob lands ≈2.286 s / ≈14.14 ms. It also scales size x0.78, diffusion
  // x0.82, and caps the house mix x0.85.
  StudioReverb eng;
  eng.prepare(48000.0);
  StudioReverb::Params p;
  p.space = 1;
  p.decay = 0.5;
  p.pre = 0.5;
  p.size = 0.5;
  p.diffusion = 0.5;
  eng.setParams(p);

  // Guitar-sized continuous sweep: the 50 % knob lands at the skew midpoint.
  EXPECT_NEAR(eng.engineParam(srverb::Decay), 2.286f, 0.05f)
      << "Nor 50 % decay (expected ≈2.29 s)";
  EXPECT_NEAR(eng.engineParam(srverb::Predelay), 14.14f, 0.5f)
      << "Nor 50 % predelay (expected ≈14.1 ms)";
  // Normal retunes size/diffusion and caps the house mix.
  EXPECT_FLOAT_EQ(eng.engineParam(srverb::Size), 0.39f);
  EXPECT_FLOAT_EQ(eng.engineParam(srverb::Diffusion), 0.41f);
  EXPECT_FLOAT_EQ(eng.mixScale(), 0.85f);

  // The range is genuinely ordered Tight < Normal < Lush: at a low knob
  // position the engine decay grows with the space mode's range max.
  auto engineDecayAt = [&](float v01, int space) {
    StudioReverb e;
    e.prepare(48000.0);
    StudioReverb::Params q;
    q.space = space;
    q.decay = v01;
    e.setParams(q);
    return e.engineParam(srverb::Decay);
  };
  const float tightLow = engineDecayAt(0.1f, 0);
  const float normLow = engineDecayAt(0.1f, 1);
  const float lushLow = engineDecayAt(0.1f, 2);
  EXPECT_LT(tightLow, normLow)
      << "Tight decay (" << tightLow << ") should be below Normal (" << normLow
      << ") at a 10 % knob";
  EXPECT_LT(normLow, lushLow)
      << "Normal decay (" << normLow << ") should be below Lush (" << lushLow
      << ") at a 10 % knob";
  EXPECT_GT(tightLow, 0.0f) << "Tight decay collapsed to zero";
}

TEST(StudioReverbSpaceTest, SpaceSelectorRoundTripsThroughChainState) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::StudioReverb, "left", 0);
  ASSERT_FALSE(id.empty());

  for (double v : {2.0, 1.0, 0.0}) {
    proc.setBlockParam(id, "studioReverbSpace", v);
    const juce::var state = proc.getChainState(-1);
    const t3k::ui::ChainState cs = t3k::ui::ChainState::parse(state);
    // The chain holds the single block we added, so its item is first.
    ASSERT_FALSE(cs.chain.empty()) << "no chain items in the serialized state";
    EXPECT_DOUBLE_EQ(cs.chain.front().studioReverbSpace, v)
        << "studioReverbSpace did not survive the state round trip at " << v;
  }
  proc.releaseResources();
}

TEST(StudioReverbSpaceTest, SpacesRenderOrderedTailLengths) {
  // End-to-end proof the engine sees the selector: same knobs, block mix
  // 1.0 — a 0.6 s burst, and the tail energy integrated over 0.8–2.2 s after
  // the burst starts (0.2–1.6 s into the tail) must order Tight < Normal <
  // Lush: the shorter decay range plus the lower per-space mix cap leaves
  // less energy in the deep tail.
  auto tailEnergy = [](int space, float& burstPeak) {
    TONE3000Processor proc;
    proc.setPlayConfigDetails(2, 2, 48000, 512);
    proc.prepareToPlay(48000, 512);
    const auto id = proc.addEffectBlock(EffectKind::StudioReverb, "left", 0);
    proc.setBlockParam(id, "mix", 1.0);
    proc.setBlockParam(id, "studioReverbSpace", (double)space);
    juce::AudioBuffer<float> buf(2, 4800);
    juce::MidiBuffer midi;
    const int burstBlocks = 6;   // 0.6 s burst
    const int totalBlocks = 24;  // 1.2 s more tail (window ends at 2.4 s)
    uint32_t seed = 0x5EEDu;
    float peak = 0.0f;
    double energy = 0.0;
    for (int b = 0; b < totalBlocks; ++b) {
      for (int ch = 0; ch < 2; ++ch) {
        float* p = buf.getWritePointer(ch);
        for (int i = 0; i < 4800; ++i) {
          if (b < burstBlocks) {
            seed = seed * 1664525u + 1013904223u;
            const float n =
                static_cast<float>(static_cast<int32_t>(seed) >> 8) / 8388608.0f;
            p[i] = 0.5f * n * (1.0f - static_cast<float>(i) / 4800.0f);
          } else {
            p[i] = 0.0f;
          }
        }
      }
      proc.processBlock(buf, midi);
      const float pk = buf.getMagnitude(0, 0, 4800);
      if (b < burstBlocks) peak = std::max(peak, pk);
      // Deep-tail window: blocks 8..22 = 0.8 s..2.2 s after the burst starts.
      if (b >= 8 && b <= 22)
        for (int ch = 0; ch < 2; ++ch)
          for (int i = 0; i < 4800; ++i) {
            const float v = buf.getSample(ch, i);
            energy += static_cast<double>(v) * v;
          }
    }
    proc.releaseResources();
    burstPeak = peak;
    return energy;
  };

  float burst = 0.0f;
  const double tightTail = tailEnergy(0, burst);
  const float tightBurst = burst;
  const double normTail = tailEnergy(1, burst);
  const float normBurst = burst;
  const double lushTail = tailEnergy(2, burst);
  const float lushBurst = burst;

  EXPECT_GT(lushBurst, 0.01f) << "Lush burst is silent";
  EXPECT_GT(normBurst, 0.01f) << "Normal burst is silent";
  EXPECT_GT(tightBurst, 0.01f) << "Tight burst is silent";
  EXPECT_GT(tightTail, 1e-8) << "Tight produced no tail";
  EXPECT_GT(normTail, 1e-8) << "Normal produced no tail";
  EXPECT_GT(lushTail, 1e-8) << "Lush produced no tail";
  EXPECT_LT(tightTail, normTail)
      << "Tight tail energy (" << tightTail << ") is not below the Normal "
         "tail (" << normTail << ") - the engine did not see the selector";
  EXPECT_LT(normTail, lushTail)
      << "Normal tail energy (" << normTail << ") is not below the Lush "
         "tail (" << lushTail << ") - the engine did not see the selector";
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
  p.space = 1;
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

TEST(StudioReverbVoiceTableTest, FactoryVoicesCoversEveryMode) {
  // StudioReVerb.cpp indexes srverb::factoryVoices() by the mode (voices[mode])
  // with no bounds check, so a voice row missing for any mode would be an OOB
  // read, not a test failure. Pin the two sides together: one factory row per
  // mode, and the appended "Reverse Swell" gated-reverse row (mode 24, the
  // last) is the raw algo-9 ReverseRoomEngine voice -- NOT remapped by
  // kOwnEngineByName (PresetCalibration.hpp), which is what would pull the
  // row onto another engine.
  ASSERT_EQ(srverb::factoryVoices().size(),
            static_cast<size_t>(StudioReverb::kNumModes));
  // A silent reorder of the shared rows would renumber every saved mode int;
  // pin a mid-list row so the ordering itself is pinned, not just the size.
  EXPECT_EQ(std::string(std::string_view(srverb::factoryVoices()[17].name)),
            "Reverse Taps");
  const auto& back = srverb::factoryVoices().back();
  EXPECT_EQ(std::string(std::string_view(back.name)), "Reverse Swell");
  EXPECT_EQ(back.algorithm, 9);
  EXPECT_EQ(std::string(StudioReverb::modeName(StudioReverb::kNumModes - 1)),
            "Reverse Swell");
}
