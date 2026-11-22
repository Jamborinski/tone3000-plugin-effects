#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

#include <cmath>
#include <cstdint>
#include <vector>

/**
 * Studio Delay: a ChainBlockType::EFFECT block (EffectKind::StudioDelay).
 *
 * A 17-mode multi-mode studio delay. Like the Delay block it is model-less:
 * it produces the block's wet signal (the echo + diffusion) in place and the
 * surrounding In / EQ / Mix / Out machinery does the rest. process() replaces
 * the dry in the buffer with the wet; the block's Mix blends it against the
 * dry copy.
 *
 * Engine: one feedback comb per channel is the body (each ring carries a
 * decaying echo train e[n] = x[n] + fb * e[n - D], the tap D behind the write
 * head is the wet). Every mode builds its character around that body with a
 * different set of feedback-loop stages and a different tap-modulation law:
 *
 *   0  Digital    clean comb + 3-voice LCG noise-LFO delay modulation +
 *                 13-pole LP cascade (tone) + Schroeder allpass diffusion
 *   1  Pitch      the tap rides a polyphase fractional resampler driven by
 *                 noise-LFO voices -> pitch-modulated echo (the echo itself is
 *                 the standard delay line)
 *   2  BBD        the `fc ∝ 1/T` time<->tone law (longer = darker) + per-pass
 *                 loss; 2-state allpass colour
 *   3  PitchDuck  BBD line + 3-band side-chain ducking
 *   4  HiFi       8.24 fixed-point LFO tables drive per-tap delays; allpass-
 *                 smoothed stereo distribution + ramp diffusion (clean, no
 *                 saturation)
 *   5  Tape       4-point LCG wobble (wow/flutter) on the tap + exp-quant
 *                 soft-clip LUT + bias noise floor
 *   6  BBDuck     tape family + ducking
 *   7  RevPitch   allpass diffusion (13-stage x3, 4-state x8) + a level
 *                 follower in the loop + resonant LP tone
 *   8  Ghost      resonant biquad LP + noise modulation
 *   9  LoFi       noise-LFO trio + soft-knee level follower + extra damping
 *   10 DuckTape   tape family + gate/duck envelope + extra allpass diffusion
 *   11 Clarity    8-tap delay-ramp diffusion + ring-LP spread + 13-pole LP tone
 *   12 ChromeTape resonant biquad LP (metallic tilt) + noise modulation
 *   13 RichPitch  variable-tap fractional delay (256-entry LUT interp) +
 *                 allpass smoothing
 *   14 PhaserDDL  4-section allpass phaser ladder + delay
 *   15 Quartz     sparse noise-LFO trio (crystalline, less smeared)
 *   16 Analog     resonant biquad LP + 2-state allpass (warm, lightest)
 *
 * The DENSITY axis (0..4) is the mode's sub-variant selector: 0 = the main
 * shape, 1-3 = formula-tuned light/medium shapes (a subtle depth/width bump),
 * 4 = the wide/double shape (doubled diffusion voices + deeper modulation).
 *
 * Primitives are all self-contained and causal (1-pole, biquad, allpass,
 * LCG, LUT, resampler) -> ZERO added latency (the zero-latency law). The
 * soft-clip / level-follower / ducking stages keep their loop gain < 1 so
 * every mode stays stable (the allpass-loop-stability law).
 *
 * Threading, like Delay: prepare() from prepareToPlay sizes the rings + LUTs;
 * setParams() on the message thread under chainMutex; process() on the audio
 * thread with zero allocation (all state pre-allocated in prepare()).
 */
