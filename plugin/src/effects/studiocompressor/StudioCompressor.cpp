#include "StudioCompressor.h"
#include "ScModeRanges.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace {

constexpr float clamp01(double v) noexcept
{
  return std::clamp(static_cast<float>(v), 0.0f, 1.0f);
}

constexpr float lerp(float lo, float hi, double t) noexcept
{
  return lo + (hi - lo) * static_cast<float>(t);
}

// Logarithmic sweep: t=0 -> lo, t=1 -> hi, exponential in between.
constexpr float logMap(double t, float lo, float hi) noexcept
{
  const float x = clamp01(t);
  return lo * std::pow(hi / lo, x);
}

constexpr float detent(double t, int positions) noexcept
{
  return static_cast<float>(std::lround(clamp01(t) * positions));
}

// dB -> linear amplitude gain (the per-mode output trim's mapping).
constexpr float dbToLinear(double db) noexcept
{
  return static_cast<float>(std::pow(10.0, db / 20.0));
}

// The shared table's mapping (ScModeRanges.h): stored 0..1 face -> the mode's
// real units, one implementation for every mode/knob. The per-kind arithmetic
// is exactly what setParams hard-coded before the table (clamp01*100 for
// Percent, the unclamped lerp for Linear, the clamping logMap for Log, the
// clamping lround detent for Detent), so the engine sees bit-identical
// values; the faceInverted flag carries OPTO's 1-t additive trio.
float scMap(const scmode::ScParamRange& r, double face) noexcept
{
  switch (r.kind) {
    case scmode::ScMapKind::Percent:
      return clamp01(face) * 100.0f;
    case scmode::ScMapKind::Linear:
      return r.lo + (r.hi - r.lo) * static_cast<float>(face);
    case scmode::ScMapKind::Log:
      return logMap(r.faceInverted ? 1.0 - face : face, r.lo, r.hi);
    case scmode::ScMapKind::Detent:
      return detent(r.faceInverted ? 1.0 - face : face, r.detents);
  }
  return r.lo;
}

} // namespace

// The table is the mapping source of truth for the wrapper AND the UI's
// mode-aware readouts (KnobScale.h); pin its engine-owned endpoints to the
// engine's own constants so neither side can drift away from the DSP (the
// FET attack/release "one law both sides read" pattern, widened to the face).
static_assert(scmode::kScNumModes == StudioCompressor::kNumModes,
              "ScModeRanges row count must match the mode count");
static_assert(scmode::kScModeRanges[2].threshold.lo == studiocomp::vcaLaw::kThresholdMinDb);
static_assert(scmode::kScModeRanges[2].threshold.hi == studiocomp::vcaLaw::kThresholdMaxDb);
static_assert(scmode::kScModeRanges[1].attack.lo == studiocomp::kFetAttackMinMs);
static_assert(scmode::kScModeRanges[1].attack.hi == studiocomp::kFetAttackMaxMs);
static_assert(scmode::kScModeRanges[1].release.lo == studiocomp::kFetReleaseMinMs);
static_assert(scmode::kScModeRanges[1].release.hi == studiocomp::kFetReleaseMaxMs);

