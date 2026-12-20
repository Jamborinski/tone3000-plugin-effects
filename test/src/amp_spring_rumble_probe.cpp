// AmpSpring low-end rumble diagnosis probe (temporary wave tool).
//
// Renders every tank model at the factory defaults AND a mid-knob setting,
// with each recently-added shared mechanism isolated OFF one at a time
// (the wash bed, the LF beat-pair, the flutter modulation, the
// inter-channel spill) plus an all-off "tank-only" arm, and dumps every
// render as a 32-bit float stereo WAV under /tmp/ampspring_probe/ for the
// python/numpy band-energy + comb-ripple analysis. The gtest row only drives
// the renders and prints a coarse per-file RMS table; the spectral verdicts
// live in the analysis script.
//
// The isolation toggles are the AmpSpringDSP diagnostic seams (the Reverb
// chamberBassFracTest_ precedent) -- defaults are the shipped laws.

#include "AmpSpringDSP.h"
#include "test_helpers.h"

#include <gtest/gtest.h>

#include <juce_audio_basics/juce_audio_basics.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <sys/stat.h>
#include <vector>

namespace {

constexpr double kFs = 48000.0;
constexpr int kBlock = 512;
constexpr float kAmp = 0.3f;  // the burst level (the suite's noise amplitude)

const char* kOutDir = "/tmp/ampspring_probe";

void writeWavFloatStereo(const std::string& path,
                         const std::vector<float>& l,
                         const std::vector<float>& r) {
  const uint32_t dataBytes =
      static_cast<uint32_t>(l.size() * 2 * sizeof(float));
  const uint16_t fmtTag = 3;   // IEEE float
  const uint32_t fmtSize = 18;  // chunk body size: 16 + cbSize(0)
  const uint16_t chan = 2, bits = 32;
  const uint32_t sr = 48000, byteRate = sr * chan * (bits / 8);
  const uint16_t blockAlign = static_cast<uint16_t>(chan * bits / 8);
  const uint32_t cbSize = 0;
  const uint32_t riffSize = 4 + (8 + fmtSize) + (8 + dataBytes);
  FILE* f = fopen(path.c_str(), "wb");
  if (!f) return;
  fwrite("RIFF", 1, 4, f);
  fwrite(&riffSize, 4, 1, f);
  fwrite("WAVE", 1, 4, f);
  fwrite("fmt ", 1, 4, f);
  fwrite(&fmtSize, 4, 1, f);
  fwrite(&fmtTag, 2, 1, f);
  fwrite(&chan, 2, 1, f);
  fwrite(&sr, 4, 1, f);
  fwrite(&byteRate, 4, 1, f);
  fwrite(&blockAlign, 2, 1, f);
  fwrite(&bits, 2, 1, f);
  fwrite(&cbSize, 2, 1, f);
  fwrite("data", 1, 4, f);
  fwrite(&dataBytes, 4, 1, f);
  for (size_t i = 0; i < l.size(); ++i) {
    float s[2] = {l[i], r[i]};
    fwrite(s, sizeof(float), 2, f);
  }
  fclose(f);
}

// The stimulus: a 20 ms noise burst at t = 0 (the suite's burst style) into
// a 3 s stereo buffer -- the same excitation the WashBedFills / LfPairRings
// rows use, long enough to see the full tail. L and R carry INDEPENDENT
// noise: the wash bed's recirculation lives in the differential mode (the
// common mode is feedforward-only), so an identical-LR burst would measure
// the bed as a plain delayed copy and miss the real-material comb.
std::vector<float> makeStimulus(double seconds, unsigned seed, int burstMs = 20) {
  const int burstFrames = static_cast<int>(burstMs * 0.001 * kFs);
  std::vector<float> in(static_cast<size_t>(seconds * kFs), 0.0f);
  std::mt19937 rng(seed);
  std::uniform_real_distribution<float> dist(-kAmp, kAmp);
  for (int i = 0; i < burstFrames; ++i)
    in[static_cast<size_t>(i)] = dist(rng);
  return in;
}

// The IR stimulus: a single-sample click (the flat-spectrum excitation the
// transfer-ripple comb measurement reads; the click sits at t = 0, so the
// response tail is the impulse response of the wet path at that level).
std::vector<float> makeClick(double seconds) {
  std::vector<float> in(static_cast<size_t>(seconds * kFs), 0.0f);
  in[0] = 1.0f;
  return in;
}

struct Mechanism {
  const char* name;
  double washScale;
  bool lfOn;
  bool flutterOn;
  bool spillOn;
};

const Mechanism kMechanisms[6] = {
    {"all", 1.0, true, true, true},
    {"noWash", 0.0, true, true, true},
    {"noLf", 1.0, false, true, true},
    {"noFlutter", 1.0, true, false, true},
    {"noSpill", 1.0, true, true, false},
    {"tankOnly", 0.0, false, false, false},
};

AmpSpringDSP::Params midKnob() {
  AmpSpringDSP::Params p;  // factory defaults
  p.drive = 0.5;
  p.predelay = 0.25;
  p.decay = 0.75;
  p.excitation = 0.5;
  p.width = 0.5;
  p.presence = 0.25;
  return p;
}

double rmsOf(const std::vector<float>& x) {
  double acc = 0.0;
  for (float v : x) acc += static_cast<double>(v) * v;
  return std::sqrt(acc / static_cast<double>(x.size()));
}

TEST(AmpSpringRumbleProbe, DumpRenders) {
  mkdir(kOutDir, 0777);
  const auto in = makeStimulus(3.0, 1234);
  const auto inClick = makeClick(1.5);
  std::vector<float> inR = makeStimulus(3.0, 5678);  // independent R noise
  // The IR arm drives L ONLY: the wash bed's differential recirculation is
  // fully excited by a one-channel click (the silent channel's lines ride
  // the feedback), so the L response IS the full wet-path transfer.
  std::vector<float> inClickR(static_cast<size_t>(1.5 * kFs), 0.0f);

  for (int model = 0; model < AmpSpringDSP::kNumModels; ++model) {
    for (int knob = 0; knob < 2; ++knob) {
      for (const auto& mech : kMechanisms) {
        for (int stim = 0; stim < 2; ++stim) {
        const std::vector<float>& srcL = (stim == 0) ? in : inClick;
        const std::vector<float>& srcR = (stim == 0) ? inR : inClickR;
        AmpSpringDSP d;
        d.prepare(kFs);
        AmpSpringDSP::Params p = (knob == 0) ? AmpSpringDSP::Params{} : midKnob();
        p.model = model;
        d.setParams(p);
        d.washBedTestScale_ = mech.washScale;
        d.lfPairTestOn_ = mech.lfOn;
        d.flutterTestOn_ = mech.flutterOn;
        d.spillTestOn_ = mech.spillOn;
        d.reset();

        juce::AudioBuffer<float> buf(2, kBlock);
        std::vector<float> outL, outR;
        outL.reserve(srcL.size());
        outR.reserve(srcR.size());
        for (size_t off = 0; off < srcL.size();
             off += static_cast<size_t>(kBlock)) {
          const int n =
              static_cast<int>(std::min<size_t>(kBlock, srcL.size() - off));
          buf.clear();
          for (int i = 0; i < n; ++i) {
            buf.setSample(0, i, srcL[off + static_cast<size_t>(i)]);
            buf.setSample(1, i, srcR[off + static_cast<size_t>(i)]);
          }
          d.process(buf);
          for (int i = 0; i < n; ++i) {
            outL.push_back(buf.getSample(0, i));
            outR.push_back(buf.getSample(1, i));
          }
        }
        const std::string name = std::string(kOutDir) + "/ampspring_m" +
                                 std::to_string(model) + "_" +
                                 (knob == 0 ? "def" : "mid") + "_" +
                                 mech.name + (stim == 0 ? "" : "_ir") +
                                 ".wav";
        writeWavFloatStereo(name, outL, outR);
        std::printf("[rumble-probe] %s rmsL=%.4f\n",
                    name.c_str(), rmsOf(outL));
        }
      }
    }
  }
}

// ---------------------------------------------------------------------------
// The multi-pitch artifact probe (temporary wave tool): every tank model x
// six knob sets (defaults, mid, high decay, high drive, tension low, tension
// high) x seven mechanism arms (all, clamp bypassed, bed off, LF pair off,
// flutter off, spill off, tank-only) x two stimuli (independent-LR noise
// burst + L-only click), dumped as float WAVs under /tmp/ampspring_multipitch/
// for the sub/super-harmonic + cepstral + envelope-modulation analysis.
// ---------------------------------------------------------------------------
namespace {

const char* kMpOutDir = "/tmp/ampspring_multipitch";

struct MpMechanism {
  const char* name;
  double washScale;
  bool lfOn;
  bool flutterOn;
  bool spillOn;
  bool clampOn;
  bool absOn;
};

const MpMechanism kMpMechanisms[10] = {
    {"all", 1.0, true, true, true, true, true},
    {"noClamp", 1.0, true, true, true, false, true},
    {"noWash", 0.0, true, true, true, true, true},
    {"noLf", 1.0, false, true, true, true, true},
    {"noFlutter", 1.0, true, false, true, true, true},
    {"noSpill", 1.0, true, true, false, true, true},
    {"tankOnly", 0.0, false, false, false, true, true},
    // Matched pairs for the two-mechanism isolations (bed off so the flutter
    // / LF-pair diffs are not masked by the bed's spectral dominance).
    {"noWashNoFlutter", 0.0, true, false, true, true, true},
    {"noWashNoLf", 0.0, false, true, true, true, true},
    // The wave-2 cluster absorbers OFF (the pre-fix state of the affected
    // models -- the pin's fail-direction validation reads this arm).
    {"noAbs", 1.0, true, true, true, true, false},
};

struct MpKnob {
  const char* name;
  AmpSpringDSP::Params (*make)();
};

AmpSpringDSP::Params mpDef() { return AmpSpringDSP::Params{}; }
AmpSpringDSP::Params mpMid() {
  auto p = AmpSpringDSP::Params{};
  p.drive = 0.5;
  p.predelay = 0.25;
  p.decay = 0.75;
  p.excitation = 0.5;
  p.width = 0.5;
  p.presence = 0.25;
  return p;
}
AmpSpringDSP::Params mpHiDecay() {
  auto p = AmpSpringDSP::Params{};
  p.decay = 1.0;
  return p;
}
AmpSpringDSP::Params mpHiDrive() {
  auto p = AmpSpringDSP::Params{};
  p.drive = 1.0;
  return p;
}
AmpSpringDSP::Params mpTenLo() {
  auto p = AmpSpringDSP::Params{};
  p.tension = 0.0;
  return p;
}
AmpSpringDSP::Params mpTenHi() {
  auto p = AmpSpringDSP::Params{};
  p.tension = 1.0;
  return p;
}

const MpKnob kMpKnobs[6] = {
    {"def", mpDef},   {"mid", mpMid},    {"hiDecay", mpHiDecay},
    {"hiDrive", mpHiDrive}, {"tenLo", mpTenLo}, {"tenHi", mpTenHi},
};

TEST(AmpSpringMultiPitchProbe, DumpRenders) {
  mkdir(kMpOutDir, 0777);
  const auto burstL = makeStimulus(3.0, 1234);
  const auto burstR = makeStimulus(3.0, 5678);
  const auto clickL = makeClick(2.0);
  const std::vector<float> clickR(static_cast<size_t>(2.0 * kFs), 0.0f);

  for (int model = 0; model < AmpSpringDSP::kNumModels; ++model) {
    for (int knob = 0; knob < 6; ++knob) {
      for (const auto& mech : kMpMechanisms) {
        for (int stim = 0; stim < 2; ++stim) {
          const std::vector<float>& srcL = (stim == 0) ? burstL : clickL;
          const std::vector<float>& srcR = (stim == 0) ? burstR : clickR;
          AmpSpringDSP d;
          d.prepare(kFs);
          AmpSpringDSP::Params p = kMpKnobs[knob].make();
          p.model = model;
          d.setParams(p);
          d.washBedTestScale_ = mech.washScale;
          d.lfPairTestOn_ = mech.lfOn;
          d.flutterTestOn_ = mech.flutterOn;
          d.spillTestOn_ = mech.spillOn;
          d.clampTestOn_ = mech.clampOn;
          d.clusterAbsTestOn_ = mech.absOn;
          d.reset();

          juce::AudioBuffer<float> buf(2, kBlock);
          std::vector<float> outL, outR;
          outL.reserve(srcL.size());
          outR.reserve(srcR.size());
          for (size_t off = 0; off < srcL.size();
               off += static_cast<size_t>(kBlock)) {
            const int n =
                static_cast<int>(std::min<size_t>(kBlock, srcL.size() - off));
            buf.clear();
            for (int i = 0; i < n; ++i) {
              buf.setSample(0, i, srcL[off + static_cast<size_t>(i)]);
              buf.setSample(1, i, srcR[off + static_cast<size_t>(i)]);
            }
            d.process(buf);
            for (int i = 0; i < n; ++i) {
              outL.push_back(buf.getSample(0, i));
              outR.push_back(buf.getSample(1, i));
            }
          }
          const std::string name =
              std::string(kMpOutDir) + "/mp_m" + std::to_string(model) +
              "_" + kMpKnobs[knob].name + "_" + mech.name +
              (stim == 0 ? "" : "_ir") + ".wav";
          writeWavFloatStereo(name, outL, outR);
          std::printf("[mp-probe] %s rmsL=%.4f\n", name.c_str(), rmsOf(outL));
        }
      }
    }
  }
}

// ---------------------------------------------------------------------------
// The round-4 ring-modulator characterization (the user's audition feedback:
// a ring-modulator kind of sound, all modes, mostly the low end, near the
// FRONT of the wet). Two-tone intermodulation renders: a sustained two-tone
// (low carrier f1 + high carrier f2) plus a 20 ms two-tone burst (the strike
// front). f1 = 89 Hz is chosen so the f2+-f1 intermod products (3888/4066)
// stay clear of the flutter-rate sidebands at f2+-SR*96/44100 (3872.5/
// 4081.5 at 48k) -- the analyzer can attribute each product family.
// The python side windows FRONT (onset) vs TAIL (steady state) separately and
// measures the sidebands/sum-difference products against the carriers; every
// isolation arm renders so the product source is attributable by difference.
// ---------------------------------------------------------------------------

const char* kImdOutDir = "/tmp/ampspring_imd";

constexpr double kImdF1 = 89.0;    // the low carrier (Hz)
constexpr double kImdF2 = 3977.0;  // the high carrier (Hz)

// The two-tone stimulus: f1 + f2 at half the house burst amplitude each, the
// per-channel phase offsets seeded (independent L/R so the wash bed still
// rides its differential mode -- the house makeStimulus rule). burstMs > 0
// gates the tones to a strike with raised-cosine edges (the rectangular
// gate's sinc splatter would sit right on the +-flutter-rate sidebands the
// analyzer reads); burstMs == 0 is the sustained tone with 5 ms edge fades.
std::vector<float> makeTwoTone(double seconds, unsigned seed, int burstMs) {
  constexpr double kTau = 6.283185307179586;
  const size_t n = static_cast<size_t>(seconds * kFs);
  std::vector<float> in(n, 0.0f);
  std::mt19937 rng(seed);
  std::uniform_real_distribution<float> phase(0.0f, 6.2831853f);
  const double p1 = phase(rng);
  const double p2 = phase(rng);
  const size_t limit =
      burstMs > 0 ? static_cast<size_t>(burstMs * 0.001 * kFs) : n;
  const size_t edgeN =
      static_cast<size_t>((burstMs > 0 ? 0.002 : 0.005) * kFs);
  const double amp = kAmp * 0.5;
  for (size_t i = 0; i < limit && i < n; ++i) {
    const double t = static_cast<double>(i) / kFs;
    double env = 1.0;
    if (i < edgeN) {
      env = 0.5 * (1.0 - std::cos(
                        kTau * static_cast<double>(i) /
                        (2.0 * static_cast<double>(edgeN))));
    } else if (limit - i <= edgeN) {
      env = 0.5 * (1.0 - std::cos(
                        kTau * static_cast<double>(limit - i) /
                        (2.0 * static_cast<double>(edgeN))));
    }
    in[i] = static_cast<float>(amp * env *
        (std::sin(kTau * kImdF1 * t + p1) +
         std::sin(kTau * kImdF2 * t + p2)));
  }
  return in;
}

// The round-4 isolation arms: the suspect mechanisms one at a time (the
// steering ranking -- flutter, wash bed, spill, LF pairs, the attack gate --
// plus the tank-only floor and a matched bed-off flutter pair so the
// flutter diff is not masked by the bed's spectral dominance).
struct ImdMechanism {
  const char* name;
  double washScale;
  bool lfOn;
  bool flutterOn;
  bool spillOn;
  bool clampOn;
  bool absOn;
  bool attackGateOn;
};

const ImdMechanism kImdMechanisms[8] = {
    {"all", 1.0, true, true, true, true, true, true},
    {"noFlutter", 1.0, true, false, true, true, true, true},
    {"noWash", 0.0, true, true, true, true, true, true},
    {"noWashNoFlutter", 0.0, true, false, true, true, true, true},
    {"noSpill", 1.0, true, true, false, true, true, true},
    {"noLf", 1.0, false, true, true, true, true, true},
    {"tankOnly", 0.0, false, false, false, true, true, true},
    {"noAttackGate", 1.0, true, true, true, true, true, false},
};

TEST(AmpSpringIMDProbe, DumpTwoToneRenders) {
  mkdir(kImdOutDir, 0777);
  const std::vector<float> sustL = makeTwoTone(2.0, 1234, 0);
  const std::vector<float> sustR = makeTwoTone(2.0, 5678, 0);
  const std::vector<float> burstL = makeTwoTone(3.0, 1234, 20);
  const std::vector<float> burstR = makeTwoTone(3.0, 5678, 20);
  const MpKnob kImdKnobs[2] = {{"def", mpDef}, {"hiDrive", mpHiDrive}};

  for (int model = 0; model < AmpSpringDSP::kNumModels; ++model) {
    for (int knob = 0; knob < 2; ++knob) {
      for (const auto& mech : kImdMechanisms) {
        for (int stim = 0; stim < 2; ++stim) {
          const std::vector<float>& srcL = (stim == 0) ? sustL : burstL;
          const std::vector<float>& srcR = (stim == 0) ? sustR : burstR;
          AmpSpringDSP d;
          d.prepare(kFs);
          AmpSpringDSP::Params p = kImdKnobs[knob].make();
          p.model = model;
          d.setParams(p);
          d.washBedTestScale_ = mech.washScale;
          d.lfPairTestOn_ = mech.lfOn;
          d.flutterTestOn_ = mech.flutterOn;
          d.spillTestOn_ = mech.spillOn;
          d.clampTestOn_ = mech.clampOn;
          d.clusterAbsTestOn_ = mech.absOn;
          d.attackGateTestOn_ = mech.attackGateOn;
          d.reset();

          juce::AudioBuffer<float> buf(2, kBlock);
          std::vector<float> outL, outR;
          outL.reserve(srcL.size());
          outR.reserve(srcR.size());
          for (size_t off = 0; off < srcL.size();
               off += static_cast<size_t>(kBlock)) {
            const int n =
                static_cast<int>(std::min<size_t>(kBlock, srcL.size() - off));
            buf.clear();
            for (int i = 0; i < n; ++i) {
              buf.setSample(0, i, srcL[off + static_cast<size_t>(i)]);
              buf.setSample(1, i, srcR[off + static_cast<size_t>(i)]);
            }
            d.process(buf);
            for (int i = 0; i < n; ++i) {
              outL.push_back(buf.getSample(0, i));
              outR.push_back(buf.getSample(1, i));
            }
          }
          const std::string name =
              std::string(kImdOutDir) + "/imd_m" + std::to_string(model) +
              "_" + kImdKnobs[knob].name + "_" + mech.name +
              (stim == 0 ? "_sust.wav" : "_burst.wav");
          writeWavFloatStereo(name, outL, outR);
          std::printf("[imd-probe] %s rmsL=%.4f\n", name.c_str(), rmsOf(outL));
        }
      }
    }
  }
}

// ---------------------------------------------------------------------------
// The round-7 audition gallery (the acceptance pivot): six rounds of
// metric/ear divergence -- the user's ear is part of the acceptance now.
// Per-model before/after reference renders, 100% wet (the process() render IS
// the wet path; the wrapper's block-level Mix passes it through fully wet at
// Mix=100%), 48 kHz stereo, factory knobs (the neutral character reference).
// Three stimuli per model, each isolating one perceptual axis:
//   burst     -- the 20 ms noise strike, independent L/R (the house rule):
//                attack + tail decay (the spring "boing", how long it rings).
//   sustained -- a 3 s 440 Hz note, identical L/R: the sustain character and
//                the robotic/modulation quality (the "garbage" test).
//   twotone   -- the 89 + 3977 Hz two-tone, identical L/R: the intermod /
//                ring-mod products (the "rings" test).
// The test is state-agnostic: it writes {model}_{stimulus}.wav under
// GALLERY_OUT (default /tmp/ampspring_gallery). Run it against the before and
// the after build (fixed seeds -> the A/B hears only the DSP difference), then
// stage the two runs as {model}_before_{stim}.wav / {model}_after_{stim}.wav.
// ---------------------------------------------------------------------------

const char* const kGalleryNames[8] = {"snap",  "thud", "clang", "honk",
                                      "bloom", "chime", "rumble", "hush"};

// A sustained sine note with 5 ms edge fades (the rectangular gate's click
// would sit in the spectrum the modulation analysis reads).
std::vector<float> makeSustainedNote(double seconds, double hz, double amp) {
  const size_t n = static_cast<size_t>(seconds * kFs);
  std::vector<float> in(n, 0.0f);
  const size_t edgeN = static_cast<size_t>(0.005 * kFs);
  constexpr double kTau = 6.283185307179586;
  for (size_t i = 0; i < n; ++i) {
    double env = 1.0;
    if (i < edgeN) {
      env = static_cast<double>(i) / static_cast<double>(edgeN);
    } else if (n - i < edgeN) {
      env = static_cast<double>(n - i) / static_cast<double>(edgeN);
    }
    in[i] = static_cast<float>(
        amp * env * std::sin(kTau * hz * static_cast<double>(i) / kFs));
  }
  return in;
}

TEST(AmpSpringAuditionGallery, Render) {
  const char* envDir = std::getenv("GALLERY_OUT");
  const std::string dir = envDir ? envDir : "/tmp/ampspring_gallery";
  mkdir(dir.c_str(), 0777);

  const auto burstL = makeStimulus(3.0, 1234);
  const auto burstR = makeStimulus(3.0, 5678);
  const auto sust = makeSustainedNote(3.0, 440.0, 0.15);
  const auto tt = makeTwoTone(3.0, 1234, 0);  // sustained two-tone

  const char* const stimNames[3] = {"burst", "sustained", "twotone"};
  for (int model = 0; model < AmpSpringDSP::kNumModels; ++model) {
    for (int stim = 0; stim < 3; ++stim) {
      const std::vector<float>& srcL =
          (stim == 0) ? burstL : (stim == 1) ? sust : tt;
      const std::vector<float>& srcR =
          (stim == 0) ? burstR : (stim == 1) ? sust : tt;
      AmpSpringDSP d;
      d.prepare(kFs);
      AmpSpringDSP::Params p = AmpSpringDSP::Params{};  // factory knobs
      p.model = model;
      d.setParams(p);
      d.reset();

      juce::AudioBuffer<float> buf(2, kBlock);
      std::vector<float> outL, outR;
      outL.reserve(srcL.size());
      outR.reserve(srcR.size());
      for (size_t off = 0; off < srcL.size();
           off += static_cast<size_t>(kBlock)) {
        const int n =
            static_cast<int>(std::min<size_t>(kBlock, srcL.size() - off));
        buf.clear();
        for (int i = 0; i < n; ++i) {
          buf.setSample(0, i, srcL[off + static_cast<size_t>(i)]);
          buf.setSample(1, i, srcR[off + static_cast<size_t>(i)]);
        }
        d.process(buf);
        for (int i = 0; i < n; ++i) {
          outL.push_back(buf.getSample(0, i));
          outR.push_back(buf.getSample(1, i));
        }
      }
      const std::string name =
          dir + "/" + kGalleryNames[model] + "_" + stimNames[stim] + ".wav";
      writeWavFloatStereo(name, outL, outR);
      std::printf("[gallery] %s rmsL=%.4f\n", name.c_str(), rmsOf(outL));
    }
  }
}

}  // namespace

// ---------------------------------------------------------------------------
// The item-3 loudness probe: every model x every mix mode at the factory
// defaults and at drive 0.5 (the saturation regime), excited with the house
// noise-burst stimulus (the spring_noise_burst precedent's 50 ms burst,
// independent L/R so the bed rides in its differential mode). The python
// side computes RMS + A-weighted Leq per render and the trim calibration
// reads those tables.
// ---------------------------------------------------------------------------
TEST(AmpSpringNormProbe, DumpLoudness) {
  mkdir("/tmp/ampspring_norm", 0777);
  const auto inL = makeStimulus(2.5, 1234, 50);
  const auto inR = makeStimulus(2.5, 5678, 50);

  for (int model = 0; model < AmpSpringDSP::kNumModels; ++model) {
    for (int mode = 0; mode < AmpSpringDSP::kNumMixModes; ++mode) {
      for (int drive = 0; drive < 2; ++drive) {
        AmpSpringDSP d;
        d.prepare(kFs);
        AmpSpringDSP::Params p;
        p.model = model;
        p.mixMode = mode;
        p.drive = (drive == 0) ? 0.0 : 0.5;
        d.setParams(p);
        d.reset();

        juce::AudioBuffer<float> buf(2, kBlock);
        std::vector<float> outL, outR;
        outL.reserve(inL.size());
        outR.reserve(inR.size());
        for (size_t off = 0; off < inL.size();
             off += static_cast<size_t>(kBlock)) {
          const int n =
              static_cast<int>(std::min<size_t>(kBlock, inL.size() - off));
          buf.clear();
          for (int i = 0; i < n; ++i) {
            buf.setSample(0, i, inL[off + static_cast<size_t>(i)]);
            buf.setSample(1, i, inR[off + static_cast<size_t>(i)]);
          }
          d.process(buf);
          for (int i = 0; i < n; ++i) {
            outL.push_back(buf.getSample(0, i));
            outR.push_back(buf.getSample(1, i));
          }
        }
        const std::string name = std::string("/tmp/ampspring_norm/norm_m") +
                                 std::to_string(model) + "_mix" +
                                 std::to_string(mode) + "_d" +
                                 std::to_string(drive) + ".wav";
        writeWavFloatStereo(name, outL, outR);
        std::printf("[norm-probe] %s rmsL=%.5f\n", name.c_str(), rmsOf(outL));
      }
    }
  }
}

// ---------------------------------------------------------------------------
// The round-8 EAR-DRIVEN ABLATION gallery (the pivot wave). The user auditioned
// the revoiced renders against the pre-revoice pair and hears no difference:
// the cascade's peak normalization re-anchors the audible output (the
// round-5 lesson), so the metric-side fixes stopped tracking the ear. This
// gallery maps the ear onto mechanisms: three models (the complained-about
// pair Bloom + Chime, plus Honk -- the model the user is satisfied with --
// as the clean control), ten one-mechanism-off arms x three stimuli, every
// render at the factory knobs, 100% wet (process() IS the wet path; the
// wrapper's block Mix passes it through at Mix=100%), 48 kHz stereo,
// LEVEL-MATCHED per stimulus type (one RMS target per stim across ALL files
// of that type -- no louder=better bias) with a global peak-ceiling pass so
// no file clips in the player.
//
// Arms (one mechanism off, all others the shipped F state): all_on, no_bed,
// bed_only, no_spill, no_flutter, no_lf_pairs, tank_only, dry_only (the Pre
// mix mode -- the preamp alone), no_peak_norm (the normalization fold off;
// the stability guard sets the loop gain against the raw cascade peak --
// the fixed sensible loop gain), clean_slate (no normalization + no bed +
// no flutter + no spill + no LF pair -- the most honest spring-tank render).
//
// Stimuli (a uniform 4 s render window -- the tail room is part of the
// listen): burst = the house 20 ms noise strike, independent L/R (the
// attack + how long the spring rings); sustained = the 3 s 440 Hz note,
// identical L/R (the sustain character -- the same stimulus the A/C
// audition measured); swell = the 2 s slow noise swell, independent L/R
// (the mechanisms traversed as the level rises; the tail after the swell).
//
// The test writes {model}/{arm}_{stim}.wav + README.txt under ABLATION_OUT
// (default /tmp/ampspring_ablation; the wave stages it into
// dist-win/ampspring-ablation/). The gtest row also pins the invariants the
// ear depends on: 90 finite files, the peak ceiling, and the per-stim
// level-match spread.
// ---------------------------------------------------------------------------

namespace {

const char* const kEarModelDirs[3] = {"honk", "spark", "tock"};
const int kEarModels[3] = {3, 4, 5};  // Honk / Spark / Tock (round-9 roster: slots 4-5 now the variants)

struct EarArm {
  const char* name;
  const char* what;    // the one-line mechanism description (README)
  const char* listen;  // what to listen for (README)
  int mixMode;
  double washScale;
  bool lfOn, flutterOn, spillOn, tankOn, peakNormOn;
};

const EarArm kEarArms[10] = {
    {"all_on", "the shipped factory voice: every mechanism on (the F-state reference)",
     "the current character -- the baseline every other arm is read against",
     1, 1.0, true, true, true, true, true},
    {"no_bed", "the wash bed off; the tank runs alone",
     "whether the dense evolving wash and its pumping live in the bed or the tank",
     1, 0.0, true, true, true, true, true},
    {"bed_only", "the wash bed only; the tank recirculation is off",
     "how much of the sound the bed alone makes -- the layer the tank sits on",
     1, 1.0, true, true, true, false, true},
    {"no_spill", "the inter-channel spill is 0; each channel's loop runs alone",
     "the stereo-width / mono-compatibility effect of the cross-feed",
     1, 1.0, true, true, false, true, true},
    {"no_flutter", "the flutter modulation depth is 0 -- no read wobble at all",
     "the robotic / pumping / ring-mod flavor the wobble carries",
     1, 1.0, true, false, true, true, true},
    {"no_lf_pairs", "the LF resonance pair is off; no tail beat set",
     "the low-end beating / whoop the pair contributes",
     1, 1.0, false, true, true, true, true},
    {"tank_only", "the raw tank cascade: bed + spill + flutter + LF pair all off",
     "the bare spring ring -- the honest tank without its makeup layers",
     1, 0.0, false, false, false, true, true},
    {"dry_only", "the preamp alone (the Pre mix mode); no reverb at all",
     "what the drive stage contributes before the tank",
     0, 1.0, true, true, true, true, true},
    {"no_peak_norm", "the cascade peak-normalization fold off; the stability guard sets the loop gain against the raw cascade peak (the fixed sensible loop gain, 0.20 floor)",
     "whether the revoiced character finally reads differently once the normalization stops re-anchoring the output",
     1, 1.0, true, true, true, true, false},
    {"clean_slate", "no normalization + no bed + no flutter + no spill + no LF pair: the most honest spring-tank render",
     "the purest tank -- everything the makeup layers hide",
     1, 0.0, false, false, false, true, false},
};

const char* const kEarStimNames[3] = {"burst", "sustained", "swell"};
const char* const kEarStimWhat[3] = {
    "20 ms noise strike (independent L/R): the attack + how long the spring rings",
    "3 s 440 Hz note (identical L/R): the sustain character -- the 'garbage' test",
    "2 s slow noise swell (independent L/R): the mechanisms as the level rises + the tail after",
};

constexpr double kEarWindowSec = 4.0;   // the uniform render window
constexpr double kEarTargetRms = 0.1;   // -20 dBFS RMS, per stimulus type
constexpr double kEarPeakCeil = 0.891;  // -1 dBFS: no file clips in the player

// The 2 s slow noise swell: the level rises on a raised cosine over the
// first 1.7 s to the house burst amplitude, holds 0.2 s, then falls on a
// raised cosine over the last 0.1 s -- the mechanisms are traversed slowly
// through their operating range, and the tail after the swell is the
// listen. Independent L/R (the house rule: the wash bed rides its
// differential mode). The remaining window stays silent (the tail room).
std::vector<float> makeSwell(double seconds, unsigned seed) {
  constexpr double kTau = 6.283185307179586;
  std::vector<float> in(static_cast<size_t>(seconds * kFs), 0.0f);
  std::mt19937 rng(seed);
  std::uniform_real_distribution<float> dist(-kAmp, kAmp);
  const size_t swellN = static_cast<size_t>(2.0 * kFs);
  const size_t riseEnd = static_cast<size_t>(1.7 * kFs);
  const size_t holdEnd = static_cast<size_t>(1.9 * kFs);
  for (size_t i = 0; i < swellN && i < in.size(); ++i) {
    double env = 1.0;
    if (i < riseEnd) {
      env = 0.5 * (1.0 - std::cos(kTau * 0.5 * static_cast<double>(i) /
                                  static_cast<double>(riseEnd)));
    } else if (i >= holdEnd) {
      const double fr = static_cast<double>(i - holdEnd) /
                        static_cast<double>(swellN - holdEnd);
      env = 0.5 * (1.0 + std::cos(kTau * 0.5 * fr));
    }
    in[i] = static_cast<float>(dist(rng)) * static_cast<float>(env);
  }
  return in;
}

// One render: the engine at the arm's isolation state over the stimulus
// pair, 512-sample blocks (the house render loop). Returns false if any
// output sample is non-finite (the arm's invariants fail loudly).
bool renderEarArm(int model, const EarArm& arm,
                  const std::vector<float>& inL,
                  const std::vector<float>& inR,
                  std::vector<float>& outL, std::vector<float>& outR) {
  AmpSpringDSP d;
  d.prepare(kFs);
  AmpSpringDSP::Params p;  // the factory knobs (the neutral character reference)
  p.model = model;
  p.mixMode = arm.mixMode;
  // The design-time seam (peakNormTestOn_) MUST be set before setParams --
  // it gates the designCoefs normalization fold; the rest are process-time.
  d.peakNormTestOn_ = arm.peakNormOn;
  d.tankTestOn_ = arm.tankOn;
  d.washBedTestScale_ = arm.washScale;
  d.lfPairTestOn_ = arm.lfOn;
  d.flutterTestOn_ = arm.flutterOn;
  d.spillTestOn_ = arm.spillOn;
  d.setParams(p);
  d.reset();

  juce::AudioBuffer<float> buf(2, kBlock);
  outL.assign(inL.size(), 0.0f);
  outR.assign(inR.size(), 0.0f);
  bool finite = true;
  for (size_t off = 0; off < inL.size();
       off += static_cast<size_t>(kBlock)) {
    const int n =
        static_cast<int>(std::min<size_t>(kBlock, inL.size() - off));
    buf.clear();
    for (int i = 0; i < n; ++i) {
      buf.setSample(0, i, inL[off + static_cast<size_t>(i)]);
      buf.setSample(1, i, inR[off + static_cast<size_t>(i)]);
    }
    d.process(buf);
    for (int i = 0; i < n; ++i) {
      const float sl = buf.getSample(0, i), sr = buf.getSample(1, i);
      if (!std::isfinite(sl) || !std::isfinite(sr)) finite = false;
      outL[off + static_cast<size_t>(i)] = sl;
      outR[off + static_cast<size_t>(i)] = sr;
    }
  }
  return finite;
}

TEST(AmpSpringEarAblationGallery, Render) {
  const char* envDir = std::getenv("ABLATION_OUT");
  const std::string dir = envDir ? envDir : "/tmp/ampspring_ablation";
  mkdir(dir.c_str(), 0777);

  // The stimulus pair per type (the house seeds; sustained is identical
  // L/R -- the same stimulus the A/C audition measured).
  const auto burstL = makeStimulus(kEarWindowSec, 1234);
  const auto burstR = makeStimulus(kEarWindowSec, 5678);
  const auto sust = makeSustainedNote(3.0, 440.0, 0.15);
  std::vector<float> sustLR(static_cast<size_t>(kEarWindowSec * kFs), 0.0f);
  std::copy(sust.begin(), sust.end(), sustLR.begin());
  const auto swellL = makeSwell(kEarWindowSec, 1234);
  const auto swellR = makeSwell(kEarWindowSec, 5678);
  const std::vector<float>* const srcL[3] = {&burstL, &sustLR, &swellL};
  const std::vector<float>* const srcR[3] = {&burstR, &sustLR, &swellR};

  struct EarFile {
    std::string modelDir, armName, stimName;
    int armIdx = 0, stimIdx = 0;
    std::vector<float> l, r;
    double rms = 0.0, peak = 0.0;
  };
  std::vector<EarFile> files;
  files.reserve(3 * 10 * 3);
  int finiteCount = 0;

  for (int m = 0; m < 3; ++m) {
    for (int a = 0; a < 10; ++a) {
      const EarArm& arm = kEarArms[a];
      for (int s = 0; s < 3; ++s) {
        EarFile f;
        f.modelDir = kEarModelDirs[m];
        f.armIdx = a;
        f.armName = kEarArms[a].name;
        f.stimIdx = s;
        f.stimName = kEarStimNames[s];
        const bool finite =
            renderEarArm(kEarModels[m], arm, *srcL[s], *srcR[s], f.l, f.r);
        finiteCount += finite ? 1 : 0;
        double acc = 0.0;
        for (size_t i = 0; i < f.l.size(); ++i) {
          const double lv = static_cast<double>(f.l[i]);
          const double rv = static_cast<double>(f.r[i]);
          acc += 0.5 * (lv * lv + rv * rv);
          f.peak = std::max(f.peak,
                            std::max(std::fabs(lv), std::fabs(rv)));
        }
        f.rms = std::sqrt(acc / static_cast<double>(f.l.size()));
        files.push_back(std::move(f));
      }
    }
  }

  // The level match: one scale per file onto the shared per-stim RMS target,
  // then a global peak-ceiling pass (the scales only ever come DOWN, so the
  // within-stim and cross-stim matching survive; no file clips).
  double maxScaledPeak = 0.0;
  std::vector<double> scales(files.size());
  for (size_t i = 0; i < files.size(); ++i) {
    scales[i] = kEarTargetRms / std::max(files[i].rms, 1e-12);
    maxScaledPeak = std::max(maxScaledPeak, files[i].peak * scales[i]);
  }
  if (maxScaledPeak > kEarPeakCeil) {
    const double factor = kEarPeakCeil / maxScaledPeak;
    for (double& sc : scales) sc *= factor;
  }

  // Write + README. Per-file diagnostics (the sustained renders carry the
  // L/R correlation -- the width-flavor hint for the report).
  std::vector<std::string> readmeLines;
  readmeLines.push_back(
      "AmpSpring ear-driven ablation gallery (pivot wave -- the ear maps onto mechanisms)");
  readmeLines.push_back(
      "Models: honk (the satisfied control), bloom + chime (the complained-about pair).");
  readmeLines.push_back(
      "Every file: factory knobs, 100% wet (process() == the standalone at Mix 100%), 48 kHz stereo, 4 s window.");
  readmeLines.push_back(
      "Level-matched: one RMS target (-20 dBFS) per stimulus type across ALL files of that type (no louder=better bias); a peak-ceiling pass keeps every sample <= -1 dBFS.");
  readmeLines.push_back(
      "Stimuli: burst = 20 ms noise strike (indep L/R); sustained = 3 s 440 Hz note (identical L/R); swell = 2 s slow noise swell (indep L/R) -- each rendered into the 4 s window.");
  readmeLines.push_back("One line per file: <what the arm does> | <stimulus> | <what to listen for>.");
  readmeLines.push_back("");

  int written = 0;
  for (size_t i = 0; i < files.size(); ++i) {
    const EarFile& f = files[i];
    mkdir((dir + "/" + f.modelDir).c_str(), 0777);
    const std::string rel = f.modelDir + "/" + f.armName + "_" + f.stimName + ".wav";
    const std::string path = dir + "/" + rel;
    std::vector<float> sl(f.l.size()), sr(f.r.size());
    for (size_t j = 0; j < f.l.size(); ++j) {
      sl[j] = f.l[j] * static_cast<float>(scales[i]);
      sr[j] = f.r[j] * static_cast<float>(scales[i]);
    }
    writeWavFloatStereo(path, sl, sr);
    ++written;

    // The sustained renders' L/R correlation (the width-flavor hint).
    double corr = 0.0;
    if (f.stimName == std::string("sustained") && f.rms > 1e-12) {
      double lrm = 0.0, lmm = 0.0;
      for (size_t j = 0; j < f.l.size(); ++j) {
        lrm += static_cast<double>(f.l[j]);
        lmm += static_cast<double>(f.r[j]);
      }
      lrm /= static_cast<double>(f.l.size());
      lmm /= static_cast<double>(f.r.size());
      double cov = 0.0, v0 = 0.0, v1 = 0.0;
      for (size_t j = 0; j < f.l.size(); ++j) {
        const double a = static_cast<double>(f.l[j]) - lrm;
        const double b = static_cast<double>(f.r[j]) - lmm;
        cov += a * b;
        v0 += a * a;
        v1 += b * b;
      }
      corr = cov / std::sqrt(v0 * v1 + 1e-30);
      std::printf("[ear-ablation] %s rms=%.5f peak=%.4f lrCorr=%.3f\n",
                  rel.c_str(), f.rms, f.peak, corr);
    } else {
      std::printf("[ear-ablation] %s rms=%.5f peak=%.4f\n", rel.c_str(),
                  f.rms, f.peak);
    }

    readmeLines.push_back(rel + ": " + kEarArms[f.armIdx].what + " | stim: " +
                          kEarStimWhat[f.stimIdx] + " | listen: " +
                          kEarArms[f.armIdx].listen);
  }

  // The README (one line per file).
  {
    FILE* f = fopen((dir + "/README.txt").c_str(), "wb");
    if (f) {
      for (const auto& line : readmeLines) {
        fwrite(line.c_str(), 1, line.size(), f);
        fwrite("\n", 1, 1, f);
      }
      fclose(f);
    }
  }

  // The loop-gain diagnostics the no_peak_norm design reads: the shipped
  // (normalized) loop gain vs the raw-cascade guard-clamped value, per model.
  for (int m = 0; m < 3; ++m) {
    for (int norm = 1; norm >= 0; --norm) {
      AmpSpringDSP d;
      d.prepare(kFs);
      AmpSpringDSP::Params p;
      p.model = kEarModels[m];
      d.peakNormTestOn_ = (norm == 1);
      d.setParams(p);
      std::printf("[ear-ablation] loopgain model=%s peakNorm=%d loopGain=%.4f fullCascadePeak=%.4f\n",
                  kEarModelDirs[m], norm, d.derivedLoopGain(),
                  d.derivedFullCascadePeak());
    }
  }

  // The invariants the ear depends on.
  EXPECT_EQ(90, written);
  EXPECT_EQ(90, finiteCount);
  double maxPeak = 0.0;
  for (size_t i = 0; i < files.size(); ++i) {
    for (float v : files[i].l) {
      maxPeak = std::max(maxPeak, std::fabs(v) * scales[i]);
    }
    for (float v : files[i].r) {
      maxPeak = std::max(maxPeak, std::fabs(v) * scales[i]);
    }
  }
  EXPECT_LE(maxPeak, kEarPeakCeil + 1e-4);
  // The per-stim level match: the scaled RMS spread within each type.
  for (int s = 0; s < 3; ++s) {
    double lo = 1e9, hi = 0.0;
    for (size_t i = 0; i < files.size(); ++i) {
      if (files[i].stimName != kEarStimNames[s]) continue;
      double acc = 0.0;
      for (size_t j = 0; j < files[i].l.size(); ++j) {
        const double lv = static_cast<double>(files[i].l[j]) * scales[i];
        const double rv = static_cast<double>(files[i].r[j]) * scales[i];
        acc += 0.5 * (lv * lv + rv * rv);
      }
      const double rms = std::sqrt(acc / static_cast<double>(files[i].l.size()));
      lo = std::min(lo, rms);
      hi = std::max(hi, rms);
    }
    const double spreadDb = 20.0 * std::log10(hi / lo);
    std::printf("[ear-ablation] stim=%s levelMatchSpreadDb=%.5f\n",
                kEarStimNames[s], spreadDb);
    EXPECT_LE(spreadDb, 0.05);
  }
}

// ---------------------------------------------------------------------------
// The round-8 width-law ablation gallery (the parent hypothesis). The
// persistent ring-mod/robotic artifact is traced to the INTER-CORE STEREO
// DETUNE: the legacy house width law detunes the R tank core's loop by up to
// ~86 samples at the factory width (stereoDetuneSamp_), and two near-identical
// spring cores offset by that much produce a time-varying comb = the
// ring-mod/robotic percept. The gallery renders the five flagged models x
// {all_on, no_detune, detune_off_ms} x {burst, sustained, swell} at 100% wet,
// level-matched: no_detune isolates the detune (the M/S side gain is
// untouched) and detune_off_ms is the decoded M/S fix (identical cores).
//
// Arms:
//   all_on        -- the shipped law at proof time: side gain 2w + the
//                    per-core loop detune (the artifact reference).
//   no_detune     -- the detune term forced to 0; the house M/S side gain (2w)
//                    untouched -- isolates the detune alone.
//   detune_off_ms -- the decoded M/S width law: identical cores (no detune),
//                    the Width knob is the M/S side gain (Verb w; Duck 0.6w +
//                    output trim; Pre mono sum).
//
// Plus the flutter phase-origin diagnostic: with identical cores the tank's
// only inter-channel difference IS the flutter's 120-degree channel-1 offset,
// so the decoded arm is rendered with the flutter shipped (offset) vs in-phase
// on the sustained stimulus (identical L/R) -- if the offset carries the
// inter-channel beating it must be gated/reduced with the detune.
//
// The test writes {model}/{arm}_{stim}.wav + README.txt under DETUNE_OUT
// (default /tmp/ampspring_detune; the wave stages it into
// dist-win/ampspring-detune/). The gtest row also pins the invariants the ear
// depends on: the finite count, the peak ceiling, and the per-stim level-match
// spread.
// ---------------------------------------------------------------------------

const char* const kDetModelDirs[5] = {"spark", "tock", "honk", "snap", "chink"};
const int kDetModels[5] = {4, 5, 3, 0, 6};  // Spark / Tock / Honk / Snap / Chink (round-9 roster)

struct DetuneArm {
  const char* name;
  const char* what;    // the one-line law description (README)
  const char* listen;  // what to listen for (README)
  bool detuneOn;       // stereoDetuneTestOn_
  bool decoded;        // msWidthDecodedTestOn_
};

const DetuneArm kDetuneArms[3] = {
    {"all_on",
     "the shipped law at proof time: M/S side gain 2w + the per-core loop detune (the R core's loop runs longer by the Width knob)",
     "the artifact reference -- the ring-mod/robotic flavor the detune is suspected of",
     true, false},
    {"no_detune",
     "the detune term forced to 0; the house M/S side gain (2w) untouched -- the render isolates the detune alone",
     "whether killing the detune cleans the artifact while the width behavior stays",
     false, false},
    {"detune_off_ms",
     "the decoded M/S width law: identical cores (no detune), the Width knob is the M/S side gain (Verb w; Duck 0.6w + output trim; Pre mono sum)",
     "the candidate fix -- the decoded width character without the inter-core comb",
     true, true},
};

// One render at an explicit width-law isolation state. Every other mechanism
// rides its shipped default (the factory voice). Returns false if any output
// sample is non-finite (the arm's invariants fail loudly).
bool renderWidthArm(int model, int mixMode, bool detuneOn, bool decoded,
                    bool flutterPhaseOffset,
                    const std::vector<float>& inL,
                    const std::vector<float>& inR,
                    std::vector<float>& outL, std::vector<float>& outR) {
  AmpSpringDSP d;
  d.prepare(kFs);
  AmpSpringDSP::Params p;  // the factory knobs (the neutral character reference)
  p.model = model;
  p.mixMode = mixMode;
  // The design-time seams MUST be set before setParams -- they gate
  // designCoefs (the side gain / detune / duck trim are computed there).
  d.stereoDetuneTestOn_ = detuneOn;
  d.msWidthDecodedTestOn_ = decoded;
  d.flutterPhaseOffsetTestOn_ = flutterPhaseOffset;
  d.setParams(p);
  d.reset();

  juce::AudioBuffer<float> buf(2, kBlock);
  outL.assign(inL.size(), 0.0f);
  outR.assign(inR.size(), 0.0f);
  bool finite = true;
  for (size_t off = 0; off < inL.size();
       off += static_cast<size_t>(kBlock)) {
    const int n =
        static_cast<int>(std::min<size_t>(kBlock, inL.size() - off));
    buf.clear();
    for (int i = 0; i < n; ++i) {
      buf.setSample(0, i, inL[off + static_cast<size_t>(i)]);
      buf.setSample(1, i, inR[off + static_cast<size_t>(i)]);
    }
    d.process(buf);
    for (int i = 0; i < n; ++i) {
      const float sl = buf.getSample(0, i), sr = buf.getSample(1, i);
      if (!std::isfinite(sl) || !std::isfinite(sr)) finite = false;
      outL[off + static_cast<size_t>(i)] = sl;
      outR[off + static_cast<size_t>(i)] = sr;
    }
  }
  return finite;
}

TEST(AmpSpringDetuneAblationGallery, Render) {
  const char* envDir = std::getenv("DETUNE_OUT");
  const std::string dir = envDir ? envDir : "/tmp/ampspring_detune";
  mkdir(dir.c_str(), 0777);

  // The stimulus pair per type (the house seeds; sustained is identical
  // L/R -- the same stimulus the A/C audition measured).
  const auto burstL = makeStimulus(kEarWindowSec, 1234);
  const auto burstR = makeStimulus(kEarWindowSec, 5678);
  const auto sust = makeSustainedNote(3.0, 440.0, 0.15);
  std::vector<float> sustLR(static_cast<size_t>(kEarWindowSec * kFs), 0.0f);
  std::copy(sust.begin(), sust.end(), sustLR.begin());
  const auto swellL = makeSwell(kEarWindowSec, 1234);
  const auto swellR = makeSwell(kEarWindowSec, 5678);
  const std::vector<float>* const srcL[3] = {&burstL, &sustLR, &swellL};
  const std::vector<float>* const srcR[3] = {&burstR, &sustLR, &swellR};

  struct DetuneFile {
    std::string modelDir, name;  // {arm}_{stim} or diag_flutter_{phase}_{stim}
    int stimIdx = 0;             // 0 burst / 1 sustained / 2 swell (level-match group)
    bool diag = false;
    std::vector<float> l, r;
    double rms = 0.0, peak = 0.0;
  };
  std::vector<DetuneFile> files;
  files.reserve(5 * 3 * 3 + 5 * 2);
  int finiteCount = 0;

  // The main gallery: 5 models x 3 arms x 3 stimuli (Verb mode -- the mode
  // the artifact lives in and the only mode the detune touches).
  for (int m = 0; m < 5; ++m) {
    for (int a = 0; a < 3; ++a) {
      const DetuneArm& arm = kDetuneArms[a];
      for (int s = 0; s < 3; ++s) {
        DetuneFile f;
        f.modelDir = kDetModelDirs[m];
        f.name = std::string(arm.name) + "_" + kEarStimNames[s];
        f.stimIdx = s;
        const bool finite = renderWidthArm(kDetModels[m], 1, arm.detuneOn,
                                           arm.decoded, true,
                                           *srcL[s], *srcR[s], f.l, f.r);
        finiteCount += finite ? 1 : 0;
        files.push_back(std::move(f));
      }
    }
  }

  // The flutter phase-origin diagnostic: the decoded arm (the fix) with the
  // flutter shipped (120-deg offset) vs in-phase, on the sustained stimulus
  // (identical L/R -- with identical cores the tank's only inter-channel
  // difference is the flutter phase origin).
  for (int m = 0; m < 5; ++m) {
    for (int ph = 0; ph < 2; ++ph) {
      DetuneFile f;
      f.modelDir = kDetModelDirs[m];
      f.name = std::string("diag_flutter_") +
               (ph == 0 ? "offset" : "aligned") + "_sustained";
      f.stimIdx = 1;
      f.diag = true;
      const bool finite =
          renderWidthArm(kDetModels[m], 1, true, true, ph == 0,
                         sustLR, sustLR, f.l, f.r);
      finiteCount += finite ? 1 : 0;
      files.push_back(std::move(f));
    }
  }

  // Per-file RMS/peak.
  for (auto& f : files) {
    double acc = 0.0;
    for (size_t i = 0; i < f.l.size(); ++i) {
      const double lv = static_cast<double>(f.l[i]);
      const double rv = static_cast<double>(f.r[i]);
      acc += 0.5 * (lv * lv + rv * rv);
      f.peak = std::max(f.peak, std::max(std::fabs(lv), std::fabs(rv)));
    }
    f.rms = std::sqrt(acc / static_cast<double>(f.l.size()));
  }

  // The level match: one scale per file onto the shared per-stim RMS target,
  // then a global peak-ceiling pass (the scales only ever come DOWN, so the
  // within-stim and cross-stim matching survive; no file clips).
  double maxScaledPeak = 0.0;
  std::vector<double> scales(files.size());
  for (size_t i = 0; i < files.size(); ++i) {
    scales[i] = kEarTargetRms / std::max(files[i].rms, 1e-12);
    maxScaledPeak = std::max(maxScaledPeak, files[i].peak * scales[i]);
  }
  if (maxScaledPeak > kEarPeakCeil) {
    const double factor = kEarPeakCeil / maxScaledPeak;
    for (double& sc : scales) sc *= factor;
  }

  // Write + README.
  std::vector<std::string> readmeLines;
  readmeLines.push_back(
      "AmpSpring round-8 width-law ablation gallery (the parent hypothesis: the inter-core stereo detune).");
  readmeLines.push_back(
      "Models: bloom, chime, honk, snap, rumble (the five flagged across the fix rounds).");
  readmeLines.push_back(
      "Every file: factory knobs, 100% wet (process() == the standalone at Mix 100%), 48 kHz stereo, 4 s window, Verb mode.");
  readmeLines.push_back(
      "Level-matched: one RMS target (-20 dBFS) per stimulus type across ALL files of that type; a peak-ceiling pass keeps every sample <= -1 dBFS.");
  readmeLines.push_back(
      "Stimuli: burst = 20 ms noise strike (indep L/R); sustained = 3 s 440 Hz note (identical L/R); swell = 2 s slow noise swell (indep L/R) -- each rendered into the 4 s window.");
  readmeLines.push_back("");
  readmeLines.push_back("Arms (the width law under test):");
  for (int a = 0; a < 3; ++a) {
    readmeLines.push_back(std::string("  ") + kDetuneArms[a].name + " -- " +
                          kDetuneArms[a].what);
    readmeLines.push_back(std::string("      listen: ") + kDetuneArms[a].listen);
  }
  readmeLines.push_back("");
  readmeLines.push_back(
      "Diagnostics (diag_flutter_*): the decoded arm with the flutter shipped (120-deg channel-1 offset) vs in-phase, on the sustained stimulus -- with identical cores the tank's only inter-channel difference is the flutter phase origin.");
  readmeLines.push_back("");
  readmeLines.push_back("One line per file: <path> | <arm>.");
  readmeLines.push_back("");

  int written = 0;
  for (size_t i = 0; i < files.size(); ++i) {
    const DetuneFile& f = files[i];
    mkdir((dir + "/" + f.modelDir).c_str(), 0777);
    const std::string rel = f.modelDir + "/" + f.name + ".wav";
    std::vector<float> sl(f.l.size()), sr(f.r.size());
    for (size_t j = 0; j < f.l.size(); ++j) {
      sl[j] = f.l[j] * static_cast<float>(scales[i]);
      sr[j] = f.r[j] * static_cast<float>(scales[i]);
    }
    writeWavFloatStereo(dir + "/" + rel, sl, sr);
    ++written;
    readmeLines.push_back(rel + " | " + f.name);
    std::printf("[detune-gallery] wrote %s rms=%.4f peak=%.4f scale=%.4f\n",
                rel.c_str(), files[i].rms, files[i].peak, scales[i]);
  }

  // The README.
  {
    FILE* f = fopen((dir + "/README.txt").c_str(), "wb");
    if (f) {
      for (const auto& line : readmeLines) {
        fwrite(line.c_str(), 1, line.size(), f);
        fwrite("\n", 1, 1, f);
      }
      fclose(f);
    }
  }

  // The invariants the ear depends on.
  const int expectedFiles = 5 * 3 * 3 + 5 * 2;
  EXPECT_EQ(expectedFiles, written);
  EXPECT_EQ(expectedFiles, finiteCount);
  double maxPeak = 0.0;
  for (size_t i = 0; i < files.size(); ++i) {
    for (float v : files[i].l) maxPeak = std::max(maxPeak, std::fabs(v) * scales[i]);
    for (float v : files[i].r) maxPeak = std::max(maxPeak, std::fabs(v) * scales[i]);
  }
  EXPECT_LE(maxPeak, kEarPeakCeil + 1e-4);
  // The per-stim level match: the scaled RMS spread within each type.
  for (int s = 0; s < 3; ++s) {
    double lo = 1e9, hi = 0.0;
    for (size_t i = 0; i < files.size(); ++i) {
      if (files[i].stimIdx != s) continue;
      double acc = 0.0;
      for (size_t j = 0; j < files[i].l.size(); ++j) {
        const double lv = static_cast<double>(files[i].l[j]) * scales[i];
        const double rv = static_cast<double>(files[i].r[j]) * scales[i];
        acc += 0.5 * (lv * lv + rv * rv);
      }
      const double rms = std::sqrt(acc / static_cast<double>(files[i].l.size()));
      lo = std::min(lo, rms);
      hi = std::max(hi, rms);
    }
    const double spreadDb = 20.0 * std::log10(hi / lo);
    std::printf("[detune-gallery] stim=%s levelMatchSpreadDb=%.5f\n",
                kEarStimNames[s], spreadDb);
    EXPECT_LE(spreadDb, 0.05);
  }
}

// ---------------------------------------------------------------------------
// The round-8 A/B pair: the artifact the user heard through all seven fix
// rounds (before_detune: the house width law -- M/S side gain 2w + the
// per-core loop detune + the flutter's 120-deg channel-1 offset) against the
// decoded M/S width (after_ms: identical cores, the Width knob is the M/S
// side gain, flutter in-phase). The six models flagged across the rounds
// (the five + Clang), the same three stimuli and the same level matching as
// the ablation gallery -- the pair the user's ear auditions before the round
// lands. Verb mode, 100% wet, 4 s window, 48 kHz stereo.
// ---------------------------------------------------------------------------

const char* const kMSModelDirs[6] = {"spark", "tock", "honk", "snap",
                                     "chink", "clang"};
const int kMSModels[6] = {4, 5, 3, 0, 6, 2};  // Spark/Tock/Honk/Snap/Chink/Clang (round-9 roster)

struct MSArm {
  const char* name;
  const char* what;    // the one-line law description (README)
  const char* listen;  // what to listen for (README)
  bool detuneOn;       // stereoDetuneTestOn_
  bool decoded;        // msWidthDecodedTestOn_
  bool flutterOffset;  // flutterPhaseOffsetTestOn_
};

const MSArm kMSArms[2] = {
    {"before_detune",
     "the round-7 shipped law: M/S side gain 2w + the per-core loop detune (the R core's tank loop runs longer by the Width knob) + the flutter's 120-deg channel-1 offset",
     "the artifact reference -- the ring-mod/robotic flavor heard through all seven rounds",
     true, false, true},
    {"after_ms",
     "the round-8 decoded M/S width: identical cores (no detune), the Width knob is the M/S side gain (Verb w; Duck 0.6w + output trim; Pre mono sum), flutter in-phase",
     "the fix -- the decoded width character without the inter-core comb",
     true, true, false},
};

TEST(AmpSpringMSWidthGallery, ABRenders) {
  const char* envDir = std::getenv("MSWIDTH_OUT");
  const std::string dir = envDir ? envDir : "/tmp/ampspring_mswidth";
  mkdir(dir.c_str(), 0777);

  // The same stimulus pair + windows as the ablation gallery.
  const auto burstL = makeStimulus(kEarWindowSec, 1234);
  const auto burstR = makeStimulus(kEarWindowSec, 5678);
  const auto sust = makeSustainedNote(3.0, 440.0, 0.15);
  std::vector<float> sustLR(static_cast<size_t>(kEarWindowSec * kFs), 0.0f);
  std::copy(sust.begin(), sust.end(), sustLR.begin());
  const auto swellL = makeSwell(kEarWindowSec, 1234);
  const auto swellR = makeSwell(kEarWindowSec, 5678);
  const std::vector<float>* const srcL[3] = {&burstL, &sustLR, &swellL};
  const std::vector<float>* const srcR[3] = {&burstR, &sustLR, &swellR};

  struct MSFile {
    std::string modelDir, name;  // {arm}_{stim}
    int stimIdx = 0;             // 0 burst / 1 sustained / 2 swell (level-match group)
    std::vector<float> l, r;
    double rms = 0.0, peak = 0.0;
  };
  std::vector<MSFile> files;
  files.reserve(6 * 2 * 3);
  int finiteCount = 0;

  // 6 models x 2 arms x 3 stimuli (Verb mode -- the mode the artifact lives
  // in and the only mode the detune touches).
  for (int m = 0; m < 6; ++m) {
    for (int a = 0; a < 2; ++a) {
      const MSArm& arm = kMSArms[a];
      for (int s = 0; s < 3; ++s) {
        MSFile f;
        f.modelDir = kMSModelDirs[m];
        f.name = std::string(arm.name) + "_" + kEarStimNames[s];
        f.stimIdx = s;
        const bool finite = renderWidthArm(kMSModels[m], 1, arm.detuneOn,
                                           arm.decoded, arm.flutterOffset,
                                           *srcL[s], *srcR[s], f.l, f.r);
        finiteCount += finite ? 1 : 0;
        files.push_back(std::move(f));
      }
    }
  }

  // Per-file RMS/peak.
  for (auto& f : files) {
    double acc = 0.0;
    for (size_t i = 0; i < f.l.size(); ++i) {
      const double lv = static_cast<double>(f.l[i]);
      const double rv = static_cast<double>(f.r[i]);
      acc += 0.5 * (lv * lv + rv * rv);
      f.peak = std::max(f.peak, std::max(std::fabs(lv), std::fabs(rv)));
    }
    f.rms = std::sqrt(acc / static_cast<double>(f.l.size()));
  }

  // The level match: one scale per file onto the shared per-stim RMS target,
  // then a global peak-ceiling pass (the scales only ever come DOWN, so the
  // within-stim and cross-stim matching survive; no file clips).
  double maxScaledPeak = 0.0;
  std::vector<double> scales(files.size());
  for (size_t i = 0; i < files.size(); ++i) {
    scales[i] = kEarTargetRms / std::max(files[i].rms, 1e-12);
    maxScaledPeak = std::max(maxScaledPeak, files[i].peak * scales[i]);
  }
  if (maxScaledPeak > kEarPeakCeil) {
    const double factor = kEarPeakCeil / maxScaledPeak;
    for (double& sc : scales) sc *= factor;
  }

  // Write + README.
  std::vector<std::string> readmeLines;
  readmeLines.push_back(
      "AmpSpring round-8 M/S width A/B gallery (before: the inter-core detune -- after: the decoded M/S width).");
  readmeLines.push_back(
      "Models: bloom, chime, honk, snap, rumble, clang (the six flagged across the fix rounds).");
  readmeLines.push_back(
      "Every file: factory knobs, 100% wet (process() == the standalone at Mix 100%), 48 kHz stereo, 4 s window, Verb mode.");
  readmeLines.push_back(
      "Level-matched: one RMS target (-20 dBFS) per stimulus type across ALL files of that type; a peak-ceiling pass keeps every sample <= -1 dBFS.");
  readmeLines.push_back(
      "Stimuli: burst = 20 ms noise strike (indep L/R); sustained = 3 s 440 Hz note (identical L/R); swell = 2 s slow noise swell (indep L/R) -- each rendered into the 4 s window.");
  readmeLines.push_back("");
  readmeLines.push_back("The A/B pair (the width law under test):");
  for (int a = 0; a < 2; ++a) {
    readmeLines.push_back(std::string("  ") + kMSArms[a].name + " -- " +
                          kMSArms[a].what);
    readmeLines.push_back(std::string("      listen: ") + kMSArms[a].listen);
  }
  readmeLines.push_back("");
  readmeLines.push_back(
      "What changed in after_ms: the two tank cores are identical (the per-core loop detune is gone), the Width knob now drives the M/S side gain instead, and the flutter runs in-phase on both channels. The inter-channel comb interference -- the ring-mod/robotic flavor -- is gone; the width character (the stereo spread at high Width) remains, now as a clean M/S image.");
  readmeLines.push_back("");
  readmeLines.push_back("One line per file: <path> | <arm>.");
  readmeLines.push_back("");

  int written = 0;
  for (size_t i = 0; i < files.size(); ++i) {
    const MSFile& f = files[i];
    mkdir((dir + "/" + f.modelDir).c_str(), 0777);
    const std::string rel = f.modelDir + "/" + f.name + ".wav";
    std::vector<float> sl(f.l.size()), sr(f.r.size());
    for (size_t j = 0; j < f.l.size(); ++j) {
      sl[j] = f.l[j] * static_cast<float>(scales[i]);
      sr[j] = f.r[j] * static_cast<float>(scales[i]);
    }
    writeWavFloatStereo(dir + "/" + rel, sl, sr);
    ++written;
    readmeLines.push_back(rel + " | " + f.name);
    std::printf("[ms-gallery] wrote %s rms=%.4f peak=%.4f scale=%.4f\n",
                rel.c_str(), files[i].rms, files[i].peak, scales[i]);
  }

  // The README.
  {
    FILE* f = fopen((dir + "/README.txt").c_str(), "wb");
    if (f) {
      for (const auto& line : readmeLines) {
        fwrite(line.c_str(), 1, line.size(), f);
        fwrite("\n", 1, 1, f);
      }
      fclose(f);
    }
  }

  // The invariants the ear depends on.
  const int expectedFiles = 6 * 2 * 3;
  EXPECT_EQ(expectedFiles, written);
  EXPECT_EQ(expectedFiles, finiteCount);
  double maxPeak = 0.0;
  for (size_t i = 0; i < files.size(); ++i) {
    for (float v : files[i].l) maxPeak = std::max(maxPeak, std::fabs(v) * scales[i]);
    for (float v : files[i].r) maxPeak = std::max(maxPeak, std::fabs(v) * scales[i]);
  }
  EXPECT_LE(maxPeak, kEarPeakCeil + 1e-4);
  // The per-stim level match: the scaled RMS spread within each type.
  for (int s = 0; s < 3; ++s) {
    double lo = 1e9, hi = 0.0;
    for (size_t i = 0; i < files.size(); ++i) {
      if (files[i].stimIdx != s) continue;
      double acc = 0.0;
      for (size_t j = 0; j < files[i].l.size(); ++j) {
        const double lv = static_cast<double>(files[i].l[j]) * scales[i];
        const double rv = static_cast<double>(files[i].r[j]) * scales[i];
        acc += 0.5 * (lv * lv + rv * rv);
      }
      const double rms = std::sqrt(acc / static_cast<double>(files[i].l.size()));
      lo = std::min(lo, rms);
      hi = std::max(hi, rms);
    }
    const double spreadDb = 20.0 * std::log10(hi / lo);
    std::printf("[ms-gallery] stim=%s levelMatchSpreadDb=%.5f\n",
                kEarStimNames[s], spreadDb);
    EXPECT_LE(spreadDb, 0.05);
  }
}

// ---------------------------------------------------------------------------
// The round-9 ROSTER gallery: the current eight tank models x the three ear
// stimuli, factory knobs, 100% wet, level-matched per stimulus (the house
// pattern). Run before and after a roster change it is the A/B record: the
// replaced models' renders (before) vs the variants' (after), the kept models
// as the reference. The per-file raw-float hash (printed, pre-scale) is the
// byte-identity proof for untouched rows: identical rows + identical engine
// => identical hash across runs. The directory names come from the name
// table, so a rename separates the before/after dirs naturally.
// ---------------------------------------------------------------------------

TEST(AmpSpringRosterGallery, RenderCurrent) {
  const char* envDir = std::getenv("ROSTER_OUT");
  const std::string dir = envDir ? envDir : "/tmp/ampspring_roster";
  mkdir(dir.c_str(), 0777);

  // The same stimulus pair + windows as the ablation galleries.
  const auto burstL = makeStimulus(kEarWindowSec, 1234);
  const auto burstR = makeStimulus(kEarWindowSec, 5678);
  const auto sust = makeSustainedNote(3.0, 440.0, 0.15);
  std::vector<float> sustLR(static_cast<size_t>(kEarWindowSec * kFs), 0.0f);
  std::copy(sust.begin(), sust.end(), sustLR.begin());
  const auto swellL = makeSwell(kEarWindowSec, 1234);
  const auto swellR = makeSwell(kEarWindowSec, 5678);
  const std::vector<float>* const srcL[3] = {&burstL, &sustLR, &swellL};
  const std::vector<float>* const srcR[3] = {&burstR, &sustLR, &swellR};

  struct RosterFile {
    std::string modelDir, name;
    int stimIdx = 0;  // 0 burst / 1 sustained / 2 swell (level-match group)
    std::vector<float> l, r;
    double rms = 0.0, peak = 0.0;
    uint64_t rawHash = 0;
  };
  std::vector<RosterFile> files;
  files.reserve(static_cast<size_t>(AmpSpringDSP::kNumModels) * 3);
  int finiteCount = 0;

  for (int m = 0; m < AmpSpringDSP::kNumModels; ++m) {
    for (int s = 0; s < 3; ++s) {
      RosterFile f;
      f.modelDir = ampspring::asModelName(m);
      f.name = std::string("cur_") + kEarStimNames[s];
      f.stimIdx = s;
      // The shipped width law (the round-8 decoded arm): the gallery records
      // the shipped state, not a seam sweep.
      const bool finite = renderWidthArm(m, 1, true, true, false,
                                         *srcL[s], *srcR[s], f.l, f.r);
      finiteCount += finite ? 1 : 0;
      // FNV-1a over the raw float bytes (pre-scale): the byte-identity proof.
      uint64_t h = 1469598103934665603ull;
      for (const std::vector<float>* chp : {&f.l, &f.r}) {
        for (float v : *chp) {
          const unsigned char* b = reinterpret_cast<const unsigned char*>(&v);
          for (int k = 0; k < 4; ++k) { h ^= b[k]; h *= 1099511628211ull; }
        }
      }
      f.rawHash = h;
      files.push_back(std::move(f));
    }
  }

  // Per-file RMS/peak.
  for (auto& f : files) {
    double acc = 0.0;
    for (size_t i = 0; i < f.l.size(); ++i) {
      const double lv = static_cast<double>(f.l[i]);
      const double rv = static_cast<double>(f.r[i]);
      acc += 0.5 * (lv * lv + rv * rv);
      f.peak = std::max(f.peak, std::max(std::fabs(lv), std::fabs(rv)));
    }
    f.rms = std::sqrt(acc / static_cast<double>(f.l.size()));
  }

  // The level match: one scale per file onto the shared per-stim RMS target,
  // then a global peak-ceiling pass (the house pattern).
  double maxScaledPeak = 0.0;
  std::vector<double> scales(files.size());
  for (size_t i = 0; i < files.size(); ++i) {
    scales[i] = kEarTargetRms / std::max(files[i].rms, 1e-12);
    maxScaledPeak = std::max(maxScaledPeak, files[i].peak * scales[i]);
  }
  if (maxScaledPeak > kEarPeakCeil) {
    const double factor = kEarPeakCeil / maxScaledPeak;
    for (double& sc : scales) sc *= factor;
  }

  // Write + README.
  std::vector<std::string> readmeLines;
  readmeLines.push_back(
      "AmpSpring round-9 roster gallery: the current eight tank models x three stimuli.");
  readmeLines.push_back(
      "Factory knobs, 100% wet (process() == the standalone at Mix 100%), 48 kHz stereo, 4 s window, Verb mode.");
  readmeLines.push_back(
      "Level-matched: one RMS target (-20 dBFS) per stimulus type; a peak-ceiling pass keeps every sample <= -1 dBFS.");
  readmeLines.push_back(
      "Stimuli: burst = 20 ms noise strike (indep L/R); sustained = 3 s 440 Hz note (identical L/R); swell = 2 s slow noise swell (indep L/R).");
  readmeLines.push_back("");
  readmeLines.push_back(
      "One line per file: <path> | <model>. (The run log carries each file's pre-scale raw hash -- the byte-identity record for untouched rows.)");
  readmeLines.push_back("");

  const int expectedFiles = AmpSpringDSP::kNumModels * 3;
  int written = 0;
  for (size_t i = 0; i < files.size(); ++i) {
    const RosterFile& f = files[i];
    mkdir((dir + "/" + f.modelDir).c_str(), 0777);
    const std::string rel = f.modelDir + "/" + f.name + ".wav";
    std::vector<float> sl(f.l.size()), sr(f.r.size());
    for (size_t j = 0; j < f.l.size(); ++j) {
      sl[j] = f.l[j] * static_cast<float>(scales[i]);
      sr[j] = f.r[j] * static_cast<float>(scales[i]);
    }
    writeWavFloatStereo(dir + "/" + rel, sl, sr);
    ++written;
    readmeLines.push_back(rel + " | " + f.modelDir);
    std::printf("[roster-gallery] wrote %s hash=%016llx rms=%.6f peak=%.6f scale=%.6f\n",
                rel.c_str(), static_cast<unsigned long long>(f.rawHash),
                files[i].rms, files[i].peak, scales[i]);
  }

  // The README.
  {
    FILE* f = fopen((dir + "/README.txt").c_str(), "wb");
    if (f) {
      for (const auto& line : readmeLines) {
        fwrite(line.c_str(), 1, line.size(), f);
        fwrite("\n", 1, 1, f);
      }
      fclose(f);
    }
  }

  // The invariants.
  EXPECT_EQ(expectedFiles, written);
  EXPECT_EQ(expectedFiles, finiteCount);
  double maxPeak = 0.0;
  for (size_t i = 0; i < files.size(); ++i) {
    for (float v : files[i].l) maxPeak = std::max(maxPeak, std::fabs(v) * scales[i]);
    for (float v : files[i].r) maxPeak = std::max(maxPeak, std::fabs(v) * scales[i]);
  }
  EXPECT_LE(maxPeak, kEarPeakCeil + 1e-4);
  for (int s = 0; s < 3; ++s) {
    double lo = 1e9, hi = 0.0;
    for (size_t i = 0; i < files.size(); ++i) {
      if (files[i].stimIdx != s) continue;
      double acc = 0.0;
      for (size_t j = 0; j < files[i].l.size(); ++j) {
        const double lv = static_cast<double>(files[i].l[j]) * scales[i];
        const double rv = static_cast<double>(files[i].r[j]) * scales[i];
        acc += 0.5 * (lv * lv + rv * rv);
      }
      const double rms = std::sqrt(acc / static_cast<double>(files[i].l.size()));
      lo = std::min(lo, rms);
      hi = std::max(hi, rms);
    }
    const double spreadDb = 20.0 * std::log10(hi / lo);
    std::printf("[roster-gallery] stim=%s levelMatchSpreadDb=%.5f\n",
                kEarStimNames[s], spreadDb);
    EXPECT_LE(spreadDb, 0.05);
  }
}

}  // namespace

}  // namespace