class StudioDelay {
 public:
  static constexpr int kMaxChannels = 2;
  static constexpr int kNumModes = 17;
  static const char* modeName(int index) {
    static const char* names[17] = {"Digital", "Pitch", "BBD", "PitchDuck",
                                    "HiFi", "Tape", "BBDuck", "RevPitch",
                                    "Ghost", "LoFi", "DuckTape", "Clarity",
                                    "ChromeTape", "RichPitch", "PhaserDDL",
                                    "Quartz", "Analog"};
    return names[juce::jlimit(0, kNumModes - 1, index)];
  }
  static constexpr double kMinTimeMs = 5.0;
  static constexpr double kMaxTimeMs = 10000.0;   // internal engine max (10 s)
  static constexpr double kKnobMaxTimeMs = 1000.0; // the free-time knob's max (1 s)
  static constexpr double kMinFeedback = 0.0;
  static constexpr double kMaxFeedback = 0.9;
  static constexpr double kMinTone = 0.0;    // 0 = bright, 1 = dark (high-cut)
  static constexpr double kMaxTone = 1.0;
  static constexpr double kMinSpread = 0.0;  // 0 = L/R same time
  static constexpr double kMaxSpread = 1.0;  // 1 = L 0.5x, R 1.5x the base time
  static constexpr double kSpreadDepth = 0.5;
  static constexpr double kMinMod = 0.0;    // 0 = no delay modulation
  static constexpr double kMaxMod = 1.0;
  static constexpr double kMinDensity = 0.0;
  static constexpr double kMaxDensity = 4.0; // 0..4 sub-variant (4 = wide)
  static constexpr double kMinDucking = 0.0;
  static constexpr double kMaxDucking = 1.0;
  static constexpr double kMinEqLow = 0.0, kMaxEqLow = 1.0;
  static constexpr double kMinDiffSize = 0.0, kMaxDiffSize = 1.0;
  static constexpr double kMinColorDrive = 0.0, kMaxColorDrive = 1.0;
  static constexpr double kMinColorAge = 0.0, kMaxColorAge = 1.0;
  static constexpr int kNumStyles = 5;  // Single/Dual/Ratio/PingPong/Quad (user m02502)
  // Modulation rate face: 0..1 -> Hz on a log law (kMinModHz..kMaxModHz).
  static constexpr double kMinModHz = 0.05;
  static constexpr double kMaxModHz = 20.0;
  static double modRateHz(double n) {
    const double t = juce::jlimit(0.0, 1.0, n);
    return kMinModHz * std::pow(kMaxModHz / kMinModHz, t);
  }
  // Full-depth tap wobble in ms (the noise-LFO / wobble depth at Mod = 1).
  static constexpr double kModWobbleMs = 6.0;
  // Tap A-D time offsets as a fraction of the base delay (the 4-tap multi-tap).
  static constexpr double kTapAFrac = 0.50;
  static constexpr double kTapBFrac = 0.33;
  static constexpr double kTapCFrac = 1.50;
  static constexpr double kTapDFrac = 2.00;
  static constexpr float  kTapMix = 0.15f;   // each enabled tap's mix gain

  struct Params {
    double timeMs = 300.0;    // base echo time
    double feedback = 0.5;    // echo decay per pass
    double tone = 0.5;        // high-cut on the feedback (0 = bright, 1 = dark)
    double spread = 0.0;      // 0 = L/R same time; 1 = L 0.5x, R 1.5x
    double mod = 0.0;         // noise-LFO / wobble DEPTH (0 = off)
    double modRate = 0.5;     // 0..1 -> Hz (modRateHz)
    int mode = 0;             // 0..16 (kNumModes)
    double density = 0.0;     // 0..4 sub-variant (4 = wide)
    double ducking = 0.0;     // 0..1 side-chain duck depth (PitchDuck/BBDuck/
                              // DuckTape + the duck family)
    double eqLow = 0.0;       // 0..1 high-pass blend on the repeats (EQ Low)
    double diffSize = 0.5;    // 0..1 allpass diffusion size (4-state .. 13-stage)
    double colorDrive = 0.0;  // 0..1 soft-clip drive on the repeats (COLOR Drive)
    double colorAge = 0.0;    // 0..1 delay-dependent darkening (COLOR Age)
    int style = 0;           // 0=Single, 1=Dual, 2=Ratio, 3=PingPong, 4=Quad
    bool tapA = false;       // Taps A-D: 4 extra taps at related times
    bool tapB = false;
    bool tapC = false;
    bool tapD = false;
    bool dcBlock = false;     // armed in the production chain (ChainBlock::
                              // studioDelayParams), off in the standalone
                              // engine so the pure math stays pinnable
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  /** Lane hint: 0 = left side of the pair, 1 = right. Keeps the spread split
      consistent in mono-chain vs stereo-chain mode (see Delay::setLane). */
  void setLane(int lane);
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const;
  const Params& params() const { return params_; }

