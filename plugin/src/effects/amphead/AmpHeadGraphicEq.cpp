#include "AmpHeadGraphicEq.h"
#include <cmath>

void AmpHeadGraphicEq::prepare(double newSampleRate) {
  sampleRate = newSampleRate > 0.0 ? newSampleRate : 48000.0;
  cutLerp = 1.0f - (float)std::exp(-1.0 / (0.005 * sampleRate));  // 5 ms
  update();
  // Snap the live cut coeffs to their targets (no ramp from a stale state on
  // (re)prepare — the smoothing is only for live parameter moves).
  lowCut.b0 = lowCutTgt.b0; lowCut.b1 = lowCutTgt.b1; lowCut.b2 = lowCutTgt.b2;
  lowCut.a1 = lowCutTgt.a1; lowCut.a2 = lowCutTgt.a2;
  highCut.b0 = highCutTgt.b0; highCut.b1 = highCutTgt.b1; highCut.b2 = highCutTgt.b2;
  highCut.a1 = highCutTgt.a1; highCut.a2 = highCutTgt.a2;
  for (auto& f : bands)
    f.resetState();
  lowCut.resetState();
  highCut.resetState();
  // Snap the live band coeffs to their targets (no ramp from a stale state on
  // (re)prepare — the smoothing is only for live parameter moves).
  for (int i = 0; i < kNumBands; ++i)
    bands[static_cast<size_t>(i)] = bandTarget[static_cast<size_t>(i)];
}

bool AmpHeadGraphicEq::setBandGain(int band, float gainDb) {
  if (band < 0 || band >= kNumBands)
    return false;
  gains[static_cast<size_t>(band)] =
      juce::jlimit(-kMaxGainDb, kMaxGainDb, gainDb);
  update();
  return true;
}

float AmpHeadGraphicEq::getBandGain(int band) const {
  if (band < 0 || band >= kNumBands)
    return 0.0f;
  return gains[static_cast<size_t>(band)];
}

void AmpHeadGraphicEq::setLowCutoffHz(float hz) {
  lowCutHz = hz < 0.0f ? 0.0f : hz;
  update();
}

void AmpHeadGraphicEq::setHighCutoffHz(float hz) {
  highCutHz = hz < 0.0f ? 0.0f : hz;
  update();
}

void AmpHeadGraphicEq::update() {
  anyActive = false;
  for (int i = 0; i < kNumBands; ++i) {
    const float g = gains[static_cast<size_t>(i)];
    // Compute the TARGET coefficients; process() smooths bands[] toward these
    // per-sample (anti-pop, see bandTarget).
    amphead::makeRbj(amphead::RbjType::Bell, static_cast<double>(kBandFreqs[i]),
                     static_cast<double>(g), kBandQ, sampleRate,
                     bandTarget[static_cast<size_t>(i)]);
    const bool active = std::abs(g) >= 0.05f;
    bandActive[static_cast<size_t>(i)] = active;
    anyActive = anyActive || active;
  }
  // Low cut: the TARGET is the real high-pass (when on) or a passthrough
  // (b0=1, rest=0) when off — process() lerps the live coeffs toward it, so
  // engaging/bypassing at the extreme is click-free (user m01989).
  if (lowCutHz > 0.0f) {
    amphead::Biquad tmp;
    amphead::makeRbj(amphead::RbjType::LowCut, static_cast<double>(lowCutHz), 0.0, 0.707,
                     sampleRate, tmp);
    lowCutTgt = {tmp.b0, tmp.b1, tmp.b2, tmp.a1, tmp.a2};
    anyActive = true;
  } else {
    lowCutTgt = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
  }
  if (highCutHz > 0.0f) {
    amphead::Biquad tmp;
    amphead::makeRbj(amphead::RbjType::HighCut, static_cast<double>(highCutHz), 0.0, 0.707,
                     sampleRate, tmp);
    highCutTgt = {tmp.b0, tmp.b1, tmp.b2, tmp.a1, tmp.a2};
    anyActive = true;
  } else {
    highCutTgt = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
  }
}

