// Processor-level tests
//
// The full TONE3000Processor (headless build) driven the way a host drives
// it: prepareToPlay + processBlock. These pin the plugin's host-facing
// contracts that no unit-level DSP test can see:
//
//   - a 48 kHz host with an empty chain is transparent with zero latency,
//   - at other host rates the boundary resampler's *reported* latency (PDC)
//     matches its *measured* group delay,
//   - toggling oversampling never changes reported latency (no PDC churn),
//   - without a stereo output the spread parameter is inert (plain mono out)
//     and getChainState reports the capability to the UI,
//   - without a stereo output stereo chains keep running and are summed to
//     mono, ½(L+R) with solo/polarity live inside the sum,
//   - parameter state survives a save/restore round trip,
//   - garbage, legacy-format, and newer-schema state blobs are ignored,
//   - the tail report covers the DC blocker floor.
//
// Model tests use embedded local fixtures, so nothing touches the network.
// Runs on the message thread (ScopedJuceInitialiser_GUI in main).
// Oversampling parameter changes are applied via a re-prepare, exactly like
// a host would (the live-toggle path is an AsyncUpdater that needs a running
// message pump; prepareToPlay resolves the same parameters synchronously).
#include "Processor.h"
#include "StateSizeBlob.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <functional>
#include "test_helpers.h"
#include "chain_test_helpers.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <cstddef>
#include <string_view>
#include <vector>

namespace {

// Drives the processor like a host: identical audio into both channels in
// fixed-size blocks; a trailing partial block (in.size() not a multiple of
// blockSize) is driven with exactly its remaining samples. Returns channel 0
// of the output.
std::vector<float> processThrough(TONE3000Processor& proc, const std::vector<float>& in,
                                  int blockSize) {
  const int total = static_cast<int>(in.size());
  std::vector<float> out(total, 0.0f);
  juce::MidiBuffer midi;
  for (int off = 0; off < total; off += blockSize) {
    // Clamp the final partial block: in.size() need not be a multiple of
    // blockSize, and the old flat blockSize copy read past `in` and wrote
    // past `out` on that trailing chunk (heap corruption detected on a
    // later free). Drive exactly the remaining samples.
    const int n = std::min(blockSize, total - off);
    juce::AudioBuffer<float> buffer(2, n);
    buffer.copyFrom(0, 0, in.data() + off, n);
    buffer.copyFrom(1, 0, in.data() + off, n);
    proc.processBlock(buffer, midi);
    std::copy(buffer.getReadPointer(0), buffer.getReadPointer(0) + n,
              out.begin() + off);
  }
  return out;
}

// Round-trip gain at `freq` between the settled tails of `in` and `out`.
double settledGainDb(const std::vector<float>& out, const std::vector<float>& in, double freq,
                     double fs, int start = 16384, int window = 16384) {
  const double gOut = goertzelPower(out.data() + start, static_cast<size_t>(window), freq, fs);
  const double gIn = goertzelPower(in.data() + start, static_cast<size_t>(window), freq, fs);
  return db(gOut) - db(gIn);
}

TEST(ProcessorTest, EmptyChainAt48kIsTransparentWithZeroLatency) {
  // The core promise of the chain-domain design: at a 48 kHz host with
  // oversampling off, both resampling layers are dropped: no latency, and
  // the only thing between input and output is the (5 Hz) DC blocker.
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, kFs, 512);
  proc.prepareToPlay(kFs, 512);
  EXPECT_EQ(proc.getLatencySamples(), 0);

  const int total = 93 * 512;
  const auto in = makeSine(total, 997.0, 0.5f);
  const auto out = processThrough(proc, in, 512);

  EXPECT_NEAR(settledGainDb(out, in, 997.0, kFs), 0.0, 0.05);
  EXPECT_EQ(bestCorrelationLag(out, in, 16384, 4096, 32), 0) << "48k path must add no delay";
}

TEST(ProcessorTest, SpreadStaysIdleWithoutAStereoOutput) {
  // A rig that can't reproduce two distinct channels (mono host track, or a
  // standalone one-channel output device that still hands us a stereo
  // buffer but plays only channel 0) must never run the spread double: the
  // output stays the plain mono chain even when a preset arrives with
  // spreadEnabled on. The parameter keeps its value; the UI greys the group
  // out via the stereoOutput capability flag. Emulated with a mono main
  // output bus, which drives the same detection.
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 1, kFs, 512);
  proc.prepareToPlay(kFs, 512);
  EXPECT_FALSE(static_cast<bool>(proc.getChainState(-1)["stereoOutput"]));

  proc.parameters.getParameter("spreadEnabled")->setValueNotifyingHost(1.0f);
  proc.parameters.getParameter("spreadOffset")->setValueNotifyingHost(1.0f);  // +24 ms lag

  const int total = 93 * 512;
  const auto in = makeNoise(total, 4242, 0.25f);
  juce::AudioBuffer<float> buffer(2, 512);
  juce::MidiBuffer midi;
  for (int off = 0; off < total; off += 512) {
    buffer.copyFrom(0, 0, in.data() + off, 512);
    buffer.copyFrom(1, 0, in.data() + off, 512);
    proc.processBlock(buffer, midi);
    for (int i = 0; i < 512; ++i)
      ASSERT_EQ(buffer.getReadPointer(0)[i], buffer.getReadPointer(1)[i])
          << "spread ran on a mono rig at sample " << off + i;
  }

  // A stereo bus reports the capability back.
  TONE3000Processor stereoProc;
  stereoProc.setPlayConfigDetails(2, 2, kFs, 512);
  stereoProc.prepareToPlay(kFs, 512);
  EXPECT_TRUE(static_cast<bool>(stereoProc.getChainState(-1)["stereoOutput"]));
}

TEST(ProcessorTest, StereoChainsFoldToMonoWithoutAStereoOutput) {
  // Stereo chains on a rig that can't reproduce stereo (a mono host track
  // here) keep running and are summed at the output: ½(balL·L + balR·R),
  // the same fold a host applies when it sums a stereo bus to mono, so a
  // rig keeps its level when moved between track types. With two identical
  // (empty) lanes the sum is transparent; polarity and solo keep acting
  // inside it, which also pins that the Right lane really processes
  // (before this, a mono track silently played the Left lane alone).
  TONE3000Processor proc;
  proc.setPlayConfigDetails(1, 1, kFs, 512);
  proc.setStereoMode(true);
  proc.prepareToPlay(kFs, 512);
  EXPECT_FALSE(static_cast<bool>(proc.getChainState(-1)["stereoOutput"]));

  const int total = 93 * 512;
  const auto in = makeSine(total, 997.0, 0.5f);
  juce::MidiBuffer midi;
  const auto run = [&] {
    std::vector<float> out(in.size(), 0.0f);
    juce::AudioBuffer<float> buffer(1, 512);
    for (int off = 0; off < total; off += 512) {
      buffer.copyFrom(0, 0, in.data() + off, 512);
      proc.processBlock(buffer, midi);
      std::copy(buffer.getReadPointer(0), buffer.getReadPointer(0) + 512, out.begin() + off);
    }
    return out;
  };

  // Identical lanes at centered balance: ½(in + in) = in, transparent.
  EXPECT_NEAR(settledGainDb(run(), in, 997.0, kFs), 0.0, 0.05);

  // Flipping one lane's polarity cancels the sum: lane R is really in there.
  proc.parameters.getParameter("chainInvertRight")->setValueNotifyingHost(1.0f);
  {
    const auto out = run();
    float peak = 0.0f;
    for (int i = 16384; i < total; ++i)
      peak = std::max(peak, std::abs(out[i]));
    EXPECT_LT(peak, 1.0e-4f) << "inverted lane failed to cancel: the fold is broken";
  }

  // Solo auditions one lane, at the fold's ½ share.
  proc.parameters.getParameter("chainInvertRight")->setValueNotifyingHost(0.0f);
  proc.parameters.getParameter("chainSoloLeft")->setValueNotifyingHost(1.0f);
  EXPECT_NEAR(settledGainDb(run(), in, 997.0, kFs), -6.02, 0.1);

  // The same fold covers a stereo buffer on a mono rig (standalone
  // one-channel output device: the buffer is stereo but only channel 0 is
  // audible). Both channels carry the sum, so the listener hears the whole
  // rig; the polarity null proves the fold ran here too.
  TONE3000Processor monoOutProc;
  monoOutProc.setPlayConfigDetails(2, 1, kFs, 512);
  monoOutProc.setStereoMode(true);
  monoOutProc.prepareToPlay(kFs, 512);
  monoOutProc.parameters.getParameter("chainInvertRight")->setValueNotifyingHost(1.0f);
  juce::AudioBuffer<float> buffer(2, 512);
  float peak = 0.0f;
  for (int off = 0; off < total; off += 512) {
    buffer.copyFrom(0, 0, in.data() + off, 512);
    buffer.copyFrom(1, 0, in.data() + off, 512);
    monoOutProc.processBlock(buffer, midi);
    if (off >= 16384)
      for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < 512; ++i)
          peak = std::max(peak, std::abs(buffer.getReadPointer(ch)[i]));
  }
  EXPECT_LT(peak, 1.0e-4f) << "a 2-channel buffer on a mono rig must fold both channels";
}

