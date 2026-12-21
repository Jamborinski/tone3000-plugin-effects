// StudioChorus.h
//
#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

#include <array>
#include <cmath>
#include <cstddef>

/**
 * StudioChorus: a self-contained modulated-delay (LFO-modulated) stereo chorus
 * with a Lagrange 5th-order fractional delay read.
 *
 * The 10 modes run GENUINELY DISTINCT topologies (mirroring how RackReverb's
 * loadPreset() switches sub-algorithms) rather than one fixed pipeline with a
 * preset loader changing only knob values. setParams() CONFIGURES the active
 * topology from params.studioChorusMode; process() BRANCHES on it to run the
 * right DSP. presetForMode(m) is untouched and still only supplies the default
 * knob positions.
 *
 *   0 Standard : single-tap sin() LFO per channel (L/R phase-rotated by
 *                Offset) -> Lagrange-5th delay + Color bloom LP + Tone input HP
 *                + M/S width. The reference; the original 5 tests pin it.
 *   1 Subtle   : transparent micro-detune spatial doubler. Parabolic (1-cos)
 *                LFO, LOW excursion (2..6 ms), L/R decorrelated (different phase
 *                + a 2nd slower LFO so they never lock). WET is high-passed so
 *                lows + transients stay clean/phase-coherent.
 *   2 Deep     : cascaded TWO-STAGE (series) modulated delay lines.
 *                rounded-triangle LFO, 2 taps/channel, damped FEEDBACK in the
 *                loop (scaled by Color, <1 so it decays) + bloom LP + input HP.
 *   3 Vintage  : analog BBD-style. Asymmetric (non-50% duty) "warble" LFO,
 *                1 tap/channel, pre-delay HP + dark post-delay LP (both tied to
 *                Tone) + tanh soft-sat + a slow companding VCA in the loop.
 *   4 Wide     : quadrature multi-tap. 4 LFO phases (0/90/180/270), 4 delay
 *                taps cross-mixed L/R with complementary polarity (Dimension-
 *                style) -> maximally wide in stereo yet mono-safe (L-R cancels).
 *                Write + read are interleaved per sample (one HP'd copy feeds
 *                all 4 rings) so every tap reads the signal `d` samples behind
 *                the CURRENT write head.
 *   5 Ensemble : classic 3-voice tri-chorus PER channel: 3 parallel taps on
 *                INDEPENDENT LFOs (sqrt-2-spaced incommensurate rates so the
 *                voices never phase-lock -- a shared LFO with 120-deg offsets
 *                cancels its own first-order modulation, which sounded like a
 *                ring modulator), golden-ratio centre stagger s*{-phi,0,+1}
 *                (s = 1.2 ms; equal spacing would form a periodic comb),
 *                per-voice excursion scaled by lfoAmp_ (house 0-5 ms law) and
 *                a ~4-8 Hz vibrato at 6% of the main swing whose phase is
 *                golden-ratio-offset per tap (a coherent shared vibrato reads
 *                as pitch wobble; decorrelated taps smear). Light LP tames
 *                the sum.
 *   6 Organic  : non-cyclic random-walk chorus. 2 slow UNCORRELATED
 *                band-limited random walks per channel (linear-interpolated
 *                value noise over a pre-allocated uniform table, slew-limited,
 *                incommensurate speeds) + a fixed-rate (~37 Hz corner) Color-
 *                scaled MICRO tape-flutter jitter walk. Sustained chords never
 *                reveal a cycle.
 *   7 Rotary   : dual-band rotary speaker. Phase-coherent (~6 dB/oct Butterworth
 *                LP+HP, Tone = 400..1600 Hz crossover) split: HIGH "horn" band
 *                gets fast quadrature (0/90 deg) Doppler delay modulation +
 *                AM tremolo scaled with the smoothed horn-band level (up to
 *                ~0.5 on a hot band); LOW "drum" band gets a slower
 *                COUNTER-rotating LFO + tanh warmth. Rate scales both rotors
 *                through a ~0.7 s one-pole rotor INERTIA, so a Rate move
 *                glides (rotary spin-up/down) instead of stepping.
 *   8 Shimmer  : lush chorus tap (0.85) riding ABOVE the dual-speed ring-
 *                traversing pitch shifter mix (0.45: +12 octave, plus a
 *                Color-gated +7 fifth) feeding a DAMPED feedback loop (< 1,
 *                one-pole damped -> stable) through the bloom LP + wet HP;
 *                Tone LP tames the shimmer sparkle.
 *   9 Throaty  : through-zero comb flanger. Fixed short dry compensation delay
 *                + exponential-sine LFO whose centre sweeps NEGATIVE at low
 *                Delay (wet tap sweeps through ~0 delay -> jet-flanger comb)
 *                + BIPOLAR damped feedback (Color 0.5 = none, < 0.5 negative /
 *                hollow, > 0.5 positive jet resonance). The loop recirculates
 *                through TWO ring-read paths, so the effective gain is up to
 *                1.8*|throFb|; the (Color-0.5)*0.9 law caps |throFb| <= 0.45
 *                (effective gain <= 0.81 < 1) and the kernel clamps the
 *                feedback memory to +/-4, so no Color can diverge or NaN-brick.
 *                A fixed offset folded into the centre keeps the read delay
 *                strictly behind the write head, so the sweep needs NO sign
 *                inversion (the old zero-crossing sign flip clicked twice per
 *                LFO cycle).
 *
 * Like the other model-less effects, process() writes WET ONLY to the buffer;
 * the block's surrounding input-gain / Mix / Out-gain machinery blends wet
 * against the dry copy it already made.
 *
 * Audio-thread safety: prepare()/reset() pre-allocate a pool of 6 ring buffers
 * (heaviest mode = Ensemble, 3 taps x 2 channels) + 4 LFO phase accumulators +
 * 1 vibrato phase, sized to 40 ms @ 192 kHz. ZERO allocations in process().
 * Mode switches crossfade the wet output over ~8 ms and keep LFO phase
 * continuous (no phase reset), so there are no clicks mid-playback.
 */
