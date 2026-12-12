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
#include <limits>
#include <string>

#include "AmpHeadEnhancer.h"
#include "AmpHeadGraphicEq.h"
#include "AmpHeadPowerTone.h"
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

// --- Generic-style jump law for the biquad modules -------------------------
//
// Same burst-over-first-5ms ratio as KnobSweepNoPop, with one adjustment:
// the denominator is max(pre-jump steady peak, post-jump steady peak).
// The tone-stack circuits anchor |E(1 kHz)| = 1, so the pre-jump level is a
// valid reference there; the GEQ/PowerTone/Enhancer knobs move the overall
// level by up to ~10 dB by design, so a clean monotonic move from a quiet
// level to a loud one would otherwise false-fail against the quiet baseline.
// A genuine pop (coefficient swap under loaded state) spikes ABOVE both
// steady levels and fails either way.

constexpr int kPopWindow = (int)(0.005 * kSampleRate);  // 5 ms

double steadyPeak(const juce::AudioBuffer<float>& out) {
  double peak = 0.0;
  for (int i = kNumSamples - 1024; i < kNumSamples; ++i)
    peak = std::max(peak, std::abs((double)out.getSample(0, i)));
  return peak;
}

// Generic hard-jump measurement: `setParam` moves one knob to its end value,
// `render` processes one input buffer. Returns burst(5 ms post-jump) /
// max(pre, post steady peak).
template <typename SetParam, typename Render>
double genericJumpPop(SetParam&& setParam, Render&& render,
                      const juce::AudioBuffer<float>& in) {
  juce::AudioBuffer<float> out(1, kNumSamples);
  // Settle at the start position, then measure the pre-jump steady level.
  out.copyFrom(0, 0, in, 0, 0, kNumSamples);
  render(out);
  out.copyFrom(0, 0, in, 0, 0, kNumSamples);
  render(out);
  const double pre = steadyPeak(out);

  setParam();
  out.copyFrom(0, 0, in, 0, 0, kNumSamples);
  render(out);
  double burst = 0.0;
  for (int i = 0; i < kPopWindow; ++i)
    burst = std::max(burst, std::abs((double)out.getSample(0, i)));

  // Post-jump steady level (settle again at the end position).
  out.copyFrom(0, 0, in, 0, 0, kNumSamples);
  render(out);
  out.copyFrom(0, 0, in, 0, 0, kNumSamples);
  render(out);
  const double post = steadyPeak(out);

  const double ref = std::max(pre, post);
  return ref > 1e-9 ? burst / ref : 0.0;
}

// GEQ band jumps: every band, both extremes (flat 0 dB -> +/-10 dB).
TEST(AmpHeadGraphicEqTest, BandJumpNoPop) {
  double worst = 0.0;
  int worstBand = -1;
  float worstGain = 0.0f;
  for (int band = 0; band < AmpHeadGraphicEq::kNumBands; ++band) {
    for (float end : {-10.0f, 10.0f}) {
      AmpHeadGraphicEq eq;
      eq.prepare(kSampleRate);
      juce::AudioBuffer<float> in(1, kNumSamples);
      fillInput(in, false);
      const double p = genericJumpPop(
          [&eq, band, end] { eq.setBandGain(band, end); },
          [&eq](juce::AudioBuffer<float>& b) { eq.process(b); }, in);
      if (p > worst) {
        worst = p;
        worstBand = band;
        worstGain = end;
      }
      EXPECT_LT(p, kMaxBurst)
          << "GEQ band " << band << " jump to " << end
          << " dB pops " << p << "x steady state (limit " << kMaxBurst
          << ") — the band coefficient swap is not being smoothed";
    }
  }
  std::printf("  [BandJumpNoPop] worst burst %.2fx (band %d @ %+.0f dB)\n",
              worst, worstBand, (double)worstGain);
}

