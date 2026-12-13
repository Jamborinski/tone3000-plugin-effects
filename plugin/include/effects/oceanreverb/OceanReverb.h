#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

#include "FastWaveTables.h"

#include <array>
#include <cmath>
#include <cstdlib>

/**
 * OceanReverb: a ChainBlockType::EFFECT block (EffectKind::OceanReverb).
 *
 * A wide Feedback Delay Network (FDN) reverb. The architecture:
 *
 *   1. Input diffusion  – a variable-tap allpass chain per channel (pre-smears
 *                         the input before it hits the FDN).
 *   2. FDN core         – kNumLines delay lines mixed through a signed,
 *                         orthonormal Hadamard diffusion matrix.
 *   3. Per-line DSP     – an LFO-modulated delay line, an allpass "tank"
 *                         diffusion chain, a two-pole LP + one-pole HP
 *                         feedback filter, and a tanh soft-clip.
 *   4. Stereo output    – bloom-weighted even/odd line panning (decorrelation)
 *                         followed by an M/S width reshape (spread).
 *
 * Mode axis (Mode enum, 0..kNumModes-1): the hybrid modes sit under the FDN
 * wash as OUTPUT-SIDE layers only (they never feed the FDN input), so the FDN
 * loop-gain law is untouched and every non-hybrid mode hard-skips the layer
 * entirely (level 0 at a fresh engine) -- the hall golden gate never sees a
 * hybrid op. kSpringBed (mode 4, display "Surf") interleaves a LOCAL
 * spring-family bank -- 5 golden-fan lines under 16-stage additive
 * dispersion, a SpringLine-recipe replication reduced to Ocean-local
 * constants (character wave commit 3: 3 -> 5 lines) -- driven from the
 * post-pan wet sum; kTankBed (mode 5, display "Swell") mixes a LOCAL compact
 * stereo tank bed (the LushTank recipe replicated, dossier §6.3 route (a);
 * commit 3: 3-stage per-line dispersion, {92,121,148,184} ms lines, g 0.60,
 * level 0.52, 3 ms per-line LFO swell fan) under the wash. Both blend at a gliding level (~42 ms tau) and clear their state on
 * the glide-out so re-entry starts fresh.
 *
 * Like the other model-less effects, process() replaces the dry in the buffer
 * with the WET reverb sum; the block's surrounding input-gain / EQ / Mix /
 * Out-Gain machinery blends wet against the dry copy it already made. "Wet
 * Only" is the block's Mix at 100%.
 *
 * Zero latency: every stage is causal (the modulated delay reads a previously
 * written sample; the allpass tank is a feedforward direct form; the one-poles
 * are first-order recursive). No look-ahead, no oversampling.
 *
 * Threading, like SpringReverb/Chorus: prepare() sizes the delay lines and the
 * Hadamard matrix; setParams() on the message thread (under chainMutex)
 * precomputes the per-block targets; process() on the audio thread advances
 * per-sample SmoothedValues toward those targets with zero allocation.
 *
 * All Params are stored 0..1 (the UI scale is fraction01); the human-facing
 * units (delay scale, Hz, sample depths) are derived inside setParams() so the
 * stored value never escapes the 0..1 clamp (the round-trip gate in
 * test/src/effect_ui_scale_tests.cpp). Persisted ids oceanSpread/oceanBloom
 * are UNCHANGED by the audit wave -- only their engine semantics did.
 *
 * HOUSE LAWS (OceanReverb audit wave A, 2026-12; each pinned by a regression
 * test in test/src/ocean_reverb_effect_tests.cpp):
 *  - 48 kHz scaling law (F3): every sample-count constant -- the base-delay
 *    table, the mod depth, the delay-line capacity -- is specified at 48 kHz
 *    and scaled by sampleRate/48000 in prepare()/setParams() (the
 *    SpringTankMath.h convention), so chain oversampling (the chain prepares
 *    at 48000 x factor) never retimes the engine.
 *  - Loop-gain cap law (F2): the FDN loop feedback is hard-capped at
 *    kMaxLoopGain (0.9995) for EVERY dial value. The old sqrt(32/16) matrix
 *    scale that rode on the feedback path (max loop gain 1.413 -> a saturated
 *    distortion oscillator above dial ~0.589) is GONE: the 16x16 Hadamard
 *    sub-block is orthonormal exactly as built, so mixing is energy-
 *    preserving and the loop gain alone bounds the decay. The sqrt(2) level
 *    compensation moved to the output normalisation (mWetNorm, F2b).
 *  - M/S width landmark law (F4, spread): spread is the M/S WIDTH knob with
 *    Spring's tapered piecewise law -- 0 = mono (L == R), 0.5 = unity
 *    (bit-transparent, the reshape is skipped), 1 = extended (g = 1.5).
 *  - Bloom law (F4): bloom is an INDEPENDENT decorrelation amount -- it scales
 *    the even/odd line parity panning (gain 0.5 +- bloom*0.5*panDir), NOT
 *    multiplied with spread (the old spread*bloom product made the default
 *    output mono and left the spread knob inert).
 *  - NaN-recovery law (F1): a non-finite host sample is treated as silence at
 *    the engine gate, and a line fed a non-finite sample clears its signal
 *    state -- a poison sample can never latch NaN through the feedback loop.
 *  - baseDelay write law: fdnLines[i].baseDelay is REWRITTEN EVERY SAMPLE
 *    from the smoothed size (openwiki/systems/reverb-families.md) -- a stale
 *    or zero baseDelay collapses the lines and kills the Size knob (pinned by
 *    SizeChangesResponse).
 */
class OceanReverb {
 public:
  // --- Engine limits ---
  // Audit F12: kNumLines was 32 but only the first kFdnOrder = 16 lines were
  // ever mixed -- the other 16 x 40000-float lines were prepared + reset and
  // never touched (~2.5 MB of dead allocation). Trimmed to the used count.
  // If a future "lines" knob returns, grow kNumLines AND kFdnOrder together:
  // the base-delay / LFO tables and mixMatrix key off kNumLines, while
  // buildMatrix / mWetNorm key off kFdnOrder.
  static constexpr int kNumLines = 16;       // FDN delay lines (== kFdnOrder)
  static constexpr int kMaxApTank = 64;      // allpass tank stages per line (cap)
  static constexpr int kMaxInputAp = 8;      // input-diffusion taps (== kTapAmount, F12)
  // The modulated delay lines are sized a little past the largest base delay
  // so the LFO depth can push the read tap safely; base delays top out at
  // 3061 samples (48 kHz domain) and `size` scales them up to 4x (~12.3k),
  // so 40000 leaves generous headroom. SPECIFIED AT 48 kHz (the house scaling
  // law): prepare() scales the capacity by sampleRate/48000 (audit F3).
  static constexpr int kMaxDelaySamples = 40000;
  // Loop-gain cap law (audit F2): the FDN feedback is hard-capped here for
  // every dial value; with the orthonormal mixing matrix this bounds the
  // decay unconditionally (the tanh soft-clip is the second line of defence).
  static constexpr double kMaxLoopGain = 0.9995;
  // Max stored param (0..1) so a value never escapes the clamp.
  static constexpr double kMinParam = 0.0;
  static constexpr double kMaxParam = 1.0;