class StudioChorus {
 public:
  // Max ring-buffer size. 40 ms at 192 kHz is 7680 samples; the next power of
  // two (8192) covers it plus the 5th-order interpolation window (6 taps).
  static constexpr std::size_t kMaxRingSize = 8192;
  // Pool of ring buffers shared by every mode. 6 = the heaviest topology
  // (Ensemble: 3 taps/channel x 2 channels). Wide uses 4, Deep 4, Rotary 4,
  // Throaty 4 (wet + dry-compensation pairs), the single-tap modes 2.
  static constexpr int kNumRings = 6;
  // LFO phase pool: up to 4 main phases (Wide quadrature derives 3 of its 4
  // arithmetically; Ensemble runs 3 independent voice phases in slots 0..2) +
  // 1 vibrato (Ensemble).
  static constexpr int kNumLfoPhases = 4;

  struct Params {
    int studioChorusMode = 0;      // 0..9: selects the active topology
    double studioChorusRate = 0.30;   // 0..1 -> 0.01..20 Hz (log) LFO rate
    double studioChorusDepth = 0.50;  // 0..1 LFO amplitude + delay excursion
    double studioChorusOffset = 0.50; // 0..1 -> 0..180 deg L/R phase rotation
    double studioChorusWidth = 0.70;  // 0..1 -> 0..2.0 side (M/S) gain
    double studioChorusColor = 0.50;  // 0..1: bloom-darkness / Deep feedback /
                                      //   Vintage saturation
    double studioChorusTone = 0.50;   // 0..1 -> 80..8000 Hz (log) HP/LP cutoffs
    double studioChorusInput = 0.50;  // 0..1 -> 0..2.0 input gain (0.5 = unity)
    double studioChorusOutput = 0.50; // 0..1 -> 0..2.0 output gain (0.5 = unity)
    double studioChorusPan = 0.50;    // 0..1 -> -1..1 constant-power pan
    double studioChorusDelay = 0.50;  // 0..1 -> 2..35 ms (log) base/centre delay
    // 0..1 -> 20..500 Hz (log) wet high-pass (0 = 20 Hz = bypass). Replaces the
    // old Subtle-only hardcoded 120..500 Hz wet HP; at 0 it is a no-op for every
    // mode, so existing sound is preserved.
    double studioChorusHpf = 0.0;
  };

