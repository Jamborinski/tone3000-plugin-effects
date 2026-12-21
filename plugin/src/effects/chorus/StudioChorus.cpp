// StudioChorus.cpp

#include "StudioChorus.h"

#include <algorithm>
#include <cmath>
#include <random>

namespace {
constexpr double kTwoPi = 6.283185307179586;
constexpr double kPi = 3.14159265358979323846;
}  // namespace

//==============================================================================
// StudioChorus
//==============================================================================
void StudioChorus::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;

  // Ring-buffer sizing: 40 ms max delay + the 5th-order interpolation window.
  // 40 ms (not the old 30 ms) so the full 2..35 ms Delay-knob base is usable
  // (35 ms base + up to ~10 ms Depth term) without clamping. At 192 kHz this is
  // 7680 + 8 = 7688 -> 8192, which is exactly kMaxRingSize (no growth).
  maxDelaySamples_ = static_cast<int>(std::ceil(sampleRate_ * 0.040));
  const int needed = maxDelaySamples_ + 8;
  int size = 1;
  while (size < needed && size < static_cast<int>(kMaxRingSize))
    size <<= 1;
  bufferSize_ = std::max(2, size);
  bufferMask_ = bufferSize_ - 1;
  // Vintage BBD clock: ~8 kHz sample-and-hold tick rate (the grain quantises
  // the read between ticks); clamp to >= 2 samples so 192 kHz still ticks.
  vinClockDiv_ = juce::jmax(2, static_cast<int>(sampleRate_ / 8000.0));
  // Defensive: keep the Lagrange-5th fractional read (which needs ~2 samples
  // ahead of i0) from wrapping past the ring at very high sample rates.
  // No-op at 192 kHz (5760 < 8192 - 8).
  maxDelaySamples_ = std::min(maxDelaySamples_, bufferSize_ - 8);

  // Allocate (reuse) the biquad coefficient objects, then prepare the filters.
  hpfCoeffs_ =
      juce::dsp::IIR::Coefficients<float>::makeHighPass(sampleRate_, 1000.0, 0.7071f);
  wetHpfCoeffs_ =
      juce::dsp::IIR::Coefficients<float>::makeHighPass(sampleRate_, 300.0, 0.7071f);
  vinLpCoeffs_ =
      juce::dsp::IIR::Coefficients<float>::makeLowPass(sampleRate_, 4000.0, 0.7071f);
  vinLpVCoeffs_ =
      juce::dsp::IIR::Coefficients<float>::makeLowPass(sampleRate_, 4000.0, 0.7071f);
  juce::dsp::ProcessSpec spec;
  spec.sampleRate = sampleRate_;
  spec.maximumBlockSize = 1024;
  spec.numChannels = 1;
  for (auto& f : hpf_) {
    f.coefficients = hpfCoeffs_;
    f.prepare(spec);
  }
  for (auto& f : wetHpf_) {
    f.coefficients = wetHpfCoeffs_;
    f.prepare(spec);
  }
  for (auto& f : vinLp_) {
    f.coefficients = vinLpCoeffs_;
    f.prepare(spec);
  }
  for (auto& f : vinLpV_) {
    f.coefficients = vinLpVCoeffs_;
    f.prepare(spec);
  }
  // Rotary crossover pair (LR2, Q=0.5 -> phase-coherent flat sum). Real
  // coefficients are swapped per Tone in setParams(); prepare() only needs
  // valid coefficients + filter state.
  xoverLpCoeffs_ =
      juce::dsp::IIR::Coefficients<float>::makeLowPass(sampleRate_, 800.0, 0.5f);
  xoverHpCoeffs_ = juce::dsp::IIR::Coefficients<float>::makeHighPass(
      sampleRate_, 800.0, 0.5f);
  for (auto& f : xoverLp_) {
    f.coefficients = xoverLpCoeffs_;
    f.prepare(spec);
  }
  for (auto& f : xoverHp_) {
    f.coefficients = xoverHpCoeffs_;
    f.prepare(spec);
  }

  // Organic random-walk table: one deterministic fill (fixed seed -> the
  // non-cyclic law is reproducible across runs and tests). BAND-LIMITED: the
  // white-noise fill is low-passed by a circular moving average (64 entries,
  // wrap-safe because the table is read circularly) and renormalised to peak
  // 1, so a walk read at any Rate stays inside the documented ~0.05..2 Hz
  // wander band instead of slamming the slew limiter with broadband noise
  // (which made the wander speed SATURATE and then fall with Rate).
  // Never re-filled in process()/reset(); reset() only re-seeds the positions.
  {
    std::mt19937 rng(0x5EEDu);
    std::uniform_real_distribution<float> dist(-1.0f, 1.0f);
    for (auto& v : organicTable_)
      v = dist(rng);
    constexpr int kMaWidth = 64;
    std::array<float, kOrganicTableSize> smoothed {};
    float run = 0.0f;
    for (int i = 0; i < kMaWidth; ++i)
      run += organicTable_[static_cast<std::size_t>(i)];
    for (int i = 0; i < kOrganicTableSize; ++i) {
      smoothed[static_cast<std::size_t>(i)] = run / static_cast<float>(kMaWidth);
      run += organicTable_[static_cast<std::size_t>((i + kMaWidth) & (kOrganicTableSize - 1))]
             - organicTable_[static_cast<std::size_t>(i)];
    }
    float peak = 0.0f;
    for (float v : smoothed)
      peak = std::max(peak, std::abs(v));
    const float invPeak = peak > 0.0f ? 1.0f / peak : 0.0f;
    for (int i = 0; i < kOrganicTableSize; ++i)
      organicTable_[static_cast<std::size_t>(i)] =
          smoothed[static_cast<std::size_t>(i)] * invPeak;
  }

  for (auto& buf : ring_)
    buf.fill(0.0f);

  // Pre-allocate the mode-kernel scratch (generous max block; process() never
  // allocates). Covers the 4096-sample test blocks and any JUCE audio block.
  wetScratchL_.assign(16384, 0.0f);
  wetScratchR_.assign(16384, 0.0f);

  activeMode_ = juce::jlimit(0, kNumModes - 1, params_.studioChorusMode);
  switching_ = false;
  fade_ = 1.0f;

  setParams(params_);
  reset();
  prepared_ = true;
}

void StudioChorus::reset() {
  for (auto& buf : ring_)
    buf.fill(0.0f);
  for (auto& wp : writePos_)
    wp = 0;
  for (auto& ph : lfoPhase_)
    ph = 0.0f;
  vibPhase_ = 0.0f;
  for (auto& c : centreSmooth_)
    c = 0.0f;
  for (auto& b : bloomMem_)
    b = 0.0f;
  vinVcaMem_ = 0.0f;
  vinHoldVal_.fill(0.0f);
  vinHoldCnt_.fill(vinClockDiv_);
  vinRnd_ = 0x9E3779B9u;
  heldL_ = 0.0f;
  heldR_ = 0.0f;
  // Organic: re-seed the walk positions (spread across the table so the two
  // slow walks + the jitter walk start decorrelated); values re-zero.
  const float kSeeds[6] = {0.0f, 337.0f, 701.0f, 113.0f, 489.0f, 852.0f};
  for (int w = 0; w < 6; ++w) {
    organicPos_[static_cast<std::size_t>(w)] = kSeeds[w];
    organicVal_[static_cast<std::size_t>(w)] = 0.0f;
  }
  organicOffShift_ = 0.0f;
  organicMod_.fill(0.0f);
  // Rotary / Shimmer / Throaty state.
  rotBrightLp_.fill(0.0f);
  // Rotor inertia: snap the running increments to the targets (a reset is a
  // fresh start; the glide belongs to LIVE Rate moves, not to reset).
  rotHornIncRun_ = rotHornInc_;
  rotDrumIncRun_ = rotDrumInc_;
  rotTremIncRun_ = rotTremInc_;
  rotHornLevel_.fill(0.0f);
  psPhO_.fill(0.0f);
  psPhF_.fill(0.0f);
  shFbMem_.fill(0.0f);
 throFbMem_.fill(0.0f);
  deepFbMem_.fill(0.0f);
  for (auto& f : hpf_)
    f.reset();
  for (auto& f : wetHpf_)
    f.reset();
  for (auto& f : vinLp_)
    f.reset();
  for (auto& f : vinLpV_)
    f.reset();
  for (auto& f : xoverLp_)
    f.reset();
  for (auto& f : xoverHp_)
    f.reset();
}

