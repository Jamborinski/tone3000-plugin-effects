#pragma once
#include <algorithm>
#include <array>

#include <juce_audio_basics/juce_audio_basics.h>

#include "dsp/SCFilters.hpp"
#include "dsp/SCSmoothed.hpp"
#include "engine/MultiCompDSP.hpp"

/**
 * StudioCompressor: a ChainBlockType::EFFECT block (Stage 2) wrapping the
 * multi-character compressor DSP core — an eight-character studio compressor.
 *
 * The engine (studiocomp::MultiCompDSP) is a full per-sample model:
 * per-mode detector/compressor laws (OPTO cells, FET cells, VCA laws,
 * console-bus emulation, Digital, and a 4-band Multiband) with hardware
 * emulation (transformers, tube/convolution coloration), oversampled
 * anti-aliasing, per-mode latency and a switched-duck on mode changes. It is
 * driven here only through its parameter API.
 *
 * The eight modes (the mode axis, `mode`): display names are the 2026-11-28
 * FET swap + PARALLEL rename (mode indices/behaviours are unchanged):
 *   0  OPTO        optical leveler (Gain knob + peak reduction; no
 *                  threshold/ratio/attack/release in this character)
 *   1  FET BLUE    blue-FET character (the DIRTIER voice; 5-position ratio
 *                  detent, shares the FET timing and threshold controls)
 *   2  VCA         classic VCA compressor (measured compress-law positions)
 *   3  BUS         console-bus compressor (3 ratio / 6 attack / 5 release
 *                  detents)
 *   4  FET BLACK   FET-style (the CLEANER voice; 11-position ratio detent)
 *   5  STUDIO VCA  slow studio VCA (float ratio, ms attack/release)
 *   6  DIGITAL     true-peak-capable digital compressor (the only mode with
 *                  a knee)
 *   7  PARALLEL    4-band multiband (all four bands take the same
 *                  threshold/ratio/attack/release/makeup)
 *
 * Control mapping (wrapper 0..1 -> engine units; per the mode's real ranges,
 * see StudioCompressor.cpp):
 *   threshold -> the mode's threshold (dB, where the character has one)
 *   ratio     -> the mode's ratio (positions for detent modes, :1 otherwise)
 *   attack    -> log across the mode's attack range
 *   release   -> across the mode's release range
 *   makeup    -> the mode's output/makeup gain (dB)
 *   mix       -> LEGACY NO-OP: persisted for saved-state compatibility only;
 *                the engine Mix is hardwired 100 % and the block-level Mix
 *                (ChainBlock::mixNormalized) is the one authoritative wet/dry
 *                control (see setParams).
 *   knee      -> soft knee 0..20 dB (0 = today's hard knee); live in FET
 *                BLUE/VCA/BUS/FET BLACK/STUDIO VCA/PARALLEL (OPTO has no
 *                threshold law; DIGITAL's own knee is the same knob)
 *   drive     -> the mode's input gain (FET/Studio VCA); inert elsewhere
 *   sag       -> 0..kSagMaxDb gain-reduction-dependent droop, post-engine (0 = off)
 *
 * Threading, like Delay/StudioDelay/Overdrive/RetroReverb: prepare() from
 * prepareToPlay arms the engine; setParams() on the message thread under
 * chainMutex; process() on the audio thread (the core allocates only inside
 * prepare()). The engine keeps its internal mix, so process() replaces the
 * buffer contents with the (mixed) output and only guards non-finite samples.
 */
// Post-EQ: a low shelf, a mid peak and a high shelf in series, applied to the
// engine output per channel. All frequency/gain/Q values are SmoothedValue
// (tau 0.02 s) so parameter moves never zipper; coefficients are re-designed
// only when a smoothed value's bits actually move (last-applied cache).
//
// Each band is true-bypassed with a click-free crossfade: a SmoothedValue
// blend (tau 0.02 s) targets 1 when |gainDb| > 0.05 and 0 otherwise. At
// 0 dB the band's coefficients are the exact identity (verified for the RBJ
// shelf/peak at A = 1), so y = w*filter + (1-w)*x is click-free by
// construction at both ends of the fade; when the blend decays to
// <= 0.0005 with target 0 the band is bypassed outright (no biquad
// processing, zero phase and CPU).
class PostEq {
 public:
  static constexpr float kShelfQ = 0.707f;
  static constexpr float kOffBlend = 0.0005f;
  static constexpr float kTau = 0.02f;

