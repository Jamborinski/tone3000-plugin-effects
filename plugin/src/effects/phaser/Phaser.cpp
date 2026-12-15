#include "Phaser.h"
#include "PhDenormals.hpp"
#include "FastWaveTables.h"

#include <cmath>

namespace fw = t3k::fastwave;

//==============================================================================
// Phaser — the dedicated phaser block
//==============================================================================

// The two-segment log rate law: 0..0.5 maps kPhaserRateMinHz ->
// kPhaserRateNoonHz, 0.5..1 maps kPhaserRateNoonHz -> kPhaserRateMaxHz (both
// anchors exact; the kVibRate* law). The EFFECTIVE rate is this x the mode's
// rate scale (applied in computeTargets, not here -- this is the raw law).
double Phaser::rateHzFrom01(double v) {
  const double x = juce::jlimit(0.0, 1.0, v);
  if (x <= 0.5)
    return kPhaserRateMinHz * std::pow(kPhaserRateNoonHz / kPhaserRateMinHz, x * 2.0);
  return kPhaserRateNoonHz * std::pow(kPhaserRateMaxHz / kPhaserRateNoonHz,
                                      (x - 0.5) * 2.0);
}

int Phaser::sectionCount(int mode) {
  return kModeSections[juce::jlimit(0, kNumModes - 1, mode)];
}

void Phaser::prepare(double sampleRate) {
  sampleRate_ = (sampleRate > 0.0) ? sampleRate : 48000.0;
  // The one-pole coefficients (all tau laws are sample-rate exact). No heap:
  // every state is the fixed std::array Side bank (worst case 192 kHz needs
  // nothing more -- there is NO delay line in this engine).
  smoothRate_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.005 * sampleRate_)));
  engageCoef_ = static_cast<float>(
      1.0 - std::exp(-1.0 / (kPhaserSectionTauSec * sampleRate_)));
  driftCoef_ = static_cast<float>(
      1.0 - std::exp(-1.0 / (kPhaserDriftTauSec * sampleRate_)));
  reset();
  prepared_ = true;
}

void Phaser::applyModeScalars() {
  // Cache the mode-table scalars for mode_ (the whole-term select -- a mode
  // change swaps the ENTIRE character law, never rescales a knob).
  const int m = juce::jlimit(0, kNumModes - 1, mode_);
  sections_ = kModeSections[m];
  fcGeoCenter_ = std::sqrt(kModeFcMinHz[m] * kModeFcMaxHz[m]);
  fcMaxMode_ = kModeFcMaxHz[m];
  staggerOct_ = kModeStaggerOct[m];
  depthOct_ = kModeDepthOct[m];
  depthFloor_ = kModeDepthFloor[m];
}

void Phaser::computeTargets() {
  // The control targets, mapped from the normalized faces of params_ (the
  // mode-gated floor is a WHOLE-TERM select: depthEff = max(user, floor),
  // never a multiply-by-0 -- the zero-seed law). Shared by setParams (live)
  // and reset() (the cold SNAP law).
  hzTarget_ = static_cast<float>(rateHzFrom01(params_.rate) *
                                 kModeRateScale[juce::jlimit(0, kNumModes - 1,
                                                             params_.mode)]);
  const float userDepth =
      juce::jlimit(0.0f, 1.0f, static_cast<float>(params_.depth));
  depthTarget_ = juce::jmax(userDepth, kModeDepthFloor[juce::jlimit(
                                         0, kNumModes - 1, params_.mode)]);
  // BIPOLAR feedback: face 0..1 -> loop gain +-kPhaserFbMax, noon 0.5 = 0
  // (the purest notches). Capped twice (the face clamp + the 0.9 house cap).
  fbTarget_ = juce::jlimit(-kPhaserFbMax, kPhaserFbMax,
                           (static_cast<float>(params_.feedback) * 2.0f - 1.0f) *
                               kPhaserFbMax);
  toneTarget_ = juce::jlimit(0.0f, 1.0f, static_cast<float>(params_.tone));
}

