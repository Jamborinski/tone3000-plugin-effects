#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "EpTapeRanges.h"

/**
 * EpTapeDSP: a ChainBlockType::EFFECT block (EffectKind::EpTape) — the
 * 'EP Tape' stereo tape echo: a two-transport (MAIN/AUX) tape-delay engine.
 *
 * Architecture (every comment describes FUNCTION, never provenance):
 *
 *   input L -> [MAIN tape mechanism] -> fractional delay read -+
 *   input R -> [AUX  tape mechanism] -> fractional delay read -+
 *            -> tone bank (bass/treble shelves) x the pan cross-matrix
 *               (MAIN -> L-biased + R cross leg, AUX -> R-biased + L cross)
 *            -> sound-on-sound loop stage (mode 2: a second, longer loop
 *               buffer ~20 s whose read passes attenuate ~1 dB per loop)
 *            -> engine wet/dry mix (MIX, 2-pole smoothed)
 *            -> IN/OUT trims (+/-48 dB, smoothed)
 *            -> hum/noise bed injection (NOISE > 0: 60 Hz hum + tape hiss)
 *            -> out
 *
 *   Each tape mechanism carries:
 *     - TapePreamp: the record-stage colour (two characters, Early/Late:
 *       ~2.2 kHz pre-emphasis + asymmetric soft clip, or the darker softer
 *       stage), behind a DC blocker.
 *     - the loop-capture stage: the preamp output passes a fixed -5 dB
 *       stage and the RECORD LEVEL write gain, through a ~0.5 ms capture
 *       smoother, into the tape ring.
 *     - TapeDelayLine: a circular write buffer read at a fractional
 *       position (linear interpolation) behind a one-pole read-pointer
 *       smoother (the head-gap smoothing) — click-free on every
 *       delay/speed move.
 *     - the tape-transport kernel: a varispeed wobble (a slow wow + a fast
 *       flutter LFO modulating the read rate) and a phase counter that
 *       wraps on a fixed sample budget, re-seeding the AGE jitter pair on
 *       every wrap (AGE = 100 % is freshly aligned: the jitter scales to
 *       zero, and so does the wobble depth — a clean tape does not wobble).
 *     - the feedback loop: the read returns through an in-loop bandpass and
 *       a tape-saturation stage, scaled by the SUSTAIN law (self-
 *       oscillation lands near 5 on the 0..10 dial and depends on RECORD
 *       LEVEL), with a hard safety clip inside the loop and a NaN guard on
 *       every feedback state word — bounded feedback by law, never
 *       NaN/Inf.
 *     - the ducking detector: an envelope follower on the dry input whose
 *       curve (16^d - 1)/15 (capped at 0.33) pulls the wet down under a hot
 *       input by the DUCKING amount; the same curve scales an
 *       envelope-driven feedback injection term (the spec's duck law).
 *
 *   MAIN echoes input-L, AUX echoes input-R (the dual-transport stereo
 *   character); each carries its own transport/feedback state. ECHO VOLUME
 *   <= 0.001 gates the wet path (dry-only direct).
 *
 *   Three modes (the mode axis, append-only ints):
 *     0 Echo         -- the classic single-echo tape delay (SUSTAIN active).
 *     1 Off          -- the delay is out of the circuit: the preamp + tape
 *                       colour stage only; the rings drain (the record write
 *                       is gated off).
 *     2 SoundOnSound -- the looping tape-recorder topology: the wet return
 *                       is written into a second ~20 s loop buffer whose
 *                       read passes attenuate ~1 dB per loop and REPLACE the
 *                       wet; SUSTAIN is NOT operative in this mode (the loop
 *                       runs at its ring gain).
 *   Any mode TRANSITION re-inits both transport kernels and snaps the wet
 *   mix smoother onto its target (no ramp across a topology change).
 *
 *   WET ONLY: process() replaces the buffer's contents with the wet sum;
 *   the block's surrounding Mix blends wet against dry (the tape-delay
 *   precedent). The engine's own MIX param is the internal wet/dry balance
 *   INSIDE the engine, separate from the block Mix.
 *
 * Control mapping (wrapper 0..1 faces -> real units; the single spelling of
 * every law lives in EpTapeRanges.h so the engine, the processor state and
 * the UI readouts can never drift):
 *   delay      -> echo delay, 10..1500 ms (linear; the RackDelay time span)
 *   sustain    -> feedback 0..10 (linear; self-oscillation near 5)
 *   record     -> record level 0..1 (linear; the capture write gain)
 *   volume     -> echo volume 0..1 (linear; <= 0.001 = dry-only)
 *   bass       -> echo tone bass shelf, -15..+15 dB (100 Hz)
 *   treble     -> echo tone treble shelf, -15..+15 dB (3.3 kHz)
 *   varispeed  -> tape speed 3..15 IPS (linear; the factory 6.2 IPS)
 *   noise      -> hum/noise bed 0..100 %
 *   ducking    -> ducking depth 0..100 %
 *   age        -> tape age 0..100 % (100 = freshly aligned/clean)
 *   inGain     -> input trim -48..+48 dB (0.5 = 0 dB)
 *   outGain    -> output trim -48..+48 dB (0.5 = 0 dB)
 *   mix        -> engine wet/dry mix 0..100 %
 *   mid        -> echo tone mid bell -12..+12 dB (0.5 = 0 dB flat/transparent)
 *   wow        -> wow depth scale 0..100 % (1.0 = the full wear wobble law)
 *   flutter    -> read-path flutter depth 0..100 % (0 = off; 0.25 factory)
 *   mode       -> int index into the 3 echo modes (append-only save contract)
 *   preampType -> int index into the 2 preamp characters (Early/Late)
 *
 * Threading (the AmpSpringDSP contract): prepare() from prepareToPlay arms
 * the engine and does ALL allocation (the tape rings, the sound-on-sound
 * loop rings, the hum/noise tables); setParams() runs on the message thread
 * under the chain mutex; process() runs on the audio thread and allocates
 * nothing and takes no locks. Every coefficient (delay lengths, LFO rates,
 * filter cutoffs, slew times) is recomputed from the sample rate in
 * prepare() / setParams() — the engine is fully sample-rate independent.
 *
 * Latency: every stage is a causal streaming read (the echo time is a
 * user-facing artistic delay, not engine latency), so latencySamples()
 * reports 0 — the tape-delay precedent.
 */
