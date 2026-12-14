#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

#include <cmath>
#include <cstdint>

#include "engine/coeff_store.hpp"
#include "engine/allpass.hpp"
#include "engine/modulation.hpp"
#include "engine/delay_kernel.hpp"
#include "engine/biquad_bank.hpp"

/**
 * BbdDelay: a ChainBlockType::EFFECT block (EffectKind::BbdDelay).
 *
 * An analog BBD delay: a delay line with the time-warble,
 * high-frequency loss and saturation of a BBD analog device. The wet
 * signal is the delayed (echo) path only — the surrounding Mix on the block
 * blends it against the dry copy (wet-only output contract, like the other
 * effect blocks).
 *
 * Signal flow (mode 0 = the original law, bit-identically):
 *   Input(L,R) → write allpass (coloration, grain-gated) → delay line write
 *     (+ accumulating BBD noise, grain-gated; Splice adds print-through)
 *     → mod generator (slow wow LFO + slew-limited fast jitter; Warped adds
 *       the random-walk walk)
 *     → 64-tap windowed-sinc fractional read (+ gated TAP reads on the SAME
 *       kernel at the tap delays, sharing the same mod offset)
 *     → S&H grain hold (virtual clock; Chip runs the slower clock)
 *     → feedback tap (× feedback gain; Pump rides the compandor gain) -- the
 *       MAIN interpolated read ONLY: taps and mode adds never feed back, so
 *       the LTI stability bound |loop| ≤ 0.99·|LPF|·|FIR| < 1 is preserved
 *     → lowpass damper bank (tone = brightness)
 *     → soft-clip (dirt; Grit swaps in drive + wavefold, Warm the asymmetry)
 *     → stereo width (Haas lane offset)
 *     → wet output (Doubler adds the ensemble voices, Splice the dropout
 *       notches, LoFi the ZOH + quantiser, Chip the clock feed-through)
 *
 * Threading: prepare() from prepareToPlay sizes the delay line and arms the
 * modulation state; setParams() on the message thread under chainMutex;
 * process() on the audio thread with zero allocation.
 */
class BbdDelay {
 public:
  // Mode axis (the 2026-12 BBD mode wave; the TapeEcho/RackDelay SAVE
  // CONTRACT pattern). The mode is persisted as the int bbdDelayMode in
  // 0..kNumModes-1 and the numbers are NEVER renumbered -- appending a new
  // mode at the end is save-safe. The former indices 1-3 were DOCUMENTED-DEAD
  // (P7) and were never shipped or persisted with a live value (no UI surface
  // ever wrote bbdDelayMode, no factory preset carries a BbdDelay block, and
  // every load fallback is 0), so the wave reuses those indices -- save-safe
  // on the same evidence. M0 kStandard is the pre-wave law bit-identically
  // (the golden digest in bbd_delay_tests.cpp pins this): every mode-specific
  // block in process()/setParams() is a HARD-SKIPPED whole-term branch swap
  // (the original code stays in the else branch -- never multiply-by-0), and
  // every mode dynamics state resets on a mode change. The UI categories
  // (Standard / Character / Motion / Drive) are DISPLAY-ONLY grouping -- the
  // menu column headers carry the true mode int.
  enum Mode {
    kStandard = 0,  // the original BBD law, bit-identically (default; NO entry seed)
    kChip = 1,      // slower virtual clock (8 kHz hold); S&H floor + clock feed-through always-on
    kWarped = 2,    // organic random-walk warble over the wow sine + L/R decorrelation
    kPump = 3,      // compandor-style slow pump on the feedback gain (downward-only)
    kDoubler = 4,   // two detuned ensemble voices locked to the main time (NO entry seed)
    kGrit = 5,      // extra drive + wavefold on the feedback write
    kSplice = 6,    // splice dropouts + print-through ghost pre-echo on the write
    kLoFi = 7,      // read-path bit-depth reduction + ZOH (24 kHz hold)
    kWarm = 8,      // warmth LPF + soft asymmetry (always-on), grain floor, lazy warble
  };
  static constexpr int kNumModes = 9;
  static const char* modeName(int index) {
    // Display names only -- the mode INTS are the save-compat contract and
    // never move (the mode menu, the strip's mode line and the display-name
    // pins all read this table).
    static const char* names[kNumModes] = {"Standard", "Chip",    "Warped",
                                           "Pump",     "Doubler", "Grit",
                                           "Splice",   "LoFi",    "Warm"};
    return names[juce::jlimit(0, kNumModes - 1, index)];
  }

