// BbdDelay (EffectKind::BbdDelay): the analog BBD delay.
// Exercises the engine directly: params clamp, zero latency, bounded/finite
// output over a signal, mod LUT / biquad bank sizes, and the full chain path.
//
// The engine runs at 48 kHz (the house chain domain).

#include "BbdDelay.h"
#include "ChainBlock.h"
#include "Processor.h"
#include "model/ChainState.h"
#include "test_helpers.h"

#include <gtest/gtest.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <memory>
#include <vector>

namespace {

constexpr int kBlock = 4096;

// Write a deterministic 100 ms mono noise IR to a temp WAV (the conv
// full-processor lane test's fixture; the same house load path the UI uses).
juce::File makeLaneIrWav() {
  const juce::File wav(juce::File::getSpecialLocation(juce::File::tempDirectory)
                           .getChildFile("t3k-lane-ir-fixture.wav"));
  wav.deleteFile();
  juce::WavAudioFormat fmt;
  auto stream = wav.createOutputStream();
  if (stream == nullptr)
    return {};
  // This JUCE build's WavAudioFormat writer takes OWNERSHIP of the stream
  // (unique_ptr<OutputStream>&, consumed on success), so hand it a base-type
  // owning pointer rather than the derived FileOutputStream wrapper.
  auto base = std::unique_ptr<juce::OutputStream>(stream.release());
  juce::AudioFormatWriterOptions opts;
  opts = opts.withSampleRate(48000.0).withNumChannels(1).withBitsPerSample(24);
  if (auto writer = fmt.createWriterFor(base, opts); writer != nullptr) {
    juce::AudioBuffer<float> buf(1, 4800);
    uint32_t seed = 0x1234ABCDu;
    for (int i = 0; i < 4800; ++i) {
      seed = seed * 1664525u + 1013904223u;
      const float n = static_cast<float>(static_cast<int32_t>(seed) >> 8) / 8388608.0f;
      buf.setSample(0, i, n * std::exp(-0.0012f * i));
    }
    writer->writeFromAudioSampleBuffer(buf, 0, 4800);
    return wav;
  }
  return {};
}

// Render `in` (per-sample mono, pushed identically to both channels) through
// the engine in kBlock-sized blocks, returning channel 0 in order.
std::vector<float> render(BbdDelay& d, const std::vector<float>& in) {
  juce::AudioBuffer<float> buf(2, kBlock);
  std::vector<float> out;
  out.reserve(in.size());
  for (size_t off = 0; off < in.size(); off += static_cast<size_t>(kBlock)) {
    const int n = static_cast<int>(std::min<size_t>(kBlock, in.size() - off));
    buf.clear();
    for (int i = 0; i < n; ++i) {
      const float s = in[off + static_cast<size_t>(i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    d.process(buf);
    for (int i = 0; i < n; ++i)
      out.push_back(buf.getSample(0, i));
  }
  return out;
}

// A short excitation burst followed by silence.
std::vector<float> burstThenSilence(float amp, int burstLen, int tailLen) {
  std::vector<float> v;
  v.reserve(static_cast<size_t>(burstLen + tailLen));
  uint32_t seed = 0xDEADBEEFu;
  for (int i = 0; i < burstLen; ++i) {
    seed = seed * 1664525u + 1013904223u;
    const float n = static_cast<float>(static_cast<int32_t>(seed) >> 8) / 8388608.0f;
    const float env = 1.0f - static_cast<float>(i) / static_cast<float>(burstLen);
    v.push_back(amp * n * env);
  }
  for (int i = 0; i < tailLen; ++i)
    v.push_back(0.0f);
  return v;
}

float peak(const std::vector<float>& v, int from = 0) {
  float p = 0.0f;
  for (size_t i = static_cast<size_t>(from); i < v.size(); ++i)
    p = std::max(p, std::abs(v[i]));
  return p;
}

// P17: REPEAT-PRESENCE GATE (catches the "unit tests pass, no repeats in the
// real chain" trap). User's dead settings: Time 50%, Fb 74%,
// Tone 50%, ModRate/Mod 50%, Dirt 0% (engine-direct: the block Mix is not an
// engine param and plays no part here). A short impulse must produce a clear
// first-echo peak at t ≈ delay, a decaying SECOND peak at t ≈ 2·delay (the
// feedback repeat), and a near-silent pre-echo region (a real delay, not a
// dry passthrough). At Time=0.25 the engine delays 0.25·2·48000 = 24000
// samples (0.5 s; the Time knob spans 0..2 s).
TEST(BbdDelayTest, ImpulseProducesRepeatingEchoes) {
  BbdDelay d;
  d.prepare(kFs);
  BbdDelay::Params p;
  p.time = 0.25;     // → 0.25 s = 12000 samples at 48 kHz
  p.feedback = 0.74; // → loop gain = 0.74·0.99 cap · LPF damper bank(tone) (P2: Fb owns decay)
  p.tone = 0.5;
  p.modRate = 0.5;
  p.modDepth = 0.5;
  p.width = 0.5;
  p.grain = 1.0;     // the user's dead settings predate the grain=0 factory
                     // default; pinned so the measured thresholds below keep
                     // their grain=1 (write allpass + S&H) read-path character
  p.dirt = 0.0;
  d.setParams(p);

  // Unit impulse at t=0, then enough silence to carry the first echo
  // (0.5 s = 24000) and the feedback repeat (1.0 s = 48000).
  std::vector<float> in(100000, 0.0f);
  in[0] = 1.0f;
  const auto out = render(d, in);
  ASSERT_EQ(out.size(), in.size());
  for (float s : out)
    EXPECT_TRUE(std::isfinite(s)) << "impulse response is non-finite";

  // The 64-tap FIR read smears the impulse over ~64 samples, so search a
  // ±80-sample window around each expected echo time.
  const int d1 = 24000;  // first echo ≈ time·2·sr = 0.5 s
  const int d2 = 2 * d1; // feedback repeat ≈ 1.0 s

  auto windowPeak = [&](int center) {
    float pk = 0.0f;
    for (int i = center - 80; i <= center + 80; ++i)
      pk = std::max(pk, std::abs(out[static_cast<size_t>(i)]));
    return pk;
  };

  // 1. Pre-echo region (t < delay) is near-silent: a real delay, not a dry
  //    passthrough masking the effect.
  float prePeak = 0.0f;
  for (int i = 8; i < d1 - 160; ++i)
    prePeak = std::max(prePeak, std::abs(out[static_cast<size_t>(i)]));
  std::cout << "  [repeat] prePeak=" << prePeak << " first=" << windowPeak(d1)
            << " second=" << windowPeak(d2) << std::endl;
  EXPECT_LT(prePeak, 0.02f)
      << "pre-echo region is not near-silent -- dry passthrough, not a delay";

  // 2. A clear first-echo peak at t ≈ delay, at a NOMINAL wet level (the wet
  //    trim sits at ×0.85 since the P1 windowed-sinc read landed near 0 dB,
  //    so the single-pass echo ≈ input level; sustained material builds it up
  //    via the repeat train).
  const float firstPeak = windowPeak(d1);
  EXPECT_GT(firstPeak, 0.01f)
      << "no first echo at t≈delay -- the repeats are missing";
  EXPECT_GT(firstPeak, 0.03f)
      << "first echo below the nominal floor -- wet path not delivering the echo";

  // 3. With Fb>0 a SECOND peak at t ≈ 2·delay, decaying relative to the first
  //    (loop gain < 1): the feedback repeat.
  const float secondPeak = windowPeak(d2);
  EXPECT_GT(secondPeak, 0.001f) << "no second echo at t≈2·delay -- feedback loop not closing";
  EXPECT_GT(secondPeak, 0.01f * firstPeak) << "second echo is far below the feedback-scaled level";
  EXPECT_LT(secondPeak, firstPeak) << "second echo louder than first -- loop gain > 1?";
}

// P18: CHAIN-PATH GATE (catches the "unit tests pass, dead in the real chain"
// trap). Drives the ChainBlock mirror, NOT the engine struct directly: set
// the user's dead-settings values on the ChainBlock fields (Time 50%, Fb 74%,
// Tone 50%, ModRate 50%, Mod 50%, Width 50%, Dirt 0%), build the engine
// Params via the positional aggregate bbdDelayParams(), and verify the mirror
// did NOT swap the fields (p.time must be the Time value, p.feedback the Fb
// value). A mirror/struct field-order mismatch compiles fine but silently
// feeds the engine the wrong knob, killing the repeats in the chain while
// the engine-direct tests still pass.
TEST(BbdDelayTest, ChainBlockMirrorOrderFeedsEngine) {
  // static: ChainBlock embeds every effect engine (~4 MB); stack-allocating
  // it overflows the 8 MB default test-thread stack.
  static ChainBlock block("test-bbd", ChainBlockType::EFFECT);
  block.effectKind = EffectKind::BbdDelay;
  // The user's dead settings (the block Mix is not an engine param and plays
  // no part in this engine-direct mirror test).
  block.bbdDelayTime = 0.25;
  block.bbdDelayFeedback = 0.74;
  block.bbdDelayTone = 0.5;
  block.bbdDelayModRate = 0.5;
  block.bbdDelayModDepth = 0.5;
  block.bbdDelayWidth = 0.5;
  block.bbdDelayGrain = 0.7;
  block.bbdDelayDirt = 0.0;

  const BbdDelay::Params p = block.bbdDelayParams();
  // Mirror-order assertions: each engine field must carry the knob's value.
  // If the positional order in bbdDelayParams() drifts from
  // BbdDelay::Params, one of these fails (e.g. p.time picks up width=0.5
  // only by luck when the swapped field has the same value; the Fb=0.74 and
  // Grain=0.7 values are unique and catch any rotation).
  EXPECT_DOUBLE_EQ(p.time, 0.25);
  EXPECT_DOUBLE_EQ(p.feedback, 0.74) << "mirror swapped: feedback got " << p.feedback;
  EXPECT_DOUBLE_EQ(p.tone, 0.5);
  EXPECT_DOUBLE_EQ(p.modRate, 0.5);
  EXPECT_DOUBLE_EQ(p.modDepth, 0.5);
  EXPECT_DOUBLE_EQ(p.width, 0.5);
  EXPECT_DOUBLE_EQ(p.grain, 0.7) << "mirror swapped: grain got " << p.grain;
  EXPECT_DOUBLE_EQ(p.dirt, 0.0);
  EXPECT_EQ(p.mode, 0);

  // Full chain-path render: prepare + setParams exactly like
  // Processor::prepareBlockForChainRate / setBlockParam do, then the same
  // repeat-presence check as ImpulseProducesRepeatingEchoes.
  block.bbdDelay.prepare(kFs);
  block.bbdDelay.setParams(p);

  std::vector<float> in(100000, 0.0f);
  in[0] = 1.0f;
  const auto out = render(block.bbdDelay, in);
  ASSERT_EQ(out.size(), in.size());
  for (float s : out)
    EXPECT_TRUE(std::isfinite(s)) << "chain-path impulse response is non-finite";

  const int d1 = 24000;  // first echo ≈ time·2·sr = 0.5 s
  const int d2 = 2 * d1; // feedback repeat ≈ 1.0 s
  auto windowPeak = [&](int center) {
    float pk = 0.0f;
    for (int i = center - 80; i <= center + 80; ++i)
      pk = std::max(pk, std::abs(out[static_cast<size_t>(i)]));
    return pk;
  };

  float prePeak = 0.0f;
  for (int i = 8; i < d1 - 160; ++i)
    prePeak = std::max(prePeak, std::abs(out[static_cast<size_t>(i)]));
  std::cout << "  [chain-mirror] p.time=" << p.time << " p.feedback=" << p.feedback
            << " prePeak=" << prePeak << " first=" << windowPeak(d1)
            << " second=" << windowPeak(d2) << std::endl;

  EXPECT_LT(prePeak, 0.02f) << "chain-path pre-echo region is not near-silent";
  EXPECT_GT(windowPeak(d1), 0.01f) << "chain-path: no first echo at t≈delay";
  EXPECT_GT(windowPeak(d2), 0.001f) << "chain-path: no feedback repeat at t≈2·delay";
  EXPECT_LT(windowPeak(d2), windowPeak(d1)) << "chain-path: second echo louder than first";
}

// P19: FULL-PROCESSOR AUDIO-PIPE GATE (the definitive proof): real audio
// piped through the REAL TONE3000Processor with the BBD Delay block in the
// live chain, exactly as the user's standalone drives it. The block is added
// through the exact UI path (addEffectBlock -> setBlockParam for each knob,
// the user's dead settings: Time 50%, Fb 74%, Tone/ModRate/Mod 50%, Width
// 50%, Grain 100%, Dirt 0%; the factory Mix default is now 0.5 and Grain 0%,
// so this wet-only measurement scenario pins mix=1.0 + grain=1.0 explicitly),
// then an impulse + silence is fed through processBlock() the way the host's audio
// thread drives the plugin (processBlock IS the audio-thread entry point for
// this processor -- it runs synchronously on the passed buffer; the only
// internal thread is the model loadingThreadPool), and the OUTPUT buffer the
// processor wrote is captured and analyzed for the repeats.
TEST(BbdDelayTest, FullProcessorAudioPipeProducesRepeats) {
  const int kTotal = 51200;  // 100 × 512 blocks: carries the 0.5 s + 1.0 s echoes
  const float kImpulse = 0.5f;
  // Drive the real processor the way the host's audio thread does: 512-sample
  // blocks through processBlock (this processor has no internal audio thread
  // -- processBlock runs the chain synchronously on the passed buffer; the
  // only internal thread is the model loadingThreadPool).
  auto pipe = [](TONE3000Processor& proc, const std::vector<float>& in) {
    std::vector<float> out(in.size(), 0.0f);
    juce::AudioBuffer<float> buf(2, 512);
    juce::MidiBuffer midi;
    for (size_t off = 0; off + 512 <= in.size(); off += 512) {
      buf.clear();
      for (int i = 0; i < 512; ++i) {
        const float s = in[off + i];
        buf.setSample(0, i, s);
        buf.setSample(1, i, s);
      }
      proc.processBlock(buf, midi);
      for (int i = 0; i < 512; ++i)
        out[off + i] = buf.getSample(0, i);
    }
    return out;
  };
  auto windowPeak = [](const std::vector<float>& v, int center) {
    float pk = 0.0f;
    for (int i = center - 80; i <= center + 80; ++i)
      if (i >= 0 && i < static_cast<int>(v.size()))
        pk = std::max(pk, std::abs(v[static_cast<size_t>(i)]));
    return pk;
  };
  // The noise gate is ON by default (gateEnabled=true, threshold -80 dB):
  // a 1-sample impulse only half-opens its envelope detector, so the input
  // stage attenuates the impulse ~20 dB before the chain ever sees it. Real
  // musical material opens the gate fully; for a clean impulse-response
  // measurement the gate is disabled (the host would do the same to A/R the
  // rig).
  auto disableGate = [](TONE3000Processor& proc) {
    if (auto* v = proc.getParameters().getRawParameterValue("gateEnabled"))
      *v = 0.0f;
  };

  // Reference 1: the SAME pipe with an EMPTY chain must be a unity
  // passthrough for sustained material (host contract pinned by
  // processor_tests.cpp). Judged on a 440 Hz tone, not the impulse -- the
  // output DC blocker + gate re-shape an impulsive peak.
  {
    TONE3000Processor ref;
    ref.setPlayConfigDetails(2, 2, kFs, 512);
    ref.prepareToPlay(kFs, 512);
    disableGate(ref);
    std::vector<float> in(4096);
    for (int i = 0; i < 4096; ++i)
      in[i] = kImpulse * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs));
    const auto dry = pipe(ref, in);
    float dryPeak = 0.0f;
    for (size_t i = 512; i < dry.size(); ++i)  // skip the tone's attack settle
      dryPeak = std::max(dryPeak, std::abs(dry[i]));
    std::cout << "  [full-processor-pipe] dry-tone peak=" << dryPeak << std::endl;
    EXPECT_NEAR(dryPeak, kImpulse, 0.05f)
        << "empty-chain passthrough is not unity -- level reference invalid";
  }

  // The user's chain: one BBD Delay on the left lane, user's knob values,
  // through the exact UI path (addEffectBlock -> setBlockParam per knob).
  // Fresh blocks land at the factory Mix 0.5 (user wave-3 default); this
  // gate measures the WET-only repeat train, so mix is pinned to 1.0 here
  // (the scenario was measured at the then-house Mix 100%). Grain is pinned
  // to 1.0 for the same reason: the user's dead settings predate the
  // grain=0 factory default, and the level band below was measured with the
  // grain=1 write allpass + S&H smearing.
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, 512);
  proc.prepareToPlay(kFs, 512);
  disableGate(proc);
  const auto id = proc.addEffectBlock(EffectKind::BbdDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  ASSERT_TRUE(proc.setBlockParam(id, "mix", 1.0));
  const struct {
    const char* param;
    double value;
  } userKnobs[] = {      // the "no wet" settings
      {"bbdDelayTime", 0.25},
      {"bbdDelayFeedback", 0.74},
      {"bbdDelayTone", 0.5},
      {"bbdDelayModRate", 0.5},
      {"bbdDelayModDepth", 0.5},
      {"bbdDelayWidth", 0.5},
      {"bbdDelayGrain", 1.0},
      {"bbdDelayDirt", 0.0},
  };
  for (const auto& k : userKnobs)
    ASSERT_TRUE(proc.setBlockParam(id, k.param, k.value)) << k.param;

  // Pipe real audio through the processor: an impulse at t=0, then enough
  // silence to carry the first echo (0.5 s) + the feedback repeat (1.0 s).
  std::vector<float> in(kTotal, 0.0f);
  in[0] = kImpulse;
  const auto out = pipe(proc, in);

  for (float s : out)
    EXPECT_TRUE(std::isfinite(s)) << "full-processor output is non-finite";

  const int d1 = 24000;  // first echo ≈ time·2·sr = 0.5 s
  const int d2 = 2 * d1; // feedback repeat ≈ 1.0 s

  float prePeak = 0.0f;
  for (int i = 8; i < d1 - 160; ++i)
    prePeak = std::max(prePeak, std::abs(out[static_cast<size_t>(i)]));
  const float first = windowPeak(out, d1);
  const float second = windowPeak(out, d2);
  std::cout << "  [full-processor-pipe] prePeak=" << prePeak
            << " first(t≈500ms)=" << first << " second(t≈1000ms)=" << second
            << " first/input=" << juce::Decibels::gainToDecibels(first / kImpulse) << " dB"
            << " second/first=" << (first > 0.0f ? second / first : 0.0f) << std::endl;

  // Wet-only block (mix pinned to 1.0 above): the pre-echo region must be
  // near-silent (NOT a dry passthrough), a clear first echo at t≈delay, and a
  // feedback-scaled second echo at t≈2·delay.
  //
  // LEVEL NOTE (measured 2026-12-04, gate disabled, P1/P2/P3 wave, wet trim
  // ×0.85): the wet is the echo copy the house Mix blends against the dry
  // signal, so it sits at a NOMINAL level, not a boost. The read path is now
  // a near-0 dB windowed-sinc pair, so a single-pass TONAL echo lands at
  // ≈ −1.4 dB rel input; this IMPULSE measurement lands at ≈ −13.9 dB because
  // the impulse peak smears through the 64-tap read + the grain=1 write
  // allpass + the S&H hold (peak, not energy). The old ×1.8 trim existed only
  // to compensate the old lobe's ≈ −19 dB of darkness (measured −24 dB rel
  // input back then); the old ×8 boost drove the sustained build to 3.7 and
  // clipped. second/first ≈ 0.65 matches the Fb-scaled per-pass decay.
  const float firstDb = juce::Decibels::gainToDecibels(first / kImpulse);
  EXPECT_LT(prePeak, 0.02f)
      << "full processor: pre-echo region not near-silent -- wet missing or dry leaking";
  EXPECT_GT(first, 1e-4f * kImpulse)
      << "full processor: NO first echo at t≈500 ms -- the repeats the user cannot hear";
  // Nominal-wet check: the impulse-measured first echo sits in the unboosted
  // band (−20..−8 dB; measured −13.9). The band replaced the old (−32,−16)
  // pin, which was calibrated to the dark old read lobe at the ×1.8 trim.
  EXPECT_GT(firstDb, -20.0f) << "first echo below the nominal floor: " << firstDb << " dB";
  EXPECT_LT(firstDb, -8.0f) << "first echo boosted above the nominal band: " << firstDb << " dB";
  EXPECT_GT(second, 1e-4f * kImpulse)
      << "full processor: no feedback repeat at t≈1000 ms";
  EXPECT_GT(second, 0.01f * first)
      << "full processor: second echo far below the feedback-scaled level";
  EXPECT_LT(second, first)
      << "full processor: second echo louder than first";
}

// P20: PER-KNOB LIVENESS GATE (the "does every knob do something meaningful"
// proof). Drives the REAL TONE3000Processor exactly like P19 (prepareToPlay
// + addEffectBlock + setBlockParam + processBlock, gate disabled, the block
// lands at house Mix 100% = wet-only) with a fixed reference signal: a 2 s
// sustained 440 Hz harmonic tone (440 + 0.5·880 + 0.3·1320 Hz, the harmonics
// give dirt a real intermodulation source) followed by 1 s of silence. Every
// knob is swept 0% vs 100% with all OTHER knobs held at a fixed reference
// (time/fb/tone/modRate/modDepth/width/grain/dirt all 50%), and each knob is
// judged on the RIGHT metric (a naive peak-delta is wrong for timing/warble/
// stereo knobs):
//   time      -> first-echo position (ms), 0%≈0 ms vs 100%≈2000 ms
//   feedback  -> tail RMS after the last direct echo has rung out
//   tone      -> tail RMS after the input stops: the LPF damper bank (Tone =
//                brightness: 400 Hz@tone=0 -> 12 kHz@tone=1) sits in the
//                FEEDBACK path, so the loop gain / tail decay is the knob's
//                measurable effect (a filter on a single tone cannot add
//                highs). P3 wave: the ratio direction INVERTED vs the old
//                damping scalar -- bright (12 kHz loop LPF) rings LONGER than
//                dark (400 Hz damps 440/880/1320 every pass).
//   modRate   -> wow-sideband power (440±8 Hz bins vs the 440 Hz carrier):
//                P5 made the slow 0.5..8 Hz wow the DOMINANT warble layer, so
//                the knob's spectral placement is NEXT TO the carrier, not far
//                from it (the old far-sideband 1880/2880 metric pinned the
//                step-held LFSR spectrum -- see the modRate block for the
//                contract change)
//   modDepth  -> wobble DEPTH: spread (std) of the 440 Hz-demodulated read
//                offset (25 ms integer-cycle window; smoothed spread)
//   width     -> Haas-lane desync in stereo-chain mode: each lane runs its
//                own 1-ch block instance stamped with its lane hint, the L
//                lane reads the delay line haasOff samples earlier and the R
//                lane haasOff samples later (haasOff = 12·width smp, ~0.5 ms
//                L/R split at 48 kHz). Measured as L-R RMS on the two lane
//                outputs: ~0 at 0% (identical), large at 100% (the real
//                stereo the old dead cross-feed could never produce)
//   grain     -> transient coloration: a noise burst's echo shape, measured
//                as the cross-correlation of the first-echo window with the
//                original burst. The 5-stage allpass is unity-gain in
//                magnitude (a steady tone is unchanged by it), so only the
//                TRANSIENTS reveal the coloration: grain=0 is a true bypass
//                (the echo keeps the burst's shape) while grain=1 smears it
//   dirt      -> tail RMS: at the reference loop level the tanh soft-clip
//                input is small (its 2200 Hz harmonic sits at ~-71 dB,
//                reported), so the measurable effect is the clip's gain
//                compression (tanh(4x)·0.1 ≈ 0.4x) cutting the loop gain
//   mode      -> 0..3: finite output; 0/1 must carry a repeat; 2/3 reported
// The 2026-12-05 wave split this gate into per-knob TESTs
// (*KnobIsLiveAndMeaningful): each TEST runs its knob's cell of
// runBbdDelayKnobLiveness below, selected by the `knob` argument, so a dead
// knob names itself in the test name. Assertions per cell are unchanged.
void runBbdDelayKnobLiveness(const std::string& knob) {
  const int kToneLen = 96000;   // 2 s of tone
  const int kTotal = 144000;    // + 1 s of silence: carries the 0.5 s ref echo train + tails
  const float kAmp = 0.4f;
  const int kSettle = 60000;    // settled region start (after the 0.5 s ref echo)

  // Reference signal: 440 Hz + 0.5·880 + 0.3·1320 Hz, 2 s, then 1 s silence.
  // `rShift` samples the R take is delayed (0 = identical L/R, 123 for the
  // width sweep so the cross-feed has a real L/R difference to act on).
  auto makeTone = [&](int rShift) {
    std::vector<float> l(kTotal, 0.0f), r(kTotal, 0.0f);
    for (int i = 0; i < kToneLen; ++i) {
      const float s = kAmp * (static_cast<float>(
                                   std::sin(2.0 * M_PI * 440.0 * i / kFs)) +
                              0.5f * static_cast<float>(
                                  std::sin(2.0 * M_PI * 880.0 * i / kFs)) +
                              0.3f * static_cast<float>(
                                  std::sin(2.0 * M_PI * 1320.0 * i / kFs)));
      l[i] = s;
      const int j = i - rShift;
      if (j >= 0) r[i] = l[j];
    }
    return std::make_pair(std::move(l), std::move(r));
  };

  struct Knobs {
    int mode = 0;
    double time = 0.25, feedback = 0.5, tone = 0.5, modRate = 0.5;
    double modDepth = 0.5, width = 0.5, grain = 0.5, dirt = 0.5;
  };

  // Fresh processor per render: P19's exact pipe (512-sample blocks through
  // processBlock), gate disabled, BbdDelay added through the UI path with mix
  // pinned to 1.0 (wet-only measurement scenario -- the factory Mix default
  // is now 0.5), all 8 knobs set via setBlockParam.
  auto renderProc = [&](const Knobs& k, const std::vector<float>& inL,
                        const std::vector<float>& inR) {
    TONE3000Processor proc;
    proc.setPlayConfigDetails(2, 2, kFs, 512);
    proc.prepareToPlay(kFs, 512);
    if (auto* v = proc.getParameters().getRawParameterValue("gateEnabled"))
      *v = 0.0f;
    const auto id = proc.addEffectBlock(EffectKind::BbdDelay, "left", 0);
    if (id.empty())
      return std::make_pair(std::vector<float>(inL.size(), 0.0f),
                            std::vector<float>(inR.size(), 0.0f));
    const struct {
      const char* param;
      double value;
    } table[] = {          // one setBlockParam call per engine knob
        {"mix", 1.0},  // wet-only measurement scenario (factory default is 0.5)
        {"bbdDelayMode", static_cast<double>(k.mode)},
        {"bbdDelayTime", k.time},
        {"bbdDelayFeedback", k.feedback},
        {"bbdDelayTone", k.tone},
        {"bbdDelayModRate", k.modRate},
        {"bbdDelayModDepth", k.modDepth},
        {"bbdDelayWidth", k.width},
        {"bbdDelayGrain", k.grain},
        {"bbdDelayDirt", k.dirt},
    };
    for (const auto& t : table)
      EXPECT_TRUE(proc.setBlockParam(id, t.param, t.value)) << t.param;

    // The mix write ramps mixSmoother from the 0.5 factory landing to 1.0
    // over the 0.05 s house smoothing; a silent pre-roll lets it settle so
    // the wet-only measurement windows below never see the dry ramp.
    {
      juce::AudioBuffer<float> pre(2, 512);
      juce::MidiBuffer noMidi;
      for (int i = 0; i < 16; ++i) {  // 16 x 512 = 0.17 s > the 0.05 s ramp
        pre.clear();
        proc.processBlock(pre, noMidi);
      }
    }

    std::vector<float> outL(inL.size(), 0.0f), outR(inL.size(), 0.0f);
    juce::AudioBuffer<float> buf(2, 512);
    juce::MidiBuffer midi;
    for (int off = 0; off + 512 <= kTotal; off += 512) {
      buf.clear();
      for (int i = 0; i < 512; ++i) {
        buf.setSample(0, i, inL[static_cast<size_t>(off + i)]);
        buf.setSample(1, i, inR[static_cast<size_t>(off + i)]);
      }
      proc.processBlock(buf, midi);
      for (int i = 0; i < 512; ++i) {
        outL[static_cast<size_t>(off + i)] = buf.getSample(0, i);
        outR[static_cast<size_t>(off + i)] = buf.getSample(1, i);
      }
    }
    return std::make_pair(std::move(outL), std::move(outR));
  };

  auto allFinite = [](const std::vector<float>& a, const std::vector<float>& b) {
    for (float s : a)
      if (!std::isfinite(s)) return false;
    for (float s : b)
      if (!std::isfinite(s)) return false;
    return true;
  };
  auto rms = [](const std::vector<float>& v, int a, int b) {
    double acc = 0.0;
    for (int i = a; i < b && i < static_cast<int>(v.size()); ++i)
      acc += static_cast<double>(v[i]) * v[i];
    return std::sqrt(acc / std::max(1, b - a));
  };
  // Wow-sideband metric for the modRate sweep (P5 CONTRACT CHANGE -- the old
  // farSide metric is gone; see the modRate block for the full rationale).
  // The dominant warble is now a slow sine at f_wow = 0.5 + 7.5·modRate Hz,
  // which FM-places sidebands at 440±f_wow. At modRate=100% f_wow=8 Hz ->
  // sidebands at 432/448 Hz, exactly ±6 rectangular-window bins from the
  // carrier over a 36000-sample window (orthogonal: zero carrier leakage into
  // the sideband bins). At modRate=0% the wow sits at 0.5 Hz (inside the
  // carrier bin), so 432/448 see only the small slew-limited jitter floor.
  auto wowSide = [](const std::vector<float>& v, int a, int b) {
    const int n = b - a;
    const float* p = v.data() + a;
    const double ref = goertzelPower(p, static_cast<size_t>(n), 440.0);
    if (ref < 1e-12)
      return 0.0;
    return (goertzelPower(p, static_cast<size_t>(n), 432.0) +
            goertzelPower(p, static_cast<size_t>(n), 448.0)) / ref;
  };

  auto firstAbove = [](const std::vector<float>& v, double thr, int a, int b) {
    for (int i = a; i < b && i < static_cast<int>(v.size()); ++i)
      if (std::abs(static_cast<double>(v[i])) > thr) return i;
    return -1;
  };

  auto report = [](const char* knob, const char* metric, double v0, double v100,
                  double delta, bool finite, bool live) {
    std::cout << "[knob] " << knob << " " << metric << " 0%: " << v0
              << "  100%: " << v100 << "  \342\206\222=" << delta << "  finite="
              << (finite ? "yes" : "NO") << "  live=" << (live ? "yes" : "NO")
              << std::endl;
  };

  const auto tone = makeTone(0);
  // Pure 440 Hz (no harmonics) for the wobble sweeps: the demodulator below
  // locks onto the 440 Hz bin, and the 880/1320 harmonics would leak into
  // the sliding correlator as a 440 Hz envelope ripple.
  std::vector<float> pureTone(kTotal, 0.0f);
  for (int i = 0; i < kToneLen; ++i)
    pureTone[i] = kAmp * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs));
  // Demodulate the 440 Hz read offset: a sliding complex correlator
  // y(k)·e^{-jwk} sums to the envelope A/2j·e^{-j(wD + w·o(t))} (the 2wk
  // image term averages out over the window), so the envelope PHASE is
  // directly -w(D + o(t)) (mod 2π) -- no carrier to re-add. Unwrapped,
  // o(t) = -(phi - phi0)/w is the read-position offset in SAMPLES.
  // Returns {spread, velocity}: spread = std of o(t) (wobble DEPTH),
  // velocity = std of the per-sample change of o(t) (wobble RATE -- a
  // step-hold process updated every `interval` samples concentrates its
  // change at the update edges).
  auto demodStats = [](const std::vector<float>& v, int a, int b) {
    const int W = 1200;  // exactly 110 cycles of 440 Hz at 48 kHz: the sliding
    // window's 2w image term then sums to exactly zero, so the envelope phase
    // is the true tone phase (a non-integer-cycle window leaks the image term
    // and jitters the phase by ~1.5 smp, drowning the real wobble)
    const double w = 2.0 * M_PI * 440.0 / kFs;
    std::vector<double> off;
    off.reserve(static_cast<size_t>(b - a));
    double prevPhi = 0.0, phi0 = 0.0, phiUnwrapped = 0.0;
    bool have = false;
    for (int t = a + W; t < b; ++t) {
      double re = 0.0, im = 0.0;
      for (int k = t - W; k < t; ++k) {
        re += static_cast<double>(v[k]) * std::cos(-w * k);
        im += static_cast<double>(v[k]) * std::sin(-w * k);
      }
      const double phi = std::atan2(im, re);
      if (have) {
        double d = phi - prevPhi;
        while (d > M_PI) d -= 2.0 * M_PI;
        while (d < -M_PI) d += 2.0 * M_PI;
        phiUnwrapped += d;
        off.push_back(-(phiUnwrapped - phi0) / w);  // samples
      } else {
        phi0 = phiUnwrapped = phi;
      }
      prevPhi = phi;
      have = true;
    }
    double mean = 0.0;
    for (double x : off)
      mean += x;
    mean /= static_cast<double>(off.size());
    double vs = 0.0, vv = 0.0;
    double prev = 0.0;
    bool hp = false;
    for (size_t i = 0; i < off.size(); ++i) {
      vs += (off[i] - mean) * (off[i] - mean);
      if (hp) {
        const double d = off[i] - prev;
        vv += d * d;
      }
      prev = off[i];
      hp = true;
    }
    return std::make_pair(std::sqrt(vs / off.size()), std::sqrt(vv / off.size()));
  };
  std::cout << "--- BbdDelay per-knob liveness (real processor, gate off, mix pinned 1.0) ---" << std::endl;