void StudioChorus::setParams(const Params& in) {
  Params p = in;
  p.studioChorusMode = juce::jlimit(0, kNumModes - 1, p.studioChorusMode);
  auto clamp01 = [](double& x) { x = juce::jlimit(0.0, 1.0, x); };
  clamp01(p.studioChorusRate);
  clamp01(p.studioChorusDepth);
  clamp01(p.studioChorusOffset);
  clamp01(p.studioChorusWidth);
  clamp01(p.studioChorusColor);
  clamp01(p.studioChorusTone);
  clamp01(p.studioChorusInput);
  clamp01(p.studioChorusOutput);
  clamp01(p.studioChorusPan);
  clamp01(p.studioChorusDelay);
  clamp01(p.studioChorusHpf);
  params_ = p;

  const double sr = sampleRate_;
  const double ms = sr / 1000.0;

  // --- LFO: rate 0..1 -> 0.01..20 Hz (log); amplitude = depth*0.5; offset 0..180.
  //     The phase accumulators are in CYCLES (advancePhase wraps at 1.0,
  //     lfoValue/rotPhase work in cycles), so the per-sample increment is
  //     rateHz/sr. (The old 2*pi*rateHz/sr ran EVERY mode's LFO 2*pi x too
  //     fast -- Ensemble's "6 Hz" vibrato actually ran at ~39 Hz, one root
  //     cause of the reported ring-modulator character.)
  const double rateHz = 0.01 * std::pow(2000.0, p.studioChorusRate);
  const double incMain = rateHz / sr;
  lfoInc_[0] = static_cast<float>(incMain);  // Standard/Subtle/Vintage/Wide/Ensemble
  lfoInc_[1] = static_cast<float>(incMain);  // Deep stage-2 (decorrelated copy)
  lfoInc_[2] = static_cast<float>(incMain);
  // Subtle's incommensurate "slow" second voice: 1/sqrt-2-spaced from the main
  // rate so the L/R decorrelation pattern never repeats (slot 3 is otherwise
  // unused; Wide derives its extra phases arithmetically).
  lfoInc_[3] = static_cast<float>(incMain * 0.7071067811865476);
  lfoAmp_ = static_cast<float>(0.5 * p.studioChorusDepth);
  offsetRad_ = static_cast<float>(kPi * p.studioChorusOffset);
  offsetNorm_ = static_cast<float>(0.5 * p.studioChorusOffset);  // 0..0.5 of a cycle

  // Ensemble secondary vibrato: a fast ~4-8 Hz LFO, Rate scales it.
  const double vibHz = 4.0 + 4.0 * p.studioChorusRate;
  vibInc_ = static_cast<float>(vibHz / sr);

  // --- Base/centre delay: studioChorusDelay 0..1 -> 2..35 ms (log). This
  //     REPLACES the old fixed per-mode base (Standard/Vintage 8 ms, etc.); the
  //     per-mode Depth term below is ADDED ON TOP, so the Delay knob is the
  //     base/pre-delay and Depth is the amount of wobble around it. Default
  //     0.5 -> 2*sqrt(17.5) = 8.37 ms ~= the old 8 ms base (sound preserved).
  const double delayMs = 2.0 * std::pow(17.5, p.studioChorusDelay);

  // --- Per-mode centre delay + max excursion (samples). Every mode's delay
  //     scales with Depth (the 9 controls stay alive in every mode).
  //  Standard: delayMs + 10*depth ms centre. The raw excursion is capped at
  //  10 ms (net 5 ms * depth after the kernel's lfoAmp = 0.5*depth term) so
  //  the top of the Depth knob stays in chorus territory per the house 0-5 ms
  //  chorus law (the old 20 ms raw = 10 ms net reached flanger range).
  centreTarget_[0] = static_cast<float>((delayMs + 10.0 * p.studioChorusDepth) * ms);
  excursion_[0] = static_cast<float>(10.0 * ms);
  //  Subtle: transparent micro-detune (delayMs base, 2 ms * depth term).
  centreTarget_[1] = static_cast<float>((delayMs + 2.0 * p.studioChorusDepth) * ms);
  excursion_[1] = static_cast<float>((2.0 + 4.0 * p.studioChorusDepth) * ms);
  //  Deep: deep two-stage (delayMs + 8*depth ms centre per stage, 8..20 ms exc).
  centreTarget_[2] = static_cast<float>((delayMs + 8.0 * p.studioChorusDepth) * ms);
  excursion_[2] = static_cast<float>((8.0 + 12.0 * p.studioChorusDepth) * ms);
  //  Vintage: BBD (delayMs + 8*depth ms centre, 5..14 ms excursion; wave scg2
  //  deepened 4..12 -> 5..14: the preset movement measured too subtle -- net
  //  +-2.31 ms at a 0.121 Hz LFO, below the middle of the family).
  centreTarget_[3] = static_cast<float>((delayMs + 8.0 * p.studioChorusDepth) * ms);
  excursion_[3] = static_cast<float>((5.0 + 10.0 * p.studioChorusDepth) * ms);
  //  Wide: quadrature (delayMs + 6*depth ms centre, 6..14 ms excursion).
  centreTarget_[4] = static_cast<float>((delayMs + 6.0 * p.studioChorusDepth) * ms);
  excursion_[4] = static_cast<float>((6.0 + 8.0 * p.studioChorusDepth) * ms);
  //  Ensemble: tri-chorus (delayMs + 8*depth ms centre, 4..10 ms excursion;
  //  the kernel scales it by lfoAmp_ like Standard, keeping the NET per-voice
  //  swing inside the house 0-5 ms chorus law -- the old unscaled +-6.7 ms at
  //  the preset read as per-voice vibrato, the "flangy vibrato" report).
  centreTarget_[5] = static_cast<float>((delayMs + 8.0 * p.studioChorusDepth) * ms);
  excursion_[5] = static_cast<float>((4.0 + 6.0 * p.studioChorusDepth) * ms);
  // Ensemble (mode 5): the 3 voices run INDEPENDENT LFOs -- sqrt-2-spaced
  // incommensurate rate multipliers so they never phase-lock (a shared LFO
  // with 120-deg offsets cancels its own first-order modulation: the sum of
  // three sines 120 deg apart is identically zero, which left only 3rd-order
  // products -- the metallic ring-mod character). The secondary vibrato is a
  // small fraction (6%) of the main per-voice swing, and the kernel gives each
  // of the 6 voice taps a golden-ratio phase offset: a COHERENT shared
  // vibrato wobbles every voice together (pitch modulation -- the "vibrato"
  // half of the flangy-vibrato report); decorrelated taps smear instead.
  ensVoiceInc_[0] = static_cast<float>(incMain);
  ensVoiceInc_[1] = static_cast<float>(incMain * 1.4142135623730951);  // sqrt 2
  ensVoiceInc_[2] = static_cast<float>(incMain * 0.7071067811865476);  // 1/sqrt 2
  vibDepth_ = static_cast<float>(0.06 * lfoAmp_ * excursion_[5]);
  //  Organic: random-walk wander (delayMs + 6*depth ms centre; the walk itself
  //  provides the excursion, 4..12 ms scaled by Depth).
  centreTarget_[6] = static_cast<float>((delayMs + 6.0 * p.studioChorusDepth) * ms);
  excursion_[6] = static_cast<float>((4.0 + 8.0 * p.studioChorusDepth) * ms);
  //  Rotary: both rotors share the delayMs base; per-band excursions set below.
  centreTarget_[7] = static_cast<float>((delayMs + 2.0 * p.studioChorusDepth) * ms);
  excursion_[7] = static_cast<float>(2.0 * ms);
  //  Shimmer: chorus tap like Standard; the pitch-shift readers ride their own
  //  psG_/psDmin_ sweep on the same rings.
  centreTarget_[8] = static_cast<float>((delayMs + 8.0 * p.studioChorusDepth) * ms);
  excursion_[8] = 10.0f * ms;  // Depth enters via lfoAmp_ in the kernel
  //  9. Throaty: through-zero flange WITHOUT the zero-crossing click. The wet
  //     centre folds in a fixed offset >= |negative centre| + max excursion +
  //     the 4-sample Lagrange stencil floor, so the read delay stays strictly
  //     behind the write head at every Delay/Depth and the sweep needs NO sign
  //     inversion (the kernel used to flip the wet's polarity at every zero
  //     crossing = a click twice per LFO cycle). The comb character survives:
  //     the notch still sweeps to ~0 delay against the fixed dry compensation.
  {
    const double throOffMs =
        std::max(0.0, (4.0 - delayMs) + 12.0 * lfoAmp_ + 4.0 / ms);
    centreTarget_[9] =
        static_cast<float>((delayMs - 4.0 + throOffMs) * ms);
  }
  excursion_[9] = 12.0f * ms;  // Depth enters via lfoAmp_ in the kernel

  // ~3 ms one-pole smoothing on the centre delay (kills read-pointer zippers).
  centreAlpha_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.003 * sr)));
  for (int m = 0; m < kNumModes; ++m)
    centreSmooth_[static_cast<std::size_t>(m)] = centreTarget_[static_cast<std::size_t>(m)];

  // --- Tone: input HPF, 80..8000 Hz (log), Q=0.707. (shared by all modes)
  const double hpfHz = 80.0 * std::pow(100.0, p.studioChorusTone);
  hpfCoeffs_ =
      juce::dsp::IIR::Coefficients<float>::makeHighPass(sr, static_cast<float>(hpfHz), 0.7071f);
  for (auto& f : hpf_)
    f.coefficients = hpfCoeffs_;

  // Wet high-pass (low-cut / bass-mono crossover): studioChorusHpf 0..1 ->
  // 20..500 Hz (log), applied to the modulated WET so sub-bass stays dry and
  // phase-coherent. 0 -> 20 Hz = a no-op (every mode, incl. the old Subtle-only
  // HP, now rides this knob). Coefficients swap here; the biquad's own state is
  // preserved, so a live sweep is zipper-free.
  const double wetHpHz = 20.0 * std::pow(25.0, p.studioChorusHpf);  // 20..500 Hz
  wetHpfCoeffs_ =
      juce::dsp::IIR::Coefficients<float>::makeHighPass(sr, static_cast<float>(wetHpHz), 0.7071f);
  for (auto& f : wetHpf_)
    f.coefficients = wetHpfCoeffs_;

  // Vintage post-delay low-pass: TWO filters. vinLp_ keeps the plain Tone law
  // (Shimmer's sparkle LP rides it). vinLpV_ is the Vintage post-LP with the
  // BBD time<->tone law (fc proportional to 1/T) on top: the Tone knob sets the
  // reference cutoff (1.5k..8k Hz at the ~8.4 ms reference delay) and the
  // current delay time scales it -- a long BBD echo cannot stay bright.
  // Clamped to [0.25, 2.0] so the Tone knob keeps usable range at both ends.
  const double vinRefMs = 8.4;
  const double vinToneCouple =
      juce::jlimit(0.25, 2.0, vinRefMs / std::max(1.0, delayMs));
  const double vinLpHz = (1500.0 + 6500.0 * p.studioChorusTone) * vinToneCouple;
  vinLpVCoeffs_ =
      juce::dsp::IIR::Coefficients<float>::makeLowPass(sr, static_cast<float>(vinLpHz), 0.7071f);
  for (auto& f : vinLpV_)
    f.coefficients = vinLpVCoeffs_;
  const double vinLpPlainHz = 1500.0 + 6500.0 * p.studioChorusTone;
  vinLpCoeffs_ =
      juce::dsp::IIR::Coefficients<float>::makeLowPass(sr, static_cast<float>(vinLpPlainHz), 0.7071f);
  for (auto& f : vinLp_)
    f.coefficients = vinLpCoeffs_;

  // --- Color: wet LP "bloom"; cutoff DROPS as color rises (dark bloom).
  const double bloom = std::pow(p.studioChorusColor, 1.6);
  const double bloomCutoff = 18000.0 - (18000.0 - 2600.0) * bloom;  // 18k -> 2.6k
  bloomOnePole_ = static_cast<float>(std::exp(-kTwoPi * bloomCutoff / sr));
  bloomWetBlend_ = static_cast<float>(0.48 * bloom);
  bloomGain_ = static_cast<float>(1.0 + 0.05 * bloom);

  // --- Deep: damped feedback in the loop, scaled by Color (always < 1 -> decays).
  deepFeedback_ = static_cast<float>(0.15 + 0.70 * p.studioChorusColor);  // 0.15..0.85

  // --- Vintage: tanh soft-sat (Color) + slow companding VCA in the loop +
  //     the BBD grain/noise laws. Grain (S&H-held read blend) and the clock
  //     noise both scale with Color: 0 = clean digital, 1 = full staircasing
  //     BBD grit with the -54 dB-class clock-noise floor (2e-3 amplitude).
  vinSatDrive_ = static_cast<float>(1.0 + 2.5 * p.studioChorusColor);  // 1..3.5 drive
  vinVcaLevel_ = static_cast<float>(0.7 + 0.3 * (1.0 - p.studioChorusColor));  // 0.7..1.0
  // ~5 ms slow envelope follower -> analog companding feel.
  vinVcaCoef_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.005 * sr)));
  vinGrain_ = static_cast<float>(p.studioChorusColor);
  vinNoiseAmt_ = static_cast<float>(2.0e-3 * p.studioChorusColor);

  // --- Organic (mode 6): random-walk laws. Rate = wander/slew speed (walks
  //     advance 0.5..8 table entries per 10 ms window -> ~0.05..2 Hz corner);
  //     the two slow walks use incommensurate speeds (golden-ratio spaced) so
  //     their sum never locks into a cycle. Color = HF tape-flutter jitter
  //     amplitude at a FIXED ~37 Hz flutter rate (Rate-independent; see
  //     organicStep_[2]). Offset decorrelates L/R: the right channel reads the
  //     SAME table a smoothed fraction of the table length ahead.
  {
    const double kTable = static_cast<double>(kOrganicTableSize);
    const double wanderHz = 0.05 * std::pow(40.0, p.studioChorusRate);  // 0.05..2 Hz
    const double perSample = wanderHz * kTable / sr;  // entries/sample (walk A)
    organicStep_[0] = static_cast<float>(perSample);
    organicStep_[1] = static_cast<float>(perSample * 0.6180339887);  // walk B (phi)
    // Color jitter = fixed-rate HF tape flutter: reading the MA-64-smoothed
    // table at 0.05 entries/sample puts the flutter corner at ~37 Hz (48 kHz).
    // The old law (60x the slow-walk step) cornered at ~146 Hz at the preset
    // and stretched toward ~1.9 kHz at Rate 1 -- sideband clusters in the
    // roughness zone with beta ~ 8-20 on kHz content = the reported
    // "distorted/growly/bit-crushed" splatter (measured: sideband band above
    // a 4 kHz carrier +12..+16 dB at Color 0.4-1.0). The flutter walk's own
    // 0.43 s repeat period is inaudible at micro amplitude; the non-repeating
    // identity lives in the golden-ratio-spaced slow walks.
    organicStep_[2] = 0.05f;  // jitter (fixed flutter rate, Rate-independent)
    organicStep_[3] = organicStep_[0];
    organicStep_[4] = organicStep_[1];
    organicStep_[5] = organicStep_[2];
    // Slew limit: ~3 ms one-pole on the slow walks, ~0.3 ms on the jitter.
    organicSlewSlow_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.003 * sr)));
    organicSlewFast_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.0003 * sr)));
    // Micro amplitude (wave scg2): +-0.004 * excursion = +-32 us of delay
    // jitter at Color 1 (beta ~ 0.8 on a 4 kHz tone) -- tape-flutter "air",
    // not roughness. The old 0.10 was 25x too hot for an HF modulator.
    organicJitAmp_ = static_cast<float>(0.004 * p.studioChorusColor);
    // Offset -> right-channel table-index lead (0..half the table), smoothed
    // ~50 ms so a live Offset sweep never steps the read position.
    organicOffTarget_ = static_cast<float>(0.5 * kTable * p.studioChorusOffset);
    organicOffAlpha_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.05 * sr)));
  }

  // --- Rotary (mode 7): crossover Tone 0..1 -> 400..1600 Hz (log), LR2 pair;
  //     Rate scales BOTH rotor speeds (horn 0.8..8 Hz, drum counter-rotates at
  //     0.35x); Color drives drum saturation + horn brightness; Depth drives
  //     both excursions.
  {
    const double xoverHz = 400.0 * std::pow(4.0, p.studioChorusTone);  // 400..1600
    xoverLpCoeffs_ =
        juce::dsp::IIR::Coefficients<float>::makeLowPass(sr, static_cast<float>(xoverHz), 0.5f);
    xoverHpCoeffs_ = juce::dsp::IIR::Coefficients<float>::makeHighPass(
        sr, static_cast<float>(xoverHz), 0.5f);
    for (auto& f : xoverLp_)
      f.coefficients = xoverLpCoeffs_;
    for (auto& f : xoverHp_)
      f.coefficients = xoverHpCoeffs_;
    const double hornHz = 0.8 * std::pow(10.0, p.studioChorusRate);   // 0.8..8 Hz
    rotHornInc_ = static_cast<float>(hornHz / sr);          // cycles/sample
    rotDrumInc_ = static_cast<float>(-hornHz * 0.35 / sr);  // counter-spin
    rotTremInc_ = static_cast<float>(hornHz * 0.5 / sr);    // horn AM
    // Rotor INERTIA: the phase accumulators run on rot*IncRun_, which
    // one-poles toward the targets above with tau ~0.7 s (the spin-up/down
    // glide; phase-continuous by construction -- the phase always advances by
    // the CURRENT increment, so a rate step never teleports the read position).
    rotInertiaCoef_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.7 * sr)));
    rotAmDepth_ = static_cast<float>(0.10 + 0.10 * p.studioChorusDepth);
    // Horn AM scales with the smoothed horn-band level (directivity proxy):
    // a hot band drives the effective depth toward ~0.5, a quiet band stays
    // near the base. The level follower runs at ~50 ms in the kernel.
    rotAmLevelCoef_ = 0.40f;
    rotSatDrive_ = static_cast<float>(1.0 + 2.5 * p.studioChorusColor);
    rotBrightAmt_ = static_cast<float>(0.35 * p.studioChorusColor);
    rotBrightCoef_ = static_cast<float>(std::exp(-kTwoPi * 2500.0 / sr));
    rotExcH_ = static_cast<float>((1.0 + 3.0 * p.studioChorusDepth) * ms);
    rotExcD_ = static_cast<float>((1.5 + 4.0 * p.studioChorusDepth) * ms);
  }

  // --- Shimmer (mode 8): the pitch readers traverse the WHOLE ring at 2x
  //     (octave) / 1.5x (fifth) write speed. The delay falls 1 (resp. 0.5)
  //     sample per sample across a full psR_ = bufferSize_ sweep, so the sweep
  //     wrap is exactly ONE revolution: the circular read position is
  //     continuous (a genuine pitch shift -- a shorter sweep would jump the
  //     read position backwards by the sweep range and cancel the doubling).
  //     Color gates the +7 fifth and scales the damped feedback (0.15..0.6,
  //     always < 1 -> stable); Tone LP (vinLp_) tames the shimmer sparkle.
  {
    psDmin_ = std::max(8.0f, static_cast<float>(1.0 * ms));  // Lagrange-5 stencil
    psR_ = static_cast<float>(bufferSize_);
    // Octave: one full ring revolution of delay per revolution of samples ->
    // the read position advances 2 samples per sample (2x read speed, +12).
    psPhIncO_ = 1.0f / psR_;
    // Fifth: half that sweep rate -> 1.5x read speed (+7 semitones).
    psPhIncF_ = 0.5f / psR_;
    shFbAmt_ = static_cast<float>(0.15 + 0.45 * p.studioChorusColor);
    shFifthAmt_ = static_cast<float>(p.studioChorusColor > 0.5
                                         ? 0.30 * (p.studioChorusColor - 0.5) * 2.0
                                         : 0.0);
    shFbLpCoef_ = static_cast<float>(std::exp(-kTwoPi * 4000.0 / sr));
    // Chorus-vs-octave rebalance (wave scg2): 0.45 against the chorus tap's
    // 0.85 puts the octave mix -0.9 dB and the chorus +1.1 dB (+2.4 dB ratio)
    // so the chorus layer reads at the preset instead of hiding under the
    // shimmer feedback. The +12 octave law and fb gain are untouched.
    shLevel_ = 0.45f;
  }

  // --- Throaty (mode 9): Color 0.5 = zero feedback; < 0.5 negative (hollow),
  //     > 0.5 positive (jet resonance). The recirculation has TWO ring-read
  //     paths (the kernel's fixed dry-compensation tap 0.8*yDry + the modulated
  //     wet tap), so the effective loop gain is up to 1.8*|throFb|: (Color-0.5)
  //     * 0.9 caps |throFb| <= 0.45 -> effective gain <= 0.81 < 1 at every
  //     Color, and the kernel clamps throFbMem_ to +/-4 so the loop can never
  //     brick to NaN even on a pathological source. (The old (Color-0.5)*1.4
  //     law exceeded the 1.8x threshold at |Color-0.5| > ~0.4: measured
  //     divergence to the +/-10 output clamp at Color 0.9 and a NaN-bricked,
  //     silently dead mode at Color 0/0.95/1.0.)
  throComp_ = static_cast<float>(2.5 * ms);
  throFb_ = static_cast<float>((p.studioChorusColor - 0.5) * 0.9);  // -0.45..0.45
  throLpCoef_ = static_cast<float>(std::exp(-kTwoPi * 5000.0 / sr));

  // --- Width: 0..1 -> 0..2.0 side gain. Gains: 0..1 -> 0..2.0 (0.5 = unity).
  sideGain_ = static_cast<float>(2.0 * p.studioChorusWidth);
  inputGain_ = static_cast<float>(2.0 * p.studioChorusInput);
  outputGain_ = static_cast<float>(2.0 * p.studioChorusOutput);

  // --- Pan: 0..1 -> -1..1 constant-power (sqrt) balance.
  panL_ = static_cast<float>(std::sqrt(1.0 - p.studioChorusPan));
  panR_ = static_cast<float>(std::sqrt(p.studioChorusPan));

  // --- Click-free mode switch: detect a topology change, arm the ~8 ms
  //     crossfade. LFO phase is intentionally NOT reset (stays continuous).
  const int newMode = p.studioChorusMode;
  if (newMode != activeMode_) {
    activeMode_ = newMode;
    switching_ = true;
    fade_ = 0.0f;
    fadeInc_ = static_cast<float>(1.0 / (0.008 * sr));  // ~8 ms ramp
  }
}

