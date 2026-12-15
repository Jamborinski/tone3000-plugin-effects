#include "JuneChorus.h"

#include <cmath>

//==============================================================================
// JuneChorus — the dual-voice studio chorus
//==============================================================================

float JuneChorus::nextLfo(Voice& v) {
  // Triangle LFO: phase walks +-1, 4*rate per second.
  return nextTri(v.lfoPhase, v.lfoSign, v.lfoStep);
}

float JuneChorus::nextTri(float& phase, float& sign, float step) {
  // Triangle LFO: phase walks +-1, `step` per sample with the sign flip at the
  // endpoints (the nextLfo law, standalone for the Warped walk LFOs).
  if (phase >= 1.0f) {
    sign = -1.0f;
  } else if (phase <= -1.0f) {
    sign = 1.0f;
  }
  phase += step * sign;
  return phase;
}

float JuneChorus::processVoice(Voice& v, float in) {
  if (v.length <= 0)
    return 0.0f;

  // Smooth the per-voice LP cutoff (first-order lag toward the per-voice
  // target set in setParams).
  v.smoothCutoff += (v.cutoffTarget - v.smoothCutoff) * smoothRate_;

  // Get delay time: the LFO sweeps +-smoothModAmt_ around the derived pair
  // coefficient of the voice's own smoothed base delay (v.delaySamples,
  // converged toward the per-voice delayTarget in process()). At high depth
  // (> ~0.556) the LFO can drive the offset NEGATIVE (lfo * modAmt + pairCoef
  // < 0), so the read index is modular-wrapped to [0, length-1] to handle
  // both the negative and the positive-overflow cases.
  const float pairCoef = 1.0f - 2.0f * smoothModAmt_;
  float offset =
      (nextLfo(v) * smoothModAmt_ + pairCoef) * v.delaySamples;

  // Warped (hard-skip whole-term swap; M0 never runs this): a deterministic
  // pitch wander -- NO PRNG (the engine's determinism is the test contract).
  // Two triangle walkers at an irrational ratio (walker 1 runs at
  // kWarpedBeatRatio of the main rate); their PRODUCT is a non-harmonic beat
  // that never repeats in an audible window, one-pole smoothed (~90 ms) and
  // bounded to +-warpAmp_ samples. The sides walk with OPPOSITE signs
  // (warpSignBase, the L/R decorrelation law); warpAmp_ carries the mode depth
  // floor (max(depth, kWarpedDepthFloor)*kWarpMaxSamples, set in setParams).
  if (mode_ == kWarped) {
    const float beat = nextTri(v.warpPhase, v.warpSign, v.warpStep) *
                       nextTri(v.warpPhase2, v.warpSign2, v.warpStep2);
    v.warpSmooth += warpCoef_ * (beat * v.warpSignBase * warpAmp_ - v.warpSmooth);
    offset += v.warpSmooth;
  }

  // Compute the read pointer based on the offset. The modular wrap bounds
  // readPos to [0, length-1] regardless of the sign or magnitude of offset.
  int readPos = v.writePos - static_cast<int>(std::floor(offset));
  readPos %= v.length;
  if (readPos < 0)
    readPos += v.length;
  int prevPos = readPos - 1;
  if (prevPos < 0)
    prevPos += v.length;

  const float frac = offset - std::floor(offset);
  const float raw = v.line[static_cast<size_t>(prevPos)] +
                    v.line[static_cast<size_t>(readPos)] * (1.0f - frac);
  float out = raw - (1.0f - frac) * v.z1;
  v.z1 = out;

  // Low pass (the 1-pole with the smoothed cutoff^4 rolloff; 0.95 at the
  // default). At steady state smoothCutoff == cutoffTarget so the tonal
  // character is bit-identical to the unsmoothed path.
  const float c = v.smoothCutoff * 0.98f;
  const float p = c * c * c * c;
  v.lpOut = (1.0f - p) * out + p * v.lpOut;
  out = v.lpOut;

  // Write the input + the feedback loop into the delay line and advance the
  // write pointer. smoothFb_ 0 (the default) is a no-op: lineInput == in.
  // Dark (hard-skip whole-term swap; M0 never runs this): the feedback tap
  // rides a gentle damping one-pole (the kDarkDampHz corner) -- every
  // recirculation darkens a touch more, the aged vintage character; the
  // one-pole |H| <= 1 keeps the loop bounded by fb_ <= 0.6 regardless.
  // Warm (hard-skip whole-term swap): the write saturates in the UNIT-GAIN
  // form tanh(x*g)/g -- slope 1 at 0 so small passes never lose level (the
  // old-law trap), and the loop stays bounded by fb_ <= 0.6 regardless.
  float fbTap = v.lastOut;
  if (mode_ == kDark) {
    v.darkFb += darkCoef_ * (v.lastOut - v.darkFb);
    fbTap = v.darkFb;
  }
  float lineInput = in + smoothFb_ * fbTap;
  if (mode_ == kWarm)
    lineInput = softClipUnit(lineInput, kWarmWriteDrive);
  v.line[static_cast<size_t>(v.writePos)] = lineInput;
  v.writePos = (v.writePos + 1 >= v.length) ? 0 : v.writePos + 1;
  v.lastOut = raw;  // the feedback tap: the line read this sample
  return out;
}

