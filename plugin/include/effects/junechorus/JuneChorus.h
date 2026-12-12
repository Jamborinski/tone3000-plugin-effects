#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

#include <array>
#include <vector>

/**
 * JuneChorus: a ChainBlockType::EFFECT block (EffectKind::JuneChorus).
 *
 * A dual-voice studio chorus: two independent chorus voices, each a
 * circular delay line
 * (7 ms base) read at a triangle-LFO-swept position with linear
 * interpolation + integrated DC block, then a 1-pole low-pass (cutoff^4
 * rolloff). The engine runs the voice pair per channel side: voice 1 at
 * 0.5 Hz (L phase +1.0 / R phase -1.0) and voice 2 at 0.83 Hz (L phase -1.0 /
 * R phase +1.0), each gated by its own enable + DC block, summed into the
 * wet at the 1.4 wet gain.
 *
 * Like the other model-less effects, process() replaces the buffer with the
 * WET chorus sum (no dry+wet internal mix): the
 * block's surrounding input-gain / Mix / Out-gain machinery blends wet
 * against the dry copy it already made. Power/bypass is the block's enabled
 * flag + wet fade, not a param.
 *
 * Lane law (mirrors TapeEcho): a 2-channel buffer is the mono-chain mode —
 * the input is NEVER routed or split: the engine feeds the channels'
 * AVERAGE to BOTH side voice pairs (each already carries its own LFO phase
 * law), then combines the two WET outputs with the house M/S law BbdChorus
 * owns (M = (w0+w1)/2, S = (w0-w1)/2, out = M +- g*S with g = 2*width:
 * 0 = mono, 0.5 = stock/unity, 1 = extended). The Width knob therefore
 * decorrelates the two anti-phase chorus voices on the WET of an averaged
 * input; the dry path is untouched. A 1-channel buffer is a stereo-chain
 * lane: setLane(lane) picks the L/R voice pair (side 0 / side 1), so the
 * two lanes of a stereo chain get the opposite LFO phases — that phase
 * offset is the stereo width there; the Width knob is never read on a
 * 1-channel buffer.
 *
 * Threading, like TapeEcho/BbdDelay: prepare() from prepareToPlay sizes the
 * delay lines; setParams() on the message thread under chainMutex
 * precomputes the LFO step sizes + enable flags; process() on the audio
 * thread with zero allocation.
 *
 * All Params are stored normalised 0..1; the LFO rates are a straight Hz
 * face (the stored value IS the Hz, floored at 0.05) so the defaults
 * 0.5 / 0.83 sit exactly on the 0.5 / 0.83 Hz voices.
 */
class JuneChorus {
 public:
  struct Params {
    double chorus1Enable = 1.0;  // 0/1: voice 1 on/off
    double chorus2Enable = 0.0;  // 0/1: voice 2 on/off (off by default)
    double chorus1Rate = 0.5;    // 0..1 -> LFO Hz (straight Hz face; 0.5 = 0.5 Hz)
    double chorus2Rate = 0.83;   // 0..1 -> LFO Hz (straight Hz face; 0.83 = 0.83 Hz)
    double depth = 0.5;     // 0..1 modulation depth; 0.5 reproduces the original 0.3 LFO amount
    double c1Time = 0.35;   // 0..1 M1 base delay; 0.35 gives 7.0 ms (the original)
    double c2Time = 0.35;   // 0..1 M2 base delay; 0.35 gives 7.0 ms (the original)
    double c1Tone = 0.87;   // 0..1 M1 low-pass cutoff; 0.87 gives 0.95 (the original)
    double c2Tone = 0.87;   // 0..1 M2 low-pass cutoff; 0.87 gives 0.95 (the original)
    double feedback = 0.0;  // 0..1; 0 = off (the original)
    double width = 0.5;     // 0..1; house M/S side gain on the 2ch WET
                            // (g = 2*width: 0 = mono, 0.5 = stock/unity,
                            // 1 = extended) — decorrelates the two
                            // anti-phase voices on the averaged input.
                            // Never read on a 1ch lane (its width is the
                            // two lanes' LFO phase offset).
    double c1Level = 0.5;   // 0..1; 0.5 = 0 dB, 0 = mute, 1 = +6 dB (gain = 2*level)
    double c2Level = 0.5;   // 0..1; 0.5 = 0 dB, 0 = mute, 1 = +6 dB (gain = 2*level)
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  /** Lane hint (0 = left, 1 = right). In stereo-chain mode each lane is mono
      and this picks the L/R voice pair (the opposite LFO phases); in
      mono-chain mode the buffer carries both channels and it is inert. */
  void setLane(int lane);
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const { return 0; }