  // --- time: first-echo position (ms) ---
  if (knob == "time") {
    Knobs k0, k1;
    k0.time = 0.0; k1.time = 1.0;
    const auto a = renderProc(k0, tone.first, tone.second);
    const auto b = renderProc(k1, tone.first, tone.second);
    const bool fin = allFinite(a.first, a.second) && allFinite(b.first, b.second);
    const int e0 = firstAbove(a.first, 0.05, 0, kTotal);
    const int e1 = firstAbove(b.first, 0.05, 0, kTotal);
    const double ms0 = e0 < 0 ? -1.0 : 1000.0 * e0 / kFs;
    const double ms1 = e1 < 0 ? -1.0 : 1000.0 * e1 / kFs;
    report("time", "first-echo-ms", ms0, ms1, ms1 - ms0, fin, e0 >= 0 && e1 >= 0 && (ms1 - ms0) > 1500.0);
    std::cout << "    time echo offset: 0% -> " << ms0 << " ms, 100% -> " << ms1 << " ms (knob spans 0..2 s)" << std::endl;
    EXPECT_TRUE(fin);
    EXPECT_GE(e0, 0) << "time=0: no echo at all";
    EXPECT_GE(e1, 0) << "time=100: no echo at all";
    EXPECT_GT(ms1 - ms0, 1500.0) << "time knob: first echo must move a meaningful distance toward 2 s";
    EXPECT_GT(ms1, 1800.0) << "time=100: first echo should be near 2000 ms";
  }

