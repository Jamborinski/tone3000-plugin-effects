// StudioChorus.h
// come from Choroboros (EsotericShadow, GPLv3) modulated-delay chorus core.
//
#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

/**
 * StudioChorus: a self-contained modulated-delay (LFO-modulated) stereo chorus,
 * ported from the Choroboros "Classic" (Lagrange 5th-order) engine.
 *
 * The 6 modes run GENUINELY DISTINCT topologies (mirroring how RackReverb's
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
 *   5 Ensemble : classic 3-voice tri-chorus PER channel: 3 parallel taps with
 *                120-degree-offset main LFOs summed, plus a secondary fast
 *                ~5-6 Hz vibrato LFO on all 3 voices. Light LP tames the sum.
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
  // (Ensemble: 3 taps/channel x 2 channels). Wide uses 4, Deep 4, the
  // single-tap modes 2.
  static constexpr int kNumRings = 6;
  // LFO phase pool: up to 4 main phases (Wide quadrature) + 1 vibrato (Ensemble).
  static constexpr int kNumLfoPhases = 4;

  struct Params {
    int studioChorusMode = 0;      // 0..5: selects the active topology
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

  // 6 character presets (Standard/Subtle/Deep/Vintage/Wide/Ensemble). The
  // mode combo is a preset LOADER: picking one writes the 9 continuous params.
  // (The mode field itself is written separately by the UI / block.)
  static constexpr int kNumModes = 6;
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

 private:
  // Lagrange 5th-order fractional read from the idx-th ring buffer,
  // `delaySamples` behind its current write position (port of the Choroboros
  // "Classic" engine's readLagrange5th). 6-tap forward stencil: i0-2 .. i0+3.
  float readLagrange(int idx, float delaySamples) const;

  // One LFO sample in [-1,1] for a given shape and phase in [0,1).
  // shapes: 0 = sine, 1 = parabolic (1-cos), 2 = rounded-triangle,
  //         3 = asymmetric (non-50% duty) "warble".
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
  float vibInc_ = 0.0f;

  float lfoAmp_ = 0.0f;     // depth * 0.5 (Standard baseline)
  float offsetRad_ = 0.0f;  // 0..pi (kept for compatibility / debug)
  float offsetNorm_ = 0.0f; // 0..0.5 (Offset normalised to a full LFO cycle)

  // Filters (one per channel; coefficients swapped on the message thread).
  juce::dsp::IIR::Filter<float> hpf_[2];     // input HP (Tone) - all modes
  juce::dsp::IIR::Filter<float> wetHpf_[2];  // Subtle wet high-pass
  juce::dsp::IIR::Filter<float> vinLp_[2];   // Vintage post-delay LP
  juce::dsp::IIR::Coefficients<float>::Ptr hpfCoeffs_;
  juce::dsp::IIR::Coefficients<float>::Ptr wetHpfCoeffs_;
  juce::dsp::IIR::Coefficients<float>::Ptr vinLpCoeffs_;

  // Color "bloom" wet low-pass (one-pole), per ring tap.
  float bloomOnePole_ = 0.0f;   // exp(-2*pi*cutoff/sr)
  float bloomWetBlend_ = 0.0f;  // 0..0.48 wet blend toward the LP output
  float bloomGain_ = 1.0f;      // 1..1.05 makeup
  std::array<float, kNumRings> bloomMem_ {0};

  // Deep: damped feedback in the loop (0..~0.85, always < 1 -> decays).
  float deepFeedback_ = 0.0f;

  // Vintage: tanh soft-sat drive + slow companding VCA in the delay loop.
  float vinSatDrive_ = 1.0f;   // tanh drive amount (Color)
  float vinVcaLevel_ = 1.0f;   // VCA steady gain
  float vinVcaMem_ = 0.0f;     // slow envelope follower memory
  float vinVcaCoef_ = 0.0f;    // slow one-pole attack/release coefficient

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
