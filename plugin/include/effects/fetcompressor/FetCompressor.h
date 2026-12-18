#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>

/**
 * FetCompressor: a ChainBlockType::EFFECT block (EffectKind::FetCompressor).
 *
 * A FET-style FEEDBACK compressor. This circuit has NO
 * threshold knob: the transfer curve is picked by the ratio buttons and the
 * amount of gain reduction falls out of the input level, which is the
 * behaviour this engine reproduces:
 *
 *   1. Side-chain EQ (detection path only): 2-pole HPF 20 Hz..1.2 kHz,
 *      2-pole LPF 3..20 kHz (-12 dB/oct), peaking band 30 Hz..16 kHz with
 *      -12..+12 dB whose bandwidth NARROWS as the gain rises (Q 1..3).
 *   2. Detection mix (five modes, from the 3-point DFT constants
 *      0.5 / sqrt(3)/2 = 0.8660254): Linked = L+R (a 6 dB hotter sum than
 *      Mid), Mid = 0.5(L+R), Side = 0.8660254(L-R), Dual = per-channel,
 *      Reversed = per-channel with the detectors cross-driven.
 *   3. Feedback detection: the detector reads the ALREADY-COMPRESSED signal
 *      (x * previous-sample GR), so a held level reads lower in the detector
 *      and the settled GR is softer than a feed-forward law gives (the
 *      feedback-design character: sweet and warm, slightly less accurate).
 *   4. One-pole envelope follower with 7-position attack / release ladders
 *      (coef = 1 - exp(-1/(t*sr)), the one-pole detector form).
 *   5. Ratio law: 6 dB quadratic soft knee with a RATIO-TIED threshold
 *      (higher ratio => higher threshold, by design): 4:1 -> -24 dB,
 *      8:1 -> -18 dB, 12:1 -> -12 dB, 20:1 -> -6 dB. Above the knee the
 *      GR follows the full (1 - 1/R) slope; the applied threshold is
 *      one-pole smoothed (~8 ms) so a continuous threshold turn is
 *      zipper-free.
 *   6. Program-dependent swell: the deeper the detector, the more EXTRA GR,
 *      up to +3 dB on the held body (the classic FET-circuit "the ratio
 *      increases a bit after the transient" material behaviour).
 *   7. "All" ratio button: all four ratios at once => FLAT response (no
 *      ratio GR; detection is skipped entirely) + ADDED distortion -- the
 *      soft-clip saturator (linear core into a tanh shoulder, bounded
 *      ceiling) as an odd-symmetric waveshaper.
 *
 * Zero latency (the house zero-latency law): Sag is
 * clamped to the 0..+10 ms "Loose" half (no look-ahead buffer, nothing
 * reported to the host). Positive Sag only delays the DETECTOR's
 * internal reading (a one-pole on the detection path), so fast transients
 * escape the gain-reduction decision -- it costs no host latency. The
 * one-sided 12-tap k13 FIR's ~4-sample group delay is dropped entirely
 * (it only smoothed the detector; a sub-kHz envelope does not need it).
 *
 * In/Out/Mix: the FET Compressor is an INLINE block (its Mix starts at 100%
 * wet, like the Compressor); In/Out are the block-level input/output gains
 * (the circuit's Input / MakeUp stage). process() replaces the buffer in
 * place; latencySamples() == 0.
 *
 * Threading: prepare() sizes the biquads; setParams() on the message thread
 * (under chainMutex) precomputes every per-sample coefficient (detector
 * ladders, biquad coefficients, mode); process() on the audio thread runs
 * the per-sample state with zero allocation.
 *
 * All Params are stored 0..1 (the UI scales are fraction01 / detent
 * scales); the human-facing units (ms, Hz, dB, ratio) are derived inside
 * setParams() so the stored value never escapes the 0..1 clamp (the
 * round-trip gate in test/src/effect_ui_scale_tests.cpp).
 */
class FetCompressor {
 public:
  // --- Engine limits ---
  // Max stored param (0..1) so a value never escapes the clamp.
  static constexpr double kMinParam = 0.0;
  static constexpr double kMaxParam = 1.0;

