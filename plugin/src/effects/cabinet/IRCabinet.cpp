// IRCabinet.cpp — house-pattern implementation (see the header for the
#include <cstdio>
#include <cstdlib>
// contract). The per-slot engine build mirrors ConvolutionReverb's
// makeEditedState exactly where the laws are shared: house engine choice
// (uniform vs head + spread-OLA tail at the 1.0 s cutoff), JUCE's
// 0.125/sqrt(max ch sum2) normalise applied identically in both branches,
// the head stays FRESH (a fresh uniform engine feeds correctly from sample
// zero) and only the multi-segment tail is elapsed with one silence frame.

#include "IRCabinet.h"

#include "ChainBlock.h"  // kIrConvolverMaxBlockSize, processConvolverInChunks

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <cmath>
#include <memory>
// F-F export resampling: dsp::LanczosResampler from AudioDSPTools — the same
// engine ChainDomain.h's ChainBoundaryResampler (dsp::ResamplingContainer<
// float,2,12>) instantiates. ChainBlock.h (above) already pulls it in via
// NamEngine.h -> ChainDomain.h, which defines the iplug::PI the kernel needs
// and includes <iostream> for the resampler's rate warning; this include
// makes the direct dependency visible (it resolves to that same header).
#include "dsp/ResamplingContainer/Dependencies/LanczosResampler.h"

namespace {

// 1024 per-channel peak windows of the loaded (quad-folded, polarity-baked)
// slot IR, normalised so 1.0 = the loudest window (per slot). Mirrors
// ConvolutionReverb::makeKernelPreview; drives the tile's preview strip.
std::shared_ptr<const IrKernelPreview> makeIrKernelPreview(
    const std::vector<float>& eL, const std::vector<float>& eR, int channels,
    int sampleRate, int length) {
  constexpr int kWindows = 1024;
  auto pv = std::make_shared<IrKernelPreview>();
  pv->channels = channels;
  pv->sampleRate = sampleRate;
  pv->length = length;
  pv->windows = kWindows;
  pv->envL.assign(kWindows, 0.0f);
  if (channels >= 2) pv->envR.assign(kWindows, 0.0f);
  // m03477: cabinet IRs are short (≤ ~500 ms), so cap the preview window at
  // 1000 ms (1 s = `sampleRate` samples) — a longer IR's envelope only covers
  // its first second; `pv->length` still reports the full IR (the label).
  const int n = std::max(1, std::min(length, std::max(1, sampleRate)));
  for (int w = 0; w < kWindows; ++w) {
    const int a = n * w / kWindows;
    const int b = n * (w + 1) / kWindows;
    float pL = 0.0f, pR = 0.0f;
    for (int i = a; i < b && i < (int)eL.size(); ++i) {
      float v = std::abs(eL[i]);
      if (v > pL) pL = v;
      if (channels >= 2 && i < (int)eR.size()) {
        float u = std::abs(eR[i]);
        if (u > pR) pR = u;
      }
    }
    pv->envL[w] = pL;
    if (channels >= 2) pv->envR[w] = pR;
  }
  float mx = 0.0f;
  for (int w = 0; w < kWindows; ++w) {
    if (pv->envL[w] > mx) mx = pv->envL[w];
    if (channels >= 2 && pv->envR[w] > mx) mx = pv->envR[w];
  }
  if (mx > 0.0f)
    for (int w = 0; w < kWindows; ++w) {
      pv->envL[w] /= mx;
      if (channels >= 2) pv->envR[w] /= mx;
    }
  return pv;
}

}  // namespace

namespace {

// Derive a slot's WORKING IR from its PRISTINE copy + the applied decision
// (F-C: the working data is no longer stored alongside the pristine copy —
// this is the single derivation point). Drop the first `trim` leading
// samples (the applied auto-align trim; clamped so at least one sample
// remains) and apply the `invert` polarity sign (baseInverted_ != alignFlip_
// at the call site). Message thread only (engine build / export / preview).
void deriveWorkingIr(const std::vector<float>& orig, int trim, bool invert,
                     std::vector<float>& out) {
  const int n = static_cast<int>(orig.size());
  const int t = std::min(std::max(trim, 0), n > 0 ? n - 1 : 0);
  out.assign(orig.begin() + t, orig.end());
  if (invert)
    for (float& v : out) v = -v;
}

//=============================================================================
// S1 (long-IR tail resample — same fix as ConvolutionReverb.cpp's copy):
// resample one channel of the working kernel from the FILE rate to the
// ENGINE rate, using EXACTLY the recipe JUCE's Convolution applies
// internally (juce_Convolution.cpp resampleImpulseResponse: MemoryAudioSource
// + ResamplingAudioSource over it, finalSize = round(n / (srcRate/destRate))).
// Resampling the WHOLE kernel with the same filter before the head/tail split
// keeps the head's character identical to JUCE-resampling it and makes head
// and tail continuous — the tail then honours BudgetConvolver's "already
// re-sampled to the engine rate" contract instead of playing at the wrong
// speed/pitch whenever fileRate != rate_.
void resampleKernelChannel(std::vector<float>& ch, double srcRate,
                           double destRate) {
  if (ch.empty() || juce::approximatelyEqual(srcRate, destRate))
    return;
  const int n = static_cast<int>(ch.size());
  juce::AudioBuffer<float> original(1, n);
  original.copyFrom(0, 0, ch.data(), n);

  juce::MemoryAudioSource memorySource(original, false);
  juce::ResamplingAudioSource resamplingSource(&memorySource, false, 1);
  const double factorReading = srcRate / destRate;
  const int finalSize =
      juce::roundToInt(juce::jmax(1.0, n / factorReading));
  resamplingSource.setResamplingRatio(factorReading);
  resamplingSource.prepareToPlay(finalSize, srcRate);

  juce::AudioBuffer<float> result(1, finalSize);
  resamplingSource.getNextAudioBlock(
      juce::AudioSourceChannelInfo(&result, 0, finalSize));

  ch.resize(static_cast<size_t>(finalSize));
  std::copy(result.getReadPointer(0), result.getReadPointer(0) + finalSize,
            ch.begin());
}

// Subtract the window mean so a DC offset can't inflate the correlation at
// every lag (realign()'s mean correlation — a raw sum of two offset windows
// correlates at every lag). Message thread only.
void meanSubtract(std::vector<float>& v) {
  if (v.empty()) return;
  double m = 0.0;
  for (float x : v) m += x;
  const float f = static_cast<float>(m / static_cast<double>(v.size()));
  for (float& x : v) x -= f;
}

// `w`-tap boxcar low-pass (moving average, out-of-place: an in-place run
// would consume inputs its own overwrites already destroyed). Anti-aliases a
// signal BEFORE a 1/w stride decimation, so content above the decimated
// Nyquist cannot fold back into the coarse window (realign()'s coarse pass;
// the NoiseBurst comment in cabinet_tests.cpp documents the hazard). Edge
// taps average only the samples that exist. Message thread only.
void boxcarLowpass(const std::vector<float>& in, std::vector<float>& out,
                   int w) {
  out.assign(in.size(), 0.0f);
  for (size_t i = 0; i < in.size(); ++i) {
    const size_t lo = (i >= (size_t)w) ? i - (size_t)w + 1 : 0;
    float s = 0.0f;
    for (size_t j = lo; j <= i; ++j) s += in[j];
    out[i] = s / static_cast<float>(i - lo + 1);
  }
}

}  // namespace

