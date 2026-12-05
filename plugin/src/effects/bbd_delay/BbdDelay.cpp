#include "BbdDelay.h"

#include <algorithm>
#include <cmath>

void BbdDelay::prepare(double sampleRate) {
  sampleRate_ = sampleRate;

  // Build all coefficient tables (LUTs, allpass, windowed-sinc FIR, Tone bank).
  coeffs_.buildAll(sampleRate);

  // Prepare the DSP components.
  allpassL_.setCoeffs(coeffs_.allpass);
  allpassR_.setCoeffs(coeffs_.allpass);
  allpassL_.prepare();
  allpassR_.prepare();

  kernelL_.prepare(2 * static_cast<int>(sampleRate) + kDelayLineHeadroom,
                   coeffs_.fir);
  kernelR_.prepare(2 * static_cast<int>(sampleRate) + kDelayLineHeadroom,
                   coeffs_.fir);

  modL_.prepare(coeffs_.modLut, sampleRate);
  modR_.prepare(coeffs_.modLut, sampleRate);

  biquadBank_.prepare(coeffs_.biquadBank);
  biquadBankR_.prepare(coeffs_.biquadBank);

  // Apply the current params to the control values. The flag MUST be up
  // first: setParams() skips its params->control mapping (and so never
  // computes delayGoalSamples_) while !prepared_. With the old ordering a
  // cold engine that nobody called setParams() on ran at the stale
  // 480-sample member default -- a 10 ms delay at 48 kHz, inaudible as an
  // echo -- until the first knob write armed the mapping (user m01721
  // "doesn't actually delay until the Time knob gets moved"). reset()
  // below re-snaps the cold glide state, so a (re)prepare never glides.
  prepared_ = true;
  setParams(params_);

  reset();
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
  // P8: a reset is a cold start -- snap the live delay to the goal (the glide
  // law only guards LIVE knob moves, never engine restarts) and re-arm.
  delaySamples_ = delayGoalSamples_;
  glideLeft_ = 0;
  delayWarm_ = false;
  // P4c/P4a: clear the S&H hold state and re-seed the noise PRNG so the
  // next render is deterministic from the same params (ResetIsClean).
  shCounter_ = 0;
  heldL_ = 0.0f;
  heldR_ = 0.0f;
  noiseState_ = 0x1234ABCDu;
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
  delayGoalSamples_ = static_cast<float>(juce::jlimit(0.0, maxDelay, p.time * maxDelay));
  if (!delayWarm_) {
    // COLD engine (prepare/reset, or params set before the first process()):
    // snap instead of gliding, so set-then-render flows are exact and every
    // existing test/render stays bit-identical. Only live mid-stream knob
    // moves glide (P8).
    delaySamples_ = delayGoalSamples_;
    glideLeft_ = 0;
  } else {
    // P8 house law (Delay.h kTimeSlewMs / StudioDelay slewSamples = sr*0.024):
    // arm a linear glide from the CURRENT live position to the new goal over
    // kTimeSlewMs. Repeated setParams calls re-arm from the live position, so
    // a continuous knob drag tracks the face with ~kTimeSlewMs of lag instead
    // of crawling for seconds (the 0.25 smp/sample rate cap took up to 8 s
    // across the 2 s range -- user m01003).
    glideLeft_ = std::max(1, static_cast<int>(std::lround(sampleRate_ * kTimeSlewMs * 0.001)));
    glideStep_ = (delayGoalSamples_ - delaySamples_) / static_cast<float>(glideLeft_);
  }

  // feedback → loop gain 0..0.99. The 0–100 % knob (scales::bbdDelayFeedback
  // in plugin/ui/core/KnobScale.h) maps linearly to 0→0.99. The 0.99 cap is a
  // hard safety limit: a gain-1.0 loop is marginally stable and would ring
  // forever; 0.99 keeps the tail strictly decaying while long (0.99^n ->
  // ~100+ audible repeats).
  feedbackGain_ = static_cast<float>(juce::jlimit(0.0, 0.99, p.feedback * 0.99));

  // tone → lowpass damper bank index (Tone = brightness: 0 = dark/400 Hz,
  // 1 = bright/12 kHz). No damping scalar (P2): the Fb knob owns the decay.
  biquadBank_.setTone(p.tone);
  biquadBankR_.setTone(p.tone);

  // modRate → wow rate (0.5..8 Hz, the dominant layer) + jitter update rate.
  modL_.setRate(p.modRate);
  modR_.setRate(p.modRate);

  // modDepth → warble depth (scales the wow AND jitter amplitudes).
  modL_.setDepth(p.modDepth);
  modR_.setDepth(p.modDepth);

  // width → Haas sample offset: 0 at width=0, kMaxHaasSamples (~0.5 ms L/R
  // split) at width=1. The L/R lanes read the delay line shifted by ±haasOff
  // (see process), so the wet L/R genuinely differ instead of the old dead
  // cross-feed (the lanes are mono, so readL == readR and the cross-feed
  // only acted as a level gain).
  haasOff_ = static_cast<int>(kMaxHaasSamples * p.width);

  // grain → BBD grain scale: write-allpass coloration, the S&H hold blend
  // (P4c) and the noise level (P4a). 0 = clean digital (all three bypassed,
  // bit-exact); 1 = full BBD grain.
  grain_ = static_cast<float>(p.grain);

  // dirt → soft-clip drive.
  dirtDrive_ = static_cast<float>(p.dirt);

  // P4a noise scale: kBbdNoiseAmp·sqrt(1-g²) so the ACCUMULATED steady-state
  // floor (per-pass σ / sqrt(1-g²) · kWetLevel) stays ≈ -57 dBFS at every
  // feedback setting, at/below the sibling BbdChorus -54 dBFS ceiling.
  noiseScale_ = kBbdNoiseAmp *
                std::sqrt(std::max(0.0, 1.0 - static_cast<double>(feedbackGain_) * feedbackGain_));
}

