#include "RackReverb.h"

#include <algorithm>
#include <cmath>

// The six fixed mode presets. Values: preDelayMs, hfDampHz, numCombs,
// feedback, allpassFeedback, earlyPattern, earlyLevel, lateLevel, baseDelayMs,
// baseDelayScale (tone3000: per-mode base-delay multiplier, internal),
// dark, hp (the last two are 0..1 per-mode targets for the dark/hp curves),
// fdnLevel (tone3000: 64-line FDN diffusion mix; Cathedral 0.70, rest 0),
// shimmerLevel (tone3000: detuning shimmer-tail mix; Ambient 0.50, rest 0).
// The last four are internal per-mode values, NOT knobs.
static const RackReverb::Mode MODES[RackReverb::kNumModes] = {
    // 0 Room (tone3000: pre 5 ms so the image taps land 6.2-11.3 ms after the
    // dry hit; earlyPattern is ignored -- earlyStyle 1 routes to image taps)
    {5.0f, 7500.0f, 4, 0.62f, 0.64f, 0, 0.26f, 0.33f, 7.0f, 1.0f, 0.01667f, 0.05f, 0.0f, 0.0f, 0.0f, 0.0f},
    // 1 Plate (tone3000: dense metallic -- size 1.0 = 12 combs at
    // 40 ms * 0.15 = 6 ms base, flat 9.5 kHz damping, heavy diffusion,
    // no discrete early)
    {0.0f, 9500.0f, 12, 0.765f, 0.82f, 1, 0.05f, 0.65f, 6.0f, 0.15f, 0.01667f, 0.03f, 0.0f, 0.0f, 0.0f, 0.0f},
    // 2 Chamber (renamed from Hall: the generic ReVerb effect is being
    // deprecated, releasing the "Hall" name for the new modulated-tank mode)
    // batch 3d: dark 0.16667->0.01667 (7.0k->6.1k, to the 6 kHz hiss floor) --
    // 3c showed the tail bright above ~4 kHz vs all 4 beds (8k up to +13.3 dB,
    // 4k +4..+9 dB); more output-LPF damping closes the upper-mid/treble gap.
    {25.0f, 7500.0f, 10, 0.82f, 0.72f, 2, 0.22f, 0.39f, 18.0f, 1.0f, 0.01667f, 0.15f, 0.0f, 0.0f, 0.0f, 0.0f},
    // 3 Cathedral (tone3000: 64-line FDN diffusion stage at 0.70)
    // batch 3d: dark 0.25->0.16667 (7.5k->7.0k) -- proxy beds read us bright
    // 4-8 kHz (8k +14.1 dB / 4k +5.6 dB vs Old 33); one step of extra damping.
    // (the 250-500 Hz low-mid dip is a comb-structure feature, not LPF-addressable)
    {36.5f, 7000.0f, 10, 0.91f, 0.75f, 3, 0.15f, 0.66f, 25.0f, 1.0f, 0.16667f, 0.22f, 0.70f, 0.0f, 0.0f, 0.0f},
    // 4 Ambient (tone3000: detuning shimmer tail at 0.50)
    // batch 3d: dark 0.33333->0.25 (8.0k->7.5k) -- 3c's 16 kHz deficit is a
    // 24 kHz-engine artifact (excluded); the real residual is a hot 4-8 kHz
    // shelf (4k +3.3 dB avg), so a little more damping trims the upper-mid.
    {65.0f, 9500.0f, 12, 0.91f, 0.78f, 4, 0.20f, 0.60f, 32.0f, 1.0f, 0.25f, 0.30f, 0.0f, 0.50f, 0.0f, 0.0f},
    // 5 Hall (tone3000: the modulated Dattorro figure-eight tank at 0.70,
    // blended with the comb body -- Hall = combs + tank)
    {25.0f, 7500.0f, 10, 0.82f, 0.72f, 2, 0.22f, 0.39f, 18.0f, 1.0f, 0.16667f, 0.15f, 0.0f, 0.0f, 0.70f, 0.0f},
    // 6 Spring (tone3000: 80s digital-spring reverb stage at 1.0; the comb
    // body is off via numCombs=0, no early reflections -- the spring is the
    // entire body. The spring stage takes monoIn and adds its output to the
    // late sum at springLevel, like the Hall tank.)
    {0.0f, 7500.0f, 0, 0.0f, 0.0f, 0, 0.0f, 1.0f, 5.0f, 1.0f, 0.01667f, 0.05f, 0.0f, 0.0f, 0.0f, 1.0f},
};

const RackReverb::Mode& RackReverb::presetTable(int mode) {
  return MODES[juce::jlimit(0, kNumModes - 1, mode)];
}