  // Wet level trim: the wet path is the delayed (echo) copy only; the house Mix
  // blends it against the dry copy, so the wet must sit at a NOMINAL level
  // (not a boost) like the other blocks. The read path is now a near-0 dB
  // windowed-sinc pair (P1), so a single-pass echo lands at ≈ the input level
  // and only a gentle trim is needed: 0.85 keeps the sustained 74%-feedback
  // repeat-train buildup (resonance sum of the decaying echoes) below the
  // house 1.0 peak ceiling -- the old 1.8 existed solely to compensate the
  // read lobe's ≈ -19 dB of darkness (it clipped at 3.73 with the old
  // 8× boost). The soft-clip SHAPE is unchanged; this only sets the wet's
  // base level before the block Mix.
  static constexpr float kWetLevel = 0.85f;

  // P8 (re-tuned, user m01003 "no actual delay"): live Time-knob moves glide
  // the delay target over a FIXED house glide time -- kTimeSlewMs matches the
  // rack Delay (Delay.h kTimeSlewMs = 24.0) and StudioDelay
  // (slewSamples = sampleRate * 0.024) laws exactly: a linear ramp from the
  // current live position to the new goal, click-free, never teleporting.
  // The wave's original P8 shipped a 0.25 samples/sample RATE cap (borrowed
  // from the Chorus LFO-edge slew, which guards +-5 ms of modulation): across
  // this block's 2 s range that is up to 8 s of convergence -- measured live
  // 2000 -> 200 ms move: the echo landed at 1600 ms and took 7.2 s to settle
  // ("sounds completely broken with no actual delay"). A COLD engine (no
  // samples processed since prepare/reset) still snaps, so set-then-render
  // flows are exact and renders at rest stay bit-identical.
  static constexpr double kTimeSlewMs = 24.0;

  // P4c virtual clock for the S&H grain: the fractional read is held between
  // ticks every kVirtualClockDiv samples (12 kHz hold rate at 48 kHz) and the
  // held↔interpolated blend is gated by the Grain knob (blend law,
  // lessons.md:8 -- no gain stages). grain=0 → pure interpolated read (exact
  // bypass, bit-identical to no-S&H).
  // REGRESSION NOTE (user m01008 "its all tinny sounding"): this was 8 (a
  // 6 kHz hold). A zero-order hold at 6 kHz puts its first S&H image at
  // clock ± f — for audio content that is 5-7 kHz, the harsh band — only
  // -13.8 dB under the carrier (measured, 1 kHz tone at grain=1 -- the
  // pre-wave-3 default; the factory Grain is now 0 = clean digital, and the
  // pin sets grain=1 explicitly so the hold-image law stays guarded for
  // whenever grain is raised;
  // -16.6 dB at 7 kHz), a metallic scrape on every echo. At a 12 kHz hold the
  // first images move to 11-13 kHz and sit <= -20 dB under the carrier, out
  // of the harsh band; real BBD clocks run far above the audio band, so the
  // 6 kHz "clock" was a modelling shortcut, not chip physics. Pinned by
  // ShHoldImagesStayOutOfTheHarshBand.
  static constexpr int kVirtualClockDiv = 4;

  // P4a BBD noise: one deterministic draw per sample added at the WRITE (so
  // it recirculates and the tails get progressively noisier like a real chip).
  // Scaled by grain (grain=0 = clean digital silence) and by sqrt(1-g²) so the
  // ACCUMULATED steady-state floor stays at kBbdNoiseAmp/√3·kWet ≈ -57 dBFS at
  // every feedback setting -- at or below the sibling BbdChorus measured
  // -54 dBFS ceiling for any Fb. Uniform draw in [-1, 1).
  static constexpr float kBbdNoiseAmp = 3.0e-3f;

  // Delay-line headroom (samples) added on top of 2·sampleRate when sizing
  // the 2 s line in prepare(): covers the 64-tap FIR ±31 window, the ±4-sample
  // mod perturbation, and write margin so the read never wraps into the
  // current write position.
  static constexpr int kDelayLineHeadroom = 256;

  // Haas width: the L/R lanes read the delay line ±this many samples apart at
  // width=1 (~12 smp ≈ 0.25 ms per side ≈ 0.5 ms L/R split at 48 kHz, inside
  // the Haas precedence window). The width knob scales the offset linearly
  // (width=0 → haasOff=0 → L and R read the same position); the read shift is
  // applied by the per-lane DelayKernel::read, which clamps to line bounds.
  static constexpr int kMaxHaasSamples = 12;

