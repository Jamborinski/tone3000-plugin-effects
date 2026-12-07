// StudioDelay EMPIRICAL audit probe (mode distinctness + knob-liveness matrix).
//
// Question under audit: do the 20 StudioDelay modes actually sound different,
// and which knobs do anything in which mode? Everything here is MEASURED
// against the real engine (plugin/include/effects/studio_delay/StudioDelay.h,
// compiled straight from the plugin tree) with deterministic, identically
// seeded input:
//
//   (1) ModeDistinctness: the same fixed white-noise drive (identical seed,
//       identical stereo content) is rendered through every mode at identical
//       params, in two scenarios (A: engine defaults; B: mod=0.5, density=1,
//       the modulation-active config). Pairwise normalized RMS difference
//       nrmsd(a,b) = ||a-b|| / (||a|| + ||b||) over both channels forms a
//       20x20 matrix; the smallest pairs are the modes that "don't change
//       much".
//
//   (2) KnobLivenessMatrix: for every mode x every continuous Params knob,
//       the knob is swept to both domain ends with everything else at engine
//       defaults, and the render delta vs the default render is measured
//       (maxdiff + relRms = rmsDelta / rmsBase). Knobs gated by other params
//       at their defaults (diffSize needs density > 0, modRate needs mod > 0)
//       are ALSO measured with their gating param set (the "ctx" column), so
//       an INERT-at-defaults cell can be told apart from a truly dead knob.
//       Discrete knobs (style 1..4, taps A-D, dcBlock) get their own rows.
//
// Classification thresholds (chosen for this probe, printed with the table):
//   INERT    bit-identical output (maxdiff == 0)
//   WEAK     relRms <  0.02  (-34 dB vs the default render)
//   MARGINAL relRms <  0.10  (-20 dB)
//   LIVE     relRms >= 0.10
//
// Diagnostic harness: table printers + the Wave 1 pairwise-distinctness
// GATE (every pair nrmsd >= 0.05 in both scenarios, asserted) --
// BENCHMARK tier, see script/test-dsp.sh.
//
// The Wave-4 verification wave (spec spc-1796586735194-79967) added the
// ear-collapse follow-ups below -- the user's ears caught five identity
// collapses the numeric floor missed (Pitch/Lush at Mod=0, Grain Waver vs
// BBD Squash, Crystal, Bloom), so a numeric pass is treated as NECESSARY
// BUT NOT SUFFICIENT and the harness now also surfaces perceptual weakness:
//
//   (4) BrightStimulusModeMatrix: the full 20x20 defaults matrix on ONE
//       bright, transient-rich stimulus (the same pluck train the ear gallery
//       renders) -- the white-noise drive of (1) is broadband but not
//       transient-rich.
//   (5) ExtremeSustainedMatrix: the stress layer {Mod=0, Ducking=0,
//       feedback=0.1, looped sustained-tone drive} -- the regime all five
//       ear-failures lived in -- with the documented perceptual-plausibility
//       rule for envelope-driven modes.
//   (6) EarGalleryWavs: the headless ear-check gallery dumper -- 20 mode
//       WAVs at engine defaults + the three context renders, written under
//       dist-win/earcheck/wave4-modes/ (the /earcheck/ precedent; the LAN
//       static server picks new files up automatically; the listener is never
//       touched).
//
// The Wave-6 rebuild (compressor-character voices: 4 HiFi->FET, 11
// Sheen->Opto, 18 Opto->Opto Tape) added:
//
//   (7) Wave6MusicalMatrix: the 190-pair defaults matrix on the musical
//       chords stimulus (the Wave-5 generator, 6.5 s) -- the program floor
//       0.05 + the Digital-family floor 0.15 + the new-neighbour focus
//       chain printout.
//   (8) Wave6GalleryWavs: the three rebuilt voices' gallery re-render
//       (defaults + sustained-440 context) under dist-win/earcheck/
//       wave6-modes/.
//
// The strength pass (the ear-check: the FET and optical voices "could be
// stronger", the optical voices given distinct colour) added:
//
//   (9) CompressorStrengthGalleryWavs: the same six files re-rendered on the
//       STRENGTHENED engines under dist-win/earcheck/compressor-strength/ --
//       a NEW directory; wave6-modes/ is never overwritten (the user A/Bs
//       old vs new).

#include "StudioDelay.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr double kSr = 48000.0;
constexpr int kBlock = 4800;  // 96000 / 4800 = 20 blocks
constexpr double kSeconds = 2.0;
constexpr int kNumSamples = static_cast<int>(kSr * kSeconds);

// Classification thresholds (see the header comment).
constexpr double kWeakRel = 0.02;
constexpr double kMarginalRel = 0.10;

using Stereo = std::array<std::vector<float>, 2>;

// Deterministic white-noise drive, IDENTICAL seed for every render so the
// only variable between renders is the parameter under test.
std::vector<float> auditNoise() {
  std::vector<float> noise(static_cast<size_t>(kNumSamples));
  std::mt19937 rng(20260101u);
  std::uniform_real_distribution<float> d(-0.3f, 0.3f);
  for (auto& x : noise) x = d(rng);
  return noise;
}

// Render `stim` (mono, fed identically to both channels -- the probe's stereo
// convention) through the engine in kBlock-sized blocks. process() replaces
// dry with wet, so the output is the WET render; any stimulus length works
// (the last block is partial).
Stereo renderStim(const StudioDelay::Params& p, const std::vector<float>& stim) {
  StudioDelay eng;
  eng.prepare(kSr);
  eng.setParams(p);
  eng.reset();
  const int n = static_cast<int>(stim.size());
  Stereo out;
  out[0].reserve(static_cast<size_t>(n));
  out[1].reserve(static_cast<size_t>(n));
  for (int s = 0; s < n; s += kBlock) {
    const int len = std::min(kBlock, n - s);
    juce::AudioBuffer<float> buf(2, len);
    for (int c = 0; c < 2; ++c)
      for (int i = 0; i < len; ++i)
        buf.setSample(c, i, stim[static_cast<size_t>(s) + static_cast<size_t>(i)]);
    eng.process(buf);
    for (int c = 0; c < 2; ++c)
      for (int i = 0; i < len; ++i)
        out[static_cast<size_t>(c)].push_back(buf.getSample(c, i));
  }
  return out;
}

// Render `p`'s wet output (process() replaces dry with wet) over kSeconds.
Stereo renderWet(const StudioDelay::Params& p) {
  return renderStim(p, auditNoise());
}

double rmsOf(const Stereo& s) {
  double sq = 0.0;
  size_t n = 0;
  for (const auto& ch : s) {
    for (float v : ch) sq += static_cast<double>(v) * v;
    n += ch.size();
  }
  return n ? std::sqrt(sq / static_cast<double>(n)) : 0.0;
}

struct Delta {
  double maxDiff = 0.0;   // max |a - b| over both channels
  double rmsDelta = 0.0;  // RMS of the difference signal
  double relRms = 0.0;    // rmsDelta / rms(ref)
};

Delta deltaOf(const Stereo& ref, const Stereo& cand) {
  Delta d;
  double sq = 0.0;
  for (size_t c = 0; c < 2; ++c)
    for (size_t i = 0; i < ref[c].size(); ++i) {
      const double diff = static_cast<double>(cand[c][i]) - ref[c][i];
      d.maxDiff = std::max(d.maxDiff, std::fabs(diff));
      sq += diff * diff;
    }
  d.rmsDelta = std::sqrt(sq / (2.0 * kNumSamples));
  const double refRms = rmsOf(ref);
  d.relRms = d.rmsDelta / (refRms + 1e-12);
  return d;
}

// nrmsd for the mode-distinctness matrix: ||a-b|| / (||a|| + ||b||).
double nrmsd(const Stereo& a, const Stereo& b) {
  double diffSq = 0.0, aSq = 0.0, bSq = 0.0;
  for (size_t c = 0; c < 2; ++c)
    for (size_t i = 0; i < a[c].size(); ++i) {
      const double d = static_cast<double>(a[c][i]) - b[c][i];
      diffSq += d * d;
      aSq += static_cast<double>(a[c][i]) * a[c][i];
      bSq += static_cast<double>(b[c][i]) * b[c][i];
    }
  const double denom = std::sqrt(aSq) + std::sqrt(bSq);
  return denom > 1e-12 ? std::sqrt(diffSq) / denom : 0.0;
}

const char* classify(const Delta& d) {
  if (d.maxDiff == 0.0) return "INERT";
  if (d.relRms < kWeakRel) return "WEAK";
  if (d.relRms < kMarginalRel) return "MARG";
  return "LIVE";
}

