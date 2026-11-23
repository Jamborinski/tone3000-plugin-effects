#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

#include <cstdint>
#include <vector>

/**
 * RetroReverb: a ChainBlockType::EFFECT block (EffectKind::RetroReverb).
 *
 * A 22-mode "vintage verb" reverb: a 21-comb bank + allpass diffusion +
 * 64-sample ping-pong ring + 15-bit LCG comb-delay modulation + a cosine LFO,
 * with per-mode comb-length tables and a one-pole damping chain. It is
 * model-less like the other effect blocks: process() replaces the dry in the
 * buffer with the reverb tail; the block's Mix blends it against the dry copy.
 *
 * Engine architecture (a faithful port of the measured "VintageVerb" lattice —
 * same architecture class, NOT a Dattorro plate):
 *
 *   in -> preDelay -> input LP (damping) -> 21-comb bank (LCG-modulated)
 *        -> allpass pairs (diffusion) -> 64-sample ping-pong ring (16-slot
 *        allpass net on wrap) -> output EQ (HighCut/LowCut) -> output LP
 *        -> wet (the block's Mix blends it against the dry)
 *
 * The 21 combs (the core): each is a modulated comb filter. The per-comb delay
 * is set by the measured comb-delay law
 *
 *     combDelay[i] = ((modState*255 + 28) * c[i]) / 283 * sr/48000 + preDelay
 *
 * where `c[i]` is the mode's comb constant (from the .rdata tables) and
 * `modState` is a 0..1 LCG draw (the "noisier modulation" of the vintage
 * modes). The comb filter is the measured modulated-comb primitive:
 *
 *     f  = (x + buf[-1]) - last*c1;   buf[-1] = f*c1 + last;
 *     last = f;                        (the per-comb feedback state)
 *
 * The 15-bit LCG (the source function) is the same as every reference binary:
 *
 *     s = s * 0x343fd + 0x269ec3;   out = (s >> 16) & 0x7fff   (0..32767)
 *
 * The damping is a 1-pole LP with the measured coefficient
 *     c = (1 - x)/(1 + x),   x = 2*sr*f/ sr   (f from the HighFreq knob)
 * and the allpass diffusion is the JF-style 2-tap cross:
 *     out = x*g1 + st;   st = x*g2 - out*g1.
 *
 * The 22 modes (the mode axis, `mode`) — each is the measured mode's character
 * (comb table + modulation density + damping + early-reflection density):
 *   0  eighties       full-bandwidth, dark, noisier modulation
 *   1  seventies      downsampled (10 kHz), dark, noisier modulation
 *   2  Hall1984       slow attack, lush random modulation, bright initial tone
 *   3  Chamber1979    late-70s chamber, lush balanced modulation
 *   4  Cathedral      medium attack, clean neutral, ensemble modulation
 *   5  ChaoticNeutral medium attack, balanced chaotic, clean neutral
 *   6  ChaoticHall    slow attack, dark dirty, chaotic modulation
 *   7  ChaoticChamber fast attack, exponential decay, chaotic modulation
 *   8  SmoothRandom   diffuse, static-random modulation (no LCG draws)
 *   9  SmoothRoom     fast diffuse attack, exponential decay, chorus mod
 *   10 SmoothPlate    fast diffuse attack, dense ER, exponential decay
 *   11 DirtyPlate     fast diffuse, high ER density, bright, chorus mod
 *   12 DirtyHall      slow attack, dark dirty, chorus+chaotic mod
 *   13 Sanctuary      fast attack, discrete ERs, detuned modulation
 *   14 BrightHall     slow attack, lush chorus, bright tone
 *   15 Ambience       dense randomized ERs, random+chorus mod
 *   16 ChorusSpace    slow diffuse, spacious, chorus modulation
 *   17 RandomSpace    slow diffuse, spacious, random delay modulation
 *   18 Chamber        fast diffuse, high density, low coloration, no LCG
 *   19 ConcertHall    slow attack, chorused mod, dark tone
 *   20 Palace         room/large spaces, sparse-dense, lush balanced
 *   21 NOW            full-bandwidth, bright, clean modulation
 *
 * All primitives are causal (combs, allpass, 1-pole LP, biquad, delay line)
 * -> ZERO added internal latency (the zero-latency law). The pre-delay is a
 * user-controlled, audible delay (like the Delay block's Time).
 *
 * Threading, like Delay/StudioDelay/Overdrive: prepare() from prepareToPlay
 * sizes the per-channel state; setParams() on the message thread under
 * chainMutex; process() on the audio thread with zero allocation.
 */
class RetroReverb {
 public:
  static constexpr int kMaxChannels = 2;
  static constexpr int kNumModes = 19;  // spatial modes (Eighties/Seventies/NOW moved to color)
  static constexpr int kNumColors = 3;  // Eighties / Seventies / NOW tonal presets
  static constexpr int kNumCombs = 21;
  static constexpr int kRingSize = 64;
  // Output makeup gain: the 21-comb bank's natural gain is ~0.48 for decay=0.5
  // (the combs divide by kNumCombs and the ring blend halves the tail). For a
  // CONTINUOUS input (e.g. the wave generator's sine), the feedback loop
  // accumulates energy until it reaches a stable level = input / (1 - totalGain).
  // A makeup gain of 320 made totalGain = 153.6 (UNSTABLE: 44x clipping for a
  // 0.5-amp sine). A makeup gain of 1.0 gives totalGain = 0.48 (STABLE: stable
  // level = 0.5 / 0.52 = 0.96, full-scale and audible). Tuned so a 0.5-amp
  // continuous input produces ~0.5-0.9 peak (audible, not clipping).
  static constexpr float kMakeupGain = 50.0f;
  static const char* modeName(int index);
  static const char* colorName(int index);

