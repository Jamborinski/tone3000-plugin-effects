#include "AutoWah.h"
#include "AWDenormals.hpp"

#include <cmath>

//==============================================================================
// AutoWah — the dedicated envelope-filter (auto-wah) block
//==============================================================================

// The single-segment log face laws (MUST stay identical to the KnobScale
// makeLogScale faces or the readouts snap): v = 0 -> lo, v = 1 -> hi,
// geometric in between.
double AutoWah::attackMsFrom01(double v) {
  const double x = juce::jlimit(0.0, 1.0, v);
  return kAwAttackMinMs * std::pow(kAwAttackMaxMs / kAwAttackMinMs, x);
}
double AutoWah::releaseMsFrom01(double v) {
  const double x = juce::jlimit(0.0, 1.0, v);
  return kAwReleaseMinMs * std::pow(kAwReleaseMaxMs / kAwReleaseMinMs, x);
}
double AutoWah::minHzFrom01(double v) {
  const double x = juce::jlimit(0.0, 1.0, v);
  return kAwMinFreqLoHz * std::pow(kAwMinFreqHiHz / kAwMinFreqLoHz, x);
}
double AutoWah::maxHzFrom01(double v) {
  const double x = juce::jlimit(0.0, 1.0, v);
  return kAwMaxFreqLoHz * std::pow(kAwMaxFreqHiHz / kAwMaxFreqLoHz, x);
}
double AutoWah::qFrom01(double v) {
  const double x = juce::jlimit(0.0, 1.0, v);
  return kAwQMin * std::pow(kAwQMax / kAwQMin, x);
}

void AutoWah::prepare(double sampleRate) {
  sampleRate_ = (sampleRate > 0.0) ? sampleRate : 48000.0;
  // The one-pole coefficients (all tau laws are sample-rate exact). No heap:
  // every state is the fixed std::array Side bank + scalars (there is NO
  // delay line in this engine).
  smoothRate_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.005 * sampleRate_)));
  engageCoef_ = static_cast<float>(
      1.0 - std::exp(-1.0 / (kAwModeTauSec * sampleRate_)));
  // The detector high-pass pole (the fixed 150 Hz sidechain HP — the
  // user's first-audition law: low E/A strings must not over-trigger the
  // sweep). One-pole HP form y = a*(yPrev + x - xPrev).
  detHpCoef_ = static_cast<float>(
      std::exp(-2.0 * 3.14159265358979323846 * kAwDetectorHpHz / sampleRate_));
  reset();
  prepared_ = true;
}

void AutoWah::computeTargets() {
  // The control targets, mapped from the normalized faces of params_. Every
  // mode floor/ceiling is a WHOLE-TERM select (max/min of the user value,
  // never a multiply-by-0 — the zero-seed law: a mode change swaps the
  // ENTIRE character law, never rescales a knob). Shared by setParams (live)
  // and reset() (the cold-SNAP law).
  const int m = juce::jlimit(0, kNumModes - 1, params_.mode);
  sensT_ = juce::jlimit(0.0f, 1.0f, static_cast<float>(params_.sensitivity));

  // The envelope time constants -> one-pole coefficients (the SpringReverb
  // law: 1 - exp(-1/(tau*sr))). The Swell release floor is a whole-term max.
  const double atkMs = attackMsFrom01(params_.attack);
  double relMs = releaseMsFrom01(params_.release);
  if (m == kSwell)
    relMs = juce::jmax(relMs, kAwSwellReleaseFloorMs);
  atkCT_ = static_cast<float>(1.0 - std::exp(-1.0 / (atkMs * 1e-3 * sampleRate_)));
  relCT_ = static_cast<float>(1.0 - std::exp(-1.0 / (relMs * 1e-3 * sampleRate_)));

  // The cutoff range: the Quack resting floor is a whole-term max; the
  // inverted min/max pair is clamped at runtime (effective max >= min).
  double minHz = minHzFrom01(params_.minFreq);
  if (m == kQuack)
    minHz = juce::jmax(minHz, kAwQuackRestFloorHz);
  double maxHz = juce::jmax(maxHzFrom01(params_.maxFreq), minHz);
  logMinT_ = static_cast<float>(std::log2(minHz));
  logMaxT_ = static_cast<float>(std::log2(maxHz));

  // The effective Q: the Vowel floor / Throat ceiling are whole-term selects.
  double q = qFrom01(params_.resonance);
  if (m == kVowel)
    q = juce::jmax(q, kAwVowelQFloor);
  if (m == kThroat)
    q = juce::jmin(q, kAwThroatQCeil);
  qT_ = static_cast<float>(q);

  // The direction polarity (0 = Up, 1 = Down) and the mode output terms.
  dirMixT_ = (params_.direction == kDirectionDown) ? 1.0f : 0.0f;
  bpMixT_ = kModeTapBp[static_cast<size_t>(m)];
  lpMixT_ = kModeTapLp[static_cast<size_t>(m)];
  makeupT_ = kModeWetMakeup[static_cast<size_t>(m)];
}

