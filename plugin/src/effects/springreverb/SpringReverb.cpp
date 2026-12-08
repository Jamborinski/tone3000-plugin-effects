#include "SpringReverb.h"

#include "FastWaveTables.h"

#include <cmath>

namespace fw = t3k::fastwave;

namespace {
// size 0..1 -> base delay length in samples (linear; the tail comes from the
// feedback, so a modest base length gives a long spring).
double sizeToSamples(double n) {
  return SpringReverb::kMinDelaySamples +
         n * (SpringReverb::kMaxDelaySamples - SpringReverb::kMinDelaySamples);
}
// pitch 0..1 -> semitones (-32..+32), then the delay-length pitch scale.
double pitchToSemitones(double n) { return n * 64.0 - 32.0; }
// coils 0..1 -> 1..7
int coilsFromNorm(double n) {
  int c = static_cast<int>(std::lround(n * (SpringReverb::kMaxCoils - 1))) + 1;
  return juce::jlimit(1, SpringReverb::kMaxCoils, c);
}
// stages 0..1 -> 1..256
int stagesFromNorm(double n) {
  int s = static_cast<int>(std::lround(n * (SpringReverb::kMaxStages - 1))) + 1;
  return juce::jlimit(1, SpringReverb::kMaxStages, s);
}
}  // namespace

//==============================================================================
// SpringLine
//==============================================================================
void SpringReverb::SpringLine::prepare(double sampleRate, int maxDelay,
                                       int maxDensity) {
  juce::dsp::ProcessSpec spec;
  spec.sampleRate = sampleRate;
  spec.maximumBlockSize = 1024;
  spec.numChannels = 1;

  delay.setMaximumDelayInSamples(maxDelay);
  delay.prepare(spec);

  densityDelay.setMaximumDelayInSamples(maxDensity);
  densityDelay.prepare(spec);

  reset();
}

void SpringReverb::SpringLine::reset() {
  delay.reset();
  densityDelay.reset();
  lfoPhase = 0.0f;
  dampingMem = 0.0f;
  hpMem = 0.0f;
  lastOut = 0.0f;
  for (auto& a : allpasses)
    a.mem = 0.0f;
  std::memset(coeffs.data(), 0, sizeof(float) * coeffs.size());
}

float SpringReverb::SpringLine::process(float in, float feedback, float lfoRate,
                                        double sr) {
  // --- LFO (branch-free wrap) ---
  // Phase increment in cycles-per-sample: lfoRate is Hz, so divide by the
  // sample rate. (The old `lfoRate * sr` jumped the phase 48000x too far
  // each sample, wrapping to a pseudorandom value per sample; the resulting
  // random modDelay then indexed past the 6000-sample coil delay line -- a
  // latent heap OOB.)
  const float lfoIncrement = lfoRate / static_cast<float>(sr);
  lfoPhase += lfoIncrement;
  lfoPhase -= static_cast<float>(std::floor(lfoPhase));
  // sinPhase takes cycles in [0,1) -- the floor wrap above guarantees it.
  // (Wavetable sine, FastWaveTables.h: max abs error 1.2e-6 vs std::sin.)
  const float lfo = fw::sinPhase(lfoPhase);

  // --- Modulated delay tap (clamped to a safe range) ---
  const float modDelay =
      juce::jlimit(1.0f, maxSafeDelay, targetDelay + lfo * targetDepth);

  // --- Feedback + DC block (the spring's high-frequency "splash" control) ---
  const float feedbackSig = lastOut * feedback;
  hpMem += 0.06f * (feedbackSig - hpMem);
  const float inner = in + feedbackSig - hpMem;

  // --- Delay line ---
  delay.pushSample(0, inner);
  float out = delay.popSample(0, modDelay);

  // --- Density comb (pre-diffusion smear) ---
  const float delayOut = densityDelay.popSample(0);
  const float y = out + densityB1 * delayOut;
  densityDelay.pushSample(0, y);
  out = delayOut - densityB1 * y;

  // --- Allpass dispersion chain ---
  for (int i = 0; i < numStages; ++i)
    out = allpasses[static_cast<size_t>(i)].process(
        out, coeffs[static_cast<size_t>(i)]);

  // --- Damping (one-pole low-pass) ---
  dampingMem += dampingCoeff * (out - dampingMem);
  out = dampingMem;

  // --- Soft saturation (the spring's metallic drive) ---
  // (tanhSat: FastWaveTables.h table tanh, max abs error 1.5e-6 vs std::tanh
  // over [-8,8], clamped tails.)
  out = fw::tanhSat(out * 1.2f);

  lastOut = out;
  return out;
}

