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
 * A FET-style FET FEEDBACK compressor, cloned from the Arturia Comp FET compressor
 * reference analysis analysis ((purged)
 * analysis/Arturia/Compressors/Comp FET compressor/the reference notes). The FET compressor has NO
 * threshold knob: the transfer curve is picked by the ratio buttons and the
 * amount of gain reduction falls out of the input level, which is the
 * behaviour this engine reproduces:
 *
 *   1. Side-chain EQ (detection path only): 2-pole HPF 20 Hz..1.2 kHz,
 *      2-pole LPF 3..20 kHz (-12 dB/oct), peaking band 30 Hz..16 kHz with
 *      -12..+12 dB whose bandwidth NARROWS as the gain rises (Q 1..3).
 *   2. Detection mix (five modes, from the measured 3-point DFT constants
 *      0.5 / sqrt(3)/2 = 0.8660254): Linked = L+R (a 6 dB hotter sum than
 *      Mid), Mid = 0.5(L+R), Side = 0.8660254(L-R), Dual = per-channel,
 *      Reversed = per-channel with the detectors cross-driven.
 *   3. Feedback detection: the detector reads the ALREADY-COMPRESSED signal
 *      (x * previous-sample GR), so a held level reads lower in the detector
 *      and the settled GR is softer than a feed-forward law gives (the
 *      "sweets and warms, but not as accurate" feedback-design character).
 *   4. One-pole envelope follower with 7-position attack / release ladders
 *      (coef = 1 - exp(-1/(t*sr)), the measured one-pole detector form).
 *   5. Ratio law: hard-knee post-knee slope with a RATIO-TIED threshold
 *      (higher ratio => higher threshold, per the manual): 4:1 -> -24 dB,
 *      8:1 -> -18 dB, 12:1 -> -12 dB, 20:1 -> -6 dB.
 *   6. Program-dependent swell: the deeper the detector, the more EXTRA GR,
 *      up to +3 dB on the held body (the FET "the ratio increases a bit
 *      after the transient" material behaviour).
 *   7. "All" ratio button: all four ratios at once => FLAT response (no
 *      ratio GR) + ADDED distortion -- the measured 0.75/0.25 soft-clip
 *      saturator form (the source function in the reference notes sec.7b) as an
 *      odd-symmetric waveshaper.
 *
 * Zero latency (the reference notes sec.11, the house zero-latency law): Sag is
 * clamped to the 0..+10 ms "Loose" half (no look-ahead buffer, nothing
 * reported to the host). Positive Sag only delays the DETECTOR's
 * internal reading (a one-pole on the detection path), so fast transients
 * escape the gain-reduction decision -- it costs no host latency. The
 * one-sided 12-tap k13 FIR's ~4-sample group delay is dropped entirely
 * (it only smoothed the detector; a sub-kHz envelope does not need it).
 *
 * In/Out/Mix: the FET Compressor is an INLINE block (its Mix starts at 100%
 * wet, like the Compressor); In/Out are the block-level input/output gains
 * (the FET compressor's Input / MakeUp stage). process() replaces the buffer in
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
  // --- The five detection modes ---
  static constexpr int kNumDetect = 5;

  // The four classic ratios (index 0..3); "All" is index 4.
  static constexpr double kRatios[4] = {4.0, 8.0, 12.0, 20.0};
  // Ratio-tied hard-knee thresholds (higher ratio => higher threshold, per
  // the FET compressor manual: there is no threshold control). The user-facing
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
  // noon is a transparent pass (with a gentle ceiling above ~0.85).
  static constexpr float kSatMake = 0.85f / 0.75f;

  // The measured 3-point DFT constants (the reference notes sec.2 k3): cos 60 deg and
  // sqrt(3)/2. Mid detection uses 0.5(L+R); Side detection uses
  // 0.8660254(L-R).
  static constexpr float kMidScale = 0.5f;
  static constexpr float kSideScale = 0.8660254f;

  struct Params {
    double ratio = 0.4;         // 0..1, 6 detents: 1:1 (bypass), 4:1, 8:1, 12:1, 20:1, All (default 8:1)
    double threshold = 5.0/9.0; // 0..1 -> -48..+6 dB (default = 8:1 baseline, -18 dB)
    double attack = 4.0 / 6.0;  // 0..1, 7 detents, default position 5
    double release = 3.0 / 6.0; // 0..1, 7 detents, default position 4
    double sag = 0.0;      // 0..1 -> 0..+10 ms detector delay (0 = direct)
    double scHp = 0.393;        // 0..1 -> 20 Hz..1.2 kHz HPF (log)
    double scLp = 1.0;          // 0..1 -> 3 kHz..20 kHz LPF (log)
    double body = 0.5;           // 0..1 -> -8..+8 dB low shelf @180 Hz (0.5 = 0 dB)
    double mid = 0.5;            // 0..1 -> -8..+8 dB peaking bell @850 Hz Q0.85 (0.5 = 0 dB)
    double presence = 0.5;       // 0..1 -> -8..+8 dB high shelf @3.2 kHz (0.5 = 0 dB)
    double sat = 0.5;           // 0..1 -> -12..+12 dB saturation drive (0.5 = normal)
    // Hidden (not user-exposed): the chain's positional aggregate stops at
    // `sat`, so these three keep their NSDMI defaults. Order must stay LAST.
    double scBand = 0.502;      // 0..1 -> 30 Hz..16 kHz peaking band (log)
    double scBandGain = 0.5;    // 0..1 -> -12..+12 dB band gain (0.5 = flat)
    double detect = 0.0;        // 0..1, 5 detents: Linked, Dual, Reversed, Mid, Side
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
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
    // Target coefficients: setShelf() (the tone shelves) writes these and
    // process() ramps the live coefficients toward them per sample, so
    // real-time knob turns are zipper-free. The SC biquads (low/high pass,
    // peaking) still write the live coefficients directly.
    float b0t = 1.0f, b1t = 0.0f, b2t = 0.0f;
    float a1t = 0.0f, a2t = 0.0f;
    float mu = 0.0f;  // per-sample ramp (0 = instant)
    float x1 = 0.0f, x2 = 0.0f, y1 = 0.0f, y2 = 0.0f;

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
  };

  // --- One detector chain: SC EQ -> time-warp one-pole -> rectify ->
  //     one-pole envelope -> GR law. `detect()` returns the gain to apply to
  //     the CURRENT sample (the feedback tap uses the previous sample's GR). ---
  struct Detector {
    Biquad hp, lp, band;
    float twPrev = 0.0f;  // time-warp one-pole state
    float env = 0.0f;     // rectified one-pole level (linear)
    float grPrev = 1.0f;  // the applied GR of the previous sample (feedback)

    void reset() noexcept {
      hp.reset(); lp.reset(); band.reset();
      twPrev = env = 0.0f;
      grPrev = 1.0f;
    }
  };

  // The measured 0.75/0.25 soft-clip (the reference notes sec.7b the source function) as an
  // odd-symmetric waveshaper: core gain 0.75/c, then the 0.25/(1-c) gentle
  // slope into a +/-1 clamp. c = 0.85: the core is ~-1 dB (a mild darkening)
  // and the peaks fold at 0.85. Used only in "All" mode, where the response
  // is flat and the distortion is the feature.
  static constexpr float kClipC = 0.85f;
  static float softClip(float x) noexcept {
    const float a = std::fabsf(x);
    if (a <= kClipC)
      return x * (0.75f / kClipC);
    const float s = (x > 0.0f) ? 1.0f : -1.0f;
    return s * (0.75f + 0.25f * (a - kClipC) / (1.0f - kClipC));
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
  float thrDb_ = -18.0f;   // inert in All mode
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