  void setSampleRate(double fs) noexcept
  {
    fs_ = fs;
    low_.reset();
    mid_.reset();
    high_.reset();
    fLow_.prepare(fs, kTau);
    gLow_.prepare(fs, kTau);
    fMid_.prepare(fs, kTau);
    gMid_.prepare(fs, kTau);
    qMid_.prepare(fs, kTau);
    fHigh_.prepare(fs, kTau);
    gHigh_.prepare(fs, kTau);
    bLow_.prepare(fs, kTau);
    bMid_.prepare(fs, kTau);
    bHigh_.prepare(fs, kTau);
  }

  void setTargets(float lowHz, float lowDb, float midHz, float midDb, float midQ,
                  float highHz, float highDb) noexcept
  {
    fLow_.setTarget(lowHz);
    gLow_.setTarget(lowDb);
    fMid_.setTarget(midHz);
    gMid_.setTarget(midDb);
    qMid_.setTarget(midQ);
    fHigh_.setTarget(highHz);
    gHigh_.setTarget(highDb);
    bLow_.setTarget(std::abs(lowDb) > 0.05f ? 1.0f : 0.0f);
    bMid_.setTarget(std::abs(midDb) > 0.05f ? 1.0f : 0.0f);
    bHigh_.setTarget(std::abs(highDb) > 0.05f ? 1.0f : 0.0f);
  }

  // Snap every smoothed value onto its target and re-derive the coefficients:
  // prepare() (fresh rate, no ramp) and reset() (clear state) both want this.
  void snapToTargets() noexcept
  {
    fLow_.snap(fLow_.targetValue());
    gLow_.snap(gLow_.targetValue());
    fMid_.snap(fMid_.targetValue());
    gMid_.snap(gMid_.targetValue());
    qMid_.snap(qMid_.targetValue());
    fHigh_.snap(fHigh_.targetValue());
    gHigh_.snap(gHigh_.targetValue());
    bLow_.snap(bLow_.targetValue());
    bMid_.snap(bMid_.targetValue());
    bHigh_.snap(bHigh_.targetValue());
    lastLowF_ = fLow_.value();
    lastLowG_ = gLow_.value();
    low_.setCoeffs(studiocomp::Biquad::shelf(fs_, fLow_.value(), gLow_.value(), kShelfQ, false));
    lastMidF_ = fMid_.value();
    lastMidG_ = gMid_.value();
    lastMidQ_ = qMid_.value();
    mid_.setCoeffs(studiocomp::Biquad::peak(fs_, fMid_.value(), gMid_.value(), qMid_.value()));
    lastHighF_ = fHigh_.value();
    lastHighG_ = gHigh_.value();
    high_.setCoeffs(studiocomp::Biquad::shelf(fs_, fHigh_.value(), gHigh_.value(), kShelfQ, true));
  }

  void reset() noexcept
  {
    low_.reset();
    mid_.reset();
    high_.reset();
    snapToTargets();
  }

  float process(float x) noexcept
  {
    x = bandLow(x);
    x = bandMid(x);
    x = bandHigh(x);
    return x;
  }

 private:
  // Advance a band's smoothers, re-designing the coefficients only when a
  // smoothed value's bits moved (last-applied cache), then run the
  // true-bypass crossfade for one sample.
  float bandLow(float x) noexcept
  {
    const float f = fLow_.next();
    const float g = gLow_.next();
    if (f != lastLowF_ || g != lastLowG_) {
      lastLowF_ = f;
      lastLowG_ = g;
      low_.setCoeffs(studiocomp::Biquad::shelf(fs_, f, g, kShelfQ, false));
    }
    const float w = bLow_.next();
    if (bLow_.targetValue() <= 0.5f && w <= kOffBlend)
      return x;  // true bypass: the biquad does not run at all
    return w * low_.process(x) + (1.0f - w) * x;
  }

