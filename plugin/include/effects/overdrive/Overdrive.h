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
 * The 12 modes (the pedal axis, EffectKind::Overdrive `mode`) — each modelled on
 * a well-known pedal (its measured tone-control curve drives the TONE stack; the
 * core drive is a shared per-mode seed):
 *   0  Screamer 808   scream/distortion, mid-heavy
 *   1  Screamer 9     scream/distortion (9-series, brighter)
 *   2  Boss BD-2       clean drive/boost (mild)
 *   3  Boss OD-1       overdrive, no tone control
 *   4  Boss SD-1       overdrive
 *   5  Boss DS-1       steepest drive curve (cubic powers)
 *   6  Rodent       resonant tone (the resonator)
 *   7  MXR Distortion  heaviest drive, no tone control
 *   8  Boss MT-2       3-band (low/mid/high)
 *   9  Fuzz Face       fuzz (soft-clip transfer), no tone control
 *   10 Big Fuzz        fuzz + attenuated tail
 *   11 Treble Boost    a clean high-shelf treble boost (500 Hz up); Drive sets
 *                      the boost amount (0 = flat, 1 = +18 dB), no tone, no clip
 *   12 Nashville Drive ODR-1 "Natural Overdrive" -- a DIFFERENT engine (its own
 *       pipeline, processOdr1): the 4558-opamp atan-soft-clip core drive + a
 *       SPECTRUM treble-boost stack (two peaks fitted to the pedal's measured
 *       tone-map: ~300 Hz low-mid + ~9 kHz treble) + the fixed headroom make-up
 *       chain. It keeps the same +12 dBu internal feed as the other modes.
 *       Drive -> the core-drive feedback coeff, Tone -> the SPECTRUM treble
 *       boost, Level -> output.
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
  static constexpr int kNumModes = 13;
  static constexpr int kOdr1Mode = 12;  // the ODR-1 "Nashville Drive" engine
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
  // The ODR-1 "Nashville Drive" engine (mode 12): its own pipeline, isolated so
  // the 12 shared-pipeline modes stay bit-identical. A DFII biquad (the RBJ
  // shelf / all-pass section of the V-shape spectrum stack).
  struct Biquad { float b0 = 0, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };
  static Biquad odrBiquad(const juce::IIRCoefficients& c);
  // RBJ low/high shelf coefficients (a0-normalised). JUCE's makeLowShelf/
  // makeHighShelf null out the numerator (b0,b1,b2 -> 0) for NEGATIVE gains,
  // so compute the RBJ formula directly (works for any gain sign).
  static Biquad shelfBiquad(bool low, double sr, double freq, double Q, double gainDb);
  void processOdr1(juce::AudioBuffer<float>& buffer);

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
  std::vector<float> toneStackS_; // tone-stack biquad state (12 per ch: 4 x 3 biquads)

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

  // ---- ODR-1 "Nashville Drive" (mode 12) state + computed coefficients ----
  // Core-drive (4558) per-channel state: A (the feedback tap-mix), s2, s3, s4
  // (the 2-pole state-feedback delay line). 4 floats x 2 channels.
  std::vector<float> odrCore_;   // 4 * kMaxChannels
  // V-shape spectrum biquad delay states: 2 (d1,d2) x 4 biquads x 2 channels.
  std::vector<float> odrShelf_;  // 8 * kMaxChannels
  // ODR-1 drive feedback coeff d (stable range [-0.85, -0.3], |d|<1 -> stable).
  float odrd_ = -0.5f;
  float odrDriveGain_ = 1.0f; // pushes level into the fixed atan(2w) clip (1..3)
  float odrU_ = 0.5f;         // voltage divisor u = v/9 (v fixed at 4.5 V)
  float odrK_ = 0.8f;         // voltage soft-clip knee scale (stage 17)
  float odrM_ = 1.0f;         // voltage soft-clip make-up m = 1+6(0.5-u)
  float odrSpecMakeup_ = 1.0f; // SPECTRUM make-up gain (Tone knob)
  float odrNormalize_ = 0.054f;  // fixed normaliser -> working level (calibrated to the
                                  // driven-mode ballpark, ~0.9 peak at drive=0.7/level=0.5)
  Biquad odrLfShelf_, odrHfShelf_, odrAp1_, odrAp2_;  // the V-shape stack

  // Per-mode TONE STACK: a 3-biquad shelf/peak EQ fitted to each pedal's measured
  // tone-control curve (the reference tone map). Scaled by (1-TONE) in setParams
  // so TONE=0 -> bright (full EQ), TONE=1 -> dark (no EQ). Unity for no-tone modes.
  Biquad toneStack_[3];  // [0]=low shelf, [1]=high shelf, [2]=mid peak
  // Treble Boost (mode 11): a clean high-shelf treble boost (500 Hz up). The
  // Drive knob sets the boost amount (0 = flat, 1 = +18 dB). No DC law, no clip.
  Biquad trebleBoost_;
};
