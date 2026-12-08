// Regression guards for the NAM Amp power-tone (Presence/Density) block.
//
// 1. Bipolar law around noon (spec spc-1796756051529-13710): both knobs at 5
//    are FLAT — the shelf/bell sections must be identity biquads (exact
//    passthrough). Below 5 cuts, above 5 boosts. Pre-re-centering the law was
//    unipolar (0 = off, 10 = full move), so knob 5 was a half-strength boost
//    on both controls; the noon-flat guard below fails against that old law
//    (10 kHz sits ~3 dB high with both knobs at 5).
//
// 2. Phantom 45 Hz high-pass gating: the fixed 45 Hz Q0.707 LowCut engages on
//    DENSITY ALONE and ONLY above noon (the boost side). Presence never drags
//    a high-pass into the low path, and density CUTS get no roll-off (the
//    shelf cut already trims the lows — an HPF on top double-counts).
//
// 3. Shelf polarity: makeRbj's HighShelf must match the RBJ cookbook /
//    BlockEq / JUCE makeHighShelf (flat below the corner, boosted above). A
//    sign slip in b1/a1 would invert the shelf into a low-shelf-with-offset
//    (boosting the lows while "adding presence"), so pin the direction.
//
// Render-compare style: steady sine probes through the real module, trailing
// RMS window past all settling; dB ratios against the fully-inactive path
// (both knobs at noon — under the bipolar law that IS the flat reference).

#include <gtest/gtest.h>

#include <cmath>

#include "AmpHeadPowerTone.h"

namespace {

constexpr int kSampleRate = 48000;
constexpr int kNumSamples = 16384;  // ~340 ms: settles the 45 Hz HPF / 85 Hz bell

// Trailing analysis window: the LARGEST whole number of probe cycles that
// fits in 4096 samples. An integer-cycle window makes the mean-square of a
// pure sine exactly 0.5 regardless of the filter's phase shift — without it,
// the sub-cycle remainder adds a phase-dependent ripple of up to ~±0.3 dB
// that swamps the tight dB tolerances below.
int cycleWindow(double freqHz) {
  const double period = kSampleRate / freqHz;
  const int whole = static_cast<int>(4096.0 / period);
  return juce::jmax(whole, 1) * static_cast<int>(period);
}

// Feed a steady sine at freqHz and return the output RMS over a trailing
// integer-cycle window. When the tone is fully inactive (isActive() == false,
// the contract process() is not called) the raw sine is measured instead —
// with force process, the module is rendered anyway (noon-flatness check: the
// identity biquads must pass the signal through untouched).
double toneRms(AmpHeadPowerTone& tone, double freqHz, bool force = false) {
  juce::AudioBuffer<float> buffer(1, kNumSamples);
  auto* data = buffer.getWritePointer(0);
  for (int i = 0; i < kNumSamples; ++i)
    data[i] = static_cast<float>(
        0.25 * std::sin(2.0 * M_PI * freqHz * static_cast<double>(i) / kSampleRate));
  if (force || tone.isActive())
    tone.process(buffer);
  const int win = cycleWindow(freqHz);
  double sum = 0.0;
  for (int i = kNumSamples - win; i < kNumSamples; ++i)
    sum += static_cast<double>(data[i]) * data[i];
  return std::sqrt(sum / win);
}

// Broadband RMS over a five-tone mix (40 / 250 / 1k / 4k / 12k Hz), same
// force-process contract as toneRms.
double broadbandRms(AmpHeadPowerTone& tone, bool force) {
  juce::AudioBuffer<float> buffer(1, kNumSamples);
  auto* data = buffer.getWritePointer(0);
  for (int i = 0; i < kNumSamples; ++i) {
    double s = 0.0;
    for (double f : {40.0, 250.0, 1000.0, 4000.0, 12000.0})
      s += 0.2 * std::sin(2.0 * M_PI * f * static_cast<double>(i) / kSampleRate);
    data[i] = static_cast<float>(s);
  }
  if (force || tone.isActive())
    tone.process(buffer);
  // 4800 samples = a whole number of cycles for ALL five probes (40 Hz:
  // x4, 250: x25, 1k: x100, 4k: x400, 12k: x1200), so the mixed mean-square
  // is phase-invariant per component.
  constexpr int kWindow = 4800;
  double sum = 0.0;
  for (int i = kNumSamples - kWindow; i < kNumSamples; ++i)
    sum += static_cast<double>(data[i]) * data[i];
  return std::sqrt(sum / kWindow);
}

double dbDiff(double a, double b) { return 20.0 * std::log10(a / b); }

}  // namespace