// The 0..1 re-seed values a mode's preset inverts to on the nine continuous
// fields (exact inverses of the setParams() mappings; the size field encodes
// baseDelayMs -- the comb count follows 4..12 from the same 0..1 value).
// dark/hp are simple linear maps, so the preset's stored 0..1 values are
// used directly (no inverse needed).
RackReverb::Preset9 RackReverb::presetForMode(int mode) {
  const Mode& m = presetTable(mode);
  Preset9 p;
  p.decay = (m.feedback - kMinDecayFb) / (kMaxDecayFb - kMinDecayFb);
  p.damp = (m.hfDampHz - kMinDampHz) / (kMaxDampHz - kMinDampHz);
  p.pre = m.preDelayMs / kMaxPreMs;
  p.diffuse = (m.allpassFeedback - kMinDiffuseFb) / (kMaxDiffuseFb - kMinDiffuseFb);
  p.early = m.earlyLevel;
  p.late = m.lateLevel;
  // tone3000: the knob's size maps to (5 + 35*size) * baseDelayScale, so the
  // inverse divides the preset's base delay by the mode's scale first.
  p.size = (m.baseDelayMs / m.baseDelayScale - kMinBaseDelayMs)
      / (kMaxBaseDelayMs - kMinBaseDelayMs);
  p.dark = m.dark;
  p.hp = m.hp;
  return p;
}

bool RackReverb::modeChanged(const Params& a, const Params& b) {
  return a.mode != b.mode;
}

// The vendored ReverbBuffer sizes its host-rate temp buffers to a fixed
// maxHost = 8192 (reverbbuffer.cpp) and clamps every processStereo() call to
// that. We must never feed it more than this many frames in one call, so
// process() chunks the block into pieces of this size.
static constexpr int kMaxEngineBlock = 8192;

const char* RackReverb::modeName(int mode) {
  switch (mode) {
    case 1:
      return "Plate";
    case 2:
      return "Chamber";
    case 3:
      return "Cathedral";
    case 4:
      return "Ambient";
    case 5:
      return "Hall";
    case 6:
      return "Spring";
    default:
      return "Room";
  }
}

void RackReverb::prepare(double sampleRate) {
  prepared_ = false;
  // The DSP resamples internally to its 24 kHz core (48 kHz in rate48 mode),
  // so it accepts the host (chain) rate directly; the 48 kHz chain domain
  // sits well inside the 22.05–192 kHz window the engine supports.
  const double sr = juce::jlimit(22050.0, 192000.0, sampleRate);
  // maxDecaySeconds = 10 matches the original VST3: the longest programs
  // (Cathedral / Ambient, feedback 0.91) need a generous tail.
  reverb_.prepare(sr, 10.0f);
  reverb_.reset();
  prepared_ = true;
  setParams(params_);
}

void RackReverb::reset() {
  if (prepared_)
    reverb_.reset();
}

void RackReverb::remapFromFields(const Params& p) {
  feedback_ = static_cast<float>(
      kMinDecayFb + (kMaxDecayFb - kMinDecayFb) * p.decay);
  hfDampHz_ = static_cast<float>(
      kMinDampHz + (kMaxDampHz - kMinDampHz) * p.damp);
  preDelayMs_ = static_cast<float>(kMaxPreMs * p.pre);
  allpassFeedback_ = static_cast<float>(
      kMinDiffuseFb + (kMaxDiffuseFb - kMinDiffuseFb) * p.diffuse);
  earlyLevel_ = static_cast<float>(p.early);
  lateLevel_ = static_cast<float>(p.late);
  // tone3000: the mode's baseDelayScale multiplies the size-mapped base delay
  // (Plate: 0.15 -- 12 combs at 6 ms; every other mode: 1.0).
  baseDelayMs_ = static_cast<float>(
      (kMinBaseDelayMs + (kMaxBaseDelayMs - kMinBaseDelayMs) * p.size)
      * presetTable(lastMode_).baseDelayScale);
  dark_ = static_cast<float>(p.dark);
  hp_ = static_cast<float>(p.hp);
  numCombs_ = juce::jlimit(kMinCombs, kMaxCombs,
      kMinCombs + static_cast<int>(std::lround((kMaxCombs - kMinCombs) * p.size)));
}

void RackReverb::loadPreset(int mode) {
  const Mode& m = presetTable(mode);
  preDelayMs_ = m.preDelayMs;
  hfDampHz_ = m.hfDampHz;
  numCombs_ = m.numCombs;
  feedback_ = m.feedback;
  allpassFeedback_ = m.allpassFeedback;
  earlyPattern_ = m.earlyPattern;
  // tone3000: Room runs the discrete image-source taps; every other mode
  // keeps the legacy earlyPattern burst (earlyStyle 0 = bit-identical path).
  earlyStyle_ = (mode == 0) ? 1 : 0;
  earlyLevel_ = m.earlyLevel;
  lateLevel_ = m.lateLevel;
  baseDelayMs_ = m.baseDelayMs;
  dark_ = m.dark;
  hp_ = m.hp;
  // tone3000: per-mode stage levels (internal, not knobs; 0 = off).
  fdnLevel_ = m.fdnLevel;
  shimmerLevel_ = m.shimmerLevel;
  hallTankLevel_ = m.hallTankLevel;
  springLevel_ = m.springLevel;
  presetFields_ = presetForMode(mode);
  presetActive_ = true;
}

