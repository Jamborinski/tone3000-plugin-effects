// EpTapeDSP.cpp — the EP Tape stereo tape-echo engine.
//
// Every comment here describes FUNCTION only (house de-brand rule: no
// vendor/product/circuit provenance anywhere in shipped code). The signal
// flow, control laws and threading contract are documented on the class in
// EpTapeDSP.h; this file is the per-sample implementation.
//
// Real-time contract: process() allocates nothing and takes no locks — every
// buffer (the two tape rings, the sound-on-sound loop rings, the hum/noise
// tables) is armed in prepare(), and every filter is a fixed-order streaming
// form. setParams() runs on the message thread and is the only place
// coefficients are redesigned.
//
// Reuse provenance (house-approved code, generic vocabulary):
//   - the bounded soft-clip law + the DC-blocker one-pole form: the
//     AmpSpring house saturation + coupling idioms;
//   - the tanh saturation on the feedback path: the TapeEcho saturation
//     idiom (plain tanh core, shared asymptote ceiling);
//   - the push-then-pop delay-line read order + the deterministic LCG: the
//     TapeEcho transport idiom;
//   - the two-pole smoother bank form + the ~20 ms slew: the AmpSpring
//     post-filter glide idiom;
//   - the mode-axis save contract + setParamsFromState alias: the AmpSpring
//     pattern.

#include "EpTapeDSP.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;

double dbToLinear(double db) { return std::pow(10.0, db / 20.0); }

// The meter floor (-60 dBFS) — the house meter domain.
constexpr double kMeterFloorDb = -60.0;

// The tape-saturation drive + asymptote ceiling on the feedback path (the
// TapeEcho saturation idiom): the loop read is pushed into the tanh knee so
// the self-oscillation saturates musically instead of clipping hard.
constexpr double kSatDrive = 1.5;
constexpr double kSatCeil = 1.6;

// The hard safety clip inside the feedback loop: beyond this the loop gain
// collapses (the bounded-feedback law — self-oscillation stays musical,
// never NaN/Inf).
constexpr double kLoopSafetyClip = 8.0;

// The in-loop bandpass centre/Q (the bounded-feedback law: the loop is
// band-limited so no knob extreme can drive a DC or Nyquist limit cycle).
constexpr double kLoopBpHz = 800.0;
constexpr double kLoopBpQ = 0.7;

// The tone-bank corners (Hz): the bass shelf and the treble shelf.
constexpr double kToneBassHz = 100.0;
constexpr double kToneTrebleHz = 3300.0;

// The head-gap lowpass: 4.5 kHz at the factory, dropping to 2.6 kHz on a
// fully worn tape (the AGE darkness law).
constexpr double kHeadGapHz = 4500.0;
constexpr double kHeadGapHzWorn = 2600.0;

// The capture smoother (a one-pole lowpass on the record write, the
// click-guard): a transparent ~8 kHz corner so it guards clicks without
// sinking the audible band. (It was a 0.5 ms time constant = a 318 Hz pole,
// which attenuated the wet leg -10 dB at 1 kHz and broke the unity-at-defaults
// contract; the tone bank's BASS/TREBLE + the head-gap LP own the darkness.)
constexpr double kCaptureSmoothHz = 8000.0;

// The transport wobble laws (the varispeed texture): a slow wow (0.7 Hz,
// 0.3 % of the delay) and a fast flutter (5.5 Hz, 0.05 %), both wear-scaled.
constexpr double kWowHz = 0.7;
constexpr double kFlutterHz = 5.5;
constexpr double kWowDepth = 0.003;
constexpr double kFlutterDepth = 0.0005;

// The wet-path calibration trim: at the factory faces (record 0.707, volume
// 1.0, mix 50 %) the wet leg renders a quiet sine at unity RMS (the
// loudness-regression contract). The capture chain passes
// record(0.707) x the -5 dB stage(0.5623); this constant closes the product
// to unity at the factory point.
constexpr double kWetCalibTrim = 2.5198;  // 1 / (0.707 * 0.562341), rounded

// The character level makeups live in EpTapeRanges.h's kEpPreampVoicings
// table now (the modes wave moved the design points there): the Early row
// keeps the 2026-12 UI-tweak-wave calibration (makeup 0.9232 = 10^(-0.697/20)
// -- the LEVEL-ONLY trim that matched the +0.697 dB hotter Early front end
// to Late at the 1 kHz calibration point, measured spread 0.708 dB), and the
// appended characters each carry their own calibrated makeup.

// The tape hiss lowpass corner (Hz) — the bed's spectral tilt.
constexpr double kHissLpHz = 6000.0;

// The bed levels at 100 % NOISE: the hum + hiss amplitudes (the spec's
// "adds 60 Hz + hiss"; the absolute levels are house-derived so the bed is
// audible but never dominant).
constexpr double kHumAmp = 0.02;
constexpr double kHissAmp = 0.004;

// The pan cross-matrix legs: MAIN -> L (0.7071) + R cross (0.2929);
// AUX -> R (0.7071) + L cross (0.2929) — the dual-transport stereo spread.
constexpr double kPanMain = 0.7071;
constexpr double kPanCross = 0.2929;

}  // namespace

// ---------------------------------------------------------------------------
// The RBJ biquad designers (the tone bank + the in-loop bandpass).
// ---------------------------------------------------------------------------
void EpTapeDSP::writeLowShelf(Biquad& q, double hz, double gainDb, double sr) {
  constexpr double qVal = 0.707;
  const double A = std::pow(10.0, gainDb / 40.0);
  const double w = kTwoPi * std::min(hz, sr * 0.24) / sr;
  const double cw = std::cos(w), sw = std::sin(w);
  const double alpha = sw / (2.0 * qVal);
  const double sqA = 2.0 * std::sqrt(A);
  const double b0 = A * (A + 1.0 - (A - 1.0) * cw + sqA * alpha);
  const double b1 = 2.0 * A * (A - 1.0 - (A + 1.0) * cw);
  const double b2 = A * (A + 1.0 - (A - 1.0) * cw - sqA * alpha);
  const double a0 = A + 1.0 + (A - 1.0) * cw + sqA * alpha;
  q.b0 = b0 / a0; q.b1 = b1 / a0; q.b2 = b2 / a0;
  q.a1 = (-2.0 * (A - 1.0 + (A + 1.0) * cw)) / a0;
  q.a2 = (A + 1.0 + (A - 1.0) * cw - sqA * alpha) / a0;
}

