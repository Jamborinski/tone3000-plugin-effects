// Model-cache persistence tests (issue #127: Logic project bloat).
//
// The invariant under test: DAW state (and presets, same snapshot code)
// embeds model bytes only for models the block's tone still references (the
// active model, plus a local tone's full stored list), and restores seed
// only those back. Auditioned catalog models stay an in-memory
// convenience: switchModel collapses toneJson to the active model, so
// persisting the leftover bytes would write 50-224 MB states that hosts then
// multiply across autosaves/backups, with no way to ever use them again.
//
// Also pinned: a state whose activeModelId is missing from its own toneJson
// (older builds could drift the two apart) loads from the embedded bytes
// instead of stranding the block on a retry that can never resolve.
#include "Processor.h"
#include "chain_test_helpers.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <functional>
#include <vector>

#include "StateSizeBlob.h"

namespace {

// Append one more cached model to a block tree's ModelCache child, the shape
// older builds wrote for every model the user ever auditioned.
void appendCachedModel(juce::ValueTree& block, int modelId, const char* fileName) {
  juce::MemoryBlock bytes;
  EXPECT_TRUE(testFile(fileName).loadFileAsData(bytes));
  juce::ValueTree cached("CachedModel");
  cached.setProperty("modelId", modelId, nullptr);
  cached.setProperty("data", juce::var(bytes), nullptr);
  block.getChildWithName("ModelCache").appendChild(cached, nullptr);
}


// Sorted ids of the models a saved state embeds for one block.
std::vector<int> cachedModelIds(const juce::ValueTree& state, const juce::String& blockId) {
  const juce::ValueTree snapshot = state.getChildWithName("ChainSnapshot");
  std::vector<int> ids;
  for (const auto* laneName : {"ChainBlocks", "RightChainBlocks"}) {
    const juce::ValueTree lane = snapshot.getChildWithName(laneName);
    for (int i = 0; i < lane.getNumChildren(); ++i) {
      const juce::ValueTree block = lane.getChild(i);
      if (block.getProperty("id").toString() != blockId)
        continue;
      const juce::ValueTree cache = block.getChildWithName("ModelCache");
      for (int j = 0; j < cache.getNumChildren(); ++j)
        ids.push_back(cache.getChild(j).getProperty("modelId"));
    }
  }
  std::sort(ids.begin(), ids.end());
  return ids;
}

// One block's row in the chain-state payload, by id.
juce::var chainStateBlock(TONE3000Processor& proc, const juce::String& blockId) {
  const juce::var state = proc.getChainState(-1);
  for (const auto* laneKey : {"chain", "chainRight"})
    if (const auto* lane = state[laneKey].getArray())
      for (const auto& item : *lane)
        if (item["blockId"].toString() == blockId)
          return item;
  return {};
}

// Poll the chain state until `done` holds for the block (background loads
// land on the pool's schedule).
bool waitForBlock(TONE3000Processor& proc, const juce::String& blockId,
                  const std::function<bool(const juce::var&)>& done, int timeoutMs = 20000) {
  const auto deadline = juce::Time::getMillisecondCounter() + static_cast<juce::uint32>(timeoutMs);
  while (juce::Time::getMillisecondCounter() < deadline) {
    const juce::var block = chainStateBlock(proc, blockId);
    if (block.isObject() && done(block))
      return true;
    juce::Thread::sleep(20);
  }
  return false;
}

// The model object switchModel receives from the UI (full catalog entry).
juce::var makeModelVar(int id, const juce::String& name, const juce::String& url) {
  juce::DynamicObject::Ptr model = new juce::DynamicObject();
  model->setProperty("id", id);
  model->setProperty("name", name);
  model->setProperty("model_url", url);
  return juce::var(model.get());
}

// A file:// URL whose target (and stash re-root, thanks to the unique leaf)
// doesn't exist: a fetch of it fails deterministically, with no network.
juce::String deadLocalUrl(const char* extension) {
  const juce::File missing =
      juce::File::getSpecialLocation(juce::File::tempDirectory)
          .getChildFile("t3k-missing-" + juce::Uuid().toString() + extension);
  return juce::URL(missing).toString(false);
}

juce::ValueTree monoSnapshot(const juce::ValueTree& block) {
  juce::ValueTree snapshot("ChainSnapshot");
  juce::ValueTree left("ChainBlocks");
  left.appendChild(block, nullptr);
  snapshot.appendChild(left, nullptr);
  return snapshot;
}

TEST(StateCacheTest, SaveEmbedsOnlyModelsTheToneStillReferences) {
  ChainTestProcessor proc;

  // A catalog NAM block as switchModel leaves it (toneJson names only the
  // active model 100), restored from a state that also carries two
  // auditioned leftovers, the shape older builds persisted.
  auto block = makeNamBlockTree("blk-a", 1, 100);
  appendCachedModel(block, 101, "a2-amp-test.nam");
  appendCachedModel(block, 102, "a2-amp-test.nam");
  proc.restoreFromTree(monoSnapshot(block));
  ASSERT_TRUE(waitForChainLoaded(proc));

  juce::MemoryBlock saved;
  proc.getStateInformation(saved);
  const juce::ValueTree state = parseFlagAwareStateBlob(saved);
  ASSERT_TRUE(state.isValid());
  EXPECT_EQ(cachedModelIds(state, "blk-a"), (std::vector<int>{100}));

  // The slimmed state must still reopen offline: the tone's model_url is
  // unfetchable, so a successful load proves the active bytes rode along.
  ChainTestProcessor reopened;
  reopened.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
  EXPECT_TRUE(waitForChainLoaded(reopened));
}

TEST(StateCacheTest, LocalTonePersistsItsFullModelListAndSwitchesOffline) {
  ChainTestProcessor proc;

  // A drop-loaded local tone stores every model (that's its offline switch
  // catalog), so all of them are referenced and must survive the save.
  auto block = makeIrBlockTree("blk-local", 7, 300);
  block.setProperty(
      "toneJson",
      "{\"id\":7,\"title\":\"My Drops\",\"format\":\"ir\",\"local\":true,"
      "\"models\":[{\"id\":300,\"name\":\"drop-a\",\"model_url\":\"https://test.invalid/drop-a.wav\"},"
      "{\"id\":301,\"name\":\"drop-b\",\"model_url\":\"https://test.invalid/drop-b.wav\"}]}",
      nullptr);
  appendCachedModel(block, 301, "cab-ir-test.wav");
  proc.restoreFromTree(monoSnapshot(block));
  ASSERT_TRUE(waitForChainLoaded(proc));

  juce::MemoryBlock saved;
  proc.getStateInformation(saved);
  EXPECT_EQ(cachedModelIds(parseFlagAwareStateBlob(saved), "blk-local"), (std::vector<int>{300, 301}));

  // Switching to the sibling model works offline: its bytes were seeded from
  // the state (the URL is unfetchable, so a fetch would fail loudly).
  ASSERT_TRUE(proc.switchModel("blk-local", 301,
                               makeModelVar(301, "drop-b", "https://test.invalid/drop-b.wav")));
  EXPECT_TRUE(waitForBlock(proc, "blk-local", [](const juce::var& b) {
    return static_cast<int>(b["activeModelId"]) == 301 && static_cast<bool>(b["loaded"]) &&
           !static_cast<bool>(b["modelLoading"]) && !static_cast<bool>(b["loadFailed"]);
  }));
}

TEST(StateCacheTest, RestoreDoesNotSeedUnreferencedCacheEntries) {
  ChainTestProcessor proc;

  // A catalog block whose state carries a stale auditioned model (201) the
  // toneJson no longer names.
  auto block = makeIrBlockTree("blk-b", 2, 200);
  appendCachedModel(block, 201, "cab-ir-test.wav");
  proc.restoreFromTree(monoSnapshot(block));
  ASSERT_TRUE(waitForChainLoaded(proc));

  // The stale entry neither re-saves...
  juce::MemoryBlock saved;
  proc.getStateInformation(saved);
  EXPECT_EQ(cachedModelIds(parseFlagAwareStateBlob(saved), "blk-b"), (std::vector<int>{200}));

  // ...nor was it seeded into memory: switching to it with a dead URL must
  // fail (a seeded cache would satisfy the switch without any fetch).
  ASSERT_TRUE(proc.switchModel("blk-b", 201, makeModelVar(201, "stale", deadLocalUrl(".wav"))));
  EXPECT_TRUE(waitForBlock(proc, "blk-b", [](const juce::var& b) {
    return static_cast<bool>(b["loadFailed"]);
  }));
}

TEST(StateCacheTest, ActiveModelMissingFromToneJsonLoadsFromEmbeddedCache) {
  ChainTestProcessor proc;

  // Older builds could drift toneJson and activeModelId apart; the reporter's
  // log shows such blocks bailing "not in stored tone JSON" and stranding on
  // retry with their bytes sitting right in the state. They must load.
  auto block = makeNamBlockTree("blk-c", 3, 100);
  block.setProperty("activeModelId", 999, nullptr);
  appendCachedModel(block, 999, "a2-amp-test.nam");
  proc.restoreFromTree(monoSnapshot(block));
  ASSERT_TRUE(waitForChainLoaded(proc));

  // The active model's bytes survive the next save even though toneJson
  // can't name them (they're the only way this block ever reopens), along
  // with the toneJson-referenced model 100.
  juce::MemoryBlock saved;
  proc.getStateInformation(saved);
  EXPECT_EQ(cachedModelIds(parseFlagAwareStateBlob(saved), "blk-c"), (std::vector<int>{100, 999}));

  ChainTestProcessor reopened;
  reopened.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
  EXPECT_TRUE(waitForChainLoaded(reopened));
}

TEST(StateCacheTest, CachedBytesThatFailToLoadAreDroppedSoRetryRefetches) {
  // Older builds cached a 401 body as the model and saved it with the state
  // (issue #303). The file:// URL stands in for the download, no network.
  const juce::TemporaryFile source(".nam");
  ASSERT_TRUE(testFile("a2-amp-test.nam").copyFileTo(source.getFile()));

  auto block = makeNamBlockTree("blk-d", 4, 100);
  block.setProperty("toneJson",
                    "{\"id\":4,\"title\":\"Test Amp\",\"format\":\"nam\",\"models\":[{\"id\":100,"
                    "\"name\":\"amp\",\"model_url\":\"" +
                        juce::URL(source.getFile()).toString(false) + "\"}]}",
                    nullptr);
  const char errorBody[] = "{\"error\":\"Unauthorized\"}";
  block.getChildWithName("ModelCache").getChild(0).setProperty(
      "data", juce::var(juce::MemoryBlock(errorBody, sizeof(errorBody) - 1)), nullptr);

  ChainTestProcessor proc;
  proc.restoreFromTree(monoSnapshot(block));
  ASSERT_TRUE(waitForBlock(proc, "blk-d", [](const juce::var& b) {
    return static_cast<bool>(b["loadFailed"]);
  }));

  // The bad bytes don't re-save...
  juce::MemoryBlock saved;
  proc.getStateInformation(saved);
  EXPECT_TRUE(cachedModelIds(parseFlagAwareStateBlob(saved), "blk-d").empty());

  // ...and Retry fetches instead of loading them again.
  ASSERT_TRUE(proc.retryModelLoad("blk-d"));
  EXPECT_TRUE(waitForChainLoaded(proc));
}

// Regression (P1-1): a background load whose fetch failed must never stomp a
// newer model that loaded successfully in the meantime. markBlockLoadFailed
// now carries the job's model id and bails when the block has moved on;
// without the guard the stale failure drops the applied model out of
// processing (a silent bypass-to-dry) and parks the block on a bogus retry.
//
// The ordering is pinned with the swap-fade handshake: one callback makes
// audio "active" right before the doomed switch, so its failure path arms a
// bypass fade and parks in requestSwapFadeAndWait's bounded wait (the 250 ms
// backstop). Inside that window the test switches to a cached model — past
// the 150 ms audio window, so that load applies without a fade wait of its
// own — and lets it settle; the stale job's terminal path then runs for
// sure and must leave the newer model's row untouched.
TEST(StateCacheTest, StaleFailedFetchDoesNotStompNewerLoadedModel) {
  ChainTestProcessor proc;
  proc.prepareToPlay(48000, 512);

  // Local tone: all three models stay seeded from state (200 active, 202
  // cached for the winning switch); 201 has no bytes and a dead URL, so its
  // load fails deterministically, no network.
  auto block = makeIrBlockTree("blk-stale", 5, 200);
  block.setProperty(
      "toneJson",
      "{\"id\":5,\"title\":\"Stale Rig\",\"format\":\"ir\",\"local\":true,"
      "\"models\":[{\"id\":200,\"name\":\"m200\",\"model_url\":\"https://test.invalid/m200.wav\"},"
      "{\"id\":201,\"name\":\"m201\",\"model_url\":\"https://test.invalid/m201.wav\"},"
      "{\"id\":202,\"name\":\"m202\",\"model_url\":\"https://test.invalid/m202.wav\"}]}",
      nullptr);
  appendCachedModel(block, 202, "cab-ir-test.wav");
  proc.restoreFromTree(monoSnapshot(block));
  ASSERT_TRUE(waitForChainLoaded(proc));

  // One callback: isAudioActive() now holds for 150 ms, which is what parks
  // the doomed job's failure path in the fade wait (the test orders below).
  processStereo(proc, std::vector<float>(512, 0.0f));

  // Doomed job: uncached model with a dead file:// URL → fetch fails →
  // markBlockLoadFailed(201).
  ASSERT_TRUE(
      proc.switchModel("blk-stale", 201, makeModelVar(201, "dead", deadLocalUrl(".wav"))));

  // Past the 150 ms audio window but inside the 250 ms fade-wait backstop:
  // the cached switch applies without a fade wait of its own.
  juce::Thread::sleep(200);
  ASSERT_TRUE(proc.switchModel("blk-stale", 202,
                               makeModelVar(202, "m202", "https://test.invalid/m202.wav")));
  ASSERT_TRUE(waitForBlock(proc, "blk-stale", [](const juce::var& b) {
    return static_cast<int>(b["activeModelId"]) == 202 && static_cast<bool>(b["loaded"]) &&
           !static_cast<bool>(b["modelLoading"]) && !static_cast<bool>(b["loadFailed"]);
  }));

  // The stale job's terminal path has run for sure by now (its wait ended at
  // the deadline, well inside this sleep). It must not have touched the row.
  juce::Thread::sleep(500);
  const juce::var row = chainStateBlock(proc, "blk-stale");
  ASSERT_TRUE(row.isObject());
  EXPECT_EQ(static_cast<int>(row["activeModelId"]), 202);
  EXPECT_TRUE(static_cast<bool>(row["loaded"])) << "stale failure stomped the newer model";
  EXPECT_FALSE(static_cast<bool>(row["loadFailed"])) << "stale failure armed a bogus retry";
}

// Regression (P2-2): an audio-thread processing failure must surface as the
// retryable state, not a permanent spinner. The RT path drops the block
// (loaded=false) and flags rtProcessingFailed; the getChainState drain now
// turns that flag into loadFailed — which is what the UI's busy test
// (modelLoading || !loaded && !loadFailed, BlockCard.h) and retryModelLoad
// (requires loadFailed) both key off. Before the drain set the flag, the
// card spun forever and Retry never unlocked.
TEST(StateCacheTest, RtProcessingFailureDrainsToRetryableState) {
  ChainTestProcessor proc;
  auto block = makeIrBlockTree("blk-rt", 6, 300);
  proc.restoreFromTree(monoSnapshot(block));
  ASSERT_TRUE(waitForChainLoaded(proc));

  // Plant the RT failure flag the way processBlock's engine-throw catch
  // path does (no engine throws on demand in a unit test; see the seam).
  proc.flagBlockRtProcessingFailedForTesting("blk-rt");

  EXPECT_TRUE(waitForBlock(proc, "blk-rt", [](const juce::var& b) {
    return static_cast<bool>(b["loadFailed"]) && !static_cast<bool>(b["modelLoading"]) &&
           !static_cast<bool>(b["loaded"]);
  })) << "RT failure must drain into loadFailed (retryable), not busy-forever";

  // The state it unlocks: Retry re-queues the load and it settles
  // (cache-first, no network).
  ASSERT_TRUE(proc.retryModelLoad("blk-rt"));
  EXPECT_TRUE(waitForChainLoaded(proc));
}

}  // namespace