//==============================================================================
// SpringReverb
//==============================================================================
const char* SpringReverb::modeName(int mode) {
  static const char* names[kNumModes] = {"Standard", "Tape"};
  return names[juce::jlimit(0, kNumModes - 1, mode)];
}

void SpringReverb::prepare(double sampleRate) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;

  // Headroom: the LFO depth can push the tap a fraction past baseDelay_, so
  // size the delay lines a little larger than the max base length.
  const int maxDelay = SpringReverb::kDelayCapacity;

  for (auto& s : springs_)
    s.prepare(sampleRate_, maxDelay, SpringReverb::kDensityMaxSamples);

  randomizeSprings();
  setParams(params_);
}

void SpringReverb::reset() {
  for (auto& s : springs_)
    s.reset();
}

void SpringReverb::setLane(int lane) { lane_ = (lane > 0) ? 1 : 0; }

void SpringReverb::setParams(const Params& p) {
  params_ = p;
  // Clamp every stored param to 0..1 (the round-trip gate's clamp range).
  params_.size = juce::jlimit(kMinParam, kMaxParam, p.size);
  params_.resonance = juce::jlimit(kMinParam, kMaxParam, p.resonance);
  params_.damping = juce::jlimit(kMinParam, kMaxParam, p.damping);
  params_.coupling = juce::jlimit(kMinParam, kMaxParam, p.coupling);
  params_.spread = juce::jlimit(kMinParam, kMaxParam, p.spread);
  params_.pitch = juce::jlimit(kMinParam, kMaxParam, p.pitch);
  params_.coils = juce::jlimit(kMinParam, kMaxParam, p.coils);
  params_.stages = juce::jlimit(kMinParam, kMaxParam, p.stages);
  params_.modRate = juce::jlimit(kMinParam, kMaxParam, p.modRate);
  params_.modDepth = juce::jlimit(kMinParam, kMaxParam, p.modDepth);
  params_.width = juce::jlimit(kMinParam, kMaxParam, p.width);

  if (sampleRate_ <= 0.0)
    return;  // not prepared yet; process() is a no-op until prepare().

  activeCoils_ = coilsFromNorm(params_.coils);
  stages_ = stagesFromNorm(params_.stages);
  baseDelay_ = sizeToSamples(params_.size);
  // pitch: -32..+32 semitones -> delay-length scale (lower = longer/deeper).
  pitchScale_ = std::pow(2.0, -pitchToSemitones(params_.pitch) / 12.0);
  const float pitchDampingOffset = static_cast<float>((pitchScale_ - 1.0) * 0.15);

  // Feedback: resonance 0..1 -> 0..~1.05 (a little self-oscillation headroom),
  // minus a coupling-dependent bleed (more coupling = more inter-coil energy,
  // so pull the per-coil feedback down to stay stable).
  constexpr double kResonanceScale = 1.05;
  feedback_ = static_cast<float>(juce::jlimit(
      0.0, 1.2, params_.resonance * kResonanceScale -
                    params_.coupling * 0.05));
  xCouple_ = static_cast<float>(params_.coupling * 0.15);

  // Tape mode: a small, dark, fast spring character. Reshape the derived
  // constants so the per-coil targets below pick them up.
  if (params_.mode >= 1) {
    baseDelay_ = juce::jlimit(400.0, 800.0, baseDelay_ * 0.40);
    feedback_ = juce::jlimit(0.70f, 0.88f, feedback_);
    activeCoils_ = juce::jlimit(2, 3, activeCoils_);
    // Diffusion stays live in tape mode (the anti-metallic control); the null
    // sweep bounded the safe allpass depth to 24 stages, so map the 0..1 param
    // linearly onto 0..24 instead of the mode-0 1..256 scale.
    stages_ = juce::jlimit(0, 24,
                           static_cast<int>(std::lround(params_.stages * 24.0)));
  }

  // Modulation: rate 0..1 -> 0..100 Hz (quadratic: slow at the low end);
  // depth 0..1 -> a fraction (0..0.5) of the base delay. Tape mode forces the
  // per-coil delay modulation off: the wobble read as a "modulated" spring,
  // and the reference recipe uses zero modulation.
  if (params_.mode >= 1) {
    lfoRate_ = 0.0f;
    lfoDepth_ = 0.0f;
  } else {
    lfoRate_ = static_cast<float>(params_.modRate * params_.modRate * 100.0);
    lfoDepth_ = static_cast<float>(params_.modDepth * 0.5);
  }

  // Per-coil level normalization (keep the sum in range as coils are added).
  normFactor_ = static_cast<float>(
      1.2 / (1.0 + std::sqrt(static_cast<double>(activeCoils_)) * 0.4));

  // The density comb delay is fixed at the original's defaults, scaled by
  // pitch (deeper pitch = longer smear), alternating A/B per coil.
  constexpr double kDensityA = 223.0;  // the original's "Pre-Diffuse"
  constexpr double kDensityB = 307.0;  // the original's "Tank-Diffuse"

  const int safeCoils = juce::jmin(activeCoils_, SpringReverb::kMaxCoils);
  const float invCoilCount = (safeCoils > 1) ? 1.0f / (safeCoils - 1) : 1.0f;
  const float effectiveDamping = static_cast<float>(
      juce::jlimit(0.0, 0.99, params_.damping + pitchDampingOffset));

  for (int c = 0; c < SpringReverb::kMaxCoils; ++c) {
    auto& s = springs_[static_cast<size_t>(c)];

    s.numStages = stages_;
    s.dampingCoeff = 1.0f - effectiveDamping;

    // Spread: the coil lengths fan out around the base length.
    float spreadFactor = 1.0f;
    if (safeCoils > 1) {
      const float spreadOffset = static_cast<float>(c) * invCoilCount;
      spreadFactor = 1.0f + (spreadOffset - 0.5f) * static_cast<float>(params_.spread) * 0.15f;
    }
    // Clamp the derived delays to the allocated capacity so the pitch scale
    // can never push a read tap past the delay-line size (JUCE asserts on an
    // out-of-range or non-positive delay).
    const int cap = SpringReverb::kDelayCapacity - 1;
    s.targetDelay = static_cast<float>(juce::jlimit(
        1.0, static_cast<double>(cap), baseDelay_ * pitchScale_ * spreadFactor));
    s.targetDepth = static_cast<float>(baseDelay_ * lfoDepth_ * pitchScale_);
    s.maxSafeDelay = static_cast<float>(juce::jlimit(
        static_cast<double>(s.targetDelay), static_cast<double>(cap),
        baseDelay_ * pitchScale_ * 1.5 + 1.0));

    // Density comb delay (A/B alternating per coil), pitch-scaled.
    const double baseDens = (c & 1) ? kDensityB : kDensityA;
    s.densityDelay.setDelay(static_cast<float>(juce::jlimit(
        1.0, static_cast<double>(SpringReverb::kDensityMaxSamples - 1),
        baseDens * pitchScale_)));

    // Cache this coil's dispersion coefficients (its randomized allpass curve).
    for (int i = 0; i < SpringReverb::kMaxStages; ++i)
      s.coeffs[static_cast<size_t>(i)] = allCoilCoeffs_[static_cast<size_t>(c)][static_cast<size_t>(i)];
  }
}