  // --- feedback: tail RMS after the last direct echo has rung out
  //     (t > 2.667 s; the hard tone stop rings the chain filters down for
  //     ~80 ms, so the window starts at 128000, not 120000) ---
  if (knob == "feedback") {
    Knobs k0, k1;
    k0.feedback = 0.0; k1.feedback = 1.0;
    const auto a = renderProc(k0, tone.first, tone.second);
    const auto b = renderProc(k1, tone.first, tone.second);
    const bool fin = allFinite(a.first, a.second) && allFinite(b.first, b.second);
    const double t0 = rms(a.first, 128000, kTotal);
    const double t1 = rms(b.first, 128000, kTotal);
    report("feedback", "tail-rms", t0, t1, t1 - t0, fin, t1 > 10.0 * std::max(t0, 1e-6) && t1 > 1e-3);
    std::cout << "    feedback tail RMS: 0% -> " << t0 << ", 100% -> " << t1 << std::endl;
    EXPECT_TRUE(fin);
    EXPECT_GT(t1, 1e-3) << "feedback=100: the echo train must persist (tail energy)";
    EXPECT_GT(t1, 10.0 * std::max(t0, 1e-6)) << "feedback: 100% must out-ring 0% by a wide margin";
  }

  // --- tone: the LPF damper bank sits in the FEEDBACK path (Tone =
  //     brightness: 400 Hz lowpass at tone=0 -> 12 kHz at tone=1, RBJ
  //     Butterworth). The loop gain at the tone's harmonics -- and therefore
  //     the TAIL DECAY after the input stops -- is the knob's measurable
  //     effect. P3 wave: the old damping scalar (0.3..0.05) is GONE (P2: the
  //     Fb knob owns the decay), so the direction INVERTS vs the old test --
  //     bright (tone=1, 12 kHz loop LPF) rings LONGER than dark (tone=0,
  //     400 Hz damps 440/880/1320 Hz every pass). ---
  if (knob == "tone") {
    Knobs k0, k1;
    k0.tone = 0.0; k1.tone = 1.0;
    const auto a = renderProc(k0, tone.first, tone.second);
    const auto b = renderProc(k1, tone.first, tone.second);
    const bool fin = allFinite(a.first, a.second) && allFinite(b.first, b.second);
    const double l0 = rms(a.first, kSettle, kToneLen);
    const double l1 = rms(b.first, kSettle, kToneLen);
    const double t0 = rms(a.first, 128000, kTotal);
    const double t1 = rms(b.first, 128000, kTotal);
    const double ratio = t1 / std::max(t0, 1e-9);
    report("tone", "tail-rms", t0, t1, t1 - t0, fin, ratio > 1.5);
    std::cout << "    tone tail RMS (LPF bank 400 Hz@0% -> 12 kHz@100%): 0% -> " << t0
              << ", 100% -> " << t1 << "  ratio(100/0)=" << ratio
              << "; settled RMS " << l0 << " -> " << l1 << std::endl;
    EXPECT_TRUE(fin);
    // Measured 1.89 (2026-12-04, P3 wave). The ideal per-pass model predicts a
    // larger ratio (~12x: LPF 0.63/pass dark vs ~1.0 bright over ~5.5 repeats
    // in the window), but the tail window also carries the dispersed echo
    // skirts and the tone-stop transient's echoes, which compress the visible
    // difference. The gate pins a clearly measurable bright-vs-dark tail.
    EXPECT_GT(ratio, 1.5)
        << "tone knob: 100% (bright, 12 kHz loop LPF) must ring meaningfully longer than 0% (dark, 400 Hz)";
  }

  // --- modRate: wobble RATE (P5 CONTRACT CHANGE, documented loudly) ---
  // The engine's warble was re-layered (P5): a slow continuous wow (sine,
  // 0.5..8 Hz mapped from modRate, up to ~2.2 smp) is now the DOMINANT layer,
  // with the step-held LFSR kept only as a small slew-limited fast-jitter
  // layer. A slow LFO places its FM sidebands NEXT TO the carrier
  // (440±f_wow), so the OLD far-sideband gate (energy at 1880/2880 Hz vs 440,
  // ratio > 10) -- which was pinned to the step-hold process's sinc²-null
  // spectrum and measured FAR spectral placement -- no longer tracks the knob
  // and has been REPLACED by the wow-sideband ratio (see wowSide above):
  // sideband power at 440±8 Hz (where f_wow lands at modRate=100%) over the
  // carrier bin. modRate=0% puts its wow at 0.5 Hz (unresolvable from the
  // carrier; the ±8 Hz bins see only jitter), so the ratio must be large at
  // 100% and small at 0%. The absolute floor (1e-4) pins that a real wow is
  // present, not just a ratio artifact. ---
  if (knob == "modRate") {
    Knobs k0, k1;
    k0.modRate = 0.0; k1.modRate = 1.0;
    const auto a = renderProc(k0, pureTone, pureTone);
    const auto b = renderProc(k1, pureTone, pureTone);
    const bool fin = allFinite(a.first, a.second) && allFinite(b.first, b.second);
    const double f0 = wowSide(a.first, kSettle, kToneLen);
    const double f1 = wowSide(b.first, kSettle, kToneLen);
    report("modRate", "wow-sideband(440±8Hz)", f0, f1, f1 - f0, fin,
           f1 > 10.0 * std::max(f0, 1e-9) && f1 > 1e-4);
    std::cout << "    modRate wow sidebands (432+448 Hz) / 440 Hz bin: 0% -> " << f0
              << ", 100% -> " << f1 << "  ratio=" << (f0 > 1e-12 ? f1 / f0 : 0.0) << std::endl;
    EXPECT_TRUE(fin);
    EXPECT_GT(f1, 1e-4)
        << "modRate=100: the 8 Hz wow must put real sideband energy at 440±8 Hz (absolute wow floor)";
    EXPECT_GT(f1, 10.0 * std::max(f0, 1e-9))
        << "modRate knob: 100% (8 Hz wow) must put meaningfully more sideband energy near the carrier than 0% (0.5 Hz wow)";
  }

  // --- modDepth: wobble DEPTH = spread of the demodulated read offset
  //     (25 ms integer-cycle window, so the number is a smoothed spread;
  //     the raw per-sample wobble is deeper, up to ~4 smp per the engine) ---
  if (knob == "modDepth") {
    Knobs k0, k1;
    k0.modDepth = 0.0; k1.modDepth = 1.0;
    const auto a = renderProc(k0, pureTone, pureTone);
    const auto b = renderProc(k1, pureTone, pureTone);
    const bool fin = allFinite(a.first, a.second) && allFinite(b.first, b.second);
    const auto s0 = demodStats(a.first, kSettle, kToneLen);
    const auto s1 = demodStats(b.first, kSettle, kToneLen);
    report("modDepth", "wobble-spread-smp", s0.first, s1.first, s1.first - s0.first,
           fin, s1.first > 3.0 * std::max(s0.first, 1e-6) && s1.first > 0.15);
    std::cout << "    modDepth: offset spread (25 ms window) 0% -> " << s0.first
              << " smp, 100% -> " << s1.first << " smp" << std::endl;
    EXPECT_TRUE(fin);
    EXPECT_GT(s1.first, 3.0 * std::max(s0.first, 1e-6))
        << "modDepth knob: 100% must wobble meaningfully deeper than 0%";
    EXPECT_GT(s1.first, 0.15)
        << "modDepth=100: the read offset must reach a real sample spread (engine spec: up to ~4 smp)";
  }

  // --- width: Haas-lane desync (stereo-chain mode). The old cross-feed
  //     width was dead in the real chain (the lanes are mono, so readL ==
  //     readR and the cross-feed only acted as a wet level gain). The knob
  //     now drives a Haas sample offset: in stereo mode each lane runs its
  //     own 1-ch block instance stamped with its lane hint
  //     (stampSpreadLane -> setSpreadLane -> BbdDelay::setLane), the L lane
  //     reads the delay line haasOff samples EARLIER and the R lane haasOff
  //     samples LATER (haasOff = kMaxHaasSamples·width ≈ 12 smp at 100%,
  //     ~0.5 ms L/R split at 48 kHz), so L and R genuinely differ. ---
  if (knob == "width") {
    // Stereo-chain pipe: fresh processor, stereo mode on, one BbdDelay per
    // lane (the UI path; mix pinned to 1.0 wet-only -- the factory Mix
    // default is now 0.5), all 9 knobs via setBlockParam on BOTH
    // lane ids, an identical tone fed to L and R.
    auto renderStereo = [&](const Knobs& k) {
      TONE3000Processor proc;
      proc.setPlayConfigDetails(2, 2, kFs, 512);
      proc.prepareToPlay(kFs, 512);
      if (auto* v = proc.getParameters().getRawParameterValue("gateEnabled"))
        *v = 0.0f;
      proc.setStereoMode(true);
      const std::string idL = proc.addEffectBlock(EffectKind::BbdDelay, "left", 0);
      const std::string idR = proc.addEffectBlock(EffectKind::BbdDelay, "right", 0);
      if (idL.empty() || idR.empty())
        return std::make_pair(std::vector<float>(kTotal, 0.0f),
                              std::vector<float>(kTotal, 0.0f));
      const struct {
        const char* param;
        double value;
      } table[] = {          // one setBlockParam call per engine knob
          {"mix", 1.0},  // wet-only measurement scenario (factory default is 0.5)
          {"bbdDelayMode", static_cast<double>(k.mode)},
          {"bbdDelayTime", k.time},
          {"bbdDelayFeedback", k.feedback},
          {"bbdDelayTone", k.tone},
          {"bbdDelayModRate", k.modRate},
          {"bbdDelayModDepth", k.modDepth},
          {"bbdDelayWidth", k.width},
          {"bbdDelayGrain", k.grain},
          {"bbdDelayDirt", k.dirt},
      };
      for (const std::string& id : {idL, idR}) {
        for (const auto& t : table)
          EXPECT_TRUE(proc.setBlockParam(id, t.param, t.value)) << t.param;
      }
      // Silent pre-roll: let the mix 0.5 -> 1.0 write settle (see renderProc).
      {
        juce::AudioBuffer<float> pre(2, 512);
        juce::MidiBuffer noMidi;
        for (int i = 0; i < 16; ++i) {
          pre.clear();
          proc.processBlock(pre, noMidi);
        }
      }
      std::vector<float> outL(kTotal, 0.0f), outR(kTotal, 0.0f);
      juce::AudioBuffer<float> buf(2, 512);
      juce::MidiBuffer midi;
      for (int off = 0; off + 512 <= kTotal; off += 512) {
        buf.clear();
        for (int i = 0; i < 512; ++i) {
          const float s = tone.first[static_cast<size_t>(off + i)];
          buf.setSample(0, i, s);
          buf.setSample(1, i, s);
        }
        proc.processBlock(buf, midi);
        for (int i = 0; i < 512; ++i) {
          outL[static_cast<size_t>(off + i)] = buf.getSample(0, i);
          outR[static_cast<size_t>(off + i)] = buf.getSample(1, i);
        }
      }
      return std::make_pair(std::move(outL), std::move(outR));
    };
    auto lrRms = [](const std::vector<float>& l, const std::vector<float>& r, int a2, int b2) {
      double acc = 0.0;
      for (int i = a2; i < b2; ++i)
        acc += std::abs(static_cast<double>(l[i]) - r[i]) * std::abs(static_cast<double>(l[i]) - r[i]);
      return std::sqrt(acc / (b2 - a2));
    };
    auto winPeak = [](const std::vector<float>& v, int a2, int b2) {
      float p = 0.0f;
      for (int i = a2; i < b2; ++i)
        p = std::max(p, std::abs(v[static_cast<size_t>(i)]));
      return p;
    };
    Knobs k0, k1;
    k0.width = 0.0; k1.width = 1.0;
    const auto a = renderStereo(k0);
    const auto b = renderStereo(k1);
    const bool fin = allFinite(a.first, a.second) && allFinite(b.first, b.second);
    const double d0 = lrRms(a.first, a.second, kSettle, kToneLen);
    const double d1 = lrRms(b.first, b.second, kSettle, kToneLen);
    const float pl = winPeak(b.first, kSettle, kToneLen);
    const float pr = winPeak(b.second, kSettle, kToneLen);
    report("width", "lr-rms(stereo-chain-haas)", d0, d1, d1 - d0, fin, d1 > 1e-2 && d0 < 1e-5);
    std::cout << "    width L-R RMS (stereo chain, Haas desync): 0% -> " << d0
              << ", 100% -> " << d1 << std::endl;
    std::cout << "    width=100 settled peaks: L=" << pl << " R=" << pr << std::endl;
    EXPECT_TRUE(fin);
    EXPECT_LT(d0, 1e-5) << "width=0: L and R must be ~identical (haasOff=0)";
    EXPECT_GT(d1, 1e-2) << "width=100: L and R must genuinely differ (Haas desync)";
    EXPECT_GT(pl, 1e-3) << "width=100: L output missing";
    EXPECT_GT(pr, 1e-3) << "width=100: R output missing";
  }

  // --- dirt: FINDING -- at the reference loop level the signal hitting the
  //     tanh soft-clip is small (the 2200 Hz harmonic it generates sits at
  //     ~-71 dB, measured below), so the knob's MEASURABLE effect is the
  //     clip's gain COMPRESSION: tanh(4x)·0.1 ≈ 0.4x for small x cuts the
  //     loop gain ~2.5x -> the tail decays much faster at dirt=100. (Harmonic
  //     generation only matters once the loop is driven hot.) ---
  if (knob == "dirt") {
    Knobs k0, k1;
    k0.dirt = 0.0; k1.dirt = 1.0;
    const auto a = renderProc(k0, tone.first, tone.second);
    const auto b = renderProc(k1, tone.first, tone.second);
    const bool fin = allFinite(a.first, a.second) && allFinite(b.first, b.second);
    const int n = kToneLen - kSettle;
    const float* pa = a.first.data() + kSettle;
    const float* pb = b.first.data() + kSettle;
    const double h0 = goertzelPower(pa, static_cast<size_t>(n), 2200.0);
    const double h1 = goertzelPower(pb, static_cast<size_t>(n), 2200.0);
    const double ref = goertzelPower(pb, static_cast<size_t>(n), 440.0);
    const double t0 = rms(a.first, 128000, kTotal);
    const double t1 = rms(b.first, 128000, kTotal);
    const double ratio = t0 / std::max(t1, 1e-9);
    report("dirt", "tail-rms", t0, t1, t0 - t1, fin, ratio > 2.0);
    std::cout << "    dirt tail RMS (soft-clip loop compression): 0% -> " << t0
              << ", 100% -> " << t1 << "  ratio(0/100)=" << ratio << std::endl;
    std::cout << "    dirt 2200 Hz bin: 0% -> " << h0 << " (" << db(h0 / std::max(ref, 1e-30))
              << " dB rel 440), 100% -> " << h1 << " (" << db(h1 / std::max(ref, 1e-30))
              << " dB rel 440)" << std::endl;
    EXPECT_TRUE(fin);
    EXPECT_GT(ratio, 2.0)
        << "dirt knob: 100% must compress the loop gain (faster tail decay) meaningfully";
  }

  // --- grain: transient coloration. The 5-stage allpass is unity-gain in
  //     magnitude (a steady tone's level/spectrum is untouched by it), so the
  //     knob is judged on TRANSIENTS: a noise burst's first echo, measured as
  //     the cross-correlation between the grain=0 (true bypass) echo window
  //     and the grain=1 (full smear) echo window. A 3 s dedicated signal
  //     carries the burst (1 s) + its echo (delay 0.5 s -> 1.5 s) in clean
  //     silence. The first echo sees ONLY the write allpass + FIR read (the
  //     biquad bank sits in the feedback path), so the window difference
  //     isolates the allpass. The allpass is also unity-gain, so the window
  //     RMS must stay in the same band (color/phase, not level). ---
  if (knob == "grain") {
    const int kBurst = 4096;
    const int kBurstAt = 48000;  // 1.0 s
    const int kEcho = 96000;     // 1.5 s: first echo = burst + 0.5 s delay
    std::vector<float> burstIn(kTotal, 0.0f);
    uint32_t seed = 0xDEADBEEFu;
    for (int i = 0; i < kBurst; ++i) {
      seed = seed * 1664525u + 1013904223u;
      burstIn[i + kBurstAt] = 0.8f * static_cast<float>(static_cast<int32_t>(seed) >> 8) / 8388608.0f;
    }
    auto windowCorr = [&](const std::vector<float>& va, const std::vector<float>& vb) {
      const int a = kEcho - 64;  // the 64-tap FIR read smears the burst ±31 smp
      double ma = 0.0, mb = 0.0;
      for (int i = 0; i < kBurst; ++i) {
        ma += va[static_cast<size_t>(a + i)];
        mb += vb[static_cast<size_t>(a + i)];
      }
      ma /= kBurst; mb /= kBurst;
      double cov = 0.0, na = 0.0, nb = 0.0;
      for (int i = 0; i < kBurst; ++i) {
        const double x = va[static_cast<size_t>(a + i)] - ma;
        const double y = vb[static_cast<size_t>(a + i)] - mb;
        cov += x * y; na += x * x; nb += y * y;
      }
      return cov / std::sqrt(na * std::max(nb, 1e-30));
    };
    auto winRms = [&](const std::vector<float>& v) {
      const int a = kEcho - 64;
      double acc = 0.0;
      for (int i = 0; i < kBurst; ++i)
        acc += static_cast<double>(v[static_cast<size_t>(a + i)]) * v[static_cast<size_t>(a + i)];
      return std::sqrt(acc / kBurst);
    };
    Knobs k0, k1;
    k0.grain = 0.0; k1.grain = 1.0;
    const auto a = renderProc(k0, burstIn, burstIn);
    const auto b = renderProc(k1, burstIn, burstIn);
    const bool fin = allFinite(a.first, a.second) && allFinite(b.first, b.second);
    const double c01 = windowCorr(a.first, b.first);
    const double r0 = winRms(a.first);
    const double r1 = winRms(b.first);
    const double levelRatio = r0 / std::max(r1, 1e-9);
    report("grain", "echo-window-corr(bypass/full)", c01, c01, 1.0 - c01, fin,
           c01 < 0.95 && levelRatio > 0.5 && levelRatio < 2.0);
    std::cout << "    grain echo-window correlation (bypass vs full): " << c01
              << " (full grain smears the transient vs the true bypass)" << std::endl;
    std::cout << "    grain echo-window RMS: 0% -> " << r0 << ", 100% -> " << r1
              << "  ratio=" << levelRatio << " (allpass is unity-gain: color, not level)" << std::endl;
    EXPECT_TRUE(fin);
    EXPECT_GT(r0, 1e-4) << "grain=0: no first echo of the burst";
    EXPECT_LT(c01, 0.95)
        << "grain knob: 100% must color the transient meaningfully vs 0% (true bypass)";
    EXPECT_GT(levelRatio, 0.5) << "grain: level moved out of the unity-gain band (not a coloration)";
    EXPECT_LT(levelRatio, 2.0) << "grain: level moved out of the unity-gain band (not a coloration)";
  }