  float bandMid(float x) noexcept
  {
    const float f = fMid_.next();
    const float g = gMid_.next();
    const float q = qMid_.next();
    if (f != lastMidF_ || g != lastMidG_ || q != lastMidQ_) {
      lastMidF_ = f;
      lastMidG_ = g;
      lastMidQ_ = q;
      mid_.setCoeffs(studiocomp::Biquad::peak(fs_, f, g, q));
    }
    const float w = bMid_.next();
    if (bMid_.targetValue() <= 0.5f && w <= kOffBlend)
      return x;
    return w * mid_.process(x) + (1.0f - w) * x;
  }

  float bandHigh(float x) noexcept
  {
    const float f = fHigh_.next();
    const float g = gHigh_.next();
    if (f != lastHighF_ || g != lastHighG_) {
      lastHighF_ = f;
      lastHighG_ = g;
      high_.setCoeffs(studiocomp::Biquad::shelf(fs_, f, g, kShelfQ, true));
    }
    const float w = bHigh_.next();
    if (bHigh_.targetValue() <= 0.5f && w <= kOffBlend)
      return x;
    return w * high_.process(x) + (1.0f - w) * x;
  }

  studiocomp::Biquad low_, mid_, high_;
  studiocomp::SmoothedValue fLow_, gLow_, fMid_, gMid_, qMid_, fHigh_, gHigh_;
  studiocomp::SmoothedValue bLow_, bMid_, bHigh_;
  double fs_ = 44100.0;
  float lastLowF_ = 0.0f, lastLowG_ = 0.0f;
  float lastMidF_ = 0.0f, lastMidG_ = 0.0f, lastMidQ_ = 0.0f;
  float lastHighF_ = 0.0f, lastHighG_ = 0.0f;
};

class StudioCompressor {
 public:
  static constexpr int kNumModes = 8;

  // Per-mode output level trim (dB), applied post-engine, pre-post-EQ as a
  // smoothed gain multiply (trimGain_). Measured from a 2 s stereo reference
  // at the documented defaults: the 8 modes span 35.6 dB of output level
  // (OPTO peaks above 0 dBFS, FET BLACK sits ~24 dB under), so each mode's
  // trim pulls it toward the common mean. The gain ramps over kTrimTau on a
  // mode change (click-free) and snaps in place in prepare()/reset().
  static constexpr float kModeTrimDb[kNumModes] = {
      -11.80f, +23.80f, +6.64f, -5.16f, +11.69f, +3.05f, +9.75f, +6.38f};
  static constexpr float kTrimTau = 0.05f;  // 50 ms one-pole ramp on mode change

  // SAG: the FET Comp's program-dependent droop law, ported post-engine
  // (FetCompressor.cpp detect(): swellDb = kMaxSwellDb * min(1, grDb/12)).
  // The deeper the engine's gain reduction, the more the gain sags: up to
  // kSagMaxDb at kSagOnsetGrDb of GR, linear between, none at/below 0. The GR
  // is measured as the level gap between the engine input and the (trimmed)
  // output, each tracked by a one-pole follower on the FET Comp's own
  // 7-position attack/release ladders (same ms tables, same detent mapping,
  // driven by the block's attack/release params; the slow release is the
  // recovery). Zero latency (no lookahead): both followers read the current
  // sample. sag = 0.0 skips the stage entirely (bit-identical default).
  // See process() for the placement (after trimGain_, before the post-EQ).
  static constexpr float kSagMaxDb = 3.0f;      // full droop (FET kMaxSwellDb)
  static constexpr float kSagOnsetGrDb = 12.0f; // 0 -> full droop over this much GR (FET: grDb/12)
  // droop dB -> linear gain lookup (built in prepare()): the droop law spans
  // 0..kSagMaxDb dB, so a fixed-size table replaces the per-sample pow().
  static constexpr int kSagDroopTableSize = 1024;
  static constexpr int kSagAtkRelPositions = 7;
  static constexpr double kSagAttackMs[kSagAtkRelPositions] =
      {0.3, 0.5, 0.8, 1.5, 3.0, 5.0, 10.0};         // FET kAttackMs
  static constexpr double kSagReleaseMs[kSagAtkRelPositions] =
      {10.0, 25.0, 50.0, 100.0, 200.0, 400.0, 800.0};  // FET kReleaseMs

  static const char* modeName(int index);