void StudioChorus::process(juce::AudioBuffer<float>& buffer) {
  if (!prepared_ || sampleRate_ <= 0.0)
    return;

  const int numChannels = buffer.getNumChannels();
  const int numSamples = buffer.getNumSamples();
  const bool isStereo = numChannels > 1;

  const float* inL = buffer.getReadPointer(0);
  const float* inR = isStereo ? buffer.getReadPointer(1) : inL;
  float* outL = buffer.getWritePointer(0);
  float* outR = isStereo ? buffer.getWritePointer(1) : outL;

  // Scratch for the mode kernels (pre-width WET): pre-allocated in prepare().
  // Defensively grow only if a caller hands us an unexpectedly large block.
  if (static_cast<int>(wetScratchL_.size()) < numSamples) {
    wetScratchL_.resize(static_cast<std::size_t>(numSamples), 0.0f);
    wetScratchR_.resize(static_cast<std::size_t>(numSamples), 0.0f);
  }
  float* wetLs = wetScratchL_.data();
  float* wetRs = wetScratchR_.data();

  switch (activeMode_) {
    case 1: processSubtle(inL, inR, wetLs, wetRs, numSamples); break;
    case 2: processDeep(inL, inR, wetLs, wetRs, numSamples); break;
    case 3: processVintage(inL, inR, wetLs, wetRs, numSamples); break;
    case 4: processWide(inL, inR, wetLs, wetRs, numSamples); break;
    case 5: processEnsemble(inL, inR, wetLs, wetRs, numSamples); break;
    case 6: processOrganic(inL, inR, wetLs, wetRs, numSamples); break;
    case 7: processRotary(inL, inR, wetLs, wetRs, numSamples); break;
    case 8: processShimmer(inL, inR, wetLs, wetRs, numSamples); break;
    case 9: processThroaty(inL, inR, wetLs, wetRs, numSamples); break;
    default: processStandard(inL, inR, wetLs, wetRs, numSamples); break;
  }

  for (int i = 0; i < numSamples; ++i) {
    float wetL = wetLs[static_cast<std::size_t>(i)];
    float wetR = wetRs[static_cast<std::size_t>(i)];

    // --- Click-free mode switch: crossfade against the last-held wet sample.
    if (switching_) {
      fade_ += fadeInc_;
      if (fade_ >= 1.0f) {
        fade_ = 1.0f;
        switching_ = false;
      }
      const float f = fade_;
      wetL = (1.0f - f) * heldL_ + f * wetL;
      wetR = (1.0f - f) * heldR_ + f * wetR;
    }
    heldL_ = wetL;
    heldR_ = wetR;

    // --- Width: mid-side spread on the stereo wet (inert on a mono channel).
    if (isStereo) {
      const float m = 0.5f * (wetL + wetR);
      const float s = 0.5f * (wetL - wetR);
      wetL = m + sideGain_ * s;
      wetR = m - sideGain_ * s;
    }

    // --- Output gain + constant-power pan (wet only).
    wetL *= outputGain_ * panL_;
    wetR *= outputGain_ * panR_;

    // --- Safety clamp (no NaN / runaway).
    wetL = std::isfinite(wetL) ? juce::jlimit(-10.0f, 10.0f, wetL) : 0.0f;
    wetR = std::isfinite(wetR) ? juce::jlimit(-10.0f, 10.0f, wetR) : 0.0f;

    outL[i] = wetL;
    if (isStereo)
      outR[i] = wetR;
  }
}