bool IRCabinet::loadBuffer(int i, const juce::AudioBuffer<float>& src,
                           double srcRate, bool phaseInvert,
                           juce::String* error, juce::String name) {
  SlotState* s = const_cast<SlotState*>(slot(i));
  if (s == nullptr) {
    if (error)
      *error = "Unknown cabinet slot";
    return false;
  }
  const int n = src.getNumSamples();
  if (n <= 0 || srcRate <= 0.0)
    s->lastError = "Empty IR or invalid sample rate";
  else if (static_cast<double>(n) / srcRate > kMaxIrSeconds)
    s->lastError = juce::String(static_cast<double>(n) / srcRate, 1) +
                   " s exceeds the " +
                   juce::String(static_cast<int>(kMaxIrSeconds)) + " s IR cap";
  else {
    // Fold into the CANDIDATE data first: the slot's raw fields commit only
    // once the engine build succeeds, so a failed build cannot leave
    // kernelPreview()/irSeconds()/exportBlendedIr() reporting an IR the
    // serving engine isn't playing.
    const int ch = std::min(src.getNumChannels(), 4);
    std::vector<float> cL, cR;
    cL.assign(n, 0.0f);
    cR.assign(n, 0.0f);
    const float* p0 = src.getReadPointer(0);
    const float* p1 = (ch >= 2) ? src.getReadPointer(1) : nullptr;
    const float* p2 = (ch >= 3) ? src.getReadPointer(2) : nullptr;
    const float* p3 = (ch >= 4) ? src.getReadPointer(3) : nullptr;
    if (ch == 1) {
      for (int i2 = 0; i2 < n; ++i2)
        cL[i2] = cR[i2] = p0[i2];
    } else {
      const float inv = 1.0f / std::sqrt(2.0f);
      for (int i2 = 0; i2 < n; ++i2) {
        // Quad law (JUCE would read c0/c1 and drop the rear pair):
        //   L = (c0 + c2)/sqrt(2),  R = (c1 + c3)/sqrt(2)
        cL[i2] = (p2 != nullptr) ? (p0[i2] + p2[i2]) * inv : p0[i2];
        cR[i2] = (p1 != nullptr)
                          ? ((p3 != nullptr) ? (p1[i2] + p3[i2]) * inv : p1[i2])
                          : p0[i2];
      }
    }
    SlotState cand;
    cand.origL_ = std::move(cL);
    cand.origR_ = std::move(cR);
    cand.rawCh_ = ch;
    cand.rawRate_ = srcRate;
    cand.baseInverted_ = phaseInvert;
    cand.name = name;
    std::shared_ptr<State> next;
    if (rate_.load() > 0.0) {
      // Prepared already -> take it live. A failed build must not silence
      // an engine that was serving: keep the previous state AND the previous
      // fields (the commit below never runs).
      next = makeSlotState(cand.origL_, cand.origR_, /*trim=*/0,
                           /*invert=*/cand.baseInverted_, cand.rawCh_,
                           cand.rawRate_, &cand.lastError);
      if (next == nullptr) {
        s->lastError = cand.lastError;  // makeSlotState set it on the candidate
        if (error)
          *error = s->lastError;
        return false;
      }
    }
    // Commit: the pristine copies (the ONLY stored waveform — realign()
    // re-derives its decision from these on every run) + the load-time
    // invert + a reset auto-align decision. The working IR is derived from
    // these on demand (deriveWorkingIr), never stored.
    s->origL_ = std::move(cand.origL_);
    s->origR_ = std::move(cand.origR_);
    s->rawCh_ = ch;
    s->rawRate_ = srcRate;
    s->baseInverted_ = phaseInvert;
    s->alignTrim_ = 0;
    s->alignFlip_ = false;
    s->name = name;
    s->lastError.clear();
    if (next != nullptr) {
      const juce::ScopedLock lock(stateLock_);
      s->state = std::move(next);
    }

    // Auto phase-align (reference ParallelIRAlignment): when both slots now
    // hold IRs, offset-align them (trim the later one's pre-onset samples to
    // the earlier onset, auto-polarity). Runs on the message thread at load;
    // the convolvers are rebuilt so the aligned IRs take effect.
    if (autoAlign_)
      realign();
  }

  if (error)
    *error = s->lastError;
  return s->lastError.isEmpty() && s->workingLength() > 0;
}

void IRCabinet::setBlend(double b) {
  const float v = static_cast<float>(juce::jlimit(0.0, 1.0, b));
  blend_ = v;
  blendSmoother_.setTargetValue(v);
}

void IRCabinet::setSlotLevel(int i, double g) {
  SlotState* s = const_cast<SlotState*>(slot(i));
  if (s == nullptr)
    return;
  // Store the Level mirror: prepare() re-seeds the gain smoother from it, so
  // the level survives a rate change / preset re-prepare.
  s->level01_ = juce::jlimit(0.0, 1.0, g);
  gainSmoother_[i].setTargetValue(
      juce::Decibels::decibelsToGain(
          static_cast<float>(gainToDb(s->level01_))));
}

// ---------------------------------------------------------------- per-IR post-chain (user m03705/m03712)
// Re-sets a slot's 6-band filter coefficients from its current 0..1 param
// targets + the engine rate. Message-thread only; O(1) per band. The new
// handles are packed into an immutable BandCoeffs snapshot and swapped under
// stateLock_ — the Filter members are published on the audio thread in
// process() (IIR::Coefficients::Ptr is non-atomic; the message thread must
// never assign it on a Filter directly while audio may be mid-sample).
void IRCabinet::rebuildFilters(int i) {
  SlotState* s = const_cast<SlotState*>(slot(i));
  if (s == nullptr) return;
  const double curRate = rate_.load();
  const double rate = curRate > 0.0 ? curRate : 48000.0;
  // The param mirrors are std::atomic (message-thread writes, audio-thread
  // block snapshot); load them into plain locals once — std::pow can't take
  // an atomic<double> argument.
  const double smooth01 = s->smooth01_.load();
  const double hp01 = s->hp01_.load();
  const double lp01 = s->lp01_.load();
  const double low01 = s->low01_.load();
  const double mid01 = s->mid01_.load();
  const double high01 = s->high01_.load();
  // Band corners (0..1 knob -> physical). Smooth/LP full-open at 1.0 (none);
  // HP full-open at 0.0; Low/Mid/High 0 dB at 0.5 (the 3-band EQ).
  const double smoothFreq = 5000.0 * std::pow(24000.0 / 5000.0, smooth01);
  const double hpFreq = 20.0 * std::pow(5000.0 / 20.0, hp01);
  const double lpFreq = 200.0 * std::pow(20000.0 / 200.0, lp01);
  // The JUCE IIR Coefficients::make{Low,High}Shelf/makePeakFilter take a
  // LINEAR gainFactor (1.0 = 0 dB), NOT dB (m03413-era bug): 0.5 knob -> 0 dB
  // -> gain 1.0 = flat.
  const float lowGain =
      static_cast<float>(juce::Decibels::decibelsToGain(static_cast<float>(-12.0 + 24.0 * low01)));
  const float midGain =
      static_cast<float>(juce::Decibels::decibelsToGain(static_cast<float>(-12.0 + 24.0 * mid01)));
  const float highGain =
      static_cast<float>(juce::Decibels::decibelsToGain(static_cast<float>(-12.0 + 24.0 * high01)));
  // Assign the new coefficients WITHOUT reset(): the snapshot swap above
  // preserves the Filters' delay-line state (see the block comment).
  const auto coSmooth =
      juce::dsp::IIR::Coefficients<float>::makeLowPass(rate, static_cast<float>(smoothFreq), 0.7071f);
  const auto coHp =
      juce::dsp::IIR::Coefficients<float>::makeHighPass(rate, static_cast<float>(hpFreq), 0.7071f);
  const auto coLow =
      juce::dsp::IIR::Coefficients<float>::makeLowShelf(rate, 200.0f, 0.7071f, lowGain);
  const auto coMid =
      juce::dsp::IIR::Coefficients<float>::makePeakFilter(rate, 1000.0f, 1.0f, midGain);
  const auto coHigh =
      juce::dsp::IIR::Coefficients<float>::makeHighShelf(rate, 4000.0f, 0.7071f, highGain);
  const auto coLp =
      juce::dsp::IIR::Coefficients<float>::makeLowPass(rate, static_cast<float>(lpFreq), 0.7071f);
  const juce::dsp::IIR::Coefficients<float>::Ptr bands[6] =
      {coSmooth, coHp, coLow, coMid, coHigh, coLp};
  // Build the snapshot LOCALLY, then swap it under stateLock_: process()
  // copies the shared_ptr under the same lock and publishes the handles onto
  // the audio-thread-private Filters once per block. No reset() anywhere —
  // the filter's delay-line state is a separate member, so it carries across
  // the swap and a knob move is a smooth transition (the old reset() zeroed
  // that state on every move — the click the user heard, m03413).
  auto snap = std::make_shared<BandCoeffs>();
  for (int b = 0; b < 6; ++b)
    snap->b[b] = bands[b];
  {
    const juce::ScopedLock lock(stateLock_);
    s->bandsSnap = std::move(snap);
  }
}