void EpTapeDSP::writeHighShelf(Biquad& q, double hz, double gainDb, double sr) {
  constexpr double qVal = 0.707;
  const double A = std::pow(10.0, gainDb / 40.0);
  const double w = kTwoPi * std::min(hz, sr * 0.24) / sr;
  const double cw = std::cos(w), sw = std::sin(w);
  const double alpha = sw / (2.0 * qVal);
  const double sqA = 2.0 * std::sqrt(A);
  const double b0 = A * (A + 1.0 + (A - 1.0) * cw + sqA * alpha);
  const double b1 = -2.0 * A * (A - 1.0 + (A + 1.0) * cw);
  const double b2 = A * (A + 1.0 + (A - 1.0) * cw - sqA * alpha);
  const double a0 = A + 1.0 - (A - 1.0) * cw + sqA * alpha;
  q.b0 = b0 / a0; q.b1 = b1 / a0; q.b2 = b2 / a0;
  q.a1 = (2.0 * (A - 1.0 - (A + 1.0) * cw)) / a0;
  q.a2 = (A + 1.0 - (A - 1.0) * cw - sqA * alpha) / a0;
}

void EpTapeDSP::writeBandPass(Biquad& q, double hz, double qVal, double sr) {
  const double w = kTwoPi * std::min(hz, sr * 0.24) / sr;
  const double cw = std::cos(w), sw = std::sin(w);
  const double alpha = sw / (2.0 * qVal);
  const double a0 = 1.0 + alpha;
  q.b0 = alpha / a0; q.b1 = 0.0; q.b2 = -alpha / a0;
  q.a1 = (-2.0 * cw) / a0;
  q.a2 = (1.0 - alpha) / a0;
}

// The RBJ peaking bell (the tone bank's MID): the cookbook constant-gain
// peak/cut. At 0 dB gain (A = 1) the normalised coefficients reduce to the
// EXACT passthrough set (b0 == 1, b1 == a1, b2 == a2) -- the DF-I identity
// map -- so the centre face is bit-transparent and never shifts unity.
void EpTapeDSP::writePeakingBell(Biquad& q, double hz, double qVal, double gainDb,
                                 double sr) {
  const double A = std::pow(10.0, gainDb / 40.0);
  const double w = kTwoPi * std::min(hz, sr * 0.24) / sr;
  const double cw = std::cos(w), sw = std::sin(w);
  const double alpha = sw / (2.0 * qVal);
  const double b0 = 1.0 + alpha * A;
  const double b1 = -2.0 * cw;
  const double b2 = 1.0 - alpha * A;
  const double a0 = 1.0 + alpha / A;
  const double a1 = -2.0 * cw;
  const double a2 = 1.0 - alpha / A;
  q.b0 = b0 / a0; q.b1 = b1 / a0; q.b2 = b2 / a0;
  q.a1 = a1 / a0; q.a2 = a2 / a0;
}

// The tape-saturation law (the TapeEcho saturation idiom, plain tanh core):
// a soft knee into the shared asymptote ceiling — bounded, odd, smooth.
static float tapeSat(float x) {
  return static_cast<float>(kSatCeil * std::tanh(x / kSatCeil));
}

// ---------------------------------------------------------------------------
// TapePreamp
// ---------------------------------------------------------------------------
void EpTapeDSP::TapePreamp::design(double sampleRate, double preLpHz,
                                   double clipThresh, double preEmph,
                                   double makeup) {
  // The DC blocker: a one-pole HP at ~8 Hz. Its coefficient is the decay
  // itself (a = exp(-2*pi*fc/sr), the house coupling-HPF form -- EchoBoost.cpp
  // "the coefficient is the decay itself", UniMod.cpp dcR = exp(...)) for the
  // recurrence y = a*(yPrev + x - xPrev). (Was 1 - exp(...), the one-pole
  // LOWPASS form, which annihilated the audible band at -77 dB so the engine
  // rendered no echo in any mode.)
  dcHpA_ = std::exp(-kTwoPi * 8.0 / sampleRate);
  // The pre-emphasis lift comes from the character table (EpTapeRanges.h's
  // kEpPreampVoicings): the Early row lifts 0.5 at the ~2.2 kHz corner, the
  // Late row is flat, and each appended character carries its own corner +
  // amount. (The pre-wave `(type == 0)` gate is gone -- the table IS the
  // law now; the Early/Late rows hold the pre-wave values bit-exact.)
  preEmph_ = preEmph;
  makeup_ = makeup;
  preLpA_ = 1.0 - std::exp(-kTwoPi * std::min(preLpHz, sampleRate * 0.24) / sampleRate);
  thresh_ = clipThresh;
  reset();
}

// ---------------------------------------------------------------------------
// prepare / reset / setParams / erase
// ---------------------------------------------------------------------------
void EpTapeDSP::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;

  // ALL allocation happens here (message thread): the two tape rings sized
  // for the LONGEST head read -- H3's 2.75x multiplier over the longest
  // legal delay (1500 ms) x the 1.03 varispeed stretch + wobble/flutter
  // margin (the 1.05 factor) -- the sound-on-sound loop rings (~20 s), and
  // the hum/noise tables. No runtime growth: every head reads the SAME
  // rings (the multi-head extension is read-position-only).
  const uint32_t tapeNeed =
      static_cast<uint32_t>(std::lround(
          eptape::kEpHeadMult[2] * 1.05 * 1500.0 * 0.001 * sampleRate_)) + 64;
  uint32_t cap = 1;
  while (cap < tapeNeed) cap <<= 1;
  for (auto& m : mech_) m.line.prepare(cap);

  // The sound-on-sound loop: length L = 20 s; the ring capacity is the next
  // power of two STRICTLY above L, so the read one loop behind the write
  // head is always a distinct cell (the per-pass -1 dB law).
  sosLoopLen_ = static_cast<uint32_t>(std::lround(eptape::kEpSosLoopSeconds * sampleRate_));
  uint32_t sosCap = 1;
  while (sosCap <= sosLoopLen_) sosCap <<= 1;
  sosCap_ = sosCap;
  sosLoopGain_ = dbToLinear(eptape::kEpSosLoopLossDb);
  sosBuf_[0].assign(sosCap, 0.0f);
  sosBuf_[1].assign(sosCap, 0.0f);

  // The hum table: one period of the 60 Hz sine at this rate (walked
  // downward in process — the house hum idiom).
  const size_t humLen = static_cast<size_t>(
      std::max(2.0, static_cast<double>(std::lround(sampleRate_ / kHumHz))));
  humTable_.resize(humLen);
  for (size_t i = 0; i < humLen; ++i)
    humTable_[i] = static_cast<float>(
        std::sin(kTwoPi * static_cast<double>(i) / static_cast<double>(humLen)));

  // The noise table: ~1 s of white noise lowpassed at the hiss corner
  // (built once from the fixed seed — the bed is reproducible).
  const size_t noiseLen = static_cast<size_t>(sampleRate_);
  noiseTable_.assign(noiseLen, 0.0f);
  uint32_t s = 0x2545F491u;
  const double hissA =
      1.0 - std::exp(-kTwoPi * std::min(kHissLpHz, sampleRate_ * 0.24) / sampleRate_);
  double lp = 0.0;
  for (size_t i = 0; i < noiseLen; ++i) {
    s = s * 1664525u + 1013904223u;
    const double white =
        static_cast<double>(static_cast<int32_t>(s)) * (1.0 / 2147483648.0);
    lp += hissA * (white - lp);
    noiseTable_[i] = static_cast<float>(lp);
  }

  designCoefs();
  reset();
  prepared_ = true;
}