// Regression for the "delay mode not saved" report: serializeBlockSettings
// wrote the COMPRESSOR mode set (compMode and friends) but omitted the DELAY
// mode set -- delayMode, the unique sigs, the shared Mod, and Rate -- while
// the load side read them all back. A restart silently reset the delay to
// its mode-0 starting points while the compressor kept its mode: the exact
// asymmetry the user hit. Every field the load side can read now makes the
// round trip through the host state blob. PUNCH (compMbc) was on neither
// side before; it round-trips too.
TEST(StateCacheTest, DelayModeSetAndPunchSurviveSaveRestore) {
  juce::ValueTree delay("ChainBlock");
  delay.setProperty("id", "blk-dly", nullptr);
  delay.setProperty("type", "effect", nullptr);
  delay.setProperty("effectKind", "delay", nullptr);
  delay.setProperty("enabled", true, nullptr);
  delay.setProperty("delayMode", 4, nullptr);             // Magnetic (the default is 0)
  delay.setProperty("delayPing", 0.9, nullptr);
  delay.setProperty("delayMod", 0.25, nullptr);
  delay.setProperty("delayRateHz", 12.0, nullptr);
  delay.setProperty("delayMagRateHz", 12.0, nullptr);  // Magnetic wobble RATE
  delay.setProperty("delayMmRateHz", 8.0, nullptr);

  juce::ValueTree comp("ChainBlock");
  comp.setProperty("id", "blk-cmp", nullptr);
  comp.setProperty("type", "effect", nullptr);
  comp.setProperty("effectKind", "compressor", nullptr);
  comp.setProperty("enabled", true, nullptr);
  comp.setProperty("compMode", 2, nullptr);
  comp.setProperty("compMbc", true, nullptr);             // PUNCH on
  comp.setProperty("compClip", 0.4, nullptr);             // CLIP 40 % (the default is 1.0)
  comp.setProperty("compKnee", 8.5, nullptr);             // KNEE 8.5 dB (the default is 6)

  juce::ValueTree lane("ChainBlocks");
  lane.appendChild(delay, nullptr);
  lane.appendChild(comp, nullptr);
  juce::ValueTree snap("ChainSnapshot");
  snap.appendChild(lane, nullptr);

  ChainTestProcessor proc;
  proc.restoreFromTree(snap);
  ASSERT_TRUE(waitForChainLoaded(proc));

  juce::MemoryBlock saved;
  proc.getStateInformation(saved);
  const juce::ValueTree state = parseFlagAwareStateBlob(saved);
  ASSERT_TRUE(state.isValid());

  auto find = [&](const char* id) {
    const auto blocks =
        state.getChildWithName("ChainSnapshot").getChildWithName("ChainBlocks");
    for (int i = 0; i < blocks.getNumChildren(); ++i)
      if (blocks.getChild(i).getProperty("id").toString() == id)
        return juce::ValueTree(blocks.getChild(i));
    return juce::ValueTree{};
  };

  const juce::ValueTree d = find("blk-dly");
  ASSERT_TRUE(d.isValid()) << "the delay block itself is missing from the save";
  EXPECT_EQ(static_cast<int>(d.getProperty("delayMode", -1)), 4)
      << "delayMode must reach the host state blob -- this was the reported 'comp mode "
         "remembers, delay mode resets' bug";
  EXPECT_NEAR(d.getProperty("delayPing", -1.0).toString().getDoubleValue(), 0.9, 1e-9);
  EXPECT_NEAR(d.getProperty("delayMod", -1.0).toString().getDoubleValue(), 0.25, 1e-9);
  EXPECT_NEAR(d.getProperty("delayRateHz", -1.0).toString().getDoubleValue(), 12.0, 1e-9);
  EXPECT_NEAR(d.getProperty("delayMagRateHz", -1.0).toString().getDoubleValue(), 12.0, 1e-9);
  EXPECT_NEAR(d.getProperty("delayMmRateHz", -1.0).toString().getDoubleValue(), 8.0, 1e-9);

  const juce::ValueTree c = find("blk-cmp");
  ASSERT_TRUE(c.isValid());
  EXPECT_EQ(static_cast<int>(c.getProperty("compMode", -1)), 2);
  EXPECT_TRUE(static_cast<bool>(c.getProperty("compMbc", false)))
      << "PUNCH (compMbc) must survive the save/restore too";
  EXPECT_NEAR(c.getProperty("compClip", -1.0).toString().getDoubleValue(), 0.4, 1e-9)
      << "CLIP depth (compClip) must reach the host state blob";
  EXPECT_NEAR(c.getProperty("compKnee", -1.0).toString().getDoubleValue(), 8.5, 1e-9)
      << "KNEE width (compKnee) must reach the host state blob";
}

