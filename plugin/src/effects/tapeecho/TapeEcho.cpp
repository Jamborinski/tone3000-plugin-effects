#include "TapeEcho.h"

#include "FastWaveTables.h"

#include <algorithm>
#include <cmath>

namespace fw = t3k::fastwave;

namespace {
constexpr double kTwoPi = 6.283185307179586;

// 1-pole coefficient for a one-pole at the given Hz (Nyquist-safe).
double poleCoef(double hz, double sr) {
  return 1.0 - std::exp(-kTwoPi * std::min(hz, sr * 0.24) / sr);
}

// --- Mode wave (2026-12) constants: mode-gated, consumed only inside the
// hard-skipped per-mode blocks in process()/setParams(); the pre-wave path
// (kStandard) never reads them. ---
// Warped: random-walk drift table traversal rate (StudioDelay's kSigGhostHz).
constexpr float kDriftHz = 0.21f;
// Dirty: record-path tanh drive boost, slope-compensated (see the record-path
// comment; the feedback path stays byte-identical to Standard's law).
// THIS CONSTANT IS THE USER-FACING DRIVE-AMOUNT TUNING POINT: measured raw
// delta -1.91 dB under Standard at the factory dials (inside the +/-3 dB
// parity band with ~1.1 dB margin). It was proposed at 2.0 in the tuning
// brief, but that landed Dirty -3.85 dB out of band, and the trim law
// (exactly 0 or <= -3 dB -- no positive trims) can only attenuate, never
// lift a too-quiet mode; 1.5 keeps every tested law and stays clearly
// driven (knee at 2/3 level, slope-preserving). Raise/lower to taste.
constexpr float kDirtyRecDrive = 1.5f;
// Pump: compandor-style comp cell rate (the 0.5-2 Hz band) + max downward depth.
constexpr float kPumpHz = 0.8f;
constexpr float kPumpDepth = 0.35f;
// Doubler: per-head ratio detune (read-rate offsets; 1.0/+0.3 %/-0.3 %).
constexpr float kDoublerRatio[3] = {1.0f, 1.003f, 0.997f};
// Spliced: print-through ghost gain (the previous generation, faintly).
constexpr float kPrintThroughGain = 0.06f;
// Spliced: deeper notch gain floor (-20 dB vs the -12 dB standard).
constexpr float kSplicedNotchFloor = 0.1f;
// Chrome (+ Clean, tuning round 1): the halved noise-bed constant (a
// whole-term swap of 2.0e-5 below, NOT a x0.5 multiply of a shared term).
constexpr float kQuietNoiseBase = 1.0e-5f;
// Clean: reduced wow/flutter depth (~0.35x of the normal depth law) and the
// reduced dropout probability (x0.25) -- whole-term constant swaps.
constexpr float kCleanDepthScale = 0.35f;
constexpr float kCleanDropScale = 0.25f;
// Warm: record-path warmth 1-pole corner (~6 kHz: echoes dull with age like
// warm tape), the subtle S&H grain rate + its click-free smoothing pole, and
// the grain depth (subtle by design -- the user tunes it).
constexpr double kWarmLpfHz = 6000.0;
constexpr float kWarmGrainHz = 1100.0f;
constexpr double kWarmGrainSmoothHz = 2500.0;
constexpr float kWarmGrainDepth = 0.06f;
// Ping-pong (round 2, the RackDelay wet-delay constants): the flip glide time
// constant and the endpoint-exact snap epsilon (|target - gain| <= eps snaps
// the glide onto the endpoint so it settles exactly).
constexpr double kPpGlideMs = 5.0;
constexpr float kPpSnapEps = 1e-4f;

// Chrome-knee saturation (StudioDelay's Shiny-Tape law, adapted to the tape
// write/feedback path): polarity-dependent knees (+1.0 / -0.8 magnitude) into
// a shared tanh asymptote ceiling (1.6); the asymmetric knees add the
// even-order chrome colouration. Below the knees it is the identity.
float chromeKneeSat(float x) {
  constexpr float kneePos = 1.0f, kneeNeg = 0.8f, ceiling = 1.6f;
  const float ax = std::fabs(x);
  const float knee = (x >= 0.0f) ? kneePos : kneeNeg;
  if (ax <= knee)
    return x;
  const float over = (ax - knee) / (ceiling - knee);
  const float yy = knee + (ceiling - knee) * std::tanh(over);
  return std::copysign(yy, x);
}
}  // namespace

//==============================================================================
// TapeEcho
//==============================================================================
void TapeEcho::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
  capacity_ = static_cast<int>(std::lround(kMaxCapacityMs * sampleRate_ / 1000.0)) + 64;

  juce::dsp::ProcessSpec spec;
  spec.sampleRate = sampleRate_;
  spec.maximumBlockSize = 1024;
  spec.numChannels = 1;
  for (auto& line : lines_) {
    line.setMaximumDelayInSamples(capacity_);
    line.prepare(spec);
  }

  spring_.prepare(sampleRate_);

  // Warped: build the random-walk drift table ONCE in prepare() (StudioDelay's
  // Drifter/organic-table law: white fill from a fixed local xorshift seed,
  // circular 64-wide moving-average smoothing, peak renormalised -> a
  // band-limited random walk reproducible across runs, so the golden digest
  // stays stable). A different seed than StudioDelay's 0x5EED: the table is
  // TapeEcho's own drift, not a shared pattern.
  {
    constexpr int kSize = 1024;
    constexpr int kMaWidth = 64;
    uint32_t s = 0x7A11DE0u;
    for (int i = 0; i < kSize; ++i) {
      s ^= s << 13; s ^= s >> 17; s ^= s << 5;
      driftTable_[static_cast<size_t>(i)] =
          static_cast<float>(static_cast<int32_t>(s)) * (1.0f / 2147483648.0f);
    }
    std::array<float, kSize> smoothed {};
    float run = 0.0f;
    for (int i = 0; i < kMaWidth; ++i)
      run += driftTable_[static_cast<size_t>(i)];
    for (int i = 0; i < kSize; ++i) {
      smoothed[static_cast<size_t>(i)] = run / static_cast<float>(kMaWidth);
      run += driftTable_[static_cast<size_t>((i + kMaWidth) & (kSize - 1))] -
             driftTable_[static_cast<size_t>(i)];
    }
    float peak = 0.0f;
    for (float v : smoothed) peak = std::max(peak, std::fabs(v));
    const float invPeak = peak > 0.0f ? 1.0f / peak : 0.0f;
    for (int i = 0; i < kSize; ++i)
      driftTable_[static_cast<size_t>(i)] =
          smoothed[static_cast<size_t>(i)] * invPeak;
  }

  setParams(params_);
  reset();
  prepared_ = true;
}