  // --- Mode-wave constants (the 2026-12 wave; every mode stage is a
  // hard-skipped whole-term branch swap -- M0 never touches any of them) ---
  static constexpr int kChipClockDiv = 6;         // Chip: 8 kHz hold (vs 12 kHz)
  static constexpr float kChipFeedAmp = 2.5e-3f;  // Chip: feed-through burst at each hold tick
  // Chip: mode-internal GRAIN FLOOR (2026-12 clean-canvas round, user: grain/
  // dirt default 0 and every mode must still sound different there). The S&H
  // hold blend, the tap holds and the clock feed-through inside the Chip stage
  // ride max(knob grain, this floor) -- Chip sounds like a clocked chip with
  // Grain at 0% and raising Grain deepens it monotonically. The floor is
  // WET-path + feed-through only (the feedback taps read the interpolated
  // read BEFORE the blend, so the loop stays LTI); the write-side allpass and
  // the noise bed stay knob-gated (grain 0 there = the exact-bypass P21 law).
  static constexpr float kChipGrainFloor = 0.5f;
  // Warped: walk excursion at depth 1 (round-5 strengthening, user: "warped
  // and grit could sound more different vs standard" -- the walk measured
  // ~0.2 cents of pitch motion at the old 2.5-sample cap, 10x below the wow
  // sine, so the mode read identical to Standard. Round 6 (user re-auditioned
  // at 100% mix: "still sound really similar"): the +-10-sample walk was a
  // subtle smear on short bursts (burst-domain pluck echo measured only
  // 1.4x Standard's pitch p2p) -- at 40 samples with the 90 ms one-pole the
  // walk peak slope is 40/(0.09*sr) ~ 1.0e-2 smp/sample (~17 cents peak,
  // still ~25x under the 0.25-sample/sample slew cap) and the wander reads
  // obviously on 200-400 ms material.)
  static constexpr float kWarpMaxSamples = 40.0f;  // Warped: walk excursion at depth 1
  static constexpr double kPumpHz = 0.8;          // Pump: compandor rate (Hz, the
                                                  // TapeEcho borrow)
  static constexpr float kPumpDepth = 0.35f;      // Pump: downward-only gain swing (comp
                                                  // 0.65..1)
  static constexpr float kDoublerDetune = 0.007f;  // Doubler: ±0.7% ensemble voices
  static constexpr float kDoublerVoiceGain = 0.4f; // Doubler: per-voice wet level
  // Grit: extra feedback drive (round-5 strengthening: at the old 3.0 the
  // fold engaged only above |damp| = 0.2 -- recirculation at factory fb 0.3
  // never got there and the mode measured THD 0.39% vs Standard's 0.40%,
  // i.e. inaudible. Round 7 (user: "feedback repeats gets too aggressive"): 3.5
  // -- the engagement knee rises from |damp| ~ 0.074 to ~0.114, so each
  // recirculating pass folds LESS deeply (repeats stay edgy-but-musical)
  // while the fold still engages at factory feedback (the round-5 audibility
  // law); the Dirt knob still deepens above the floor as before.)
  static constexpr float kGritDrive = 3.5f;       // Grit: extra feedback drive
  // Grit: wavefold threshold (bounds the loop). Round 7 (user: "feedback
  // repeats gets too aggressive", onset at fb >= 0.5): 0.24 (round 6 ran
  // 0.25 with drive 4.5 -- the AGGRESSION was the fold DEPTH per pass, not
  // the cap: drive 3.5 + cap 0.12 settles the recirculating damp near the
  // knee, so each pass folds gently (~18% repeat THD vs round 6's 45%) while
  // the cap stays close to round 6's level (the loud hot tail at fb >= 0.5
  // needs the recirculation mass back). The engagement knee |damp| >
  // t/(kGritDrive*0.75) = 0.091 keeps the fold alive at factory fb (the
  // round-5 audibility law); the boundedness law is the cap + the 0.99 loop
  // ceiling, both intact.
  static constexpr float kGritFoldT = 0.24f;      // Grit: wavefold threshold (bounds the loop)
  // Grit: mode-internal DRIVE FLOOR (2026-12 clean-canvas round): the effective
  // clip drive inside the Grit stage is max(knob dirt, this floor), so the
  // drive+fold engages at Dirt 0 and raising Dirt still bites harder.
  // Boundedness is the wavefold's cap (kGritFoldT * 0.5 per write), NOT the
  // loop gain -- the same law the old dirt-0.8 entry seed rode (its small-
  // signal drive factor was 0.9; the floor's is 0.75, milder).
  static constexpr float kGritDriveFloor = 0.5f;
  static constexpr float kPrintThroughGain = 0.06f;  // Splice: ghost pre-echo gain
  static constexpr float kSpliceNotchFloor = 0.1f;   // Splice: -20 dB dropout floor
  static constexpr double kSpliceDropPerSec = 2.0;   // Splice: dropout rate
  static constexpr int kLoFiZohDiv = 2;            // LoFi: 24 kHz ZOH hold
  static constexpr float kLoFiQuantScale = 128.0f;  // LoFi: ~8-bit read quantiser
  static constexpr float kWarmWarbleScale = 0.5f;  // Warm: warble dialed back
  static constexpr float kWarmGrainFloor = 0.2f;   // Warm: gentle grain floor
  static constexpr float kWarmAsym = 0.35f;        // Warm: asymmetric clip bias (Dirt-scaled)
  // Warm: mode-internal warm stage, ALWAYS-ON at Dirt 0 (2026-12 clean-canvas
  // round -- replaces the round-1 Dirt-gated asymmetry, which was identity at
  // Dirt 0): a gentle one-pole warmth LPF plus the asymmetric soft clip with a
  // drive floor. UNIT small-signal gain (the LPF is |H| <= 1; softClipWarm is
  // slope-limited <= 1 everywhere), so the loop stays bounded by the 0.99 cap
  // * |H_lpf| in every tone position -- no accidental self-oscillation at fb
  // max; Dirt adds saturation on top (the floor only sets the always-on base).
  static constexpr double kWarmLpfHz = 6000.0;     // Warm: warmth LPF corner
  static constexpr float kWarmDriveFloor = 0.4f;   // Warm: clip drive floor at Dirt 0