void IRCabinet::setSlotPan(int i, double p) {
  SlotState* s = const_cast<SlotState*>(slot(i));
  if (s == nullptr) return;
  s->pan01_ = juce::jlimit(0.0, 1.0, p);
  // Hard pan (unity at centre — the test + the reference expect the L channel
  // to be the full wet at the default): full on its side, linear to the other.
  const float pan = static_cast<float>(s->pan01_);
  const float gL = (pan <= 0.5f) ? 1.0f : 2.0f * (1.0f - pan);
  const float gR = (pan >= 0.5f) ? 1.0f : 2.0f * pan;
  panSmoother_[i][0].setTargetValue(gL);
  panSmoother_[i][1].setTargetValue(gR);
}
void IRCabinet::setSlotSmooth(int i, double f) {
  SlotState* s = const_cast<SlotState*>(slot(i));
  if (s == nullptr) return;
  s->smooth01_.store(juce::jlimit(0.0, 1.0, f), std::memory_order_relaxed);
  rebuildFilters(i);
}
void IRCabinet::setSlotLowpass(int i, double f) {
  SlotState* s = const_cast<SlotState*>(slot(i));
  if (s == nullptr) return;
  s->lp01_.store(juce::jlimit(0.0, 1.0, f), std::memory_order_relaxed);
  rebuildFilters(i);
}
void IRCabinet::setSlotHighpass(int i, double f) {
  SlotState* s = const_cast<SlotState*>(slot(i));
  if (s == nullptr) return;
  s->hp01_.store(juce::jlimit(0.0, 1.0, f), std::memory_order_relaxed);
  rebuildFilters(i);
}
void IRCabinet::setSlotEqLow(int i, double f) {
  SlotState* s = const_cast<SlotState*>(slot(i));
  if (s == nullptr) return;
  s->low01_.store(juce::jlimit(0.0, 1.0, f), std::memory_order_relaxed);
  rebuildFilters(i);
}
void IRCabinet::setSlotEqMid(int i, double f) {
  SlotState* s = const_cast<SlotState*>(slot(i));
  if (s == nullptr) return;
  s->mid01_.store(juce::jlimit(0.0, 1.0, f), std::memory_order_relaxed);
  rebuildFilters(i);
}
void IRCabinet::setSlotEqHigh(int i, double f) {
  SlotState* s = const_cast<SlotState*>(slot(i));
  if (s == nullptr) return;
  s->high01_.store(juce::jlimit(0.0, 1.0, f), std::memory_order_relaxed);
  rebuildFilters(i);
}
void IRCabinet::setSlotPunch(int i, double p) {
  SlotState* s = const_cast<SlotState*>(slot(i));
  if (s == nullptr) return;
  s->punch01_ = juce::jlimit(0.0, 1.0, p);
  punchSmoother_[i].setTargetValue(static_cast<float>(s->punch01_));
}
void IRCabinet::setSlotParams(int i, double pan01, double smooth01, double lp01,
                              double hp01, double low01, double mid01,
                              double high01, double punch01) {
  SlotState* s = const_cast<SlotState*>(slot(i));
  if (s == nullptr) return;
  s->pan01_ = juce::jlimit(0.0, 1.0, pan01);
  s->smooth01_.store(juce::jlimit(0.0, 1.0, smooth01), std::memory_order_relaxed);
  s->lp01_.store(juce::jlimit(0.0, 1.0, lp01), std::memory_order_relaxed);
  s->hp01_.store(juce::jlimit(0.0, 1.0, hp01), std::memory_order_relaxed);
  s->low01_.store(juce::jlimit(0.0, 1.0, low01), std::memory_order_relaxed);
  s->mid01_.store(juce::jlimit(0.0, 1.0, mid01), std::memory_order_relaxed);
  s->high01_.store(juce::jlimit(0.0, 1.0, high01), std::memory_order_relaxed);
  s->punch01_ = juce::jlimit(0.0, 1.0, punch01);
  const float pan = static_cast<float>(s->pan01_);
  const float gL = (pan <= 0.5f) ? 1.0f : 2.0f * (1.0f - pan);
  const float gR = (pan >= 0.5f) ? 1.0f : 2.0f * pan;
  panSmoother_[i][0].setTargetValue(gL);
  panSmoother_[i][1].setTargetValue(gR);
  rebuildFilters(i);
  punchSmoother_[i].setTargetValue(static_cast<float>(s->punch01_));
}

// The Punch reference miking IR (user m02638): a synthesized short (~2.5 ms)
// close-mic profile — a fast-decaying impulse with a bright high-frequency
// lift + a slight L/R asymmetry. Same role as Cabinetron's FRED.wav (a
// reference miking IR blended by the per-slot Punch knob); the exact FRED.wav
// asset is not shipped, so this is a stand-in profile.
std::shared_ptr<IRCabinet::State> IRCabinet::makePunchState(double rate) const {
  const int len = std::max(64, static_cast<int>(std::lround(0.0025 * rate)));
  juce::AudioBuffer<float> ir(2, len);
  ir.clear();
  const double decay = -rate / (0.0025 * 3.0);  // ~3x the impulse length to ~0
  for (int i = 0; i < len; ++i) {
    const float v = static_cast<float>(std::exp(i / rate * decay));
    const float vNext = (i + 1 < len)
                            ? static_cast<float>(std::exp((i + 1) / rate * decay))
                            : 0.0f;
    const float bright = v - 0.5f * vNext;  // first-difference high-shelf
    ir.setSample(0, i, bright);
    ir.setSample(1, i, 0.8f * bright);  // slight L/R asymmetry (a panned mic)
  }
  auto st = std::make_shared<State>();
  st->conv = std::make_unique<juce::dsp::Convolution>();
  st->conv->loadImpulseResponse(
      std::move(ir), rate, juce::dsp::Convolution::Stereo::yes,
      juce::dsp::Convolution::Trim::no, juce::dsp::Convolution::Normalise::yes);
  st->conv->prepare({static_cast<float>(rate), (int)kIrConvolverMaxBlockSize, 2});
  st->irCh = 2;
  st->fullLengthSamples = len;
  return st;
}