void TapeEcho::reset() {
  for (auto& line : lines_)
    line.reset();
  spring_.reset();
  springBuf_.fill(0.0f);
  recGate_ = 1.0f;
  revGate_ = 0.0f;
  tapeWrite_ = 0.0f;
  colorMem_ = 0.0f;
  hpfMem_ = 0.0f;
  lpfMem_ = 0.0f;
  for (auto& p : lfoPhase_)
    p = 0.0f;
  humPhase_ = 0.0f;
  rumbleMem_ = 0.0f;
  hissMem_ = 0.0f;
  notchRemaining_ = 0;
  notchTarget_ = 1.0f;
  notchCurrent_ = 1.0f;
  // The dropout/hiss LCG is signal state too: reset() clears it to its seed
  // so a mid-stream reset() erases the noise-bed/dropout history (the mode
  // wave's churn-isolation proof depends on it; the fresh path is unaffected
  // -- the member initializer IS this value and prepare() resets before any
  // processing).
  lcg_ = 0x2545F491u;
  hostBpmSmooth_ = hostBpmTarget_;
  // Mode wave: the mode-gated dynamics reset with everything else (a mode
  // change resets them too -- see the setParams latch edge).
  driftPhase_ = 0.0f;
  pumpPhase_ = 0.0f;
  printMem_ = 0.0f;
  warmMem_ = 0.0f;
  grainPhase_ = 0.0f;
  grainSeed_ = 0x9E3779B9u;
  grainHold_ = 0.0f;
  grainMem_ = 0.0f;
  ppCnt_ = 0;
  ppFlipTarget_ = 0.0f;
  ppFlipGain_ = 0.0f;
  ppMonoSignTarget_ = 1.0f;
  ppMonoSign_ = 1.0f;
  ppArmed_ = false;
}

void TapeEcho::setLane(int lane) { lane_ = (lane > 0) ? 1 : 0; }

void TapeEcho::setHostBpm(double bpm) {
  hostBpmTarget_ = (bpm > 0.0 && bpm < 1000.0) ? bpm : 120.0;
}

