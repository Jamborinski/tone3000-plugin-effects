#include "RackDelay.h"

#include <algorithm>
#include <cmath>

void RackDelay::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
  // Size the line for the 48 kHz x 3000 ms worst case (144000 samples/channel):
  // the 2x button pushes the delay to 3000 ms and the 48k button doubles the
  // line rate, so the buffers must hold both at once. Allocated ONCE here; a
  // 24k<->48k switch later never reallocates (see WetDelayBuffer::setInternalRate).
  buffer_.prepare(sampleRate_, 3000);
  internalRate_ = 24000.0;
  monoScratch_.assign(8196, 0.0f);
  monoZero_.assign(8196, 0.0f);
  setParams(params_);
  reset();
  prepared_ = true;
}

void RackDelay::reset() { buffer_.reset(); }

void RackDelay::setParamsFromState(const Params& params) {
  // NON-LATCHING restore (the RackReverb precedent, ProcessorState.cpp's
  // applyBlockSettings funnel): pre-sync the mode latch edge so the Smooth
  // entry preset does NOT re-fire on restore -- loading a saved Smooth state
  // adopts the saved fidelity values verbatim instead of re-seeding them.
  // The Vint latch itself is untouched: it keeps its existing behaviour on
  // every path, this one included.
  lastMode_ = juce::jlimit(0, kNumModes - 1, params.mode);
  setParams(params);
}

void RackDelay::setLane(int lane) { lane_ = (lane > 0) ? 1 : 0; }

