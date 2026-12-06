// Exhaustive NAM Amp tone-stack analysis.
//
// Drives EVERY tone stack (Generic + all 35 circuits) and, for each ACTIVE
// band (bass/mid/treble), sweeps the knob across its full 0..10 range while
// the other two bands sit at noon. At each knob position a pure sine is fed at
// five probe frequencies (40 / 250 / 1000 / 4000 / 12000 Hz) and the steady-
// state output amplitude is measured. The delta (dB) from the noon baseline is
// the per-frequency gain movement for that band.
//
// This is the tool that answers "do the EQ controls actually do anything?":
//   - a DEAD band moves < 0.05 dB at every probe frequency (the iirOrder==0
//     dry-passthrough signature, or a circuit that ignores that pot),
//   - a WEAK band moves < 0.5 dB everywhere (audibly near-useless),
//   - a healthy band moves clearly at the frequencies its band is supposed to
//     cover.
//
// It prints a full per-band fingerprint (which frequencies move, by how much)
// and a dead/weak summary. The gtest assertion only hard-fails on a truly
// dead ACTIVE band; weak bands are reported, not failed (some measured pots are
// genuinely subtle).

#include <gtest/gtest.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "AmpHeadToneStack.h"

namespace {

constexpr int kSampleRate = 48000;
constexpr int kNumSamples = 8192;  // ~170 ms: covers 20 ms crossfade + settle
constexpr int kTailWindow = 2048;  // steady-state tail (past all transients)

// Probe frequencies: low / low-mid / mid / high-mid / high.
const double kFreqs[5] = {40.0, 250.0, 1000.0, 4000.0, 12000.0};

// Steady-state output peak amplitude for a pure sine of `freq` through the
// stack. A fresh buffer is filled each call; the trailing window sits past
// the crossfade and filter settling.
double measureAmp(AmpHeadToneStack& stack, double freq) {
  juce::AudioBuffer<float> buffer(1, kNumSamples);
  auto* data = buffer.getWritePointer(0);
  for (int i = 0; i < kNumSamples; ++i)
    data[i] = static_cast<float>(
        std::sin(2.0 * M_PI * freq * static_cast<double>(i) / kSampleRate));
  stack.process(buffer);
  double peak = 0.0;
  for (int i = kNumSamples - kTailWindow; i < kNumSamples; ++i)
    peak = std::max(peak, std::abs(static_cast<double>(data[i])));
  return peak;
}

struct BandResult {
  bool active = false;
  double maxMoveDb = 0.0;  // largest |dB move| across all freqs & positions
  int maxMoveFreqIdx = -1;
  // Per-frequency max |move| across the knob sweep.
  double freqMaxDb[5] = {0, 0, 0, 0, 0};
};

BandResult analyzeBand(AmpHeadToneStack& stack, int band) {
  BandResult r;
  // Noon baseline per frequency (this band at noon too).
  double baseline[5];
  for (int f = 0; f < 5; ++f)
    baseline[f] = measureAmp(stack, kFreqs[f]);

  // Sweep the band 0..10 in steps; other bands already at noon by the caller.
  for (float v : {0.0f, 2.5f, 5.0f, 7.5f, 10.0f}) {
    stack.setBandGain(band, v);
    for (int f = 0; f < 5; ++f) {
      const double amp = measureAmp(stack, kFreqs[f]);
      const double base = baseline[f];
      if (base < 1e-9)
        continue;
      const double db = 20.0 * std::log10(amp / base);
      if (std::abs(db) > r.freqMaxDb[f]) {
        r.freqMaxDb[f] = std::abs(db);
        if (std::abs(db) > r.maxMoveDb) {
          r.maxMoveDb = std::abs(db);
          r.maxMoveFreqIdx = f;
        }
      }
    }
  }
  // Restore noon so the next band is isolated.
  stack.setBandGain(band, 5.0f);
  return r;
}

}  // namespace

TEST(AmpHeadToneReport, FullSweepPerFrequency) {
  const auto& stacks = AmpHeadToneStack::allToneStacks();

  // House style (2026-12-05): the default run keeps the dead/weak-band guard
  // and the SUMMARY, but the heavy per-stack/per-band sweep tables only print
  // with T3K_TEST_DIAGNOSTICS=1 (or under --bench-style diagnostics runs).
  const bool diag = std::getenv("T3K_TEST_DIAGNOSTICS") != nullptr;

  if (diag) {
    std::printf("\n================================================================\n");
    std::printf(" NAM Amp tone-stack full-sweep analysis\n");
    std::printf(" freqs: 40 / 250 / 1000 / 4000 / 12000 Hz, knob 0..10, dB vs noon\n");
    std::printf("================================================================\n");
  }

  struct DeadKnob {
    std::string stack;
    int band;
    double maxDb;
  };
  std::vector<DeadKnob> dead;
  std::vector<DeadKnob> weak;

  for (int idx = 0; idx < (int)stacks.size(); ++idx) {
    AmpHeadToneStack stack;
    stack.prepare(kSampleRate);
    stack.setStyle(idx);
    for (int b = 0; b < AmpHeadToneStack::kNumBands; ++b)
      stack.setBandGain(b, 5.0f);  // noon

    const int mask = AmpHeadToneStack::activeBands(idx);
    if (diag) {
      int maskDigits = 0;
      for (int b = 0; b < 3; ++b)
        maskDigits = maskDigits * 10 + ((mask & (1 << b)) ? 1 : 0);
      std::printf("\n[%2d] %-8s \"%s\"  mask=%d\n", idx, stacks[idx].id,
                  stacks[idx].name, maskDigits);
    }

    const char* bandName[3] = {"bass", "mid", "treb"};
    for (int b = 0; b < 3; ++b) {
      if ((mask & (1 << b)) == 0) {
        if (diag) {
          std::printf("  %-4s  -- inactive (not in mask) --\n", bandName[b]);
        }
        continue;
      }
      const BandResult r = analyzeBand(stack, b);
      if (diag) {
        std::printf("  %-4s  ", bandName[b]);
        for (int f = 0; f < 5; ++f)
          std::printf("%6.1f", r.freqMaxDb[f]);
        std::printf("   max %.1f dB @ %d Hz\n", r.maxMoveDb,
                    (int)kFreqs[r.maxMoveFreqIdx]);
      }

      if (r.maxMoveDb < 0.05) {
        dead.push_back({std::string(stacks[idx].id), b, r.maxMoveDb});
      } else if (r.maxMoveDb < 0.5) {
        weak.push_back({std::string(stacks[idx].id), b, r.maxMoveDb});
      }
    }
  }

  std::printf("\n================================================================\n");
  std::printf(" SUMMARY\n");
  std::printf("================================================================\n");
  if (dead.empty())
    std::printf("  DEAD active bands:  none\n");
  for (const auto& d : dead)
    std::printf("  DEAD  %-8s band %d  (max move %.3f dB — no audible effect)\n",
                d.stack.c_str(), d.band, d.maxDb);
  if (weak.empty())
    std::printf("  WEAK  active bands: none\n");
  for (const auto& w : weak)
    std::printf("  WEAK  %-8s band %d  (max move %.2f dB — subtle)\n",
                w.stack.c_str(), w.band, w.maxDb);
  std::printf("================================================================\n\n");

  // Hard guard: no ACTIVE band may be fully dead.
  EXPECT_TRUE(dead.empty())
      << "dead active band(s) found — see report above";
}