void JuneChorus::dcTick(DCBlock& b, float* sample) {
  // DCBlock (cutoff 0.01 on the wet sum).
  b.outputs = *sample - b.inputs + (0.999f - kDcCutoff * 0.4f) * b.outputs;
  b.inputs = *sample;
  *sample = b.outputs;
}

void JuneChorus::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;

  // Line length: floor(kMaxDelayMs * sr * 0.001) * 2, allocated for the MAX
  // Time (20 ms) so the Time knob never reallocates; setParams() sets each
  // voice's current delaySamples. The extra x2 headroom aids the
  // interpolation.
  const int length =
      static_cast<int>(std::floor(kMaxDelayMs * sampleRate_ / 1000.0)) * 2;
  if (length > 0) {
    for (auto& side : voices_)
      for (auto& v : side) {
        v.line.assign(static_cast<size_t>(length), 0.0f);
        v.length = length;
        // Set the write pointer to the end of the line: it ensures the
        // interpolation works correctly to produce the first non-zero sample.
        v.writePos = length - 1;
      }
  }

  // Sample-rate-independent smoothing rate: tau = 5 ms.
  smoothRate_ = 1.0f - std::exp(-1.0f / (0.005f * static_cast<float>(sampleRate_)));
  // Warped walk one-pole: tau = kWarpedTauSec (the named tunable; the walk
  // must pass its beat energy through -- a 90 ms pole muted a 7 ms-delay
  // chorus's wander into inaudibility, measured).
  warpCoef_ = 1.0f - std::exp(-1.0f / (kWarpedTauSec * static_cast<float>(sampleRate_)));
  // Warm warmth one-pole (the gentle kWarmLpfHz corner, the BbdDelay
  // warm-stage anchor) + Dark feedback-damper one-pole (the kDarkDampHz
  // corner): both |H| <= 1, so neither stage can destabilise its path.
  warmCoef_ = 1.0f - std::exp(-2.0f * static_cast<float>(M_PI) *
                               static_cast<float>(kWarmLpfHz) /
                               static_cast<float>(sampleRate_));
  darkCoef_ = 1.0f - std::exp(-2.0f * static_cast<float>(M_PI) *
                              static_cast<float>(kDarkDampHz) /
                              static_cast<float>(sampleRate_));

  setParams(params_);
  reset();
  prepared_ = true;
}

void JuneChorus::reset() {
  // Seed the block-level smoothed values to their current targets so there
  // is no click on reset/prepare.
  smoothModAmt_ = modAmt_;
  smoothFb_ = fb_;
  smoothWidth_ = widthTarget_;
  gain1_ = gain1Target_;
  gain2_ = gain2Target_;
  // Mode wave: re-sync the live-edge latch + clear the mode dynamics state
  // (the reset path never inherits a walk/pump phase from the previous state).
  lastMode_ = params_.mode;
  resetModeDynamics();
  // Cold start: the transition ramps snap to their hard-skip endpoints.
  forceV2Gain_ = 0.0f;
  warmMix_ = 0.0f;
  throbMix_ = 1.0f;
  wideAdd_ = 0.0f;

  for (int side = 0; side < 2; ++side)
    for (int k = 0; k < 2; ++k) {
      Voice& v = voices_[static_cast<size_t>(side)][static_cast<size_t>(k)];
      std::fill(v.line.begin(), v.line.end(), 0.0f);
      v.writePos = v.length > 0 ? v.length - 1 : 0;
      v.lfoPhase = 0.0f;  // re-seeded to the side phases in setParams
      v.lfoSign = 1.0f;
      v.z1 = 0.0f;
      v.lpOut = 0.0f;
      v.lastOut = 0.0f;  // the feedback loop state
      v.darkFb = 0.0f;   // the Dark feedback-damper state
      v.delaySamples = v.delayTarget;  // seed to the per-voice target
      v.smoothCutoff = v.cutoffTarget;  // seed to the per-voice target
      DCBlock& b = dcBlocks_[static_cast<size_t>(side)][static_cast<size_t>(k)];
      b.inputs = b.outputs = 0.0f;
    }
}

