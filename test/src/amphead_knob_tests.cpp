// Regression guard for the NAM Amp tone-stack "dead knob" bug.
//
// Five amp-head circuits (5e3b, 5e3n, eser, dmbj, dmbr — plus 5d8/hwtt/brwn
// only at some pot positions) used to run with iirOrder == 0: the stability
// gate that picks the real-time IIR order false-rejected their (provably
// stable) raw filters, so process() took the dry-passthrough path and moving
// a knob produced zero change in the output. The gate now keys off the
// definitive longImpulseStable() test (a 20000-sample impulse that must decay
// by the end of the window), which accepts every stable filter and rejects the
// truly-unstable relative-to-noon ratios.
//
// This test drives the REAL AmpHeadToneStack (compiled from the plugin tree,
// not a copy) and asserts that every ACTIVE band's knob actually changes the
// output. A dead filter (iirOrder == 0) is a dry passthrough whose output is
// bit-identical for every knob position, so the per-band relative-RMS check
// is the direct guard. Unused bands (2-pot / 1-pot circuits) are pinned to
// noon by the UI and legitimately do nothing, so they are skipped via
// activeBands().

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

#include "AmpHeadToneStack.h"

namespace {

// Feed a steady-state broadband signal (sum of five sines spanning the tonal
// range) and return the output RMS over a trailing window. The trailing window
// sits past all transients (the ~20 ms style crossfade and the IIR settling),
// and RMS is insensitive to the filter's group delay, so this is a stable
// measure of how much the filter is doing.
double steadyStateRms(AmpHeadToneStack& stack, int sampleRate, int numSamples) {
  static const double freqs[5] = {40.0, 250.0, 1000.0, 4000.0, 12000.0};
  juce::AudioBuffer<float> buffer(1, numSamples);
  auto* data = buffer.getWritePointer(0);
  for (int i = 0; i < numSamples; ++i) {
    const double t = static_cast<double>(i) / sampleRate;
    double s = 0.0;
    for (int k = 0; k < 5; ++k)
      s += 0.1 * std::sin(2.0 * M_PI * freqs[k] * t);
    data[i] = static_cast<float>(s);
  }
  stack.process(buffer);
  const int window = 2048;
  double sum = 0.0;
  for (int i = numSamples - window; i < numSamples; ++i)
    sum += static_cast<double>(data[i]) * data[i];
  return std::sqrt(sum / window);
}

}  // namespace

// Level-anchor regression guard: the circuit path pins |E(1 kHz)| = 1 for
// every knob position (unityAnchorScale), so a 1 kHz tone through the stack
// must keep a constant amplitude as the knobs move. Before the anchor, the
// pot's absolute level swing leaked through the relative-to-noon ratio
// (eser bass: the 1 kHz level sat at 0.29x/0.40x at the pot extremes; vox
// bass-up: -5.9 dB @ 1 kHz; ftmb bass-down: +1.1 dB of "everything else"
// with the lows cut), which read as the whole signal getting louder/quieter
// and the other bands moving with the bass knob. The 5% tolerance is far
// above float32/stepping noise (~1e-4) and far below the old leak.
TEST(AmpHeadToneStackTest, OneKLevelConstantAcrossKnobs) {
  const int sampleRate = 48000;
  const int numSamples = 8192;
  const auto& stacks = AmpHeadToneStack::allToneStacks();

  auto oneKLevel = [&](AmpHeadToneStack& stack) {
    juce::AudioBuffer<float> buffer(1, numSamples);
    auto* data = buffer.getWritePointer(0);
    for (int i = 0; i < numSamples; ++i)
      data[i] = static_cast<float>(
          std::sin(2.0 * M_PI * 1000.0 * static_cast<double>(i) / sampleRate));
    stack.process(buffer);
    double peak = 0.0;
    for (int i = numSamples - 2048; i < numSamples; ++i)
      peak = std::max(peak, std::abs(static_cast<double>(data[i])));
    return peak;
  };

  for (int idx = 1; idx < (int)stacks.size(); ++idx) {  // skip Generic (idx 0)
    AmpHeadToneStack stack;
    stack.prepare(sampleRate);
    stack.setStyle(idx);
    for (int b = 0; b < AmpHeadToneStack::kNumBands; ++b)
      stack.setBandGain(b, 5.0f);  // noon
    const double ref = oneKLevel(stack);
    ASSERT_GT(ref, 1e-4)
        << "circuit " << idx << " (" << stacks[idx].id
        << ") is silent at noon — the filter produced no output";

    const int mask = AmpHeadToneStack::activeBands(idx);
    for (int b = 0; b < AmpHeadToneStack::kNumBands; ++b) {
      if ((mask & (1 << b)) == 0)
        continue;  // unused band: pinned to noon, legitimately no effect
      for (float v : {0.0f, 10.0f}) {
        stack.setBandGain(b, v);
        const double level = oneKLevel(stack);
        const double rel = std::abs(level - ref) / ref;
        EXPECT_LT(rel, 0.05)
            << "circuit " << idx << " (" << stacks[idx].id << ") band " << b
            << " at " << v << " moves the 1 kHz level by " << (rel * 100.0)
            << "% — the unity-gain anchor is not holding";
      }
    }
  }
}

