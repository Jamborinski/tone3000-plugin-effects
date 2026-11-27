// See StudioReverb.h. The 24 voices, in mode order, are the factory voice
// list from the engine's voicing tables (PresetCalibration.hpp
// factoryVoices()); setParams() installs a voice change by pushing the
// voice's factory row through the same plain/host/dsp range math the DAF
// path uses, then overlays the 11 knob values.

#include "effects/studioreverb/StudioReverb.h"
#include "PresetCalibration.hpp"  // srverb::factoryVoices / collectVoiceParameters

#include <algorithm>
#include <cmath>

namespace {
// Mode -> voice name, in the order of srverb::factoryVoices() (the 20 shared
// factory rows with their own-engine reassignments, then the 4 nonlinear
// burst voices). Kept as names so a voice table change in the engine updates
// both sides of the mapping. Display names only: the factory rows' preset
// keys stay as the engine spells them (index 2 is the "Drum Plate" row).
constexpr char kVoiceNames[24][24] = {
    "Plate",               "Vintage Plate",     "Dark Plate",          "Gold Plate",
    "Surf '63 Spring",     "Bright Hall",         "Hall",              "Cathedral",
    "78 Digital",            "79 Chamber",          "Large Chamber",       "Small Room",
    "Medium Room",         "Live Room",           "Tiled Room",          "Ambience",
    "80s Gated",           "Reverse Taps",        "Black Hole",          "Deep Blue Day",
    "Nonlinear Small",     "Nonlinear Medium",    "Nonlinear Large",     "Nonlinear Huge",
};
static_assert(std::size(kVoiceNames) == 24);

// Space-size tuning per space mode (0 = Tight, 1 = Normal, the default,
// 2 = Lush). Lush is the legacy voicing, bit-identical: the same
// predelay/decay maxima the param table carries and no scaling. Normal and
// Tight retune the spatial set for a guitar: shorter decay tail, tighter
// pre-delay, damped wet share / size / diffusion (Normal one step lazier
// than Tight).
struct SpaceTuning {
  float preMax;       // predelay range max (ms)
  float decayMax;     // decay range max (s)
  float mixScale;     // block wet share scale (applied at the house mix)
  float sizeScale;    // size knob scale
  float diffuseScale; // diffusion knob scale
};
constexpr SpaceTuning kTightSpace  = {60.0f, 10.0f, 0.80f, 0.70f, 0.75f};
constexpr SpaceTuning kNormalSpace = {80.0f, 12.0f, 0.85f, 0.78f, 0.82f};
constexpr SpaceTuning kLushSpace   = {250.0f, 30.0f, 1.0f, 1.0f, 1.0f};
}  // namespace

const char* StudioReverb::modeName(int index) {
  if (index < 0) index = 0;
  if (index < kNumModes) return kVoiceNames[index];
  return kVoiceNames[kNumModes - 1];
}

void StudioReverb::prepare(double sampleRate) {
  sampleRate_ = sampleRate;
  core_.prepare(sampleRate, 8192);
  prepared_ = true;
}

void StudioReverb::reset() {
  core_.reset();
  if (sampleRate_ > 0.0) core_.prepare(sampleRate_, 8192);
  // Per-lane Haas ring: no stale offset history may leak into the first pass.
  for (int i = 0; i < 64; ++i) laneBuf_[i] = 0.0f;
  lanePos_ = 0;
}