class EpTapeDSP {
 public:
  // ---- Choice axes (the ints are the SAVE contract; append-only). ---------
  static constexpr int kNumModes = eptape::kEpNumModes;
  static constexpr int kNumPreampTypes = eptape::kEpNumPreampTypes;
  static const char* modeName(int index) { return eptape::epModeName(index); }
  static const char* preampTypeName(int index) {
    return eptape::epPreampTypeName(index);
  }

  // ---- Params: a POSITIONAL aggregate. The field order below is the save
  // contract — ChainBlock::epTapeParams(), the ProcessorChain state places
  // and ProcessorState restore all mirror it EXACTLY. Reorder = corrupt. ----
  struct Params {
    double delay = eptape::kEpDelayDefaultFace;         // 0..1 face -> 10..1500 ms
    double sustain = eptape::kEpSustainDefaultFace;     // 0..1 face -> 0..10 (self-osc near 5; factory 0.30 = 30 %)
    double record = eptape::kEpRecordDefaultFace;       // 0..1 face -> record level 0..1
    double volume = eptape::kEpVolumeDefaultFace;       // 0..1 face -> echo volume 0..1
    double bass = eptape::kEpBassDefaultFace;           // 0..1 face -> -15..+15 dB bass shelf (0.5 = 0 dB)
    double treble = eptape::kEpTrebleDefaultFace;       // 0..1 face -> -15..+15 dB treble shelf (0.5 = 0 dB)
    double varispeed = eptape::kEpVarispeedDefaultFace; // 0..1 face -> 3..15 IPS (0.2667 = 6.2 IPS factory)
    double noise = eptape::kEpNoiseDefaultFace;         // 0..1 face -> 0..100 % hum/noise bed
    double ducking = eptape::kEpDuckingDefaultFace;      // 0..1 face -> 0..100 % ducking depth
    double age = eptape::kEpAgeDefaultFace;             // 0..1 face -> 0..100 % tape age (1.0 = clean)
    double inGain = eptape::kEpInDefaultFace;           // 0..1 face -> -48..+48 dB in trim (0.5 = 0 dB)
    double outGain = eptape::kEpOutDefaultFace;         // 0..1 face -> -48..+48 dB out trim (0.5 = 0 dB)
    double mix = eptape::kEpMixDefaultFace;             // 0..1 face -> 0..100 % engine wet/dry mix (STATE CARRIER ONLY: the engine pins fully wet; the block Mix owns the blend)
    int mode = eptape::kEpModeDefault;                  // 0..kNumModes-1 (Echo / Off / SoundOnSound + the character voicings Studio/Vintage/Worn/Slap/Dub/Cosmic/Punch; APPEND-only: save contract)
    int preampType = eptape::kEpPreampTypeDefault;      // 0..kNumPreampTypes-1 (Early / Late / FET / Tube / Clean / Grit / Modern / Fat / Air; APPEND-only: save contract)
    double mid = eptape::kEpMidDefaultFace;             // 0..1 face -> -12..+12 dB mid bell (0.5 = 0 dB flat; APPEND-only after the ints: save contract)
    double wow = eptape::kEpWowDefaultFace;             // 0..1 face -> 0..100 % of the wear wobble law (1.0 = the full law)
    double flutter = eptape::kEpFlutterDefaultFace;     // 0..1 face -> 0..100 % read-path flutter depth (0.25 = subtle factory shimmer)
    double head1 = eptape::kEpHead1Default;             // 0/1: playback head 1 (the BASE delay law) into the sum (APPEND-only: save contract)
    double head2 = eptape::kEpHead2Default;             // 0/1: playback head 2 (1.9x the base) into the sum
    double head3 = eptape::kEpHead3Default;             // 0/1: playback head 3 (2.75x the base) into the sum
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& p);
  // State-restore entry (the AmpSpringDSP pattern): identical behaviour —
  // there is no latch to re-seed, so a restore is just a set. Kept as its own
  // name so the call sites read the same as every other engine's restore
  // path.
  void setParamsFromState(const Params& p) { setParams(p); }
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const { return 0; }
  const Params& params() const { return params_; }
  bool ready() const { return prepared_; }

