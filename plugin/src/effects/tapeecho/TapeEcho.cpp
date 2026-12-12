#include "TapeEcho.h"

#include "FastWaveTables.h"

#include <algorithm>
#include <cmath>

namespace fw = t3k::fastwave;

namespace {
constexpr double kTwoPi = 6.283185307179586;

// 1-pole coefficient for a one-pole at the given Hz (Nyquist-safe).
double poleCoef(double hz, double sr) {
  return 1.0 - std::exp(-kTwoPi * std::min(hz, sr * 0.24) / sr);
}
}  // namespace

//==============================================================================
// TapeEcho
//==============================================================================
void TapeEcho::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
  capacity_ = static_cast<int>(std::lround(kMaxCapacityMs * sampleRate_ / 1000.0)) + 64;

  juce::dsp::ProcessSpec spec;
  spec.sampleRate = sampleRate_;
  spec.maximumBlockSize = 1024;
  spec.numChannels = 1;
  for (auto& line : lines_) {
    line.setMaximumDelayInSamples(capacity_);
    line.prepare(spec);
  }

  spring_.prepare(sampleRate_);

  setParams(params_);
  reset();
  prepared_ = true;
}

void TapeEcho::reset() {
  for (auto& line : lines_)
    line.reset();
  spring_.reset();
  springBuf_.fill(0.0f);
  recGate_ = 1.0f;
  revGate_ = 0.0f;
  tapeWrite_ = 0.0f;
  colorMem_ = 0.0f;
  hpfMem_ = 0.0f;
  lpfMem_ = 0.0f;
  for (auto& p : lfoPhase_)
    p = 0.0f;
  humPhase_ = 0.0f;
  rumbleMem_ = 0.0f;
  hissMem_ = 0.0f;
  notchRemaining_ = 0;
  notchTarget_ = 1.0f;
  notchCurrent_ = 1.0f;
  hostBpmSmooth_ = hostBpmTarget_;
}

void TapeEcho::setLane(int lane) { lane_ = (lane > 0) ? 1 : 0; }

void TapeEcho::setHostBpm(double bpm) {
  hostBpmTarget_ = (bpm > 0.0 && bpm < 1000.0) ? bpm : 120.0;
}

