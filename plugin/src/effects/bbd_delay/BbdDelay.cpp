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

  // Mode-wave rate constants (sample-rate dependent; every hard-skipped mode
  // consumer reads these -- M0 never touches them).
  pumpPhaseInc_ = static_cast<float>(kPumpHz / sampleRate);  // cycles/sample
  // Warped: one-pole toward the walk target (~90 ms time constant -- round-5
  // strengthening from 350 ms: the old glide was so slow the walk added
  // ~0.2 cents of pitch motion under the wow sine. At 90 ms the walk peak
  // slope is kWarpMaxSamples/(0.09*sr) ~ 4 cents -- still ~60x under the
  // 0.25-sample/sample mod slew cap, and a one-pole is continuous by
  // construction, so the click-free discipline stands).
  warpCoef_ = 1.0f - std::exp(-1.0f / (0.09f * static_cast<float>(sampleRate)));
  // Warm: the one-pole warmth LPF on the feedback path (the gentle
  // kWarmLpfHz corner; |H| <= 1 keeps the loop bounded by the 0.99 cap at
  // every tone position).
  warmA_ = 1.0f - std::exp(-2.0f * static_cast<float>(M_PI) *
                               static_cast<float>(kWarmLpfHz) /
                               static_cast<float>(sampleRate));
  // Splice: ~kSpliceDropPerSec LCG thresholds per second + a ~1.5 ms notch-gain
  // one-pole (the notch is click-free by construction).
  spliceDropThreshold_ = static_cast<uint32_t>(juce::jlimit(
      1.0, 4294967295.0, kSpliceDropPerSec * 4294967295.0 / sampleRate));
  spliceCoef_ = 1.0f - std::exp(-1.0f / (0.0015f * static_cast<float>(sampleRate)));
  // Tap spine: the toggle-gain one-pole (kTapGainTauMs).
  tapGainCoef_ = 1.0f - std::exp(
      -1.0f / static_cast<float>(kTapGainTauMs * 0.001 * sampleRate));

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
  // Mode wave: the mode-gated dynamics reset with everything else (the
  // setParams modeChanged edge resets them too), and the latch re-syncs to
  // the stored mode -- prepare() calls setParams(params_) BEFORE this, so a
  // cold engine never fires an entry seed.
  lastMode_ = params_.mode;
  resetModeDynamics();
  // Tap spine: a reset is a cold start -- snap the tap glides and gains to
  // their goals (the glide law only guards LIVE moves, same as P8).
  delay2Live_ = delay2Goal_;
  glide2Left_ = 0;
  delay3Live_ = delay3Goal_;
  glide3Left_ = 0;
  mainGate_ = mainGateTarget_;
  tap2Gain_ = tap2On_ ? tap2Level_ : 0.0f;
  tap3Gain_ = tap3On_ ? tap3Level_ : 0.0f;
}

