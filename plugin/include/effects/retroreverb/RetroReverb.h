#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

#include <array>
#include <cstdint>

#include "../../ChainOversampler.h"
#include "engine/engine.hpp"
#include "engine/bank_data.inc"
#include "xl/xl_engine_set.hpp"
#include "xl/graphs.hpp"
#include "xl/bank_data_xl.inc"

/**
 * RetroReverb: a ChainBlockType::EFFECT block (EffectKind::RetroReverb).
 *
 * A twenty-eight-program "retro reverb" (six base + 22 extended characters,
 * modes 6..27 defined by xl/graphs.hpp) — a faithful fixed-point
 * reimplementation of a
 * vintage studio reverb's algorithm family. The signal path is a set of
 * fixed native data-flow graphs (combs, delay lines, allpass networks) driven
 * by prepared coefficient tables; no opcode interpreter, no I/O, no
 * allocation in the audio path.
 *
 * Engine architecture (the "retro" lattice — NOT a Dattorro plate):
 *
 *   in -> ADC model (16-bit, gain-ranging, 4x sinc anti-alias) -> 12.5 kHz
 *        integer core (100-row native network per program, 16 KiB delay
 *        memory, 3-stage ARU rounding/saturation) -> 4x oversampled DAC model
 *        (12-bit, per-network converter phases) -> 38-frame transport -> wet
 *
 * The six base programs (modes 0..5; the extended characters 6..27 run their
 * prepared factory control state instead):
 *   0  Small Hall B       (network 0)
 *   1  Vocal Plate        (network 1)
 *   2  Large Hall B       (network 0)
 *   3  Acoustic Chamber   (network 2)
 *   4  Percussion Plate A (network 1)
 *   5  Small Hall A       (network 3)
 *
 * Per-program controls (the program faders, all 0..1 in this wrapper):
 *   decay     -> depth table 0..71 (tail length)
 *   pre       -> pre-delay, per-program range (min..min+span ms)
 *   diffusion -> diffusion table 1..63
 *   crossover -> crossover table 0..31
 *   treble    -> treble table 0..31
 *   mid       -> tail table mid axis 0..31
 *   bass      -> tail table bass axis 1..31
 *   modRate   -> modulation period 1..15 (shorter = faster)
 *   modDepth  -> modulation step 1..64
 *   dirt      -> converter dirt 0..1 (0 = clean digital boundary)
 *
 * The prepared bank (kBankData, ~120 KB) holds per-program coefficient
 * tables, delay offsets, pre-delay tables, modulation descriptors/sequence
 * and level-rate clocks, checksum-validated at load. It is plain data —
 * generated offline by the preparation tool from the reference firmware —
 * and is the ONLY firmware-derived material shipped; no firmware image,
 * ROM dump or interpreter is included.
 *
 * All primitives are causal; the converter models add a fixed 70-sample
 * transport (the reported latency of the wet path only). The block's Mix
 * blends the wet against the dry copy (house contract: process() replaces
 * the dry in the buffer with the reverb tail).
 *
 * Threading, like Delay/StudioDelay/Overdrive: prepare() from prepareToPlay
 * sizes/arms the engine; setParams() on the message thread under chainMutex;
 * process() on the audio thread with zero allocation.
 *
 * The engine runs at its native 48 kHz (the house 48k chain domain); a chain
 * running at 48 kHz x {2,4,8} (global oversampling) is resampled around the
 * engine by the in-block ChainOversampler island (see prepare()).
 */
class RetroReverb {
 public:
  static constexpr int kMaxChannels = 2;
  static constexpr int kNumModes = 28;  // 6 base + 22 extended programs
  static_assert(kNumModes == 6 + static_cast<int>(retroreverb::xl::graphs.size()),
                "kNumModes must equal the 6 base programs plus the XL graph table");
  static constexpr double kSampleRate = 48000.0;
  // Per-lane Haas offset (1ch / stereo-chain width, the BBD law): the L lane
  // reads the wet this many samples earlier at width=1 (~12 smp ≈ 0.25 ms per
  // side at 48 kHz). The width knob scales it linearly (width=0 → 0 → L==R).
  static constexpr int kMaxHaasSamples = 12;

  static const char* modeName(int index);
  /** The curated alternate-voicing name for `index` ("" for base modes and
      programs without an Alt row). Stage-2 UI reads this for the mode-line
      suffix; the table itself lives in xl/alt_voicing.hpp. */
  static const char* altName(int index);

  struct Params {
    int mode = 0;          // 0..27 (kNumModes): 0..5 base, 6..27 extended
    double decay = 0.5;    // 0..1 -> depth 0..71
    double pre = 0.2;      // 0..1 -> per-program pre-delay range
    double diffusion = 0.15; // 0..1 -> 1..63
    double crossover = 0.5;  // 0..1 -> 0..31
    double treble = 0.5;     // 0..1 -> 0..31
    double mid = 0.5;        // 0..1 -> 0..31
    double bass = 0.5;       // 0..1 -> 1..31
    double modRate = 0.25;   // 0..1 -> modulation period 1..15
    double modDepth = 0.4;   // 0..1 -> modulation step 1..64
    double dirt = 0.0;       // 0..1 -> converter dirt
    double width = 0.5;      // 0..1 -> M/S width (0=mono, 0.5=unity, 1=extended)
    double alt = 0.0;        // 0=off, >=0.5=alternate voicing; XL modes 6..27 only until the base wave lands (base modes ignore it)
  };