  // --- The five ratio buttons (the last is "All") ---
  static constexpr int kNumRatios = 6;
  // --- The 7-position attack / release ladders ---
  static constexpr int kNumAtkRel = 7;
  // --- The five detection modes (the DETECT knob axis; user-visible) ---
  static constexpr int kNumDetect = 5;
  // --- The six factory presets (INDEPENDENT of both other axes) ---
  static constexpr int kNumPresets = 6;
  // --- The eight circuit variations (the CIRCUIT axis; fetMode) ---
  // APPEND-ONLY contract: new modes append at the END, never renumber.
  static constexpr int kNumCircuitModes = 8;
  static constexpr int kCircuitClassic = 0;  // the shipped circuit, bit-identical
  static constexpr int kCircuitFeed = 1;     // feedforward detection
  static constexpr int kCircuitRms = 2;      // RMS/averaged detection
  static constexpr int kCircuitHard = 3;     // hard knee (width 0)
  static constexpr int kCircuitAuto = 4;     // program-dependent release
  static constexpr int kCircuitPreSat = 5;   // saturation before the gain cell
  static constexpr int kCircuitClean = 6;    // transparent hi-fi (sat bypassed)
  static constexpr int kCircuitSmooth = 7;   // gentle glue (sat bypassed)
  // Auto-mode release law: at full program depth (>= kAutoRelDepthDb of GR)
  // the release coefficient divides by kAutoRelStretch, i.e. the release TIME
  // stretches up to that factor (deeper GR -> longer release; a smooth
  // 1/(1 + (stretch-1)*depth) law between the two ends).
  static constexpr float kAutoRelStretch = 6.0f;
  static constexpr float kAutoRelDepthDb = 12.0f;

  // The four classic ratios (kRatios index 0..3). In the 6-position ratio
  // detent space (kNumRatios = 6) index 0 is the 1:1 bypass, the classic
  // ratios are detents 1..4, and "All" is detent 5 (kNumRatios - 1).
  static constexpr double kRatios[4] = {4.0, 8.0, 12.0, 20.0};
  // Ratio-tied soft-knee thresholds (higher ratio => higher threshold;
  // there is no threshold control by design). The user-facing
  // threshold param fine-tunes on top: a ratio change re-bases it to the
  // button's value (ProcessorChain's "fetRatio" branch), then the user's
  // adjustments persist until the next ratio change.
  static constexpr double kThresholdDb[4] = {-24.0, -18.0, -12.0, -6.0};
  static constexpr double kThrMinDb = -48.0;  // knob face: -48..+6 dB
  static constexpr double kThrMaxDb = +6.0;