namespace {

// The curated per-mode factory presets (StudioCompressor::presetAt/presetForMode).
// Each row: name + the seven 0..1 faces (threshold/ratio/attack/release/makeup/
// knee/drive), voiced in each mode's ScModeRanges domain. Index 0 of every bank
// is the mode selector's push (presetForMode). Faces respect the engine's
// character laws: OPTO's additive trio stays at the original-depth right end
// (1.0) and shapes via threshold/timing only; detent modes land on named
// detents (BUS 3.15 ms = detent 2, 10:1 = detent 2, ...); FET BLACK's ratio
// detent shows 1..11:1 (display idx+1), so 4:1 = face 0.3.
const StudioCompressor::Preset kScPresets[StudioCompressor::kNumModes][2] = {
    // 0 OPTO (leveler: threshold = % peak reduction, Gain = makeup %; the
    // additive trio's right end 1.0 = original depth, lower = slower smoothing)
    {{"Smooth lead glue -- the factory OPTO: gentle even-out at original depth",
      0.50, 1.00, 1.00, 1.00, 0.50, 0.00, 0.00},
     {"Fat rhythm thump -- deeper reduction, slower additive smoothing",
      0.70, 1.00, 0.80, 0.70, 0.55, 0.00, 0.00}},
    // 1 FET BLUE (dirty voice; 5-position ratio detent 4:1/8:1/12:1/20:1/All;
    // release 50..1100 legacy domain, 50 = the slow stop)
    {{"Classic rock bite -- hot 8:1 FET crunch, quick attack",
      0.5833, 0.25, 0.30, 0.60, 0.55, 0.00, 0.25},
     {"Metal crush -- All detent, fast attack, hot drive",
      0.75, 1.00, 0.15, 0.85, 0.65, 0.25, 0.50}},
    // 2 VCA (threshold -55..0 dB; ratio = measured compress-law position 0..100)
    {{"Tight rhythm -- gentle ratio, medium timing",
      0.60, 0.12, 0.55, 0.50, 0.55, 0.00, 0.00},
     {"Percussive chug -- firmer ratio, quick attack and recovery",
      0.72, 0.30, 0.30, 0.35, 0.60, 0.00, 0.00}},
    // 3 BUS (console detents: 3 ratio / 6 attack / 5 release; makeup 0..20 dB;
    // drive = the 4 dB-step input headroom detent)
    {{"Console crunch -- 2:1 glue, 3.15 ms / 600 ms",
      0.40, 0.00, 0.40, 0.50, 0.30, 0.00, 0.50},
     {"Slam punch -- 10:1, 1.45 ms attack, 1200 ms release",
      0.55, 1.00, 0.20, 0.75, 0.45, 0.00, 0.33}},
    // 4 FET BLACK (clean voice; 11-position ratio detent, readout 1..11:1)
    {{"Clean edge -- 4:1, the -10 dB reference, open and fast",
      0.50, 0.30, 0.40, 0.50, 0.50, 0.00, 0.00},
     {"Open crunch -- 8:1, slower timing, bigger push",
      0.62, 0.70, 0.25, 0.70, 0.60, 0.00, 0.20}},
    // 5 STUDIO VCA (float log ratio, ms attack/release; drive = +/-18 dB input)
    {{"Solo glue -- ~3:1, ~3 ms attack, half-second release",
      0.55, 0.281, 0.45, 0.40, 0.55, 0.00, 0.00},
     {"Fat rhythm -- 8:1, deeper, slower, driven input",
      0.65, 0.531, 0.30, 0.55, 0.60, 0.25, 0.45}},
    // 6 DIGITAL (the knee mode: soft knee 0..20 dB on the same knob)
    {{"Polish 3:1 -- transparent, 10 dB knee, -18 dB threshold",
      0.70, 0.239, 0.50, 0.50, 0.62, 0.50, 0.00},
     {"Brick wall slam -- 100:1, tight knee, fast timing",
      0.85, 1.00, 0.35, 0.45, 0.72, 0.25, 0.00}},
    // 7 PARALLEL (4 bands hardwired identical: one row voices all four)
    {{"4-band width -- 3:1 per band, balanced timing",
      0.60, 0.362, 0.50, 0.50, 0.52, 0.25, 0.00},
     {"Punchy parallel -- 6:1 per band, faster recovery",
      0.55, 0.594, 0.40, 0.40, 0.56, 0.00, 0.00}},
};

constexpr int kScPresetCounts[StudioCompressor::kNumModes] = {2, 2, 2, 2, 2, 2, 2, 2};

}  // namespace

const char* StudioCompressor::modeName(int index)
{
  // Display-only swap (2026-11-28): mode 1 is "FET BLUE" and mode 4 is
  // "FET BLACK" (the mode indices/behaviours are unchanged); mode 7 reads
  // "PARALLEL" (was "MULTIBAND"). Product intent (user-confirmed): the
  // display names are authoritative -- FET BLACK (mode 4) is the CLEANER
  // voice with the 11-position ratio detents; FET BLUE (mode 1) is the
  // DIRTIER voice with the 5-position detent. The engine identifiers are
  // swapped relative to the display (MultiCompMode::FetBlue is mode 4,
  // FET is mode 1); see MultiCompParams.hpp.
  static const char* const names[kNumModes] = {
      "OPTO",       "FET BLUE", "VCA",       "BUS",
      "FET BLACK",  "STUDIO VCA", "DIGITAL",  "PARALLEL"};
  return names[std::clamp(index, 0, kNumModes - 1)];
}

