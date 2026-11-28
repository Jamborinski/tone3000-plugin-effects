#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

#include "engine/MultiCompDSP.hpp"

/**
 * StudioCompressor: a ChainBlockType::EFFECT block (Stage 2) wrapping the
 * multi-character compressor (multi-comp) DSP core — an eight-character studio compressor ported
 * verbatim from the SC Audio Multi-Comp (ISC/GPL dual-licensed core,
 * framework-free C++17).
 *
 * The engine (studiocomp::MultiCompDSP) is a full per-sample model:
 * per-mode detector/compressor laws (OPTO cells, FET cells, VCA laws,
 * console-bus emulation, Digital, and a 4-band Multiband) with hardware
 * emulation (transformers, tube/convolution coloration), oversampled
 * anti-aliasing, per-mode latency and a switched-duck on mode changes. It is
 * driven here only through its parameter API; the JUCE AudioProcessor, editor
 * and preset layers of the original were NOT ported.
 *
 * The eight modes (the mode axis, `mode`):
 *   0  OPTO        optical leveler (Gain knob + peak reduction; no
 *                  threshold/ratio/attack/release in this character)
 *   1  FET BLACK   FET compressor (FET-style; ratio is a 5-position detent)
 *   2  VCA         classic VCA compressor (measured compress-law positions)
 *   3  BUS         console-bus compressor (3 ratio / 6 attack / 5 release
 *                  detents)
 *   4  FET BLUE    FET-blue character (11-position ratio, shares the FET
 *                  timing and threshold controls)
 *   5  STUDIO VCA  slow studio VCA (float ratio, ms attack/release)
 *   6  DIGITAL     true-peak-capable digital compressor (the only mode with
 *                  a knee)
 *   7  MULTIBAND   4-band multiband (all four bands take the same
 *                  threshold/ratio/attack/release/makeup)
 *
 * Control mapping (wrapper 0..1 -> engine units; per the mode's real ranges,
 * see StudioCompressor.cpp):
 *   threshold -> the mode's threshold (dB, where the character has one)
 *   ratio     -> the mode's ratio (positions for detent modes, :1 otherwise)
 *   attack    -> log across the mode's attack range
 *   release   -> across the mode's release range
 *   makeup    -> the mode's output/makeup gain (dB)
 *   mix       -> the engine's global Mix (0..100 %), applied by the core
 *   knee      -> Digital knee (0..20 dB); inert in the other modes
 *   drive     -> the mode's input gain (FET/Studio VCA); inert elsewhere
 *
 * Threading, like Delay/StudioDelay/Overdrive/RetroReverb: prepare() from
 * prepareToPlay arms the engine; setParams() on the message thread under
 * chainMutex; process() on the audio thread (the core allocates only inside
 * prepare()). The engine keeps its internal mix, so process() replaces the
 * buffer contents with the (mixed) output and only guards non-finite samples.
 */
class StudioCompressor {
 public:
  static constexpr int kNumModes = 8;

  static const char* modeName(int index);

  struct Params {
    int mode = 0;           // 0..7 (kNumModes)
    double threshold = 0.5; // 0..1 -> mode's threshold range
    double ratio = 0.5;     // 0..1 -> 1..20:1 log-ish (detent modes: positions)
    double attack = 0.5;    // 0..1 -> log across the mode's attack range
    double release = 0.5;   // 0..1 -> the mode's release range
    double makeup = 0.5;    // 0..1 -> the mode's output/makeup range (dB)
    double mix = 1.0;       // 0..1 -> 0..100 % dry/wet (core-applied)
    double knee = 0.5;      // 0..1 -> 0..20 dB (Digital only)
    double drive = 0.0;     // 0..1 -> mode input gain (FET/Studio VCA)
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  /** Lane hint (0 = left, 1 = right); the core is channel-symmetric so this
      only distinguishes the two stereo-chain 1-ch lane instances. */
  void setLane(int lane);
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const;
  const Params& params() const { return params_; }
  bool ready() const { return prepared_; }

 private:
  studiocomp::MultiCompDSP engine_{};
  Params params_;
  int lane_ = 0;
  bool prepared_ = false;
};