  static double thresholdDbFromNorm(double n) {
    return kThrMinDb + (kThrMaxDb - kThrMinDb)
           * juce::jlimit(kMinParam, kMaxParam, n);
  }
  static double thresholdNormFromDb(double db) {
    return juce::jlimit(kMinParam, kMaxParam,
                        (db - kThrMinDb) / (kThrMaxDb - kThrMinDb));
  }
  // The baseline a ratio change re-bases the threshold to. 1:1 (bypass) and
  // All-mode have no GR, so they park at the 8:1 baseline (-18 dB) like the
  // default. Detents 1..4 (4:1/8:1/12:1/20:1) use kThresholdDb[0..3].
  static double baselineThresholdNorm(int ratioIdx) {
    if (ratioIdx <= 0 || ratioIdx >= 5)
      return 5.0 / 9.0;  // -18 dB (8:1 baseline)
    return thresholdNormFromDb(kThresholdDb[static_cast<size_t>(ratioIdx - 1)]);
  }
  // The soft-knee width (dB) of the GR law: the parabola spans
  // [threshold, threshold + kKneeDb]; above it the GR follows the full
  // (1 - 1/ratio) slope.
  static constexpr double kKneeDb = 6.0;
  // The GR law (dB of reduction) for a level `overDb` above the threshold,
  // with slope A = 1 - 1/ratio: a textbook two-piece quadratic soft knee
  // (the house law shape -- cf. Compressor.h's vcaLawDb), C1-continuous:
  // zero GR at/below the threshold, a parabola rising from zero slope
  // across the knee, then GR = A*(over - K/2) -- the FULL (1 - 1/R) slope,
  // never ceilinged. Public for tests: pinned by the soft-knee regression
  // tests in fet_compressor_effect_tests.cpp.
  static float softKneeGrDb(float overDb, float ratio) noexcept {
    if (overDb <= 0.0f || ratio <= 1.0f)
      return 0.0f;
    const float a = 1.0f - 1.0f / ratio;
    const float k = static_cast<float>(kKneeDb);
    return (overDb <= k) ? (overDb * overDb / (2.0f * k)) * a
                         : (overDb - 0.5f * k) * a;
  }
  // Applied-threshold smoothing (~8 ms one-pole, ramped per sample in
  // process()): the threshold knob is a continuous -48..+6 dB face, so a
  // fast turn moves the applied threshold instead of stepping the GR.
  static constexpr double kThrSmoothSec = 0.008;
  // Applied-gain step smoothing (~2 ms one-pole, ramped per sample in
  // process()): ratio/attack/release are detent-quantised and the applied
  // gain used to step by up to ~12 dB in ONE sample on a detent change
  // (an audible click at high over-level). The one-pole on the APPLIED
  // linear gain spreads the step; it is FASTER than every release
  // coefficient (fastest release 10 ms), so real compression dynamics pass
  // through untouched -- only the discontinuity is absorbed. The same
  // coefficient also drives the saturation-path crossfade across the
  // bypass boundary (see process()).
  static constexpr double kGainSmoothSec = 0.002;
  // 7-position attack ladder in ms (pos 5 = 3.0 ms is the factory default).
  static constexpr double kAttackMs[7] = {0.3, 0.5, 0.8, 1.5, 3.0, 5.0, 10.0};
  // 7-position release ladder in ms (pos 4 = 100 ms is the factory default).
  static constexpr double kReleaseMs[7] = {10.0, 25.0, 50.0, 100.0, 200.0, 400.0, 800.0};
  // Sag (Loose half only, zero-latency): 0..+10 ms of DETECTOR-side
  // delay. 0 = direct (no smoothing).
  static constexpr double kMaxSagMs = 10.0;
  // Program-dependent extra GR ceiling (dB) on the held body.
  static constexpr double kMaxSwellDb = 3.0;

  // Post-compression Baxandall-style shelving EQ, per channel: a low shelf
  // (Body, 180 Hz) and a high shelf (Presence, 3.2 kHz), Q = 1/sqrt(2) each
  // (the classic Baxandall value), +/-8 dB at the ends. Both at 0 dB the
  // shelf pair is the EXACT identity (verified numerically) -> true bypass:
  // unity gain, zero phase shift.
  static constexpr double kBodyHz = 180.0;
  static constexpr double kPresenceHz = 3200.0;
  static constexpr double kShelfMaxDb = 8.0;
  static constexpr double kShelfQ = 0.7071067811865476;
  // Mid: a broad, amp-like peaking bell at 850 Hz (fixed), Q 0.85 (wide,
  // musical), +/-8 dB. Sits in series between Body and Presence. At 0 dB
  // the RBJ peaking is the exact identity -> true bypass.
  static constexpr double kMidHz = 850.0;
  static constexpr double kMidQ = 0.85;
  static double shelfDbFromNorm(double n) noexcept {
    return -kShelfMaxDb + 2.0 * kShelfMaxDb * juce::jlimit(0.0, 1.0, n);
  }

  // Sat: headroom / saturation trim. Drives the non-compression stage by
  // +/-kSatMaxDb around the normal value (sat = 0.5 -> unity pre-gain).
  static constexpr double kSatMaxDb = 12.0;
  // Non-All-mode make-up: the soft-clip's 0.75/kClipC core gain undone, so
  // noon is a transparent pass BELOW the knee (|x| <= kClipC). Above the
  // knee the tanh shoulder saturates at 1.0 pre-make-up, so the non-All
  // output ceiling is kSatMake * 1.0 ~ +1.08 dBFS: deliberate (the make-up
  // exists for low-level transparency; hot signals get a bounded soft top
  // instead of a hard clip). All mode applies NO make-up (its ceiling is
  // exactly 1.0): the distortion is the feature there.
  static constexpr float kSatMake = 0.85f / 0.75f;