void JuneChorus::setLane(int lane) { lane_ = (lane > 0) ? 1 : 0; }

void JuneChorus::setParamsFromState(const Params& in) {
  // The non-latching restore path (the BbdDelay/TapeEcho precedent): sync the
  // latch BEFORE setParams so a restored non-Standard state does not fire the
  // live mode edge (resetModeDynamics) -- the saved numbers win, the mode
  // dynamics start clean (reset() clears them anyway).
  lastMode_ = juce::jlimit(0, kNumModes - 1, in.mode);
  setParams(in);
}

void JuneChorus::setParams(const Params& in) {
  Params p = in;
  p.chorus1Enable = p.chorus1Enable >= 0.5 ? 1.0 : 0.0;
  p.chorus2Enable = p.chorus2Enable >= 0.5 ? 1.0 : 0.0;
  p.chorus1Rate = juce::jlimit(0.0, 1.0, p.chorus1Rate);
  p.chorus2Rate = juce::jlimit(0.0, 1.0, p.chorus2Rate);
  p.depth = juce::jlimit(0.0, 1.0, p.depth);
  p.c1Time = juce::jlimit(0.0, 1.0, p.c1Time);
  p.c2Time = juce::jlimit(0.0, 1.0, p.c2Time);
  p.c1Tone = juce::jlimit(0.0, 1.0, p.c1Tone);
  p.c2Tone = juce::jlimit(0.0, 1.0, p.c2Tone);
  p.feedback = juce::jlimit(0.0, 1.0, p.feedback);
  p.width = juce::jlimit(0.0, 1.0, p.width);
  p.c1Level = juce::jlimit(0.0, 1.0, p.c1Level);
  p.c2Level = juce::jlimit(0.0, 1.0, p.c2Level);
  p.mode = juce::jlimit(0, kNumModes - 1, p.mode);
  // Mode edge (live UI/chain transition): the mode-gated dynamics reset here;
  // the latch updates AFTER the check (the BBD law). setParamsFromState
  // pre-syncs the latch on restore so this never fires on a state load.
  const bool modeEdge = p.mode != lastMode_;
  if (modeEdge)
    resetModeDynamics();
  lastMode_ = p.mode;
  mode_ = p.mode;
  params_ = p;

  const double sr = sampleRate_ > 0.0 ? sampleRate_ : 48000.0;

  // The stored rate IS the LFO Hz (the straight-Hz face): the defaults
  // 0.5 / 0.83 sit exactly on the 0.5 / 0.83 Hz voices. Floored
  // at 0.05 Hz so a 0 detent still wobbles (a 0 Hz LFO would freeze the
  // read position mid-line).
  const double hz1 = std::max(0.05, p.chorus1Rate);
  const double hz2 = std::max(0.05, p.chorus2Rate);

  // Ensemble (whole-term selects; ZERO knob seeds -- the knobs stay where the
  // user put them): voice 2 is FORCED on in-mode (the approved enable branch
  // override -- the M2 toggle returns when the mode changes), the voice-2 rate
  // is detuned off voice 1, and the depth rides a floor.
  double hz1Eff = hz1;
  double hz2Eff = hz2;
  double depthEff = p.depth;
  double tone1Eff = p.c1Tone;
  double tone2Eff = p.c2Tone;
  double fbEff = p.feedback;
  switch (static_cast<Mode>(mode_)) {
    case kEnsemble:
      depthEff = std::max(depthEff, static_cast<double>(kEnsembleDepthFloor));
      hz2Eff = hz2 * kEnsembleRateDetune;
      break;
    case kWarped:
      depthEff = std::max(depthEff, static_cast<double>(kWarpedDepthFloor));
      break;
    case kDoubler:
      // The 2026-12-14 tuning round REMOVED the old >=4 Hz rate floor: on a
      // 7-20 ms delay that floor WAS audio-rate pitch vibrato (the user's
      // "weird detuned vibrato"). Doubler is now a STATIC double-track: the
      // rates stay on the user's knobs (0..1 Hz, already shallow) and the
      // character rides the forced voice 2 + the static spread + the gain
      // imbalance (below, in the delay/phase/gain stages).
      break;
    case kWarm:
      fbEff = std::max(fbEff, static_cast<double>(kWarmFbFloor));
      break;
    case kDark:
      // The engine's tone law is pole-side (HIGHER tone = DARKER voice LP),
      // so the darkening overlay FORCES the tone up to the dark floor --
      // a min() ceiling would BRIGHTEN (measured 1.64x HF vs Standard).
      tone1Eff = std::max(tone1Eff, static_cast<double>(kDarkToneFloor));
      tone2Eff = std::max(tone2Eff, static_cast<double>(kDarkToneFloor));
      break;
    case kSub:
      depthEff = std::max(depthEff, static_cast<double>(kSubDepthFloor));
      hz1Eff *= kSubRateScale;
      hz2Eff *= kSubRateScale;
      break;
    case kStandard:
    case kWide:
    case kThrob:
    default:
      break;
  }

  enable_[0] = (p.chorus1Enable >= 0.5) ? 1 : 0;
  enable_[1] = (p.chorus2Enable >= 0.5) ? 1 : 0;
  // Ensemble/Doubler/Sub force voice 2 on in-mode (the approved enable branch
  // override, extended to the static double-track modes by the 2026-12-14
  // tuning round) -- implemented in process() as the forceV2Gain_ ramp so the
  // forced voice glides in/out across the mode edges instead of stepping (the
  // M2 toggle returns when the mode changes; params() still reports the user's
  // c2Enable -- the zero-seed law).

  // Depth: the LFO amount 0.3 at the 0.5 default (modAmount = depth*0.6)
  // and the read-position pair coefficient 0.4 (1.0 - 2.0*modAmount) --
  // together they reproduce the original (lfo*0.3 + 0.4) law bit-for-bit at
  // the defaults. modAmount 0 = a static read at the full base delay.
  modAmt_ = static_cast<float>(depthEff * 0.6);
  pairCoef_ = 1.0f - 2.0f * modAmt_;

  // Per-voice time: 0..1 -> 1..18.14 ms (1.0 + time*120/7 = 7.0 ms at the
  // 0.35 default); the lines are sized for the 20 ms max in prepare(). Wide
  // (whole-term select) offsets voice 2's base delay a few samples for the
  // inter-voice time spread.
  float delay1 =
      static_cast<float>((1.0 + p.c1Time * (120.0 / 7.0)) * sr / 1000.0);
  float delay2 =
      static_cast<float>((1.0 + p.c2Time * (120.0 / 7.0)) * sr / 1000.0);
  if (mode_ == kWide)
    delay2 += kWideSpreadSamples;
  // Doubler/Sub (the 2026-12-14 tuning round): a SMALL STATIC spread against
  // voice 1 -- the instant thickness/beating a short burst can hear from its
  // first sample (no motion needed; Law 4).
  if (mode_ == kDoubler)
    delay2 += kDoublerSpreadSamples;
  if (mode_ == kSub)
    delay2 += kSubSpreadSamples;

  // Per-voice tone: 0..1 -> 0.682..0.99 LP cutoff (0.95 at the 0.87 default).
  const float cut1 = 0.682f + 0.308f * static_cast<float>(tone1Eff);
  const float cut2 = 0.682f + 0.308f * static_cast<float>(tone2Eff);

  // Feedback: 0..1 -> loop gain 0..0.6 (0 at the default = off). Warm rides
  // the mode floor BEFORE the *0.6 cap, so the loop stays <= 0.6 (Law 5).
  fb_ = static_cast<float>(fbEff * 0.6);

  // Warped walk: amplitude = max(depth, floor)*kWarpMaxSamples (the floor was
  // applied into depthEff), steps from the EFFECTIVE rates with the mode's own
  // rate floor (a parked Rate knob still wanders); walker 1 at the golden-ratio
  // beat, walker 2 at the walk rate; the side signs decorrelate L/R.
  warpAmp_ = modAmt_ * kWarpMaxSamples;
  const double warpRate = std::max(hz1Eff, kWarpedWalkRateFloorHz);
  const float warpStep =
      static_cast<float>(4.0 * warpRate * kWarpedBeatRatio / sr);
  const float warpStep2 = static_cast<float>(4.0 * warpRate / sr);
  for (int side = 0; side < 2; ++side)
    for (int k = 0; k < 2; ++k) {
      Voice& v = voices_[static_cast<size_t>(side)][static_cast<size_t>(k)];
      v.warpSignBase = (side == 0) ? 1.0f : -1.0f;
      v.warpStep = warpStep;
      v.warpStep2 = warpStep2;
    }

  // Phase law: voice 1 = L 1.0 / R -1.0, voice 2 = L -1.0 /
  // R 1.0 (the stock opposite-phase stereo). The two side pairs are the
  // anti-phase voice pair the 2ch wet widener drives; on the 1ch stereo-chain
  // lanes the same pair IS the width (the lanes' LFO phase offset). The
  // Width knob does not modulate the phases -- it scales the M/S side of the
  // 2ch wet combine (see process()).
  voices_[0][0].lfoPhase = 1.0f;
  voices_[1][0].lfoPhase = -1.0f;   // stock: opposite phase
  voices_[0][1].lfoPhase = -1.0f;
  voices_[1][1].lfoPhase = 1.0f;    // stock: opposite phase
  if (mode_ == kEnsemble || mode_ == kDoubler || mode_ == kSub) {
    // Ensemble/Doubler/Sub (hard-skip whole-term swap of the phase law):
    // voice 2's phase is offset from the stock anti-phase law -- the two
    // voices no longer cancel on the averaged input (they ADD: the ensemble
    // swells / the double-track and Sub thicken instead of thinning).
    voices_[0][1].lfoPhase = -1.0f + 2.0f * kEnsemblePhaseOffset;
    voices_[1][1].lfoPhase = 1.0f - 2.0f * kEnsemblePhaseOffset;
  }
  voices_[0][0].lfoStep = static_cast<float>(4.0 * hz1Eff / sr);
  voices_[1][0].lfoStep = static_cast<float>(4.0 * hz1Eff / sr);
  voices_[0][1].lfoStep = static_cast<float>(4.0 * hz2Eff / sr);
  voices_[1][1].lfoStep = static_cast<float>(4.0 * hz2Eff / sr);

  // Width: the M/S side-gain target (smoothed in process toward this).
  // Clamped exactly like BbdChorus's width stage.
  widthTarget_ = juce::jlimit(0.0f, 1.0f, static_cast<float>(p.width));

  // Per-voice level: 0..1 -> gain 0..2 (0.5 = 1.0 = 0 dB, 0 = mute, 1 = +6 dB).
  // Doubler (whole-term select): voice 2 runs quieter for the thickness
  // imbalance (the doubled pair never phase-cancels into a thin mono).
  gain1Target_ = 2.0f * static_cast<float>(p.c1Level);
  gain2Target_ = 2.0f * static_cast<float>(p.c2Level);
  if (mode_ == kDoubler)
    gain2Target_ *= kDoublerVoiceGain;

  // The per-voice base delay + cutoff targets (7 ms / 0.95 at the defaults);
  // process() smooths each voice's delaySamples/smoothCutoff toward them.
  for (auto& side : voices_) {
    side[0].delayTarget = delay1;
    side[1].delayTarget = delay2;
    side[0].cutoffTarget = cut1;
    side[1].cutoffTarget = cut2;
  }
}

