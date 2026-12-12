#include "AmpHeadEnhancer.h"
#include <cmath>

namespace {

// Tail tap length in samples: ~0.02 s rounded UP to the next power of two
// (so the ring-buffer index stays a cheap mask), clamped to a sane range that
// the fixed kTailMaxSamples buffer always covers. Rounding up keeps the tap
// at or above the 0.02 s target; the depth is fixed at kTailAmount, so a
// slightly longer tap only shifts the ripple spacing — and rate-invariance is
// the point: the ripple spectrum lands at the same frequencies whatever the
// oversample setting is.
int tailSamplesForRate(double sampleRate) noexcept {
  constexpr int kMinTail = 256;
  int n = static_cast<int>(0.02 * sampleRate);
  if (n < kMinTail) n = kMinTail;
  if (n > AmpHeadEnhancer::kTailMaxSamples) n = AmpHeadEnhancer::kTailMaxSamples;
  // Next power of two >= n (n already >= 1).
  int p = 1;
  while (p < n) p <<= 1;
  return juce::jmin(p, AmpHeadEnhancer::kTailMaxSamples);
}

}  // namespace

void AmpHeadEnhancer::prepare(double newSampleRate) {
  sampleRate = newSampleRate > 0.0 ? newSampleRate : 48000.0;
  const int tailSamples = tailSamplesForRate(sampleRate);
  tailMask = tailSamples - 1;
  update();
  bodyShelf.resetState();
  thickBell.resetState();
  brillShelf.resetState();
  tailL.fill(0.0f);
  tailR.fill(0.0f);
  headL = headR = 0;
}

void AmpHeadEnhancer::setThickness(float v) {
  thickness = juce::jlimit(0.0f, 1.0f, v);
  update();
}
void AmpHeadEnhancer::setBody(float v) {
  body = juce::jlimit(0.0f, 1.0f, v);
  update();
}
void AmpHeadEnhancer::setBrilliance(float v) {
  brilliance = juce::jlimit(0.0f, 1.0f, v);
  update();
}
void AmpHeadEnhancer::setDryWet(float v) {
  dryWet = juce::jlimit(0.0f, 1.0f, v);
}

void AmpHeadEnhancer::update() {
  amphead::makeRbj(amphead::RbjType::LowShelf, 200.0,
                   static_cast<double>(body) * 8.0, 0.71, sampleRate, bodyShelf);
  amphead::makeRbj(amphead::RbjType::Bell, 1200.0,
                   static_cast<double>(thickness) * 6.0, 1.0, sampleRate, thickBell);
  amphead::makeRbj(amphead::RbjType::HighShelf, 6000.0,
                   static_cast<double>(brilliance) * 10.0, 0.71, sampleRate, brillShelf);
}

void AmpHeadEnhancer::process(juce::AudioBuffer<float>& buffer) {
  const int numSamples = buffer.getNumSamples();
  const int numChannels = juce::jmin(buffer.getNumChannels(), 2);
  const float wet = dryWet;
  const float invWet = 1.0f - wet;
  const int mask = tailMask;

  for (int ch = 0; ch < numChannels; ++ch) {
    auto* data = buffer.getWritePointer(ch);
    auto* tail = (ch == 0 ? tailL.data() : tailR.data());
    int& head = (ch == 0 ? headL : headR);
    for (int i = 0; i < numSamples; ++i) {
      const float dry = data[i];
      float y = dry;
      if (body > 0.0f)
        y = bodyShelf.processSample(y, ch);
      if (thickness > 0.0f) {
        y = thickBell.processSample(y, ch);
        y = y + thickness * (softClip(y, 3.0f) - y);
      }
      if (brilliance > 0.0f)
        y = brillShelf.processSample(y, ch);
      const float t = tail[head];
      tail[head] = y;
      head = (head + 1) & mask;
      y = y + kTailAmount * t;
      data[i] = dry * invWet + y * wet;
    }
  }
}

juce::ValueTree AmpHeadEnhancer::toValueTree() const {
  juce::ValueTree tree("AmpHeadEnhancer");
  tree.setProperty("dryWet", static_cast<double>(dryWet), nullptr);
  tree.setProperty("thickness", static_cast<double>(thickness), nullptr);
  tree.setProperty("body", static_cast<double>(body), nullptr);
  tree.setProperty("brilliance", static_cast<double>(brilliance), nullptr);
  return tree;
}

void AmpHeadEnhancer::restoreFromValueTree(const juce::ValueTree& tree) {
  dryWet = 0.0f;
  thickness = 0.0f;
  body = 0.0f;
  brilliance = 0.0f;
  if (tree.isValid()) {
    // Audit W2-5: hostile/corrupt-preset guard -- the setters clamp [0,1];
    // restore used to write the fields RAW. Accept only finite values inside
    // the legal range; anything else falls back to the missing-key default
    // above (0 = off/flat).
    const auto clampV = [](float v) noexcept {
      return std::isfinite(v) ? juce::jlimit(0.0f, 1.0f, v) : 0.0f;
    };
    dryWet = clampV(static_cast<float>(tree.getProperty("dryWet", 0.0)));
    thickness = clampV(static_cast<float>(tree.getProperty("thickness", 0.0)));
    body = clampV(static_cast<float>(tree.getProperty("body", 0.0)));
    brilliance = clampV(static_cast<float>(tree.getProperty("brilliance", 0.0)));
  }
  update();
  bodyShelf.resetState();
  thickBell.resetState();
  brillShelf.resetState();
  tailL.fill(0.0f);
  tailR.fill(0.0f);
  headL = headR = 0;
}