  // Momentary ERASE: zero-fill the tape rings + the sound-on-sound loop
  // buffer and reset the write indices (the erase button's engine half).
  void erase();

  // Meters (relaxed atomic loads; UI-thread safe). Peak dBFS at the engine
  // in/out with a -60 floor.
  float inputLevelDb() const noexcept { return inMeterDb_.load(std::memory_order_relaxed); }
  float outputLevelDb() const noexcept { return outMeterDb_.load(std::memory_order_relaxed); }

  // Test seams (derived law readouts — not state, no locks, audio-thread
  // safe to read).
  double derivedDelayMs() const { return eptape::epDelayMs(params_.delay); }
  double derivedDelaySamples() const { return delaySamp_; }
  double derivedVarispeedIps() const { return eptape::epVarispeedIps(params_.varispeed); }
  // The sustain -> feedback loop gain the engine currently runs (the
  // self-oscillation contract: derivedLoopGain() crosses 1.0 near
  // SUSTAIN = 5 at the factory RECORD LEVEL).
  double derivedLoopGain() const { return loopGain_; }
  // The sound-on-sound loop length in samples (mode 2 only).
  double derivedSosLoopSamples() const { return static_cast<double>(sosLoopLen_); }
  // The wear wobble depth the transport currently runs (the WOW knob scales
  // the age law: kWowDepth x wear x the knob face -- 0 = a steady transport).
  double derivedWowDepth() const { return wowDepth_; }
  // The read length each head targets in samples: the base delay law x the
  // head multiplier (kEpHeadMult: 1.0 / 1.9 / 2.75 -- the pre-modulation
  // nominal the transport wobble rides on).
  double derivedHeadDelaySamples(int head) const {
    const size_t h = static_cast<size_t>(head < 0 ? 0 : (head > 2 ? 2 : head));
    return delaySamp_ * eptape::kEpHeadMult[h];
  }
  // The last smoothed read position of one head on the MAIN mechanism (the
  // ensemble-decorrelation test seam: the per-head wear-wobble trace rides
  // here; heads not currently read hold their last value).
  double headReadPosSamp(int head) const {
    const size_t h = static_cast<size_t>(head < 0 ? 0 : (head > 2 ? 2 : head));
    return mech_[0].headPos_[h];
  }
  // The head-count FEEDBACK normalization the engine currently runs:
  // 1 / activeHeadCount (the head-count loop-gain law -- it scales the sum
  // that feeds the feedback loop only; the wet OUTPUT is the unweighted
  // head sum). Exactly 1.0 with one active head -- the H1-alone
  // (factory-default) rendering is bit-identical to the pre-heads engine.
  double derivedHeadNorm() const { return headNorm_; }
  // The FLUTTER modulation depth the read path currently runs (the knob
  // law: kEpFlutterKnobDepth x the face -- 0 = pure regular read).
  double derivedFlutterDepth() const { return flutterKnobDepth_; }
  // The mid bell's five coefficient words for one channel (b0, b1, b2, a1,
  // a2; a0-normalised DF-I). The centre-transparency gate pins these to the
  // exact passthrough set at 0 dB gain (b0 == 1, b1 == a1, b2 == a2 -- the
  // DF-I identity map), which IS the no-bell response bit for bit.
  std::array<double, 5> midBellCoefsForTest(int channel) const {
    const Biquad& q = toneMid_[static_cast<size_t>(channel < 1 ? 0 : 1)][0];
    return {q.b0, q.b1, q.b2, q.a1, q.a2};
  }
  // The hum bed frequency (Hz) — 60 Hz by law.
  static constexpr double kHumHz = 60.0;