  // 10 character presets (Standard/Subtle/Deep/Vintage/Wide/Ensemble/Flutter/
  // Rotary/Shimmer/Throaty). The mode combo is a preset LOADER: picking one
  // writes the continuous params. (The mode field itself is written separately
  // by the UI / block.)
  static constexpr int kNumModes = 10;
  static const char* modeName(int m);
  static Params presetForMode(int m);

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  /** No-op, kept for interface symmetry with the other model-less effects. */
  void setLane(int) {}
  /** No-op (this effect is not tempo-synced). */
  void setHostBpm(double) {}
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const { return 0; }

  const Params& params() const { return params_; }

  /** Test hook: the last Organic random-walk modulator value computed for
   *  channel ch in process() (0 in every other mode). Lets the guard tests
   *  pin the non-cyclic law without duplicating the walk generator. */
  float debugOrganicMod(int ch) const {
    return (ch == 0 || ch == 1) ? organicMod_[static_cast<std::size_t>(ch)]
                                : 0.0f;
  }

 private:
  // Lagrange 5th-order fractional read from the idx-th ring buffer,
  // `delaySamples` behind its current write position. 6-tap forward stencil:
  // i0-2 .. i0+3.
  float readLagrange(int idx, float delaySamples) const;

  // One LFO sample in [-1,1] for a given shape and phase in [0,1).
  // shapes: 0 = sine, 1 = parabolic (1-cos), 2 = rounded-triangle,
  //         3 = asymmetric (non-50% duty) "warble",
  //         4 = exponential sine (cubic-warp, Throaty).
  static float lfoValue(int shape, float phase);

  // Rotate a [0,1) phase by the Offset-normalised amount and wrap to [0,1).
  inline float rotPhase(float ph) const {
    ph += offsetNorm_;
    ph -= std::floor(ph);
    return ph;
  }

  // Color "bloom" wet low-pass (one-pole) for a given ring tap.
  inline float applyBloom(int idx, float y) {
    float& mem = bloomMem_[static_cast<std::size_t>(idx)];
    mem = bloomOnePole_ * mem + (1.0f - bloomOnePole_) * y;
    y = y + bloomWetBlend_ * (mem - y);
    return y * bloomGain_;
  }

  // Per-mode process kernels. Each reads inL/inR and writes the (pre-width)
  // WET wetL/wetR out; the common tail (M/S width + out gain + pan + clamp) is
  // applied by process(). (M/S width is done in the tail, so kernels need not
  // know the channel count.)
  void processStandard(const float* inL, const float* inR, float* outL,
                       float* outR, int n);
  void processSubtle(const float* inL, const float* inR, float* outL,
                     float* outR, int n);
  void processDeep(const float* inL, const float* inR, float* outL,
                   float* outR, int n);
  void processVintage(const float* inL, const float* inR, float* outL,
                      float* outR, int n);
  void processWide(const float* inL, const float* inR, float* outL,
                   float* outR, int n);
  void processEnsemble(const float* inL, const float* inR, float* outL,
                       float* outR, int n);
  void processOrganic(const float* inL, const float* inR, float* outL,
                      float* outR, int n);
  void processRotary(const float* inL, const float* inR, float* outL,
                     float* outR, int n);
  void processShimmer(const float* inL, const float* inR, float* outL,
                      float* outR, int n);
  void processThroaty(const float* inL, const float* inR, float* outL,
                      float* outR, int n);

  // --- DSP state (all pre-allocated in prepare()) ---
  // Per-tap ring-buffer delay lines (write once, read fractionally).
  std::array<std::array<float, kMaxRingSize>, kNumRings> ring_ {};
  std::array<int, kNumRings> writePos_ {0};
  int bufferSize_ = 1;     // power-of-two ring length
  int bufferMask_ = 0;     // bufferSize_ - 1 (wrap mask)
  int maxDelaySamples_ = 1;  // 30 ms in samples (read clamp)