void IRCabinet::realign() {
  const auto* a = slot(0);
  const auto* b = slot(1);
  if (a == nullptr || b == nullptr) return;
  if (a->workingLength() <= 0 || b->workingLength() <= 0) return;
  if (a->rawRate_ <= 0.0 || b->rawRate_ <= 0.0) return;
  // The offset is in samples; a rate mismatch is a resample, not an offset.
  if (std::abs(a->rawRate_ - b->rawRate_) > 1.0) {
    lastAlignOffset_ = 0;
    return;
  }
  const double rate = a->rawRate_;
  const int maxOff = (int)std::lround(0.003 * rate);  // 3 ms cap (Phase Time max)
  if (maxOff < 1) return;

  // The decision is a pure function of the PRISTINE copies (origL_/origR_,
  // set at load, never trimmed / flipped): re-running realign() — a reload,
  // the Align toggle re-run — re-derives the same offset + flip instead of
  // acting on data a previous run already trimmed / flipped.

  // Transient window: the first ~100 ms (the cone thump drives the align; the
  // resonant tail doesn't), downsampled 1/8 for the coarse search.
  const int ds = 8;
  const int winRaw = (int)std::lround(0.1 * rate);
  const int lenA = (int)a->origL_.size();
  const int lenB = (int)b->origL_.size();
  const int winLen = std::min(winRaw, std::min(lenA, lenB)) / ds;
  if (winLen < ds) {
    lastAlignOffset_ = 0;
    return;
  }

  // Mono mid (signed — the sign carries the polarity) of each, anti-aliased
  // before the 1/ds stride: a plain stride decimation aliases everything
  // above the decimated Nyquist (rate/16) back into the coarse window, which
  // can move the coarse peak beyond the fine pass's +/-ds recovery. An 8-tap
  // boxcar (length ds — matched to the decimation factor) is the cheap LP;
  // message thread only, so the simple O(8n) accumulation is fine.
  const int winFull = std::min(winRaw, std::min(lenA, lenB));
  std::vector<float> fa(winFull), fb(winFull);
  for (int i = 0; i < winFull; ++i) {
    fa[i] = 0.5f * (a->origL_[i] + a->origR_[i]);
    fb[i] = 0.5f * (b->origL_[i] + b->origR_[i]);
  }
  std::vector<float> faa(winFull), fbb(winFull);
  boxcarLowpass(fa, faa, ds);
  boxcarLowpass(fb, fbb, ds);
  std::vector<float> da(winLen), db(winLen);
  for (int i = 0; i < winLen; ++i) {
    const int ri = i * ds;
    da[i] = faa[ri];
    db[i] = fbb[ri];
  }
  // Mean-subtract both windows: a DC offset would otherwise inflate every
  // lag's raw sum (the correlation below is a mean correlation). Order vs the
  // boxcar does not matter: the boxcar is linear and DC-preserving, so
  // boxcar(x - mean) and boxcar(x) differ only by that DC constant the mean
  // subtraction removes either way.
  meanSubtract(da);
  meanSubtract(db);

  // Bounded cross-correlation: lag L means B's features are L*ds raw samples
  // after A's. Track the max |acc| (magnitude) and the sign of that peak --
  // the magnitude finds the offset even when the two IRs are inverted (a
  // negative peak would otherwise lose to the zero uncorrelated lags), and the
  // sign carries the relative polarity. Each lag's sum is divided by its
  // overlap count (lags with less overlap are no longer systematically
  // favoured), and a tie prefers the strictly smaller |lag|; an exact +/-k
  // tie keeps the earlier-scanned (negative) lag — deterministic, and the
  // same answer the plain scan order alone would give.
  const int maxOffDs = std::min(maxOff / ds, winLen - 1);
  double bestMag = -1.0;
  double bestSign = 1.0;
  int bestLag = 0;
  for (int lag = -maxOffDs; lag <= maxOffDs; ++lag) {
    const int startA = (lag < 0) ? -lag : 0;
    const int startB = (lag > 0) ? lag : 0;
    const int count = winLen - std::max(startA, startB);
    if (count <= 0) continue;
    double acc = 0.0;
    for (int i = 0; i < count; ++i)
      acc += (double)da[startA + i] * db[startB + i];
    const double mag = std::abs(acc) / count;
    if (mag > bestMag
        || (mag == bestMag && std::abs(lag) < std::abs(bestLag))) {
      bestMag = mag;
      bestSign = (acc < 0.0) ? -1.0 : 1.0;
      bestLag = lag;
    }
  }

  // The coarse pass is decimated 1/ds, so its peak is quantised to ds raw
  // samples. Re-correlate at FULL rate over +/-ds around the coarse peak
  // (the same mean-correlation metric): the applied offset gets 1-sample
  // (integer) resolution.
  const int coarseLag = bestLag * ds;
  meanSubtract(fa);
  meanSubtract(fb);
  const int lo = std::max(-maxOff, coarseLag - ds);
  const int hi = std::min(maxOff, coarseLag + ds);
  double fineMag = -1.0;
  double fineSign = bestSign;
  int fineLag = coarseLag;
  for (int lag = lo; lag <= hi; ++lag) {
    const int startA = (lag < 0) ? -lag : 0;
    const int startB = (lag > 0) ? lag : 0;
    const int count = winFull - std::max(startA, startB);
    if (count <= 0) continue;
    double acc = 0.0;
    for (int i = 0; i < count; ++i)
      acc += (double)fa[startA + i] * fb[startB + i];
    const double mag = std::abs(acc) / count;
    if (mag > fineMag
        || (mag == fineMag && std::abs(lag) < std::abs(fineLag))) {
      fineMag = mag;
      fineSign = (acc < 0.0) ? -1.0 : 1.0;
      fineLag = lag;
    }
  }
  const int Lraw = fineLag;  // B relative to A, raw samples

  // Target slot: the LATER one for an offset (its pre-onset samples are the
  // ones to trim); for a pure polarity flip (no offset) flip A so B stays the
  // reference. Trim drops only leading pre-transient samples -> zero latency.
  const int target = (Lraw != 0) ? (Lraw > 0 ? 1 : 0) : 0;
  const int targetLen = (target == 0) ? lenA : lenB;
  const int trim = std::min(std::abs(Lraw), targetLen - 1);
  // Auto-polarity: a negative peak means the two (pristine) IRs are inverted;
  // the flip is applied ON TOP of the slot's load-time invert (baseInverted_)
  // — re-derived every run, never toggled (idempotent).
  const bool flip = fineSign < 0.0;

  // Apply per slot. The decision (trim + flip) is stored per slot and the
  // working IR is derived from the PRISTINE data + the decision on every
  // build (deriveWorkingIr) — a previous run can never compound, and a slot
  // whose stored decision already matches is skipped. The engine is rebuilt
  // FIRST — the stored decision commits only when the build succeeds (a
  // failed build keeps the previous decision + engine pair intact instead of
  // desyncing kernelPreview()/irSeconds()/exportBlendedIr() from what
  // plays). Below the engine rate there is no engine to keep in step, so the
  // decision commits and a later prepare() builds from it.
  bool allCommitted = true;
  for (int i = 0; i < kNumSlots; ++i) {
    SlotState& s = slots_[i];
    const bool isTarget = (i == target);
    const int trimNow = isTarget ? trim : 0;
    const bool flipNow = isTarget && flip;
    if (s.alignTrim_ == trimNow && s.alignFlip_ == flipNow)
      continue;  // this slot already serves the decision — nothing to rebuild
    const bool cInv = (s.baseInverted_ != flipNow);
    if (rate_.load() > 0.0) {
      juce::String buildErr;
      auto next = makeSlotState(s.origL_, s.origR_, trimNow, cInv, s.rawCh_,
                                s.rawRate_, &buildErr);
      if (next == nullptr) {
        s.lastError = buildErr;  // keep the previous decision + engine
        allCommitted = false;
        continue;
      }
      s.alignTrim_ = trimNow;
      s.alignFlip_ = flipNow;
      const juce::ScopedLock lock(stateLock_);
      s.state = std::move(next);
    } else {
      s.alignTrim_ = trimNow;
      s.alignFlip_ = flipNow;
    }
  }
  // Commit the reported offset only once the decision has actually committed
  // (the commit-after-build law loadBuffer follows): a failed engine rebuild
  // leaves lastAlignOffset_ at its previous value, so the reported offset
  // never runs ahead of the serving engines.
  if (allCommitted)
    lastAlignOffset_ = Lraw;
}