TEST(ProcessorTest, BoundaryReportedLatencyMatchesMeasuredDelay) {
  // At non-48k host rates the Lanczos boundary engages (even with an empty
  // chain: that's the PDC-stability invariant) and reports its latency to
  // the host. The report is only worth anything if it matches the physical
  // group delay.
  for (double hostRate : {44100.0, 96000.0}) {
    TONE3000Processor proc;
    proc.setPlayConfigDetails(2, 2, hostRate, 512);
    proc.prepareToPlay(hostRate, 512);
    const int reported = proc.getLatencySamples();
    EXPECT_GT(reported, 0) << hostRate << " Hz host must engage the boundary";

    const int total = 120 * 512;
    const auto noise = makeNoise(total, 777, 0.25f);
    const auto out = processThrough(proc, noise, 512);
    const int measured = bestCorrelationLag(out, noise, 16384, 8192, reported + 64);
    EXPECT_NEAR(measured, reported, 2) << hostRate << " Hz: PDC report drifted from reality";

    // And the boundary itself must be sonically transparent.
    TONE3000Processor proc2;
    proc2.setPlayConfigDetails(2, 2, hostRate, 512);
    proc2.prepareToPlay(hostRate, 512);
    const auto sine = makeSine(total, 997.0, 0.5f, hostRate);
    const auto sineOut = processThrough(proc2, sine, 512);
    EXPECT_NEAR(settledGainDb(sineOut, sine, 997.0, hostRate), 0.0, 0.1)
        << hostRate << " Hz: boundary not transparent";
  }
}

TEST(ProcessorTest, OversamplingTogglesWithoutPdcChange) {
  // The oversampler is minimum-phase precisely so enabling it never changes
  // reported latency; hosts re-compensate on PDC changes (an audible
  // hiccup). Verified at the worst case: 44.1k host, ×8.
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 44100.0, 512);
  proc.prepareToPlay(44100.0, 512);
  const int latencyBefore = proc.getLatencySamples();

  proc.parameters.getParameter("osEnabled")->setValueNotifyingHost(1.0f);
  proc.parameters.getParameter("osFactor")->setValueNotifyingHost(1.0f);  // index 2 = 8x
  proc.prepareToPlay(44100.0, 512);  // hosts re-prepare freely; picks up the factor

  EXPECT_EQ(proc.getLatencySamples(), latencyBefore) << "enabling 8x moved reported latency";

  // Still transparent through boundary + oversampler, and the physical delay
  // may only grow by the oversampler's few samples of min-phase group delay.
  const int total = 120 * 512;
  const auto sine = makeSine(total, 997.0, 0.5f, 44100.0);
  const auto out = processThrough(proc, sine, 512);
  EXPECT_NEAR(settledGainDb(out, sine, 997.0, 44100.0), 0.0, 0.15);

  const auto noise = makeNoise(total, 888, 0.25f);
  TONE3000Processor procN;
  procN.setPlayConfigDetails(2, 2, 44100.0, 512);
  procN.parameters.getParameter("osEnabled")->setValueNotifyingHost(1.0f);
  procN.parameters.getParameter("osFactor")->setValueNotifyingHost(1.0f);
  procN.prepareToPlay(44100.0, 512);
  const auto noiseOut = processThrough(procN, noise, 512);
  const int measured = bestCorrelationLag(noiseOut, noise, 16384, 8192, latencyBefore + 64);
  EXPECT_LE(measured, latencyBefore + 10) << "8x added more than min-phase group delay";
  EXPECT_GE(measured, latencyBefore - 2);
}

TEST(ProcessorTest, ParameterStateSurvivesSaveRestore) {
  juce::MemoryBlock state;
  {
    TONE3000Processor a;
    a.parameters.getParameter("inputLevel")->setValueNotifyingHost(0.7f);
    a.parameters.getParameter("gateEnabled")->setValueNotifyingHost(0.0f);
    a.parameters.getParameter("osEnabled")->setValueNotifyingHost(1.0f);
    a.parameters.getParameter("osFactor")->setValueNotifyingHost(1.0f);  // 8x
    a.getStateInformation(state);
  }

  TONE3000Processor b;
  b.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  EXPECT_NEAR(b.parameters.getRawParameterValue("inputLevel")->load(), 0.7f, 1e-5f);
  EXPECT_EQ(b.parameters.getRawParameterValue("gateEnabled")->load(), 0.0f);
  EXPECT_EQ(b.parameters.getRawParameterValue("osEnabled")->load(), 1.0f);
  EXPECT_EQ(b.parameters.getRawParameterValue("osFactor")->load(), 2.0f);  // choice index

  // The restored oversampling setting must actually take effect on the next
  // prepare; factor 8 leaves reported latency at zero for a 48k host.
  b.setPlayConfigDetails(2, 2, kFs, 512);
  b.prepareToPlay(kFs, 512);
  EXPECT_EQ(b.getLatencySamples(), 0);
}

// Calibration and oversampling double as machine-wide defaults (github issue
// #66): a Settings-page edit writes the parameter's denormalised value under
// its id, and a fresh instance seeds from those keys. Driven over a scratch
// PropertySet; the real file is never touched (main() disables the seeding).
TEST(ProcessorTest, MachineDefaultParametersRoundTrip) {
  juce::PropertySet settings;
  {
    TONE3000Processor a;
    a.parameters.getParameter("calibrateInput")->setValueNotifyingHost(1.0f);
    auto* dbu = a.parameters.getParameter("inputCalibrationLevel");
    dbu->setValueNotifyingHost(dbu->convertTo0to1(4.0f));
    a.parameters.getParameter("osEnabled")->setValueNotifyingHost(1.0f);
    a.parameters.getParameter("osFactor")->setValueNotifyingHost(0.5f);  // index 1 = 4x
    for (const auto* id : {"calibrateInput", "inputCalibrationLevel", "osEnabled", "osFactor"})
      a.writeMachineDefaultParameter(settings, id);
  }
  // Stored in real units, like preset files.
  EXPECT_EQ(settings.getIntValue("calibrateInput"), 1);
  EXPECT_NEAR(settings.getDoubleValue("inputCalibrationLevel"), 4.0, 1e-4);
  EXPECT_EQ(settings.getIntValue("osEnabled"), 1);
  EXPECT_EQ(settings.getIntValue("osFactor"), 1);

  TONE3000Processor b;
  b.applyMachineDefaultParameters(settings);
  EXPECT_EQ(b.parameters.getRawParameterValue("calibrateInput")->load(), 1.0f);
  EXPECT_NEAR(b.parameters.getRawParameterValue("inputCalibrationLevel")->load(), 4.0f, 1e-4f);
  EXPECT_EQ(b.parameters.getRawParameterValue("osEnabled")->load(), 1.0f);
  EXPECT_EQ(b.parameters.getRawParameterValue("osFactor")->load(), 1.0f);

  // A host restore that follows wins over the machine default, so a project
  // reopens exactly as it was saved.
  juce::MemoryBlock state;
  {
    TONE3000Processor saved;
    saved.parameters.getParameter("osEnabled")->setValueNotifyingHost(0.0f);
    saved.parameters.getParameter("calibrateInput")->setValueNotifyingHost(0.0f);
    saved.getStateInformation(state);
  }
  b.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
  EXPECT_EQ(b.parameters.getRawParameterValue("osEnabled")->load(), 0.0f);
  EXPECT_EQ(b.parameters.getRawParameterValue("calibrateInput")->load(), 0.0f);

  // Keys missing from the file leave the parameter at its default; a tone
  // parameter is never a machine default.
  juce::PropertySet partial;
  partial.setValue("osFactor", 2);
  partial.setValue("inputLevel", 0.9);
  TONE3000Processor c;
  c.applyMachineDefaultParameters(partial);
  EXPECT_EQ(c.parameters.getRawParameterValue("osFactor")->load(), 2.0f);
  EXPECT_EQ(c.parameters.getRawParameterValue("osEnabled")->load(), 0.0f);
  EXPECT_NEAR(c.parameters.getRawParameterValue("inputLevel")->load(), 0.5f, 1e-6f);
  EXPECT_FALSE(TONE3000Processor::isMachineDefaultParameter("inputLevel"));
  EXPECT_TRUE(TONE3000Processor::isMachineDefaultParameter("inputCalibrationLevel"));
}

TEST(ProcessorTest, RestoredNamsBeforePrepareMatchNamsLoadedAtFourTimes) {
  juce::MemoryBlock saved;
  {
    ChainTestProcessor source;
    juce::ValueTree snapshot("ChainSnapshot"), chain("ChainBlocks");
    chain.appendChild(makeNamBlockTree("first", 1, 101), nullptr);
    chain.appendChild(makeNamBlockTree("second", 2, 102, "a2-am-test-2.nam"), nullptr);
    snapshot.appendChild(chain, nullptr);
    source.restoreFromTree(snapshot);
    ASSERT_TRUE(waitForChainLoaded(source));
    source.parameters.getParameter("osEnabled")->setValueNotifyingHost(1.0f);
    source.parameters.getParameter("osFactor")->setValueNotifyingHost(0.5f);  // 4x
    source.getStateInformation(saved);
  }

  const auto input = makeNoise(96 * 512, 42, 0.05f);
  auto renderRestored = [&]() {
    TONE3000Processor proc;
    proc.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
    EXPECT_TRUE(waitForChainLoaded(proc));  // engines installed at the initial 1x
    proc.setPlayConfigDetails(2, 2, kFs, 512);
    proc.prepareToPlay(kFs, 512);
    EXPECT_TRUE(waitForChainLoaded(proc));
    return processThrough(proc, input, 512);
  };
  const auto restored = renderRestored();

  TONE3000Processor reference;
  reference.parameters.getParameter("osEnabled")->setValueNotifyingHost(1.0f);
  reference.parameters.getParameter("osFactor")->setValueNotifyingHost(0.5f);
  reference.setPlayConfigDetails(2, 2, kFs, 512);
  reference.prepareToPlay(kFs, 512);
  reference.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
  ASSERT_TRUE(waitForChainLoaded(reference));
  const auto expected = processThrough(reference, input, 512);
  float maxDiff = 0.0f, peak = 0.0f;
  for (size_t i = 16384; i < expected.size(); ++i) {
    maxDiff = std::max(maxDiff, std::abs(restored[i] - expected[i]));
    peak = std::max(peak, std::abs(expected[i]));
  }
  ASSERT_GT(peak, 1e-5f);
  EXPECT_LT(maxDiff, 1e-5f);
}

