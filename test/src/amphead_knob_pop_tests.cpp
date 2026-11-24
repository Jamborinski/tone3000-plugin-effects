// Regression guard for the NAM Amp tone-stack knob-sweep POP.
//
// A knob move used to swap the IIR coefficients under a running DF-II delay
// line, carrying the previous filter's state into the new coefficients. A slow
// pole (|p|~0.9999) pumped that carried state into an audible burst —
// measured ~10x (20 dB) on broadband and ~2x (6 dB) at 1 kHz on the worst
// circuits. The fix (startCircuitCrossfade, used by setBandGain) runs the old
// filter (live state) and the new filter (zeroed line) in parallel and blends
// old->new over ~20 ms, so the output stays continuous.
//
// This test drives the REAL AmpHeadToneStack, runs each circuit to steady
// state, jumps a band knob hard (5 -> 0 and 5 -> 10), and asserts the peak in
// the first 5 ms after the move stays near the pre-move steady-state level
// (<= 1.5x). A reverted hard-swap pops back to ~10x and fails.

#include <gtest/gtest.h>

#include <cmath>
#include <string>

#include "AmpHeadToneStack.h"

namespace {

constexpr int kSampleRate = 48000;
constexpr int kNumSamples = 16384;
constexpr double kMaxBurst = 1.5;  // pre-fix pop was ~10x broadband / ~2x 1 kHz

void fillInput(juce::AudioBuffer<float>& buf, bool oneK) {
  auto* data = buf.getWritePointer(0);
  for (int i = 0; i < kNumSamples; ++i) {
    double s;
    if (oneK)
      s = std::sin(2.0 * M_PI * 1000.0 * i / kSampleRate);
    else {
      s = 0.0;
      for (double f : {40.0, 250.0, 1000.0, 4000.0, 12000.0})
        s += 0.2 * std::sin(2.0 * M_PI * f * i / kSampleRate);
    }
    data[i] = static_cast<float>(s);
  }
}

double tailPeak(const juce::AudioBuffer<float>& out) {
  double peak = 0.0;
  for (int i = kNumSamples - 1024; i < kNumSamples; ++i)
    peak = std::max(peak, std::abs((double)out.getSample(0, i)));
  return peak;
}

// Peak in the first 5 ms after the jump, divided by the pre-jump steady-state
// peak. A pop shows up as a large ratio; a clean crossfade stays ~1.0.
double measurePop(AmpHeadToneStack& stack, int band, float endVal, bool oneK) {
  juce::AudioBuffer<float> in(1, kNumSamples);
  juce::AudioBuffer<float> out(1, kNumSamples);
  fillInput(in, oneK);

  for (int b = 0; b < 3; ++b)
    stack.setBandGain(b, 5.0f);
  for (int r = 0; r < 3; ++r) {
    out.copyFrom(0, 0, in, 0, 0, kNumSamples);
    stack.process(out);
  }
  const double base = tailPeak(out);

  stack.setBandGain(band, endVal);
  out.copyFrom(0, 0, in, 0, 0, kNumSamples);
  stack.process(out);
  double burst = 0.0;
  const int win = (int)(0.005 * kSampleRate);  // 5 ms
  for (int i = 0; i < win; ++i)
    burst = std::max(burst, std::abs((double)out.getSample(0, i)));
  return base > 1e-9 ? burst / base : 0.0;
}

}  // namespace

TEST(AmpHeadToneStackTest, KnobSweepNoPop) {
  const auto& stacks = AmpHeadToneStack::allToneStacks();
  double worst = 0.0;
  std::string worstWho;

  for (int idx = 1; idx < (int)stacks.size(); ++idx) {  // skip Generic (biquad)
    for (int band = 0; band < 3; ++band) {
      if ((AmpHeadToneStack::activeBands(idx) & (1 << band)) == 0)
        continue;  // unused band: pinned to noon, no coefficient change
      for (float end : {0.0f, 10.0f}) {
        for (bool oneK : {true, false}) {
          AmpHeadToneStack stack;
          stack.prepare(kSampleRate);
          stack.setStyle(idx);
          const double p = measurePop(stack, band, end, oneK);
          if (p > worst) {
            worst = p;
            worstWho = std::string(stacks[idx].id) + " band " + std::to_string(band) +
                       (oneK ? " 1kHz" : " broadband");
          }
          EXPECT_LT(p, kMaxBurst)
              << "circuit " << idx << " (" << stacks[idx].id << ") band " << band
              << " " << (oneK ? "1kHz" : "broadband") << " knob jump to " << end
              << " pops " << p << "x steady state (limit " << kMaxBurst
              << ") — the coefficient swap is not being crossfaded";
        }
      }
    }
  }
  std::printf("  [KnobSweepNoPop] worst burst %.2fx (%s)\n", worst,
              worstWho.c_str());
}