  // The tuning-sweep test seams (the 2026-12 oscillation-audit wave; the
  // ReverbChorusSweep precedent): the measurement sweep overrides the
  // character loop-gain scalar / in-loop HF-loss corner to find the shipped
  // constants; the production paths read the EpTapeRanges.h table (the
  // overrides stay at their inert defaults). friend struct below.
  double testLoopGainScale_ = 0.0;  // > 0 overrides vo.loopGainScale
  double testLoopLpHz_ = -1.0;      // >= 0 overrides vo.loopLpHz
  friend struct EpTapeLoopSweep;

 private:
  // ------------------------------------------------------------------------
  // TapePreamp — the record-stage colour stage. Two characters:
  //   Early: a ~2.2 kHz pre-emphasis (a one-pole lowpass blended back into
  //          the signal — the classic bright front-end HF lift) into an
  //          ASYMMETRIC soft-clip stage (the two knees bent apart — the
  //          even-order content that gives the character its edge).
  //   Late:  the darker, softer stage — no pre-emphasis lift, a gentler
  //          symmetric saturation with a higher clip threshold.
  // A DC blocker (one-pole HP) precedes everything; the output passes the
  // fixed -5 dB loop-capture stage downstream. Framework-free streaming
  // state; coefficients designed in EpTapeDSP::designCoefs().
  // ------------------------------------------------------------------------
  class TapePreamp {
   public:
    void design(double sampleRate, double preLpHz, double clipThresh,
                double preEmph, double makeup);
    void reset() {
      dcX1_ = dcY1_ = 0.0f;
      preLpY_ = 0.0f;
    }
    // One sample: DC block -> pre-emphasis (Early only) -> soft clip.
    float process(float x) {
      // DC blocker: y = a*(y_prev + x - x_prev).
      const float dx = static_cast<float>(dcHpA_) * (dcY1_ + x - dcX1_);
      dcX1_ = x;
      dcY1_ = dx;
      float v = dx;
      // Pre-emphasis (Early): v += k*(v - lp(v)); the lowpass memories the
      // HF band the lift adds back.
      if (preEmph_ > 0.0) {
        preLpY_ += static_cast<float>(preLpA_) * (v - preLpY_);
        v += static_cast<float>(preEmph_) * (v - preLpY_);
      }
      // Soft clip: the house fifth-order odd polynomial, scaled by the
      // threshold (unity small-signal slope, bounded), then the character
      // level makeup (the 2026-12 calibration: Early matched to Late).
      return static_cast<float>(softClip(v, thresh_) * makeup_);
    }