void AutoWah::reset() {
  // Recompute the control targets from the CURRENT params_ first: the reset
  // law is "cold = SNAP" — a cold/restored block lands on its own targets,
  // never glides from a stale or default value.
  computeTargets();
  lastMode_ = mode_;  // the latch re-syncs with the reset (the brief's law)
  // HARD restart of EVERY state (the golden-digest churn-isolation law): the
  // envelope, the detector high-pass, the SVF integrator memories, the DC
  // blockers, AND every smoothed control SNAPS to its current target (the
  // cold-start law).
  env_ = 0.0f;
  detHpIn_ = 0.0f;
  detHpOut_ = 0.0f;
  for (auto& side : sides_) {
    side.svfIc1 = 0.0f;
    side.svfIc2 = 0.0f;
    side.dcIn = 0.0f;
    side.dcOut = 0.0f;
  }
  smoothSens_ = sensT_;
  smoothAtkC_ = atkCT_;
  smoothRelC_ = relCT_;
  smoothLogMin_ = logMinT_;
  smoothLogMax_ = logMaxT_;
  smoothQ_ = qT_;
  smoothDirMix_ = dirMixT_;
  smoothBpMix_ = bpMixT_;
  smoothLpMix_ = lpMixT_;
  smoothMakeup_ = makeupT_;
}

void AutoWah::resetModeDynamics() {
  // The LIVE mode edge (the Phaser resetModeDynamics precedent, PRNG-free):
  // AutoWah has no mode-gated dynamics to re-seed — no PRNG, no section
  // cascade. The click-free mechanism is entirely the 6 ms engagement
  // crossfade (tap mix + wet makeup) + the 5 ms control glide + the per-
  // sample coefficient recomputation from the smoothed cutoff. The
  // envelope, the SVF memories and the DC blockers are NOT touched (signal-
  // state continuity across the edge).
}

void AutoWah::setLane(int lane) { lane_ = (lane > 0) ? 1 : 0; }

void AutoWah::setParams(const Params& params) {
  params_ = params;
  // The stored axes are CLAMPED (the save-contract law: params() reports the
  // mode/direction the engine will actually run, never an out-of-range int).
  params_.mode = juce::jlimit(0, kNumModes - 1, params.mode);
  params_.direction = juce::jlimit(0, kNumDirections - 1, params.direction);
  if (prepared_) {
    computeTargets();
    const int newMode = params_.mode;
    mode_ = newMode;
    if (newMode != lastMode_) {
      lastMode_ = newMode;
      resetModeDynamics();  // the live mode edge
    }
  } else {
    mode_ = params_.mode;
    lastMode_ = mode_;
  }
}

void AutoWah::setParamsFromState(const Params& params) {
  // The non-latching restore (the Phaser/Vibrato precedent): pre-sync the
  // mode latch edge BEFORE adopting the params, so a restored Quack/Swell/
  // ... state does NOT fire resetModeDynamics over the saved values — the
  // saved numbers win. The smoothed controls AND the engagement terms snap
  // to their targets (a restored block adopts its settled level; no glide on
  // load). The envelope/SVF/DC memories are signal state, not saved params —
  // untouched here (the real load path re-prepares, which hard-resets).
  const int restoredMode = juce::jlimit(0, kNumModes - 1, params.mode);
  lastMode_ = restoredMode;
  setParams(params);
  mode_ = restoredMode;
  computeTargets();
  smoothSens_ = sensT_;
  smoothAtkC_ = atkCT_;
  smoothRelC_ = relCT_;
  smoothLogMin_ = logMinT_;
  smoothLogMax_ = logMaxT_;
  smoothQ_ = qT_;
  smoothDirMix_ = dirMixT_;
  smoothBpMix_ = bpMixT_;
  smoothLpMix_ = lpMixT_;
  smoothMakeup_ = makeupT_;
}

