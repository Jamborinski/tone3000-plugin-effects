#include "Vibrato.h"
#include "VDenormals.hpp"
#include "FastWaveTables.h"

#include <cmath>

namespace fw = t3k::fastwave;

//==============================================================================
// Vibrato — the dedicated pitch-vibrato block
//==============================================================================

// The two-segment log rate law: 0..0.5 maps kVibRateMinHz -> kVibRateNoonHz,
// 0.5..1 maps kVibRateNoonHz -> kVibRateMaxHz (both anchors exact; a single
// log law 0.1..10 would center at 1.0 Hz, not the approved 1.6).
double Vibrato::rateHzFrom01(double v) {
  const double x = juce::jlimit(0.0, 1.0, v);
  if (x <= 0.5)
    return kVibRateMinHz * std::pow(kVibRateNoonHz / kVibRateMinHz, x * 2.0);
  return kVibRateNoonHz * std::pow(kVibRateMaxHz / kVibRateNoonHz, (x - 0.5) * 2.0);
}

// One-pole low-pass coefficient from a cutoff (house law): 1 - exp(-2*pi*f/sr).
float Vibrato::toneCoefFromHz(double hz, double sr) {
  return static_cast<float>(1.0 - std::exp(-2.0 * 3.14159265358979323846 *
                                            juce::jlimit(20.0, sr * 0.45, hz) / sr));
}

void Vibrato::prepare(double sampleRate) {
  sampleRate_ = (sampleRate > 0.0) ? sampleRate : 48000.0;
  smoothRate_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.005 * sampleRate_)));
  offsetCoef_ =
      static_cast<float>(1.0 - std::exp(-1.0 / (kOffsetTauSec * sampleRate_)));
  randomCoef_ = static_cast<float>(1.0 - std::exp(-1.0 / (kRandomTauSec * sampleRate_)));
  dampCoef_ = toneCoefFromHz(kClassicDampHz, sampleRate_);
  excursion_ = static_cast<float>(kVibMaxExcursionMs * sampleRate_ * 0.001);

  // Allocate for MAX (the 14 ms base time + the excursion + the interp guard
  // at 192 kHz); never realloc. The *2 half-laws the JuneChorus sizing.
  const int length = static_cast<int>(kLineMaxDelayMs * sampleRate_ * 0.001) * 2;
  for (auto& side : sides_) {
    side.line.assign(static_cast<size_t>(length), 0.0f);
    side.length = length;
  }

  // Tape drift table (the TapeEcho Drifter law, built ONCE): fixed-seed
  // xorshift32 fill -> circular 64-wide moving-average smoothing -> peak
  // renormalise -- a band-limited random walk reproducible across runs (the
  // golden digest stays stable). A distinct seed than TapeEcho's 0x7A11DE0u:
  // this table is Vibrato's own drift, not a shared pattern.
  {
    constexpr int kMaWidth = 64;
    std::uint32_t s = kDriftSeed;
    for (int i = 0; i < kDriftTableSize; ++i) {
      s ^= s << 13; s ^= s >> 17; s ^= s << 5;
      driftTable_[static_cast<size_t>(i)] =
          static_cast<float>(static_cast<int32_t>(s)) * (1.0f / 2147483648.0f);
    }
    std::array<float, kDriftTableSize> smoothed{};
    float run = 0.0f;
    for (int i = 0; i < kMaWidth; ++i)
      run += driftTable_[static_cast<size_t>(i)];
    for (int i = 0; i < kDriftTableSize; ++i) {
      smoothed[static_cast<size_t>(i)] = run / static_cast<float>(kMaWidth);
      run += driftTable_[static_cast<size_t>((i + kMaWidth) & (kDriftTableSize - 1))] -
             driftTable_[static_cast<size_t>(i)];
    }
    float peak = 0.0f;
    for (float v : smoothed) peak = std::max(peak, std::fabs(v));
    const float invPeak = peak > 0.0f ? 1.0f / peak : 0.0f;
    for (int i = 0; i < kDriftTableSize; ++i)
      driftTable_[static_cast<size_t>(i)] = smoothed[static_cast<size_t>(i)] * invPeak;
  }

  reset();
  prepared_ = true;
}