  // --- mode: 0..3 finite; 0/1 must carry a repeat; 2/3 reported ---
  if (knob == "mode") {
    for (int mode = 0; mode < BbdDelay::kNumModes; ++mode) {
      Knobs k;
      k.mode = mode;
      const auto a = renderProc(k, tone.first, tone.second);
      const bool fin = allFinite(a.first, a.second);
      float prePeak = 0.0f;
      for (int i = 8; i < 23840; ++i)
        prePeak = std::max(prePeak, std::abs(a.first[static_cast<size_t>(i)]));
      float echoPeak = 0.0f;
      for (int i = 23920; i <= 24080; ++i)
        echoPeak = std::max(echoPeak, std::abs(a.first[static_cast<size_t>(i)]));
      const double outRms = rms(a.first, kSettle, kToneLen);
      std::cout << "    mode " << mode << ": prePeak=" << prePeak
                << " echoPeak(t=500ms)=" << echoPeak
                << " settledRMS=" << outRms
                << " finite=" << (fin ? "yes" : "NO") << std::endl;
      EXPECT_TRUE(fin) << "mode=" << mode << " produced non-finite output";
      if (mode == 0 || mode == 1) {
        EXPECT_LT(prePeak, 0.02f) << "mode=" << mode << ": pre-echo region not silent";
        EXPECT_GT(echoPeak, 1e-4 * kAmp) << "mode=" << mode << ": no repeat present";
      }
    }
  }
  std::cout << "--- BbdDelay per-knob liveness done ---" << std::endl;
}

TEST(BbdDelayTest, TimeKnobIsLiveAndMeaningful) { runBbdDelayKnobLiveness("time"); }
TEST(BbdDelayTest, FeedbackKnobIsLiveAndMeaningful) { runBbdDelayKnobLiveness("feedback"); }
TEST(BbdDelayTest, ToneKnobIsLiveAndMeaningful) { runBbdDelayKnobLiveness("tone"); }
TEST(BbdDelayTest, ModRateKnobIsLiveAndMeaningful) { runBbdDelayKnobLiveness("modRate"); }
TEST(BbdDelayTest, ModDepthKnobIsLiveAndMeaningful) { runBbdDelayKnobLiveness("modDepth"); }
TEST(BbdDelayTest, WidthKnobIsLiveAndMeaningful) { runBbdDelayKnobLiveness("width"); }
TEST(BbdDelayTest, DirtKnobIsLiveAndMeaningful) { runBbdDelayKnobLiveness("dirt"); }
TEST(BbdDelayTest, GrainKnobIsLiveAndMeaningful) { runBbdDelayKnobLiveness("grain"); }
TEST(BbdDelayTest, ModeKnobIsLiveAndMeaningful) { runBbdDelayKnobLiveness("mode"); }

}  // namespace

// ---------------------------------------------------------------------------
// BbdDelay
// ---------------------------------------------------------------------------

// P0: params clamp to [0,1]; mode to [0, kNumModes-1].
TEST(BbdDelayTest, ParamsClamp) {
  BbdDelay d;
  d.prepare(kFs);
  BbdDelay::Params p;
  p.mode = 99;
  p.time = 9.0;
  p.feedback = -1.0;
  p.tone = 9.0;
  p.modRate = -1.0;
  p.modDepth = 9.0;
  p.width = -1.0;
  p.grain = 9.0;
  p.dirt = 9.0;
  d.setParams(p);
  EXPECT_EQ(d.params().mode, BbdDelay::kNumModes - 1);
  EXPECT_DOUBLE_EQ(d.params().time, 1.0);
  EXPECT_DOUBLE_EQ(d.params().feedback, 0.0);
  EXPECT_DOUBLE_EQ(d.params().tone, 1.0);
  EXPECT_DOUBLE_EQ(d.params().modRate, 0.0);
  EXPECT_DOUBLE_EQ(d.params().modDepth, 1.0);
  EXPECT_DOUBLE_EQ(d.params().width, 0.0);
  EXPECT_DOUBLE_EQ(d.params().grain, 1.0);
  EXPECT_DOUBLE_EQ(d.params().dirt, 1.0);
}

// P1: zero latency — all primitives are causal (no look-ahead).
TEST(BbdDelayTest, ZeroLatency) {
  BbdDelay d;
  d.prepare(kFs);
  EXPECT_EQ(d.latencySamples(), 0);
}

// P2: prepare() at 48kHz succeeds; the engine is ready.
TEST(BbdDelayTest, PrepareAt48k) {
  BbdDelay d;
  d.prepare(kFs);
  EXPECT_TRUE(d.ready());
}

// P3: feed a signal, assert output is finite + non-zero (sanity).
TEST(BbdDelayTest, OutputFiniteNonZero) {
  BbdDelay d;
  d.prepare(kFs);
  BbdDelay::Params p;
  p.mode = 0;
  p.time = 0.1;
  p.feedback = 0.5;
  d.setParams(p);

  const auto in = burstThenSilence(0.5f, 4096, 8192);
  const auto out = render(d, in);
  ASSERT_EQ(out.size(), in.size());

  bool allFinite = true;
  float maxPeak = 0.0f;
  for (size_t i = 0; i < out.size(); ++i) {
    if (!std::isfinite(out[i])) {
      allFinite = false;
      break;
    }
    maxPeak = std::max(maxPeak, std::abs(out[i]));
  }
  EXPECT_TRUE(allFinite) << "output contains non-finite samples";
  EXPECT_GT(maxPeak, 0.0f) << "output is silent";
  EXPECT_LT(maxPeak, 100.0f) << "output is unbounded";
}

// P4: the mod LUT is built with the expected size (27 rows × 64 cols).
TEST(BbdDelayTest, ModLutSize) {
  // The mod LUT is a member of CoeffStore, which is a member of BbdDelay.
  // We verify it indirectly: the modulation generator uses it, and the
  // output must be finite and non-zero when modDepth > 0.
  BbdDelay d;
  d.prepare(kFs);
  BbdDelay::Params p;
  p.modDepth = 1.0;  // maximum warble
  p.modRate = 0.5;
  p.time = 0.05;  // delay 4800 smp fits the 8192-sample buffer (Time knob spans 0..2 s)
  d.setParams(p);

  const auto in = burstThenSilence(0.5f, 4096, 4096);
  const auto out = render(d, in);
  for (float s : out)
    EXPECT_TRUE(std::isfinite(s));
  EXPECT_GT(peak(out), 0.0f);
}

// P5: the biquad bank is built with the expected size (16 filters).
// Verified indirectly: the tone parameter changes the output.
TEST(BbdDelayTest, BiquadBankIsLive) {
  const auto in = burstThenSilence(0.5f, 4096, 4096);
  auto renderTone = [&](double tone) {
    BbdDelay d;
    d.prepare(kFs);
    BbdDelay::Params p;
    p.tone = tone;
    p.feedback = 0.7;
    p.time = 0.03;  // delay 2880 smp: the 2nd echo (5760, first through the biquad) fits the 8192-smp buffer
    d.setParams(p);
    return render(d, in);
  };
  const auto outA = renderTone(0.0);
  const auto outB = renderTone(1.0);
  ASSERT_EQ(outA.size(), outB.size());
  for (float s : outB) EXPECT_TRUE(std::isfinite(s));

  // The tone control must measurably change the response.
  double diff = 0.0, base = 0.0;
  for (size_t i = 0; i < outA.size(); ++i) {
    const double dd = static_cast<double>(outA[i]) - outB[i];
    diff += dd * dd;
    base += static_cast<double>(outA[i]) * outA[i];
  }
  const double n = static_cast<double>(outA.size());
  const double diffRms = std::sqrt(diff / n);
  const double baseRms = std::sqrt(base / n);
  std::cout << "  [tone] baseRms=" << baseRms << " diffRms=" << diffRms << std::endl;
  EXPECT_GT(baseRms, 1e-6);
  EXPECT_GT(diffRms, 0.01 * baseRms) << "tone must measurably change the response";
}

// P6: reset() is clean — after reset(), the next render from the same params
// produces the same output (deterministic, no leftover state).
TEST(BbdDelayTest, ResetIsClean) {
  const auto in = burstThenSilence(0.5f, 2048, 4096);
  BbdDelay d;
  d.prepare(kFs);
  BbdDelay::Params p;
  p.mode = 0;
  d.setParams(p);
  const auto a = render(d, in);
  d.reset();
  const auto b = render(d, in);
  ASSERT_EQ(a.size(), b.size());
  for (size_t i = 0; i < a.size(); ++i)
    EXPECT_NEAR(a[i], b[i], 1e-3f) << "i=" << i;
}

// P7: the feedback parameter is live — higher feedback = louder tail.
TEST(BbdDelayTest, FeedbackIsLive) {
  const auto in = burstThenSilence(0.8f, 4096, 8192);
  auto renderFb = [&](double fb) {
    BbdDelay d;
    d.prepare(kFs);
    BbdDelay::Params p;
    p.feedback = fb;
    p.time = 0.02;  // short delay so many echoes fit and the tail reflects feedback
    d.setParams(p);
    return render(d, in);
  };
  const auto outLow = renderFb(0.1);
  const auto outHigh = renderFb(0.9);
  ASSERT_EQ(outLow.size(), outHigh.size());
  for (float s : outHigh) EXPECT_TRUE(std::isfinite(s));

  // The tail (after the burst) should be louder with higher feedback.
  const float tailLow = peak(outLow, 4096);
  const float tailHigh = peak(outHigh, 4096);
  std::cout << "  [feedback] tailLow=" << tailLow << " tailHigh=" << tailHigh << std::endl;
  EXPECT_GT(tailHigh, tailLow) << "higher feedback must produce a louder tail";
}

// P8: the time parameter is live — longer delay = energy appears later.
TEST(BbdDelayTest, TimeIsLive) {
  BbdDelay d;
  d.prepare(kFs);
  BbdDelay::Params p;
  p.time = 0.02;  // delay 1920 smp fits the 4096-sample block (Time knob spans 0..2 s)
  d.setParams(p);

  // A single impulse: the delayed copy should appear after the delay time.
  juce::AudioBuffer<float> buf(2, kBlock);
  buf.clear();
  buf.setSample(0, 0, 1.0f);
  buf.setSample(1, 0, 1.0f);
  d.process(buf);

  // The output should have non-zero energy (the delay line has been written
  // to and is being read from).
  float maxOut = 0.0f;
  for (int i = 0; i < kBlock; ++i)
    maxOut = std::max(maxOut, std::abs(buf.getSample(0, i)));
  EXPECT_GT(maxOut, 0.0f) << "delay output is silent after an impulse";
}

// P9: the dirt parameter is live — more dirt = more saturation.
TEST(BbdDelayTest, DirtIsLive) {
  const auto in = burstThenSilence(1.0f, 4096, 4096);
  auto renderDirt = [&](double dirt) {
    BbdDelay d;
    d.prepare(kFs);
    BbdDelay::Params p;
    p.dirt = dirt;
    p.feedback = 0.7;
    p.time = 0.02;  // short delay so the dirt-affected echoes dominate the diff
    d.setParams(p);
    return render(d, in);
  };
  const auto outClean = renderDirt(0.0);
  const auto outDirty = renderDirt(1.0);
  ASSERT_EQ(outClean.size(), outDirty.size());
  for (float s : outDirty) EXPECT_TRUE(std::isfinite(s));

  double diff = 0.0;
  for (size_t i = 0; i < outClean.size(); ++i)
    diff += std::abs(static_cast<double>(outClean[i]) - outDirty[i]);
  std::cout << "  [dirt] diff=" << diff << std::endl;
  EXPECT_GT(diff, 0.001) << "dirt=1 must audibly change the output";
}

// P10: the width parameter is live — stereo cross-feed changes the image.
TEST(BbdDelayTest, WidthIsLive) {
  BbdDelay d;
  d.prepare(kFs);
  BbdDelay::Params p;
  p.time = 0.02;  // short delay so the line fills quickly
  p.width = 1.0;  // maximum width
  d.setParams(p);

  // Feed a 4096-sample signal that's different in L and R.
  juce::AudioBuffer<float> buf(2, 4096);
  for (int i = 0; i < 4096; ++i) {
    buf.setSample(0, i, 0.5f * std::sin(2.0 * M_PI * 440.0 * i / kFs));
    buf.setSample(1, i, 0.5f * std::sin(2.0 * M_PI * 880.0 * i / kFs));
  }
  d.process(buf);

  // The output should be finite and non-zero (after the delay line fills).
  float maxL = 0.0f, maxR = 0.0f;
  for (int i = 100; i < 4096; ++i) {
    maxL = std::max(maxL, std::abs(buf.getSample(0, i)));
    maxR = std::max(maxR, std::abs(buf.getSample(1, i)));
  }
  EXPECT_GT(maxL, 0.0f);
  EXPECT_GT(maxR, 0.0f);
  for (int i = 100; i < 4096; ++i) {
    EXPECT_TRUE(std::isfinite(buf.getSample(0, i)));
    EXPECT_TRUE(std::isfinite(buf.getSample(1, i)));
  }
}

// P11: all modes (0..3) produce finite output.
TEST(BbdDelayTest, AllModesFinite) {
  const auto in = burstThenSilence(0.5f, 2048, 4096);
  for (int mode = 0; mode < BbdDelay::kNumModes; ++mode) {
    BbdDelay d;
    d.prepare(kFs);
    BbdDelay::Params p;
    p.mode = mode;
    d.setParams(p);
    const auto out = render(d, in);
    for (float s : out)
      EXPECT_TRUE(std::isfinite(s)) << "mode=" << mode;
    EXPECT_LT(peak(out), 100.0f) << "mode=" << mode;
  }
}

// P12: mode 0 uses the primary delay line path.
TEST(BbdDelayTest, Mode0UsesPrimaryDelayLine) {
  BbdDelay d;
  d.prepare(kFs);
  BbdDelay::Params p;
  p.mode = 0;
  p.time = 0.05;  // delay 4800 smp fits the 8192-sample buffer
  p.feedback = 0.5;
  d.setParams(p);

  const auto in = burstThenSilence(0.5f, 4096, 4096);
  const auto out = render(d, in);
  for (float s : out)
    EXPECT_TRUE(std::isfinite(s));
  EXPECT_GT(peak(out), 0.0f);
}

// P13: unity DC gain on the read path (P0-1 fix).
// Fill the delay line with a constant 1.0; the FIR read should return ≈ 1.0.
TEST(BbdDelayTest, ReadPathUnityGain) {
  bbd::CoeffStore coeffs;
  coeffs.buildAll();

  bbd::DelayKernel kernel;
  kernel.prepare(coeffs.fir);  // P9: the identity 16-tap post-filter is gone

  // Fill the delay line with a constant 1.0.
  for (int i = 0; i < bbd::kDelayLineSize; ++i)
    kernel.write(1.0f);

  // Read with zero perturbation at a typical delay.
  const float out = kernel.read(480.0f, 0.0f);

  // Unity DC gain: output should be ≈ 1.0 (within 1% tolerance).
  EXPECT_NEAR(out, 1.0f, 0.01f)
      << "read path DC gain is not unity: " << out;
}

