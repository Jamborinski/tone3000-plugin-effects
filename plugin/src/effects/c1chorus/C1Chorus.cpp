// C1Chorus.cpp — the 'C-1 Chorus' engine's out-of-line member definitions.
// Engine internals are header-only in effects/c1chorus/ per the house idiom;
// this TU holds prepare/reset/setParams/setParamsFromState/process and the
// small static helpers. No cross-include of another effect's headers (house
// law); the denormals guard is this effect's own per-effect copy.

#include "C1Chorus.h"

#include "C1Denormals.hpp"

#include <algorithm>
#include <cmath>

namespace {

// Lagrange-3 (4-point cubic == Catmull-Rom / cubic-Hermite) interpolation of
// the circular delay line at a fractional read position that trails the write
// head. readPos may be negative or >= lineLen (the depth law + the wrap make
// that normal); it is wrapped once into [0, lineLen) here. The line is always
// longer than the max delay + the tap reach, so a single wrap suffices.
inline float readDelayCubic(const float* line, int lineLen, float readPos) {
  readPos = std::fmod(readPos, static_cast<float>(lineLen));
  if (readPos < 0.0f)
    readPos += static_cast<float>(lineLen);
  const int i0 = static_cast<int>(readPos);
  const float f = readPos - static_cast<float>(i0);
  // i0 in [0, lineLen-1]; the taps i0-1 .. i0+2 need at most one wrap each.
  auto tap = [&](int k) {
    int idx = i0 + k;
    if (idx < 0)
      idx += lineLen;
    else if (idx >= lineLen)
      idx -= lineLen;
    return line[idx];
  };
  const float xm1 = tap(-1), x0 = tap(0), x1 = tap(1), x2 = tap(2);
  const float f2 = f * f, f3 = f2 * f;
  // Catmull-Rom through (xm1, x0, x1, x2) at f in [0,1) between x0 and x1.
  return 0.5f * (2.0f * x0 + (-xm1 + x1) * f +
                 (2.0f * xm1 - 5.0f * x0 + 4.0f * x1 - x2) * f2 +
                 (-xm1 + 3.0f * x0 - 3.0f * x1 + x2) * f3);
}

}  // namespace

//==============================================================================
void C1Chorus::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
  // The 48 kHz law's scaler: every sample-count constant specified at 48 kHz
  // divides by this to become the live-rate count (chain oversampling must
  // never retime the engine).
  rateScale_ = 48000.0f / static_cast<float>(sampleRate_);

  // Delay lines: sized for the FULL 3-10 ms envelope + the Lagrange-3 tap
  // reach + margin, so the depth law never reallocates in process().
  const int maxDelaySamples =
      static_cast<int>(std::ceil(kDelayMaxMs * 0.001 * sampleRate_));
  const int margin =
      std::max(8, static_cast<int>(std::ceil(kLineMarginSamples / rateScale_)));
  lineLen_ = maxDelaySamples + margin;
  for (auto& line : line_)
    line.assign(static_cast<size_t>(lineLen_), 0.0f);

  // Per-sample smoothing coefficients (block-size invariant — derived from
  // the live sample rate; a one-pole with time constant tau decays by
  // exp(-1/(tau*sr)) per sample, so coef = 1 - that).
  const float sr = static_cast<float>(sampleRate_);
  rateCoef_ = 1.0f - std::exp(-1.0f / (kRateTauSec * sr));
  depthCoef_ = 1.0f - std::exp(-1.0f / (kDepthTauSec * sr));
  levelCoef_ = 1.0f - std::exp(-1.0f / (kLevelTauSec * sr));
  gateCoef_ = 1.0f - std::exp(-1.0f / (kGateTauSec * sr));
  spreadCoef_ = 1.0f - std::exp(-1.0f / (kSpreadTauSec * sr));
  dcCoef_ = 1.0f - std::exp(-2.0f * static_cast<float>(M_PI) * kDcHz / sr);
  peakRelCoef_ = std::exp(-1.0f / (kPeakRelTauSec * sr));

  // Filter coefficients (one-poles; the corners are Hz — rate-exact by
  // construction). The cascade scalings put each CASCADE's -3 dB at the
  // contract's ~10 kHz figures (see the kThreePoleScale/kTwoPoleScale
  // comments in the header).
  preHpCoef_ =
      1.0f - std::exp(-2.0f * static_cast<float>(M_PI) * kPreEmphHz / sr);
  const float antiPoleHz = kAntiImageHz / kThreePoleScale;
  antiLpCoef_ =
      1.0f - std::exp(-2.0f * static_cast<float>(M_PI) * antiPoleHz / sr);
  const float reconPoleHz = kReconHz / kTwoPoleScale;
  reconLpCoef_ =
      1.0f - std::exp(-2.0f * static_cast<float>(M_PI) * reconPoleHz / sr);

  // Re-sync the mode latch so prepare() never fires a spurious live edge,
  // re-aim the targets from the CURRENT params (never NSDMI identity), then
  // cold-reset the DSP state.
  lastMode_ = juce::jlimit(0, kNumModes - 1,
                           static_cast<int>(std::lround(params_.mode)));
  setParams(params_);
  reset();
  prepared_ = true;
}