void Vibrato::reset() {
  // Recompute the control targets from the CURRENT params_ first: the reset
  // law is "cold = SNAP" (the BbdDelay P8 law) -- a cold/restored block lands
  // on its own targets, never glides from a stale or default value (and the
  // header member defaults are unit-dead; only computeTargets makes them
  // meaningful at this sampleRate_).
  computeTargets();
  lastMode_ = mode_;  // the latch re-syncs with the reset (the brief's law)
  // HARD restart of EVERY state (the golden-digest churn-isolation law):
  // the line memories, the interp z1, the DC blocks, the tone/damp states,
  // all LFO/wow/flutter/drift phases, the S&H state AND the PRNG seeds, and
  // every smoothed control SNAPS to its current target (the cold-start law:
  // a restored/cold block never glides from a stale value). writePos restarts
  // at the June priming (length-1) so the first reads wrap identically to a
  // fresh prepare().
  for (size_t k = 0; k < sides_.size(); ++k) {
    auto& side = sides_[k];
    std::fill(side.line.begin(), side.line.end(), 0.0f);
    side.writePos = (side.length > 0) ? side.length - 1 : 0;
    side.z1 = 0.0f;
    side.lastOut = 0.0f;
    side.dcIn = 0.0f;
    side.dcOut = 0.0f;
    side.toneZ = 0.0f;
    side.vibSmooth = timeTarget_;
    resetSideDynamics(side, (k == 1) ? kRandomSeed1 : kRandomSeed0);
  }
  smoothHz_ = hzTarget_;
  smoothDepth_ = depthTarget_;
  smoothSpread_ = spreadTarget_;
  smoothToneCoef_ = toneCoefTarget_;
  smoothFb_ = fbTarget_;
  time_ = timeTarget_;
  // The damp ramp snaps to its endpoint (the cold-start law; resetModeDynamics
  // -- the LIVE mode edge -- deliberately leaves it to the glide).
  dampMix_ = (mode_ == kClassic) ? 1.0f : 0.0f;
}

void Vibrato::resetSideDynamics(Side& side, std::uint32_t seed) {
  // The mode-gated state only (the LFO/wow/flutter/drift phases + the S&H
  // state + the PRNG seeds): a mode change must never inherit another mode's
  // walk phase. The smoothed controls, the interp/DC memories and the damp
  // ramp are NOT touched (they are transition smoothers, not mode dynamics).
  side.phaseBase = 0.0f;
  side.wowPhase = 0.0f;
  side.flutterPhase = 0.0f;
  side.wowPhase2 = 0.0f;
  side.driftPhase = 0.0f;
  side.shPhase = 0.0f;
  side.shTick = 0;
  side.shPrng = seed;  // the xorshift32 state (a 0 state is a fixed point --
                       // this assignment IS the Random-mode seed law; without
                       // it shHold stays 0 and the mode has no modulation)
  // First hold drawn IMMEDIATELY (the dead-time law): without it the first
  // redraw lands 4/rate s in -- 2.5 s at the 0.5 dial -- and short renders / 
  // guards measure a dead mode (measured 2026-12-15: identical digests and a
  // noise-floor step rate until this draw existed).
  side.shPrng ^= side.shPrng << 13;
  side.shPrng ^= side.shPrng >> 17;
  side.shPrng ^= side.shPrng << 5;
  side.shHold = static_cast<float>(static_cast<int32_t>(side.shPrng)) *
                (1.0f / 2147483648.0f);
  side.shSmooth = 0.0f;
  side.dampZ = 0.0f;
}

void Vibrato::setLane(int lane) { lane_ = (lane > 0) ? 1 : 0; }