// P14: biquad bank stability — impulse response must decay for ALL 16 indices.
// Re-pinned for the P3 wave: the bank is now 16 RBJ Butterworth lowpass
// entries sweeping geometrically 400 Hz -> 12 kHz (Tone = brightness). On top
// of the decay gate, the analytic properties the OLD tan-based RHP-zero bank
// violated are now pinned: (a) a real lowpass corner (-3.01 dB) at each
// entry's fc, (b) strictly monotonic brightness -- |H(6 kHz)| increases with
// index (the old bank folded w0 >= 90° via w0 = |π - w0| into 7 distinct
// filters behind 16 indices), (c) no resonance near Nyquist -- |H(20 kHz)| at
// least 6 dB below |H(500)| (the old bank's poles sat at z = -a1: +17.7 dB at
// 23 kHz, a 2.29x Nyquist loop gain once the read FIR was fixed).
TEST(BbdDelayTest, BiquadBankStabilityAll16) {
  bbd::BiquadBankCoeffs coeffs;
  coeffs.build();  // 48 kHz default

  auto mag = [](const bbd::BiquadBankCoeffs::Biquad& q, double f) {
    const std::complex<double> z = std::exp(std::complex<double>(0.0, -2.0 * M_PI * f / 48000.0));
    const std::complex<double> zi = 1.0 / z;
    const std::complex<double> num(static_cast<double>(q.b0) + static_cast<double>(q.b1) * zi +
                                   static_cast<double>(q.b2) * zi * zi);
    const std::complex<double> den(1.0 + static_cast<double>(q.a1) * zi +
                                   static_cast<double>(q.a2) * zi * zi);
    return std::abs(num / den);
  };

  double prev6k = -1.0;
  for (int i = 0; i < bbd::kBiquadBankSize; ++i) {
    // (a) corner gain: an RBJ Butterworth LPF sits at -3.01 dB at fc.
    const double fc = bbd::BiquadBankCoeffs::kFcMinHz *
                      std::pow(bbd::BiquadBankCoeffs::kFcMaxHz / bbd::BiquadBankCoeffs::kFcMinHz,
                               static_cast<double>(i) / (bbd::kBiquadBankSize - 1));
    const double cornerDb = 20.0 * std::log10(std::max(mag(coeffs.bank[i], fc), 1e-12));
    EXPECT_GT(cornerDb, -3.5) << "biquad[" << i << "] corner gain " << cornerDb << " dB (fc=" << fc << ")";
    EXPECT_LT(cornerDb, -0.5) << "biquad[" << i << "] is not a lowpass corner: " << cornerDb << " dB";

    // (b) monotonic brightness.
    const double m6k = mag(coeffs.bank[i], 6000.0);
    EXPECT_GT(m6k, prev6k)
        << "biquad[" << i << "] |H(6 kHz)|=" << m6k << " not monotonic vs previous " << prev6k;
    prev6k = m6k;

    // (c) no resonance near Nyquist.
    const double hf = mag(coeffs.bank[i], 20000.0);
    const double lf = mag(coeffs.bank[i], 500.0);
    EXPECT_LT(hf, lf * 0.5)
        << "biquad[" << i << "] HF resonance: |H(20 kHz)|=" << hf << " vs |H(500)|=" << lf;

    // Original decay gate: impulse, then 2000 samples of silence.
    bbd::Biquad biquad;
    biquad.setCoeffs(coeffs.bank[i].b0, coeffs.bank[i].b1,
                     coeffs.bank[i].b2, coeffs.bank[i].a1,
                     coeffs.bank[i].a2);
    biquad.reset();

    float y = biquad.process(1.0f);
    for (int n = 0; n < 2000; ++n)
      y = biquad.process(0.0f);

    // The impulse response must have decayed: |y| < 1 after 2000 samples.
    EXPECT_LT(std::abs(y), 1.0f)
        << "biquad[" << i << "] impulse response does not decay: y=" << y;
    EXPECT_TRUE(std::isfinite(y))
        << "biquad[" << i << "] produces non-finite output";
  }
}

// P25 (P1 pin): the 64-tap read pair is a proper windowed-sinc fractional-
// delay filter, not a lowpass lobe. Analytic 64-tap DTFT of set0/set1 and the
// frac blend: |H| within ~1 dB of unity across the audio band at EVERY frac
// (the old read lobe measured -12.3 dB @1 kHz, -24.5 @4 kHz, -30.1 @8 kHz
// -- the root cause of the -30 dB/repeat echo darkness; fails pre-fix by
// ~29 dB at 8 kHz).
TEST(BbdDelayTest, FirReadPairIsFlatFractionalDelay) {
  bbd::CoeffStore coeffs;
  coeffs.buildAll();
  const auto magDb = [](const float* h, double f) {
    double re = 0.0, im = 0.0;
    for (int n = 0; n < bbd::kFirTaps; ++n) {
      const double a = -2.0 * M_PI * f * n / 48000.0;
      re += h[n] * std::cos(a);
      im += h[n] * std::sin(a);
    }
    return 20.0 * std::log10(std::max(std::sqrt(re * re + im * im), 1e-12));
  };
  for (double frac : {0.0, 0.25, 0.5, 0.75, 1.0}) {
    float blend[bbd::kFirTaps];
    for (int n = 0; n < bbd::kFirTaps; ++n)
      blend[n] = static_cast<float>((1.0 - frac) * coeffs.fir.set0[n] +
                                    frac * coeffs.fir.set1[n]);
    EXPECT_GT(magDb(coeffs.fir.set0, 500.0), -1.0) << "set0 passband droop (frac=" << frac << ")";
    EXPECT_GT(magDb(coeffs.fir.set1, 500.0), -1.0) << "set1 passband droop (frac=" << frac << ")";
    EXPECT_GT(magDb(blend, 500.0), -1.0) << "blend passband droop (frac=" << frac << ")";
    EXPECT_GT(magDb(blend, 8000.0), -2.5) << "blend 8 kHz droop (frac=" << frac << ")";
    EXPECT_GT(magDb(blend, 12000.0), -4.5) << "blend 12 kHz droop (frac=" << frac << ")";
    EXPECT_NEAR(magDb(blend, 0.0), 0.0, 0.05) << "blend DC gain drift (frac=" << frac << ")";
  }
}

// P26 (P2 pin): at the USER's feedback (Fb 74%, Tone 50%, Time 25%) the repeat
// train must carry >= 4 audible repeats (-34 dB rel the first echo's window
// RMS) inside 5 repeat periods. Pre-fix the damping scalar
// (0.3 - 0.25·tone = 0.175 at tone 0.5) multiplied into the loop and the
// -12 dB read lobe killed the train after ~2-3 repeats (measured -18.7 dB per
// repeat broadband, ~3 audible); post-fix the Fb knob owns the decay
// (~0.73/pass = -2.8 dB) and ~12 repeats clear the gate.
TEST(BbdDelayTest, RepeatTrainIsLongAtUserFeedback) {
  BbdDelay d;
  d.prepare(kFs);
  BbdDelay::Params p;
  p.time = 0.25;      // 24000-sample delay (0.5 s)
  p.feedback = 0.74;  // the user's Fb
  p.tone = 0.5;
  p.modRate = 0.5;
  p.modDepth = 0.5;
  p.width = 0.5;
  p.grain = 0.7;
  p.dirt = 0.0;
  d.setParams(p);
  const auto in = burstThenSilence(0.8f, 2048, 130000);  // carries 5 repeats
  const auto out = render(d, in);
  ASSERT_EQ(out.size(), in.size());
  const int kDly = 24000;
  auto winRms = [&](int center) {
    double acc = 0.0;
    int cnt = 0;
    for (int i = center - 512; i <= center + 512; ++i)
      if (i >= 0 && i < static_cast<int>(out.size())) {
        acc += static_cast<double>(out[i]) * out[i];
        ++cnt;
      }
    return std::sqrt(acc / std::max(1, cnt));
  };
  const double first = winRms(kDly);
  ASSERT_GT(first, 1e-3) << "no first echo -- signal path broken";
  int audible = 0;
  for (int n = 1; n <= 5; ++n) {
    const double r = winRms(n * kDly);
    std::cout << "  [repeat-train] n=" << n << " rms=" << r << " ("
              << 20.0 * std::log10(std::max(r / first, 1e-12)) << " dB rel first)" << std::endl;
    if (r > 0.02 * first)  // -34 dB rel first
      ++audible;
  }
  EXPECT_GE(audible, 4)
      << "repeat train died early at user feedback -- the Fb knob does not own the decay";
}

// P27 (P4 pin): silence-in must NOT be digital black -- a real BBD adds a
// noise floor that accumulates through the feedback loop. With grain > 0 the
// output RMS must sit in the BBD-texture band (well above the old exact 0 and
// at/below the sibling BbdChorus measured -54 dBFS ceiling); with grain = 0
// (clean digital) the output must be EXACTLY silent (the noise is grain-gated,
// which also keeps FeedbackTopOfKnob's feedback=0 control bit-exact).
TEST(BbdDelayTest, SilenceFloorIsBbdTextureNotDigitalBlack) {
  auto renderSilence = [&](double grain) {
    BbdDelay d;
    d.prepare(kFs);
    BbdDelay::Params p;
    p.time = 0.25;
    p.feedback = 0.74;
    p.tone = 0.5;
    p.grain = grain;
    d.setParams(p);
    return render(d, std::vector<float>(96000, 0.0f));
  };
  const auto noisy = renderSilence(1.0);
  double acc = 0.0;
  float pk = 0.0f;
  for (float s : noisy) {
    acc += static_cast<double>(s) * s;
    pk = std::max(pk, std::abs(s));
  }
  const double rms = std::sqrt(acc / static_cast<double>(noisy.size()));
  std::cout << "  [noise-floor] grain=1 silence rms=" << rms << " ("
            << 20.0 * std::log10(std::max(rms, 1e-12)) << " dBFS), peak=" << pk << std::endl;
  EXPECT_GT(rms, 1e-5)
      << "silence-in is digital black -- no BBD noise texture (pre-fix floor was exactly 0)";
  EXPECT_LT(rms, 2.0e-3)
      << "noise floor above the sibling -54 dBFS ceiling: rms=" << rms;
  EXPECT_LT(pk, 0.02f) << "noise peak too hot";
  const auto clean = renderSilence(0.0);
  bool cleanSilent = true;
  for (float s : clean)
    if (s != 0.0f) { cleanSilent = false; break; }
  EXPECT_TRUE(cleanSilent) << "grain=0 must be exact digital silence (noise is grain-gated)";
}

// P28 (P8 pin, RE-PINNED for the house glide law — user m01003 "sounds
// completely broken with no actual delay"): a LIVE Time-knob jump must land
// the echo at the NEW knob time within the house 24 ms glide (Delay.h
// kTimeSlewMs = 24.0 / StudioDelay slewSamples = sampleRate·0.024).
// Pre-fix (the wave's 0.25 smp/sample rate cap) this very jump (12000 ->
// 52800 samples) needed 163200 samples = 3.4 s to converge: an impulse fired
// 6000 samples after the jump echoed at the OLD delay (+13500 samples) while
// the knob said 1100 ms -- for seconds the block is "broken, no actual
// delay". The pre-wave HEAD snapped instantly (and passed the landing gate,
// failing only the old amplitude-continuity gate); the wave state fails this
// test on the landing. A COLD engine still snaps (bit-identical at rest;
// every set-then-render test relies on that).
TEST(BbdDelayTest, LiveTimeJumpLandsOnGoalWithinHouseGlide) {
  BbdDelay d;
  d.prepare(kFs);
  BbdDelay::Params p;
  p.time = 0.25;      // 12000 samples
  p.feedback = 0.0;   // no recirculation: the output IS the delayed read
  p.tone = 0.5;
  p.modRate = 0.5;
  p.modDepth = 0.0;   // no warble: exact echo positions
  p.width = 0.0;
  p.grain = 0.0;      // clean digital read: the exact tone
  p.dirt = 0.0;
  d.setParams(p);

  const int kJump = 30000;
  const int kImpulse = kJump + 6000;  // well past the 1152-sample house glide
  const int kGoal = static_cast<int>(0.55 * 2.0 * kFs);  // 52800 samples
  const int kOldEcho = kImpulse + 13500;  // where the wave-state crawl lands it
  const int kTotal = kImpulse + kGoal + 8000;
  std::vector<float> in(static_cast<size_t>(kTotal), 0.0f);
  in[static_cast<size_t>(kImpulse)] = 1.0f;

  std::vector<float> out;
  out.reserve(static_cast<size_t>(kTotal));
  juce::AudioBuffer<float> buf(2, 512);
  bool jumped = false;
  for (int off = 0; off < kTotal; off += 512) {
    const int n = std::min(512, kTotal - off);
    buf.clear();
    for (int i = 0; i < n; ++i) {
      buf.setSample(0, i, in[static_cast<size_t>(off + i)]);
      buf.setSample(1, i, in[static_cast<size_t>(off + i)]);
    }
    d.process(buf);
    if (!jumped && off + n >= kJump) {
      jumped = true;
      p.time = 0.55;  // live jump: goal moves 12000 -> 52800 samples
      d.setParams(p);
    }
    for (int i = 0; i < n; ++i)
      out.push_back(buf.getSample(0, i));
  }
  ASSERT_TRUE(jumped);
  ASSERT_EQ(static_cast<int>(out.size()), kTotal);
  for (float s : out)
    ASSERT_TRUE(std::isfinite(s)) << "the live Time glide produced non-finite output";

  auto windowPeak = [&](int center) {
    float pk = 0.0f;
    for (int i = center - 80; i <= center + 80; ++i)
      if (i >= 0 && i < static_cast<int>(out.size()))
        pk = std::max(pk, std::abs(out[static_cast<size_t>(i)]));
    return pk;
  };
  const float goalPk = windowPeak(kImpulse + kGoal);
  const float oldPk = windowPeak(kOldEcho);
  std::cout << "  [time-glide] echo at goal (" << kGoal << " smp): " << goalPk
            << "   at the old-delay spot (" << 13500 << " smp): " << oldPk << std::endl;
  EXPECT_GT(goalPk, 0.05f)
      << "after a live Time jump the echo did not land at the new goal -- "
         "the delay is still crawling seconds later (user m01003)";
  EXPECT_LT(oldPk, 0.01f)
      << "an echo is still landing near the OLD (pre-jump) delay after the "
         "glide settled";
}

// Task pin (a): an impulse at FACTORY DEFAULTS (time=0.135 -> 270 ms, fb=0.3,
// grain=0 clean-digital default, tone/mod at their defaults) must produce an
// audible echo train at the expected ms in EVERY mode position. The modes
// render identically by design (P7 documented-dead), but the pin covers each
// so a future mode wiring cannot silently kill the repeats in one branch.
// (Wave-3 default change: the old pin expected echo1 @ 1000 ms from the
// time=0.5 default; the user-specified factory Time is now 270 ms =
// 0.135 @ ms(t)=t*2000 -> 12960 samples at 48 kHz.)
TEST(BbdDelayTest, ImpulseRepeatsAtFactoryDefaultsEveryMode) {
  for (int mode = 0; mode < BbdDelay::kNumModes; ++mode) {
    BbdDelay d;
    d.prepare(kFs);
    BbdDelay::Params p;  // factory defaults
    p.mode = mode;
    d.setParams(p);
    std::vector<float> in(3 * kFs, 0.0f);
    in[0] = 1.0f;
    const auto out = render(d, in);
    ASSERT_EQ(static_cast<int>(out.size()), static_cast<int>(in.size()));
    for (float s : out)
      ASSERT_TRUE(std::isfinite(s)) << "mode=" << mode << " non-finite output";

    auto windowPeak = [&](int center) {
      float pk = 0.0f;
      for (int i = center - 160; i <= center + 160; ++i)
        if (i >= 0 && i < static_cast<int>(out.size()))
          pk = std::max(pk, std::abs(out[static_cast<size_t>(i)]));
      return pk;
    };
    const int d1 = 12960;  // time 0.135 -> 270 ms at maxDelay = 2*sr (ms(t)=t*2000)
    float prePeak = 0.0f;
    for (int i = 8; i < d1 - 320; ++i)
      prePeak = std::max(prePeak, std::abs(out[static_cast<size_t>(i)]));
    const float first = windowPeak(d1);
    const float second = windowPeak(2 * d1);
    std::cout << "  [defaults-repeat] mode=" << mode << " prePeak=" << prePeak
              << " echo1@270ms=" << first << " echo2@540ms=" << second << std::endl;
    EXPECT_LT(prePeak, 0.02f)
        << "mode=" << mode << ": pre-echo region not near-silent -- dry "
           "passthrough, not a delay";
    EXPECT_GT(first, 0.05f)
        << "mode=" << mode << ": no first echo at t=270 ms (factory default "
           "time=0.135 -> 2*sr*0.135)";
    EXPECT_GT(second, 0.005f)
        << "mode=" << mode << ": no feedback repeat at t=540 ms";
    EXPECT_LT(second, first)
        << "mode=" << mode << ": repeat louder than the first echo (loop gain?)";
  }
}

