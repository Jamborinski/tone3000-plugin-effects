// StudioReverb "small room still sounds wild" (2nd round) diagnosis.
//
// The 1st-round fix (c6f6189) made the mod knobs persist and re-seed from the
// voice on mode change + restore, and the direct-block test
// (studio_reverb_state_restore_tests.cpp::SmallRoomFactoryModIsCalmVsWild)
// proved the engine renders voice 11 (Small Room) factory mod SILENT
// (LFO tail swing ~4.6e-10). The user still hears a wild wobble. This file
// separates the three remaining suspects:
//
//   1. APP PATH  — does the real chain plumbing (TONE3000Processor ->
//      addEffectBlock -> setBlockParam -> processBlock) deliver the SAME calm
//      mod as the direct block? A param-plumbing gap would show up here as a
//      larger differential swing. The restore path (getStateInformation ->
//      fresh processor -> setStateInformation) is covered too.
//   2. NON-MOD MOVEMENT — with the mod knobs pinned to 0, does the tail still
//      wobble? (mode smear / density jitter / cross-feed are engine config,
//      not the mod knobs). The tail envelope's peak-to-peak + its dominant
//      frequency are measured.
//   3. PARAM VECTOR — the exact engine floats voice 11 receives, for the
//      table-parity diff in the report.
//
// The numbers are PRINTED (the assertions only guard that the render is
// non-trivial), so the same binary can be run with SRVERB_MODESMEAR=0,0 to
// show the wobble dropping out when the mode smear is disabled.

#include "chain_test_helpers.h"
#include "effects/studioreverb/StudioReverb.h"
#include "PresetCalibration.hpp"  // srverb::factoryVoices
#include "ParamTables.hpp"        // srverb::paramDesc / paramIndexForId

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>

#include <cmath>
#include <cstring>
#include <vector>