void Vibrato::computeTargets() {
  // The control targets, mapped from the normalized faces of params_ (the
  // floors/ceils overlay the user value by their real laws -- spread = max
  // select, depth = additive with clamp, tone = multiplicative ceiling; no
  // knob is re-seeded: the zero-seed law). Shared by setParams (live) and
  // reset() (the cold SNAP law).
  hzTarget_ = static_cast<float>(rateHzFrom01(params_.rate));

  // --- The mode-gated floor/ceiling select (whole-term; a multiply-by-0
  // would change the settled law's bit pattern) ---
  float depthFloor = 0.0f;
  float spreadFloor = 0.0f;
  float toneCeil = 1.0f;  // the tone law is high=brighter, so the Tape
                          // darkening overlay is a CEILING (min), never a
                          // floor (a floor would BRIGHTEN)
  switch (params_.mode) {
    case kClassic: depthFloor = kClassicDepthFloor; break;
    case kTape:
      depthFloor = kTapeDepthFloor;
      toneCeil = kTapeToneCeil;
      break;
    case kModern:
      depthFloor = kModernDepthFloor;
      spreadFloor = kModernSpreadFloor;
      break;
    case kRandom: depthFloor = kRandomDepthFloor; break;
    default: break;
  }
  const float userDepth = juce::jlimit(0.0f, 1.0f, static_cast<float>(params_.depth));
  const float userSpread = juce::jlimit(0.0f, 1.0f, static_cast<float>(params_.spread));
  const float userTone = juce::jlimit(0.0f, 1.0f, static_cast<float>(params_.tone));
  depthTarget_ = juce::jlimit(0.0f, 1.0f, userDepth + depthFloor);
  spreadTarget_ = juce::jmax(userSpread, spreadFloor) * kSpreadMaxCycles;
  toneCoefTarget_ = toneCoefFromHz(
      kToneMinHz * std::pow(kToneMaxHz / kToneMinHz,
                            static_cast<double>(juce::jlimit(0.0f, 1.0f, userTone * toneCeil))),
      sampleRate_);
  fbTarget_ = juce::jlimit(0.0f, 1.0f, static_cast<float>(params_.feedback)) * kMaxFeedback;

  const double baseMs = kVibMinDelayMs +
                        (kVibMaxDelayMs - kVibMinDelayMs) *
                            juce::jlimit(0.0, 1.0, params_.time);
  timeTarget_ = static_cast<float>(baseMs * sampleRate_ * 0.001);
}

void Vibrato::setParams(const Params& params) {
  params_ = params;
  // The stored mode is CLAMPED (the JuneChorus save-contract law: params()
  // reports the mode the engine will actually run, never an out-of-range int).
  params_.mode = juce::jlimit(0, kNumModes - 1, params.mode);
  if (prepared_) {
    computeTargets();
    const int newMode = params_.mode;
    mode_ = newMode;
    if (newMode != lastMode_) {
      lastMode_ = newMode;
      resetModeDynamics();  // the live mode edge: clear the mode-gated state
    }
  } else {
    mode_ = params_.mode;
    lastMode_ = mode_;
  }
}

void Vibrato::setParamsFromState(const Params& params) {
  // The non-latching restore (the JuneChorus/BbdDelay precedent): pre-sync the
  // mode latch edge BEFORE adopting the params, so a restored Tape/Modern/
  // Random state does NOT fire resetModeDynamics over the saved values -- the
  // saved numbers win and the mode-gated state stays clean from the first
  // sample. The damp ramp snaps to the restored mode's endpoint (a restored
  // block adopts its settled level; no glide on load).
  const int restoredMode = juce::jlimit(0, kNumModes - 1, params.mode);
  lastMode_ = restoredMode;
  setParams(params);
  mode_ = restoredMode;
  dampMix_ = (restoredMode == kClassic) ? 1.0f : 0.0f;
}