void TapeEcho::setParams(const Params& in) {
  Params p = in;
  p.head1 = p.head1 >= 0.5 ? 1.0 : 0.0;
  p.head2 = p.head2 >= 0.5 ? 1.0 : 0.0;
  p.head3 = p.head3 >= 0.5 ? 1.0 : 0.0;
  p.rev = p.rev >= 0.5 ? 1.0 : 0.0;
  p.rate = juce::jlimit(0.0, 1.0, p.rate);
  p.intensity = juce::jlimit(0.0, 1.0, p.intensity);
  p.input = juce::jlimit(0.0, 1.0, p.input);
  p.record = p.record >= 0.5 ? 1.0 : 0.0;
  p.age = juce::jlimit(0.0, 2.0, p.age);
  p.noise = juce::jlimit(0.0, 1.0, p.noise);
  p.hum = p.hum >= 0.5 ? 1.0 : 0.0;
  p.wow = juce::jlimit(0.0, 1.0, p.wow);
  p.bass = juce::jlimit(0.0, 1.0, p.bass);
  p.treble = juce::jlimit(0.0, 1.0, p.treble);
  p.echoLevel = juce::jlimit(0.0, 1.0, p.echoLevel);
  p.reverbLevel = juce::jlimit(0.0, 1.0, p.reverbLevel);
  p.spring = p.spring >= 0.5 ? 1.0 : 0.0;
  p.sync = p.sync >= 0.5 ? 1.0 : 0.0;
  p.echoPan = juce::jlimit(0.0, 1.0, p.echoPan);
  p.reverbPan = juce::jlimit(0.0, 1.0, p.reverbPan);
  p.dwell = juce::jlimit(0.0, 1.0, p.dwell);
  p.width = juce::jlimit(0.0, 1.0, p.width);
  p.detune = juce::jlimit(0.0, 1.0, p.detune);
  params_ = p;

  const double sr = sampleRate_;
  const double ageFrac = p.age * 0.5;
  const int ageIdx = juce::jlimit(0, 2, static_cast<int>(std::lround(p.age)));

  // --- Head routing: each head toggle independently adds its read to the
  //     playback sum (no active head -> no echo return). The sync leading
  //     head is the first active one (H1, else H2, else H3; fallback H1). ---
  headMask_ = (p.head1 >= 0.5 ? 0x1 : 0) | (p.head2 >= 0.5 ? 0x2 : 0) |
              (p.head3 >= 0.5 ? 0x4 : 0);
  syncLead_ = (headMask_ & 0x1) ? 0 : (headMask_ & 0x2) ? 1 : (headMask_ & 0x4) ? 2 : 0;
  revGateTarget_ = p.rev >= 0.5 ? 1.0f : 0.0f;
  revGateCoef_ = static_cast<float>(poleCoef(60.0, sr));  // ~5 ms click-free gate

  // --- Base delays: Head1 = lerp(500ms, 40ms, rate) (SLOW at rate=0),
  //     Head2 = 1.9x, Head3 = 2.75x ---
  const double h1Ms = 500.0 - 460.0 * p.rate;
  baseDelay_[0] = static_cast<float>(h1Ms * sr / 1000.0);
  baseDelay_[1] = baseDelay_[0] * 1.9f;
  baseDelay_[2] = baseDelay_[0] * 2.75f;

  // --- Record path ---
  driveGain_ = static_cast<float>(1.0 + 4.0 * p.input);
  // Spring feed level, driven by dwell ONLY (0 = no spring feed, 1 = ~1.4).
  springDrive_ = static_cast<float>(1.4 * p.dwell);
  recGateTarget_ = p.record >= 0.5 ? 1.0f : 0.0f;
  recGateCoef_ = static_cast<float>(poleCoef(60.0, sr));  // ~5 ms click-free gate

  // --- Regeneration: intensity^2 curve reaching 1.2 at max (self-oscillation
  //     is intentional at the top end). Generation loss = 1-pole LPF whose
  //     cutoff falls 8 kHz (New) -> 2.5 kHz (Old). ---
  fbGain_ = static_cast<float>(1.2 * p.intensity * p.intensity);
  const double colorHz = 8000.0 * std::pow(2500.0 / 8000.0, p.age * 0.5);
  colorLpfCoef_ = static_cast<float>(poleCoef(colorHz, sr));

  // --- Echo-return tone (echo path only) ---
  hpfCoef_ = static_cast<float>(poleCoef(30.0 + 500.0 * p.bass, sr));
  // The treble corner spans 3 kHz -> 0.22*sr: sample-rate aware and FULLY
  // reachable. poleCoef clamps its input to 0.24*sr, and the old fixed span
  // (3000 + 40000*treble) rode past that clamp from treble ~0.19/0.21/0.50 at
  // 44.1/48/96 kHz -- the top ~79% of the knob was bit-dead. 0.22*sr stays
  // strictly below the clamp at every supported rate, so every knob step
  // moves the pole (the tape treble law is the intended change; the default
  // 0.5 lands at 0.11*sr, not the clamp).
  lpfCoef_ = static_cast<float>(
      poleCoef(3000.0 + std::max(0.0, 0.22 * sr - 3000.0) * p.treble, sr));

  // --- Levels + constant-power balance pans ---
  echoLevelGain_ = static_cast<float>(p.echoLevel);
  // Return-side structural makeup (level rebalance): historically the spring
  // return sat ~19-32 dB under the echo tail. x2.0 (+6 dB) puts a 100 %
  // spring return at echo parity for BOTH sub-variants -- measured +2.1 dB
  // (spring=0, LFO-live Classic law) and +0.1 dB (spring=1, real-tank
  // window; it sat ~-13 dB while the shared tape clamp capped the loop at
  // 16.7 ms) -- and the default 50 % return proportionally closer:
  // musically present without drowning the echo (the sum's +-10 safety clamp
  // still guards the mix).
  constexpr float kSpringReturnMakeup = 2.0f;
  reverbLevelGain_ = static_cast<float>(p.reverbLevel) * kSpringReturnMakeup;
  echoPanL_ = static_cast<float>(std::sqrt(1.0 - p.echoPan));
  echoPanR_ = static_cast<float>(std::sqrt(p.echoPan));
  revPanL_ = static_cast<float>(std::sqrt(1.0 - p.reverbPan));
  revPanR_ = static_cast<float>(std::sqrt(p.reverbPan));

  // --- Wow & flutter: 0.05 Hz wow + 0.7 Hz + 4.3 Hz flutter ---
  lfoInc_[0] = static_cast<float>(0.05 / sr);
  lfoInc_[1] = static_cast<float>(0.7 / sr);
  lfoInc_[2] = static_cast<float>(4.3 / sr);
  wobbleDepth_ = static_cast<float>(0.002 + 0.02 * p.wow + 0.008 * ageFrac);

  // --- Detune: 0.5 = 0 % (true speed), the ends reach +/-3 % tape speed
  //     offset (3 % ~= 52 cents). A DC term on the delay-line read rate;
  //     0.0 at the default keeps the default path bit-identical. ---
  detuneOffset_ = (p.detune - 0.5) * 0.06;

  // --- Noise bed: hum (50/60 Hz) + rumble (~40 Hz 1-pole) + hiss (~3 kHz
  //     1-pole), quiet bed x 10^(noise*60/20) x ageFactor ---
  humInc_ = static_cast<float>((p.hum >= 0.5 ? 50.0 : 60.0) / sr);
  rumbleCoef_ = static_cast<float>(poleCoef(40.0, sr));
  hissCoef_ = static_cast<float>(poleCoef(3000.0, sr));
  static const double ageFactor[3] = {0.6, 1.0, 1.6};
  noiseGain_ = static_cast<float>(2.0e-5 * std::pow(10.0, 3.0 * p.noise) *
                                   ageFactor[static_cast<size_t>(ageIdx)]);

  // --- Splice dropouts: probability scales with age ---
  static const double dropPerSec[3] = {0.001, 0.005, 0.02};
  dropProbPerSec_ = dropPerSec[static_cast<size_t>(ageIdx)];

  // --- Spring (Classic law always; p.spring picks the Tape clamps) ---
  // TapeEcho's spring tank is voiced with the Classic law (the pre-character
  // pass engine of 964db018). spring=1 ("Tape") additionally requests the
  // engine-internal tapeClamps (feedback clamp [0.70, 0.88], 2-3 coils,
  // 0-24 stages, LFO off); spring=0 ("Standard") is the same law with the
  // LFO live at the pinned 0.05 warble. The internal flag keeps the clamps
  // exact for ANY spring* sub-param values (they are host-settable);
  // springReverbMode stays the single user-facing mode axis on the
  // SpringReverb block face.
  //
  // DELAY WINDOW: the spring is a REAL reverb, not the 964db018 mode-1 tape
  // plink. The shared tape recipe clamps the loop to [400, 800] samples
  // (16.7 ms at 48k) -- T60 0.1-0.6 s, "barely any actual reverb, really
  // fast" (user report) -- and it saturated the Size knob above springSize
  // ~49%. So TapeEcho requests the engine's tapeDelayWindow
  // [1500, 4000] samples (31.25-83.33 ms) and maps springSize onto exactly
  // that window -- the knob is live end to end (no clamp dead zone), and
  // the default (0.8) lands on a 3500-sample (72.9 ms) loop with feedback
  // 0.83 -> a measured effective T60 ~1.1 s in the low/mid band for a 440 Hz
  // excitation (the pure-feedback upper bound ~2.5 s overstates it: the
  // engine's per-loop losses shorten every pass) and a return level at echo
  // parity (the old clamped loop sat ~13 dB under). The HF band stays short
  // -- that is the springDark damping, the spring character. The spring=1 ==
  // 964db018 mode-1 equivalence is deliberately RETIRED by user request;
  // the engine gate (ClassicTapeClampsIsBitIdenticalTo964TapeMode) still
  // pins the shared recipe with the window unset (default 0/0).
  SpringReverb::Params sp;
  sp.mode = SpringReverb::kClassic;
  sp.tapeClamps = (p.spring >= 0.5);
  // Shared constants from the SpringReverb engine (31.25-83.33 ms at 48 kHz)
  // -- single source, no local literals to drift.
  sp.tapeDelayWindowMinSmp = SpringReverb::kTapeTankWindowMinSmp;
  sp.tapeDelayWindowMaxSmp = SpringReverb::kTapeTankWindowMaxSmp;
  // Map springSize onto the window: sizeToSamples is linear over
  // [kMinDelaySamples, kMaxDelaySamples], so inverting it keeps the knob
  // live across its full span inside [min, max] (the engine-side window
  // clamp is then a no-op belt-and-braces for host-settable oddities).
  const double tankSpanSmp = static_cast<double>(
      SpringReverb::kMaxDelaySamples - SpringReverb::kMinDelaySamples);
  const double tankSmp = SpringReverb::kTapeTankWindowMinSmp +
                         p.springSize *
                             (SpringReverb::kTapeTankWindowMaxSmp -
                              SpringReverb::kTapeTankWindowMinSmp);
  sp.size = (tankSmp - SpringReverb::kMinDelaySamples) / tankSpanSmp;
  sp.resonance = p.springDecay;
  sp.damping = p.springDark;
  sp.stages = p.springDiffuse;
  // Explicit, not the Params NSDMI: the engine NSDMI default is 0 (LFO off,
  // to match the block UI's 0% ModRate default on insert), but TapeEcho's
  // spring tank is voiced with the gentle 0.05 warble -- pin it here so the
  // engine default change cannot retune it.
  sp.modRate = 0.05;
  spring_.setParams(sp);

  // --- Tempo sync ---
  syncMode_ = p.sync >= 0.5;
  syncDetent_ = juce::jlimit(0, 10, static_cast<int>(std::lround(p.rate * 10.0)));
}