// The per-mode TYPE selectors (a sub-model within a mode; the type cycler
// remembers its choice PER MODE -- six independent fields, the sig-family
// precedent): every one of the six must make the host-state-blob round
// trip (the delay-mode regression class -- a missing save line is a silent
// default reset on restart), and untouched modes keep their 0 (type) value.
TEST(StateCacheTest, ReverbTypeSetSurvivesSaveRestore) {
  juce::ValueTree reverb("ChainBlock");
  reverb.setProperty("id", "blk-rvb", nullptr);
  reverb.setProperty("type", "effect", nullptr);
  reverb.setProperty("effectKind", "reverb", nullptr);
  reverb.setProperty("enabled", true, nullptr);
  reverb.setProperty("reverbMode", 0, nullptr);   // Plate
  reverb.setProperty("reverbType0", 1, nullptr);   // three per-mode picks
  reverb.setProperty("reverbType3", 2, nullptr);   // (beyond today's counts; the
  reverb.setProperty("reverbType5", 1, nullptr);   //  state law keeps them verbatim)

  juce::ValueTree lane("ChainBlocks");
  lane.appendChild(reverb, nullptr);
  juce::ValueTree snap("ChainSnapshot");
  snap.appendChild(lane, nullptr);

  ChainTestProcessor proc;
  proc.restoreFromTree(snap);
  ASSERT_TRUE(waitForChainLoaded(proc));

  juce::MemoryBlock saved;
  proc.getStateInformation(saved);
  const juce::ValueTree state = parseFlagAwareStateBlob(saved);
  ASSERT_TRUE(state.isValid());

  const auto blocks =
      state.getChildWithName("ChainSnapshot").getChildWithName("ChainBlocks");
  juce::ValueTree r;
  for (int i = 0; i < blocks.getNumChildren(); ++i)
    if (blocks.getChild(i).getProperty("id").toString() == "blk-rvb")
      r = juce::ValueTree(blocks.getChild(i));
  ASSERT_TRUE(r.isValid()) << "the reverb block itself is missing from the save";
  EXPECT_EQ(static_cast<int>(r.getProperty("reverbType0", -1)), 1)
      << "reverbType0 must reach the host state blob (per-mode type memory)";
  EXPECT_EQ(static_cast<int>(r.getProperty("reverbType3", -1)), 2)
      << "reverbType3 must reach the host state blob";
  EXPECT_EQ(static_cast<int>(r.getProperty("reverbType5", -1)), 1)
      << "reverbType5 must reach the host state blob";
  EXPECT_EQ(static_cast<int>(r.getProperty("reverbType1", -1)), 0)
      << "an untouched per-mode type must keep its 0 (type) default";

  ChainTestProcessor reopened;
  reopened.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
  EXPECT_TRUE(waitForChainLoaded(reopened));
}