void AutoWah::renderSide(Side& side, float in, float g, float k, float dcCoef,
                         float& wet) {
  // --- The SVF-TPT recursion (the Cytomic a1/a2/a3 form, the NoiseGate
  // svf law). Unconditionally stable for g > 0, k = 1/Q > 0 (Zavalishin);
  // g/k are computed ONCE per sample in process() (the shared cutoff). ---
  const float a1 = 1.0f / (1.0f + g * (g + k));
  const float a2 = g * a1;
  const float a3 = g * a2;
  const float v3 = in - side.svfIc2;
  const float v1 = a1 * side.svfIc1 + a2 * v3;
  const float v2 = side.svfIc2 + a2 * side.svfIc1 + a3 * v3;
  side.svfIc1 = 2.0f * v1 - side.svfIc1;
  side.svfIc2 = 2.0f * v2 - side.svfIc2;

  // --- The passband normalization. BP: v1*k -- the raw BP peak = Q exactly
  // at EVERY Q (the SpringReverb boomScale law), so 1/Q flattens it to unity
  // unconditionally. LP: v2*min(1,k) -- the raw LP peak = Q was measured for
  // Q 2..12 (fc 200..4000 Hz), but the raw LP passband/DC gain is 1 at EVERY
  // Q (the TPT fixed point: v2 -> in), so for Q < 1 the 1/k... the 1/Q
  // factor is a pure bass LIFT, not a peak compensation: measured at the
  // Throat res-0 grid corner (Q 0.7 -> k 1.43) it drove a 0.15-amp chord to
  // peak 0.9921, over the -1 dBFS no-clip ceiling (0.891). min(1,k) keeps
  // the measured Q >= 1 regime bit-identical (k <= 1 there) and flattens
  // Q < 1. ---
  const float bpN = v1 * k;
  const float lpN = v2 * juce::jmin(1.0f, k);

  // --- The mode tap blend. Hard-skip whole-term branches when settled (the
  // epsilon-snapped endpoints are EXACT, so a settled render is bit-identical
  // to the pure-mode law — never a multiply-by-0 character gate): Vowel
  // settles on the pure BP branch, Throat/Swell on the pure LP branch,
  // Quack renders its BP-dominant 0.7/0.3 blend (and the mode-edge glide). ---
  float tap;
  if (smoothLpMix_ <= 0.0f)
    tap = bpN;
  else if (smoothBpMix_ <= 0.0f)
    tap = lpN;
  else
    tap = smoothBpMix_ * bpN + smoothLpMix_ * lpN;

  // --- The output stage (the user's first-audition law, 2026-12-15 tuning
  // wave): tanh soft clip with the kAwTanhMakeup bandpass-loss compensation
  // DRIVEN INTO the clipper -- out = tanh(makeup * tap). DEVIATION RECORD:
  // the user-note literal order (tanh FIRST, then x1.6) was measured to break
  // the house -1 dBFS knob-grid no-clip ceiling STRUCTURALLY (asymptote 1.6:
  // 0.9839/0.9825 vs 0.891 at the Throat/Swell Resonance=0 corners), so per
  // law precedence the makeup rides inside the tanh. Small-signal gain is
  // IDENTICAL (tanh(x) ~= x: the 1.6x bandpass-loss compensation at normal
  // pick levels is preserved exactly) and high-Q resonant spikes are tamed
  // with a 1.0 asymptote instead of 1.6. Structural bound: |wet| <=
  // kWetGain * maxModeMakeup * 1.0 = 2.4 (NOTE: a makeup entry > 1.0 scales
  // that asymptote above 1.0 -- the grid ceiling must pass at EVERY corner
  // after any makeup-table change; re-verified at the log-law table
  // {2.4, 1.0, 1.9, 1.0}: worst corner Throat Resonance=0 peak 0.8435 <
  // 0.891). The per-mode wet makeup + the fixed wet gain ride outside. ---
  float out = kWetGain * smoothMakeup_ * std::tanh(kAwTanhMakeup * tap);

  // --- The wet DC block (June dcTick law EXACT form: outputs = in - inPrev
  // + (0.999 - kDcCutoff*0.4)*outputsPrev; inPrev = in; out = outputs) + the
  // output guard (non-finite -> 0, clamp +-10). ---
  side.dcOut = out - side.dcIn + dcCoef * side.dcOut;
  side.dcIn = out;
  out = side.dcOut;
  if (!std::isfinite(out))
    out = 0.0f;
  wet = juce::jlimit(-10.0f, 10.0f, out);
}