//==============================================================================
void C1Chorus::reset() {
  writePos_ = 0;
  lfoPhase_ = 0.0f;
  for (auto& line : line_)
    std::fill(line.begin(), line.end(), 0.0f);
  for (auto& row : filt_)
    for (float& s : row)
      s = 0.0f;
  for (float& s : dc_)
    s = 0.0f;
  // Snap the control smoothers to their targets (cold start — no glide from
  // zero; the house reset() law: the transition ramps snap to their exact
  // hard-skip endpoints).
  rateSmooth_ = rateTarget_;
  depthSmooth_ = depthTarget_;
  levelSmooth_ = params_.level;
  gateSmooth_ = gateTarget_;
  spreadSmooth_ = params_.stereoSpread;
  peakHold_ = 0.0f;
  peakMeterDb_ = -60.0f;
  // Re-sync the mode latch (the reset path never inherits a previous mode).
  lastMode_ = mode_;
}

//==============================================================================
void C1Chorus::setParamsFromState(const Params& p) {
  // Pre-sync the latch so a restored (e.g. Vibrato) state does NOT fire the
  // live mode edge over the saved values — the JuneChorus/BbdChorus precedent.
  lastMode_ =
      juce::jlimit(0, kNumModes - 1, static_cast<int>(std::lround(p.mode)));
  setParams(p);
}

//==============================================================================
void C1Chorus::setParams(const Params& pIn) {
  Params p = pIn;
  // Clamp every field (the engine never trusts its input).
  p.level = juce::jlimit(0.0f, 1.0f, p.level);
  p.mode = juce::jlimit(0.0f, static_cast<float>(kNumModes - 1), p.mode);
  p.intensity = juce::jlimit(0.0f, 1.0f, p.intensity);
  p.vibDepth = juce::jlimit(0.0f, 1.0f, p.vibDepth);
  p.vibRate = juce::jlimit(0.0f, 1.0f, p.vibRate);
  p.stereoSpread = juce::jlimit(0.0f, 1.0f, p.stereoSpread);

  // The mode edge (live UI/chain transition): the latch comparison fires
  // BEFORE the new mode's params land (the JuneChorus/BbdChorus law order).
  // setParamsFromState pre-syncs the latch on restore, so this never fires on
  // a state load. C-1's two modes share ONE signal path, so the edge resets
  // no per-mode dynamics (see resetModeDynamics).
  const int newMode =
      juce::jlimit(0, kNumModes - 1, static_cast<int>(std::lround(p.mode)));
  if (newMode != lastMode_)
    resetModeDynamics();
  lastMode_ = newMode;
  mode_ = newMode;
  params_ = p;
  applyParams();
}

//==============================================================================
void C1Chorus::resetModeDynamics() {
  // C-1's two modes share ONE signal path (one LFO + one delay line + one
  // filter bank); there is NO per-mode walk/pump phase to clear (contrast
  // BbdChorus/JuneChorus). Every mode-dependent quantity — the LFO rate
  // target, the depth target and the dry-gate target — is a one-pole-smoothed
  // target re-aimed by applyParams(), so the live edge glides click-free by
  // construction. The hook exists so the mode-wave contract's shape is
  // preserved (the latch edge fires here) and a future mode that owns
  // phase-continuous dynamics has a defined place to reset. Intentionally
  // empty for the shipped Chorus/Vibrato pair.
}