  // Tap spine: the toggle-gain glide time (linear-arm like the P8 time glide;
  // click-free on toggle on/off -- one-pole with an endpoint snap).
  static constexpr double kTapGainTauMs = 8.0;

  // FACTORY DEFAULTS (user-specified wave-3 set): house rule is that these
  // equal the ChainBlock.h bbdDelay* initializers, the ChainState parse
  // defaults and the ProcessorState load fallbacks (engine-defaults ==
  // chain-defaults), so a cold engine arms itself at the same values the
  // chain face shows. Time law (BbdDelay.cpp setParams + scales::
  // bbdDelayTimeMs in plugin/ui/core/KnobScale.h): maxDelay = 2*sampleRate,
  // ms(t) = t*2000 -> 270 ms is t = 270/2000 = 0.135 (12960 samples @ 48 kHz).
  struct Params {
    int mode = 0;        // 0..kNumModes-1 -- the mode axis (append-only save contract)
    double time = 0.135; // 0..1 -> delay ms: 270 ms @ ms(t)=t*2000 (glided on live moves, P8 house law)
    double feedback = 0.3; // 0..1 -> loop gain (owns the decay, P2): 30%
    double tone = 0.5;   // 0..1 -> BRIGHTNESS (0 = dark/damped, 1 = bright)
    double modRate = 0.5; // 0..1 -> wow rate (0.5..8 Hz) + jitter density
    double modDepth = 0.5; // 0..1 -> warble depth (wow + jitter, ≈4 smp max)
    double width = 0.5;  // 0..1 -> stereo width (Haas lane offset)
    double grain = 0.0;  // 0..1 -> BBD grain: allpass coloration + S&H hold +
                         //    noise. 0 = clean digital default (user-specified);
                         //    the kVirtualClockDiv fix still guards the texture
                         //    whenever grain is raised (ShHoldImagesStayOutOfTheHarshBand).
    double dirt = 0.0;   // 0..1 -> saturation
    // --- Tap spine (appended AFTER dirt -- the positional packer order in
    // ChainBlock.h must match). T1 is the MAIN read term: gated into the wet
    // sum by tap1 (default ON -- bit-identical to the pre-tap engine); toggling
    // it off mutes ONLY the main read's wet contribution (the loop keeps
    // recirculating and T2/T3 stay audible). Taps 2/3 are gated reads on the
    // SAME windowed-sinc kernel at the tap delays, sharing the same mod offset,
    // summed into the wet read BEFORE the grain/S&H blend. They NEVER feed back
    // (the feedback stays on the main interpolated read -- the LTI stability
    // bound is preserved). Toggle off = the tap term is hard-skipped, so a
    // taps-all-off sum collapses to the main read exactly (bit-identical to
    // the pre-tap engine).
    double time2 = 0.2;  // 0..1 -> tap 2 delay (same maxDelay mapping as time)
    double time3 = 0.3;  // 0..1 -> tap 3 delay
    double level2 = 1.0; // 0..1 -> tap 2 read level
    double level3 = 1.0; // 0..1 -> tap 3 read level
    double tap2 = 0.0;   // 0/1: tap 2 into the wet sum (default off)
    double tap3 = 0.0;   // 0/1: tap 3 into the wet sum (default off)
    double tap1 = 1.0;   // 0/1: the MAIN read into the wet sum (default ON)
  };