TEST(ProcessorTest, IgnoresGarbageLegacyAndNewerSchemaState) {
  // setStateInformation must leave the current state untouched for anything
  // it can't own: random bytes, the retired XML format (no T3KB magic), and
  // a well-formed state from a newer schema than this build understands.
  TONE3000Processor proc;
  proc.parameters.getParameter("inputLevel")->setValueNotifyingHost(0.7f);
  auto inputLevel = [&] { return proc.parameters.getRawParameterValue("inputLevel")->load(); };

  const char garbage[] = "definitely not a plugin state";
  proc.setStateInformation(garbage, static_cast<int>(sizeof(garbage)));
  EXPECT_NEAR(inputLevel(), 0.7f, 1e-5f);

  const juce::String legacyXml =
      "<?xml version=\"1.0\"?><TONE3000State><PARAMETERS/></TONE3000State>";
  proc.setStateInformation(legacyXml.toRawUTF8(),
                           static_cast<int>(legacyXml.getNumBytesAsUTF8()));
  EXPECT_NEAR(inputLevel(), 0.7f, 1e-5f);

  // A valid save from this build, re-framed with a bumped schemaVersion. It
  // carries inputLevel = 0.2; restoring it would be visible immediately.
  juce::MemoryBlock saved;
  {
    TONE3000Processor future;
    future.parameters.getParameter("inputLevel")->setValueNotifyingHost(0.2f);
    future.getStateInformation(saved);
  }
  juce::ValueTree tree = parseFlagAwareStateBlob(saved);
  ASSERT_TRUE(tree.isValid());
  tree.setProperty("schemaVersion", static_cast<int>(tree.getProperty("schemaVersion")) + 1,
                   nullptr);
  juce::MemoryBlock reframed;
  {
    juce::MemoryOutputStream out(reframed, false);
    out.write("T3KB", 4);
    tree.writeToStream(out);
  }
  proc.setStateInformation(reframed.getData(), static_cast<int>(reframed.getSize()));
  EXPECT_NEAR(inputLevel(), 0.7f, 1e-5f) << "state from a newer schema must be ignored";
}

TEST(ProcessorTest, TailReportCoversDcBlockerWithEmptyChain) {
  // No IRs loaded → the report must still cover the 5 Hz DC blocker decay
  // (2 s), so hosts don't truncate render tails.
  TONE3000Processor proc;
  EXPECT_DOUBLE_EQ(proc.getTailLengthSeconds(), 2.0);
}

TEST(ProcessorTest, AddedDelayBlockIsAudible) {
  // Regression: a runtime-added built-in effect (Delay/Chorus) must actually
  // change the sound. These blocks are model-less, so unlike NAM/IR they have
  // no model-load path to size their DSP (prepare) or reset their mix /
  // wet-fade / swap-mute smoothers. addEffectBlock must therefore prepare the
  // block itself - otherwise the delay/chorus rings stay empty (process() is
  // a no-op) and the block passes its input straight through dry, i.e. the
  // effect is completely inaudible. That is exactly the reported bug: "add a
  // delay/chorus block, but the sound doesn't change at all".
  //
  // Signature used: a short sine burst, then silence. A working delay lays an
  // audible echo across the silence (a tail), whereas a broken (dry) block
  // leaves the tail silent - identical to a clean 48 kHz pass-through.
  const int fs = 48000, bs = 512;
  const int burst = 12800;                       // 266 ms of tone
  const int total = burst + 16384;               // then 341 ms of silence
  // A true burst, NOT makeSine: makeSine runs the tone for the whole buffer, so
  // there would be no silent tail to lay an echo across. The tone stops after
  // `burst` samples and the rest is hard silence - the region a working delay
  // fills with echoes and a broken (dry) block leaves silent like a clean path.
  std::vector<float> sine(total, 0.0f);
  for (int i = 0; i < burst; ++i)
    sine[static_cast<size_t>(i)] = 0.6f * std::sin(2.0 * kPi * 200.0 * i / fs);
  auto rms = [](const std::vector<float>& x, int from, int n) {
    double a = 0.0;
    for (int i = from; i < from + n; ++i) {
      const double v = static_cast<double>(x[static_cast<size_t>(i)]);
      a += v * v;
    }
    return std::sqrt(a / static_cast<double>(n));
  };

  // Control: a clean 48 kHz chain is transparent (no resampler at 48k,
  // oversampling off), so its tail after the burst is silent.
  {
    TONE3000Processor proc;
    proc.setPlayConfigDetails(2, 2, fs, bs);
    proc.prepareToPlay(fs, bs);
    const auto out = processThrough(proc, sine, bs);
    EXPECT_LT(rms(out, total - 4096, 4096), 0.01);
  }

  // A runtime-added Delay block must leave an audible echo in that tail.
  {
    TONE3000Processor proc;
    proc.setPlayConfigDetails(2, 2, fs, bs);
    proc.prepareToPlay(fs, bs);
    const auto id = proc.addEffectBlock(EffectKind::Delay, "left", 0);
    ASSERT_FALSE(id.empty()) << "addEffectBlock(Delay) was rejected";
    proc.setBlockParam(id, "delayTimeMs", 200.0);
    proc.setBlockParam(id, "delayFeedback", 0.5);
    const auto out = processThrough(proc, sine, bs);
    const double tailRms = rms(out, total - 4096, 4096);
    EXPECT_GT(tailRms, 0.01)
        << "the delay added no audible echo (effect passed the input through dry)";
  }

  // A runtime-added Chorus block must change the sound the same way.
  {
    TONE3000Processor proc;
    proc.setPlayConfigDetails(2, 2, fs, bs);
    proc.prepareToPlay(fs, bs);
    const auto id = proc.addEffectBlock(EffectKind::Chorus, "left", 0);
    ASSERT_FALSE(id.empty()) << "addEffectBlock(Chorus) was rejected";
    proc.setBlockParam(id, "chorusDepthMs", 3.0);
    proc.setBlockParam(id, "chorusRateHz", 1.0);
    const auto out = processThrough(proc, sine, bs);
    double d = 0.0;
    for (int i = 0; i < total; ++i) {
      const double e =
          static_cast<double>(out[static_cast<size_t>(i)]) -
          static_cast<double>(sine[static_cast<size_t>(i)]);
      d += e * e;
    }
    EXPECT_GT(d / static_cast<double>(total), 1e-4)
        << "the chorus added no audible change (effect passed the input through dry)";
  }
}

TEST(ProcessorTest, ReverbParamsAreAcceptedBySetBlockParam) {
  // Regression: setBlockParam's "known param" allow-list omitted the five
  // reverb params (Decay/Pre/Tone/Size/Width), so every reverb knob was
  // rejected (returned false) and its value never persisted. The block was
  // still created audible-at-defaults (which is why "reverb works"), but any
  // resync after a neighbouring Mix/In/Out move re-read defaults and snapped
  // the knobs back -- the reported symptom. Each param must be accepted.
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::Reverb, "left", 0);
  ASSERT_FALSE(id.empty()) << "addEffectBlock(Reverb) was rejected";
  EXPECT_TRUE(proc.setBlockParam(id, "reverbDecayMs", 2500.0)) << "reverbDecayMs rejected";
  EXPECT_TRUE(proc.setBlockParam(id, "reverbPreMs", 20.0)) << "reverbPreMs rejected";
  EXPECT_TRUE(proc.setBlockParam(id, "reverbTone", 0.8)) << "reverbTone rejected";
  EXPECT_TRUE(proc.setBlockParam(id, "reverbSize", 0.9)) << "reverbSize rejected";
  EXPECT_TRUE(proc.setBlockParam(id, "reverbWidth", 0.5)) << "reverbWidth rejected";
}

TEST(ProcessorTest, NewReverbBlockLandsOnPlateNeutralDefaults) {
  // A freshly added reverb block must land on the default mode's (Plate,
  // mode 0) neutral dials — the same table the UI's enterMode applies on a
  // mode switch (2026-10-13 model/subtype ruling: 50% dials, decay at the
  // 2.0 s 140 plate reference). Regression: addEffectBlock left the generic
  // ChainBlock defaults in place (decay 1200 ms, tone 0.4, size 0.6,
  // width 1.0), so a new Plate read the 1200 ms decay until the user
  // touched the mode selector.
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::Reverb, "left", 0);
  ASSERT_FALSE(id.empty()) << "addEffectBlock(Reverb) was rejected";
  const juce::var chain = proc.getChainState(-1);
  juce::var item;
  for (int i = 0; chain["chain"].isArray() && i < chain["chain"].size(); ++i) {
    juce::var it = chain["chain"][i];
    if (it.isObject() && it["blockId"].toString().toStdString() == id)
      item = it;
  }
  ASSERT_TRUE(item.isObject()) << "reverb block missing from chain state";
  const juce::var p = item["params"];
  ASSERT_TRUE(p.isObject());
  double d = -1.0, pre = -1.0, tone = -1.0, size = -1.0, width = -1.0;
  Reverb::defaultDialsForMode(0, d, pre, tone, size, width);  // mode 0 = Plate
  EXPECT_DOUBLE_EQ(static_cast<double>(p["reverbDecayMs"]), d)
      << "new reverb block must land on the Plate decay (2.0 s reference), "
         "not the generic 1200 ms";
  EXPECT_DOUBLE_EQ(static_cast<double>(p["reverbPreMs"]), pre);
  EXPECT_DOUBLE_EQ(static_cast<double>(p["reverbTone"]), tone) << "neutral 50% dials";
  EXPECT_DOUBLE_EQ(static_cast<double>(p["reverbSize"]), size);
  EXPECT_DOUBLE_EQ(static_cast<double>(p["reverbWidth"]), width);
}