void StudioReverb::setParams(const Params& params) {
  Params p = params;
  p.mode = std::clamp(p.mode, 0, kNumModes - 1);

  // Per-lane Haas offset (1ch / stereo-chain width, the BBD law): 0 at
  // width=0, kMaxHaasSamples at width=1. The L lane reads the wet δ samples
  // earlier (the R lane reads the current wet), so the two 1-ch lanes
  // genuinely differ.
  laneOff_ = static_cast<int>(kMaxHaasSamples * p.width);

  // Knob 0..1 -> engine dsp value, the host chain: the block's 0..1 knobs ARE
  // the host coordinate (skewed params expose a normalised 0..1, un-skewed
  // ones turn in their 0..1 plain range), and dspFromHost applies the two cv
  // round trips the JUCE path does (the snap lives inside cvFrom01). No
  // rangeFrom01 pre-conversion: that double conversion pushed the physical
  // value into dspFromHost, which clamped it to the range max for skewed
  // params and pinned decay/predelay across most of the knob.
  // The space mode retunes only the predelay/decay range maxima (Tight caps
  // them at 60 ms / 10 s, Normal at 80 ms / 12 s); Lush keeps the table maxima.
  const int space = static_cast<int>(std::clamp(std::round(p.space), 0.0, 2.0));
  const SpaceTuning& spaceTuning = (space == 0) ? kTightSpace
                          : (space == 2) ? kLushSpace : kNormalSpace;
  auto setKnob = [&](srverb::ParamId id, double v01) {
    srverb::ParamDesc d = srverb::paramDesc(id);
    if (id == srverb::Predelay)
      d.max = spaceTuning.preMax;
    else if (id == srverb::Decay)
      d.max = spaceTuning.decayMax;
    const int index = srverb::paramIndexForId(d.id);
    core_.setParameter(index, srverb::dspFromHost(d, static_cast<float>(std::clamp(v01, 0.0, 1.0))));
  };

  if (p.mode != lastMode_) {
    // A voice change: install the factory row first (every parameter the
    // voice ships with, in the order the DAF recall path emits it), then the
    // voicing (engine config + patch + damping card + early field), then the
    // knobs on top.
    const auto& voices = srverb::factoryVoices();
    const auto& voice = voices[static_cast<size_t>(p.mode)];
    srverb::collectVoiceParameters(voice, [&](const char* id, float plain) {
      const srverb::ParamDesc& d = srverb::paramDesc(srverb::paramIndexForId(id));
      core_.setParameter(srverb::paramIndexForId(id), srverb::dspFromHost(d, srverb::plainToHost(d, plain)));
    });
    core_.applyVoiceConfig(voice);
    lastMode_ = p.mode;
  }

  setKnob(srverb::Decay, p.decay);
  setKnob(srverb::Predelay, p.pre);
  setKnob(srverb::Size, p.size * spaceTuning.sizeScale);
  setKnob(srverb::Diffusion, p.diffusion * spaceTuning.diffuseScale);
  setKnob(srverb::LoCut, p.loCut);
  setKnob(srverb::HiCut, p.hiCut);
  setKnob(srverb::Tone, p.tone);
  setKnob(srverb::Width, p.width);
  setKnob(srverb::ModRate, p.modRate);
  setKnob(srverb::ModDepth, p.modDepth);
  setKnob(srverb::Duck, p.duck);
  setKnob(srverb::Mix, 1.0);  // the block's house Mix does the dry/wet blend

  params_ = p;
}

void StudioReverb::setLane(int lane) { lane_ = (lane > 0) ? 1 : 0; }

float StudioReverb::mixScale() const {
  const int space = static_cast<int>(std::clamp(std::round(params_.space), 0.0, 2.0));
  return (space == 0) ? kTightSpace.mixScale
       : (space == 2) ? kLushSpace.mixScale : kNormalSpace.mixScale;
}

void StudioReverb::process(juce::AudioBuffer<float>& buffer) {
  const int numChannels = buffer.getNumChannels();
  const int numSamples = buffer.getNumSamples();
  if (!prepared_ || numSamples <= 0 || numChannels <= 0) return;

  float* ch0 = buffer.getWritePointer(0);
  float* ch1 = numChannels > 1 ? buffer.getWritePointer(1) : nullptr;

  // The core processes stereo in place and mixes dry/wet internally; a 1ch
  // buffer is promoted to stereo internally and read back on channel 0.
  if (numChannels > 1) {
    const float* in[2] = { ch0, ch1 };
    float* out[2] = { ch0, ch1 };
    core_.processBlock(in, out, 2, numSamples);
  } else {
    const float* in[1] = { ch0 };
    float* out[1] = { ch0 };
    core_.processBlock(in, out, 1, numSamples);
  }

  for (int s = 0; s < numSamples; ++s) {
    float outLeft = std::clamp(ch0[s], -1.0f, 1.0f);
    // Per-lane Haas offset (1ch / stereo-chain width, the BBD law): the L
    // lane reads the wet δ samples earlier (the ring holds PAST wet; strictly
    // causal, no look-ahead), the R lane reads the current wet, so the two
    // 1-ch lane instances produce genuinely different L/R. δ =
    // kMaxHaasSamples * width (0 at width 0 → L == R). Inert on 2ch buffers
    // and at width 0 (laneOff_ == 0).
    if (numChannels == 1 && laneOff_ > 0) {
      const float cur = outLeft;
      if (lane_ == 0)
        outLeft = laneBuf_[(lanePos_ + 64u - static_cast<uint32_t>(laneOff_)) & 63u];
      laneBuf_[lanePos_ & 63u] = cur;
      lanePos_ = (lanePos_ + 1u) & 63u;
    }
    ch0[s] = outLeft;
    if (ch1 != nullptr) ch1[s] = std::clamp(ch1[s], -1.0f, 1.0f);
  }
}