  // Mode axis (OceanReverb mode plumbing M0; SpringReverb::Mode pattern).
  // SAVE CONTRACT: the mode is persisted as the int oceanReverbMode in
  // 0..kNumModes-1 and the numbers are NEVER renumbered -- appending a new
  // mode at the end is save-safe; reusing/renumbering an index corrupts
  // every saved project. The mode NAMES below are part of the same
  // contract (UI + tests pin them). M0: kHall is today's law bit-
  // identically (the golden gate in ocean_reverb_effect_tests.cpp pins
  // this); kTape/kGated/kShimmer are enum values whose laws land in the
  // M1-M3 waves (until then they render the hall law).
  enum Mode {
    kHall = 0,     // the wide FDN wash -- the original engine law (default)
    kTape = 1,     // wow/flutter spread + pre-feedback drive + HF ceiling (M1)
    kGated = 2,    // post-FDN gate state machine with a 0.25 s hold (M2; G1)
    kShimmer = 3,  // octave-up fractional shift heads on 4 lines (M3)
    kSpringBed = 4,  // local 5-line spring bank under the FDN wash (M4, hybrid)
    kTankBed = 5,  // local compact stereo tank bed under the FDN wash (M5, hybrid)
  };
  static constexpr int kNumModes = 6;

  // --- Pinned internal engine constants (not user-facing; drive the FDN's
  //     density and character without exposing 12 more knobs). ---
  static constexpr int kFdnOrder = 16;      // active FDN lines (== kNumLines, F12)
  static constexpr int kTankStages = 8;     // per-line allpass tank stages
  static constexpr int kTapAmount = 8;      // input-diffusion taps per channel
  static constexpr double kMaxSizeScale = 4.0;  // `size` 0..1 -> base-delay scale 0.1..4
  // M4 (kSpringBed, dossier §6.4): the local spring bank's shape. CHARACTER-
  // FIX WAVE COMMIT 3: 5 lines, 16 allpass dispersion stages each, and a
  // PER-LINE density-comb fan b_i = -0.30 - 0.15*frac(i*kGoldenAngle) -- a
  // DELIBERATE divergence from the shared t3k::spring::kDensitySmearCoef =
  // -0.6 law. The old kSpringBedDensityCoefLocal mirror constant + its gate
  // (SpringBedDensityCoefMirrorMatchesSharedLaw) were RETIRED with this
  // change: the mirror protected SpringReverb's bit-identity, which this
  // output-side bed never touches (the no-cross-include law); the fan gives
  // each line its own comb so the bank disperses under its own density
  // (documented rationale in the commit-3 body). The SpringLine recipe is
  // still route (a) local replication (see the SpringBedLine provenance
  // comment below and the M4 constants in OceanReverb.cpp).
  static constexpr int kSpringBedLines = 5;
  static constexpr int kSpringBedApStages = 16;

  // Character-fix wave commit 3 (hybrid beds, 2026-12-13): the bed line-time
  // laws as PUBLIC pinned constants -- the bed-residual gate family computes
  // echo positions and analysis windows from the ENGINE's own constants
  // (single source; the .cpp law block references these instead of carrying
  // a second copy, the kSpringBedDensityCoefLocal mirror precedent inverted).
  // kTankBedLineMs: the tank bed's line lengths in MILLISECONDS (the 48 kHz
  // law enters via OceanTank::prepare's rate-scaled conversion).
  // Character-fix wave commit 3: {131,173,211,263} -> {92,121,148,184} ms.
  // Step 1 was the proportional rescale x230/263 ({115,151,185,230});
  // GATE-LAW ADJUSTMENT (iteration 2, measured): that set still left
  // bedShare(1.5-4.0 s) at 81.7% after the g=0.60 loop-gain drop -- the bed
  // must decay at the wash's RATE, and dB/s = (dB/lap)/lapTime, so the line
  // set scales x0.8 again (lap 170 -> 136 ms, 26.1 -> 32.6 dB/s at g=0.60;
  // ring T20 ~0.61 s ~ 1.2x the wash's 0.5 s = true coexistence). All lines
  // stay >= 90 ms (the brief's escalation floor) and the family spacings
  // stay fusion-friendly; the loop-gain-only path was REJECTED because the
  // audibility gate (floor -12 dB, measured -11.0 at g=0.60) has ~1 dB of
  // margin and a further g drop would break it.
  static constexpr int kTankBedLines = 4;
  static constexpr std::array<double, kTankBedLines> kTankBedLineMs = {
      92.0, 121.0, 148.0, 184.0};
  // Character-fix wave commit 3: kTankBedApStages allpass dispersion stages
  // per line INSIDE the bed feedback (coefficients a(i,s) = 0.55 + 0.15*
  // sin((4*s+i+1)*kGoldenAngle) in [0.40,0.70], filled in OceanTank::
  // prepare -- the golden-angle idiom, NO Random stream, the determinism
  // law); the pre-fix bed had ZERO dispersion stages and its late field read
  // as a solo slapback delay.
  static constexpr int kTankBedApStages = 3;
  // kSpringBedDelays48k: the spring bank's line lengths in SAMPLES AT
  // 48 kHz (rate-scaled per the house F3 law). Character-fix wave commit 3:
  // 3 -> 5 lines, delay48k[i] = lround(700 + 550*frac((i+1)*kGoldenAngle))
  // -> {920, 1140, 810, 1030, 1250}.
  static constexpr std::array<int, kSpringBedLines> kSpringBedDelays48k = {
      920, 1140, 810, 1030, 1250};

  struct Params {
    double size = 0.5;        // 0..1 -> FDN base-delay scale (0.1..4x)
    double feedback = 0.58;   // 0..1 -> feedback (tail length); 0.58 ~= the 0.7/1.2 reference
    double damping = 0.3;     // 0..1 -> high-freq loss (0 bright .. 1 dark)
    double loCut = 0.1;       // 0..1 -> low-freq cut (0 = no cut .. 1 = ~2 kHz)
    double preDiffuse = 0.65; // 0..1 -> input diffusion density
    double tankDiffuse = 0.53;// 0..1 -> per-line tank diffusion density
    double modRate = 0.48;    // 0..1 -> mod rate (log, ~0.01..8 Hz)
    double modDepth = 0.08;   // 0..1 -> mod depth (0..50 samples AT 48 kHz; rate-scaled, F3)
    // Audit F4 defaults: spread sits ON the unity landmark (transparent M/S)
    // and bloom is live decorrelation. Five-sources-of-truth: these NSDMI
    // values must agree with ChainBlock.h / ProcessorChain.cpp BlockRow /
    // ProcessorState.cpp load fallbacks / ChainState.h+ChainState.cpp parse
    // defaults (mirrors the spring wave-1 default change, 964db018).
    double spread = 0.5;      // 0..1 -> M/S width (0 = mono, 0.5 = unity, 1 = extended)
    double bloom = 0.5;       // 0..1 -> decorrelation: even/odd line parity panning
    // The mode axis (Mode enum; 0 = kHall = the save-contract default).
    // APPENDED LAST: ChainBlock::oceanReverbParams() brace-initializes this
    // struct POSITIONALLY -- never reorder, only append (the spring row's
    // rule). Five-sources-of-truth: this NSDMI must agree with ChainBlock.h
    // oceanReverbMode / ProcessorChain BlockRow / ProcessorState load
    // fallback / ChainState parse default.
    int mode = 0;
  };

  void prepare(double sampleRate);
  void reset();
  void setParams(const Params& params);
  /** Lane hint (0 = left, 1 = right). In stereo-chain mode each lane is mono
      and this nudges the FDN's stereo image so the two lanes stay wide; in
      mono-chain mode the buffer carries both channels and it is inert. */
  void setLane(int lane);
  void process(juce::AudioBuffer<float>& buffer);
  int latencySamples() const { return 0; }

  /** The mode's product name (the save/UI contract: Hall/Tape/Gated/Shimmer/
      Surf/Swell -- the mode-4/5 display rename, spec spc-1797180294690-80628;
      DISPLAY ONLY: the kSpringBed/kTankBed enum identifiers and the 4/5
      indices are never renamed or renumbered -- saved projects and the
      factory presets load by index; out-of-range indices clamp into the
      enum, the SpringReverb::modeName idiom). */
  static const char* modeName(int mode);

