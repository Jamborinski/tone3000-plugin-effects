// Q-F1: the per-model baked-in latency / polarity measurement
// (plugin/docs/model-latency.md follow-up #1) — the load-time sweep probe,
// the doc's application gate, and the dry-path delay + polarity flip that
// consume the gated result.
//
// The processor-level tests drive the real load path with an injected probe
// override (setNamLatencyProbeOverrideForTesting) so the dry delay can be
// pinned to a known value without depending on a capture's quirks; the
// compensation-off seam reproduces the pre-Q-F1 audio path for the
// bit-identity comparisons. The engine-level tests run the real probe
// against the catalog's documented ground truth.

#include "NamEngine.h"
#include "chain_test_helpers.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

#include "NAM/get_dsp.h"
#include "json.hpp"

namespace {

// Builds a model instance the way the model loader does (dsp_tests.cpp's
// helper is file-local): one parse, nam::get_dsp per instance.
std::unique_ptr<NamEngine> makeTestEngine(const char* fileName, int oversampleFactor = 1,
                                          int instanceCount = 1) {
  juce::MemoryBlock bytes;
  EXPECT_TRUE(testFile(fileName).loadFileAsData(bytes));
  const auto* begin = static_cast<const char*>(bytes.getData());
  const nlohmann::json config = nlohmann::json::parse(begin, begin + bytes.getSize());

  std::vector<std::unique_ptr<nam::DSP>> instances;
  for (int i = 0; i < instanceCount; ++i) {
    auto dsp = nam::get_dsp(config);
    EXPECT_NE(dsp, nullptr);
    instances.push_back(std::move(dsp));
  }
  return std::make_unique<NamEngine>(std::move(instances), oversampleFactor, 1);
}

// A probe result shaped like the doc's catalog measurements. `ambiguous`
// follows the header's own definition (lobeRatio < lobeTolerance 1.1).
NamEngine::LatencyProbe makeProbe(int latencySamples, bool inverted = false,
                                  double peakRatio = 50.0, double lobeRatio = 2.0) {
  NamEngine::LatencyProbe probe;
  probe.measured = true;
  probe.latencySamples = latencySamples;
  probe.inverted = inverted;
  probe.peakRatio = peakRatio;
  probe.lobeRatio = lobeRatio;
  probe.ambiguous = lobeRatio < 1.1;
  return probe;
}

// A mono rig with one NAM block in the head lane (cache-first load, no
// network). `mix` overrides the tree's default 1.0.
juce::ValueTree makeMonoNamRig(float mix = 1.0f, const char* modelFile = "a2-amp-test.nam") {
  juce::ValueTree state("ChainSnapshot");
  state.setProperty("stereoEnabled", false, nullptr);
  auto block = makeNamBlockTree("blk-amp", 1, 100, modelFile);
  block.setProperty("mix", mix, nullptr);
  juce::ValueTree lane("ChainBlocks");
  lane.appendChild(block, nullptr);
  state.appendChild(lane, nullptr);
  return state;
}

float maxAbsDiff(const std::vector<float>& a, const std::vector<float>& b) {
  float worst = 0.0f;
  for (size_t i = 0; i < std::min(a.size(), b.size()); ++i)
    worst = std::max(worst, std::abs(a[i] - b[i]));
  return worst;
}

}  // namespace

// ---------------------------------------------------------------------------
// The gate itself (unit level, the doc's numbers).
// ---------------------------------------------------------------------------