void TapeEcho::setParams(const Params& in) {
  Params p = in;
  p.head1 = p.head1 >= 0.5 ? 1.0 : 0.0;
  p.head2 = p.head2 >= 0.5 ? 1.0 : 0.0;
  p.head3 = p.head3 >= 0.5 ? 1.0 : 0.0;
  p.rev = p.rev >= 0.5 ? 1.0 : 0.0;
  p.rate = juce::jlimit(0.0, 1.0, p.rate);
  p.intensity = juce::jlimit(0.0, 1.0, p.intensity);
  p.input = juce::jlimit(0.0, 1.0, p.input);
  p.record = p.record >= 0.5 ? 1.0 : 0.0;
  p.age = juce::jlimit(0.0, 2.0, p.age);
  p.noise = juce::jlimit(0.0, 1.0, p.noise);
  p.hum = p.hum >= 0.5 ? 1.0 : 0.0;
  p.wow = juce::jlimit(0.0, 1.0, p.wow);
  p.bass = juce::jlimit(0.0, 1.0, p.bass);
  p.treble = juce::jlimit(0.0, 1.0, p.treble);
  p.echoLevel = juce::jlimit(0.0, 1.0, p.echoLevel);
  p.reverbLevel = juce::jlimit(0.0, 1.0, p.reverbLevel);
  p.spring = p.spring >= 0.5 ? 1.0 : 0.0;
  p.sync = p.sync >= 0.5 ? 1.0 : 0.0;
  p.echoPan = juce::jlimit(0.0, 1.0, p.echoPan);
  p.reverbPan = juce::jlimit(0.0, 1.0, p.reverbPan);
  p.dwell = juce::jlimit(0.0, 1.0, p.dwell);
  p.width = juce::jlimit(0.0, 1.0, p.width);
  p.detune = juce::jlimit(0.0, 1.0, p.detune);
  // Mode axis: clamp on EVERY setParams (the save-contract law -- a missing
  // key defaults to 0 upstream, and this clamp is the engine-side belt).
  p.mode = juce::jlimit(0, kNumModes - 1, p.mode);
  // Ping-pong: an independent 0/1 toggle (the RackDelay rackDelayPingPong
  // idiom) -- clamped on EVERY setParams, no entry-seed interaction.
  p.pingPong = (p.pingPong >= 0.5) ? 1 : 0;
  // The LIVE mode-change edge (the RackDelay latch pattern): a transition
  // into a mode fires that mode's entry seed ONCE and resets the per-mode
  // dynamics. A same-mode reselect (modeChanged == false) never refires, and
  // setParamsFromState pre-syncs lastMode_ so a restore never fires it.
  // kStandard has no entry seed (the bit-identical law).
  const bool modeChanged = (p.mode != lastMode_);
  if (modeChanged) {
    applyEntrySeed(p, p.mode);
    driftPhase_ = 0.0f;
    pumpPhase_ = 0.0f;
    printMem_ = 0.0f;
    warmMem_ = 0.0f;
    grainPhase_ = 0.0f;
    grainSeed_ = 0x9E3779B9u;
    grainHold_ = 0.0f;
    grainMem_ = 0.0f;
    // PP dynamics reset with the mode change (PP is orthogonal to modes:
    // any mode + PP; the bounce restarts from hard-left on the new mode).
    ppCnt_ = 0;
    ppFlipTarget_ = 0.0f;
    ppFlipGain_ = 0.0f;
    ppMonoSignTarget_ = 1.0f;
    ppMonoSign_ = 1.0f;
    ppArmed_ = false;
  }
  lastMode_ = p.mode;
  params_ = p;

  const double sr = sampleRate_;
  const double ageFrac = p.age * 0.5;
  const int ageIdx = juce::jlimit(0, 2, static_cast<int>(std::lround(p.age)));

  // --- Head routing: each head toggle independently adds its read to the
  //     playback sum (no active head -> no echo return). The sync leading
  //     head is the first active one (H1, else H2, else H3; fallback H1). ---
  headMask_ = (p.head1 >= 0.5 ? 0x1 : 0) | (p.head2 >= 0.5 ? 0x2 : 0) |
              (p.head3 >= 0.5 ? 0x4 : 0);
  syncLead_ = (headMask_ & 0x1) ? 0 : (headMask_ & 0x2) ? 1 : (headMask_ & 0x4) ? 2 : 0;
  revGateTarget_ = p.rev >= 0.5 ? 1.0f : 0.0f;
  revGateCoef_ = static_cast<float>(poleCoef(60.0, sr));  // ~5 ms click-free gate

  // --- Base delays: Head1 = lerp(500ms, 40ms, rate) (SLOW at rate=0),
  //     Head2 = 1.9x, Head3 = 2.75x ---
  const double h1Ms = 500.0 - 460.0 * p.rate;
  baseDelay_[0] = static_cast<float>(h1Ms * sr / 1000.0);
  baseDelay_[1] = baseDelay_[0] * 1.9f;
  baseDelay_[2] = baseDelay_[0] * 2.75f;

  // --- Record path ---
  driveGain_ = static_cast<float>(1.0 + 4.0 * p.input);
  // Spring feed level, driven by dwell ONLY (0 = no spring feed, 1 = ~1.4).
  springDrive_ = static_cast<float>(1.4 * p.dwell);
  recGateTarget_ = p.record >= 0.5 ? 1.0f : 0.0f;
  recGateCoef_ = static_cast<float>(poleCoef(60.0, sr));  // ~5 ms click-free gate

  // --- Regeneration: intensity^2 curve reaching 1.2 at max (self-oscillation
  //     is intentional at the top end). Generation loss = 1-pole LPF whose
  //     cutoff falls 8 kHz (New) -> 2.5 kHz (Old). ---
  fbGain_ = static_cast<float>(1.2 * p.intensity * p.intensity);
  const double colorHz = 8000.0 * std::pow(2500.0 / 8000.0, p.age * 0.5);
  colorLpfCoef_ = static_cast<float>(poleCoef(colorHz, sr));

  // --- Echo-return tone (echo path only) ---
  hpfCoef_ = static_cast<float>(poleCoef(30.0 + 500.0 * p.bass, sr));
  // The treble corner spans 3 kHz -> 0.22*sr: sample-rate aware and FULLY
  // reachable. poleCoef clamps its input to 0.24*sr, and the old fixed span
  // (3000 + 40000*treble) rode past that clamp from treble ~0.19/0.21/0.50 at
  // 44.1/48/96 kHz -- the top ~79% of the knob was bit-dead. 0.22*sr stays
  // strictly below the clamp at every supported rate, so every knob step
  // moves the pole (the tape treble law is the intended change; the default
  // 0.5 lands at 0.11*sr, not the clamp).
  lpfCoef_ = static_cast<float>(
      poleCoef(3000.0 + std::max(0.0, 0.22 * sr - 3000.0) * p.treble, sr));

  // --- Levels + constant-power balance pans ---
  echoLevelGain_ = static_cast<float>(p.echoLevel);
  // Return-side structural makeup (level rebalance): historically the spring
  // return sat ~19-32 dB under the echo tail. x2.0 (+6 dB) puts a 100 %
  // spring return at echo parity for BOTH sub-variants -- measured +2.1 dB
  // (spring=0, LFO-live Classic law) and +0.1 dB (spring=1, real-tank
  // window; it sat ~-13 dB while the shared tape clamp capped the loop at
  // 16.7 ms) -- and the default 50 % return proportionally closer:
  // musically present without drowning the echo (the sum's +-10 safety clamp
  // still guards the mix).
  constexpr float kSpringReturnMakeup = 2.0f;
  reverbLevelGain_ = static_cast<float>(p.reverbLevel) * kSpringReturnMakeup;
  echoPanL_ = static_cast<float>(std::sqrt(1.0 - p.echoPan));
  echoPanR_ = static_cast<float>(std::sqrt(p.echoPan));
  revPanL_ = static_cast<float>(std::sqrt(1.0 - p.reverbPan));
  revPanR_ = static_cast<float>(std::sqrt(p.reverbPan));

  // --- Wow & flutter: 0.05 Hz wow + 0.7 Hz + 4.3 Hz flutter ---
  lfoInc_[0] = static_cast<float>(0.05 / sr);
  lfoInc_[1] = static_cast<float>(0.7 / sr);
  lfoInc_[2] = static_cast<float>(4.3 / sr);
  {
    const float wobbleBase =
        static_cast<float>(0.002 + 0.02 * p.wow + 0.008 * ageFrac);
    if (p.mode == kClean)
      // Clean: reduced wow/flutter depth -- a whole-term branch selection of
      // the depth law (~0.35x of the normal), hard-skipped elsewhere. The
      // else branch IS the original expression, so every other mode (and the
      // bit-identical M0) is untouched.
      wobbleDepth_ = kCleanDepthScale * wobbleBase;
    else
      wobbleDepth_ = wobbleBase;
  }

  // --- Detune: 0.5 = 0 % (true speed), the ends reach +/-3 % tape speed
  //     offset (3 % ~= 52 cents). A DC term on the delay-line read rate;
  //     0.0 at the default keeps the default path bit-identical. ---
  detuneOffset_ = (p.detune - 0.5) * 0.06;

  // --- Noise bed: hum (50/60 Hz) + rumble (~40 Hz 1-pole) + hiss (~3 kHz
  //     1-pole), quiet bed x 10^(noise*60/20) x ageFactor ---
  humInc_ = static_cast<float>((p.hum >= 0.5 ? 50.0 : 60.0) / sr);
  rumbleCoef_ = static_cast<float>(poleCoef(40.0, sr));
  hissCoef_ = static_cast<float>(poleCoef(3000.0, sr));
  static const double ageFactor[3] = {0.6, 1.0, 1.6};
  if (p.mode == kChrome)
    // Chrome: the bed is HALVED by a whole-term constant swap (not a x0.5
    // multiply of the shared term -- the default path above stays untouched).
    noiseGain_ = static_cast<float>(kQuietNoiseBase * std::pow(10.0, 3.0 * p.noise) *
                                    ageFactor[static_cast<size_t>(ageIdx)]);
  else if (p.mode == kClean)
    // Clean: the same halved-bed whole-term swap (tuning round 1).
    noiseGain_ = static_cast<float>(kQuietNoiseBase * std::pow(10.0, 3.0 * p.noise) *
                                    ageFactor[static_cast<size_t>(ageIdx)]);
  else
    noiseGain_ = static_cast<float>(2.0e-5 * std::pow(10.0, 3.0 * p.noise) *
                                    ageFactor[static_cast<size_t>(ageIdx)]);

  // --- Splice dropouts: probability scales with age ---
  static const double dropPerSec[3] = {0.001, 0.005, 0.02};
  dropProbPerSec_ = dropPerSec[static_cast<size_t>(ageIdx)];

  // --- Spring (Classic law always; p.spring picks the Tape clamps) ---
  // TapeEcho's spring tank is voiced with the Classic law (the pre-character
  // pass engine of 964db018). spring=1 ("Tape") additionally requests the
  // engine-internal tapeClamps (feedback clamp [0.70, 0.88], 2-3 coils,
  // 0-24 stages, LFO off); spring=0 ("Standard") is the same law with the
  // LFO live at the pinned 0.05 warble. The internal flag keeps the clamps
  // exact for ANY spring* sub-param values (they are host-settable);
  // springReverbMode stays the single user-facing mode axis on the
  // SpringReverb block face.
  //
  // DELAY WINDOW: the spring is a REAL reverb, not the 964db018 mode-1 tape
  // plink. The shared tape recipe clamps the loop to [400, 800] samples
  // (16.7 ms at 48k) -- T60 0.1-0.6 s, "barely any actual reverb, really
  // fast" (user report) -- and it saturated the Size knob above springSize
  // ~49%. So TapeEcho requests the engine's tapeDelayWindow
  // [1500, 4000] samples (31.25-83.33 ms) and maps springSize onto exactly
  // that window -- the knob is live end to end (no clamp dead zone), and
  // the default (0.8) lands on a 3500-sample (72.9 ms) loop with feedback
  // 0.83 -> a measured effective T60 ~1.1 s in the low/mid band for a 440 Hz
  // excitation (the pure-feedback upper bound ~2.5 s overstates it: the
  // engine's per-loop losses shorten every pass) and a return level at echo
  // parity (the old clamped loop sat ~13 dB under). The HF band stays short
  // -- that is the springDark damping, the spring character. The spring=1 ==
  // 964db018 mode-1 equivalence is deliberately RETIRED by user request;
  // the engine gate (ClassicTapeClampsIsBitIdenticalTo964TapeMode) still
  // pins the shared recipe with the window unset (default 0/0).
  SpringReverb::Params sp;
  sp.mode = SpringReverb::kClassic;
  sp.tapeClamps = (p.spring >= 0.5);
  // Shared constants from the SpringReverb engine (31.25-83.33 ms at 48 kHz)
  // -- single source, no local literals to drift.
  sp.tapeDelayWindowMinSmp = SpringReverb::kTapeTankWindowMinSmp;
  sp.tapeDelayWindowMaxSmp = SpringReverb::kTapeTankWindowMaxSmp;
  // Map springSize onto the window: sizeToSamples is linear over
  // [kMinDelaySamples, kMaxDelaySamples], so inverting it keeps the knob
  // live across its full span inside [min, max] (the engine-side window
  // clamp is then a no-op belt-and-braces for host-settable oddities).
  const double tankSpanSmp = static_cast<double>(
      SpringReverb::kMaxDelaySamples - SpringReverb::kMinDelaySamples);
  const double tankSmp = SpringReverb::kTapeTankWindowMinSmp +
                         p.springSize *
                             (SpringReverb::kTapeTankWindowMaxSmp -
                              SpringReverb::kTapeTankWindowMinSmp);
  sp.size = (tankSmp - SpringReverb::kMinDelaySamples) / tankSpanSmp;
  sp.resonance = p.springDecay;
  sp.damping = p.springDark;
  sp.stages = p.springDiffuse;
  // Explicit, not the Params NSDMI: the engine NSDMI default is 0 (LFO off,
  // to match the block UI's 0% ModRate default on insert), but TapeEcho's
  // spring tank is voiced with the gentle 0.05 warble -- pin it here so the
  // engine default change cannot retune it.
  sp.modRate = 0.05;
  spring_.setParams(sp);

  // --- Tempo sync ---
  syncMode_ = p.sync >= 0.5;
  syncDetent_ = juce::jlimit(0, 10, static_cast<int>(std::lround(p.rate * 10.0)));

  // --- Mode wave: per-mode dynamics rates (consumed only by the mode-gated
  // blocks in process(); mode-independent constants, safe for every mode). ---
  driftInc_ = static_cast<float>(kDriftHz / sr);
  pumpInc_ = static_cast<float>(kPumpHz / sr);
  // Warm: the record warmth pole + the grain rate/smoothing pole (consumed
  // only inside the hard-skipped Warm branch of process()).
  warmCoef_ = static_cast<float>(poleCoef(kWarmLpfHz, sr));
  grainInc_ = static_cast<float>(kWarmGrainHz / sr);
  grainSmoothCoef_ = static_cast<float>(poleCoef(kWarmGrainSmoothHz, sr));
  // PP glide: one-pole toward the flip target over kPpGlideMs (the RackDelay
  // wet-delay idiom); endpoint-exactness comes from the snap in process().
  ppGlideCoef_ = static_cast<float>(1.0 - std::exp(-1.0 / (kPpGlideMs * 1e-3 * sr)));
}

