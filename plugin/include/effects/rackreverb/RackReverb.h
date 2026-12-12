#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

#include <cstdint>
#include <vector>

#include "reverbbuffer.h"

// RackReverb: an 80s studio-rack style reverb built on the in-tree reverb
// DSP core (wetverbbuf::ReverbBuffer). The engine resamples to a 24 kHz
// (or 48 kHz in rate48 mode) internal rate and applies 12-bit quantisation
// with TPDF dither, so the character is warm and grainy rather than
// clinical. Twenty-one modes across eight families (Room / Plate / Modal
// Plate / Chamber / Hall / Cathedral / Ambience / Spring) select a full
// parameter preset; the mode acts as a PRESET LOADER -- switching it writes
// the preset's values into the nine continuous fields (decay/damp/pre/
// diffuse/early/late/size/dark/hp), and the knobs then adjust them (the
// default mode is Hall; the continuous fields default to the mode-5 Hall
// preset's re-seed values, presetForMode(5)).
//
// The DSP output is 100% wet. The block writes the wet signal back over the
// buffer in place (mirroring RetroReverb); the chain's Mix (mixNormalized)
// then blends wet against the dry copy, so the per-block mix knob is the only
// dry/wet control. Width is a wrapper-layer M/S fold on the wet scratch
// (mirror of RackDelay.cpp).
//
// Global scope (no namespace), matching the other built-in effect classes
// (RetroReverb, RackDelay, ...).
class RackReverb {
 public:
  static constexpr int kMaxChannels = 2;
  static constexpr int kNumModes = 21;

  // Mode names, one per preset.
  static const char* modeName(int mode);

  // Mapping ranges (the knob domain -> the DSP unit). The preset re-seed
  // values below invert these exactly.
  static constexpr double kMinDecayFb = 0.25, kMaxDecayFb = 0.95;    // feedback
  static constexpr double kMinDampHz = 5000.0, kMaxDampHz = 10000.0; // hfDampHz
  static constexpr double kMaxPreMs = 80.0;                          // preDelayMs
  static constexpr double kMinDiffuseFb = 0.50, kMaxDiffuseFb = 0.90;  // allpassFeedback
  static constexpr double kMinBaseDelayMs = 5.0, kMaxBaseDelayMs = 40.0;
  static constexpr int kMinCombs = 4, kMaxCombs = 12;                // size -> numCombs
  static constexpr double kMinDarkHz = 6000.0, kMaxDarkHz = 12000.0; // out LP (0.16667 = 7.0 kHz Hall default)
  static constexpr double kMinHpHz = 20.0, kMaxHpHz = 500.0;         // out HP (0.15 = 92 Hz Hall default)

  struct Params {
    int mode = 5;                 // 0..20 (kNumModes); default = Hall
    // The nine continuous fields (0..1). Defaults = presetForMode(5)'s exact
    // re-seed values, so a fresh block IS the Hall preset (the exact preset
    // DSP values stay in force via the fieldsAtPreset gate -- audit B2).
    double decay = 0.7571;        // 0..1 -> feedback 0.25..0.95 (Hall: 0.78)
    double damp = 0.5;            // 0..1 -> hfDampHz 5000..10000 (Hall: 7500)
    double pre = 0.3125;          // 0..1 -> preDelayMs 0..80 (Hall: 25)
    double diffuse = 0.55;        // 0..1 -> allpassFeedback 0.50..0.90 (Hall: 0.72)
    double early = 0.22;          // 0..1 -> earlyLevel (Hall: 0.22)
    double late = 0.2;            // 0..1 -> lateLevel (Hall: 0.20)
    double size = 0.3714;         // 0..1 -> baseDelayMs 5..40 + numCombs 4..12 (Hall: 18 ms / 10)
    double dark = 0.16667;      // 0..1 -> out LP 6..12 kHz (Hall: 0.16667 = 7.0 kHz)
    double hp = 0.15;             // 0..1 -> out HP + in-loop HP 20..500 Hz (Hall: 0.15 = 92 Hz)
    // Character controls (the fidelity defaults are the HI-FI set; the Vint
    // latch reseeds them to the vintage set on a toggle, see setParams).
    double bits = 3.0;            // 0..3 detent -> 8/12/16/24-bit (3 = 24-bit hi-fi stock)
    double noise = 0.0;           // 0..1 dither floor; 0 = OFF, generates nothing (default; user spec), 1 = full TPDF floor
    double drive = 0.0;           // 0..1 -> +0..+12 dB
    double width = 0.5;           // 0..1 M/S fold (0 = mono, 0.5 = native stereo, 1 = extended)
    double rate48 = 1.0;          // 0/1 -> 24k/48k internal (1 = 48 kHz hi-fi stock)
    double modRate = 0.05;        // 0.01..1.0 Hz (real-unit, like rackDelayModRate)
    double modDepth = 0.0;        // 0..1, 0 = off (stock)
    // The Vint latch (0/1, default 0 = hi-fi). On each toggle it re-seeds the
    // four fidelity params (rate48/bits/noise/hp) to the OPPOSITE preset; after
    // the latch the knobs stay free (see setParams). 1 = 24k/12-bit/80 Hz
    // vintage floor, 0 = 48k/24-bit/clean/20 Hz hi-fi.
    double vint = 0.0;
    // Audit Wave D: the freeze latch (0/1, default 0 = live). 1 holds the wet
    // tail (the wrapper replays a recorded snapshot loop while the ENGINE
    // STATE IS PAUSED -- processStereo is skipped) and mutes the reverb
    // input; 0 resumes live rendering through a short crossfade. TRANSIENT by
    // design: never persisted (not in the chain state), implicitly released
    // by an internal-rate flip (the 24k/48k button or the Vint latch) and by
    // reset(), and a state restore always lands live. Not surfaced in the UI
    // (param plumbing only, so a future surface is a small additive change).
    double frozen = 0.0;
  };