  // Per-mode centre-delay target (samples) + max excursion (samples). The
  // centre is one-pole smoothed per sample (kills read-pointer zippers).
  std::array<float, kNumModes> centreTarget_ {0};
  std::array<float, kNumModes> excursion_ {0};
  std::array<float, kNumModes> centreSmooth_ {0};
  float centreAlpha_ = 0.0f;    // ~3 ms one-pole coefficient

  // LFO phase pool (continuous across mode switches; never reset in setParams).
  std::array<float, kNumLfoPhases> lfoPhase_ {0};
  std::array<float, kNumLfoPhases> lfoInc_ {0};
  float vibPhase_ = 0.0f;   // Ensemble secondary vibrato
  float vibInc_ = 0.0f;     // Ensemble vibrato rate (cycles/sample)
  float vibDepth_ = 0.0f;   // Ensemble vibrato depth (6% of the main per-voice
                            // swing; the kernel offsets the phase per tap by
                            // golden-ratio steps so it decorrelates)
  // Ensemble (mode 5): one independent LFO increment per voice (slot v reads
  // lfoPhase_[v]); sqrt-2-spaced incommensurate multipliers of the main rate
  // so the 3 voices never phase-lock.
  std::array<float, 3> ensVoiceInc_ {0};

  // Organic (mode 6): band-limited random-walk modulator pool. 3 walks per
  // channel (2 slow incommensurate + 1 fast Color jitter), slots 0-2 = L,
  // 3-5 = R. All state pre-allocated; the table is filled once in prepare().
  static constexpr int kOrganicTableSize = 1024;
  std::array<float, kOrganicTableSize> organicTable_ {};
  // Walk positions are float: measured (scg2) the slow walks advance ~0.003
  // table entries per sample, far above the float32 ULP (~6e-5) at position
  // magnitudes ~700-1000 -- no crawl-then-jump quantisation occurs (the
  // hypothesis was disproved; the reported Organic growl was the HF jitter
  // sideband splatter, fixed via the organicStep_[2]/organicJitAmp_ laws).
  std::array<float, 6> organicPos_ {0};    // walk positions (table entries)
  std::array<float, 6> organicVal_ {0};    // slew-limited walk values
  std::array<float, 6> organicStep_ {0};   // table entries advanced per sample
                                     // (slots 2/5: FIXED 0.05 flutter rate)
  float organicSlewSlow_ = 0.0f;           // one-pole coefficient, slow walks
  float organicSlewFast_ = 0.0f;           // one-pole coefficient, jitter walk
  float organicJitAmp_ = 0.0f;             // Color-scaled MICRO jitter amplitude
                                           // (0.004*Color: tape-flutter air)
  float organicOffShift_ = 0.0f;           // smoothed R table-index shift
  float organicOffTarget_ = 0.0f;          // Offset-knob target for the above
  float organicOffAlpha_ = 0.0f;           // ~50 ms smoothing coefficient
  std::array<float, 2> organicMod_ {0};    // last combined modulator (test hook)