//==============================================================================
void C1Chorus::applyParams() {
  // The mode law (ZERO-seed: the dials keep their values; the mode only
  // chooses WHICH dial drives the LFO and gates the dry).
  if (mode_ == Vibrato) {
    // Vibrato: the rate comes from vibRate (0.5..8 Hz), the depth from
    // vibDepth; the dry path is hard-gated off (the vibrato dry-mute law).
    rateTarget_ =
        kVibRateMinHz + params_.vibRate * (kVibRateMaxHz - kVibRateMinHz);
    depthTarget_ = params_.vibDepth;
    gateTarget_ = 0.0f;
  } else {
    // Chorus (the default face): the single-knob law — INTENSITY scales the
    // LFO rate (0.5..5 Hz) AND the depth together. The dry path passes.
    rateTarget_ =
        kChorusRateMinHz + params_.intensity * (kChorusRateMaxHz - kChorusRateMinHz);
    depthTarget_ = params_.intensity;
    gateTarget_ = 1.0f;
  }
}

//==============================================================================
float C1Chorus::lfoWave(float phase) {
  // Slightly asymmetrical triangle/sine hybrid (the analog-LFO character): an
  // uneven-split triangle (rises over kTriRiseFrac of the cycle, falls over
  // the rest) blended with a sine. phase in cycles [0,1); output [-1,1].
  const float tri = (phase < kTriRiseFrac)
                        ? (-1.0f + 2.0f * phase / kTriRiseFrac)
                        : (1.0f -
                           2.0f * (phase - kTriRiseFrac) / (1.0f - kTriRiseFrac));
  const float sine =
      std::sin(2.0f * static_cast<float>(M_PI) * phase);
  return kTriSineMix * tri + (1.0f - kTriSineMix) * sine;
}

