#include "NamEngine.h"
// The vendored baked-latency measurement (plugin/docs/model-latency.md).
// Header-only, namespace namlat; the loader-thread probe below is its only
// in-tree consumer.
#include "../docs/model-latency/nam_latency.h"
#include "NAM/slimmable.h"
#include "RtWorkerPool.h"
#include "StageProfiler.h"
#include <atomic>
#include <cmath>
#include <stdexcept>

NamEngine::NamEngine(std::vector<std::unique_ptr<nam::DSP>> modelInstances, int factor,
                     int voiceCount)
    : instances(std::move(modelInstances)), oversampleFactor(factor), voices(voiceCount) {
  if (instances.empty())
    throw std::invalid_argument("NamEngine needs at least one model instance");
  for (const auto& instance : instances) {
    if (instance == nullptr)
      throw std::invalid_argument("NAM model cannot be null");
  }
  if (factor < 1)
    throw std::invalid_argument("NamEngine oversampling factor must be >= 1");
  if (voices < 1 || voices > kMaxVoices)
    throw std::invalid_argument("NamEngine voice count must be 1 or 2");
  const auto count = static_cast<int>(instances.size());
  if (count % voices != 0)
    throw std::invalid_argument("NamEngine instance count must be a multiple of the voice count");
  phases = count / voices;
  if (phases != 1 && phases != factor)
    throw std::invalid_argument("NamEngine phases per voice must be 1 or the oversampling factor");
  // The flat voice × phase fork publishes one job per instance.
  if (count > RtWorkerPool::kMaxJobs)
    throw std::invalid_argument("NamEngine instance count exceeds the worker pool's job limit");

  // Informational only; the chain domain runs the model at the chain rate
  // regardless (the loader logs a warning on mismatch).
  try {
    modelSampleRate = primary().GetExpectedSampleRate();
  } catch (...) {
    modelSampleRate = kChainBaseSampleRate;
  }
}

// Feed a model in slices of the size it was prepared for (models stream
// statefully, so slicing is exact).
static void processInSlices(nam::DSP& model, NAM_SAMPLE* input, NAM_SAMPLE* output, int frames) {
  for (int offset = 0; offset < frames; offset += NamEngine::kMaxInstanceBlockSize) {
    NAM_SAMPLE* inputPtrs[] = {input + offset};
    NAM_SAMPLE* outputPtrs[] = {output + offset};
    model.process(inputPtrs, outputPtrs,
                  juce::jmin(NamEngine::kMaxInstanceBlockSize, frames - offset));
  }
}

void NamEngine::prepare(int newMaxBlockSize) {
  maxBlockSize = newMaxBlockSize;

  const auto slotCount = instances.size();
  // +1: a carried phase offset can hand one phase an extra frame when a
  // defensive slice isn't divisible by the phase count.
  const size_t perPhaseCapacity = static_cast<size_t>(maxBlockSize) / static_cast<size_t>(phases) + 1;
  slotInputs.assign(slotCount, std::vector<double>(perPhaseCapacity));
  slotOutputs.assign(slotCount, std::vector<double>(perPhaseCapacity));
  phaseFrames.assign(static_cast<size_t>(phases), 0);
  phaseOffset = 0;

  resetInstancesToPreparedState();

  isPrepared = true;
}

// The exact per-instance state prepare() leaves behind: a fresh reset +
// prewarm at the prepared size, then the slimmable tier re-applied. Shared
// by prepare() and runOutputSanityCheck() (which dirties the instances with
// its burst and must hand them back clean).
void NamEngine::resetInstancesToPreparedState() {
  const size_t perPhaseCapacity =
      static_cast<size_t>(maxBlockSize) / static_cast<size_t>(phases) + 1;
  for (auto& instance : instances) {
    instance->ResetAndPrewarm(
        instanceSampleRate(), juce::jmin(static_cast<int>(perPhaseCapacity), kMaxInstanceBlockSize));

    // SlimmableContainer / SlimmableWavenet: after max buffer size is set on the
    // root DSP, SetSlimmableSize re-selects the active tier and ResetAndPrewarms
    // it (see NAM render tools and NeuralAmpModelerCore tests). Without this,
    // container models can stay on a stale or uninitialized sub-path.
    if (auto* slimmable = dynamic_cast<nam::SlimmableModel*>(instance.get()))
      slimmable->SetSlimmableSize(requestedSlimmableSize);
  }
}

