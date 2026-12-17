#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <array>
#include <cstdint>

#include "SREngineCore.hpp"

/**
 * StudioReverb: a ChainBlockType::EFFECT block (EffectKind::StudioReverb).
 *
 * A 25-voice studio reverb: one shared reverb engine (a Dattorro-style
 * multiband network with early-field, tank and FDN stages) plus three
 * in-place own engines (a burst non-linear engine and a section reverb in
 * its room / chamber / vintage-plate models) and the legacy gated-reverse
 * engine (algo 9, ReverseRoomEngine) wired raw to its own voice, each
 * voice's factory tuning installed from static voicing tables. The signal path per block is
 * engine render -> early fields -> octave trim -> stereo bands -> band
 * limit -> ducker -> wet/dry mix; every coefficient is plain data, no
 * allocation in the audio path.
 *
 * The 25 voices (the mode axis, `mode`):
 *   0  Plate                 13 Live Room            20 Nonlinear Small
 *   1  Vintage Plate         14 Tiled Room           21 Nonlinear Medium
 *   2  Dark Plate            15 Ambience             22 Nonlinear Large
 *   3  Gold Plate            16 80s Gated            23 Nonlinear Huge
 *   4  Surf '63 Spring       17 Reverse Taps         24 Reverse Swell
 *   5  Bright Hall           18 Black Hole
 *   6  Hall                  19 Afterglow
 *   7  Cathedral
 *   8  78 Digital
 *   9  79 Chamber
 *   10 Large Chamber
 *   11 Small Room
 *   12 Medium Room
 *
 * Space-size selector (`space`, 0/1/2, 1 = Normal the default):
 *   0 (Tight) = the tightest guitar space: the decay range caps at 10 s and
 *     the pre-delay range at 60 ms (the skew stays 0.4), and the wet share /
 *     size / diffusion are scaled down (0.80 / 0.70 / 0.75) so a 50 % knob
 *     lands around a 1.9 s tail / 10.6 ms pre.
 *   1 (Normal, the default) = the guitar-sized space: one step lazier than
 *     Tight — 0.2-12 s decay, 0-80 ms pre-delay, scales 0.85 / 0.78 / 0.82,
 *     a 50 % knob lands around a 2.3 s tail / 14.2 ms pre.
 *   2 (Lush) = the full-size space: the original 0.2-30 s decay and
 *     0-250 ms pre-delay ranges, no scaling — bit-identical to the block
 *     before the selector existed.
 *
 * Per-voice controls (all 0..1 in this wrapper):
 *   decay -> tail length in the voice's own range. On the Nonlinear burst
 *           voices (20-23) the knob is ROW-ANCHORED: noon plays the factory
 *           row's own burst, the ends the engine's honoured range (see
 *           NonLinBurstEngine::decaySecondsForKnob) — the space selector's
 *           decay-range retuning does not apply there.
 *   pre   -> pre-delay ms
 *   size  -> physical size
 *   diffusion -> diffusion
 *   loCut -> output low cut
 *   hiCut -> output high cut
 *   tone  -> spectral tilt (treble damping + high-cut corner)
 *   width -> stereo width (0 = mono)
 *   modRate/modDepth -> tail modulation
 *   duck  -> dry-sidechain wet ducking depth (0 = off)
 *
 * A mode change installs the voice's factory row (engine config + voicing
 * patch + damping card + early field) and then applies the 11 knob
 * overrides through the plain/host/dsp range math, so a voice at its
 * defaults sounds exactly its factory row. A knob-only change re-pushes
 * values without touching the running tail.
 *
 * Zero latency: the engine reports 0 samples; the mix is applied in place
 * (process() replaces the buffer with the mixed signal).
 *
 * Threading, like RetroReverb: prepare() from prepareToPlay sizes/arms the
 * engine; setParams() on the message thread under chainMutex; process() on
 * the audio thread with zero allocation.
 */
class StudioReverb {
 public:
  static constexpr int kMaxChannels = 2;
  static constexpr int kNumModes = 25;

  // DISPLAY-ONLY ordering for the mode picker lists (the EffectTile tile
  // combo and the NodeView mode popup): display slot s shows mode
  // kModeDisplayOrder[s]. Reverse Swell (24) slots directly below Reverse
  // Taps (17); every other mode stays in index order. The mode int is the
  // save contract (factory rows / kVoiceNames / indices never move --
  // test/src/studio_reverb_tests.cpp pins the factoryVoices() ordering),
  // so this is a pure display permutation and every picker row still
  // carries its TRUE mode index as its value.
  static constexpr std::array<int, kNumModes> kModeDisplayOrder = {
      0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12,
      13, 14, 15, 16, 17, 24, 18, 19, 20, 21, 22, 23,
  };
  static_assert(kModeDisplayOrder.size() == kNumModes);