bool RackReverb::fieldsAtPreset(const Params& p) const {
  const Preset9& f = presetFields_;
  constexpr double kEps = 1e-6;
  return std::fabs(p.decay - f.decay) <= kEps &&
         std::fabs(p.damp - f.damp) <= kEps &&
         std::fabs(p.pre - f.pre) <= kEps &&
         std::fabs(p.diffuse - f.diffuse) <= kEps &&
         std::fabs(p.early - f.early) <= kEps &&
         std::fabs(p.late - f.late) <= kEps &&
         std::fabs(p.size - f.size) <= kEps &&
         std::fabs(p.dark - f.dark) <= kEps &&
         std::fabs(p.hp - f.hp) <= kEps;
}

void RackReverb::setParams(const Params& in) {
  Params p = in;
  p.mode = juce::jlimit(0, kNumModes - 1, p.mode);
  p.decay = juce::jlimit(0.0, 1.0, p.decay);
  p.damp = juce::jlimit(0.0, 1.0, p.damp);
  p.pre = juce::jlimit(0.0, 1.0, p.pre);
  p.diffuse = juce::jlimit(0.0, 1.0, p.diffuse);
  p.early = juce::jlimit(0.0, 1.0, p.early);
  p.late = juce::jlimit(0.0, 1.0, p.late);
  p.size = juce::jlimit(0.0, 1.0, p.size);
  p.bits = juce::jlimit(0.0, 3.0, p.bits);
  p.noise = juce::jlimit(0.0, 1.0, p.noise);
  p.dark = juce::jlimit(0.0, 1.0, p.dark);
  p.hp = juce::jlimit(0.0, 1.0, p.hp);
  p.drive = juce::jlimit(0.0, 1.0, p.drive);
  p.width = juce::jlimit(0.0, 1.0, p.width);
  p.rate48 = juce::jlimit(0.0, 1.0, p.rate48);
  p.modRate = juce::jlimit(0.01, 1.0, p.modRate);
  p.modDepth = juce::jlimit(0.0, 1.0, p.modDepth);
  p.hifi = (p.hifi >= 0.5) ? 1.0 : 0.0;
  // The Hifi latch: on an actual 0<->1 flip, re-seed the four fidelity params
  // to the hifi preset (rate48/bits/noise/hp). 1 = 48 kHz / 24-bit / clean /
  // 20 Hz; 0 = 24 kHz / 12-bit / 80 Hz vintage floor. After the latch the
  // knobs stay free: a no-op toggle (hifi unchanged) leaves them alone, and a
  // later manual knob move (hifi unchanged) is not overridden. The reseed
  // writes into the local p so params_ and the engine both see the hifi values
  // (the UI mirrors this on the block fields, mirroring openModeMenu's mode
  // re-seed push).
  if (p.hifi != lastHifi_) {
    if (p.hifi >= 0.5) {
      p.rate48 = 1.0;  // 48 kHz internal
      p.bits = 3.0;    // 24-bit detent
      p.noise = 0.0;   // clean floor
      p.hp = 0.0;      // 20 Hz
    } else {
      p.rate48 = 0.0;  // 24 kHz internal
      p.bits = 1.0;    // 12-bit detent
      p.noise = 0.0;   // clean floor
      p.hp = 0.125;    // 80 Hz vintage floor
    }
    lastHifi_ = p.hifi;
  }
  params_ = p;
  // Mode-as-preset-loader: a mode change re-seeds the nine mapped DSP
  // values with the EXACT preset table numbers. While the fields sit at the
  // preset's re-seed positions the exact values stay in force; the first
  // knob move switches to field-driven values. The engine glides the
  // continuous values toward their targets (see processStereo's morph), so
  // a mode change morphs instead of clicking.
  if (p.mode != lastMode_) {
    lastMode_ = p.mode;
    loadPreset(p.mode);
  }
  if (!presetActive_ || !fieldsAtPreset(p)) {
    remapFromFields(p);
    presetActive_ = false;
  }
  // Character controls (all bit-identity at the defaults).
  const int bitIndex = static_cast<int>(std::lround(p.bits));  // 0/1/2/3 -> 8/12/16/24
  reverb_.setBitDepth(bitIndex);
  reverb_.setNoise(p.noise);
  // The 48k button switches the internal line rate. On an actual 24k<->48k
  // flip, setInternalRate re-arms the anti-alias filters at the new rate's
  // cutoff AND clears the comb/allpass/pre-delay state; a no-op switch leaves
  // the engine untouched.
  const double newRate = (p.rate48 >= 0.5) ? 48000.0 : 24000.0;
  if (newRate != internalRate_) {
    internalRate_ = newRate;
    reverb_.setInternalRate(newRate);
  }
  // Output filters + in-loop low-end damping (6..12 kHz LP / 20..500 Hz HP;
  // the effective dark_/hp_ are mode re-seedable, defaults land on the
  // stock 7.0 kHz / 80 Hz). The in-loop 1-pole HP runs at the SAME cutoff as
  // the post HP; the engine carries the ~20 Hz DC floor itself.
  const double lpHz = kMinDarkHz + (kMaxDarkHz - kMinDarkHz) * dark_;
  const double hpHz = kMinHpHz + (kMaxHpHz - kMinHpHz) * hp_;
  reverb_.setOutputFilters(hpHz, lpHz);
  inLoopHpA_ = static_cast<float>(
      1.0 - std::exp(-2.0 * 3.14159265358979323846 * hpHz / internalRate_));
  // tone3000: per-comb-count wet trim (8-comb reference level) so the
  // output level stays roughly constant across the 4..12 comb range.
  wetTrim_ = (numCombs_ > 0)
      ? static_cast<float>(std::sqrt(8.0 / static_cast<double>(numCombs_)))
      : 1.0f;
  // Drive: +0..+12 dB (0 dB at 0), applied before the anti-alias stage.
  reverb_.setDrive(static_cast<float>(std::pow(10.0, 0.6 * p.drive)));
  // Sine-LFO comb read-tap wobble. modDepth = 0 keeps the engine
  // bit-identical (the modulation term is skipped entirely).
  reverb_.setCombModulation(p.modRate, p.modDepth);
}

