#include "RetroReverb.h"

#include <algorithm>
#include <memory>

#include "juce_core/zip/juce_zlib.h"

namespace {
// The prepared bank is loaded once and shared by every block instance.
// Heap-allocated on purpose: the Bank structs carry non-zero default member
// initializers (magic strings, cell defaults), so a function-local static
// would be file-backed into .data (~5.95 MB of >99.99% zero bytes on disk).
// A leaked heap object keeps them out of the image; process-lifetime is the
// intended lifetime (thread-safe static init, C++11+).
// read_bank() validates magic, size, checksum and every per-program table
// before the pointer is handed to the engine.
const retroreverb::ProgramBank* loadSharedBank() {
  static retroreverb::ProgramBank* const bank = new retroreverb::ProgramBank{};
  static const bool loaded = retroreverb::read_bank(retroreverb::kBankData,
                                                   retroreverb::kBankSize, *bank);
  return loaded ? bank : nullptr;
}

const retroreverb::xl::Bank* loadSharedXlBank() {
  static retroreverb::xl::Bank* const bank = new retroreverb::xl::Bank{};
  static const bool loaded = [] {
    // The prepared bank ships zlib-compressed; expand it once into a
    // transient buffer, parse it into the small Bank struct, release it.
    auto buf = std::make_unique<unsigned char[]>(
        retroreverb::xl::kBankDataRawBytes);
    z_stream stream{};
    stream.next_in = const_cast<Bytef*>(retroreverb::xl::kBankDataCompressed);
    stream.avail_in = retroreverb::xl::kBankDataCompressedBytes;
    stream.next_out = buf.get();
    stream.avail_out = retroreverb::xl::kBankDataRawBytes;
    if (inflateInit(&stream) != Z_OK) return false;
    const int rc = inflate(&stream, Z_FINISH);
    const unsigned long produced = stream.total_out;
    inflateEnd(&stream);
    if (rc != Z_STREAM_END || produced != retroreverb::xl::kBankDataRawBytes)
      return false;
    return retroreverb::xl::read_bank(buf.get(), produced, *bank);
  }();
  return loaded ? bank : nullptr;
}
}  // namespace

const char* RetroReverb::modeName(int index) {
  if (index < 0) index = 0;
  if (index < 6) return retroreverb::program_names[index];
  if (index < kNumModes) return retroreverb::xl::graphs[index - 6].name;
  return retroreverb::program_names[retroreverb::program_count - 1];
}

void RetroReverb::prepare(double sampleRate) {
  prepared_ = false;
  // The engine runs at its native 48 kHz (the house 48k chain domain).
  if (std::abs(sampleRate - kSampleRate) > 1.0) return;
  const auto* bank = loadSharedBank();
  const auto* xbank = loadSharedXlBank();
  if (bank == nullptr || xbank == nullptr) return;
  engine_.prepare(*bank,
                  static_cast<unsigned>(juce::jlimit(0, 5, params_.mode)));
  if (!xl_.prepareAll(*xbank)) return;
  prepared_ = true;
  setParams(params_);
}

void RetroReverb::setLane(int lane) { lane_ = (lane > 0) ? 1 : 0; }

