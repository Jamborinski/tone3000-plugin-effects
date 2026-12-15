#pragma once
// AmpTremolo: a vintage amp-tremolo block in the house duck-typed engine
// style (see Tremolo.h): prepare(double) / Params / setParams / setLane /
// process(AudioBuffer<float>&), zero heap allocations after prepare(),
// RT-safe allocation-free setParams with one-pole ramps for every smoothed
// parameter.
//
// THREE styles share ONE phase-coherent LFO (a single running phase
// accumulator; the harmonic style's high band uses the INVERTED copy of the
// same wave -- never a second free-running oscillator):
//
//   0 = Optical (Blackface; bulb/LDR): the unipolar [0,1] LFO goes through an
//       asymmetric one-pole envelope smoother (fast attack ~12 ms, slow
//       release ~50 ms -- the lamp's thermal lag), then a nonlinear response
//       pow(env, 1.8), and the gain is 1 - depth*shaped (cut-only, like the
//       optical cell). The optional soft-threshold "neon strike" knee was
//       deliberately NOT added: the spec formula stays dominant and the
//       smoother+exponent already reproduce the rounded chop without a
//       second nonlinearity to tune.
//
//   1 = Bias (Tweed; bias-vary): a soft-clipping tube stage tanh(drive*x + bias)
//       where the bias swings with the LFO scaled by depth (the class-A
//       center-point-shift mechanism). A per-channel first-order DC blocker
//       (~15 Hz high-pass) sits AFTER the waveshaper so the moving bias
//       never reaches the output. The wet path is crossfaded against the dry
//       input as a function of depth (wet amount = depth), which makes
//       depth==0 an EXACT unity pass-through (the tanh stage alone is not
//       unity at zero bias) and keeps moderate depths audible.
//
//   2 = Harmonic (Brownface; harmonic dual-band): each channel is split by a
//       Linkwitz-Riley 4th-order crossover (~600 Hz, inside the 550-650 Hz
//       spec window; the original Showman HPF measured ~636 Hz). Low band
//       gain = 1 - depth*lfo, high band gain = 1 - depth*(1 - lfo); the
//       bands are summed back -- the spec formula is authoritative and the
//       band-sum IS the output (a dry mix of the bands would cancel: JUCE
//       9's LinkwitzRileyFilter has a fixed LR4 (TPT) structure and its
//       dual-output processSample yields low+high = an ALLPASS of the
//       input, magnitude-flat but phase-rotated -- verified numerically --
//       and near the crossover a dry/wet mix eats ~6 dB). At unity gains
//       that allpass is never pointwise the input, so depth==0 needs a
//       gate: a linear 80 ms wet->x crossfade engages when the depth
//       TARGET is 0 ("bypass at depth 0"), landing bit-exact on x and
//       staying click-free in both directions (a hard gate would step by
//       up to 2x near the crossover, where the allpass phase passes
//       through 180 deg).
//
// Style switching crossfades the outgoing and incoming style paths over
// ~70 ms (both paths' states keep advancing during the fade) so a mode
// change while playing never clicks. outputGain (-24..+24 dB makeup, the
// same window as the block's In/Out) is
// converted to linear and one-pole smoothed. There is deliberately NO
// tempo sync: the repo has no host-tempo plumbing and the spec marks it
// optional.
//
// Stereo behaviour: the LFO phase is SHARED (stereo phase offset 0.0 --
// vintage amps are mono instruments), while every per-channel state (env
// smoother, DC blocker, crossover filters) is indexed by buffer channel so
// the two sides evolve independently; setLane is the contract lane hint
// (Tremolo.h parity).
#include <cmath>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>

#include "FastWaveTables.h"

class AmpTremolo {
 public:
  // Parameter ranges (shared with the UI scales).
  static constexpr double kMinRateHz = 0.5, kMaxRateHz = 12.0;
  static constexpr double kMinDepth = 0.0, kMaxDepth = 1.0;
  static constexpr double kMinGainDb = -24.0, kMaxGainDb = 24.0;
  // Style index -- UI names (KnobScale::ampTremoloStyle): 0 = Optical
  // (Blackface), 1 = Bias (Tweed), 2 = Harmonic (Brownface, dual-band).
  static constexpr int kNumStyles = 3;