// PowerTone presence/density jumps: hard moves across the whole travel
// (including the noon flat point and the 45 Hz HPF engage/disengage at the
// density noon gate — the largest coefficient discontinuity in the module).
TEST(AmpHeadPowerToneTest, KnobJumpNoPop) {
  double worst = 0.0;
  std::string worstWho;
  struct Case {
    const char* name;
    float start;
    float end;
    bool density;
  };
  const Case cases[] = {
      {"presence 5->0", 5.0f, 0.0f, false}, {"presence 5->10", 5.0f, 10.0f, false},
      {"presence 0->10", 0.0f, 10.0f, false},
      {"density 5->0", 5.0f, 0.0f, true},   {"density 5->10", 5.0f, 10.0f, true},
      {"density 0->10", 0.0f, 10.0f, true},
  };
  for (const auto& c : cases) {
    for (bool oneK : {true, false}) {
      AmpHeadPowerTone tone;
      tone.prepare(kSampleRate);
      tone.setCircuit("dmbj");
      juce::AudioBuffer<float> in(1, kNumSamples);
      fillInput(in, oneK);
      auto set = [&](float v) {
        if (c.density)
          tone.setDensity(v);
        else
          tone.setPresence(v);
      };
      set(c.start);
      const double p = genericJumpPop(
          [&set, c] { set(c.end); },
          [&tone](juce::AudioBuffer<float>& b) { tone.process(b); }, in);
      if (p > worst) {
        worst = p;
        worstWho = std::string(c.name) + (oneK ? " 1kHz" : " broadband");
      }
      EXPECT_LT(p, kMaxBurst)
          << "PowerTone " << c.name << (oneK ? " 1kHz" : " broadband")
          << " pops " << p << "x steady state (limit " << kMaxBurst
          << ") — the coefficient swap is not being smoothed";
    }
  }
  std::printf("  [PowerToneKnobJumpNoPop] worst burst %.2fx (%s)\n", worst,
              worstWho.c_str());
}

// Enhancer parameter jumps: each of body/thickness/brilliance hard 0 -> 1
// (dry/wet pinned at 1 so the enhanced path is live).
TEST(AmpHeadEnhancerTest, ParamJumpNoPop) {
  double worst = 0.0;
  std::string worstWho;
  for (int param = 0; param < 3; ++param) {
    for (bool oneK : {true, false}) {
      AmpHeadEnhancer enh;
      enh.prepare(kSampleRate);
      enh.setDryWet(1.0f);
      juce::AudioBuffer<float> in(1, kNumSamples);
      fillInput(in, oneK);
      auto setP = [&](float v) {
        if (param == 0)
          enh.setBody(v);
        else if (param == 1)
          enh.setThickness(v);
        else
          enh.setBrilliance(v);
      };
      setP(0.0f);
      const double p = genericJumpPop(
          [setP] { setP(1.0f); },
          [&enh](juce::AudioBuffer<float>& b) { enh.process(b); }, in);
      const char* names[3] = {"body", "thickness", "brilliance"};
      if (p > worst) {
        worst = p;
        worstWho = std::string(names[param]) + (oneK ? " 1kHz" : " broadband");
      }
      EXPECT_LT(p, kMaxBurst)
          << "Enhancer " << names[param] << (oneK ? " 1kHz" : " broadband")
          << " pops " << p << "x steady state (limit " << kMaxBurst << ")";
    }
  }
  std::printf("  [EnhancerParamJumpNoPop] worst burst %.2fx (%s)\n", worst,
              worstWho.c_str());
}

// Tone-stack GENERIC path jumps: the biquad path previously escaped the pop
// guard (KnobSweepNoPop skips Generic). Hard 5 -> 0 and 5 -> 10 on every
// band, same measurement law.
TEST(AmpHeadToneStackTest, GenericBandJumpNoPop) {
  double worst = 0.0;
  int worstBand = -1;
  for (int band = 0; band < AmpHeadToneStack::kNumBands; ++band) {
    for (float end : {0.0f, 10.0f}) {
      AmpHeadToneStack stack;
      stack.prepare(kSampleRate);
      stack.setStyle(AmpHeadToneStack::kGenericIndex);
      juce::AudioBuffer<float> in(1, kNumSamples);
      fillInput(in, false);
      const double p = genericJumpPop(
          [&stack, band, end] { stack.setBandGain(band, end); },
          [&stack](juce::AudioBuffer<float>& b) { stack.process(b); }, in);
      if (p > worst) {
        worst = p;
        worstBand = band;
      }
      EXPECT_LT(p, kMaxBurst)
          << "Generic band " << band << " jump to " << end
          << " pops " << p << "x steady state (limit " << kMaxBurst << ")";
    }
  }
  std::printf("  [GenericBandJumpNoPop] worst burst %.2fx (band %d)\n", worst,
              worstBand);
}