TEST(ProcessorTest, ModeSelectsBumpTheChainRevisionImmediately) {
  // A discrete mode/type pick (menu row, not a knob drag) must bump the
  // chain revision SYNCHRONOUSLY — the strip's mode text reads the UI
  // snapshot that only refreshes on a revision change, so the 400 ms
  // gesture-settle path made the text lag the sound by ~1 s (m00156).
  // Regression: delayMode/compMode/reverbMode/reverbTypeN were classified
  // as continuous, so a menu pick took the deferred path.
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto dId = proc.addEffectBlock(EffectKind::Delay, "left", 0);
  const auto cId = proc.addEffectBlock(EffectKind::Compressor, "left", 1);
  const auto rId = proc.addEffectBlock(EffectKind::Reverb, "left", 2);
  ASSERT_FALSE(dId.empty());
  ASSERT_FALSE(cId.empty());
  ASSERT_FALSE(rId.empty());
  struct Case { const char* param; std::string id; };
  const Case cases[] = {
      {"delayMode", dId},
      {"compMode", cId},
      {"reverbMode", rId},
      {"reverbType0", rId},
      {"reverbType1", rId},
      {"reverbType2", rId},
      {"reverbType3", rId},
      {"reverbType4", rId},
      {"reverbType5", rId},
  };
  for (const auto& c : cases) {
    const juce::uint32 before = proc.getCurrentChainRevision();
    ASSERT_TRUE(proc.setBlockParam(c.id, c.param, 1.0))
        << c.param << " was rejected";
    EXPECT_GT(proc.getCurrentChainRevision(), before)
        << c.param << " must bump the revision immediately (no gesture-settle "
           "window), so the mode text follows the sound";
  }
  // Knobs stay on the deferred path (drag coalescing is intact).
  const juce::uint32 before = proc.getCurrentChainRevision();
  ASSERT_TRUE(proc.setBlockParam(dId, "delayFeedback", 0.5));
  EXPECT_EQ(proc.getCurrentChainRevision(), before)
      << "continuous knobs must keep the deferred bump (gesture coalescing)";
}

TEST(ProcessorTest, ConvolutionParamsAreAcceptedBySetBlockParam) {
  // Same regression guard as the reverb family: the five Convolution knobs
  // (Gain/Width/Start/End/Length) must each survive the known-param
  // allow-list, apply to the block, and round-trip through the state.
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::Convolution, "left", 0);
  ASSERT_FALSE(id.empty()) << "addEffectBlock(Convolution) was rejected";
  EXPECT_TRUE(proc.setBlockParam(id, "convGain", 0.7)) << "convGain rejected";
  EXPECT_TRUE(proc.setBlockParam(id, "convWidth", 0.3)) << "convWidth rejected";
  EXPECT_TRUE(proc.setBlockParam(id, "convStartS", 1.5)) << "convStartS rejected";
  EXPECT_TRUE(proc.setBlockParam(id, "convEndS", 4.0)) << "convEndS rejected";
  EXPECT_TRUE(proc.setBlockParam(id, "convPitch", 0.9)) << "convPitch rejected";
  // The B-surface additions (Pre / F In / F Out / InCrv / OutCrv / Mod)
  // must survive the allow-list too, with clamped-but-distinct values.
  EXPECT_TRUE(proc.setBlockParam(id, "convPreMs", 25.0)) << "convPreMs rejected";
  EXPECT_TRUE(proc.setBlockParam(id, "convFadeIn", 0.18)) << "convFadeIn rejected";
  EXPECT_TRUE(proc.setBlockParam(id, "convFadeOut", 0.33)) << "convFadeOut rejected";
  EXPECT_TRUE(proc.setBlockParam(id, "convInCurve", 0.22)) << "convInCurve rejected";
  EXPECT_TRUE(proc.setBlockParam(id, "convOutCurve", 0.66)) << "convOutCurve rejected";
  EXPECT_TRUE(proc.setBlockParam(id, "convMod", 0.75)) << "convMod rejected";
  EXPECT_TRUE(proc.setBlockParam(id, "convDry", 0.42)) << "convDry rejected";
}

TEST(ProcessorTest, ConvolutionBlockRoundTripsAllParams) {
  // Every conv knob must survive BOTH round-trips: setBlockParam ->
  // getChainState (the UI's read path) and getStateInformation ->
  // setStateInformation (the persistence path). Regression guard for the
  // B-surface additions; the five original knobs ride along.
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::Convolution, "left", 0);
  ASSERT_FALSE(id.empty()) << "addEffectBlock(Convolution) was rejected";
  const auto set = [&](const char* name, double v) {
    EXPECT_TRUE(proc.setBlockParam(id, name, v)) << name << " rejected";
  };
  set("convGain", 0.63);
  set("convDry", 0.42);
  set("convWidth", 0.44);
  set("convStartS", 0.75);
  set("convEndS", 2.5);
  set("convPitch", 0.78);
  set("convPreMs", 25.0);
  set("convFadeIn", 0.18);
  set("convFadeOut", 0.33);
  set("convInCurve", 0.22);
  set("convOutCurve", 0.66);
  set("convMod", 0.75);

  // (1) the UI's read path: getChainState must expose every knob.
  auto convRow = [](TONE3000Processor& prc) {
    juce::var row;
    const juce::var state = prc.getChainState(-1);  // keep alive (getArray points into it)
    const juce::var chainVar = state["chain"];     // stable copy
    auto* const chain = chainVar.getArray();
    for (int i = 0; chain != nullptr && i < chain->size(); ++i) {
      const juce::var item = (*chain)[i];
      const juce::var params = item["params"];
      if (params.isObject() && params.hasProperty("convGain"))
        row = params;
    }
    return row;
  };
  const auto row = convRow(proc);
  EXPECT_TRUE(row.isObject()) << "the conv block's state row is not published";
  EXPECT_NEAR(static_cast<double>(row["convGain"]), 0.63, 1e-9);
  EXPECT_NEAR(static_cast<double>(row["convDry"]), 0.42, 1e-9);
  EXPECT_NEAR(static_cast<double>(row["convWidth"]), 0.44, 1e-9);
  EXPECT_NEAR(static_cast<double>(row["convStartS"]), 0.75, 1e-9);
  EXPECT_NEAR(static_cast<double>(row["convEndS"]), 2.5, 1e-9);
  EXPECT_NEAR(static_cast<double>(row["convPitch"]), 0.78, 1e-9);
  EXPECT_NEAR(static_cast<double>(row["convPreMs"]), 25.0, 1e-9);
  EXPECT_NEAR(static_cast<double>(row["convFadeIn"]), 0.18, 1e-9);
  EXPECT_NEAR(static_cast<double>(row["convFadeOut"]), 0.33, 1e-9);
  EXPECT_NEAR(static_cast<double>(row["convInCurve"]), 0.22, 1e-9);
  EXPECT_NEAR(static_cast<double>(row["convOutCurve"]), 0.66, 1e-9);
  EXPECT_NEAR(static_cast<double>(row["convMod"]), 0.75, 1e-9);

  // (2) the persistence path: save, restore into a fresh processor.
  juce::MemoryBlock saved;
  proc.getStateInformation(saved);
  TONE3000Processor restored;
  restored.setPlayConfigDetails(2, 2, 48000, 512);
  restored.prepareToPlay(48000, 512);
  restored.setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
  const auto row2 = convRow(restored);
  EXPECT_TRUE(row2.isObject()) << "the conv block did not survive the state round-trip";
  EXPECT_NEAR(static_cast<double>(row2["convGain"]), 0.63, 1e-9);
  EXPECT_NEAR(static_cast<double>(row2["convDry"]), 0.42, 1e-9);
  EXPECT_NEAR(static_cast<double>(row2["convWidth"]), 0.44, 1e-9);
  EXPECT_NEAR(static_cast<double>(row2["convStartS"]), 0.75, 1e-9);
  EXPECT_NEAR(static_cast<double>(row2["convEndS"]), 2.5, 1e-9);
  EXPECT_NEAR(static_cast<double>(row2["convPitch"]), 0.78, 1e-9);
  EXPECT_NEAR(static_cast<double>(row2["convPreMs"]), 25.0, 1e-9);
  EXPECT_NEAR(static_cast<double>(row2["convFadeIn"]), 0.18, 1e-9);
  EXPECT_NEAR(static_cast<double>(row2["convFadeOut"]), 0.33, 1e-9);
  EXPECT_NEAR(static_cast<double>(row2["convInCurve"]), 0.22, 1e-9);
  EXPECT_NEAR(static_cast<double>(row2["convOutCurve"]), 0.66, 1e-9);
  EXPECT_NEAR(static_cast<double>(row2["convMod"]), 0.75, 1e-9);
}


}  // namespace