  // The per-mode ENTRY fidelity seed (the TapeEcho applyEntrySeed pattern): a
  // LIVE transition into a mode re-seeds the entry set to that mode's default
  // ONCE. This function is the SINGLE SOURCE OF TRUTH: BbdDelay::setParams
  // fires it on its modeChanged edge and ProcessorChain's bbdDelayMode setter
  // mirrors it onto the block fields so the knob positions match the DSP.
  // setParamsFromState pre-syncs the edge (a restore NEVER fires it), a
  // same-mode reselect never fires it (the modeChanged gate), and kStandard /
  // kDoubler have NO entry seed (M0 must stay bit-identical to the pre-wave
  // law).
  // Grain and Dirt are NEVER seeded (user 2026-12 clean-canvas round: "grain
  // and dirty to default to 0% and ... the other modes to sound different even
  // at those settings") -- selecting any mode leaves both knobs exactly where
  // the user put them. The modes that need texture at grain/dirt 0 carry
  // MODE-INTERNAL always-on stages instead (Chip's S&H floor kChipGrainFloor,
  // Grit's drive floor kGritDriveFloor, Warm's warm stage + grain floor), and
  // the knobs stay USER OVERLAYS that deepen the mode on top.
  static void applyEntrySeed(Params& p, int mode) {
    switch (juce::jlimit(0, kNumModes - 1, mode)) {
      case kChip:
        p.modDepth = 0.4;  // warble under the clock crunch (grain/dirt: NEVER
                           // seeded -- the S&H floor carries the character)
        break;
      case kWarped:
        p.modDepth = 1.0;  // the random walk scales with depth (round-5:
                           // full depth -- the strengthened walk needs it to
                           // read different vs Standard at entry)
        break;
      case kPump:
        p.feedback = 0.55; // loop alive enough for the pump to breathe
        break;
      case kGrit:
        p.feedback = 0.5;  // loop alive enough for the fold (dirt: NEVER
                           // seeded -- the drive floor carries the character)
        break;
      case kSplice:
        p.feedback = 0.6;  // generations to print through
        break;
      case kLoFi:
        p.tone = 0.35;     // the vintage floor is dark
        break;
      case kWarm:
        p.modDepth = 0.3;  // a lazy transport (grain/dirt: NEVER seeded --
                           // the warm stage + grain floor carry the character)
        break;
      default:
        break;  // kStandard / kDoubler: no entry seed
    }
  }

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  // NON-LATCHING restore (the TapeEcho/RackDelay setParamsFromState precedent):
  // adopts the saved state and syncs the mode latch edge (lastMode_) WITHOUT
  // re-firing the mode's entry seed -- loading a saved Chip/Grit/... state
  // must not re-seed the entry knobs over the user's saved values.
  void setParamsFromState(const Params& params);
  /** Lane hint (0 = left, 1 = right): picks the ±Haas read offset so the two
      stereo-chain lanes produce genuinely different L/R wet signals. */
  void setLane(int lane);
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const { return 0; }
  const Params& params() const { return params_; }
  bool ready() const { return prepared_; }

 private:
  // --- DSP state (all pre-allocated in prepare()) ---
  bbd::CoeffStore coeffs_;
  bbd::WriteAllpass allpassL_, allpassR_;
  bbd::DelayKernel kernelL_, kernelR_;
  bbd::ModulationGenerator modL_, modR_;
  bbd::BiquadBank biquadBank_;
  bbd::BiquadBank biquadBankR_;  // separate bank for R channel (stereo independence)

  // --- Control values (mapped from Params in setParams()) ---
  // The 480.0f initializers are never the live delay: prepare() arms
  // prepared_ before setParams(), so the goal is always mapped from the
  // stored params before the first process() (user m01721 cold-start fix).
  float delaySamples_ = 480.0f;   // live (glided) delay in samples, P8
  float delayGoalSamples_ = 480.0f;  // delay target set by setParams()
  int glideLeft_ = 0;      // glide samples remaining (0 = at rest), P8 house law
  float glideStep_ = 0.0f; // per-sample glide step while in flight
  bool delayWarm_ = false;       // true once process() has run since reset()
  float feedbackGain_ = 0.4f;     // loop gain
  int lane_ = 0;                  // 0 = left, 1 = right (setLane hint)
  int haasOff_ = 0;               // Haas read offset in samples (0..kMaxHaasSamples)
  float grain_ = 1.0f;            // 0..1 grain scale (allpass + S&H blend + noise)
  float dirtDrive_ = 0.0f;        // soft-clip drive amount
  float noiseScale_ = 0.0f;       // kBbdNoiseAmp·sqrt(1-g²), precomputed in setParams