void BbdDelay::process(juce::AudioBuffer<float>& buffer) {
  if (!prepared_)
    return;

  const int numChannels = buffer.getNumChannels();
  const int numSamples = buffer.getNumSamples();
  // P9: 1-ch lane blocks (the stereo chain runs one mono instance per lane)
  // skip the entire R path -- it is bit-identical to the L path there
  // (inR==inL, identical state, outR aliases outL), so halving the per-sample
  // read cost loses nothing. A 2-ch buffer computes both.
  const bool stereo = numChannels > 1;

  const float* inL = buffer.getReadPointer(0);
  const float* inR = stereo ? buffer.getReadPointer(1) : inL;
  float* outL = buffer.getWritePointer(0);
  float* outR = stereo ? buffer.getWritePointer(1) : outL;

  for (int i = 0; i < numSamples; ++i) {
    // P8 house law: glide the live delay toward the goal over kTimeSlewMs
    // (linear ramp armed in setParams; the read position moves continuously,
    // never teleports). At rest (glideLeft_ == 0) this is a no-op, so rendered
    // output is bit-identical; setParams() snaps while the engine is cold.
    if (glideLeft_ > 0) {
      delaySamples_ += glideStep_;
      if (--glideLeft_ == 0)
        delaySamples_ = delayGoalSamples_;  // land exactly (no float drift)
    }
    delayWarm_ = true;

    const float xL = inL[i];

    // 1. Write allpass (coloration, grain-gated) — applied before writing
    //    to the delay line. grain=0 is a true bypass (x passes untouched).
    const float apL = allpassL_.process(xL, grain_);

    // 2. Read from the delay line (windowed-sinc fractional read). The mod
    //    generator produces the read-position perturbation (slow wow +
    //    slew-limited jitter). The Haas lane shift moves this lane's read
    //    position: lane 0 (L) reads haasOff samples EARLIER in the line
    //    (delay + haasOff), lane 1 (R) haasOff samples LATER (delay -
    //    haasOff). Both stay causal: DelayKernel::read clamps the total
    //    delay to [1, lineSize - 65].
    const float mod = modL_.next();
    const float haasShift = (lane_ > 0) ? -static_cast<float>(haasOff_) :
                                         static_cast<float>(haasOff_);
    const float readL = kernelL_.read(delaySamples_ + haasShift, mod);
    float readR = 0.0f;
    if (stereo) {
      const float modR = modR_.next();
      readR = kernelR_.read(delaySamples_ + haasShift, modR);
    }

    // 2b. P4c sample-and-hold grain: the read is held between virtual-clock
    //     ticks (every kVirtualClockDiv samples, one shared clock for both
    //     lanes like a real chip) and the held↔interpolated pair is blended
    //     DIRECTLY by grain (blend law, lessons.md:8 -- no gain stages). The
    //     held value is what the feedback tap and the wet output see, like a
    //     real chip's output stage. grain=0 → pure interpolated read (exact
    //     bypass).
    const bool tick = (++shCounter_ >= kVirtualClockDiv);
    if (tick) {
      shCounter_ = 0;
      heldL_ = readL;
      if (stereo)
        heldR_ = readR;
    }
    const float shL = grain_ * heldL_ + (1.0f - grain_) * readL;
    const float shR = stereo ? (grain_ * heldR_ + (1.0f - grain_) * readR) : shL;

    // 2c. P4a accumulating BBD noise: one deterministic draw per sample,
    //     added at the WRITE so it recirculates and the tails get
    //     progressively noisier like a real chip. grain-gated (grain=0 =
    //     clean digital silence) and scaled by sqrt(1-g²) so the accumulated
    //     floor stays ≈ -57 dBFS at every feedback setting.
    noiseState_ ^= noiseState_ << 13;
    noiseState_ ^= noiseState_ >> 17;
    noiseState_ ^= noiseState_ << 5;
    const float u = static_cast<float>(static_cast<int32_t>(noiseState_ >> 8)) *
                        (1.0f / 8388608.0f) - 1.0f;
    const float noise = u * grain_ * noiseScale_;

    // 3. Feedback tap: scale the read by the feedback gain. The recirculation
    //    taps the INTERPOLATED read, not the S&H-blended one: the hold is a
    //    periodically time-varying element, and keeping it out of the loop
    //    makes the loop strictly LTI with |loop| <= 0.99·|LPF|·|FIR| < 1 at
    //    every Tone (W2 stability sweep). With the hold IN the loop, fb=100% /
    //    tone=100% grew ~6%/generation via sampled-data inter-sample peaking.
    //    The wet output still sees the grain-blended read, so the staircasing
    //    stays fully audible.
    const float fbL = readL * feedbackGain_;

    // 4. Lowpass damper bank (tone = brightness) — applied to the feedback
    //    path. Separate banks for L and R to avoid stereo cross-corruption.
    const float dampL = biquadBank_.process(fbL);

    // 5. Soft-clip (dirt) — tanh-like saturation on the feedback path.
    const float clipL = softClip(dampL, dirtDrive_);

    // 6. Write the (colored, damped, clipped) feedback + noise into the line.
    kernelL_.write(apL + clipL + noise);

    float wetL = shL * kWetLevel;

    if (stereo) {
      const float xR = inR[i];
      const float apR = allpassR_.process(xR, grain_);
      const float clipR = softClip(biquadBankR_.process(readR * feedbackGain_), dirtDrive_);
      kernelR_.write(apR + clipR + noise);
    }

    // 7. Wet level trim. The stereo width is the Haas read offset applied in
    //    step 2 (each lane's kernel reads its own shifted position), so no
    //    cross-feed is needed here. kWetLevel keeps the wet path at a nominal
    //    level (it is the echo copy the house Mix blends against the dry
    //    signal; a boost would over-drive the 74%-feedback loop and clip).
    float wetR = shR * kWetLevel;

    // 8. Write wet to output (with a safety clamp).
    wetL = (wetL > 10.0f) ? 10.0f : (wetL < -10.0f) ? -10.0f : wetL;
    wetR = (wetR > 10.0f) ? 10.0f : (wetR < -10.0f) ? -10.0f : wetR;
    if (!std::isfinite(wetL)) wetL = 0.0f;
    if (!std::isfinite(wetR)) wetR = 0.0f;
    outL[i] = wetL;
    if (stereo)
      outR[i] = wetR;
  }
}