// ---------------------------------------------------------------------------
// Knob table: name, domain [lo, hi], value setter, and the gating context
// (params that must be non-default for the knob to be measurable, applied to
// BOTH the baseline and the swept render so the ctx column isolates the knob).
// ---------------------------------------------------------------------------
struct Knob {
  const char* name;
  double lo, hi;
  std::function<void(StudioDelay::Params&, double)> set;
  std::vector<std::pair<const char*, double>> ctx;
};

const std::vector<Knob>& knobTable() {
  static const std::vector<Knob> t = {
      {"timeMs", StudioDelay::kMinTimeMs, StudioDelay::kKnobMaxTimeMs,
       [](StudioDelay::Params& p, double v) { p.timeMs = v; }, {}},
      {"feedback", StudioDelay::kMinFeedback, StudioDelay::kMaxFeedback,
       [](StudioDelay::Params& p, double v) { p.feedback = v; }, {}},
      {"tone", StudioDelay::kMinTone, StudioDelay::kMaxTone,
       [](StudioDelay::Params& p, double v) { p.tone = v; }, {}},
      {"spread", StudioDelay::kMinSpread, StudioDelay::kMaxSpread,
       [](StudioDelay::Params& p, double v) { p.spread = v; }, {}},
      {"mod", StudioDelay::kMinMod, StudioDelay::kMaxMod,
       [](StudioDelay::Params& p, double v) { p.mod = v; }, {}},
      {"modRate", 0.0, 1.0,
       [](StudioDelay::Params& p, double v) { p.modRate = v; },
       {{"mod", 0.5}}},  // modDepth = k * mod (:427): the rate multiplies silence at mod = 0
      {"density", StudioDelay::kMinDensity, StudioDelay::kMaxDensity,
       [](StudioDelay::Params& p, double v) { p.density = v; }, {}},
      {"ducking", StudioDelay::kMinDucking, StudioDelay::kMaxDucking,
       [](StudioDelay::Params& p, double v) { p.ducking = v; }, {}},
      {"eqLow", StudioDelay::kMinEqLow, StudioDelay::kMaxEqLow,
       [](StudioDelay::Params& p, double v) { p.eqLow = v; }, {}},
      {"diffSize", StudioDelay::kMinDiffSize, StudioDelay::kMaxDiffSize,
       [](StudioDelay::Params& p, double v) { p.diffSize = v; },
       {{"density", 2.0}}},  // the allpass ladder only runs when diffusionOn_ (density > 0)
      {"colorDrive", StudioDelay::kMinColorDrive, StudioDelay::kMaxColorDrive,
       [](StudioDelay::Params& p, double v) { p.colorDrive = v; }, {}},
      {"colorAge", StudioDelay::kMinColorAge, StudioDelay::kMaxColorAge,
       [](StudioDelay::Params& p, double v) { p.colorAge = v; }, {}},
  };
  return t;
}

// Apply a ctx entry by name (all ctx entries in this probe name Params fields).
void applyCtx(StudioDelay::Params& p, const char* name, double v) {
  if (std::strcmp(name, "mod") == 0) p.mod = v;
  else if (std::strcmp(name, "density") == 0) p.density = v;
}

// ---------------------------------------------------------------------------
// Wave-4 verification-wave stimuli (spec spc-1796586735194-79967).
// ---------------------------------------------------------------------------

// The representative bright, transient-rich drive: a pluck train on a 373 ms
// grid (incommensurate with the 300 ms default tap, so echoes never lock to
// the pluck rhythm). Each pluck = a 12-harmonic 1/k stack (bright to ~5 kHz
// at the 440 Hz fundamental) with a 1 ms attack and an 180 ms exponential
// decay; every onset carries a 3 ms half-Hann seeded noise click so the
// transient-sensitive signatures (grain hold, quantise, saturation, the
// crystal peak) are exercised. Deterministic (fixed seed), identical for
// every mode -- shared by the defaults matrix, the extreme layer and the ear
// gallery.
std::vector<float> brightPluckTrain(double seconds, unsigned seed = 20260101u) {
  const int n = static_cast<int>(kSr * seconds);
  std::vector<float> x(static_cast<size_t>(n), 0.0f);
  std::mt19937 rng(seed);
  std::uniform_real_distribution<float> d(-1.0f, 1.0f);
  static const double kF[4] = {220.0, 277.18, 329.63, 440.0};  // A3 C#4 E4 A4
  const double spacing = 0.373;
  int idx = 0;
  for (double t0 = 0.03; t0 + 0.30 < seconds; t0 += spacing, ++idx) {
    const double f = kF[idx % 4];
    const int start = static_cast<int>(t0 * kSr);
    const int ring = std::min(n - start, static_cast<int>(0.5 * kSr));
    for (int i = 0; i < ring; ++i) {
      const double t = static_cast<double>(i) / kSr;
      const double attack = std::min(1.0, t / 0.001);
      const double env = attack * std::exp(-t / 0.18);
      double s = 0.0;
      for (int k = 1; k <= 12; ++k)
        s += std::sin(2.0 * M_PI * f * k * t) / k;
      x[static_cast<size_t>(start) + static_cast<size_t>(i)] +=
          static_cast<float>(0.4 * env * s);
    }
    const int clickLen = static_cast<int>(0.003 * kSr);
    for (int i = 0; i < clickLen && start + i < n; ++i)
      x[static_cast<size_t>(start) + static_cast<size_t>(i)] +=
          0.2f * d(rng) * static_cast<float>(std::sin(M_PI * i / clickLen));
  }
  return x;
}

// Wave-6 helper: a TWIN of the test file's makeMusicalChords (the Wave-5
// generator -- test/src/studio_delay_tests.cpp; same seed 7, same 6.5 s
// protocol as the Wave-5 report's 190-pair sweep and the default-tier pin
// DigitalFamilyDistinctOnMusicalMaterial): strummed Am-F-C-G chords, one
// chord per 2 s, notes staggered 35 ms (a real strum), each note a 1/k
// harmonic stack (k<=8) x two voices detuned +/-0.15% (a plucked string's
// chorus), 8 ms attack, 1.6 s exponential decay (chords ring INTO the next).
// The probe and the default-tier pins measure the SAME material.
std::vector<float> makeMusicalChords(double seconds, unsigned seed = 7u) {
  const int n = static_cast<int>(kSr * seconds);
  std::vector<float> x(static_cast<size_t>(n), 0.0f);
  std::mt19937 rng(seed);
  std::uniform_real_distribution<float> u(-1.0f, 1.0f);
  static const double kChords[4][4] = {
      {220.00, 261.63, 329.63, 440.00},   // Am
      {174.61, 220.00, 261.63, 349.23},   // F
      {196.00, 261.63, 329.63, 392.00},   // C
      {196.00, 246.94, 293.66, 392.00}};  // G
  const double chordPeriod = 2.0, strum = 0.035;
  for (double t0 = 0.05; t0 < seconds; t0 += chordPeriod) {
    const int ci = static_cast<int>(std::lround(t0 / chordPeriod)) % 4;
    for (int note = 0; note < 4; ++note) {
      const double f = kChords[ci][note];
      const int start = static_cast<int>((t0 + note * strum) * kSr);
      const int ring = std::min(n - start, static_cast<int>(1.8 * kSr));
      const float det = 0.0015f * u(rng);  // +/-0.15% voice detune
      for (int i = 0; i < ring; ++i) {
        const double t = static_cast<double>(i) / kSr;
        const double env = std::min(1.0, t / 0.008) * std::exp(-t / 1.6);
        double s = 0.0;
        for (int k = 1; k <= 8; ++k) s += std::sin(2.0 * M_PI * f * k * t) / k;
        double s2 = 0.0;
        for (int k = 1; k <= 8; ++k)
          s2 += std::sin(2.0 * M_PI * f * (1.0 + det) * k * t) / k;
        x[static_cast<size_t>(start) + static_cast<size_t>(i)] +=
            static_cast<float>(0.11 * env * (s + s2));
      }
    }
  }
  return x;
}

