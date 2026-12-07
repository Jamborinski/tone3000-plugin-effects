#include "StudioCompressor.h"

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

} // namespace

const char* StudioCompressor::modeName(int index)
{
  // Display-only swap (2026-11-28): mode 1 is "FET BLUE" and mode 4 is
  // "FET BLACK" (the mode indices/behaviours are unchanged); mode 7 reads
  // "PARALLEL" (was "MULTIBAND").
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
    // FET BLUE: the reference voicing is -10 dB threshold; 50/60 on the
    // lerp(-60,0,t) face reproduces -10.0f exactly (the previous hardwire).
    p.threshold = 50.0 / 60.0;
  } else if (p.mode == 6) {
    // DIGITAL: the shared knee param's global default is 0.0 (hard); the
    // DIGITAL factory voicing keeps the reference's 10 dB soft knee.
    p.knee = 0.5;
  }
  return p;
}

void StudioCompressor::prepare(double sampleRate)
{
  engine_.prepare(sampleRate, 2048);
  postEq[0].setSampleRate(sampleRate);
  postEq[1].setSampleRate(sampleRate);
  trimGain_.prepare(sampleRate, kTrimTau);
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
  e.setMode(mode);
  // Per-mode output level trim: retarget the smoothed gain to this mode's
  // trim (process() applies it as a multiply before the post-EQ). Ramps over
  // kTrimTau on a mode change; prepare()/reset() snap it in place.
  trimGain_.setTarget(dbToLinear(kModeTrimDb[mode]));
  // Zero-latency toggle: the engine's host-latency pad (its
  // setHostLatencyPadding control) delays every mode's output up to the
  // deepest mode's base latency so the report is mode-invariant. Off by
  // default (zeroLatency = 1.0): the pad stage is bypassed and the output
  // carries no added pad samples.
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
            // The face is INVERTED relative to the law (2026-11-28 re-anchor):
            // p.ratio=1.0 (right) = original depth; p.ratio=0.0 (left) = off.
      e.setParameter(P::OptoPeakReduction, clamp01(p.threshold) * 100.0f);
      e.setParameter(P::OptoGain, clamp01(p.makeup) * 100.0f);
      e.setParameter(P::OptoRatio, logMap(1.0 - p.ratio, 1.0f, 20.0f));
      e.setParameter(P::OptoAttack, logMap(1.0 - p.attack, 0.01f, 500.0f));
      e.setParameter(P::OptoRelease, logMap(1.0 - p.release, 1.0f, 5000.0f));
      break;
    case 1: // FET BLACK: ratio is a 5-position detent; release's legacy
            // domain is 50..1100 with 50 at the SLOW stop (not a time).
    case 4: // FET BLUE: shares FET threshold/timing/output; 11-position ratio.
      e.setParameter(P::FetThreshold, lerp(-60.0f, 0.0f, p.threshold));
      if (mode == 1)
        e.setParameter(P::FetRatio, detent(p.ratio, 4));
      else
        e.setParameter(P::FetBlueRatio, detent(p.ratio, 10));
      e.setParameter(P::FetAttack, logMap(p.attack, 0.02f, 80.0f));
      e.setParameter(P::FetRelease, lerp(50.0f, 1100.0f, p.release));
      e.setParameter(P::FetOutput, lerp(-20.0f, 20.0f, p.makeup));
      e.setParameter(P::FetInput, lerp(0.0f, 20.0f, p.drive));
      break;
    case 2: // VCA: threshold -55..0 dB; ratio is the measured compress-law
            // knob position 0..100 (1:1 .. INF).
      e.setParameter(P::VcaThreshold,
                     lerp(studiocomp::vcaLaw::kThresholdMinDb,
                          studiocomp::vcaLaw::kThresholdMaxDb, p.threshold));
      e.setParameter(P::VcaRatio, clamp01(p.ratio) * 100.0f);
      // VCA Attack/Release (un-inerted 2026-11-28): the engine's VCA detector
      // is a fixed-tau RMS integrator, so the knobs scale that fixed step
      // (2^(+/-2) = 4x..0.25x) with 1.0 at the 0.5 default position (the
      // reference tau). The ms values are driven too (host-visible state).
      e.setParameter(P::VcaAttack, logMap(p.attack, 0.1f, 50.0f));
      e.setParameter(P::VcaRelease, logMap(p.release, 10.0f, 5000.0f));
      e.setParameter(P::VcaAttackScale, std::pow(2.0, 2.0 * (0.5 - p.attack)));
      e.setParameter(P::VcaReleaseScale, std::pow(2.0, 2.0 * (0.5 - p.release)));
      e.setParameter(P::VcaOutput, lerp(-20.0f, 20.0f, p.makeup));
      break;
    case 3: // BUS: console detents — 3 ratio, 6 attack, 5 release positions;
            // drive steers the input headroom detent (4 dB steps).
      e.setParameter(P::BusThreshold, lerp(-30.0f, 15.0f, p.threshold));
      e.setParameter(P::BusRatio, detent(p.ratio, 2));
      e.setParameter(P::BusAttack, detent(p.attack, 5));
      e.setParameter(P::BusRelease, detent(p.release, 4));
      e.setParameter(P::BusMakeup, lerp(0.0f, 20.0f, p.makeup));
      e.setParameter(P::BusHeadroom, detent(p.drive, 6));
      // BUS applies its Mix on its own face; the global Mix stays out of it
      // (MultiCompDSP.cpp: globalMixTarget), so the wrapper's mix must drive
      // the mode's own mix param. Hardwired 100% (internal Mix removed from
      // the UI; the block-level Mix is the sole wet/dry control).
      e.setParameter(P::BusMix, 100.0f);
      break;
    case 5: // STUDIO VCA.
      e.setParameter(P::StudioVcaThreshold, lerp(-50.0f, 20.0f, p.threshold));
      e.setParameter(P::StudioVcaRatio, logMap(p.ratio, 1.0f, 50.0f));
      e.setParameter(P::StudioVcaAttack, logMap(p.attack, 0.1805f, 75.0f));
      e.setParameter(P::StudioVcaRelease, logMap(p.release, 100.0f, 4000.0f));
      // STUDIO VCA Release (un-inerted 2026-11-28): the engine's autoRelease
      // is on by default, so the knob modulates the AUTO-release time: the
      // auto tau is multiplied by 2^(+/-2) (0.25x..4x), 1.0 at the 0.5
      // default (the reference law exactly). Higher = slower.
      e.setParameter(P::StudioVcaReleaseScale,
                     static_cast<float>(std::pow(2.0, 2.0 * (p.release - 0.5))));
      e.setParameter(P::StudioVcaOutput, lerp(-20.0f, 40.0f, p.makeup));
      e.setParameter(P::StudioVcaInput, lerp(-18.0f, 18.0f, p.drive));
      break;
    case 6: // DIGITAL: the only mode with a knee.
      e.setParameter(P::DigitalThreshold, lerp(-60.0f, 0.0f, p.threshold));
      e.setParameter(P::DigitalRatio, logMap(p.ratio, 1.0f, 100.0f));
      e.setParameter(P::DigitalKnee, lerp(0.0f, 20.0f, p.knee));
      e.setParameter(P::DigitalAttack, logMap(p.attack, 0.01f, 500.0f));
      e.setParameter(P::DigitalRelease, logMap(p.release, 1.0f, 5000.0f));
      e.setParameter(P::DigitalOutput, lerp(-24.0f, 24.0f, p.makeup));
      // Like BUS, DIGITAL mixes on its own face (digitalMixRamp); without
      // this the mode's mix stays at its 0 default and the output is dry.
      // Hardwired 100% (internal Mix removed from the UI).
      e.setParameter(P::DigitalMix, 100.0f);
      break;
    case 7: // MULTIBAND: all four bands take the same settings.
      for (int band = 0; band < studiocomp::kMultiCompBands; ++band) {
        e.setMultibandParameter(band, MB::Threshold,
                                lerp(-60.0f, 0.0f, p.threshold));
        e.setMultibandParameter(band, MB::Ratio,
                                logMap(p.ratio, 1.0f, 20.0f));
        e.setMultibandParameter(band, MB::Attack,
                                logMap(p.attack, 0.1f, 100.0f));
        e.setMultibandParameter(band, MB::Release,
                                logMap(p.release, 10.0f, 1000.0f));
        e.setMultibandParameter(band, MB::Makeup,
                                lerp(-12.0f, 12.0f, p.makeup));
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
  for (int i = 0; i < numSamples; ++i) {
    const float g = trimGain_.next();
    for (int ch = 0; ch < numChannels; ++ch)
      out[ch][i] *= g;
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
    for (int ch = 0; ch < numChannels; ++ch) {
      auto& s = sag_[static_cast<size_t>(ch)];
      float* data = out[ch];
      for (int i = 0; i < numSamples; ++i) {
        const float magOut = std::fabsf(data[i]);
        s.outLevel += (magOut > s.outLevel ? sagAtkCoef_ : sagRelCoef_) * (magOut - s.outLevel);
        const float grDb = 20.0f * std::log10f(std::max(s.inLevel, 1e-7f) / std::max(s.outLevel, 1e-7f));
        const float droopDb = maxDroopDb * std::clamp(grDb / kSagOnsetGrDb, 0.0f, 1.0f);
        data[i] *= std::pow(10.0f, -droopDb * 0.05f);
      }
    }
  }

  // Post-EQ: per-channel low shelf / mid peak / high shelf on the engine
  // output (transparent at the 0 dB defaults, true-bypassed per band).
  for (int ch = 0; ch < numChannels; ++ch) {
    auto& eq = postEq[static_cast<size_t>(ch)];
    float* data = out[ch];
    for (int i = 0; i < numSamples; ++i)
      data[i] = eq.process(data[i]);
  }

  // Output guard: the core sanitizes its inputs, but makeup + drive can push
  // the output hard; replace any non-finite sample with silence.
  for (int ch = 0; ch < numChannels; ++ch) {
    auto* data = out[ch];
    for (int i = 0; i < numSamples; ++i)
      if (!std::isfinite(data[i]))
        data[i] = 0.0f;
  }
}

int StudioCompressor::latencySamples() const
{
  if (!prepared_) return 0;
  // Only the pad's contribution is reported: off by default (true zero
  // latency); on, the SR-dependent pad length (73 @44.1/48 kHz, 79 @88.2/96,
  // 91 @176.4/192) read from the engine, not hardcoded.
  return params_.zeroLatency <= 0.5 ? engine_.getMaximumLatencyPaddingSamples() : 0;
}
