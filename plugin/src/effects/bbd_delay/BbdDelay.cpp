#include "BbdDelay.h"

#include <algorithm>
#include <cmath>

void BbdDelay::prepare(double sampleRate) {
  sampleRate_ = sampleRate;

  // Build all coefficient tables (LUTs, allpass, FIR, post-filter, biquads).
  coeffs_.buildAll();

  // Prepare the DSP components.
  allpassL_.setCoeffs(coeffs_.allpass);
  allpassR_.setCoeffs(coeffs_.allpass);
  allpassL_.prepare();
  allpassR_.prepare();

  kernelL_.prepare(2 * static_cast<int>(sampleRate) + kDelayLineHeadroom,
                   coeffs_.fir, coeffs_.post);
  kernelR_.prepare(2 * static_cast<int>(sampleRate) + kDelayLineHeadroom,
                   coeffs_.fir, coeffs_.post);

  modL_.prepare(coeffs_.modLut, sampleRate);
  modR_.prepare(coeffs_.modLut, sampleRate);

  biquadBank_.prepare(coeffs_.biquadBank);
  biquadBankR_.prepare(coeffs_.biquadBank);

  // Apply the current params to the control values.
  setParams(params_);

  reset();
  prepared_ = true;
}

void BbdDelay::reset() {
  allpassL_.reset();
  allpassR_.reset();
  kernelL_.reset();
  kernelR_.reset();
  modL_.reset();
  modR_.reset();
  biquadBank_.reset();
  biquadBankR_.reset();
}

void BbdDelay::setLane(int lane) { lane_ = (lane > 0) ? 1 : 0; }

void BbdDelay::setParams(const Params& params) {
  Params p = params;
  p.mode = juce::jlimit(0, kNumModes - 1, p.mode);
  p.time = juce::jlimit(0.0, 1.0, p.time);
  p.feedback = juce::jlimit(0.0, 1.0, p.feedback);
  p.tone = juce::jlimit(0.0, 1.0, p.tone);
  p.modRate = juce::jlimit(0.0, 1.0, p.modRate);
  p.modDepth = juce::jlimit(0.0, 1.0, p.modDepth);
  p.width = juce::jlimit(0.0, 1.0, p.width);
  p.grain = juce::jlimit(0.0, 1.0, p.grain);
  p.dirt = juce::jlimit(0.0, 1.0, p.dirt);
  params_ = p;

  if (!prepared_)
    return;

  // --- Param → control mapping ---

  // time → delay in samples: the knob spans 0..2 s — 0 samples at time=0,
  // 2·sampleRate (2.0 s) at time=1, linear in the knob position. The 2 s
  // delay line (sized to 2·sampleRate + headroom in prepare()) always holds
  // it; the read clamps the FIR window + mod so it never reads OOB.
  // Must stay in lockstep with scales::bbdDelayTimeMs() in plugin/ui/core/
  // KnobScale.h (the Time face displays ms(t) = t·2000 of this same mapping).
  const double lineSize = 2.0 * sampleRate_ + kDelayLineHeadroom;
  const double maxDelay = std::min(2.0 * sampleRate_, lineSize - 64.0 - 1.0);
  delaySamples_ = static_cast<float>(juce::jlimit(0.0, maxDelay, p.time * maxDelay));

  // feedback → loop gain 0..0.99. The 0–100 % knob (scales::bbdDelayFeedback
  // in plugin/ui/core/KnobScale.h) maps linearly to 0→0.99. The 0.99 cap is a
  // hard safety limit: a gain-1.0 loop is marginally stable and would ring
  // forever; 0.99 keeps the tail strictly decaying while long (0.99^n ->
  // ~100+ audible repeats).
  feedbackGain_ = static_cast<float>(juce::jlimit(0.0, 0.99, p.feedback * 0.99));

  // tone → biquad bank index + damping amount.
  biquadBank_.setTone(p.tone);
  biquadBankR_.setTone(p.tone);

  // modRate → mod-LUT update rate.
  modL_.setRate(p.modRate);
  modR_.setRate(p.modRate);

  // modDepth → warble depth (scales the mod-LUT output amplitude).
  modL_.setDepth(p.modDepth);
  modR_.setDepth(p.modDepth);

  // width → Haas sample offset: 0 at width=0, kMaxHaasSamples (~0.5 ms L/R
  // split) at width=1. The L/R lanes read the delay line shifted by ±haasOff
  // (see process), so the wet L/R genuinely differ instead of the old dead
  // cross-feed (the lanes are mono, so readL == readR and the cross-feed
  // only acted as a level gain).
  haasOff_ = static_cast<int>(kMaxHaasSamples * p.width);

  // grain → allpass coloration scale (0 = true bypass, 1 = full BBD smear).
  allpassScale_ = static_cast<float>(p.grain);

  // dirt → soft-clip drive.
  dirtDrive_ = static_cast<float>(p.dirt);
}

