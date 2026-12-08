#include "AmpHeadPowerTone.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

struct PowerToneCurve {
  float presCornerHi;   // presence shelf corner at control = 0
  float presCornerLo;   // presence shelf corner at control = 10
  float presMaxGainDb;  // presence shelf gain at control = 10
  float densCenter;     // depth bell center (Hz)
  float densQ;          // depth bell Q
  float densMaxGainDb;  // depth bell gain at control = 10
};

constexpr float kShelfQ = 0.707f;  // 6 dB/octave 1st-order shelf slope

// Eight circuit archetypes mapped to all 30 tone stacks. Each real head's
// NFB presence + low-end resonance behaves slightly differently; these group
// the circuits by power-amp character rather than hardcoding 30 curves.
const PowerToneCurve kAmericanClean  = {5000.0f, 2500.0f, 7.5f,  90.0f, 0.85f, 7.0f};
const PowerToneCurve kVintageTweed   = {4200.0f, 2000.0f, 7.0f, 105.0f, 0.75f, 6.5f};
const PowerToneCurve kBoutiqueSmooth = {4400.0f, 2100.0f, 7.0f,  85.0f, 1.00f, 7.0f};
const PowerToneCurve kBritCrunch     = {3600.0f, 1600.0f, 8.5f,  85.0f, 0.95f, 8.0f};
const PowerToneCurve kBritHeadroom   = {4200.0f, 1900.0f, 8.0f,  78.0f, 1.15f, 8.0f};
const PowerToneCurve kBritChime      = {4800.0f, 2400.0f, 7.5f, 100.0f, 0.80f, 6.0f};
const PowerToneCurve kModernTight    = {4000.0f, 1800.0f, 8.0f,  75.0f, 1.25f, 8.5f};
const PowerToneCurve kNeutralStudio  = {4500.0f, 2000.0f, 7.5f,  90.0f, 0.90f, 7.0f};

const PowerToneCurve& curveFor(const char* id) {
  if (id == nullptr) return kNeutralStudio;
  if (!std::strcmp(id, "ftmb") || !std::strcmp(id, "ftb")) return kAmericanClean;
  if (!std::strcmp(id, "5f6a") || !std::strcmp(id, "brwn") || !std::strcmp(id, "5e3b")
      || !std::strcmp(id, "5e3n") || !std::strcmp(id, "5d8") || !std::strcmp(id, "5e2")
      || !std::strcmp(id, "5f2a") || !std::strcmp(id, "fpjr") || !std::strcmp(id, "6g7"))
    return kVintageTweed;
  if (!std::strcmp(id, "dmbj") || !std::strcmp(id, "dmbr")) return kBoutiqueSmooth;
  if (!std::strcmp(id, "mars") || !std::strcmp(id, "mig60") || !std::strcmp(id, "mig100h"))
    return kBritCrunch;
  if (!std::strcmp(id, "hwtt") || !std::strcmp(id, "hwcp")) return kBritHeadroom;
  if (!std::strcmp(id, "vox") || !std::strcmp(id, "drz")) return kBritChime;
  if (!std::strcmp(id, "fram") || !std::strcmp(id, "bht5") || !std::strcmp(id, "crte"))
    return kModernTight;
  return kNeutralStudio;  // generic, eser, bone, aria, bnch, tilt, neve
}

}  // namespace

void AmpHeadPowerTone::prepare(double sampleRateIn) {
  sampleRate = sampleRateIn > 0.0 ? sampleRateIn : 48000.0;
  update();
}

void AmpHeadPowerTone::setCircuit(const char* id) {
  const PowerToneCurve& c = curveFor(id);
  presCornerHi = c.presCornerHi;
  presCornerLo = c.presCornerLo;
  presMaxGainDb = c.presMaxGainDb;
  densCenter = c.densCenter;
  densQ = c.densQ;
  densMaxGainDb = c.densMaxGainDb;
  densShoulderLo = c.densCenter + 18.0f;   // shelf shoulder tracks the center
  densShoulderHi = c.densCenter * 2.1f;
  update();
}

void AmpHeadPowerTone::setPresence(float v0to10) {
  presence = std::max(0.0f, std::min(10.0f, v0to10));
  update();
}

void AmpHeadPowerTone::setDensity(float v0to10) {
  density = std::max(0.0f, std::min(10.0f, v0to10));
  update();
}

void AmpHeadPowerTone::update() {
  const float p = presence / 10.0f;   // 0..1
  const float d = density / 10.0f;    // 0..1

  anyActive = p > 0.001f || d > 0.001f;

  if (!anyActive)
    return;

  // --- Presence: 1st-order high-shelf, gain 0 -> presMaxGainDb, corner
  // sweeps presCornerHi -> presCornerLo as the control rises.
  {
    const float freq = presCornerHi + (presCornerLo - presCornerHi) * p;
    const float gainDb = presMaxGainDb * p;
    amphead::makeRbj(amphead::RbjType::HighShelf, freq, gainDb, kShelfQ, sampleRate, presShelf);
  }

  // --- Depth: wide low-shelf + resonant bell + gentle low roll-off.
  {
    // Resonant bell around the circuit's center frequency.
    const float bellGainDb = densMaxGainDb * d;
    amphead::makeRbj(amphead::RbjType::Bell, densCenter, bellGainDb, densQ, sampleRate, densBell);

    // Wide low-shelf: upper shoulder sweeps densShoulderLo -> densShoulderHi.
    const float shoulder = densShoulderLo + (densShoulderHi - densShoulderLo) * d;
    const float shelfGainDb = (densMaxGainDb * kDensShelfScale) * d;
    amphead::makeRbj(amphead::RbjType::LowShelf, shoulder, shelfGainDb, 0.5f, sampleRate, densShelf);

    // Gentle fixed 45 Hz Q0.707 sub-bass roll-off, engaged by DENSITY ALONE:
    // presence-only settings must not drag a high-pass into the low path. The
    // RBJ LowCut branch takes no gain term, so an old depth-scaled rollGainDb
    // was silently dropped and the HPF ran at a fixed slope regardless; the
    // fixed filter is the documented intent, so only the gate was wrong.
    if (d > 0.001f)
      amphead::makeRbj(amphead::RbjType::LowCut, kLowRollOffHz, 0.0, 0.707f, sampleRate, lowRoll);
    else
      lowRoll = amphead::Biquad{};  // identity: no roll-off without density
  }
}

void AmpHeadPowerTone::process(juce::AudioBuffer<float>& buffer) {
  const int n = buffer.getNumSamples();
  const int channels = juce::jmin(buffer.getNumChannels(), 2);
  for (int ch = 0; ch < channels; ++ch) {
    float* data = buffer.getWritePointer(ch);
    for (int i = 0; i < n; ++i) {
      float x = data[i];
      x = presShelf.processSample(x, ch);
      x = densBell.processSample(x, ch);
      x = densShelf.processSample(x, ch);
      x = lowRoll.processSample(x, ch);
      data[i] = x;
    }
  }
}

juce::ValueTree AmpHeadPowerTone::toValueTree() const {
  juce::ValueTree tree("AmpHeadPowerTone");
  tree.setProperty("presence", static_cast<double>(presence), nullptr);
  tree.setProperty("density", static_cast<double>(density), nullptr);
  return tree;
}

void AmpHeadPowerTone::restoreFromValueTree(const juce::ValueTree& tree) {
  if (tree.isValid()) {
    presence = static_cast<float>(tree.getProperty("presence", 0.0));
    density = static_cast<float>(tree.getProperty("density", 0.0));
  }
  update();
}