void RackDelay::setParams(const Params& in) {
  Params p = in;
  p.time = juce::jlimit(0.0, 1.0, p.time);
  p.level1 = juce::jlimit(0.0, 1.0, p.level1);
  p.feedback = juce::jlimit(0.0, 1.0, p.feedback);
  p.drive = juce::jlimit(0.0, 1.0, p.drive);
  p.high = juce::jlimit(0.0, 1.0, p.high);
  p.dark = juce::jlimit(0.0, 1.0, p.dark);
  p.bits = juce::jlimit(0.0, 3.0, p.bits);
  p.width = juce::jlimit(0.0, 1.0, p.width);
  p.time2 = juce::jlimit(0.0, 1.0, p.time2);
  p.level2 = juce::jlimit(0.0, 1.0, p.level2);
  p.tap1 = juce::jlimit(0.0, 1.0, p.tap1);
  p.tap2 = juce::jlimit(0.0, 1.0, p.tap2);
  p.time3 = juce::jlimit(0.0, 1.0, p.time3);
  p.level3 = juce::jlimit(0.0, 1.0, p.level3);
  p.tap3 = juce::jlimit(0.0, 1.0, p.tap3);
  p.time2x = juce::jlimit(0.0, 1.0, p.time2x);
  p.rate48 = juce::jlimit(0.0, 1.0, p.rate48);
  p.modRate = juce::jlimit(0.01, 1.0, p.modRate);
  p.modDepth = juce::jlimit(0.0, 1.0, p.modDepth);
  p.noise = juce::jlimit(0.0, 1.0, p.noise);
  p.vint = (p.vint >= 0.5) ? 1.0 : 0.0;
  // The mode wave (2026-12): clamp the mode/PP ints on EVERY path (the save
  // contract: a missing/corrupt key can never reach the engine out of range),
  // then fire the ENTRY FIDELITY PRESET -- generalized from the Smooth-only
  // preset to EVERY mode (2026-12 user-tested tuning wave; the user
  // amendment): a LIVE transition into a mode (the lastMode_ latch edge;
  // setParamsFromState pre-syncs the edge so a restore never fires it, and a
  // same-mode reselect never fires it) re-seeds the fidelity set to that
  // mode's default. Vintage-seed modes (Standard/Tape/BBD/Grit) land on the
  // Vint latch's vintage side EXACTLY (vint=1 -> rate48=0/bits=1/high=1/3);
  // every other mode lands on the hi-fi set (vint=0 -> rate48=1/bits=3/
  // high=0). RackDelay::kModeEntersVintage is the single source of truth (the
  // ProcessorChain setter mirrors the same table). The seeds ARE the latch's
  // re-seed values, so the latch below syncs lastVint_ in the same pass with
  // no double-fire and the Vint button still works normally after an entry
  // preset (the ordering is load-bearing). NOISE IS NOT IN THE SET (the user
  // design ruling): the seed never touches it.
  p.pingPong = (p.pingPong >= 0.5) ? 1 : 0;
  p.mode = juce::jlimit(0, kNumModes - 1, p.mode);
  const bool modeChanged = (p.mode != lastMode_);
  if (modeChanged) {
    if (modeEntersVintage(p.mode)) {
      p.vint = 1.0;
      p.rate48 = 0.0;
      p.bits = 1.0;
      p.high = 1.0 / 3.0;
    } else {
      p.vint = 0.0;
      p.rate48 = 1.0;
      p.bits = 3.0;
      p.high = 0.0;
    }
  }
  lastMode_ = p.mode;
  // The Vint latch: on an actual 0<->1 flip, re-seed the three fidelity params
  // (rate48/bits/high). 1 = 24 kHz / 12-bit / 80 Hz vintage floor; 0 =
  // 48 kHz / 24-bit / 20 Hz hi-fi. After the latch the knobs stay
  // free: a no-op toggle (vint unchanged) leaves them alone, and a later
  // manual knob move (vint unchanged) is not overridden. The reseed writes
  // into the local p so params_ and the engine both see the latched values
  // (the UI mirrors this on the block fields). NOISE IS NOT IN THE SET (2026-12
  // user design ruling): it is solely a user-dialled control -- neither latch
  // direction ever touches it.
  if (p.vint != lastVint_) {
    if (p.vint >= 0.5) {
      p.rate48 = 0.0;  // 24 kHz internal
      p.bits = 1.0;    // 12-bit detent
      p.high = 1.0 / 3.0;  // 80 Hz vintage floor
    } else {
      p.rate48 = 1.0;  // 48 kHz internal
      p.bits = 3.0;    // 24-bit detent
      p.high = 0.0;    // 20 Hz
    }
    lastVint_ = p.vint;
  }
  params_ = p;
  // The 2x button doubles the effective delay (base 10-1500 ms -> 20-3000
  // ms); the knob keeps showing the BASE time.
  const bool doubled = p.time2x >= 0.5;
  int baseMs = static_cast<int>(
      std::lround(kMinTimeMs + (kMaxTimeMs - kMinTimeMs) * p.time));
  int baseMs2 = static_cast<int>(
      std::lround(kMinTimeMs + (kMaxTimeMs - kMinTimeMs) * p.time2));
  int baseMs3 = static_cast<int>(
      std::lround(kMinTimeMs + (kMaxTimeMs - kMinTimeMs) * p.time3));
  if (p.mode == kDrift) {
    // Drift detune fan (the mode's signature ensemble tilt): tap 2 up +0.4 %,
    // tap 3 down -0.7 %, applied to the BASE ms BEFORE the 2x doubling (the
    // knobs still show the base times). Integer-rounded so every non-Drift
    // mode's mapping stays bit-identical.
    baseMs2 = static_cast<int>(std::lround(baseMs2 * 1.004));
    baseMs3 = static_cast<int>(std::lround(baseMs3 * 0.993));
  }
  delayMs_ = doubled ? baseMs * 2 : baseMs;
  delayMs2_ = doubled ? baseMs2 * 2 : baseMs2;
  delayMs3_ = doubled ? baseMs3 * 2 : baseMs3;
  // The 48k button switches the internal line rate. On an actual 24k<->48k
  // flip, setInternalRate re-arms the anti-alias filters at the new rate's
  // cutoff AND clears the line (the stored samples are in different time
  // units); a no-op switch leaves the line untouched.
  const double newRate = (p.rate48 >= 0.5) ? 48000.0 : 24000.0;
  if (newRate != internalRate_) {
    internalRate_ = newRate;
    buffer_.setInternalRate(newRate);
  }
  // Feedback gain capped below 1 (0..0.95). At 0 the delay line writes the raw
  // downsampled input, so the default path is bit-identical to the no-feedback
  // original.
  const double fbGain = kMaxFeedbackGain * p.feedback;
  // Drive: +0..+12 dB (0 dB at 0), applied before the anti-alias stage. The
  // Grit mode adds its +6 dB makeup (kCrunchDriveMakeup) into the SAME law
  // (the ZOH line loses level and sparkle; every other mode is untouched).
  double driveGain = std::pow(10.0, 0.6 * p.drive);
  if (p.mode == kCrunch)
    driveGain *= kCrunchDriveMakeup;
  // Character-filter cutoffs (linear in the stored 0..1 value).
  const double hpHz = kMinHpHz + (kMaxHpHz - kMinHpHz) * p.high;
  const double lpHz = kMinLpHz + (kMaxLpHz - kMinLpHz) * p.dark;
  const int bitIndex = static_cast<int>(std::lround(p.bits));  // 0/1/2/3 -> 8/12/16/24
  // Tap enable gates (the Tap 1/Tap 2 buttons): effective read gains. The
  // defaults (tap1 = 1, level1 = 1, tap2 = 1) yield 1.0f * r1 + level2 * r2,
  // bit-identical to the pre-gate read (1.0f * r == r and r + 0.0f * r2 == r
  // are exact in IEEE-754). tap1 rides level1 (0 = the tap is silenced, like
  // T1 off); tap2 rides level2.
  const float tap1Gain = (p.tap1 >= 0.5) ? static_cast<float>(p.level1) : 0.0f;
  const float tap2Gain = (p.tap2 >= 0.5) ? static_cast<float>(p.level2) : 0.0f;
  const float tap3Gain = (p.tap3 >= 0.5) ? static_cast<float>(p.level3) : 0.0f;
  buffer_.setCharacter(hpHz, lpHz, bitIndex, driveGain, fbGain, tap2Gain,
                       tap1Gain, p.noise, tap3Gain);
  // The mode wave: sets the hard-skip flags + resets the per-mode state on a
  // change (idempotent when the mode is unchanged; cheap on every setParams).
  buffer_.setMode(p.mode);
  // Triangle-LFO wobble (shared across both taps). modDepth = 0 makes the LFO
  // term contribute exactly nothing, keeping the default bit-identical.
  buffer_.setModulation(p.modRate, p.modDepth);
}