// Rapid consecutive sweep: a knob wiggled at ~19 Hz (every 512 samples ~
// 10.7 ms, well inside the 20 ms crossfade / 5 ms lerp settle) must not
// accumulate pops. The whole-render peak is compared against the LOUDEST
// steady level either extreme produces (a wiggle that only interpolates
// between them cannot legitimately exceed it by more than the burst limit).
TEST(AmpHeadToneStackTest, RapidConsecutiveSweepNoPop) {
  // Pick the first real circuit whose BASS band is active — sweeping an
  // inactive band would move no coefficients and the test would be vacuous.
  int styleIdx = -1;
  const auto& stacks = AmpHeadToneStack::allToneStacks();
  for (int idx = 1; idx < (int)stacks.size(); ++idx) {
    if ((AmpHeadToneStack::activeBands(idx) & 1) != 0) {
      styleIdx = idx;
      break;
    }
  }
  ASSERT_GT(styleIdx, 0);
  AmpHeadToneStack stack;
  stack.prepare(kSampleRate);
  stack.setStyle(styleIdx);
  constexpr int kRapidSamples = kNumSamples;
  constexpr int kStep = 512;
  juce::AudioBuffer<float> in(1, kRapidSamples);
  fillInput(in, false);
  // Loudness envelope of the whole wiggle render.
  juce::AudioBuffer<float> out(1, kRapidSamples);
  for (int s = 0; s * kStep < kRapidSamples; ++s) {
    stack.setBandGain(0, (s % 2 == 0) ? 0.0f : 10.0f);
    const int a = s * kStep;
    const int b = juce::jmin(a + kStep, kRapidSamples);
    // Render the slice through the live stack (state carries across slices).
    juce::AudioBuffer<float> slice(1, b - a);
    slice.copyFrom(0, 0, in, 0, a, b - a);
    stack.process(slice);
    out.copyFrom(0, a, slice, 0, 0, b - a);
  }
  double renderPeak = 0.0;
  for (int i = 0; i < kRapidSamples; ++i)
    renderPeak = std::max(renderPeak, std::abs((double)out.getSample(0, i)));

  // Reference: the louder of the two steady extremes (fully settled).
  auto steadyExtreme = [&](float v) {
    stack.setBandGain(0, v);
    for (int r = 0; r < 3; ++r) {
      out.copyFrom(0, 0, in, 0, 0, kRapidSamples);
      stack.process(out);
    }
    return steadyPeak(out);
  };
  const double ref = std::max(steadyExtreme(0.0f), steadyExtreme(10.0f));
  const double ratio = ref > 1e-9 ? renderPeak / ref : 0.0;
  EXPECT_LT(ratio, kMaxBurst)
      << "rapid 0<->10 sweep at " << (kSampleRate / kStep)
      << " Hz pops " << ratio << "x the loudest steady level (limit "
      << kMaxBurst << ")";
  std::printf("  [RapidConsecutiveSweepNoPop] render peak %.2fx loudest steady\n",
              ratio);
}