  // The 3-point DFT constants: cos 60 deg and
  // sqrt(3)/2. Mid detection uses 0.5(L+R); Side detection uses
  // 0.8660254(L-R).
  static constexpr float kMidScale = 0.5f;
  static constexpr float kSideScale = 0.8660254f;

  struct Params {
    double ratio = 0.2;         // 0..1, 6 detents: 1:1 (bypass), 4:1, 8:1, 12:1, 20:1, All (default 4:1)
    double threshold = 4.0/9.0; // 0..1 -> -48..+6 dB (default = 4:1 baseline, -24 dB)
    double attack = 4.0 / 6.0;  // 0..1, 7 detents, default position 5
    double release = 3.0 / 6.0; // 0..1, 7 detents, default position 4
    double sag = 0.0;      // 0..1 -> 0..+10 ms detector delay (0 = direct)
    double scHp = 0.393;        // 0..1 -> 20 Hz..1.2 kHz HPF (log)
    double scLp = 1.0;          // 0..1 -> 3 kHz..20 kHz LPF (log)
    double body = 0.5;           // 0..1 -> -8..+8 dB low shelf @180 Hz (0.5 = 0 dB)
    double mid = 0.5;            // 0..1 -> -8..+8 dB peaking bell @850 Hz Q0.85 (0.5 = 0 dB)
    double presence = 0.5;       // 0..1 -> -8..+8 dB high shelf @3.2 kHz (0.5 = 0 dB)
    double sat = 0.5;           // 0..1 -> -12..+12 dB saturation drive (0.5 = normal)
    // Hidden tail: scBand/scBandGain are not user-exposed (the chain's
    // positional aggregate stops at `sat`, so they keep their NSDMI
    // defaults). `detect` IS user-facing now (the DETECT knob): it rides the
    // builder (ChainBlock::fetCompressorParams assigns p.detect = fetDetect),
    // never the positional aggregate. Order must stay LAST.
    double scBand = 0.502;      // 0..1 -> 30 Hz..16 kHz peaking band (log)
    double scBandGain = 0.5;    // 0..1 -> -12..+12 dB band gain (0.5 = flat)
    double detect = 0.0;        // 0..1, 5 detents: Linked, Dual, Reversed, Mid, Side (the DETECT knob; ChainBlock pushes fetDetect here via the builder)
  };

  // --- The two-axis contract: presets x detect modes ---
  // The preset axis is INDEPENDENT of the mode axis: picking a preset loads
  // the eleven user-facing knob values (a Preset11 row) and never touches the
  // detect mode; picking a mode never touches the knobs. The engine stores no
  // preset state -- the UI pushes the row's values through the normal params.

  // One preset row: the eleven user-facing Params fields, in the same order
  // (the hidden tail -- scBand/scBandGain/detect -- keeps its NSDMI defaults,
  // so a preset row never touches the detect axis).
  struct Preset11 {
    double ratio, threshold, attack, release, sag;
    double scHp, scLp, body, mid, presence, sat;
  };

  // The pinned row for a preset index (0..kNumPresets-1; out-of-range clamps).
  // Preset 0 (Studio) IS the Params default -- pinned by PresetReseedContract.
  static Preset11 presetForMode(int preset);
  // Display name / one-line character blurb per preset (UI popup + hover).
  static const char* presetName(int preset);
  static const char* presetBlurb(int preset);
  // The detect-mode names, in the ENGINE's mode order (the process() detect
  // switch is authoritative): 0 Linked, 1 Dual, 2 Reversed, 3 Mid, 4 Side.
  static const char* detectModeName(int mode);
  // The circuit-mode names (kCircuit* order -- the fetMode axis): engine-truth
  // names the mode button / combo show. 0 Classic .. 7 Smooth (append-only).
  static const char* circuitModeName(int mode);
  // One-line character description per circuit mode (the node strip's blurb).
  static const char* circuitModeBlurb(int mode);

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  // The circuit axis (fetMode): NOT a Params field -- Params' positional
  // aggregate stops at `sat`, so the mode rides its own setter. Pushed at
  // every engine-contact site beside setParams (ChainBlock::pushFetCompressor).
  // A change re-seeds both detectors (the detector semantics differ between
  // circuits; the 2 ms applied-gain glide absorbs the level step).
  void setCircuitMode(int mode);
  int circuitMode() const { return circuitMode_; }
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const { return 0; }