int SpringReverb::latencySamples() const {
  // Like the other model-less effects, the spring sum is a WET blend against
  // the untouched dry: the internal delay lines don't shift the dry path, so
  // the block reports zero sample latency.
  return 0;
}

void SpringReverb::randomizeSprings() {
  // Each coil gets a gently curved allpass-coefficient profile with a little
  // per-stage variance -- the "Random Allpass" character of the original.
  const int numStages = SpringReverb::kMaxStages;
  const float invNumStages = 1.0f / static_cast<float>(numStages - 1);

  allCoilCoeffs_.assign(SpringReverb::kMaxCoils,
                        std::vector<float>(numStages, 0.7f));
  for (int c = 0; c < SpringReverb::kMaxCoils; ++c) {
    for (int i = 0; i < numStages; ++i) {
      const float norm = static_cast<float>(i) * invNumStages;
      const float normSq = norm * norm;
      const float curve = 0.65f + 0.3f * normSq;
      const float variance = random_.nextFloat() * 0.04f - 0.02f;
      allCoilCoeffs_[static_cast<size_t>(c)][static_cast<size_t>(i)] =
          juce::jlimit(0.1f, 0.95f, curve + variance);
    }
  }
}

void SpringReverb::reseedSprings(uint32_t seed) {
  random_.setSeed(seed);
  randomizeSprings();
}