void TapeEcho::process(juce::AudioBuffer<float>& buffer) {
  if (!prepared_ || sampleRate_ <= 0.0)
    return;

  const int numChannels = buffer.getNumChannels();
  const int numSamples = buffer.getNumSamples();
  const bool isStereo = numChannels > 1;

  const float* inL = buffer.getReadPointer(0);
  const float* inR = isStereo ? buffer.getReadPointer(1) : inL;
  float* outL = buffer.getWritePointer(0);
  float* outR = isStereo ? buffer.getWritePointer(1) : outL;

  // Per-lane mono buffers take one side of each balance; a 2-channel buffer
  // takes both, so the L+R pair of the stereo chain yields the full balance.
  const float leftSel = (lane_ > 0) ? 0.0f : 1.0f;
  const float rightSel = (lane_ > 0) ? 1.0f : 0.0f;
  const float eL = isStereo ? echoPanL_ : (echoPanL_ * leftSel + echoPanR_ * rightSel);
  const float eR = isStereo ? echoPanR_ : (echoPanL_ * leftSel + echoPanR_ * rightSel);
  const float vL = isStereo ? revPanL_ : (revPanL_ * leftSel + revPanR_ * rightSel);
  const float vR = isStereo ? revPanR_ : (revPanL_ * leftSel + revPanR_ * rightSel);

  const int maxRead = capacity_ - 8;
  const uint32_t dropThreshold = dropProbPerSec_ > 0.0
      ? static_cast<uint32_t>(dropProbPerSec_ * (4294967295.0 / sampleRate_))
      : 0u;
  const int headMaxMs = static_cast<int>(std::lround(kHead1MaxMs));

  // Spring scratch buffer: wraps springBuf_ (member, stable address). Built
  // once per block instead of once per sample -- bit-identical, the per-sample
  // AudioBuffer construction was pure overhead (see the spring feed below).
  float* springChannels[2] = {springBuf_.data(), springBuf_.data() + 1};
  juce::AudioBuffer<float> springTmp(springChannels, 2, 1);

  for (int i = 0; i < numSamples; ++i) {
    // Mono input for the per-lane engine (2ch buffers are the mono-chain
    // mode: the engine is fed the average and writes both channels).
    const float x = isStereo ? 0.5f * (inL[i] + inR[i]) : inL[i];

    // --- Tempo sync: the LEADING active head (H1, else H2, else H3) gets
    //     min(noteMs, headMaxMs) -- HOLD AT MAX, no transposition; the other
    //     heads keep their 1 / 1.9 / 2.75 ratios around that base. ---
    if (syncMode_ && headMask_ != 0) {
      hostBpmSmooth_ += 0.002 * (hostBpmTarget_ - hostBpmSmooth_);
      const double bpm = hostBpmSmooth_ > 0.0 ? hostBpmSmooth_ : 120.0;
      const int detent = juce::jlimit(0, 10, syncDetent_);
      const double noteMs = 60000.0 / bpm * kSyncDetents[static_cast<size_t>(detent)];
      const double d0Ms = std::min(noteMs, static_cast<double>(headMaxMs));
      // The leading head lands on d0Ms; the base divides back out its ratio.
      static const double kHeadMult[3] = {1.0, 1.9, 2.75};
      const double baseMs = d0Ms / kHeadMult[static_cast<size_t>(syncLead_)];
      baseDelay_[0] = static_cast<float>(baseMs * kHeadMult[0] * sampleRate_ / 1000.0);
      baseDelay_[1] = static_cast<float>(baseMs * kHeadMult[1] * sampleRate_ / 1000.0);
      baseDelay_[2] = static_cast<float>(baseMs * kHeadMult[2] * sampleRate_ / 1000.0);
    }

    // --- Wow & flutter: advance the 3 LFOs, sum to a +-1 wave ---
    float w = 0.0f;
    for (int k = 0; k < 3; ++k) {
      lfoPhase_[static_cast<size_t>(k)] += lfoInc_[static_cast<size_t>(k)];
      lfoPhase_[static_cast<size_t>(k)] -=
          static_cast<float>(std::floor(lfoPhase_[static_cast<size_t>(k)]));
    }
    // sinPhase takes cycles in [0,1) -- the floor wrap above guarantees it.
    // (Wavetable sine, FastWaveTables.h: max abs error 1.2e-6 vs std::sin.)
    w = (0.5714f * fw::sinPhase(lfoPhase_[0]) +
         0.2857f * fw::sinPhase(lfoPhase_[1]) +
         0.1429f * fw::sinPhase(lfoPhase_[2])) *
        wobbleDepth_;

    // --- Tape write (push) BEFORE the head reads: the delay lines take the
    //     1-sample-old write (record-gated input + regenerated feedback); the
    //     current write is computed below, after the reads, and stored for the
    //     next sample -- push-then-pop, matching SpringReverb's delay order. ---
    for (auto& line : lines_)
      line.pushSample(0, tapeWrite_);

    // --- Read the three heads (wobble-scaled positions, clamped) ---
    float r0 = 0.0f, r1 = 0.0f, r2 = 0.0f;
    for (int h = 0; h < 3; ++h) {
      // The detune offset multiplies the read rate (delay length) BEFORE the
      // wobble, so the wobble rides on top of it: (1 + detune) * (1 + w). At
      // the 0.5 default detuneOffset_ is 0.0, the (1.0f + 0.0f) factor is
      // exact, and the read stays bit-identical to the pre-detune path.
      const float d = std::max(
          1.0f, std::min(baseDelay_[static_cast<size_t>(h)] *
                             (1.0f + static_cast<float>(detuneOffset_)) *
                             (1.0f + w),
                         static_cast<float>(maxRead)));
      const float v =
          lines_[static_cast<size_t>(h)].popSample(0, d);
      if (h == 0) r0 = v;
      else if (h == 1) r1 = v;
      else r2 = v;
    }

    float playback = 0.0f;
    if (headMask_ & 0x1) playback += r0;
    if (headMask_ & 0x2) playback += r1;
    if (headMask_ & 0x4) playback += r2;

    // --- Spring: fed from the PRE-saturation signal ALWAYS (it stays live
    //     when record is off), 1 sample at a time through the scratch buffer
    //     (hoisted above the loop); the feed level is the dwell-driven
    //     springDrive_ (0 = no spring).
    springBuf_[0] = x * springDrive_;
    springBuf_[1] = x * springDrive_;
    spring_.process(springTmp);
    // The spring INPUT feed above stays always-on; only the RETURN is gated
    // (rev toggle) through a click-free 1-pole ramp.
    revGate_ += revGateCoef_ * (revGateTarget_ - revGate_);
    const float rev = 0.5f * (springBuf_[0] + springBuf_[1]) *
                      reverbLevelGain_ * revGate_;

    // --- Regeneration: playback -> generation coloration -> saturation ->
    //     feedback into the tape write side. ---
    float fb = playback;
    colorMem_ += colorLpfCoef_ * (fb - colorMem_);
    fb = fw::tanhSat(colorMem_ * 1.5f) * 0.9f * fbGain_;

    // --- Record path: input drive -> tanh soft-clip -> record gate. This is
    //     the write pushed into the delay lines on the NEXT sample (the push-
    //     then-pop order above), so it is stored, not written, here. ---
    recGate_ += recGateCoef_ * (recGateTarget_ - recGate_);
    tapeWrite_ = fw::tanhSat(x * driveGain_) * recGate_ + fb;

    // --- Echo return: level -> bass HPF -> treble LPF -> splice dropouts ---
    float echo = playback * echoLevelGain_;
    hpfMem_ += hpfCoef_ * (echo - hpfMem_);
    echo -= hpfMem_;
    lpfMem_ += lpfCoef_ * (echo - lpfMem_);
    echo = lpfMem_;

    if (notchRemaining_ > 0) {
      --notchRemaining_;
      if (notchRemaining_ == 0)
        notchTarget_ = 1.0f;
    } else if (dropThreshold > 0u &&
               (lcg_ = lcg_ * 1664525u + 1013904223u) < dropThreshold) {
      const int ms = 5 + static_cast<int>(lcg_ % 26u);  // 5..30 ms
      notchRemaining_ =
          std::max(1, static_cast<int>(ms * sampleRate_ / 1000.0));
      // Depth up to -12 dB (gain floor 0.2512); a lighter tap is common.
      notchTarget_ = 0.2512f + 0.7488f *
                         static_cast<float>((lcg_ >> 16) & 0xffu) / 255.0f;
    }
    notchCurrent_ += 0.25f * (notchTarget_ - notchCurrent_);
    echo *= notchCurrent_;

    // --- Noise bed: hum + rumble + hiss (follows the echo return path) ---
    humPhase_ += humInc_;
    humPhase_ -= static_cast<float>(std::floor(humPhase_));
    lcg_ = lcg_ * 1664525u + 1013904223u;
    const float white =
        static_cast<float>(lcg_ >> 8) / 8388607.5f - 1.0f;  // -1..1
    rumbleMem_ += rumbleCoef_ * (white - rumbleMem_);
    hissMem_ += hissCoef_ * (white - hissMem_);
    const float bed = (fw::sinPhase(humPhase_) * 0.5f + rumbleMem_ * 0.5f +
                       hissMem_ * 0.5f) *
                      noiseGain_;

    // --- Sum the panned returns (+ the bed on the echo path) ---
    const float bedL = bed * eL;
    const float bedR = bed * eR;
    float wetL = echo * eL + rev * vL + bedL;
    float wetR = echo * eR + rev * vR + bedR;

    // Safety clamp (the regeneration loop may self-oscillate at the top).
    wetL = std::isfinite(wetL) ? juce::jlimit(-10.0f, 10.0f, wetL) : 0.0f;
    wetR = std::isfinite(wetR) ? juce::jlimit(-10.0f, 10.0f, wetR) : 0.0f;
    // Stereo WIDTH of the wet (M/S fold, scheme (a): 0 = mono, 0.5 = native,
    // 1 = extended 2x side). w = 2*width, so the guard (w != 1.0) skips the
    // fold exactly at width=0.5 (native) -- bit-identical to the no-width
    // original; width=0 collapses to the mono mid on both channels. Inert on a
    // single (mono-lane) channel.
    if (isStereo) {
      const float w = 2.0f * static_cast<float>(params_.width);
      if (w != 1.0f) {
        const float m = 0.5f * (wetL + wetR);
        const float s = 0.5f * (wetL - wetR);
        wetL = m + w * s;
        wetR = m - w * s;
      }
    }
    outL[i] = wetL;
    if (isStereo)
      outR[i] = wetR;
  }
}
