#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

#include "FastWaveTables.h"

#include <array>
#include <cmath>
#include <cstdint>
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
 * hybrid op. kSpringBed (mode 4) interleaves a LOCAL 3-line spring bank -- a
 * SpringLine-recipe replication reduced to Ocean-local constants -- driven
 * from the post-pan wet sum; kTankBed (mode 5) mixes a LOCAL compact stereo
 * tank bed (the LushTank recipe replicated, dossier §6.3 route (a)) under the
 * wash. Both blend at a gliding level (~42 ms tau) and clear their state on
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
    kSpringBed = 4,  // local 3-line spring bank under the FDN wash (M4, hybrid)
    kTankBed = 5,  // local compact stereo tank bed under the FDN wash (M5, hybrid)
  };
  static constexpr int kNumModes = 6;

  // --- Pinned internal engine constants (not user-facing; drive the FDN's
  //     density and character without exposing 12 more knobs). ---
  static constexpr int kFdnOrder = 16;      // active FDN lines (== kNumLines, F12)
  static constexpr int kTankStages = 8;     // per-line allpass tank stages
  static constexpr int kTapAmount = 8;      // input-diffusion taps per channel
  static constexpr double kMaxSizeScale = 4.0;  // `size` 0..1 -> base-delay scale 0.1..4
  // M4 (kSpringBed, dossier §6.4): the local spring bank's shape. 3 lines,
  // 12 allpass dispersion stages each -- the SpringLine recipe REDUCED to
  // Ocean-local constants (route (a) local replication; see the SpringBedLine
  // provenance comment below and the M4 constants in OceanReverb.cpp).
  static constexpr int kSpringBedLines = 3;
  static constexpr int kSpringBedApStages = 12;
  // The density-comb coefficient, MIRRORED as a public pinned constant so the
  // M4 Finding 4 test-side static check can name it (the canonical value is
  // the .cpp law block's kSpringBedDensityCoef = t3k::spring::
  // kDensitySmearCoef, SpringTankMath.h:97; the two must stay equal --
  // OceanReverbTest.SpringBedDensityCoefMirrorMatchesSharedLaw pins it).
  static constexpr float kSpringBedDensityCoefLocal = -0.6f;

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
      Spring Bed/Tank Bed; out-of-range indices clamp into the enum, the
      SpringReverb::modeName idiom). */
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
    // Advances 1.0 sample per OUTPUT sample; the read delay is
    // s = baseDelay - (shiftPhase mod baseDelay), so the head consumes the
    // line's written history at 2x speed = +1 octave. Zeroed by reset()
    // (NSDMI + the full-rebuild prepare path + reset() = the M2 state-zeroing
    // sites); a same-rate re-prepare (F7) keeps the running phase with the
    // line contents. NOT signal state -- clearSignalState (the NaN-recovery
    // clear) keeps it, like lfoPhase. Only touched under `shimmer`: modes
    // 0/1/2 never read or write it.
    double shiftPhase = 0.0;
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
      // always starts the age sweep at the top of the window. No offset
      // table (unlike lfoPhase), so there is no M1-style re-seed subtlety.
      shiftPhase = 0.0;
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
    // shifted-head law selector + its three law floats, selected ONCE PER
    // BLOCK in OceanReverb::process (the M1 rateMul pattern). `shimmer`
    // false (modes 0/1/2 and the 12 non-shifted lines) hard-skips the entire
    // shifted-read + energy-normalized-feedback block below -- not even a
    // x0.0f multiply (the M2 gateActive precedent), so the hall golden gate
    // is untouched.
    // tape (M1b): the wow/flutter hard-skip selector -- false outside kTape,
    // so modes 0/2/3/4/5 never advance or read the wow/flutter phases.
    float process(float in,
                  float lpCoeff, float hpCoeff,
                  float lfoRate, float lfoDepth,
                  float tankDiffCoeff, const float* tankSpread, int tankDiffStages,
                  float driveIn, float driveNorm,
                  bool shimmer, bool tape,
                  float shiftFb, float shiftFbNorm, float shiftOutTrim,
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

      // M3 (kShimmer, dossier §3.3 + the supervisor-approved read-head law):
      // the octave-up shifted read head. The head consumes the SAME written
      // history at 2x speed: shiftPhase advances 1.0 sample per OUTPUT sample
      // and the read delay is s = W - (shiftPhase mod W) with W = the line's
      // current baseDelay, so the read source index (n - s) advances +2 per
      // sample -- 2x time compression = +1 octave (the formula was verified
      // against a reference sweep before implementing). The wrap window
      // tracks the Size knob because W IS the per-sample baseDelay write
      // (rate-scaled -- the house 48 kHz law enters there; no new
      // sample-count constants).
      // GRANULARITY (steering 2026-12-12): the s-discontinuity recurs every
      // W OUTPUT samples (the age sweeps W..1 at 1.0/sample); at Size ~
      // default W ~ 2.5k-5.4k samples (51-113 ms -- smooth), at Size=0
      // W ~ 120-266 (2.5-5.5 ms -- buzzy). The musical octave-layer gate
      // runs at default Size; Size=0 is covered by the finite/bounded
      // worst-case gates only (no musicality assertion there). M6 preset
      // guidance: shimmer presets pin a mid/high Size.
      float shifted = 0.0f;
      if (shimmer) {
        const double wrapW = static_cast<double>(
            juce::jlimit(1.0f, maxSafeDly, baseDelay));
        shiftPhase += 1.0;
        // Phase wrap: typically 0-1 subtractions (the age advances 1.0/sample
        // while W moves ~0.1%/sample under the size smoother); the loop bound
        // keeps a pathological one-block Size slam finite AND deterministic.
        while (shiftPhase >= wrapW)
          shiftPhase -= wrapW;
        // s = W - frac is in (0, W]; the jlimit re-clamps the near-zero tail
        // exactly like the normal read above.
        shifted = delay.popSample(0, juce::jlimit(
            1.0f, maxSafeDly, static_cast<float>(wrapW - shiftPhase)));
        // The shifted head reads the SAME push-gated finite buffer as the
        // normal read -- no new poison path (dossier §3.3 NaN law) -- but it
        // passes the finite check explicitly anyway.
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
        // Energy-normalized shifted feedback (dossier §3.3 stability law):
        // fbOut = (out + k*shifted) * norm keeps the per-line feedback energy
        // at (1 + k^2) * norm^2 = 1 for UNCORRELATED components -- the raw
        // add would scale it by (1+k)^2 = 1.8225 even there, breaking the
        // orthonormal-Hadamard loop-gain argument. M3 review nit (record
        // accuracy): the bound is NOT an unconditional "EXACTLY" -- in the
        // correlated worst case the per-pass feedback AMPLITUDE is
        // (1+k)*norm ~= 1.274 (energy 1.62x), transiently > 1. What keeps it
        // safe: the age sweep decorrelates out vs shifted (the read offset
        // advances every sample), the in-loop two-pole LP keeps consuming HF
        // each pass (the octave stack only builds while the LP corner, i.e.
        // the damping dial, leaves headroom), the tanh is the second line of
        // defence as in hall, and the empirical ShimmerLoopStaysBounded +
        // LoopGainCappedForEveryDialModes1to3 proofs cover the worst-case
        // dials.
        lastOut = (out + shiftFb * shifted) * shiftFbNorm;
        // Wet contribution: the shifted layer at kShimmerOutTrim, summed
        // PRE-parity-pan so it inherits the bloom/width laws like every line
        // output. Placement (steering 2026-12-12): this lands UPSTREAM of the
        // M2 gate block; the two laws never co-run (kShimmer vs kGated are
        // mutually exclusive modes and a fresh engine's gateGain is 1.0f
        // exactly outside kGated), so the gated detector's pre-gate-wet ==
        // hall identity is unaffected.
        out += shiftOutTrim * shifted;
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
  // law is a fixed constant, not a dial). The density-comb coefficient
  // replicates t3k::spring::kDensitySmearCoef = -0.6 (SpringTankMath.h:97) as
  // a LOCAL constant; the tanh shaping 0.9f/1.111f reuses the hall law
  // verbatim (the FDNLine::process expression). No SpringTankMath or
  // SpringReverb include -- their bit-identity gates must not move.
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
      lastOut = 0.0f;
    }

    void reset() {
      clearSignalState();
      lfoPhase = lfoPhaseOffset;  // the golden-angle seed (filled in prepare)
    }

    // One bank line: LFO-modulated delay -> density comb -> 12 allpass
    // dispersion stages -> tanh (hall's 0.9/1.111 shaping), with the line's
    // output fed back into its own drive at kSpringBedLoopFb (passed by the
    // caller -- the M1 drive-float pattern; the constant lives in the .cpp's
    // law block). The tanh bounds the feedback register unconditionally, so
    // the ring is bounded by construction (and OUTPUT-SIDE ONLY at the engine
    // level -- the bank never feeds the FDN).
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
      const float inner = in + loopFb * lastOut;
      delay.pushSample(0, inner);
      float out = delay.popSample(0, modDelay);
      // Density comb (the SpringLine modern-law shape, glide removed -- the
      // bank's density is a fixed fraction of the line length):
      // y = out + b*d; push(y); out = d - b*y. REVIEW FIX (M4 Finding 1):
      // the tap reads densityDelay ITSELF -- the resonant feedback comb of
      // SpringReverb.cpp:241-259 (SpringLine), not a second tap of the main
      // delay line (which shipped as a feedforward 2-tap smear with dead
      // densityDelay state; the reviewer-approved fidelity fix, 2026-12-12).
      const float d = densityDelay.popSample(0, juce::jlimit(
          1.0f, densityMaxSafe, densityDelaySmp));
      const float y = out + kSpringBedDensityCoefLocal * d;
      densityDelay.pushSample(0, y);
      out = d - kSpringBedDensityCoefLocal * y;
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
    static constexpr int kLines = 4;
    std::array<FDNDelayLine, kLines> lines;
    std::array<float, kLines> dampMem = {0.0f, 0.0f, 0.0f, 0.0f};
    float dampCoef = 0.0f;  // the in-loop one-pole coefficient (prepare)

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