  // --- fixed design constants (rationales inline) --------------------------
  // Vintage oscillator asymmetry: y = s + a*s^2 (s = sine in [-1,1]) adds a
  // 2nd harmonic -> unequal rise/fall times ("mildly distorted sinusoidal"
  // oscillator, per the vintage-trem literature). a < 0.5 keeps y monotonic
  // (slope 1 + 2*a*s >= 1 - 2a > 0) and the polynomial-in-s map of a C^1
  // sine stays C^1. 0.25 is an audible-but-gentle warp; the normalized
  // output spans exactly [0,1] (see lfo01()).
  static constexpr float kOscAsym = 0.25f;
  // Blackface envelope smoother time constants (spec windows: attack
  // 10-15 ms, release 40-60 ms) and response exponent (spec 1.8, family
  // 1.5-2).
  static constexpr float kBlackfaceAttackS = 0.012f;
  static constexpr float kBlackfaceReleaseS = 0.050f;
  static constexpr float kBlackfacePow = 1.8f;
  // Tweed tube stage: drive keeps the shaper in the gentle-saturation
  // region (spec window 1.5-3.0 linear gain into tanh); bias swing +/-1.1
  // at full depth pushes the depth peaks into even-order-harmonic
  // saturation. The wet trim ~1/drive cancels the tanh stage's small-signal
  // slope so moderate depths stay at comparable loudness to the other
  // styles (static per-style trim, the spec's first option; the slow
  // auto-makeup alternative would need a ~0.5 s envelope per channel).
  static constexpr float kTweedDrive = 2.0f;
  static constexpr float kTweedBias = 1.1f;
  static constexpr float kTweedWetTrim = 0.5f;
  // Tweed DC blocker: first-order high-pass at 15 Hz (r = exp(-2*pi*f/sr)).
  static constexpr float kTweedDcBlockHz = 15.0f;
  // Brownface crossover: LR4 at 600 Hz (spec window 550-650 Hz).
  static constexpr float kBrownfaceCrossoverHz = 600.0f;
  // Brownface depth-0 bypass: linear wet->x crossfade engaged when the depth
  // TARGET is 0 (at unity gains the LR band-sum is an allpass, never
  // pointwise the input). 80 ms: inside the style-crossfade family, fast
  // enough to feel instant, slow enough to be click-free.
  static constexpr float kBrownfaceBypassS = 0.080f;
  // Style crossfade time (spec 50-100 ms): the outgoing style keeps running
  // and the mix ramps 0 -> 1 linearly into the incoming style.
  static constexpr float kStyleCrossfadeS = 0.070f;
  // Depth ramp (~10 ms, Tremolo parity) and makeup-gain ramp (~20 ms).
  static constexpr float kDepthRampS = 0.010f;
  static constexpr float kGainRampS = 0.020f;