void Vibrato::process(juce::AudioBuffer<float>& buffer) {
  vibrato::ScopedFlushDenormals denormalGuard;
  if (!prepared_)
    return;
  const int numSamples = buffer.getNumSamples();
  const int numChannels = buffer.getNumChannels();
  if (numSamples <= 0 || sides_[0].length <= 0)
    return;

  // The shared-rate LFO step (cycles/sample), re-derived per block: the rate
  // smoothing below glides smoothHz_, so the step is recomputed every sample.
  const float sr = static_cast<float>(sampleRate_);
  // The DC-block POLE (June dcTick law: 0.999 - kDcCutoff * 0.4 ~= 0.995 at
  // 48 kHz). kDcCutoff itself is NOT the pole -- using it raw turns the
  // blocker into a first-difference highpass (~-25 dB at 440 Hz, measured).
  const float dcCoef = 0.999f - kDcCutoff * 0.4f;

  // The per-side render: the LFO shape for THIS side (mode branch, hard-skip),
  // the June-quality interpolated read, the DC block, the tone one-pole and
  // the (Classic-only) damping stage. in is the (already averaged) drive.
  auto renderSide = [&](Side& side, bool isRight, float in, float& out) {
    const float off = isRight ? smoothSpread_ : 0.0f;

    // --- The shared carrier phase + the per-side LFO value ---
    // (the phase itself is advanced once per sample in the block loop below;
    // the shape is evaluated at phase + off for the right side).
    float lfo = 0.0f;
    const float ph = side.phaseBase + off;  // set by the caller each sample
    switch (mode_) {
      case kClassic:
      case kModern: {
        // Clean sine (the Modern twin: same shape, no damping stage; the
        // hard-skip keeps the Modern render bit-identical to a bare sine LFO).
        lfo = fw::sinPhase(ph - std::floor(ph));
        break;
      }
      case kTape: {
        // Triangle (the June nextTri law, evaluated ANALYTICALLY on the shared
        // phase so the per-side spread offset stays exact -- the monotone
        // [0,2) walker form is bit-equivalent in waveform and rate) + the
        // always-on wow/flutter 3-sine sum (the TapeEcho law) + the drift walk
        // (the TapeEcho quarter-depth law, per-side offset read).
        float t = std::fmod(ph * 2.0f, 2.0f);
        if (t < 0.0f) t += 2.0f;
        const float tri = (t < 1.0f) ? (t * 2.0f - 1.0f) : (3.0f - t * 2.0f);
        const float wow = fw::sinPhase(side.wowPhase + off);
        const float mid = fw::sinPhase(side.flutterPhase + off);  // the 0.7 Hz mid
        const float flut = fw::sinPhase(side.wowPhase2 + off);    // the 4.3 Hz flutter
        const float wf = kTapeWowWeight * wow + kTapeMidWeight * mid +
                         kTapeFlutterWeight * flut;
        float dp = (side.driftPhase + off) * static_cast<float>(kDriftTableSize);
        dp -= std::floor(dp / static_cast<float>(kDriftTableSize)) *
              static_cast<float>(kDriftTableSize);
        const int idx = static_cast<int>(dp) & (kDriftTableSize - 1);
        const float frac = dp - static_cast<float>(idx);
        const float a = driftTable_[static_cast<size_t>(idx)];
        const float b = driftTable_[static_cast<size_t>((idx + 1) & (kDriftTableSize - 1))];
        const float drift = a + frac * (b - a);
        lfo = kTapeTriWeight * tri +
              kTapeWowSumWeight * wf +
              kTapeDriftFinalWeight * drift;
        break;
      }
      case kRandom: {
        // Sample-and-hold warble: the hold target redraws at rate/4 Hz from a
        // FIXED-SEED xorshift32 (per side), one-pole smoothed at ~25 ms. The
        // smoothing coefficient switch at the mode edge rides the 5 ms control
        // smoothing; the first hold starts at 0 (deterministic reset).
        if (side.shTick != static_cast<int>(std::floor(side.shPhase))) {
          side.shTick = static_cast<int>(std::floor(side.shPhase));
          side.shPrng ^= side.shPrng << 13;
          side.shPrng ^= side.shPrng >> 17;
          side.shPrng ^= side.shPrng << 5;
          side.shHold = static_cast<float>(static_cast<int32_t>(side.shPrng)) *
                        (1.0f / 2147483648.0f);
        }
        side.shSmooth += randomCoef_ * (side.shHold - side.shSmooth);
        lfo = side.shSmooth;
        break;
      }
      default:
        lfo = 0.0f;
        break;
    }

    // --- The depth law: additive around the base, +-excursion_ at depth 1 ---
    // The 1 ms glide (offsetCoef_) absorbs the mode-shape step at a live edge
    // (the click-free law) and is snapped by reset().
    const float target = time_ + smoothDepth_ * lfo * excursion_;
    side.vibSmooth += offsetCoef_ * (target - side.vibSmooth);

    // --- The write: the feedback recirculates the last raw line read into the
    // line input (loop gain < 1; NO clip inside the loop -- the bounded-finite
    // law). Push-then-pop (the JuneChorus order). ---
    const float lineInput = in + smoothFb_ * side.lastOut;
    side.line[static_cast<size_t>(side.writePos)] = lineInput;
    const int nextWrite = side.writePos + 1;
    side.writePos = (nextWrite < side.length) ? nextWrite : 0;

    // --- The read: June-quality interp with the DC-restore trick + the
    // negative-offset-safe modular wrap ---
    const float offset = side.vibSmooth;
    const float floored = std::floor(offset);
    const float frac = offset - floored;
    int readPos = side.writePos - static_cast<int>(floored);
    readPos %= side.length;
    if (readPos < 0) readPos += side.length;
    int prev = readPos - 1;
    if (prev < 0) prev += side.length;
    float raw = side.line[static_cast<size_t>(prev)] +
                side.line[static_cast<size_t>(readPos)] * (1.0f - frac);
    // out = raw - (1-frac)*z1; z1 = out (the June DC-restore law).
    raw -= (1.0f - frac) * side.z1;
    side.z1 = raw;
    side.lastOut = raw;  // the feedback loop tap (the raw read, pre-DC/tone)

    // --- The wet path: DC block (June dcTick law) -> tone one-pole (HIGH =
    // brighter) -> the Classic damping stage (dampMix_ ramp-gated, hard-skipped
    // at exactly 0.0) ---
    float wet = raw - side.dcIn + dcCoef * side.dcOut;
    side.dcIn = raw;
    side.dcOut = wet;
    side.toneZ += smoothToneCoef_ * (wet - side.toneZ);
    wet = side.toneZ;
    if (dampMix_ != 0.0f) {
      side.dampZ += dampCoef_ * (wet - side.dampZ);
      const float a = kClassicDampAmount * dampMix_;
      wet = (1.0f - a) * wet + a * side.dampZ;
    }
    wet = std::isfinite(wet) ? juce::jlimit(-10.0f, 10.0f, wet * kWetGain) : 0.0f;
    out = wet;
  };

  if (numChannels >= 2) {
    // Mono-chain lane: the AVERAGE drives BOTH sides (the JuneChorus law); the
    // two wet renders come out on L/R directly (the spread IS the width).
    for (int i = 0; i < numSamples; ++i) {
      // The control smoothing (block-level, once per sample).
      smoothHz_ += (hzTarget_ - smoothHz_) * smoothRate_;
      smoothDepth_ += (depthTarget_ - smoothDepth_) * smoothRate_;
      smoothSpread_ += (spreadTarget_ - smoothSpread_) * smoothRate_;
      smoothToneCoef_ += (toneCoefTarget_ - smoothToneCoef_) * smoothRate_;
      smoothFb_ += (fbTarget_ - smoothFb_) * smoothRate_;
      time_ += (timeTarget_ - time_) * smoothRate_;
      // The damp ramp (the mode-edge transition smoother; snaps at the
      // endpoints so a settled render is bit-clean and Classic is exact).
      const float dampTarget = (mode_ == kClassic) ? 1.0f : 0.0f;
      dampMix_ += (dampTarget - dampMix_) * smoothRate_;
      if (std::fabs(dampMix_ - dampTarget) < 1e-6f)
        dampMix_ = dampTarget;
      // The shared carrier phase (cycles) + the Random redraw phase.
      const float hzStep = smoothHz_ / sr;
      auto& s0 = sides_[0];
      auto& s1 = sides_[1];
      s0.phaseBase += hzStep;
      s0.phaseBase -= std::floor(s0.phaseBase);
      s1.phaseBase = s0.phaseBase;
      s0.shPhase += hzStep / static_cast<float>(kRandomRedrawDiv);
      s1.shPhase = s0.shPhase;
      // The Tape fixed-rate phases (the TapeEcho law: 0.05 / 0.7 / 4.3 Hz).
      s0.wowPhase += static_cast<float>(kTapeWowHz / sampleRate_);
      s0.wowPhase -= std::floor(s0.wowPhase);
      s0.flutterPhase += static_cast<float>(kTapeMidHz / sampleRate_);
      s0.flutterPhase -= std::floor(s0.flutterPhase);
      s0.wowPhase2 += static_cast<float>(kTapeFlutterHz / sampleRate_);
      s0.wowPhase2 -= std::floor(s0.wowPhase2);
      s0.driftPhase += static_cast<float>(kTapeDriftHz / sampleRate_);
      s0.driftPhase -= std::floor(s0.driftPhase);
      s1.wowPhase = s0.wowPhase;
      s1.flutterPhase = s0.flutterPhase;
      s1.wowPhase2 = s0.wowPhase2;
      s1.driftPhase = s0.driftPhase;
      // The drive: the channels' average (never routed or split).
      const float avg = 0.5f * (buffer.getSample(0, i) + buffer.getSample(1, i));
      float wet0 = 0.0f, wet1 = 0.0f;
      renderSide(s0, false, avg, wet0);
      renderSide(s1, true, avg, wet1);
      buffer.setSample(0, i, wet0);
      buffer.setSample(1, i, wet1);
    }
  } else {
    // Stereo-chain lane: this lane is mono; the lane hint picks the side.
    Side& side = sides_[static_cast<size_t>(lane_)];
    for (int i = 0; i < numSamples; ++i) {
      smoothHz_ += (hzTarget_ - smoothHz_) * smoothRate_;
      smoothDepth_ += (depthTarget_ - smoothDepth_) * smoothRate_;
      smoothSpread_ += (spreadTarget_ - smoothSpread_) * smoothRate_;
      smoothToneCoef_ += (toneCoefTarget_ - smoothToneCoef_) * smoothRate_;
      smoothFb_ += (fbTarget_ - smoothFb_) * smoothRate_;
      time_ += (timeTarget_ - time_) * smoothRate_;
      const float dampTarget = (mode_ == kClassic) ? 1.0f : 0.0f;
      dampMix_ += (dampTarget - dampMix_) * smoothRate_;
      if (std::fabs(dampMix_ - dampTarget) < 1e-6f)
        dampMix_ = dampTarget;
      const float hzStep = smoothHz_ / sr;
      side.phaseBase += hzStep;
      side.phaseBase -= std::floor(side.phaseBase);
      // The Random redraw phase advances with the carrier (rate/4 Hz).
      side.shPhase += hzStep / static_cast<float>(kRandomRedrawDiv);
      const bool isRight = (lane_ > 0);
      // The Tape fixed-rate phases (the TapeEcho law: 0.05 / 0.7 / 4.3 Hz).
      side.wowPhase += static_cast<float>(kTapeWowHz / sampleRate_);
      side.wowPhase -= std::floor(side.wowPhase);
      side.flutterPhase += static_cast<float>(kTapeMidHz / sampleRate_);
      side.flutterPhase -= std::floor(side.flutterPhase);
      side.wowPhase2 += static_cast<float>(kTapeFlutterHz / sampleRate_);
      side.wowPhase2 -= std::floor(side.wowPhase2);
      side.driftPhase += static_cast<float>(kTapeDriftHz / sampleRate_);
      side.driftPhase -= std::floor(side.driftPhase);
      float wet = 0.0f;
      renderSide(side, isRight, buffer.getSample(0, i), wet);
      buffer.setSample(0, i, wet);
    }
    // NOTE: in the 1ch path each lane runs ITS side's state; the stereo-chain
    // pair stays coherent because both lanes advance the same rate laws from
    // their own resets, and the spread's per-side phase offset (renderSide's
    // `off` term) separates the sides on lane 1 -- the two lanes of a stereo
    // chain get the two ends of the spread, the JuneChorus lane law.
  }
}