#pragma once
#include <array>
#include <atomic>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

#include "Stress8Ranges.h"

/**
 * Stress8DSP: a ChainBlockType::EFFECT block (EffectKind::Stress8) — a stereo
 * compressor/limiter with six selectable saturation colors, five dynamics
 * laws, eight detector shapes, a tunable audio-path high-pass and a
 * three-band post EQ.
 *
 * Architecture (a feedforward level-detector compressor around a driven
 * input stage; every comment describes FUNCTION, never provenance):
 *
 *   input -> [IN drive] -> soft clipper (always on, the input stage's
 *           gentle saturation) -> split:
 *     DETECTOR (feedforward — clones the driven, clipped input):
 *         [SC HPF 100Hz, optional] -> [band-emphasis peaking EQ, optional]
 *         -> level follower (attack/release envelope; a dual-stage
 *         program-dependent release on the 10:1 character)
 *         -> soft-knee gain law (the selected ratio + Threshold + the
 *         selected dynamics law) -> gain
 *     AUDIO:
 *         the clipped input * gain * driveNorm -> [HPF knob, optional] ->
 *         [color shaper] -> [3-band post EQ] -> [MAKEUP]
 *
 *   The detector topology is selected by detectorMode (eight shapes): the
 *   sidechain filter detents (Clean / SC HPF / band emphasis / both), the
 *   sidechain LPF, RMS detection, mid/side detection (per-side gain) and
 *   feedback detection (the envelope taps the post-gain signal — an
 *   auto-leveling law).
 *
 *   The dynamics law (dynamicsMode) re-derives the gain computer: Feed (the
 *   classic feedforward law), FET (fast attack ladder, narrower knee,
 *   level-dependent release), Program (release stretches with reduction
 *   depth), Lift (an inverted knee — quiet passages are lifted, loud
 *   passages pass) and AtMod (attack/release modulated by a slow LFO).
 *
 *   The audio color is one of:
 *     0 Clean       — passthrough
 *     1 Dist 2      — 4x-oversampled asymmetric tanh saturation + DC block
 *     2 Dist 3      — 4x-oversampled symmetric tanh saturation
 *     3 Grit        — 4x-oversampled asymmetric clipper (a bias kink at
 *                     zero into a hard odd limit) + DC block
 *     4 Transformer — 4x-oversampled rational hysteresis-family curve with
 *                     a bias term, plus a drive-dependent low-end control
 *     5 Class A     — 4x-oversampled 5th-order odd polynomial into a soft
 *                     odd limit + a one-pole stabilizing smoother
 *
 *   Every shaped color runs a per-mode PRE-DRIVE into the waveshaper (the
 *   shapers sit post-compressor, where the signal is ~linear at nominal
 *   levels) plus a per-mode output level-match trim, so each color shows
 *   its own saturation and switching colors does not jump in volume.
 *
 *   The HPF knob and the post EQ are tunable smoothed bands (SmoothBand
 *   below): the HPF replaces the old fixed character (Off at the bottom
 *   face, then 20..500 Hz), and the post EQ is the StudioCompressor's
 *   three-band structure (low shelf / mid peak / high shelf) with true
 *   bypass while every band sits at 0 dB.
 *
 *   Stereo: the detector is linked by default — both channels feed ONE
 *   envelope (the louder channel's level) and ONE applied gain, keeping the
 *   image stable under compression. The M/S detector shape is the exception:
 *   it detects on the mid/side matrix and applies a gain per side.
 *
 * Control mapping (wrapper 0..1 faces -> real units; the single spelling of
 * every law lives in Stress8Ranges.h so the engine, the processor state and
 * the UI readouts can never drift):
 *   inputTrim  -> input trim, -24..+24 dB (linear, 0 dB at the centre face;
 *                 applied FIRST, ahead of the drive stage)
 *   inputGain  -> drive, 0..+30 dB (linear; the factory default is +14 dB,
 *                 Stress8Ranges.h kS8GainDefaultFace). The drive is an
 *                 operating point, not a level lift: the AUDIO path is
 *                 divided by the drive's small-signal gain (driveNorm_), so
 *                 the quiet-signal output is drive-independent and the
 *                 defaults render unity; the DETECTOR keeps the driven level
 *                 (higher drive still engages compression harder).
 *   threshold  -> -40..0 dBFS (linear; 0.55 = the -18 dBFS reference)
 *   attack     -> 0.05..30 ms (logarithmic)
 *   release    -> 50..3500 ms (logarithmic)
 *   hpf        -> audio-path high-pass: 0 = Off, (0..1] -> 20..500 Hz (log)
 *   outputGain -> makeup, -24..+24 dB (linear, 0 dB at the centre face)
 *   eq*Gain    -> post-EQ band gains, -12..+12 dB (linear, 0.5 = flat)
 *   eq*Freq/Q  -> the band tuning knobs (see Stress8Ranges.h)
 *   ratio        -> int index into the 8-step ratio table (1:1 .. NUKE)
 *   detectorMode -> int index into the 8 detector shapes
 *   audioMode    -> int index into the 6 color characters
 *   dynamicsMode -> int index into the 5 dynamics laws (Feed .. AtMod)
 *
 * Threading (the StudioCompressor contract): prepare() from prepareToPlay
 * arms the engine and does ALL allocation (temp buffers, the oversampling
 * stage, the gain-law tables); setParams() runs on the message thread under
 * the chain mutex; process() runs on the audio thread and allocates nothing
 * and takes no locks. The engine keeps its own meters as per-block relaxed
 * atomics: gain reduction is dB, -60..0 (0 = idle, negative = reduction);
 * the input/output levels are peak dBFS at the engine in/out with a -60
 * floor. Reading them from the UI thread IS their design — no locking.
 *
 * Latency: the shaped colors run a 4x oversampled waveshaper, which adds the
 * oversampler's filter latency; latencySamples() reports it (0 in the Clean
 * color, which is latency-free — the HPF and the post EQ are streaming
 * filters and add none). The chain sums this into the block's reported
 * latency so the DAW stays sample-aligned.
 */