   private:
    // The bounded soft-clip law (the house fifth-order odd polynomial — the
    // AmpSpring saturation idiom; unity small-signal slope, bounded).
    static float softClip(float x, double thresh) {
      const float c = static_cast<float>(x / thresh);
      const float cc = c < -2.0f ? -2.0f : (c > 2.0f ? 2.0f : c);
      const float c2 = cc * cc;
      return ((c2 * 0.01618172839506173 - 0.18962962962962962) * c2 + 1.0f) *
             cc * static_cast<float>(thresh);
    }

    float dcX1_ = 0.0f, dcY1_ = 0.0f;  // DC blocker state
    float preLpY_ = 0.0f;              // the pre-emphasis lowpass memory
    double dcHpA_ = 1.0;               // the DC-blocker one-pole coefficient
    double preEmph_ = 0.0;             // the pre-emphasis lift amount (0 = Late)
    double preLpA_ = 1.0;              // the pre-emphasis lowpass coefficient
    double thresh_ = 1.5;              // the soft-clip threshold
    double makeup_ = 1.0;              // the character level makeup gain
  };

  // ------------------------------------------------------------------------
  // TapeDelayLine — the circular tape ring: a power-of-two write buffer read
  // at fractional positions behind per-head one-pole read-pointer smoothers
  // (the head-gap smoothing — click-free on every delay/speed move). ONE
  // shared write, up to kHeadCount fractional read heads on the SAME ring
  // (the multi-head extension: each head glides its own pointer; the
  // caller sums the reads UNWEIGHTED for the wet output and normalizes the
  // sum by the active-head count for the feedback path -- the
  // head-count loop-gain law). Allocation happens in prepare() only.
  // ------------------------------------------------------------------------
  class TapeDelayLine {
   public:
    static constexpr int kHeadCount = 3;
    void prepare(uint32_t capacity) {
      capacity_ = capacity;
      mask_ = capacity - 1;
      buf_.assign(capacity, 0.0f);
      writeIdx_ = 0;
      readPos_.fill(0.0);
    }
    void reset() {
      std::fill(buf_.begin(), buf_.end(), 0.0f);
      writeIdx_ = 0;
      readPos_.fill(0.0);
    }
    // Push one sample at the write head (push-then-pop: the write lands
    // before the next sample's read — the TapeEcho transport idiom).
    void push(float v) {
      buf_[writeIdx_] = v;
      writeIdx_ = (writeIdx_ + 1) & mask_;
    }
    // Smooth read head `head`'s pointer toward the target (the head-gap
    // one-pole, ONE state word per read head on the shared ring); returns
    // the smoothed position in samples behind the write head.
    double glideRead(int head, double target, double coef) {
      double& pos = readPos_[static_cast<size_t>(head < 0 ? 0
                                                    : (head >= kHeadCount ? kHeadCount - 1
                                                                          : head))];
      pos += coef * (target - pos);
      return pos;
    }
    // Linear-interpolated read `delaySamp` samples behind the CURRENT write
    // head (the caller glides the pointer first; the position is the
    // one-pole-smoothed glide target, so the read tracks it).
    float readAt(double delaySamp) const {
      double r = static_cast<double>(writeIdx_) - delaySamp;
      const double cap = static_cast<double>(capacity_);
      while (r < 0.0) r += cap;
      while (r >= cap) r -= cap;
      const int i0 = static_cast<int>(r) & static_cast<int>(mask_);
      const int i1 = (i0 + 1) & static_cast<int>(mask_);
      const float f = static_cast<float>(r - std::floor(r));
      return buf_[static_cast<size_t>(i0)] * (1.0f - f) +
             buf_[static_cast<size_t>(i1)] * f;
    }
    uint32_t capacity() const { return capacity_; }

