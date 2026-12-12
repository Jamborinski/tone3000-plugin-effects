// m02657 item 7: adding an effect into a clicked slot must land AT that
// slot, not at the front of the chain. The lane model (kMinLaneSlots insert
// placeholders) lets effect blocks sit with mid-lane GAPS between them
// (removeChainBlock leaves the slot empty — item 8); addEffectBlock must
// detect the INSERT in the target position and REPLACE it instead of
// prepending.
#include "Processor.h"
#include "test_helpers.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>

namespace {

using juce::var;

// Effect kind string at lane index i ("insert" for a placeholder, "" if
// absent / not an object).
juce::String kindAt(const var& state, int i) {
  var arr = state["chain"];
  if (i < 0 || i >= arr.size())
    return {};
  var item = arr[i];
  const juce::DynamicObject* d = item.getDynamicObject();
  if (d == nullptr)
    return {};
  const juce::String kind = d->getProperty("kind").toString();
  if (kind == "insert")
    return "insert";
  // Effect blocks: return the specific effect kind name.
  return d->getProperty("effectKind").toString();
}

int laneSize(const var& state) {
  return static_cast<int>(state["chain"].size());
}

bool laneHasBlock(const var& state, const juce::String& blockId) {
  var arr = state["chain"];
  for (int i = 0; i < arr.size(); ++i) {
    const juce::DynamicObject* d = arr[i].getDynamicObject();
    if (d != nullptr &&
        d->getProperty("blockId").toString() == blockId)
      return true;
  }
  return false;
}

}  // namespace

TEST(AddAtSlot, InsertSlotFillsAndLaneTrimsToFloor) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);

  const auto idChorus = proc.addEffectBlock(EffectKind::Chorus, "left", 0);
  const auto idTremolo = proc.addEffectBlock(EffectKind::Tremolo, "left", 1);
  const auto idDelay = proc.addEffectBlock(EffectKind::Delay, "left", 0);
  ASSERT_FALSE(idChorus.empty());
  ASSERT_FALSE(idTremolo.empty());
  ASSERT_FALSE(idDelay.empty());
  // Chorus@0 and tremolo@1 each REPLACED the insert slot they landed on;
  // delay@0 hit a tone slot, so it spliced in front and the lane grew to 6 —
  // then normalizeLaneInserts trimmed the surplus insert back to the
  // kMinLaneSlots floor (upstream lane model): [delay, chorus, tremolo,
  // INSERT, INSERT].
  {
    const var state = proc.getChainState(-1);
    EXPECT_EQ(laneSize(state), 5);
    EXPECT_EQ(kindAt(state, 0), "delay");
    EXPECT_EQ(kindAt(state, 1), "chorus");
    EXPECT_EQ(kindAt(state, 2), "tremolo");
  }

  // Remove the MIDDLE block (chorus, index 1): removeChainBlock leaves a
  // persistent in-place gap (m02657 design; the Dec-7 merge-port compaction
  // is superseded again after the node-view shove report) — the neighbours
  // keep their slots, lane [delay, INSERT, tremolo, INSERT, INSERT].
  ASSERT_TRUE(proc.removeChainBlock(idChorus));
  {
    const var state = proc.getChainState(-1);
    EXPECT_EQ(laneSize(state), 5);
    EXPECT_EQ(kindAt(state, 0), "delay");
    EXPECT_EQ(kindAt(state, 1), "insert") << "the gap stays in place";
    EXPECT_EQ(kindAt(state, 2), "tremolo") << "the right neighbour keeps its slot";
    EXPECT_FALSE(laneHasBlock(state, juce::String(idChorus)));
  }

  // Add a Delay at index 1 (the gap slot): it REPLACES the placeholder
  // — the lane stays at the floor and the new block sits between the two
  // neighbours, not at the front of the chain.
  const auto idNew = proc.addEffectBlock(EffectKind::Delay, "left", 1);
  ASSERT_FALSE(idNew.empty());
  const var state = proc.getChainState(-1);
  EXPECT_EQ(laneSize(state), 5);  // in-place replace at the floor
  EXPECT_EQ(kindAt(state, 0), "delay");
  EXPECT_EQ(kindAt(state, 1), "delay");  // landed in the clicked slot
  EXPECT_EQ(kindAt(state, 2), "tremolo");
  EXPECT_TRUE(laneHasBlock(state, juce::String(idNew)));
}