void BbdDelay::setParamsFromState(const Params& params) {
  // NON-LATCHING restore (the TapeEcho/RackDelay precedent): pre-sync the
  // mode latch edge so a restored Chip/Grit/... state does NOT re-fire its
  // entry seed over the user's saved values -- the saved numbers win.
  lastMode_ = juce::jlimit(0, kNumModes - 1, params.mode);
  setParams(params);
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
  p.time2 = juce::jlimit(0.0, 1.0, p.time2);
  p.time3 = juce::jlimit(0.0, 1.0, p.time3);
  p.level2 = juce::jlimit(0.0, 1.0, p.level2);
  p.level3 = juce::jlimit(0.0, 1.0, p.level3);
  p.tap1 = (p.tap1 >= 0.5) ? 1.0 : 0.0;
  p.tap2 = (p.tap2 >= 0.5) ? 1.0 : 0.0;
  p.tap3 = (p.tap3 >= 0.5) ? 1.0 : 0.0;

  // Mode wave: a LIVE transition into a different mode re-seeds the entry set
  // ONCE (applyEntrySeed is the single source of truth) and resets every
  // mode-gated dynamics state. The latch updates AFTER the edge check (the
  // TapeEcho law), so a same-mode reselect never re-fires; restore paths go
  // through setParamsFromState, which pre-syncs the latch (never fires).
  if (p.mode != lastMode_) {
    applyEntrySeed(p, p.mode);
    resetModeDynamics();
  }
  lastMode_ = p.mode;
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

  // Tap spine: the tap delays share the main time mapping (same maxDelay) and
  // the same P8 glide law (cold = snap, live = linear glide over kTimeSlewMs).
  // The toggles arm a gain target (level or 0) that process()'s one-pole
  // glides toward -- cold engines snap, so set-then-render stays exact.
  delay2Goal_ = static_cast<float>(juce::jlimit(0.0, maxDelay, p.time2 * maxDelay));
  delay3Goal_ = static_cast<float>(juce::jlimit(0.0, maxDelay, p.time3 * maxDelay));
  tap1On_ = p.tap1 >= 0.5;
  tap2On_ = p.tap2 >= 0.5;
  tap3On_ = p.tap3 >= 0.5;
  mainGateTarget_ = tap1On_ ? 1.0f : 0.0f;
  tap2Level_ = tap2On_ ? static_cast<float>(p.level2) : 0.0f;
  tap3Level_ = tap3On_ ? static_cast<float>(p.level3) : 0.0f;
  if (!delayWarm_) {
    delay2Live_ = delay2Goal_;
    glide2Left_ = 0;
    delay3Live_ = delay3Goal_;
    glide3Left_ = 0;
    mainGate_ = mainGateTarget_;
    tap2Gain_ = tap2Level_;
    tap3Gain_ = tap3Level_;
  } else {
    glide2Left_ = std::max(1, static_cast<int>(std::lround(sampleRate_ * kTimeSlewMs * 0.001)));
    glide2Step_ = (delay2Goal_ - delay2Live_) / static_cast<float>(glide2Left_);
    glide3Left_ = glide2Left_;
    glide3Step_ = (delay3Goal_ - delay3Live_) / static_cast<float>(glide3Left_);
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

  // modDepth → warble depth (scales the wow AND jitter amplitudes). Warm
  // rides a dialed-back warble (mode-gated constant swap -- every other mode
  // maps the IDENTICAL pre-wave value).
  const double depthCmd =
      (p.mode == kWarm) ? p.modDepth * kWarmWarbleScale : p.modDepth;
  modL_.setDepth(depthCmd);
  modR_.setDepth(depthCmd);
  modDepthF_ = static_cast<float>(p.modDepth);  // Warped: walk amplitude scale

  // width → Haas sample offset: 0 at width=0, kMaxHaasSamples (~0.5 ms L/R
  // split) at width=1. The L/R lanes read the delay line shifted by ±haasOff
  // (see process), so the wet L/R genuinely differ instead of the old dead
  // cross-feed (the lanes are mono, so readL == readR and the cross-feed
  // only acted as a level gain).
  haasOff_ = static_cast<int>(kMaxHaasSamples * p.width);

  // grain → BBD grain scale: write-allpass coloration, the S&H hold blend
  // (P4c) and the noise level (P4a). 0 = clean digital (all three bypassed,
  // bit-exact); 1 = full BBD grain. Warm floors the grain (the gentle-grain
  // mode law -- every other mode maps the IDENTICAL pre-wave value).
  grain_ = (p.mode == kWarm)
               ? std::max(static_cast<float>(p.grain), kWarmGrainFloor)
               : static_cast<float>(p.grain);

  // Mode wave: the active mode + the mode-gated control swaps. Chip runs the
  // slower virtual clock (8 kHz hold -- the deliberate re-aliasing IS the
  // mode character; the ShHoldImagesStayOutOfTheHarshBand law guards the
  // default grain path, which stays on kVirtualClockDiv).
  mode_ = p.mode;
  shDiv_ = (p.mode == kChip) ? kChipClockDiv : kVirtualClockDiv;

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
    // Tap spine glides (the same P8 linear law; no-ops at rest, so all-off
    // renders stay bit-identical).
    if (glide2Left_ > 0) {
      delay2Live_ += glide2Step_;
      if (--glide2Left_ == 0)
        delay2Live_ = delay2Goal_;
    }
    if (glide3Left_ > 0) {
      delay3Live_ += glide3Step_;
      if (--glide3Left_ == 0)
        delay3Live_ = delay3Goal_;
    }
    // Tap toggle-gain glides: one-pole toward the target with an endpoint
    // snap, so an off tap settles at EXACTLY 0 and the hard-skip below can
    // collapse the wet read to the main read bit-identically (ToggleIsClickFree).
    // T1 main-read gate: the SAME one-pole + endpoint-snap law -- at rest-ON
    // it settles at EXACTLY 1.0f (the wet read is readL bit-identically) and
    // at rest-OFF at EXACTLY 0.0f (the term is hard-skipped below). Feedback
    // reads readL directly and is UNAFFECTED by the gate.
    if (mainGate_ != mainGateTarget_) {
      mainGate_ += tapGainCoef_ * (mainGateTarget_ - mainGate_);
      if (std::fabs(mainGateTarget_ - mainGate_) < 1e-5f)
        mainGate_ = mainGateTarget_;
    }
    if (tap2Gain_ != tap2Level_) {
      tap2Gain_ += tapGainCoef_ * (tap2Level_ - tap2Gain_);
      if (std::fabs(tap2Level_ - tap2Gain_) < 1e-5f)
        tap2Gain_ = tap2Level_;
    }
    if (tap3Gain_ != tap3Level_) {
      tap3Gain_ += tapGainCoef_ * (tap3Level_ - tap3Gain_);
      if (std::fabs(tap3Level_ - tap3Gain_) < 1e-5f)
        tap3Gain_ = tap3Level_;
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
    float mod = modL_.next();  // non-const: Warped adds the walk on top
    // Warped: the organic random walk rides ON TOP of the wow sine (the
    // hard-skip law -- M0's mod is exactly modL_.next()).
    if (mode_ == kWarped)
      mod += advanceWarpWalk(warpA_, warpTargetA_, warpCntA_, warpSeedA_);
    const float haasShift = (lane_ > 0) ? -static_cast<float>(haasOff_) :
                                         static_cast<float>(haasOff_);
    const float readL = kernelL_.read(delaySamples_ + haasShift, mod);
    // Tap reads: the SAME windowed-sinc kernel at the tap delays, sharing the
    // same mod offset, summed into the wet read BEFORE the grain/S&H blend.
    // They NEVER feed back (step 3 taps the main readL only -- the LTI
    // stability bound is preserved). Hard-skipped when a tap is off and its
    // glide gain has snapped to zero: the default all-off sum collapses to
    // the main read EXACTLY (readMixL == readL, bit-identical).
    // T1 gate on the MAIN read term: at rest-ON (gate == 1.0f exactly) the
    // term enters EXACTLY as the pre-T1 engine (readMixL = readL, zero
    // arithmetic -- the golden digest stays bit-identical); during the toggle
    // glide the term fades with the gate; at rest-OFF the term is
    // hard-skipped (excluded, never multiplied).
    float readMixL;
    if (mainGate_ >= 1.0f)
      readMixL = readL;
    else if (mainGate_ > 0.0f)
      readMixL = mainGate_ * readL;
    else
      readMixL = 0.0f;
    if (tap2On_ || tap2Gain_ > 0.0f)
      readMixL += tap2Gain_ * kernelL_.read(delay2Live_ + haasShift, mod);
    if (tap3On_ || tap3Gain_ > 0.0f)
      readMixL += tap3Gain_ * kernelL_.read(delay3Live_ + haasShift, mod);
    float readR = 0.0f;
    float readMixR = 0.0f;
    float modRv = 0.0f;
    float dblL = 0.0f, dblR = 0.0f;
    if (stereo) {
      modRv = modR_.next();
      if (mode_ == kWarped)
        modRv += advanceWarpWalk(warpB_, warpTargetB_, warpCntB_, warpSeedB_);
      readR = kernelR_.read(delaySamples_ + haasShift, modRv);
      if (mainGate_ >= 1.0f)
        readMixR = readR;
      else if (mainGate_ > 0.0f)
        readMixR = mainGate_ * readR;
      else
        readMixR = 0.0f;
      if (tap2On_ || tap2Gain_ > 0.0f)
        readMixR += tap2Gain_ * kernelR_.read(delay2Live_ + haasShift, modRv);
      if (tap3On_ || tap3Gain_ > 0.0f)
        readMixR += tap3Gain_ * kernelR_.read(delay3Live_ + haasShift, modRv);
      // Doubler: two ensemble voices locked to the main time at ±0.7% --
      // read-only adds on the SAME kernel/mod, wet side only (the loop and
      // the feedback stay on the main read).
      if (mode_ == kDoubler) {
        dblL = kernelL_.read(delaySamples_ * (1.0f + kDoublerDetune) + haasShift, mod) +
               kernelL_.read(delaySamples_ * (1.0f - kDoublerDetune) + haasShift, mod);
        dblR = kernelR_.read(delaySamples_ * (1.0f + kDoublerDetune) + haasShift, modRv) +
               kernelR_.read(delaySamples_ * (1.0f - kDoublerDetune) + haasShift, modRv);
      }
    }

    // 2b. P4c sample-and-hold grain: the read is held between virtual-clock
    //     ticks (every shDiv_ samples -- kVirtualClockDiv for every mode but
    //     Chip, which runs the slower kChipClockDiv -- one shared clock for
    //     both lanes like a real chip) and the held↔interpolated pair is
    //     blended DIRECTLY by grain (blend law, lessons.md:8 -- no gain
    //     stages). The held value is what the wet output sees, like a real
    //     chip's output stage. grain=0 → pure interpolated read (exact
    //     bypass). The taps ride the SAME blend (readMix is what gets held).
    // Chip: mode-internal GRAIN FLOOR (2026-12 clean-canvas round) -- the S&H
    // hold blend and the clock feed-through ride max(knob grain,
    // kChipGrainFloor), so Chip sounds like a clocked chip with Grain at 0%
    // and raising Grain deepens it monotonically. Whole-term select: every
    // other mode (M0 included) uses grain_ EXACTLY. The write-side allpass and
    // the noise bed stay knob-gated in every mode (the P21 exact-bypass law is
    // untouched), and the feedback taps the interpolated read BEFORE the
    // blend, so the floor cannot destabilize the loop (it stays LTI).
    const float shGrain = (mode_ == kChip) ? std::max(grain_, kChipGrainFloor)
                                           : grain_;
    const bool tick = (++shCounter_ >= shDiv_);
    if (tick) {
      shCounter_ = 0;
      heldL_ = readMixL;
      if (stereo)
        heldR_ = readMixR;
      if (mode_ == kChip) {
        // Clock feed-through: one grain-coupled burst per hold tick -- the
        // slower chip clock leaking into the output stage (the extra PRNG
        // draw happens ONLY in Chip mode, so M0's noise sequence is
        // bit-identical).
        noiseState_ ^= noiseState_ << 13;
        noiseState_ ^= noiseState_ >> 17;
        noiseState_ ^= noiseState_ << 5;
        const float uc =
            static_cast<float>(static_cast<int32_t>(noiseState_ >> 8)) *
                (1.0f / 8388608.0f) - 1.0f;
        chipFeed_ = uc * kChipFeedAmp * shGrain;  // floor: always-on at Grain 0
      }
    }
    const float shL = shGrain * heldL_ + (1.0f - shGrain) * readMixL;
    const float shR = stereo ? (shGrain * heldR_ + (1.0f - shGrain) * readMixR) : shL;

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
    //    stays fully audible. Pump rides a compandor gain on this tap only
    //    (downward-only sine, click-free by construction); the phase advances
    //    once per sample here so both lanes share one transport.
    float pumpComp = 1.0f;
    float fbL;
    if (mode_ == kPump) {
      pumpPhase_ += pumpPhaseInc_;
      if (pumpPhase_ >= 1.0f)
        pumpPhase_ -= 1.0f;
      pumpComp =
          1.0f - kPumpDepth * (0.5f + 0.5f * std::sin(6.2831853f * pumpPhase_));
      fbL = readL * feedbackGain_ * pumpComp;
    } else {
      fbL = readL * feedbackGain_;  // the original law
    }

    // 4. Lowpass damper bank (tone = brightness) — applied to the feedback
    //    path. Separate banks for L and R to avoid stereo cross-corruption.
    const float dampL = biquadBank_.process(fbL);

    // 5. Soft-clip (dirt) — tanh-like saturation on the feedback path.
    //    Grit swaps in extra drive + wavefold with a MODE-INTERNAL drive
    //    floor (kGritDriveFloor: the fold engages at Dirt 0; boundedness is
    //    the wavefold cap, the same law the old dirt-0.8 seed rode); Warm
    //    swaps in the always-on warm stage -- the one-pole warmth LPF then
    //    the slope-limited asymmetric clip at max(dirt, kWarmDriveFloor),
    //    unit small-signal gain so the loop stays bounded by the 0.99 cap at
    //    every tone (Dirt adds saturation on top). Every other mode runs the
    //    IDENTICAL pre-wave softClip.
    float clipL;
    if (mode_ == kGrit) {
      const float driven =
          dampL * kGritDrive * (0.5f + 0.5f * std::max(dirtDrive_, kGritDriveFloor));
      clipL = std::nearbyint(waveFold(driven, kGritFoldT) * 0.5f *
                             kGritQuantScale) /
              kGritQuantScale;
    } else if (mode_ == kWarm) {
      warmL_ += warmA_ * (dampL - warmL_);
      clipL = softClipWarm(warmL_, std::max(dirtDrive_, kWarmDriveFloor));
    } else {
      clipL = softClip(dampL, dirtDrive_);
    }

    // 6. Write the (colored, damped, clipped) feedback + noise into the line.
    //    Splice adds the print-through ghost: the previous sample's write
    //    leaks back at kPrintThroughGain (the TapeEcho printMem law).
    float writeL = apL + clipL + noise;
    if (mode_ == kSplice) {
      writeL += kPrintThroughGain * printMemL_;
      printMemL_ = writeL;
    }
    kernelL_.write(writeL);

    // Splice dropout envelope -- ONE update per sample (the gain applies to
    // BOTH lanes like a shared tape fault): LCG-scheduled deep notches,
    // one-pole smoothed so the notch is click-free by construction.
    float notch = 1.0f;
    if (mode_ == kSplice) {
      if (spliceNotchLeft_ > 0) {
        if (--spliceNotchLeft_ == 0)
          spliceNotchTarget_ = 1.0f;
      } else if ((spliceLcg_ = spliceLcg_ * 1664525u + 1013904223u) <
                 spliceDropThreshold_) {
        const int ms = 8 + static_cast<int>(spliceLcg_ % 28u);  // 8..35 ms
        spliceNotchLeft_ =
            std::max(1, static_cast<int>(ms * sampleRate_ / 1000.0));
        spliceNotchTarget_ = kSpliceNotchFloor;
      }
      spliceNotchCur_ += spliceCoef_ * (spliceNotchTarget_ - spliceNotchCur_);
      notch = spliceNotchCur_;
    }

    // Wet stage (every mode add is a hard-skipped whole-term swap; M0 falls
    // through to wetL = shL * kWetLevel -- bit-identical to the pre-wave law).
    float wetL = shL;
    if (mode_ == kDoubler)
      wetL += kDoublerVoiceGain * dblL;
    wetL *= notch;
    if (mode_ == kChip)
      wetL += chipFeed_;
    if (mode_ == kLoFi) {
      if (++lofiCntL_ >= kLoFiZohDiv) {
        lofiCntL_ = 0;
        lofiHoldL_ = wetL;
      }
      wetL = lofiQuant(lofiHoldL_);
    }
    // Grit (round 6): the coarse clip + quantization stage on the WET OUTPUT
    // path -- the first echo (the loudest, earliest sound the ear A/Bs, and
    // the whole signal at 100% mix) comes out audibly coarse. Output-side
    // only; the feedback loop keeps the write-path fold for the stability
    // law. Hard-skipped whole-term swap like every other mode add (M0 and
    // the other modes never touch this).
    if (mode_ == kGrit)
      wetL = gritWetStage(wetL, dirtDrive_);
    wetL *= kWetLevel;

    if (stereo) {
      const float xR = inR[i];
      const float apR = allpassR_.process(xR, grain_);
      const float dampR = biquadBankR_.process(readR * feedbackGain_ * pumpComp);
      float clipR;
      if (mode_ == kGrit) {
        const float driven =
            dampR * kGritDrive * (0.5f + 0.5f * std::max(dirtDrive_, kGritDriveFloor));
        clipR = std::nearbyint(waveFold(driven, kGritFoldT) * 0.5f *
                               kGritQuantScale) /
                kGritQuantScale;
      } else if (mode_ == kWarm) {
        warmR_ += warmA_ * (dampR - warmR_);
        clipR = softClipWarm(warmR_, std::max(dirtDrive_, kWarmDriveFloor));
      } else {
        clipR = softClip(dampR, dirtDrive_);
      }
      float writeR = apR + clipR + noise;
      if (mode_ == kSplice) {
        writeR += kPrintThroughGain * printMemR_;
        printMemR_ = writeR;
      }
      kernelR_.write(writeR);

      float wetR = shR;
      if (mode_ == kDoubler)
        wetR += kDoublerVoiceGain * dblR;
      wetR *= notch;
      if (mode_ == kChip)
        wetR += chipFeed_;
      if (mode_ == kLoFi) {
        if (++lofiCntR_ >= kLoFiZohDiv) {
          lofiCntR_ = 0;
          lofiHoldR_ = wetR;
        }
        wetR = lofiQuant(lofiHoldR_);
      }
      if (mode_ == kGrit)
        wetR = gritWetStage(wetR, dirtDrive_);
      wetR *= kWetLevel;

      // 8. Write wet to output (with a safety clamp).
      wetL = (wetL > 10.0f) ? 10.0f : (wetL < -10.0f) ? -10.0f : wetL;
      wetR = (wetR > 10.0f) ? 10.0f : (wetR < -10.0f) ? -10.0f : wetR;
      if (!std::isfinite(wetL)) wetL = 0.0f;
      if (!std::isfinite(wetR)) wetR = 0.0f;
      outL[i] = wetL;
      outR[i] = wetR;
    } else {
      // 7/8. Mono: outR aliases outL (P9) -- wetR mirrors wetL so the clamp
      // below is a no-op copy, bit-identical to the pre-wave structure.
      const float wetR = wetL;
      wetL = (wetL > 10.0f) ? 10.0f : (wetL < -10.0f) ? -10.0f : wetL;
      (void)wetR;
      if (!std::isfinite(wetL)) wetL = 0.0f;
      outL[i] = wetL;
    }
  }
}
