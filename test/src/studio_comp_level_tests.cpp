// StudioCompressor per-mode output level measurement at DEFAULT settings.
//
// For each of the 8 modes, renders a fixed 2-second stereo program through
// the real TONE3000Processor audio path and measures output RMS and peak in
// dBFS. Prints a per-mode trim table (trim = 20*log10(modeRms / meanRms))
// to build a reference for future per-mode output-trim work.
//
// This is a MEASUREMENT pass only: no level-matching assertions beyond
// finiteness and > -60 dBFS sanity.

#include "ChainBlock.h"
#include "Processor.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <stdexcept>
#include <vector>

namespace {

constexpr int kBlock = 512;
// 44100 * 2 = 88200 samples total (~1.84 s at 48 kHz).
constexpr int kTotal = 44100 * 2;
constexpr int kHalf = 44100;  // first half: 1 kHz sine; second half: pluck train

const char* const kModeNames[8] = {
    "OPTO", "FET BLACK", "VCA", "BUS", "FET BLUE", "STUDIO VCA", "DIGITAL", "MULTIBAND"};

// -12 dBFS in linear amplitude.
constexpr double kSineAmp = 0.251188643150958;
// -6 dBFS in linear amplitude.
constexpr double kPluckAmp = 0.501187233627272;

// Pluck train parameters.
constexpr double kPluckFreq = 800.0;
constexpr double kPluckPeriod = 0.25;   // 250 ms between bursts
constexpr double kPluckTau = 0.1;       // 100 ms decay time constant

// Build the stereo reference signal:
//   First kHalf samples: 1 kHz sine at -12 dBFS (identical L/R).
//   Second kHalf samples: pluck train of 800 Hz bursts, 250 ms apart,
//     starting at -6 dBFS, exponential decay tau=100 ms (identical L/R).
std::vector<std::array<float, 2>> makeReference() {
  std::vector<std::array<float, 2>> in(static_cast<size_t>(kTotal));
  for (int i = 0; i < kTotal; ++i) {
    float sample = 0.0f;
    if (i < kHalf) {
      const double t = static_cast<double>(i) / kFs;
      sample = static_cast<float>(kSineAmp * std::sin(2.0 * kPi * 1000.0 * t));
    } else {
      const double t = static_cast<double>(i - kHalf) / kFs;
      // Time within the current burst period.
      const double tInBurst = std::fmod(t, kPluckPeriod);
      const double decay = std::exp(-tInBurst / kPluckTau);
      sample = static_cast<float>(kPluckAmp * decay * std::sin(2.0 * kPi * kPluckFreq * t));
    }
    in[static_cast<size_t>(i)][0] = sample;
    in[static_cast<size_t>(i)][1] = sample;
  }
  return in;
}

void initProc(TONE3000Processor& proc) {
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.prepareToPlay(kFs, kBlock);
  // Disable the input noise gate for a clean level read.
  if (auto* v = proc.getParameters().getRawParameterValue("gateEnabled"))
    *v = 0.0f;
}

// Render the full input through the processor and return the complete output.
std::vector<std::array<float, 2>> renderFull(TONE3000Processor& proc,
                                             const std::vector<std::array<float, 2>>& in) {
  const int n = static_cast<int>(in.size());
  std::vector<std::array<float, 2>> out(static_cast<size_t>(n), {0.0f, 0.0f});
  juce::AudioBuffer<float> buf(2, kBlock);
  juce::MidiBuffer midi;
  for (int off = 0; off + kBlock <= n; off += kBlock) {
    buf.clear();
    for (int i = 0; i < kBlock; ++i) {
      buf.setSample(0, i, in[static_cast<size_t>(off) + static_cast<size_t>(i)][0]);
      buf.setSample(1, i, in[static_cast<size_t>(off) + static_cast<size_t>(i)][1]);
    }
    proc.processBlock(buf, midi);
    for (int i = 0; i < kBlock; ++i) {
      out[static_cast<size_t>(off) + static_cast<size_t>(i)][0] = buf.getSample(0, i);
      out[static_cast<size_t>(off) + static_cast<size_t>(i)][1] = buf.getSample(1, i);
    }
  }
  return out;
}

struct LevelResult {
  double rmsDb;
  double peakDb;
};

// Measure average RMS (both channels) and peak in dBFS.
LevelResult measureLevel(const std::vector<std::array<float, 2>>& out) {
  double sumSq = 0.0;
  double peak = 0.0;
  const double totalSamples = static_cast<double>(out.size()) * 2.0;
  for (const auto& s : out) {
    sumSq += static_cast<double>(s[0]) * s[0] + static_cast<double>(s[1]) * s[1];
    peak = std::max(peak, std::max(std::abs(static_cast<double>(s[0])),
                                    std::abs(static_cast<double>(s[1]))));
  }
  const double rms = std::sqrt(sumSq / totalSamples);
  return {
      20.0 * std::log10(std::max(rms, 1e-30)),
      20.0 * std::log10(std::max(peak, 1e-30)),
  };
}

}  // namespace

