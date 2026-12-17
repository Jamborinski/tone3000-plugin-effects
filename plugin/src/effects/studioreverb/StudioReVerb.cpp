// See StudioReverb.h. The 25 voices, in mode order, are the factory voice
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
// factory rows with their own-engine reassignments, then the 5 own rows: the
// 4 nonlinear burst voices and the Reverse Swell gated-reverse voice).
// Hardcoded display array, deliberately decoupled from the
// factory-row keys: the renames in d9cf1c08/87fdd89b were display-only, and
// a rename in the engine's voice table does NOT propagate here — both sides
// must be edited together. The factory rows' preset keys stay as the engine
// spells them (index 2 is the "Drum Plate" row).
// Numeric-name provenance: "78 Digital" is the voice modelled from the 224,
// named for the unit's 1978 release year (the row's former display name was
// "Blade Runner 224", scrubbed in d9cf1c08). "79 Chamber"'s number predates
// the display-name cleanup; its provenance is undocumented.
// Mode 19's display name was renamed from "Deep Blue Day" (IP-scrub
// consistency with the d9cf1c08 Blade Runner scrub); the factory-row key
// "Deep Blue Day" is unchanged (save-compat).
constexpr char kVoiceNames[25][24] = {
    "Plate",               "Vintage Plate",     "Dark Plate",          "Gold Plate",
    "Surf '63 Spring",     "Bright Hall",         "Hall",              "Cathedral",
    "78 Digital",            "79 Chamber",          "Large Chamber",       "Small Room",
    "Medium Room",         "Live Room",           "Tiled Room",          "Ambience",
    "80s Gated",           "Reverse Taps",        "Black Hole",          "Afterglow",
    "Nonlinear Small",     "Nonlinear Medium",    "Nonlinear Large",     "Nonlinear Huge",
    "Reverse Swell",
};
static_assert(std::size(kVoiceNames) == 25);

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

void StudioReverb::prepare(double sampleRate, int maxBlockSize) {
  sampleRate_ = sampleRate;
  maxBlockSize_ = maxBlockSize;
  core_.prepare(sampleRate, maxBlockSize);
  // Haas max scales with the prepared rate so the ~0.25 ms-per-side law holds
  // at any rate (kMaxHaasSamples is the 48 kHz reference); clamped to the
  // 64-slot ring — laneOff_ = maxHaasSamples_ * width must stay <= 63. At
  // 48 kHz this is exactly kMaxHaasSamples → bit-identical.
  maxHaasSamples_ = std::clamp(
      static_cast<int>(std::lround(kMaxHaasSamples * sampleRate / 48000.0)), 1, 63);
  // A rate change without a following setParams would leave laneOff_ at the
  // old rate's scale; rescale it from the last applied (clamped) width. Gated
  // on lastMode_ >= 0 (setParams has run at least once) so the pre-params
  // window keeps today's laneOff_ = 0 → bit-identical.
  if (lastMode_ >= 0)
    laneOff_ = static_cast<int>(maxHaasSamples_ * params_.width);
  prepared_ = true;
}

void StudioReverb::reset() {
  core_.reset();
  if (sampleRate_ > 0.0) core_.prepare(sampleRate_, maxBlockSize_);
  // Per-lane Haas ring: no stale offset history may leak into the first pass.
  for (int i = 0; i < 64; ++i) laneBuf_[i] = 0.0f;
  lanePos_ = 0;
}