  const Params& params() const { return params_; }

 private:
  // One chorus voice. The delay line is a
  // preallocated circular buffer (allocated in prepare); the triangle LFO
  // walks +-1 at 4*rate steps per second; the read is linearly interpolated
  // between the two integer positions around (nextLFO()*0.3+0.4)*delayMs with
  // the integrated DC term, then the 1-pole LP (cutoff^4 rolloff) on
  // preallocated memory.
  struct Voice {
    std::vector<float> line;  // the circular delay line (zeroed in prepare)
    int length = 0;           // samples (delayMs * sr * 0.001 * 2)
    int writePos = 0;         // next write slot (starts at length-1)
    float delaySamples = 0.0f;  // timeMs * sr * 0.001 (7 ms at the default), smoothed
                                // per sample toward delayTarget (tau = 5 ms)
    float delayTarget = 0.0f;   // per-voice base delay in samples (set in setParams)
    float lastOut = 0.0f;     // the last raw line read (the feedback loop tap)
    float lfoPhase = 0.0f;
    float lfoStep = 0.0f;     // 4 * rateHz / sampleRate
    float lfoSign = 1.0f;
    float z1 = 0.0f;          // the interpolation DC-block memory
    float lpOut = 0.0f;       // the 1-pole LP memory
    float smoothCutoff = 0.95f;  // smoothed LP cutoff (per-voice first-order lag)
    float cutoffTarget = 0.95f;  // per-voice LP cutoff target (set in setParams)
  };

  // One DC blocker on a voice-side's wet sum: the 0.01 cutoff is applied per
  // enabled voice, sequentially on the running sum.
  struct DCBlock {
    float inputs = 0.0f;
    float outputs = 0.0f;
  };

  // The base delay law: timeMs = 1.0 + time*(120/7) -> 7.0 ms at the 0.35
  // default; the delay lines are allocated for kMaxDelayMs (20 ms) in
  // prepare() so the Time knob never reallocates.
  static constexpr double kMaxDelayMs = 20.0;
  static constexpr float kWetGain = 1.4f;  // the fixed wet gain
  static constexpr float kDcCutoff = 0.01f;  // the wet-sum DC-block cutoff

  // voices_[side][voice]: side 0 = the L phases (c1 +1.0 / c2 -1.0), side 1 =
  // the R phases (c1 -1.0 / c2 +1.0); voice 0/1 = chorus 1 / 2.
  std::array<std::array<Voice, 2>, 2> voices_{};
  // dcBlocks_[side][voice]: one per enabled voice, applied to the side sum.
  std::array<std::array<DCBlock, 2>, 2> dcBlocks_{};

  // --- Control values (mapped from Params in setParams()) ---
  int lane_ = 0;
  int enable_[2] = {1, 0};  // voice 1 / 2 on/off
  float modAmt_ = 0.30f;    // depth*0.6 (0.30 at the 0.5 default = the original)
  float pairCoef_ = 0.40f;  // 1.0 - 2.0*modAmt_ (0.40 at the default = the original)
  float fb_ = 0.0f;         // feedback*0.6 (0 at the default = the original)

  // Sample-accurate first-order smoothing: the per-sample lerp rate and the
  // smoothed control values that converge to their setParams() targets.
  // At steady state (no param change) the smoothed values == the targets,
  // so the tonal character is bit-identical to the unsmoothed path.
  float smoothRate_ = 0.005f;          // 1 - exp(-1/(tau*sr)), tau = 5 ms
  float smoothModAmt_ = 0.30f;         // smoothed depth modulation amount
  float smoothFb_ = 0.0f;              // smoothed feedback gain
  float widthTarget_ = 0.5f;           // target width (set in setParams)
  float smoothWidth_ = 0.5f;           // smoothed width for the M/S stage
  float gain1_ = 1.0f, gain2_ = 1.0f;       // smoothed per-voice gains
  float gain1Target_ = 1.0f, gain2Target_ = 1.0f;  // target per-voice gains (set in setParams)

  Params params_;
  double sampleRate_ = 48000.0;
  bool prepared_ = false;

  // Triangle LFO: +-1, 4*rate steps per second.
  static float nextLfo(Voice& v);
  // Voice read: interp + DC + LP, then write. Non-static: it uses the
  // setParams()-mapped modAmt_/pairCoef_/fb_ control values + the voice's
  // own delaySamples (smoothed toward its per-voice delayTarget) and
  // smoothCutoff (smoothed toward its per-voice cutoffTarget).
  float processVoice(Voice& v, float in);
  static void dcTick(DCBlock& b, float* sample);
};
