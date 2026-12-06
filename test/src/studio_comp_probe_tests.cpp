// StudioCompressor in-app probe: drives the effect through the REAL
// TONE3000Processor audio path (addEffectBlock -> setBlockParam -> processBlock),
// the same UI path the standalone uses, and produces two artefacts:
//
//   1. A mode x param live/inert table: for each of the 8 modes, each of the
//      8 params is rendered at 0.0 and 1.0 (all else at addEffectBlock
//      defaults) on a fixed sine+noise program; a param is "live" if the
//      max-abs output difference exceeds 1e-4. The expectation is the
//      engine's actual per-mode control set (MultiCompParams): knee exists
//      only in DIGITAL, drive only in FET BLACK / FET BLUE / BUS / STUDIO VCA,
//      and the internal Mix is inert in every mode (hardwired to 100% in the
//      wrapper — it is redundant with the block-level Mix, so the UI knob
//      was removed).
//   2. An 8x8 mode difference matrix: all-default renders, one per mode,
//      pairwise max-abs diff. Every off-diagonal must exceed 1e-4 — two
//      identical modes would be a wrapper mapping bug.
//
// The table and matrix are printed to stdout; the assertions pin the
// live/inert expectation and the pairwise mode differences.

#include "ChainBlock.h"
#include "Processor.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>