void RetroReverb::reset() {
  if (!prepared_) return;
  const auto* bank = loadSharedBank();
  const auto* xbank = loadSharedXlBank();
  if (bank == nullptr || xbank == nullptr) return;
  // activate() re-prepares the program network and clears the audio state.
  engine_.activate(*bank,
                   static_cast<unsigned>(juce::jlimit(0, 5, params_.mode)));
  xl_.resetAll(*xbank);
  lpf_y1_l_ = lpf_y1_r_ = 0.0f;
  hpf_x1_l_ = hpf_y1_l_ = hpf_x1_r_ = hpf_y1_r_ = 0.0f;
  sh_low_l_ = sh_low_r_ = 0.0f;
  // Per-lane Haas ring: no stale offset history may leak into the first pass.
  for (int i = 0; i < 64; ++i) laneBuf_[i] = 0.0f;
  lanePos_ = 0;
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
  params_.dirt = juce::jlimit(0.0, 1.0, params_.dirt);
  params_.width = juce::jlimit(0.0, 1.0, params_.width);
  // Per-lane Haas offset (1ch / stereo-chain width, the BBD law): 0 at
  // width=0, kMaxHaasSamples at width=1. The L lane reads the wet δ samples
  // earlier (the R lane reads the current wet), so the two 1-ch lanes
  // genuinely differ; inert on 2ch buffers (their width is the M/S fold).
  laneOff_ = static_cast<int>(kMaxHaasSamples * params_.width);
  if (!prepared_) return;
  // Reset the post-filter state (treble LPF, crossover HPF, bass low-shelf) so
  // a fader move doesn't click: the filters' internal state is from the old
  // coefficients, so carrying it into the new coefficients produces a transient.
  lpf_y1_l_ = lpf_y1_r_ = 0.0f;
  hpf_x1_l_ = hpf_y1_l_ = hpf_x1_r_ = hpf_y1_r_ = 0.0f;
  sh_low_l_ = sh_low_r_ = 0.0f;

  // The 10 effect faders are the base (six-program) character's controls. The
  // 22 extended characters run their prepared factory control state; Mix and
  // Width (applied in process()) are the shared, always-live controls.
  const unsigned mode = static_cast<unsigned>(params_.mode);
  if (mode >= 6) {
    // Extended character: drive the program's raw faders (decay/pre-delay) +
    // the separate dirt/diffusion paths. The tone slots stay at factory values.
    retroreverb::xl::XlParams xp;
    xp.decay = static_cast<float>(params_.decay);
    xp.treble = static_cast<float>(params_.treble);
    xp.pre = static_cast<float>(params_.pre);
    xp.diffusion = static_cast<float>(params_.diffusion);
    xp.dirt = static_cast<float>(params_.dirt);
    xp.mid = static_cast<float>(params_.mid);
    xp.bass = static_cast<float>(params_.bass);
    xp.modRate = static_cast<float>(params_.modRate);
    xp.modDepth = static_cast<float>(params_.modDepth);
    if (auto* b = loadSharedXlBank()) xl_.setControls(mode - 6, *b, xp);
    return;
  }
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
  p.dirt = static_cast<float>(juce::jlimit(0.0, 1.0, params_.dirt));
  engine_.set_parameters(p);
}

