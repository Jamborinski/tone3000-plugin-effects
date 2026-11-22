#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

#include <vector>

/**
 * Overdrive: a ChainBlockType::EFFECT block (EffectKind::Overdrive).
 *
 * A 12-pedal overdrive / fuzz / booster multimeter. Like the Delay block it is
 * model-less: it produces the block's driven (wet) signal in place and the
 * surrounding In / EQ / Mix / Out machinery does the rest. process() replaces
 * the dry in the buffer with the driven signal; the block's Mix blends it
 * against the dry copy.
 *
 * The engine is the shared sub-engine pipeline of a 12-pedal drive multimeter:
 * every pedal runs the same core chain
 *
 *   x = in · inputTrim · preGain · driveGain   (inputTrim = the fixed +12 dBu
 *        internal feed; driveGain from the drive polynomial)
 *   x = tanh(x·softK)/tanh(softK)       (per-pedal soft-clip: the saturation character)
 *   x = clip(x, ±clipT)                 (the per-pedal overdrive ceiling)
 *   x -= bias1
 *   x = tone(x)                         (per-pedal: 1-pole LP / resonant / 3-band)
 *   x *= outGain
 *   x = postTone(x)                     (a light per-pedal post LP)
 *   x -= bias2
 *   x = post(x)                         (the delta first-order IIR smoother)
 *   out = x · levelGain
 *
 * and each pedal's character is a per-pedal coefficient set (drive ceiling,
 * tone range, post LP, biases, outGain, a few special-case kernels). The two
 * shared transfer polynomials (the "drive" S-curve and its "mirror"
 * complement) shape the drive knob; the master clip and the delta-IIR post are
 * universal to every pedal.
 *
 * The 12 modes (the pedal axis, EffectKind::Overdrive `mode`):
 *   0  808-Scream     scream/distortion, mid-heavy
 *   1  9-Scream       scream/distortion (9-series, brighter)
 *   2  B-Drive        clean drive/boost (mild)
 *   3  O-Drive        overdrive, tone = the drive polynomial
 *   4  S-Drive        overdrive
 *   5  One-Distortion steepest drive curve (cubic powers)
 *   6  BAT-Distortion resonant tone (the resonator)
 *   7  XXL-Distortion heaviest drive
 *   8  M-Distortion   3-band (low/mid/high)
 *   9  F-Fuzz         fuzz (soft-clip transfer)
 *   10 M-Fuzz         fuzz + attenuated tail
 *   11 T-Boost        no drive/tone: a fixed boost (the 0.99/0.01 law)
 *
 * Primitives are all self-contained and causal (1-pole, biquad, hard clip,
 * delta IIR) -> ZERO added latency (the zero-latency law).
 *
 * Threading, like Delay/StudioDelay: prepare() from prepareToPlay sizes the
 * per-channel state; setParams() on the message thread under chainMutex;
 * process() on the audio thread with zero allocation.
 */
class Overdrive {
 public:
  static constexpr int kMaxChannels = 2;
  static constexpr int kNumModes = 12;
  // The fixed internal input feed: a +12 dBu line-level source (the user's
  // interface is set to +12 dBu) is driven into the pedal internally, so the
  // block's In knob stays at unity and the pedal breaks up at a sensible level.
  static constexpr double kInternalInputDb = 12.0;
  static const char* modeName(int index);

  struct Params {
    int mode = 0;        // 0..11 (kNumModes)
    double drive = 0.5;  // 0..1 (DRIVE / DISTORTION / FUZZ / OVERDRIVE)
    double tone = 0.5;   // 0..1 (TONE: 0 = bright, 1 = dark)
    double level = 0.5;  // 0..1 (LEVEL / OUTPUT)
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const;
  const Params& params() const { return params_; }

  // The "drive" S-curve, domain x∈[0,1] -> [0,1] (the master gain-vs-knob law).
  // p(0)=0, p(0.25)≈0.114, p(0.5)≈0.464, p(0.75)≈0.884, p(1)=1.
  static float drivePoly(float x);
  // The "mirror" complement: q(x) = 1 − p(1−x) (rising, low→high).
  static float mirrorPoly(float x);

 private:
  struct PedalDef {
    const char* name;
    float clipT;      // per-pedal hard-clip ceiling (lower = harder drive)
    float preGain;    // input gain (bring the signal to working level)
    float driveMax;   // max driveGain at drive=1 (the overdrive push)
    float softK;      // per-pedal soft-clip saturation (0=clean, high=squashed fuzz)
    float toneHiHz;   // tone LP cutoff at tone=0 (bright)
    float toneLoHz;   // tone LP cutoff at tone=1 (dark)
    float toneQ;      // tone resonance (>1 = the resonant BAT)
    bool  resonant;   // BAT: resonant biquad tone (the resonator)
    bool  threeBand;  // M-Dist: 3-band (a low-scoop HP + the LP)
    bool  fuzz;       // F/M-Fuzz: a soft-clip fuzz transfer
    float bias1;      // subtracted after the drive push
    float bias2;      // subtracted after the post tone
    float outGain;    // normalization after the tone stage
    float postToneHz; // light per-pedal post LP cutoff
    float postG;      // the delta-IIR post smoother G (0.9999)
    float boostGain;  // T-Boost fixed gain (>0 = a boost pedal, no drive/tone)
  };

  static const PedalDef& pedal(int mode);

  // Per-channel state (sized in prepare).
  std::vector<float> toneLp_;    // 1-pole tone LP state (1 per ch)
  std::vector<float> toneBiq_;   // resonant biquad tone state (4 per ch)
  std::vector<float> hp_;        // 3-band low-scoop HP state (1 per ch)
  std::vector<float> postLp_;    // post tone LP state (1 per ch)
  std::vector<float> postDelta_; // delta-IIR previous-input (1 per ch)

  double sampleRate_ = 0.0;
  Params params_;
  const PedalDef* def_ = nullptr;
  // Computed in setParams (the knob -> coefficient chain):
  float inputTrimGain_ = 1.0f; // the fixed +12 dBu internal feed (dbToGain)
  float driveGain_ = 1.0f;   // the overdrive push (1.0 clean .. driveMax)
  float softClipK_ = 0.0f;   // per-pedal soft-clip saturation K
  float softClipInv_ = 1.0f; // 1/tanh(K) (the soft-clip normalization)
  float levelGain_ = 1.0f;   // the level knob (0..2, default 1.0)
  float toneAlpha_ = 0.0f;   // 1-pole tone LP alpha
  float biqB0_ = 0, biqB1_ = 0, biqB2_ = 0, biqA1_ = 0, biqA2_ = 0;  // BAT tone
  float postAlpha_ = 0.0f;   // post tone LP alpha
  float hpAlpha_ = 0.0f;     // 3-band HP alpha (M-Dist)
};