void EpTapeDSP::reset() {
  for (auto& m : mech_) {
    m.preamp.reset();
    m.line.reset();
    m.phase = m.wowPhase = m.flutterPhase = 0.0;
    m.flutPhase = m.flutNoiseLp = 0.0;
    m.jitterA = m.jitterB = 0.0;
    m.fbBpZ1 = m.fbBpZ2 = 0.0f;
    m.fbLpY = 0.0f;
    m.env = 0.0f;
    m.headLpY = 0.0f;
    m.capSmooth = 0.0f;
    m.headPos_.fill(0.0);
  }
  for (auto& bank : toneBass_) for (auto& q : bank) q.reset();
  for (auto& bank : toneMid_) for (auto& q : bank) q.reset();
  for (auto& bank : toneTreble_) for (auto& q : bank) q.reset();
  fbBand_.reset();
  sosWrite_[0] = sosWrite_[1] = 0;
  for (auto& v : sosBuf_[0]) v = 0.0f;
  for (auto& v : sosBuf_[1]) v = 0.0f;
  duckEnv_ = 0.0;
  humIdx_ = noiseIdx_ = 0;
  lcg_ = 0x2545F491u;
  flutLcg_ = 0x19660FDu;
  mixSm_.reset();
  inSm_.reset();
  outSm_.reset();
  inMeterDb_.store(static_cast<float>(kMeterFloorDb), std::memory_order_relaxed);
  outMeterDb_.store(static_cast<float>(kMeterFloorDb), std::memory_order_relaxed);
}

void EpTapeDSP::erase() {
  // The ERASE momentary: zero the tape rings + the sound-on-sound loop AND
  // reset the feedback-path state, so a sustaining loop is truly silenced.
  // Zeroing the rings alone is not enough -- the in-loop bandpass / envelope /
  // capture-smoother / head-gap memories would re-energise the ring through the
  // feedback at any SUSTAIN > 0 (the loop kept ringing after erase). The
  // user-facing control state (params, the mix/in/out smoothers, the meters)
  // is preserved -- erase clears the tape, not the settings.
  for (auto& m : mech_) {
    m.preamp.reset();
    m.line.reset();
    m.phase = m.wowPhase = m.flutterPhase = 0.0;
    m.flutPhase = m.flutNoiseLp = 0.0;
    m.jitterA = m.jitterB = 0.0;
    m.fbBpZ1 = m.fbBpZ2 = 0.0f;
    m.fbLpY = 0.0f;
    m.env = 0.0f;
    m.headLpY = 0.0f;
    m.capSmooth = 0.0f;
    m.headPos_.fill(0.0);
  }
  for (auto& bank : toneBass_) for (auto& q : bank) q.reset();
  for (auto& bank : toneMid_) for (auto& q : bank) q.reset();
  for (auto& bank : toneTreble_) for (auto& q : bank) q.reset();
  fbBand_.reset();
  sosWrite_[0] = sosWrite_[1] = 0;
  std::fill(sosBuf_[0].begin(), sosBuf_[0].end(), 0.0f);
  std::fill(sosBuf_[1].begin(), sosBuf_[1].end(), 0.0f);
  duckEnv_ = 0.0;
}

void EpTapeDSP::setParams(const Params& p) {
  // House clamping law: stored values never escape their clamps, even if a
  // caller hands us something wild.
  const int oldMode = params_.mode;
  params_ = p;
  params_.delay = eptape::epClamp01(p.delay);
  params_.sustain = eptape::epClamp01(p.sustain);
  params_.record = eptape::epClamp01(p.record);
  params_.volume = eptape::epClamp01(p.volume);
  params_.bass = eptape::epClamp01(p.bass);
  params_.treble = eptape::epClamp01(p.treble);
  params_.varispeed = eptape::epClamp01(p.varispeed);
  params_.noise = eptape::epClamp01(p.noise);
  params_.ducking = eptape::epClamp01(p.ducking);
  params_.age = eptape::epClamp01(p.age);
  params_.inGain = eptape::epClamp01(p.inGain);
  params_.outGain = eptape::epClamp01(p.outGain);
  params_.mix = eptape::epClamp01(p.mix);
  params_.mode = std::clamp(p.mode, 0, kNumModes - 1);
  params_.preampType = std::clamp(p.preampType, 0, kNumPreampTypes - 1);
  params_.mid = eptape::epClamp01(p.mid);
  params_.wow = eptape::epClamp01(p.wow);
  params_.flutter = eptape::epClamp01(p.flutter);
  // The head toggles are pure 0/1 routing (the TapeEcho law): >= 0.5 snaps
  // to 1, everything else to 0 -- clamped on EVERY setParams.
  params_.head1 = p.head1 >= 0.5 ? 1.0 : 0.0;
  params_.head2 = p.head2 >= 0.5 ? 1.0 : 0.0;
  params_.head3 = p.head3 >= 0.5 ? 1.0 : 0.0;

  designCoefs();

  // The mode-change law: a mode TRANSITION re-inits both transport kernels
  // and snaps the wet mix smoother onto its target (no ramp across a
  // topology change). A same-mode set (the restore path) does not fire it.
  // The TRANSITION law fires on a TOPOLOGY change only (the modes wave): the
  // appended character voicings (3-8) are all Echo topology, so switching
  // between two of them (or from Echo into one) keeps the running tape --
  // only crossing into Off / SoundOnSound (or out of one) re-inits. The
  // legacy 0/1/2 transitions are unchanged (each is its own topology class).
  const auto topoClass = [](int mode) {
    return eptape::epModeIsOff(mode) ? 1
                                     : (eptape::epModeIsSoundOnSound(mode) ? 2 : 0);
  };
  if (prepared_ && topoClass(oldMode) != topoClass(params_.mode)) {
    for (auto& m : mech_) {
      m.phase = m.wowPhase = m.flutterPhase = 0.0;
      m.jitterA = m.jitterB = 0.0;
      m.fbBpZ1 = m.fbBpZ2 = 0.0f;
      m.fbLpY = 0.0f;
      m.env = 0.0f;
      m.headLpY = 0.0f;
    }
    mixSm_.y1 = mixSm_.y2 = 1.0;  // the engine mix is pinned fully wet (see process)
  }
}

