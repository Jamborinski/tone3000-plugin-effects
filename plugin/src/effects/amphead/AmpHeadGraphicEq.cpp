#include "AmpHeadGraphicEq.h"
#include <cmath>

void AmpHeadGraphicEq::prepare(double newSampleRate) {
  sampleRate = newSampleRate > 0.0 ? newSampleRate : 48000.0;
  update();
  for (auto& f : bands)
    f.resetState();
  lowCut.resetState();
  highCut.resetState();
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
    amphead::makeRbj(amphead::RbjType::Bell, static_cast<double>(kBandFreqs[i]),
                     static_cast<double>(g), kBandQ, sampleRate,
                     bands[static_cast<size_t>(i)]);
    const bool active = std::abs(g) >= 0.05f;
    bandActive[static_cast<size_t>(i)] = active;
    anyActive = anyActive || active;
  }
  if (lowCutHz > 0.0f) {
    amphead::makeRbj(amphead::RbjType::LowCut, static_cast<double>(lowCutHz), 0.0, 0.707,
                     sampleRate, lowCut);
    anyActive = true;
  }
  if (highCutHz > 0.0f) {
    amphead::makeRbj(amphead::RbjType::HighCut, static_cast<double>(highCutHz), 0.0, 0.707,
                     sampleRate, highCut);
    anyActive = true;
  }
}

void AmpHeadGraphicEq::process(juce::AudioBuffer<float>& buffer) {
  const int numSamples = buffer.getNumSamples();
  const int numChannels = juce::jmin(buffer.getNumChannels(), 2);
  for (int ch = 0; ch < numChannels; ++ch) {
    auto* data = buffer.getWritePointer(ch);
    for (int i = 0; i < numSamples; ++i) {
      float x = data[i];
      if (lowCutHz > 0.0f)
        x = lowCut.processSample(x, ch);
      for (int b = 0; b < kNumBands; ++b) {
        if (!bandActive[static_cast<size_t>(b)])
          continue;
        x = bands[static_cast<size_t>(b)].processSample(x, ch);
      }
      if (highCutHz > 0.0f)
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
    enabled = static_cast<bool>(tree.getProperty("enabled", true));
    lowCutHz = static_cast<float>(tree.getProperty("lowCutHz", 0.0));
    highCutHz = static_cast<float>(tree.getProperty("highCutHz", 0.0));
    for (int i = 0; i < kNumBands; ++i)
      gains[static_cast<size_t>(i)] =
          static_cast<float>(tree.getProperty("gain" + juce::String(i), 0.0));
  }
  update();
  for (auto& f : bands)
    f.resetState();
  lowCut.resetState();
  highCut.resetState();
}