namespace {
// Advance one LFO phase accumulator by its per-sample increment and wrap to
// [0,1). Called per sample from the mode kernels (phase continuity across
// mode switches is preserved because lfoPhase_ is never reset in setParams).
inline void advancePhase(float& ph, float inc) {
  ph += inc;
  ph -= std::floor(ph);
}
}  // namespace

//--------------------------------------------------------------------------
// Mode 0: Standard -- the reference single-tap sin-LFO pipeline (as-is).
//   One per-sample loop: the shared LFO phase advances ONCE per sample and
//   both L and R read it (R rotated by Offset) -- identical to the original.
//--------------------------------------------------------------------------
void StudioChorus::processStandard(const float* inL, const float* inR, float* outL,
                                   float* outR, int n) {
  const float maxDelay = static_cast<float>(maxDelaySamples_);

  auto tap = [&](int idx, int ch, float x, float ph) -> float {
    const float s = hpf_[static_cast<std::size_t>(ch)].processSample(x) * inputGain_;
    ring_[static_cast<std::size_t>(idx)][static_cast<std::size_t>(writePos_[static_cast<std::size_t>(idx)])] = s;
    writePos_[static_cast<std::size_t>(idx)] =
        (writePos_[static_cast<std::size_t>(idx)] + 1) & bufferMask_;
    float d = centreSmooth_[0] + excursion_[0] * lfoValue(0, ph) * lfoAmp_;
    d = std::max(0.0f, std::min(maxDelay, d));
    float y = applyBloom(idx, readLagrange(idx, d));
    y = wetHpf_[static_cast<std::size_t>(ch)].processSample(y);  // low-cut the wet
    return y;
  };

  for (int i = 0; i < n; ++i) {
    centreSmooth_[0] += centreAlpha_ * (centreTarget_[0] - centreSmooth_[0]);
    advancePhase(lfoPhase_[0], lfoInc_[0]);
    outL[i] = tap(0, 0, inL[i], lfoPhase_[0]);
    outR[i] = tap(1, 1, inR[i], rotPhase(lfoPhase_[0]));
  }
}

//--------------------------------------------------------------------------
// Mode 1: Subtle -- parabolic LFO, low excursion, L/R decorrelated, wet HP.
//   The second ("slow") LFO rides its OWN phase slot at a 1/sqrt-2-spaced
//   incommensurate increment, so the L/R decorrelation pattern never repeats
//   (the old +1/4-cycle copy was the SAME rate, so the pattern repeated every
//   main cycle -- the "never lock" claim was mechanistically false). At
//   Offset 0 both channels still read the same phases (rotPhase is the
//   identity), keeping the L == R mono intent.
//--------------------------------------------------------------------------
void StudioChorus::processSubtle(const float* inL, const float* inR, float* outL,
                                 float* outR, int n) {
  const float maxDelay = static_cast<float>(maxDelaySamples_);

  auto tap = [&](int idx, int ch, float x, float base, float slowPh) -> float {
    const float s = hpf_[static_cast<std::size_t>(ch)].processSample(x) * inputGain_;
    ring_[static_cast<std::size_t>(idx)][static_cast<std::size_t>(writePos_[static_cast<std::size_t>(idx)])] = s;
    writePos_[static_cast<std::size_t>(idx)] =
        (writePos_[static_cast<std::size_t>(idx)] + 1) & bufferMask_;
    // Parabolic (1-cos) main LFO + the incommensurate slow voice so L and R
    // (which already differ via the Offset rotation) never lock.
    const float lfo = (lfoValue(1, base) + 0.5f * lfoValue(1, slowPh)) * lfoAmp_;
    float d = centreSmooth_[1] + excursion_[1] * lfo;
    d = std::max(0.0f, std::min(maxDelay, d));
    float y = applyBloom(idx, readLagrange(idx, d));
    y = wetHpf_[static_cast<std::size_t>(ch)].processSample(y);  // keep lows dry
    return y;
  };

  for (int i = 0; i < n; ++i) {
    centreSmooth_[1] += centreAlpha_ * (centreTarget_[1] - centreSmooth_[1]);
    advancePhase(lfoPhase_[0], lfoInc_[0]);
    advancePhase(lfoPhase_[3], lfoInc_[3]);  // incommensurate slow voice
    const float slowPh = lfoPhase_[3] + 0.25f;
    outL[i] = tap(0, 0, inL[i], lfoPhase_[0], slowPh);
    outR[i] = tap(1, 1, inR[i], rotPhase(lfoPhase_[0]), slowPh);
  }
}