StudioCompressor::Params StudioCompressor::defaultsForMode(int mode)
{
  Params p;  // global defaults: threshold/ratio/attack/release/makeup = 0.5, ...
  p.mode = std::clamp(mode, 0, kNumModes - 1);
  if (p.mode == 0) {
    // OPTO: the additive ratio/attack/release default to the RIGHT end (1.0)
    // = the original opto behaviour (bit-identical). The left end (0.0) is
    // gentler: ratio 0.0 = leveler off, attack/release 0.0 = maximum
    // smoothing. See setParams for the inverted logMap(1-t, ...) mapping.
    p.ratio = 1.0;
    p.attack = 1.0;
    p.release = 1.0;
  } else if (p.mode == 4) {
    // FET BLACK: the reference voicing is -10 dB threshold; 50/60 on the
    // lerp(-60,0,t) face reproduces -10.0f exactly (the previous hardwire).
    p.threshold = 50.0 / 60.0;
  } else if (p.mode == 6) {
    // DIGITAL: the shared knee param's global default is 0.0 (hard); the
    // DIGITAL factory voicing keeps the reference's 10 dB soft knee.
    p.knee = 0.5;
  }
  return p;
}

const StudioCompressor::Preset& StudioCompressor::presetAt(int mode, int index)
{
  const int m = std::clamp(mode, 0, kNumModes - 1);
  const int i = std::clamp(index, 0, kScPresetCounts[static_cast<size_t>(m)] - 1);
  return kScPresets[static_cast<size_t>(m)][static_cast<size_t>(i)];
}

int StudioCompressor::presetCountForMode(int mode)
{
  return kScPresetCounts[static_cast<size_t>(std::clamp(mode, 0, kNumModes - 1))];
}

StudioCompressor::Params StudioCompressor::presetForMode(int mode)
{
  // The sibling pattern (RackReverb/StudioChorus::presetForMode): the mode's
  // primary curated voicing as a full Params. The seven faced params come
  // from the bank's index 0; everything else (sag/zeroLatency/SC HP/EQ/HQ)
  // keeps its transparent default -- a preset is a voicing, not a routing
  // change. PARALLEL's four bands are hardwired identical in setParams, so
  // this one row voices all bands coherently.
  const Preset& pr = presetAt(mode, 0);
  Params p;
  p.mode = std::clamp(mode, 0, kNumModes - 1);
  p.threshold = pr.threshold;
  p.ratio = pr.ratio;
  p.attack = pr.attack;
  p.release = pr.release;
  p.makeup = pr.makeup;
  p.knee = pr.knee;
  p.drive = pr.drive;
  return p;
}

void StudioCompressor::prepare(double sampleRate)
{
  engine_.prepare(sampleRate, 2048);
  postEq[0].setSampleRate(sampleRate);
  postEq[1].setSampleRate(sampleRate);
  trimGain_.prepare(sampleRate, kTrimTau);
  // SAG droop law lookup: 10^(-droopDb/20) over 0..kSagMaxDb (the law's full
  // span), linearly interpolated in process() -- replaces the per-sample pow().
  for (int k = 0; k < kSagDroopTableSize; ++k)
    sagDroopTable_[static_cast<size_t>(k)] =
        std::pow(10.0f, -kSagMaxDb * static_cast<float>(k) /
                          static_cast<float>(kSagDroopTableSize - 1) * 0.05f);
  sampleRate_ = sampleRate;
  prepared_ = true;
  setParams(params_);  // re-derives the SAG follower coefficients (needs the rate)
  // Snap the trim gain onto the current mode's target (no ramp on prepare).
  trimGain_.snap(dbToLinear(kModeTrimDb[std::clamp(params_.mode, 0, kNumModes - 1)]));
}