class Stress8DSP {
 public:
  // ---- Choice axes (the ints are the SAVE contract; append-only). ---------
  static constexpr int kNumRatios = stress8::kS8NumRatios;
  static constexpr int kNumDetectorModes = stress8::kS8NumDetectorModes;
  static constexpr int kNumAudioModes = stress8::kS8NumAudioModes;
  static constexpr int kNumDynamicsModes = stress8::kS8NumDynamicsModes;
  static const char* ratioName(int index) { return stress8::s8RatioName(index); }
  static const char* detectorModeName(int index) {
    return stress8::s8DetectorModeName(index);
  }
  static const char* audioModeName(int index) { return stress8::s8AudioModeName(index); }
  static const char* dynamicsModeName(int index) {
    return stress8::s8DynamicsModeName(index);
  }

  // ---- Params: a POSITIONAL aggregate. The field order below is the save
  // contract — ChainBlock::stress8Params(), the ProcessorChain state places
  // and ProcessorState restore all mirror it EXACTLY. Reorder = corrupt. ----
  struct Params {
    double inputGain = stress8::kS8GainDefaultFace;  // 0..1 face -> 0..+30 dB drive (factory default +14 dB)
    double threshold = 0.55;   // 0..1 face -> -40..0 dBFS (0.55 = -18 dBFS)
    double attack = 0.5;       // 0..1 face -> 0.05..30 ms
    double release = 0.5;      // 0..1 face -> 50..3500 ms
    int ratio = 0;             // 0..kNumRatios-1 (1:1 .. NUKE)
    int detectorMode = 0;      // 0..kNumDetectorModes-1
    int audioMode = 0;         // 0..kNumAudioModes-1 (Clean / Dist 2 / Dist 3)
    double hpf = 0.0;          // 0..1 face -> 0 = Off, (0..1] -> 20..500 Hz log
    double outputGain = 0.5;   // 0..1 face -> -24..+24 dB makeup
    double eqLowGain = 0.5;    // 0..1 face -> -12..+12 dB (low shelf)
    double eqLowFreq = 0.465;  // 0..1 face -> 30..400 Hz log (~100 Hz)
    double eqMidGain = 0.5;    // 0..1 face -> -12..+12 dB (mid peak)
    double eqMidFreq = 0.5;    // 0..1 face -> 200..5000 Hz log (1 kHz)
    double eqMidQ = 0.143;     // 0..1 face -> 0.5..4.0 (~1.0)
    double eqHighGain = 0.5;   // 0..1 face -> -12..+12 dB (high shelf)
    double eqHighFreq = 0.667; // 0..1 face -> 2000..16000 Hz log (~8 kHz)
    // APPEND-ONLY tail (the save contract): the input trim rode in after the
    // original axis set -- the 2026-12 input redesign split the single Input
    // knob into a trim (here, applied FIRST) + the Gain drive (inputGain).
    double inputTrim = stress8::kS8InputTrimDefaultFace;  // 0..1 face -> -24..+24 dB trim (0.5 = 0 dB)
    // Second append: the dynamics law axis (Feed = the classic feedforward
    // computer every pre-wave-2 save meant).
    int dynamicsMode = 0;           // 0..kNumDynamicsModes-1 (Feed .. AtMod)
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& p);
  // State-restore entry (the C1Chorus pattern): identical behaviour — there is
  // no mode latch to re-seed, so a restore is just a set. Kept as its own name
  // so the call sites read the same as every other engine's restore path.
  void setParamsFromState(const Params& p) { setParams(p); }
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const;
  const Params& params() const { return params_; }
  bool ready() const { return prepared_; }