void TapeEcho::setParamsFromState(const Params& params) {
  // NON-LATCHING restore (the RackDelay setParamsFromState precedent): adopt
  // the saved state and sync the mode latch edge WITHOUT re-firing the mode's
  // entry seed -- a restore must never re-seed over the user's saved values.
  lastMode_ = juce::jlimit(0, kNumModes - 1, params.mode);
  setParams(params);
}

void TapeEcho::process(juce::AudioBuffer<float>& buffer) {
  if (!prepared_ || sampleRate_ <= 0.0)
    return;

  const int numChannels = buffer.getNumChannels();
  const int numSamples = buffer.getNumSamples();
  const bool isStereo = numChannels > 1;

  const float* inL = buffer.getReadPointer(0);
  const float* inR = isStereo ? buffer.getReadPointer(1) : inL;
  float* outL = buffer.getWritePointer(0);
  float* outR = isStereo ? buffer.getWritePointer(1) : outL;

  // Per-lane mono buffers take one side of each balance; a 2-channel buffer
  // takes both, so the L+R pair of the stereo chain yields the full balance.
  const float leftSel = (lane_ > 0) ? 0.0f : 1.0f;
  const float rightSel = (lane_ > 0) ? 1.0f : 0.0f;
  const float eL = isStereo ? echoPanL_ : (echoPanL_ * leftSel + echoPanR_ * rightSel);
  const float eR = isStereo ? echoPanR_ : (echoPanL_ * leftSel + echoPanR_ * rightSel);
  const float vL = isStereo ? revPanL_ : (revPanL_ * leftSel + revPanR_ * rightSel);
  const float vR = isStereo ? revPanR_ : (revPanL_ * leftSel + revPanR_ * rightSel);

  const int maxRead = capacity_ - 8;
  const int mode = params_.mode;
  uint32_t dropThreshold = dropProbPerSec_ > 0.0
      ? static_cast<uint32_t>(dropProbPerSec_ * (4294967295.0 / sampleRate_))
      : 0u;
  if (mode == kSpliced)
    // Spliced: 4x the dropout rate (a mode-gated constant swap in the
    // generator -- the default path above is untouched).
    dropThreshold = static_cast<uint32_t>(static_cast<double>(dropThreshold) * 4.0);
  else if (mode == kClean)
    // Clean: a QUARTER of the dropout rate (the same mode-gated constant-swap
    // shape, tuning round 1 T4 -- the default path above is untouched).
    dropThreshold = static_cast<uint32_t>(static_cast<double>(dropThreshold) * kCleanDropScale);
  // PP: the flip period is the LONGEST ACTIVE head's ACTUAL read delay,
  // recomputed per block (the RackDelay ppPeriod_ pattern -- the bounce period
  // tracks the routing the user picks). The read path scales every head by
  // (1 + detuneOffset) -- and Doubler by its per-head ratio -- so the period
  // locks onto the SAME scale: with the nominal base delay the echo arrivals
  // slip past the flip grid by the detune every generation (+3% = +8.1 ms/gen
  // at the 270 ms base -> a full phase scramble in ~9 s: the flip lands
  // BETWEEN arrivals, one side goes quiet mid-bounce and the bounce limps).
  // Wow stays unlocked (random by nature; the 5 ms glide absorbs it). Fallback:
  // head1's base delay (always > 0). PP off: every PP term below is
  // hard-skipped -- bit-identical to pre-PP.
  const bool pp = params_.pingPong >= 1;
  const bool stereoFlip = pp && isStereo;
  const bool monoFlip = pp && !isStereo;
  if (pp) {
    const float detuneScale = 1.0f + detuneOffset_;
    auto effDelay = [&](int h) {
      const float ratio =
          (mode == kDoubler) ? kDoublerRatio[static_cast<size_t>(h)] : 1.0f;
      return baseDelay_[static_cast<size_t>(h)] * ratio * detuneScale;
    };
    int period = 0;
    if ((headMask_ & 0x1) && effDelay(0) > static_cast<float>(period))
      period = static_cast<int>(effDelay(0));
    if ((headMask_ & 0x2) && effDelay(1) > static_cast<float>(period))
      period = static_cast<int>(effDelay(1));
    if ((headMask_ & 0x4) && effDelay(2) > static_cast<float>(period))
      period = static_cast<int>(effDelay(2));
    ppPeriod_ =
        (period > 0) ? period : static_cast<int>(baseDelay_[0] * detuneScale);
    // PHASE SEED (the round-2 attack-parity fix): the flip grid free-runs
    // from the arm edge, so an unseeded counter puts the FIRST flip exactly
    // one period out -- on the first echo's arrival whenever PP is armed at
    // signal start (the preset-load / fresh-render case). Every arrival then
    // rides the 5 ms glide: the attack sweeps across both ears (measured at
    // the default dials: the first 10 ms after each arrival split ~85/15
    // instead of landing solidly on one side) -- the "chopped / gated
    // attack" versus PP-off's stable centred repeats. Seeding the counter to
    // HALF the period moves every flip to (k + 0.5)T: each arrival sits
    // mid-ear (the previous flip was T/2 earlier and had settled by then)
    // and the handoff happens in the gap BETWEEN repeats. The seed runs once
    // per arm (the ppArmed_ latch -- reset(), a mode change and PP-off re-
    // arm it); PP off skips the whole block, so the PP-off render stays
    // bit-identical.
    if (!ppArmed_) {
      ppArmed_ = true;
      ppCnt_ = ppPeriod_ / 2;
    }
  } else {
    ppArmed_ = false;
  }
  const int headMaxMs = static_cast<int>(std::lround(kHead1MaxMs));

  // Spring scratch buffer: wraps springBuf_ (member, stable address). Built
  // once per block instead of once per sample -- bit-identical, the per-sample
  // AudioBuffer construction was pure overhead (see the spring feed below).
  float* springChannels[2] = {springBuf_.data(), springBuf_.data() + 1};
  juce::AudioBuffer<float> springTmp(springChannels, 2, 1);

  for (int i = 0; i < numSamples; ++i) {
    // Mono input for the per-lane engine (2ch buffers are the mono-chain
    // mode: the engine is fed the average and writes both channels).
    const float x = isStereo ? 0.5f * (inL[i] + inR[i]) : inL[i];

    // --- Tempo sync: the LEADING active head (H1, else H2, else H3) gets
    //     min(noteMs, headMaxMs) -- HOLD AT MAX, no transposition; the other
    //     heads keep their 1 / 1.9 / 2.75 ratios around that base. ---
    if (syncMode_ && headMask_ != 0) {
      hostBpmSmooth_ += 0.002 * (hostBpmTarget_ - hostBpmSmooth_);
      const double bpm = hostBpmSmooth_ > 0.0 ? hostBpmSmooth_ : 120.0;
      const int detent = juce::jlimit(0, 10, syncDetent_);
      const double noteMs = 60000.0 / bpm * kSyncDetents[static_cast<size_t>(detent)];
      const double d0Ms = std::min(noteMs, static_cast<double>(headMaxMs));
      // The leading head lands on d0Ms; the base divides back out its ratio.
      static const double kHeadMult[3] = {1.0, 1.9, 2.75};
      const double baseMs = d0Ms / kHeadMult[static_cast<size_t>(syncLead_)];
      baseDelay_[0] = static_cast<float>(baseMs * kHeadMult[0] * sampleRate_ / 1000.0);
      baseDelay_[1] = static_cast<float>(baseMs * kHeadMult[1] * sampleRate_ / 1000.0);
      baseDelay_[2] = static_cast<float>(baseMs * kHeadMult[2] * sampleRate_ / 1000.0);
    }

    // --- Wow & flutter: advance the 3 LFOs, sum to a +-1 wave ---
    float w = 0.0f;
    for (int k = 0; k < 3; ++k) {
      lfoPhase_[static_cast<size_t>(k)] += lfoInc_[static_cast<size_t>(k)];
      lfoPhase_[static_cast<size_t>(k)] -=
          static_cast<float>(std::floor(lfoPhase_[static_cast<size_t>(k)]));
    }
    // sinPhase takes cycles in [0,1) -- the floor wrap above guarantees it.
    // (Wavetable sine, FastWaveTables.h: max abs error 1.2e-6 vs std::sin.)
    w = (0.5714f * fw::sinPhase(lfoPhase_[0]) +
         0.2857f * fw::sinPhase(lfoPhase_[1]) +
         0.1429f * fw::sinPhase(lfoPhase_[2])) *
        wobbleDepth_;
    if (mode == kWarped)
      // Random-walk wow drift (StudioDelay's Drifter law): a slow ~0.2 Hz
      // wandering offset (a QUARTER of the LFO depth -- tuning round 1 T3:
      // slow if still lively) layered on top of the 3-LFO sum -- transport
      // trouble that never repeats the 3-LFO cycle.
      // Linear-interpolated through the deterministic walk table.
      {
        driftPhase_ += driftInc_;
        driftPhase_ -= std::floor(driftPhase_);
        const float tpos = driftPhase_ * 1024.0f;
        const int idx = static_cast<int>(tpos);
        const float frac = tpos - static_cast<float>(idx);
        const float a = driftTable_[static_cast<size_t>(idx & 1023)];
        const float b = driftTable_[static_cast<size_t>((idx + 1) & 1023)];
        w += (a + frac * (b - a)) * (0.25f * wobbleDepth_);
      }

    // --- Tape write (push) BEFORE the head reads: the delay lines take the
    //     1-sample-old write (record-gated input + regenerated feedback); the
    //     current write is computed below, after the reads, and stored for the
    //     next sample -- push-then-pop, matching SpringReverb's delay order. ---
    for (auto& line : lines_)
      line.pushSample(0, tapeWrite_);

    // --- Read the three heads (wobble-scaled positions, clamped) ---
    float r0 = 0.0f, r1 = 0.0f, r2 = 0.0f;
    for (int h = 0; h < 3; ++h) {
      float d;
      if (mode == kDoubler)
        // Per-head decorrelation: the three heads get wow phase offsets
        // (+1/3, +2/3) and a +-0.3 % ratio detune, so they ENSEMBLE (slow
        // beat/chorus spread) instead of triple-copying one wobble.
        {
          const float phOff = (h == 0)   ? 0.0f
                              : (h == 1) ? (1.0f / 3.0f)
                                         : (2.0f / 3.0f);
          float wh = 0.0f;
          for (int k = 0; k < 3; ++k) {
            float ph = lfoPhase_[static_cast<size_t>(k)] + phOff;
            ph -= std::floor(ph);  // sinPhase takes cycles in [0,1)
            const float s = fw::sinPhase(ph);
            wh += (k == 0 ? 0.5714f : (k == 1 ? 0.2857f : 0.1429f)) * s;
          }
          d = std::max(
              1.0f, std::min(baseDelay_[static_cast<size_t>(h)] *
                                 kDoublerRatio[static_cast<size_t>(h)] *
                                 (1.0f + static_cast<float>(detuneOffset_)) *
                                 (1.0f + wh * wobbleDepth_),
                             static_cast<float>(maxRead)));
        }
      else
        // The detune offset multiplies the read rate (delay length) BEFORE the
        // wobble, so the wobble rides on top of it: (1 + detune) * (1 + w). At
        // the 0.5 default detuneOffset_ is 0.0, the (1.0f + 0.0f) factor is
        // exact, and the read stays bit-identical to the pre-detune path.
        d = std::max(
            1.0f, std::min(baseDelay_[static_cast<size_t>(h)] *
                               (1.0f + static_cast<float>(detuneOffset_)) *
                               (1.0f + w),
                           static_cast<float>(maxRead)));
      const float v =
          lines_[static_cast<size_t>(h)].popSample(0, d);
      if (h == 0) r0 = v;
      else if (h == 1) r1 = v;
      else r2 = v;
    }

    float playback = 0.0f;
    if (headMask_ & 0x1) playback += r0;
    if (headMask_ & 0x2) playback += r1;
    if (headMask_ & 0x4) playback += r2;

    // --- Spring: fed from the PRE-saturation signal ALWAYS (it stays live
    //     when record is off), 1 sample at a time through the scratch buffer
    //     (hoisted above the loop); the feed level is the dwell-driven
    //     springDrive_ (0 = no spring).
    springBuf_[0] = x * springDrive_;
    springBuf_[1] = x * springDrive_;
    spring_.process(springTmp);
    // The spring INPUT feed above stays always-on; only the RETURN is gated
    // (rev toggle) through a click-free 1-pole ramp.
    revGate_ += revGateCoef_ * (revGateTarget_ - revGate_);
    const float rev = 0.5f * (springBuf_[0] + springBuf_[1]) *
                      reverbLevelGain_ * revGate_;

    // --- Regeneration: playback -> generation coloration -> saturation ->
    //     feedback into the tape write side. ---
    float fb = playback;
    colorMem_ += colorLpfCoef_ * (fb - colorMem_);
    if (mode == kChrome)
      // Chrome-knee saturation swapped into the feedback path whole-term
      // (the Shiny-Tape law: asymmetric knees, even-order chrome colour).
      fb = chromeKneeSat(colorMem_ * 1.5f) * 0.9f * fbGain_;
    else if (mode == kPump)
      // Compandor-style slow comp pump (StudioDelay's compander concept): a
      // downward comp cell -- the gain swings [1-depth, 1] on a smooth ~0.8 Hz
      // sine (sine by construction, click-free) -- rides the feedback gain, so
      // the loop alternately starves and breathes.
      {
        pumpPhase_ += pumpInc_;
        pumpPhase_ -= std::floor(pumpPhase_);
        const float comp =
            1.0f - kPumpDepth *
                       (0.5f + 0.5f * fw::sinPhase(pumpPhase_));
        fb = fw::tanhSat(colorMem_ * 1.5f) * 0.9f * fbGain_ * comp;
      }
    else
      // The original law (M0 + every mode that is not Chrome/Pump -- Dirty's
      // feedback path is byte-identical to this, tuning round 1 T2).
      fb = fw::tanhSat(colorMem_ * 1.5f) * 0.9f * fbGain_;

    if (monoFlip)
      // Mono PP law (the RackDelay wet-delay mono idiom): alternate repeats
      // invert polarity on the feedback WRITE path. |sign| <= 1, so loop gain
      // is unchanged; the sign glides with the same endpoint-exact one-pole
      // (click-free by construction).
      {
        if (++ppCnt_ >= ppPeriod_ && ppPeriod_ > 0) {
          ppCnt_ = 0;
          ppMonoSignTarget_ = -ppMonoSignTarget_;
        }
        ppMonoSign_ += ppGlideCoef_ * (ppMonoSignTarget_ - ppMonoSign_);
        if (std::fabs(ppMonoSignTarget_ - ppMonoSign_) <= kPpSnapEps)
          ppMonoSign_ = ppMonoSignTarget_;
        fb *= ppMonoSign_;
      }

    // --- Record path: input drive -> tanh soft-clip -> record gate. This is
    //     the write pushed into the delay lines on the NEXT sample (the push-
    //     then-pop order above), so it is stored, not written, here. ---
    recGate_ += recGateCoef_ * (recGateTarget_ - recGate_);
    if (mode == kChrome)
      // Chrome-knee saturation swapped into the record path whole-term.
      tapeWrite_ = chromeKneeSat(x * driveGain_) * recGate_ + fb;
    else if (mode == kDirty)
      // Dirty (tuning round 1 T2): the DRIVE lives on the RECORD path -- the
      // same slope-preserving tanh boost shape (identical +-1 asymptote, SAME
      // unity small-signal slope, knee arriving at half the level; the 1/D
      // compensation keeps the quiet-pass gain identical), so the record stage
      // saturates early like a pushed tape machine. The feedback path stays
      // byte-identical to Standard's law: oscillation behavior does NOT become
      // easier. The +-10 safety clamp is the only excursion guard.
      tapeWrite_ = fw::tanhSat(x * driveGain_ * kDirtyRecDrive) *
                       (1.0f / kDirtyRecDrive) * recGate_ +
                   fb;
    else if (mode == kWarm)
      // Warm (tuning round 1 T4): record-path warmth + subtle grain, gated
      // together in ONE mode branch (per-mode state, reset on mode change):
      // (a) a gentle 1-pole LPF (~6 kHz) dulls the recorded signal with age;
      // (b) a subtle sample-and-hold amplitude texture (the grain concept,
      // held between virtual-clock ticks) smoothed by a fast pole so the
      // steps never click. Both ride the WRITE only -- the playback path and
      // the tape spine are untouched.
      {
        const float raw = fw::tanhSat(x * driveGain_);
        warmMem_ += warmCoef_ * (raw - warmMem_);
        grainPhase_ += grainInc_;
        if (grainPhase_ >= 1.0f) {
          grainPhase_ -= 1.0f;
          grainSeed_ ^= grainSeed_ << 13;
          grainSeed_ ^= grainSeed_ >> 17;
          grainSeed_ ^= grainSeed_ << 5;
          grainHold_ =
              static_cast<float>(grainSeed_ >> 8) / 8388607.5f - 1.0f;
        }
        grainMem_ += grainSmoothCoef_ * (grainHold_ - grainMem_);
        tapeWrite_ = warmMem_ * (1.0f + kWarmGrainDepth * grainMem_) *
                         recGate_ +
                     fb;
      }
    else
      tapeWrite_ = fw::tanhSat(x * driveGain_) * recGate_ + fb;
    if (mode == kSpliced)
      // Print-through: a faint ghost of the PREVIOUS generation's write
      // pre-echoes onto the record (the splice-and-splice-over tape law).
      // New per-mode state (printMem_), hard-skipped outside the mode,
      // reset on mode change.
      {
        tapeWrite_ += kPrintThroughGain * printMem_;
        printMem_ = tapeWrite_;
      }

    // --- Echo return: level -> bass HPF -> treble LPF -> splice dropouts ---
    float echo = playback * echoLevelGain_;
    hpfMem_ += hpfCoef_ * (echo - hpfMem_);
    echo -= hpfMem_;
    lpfMem_ += lpfCoef_ * (echo - lpfMem_);
    echo = lpfMem_;

    if (notchRemaining_ > 0) {
      --notchRemaining_;
      if (notchRemaining_ == 0)
        notchTarget_ = 1.0f;
    } else if (dropThreshold > 0u &&
               (lcg_ = lcg_ * 1664525u + 1013904223u) < dropThreshold) {
      const int ms = 5 + static_cast<int>(lcg_ % 26u);  // 5..30 ms
      notchRemaining_ =
          std::max(1, static_cast<int>(ms * sampleRate_ / 1000.0));
      if (mode == kSpliced)
        // Spliced: deeper notches -- the gain floor drops to -20 dB.
        notchTarget_ = kSplicedNotchFloor +
                       (1.0f - kSplicedNotchFloor) *
                           static_cast<float>((lcg_ >> 16) & 0xffu) / 255.0f;
      else
        // Depth up to -12 dB (gain floor 0.2512); a lighter tap is common.
        notchTarget_ = 0.2512f + 0.7488f *
                           static_cast<float>((lcg_ >> 16) & 0xffu) / 255.0f;
    }
    notchCurrent_ += 0.25f * (notchTarget_ - notchCurrent_);
    echo *= notchCurrent_;

    // --- Noise bed: hum + rumble + hiss (follows the echo return path) ---
    humPhase_ += humInc_;
    humPhase_ -= static_cast<float>(std::floor(humPhase_));
    lcg_ = lcg_ * 1664525u + 1013904223u;
    const float white =
        static_cast<float>(lcg_ >> 8) / 8388607.5f - 1.0f;  // -1..1
    rumbleMem_ += rumbleCoef_ * (white - rumbleMem_);
    hissMem_ += hissCoef_ * (white - hissMem_);
    const float bed = (fw::sinPhase(humPhase_) * 0.5f + rumbleMem_ * 0.5f +
                       hissMem_ * 0.5f) *
                      noiseGain_;

    // --- Sum the panned returns (+ the bed on the echo path) ---
    const float bedL = bed * eL;
    const float bedR = bed * eR;
    float wetL, wetR;
    if (stereoFlip)
      // PP stereo law (the RackDelay ppFlipGain_ idiom, adapted to the tape
      // wet sum): the ECHO ignores echoPan -- the bounce IS the side routing
      // -- and crossfades between the hard-L and hard-R endpoints per repeat
      // period (endpoint-exact glide). The reverb return and the bed KEEP
      // their existing pans (echo path only).
      {
        if (++ppCnt_ >= ppPeriod_ && ppPeriod_ > 0) {
          ppCnt_ = 0;
          ppFlipTarget_ = (ppFlipTarget_ >= 0.5f) ? 0.0f : 1.0f;
        }
        ppFlipGain_ += ppGlideCoef_ * (ppFlipTarget_ - ppFlipGain_);
        if (std::fabs(ppFlipTarget_ - ppFlipGain_) <= kPpSnapEps)
          ppFlipGain_ = ppFlipTarget_;
        // CONSTANT-POWER flip (the cos/sin equal-power pan law): the glide
        // gain maps onto the unit circle -- cos^2 + sin^2 == 1 for EVERY g --
        // so the total echo power is flip-position invariant. The earlier
        // linear (1-g)/g split dipped the combined energy -3 dB (each ear
        // -6 dB) at every glide midpoint: a periodic amplitude pump at the
        // bounce period. Endpoints: g=0 -> (1, 0) exactly; g=1 -> the float
        // pi/2 residual (-147 dB, inaudible); the endpoint-exact snap still
        // pins the GAIN state onto 0/1. cos/sin rather than the house
        // sqrt-balance idiom because sqrt(g) steps by sqrt(coef) ~ 0.064 in
        // the FIRST sample after a target flip -- a per-flip envelope tick
        // the smooth cos/sin onset does not have.
        const float theta = ppFlipGain_ * 1.5707963267948966f;
        const float gL = std::cos(theta);
        const float gR = std::sin(theta);
        wetL = gL * echo + rev * vL + bedL;
        wetR = gR * echo + rev * vR + bedR;
      }
    else
      {
        wetL = echo * eL + rev * vL + bedL;
        wetR = echo * eR + rev * vR + bedR;
      }

    // Safety clamp (the regeneration loop may self-oscillate at the top).
    wetL = std::isfinite(wetL) ? juce::jlimit(-10.0f, 10.0f, wetL) : 0.0f;
    wetR = std::isfinite(wetR) ? juce::jlimit(-10.0f, 10.0f, wetR) : 0.0f;
    // Stereo WIDTH of the wet (M/S fold, scheme (a): 0 = mono, 0.5 = native,
    // 1 = extended 2x side). w = 2*width, so the guard (w != 1.0) skips the
    // fold exactly at width=0.5 (native) -- bit-identical to the no-width
    // original; width=0 collapses to the mono mid on both channels. Inert on a
    // single (mono-lane) channel.
    if (isStereo) {
      const float w = 2.0f * static_cast<float>(params_.width);
      if (w != 1.0f) {
        const float m = 0.5f * (wetL + wetR);
        const float s = 0.5f * (wetL - wetR);
        wetL = m + w * s;
        wetR = m - w * s;
      }
    }
    outL[i] = wetL;
    if (isStereo)
      outR[i] = wetR;
  }
}