// ---------------------------------------------------------------------------
// designCoefs — the whole coefficient set, from the sample rate + params.
// ---------------------------------------------------------------------------
void EpTapeDSP::designCoefs() {
  const double sr = sampleRate_;

  // The character voicing (the modes wave): the appended modes (3-8) layer
  // calibrated offsets over the EXISTING mechanisms below (tone bank, wear
  // wobble, noise bed, feedback law, wet trim); the legacy rows (0-2) are
  // the all-identity entries, so those modes render bit-identically to the
  // pre-wave engine (+0.0 / *1.0 are exact no-ops).
  const eptape::EpModeVoicing vo = eptape::epModeVoicing(params_.mode);

  // The head routing mask (the TapeEcho idiom): each toggle independently
  // adds its read to the playback sum; no active head -> no echo return
  // (the record write keeps running). Rebuilt here so prepare() and every
  // setParams() share one spelling.
  headMask_ = (params_.head1 >= 0.5 ? 0x1 : 0) |
              (params_.head2 >= 0.5 ? 0x2 : 0) |
              (params_.head3 >= 0.5 ? 0x4 : 0);
  // The head-count FEEDBACK normalization: 1 / active-head count. The wet
  // OUTPUT is the UNWEIGHTED sum of the active heads (each head full-level;
  // the extra heads layer additively on top -- the TapeEcho precedent), but
  // the playback sum feeds the SHARED feedback path, so the unweighted sum
  // scaled the per-lap loop gain ~N x and the multi-head configs
  // self-oscillated at the factory 30 % feedback (root cause: 0.36 x 3 ~=
  // 1.08 > unity at the 800 Hz in-loop bandpass). The divide keeps the
  // per-lap loop gain calibrated at any head count on the FEEDBACK path
  // only. One head -> exactly 1.0 (the H1-alone render is bit-identical to
  // the pre-heads engine); zero heads -> the playback is zero anyway, so
  // 1.0 keeps the value defined.
  const int activeHeads = (headMask_ & 0x1 ? 1 : 0) + (headMask_ & 0x2 ? 1 : 0) +
                          (headMask_ & 0x4 ? 1 : 0);
  headNorm_ = activeHeads > 0 ? 1.0 / static_cast<double>(activeHeads) : 1.0;

  // ---- The delay length + the varispeed read-rate offset. ----------------
  delaySamp_ = eptape::epDelayMs(params_.delay) * 0.001 * sr;
  const double ips = eptape::epVarispeedIps(params_.varispeed);
  // [FALLBACK: the spec's varispeed law maps IPS to a read-rate offset via
  // a frequency law that was not fully decodable; the house form is a
  // +-3 % read-length scale around the 6.2 IPS reference — faster tape
  // reads the line shorter (higher pitch), slower reads longer. The factory
  // 6.2 IPS is the bit-neutral point.]
  readRateOffset_ = (ips / eptape::kEpVarispeedRefIps - 1.0) * 0.03;

  // ---- The feedback law (the SUSTAIN dial). ------------------------------
  // [FALLBACK: the spec's sustain law maps 0..10 to a loop gain crossing
  // unity near 5 and depending on RECORD LEVEL. House form: the gain is
  // (sustain/5)^2 x the record stage normalised to the factory record
  // (0.707), so 0 = open, 5 ~ unity at the factory record (self-
  // oscillation), 10 = 4x (bounded by the in-loop saturation + safety
  // clip).]
  const double sus = eptape::epSustain(params_.sustain);
  recGain_ = eptape::epRecordLevel(params_.record);
  const double recNorm = recGain_ / 0.707;  // unity at the factory record face
  // The tuning-sweep hook (the ReverbChorusSweep precedent): a positive
  // override replaces the voicing's loop-gain scalar for the measurement
  // sweep; 0 = the table value ships.
  const double loopScale =
      testLoopGainScale_ > 0.0 ? testLoopGainScale_ : vo.loopGainScale;
  loopGain_ = (sus / 5.0) * (sus / 5.0) * recNorm * loopScale;
  // The sound-on-sound mode: SUSTAIN is NOT operative — the loop runs at
  // its ring gain (the ~1 dB per-pass loss is the bound). The Off mode has
  // no loop at all.
  if (eptape::epModeIsSoundOnSound(params_.mode) || eptape::epModeIsOff(params_.mode))
    loopGain_ = 0.0;

  // ---- The wet-path levels. ----------------------------------------------
  echoVol_ = eptape::epEchoVolume(params_.volume);
  wetTrim_ = kWetCalibTrim * echoVol_ * dbToLinear(vo.trimDb);
  noiseFloor_ = vo.noiseFloor;
  duckDepth_ = eptape::epDuckingPercent(params_.ducking) / 100.0;
  // The character age bias (the modes wave): a negative bias WEARS the tape
  // further (more wobble, darker head-gap, more jitter); the legacy rows are
  // exactly 0, so modes 0-2 are unchanged.
  ageFrac_ = std::clamp(eptape::epAgePercent(params_.age) / 100.0 + vo.ageBias, 0.0, 1.0);
  inGainLin_ = dbToLinear(eptape::epInDb(params_.inGain));
  outGainLin_ = dbToLinear(eptape::epOutDb(params_.outGain));

  // ---- The preamp characters (both mechanisms share the character). ------
  // The design points come from the character table (EpTapeRanges.h's
  // kEpPreampVoicings): the Early/Late rows hold the pre-wave values
  // bit-exact; the appended characters are calibrated over the same four
  // mechanisms (shelf corner, knee, lift, makeup).
  const eptape::EpPreampVoicing pv = eptape::epPreampVoicing(params_.preampType);
  for (auto& m : mech_)
    m.preamp.design(sr, pv.preLpHz, pv.clipThresh, pv.preEmph, pv.makeup);

  // ---- The tone bank (per channel: bass shelf + mid bell + treble shelf).
  // The mid bell is a 1 kHz peaking filter (kEpMidBellHz/Q); at the centre
  // face (0 dB) the design is the exact passthrough set, so the default is
  // bit-transparent. ----
  // The character tone offsets (the modes wave): added to the knob laws;
  // the legacy rows are exactly 0 dB, so modes 0-2 are unchanged.
  const double bassDb = eptape::epBassDb(params_.bass) + vo.bassOffDb;
  const double midDb = eptape::epMidDb(params_.mid) + vo.midOffDb;
  const double trebDb = eptape::epTrebleDb(params_.treble) + vo.trebleOffDb;
  for (int c = 0; c < 2; ++c) {
    writeLowShelf(toneBass_[c][0], kToneBassHz, bassDb, sr);
    toneBass_[c][1] = toneBass_[c][0];
    writePeakingBell(toneMid_[c][0], eptape::kEpMidBellHz, eptape::kEpMidBellQ,
                     midDb, sr);
    toneMid_[c][1] = toneMid_[c][0];
    writeHighShelf(toneTreble_[c][0], kToneTrebleHz, trebDb, sr);
    toneTreble_[c][1] = toneTreble_[c][0];
  }

  // ---- The in-loop bandpass (the bounded-feedback law). ------------------
  writeBandPass(fbBand_, kLoopBpHz, kLoopBpQ, sr);

  // ---- The character in-loop HF loss (the 2026-12 oscillation-audit
  // retune). A one-pole on the feedback read between the bandpass and the
  // saturation: every lap loses its top (the deep/dark repeat character the
  // high-loop-gain modes are voiced for) AND the bandpass-family loop gain
  // drops below unity through the controllable Feedback range (the pre-retune
  // Dub row measured +17.6 dB of climb over 12 s AT the factory 30 %).
  // loopLpHz == 0 (every legacy row + Studio/Vintage/Worn/Slap) leaves the
  // stage OFF entirely -- those modes render bit-identically. The sweep hook
  // (testLoopLpHz_) overrides the corner for the measurement sweep; < 0 =
  // the table value.
  const double loopLpHz =
      testLoopLpHz_ >= 0.0 ? testLoopLpHz_ : vo.loopLpHz;
  loopLpOn_ = loopLpHz > 0.0;
  loopLpCoef_ = loopLpOn_
                    ? 1.0 - std::exp(-kTwoPi * std::min(loopLpHz, sr * 0.24) / sr)
                    : 0.0;

  // ---- The head-gap lowpass (AGE-scaled: a worn tape is darker). ---------
  headGapHz_ = kHeadGapHzWorn + (kHeadGapHz - kHeadGapHzWorn) * ageFrac_;
  headLpCoef_ = 1.0 - std::exp(-kTwoPi * std::min(headGapHz_, sr * 0.24) / sr);

  // ---- The transport wobble + phase counter. -----------------------------
  // The wobble depth scales with wear (1 - age): a freshly-aligned tape
  // (AGE 100 %) does not wobble. The WOW knob scales the SAME law's depth
  // (the frequency law and the 6.2 IPS reference never move): 100 % = the
  // full factory law, 0 % = a steady transport.
  const double wowKnob = eptape::epWowPercent(params_.wow) / 100.0;
  wowDepth_ = kWowDepth * (1.0 - ageFrac_) * wowKnob * vo.wowScale;
  flutterDepth_ = kFlutterDepth * (1.0 - ageFrac_) * vo.flutScale;
  wowPhaseInc_ = kWowHz / sr;
  flutterPhaseInc_ = kFlutterHz / sr;
  // The FLUTTER knob layer: an independent, wear-independent depth on the
  // read path (8 Hz sine mixed with lowpassed LCG noise; 0 % = off).
  flutterKnobDepth_ =
      eptape::kEpFlutterKnobDepth * (eptape::epFlutterPercent(params_.flutter) / 100.0) *
      vo.flutScale;
  flutPhaseInc_ = eptape::kEpFlutterKnobHz / sr;
  flutNoiseCoef_ = 1.0 - std::exp(-kTwoPi * eptape::kEpFlutterNoiseHz / sr);
  phaseCap_ = eptape::kEpPhaseCapSamples * (sr / 48000.0);

  // ---- The slew coefficients (rate-scaled one-poles). --------------------
  // The read-pointer glide (~20 ms — the head-gap smoothing), the envelope
  // followers (the sustain env's release stretches 50 ms .. 10 s with
  // SUSTAIN — the house law), the duck detector, the capture smoother.
  headGlideCoef_ = 1.0 - std::exp(-1.0 / (0.02 * sr));
  envAttackCoef_ = 1.0 - std::exp(-1.0 / (0.001 * sr));
  const double relTau = 0.05 + 9.95 * (sus / 10.0);
  envReleaseCoef_ = 1.0 - std::exp(-1.0 / (relTau * sr));
  duckAttackCoef_ = 1.0 - std::exp(-1.0 / (0.005 * sr));
  duckReleaseCoef_ = 1.0 - std::exp(-1.0 / (0.2 * sr));
  capSmoothCoef_ = 1.0 - std::exp(-kTwoPi * kCaptureSmoothHz / sr);  // the capture smoother (transparent ~8 kHz one-pole; the record-write click-guard)

  // The smoother bank re-arms on every design (the rate may have changed).
  mixSm_.arm(0.02, sr);
  inSm_.arm(0.02, sr);
  outSm_.arm(0.02, sr);
}