  // --- P4c S&H grain state (virtual clock hold between ticks) ---
  int shCounter_ = 0;
  float heldL_ = 0.0f;
  float heldR_ = 0.0f;

  // --- P4a noise PRNG (xorshift32; seeded in reset() -> deterministic) ---
  uint32_t noiseState_ = 0x1234ABCDu;

  // --- Mode-wave state (all reset on a mode change and in reset(); every
  // consumer is hard-skipped outside its mode so M0 renders bit-identically) ---
  int mode_ = 0;                  // active mode (the process() branch selector)
  int lastMode_ = kStandard;      // latch: the entry seed fires only on a live edge
  int shDiv_ = kVirtualClockDiv;  // S&H clock divisor (Chip: kChipClockDiv)
  // Pump (compandor on the feedback gain)
  float pumpPhaseInc_ = 0.0f;     // cycles/sample (prepare)
  float pumpPhase_ = 0.0f;
  // Warped (organic random walk; A/B roles so the stereo chain's two mono
  // instances -- and the two channels of a 2-ch buffer -- decorrelate)
  float warpA_ = 0.0f, warpB_ = 0.0f;
  float warpTargetA_ = 0.0f, warpTargetB_ = 0.0f;
  int warpCntA_ = 0, warpCntB_ = 0;
  uint32_t warpSeedA_ = 0x9E3779B1u, warpSeedB_ = 0xC1A55ED1u;
  float warpCoef_ = 0.0f;         // one-pole toward the walk target (prepare)
  float warmA_ = 0.0f;            // Warm warmth-LPF one-pole coefficient (prepare)
  float modDepthF_ = 0.5f;        // mapped mod depth (walk amplitude scale)
  // Splice (dropouts + print-through)
  uint32_t spliceLcg_ = 0x2545F491u;
  uint32_t spliceDropThreshold_ = 178957u;  // ~2/s at 48 kHz (prepare rescales)
  int spliceNotchLeft_ = 0;
  float spliceNotchCur_ = 1.0f, spliceNotchTarget_ = 1.0f;
  float spliceCoef_ = 0.0f;       // notch-gain one-pole (prepare)
  float printMemL_ = 0.0f, printMemR_ = 0.0f;
  // LoFi (ZOH + quantiser on the wet read; one counter per lane -- both
  // increment once per sample, so a shared counter would run at 2x rate)
  int lofiCntL_ = 0, lofiCntR_ = 0;
  float lofiHoldL_ = 0.0f, lofiHoldR_ = 0.0f;
  // Chip (clock feed-through burst, refreshed at each hold tick)
  float chipFeed_ = 0.0f;
  // Warm (one-pole warmth LPF on the feedback path; per-channel state)
  float warmL_ = 0.0f, warmR_ = 0.0f;

  // --- Tap spine state ---
  float delay2Live_ = 0.0f, delay2Goal_ = 0.0f;  // tap 2 delay (glided, P8 law)
  int glide2Left_ = 0;
  float glide2Step_ = 0.0f;
  float delay3Live_ = 0.0f, delay3Goal_ = 0.0f;  // tap 3 delay
  int glide3Left_ = 0;
  float glide3Step_ = 0.0f;
  bool tap1On_ = true;                           // main-read gate (default ON)
  bool tap2On_ = false, tap3On_ = false;         // hard-skip gates
  float mainGate_ = 1.0f, mainGateTarget_ = 1.0f;  // main-read gate glide (click-free)
  float tap2Level_ = 0.0f, tap3Level_ = 0.0f;    // target gains (level or 0)
  float tap2Gain_ = 0.0f, tap3Gain_ = 0.0f;      // smoothed gains (click-free toggles)
  float tapGainCoef_ = 0.0f;                     // one-pole coefficient (prepare)