void AmpHeadGraphicEq::process(juce::AudioBuffer<float>& buffer) {
  const int numSamples = buffer.getNumSamples();
  const int numChannels = juce::jmin(buffer.getNumChannels(), 2);
  for (int ch = 0; ch < numChannels; ++ch) {
    auto* data = buffer.getWritePointer(ch);
    for (int i = 0; i < numSamples; ++i) {
      float x = data[i];
      // Smooth the cut-filter coefficients toward their targets (click-free);
      // a cut that is off has a passthrough target, so it becomes a no-op.
      // Audit W2-5: the cuts run amphead::lerpCoefs like the bands below --
      // the RBJ LowCut carries an exact DC double zero and the HighCut a
      // Nyquist double zero; the raw lerp stalls a few ulps short of the
      // target and the nulls leak (AmpHeadBiquad.h snap contract).
      amphead::lerpCoefs(lowCut, lowCutTgt, cutLerp, amphead::kCoefSnapEps);
      x = lowCut.processSample(x, ch);
      for (int b = 0; b < kNumBands; ++b) {
        if (!bandActive[static_cast<size_t>(b)])
          continue;
        // Smooth the band coefficients toward their targets (anti-pop; same
        // ~5 ms law as the cut filters, with the exact snap — see lerpCoefs).
        amphead::lerpCoefs(bands[static_cast<size_t>(b)],
                           bandTarget[static_cast<size_t>(b)], cutLerp,
                           amphead::kCoefSnapEps);
        x = bands[static_cast<size_t>(b)].processSample(x, ch);
      }
      amphead::lerpCoefs(highCut, highCutTgt, cutLerp, amphead::kCoefSnapEps);
      x = highCut.processSample(x, ch);
      data[i] = x;
    }
  }
}

juce::ValueTree AmpHeadGraphicEq::toValueTree() const {
  juce::ValueTree tree("AmpHeadGraphicEq");
  tree.setProperty("enabled", enabled, nullptr);
  tree.setProperty("lowCutHz", static_cast<double>(lowCutHz), nullptr);
  tree.setProperty("highCutHz", static_cast<double>(highCutHz), nullptr);
  for (int i = 0; i < kNumBands; ++i)
    tree.setProperty("gain" + juce::String(i), static_cast<double>(gains[static_cast<size_t>(i)]), nullptr);
  return tree;
}

void AmpHeadGraphicEq::restoreFromValueTree(const juce::ValueTree& tree) {
  for (int i = 0; i < kNumBands; ++i)
    gains[static_cast<size_t>(i)] = 0.0f;
  lowCutHz = 0.0f;
  highCutHz = 0.0f;
  if (tree.isValid()) {
    // Audit W2-5: hostile/corrupt-preset guard -- the setters clamp every live
    // value (setBandGain [-kMaxGainDb, kMaxGainDb], the cut setters floor at
    // 0 Hz); restore used to write the fields RAW, so a corrupt preset could
    // land gains or cut frequencies the knobs can never produce. Accept only
    // finite values inside the legal range; anything else falls back to the
    // missing-key defaults above.
    const auto clampG = [](float v) noexcept {
      return std::isfinite(v) ? juce::jlimit(-kMaxGainDb, kMaxGainDb, v) : 0.0f;
    };
    const auto clampHz = [](float v) noexcept {
      return std::isfinite(v) ? juce::jmax(0.0f, v) : 0.0f;
    };
    enabled = static_cast<bool>(tree.getProperty("enabled", true));
    lowCutHz = clampHz(static_cast<float>(tree.getProperty("lowCutHz", 0.0)));
    highCutHz = clampHz(static_cast<float>(tree.getProperty("highCutHz", 0.0)));
    for (int i = 0; i < kNumBands; ++i)
      gains[static_cast<size_t>(i)] =
          clampG(static_cast<float>(tree.getProperty("gain" + juce::String(i), 0.0)));
  }
  update();
  for (auto& f : bands)
    f.resetState();
  lowCut.resetState();
  highCut.resetState();
  // Preset load snaps the live coefficients to their targets (the smoothing
  // is only for live knob moves); without this the restored state would ramp
  // in from the previous preset's coefficients.
  for (int i = 0; i < kNumBands; ++i)
    bands[static_cast<size_t>(i)] = bandTarget[static_cast<size_t>(i)];
}

// Audit W2-5 (test seam): lowCut, highCut, lowCutTgt, highCutTgt -- five
// coefficients each [b0,b1,b2,a1,a2]. See the header comment.
std::vector<float> AmpHeadGraphicEq::copyCutCoefsForTesting() const {
  std::vector<float> out;
  out.reserve(20);
  for (const amphead::Biquad* b : {&lowCut, &highCut, &lowCutTgt, &highCutTgt}) {
    out.push_back(b->b0);
    out.push_back(b->b1);
    out.push_back(b->b2);
    out.push_back(b->a1);
    out.push_back(b->a2);
  }
  return out;
}