// ---------------------------------------------------------------------------
// The transport kernel: the phase counter wraps on a fixed sample budget and
// re-seeds the AGE jitter pair; the wobble/flutter phases advance; the
// FLUTTER knob layer (its own phase + LCG + noise LP) is computed here and
// handed back through flutOut. The wear-wobble sine is NOT part of the
// return: its phase offset ENSEMBLES the heads (kEpHeadWowPhaseOff), so the
// caller composes each head's read-rate modulation.
// ---------------------------------------------------------------------------
void EpTapeDSP::transportStep(Mechanism& m, double& flutOut) {
  // The phase counter (the tape-transport kernel): wraps on the cap; every
  // wrap re-seeds the jitter pair (the AGE jitter law — the jitter scales
  // with wear, so a clean tape never wobbles).
  m.phase += 1.0;
  if (m.phase >= phaseCap_) {
    m.phase -= phaseCap_;
    // The deterministic re-seed (the house LCG): two uniforms in -1..1.
    m.jitterA = static_cast<double>((lcg_ = lcg_ * 1664525u + 1013904223u) >> 8) *
                    (1.0 / 8388607.5) -
                1.0;
    m.jitterB = static_cast<double>((lcg_ = lcg_ * 1664525u + 1013904223u) >> 8) *
                    (1.0 / 8388607.5) -
                1.0;
  }
  // The wobble LFO phases (the varispeed texture): wow + flutter, both
  // wear-scaled through the depths (designCoefs); the jitter pair rides on
  // the wow (the re-seed makes the slow drift non-repeating). ONE advance
  // per sample -- every head shares the phase and offsets its own sine.
  m.wowPhase += wowPhaseInc_;
  if (m.wowPhase >= 1.0) m.wowPhase -= 1.0;
  m.flutterPhase += flutterPhaseInc_;
  if (m.flutterPhase >= 1.0) m.flutterPhase -= 1.0;
  // The FLUTTER knob layer (wear-independent): the 8 Hz sine mixed with the
  // lowpassed LCG uniform (the house deterministic-noise idiom -- its own
  // LCG so the wear-jitter re-seed sequence never moves). Depth 0 = off:
  // the pure regular read.
  double flut = 0.0;
  if (flutterKnobDepth_ > 0.0) {
    m.flutPhase += flutPhaseInc_;
    if (m.flutPhase >= 1.0) m.flutPhase -= 1.0;
    const double u =
        static_cast<double>((flutLcg_ = flutLcg_ * 1664525u + 1013904223u) >> 8) *
            (1.0 / 8388607.5) -
        1.0;
    m.flutNoiseLp += flutNoiseCoef_ * (u - m.flutNoiseLp);
    flut = flutterKnobDepth_ *
           (eptape::kEpFlutterSineMix * std::sin(kTwoPi * m.flutPhase) +
            (1.0 - eptape::kEpFlutterSineMix) * m.flutNoiseLp);
  }
  flutOut = flut;
}