juce::String IRCabinet::exportBlendedIr(const juce::File& file,
                                        double sampleRate, int bits,
                                        juce::String* error) {
  // The normalised IR a slot's convolver uses: the DERIVED working IR
  // (pristine + align trim + polarity, the same derivation the engine build
  // runs) * 0.125/sqrt(max ch sum2) — the exact factor both engine paths
  // apply, so the export is the block's true effective impulse response.
  auto normIr = [this](int i) -> juce::AudioBuffer<float> {
    const auto* s = slot(i);
    if (s == nullptr || s->workingLength() <= 0) return {};
    std::vector<float> eL, eR;
    deriveWorkingIr(s->origL_, s->alignTrim_,
                    s->baseInverted_ != s->alignFlip_, eL);
    deriveWorkingIr(s->origR_, s->alignTrim_,
                    s->baseInverted_ != s->alignFlip_, eR);
    const int len = static_cast<int>(eL.size());
    double sL = 0.0, sR = 0.0;
    for (int k = 0; k < len; ++k) {
      sL += (double)eL[k] * eL[k];
      sR += (double)eR[k] * eR[k];
    }
    const float f =
        (std::max(sL, sR) < 1e-8) ? 1.0f
                                  : static_cast<float>(0.125 / std::sqrt(std::max(sL, sR)));
    for (int k = 0; k < len; ++k) {
      eL[k] *= f;
      eR[k] *= f;
    }
    juce::AudioBuffer<float> ir(2, len);
    ir.copyFrom(0, 0, eL.data(), len);
    ir.copyFrom(1, 0, eR.data(), len);
    return ir;
  };
  auto na = normIr(0);
  auto nb = normIr(1);
  const bool ha = na.getNumSamples() > 0;
  const bool hb = nb.getNumSamples() > 0;
  if (!ha && !hb) {
    if (error)
      *error = "No IR loaded to export";
    return {};
  }
  if (sampleRate <= 0.0) {
    // The two slots can be different rates; export at the higher so the
    // better IR isn't downsampled.
    const double ra = ha ? slot(0)->rawRate_ : 0.0;
    const double rb = hb ? slot(1)->rawRate_ : 0.0;
    sampleRate = std::max(ra, rb);
  }
  if (sampleRate <= 0.0) {
    if (error)
      *error = "No valid sample rate";
    return {};
  }

  // Lanczos resample each to the export rate (A=12 — the house filter size,
  // the same dsp::LanczosResampler<float,2,12> instantiation
  // ChainDomain.h's ChainBoundaryResampler uses). Linear interpolation is a
  // poor resampling filter — it leaves interpolation images above the old
  // Nyquist on upsampling, aliases on downsampling, and droops toward the top
  // of the band; the export is the block's delivered IR, so it gets the good
  // bandlimited resampler. Message-thread offline only — the RT path
  // never touches this. Timing note (verified empirically): the vendored
  // kernel carries a fixed one-sample lag, so a resampled tap lands ~1 sample
  // later than the ideal input position Q*inRate/outRate (~21 us at 48k; the
  // main lobe peaks at 0.91875*110-1 = 100.06 for a 100-sample tap). Same
  // instantiation as ChainBoundaryResampler, so the export's timing matches
  // what the block actually delivers.
  auto resample = [](const juce::AudioBuffer<float>& in, double inRate,
                    double outRate) -> juce::AudioBuffer<float> {
    if (in.getNumSamples() <= 0) return {};
    if (std::abs(inRate - outRate) < 1.0) return in;
    const int outLen = (int)std::lround((double)in.getNumSamples() * outRate / inRate);
    if (outLen <= 0) return {};
    // normIr always yields a 2-channel buffer, matching NCHANS=2. The
    // resampler holds a 131072*2*2-float (~2 MB) input buffer — heap, not
    // stack. It is a streaming polyphase engine: push input / pop output
    // interleaved so the circular buffer never laps unread data (any IR
    // length), and drain with silence once the IR is exhausted so the
    // filter's last ~A+1 taps still emit the tail.
    juce::AudioBuffer<float> out(2, outLen);
    out.clear();
    auto rs = std::make_unique<dsp::LanczosResampler<float, 2, 12>>(
        (float)inRate, (float)outRate);
    constexpr size_t kPush = 4096;  // << the 131072-sample circular buffer
    std::vector<float> zeros(kPush, 0.0f);
    const size_t inLen = (size_t)in.getNumSamples();
    const size_t want = (size_t)outLen;
    size_t inPos = 0, outPos = 0;
    while (outPos < want) {
      const float* src[2];
      size_t nPush;
      const bool real = (inPos < inLen);
      if (real) {
        nPush = std::min(kPush, inLen - inPos);
        src[0] = in.getReadPointer(0) + inPos;
        src[1] = in.getReadPointer(1) + inPos;
      } else {
        nPush = kPush;  // drain: flush the filter with silence
        src[0] = zeros.data();
        src[1] = zeros.data();
      }
      // PushBlock reads its inputs only; the normalized IR is const.
      float* srcMut[2] = {const_cast<float*>(src[0]), const_cast<float*>(src[1])};
      rs->PushBlock(srcMut, nPush);
      if (real)
        inPos += nPush;
      float* dst[2] = {out.getWritePointer(0) + outPos,
                       out.getWritePointer(1) + outPos};
      outPos += rs->PopBlock(dst, want - outPos);
    }
    return out;
  };
  auto ra = resample(na, ha ? slot(0)->rawRate_ : sampleRate, sampleRate);
  auto rb = resample(nb, hb ? slot(1)->rawRate_ : sampleRate, sampleRate);

  const int len = std::max(ra.getNumSamples(), rb.getNumSamples());
  if (len <= 0) {
    if (error)
      *error = "Empty IR";
    return {};
  }
  const int ch = 2;
  juce::AudioBuffer<float> eff(ch, len);
  eff.clear();
  const float b = static_cast<float>(blend_);
  const float gA = gainSmoother_[0].getTargetValue();
  const float gB = gainSmoother_[1].getTargetValue();
  for (int c = 0; c < ch; ++c) {
    for (int i = 0; i < len; ++i) {
      const float a = (ha && i < ra.getNumSamples())
                          ? ra.getSample(std::min(c, ra.getNumChannels() - 1), i) * gA
                          : 0.0f;
      const float bv = (hb && i < rb.getNumSamples())
                           ? rb.getSample(std::min(c, rb.getNumChannels() - 1), i) * gB
                           : 0.0f;
      eff.setSample(c, i, a * (1.0f - b) + bv * b);
    }
  }

  // WAV straight to the destination through a FileOutputStream (the house
  // pattern from exportConvIr): WavAudioFormat + createWriterFor(base, opts)
  // + writeFromAudioSampleBuffer; the writer's destructor flushes the RIFF
  // header back over the data. A failed write leaves a truncated file, so
  // remove it on error.
  const int outBits = juce::jlimit(16, 32, bits);
  file.getParentDirectory().createDirectory();
  std::unique_ptr<juce::OutputStream> stream(file.createOutputStream());
  if (stream == nullptr) {
    if (error)
      *error = "Could not open " + file.getFileName() + " for writing";
    return {};
  }
  {
    auto base = std::unique_ptr<juce::OutputStream>(stream.release());
    juce::WavAudioFormat fmt;
    juce::AudioFormatWriterOptions opts;
    opts = opts.withSampleRate(sampleRate).withNumChannels(ch).withBitsPerSample(outBits);
    auto writer = fmt.createWriterFor(base, opts);
    if (writer == nullptr) {
      file.deleteFile();
      if (error)
        *error = "WAV writer unavailable";
      return {};
    }
    const bool wOk = writer->writeFromAudioSampleBuffer(eff, 0, eff.getNumSamples());
    if (!wOk) {
      file.deleteFile();
      if (error)
        *error = "Failed to write " + file.getFileName();
      return {};
    }
  }
  return file.getFullPathName();
}