  // Meters (relaxed atomic loads; UI-thread safe). Domains documented above.
  float gainReductionDb() const noexcept { return grMeterDb_.load(std::memory_order_relaxed); }
  float inputLevelDb() const noexcept { return inMeterDb_.load(std::memory_order_relaxed); }
  float outputLevelDb() const noexcept { return outMeterDb_.load(std::memory_order_relaxed); }

 private:
  // A transposed-direct-form-II biquad (the detector EQ + the audio-path
  // tunable bands). Coefficients are normalised (a0 == 1); set by the RBJ
  // laws in the .cpp. TDFII keeps the state bounded for the gentle filters
  // used here.
  struct Biquad {
    double b0 = 0.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    double z1 = 0.0, z2 = 0.0;
    void reset() { z1 = z2 = 0.0; }
    double process(double x) {
      const double y = b0 * x + z1;
      z1 = b1 * x - a1 * y + z2;
      z2 = b2 * x - a2 * y;
      return y;
    }
  };

  // The audio-path band filter kinds (the RBJ writers below).
  enum class BandKind { HighPass, LowShelf, Peak, HighShelf };

  // A tunable second-order band on the audio path: an RBJ biquad whose design
  // point arrives one-pole-smoothed, behind a crossfaded in/out blend — knob
  // moves and bypass toggles are click-free. The StudioCompressor PostEq
  // pattern (smoothed targets + last-applied coefficient cache + true
  // bypass), standalone and in double precision. `targetA` is the band
  // frequency in Hz (<= 0 freezes it — the HPF's Off state); `targetB` the
  // gain in dB (shelves/peak) and `targetC` the Q (peak only).
  struct SmoothBand {
    static constexpr double kOffBlend = 0.0005;  // true-bypass floor
    static constexpr double kTauSeconds = 0.02;  // glide time constant
    BandKind kind{};  // fixed per slot; armed in prepare()
    Biquad biquad;
    double tauCoef = 0.0;  // one-pole retention (armed in prepare)
    double smoothA = 0.0, smoothB = 0.0, smoothC = 0.0;
    double blend = 0.0;    // crossfade weight (0 = dry, 1 = filtered)
    // Last-APPLIED design cache: coefficients are re-derived only when a
    // smoothed value actually changed (the StudioComp PostEq law).
    double lastA = 0.0, lastB = 0.0, lastC = 0.0;