// Non-48k rate case: the lerp factors are derived from sampleRate in
// prepare(), so a 44.1 kHz chain must smooth identically. One hard jump per
// module at the native rate.
TEST(AmpHeadPopRateTest, Non48kJumpNoPop) {
  constexpr int kRate = 44100;
  // GEQ band jump.
  {
    AmpHeadGraphicEq eq;
    eq.prepare(kRate);
    juce::AudioBuffer<float> in(1, kNumSamples);
    fillInput(in, false);
    const double p = genericJumpPop(
        [&eq] { eq.setBandGain(2, 10.0f); },
        [&eq](juce::AudioBuffer<float>& b) { eq.process(b); }, in);
    EXPECT_LT(p, kMaxBurst) << "GEQ @ 44.1 kHz pops " << p << "x";
  }
  // PowerTone density jump across the noon HPF gate.
  {
    AmpHeadPowerTone tone;
    tone.prepare(kRate);
    tone.setCircuit("dmbj");
    juce::AudioBuffer<float> in(1, kNumSamples);
    fillInput(in, false);
    tone.setDensity(0.0f);
    const double p = genericJumpPop(
        [&tone] { tone.setDensity(10.0f); },
        [&tone](juce::AudioBuffer<float>& b) { tone.process(b); }, in);
    EXPECT_LT(p, kMaxBurst) << "PowerTone @ 44.1 kHz pops " << p << "x";
  }
  // Generic tone-stack band jump.
  {
    AmpHeadToneStack stack;
    stack.prepare(kRate);
    stack.setStyle(AmpHeadToneStack::kGenericIndex);
    juce::AudioBuffer<float> in(1, kNumSamples);
    fillInput(in, false);
    const double p = genericJumpPop(
        [&stack] { stack.setBandGain(1, 10.0f); },
        [&stack](juce::AudioBuffer<float>& b) { stack.process(b); }, in);
    EXPECT_LT(p, kMaxBurst) << "Generic @ 44.1 kHz pops " << p << "x";
  }
}

// Enhancer tail rate-invariance: the single-tap delay is sized off the sample
// rate (~0.02 s rounded up to a power of two), so the echo of an impulse lands
// at the same TIME whatever the oversample setting. Before the rate-sizing the
// tap was a fixed 1024 samples: 21.3 ms at 48 kHz but 5.3 ms at 192 kHz — the
// ripple spacing moved with the OS setting. This probe renders an impulse per
// rate and asserts the echo delay in SECONDS matches the ~0.02 s target within
// one power-of-two rounding step (the echo must fall in [0.02 s, 0.04 s) —
// rounding up can at most double... in practice it lands within 1.07x here;
// the loose band keeps the test honest about the power-of-two quantization).
TEST(AmpHeadEnhancerTest, TailDelayIsRateInvariant) {
  for (double rate : {44100.0, 48000.0, 96000.0, 192000.0}) {
    AmpHeadEnhancer enh;
    enh.prepare(rate);
    enh.setDryWet(1.0f);  // all knobs 0: y == dry, the tap echoes the impulse
    constexpr int n = 8192;
    juce::AudioBuffer<float> in(1, n);
    in.clear();
    in.setSample(0, 0, 1.0f);
    enh.process(in);

    // Echo = the largest sample after the first 64 (skip the direct spike).
    int echoIdx = 64;
    float echoAmp = 0.0f;
    for (int i = 64; i < n; ++i) {
      const float a = std::abs(in.getSample(0, i));
      if (a > echoAmp) {
        echoAmp = a;
        echoIdx = i;
      }
    }
    const double seconds = echoIdx / rate;
    std::printf("  [TailDelayIsRateInvariant] rate %.0f: echo at %d "
                "samples = %.4f s (amp %.3f)\n",
                rate, echoIdx, seconds, echoAmp);
    EXPECT_GT(echoAmp, 0.05f) << "no tail echo at " << rate
                              << " Hz — the delay tap is dead";
    EXPECT_GE(seconds, 0.02) << "tail echo at " << rate << " Hz arrives early ("
                             << seconds << " s) — tap not rate-sized";
    EXPECT_LT(seconds, 0.045) << "tail echo at " << rate << " Hz arrives late ("
                              << seconds << " s) — tap not rate-sized";
  }
}

// --- STATIC voicing pop guards (spec spc-1796771454993-89799) ---------------
//
// The Fitted<->Static mode switch runs both engines in parallel under a
// 20 ms smoothstep crossfade (the entering side starts from zeroed state),
// and knob moves inside Static ride the same per-sample coefficient lerp
// the generic path uses. Same measurement law as the guards above: burst
// over the first 5 ms vs max(pre, post steady peak), cap 1.5x.