// Noon-flatness guard (the product decision): with BOTH knobs at 5 the module
// must be an exact passthrough — broadband AND per-band within 0.1 dB of the
// inactive reference, rendered THROUGH process() (identity biquads, not a
// skipped call). Against the old unipolar law this fails: knob 5 was a
// half-travel boost, so the 10 kHz band sat ~+3 dB high and the 90 Hz density
// bell ~+1.5 dB high.
TEST(AmpHeadPowerToneTest, NoonIsFlatIdentityPassthrough) {
  AmpHeadPowerTone tone;
  tone.prepare(kSampleRate);
  tone.setCircuit("dmbj");

  // Inactive reference: no processing at all (raw signal).
  tone.setPresence(5.0f);
  tone.setDensity(5.0f);
  EXPECT_FALSE(tone.isActive())
      << "both knobs at noon must be inactive (identity passthrough contract)";

  // Rendered THROUGH the module at noon: identity biquads must be transparent.
  EXPECT_NEAR(dbDiff(broadbandRms(tone, true), broadbandRms(tone, false)), 0.0,
              0.1)
      << "noon (5/5) is not broadband-flat — the bipolar re-centering regressed "
         "to the old unipolar law (knob 5 = half boost)";
  for (double f : {40.0, 90.0, 1000.0, 4000.0, 10000.0}) {
    EXPECT_NEAR(dbDiff(toneRms(tone, f, true), toneRms(tone, f, false)), 0.0,
                0.1)
        << "noon (5/5) moved the " << static_cast<int>(f)
        << " Hz band — a shelf/bell section is not an identity biquad at noon";
  }
}

// Left-attenuates guard: below noon each knob CUTS its region.
// Presence=0 (full cut) attenuates 10 kHz; Density=0 (full cut) attenuates
// the ~90 Hz bell region. Against the old unipolar law the Density=0 case
// fails outright: 0 meant OFF (passthrough), not a cut.
TEST(AmpHeadPowerToneTest, LeftHalfAttenuates) {
  AmpHeadPowerTone tone;
  tone.prepare(kSampleRate);
  tone.setCircuit("dmbj");  // boutique archetype: 85 Hz bell, 4.4k->2.1k presence

  tone.setPresence(5.0f);
  tone.setDensity(5.0f);
  const double ref10k = toneRms(tone, 10000.0);
  const double ref90 = toneRms(tone, 90.0);
  ASSERT_GT(ref10k, 1e-4);
  ASSERT_GT(ref90, 1e-4);

  tone.setPresence(0.0f);  // full presence cut
  tone.setDensity(5.0f);
  EXPECT_LT(dbDiff(toneRms(tone, 10000.0), ref10k), -2.0)
      << "Presence=0 did not cut the highs — the left half is not attenuating "
         "(unipolar law: 0 = off instead of full cut)";

  tone.setPresence(5.0f);
  tone.setDensity(0.0f);  // full density cut
  EXPECT_LT(dbDiff(toneRms(tone, 90.0), ref90), -2.0)
      << "Density=0 did not cut the ~90 Hz bell region — the left half is not "
         "attenuating (unipolar law: 0 = off instead of full cut)";
}

// Right-boosts guard: above noon each knob BOOSTS its region.
TEST(AmpHeadPowerToneTest, RightHalfBoosts) {
  AmpHeadPowerTone tone;
  tone.prepare(kSampleRate);
  tone.setCircuit("dmbj");

  tone.setPresence(5.0f);
  tone.setDensity(5.0f);
  const double ref10k = toneRms(tone, 10000.0);
  const double ref90 = toneRms(tone, 90.0);

  tone.setPresence(10.0f);
  tone.setDensity(5.0f);
  EXPECT_GT(dbDiff(toneRms(tone, 10000.0), ref10k), 3.0)
      << "Presence=10 did not boost the highs — the right half is not boosting";

  tone.setPresence(5.0f);
  tone.setDensity(10.0f);
  EXPECT_GT(dbDiff(toneRms(tone, 90.0), ref90), 2.0)
      << "Density=10 did not boost the low-mid bell region — the right half is "
         "not boosting";
}