TEST(StudioCompLevelTest, ModesLevelTableAtDefaults) {
  const auto in = makeReference();

  struct Row {
    const char* name;
    LevelResult level;
  };
  std::vector<Row> rows(8);

  for (int mode = 0; mode < 8; ++mode) {
    TONE3000Processor proc;
    initProc(proc);
    const auto id = proc.addEffectBlock(EffectKind::StudioCompressor, "left", 0);
    if (id.empty())
      throw std::runtime_error("addEffectBlock(StudioCompressor) was rejected");
    if (!proc.setBlockParam(id, "studioCompressorMode", static_cast<double>(mode)))
      throw std::runtime_error("setBlockParam(studioCompressorMode) rejected");

    const auto out = renderFull(proc, in);
    rows[static_cast<size_t>(mode)] = {kModeNames[mode], measureLevel(out)};
  }

  // Arithmetic mean of all 8 modes' RMS (linear).
  double sumRmsLinear = 0.0;
  for (int mode = 0; mode < 8; ++mode)
    sumRmsLinear += std::pow(10.0, rows[static_cast<size_t>(mode)].level.rmsDb / 20.0);
  const double meanRmsLinear = sumRmsLinear / 8.0;

  // Print the table.
  std::cout << "\n[studio-comp-level] per-mode output level at defaults:" << std::endl;
  std::cout << "  mode          RMS dBFS   peak dBFS   trim dB" << std::endl;
  std::cout << "  ----          --------   ---------   -------" << std::endl;
  for (int mode = 0; mode < 8; ++mode) {
    const double rmsLinear = std::pow(10.0, rows[static_cast<size_t>(mode)].level.rmsDb / 20.0);
    const double trimDb = 20.0 * std::log10(rmsLinear / meanRmsLinear);
    std::cout << "  " << std::left << std::setw(12) << rows[static_cast<size_t>(mode)].name
              << std::right << std::fixed << std::setprecision(2)
              << std::setw(10) << rows[static_cast<size_t>(mode)].level.rmsDb
              << std::setw(12) << rows[static_cast<size_t>(mode)].level.peakDb
              << std::setw(9) << trimDb << std::endl;
  }
  std::cout << "  mean RMS: " << std::fixed << std::setprecision(2)
            << 20.0 * std::log10(std::max(meanRmsLinear, 1e-30)) << " dBFS" << std::endl;

  // Assertions: all 8 modes finite and RMS > -60 dBFS, and the per-mode output
  // trim (StudioCompressor::kModeTrimDb, applied post-engine / pre-post-EQ by
  // the wrapper) has normalized the levels: each mode's POST-TRIM RMS must land
  // within +/-3 dB of the mean. Before the trim the 8 modes spanned 35.6 dB
  // (OPTO above 0 dBFS peak, FET BLACK ~24 dB under); the trim collapses that
  // to < 0.2 dB on this reference (the per-mode "trim dB" column above).
  for (int mode = 0; mode < 8; ++mode) {
    const double rmsLinear =
        std::pow(10.0, rows[static_cast<size_t>(mode)].level.rmsDb / 20.0);
    const double trimDb = 20.0 * std::log10(rmsLinear / meanRmsLinear);
    EXPECT_TRUE(std::isfinite(rows[static_cast<size_t>(mode)].level.rmsDb))
        << "mode " << mode << " (" << kModeNames[mode] << ") RMS is not finite";
    EXPECT_TRUE(std::isfinite(rows[static_cast<size_t>(mode)].level.peakDb))
        << "mode " << mode << " (" << kModeNames[mode] << ") peak is not finite";
    EXPECT_GT(rows[static_cast<size_t>(mode)].level.rmsDb, -60.0)
        << "mode " << mode << " (" << kModeNames[mode] << ") RMS is below -60 dBFS";
    EXPECT_LT(std::abs(trimDb), 3.0)
        << "mode " << mode << " (" << kModeNames[mode] << ") post-trim RMS is "
        << trimDb << " dB from the mean (must be within +/-3 dB)";
  }
}