    // Arm the one-pole glide rate for the current sample rate (defined in
    // the .cpp next to the band implementation).
    void arm(double fs);
    // Snap every smoothed value onto its target (prepare/reset: no ramp).
    void snapTo(double a, double b, double c, bool active) {
      smoothA = a; smoothB = b; smoothC = c;
      lastA = a; lastB = b; lastC = c;
      blend = active ? 1.0 : 0.0;
    }
    void resetState() { biquad.reset(); }
    // Re-derive the coefficients for the current smoothed design point.
    void designCoefs(double fs);
    // Advance the smoothers + the blend, re-design only on a bit move, then
    // crossfade one sample. True bypass (dry, filter not run) once the band
    // is inactive and the blend has decayed to the floor.
    double process(double fs, double x, double targetA, double targetB,
                   double targetC, bool active);
  };

  // Re-derive every per-sample coefficient from params_ + sampleRate_. Called
  // from prepare() (arms the rate) and setParams() (a face moved).
  void updateCoefs();
  // Snap the audio-path bands onto the current targets (prepare/reset).
  void snapAudioBands();
  // One <=kChunkSamples slice of the block: detector -> gain law -> audio mode
  // -> makeup, writing the result back into buffer[start .. start+len).
  void processChunk(juce::AudioBuffer<float>& buffer, int start, int len,
                    int numCh, float& blockMinGain, float& blockMaxIn,
                    float& blockMaxOut);
  // The 4x-oversampled saturation of one chunk (every shaped color). Reads
  // the compressed signal from compBuf_ (mono is duplicated into channel 1 by
  // the caller), writes the shaped signal to postBuf_.
  void processDistChunk(int len, int numCh);
  // The soft-knee gain law: detector envelope (linear magnitude) -> the
  // applied gain (linear, <= 1) for the selected ratio + dynamics law.
  double gainLaw(double envMag) const;
  // RBJ coefficient writers (see the .cpp).
  static void biquadHighPass(Biquad& b, double fs, double f0, double q);
  static void biquadLowPass(Biquad& b, double fs, double f0, double q);
  static void biquadPeaking(Biquad& b, double fs, double f0, double gainDb, double q);
  static void biquadShelf(Biquad& b, double fs, double f0, double gainDb, double q,
                          bool high);

  // ---- The chunking contract. --------------------------------------------
  // The chain can hand process() blocks larger than the oversampling stage's
  // initProcessing() size, so the block is sliced; every stage here is a
  // streaming filter / level follower, so state carries across slices and the
  // render is identical to one whole-block call.
  static constexpr int kChunkSamples = 2048;

  Params params_{};
  // Derived per-sample control state (all re-derived in updateCoefs()).
  double sampleRate_ = 0.0;
  bool prepared_ = false;
  double driveGain_ = 1.0;        // linear input drive (the Gain knob)
  double driveNorm_ = 1.0;        // audio-path unity normalization (1/driveGain_)
  double trimGain_ = 1.0;         // linear input trim (the In knob, ahead of the drive)
  double atkCoef_ = 0.0;          // envelope attack retention pole
  double relCoef_ = 0.0;          // envelope release retention pole
  double secRelCoef_ = 0.0;       // dual-stage (10:1) secondary release pole
  double rmsTauCoef_ = 0.0;       // RMS detector mean-square one-pole
  double atModInc_ = 0.0;         // AtMod: slow-LFO phase increment (turns/sample)
  double xfmrLpCoef_ = 0.0;       // transformer low-end one-pole retention
  double xfmrFolCoef_ = 0.0;      // transformer drive-follower retention
  double classASmCoef_ = 0.0;     // Class A smoother retention (OS rate)
  double outputGainLin_ = 1.0;    // linear makeup
  double thresholdDb_ = -18.0;    // the gain-law threshold (dBFS)
  double ratioR_ = 1.0;           // the selected ratio (>= 1)
  int ratioIndex_ = 0;
  int detectorMode_ = 0;
  int audioMode_ = 0;
  int dynamicsMode_ = 0;
  bool useHpf_ = false;           // detector-mode bit 0
  bool useEmph_ = false;          // detector-mode bit 1
  bool useLpf_ = false;           // detector detent: sidechain LPF
  bool useRms_ = false;           // detector detent: RMS detection
  bool useMs_ = false;            // detector detent: mid/side detection
  bool useFeedback_ = false;      // detector detent: feedback detection
  bool useShaped_ = false;        // audio-mode is a shaped color
  bool optoDualStage_ = false;    // 10:1 uses the dual-stage release
  bool dynFet_ = false;           // dynamics law: FET
  bool dynProgram_ = false;       // dynamics law: Program
  bool dynLift_ = false;          // dynamics law: Lift
  bool dynAtMod_ = false;         // dynamics law: AtMod
  double kneeWidthDb_ = 6.0;      // gain-law knee width (FET narrows it)
  // Audio-path band targets (re-derived in updateCoefs; the bands glide).
  double hpfHz_ = 0.0;            // 0 = Off
  bool hpfOn_ = false;
  double eqLowHz_ = 100.0, eqLowDb_ = 0.0;
  double eqMidHz_ = 1000.0, eqMidDb_ = 0.0, eqMidQ_ = 1.0;
  double eqHighHz_ = 8000.0, eqHighDb_ = 0.0;
  bool eqAnyActive_ = false;      // any band's target gain leaves 0 dB