TEST(AmpHeadToneStackTest, StaticModeSwitchNoPop) {
  const auto& stacks = AmpHeadToneStack::allToneStacks();
  double worst = 0.0;
  std::string worstWho;
  struct KnobSet {
    const char* name;
    float b, m, t;
  };
  const KnobSet sets[] = {
      {"noon", 5.0f, 5.0f, 5.0f},
      {"bass min", 0.0f, 5.0f, 5.0f},
      {"treb max", 5.0f, 5.0f, 10.0f},
  };
  for (int idx = 1; idx < (int)stacks.size(); ++idx) {  // skip Generic
    for (const auto& ks : sets) {
      for (bool toStatic : {true, false}) {
        AmpHeadToneStack stack;
        stack.prepare(kSampleRate);
        stack.setStyle(idx);
        if (!toStatic)
          stack.setStaticVoicing(true);  // start in Static, switch back
        stack.setBandGain(0, ks.b);
        stack.setBandGain(1, ks.m);
        stack.setBandGain(2, ks.t);
        juce::AudioBuffer<float> in(1, kNumSamples);
        fillInput(in, false);
        const double p = genericJumpPop(
            [&stack, toStatic] { stack.setStaticVoicing(toStatic); },
            [&stack](juce::AudioBuffer<float>& b) { stack.process(b); }, in);
        if (p > worst) {
          worst = p;
          worstWho = std::string(stacks[idx].id) + " " + ks.name +
                     (toStatic ? " ->Static" : " ->Fitted");
        }
        EXPECT_LT(p, kMaxBurst)
            << "circuit " << idx << " (" << stacks[idx].id << ") " << ks.name
            << (toStatic ? " Fitted->Static" : " Static->Fitted") << " pops "
            << p << "x steady state (limit " << kMaxBurst
            << ") — the mode crossfade is not holding the swap";
      }
    }
  }
  std::printf("  [StaticModeSwitchNoPop] worst burst %.2fx (%s)\n", worst,
              worstWho.c_str());
}

TEST(AmpHeadToneStackTest, StaticKnobJumpNoPop) {
  // KnobSweepNoPop's law with the block in Static voicing: the jump moves
  // the reduced-band targets and the per-sample lerp (5 ms) carries them.
  // Besides noon -> each extreme (one side of the asymmetric law), this also
  // guards the NOON-CROSSING jump 0 -> 10: the asymmetric pot law has
  // different slopes below/above noon and the two side gains can even flip
  // sign (e.g. tilt treble), so the coefficient trajectory crosses the whole
  // band range — the lerp must still hold it pop-free.
  const auto& stacks = AmpHeadToneStack::allToneStacks();
  double worst = 0.0;
  std::string worstWho;
  struct Jump {
    float from, to;
    const char* name;
  };
  for (int idx = 1; idx < (int)stacks.size(); ++idx) {
    for (int band = 0; band < 3; ++band) {
      if ((AmpHeadToneStack::activeBands(idx) & (1 << band)) == 0)
        continue;  // inactive pot: no band movement to guard
      const Jump jumps[] = {
          {5.0f, 0.0f, "noon->0"},
          {5.0f, 10.0f, "noon->10"},
          {0.0f, 10.0f, "0->10 crossing noon"},
      };
      for (const auto& j : jumps) {
        for (bool oneK : {true, false}) {
          AmpHeadToneStack stack;
          stack.prepare(kSampleRate);
          stack.setStyle(idx);
          stack.setStaticVoicing(true);
          if (j.from != 5.0f)
            stack.setBandGain(band, j.from);  // genericJumpPop settles here
          juce::AudioBuffer<float> in(1, kNumSamples);
          fillInput(in, oneK);
          const double p = genericJumpPop(
              [&stack, band, to = j.to] { stack.setBandGain(band, to); },
              [&stack](juce::AudioBuffer<float>& b) { stack.process(b); }, in);
          if (p > worst) {
            worst = p;
            worstWho = std::string(stacks[idx].id) + " band " +
                       std::to_string(band) + " " + j.name +
                       (oneK ? " 1kHz" : " broadband");
          }
          EXPECT_LT(p, kMaxBurst)
              << "circuit " << idx << " (" << stacks[idx].id << ") band "
              << band << " " << j.name << " " << (oneK ? "1kHz" : "broadband")
              << " pops " << p << "x steady state (limit " << kMaxBurst
              << ") — the static coefficient lerp is not holding the move";
        }
      }
    }
  }
  std::printf("  [StaticKnobJumpNoPop] worst burst %.2fx (%s)\n", worst,
              worstWho.c_str());
}