void Phaser::reset() {
  // Recompute the control targets from the CURRENT params_ first: the reset
  // law is "cold = SNAP" -- a cold/restored block lands on its own targets,
  // never glides from a stale or default value.
  applyModeScalars();
  computeTargets();
  lastMode_ = mode_;  // the latch re-syncs with the reset (the brief's law)
  // HARD restart of EVERY state (the golden-digest churn-isolation law): the
  // allpass memories, the engagement ramps, the DC blocks, the recirculation
  // tap, the LFO phases (the phase accumulator RESTARTS at 0 here -- the
  // continuous-across-mode-edges law applies to LIVE edges only), the Drift
  // S&H state AND the PRNG seeds, and every smoothed control SNAPS to its
  // current target (the cold-start law).
  for (size_t k = 0; k < sides_.size(); ++k) {
    auto& side = sides_[k];
    side.lfoPhase = 0.0f;
    side.shPhase = 0.0f;
    side.shTick = 0;
    side.shHold = 0.0f;
    side.shSmooth = 0.0f;
    side.coefCount = 0;
    side.aTarget.fill(0.0f);
    side.aCur.fill(0.0f);
    side.apX1.fill(0.0f);
    side.apY1.fill(0.0f);
    side.engage.fill(0.0f);
    side.fbMem = 0.0f;
    side.dcIn = 0.0f;
    side.dcOut = 0.0f;
    resetSideDynamics(side, (k == 1) ? kPhaserDriftSeed1 : kPhaserDriftSeed0);
    // The engagement ramps snap to their settled endpoints (the cold-start
    // law; the LIVE mode edge leaves them to the 6 ms ramp).
    for (int s = 0; s < kMaxSections; ++s)
      side.engage[static_cast<size_t>(s)] = (s < sections_) ? 1.0f : 0.0f;
  }
  smoothHz_ = hzTarget_;
  smoothDepth_ = depthTarget_;
  smoothFb_ = fbTarget_;
  smoothTone_ = toneTarget_;
  // Settle the coefficients NOW (deterministic cold start): rebuild once and
  // snap aCur = aTarget so the first sample renders with in-place coefficients
  // instead of slewing up from 0.
  rebuildSideCoefficients(sides_[0], false);
  rebuildSideCoefficients(sides_[1], true);
  for (auto& side : sides_)
    for (int s = 0; s < kMaxSections; ++s)
      side.aCur[static_cast<size_t>(s)] = side.aTarget[static_cast<size_t>(s)];
}

void Phaser::resetSideDynamics(Side& side, std::uint32_t seed) {
  // The mode-gated state only (the Drift S&H state + the PRNG seed): a mode
  // change must never inherit another mode's walk. The LFO PHASE accumulator
  // is NOT touched here -- phase continuity across mode edges IS the
  // click-free mechanism (reset() hard-restarts it separately). The smoothed
  // controls, the engagement ramps and the output memories are transition
  // smoothers, not mode dynamics -- untouched.
  side.shPrng = seed;  // the xorshift32 state (a 0 state is a fixed point --
                       // this assignment IS the Drift seed law; without it
                       // shHold stays 0 and the mode has no wander)
  // First hold drawn IMMEDIATELY (the dead-time law): without it the first
  // redraw lands 4/rate s in -- 20 s at the 0.05 Hz floor -- and short renders
  // / guards measure a dead mode.
  side.shPrng ^= side.shPrng << 13;
  side.shPrng ^= side.shPrng >> 17;
  side.shPrng ^= side.shPrng << 5;
  side.shHold = static_cast<float>(static_cast<int32_t>(side.shPrng)) *
                (1.0f / 2147483648.0f);
  side.shSmooth = 0.0f;
}

void Phaser::resetModeDynamics(int prevSections) {
  // The LIVE mode edge: re-seed the Drift dynamics and snap the coefficients
  // of the sections ENTERING the cascade (k in [prevSections, sections_) --
  // they were bypassed (engagement 0), so the snap is invisible). The LFO
  // phases, the engagement ramps, the smoothed controls, the allpass memories
  // and the output memories are NOT touched (phase continuity + the 6 ms
  // engagement ramps + the 5 ms control glide ARE the click-free mechanism).
  for (size_t k = 0; k < sides_.size(); ++k) {
    Side& side = sides_[k];
    resetSideDynamics(side,
                      (k == 1) ? kPhaserDriftSeed1 : kPhaserDriftSeed0);
    const int prev = juce::jlimit(0, kMaxSections, prevSections);
    for (int s = prev; s < sections_; ++s)
      side.aCur[static_cast<size_t>(s)] = side.aTarget[static_cast<size_t>(s)];
  }
}

void Phaser::setLane(int lane) { lane_ = (lane > 0) ? 1 : 0; }

void Phaser::setParams(const Params& params) {
  params_ = params;
  // The stored mode is CLAMPED (the JuneChorus save-contract law: params()
  // reports the mode the engine will actually run, never an out-of-range int).
  params_.mode = juce::jlimit(0, kNumModes - 1, params.mode);
  if (prepared_) {
    computeTargets();
    const int newMode = params_.mode;
    const int prevSections = sections_;  // captured BEFORE the scalar swap
    mode_ = newMode;
    applyModeScalars();
    if (newMode != lastMode_) {
      lastMode_ = newMode;
      resetModeDynamics(prevSections);  // the live mode edge
    }
  } else {
    mode_ = params_.mode;
    lastMode_ = mode_;
  }
}