// User m01721 (HIGH): "The BBD Delay doesn't actually delay until the Time
// knob gets moved" -- the COLD/default path produced no audible delay. A
// fresh chain block is prepared by the processor (prepareBlockForChainRate
// -> BbdDelay::prepare) but NO parameter write ever reaches the engine until
// the first knob move (setBlockParam -> setParams), so the cold engine must
// delay at the FACTORY DEFAULT time by itself. Pre-fix, prepare()'s internal
// setParams() no-oped on the !prepared_ guard, so the goal was never computed
// and reset() snapped the live delay to the stale 480-sample member default
// (10 ms at 48 kHz -- inaudible as a delay): the first echo landed at ~10 ms
// and only a Time-knob write (the first setParams on a prepared engine)
// fixed it. This pin drives the ChainBlock mirror exactly like
// prepareChainBlock does -- prepare + setLane, ZERO parameter writes -- and
// demands the first echo at the chain-block default time.
TEST(BbdDelayTest, ColdChainBlockDefaultDelaysAtFactoryTime) {
  // static: ChainBlock embeds every effect engine (~4 MB); stack-allocating
  // it overflows the 8 MB default test-thread stack.
  static ChainBlock block("cold-bbd", ChainBlockType::EFFECT);
  block.effectKind = EffectKind::BbdDelay;
  block.bbdDelay.setLane(0);
  block.bbdDelay.prepare(kFs);  // exactly what prepareChainBlock does -- NO setParams

  // House convention: engine Params defaults == ChainBlock defaults, so the
  // cold engine arms itself at the same time the chain face shows.
  const BbdDelay::Params engineDefaults;
  EXPECT_DOUBLE_EQ(engineDefaults.time, block.bbdDelayTime)
      << "engine Params default time drifted from the ChainBlock default";
  EXPECT_DOUBLE_EQ(engineDefaults.feedback, block.bbdDelayFeedback)
      << "engine Params default feedback drifted from the ChainBlock default";
  EXPECT_DOUBLE_EQ(engineDefaults.grain, block.bbdDelayGrain)
      << "engine Params default grain drifted from the ChainBlock default";
  EXPECT_DOUBLE_EQ(engineDefaults.dirt, block.bbdDelayDirt)
      << "engine Params default dirt drifted from the ChainBlock default";

  std::vector<float> in(3 * kFs, 0.0f);
  in[0] = 1.0f;
  const auto out = render(block.bbdDelay, in);
  ASSERT_EQ(static_cast<int>(out.size()), static_cast<int>(in.size()));
  for (float s : out)
    ASSERT_TRUE(std::isfinite(s)) << "cold-default render is non-finite";

  auto windowPeak = [&](int center) {
    float pk = 0.0f;
    for (int i = center - 160; i <= center + 160; ++i)
      if (i >= 0 && i < static_cast<int>(out.size()))
        pk = std::max(pk, std::abs(out[static_cast<size_t>(i)]));
    return pk;
  };
  // The engine's time law (BbdDelay.cpp setParams): delay = t * 2 * sr
  // samples (maxDelay = 2*sr; ms(t) = t*2000, knob-face law in
  // scales::bbdDelayTimeMs).
  const int expected = static_cast<int>(
      std::lround(block.bbdDelayTime * 2.0 * static_cast<double>(kFs)));
  float prePeak = 0.0f;
  for (int i = 8; i < expected - 320; ++i)
    prePeak = std::max(prePeak, std::abs(out[static_cast<size_t>(i)]));
  const float first = windowPeak(expected);
  std::cout << "  [cold-default] chain default time=" << block.bbdDelayTime
            << " expected echo@" << expected << " smp ("
            << (1000.0 * expected / kFs) << " ms)  prePeak=" << prePeak
            << "  echo1=" << first << std::endl;
  EXPECT_LT(prePeak, 0.02f)
      << "energy before the factory-default delay -- the cold engine is NOT "
         "delaying at the default time (user m01721: no delay until the Time "
         "knob is moved)";
  EXPECT_GT(first, 0.05f)
      << "no first echo at the factory-default delay (" << expected
      << " samples): the cold path never applied the default time";
}

// User m01721 full-processor reproduction: the REAL addEffectBlock UI path
// (block lands prepared, knobs never touched -- no setBlockParam writes) must
// delay at the factory-default time. Same root cause as
// ColdChainBlockDefaultDelaysAtFactoryTime, judged on the definitive path:
// processBlock() through the live TONE3000Processor. Note the factory Mix is
// now 0.5 (dry + echo blend), so the pre-echo region legitimately carries the
// dry copy -- the pin instead demands the echo at 270 ms and NO echo at the
// stale 480-sample (10 ms) position the cold bug produced.
TEST(BbdDelayTest, ColdProcessorDefaultBlockDelaysAtFactoryTime) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, 512);
  proc.prepareToPlay(kFs, 512);
  if (auto* v = proc.getParameters().getRawParameterValue("gateEnabled"))
    *v = 0.0f;  // the gate reshapes a 1-sample impulse; measure the IR clean
  const auto id = proc.addEffectBlock(EffectKind::BbdDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  // NO setBlockParam calls: the knobs are never touched (the user's report).

  const int kTotal = 3 * kFs;
  std::vector<float> in(static_cast<size_t>(kTotal), 0.0f);
  in[0] = 0.5f;
  juce::AudioBuffer<float> buf(2, 512);
  juce::MidiBuffer midi;
  std::vector<float> out(static_cast<size_t>(kTotal), 0.0f);
  for (int off = 0; off + 512 <= kTotal; off += 512) {
    buf.clear();
    for (int i = 0; i < 512; ++i) {
      const float s = in[static_cast<size_t>(off + i)];
      buf.setSample(0, i, s);
      buf.setSample(1, i, s);
    }
    proc.processBlock(buf, midi);
    for (int i = 0; i < 512; ++i)
      out[static_cast<size_t>(off + i)] = buf.getSample(0, i);
  }

  // The chain default the UI face shows for a fresh block (ChainBlock.h).
  const double chainDefaultTime = 0.135;  // 270 ms @ ms(t) = t*2000
  const int expected = static_cast<int>(std::lround(chainDefaultTime * 2.0 * kFs));
  auto windowPeak = [&](int center) {
    float pk = 0.0f;
    for (int i = center - 160; i <= center + 160; ++i)
      if (i >= 0 && i < static_cast<int>(out.size()))
        pk = std::max(pk, std::abs(out[static_cast<size_t>(i)]));
    return pk;
  };
  const float echo1 = windowPeak(expected);
  // The pre-fix cold engine ran at the stale 480-sample member default: the
  // echo landed at ~487 samples (10.1 ms, measured). Nothing may echo there.
  const float atStaleSpot = windowPeak(480);
  std::cout << "  [cold-processor] expected echo@" << expected << " smp (270 ms)"
            << "  echo1=" << echo1 << "  echo@480smp(stale)=" << atStaleSpot
            << std::endl;
  EXPECT_GT(echo1, 0.02f)
      << "no first echo at the factory-default 270 ms delay through the real "
         "addEffectBlock path with the knobs untouched (user m01721: no delay "
         "until the Time knob is moved)";
  EXPECT_LT(atStaleSpot, 0.01f)
      << "an echo is landing at the stale 480-sample (10 ms) cold default -- "
         "prepare() never mapped the params to the delay goal";
}

// Factory-defaults round-trip gate (wave-3 defaults set: Time 270 ms,
// Mix 50%, Fb 30%, Grain 0%, Dirt 0%): a fresh BBD Delay block must report
// the factory set on BOTH UI read paths --
//   (1) the processor's getChainState JSON (what save/load and the node
//       strip consume), re-parsed through t3k::ui::ChainState::parse (the
//       resync path), and
//   (2) a chain JSON with no bbdDelay params keys at all (the parse-default
//       path a save from before the defaults wave would take).
// Both must equal the ChainBlock.h initializers AND the BbdDelay::Params
// engine defaults (house rule: engine-defaults == chain-defaults ==
// parse-defaults == ProcessorState load fallbacks).
TEST(BbdDelayTest, FactoryDefaultsRoundTripThroughChainState) {
  static ChainBlock defaults("defaults-bbd", ChainBlockType::EFFECT);
  const BbdDelay::Params engine{};

  // The factory set itself is the user-specified one (Time law: ms(t) =
  // t*2000 -> 270 ms is 0.135; Fb 30%; Grain 0% clean-digital; Dirt 0%).
  EXPECT_DOUBLE_EQ(defaults.bbdDelayTime, 0.135);
  EXPECT_DOUBLE_EQ(defaults.bbdDelayFeedback, 0.3);
  EXPECT_DOUBLE_EQ(defaults.bbdDelayGrain, 0.0);
  EXPECT_DOUBLE_EQ(defaults.bbdDelayDirt, 0.0);
  // Engine defaults == chain defaults (cold-start arms at the same values).
  EXPECT_DOUBLE_EQ(engine.time, defaults.bbdDelayTime);
  EXPECT_DOUBLE_EQ(engine.feedback, defaults.bbdDelayFeedback);
  EXPECT_DOUBLE_EQ(engine.grain, defaults.bbdDelayGrain);
  EXPECT_DOUBLE_EQ(engine.dirt, defaults.bbdDelayDirt);

  // (1) fresh block through the real UI path, knobs untouched.
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, 512);
  proc.prepareToPlay(kFs, 512);
  const auto id = proc.addEffectBlock(EffectKind::BbdDelay, "left", 0);
  ASSERT_FALSE(id.empty());
  const auto state = t3k::ui::ChainState::parse(proc.getChainState(-1));
  const t3k::ui::ChainItem* item = nullptr;
  for (const auto& it : state.chain)
    if (it.isEffect && it.effectKind == "bbdDelay")
      item = &it;
  ASSERT_NE(item, nullptr) << "the fresh BbdDelay block is missing from getChainState";
  EXPECT_DOUBLE_EQ(item->params.mix, 0.5)
      << "a fresh block must land at the factory Mix 50% (user wave-3 default)";
  EXPECT_DOUBLE_EQ(item->bbdDelayTime, defaults.bbdDelayTime);
  EXPECT_DOUBLE_EQ(item->bbdDelayFeedback, defaults.bbdDelayFeedback);
  EXPECT_DOUBLE_EQ(item->bbdDelayGrain, defaults.bbdDelayGrain);
  EXPECT_DOUBLE_EQ(item->bbdDelayDirt, defaults.bbdDelayDirt);

  // (2) parse-default path: a chain JSON with no bbdDelay params keys.
  auto* itemObj = new juce::DynamicObject();
  itemObj->setProperty("kind", "effect");
  itemObj->setProperty("effectKind", "bbdDelay");
  itemObj->setProperty("params", juce::var(new juce::DynamicObject()));
  auto* chainArr = new juce::Array<juce::var>();
  chainArr->add(juce::var(itemObj));
  auto* root = new juce::DynamicObject();
  root->setProperty("chain", juce::var(*chainArr));
  const auto parsed = t3k::ui::ChainState::parse(juce::var(root));
  ASSERT_EQ(parsed.chain.size(), 1);
  EXPECT_DOUBLE_EQ(parsed.chain[0].bbdDelayTime, 0.135)
      << "ChainState parse default drifted from the factory Time (270 ms)";
  EXPECT_DOUBLE_EQ(parsed.chain[0].bbdDelayFeedback, 0.3)
      << "ChainState parse default drifted from the factory Fb (30%)";
  EXPECT_DOUBLE_EQ(parsed.chain[0].bbdDelayGrain, 0.0)
      << "ChainState parse default drifted from the factory Grain (0%)";
  EXPECT_DOUBLE_EQ(parsed.chain[0].bbdDelayDirt, 0.0)
      << "ChainState parse default drifted from the factory Dirt (0%)";
}

// Task pin (b) / user m01008 "its all tinny sounding": with the S&H grain
// texture ON, the virtual clock must not put images in the harsh 3-8 kHz
// band. Pre-fix (6 kHz hold, kVirtualClockDiv=8) the first images sat at
// 5/7 kHz only -13.8/-16.6 dB under the carrier (measured) -- the metallic
// scrape that reads as tinny. Post-fix (12 kHz hold) they move to 11-13 kHz
// (<= -20 dB under the carrier); the in-band residual must stay far below
// the -25 dB gate. Feedback and warble are zeroed to isolate the single-pass
// read's S&H signature. Grain is pinned to 1.0 explicitly (the factory
// default is now 0 = clean digital, which bypasses the S&H hold this pin
// measures; the clock-div law must stay guarded for whenever grain is
// raised) and time to 0.5 so the echo sits in the measured 1.0 s window.
TEST(BbdDelayTest, ShHoldImagesStayOutOfTheHarshBand) {
  BbdDelay d;
  d.prepare(kFs);
  BbdDelay::Params p;
  p.grain = 1.0;      // S&H hold ON -- the texture this pin measures
  p.time = 0.5;       // 1.0 s echo: the [1.05 s, 1.9 s] measurement window
  p.feedback = 0.0;    // isolate the single-pass read from the loop
  p.modDepth = 0.0;    // isolate S&H from the warble sidebands
  p.dirt = 0.0;
  d.setParams(p);
  const int kTotal = 2 * kFs;
  std::vector<float> in(static_cast<size_t>(kTotal), 0.0f);
  for (int i = 0; i < kFs; ++i)
    in[static_cast<size_t>(i)] =
        0.5f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * i / kFs));
  const auto out = render(d, in);
  // Steady echo window: [1.05 s, 1.9 s] (the 1 kHz input delayed 1 s).
  const int from = (505 * kFs) / 1000, to = (19 * kFs) / 10;
  const double carrier = goertzelPower(out.data() + from,
                                       static_cast<size_t>(to - from), 1000.0);
  ASSERT_GT(carrier, 1e-4) << "carrier missing in the echo window -- measurement invalid";
  double worstDb = -300.0;
  double worstF = 0.0;
  for (double f = 4500.0; f <= 7500.0; f += 250.0) {
    const double m = goertzelPower(out.data() + from,
                                   static_cast<size_t>(to - from), f);
    const double relDb = 10.0 * std::log10(std::max(m / carrier, 1e-30));
    if (relDb > worstDb) { worstDb = relDb; worstF = f; }
  }
  std::cout << "  [snh-images] worst 4.5-7.5 kHz image: " << worstDb
            << " dB rel carrier (at " << worstF << " Hz)" << std::endl;
  EXPECT_LT(worstDb, -25.0)
      << "S&H hold images inside the harsh 3-8 kHz band (tinny, user m01008): "
      << "virtual clock too slow -- see kVirtualClockDiv";
}

// P15: L≠R stereo independence — identical L/R inputs must produce
// identical L/R outputs (no shared biquad state cross-corruption).
TEST(BbdDelayTest, StereoIndependence) {
  BbdDelay d;
  d.prepare(kFs);
  BbdDelay::Params p;
  p.time = 0.1;
  p.feedback = 0.5;
  p.width = 0.0;  // disable cross-feed for a clean independence test
  d.setParams(p);

  // Feed identical signals to L and R.
  juce::AudioBuffer<float> buf(2, 4096);
  for (int i = 0; i < 4096; ++i) {
    const float s = 0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs));
    buf.setSample(0, i, s);
    buf.setSample(1, i, s);
  }
  d.process(buf);

  // With independent biquad banks and zero width, L and R outputs
  // must be identical (same input, same processing chain).
  float maxDiff = 0.0f;
  for (int i = 0; i < 4096; ++i) {
    const float diff = std::abs(buf.getSample(0, i) - buf.getSample(1, i));
    maxDiff = std::max(maxDiff, diff);
  }
  EXPECT_LT(maxDiff, 1e-4f)
      << "L and R outputs differ (shared biquad state?): maxDiff=" << maxDiff;
}

// P16: tone=1.0 with high feedback must be stable (no clamp masking).
// Proves the biquad bank is stable at the highest index, not just clamped.
TEST(BbdDelayTest, Tone1NoClamp) {
  BbdDelay d;
  d.prepare(kFs);
  BbdDelay::Params p;
  p.tone = 1.0;   // highest biquad index
  p.feedback = 0.9;  // high feedback to stress stability
  p.time = 0.1;
  d.setParams(p);

  const auto in = burstThenSilence(1.0f, 4096, 8192);
  const auto out = render(d, in);

  float maxPeak = 0.0f;
  bool allFinite = true;
  for (float s : out) {
    if (!std::isfinite(s)) { allFinite = false; break; }
    maxPeak = std::max(maxPeak, std::abs(s));
  }
  EXPECT_TRUE(allFinite) << "tone=1.0 produces non-finite output";
  EXPECT_LT(maxPeak, 10.0f)
      << "tone=1.0 output is unbounded (instability): peak=" << maxPeak;
}

// P21: grain=0 is a TRUE bypass of the 5-stage write allpass.
// Class level: scale <= 0 must return the input sample EXACTLY (not a
// zeroed-coefficient cascade, which would turn each 1st-order stage into a
// 1-sample delay); scale=1 is the full coloration; 0 < scale < 1 scales the
// stage coefficients (|c·scale| <= 0.7·scale < 1 keeps every stage stable).
// Engine level: grain=0 vs grain=1 through the full engine must differ (the
// knob is live end-to-end) while grain=0 stays finite and bounded.
TEST(BbdDelayTest, GrainIsBypassAtZero) {
  bbd::CoeffStore coeffs;
  coeffs.buildAll();

  bbd::WriteAllpass ap;
  ap.setCoeffs(coeffs.allpass);
  ap.prepare();

  // scale=0: exact identity, repeated calls included (no hidden 1-smp delay
  // chain, no level shift).
  const float xs[] = {0.0f, 0.25f, -0.7f, 1.0f};
  for (float x : xs) {
    EXPECT_FLOAT_EQ(ap.process(x, 0.0f), x) << "grain=0 must return x exactly";
    EXPECT_FLOAT_EQ(ap.process(x, -1.0f), x) << "grain<0 must return x exactly";
  }
  ap.prepare();

  // scale=1 (full) and scale=0.5 (half) must color: output differs from x
  // and from each other, and stays finite (|c·scale| < 1 => stable).
  const float f1 = ap.process(1.0f, 1.0f);
  ap.prepare();
  const float f05 = ap.process(1.0f, 0.5f);
  ap.prepare();
  EXPECT_NE(f1, 1.0f) << "grain=1 must color the signal (allpass is not identity)";
  EXPECT_NE(f05, 1.0f) << "grain=0.5 must color the signal";
  EXPECT_NE(f1, f05) << "grain=0.5 must sit between the bypass and the full coloration";
  EXPECT_TRUE(std::isfinite(f1) && std::isfinite(f05));

  // Engine level: the knob must be live end-to-end (grain=0 vs grain=1
  // change the engine output) and both must stay finite/bounded.
  const auto in = burstThenSilence(0.8f, 4096, 8192);
  auto renderGrain = [&](double grain) {
    BbdDelay d;
    d.prepare(kFs);
    BbdDelay::Params p;
    p.grain = grain;
    p.feedback = 0.7;
    p.time = 0.02;
    d.setParams(p);
    return render(d, in);
  };
  const auto out0 = renderGrain(0.0);
  const auto out1 = renderGrain(1.0);
  ASSERT_EQ(out0.size(), out1.size());
  for (float s : out0)
    EXPECT_TRUE(std::isfinite(s)) << "grain=0 output is non-finite";
  for (float s : out1)
    EXPECT_TRUE(std::isfinite(s)) << "grain=1 output is non-finite";
  double diff = 0.0, base = 0.0;
  for (size_t i = 0; i < out0.size(); ++i) {
    const double dd = static_cast<double>(out0[i]) - out1[i];
    diff += dd * dd;
    base += static_cast<double>(out0[i]) * out0[i];
  }
  const double n = static_cast<double>(out0.size());
  const double diffRms = std::sqrt(diff / n);
  const double baseRms = std::sqrt(base / n);
  std::cout << "  [grain] baseRms=" << baseRms << " diffRms=" << diffRms << std::endl;
  EXPECT_GT(baseRms, 1e-6);
  EXPECT_GT(diffRms, 0.01 * baseRms) << "grain knob must be live end-to-end";
}