// HPF gating under the bipolar law: the 45 Hz Q0.707 roll-off engages on
// DENSITY ALONE and ONLY ABOVE NOON. Probe points:
//  - 40 Hz at Presence=10 / Density=5: untouched (presence never HPFs the low
//    path; the shelf is flat down there),
//  - 30 Hz just BELOW noon (Density=4.9): untouched — cuts get no roll-off,
//    and the tiny cut at 4.9 is inaudible at this tolerance,
//  - 30 Hz just ABOVE noon (Density=5.1): attenuated — the HPF gate step
//    proves engagement begins exactly at noon,
//  - 30 Hz at Density=10: attenuated relative to BOTH the noon reference and
//    the presence-only path (guards against over-fixing: density losing its
//    HPF entirely). 30 Hz is deep in the roll-off region where the density
//    bell/shelf boost cannot mask it (modelled ~-3.4 dB net at full density).
TEST(AmpHeadPowerToneTest, LowRollOffEngagedByDensityBoostSideOnly) {
  AmpHeadPowerTone tone;
  tone.prepare(kSampleRate);
  tone.setCircuit("dmbj");  // boutique archetype: 85 Hz bell, 4.4k->2.1k presence

  tone.setPresence(5.0f);
  tone.setDensity(5.0f);
  const double ref40 = toneRms(tone, 40.0);
  const double ref30 = toneRms(tone, 30.0);
  ASSERT_GT(ref40, 1e-4);
  ASSERT_GT(ref30, 1e-4);

  // Presence-only at noon density: 40 Hz must pass unchanged (±0.5 dB) — no
  // HPF in the path.
  tone.setPresence(10.0f);
  tone.setDensity(5.0f);
  ASSERT_TRUE(tone.isActive());
  const double presOnly40 = toneRms(tone, 40.0);
  EXPECT_NEAR(dbDiff(presOnly40, ref40), 0.0, 0.5)
      << "Presence alone moved the 40 Hz level — the Density-only 45 Hz "
         "roll-off is leaking a high-pass into presence-only settings";
  const double presOnly30 = toneRms(tone, 30.0);

  // Just BELOW noon: no roll-off (the cut is negligible at 4.9, and the HPF
  // must NOT engage). Against a gate of `d > 0` (old law) or |d - 5| this
  // fails: 30 Hz drops by the HPF step.
  tone.setPresence(5.0f);
  tone.setDensity(4.9f);
  const double below30 = toneRms(tone, 30.0);
  EXPECT_NEAR(dbDiff(below30, ref30), 0.0, 0.5)
      << "the 45 Hz roll-off engaged BELOW noon — cuts must get no roll-off";

  // Just ABOVE noon: the roll-off MUST engage (gate step exactly at noon).
  tone.setDensity(5.1f);
  const double above30 = toneRms(tone, 30.0);
  EXPECT_LT(dbDiff(above30, ref30), -1.0)
      << "the 45 Hz roll-off did not engage above noon — density lost its HPF";

  // Density-only at 30 Hz: the roll-off region must be attenuated relative
  // to BOTH the inactive reference and the presence-only path.
  tone.setPresence(0.0f);
  tone.setDensity(10.0f);
  ASSERT_TRUE(tone.isActive());
  const double densOnly30 = toneRms(tone, 30.0);
  EXPECT_GT(dbDiff(ref30, densOnly30), 2.0)
      << "Density = 10 no longer attenuates the 30 Hz roll-off region — the "
         "roll-off was lost instead of gated to the density boost side";
  EXPECT_GT(dbDiff(presOnly30, densOnly30), 2.0)
      << "Density and Presence produce the same 30 Hz level — the roll-off "
         "gate is not discriminating";
}

// Polarity guard: Presence at max must BOOST highs (JUCE-consistent shelf).
// At 10 kHz the dmbj presence shelf sits well above its corner (~2.1 kHz at
// full presence, ~+7 dB modelled) and must beat both the 90 Hz region (flat
// below the corner) and the noon reference. An inverted shelf (b1/a1 sign
// slip in makeRbj HighShelf) fails both assertions.
TEST(AmpHeadPowerToneTest, PresenceShelfBoostsHighsNotLows) {
  AmpHeadPowerTone tone;
  tone.prepare(kSampleRate);
  tone.setCircuit("dmbj");

  tone.setPresence(5.0f);
  tone.setDensity(5.0f);
  const double ref10k = toneRms(tone, 10000.0);
  const double ref90 = toneRms(tone, 90.0);

  tone.setPresence(10.0f);
  tone.setDensity(5.0f);
  const double pres10k = toneRms(tone, 10000.0);
  const double pres90 = toneRms(tone, 90.0);

  EXPECT_GT(dbDiff(pres10k, ref10k), 3.0)
      << "Presence at max did not boost 10 kHz — the high shelf is dead or "
         "inverted";
  EXPECT_GT(dbDiff(pres10k, pres90), 3.0)
      << "10 kHz is not above 90 Hz at full Presence — the shelf polarity is "
         "inverted (makeRbj HighShelf b1/a1 signs)";
}