std::shared_ptr<IRCabinet::State> IRCabinet::makeSlotState(
    const std::vector<float>& origL, const std::vector<float>& origR, int trim,
    bool invert, int rawCh, double fileRateIn, juce::String* error) const {
  const int pristineLen = static_cast<int>(origL.size());
  const int trimClamped = std::min(std::max(trim, 0),
                                   pristineLen > 0 ? pristineLen - 1 : 0);
  if (pristineLen <= 0 || pristineLen - trimClamped <= 0) {
    if (error)
      *error = "No IR loaded";
    return nullptr;
  }
  const double rate = rate_.load();
  if (rate <= 0.0) {
    if (error)
      *error = "Not prepared (call prepare with the sample rate first)";
    return nullptr;
  }

  const double fileRate = fileRateIn > 0.0 ? fileRateIn : rate;
  const int outLen = pristineLen - trimClamped;

  // Derive the WORKING IR from the pristine copy (F-C: no stored working
  // duplicate): drop the applied align trim, then apply the polarity sign
  // (offline sign flip; the zero-latency equivalent of the cabinet's phase
  // alignment, which its delay form is not allowed to add latency for).
  std::vector<float> eL, eR;
  deriveWorkingIr(origL, trimClamped, invert, eL);
  deriveWorkingIr(origR, trimClamped, invert, eR);

  const int irCh = (rawCh >= 2) ? 2 : 1;  // quad folded to stereo at load
  const int blockSize = kIrConvolverMaxBlockSize;
  const bool longCandidate =
      static_cast<double>(outLen) / fileRate > kShortIrMaxSeconds &&
      outLen > kNonUniformHeadSamples;

  // S1 (same fix as ConvolutionReverb's long path): the split engine consumes
  // the kernel in two pieces. JUCE resamples the HEAD internally
  // (loadImpulseResponse gets the file rate), but BudgetConvolver's contract
  // is that the TAIL is "already re-sampled to the engine rate" — a raw
  // file-rate tail played at the wrong speed/pitch for any fileRate != rate_
  // and stepped against the resampled head. So resample the WHOLE working
  // kernel to the engine rate BEFORE the split (JUCE's own
  // resampleImpulseResponse recipe): both halves are then engine-rate and
  // continuous, and normalisation happens once, POST-resample — the JUCE
  // Normalise::yes order (resample, then calculateNormalisationFactor over
  // the resampled samples).
  std::vector<float> rL, rR; // engine-rate kernel copies (S1)
  const bool resampled =
      longCandidate && !juce::approximatelyEqual(fileRate, rate);
  if (resampled) {
    rL = eL;
    rR = eR;
    resampleKernelChannel(rL, fileRate, rate);
    resampleKernelChannel(rR, fileRate, rate);
  }
  const int engLen = resampled ? static_cast<int>(rL.size()) : outLen;
  // Degenerate guard: a resampled kernel that collapsed to <= headN (only
  // reachable through rounding at the 1.0 s boundary) falls back to the
  // short branch, which hands the file-rate kernel to JUCE wholesale.
  const bool useTail = longCandidate && engLen > kNonUniformHeadSamples;

  std::unique_ptr<juce::dsp::Convolution> conv;
  std::unique_ptr<BudgetConvolver> tail;
  if (useTail) {
    // The engine-rate kernel (S1): the resampled copies when the rates
    // differed, else the file-rate working kernel itself.
    std::vector<float>& engL = resampled ? rL : eL;
    std::vector<float>& engR = resampled ? rR : eR;

    // Long IR: the house split — a plain uniform engine holds the first
    // kNonUniformHeadSamples taps (no delay, same as JUCE's NonUniform
    // head) and a spread-OLA tail holds the rest. JUCE's NonUniform
    // normalises the WHOLE IR with 0.125/sqrt(max ch sum2); apply that
    // exact factor POST-resample (S1) before splitting, then load both
    // engines Normalise::no so the sum is bit-compatible with the old
    // NonUniform.
    const int headN = kNonUniformHeadSamples;
    double sL = 0.0, sR = 0.0;
    for (int i = 0; i < engLen; ++i) {
      sL += static_cast<double>(engL[i]) * engL[i];
      if (irCh >= 2)
        sR += static_cast<double>(engR[i]) * engR[i];
    }
    const double maxS = (irCh >= 2) ? std::max(sL, sR) : sL;
    const float f = (maxS < 1e-8) ? 1.0f
                                  : static_cast<float>(0.125 / std::sqrt(maxS));
    for (int i = 0; i < engLen; ++i) {
      engL[i] *= f;
      if (irCh >= 2)
        engR[i] *= f;
    }

    juce::AudioBuffer<float> hBuf(irCh, headN);
    hBuf.copyFrom(0, 0, engL.data(), headN);
    if (irCh >= 2)
      hBuf.copyFrom(1, 0, engR.data(), headN);
    conv = std::make_unique<juce::dsp::Convolution>();
    // The head is ALREADY engine-rate (S1): pass rate so JUCE neither
    // resamples nor applies a rate-mismatch gain — for matched rates this
    // is the same call as before (JUCE's approximatelyEqual short-circuit).
    conv->loadImpulseResponse(
        std::move(hBuf), rate,
        irCh >= 2 ? juce::dsp::Convolution::Stereo::yes
                  : juce::dsp::Convolution::Stereo::no,
        juce::dsp::Convolution::Trim::no, juce::dsp::Convolution::Normalise::no);
    const int tailLen = engLen - headN;
    const float* tL = engL.data() + headN;
    const float* tR = (irCh >= 2) ? engR.data() + headN : tL;
    tail = std::make_unique<BudgetConvolver>(tL, tR, irCh, tailLen);
    // The tail carries the same +1-frame OLA latency as an old NonUniform:
    // elapse it with one silence frame. The head stays fresh.
    juce::AudioBuffer<float> cold(irCh, kNonUniformHeadSamples);
    cold.clear();
    tail->process(cold);
    conv->prepare(juce::dsp::ProcessSpec{rate,
                                         static_cast<juce::uint32>(blockSize),
                                         static_cast<juce::uint32>(2)});
  } else {
    // Short IR: single JUCE engine, JUCE-normalised.
    conv = std::make_unique<juce::dsp::Convolution>();
    juce::AudioBuffer<float> ir(irCh, outLen);
    ir.copyFrom(0, 0, eL.data(), outLen);
    if (irCh >= 2)
      ir.copyFrom(1, 0, eR.data(), outLen);
    conv->loadImpulseResponse(
        std::move(ir), fileRate,
        irCh >= 2 ? juce::dsp::Convolution::Stereo::yes
                  : juce::dsp::Convolution::Stereo::no,
        juce::dsp::Convolution::Trim::no, juce::dsp::Convolution::Normalise::yes);
    conv->prepare(juce::dsp::ProcessSpec{rate,
                                         static_cast<juce::uint32>(blockSize),
                                         static_cast<juce::uint32>(2)});
  }

  auto st = std::make_shared<State>();
  st->conv = std::move(conv);
  st->tail = std::move(tail);
  st->irCh = irCh;
  // S3-consistent (same as ConvolutionReverb): the engine-rate count —
  // long path = the resampled kernel length; short path = what the JUCE
  // engine reports after its internal resample (== outLen when the rates
  // match).
  st->fullLengthSamples =
      useTail ? engLen : st->conv->getCurrentIRSize();
  return st;
}