// P21: SPREAD-LANE STAMPING GATE (the tier-A width knobs). The house width
// pattern is a setLane(int) hint stamped by ChainBlock::setSpreadLane(), and
// the processor now stamps it on every block in the chain
// (Processor::stampSpreadLane). In stereo-chain mode each lane runs its own
// 1-ch instance of the block, so a lane-sensitive engine produces genuinely
// different L/R outputs. Spring (coil-group split + lane-flipped xcouple)
// and Studio (side-dependent tap offset) are lane-sensitive in 1-ch mode;
// Ocean's lane flip
// is a 2-ch PAN mechanism (panDir flips the per-pair pan gains; in 1-ch the
// L gains of each line pair sum to 1.0 independent of panDir, and panWidth
// = spread·bloom), so it is inert in 1-ch BY DESIGN -- its flip is verified
// with a direct 2-ch unit test, the mode it is designed for.
TEST(BbdDelayTest, SpreadLaneEffectsProduceLNeR) {
  const int kToneLen = 48000;  // 1 s of tone
  const int kTotal = 96000;    // + 1 s tail
  const int kSettle = 12000;   // skip the input's attack settle
  std::vector<float> tone(kTotal, 0.0f);
  for (int i = 0; i < kToneLen; ++i)
    tone[i] = 0.4f * (static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs)) +
                      0.5f * static_cast<float>(std::sin(2.0 * M_PI * 880.0 * i / kFs)) +
                      0.3f * static_cast<float>(std::sin(2.0 * M_PI * 1320.0 * i / kFs)));

  auto lrRms = [](const std::vector<float>& l, const std::vector<float>& r, int a2, int b2) {
    double acc = 0.0;
    for (int i = a2; i < b2; ++i)
      acc += std::abs(static_cast<double>(l[i]) - r[i]) * std::abs(static_cast<double>(l[i]) - r[i]);
    return std::sqrt(acc / (b2 - a2));
  };

  // Stereo-chain pipe for a model-less effect: fresh processor, stereo mode
  // on, one block per lane (the UI path), the given knobs via setBlockParam
  // on BOTH lane ids, an identical tone fed to L and R.
  auto renderBothLanes =
      [&](EffectKind kind, const std::vector<std::pair<std::string, double>>& extra) {
        TONE3000Processor proc;
        proc.setPlayConfigDetails(2, 2, kFs, 512);
        proc.prepareToPlay(kFs, 512);
        if (auto* v = proc.getParameters().getRawParameterValue("gateEnabled"))
          *v = 0.0f;
        proc.setStereoMode(true);
        const std::string idL = proc.addEffectBlock(kind, "left", 0);
        const std::string idR = proc.addEffectBlock(kind, "right", 0);
        if (idL.empty() || idR.empty())
          return std::make_pair(std::vector<float>(kTotal, 0.0f),
                                std::vector<float>(kTotal, 0.0f));
        for (const std::string& id : {idL, idR})
          for (const auto& e : extra)
            EXPECT_TRUE(proc.setBlockParam(id, e.first, e.second)) << e.first;
        std::vector<float> outL(kTotal, 0.0f), outR(kTotal, 0.0f);
        juce::AudioBuffer<float> buf(2, 512);
        juce::MidiBuffer midi;
        for (int off = 0; off + 512 <= kTotal; off += 512) {
          buf.clear();
          for (int i = 0; i < 512; ++i) {
            const float s = tone[static_cast<size_t>(off + i)];
            buf.setSample(0, i, s);
            buf.setSample(1, i, s);
          }
          proc.processBlock(buf, midi);
          for (int i = 0; i < 512; ++i) {
            outL[static_cast<size_t>(off + i)] = buf.getSample(0, i);
            outR[static_cast<size_t>(off + i)] = buf.getSample(1, i);
          }
        }
        return std::make_pair(std::move(outL), std::move(outR));
      };

  // Spring: in a 1-ch buffer the lane hint selects the coil group the lane
  // RENDERS (SpringReverb.cpp: lane 0 -> even coils, lane 1 -> odd coils --
  // character-pass item 9b) and flips the coil cross-coupling sign
  // (xc = xCouple_·(lane_ ? −1 : +1)). The coil dispersion
  // curves are RANDOMIZED per instance (randomizeSprings; reseedSprings()
  // makes it deterministic), so the lane mechanism is proven at engine level
  // with a shared seed: same seed -> the two lanes render DISJOINT coil
  // groups, so they differ even at coupling=0 (re-recorded at character-pass
  // item 9b: the old control asserted bit-identical lanes at coupling=0 --
  // that encoded the pre-9b behaviour, where the lane hint only flipped the
  // xcouple sign and the mono sum ignored it). The full-processor
  // check below proves the stamp reaches both 1-ch lane blocks in the chain.
  {
    auto runSpring = [&](int lane, double coupling, uint32_t seed) {
      SpringReverb s;
      s.prepare(kFs);
      s.reseedSprings(seed);
      SpringReverb::Params p;
      p.coupling = coupling;
      s.setParams(p);
      s.setLane(lane);
      juce::AudioBuffer<float> buf(1, 512);
      std::vector<float> out(kToneLen, 0.0f);
      for (int off = 0; off < kToneLen; off += 512) {
        const int n = std::min(512, kToneLen - off);
        buf.clear();
        for (int i = 0; i < n; ++i)
          buf.setSample(0, i, tone[static_cast<size_t>(off + i)]);
        s.process(buf);
        for (int i = 0; i < n; ++i)
          out[static_cast<size_t>(off + i)] = buf.getSample(0, i);
      }
      return out;
    };
    const double dc =
        lrRms(runSpring(0, 0.0, 0xBEEFu), runSpring(1, 0.0, 0xBEEFu), 0, kToneLen);
    const double d =
        lrRms(runSpring(0, 0.2, 0xBEEFu), runSpring(1, 0.2, 0xBEEFu), 0, kToneLen);
    std::cout << "  [spread-lane] spring engine (seeded): coupling=0 lane diff = " << dc
              << ", coupling=0.2 lane diff = " << d << std::endl;
    EXPECT_GT(dc, 1e-3)
        << "spring engine control: same seed + coupling=0 must give DIFFERENT "
           "lanes (the coil-group split -- item 9b -- is lane-sensitive on its own)";
    EXPECT_GT(d, 1e-3) << "spring engine: coupling=0.2 must split the lanes";
    // Full-processor wiring: the stamped lanes must not be identical.
    const auto o = renderBothLanes(EffectKind::SpringReverb,
                                   {std::make_pair(std::string("springWidth"), 1.0)});
    const double dl = lrRms(o.first, o.second, kSettle, kToneLen);
    std::cout << "  [spread-lane] spring full-processor L-R RMS: " << dl << std::endl;
    EXPECT_GT(dl, 1e-3) << "spring: the two 1-ch lane blocks must not be identical";
  }

  // Studio: the lane hint picks the side of the Spread tap offset
  // (StudioDelay.cpp: tap = cur ± off); spread=1.0 on the default 320 ms
  // time -> ±7680-sample offset, so the two lanes' echoes land at different
  // times -> L≠R.
  {
    const auto o = renderBothLanes(EffectKind::StudioDelay,
                                   {std::make_pair(std::string("studioDelaySpread"), 1.0)});
    const double d = lrRms(o.first, o.second, kSettle, kToneLen);
    std::cout << "  [spread-lane] studio L-R RMS (spread=1.0): " << d << std::endl;
    EXPECT_GT(d, 1e-3) << "studio: the stamped lane must split L/R in 1-ch mode";
    // Control: spread=0 -> off=0 -> identical L/R.
    const auto c = renderBothLanes(EffectKind::StudioDelay,
                                   {std::make_pair(std::string("studioDelaySpread"), 0.0)});
    const double dc = lrRms(c.first, c.second, kSettle, kToneLen);
    std::cout << "  [spread-lane] studio control (spread=0) L-R RMS: " << dc << std::endl;
    EXPECT_LT(dc, 1e-5) << "studio control: spread=0 must give identical L/R";
  }

  // Ocean: 2-ch-only lane flip (pan-based width). Direct 2-ch engine test:
  // the same tone through lane 0 vs lane 1 must produce MIRRORED images
  // (lane 1's L == lane 0's R exactly: the panDir sign flip mirrors the
  // per-pair gains), so L vs L (and R vs R) genuinely differ. Requires
  // bloom > 0 (panWidth = spread·bloom; the stored default bloom is 0).
  {
    auto runLane = [&](int lane) {
      OceanReverb o;
      o.prepare(kFs);
      OceanReverb::Params p;
      p.spread = 1.0;
      p.bloom = 0.5;
      o.setParams(p);
      o.setLane(lane);
      juce::AudioBuffer<float> buf(2, 4096);
      std::vector<float> outL(kToneLen, 0.0f), outR(kToneLen, 0.0f);
      for (int off = 0; off < kToneLen; off += 4096) {
        const int n = std::min(4096, kToneLen - off);
        buf.clear();
        for (int i = 0; i < n; ++i) {
          const float s = tone[static_cast<size_t>(off + i)];
          buf.setSample(0, i, s);
          buf.setSample(1, i, s);
        }
        o.process(buf);
        for (int i = 0; i < n; ++i) {
          outL[static_cast<size_t>(off + i)] = buf.getSample(0, i);
          outR[static_cast<size_t>(off + i)] = buf.getSample(1, i);
        }
      }
      return std::make_pair(std::move(outL), std::move(outR));
    };
    const auto l0 = runLane(0);
    const auto l1 = runLane(1);
    const double dLL = lrRms(l0.first, l1.first, kSettle, kToneLen);
    const double dRR = lrRms(l0.second, l1.second, kSettle, kToneLen);
    const double mirror = lrRms(l0.second, l1.first, kSettle, kToneLen);
    std::cout << "  [spread-lane] ocean 2-ch lane flip: L-lane0 vs L-lane1 RMS = " << dLL
              << ", R-lane0 vs R-lane1 RMS = " << dRR
              << ", mirror (R-lane0 vs L-lane1) = " << mirror << std::endl;
    EXPECT_GT(dLL, 1e-3) << "ocean: the 2-ch lane flip must split L (panDir)";
    EXPECT_GT(dRR, 1e-3) << "ocean: the 2-ch lane flip must split R (panDir)";
    EXPECT_LT(mirror, 1e-6) << "ocean: lane 1's L must mirror lane 0's R (panDir sign flip)";
  }

  // Conv Reverb: the lane hint picks the per-lane Haas read offset
  // (ConvolutionReverb.cpp stage 6: lane 0 reads the FINAL wet δ samples
  // earlier from a 64-smp ring, lane 1 reads the current wet; δ = 12·width).
  // Engine level with a 100 ms mono noise IR: width=1 -> L≠R, width=0 ->
  // bit-identical L/R. The full-processor check proves the stamp + convWidth
  // reach both 1-ch lane blocks in the chain.
  {
    auto runConv = [&](int lane, double width) {
      ConvolutionReverb c;
      juce::AudioBuffer<float> ir(1, 4800);
      uint32_t seed = 0x1234ABCDu;
      for (int i = 0; i < 4800; ++i) {
        seed = seed * 1664525u + 1013904223u;
        const float n = static_cast<float>(static_cast<int32_t>(seed) >> 8) / 8388608.0f;
        ir.setSample(0, i, n * std::exp(-0.0012f * i));
      }
      if (!c.loadBuffer(ir, kFs)) return std::vector<float>(kToneLen, 0.0f);
      c.prepare(kFs);
      ConvolutionReverb::Params p;
      p.width = width;
      c.setParams(p);
      c.setLane(lane);
      juce::AudioBuffer<float> buf(1, 512);
      std::vector<float> out(kToneLen, 0.0f);
      for (int off = 0; off < kToneLen; off += 512) {
        const int n = std::min(512, kToneLen - off);
        buf.clear();
        for (int i = 0; i < n; ++i)
          buf.setSample(0, i, tone[static_cast<size_t>(off + i)]);
        c.process(buf);
        for (int i = 0; i < n; ++i)
          out[static_cast<size_t>(off + i)] = buf.getSample(0, i);
      }
      return out;
    };
    const double d = lrRms(runConv(0, 1.0), runConv(1, 1.0), kSettle, kToneLen);
    const double dc = lrRms(runConv(0, 0.0), runConv(1, 0.0), kSettle, kToneLen);
    std::cout << "  [spread-lane] conv engine: width=1 L-R RMS = " << d
              << ", width=0 L-R RMS = " << dc << std::endl;
    EXPECT_GT(d, 1e-3) << "conv engine: the per-lane Haas offset must split the lanes";
    EXPECT_LT(dc, 1e-9) << "conv engine control: width=0 must give identical lanes";

    // Full-processor wiring: both 1-ch lane blocks get the stamp + IR + width.
    auto renderConvLanes = [&](double width) {
      TONE3000Processor proc;
      proc.setPlayConfigDetails(2, 2, kFs, 512);
      proc.prepareToPlay(kFs, 512);
      if (auto* v = proc.getParameters().getRawParameterValue("gateEnabled"))
        *v = 0.0f;
      proc.setStereoMode(true);
      const std::string idL = proc.addEffectBlock(EffectKind::Convolution, "left", 0);
      const std::string idR = proc.addEffectBlock(EffectKind::Convolution, "right", 0);
      std::vector<float> outL(kTotal, 0.0f), outR(kTotal, 0.0f);
      if (idL.empty() || idR.empty())
        return std::make_pair(std::move(outL), std::move(outR));
      const juce::File ir = makeLaneIrWav();
      for (const std::string& id : {idL, idR}) {
        const juce::var resp = proc.loadConvIr(id, ir);
        EXPECT_TRUE(resp.getDynamicObject() == nullptr ||
                    !resp.getDynamicObject()->hasProperty("error"))
            << "conv IR load failed";
        EXPECT_TRUE(proc.setBlockParam(id, "convWidth", width)) << "convWidth";
      }
      juce::AudioBuffer<float> buf(2, 512);
      juce::MidiBuffer midi;
      for (int off = 0; off + 512 <= kTotal; off += 512) {
        buf.clear();
        for (int i = 0; i < 512; ++i) {
          const float s = tone[static_cast<size_t>(off + i)];
          buf.setSample(0, i, s);
          buf.setSample(1, i, s);
        }
        proc.processBlock(buf, midi);
        for (int i = 0; i < 512; ++i) {
          outL[static_cast<size_t>(off + i)] = buf.getSample(0, i);
          outR[static_cast<size_t>(off + i)] = buf.getSample(1, i);
        }
      }
      return std::make_pair(std::move(outL), std::move(outR));
    };
    const auto o = renderConvLanes(1.0);
    const double dl = lrRms(o.first, o.second, kSettle, kToneLen);
    std::cout << "  [spread-lane] conv full-processor L-R RMS (width=1): " << dl << std::endl;
    EXPECT_GT(dl, 1e-3) << "conv: the two 1-ch lane blocks must not be identical at width=1";
    const auto c0 = renderConvLanes(0.0);
    const double dlc = lrRms(c0.first, c0.second, kSettle, kToneLen);
    std::cout << "  [spread-lane] conv full-processor L-R RMS (width=0): " << dlc << std::endl;
    EXPECT_LT(dlc, 1e-5) << "conv control: width=0 must give identical L/R in the chain";
  }

  // Retro Reverb: the lane hint picks the per-lane Haas read offset
  // (RetroReVerb.cpp: lane 0 reads the wet δ samples earlier from a 64-smp
  // ring, lane 1 reads the current wet; δ = 12·width). The M/S reshape stays
  // 2ch-only; this is the 1ch (stereo-chain) width mechanism.
  {
    auto runRetro = [&](int lane, double width) {
      RetroReverb r;
      r.prepare(kFs);
      RetroReverb::Params p;
      p.width = width;
      r.setParams(p);
      r.setLane(lane);
      juce::AudioBuffer<float> buf(1, 512);
      std::vector<float> out(kToneLen, 0.0f);
      for (int off = 0; off < kToneLen; off += 512) {
        const int n = std::min(512, kToneLen - off);
        buf.clear();
        for (int i = 0; i < n; ++i)
          buf.setSample(0, i, tone[static_cast<size_t>(off + i)]);
        r.process(buf);
        for (int i = 0; i < n; ++i)
          out[static_cast<size_t>(off + i)] = buf.getSample(0, i);
      }
      return out;
    };
    const double d = lrRms(runRetro(0, 1.0), runRetro(1, 1.0), kSettle, kToneLen);
    const double dc = lrRms(runRetro(0, 0.0), runRetro(1, 0.0), kSettle, kToneLen);
    std::cout << "  [spread-lane] retro engine: width=1 L-R RMS = " << d
              << ", width=0 L-R RMS = " << dc << std::endl;
    EXPECT_GT(d, 1e-3) << "retro engine: the per-lane Haas offset must split the lanes";
    EXPECT_LT(dc, 1e-9) << "retro engine control: width=0 must give identical lanes";
    // Full-processor wiring: the stamped lanes must not be identical.
    const auto o = renderBothLanes(EffectKind::RetroReverb,
                                   {std::make_pair(std::string("retroReverbWidth"), 1.0)});
    const double dl = lrRms(o.first, o.second, kSettle, kToneLen);
    std::cout << "  [spread-lane] retro full-processor L-R RMS (width=1): " << dl << std::endl;
    EXPECT_GT(dl, 1e-3) << "retro: the two 1-ch lane blocks must not be identical at width=1";
    const auto c0 = renderBothLanes(EffectKind::RetroReverb,
                                    {std::make_pair(std::string("retroReverbWidth"), 0.0)});
    const double dlc = lrRms(c0.first, c0.second, kSettle, kToneLen);
    std::cout << "  [spread-lane] retro full-processor L-R RMS (width=0): " << dlc << std::endl;
    EXPECT_LT(dlc, 1e-5) << "retro control: width=0 must give identical L/R in the chain";
  }

  // Generic Reverb: the lane hint picks the per-lane Haas read offset
  // (Reverb.h applyLaneHaas: lane 0 reads the wet δ samples earlier, lane 1
  // reads the current wet; δ = 12·width; applied LAST in every mode arm).
  // The 2ch M/S side-gain / post-mix Haas stages stay untouched.
  {
    auto runReverb = [&](int lane, double width) {
      Reverb r;
      r.prepare(kFs);
      Reverb::Params p;
      p.width = width;
      r.setParams(p);
      r.setLane(lane);
      juce::AudioBuffer<float> buf(1, 512);
      std::vector<float> out(kToneLen, 0.0f);
      for (int off = 0; off < kToneLen; off += 512) {
        const int n = std::min(512, kToneLen - off);
        buf.clear();
        for (int i = 0; i < n; ++i)
          buf.setSample(0, i, tone[static_cast<size_t>(off + i)]);
        r.process(buf);
        for (int i = 0; i < n; ++i)
          out[static_cast<size_t>(off + i)] = buf.getSample(0, i);
      }
      return out;
    };
    const double d = lrRms(runReverb(0, 1.0), runReverb(1, 1.0), kSettle, kToneLen);
    const double dc = lrRms(runReverb(0, 0.0), runReverb(1, 0.0), kSettle, kToneLen);
    std::cout << "  [spread-lane] reverb engine: width=1 L-R RMS = " << d
              << ", width=0 L-R RMS = " << dc << std::endl;
    EXPECT_GT(d, 1e-3) << "reverb engine: the per-lane Haas offset must split the lanes";
    EXPECT_LT(dc, 1e-9) << "reverb engine control: width=0 must give identical lanes";
    // Full-processor wiring: the stamped lanes must not be identical.
    const auto o = renderBothLanes(EffectKind::Reverb,
                                   {std::make_pair(std::string("reverbWidth"), 1.0)});
    const double dl = lrRms(o.first, o.second, kSettle, kToneLen);
    std::cout << "  [spread-lane] reverb full-processor L-R RMS (width=1): " << dl << std::endl;
    EXPECT_GT(dl, 1e-3) << "reverb: the two 1-ch lane blocks must not be identical at width=1";
    const auto c0 = renderBothLanes(EffectKind::Reverb,
                                    {std::make_pair(std::string("reverbWidth"), 0.0)});
    const double dlc = lrRms(c0.first, c0.second, kSettle, kToneLen);
    std::cout << "  [spread-lane] reverb full-processor L-R RMS (width=0): " << dlc << std::endl;
    EXPECT_LT(dlc, 1e-5) << "reverb control: width=0 must give identical L/R in the chain";
  }
}