  // ---- Per-channel detector / filter state (index 0 = L, 1 = R). ---------
  std::array<Biquad, 2> detHpf_{};   // side-chain high-pass (gated)
  std::array<Biquad, 2> detEq_{};    // band-emphasis peaking EQ (gated)
  std::array<Biquad, 2> detLpf_{};   // side-chain low-pass (gated)
  std::array<double, 2> rmsSq_{{0.0, 0.0}};    // RMS detector mean-square state
  std::array<double, 2> fbPrev_{{0.0, 0.0}};   // feedback detector: |post-gain| n-1
  std::array<double, 2> xfmrLp_{{0.0, 0.0}};   // transformer: low-end LP state
  std::array<double, 2> xfmrFol_{{0.0, 0.0}};  // transformer: drive follower
  std::array<double, 2> classASm_{{0.0, 0.0}}; // Class A: smoother state (OS rate)
  double atModPhase_ = 0.0;                   // AtMod: slow-LFO phase (turns)
  std::array<SmoothBand, 2> audioHpf_{};  // tunable audio-path high-pass
  // The post EQ, per channel: [ch][0 = low shelf, 1 = mid peak, 2 = high
  // shelf] — the StudioCompressor PostEq band order, after the audio
  // character and before the makeup.
  std::array<std::array<SmoothBand, 3>, 2> postEq_{};
  std::array<double, 2> envLevel_{{0.0, 0.0}};    // level follower (linear)
  std::array<double, 2> envSec_{{0.0, 0.0}};      // dual-stage secondary
  std::array<double, 2> dcX1_{{0.0, 0.0}};        // DC-blocker x[n-1]
  std::array<double, 2> dcY1_{{0.0, 0.0}};        // DC-blocker y[n-1]

  // ---- Oversampled saturation (Dist characters). --------------------------
  // 2 channels, 4x (factor 2 == 2^2), polyphase-IIR half-band, integer
  // latency so the reported figure is exact. Allocated/armed in prepare().
  juce::dsp::Oversampling<float> oversampler_{
      2, 2, juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, true,
      true};
  std::array<std::array<float, kChunkSamples>, 2> compBuf_{};  // compressed in
  std::array<std::array<float, kChunkSamples>, 2> postBuf_{};  // shaped out

  // ---- Meters (per process() call; relaxed atomics). ----------------------
  std::atomic<float> grMeterDb_{0.0f};    // -60..0 (0 = idle)
  std::atomic<float> inMeterDb_{-60.0f};  // peak dBFS, -60 floor
  std::atomic<float> outMeterDb_{-60.0f}; // peak dBFS, -60 floor
};