// Audit W2-2: the IR load's catch path was audio-thread-unsafe -- the old
// catch called DBG() there (blocking string/log work on the audio thread)
// and left the block flagged loaded, so a throwing convolution state
// re-thrown every callback and the buffer kept whatever partial wet the
// throw left in it. The RT-safe law now mirrors the NAM branch's: flip the
// lock-free flag, restore the pre-block buffer (dry passthrough), drop the
// block from processing; the message thread drains the flag into the
// retryable state. The fault-injection seam (flagBlockIrThrowForTesting)
// routes a synthetic throw through the IR branch's catch -- the same seam
// shape the NAM drain test above uses.
TEST(StateCacheTest, IrThrowFaultInjectionPassesDryAndDrainsToRetryable) {
  ChainTestProcessor proc;
  // Host-shaped rig setup: prepareToPlay sizes the lane dry-scratch buffers
  // (prepareChainDomainBuffers); without it processBlock's pre-block dry copy
  // memcpys into a zero-sample scratch (the non-rendering drain tests above
  // never touch processBlock, so they get away without this).
  proc.setPlayConfigDetails(2, 2, kFs, 512);
  proc.prepareToPlay(kFs, 512);
  auto block = makeIrBlockTree("blk-ir-throw", 6, 300);
  proc.restoreFromTree(monoSnapshot(block));
  ASSERT_TRUE(waitForChainLoaded(proc));

  const auto sine = makeSine(240 * 512, 220.0, 0.4f);

  // Working reference: the loaded block measurably colours the signal (the
  // test is not vacuously dry).
  const auto wet = processStereo(proc, sine);
  const auto& wetL = wet.first;
  float wetPeak = 0.0f, wetDev = 0.0f;
  for (size_t i = 0; i < wetL.size(); ++i) {
    wetPeak = std::max(wetPeak, std::abs(wetL[i]));
    wetDev = std::max(wetDev, std::abs(wetL[i] - sine[i]));
  }
  ASSERT_GT(wetDev, 0.02f) << "sanity: the loaded IR block should colour the signal";

  // Arm the fault and run one pass: processBlock must NOT throw out -- the
  // audio branch flips the flag, restores dry passthrough and continues.
  proc.flagBlockIrThrowForTesting("blk-ir-throw", true);
  const auto dry = processStereo(proc, sine);
  const auto& dryL = dry.first;
  const auto& dryR = dry.second;
  float dryPeak = 0.0f, dryVsWetDev = 0.0f;
  bool allFinite = true;
  for (size_t i = 0; i < dryL.size(); ++i) {
    dryPeak = std::max(dryPeak, std::abs(dryL[i]));
    dryVsWetDev = std::max(dryVsWetDev, std::abs(dryL[i] - wetL[i]));
    allFinite = allFinite && std::isfinite(dryL[i]) && std::isfinite(dryR[i]);
  }
  EXPECT_TRUE(allFinite) << "audio stalled / went non-finite on the IR throw";
  EXPECT_GT(dryVsWetDev, 0.02f)
      << "the throw run still sounds like the wet block -- the dry passthrough "
         "was not restored (dryPeak=" << dryPeak << " wetPeak=" << wetPeak << ")";
  EXPECT_GT(dryPeak, 0.1f)
      << "dry passthrough should carry the input level (dryPeak=" << dryPeak << ")";

  // The flag drains through getChainState into the retryable state (the UI's
  // busy test keys off modelLoading || !loaded && !loadFailed).
  ASSERT_TRUE(waitForBlock(proc, "blk-ir-throw", [](const juce::var& b) {
    return static_cast<bool>(b["loadFailed"]) && !static_cast<bool>(b["loaded"]);
  })) << "the IR throw must drain into loadFailed (retryable), not busy-forever";

  // Clearing the seam + Retry reloads the block (cache-first, no network).
  proc.flagBlockIrThrowForTesting("blk-ir-throw", false);
  ASSERT_TRUE(proc.retryModelLoad("blk-ir-throw"));
  EXPECT_TRUE(waitForChainLoaded(proc));
  const juce::var row = chainStateBlock(proc, "blk-ir-throw");
  ASSERT_TRUE(row.isObject());
  EXPECT_TRUE(static_cast<bool>(row["loaded"]));
  EXPECT_FALSE(static_cast<bool>(row["loadFailed"]));
}
