#include "RetroReverb.h"

#include <algorithm>

namespace {
// The prepared bank is loaded once and shared by every block instance.
// read_bank() validates magic, size, checksum and every per-program table
// before the pointer is handed to the engine.
const retroreverb::ProgramBank* loadSharedBank() {
  static retroreverb::ProgramBank bank{};
  static const bool loaded = retroreverb::read_bank(retroreverb::kBankData,
                                                   retroreverb::kBankSize, bank);
  return loaded ? &bank : nullptr;
}
}  // namespace

const char* RetroReverb::modeName(int index) {
  return retroreverb::program_names[
      std::clamp(index, 0, static_cast<int>(retroreverb::program_count) - 1)];
}

void RetroReverb::prepare(double sampleRate) {
  prepared_ = false;
  // The engine runs at its native 48 kHz (the house 48k chain domain).
  if (std::abs(sampleRate - kSampleRate) > 1.0) return;
  const auto* bank = loadSharedBank();
  if (bank == nullptr) return;
  engine_.prepare(*bank,
                  static_cast<unsigned>(juce::jlimit(0, kNumModes - 1, params_.mode)));
  prepared_ = true;
  setParams(params_);
}

void RetroReverb::reset() {
  if (!prepared_) return;
  const auto* bank = loadSharedBank();
  if (bank == nullptr) return;
  // activate() re-prepares the program network and clears the audio state.
  engine_.activate(*bank,
                   static_cast<unsigned>(juce::jlimit(0, kNumModes - 1, params_.mode)));
}

void RetroReverb::setParams(const Params& next) {
  params_ = next;
  params_.mode = juce::jlimit(0, kNumModes - 1, static_cast<int>(params_.mode));
  params_.decay = juce::jlimit(0.0, 1.0, params_.decay);
  params_.pre = juce::jlimit(0.0, 1.0, params_.pre);
  params_.diffusion = juce::jlimit(0.0, 1.0, params_.diffusion);
  params_.crossover = juce::jlimit(0.0, 1.0, params_.crossover);
  params_.treble = juce::jlimit(0.0, 1.0, params_.treble);
  params_.mid = juce::jlimit(0.0, 1.0, params_.mid);
  params_.bass = juce::jlimit(0.0, 1.0, params_.bass);
  params_.modRate = juce::jlimit(0.0, 1.0, params_.modRate);
  params_.modDepth = juce::jlimit(0.0, 1.0, params_.modDepth);
  params_.damp = juce::jlimit(0.0, 1.0, params_.damp);
  if (!prepared_) return;

  // Map the 0..1 knob values onto the prepared control ranges.
  const unsigned mode = static_cast<unsigned>(params_.mode);
  retroreverb::Controls c;
  c.bass = 1 + static_cast<int>(params_.bass * 30.0);           // 1..31
  c.mid = static_cast<int>(params_.mid * 31.0);                 // 0..31
  c.crossover = static_cast<int>(params_.crossover * 31.0);     // 0..31
  c.treble = static_cast<int>(params_.treble * 31.0);           // 0..31
  c.depth = static_cast<int>(params_.decay * 71.0);             // 0..71
  c.diffusion = 1 + static_cast<int>(params_.diffusion * 63.0); // 1..63
  const int ms = retroreverb::predelay_minima[mode] +
                 static_cast<int>(params_.pre *
                                  (retroreverb::predelay_spans[mode] + 1));
  c.predelay_ms = retroreverb::resolve_predelay(mode, ms);
  c.modulation_period =
      static_cast<uint8_t>(1 + static_cast<int>(params_.modRate * 15.0)); // 1..15
  c.modulation_step =
      static_cast<uint8_t>(1 + static_cast<int>(params_.modDepth * 64.0)); // 1..64
  c.mode_enhancement = true;
  c.decay_optimization = true;
  c.optimization_response = 0;  // the prepared profile default

  retroreverb::Parameters p;
  p.hall = c;
  p.program = static_cast<unsigned>(params_.mode);
  p.input_db = 0.0f;
  p.mix = 1.0f;        // the block's house Mix does the dry/wet blend
  p.analog = true;
  p.output_left = 0;   // front outputs
  p.output_right = 2;
  p.dirt = static_cast<float>(juce::jlimit(0.0, 1.0, params_.damp));
  engine_.set_parameters(p);
}

void RetroReverb::process(juce::AudioBuffer<float>& buffer) {
  const int numChannels = buffer.getNumChannels();
  const int numSamples = buffer.getNumSamples();
  if (!prepared_ || numSamples <= 0) return;
  for (int s = 0; s < numSamples; ++s) {
    const float left = numChannels > 0 ? buffer.getSample(0, s) : 0.0f;
    const float right = numChannels > 1 ? buffer.getSample(1, s) : left;
    float outLeft = 0.0f, outRight = 0.0f;
    // Wet only: the house Mix blends this against the dry copy.
    engine_.process(left, right, outLeft, outRight, true);
    if (numChannels > 0) buffer.setSample(0, s, outLeft);
    if (numChannels > 1) buffer.setSample(1, s, outRight);
  }
}
