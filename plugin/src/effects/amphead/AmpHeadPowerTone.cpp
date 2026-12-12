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
  // Per-sample lerp factor for a ~5 ms coefficient-smoothing time constant
  // (anti-pop; see the *Tgt members). Sample-rate independent.
  coefLerp = 1.0f - static_cast<float>(std::exp(-1.0 / (0.005 * sampleRate)));
  update();
  // Snap the live coefficients to their targets (no ramp from a stale state on
  // (re)prepare — the smoothing is only for live parameter moves).
  presShelf = presShelfTgt;
  densBell = densBellTgt;
  densShelf = densShelfTgt;
  lowRoll = lowRollTgt;
  // Reset the TDF2 delay lines: stale z-state from a previous chain position
  // (different circuit/knobs) would otherwise leak into the freshly prepared
  // module's first samples (same contract as AmpHeadInputFilter/ToneStack).
  presShelf.resetState();
  densBell.resetState();
  densShelf.resetState();
  lowRoll.resetState();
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
  // BIPOLAR law around noon (knob 5, spec spc-1796756051529-13710):
  //   5 = flat (identity biquads, exact passthrough)
  //   <5 = cut (negative shelf/bell gains, scaled by (5-p)/5)
  //   >5 = boost (positive gains, scaled by (p-5)/5 up to the archetype's
  //         ~6-8.5 dB range). Density is the low-frequency mirror of Presence.
  // The corner/shoulder sweeps keep their old full-travel character; only the
  // gain law changed from unipolar (0 = off) to bipolar (5 = flat).
  const float ps = (presence - 5.0f) / 5.0f;  // -1 (full cut) .. +1 (full boost)
  const float ds = (density - 5.0f) / 5.0f;

  const bool presOn = std::abs(ps) > 0.001f;
  const bool densOn = std::abs(ds) > 0.001f;
  anyActive = presOn || densOn;

  // --- Presence: 1st-order high-shelf, gain 0 at noon, +/- presMaxGainDb at
  // the travel ends; corner sweeps presCornerHi -> presCornerLo as the
  // control rises.
  if (!presOn) {
    presShelfTgt = amphead::Biquad{};  // identity: flat at noon
  } else {
    const float freq =
        presCornerHi + (presCornerLo - presCornerHi) * (presence / 10.0f);
    const float gainDb = presMaxGainDb * ps;
    amphead::makeRbj(amphead::RbjType::HighShelf, freq, gainDb, kShelfQ,
                     sampleRate, presShelfTgt);
  }

  // --- Density: wide low-shelf + resonant bell (the low-frequency mirror of
  // Presence) + gentle low roll-off on the boost side only.
  if (!densOn) {
    densBellTgt = amphead::Biquad{};   // identity: flat at noon
    densShelfTgt = amphead::Biquad{};
  } else {
    // Resonant bell around the circuit's center frequency.
    const float bellGainDb = densMaxGainDb * ds;
    amphead::makeRbj(amphead::RbjType::Bell, densCenter, bellGainDb, densQ,
                     sampleRate, densBellTgt);

    // Wide low-shelf: upper shoulder sweeps densShoulderLo -> densShoulderHi.
    const float shoulder =
        densShoulderLo + (densShoulderHi - densShoulderLo) * (density / 10.0f);
    const float shelfGainDb = (densMaxGainDb * kDensShelfScale) * ds;
    amphead::makeRbj(amphead::RbjType::LowShelf, shoulder, shelfGainDb, 0.5f,
                     sampleRate, densShelfTgt);
  }

  // Gentle fixed 45 Hz Q0.707 sub-bass roll-off, engaged by DENSITY ALONE and
  // ONLY on the BOOST side (density above noon): presence never drags a
  // high-pass into the low path, and density CUTS get no roll-off (a cut is
  // already less low end; adding an HPF on top would double-count). The RBJ
  // LowCut branch takes no gain term, so the roll-off is a fixed-slope filter.
  if (ds > 0.001f)
    amphead::makeRbj(amphead::RbjType::LowCut, kLowRollOffHz, 0.0, 0.707f,
                     sampleRate, lowRollTgt);
  else
    lowRollTgt = amphead::Biquad{};  // identity: no roll-off at/below noon or on cuts
}

void AmpHeadPowerTone::process(juce::AudioBuffer<float>& buffer) {
  const int n = buffer.getNumSamples();
  const int channels = juce::jmin(buffer.getNumChannels(), 2);
  for (int ch = 0; ch < channels; ++ch) {
    float* data = buffer.getWritePointer(ch);
    for (int i = 0; i < n; ++i) {
      // Smooth every stage's coefficients toward their targets (anti-pop;
      // ~5 ms lerp with an exact snap, same law as the tone-stack generic
      // path — see amphead::lerpCoefs for why the snap is load-bearing).
      amphead::lerpCoefs(presShelf, presShelfTgt, coefLerp, amphead::kCoefSnapEps);
      amphead::lerpCoefs(densBell, densBellTgt, coefLerp, amphead::kCoefSnapEps);
      amphead::lerpCoefs(densShelf, densShelfTgt, coefLerp, amphead::kCoefSnapEps);
      amphead::lerpCoefs(lowRoll, lowRollTgt, coefLerp, amphead::kCoefSnapEps);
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
  // Defaults are noon (5.0): under the bipolar law a missing property must
  // mean FLAT, not a full cut (legacy presets written before the re-centering
  // carry no presence/density properties).
  presence = 5.0f;
  density = 5.0f;
  if (tree.isValid()) {
    // Audit W2-5: hostile/corrupt-preset guard -- setPresence/setDensity clamp
    // [0,10]; restore used to write the fields RAW. Accept only finite values
    // inside the legal range; anything else falls back to the missing-key
    // default above (noon = FLAT under the bipolar law).
    const auto clampV = [](float v) noexcept {
      return std::isfinite(v) ? juce::jlimit(0.0f, 10.0f, v) : 5.0f;
    };
    presence = clampV(static_cast<float>(tree.getProperty("presence", 5.0)));
    density = clampV(static_cast<float>(tree.getProperty("density", 5.0)));
  }
  update();
  // Preset load snaps the live coefficients to their targets (the smoothing
  // is only for live knob moves) and zeroes the delay lines, so a restored
  // block renders identically to a freshly prepared one.
  presShelf = presShelfTgt;
  densBell = densBellTgt;
  densShelf = densShelfTgt;
  lowRoll = lowRollTgt;
  presShelf.resetState();
  densBell.resetState();
  densShelf.resetState();
  lowRoll.resetState();
}
