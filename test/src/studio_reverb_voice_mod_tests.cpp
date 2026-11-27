// StudioReverb per-voice mod defaults: a voice change re-seeds the block's
// modRate/modDepth params to the selected voice's built-in factory mod (its
// row's mod_rate/mod_depth through the ported 0..1 knob math), a fresh block
// starts at voice 0's, later knob writes are not overridden, and the small
// room (voice 11, "Small Drum Room") renders with calm, bounded modulation
// instead of the old wild 5 Hz / depth-0.5 default.

#include "Processor.h"
#include "effects/studioreverb/StudioReverb.h"
#include "PresetCalibration.hpp"  // srverb::factoryVoices

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <cmath>
#include <cstdint>
#include <vector>

namespace {

constexpr double kFs = 48000.0;
constexpr int kBlockSize = 4096;

// The block's 0..1 knob value a voice's factory mod_rate/mod_depth maps to
// (the exact ported range math the chain layer uses).
double voiceMod01(int voice, bool rate) {
  const auto& v = srverb::factoryVoices()[static_cast<size_t>(voice)];
  const srverb::ParamDesc& d =
      srverb::paramDesc(srverb::paramIndexForId(rate ? "mod_rate" : "mod_depth"));
  return srverb::rangeTo01(d, rate ? v.modRate : v.modDepth);
}

// The 0..1 param value of one block in the chain state (-1 if absent).
double propOf(const juce::var& p, const char* key) {
  const auto* d = p.getDynamicObject();
  return (d != nullptr && d->hasProperty(key))
      ? static_cast<double> (d->getProperty (key))
      : -1.0;
}

// The chain-state params object of one block (by id), or an empty var.
// A var copy, so the object outlives the state's temporary.
juce::var paramsOf(const juce::var& state, const std::string& id) {
  for (int i = 0; i < state["chain"].size(); ++i) {
    const auto item = state["chain"][i];
    if (item["blockId"].toString().toStdString() == id)
      if (item["params"].isObject())
        return item["params"];
  }
  return juce::var();
}

TEST(StudioReverbVoiceMod, VoiceElevenIsSmallDrumRoom) {
  // The index the whole test pins: the "Small Room" voice is factory row 11.
  EXPECT_EQ(std::string (std::string_view (srverb::factoryVoices()[11].name)),
            "Small Drum Room");
}

TEST(StudioReverbVoiceMod, NewBlockStartsAtVoiceZeroMod) {
  TONE3000Processor proc;
  proc.prepareToPlay(kFs, kBlockSize);
  const std::string id = proc.addEffectBlock(EffectKind::StudioReverb, "left", 0);
  const juce::var p = paramsOf(proc.getChainState(-1), id);
  ASSERT_TRUE(p.isObject());
  EXPECT_DOUBLE_EQ(propOf(p, "studioReverbModRate"), voiceMod01(0, true));
  EXPECT_DOUBLE_EQ(propOf(p, "studioReverbModDepth"), voiceMod01(0, false));
}

TEST(StudioReverbVoiceMod, ModeChangeReseedsModToVoiceValues) {
  TONE3000Processor proc;
  proc.prepareToPlay(kFs, kBlockSize);
  const std::string id = proc.addEffectBlock(EffectKind::StudioReverb, "left", 0);
  ASSERT_TRUE(proc.setBlockParam(id, "studioReverbMode", 11.0));
  const juce::var p = paramsOf(proc.getChainState(-1), id);
  ASSERT_TRUE(p.isObject());
  EXPECT_DOUBLE_EQ(propOf(p, "studioReverbModRate"), voiceMod01(11, true));
  EXPECT_DOUBLE_EQ(propOf(p, "studioReverbModDepth"), voiceMod01(11, false));

  // A later voice re-seeds again (Medium Drum Room, a different row).
  ASSERT_TRUE(proc.setBlockParam(id, "studioReverbMode", 12.0));
  const juce::var q = paramsOf(proc.getChainState(-1), id);
  ASSERT_TRUE(q.isObject());
  EXPECT_DOUBLE_EQ(propOf(q, "studioReverbModRate"), voiceMod01(12, true));
  EXPECT_DOUBLE_EQ(propOf(q, "studioReverbModDepth"), voiceMod01(12, false));
}

TEST(StudioReverbVoiceMod, KnobWritesAfterModeChangeAreKept) {
  TONE3000Processor proc;
  proc.prepareToPlay(kFs, kBlockSize);
  const std::string id = proc.addEffectBlock(EffectKind::StudioReverb, "left", 0);
  ASSERT_TRUE(proc.setBlockParam(id, "studioReverbMode", 11.0));
  ASSERT_TRUE(proc.setBlockParam(id, "studioReverbModDepth", 0.5));
  const juce::var p = paramsOf(proc.getChainState(-1), id);
  ASSERT_TRUE(p.isObject());
  // The user's knob value survives — only a MODE change re-seeds.
  EXPECT_DOUBLE_EQ(propOf(p, "studioReverbModDepth"), 0.5);
  // A further mode change re-seeds on top of it.
  ASSERT_TRUE(proc.setBlockParam(id, "studioReverbMode", 12.0));
  const juce::var q = paramsOf(proc.getChainState(-1), id);
  ASSERT_TRUE(q.isObject());
  EXPECT_DOUBLE_EQ(propOf(q, "studioReverbModDepth"), voiceMod01(12, false));
}

// ── Render: the small room's built-in mod is calm, not a wobble machine ────

// Deterministic 0..1 LCG noise (same generator the sweep tests use).
struct Lcg {
  uint32_t s = 0x2545F491u;
  Lcg(uint32_t seed) : s (seed) {}
  float next() {
    s = s * 1664525u + 1013904223u;
    return (float)(s >> 8) / 16777216.0f * 2.0f - 1.0f;
  }
};

struct Render {
  std::vector<float> samples;
};

// Drive a StudioReverb block (48 kHz) with 1.5 s of continuous low-level
// noise (seeded): steady state, so any envelope modulation is the mod LFO.
// `modRate01`/`modDepth01` are the block mod knobs; everything else sits at
// the voice's block defaults.
Render renderVoiceMod(int voice, double modRate01, double modDepth01,
                      uint32_t seed) {
  Render r;
  StudioReverb block;
  block.prepare(kFs);
  block.reset();
  StudioReverb::Params p;
  p.mode = voice;
  p.space = 1.0;  // Normal
  p.modRate = modRate01;
  p.modDepth = modDepth01;
  block.setParams(p);

  Lcg noise (seed);
  constexpr int kTotal = 72000;  // 1.5 s
  juce::AudioBuffer<float> buf(1, kBlockSize);
  for (int i = 0; i < kTotal; i += kBlockSize) {
    buf.clear(0, kBlockSize);
    for (int c = 0; c < kBlockSize; ++c)
      buf.setSample(0, c, 0.12f * noise.next());
    block.process(buf);
    r.samples.insert(r.samples.end(), buf.getReadPointer(0),
                     buf.getReadPointer(0) + kBlockSize);
  }
  return r;
}

// Per-100 ms window peak variation of the steady output (from
// `fromSample` on): (max - min) / mean over the window peaks. A reverb
// pumping wildly swings its 100 ms peaks by a large fraction of their
// mean; a calm room's peaks stay close together.
double windowPeakVariation(const Render& r, int fromSample) {
  constexpr int kWin = 4800;  // 100 ms at 48 kHz
  std::vector<double> peaks;
  for (int i = fromSample; i + kWin <= (int) r.samples.size(); i += kWin) {
    double peak = 0.0;
    for (int c = 0; c < kWin; ++c)
      peak = std::max(peak, std::abs((double) r.samples[i + c]));
    peaks.push_back(peak);
  }
  EXPECT_GE(peaks.size(), 4u);
  double lo = 1e30, hi = -1e30, sum = 0.0;
  for (double v : peaks) {
    lo = std::min(lo, v);
    hi = std::max(hi, v);
    sum += v;
  }
  const double mean = sum / (double) peaks.size();
  EXPECT_GT(mean, 1e-5);  // the steady output is audible, not silent
  return (hi - lo) / mean;
}

// Every sample finite and inside the house no-runaway ceiling.
bool bounded(const Render& r) {
  for (float x : r.samples)
    if (!std::isfinite(x) || std::abs(x) >= 1.5f)
      return false;
  return true;
}

TEST(StudioReverbVoiceMod, SmallRoomBuiltInModIsCalm) {
  // The voice's own built-in mod (what a voice select now installs) vs the
  // old wild block defaults (modRate 0.5 -> ~5.05 Hz, modDepth 0.5).
  const Render calm =
      renderVoiceMod(11, voiceMod01(11, true), voiceMod01(11, false),
                     0x2545F491u);
  const Render wild = renderVoiceMod(11, 0.5, 0.5, 0x2545F491u);
  // Both configs render bounded (no runaway / DC pin)...
  EXPECT_TRUE(bounded(calm));
  EXPECT_TRUE(bounded(wild));
  // ...and the built-in mod's steady state (from 0.5 s on, the build-up has
  // settled) stays modest: the per-100 ms window peaks swing by well under
  // half of their mean — a loose "not wild" bound, no pumping.
  const double calmVar = windowPeakVariation(calm, 24000);
  EXPECT_LT(calmVar, 0.5);
}

}  // namespace