bool NamEngine::runOutputSanityCheck() {
  if (!isPrepared || maxBlockSize < 1) {
    throw std::runtime_error("NamEngine must be prepared before processing");
  }

  // Deterministic burst: 128 samples of silence, then 128 held at +0.5 DC.
  // A step rather than more silence: a truncated/wrong-length weight stream
  // can render finite garbage on a steady input and only blow up on a
  // transition, and the gate's verdict is finiteness either way. 256 samples
  // is one instance block; it is fed in slices no larger than the size the
  // instances were prepared for (the same discipline process() follows), so
  // this never exercises a model's oversized-call resize path.
  constexpr int kBurstSamples = 256;
  const size_t perPhaseCapacity =
      static_cast<size_t>(maxBlockSize) / static_cast<size_t>(phases) + 1;
  const int preparedSize = juce::jmin(static_cast<int>(perPhaseCapacity), kMaxInstanceBlockSize);

  std::vector<NAM_SAMPLE> input(kBurstSamples, 0.0);
  for (int i = kBurstSamples / 2; i < kBurstSamples; ++i)
    input[static_cast<size_t>(i)] = 0.5;
  std::vector<NAM_SAMPLE> output(kBurstSamples, 0.0);

  bool allFinite = true;
  for (auto& instance : instances) {
    for (int offset = 0; offset < kBurstSamples; offset += preparedSize) {
      const int frames = juce::jmin(preparedSize, kBurstSamples - offset);
      NAM_SAMPLE* inputPtrs[] = {input.data() + offset};
      NAM_SAMPLE* outputPtrs[] = {output.data() + offset};
      instance->process(inputPtrs, outputPtrs, frames);
    }
    for (NAM_SAMPLE sample : output) {
      if (!std::isfinite(sample)) {
        allFinite = false;
        break;
      }
    }
    if (!allFinite)
      break;
  }

  // The burst dirtied every instance's history; hand them back exactly as
  // prepare() left them (win or lose) so a passing engine starts live audio
  // from the same clean prewarmed state an ungated load would.
  resetInstancesToPreparedState();
  return allFinite;
}

NamEngine::LatencyProbe NamEngine::runLatencyProbe(double chainRate) {
  if (!isPrepared)
    throw std::runtime_error("NamEngine::runLatencyProbe called before prepare()");

  // The doc's linear-sweep recipe (plugin/docs/model-latency.md): 100 ms of
  // -20 dBFS sweep through the engine's own process() path, cross-correlated
  // against the excitation. cfg.sampleRate is the CHAIN rate, so the lag the
  // probe reports is in chain-domain samples — the unit the dry delay line
  // consumes — at any oversampling factor. Everything else stays at the
  // header's catalog-validated defaults (blockSize 256, +-10 ms window,
  // lobeTolerance 1.1); warmupSeconds stays 0 because prepare()'s prewarm
  // already ran the instances, same as for the sanity burst.
  namlat::Config cfg;
  cfg.sampleRate = chainRate;

  // The header's own recommendation when only one analyzer is wanted: the
  // time-domain cross-correlation of the sweep (99.8% catalog agreement vs.
  // 97.9% for GCC-PHAT; the sweep is white, so the correlation IS the
  // model's small-signal impulse response).
  juce::AudioBuffer<float> capture(1, cfg.blockSize);
  const namlat::Result result = namlat::measureTimeDomain(
      [&](const double* in, double* out, int n) {
        float* dst = capture.getWritePointer(0);
        for (int i = 0; i < n; ++i)
          dst[i] = static_cast<float>(in[i]);
        // Mono, no pool: voice 0 only (every voice is the same model, and
        // the probe runs on the loader thread where forking is pointless).
        process(capture, nullptr, Voices::One);
        for (int i = 0; i < n; ++i)
          out[i] = static_cast<double>(dst[i]);
      },
      cfg);

  // The capture dirtied every instance's history; hand them back exactly as
  // prepare() left them (win or lose), like runOutputSanityCheck.
  resetInstancesToPreparedState();

  LatencyProbe probe;
  probe.measured = result.ok;
  probe.latencySamples = result.latencySamples;
  probe.inverted = result.inverted;
  probe.peakRatio = result.peakRatio;
  probe.lobeRatio = result.lobeRatio;
  probe.ambiguous = result.ambiguous;
  return probe;
}