//--------------------------------------------------------------------------
// Mode 2: Deep -- cascaded two-stage series delay, rounded-triangle LFO,
//          damped feedback in the loop.
//--------------------------------------------------------------------------
void StudioChorus::processDeep(const float* inL, const float* inR, float* outL,
                               float* outR, int n) {
  const float maxDelay = static_cast<float>(maxDelaySamples_);
  const float fb = deepFeedback_;

  // One stage: write HP'd `x` to s1, read r1; feed (r1 + damped loop feedback)
  // to s2, read the output. LFOs: s1 = lfoPhase_[0], s2 = lfoPhase_[1].
  // The feedback source is deepFbMem_ (the previous sample's output, kept on
  // the object): a block-local `(i > 0)` gate used to cut the recirculated
  // signal at every process() boundary, and the step was read back d2 samples
  // later as a discontinuity -- the reported Deep noise.
  auto stage = [&](int s1, int s2, int ch, float x) -> float {
    const float sx = hpf_[static_cast<std::size_t>(ch)].processSample(x) * inputGain_;
    ring_[static_cast<std::size_t>(s1)][static_cast<std::size_t>(writePos_[static_cast<std::size_t>(s1)])] = sx;
    writePos_[static_cast<std::size_t>(s1)] =
        (writePos_[static_cast<std::size_t>(s1)] + 1) & bufferMask_;
    const float ph1 = (ch == 0) ? lfoPhase_[0] : rotPhase(lfoPhase_[0]);
    float d1 = centreSmooth_[2] + excursion_[2] * lfoValue(2, ph1);
    d1 = std::max(0.0f, std::min(maxDelay, d1));
    const float r1 = readLagrange(s1, d1);

    ring_[static_cast<std::size_t>(s2)][static_cast<std::size_t>(writePos_[static_cast<std::size_t>(s2)])] =
        r1 + fb * deepFbMem_[static_cast<std::size_t>(ch)];
    writePos_[static_cast<std::size_t>(s2)] =
        (writePos_[static_cast<std::size_t>(s2)] + 1) & bufferMask_;
    const float ph2 = (ch == 0) ? lfoPhase_[1] : rotPhase(lfoPhase_[1]);
    float d2 = centreSmooth_[2] + excursion_[2] * lfoValue(2, ph2);
    d2 = std::max(0.0f, std::min(maxDelay, d2));
    float y = applyBloom(s2, readLagrange(s2, d2));
    y = wetHpf_[static_cast<std::size_t>(ch)].processSample(y);  // low-cut the wet
    deepFbMem_[static_cast<std::size_t>(ch)] = y;  // next sample's feedback input
    return y;
  };

  for (int i = 0; i < n; ++i) {
    centreSmooth_[2] += centreAlpha_ * (centreTarget_[2] - centreSmooth_[2]);
    advancePhase(lfoPhase_[0], lfoInc_[0]);
    advancePhase(lfoPhase_[1], lfoInc_[1]);
    outL[i] = stage(0, 2, 0, inL[i]);
    outR[i] = stage(1, 3, 1, inR[i]);
  }
}

//--------------------------------------------------------------------------
// Mode 3: Vintage -- BBD: asymmetric warble LFO, pre-HP + dark post-LP,
//          tanh soft-sat + slow companding VCA in the loop, plus the ported
//          BBD character laws: S&H grain (the read is sample-and-held between
//          ~8 kHz clock ticks, blended held<->interpolated by Color), a
//          -54 dB-class clock-noise floor (Color-scaled), and the fc-propto-
//          1/T post-LP coupling (applied in setParams).
//--------------------------------------------------------------------------
void StudioChorus::processVintage(const float* inL, const float* inR, float* outL,
                                  float* outR, int n) {
  const float maxDelay = static_cast<float>(maxDelaySamples_);
  const float satDen = std::tanh(vinSatDrive_);
  const float grain = vinGrain_;

  auto tap = [&](int idx, int ch, float x, float base) -> float {
    const float s = hpf_[static_cast<std::size_t>(ch)].processSample(x) * inputGain_;  // pre-delay HP
    ring_[static_cast<std::size_t>(idx)][static_cast<std::size_t>(writePos_[static_cast<std::size_t>(idx)])] = s;
    writePos_[static_cast<std::size_t>(idx)] =
        (writePos_[static_cast<std::size_t>(idx)] + 1) & bufferMask_;
    const float lfo = lfoValue(3, base) * lfoAmp_;
    float d = centreSmooth_[3] + excursion_[3] * lfo;
    d = std::max(0.0f, std::min(maxDelay, d));
    float y = readLagrange(idx, d);

    // S&H grain (the PRIMARY BBD character): the original read only updates on
    // clock ticks, so between ticks the output is HELD. Latch the read on each
    // tick and blend held <-> live-interpolated by grain (Color).
    auto& holdVal = vinHoldVal_[static_cast<std::size_t>(ch)];
    auto& holdCnt = vinHoldCnt_[static_cast<std::size_t>(ch)];
    if (--holdCnt <= 0) {
      holdCnt = vinClockDiv_;
      holdVal = y;
    }
    y = grain * holdVal + (1.0f - grain) * y;

    // Clock/charge noise floor: uniform, ~2e-3 amplitude at Color 1 (-54 dB
    // class), added before the post-LP so it takes the BBD bandwidth like the
    // real floor does.
    if (vinNoiseAmt_ > 0.0f) {
      vinRnd_ ^= vinRnd_ << 13;
      vinRnd_ ^= vinRnd_ >> 17;
      vinRnd_ ^= vinRnd_ << 5;
      const float u = static_cast<float>(vinRnd_ >> 8) * (1.0f / 16777216.0f);  // 0..1
      y += vinNoiseAmt_ * (u - 0.5f);
    }

    // Analog dirt: tanh soft-saturation (Color), then dark post-delay LP (Tone
    // x fc-1/T coupling, coefficients in setParams).
    y = std::tanh(y * vinSatDrive_) / satDen;
    y = vinLpV_[static_cast<std::size_t>(ch)].processSample(y);

    // Slow companding VCA: an envelope follower ducks the level (BBD pump).
    float& vcaMem = bloomMem_[static_cast<std::size_t>(idx)];
    const float env = std::abs(y);
    vcaMem += vinVcaCoef_ * (env - vcaMem);
    y *= vinVcaLevel_ * (1.0f - 0.25f * std::min(1.0f, vcaMem * 4.0f));
    y = wetHpf_[static_cast<std::size_t>(ch)].processSample(y);  // low-cut the wet
    return y;
  };

  for (int i = 0; i < n; ++i) {
    centreSmooth_[3] += centreAlpha_ * (centreTarget_[3] - centreSmooth_[3]);
    advancePhase(lfoPhase_[0], lfoInc_[0]);
    outL[i] = tap(0, 0, inL[i], lfoPhase_[0]);
    outR[i] = tap(1, 1, inR[i], rotPhase(lfoPhase_[0]));
  }
}

//--------------------------------------------------------------------------
// Mode 4: Wide -- quadrature 4-tap cross-mix, mono-safe (L-R cancels).
//   mid  = (tap0 + tap2)/2  (phases 0/180, complementary -> stable centre)
//   side = (tap1 + tap3)/2  (90/270, rotated against mid by Offset)
//   L = mid + side, R = mid - side  =>  L+R = 2*mid (no comb, sums to mono).
//   The /2 on each pair keeps the tap sums inside the 1.0 wet bound at max
//   modulation (the un-normalized sums peaked at 1.63).
//   The rings ride the MID SOURCE 0.5*(L+R) (one HP'd copy per sample feeds
//   all 4 rings), so a stereo source keeps its right-channel content in the
//   wet while mono stays mono (the old kernel discarded inR entirely).
//   The Offset knob rotates the side-tap quadrature pair against the mid pair
//   (0..180 deg): 0 = the shipped quadrature spread; larger values swing the
//   side taps' phase -- a live spread control.
//   Write + read are INTERLEAVED per sample: the shared readLagrange anchors
//   to the current write position, so pre-writing the block and reading after
//   it anchored every tap to the block END -- the output replayed a slice near
//   the block end and jumped n samples at every block boundary (the reported
//   Wide noise). One HP'd copy per sample feeds all 4 rings: filtering once
//   per ring advanced the filter state 4x per sample and gave the quadrature
//   taps four DIFFERENT signals.
//--------------------------------------------------------------------------
void StudioChorus::processWide(const float* inL, const float* inR, float* outL,
                               float* outR, int n) {
  const float maxDelay = static_cast<float>(maxDelaySamples_);

  auto rd = [&](int idx, float ph) {
    float d = centreSmooth_[4] + excursion_[4] * lfoValue(0, ph);
    d = std::max(0.0f, std::min(maxDelay, d));
    return applyBloom(idx, readLagrange(idx, d));
  };

  // Drive all 4 taps from the MID source 0.5*(L+R): each channel keeps its own
  // input HP; one mid copy per sample feeds all 4 rings (mono-safe: identical
  // L/R gives the same mid as the old left-only kernel).
  for (int i = 0; i < n; ++i) {
    centreSmooth_[4] += centreAlpha_ * (centreTarget_[4] - centreSmooth_[4]);
    advancePhase(lfoPhase_[0], lfoInc_[0]);

    const float x =
        0.5f * (hpf_[0].processSample(inL[i]) + hpf_[1].processSample(inR[i])) *
        inputGain_;
    for (int idx = 0; idx < 4; ++idx) {
      ring_[static_cast<std::size_t>(idx)]
           [static_cast<std::size_t>(writePos_[static_cast<std::size_t>(idx)])] = x;
      writePos_[static_cast<std::size_t>(idx)] =
          (writePos_[static_cast<std::size_t>(idx)] + 1) & bufferMask_;
    }

    float ph0 = lfoPhase_[0];
    float ph1 = ph0 + 0.25f + offsetNorm_; ph1 -= std::floor(ph1);
    float ph2 = ph0 + 0.50f; ph2 -= std::floor(ph2);
    float ph3 = ph0 + 0.75f + offsetNorm_; ph3 -= std::floor(ph3);

    const float a = rd(0, ph0);  // phase 0
    const float b = rd(2, ph2);  // phase 180
    const float c = rd(1, ph1);  // phase 90 + Offset rotation
    const float e = rd(3, ph3);  // phase 270 + Offset rotation

    const float mid = 0.5f * (a + b);   // complementary -> stable centre
    const float side = 0.5f * (c + e);  // quadrature -> wide, cancels in mono
    outL[i] = wetHpf_[0].processSample(mid + side);   // low-cut the wet
    outR[i] = wetHpf_[1].processSample(mid - side);   // low-cut the wet
  }
}