void StudioReverb::setParams(const Params& params) {
  Params p = params;
  // NaN gate: std::clamp/jlimit pass NaN through, so a non-finite value from
  // host automation or corrupt state would ride straight into
  // core_.setParameter and the feedback path. Any non-finite knob falls back
  // to the value this block last applied (params_ — the struct defaults on
  // the first call): the wrapper's edge of the engine's finiteFloat/
  // snapHostValue law ("a host value enters the plugin at the point",
  // ParamTables.hpp). mode is an int — NaN is impossible and the clamp below
  // covers its range.
  auto sane = [](double v, double fallback) { return std::isfinite(v) ? v : fallback; };
  p.decay     = sane (p.decay,     params_.decay);
  p.pre       = sane (p.pre,       params_.pre);
  p.size      = sane (p.size,      params_.size);
  p.diffusion = sane (p.diffusion, params_.diffusion);
  p.loCut     = sane (p.loCut,     params_.loCut);
  p.hiCut     = sane (p.hiCut,     params_.hiCut);
  p.tone      = sane (p.tone,      params_.tone);
  p.width     = sane (p.width,     params_.width);
  p.modRate   = sane (p.modRate,   params_.modRate);
  p.modDepth  = sane (p.modDepth,  params_.modDepth);
  p.duck      = sane (p.duck,      params_.duck);
  p.space     = sane (p.space,     params_.space);
  p.mode = std::clamp(p.mode, 0, kNumModes - 1);

  // Per-lane Haas offset (1ch / stereo-chain width, the BBD law): 0 at
  // width=0, maxHaasSamples_ at width=1. The L lane reads the wet δ samples
  // earlier (the R lane reads the current wet), so the two 1-ch lanes
  // genuinely differ. The width is clamped into the knob range here (setKnob
  // clamps again at push time) so the maxHaasSamples_ (<= 63) contract on
  // laneOff_ holds locally even for a caller handing in an out-of-range
  // width; in-range widths are the identity → bit-identical.
  p.width = std::clamp(p.width, 0.0, 1.0);
  laneOff_ = static_cast<int>(maxHaasSamples_ * p.width);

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

  // The burst voices (modes 20-23) anchor their Decay knob on the factory row
  // (NonLinBurstEngine::decaySecondsForKnob: noon = the row's own burst, the
  // ends the engine's honoured kMinKneeMs..kMaxDecaySeconds range — the same
  // CPU ceiling the old absolute clamp topped out at). The absolute overwrite
  // this replaced pinned every setting from kMaxDecaySeconds up onto one max
  // burst (a dead zone over most of the knob's travel) and collapsed the four
  // rows onto identical renders at defaults. The space selector's decay-range
  // retuning has no counterpart here: the engine's own endpoints define the
  // travel in every space mode, and the stored value is the table desc's plain
  // round trip (space-independent), not a knob-coordinate mapping.
  const FactoryPreset& voiceRow =
      srverb::factoryVoices()[static_cast<size_t>(p.mode)];
  if (voiceRow.algorithm == srverb::kNonLinAlgorithm)
    core_.setParameter(srverb::Decay,
                       srverb::dspFromPlain(srverb::paramDesc(srverb::Decay),
                                            srverb::NonLinBurstEngine::decaySecondsForKnob(
                                                static_cast<float>(p.decay), voiceRow.decay)));
  else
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
    // No output clamp (house convention: no per-block clamp — the engines
    // carry their internal safety clips, and factory gain trims such as
    // Vintage Gold Plate's +7.64 dB legitimately exceed ±1): the wet passes
    // through as the engine produces it.
    float outLeft = ch0[s];
    // Per-lane Haas offset (1ch / stereo-chain width, the BBD law): the L
    // lane reads the wet δ samples earlier (the ring holds PAST wet; strictly
    // causal, no look-ahead), the R lane reads the current wet, so the two
    // 1-ch lane instances produce genuinely different L/R. δ =
    // kMaxHaasSamples * width (0 at width 0 → L == R). The ring WRITE runs on
    // every 1ch sample (only the read is gated on laneOff_ > 0) so the ring
    // stays time-continuous: at width 0 it used to freeze, and raising width
    // later replayed the stale pre-bypass samples instead of the true
    // δ-earlier wet. Inert on 2ch buffers.
    if (numChannels == 1) {
      const float cur = outLeft;
      if (laneOff_ > 0 && lane_ == 0)
        outLeft = laneBuf_[(lanePos_ + 64u - static_cast<uint32_t>(laneOff_)) & 63u];
      laneBuf_[lanePos_ & 63u] = cur;
      lanePos_ = (lanePos_ + 1u) & 63u;
    }
    ch0[s] = outLeft;
  }
}