void IRCabinet::prepare(double rate) {
  if (rate <= 0.0)
    return;
  const bool rateChanged = (rate_.load() > 0.0 && rate != rate_.load());
  rate_.store(rate, std::memory_order_relaxed);

  // House gain-smooth reset: a sample-rate-anchored ramp length, seeded from
  // each slot's stored Level mirror (0.5 = unity = 0 dB) — NOT a hardcoded
  // unity, so a preset load / rate change re-preparing the block keeps the
  // user's per-slot level; blend at 0 (slot A) until the first setBlend.
  blendSmoother_.reset(rate, 5.0e-3);
  blendSmoother_.setCurrentAndTargetValue(
      static_cast<float>(juce::jlimit(0.0, 1.0, blend_)));
  for (int i = 0; i < kNumSlots; ++i) {
    gainSmoother_[i].reset(rate, 5.0e-3);
    gainSmoother_[i].setCurrentAndTargetValue(
        static_cast<float>(juce::Decibels::decibelsToGain(
            static_cast<float>(gainToDb(
                juce::jlimit(0.0, 1.0, slots_[i].level01_))))));
  }

  // RT scratch (the chain feeds at most kIrConvolverMaxBlockSize frames per
  // call in practice, but the chunk loop bounds every call regardless —
  // size the scratch at the cap, 2 channels).
  wetScratch_[0] = juce::AudioBuffer<float>(2, kIrConvolverMaxBlockSize);
  wetScratch_[1] = juce::AudioBuffer<float>(2, kIrConvolverMaxBlockSize);
  // processSlotInChunks chunk scratch (audio-thread exclusive — sized once
  // here at the chunk cap, reused across chunks and blocks; see the member
  // decl in IRCabinet.h).
  chunkFeed_ = juce::AudioBuffer<float>(2, kIrConvolverMaxBlockSize);
  chunkHead_ = juce::AudioBuffer<float>(2, kIrConvolverMaxBlockSize);
  chunkTail_ = juce::AudioBuffer<float>(2, kIrConvolverMaxBlockSize);

  // Phase delay line (the 0-3 ms "Phase Time", user-approved latency
  // exception m04652): size the circular buffer at the current rate + the
  // output scratch.
  for (int i = 0; i < kNumSlots; ++i) {
    phaseDelay_[i].prepare((int)rate, 2);
    phaseScratch_[i] = juce::AudioBuffer<float>(2, kIrConvolverMaxBlockSize);
  }

  // First run (state == nullptr) or a rate change: a loaded engine was built
  // at the old rate (or not built yet), so each loaded slot rebuilds (hard
  // swap, no crossfade). Mirrors ConvolutionReverb::prepare's
  // `rateChanged || state_ == nullptr` — without the first-run term, a
  // loadBuffer-then-prepare sequence (the test + UI order) never built the
  // engine, because loadBuffer only builds when a rate is already set.
  for (int i = 0; i < kNumSlots; ++i) {
    if (slots_[i].workingLength() > 0 &&
        (rateChanged || slots_[i].state == nullptr)) {
      juce::String buildErr;
      auto next = makeSlotState(slots_[i].origL_, slots_[i].origR_,
                                slots_[i].alignTrim_,
                                slots_[i].baseInverted_ != slots_[i].alignFlip_,
                                slots_[i].rawCh_, slots_[i].rawRate_,
                                &buildErr);
      if (next == nullptr)
        slots_[i].lastError = buildErr;
      if (next != nullptr) {
        const juce::ScopedLock lock(stateLock_);
        slots_[i].state = std::move(next);
      }
    }
  }

  // Per-IR post-chain + Punch: rebuild the IIR coefficients at the new rate,
  // build the Punch reference convolver, + settle the pan/punch smoothers at
  // their current targets (no fade from silence on a rate change).
  rebuildFilters(0);
  rebuildFilters(1);
  for (int i = 0; i < kNumSlots; ++i) {
    // Hard pan (m04061): unity at centre (pan01_==0.5), 1.0 at hard left,
    // 0 at hard right. The SmoothedValue must be set to the ACTUAL pan gain
    // (not getTargetValue(), which is 0.0 at the SmoothedValue default — the
    // wet would be zeroed out on the first prepare). Mirrors setSlotPan.
    const float pan = (float)slots_[i].pan01_;
    panSmoother_[i][0].reset(rate, 5.0e-3);
    panSmoother_[i][0].setCurrentAndTargetValue((pan <= 0.5f) ? 1.0f : 2.0f * (1.0f - pan));
    panSmoother_[i][1].reset(rate, 5.0e-3);
    panSmoother_[i][1].setCurrentAndTargetValue((pan >= 0.5f) ? 1.0f : 2.0f * pan);
    punchSmoother_[i].reset(rate, 5.0e-3);
    punchSmoother_[i].setCurrentAndTargetValue(punchSmoother_[i].getTargetValue());
  }
  punchState_ = makePunchState(rate);
  punchScratch_ = juce::AudioBuffer<float>(2, kIrConvolverMaxBlockSize);
}

// audio thread: run one slot engine (head + optional tail) over `in`, writing
// the wet to `out` (same channel count, 1 or 2). Chunked at
// kIrConvolverMaxBlockSize so the host block promise can't inflate
// per-callback cost (house CPU law). Mono input: JUCE's head runs the L
// kernel; a stereo tail is fed the lane duplicated into both engine channels
// (the tail's house contract — it reads in[c] for every engine channel) and
// channel 0 is taken back. The chunk scratch (chunkFeed_/chunkHead_/
// chunkTail_) is sized once in prepare() and reused across chunks and blocks
// through non-owning views — no per-chunk heap allocation on the audio thread.
void IRCabinet::processSlotInChunks(juce::dsp::Convolution& head,
                                    BudgetConvolver* tail,
                                    const juce::AudioBuffer<float>& in,
                                    juce::AudioBuffer<float>& out, int n,
                                    int ch, int engineCh) {
  if (tail == nullptr) {
    out.clear();
    // Feed the engine at least its own channel count: a stereo JUCE engine
    // cannot process a 1-channel block (it would drop the R OLA state and
    // emit ~0), so a mono input is duplicated to 2 channels first. A mono
    // engine given a 2-channel block applies its kernel to each channel
    // (ConvolutionReverb's MonoIrBothChannels law). Mirrors conv feeding the
    // full multi-channel buffer in-process.
    const int ech = std::min(2, engineCh);  // 1 or 2
    const int feedCh = std::max(ch, ech);
    // Chunked at the cap so the feed stays in the prepare-sized chunkFeed_
    // (2 x kIrConvolverMaxBlockSize) instead of a per-call n-sized buffer.
    // processConvolverInChunks over a <= cap block is a single engine call,
    // so the head sees exactly the same feed sequence (same sizes, data and
    // order) as the old whole-block tmp + internal chunking.
    for (int start = 0; start < n; start += kIrConvolverMaxBlockSize) {
      const int c = std::min(kIrConvolverMaxBlockSize, n - start);
      juce::AudioBuffer<float> feed(chunkFeed_.getArrayOfWritePointers(),
                                    feedCh, c);
      for (int fc = 0; fc < feedCh; ++fc)
        feed.copyFrom(fc, 0, in.getReadPointer(std::min(fc, ch - 1)) + start, c);
      juce::dsp::AudioBlock<float> blk(feed);
      processConvolverInChunks(head, blk);
      for (int cc = 0; cc < ch; ++cc)
        out.copyFrom(cc, start, feed.getReadPointer(cc), c);
    }
    return;
  }
  constexpr int kChunk = kIrConvolverMaxBlockSize;
  for (int start = 0; start < n; start += kChunk) {
    const int c = std::min(kChunk, n - start);
    if (ch >= 2) {
      // chunkFeed_ = the preserved dry; chunkHead_/chunkTail_ are viewed over
      // their first c samples (non-owning) so each engine sees exactly c.
      chunkFeed_.copyFrom(0, 0, in.getReadPointer(0) + start, c);
      chunkFeed_.copyFrom(1, 0, in.getReadPointer(1) + start, c);
      juce::AudioBuffer<float> h(chunkHead_.getArrayOfWritePointers(), 2, c);
      h.copyFrom(0, 0, chunkFeed_.getReadPointer(0), c);
      h.copyFrom(1, 0, chunkFeed_.getReadPointer(1), c);
      juce::dsp::AudioBlock<float> hblk(h);
      head.process(juce::dsp::ProcessContextReplacing<float>(hblk));
      juce::AudioBuffer<float> t(chunkTail_.getArrayOfWritePointers(), 2, c);
      t.copyFrom(0, 0, chunkFeed_.getReadPointer(0), c);
      t.copyFrom(1, 0, chunkFeed_.getReadPointer(1), c);
      tail->process(t);
      float* w0 = out.getWritePointer(0) + start;
      float* w1 = out.getWritePointer(1) + start;
      const float* hl = h.getReadPointer(0);
      const float* hr = h.getReadPointer(1);
      const float* tl = t.getReadPointer(0);
      const float* tr = t.getReadPointer(1);
      for (int i = 0; i < c; ++i) {
        w0[i] = hl[i] + tl[i];
        w1[i] = hr[i] + tr[i];
      }
    } else {
      const float* dL = in.getReadPointer(0) + start;
      juce::AudioBuffer<float> h(chunkHead_.getArrayOfWritePointers(), 1, c);
      h.copyFrom(0, 0, dL, c);
      juce::dsp::AudioBlock<float> hblk(h);
      head.process(juce::dsp::ProcessContextReplacing<float>(hblk));
      const int tch = std::max(1, tail->channels());
      juce::AudioBuffer<float> t(chunkTail_.getArrayOfWritePointers(), tch, c);
      for (int tc = 0; tc < tch; ++tc) t.copyFrom(tc, 0, dL, c);
      tail->process(t);
      const float* tl = t.getReadPointer(0);
      float* w0 = out.getWritePointer(0) + start;
      const float* hl = h.getReadPointer(0);
      for (int i = 0; i < c; ++i)
        w0[i] = hl[i] + tl[i];
    }
  }
}