  const Params& params() const { return params_; }

  // Public for tests: a few derived per-block constants.
  double derivedSizeScale() const { return mSize; }
  /** The loop-gain-capped feedback target (audit F2): always <= kMaxLoopGain. */
  double derivedFeedback() const { return mCompFb; }

 private:
  // One allpass (transposed direct form II).
  struct Allpass {
    float mem = 0.0f;
    inline float process(float in, float a) noexcept {
      const float out = -a * in + mem;
      mem = in + a * out;
      return out;
    }
    void reset() noexcept { mem = 0.0f; }
  };

  // One one-pole low/high-pass (first-order recursive).
  struct OnePole {
    float z1 = 0.0f;
    inline float processLP(float in, float a) noexcept { z1 += a * (in - z1); return z1; }
    inline float processHP(float in, float a) noexcept { z1 += a * (in - z1); return in - z1; }
    void reset() noexcept { z1 = 0.0f; }
  };

  // Ocean delay-line type: the JUCE DSP linear-interpolation line. Aliased
  // so the member declaration stays plain (no template args in-class), the
  // SpringReverb.h pattern.
  using FDNDelayLine =
      juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::Linear>;

  // One FDN line: LFO-modulated delay -> allpass tank -> two-pole LP + HP ->
  // tanh soft-clip (stabilises the loop above unity feedback).
  struct FDNLine {
    FDNDelayLine delay;
    std::array<Allpass, kMaxApTank> tankAP;
    OnePole lpFilter;
    OnePole lpFilter2;
    OnePole hpFilter;

    // Audit F9: the phase accumulator is DOUBLE -- at the minimum rate
    // (0.01 Hz) the per-sample increment is ~1.7e-7 cycles, which stalls a
    // float accumulator on ULPs (Spring audit fix 6). Convert to float only
    // for the wavetable sine.
    double lfoPhase = 0.0;
    // M1 (kTape): the per-line LFO phase offset seeded into lfoPhase by
    // reset()/full-rebuild (dossier §3.1a golden-angle fan). Mode 0 keeps
    // 0.0, so reset() evaluates lfoPhase = 0.0 exactly (bit-identical hall).
    float lfoPhaseOffset = 0.0f;
    // M1b (kTape character wave): the wow/flutter LFO PAIR on the read tap.
    // Two more DOUBLE phase accumulators (the F9 pattern -- at 0.45 Hz the
    // per-sample increment is ~9.4e-6 cycles, which stalls a float), seeded
    // from golden-angle offsets in reset()/full-rebuild (zeroed outside
    // kTape so mode 0 keeps 0.0 exactly). Rates/depths are law floats filled
    // in setParams (rates: golden-angle fans; depths: ms -> samples at the
    // prepared rate). Touched ONLY under `tape` -- the hard-skip precedent:
    // modes 0/2/3/4/5 carry ZERO wow/flutter arithmetic (not even the phase
    // advance), so the hall golden gate is bit-identical.
    double wowPhase = 0.0;
    double flutterPhase = 0.0;
    float wowPhaseOffset = 0.0f;
    float flutterPhaseOffset = 0.0f;
    float wowRate = 0.0f;        // Hz (per-line golden-angle fan)
    float flutterRate = 0.0f;    // Hz
    float wowDepthSmp = 0.0f;    // samples at the prepared rate (ms law, F3)
    float flutterDepthSmp = 0.0f;
    // M3 (kShimmer, dossier §3.3 + the approved read-head law): the octave-up
    // shifted read head's phase accumulator (DOUBLE, the lfoPhase F9 pattern).
    // The read delay is s = baseDelay - (shiftPhase mod baseDelay), so the
    // head consumes the line's written history faster than 1x = +1 octave.
    // Zeroed by reset() (NSDMI + the full-rebuild prepare path + reset() =
    // the M2 state-zeroing sites); a same-rate re-prepare (F7) keeps the
    // running phase with the line contents. NOT signal state --
    // clearSignalState (the NaN-recovery clear) keeps it, like lfoPhase.
    // Only touched under `shimmer`: modes 0/1/2 never read or write it.
    // M3b (character wave 2026-12-12) changed the advance from a fixed 1.0
    // (a static 2:1 decimator = exactly +1200.000 cents on all four heads,
    // measured: one stationary carrier + drifting sidebands, no resolved
    // voices) to the per-line detuned rate below -- see the M3b members.
    double shiftPhase = 0.0;
    // M3b (kShimmer character wave, /tmp/ocean-char-shimmer §4): the
    // detuned multi-voice shifted-head laws. ALL touched ONLY under
    // `shimmer` (the hard-skip precedent -- modes 0/1/2/4/5 carry zero
    // shimmer arithmetic): shiftRate/shiftModRateHz/shiftModSlope are law
    // doubles filled in setParams from the fixed EVEN-spaced detune fan
    // kShimmerDetuneCentsFan (the fillSpreadFactors idiom -- no Random
    // stream, the determinism gate pins it); shiftModPhase is a DOUBLE
    // accumulator (F9: a 0.11-0.32 Hz LFO increment is ~2.3e-6
    // cycles/sample, which stalls a float); shiftLpY is the ladder-cap
    // one-pole state (SIGNAL state -- cleared by clearSignalState, unlike
    // the phases).
    double shiftRate = 1.0;         // read advance/sample = 2*2^(c/1200) - 1
    double shiftModRateHz = 0.0;    // per-voice modulation rate (0.11+0.07v)
    double shiftModSlope = 0.0;     // rate amplitude of the ±0.5-cent wobble
    double shiftModPhase = 0.0;     // modulation phase accumulator (cycles)
    float shiftModPhaseOffset = 0.0f;  // golden-angle phase seed (decorrelation only)
    float shiftLpY = 0.0f;          // ladder-cap one-pole state
    float lastOut = 0.0f;
    float baseDelay = 0.0f;
    float maxSafeDly = 0.0f;

    // Audit F7 (house audit-fix-4/11 pattern, as SpringLine): a re-prepare
    // with unchanged rate AND capacity skips the re-alloc + reset so the line
    // contents survive (oversample toggles keep the wash running).
    bool prepared = false;
    double preparedSampleRate = 0.0;
    int preparedMaxDelay = 0;

    void prepare(double sampleRate, int maxDelaySamples) {
      if (prepared && preparedSampleRate == sampleRate &&
          preparedMaxDelay == maxDelaySamples)
        return;  // F7: same-rate re-prepare keeps the contents.

      // Explicit aggregate init: maximumBlockSize = 0 is deliberate -- the
      // JUCE fork's DelayLine::prepare (juce_DelayLine.cpp) reads only
      // numChannels + sampleRate, and a stale hardcoded 1024 would be a
      // latent overrun if it ever started mattering (Spring audit fix 11).
      // Initializing every member also leaves no indeterminate field.
      delay.setMaximumDelayInSamples(maxDelaySamples);
      delay.prepare(juce::dsp::ProcessSpec{sampleRate, 0u, 1u});
      maxSafeDly = static_cast<float>(maxDelaySamples - 64);
      prepared = true;
      preparedSampleRate = sampleRate;
      preparedMaxDelay = maxDelaySamples;
      reset();
    }

    // Audit F1 (NaN-recovery law): clear the SIGNAL state (delay contents,
    // tank, filters, feedback register) but keep baseDelay/lfoPhase -- called
    // when a non-finite sample reaches the line so the NaN cannot latch
    // through the feedback loop forever.
    void clearSignalState() {
      delay.reset();
      for (auto& ap : tankAP) ap.reset();
      lpFilter.reset(); lpFilter2.reset(); hpFilter.reset();
      lastOut = 0.0f;
      // M3b: the ladder-cap one-pole filters signal state (the phases and
      // rates are control state and stay, like lfoPhase/shiftPhase).
      shiftLpY = 0.0f;
    }