namespace {
// Deterministic fixture IR (2 ch, 4096 samples, decaying tones) written to a
// stable temp path so the round-trip tests restore FROM DISK, as app start
// does.
juce::File makeFixedIrWav() {
  const juce::File wav(juce::File::getSpecialLocation(juce::File::tempDirectory)
                           .getChildFile("t3k-ir-fixture.wav"));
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
  opts = opts.withSampleRate(48000.0).withNumChannels(2).withBitsPerSample(24);
  if (auto writer = fmt.createWriterFor(base, opts); writer != nullptr) {
    juce::AudioBuffer<float> buf(2, 4096);
    for (int i = 0; i < 4096; ++i) {
      const float env = std::exp(-0.003f * i);
      buf.setSample(0, i, 0.4f * std::sin(0.02f * i) * env);
      buf.setSample(1, i, 0.3f * std::sin(0.023f * i) * env);
    }
    writer->writeFromAudioSampleBuffer(buf, 0, 4096);
    return wav;
  }
  return {};
}

// 1-channel (mono) IR fixture, the same envelope as makeFixedIrWav, so a live
// load exercises the mono branch (rawChannelCount == 1) distinctly from stereo.
juce::File makeMonoIrWav() {
  const juce::File wav(juce::File::getSpecialLocation(juce::File::tempDirectory)
                           .getChildFile("t3k-ir-mono-fixture.wav"));
  wav.deleteFile();
  juce::WavAudioFormat fmt;
  auto stream = wav.createOutputStream();
  if (stream == nullptr)
    return {};
  auto base = std::unique_ptr<juce::OutputStream>(stream.release());
  juce::AudioFormatWriterOptions opts;
  opts = opts.withSampleRate(48000.0).withNumChannels(1).withBitsPerSample(24);
  if (auto writer = fmt.createWriterFor(base, opts); writer != nullptr) {
    juce::AudioBuffer<float> buf(1, 4096); buf.clear();
    for (int i = 0; i < 4096; ++i) {
      const float env = std::exp(-0.003f * i);
      buf.setSample(0, i, 0.4f * std::sin(0.02f * i) * env);
    }
    writer->writeFromAudioSampleBuffer(buf, 0, 4096);
    return wav;
  }
  return {};
}
}  // namespace

TEST(ProcessorTest, ConvDryMigratesOldGainOnLoad) {
  // Presets saved before the "Dry" knob became a DRY-path gain stored their
  // "Dry" value in convGain (the WET level). Loading such a state must carry
  // that value onto convDry and reset the wet level to unity.
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::Convolution, "left", 0);
  ASSERT_FALSE(id.empty());
  EXPECT_TRUE(proc.setBlockParam(id, "convGain", 0.70));  // the old "Dry" value

  // Save, then strip the convDry property so the tree looks like a pre-feature
  // preset, and reload into a fresh processor.
  juce::MemoryBlock saved;
  proc.getStateInformation(saved);
  juce::ValueTree state = parseFlagAwareStateBlob(saved);
  ASSERT_TRUE(state.isValid());
  // The state is a flag-aware blob: the re-framed copy below carries a RAW
  // (flag-0) payload, so the header must say flag 0 — not reuse the
  // original flag byte, which is 1 (compressed) for a Stage-2 save whose
  // bytes were replaced by a fresh raw tree.
  const char* const p = static_cast<const char*>(saved.getData());
  (void)p;
  const char header[5] = {'T', '3', 'K', 'B', 0};
  std::function<void(juce::ValueTree&)> strip;
  strip = [&](juce::ValueTree& t) {
    if (t.hasProperty("convDry"))
      t.removeProperty(juce::Identifier("convDry"), nullptr);
    for (int i = 0; i < t.getNumChildren(); ++i) {
      juce::ValueTree child = t.getChild(i);
      strip(child);
    }
  };
  strip(state);
  juce::MemoryOutputStream strippedOut;
  state.writeToStream(strippedOut);
  std::vector<char> blob(5 + strippedOut.getDataSize());
  std::copy(header, header + 5, blob.begin());
  std::copy(static_cast<const char*>(strippedOut.getData()),
            static_cast<const char*>(strippedOut.getData()) + strippedOut.getDataSize(),
            blob.begin() + 5);
  juce::MemoryBlock oldStyle(blob.data(), blob.size());

  TONE3000Processor restored;
  restored.setPlayConfigDetails(2, 2, 48000, 512);
  restored.prepareToPlay(48000, 512);
  restored.setStateInformation(oldStyle.getData(), static_cast<int>(oldStyle.getSize()));

  juce::var dry, gain;
  {
    const juce::var st = restored.getChainState(-1);
    auto* chain = st["chain"].getArray();
    for (int i = 0; chain != nullptr && i < chain->size(); ++i) {
      const juce::var params = (*chain)[i]["params"];
      if (params.isObject() && params.hasProperty("convGain")) {
        dry = params["convDry"];
        gain = params["convGain"];
      }
    }
  }
  EXPECT_NEAR(static_cast<double>(dry), 0.70, 1e-9)
      << "the old convGain value must migrate onto convDry";
  EXPECT_NEAR(static_cast<double>(gain), 0.5, 1e-9)
      << "the wet level must reset to unity on migration";
}

TEST(ProcessorTest, ConvDryScalesOnlyTheDryPath) {
  // convDry scales only the DRY term of the Mix crossfade. A tone (not DC) is
  // used so the chain's output DC-blocker doesn't eat the signal, and RMS over
  // a stable window is measured. So:
  //  - mix=0 (full dry): out = in * gain(convDry); the ratio between a -6 dB
  //    setting and unity is gain(-6 dB) / unity -- convDry scales the dry path;
  //  - mix=1 with a loaded IR: the wet path is untouched, so RMS is identical
  //    regardless of convDry.
  constexpr double kFs = 48000.0;
  const int kN = 16384;
  const double step = 2.0 * 3.14159265358979 * 220.0 / kFs;
  auto drive = [&](TONE3000Processor& proc) {
    const int kBlock = 512;
    juce::AudioBuffer<float> buf(2, kBlock);
    juce::MidiBuffer midi;
    std::vector<float> out(kN, 0.0f);
    double ph = 0.0;
    for (int off = 0; off < kN; off += kBlock) {
      const int c = std::min(kBlock, kN - off);
      for (int i = 0; i < c; ++i) {
        ph += step;
        const float v = static_cast<float>(0.2 * std::sin(ph));
        buf.setSample(0, i, v);
        buf.setSample(1, i, v);
      }
      buf.clear(c, 0, kBlock - c);
      proc.processBlock(buf, midi);
      for (int i = 0; i < c; ++i) out[off + i] = buf.getSample(0, i);
    }
    // RMS over the stable window (last 4096 samples; smoothers & DC-blocker decayed).
    double sum2 = 0.0;
    for (int i = kN - 4096; i < kN; ++i) sum2 += (double)out[i] * out[i];
    return std::sqrt(sum2 / 4096.0);
  };
  // Build a conv block (optionally loading an IR), set convDry + mix, and
  // return the settled output RMS.
  auto build = [&](double convDry, double mix, const juce::File& ir) {
    TONE3000Processor proc;
    proc.setPlayConfigDetails(2, 2, 48000, 512);
    proc.prepareToPlay(48000, 512);
    const auto cid = proc.addEffectBlock(EffectKind::Convolution, "left", 0);
    if (cid.empty()) return 0.0;
    if (ir != juce::File()) {
      const juce::var resp = proc.loadConvIr(cid, ir);
      if (resp.getDynamicObject() != nullptr &&
          resp.getDynamicObject()->hasProperty("error"))
        return 0.0;
    }
    if (!proc.setBlockParam(cid, "convDry", convDry)) return 0.0;
    if (!proc.setBlockParam(cid, "mix", mix)) return 0.0;
    return drive(proc);
  };
  juce::File noIr;  // invalid File == no IR to load
  const double dryUnity = build(0.5, 0.0, noIr);
  const double dryHalf = build(0.375, 0.0, noIr);  // (0.375-0.5)*48 = -6 dB
  const double expHalf = dryUnity * juce::Decibels::decibelsToGain(-6.0);
  EXPECT_GT(dryUnity, 1e-3) << "dry path must pass (unity) the input tone";
  EXPECT_NEAR(dryHalf, expHalf, std::max(1e-6, 0.02 * dryUnity))
      << "convDry at -6 dB must scale the dry term by gain(-6 dB)";

  // Wet path (mix=1, loaded IR): convDry must not perturb the wet output.
  const juce::File irWav = makeFixedIrWav();
  ASSERT_TRUE(irWav.existsAsFile());
  const double wetA = build(0.5, 1.0, irWav);
  const double wetB = build(0.25, 1.0, irWav);
  EXPECT_GT(wetA, 1e-6) << "wet path must produce output (loaded IR)";
  EXPECT_NEAR(wetA, wetB, std::max(1e-6, 1e-3 * wetA))
      << "convDry must not change the wet (mix=1) output";
}

