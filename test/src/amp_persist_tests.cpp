// Regression: the NAM Amp tone-stack TYPE (ampToneStackStyle) and EQ POSITION
// (ampToneStackPre) must survive a getStateInformation -> setStateInformation
// round trip — the standalone app's "exit and reload". They ride two paths:
//   1. the ValueTree snapshot (block.ampToneStack.toValueTree /
//      restoreFromValueTree), which the audio restore applies, and
//   2. the slim getChainState payload the UI parses (ChainState::parseItem).
// Both are asserted here so a regression in either is caught.
#include "Processor.h"
#include "chain_test_helpers.h"

#include <gtest/gtest.h>

namespace {

// One block's row in the chain-state payload, by id (mirrors
// state_cache_tests.cpp::chainStateBlock).
juce::var blockRow(TONE3000Processor& proc, const juce::String& blockId) {
  const juce::var state = proc.getChainState(-1);
  for (const auto* laneKey : {"chain", "chainRight"})
    if (const auto* lane = state[laneKey].getArray())
      for (const auto& item : *lane)
        if (item["blockId"].toString() == blockId)
          return item;
  return {};
}

double rowStyle(const juce::var& row) { return static_cast<double>(row["params"]["ampToneStackStyle"]); }
bool rowPre(const juce::var& row) { return static_cast<bool>(row["params"]["ampToneStackPre"]); }
bool rowStatic(const juce::var& row) { return static_cast<bool>(row["params"]["ampToneStackStatic"]); }

TEST(AmpPersistTest, ToneStackTypeAndEqPosSurviveStateRoundTrip) {
  TONE3000Processor proc;
  const std::string idStr = proc.addNamAmpBlock("left", 0);
  const juce::String id(idStr);

  // A real circuit (not Generic=0) and Pre, so a reset-to-default is detectable.
  ASSERT_TRUE(proc.setBlockParam(idStr, "ampToneStackStyle", 7.0));
  ASSERT_TRUE(proc.setBlockParam(idStr, "ampToneStackPre", 1.0));

  // Live chain state reports them.
  {
    const juce::var row = blockRow(proc, id);
    ASSERT_TRUE(row.isObject());
    EXPECT_DOUBLE_EQ(7.0, rowStyle(row)) << "live style";
    EXPECT_TRUE(rowPre(row)) << "live pre";
  }

  // Save + restore into a fresh processor (the standalone app's exit/reload).
  juce::MemoryBlock blob;
  proc.getStateInformation(blob);

  ChainTestProcessor proc2;
  proc2.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));

  const juce::var row2 = blockRow(proc2, id);
  ASSERT_TRUE(row2.isObject()) << "restored block row missing";
  EXPECT_DOUBLE_EQ(7.0, rowStyle(row2)) << "style lost across state round-trip";
  EXPECT_TRUE(rowPre(row2)) << "pre lost across state round-trip";
}

TEST(AmpPersistTest, StaticVoicingSurvivesStateRoundTrip) {
  TONE3000Processor proc;
  const std::string idStr = proc.addNamAmpBlock("left", 0);
  const juce::String id(idStr);

  // A real circuit and Static voicing, so a reset-to-default is detectable.
  ASSERT_TRUE(proc.setBlockParam(idStr, "ampToneStackStyle", 7.0));
  ASSERT_TRUE(proc.setBlockParam(idStr, "ampToneStackStatic", 1.0));

  // Live chain state reports it.
  {
    const juce::var row = blockRow(proc, id);
    ASSERT_TRUE(row.isObject());
    EXPECT_TRUE(rowStatic(row)) << "live static voicing";
  }

  // Save + restore into a fresh processor (the standalone app's exit/reload).
  juce::MemoryBlock blob;
  proc.getStateInformation(blob);

  ChainTestProcessor proc2;
  proc2.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));

  const juce::var row2 = blockRow(proc2, id);
  ASSERT_TRUE(row2.isObject()) << "restored block row missing";
  EXPECT_TRUE(rowStatic(row2)) << "static voicing lost across state round-trip";
}

}  // namespace