// ---------------------------------------------------------------------------
// The ducking curve: the dry-input envelope through (16^d - 1)/15 capped at
// 0.33 (the documented duck law).
// ---------------------------------------------------------------------------
double EpTapeDSP::duckCurve(double envVal) const {
  if (duckDepth_ <= 0.0 || envVal <= 0.0) return 1.0;
  const double d = std::min(0.33, (std::pow(16.0, envVal) - 1.0) / 15.0);
  return 1.0 - duckDepth_ * d;
}

// ---------------------------------------------------------------------------
// One mechanism's full per-sample step. Order (the push-then-pop tape
// idiom): the read happens on the ring state BEFORE this sample's write
// lands, so the write (capture + feedback) is what the NEXT sample reads.
// Returns the wet contribution (post-tone, pre-pan, pre-volume).
// ---------------------------------------------------------------------------
float EpTapeDSP::mechanismStep(Mechanism& m, double xIn, int bankIdx) {
  // The Off mode: no read, no feedback, no record write (the rings drain —
  // the push of zero keeps the read pointer coherent). The preamp still
  // colours the dry path in process().
  if (eptape::epModeIsOff(params_.mode)) {
    m.line.push(0.0f);
    m.capSmooth = 0.0f;
    return 0.0f;
  }

  // ---- The reads: ONE shared write, up to three fractional heads on the
  // SAME ring (the TapeEcho head idiom). Each active head glides its own
  // pointer (the per-head head-gap smoothing) and reads at base x the head
  // multiplier (kEpHeadMult); the reads sum UNWEIGHTED into the playback
  // path (the wet-output law: each head full-level, H1's first repeat keeps
  // its level when H2/H3 join, extra heads layer additively -- bounded
  // downstream by the saturation + the safety clip). The FEEDBACK path
  // (envelope / bandpass / saturation / ring write) reads the
  // head-count-NORMALIZED sum (headNorm_ = 1/N): the unweighted sum drove
  // the shared feedback at ~N x the calibrated loop gain (measured 2026-12:
  // H1+H2 grew +6.5 dB over 12 s and H1+H2+H3 ran away to the safety clip
  // at the FACTORY 30 % feedback), so the divide keeps the per-lap loop
  // gain calibrated at ANY head count. With one active head headNorm_ is
  // exactly 1.0, so the H1-alone (factory-default) render is bit-identical
  // to the pre-heads engine. No active head -> no echo return. The wear-wobble sine carries
  // a per-head phase offset (kEpHeadWowPhaseOff: 0 / 1/3 / 2/3 of the cycle)
  // so the heads ENSEMBLE; H1's offset is 0, so its modulation expression is
  // the original bit-for-bit. SoundOnSound keeps its own loop stage (the
  // heads never touch the SOS loop buffer). ----
  double flut = 0.0;
  transportStep(m, flut);
  const double wear = 1.0 - ageFrac_;
  const double flutter = flutterDepth_ * std::sin(kTwoPi * m.flutterPhase);
  const double cap = static_cast<double>(m.line.capacity());
  float playback = 0.0f;
  for (int h = 0; h < TapeDelayLine::kHeadCount; ++h) {
    if ((headMask_ & (1 << h)) == 0) continue;
    const double wow =
        wowDepth_ *
            std::sin(kTwoPi * (m.wowPhase + eptape::kEpHeadWowPhaseOff[static_cast<size_t>(h)])) +
        wowDepth_ * 0.5 * m.jitterA * wear;
    const double mod = 1.0 + wow + flutter + flut + readRateOffset_;
    double target =
        delaySamp_ * eptape::kEpHeadMult[static_cast<size_t>(h)] * mod;
    if (target < 1.0) target = 1.0;
    if (target > cap - 2.0) target = cap - 2.0;
    const double smoothed = m.line.glideRead(h, target, headGlideCoef_);
    m.headPos_[static_cast<size_t>(h)] = smoothed;
    playback += guard(m.line.readAt(smoothed));
  }
  // The head-gap lowpass (AGE-scaled cutoff — the worn tape's HF loss) runs
  // on the UNWEIGHTED head sum: its output is the wet playback level (the
  // additive-output law above).
  m.headLpY += static_cast<float>(headLpCoef_) * (guard(playback) - m.headLpY);
  const float wetRead = guard(m.headLpY);

  // The head-count normalization (the loop-gain law above) applies to the
  // FEEDBACK path only: the divide is exact for one head (headNorm_ == 1.0)
  // and halves/thirds the sum for two/three, so the loop sees the same
  // per-lap gain whatever the head routing. The one-pole is linear, so
  // scaling after the LP is the same law the pre-split engine ran (and for
  // one head the multiply by 1.0 is exact -> bit-identical).
  const float read = guard(wetRead * static_cast<float>(headNorm_));

  // The sustain envelope follower (tracks the delayed read; the release
  // stretches with SUSTAIN — the house law).
  const float a = std::fabs(read);
  m.env += (a > m.env ? envAttackCoef_ : envReleaseCoef_) * (a - m.env);
  m.env = guard(m.env);

  // ---- The feedback: the read returns through the in-loop bandpass + the
  // tape saturation, scaled by the sustain loop gain, with the hard safety
  // clip inside the loop. The duck law adds the envelope-driven injection
  // term (the spec's duck x env x 0.8). ----
  float fb = 0.0f;
  if (loopGain_ > 0.0) {
    // The in-loop bandpass (DF-I, the mechanism's own state words).
    const double y = fbBand_.b0 * read + m.fbBpZ1;
    m.fbBpZ1 = fbBand_.b1 * read - fbBand_.a1 * y + m.fbBpZ2;
    m.fbBpZ2 = fbBand_.b2 * read - fbBand_.a2 * y;
    fb = static_cast<float>(y);
    // The character in-loop HF loss (the modes-wave voicings; OFF = skipped
    // entirely, so the legacy rendering is bit-identical): the one-pole
    // darkens every lap before the saturation sees it.
    if (loopLpOn_) {
      m.fbLpY += static_cast<float>(loopLpCoef_) * (fb - m.fbLpY);
      fb = m.fbLpY;
    }
    // The tape saturation (the musical bound) + the safety clip.
    fb = tapeSat(fb * static_cast<float>(kSatDrive));
    fb = std::clamp(fb, -static_cast<float>(kLoopSafetyClip),
                    static_cast<float>(kLoopSafetyClip));
    fb = guard(fb * static_cast<float>(loopGain_));
  }
  // The duck-driven feedback injection (the spec's duck x env x 0.8 term;
  // gated by the duck depth so it is inert at the factory).
  if (duckDepth_ > 0.0) {
    const double inj = duckDepth_ * m.env * 0.8;
    fb = guard(fb + static_cast<float>(inj));
  }

  // ---- The capture: preamp -> -5 dB stage -> record gain -> capture
  // smoother; the ring write is the capture + the feedback (the TapeEcho
  // regeneration idiom: one write cell carries both). ----
  float v = m.preamp.process(static_cast<float>(xIn));
  v = guard(v * static_cast<float>(preampStage_ * recGain_));
  m.capSmooth += static_cast<float>(capSmoothCoef_) * (v - m.capSmooth);
  m.capSmooth = guard(m.capSmooth);
  m.line.push(guard(m.capSmooth + fb));

  // ---- The tone bank (the wet return's colour: bass shelf -> mid bell ->
  // treble shelf; the channel's own bank state words). It colours the
  // UNWEIGHTED playback (the additive-output law: the tone bank never
  // scales the head sum). ----
  double w = static_cast<double>(wetRead);
  w = toneBass_[static_cast<size_t>(bankIdx)][0].process(w);
  w = toneMid_[static_cast<size_t>(bankIdx)][0].process(w);
  w = toneTreble_[static_cast<size_t>(bankIdx)][0].process(w);
  return static_cast<float>(w);
}