void RetroReverb::process(juce::AudioBuffer<float>& buffer) {
  const int numChannels = buffer.getNumChannels();
  const int numSamples = buffer.getNumSamples();
  if (!prepared_ || numSamples <= 0) return;

  // Width: an M/S reshape of the wet stereo image. g = 2*width, so 0.5 = unity
  // (g = 1, bit-identical), 0 = mono (g = 0), 1 = extended (g = 2). Mono
  // buffers have no side component, so width is a no-op there.
  const float g = static_cast<float>(params_.width * 2.0);
  const bool shape = (g != 1.0f) && numChannels > 1;
  const bool isXl = params_.mode >= 6;
  const unsigned xlIndex = static_cast<unsigned>(params_.mode - 6);
  // Post low-pass for the treble (extended programs only): the in-feedback
  // high-cut of the ported network is dead (its delay-line taps are empty),
  // so drive a one-pole LPF on the wet output. A treble cut removes the
  // highs, so this is a low-pass: the default (0.5) and up are neutral
  // (~20 kHz, no cut) so they don't fight the mid shelf; the lower half
  // ramps the cutoff down to ~1.5 kHz (dark).
  float lpfFc;
  if (params_.treble >= 0.5) lpfFc = 20000.0f;
  else lpfFc = 3000.0f * std::pow(20000.0f / 3000.0f, static_cast<float>(params_.treble * 2.0));
  float lpfA = 1.0f - std::exp(-2.0f * static_cast<float>(juce::MathConstants<double>::pi) * lpfFc / 48000.0f);
  // Crossover: a unity-gain one-pole HPF that trims the low-end rumble. 0.5
  // and up are neutral (~20 Hz, no cut); the lower half ramps the cutoff up
  // to ~200 Hz. Unity high-frequency gain (c0=1+a, c1=-(1+a), c2=1-a) so the
  // neutral setting is flat, not a narrow band-pass.
  float hpfFc;
  if (params_.crossover >= 0.5) hpfFc = 20.0f;
  else hpfFc = 20.0f * std::pow(5.0f, static_cast<float>((0.5 - params_.crossover) * 2.0));
  float hpfA = 1.0f - std::exp(-2.0f * static_cast<float>(juce::MathConstants<double>::pi) * hpfFc / 48000.0f);
  float hpfC0 = 1.0f + hpfA, hpfC1 = -(1.0f + hpfA), hpfC2 = 1.0f - hpfA;
  // Bass: a one-pole low-shelf at 200 Hz. 0.5 = 0 dB (flat); the knob spans
  // -6..+6 dB (0 = tighter lows, 1 = more rumble). A low-pass extracts the
  // lows; the gain boosts/cuts them. Stable by construction (one pole).
  {
    const float shDb = static_cast<float>((params_.bass - 0.5) * 12.0);
    shGain_ = std::pow(10.0f, shDb / 20.0f);
    const float shFc = 200.0f;
    shA_ = 1.0f - std::exp(-2.0f * static_cast<float>(juce::MathConstants<double>::pi) * shFc / 48000.0f);
  }
  // Smooth the post-filter coefficients toward the target (10% per block) so
  // a fader move doesn't click: an abrupt coefficient change with the filter
  // state still loaded produces a transient. The ramp makes the change
  // gradual. Only the extended programs use these filters.
  if (isXl) {
    const float k = 0.1f;
    lpfA = lpfA_prev_ + k * (lpfA - lpfA_prev_);
    hpfA = hpfA_prev_ + k * (hpfA - hpfA_prev_);
    hpfC0 = hpfC0_prev_ + k * (hpfC0 - hpfC0_prev_);
    hpfC1 = hpfC1_prev_ + k * (hpfC1 - hpfC1_prev_);
    hpfC2 = hpfC2_prev_ + k * (hpfC2 - hpfC2_prev_);
    shGain_ = shGain_prev_ + k * (shGain_ - shGain_prev_);
    shA_ = shA_prev_ + k * (shA_ - shA_prev_);
    lpfA_prev_ = lpfA; hpfA_prev_ = hpfA;
    hpfC0_prev_ = hpfC0; hpfC1_prev_ = hpfC1; hpfC2_prev_ = hpfC2;
    shGain_prev_ = shGain_; shA_prev_ = shA_;
  }
  for (int s = 0; s < numSamples; ++s) {
    const float left = numChannels > 0 ? buffer.getSample(0, s) : 0.0f;
    const float right = numChannels > 1 ? buffer.getSample(1, s) : left;
    float outLeft = 0.0f, outRight = 0.0f;
    // Wet only: the house Mix blends this against the dry copy.
    if (isXl) xl_.process(xlIndex, left, right, outLeft, outRight);
    else engine_.process(left, right, outLeft, outRight, true);
    if (shape) {
      const float m = (outLeft + outRight) * 0.5f;
      const float side = (outLeft - outRight) * 0.5f * g;
      outLeft = m + side;
      outRight = m - side;
    }
    if (isXl) {
      // unity-gain one-pole HPF (crossover, trims the lows)
      const float yl = hpfC0 * outLeft + hpfC1 * hpf_x1_l_ + hpfC2 * hpf_y1_l_;
      const float yr = hpfC0 * outRight + hpfC1 * hpf_x1_r_ + hpfC2 * hpf_y1_r_;
      hpf_x1_l_ = outLeft; hpf_y1_l_ = yl;
      hpf_x1_r_ = outRight; hpf_y1_r_ = yr;
      outLeft = yl; outRight = yr;
      // one-pole LPF (treble, trims the highs): y = y[n-1] + a*(x - y[n-1])
      lpf_y1_l_ += lpfA * (outLeft - lpf_y1_l_);
      lpf_y1_r_ += lpfA * (outRight - lpf_y1_r_);
      outLeft = lpf_y1_l_; outRight = lpf_y1_r_;
      // one-pole low-shelf (bass, boosts/cuts the lows)
      {
        sh_low_l_ += shA_ * (outLeft - sh_low_l_);
        sh_low_r_ += shA_ * (outRight - sh_low_r_);
        outLeft = sh_low_l_ * shGain_ + (outLeft - sh_low_l_);
        outRight = sh_low_r_ * shGain_ + (outRight - sh_low_r_);
      }
    }
    // Safety net: bound the wet output so a modulator runaway (or any
    // transient) can't blow past +-1.0. The normal path stays well under
    // this, so the clamp is only active during a runaway.
    outLeft = std::clamp(outLeft, -1.0f, 1.0f);
    outRight = std::clamp(outRight, -1.0f, 1.0f);
    // Per-lane Haas offset (1ch / stereo-chain width, the BBD law): the L
    // lane reads the wet δ samples earlier (the ring holds PAST wet; strictly
    // causal, no look-ahead), the R lane reads the current wet, so the two
    // 1-ch lane instances produce genuinely different L/R. δ =
    // kMaxHaasSamples * width (0 at width 0 → L == R). Inert on 2ch buffers
    // (their width is the M/S reshape above) and at width 0 (laneOff_ == 0).
    if (numChannels == 1 && laneOff_ > 0) {
      const float cur = outLeft;
      if (lane_ == 0)
        outLeft = laneBuf_[(lanePos_ + 64u - static_cast<uint32_t>(laneOff_)) & 63u];
      laneBuf_[lanePos_ & 63u] = cur;
      lanePos_ = (lanePos_ + 1u) & 63u;
    }
    if (numChannels > 0) buffer.setSample(0, s, outLeft);
    if (numChannels > 1) buffer.setSample(1, s, outRight);
  }
}