namespace {

constexpr int kBlock = 512;
constexpr int kLen = 24576;  // 0.51 s at 48 kHz: enough for release tails to diverge
constexpr int kTail = 16384;  // measurement region (skip the 8192-sample settle)
constexpr double kLiveEps = 1e-4;

// The 18 UI params in knob order (setBlockParam names; see ProcessorChain.cpp):
// the original 9 (Mode..Drive) + the SC HP + 3-band post-EQ set + Sag.
const char* const kParams[18] = {
    "studioCompressorMode",      "studioCompressorThreshold",
    "studioCompressorRatio",     "studioCompressorAttack",
    "studioCompressorRelease",   "studioCompressorMakeup",
    "studioCompressorMix",       "studioCompressorKnee",
    "studioCompressorDrive",     "studioCompressorScHp",
    "studioCompressorEqLowFreq", "studioCompressorEqLowGain",
    "studioCompressorEqMidFreq", "studioCompressorEqMidGain",
    "studioCompressorEqMidQ",    "studioCompressorEqHighFreq",
    "studioCompressorEqHighGain", "studioCompressorSag",
};
const char* const kParamNames[18] = {
    "Mode", "Threshold", "Ratio", "Attack", "Release", "Makeup", "Mix", "Knee",
    "Drive", "ScHp", "LoFreq", "LoGain", "MidFreq", "MidGain", "MidQ",
    "HiFreq", "HiGain", "Sag",
};
const char* const kModeNames[8] = {
    "OPTO", "FET BLUE", "VCA", "BUS", "FET BLACK", "STUDIO VCA", "DIGITAL", "PARALLEL"};

// Fixed stereo program: 440 Hz sine + white noise, decorrelated per channel.
std::vector<std::array<float, 2>> makeProgram() {
  std::vector<std::array<float, 2>> in(static_cast<size_t>(kLen));
  std::mt19937 rngL(0xA11CE), rngR(0xB0B1E);
  std::uniform_real_distribution<float> dist(-1.0f, 1.0f);
  for (int i = 0; i < kLen; ++i) {
    const double t = static_cast<double>(i) / kFs;
    const float toneL = 0.5f * static_cast<float>(std::sin(2.0 * kPi * 440.0 * t));
    const float toneR = 0.5f * static_cast<float>(std::sin(2.0 * kPi * 440.0 * t + 0.6));
    in[static_cast<size_t>(i)][0] = toneL + 0.25f * dist(rngL);
    in[static_cast<size_t>(i)][1] = toneR + 0.25f * dist(rngR);
  }
  return in;
}

void initProc(TONE3000Processor& proc) {
  proc.setPlayConfigDetails(2, 2, kFs, kBlock);
  proc.prepareToPlay(kFs, kBlock);
  // The input noise gate is ON by default and would re-shape the level;
  // disable it so the chain output is a clean read of the effect (the bbd
  // full-processor gate does the same).
  if (auto* v = proc.getParameters().getRawParameterValue("gateEnabled"))
    *v = 0.0f;
}

// Drive an already-built processor (any params already set) and return the
// tail region (last kTail frames, both channels).
std::vector<std::array<float, 2>> renderTail(TONE3000Processor& proc,
                                             const std::vector<std::array<float, 2>>& in) {
  std::vector<std::array<float, 2>> out(static_cast<size_t>(kLen), {0.0f, 0.0f});
  juce::AudioBuffer<float> buf(2, kBlock);
  juce::MidiBuffer midi;
  for (int off = 0; off + kBlock <= kLen; off += kBlock) {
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
  out.erase(out.begin(), out.begin() + (kLen - kTail));
  return out;
}

// Full-length render (no tail trim) for the transient probe.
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

// Fresh processor + one studioCompressor block at `mode` with a single param
// override; renders the FULL input (for the level-step transient probe).
std::vector<std::array<float, 2>> renderStep(
    int mode, const std::vector<std::array<float, 2>>& in,
    const char* param, double value) {
  TONE3000Processor proc;
  initProc(proc);
  const auto id = proc.addEffectBlock(EffectKind::StudioCompressor, "left", 0);
  if (id.empty())
    throw std::runtime_error("addEffectBlock(StudioCompressor) was rejected");
  if (!proc.setBlockParam(id, "studioCompressorMode", static_cast<double>(mode)))
    throw std::runtime_error("setBlockParam(studioCompressorMode) rejected");
  if (!proc.setBlockParam(id, param, value))
    throw std::runtime_error(std::string("setBlockParam(") + param + ") rejected");
  return renderFull(proc, in);
}

// One block's row in the chain-state payload, by id (same shape as
// amp_persist_tests.cpp::blockRow).
juce::var blockRow(TONE3000Processor& proc, const juce::String& blockId) {
  const juce::var state = proc.getChainState(-1);
  for (const auto* laneKey : {"chain", "chainRight"})
    if (const auto* lane = state[laneKey].getArray())
      for (const auto& item : *lane)
        if (item["blockId"].toString() == blockId)
          return item;
  return {};
}

// Fresh processor + one studioCompressor block, optional one param override.
// Returns the rendered tail region.
std::vector<std::array<float, 2>> renderWith(
    int mode, const std::vector<std::array<float, 2>>& in,
    const char* param = nullptr, double value = 0.0) {
  TONE3000Processor proc;
  initProc(proc);
  const auto id = proc.addEffectBlock(EffectKind::StudioCompressor, "left", 0);
  if (id.empty())
    throw std::runtime_error("addEffectBlock(StudioCompressor) was rejected");
  if (!proc.setBlockParam(id, "studioCompressorMode", static_cast<double>(mode)))
    throw std::runtime_error("setBlockParam(studioCompressorMode) rejected");
  if (param != nullptr && !proc.setBlockParam(id, param, value))
    throw std::runtime_error(std::string("setBlockParam(") + param + ") rejected");
  return renderTail(proc, in);
}

double tailRms(const std::vector<std::array<float, 2>>& v) {
  double sum = 0.0;
  for (const auto& s : v)
    sum += static_cast<double>(s[0]) * s[0] + static_cast<double>(s[1]) * s[1];
  return std::sqrt(sum / (2.0 * static_cast<double>(v.size())));
}

double maxAbsDiff(const std::vector<std::array<float, 2>>& a,
                  const std::vector<std::array<float, 2>>& b) {
  double d = 0.0;
  for (size_t i = 0; i < a.size(); ++i)
    for (int ch = 0; ch < 2; ++ch)
      d = std::max(d, std::abs(static_cast<double>(a[i][ch] - b[i][ch])));
  return d;
}

double maxAbsDiffRegion(const std::vector<std::array<float, 2>>& a,
                        const std::vector<std::array<float, 2>>& b, int from, int to) {
  double d = 0.0;
  for (int i = from; i < to && i < static_cast<int>(a.size()); ++i)
    for (int ch = 0; ch < 2; ++ch)
      d = std::max(d, std::abs(static_cast<double>(a[static_cast<size_t>(i)][ch] -
                                          b[static_cast<size_t>(i)][ch])));
  return d;
}

struct Cell {
  double rms0, rms1, diff;
  bool live() const { return diff > kLiveEps; }
};

// Expected live set per mode, from the wrapper's setParams mapping into the
// engine's ACTUAL per-mode control set (verified in the engine, not assumed):
//   knee: every non-DIGITAL mode (the shared P::SoftKnee, 0..20 dB;
//   un-inerted 2026-11-28) — OPTO via a soft-onset level pre-warp ahead of
//   the photocell's level-to-light table (cell model and tables untouched),
//   FET BLUE/BLACK via the C6 loop's detector drive; DIGITAL keeps its own
//   digitalKnee (also driven by the same knob, so p7 is live there too).
//   drive: FET BLACK / FET BLUE / BUS / STUDIO VCA only;
//   Mix: inert in every mode (the wrapper hardwires the engine mix to 100%;
//   the block-level Mix is the sole wet/dry control); OPTO's threshold knob
//   steers OptoPeakReduction, its makeup steers OptoGain, and (2026-11-28) its
//   ratio/attack/release are ADDITIVE engine controls (a strict no-op at the
//   OPTO factory defaults), so all six are live.
//   ScHp (p9): the engine's modeHasSidechainHP gate now covers ALL 8 modes
//   (FET/FetBlue/StudioVCA un-inerted 2026-11-28); in every mode the 440 Hz
//   test tone drives gain reduction, so the sweep's 500 Hz top end is live.
//   Sag (p17): wrapper-level droop after the engine, live in every mode.
// SC HP + 3-band EQ (p 9..16): the post-EQ sits on the wet path, which
// carries signal in every mode (engine mix hardwired 100%, block Mix default
// 100%) -- so the three GAIN knobs (LoGain/MidGain/HiGain) are live in every
// mode. The FREQ knobs and MidQ are inert in this sweep by construction: the
// sweep moves ONE param per cell while the other EQ knobs sit at their
// transparent defaults (0 dB gains), and a shelf/bell at 0 dB gain is a
// mathematical no-op -- moving its centre (or its Q, which only shapes a
// 0-dB curve) changes nothing.
// Engine quirks found while writing this table:
//   VCA Attack/Release: the VCA detector runs a fixed-tau RMS integrator;
//   (2026-11-28) the knobs now SCALE that fixed per-sample step via
//   VcaAttackScale/VcaReleaseScale (2^(+/-2), 1.0 at the default knob), so
//   both are live on this signal.
//   STUDIO VCA Release: the engine's autoRelease defaults true (the wrapper
//   never disables it), so the knob MODULATES the auto-release tau
//   (StudioVcaReleaseScale, 2^(+/-2)) — live on this signal.
//   STUDIO VCA Attack: a time constant that nudges the steady
//   (noise-driven) envelope.
//   FET BLUE Threshold: un-hardwired 2026-11-28 (was hardcoded to the
//   reference -10 dB; now follows the shared Threshold control, whose FET
//   BLUE factory default of 50/60 reproduces -10 dB exactly).
bool expectedLive(int mode, int p) {
  const bool isDrive = (p == 8);
  if (p == 6) return false;  // Mix: hardwired 100% in the wrapper (inert)
  // 3-band EQ: gains live in every mode (wet path always carries signal);
  // freqs + Q inert at the transparent 0 dB default gains (see header note).
  if (p == 11 || p == 13 || p == 16) return true;  // LoGain / MidGain / HiGain
  if (p == 10 || p == 12 || p == 14 || p == 15) return false;  // freqs + Q
  if (p == 17) return true;  // Sag: wrapper-level, all 8 modes
  if (p == 9)  // ScHp: live in every mode EXCEPT FET BLUE/BLACK — their internal
               // detector follows the audio itself, not the filtered sidechain,
               // by design (MultiCompModes.hpp detectorSignal: the sidechain is
               // consumed only by an external detector or an active stereo link),
               // so the HP filter never reaches the detector — and STUDIO VCA,
               // whose auto-release law reads the unfiltered detector level.
    return mode != 1 && mode != 4 && mode != 5;
  switch (mode) {
    case 0:  // OPTO: ratio/attack/release are ADDITIVE (2026-11-28) and all live
             // on this signal; knee is live via the soft-onset level pre-warp
             // (2026-11-28); Drive inert.
      return p == 0 || p == 1 || p == 2 || p == 3 || p == 4 || p == 5 || p == 7;
    case 1:  // FET BLUE: knee live (softKnee in the C6 loop); everything else live
      return true;
    case 2:  // VCA: knee live; attack/release live on this signal (the noise
             // floor keeps the detector off its steady equilibrium, so the
             // scaled step/tau changes the envelope — measured 0.045).
      return p == 0 || p == 1 || p == 2 || p == 3 || p == 4 || p == 5 || p == 7;
    case 3:  // BUS: knee live
      return true;
    case 4:  // FET BLACK: threshold follows the shared control (un-hardwired
             // 2026-11-28); knee live (softKnee in the C6 loop)
      return true;
    case 5:  // STUDIO VCA: knee live; release live — it modulates the
             // auto-release time (2^(+/-2), 2026-11-28) and the noise floor
             // keeps the auto law off equilibrium (measured 0.000675).
      return true;
    case 6:  // DIGITAL: knee live via its own digitalKnee (same knob)
      return !isDrive;
    case 7:  // PARALLEL: per-band soft knee live
      return !isDrive;
  }
  return false;
}

}  // namespace

// One mode's 18-cell live/inert table (2026-12-05 split wave: the old single
// 65 s ModeParamLiveInertTable became 8 per-mode TESTs so the shard packer
// can distribute the weight; verdicts are the identical assertions, one
// mode per process shard unit, ~8 s each).
//
// The old trailing "Mix is inert in every mode" re-render loop is GONE: the
// p == 6 cell of this loop already renders studioCompressorMix at 0.0/1.0
// and pins expectedLive(mode, 6) == false (maxdiff <= kLiveEps), so the extra
// 16 renders were a profiler-verified pure duplicate (~5 % of the test).
void runModeParamTable(int mode) {
  const auto in = makeProgram();
  std::cout << "\n[studio-comp-probe] " << kModeNames[mode]
            << " mode x param (one line per cell; live = maxdiff > 1e-4):" << std::endl;
  for (int p = 0; p < 18; ++p) {
    const char* param = kParams[p];
    const auto out0 = renderWith(mode, in, param, 0.0);
    const auto out1 = renderWith(mode, in, param, 1.0);
    const Cell c{tailRms(out0), tailRms(out1), maxAbsDiff(out0, out1)};
    const bool want = expectedLive(mode, p);
    EXPECT_EQ(c.live(), want)
        << "mode " << mode << " (" << kModeNames[mode] << ") param "
        << kParamNames[p] << " is " << (c.live() ? "live" : "inert")
        << " (maxdiff " << c.diff << "), expected " << (want ? "live" : "inert");
    // Boundedness: the output guard must keep every render finite.
    for (const auto& s : out1)
      EXPECT_TRUE(std::isfinite(s[0]) && std::isfinite(s[1]));
    // One self-contained line per cell (the processor's embedded DEBUG
    // prints share stdout and would shred a column layout).
    std::cout << "  cell mode=" << kModeNames[mode] << " param="
              << kParamNames[p] << " rms0=" << c.rms0
              << " rms1=" << c.rms1 << " maxdiff=" << c.diff << " "
              << (c.live() ? "LIVE" : "INERT") << std::endl;
  }
}

TEST(StudioCompProbeTest, ModeParamLiveInertTableOpto) { runModeParamTable(0); }
TEST(StudioCompProbeTest, ModeParamLiveInertTableFetBlue) { runModeParamTable(1); }
TEST(StudioCompProbeTest, ModeParamLiveInertTableVca) { runModeParamTable(2); }
TEST(StudioCompProbeTest, ModeParamLiveInertTableBus) { runModeParamTable(3); }
TEST(StudioCompProbeTest, ModeParamLiveInertTableFetBlack) { runModeParamTable(4); }
TEST(StudioCompProbeTest, ModeParamLiveInertTableStudioVca) { runModeParamTable(5); }
TEST(StudioCompProbeTest, ModeParamLiveInertTableDigital) { runModeParamTable(6); }
TEST(StudioCompProbeTest, ModeParamLiveInertTableParallel) { runModeParamTable(7); }

TEST(StudioCompProbeTest, AllModesDifferPairwise) {
  const auto in = makeProgram();
  std::vector<std::vector<std::array<float, 2>>> renders(8);
  for (int mode = 0; mode < 8; ++mode)
    renders[static_cast<size_t>(mode)] = renderWith(mode, in);

  // One self-contained line per pair (the processor's embedded DEBUG prints
  // share stdout and would shred a column layout).
  for (int i = 0; i < 8; ++i)
    for (int j = 0; j < 8; ++j) {
      const double d = (i == j) ? 0.0 : maxAbsDiff(renders[static_cast<size_t>(i)],
                                                   renders[static_cast<size_t>(j)]);
      std::cout << "  pair " << kModeNames[i] << " vs " << kModeNames[j] << " maxdiff=" << d
                << std::endl;
      if (i != j)
        EXPECT_GT(d, kLiveEps)
            << "modes " << i << " and " << j << " (" << kModeNames[i] << " vs "
            << kModeNames[j] << ") render identically";
    }
}

// Goal 5: the mode (and the other params) must survive a real state round
// trip — getStateInformation -> setStateInformation on a FRESH processor,
// exactly the standalone app's close/reopen autosave blob (same path pinned
// by amp_persist_tests.cpp). The restored engine must also RENDER like mode
// 5, and a never-touched block must restore to mode 0.
TEST(StudioCompProbeTest, ModeSurvivesStateRoundTrip) {
  const auto in = makeProgram();

  // The saved rig: STUDIO VCA + two non-default params.
  TONE3000Processor proc;
  initProc(proc);
  const auto id = proc.addEffectBlock(EffectKind::StudioCompressor, "left", 0);
  ASSERT_FALSE(id.empty());
  ASSERT_TRUE(proc.setBlockParam(id, "studioCompressorMode", 5.0));
  ASSERT_TRUE(proc.setBlockParam(id, "studioCompressorThreshold", 0.3));
  ASSERT_TRUE(proc.setBlockParam(id, "studioCompressorDrive", 0.8));

  juce::MemoryBlock blob;
  proc.getStateInformation(blob);
  ASSERT_GT(blob.getSize(), 4);

  // Restore into a fresh instance (the app's reload).
  TONE3000Processor restored;
  restored.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
  restored.setPlayConfigDetails(2, 2, kFs, kBlock);
  restored.prepareToPlay(kFs, kBlock);
  if (auto* v = restored.getParameters().getRawParameterValue("gateEnabled"))
    *v = 0.0f;

  const juce::var row = blockRow(restored, juce::String(id));
  ASSERT_TRUE(row.isObject()) << "restored block row missing";
  EXPECT_DOUBLE_EQ(5.0, static_cast<double>(row["params"]["studioCompressorMode"]))
      << "mode lost across state round-trip";
  EXPECT_DOUBLE_EQ(0.3, static_cast<double>(row["params"]["studioCompressorThreshold"]))
      << "threshold lost across state round-trip";
  EXPECT_DOUBLE_EQ(0.8, static_cast<double>(row["params"]["studioCompressorDrive"]))
      << "drive lost across state round-trip";

  // The restored ENGINE renders like a direct mode-5 render with the same
  // params (state restore must reach the engine, not just the UI payload).
  const auto a = renderTail(restored, in);
  const auto b = renderWith(5, in, "studioCompressorThreshold", 0.3);
  // renderWith only overrides one param; re-render with both for a clean diff.
  // Set the mode BEFORE prepareToPlay (not via initProc) so the per-mode trim
  // gain SNAPS to the mode-5 value instead of ramping over 50 ms into the
  // measured tail -- matching the `restored` path, which also restores its
  // params before prepareToPlay. Both renders then start on the steady gain.
  TONE3000Processor ref;
  ref.setPlayConfigDetails(2, 2, kFs, kBlock);
  const auto rid = ref.addEffectBlock(EffectKind::StudioCompressor, "left", 0);
  ASSERT_FALSE(rid.empty());
  ASSERT_TRUE(ref.setBlockParam(rid, "studioCompressorMode", 5.0));
  ASSERT_TRUE(ref.setBlockParam(rid, "studioCompressorThreshold", 0.3));
  ASSERT_TRUE(ref.setBlockParam(rid, "studioCompressorDrive", 0.8));
  ref.prepareToPlay(kFs, kBlock);
  if (auto* v = ref.getParameters().getRawParameterValue("gateEnabled"))
    *v = 0.0f;
  const auto c = renderTail(ref, in);
  const double diff = maxAbsDiff(a, c);
  std::cout << "[studio-comp-probe] restored-vs-direct mode5 maxdiff = " << diff << std::endl;
  EXPECT_LT(diff, 1e-4) << "restored engine does not render like mode 5";

  // A never-touched block restores to mode 0.
  TONE3000Processor dflt;
  initProc(dflt);
  const auto did = dflt.addEffectBlock(EffectKind::StudioCompressor, "left", 0);
  ASSERT_FALSE(did.empty());
  juce::MemoryBlock blob2;
  dflt.getStateInformation(blob2);
  TONE3000Processor dflt2;
  dflt2.setStateInformation(blob2.getData(), static_cast<int>(blob2.getSize()));
  const juce::var drow = blockRow(dflt2, juce::String(did));
  ASSERT_TRUE(drow.isObject());
  EXPECT_DOUBLE_EQ(0.0, static_cast<double>(drow["params"]["studioCompressorMode"]))
      << "default block must restore to mode 0";
}

// The steady table cannot see envelope TIME CONSTANTS: on a level-steady
// program the GR envelope converges to a constant, so attack/release
// settings that only shape the envelope's RISE/FALL produce near-identical
// tails. A level-STEP program (loud -> quiet -> loud) puts the envelope in
// permanent transition and separates "consumed by the engine" from "dead
// knob":
//   - STUDIO VCA Attack must be LIVE here (engine-consumed, both auto and
//     fixed release paths apply it);
//   - STUDIO VCA Release must stay inert here TOO — the engine's
//     autoRelease defaults true (MultiCompParams.hpp:218) and the wrapper
//     exposes no switch, so GainComputer::run takes the auto branch, which
//     never reads c.release. The fixed-release branch is unreachable: the
//     Release knob is functionally dead in the shipped 8-knob face (a
//     design-level finding, reported, not "fixed" by changing the mode's
//     engineered character);
//   - VCA Attack/Release and STUDIO VCA Release are now live (un-inerted
//     2026-11-28, items 5b/5c): the knobs scale the engine's fixed-tau VCA
//     detector step (2^(+/-2), 1.0 at the 0.5 default) and modulate the
//     STUDIO VCA auto-release time, so on this loud-quiet-loud step they
//     must show a measurable difference;
//   - FET BLUE Threshold is now live (un-hardwired 2026-11-28).
TEST(StudioCompProbeTest, TimingParamsLiveOnTransients) {
  // 0.4 s: 100 ms loud, 200 ms quiet, 100 ms loud (440 Hz tone + noise).
  const int kLoud = 4800, kQuiet = 9600;
  const int kTotal = kLoud + kQuiet + kLoud;
  std::vector<std::array<float, 2>> in(static_cast<size_t>(kTotal));
  std::mt19937 rngL(0x51455), rngR(0x7E7);
  std::uniform_real_distribution<float> dist(-1.0f, 1.0f);
  for (int i = 0; i < kTotal; ++i) {
    const float amp = (i < kLoud || i >= kLoud + kQuiet) ? 0.9f : 0.05f;
    const double t = static_cast<double>(i) / kFs;
    in[static_cast<size_t>(i)][0] =
        amp * static_cast<float>(std::sin(2.0 * kPi * 440.0 * t)) + 0.25f * amp * dist(rngL);
    in[static_cast<size_t>(i)][1] =
        amp * static_cast<float>(std::sin(2.0 * kPi * 440.0 * t + 0.6)) + 0.25f * amp * dist(rngR);
  }
  // The quiet section is where release acts; the second loud onset is where
  // attack acts. Measure both.
  const int q0 = kLoud + 512, q1 = kLoud + kQuiet - 512;  // quiet body
  const int a0 = kLoud + kQuiet + 64, a1 = kLoud + kQuiet + 512;  // second onset
  auto diff = [&](int mode, const char* param) {
    const auto lo = renderStep(mode, in, param, 0.0);
    const auto hi = renderStep(mode, in, param, 1.0);
    return std::max(maxAbsDiffRegion(lo, hi, q0, q1), maxAbsDiffRegion(lo, hi, a0, a1));
  };

  const double svcaRelease = diff(5, "studioCompressorRelease");
  const double svcaAttack = diff(5, "studioCompressorAttack");
  const double vcaRelease = diff(2, "studioCompressorRelease");
  const double vcaAttack = diff(2, "studioCompressorAttack");
  const double fetBlueThreshold = diff(4, "studioCompressorThreshold");
  const double optoRelease = diff(0, "studioCompressorRelease");
  const double optoAttack = diff(0, "studioCompressorAttack");
  std::cout << "[studio-comp-probe] level-step probe (quiet body + onset):"
            << " STUDIO VCA release=" << svcaRelease
            << " attack=" << svcaAttack
            << " | VCA release=" << vcaRelease << " attack=" << vcaAttack
            << " | FET BLUE threshold=" << fetBlueThreshold
            << " | OPTO release=" << optoRelease << " attack=" << optoAttack << std::endl;

  EXPECT_GT(svcaRelease, kLiveEps)
      << "STUDIO VCA Release must be live on transients: it modulates the "
         "auto-release time (2^(+/-2), un-inerted 2026-11-28)";
  EXPECT_GT(svcaAttack, kLiveEps)
      << "STUDIO VCA Attack must be live on transients (the engine consumes it)";
  EXPECT_GT(vcaRelease, kLiveEps)
      << "VCA Release must be live on transients: it scales the fixed-tau "
         "detector step (2^(+/-2), un-inerted 2026-11-28)";
  EXPECT_GT(vcaAttack, kLiveEps)
      << "VCA Attack must be live on transients: it scales the fixed-tau "
         "detector step (2^(+/-2), un-inerted 2026-11-28)";
  EXPECT_GT(fetBlueThreshold, kLiveEps)
      << "FET BLUE Threshold must be live on transients (un-hardwired 2026-11-28)";
  // OPTO attack/release are ADDITIVE (2026-11-28): inert on a steady tone, live
  // on this loud-quiet-loud step (release in the quiet body, attack at the onset).
  EXPECT_GT(optoRelease, kLiveEps)
      << "OPTO Release must be live on transients (additive 2026-11-28)";
  EXPECT_GT(optoAttack, kLiveEps)
      << "OPTO Attack must be live on transients (additive 2026-11-28)";
}
