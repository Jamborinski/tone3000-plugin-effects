#include "JuneChorus.h"

#include <cmath>

//==============================================================================
// JuneChorus — the dual-voice studio chorus
//==============================================================================

float JuneChorus::nextLfo(Voice& v) {
  // Triangle LFO: phase walks +-1, 4*rate per second.
  if (v.lfoPhase >= 1.0f) {
    v.lfoSign = -1.0f;
  } else if (v.lfoPhase <= -1.0f) {
    v.lfoSign = 1.0f;
  }
  v.lfoPhase += v.lfoStep * v.lfoSign;
  return v.lfoPhase;
}

float JuneChorus::processVoice(Voice& v, float in) {
  if (v.length <= 0)
    return 0.0f;

  // Smooth the per-voice LP cutoff (first-order lag toward the per-voice
  // target set in setParams).
  v.smoothCutoff += (v.cutoffTarget - v.smoothCutoff) * smoothRate_;

  // Get delay time: the LFO sweeps +-smoothModAmt_ around the derived pair
  // coefficient of the voice's own smoothed base delay (v.delaySamples,
  // converged toward the per-voice delayTarget in process()). At high depth
  // (> ~0.556) the LFO can drive the offset NEGATIVE (lfo * modAmt + pairCoef
  // < 0), so the read index is modular-wrapped to [0, length-1] to handle
  // both the negative and the positive-overflow cases.
  const float pairCoef = 1.0f - 2.0f * smoothModAmt_;
  const float offset =
      (nextLfo(v) * smoothModAmt_ + pairCoef) * v.delaySamples;

  // Compute the read pointer based on the offset. The modular wrap bounds
  // readPos to [0, length-1] regardless of the sign or magnitude of offset.
  int readPos = v.writePos - static_cast<int>(std::floor(offset));
  readPos %= v.length;
  if (readPos < 0)
    readPos += v.length;
  int prevPos = readPos - 1;
  if (prevPos < 0)
    prevPos += v.length;

  const float frac = offset - std::floor(offset);
  const float raw = v.line[static_cast<size_t>(prevPos)] +
                    v.line[static_cast<size_t>(readPos)] * (1.0f - frac);
  float out = raw - (1.0f - frac) * v.z1;
  v.z1 = out;

  // Low pass (the 1-pole with the smoothed cutoff^4 rolloff; 0.95 at the
  // default). At steady state smoothCutoff == cutoffTarget so the tonal
  // character is bit-identical to the unsmoothed path.
  const float c = v.smoothCutoff * 0.98f;
  const float p = c * c * c * c;
  v.lpOut = (1.0f - p) * out + p * v.lpOut;
  out = v.lpOut;

  // Write the input + the feedback loop into the delay line and advance the
  // write pointer. smoothFb_ 0 (the default) is a no-op: lineInput == in.
  const float lineInput = in + smoothFb_ * v.lastOut;
  v.line[static_cast<size_t>(v.writePos)] = lineInput;
  v.writePos = (v.writePos + 1 >= v.length) ? 0 : v.writePos + 1;
  v.lastOut = raw;  // the feedback tap: the line read this sample
  return out;
}

void JuneChorus::dcTick(DCBlock& b, float* sample) {
  // DCBlock (cutoff 0.01 on the wet sum).
  b.outputs = *sample - b.inputs + (0.999f - kDcCutoff * 0.4f) * b.outputs;
  b.inputs = *sample;
  *sample = b.outputs;
}

void JuneChorus::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;

  // Line length: floor(kMaxDelayMs * sr * 0.001) * 2, allocated for the MAX
  // Time (20 ms) so the Time knob never reallocates; setParams() sets each
  // voice's current delaySamples. The extra x2 headroom aids the
  // interpolation.
  const int length =
      static_cast<int>(std::floor(kMaxDelayMs * sampleRate_ / 1000.0)) * 2;
  if (length > 0) {
    for (auto& side : voices_)
      for (auto& v : side) {
        v.line.assign(static_cast<size_t>(length), 0.0f);
        v.length = length;
        // Set the write pointer to the end of the line: it ensures the
        // interpolation works correctly to produce the first non-zero sample.
        v.writePos = length - 1;
      }
  }

  // Sample-rate-independent smoothing rate: tau = 5 ms.
  smoothRate_ = 1.0f - std::exp(-1.0f / (0.005f * static_cast<float>(sampleRate_)));

  setParams(params_);
  reset();
  prepared_ = true;
}