 private:
  struct Ring {
    std::vector<float> buf;
    uint32_t size = 0, mask = 0, write = 0;
    void init(uint32_t minSize) {
      uint32_t n = 1;
      while (n < minSize) n <<= 1;
      size = n;
      mask = n - 1;
      buf.assign(static_cast<size_t>(n), 0.0f);
      write = 0;
    }
    void clear() {
      std::fill(buf.begin(), buf.end(), 0.0f);
      write = 0;
    }
  };

  // Fractional ring read (linear interp between the two samples behind the
  // live write head); exactly the integer tap at a whole-number position.
  float readAt(const Ring& ring, uint32_t writePos, float tapSamples) const;

  // --- Primitives (see the class comment for what each does) ---
  float lcg();                        // 15-bit LCG, out in [-1, 1) (mutates lcgState_)
  void advanceNoiseLFO(float rate);        // 3-voice LCG noise-LFO
  float noiseLfoSum() const;               // weighted sum of the 3 voices
  void advanceWobble(float rate);          // 4-point tape wobble driver
  float wobbleSum() const;                 // weighted sum of the 4 voices
  // Filters (all causal):
  void lpCascade13(float& y, float x, float alpha, float* state) const;
  void twoStateAllpass(float& y, float x, float g, float* state) const;
  void fourStateAllpass(float& y, float x, float g, float* state) const;
  void thirteensAllpass(float& y, float x, float g, float* state) const;
  void resonantBiquadLp(float& y, float x, float f, float q, float* state) const;
  void metallicPeak(float& y, float x, float f, float q, float* state) const;
  float softClipLut(float x) const;        // exp-quant soft clip (LUT)
  void levelFollower(float& y, float x, float* state) const;  // soft-knee
  float duckEnvelope(float x);             // 3-band side-chain duck gain
  // Pitch: a causal polyphase fractional resampler (linear, no look-ahead).
  // `line` is a 4-float per-channel delay line, `phase` a 1-float phase.
  void resampleTap(float& y, float x, float* line, float* phase);

  // --- State ---
  std::vector<Ring> rings_;
  double sampleRate_ = 0.0;
  double delaySamples_ = 0.0;        // target delay time (samples)
  double currentDelaySamples_ = 0.0; // actual tap (slewed toward the target)
  double slewStep_ = 0.0;
  int slewLeft_ = 0;
  bool primed_ = false;
  double targetOffsetSamples_ = 0.0; // L/R half-offset (spread), target
  double offsetSamples_ = 0.0;       // actual offset (slewed)
  double offStep_ = 0.0;
  int offLeft_ = 0;
  int lane_ = 0;
  double dcCoeff_ = 0.0;
  Params params_;