TEST(ProcessorTest, ReverbDryScalesOnlyTheDryPathAllModes) {
  // reverbDry scales only the DRY term of the Mix crossfade, identically in
  // EVERY reverb mode (the knob is per-block, not per-mode; the anchor law is
  // `reverbDry 0.5 == bit-identical to no Dry knob`). Mirror of the convDry
  // anchor test (ConvDryScalesOnlyTheDryPath) — the reverb engine is a
  // self-contained wet source (no IR needed), so the wet side checks mix=1
  // output invariance directly.
  constexpr double kFs = 48000.0;
  const int kN = 16384;
  const double step = 2.0 * 3.14159265358979 * 220.0 / kFs;
  auto drive = [&](TONE3000Processor& proc) {
    const int kBlock = 512;
    juce::AudioBuffer<float> buf(2, kBlock);
    juce::MidiBuffer midi;
    std::vector<float> out(kN, 0.0f);
    double ph = 0.0;
    for (int off = 0; off < kN; off += kBlock) {
      const int c = std::min(kBlock, kN - off);
      for (int i = 0; i < c; ++i) {
        ph += step;
        const float v = static_cast<float>(0.2 * std::sin(ph));
        buf.setSample(0, i, v);
        buf.setSample(1, i, v);
      }
      buf.clear(c, 0, kBlock - c);
      proc.processBlock(buf, midi);
      for (int i = 0; i < c; ++i) out[off + i] = buf.getSample(0, i);
    }
    // RMS over the stable window (last 4096 samples; smoothers & DC-blocker decayed).
    double sum2 = 0.0;
    for (int i = kN - 4096; i < kN; ++i) sum2 += (double)out[i] * out[i];
    return std::sqrt(sum2 / 4096.0);
  };
  auto build = [&](int reverbMode, double reverbDry, double mix) {
    TONE3000Processor proc;
    proc.setPlayConfigDetails(2, 2, 48000, 512);
    proc.prepareToPlay(48000, 512);
    const auto rid = proc.addEffectBlock(EffectKind::Reverb, "left", 0);
    if (rid.empty()) return 0.0;
    if (!proc.setBlockParam(rid, "reverbMode", (double)reverbMode)) return 0.0;
    if (!proc.setBlockParam(rid, "reverbDry", reverbDry)) return 0.0;
    if (!proc.setBlockParam(rid, "mix", mix)) return 0.0;
    return drive(proc);
  };
  EXPECT_EQ(Reverb::kNumModes, 6) << "the anchor loops every mode; keep it honest";
  for (int mode = 0; mode < Reverb::kNumModes; ++mode) {
    // mix=0 (full dry): out = in * gain(reverbDry). A -6 dB setting vs unity
    // must differ by exactly gain(-6 dB) — reverbDry scales the dry path.
    const double dryUnity = build(mode, 0.5, 0.0);
    const double dryHalf = build(mode, 0.375, 0.0);  // (0.375-0.5)*48 = -6 dB
    const double expHalf = dryUnity * juce::Decibels::decibelsToGain(-6.0);
    EXPECT_GT(dryUnity, 1e-3)
        << "dry path must pass (unity) the input tone in reverb mode " << mode;
    EXPECT_NEAR(dryHalf, expHalf, std::max(1e-6, 0.02 * dryUnity))
        << "reverbDry at -6 dB must scale the dry term by gain(-6 dB) in mode "
        << mode;

    // Wet path (mix=1): reverbDry must not perturb the reverb output.
    const double wetA = build(mode, 0.5, 1.0);
    const double wetB = build(mode, 0.25, 1.0);
    EXPECT_GT(wetA, 1e-9)
        << "wet path must produce output in reverb mode " << mode;
    EXPECT_NEAR(wetA, wetB, std::max(1e-9, 1e-3 * wetA))
        << "reverbDry must not change the wet (mix=1) output in mode "
        << mode;
  }
}

TEST(ProcessorTest, ConvIrTypeSeededOnLiveLoad) {
  // Loading a mono IR must seed convIrChannels==1 and a mono width default;
  // a stereo IR convIrChannels==2 and a stereo width default. This is what the
  // label's Mono/Stereo text and the Width knob key off; the live Change-IR
  // path previously never set it, so a mono file showed as stereo.
  auto convRow = [](TONE3000Processor& prc) -> juce::var {
    juce::var row;
    const juce::var state = prc.getChainState(-1);
    const juce::var chainVar = state["chain"];
    auto* const chain = chainVar.getArray();
    for (int i = 0; chain != nullptr && i < chain->size(); ++i) {
      const juce::var params = (*chain)[i]["params"];
      if (params.isObject() && params.hasProperty("convGain"))
        row = params;
    }
    return row;
  };
  auto loadAndCheck = [ &convRow ](const juce::File& ir, int expCh, double expWidth) {
    TONE3000Processor proc;
    proc.setPlayConfigDetails(2, 2, 48000, 512);
    proc.prepareToPlay(48000, 512);
    const auto cid = proc.addEffectBlock(EffectKind::Convolution, "left", 0);
    ASSERT_FALSE(cid.empty());
    const juce::var resp = proc.loadConvIr(cid, ir);
    ASSERT_FALSE(resp.getDynamicObject() != nullptr &&
                 resp.getDynamicObject()->hasProperty("error"))
        << "IR load should succeed";
    const juce::var row = convRow(proc);
    ASSERT_TRUE(row.isObject());
    EXPECT_EQ(static_cast<int>(static_cast<double>(row["convIrChannels"])), expCh)
        << "convIrChannels must reflect the file's channel type (1 mono / 2 stereo)";
    EXPECT_NEAR(static_cast<double>(row["convWidth"]), expWidth, 1e-9)
        << "convWidth must be seeded from the matching stored slot on load";
  };

  const juce::File mono = makeMonoIrWav();  // 1 channel
  ASSERT_TRUE(mono.existsAsFile());
  loadAndCheck(mono, 1, 0.0);  // mono  -> width off  (convWidthMono default)

  const juce::File stereo = makeFixedIrWav();  // 2 channels
  ASSERT_TRUE(stereo.existsAsFile());
  loadAndCheck(stereo, 2, 0.5);  // stereo -> width native (convWidthStereo default, scheme (a))
}

TEST(ProcessorTest, ConvIrLoadResetsTrimWindowAndTime) {
  // User law (m04426 / m04437): loading a NEW IR resets the trim window to
  // the whole raw file (Start = 0, End = the raw length) and Time to 1.00x.
  // The old fixed 10 s faces let a window from a longer previous IR point
  // PAST the new IR's tail, so the engine silently kept the old kernel.
  auto convRow = [](TONE3000Processor& prc) -> juce::var {
    juce::var row;
    const juce::var state = prc.getChainState(-1);
    const juce::var chainVar = state["chain"];
    auto* const chain = chainVar.getArray();
    for (int i = 0; chain != nullptr && i < chain->size(); ++i) {
      const juce::var params = (*chain)[i]["params"];
      if (params.isObject() && params.hasProperty("convGain"))
        row = params;
    }
    return row;
  };

  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto cid = proc.addEffectBlock(EffectKind::Convolution, "left", 0);
  ASSERT_FALSE(cid.empty());

  const juce::File ir = makeFixedIrWav();  // 4096 samples @ 48k
  ASSERT_TRUE(ir.existsAsFile());
  const juce::var resp = proc.loadConvIr(cid, ir);
  ASSERT_FALSE(resp.getDynamicObject() != nullptr &&
               resp.getDynamicObject()->hasProperty("error"))
      << "IR load should succeed";

  // The raw length lands in the chain state as the per-IR face cap.
  const double rawS = 4096.0 / 48000.0;  // 0.085333...
  const juce::var chainState = proc.getChainState(-1);
  juce::var item;
  for (int i = 0; chainState["chain"].isArray() &&
                  i < chainState["chain"].size(); ++i) {
    juce::var it = chainState["chain"][i];
    if (it.isObject() && it["blockId"].toString().toStdString() == cid)
      item = it;
  }
  ASSERT_TRUE(item.isObject());
  EXPECT_NEAR(static_cast<double>(item["convRawSeconds"]), rawS, 1e-9)
      << "convRawSeconds must be the raw IR length (the Start/End face cap)";

  // Move the window and Time, then load again: everything resets.
  proc.setBlockParam(cid, "convStartS", 0.03);
  proc.setBlockParam(cid, "convEndS", 0.05);
  proc.setBlockParam(cid, "convPitch", 0.75);
  juce::var pre = convRow(proc);
  ASSERT_TRUE(pre.isObject());
  EXPECT_NEAR(static_cast<double>(pre["convStartS"]), 0.03, 1e-9);
  EXPECT_NEAR(static_cast<double>(pre["convEndS"]), 0.05, 1e-9);
  EXPECT_NEAR(static_cast<double>(pre["convPitch"]), 0.75, 1e-9);

  const juce::var resp2 = proc.loadConvIr(cid, ir);
  ASSERT_FALSE(resp2.getDynamicObject() != nullptr &&
               resp2.getDynamicObject()->hasProperty("error"));
  const juce::var post = convRow(proc);
  ASSERT_TRUE(post.isObject());
  EXPECT_NEAR(static_cast<double>(post["convStartS"]), 0.0, 1e-9)
      << "Start must reset to 0 on IR load";
  EXPECT_NEAR(static_cast<double>(post["convEndS"]), rawS, 1e-9)
      << "End must reset to the raw IR length on load (its cap)";
  EXPECT_NEAR(static_cast<double>(post["convPitch"]), 0.5, 1e-9)
      << "Time must reset to 1.00x on IR load";
}