  void prepare(double sampleRate) {
    rate_ = static_cast<float>(sampleRate);
    if (rate_ <= 0.0f) rate_ = 48000.0f;
    // Clean reset of EVERY state path (task law): LFO phase, all smoothers,
    // the style crossfade mixer, per-channel Blackface envelopes, Tweed DC
    // blockers and Brownface crossovers. The style IDENTITY (style_) is the
    // one field that SURVIVES prepare, mirroring rateHz_/depth_/gainDb_:
    // the restore funnel pushes params BEFORE prepareBlockForChainRate runs
    // (and prepareToPlay prepares again), so wiping style_ here would boot a
    // saved Tweed/Brownface chain as Blackface. A fresh engine still starts
    // at style 0 via the NSDMI.
    phase_ = 0.0f;
    smoothedDepth_ = 0.0f;
    smoothedGain_ = 1.0f;  // unity until a non-0 dB target ramps in
    prevStyle_ = style_;
    styleMix_ = 1.0f;
    env_[0] = env_[1] = 0.0f;
    dcbX1_[0] = dcbX1_[1] = 0.0f;
    dcbY1_[0] = dcbY1_[1] = 0.0f;
    bfBypass_[0] = bfBypass_[1] = 0.0f;
    depthCoef_ = static_cast<float>(1.0 - std::exp(-1.0 / (kDepthRampS * sampleRate)));
    gainCoef_ = static_cast<float>(1.0 - std::exp(-1.0 / (kGainRampS * sampleRate)));
    styleCoef_ = 1.0f / (kStyleCrossfadeS * rate_);  // linear ramp increment
    atkCoef_ = static_cast<float>(1.0 - std::exp(-1.0 / (kBlackfaceAttackS * sampleRate)));
    relCoef_ = static_cast<float>(1.0 - std::exp(-1.0 / (kBlackfaceReleaseS * sampleRate)));
    dcbR_ = static_cast<float>(
        std::exp(-2.0 * static_cast<float>(juce::MathConstants<float>::pi) *
                 kTweedDcBlockHz / rate_));
    bfBypassCoef_ = 1.0f / (kBrownfaceBypassS * rate_);  // linear ramp increment
    // One LinkwitzRileyFilter instance per channel (state per lane), each a
    // single-channel TPT section driven through the dual-output overload.
    // maximumBlockSize is unused by the LR prepare (coeffs come from
    // sampleRate, state sizing from numChannels); 4096 covers house blocks.
    const juce::dsp::ProcessSpec spec{rate_, 4096u, 1u};
    for (auto& xf : xover_) {
      xf.prepare(spec);
      xf.setCutoffFrequency(kBrownfaceCrossoverHz);
      xf.prepare(spec);  // re-prepare after the cutoff change (coeff refresh)
      xf.reset();
    }
  }

  struct Params {
    int style = 0;             // 0 = Blackface, 1 = Tweed, 2 = Brownface
    double rateHz = 4.0;       // 0.5..12 Hz (linear; the UI knob skews it)
    double depth = 0.5;        // 0..1 (0 = exact pass-through)
    double outputGainDb = 0.0;  // -24..+24 dB makeup (same window as In/Out)
  };
  void setParams(const Params& p) {
    // Writes scalars read by process() (Tremolo.h parity): no locks, no
    // allocations, RT-safe; every knob is clamped here and one-pole ramps
    // toward these targets inside process().
    rateHz_ = juce::jlimit(kMinRateHz, kMaxRateHz, p.rateHz);
    depth_ = juce::jlimit(kMinDepth, kMaxDepth, p.depth);
    gainDb_ = juce::jlimit(kMinGainDb, kMaxGainDb, p.outputGainDb);
    gainTarget_ = juce::Decibels::decibelsToGain(
        static_cast<float>(gainDb_));
    const int s = juce::jlimit(0, kNumStyles - 1, p.style);
    if (s != style_) {
      prevStyle_ = style_;  // begin crossfading the outgoing style out
      style_ = s;
      styleMix_ = 0.0f;
    }
  }

  /** Lane hint: 0 = left side of the channel pair, 1 = right side (Tremolo.h
      parity). The stereo LFO phase offset is 0.0 by design (vintage amps are
      mono), so the hint only matters for contract completeness; the
      per-channel state arrays below keep the two sides independent. */
  void setLane(int lane) { lane_ = (lane > 0) ? 1 : 0; }

