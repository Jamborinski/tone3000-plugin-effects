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
      stack.setBandGain(b, 10.0f);
      const double up = steadyStateRms(stack, sampleRate, numSamples);
      stack.setBandGain(b, 0.0f);
      const double down = steadyStateRms(stack, sampleRate, numSamples);
      const double relChange =
          std::max(std::abs(up - ref), std::abs(down - ref)) / ref;
      EXPECT_GT(relChange, 0.02)
          << "circuit " << idx << " (" << stacks[idx].id << ") band " << b
          << " knob has no audible effect (max relative RMS change "
          << relChange << "). Likely iirOrder==0 (dead filter, dry passthrough).";
    }
  }
}
