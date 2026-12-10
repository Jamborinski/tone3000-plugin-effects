// StudioReverb state restore: the 25-voice selector + the 9 user knobs
// round-trip the real state format (previously only studioReverbSpace did —
// a restored Small Room came back as a wobbling voice-0 Plate), and the
// mod knobs re-seed from the restored voice's factory row on every load so a
// stale wild value from a pre-voicing save can't survive a restart. Plus the
// diagnostic render: voice 11 (Small Room) at its factory mod renders calm
// at 48 kHz, while the old wild 0.25/0.4 knobs pump audibly.

#include "chain_test_helpers.h"
#include "effects/studioreverb/StudioReverb.h"
#include "PresetCalibration.hpp"  // srverb::factoryVoices

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <cmath>
#include <cstring>

namespace {

constexpr double kFs = 48000.0;
constexpr int kBlockSize = 4096;

// The block's 0..1 knob value a voice's factory mod_rate/mod_depth maps to
// (the exact ported range math the chain layer re-seeds with).
double voiceMod01(int voice, bool rate) {
  const auto& v = srverb::factoryVoices()[static_cast<size_t>(voice)];
  const srverb::ParamDesc& d =
      srverb::paramDesc(srverb::paramIndexForId(rate ? "mod_rate" : "mod_depth"));
  return srverb::rangeTo01(d, rate ? v.modRate : v.modDepth);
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

double propOf(const juce::var& p, const char* key) {
  const auto* d = p.getDynamicObject();
  return (d != nullptr && d->hasProperty(key))
      ? static_cast<double> (d->getProperty (key))
      : -1.0;
}

// ── Diagnostic render: is the small room's built-in mod calm? ────────────────

// Render the 0.5 s 440 Hz burst + 6 s tail through the voice and return the
// peak |output| of the window [fromS, toS). Deterministic input + engine,
// so two renders differ only in the LFO.
juce::AudioBuffer<float> renderBurstTail(int voice, double modRate01,
                                         double modDepth01) {
  StudioReverb block;
  block.prepare(kFs);
  block.reset();
  StudioReverb::Params p;
  p.mode = voice;
  p.space = 1.0;  // Normal
  p.modRate = modRate01;
  p.modDepth = modDepth01;
  block.setParams(p);

  // Total length must be an exact multiple of kBlockSize: the render loop
  // writes whole blocks into out, so any remainder overruns the buffer.
  constexpr int kBurst = 24000;    // 0.5 s
  constexpr int kTotal = 76 * kBlockSize;  // 311296 ≈ 6.48 s (burst + tail)
  juce::AudioBuffer<float> out(1, kTotal);
  juce::AudioBuffer<float> buf(1, kBlockSize);
  for (int i = 0; i < kTotal; i += kBlockSize) {
    buf.clear(0, kBlockSize);
    for (int c = 0; c < kBlockSize; ++c) {
      const int t = i + c;
      buf.setSample(0, c, (t < kBurst)
          ? 0.4f * std::sin(2.0 * M_PI * 440.0 * (t / kFs))
          : 0.0f);
    }
    block.process(buf);
    const float* src = buf.getReadPointer(0);
    float* dst = out.getWritePointer(0) + i;
    std::memcpy(dst, src, (size_t) kBlockSize * sizeof(float));
  }
  return out;
}

// The mod LFO's audible contribution: the peak of (render at depth d minus
// render at depth 0) over the tail, normalised by the tail's own peak. The
// engine is deterministic, so the difference IS the modulation, decay fit
// and all.
double lfoSwing(int voice, double modRate01, double modDepth01) {
  const auto withLfo = renderBurstTail(voice, modRate01, modDepth01);
  const auto noLfo = renderBurstTail(voice, modRate01, 0.0);
  double diff = 0.0, level = 0.0;
  const int a = (int) (0.5 * kFs);
  for (int i = a; i < withLfo.getNumSamples(); ++i) {
    diff = std::max(diff, std::abs((double)(withLfo.getSample(0, i)
                                            - noLfo.getSample(0, i))));
    level = std::max(level, std::abs((double) noLfo.getSample(0, i)));
  }
  return level > 1e-9 ? diff / level : 0.0;
}

TEST(StudioReverbStateRestore, SmallRoomFactoryModIsCalmVsWild) {
  // The voice's own built-in mod (what a mode select or a state restore now
  // installs) vs the old wild 0.25/0.4 block knobs, at 48 kHz: the LFO's
  // peak contribution to a tone burst's tail (differential render), as a
  // fraction of the tail level.
  const double factory = lfoSwing(11, voiceMod01(11, true), voiceMod01(11, false));
  const double wild = lfoSwing(11, 0.25, 0.4);
  // Voice 0 (Plate) factory mod for reference: the value a block used to
  // silently fall back to after a state restore lost the mode.
  const double plate = lfoSwing(0, voiceMod01(0, true), voiceMod01(0, false));
  std::cout << "  wobble (LFO tail swing, frac of tail): small-room factory="
            << factory << "  wild 0.25/0.4=" << wild
            << "  plate factory=" << plate << std::endl;
  // The factory row's LFO is the calm one: well under a 5 % tail swing, and
  // the old wild knobs pump a clearly larger one.
  EXPECT_LT(factory, 0.05);
  EXPECT_GT(wild, factory);
  EXPECT_GT(wild, 2.0 * factory);
}

// ── State round trip: the voice + the knobs survive a save/load ──────────────

// The ChainSnapshot tree inside a REAL save blob (the public
// getStateInformation): "T3KB" magic + format flag + raw (0) or gzip (1)
// ValueTree payload (see ProcessorState.cpp::getStateInformation). Parsing
// through the true bytes pins the format a session save actually writes.
juce::ValueTree snapshotFromStateBlob(juce::AudioProcessor& proc) {
  juce::MemoryBlock blob;
  proc.getStateInformation(blob);
  const char* data = static_cast<const char*> (blob.getData());
  const size_t size = blob.getSize();
  EXPECT_GT(size, 13u);
  EXPECT_EQ(std::string(data, 4), "T3KB");
  const int flag = static_cast<unsigned char> (data[4]);
  const juce::ValueTree state = (flag == 1)
      ? juce::ValueTree::readFromGZIPData(data + 13, size - 13)
      : juce::ValueTree::readFromData(data + 5, size - 5);
  return state.getChildWithName("ChainSnapshot");
}

// Add a StudioReverb block to `proc`, move it to Small Room with a few knob
// changes, and return the real save snapshot for it.
std::pair<juce::ValueTree, std::string> makeSmallRoomChain(ChainTestProcessor& proc) {
  proc.setPlayConfigDetails(1, 1, kFs, kBlockSize);
  proc.prepareToPlay(kFs, kBlockSize);
  const std::string id = proc.addEffectBlock(EffectKind::StudioReverb, "left", 0);
  EXPECT_FALSE(id.empty());
  EXPECT_TRUE(proc.setBlockParam(id, "studioReverbMode", 11.0));
  EXPECT_TRUE(proc.setBlockParam(id, "studioReverbDecay", 0.3));
  EXPECT_TRUE(proc.setBlockParam(id, "studioReverbWidth", 0.8));
  EXPECT_TRUE(proc.setBlockParam(id, "studioReverbDuck", 0.1));
  return { snapshotFromStateBlob(proc), id };
}

// The one StudioReverb block tree in a snapshot's left lane (the lane pads
// insert slots, so pick by effectKind, not index).
juce::ValueTree blockInSnapshot(const juce::ValueTree& snapshot) {
  const juce::ValueTree lane = snapshot.getChildWithName("ChainBlocks");
  for (int i = 0; i < lane.getNumChildren(); ++i)
    if (lane.getChild(i).getProperty("effectKind").toString() == "studioreverb")
      return lane.getChild(i);
  ADD_FAILURE() << "no studioreverb block in the snapshot";
  return {};
}

TEST(StudioReverbStateRestore, VoiceAndKnobsRoundTripState) {
  ChainTestProcessor in;
  const auto [snapshot, id] = makeSmallRoomChain(in);

  ChainTestProcessor out;
  out.setPlayConfigDetails(1, 1, kFs, kBlockSize);
  out.prepareToPlay(kFs, kBlockSize);
  out.restoreFromTree(snapshot);
  ASSERT_TRUE(waitForChainLoaded(out));

  const juce::var p = paramsOf(out.getChainState(-1), id);
  ASSERT_TRUE(p.isObject());
  EXPECT_DOUBLE_EQ(propOf(p, "studioReverbMode"), 11.0);   // Small Room, not Plate
  EXPECT_DOUBLE_EQ(propOf(p, "studioReverbDecay"), 0.3);
  EXPECT_DOUBLE_EQ(propOf(p, "studioReverbWidth"), 0.8);
  EXPECT_DOUBLE_EQ(propOf(p, "studioReverbDuck"), 0.1);
  // The mod comes back at the voice's built-in values, as on a mode select.
  EXPECT_DOUBLE_EQ(propOf(p, "studioReverbModRate"), voiceMod01(11, true));
  EXPECT_DOUBLE_EQ(propOf(p, "studioReverbModDepth"), voiceMod01(11, false));
}

// A pre-voicing save carried the wild 0.25/0.4 mod values: the restore must
// re-seed them from the restored voice, not honour the stale file values.
TEST(StudioReverbStateRestore, StaleWildModInStateIsReseeded) {
  ChainTestProcessor in;
  const auto [snapshot, id] = makeSmallRoomChain(in);
  juce::ValueTree block = blockInSnapshot(snapshot);
  block.setProperty("studioReverbModRate", 0.25, nullptr);
  block.setProperty("studioReverbModDepth", 0.4, nullptr);

  ChainTestProcessor out;
  out.setPlayConfigDetails(1, 1, kFs, kBlockSize);
  out.prepareToPlay(kFs, kBlockSize);
  out.restoreFromTree(snapshot);
  ASSERT_TRUE(waitForChainLoaded(out));

  const juce::var p = paramsOf(out.getChainState(-1), id);
  ASSERT_TRUE(p.isObject());
  EXPECT_DOUBLE_EQ(propOf(p, "studioReverbModRate"), voiceMod01(11, true));
  EXPECT_DOUBLE_EQ(propOf(p, "studioReverbModDepth"), voiceMod01(11, false));
}

// A state from before the voice knobs persisted at all (only space, or
// nothing): restores at voice 0 with voice 0's built-in mod — the calm
// fallback, never the wild 0.25/0.4 block defaults.
TEST(StudioReverbStateRestore, LegacyStateRestoresVoiceZeroBuiltInMod) {
  juce::ValueTree snapshot("ChainSnapshot");
  juce::ValueTree lane("ChainBlocks");
  juce::ValueTree block("ChainBlock");
  block.setProperty("id", "sr-restore-1", nullptr);
  block.setProperty("type", "effect", nullptr);
  block.setProperty("enabled", true, nullptr);
  block.setProperty("effectKind", "studioreverb", nullptr);
  lane.appendChild(block, nullptr);
  snapshot.appendChild(lane, nullptr);

  ChainTestProcessor out;
  out.setPlayConfigDetails(1, 1, kFs, kBlockSize);
  out.prepareToPlay(kFs, kBlockSize);
  out.restoreFromTree(snapshot);
  ASSERT_TRUE(waitForChainLoaded(out));

  const juce::var p = paramsOf(out.getChainState(-1), "sr-restore-1");
  ASSERT_TRUE(p.isObject());
  EXPECT_DOUBLE_EQ(propOf(p, "studioReverbMode"), 0.0);
  EXPECT_DOUBLE_EQ(propOf(p, "studioReverbModRate"), voiceMod01(0, true));
  EXPECT_DOUBLE_EQ(propOf(p, "studioReverbModDepth"), voiceMod01(0, false));
}

}  // namespace