void JuneChorus::process(juce::AudioBuffer<float>& buffer) {
  if (!prepared_ || sampleRate_ <= 0.0)
    return;

  const int numChannels = buffer.getNumChannels();
  const int numSamples = buffer.getNumSamples();
  const bool isStereo = numChannels > 1;

  const float* inL = buffer.getReadPointer(0);
  const float* inR = isStereo ? buffer.getReadPointer(1) : inL;
  float* outL = buffer.getWritePointer(0);
  float* outR = isStereo ? buffer.getWritePointer(1) : outL;

  // One voice pair per sample side: the side sum is voice 1 + voice 2
  // (each gated + DC-blocked on the running sum) at the 1.4 wet gain. The DRY is NOT added — the block's
  // surrounding Mix blends this wet against the dry copy (the house law).
  // Throb/Warm/Dark ride mode-gated branches on the wet stage / the voice
  // write (hard-skip whole-term swaps; M0 never runs them).
  auto sideProc = [this](int side, float in, float& wet) {
    // The Throb pump NO LONGER rides here (the 2026-12-14 tuning round moved
    // it to the wet-bus OUTPUT stage, post-M/S -- there it was too shallow /
    // slow and read as "same as Standard" at the user's regime).
    const float g1 = gain1_, g2 = gain2_;
    float result = 0.0f;
    if (enable_[0] != 0) {
      result += processVoice(voices_[static_cast<size_t>(side)][0], in) * g1;
      dcTick(dcBlocks_[static_cast<size_t>(side)][0], &result);
    }
    // Voice 2: the hard user gate (M2 toggle) OR the forced-voice ramp
    // (Ensemble/Doubler/Sub). forceV2Gain_ is exactly 0.0f outside those
    // modes -> the whole block hard-skips (the M0 law); inside them the
    // forced voice rides g2*forceV2Gain_ so it never steps in or out.
    const bool v2hard = enable_[1] != 0;
    const bool v2forced = forceV2Gain_ > 0.0f;
    if (v2hard || v2forced) {
      const float v2g = v2hard ? g2 : (g2 * forceV2Gain_);
      result += processVoice(voices_[static_cast<size_t>(side)][1], in) * v2g;
      dcTick(dcBlocks_[static_cast<size_t>(side)][1], &result);
    }
    wet = result * kWetGain;
    // Warm creamy WARMTH wet stage (the 2026-12-14 Grit->Warm replacement:
    // the coarse fold/quant stage was the rejected character). A gentle
    // one-pole warmth filter (the kWarmLpfHz corner, warmPrev_ per side)
    // blended onto the wet read by the warmMix_ ramp -- warmMix_ ramps the
    // stage in/out across the Warm edges; at the endpoints it hard-skips, so
    // M0 is untouched.
    if (warmMix_ > 0.0f) {
      warmPrev_[static_cast<size_t>(side)] +=
          warmCoef_ * (wet - warmPrev_[static_cast<size_t>(side)]);
      const float warm = warmPrev_[static_cast<size_t>(side)];
      wet = (warmMix_ >= 1.0f) ? warm : wet + warmMix_ * (warm - wet);
    }
  };

  for (int i = 0; i < numSamples; ++i) {
    // Smooth block-level params (first-order lag toward setParams targets).
    // At steady state the smoothed values == the targets (bit-identical).
    smoothModAmt_ += (modAmt_ - smoothModAmt_) * smoothRate_;
    smoothFb_ += (fb_ - smoothFb_) * smoothRate_;
    smoothWidth_ += (widthTarget_ - smoothWidth_) * smoothRate_;
    gain1_ += (gain1Target_ - gain1_) * smoothRate_;
    gain2_ += (gain2Target_ - gain2_) * smoothRate_;
    // Per-voice base delay smoothing (the same 5 ms tau as the block level).
    for (auto& side : voices_)
      for (auto& v : side)
        v.delaySamples += (v.delayTarget - v.delaySamples) * smoothRate_;
    // Throb pump phase + envelope carrier (hard-skip: M0 never advances it;
    // the carrier glides to exactly 1.0f outside Throb so the gated multiply
    // at the wet-bus output never runs there -- the M0 bit-identity law).
    if (mode_ == kThrob) {
      throbPhase_ += static_cast<float>(kThrobHz / sampleRate_);
      if (throbPhase_ >= 1.0f)
        throbPhase_ -= 1.0f;
      throbMix_ = (1.0f - kThrobDepth *
                            (0.5f - 0.5f * std::cos(6.2831853f * throbPhase_))) *
                  kThrobMakeup;
    } else if (throbMix_ != 1.0f) {
      throbMix_ += (1.0f - throbMix_) * smoothRate_;
      if (std::fabs(1.0f - throbMix_) < 1e-6f)
        throbMix_ = 1.0f;
    }
    // Forced-voice-2 ramp (Ensemble/Doubler/Sub) + Warm wet-stage ramp
    // (5 ms one-poles that snap to their hard-skip endpoints; see the member
    // comments).
    const bool forceV2 = (mode_ == JuneChorus::kEnsemble ||
                          mode_ == JuneChorus::kDoubler ||
                          mode_ == JuneChorus::kSub);
    const float forceV2T = forceV2 ? 1.0f : 0.0f;
    forceV2Gain_ += (forceV2T - forceV2Gain_) * smoothRate_;
    if (forceV2Gain_ < 1e-6f)
      forceV2Gain_ = 0.0f;
    else if (forceV2Gain_ > 1.0f - 1e-6f)
      forceV2Gain_ = 1.0f;
    const float warmT = (mode_ == kWarm) ? 1.0f : 0.0f;
    warmMix_ += (warmT - warmMix_) * smoothRate_;
    if (warmMix_ < 1e-6f)
      warmMix_ = 0.0f;
    else if (warmMix_ > 1.0f - 1e-6f)
      warmMix_ = 1.0f;
    const float wideT = (mode_ == kWide) ? 1.0f : 0.0f;
    wideAdd_ += (wideT - wideAdd_) * smoothRate_;
    if (wideAdd_ < 1e-6f)
      wideAdd_ = 0.0f;
    else if (wideAdd_ > 1.0f - 1e-6f)
      wideAdd_ = 1.0f;

    if (isStereo) {
      // Mono-chain input law (the lane law, mirrors TapeEcho): the input is
      // never routed or split -- the channels' AVERAGE drives BOTH side voice
      // pairs (each already carries its own LFO phase law), and the two WET
      // outputs are combined with the house M/S law BbdChorus owns:
      // M = (w0+w1)/2, S = (w0-w1)/2, out = M +- g*S with g = 2*width
      // (0 = mono collapse, 0.5 = stock/unity, 1 = extended). Width therefore
      // decorrelates the two anti-phase chorus voices on the WET of an
      // averaged input; the dry path is untouched (the block Mix blends).
      // On the 1ch lanes below, width is never read -- there the stereo width
      // is the two lanes' LFO phase offset.
      const float avg = 0.5f * (inL[i] + inR[i]);
      float wet0 = 0.0f;
      float wet1 = 0.0f;
      sideProc(0, avg, wet0);
      sideProc(1, avg, wet1);
      wet0 = std::isfinite(wet0) ? juce::jlimit(-10.0f, 10.0f, wet0) : 0.0f;
      wet1 = std::isfinite(wet1) ? juce::jlimit(-10.0f, 10.0f, wet1) : 0.0f;
      // Wide (ramped, hard-skip at the endpoint): the M/S side gain is
      // boosted by kWideSideGainAdd (vs the stock law) -- wideAdd_ glides
      // 0<->1 across the Wide edges (a hard +1.0 step on the side signal
      // measured a 0.47 click at the edge); at exactly 0.0f the else branch
      // IS the stock expression (the M0 bit-identity law). Mode still
      // overlays (the Width knob keeps scaling the side on top).
      const float g = (wideAdd_ > 0.0f)
                          ? 2.0f * smoothWidth_ + wideAdd_ * kWideSideGainAdd
                          : 2.0f * smoothWidth_;
      const float m = 0.5f * (wet0 + wet1);
      const float s = 0.5f * (wet0 - wet1);
      outL[i] = m + g * s;
      outR[i] = m - g * s;
      // Throb (hard-skip at the endpoint): the downward-only pump rides the
      // WHOLE wet-bus output (post-M/S) -- the ENTIRE signal pulses
      // 1 .. 1-kThrobDepth (the 2026-12-14 tuning round: on the per-voice
      // gains the pump read as "same as Standard" at the user's regime).
      // throbMix_ glides to EXACTLY 1.0f outside Throb, so M0 and any settled
      // non-Throb state are bit-identical and a Throb edge fades the pump over
      // 5 ms instead of stepping.
      if (throbMix_ != 1.0f) {
        outL[i] *= throbMix_;
        outR[i] *= throbMix_;
      }
    } else {
      // Mono-chain lane: this lane is mono; the lane hint picks the L/R
      // voice pair.
      float wet = 0.0f;
      sideProc(lane_, inL[i], wet);
      wet = std::isfinite(wet) ? juce::jlimit(-10.0f, 10.0f, wet) : 0.0f;
      // Throb: the same wet-bus pump (this lane's whole output).
      outL[i] = (throbMix_ != 1.0f) ? wet * throbMix_ : wet;
    }
  }
}