//--------------------------------------------------------------------------
// Mode 5: Ensemble -- 3-voice tri-chorus per channel + decorrelated vibrato.
//   L voices on rings 0/1/2, R voices on rings 3/4/5; each voice rides its OWN
//   LFO (ensVoiceInc_, sqrt-2-spaced incommensurate rates -> the voices never
//   phase-lock). Light LP tames the 3-voice sum.
//   Voice spread (improvement wave P4, re-tuned wave scg2 for the reported
//   "flangy vibrato"): a FIXED golden-ratio centre stagger s*{-phi,0,+1},
//   s = 1.2 ms (the old EQUAL +-1.5 ms stagger formed a periodic 667 Hz comb =
//   flanger colouration), fixed asymmetric weights (0.40/0.35/0.25, sum = 1),
//   per-voice excursion scaled by lfoAmp_ (house 0-5 ms law; the raw +-6.7 ms
//   at the preset was per-voice vibrato), and a golden-ratio phase offset per
//   vibrato tap (a coherent shared vibrato wobbles all voices together = pitch
//   modulation; decorrelated taps smear). Slight L/R tilt via rotPhase voice
//   phases. The sqrt-2 voice-rate law is untouched (regression-pinned).
//--------------------------------------------------------------------------
void StudioChorus::processEnsemble(const float* inL, const float* inR, float* outL,
                                   float* outR, int n) {
  const float maxDelay = static_cast<float>(maxDelaySamples_);
  // Golden-ratio voice stagger: offsets s*{-phi, 0, +1}, s = 1.2 ms ->
  // {-1.94, 0, +1.2} ms. The pairwise separations (1.2 / 1.94 / 3.14 ms) are
  // mutually incommensurate, so the 3-tap comb pattern is quasi-aperiodic;
  // the asymmetric weights lift the notches (equal weights null completely at
  // the tooth frequencies).
  const float staggerMs = 0.0012f * static_cast<float>(sampleRate_);
  constexpr float kStaggerOff[3] = {-1.6180339887f, 0.0f, 1.0f};
  constexpr float kVoiceW[3] = {0.40f, 0.35f, 0.25f};

  // One channel: 3 parallel taps, each on its own voice LFO (lfoPhase_[v]),
  // weighted and summed, plus the per-tap decorrelated vibrato.
  auto channel = [&](int base, int ch, float x) -> float {
    const float s = hpf_[static_cast<std::size_t>(ch)].processSample(x) * inputGain_;
    float sum = 0.0f;
    for (int v = 0; v < 3; ++v) {
      const int idx = base + v;  // L:0,1,2  R:3,4,5
      ring_[static_cast<std::size_t>(idx)][static_cast<std::size_t>(writePos_[static_cast<std::size_t>(idx)])] = s;
      writePos_[static_cast<std::size_t>(idx)] =
          (writePos_[static_cast<std::size_t>(idx)] + 1) & bufferMask_;
      float ph = lfoPhase_[static_cast<std::size_t>(v)];  // independent per voice
      if (ch != 0)
        ph = rotPhase(ph);
      // Per-tap vibrato phase (golden-ratio-offset across the 6 taps): the
      // vibrato smears instead of wobbling every voice in phase.
      const float vibV =
          std::sin(kTwoPi *
                   (vibPhase_ + static_cast<float>(base + v) * 0.6180339887f)) *
          vibDepth_;
      // House chorus law: the per-voice excursion scales with lfoAmp_ (net
      // 0-5 ms); the old RAW swing was per-voice vibrato (beta ~ 18 at 440 Hz).
      float d = centreSmooth_[5] + kStaggerOff[v] * staggerMs +
                excursion_[5] * lfoValue(0, ph) * lfoAmp_ + vibV;
      d = std::max(0.0f, std::min(maxDelay, d));
      sum += kVoiceW[v] * readLagrange(idx, d);
    }
    float y = applyBloom(base, sum);  // weights sum to 1 + light bloom
    y = wetHpf_[static_cast<std::size_t>(ch)].processSample(y);  // low-cut the wet
    return y;
  };

  for (int i = 0; i < n; ++i) {
    centreSmooth_[5] += centreAlpha_ * (centreTarget_[5] - centreSmooth_[5]);
    advancePhase(lfoPhase_[0], ensVoiceInc_[0]);
    advancePhase(lfoPhase_[1], ensVoiceInc_[1]);
    advancePhase(lfoPhase_[2], ensVoiceInc_[2]);
    advancePhase(vibPhase_, vibInc_);
    outL[i] = channel(0, 0, inL[i]);
    outR[i] = channel(3, 1, inR[i]);
  }
}

//--------------------------------------------------------------------------
// Mode 6: Organic -- non-cyclic random-walk chorus.
//   Per channel: 2 SLOW band-limited random walks over one shared pre-allocated
//   uniform table at incommensurate (golden-ratio-spaced) speeds + 1 fast jitter
//   walk scaled by Color (HF tape-flutter micro-jitter). The pair sum never
//   locks into a cycle, so sustained chords never reveal a repeating pattern.
//   Rate = wander/slew speed, Depth = excursion, Offset = smoothed right-channel
//   table-index lead (decorrelates the L/R walks).
//--------------------------------------------------------------------------
void StudioChorus::processOrganic(const float* inL, const float* inR, float* outL,
                                  float* outR, int n) {
  const float maxDelay = static_cast<float>(maxDelaySamples_);
  constexpr float kTableF = static_cast<float>(kOrganicTableSize);
  constexpr int kTableMask = kOrganicTableSize - 1;
  const float invTable = 1.0f / kTableF;

  // Advance one walk slot by its step, wrap the position, read the table with
  // linear interpolation at `lead` entries ahead (Offset decorrelation), then
  // slew-limit with a one-pole. Slots 2 and 5 are the fast jitter walks.
  auto walk = [&](int slot, float lead) -> float {
    auto& pos = organicPos_[static_cast<std::size_t>(slot)];
    auto& val = organicVal_[static_cast<std::size_t>(slot)];
    pos += organicStep_[static_cast<std::size_t>(slot)];
    pos -= kTableF * std::floor(pos * invTable);  // wrap to [0, tableSize)
    float rp = pos + lead;
    rp -= kTableF * std::floor(rp * invTable);
    const int i0 = static_cast<int>(rp);
    const float fr = rp - static_cast<float>(i0);
    const float v = organicTable_[static_cast<std::size_t>(i0)] * (1.0f - fr) +
                    organicTable_[static_cast<std::size_t>((i0 + 1) & kTableMask)] * fr;
    const float alpha = (slot % 3 == 2) ? organicSlewFast_ : organicSlewSlow_;
    val += alpha * (v - val);
    return val;
  };

  auto tap = [&](int idx, int ch, float x, float mod) -> float {
    const float s = hpf_[static_cast<std::size_t>(ch)].processSample(x) * inputGain_;
    ring_[static_cast<std::size_t>(idx)][static_cast<std::size_t>(writePos_[static_cast<std::size_t>(idx)])] = s;
    writePos_[static_cast<std::size_t>(idx)] =
        (writePos_[static_cast<std::size_t>(idx)] + 1) & bufferMask_;
    float d = centreSmooth_[6] + excursion_[6] * mod;
    d = std::max(0.0f, std::min(maxDelay, d));
    float y = applyBloom(idx, readLagrange(idx, d));
    y = wetHpf_[static_cast<std::size_t>(ch)].processSample(y);  // low-cut the wet
    return y;
  };

  for (int i = 0; i < n; ++i) {
    centreSmooth_[6] += centreAlpha_ * (centreTarget_[6] - centreSmooth_[6]);
    organicOffShift_ += organicOffAlpha_ * (organicOffTarget_ - organicOffShift_);

    // L: walks 0/1/2 straight; R: walks 3/4/5 read `organicOffShift_` entries
    // ahead so the two channels' wander never correlates.
    const float mA = walk(0, 0.0f);
    const float mB = walk(1, 0.0f);
    const float mJ = walk(2, 0.0f);
    organicMod_[0] = 0.6f * mA + 0.4f * mB + organicJitAmp_ * mJ;
    const float rA = walk(3, organicOffShift_);
    const float rB = walk(4, organicOffShift_);
    const float rJ = walk(5, organicOffShift_);
    organicMod_[1] = 0.6f * rA + 0.4f * rB + organicJitAmp_ * rJ;

    outL[i] = tap(0, 0, inL[i], organicMod_[0]);
    outR[i] = tap(1, 1, inR[i], organicMod_[1]);
  }
}