TEST(NamBakedLatency, GateAcceptsSharpUnambiguousPeaksOnly) {
  // The doc's reference PASS (a2-am-test-2.nam: peakRatio 122/57,
  // lobeRatio 1.42/1.43 at every level).
  EXPECT_TRUE(NamEngine::latencyProbePassesGate(makeProbe(17, false, 122.0, 1.42)));
  // The doc's ambiguous case (a2-amp-test.nam: latency 5, but lobeRatio
  // 1.06-1.08 — the near lobe could be the true peak).
  EXPECT_FALSE(NamEngine::latencyProbePassesGate(makeProbe(5, false, 98.0, 1.06)));
  // The doc's flat-signal rejection: peakRatio < 2 (a2-amp-test measured
  // 98/35 with a 1.8%-of-catalog reject rate at this threshold).
  EXPECT_FALSE(NamEngine::latencyProbePassesGate(makeProbe(12, false, 1.8, 3.0)));
  // The boundary semantics: >= on both ratios.
  EXPECT_TRUE(NamEngine::latencyProbePassesGate(makeProbe(4, false, 2.0, 1.1)));
  EXPECT_FALSE(NamEngine::latencyProbePassesGate(makeProbe(4, false, 1.99, 3.0)));
  // An unmeasured probe never applies.
  NamEngine::LatencyProbe unmeasured;
  EXPECT_FALSE(NamEngine::latencyProbePassesGate(unmeasured));
}

// ---------------------------------------------------------------------------
// The real probe against the catalog's documented ground truth
// (plugin/docs/model-latency.md, measured with the same recipe).
// ---------------------------------------------------------------------------

TEST(NamBakedLatency, ProbeFindsCatalogGroundTruth) {
  {
    // a2-am-test-2.nam: 17 samples at every level on both analyzers,
    // gate PASS (peakRatio 122/57, lobeRatio 1.42/1.43).
    auto engine = makeTestEngine("a2-am-test-2.nam");
    engine->prepare(512);
    ASSERT_TRUE(engine->runOutputSanityCheck());
    const auto probe = engine->runLatencyProbe(kFs);
    EXPECT_TRUE(probe.measured);
    EXPECT_EQ(probe.latencySamples, 17);
    EXPECT_FALSE(probe.ambiguous);
    EXPECT_GE(probe.peakRatio, 2.0);
    EXPECT_TRUE(NamEngine::latencyProbePassesGate(probe));
  }
  {
    // a2-amp-test.nam: latency 5 but lobeRatio 1.06-1.08 — ambiguous, so
    // the gate must reject it (this is the model the CPU-pin tests load;
    // a rejected measurement leaves them untouched).
    auto engine = makeTestEngine("a2-amp-test.nam");
    engine->prepare(512);
    ASSERT_TRUE(engine->runOutputSanityCheck());
    const auto probe = engine->runLatencyProbe(kFs);
    EXPECT_TRUE(probe.measured);
    EXPECT_TRUE(probe.ambiguous);
    EXPECT_FALSE(NamEngine::latencyProbePassesGate(probe));
  }
  {
    // a2-amp-cab-test.nam: 17-18 samples, lobeRatio 1.19/1.89 — measured
    // and unambiguous.
    auto engine = makeTestEngine("a2-amp-cab-test.nam");
    engine->prepare(512);
    ASSERT_TRUE(engine->runOutputSanityCheck());
    const auto probe = engine->runLatencyProbe(kFs);
    EXPECT_TRUE(probe.measured);
    EXPECT_GE(probe.latencySamples, 16);
    EXPECT_LE(probe.latencySamples, 19);
    EXPECT_FALSE(probe.ambiguous);
  }
}

// The probe's reset discipline: an engine that went through prepare +
// sanity check + probe must render bit-identically to one that went
// through prepare + sanity check only. (Without it, every load would
// splice a state discontinuity into the first audio callback.)
TEST(NamBakedLatency, ProbeLeavesEngineStateUntouched) {
  auto probed = makeTestEngine("a2-amp-test.nam");
  probed->prepare(512);
  ASSERT_TRUE(probed->runOutputSanityCheck());
  const auto probe = probed->runLatencyProbe(kFs);
  EXPECT_TRUE(probe.measured);

  auto untouched = makeTestEngine("a2-amp-test.nam");
  untouched->prepare(512);
  ASSERT_TRUE(untouched->runOutputSanityCheck());

  const auto in = makeSine(512, 220.0, 0.25f);
  juce::AudioBuffer<float> bufferA(1, 512), bufferB(1, 512);
  bufferA.copyFrom(0, 0, in.data(), 512);
  bufferB.copyFrom(0, 0, in.data(), 512);
  probed->process(bufferA);
  untouched->process(bufferB);
  for (int i = 0; i < 512; ++i)
    ASSERT_EQ(bufferA.getReadPointer(0)[i], bufferB.getReadPointer(0)[i])
        << "probe changed engine state at sample " << i;
}

