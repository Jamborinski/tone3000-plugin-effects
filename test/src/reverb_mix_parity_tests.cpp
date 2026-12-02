// reverb_mix_parity_tests.cpp — Wet/dry mix parity across the four reverb blocks.
//
// At the same Mix knob position, Rack ReVerb must produce the same
// wet-vs-dry balance as Studio ReVerb, Retro ReVerb, and Conv ReVerb.
// The chain applies the same square taper (m = mix^2) to all blocks;
// the only per-block difference is the wet signal level each engine
// produces. This test renders a fixed continuous broadband probe through
// each reverb at mix = 0.25, 0.5, 0.75 and asserts the output level
// (dB relative to the dry signal) is within ±0.5 dB of the Retro/Conv
// reference pair at each point. Studio ReVerb is excluded from the
// parity assertion (its mixScale=0.85 in Normal mode is by design) but
// is printed for visibility.
//
// The 4×3 table (4 engines × 3 mix points) is printed verbatim in the
// test output for the batch report.

#include "ChainBlock.h"
#include "Processor.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <array>
#include <cmath>
#include <string>
#include <vector>

namespace {

constexpr int kBlock = 512;
constexpr int kLen = 240000;       // 5 s at 48 kHz (continuous signal)
constexpr int kMeasStart = 48000;  // 1.0 s (steady state, reverb filled)
constexpr int kMeasEnd = 240000;   // 5.0 s

struct Lcg {
  uint32_t state;
  explicit Lcg(uint32_t s) : state(s) {}
  double next() {
    state = state * 1664525u + 1013904223u;
    return (static_cast<double>(state) / 4294967296.0) * 2.0 - 1.0;
  }
};

// Continuous pink noise at -12 dBFS RMS (no silence period).
std::vector<std::array<float, 2>> makeProbe(int len) {
  std::vector<std::array<float, 2>> in(static_cast<size_t>(len), {0.0f, 0.0f});
  Lcg rng(42);
  double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
  std::vector<double> pink(static_cast<size_t>(len));
  double sumSq = 0.0;
  for (int i = 0; i < len; ++i) {
    const double white = rng.next();
    b0 = 0.99886 * b0 + white * 0.0555179;
    b1 = 0.99332 * b1 + white * 0.0750759;
    b2 = 0.96900 * b2 + white * 0.1538520;
    b3 = 0.86650 * b3 + white * 0.3104856;
    b4 = 0.55000 * b4 + white * 0.5329522;
    b5 = -0.7616 * b5 - white * 0.0168980;
    const double p = (b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362) * 0.11;
    b6 = white * 0.115926;
    pink[static_cast<size_t>(i)] = p;
    sumSq += p * p;
  }
  const double rms = std::sqrt(sumSq / static_cast<double>(len));
  const double scale = 0.25 / rms;
  for (int i = 0; i < len; ++i) {
    const float s = static_cast<float>(pink[static_cast<size_t>(i)] * scale);
    in[static_cast<size_t>(i)][0] = s;
    in[static_cast<size_t>(i)][1] = s;
  }
  return in;
}

// Create a 1 s stereo exponential-decay IR as a 16-bit PCM WAV file.
std::string makeSyntheticIrWav() {
  const int irLen = 48000;
  const int nCh = 2;
  juce::AudioBuffer<float> ir(nCh, irLen);
  for (int c = 0; c < nCh; ++c)
    for (int i = 0; i < irLen; ++i) {
      const double t = static_cast<double>(i) / 48000.0;
      ir.setSample(c, i, static_cast<float>(std::exp(-t / 0.3) * (c == 0 ? 1.0 : 0.8)));
    }
  const std::string path = "/tmp/t3k_parity_ir.wav";
  juce::File f(path);
  f.deleteFile();
  {
    auto out = f.createOutputStream();
    if (out != nullptr) {
      const uint32_t dataBytes = irLen * nCh * 2;
      const uint32_t chunkSize = 36 + dataBytes;
      auto w32 = [&](uint32_t v) { out->write(&v, 4); };
      auto w16 = [&](uint16_t v) { out->write(&v, 2); };
      out->write("RIFF", 4); w32(chunkSize); out->write("WAVE", 4);
      out->write("fmt ", 4); w32(16); w16(1); w16(nCh);
      w32(48000); w32(48000 * nCh * 2); w16(nCh * 2); w16(16);
      out->write("data", 4); w32(dataBytes);
      for (int i = 0; i < irLen; ++i)
        for (int c = 0; c < nCh; ++c) {
          float v = juce::jlimit(-1.0f, 1.0f, ir.getSample(c, i));
          w16(static_cast<uint16_t>(static_cast<int16_t>(v * 32767.0f) & 0xFFFF));
        }
    }
  }
  return path;
}

// Render the probe through one reverb block at a given mix value.
// Returns the RMS of the output in the steady-state window.
double renderRms(EffectKind kind, double mix,
                 const std::vector<std::array<float, 2>>& probe,
                 const std::string& irPath = "") {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.prepareToPlay(kFs, kBlock);
  if (auto* v = proc.getParameters().getRawParameterValue("gateEnabled"))
    *v = 0.0f;

  const auto id = proc.addEffectBlock(kind, "left", 0);
  if (id.empty())
    throw std::runtime_error("addEffectBlock rejected");

  if (kind == EffectKind::Convolution && !irPath.empty()) {
    auto result = proc.loadConvIr(id, juce::File(irPath));
    auto* obj = result.getDynamicObject();
    if (obj != nullptr && obj->hasProperty("error"))
      throw std::runtime_error("loadConvIr failed: " +
                               obj->getProperty("error").toString().toStdString());
  }

  if (!proc.setBlockParam(id, "mix", mix))
    throw std::runtime_error("setBlockParam(mix) rejected");

  juce::AudioBuffer<float> buf(2, kBlock);
  juce::MidiBuffer midi;
  for (int b = 0; b < 2; ++b) {
    buf.clear();
    proc.processBlock(buf, midi);
  }

  double sumSq = 0.0;
  long total = 2 * static_cast<long>(kMeasEnd - kMeasStart);
  for (int off = 0; off + kBlock <= kLen; off += kBlock) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      buf.setSample(0, i, probe[static_cast<size_t>(off) + static_cast<size_t>(i)][0]);
      buf.setSample(1, i, probe[static_cast<size_t>(off) + static_cast<size_t>(i)][1]);
    }
    proc.processBlock(buf, midi);
    const int wStart = juce::jmax(0, kMeasStart - off);
    const int wEnd = juce::jmin(kBlock, kMeasEnd - off);
    for (int c = 0; c < 2; ++c)
      for (int i = wStart; i < wEnd; ++i) {
        const float s = buf.getSample(c, i);
        if (std::isfinite(s))
          sumSq += static_cast<double>(s) * static_cast<double>(s);
      }
  }
  proc.releaseResources();
  return std::sqrt(sumSq / static_cast<double>(total));
}

}  // namespace