void StudioCompressor::reset()
{
  engine_.reset();
  postEq[0].reset();
  postEq[1].reset();
  // SAG: clear the level followers (the droop starts from no sag).
  for (auto& s : sag_)
    s = SagState{};
  // Snap the trim gain to the current mode (no ramp on reset).
  trimGain_.snap(dbToLinear(kModeTrimDb[std::clamp(params_.mode, 0, kNumModes - 1)]));
}

void StudioCompressor::setParams(const Params& p)
{
  params_ = p;
  using P = studiocomp::MultiCompDSP::Parameter;
  using MB = studiocomp::MultiCompDSP::MultibandParameter;
  auto& e = engine_;

  // SAG: the amount is stored for process(); 0.0 = the stage is a strict
  // no-op (the output is multiplied by exactly 1.0f). The follower
  // coefficients come from the FET Comp's 7-position attack/release ladders
  // (same tables and detent mapping: lround(n*6), clamped 0..6), driven by
  // this block's attack/release params.
  sagAmount_ = clamp01(p.sag);
  if (sampleRate_ > 0.0) {
    const int n = kSagAtkRelPositions - 1;
    const int atkIdx = std::clamp(static_cast<int>(std::lround(p.attack * n)), 0, n);
    const int relIdx = std::clamp(static_cast<int>(std::lround(p.release * n)), 0, n);
    sagAtkCoef_ = static_cast<float>(1.0 - std::exp(-1.0 / (kSagAttackMs[static_cast<size_t>(atkIdx)] * 0.001 * sampleRate_)));
    sagRelCoef_ = static_cast<float>(1.0 - std::exp(-1.0 / (kSagReleaseMs[static_cast<size_t>(relIdx)] * 0.001 * sampleRate_)));
  }

  const int mode = std::clamp(p.mode, 0, kNumModes - 1);
  // The shared mode-ranges table (ScModeRanges.h): every mode-aware face
  // below maps through scMap(r, face) -- the ONE law both the engine feed and
  // the UI readouts read (KnobScale.h). Endpoints/detent counts/inversion are
  // the table's; the derived scale laws (Vca*Scale, StudioVcaReleaseScale)
  // and the non-faced params (drive/headroom, mix hardwire) stay here.
  const scmode::ScModeRanges& r = scmode::kScModeRanges[static_cast<size_t>(mode)];
  e.setMode(mode);
  // Per-mode output level trim: retarget the smoothed gain to this mode's
  // trim (process() applies it as a multiply before the post-EQ). Ramps over
  // kTrimTau on a mode change; prepare()/reset() snap it in place.
  trimGain_.setTarget(dbToLinear(kModeTrimDb[mode]));
  // The latency mode (0 None / 1 Stan / 2 HQ): None is the zero-latency path
  // (no compensation pad, no Opto output-stage delay, no distortion local AA --
  // latencySamples() reports 0); Stan is the near-zero-AA default (the Opto
  // output stage runs its curve at 2x the mode rate with zero pad, the
  // distortion runs through its Local2xStage); HQ is the classic oversampled
  // path whose true latency latencySamples() reports to the host's PDC.
  e.setLatencyMode(std::clamp(static_cast<int>(p.latencyMode), 0, 2));
  // Legacy zero-latency toggle: the engine's host-latency pad (its
  // setHostLatencyPadding control) delays every mode's output by the
  // mode-equalising pad on top of its own latency, so the report is
  // mode-invariant. Off by default (zeroLatency = 1.0): the pad stage is
  // bypassed and the output carries no added pad samples.
  e.setHostLatencyPadding(p.zeroLatency <= 0.5);
  // The internal Mix is hardwired to 100%: it is redundant with the
  // block-level Mix (the block's wet/dry law), so the UI knob was removed
  // and p.mix is no longer driven to the engine (the Params field stays for
  // save compatibility). Modes with their own face mix (BUS/DIGITAL/MULTIBAND)
  // take 100% the same way below.
  e.setMix(100.0f);

  switch (mode) {
    case 0: // OPTO: a leveler; threshold steers the peak reduction, makeup the
            // Gain. ratio/attack/release are ADDITIVE (the base opto path has none):
            // a strict no-op at the OPTO factory defaults (defaultsForMode(0)).
            // The table carries the INVERTED face (2026-11-28 re-anchor):
            // p.ratio=1.0 (right) = original depth; p.ratio=0.0 (left) = off.
      e.setParameter(P::OptoPeakReduction, scMap(r.threshold, p.threshold));
      e.setParameter(P::OptoGain, scMap(r.makeup, p.makeup));
      e.setParameter(P::OptoRatio, scMap(r.ratio, p.ratio));
      e.setParameter(P::OptoAttack, scMap(r.attack, p.attack));
      e.setParameter(P::OptoRelease, scMap(r.release, p.release));
      break;
    case 1: // FET BLUE (the display name for engine mode FET): ratio is a
            // 5-position detent; release's legacy domain is 50..1100 with 50
            // at the SLOW stop (not a time) -- both from the table row.
    case 4: // FET BLACK (the display name for engine mode FetBlue): shares
            // the FET threshold/timing/output rows; 11-position ratio.
      e.setParameter(P::FetThreshold, scMap(r.threshold, p.threshold));
      if (mode == 1)
        e.setParameter(P::FetRatio, scMap(r.ratio, p.ratio));
      else
        e.setParameter(P::FetBlueRatio, scMap(r.ratio, p.ratio));
      e.setParameter(P::FetAttack, scMap(r.attack, p.attack));
      e.setParameter(P::FetRelease, scMap(r.release, p.release));
      e.setParameter(P::FetOutput, scMap(r.makeup, p.makeup));
      e.setParameter(P::FetInput, lerp(0.0f, 20.0f, p.drive));
      break;
    case 2: // VCA: threshold -55..0 dB; ratio is the measured compress-law
            // knob position 0..100 (1:1 .. INF).
      e.setParameter(P::VcaThreshold, scMap(r.threshold, p.threshold));
      e.setParameter(P::VcaRatio, scMap(r.ratio, p.ratio));
      // VCA Attack/Release (un-inerted 2026-11-28): the engine's VCA detector
      // is a fixed-tau RMS integrator, so the knobs scale that fixed step
      // (2^(+/-2) = 4x..0.25x) with 1.0 at the 0.5 default position (the
      // reference tau). The ms values are driven too (host-visible state).
      e.setParameter(P::VcaAttack, scMap(r.attack, p.attack));
      e.setParameter(P::VcaRelease, scMap(r.release, p.release));
      e.setParameter(P::VcaAttackScale, std::pow(2.0, 2.0 * (0.5 - p.attack)));
      e.setParameter(P::VcaReleaseScale, std::pow(2.0, 2.0 * (0.5 - p.release)));
      e.setParameter(P::VcaOutput, scMap(r.makeup, p.makeup));
      break;
    case 3: // BUS: console detents — 3 ratio, 6 attack, 5 release positions;
            // drive steers the input headroom detent (4 dB steps).
      e.setParameter(P::BusThreshold, scMap(r.threshold, p.threshold));
      e.setParameter(P::BusRatio, scMap(r.ratio, p.ratio));
      e.setParameter(P::BusAttack, scMap(r.attack, p.attack));
      e.setParameter(P::BusRelease, scMap(r.release, p.release));
      e.setParameter(P::BusMakeup, scMap(r.makeup, p.makeup));
      e.setParameter(P::BusHeadroom, detent(p.drive, 6));
      // BUS applies its Mix on its own face; the global Mix stays out of it
      // (MultiCompDSP.cpp: globalMixTarget), so the wrapper's mix must drive
      // the mode's own mix param. Hardwired 100% (internal Mix removed from
      // the UI; the block-level Mix is the sole wet/dry control).
      e.setParameter(P::BusMix, 100.0f);
      break;
    case 5: // STUDIO VCA.
      e.setParameter(P::StudioVcaThreshold, scMap(r.threshold, p.threshold));
      e.setParameter(P::StudioVcaRatio, scMap(r.ratio, p.ratio));
      e.setParameter(P::StudioVcaAttack, scMap(r.attack, p.attack));
      e.setParameter(P::StudioVcaRelease, scMap(r.release, p.release));
      // STUDIO VCA Release (un-inerted 2026-11-28): the engine's autoRelease
      // is on by default, so the knob modulates the AUTO-release time: the
      // auto tau is multiplied by 2^(+/-2) (0.25x..4x), 1.0 at the 0.5
      // default (the reference law exactly). Higher = slower.
      e.setParameter(P::StudioVcaReleaseScale,
                     static_cast<float>(std::pow(2.0, 2.0 * (p.release - 0.5))));
      e.setParameter(P::StudioVcaOutput, scMap(r.makeup, p.makeup));
      e.setParameter(P::StudioVcaInput, lerp(-18.0f, 18.0f, p.drive));
      break;
    case 6: // DIGITAL: the only mode with a knee.
      e.setParameter(P::DigitalThreshold, scMap(r.threshold, p.threshold));
      e.setParameter(P::DigitalRatio, scMap(r.ratio, p.ratio));
      e.setParameter(P::DigitalKnee, lerp(0.0f, 20.0f, p.knee));
      e.setParameter(P::DigitalAttack, scMap(r.attack, p.attack));
      e.setParameter(P::DigitalRelease, scMap(r.release, p.release));
      e.setParameter(P::DigitalOutput, scMap(r.makeup, p.makeup));
      // Like BUS, DIGITAL mixes on its own face (digitalMixRamp); without
      // this the mode's mix stays at its 0 default and the output is dry.
      // Hardwired 100% (internal Mix removed from the UI).
      e.setParameter(P::DigitalMix, 100.0f);
      break;
    case 7: // MULTIBAND: all four bands take the same settings.
      for (int band = 0; band < studiocomp::kMultiCompBands; ++band) {
        e.setMultibandParameter(band, MB::Threshold,
                                scMap(r.threshold, p.threshold));
        e.setMultibandParameter(band, MB::Ratio,
                                scMap(r.ratio, p.ratio));
        e.setMultibandParameter(band, MB::Attack,
                                scMap(r.attack, p.attack));
        e.setMultibandParameter(band, MB::Release,
                                scMap(r.release, p.release));
        e.setMultibandParameter(band, MB::Makeup,
                                scMap(r.makeup, p.makeup));
      }
      // MULTIBAND mixes through its own MB Mix; the global Mix is out of it.
      // Hardwired 100% (internal Mix removed from the UI).
      e.setParameter(P::MbMix, 100.0f);
      break;
  }

  // SHARED soft knee (un-inerted 2026-11-28): 0..20 dB, 0 = today's hard-knee
  // behaviour exactly. Live in every mode: FET BLUE/BLACK (the C6 loop's
  // detector drive), VCA/BUS/STUDIO VCA/PARALLEL (each mode's over-threshold
  // law), OPTO (a soft-onset level pre-warp ahead of the photocell's
  // level-to-light table; cell model untouched); DIGITAL has its own
  // digitalKnee (also driven by the same knob, case 6 above).
  e.setParameter(P::SoftKnee, lerp(0.0f, 20.0f, p.knee));

  // Sidechain HP: detector-only, 0 -> Off, (0,1] -> 20..500 Hz log. Applies in
  // every mode (the engine's modeHasSidechainHP gate; FET/FetBlue/StudioVCA
  // un-inerted 2026-11-28).
  e.setParameter(P::SidechainHP,
                 p.scHp <= 0.0 ? 0.0f : logMap(p.scHp, 20.0f, 500.0f));

  // Post-EQ targets (the stage smooths to them at audio rate).
  {
    const float lowHz = logMap(p.eqLowFreq, 30.0f, 400.0f);
    const float lowDb = static_cast<float>(p.eqLowGain - 0.5) * 24.0f;
    const float midHz = logMap(p.eqMidFreq, 200.0f, 5000.0f);
    const float midDb = static_cast<float>(p.eqMidGain - 0.5) * 24.0f;
    const float midQ = 0.5f + static_cast<float>(p.eqMidQ) * 3.5f;
    const float highHz = logMap(p.eqHighFreq, 2000.0f, 16000.0f);
    const float highDb = static_cast<float>(p.eqHighGain - 0.5) * 24.0f;
    for (auto& eq : postEq)
      eq.setTargets(lowHz, lowDb, midHz, midDb, midQ, highHz, highDb);
  }
}

