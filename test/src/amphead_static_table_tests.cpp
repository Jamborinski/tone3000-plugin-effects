// Rollout-integrity guard for the STATIC voicing table (spec
// spc-1796771454993-89799, item 2/6).
//
// tools/gen_static_circuits.cpp hardcodes the 35 dropdown circuit ids in
// allToneStacks() order and mirrors the active-pot masks locally, so a drift
// between the generator and the real dropdown would silently voice the wrong
// circuit. These tests drive the REAL generated table (AmpHeadStaticCircuits.h)
// against the REAL dropdown (AmpHeadToneStack::allToneStacks / activeBands):
//   1. the table has exactly one row per dropdown circuit, ids in order;
//   2. every pot the circuit does NOT use (activeBands mask bit clear) carries
//      the identity band — the reduction never voices a dead knob;
//   3. every active pot actually got a band (the rollout is complete — this is
//      what catches a reduction regression that silently zeroed everything);
//   4. every band sits inside the runtime's legal RBJ envelope, so
//      amphead::makeRbj never clamps a table value at runtime.
//
// Regenerate the table with:
//   g++ -O2 -std=c++17 -I plugin/include tools/gen_static_circuits.cpp \
//       plugin/src/effects/amphead/AmpHeadAmpCircuits*.cpp -o /tmp/gen_static
//   /tmp/gen_static

#include <gtest/gtest.h>

#include <cmath>
#include <cstring>

#include "AmpHeadStaticCircuits.h"
#include "AmpHeadToneStack.h"

namespace {

// The runtime makeRbj clamps freq to [20, 0.49*fs] and q to [0.1, 10]; the
// reduction must stay inside that envelope at the default 48 kHz (and the
// envelope is fs-relative, so keep a margin for higher sample rates). The
// gain cap mirrors the reduction's ±30 dB per-side fit span (the anchored
// movements the exact pipeline realizes run to -28.4 dB, brwn treble-0).
constexpr float kMaxStaticGainDb = 30.0f;

TEST(AmpHeadStaticTableTest, RowsMatchDropdownCircuitsInOrder) {
  const auto& stacks = AmpHeadToneStack::allToneStacks();
  ASSERT_EQ(AmpHeadToneStack::kNumCircuits, 35);
  ASSERT_EQ(static_cast<int>(std::size(t3k::amphead::kStaticBands)),
            static_cast<int>(stacks.size()) - 1);  // minus Generic
  for (int i = 0; i < AmpHeadToneStack::kNumCircuits; ++i) {
    // Generic is index 0 and has no static voicing (the UI toggle is hidden
    // there); table row i voices dropdown style i+1.
    EXPECT_STREQ(t3k::amphead::kStaticBands[i].id, stacks[static_cast<size_t>(i) + 1].id)
        << "row " << i;
  }
}

TEST(AmpHeadStaticTableTest, InactivePotsCarryIdentityBands) {
  for (int style = 1; style <= AmpHeadToneStack::kNumCircuits; ++style) {
    const auto& row = t3k::amphead::kStaticBands[static_cast<size_t>(style) - 1];
    const int mask = AmpHeadToneStack::activeBands(style);
    for (int pot = 0; pot < 3; ++pot) {
      if (((mask >> pot) & 1) == 0) {
        EXPECT_FLOAT_EQ(row.downGainDb[pot], 0.0f) << row.id << " pot " << pot;
        EXPECT_FLOAT_EQ(row.upGainDb[pot], 0.0f) << row.id << " pot " << pot;
      }
    }
  }
}

TEST(AmpHeadStaticTableTest, EveryActivePotGotABand) {
  for (int style = 1; style <= AmpHeadToneStack::kNumCircuits; ++style) {
    const auto& row = t3k::amphead::kStaticBands[static_cast<size_t>(style) - 1];
    const int mask = AmpHeadToneStack::activeBands(style);
    for (int pot = 0; pot < 3; ++pot) {
      if ((mask >> pot) & 1)
        EXPECT_TRUE(std::abs(row.downGainDb[pot]) > 0.0f ||
                    std::abs(row.upGainDb[pot]) > 0.0f)
            << row.id << " pot " << pot << " reduced to the identity band";
    }
  }
}

TEST(AmpHeadStaticTableTest, BandsInsideRuntimeRbjEnvelope) {
  for (const auto& row : t3k::amphead::kStaticBands) {
    for (int pot = 0; pot < 3; ++pot) {
      // The type code is legal even on identity bands (the generator writes
      // the default row shape there); everything else only matters when the
      // band is actually realized (|gain| > 0).
      EXPECT_GE(row.type[pot], 0u) << row.id;
      EXPECT_LE(row.type[pot], 2u) << row.id;  // 0 LowShelf, 1 Bell, 2 HighShelf
      if (std::abs(row.downGainDb[pot]) < 1e-9f &&
          std::abs(row.upGainDb[pot]) < 1e-9f)
        continue;  // identity band: never realized
      EXPECT_GE(row.freqHz[pot], 20.0f) << row.id << " pot " << pot;
      EXPECT_LE(row.freqHz[pot], 20000.0f) << row.id << " pot " << pot;
      EXPECT_GE(row.q[pot], 0.1f) << row.id << " pot " << pot;
      EXPECT_LE(row.q[pot], 10.0f) << row.id << " pot " << pot;
      EXPECT_LE(std::abs(row.downGainDb[pot]), kMaxStaticGainDb) << row.id << " pot " << pot;
      EXPECT_LE(std::abs(row.upGainDb[pot]), kMaxStaticGainDb) << row.id << " pot " << pot;
    }
  }
}

}  // namespace