  const Params& params() const { return params_; }

  // --- Detent quantisation (public for the UI readouts / tests) ---
  static int ratioIndexFromNorm(double n) {
    return juce::jlimit(0, kNumRatios - 1,
                        static_cast<int>(std::lround(n * (kNumRatios - 1))));
  }
  static int atkRelIndexFromNorm(double n) {
    return juce::jlimit(0, kNumAtkRel - 1,
                        static_cast<int>(std::lround(n * (kNumAtkRel - 1))));
  }
  static int detectIndexFromNorm(double n) {
    return juce::jlimit(0, kNumDetect - 1,
                        static_cast<int>(std::lround(n * (kNumDetect - 1))));
  }

  // Public for tests: the derived per-block constants.
  int ratioIndex() const { return ratioIdx_; }
  bool isAllMode() const { return allMode_; }
  bool isBypassMode() const { return bypassMode_; }
  double derivedAttackMs() const { return kAttackMs[static_cast<size_t>(atkIdx_)]; }
  double derivedReleaseMs() const { return kReleaseMs[static_cast<size_t>(relIdx_)]; }
  double derivedThresholdDb() const {
    return (allMode_ || bypassMode_) ? 0.0 : thresholdDbFromNorm(params_.threshold);
  }
  double derivedSagMs() const { return sagMs_; }
  // GR meter exposure (StudioCompressor parity): the most recent sample's
  // applied gain reduction in dB, -60..0 (0 = idle, negative = reduction).
  // Updated by process() on the audio thread; the block's atomic mirror is
  // what the UI reads (ChainBlock::fetGrMeterDb via getMeterLevels "gr").
  float gainReductionDb() const noexcept { return grMeterDb_; }
  double derivedScHpHz() const { return scHpHz_; }
  double derivedScLpHz() const { return scLpHz_; }
  double derivedScBandHz() const { return scBandHz_; }
  double derivedScBandGainDb() const { return scBandGainDb_; }
  int detectIndex() const { return detectIdx_; }

 private:
  // --- One RBJ-cookbook biquad (state on the audio thread, coefficients on
  //     the message thread via setParams -- the control-rate split the other
  //     engine filters use) ---
  struct Biquad {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f;
    float a1 = 0.0f, a2 = 0.0f;
    // Target coefficients: the coefficient setters (the tone shelves AND
    // the SC filters) write these and process() ramps the live coefficients
    // toward them per sample, so real-time knob turns are zipper-free.
    // Biquad::reset() copies targets -> live, which is what preserves the
    // SC EQ tuning across a reset()/prepare().
    float b0t = 1.0f, b1t = 0.0f, b2t = 0.0f;
    float a1t = 0.0f, a2t = 0.0f;
    float mu = 0.0f;  // per-sample ramp (0 = instant)
    float x1 = 0.0f, x2 = 0.0f, y1 = 0.0f, y2 = 0.0f;