    void reset() {
      clearSignalState();
      // M1: seed the per-mode phase fan (0.0 at mode 0 -- the hall law is
      // the literal 0.0 seed it has always been).
      lfoPhase = lfoPhaseOffset;
      // M1b: seed the wow/flutter fans with the same policy (0.0 outside
      // kTape -- the offsets are zeroed there in setParams).
      wowPhase = wowPhaseOffset;
      flutterPhase = flutterPhaseOffset;
      // M3: the shifted head's phase is control state -- a fresh/reset line
      // always starts the age sweep at the top of the window. M3b: the
      // per-voice modulation phase DOES get an offset table (the golden-angle
      // fan, filled in setParams) so a fresh shimmer engine starts the four
      // voices decorrelated instead of phase-locked -- same seeding policy as
      // lfoPhase/wowPhase above.
      shiftPhase = 0.0;
      shiftModPhase = shiftModPhaseOffset;
      baseDelay = 0.0f;
    }

    /** tankSpread: the deterministic per-stage allpass spread factors (audit
        F11, computed in setParams) -- one shared coeff for every tank stage
        gives periodic metallic colouring; the factors break the periodicity
        without a Random stream. */
    // driveIn/driveNorm (M1, dossier §3.1b): the tanh shaping floats come
    // from setParams per mode -- hall passes the ORIGINAL 0.9f/1.111f
    // (identical expression, bit-identical); tape passes 1.8f/0.555f (the
    // pre-feedback drive push: double the tanh input, half the output norm,
    // small-signal slope stays ~1.0, soft-clip onset ~0.55 instead of ~1.1).
    // shimmer/shiftFb/shiftFbNorm/shiftOutTrim (M3, dossier §3.3): the
    // shifted-head law selector + its law floats, selected ONCE PER
    // BLOCK in OceanReverb::process (the M1 rateMul pattern). M3b adds
    // shiftLpCoef (the ladder-cap one-pole coefficient, rate-invariant),
    // shiftWashScale (the wet-rebalance scale on the UN-shifted line
    // contribution -- 0.1 in kShimmer so the octave voices are the
    // foreground) and shiftTanDrive (the DEDICATED drive of the shifted
    // bound -- 0.9, decoupled from driveIn so the loop-drive IM3 fix cannot
    // scale the voice slope). `shimmer` false (modes 0/1/2 and the 12
    // non-shifted lines) hard-skips the entire shifted-read +
    // energy-normalized-feedback block below -- not even a x0.0f multiply
    // (the M2 gateActive precedent), so the hall golden gate is untouched.
    // tape (M1b): the wow/flutter hard-skip selector -- false outside kTape,
    // so modes 0/2/3/4/5 never advance or read the wow/flutter phases.
    float process(float in,
                  float lpCoeff, float hpCoeff,
                  float lfoRate, float lfoDepth,
                  float tankDiffCoeff, const float* tankSpread, int tankDiffStages,
                  float driveIn, float driveNorm,
                  bool shimmer, bool tape,
                  float shiftFb, float shiftFbNorm, float shiftOutTrim,
                  float shiftLpCoef, float shiftWashScale,
                  float shiftTanDrive,
                  double sr) noexcept {
      // Audit F1 (NaN-recovery law): a non-finite input must not poison the
      // loop -- treat it as silence and clear this line's state so the tank
      // recovers instead of ringing NaN forever (the Spring audit-fix-7 rule).
      if (!std::isfinite(in)) {
        clearSignalState();
        return 0.0f;
      }

      // Audit F9/F10: double phase accumulator, wavetable sine (FastWaveTables
      // sinPhase: max abs err 1.19e-6 vs std::sin). The floor wrap keeps the
      // phase in [0,1) cycles as the table demands.
      lfoPhase += static_cast<double>(lfoRate) / sr;
      lfoPhase -= std::floor(lfoPhase);
      const float lfo =
          t3k::fastwave::sinPhase(static_cast<float>(lfoPhase));

      // M1b (kTape): the wow/flutter read-tap modulation. HARD SKIP outside
      // kTape -- the phases do not advance and modDly gets no extra term, so
      // every other mode's arithmetic is bit-identical (the M2/M3 precedent).
      // Wow 0.45 Hz +/-25% fan, 1.5 ms depth (±0.42% pitch at 48k) = the real
      // tape wow band; flutter 6.5 Hz +/-20% fan, 0.03 ms depth (±0.12%,
      // sub-sample travel the linear interp handles).
      float modExtra = 0.0f;
      if (tape) {
        wowPhase += static_cast<double>(wowRate) / sr;
        wowPhase -= std::floor(wowPhase);
        flutterPhase += static_cast<double>(flutterRate) / sr;
        flutterPhase -= std::floor(flutterPhase);
        modExtra = t3k::fastwave::sinPhase(static_cast<float>(wowPhase)) *
                       wowDepthSmp +
                   t3k::fastwave::sinPhase(static_cast<float>(flutterPhase)) *
                       flutterDepthSmp;
      }

      const float modDly =
          juce::jlimit(1.0f, maxSafeDly, baseDelay + lfo * lfoDepth + modExtra);
      delay.pushSample(0, in);
      float out = delay.popSample(0, modDly);

      // M3 (kShimmer, dossier §3.3) + M3b/M3c (character wave 2026-12-12,
      // /tmp/ocean-char-shimmer §4): the octave-up shifted read head. Each
      // shimmer line runs a DETUNED multi-voice granular shifter: the read
      // delay is s = rampRange - (shiftPhase mod rampRange) with rampRange =
      // maxSafeDly (the BUFFER scale), and shiftPhase advances
      // 2*2^(c/1200) - 1 per OUTPUT sample, so the read source index
      // advances 2*2^(c/1200) per sample = 2x time compression + c cents --
      // a MONOTONIC granular read (M3c). MECHANISM HISTORY (the retraction,
      // full record in the commit 2 body): M3 swept the delay over the LINE
      // delay W and its "clean +1200 cents" voice was an accident -- the
      // second pop's cursor drag ran the NORMAL out-read at 2x (clean,
      // constant delay) while the swept shifted read ran at 3x = a 1309 Hz
      // comb; M3b kept the swept-delay geometry with the cursor drag fixed
      // (updateReadPointer=false), and the age sawtooth then wrapped the
      // read phase by frac(f0*W/fs) cycles per sweep -> a PM comb centred
      // at f0*(1+rate) - frac(f0*W/fs)*R, an input-tracking artefact
      // smeared up to R Hz per component (sim proof: W=2400 with 440*W/fs
      // an integer -> clean 882.751; W=2462.05 -> comb at 871.58, engine
      // capture agrees to 0.02 Hz). M3c ramps over the buffer scale: the
      // wrap phase step drops to ~frac(f0*rampRange/fs) (0.09 at 440 Hz) at
      // a ~1.2 Hz grain rate, masked by the crossfade. The detune fan,
      // per-voice modulation and rate law are M3b's, re-measured for M3c:
      //  (1) a per-voice EVEN-spaced detune fan c_v in {+7.5, +2.5, -2.5,
      //      -7.5} cents (kShimmerDetuneCentsFan, filled in setParams --
      //      the fillSpreadFactors idiom, no Random stream; the report's
      //      GA-sin shape c_v = 8*sin((v+1)*GA) was MEASURED degenerate:
      //      v0/v2 sat 0.95 cents = 0.48 Hz apart, unresolved on the
      //      0.5-Hz scan grid -> one merged coherent peak);
      //  (2) a per-voice slow modulation, ±kShimmerModDepthCents (±0.5 per
      //      the approved step-down ladder -- ±2c smeared peaks 7-14 dB,
      //      ±1c left -1.54 dB drift; ±0.5c + Hann gives <= 0.47 dB) at
      //      0.11+0.07*v Hz with golden-angle phase seeds (decorrelation
      //      only; the never-phase-locked law is a character requirement);
      //  (3) a DUAL-POINTER raised-cosine crossfade read -- now a true grain
      //      overlap: pointer B sits half a GRAIN (rampRange/2) ahead, and
      //      the sin^2/cos^2 grain-phase gains put each pointer's ramp wrap
      //      exactly at the other's zero. The offset MUST be rampRange/2
      //      (not W/2): equal-power masking requires the complementary gain
      //      to vanish at each head's OWN wrap, and B's wrap happens at
      //      p = rampRange/2 (the W/2-offset variant leaks its B-wrap step,
      //      measured -19 dB in sim).
      // The rate law runs in the rate domain: advance = shiftRate +
      // shiftModSlope*sin(modPhase), with shiftRate = 2*2^(c_v/1200) - 1
      // exact (host-side double) and the wobble the local linearization of
      // d(advance)/dc (deterministic, no per-sample exp).
      // SIZE KNOB (M3c): Size scales the WASH delays (baseDelay) only --
      // the shifted ramp is buffer-scale and Size-invariant, so the old
      // Size=0 "buzzy shimmer" law now applies to the wash path alone; the
      // granular voices stay resolved at every Size (the finite/bounded
      // worst-case gates cover the corners). M6 preset guidance stands:
      // shimmer presets pin a mid/high Size for the wash body.
      float shifted = 0.0f;
      if (shimmer) {
        // M3c: the granular ramp range is the BUFFER scale (maxSafeDly),
        // not the line delay W -- see the mechanism note above (the M3b
        // age-sawtooth wrap step frac(f0*W/fs) was the comb source).
        const double rampRange = static_cast<double>(maxSafeDly);
        // (2) the per-voice modulation phase -- DOUBLE accumulator (F9: the
        // 0.11-0.32 Hz increment is ~2.3e-6 cycles/sample, which stalls a
        // float).
        shiftModPhase += shiftModRateHz / sr;
        shiftModPhase -= std::floor(shiftModPhase);
        const float wob = t3k::fastwave::sinPhase(
            static_cast<float>(shiftModPhase));
        // (1)+(2) the rate law: static per-voice detune (voice =
        // f0*(1+shiftRate) = 2*f0*2^(c_v/1200)) + the linearized wobble.
        shiftPhase += shiftRate + shiftModSlope * static_cast<double>(wob);
        // Ramp wrap: typically 0-1 subtractions per sample; the loop bound
        // keeps a pathological one-block slam finite AND deterministic.
        while (shiftPhase >= rampRange)
          shiftPhase -= rampRange;
        const double p = shiftPhase;  // the grain phase, [0, rampRange)
        // (3) pointer B half a GRAIN ahead -- ONE conditional subtract
        // suffices (the offset rampRange/2 < rampRange).
        double q = p + 0.5 * rampRange;
        if (q >= rampRange)
          q -= rampRange;
        // Equal-power raised-cosine grain gains: gA = sin^2(pi*p/rampRange)
        // is zero exactly at A's ramp wrap (p -> 0/rampRange) and one at
        // B's wrap (p = rampRange/2), where gB = 1 - gA = cos^2 takes over.
        // sinPhase takes CYCLES: sin(pi*x) = sinPhase(x/2), and x/2 is
        // in-domain for x in [0,1).
        const float s = t3k::fastwave::sinPhase(
            static_cast<float>(0.5 * (p / rampRange)));
        const float gA = s * s;
        // s = rampRange - p sweeps the buffer age DOWN, so the read source
        // index advances (1 + shiftRate) per sample = the monotonic granular
        // read; the jlimit re-clamps the near-zero tail exactly like the
        // normal read above. updateReadPointer=false: this fork's DelayLine
        // free-runs readPos on EVERY popSample by default (juce_DelayLine.cpp
        // -- the header doc says "false if you need multi-tap"); the out-read
        // above must advance the cursor exactly once per sample, so the extra
        // taps have to be non-advancing reads or the read cursor outruns the
        // write cursor and the heads read never-written slots (the M3b
        // dead-line bug, 2026-12-12).
        const float rA = delay.popSample(
            0, juce::jlimit(1.0f, maxSafeDly,
                            static_cast<float>(rampRange - p)),
            false);
        const float rB = delay.popSample(
            0, juce::jlimit(1.0f, maxSafeDly,
                            static_cast<float>(rampRange - q)),
            false);
        shifted = gA * rA + (1.0f - gA) * rB;
        // The shifted head reads the SAME push-gated finite buffer as the
        // normal read -- no new poison path (dossier §3.3 NaN law) -- but
        // the blend passes the finite check explicitly anyway.
        if (!std::isfinite(shifted))
          shifted = 0.0f;
      }

      // Audit F11: per-stage coeff spread (clamped < 0.95 so the allpass
      // never approaches instability); audit F10: tabled tanh (FastWaveTables
      // tanhSat: max abs err 1.47e-6 vs std::tanh over [-8,8]). The 0.9/1.111
      // shaping constants are unchanged.
      // Cap at kTankStages: tankSpread only holds kTankStages factors, and
      // the only caller passes jmin(kTankStages, kMaxApTank).
      const int stages = juce::jmin(tankDiffStages, kTankStages);
      for (int i = 0; i < stages; ++i)
        out = tankAP[static_cast<size_t>(i)].process(
            out, juce::jmin(tankDiffCoeff * tankSpread[static_cast<size_t>(i)], 0.949f));

      out = lpFilter.processLP(out, lpCoeff);
      out = lpFilter2.processLP(out, lpCoeff);
      out = hpFilter.processHP(out, hpCoeff);

      out = t3k::fastwave::tanhSat(out * driveIn) * driveNorm;
      if (shimmer) {
        // M3b headroom law (measured 2026-12-12): the shifted read is a RAW
        // past-mixed tap -- the line stores the network sum, not the tanh'd
        // wet -- so at the fb=1.0/damp=0 corner it peaks ~1.76 and the
        // rebalanced wet peaked 1.86 against the report's corner law of
        // <= 1.0. Bound it with a tanh whose asymptote is driveNorm (1.111):
        // corner wet <= (shiftWashScale + shiftOutTrim) * driveNorm ~= 1.0,
        // and the correlated feedback bound below is a true amplitude bound
        // again. The drive is the DEDICATED shiftTanDrive (kShimmerShiftTanDrive
        // = 0.9), NOT the line's driveIn: riding driveIn here would couple
        // the voice slope to the loop law (the retracted IM3-era ladder had
        // it at 0.75/0.6 for the misdiagnosed "blob"; the loop law is back
        // at the house 0.9 and the corner bound is output-side -- see the
        // kShimmerOutScale note) -- and the dedicated drive keeps the voice
        // slope independent of whatever the loop drive does. Slope
        // 0.9*1.111 ~= 1.0 keeps the voices linear at default levels.
        shifted = t3k::fastwave::tanhSat(shifted * shiftTanDrive) * driveNorm;
        // M3b (4) ladder cap: the one-pole low-pass (rate-invariant
        // coefficient, ~5 kHz -- computed once per block in
        // OceanReverb::process) on the shifted component BEFORE it re-enters
        // the feedback register: kills the recursive +24/+30 ladder rungs
        // and the HF image build-up without touching the wash path.
        shiftLpY += shiftLpCoef * (shifted - shiftLpY);
        // Energy-normalized shifted feedback (dossier §3.3 stability law):
        // fbOut = (out + k*shiftedLP) * norm keeps the per-line feedback
        // energy at (1 + k^2) * norm^2 = 1 for UNCORRELATED components --
        // the raw add would scale it by (1+k)^2 = 1.8225 even there,
        // breaking the orthonormal-Hadamard loop-gain argument. M3 review
        // nit (record accuracy, M3b-updated): the bound is NOT an
        // unconditional "EXACTLY" -- in the correlated worst case the
        // per-pass feedback AMPLITUDE is (1+k)*norm ~= 1.274 (energy 1.62x),
        // transiently > 1. The M3b ladder cap can only TIGHTEN it: the
        // one-pole has |H| <= 1 at every frequency, so the re-entering
        // shifted component loses energy vs the M3 law. What keeps it safe:
        // the age sweep + crossfade read decorrelate out vs shifted (the
        // read offset advances every sample), the in-loop two-pole LP keeps
        // consuming HF each pass (the octave stack only builds while the LP
        // corner, i.e. the damping dial, leaves headroom), M3b shapes the
        // shifted component through the same tanh as the wash (both feedback
        // terms bounded by driveNorm, so (1+k)*norm is a true per-pass
        // amplitude bound), and the empirical
        // ShimmerLoopStaysBounded + LoopGainCappedForEveryDialModes1to3
        // proofs cover the worst-case dials.
        lastOut = (out + shiftFb * shiftLpY) * shiftFbNorm;
        // M3b (5) wet rebalance (the identity fix): the octave voices are
        // the FOREGROUND -- pre-wave the steady-state octave layer sat
        // -17.6 dB under the fundamental at the default dials (report §2.1:
        // "a hall reverb with a metallic sheen"); the target is -8..-4 dB
        // (the ShimmerOctaveBalanceAtDefault gate). The shifted layer rides
        // at kShimmerOutTrim (M3b: 0.7) and the conventional UN-shifted line
        // contribution is scaled by shiftWashScale (0.1) -- IN BRANCH ONLY: modes
        // 0-2 (and the 12 non-shimmer lines) keep the M3 arithmetic
        // bit-identically. Placement (steering 2026-12-12): still UPSTREAM
        // of the M2 gate block; the two laws never co-run (kShimmer vs
        // kGated are mutually exclusive modes and a fresh engine's gateGain
        // is 1.0f exactly outside kGated), so the gated detector's
        // pre-gate-wet == hall identity is unaffected. Wet contribution:
        // summed PRE-parity-pan so the shifted layer inherits the
        // bloom/width laws like every line output.
        out = shiftWashScale * out + shiftOutTrim * shifted;
      } else {
        lastOut = out;
      }
      return out;
    }
  };