// ---------------------------------------------------------------------------
// Processor-level: the gated measurement reaches the block and delays the
// dry share; a gated-out measurement applies nothing.
// ---------------------------------------------------------------------------

// Task test 1: an injected measurement (latencySamples == 7) delays the
// block's dry path by exactly 7 chain-domain frames. At mix 0 (pure dry)
// the whole downstream cascade — DC blocker, tone stack, master gain — is
// linear and time-invariant, so a 7-frame dry delay shows up as an exact
// 7-sample shift of the output; no gain constant in the chain has to be
// known. The compensation-off processor is the pre-Q-F1 audio path.
TEST(NamBakedLatency, InjectedMeasurementDelaysDryPath) {
  const auto probe = makeProbe(7);
  ChainTestProcessor delayed, undelayed;
  delayed.setNamLatencyProbeOverrideForTesting(probe);
  undelayed.setNamLatencyCompensationForTesting(false);
  undelayed.setNamLatencyProbeOverrideForTesting(probe);
  delayed.prepareToPlay(kFs, 512);
  undelayed.prepareToPlay(kFs, 512);

  const auto rig = makeMonoNamRig(0.0f);
  delayed.restoreFromTree(rig);
  undelayed.restoreFromTree(rig);
  ASSERT_TRUE(waitForChainLoaded(delayed));
  ASSERT_TRUE(waitForChainLoaded(undelayed));

  const auto info = delayed.getNamBlockLatencyInfoForTesting("blk-amp");
  EXPECT_EQ(info.latencySamples, 7);
  EXPECT_FALSE(info.polarityInverted);
  EXPECT_EQ(undelayed.getNamBlockLatencyInfoForTesting("blk-amp").latencySamples, 0);

  // Pass 1 settles every fade and the 0 -> 7 dry-delay glide; pass 2
  // carries the impulse.
  std::vector<float> silence(4096, 0.0f);
  processStereoLR(delayed, silence, silence);
  processStereoLR(undelayed, silence, silence);

  std::vector<float> impulse(2048, 0.0f);
  constexpr int kImpulse = 1024;
  impulse[static_cast<size_t>(kImpulse)] = 1.0f;
  const auto outDelayed = processStereoLR(delayed, impulse, impulse).first;
  const auto outUndelayed = processStereoLR(undelayed, impulse, impulse).first;

  // The delayed output is the undelayed one shifted by exactly 7 samples
  // (bit-exact: settled gains are hoisted constants, the LTI cascade and
  // both processors share identical pre-history).
  for (size_t i = 7; i < impulse.size(); ++i)
    ASSERT_EQ(outDelayed[i], outUndelayed[i - 7]) << "dry shift broken at sample " << i;

  // ... and the delay is real: the impulse comes out 7 frames later, not
  // in place.
  float delayedPeak = 0.0f, inPlacePeak = 0.0f;
  for (size_t i = kImpulse; i < impulse.size(); ++i) {
    delayedPeak = std::max(delayedPeak, std::abs(outDelayed[i]));
    inPlacePeak = std::max(inPlacePeak, std::abs(outUndelayed[i]));
  }
  EXPECT_GT(inPlacePeak, 0.0f);
  EXPECT_GT(delayedPeak, 0.0f);
  EXPECT_EQ(outDelayed[static_cast<size_t>(kImpulse)], 0.0f)
      << "the dry impulse must not still be in place";
}