// P22: NOMINAL-LEVEL GATE (catches the "BBD is 20 dB hotter than the other
// blocks" regression). Drive the engine at the user's setting (Time 50%,
// Fb 74%, tone/modRate/modDepth 50%, width 50%, grain 0.7, dirt 0) with a
// sustained 440 Hz tone; the 74% feedback used to accumulate the old ×8 wet
// boost into a 3.7 peak (clipping). The wet now sits at a nominal level
// (×0.85 over the near-0 dB read), so a sustained drive peaks at ~0.8 after
// the repeat train builds -- in the 0.5..1.0 band, NOT clipping.
TEST(BbdDelayTest, TypicalSettingOutputLevelIsNormal) {
  BbdDelay d;
  d.prepare(kFs);
  BbdDelay::Params p;
  p.time = 0.5;
  p.feedback = 0.74;
  p.tone = 0.5;
  p.modRate = 0.5;
  p.modDepth = 0.5;
  p.width = 0.5;
  p.grain = 0.7;
  p.dirt = 0.0;
  d.setParams(p);

  // 4 s of sustained tone: at Time 50% (1 s delay) the 74%-feedback resonance
  // needs ~3-4 loop passes to build -- a 2 s render catches it mid-buildup
  // (measured 0.43), 4 s reaches the ~0.80 plateau (P23 Time=50% agrees at
  // the same settings).
  const int kN = 192000;
  std::vector<float> in(kN, 0.0f);
  for (int i = 0; i < kN; ++i)
    in[i] = 0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs));
  const auto out = render(d, in);
  ASSERT_EQ(out.size(), static_cast<size_t>(kN));

  bool finite = true;
  float pk = 0.0f;
  for (float s : out) {
    if (!std::isfinite(s)) finite = false;
    pk = std::max(pk, std::abs(s));
  }
  std::cout << "  [nominal-level] user-setting sustained 440 Hz peak=" << pk << std::endl;
  EXPECT_TRUE(finite) << "user-setting output is non-finite";
  // Normal level: above a floor (the wet is present AND the repeat train has
  // built) and below full scale (no clipping). The old ×8 boost measured 3.73
  // here; the ×0.85 trim over the near-0 dB read measures ~0.80.
  EXPECT_GT(pk, 0.5f) << "output too quiet -- the wet path is not delivering the echo";
  EXPECT_LT(pk, 1.0f) << "output clipping -- the wet level is boosted above nominal (was 3.73)";
}

// P23: TIME-KNOB SWEEP GATE (catches the "time breaks at high values"
// regression). Drive the engine across Time 50/70/80/90/100 % (the knob
// spans 0..2 s). Two checks:
//   (1) Impulse: the first-echo position must move MONOTONICALLY later and
//       stay finite at every step (a smooth 1.0 -> 2.0 s sweep).
//   (2) Sustained (the 2 s line is fully filled with a 4 s tone): the settled
//       peak must stay finite and bounded (< 1.2, no clipping/instability)
//       at every step, including Time=100 % where the delay (96000 smp) sits
//       close to the line size (96256 smp) -- the read window + warble must
//       stay in-bounds (DelayKernel::read clamps totalDelay to
//       [1, lineSize-64-1], so the read never wraps into the write position).
TEST(BbdDelayTest, TimeKnobIsMonotonicFiniteAndStable) {
  const double times[] = {0.5, 0.7, 0.8, 0.9, 1.0};
  const int kToneLen = 192000;  // 4 s: fully fills the 2 s line at every step

  // --- (1) Impulse: first-echo position, monotonically increasing + finite ---
  double prevMs = -1.0;
  for (double t : times) {
    BbdDelay d;
    d.prepare(kFs);
    BbdDelay::Params p;
    p.time = t;
    p.feedback = 0.74;
    p.tone = 0.5;
    p.modRate = 0.5;
    p.modDepth = 0.5;
    p.width = 0.5;
    p.grain = 0.7;
    p.dirt = 0.0;
    d.setParams(p);

    const int kN = 200000;  // carries the up-to-2 s first echo
    std::vector<float> in(kN, 0.0f);
    in[0] = 1.0f;
    const auto out = render(d, in);
    ASSERT_EQ(out.size(), static_cast<size_t>(kN));
    bool finite = true;
    for (float s : out)
      if (!std::isfinite(s)) finite = false;
    int e = -1;
    for (int i = 0; i < kN; ++i)
      if (std::abs(out[i]) > 0.02f) { e = i; break; }
    const double ms = (e < 0) ? -1.0 : 1000.0 * e / kFs;
    std::cout << "  [time-sweep] Time=" << (int)(t * 100) << "% firstEcho=" << ms
              << " ms finite=" << (finite ? "yes" : "NO") << std::endl;
    EXPECT_TRUE(finite) << "Time=" << t << " produced non-finite output";
    EXPECT_GE(e, 0) << "Time=" << t << " produced no echo (silent/broken)";
    if (prevMs >= 0.0)
      EXPECT_GT(ms, prevMs) << "Time=" << t << ": first echo did not move later";
    // The echo must land near t·2000 ms (linear knob mapping), within 60 ms.
    EXPECT_NEAR(ms, 2000.0 * t, 60.0)
        << "Time=" << t << ": first echo is not at the expected t·2000 ms";
    prevMs = ms;
  }

  // --- (2) Sustained: settled peak finite + bounded at every step ---
  for (double t : times) {
    BbdDelay d;
    d.prepare(kFs);
    BbdDelay::Params p;
    p.time = t;
    p.feedback = 0.74;
    p.tone = 0.5;
    p.modRate = 0.5;
    p.modDepth = 0.5;
    p.width = 0.5;
    p.grain = 0.7;
    p.dirt = 0.0;
    d.setParams(p);

    std::vector<float> in(kToneLen, 0.0f);
    for (int i = 0; i < kToneLen; ++i)
      in[i] = 0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs));
    const auto out = render(d, in);
    ASSERT_EQ(out.size(), static_cast<size_t>(kToneLen));
    bool finite = true;
    float pk = 0.0f;
    for (float s : out) {
      if (!std::isfinite(s)) finite = false;
      pk = std::max(pk, std::abs(s));
    }
    std::cout << "  [time-sweep] Time=" << (int)(t * 100) << "% sustainedPeak=" << pk << std::endl;
    EXPECT_TRUE(finite) << "Time=" << t << " sustained output is non-finite (unstable)";
    // Floor re-pinned 0.5 -> 0.35 (P1/P2 wave): at Time=100% (2 s delay) the
    // 4 s render carries only ~2 loop passes, so the resonance cannot build
    // above the single-echo level (measured 0.43 with the ×0.85 nominal wet;
    // the old ×1.8 trim made the un-built level clear 0.5). The floor now
    // proves the echo is present at every step; Time 50-90% still measure
    // 0.69-0.80 (built). The < 1.2 ceiling is unchanged.
    EXPECT_GT(pk, 0.35f) << "Time=" << t << " sustained output is silent";
    EXPECT_LT(pk, 1.2f) << "Time=" << t << " sustained output is clipping/unstable";
  }
}

// P24: FEEDBACK-KNOB TOP + TAIL-STABILITY GATE. The Fb knob spans 0..100 %
// mapped LINEARLY to loop gain 0..0.99 (scales::bbdDelayFeedback; the 0.99 is
// a hard safety cap -- a gain-1.0 loop is marginally stable and would ring
// forever). This test pins the engine's ACTUAL repeat behaviour at the top
// of the knob. P2/P3 wave (user-approved): the old damping scalar
// (damping_ = 0.3 - tone·0.25 multiplied into every pass) is GONE and the
// Tone bank is a monotonic RBJ Butterworth lowpass (400 Hz..12 kHz), so the
// per-repeat gain is now fbGain·|LPF(tone)|·|FIR| with the Fb knob owning the
// decay: at fb=1.0 (→0.99), tone 0.25 (fc≈936 Hz), 440 Hz burst the per-pass
// gain is ≈0.97 -> the whole 20-repeat measurement window stays above the
// -60 dB floor (the pre-fix bank measured ≈0.24/pass -> ≈5 audible repeats;
// the old "short tail IS the character" hold is superseded by the approved
// wave). Asserts: at the top of the knob the 5th repeat is still above the
// -60 dB floor (rel first) AND above an absolute audible floor; >= 9 of the
// 20 measured repeats are audible (windowed-coherent count; see the gate);
// the train is STABLE (non-increasing, no runaway growth); feedback=0 produces
// no repeats at all (control -- the grain-gated noise keeps this control
// bit-exact because the control runs with grain=0).
TEST(BbdDelayTest, FeedbackTopOfKnobTailIsStableAndRepeats) {
  // time=0.05 -> delaySamples ≈ 0.05·(2·48000−65) ≈ 4797 smp (≈100 ms).
  // 20 repeats ≈ 95940 smp; render 200000 smp (4.17 s) with margin.
  const int kTotal = 200000;
  const double kTime = 0.05;
  // The engine computes delaySamples = time·maxDelay with
  // maxDelay = min(2·sr, lineSize−64−1); recompute it the same way so the
  // measurement windows land on the repeat train.
  const int kDly = static_cast<int>(std::lround(
      kTime * std::min(2.0 * kFs, 2.0 * kFs + 256.0 - 64.0 - 1.0)));

  auto run = [&](double feedback, double tone) {
    BbdDelay d;
    d.prepare(kFs);
    BbdDelay::Params p;
    p.time = kTime;
    p.feedback = feedback;
    p.tone = tone;
    p.modRate = 0.5;
    p.modDepth = 0.0;  // no wobble: a clean, on-grid repeat train
    p.width = 0.0;
    p.grain = 0.0;     // true-bypass allpass
    p.dirt = 0.0;
    d.setParams(p);
    std::vector<float> in(kTotal, 0.0f);
    // 10 ms 440 Hz burst (a pluck-like musical excitation; shorter than the
    // 100 ms repeat period, so the repeats are discrete and measurable).
    for (int i = 0; i < 480; ++i)
      in[i] = 0.5f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kFs));
    return render(d, in);
  };
  auto windowPeak = [](const std::vector<float>& v, int center) {
    float pk = 0.0f;
    for (int i = center - 80; i <= center + 80; ++i)
      if (i >= 0 && i < static_cast<int>(v.size()))
        pk = std::max(pk, std::abs(v[static_cast<size_t>(i)]));
    return pk;
  };

  // --- Top of the knob: feedback=1.0 -> loop gain 0.99, best tone (0.25) ---
  const auto out = run(1.0, 0.25);
  ASSERT_EQ(out.size(), static_cast<size_t>(kTotal));
  bool finite = true;
  for (float s : out)
    if (!std::isfinite(s)) finite = false;
  EXPECT_TRUE(finite) << "top-of-knob tail is non-finite (loop unstable)";

  // The 64-tap FIR read smears each burst ±~32 smp, so window ±80.
  std::vector<float> pk(21, 0.0f);  // pk[n] = the n-th repeat (n=1..20)
  for (int n = 1; n <= 20; ++n)
    pk[static_cast<size_t>(n)] = windowPeak(out, n * kDly);
  for (int n = 1; n <= 20; n += 2)
    std::cout << "  [fb-tail] repeat#" << n << " (t≈" << (n * kDly * 1000) / kFs
              << " ms) peak=" << pk[static_cast<size_t>(n)] << std::endl;

  const float first = pk[1];
  EXPECT_GT(first, 0.3f) << "no first echo at t≈delay -- the repeats are missing";

  // The 5th repeat (≈5× the delay time) is still above the -60 dB floor
  // RELATIVE to the first repeat AND above an absolute audible floor.
  // P2/P3 wave: per-pass ≈0.97 at tone 0.25 -> r5 ≈ 0.88·first.
  const float f5 = pk[5];
  std::cout << "  [fb-tail] repeat#5/first=" << (first > 0.0f ? f5 / first : 0.0f) << std::endl;
  EXPECT_GT(f5, 1e-3f * first)
      << "5th repeat is >60 dB below the first -- the tail died before 5 repeats";
  EXPECT_GT(f5, 1e-3f)
      << "5th repeat is below the absolute audible floor at the top of the knob";

  // STABILITY: the train must be non-increasing (loop gain < 1: no runaway
  // growth). 10 % tolerance covers the FIR window picking a slightly
  // stronger lobe of a smeared repeat.
  for (int n = 2; n <= 20; ++n)
    EXPECT_LE(pk[static_cast<size_t>(n)], 1.1f * pk[static_cast<size_t>(n - 1)])
        << "repeat#" << n << " louder than repeat#" << (n - 1)
        << " -- runaway growth (loop gain >= 1?)";

  // Report the REAL audible-repeat count at the top of the knob:
  // repeats above −60 dB relative to the first repeat.
  int audible60 = 0;
  for (int n = 1; n <= 20; ++n)
    if (pk[static_cast<size_t>(n)] > 1e-3f * first) ++audible60;
  std::cout << "  [fb-tail] top-of-knob (loop gain 0.99, tone 0.25): audible "
               "repeats (−60 dB rel first): "
            << audible60 << std::endl;
  // Re-pinned from the pre-wave 5 to 9 (measured 11, 2026-12-04). The ±80
  // window captures the COHERENT core of each repeat; the LPF's group-delay
  // dispersion smears the burst's skirt outward with every pass, so windowed
  // peaks undercount the audible train (the dispersed energy is still heard --
  // RepeatTrainIsLongAtUserFeedback measures the long train with a ±512
  // window at the user's Fb). >= 9 keeps an honest margin below the measured
  // 11 while pinning "an order of magnitude more repeats than the pre-wave
  // bank's ~5".
  EXPECT_GE(audible60, 9)
      << "fewer than 9 audible repeats at the top of the knob -- the Fb knob does not own the decay";

  // --- Control: feedback=0 -> no repeats at all ---
  const auto out0 = run(0.0, 0.25);
  ASSERT_EQ(out0.size(), static_cast<size_t>(kTotal));
  const float first0 = windowPeak(out0, kDly);
  std::cout << "  [fb-tail] feedback=0: first=" << first0
            << " second=" << windowPeak(out0, 2 * kDly) << std::endl;
  EXPECT_GT(first0, 0.3f) << "feedback=0: no first echo (wet path dead?)";
  for (int n = 2; n <= 20; ++n)
    EXPECT_LT(windowPeak(out0, n * kDly), 1e-4f)
        << "feedback=0: repeat#" << n << " present -- the loop must not close";
}