//--------------------------------------------------------------------------
// Mode 7: Rotary -- dual-band rotary speaker.
//   LR2-style crossover (Tone shifts it 400..1600 Hz) splits the signal:
//   HIGH "horn" ring gets a fast quadrature (0/90 deg) Doppler delay mod plus
//   an AM tremolo that scales with the smoothed horn-band level (rotary
//   directivity proxy, up to ~0.5 deep on a hot band) and a Color brightness
//   tilt; LOW "drum" ring gets a slower COUNTER-rotating LFO (negative
//   increment) plus tanh warmth (Color).
//   Rate scales BOTH rotor speeds; the increments run through a ~0.7 s
//   one-pole INERTIA (rot*IncRun_) so a Rate move glides (spin-up/down) instead
//   of stepping -- phase-continuous by construction. Offset decorrelates the
//   drum L/R phases.
//--------------------------------------------------------------------------
void StudioChorus::processRotary(const float* inL, const float* inR, float* outL,
                                 float* outR, int n) {
  const float maxDelay = static_cast<float>(maxDelaySamples_);
  const float satDen = std::tanh(rotSatDrive_);
  // ~50 ms horn-band level follower -> the AM-depth scaling coefficient.
  const float lvlCoef = 1.0f - std::exp(-1.0 / (0.05f * static_cast<float>(sampleRate_)));

  for (int i = 0; i < n; ++i) {
    centreSmooth_[7] += centreAlpha_ * (centreTarget_[7] - centreSmooth_[7]);
    // Rotor inertia: glide the running increments toward the Rate targets.
    rotHornIncRun_ += rotInertiaCoef_ * (rotHornInc_ - rotHornIncRun_);
    rotDrumIncRun_ += rotInertiaCoef_ * (rotDrumInc_ - rotDrumIncRun_);
    rotTremIncRun_ += rotInertiaCoef_ * (rotTremInc_ - rotTremIncRun_);
    advancePhase(lfoPhase_[0], rotHornIncRun_);   // fast horn rotor
    advancePhase(lfoPhase_[1], rotDrumIncRun_);   // slow counter-rotating drum
    advancePhase(lfoPhase_[2], rotTremIncRun_);   // horn AM tremolo
    const float tremPh = lfoValue(0, lfoPhase_[2]);

    for (int ch = 0; ch < 2; ++ch) {
      const float x =
          hpf_[static_cast<std::size_t>(ch)].processSample(ch == 0 ? inL[i] : inR[i]) *
          inputGain_;
      const float lo = xoverLp_[static_cast<std::size_t>(ch)].processSample(x);  // drum
      const float hi = xoverHp_[static_cast<std::size_t>(ch)].processSample(x);  // horn

      // --- HIGH horn: rings 0 (L) / 1 (R), quadrature Doppler + AM + tilt.
      const int hIdx = ch;
      ring_[static_cast<std::size_t>(hIdx)][static_cast<std::size_t>(writePos_[static_cast<std::size_t>(hIdx)])] = hi;
      writePos_[static_cast<std::size_t>(hIdx)] =
          (writePos_[static_cast<std::size_t>(hIdx)] + 1) & bufferMask_;
      float phH = lfoPhase_[0];
      if (ch == 1) {  // +90 degrees: the two horn rotors read in quadrature
        phH += 0.25f;
        phH -= std::floor(phH);
      }
      float dH = centreSmooth_[7] + rotExcH_ * lfoValue(0, phH);
      dH = std::max(0.0f, std::min(maxDelay, dH));
      float yH = readLagrange(hIdx, dH);
      // Brightness tilt (Color): add a differentiated HF component.
      float& tiltMem = rotBrightLp_[static_cast<std::size_t>(ch)];
      tiltMem = rotBrightCoef_ * tiltMem + (1.0f - rotBrightCoef_) * yH;
      // AM depth scales with the smoothed horn-band level (directivity proxy):
      // hot band -> deeper tremolo (up to ~0.5), quiet band -> near the base.
      auto& lvl = rotHornLevel_[static_cast<std::size_t>(ch)];
      lvl += lvlCoef * (std::abs(yH) - lvl);
      const float amDepth =
          juce::jmin(0.5f, rotAmDepth_ + rotAmLevelCoef_ * lvl);
      const float trem = 1.0f - amDepth * (0.5f - 0.5f * tremPh);
      yH = (yH + rotBrightAmt_ * (yH - tiltMem)) * trem;

      // --- LOW drum: rings 2 (L) / 3 (R), counter-spinning LFO + tanh warmth.
      const int dIdx = 2 + ch;
      ring_[static_cast<std::size_t>(dIdx)][static_cast<std::size_t>(writePos_[static_cast<std::size_t>(dIdx)])] = lo;
      writePos_[static_cast<std::size_t>(dIdx)] =
          (writePos_[static_cast<std::size_t>(dIdx)] + 1) & bufferMask_;
      float phD = lfoPhase_[1];
      if (ch == 1) {  // Offset decorrelates the drum L/R rotors
        phD += offsetNorm_;
        phD -= std::floor(phD);
      }
      float dD = centreSmooth_[7] + rotExcD_ * lfoValue(0, phD);
      dD = std::max(0.0f, std::min(maxDelay, dD));
      float yD = readLagrange(dIdx, dD);
      yD = std::tanh(yD * rotSatDrive_) / satDen;  // warmth (Color)

      float y = yH + yD;
      y = wetHpf_[static_cast<std::size_t>(ch)].processSample(y);  // low-cut the wet
      (ch == 0 ? outL : outR)[static_cast<std::size_t>(i)] = y;
    }
  }
}

//--------------------------------------------------------------------------
// Mode 8: Shimmer -- chorus tap + dual-speed pitch shifter (+12) with a
//   Color-gated +7 fifth, feeding a DAMPED feedback loop.
//   Each reader's delay spans one FULL ring revolution (psR_ = bufferSize_),
//   falling 1 sample per sample (2x read speed -> +12 semitones) or 0.5
//   (1.5x -> +7): the sweep wrap is exactly one revolution, so the circular
//   read position never jumps (no zipper, and the doubling is real -- a short
//   sweep would jump the read position back by its range and cancel it).
//   Feedback = damped one-pole (4 kHz) of the final wet, gain 0.15..0.6
//   (< 1) -> unconditionally stable; the loop rides bloom (Color) + wetHpf
//   (Hpf) per the topology.
//--------------------------------------------------------------------------
void StudioChorus::processShimmer(const float* inL, const float* inR, float* outL,
                                  float* outR, int n) {
  const float maxDelay = static_cast<float>(maxDelaySamples_);

  // One reader over ring `idx` at phase `ph` in [0,1): the delay spans a FULL
  // ring revolution (psR_ = bufferSize_), so the wrap is circularly continuous
  // and no crossfade is needed to mask a jump. psDmin_ keeps the Lagrange-5
  // stencil behind the write head for every phase.
  auto psRead = [&](int idx, float ph) -> float {
    return readLagrange(idx, psDmin_ + (1.0f - ph) * psR_);
  };

  for (int i = 0; i < n; ++i) {
    centreSmooth_[8] += centreAlpha_ * (centreTarget_[8] - centreSmooth_[8]);
    advancePhase(lfoPhase_[0], lfoInc_[0]);
    advancePhase(psPhO_[0], psPhIncO_);
    advancePhase(psPhO_[1], psPhIncO_);
    advancePhase(psPhF_[0], psPhIncF_);
    advancePhase(psPhF_[1], psPhIncF_);

    for (int ch = 0; ch < 2; ++ch) {
      const float s =
          hpf_[static_cast<std::size_t>(ch)].processSample(ch == 0 ? inL[i] : inR[i]) *
          inputGain_;
      // Damped shimmer feedback rides into the ring write (gain < 1 -> stable).
      const float fb = shFbAmt_ * shFbMem_[static_cast<std::size_t>(ch)];
      ring_[static_cast<std::size_t>(ch)][static_cast<std::size_t>(writePos_[static_cast<std::size_t>(ch)])] = s + fb;
      writePos_[static_cast<std::size_t>(ch)] =
          (writePos_[static_cast<std::size_t>(ch)] + 1) & bufferMask_;

      // Chorus tap (Standard-like modulated sin read of the same ring).
      const float phC = (ch == 0) ? lfoPhase_[0] : rotPhase(lfoPhase_[0]);
      float dC = centreSmooth_[8] + excursion_[8] * lfoValue(0, phC) * lfoAmp_;
      dC = std::max(0.0f, std::min(maxDelay, dC));
      const float yC = readLagrange(ch, dC);

      // Pitch-shifted shimmer: octave (+12) + Color-gated fifth (+7); Tone LP
      // tames the sparkle.
      const float oct = psRead(ch, psPhO_[static_cast<std::size_t>(ch)]);
      const float fif = psRead(ch, psPhF_[static_cast<std::size_t>(ch)]);
      float mix = (1.0f - shFifthAmt_) * oct + shFifthAmt_ * fif;
      mix = vinLp_[static_cast<std::size_t>(ch)].processSample(mix);

      // Chorus tap rides +1.1 dB over the octave mix (wave scg2 rebalance:
      // the preset's chorus movement was inaudible under the shimmer -- the
      // preset Rate now runs the tap at 0.654 Hz instead of 0.067 Hz).
      float y = applyBloom(ch, 0.85f * yC + shLevel_ * mix);
      y = wetHpf_[static_cast<std::size_t>(ch)].processSample(y);  // low-cut the wet
      // Feedback memory: damped copy of the final wet (loop through bloom+HP).
      auto& fbMem = shFbMem_[static_cast<std::size_t>(ch)];
      fbMem = shFbLpCoef_ * fbMem + (1.0f - shFbLpCoef_) * y;

      (ch == 0 ? outL : outR)[static_cast<std::size_t>(i)] = y;
    }
  }
}

//--------------------------------------------------------------------------
// Mode 9: Throaty -- through-zero comb flanger with bipolar resonant feedback.
//   The wet tap delay sweeps to ~0 (the exponential-sine (cubic-warped) sweep
//   centre goes below the fixed dry compensation at low Delay) -> jet-flanger
//   comb. A fixed offset folded into centreTarget_[9] keeps the read delay >=
//   4 samples behind the write head at EVERY Delay/Depth, so the sweep needs
//   NO sign inversion -- the old polarity flip at each zero crossing jumped the
//   wet by 2x the signal twice per LFO cycle (the reported clicking). The comb
//   character survives: the notch still sweeps through ~0 delay against the
//   fixed dry compensation. Feedback is BIPOLAR: Color 0.5 = zero, < 0.5
//   negative (hollow phase cancellation), > 0.5 positive (jet resonance).
//   STABILITY: the loop recirculates through TWO read paths (0.8*yDry +
//   yWet), so the effective loop gain is up to 1.8*|throFb|; throFb_ is capped
//   at |0.45| by the (Color-0.5)*0.9 law (effective gain <= 0.81 < 1) and
//   throFbMem_ is clamped to +/-4 here, so no Color can diverge or NaN-brick.
//--------------------------------------------------------------------------
void StudioChorus::processThroaty(const float* inL, const float* inR, float* outL,
                                  float* outR, int n) {
  const float maxDelay = static_cast<float>(maxDelaySamples_);

  auto tap = [&](int idx, int ch, float x, float ph) -> float {
    const float s = hpf_[static_cast<std::size_t>(ch)].processSample(x) * inputGain_;
    // Bipolar damped feedback into the ring write. The memory is clamped to
    // +/-4 PRE-USE (and re-clamped after the update below): with the two
    // recirculation taps the raw loop can otherwise stack up faster than the
    // 5 kHz one-pole damps it, and an unclamped throFbMem_ used to reach NaN
    // (which the output guard turned into a permanently silent mode).
    auto& fbMem = throFbMem_[static_cast<std::size_t>(ch)];
    const float fbClamped = std::isfinite(fbMem) ? juce::jlimit(-4.0f, 4.0f, fbMem) : 0.0f;
    fbMem = fbClamped;
    const float fb = throFb_ * fbClamped;
    ring_[static_cast<std::size_t>(idx)][static_cast<std::size_t>(writePos_[static_cast<std::size_t>(idx)])] = s + fb;
    writePos_[static_cast<std::size_t>(idx)] =
        (writePos_[static_cast<std::size_t>(idx)] + 1) & bufferMask_;

    // Modulated wet delay: always positive and >= 4 samples behind the write
    // head (the Lagrange-5 stencil i0-2..i0+3 then stays clear of unwritten
    // positions); the folded-in centre offset guarantees the floor is reached
    // only by the defensive clamp, never by a sign flip.
    float w = centreSmooth_[9] + excursion_[9] * lfoValue(4, ph) * lfoAmp_;
    w = std::max(4.0f, std::min(maxDelay, w));
    const float yWet = readLagrange(idx, w);
    const float yDry = readLagrange(idx, throComp_);  // fixed dry compensation
    float y = 0.8f * yDry + yWet;

    // Damped feedback memory from the pre-bloom sum, clamped to +/-4.
    fbMem = throLpCoef_ * fbMem + (1.0f - throLpCoef_) * y;
    fbMem = std::isfinite(fbMem) ? juce::jlimit(-4.0f, 4.0f, fbMem) : 0.0f;

    y = applyBloom(idx, y);
    y = wetHpf_[static_cast<std::size_t>(ch)].processSample(y);  // low-cut the wet
    return y;
  };

  for (int i = 0; i < n; ++i) {
    centreSmooth_[9] += centreAlpha_ * (centreTarget_[9] - centreSmooth_[9]);
    advancePhase(lfoPhase_[0], lfoInc_[0]);
    outL[i] = tap(0, 0, inL[i], lfoPhase_[0]);
    outR[i] = tap(1, 1, inR[i], rotPhase(lfoPhase_[0]));
  }
}