  // Rotary (mode 7): phase-coherent crossover + dual-rotor laws.
  juce::dsp::IIR::Filter<float> xoverLp_[2];
  juce::dsp::IIR::Filter<float> xoverHp_[2];
  juce::dsp::IIR::Coefficients<float>::Ptr xoverLpCoeffs_;
  juce::dsp::IIR::Coefficients<float>::Ptr xoverHpCoeffs_;
  float rotHornInc_ = 0.0f;    // horn LFO increment target (fast, quadrature L/R)
  float rotDrumInc_ = 0.0f;    // drum LFO increment target (NEGATIVE = counter-spin)
  float rotTremInc_ = 0.0f;    // horn AM tremolo increment target
  // Rotor INERTIA (improvement wave P5): the increments the phase
  // accumulators actually run on, one-pole ramped toward the targets above
  // with tau ~0.7 s -- the spin-up/down glide. Phase-continuous by
  // construction (the phase always advances by the CURRENT increment).
  float rotHornIncRun_ = 0.0f;
  float rotDrumIncRun_ = 0.0f;
  float rotTremIncRun_ = 0.0f;
  float rotInertiaCoef_ = 0.0f;  // ~0.7 s one-pole coefficient
  float rotAmDepth_ = 0.0f;      // base AM depth on the horn band (Depth knob)
  float rotAmLevelCoef_ = 0.0f;  // horn-band-level -> AM-depth scaling coefficient
  std::array<float, 2> rotHornLevel_ {0};  // smoothed |horn band| per channel
  float rotSatDrive_ = 1.0f;   // drum tanh drive (Color)
  float rotBrightAmt_ = 0.0f;  // horn brightness tilt (Color)
  float rotBrightCoef_ = 0.0f; // fixed ~2.5 kHz one-pole for the tilt
  float rotExcH_ = 0.0f;       // horn Doppler excursion (samples)
  float rotExcD_ = 0.0f;       // drum excursion (samples)
  std::array<float, 2> rotBrightLp_ {0};  // horn tilt one-pole state

  // Shimmer (mode 8): dual-speed pitch shifter reading the same rings as the
  // wet taps. Each reader's delay spans ONE FULL ring revolution (psR_ =
  // bufferSize_) and falls 1 (octave, 2x read) or 0.5 (fifth, 1.5x read) sample
  // per sample, so the sweep wrap is circularly continuous -> zipper-free AND
  // a genuine pitch shift. psDmin_ keeps the Lagrange-5 stencil behind the
  // write head at every phase.
  float psDmin_ = 1.0f;     // min reader delay (samples, ~1 ms)
  float psR_ = 1.0f;        // sweep range = one full ring revolution
  float psPhIncO_ = 0.0f;   // octave phase inc (1/psR_ per sample -> 2x read)
  float psPhIncF_ = 0.0f;   // fifth phase inc (0.5/psR_ -> 1.5x read)
  std::array<float, 2> psPhO_ {0};  // octave master phase per channel
  std::array<float, 2> psPhF_ {0};  // fifth master phase per channel
  float shFbAmt_ = 0.0f;    // damped loop gain (0.15..0.6, always < 1)
  float shFifthAmt_ = 0.0f; // Color-gated +7 fifth mix (0 below Color 0.5)
  float shFbLpCoef_ = 0.0f; // ~4 kHz one-pole damping in the feedback path
  float shLevel_ = 0.45f;   // octave-mix level against the chorus tap (0.85)
  std::array<float, 2> shFbMem_ {0};  // damped feedback memory per channel

  // Throaty (mode 9): through-zero comb + bipolar damped feedback. Two
  // recirculation taps -> effective loop gain up to 1.8*|throFb_|; the
  // (Color-0.5)*0.9 law caps |throFb_| <= 0.45 (effective <= 0.81 < 1) and
  // throFbMem_ is clamped +/-4 in the kernel.
  float throComp_ = 1.0f;   // fixed dry compensation delay (samples, ~2.5 ms)
  float throFb_ = 0.0f;     // bipolar feedback gain (-0.45..0.45; 0 at Color .5)
  float throLpCoef_ = 0.0f; // ~5 kHz one-pole damping in the feedback path
  std::array<float, 2> throFbMem_ {0};  // damped feedback memory per channel

  float lfoAmp_ = 0.0f;     // depth * 0.5 (Standard baseline)
  float offsetRad_ = 0.0f;  // 0..pi (kept for compatibility / debug)
  float offsetNorm_ = 0.0f; // 0..0.5 (Offset normalised to a full LFO cycle)