void AutoWah::process(juce::AudioBuffer<float>& buffer) {
  // FTZ|DAZ FIRST (the house law): the envelope + SVF settle toward silence
  // at extreme settings (sens 0, silent input); without the guard a denormal
  // tail costs a heavy microcode penalty on x86.
  autowah::ScopedFlushDenormals denormalGuard;
  if (!prepared_)
    return;
  const int numSamples = buffer.getNumSamples();
  const int numChannels = buffer.getNumChannels();
  if (numSamples <= 0)
    return;

  const float sr = static_cast<float>(sampleRate_);
  const float invSr = 1.0f / sr;
  const float fcCeil = kAwFcCeilFrac * sr;
  // The DC-block POLE (June dcTick law: 0.999 - kDcCutoff*0.4 ~= 0.995 at
  // 48 kHz). kAwDcCutoff itself is NOT the pole.
  const float dcCoef = 0.999f - kAwDcCutoff * 0.4f;
  const float piOverSr = 3.14159265358979323846f * invSr;

  // --- The per-sample control smoothing (the house 5 ms one-pole for the
  // continuous controls + the 6 ms engagement ramp for the mode-gated output
  // terms; the kAwEpsilonSnap endpoint snap keeps settled renders bit-clean).
  // Glide ONCE per sample (both channels share the one cutoff). ---
  const auto glideControls = [this]() noexcept {
    smoothSens_ += (sensT_ - smoothSens_) * smoothRate_;
    smoothAtkC_ += (atkCT_ - smoothAtkC_) * smoothRate_;
    smoothRelC_ += (relCT_ - smoothRelC_) * smoothRate_;
    smoothLogMin_ += (logMinT_ - smoothLogMin_) * smoothRate_;
    smoothLogMax_ += (logMaxT_ - smoothLogMax_) * smoothRate_;
    smoothQ_ += (qT_ - smoothQ_) * smoothRate_;
    smoothDirMix_ += (dirMixT_ - smoothDirMix_) * smoothRate_;
    if (std::fabs(sensT_ - smoothSens_) < kAwEpsilonSnap) smoothSens_ = sensT_;
    if (std::fabs(atkCT_ - smoothAtkC_) < kAwEpsilonSnap) smoothAtkC_ = atkCT_;
    if (std::fabs(relCT_ - smoothRelC_) < kAwEpsilonSnap) smoothRelC_ = relCT_;
    if (std::fabs(logMinT_ - smoothLogMin_) < kAwEpsilonSnap) smoothLogMin_ = logMinT_;
    if (std::fabs(logMaxT_ - smoothLogMax_) < kAwEpsilonSnap) smoothLogMax_ = logMaxT_;
    if (std::fabs(qT_ - smoothQ_) < kAwEpsilonSnap) smoothQ_ = qT_;
    if (std::fabs(dirMixT_ - smoothDirMix_) < kAwEpsilonSnap) smoothDirMix_ = dirMixT_;
    smoothBpMix_ += (bpMixT_ - smoothBpMix_) * engageCoef_;
    smoothLpMix_ += (lpMixT_ - smoothLpMix_) * engageCoef_;
    smoothMakeup_ += (makeupT_ - smoothMakeup_) * engageCoef_;
    if (std::fabs(bpMixT_ - smoothBpMix_) < kAwEpsilonSnap) smoothBpMix_ = bpMixT_;
    if (std::fabs(lpMixT_ - smoothLpMix_) < kAwEpsilonSnap) smoothLpMix_ = lpMixT_;
    if (std::fabs(makeupT_ - smoothMakeup_) < kAwEpsilonSnap) smoothMakeup_ = makeupT_;
  };

  // --- The envelope follower + the shared cutoff (the SpringReverb law:
  // full-wave rectified level, direction-selective one-pole; then
  // pos = clamp01(env * drive * sens), the direction polarity glide, the
  // log-domain cutoff, the 0.45*fs clamp and g = tan(pi*fc/fs)). Returns g;
  // the caller pairs it with k = 1/smoothQ_. FEEDFORWARD: no loop, no rate
  // cap needed — the envelope's own attack/release IS the rate limiter.
  // The DETECTOR law (the user's first-audition sidechain): the raw mono
  // average goes through the FIXED 150 Hz one-pole high-pass FIRST
  // (so low strings do not over-trigger), THEN rectifies. The HP is
  // feedforward — it never taps the swept SVF (detector <- cutoff would
  // close a loop). ---
  const auto advanceCutoff = [this, fcCeil, piOverSr](
                                 float detIn) noexcept -> float {
    // The one-pole HP: y = a*(yPrev + x - xPrev).
    const float hp = detHpCoef_ * (detHpOut_ + detIn - detHpIn_);
    detHpIn_ = detIn;
    detHpOut_ = hp;
    const float level = std::fabs(hp);
    const float c = (level > env_) ? smoothAtkC_ : smoothRelC_;
    env_ += c * (level - env_);
    // The LOG drive law (the 2026-12-15 "just make it work" fix -- see the
    // kAwSensDrive comment for the dead-zone measurements and the deviation
    // record): pos = clamp01(gain * ln(1 + env*drive*sens)). The linear
    // 3.0 law was a fixed ~330-370 Hz bandpass at guitar level; the log law
    // keeps >= 1 oct of sweep at amp 0.1-0.3 while pos only pins at
    // env*drive*sens ~= 11.2 (hot pick), never at playing level.
    const float pos = juce::jlimit(
        0.0f, 1.0f,
        kAwSensLogGain * std::log1p(env_ * (kAwSensDrive * smoothSens_)));
    // The direction polarity: posEff = pos (Up) .. 1 - pos (Down), glided.
    const float posEff = pos + smoothDirMix_ * (1.0f - 2.0f * pos);
    float fc = std::exp2f(smoothLogMin_ + posEff * (smoothLogMax_ - smoothLogMin_));
    fc = juce::jlimit(kAwFcFloorHz, fcCeil, fc);
    return std::tanf(piOverSr * fc);
  };

  if (numChannels >= 2) {
    // --- Mono-chain mode: the channel-AVERAGE mono (raw, pre-detector-HP)
    // drives ONE envelope
    // and ONE cutoff; each channel's own signal runs its OWN SVF with that
    // shared cutoff (the input is NEVER routed or split) and the two wet
    // renders come out on L/R directly. FRONT-DOOR GUARD: each raw input
    // sample is replaced with 0 if non-finite BEFORE it touches any state —
    // the SVF recursion would latch a NaN permanently. Guarding
    // per-channel (not the average) keeps one bad channel from muting the
    // pair. ---
    float* ch0 = buffer.getWritePointer(0);
    float* ch1 = buffer.getWritePointer(1);
    for (int i = 0; i < numSamples; ++i) {
      glideControls();
      float a = ch0[i];
      float b = ch1[i];
      if (!std::isfinite(a)) a = 0.0f;
      if (!std::isfinite(b)) b = 0.0f;
      // The detector drive: the channel-AVERAGE mono (the house lane law —
      // the user's "sum" read as an average so the stereo level is
      // preserved), RAW (rectification happens inside advanceCutoff AFTER
      // the 150 Hz detector HP).
      const float g = advanceCutoff(0.5f * (a + b));
      const float k = 1.0f / smoothQ_;
      float wet0 = 0.0f, wet1 = 0.0f;
      renderSide(sides_[0], a, g, k, dcCoef, wet0);
      renderSide(sides_[1], b, g, k, dcCoef, wet1);
      ch0[i] = wet0;
      ch1[i] = wet1;
    }
  } else {
    // --- Stereo-chain lane: setLane(lane) picks the side's filter state
    // (0 / 1). The envelope is per-instance (each lane is its own block), so
    // it tracks this lane's signal. The front-door guard applies identically.
    Side& side = sides_[static_cast<size_t>(lane_)];
    float* ch0 = buffer.getWritePointer(0);
    for (int i = 0; i < numSamples; ++i) {
      glideControls();
      float in = ch0[i];
      if (!std::isfinite(in)) in = 0.0f;
      // RAW input to the detector (the 150 Hz HP + rectify happen inside).
      const float g = advanceCutoff(in);
      const float k = 1.0f / smoothQ_;
      float wet = 0.0f;
      renderSide(side, in, g, k, dcCoef, wet);
      ch0[i] = wet;
    }
  }
}