  struct Params {
    int mode = 0;           // 0..7 (kNumModes)
    double threshold = 0.5; // 0..1 -> mode's threshold range
    double ratio = 0.5;     // 0..1 -> 1..20:1 log-ish (detent modes: positions)
    double attack = 0.5;    // 0..1 -> log across the mode's attack range
    double release = 0.5;   // 0..1 -> the mode's release range
    double makeup = 0.5;    // 0..1 -> the mode's output/makeup range (dB)
    double mix = 1.0;       // 0..1 -> LEGACY NO-OP (persisted for save
                            // compatibility; the engine Mix is hardwired 100 %
                            // and the block-level Mix is the authoritative
                            // wet/dry control -- see setParams).
    double knee = 0.0;      // 0..1 -> 0..20 dB soft knee (0.0 = today's hard-knee
                            // behaviour; OPTO has no threshold law and ignores it)
    double drive = 0.0;     // 0..1 -> mode input gain (FET/Studio VCA)
    double sag = 0.0;       // 0..1 -> 0..kSagMaxDb gain-reduction-dependent droop (0 = off)
    // Zero-latency toggle: 1.0 = the engine's mode-equalising latency pad is
    // OFF (default), 0.0 = pad ON -- the additive mode-equalising pad (the
    // deepest mode's base latency minus this mode's) on top of latencySamples().
    // Legacy control; in the None latency mode every base latency is 0, so the
    // pad there has nothing to equalise and stays 0.
    double zeroLatency = 1.0;  // 1.0 = pad OFF (default), 0.0 = pad ON
    // Post-EQ + sidechain HP (defaults = transparent: 0 dB gains, SC HP off).
    double scHp = 0.0;        // 0 -> Off; (0,1] -> 20..500 Hz log (detector only)
    double eqLowFreq = 0.465; // 0..1 -> 30..400 Hz log (0.465 ~= 100 Hz)
    double eqLowGain = 0.5;   // 0..1 -> -12..+12 dB
    double eqMidFreq = 0.5;   // 0..1 -> 200..5000 Hz log (0.5 = 1 kHz)
    double eqMidGain = 0.5;   // 0..1 -> -12..+12 dB
    double eqMidQ = 0.143;    // 0..1 -> 0.5..4.0 linear (0.143 ~= 1.0)
    double eqHighFreq = 0.667;// 0..1 -> 2000..16000 Hz log (0.667 ~= 8 kHz)
    double eqHighGain = 0.5;  // 0..1 -> -12..+12 dB
    // High-quality mode: LEGACY NO-OP (kept for save compatibility; superseded
    // by latencyMode below -- the old 0/1 toggle never shipped as a released
    // control on this branch). It is persisted and echoed but never read.
    double highQuality = 0.0;
    // The latency mode, three-way cycle (LatencyMode): 0 = None (the engine's
    // zero-latency path -- no compensation pad, no Opto output-stage delay, no
    // distortion local AA, latencySamples() reports 0), 1 = Stan (DEFAULT --
    // near-zero AA: the Opto output stage runs its curve at 2x the mode rate
    // with zero pad, and the distortion runs through its Local2xStage; per-mode
    // latency 0/11/18 host samples @44.1/48 kHz with the distortion off/on),
    // 2 = HQ (the classic oversampled path, whose true latency
    // latencySamples() reports to the host's PDC -- 73 @44.1/48 kHz Opto, 67
    // elsewhere, 79/91 at the doubled rates). Appended LAST: the field order
    // mirrors ChainBlock::studioCompressorParams()'s positional brace-init.
    double latencyMode = 1.0;
  };

  // Per-mode factory defaults (the "reset to this mode" voicing). Every mode
  // shares one Params struct, so the character-specific factory values live
  // here and are seeded onto the block on a mode change (ProcessorChain):
  //   - OPTO: the additive ratio/attack/release default to the RIGHT end
  //     (1.0 on each 0..1 face -> ratio 1.0, attack 0.01 ms, release 1.0 ms,
  //     a strict no-op), so a fresh OPTO block renders bit-identically.
  //     The left end (0.0) is gentler: leveler off / maximum smoothing.
  //   - FET BLACK: threshold 50/60 (the lerp(-60,0,t) face's exact -10 dB, the
  //     reference voicing the engine previously hardcoded).
  //   - DIGITAL: knee 0.5 -> the reference's 10 dB soft knee (the shared knee
  //     param's global default is 0.0 = hard, so DIGITAL keeps its 10 dB only
  //     via this mode default).
  // The other modes keep the Params defaults (0.5).
  static Params defaultsForMode(int mode);

