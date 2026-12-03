#include "TLChorus.h"

#include <cmath>

//==============================================================================
// TLChorus — the dual-voice studio chorus
//==============================================================================

float TLChorus::nextLfo(Voice& v) {
  // Triangle LFO: phase walks +-1, 4*rate per second.
  if (v.lfoPhase >= 1.0f) {
    v.lfoSign = -1.0f;
  } else if (v.lfoPhase <= -1.0f) {
    v.lfoSign = 1.0f;
  }
  v.lfoPhase += v.lfoStep * v.lfoSign;
  return v.lfoPhase;
}

float TLChorus::processVoice(Voice& v, float in) {
  if (v.length <= 0)
    return 0.0f;

  // Get delay time (the LFO sweeps +-30 % around +40 % of the base delay).
  const float offset =
      (nextLfo(v) * 0.3f + 0.4f) * v.delaySamples;

  // Compute the largest read pointer based on the offset. If the pointer is
  // before the first delay-line location, wrap around the end point.
  int readPos = v.writePos - static_cast<int>(std::floor(offset));
  while (readPos < 0)
    readPos += v.length;
  int prevPos = readPos - 1;
  if (prevPos < 0)
    prevPos += v.length;

  const float frac = offset - std::floor(offset);
  float out = v.line[static_cast<size_t>(prevPos)] +
              v.line[static_cast<size_t>(readPos)] * (1.0f - frac) -
              (1.0f - frac) * v.z1;
  v.z1 = out;

  // Low pass (the 1-pole with the cutoff^4 rolloff, cutoff 0.95).
  const float p = (kLpCutoff * 0.98f) * (kLpCutoff * 0.98f) *
                  (kLpCutoff * 0.98f) * (kLpCutoff * 0.98f);
  v.lpOut = (1.0f - p) * out + p * v.lpOut;
  out = v.lpOut;

  // Write the input sample to the delay line and advance the write pointer.
  v.line[static_cast<size_t>(v.writePos)] = in;
  v.writePos = (v.writePos + 1 >= v.length) ? 0 : v.writePos + 1;
  return out;
}

void TLChorus::dcTick(DCBlock& b, float* sample) {
  // DCBlock (cutoff 0.01 on the wet sum).
  b.outputs = *sample - b.inputs + (0.999f - kDcCutoff * 0.4f) * b.outputs;
  b.inputs = *sample;
  *sample = b.outputs;
}

void TLChorus::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;

  // Line length: floor(delayMs * sr * 0.001) * 2 (the extra
  // point aids the interpolation).
  const int length =
      static_cast<int>(std::floor(kDelayMs * sampleRate_ / 1000.0)) * 2;
  if (length > 0) {
    for (auto& side : voices_)
      for (auto& v : side) {
        v.line.assign(static_cast<size_t>(length), 0.0f);
        v.length = length;
        // Set the write pointer to the end of the line: it ensures the
        // interpolation works correctly to produce the first non-zero sample.
        v.writePos = length - 1;
        v.delaySamples = static_cast<float>(kDelayMs * sampleRate_ / 1000.0);
      }
  }

  setParams(params_);
  reset();
  prepared_ = true;
}

void TLChorus::reset() {
  for (int side = 0; side < 2; ++side)
    for (int k = 0; k < 2; ++k) {
      Voice& v = voices_[static_cast<size_t>(side)][static_cast<size_t>(k)];
      std::fill(v.line.begin(), v.line.end(), 0.0f);
      v.writePos = v.length > 0 ? v.length - 1 : 0;
      v.lfoPhase = 0.0f;  // re-seeded to the side phases in setParams
      v.lfoSign = 1.0f;
      v.z1 = 0.0f;
      v.lpOut = 0.0f;
      DCBlock& b = dcBlocks_[static_cast<size_t>(side)][static_cast<size_t>(k)];
      b.inputs = b.outputs = 0.0f;
    }
}

void TLChorus::setLane(int lane) { lane_ = (lane > 0) ? 1 : 0; }

void TLChorus::setParams(const Params& in) {
  Params p = in;
  p.chorus1Enable = p.chorus1Enable >= 0.5 ? 1.0 : 0.0;
  p.chorus2Enable = p.chorus2Enable >= 0.5 ? 1.0 : 0.0;
  p.chorus1Rate = juce::jlimit(0.0, 1.0, p.chorus1Rate);
  p.chorus2Rate = juce::jlimit(0.0, 1.0, p.chorus2Rate);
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

  // Phase law: voice 1 = L 1.0 / R 0.0, voice 2 = L 0.0 /
  // R 1.0 (lfoPhase starts at phase*2-1).
  voices_[0][0].lfoPhase = 1.0f;
  voices_[1][0].lfoPhase = -1.0f;
  voices_[0][1].lfoPhase = -1.0f;
  voices_[1][1].lfoPhase = 1.0f;
  voices_[0][0].lfoStep = static_cast<float>(4.0 * hz1 / sr);
  voices_[1][0].lfoStep = static_cast<float>(4.0 * hz1 / sr);
  voices_[0][1].lfoStep = static_cast<float>(4.0 * hz2 / sr);
  voices_[1][1].lfoStep = static_cast<float>(4.0 * hz2 / sr);
}

void TLChorus::process(juce::AudioBuffer<float>& buffer) {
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
      result += processVoice(voices_[static_cast<size_t>(side)][0], in);
      dcTick(dcBlocks_[static_cast<size_t>(side)][0], &result);
    }
    if (enable_[1] != 0) {
      result += processVoice(voices_[static_cast<size_t>(side)][1], in);
      dcTick(dcBlocks_[static_cast<size_t>(side)][1], &result);
    }
    wet = result * kWetGain;
  };

  for (int i = 0; i < numSamples; ++i) {
    if (isStereo) {
      // Mono-chain mode: both channels carry the same signal. Feed the
      // average through the LEFT voice pair and write the result to both
      // channels identically (the mono lane never splits into a stereo
      // image; the 2-ch buffer is ONE lane, not the L/R pair).
      const float x = 0.5f * (inL[i] + inR[i]);
      float wet = 0.0f;
      sideProc(0, x, wet);
      wet = std::isfinite(wet) ? juce::jlimit(-10.0f, 10.0f, wet) : 0.0f;
      outL[i] = wet;
      outR[i] = wet;
    } else {
      // Stereo-chain lane: this lane is mono; the lane hint picks the L/R
      // voice pair (the opposite LFO phases = the stereo width).
      float wet = 0.0f;
      sideProc(lane_, inL[i], wet);
      wet = std::isfinite(wet) ? juce::jlimit(-10.0f, 10.0f, wet) : 0.0f;
      outL[i] = wet;
    }
  }
}