TEST(AddAtSlot, TrailingInsertIsFilledAtTheEnd) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);

  // [chorus, INSERT x4]
  proc.addEffectBlock(EffectKind::Chorus, "left", 0);
  ASSERT_EQ(laneSize(proc.getChainState(-1)), 5);

  // Add a Delay AT the lane end: it fills the LAST slot, not the front.
  const auto idB = proc.addEffectBlock(EffectKind::Delay, "left", 4);
  ASSERT_FALSE(idB.empty());
  const var state = proc.getChainState(-1);
  EXPECT_EQ(laneSize(state), 5);
  EXPECT_EQ(kindAt(state, 0), "chorus");
  EXPECT_EQ(kindAt(state, 4), "delay");  // the tail slot, in place
}

// Audit W2-1: removing an EFFECT block (or power-toggling one) mid-playback
// must ride the wet fade, not splice the waveform. The removal path routes
// through requestSwapFadeAndWait; its audible gate used to require a model
// engine (namEngine/convolverMono), classifying every plain effect block as
// "nothing audible" and splicing a live delay tail (an audible click). The
// power toggle already rode wetFadeGain for every block type; this pins both
// laws on a feedback delay's live tail. Pre-fix the removal splices: the
// step cap below fails (splice step ~ the recirculating tail's amplitude,
// far above the sine's per-sample step).
TEST(AddAtSlot, EffectRemovalAndPowerToggleNeverClick) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  // Two hot-tail delay blocks. A pins the removal fade gate (Audit W2-1: an
  // enabled effect block IS audible -- requestSwapFadeAndWait must glide its
  // wet to bypass before detaching); B pins the power-toggle-OFF glide (the
  // wetFadeGain law, type-agnostic already; pinned as regression). They stay
  // independent: A is never toggled, so its removal rides the gate from the
  // steady state, and B's toggle-off never needs a resume.
  // Scope note: power-toggle-ON resume is deliberately NOT covered -- a
  // parked Delay ring resumes with a frozen-line catch-up splice one delay
  // line later (pre-existing, unaudited; Audit Wave-2 new finding, deferred
  // to a user decision on the Q-F1-style wet re-prime fix).
  const auto idA = proc.addEffectBlock(EffectKind::Delay, "left", 0);
  const auto idB = proc.addEffectBlock(EffectKind::Delay, "left", 1);
  ASSERT_FALSE(idA.empty());
  ASSERT_FALSE(idB.empty());
  for (const auto& id : {idA, idB}) {
    // A hot feedback tail: removal or bypass splices the recirculating wave.
    ASSERT_TRUE(proc.setBlockParam(id, "delayTimeMs", 200.0));
    ASSERT_TRUE(proc.setBlockParam(id, "delayFeedback", 0.7));
    ASSERT_TRUE(proc.setBlockParam(id, "mix", 1.0));
  }

  std::atomic<bool> stop{false};
  std::atomic<float> maxStep{0.0f};
  std::thread pump([&] {
    const int loopFrames = 93 * 512;  // 248 whole 250 Hz cycles: seamless
    const auto sine = makeSine(loopFrames, 250.0, 0.4f);
    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    int offset = 0;
    float last[2] = {0.0f, 0.0f};
    while (!stop.load()) {
      buffer.copyFrom(0, 0, sine.data() + offset, 512);
      buffer.copyFrom(1, 0, sine.data() + offset, 512);
      offset = (offset + 512) % loopFrames;
      proc.processBlock(buffer, midi);
      float step = maxStep.load();
      for (int ch = 0; ch < 2; ++ch) {
        const float* x = buffer.getReadPointer(ch);
        for (int i = 0; i < 512; ++i) {
          step = std::max(step, std::abs(x[i] - last[ch]));
          last[ch] = x[i];
        }
      }
      maxStep.store(step);
      juce::Thread::sleep(1);  // ~10x real-time
    }
  });

  juce::Thread::sleep(400);  // settle past the restore fade-in
  maxStep.store(0.0f);
  juce::Thread::sleep(200);
  const float steadyStep = maxStep.load();
  ASSERT_GT(steadyStep, 1e-5f) << "the rig should be audibly processing";

  // Power toggle B off: its wet mix glides to bypass (the wetFadeGain law).
  EXPECT_TRUE(proc.setBlockParam(idB, "enabled", 0.0));
  juce::Thread::sleep(200);

  // Removal of A mid-tail: requestSwapFadeAndWait must classify the effect
  // block as audible and glide its wet to bypass before detaching.
  EXPECT_TRUE(proc.removeChainBlock(idA));
  juce::Thread::sleep(200);
  stop.store(true);
  pump.join();

  EXPECT_LE(maxStep.load(), steadyStep * 1.5f + 1e-4f)
      << "an effect removal/power toggle stepped the waveform (the fade gate "
         "excluded the effect block)";
}