  void process(juce::AudioBuffer<float>& buffer) {
    const int numChannels = buffer.getNumChannels();
    const int numSamples = buffer.getNumSamples();
    if (numSamples == 0) return;

    // Denormal flush for the sample-at-a-time TPT crossovers: JUCE documents
    // snapToZero() for exactly this usage (juce_LinkwitzRileyFilter.h), and
    // its own block process() calls it per block. Flushes denormal state
    // values to zero -- it is NOT a reset, so filtering continuity is kept.
    xover_[0].snapToZero();
    xover_[1].snapToZero();

    const float inc = rateHz_ / rate_;
    const float dTarget = static_cast<float>(depth_);

    for (int i = 0; i < numSamples; ++i) {
      // Advance the ONE shared LFO phase (bounded, cheap wrap -- Tremolo.h
      // law). Every style reads this same phase; the Brownface high band
      // uses its inverted copy, so there is never a second free-running
      // oscillator.
      phase_ += inc;
      if (phase_ >= 1.0f) phase_ -= 1.0f;
      const float lfo01 = lfoAt(phase_);

      // One-pole ramps toward the setParams targets (zipper-free).
      smoothedDepth_ += (dTarget - smoothedDepth_) * depthCoef_;
      smoothedGain_ += (gainTarget_ - smoothedGain_) * gainCoef_;
      if (styleMix_ < 1.0f) {
        styleMix_ += styleCoef_;
        if (styleMix_ > 1.0f) styleMix_ = 1.0f;
      }

      for (int ch = 0; ch < numChannels; ++ch) {
        float* const data = buffer.getWritePointer(ch);
        const float x = data[i];
        float out = styleOutput(style_, static_cast<size_t>(ch) & 1, x, lfo01,
                                smoothedDepth_);
        if (styleMix_ < 1.0f) {
          // Style change in flight: the outgoing path keeps running (its
          // states stay alive) and the mix ramps into the incoming one.
          const float outPrev = styleOutput(prevStyle_, static_cast<size_t>(ch) & 1,
                                            x, lfo01, smoothedDepth_);
          out = outPrev + (out - outPrev) * styleMix_;
        }
        data[i] = out * smoothedGain_;
      }
    }
  }

 private:
  // Vintage oscillator: sine (FastWaveTables wavetable, max abs error
  // 1.19e-6) with a small C^1 asymmetric warp, normalized to [0,1]:
  // y = s + a*s^2 spans [a-1, a+1] monotonically for a < 0.5, so
  // (y - (a-1))/2 = 0.5*(s*(1 + a*s) + (1 - a)) spans exactly [0,1] with
  // y(-1)=0 and y(1)=1. The s^2 term is the 2nd harmonic that makes rise
  // and fall times unequal (the vintage-oscillator character).
  static float lfoAt(float phase) {
    const float s = t3k::fastwave::sinPhase(phase);
    return 0.5f * (s * (1.0f + kOscAsym * s) + (1.0f - kOscAsym));
  }