void Phaser::setParamsFromState(const Params& params) {
  // The non-latching restore (the JuneChorus/Vibrato precedent): pre-sync the
  // mode latch edge BEFORE adopting the params, so a restored Deep/Modern/
  // Drift state does NOT fire resetModeDynamics over the saved values -- the
  // saved numbers win. The engagement ramps AND the smoothed controls snap to
  // their targets (a restored block adopts its settled level; no glide on
  // load), and the coefficients are rebuilt + snapped in place.
  const int restoredMode = juce::jlimit(0, kNumModes - 1, params.mode);
  lastMode_ = restoredMode;
  setParams(params);
  mode_ = restoredMode;
  applyModeScalars();
  computeTargets();
  smoothHz_ = hzTarget_;
  smoothDepth_ = depthTarget_;
  smoothFb_ = fbTarget_;
  smoothTone_ = toneTarget_;
  for (auto& side : sides_) {
    for (int s = 0; s < kMaxSections; ++s)
      side.engage[static_cast<size_t>(s)] = (s < sections_) ? 1.0f : 0.0f;
    rebuildSideCoefficients(side, &side == &sides_[1]);
    for (int s = 0; s < kMaxSections; ++s)
      side.aCur[static_cast<size_t>(s)] = side.aTarget[static_cast<size_t>(s)];
  }
}

void Phaser::rebuildSideCoefficients(Side& side, bool isRight) {
  // The control-rate rebuild: evaluate the mode LFO at the side's CURRENT
  // phase (+ the fixed 90-degree side offset), map it to the per-section fc
  // centers, and write the slew targets. ALL kMaxSections are rebuilt (the
  // bypassed ones keep tracking too -- cheap, and an entering section's
  // coefficient is already in place at the mode edge).
  //
  // LFO shape (the mode branch): Classic/Deep = the in-tree fw::sinPhase
  // wavetable sine; Modern = the analytic triangle (the June nextTri law,
  // evaluated on the wrapped phase so the side offset stays exact);
  // Drift = the smoothed S&H hold (shSmooth).
  float ph = side.lfoPhase + (isRight ? kPhaserSideOffsetCycles : 0.0f);
  ph -= std::floor(ph);
  float lfo = 0.0f;
  switch (mode_) {
    case kModern:
      lfo = (ph < 0.5f) ? (4.0f * ph - 1.0f) : (3.0f - 4.0f * ph);
      break;
    case kDrift:
      lfo = side.shSmooth;
      break;
    case kClassic:
    case kDeep:
    default:
      lfo = fw::sinPhase(ph);
      break;
  }

  // The octave sweep at the current LFO position (whole-term floor select is
  // already inside smoothDepth_: depthTarget_ = max(user, floor)).
  const double sweep =
      static_cast<double>(smoothDepth_) * depthOct_ * static_cast<double>(lfo);
  // The tone ceiling: HIGH tone = BRIGHTER (the ceiling rises geometrically
  // from kPhaserToneFloorHz toward the mode's top -- the June tone-law lesson:
  // the direction is a ship decision, measured and pinned by the guards).
  const double toneF = juce::jlimit(0.0, 1.0, static_cast<double>(smoothTone_));
  const double fcCeil = kPhaserToneFloorHz *
                        std::pow(fcMaxMode_ / kPhaserToneFloorHz, toneF);

  const int S = juce::jlimit(1, kMaxSections, sections_);
  for (int k = 0; k < kMaxSections; ++k) {
    // The per-section log stagger around the geometric center: section k sits
    // at center * 2^((k/(S-1) - 0.5) * staggerOct) -- the cascade covers
    // staggerOct octaves total, log-evenly spaced.
    const double pos = (S > 1) ? (static_cast<double>(k) / (S - 1) - 0.5)
                               : 0.0;
    const double center = fcGeoCenter_ * std::pow(2.0, pos * staggerOct_);
    double fc = center * std::pow(2.0, sweep);
    // The floors/ceils: the fc floor keeps the coefficient finite and the body
    // moving; the ceiling is the tone law.
    fc = juce::jlimit(kPhaserFcFloorHz, fcCeil, fc);
    // The SRFilters first-order-allpass coefficient law: t = tan(pi*fc/fs),
    // a = (t-1)/(t+1) -- pole at -a, |a| < 1 by construction (t > 0).
    const double t = std::tan(3.14159265358979323846 * fc / sampleRate_);
    double a = (t - 1.0) / (t + 1.0);
    // The hard clamp (belt-and-suspenders; never binds at <= 96 kHz with the
    // 160 Hz floor -- see kPhaserCoefAbsCap).
    a = juce::jlimit(-static_cast<double>(kPhaserCoefAbsCap),
                     static_cast<double>(kPhaserCoefAbsCap), a);
    side.aTarget[static_cast<size_t>(k)] = static_cast<float>(a);
  }
}