// Task test 2: a gated-out measurement (flat signal — peakRatio < 2)
// applies nothing. The block keeps the raw diagnostics for the log/tests,
// the audio path stays at latencySamples == 0, and the render is
// bit-identical to a processor whose probe was ambiguous (also gated out).
TEST(NamBakedLatency, GatedOutMeasurementAppliesNothing) {
  ChainTestProcessor flatGate, ambiguousGate;
  flatGate.setNamLatencyProbeOverrideForTesting(makeProbe(12, false, 1.5, 3.0));
  ambiguousGate.setNamLatencyProbeOverrideForTesting(makeProbe(9, false, 50.0, 1.05));
  flatGate.prepareToPlay(kFs, 512);
  ambiguousGate.prepareToPlay(kFs, 512);

  const auto rig = makeMonoNamRig(0.5f);
  flatGate.restoreFromTree(rig);
  ambiguousGate.restoreFromTree(rig);
  ASSERT_TRUE(waitForChainLoaded(flatGate));
  ASSERT_TRUE(waitForChainLoaded(ambiguousGate));

  const auto flat = flatGate.getNamBlockLatencyInfoForTesting("blk-amp");
  EXPECT_EQ(flat.latencySamples, 0);
  EXPECT_FALSE(flat.polarityInverted);
  EXPECT_DOUBLE_EQ(flat.peakRatio, 1.5);   // raw diagnostics ride along
  EXPECT_DOUBLE_EQ(flat.lobeRatio, 3.0);
  EXPECT_FALSE(flat.ambiguous);
  const auto amb = ambiguousGate.getNamBlockLatencyInfoForTesting("blk-amp");
  EXPECT_EQ(amb.latencySamples, 0);
  EXPECT_TRUE(amb.ambiguous);

  // Both gated-out processors render the pre-Q-F1 path: bit-identical to
  // each other over noise (same model, same everything, no delay armed).
  const auto in = makeNoise(4096, 11, 0.5f);
  const auto outFlat = processStereo(flatGate, in).first;
  const auto outAmb = processStereo(ambiguousGate, in).first;
  EXPECT_EQ(maxAbsDiff(outFlat, outAmb), 0.0f);
}

// Task test 3: bit-identity at latencySamples == 0 — the compensation-on
// processor with a naturally gated-out model (a2-amp-test.nam is ambiguous
// per the catalog measurement) must render bit-identically to the same
// processor with the compensation seam off (the pre-Q-F1 audio path).
TEST(NamBakedLatency, ZeroLatencyRenderIsBitIdenticalToUncompensated) {
  ChainTestProcessor compensated, seamOff;
  compensated.setNamLatencyProbeOverrideForTesting(makeProbe(9, false, 50.0, 1.05));
  seamOff.setNamLatencyCompensationForTesting(false);
  seamOff.setNamLatencyProbeOverrideForTesting(makeProbe(9, false, 50.0, 1.05));
  compensated.prepareToPlay(kFs, 512);
  seamOff.prepareToPlay(kFs, 512);

  const auto rig = makeMonoNamRig(0.5f);
  compensated.restoreFromTree(rig);
  seamOff.restoreFromTree(rig);
  ASSERT_TRUE(waitForChainLoaded(compensated));
  ASSERT_TRUE(waitForChainLoaded(seamOff));

  EXPECT_EQ(compensated.getNamBlockLatencyInfoForTesting("blk-amp").latencySamples, 0);
  EXPECT_EQ(seamOff.getNamBlockLatencyInfoForTesting("blk-amp").latencySamples, 0);

  const auto in = makeNoise(4096, 23, 0.5f);
  const auto outA = processStereo(compensated, in).first;
  const auto outB = processStereo(seamOff, in).first;
  EXPECT_EQ(maxAbsDiff(outA, outB), 0.0f);
}