void StudioCompressor::setLane(int lane)
{
  lane_ = std::clamp(lane, 0, 1);
}

void StudioCompressor::process(juce::AudioBuffer<float>& buffer)
{
  if (!prepared_ || buffer.getNumSamples() == 0)
    return;

  const int numSamples = buffer.getNumSamples();
  const int numChannels = std::min(buffer.getNumChannels(), 2);
  std::array<const float*, 2> in{};
  std::array<float*, 2> out{};
  for (int ch = 0; ch < numChannels; ++ch) {
    in[ch] = buffer.getReadPointer(ch);
    out[ch] = buffer.getWritePointer(ch);
  }

  // SAG input follower (the FET law's GR input, captured pre-engine): the
  // engine processes the buffer IN PLACE (in[ch] == out[ch]), so the
  // pre-engine level must be tracked BEFORE engine_.processBlock overwrites
  // it. Zero latency: the follower reads the current sample. Skipped (and
  // bit-identical) when sag = 0.
  if (sagAmount_ > 0.0f) {
    for (int ch = 0; ch < numChannels; ++ch) {
      auto& s = sag_[static_cast<size_t>(ch)];
      const float* src = in[ch];
      for (int i = 0; i < numSamples; ++i) {
        const float magIn = std::fabsf(src[i]);
        s.inLevel += (magIn > s.inLevel ? sagAtkCoef_ : sagRelCoef_) * (magIn - s.inLevel);
      }
    }
  }

  engine_.processBlock(in.data(), out.data(), numChannels, numSamples);

  // Per-mode output level trim: a smoothed gain multiply on the engine
  // output, applied BEFORE the post-EQ (which re-voices the already-leveled
  // signal). The gain snaps in prepare()/reset() and ramps over kTrimTau on a
  // mode change, so a mode switch is click-free.
  // Pass shaping: once the smoother is at rest (SmoothedValue::atRest(), the
  // wrapper's equivalent of the engine LinearRamp::arrived() -- next() would
  // leave the value's bits unchanged) the gain is a constant; no per-sample
  // next(). With SAG off (the default) the trim multiply folds into the
  // post-EQ pass below -- one buffer pass instead of two, same per-sample op
  // order (trim -> EQ -> guard), so the output stays bit-identical. With SAG
  // on the trim must stay a separate pre-SAG pass: the SAG output followers
  // measure the TRIMMED level.
  const bool sagOn = sagAmount_ > 0.0f;
  const bool trimSettled = trimGain_.atRest();
  if (sagOn) {
    if (trimSettled) {
      const float g = trimGain_.value();
      for (int ch = 0; ch < numChannels; ++ch)
        for (int i = 0; i < numSamples; ++i)
          out[ch][i] *= g;
    } else {
      for (int i = 0; i < numSamples; ++i) {
        const float g = trimGain_.next();
        for (int ch = 0; ch < numChannels; ++ch)
          out[ch][i] *= g;
      }
    }
  }

  // SAG: the FET Comp's program-dependent droop law (FetCompressor.cpp
  // detect()): swellDb = kMaxSwellDb * min(1, grDb/12) -- up to 3 dB of extra
  // droop at 12 dB of gain reduction, linear between, none at/below 0. The GR
  // is measured post-engine as the level gap between the pre-engine input
  // (captured above, before the in-place engine pass) and the (trimmed)
  // output, each tracked by a one-pole follower on the FET attack/release
  // ladders (the slow release is the recovery). Scaled by the Sag knob.
  // Placed POST-engine, after the per-mode trim (it sags the final level, not
  // the detector) and BEFORE the post-EQ (which re-voices the already-sagged
  // signal). Zero latency: the output follower reads the current sample
  // (pre-sag, like the FET's feed-forward swell). sag = 0 skips the stage
  // entirely (bit-identical default).
  if (sagAmount_ > 0.0f) {
    const float maxDroopDb = kSagMaxDb * sagAmount_;
    // droopDb -> linear gain from the precomputed table (prepare()), linearly
    // interpolated: replaces the per-sample pow() (the grDb log10f stays -- it
    // reads the per-sample level gap). Interpolating 1024 points over the
    // 0..kSagMaxDb span keeps the error far below audibility (~1e-6 relative).
    constexpr float kTableStep = kSagMaxDb / static_cast<float>(kSagDroopTableSize - 1);
    for (int ch = 0; ch < numChannels; ++ch) {
      auto& s = sag_[static_cast<size_t>(ch)];
      float* data = out[ch];
      for (int i = 0; i < numSamples; ++i) {
        const float magOut = std::fabsf(data[i]);
        s.outLevel += (magOut > s.outLevel ? sagAtkCoef_ : sagRelCoef_) * (magOut - s.outLevel);
        const float grDb = 20.0f * std::log10f(std::max(s.inLevel, 1e-7f) / std::max(s.outLevel, 1e-7f));
        const float droopDb = maxDroopDb * std::clamp(grDb / kSagOnsetGrDb, 0.0f, 1.0f);
        // NaN-safe table position (a NaN grDb would make the (int) cast UB;
        // it lands on table[0] = unity and the fused guard still zeroes it).
        const float pos = droopDb >= 0.0f ? std::min(droopDb / kTableStep,
                                                     static_cast<float>(kSagDroopTableSize - 1))
                                          : 0.0f;
        const int i0 = std::min(static_cast<int>(pos), kSagDroopTableSize - 2);
        const float frac = pos - static_cast<float>(i0);
        data[i] *= sagDroopTable_[static_cast<size_t>(i0)]
                 + frac * (sagDroopTable_[static_cast<size_t>(i0) + 1] - sagDroopTable_[static_cast<size_t>(i0)]);
      }
    }
  }

  // Post-EQ + output guard, FUSED into one pass: per-channel low shelf / mid
  // peak / high shelf on the engine output (transparent at the 0 dB defaults,
  // true-bypassed per band), then the non-finite guard (the core sanitizes its
  // inputs, but makeup + drive can push the output hard; replace any
  // non-finite sample with silence). With SAG off the per-mode trim multiply
  // folds in here too (see above), so the default path is a single pass over
  // the buffer; the per-sample operation order (trim -> EQ -> guard) is
  // unchanged, keeping the output bit-identical to the separate passes.
  if (sagOn) {
    // Trim already applied pre-SAG (above): EQ + guard only, channel-major.
    for (int ch = 0; ch < numChannels; ++ch) {
      auto& eq = postEq[static_cast<size_t>(ch)];
      float* data = out[ch];
      for (int i = 0; i < numSamples; ++i) {
        const float y = eq.process(data[i]);
        data[i] = std::isfinite(y) ? y : 0.0f;
      }
    }
  } else if (trimSettled) {
    // Constant trim gain folded in, channel-major.
    const float g = trimGain_.value();
    for (int ch = 0; ch < numChannels; ++ch) {
      auto& eq = postEq[static_cast<size_t>(ch)];
      float* data = out[ch];
      for (int i = 0; i < numSamples; ++i) {
        const float y = eq.process(data[i] * g);
        data[i] = std::isfinite(y) ? y : 0.0f;
      }
    }
  } else {
    // Ramp active: the smoother advances ONCE PER SAMPLE (as the separate
    // trim pass did -- every channel shares the sample's gain), so this
    // branch is sample-major across channels.
    for (int i = 0; i < numSamples; ++i) {
      const float g = trimGain_.next();
      for (int ch = 0; ch < numChannels; ++ch) {
        auto& eq = postEq[static_cast<size_t>(ch)];
        float* data = out[ch];
        const float y = eq.process(data[i] * g);
        data[i] = std::isfinite(y) ? y : 0.0f;
      }
    }
  }
}

int StudioCompressor::latencySamples() const
{
  if (!prepared_) return 0;
  // The engine's true output latency in the current latency mode: 0 in None
  // (the pre-Stan zero-latency path), Stan's near-zero per-mode table (11 host
  // samples on Opto, 18 with the distortion AA on, 0 elsewhere at 44.1/48 kHz),
  // and the classic path's real latency in HQ (73 @44.1/48 kHz Opto, 67
  // elsewhere, 79/91 at the doubled rates). The legacy zeroLatency pad param
  // adds the engine's mode-equalising pad on top (read from the engine, not
  // hardcoded); in None every base is 0, so the pad there is 0 too.
  int latency = engine_.getLatencySamples();
  if (params_.zeroLatency <= 0.5)
    latency += engine_.getLatencyPaddingSamples();
  return latency;
}
