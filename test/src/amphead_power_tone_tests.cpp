// Regression guards for the NAM Amp power-tone (Presence/Density) block.
//
// 1. Phantom 45 Hz high-pass: update() used to build the fixed 45 Hz Q0.707
//    LowCut whenever ANY control was active (anyActive = p || d), so a
//    Presence-only setting dragged a sub-bass HPF into the path — a 40 Hz
//    probe came out ~4 dB low with Density at 0. The RBJ LowCut branch takes
//    no gain term, so the old depth-scaled rollGainDb was silently dropped;
//    the roll-off is now engaged by DENSITY ALONE (the documented intent) and
//    is an identity passthrough at zero density.
//
// 2. Shelf polarity: makeRbj's HighShelf must match the RBJ cookbook /
//    BlockEq / JUCE makeHighShelf (flat below the corner, boosted above). A
//    sign slip in b1/a1 would invert the shelf into a low-shelf-with-offset
//    (boosting the lows while "adding presence"), so pin the direction:
//    Presence at max boosts 10 kHz over both 100 Hz and the inactive path.
//
// Render-compare style: steady sine probes through the real module, trailing
// RMS window past all settling; dB ratios against the fully-inactive path.

#include <gtest/gtest.h>

#include <cmath>

#include "AmpHeadPowerTone.h"

namespace {

constexpr int kSampleRate = 48000;
constexpr int kNumSamples = 16384;  // ~340 ms: settles the 45 Hz HPF / 85 Hz bell
constexpr int kWindow = 4096;       // trailing analysis window (>= 2.5 cycles @ 30 Hz)

// Feed a steady sine at freqHz and return the output RMS over a trailing
// window. When the tone is fully inactive (isActive() == false, the contract
// process() is not called), the raw sine is measured instead — that IS the
// audited "power tone fully inactive" reference.
double toneRms(AmpHeadPowerTone& tone, double freqHz) {
  juce::AudioBuffer<float> buffer(1, kNumSamples);
  auto* data = buffer.getWritePointer(0);
  for (int i = 0; i < kNumSamples; ++i)
    data[i] = static_cast<float>(
        0.25 * std::sin(2.0 * M_PI * freqHz * static_cast<double>(i) / kSampleRate));
  if (tone.isActive())
    tone.process(buffer);
  double sum = 0.0;
  for (int i = kNumSamples - kWindow; i < kNumSamples; ++i)
    sum += static_cast<double>(data[i]) * data[i];
  return std::sqrt(sum / kWindow);
}

double dbDiff(double a, double b) { return 20.0 * std::log10(a / b); }

}  // namespace

// DISCRIMINATING gate test: with Density = 0 and Presence = 10, a 40 Hz probe
// must pass at the same level as the fully-inactive tone (the presence shelf
// is flat down there and no HPF may be in the path). Pre-fix this fails by
// ~4 dB (the phantom 45 Hz Q0.707 HPF); post-fix it sits at ~0 dB. With
// Density > 0 the same region MUST be attenuated — the roll-off belongs to
// Density, so the gate test also guards against over-fixing (density losing
// its HPF entirely). 30 Hz is deep in the roll-off region where the density
// bell/shelf boost cannot mask it (modelled ~-3.4 dB net at full density).
TEST(AmpHeadPowerToneTest, LowRollOffEngagedByDensityOnly) {
  AmpHeadPowerTone tone;
  tone.prepare(kSampleRate);
  tone.setCircuit("dmbj");  // boutique archetype: 85 Hz bell, 4.4k->2.1k presence

  tone.setPresence(0.0f);
  tone.setDensity(0.0f);
  const double ref40 = toneRms(tone, 40.0);
  const double ref30 = toneRms(tone, 30.0);
  ASSERT_GT(ref40, 1e-4);
  ASSERT_GT(ref30, 1e-4);

  // Presence-only: 40 Hz must pass unchanged (±0.5 dB) — no HPF in the path.
  tone.setPresence(10.0f);
  tone.setDensity(0.0f);
  ASSERT_TRUE(tone.isActive());
  const double presOnly40 = toneRms(tone, 40.0);
  EXPECT_NEAR(dbDiff(presOnly40, ref40), 0.0, 0.5)
      << "Presence alone moved the 40 Hz level — the Density-only 45 Hz "
         "roll-off is leaking a high-pass into presence-only settings";

  // Density-only at 30 Hz: the roll-off region must be attenuated relative
  // to BOTH the inactive reference and the presence-only path.
  const double presOnly30 = toneRms(tone, 30.0);
  tone.setPresence(0.0f);
  tone.setDensity(10.0f);
  ASSERT_TRUE(tone.isActive());
  const double densOnly30 = toneRms(tone, 30.0);
  EXPECT_GT(dbDiff(ref30, densOnly30), 2.0)
      << "Density = 10 no longer attenuates the 30 Hz roll-off region — the "
         "roll-off was lost instead of gated to Density";
  EXPECT_GT(dbDiff(presOnly30, densOnly30), 2.0)
      << "Density and Presence produce the same 30 Hz level — the roll-off "
         "gate is not discriminating";
}

// Polarity guard: Presence at max must BOOST highs (JUCE-consistent shelf).
// At 10 kHz the dmbj presence shelf sits well above its corner (~2.1 kHz at
// full presence, ~+6 dB modelled) and must beat both the 100 Hz region (flat
// below the corner) and the inactive path. An inverted shelf (b1/a1 sign
// slip in makeRbj HighShelf) fails both assertions by ~4 dB.
TEST(AmpHeadPowerToneTest, PresenceShelfBoostsHighsNotLows) {
  AmpHeadPowerTone tone;
  tone.prepare(kSampleRate);
  tone.setCircuit("dmbj");

  tone.setPresence(0.0f);
  tone.setDensity(0.0f);
  const double ref10k = toneRms(tone, 10000.0);
  const double ref100 = toneRms(tone, 100.0);

  tone.setPresence(10.0f);
  tone.setDensity(0.0f);
  const double pres10k = toneRms(tone, 10000.0);
  const double pres100 = toneRms(tone, 100.0);

  EXPECT_GT(dbDiff(pres10k, ref10k), 3.0)
      << "Presence at max did not boost 10 kHz — the high shelf is dead or "
         "inverted";
  EXPECT_GT(dbDiff(pres10k, pres100), 3.0)
      << "10 kHz is not above 100 Hz at full Presence — the shelf polarity is "
         "inverted (makeRbj HighShelf b1/a1 signs)";
}