  // The 0..1 re-seed values a mode's preset maps to on the nine continuous
  // fields (see presetForMode). The UI pushes these on a mode change so the
  // knob positions reflect the loaded preset; setParams() uses them to keep
  // the EXACT preset DSP values while the fields sit at their re-seed
  // positions (modeChanged + the presetActive path). dark/hp are simple
  // linear maps, so the preset stores them directly (no inverse needed).
  struct Preset9 {
    double decay, damp, pre, diffuse, early, late, size, dark, hp;
  };
  static Preset9 presetForMode(int mode);
  // The Early knob law (2026-12-10 user directive: "its the early knob that
  // is the problem"): the SINGLE shared mapping from the 0..1 Early KNOB
  // POSITION to the early blend GAIN handed to the engine. Identity at or
  // below the mode's design early (presetForMode(m).early == the mode's
  // earlyLevel, so every preset position maps to its exact design gain and
  // the low-knob feel is unchanged); above the design point the gain
  // compresses quadratically toward 2x the design early (floored for the
  // comb-less Spring rows) so full-scale lands near the design early/late
  // balance instead of the old linear excursion that read dry (+20..26 dB
  // above design on the low-design modes). Every gain derivation
  // (remapFromFields, loadPreset) routes through here; the fieldsAtPreset
  // gate stays in the knob-position domain.
  static double earlyKnobLaw(double position, double designEarly);
  // The raw per-mode preset table (public so the IR-dump test can drive the
  // engine directly at each mode's exact values with a seeded dither; the
  // lookup itself is stateless, so this is a visibility-only change). The
  // full `Mode` definition follows below; this forward-declares it so the
  // reference can appear here.
  struct Mode;
  static const Mode& presetTable(int mode);
  // True when the mode index differs between two param sets.
  static bool modeChanged(const Params& a, const Params& b);
  // Test seam (visibility-only, mirrors presetTable): true when the nine
  // fields sit at the last loaded preset's re-seed positions, i.e. the exact
  // preset DSP values are still in force. The B3 regression test pushes
  // presetForMode(m) and asserts this stays true per mode.
  bool fieldsAtPreset(const Params& p) const;