   private:
    std::vector<float> buf_;
    uint32_t capacity_ = 0;
    uint32_t mask_ = 0;
    uint32_t writeIdx_ = 0;
    std::array<double, TapeDelayLine::kHeadCount> readPos_{};  // one glide state per read head
  };

  // ---- One tape mechanism (MAIN or AUX): preamp + delay line + transport +
  // feedback + envelopes. All per-channel state lives here. ----
  struct Mechanism {
    TapePreamp preamp;
    TapeDelayLine line;
    // The transport kernel.
    double phase = 0.0;                    // the phase counter (wraps on cap)
    double wowPhase = 0.0, flutterPhase = 0.0;
    double flutPhase = 0.0;                // the FLUTTER knob layer's sine phase
    double flutNoiseLp = 0.0;              // its lowpassed LCG noise state
    double jitterA = 0.0, jitterB = 0.0;   // the AGE jitter seeds (re-seeded on wrap)
    // The feedback loop state.
    float fbBpZ1 = 0.0f, fbBpZ2 = 0.0f;    // in-loop bandpass (DF-I state)
    float fbLpY = 0.0f;                    // the character in-loop HF loss (one-pole state; the modes-wave voicings only)
    // The sustain envelope follower (tracks the delayed read).
    float env = 0.0f;
    // The head-gap lowpass on the read (AGE-scaled cutoff).
    float headLpY = 0.0f;
    // The capture smoother (the one-pole that feeds the ring write).
    float capSmooth = 0.0f;
    // The last smoothed read position per head (the ensemble-decorrelation
    // test seam; the audio thread writes, nothing reads on the hot path).
    std::array<double, TapeDelayLine::kHeadCount> headPos_{};
  };

  // A direct-form-I biquad (the tone bank / the in-loop bandpass).
  // Coefficients are normalised (a0 == 1); written by the RBJ designers in
  // the .cpp.
  struct Biquad {
    double b0 = 0.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    double z1 = 0.0, z2 = 0.0;
    void reset() { z1 = 0.0; z2 = 0.0; }
    double process(double x) {
      const double y = b0 * x + z1;
      z1 = b1 * x - a1 * y + z2;
      z2 = b2 * x - a2 * y;
      return y;
    }
  };

  // A two-pole parameter smoother (the house 2-pole bank form): advances
  // toward target with the documented k1/k2 coefficients (~20 ms 2nd-order
  // Butterworth slew, rate-scaled in designCoefs()).
  struct Smoother2 {
    double y1 = 0.0, y2 = 0.0;
    double k1 = 0.0, k2 = 0.0;
    void reset() { y1 = y2 = 0.0; }
    void arm(double tauSec, double sr) {
      // Two matched one-poles (each tau/1.55-scaled for the 2nd-order
      // Butterworth shape), rate-scaled; DC gain exactly 1.
      const double a = 1.0 - std::exp(-1.0 / ((tauSec / 1.55) * sr));
      k1 = 2.0 * a;
      k2 = -a * a;
    }
    double process(double target) {
      const double y = k1 * y1 + k2 * y2 + (1.0 - k1 - k2) * target;
      y2 = y1;
      y1 = y;
      return y;
    }
  };

  // The RBJ biquad designers (the tone bank + the in-loop bandpass): the
  // cookbook lowshelf/highshelf/bandpass, normalised a0 == 1, written into
  // the five coefficient words of a Biquad.
  static void writeLowShelf(Biquad& q, double hz, double gainDb, double sr);
  static void writeHighShelf(Biquad& q, double hz, double gainDb, double sr);
  static void writeBandPass(Biquad& q, double hz, double qVal, double sr);
  // The RBJ peaking bell (the tone bank's MID): a0-normalised; at 0 dB gain
  // the coefficients reduce to the exact passthrough set (the centre =
  // transparent law).
  static void writePeakingBell(Biquad& q, double hz, double qVal, double gainDb,
                               double sr);