  // Filters (one per channel; coefficients swapped on the message thread).
  juce::dsp::IIR::Filter<float> hpf_[2];     // input HP (Tone) - all modes
  juce::dsp::IIR::Filter<float> wetHpf_[2];  // Subtle wet high-pass
  juce::dsp::IIR::Filter<float> vinLp_[2];   // Vintage post-delay LP
  // Vintage-only post-LP: carries the fc-propto-1/T coupling so the shared
  // vinLp_ law stays untouched for Shimmer's sparkle LP.
  juce::dsp::IIR::Filter<float> vinLpV_[2];
  juce::dsp::IIR::Coefficients<float>::Ptr hpfCoeffs_;
  juce::dsp::IIR::Coefficients<float>::Ptr wetHpfCoeffs_;
  juce::dsp::IIR::Coefficients<float>::Ptr vinLpCoeffs_;
  juce::dsp::IIR::Coefficients<float>::Ptr vinLpVCoeffs_;

  // Color "bloom" wet low-pass (one-pole), per ring tap.
  float bloomOnePole_ = 0.0f;   // exp(-2*pi*cutoff/sr)
  float bloomWetBlend_ = 0.0f;  // 0..0.48 wet blend toward the LP output
  float bloomGain_ = 1.0f;      // 1..1.05 makeup
  std::array<float, kNumRings> bloomMem_ {0};

  // Deep: damped feedback in the loop (0..~0.85, always < 1 -> decays).
  float deepFeedback_ = 0.0f;
  // Deep: per-channel previous-output-sample memory feeding the loop. Lives on
  // the object (not block-local) so the recirculated signal is continuous
  // across process() blocks -- a block-local gate cut it at every boundary.
  std::array<float, 2> deepFbMem_ {0};

  // Vintage: tanh soft-sat drive + slow companding VCA in the delay loop.
  float vinSatDrive_ = 1.0f;   // tanh drive amount (Color)
  float vinVcaLevel_ = 1.0f;   // VCA steady gain
  float vinVcaMem_ = 0.0f;     // slow envelope follower memory
  float vinVcaCoef_ = 0.0f;    // slow one-pole attack/release coefficient
  // Vintage BBD laws (ported from the in-repo BBD chorus line):
  //  - S&H grain: the read is sample-and-held between BBD clock ticks; the
  //    held read (grain) is blended with the live interpolated read by
  //    vinGrain_ (Color-scaled: 0 = clean, 1 = full staircasing grain).
  //  - clock noise: a -54 dB-class uniform noise source added before the
  //    post-LP, scaled by the same grain law (a real BBD's floor rides with
  //    its grit).
  //  - fc proportional to 1/T: the post-LP cutoff couples to the delay time
  //    (a long BBD echo cannot stay bright); see setParams.
  float vinGrain_ = 0.0f;      // 0..1 held-read blend (Color)
  float vinNoiseAmt_ = 0.0f;   // clock-noise amplitude (~2e-3 at Color 1)
  int vinClockDiv_ = 1;        // samples per BBD clock tick (~8 kHz clock)
  std::array<float, 2> vinHoldVal_ {0};  // last latched (held) read per channel
  std::array<int, 2> vinHoldCnt_ {1};    // samples until the next clock tick
  unsigned int vinRnd_ = 0x9E3779B9u;    // clock-noise RNG state (deterministic)

  // Width + gains + pan.
  float sideGain_ = 1.0f;   // 0..2.0 M/S side gain
  float inputGain_ = 1.0f;  // 0..2.0 (0.5 = unity)
  float outputGain_ = 1.0f; // 0..2.0 (0.5 = unity)
  float panL_ = 0.7071f, panR_ = 0.7071f; // constant-power

  // Click-free mode switch: crossfade the wet output over ~8 ms against the
  // last-held sample. LFO phase is left running (continuous) across the switch.
  int activeMode_ = 0;
  bool switching_ = false;
  float fade_ = 1.0f;       // 0..1 crossfade ramp (1 = fully in the new mode)
  float fadeInc_ = 0.0f;    // per-sample increment (~1/(8 ms * sr))
  float heldL_ = 0.0f;      // last wet sample (L) - the crossfade anchor
  float heldR_ = 0.0f;      // last wet sample (R)

  double sampleRate_ = 48000.0;
  bool prepared_ = false;
  Params params_;

  // Pre-allocated (in prepare()) scratch for the mode kernels' pre-width WET
  // output. Sized to a generous max block so process() needs NO allocation.
  std::vector<float> wetScratchL_, wetScratchR_;
};
