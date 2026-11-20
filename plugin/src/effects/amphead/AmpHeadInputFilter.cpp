#include "AmpHeadInputFilter.h"

void AmpHeadInputFilter::prepare(double newSampleRate) {
  sampleRate = newSampleRate > 0.0 ? newSampleRate : 48000.0;
  update();
  lowShelf.resetState();
  highShelf.resetState();
}

void AmpHeadInputFilter::setMode(Mode newMode) {
  if (mode == newMode)
    return;
  mode = newMode;
  update();
  // Re-engaging from Neutral (flat-skip): state is stale, clear it.
  if (isActive()) {
    lowShelf.resetState();
    highShelf.resetState();
  }
}

void AmpHeadInputFilter::process(juce::AudioBuffer<float>& buffer) {
  const int numSamples = buffer.getNumSamples();
  const int numChannels = juce::jmin(buffer.getNumChannels(), 2);
  for (int ch = 0; ch < numChannels; ++ch) {
    auto* data = buffer.getWritePointer(ch);
    for (int i = 0; i < numSamples; ++i) {
      float x = data[i];
      x = lowShelf.processSample(x, ch);
      x = highShelf.processSample(x, ch);
      data[i] = x;
    }
  }
}

void AmpHeadInputFilter::update() {
  double lowDb = 0.0, lowHz = 130.0, highDb = 0.0, highHz = 4500.0;
  switch (mode) {
    case Mode::Neutral:
      lowDb = 0.0; highDb = 0.0;
      break;
    case Mode::Warm:
      lowDb = 2.0; lowHz = 130.0;
      highDb = -4.0; highHz = 4500.0;
      break;
    case Mode::Bright:
      lowDb = -2.0; lowHz = 120.0;
      highDb = 4.0; highHz = 5500.0;
      break;
  }
  amphead::makeRbj(amphead::RbjType::LowShelf, lowHz, lowDb, 0.71, sampleRate, lowShelf);
  amphead::makeRbj(amphead::RbjType::HighShelf, highHz, highDb, 0.71, sampleRate, highShelf);
}

juce::ValueTree AmpHeadInputFilter::toValueTree() const {
  juce::ValueTree tree("AmpHeadInputFilter");
  tree.setProperty("mode", modeToString(mode), nullptr);
  return tree;
}

void AmpHeadInputFilter::restoreFromValueTree(const juce::ValueTree& tree) {
  mode = Mode::Neutral;
  if (tree.isValid())
    mode = modeFromString(tree.getProperty("mode", "neutral").toString());
  update();
  lowShelf.resetState();
  highShelf.resetState();
}

juce::String AmpHeadInputFilter::modeToString(Mode m) {
  switch (m) {
    case Mode::Neutral: return "neutral";
    case Mode::Warm: return "warm";
    case Mode::Bright: return "bright";
  }
  return "neutral";
}

AmpHeadInputFilter::Mode AmpHeadInputFilter::modeFromString(const juce::String& s) {
  if (s == "warm") return Mode::Warm;
  if (s == "bright") return Mode::Bright;
  return Mode::Neutral;
}