  // One style path for one channel. `depth` is the SMOOTHED depth. Only the
  // active styles' states advance (the third style's states freeze while it
  // is out of the mix; the 70 ms crossfade masks its re-entry transient).
  float styleOutput(int style, size_t chSlot, float x, float lfo01, float depth) {
    switch (style) {
      case 1: {  // Tweed (bias-vary): tanh stage + DC blocker + dry/wet blend.
        // Bias swings +/-kTweedBias around 0 with the LFO, scaled by depth
        // (2*lfo01 - 1 re-centers the [0,1] wave; the oscillator's 2nd-
        // harmonic warp leaves a small residual DC the blocker removes).
        const float bias = kTweedBias * depth * (2.0f * lfo01 - 1.0f);
        float wet = t3k::fastwave::tanhSat(kTweedDrive * x + bias);
        // First-order DC blocker AFTER the waveshaper: y = x - x1 + r*y1.
        float& x1 = dcbX1_[chSlot];
        float& y1 = dcbY1_[chSlot];
        const float d = wet - x1 + dcbR_ * y1;
        x1 = wet;
        y1 = d;
        wet = d * kTweedWetTrim;
        // Wet amount = depth: at depth 0 the blend is EXACTLY x (0*(wet-x)
        // == 0 in IEEE), which is the spec's "bypass at depth==0" option
        // expressed branch-free; at depth 1 the full shaped path runs.
        return x + depth * (wet - x);
      }
      case 2: {  // Brownface (harmonic dual-band): LR4 split + spec gains.
        float lo = 0.0f, hi = 0.0f;
        xover_[chSlot].processSample(0, x, lo, hi);
        const float gLo = 1.0f - depth * lfo01;
        const float gHi = 1.0f - depth * (1.0f - lfo01);
        // SPEC FORMULA, authoritative: the band-sum IS the output. No dry
        // mix at depth>0 -- mixing dry against the allpass-summed bands
        // cancels near the crossover (~6 dB at the test defaults; the dry
        // share interferes with the phase-rotated band-sum).
        const float wet = gLo * lo + gHi * hi;
        // Depth-0 bypass gate (the task-sanctioned "bypass at depth 0"):
        // at unity gains the LR dual-output sums to an ALLPASS of x (see the
        // header note), so depth==0 needs a gate to be pointwise exact. The
        // gate is a linear wet->x crossfade driven by the depth TARGET: it
        // lands bit-exact on x, and every depth change glides (a hard gate
        // would step by up to 2x near the crossover, where the allpass
        // phase passes through 180 deg).
        float& bm = bfBypass_[chSlot];
        const float bmTarget = (depth_ == 0.0f) ? 1.0f : 0.0f;
        if (bm < bmTarget) {
          bm += bfBypassCoef_;
          if (bm > bmTarget) bm = bmTarget;
        } else if (bm > bmTarget) {
          bm -= bfBypassCoef_;
          if (bm < bmTarget) bm = bmTarget;
        }
        if (bm >= 1.0f) return x;     // depth 0: bit-exact pass-through
        if (bm <= 0.0f) return wet;   // depth > 0: pure spec band-sum
        return wet + bm * (x - wet);  // crossfading
      }
      default: {  // Blackface (optical): asymmetric envelope + pow response.
        float& e = env_[chSlot];
        const float target = lfo01;
        // Asymmetric one-pole: fast attack (lamp strike), slow release (lamp
        // cooldown). Coefficients from prepare(); the target comparison is
        // per-sample so the smoothing tracks the LFO both ways.
        e += (target - e) * (target > e ? atkCoef_ : relCoef_);
        const float shaped = std::pow(e, kBlackfacePow);
        // Cut-only gain in [1-depth, 1]: depth 0 is EXACTLY unity (no trim
        // rides this path -- level parity across styles is handled by the
        // Tweed wet trim and the Brownface band-sum's natural level).
        return x * (1.0f - depth * shaped);
      }
    }
  }

  float rate_ = 48000.0f;
  float phase_ = 0.0f;  // 0..1 shared LFO phase (the ONE oscillator)
  float rateHz_ = 4.0f;
  float depth_ = 0.5f;
  float gainDb_ = 0.0f;
  float gainTarget_ = 1.0f;  // linear makeup-gain target (smoothed toward)
  int style_ = 0;
  int prevStyle_ = 0;
  float styleMix_ = 1.0f;  // 0 = all prev, 1 = all current
  float smoothedDepth_ = 0.0f;
  float smoothedGain_ = 1.0f;
  float env_[2] = {0.0f, 0.0f};        // Blackface per-channel envelope
  float dcbX1_[2] = {0.0f, 0.0f};      // Tweed DC blocker: wet x[n-1]
  float dcbY1_[2] = {0.0f, 0.0f};      // Tweed DC blocker: y[n-1]
  float bfBypass_[2] = {0.0f, 0.0f};   // Brownface depth-0 bypass crossfade (per channel)
  juce::dsp::LinkwitzRileyFilter<float> xover_[2];  // Brownface per-channel LR4
  int lane_ = 0;  // side-of-pair hint (contract; stereo offset is 0.0 by design)
  float depthCoef_ = 0.5f;
  float gainCoef_ = 0.5f;
  float styleCoef_ = 0.01f;
  float atkCoef_ = 0.5f;
  float relCoef_ = 0.5f;
  float dcbR_ = 0.99f;
  float bfBypassCoef_ = 0.01f;  // Brownface bypass linear ramp increment/sample
};