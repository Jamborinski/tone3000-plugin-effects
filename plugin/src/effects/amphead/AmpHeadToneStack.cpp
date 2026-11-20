#include "AmpHeadToneStack.h"
#include <cmath>

const std::array<AmpHeadToneStack::Style, AmpHeadToneStack::kNumStyles>&
AmpHeadToneStack::styles() {
  static const std::array<Style, kNumStyles> s{{
      // name,         bassF, midF, trebF,  bassQ, midQ, trebQ, gainScale
      {"Cali",        90.0f, 1200.0f, 3500.0f, 0.8f, 1.0f, 0.8f, 9.0f},
      {"DualRect",    80.0f, 1000.0f, 4000.0f, 0.9f, 1.2f, 0.9f, 11.0f},
      {"Bassman",    100.0f,  900.0f, 3000.0f, 0.8f, 0.9f, 0.8f, 9.0f},
      {"JCM800",      90.0f, 1400.0f, 3800.0f, 0.8f, 1.1f, 0.9f, 10.0f},
      {"6505",        85.0f,  800.0f, 4200.0f, 0.9f, 1.4f, 1.0f, 11.0f},
      {"SVT",         70.0f,  700.0f, 2500.0f, 0.8f, 1.0f, 0.7f, 10.0f},
      {"Hiwatt",     100.0f, 1000.0f, 2800.0f, 0.8f, 1.0f, 0.8f, 8.0f},
      {"13x",         75.0f, 1100.0f, 4500.0f, 0.9f, 1.3f, 1.0f, 12.0f},
  }};
  return s;
}

const AmpHeadToneStack::Style& AmpHeadToneStack::style(int index) {
  const auto& list = styles();
  if (index < 0 || index >= kNumStyles)
    index = 0;
  return list[static_cast<size_t>(index)];
}

void AmpHeadToneStack::prepare(double newSampleRate) {
  sampleRate = newSampleRate > 0.0 ? newSampleRate : 48000.0;
  update();
  for (auto& f : bands)
    f.resetState();
}

bool AmpHeadToneStack::setBandGain(int band, float value0to10) {
  if (band < 0 || band >= kNumBands)
    return false;
  gains[static_cast<size_t>(band)] =
      juce::jlimit(0.0f, 10.0f, value0to10);
  update();
  return true;
}

float AmpHeadToneStack::getBandGain(int band) const {
  if (band < 0 || band >= kNumBands)
    return 5.0f;
  return gains[static_cast<size_t>(band)];
}

void AmpHeadToneStack::setStyle(int styleIndexIn) {
  int idx = styleIndexIn < 0 ? 0 : (styleIndexIn >= kNumStyles ? kNumStyles - 1 : styleIndexIn);
  if (idx == styleIndex)
    return;
  styleIndex = idx;
  update();
  for (auto& f : bands)
    f.resetState();
}

void AmpHeadToneStack::setPre(bool shouldBePre) {
  if (pre != shouldBePre)
    for (auto& f : bands)
      f.resetState();
  pre = shouldBePre;
}

void AmpHeadToneStack::setEnabled(bool shouldBeEnabled) {
  if (!enabled && shouldBeEnabled)
    for (auto& f : bands)
      f.resetState();
  enabled = shouldBeEnabled;
}

void AmpHeadToneStack::update() {
  const Style& st = style(styleIndex);
  const amphead::RbjType types[kNumBands] = {
      amphead::RbjType::LowShelf, amphead::RbjType::Bell, amphead::RbjType::HighShelf};
  const float freqs[kNumBands] = {st.bassFreq, st.midFreq, st.trebFreq};
  const float qs[kNumBands] = {st.bassQ, st.midQ, st.trebQ};
  anyBandActive = false;
  for (int i = 0; i < kNumBands; ++i) {
    const float v = gains[static_cast<size_t>(i)];
    const double gainDb = (v - 5.0f) / 5.0f * static_cast<double>(st.gainScale);
    amphead::makeRbj(types[i], static_cast<double>(freqs[i]), gainDb,
                     static_cast<double>(qs[i]), sampleRate, bands[static_cast<size_t>(i)]);
    const bool active = std::abs(static_cast<float>(gainDb)) >= 0.05f;
    bandActive[static_cast<size_t>(i)] = active;
    anyBandActive = anyBandActive || active;
  }
}

void AmpHeadToneStack::process(juce::AudioBuffer<float>& buffer) {
  const int numSamples = buffer.getNumSamples();
  const int numChannels = juce::jmin(buffer.getNumChannels(), 2);
  for (int b = 0; b < kNumBands; ++b) {
    if (!bandActive[static_cast<size_t>(b)])
      continue;
    auto& f = bands[static_cast<size_t>(b)];
    for (int ch = 0; ch < numChannels; ++ch) {
      auto* data = buffer.getWritePointer(ch);
      for (int i = 0; i < numSamples; ++i)
        data[i] = f.processSample(data[i], ch);
    }
  }
}

juce::ValueTree AmpHeadToneStack::toValueTree() const {
  juce::ValueTree tree("AmpHeadToneStack");
  tree.setProperty("style", styleIndex, nullptr);
  tree.setProperty("pre", pre, nullptr);
  tree.setProperty("enabled", enabled, nullptr);
  for (int i = 0; i < kNumBands; ++i)
    tree.setProperty("gain" + juce::String(i), static_cast<double>(gains[static_cast<size_t>(i)]), nullptr);
  return tree;
}

void AmpHeadToneStack::restoreFromValueTree(const juce::ValueTree& tree) {
  styleIndex = 0;
  pre = false;
  enabled = true;
  for (int i = 0; i < kNumBands; ++i)
    gains[static_cast<size_t>(i)] = 5.0f;
  if (tree.isValid()) {
    styleIndex = static_cast<int>(tree.getProperty("style", 0));
    pre = static_cast<bool>(tree.getProperty("pre", false));
    enabled = static_cast<bool>(tree.getProperty("enabled", true));
    for (int i = 0; i < kNumBands; ++i)
      gains[static_cast<size_t>(i)] =
          static_cast<float>(tree.getProperty("gain" + juce::String(i), 5.0));
  }
  update();
  for (auto& f : bands)
    f.resetState();
}