TEST(ReverbMixParity, FourEngineMixParity) {
  const auto probe = makeProbe(kLen);
  const std::string irPath = makeSyntheticIrWav();

  // Dry reference: render at mix=0 (output = dry = input). Use RetroReverb
  // (no IR needed). The dry level is the same for all engines (it's the
  // input signal, untouched by the block at mix=0).
  const double dryRms = renderRms(EffectKind::RetroReverb, 0.0, probe);
  const double dryDb = 20.0 * std::log10(dryRms + 1e-12);

  const double mixes[] = {0.25, 0.5, 0.75};
  const char* names[] = {"Studio", "Retro", "Conv", "Rack"};
  const EffectKind kinds[] = {EffectKind::StudioReverb,
                              EffectKind::RetroReverb,
                              EffectKind::Convolution,
                              EffectKind::RackReverb};

  // Render each engine at each mix point.
  double table[4][3] = {};
  for (int e = 0; e < 4; ++e)
    for (int mi = 0; mi < 3; ++mi)
      table[e][mi] = renderRms(kinds[e], mixes[mi], probe, irPath);

  // Print the 4×3 table verbatim (dB relative to dry).
  std::cout << "\n=== Reverb Mix Parity Table (dB relative to dry) ===\n";
  std::cout << "Engine    mix=0.25  mix=0.50  mix=0.75\n";
  for (int e = 0; e < 4; ++e) {
    std::cout << names[e] << "      ";
    for (int mi = 0; mi < 3; ++mi) {
      const double db = 20.0 * std::log10(table[e][mi] + 1e-12) - dryDb;
      char buf[32];
      std::snprintf(buf, sizeof(buf), "%+7.2f dB", db);
      std::cout << " " << buf;
    }
    std::cout << "\n";
  }
  std::cout << "Dry ref: " << dryDb << " dBFS\n";

  // Parity assertion: Rack (index 3) must be within ±0.5 dB of the
  // Retro/Conv reference pair (indices 1, 2) at each mix point.
  // Studio (index 0) is excluded (its mixScale=0.85 is by design).
  for (int mi = 0; mi < 3; ++mi) {
    const double refDb = 0.5 * (20.0 * std::log10(table[1][mi] + 1e-12) +
                                20.0 * std::log10(table[2][mi] + 1e-12));
    const double rackDb = 20.0 * std::log10(table[3][mi] + 1e-12);
    const double diff = std::abs(rackDb - refDb);
    EXPECT_LE(diff, 0.5)
        << "Rack at mix=" << mixes[mi] << " is " << diff
        << " dB from the Retro/Conv reference (" << refDb
        << " dB); Rack=" << rackDb << " dB";
  }

  juce::File(irPath).deleteFile();
}