void SpringReverb::process(juce::AudioBuffer<float>& buffer) {
  if (sampleRate_ <= 0.0 || activeCoils_ <= 0)
    return;

  const int numChannels = buffer.getNumChannels();
  const int numSamples = buffer.getNumSamples();
  const int safeCoils = juce::jmin(activeCoils_, SpringReverb::kMaxCoils);
  const bool isStereo = numChannels > 1;
  // In a mono buffer (stereo-chain lane) the two coil groups still split by
  // the lane hint so the two lanes stay wide; in a 2-channel buffer the split
  // is the usual L/R.
  const bool stereoOut = isStereo;

  auto* outL = buffer.getWritePointer(0);
  auto* outR = (numChannels > 1) ? buffer.getWritePointer(1) : nullptr;

  const float fb = feedback_;
  const float xc = xCouple_ * (lane_ > 0 ? -1.0f : 1.0f);  // lane phase flips the couple
  const float lfoR = lfoRate_;
  const float norm = normFactor_;
  // Width: an M/S reshape of the wet stereo sum (same law as RetroReverb):
  // g = 2*width, so 0.5 = unity (g = 1, bit-identical), 0 = mono (g = 0),
  // 1 = extended (g = 2). Mono buffers have no side component: no-op there.
  const float wg = static_cast<float>(params_.width * 2.0);
  constexpr float kInputDrive = 0.75f;  // the tank drive (the original's 0.5*1.5)

  for (int i = 0; i < numSamples; ++i) {
    const float inL = outL[i];
    const float inR = outR ? outR[i] : inL;
    const float driveIn = fw::tanhSat((inL + inR) * kInputDrive);

    float sumL = 0.0f;
    float sumR = 0.0f;

    for (int c = 0; c < safeCoils; ++c) {
      auto& spring = springs_[static_cast<size_t>(c)];
      const int prevIdx = (c == 0) ? (safeCoils - 1) : (c - 1);
      const float coupled =
          driveIn + springs_[static_cast<size_t>(prevIdx)].lastOut * xc;
      const float out = spring.process(coupled, fb, lfoR, sampleRate_);

      if (stereoOut) {
        if (c & 1)
          sumR += out;
        else
          sumL += out;
      } else {
        // Mono buffer: sum all coils into the single channel.
        sumL += out;
      }
    }

    outL[i] = sumL * norm;
    if (outR) {
      float r = sumR * norm;
      float l = outL[i];
      if (wg != 1.0f) {
        const float mid = 0.5f * (l + r);
        const float side = 0.5f * (l - r);
        l = mid + wg * side;
        r = mid - wg * side;
        outL[i] = l;
      }
      outR[i] = r;
    }
  }
}