  // M4 (kSpringBed, dossier §6.4) -- the LOCAL spring bank line. PROVENANCE
  // (route (a) local replication, the LushTank/ODenormals precedent --
  // effects never cross-include each other's engine headers): the recipe is
  // SpringReverb::SpringLine (SpringReverb.h:212 / SpringReverb.cpp:193)
  // REDUCED to Ocean-local constants per dossier §6.4 -- modulated delay ->
  // density comb -> allpass dispersion -> tanh soft-clip, with the line's own
  // bounded internal feedback ring. Deliberately REDUCED (out of spec): no
  // DC block, no splash/ting path, no multi-band damping, no level-dependent
  // asymmetry (SpringLine character-pass extras), no glide (the bank's delay
  // law is a fixed constant, not a dial). Character-fix wave commit 3:
  // (1) the density-comb coefficient is a PER-LINE golden-angle fan
  // (b_i = -0.30 - 0.15*frac(i*kGoldenAngle), SpringBedLine::densityCoef) --
  // a DELIBERATE divergence from the replicated t3k::spring::kDensitySmearCoef
  // = -0.6 law (SpringTankMath.h:97); the mirror constant + gate were retired
  // with this change (the mirror protected SpringReverb's bit-identity, which
  // this output-side bed never touches). (2) The feedback path carries a
  // one-pole LP ~3 kHz + HP 150 Hz tilt (loopLp/loopHp -- LOCAL replication
  // of the SpringLine loop-tilt character device; the no-cross-include law
  // forbids including SpringReverb's headers, so the math is replicated
  // here with the house exp-form coefficients). The tanh shaping 0.9f/1.111f
  // reuses the hall law verbatim (the FDNLine::process expression). No
  // SpringTankMath or SpringReverb include -- their bit-identity gates must
  // not move.
  struct SpringBedLine {
    FDNDelayLine delay;
    FDNDelayLine densityDelay;
    std::array<Allpass, kSpringBedApStages> ap;
    std::array<float, kSpringBedApStages> coeffs;  // per-stage coeff (prepare)