    // SC biquads: write the TARGETS (ramped in process() with the mu set in
    // prepare(), the same pattern as the shelves) -- zipper-free SC filter
    // turns, and Biquad::reset() (targets -> live) preserves the SC tuning.
    void setLowPass(double sr, double hz) noexcept;
    void setHighPass(double sr, double hz) noexcept;
    void setPeaking(double sr, double hz, double gainDb, double q) noexcept;
    // RBJ peaking bell, writes the TARGETS (ramped in process() like the
    // shelves) so real-time turns are zipper-free. 0 dB = exact identity.
    void setMid(double sr, double hz, double gainDb, double q) noexcept;
    // RBJ-style shelf from the verified analog prototype (0 dB = exact
    // identity): low -> gain at DC, high -> gain at Nyquist. Writes the
    // TARGETS; process() ramps toward them.
    void setShelf(double sr, double hz, double gainDb, double q, bool high) noexcept;
    void setTarget(float nb0, float nb1, float nb2, float na1, float na2) noexcept {
      b0t = nb0; b1t = nb1; b2t = nb2; a1t = na1; a2t = na2;
    }
    inline float process(float x) noexcept {
      if (mu > 0.0f) {
        b0 += mu * (b0t - b0); b1 += mu * (b1t - b1);
        b2 += mu * (b2t - b2); a1 += mu * (a1t - a1); a2 += mu * (a2t - a2);
      }
      const float y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
      x2 = x1; x1 = x;
      y2 = y1; y1 = y;
      return y;
    }
    void reset() noexcept {
      x1 = x2 = y1 = y2 = 0.0f;
      b0 = b0t; b1 = b1t; b2 = b2t; a1 = a1t; a2 = a2t;
    }
    // Clears the filter HISTORY only: a mode-entry re-seed drops the stale
    // SC memory without touching the live coefficients (the per-sample
    // ramp toward the targets continues uninterrupted).
    void clearHistory() noexcept { x1 = x2 = y1 = y2 = 0.0f; }
  };

  // --- One detector chain: SC EQ -> sag one-pole -> rectify ->
  //     one-pole envelope -> GR law. `detect()` returns the gain to apply to
  //     the CURRENT sample (the feedback tap uses the previous sample's GR). ---
  struct Detector {
    Biquad hp, lp, band;
    float sagPrev = 0.0f;  // sag one-pole state
    float env = 0.0f;     // rectified one-pole level (linear)
    float envSq = 0.0f;   // SQUARED-domain one-pole state (RMS circuit mode only)
    float grPrev = 1.0f;  // the applied GR of the previous sample (feedback)

    void reset() noexcept {
      hp.reset(); lp.reset(); band.reset();
      sagPrev = env = envSq = 0.0f;
      grPrev = 1.0f;
    }
    // Mode-entry re-seed (bypass/All -> compressing): clears the detector
    // MEMORY (envelope, sag, feedback tap, SC filter history) while
    // KEEPING the live biquad coefficients. The envelope starts at its
    // silence floor, which reads -140 dBFS in the GR law -> zero GR: the
    // attack ramps the gain in instead of a spike from a frozen value.
    void reseed() noexcept {
      sagPrev = env = envSq = 0.0f;
      grPrev = 1.0f;
      hp.clearHistory(); lp.clearHistory(); band.clearHistory();
    }
  };

  // The soft-clip as an odd-symmetric waveshaper: a linear core of gain
  // 0.75/kClipC (~-1 dB, a mild darkening) up to the knee at kClipC, then
  // a tanh shoulder that saturates at the +/-1.0 ceiling (pre-make-up). The
  // shoulder is C1 with the core at the knee (value 0.75, slope 0.75/c) and
  // its slope DECREASES monotonically toward 0 -- genuine saturation, never
  // expansion. Used in "All" mode (where the response is flat and the
  // distortion is the feature) and, with the kSatMake core make-up undone,
  // as the bounded non-All saturation stage.
  static constexpr float kClipC = 0.85f;
  // Shoulder headroom above the knee value and the tanh gain: kClipK gives
  // C1 continuity at the knee, dy/da = 0.25 * kClipK / (1 - c) = 0.75/c.
  static constexpr float kClipHeadroom = 1.0f - 0.75f;  // 0.25 of headroom
  static constexpr float kClipK = (0.75f / kClipC) * (1.0f - kClipC) / 0.25f;
  static float softClip(float x) noexcept {
    const float a = std::fabsf(x);
    if (a <= kClipC)
      return x * (0.75f / kClipC);
    const float s = (x > 0.0f) ? 1.0f : -1.0f;
    const float t = (a - kClipC) / (1.0f - kClipC);  // 0 at the knee, growing
    // 0.75 + 0.25*tanh(k*t): value -> the 1.0 ceiling; slope 0.75/c at t=0
    // (matches the core), strictly decreasing toward 0 beyond.
    return s * (0.75f + kClipHeadroom * std::tanhf(kClipK * t));
  }