void Phaser::renderSide(Side& side, bool isRight, float in, float sr,
                        float dcCoef, float& wet) {
  // --- Advance the LFO carrier phase (CONTINUOUS across mode edges; the
  // per-side accumulators advance identically so side B = side A + the fixed
  // 0.25-cycle offset holds by construction). ---
  const float hzStep = smoothHz_ / sr;
  side.lfoPhase += hzStep;
  side.lfoPhase -= std::floor(side.lfoPhase);

  // --- The Drift S&H: the hold redraws at rate/kPhaserRedrawDiv from the
  // fixed-seed xorshift32 and approaches each hold through the 25 ms one-pole
  // (the Vibrato Random-mode law -- the modulation path, NOT the loop feed,
  // so the tau ban does not apply here). ---
  if (mode_ == kDrift) {
    side.shPhase += hzStep / static_cast<float>(kPhaserRedrawDiv);
    if (side.shTick != static_cast<int>(std::floor(side.shPhase))) {
      side.shTick = static_cast<int>(std::floor(side.shPhase));
      side.shPrng ^= side.shPrng << 13;
      side.shPrng ^= side.shPrng >> 17;
      side.shPrng ^= side.shPrng << 5;
      side.shHold = static_cast<float>(static_cast<int32_t>(side.shPrng)) *
                    (1.0f / 2147483648.0f);
    }
    side.shSmooth += driftCoef_ * (side.shHold - side.shSmooth);
  }

  // --- The control-rate coefficient rebuild (every kPhaserCoefRebuildDiv
  // samples; the UniMod precedent) ---
  if (side.coefCount == 0)
    rebuildSideCoefficients(side, isRight);
  side.coefCount = (side.coefCount + 1) % kPhaserCoefRebuildDiv;

  // --- The bipolar recirculation: s = x + fb * v[n-1], where v is the RAW
  // pre-DC cascade output one sample delayed (the June ratchet law: tapping
  // the DC-blocked output would let the blocker fight the loop). ---
  const float s = in + smoothFb_ * side.fbMem;
  float x = s;

  // --- The serial allpass cascade with the engagement blend. Each section:
  // the engagement ramp glides toward its target (entering sections 0->1,
  // leaving 1->0 over kPhaserSectionTauSec), the coefficient slews toward its
  // rebuilt target at the pure rate cap (NO one-pole tau in the loop feed --
  // the standing rule), and the allpass runs the direct form
  // y = a*x + x1 - a*y1 (|H| = 1 for ANY real a -- no TPT form needed). The
  // engagement blend rides on the OUTPUT side: out = (1-e)*x + e*y. Bypassed
  // sections (e == 0 exactly) hard-skip. ---
  for (int k = 0; k < kMaxSections; ++k) {
    const size_t idx = static_cast<size_t>(k);
    const float eTarget = (k < sections_) ? 1.0f : 0.0f;
    float e = side.engage[idx];
    e += (eTarget - e) * engageCoef_;
    if (std::fabs(eTarget - e) < kPhaserEpsilonSnap)
      e = eTarget;  // the endpoint snap (settled renders are bit-clean)
    side.engage[idx] = e;

    // The per-sample coefficient slew (pure rate cap; endpoint snap).
    const float aTarget = side.aTarget[idx];
    const float d = aTarget - side.aCur[idx];
    float a = side.aCur[idx] + juce::jlimit(-kPhaserMaxCoefStep,
                                            kPhaserMaxCoefStep, d);
    if (std::fabs(d) < kPhaserEpsilonSnap)
      a = aTarget;
    side.aCur[idx] = a;

    if (e <= 0.0f)
      continue;  // hard-skip the bypassed section (contribution = passthrough)

    const float v = a * x + side.apX1[idx] - a * side.apY1[idx];
    side.apX1[idx] = x;
    side.apY1[idx] = v;
    x = (1.0f - e) * x + e * v;
  }

  // The RAW feedback tap (pre-DC, one sample delayed via fbMem).
  side.fbMem = x;

  // --- The parallel wet blend: full nulls where the cascade phase reaches
  // pi at fb = 0, resonant peaks at fb != 0. ---
  float out = kWetGain * 0.5f * (s + x);

  // --- The wet DC block (June dcTick law EXACT form, JuneChorus.cpp:60-135:
  // outputs = in - inPrev + (0.999 - kDcCutoff*0.4)*outputsPrev; inPrev = in;
  // out = outputs) + the output guard (non-finite -> 0, clamp +-10). ---
  side.dcOut = out - side.dcIn + dcCoef * side.dcOut;
  side.dcIn = out;
  out = side.dcOut;
  if (!std::isfinite(out))
    out = 0.0f;
  out = juce::jlimit(-10.0f, 10.0f, out);
  wet = out;
}