  // The true mode index behind display slot `slot` (clamped to range).
  static constexpr int modeForDisplaySlot(int slot) {
    return kModeDisplayOrder[static_cast<std::size_t>(std::clamp(slot, 0, kNumModes - 1))];
  }

  // Per-lane Haas offset (1ch / stereo-chain width, the BBD law): the L lane
  // reads the wet this many samples earlier at width=1 (~12 smp ≈ 0.25 ms per
  // side at 48 kHz). The width knob scales it linearly (width=0 → 0 → L==R).
  // This is the 48 kHz reference: prepare() scales it to the prepared rate
  // (maxHaasSamples_) so the ~0.25 ms-per-side law holds at any rate.
  static constexpr int kMaxHaasSamples = 12;

  static const char* modeName(int index);

  struct Params {
    int mode = 0;           // 0..24 (kNumModes)
    double decay = 0.5;     // 0..1 -> voice's decay range
    double pre = 0.2;       // 0..1 -> pre-delay range
    double size = 0.5;      // 0..1 -> size range
    double diffusion = 0.5; // 0..1 -> diffusion range
    double loCut = 0.5;     // 0..1 -> low-cut range
    double hiCut = 0.5;     // 0..1 -> high-cut range
    double tone = 0.0;      // 0..1 -> spectral tilt (-1..+1)
    double width = 0.5;     // 0..1 -> stereo width (0 = mono)
    double modRate = 0.5;   // 0..1 -> modulation rate
    double modDepth = 0.5;  // 0..1 -> modulation depth
    double duck = 0.0;      // 0..1 -> dry-sidechain duck depth (0 = off)
    double space = 1.0;     // 0/1/2 (0 = Tight, 1 = Normal, 2 = Lush)
  };

  /** The block-level wet share scale for the current space mode: 1.0 in
      Lush (identity), 0.85 in Normal, 0.80 in Tight so the guitar stays
      dry-dominant.
      The house mix (Processor.cpp) multiplies it onto the block Mix. */
  float mixScale() const;

  // maxBlockSize: the largest block this will ever process — the chain-domain
  // max (Processor passes chainDomainBlockSize()). SREngineCore zeroes samples
  // past its prepared max, so an undersized value is an audible dropout on
  // hosts declaring bigger blocks. The 8192 default keeps the legacy sizing
  // for callers that don't know the host block (tests).
  void prepare(double sampleRate, int maxBlockSize = 8192);
  void reset();
  void setParams(const Params& params);
  /** Lane hint (0 = left, 1 = right): picks the per-lane Haas read offset so
      the two stereo-chain 1-ch lanes produce genuinely different L/R wet. */
  void setLane(int lane);
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const { return 0; }
  const Params& params() const { return params_; }
  bool ready() const { return prepared_; }
  /** Test probe: the plain engine parameter value at the ported param-table
      index (SREngineCore::getParameter) — lets a test pin the exact float
      the knob->engine range math produced. */
  float engineParam(int index) const { return core_.getParameter(index); }

 private:
  srverb::SREngineCore core_{};
  Params params_;
  int lastMode_ = -1;  // voice already installed in the core (-1: none)
  double sampleRate_ = 0.0;
  int maxBlockSize_ = 8192;  // largest block core_ was prepared for (prepare)
  bool prepared_ = false;
  // Per-lane Haas ring (1ch / stereo-chain width, the BBD law): a 64-sample
  // wet history the L lane reads δ samples earlier so the two 1-ch lane
  // instances genuinely differ. Audio-owned; zeroed in reset(). δ (laneOff_)
  // <= maxHaasSamples_ (kMaxHaasSamples at 48 kHz, rate-scaled and capped at
  // 63 in prepare()), so the 64-slot ring always covers it.
  float laneBuf_[64] = {};
  uint32_t lanePos_ = 0;
  int lane_ = 0;     // 0 = left, 1 = right (setLane hint)
  // kMaxHaasSamples scaled to the prepared rate (prepare()), clamped to the
  // ring: laneOff_ = maxHaasSamples_ * width (width <= 1) must stay <= 63.
  int maxHaasSamples_ = kMaxHaasSamples;  // default = legacy 48 kHz value
  int laneOff_ = 0;  // per-lane Haas offset in samples (0..maxHaasSamples_)
};