  struct Mode {
    float preDelayMs;
    float hfDampHz;
    int numCombs;
    float feedback;
    float allpassFeedback;
    int earlyPattern;
    float earlyLevel;
    float lateLevel;
    float baseDelayMs;
    // tone3000: per-mode base-delay multiplier (internal, NOT a knob):
    // baseDelayMs = (5 + 35*size) * baseDelayScale, so a mode can express
    // "12 combs at 6 ms" (Plate: size 1.0, scale 0.15) that the 5..40 ms
    // knob range alone cannot. 1.0 = every other mode.
    float baseDelayScale;
    float dark;  // tone3000: 0..1 dark target (out LP + in-loop curve)
    float hp;    // tone3000: 0..1 hp target (out HP + in-loop HP)
    // tone3000: per-mode 64-line FDN diffusion mix (Cathedral: 0.70, all
    // other modes 0). Internal (NOT a knob); 0 = stage off (bit-identical).
    float fdnLevel;
    // tone3000: per-mode shimmer-tail mix (Ambient: 0.50, all other modes 0).
    // Internal (NOT a knob); 0 = stage off (bit-identical).
    float shimmerLevel;
    // tone3000: per-mode modulated Dattorro figure-eight tank mix (Hall: 0.70,
    // all other modes 0). Internal (NOT a knob); 0 = stage off (bit-identical).
    float hallTankLevel;
    // tone3000: per-mode digital-spring reverb mix (Spring: 1.0, all other
    // modes 0). Internal (NOT a knob); 0 = stage off (bit-identical).
    float springLevel;
    // tone3000: per-mode low-mid fill mix (Warm Plate mode 8 = 0.39 and the
    // M7-tuned family, rows 12-20 at 0.4-0.75; all other modes 0 -- audit B9:
    // the old "CD Plate mode 8 / Lush Plate mode 11" note was stale, row 11
    // carries fill 0). Internal (NOT a knob); 0 = stage off (bit-identical).
    // Closes the systematic 125-500 Hz tail dip (residuals-base.md).
    float fillLevel;
    // tone3000: per-mode HallTank figure-8 per-tank loop gain (the tank decay).
    // Internal (NOT a knob). Every row with a tank stage (audit B9: rows
    // 5/7/9/10/11/16/17/18/19/20 -- the old "four tank modes" note predated
    // the M7-tuned family) carries a value < 1 so each decays to its target
    // T60 (the stock unit-magnitude loop was gain 1.0 = infinite sustain); all
    // other modes carry 0.0 (unused -- their tank is gated off by hallTankLevel
    // = 0). See research/ir-refs/residuals-darktank-fix.md.
    float tankLoopGain;
    // tone3000 (modal-plate fix): per-mode HallTank delay scale (1.0 = stock /
    // bit-identical). < 1 shortens the tank's main loop period so the residual
    // echo reads as colouration, not a discrete delay. Modal Plate (7): 0.08
    // (the table row is the null-tuned truth; the 0.25 figure in the mode-7
    // comment predates the final tune).
    float tankDelayScale;
    // tone3000 (Hall family uniqueness pass A): per-mode comb/tank/spring LFO
    // rate (Hz) + depth (0..1). Audit B5: repurposed as the modulation re-seed
    // source -- on a mode change (the drive-latch pattern in setParams) a row
    // carrying combModDepth > 0 writes its rate/depth into the user's free
    // modRate/modDepth knobs. One current row does (Concert Hall 10: 0.3 Hz /
    // 0.08); the other 20 carry 0 (the hall family's motion otherwise comes
    // from fdnLfoLevel/stereoSpread), so the re-seed is a no-op for them. The
    // knobs stay free after the latch; the seam lets a future per-row tuning
    // land without engine changes.
    float combModRate;
    // tone3000 (Hall family uniqueness pass A): per-mode comb LFO depth (0..1).
    // See combModRate.
    float combModDepth;
    // tone3000 (Hall family uniqueness pass A): per-mode FDN tap-LFO wobble
    // level (0 = off / bit-identical, 1 = full). Gives the FDN tail a slow
    // "swell" character (Ocean Hall: 1.0).
    float fdnLfoLevel;
    // tone3000 (Hall family uniqueness pass A): per-mode L/R comb delay spread
    // scale. 1.0 = the stock 0.25 ms spread (bit-identical). > 1 widens the
    // stereo image (Large Hall: 1.5), < 1 narrows it (Medium Hall: 0.7).
    float stereoSpread;
    // tone3000 (Hall/Plate uniqueness pass B): per-mode spectral levers. NSDMI
    // (C++17+ aggregate) so the 18 untouched rows' brace-init lists need no
    // change -- they take the bit-identical defaults; only the two tuned rows
    // (Rich Plate 16, Lush Plate 11) append their values.
    float combPeakHz = 0.0f;     // comb-feedback PEQ centre (0 = no PEQ)
    float combPeakQ = 1.0f;      // comb-feedback PEQ Q
    float combPeakDb = 0.0f;     // 0 = bypass (bit-identical)
    float combTaper = 1.0f;      // 1.0 = flat (bit-identical); < 1 = falling sweep
    float tankHfShelfHz = 0.0f;  // post-tank HF shelf corner (0 = no shelf)
    float tankHfShelfDb = 0.0f;  // 0 = bypass (bit-identical)
    // Per-mode drive (0..1 -> +0..+12 dB; 0 = off / bit-identical). The
    // mode-preset reseed writes this into the user's 0..1 drive field on a mode
    // change (the latch pattern); the user's Drive knob stays free afterward.
    float drive = 0.0f;
    // tone3000 (audit C3): per-tap early darkening slope -- early tap i's
    // one-pole LPF coef = 0.95 - slope*i (clamped [0.05, 0.99] in setTaps).
    // Default 0.05 = the historical fixed ramp (bit-identical); larger values
    // darken the later taps faster. NSDMI so the untouched preset rows keep
    // the default; only deliberately re-voiced modes append a value.
    float earlyTapSlope = 0.05f;
    // tone3000 (wetness restore 2026-12-10, user directive "do what makes it
    // more wet and less dry"): true = the early stages read the trusted
    // mono-sourced feed (C2-era semantics) instead of the C3 per-channel
    // comb feed. The C3 feed dropped the UNCORRELATED body -8.6 dB and
    // de-glued Rich Plate's crest 9.83 -> 13.23 (the user-heard "dry"
    // residue); mirror renders are bit-identical either way. Rich Plate 16
    // (wetness restore) plus Chamber 2 and Ambient 4 (measurement-driven
    // extension, user authorization "ok do it" 2026-12-10) carry true --
    // their early image-following is the documented paid cost
    // (HardPanEarlyFieldFollowsImage exclusion); every other row keeps the
    // C3 feed bit-identically.
    bool earlyFeedMono = false;
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  // Audit B6: the NON-LATCHING state-restore entry point (autosave /
  // setStateInformation). Assigns params_ + the mapped engine state exactly as
  // saved and syncs lastMode_/lastVint_/internalRate_ WITHOUT re-firing the
  // mode-change (drive/mod re-seed) or Vint-latch re-seeds -- a saved
  // post-latch state (vint = 1 with user-moved bits, or a saved mode != 5 with
  // user drive) restores to what the UI shows instead of being silently
  // overwritten by the mode/vint preset values.
  void setParamsFromState(const Params& params);
  void process(juce::AudioBuffer<float>& buffer);
  // tone3000: test seam -- re-seed the engine's dither RNG so two fresh
  // wrappers render deterministically identical output (mirrors
  // wetverbbuf::ReverbBuffer::setDitherSeed). Production never calls this; the
  // live path keeps the random_device-constructed stream.
  void setDitherSeed(unsigned seed) { reverb_.setDitherSeed(seed); }
  int latencySamples() const;
  const Params& params() const { return params_; }
  bool ready() const { return prepared_; }
  // Audit Wave D test seams: freeze activity (requested or crossfading) and
  // the fully-held state (engine paused, snapshot-loop replay owns the
  // output). See the frozen param + process()'s hold machinery.
  bool freezeActive() const { return freezeTarget_ || freezeAlpha_ > 0.0f; }
  bool freezeHolding() const {
    return freezeArmed_ && freezeTarget_ && freezeAlpha_ >= 1.0f;
  }