void IRCabinet::process(juce::AudioBuffer<float>& buffer) {
  const int n = buffer.getNumSamples();
  const int ch = std::min(buffer.getNumChannels(), 2);

  std::shared_ptr<State> cur[kNumSlots];
  std::shared_ptr<const BandCoeffs> bandsSnap[kNumSlots];
  {
    const juce::ScopedLock lock(stateLock_);
    for (int i = 0; i < kNumSlots; ++i) {
      cur[i] = slots_[i].state;
      bandsSnap[i] = slots_[i].bandsSnap;
    }
  }
  // The live param mirrors are std::atomic (message-thread setters write;
  // this runs on the audio thread). Copy them once per block into plain
  // locals — the same copy-once idiom as the shared_ptr<State> snapshot
  // above — so the whole pass sees one consistent set of values.
  const double rate = rate_.load();
  struct LiveSnap {
    double smooth01, hp01, low01, mid01, high01, lp01, phaseTimeMs;
  };
  LiveSnap snap[kNumSlots];
  for (int i = 0; i < kNumSlots; ++i) {
    const SlotState& s = slots_[i];
    snap[i] = {s.smooth01_.load(), s.hp01_.load(), s.low01_.load(),
               s.mid01_.load(), s.high01_.load(), s.lp01_.load(),
               s.phaseTimeMs_.load()};
  }

  const bool anyA = (cur[0] != nullptr);
  const bool anyB = (cur[1] != nullptr);
  if (!anyA && !anyB) {
    // No IR loaded: wet is silence (the chain's mix yields the dry path).
    buffer.clear(0, n);
    return;
  }

  for (int i = 0; i < kNumSlots; ++i) {
    if (cur[i] == nullptr)
      continue;
    auto& scratch = wetScratch_[i];
    if (scratch.getNumSamples() < n)
      scratch = juce::AudioBuffer<float>(2, n);  // defensive (tests); steady state never
    processSlotInChunks(*cur[i]->conv, cur[i]->tail.get(), buffer, scratch, n,
                        ch, cur[i]->irCh);
    // Per-IR post-chain (the reference's per-mic editing, user m02628, reverted
    // from m03705): wet -> 6 IIR bands (Smooth/HP/Low/Mid/High/LP) + linear
    // Pan (unity at centre, linear fade to the far edge). Each band is
    // independently bypassed at its OWN no-effect default (m03447: the
    // filters must stay flat at their open position even
    // when the others are moved), so a 0-gain filter never colors the signal.
    // The Level is the per-IR gain applied in the blend below, and the Phase is
    // a sign flip applied there too.
    const bool skip[6] = {
        snap[i].smooth01 == 1.0,  // [0] Smooth (full open = none)
        snap[i].hp01 == 0.0,      // [1] HP (full open = none)
        snap[i].low01 == 0.5,     // [2] Low shelf (0 dB = flat)
        snap[i].mid01 == 0.5,     // [3] Mid peak (0 dB = flat)
        snap[i].high01 == 0.5,    // [4] High shelf (0 dB = flat)
        snap[i].lp01 == 1.0,      // [5] LP (full open = none)
    };
    for (int c = 0; c < ch; ++c) {
      float* w = scratch.getWritePointer(c);
      auto* f = (c == 0) ? slots_[i].bandL : slots_[i].bandR;
      // Publish this block's coefficient snapshot onto the audio-thread-
      // private Filters ONCE per block, before the sample loop. No reset():
      // the delay-line state carries across the swap (the m03413 no-click
      // law, pinned by IrCabinet.KnobChangeNoTransient). A null snapshot
      // (process before any prepare/rebuild — the old code would deref a
      // null Coefficients Ptr here) bypasses the bands instead.
      const bool filt = bandsSnap[i] != nullptr;
      if (filt)
        for (int b = 0; b < 6; ++b)
          f[b].coefficients = bandsSnap[i]->b[b];
      for (int i2 = 0; i2 < n; ++i2) {
        float x = w[i2];
        for (int b = 0; b < 6; ++b)
          if (filt && !skip[b]) x = f[b].processSample(x);
        // Linear pan (unity at centre; the SmoothedValue targets 1.0 on both
        // sides at centre, so applying it unconditionally is a no-op there).
        w[i2] = x * panSmoother_[i][c].getNextValue();
      }
    }
    // Phase delay line (the 0-3 ms "Phase Time", user-approved latency
    // exception m04652): feed the filtered wet, read the delayed wet to the
    // phase scratch. 0 ms = true bypass (the delay line reads the sample
    // just written). Defensive resize (tests feed > kIrConvolverMaxBlockSize).
    if (phaseScratch_[i].getNumSamples() < n)
      phaseScratch_[i] = juce::AudioBuffer<float>(2, n);
    const float delaySamples =
        (float)(snap[i].phaseTimeMs * rate / 1000.0);
    phaseDelay_[i].process(scratch, phaseScratch_[i], n, delaySamples);
  }

  // Punch: convolve the (dry) input with the Punch reference IR once, shared
  // across the slots; each slot blends its wet with the Punch wet by its
  // punch01_ (0 at the default -> no contribution, so the convolve is skipped
  // entirely then). The input buffer is still the dry signal here (the blend
  // below writes it last).
  const bool anyPunch = punchState_ != nullptr
      && (punchSmoother_[0].getTargetValue() != 0.0f
          || punchSmoother_[1].getTargetValue() != 0.0f);
  if (anyPunch) {
    if (punchScratch_.getNumSamples() < n)
      punchScratch_ = juce::AudioBuffer<float>(2, n);
    processSlotInChunks(*punchState_->conv, punchState_->tail.get(), buffer,
                        punchScratch_, n, ch, punchState_->irCh);
  }

  // Blend: out = (1-b)*A*gA + b*B*gB, + the Punch wet per slot. b, the gains,
  // and the Punch amounts advance per sample (house SmoothedValue idiom). An
  // empty slot contributes silence. The per-slot wet is the PHASE-DELAYED wet
  // (phaseScratch_[i], the 0-3 ms "Phase Time" delay line, user-approved
  // latency exception m04652) — NOT the raw wetScratch_[i]. At 0 ms the delay
  // line is a true bypass (phaseScratch_ == wetScratch_), so the default is
  // zero added latency.
  for (int i = 0; i < n; ++i) {
    const float b = blendSmoother_.getNextValue();
    const float gA = gainSmoother_[0].getNextValue();
    const float gB = gainSmoother_[1].getNextValue();
    const float pA = punchSmoother_[0].getNextValue();
    const float pB = punchSmoother_[1].getNextValue();
    for (int c = 0; c < ch; ++c) {
      float a = anyA ? phaseScratch_[0].getReadPointer(c)[i] * gA : 0.0f;
      float bv = anyB ? phaseScratch_[1].getReadPointer(c)[i] * gB : 0.0f;
      if (anyPunch) {
        const float pw = punchScratch_.getReadPointer(c)[i];
        if (anyA) a += pw * pA;
        if (anyB) bv += pw * pB;
      }
      buffer.getWritePointer(c)[i] = a * (1.0f - b) + bv * b;
    }
  }
}

juce::String IRCabinet::lastError(int i) const {
  const auto* s = slot(i);
  return s ? s->lastError : juce::String("Unknown cabinet slot");
}

std::shared_ptr<const IrKernelPreview> IRCabinet::kernelPreview(int i) const {
  const SlotState* s = slot(i);
  if (s == nullptr || s->workingLength() <= 0) return nullptr;
  // Derive the working IR the tile draws (pristine + align trim + polarity —
  // the same derivation the engine build runs), so the strip always matches
  // what plays.
  std::vector<float> eL, eR;
  deriveWorkingIr(s->origL_, s->alignTrim_,
                  s->baseInverted_ != s->alignFlip_, eL);
  deriveWorkingIr(s->origR_, s->alignTrim_,
                  s->baseInverted_ != s->alignFlip_, eR);
  const int ch = (eR.size() >= eL.size()) ? 2 : 1;
  return makeIrKernelPreview(eL, eR, ch, (int)s->rawRate_,
                             static_cast<int>(eL.size()));
}