// The extreme-layer drive: a LOOPED SUSTAINED-TONE phrase (the brief's
// "sustained-tone + looped stimulus") -- an A-major arpeggio (440 / 554.37 /
// 659.25 / 880 Hz), each note a sustained tone with 15 ms raised-cosine
// edges, looping for the render length. `harmonics` shapes each note's
// spectrum as a 1/h stack (normalised so the note amplitude is constant):
// 1 = a pure sine -- the DEGENERATE stress case, because the modes whose
// identities are HF/transient/loop-colouration (Shiny Tape's gloss + 2.5k
// peak + bias leak, BBD's grain + chip noise, Wave-6 Opto's optical squeeze
// converging to a steady gain, Analog's saturation-on-peaks) have nothing
// in-band to act on; >1 = the
// faithful sustained material (real sustained tones -- pads/leads/vocals --
// always carry harmonics; h<=6 stays bright but not percussive).
std::vector<float> loopedSustainedArp(double seconds, int harmonics) {
  const int n = static_cast<int>(kSr * seconds);
  std::vector<float> x(static_cast<size_t>(n), 0.0f);
  static const double kF[4] = {440.0, 554.37, 659.25, 880.0};  // A5 C#6 E6 A6
  const int noteLen = static_cast<int>(0.45 * kSr);
  const int edge = static_cast<int>(0.015 * kSr);
  double norm = 0.0;
  for (int h = 1; h <= harmonics; ++h) norm += 1.0 / h;
  for (int i = 0; i < n; ++i) {
    const int note = (i / noteLen) % 4;
    const int pos = i % noteLen;
    double env = 1.0;
    if (pos < edge)
      env = 0.5 - 0.5 * std::cos(M_PI * pos / edge);
    else if (pos >= noteLen - edge)
      env = 0.5 - 0.5 * std::cos(M_PI * (noteLen - pos) / edge);
    double s = 0.0;
    for (int h = 1; h <= harmonics; ++h)
      s += std::sin(2.0 * M_PI * kF[note] * h * static_cast<double>(i) / kSr) /
           h;
    x[static_cast<size_t>(i)] = static_cast<float>(0.4 * env * s / norm);
  }
  return x;
}

// The context-WAV material ("sustained 440 Hz + loop", the Wave-4 Bloom
// flagship-fix case): a pure 440 Hz sine with 100 ms raised-cosine fades at
// both ends so the file edges are click-free; the mode's default feedback
// recirculates it ("+ loop").
std::vector<float> sustained440(double seconds) {
  const int n = static_cast<int>(kSr * seconds);
  std::vector<float> x(static_cast<size_t>(n), 0.0f);
  const int fade = static_cast<int>(0.1 * kSr);
  for (int i = 0; i < n; ++i) {
    double env = 1.0;
    if (i < fade)
      env = 0.5 - 0.5 * std::cos(M_PI * i / fade);
    else if (i >= n - fade)
      env = 0.5 - 0.5 * std::cos(M_PI * (n - i) / fade);
    x[static_cast<size_t>(i)] = static_cast<float>(
        0.4 * env * std::sin(2.0 * M_PI * 440.0 * static_cast<double>(i) / kSr));
  }
  return x;
}

// Envelope-driven signature modes for the extreme layer's plausibility rule:
// their signature gain is a function of the signal ENVELOPE and converges
// toward a steady-state value on sustained material -- 4 FET (Wave-6: the
// fast/slow detector pair, program-dependent GR), 6 BBD Squash (NE570
// pump), 7 Bloom (reverse-envelope swell), 11 Opto (Wave-6: the same LED/
// cell detector as 18), 13 Lush (compander), 18 Opto Tape (detector GR over
// a tape transport), 19 Trance Gate (side-chain gate).
bool envelopeDriven(int mode) {
  return mode == 4 || mode == 6 || mode == 7 || mode == 11 || mode == 13 ||
         mode == 18 || mode == 19;
}

// Full 20x20 pairwise nrmsd matrix (the ModeDistinctness metric) + the table
// printer shared by the verification-wave matrix tests (same format as the
// ModeDistinctness table: rms column, MIN pair, 10 least, 5 most).
std::vector<std::vector<double>> pairMatrixOf(const std::vector<Stereo>& renders) {
  std::vector<std::vector<double>> dist(
      StudioDelay::kNumModes, std::vector<double>(StudioDelay::kNumModes, 0.0));
  for (int a = 0; a < StudioDelay::kNumModes; ++a)
    for (int b = a + 1; b < StudioDelay::kNumModes; ++b)
      dist[a][b] = dist[b][a] = nrmsd(renders[a], renders[b]);
  return dist;
}

void printPairMatrix(const std::vector<Stereo>& renders,
                     const std::vector<std::vector<double>>& dist,
                     const char* tag) {
  std::printf("\n=== StudioDelay mode distinctness, %s ===\n", tag);
  std::printf("%-11s", "mode");
  for (int m = 0; m < StudioDelay::kNumModes; ++m)
    std::printf(" %5s", StudioDelay::modeName(m));
  std::printf("   | rms\n");
  for (int a = 0; a < StudioDelay::kNumModes; ++a) {
    std::printf("%-11s", StudioDelay::modeName(a));
    for (int b = 0; b < StudioDelay::kNumModes; ++b)
      std::printf(a == b ? "     ." : " %5.3f", dist[a][b]);
    std::printf("   | %6.4f\n", rmsOf(renders[a]));
  }
  double minPair = 1.0;
  int minA = 0, minB = 0;
  std::vector<std::pair<double, std::pair<int, int>>> pairs;
  for (int a = 0; a < StudioDelay::kNumModes; ++a)
    for (int b = a + 1; b < StudioDelay::kNumModes; ++b) {
      pairs.push_back({dist[a][b], {a, b}});
      if (dist[a][b] < minPair) { minPair = dist[a][b]; minA = a; minB = b; }
    }
  std::printf("-- MIN pair (gate 0.05): %s <-> %s  nrmsd %.4f --\n",
              StudioDelay::modeName(minA), StudioDelay::modeName(minB), minPair);
  std::sort(pairs.begin(), pairs.end(),
            [](auto& x, auto& y) { return x.first < y.first; });
  std::printf("\n-- 10 LEAST-distinct mode pairs (smallest nrmsd) --\n");
  for (int i = 0; i < 10; ++i)
    std::printf("  nrmsd %6.4f  %s <-> %s\n", pairs[i].first,
                StudioDelay::modeName(pairs[i].second.first),
                StudioDelay::modeName(pairs[i].second.second));
  std::printf("\n-- 5 MOST-distinct mode pairs --\n");
  for (int i = static_cast<int>(pairs.size()) - 1;
       i >= static_cast<int>(pairs.size()) - 5; --i)
    std::printf("  nrmsd %6.4f  %s <-> %s\n", pairs[i].first,
                StudioDelay::modeName(pairs[i].second.first),
                StudioDelay::modeName(pairs[i].second.second));
}

// ---------------------------------------------------------------------------
// Ear-gallery helpers (the EarGalleryWavs dumper).
// ---------------------------------------------------------------------------

// "NN-mode-name.wav" -- the CURRENT display names, lower-cased and
// hyphenated (03-grain-waver.wav, 06-bbd-squash.wav, 19-trance-gate.wav).
std::string galleryFileName(int m) {
  std::string name = StudioDelay::modeName(m);
  for (char& c : name) {
    if (c == ' ')
      c = '-';
    else
      c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  char prefix[8];
  std::snprintf(prefix, sizeof prefix, "%02d-", m);
  return std::string(prefix) + name + ".wav";
}

// Peak-normalise both channels to the target peak (-3 dBFS = 0.708).
double peakNormalize(Stereo& s, double target) {
  double peak = 0.0;
  for (const auto& ch : s)
    for (float v : ch) peak = std::max(peak, std::fabs(static_cast<double>(v)));
  if (peak > 1e-9) {
    const double g = target / peak;
    for (auto& ch : s)
      for (auto& v : ch) v = static_cast<float>(v * g);
  }
  return peak;
}

// One gallery file: [0, intro) = the dry source; a 20 ms raised-cosine
// crossfade centred on the intro end; [intro, end) = the engine's wet render
// (process() replaces dry with wet -- the echo train IS the effect). The wet
// render sees the stimulus from t=0, so the dry intro's echoes are present in
// the effect section (continuity, not a cold start), and the crossfade keeps
// the handoff click-free.
Stereo assembleGalleryFile(const std::vector<float>& dry, const Stereo& wet) {
  const int intro = static_cast<int>(1.0 * kSr);
  const int xf = static_cast<int>(0.010 * kSr);  // 10 ms each side of the mark
  const size_t n = wet[0].size();
  Stereo out;
  out[0].resize(n);
  out[1].resize(n);
  for (size_t i = 0; i < n; ++i) {
    const int ii = static_cast<int>(i);
    double g = 1.0;  // dry fraction
    if (ii >= intro + xf)
      g = 0.0;
    else if (ii >= intro - xf) {
      const double t = (ii - (intro - xf)) / (2.0 * xf);
      g = 0.5 * (1.0 + std::cos(M_PI * t));
    }
    for (int c = 0; c < 2; ++c)
      out[static_cast<size_t>(c)][i] =
          static_cast<float>(g * dry[i] +
                             (1.0 - g) * wet[static_cast<size_t>(c)][i]);
  }
  peakNormalize(out, 0.708);  // -3 dBFS
  return out;
}

// 16-bit PCM stereo WAV (the house pattern -- rack_reverb_tests.cpp
// writeMonoWav: this JUCE build's writer TAKES OWNERSHIP of the stream;
// 16-bit keeps the files readable by Python's stdlib `wave` and every player).
bool writeStereoWav16(const juce::File& path, const Stereo& s) {
  path.deleteFile();
  juce::WavAudioFormat fmt;
  auto stream = path.createOutputStream();
  if (stream == nullptr)
    return false;
  auto base = std::unique_ptr<juce::OutputStream>(stream.release());
  juce::AudioFormatWriterOptions opts;
  opts = opts.withSampleRate(kSr).withNumChannels(2).withBitsPerSample(16);
  if (auto writer = fmt.createWriterFor(base, opts); writer != nullptr) {
    const int n = static_cast<int>(s[0].size());
    juce::AudioBuffer<float> buf(2, n);
    for (int i = 0; i < n; ++i) {
      buf.setSample(0, i, s[0][static_cast<size_t>(i)]);
      buf.setSample(1, i, s[1][static_cast<size_t>(i)]);
    }
    writer->writeFromAudioSampleBuffer(buf, 0, n);
    return true;
  }
  return false;
}

}  // namespace