  // Curated per-mode factory presets (the sibling presetForMode pattern of
  // RackReverb / StudioChorus / UniMod, widened to a small bank per mode):
  // a musical voicing on the stored 0..1 faces (the same faces the knobs
  // store; ScModeRanges.h maps them to each mode's real units). The mode
  // selector pushes presetForMode(mode) -- bank index 0 -- on a mode change,
  // replacing the user's edits exactly like the siblings' preset loaders;
  // the kernel's defaultsForMode re-seed (ProcessorChain) still runs first.
  // The remaining Params fields (sag/zeroLatency/EQ/SC HP/HQ) keep their
  // transparent defaults -- a preset is a voicing, not a routing change.
  // PARALLEL's bands are hardwired identical (setParams case 7), so one row
  // voices all four bands coherently by construction.
  struct Preset {
    const char* name;  // one-line musical intent
    double threshold, ratio, attack, release, makeup, knee, drive;  // 0..1 faces
  };

  // The primary voicing a mode change loads (bank index 0) as a full Params:
  // mode set to the (clamped) request, the seven faces from the preset, every
  // other field at its transparent default.
  static Params presetForMode(int mode);
  // The curated bank: 1..3 named voicings per mode (index 0 == presetForMode).
  static int presetCountForMode(int mode);
  static const Preset& presetAt(int mode, int index);

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  /** Lane hint (0 = left, 1 = right); the core is channel-symmetric so this
      only distinguishes the two stereo-chain 1-ch lane instances. */
  void setLane(int lane);
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const;

  // ---- Meter exposure (UI-thread safe) ----
  // The engine publishes its meters as per-block atomics with relaxed loads
  // (MultiCompDSP.hpp getGainReduction/getBandGainReduction/getInputLevel/
  // getOutputLevel): reading them from the UI thread IS their design, no
  // locking needed. Domains: gain reduction is dB, -60..0 (0 = idle,
  // negative = reduction); levels are peak dBFS at the engine's in/out with
  // a -60 floor.
  float gainReductionDb() const noexcept { return engine_.getGainReduction(); }
  // Per-band gain reduction (same dB domain) for PARALLEL/multiband; a band
  // outside the engine's band count reads 0.
  float bandGainReductionDb(int band) const noexcept {
    return engine_.getBandGainReduction(band);
  }
  float inputLevelDb() const noexcept { return engine_.getInputLevel(); }
  float outputLevelDb() const noexcept { return engine_.getOutputLevel(); }
  const Params& params() const { return params_; }
  bool ready() const { return prepared_; }

 private:
  studiocomp::MultiCompDSP engine_{};
  Params params_;
  PostEq postEq[2];  // post-EQ, one per channel (stereo-independent)
  studiocomp::SmoothedValue trimGain_{};  // per-mode output level trim (dB->linear)
  // SAG state: per-channel one-pole level followers (linear) on the engine
  // input and the post-trim output; their gap is the GR the droop law reads.
  // Idle (never read by process()) while params_.sag == 0, so the default
  // path is untouched.
  struct SagState {
    float inLevel = 0.0f;
    float outLevel = 0.0f;
  };
  SagState sag_[2]{};
  float sagAmount_ = 0.0f;   // 0..1 (params_.sag, from setParams)
  float sagAtkCoef_ = 0.0f;  // per-sample attack coefficient of the SAG followers (FET ladder)
  float sagRelCoef_ = 0.0f;  // per-sample release coefficient (the slow recovery, FET ladder)
  // droopDb -> 10^(-droopDb/20) over 0..kSagMaxDb, linear-interpolated in
  // process() (built in prepare(); read only while sag > 0).
  std::array<float, kSagDroopTableSize> sagDroopTable_{};
  double sampleRate_ = 0.0;  // armed in prepare(); 0 = not prepared (setParams skips the sag coefs)
  int lane_ = 0;
  bool prepared_ = false;
};