  // Per-mode stage flags (set in setParams; see the class comment).
  bool useCascade_ = false;   // 13-pole LP tone (Digital/LoFi/Quartz)
  bool useBiquad_ = false;    // resonant LP (HiFi/Ghost/Clarity/ChromeTape/
                              // RichPitch/Analog/RevPitch)
  bool useBbd_ = false;       // 1/T time<->tone law (BBD/PitchDuck/BBDuck)
  bool useTapeSat_ = false;   // exp-quant soft-clip LUT (Tape/BBDuck/DuckTape)
  bool useWobble_ = false;    // 4-pt wobble driver (Tape/BBDuck/DuckTape)
  bool useDuck_ = false;      // side-chain ducking (PitchDuck/BBDuck/DuckTape)
  bool useLevelFol_ = false;  // loop level follower (LoFi/RevPitch)
  bool useResample_ = false;  // polyphase resample tap (Pitch/RichPitch)
  bool usePhaser_ = false;    // phaser ladder (PhaserDDL)
  bool useMetal_ = false;     // metallic resonant peak (ChromeTape)
  bool diffusionOn_ = false;  // allpass diffusion (density > 0)
  float duckDepth_ = 0.0f;
  // Per-mode tone constants (set in setParams): the 7 biquad modes each get
  // their OWN cutoff + resonance (not one shared filter), and the 3 cascade
  // modes each get their OWN 1-pole alpha, so the personalities separate.
  float biqFreq_ = 1000.0f;    // per-mode biquad LP cutoff (Hz)
  float biqQ_ = 1.0f;          // per-mode biquad LP resonance
  float cascadeAlpha_ = 0.95f; // per-mode cascade 1-pole alpha
  float hpAlpha_ = 0.0f;    // 1-pole HP coeff (100 Hz pole, EQ Low)

  uint32_t lcgState_ = 0x269ec3;     // LCG seed (the measured 15-bit LCG)
  // 3-voice noise-LFO (delay modulation; Digital/LoFi/Quartz/Pitch family):
  // each voice re-randomises its output on wrap, phase advances by rate.
  float noiseOut_[3] = {0, 0, 0};
  float noisePhase_[3] = {0, 0, 0};
  // 4-point tape wobble driver (wow/flutter; Tape/BBDuck/DuckTape family).
  float wobbleOut_[4] = {0, 0, 0, 0};
  float wobblePhase_[4] = {0, 0, 0, 0};
  float wobbleStep_[4] = {0, 0, 0, 0};

  // Filter state (per channel): 13-pole LP cascade (13 states), 2-state allpass
  // (2 states), 4-state allpass (4 states), 13-stage allpass (13 states),
  // resonant biquad LP (2 states). L/R pairs.
  std::vector<float> lpCascade_;   // 13 * 2
  std::vector<float> ap2_;         // 2 * 2
  std::vector<float> ap4_;         // 4 * 2
  std::vector<float> ap13_;        // 13 * 2
  std::vector<float> biquad_;      // 4 per channel (x1, x2, y1, y2)
  std::vector<float> metal_;       // 4 per channel (ChromeTape peaking-EQ state)
  std::vector<float> hp_;        // 1 per channel (EQ Low high-pass state)
  std::vector<float> ageLp_;     // 1 per channel (COLOR Age low-pass state)
  std::vector<float> wetL_;     // numSamples (STYLE MS/Single recombine)
  std::vector<float> clipLut_;     // 64-entry exp-quant soft-clip LUT
  std::vector<float> levelFol_;    // 2 * 2 (threshold state)
  float duckLevel_ = 0.0f;         // side-chain duck envelope state
  float duckSc_[3] = {0, 0, 0};    // 3-band side-chain level states
  // Pitch resampler: a small causal polyphase line (delay + phase).
  std::vector<float> pitchBuf_;    // 2 * 4 (a short per-channel resample line)
  float pitchPhase_[2] = {0, 0};
  // HiFi 8.24 fixed-point LFO tables (256 rows x 2, L/R) + phase accumulators.
  std::vector<float> hifiLut_;     // 2 * 512 (256 rows x 2, x2 channel)
  uint32_t hifiAcc_[2] = {0, 0};
  int32_t hifiInc_[2] = {0, 0};
  // RichPitch 256-entry fractional-interp LUT (per channel, stride 2).
  std::vector<float> richLut_;     // 2 * 512
  // Phaser ladder (PhaserDDL): 4 allpass sections (2 states each) per channel.
  std::vector<float> phaser_;      // 2 * 8
};