  // The per-color coloration frequency (Hz) — the measured 0x43c constant from
  // each color's recalc fn. Higher = brighter, lower = darker. c19 (Palace)
  // has 61449 Hz (near-transparent); c11/c15 (Smooth/Chaotic Plate) are
  // darkest at 4250 Hz.
  static float colorFreqHz(int color);
  // The per-color coloration stage count (the measured 0x1f34): 0 = none (Palace),
  // up to 6 (the steepest rolloff). Cascaded 1-pole LPs at colorFreqHz.
  static int colorStages(int color);

  struct Params {
    int mode = 0;          // 0..18 (kNumModes)
    int color = 0;         // 0..2 (kNumColors) — Eighties/Seventies/NOW tonal preset
    double decay = 0.5;    // 0..1 -> comb feedback (the tail length)
    double preDelay = 0.2; // 0..1 -> 0..80 ms
    double size = 0.5;     // 0..1 -> comb-delay scale (room size)
    double attack = 0.5;   // 0..1 -> early-reflection density
    double modRate = 0.25; // 0..1 -> 0.05..8 Hz (the LFO rate)
    double modDepth = 0.4; // 0..1 -> LFO depth
    double highFreq = 0.5; // 0..1 -> 400..12000 Hz (the damping LP)
    double highCut = 0.7;  // 0..1 -> 1000..20000 Hz (output EQ high-cut)
    double lowCut = 0.05;  // 0..1 -> 10..400 Hz (output EQ low-cut)
    double earlyDiff = 1.0;// 0..1 -> early diffusion amount
    double lateDiff = 1.0; // 0..1 -> late diffusion amount
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const;
  const Params& params() const { return params_; }

  // The measured comb-delay law: combDelay = ((modState*255+28) * c) / 283 *
  // sr/48000 + preDelay. modState in [0,1], c the mode's comb constant.
  static float combDelayLaw(float modState, float c, float sr, float preDelay);

 private:
  // 15-bit LCG (the source function): s = s*0x343fd + 0x269ec3; out = (s>>16)&0x7fff.
  uint32_t lcg_ = 0x3f21758e;
  float lcgDraw();  // a fresh 0..1 draw

  // The mode's 21 comb constants c[i] (from the .rdata 8-float base sets,
  // expanded to 21 combs). Returns c[i] for the current mode.
  static float combConstant(int mode, int i);
  // The mode's character knobs (feedback scale, modulation density, damping
  // tilt, ER density) — the per-mode seeds that make the 22 modes distinct.
  struct ModeChar {
    float fbkScale;   // scales the decay->feedback mapping
    float modDensity; // LCG draw frequency (0 = no LCG: Chamber/SmoothRandom)
    float dampTilt;   // extra damping (the vintage darkening)
    float erDensity;  // early-reflection density (the attack character)
    float bright;     // 0 = dark, 1 = bright (the high-shelf mix)
  };
  static ModeChar modeChar(int mode);

  // A JF-style 2-tap allpass: out = x*g1 + st; st = x*g2 - out*g1.
  struct Allpass {
    float g1 = 0.5f, g2 = 0.5f, st = 0.0f;
    float proc(float x) {
      const float out = x * g1 + st;
      st = x * g2 - out * g1;
      return out;
    }
    void clear() { st = 0.0f; }
  };

  // A 2nd-order biquad (DFII transposed) for the output EQ.
  struct Biquad {
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
  };

  // Per-channel state (sized in prepare).
  std::vector<float> preL_, preR_;   // pre-delay lines (kMaxPreDelay)
  std::vector<float> combL_, combR_; // 21 comb delay lines (kMaxCombDelay each)
  std::vector<float> combLast_;      // per-comb feedback state (kNumCombs)
  std::vector<int> combIdx_;        // per-comb write index (kNumCombs)

  float ringL_[kRingSize] = {0};
  float ringR_[kRingSize] = {0};
  int ringIdx_ = 0;
  // The 16-slot allpass diffusion net (g1/g2 pairs + carries) — applied on
  // the 64-ring wrap (the measured §5 stages 3-4).
  float diffG1_[16] = {0}, diffG2_[16] = {0}, diffCarry_[2] = {0};

  Allpass ap1L_, ap1R_, ap2L_, ap2R_;  // the diffusion allpass pairs

  float inLpL_ = 0, inLpR_ = 0;   // input damping LP state
  float outLpL_ = 0, outLpR_ = 0; // output damping LP state

  // COLOR coloration: cascaded 1-pole LPs at colorFreqHz (the measured 0x43c
  // per-color constant). colorStages_ cascades (0..6). State per channel.
  float colorLpL_[6] = {0}, colorLpR_[6] = {0};

  Biquad eqHp_, eqLp_;            // output EQ (HighCut / LowCut)
  float eqHpL_[4] = {0}, eqHpR_[4] = {0};
  float eqLpL_[4] = {0}, eqLpR_[4] = {0};

  // LFO (cosine): step = 1 - cos(2*PI / sizeBase) — the chorus modulation.
  float lfoPhase_ = 0.0f;
  float lfoStep_ = 0.0f;

  // Computed in setParams (the knob -> coefficient chain):
  float inLpAlpha_ = 0.0f;   // input damping LP alpha
  float outLpAlpha_ = 0.0f;  // output damping LP alpha
  float colorLpAlpha_ = 1.0f; // COLOR 1-pole LP alpha (1.0 = bypass)
  int colorStages_ = 0;      // COLOR cascade count (0..6)
  float combFbk_ = 0.5f;     // the base comb feedback (from decay)
  int preDelaySamples_ = 0;  // the pre-delay in samples
  float modScale_ = 1.0f;    // the LFO depth -> comb-delay modulation scale

  double sampleRate_ = 0.0;
  Params params_;
};
