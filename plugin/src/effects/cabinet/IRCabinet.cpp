// IRCabinet.cpp — house-pattern implementation (see the header for the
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

namespace {

// Run one slot engine (head + optional tail) over `in`, writing the wet to
// `out` (same channel count, 1 or 2). Chunked at kIrConvolverMaxBlockSize
// so the host block promise can't inflate per-callback cost (house CPU
// law). Mono input: JUCE's head runs the L kernel; a stereo tail is fed the
// lane duplicated into both engine channels (the tail's house contract —
// it reads in[c] for every engine channel) and channel 0 is taken back.
void processSlotInChunks(juce::dsp::Convolution& head, BudgetConvolver* tail,
                         const juce::AudioBuffer<float>& in,
                         juce::AudioBuffer<float>& out, int n, int ch,
                         int engineCh) {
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
    juce::AudioBuffer<float> tmp(feedCh, n);
    for (int fc = 0; fc < feedCh; ++fc)
      tmp.copyFrom(fc, 0, in.getReadPointer(std::min(fc, ch - 1)), n);
    juce::dsp::AudioBlock<float> blk(tmp);
    processConvolverInChunks(head, blk);
    for (int c = 0; c < ch; ++c)
      out.copyFrom(c, 0, tmp.getReadPointer(c), n);
    return;
  }
  constexpr int kChunk = kIrConvolverMaxBlockSize;
  for (int start = 0; start < n; start += kChunk) {
    const int c = std::min(kChunk, n - start);
    if (ch >= 2) {
      juce::AudioBuffer<float> d(2, c);
      d.copyFrom(0, 0, in.getReadPointer(0) + start, c);
      d.copyFrom(1, 0, in.getReadPointer(1) + start, c);
      juce::AudioBuffer<float> h(2, c);
      h.copyFrom(0, 0, d.getReadPointer(0), c);
      h.copyFrom(1, 0, d.getReadPointer(1), c);
      juce::dsp::AudioBlock<float> hblk(h);
      head.process(juce::dsp::ProcessContextReplacing<float>(hblk));
      juce::AudioBuffer<float> t(2, c);
      t.copyFrom(0, 0, d.getReadPointer(0), c);
      t.copyFrom(1, 0, d.getReadPointer(1), c);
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
      juce::AudioBuffer<float> h(1, c);
      h.copyFrom(0, 0, dL, c);
      juce::dsp::AudioBlock<float> hblk(h);
      head.process(juce::dsp::ProcessContextReplacing<float>(hblk));
      const int tch = std::max(1, tail->channels());
      juce::AudioBuffer<float> t(tch, c);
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
    const int ch = std::min(src.getNumChannels(), 4);
    s->rawL_.assign(n, 0.0f);
    s->rawR_.assign(n, 0.0f);
    const float* p0 = src.getReadPointer(0);
    const float* p1 = (ch >= 2) ? src.getReadPointer(1) : nullptr;
    const float* p2 = (ch >= 3) ? src.getReadPointer(2) : nullptr;
    const float* p3 = (ch >= 4) ? src.getReadPointer(3) : nullptr;
    if (ch == 1) {
      for (int i = 0; i < n; ++i)
        s->rawL_[i] = s->rawR_[i] = p0[i];
    } else {
      const float inv = 1.0f / std::sqrt(2.0f);
      for (int i = 0; i < n; ++i) {
        // Quad law (JUCE would read c0/c1 and drop the rear pair):
        //   L = (c0 + c2)/sqrt(2),  R = (c1 + c3)/sqrt(2)
        s->rawL_[i] = (p2 != nullptr) ? (p0[i] + p2[i]) * inv : p0[i];
        s->rawR_[i] = (p1 != nullptr)
                          ? ((p3 != nullptr) ? (p1[i] + p3[i]) * inv : p1[i])
                          : p0[i];
      }
    }
    s->rawLen_ = n;
    s->rawCh_ = ch;
    s->rawRate_ = srcRate;
    s->phaseInverted = phaseInvert;
    s->name = name;
    s->lastError.clear();

    if (rate_ > 0.0) {
      // Prepared already -> take it live. A failed build must not silence
      // an engine that was serving: keep the previous.
      auto next = makeSlotState(*s);
      if (next != nullptr) {
        const juce::ScopedLock lock(stateLock_);
        s->state = std::move(next);
      } else {
        // makeSlotState set s->lastError; restore the serving engine's name
        // (lastError is the slot's, so it survived) and keep the old state.
      }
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
  return s->lastError.isEmpty() && s->rawLen_ > 0;
}

void IRCabinet::setBlend(double b) {
  const float v = static_cast<float>(juce::jlimit(0.0, 1.0, b));
  blend_ = v;
  blendSmoother_.setTargetValue(v);
}

void IRCabinet::setSlotGain(int i, double g) {
  if (slot(i) == nullptr)
    return;
  gainSmoother_[i].setTargetValue(
      juce::Decibels::decibelsToGain(
          static_cast<float>(gainToDb(juce::jlimit(0.0, 1.0, g)))));
}

void IRCabinet::realign() {
  const auto* a = slot(0);
  const auto* b = slot(1);
  if (a == nullptr || b == nullptr) return;
  if (a->rawLen_ <= 0 || b->rawLen_ <= 0) return;
  if (a->rawRate_ <= 0.0 || b->rawRate_ <= 0.0) return;
  // The offset is in samples; a rate mismatch is a resample, not an offset.
  if (std::abs(a->rawRate_ - b->rawRate_) > 1.0) {
    lastAlignOffset_ = 0;
    return;
  }
  const double rate = a->rawRate_;
  const int maxOff = (int)std::lround(0.003 * rate);  // 3 ms cap (Phase Time max)
  if (maxOff < 1) return;

  // Transient window: the first ~100 ms (the cone thump drives the align; the
  // resonant tail doesn't), downsampled 1/8 for speed.
  const int ds = 8;
  const int winRaw = (int)std::lround(0.1 * rate);
  const int winLen = std::min(winRaw, std::min(a->rawLen_, b->rawLen_)) / ds;
  if (winLen < ds) {
    lastAlignOffset_ = 0;
    return;
  }

  // Mono mid (signed — the sign carries the polarity) of each, downsampled.
  std::vector<float> da(winLen), db(winLen);
  for (int i = 0; i < winLen; ++i) {
    const int ri = i * ds;
    da[i] = 0.5f * (a->rawL_[ri] + a->rawR_[ri]);
    db[i] = 0.5f * (b->rawL_[ri] + b->rawR_[ri]);
  }

  // Bounded cross-correlation: lag L means B's features are L*ds raw samples
  // after A's. Track the max |acc| (magnitude) and the sign of that peak --
  // the magnitude finds the offset even when the two IRs are inverted (a
  // negative peak would otherwise lose to the zero uncorrelated lags), and the
  // sign carries the relative polarity.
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
    const double mag = std::abs(acc);
    if (mag > bestMag) {
      bestMag = mag;
      bestSign = (acc < 0.0) ? -1.0 : 1.0;
      bestLag = lag;
    }
  }
  const int Lraw = bestLag * ds;  // B relative to A, raw samples

  // Already aligned (no offset, in-polarity) -> nothing to do.
  if (Lraw == 0 && bestSign >= 0.0) {
    lastAlignOffset_ = 0;
    return;
  }

  // Target slot: the LATER one for an offset (its pre-onset samples are the
  // ones to trim); for a pure polarity flip (no offset) flip A so B stays the
  // reference. Trim drops only leading pre-transient samples -> zero latency.
  auto* target = (Lraw != 0)
                    ? (Lraw > 0 ? const_cast<SlotState*>(b) : const_cast<SlotState*>(a))
                    : const_cast<SlotState*>(a);
  const int trim = std::min(std::abs(Lraw), target->rawLen_ - 1);
  // Auto-polarity: a negative peak means the two IRs are inverted; flip the
  // target slot so the blend is in-polarity (the manual Inv toggle remains an
  // override on top, set after this at load).
  if (bestSign < 0.0)
    target->phaseInverted = !target->phaseInverted;
  if (trim > 0) {
    target->rawL_.erase(target->rawL_.begin(), target->rawL_.begin() + trim);
    target->rawR_.erase(target->rawR_.begin(), target->rawR_.begin() + trim);
    target->rawLen_ -= trim;
  }
  lastAlignOffset_ = Lraw;

  // Rebuild both engines so the aligned IRs take effect (one-time, offline,
  // message thread — no RT impact).
  if (rate_ > 0.0) {
    for (int i = 0; i < kNumSlots; ++i) {
      auto next = makeSlotState(slots_[i]);
      if (next != nullptr) {
        const juce::ScopedLock lock(stateLock_);
        slots_[i].state = std::move(next);
      }
    }
  }
}

juce::String IRCabinet::exportBlendedIr(const juce::File& file,
                                        double sampleRate, int bits,
                                        juce::String* error) {
  // The normalised IR a slot's convolver uses: raw (polarity-applied) *
  // 0.125/sqrt(max ch sum2) — the exact factor both engine paths apply, so
  // the export is the block's true effective impulse response.
  auto normIr = [this](int i) -> juce::AudioBuffer<float> {
    const auto* s = slot(i);
    if (s == nullptr || s->rawLen_ <= 0) return {};
    std::vector<float> eL = s->rawL_, eR = s->rawR_;
    if (s->phaseInverted) {
      for (int k = 0; k < s->rawLen_; ++k) {
        eL[k] = -eL[k];
        eR[k] = -eR[k];
      }
    }
    double sL = 0.0, sR = 0.0;
    for (int k = 0; k < s->rawLen_; ++k) {
      sL += (double)eL[k] * eL[k];
      sR += (double)eR[k] * eR[k];
    }
    const float f =
        (std::max(sL, sR) < 1e-8) ? 1.0f
                                  : static_cast<float>(0.125 / std::sqrt(std::max(sL, sR)));
    for (int k = 0; k < s->rawLen_; ++k) {
      eL[k] *= f;
      eR[k] *= f;
    }
    juce::AudioBuffer<float> ir(2, s->rawLen_);
    ir.copyFrom(0, 0, eL.data(), s->rawLen_);
    ir.copyFrom(1, 0, eR.data(), s->rawLen_);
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

  // Linear resample each to the export rate (adequate for an IR export).
  auto resample = [](const juce::AudioBuffer<float>& in, double inRate,
                    double outRate) -> juce::AudioBuffer<float> {
    if (in.getNumSamples() <= 0) return {};
    if (std::abs(inRate - outRate) < 1.0) return in;
    const int outLen = (int)std::lround((double)in.getNumSamples() * outRate / inRate);
    if (outLen <= 0) return {};
    juce::AudioBuffer<float> out(in.getNumChannels(), outLen);
    const double step = inRate / outRate;
    for (int c = 0; c < in.getNumChannels(); ++c) {
      const float* src = in.getReadPointer(c);
      float* dst = out.getWritePointer(c);
      for (int i = 0; i < outLen; ++i) {
        const double pos = i * step;
        const int i0 = (int)pos;
        const int i1 = std::min(i0 + 1, in.getNumSamples() - 1);
        const float frac = (float)(pos - i0);
        dst[i] = src[i0] * (1.0f - frac) + src[i1] * frac;
      }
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
    SlotState& s) const {
  if (s.rawLen_ <= 0) {
    s.lastError = "No IR loaded";
    return nullptr;
  }
  if (rate_ <= 0.0) {
    s.lastError = "Not prepared (call prepare with the sample rate first)";
    return nullptr;
  }

  const double fileRate = s.rawRate_ > 0.0 ? s.rawRate_ : rate_;
  const int outLen = s.rawLen_;

  // Phase invert bakes into the IR now (offline sign flip; the zero-latency
  // equivalent of the cabinet's phase alignment, which its delay form is not
  // allowed to add latency for).
  std::vector<float> eL = s.rawL_;
  std::vector<float> eR = s.rawR_;
  if (s.phaseInverted) {
    for (int i = 0; i < outLen; ++i) {
      eL[i] = -eL[i];
      eR[i] = -eR[i];
    }
  }

  const int irCh = (s.rawCh_ >= 2) ? 2 : 1;  // quad folded to stereo at load
  const int blockSize = kIrConvolverMaxBlockSize;
  const bool useTail =
      static_cast<double>(outLen) / fileRate > kShortIrMaxSeconds &&
      outLen > kNonUniformHeadSamples;

  std::unique_ptr<juce::dsp::Convolution> conv;
  std::unique_ptr<BudgetConvolver> tail;
  if (useTail) {
    // Long IR: the house split — a plain uniform engine holds the first
    // kNonUniformHeadSamples taps (no delay, same as JUCE's NonUniform
    // head) and a spread-OLA tail holds the rest. JUCE's NonUniform
    // normalises the WHOLE IR with 0.125/sqrt(max ch sum2); apply that
    // exact factor before splitting, then load both engines
    // Normalise::no so the sum is bit-compatible with the old NonUniform.
    const int headN = kNonUniformHeadSamples;
    double sL = 0.0, sR = 0.0;
    for (int i = 0; i < outLen; ++i) {
      sL += static_cast<double>(eL[i]) * eL[i];
      if (irCh >= 2)
        sR += static_cast<double>(eR[i]) * eR[i];
    }
    const double maxS = (irCh >= 2) ? std::max(sL, sR) : sL;
    const float f = (maxS < 1e-8) ? 1.0f
                                  : static_cast<float>(0.125 / std::sqrt(maxS));
    for (int i = 0; i < outLen; ++i) {
      eL[i] *= f;
      if (irCh >= 2)
        eR[i] *= f;
    }

    juce::AudioBuffer<float> hBuf(irCh, headN);
    hBuf.copyFrom(0, 0, eL.data(), headN);
    if (irCh >= 2)
      hBuf.copyFrom(1, 0, eR.data(), headN);
    conv = std::make_unique<juce::dsp::Convolution>();
    conv->loadImpulseResponse(
        std::move(hBuf), fileRate,
        irCh >= 2 ? juce::dsp::Convolution::Stereo::yes
                  : juce::dsp::Convolution::Stereo::no,
        juce::dsp::Convolution::Trim::no, juce::dsp::Convolution::Normalise::no);
    const int tailLen = outLen - headN;
    const float* tL = eL.data() + headN;
    const float* tR = (irCh >= 2) ? eR.data() + headN : tL;
    tail = std::make_unique<BudgetConvolver>(tL, tR, irCh, tailLen);
    // The tail carries the same +1-frame OLA latency as an old NonUniform:
    // elapse it with one silence frame. The head stays fresh.
    juce::AudioBuffer<float> cold(irCh, kNonUniformHeadSamples);
    cold.clear();
    tail->process(cold);
    conv->prepare(juce::dsp::ProcessSpec{rate_,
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
    conv->prepare(juce::dsp::ProcessSpec{rate_,
                                         static_cast<juce::uint32>(blockSize),
                                         static_cast<juce::uint32>(2)});
  }

  auto st = std::make_shared<State>();
  st->conv = std::move(conv);
  st->tail = std::move(tail);
  st->irCh = irCh;
  st->fullLengthSamples = outLen;
  return st;
}

void IRCabinet::prepare(double rate) {
  if (rate <= 0.0)
    return;
  const bool rateChanged = (rate_ > 0.0 && rate != rate_);
  rate_ = rate;

  // House gain-smooth reset: a sample-rate-anchored ramp length, unity
  // (0 dB) until the first setSlotGain moves the target; blend at 0 (slot A)
  // until the first setBlend.
  blendSmoother_.reset(rate, 5.0e-3);
  blendSmoother_.setCurrentAndTargetValue(
      static_cast<float>(juce::jlimit(0.0, 1.0, blend_)));
  for (int i = 0; i < kNumSlots; ++i) {
    gainSmoother_[i].reset(rate, 5.0e-3);
    gainSmoother_[i].setCurrentAndTargetValue(1.0f);
  }

  // RT scratch (the chain feeds at most kIrConvolverMaxBlockSize frames per
  // call in practice, but the chunk loop bounds every call regardless —
  // size the scratch at the cap, 2 channels).
  wetScratch_[0] = juce::AudioBuffer<float>(2, kIrConvolverMaxBlockSize);
  wetScratch_[1] = juce::AudioBuffer<float>(2, kIrConvolverMaxBlockSize);

  // First run (state == nullptr) or a rate change: a loaded engine was built
  // at the old rate (or not built yet), so each loaded slot rebuilds (hard
  // swap, no crossfade). Mirrors ConvolutionReverb::prepare's
  // `rateChanged || state_ == nullptr` — without the first-run term, a
  // loadBuffer-then-prepare sequence (the test + UI order) never built the
  // engine, because loadBuffer only builds when a rate is already set.
  for (int i = 0; i < kNumSlots; ++i) {
    if (slots_[i].rawLen_ > 0 && (rateChanged || slots_[i].state == nullptr)) {
      auto next = makeSlotState(slots_[i]);
      if (next != nullptr) {
        const juce::ScopedLock lock(stateLock_);
        slots_[i].state = std::move(next);
      }
    }
  }
}

void IRCabinet::process(juce::AudioBuffer<float>& buffer) {
  const int n = buffer.getNumSamples();
  const int ch = std::min(buffer.getNumChannels(), 2);

  std::shared_ptr<State> cur[kNumSlots];
  {
    const juce::ScopedLock lock(stateLock_);
    for (int i = 0; i < kNumSlots; ++i)
      cur[i] = slots_[i].state;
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
  }

  // Blend: out = (1-b)*A*gA + b*B*gB. b and the gains advance per sample
  // (house SmoothedValue idiom). An empty slot contributes silence.
  for (int i = 0; i < n; ++i) {
    const float b = blendSmoother_.getNextValue();
    const float gA = gainSmoother_[0].getNextValue();
    const float gB = gainSmoother_[1].getNextValue();
    for (int c = 0; c < ch; ++c) {
      const float a =
          anyA ? wetScratch_[0].getReadPointer(c)[i] * gA : 0.0f;
      const float bv =
          anyB ? wetScratch_[1].getReadPointer(c)[i] * gB : 0.0f;
      buffer.getWritePointer(c)[i] = a * (1.0f - b) + bv * b;
    }
  }
}

juce::String IRCabinet::lastError(int i) const {
  const auto* s = slot(i);
  return s ? s->lastError : juce::String("Unknown cabinet slot");
}