  // Soft-clip state (tanh saturation).
  // Clip law (ROUND-2 fix): out = tanh(x * 4d) / (4d) -- the SAME tanh curve
  // normalised to unit small-signal gain. The pre-fix law tanh(4dx)*0.1 had a
  // slope of 0.4*d, so at the Chip seed's Dirt 0.2 the feedback write lost
  // ~22 dB PER PASS: the loop gain was ~0.03*fb and the Fb knob could not
  // lengthen the tail at ALL (user round 2: "bringing up feedback still doesnt
  // increase the number of repeats" -- measured 1 repeat above -40 dBFS at
  // every Fb with Dirt 0.2, 15 with Dirt 0). Dividing by the slope restores
  // the P2 law ("the Fb knob owns the decay", engine/biquad_bank.hpp:64) at
  // EVERY Dirt; dirt=0 stays an EXACT identity (the early return), so the
  // Standard golden digest is bit-identical; the ceiling is 1/(4d) (d=1 ->
  // 0.25 heavy, d=0.2 -> 1.25 gentle) and the loop stays bounded because the
  // gain (0.99*|damper|) is < 1 independent of the clip.
  static float softClip(float x, float drive) {
    if (drive <= 0.0f) return x;
    const float g = 4.0f * drive;
    return std::tanh(x * g) / g;
  }

  // Grit wavefold: triangle-fold |x| into [0, t] preserving the sign --
  // continuous at |x| = t and bounded by t, so the fold caps the feedback
  // write and the loop stays bounded at max drive/feedback (the
  // AllModesAreBoundedAndFinite law).
  static float waveFold(float x, float t) {
    const float a = std::fabs(x);
    if (a <= t) return x;
    const float m = std::fmod(a, 2.0f * t);
      const float r = t - std::fabs(t - m);
      return (x < 0.0f) ? -r : r;
    }

  // Grit coarse quantisation grid (round-5 strengthening): 64 steps across
  // the full fold range (-kGritFoldT*0.5 .. +kGritFoldT*0.5), so the step is
  // kGritFoldT/64. Mean-neutral (symmetric grid, nearbyint) and a contraction
  // (|q(x)| <= |x| + step/2), so it cannot destabilise the loop; it aliases
  // by design -- the same legal grit rackDelay's Grit carries (its 7-bit
  // feedback grid) -- and gives every recirculating pass coarse step texture
  // even when the fold itself is only lightly engaged.
  static constexpr float kGritQuantScale = 64.0f / kGritFoldT;

  // Grit WET-OUTPUT stage (round 6): the user A/Bs the FIRST echo -- the
  // loudest, earliest sound -- at 100% mix, and the write-path fold only
  // colored recirculating repeats (first-echo THD measured 0.03% ==
  // Standard, ratio 1.0x). This stage runs the same coarse clip +
  // quantization family on the wet read itself, so the first echo comes out
  // audibly coarse/fuzzy. Output-side only: it NEVER touches the feedback
  // loop (the stability law stands on the write path alone); memoryless (the
  // mode-change click discipline); bounded by the fold cap + the quant grid.
  // Dirt deepens the drive above the floor, the same law as the write-path
  // stage. Round 7 (user: "sounds right but its loud" + the fb>=0.5 onset):
  // the stage moved from a HARD CAP (foldT 0.08 * makeup 5.0 = +-0.4 ceiling;
  // level-matched on sustained tones but squashed peaky material UP -- the
  // mean-rectified pluck level measured +6 dB over Standard, which is what
  // the ear heard as LOUD) to a GENTLE PEAK FOLD at overdrive ratio ~1.2
  // (foldT 0.26, wet drive factor 0.6 at Dirt 0): the fold only shaves the
  // top of the waveform, the coarse quant grid carries the texture, and the
  // linear-region gain fac*makeup = 1.05 keeps the level WITH Standard on
  // every stimulus (offline parameter study over (t, drive, makeup): the
  // 10-15% THD calm band with |avg-abs delta| <= 2 dB on sine AND pluck
  // exists only near ratio 1.2 -- THD vs ratio is non-monotonic because the
  // fold harmonics alias back into the measurement band differently per
  // ratio). Measured first-echo THD lands in the 10-15% band (round 6 ran
  // 31.5% = the fizz the user rejected). The sustained-tone TAIL window RMS
  // still runs below the full-render metric (crest flattening), so the r5
  // guard documents the characterized offset instead of chasing -3 dB. The
  // trim table can only trim DOWN, so any makeup lives here.
  static constexpr float kGritWetDrive = 0.8f;      // wet-stage drive (fold knee |x| > t/drive)
  static constexpr float kGritWetFoldT = 0.26f;     // wet-stage fold cap (+-0.26 pre-makeup)
  static constexpr float kGritWetMakeup = 2.1f;    // level restored after the fold
  // 64 steps across the full +-kGritWetFoldT folded range (derived so the
  // quant texture keeps its density when the fold threshold moves).
  static constexpr float kGritWetQuantScale = 64.0f / (2.0f * kGritWetFoldT);