void RackDelay::process(juce::AudioBuffer<float>& buffer) {
  if (!prepared_ || sampleRate_ <= 0.0)
    return;

  const int numChannels = buffer.getNumChannels();
  const int numSamples = buffer.getNumSamples();
  const bool isStereo = numChannels > 1;

  const float* inL = buffer.getReadPointer(0);
  const float* inR = isStereo ? buffer.getReadPointer(1) : inL;
  float* outL = buffer.getWritePointer(0);
  float* outR = isStereo ? buffer.getWritePointer(1) : outL;

  if (isStereo) {
    // PP is a per-call argument (the toggle rides params_): the STEREO law --
    // the L/R swap on the live output. The mono lane below runs the MONO law
    // instead (the user decision m00106: PP is audible on mono lanes too --
    // the swap itself would gate the fed channel, its other side is the
    // zeroed lane, so processInternalSample's monoFlip polarity-inversion
    // law stands in for it).
    const bool pp = params_.pingPong >= 0.5;
    buffer_.processStereo(inL, outL, inR, outR, numSamples, delayMs_, delayMs2_, delayMs3_, pp);
    // Stereo WIDTH of the wet (M/S fold, scheme (a): 0 = mono, 0.5 = native,
    // 1 = extended 2x side). w = 2*width, so the guard (w != 1.0) skips the
    // fold exactly at width=0.5 (native) -- bit-identical to the no-width
    // original; width=0 collapses to the mono mid on both channels.
    const float w = 2.0f * static_cast<float>(params_.width);
    if (w != 1.0f) {
      for (int i = 0; i < numSamples; ++i) {
        const float l = outL[i], r = outR[i];
        const float m = 0.5f * (l + r);
        const float s = 0.5f * (l - r);
        outL[i] = m + w * s;
        outR[i] = m - w * s;
      }
    }
  } else {
    // Mono lane: the engine is stereo (its 1% L<->R crosstalk needs both
    // sides), so feed the single channel to the lane's side (lane_ mirrors
    // TapeEcho: 0 = left, 1 = right), zero the other, run it, and take the
    // fed side's output. monoScratch_ always carries the R side. The
    // anti-alias step copies all inputs before any output is written, so
    // the in-place replace is safe.
    // PP on a mono lane passes monoLaw=true: the buffer then runs the MONO PP
    // law (alternate-repeat polarity inversion on the feedback write --
    // processInternalSample's monoFlip block), NOT the stereo L/R swap (which
    // would gate the fed channel: its other side is the zeroed lane). PP off
    // => both law flags false => the bit-identical original path.
    // Defensive grow for a block larger than the prepared cap (never on the
    // normal audio path): keeps the function safe without a per-call allocation.
    if (numSamples > static_cast<int>(monoScratch_.size()))
      monoScratch_.assign(numSamples, 0.0f);
    if (numSamples > static_cast<int>(monoZero_.size()))
      monoZero_.assign(numSamples, 0.0f);
    const bool pp = params_.pingPong >= 0.5;
    if (lane_ > 0) {
      buffer_.processStereo(monoZero_.data(), outL, inL, monoScratch_.data(), numSamples, delayMs_, delayMs2_, delayMs3_, pp, true);
      std::copy(monoScratch_.begin(), monoScratch_.begin() + numSamples, outL);
    } else {
      buffer_.processStereo(inL, outL, monoZero_.data(), monoScratch_.data(), numSamples, delayMs_, delayMs2_, delayMs3_, pp, true);
      // outL already holds the left output (in-place).
    }
  }
}