void Phaser::process(juce::AudioBuffer<float>& buffer) {
  // FTZ|DAZ FIRST (the house law): the feedback loop (gain < 1) settles toward
  // silence at extreme settings; without the guard a denormal tail costs a
  // heavy microcode penalty on x86.
  phaser::ScopedFlushDenormals denormalGuard;
  if (!prepared_)
    return;
  const int numSamples = buffer.getNumSamples();
  const int numChannels = buffer.getNumChannels();
  if (numSamples <= 0)
    return;

  const float sr = static_cast<float>(sampleRate_);
  // The DC-block POLE (June dcTick law: 0.999 - kDcCutoff*0.4 ~= 0.995 at
  // 48 kHz). kPhaserDcCutoff itself is NOT the pole.
  const float dcCoef = 0.999f - kPhaserDcCutoff * 0.4f;

  if (numChannels >= 2) {
    // --- Mono-chain mode: the channels' AVERAGE drives BOTH side cascades;
    // side B carries the fixed 90-degree LFO phase offset and the two wet
    // renders come out on L/R directly (the input is NEVER routed or split).
    // FRONT-DOOR GUARD: each raw input sample is replaced with 0 if non-finite
    // BEFORE it touches any state -- the allpass recursion would latch a NaN
    // permanently (the DSPark lesson). Guarding per-channel (not the average)
    // keeps one bad channel from muting the pair.
    float* ch0 = buffer.getWritePointer(0);
    float* ch1 = buffer.getWritePointer(1);
    for (int i = 0; i < numSamples; ++i) {
      // Per-sample control smoothing (the 5 ms one-pole, the Vibrato law):
      // glide every smoothed control toward its target ONCE per sample (both
      // sides share these engine-level controls). Without this the controls
      // stay frozen at their reset()/setParams targets and the knobs go dead.
      smoothHz_ += (hzTarget_ - smoothHz_) * smoothRate_;
      smoothDepth_ += (depthTarget_ - smoothDepth_) * smoothRate_;
      smoothFb_ += (fbTarget_ - smoothFb_) * smoothRate_;
      smoothTone_ += (toneTarget_ - smoothTone_) * smoothRate_;
      float a = ch0[i];
      float b = ch1[i];
      if (!std::isfinite(a)) a = 0.0f;
      if (!std::isfinite(b)) b = 0.0f;
      const float in = 0.5f * (a + b);
      float wet0 = 0.0f, wet1 = 0.0f;
      renderSide(sides_[0], false, in, sr, dcCoef, wet0);
      renderSide(sides_[1], true, in, sr, dcCoef, wet1);
      ch0[i] = wet0;
      ch1[i] = wet1;
    }
  } else {
    // --- Stereo-chain lane: setLane(lane) picks the side (0 / 1), so the two
    // lanes of a stereo chain get the two ends of the phase offset. The front-
    // door guard applies identically.
    Side& side = sides_[static_cast<size_t>(lane_)];
    const bool isRight = lane_ > 0;
    float* ch0 = buffer.getWritePointer(0);
    for (int i = 0; i < numSamples; ++i) {
      // Per-sample control smoothing (the 5 ms one-pole; see the 2 ch branch).
      smoothHz_ += (hzTarget_ - smoothHz_) * smoothRate_;
      smoothDepth_ += (depthTarget_ - smoothDepth_) * smoothRate_;
      smoothFb_ += (fbTarget_ - smoothFb_) * smoothRate_;
      smoothTone_ += (toneTarget_ - smoothTone_) * smoothRate_;
      float in = ch0[i];
      if (!std::isfinite(in)) in = 0.0f;
      float wet = 0.0f;
      renderSide(side, isRight, in, sr, dcCoef, wet);
      ch0[i] = wet;
    }
  }
}