 private:
  // Map the nine 0..1 fields to the DSP units (used when a knob moves).
  void remapFromFields(const Params& p);
  // Load a preset's EXACT values into the mapped DSP state and remember the
  // preset's 0..1 re-seed values.
  void loadPreset(int mode);
  // The engine-side half of setParams()/setParamsFromState(): everything from
  // the fidelity params down (bit depth, internal rate, output filters, tank
  // gains, spectral levers, drive, modulation), reading the mapped state the
  // caller has already established (loadPreset + optional remapFromFields).
  void applyToEngine(const Params& p);
  // Audit Wave D: freeze hold machinery -- releaseHold() clears the hold
  // state + window (the armed recorder latch persists; the window re-warms),
  // ensureLoopBuffers() lazily allocates the snapshot window on the first
  // freeze request (so a never-frozen block does zero freeze work).
  void releaseHold();
  void ensureLoopBuffers();

  wetverbbuf::ReverbBuffer reverb_;
  juce::AudioBuffer<float> wetScratch_;  // stereo wet output for the DSP call
  // Audit C4: stereo input copy for the per-mode input pre-scale
  // (kModeInputScale) -- the engine consumes the caller buffer directly, so
  // the pre-scale is applied into this copy. Same lazy-sizing pattern as
  // wetScratch_ (2 x kMaxEngineBlock).
  juce::AudioBuffer<float> inScratch_;