// --- Audit W2-5: the exact-snap law on the generic path + the cut filters --
//
// A raw per-sample coefficient lerp stalls a few ulps short of the target
// (the increment lerp*(tgt-live) rounds to zero once it drops under half an
// ulp), and filters whose response depends on near-exact coefficient
// cancellation are hypersensitive to those ulps -- measured precedent: a
// 45 Hz LowCut probed at 30 Hz read -41 dB instead of -7.8 dB with the live
// coefficients stalled ~1e-5 off target (the AmpHeadBiquad.h contract). The
// static path always routed through amphead::lerpCoefs; the generic
// tone-stack bands and the GEQ cut filters now do too. The settled law these
// tests pin: after the 5 ms lerp window, the live coefficients are
// BIT-IDENTICAL to the targets (pre-fix the raw lerp stalls ~1 ulp short and
// the comparison fails).

TEST(AmpHeadToneStackTest, GenericCoefLerpSnapsBitIdentical) {
  AmpHeadToneStack stack;
  stack.prepare(kSampleRate);
  stack.setStyle(AmpHeadToneStack::kGenericIndex);
  stack.setBandGain(0, 5.0f);
  stack.setBandGain(1, 5.0f);
  stack.setBandGain(2, 5.0f);
  juce::AudioBuffer<float> buf(1, kNumSamples);
  fillInput(buf, false);
  stack.process(buf);  // settle at the start position

  stack.setBandGain(1, 10.0f);  // hard jump: the lerp carries the coefs
  stack.process(buf);           // 16384 samples = 341 ms >> the 5 ms window

  const auto coefs = stack.copyGenericCoefsForTesting();
  const size_t n = static_cast<size_t>(AmpHeadToneStack::kNumBands) * 5;
  ASSERT_EQ(coefs.size(), 2 * n);
  for (size_t i = 0; i < n; ++i)
    EXPECT_EQ(coefs[i], coefs[n + i])
        << "generic coefficient " << i
        << " stalled short of the target (the exact snap is missing)";
}

TEST(AmpHeadGraphicEqTest, CutCoefLerpSnapsBitIdentical) {
  AmpHeadGraphicEq eq;
  eq.prepare(kSampleRate);
  eq.setLowCutoffHz(45.0f);    // engage both cuts: targets = the RBJ cuts
  eq.setHighCutoffHz(16000.0f);
  juce::AudioBuffer<float> buf(1, kNumSamples);
  fillInput(buf, false);
  eq.process(buf);  // settle + carry the engage lerp
  eq.process(buf);  // a second window: the snap fired long before

  const auto coefs = eq.copyCutCoefsForTesting();  // lowCut highCut lowCutTgt highCutTgt
  ASSERT_EQ(coefs.size(), 20u);
  for (int i = 0; i < 5; ++i) {
    EXPECT_EQ(coefs[static_cast<size_t>(i)], coefs[10 + static_cast<size_t>(i)])
        << "lowCut coefficient " << i << " stalled short of the target";
    EXPECT_EQ(coefs[5 + static_cast<size_t>(i)], coefs[15 + static_cast<size_t>(i)])
        << "highCut coefficient " << i << " stalled short of the target";
  }
}

// --- Audit W2-5: the hostile/corrupt-preset restore clamps ------------------
//
// The restore paths used to write the saved fields RAW while every live
// setter clamps -- a corrupt preset could land a +142 dB shelf, an
// out-of-range style or a NaN gain the knobs can never produce (the audit
// measured it). Every restored value is now finite-gated + clamped to the
// engine's legal range, with the missing-key default as the fallback.