// The polarity flip: with the gate passing and inverted set (latency 0, so
// only the flip is in play) at mix 1.0 (pure wet), the compensated output
// is the exact negative of the uncompensated one, sample for sample.
TEST(NamBakedLatency, PolarityFlipNegatesWetExactly) {
  ChainTestProcessor flipped, unflipped;
  flipped.setNamLatencyProbeOverrideForTesting(makeProbe(0, /*inverted=*/true));
  unflipped.setNamLatencyCompensationForTesting(false);
  unflipped.setNamLatencyProbeOverrideForTesting(makeProbe(0, /*inverted=*/true));
  flipped.prepareToPlay(kFs, 512);
  unflipped.prepareToPlay(kFs, 512);

  const auto rig = makeMonoNamRig(1.0f);
  flipped.restoreFromTree(rig);
  unflipped.restoreFromTree(rig);
  ASSERT_TRUE(waitForChainLoaded(flipped));
  ASSERT_TRUE(waitForChainLoaded(unflipped));

  const auto info = flipped.getNamBlockLatencyInfoForTesting("blk-amp");
  EXPECT_TRUE(info.polarityInverted);
  EXPECT_EQ(info.latencySamples, 0);
  EXPECT_FALSE(unflipped.getNamBlockLatencyInfoForTesting("blk-amp").polarityInverted);

  const auto in = makeNoise(4096, 31, 0.5f);
  // Settle for the repo's own DC-blocker tail allowance (~10 cycles, 2 s;
  // see getTailLengthSeconds): the load-time fade-in ramps leave a small
  // transient that relaxes through the chain's IIR stages at the blocker's
  // ~32 ms time constant. Once it is gone the block output is an exact
  // sign flip (at mix 1.0 the dry share weighs exactly zero) and every
  // downstream stage is linear, so the negation must be bit-exact.
  for (int pass = 0; pass < 12; ++pass) {
    processStereo(flipped, in);
    processStereo(unflipped, in);
  }
  const auto outFlipped = processStereo(flipped, in).first;
  const auto outUnflipped = processStereo(unflipped, in).first;

  // Exact negation everywhere (the flip is an exact * -1.0 ahead of every
  // downstream stage, which runs identically on both).
  float worst = 0.0f;
  for (size_t i = 0; i < in.size(); ++i)
    worst = std::max(worst, std::abs(outFlipped[i] + outUnflipped[i]));
  EXPECT_EQ(worst, 0.0f);
}

// The measurement is derived at load time, never persisted: a second
// processor restored from the same rig re-derives it (the restore path
// rebuilds the engine from the model cache, so the probe runs again).
TEST(NamBakedLatency, RestoreReDerivesMeasurement) {
  const auto probe = makeProbe(7);
  const auto rig = makeMonoNamRig(0.5f);

  ChainTestProcessor first;
  first.setNamLatencyProbeOverrideForTesting(probe);
  first.prepareToPlay(kFs, 512);
  first.restoreFromTree(rig);
  ASSERT_TRUE(waitForChainLoaded(first));
  EXPECT_EQ(first.getNamBlockLatencyInfoForTesting("blk-amp").latencySamples, 7);

  ChainTestProcessor second;  // fresh rig, same state shape
  second.setNamLatencyProbeOverrideForTesting(probe);
  second.prepareToPlay(kFs, 512);
  second.restoreFromTree(rig);
  ASSERT_TRUE(waitForChainLoaded(second));
  EXPECT_EQ(second.getNamBlockLatencyInfoForTesting("blk-amp").latencySamples, 7);
}

// updateLatency reports the block term: at x1 / 48 kHz the chain-domain
// frames are host samples one-for-one. The baseline (no NAM loaded) is 0 —
// 48k host, boundary bypassed, pitch off.
TEST(NamBakedLatency, ReportedLatencyIncludesBlockTerm) {
  ChainTestProcessor proc;
  proc.setNamLatencyProbeOverrideForTesting(makeProbe(7));
  proc.prepareToPlay(kFs, 512);
  EXPECT_EQ(proc.getLatencySamples(), 0);

  proc.restoreFromTree(makeMonoNamRig(1.0f));
  ASSERT_TRUE(waitForChainLoaded(proc));

  // The tests run no message pump, so the apply path's triggerAsyncUpdate
  // doesn't fire on its own; prepareToPlay runs updateLatency
  // synchronously and reads the settled block state.
  proc.prepareToPlay(kFs, 512);
  EXPECT_EQ(proc.getLatencySamples(), 7);
}