  // One detector pass over the (mode-mixed) drive signal; returns the GR for
  // the current sample.
  float detect(Detector& d, float drive) noexcept;

  Detector detA_;  // L channel (or the sum/mid/side drive)
  Detector detB_;  // R channel (Dual / Reversed)

  // Tone-shelf state, per channel (shared coefficients, separate states):
  // lo = Body (low shelf @180 Hz), mid = Mid (peaking @850 Hz), hi = Presence
  // (high shelf @3.2 kHz). Signal order: Body -> Mid -> Presence.
  struct ShelfPair {
    Biquad lo, mid, hi;
    void reset() noexcept { lo.reset(); mid.reset(); hi.reset(); }
  };
  ShelfPair shelfL_, shelfR_;

  // Per-sample targets computed in setParams().
  float atkCoef_ = 0.0f;   // 1 - exp(-1/(t*sr))
  float relCoef_ = 0.0f;
  float sagCoef_ = 0.0f;    // 0..1 (0 = direct, no sag)
  float ratio_ = 8.0f;     // 4..20 (inert in All mode)
  float thrDb_ = -18.0f;   // target threshold, set in setParams (inert in All mode)
  float thrSmoothDb_ = -18.0f;  // applied threshold: one-pole toward thrDb_ per sample in process()
  float thrCoef_ = 0.0f;   // per-sample threshold-smoothing coefficient (~8 ms)
  // Detent-step suppression (set in setParams from kGainSmoothSec): the
  // per-sample one-pole on the APPLIED gain and on the saturation-path
  // crossfade (both use this one coefficient).
  float gainSmoothCoef_ = 0.0f;
  float grSmoothL_ = 1.0f;  // applied linear gain, one-pole smoothed (L)
  float grSmoothR_ = 1.0f;  // applied linear gain, one-pole smoothed (R)
  float satMix_ = 1.0f;     // saturation-path crossfade: 0 = dry (bypass path), 1 = saturated
  // Circuit axis (setCircuitMode): the active circuit variation, kCircuit*.
  int circuitMode_ = kCircuitClassic;
  // Auto-mode release law state/law: the last detector's GR in dB (the
  // program-depth the NEXT sample's stretched release reads -- one sample of
  // lag, causal); preSatMix_ is the Pre-Sat input-path crossfade (0 = dry
  // input, 1 = softClip(satIn*x)*kSatMake): glided with the same coefficient
  // as the applied gain so entering/leaving the mode cannot step the output
  // (a bare switch would stamp the shaper's core-gain step in ONE sample).
  float lastGrDb_ = 0.0f;
  float preSatMix_ = 0.0f;
  bool started_ = false;    // process() has run: pre-first-process setParams SEEDS state instead of ramping it
  float grMeterDb_ = 0.0f;  // last sample's applied GR in dB (-60..0, 0 = idle)
  int ratioIdx_ = 1;
  int atkIdx_ = 4;
  int relIdx_ = 3;
  int detectIdx_ = 0;
  bool allMode_ = false;
  bool bypassMode_ = false;  // 1:1 detent: the compression circuit is off
  double sagMs_ = 0.0;
  double scHpHz_ = 100.0;
  double scLpHz_ = 20000.0;
  double scBandHz_ = 700.0;
  double scBandGainDb_ = 0.0;
  double bodyDb_ = 0.0;   // Body low shelf gain (0 = identity)
  double midDb_ = 0.0;    // Mid peaking gain (0 = identity)
  double presDb_ = 0.0;   // Presence high shelf gain (0 = identity)
  float satIn_ = 1.0f;    // pre-clip drive gain (1.0 at noon)

  double sampleRate_ = 0.0;
  Params params_;

  void updateBiquads(Detector& d) const;
};