  // Grit wet-output coarse clip + quantization (round 6) -- see the
  // kGritWet* constants. Shared by both lanes.
  static float gritWetStage(float x, float dirt) {
    const float drive =
        kGritWetDrive * (0.5f + 0.5f * std::max(dirt, kGritDriveFloor));
    const float folded = waveFold(x * drive, kGritWetFoldT);
    return std::nearbyint(folded * kGritWetQuantScale) / kGritWetQuantScale *
           kGritWetMakeup;
  }

  // Warm soft asymmetry, SLOPE-LIMITED (2026-12 clean-canvas round): each
  // polarity branch is softClip(x·asy, drive)/asy -- the /asy restores the
  // UNIT small-signal slope, so f'(x) = sech²(4·drive·asy·x) <= 1 EVERYWHERE
  // (the round-1 form applied the asymmetry BEFORE the clip, giving one
  // polarity a half-cycle linear gain of up to 1.35 -- an accidental
  // self-oscillation risk at fb max the stability law forbids). The asymmetry
  // now shows as per-polarity CEILING asymmetry (each branch tanh-bounded by
  // 1/(4·drive·asy)), the audible warm colouration; the gate still ramps in
  // with drive, and at drive = 0 the law collapses to the IDENTICAL pre-wave
  // softClip (identity). Warm's stage calls it with max(dirt, kWarmDriveFloor)
  // so the colouration is always-on at Dirt 0; Dirt deepens it on top.
  static float softClipWarm(float x, float drive) {
    const float gate = juce::jmin(1.0f, drive * 2.0f);
    const float asym = (x >= 0.0f) ? (1.0f + kWarmAsym * gate)
                                   : (1.0f - kWarmAsym * gate);
    return softClip(x * asym, drive) / asym;
  }

  // LoFi read quantiser: nearest-step quantisation (~8-bit grid).
  static float lofiQuant(float x) {
    return std::nearbyint(x * kLoFiQuantScale) / kLoFiQuantScale;
  }

  // xorshift32 draw helpers (fixed-seed -> deterministic; the same idiom as
  // the P4a noise PRNG).
  static uint32_t nextRand(uint32_t& s) {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
  }
  static float nextRandSigned(uint32_t& s) {
    return static_cast<float>(static_cast<int32_t>(nextRand(s) >> 8)) *
           (1.0f / 8388608.0f);
  }

  // Warped organic random walk: a smoothed random target re-picked every
  // ~43-85 ms and one-pole approached -- the read position wanders like a
  // tired clock instead of oscillating on the wow sine. Amplitude scales
  // with the mapped mod depth.
  float advanceWarpWalk(float& walk, float& target, int& cnt, uint32_t& seed) {
    if (--cnt <= 0) {
      cnt = 2048 + static_cast<int>(nextRand(seed) & 2047u);
      target = nextRandSigned(seed) * kWarpMaxSamples * modDepthF_;
    }
    walk += warpCoef_ * (target - walk);
    return walk;
  }

  // Reset every mode-gated dynamics state (called from reset() and on the
  // setParams modeChanged edge). Tap state is NOT mode dynamics -- the tap
  // spine is orthogonal to the mode axis and keeps its glide state.
  void resetModeDynamics() {
    pumpPhase_ = 0.0f;
    warpA_ = warpB_ = 0.0f;
    warpTargetA_ = warpTargetB_ = 0.0f;
    warpCntA_ = warpCntB_ = 0;
    // Lane-decorrelated seeds (the Warped L/R decorrelation law): the A/B
    // roles swap by lane, so the stereo chain's two mono instances walk
    // DIFFERENTLY (lane 0 vs lane 1) instead of mirroring the same walk.
    const bool lane1 = (lane_ > 0);
    warpSeedA_ = lane1 ? 0xC1A55ED1u : 0x9E3779B1u;
    warpSeedB_ = lane1 ? 0x9E3779B1u : 0xC1A55ED1u;
    spliceLcg_ = 0x2545F491u;
    spliceNotchLeft_ = 0;
    spliceNotchCur_ = 1.0f;
    spliceNotchTarget_ = 1.0f;
    printMemL_ = 0.0f;
    printMemR_ = 0.0f;
    lofiCntL_ = 0;
    lofiCntR_ = 0;
    lofiHoldL_ = 0.0f;
    lofiHoldR_ = 0.0f;
    chipFeed_ = 0.0f;
    warmL_ = 0.0f;
    warmR_ = 0.0f;
  }

  Params params_;
  bool prepared_ = false;
  double sampleRate_ = 48000.0;
};