//==============================================================================
float StudioChorus::readLagrange(int idx, float delaySamples) const {
  const float* buf = ring_[static_cast<std::size_t>(idx)].data();
  const int writePos = writePos_[static_cast<std::size_t>(idx)];

  // Read position: `delaySamples` behind the current write position.
  float readPos = static_cast<float>(writePos) - delaySamples;
  while (readPos < 0.0f)
    readPos += static_cast<float>(bufferSize_);
  // NaN guard: static_cast<int>(NaN) is undefined behaviour in C++.
  if (!(readPos >= 0.0f))
    readPos = 0.0f;

  const int i0 = static_cast<int>(readPos);
  const float u = readPos - static_cast<float>(i0);  // fractional part in [0,1)

  // 6 taps for 5th-order Lagrange: x[-2]..x[+3] relative to i0.
  const int idx2[6] = {(i0 - 2) & bufferMask_, (i0 - 1) & bufferMask_,
                       i0 & bufferMask_,       (i0 + 1) & bufferMask_,
                       (i0 + 2) & bufferMask_, (i0 + 3) & bufferMask_};
  float s[6];
  for (int k = 0; k < 6; ++k)
    s[k] = buf[static_cast<std::size_t>(idx2[k])];

  float result = 0.0f;
  for (int k = 0; k < 6; ++k) {
    float weight = 1.0f;
    const float xi = static_cast<float>(k - 2);  // node position
    for (int j = 0; j < 6; ++j) {
      if (k == j)
        continue;
      const float xj = static_cast<float>(j - 2);
      weight *= (u - xj) / (xi - xj);
    }
    result += weight * s[k];
  }
  return result;
}

float StudioChorus::lfoValue(int shape, float phase) {
  // phase in [0,1); return a value in roughly [-1,1].
  const double a = kTwoPi * phase;
  switch (shape) {
    case 1: {  // parabolic (1 - cos): rounded, flat bottom
      const float v = 1.0f - static_cast<float>(std::cos(a));  // 0..2
      return v - 1.0f;  // -> [-1,1]
    }
    case 2: {  // rounded triangle: triangle softened with a same-period sine
      const float t = 1.0f - 4.0f * std::fabs(phase - 0.5f);  // triangle in [-1,1]
      return 0.6f * t + 0.4f * static_cast<float>(std::sin(a));
    }
    case 3: {  // asymmetric (non-50% duty) "warble": slow rise, fast fall
      float t;
      if (phase < 0.7f)
        t = phase / 0.7f;
      else
        t = 1.0f - (phase - 0.7f) / 0.3f;  // 0..1
      return 2.0f * t - 1.0f;  // -> [-1,1]
    }
    case 4: {  // exponential sine (Throaty): cubic-warp the sine so the sweep
               // accelerates through the centre (jet-flanger character).
      const float v = static_cast<float>(std::sin(a));
      return v * v * v;
    }
    default:  // 0 = sine
      return static_cast<float>(std::sin(a));
  }
}

const char* StudioChorus::modeName(int m) {
  switch (juce::jlimit(0, kNumModes - 1, m)) {
    case 0: return "Standard";
    case 1: return "Subtle";
    case 2: return "Deep";
    case 3: return "Vintage";
    case 4: return "Wide";
    case 5: return "Ensemble";
    case 6: return "Flutter";
    case 7: return "Rotary";
    case 8: return "Shimmer";
    default: return "Throaty";
  }
}

StudioChorus::Params StudioChorus::presetForMode(int m) {
  // [Rate, Depth, Offset, Width, Color, Tone, Input, Output, Pan, Delay, Hpf]
  // Delay maps to the mode's natural base (2*17.5^u ms): Standard/Vintage/
  // Ensemble 8 ms -> 0.5, Subtle 2 ms -> 0.0, Deep 12 ms -> 0.63, Wide 10 ms
  // -> 0.56, Organic/Rotary ~8.2 ms -> 0.48, Shimmer ~7.4 ms -> 0.45, Throaty
  // ~2.7 ms -> 0.10 (low base = tight through-zero flange). Hpf = 0.0 (20 Hz)
  // = bypass for every mode (no behaviour change).
  // Output rows are LOUDNESS-EQUALISED (improvement wave P6): the 8 ms mode
  // crossfade hides clicks but not the old 17x preset RMS spread (0.033 ->
  // 0.271); each row trims toward the family geometric mean (~0.094 on the
  // 440 Hz stereo probe) so mode switches land within ~3 dB of each other.
  static const double kPresets[kNumModes][11] = {
      // Standard re-seed (improvement wave P7, ears-gated, flagged): Rate
      // 0.30 -> 0.57 (~0.098 Hz drift -> ~0.75 Hz, the classic chorus-rate
      // centering) and Output 0.60 (P6 loudness equalisation).
      {0.57, 0.50, 0.50, 0.70, 0.50, 0.50, 0.50, 0.60, 0.50, 0.50, 0.0}, // 0 Standard
      {0.18, 0.22, 0.50, 0.60, 0.55, 0.55, 0.50, 1.00, 0.50, 0.00, 0.0}, // 1 Subtle
      {0.10, 0.85, 0.50, 0.75, 0.40, 0.45, 0.50, 0.35, 0.50, 0.63, 0.0}, // 2 Deep
      // Vintage re-seed (improvement wave P1): the S&H grain + clock-noise +
      // fc-1/T laws now carry the BBD character, so Color 0.25 -> 0.30 (grain
      // audible but still modest) and Tone 0.30 -> 0.25 (the 1/T coupling
      // darkens long settings; ease the reference cutoff down a step).
      // Wave scg2 re-seed (ear report "the chorus shimmer part sounds too
      // subtle"): Rate 0.35 -> 0.55 -- the preset LFO ran at 0.121 Hz (an 8 s
      // period, glacial drift, not chorus movement); 0.55 = 0.654 Hz puts the
      // movement in the classic chorus zone on top of the deepened 5..14 ms
      // excursion law. IDENTITY CHANGE (movement rate), flagged.
      {0.55, 0.55, 0.55, 0.65, 0.30, 0.25, 0.50, 0.17, 0.50, 0.50, 0.0}, // 3 Vintage
      {0.30, 0.60, 0.90, 1.00, 0.50, 0.50, 0.50, 0.48, 0.50, 0.56, 0.0}, // 4 Wide
      {0.55, 0.45, 0.50, 0.80, 0.60, 0.55, 0.68, 1.00, 0.50, 0.50, 0.0}, // 5 Ensemble
      {0.30, 0.50, 0.50, 0.65, 0.40, 0.50, 0.50, 0.62, 0.50, 0.48, 0.0}, // 6 Organic
      // Rotary re-seed (improvement wave P5): Color 0.55 -> 0.42 softens the
      // drum tanh drive (2.375 -> 2.05; the preset ran h3 at -22 dB, hot for
      // "warmth"). IDENTITY CHANGE (level + saturation), flagged in the report.
      {0.45, 0.40, 0.50, 0.70, 0.42, 0.55, 0.50, 0.49, 0.50, 0.48, 0.0}, // 7 Rotary
      // Wave scg2 re-seed (ear report "doesn't have a strong enough chorus
      // effect"): Rate 0.25 -> 0.55 -- the chorus tap's LFO ran at 0.067 Hz (a
      // 15 s period: tuning drift, not chorus); 0.55 = 0.654 Hz makes the
      // movement audible, and the kernel rebalance (0.85 chorus / 0.45 octave)
      // lifts the chorus layer under the octave. The +12 octave law, the fb
      // gain (0.15..0.6) and the P8 roughness ceiling are untouched.
      // IDENTITY CHANGE (movement rate + tap balance), flagged.
      {0.55, 0.45, 0.50, 0.75, 0.60, 0.35, 0.50, 0.24, 0.50, 0.45, 0.0}, // 8 Shimmer
      {0.35, 0.70, 0.50, 0.60, 0.50, 0.50, 0.50, 0.50, 0.50, 0.10, 0.0}, // 9 Throaty
  };
  const double* p = kPresets[juce::jlimit(0, kNumModes - 1, m)];
  Params out;
  out.studioChorusRate = p[0];
  out.studioChorusDepth = p[1];
  out.studioChorusOffset = p[2];
  out.studioChorusWidth = p[3];
  out.studioChorusColor = p[4];
  out.studioChorusTone = p[5];
  out.studioChorusInput = p[6];
  out.studioChorusOutput = p[7];
  out.studioChorusPan = p[8];
  out.studioChorusDelay = p[9];
  out.studioChorusHpf = p[10];
  return out;
}