  // Mapped DSP state (the values processStereo() actually runs with).
  float preDelayMs_ = 17.0f;
  float hfDampHz_ = 7500.0f;
  int numCombs_ = 4;
  float feedback_ = 0.62f;
  float allpassFeedback_ = 0.64f;
  int earlyPattern_ = 0;
  // tone3000: 0 = legacy earlyPattern burst, 1 = discrete image-source taps
  // (Room mode). Internal (not a knob); set per mode by loadPreset().
  int earlyStyle_ = 0;
  float earlyLevel_ = 0.26f;
  float lateLevel_ = 0.33f;
  float baseDelayMs_ = 7.0f;
  float dark_ = 0.16667f;  // tone3000: effective 0..1 dark (mode re-seedable)
  float hp_ = 0.05f;     // tone3000: effective 0..1 hp (mode re-seedable)
  // tone3000: per-mode stage levels (internal, not knobs); set by
  // loadPreset(). 0 = stage off (bit-identical).
  float fdnLevel_ = 0.0f;
  float shimmerLevel_ = 0.0f;
  // tone3000: Hall modulated-tank mix (mode 5 = 0.70, rest 0); set by
  // loadPreset(). 0 = stage off (bit-identical).
  float hallTankLevel_ = 0.0f;
  // tone3000: HallTank figure-8 per-tank loop gain (the tank decay); set by
  // loadPreset() from Mode.tankLoopGain. 1.0 = stock (infinite sustain); the
  // four tank modes carry a value < 1 for their target T60; non-tank modes
  // carry 0.0 (unused, tank gated off). 1.0 default = the pre-fix behaviour.
  float tankLoopGain_ = 1.0f;
  // tone3000 (modal-plate fix): per-mode HallTank delay scale; set by
  // loadPreset() from Mode.tankDelayScale. 1.0 = stock (bit-identical).
  float tankDelayScale_ = 1.0f;
  // tone3000: Spring digital-spring mix (mode 6 = 1.0, rest 0); set by
  // loadPreset(). 0 = stage off (bit-identical).
  float springLevel_ = 0.0f;
  // tone3000: CD Plate low-mid fill mix (mode 7 = 1.0, rest 0); set by
  // loadPreset(). 0 = stage off (bit-identical).
  float fillLevel_ = 0.0f;
  // tone3000 (Hall family uniqueness pass A): per-mode temporal/stereo
  // identity parameters; set by loadPreset(). Defaults = the stock
  // (bit-identical) values.
  float combModRate_ = 0.0f;   // per-mode comb LFO rate (Hz), 0 = off
  float combModDepth_ = 0.0f;  // per-mode comb LFO depth (0..1), 0 = off
  float fdnLfoLevel_ = 0.0f;   // per-mode FDN tap-LFO level, 0 = off
  float stereoSpread_ = 1.0f;  // per-mode L/R spread scale, 1.0 = stock
  // tone3000 (Hall/Plate uniqueness pass B): per-mode spectral levers; set by
  // loadPreset(). Defaults = the stock (bit-identical) values.
  float combPeakHz_ = 0.0f;    // comb-feedback PEQ centre (0 = no PEQ)
  float combPeakQ_ = 1.0f;
  float combPeakDb_ = 0.0f;    // 0 = bypass (bit-identical)
  float combTaper_ = 1.0f;     // 1.0 = flat (bit-identical)
  float tankHfShelfHz_ = 0.0f; // post-tank HF shelf corner (0 = no shelf)
  float tankHfShelfDb_ = 0.0f; // 0 = bypass (bit-identical)
  // tone3000 (audit C3): per-tap early darkening slope; set per mode by
  // loadPreset() (Mode.earlyTapSlope), pushed to the engine in applyToEngine.
  // 0.05 = the stock ramp (bit-identical).
  float earlyTapSlope_ = 0.05f;
  // tone3000 (wetness restore 2026-12-10): per-mode mono-sourced early feed
  // (Mode.earlyFeedMono); pushed to the engine in applyToEngine. false = C3
  // per-channel (bit-identical).
  bool earlyFeedMono_ = false;

  // tone3000: engine morph targets recomputed on every setParams(); the
  // engine glides toward them per internal sample.
  float inLoopHpA_ = 0.0f;  // in-loop low-end damping 1-pole HP coefficient
  float wetTrim_ = 1.0f;    // sqrt(8.0 / numCombs) wet-bus scale