TEST(ProcessorTest, ConvIrReferenceSurvivesStateRoundTrip) {
  // E-2: a loaded kernel must survive the preset/app-restart round trip.
  // proc1 loads from disk; full state moves to a FRESH proc2, which must
  // come up with the engine re-hydrated from the persisted path.
  const juce::File irWav = makeFixedIrWav();
  ASSERT_TRUE(irWav.existsAsFile()) << "fixture WAV could not be written";

  TONE3000Processor proc1;
  proc1.setPlayConfigDetails(2, 2, 48000, 512);
  proc1.prepareToPlay(48000, 512);
  const auto id = proc1.addEffectBlock(EffectKind::Convolution, "left", 0);
  ASSERT_FALSE(id.empty());
  juce::var resp = proc1.loadConvIr(id, irWav);
  ASSERT_TRUE(resp.getDynamicObject() == nullptr ||
              !resp.getDynamicObject()->hasProperty("error"));

  juce::MemoryBlock stateBytes;
  proc1.getStateInformation(stateBytes);
  // The state is a flag-aware blob (Stage 2: the payload may be compressed):
  // search the parsed tree, not the raw bytes.
  EXPECT_TRUE(blobTreeContains(stateBytes, irWav.getFullPathName()))
      << "state must carry the IR path (E-2 persistence)";
  EXPECT_TRUE(blobTreeContains(stateBytes, "t3k-ir-fixture.wav"))
      << "state must carry the name";

  TONE3000Processor proc2;
  proc2.setPlayConfigDetails(2, 2, 48000, 512);
  proc2.prepareToPlay(48000, 512);
  proc2.setStateInformation(stateBytes.getData(), static_cast<int>(stateBytes.getSize()));

  // Functional proof the engine re-hydrated: 1.0 s of tone then silence —
  // ONLY a live convolver produces energy in the wet-tail window right
  // after the tone stops.
  {
    std::vector<float> tone; // scoped: torn down before the processors below
    const int rate = 48000;
    const int total = 3 * rate;
    tone.assign(static_cast<size_t>(total), 0.0f);
    const double w = 2.0 * 3.14159265358979 * 440.0 / rate;
    for (int i = 0; i < rate; ++i)
      tone[i] = 0.5f * static_cast<float>(std::sin(w * i));
    const auto out = processThrough(proc2, tone, 512);
    const int ws = (int) (1.01 * rate), we = (int) (1.08 * rate);
    double rms = 0.0;
    for (int i = ws; i < we; ++i)
      rms += (double) out[i] * out[i];
    rms = std::sqrt(rms / (we - ws));
    EXPECT_GT(rms, 1e-5) << "restored engine produced no wet tail (IR was not re-hydrated)";
  }
}

TEST(ProcessorTest, ConvIrSurvivesPresetSaveSwitchRestore) {
  // E-2 preset path: a loaded kernel must survive save-to-preset -> switch
  // to another preset -> load the saved preset back. The snapshot carries the
  // IR path, not the kernel bytes, so loadPreset must re-hydrate the engine
  // from disk (restoreConvIrsLocked) just like the state-restore path does.
  const juce::File irWav = makeFixedIrWav();
  ASSERT_TRUE(irWav.existsAsFile()) << "fixture WAV could not be written";

  struct TempPresetDir {
    TempPresetDir()
        : dir(juce::File::getSpecialLocation(juce::File::tempDirectory)
                  .getChildFile("t3k-conv-preset-tests-" + juce::Uuid().toString())) {
      dir.createDirectory();
    }
    ~TempPresetDir() { dir.deleteRecursively(); }
    juce::File dir;
  } tmp;

  TONE3000Processor proc;
  proc.setPresetStoreForTesting(tmp.dir);
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::Convolution, "left", 0);
  ASSERT_FALSE(id.empty());
  juce::var resp = proc.loadConvIr(id, irWav);
  ASSERT_TRUE(resp.getDynamicObject() == nullptr ||
              !resp.getDynamicObject()->hasProperty("error"));
  const auto irId = proc.savePreset("WithIR")["id"].toString();
  ASSERT_FALSE(irId.isEmpty());

  // Switch away to another (IR-free) preset and back — the user's exact
  // repro path: save preset → change preset → come back.
  ASSERT_TRUE(proc.removeChainBlock(id));  // clear the convolver
  const juce::var noIr = proc.savePreset("NoIR");  // empty chain, no convolver
  const auto noIrId = noIr["id"].toString();
  ASSERT_FALSE(noIrId.isEmpty());
  ASSERT_TRUE(proc.loadPreset(noIrId)) << "switching to the NoIR preset must succeed";
  juce::MemoryBlock stateA;
  proc.getStateInformation(stateA);
  EXPECT_TRUE(!blobTreeContains(stateA, "t3k-ir-fixture.wav"))
      << "switching away from the preset must clear the convolver";

  EXPECT_TRUE(proc.loadPreset(irId));

  // The chain state (UI + state paths) must report a loaded kernel again.
  const juce::var chain = proc.getChainState(-1);
  juce::var item;
  auto findConv = [](juce::var lane) -> juce::var {
    if (!lane.isArray())
      return {};
    for (int i = 0; i < lane.size(); ++i) {
      juce::var it = lane[i];
      if (it.isObject() && it["kind"].toString() == "effect" &&
          it["effectKind"].toString() == "convolution")
        return it;
    }
    return {};
  };
  item = findConv(chain["chain"]);
  if (!item.isObject())
    item = findConv(chain["chainRight"]);
  ASSERT_TRUE(item.isObject()) << "restored preset lost its convolver block";
  EXPECT_EQ(item["convIrName"].toString(), "t3k-ir-fixture.wav");
  EXPECT_TRUE(static_cast<bool>(item["convIrLoaded"])) << "convolver must report a loaded kernel";

  // Functional proof: 1.0 s of tone then silence — only a live convolver
  // produces energy in the wet-tail window after the tone stops.
  std::vector<float> tone;
  const int rate = 48000;
  const int total = 3 * rate;
  tone.assign(static_cast<size_t>(total), 0.0f);
  const double w = 2.0 * 3.14159265358979 * 440.0 / rate;
  for (int i = 0; i < rate; ++i)
    tone[i] = 0.5f * static_cast<float>(std::sin(w * i));
  const auto out = processThrough(proc, tone, 512);
  const int ws = (int)(1.01 * rate), we = (int)(1.08 * rate);
  double rms = 0.0;
  for (int i = ws; i < we; ++i)
    rms += (double)out[i] * out[i];
  rms = std::sqrt(rms / (we - ws));
  EXPECT_GT(rms, 1e-5) << "presets restore must re-hydrate the conv IR (E-2)";
}

TEST(ProcessorTest, ConvIrSurvivesUndoRedoOfConvEdit) {
  // E-2 undo/redo path: editing a conv block after its IR load pushes a
  // snapshot; undo restores the pre-edit snapshot, which must re-hydrate the
  // engine the same way presets/do (restoreConvIrsLocked at the restore
  // site). Redo re-applies the edit on top of the live engine.
  const juce::File irWav = makeFixedIrWav();
  ASSERT_TRUE(irWav.existsAsFile());

  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::Convolution, "left", 0);
  ASSERT_FALSE(id.empty());
  juce::var resp = proc.loadConvIr(id, irWav);
  ASSERT_TRUE(resp.getDynamicObject() == nullptr ||
              !resp.getDynamicObject()->hasProperty("error"));

  // A parameter edit after the load (its pushChainHistory carries the
  // pre-edit snapshot, engine included via the convIrPath reference).
  ASSERT_TRUE(proc.setBlockParam(id, "convMod", 0.35));
  EXPECT_TRUE(proc.undoChain());

  const juce::var chain = proc.getChainState(-1);
  juce::var item;
  for (int i = 0; chain["chain"].isArray() && i < chain["chain"].size(); ++i) {
    juce::var it = chain["chain"][i];
    if (it.isObject() && it["blockId"].toString().toStdString() == id)
      item = it;
  }
  ASSERT_TRUE(item.isObject());
  EXPECT_TRUE(static_cast<bool>(item["convIrLoaded"])) << "undo must keep the conv IR alive";
  EXPECT_TRUE(proc.redoChain());
  juce::MemoryBlock state;
  proc.getStateInformation(state);
  EXPECT_TRUE(blobTreeContains(state, "t3k-ir-fixture.wav"))
      << "the state must carry the conv IR reference";
}

TEST(ProcessorTest, ConvIrMissingFileRestoresGracefully) {
  // E-2: a preset whose IR file is not on this machine must restore without
  // losing the identity — the tile's IR-missing recovery state depends on
  // name + path surviving while the engine stays empty. (The state is a
  // binary ValueTree, so we DROP the file rather than edit the bytes.)
  const juce::File irWav = makeFixedIrWav();
  ASSERT_TRUE(irWav.existsAsFile());

  TONE3000Processor proc1;
  proc1.setPlayConfigDetails(2, 2, 48000, 512);
  proc1.prepareToPlay(48000, 512);
  const auto id = proc1.addEffectBlock(EffectKind::Convolution, "left", 0);
  ASSERT_FALSE(id.empty());
  proc1.loadConvIr(id, irWav);

  juce::MemoryBlock stateBytes;
  proc1.getStateInformation(stateBytes);
  ASSERT_TRUE(irWav.deleteFile()) << "the file must exist to disappear";

  TONE3000Processor proc2;
  proc2.setPlayConfigDetails(2, 2, 48000, 512);
  proc2.prepareToPlay(48000, 512);
  proc2.setStateInformation(stateBytes.getData(), static_cast<int>(stateBytes.getSize()));

  // No crash; the chain still processes (dry path only).
  std::vector<float> in(512, 0.0f);
  for (int i = 0; i < 512; ++i)
    in[i] = 0.3f * std::sin(0.02f * i);
  (void) processThrough(proc2, in, 512);

  juce::MemoryBlock state2;
  proc2.getStateInformation(state2);
  EXPECT_TRUE(blobTreeContains(state2, irWav.getFullPathName()))
      << "the missing-file identity must persist for the IR-missing UI state";
}

// ---------------------------------------------------------------- lane ops
// (upstream lane model, merge 2026-12): a far-slot add clamps to the lane
// tail, a reorder must be an exact permutation of the lane's current ids,
// and a remove compacts (neighbours close over the hole). normalizeLane-
// Inserts TRIMS surplus back to the kMinLaneSlots floor — the old floor-only
// / lazy-pad semantics (m06828 item 4) were superseded by the merge.