void NamEngine::setSlimmableSize(double val) {
  requestedSlimmableSize = juce::jlimit(0.0, 1.0, val);
  if (!isPrepared)
    return;
  for (auto& instance : instances) {
    if (auto* slimmable = dynamic_cast<nam::SlimmableModel*>(instance.get()))
      slimmable->SetSlimmableSize(requestedSlimmableSize);
  }
}

// Fork the (voice, phase) jobs across the pool, or run them serially. Both
// process() paths funnel through here so the fork geometry has one copy (see
// the header comment): each job touches only its own instance and buffers, so
// any schedule produces the same bits as the serial loop below. Exceptions
// can't cross threads, so a job traps its own and the joiner rethrows once
// all jobs are done; the caller's RT failure handling (disable the block,
// log off-thread) works exactly as for a serial throw.
void NamEngine::runSlotJobs(int jobCount, const int* framesByJob, RtWorkerPool* pool) {
  if (pool != nullptr && jobCount > 1) {
    struct SlotJob {
      nam::DSP* model;
      NAM_SAMPLE* input;
      NAM_SAMPLE* output;
      int frames;
      std::atomic<bool>* failed;
    };
    std::atomic<bool> jobFailed{false};
    jassert(jobCount <= RtWorkerPool::kMaxJobs);  // enforced by the constructor
    SlotJob jobs[RtWorkerPool::kMaxJobs];
    void* ctxs[RtWorkerPool::kMaxJobs];
    for (int job = 0; job < jobCount; ++job) {
      const auto slot = static_cast<size_t>(job);
      jobs[job] = {instances[slot].get(), slotInputs[slot].data(), slotOutputs[slot].data(),
                   framesByJob[job], &jobFailed};
      ctxs[job] = &jobs[job];
    }
    pool->forkJoin(
        [](void* ctx) {
          auto& j = *static_cast<SlotJob*>(ctx);
          if (j.frames <= 0)
            return;
          T3K_PROFILE_STAGE("NamPhase");
          try {
            processInSlices(*j.model, j.input, j.output, j.frames);
          } catch (...) {
            j.failed->store(true, std::memory_order_release);
          }
        },
        ctxs, jobCount);
    if (jobFailed.load(std::memory_order_acquire))
      throw std::runtime_error("NAM phase processing failed");
  } else {
    for (int job = 0; job < jobCount; ++job) {
      const int frames = framesByJob[job];
      if (frames <= 0)
        continue;
      const auto slot = static_cast<size_t>(job);
      processInSlices(*instances[slot], slotInputs[slot].data(), slotOutputs[slot].data(), frames);
    }
  }
}