// ---------------------------------------------------------------------------
// process — the per-sample engine (audio thread; zero allocation, zero
// locks).
// ---------------------------------------------------------------------------
void EpTapeDSP::process(juce::AudioBuffer<float>& buffer) {
  if (!prepared_) return;
  const int numSamples = buffer.getNumSamples();
  if (numSamples <= 0) return;
  const bool stereo = buffer.getNumChannels() > 1;
  const int numCores = stereo ? 2 : 1;
  float* outL = buffer.getWritePointer(0);
  float* outR = stereo ? buffer.getWritePointer(1) : nullptr;

  const bool sosMode = eptape::epModeIsSoundOnSound(params_.mode);
  const bool offMode = eptape::epModeIsOff(params_.mode);
  // The engine mix is PINNED fully wet (2026-12 UI tweak wave): the block-level
  // Mix face owns the dry/wet blend, so the engine's internal mix knob was
  // removed from the UI. The Params.mix field stays as the state carrier
  // (saved projects keep their value); the engine no longer consumes it.
  const double mixTarget = 1.0;
  // The character noise floor (the modes wave): added to the NOISE knob's
  // bed fraction; the legacy modes' floor is exactly 0 (knob-only,
  // unchanged).
  const double noiseAmp =
      eptape::epNoisePercent(params_.noise) / 100.0 + noiseFloor_;
  const uint32_t humLen = static_cast<uint32_t>(humTable_.size());
  const uint32_t noiseLen = static_cast<uint32_t>(noiseTable_.size());
  const uint32_t sosMask = sosCap_ - 1;
  double inPeak = 0.0, outPeak = 0.0;

  for (int i = 0; i < numSamples; ++i) {
    // The dry input (the non-finite guard at entry).
    double xIn[2];
    xIn[0] = static_cast<double>(outL[i]);
    xIn[1] = stereo ? static_cast<double>(outR[i]) : 0.0;
    for (int c = 0; c < 2; ++c) {
      if (!std::isfinite(xIn[c])) xIn[c] = 0.0;
      inPeak = std::max(inPeak, std::fabs(xIn[c]));
    }

    // The smoothed engine controls (the 2-pole bank).
    const double inSm = inSm_.process(inGainLin_);
    const double outSm = outSm_.process(outGainLin_);
    const double mixSm = mixSm_.process(mixTarget);

    // The ducking detector: ONE envelope follower on the linked dry input.
    const double duckIn = std::max(std::fabs(xIn[0]), stereo ? std::fabs(xIn[1]) : 0.0);
    duckEnv_ += (duckIn > duckEnv_ ? duckAttackCoef_ : duckReleaseCoef_) *
                (duckIn - duckEnv_);
    const double duckGain = duckCurve(duckEnv_);

    // ---- The two tape mechanisms (MAIN echoes L, AUX echoes R). ----
    double wetL = 0.0, wetR = 0.0;
    if (offMode) {
      // The Off mode (the documented mode law: PREAMP + TAPE COLOUR ONLY --
      // no delay, no loop): the mechanisms step so the rings drain (the
      // transport stays coherent for the next mode change) and the dry runs
      // through the record-stage preamp at UNITY calibration -- the
      // echo-return trim does NOT apply (there is no capture-chain loss to
      // compensate) and the echo-tone shelves / pan cross do not touch the
      // direct colour path.
      mechanismStep(mech_[0], xIn[0] * inSm, 0);
      if (stereo) mechanismStep(mech_[1], xIn[1] * inSm, 1);
      wetL = mech_[0].preamp.process(static_cast<float>(xIn[0] * inSm));
      wetR = stereo
                 ? static_cast<double>(mech_[1].preamp.process(static_cast<float>(xIn[1] * inSm)))
                 : 0.0;
    } else if (echoVol_ > 0.001) {
      const float readMain = mechanismStep(mech_[0], xIn[0] * inSm, 0);
      const float readAux = stereo ? mechanismStep(mech_[1], xIn[1] * inSm, 1) : 0.0f;
      // The pan cross-matrix: MAIN -> L (0.7071) + R cross (0.2929);
      // AUX -> R (0.7071) + L cross (0.2929).
      wetL = static_cast<double>(readMain) * kPanMain +
             static_cast<double>(readAux) * kPanCross;
      wetR = static_cast<double>(readMain) * kPanCross +
             static_cast<double>(readAux) * kPanMain;
      // The wet calibration trim (unity at the factory point).
      wetL *= wetTrim_;
      wetR *= wetTrim_;

      // ---- The sound-on-sound loop stage (mode 2 only): a RE-CIRCULATING
      // 20 s loop -- the spec's "looping recorder". The write head lays the
      // captured record-stage input over the loop-gain-attenuated readback of
      // the previous lap, so earlier material decays ~1 dB per 20 s lap while
      // new material sums over it (sound-on-sound). The read one loop behind
      // the write head is the wet; it carries the same wet-calibration trim as
      // the echo return so the modes level-match. SUSTAIN stays non-operative
      // here (loopGain_ == 0); the per-lap gain < 1 bounds the loop and the
      // in-loop safety clip is the last line of defence at max record. ----
      if (sosMode && sosCap_ > 0) {
        for (int c = 0; c < numCores; ++c) {
          const uint32_t wp = sosWrite_[static_cast<size_t>(c)];
          // The previous lap's readback: the ring content one full loop
          // (L samples) behind the write head -- the feedback source AND the
          // wet read.
          const uint32_t rIdx = (wp + sosCap_ - sosLoopLen_) & sosMask;
          const float loopRead =
              sosBuf_[static_cast<size_t>(c)][static_cast<size_t>(rIdx)];
          // The captured record-stage input for this channel (the same
          // preamp -> record-stage -> capture-smoother signal the tape ring
          // records).
          const double recIn =
              static_cast<double>(mech_[static_cast<size_t>(c)].capSmooth);
          // Re-record: input + loop gain x the previous lap, safety-clipped so
          // a hot record can never run away.
          const double recircD =
              recIn + sosLoopGain_ * static_cast<double>(loopRead);
          sosBuf_[static_cast<size_t>(c)][wp] = static_cast<float>(
              std::clamp(recircD, -static_cast<double>(kLoopSafetyClip),
                         static_cast<double>(kLoopSafetyClip)));
          sosWrite_[static_cast<size_t>(c)] = (wp + 1) & sosMask;
          // The wet: the loop read through the same wet-calibration trim as
          // the echo return (unity at the factory point).
          const double sosWet = static_cast<double>(loopRead) * wetTrim_;
          if (c == 0) wetL = sosWet;
          else wetR = sosWet;
        }
      }
    } else {
      // The dry-only direct (ECHO VOLUME at/below the gate): the rings
      // still turn (the record write lands -- the tape keeps running) but
      // the wet is gated out.
      mechanismStep(mech_[0], xIn[0] * inSm, 0);
      if (stereo) mechanismStep(mech_[1], xIn[1] * inSm, 1);
    }

    // The ducking pull on the wet (the documented duck law).
    wetL *= duckGain;
    wetR *= duckGain;

    // ---- The engine wet/dry mix (the MIX control; 2-pole smoothed). ----
    const double dryMix = 1.0 - mixSm;
    double out[2];
    out[0] = dryMix * (xIn[0] * inSm) + mixSm * wetL;
    out[1] = stereo ? (dryMix * (xIn[1] * inSm) + mixSm * wetR) : 0.0;

    // ---- The output trim + the hum/noise bed. -----------------------------
    out[0] *= outSm;
    out[1] *= outSm;
    if (noiseAmp > 0.0 && humLen > 0 && noiseLen > 0) {
      // The hum: the 60 Hz table walked DOWNWARD (the house hum idiom).
      humIdx_ = (humIdx_ + humLen - 1) % humLen;
      // The hiss: the lowpassed noise table walked forward (the
      // deterministic bed).
      noiseIdx_ = (noiseIdx_ + 1) % noiseLen;
      const double bed = noiseAmp * (kHumAmp * humTable_[humIdx_] +
                                     kHissAmp * noiseTable_[noiseIdx_]);
      out[0] += bed;
      out[1] += bed;
    }

    // The safety clip at the engine output (the last line of defence).
    out[0] = std::clamp(out[0], -8.0, 8.0);
    out[1] = std::clamp(out[1], -8.0, 8.0);
    outL[i] = static_cast<float>(out[0]);
    if (stereo) outR[i] = static_cast<float>(out[1]);
    outPeak = std::max(outPeak, std::max(std::fabs(out[0]), std::fabs(out[1])));
  }

  // The meters (relaxed atomics; -60 dB floor).
  const double inDb = inPeak > 1e-9 ? 20.0 * std::log10(inPeak) : kMeterFloorDb;
  const double outDb =
      outPeak > 1e-9 ? 20.0 * std::log10(outPeak) : kMeterFloorDb;
  inMeterDb_.store(static_cast<float>(std::max(inDb, kMeterFloorDb)),
                   std::memory_order_relaxed);
  outMeterDb_.store(static_cast<float>(std::max(outDb, kMeterFloorDb)),
                    std::memory_order_relaxed);
}