namespace {

constexpr double kFs = 48000.0;
constexpr int kBlockSize = 4096;

// The block's 0..1 knob value a voice's factory mod_rate/mod_depth maps to
// (the exact ported range math the chain layer re-seeds with).
double voiceMod01(int voice, bool rate) {
  const auto& v = srverb::factoryVoices()[static_cast<size_t>(voice)];
  const srverb::ParamDesc& d =
      srverb::paramDesc(srverb::paramIndexForId(rate ? "mod_rate" : "mod_depth"));
  return srverb::rangeTo01(d, rate ? v.modRate : v.modDepth);
}

// ── Direct-block render (the 1st-round method) ──────────────────────────────

juce::AudioBuffer<float> renderDirect(int voice, double modRate01, double modDepth01,
                                      double decay01 = 0.5) {
  StudioReverb block;
  block.prepare(kFs);
  block.reset();
  StudioReverb::Params p;
  p.mode = voice;
  p.space = 1.0;  // Normal
  p.decay = decay01;
  p.modRate = modRate01;
  p.modDepth = modDepth01;
  block.setParams(p);

  constexpr int kBurst = 24000;          // 0.5 s
  constexpr int kTotal = 76 * kBlockSize;  // 311296 ≈ 6.48 s (burst + tail)
  juce::AudioBuffer<float> out(1, kTotal);
  juce::AudioBuffer<float> buf(1, kBlockSize);
  for (int i = 0; i < kTotal; i += kBlockSize) {
    buf.clear(0, kBlockSize);
    for (int c = 0; c < kBlockSize; ++c) {
      const int t = i + c;
      buf.setSample(0, c, (t < kBurst)
          ? 0.4f * std::sin(2.0 * M_PI * 440.0 * (t / kFs))
          : 0.0f);
    }
    block.process(buf);
    std::memcpy(out.getWritePointer(0) + i, buf.getReadPointer(0),
                (size_t) kBlockSize * sizeof(float));
  }
  return out;
}

// ── App-path render (through the real processor chain) ──────────────────────

// Drives a TONE3000Processor like a host: a 0.5 s 440 Hz burst (both channels)
// + ~6.5 s of silence, capturing channel 0 (the left lane, where the block
// lives). Returns the mono output.
std::vector<float> renderApp(ChainTestProcessor& proc) {
  constexpr int kBurst = 24000;
  constexpr int kTotal = 76 * kBlockSize;
  std::vector<float> out((size_t) kTotal, 0.0f);
  juce::AudioBuffer<float> buf(2, kBlockSize);
  juce::MidiBuffer midi;
  for (int i = 0; i < kTotal; i += kBlockSize) {
    buf.clear();
    for (int c = 0; c < kBlockSize; ++c) {
      const int t = i + c;
      const float v = (t < kBurst) ? 0.4f * std::sin(2.0 * M_PI * 440.0 * (t / kFs)) : 0.0f;
      buf.setSample(0, c, v);
      buf.setSample(1, c, v);
    }
    proc.processBlock(buf, midi);
    for (int c = 0; c < kBlockSize; ++c)
      out[static_cast<size_t>(i + c)] = buf.getSample(0, c);
  }
  return out;
}

// The mod LFO's audible contribution: peak |withLfo - noLfo| over the tail,
// normalised by the tail's own peak. The engine is deterministic, so the
// difference IS the modulation (decay fit and all).
double lfoSwingFrom(const std::vector<float>& withLfo, const std::vector<float>& noLfo,
                    int from = 24000) {
  double diff = 0.0, level = 0.0;
  const int n = static_cast<int>(std::min(withLfo.size(), noLfo.size()));
  for (int i = from; i < n; ++i) {
    diff = std::max(diff, std::abs((double)(withLfo[static_cast<size_t>(i)] -
                                           noLfo[static_cast<size_t>(i)])));
    level = std::max(level, std::abs((double) noLfo[static_cast<size_t>(i)]));
  }
  return level > 1e-9 ? diff / level : 0.0;
}

double tailLevel(const std::vector<float>& x, int from = 24000) {
  double level = 0.0;
  for (int i = from; i < static_cast<int>(x.size()); ++i)
    level = std::max(level, std::abs((double) x[static_cast<size_t>(i)]));
  return level;
}

// Add a StudioReverb block in Small Room; `modDepth` < 0 leaves the voice's
// seeded (factory) mod, >= 0 overrides the depth knob. Returns the block id.
std::string armSmallRoom(ChainTestProcessor& proc, double modDepth) {
  const std::string id = proc.addEffectBlock(EffectKind::StudioReverb, "left", 0);
  EXPECT_FALSE(id.empty());
  EXPECT_TRUE(proc.setBlockParam(id, "studioReverbMode", 11.0));
  if (modDepth >= 0.0)
    EXPECT_TRUE(proc.setBlockParam(id, "studioReverbModDepth", modDepth));
  proc.prepareToPlay(kFs, kBlockSize);
  return id;
}

// ── 1. APP PATH: the chain plumbing delivers the same calm mod ──────────────

TEST(StudioReverbSmallRoomWild, AppPathLfoSwingMatchesDirectBlock) {
  const double mr = voiceMod01(11, true), md = voiceMod01(11, false);
  const auto dWith = renderDirect(11, mr, md);
  const auto dNo = renderDirect(11, mr, 0.0);
  const double direct = lfoSwingFrom(
      std::vector<float>(dWith.getReadPointer(0), dWith.getReadPointer(0) + dWith.getNumSamples()),
      std::vector<float>(dNo.getReadPointer(0), dNo.getReadPointer(0) + dNo.getNumSamples()));

  // App path, factory mod (a mode select seeds it).
  ChainTestProcessor pLfo;
  armSmallRoom(pLfo, -1.0);
  const auto withLfo = renderApp(pLfo);
  // App path, depth pinned to 0.
  ChainTestProcessor pNo;
  armSmallRoom(pNo, 0.0);
  const auto noLfo = renderApp(pNo);
  const double app = lfoSwingFrom(withLfo, noLfo);

  std::cout << "  [app-path] tail level=" << tailLevel(noLfo)
            << "  LFO swing  direct=" << direct << "  app=" << app << std::endl;
  // The app path must be as calm as the direct block (same setParams math) —
  // a param-plumbing gap would inflate `app` well above the ~1e-9 direct value.
  EXPECT_GT(tailLevel(noLfo), 1e-4) << "app-path render is silent (block not live)";
  EXPECT_LT(app, 1e-3) << "app-path LFO swing is WILD (mod not reaching the engine)";
  EXPECT_NEAR(app, direct, 1e-4) << "app path diverges from the direct block";
}

// 1b. RESTORE PATH: a saved Small Room restores to the calm factory mod.
TEST(StudioReverbSmallRoomWild, RestorePathLfoSwingIsCalm) {
  ChainTestProcessor in;
  const std::string id = armSmallRoom(in, -1.0);

  juce::MemoryBlock blob;
  in.getStateInformation(blob);

  ChainTestProcessor out;
  out.setPlayConfigDetails(1, 1, kFs, kBlockSize);
  out.prepareToPlay(kFs, kBlockSize);
  out.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
  const auto withLfo = renderApp(out);

  // Fresh processor, restore, then pin depth to 0 for the differential.
  ChainTestProcessor out2;
  out2.setPlayConfigDetails(1, 1, kFs, kBlockSize);
  out2.prepareToPlay(kFs, kBlockSize);
  out2.setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
  // The restored Small Room block id: the chain-state item whose params carry
  // studioReverbMode == 11.
  std::string rid;
  const juce::var state = out2.getChainState(-1);
  for (int i = 0; i < state["chain"].size(); ++i) {
    const auto item = state["chain"][i];
    juce::var p = item["params"];
    if (p.isObject() && p.getDynamicObject()->hasProperty("studioReverbMode") &&
        static_cast<double>(p["studioReverbMode"]) == 11.0)
      rid = item["blockId"].toString().toStdString();
  }
  EXPECT_FALSE(rid.empty()) << "could not find the restored Small Room block";
  if (!rid.empty())
    EXPECT_TRUE(out2.setBlockParam(rid, "studioReverbModDepth", 0.0));
  const auto noLfo = renderApp(out2);

  const double restore = lfoSwingFrom(withLfo, noLfo);
  std::cout << "  [restore-path] tail level=" << tailLevel(noLfo)
            << "  LFO swing=" << restore << std::endl;
  EXPECT_GT(tailLevel(noLfo), 1e-4) << "restore-path render is silent";
  EXPECT_LT(restore, 1e-3) << "restore-path LFO swing is WILD (stale mod survived a load)";
}

// ── 2. NON-MOD MOVEMENT: the tail wobble with the mod knobs at 0 ────────────

// The slow amplitude wobble of a tail segment: rectify + ~20 Hz low-pass to
// strip the 440 Hz ripple, then peak-to-peak over the mean, and the dominant
// frequency of the mean-removed envelope (FFT). `from`/`to` are sample offsets
// into the render (the burst ends at 24000).
// Goertzel: the magnitude of the `freq` Hz component of x[from, from+win). 
// A single-complex-exponential filter; exact at any (non-integer) frequency.
double goertzelMag(const std::vector<float>& x, int from, int win, double freq) {
  const double w = 2.0 * M_PI * freq / kFs;
  const double c = 2.0 * std::cos(w);
  double s0 = 0.0, s1 = 0.0, s2 = 0.0;
  const int n = std::min(static_cast<int>(x.size()), from + win) - from;
  for (int i = 0; i < n; ++i)
    s0 = (double) x[static_cast<size_t>(from + i)] + c * s1 - s2, s2 = s1, s1 = s0;
  return std::hypot(s1 - s2 * std::cos(w), s2 * std::sin(w)) / n;
}

struct Wobble {
  double depth = 0.0;    // (max - min) / mean of the slow envelope
  double ptp = 0.0;      // max - min (absolute)
  double freqHz = 0.0;   // dominant 0.5-10 Hz component
  double mag = 0.0;      // that component's magnitude
};

Wobble measureWobble(const std::vector<float>& x, int from, int to) {
  const int n = std::min(static_cast<int>(x.size()), to) - from;
  if (n <= 256) return {};
  // 1) Amplitude envelope: rectify + ~20 Hz low-pass to strip the 440 Hz ripple,
  //    leaving the sub-10 Hz wobble riding on the exponential decay.
  const float alpha = 1.0f - std::exp(-2.0 * M_PI * 20.0 / kFs);
  std::vector<double> env((size_t) n);
  float lp = 0.0f;
  for (int i = 0; i < n; ++i) {
    lp += alpha * (std::abs(x[static_cast<size_t>(from + i)]) - lp);
    env[static_cast<size_t>(i)] = lp > 1e-9 ? std::log((double) lp) : -30.0;
  }
  // 2) Detrend the log-envelope: the decay is a straight line in log-space, so
  //    subtract a least-squares linear fit. The residual is the wobble on top
  //    of the decay (the mode-smear amplitude swing, in natural log units).
  double sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0;
  for (int i = 0; i < n; ++i) {
    const double v = env[static_cast<size_t>(i)];
    sx += i; sy += v; sxx += (double) i * i; sxy += (double) i * v;
  }
  const double denom = (double) n * sxx - sx * sx;
  const double slope = denom != 0.0 ? (n * sxy - sx * sy) / denom : 0.0;
  const double intercept = (sy - slope * sx) / n;
  std::vector<double> resid((size_t) n);
  double mn = 1e30, mx = -1e30, sum = 0.0;
  for (int i = 0; i < n; ++i) {
    resid[static_cast<size_t>(i)] = env[static_cast<size_t>(i)] - (intercept + slope * i);
    mn = std::min(mn, resid[static_cast<size_t>(i)]);
    mx = std::max(mx, resid[static_cast<size_t>(i)]);
    sum += resid[static_cast<size_t>(i)];
  }
  const double mean = sum / n;
  // 3) Dominant 0.5-10 Hz component of the detrended residual.
  const double binHz = kFs / n;
  double bestMag = 0.0;
  double bestFreq = 0.0;
  for (int b = 1; b * binHz <= 10.0; ++b) {
    const double f = b * binHz;
    if (f < 0.5) continue;
    double re = 0.0, im = 0.0;
    const double w = 2.0 * M_PI * f / kFs;
    for (int i = 0; i < n; ++i) {
      const double v = resid[static_cast<size_t>(i)] - mean;
      re += v * std::cos(w * i);
      im -= v * std::sin(w * i);
    }
    const double mag = std::hypot(re, im) / n;
    if (mag > bestMag) { bestMag = mag; bestFreq = f; }
  }
  // depth: half the peak-to-peak of the detrended log-envelope (natural-log
  // units; ~0.1 => a +/- ~10 % level swing). freq: the wobble's rate.
  return { 0.5 * (mx - mn), 0.5 * (mx - mn), bestFreq, bestMag };
}

TEST(StudioReverbSmallRoomWild, NonModTailWobbleAtModZero) {
  // Voice 11, modRate=0 AND modDepth=0: whatever wobble remains is NON-mod
  // (mode smear / density jitter / cross-feed — engine config, not the knobs).
  // The default decay01=0.5 gives a long (Normal-space ~6 s) tail.
  //
  // Product decision: voice 11's mode smear is intentionally disabled (depth 0),
  // so the tail must be calm — no 2.5 Hz sideband spread. The sideband/carrier
  // ratio should sit at the ~0.7 baseline (measured: smear ON 2.490 vs OFF 0.702).
  const auto sigBuf = renderDirect(11, 0.0, 0.0);
  const auto sig = std::vector<float>(sigBuf.getReadPointer(0),
                                      sigBuf.getReadPointer(0) + sigBuf.getNumSamples());
  const double level = tailLevel(sig);
  std::cout << "  [non-mod] tail level=" << level << std::endl;

  // The mode smear (when active) is a 2.5 Hz delay wander; on a 440 Hz tone tail it
  // spreads the carrier into sidebands (440 +/- 2.5 Hz, and higher orders). Measure
  // how much of the settled tail's energy sits OUTSIDE the 440 Hz carrier: a calm
  // (unmodulated) tail is almost all carrier (ratio ~0.7), a modulated one leaks
  // energy into the sidebands (ratio ~2.5). Goertzel at 440 Hz + the 1st-order
  // sidebands over a 0.5 s settled window (0.5-1.0 s, where the level is stable).
  const int from = 24000, win = 24000;  // 0.5 s - 1.0 s
  const double c440 = goertzelMag(sig, from, win, 440.0);
  const double cLo = goertzelMag(sig, from, win, 437.5);  // 440 - 2.5
  const double cHi = goertzelMag(sig, from, win, 442.5); // 440 + 2.5
  double energy = 0.0;
  for (int i = from; i < from + win; ++i) energy += (double) sig[static_cast<size_t>(i)] * sig[static_cast<size_t>(i)];
  const double sidebandRatio = (cLo + cHi) / (c440 > 1e-12 ? c440 : 1e-12);
  std::cout << "  [non-mod] 440Hz carrier mag=" << c440
            << "  sidebands(437.5/442.5)=" << cLo << "/" << cHi
            << "  sideband/carrier=" << sidebandRatio << std::endl;

  // Slow amplitude wobble: the detrended log-envelope, for the record.
  const Wobble w = measureWobble(sig, 24000, 192000);  // 0.5 s - 4.0 s
  std::cout << "  [non-mod] env wobble(0.5-4s): half-pp(log)=" << w.depth
            << "  dom freq=" << w.freqHz << " Hz" << std::endl;

  EXPECT_GT(level, 1e-4) << "render is silent";
  // Mode smear is disabled for voice 11 (calm-room product decision): the
  // sideband/carrier ratio must be at the ~0.7 unmodulated baseline, not the
  // ~2.5 value the active smear produced. Threshold 1.0 cleanly separates.
  EXPECT_LT(sidebandRatio, 1.0)
      << "tail wobble present: sideband/carrier=" << sidebandRatio
      << " (expected ~0.7 with smear disabled)";
}

// ── 3. PARAM VECTOR: the exact engine floats voice 11 receives ──────────────

TEST(StudioReverbSmallRoomWild, EngineParamVectorVoice11) {
  StudioReverb block;
  block.prepare(kFs);
  block.reset();
  StudioReverb::Params p;
  p.mode = 11;
  p.space = 1.0;
  p.modRate = voiceMod01(11, true);
  p.modDepth = voiceMod01(11, false);
  block.setParams(p);

  const char* ids[] = {"algorithm", "decay", "size", "mod_depth", "mod_rate",
                       "damping", "crossover", "high_crossover", "bass_mult", "mid_mult",
                       "diffusion", "predelay", "er_level", "er_size", "lo_cut", "hi_cut",
                       "hi_cut_shelf_db", "width", "gain_trim", "saturation", "hi_mid_mult"};
  std::cout << "  [params] voice 11 engine param vector (direct block):" << std::endl;
  for (const char* id : ids) {
    const int idx = srverb::paramIndexForId(id);
    std::cout << "    " << id << " = " << block.engineParam(idx) << std::endl;
  }
  // The mod floats the engine receives for the voice's factory row. mod_depth
  // is snapped to the 0.001 param interval (0.00430 -> 0.004); mod_rate is exact.
  EXPECT_NEAR(block.engineParam(srverb::paramIndexForId("mod_rate")), 0.23945f, 1e-3f);
  EXPECT_NEAR(block.engineParam(srverb::paramIndexForId("mod_depth")), 0.004f, 1e-4f);
}

}  // namespace