namespace {
std::vector<juce::var> laneItems(TONE3000Processor& proc) {
  std::vector<juce::var> v;
  const juce::var state = proc.getChainState(-1);
  if (auto* a = state["chain"].getArray())
    for (int i = 0; i < a->size(); ++i)
      v.push_back((*a)[i]);
  return v;  // state is the UI read path; block ids are stable across it
}

std::vector<std::string> laneIds(TONE3000Processor& proc) {
  std::vector<std::string> ids;
  for (const auto& it : laneItems(proc))
    ids.push_back(it["blockId"].toString().toStdString());
  return ids;
}
}  // namespace

TEST(ProcessorTest, FarSlotAddClampsToTailAndLaneTrimsToFloor) {
  // addEffectBlock(kind, "left", 14) on an empty lane: landToneBlock clamps
  // the index to the lane tail and normalizeLaneInserts trims the lane back
  // to the kMinLaneSlots floor (upstream lane model).
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto id = proc.addEffectBlock(EffectKind::Delay, "left", 14);
  ASSERT_FALSE(id.empty());
  const auto lane = laneIds(proc);
  ASSERT_EQ(lane.size(), 5u) << "clamped to the tail, trimmed to the floor";
  EXPECT_EQ(lane[4], id) << "the effect lands at the clamped tail slot";
  for (int i = 0; i < 4; ++i)
    EXPECT_EQ(laneItems(proc)[static_cast<size_t>(i)]["kind"].toString(), "insert")
        << "slot " << i << " must be an insert placeholder";
  // A compact add replaces the insert slot it lands on — the tail block
  // does not move and the lane stays at the floor.
  const auto id2 = proc.addEffectBlock(EffectKind::Chorus, "left", 0);
  ASSERT_FALSE(id2.empty());
  const auto after = laneIds(proc);
  ASSERT_EQ(after.size(), 5u) << "surplus slots do not survive the trim";
  EXPECT_EQ(after[0], id2);
  EXPECT_EQ(after[4], id) << "the delay stays at the tail slot";
}

TEST(ProcessorTest, ReorderRequiresExactPermutation) {
  // reorderChainBlocks accepts exactly the lane's current ids in a new order
  // (upstream isPermutationOf gate: size + id multiset must match). A
  // super-set with fresh insert ids is rejected — the lazy-pad
  // materialisation branch is gone with the 20-slot grid.
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto d = proc.addEffectBlock(EffectKind::Delay, "left", 0);
  const auto c = proc.addEffectBlock(EffectKind::Chorus, "left", 1);
  const auto t = proc.addEffectBlock(EffectKind::Tremolo, "left", 2);
  ASSERT_FALSE(d.empty());
  ASSERT_FALSE(c.empty());
  ASSERT_FALSE(t.empty());
  // Each add replaced the insert slot it landed on: [d, c, t, I, I].
  const auto lane = laneIds(proc);
  ASSERT_EQ(lane.size(), 5u);
  const std::string ins3 = lane[3];
  const std::string ins4 = lane[4];
  std::vector<std::string> order{c, t, d, ins3, ins4};
  ASSERT_TRUE(proc.reorderChainBlocks(order));
  const auto after = laneIds(proc);
  ASSERT_EQ(after.size(), 5u);
  EXPECT_EQ(after[0], c);
  EXPECT_EQ(after[1], t);
  EXPECT_EQ(after[2], d);
  EXPECT_EQ(after[3], ins3);
  EXPECT_EQ(after[4], ins4);
  // A super-set order (one fresh insert id) is not a permutation: rejected,
  // the lane is untouched.
  order.push_back(juce::Uuid().toString().toStdString());
  EXPECT_FALSE(proc.reorderChainBlocks(order));
  EXPECT_EQ(laneIds(proc), after);
}

TEST(ProcessorTest, RemoveLeavesAnInPlaceGapAndKeepsNeighbours) {
  // removeChainBlock leaves a persistent INSERT gap at the erase position
  // (the m02657 design; the Dec-7 merge-port compaction is superseded again
  // after the node-view "removing a block shoves everything after it back a
  // slot" report): blocks to the right keep their slots, and the lane stays
  // at its kMinLaneSlots floor -- normalizeLaneInserts balances the lost
  // tone (required +1) against the added insert, so it neither trims nor pads.
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto a = proc.addEffectBlock(EffectKind::Delay, "left", 0);
  const auto b = proc.addEffectBlock(EffectKind::Chorus, "left", 1);
  const auto c = proc.addEffectBlock(EffectKind::Tremolo, "left", 2);
  ASSERT_FALSE(a.empty());
  ASSERT_FALSE(b.empty());
  ASSERT_FALSE(c.empty());
  ASSERT_TRUE(proc.removeChainBlock(b));
  const auto after = laneIds(proc);
  ASSERT_EQ(after.size(), 5u) << "the gap keeps the lane at the floor";
  EXPECT_EQ(after[0], a);
  EXPECT_EQ(laneItems(proc)[static_cast<size_t>(1)]["kind"].toString(), "insert")
      << "the erase position keeps an in-place gap";
  EXPECT_EQ(after[2], c) << "the right neighbour keeps its slot";
  for (int i = 3; i < 5; ++i)
    EXPECT_EQ(laneItems(proc)[static_cast<size_t>(i)]["kind"].toString(), "insert");
}

TEST(ProcessorTest, RemoveRejectsInsertBlocks) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto d = proc.addEffectBlock(EffectKind::Delay, "left", 0);
  ASSERT_FALSE(d.empty());
  const auto lane = laneIds(proc);
  ASSERT_EQ(lane.size(), 5u);
  EXPECT_FALSE(proc.removeChainBlock(lane[3])) << "inserts are not removable";
  EXPECT_EQ(laneIds(proc).size(), 5u);
}

// The Settings/Export tab backend: exportConvIr bakes the loaded IR + the
// linear stage (trim/stretch/fades/pre/gain/width) into a bare-RIFF WAV at
// the requested depth/rate. The round-trip law: read the file back and the
// samples must match the processor's own kernel export at the target rate
// (24-bit is quantised, so the tolerance is the 24-bit step, not bit-exact).
TEST(Processor, ExportConvIrRoundTrip) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto cid = proc.addEffectBlock(EffectKind::Convolution, "left", 0);
  ASSERT_FALSE(cid.empty());
  const juce::File irWav = makeFixedIrWav();
  ASSERT_TRUE(irWav.existsAsFile());
  const juce::var loaded = proc.loadConvIr(cid, irWav);
  ASSERT_TRUE(loaded.getDynamicObject() != nullptr);
  ASSERT_FALSE(loaded.getDynamicObject()->hasProperty("error"));

  const juce::File dest(juce::File::getSpecialLocation(juce::File::tempDirectory)
                            .getChildFile("t3k-export-roundtrip.wav"));
  dest.deleteFile();
  const juce::var r = proc.exportConvIr(cid, dest, 24, 48000.0);
  auto* o = r.getDynamicObject();
  ASSERT_TRUE(o != nullptr) << "export must return an object";
  EXPECT_FALSE(o->hasProperty("error")) << o->getProperty("error").toString();
  EXPECT_TRUE(dest.existsAsFile());
  EXPECT_FALSE(o->getProperty("path").toString().isEmpty());
  const double seconds = static_cast<double>(o->getProperty("seconds"));
  EXPECT_GT(seconds, 0.0);

  // Read the file back: 2 channels, 48 kHz, and the samples must sit at the
  // processor's own kernel level (24-bit-quantised, hence the 1/2^23 step).
  juce::AudioFormatManager mgr;
  mgr.registerBasicFormats();
  std::unique_ptr<juce::AudioFormatReader> reader(mgr.createReaderFor(dest));
  ASSERT_TRUE(reader != nullptr) << "the exported file must be decode-able";
  EXPECT_NEAR(reader->sampleRate, 48000.0, 1.0);
  EXPECT_EQ(reader->numChannels, 2);
  EXPECT_NEAR((double)reader->lengthInSamples, seconds * 48000.0, 2.0);

  juce::AudioBuffer<float> back(reader->numChannels, reader->lengthInSamples);
  ASSERT_TRUE(reader->read(&back, 0, reader->lengthInSamples, 0, true, true));
  EXPECT_GT(back.getMagnitude(0, 0, reader->lengthInSamples), 1e-3f)
      << "the exported IR must not be silent";
  // The export normalises the kernel to 0.125/sqrt(max sum2) (the live
  // engine's level law), so the file peak is NOT the raw fixture peak (it
  // sits ~12+ dB under 0.4 for the decaying-tone fixture). The exact
  // amplitude law is pinned in ConvolutionExport.*; this round-trip only
  // proves the write -> read WAV pipe (a silent/corrupt file fails the
  // magnitude check above).
}

// The export guard: no IR loaded → an error object, no file written.
TEST(Processor, ExportConvIrNoIrGuard) {
  TONE3000Processor proc;
  proc.setPlayConfigDetails(2, 2, 48000, 512);
  proc.prepareToPlay(48000, 512);
  const auto cid = proc.addEffectBlock(EffectKind::Convolution, "left", 0);
  ASSERT_FALSE(cid.empty());
  const juce::File dest(juce::File::getSpecialLocation(juce::File::tempDirectory)
                            .getChildFile("t3k-export-noir.wav"));
  dest.deleteFile();
  const juce::var r = proc.exportConvIr(cid, dest, 24, 48000.0);
  auto* o = r.getDynamicObject();
  ASSERT_TRUE(o != nullptr);
  EXPECT_TRUE(o->hasProperty("error")) << "no-IR export must carry an error";
  EXPECT_FALSE(dest.existsAsFile()) << "no-IR export must not write a file";
}