  // Design the whole coefficient set for the current params (message
  // thread): the preamp characters, the tone bank, the feedback law, the
  // LFO rates and every derived readout. Called by setParams() and prepare().
  void designCoefs();
  // Advance one mechanism's transport kernel (phase counter + AGE re-seed +
  // wobble/flutter phase advances + the FLUTTER knob layer) and return its
  // shared (head-independent) modulation term. The per-head wear-wobble sine
  // is computed by the caller: its phase offset (kEpHeadWowPhaseOff) is what
  // makes the heads ensemble.
  void transportStep(Mechanism& m, double& flutOut);
  // One mechanism's full per-sample step: read -> head-gap LP -> envelopes
  // -> feedback -> capture write (push-then-pop) -> tone bank. Returns the
  // wet contribution (pre-pan, pre-volume).
  float mechanismStep(Mechanism& m, double xIn, int bankIdx);
  // The ducking curve: the dry-input envelope through (16^d - 1)/15 capped
  // at 0.33 (the documented duck law).
  double duckCurve(double envVal) const;
  // The NaN guard (the house law): a state word whose bit pattern is
  // non-finite (exponent all-ones) is forced to zero — never propagated.
  static float guard(float v) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    return (bits & 0x7fffffffu) > 0x7f800000u ? 0.0f : v;
  }

  Params params_{};
  bool prepared_ = false;
  double sampleRate_ = 48000.0;

  // The two tape mechanisms: [0] = MAIN (echoes input-L), [1] = AUX (echoes
  // input-R). In mono only MAIN runs.
  std::array<Mechanism, 2> mech_;

  // The sound-on-sound loop buffer (mode 2): one stereo pair of rings,
  // ~20 s long (the loop length L; the ring capacity is the next power of
  // two STRICTLY above L, so the read one loop behind the write head is
  // always a distinct cell); the wet return writes in, the read passes
  // attenuate ~1 dB per loop and replace the wet.
  std::vector<float> sosBuf_[2];
  uint32_t sosLoopLen_ = 0;   // the loop length L (samples)
  uint32_t sosCap_ = 0;       // the ring capacity (power of two > L)
  uint32_t sosWrite_[2] = {0, 0};
  double sosLoopGain_ = 1.0;  // the per-pass attenuation (linear, -1 dB law)

  // The delay length in samples (both mechanisms share the knob; each head
  // reads it x its kEpHeadMult multiplier).
  double delaySamp_ = 0.0;
  // The head routing mask (the TapeEcho idiom, rebuilt on every design):
  // bit h set = head h+1's read joins the playback sum; no bit = no echo
  // return (the record write keeps running).
  int headMask_ = 0;
  // The head-count FEEDBACK normalization (the head-count loop-gain law):
  // 1 / activeHeadCount, applied to the playback sum ON THE FEEDBACK PATH
  // ONLY (the wet output is the un-weighted head sum) so the shared feedback
  // path runs the calibrated per-lap loop gain at ANY head count (the
  // un-weighted sum scaled it ~N x). Exactly 1.0 with one active head (the
  // factory H1-alone default is bit-identical to the pre-heads engine).
  double headNorm_ = 1.0;

  // Designed coefficients (message thread; read-only in process).
  double loopGain_ = 0.0;          // the sustain law -> feedback gain
  // The character in-loop HF loss (the 2026-12 oscillation-audit retune):
  // a one-pole on the feedback read between the bandpass and the saturation.
  // OFF for every legacy row and Studio/Vintage/Worn/Slap (loopLpHz == 0 ->
  // the stage is skipped entirely -> bit-identical rendering); the
  // high-loop-gain character modes (Dub/Cosmic) carry a corner that darkens
  // every lap AND pulls the bandpass-family loop gain below unity through
  // the controllable Feedback range.
  bool loopLpOn_ = false;
  double loopLpCoef_ = 0.0;
  double recGain_ = 0.0;           // the record level (linear)
  double preampStage_ = 0.562341;  // the fixed -5 dB capture stage (10^(-5/20))
  double wetTrim_ = 1.0;           // the wet-path calibration trim (unity at the factory point)
  double noiseFloor_ = 0.0;        // the character-mode noise-bed floor added to the NOISE knob (0 = knob-only; the legacy modes are exactly 0)
  double echoVol_ = 1.0;           // the echo-volume scalar
  double duckDepth_ = 0.0;         // the ducking depth 0..1
  double ageFrac_ = 1.0;           // 1 = clean (the jitter/wobble scale is 1 - ageFrac)
  double inGainLin_ = 1.0;         // the IN trim target (linear)
  double outGainLin_ = 1.0;        // the OUT trim target (linear)
  // The tone bank (per channel: bass shelf + treble shelf; the two entries
  // per channel carry identical coefficients — the per-channel state words
  // are what differ).
  std::array<Biquad, 2> toneBass_[2];
  std::array<Biquad, 2> toneTreble_[2];
  // The tone bank's midrange peaking bell (per channel; identical
  // coefficients per channel, the shelves' pattern). At 0 dB gain the
  // design is the exact passthrough -- the centre face never shifts unity.
  std::array<Biquad, 2> toneMid_[2];
  // The feedback in-loop bandpass coefficients (shared; both channels).
  Biquad fbBand_;
  // The head-gap lowpass cutoff (Hz; AGE-scaled).
  double headGapHz_ = 4500.0;
  // The transport wobble laws.
  double wowDepth_ = 0.003, flutterDepth_ = 0.0005;  // fractions of the delay (wear-scaled)
  double wowPhaseInc_ = 0.0, flutterPhaseInc_ = 0.0;
  // The FLUTTER knob layer (the fast irregular read-path shimmer: an 8 Hz
  // sine mixed with lowpassed LCG noise, depth-scaled by the knob -- 0 = off).
  double flutterKnobDepth_ = 0.0;
  double flutPhaseInc_ = 0.0, flutNoiseCoef_ = 0.0;
  uint32_t flutLcg_ = 0x19660FDu;      // the flutter layer's own LCG (the wear-jitter lcg_ never moves)
  double phaseCap_ = eptape::kEpPhaseCapSamples;
  // The read-rate offset from the varispeed law: (ips/ref - 1) x 3 %.
  double readRateOffset_ = 0.0;
  // The slew coefficients (rate-scaled one-poles).
  double headGlideCoef_ = 0.0;     // the read-pointer glide (~20 ms)
  double envAttackCoef_ = 0.0, envReleaseCoef_ = 0.0;
  double duckAttackCoef_ = 0.0, duckReleaseCoef_ = 0.0;
  double headLpCoef_ = 0.0;
  double capSmoothCoef_ = 0.0;
  // The ducking detector envelope (the dry-input follower; global — the
  // duck law is one detector for the pair).
  double duckEnv_ = 0.0;
  // The hum/noise bed (built in prepare for the current rate).
  std::vector<float> humTable_;    // one period of the 60 Hz sine
  std::vector<float> noiseTable_;  // ~1 s of lowpassed tape hiss
  uint32_t humIdx_ = 0;
  uint32_t noiseIdx_ = 0;
  uint32_t lcg_ = 0x2545F491u;     // the deterministic noise-bed / jitter LCG

  // The smoothed engine controls (per-sample glides; the 2-pole bank form).
  Smoother2 mixSm_;   // the engine MIX glide (one control, both channels)
  Smoother2 inSm_;    // the IN trim glide
  Smoother2 outSm_;   // the OUT trim glide

  // Meters (relaxed atomics; -60 dB floor on the dB domains).
  std::atomic<float> inMeterDb_{-60.0f};
  std::atomic<float> outMeterDb_{-60.0f};
};