TEST(AmpHeadToneStackTest, ActiveBandKnobsAffectOutput) {
  const int sampleRate = 48000;
  const int numSamples = 8192;  // ~170 ms: covers the 20 ms crossfade + settle
  const auto& stacks = AmpHeadToneStack::allToneStacks();

  for (int idx = 1; idx < (int)stacks.size(); ++idx) {  // skip Generic (idx 0)
    AmpHeadToneStack stack;
    stack.prepare(sampleRate);
    stack.setStyle(idx);
    for (int b = 0; b < AmpHeadToneStack::kNumBands; ++b)
      stack.setBandGain(b, 5.0f);  // noon
    const double ref = steadyStateRms(stack, sampleRate, numSamples);
    ASSERT_GT(ref, 1e-4)
        << "circuit " << idx << " (" << stacks[idx].id
        << ") is silent at noon — the filter produced no output";

    const int mask = AmpHeadToneStack::activeBands(idx);
    for (int b = 0; b < AmpHeadToneStack::kNumBands; ++b) {
      if ((mask & (1 << b)) == 0)
        continue;  // unused band: pinned to noon, legitimately no effect
      // Reset every band to noon before measuring this one, so each band's
      // effect is read in isolation (other bands at noon) — representative of
      // real use. Leaving earlier bands at their 0-extreme from the previous
      // iteration under-reads a band whose response interacts with them (e.g.
      // bnch mid: 8.6% with bass at noon vs 1.6% with bass left at 0).
      for (int b2 = 0; b2 < AmpHeadToneStack::kNumBands; ++b2)
        stack.setBandGain(b2, 5.0f);
      stack.setBandGain(b, 10.0f);
      const double up = steadyStateRms(stack, sampleRate, numSamples);
      stack.setBandGain(b, 0.0f);
      const double down = steadyStateRms(stack, sampleRate, numSamples);
      const double relChange =
          std::max(std::abs(up - ref), std::abs(down - ref)) / ref;
      // A dead filter (iirOrder == 0) is a dry passthrough: bit-identical for
      // every knob position, i.e. EXACTLY 0% change. The measured models have
      // genuinely-weak treble pots that move only low frequencies (dmbj ~0.19%,
      // hwtt ~0.37%, 5e3b/5e3n ~0.7% total RMS) — real but subtle. 0.1% cleanly
      // separates dead (0%) from weak-but-real (>=0.19%) with margin.
      EXPECT_GT(relChange, 0.001)
          << "circuit " << idx << " (" << stacks[idx].id << ") band " << b
          << " knob has no audible effect (max relative RMS change "
          << relChange << "). Likely iirOrder==0 (dead filter, dry passthrough).";
    }
  }
}