void NamEngine::process(juce::AudioBuffer<float>& buffer, RtWorkerPool* pool, Voices voiceMode) {
  T3K_PROFILE_STAGE("NamModel");
  if (!isPrepared || maxBlockSize < 1) {
    throw std::runtime_error("NamEngine must be prepared before processing");
  }

  const int numSamples = buffer.getNumSamples();
  const int numChannels = buffer.getNumChannels();

  // Which voices run, and which reach the output. Channel 0 always has
  // voice 0. Voice 1 owns channel 1 only when asked (Two), on a two-voice
  // engine, with a stereo buffer; while warming it runs on channel 0's
  // input and its output is dropped. Every other combination is the classic
  // mono path (voice 0, then fan out), so a single-voice engine is
  // unaffected by the mode and a two-voice engine never processes a
  // mirrored channel twice for nothing.
  const bool twoVoices = voiceMode == Voices::Two && voices > 1 && numChannels > 1;
  const bool warming = voiceMode == Voices::Warming && voices > 1;
  const int activeVoices = (twoVoices || warming) ? 2 : 1;
  const int outputVoices = twoVoices ? 2 : 1;
  const int jobCount = activeVoices * phases;

  // Single-phase early-out: the default rig (oversampling off, mono chain)
  // is the hottest path in the plugin, and with one phase the generic
  // per-sample bookkeeping cannot change a single output bit — the phase
  // walk degenerates (phaseOffset is pinned to 0 because (0 + chunk) % 1 ==
  // 0, slotIndex(v, 0) == v, every frame lands in the voice's one slot in
  // order), so the deinterleave/reinterleave reduce to straight slot fills
  // and the phaseFrames/frames/phase-wrap work is skipped entirely. Same
  // static_cast<double>/<float> conversions, same slot order, same
  // processInSlices calls as the generic path: bit-identical by
  // construction, pinned against it by
  // NamEngineTest.SinglePhaseEarlyOutMatchesGenericWalk (the test-only
  // setter forces the generic branch on a one-phase engine). One load and
  // branch per process() call, nothing per sample.
  const bool singlePhaseWalk = (phases == 1) && !forceGenericPhaseWalkForTesting;

  // NAM models are mono: each active voice processes its own channel.
  // Buffers larger than the prepared size are run in prepared-size slices
  // (models stream statefully, so slicing is exact); throwing here would
  // permanently disable the block when a startup prepare races the host's
  // actual block size.
  for (int offset = 0; offset < numSamples; offset += maxBlockSize) {
    const int chunk = juce::jmin(maxBlockSize, numSamples - offset);

    if (singlePhaseWalk) {
      // Deinterleave == straight float → double slot fills (the
      // compiler-vectorizable form of the generic path's phase walk). A
      // warming voice 1 reads channel 0 like the generic path does.
      for (int v = 0; v < activeVoices; ++v) {
        const float* channel = buffer.getReadPointer(twoVoices ? v : 0) + offset;
        double* slot = slotInputs[static_cast<size_t>(v)].data();
        for (int i = 0; i < chunk; ++i)
          slot[static_cast<size_t>(i)] = static_cast<double>(channel[i]);
      }

      // Every active job carries the whole chunk; phaseFrames would hold
      // exactly these counts.
      int framesByJob[RtWorkerPool::kMaxJobs];
      for (int job = 0; job < jobCount; ++job)
        framesByJob[job] = chunk;
      runSlotJobs(jobCount, framesByJob, pool);

      // Reinterleave == straight double → float slot copies. A warming
      // voice's output goes nowhere.
      for (int v = 0; v < outputVoices; ++v) {
        float* channel = buffer.getWritePointer(v) + offset;
        const double* slot = slotOutputs[static_cast<size_t>(v)].data();
        for (int i = 0; i < chunk; ++i)
          channel[static_cast<size_t>(i)] = static_cast<float>(slot[static_cast<size_t>(i)]);
      }

      // phaseOffset needs no update: (0 + chunk) % 1 == 0 is exactly what
      // the generic walk's bookkeeping would leave behind.
      continue;
    }

    // Deinterleave each active channel into its voice's per-phase streams
    // (single phase = one stream = a straight copy). This doubles as the
    // float → double conversion. Both voices see the same phase walk, so
    // phaseFrames is computed once from voice 0.
    std::fill(phaseFrames.begin(), phaseFrames.end(), 0);
    for (int v = 0; v < activeVoices; ++v) {
      const float* channel = buffer.getReadPointer(twoVoices ? v : 0) + offset;
      int phase = phaseOffset;
      int frames[RtWorkerPool::kMaxJobs] = {};
      for (int i = 0; i < chunk; ++i) {
        slotInputs[static_cast<size_t>(slotIndex(v, phase))][static_cast<size_t>(frames[phase]++)] =
            static_cast<double>(channel[i]);
        if (++phase == phases)
          phase = 0;
      }
      if (v == 0)
        for (int p = 0; p < phases; ++p)
          phaseFrames[static_cast<size_t>(p)] = frames[p];
    }

    int framesByJob[RtWorkerPool::kMaxJobs];
    for (int v = 0; v < activeVoices; ++v)
      for (int p = 0; p < phases; ++p)
        framesByJob[static_cast<size_t>(slotIndex(v, p))] = phaseFrames[static_cast<size_t>(p)];
    runSlotJobs(jobCount, framesByJob, pool);

    // Reinterleave each voice back onto its channel (and convert to float).
    // A warming voice's output goes nowhere.
    for (int v = 0; v < outputVoices; ++v) {
      float* channel = buffer.getWritePointer(v) + offset;
      int phase = phaseOffset;
      int frames[RtWorkerPool::kMaxJobs] = {};
      for (int i = 0; i < chunk; ++i) {
        channel[i] = static_cast<float>(
            slotOutputs[static_cast<size_t>(slotIndex(v, phase))][static_cast<size_t>(frames[phase]++)]);
        if (++phase == phases)
          phase = 0;
      }
    }

    phaseOffset = (phaseOffset + chunk) % phases;
  }

  // Mono path: fan voice 0's result out to the other channels. With two
  // voices channel 1 already carries voice 1's output and is left alone.
  for (int ch = outputVoices; ch < numChannels; ++ch) {
    buffer.copyFrom(ch, 0, buffer, 0, 0, numSamples);
  }
}