void RackReverb::process(juce::AudioBuffer<float>& buffer) {
  const int numChannels = buffer.getNumChannels();
  const int numSamples = buffer.getNumSamples();
  if (!prepared_ || numSamples <= 0)
    return;

  // The vendored engine clamps each processStereo() call to its maxHost = 8192
  // (reverbbuffer.cpp sizes tempDownL/R to 8192 and std::min's numSamples
  // against it), so a single call on a longer buffer would leave the tail
  // unwet (silence). The chain can hand us blocks up to 65536 frames (base
  // 8192 x oversample 8), so we chunk into <= kMaxEngineBlock-frame pieces and
  // process each one. The engine is stateful (delay lines / combs persist
  // across calls), so chunking is sample-identical to one long call and keeps
  // the vendored files untouched.
  if (wetScratch_.getNumChannels() < 2 || wetScratch_.getNumSamples() < kMaxEngineBlock)
    wetScratch_.setSize(2, kMaxEngineBlock, false, false, true);

  float* inLBase = buffer.getWritePointer(0);
  float* inRBase = (numChannels > 1) ? buffer.getWritePointer(1) : inLBase;
  float* outL = wetScratch_.getWritePointer(0);
  float* outR = wetScratch_.getWritePointer(1);

  for (int offset = 0; offset < numSamples; offset += kMaxEngineBlock) {
    const int n = juce::jmin(kMaxEngineBlock, numSamples - offset);
    // Mono duplication is per chunk: a mono buffer feeds L into both inputs.
    reverb_.processStereo(
        inLBase + offset, outL,
        (numChannels > 1) ? inRBase + offset : inLBase + offset, outR, n,
        preDelayMs_, hfDampHz_, numCombs_, feedback_, allpassFeedback_,
        earlyPattern_, earlyStyle_, earlyLevel_, lateLevel_, baseDelayMs_,
        inLoopHpA_, wetTrim_, fdnLevel_, shimmerLevel_, hallTankLevel_,
        springLevel_);
    // Stereo WIDTH of the wet (M/S fold, mirrors RackDelay.cpp): width=1
    // passes the stereo image through unchanged (the default; the guard keeps
    // it bit-identical), width=0 collapses to the mono mid on both channels.
    const float w = static_cast<float>(params_.width);
    if (w != 1.0f) {
      for (int i = 0; i < n; ++i) {
        const float l = outL[i], r = outR[i];
        const float m = 0.5f * (l + r);
        const float s = 0.5f * (l - r);
        outL[i] = m + w * s;
        outR[i] = m - w * s;
      }
    }
    // Wet-replace this chunk in place (mirrors RetroReverb); the chain's Mix
    // handles the dry/wet blend.
    buffer.copyFrom(0, offset, wetScratch_, 0, 0, n);
    if (numChannels > 1)
      buffer.copyFrom(1, offset, wetScratch_, 1, 0, n);
  }
}

int RackReverb::latencySamples() const { return 0; }