    // Phase accumulator in DOUBLE (the FDNLine F9 pattern) + the golden-angle
    // offset seeded by reset() (control state -- clearSignalState keeps it,
    // like lfoPhase).
    double lfoPhase = 0.0;
    float lfoPhaseOffset = 0.0f;
    float lastOut = 0.0f;

    // Fixed law floats (filled in prepare -- the bank has no dials):
    float lfoRateHz = 0.0f;
    float lfoDepth = 0.0f;      // samples at the prepared rate (ms law, F3)
    float baseDelay = 0.0f;
    float densityDelaySmp = 0.0f;
    float densityCoef = 0.0f;  // per-line comb b (commit-3 fan, prepare)
    // Commit-3 loop tilt: one-pole LP + HP on the feedback path (rate-domain
    // coefficients, filled in OceanReverb::prepare next to the other law
    // floats; the house exp-form 1 - exp(-2*pi*f/sr), the mLpCoeff idiom).
    float loopLpA = 0.0f;
    float loopHpA = 0.0f;
    OnePole loopLp;
    OnePole loopHp;
    float maxSafeDly = 0.0f;
    float densityMaxSafe = 0.0f;

    // Audit F7 bookkeeping (the FDNLine pattern): a same-rate, same-capacity
    // re-prepare keeps the line contents.
    bool prepared = false;
    double preparedSampleRate = 0.0;
    int preparedMaxDelay = 0;
    int preparedMaxDensity = 0;

    void prepare(double sampleRate, int maxDelay, int maxDensity) {
      if (prepared && preparedSampleRate == sampleRate &&
          preparedMaxDelay == maxDelay && preparedMaxDensity == maxDensity)
        return;  // F7: same-rate re-prepare keeps the contents.
      delay.setMaximumDelayInSamples(maxDelay);
      delay.prepare(juce::dsp::ProcessSpec{sampleRate, 0u, 1u});
      densityDelay.setMaximumDelayInSamples(maxDensity);
      densityDelay.prepare(juce::dsp::ProcessSpec{sampleRate, 0u, 1u});
      maxSafeDly = static_cast<float>(maxDelay - 64);
      densityMaxSafe = static_cast<float>(maxDensity - 64);
      prepared = true;
      preparedSampleRate = sampleRate;
      preparedMaxDelay = maxDelay;
      preparedMaxDensity = maxDensity;
      reset();
    }

    // The NaN-recovery law (audit F1 pattern): a non-finite drive is treated
    // as silence HERE and the line's signal state clears, so poison can never
    // latch through the bank's internal feedback ring.
    void clearSignalState() {
      delay.reset();
      densityDelay.reset();
      for (auto& a : ap) a.reset();
      loopLp.reset();
      loopHp.reset();
      lastOut = 0.0f;
    }

    void reset() {
      clearSignalState();
      lfoPhase = lfoPhaseOffset;  // the golden-angle seed (filled in prepare)
    }