TEST(AmpHeadToneStackTest, CorruptPresetRestoreClamps) {
  const double nan = std::numeric_limits<double>::quiet_NaN();
  juce::ValueTree tree("AmpHeadToneStack");
  tree.setProperty("style", 999.0, nullptr);
  tree.setProperty("gain0", 142.0, nullptr);  // the audit's +142 dB shelf
  tree.setProperty("gain1", -50.0, nullptr);
  tree.setProperty("gain2", nan, nullptr);
  AmpHeadToneStack stack;
  stack.prepare(kSampleRate);
  stack.restoreFromValueTree(tree);
  EXPECT_EQ(stack.getStyle(), AmpHeadToneStack::kNumStyles - 1);
  EXPECT_EQ(stack.getBandGain(0), 10.0f);  // clamped to the legal max
  EXPECT_EQ(stack.getBandGain(1), 0.0f);   // clamped to the legal min
  EXPECT_EQ(stack.getBandGain(2), 5.0f);   // NaN -> the missing-key default
  // The restored stack renders finite audio.
  juce::AudioBuffer<float> buf(1, kNumSamples);
  fillInput(buf, false);
  stack.process(buf);
  for (int i = 0; i < kNumSamples; ++i)
    ASSERT_TRUE(std::isfinite(buf.getSample(0, i)))
        << "non-finite render at sample " << i;
}

TEST(AmpHeadGraphicEqTest, CorruptPresetRestoreClamps) {
  const double nan = std::numeric_limits<double>::quiet_NaN();
  juce::ValueTree tree("AmpHeadGraphicEq");
  tree.setProperty("gain0", 142.0, nullptr);
  tree.setProperty("gain1", -50.0, nullptr);
  tree.setProperty("gain2", nan, nullptr);
  tree.setProperty("lowCutHz", -25.0, nullptr);
  tree.setProperty("highCutHz", nan, nullptr);
  AmpHeadGraphicEq eq;
  eq.prepare(kSampleRate);
  eq.restoreFromValueTree(tree);
  EXPECT_EQ(eq.getBandGain(0), AmpHeadGraphicEq::kMaxGainDb);
  EXPECT_EQ(eq.getBandGain(1), -AmpHeadGraphicEq::kMaxGainDb);
  EXPECT_EQ(eq.getBandGain(2), 0.0f);           // NaN -> the missing-key default
  EXPECT_EQ(eq.getLowCutoffHz(), 0.0f);         // negative -> the 0 Hz floor (off)
  EXPECT_EQ(eq.getHighCutoffHz(), 0.0f);        // NaN -> the missing-key default
  juce::AudioBuffer<float> buf(1, kNumSamples);
  fillInput(buf, false);
  eq.process(buf);
  for (int i = 0; i < kNumSamples; ++i)
    ASSERT_TRUE(std::isfinite(buf.getSample(0, i)))
        << "non-finite render at sample " << i;
}

TEST(AmpHeadRestoreClampTest, PowerToneAndEnhancerCorruptRestoreClamp) {
  const double nan = std::numeric_limits<double>::quiet_NaN();
  juce::ValueTree pt("AmpHeadPowerTone");
  pt.setProperty("presence", 99.0, nullptr);
  pt.setProperty("density", nan, nullptr);
  AmpHeadPowerTone tone;
  tone.prepare(kSampleRate);
  tone.restoreFromValueTree(pt);
  EXPECT_EQ(tone.getPresence(), 10.0f);  // clamped to the legal max
  EXPECT_EQ(tone.getDensity(), 5.0f);    // NaN -> noon (FLAT under the law)

  juce::ValueTree en("AmpHeadEnhancer");
  en.setProperty("dryWet", 42.0, nullptr);
  en.setProperty("thickness", -7.0, nullptr);
  en.setProperty("body", nan, nullptr);
  en.setProperty("brilliance", 0.5, nullptr);
  AmpHeadEnhancer enh;
  enh.prepare(kSampleRate);
  enh.restoreFromValueTree(en);
  EXPECT_EQ(enh.getDryWet(), 1.0f);      // clamped to the legal max
  EXPECT_EQ(enh.getThickness(), 0.0f);   // clamped to the legal min
  EXPECT_EQ(enh.getBody(), 0.0f);        // NaN -> the missing-key default
  EXPECT_EQ(enh.getBrilliance(), 0.5f);  // a legal value survives verbatim
}