void JuneChorus::reset() {
  // Seed the block-level smoothed values to their current targets so there
  // is no click on reset/prepare.
  smoothModAmt_ = modAmt_;
  smoothFb_ = fb_;
  smoothWidth_ = widthTarget_;
  gain1_ = gain1Target_;
  gain2_ = gain2Target_;

  for (int side = 0; side < 2; ++side)
    for (int k = 0; k < 2; ++k) {
      Voice& v = voices_[static_cast<size_t>(side)][static_cast<size_t>(k)];
      std::fill(v.line.begin(), v.line.end(), 0.0f);
      v.writePos = v.length > 0 ? v.length - 1 : 0;
      v.lfoPhase = 0.0f;  // re-seeded to the side phases in setParams
      v.lfoSign = 1.0f;
      v.z1 = 0.0f;
      v.lpOut = 0.0f;
      v.lastOut = 0.0f;  // the feedback loop state
      v.delaySamples = v.delayTarget;  // seed to the per-voice target
      v.smoothCutoff = v.cutoffTarget;  // seed to the per-voice target
      DCBlock& b = dcBlocks_[static_cast<size_t>(side)][static_cast<size_t>(k)];
      b.inputs = b.outputs = 0.0f;
    }
}

void JuneChorus::setLane(int lane) { lane_ = (lane > 0) ? 1 : 0; }

void JuneChorus::setParams(const Params& in) {
  Params p = in;
  p.chorus1Enable = p.chorus1Enable >= 0.5 ? 1.0 : 0.0;
  p.chorus2Enable = p.chorus2Enable >= 0.5 ? 1.0 : 0.0;
  p.chorus1Rate = juce::jlimit(0.0, 1.0, p.chorus1Rate);
  p.chorus2Rate = juce::jlimit(0.0, 1.0, p.chorus2Rate);
  p.depth = juce::jlimit(0.0, 1.0, p.depth);
  p.c1Time = juce::jlimit(0.0, 1.0, p.c1Time);
  p.c2Time = juce::jlimit(0.0, 1.0, p.c2Time);
  p.c1Tone = juce::jlimit(0.0, 1.0, p.c1Tone);
  p.c2Tone = juce::jlimit(0.0, 1.0, p.c2Tone);
  p.feedback = juce::jlimit(0.0, 1.0, p.feedback);
  p.width = juce::jlimit(0.0, 1.0, p.width);
  p.c1Level = juce::jlimit(0.0, 1.0, p.c1Level);
  p.c2Level = juce::jlimit(0.0, 1.0, p.c2Level);
  params_ = p;

  const double sr = sampleRate_ > 0.0 ? sampleRate_ : 48000.0;

  // The stored rate IS the LFO Hz (the straight-Hz face): the defaults
  // 0.5 / 0.83 sit exactly on the 0.5 / 0.83 Hz voices. Floored
  // at 0.05 Hz so a 0 detent still wobbles (a 0 Hz LFO would freeze the
  // read position mid-line).
  const double hz1 = std::max(0.05, p.chorus1Rate);
  const double hz2 = std::max(0.05, p.chorus2Rate);

  enable_[0] = (p.chorus1Enable >= 0.5) ? 1 : 0;
  enable_[1] = (p.chorus2Enable >= 0.5) ? 1 : 0;

  // Depth: the LFO amount 0.3 at the 0.5 default (modAmount = depth*0.6)
  // and the read-position pair coefficient 0.4 (1.0 - 2.0*modAmount) --
  // together they reproduce the original (lfo*0.3 + 0.4) law bit-for-bit at
  // the defaults. modAmount 0 = a static read at the full base delay.
  modAmt_ = static_cast<float>(p.depth * 0.6);
  pairCoef_ = 1.0f - 2.0f * modAmt_;

  // Per-voice time: 0..1 -> 1..18.14 ms (1.0 + time*120/7 = 7.0 ms at the
  // 0.35 default); the lines are sized for the 20 ms max in prepare().
  const float delay1 =
      static_cast<float>((1.0 + p.c1Time * (120.0 / 7.0)) * sr / 1000.0);
  const float delay2 =
      static_cast<float>((1.0 + p.c2Time * (120.0 / 7.0)) * sr / 1000.0);

  // Per-voice tone: 0..1 -> 0.682..0.99 LP cutoff (0.95 at the 0.87 default).
  const float cut1 = 0.682f + 0.308f * static_cast<float>(p.c1Tone);
  const float cut2 = 0.682f + 0.308f * static_cast<float>(p.c2Tone);

  // Feedback: 0..1 -> loop gain 0..0.6 (0 at the default = off).
  fb_ = static_cast<float>(p.feedback * 0.6);

  // Phase law: voice 1 = L 1.0 / R -1.0, voice 2 = L -1.0 /
  // R 1.0 (the stock opposite-phase stereo). The two side pairs are the
  // anti-phase voice pair the 2ch wet widener drives; on the 1ch stereo-chain
  // lanes the same pair IS the width (the lanes' LFO phase offset). The
  // Width knob does not modulate the phases -- it scales the M/S side of the
  // 2ch wet combine (see process()).
  voices_[0][0].lfoPhase = 1.0f;
  voices_[1][0].lfoPhase = -1.0f;   // stock: opposite phase
  voices_[0][1].lfoPhase = -1.0f;
  voices_[1][1].lfoPhase = 1.0f;    // stock: opposite phase
  voices_[0][0].lfoStep = static_cast<float>(4.0 * hz1 / sr);
  voices_[1][0].lfoStep = static_cast<float>(4.0 * hz1 / sr);
  voices_[0][1].lfoStep = static_cast<float>(4.0 * hz2 / sr);
  voices_[1][1].lfoStep = static_cast<float>(4.0 * hz2 / sr);

  // Width: the M/S side-gain target (smoothed in process toward this).
  // Clamped exactly like BbdChorus's width stage.
  widthTarget_ = juce::jlimit(0.0f, 1.0f, static_cast<float>(p.width));

  // Per-voice level: 0..1 -> gain 0..2 (0.5 = 1.0 = 0 dB, 0 = mute, 1 = +6 dB).
  gain1Target_ = 2.0f * static_cast<float>(p.c1Level);
  gain2Target_ = 2.0f * static_cast<float>(p.c2Level);

  // The per-voice base delay + cutoff targets (7 ms / 0.95 at the defaults);
  // process() smooths each voice's delaySamples/smoothCutoff toward them.
  for (auto& side : voices_) {
    side[0].delayTarget = delay1;
    side[1].delayTarget = delay2;
    side[0].cutoffTarget = cut1;
    side[1].cutoffTarget = cut2;
  }
}