    // One bank line: LFO-modulated delay -> density comb -> 16 allpass
    // dispersion stages -> tanh (hall's 0.9/1.111 shaping), with the line's
    // output fed back into its own drive at kSpringBedLoopFb through the
    // commit-3 loop tilt (passed by the caller -- the M1 drive-float pattern;
    // the constant lives in the .cpp's law block). The tanh bounds the
    // feedback register unconditionally, so the ring is bounded by
    // construction (and OUTPUT-SIDE ONLY at the engine level -- the bank
    // never feeds the FDN).
    float process(float in, float loopFb, double sr) noexcept {
      if (!std::isfinite(in)) {
        clearSignalState();
        return 0.0f;
      }
      lfoPhase += static_cast<double>(lfoRateHz) / sr;
      lfoPhase -= std::floor(lfoPhase);
      const float lfo =
          t3k::fastwave::sinPhase(static_cast<float>(lfoPhase));
      const float modDelay =
          juce::jlimit(1.0f, maxSafeDly, baseDelay + lfo * lfoDepth);
      // Commit-3 loop tilt: the feedback path carries a one-pole LP + HP so
      // each lap sheds HF comb energy and mud -- the dispersion law the
      // bed-residual ripple gate measures (LOCAL math; the no-cross-include
      // law forbids SpringReverb's own tilt headers).
      const float tilted =
          loopHp.processHP(loopLp.processLP(lastOut, loopLpA), loopHpA);
      const float inner = in + loopFb * tilted;
      delay.pushSample(0, inner);
      float out = delay.popSample(0, modDelay);
      // Density comb (the SpringLine modern-law shape, glide removed -- the
      // bank's density is a fixed fraction of the line length; commit 3: the
      // coefficient is the per-line fan, SpringBedLine::densityCoef):
      // y = out + b*d; push(y); out = d - b*y. REVIEW FIX (M4 Finding 1):
      // the tap reads densityDelay ITSELF -- the resonant feedback comb of
      // SpringReverb.cpp:241-259 (SpringLine), not a second tap of the main
      // delay line (which shipped as a feedforward 2-tap smear with dead
      // densityDelay state; the reviewer-approved fidelity fix, 2026-12-12).
      const float d = densityDelay.popSample(0, juce::jlimit(
          1.0f, densityMaxSafe, densityDelaySmp));
      const float y = out + densityCoef * d;
      densityDelay.pushSample(0, y);
      out = d - densityCoef * y;
      for (int i = 0; i < kSpringBedApStages; ++i)
        out = ap[static_cast<size_t>(i)].process(
            out, juce::jmin(coeffs[static_cast<size_t>(i)], 0.949f));
      // Hall's drive law verbatim (the FDNLine::process expression).
      out = t3k::fastwave::tanhSat(out * 0.9f) * 1.111f;
      lastOut = out;
      return out;
    }
  };
  // M5 (kTankBed, dossier §6.3) -- the LOCAL compact stereo tank bed. PROVENANCE
  // (route (a) local replication, the LushTank/ODenormals precedent -- effects
  // never cross-include each other's engine headers): the recipe is
  // SpringReverb::LushTank (SpringReverb.h:315-340 / SpringReverb.cpp:322-400)
  // replicated with Ocean-local constants -- kLines delay lines, an orthogonal
  // Hadamard feedback (H = I - 2*v*v^T/kLines with v = all-ones: rows
  // unit-norm and mutually orthogonal -> energy-preserving -> the loop gain
  // alone bounds the decay), a one-pole low-pass per line INSIDE the loop, and
  // a loop gain < 1 (unconditionally stable). The recipe constants (line ms,
  // loop/input/output gains, damp Hz) live in OceanReverb.cpp's law block; the
  // methods are defined there too so the constants stay single-sourced. NO
  // SpringReverb include -- its bit-identity gates must not move.
  struct OceanTank {
    static constexpr int kLines = kTankBedLines;
    std::array<FDNDelayLine, kLines> lines;
    std::array<float, kLines> dampMem = {0.0f, 0.0f, 0.0f, 0.0f};
    float dampCoef = 0.0f;  // the in-loop one-pole coefficient (prepare)
    // Character-fix wave commit 3: kTankBedApStages allpass dispersion stages
    // per line INSIDE the bed feedback (after the damp one-pole, before the
    // Hadamard mix) -- the pre-fix bed had ZERO dispersion and its late field
    // read as a solo slapback. Coefficients a(i,s) = 0.55 + 0.15*sin((4*s+i+
    // 1)*kGoldenAngle) in [0.40,0.70], filled in prepare (rate-independent;
    // the golden-angle idiom, NO Random stream, the determinism law). Flat
    // arrays with i*kTankBedApStages + s indexing (the mixMatrix idiom).
    std::array<Allpass, kLines * kTankBedApStages> ap;
    std::array<float, kLines * kTankBedApStages> apCoeffs;

    // Character-fix wave commit 3 GATE-LAW ADJUSTMENT (supervisor-approved
    // 2026-12-13): per-line slow LFO fan on the read tap -- the
    // SpringBedLine idiom (golden-angle closed-form rates/phases, DOUBLE
    // phase accumulator (the F9 pattern), ms-domain depth (the F3 48 kHz
    // law), NO Random stream). The tank bed carried ZERO motion: once this
    // wave's dispersion fix retired the late-dominant ring (the diagnosed
    // pathology), the pairwise floor matrix's slow-AM axis became the only
    // reachable Hall-TankBed floor inside the bedShare<=60% budget
    // (SpringBed passes the same pair at amD 4.36 on its fan; the tank's
    // t40 floor was carried ONLY by the pathology itself). The fan table is
    // deliberately DISTINCT from SpringBedLine's -- the .cpp constants block
    // cites both tables and the full collision analysis. Filled in
    // OceanTank::prepare (rate-dependent section); reset() seeds the
    // phases from the offsets (control state -- clearSignalState keeps it,
    // the SpringBedLine pattern).
    std::array<double, kLines> lfoPhase{};
    std::array<float, kLines> lfoPhaseOffset{};
    std::array<float, kLines> lfoRateHz{};
    std::array<float, kLines> lfoDepthSmp{};   // depth in samples (prepare rate)
    std::array<float, kLines> baseDelaySmp{};  // explicit base (48 kHz law)
    std::array<float, kLines> maxSafeDlySmp{}; // the read clamp bound

    // Audit F7 bookkeeping (the FDNLine/SpringBedLine pattern): a same-rate
    // re-prepare keeps the tank contents; anything else is a full rebuild.
    bool prepared = false;
    double preparedSampleRate = 0.0;

    void prepare(double sampleRate);
    // The NaN-recovery law (audit F1 / LushTank gate pattern): a non-finite
    // drive is treated as silence HERE and the tank state clears, so poison
    // can never latch through the tank's feedback loop.
    void clearSignalState();
    void reset();
    /** One stereo sample pair: (inL, inR) in, the tank bed in (outL, outR).
        Driven from the post-trim wet sum (stereo in, stereo out -- the tank
        preserves the input image like LushTank does). */
    void process(float inL, float inR, float& outL, float& outR) noexcept;
  };

  // Per-line base delays (odd-ish, near-prime) so the FDN's comb modes do not
  // align. SPECIFIED AT 48 kHz (the house scaling law, audit F3) -- prepare()
  // pre-scales the working table by sampleRate/48000. Audit F12: trimmed from
  // 32 to the kFdnOrder lines actually mixed (the reference table's first 16).
  static constexpr std::array<int, kNumLines> baseDelays() {
    return std::array<int, kNumLines>{
        1013, 1103, 1201, 1303, 1409, 1511, 1619, 1733,
        1861, 2003, 2153, 2311, 2477, 2657, 2851, 3061};
  }
  // Per-line LFO rate offsets (slightly detuned sines -> non-repeating motion).
  static constexpr std::array<float, kNumLines> lfoOffsets() {
    return std::array<float, kNumLines>{
        1.00f, 1.03f, 0.97f, 1.07f, 0.93f, 1.11f, 0.89f, 1.15f,
        1.04f, 0.96f, 1.08f, 0.92f, 1.12f, 0.88f, 1.06f, 0.94f};
  }