void BbdDelay::process(juce::AudioBuffer<float>& buffer) {
  if (!prepared_)
    return;

  const int numChannels = buffer.getNumChannels();
  const int numSamples = buffer.getNumSamples();

  const float* inL = buffer.getReadPointer(0);
  const float* inR = (numChannels > 1) ? buffer.getReadPointer(1) : inL;
  float* outL = buffer.getWritePointer(0);
  float* outR = (numChannels > 1) ? buffer.getWritePointer(1) : outL;

  for (int i = 0; i < numSamples; ++i) {
    const float xL = inL[i];
    const float xR = inR[i];

    // 1. Write allpass (coloration, grain-gated) — applied before writing
    //    to the delay line. grain=0 is a true bypass (x passes untouched).
    const float apL = allpassL_.process(xL, allpassScale_);
    const float apR = allpassR_.process(xR, allpassScale_);

    // 2. Read from the delay line (FIR fractional read + post-filter).
    //    The mod generator produces the read-position perturbation. The Haas
    //    lane shift moves this lane's read position: lane 0 (L) reads
    //    haasOff samples EARLIER in the line (delay + haasOff), lane 1 (R)
    //    haasOff samples LATER (delay − haasOff). Both stay causal: the read
    //    is always ≥1 sample behind the write position, and DelayKernel::read
    //    clamps the total delay to [1, lineSize − 65].
    const float modL = modL_.next();
    const float modR = modR_.next();

    const float haasShift = (lane_ > 0) ? -static_cast<float>(haasOff_) :
                                        static_cast<float>(haasOff_);
    const float readL = kernelL_.read(delaySamples_ + haasShift, modL);
    const float readR = kernelR_.read(delaySamples_ + haasShift, modR);

    // 3. Feedback tap: scale the read signal by the feedback gain.
    const float fbL = readL * feedbackGain_;
    const float fbR = readR * feedbackGain_;

    // 4. Biquad damping bank (tone) — applied to the feedback path.
    //    Separate banks for L and R to avoid stereo cross-corruption.
    const float dampL = biquadBank_.process(fbL);
    const float dampR = biquadBankR_.process(fbR);

    // 5. Soft-clip (dirt) — tanh-like saturation on the feedback path.
    const float clipL = softClip(dampL, dirtDrive_);
    const float clipR = softClip(dampR, dirtDrive_);

    // 6. Write the (colored, damped, clipped) feedback into the delay line.
    kernelL_.write(apL + clipL);
    kernelR_.write(apR + clipR);

    // 7. Wet level trim. The stereo width is the Haas read offset applied in
    //    step 2 (each lane's kernel reads its own shifted position), so no
    //    cross-feed is needed here. kWetLevel restores the wet path to a
    //    nominal level (it is the echo copy the house Mix blends against the
    //    dry signal; a boost would over-drive the 74%-feedback loop and clip).
    float wetL = readL * kWetLevel;
    float wetR = readR * kWetLevel;

    // 8. Write wet to output (with a safety clamp).
    wetL = (wetL > 10.0f) ? 10.0f : (wetL < -10.0f) ? -10.0f : wetL;
    wetR = (wetR > 10.0f) ? 10.0f : (wetR < -10.0f) ? -10.0f : wetR;
    if (!std::isfinite(wetL)) wetL = 0.0f;
    if (!std::isfinite(wetR)) wetR = 0.0f;
    outL[i] = wetL;
    outR[i] = wetR;
  }
}