void JuneChorus::process(juce::AudioBuffer<float>& buffer) {
  if (!prepared_ || sampleRate_ <= 0.0)
    return;

  const int numChannels = buffer.getNumChannels();
  const int numSamples = buffer.getNumSamples();
  const bool isStereo = numChannels > 1;

  const float* inL = buffer.getReadPointer(0);
  const float* inR = isStereo ? buffer.getReadPointer(1) : inL;
  float* outL = buffer.getWritePointer(0);
  float* outR = isStereo ? buffer.getWritePointer(1) : outL;

  // One voice pair per sample side: the side sum is voice 1 + voice 2
  // (each gated + DC-blocked on the running sum) at the 1.4 wet gain. The DRY is NOT added — the block's
  // surrounding Mix blends this wet against the dry copy (the house law).
  auto sideProc = [this](int side, float in, float& wet) {
    float result = 0.0f;
    if (enable_[0] != 0) {
      result += processVoice(voices_[static_cast<size_t>(side)][0], in) * gain1_;
      dcTick(dcBlocks_[static_cast<size_t>(side)][0], &result);
    }
    if (enable_[1] != 0) {
      result += processVoice(voices_[static_cast<size_t>(side)][1], in) * gain2_;
      dcTick(dcBlocks_[static_cast<size_t>(side)][1], &result);
    }
    wet = result * kWetGain;
  };

  for (int i = 0; i < numSamples; ++i) {
    // Smooth block-level params (first-order lag toward setParams targets).
    // At steady state the smoothed values == the targets (bit-identical).
    smoothModAmt_ += (modAmt_ - smoothModAmt_) * smoothRate_;
    smoothFb_ += (fb_ - smoothFb_) * smoothRate_;
    smoothWidth_ += (widthTarget_ - smoothWidth_) * smoothRate_;
    gain1_ += (gain1Target_ - gain1_) * smoothRate_;
    gain2_ += (gain2Target_ - gain2_) * smoothRate_;
    // Per-voice base delay smoothing (the same 5 ms tau as the block level).
    for (auto& side : voices_)
      for (auto& v : side)
        v.delaySamples += (v.delayTarget - v.delaySamples) * smoothRate_;

    if (isStereo) {
      // Mono-chain input law (the lane law, mirrors TapeEcho): the input is
      // never routed or split -- the channels' AVERAGE drives BOTH side voice
      // pairs (each already carries its own LFO phase law), and the two WET
      // outputs are combined with the house M/S law BbdChorus owns:
      // M = (w0+w1)/2, S = (w0-w1)/2, out = M +- g*S with g = 2*width
      // (0 = mono collapse, 0.5 = stock/unity, 1 = extended). Width therefore
      // decorrelates the two anti-phase chorus voices on the WET of an
      // averaged input; the dry path is untouched (the block Mix blends).
      // On the 1ch lanes below, width is never read -- there the stereo width
      // is the two lanes' LFO phase offset.
      const float avg = 0.5f * (inL[i] + inR[i]);
      float wet0 = 0.0f;
      float wet1 = 0.0f;
      sideProc(0, avg, wet0);
      sideProc(1, avg, wet1);
      wet0 = std::isfinite(wet0) ? juce::jlimit(-10.0f, 10.0f, wet0) : 0.0f;
      wet1 = std::isfinite(wet1) ? juce::jlimit(-10.0f, 10.0f, wet1) : 0.0f;
      const float g = 2.0f * smoothWidth_;
      const float m = 0.5f * (wet0 + wet1);
      const float s = 0.5f * (wet0 - wet1);
      outL[i] = m + g * s;
      outR[i] = m - g * s;
    } else {
      // Mono-chain lane: this lane is mono; the lane hint picks the L/R
      // voice pair.
      float wet = 0.0f;
      sideProc(lane_, inL[i], wet);
      wet = std::isfinite(wet) ? juce::jlimit(-10.0f, 10.0f, wet) : 0.0f;
      outL[i] = wet;
    }
  }
}