  std::array<FDNLine, kNumLines> fdnLines;
  std::array<Allpass, kMaxInputAp> inputDiffL;
  std::array<Allpass, kMaxInputAp> inputDiffR;
  // Normalised signed Hadamard diffusion matrix (built in prepare).
  std::array<float, kNumLines * kNumLines> mixMatrix;
  // Audit F3: base delays pre-scaled to the prepared rate (48 kHz law); the
  // PER-SAMPLE write law is kept -- process() still rewrites each line's
  // baseDelay from the smoothed size every sample.
  std::array<float, kNumLines> scaledBaseDelays;
  // Audit F11: deterministic per-stage allpass spread factors (golden-angle
  // sine walk in [0.70, 1.00]), recomputed in setParams; no Random stream, so
  // renders stay bit-identical (the determinism gate).
  // Review nit: sized to the kTankStages stages actually filled/used
  // (setParams fills exactly kTankStages; process indexes < kTankStages) --
  // the old kMaxApTank bound left 56 dead floats. If the tank depth ever
  // grows past kTankStages, grow kTankStages itself (the fill + use sites
  // both key off it).
  std::array<float, kTankStages> tankSpread;
  std::array<float, kMaxInputAp> inputSpread;
  // M1 (kTape, dossier §3.1a): the per-line LFO detune-rate multipliers and
  // depth-fan factors (deterministic golden-angle walks filled in setParams;
  // no Random stream). process() reads these ONLY in tape mode -- hall keeps
  // the static lfoOffsets() rate table and unity depth factors, so its
  // arithmetic is untouched (the golden gate).
  std::array<float, kNumLines> tapeRateOff;
  std::array<float, kNumLines> tapeDepthFac;
  // M1 (kTape, dossier §3.1b): the per-mode tanh drive shaping floats read
  // by FDNLine::process (hall: 0.9f/1.111f -- the original constants; tape:
  // 1.8f/0.555f). Non-smoothed per-block targets, the house pattern (a mode
  // switch takes effect between blocks; the block layer fades it).
  float mDriveIn = 0.9f;
  float mDriveNorm = 1.111f;

  // M2 (kGated, dossier §3.2): the post-FDN gate state machine. The detector
  // (gateEnv) is a one-pole peak follower of the PRE-gate wet level, so the
  // gate never starves itself; gateGain is a one-pole glide (click-free both
  // edges); gateHold is the countdown that keeps the gate open kGateHoldSec
  // past the last level above the open threshold. The whole machine is inert
  // outside kGated EXCEPT the mode-exit glide (gateGain walks home to 1.0,
  // never chops a leaving mode); once it snaps to 1.0 the state zeroes and
  // process() skips the gate block entirely -- every other mode carries ZERO
  // gate arithmetic (the hall golden gate contract).
  float gateEnv = 0.0f;          // one-pole peak detector of the pre-gate wet
  float gateGain = 1.0f;         // smoothed gate multiplier (1 = open)
  float gateHold = 0.0f;         // hold countdown (samples); 0 = not held
  float gateHoldSamples = 0.0f;  // lround(kGateHoldSec * sampleRate_), prepare()

  // M4 (kSpringBed, dossier §6.4): the local spring bank + its gliding blend
  // level. The bank lines are prepared like the FDN lines (F7 same-rate skip);
  // springBedTarget is the setParams cache (kSpringBedLevel in the mode, 0 in
  // every other mode -- the SpringReverb tankTarget_ pattern); springBedLevel
  // is the per-sample glide state (the tankLevel_ / M2 gateGain template, tau
  // ~42 ms). At a fresh engine springBedLevel is 0.0f exactly and every
  // non-bed mode hard-skips the whole bank block -- modes 0-3 carry ZERO bank
  // arithmetic (the hall golden gate contract).
  std::array<SpringBedLine, kSpringBedLines> springBed;
  float springBedLevel = 0.0f;   // current blend level (glide state)
  float springBedTarget = 0.0f;  // setParams target (0 outside kSpringBed)

  // M5 (kTankBed, dossier §6.3): the local tank bed + its gliding blend
  // level -- the same machinery as the spring bed (the SpringReverb
  // tankLevel_/tankTarget_ template, tau ~42 ms). At a fresh engine
  // tankBedLevel is 0.0f exactly and every non-tank mode hard-skips the tank
  // block -- modes 0-4 carry ZERO tank arithmetic (the hall golden gate
  // contract). The tank is an EXCLUSIVE hybrid like the bed: kTankBed vs
  // kGated never co-run at full level, so the M2 gate's pre-gate-wet identity
  // chain stays valid at the injection seam (post-trim, pre-gate).
  OceanTank tankBed;
  float tankBedLevel = 0.0f;   // current blend level (glide state)
  float tankBedTarget = 0.0f;  // setParams target (0 outside kTankBed)

  // Per-parameter targets, computed in setParams() (message thread) and read
  // by process() (audio thread). Audit F6 (documented, deliberately NOT
  // changed): the plain-float targets are the house-standard non-atomic
  // pattern, identical to SpringReverb -- formally a benign torn read, but
  // tolerated because the smoothers converge on the next sample.
  float mSize = 0.0f;        // base-delay scale (0.1..4)
  float mCompFb = 0.0f;      // loop-gain-capped feedback (<= kMaxLoopGain, F2)
  float mWetNorm = 0.0f;     // output level normalisation (carries the F2b sqrt2)
  float mLpCoeff = 0.0f;     // one-pole LP coeff (1 - exp(-2pi f/sr))
  float mHpCoeff = 0.0f;     // one-pole HP coeff
  float mPreDiff = 0.0f;     // input-diffusion allpass coeff
  float mTankDiff = 0.0f;    // per-line tank allpass coeff
  float mModRate = 0.0f;     // Hz
  float mModDepth = 0.0f;    // samples (rate-scaled, F3)
  float mSpread = 0.0f;      // 0..1 M/S width target (per-block gain, F4)
  float mBloom = 0.0f;       // 0..1 decorrelation target
  // The mode law cached from setParams (the SpringReverb modeLaw_ pattern):
  // the per-mode laws of the kTape/kGated/kShimmer waves (M1-M3) read it;
  // the mode-0 (kHall) path never branches on it, which is what keeps the
  // hall law bit-identical (the golden gate). M0 caches it so every later
  // wave rides the same plumbing.
  int modeLaw_ = kHall;

  // Per-sample smoothers (advanced on the audio thread in process only).
  static constexpr float kSmoothTimeSec = 0.020f;
  juce::SmoothedValue<float> smSize;
  juce::SmoothedValue<float> smCompFb;
  juce::SmoothedValue<float> smWetNorm;
  juce::SmoothedValue<float> smLpCoeff;
  juce::SmoothedValue<float> smHpCoeff;
  juce::SmoothedValue<float> smPreDiff;
  juce::SmoothedValue<float> smTankDiff;
  juce::SmoothedValue<float> smModRate;
  juce::SmoothedValue<float> smModDepth;
  // Audit F4: spread is NOT smoothed per-sample -- the M/S width gain is
  // derived per block from the target (Spring's wg pattern), so the unity
  // landmark (spread = 0.5 -> g = 1.0) is bit-exact.
  juce::SmoothedValue<float> mBloomSm;  // named member (juce::SmoothedValue) — kept distinct from the mBloom target

  double sampleRate_ = 0.0;
  int lane_ = 0;
  Params params_;
  // Audit F7 bookkeeping (house audit-fix-4 pattern): a same-rate, same-
  // capacity re-prepare keeps the line contents AND the input-diffusion /
  // smoother state; anything else is a full rebuild.
  bool preparedEngine_ = false;
  double preparedSampleRate_ = 0.0;
  int preparedCapacity_ = 0;

  void buildMatrix();
};