  /** Prepare at the chain rate. The engine is native 48 kHz: a chain rate of
      48 kHz x {1,2,4,8} is supported (the island resamples around the engine
      at x2/x4/x8); any other rate (e.g. a 44.1k chain) leaves the block
      unprepared = dry passthrough. maxBlockFrames is the largest BASE-rate
      frame count a process() call may carry (the island sizes its scratch
      from it); default keeps the single-argument test/unit call sites whole. */
  void prepare(double sampleRate, int maxBlockFrames = 4096);
  void reset();
  void setParams(const Params& params);
  /** Lane hint (0 = left, 1 = right): picks the per-lane Haas read offset so
      the two stereo-chain 1-ch lanes produce genuinely different L/R wet. */
  void setLane(int lane);
  void process(juce::AudioBuffer<float>& buffer);
  // House convention: report 0 (the fixed engine transport is internal and
  // small, and the oversampling island is minimum-phase = zero reported
  // latency). For reference the engines carry their own transport:
  // engine/engine48.hpp latency_samples = 70 (base) and xl/concert48.hpp
  // latency_samples (~32-48, graph-dependent).
  int latencySamples() const { return 0; }
  const Params& params() const { return params_; }
  bool ready() const { return prepared_; }
  /** Diagnostic seam (Alt stability tests, not the audio path): cumulative
      in-loop saturation count of the engine at `mode` since the last
      prepare()/reset(). Non-const: the base-mode path reads engine_.hall(),
      which is non-const; the XL path forwards to XLEngineSet::saturationCount. */
  uint64_t saturationCount(int mode);

 private:
  static const retroreverb::ProgramBank* sharedBank();
  retroreverb::DesktopEngine48 engine_{};
  retroreverb::xl::XLEngineSet xl_{};  // the 22 extended characters
  Params params_;
  bool prepared_ = false;
  // Chain-domain rate support: the engine is native 48 kHz; osFactor_ is the
  // chain rate / 48 kHz when it is an exact integer multiple in {2,4,8}
  // (global oversampling). island_ round-trips those blocks through the
  // native engine (decimate -> engine -> interpolate). sampleRate_ is the
  // prepared chain rate (drives the time-constant coefficient smoothing).
  int osFactor_ = 1;
  double sampleRate_ = kSampleRate;
  ChainOversampler island_{};
  // Last applied coefficient-driving param subset (mode + the three post
  // filter faders): setParams resets the post-filter state ONLY when one of
  // these actually changed, so unrelated knob moves don't tick the tail.
  // mode = -1 (set by clearWrapperState) forces the first apply to count as
  // a change.
  Params coefParams_{};
  // Post low-pass state for the treble (extended programs only). The
  // in-feedback high-cut of the ported network is dead (its delay-line taps
  // are empty), so the treble drives a one-pole LPF on the wet output
  // (a treble cut is a low-pass: it removes the highs, not the lows).
  float lpf_y1_l_ = 0.0f;
  float lpf_y1_r_ = 0.0f;
  // Post high-pass state for the crossover (extended programs only). The XL
  // tone has no 4-band split, so the crossover (the low/mid boundary on the
  // base programs) drives a one-pole HPF on the wet output that trims the
  // low-end rumble. With the treble LPF above it, the two form a band-pass.
  float hpf_x1_l_ = 0.0f, hpf_y1_l_ = 0.0f;
  float hpf_x1_r_ = 0.0f, hpf_y1_r_ = 0.0f;
  // Post low-shelf state for the bass (extended programs only). The standard
  // XL programs have no low band (only #16 does), so the bass drives a
  // biquad low-shelf on the wet output that boosts/cuts the low-end. It
  // complements the crossover high-pass (the floor) by setting the level.
  // One-pole low-shelf (bass): a low-pass state per channel + the shelf gain.
  float sh_low_l_ = 0.0f, sh_low_r_ = 0.0f;
  float shGain_ = 1.0f, shA_ = 0.1f;
  // Previous post-filter coefficients (for smoothing): a fader move changes
  // the target coefficients abruptly, which clicks. We ramp the live
  // coefficients toward the target each block so the change is gradual.
  float lpfA_prev_ = 0.1f, hpfA_prev_ = 0.001f;
  float hpfC0_prev_ = 1.002f, hpfC1_prev_ = -1.002f, hpfC2_prev_ = -0.002f;
  float shGain_prev_ = 1.0f, shA_prev_ = 0.05f;
  // Per-lane Haas ring (1ch / stereo-chain width, the BBD law): a 64-sample
  // wet history the L lane reads δ samples earlier so the two 1-ch lane
  // instances genuinely differ. Audio-owned; zeroed in reset(). δ (laneOff_)
  // <= kMaxHaasSamples (12), so 64 always covers it with margin.
  float laneBuf_[64] = {};
  uint32_t lanePos_ = 0;
  int lane_ = 0;     // 0 = left, 1 = right (setLane hint)
  int laneOff_ = 0;  // per-lane Haas offset in samples (0..kMaxHaasSamples)

  // Zero every wrapper-owned state element (post-filter states + smoothing
  // history, per-lane Haas ring, island filter state, coef dirty-compare
  // sentinel). Called from prepare() (a re-prepare must not inherit the
  // previous session's tail) and reset().
  void clearWrapperState();
};