// State-reset guard: prepare() and restoreFromValueTree() must zero the TDF2
// delay lines, so stale z-state from a previous chain position (different
// circuit/knobs) must not leak into a (re)prepared module's render.
//
// The reference is a CLEAN module that took the SAME final code path (same
// knob settings before the reset, same live-coefficient snap, zeroed z at
// render start), not a plain fresh module: a plain fresh module ramps its
// live coefficients up from the flat prepare-time snap during the render, so
// its z-history differs by construction even with a perfect reset. Comparing
// against the same-path clean module makes the check exact: identical inputs,
// identical coefficients from sample 0, identical (zero) start state — the
// renders must be bit-for-bit equal. Without the resetState() calls the dirty
// module's stale z leaks in and this fails loudly.
TEST(AmpHeadPowerToneTest, RePrepareClearsDelayLineStates) {
  juce::AudioBuffer<float> input(1, kNumSamples);
  auto* inData = input.getWritePointer(0);
  for (int i = 0; i < kNumSamples; ++i)
    inData[i] = static_cast<float>(
        0.5 * std::sin(2.0 * M_PI * 85.0 * static_cast<double>(i) / kSampleRate) +
        0.3 * std::sin(2.0 * M_PI * 3000.0 * static_cast<double>(i) / kSampleRate));

  auto render = [&input](AmpHeadPowerTone& tone) {
    juce::AudioBuffer<float> out(input);
    tone.process(out);
    return out;
  };

  // Dirty module: live at DIFFERENT settings (loud, other circuit) to soak up
  // z-state, then moved to the target settings and re-prepared.
  AmpHeadPowerTone dirty;
  dirty.prepare(kSampleRate);
  dirty.setCircuit("dmbj");
  dirty.setPresence(10.0f);
  dirty.setDensity(10.0f);
  render(dirty);  // accumulate z-state at the old settings
  dirty.setCircuit("kBritCrunch");
  dirty.setPresence(8.0f);
  dirty.setDensity(2.0f);
  dirty.prepare(kSampleRate);  // snaps live coefs to the target, must zero z
  const auto dirtyOut = render(dirty);

  // Clean module: same target settings, same re-prepare path, never rendered
  // before — the exactness reference.
  AmpHeadPowerTone clean;
  clean.prepare(kSampleRate);
  clean.setCircuit("kBritCrunch");
  clean.setPresence(8.0f);
  clean.setDensity(2.0f);
  clean.prepare(kSampleRate);
  const auto cleanOut = render(clean);

  double maxAbsDiff = 0.0;
  for (int i = 0; i < kNumSamples; ++i)
    maxAbsDiff = std::max(
        maxAbsDiff, static_cast<double>(std::abs(cleanOut.getSample(0, i) -
                                                 dirtyOut.getSample(0, i))));
  EXPECT_LT(maxAbsDiff, 1e-7)
      << "re-prepare leaked stale delay-line state into the dirty module "
         "(max sample diff "
      << maxAbsDiff << ") — prepare() must resetState() the biquads";

  // Same guard through restoreFromValueTree (preset load path): the restore
  // snaps the live coefficients and must zero the delay lines, so the
  // restored module renders identically to a clean module restored the same
  // way.
  juce::ValueTree tree("AmpHeadPowerTone");
  tree.setProperty("presence", 8.0, nullptr);
  tree.setProperty("density", 2.0, nullptr);

  AmpHeadPowerTone dirtyRestore;
  dirtyRestore.prepare(kSampleRate);
  dirtyRestore.setCircuit("dmbj");
  dirtyRestore.setPresence(10.0f);
  dirtyRestore.setDensity(10.0f);
  render(dirtyRestore);  // soak up z-state at the old settings
  dirtyRestore.setCircuit("kBritCrunch");
  dirtyRestore.restoreFromValueTree(tree);
  const auto dirtyRestoreOut = render(dirtyRestore);

  AmpHeadPowerTone cleanRestore;
  cleanRestore.prepare(kSampleRate);
  cleanRestore.setCircuit("kBritCrunch");
  cleanRestore.restoreFromValueTree(tree);
  const auto cleanRestoreOut = render(cleanRestore);

  double maxAbsDiff2 = 0.0;
  for (int i = 0; i < kNumSamples; ++i)
    maxAbsDiff2 =
        std::max(maxAbsDiff2,
                 static_cast<double>(std::abs(dirtyRestoreOut.getSample(0, i) -
                                              cleanRestoreOut.getSample(0, i))));
  EXPECT_LT(maxAbsDiff2, 1e-7)
      << "restoreFromValueTree leaked stale delay-line state (max sample diff "
      << maxAbsDiff2 << ") — restore must resetState() the biquads";
}