namespace StudioDelayAuditProbe {

// ---------------------------------------------------------------------------
// (1) Mode distinctness: 20x20 pairwise nrmsd at identical params.
// ---------------------------------------------------------------------------
TEST(StudioDelayAuditProbe, ModeDistinctness) {
  for (int scenario = 0; scenario < 2; ++scenario) {
    const char* tag = scenario == 0 ? "A: defaults (mod=0 density=0)"
                                    : "B: mod=0.5 density=1 (modulation active)";
    std::vector<Stereo> renders(StudioDelay::kNumModes);
    for (int m = 0; m < StudioDelay::kNumModes; ++m) {
      StudioDelay::Params p;
      p.mode = m;
      if (scenario == 1) {
        p.mod = 0.5;
        p.density = 1.0;
      }
      renders[m] = renderWet(p);
      // Sanity: every render is finite and non-silent (a silent mode render
      // would make nrmsd meaningless).
      ASSERT_TRUE(std::isfinite(rmsOf(renders[m])));
      EXPECT_GT(rmsOf(renders[m]), 1e-6)
          << "mode " << m << " (" << StudioDelay::modeName(m) << ") rendered silent";
    }

    std::vector<std::vector<double>> dist(
        StudioDelay::kNumModes, std::vector<double>(StudioDelay::kNumModes, 0.0));
    for (int a = 0; a < StudioDelay::kNumModes; ++a)
      for (int b = a + 1; b < StudioDelay::kNumModes; ++b)
        dist[a][b] = dist[b][a] = nrmsd(renders[a], renders[b]);

    std::printf("\n=== StudioDelay mode distinctness, scenario %s ===\n", tag);
    std::printf("%-11s", "mode");
    for (int m = 0; m < StudioDelay::kNumModes; ++m) std::printf(" %5s", StudioDelay::modeName(m));
    std::printf("   | rms\n");
    for (int a = 0; a < StudioDelay::kNumModes; ++a) {
      std::printf("%-11s", StudioDelay::modeName(a));
      for (int b = 0; b < StudioDelay::kNumModes; ++b)
        std::printf(a == b ? "     ." : " %5.3f", dist[a][b]);
      std::printf("   | %6.4f\n", rmsOf(renders[a]));
    }

    // Wave 1 acceptance gate: EVERY pair must clear nrmsd >= 0.05 (the
    // pairwise-distinctness gate; pre-wave, 8 pairs were bit-identical 0.0000
    // and BBD Duck (now BBD Squash)/BBD sat at 0.0099).
    double minPair = 1.0;
    int minA = 0, minB = 0;
    for (int a = 0; a < StudioDelay::kNumModes; ++a)
      for (int b = a + 1; b < StudioDelay::kNumModes; ++b) {
        EXPECT_GE(dist[a][b], 0.05)
            << StudioDelay::modeName(a) << " vs " << StudioDelay::modeName(b)
            << " nrmsd " << dist[a][b] << " < 0.05 (scenario " << scenario << ")";
        if (dist[a][b] < minPair) { minPair = dist[a][b]; minA = a; minB = b; }
      }
    std::printf("-- MIN pair (gate 0.05): %s <-> %s  nrmsd %.4f --\n",
                StudioDelay::modeName(minA), StudioDelay::modeName(minB),
                minPair);

    // Rank the pairs: the 10 smallest nrmsd = the modes that differ least.
    std::vector<std::pair<double, std::pair<int, int>>> pairs;
    for (int a = 0; a < StudioDelay::kNumModes; ++a)
      for (int b = a + 1; b < StudioDelay::kNumModes; ++b)
        pairs.push_back({dist[a][b], {a, b}});
    std::sort(pairs.begin(), pairs.end(),
              [](auto& x, auto& y) { return x.first < y.first; });
    std::printf("\n-- 10 LEAST-distinct mode pairs (smallest nrmsd) --\n");
    for (int i = 0; i < 10; ++i)
      std::printf("  nrmsd %6.4f  %s <-> %s\n", pairs[i].first,
                  StudioDelay::modeName(pairs[i].second.first),
                  StudioDelay::modeName(pairs[i].second.second));
    std::printf("\n-- 5 MOST-distinct mode pairs --\n");
    for (int i = static_cast<int>(pairs.size()) - 1; i >= static_cast<int>(pairs.size()) - 5; --i)
      std::printf("  nrmsd %6.4f  %s <-> %s\n", pairs[i].first,
                  StudioDelay::modeName(pairs[i].second.first),
                  StudioDelay::modeName(pairs[i].second.second));
  }
  SUCCEED();
}

// ---------------------------------------------------------------------------
// (2) Knob-liveness matrix: 20 modes x 12 continuous knobs (+ discrete rows).
// Cell = the WORST (largest relRms) of the two domain ends vs the default
// render; ctx columns re-measure the gated knobs with their gating param set.
// ---------------------------------------------------------------------------
TEST(StudioDelayAuditProbe, KnobLivenessMatrix) {
  const auto& knobs = knobTable();
  const int nk = static_cast<int>(knobs.size());

  std::printf("\n=== StudioDelay knob-liveness matrix (2 s noise drive, 48 kHz) ===\n");
  std::printf("relRms of swept-end render vs default render; "
              "I=INERT(bit-identical) W=WEAK(<%.2f) M=MARG(<%.2f) L=LIVE\n",
              kWeakRel, kMarginalRel);

  for (int m = 0; m < StudioDelay::kNumModes; ++m) {
    StudioDelay::Params base;
    base.mode = m;
    const Stereo baseOut = renderWet(base);

    std::printf("\n-- mode %d %s (base rms %.4f) --\n", m, StudioDelay::modeName(m),
                rmsOf(baseOut));
    std::printf("%-11s %-14s %-14s | %s\n", "knob", "at-defaults", "in-context",
                "detail (end, maxdiff, relRms)");
    for (int k = 0; k < nk; ++k) {
      const auto& knob = knobs[static_cast<size_t>(k)];
      // at-defaults measurement: sweep both ends, keep the larger delta.
      Delta worst;
      double worstEnd = knob.lo;
      for (double v : {knob.lo, knob.hi}) {
        StudioDelay::Params p = base;
        knob.set(p, v);
        const Delta d = deltaOf(baseOut, renderWet(p));
        if (d.relRms > worst.relRms) { worst = d; worstEnd = v; }
      }
      // in-context measurement (only when the knob declares gating context).
      Delta ctxWorst;
      double ctxEnd = knob.lo;
      if (!knob.ctx.empty()) {
        StudioDelay::Params cbase = base;
        for (auto& [name, v] : knob.ctx) applyCtx(cbase, name, v);
        const Stereo cbaseOut = renderWet(cbase);
        for (double v : {knob.lo, knob.hi}) {
          StudioDelay::Params p = cbase;
          knob.set(p, v);
          const Delta d = deltaOf(cbaseOut, renderWet(p));
          if (d.relRms > ctxWorst.relRms) { ctxWorst = d; ctxEnd = v; }
        }
      }
      const char* cls = classify(worst);
      const char* ctxCls = knob.ctx.empty() ? "-" : classify(ctxWorst);
      std::printf("%-11s %-5s %5.3f   %-5s %5.3f   | %g -> maxdiff %.2e relRms %.4f\n",
                  knob.name, cls, worst.relRms, ctxCls,
                  knob.ctx.empty() ? 0.0 : ctxWorst.relRms, worstEnd, worst.maxDiff,
                  worst.relRms);
      if (!knob.ctx.empty())
        std::printf("%-11s %-14s              | ctx(%s) end %g -> maxdiff %.2e relRms %.4f\n",
                    "", "", [&] {
                      std::string s;
                      for (auto& [name, v] : knob.ctx) {
                        if (!s.empty()) s += ",";
                        s += std::string(name) + "=" + std::to_string(v);
                      }
                      return s;
                    }().c_str(),
                    ctxEnd, ctxWorst.maxDiff, ctxWorst.relRms);
    }

    // Discrete rows: style 1..4 vs the Single default, taps A-D on, dcBlock on.
    struct Discrete {
      const char* name;
      std::function<void(StudioDelay::Params&)> set;
    };
    const std::vector<Discrete> discs = {
        {"style=Dual", [](StudioDelay::Params& p) { p.style = 1; }},
        {"style=Ratio", [](StudioDelay::Params& p) { p.style = 2; }},
        {"style=PingPong", [](StudioDelay::Params& p) { p.style = 3; }},
        {"style=Quad", [](StudioDelay::Params& p) { p.style = 4; }},
        {"tapsABCD", [](StudioDelay::Params& p) {
           p.tapA = p.tapB = p.tapC = p.tapD = true;
         }},
        {"dcBlock", [](StudioDelay::Params& p) { p.dcBlock = true; }},
    };
    for (const auto& disc : discs) {
      StudioDelay::Params p = base;
      disc.set(p);
      const Delta d = deltaOf(baseOut, renderWet(p));
      std::printf("%-11s %-5s %5.3f   %-14s | maxdiff %.2e relRms %.4f\n", disc.name,
                  classify(d), d.relRms, "", d.maxDiff, d.relRms);
    }
  }
  SUCCEED();
}

// ---------------------------------------------------------------------------
// (3) Per-mode CPU: wall-clock cost of one 2 s stereo render per mode (best
// of 3 runs, to shed scheduler noise). Informational budget table for the
// Wave 1 signature stages -- no hard ceiling here (the BENCHMARK tier prints;
// the default tier stays functional-only).
// ---------------------------------------------------------------------------
TEST(StudioDelayAuditProbe, PerModeRenderCpu) {
  const auto noise = auditNoise();
  std::printf("\n=== StudioDelay per-mode CPU (2 s @48k stereo, best of 3) ===\n");
  std::printf("%-11s %12s %14s\n", "mode", "us/sample", "us/1k-samples");
  for (int m = 0; m < StudioDelay::kNumModes; ++m) {
    StudioDelay::Params p;
    p.mode = m;
    double bestNs = 1e30;
    for (int rep = 0; rep < 3; ++rep) {
      StudioDelay eng;
      eng.prepare(kSr);
      eng.setParams(p);
      eng.reset();
      const auto t0 = std::chrono::steady_clock::now();
      juce::AudioBuffer<float> buf(2, kBlock);
      for (int s = 0; s < kNumSamples; s += kBlock) {
        for (int c = 0; c < 2; ++c)
          for (int i = 0; i < kBlock; ++i)
            buf.setSample(c, i, noise[static_cast<size_t>(s) + static_cast<size_t>(i)]);
        eng.process(buf);
      }
      const auto t1 = std::chrono::steady_clock::now();
      const double ns = std::chrono::duration<double, std::nano>(t1 - t0).count();
      bestNs = std::min(bestNs, ns);
    }
    const double perSampleUs = bestNs / 1e3 / kNumSamples;
    std::printf("%-11s %12.4f %14.2f\n", StudioDelay::modeName(m), perSampleUs,
                perSampleUs * 1000.0);
    EXPECT_TRUE(std::isfinite(perSampleUs));
  }
  SUCCEED();
}

// ---------------------------------------------------------------------------
// (4) Bright-stimulus defaults matrix (Wave-4 verification wave): the full
// 20x20 pairwise nrmsd at engine defaults on ONE bright, transient-rich
// stimulus common to all modes (the pluck train the ear gallery renders).
// The white-noise drive of ModeDistinctness is broadband but not
// transient-rich; the five ear-caught collapses the numeric floor missed all
// lived on transient/sustained material. Gate: every pair >= 0.05; the
// bottom-10 pairs print for the verification report.
// ---------------------------------------------------------------------------
TEST(StudioDelayAuditProbe, BrightStimulusModeMatrix) {
  const auto stim = brightPluckTrain(kSeconds);
  std::vector<Stereo> renders(StudioDelay::kNumModes);
  for (int m = 0; m < StudioDelay::kNumModes; ++m) {
    StudioDelay::Params p;
    p.mode = m;  // engine defaults otherwise
    renders[m] = renderStim(p, stim);
    ASSERT_TRUE(std::isfinite(rmsOf(renders[m])));
    EXPECT_GT(rmsOf(renders[m]), 1e-6)
        << "mode " << m << " (" << StudioDelay::modeName(m) << ") rendered silent";
  }
  const auto dist = pairMatrixOf(renders);
  printPairMatrix(renders, dist,
                  "defaults, bright transient pluck-train stimulus (2 s)");
  for (int a = 0; a < StudioDelay::kNumModes; ++a)
    for (int b = a + 1; b < StudioDelay::kNumModes; ++b)
      EXPECT_GE(dist[a][b], 0.05)
          << StudioDelay::modeName(a) << " vs " << StudioDelay::modeName(b)
          << " nrmsd " << dist[a][b] << " < 0.05 (bright defaults matrix)";
  SUCCEED();
}

// ---------------------------------------------------------------------------
// (5) Extreme layer (the verification brief's stress scenario -- all five
// Wave-4 ear-failures lived in sustained / low-modulation regimes): every
// pair re-measured under {Mod=0 (default), Ducking=0 (default), feedback=0.1,
// looped sustained-tone arpeggio drive}. Full 20x20 per case (20 x 3 s
// renders -- cheap), PLUS the per-mode two-nearest-neighbour table from the
// defaults bright matrix.
//
// TWO instantiations of the "sustained-tone + looped stimulus" drive:
//   CASE A (pure sine, harmonics=1) -- the DEGENERATE stress case, PRINTED
//     but NOT gated: a pure sine carries no harmonics, and the modes whose
//     identities are HF/transient/loop-colouration have nothing in-band to
//     act on (measured Wave-4: the collapsing pairs were exactly Shiny-
//     Tape/BBD/Sheen/Analog vs their HF-free neighbours -- Wave-6 rebuilt
//     mode 11 into an optical voice and 4/18 now carry detector GR, all of
//     which join the same steady-gain family on a pure sine; re-measure via
//     the printout below). The collapses are stimulus
//     physics, cross-referenced against the defaults bright matrix (every
//     pair >= 0.05) and routed to the ear gallery; no brand-preserving
//     in-band lever exists for them (fixing pure-sine separation would mean
//     fabricating in-band character for HF-identity modes -- a product
//     decision, escalated in the verification report, not a fix).
//   CASE B (1/h harmonic stack, h<=6) -- the GATED faithful instantiation:
//     real sustained material always carries harmonics.
//
// Perceptual-plausibility rule (documented per the brief):
//   HARD floor       every gated extreme pair must still clear nrmsd >= 0.05
//                    (asserted on CASE B; CASE A's sub-floor pairs are the
//                    documented stimulus-limited set above).
//   PLAUSIBLY WEAK   a pair with nrmsd < 0.30 where at least one member is
//                    envelope-driven {4 FET, 6 BBD Squash, 7 Bloom, 11
//                    Opto, 13 Lush, 18 Opto Tape, 19 Trance Gate} is FLAGGED
//                    for the ear check
//                    (printed, not asserted): those signature gains are
//                    functions of the signal envelope and converge toward a
//                    steady-state value on sustained material -- the exact
//                    mechanism of the pre-Wave-4 Bloom collapse (0.2871
//                    sustained vs Digital: above the floor, yet inaudible).
//                    A numeric pass in this regime does NOT prove perceptual
//                    distinction for such pairs; the flag routes them to the
//                    gallery listen.
// ---------------------------------------------------------------------------
TEST(StudioDelayAuditProbe, ExtremeSustainedMatrix) {
  // (a) the defaults bright matrix -- neighbour selection + cross-reference.
  const auto bright = brightPluckTrain(kSeconds);
  std::vector<Stereo> brightRenders(StudioDelay::kNumModes);
  for (int m = 0; m < StudioDelay::kNumModes; ++m) {
    StudioDelay::Params p;
    p.mode = m;
    brightRenders[m] = renderStim(p, bright);
  }
  const auto bdist = pairMatrixOf(brightRenders);

  // The extreme scenario: engine defaults except feedback 0.1; mod/ducking
  // are already 0 at defaults (set explicitly so the scenario documents
  // itself).
  auto renderExtreme = [&](const std::vector<float>& stim,
                           std::vector<Stereo>& renders) {
    renders.assign(StudioDelay::kNumModes, Stereo{});
    for (int m = 0; m < StudioDelay::kNumModes; ++m) {
      StudioDelay::Params p;
      p.mode = m;
      p.mod = 0.0;
      p.ducking = 0.0;
      p.feedback = 0.1;
      renders[static_cast<size_t>(m)] = renderStim(p, stim);
      ASSERT_TRUE(std::isfinite(rmsOf(renders[static_cast<size_t>(m)])));
      EXPECT_GT(rmsOf(renders[static_cast<size_t>(m)]), 1e-6)
          << "mode " << m << " (" << StudioDelay::modeName(m)
          << ") rendered silent in the extreme layer";
    }
  };

  // (b) CASE A -- the pure-sine degenerate stress case (printed, not gated).
  std::vector<Stereo> pureRenders;
  renderExtreme(loopedSustainedArp(3.0, 1), pureRenders);
  const auto pdist = pairMatrixOf(pureRenders);
  printPairMatrix(pureRenders, pdist,
                  "EXTREME-A stress {mod=0 duck=0 fb=0.1, PURE-sine sustained "
                  "arp, 3 s} -- printed, NOT gated (see the rule above)");
  {
    int stressFails = 0;
    for (int a = 0; a < StudioDelay::kNumModes; ++a)
      for (int b = a + 1; b < StudioDelay::kNumModes; ++b)
        if (pdist[a][b] < 0.05) ++stressFails;
    std::printf("-- EXTREME-A sub-floor pairs (stimulus-limited, documented "
                "in the report): %d --\n", stressFails);
  }

  // (c) CASE B -- the gated harmonic sustained instantiation.
  std::vector<Stereo> harmRenders;
  renderExtreme(loopedSustainedArp(3.0, 6), harmRenders);
  const auto hdist = pairMatrixOf(harmRenders);
  printPairMatrix(harmRenders, hdist,
                  "EXTREME-B {mod=0 duck=0 fb=0.1, harmonic sustained arp "
                  "(1/h, h<=6), 3 s}");
  for (int a = 0; a < StudioDelay::kNumModes; ++a)
    for (int b = a + 1; b < StudioDelay::kNumModes; ++b)
      EXPECT_GE(hdist[a][b], 0.05)
          << StudioDelay::modeName(a) << " vs " << StudioDelay::modeName(b)
          << " nrmsd " << hdist[a][b] << " < 0.05 (extreme layer, CASE B)";

  // (d) the plausibility-flag scan over BOTH cases' full matrices: every
  // envelope-driven pair under 0.30 routes to the ear check.
  for (const auto& tagAndDist : {std::pair<const char*, const std::vector<std::vector<double>>*>("EXTREME-A", &pdist),
                                 std::pair<const char*, const std::vector<std::vector<double>>*>("EXTREME-B", &hdist)}) {
    const auto& d = *tagAndDist.second;
    int weak = 0;
    for (int a = 0; a < StudioDelay::kNumModes; ++a)
      for (int b = a + 1; b < StudioDelay::kNumModes; ++b)
        if (d[a][b] < 0.30 && (envelopeDriven(a) || envelopeDriven(b))) {
          std::printf("  PLAUSIBLY WEAK [%s] %s <-> %s  nrmsd %.4f\n",
                      tagAndDist.first, StudioDelay::modeName(a),
                      StudioDelay::modeName(b), d[a][b]);
          ++weak;
        }
    std::printf("-- %s plausibility flags (envelope-driven pairs < 0.30): %d "
                "--\n", tagAndDist.first, weak);
  }

  // (e) per-mode two nearest neighbours (defaults bright matrix) re-measured
  // under the gated CASE B + the flags.
  std::printf("\n-- per-mode nearest neighbours (defaults bright matrix) under "
              "EXTREME-B --\n");
  for (int m = 0; m < StudioDelay::kNumModes; ++m) {
    std::vector<std::pair<double, int>> order;
    for (int j = 0; j < StudioDelay::kNumModes; ++j)
      if (j != m) order.push_back({bdist[m][j], j});
    std::sort(order.begin(), order.end(),
              [](auto& x, auto& y) { return x.first < y.first; });
    std::printf("%2d %-11s neighbours:", m, StudioDelay::modeName(m));
    for (int k = 0; k < 2; ++k) {
      const int j = order[static_cast<size_t>(k)].second;
      const char* flag = "";
      if (hdist[m][j] < 0.05)
        flag = "  << HARD FAIL (<0.05)";
      else if (hdist[m][j] < 0.30 && (envelopeDriven(m) || envelopeDriven(j)))
        flag = "  << PLAUSIBLY WEAK (sustained <0.30, envelope-driven)";
      std::printf("  %s(d%.3f->e%.3f%s)", StudioDelay::modeName(j),
                  order[static_cast<size_t>(k)].first, hdist[m][j], flag);
    }
    std::printf("\n");
  }
  SUCCEED();
}

// ---------------------------------------------------------------------------
// (7) Wave-6 musical matrix: the full 20x20 defaults matrix on the musical-
// chords stimulus (the Wave-5 generator twin, 6.5 s -- the same protocol as
// the Wave-5 report's 190-pair sweep and the default-tier pin
// DigitalFamilyDistinctOnMusicalMaterial). Wave 6 rebuilt three voices
// (4 HiFi->FET, 11 Sheen->Opto, 18 Opto->Opto Tape); this gate re-proves
// the program floor on the material that exposed the last collapse.
// GATES: every pair >= 0.05 (the program floor) and the Digital family
// {0,4,7,11,15} min >= 0.15 (mirroring the default-tier pin's floor).
// PRINTED: the min pair and the new-neighbour focus chain the rebuild has to
// stay audible against. BENCHMARK tier (table printer + gates; the pins
// themselves ride the default tier).
// ---------------------------------------------------------------------------
TEST(StudioDelayAuditProbe, Wave6MusicalMatrix) {
  const auto chords = makeMusicalChords(6.5);
  std::vector<Stereo> renders(StudioDelay::kNumModes);
  for (int m = 0; m < StudioDelay::kNumModes; ++m) {
    StudioDelay::Params p;
    p.mode = m;  // engine defaults otherwise
    renders[m] = renderStim(p, chords);
    ASSERT_TRUE(std::isfinite(rmsOf(renders[m])));
    EXPECT_GT(rmsOf(renders[m]), 1e-6)
        << "mode " << m << " (" << StudioDelay::modeName(m)
        << ") rendered silent";
  }
  const auto dist = pairMatrixOf(renders);
  printPairMatrix(renders, dist, "defaults, musical chords (6.5 s) -- WAVE 6");

  // (a) the program floor: every one of the 190 pairs >= 0.05.
  double minPair = 1.0;
  int minA = -1, minB = -1;
  for (int a = 0; a < StudioDelay::kNumModes; ++a)
    for (int b = a + 1; b < StudioDelay::kNumModes; ++b) {
      EXPECT_GE(dist[a][b], 0.05)
          << StudioDelay::modeName(a) << " vs " << StudioDelay::modeName(b)
          << " nrmsd " << dist[a][b] << " < 0.05 (Wave-6 musical matrix)";
      if (dist[a][b] < minPair) {
        minPair = dist[a][b];
        minA = a;
        minB = b;
      }
    }
  std::printf("-- Wave-6 musical matrix MIN pair: %s <-> %s  nrmsd %.4f --\n",
              StudioDelay::modeName(minA), StudioDelay::modeName(minB),
              minPair);

  // (b) the Digital-family floor (mirrors the default-tier pin
  // DigitalFamilyDistinctOnMusicalMaterial: the family that collapsed on
  // this material in Wave 5, now carrying FET + Opto).
  const std::vector<int> fam = {0, 4, 7, 11, 15};
  double famMin = 1.0;
  int famMinA = -1, famMinB = -1;
  for (size_t i = 0; i < fam.size(); ++i)
    for (size_t j = i + 1; j < fam.size(); ++j)
      if (dist[fam[i]][fam[j]] < famMin) {
        famMin = dist[fam[i]][fam[j]];
        famMinA = fam[i];
        famMinB = fam[j];
      }
  EXPECT_GE(famMin, 0.15)
      << "Digital family min pair nrmsd " << famMin << " < 0.15";
  std::printf("-- Digital family {0,4,7,11,15} MIN pair: %s <-> %s  nrmsd "
              "%.4f (floor 0.15) --\n",
              StudioDelay::modeName(famMinA), StudioDelay::modeName(famMinB),
              famMin);

  // (c) the new-neighbour focus chain: FET(4) <-> Opto(11) <-> Opto Tape(18)
  // <-> Tremolo(17) <-> Analog(16) <-> Digital(0) <-> Crystal(15) <->
  // Bloom(7) <-> BBD(2) <-> Tape(5) -- the rebuilt voices and the modes they
  // sit next to in the family menu, every link printed for the report.
  static const int kChain[10] = {4, 11, 18, 17, 16, 0, 15, 7, 2, 5};
  std::printf("-- Wave-6 new-neighbour focus chain (defaults, musical) --\n");
  for (int i = 0; i + 1 < 10; ++i)
    std::printf("  %s <-> %-11s nrmsd %.4f\n",
                StudioDelay::modeName(kChain[i]),
                StudioDelay::modeName(kChain[i + 1]),
                dist[kChain[i]][kChain[i + 1]]);
  SUCCEED();
}

// ---------------------------------------------------------------------------
// (6) Ear-gallery WAV dump (the verification brief's PART 3): the headless
// render harness behind the LAN ear check. 20 mode files at ENGINE DEFAULTS
// on the bright pluck train (~7.5 s @ 48 kHz stereo, ~1 s of the dry source
// first, peak-normalised to -3 dBFS, 16-bit PCM) + the three context renders,
// all written to dist-win/earcheck/wave4-modes/ -- a NEW subdir under the
// existing /earcheck/ server root (the 8799 static server picks new files up
// automatically; this test never touches the listener). Context files:
//   ctx-bloom-sustained-440.wav  Bloom (7), sustained 440 Hz + loop at
//                                defaults -- the Wave-4 flagship-fix case.
//   ctx-pitch-mod0-glide.wav     Pitch (1) at Mod=0 (the always-on glide
//                                case; sustained material makes it audible).
//   ctx-digital-a/b.wav          the same material through Digital (0)
//                                twice -- a bit-identical A/B control pair
//                                ("what the same sounds like"), asserted.
// BENCHMARK tier (artifact dumper -- the RackReVerb.Dump* precedent).
// ---------------------------------------------------------------------------
TEST(StudioDelayAuditProbe, EarGalleryWavs) {
  const juce::File outDir(T3K_REPO_DIR "dist-win/earcheck/wave4-modes");
  ASSERT_TRUE(outDir.createDirectory().wasOk())
      << "cannot create " << outDir.getFullPathName();

  constexpr double kGallerySeconds = 7.5;
  const auto stim = brightPluckTrain(kGallerySeconds);
  std::printf("\n=== StudioDelay ear gallery -> %s ===\n",
              outDir.getFullPathName().toRawUTF8());
  std::printf("LAN URLs: http://kubuntu-desk.local:8799/earcheck/wave4-modes/<file>\n");

  auto writeGallery = [&](const StudioDelay::Params& p,
                          const std::vector<float>& dry,
                          const std::string& fileName) {
    const Stereo wet = renderStim(p, dry);
    const Stereo file = assembleGalleryFile(dry, wet);
    const juce::File f = outDir.getChildFile(fileName);
    ASSERT_TRUE(writeStereoWav16(f, file))
        << "write failed: " << f.getFullPathName();
    // Sanity: finite, non-silent, peak at the -3 dBFS target.
    double peak = 0.0, sq = 0.0;
    size_t n = 0;
    for (const auto& ch : file)
      for (float v : ch) {
        ASSERT_TRUE(std::isfinite(v)) << fileName << " has a non-finite sample";
        peak = std::max(peak, std::fabs(static_cast<double>(v)));
        sq += static_cast<double>(v) * v;
        ++n;
      }
    EXPECT_NEAR(peak, 0.708, 0.01) << fileName << " peak off the -3 dBFS target";
    EXPECT_GT(std::sqrt(sq / n), 1e-4) << fileName << " rendered silent";
    std::printf("  wrote %-30s (%.2f s, peak %.3f)\n", fileName.c_str(),
                static_cast<double>(file[0].size()) / kSr, peak);
    std::printf("    http://kubuntu-desk.local:8799/earcheck/wave4-modes/%s\n",
                fileName.c_str());
  };

  // (a) the 20 mode files at engine defaults.
  for (int m = 0; m < StudioDelay::kNumModes; ++m) {
    StudioDelay::Params p;
    p.mode = m;  // engine defaults otherwise
    writeGallery(p, stim, galleryFileName(m));
  }

  // (b) the context renders on the sustained-440 material (the same material
  // for all three, so the user can A/B across them).
  const auto sus = sustained440(kGallerySeconds);
  {
    StudioDelay::Params p;
    p.mode = 7;  // Bloom at defaults (fb 0.5) -- the flagship-fix case.
    writeGallery(p, sus, "ctx-bloom-sustained-440.wav");
  }
  {
    StudioDelay::Params p;
    p.mode = 1;
    p.mod = 0.0;  // the always-on glide case (Mod=0 IS the default; set
                  // explicitly so the file documents itself).
    writeGallery(p, sus, "ctx-pitch-mod0-glide.wav");
  }
  {
    // The Digital A/B control pair: the same material through Digital (0)
    // twice on independent engine instances. The engine is deterministic
    // (fixed signature seeds), so the two renders must be bit-identical --
    // the pair is the user's "what the same sounds like" baseline: if A and
    // B are distinguishable by ear, the playback chain is, not the plugin.
    StudioDelay::Params p;
    p.mode = 0;
    const Stereo wetA = renderStim(p, sus);
    const Stereo wetB = renderStim(p, sus);
    double maxDiff = 0.0;
    for (size_t c = 0; c < 2; ++c)
      for (size_t i = 0; i < wetA[c].size(); ++i)
        maxDiff = std::max(maxDiff,
                           std::fabs(static_cast<double>(wetA[c][i]) - wetB[c][i]));
    EXPECT_EQ(maxDiff, 0.0) << "the Digital A/B renders are not deterministic";
    const Stereo fileA = assembleGalleryFile(sus, wetA);
    const Stereo fileB = assembleGalleryFile(sus, wetB);
    ASSERT_TRUE(writeStereoWav16(outDir.getChildFile("ctx-digital-a.wav"), fileA));
    ASSERT_TRUE(writeStereoWav16(outDir.getChildFile("ctx-digital-b.wav"), fileB));
    std::printf("  wrote ctx-digital-a.wav / ctx-digital-b.wav "
                "(A/B control pair, maxdiff %.1g)\n", maxDiff);
    std::printf("    http://kubuntu-desk.local:8799/earcheck/wave4-modes/ctx-digital-a.wav\n");
    std::printf("    http://kubuntu-desk.local:8799/earcheck/wave4-modes/ctx-digital-b.wav\n");
  }
  SUCCEED();
}

// ---------------------------------------------------------------------------
// (8) Wave-6 gallery re-render: the three rebuilt voices (4 FET, 11 Opto,
// 18 Opto Tape) at engine defaults on the bright pluck train (~7.5 s) PLUS
// the sustained-440 context material, written under
// dist-win/earcheck/wave6-modes/ -- the same serving rules as (6): the 8799
// static server picks new files up automatically; the listener is NEVER
// touched. BENCHMARK tier (artifact dumper -- the RackReVerb.Dump*
// precedent). Files (galleryFileName derives the mode names from the
// display names):
//   04-fet.wav / 11-opto.wav / 18-opto-tape.wav    defaults + pluck train
//   ctx-fet-sustained-440.wav                      defaults + sustained 440
//   ctx-opto-sustained-440.wav                     "  (the same material for
//   ctx-opto-tape-sustained-440.wav                "  all three, so they A/B
//                                                 "  across -- the (6) rule)
// ---------------------------------------------------------------------------
TEST(StudioDelayAuditProbe, Wave6GalleryWavs) {
  const juce::File outDir(T3K_REPO_DIR "dist-win/earcheck/wave6-modes");
  ASSERT_TRUE(outDir.createDirectory().wasOk())
      << "cannot create " << outDir.getFullPathName();

  constexpr double kGallerySeconds = 7.5;
  const auto stim = brightPluckTrain(kGallerySeconds);
  std::printf("\n=== StudioDelay Wave-6 ear gallery -> %s ===\n",
              outDir.getFullPathName().toRawUTF8());
  std::printf("LAN URLs: http://kubuntu-desk.local:8799/earcheck/wave6-modes/<file>\n");

  auto writeGallery = [&](const StudioDelay::Params& p,
                          const std::vector<float>& dry,
                          const std::string& fileName) {
    const Stereo wet = renderStim(p, dry);
    const Stereo file = assembleGalleryFile(dry, wet);
    const juce::File f = outDir.getChildFile(fileName);
    ASSERT_TRUE(writeStereoWav16(f, file))
        << "write failed: " << f.getFullPathName();
    // Sanity: finite, non-silent, peak at the -3 dBFS target.
    double peak = 0.0, sq = 0.0;
    size_t n = 0;
    for (const auto& ch : file)
      for (float v : ch) {
        ASSERT_TRUE(std::isfinite(v)) << fileName << " has a non-finite sample";
        peak = std::max(peak, std::fabs(static_cast<double>(v)));
        sq += static_cast<double>(v) * v;
        ++n;
      }
    EXPECT_NEAR(peak, 0.708, 0.01) << fileName << " peak off the -3 dBFS target";
    EXPECT_GT(std::sqrt(sq / n), 1e-4) << fileName << " rendered silent";
    std::printf("  wrote %-30s (%.2f s, peak %.3f)\n", fileName.c_str(),
                static_cast<double>(file[0].size()) / kSr, peak);
    std::printf("    http://kubuntu-desk.local:8799/earcheck/wave6-modes/%s\n",
                fileName.c_str());
  };

  // (a) the three rebuilt voices at engine defaults on the pluck train
  // (galleryFileName: 04-fet.wav, 11-opto.wav, 18-opto-tape.wav).
  for (int m : {4, 11, 18}) {
    StudioDelay::Params p;
    p.mode = m;  // engine defaults otherwise
    writeGallery(p, stim, galleryFileName(m));
  }

  // (b) the context renders on the sustained-440 material (the same material
  // for all three, so the user can A/B across them -- the (6) precedent;
  // the compressor voices are exactly the modes whose steady-state gain the
  // sustained material pins down).
  const auto sus = sustained440(kGallerySeconds);
  static const int kCtxModes[3] = {4, 11, 18};
  static const char* kCtxNames[3] = {"ctx-fet-sustained-440.wav",
                                     "ctx-opto-sustained-440.wav",
                                     "ctx-opto-tape-sustained-440.wav"};
  for (int i = 0; i < 3; ++i) {
    StudioDelay::Params p;
    p.mode = kCtxModes[i];
    writeGallery(p, sus, kCtxNames[i]);
  }
  SUCCEED();
}

TEST(StudioDelayAuditProbe, CompressorStrengthGalleryWavs) {
  // Strength-pass gallery: the three compressor voices re-rendered on the
  // strengthened engines (FET threshold 0.06 / release 120 ms / the wet-side
  // odd-order edge; optical depth 0.5 / release 450 ms / the richer whisper;
  // mode 18's detuned tape core + optical whisper). Same six files, same
  // stimuli, same -3 dBFS law as Wave6GalleryWavs -- but into a NEW
  // directory: dist-win/earcheck/wave6-modes/ is the user's A/B baseline and
  // is NEVER overwritten by this test.
  const juce::File outDir(T3K_REPO_DIR "dist-win/earcheck/compressor-strength");
  ASSERT_TRUE(outDir.createDirectory().wasOk())
      << "cannot create " << outDir.getFullPathName();

  constexpr double kGallerySeconds = 7.5;
  const auto stim = brightPluckTrain(kGallerySeconds);
  std::printf("\n=== StudioDelay compressor-strength gallery -> %s ===\n",
              outDir.getFullPathName().toRawUTF8());
  std::printf("LAN URLs: http://kubuntu-desk.local:8799/earcheck/compressor-strength/<file>\n");

  auto writeGallery = [&](const StudioDelay::Params& p,
                          const std::vector<float>& dry,
                          const std::string& fileName) {
    const Stereo wet = renderStim(p, dry);
    const Stereo file = assembleGalleryFile(dry, wet);
    const juce::File f = outDir.getChildFile(fileName);
    ASSERT_TRUE(writeStereoWav16(f, file))
        << "write failed: " << f.getFullPathName();
    // Sanity: finite, non-silent, peak at the -3 dBFS target.
    double peak = 0.0, sq = 0.0;
    size_t n = 0;
    for (const auto& ch : file)
      for (float v : ch) {
        ASSERT_TRUE(std::isfinite(v)) << fileName << " has a non-finite sample";
        peak = std::max(peak, std::fabs(static_cast<double>(v)));
        sq += static_cast<double>(v) * v;
        ++n;
      }
    EXPECT_NEAR(peak, 0.708, 0.01) << fileName << " peak off the -3 dBFS target";
    EXPECT_GT(std::sqrt(sq / n), 1e-4) << fileName << " rendered silent";
    std::printf("  wrote %-30s (%.2f s, peak %.3f)\n", fileName.c_str(),
                static_cast<double>(file[0].size()) / kSr, peak);
    std::printf("    http://kubuntu-desk.local:8799/earcheck/compressor-strength/%s\n",
                fileName.c_str());
  };

  // (a) the three compressor voices at engine defaults on the pluck train
  // (galleryFileName: 04-fet.wav, 11-opto.wav, 18-opto-tape.wav).
  for (int m : {4, 11, 18}) {
    StudioDelay::Params p;
    p.mode = m;  // engine defaults otherwise
    writeGallery(p, stim, galleryFileName(m));
  }

  // (b) the context renders on the sustained-440 material (the same material
  // for all three, so the user can A/B across them AND against the
  // wave6-modes/ baseline).
  const auto sus = sustained440(kGallerySeconds);
  static const int kCtxModes[3] = {4, 11, 18};
  static const char* kCtxNames[3] = {"ctx-fet-sustained-440.wav",
                                     "ctx-opto-sustained-440.wav",
                                     "ctx-opto-tape-sustained-440.wav"};
  for (int i = 0; i < 3; ++i) {
    StudioDelay::Params p;
    p.mode = kCtxModes[i];
    writeGallery(p, sus, kCtxNames[i]);
  }
  SUCCEED();
}

TEST(StudioDelayAuditProbe, Wave7CompressorTuningGalleryWavs) {
  // Wave-7 tuning-pass gallery (the ear-check on the strength build: FET
  // "the repeats volume wise are getting squashed a bit" + Opto "still isnt
  // really compressing much" + the repeat volume bumps): the three
  // compressor voices re-rendered on the tuned engines (FET: the wet-side
  // program-dependent makeup, kSigFetMakeupK 0.6 on the engagement-memory
  // envelope at a 2000 ms release; Opto/Opto Tape: the cell release
  // 450 -> 800 ms deepening + the MATCHED makeup bump kSigOptoMakeupK 0.6).
  // Same six files, same stimuli, same -3 dBFS law as
  // CompressorStrengthGalleryWavs -- but into a NEW directory:
  // dist-win/earcheck/compressor-strength/ is the strength-pass snapshot and
  // is NEVER overwritten by this test.
  const juce::File outDir(
      T3K_REPO_DIR "dist-win/earcheck/compressor-strength-v2");
  ASSERT_TRUE(outDir.createDirectory().wasOk())
      << "cannot create " << outDir.getFullPathName();

  constexpr double kGallerySeconds = 7.5;
  const auto stim = brightPluckTrain(kGallerySeconds);
  std::printf("\n=== StudioDelay wave-7 compressor-tuning gallery -> %s ===\n",
              outDir.getFullPathName().toRawUTF8());
  std::printf("LAN URLs: http://kubuntu-desk.local:8799/earcheck/compressor-strength-v2/<file>\n");

  auto writeGallery = [&](const StudioDelay::Params& p,
                          const std::vector<float>& dry,
                          const std::string& fileName) {
    const Stereo wet = renderStim(p, dry);
    const Stereo file = assembleGalleryFile(dry, wet);
    const juce::File f = outDir.getChildFile(fileName);
    ASSERT_TRUE(writeStereoWav16(f, file))
        << "write failed: " << f.getFullPathName();
    // Sanity: finite, non-silent, peak at the -3 dBFS target.
    double peak = 0.0, sq = 0.0;
    size_t n = 0;
    for (const auto& ch : file)
      for (float v : ch) {
        ASSERT_TRUE(std::isfinite(v)) << fileName << " has a non-finite sample";
        peak = std::max(peak, std::fabs(static_cast<double>(v)));
        sq += static_cast<double>(v) * v;
        ++n;
      }
    EXPECT_NEAR(peak, 0.708, 0.01) << fileName << " peak off the -3 dBFS target";
    EXPECT_GT(std::sqrt(sq / n), 1e-4) << fileName << " rendered silent";
    std::printf("  wrote %-30s (%.2f s, peak %.3f)\n", fileName.c_str(),
                static_cast<double>(file[0].size()) / kSr, peak);
    std::printf("    http://kubuntu-desk.local:8799/earcheck/compressor-strength-v2/%s\n",
                fileName.c_str());
  };

  // (a) the three compressor voices at engine defaults on the pluck train
  // (galleryFileName: 04-fet.wav, 11-opto.wav, 18-opto-tape.wav).
  for (int m : {4, 11, 18}) {
    StudioDelay::Params p;
    p.mode = m;  // engine defaults otherwise
    writeGallery(p, stim, galleryFileName(m));
  }

  // (b) the context renders on the sustained-440 material (the same material
  // for all three, so the user can A/B across them AND against the
  // compressor-strength/ snapshot).
  const auto sus = sustained440(kGallerySeconds);
  static const int kCtxModes[3] = {4, 11, 18};
  static const char* kCtxNames[3] = {"ctx-fet-sustained-440.wav",
                                     "ctx-opto-sustained-440.wav",
                                     "ctx-opto-tape-sustained-440.wav"};
  for (int i = 0; i < 3; ++i) {
    StudioDelay::Params p;
    p.mode = kCtxModes[i];
    writeGallery(p, sus, kCtxNames[i]);
  }
  SUCCEED();
}

}  // namespace StudioDelayAuditProbe