//==============================================================================
void C1Chorus::process(juce::AudioBuffer<float>& buffer) {
  if (!prepared_ || sampleRate_ <= 0.0 || buffer.getNumSamples() == 0)
    return;
  // The per-effect denormals guard (the slow DC-blocker / peak-release /
  // gate poles settle toward silence after a signal stops; FTZ|DAZ keeps the
  // denormal tail off the microcode penalty path for direct engine consumers).
  c1chorus::ScopedFlushDenormals denormalGuard;

  const int numCh = std::min(2, buffer.getNumChannels());
  const int numSamples = buffer.getNumSamples();
  const bool isStereo = buffer.getNumChannels() > 1;
  const float sr = static_cast<float>(sampleRate_);
  const float invSr = 1.0f / sr;

  float* ch[2] = {buffer.getWritePointer(0),
                  isStereo ? buffer.getWritePointer(1) : nullptr};

  float driveMax = 0.0f;  // this sample's max |preamp drive| across channels

  for (int i = 0; i < numSamples; ++i) {
    // --- Shared control smoothers (once per sample; block-size invariant) --
    rateSmooth_ += (rateTarget_ - rateSmooth_) * rateCoef_;
    depthSmooth_ += (depthTarget_ - depthSmooth_) * depthCoef_;
    levelSmooth_ += (params_.level - levelSmooth_) * levelCoef_;
    gateSmooth_ += (gateTarget_ - gateSmooth_) * gateCoef_;
    spreadSmooth_ += (params_.stereoSpread - spreadSmooth_) * spreadCoef_;

    // --- The phase-continuous LFO (integrate the phase; the RATE smooths) --
    lfoPhase_ += rateSmooth_ * invSr;
    if (lfoPhase_ >= 1.0f)
      lfoPhase_ -= 1.0f;  // the increment is bounded (rate << sr), one wrap is exact
    const float lfo = lfoWave(lfoPhase_);           // [-1, 1]
    const float lfo01 = 0.5f * (lfo + 1.0f);        // [0, 1]

    // --- The total-delay law: one-sided from the 3 ms base, span grows with
    // depth -> exactly 3-10 ms at full depth, ~4.75 ms center at the factory.
    const float delayMs =
        kDelayBaseMs + kDelaySpanMs * depthSmooth_ * lfo01;
    const float delaySamples = delayMs * 0.001f * sr;
    const float readBase = static_cast<float>(writePos_) - delaySamples;

    // --- The preamp drive gain (the level law, from the smoothed dial) -----
    const float drive = 1.0f + kPreDriveMax * levelSmooth_ * levelSmooth_;

    // --- Per-channel: preamp -> dry leg (gated) + wet path ----------------
    float dryLeg[2] = {0.0f, 0.0f};
    float wetLeg[2] = {0.0f, 0.0f};
    driveMax = 0.0f;
    for (int c = 0; c < numCh; ++c) {
      const float x = ch[c][i];
      // 1. The preamp: drive + asymmetrical soft clip (even-order coloration;
      //    bounded, no foldback — t + k*t^2 shifts the transfer off odd-symmetry).
      const float u = x * drive;
      const float au = std::fabs(u);
      if (au > driveMax)
        driveMax = au;
      const float t = std::tanh(u);
      const float pre = t + kPreAsym * t * t;

      // 2A. The dry leg (Output A): the vibrato dry-mute gate.
      dryLeg[c] = pre * gateSmooth_;

      // 2B. The wet path (Output B).
      float w = pre;
      // Pre-emphasis one-pole HP (LP-complement form: hp = x - lp(x)).
      filt_[c][0] += preHpCoef_ * (w - filt_[c][0]);
      w -= filt_[c][0];
      // Anti-imaging: three cascaded one-poles (composite -3 dB ~10 kHz).
      for (int k = 1; k <= 3; ++k) {
        filt_[c][k] += antiLpCoef_ * (w - filt_[c][k]);
        w = filt_[c][k];
      }
      // The modulated delay line: write the current sample, read it back
      // delayed (Lagrange-3) behind the write head.
      line_[c][static_cast<size_t>(writePos_)] = w;
      float wet = readDelayCubic(line_[c].data(), lineLen_, readBase);
      // Wet-only colour: very low-level odd-order soft saturation (the
      // subtractive cubic; bounded in the operating range, monotone here).
      wet -= kColorCubic * wet * wet * wet;
      // Reconstruction: two cascaded one-poles (composite -3 dB ~10 kHz).
      filt_[c][4] += reconLpCoef_ * (wet - filt_[c][4]);
      wet = filt_[c][4];
      filt_[c][5] += reconLpCoef_ * (wet - filt_[c][5]);
      wet = filt_[c][5];
      wetLeg[c] = wet;
    }
    // Advance the (shared) write head after both channels have written.
    if (++writePos_ >= lineLen_)
      writePos_ = 0;

    // --- The peak-hold meter (fast attack, slow release; shared across ch) -
    peakHold_ = std::max(driveMax, peakHold_ * peakRelCoef_);

    // --- 4. The spread combine + per-channel DC block -> output ------------
    // spread=1: hard-panned dry-LEFT (ch0) / wet-RIGHT (ch1); spread=0:
    // summed dry+wet on both. A one-channel buffer has no L/R to pan, so it
    // renders the summed dry+wet (the spread is a stereo-buffer behaviour).
    if (isStereo) {
      const float keepWet = 1.0f - spreadSmooth_;
      float outL = dryLeg[0] + keepWet * wetLeg[0];
      float outR = wetLeg[1] + keepWet * dryLeg[1];
      dc_[0] += dcCoef_ * (outL - dc_[0]);
      dc_[1] += dcCoef_ * (outR - dc_[1]);
      ch[0][i] = outL - dc_[0];
      ch[1][i] = outR - dc_[1];
    } else {
      float out = dryLeg[0] + wetLeg[0];
      dc_[0] += dcCoef_ * (out - dc_[0]);
      ch[0][i] = out - dc_[0];
    }
  }

  // The meter conversion (once per block — the UI polls at frame rate, so a
  // per-block log10 is ample and keeps the per-sample path branch-free).
  peakMeterDb_ = (peakHold_ > 1e-7f)
                     ? std::max(-60.0f, 20.0f * std::log10(peakHold_))
                     : -60.0f;
}