  // -1 = no mode loaded yet: the FIRST setParams (mode 5) loads the mode-5
  // preset like any mode change (audit B2 -- with the old `= 5` init the
  // first setParams never fired loadPreset, so a fresh block ran the stale
  // member defaults with hallTankLevel_ 0 instead of the Hall preset).
  int lastMode_ = -1;
  bool presetActive_ = true;  // mapped state holds the exact preset values
  Preset9 presetFields_{};    // the 0..1 re-seed values of lastMode_
  double internalRate_ = 24000.0;  // tracks params_.rate48 for the switch
  // Audit B4: the mode-gain glide state. kModeGain spans 3.58x (11.1 dB) across
  // the table; applying it as a per-chunk constant stepped the wet level on
  // every mode switch over a continuous tail. process() now glides modeGain_
  // toward the active mode's table value per host sample (~75 ms time
  // constant) and snaps to it exactly once settled, so the steady state stays
  // bit-identical to the table. modeGainArmed_ forces the snap on the first
  // render after prepare()/reset() (a fresh engine has no tail to protect).
  float modeGain_ = 1.0f;
  bool modeGainArmed_ = false;
  // Audit C4: the per-mode INPUT pre-scale (kModeInputScale) -- the input-side
  // half of the per-mode level match that C4 moved out of kModeGain (which
  // keeps only a small residual trim, max x2). Glides with the same B4 time
  // constant and the same 1e-7-relative settle snap; modeGainArmed_ forces
  // the snap on the first render after prepare()/reset(), so both halves of
  // the match land together.
  float modeScale_ = 1.0f;
  double hostSampleRate_ = 48000.0;  // prepare()'s rate, for the glide coefficient
  // Audit Wave D: the freeze hold state. The mechanism is wrapper-level: the
  // engine is STATE-HELD (processStereo is skipped while fully frozen) and
  // the output is a circular replay of the recorded wet snapshot, so the
  // held tail cannot drift, DC-offset, or grow (bit-periodic replay), the
  // dither RNG literally pauses, and CPU drops during the hold. The recorder
  // arms on the FIRST freeze request (lazy: the window buffers allocate
  // there), so a never-frozen block does zero freeze work and its renders
  // are bit-identical to the pre-freeze code (pinned by
  // RackReverb.FreezeDefaultOffBitIdentity). Consequence, documented:
  // the first freeze of a session has a cold window -- it gates the input
  // and lets the tail drain (the StudioReverb freeze behaviour) while the
  // window captures; the hold engages as soon as the window is warm
  // (kFreezeLoopSeconds of armed recording), and every freeze after that
  // engages immediately.
  bool freezeArmed_ = false;     // recorder latched (a request has been seen)
  bool freezeTarget_ = false;    // hold requested (the param edge 0->1)
  bool freezeRequestPending_ = false;  // Audit W2-3: a request latched before
                                       // prepare(); prepare() re-arms from it
                                       // (cleared by release/reset/state)
  float freezeAlpha_ = 0.0f;     // 0 = live .. 1 = fully held (engine paused)
  float freezeGateF_ = 1.0f;     // input gate 1 = live .. 0 = muted
  int freezeRead_ = 0;           // snapshot read position (wraps at loopLen_)
  int64_t loopWrite_ = 0;        // snapshot write count (monotonic)
  int64_t recordedSamples_ = 0;  // samples recorded since the last clear
  std::vector<float> loopL_, loopR_;     // the snapshot window (lazy)
  std::vector<float> morphW0_, morphW1_; // seam-morph equal-power weights
  int morphX_ = 0;               // seam morph region length (samples)
  int loopLen_ = 0;              // window length (samples) = 2 s x rate
  float alphaInStep_ = 0.0f;     // per-sample fade-in / fade-out / gate steps
  float alphaOutStep_ = 0.0f;
  float gateStep_ = 0.0f;
  double lastFrozenParam_ = 0.0;  // edge tracking (the lastVint_ pattern)
  // The Vint latch: tracks params_.vint so setParams() re-seeds the four
  // fidelity params on an actual 0<->1 flip (the modeChanged/lastMode_ pattern)
  // while a no-op toggle leaves them alone. 0 (default) = hi-fi.
  double lastVint_ = 0.0;
  Params params_;
  bool prepared_ = false;
};
