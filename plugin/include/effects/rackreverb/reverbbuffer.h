//------------------------------------------------------------------------
// Rack Reverb DSP core: stereo reverb on a 24/48 kHz internal line rate with
// 12 parallel combs (4..12 active), 2 series allpasses, 5 early-reflection
// patterns, per-comb hf-damp in feedback and 12-bit TPDF quantization.
//
// tone3000 extensions (same modification approach as the WetDelayBuffer):
// parameterised A/D bit depth (setBitDepth), dither floor blend (setNoise),
// switchable 24/48 kHz internal rate (setInternalRate), output filter
// cutoffs (setOutputFilters), input drive (setDrive), comb delay modulation
// (setCombModulation), in-loop low-end damping, input DC-block, L/R comb
// delay asymmetry, per-comb-count wet trim and per-mode parameter morphing
// (one-pole glide of the nine engine-driving values, see processStereo).
//------------------------------------------------------------------------

#pragma once

// Relative include (not -I-resolved): guarantees resolution for tools that
// parse this header without the full per-effect include path set.
#include "../spring/SpringTankMath.h"

#include <vector>
#include <algorithm>
#include <array>
#include <cassert>
#include <cstring>
#include <cmath>
#include <cstdint>
#include <random>

namespace wetverbbuf {

//------------------------------------------------------------------------
// tone3000 (audit A4): the engine's C1 output saturator -- the house
// saturateWet shape (RetroReverb's pattern, copied not cross-included):
// identity to +-2.0 (the old hard-clamp bound, so renders inside the bound
// are bit-identical), tanh knee above it asymptoting to +-2.5, slope 1 at
// the join. Replaces the hard +-2.0 clamp that fed a sharp corner to the
// dither/quantizer.
//------------------------------------------------------------------------
inline float saturateWet(float x)
{
    const float ax = std::fabs(x);
    if (ax <= 2.0f) return x;
    return std::copysign(2.0f + 0.5f * std::tanh((ax - 2.0f) * 2.0f), x);
}

//------------------------------------------------------------------------
// OnePoleFilter - Simple 1st-order (6 dB/oct) filter
//------------------------------------------------------------------------
class OnePoleFilter
{
public:
    enum class Type { LowPass, HighPass };
    
    OnePoleFilter() : z1(0.0f), type(Type::LowPass), coefficient(0.0f) {}
    
    void setCoefficients(double sampleRate, double cutoffHz, Type filterType)
    {
        type = filterType;
        double omega = 2.0 * 3.14159265358979323846 * cutoffHz / sampleRate;
        coefficient = static_cast<float>(1.0 - std::exp(-omega));
    }
    
    void setCoefficient(float coef, Type filterType)
    {
        coefficient = coef;
        type = filterType;
    }
    
    float process(float input)
    {
        float output;
        if (type == Type::LowPass)
        {
            output = coefficient * input + (1.0f - coefficient) * z1;
        }
        else
        {
            float lpf = coefficient * input + (1.0f - coefficient) * z1;
            output = input - lpf;
        }
        z1 = output;
        return output;
    }
    
    void reset() { z1 = 0.0f; }
    
private:
    float z1;
    Type type;
    float coefficient;
};

//------------------------------------------------------------------------
// BiquadLP - second-order RBJ-cookbook lowpass (bilinear-transform
// prewarped; Butterworth response at Q = 1/sqrt(2)). Transposed-direct-
// form-2 states. Used by the hi-fi branch's steep AA/reconstruct stages
// (audit Wave E); armLP() is only valid while fc < fs/2 (w0 < pi) --
// HiFiSteepLP clamps the corner so the pair is unconditionally stable.
//------------------------------------------------------------------------
class BiquadLP
{
public:
    BiquadLP() : b0(0.0f), b1(0.0f), b2(0.0f), a1(0.0f), a2(0.0f),
                 s1(0.0f), s2(0.0f) {}

    void armLP(double sampleRate, double cutoffHz, double Q)
    {
        const double w0 = 2.0 * 3.14159265358979323846 * cutoffHz / sampleRate;
        const double cs = std::cos(w0);
        const double alpha = std::sin(w0) / (2.0 * Q);
        const double a0 = 1.0 + alpha;
        b0 = static_cast<float>((1.0 - cs) * 0.5 / a0);
        b1 = static_cast<float>((1.0 - cs) / a0);
        b2 = b0;
        a1 = static_cast<float>(-2.0 * cs / a0);
        a2 = static_cast<float>((1.0 - alpha) / a0);
    }

    float process(float input)
    {
        const float output = b0 * input + s1;
        s1 = b1 * input - a1 * output + s2;
        s2 = b2 * input - a2 * output;
        return output;
    }

    void reset() { s1 = 0.0f; s2 = 0.0f; }

private:
    float b0, b1, b2, a1, a2;
    float s1, s2;
};

//------------------------------------------------------------------------
// HiFiSteepLP - two cascaded BiquadLP stages (fourth order, 24 dB/octave)
// for the hi-fi branch's steep anti-alias / reconstruct path (audit Wave
// E). arm() clamps the corner to 0.475 * fs: w0 <= 0.95*pi keeps
// alpha >= 0.11 (a2 <= 0.80), so the cascade is stable at ANY host rate;
// at every real rate >= 50.5 kHz the clamp never engages (fc = fcTarget).
//------------------------------------------------------------------------
class HiFiSteepLP
{
public:
    void arm(double sampleRate, double fcTarget)
    {
        const double fc = std::min(fcTarget, 0.475 * sampleRate);
        constexpr double kButterworthQ = 0.7071067811865476;  // 1/sqrt(2)
        s1.armLP(sampleRate, fc, kButterworthQ);
        s2.armLP(sampleRate, fc, kButterworthQ);
    }

    float process(float input) { return s2.process(s1.process(input)); }
    void reset() { s1.reset(); s2.reset(); }

private:
    BiquadLP s1, s2;
};

//------------------------------------------------------------------------
// LinearResampler - the proven working resampler (shared with the rack-
// delay line), proven in production
//------------------------------------------------------------------------
class LinearResampler
{
public:
    LinearResampler() : phase(0.0), lastSample(0.0f) {}
    
    void reset()
    {
        phase = 0.0;
        lastSample = 0.0f;
    }
    
    // Downsample from higher rate to lower rate
    int downsample(const float* input, int inputSamples,
                   float* output, int maxOutputSamples,
                   double inputRate, double outputRate)
    {
        double ratio = inputRate / outputRate;
        int outCount = 0;
        
        for (int i = 0; i < inputSamples && outCount < maxOutputSamples; ++i)
        {
            float currentSample = input[i];
            
            while (phase < 1.0 && outCount < maxOutputSamples)
            {
                float t = static_cast<float>(phase);
                output[outCount++] = lastSample + t * (currentSample - lastSample);
                phase += ratio;
            }
            
            phase -= 1.0;
            lastSample = currentSample;
        }
        
        return outCount;
    }
    
    // Upsample from lower rate to higher rate
    int upsample(const float* input, int inputSamples,
                 float* output, int outputSamples,
                 double inputRate, double outputRate)
    {
        double ratio = inputRate / outputRate;
        int inIndex = 0;
        
        for (int i = 0; i < outputSamples; ++i)
        {
            // Linear interpolation between samples
            //
            // FIX 1 (2026-08-26): clamp the interpolation coefficient.
            // When a block starves, the loop below exits with `phase` still
            // >= 1, and this line then extrapolates past the input instead of
            // blending between two samples. Clamped it degrades to a
            // sample-and-hold, which sits far below the 12-bit noise floor.
            double p = phase;
            if (p < 0.0) p = 0.0;
            else if (p > 1.0) p = 1.0;
            float t = static_cast<float>(p);

            float currentSample = (inIndex < inputSamples) ? input[inIndex] : lastSample;
            output[i] = lastSample + t * (currentSample - lastSample);

            phase += ratio;
            while (phase >= 1.0 && inIndex < inputSamples)
            {
                lastSample = input[inIndex++];
                phase -= 1.0;
            }
        }

        if (inIndex > 0 && inIndex <= inputSamples)
            lastSample = input[inIndex - 1];

        // FIX 2 (2026-08-26): wrap the leftover phase back into [0,1).
        // Each block asks for slightly more input than the downsampler
        // produced, and the old code let that shortfall accumulate, so `phase`
        // grew without bound and the overshoot worsened the longer the plugin
        // ran - which is why the biggest spikes always landed late in a render.
        // Every block returns exactly outputSamples regardless, so no rate is
        // lost by dropping the debt.
        if (phase >= 1.0 || phase < 0.0)
            phase -= std::floor(phase);

        return outputSamples;
    }
    
private:
    double phase;
    float lastSample;
};

//------------------------------------------------------------------------
// DelayLine - Simple circular buffer
//------------------------------------------------------------------------
class DelayLine
{
public:
    DelayLine() : writePos(0), delayLength(1) {}
    
    void prepare(int maxDelaySamples)
    {
        buffer.resize(maxDelaySamples + 1, 0.0f);
        writePos = 0;
    }
    
    void setDelay(int delaySamples)
    {
        delayLength = std::max(1, std::min(delaySamples, static_cast<int>(buffer.size()) - 1));
    }
    
    float read() const
    {
        int readPos = writePos - delayLength;
        if (readPos < 0) readPos += static_cast<int>(buffer.size());
        return buffer[readPos];
    }
    
    void write(float sample)
    {
        buffer[writePos] = sample;
        writePos++;
        if (writePos >= static_cast<int>(buffer.size())) writePos = 0;
    }
    
    void reset()
    {
        std::fill(buffer.begin(), buffer.end(), 0.0f);
        writePos = 0;
    }
    
private:
    std::vector<float> buffer;
    int writePos;
    int delayLength;
};

//------------------------------------------------------------------------
// CombFilter - Schroeder comb with LPF in feedback
//------------------------------------------------------------------------
class CombFilter
{
public:
    CombFilter() : writePos(0), delayLength(1), dampingState(0.0f),
                   inLoopHpState(0.0f) {}
    
    void prepare(int maxDelaySamples)
    {
        buffer.resize(maxDelaySamples + 1, 0.0f);
        writePos = 0;
        dampingState = 0.0f;
        inLoopHpState = 0.0f;
    }
    
    void setDelay(int delaySamples)
    {
        delayLength = std::max(1, std::min(delaySamples, static_cast<int>(buffer.size()) - 1));
    }
    
    float process(float input, float feedback, float dampingCoef, float hpCoef)
    {
        int readPos = writePos - delayLength;
        if (readPos < 0) readPos += static_cast<int>(buffer.size());
        float delayed = buffer[readPos];

        // LPF in feedback path
        dampingState = dampingCoef * delayed + (1.0f - dampingCoef) * dampingState;

        // tone3000: 1-pole high-pass in the feedback path (in-loop low-end
        // damping). hpCoef carries the ~20 Hz DC floor, so long decays
        // can't ring up DC/sub-bass mud.
        inLoopHpState = hpCoef * dampingState + (1.0f - hpCoef) * inLoopHpState;
        dampingState = dampingState - inLoopHpState;

        // Write to buffer with safety clamp
        float fbSample = input + dampingState * feedback;
        if (!(fbSample > -4.0f && fbSample < 4.0f)) fbSample = 0.0f;
        buffer[writePos] = fbSample;
        writePos++;
        if (writePos >= static_cast<int>(buffer.size())) writePos = 0;

        return delayed;
    }
    
    void reset()
    {
        std::fill(buffer.begin(), buffer.end(), 0.0f);
        writePos = 0;
        dampingState = 0.0f;
        inLoopHpState = 0.0f;
    }
    
private:
    std::vector<float> buffer;
    int writePos;
    int delayLength;
    float dampingState;
    float inLoopHpState;   // tone3000: in-loop low-end damping state
};

//------------------------------------------------------------------------
// AllpassFilter - For diffusion
//------------------------------------------------------------------------
class AllpassFilter
{
public:
    AllpassFilter() : writePos(0), delayLength(1) {}
    
    void prepare(int maxDelaySamples)
    {
        buffer.resize(maxDelaySamples + 1, 0.0f);
        writePos = 0;
    }
    
    void setDelay(int delaySamples)
    {
        delayLength = std::max(1, std::min(delaySamples, static_cast<int>(buffer.size()) - 1));
    }
    
    float process(float input, float feedback)
    {
        int readPos = writePos - delayLength;
        if (readPos < 0) readPos += static_cast<int>(buffer.size());
        float delayed = buffer[readPos];
        float output = -feedback * input + delayed;
        buffer[writePos] = input + feedback * output;
        writePos++;
        if (writePos >= static_cast<int>(buffer.size())) writePos = 0;
        return output;
    }
    
    void reset()
    {
        std::fill(buffer.begin(), buffer.end(), 0.0f);
        writePos = 0;
    }
    
private:
    std::vector<float> buffer;
    int writePos;
    int delayLength;
};

//------------------------------------------------------------------------
// EarlyReflectionTap - Single tap definition for early reflections
//------------------------------------------------------------------------
struct EarlyReflectionTap
{
    float delayMs;      // Delay time in milliseconds
    float gainL;        // Left channel gain
    float gainR;        // Right channel gain
};

//------------------------------------------------------------------------
// EarlyReflectionBuffer - Multitapped delay line for early reflections
//   (separate from DelayLine since we need multi-tap reads)
//------------------------------------------------------------------------
class EarlyReflectionBuffer
{
public:
    static constexpr int MAX_TAPS = 8;
    
    EarlyReflectionBuffer() : writePos(0), bufferSize(0), numTaps(0) {}
    
    void prepare(int maxDelaySamples)
    {
        bufferSize = maxDelaySamples + 1;
        buffer.resize(bufferSize, 0.0f);
        bufferR.resize(bufferSize, 0.0f);  // tone3000 (audit C3): R-channel line
        writePos = 0;
        for (int i = 0; i < MAX_TAPS; i++) {
            tapFilterStateL[i] = 0.0f;
            tapFilterStateR[i] = 0.0f;
        }
    }
    
    // tone3000 (audit C3): per-tap darkening slope -- tap i's one-pole LPF
    // coef = 0.95 - slope*i. The default 0.05 reproduces the historical fixed
    // ramp exactly (0.95, 0.90, ... 0.60 at 8 taps). The clamp keeps the
    // one-pole stable for arbitrary re-voiced slopes: coef <= 0 would make
    // (1 - coef) >= 1 and the filter state run away.
    void setTaps(const EarlyReflectionTap* taps, int count, double sampleRate, float slope)
    {
        numTaps = std::min(count, MAX_TAPS);
        for (int i = 0; i < numTaps; ++i)
        {
            tapDelaySamples[i] = std::max(1, static_cast<int>(taps[i].delayMs * sampleRate / 1000.0));
            tapDelaySamples[i] = std::min(tapDelaySamples[i], bufferSize - 1);
            tapGainL[i] = taps[i].gainL;
            tapGainR[i] = taps[i].gainR;
            // Per-tap LPF: first tap nearly transparent, later taps progressively darker
            // coef=0.95 → ~11kHz, coef=0.55 → ~4kHz at 24kHz sample rate
            const float coef = 0.95f - slope * static_cast<float>(i);
            tapFilterCoef[i] = std::max(0.05f, std::min(0.99f, coef));
        }
    }
    
    // tone3000 (audit C3): PER-CHANNEL write -- the L line feeds the L tap
    // filters, the R line the R tap filters, so a hard-panned input drives
    // one channel's early taps only (the early field follows the input image,
    // like the C1 comb feed). A mono input with the 1-sample pre-delay bank
    // skew reproduces the old mono-sourced early render: outL bit-identical,
    // outR the old output delayed one sample.
    void writeStereo(float sampleL, float sampleR)
    {
        buffer[writePos] = sampleL;
        bufferR[writePos] = sampleR;
        writePos++;
        if (writePos >= bufferSize) writePos = 0;
    }
    
    void processToStereo(float& outL, float& outR)
    {
        outL = 0.0f;
        outR = 0.0f;
        for (int i = 0; i < numTaps; ++i)
        {
            int readPos = writePos - tapDelaySamples[i];
            if (readPos < 0) readPos += bufferSize;
            // tone3000 (audit C3): per-channel tap reads -- each channel's
            // one-pole sees its own line (was: the same mono sample for both).
            const float sampleL = buffer[readPos];
            const float sampleR = bufferR[readPos];
            
            float filteredL = tapFilterCoef[i] * sampleL + (1.0f - tapFilterCoef[i]) * tapFilterStateL[i];
            float filteredR = tapFilterCoef[i] * sampleR + (1.0f - tapFilterCoef[i]) * tapFilterStateR[i];
            tapFilterStateL[i] = filteredL;
            tapFilterStateR[i] = filteredR;
            
            outL += filteredL * tapGainL[i];
            outR += filteredR * tapGainR[i];
        }
    }
    
    void reset()
    {
        std::fill(buffer.begin(), buffer.end(), 0.0f);
        std::fill(bufferR.begin(), bufferR.end(), 0.0f);
        writePos = 0;
        for (int i = 0; i < MAX_TAPS; i++) {
            tapFilterStateL[i] = 0.0f;
            tapFilterStateR[i] = 0.0f;
        }
    }
    
private:
    std::vector<float> buffer;
    std::vector<float> bufferR;  // tone3000 (audit C3): R-channel delay line
    int writePos;
    int bufferSize;
    int numTaps;
    int tapDelaySamples[MAX_TAPS];
    float tapGainL[MAX_TAPS];
    float tapGainR[MAX_TAPS];
    float tapFilterCoef[MAX_TAPS];
    float tapFilterStateL[MAX_TAPS];
    float tapFilterStateR[MAX_TAPS];
};

//------------------------------------------------------------------------
// Early reflection patterns for each reverb program
//------------------------------------------------------------------------
enum class ReverbProgram { Room = 0, Plate, Hall, Cathedral, Ambient, Count };

struct EarlyReflectionPattern
{
    int numTaps;
    EarlyReflectionTap taps[EarlyReflectionBuffer::MAX_TAPS];
};

// Defined in reverbbuffer.cpp
extern const EarlyReflectionPattern EARLY_REFLECTION_PATTERNS[7];

//------------------------------------------------------------------------
// tone3000: FdnDiffuser - 64-line Feedback Delay Network (Moorer-style),
// the Cathedral mode's diffusion stage. Each line is a first-order IIR
// allpass with a 1-sample delay state,
//     y[n] = x[n-1] + g[i] * (x[n] - y[n-1])        (|g[i]| < 1),
// and the lines are cross-connected in a RING: line i's input is the mean
// of its neighbours' previous outputs (i-1, i+1, wrapping). One LCG-seeded
// pass fills the 64 g[i] values identically on every prepare(), so renders
// are deterministic/reproducible. The output is the 64-line mean (1/64).
// level-0 gate: when the caller's fdnLevel is 0 this stage is neither
// updated nor read (bit-identity).
//------------------------------------------------------------------------
class FdnDiffuser
{
public:
    static constexpr int LINES = 64;
    // tone3000 (Hall family uniqueness pass A): per-tap LFO wobble on the
    // 64 read pointers. 8 multi-sine LFOs (2 incommensurate sines each),
    // one per 8-line group, rates spread 8-18 Hz. The wobble moves each line's
    // read position by 2-4 samples @24 kHz (4-8 @48 kHz) around the base
    // 1-sample tap, giving the tail a slow "swell" character. Gated by
    // lfoLevel_ (0 = off: read at exactly 1, LFOs never advance, bit-identical
    // to the pre-LFO FDN).
    static constexpr int kLfoGroups = 8;
    static constexpr int kLineDelay = 16;  // per-line delay-line size

    // tone3000 (CPU): the per-sample LFO frame, computed ONCE per processed
    // sample and shared by both FDN chains. fdnL_/fdnR_ carry BIT-IDENTICAL
    // LFO state -- the same prepare(rate) derivation (identical internalRate_
    // for both), phases start 0.0f in prepare and reset (both reset),
    // setFdnLfoLevel sets both instances identically, and the phase advance
    // is input-independent with both process calls adjacent under one gate --
    // so the two instances' 8 wobble values are bit-equal every sample and
    // one computation feeds both chains exactly (bit-identical to computing
    // it per instance). readPos[g] is a pure function of wobble[g] (the same
    // lround + clamps the per-line code ran 64x per channel): hoisted here
    // it runs once per group instead of 128x per sample.
    struct LfoFrame {
        float wobble[kLfoGroups] = {0};   // lfoLevel_ * lfoMaxDepth_ * ms
        int readPos[kLfoGroups] = {1};    // clamp(1 + lround(wobble))
    };
    
    FdnDiffuser() { generateGains(g_); }
    
    // Deterministic g-table: the fixed-seed LCG (Numerical Recipes
    // constants) yields 24-bit fractions mapped to [-0.9, 0.9); identical
    // on every construction/prepare, so renders are reproducible.
    static void generateGains(std::array<float, LINES>& g)
    {
        uint32_t s = 0x9E3779B9u;
        for (int i = 0; i < LINES; ++i)
        {
            s = s * 1664525u + 1013904223u;
            const float u = static_cast<float>(s >> 9) /
                            static_cast<float>(1u << 23);
            g[static_cast<size_t>(i)] = (2.0f * u - 1.0f) * 0.9f;
        }
    }
    
    // tone3000: set the LFO wobble level (0 = off / bit-identical, 1 = full).
    // The caller (ReverbBuffer::setFdnLfoLevel) passes the per-mode value.
    void setLfoLevel(float s) { lfoLevel_ = std::max(0.0f, std::min(1.0f, s)); }
    
    // Advance this instance's per-group LFO phases by one internal sample
    // and fill the frame (wobble + clamped read positions). Call EXACTLY
    // ONCE per processed sample on ONE instance (fdnL_) and share the frame
    // with both chains: the instances' LFO state is bit-identical (see
    // LfoFrame), so a single phase advance reproduces what both instances'
    // advances produced before, bit-for-bit. fdnR_'s phase state is unused
    // from the shared call site on (reset()/prepare() still clear it).
    // The lfoLevel_ == 0 gate is preserved: phases only advance when the
    // level is > 0, and the wobble lands on exact zeros.
    void fillLfoFrame(LfoFrame& frame)
    {
        if (lfoLevel_ > 0.0f)
        {
            for (int g = 0; g < kLfoGroups; ++g)
            {
                lfoP0_[static_cast<size_t>(g)] += lfoI0_[static_cast<size_t>(g)];
                if (lfoP0_[static_cast<size_t>(g)] >= kTwoPi)
                    lfoP0_[static_cast<size_t>(g)] -= kTwoPi;
                lfoP1_[static_cast<size_t>(g)] += lfoI1_[static_cast<size_t>(g)];
                if (lfoP1_[static_cast<size_t>(g)] >= kTwoPi)
                    lfoP1_[static_cast<size_t>(g)] -= kTwoPi;
                const float ms = 0.5f * (std::sin(lfoP0_[static_cast<size_t>(g)])
                                       + std::sin(lfoP1_[static_cast<size_t>(g)]));
                frame.wobble[g] = lfoLevel_ * lfoMaxDepth_ * ms;
            }
        }
        else
        {
            for (int g = 0; g < kLfoGroups; ++g)
                frame.wobble[g] = 0.0f;
        }
        // Group scalars: the per-line wobbleSamp/readPos computation, run
        // once per group. lround on the same float value returns the same
        // int (non-finite inputs stay implementation-defined EXACTLY as the
        // per-line code left them -- same call sequence per value).
        for (int g = 0; g < kLfoGroups; ++g)
        {
            const int wobbleSamp =
                static_cast<int>(std::lround(frame.wobble[g]));
            int readPos = 1 + wobbleSamp;
            if (readPos < 1) readPos = 1;
            if (readPos > kLineDelay - 1) readPos = kLineDelay - 1;
            frame.readPos[g] = readPos;
        }
    }

    // One internal-rate sample through the 64-line ring FDN, reading its LFO
    // state from the shared frame (fillLfoFrame). The input is injected into
    // line 0 (the standard FDN convention); the output is the mean of all 64
    // line outputs (extra diffusion, 1/64 scale). Reference per-chain kernel
    // (processStereoPair interleaves the two chains with the same op order).
    float process(float in, const LfoFrame& frame)
    {
        float out = 0.0f;
        for (int i = 0; i < LINES; ++i)
        {
            const int im1 = (i + LINES - 1) & (LINES - 1);  // LINES is a power of two
            const int ip1 = (i + 1) & (LINES - 1);
            const int grp = i >> 3;  // 8 lines per group

            // Read position: 1 + wobble (wobble = 0 when lfoLevel_ == 0).
            const int readPos = frame.readPos[static_cast<size_t>(grp)];
            
            // Ring coupling: line i is fed by neighbours' previous outputs.
            const float yPrevIm1 = yLine_[static_cast<size_t>(im1)].read(readPos);
            const float yPrevIp1 = yLine_[static_cast<size_t>(ip1)].read(readPos);
            float x = 0.5f * (yPrevIm1 + yPrevIp1);
            if (i == 0) x += in;
            // First-order allpass (delay-line states, read at the wobbled position).
            const float xPrevI = xLine_[static_cast<size_t>(i)].read(readPos);
            const float yPrevI = yLine_[static_cast<size_t>(i)].read(readPos);
            const float y = xPrevI +
                            g_[static_cast<size_t>(i)] * (x - yPrevI);
            xLine_[static_cast<size_t>(i)].write(x);
            yLine_[static_cast<size_t>(i)].write(y);
            out += y;
        }
        return out * (1.0f / LINES);
    }

    // tone3000 (CPU): the interleaved pair kernel -- both serial 64-line
    // chains in ONE loop. A line's input reads line i-1's CURRENT-sample
    // output only WITHIN its own chain, so the two chains share no state
    // and interleaving their statements lets the CPU overlap the two
    // serial-latency dependency chains (~64-deep float adds each) instead
    // of running them back-to-back. BIT-IDENTITY: each chain's per-line op
    // sequence is EXACTLY process()'s (same ops, same order, same values --
    // chains are independent), the out += y accumulation keeps the
    // i = 0..LINES-1 order per chain, and the 1/64 scale is unchanged;
    // plain scalar statements only (no FMA contraction is possible on the
    // baseline ISA -- the rackreverb TUs never carry -march/-fast-math).
    // The LfoFrame comes from ONE fillLfoFrame call (fdnL_'s state is
    // shared; see the LfoFrame note).
    static void processStereoPair(FdnDiffuser& left, FdnDiffuser& right,
                                  float inL, float inR,
                                  float& outL, float& outR,
                                  const LfoFrame& frame)
    {
        // The interleaved L/R state updates only stay bit-identical to two
        // sequential process() calls on DISTINCT chain objects; a same-object
        // call would read its own just-written L outputs as R inputs.
        assert(&left != &right);
        float accL = 0.0f;
        float accR = 0.0f;
        for (int i = 0; i < LINES; ++i)
        {
            const int im1 = (i + LINES - 1) & (LINES - 1);  // LINES is a power of two
            const int ip1 = (i + 1) & (LINES - 1);
            const int grp = i >> 3;  // 8 lines per group

            // Read position: 1 + wobble (wobble = 0 when lfoLevel_ == 0).
            const int readPos = frame.readPos[static_cast<size_t>(grp)];

            // L chain (process()'s per-line sequence, verbatim).
            const float yPrevIm1L = left.yLine_[static_cast<size_t>(im1)].read(readPos);
            const float yPrevIp1L = left.yLine_[static_cast<size_t>(ip1)].read(readPos);
            float xL = 0.5f * (yPrevIm1L + yPrevIp1L);
            if (i == 0) xL += inL;
            const float xPrevIL = left.xLine_[static_cast<size_t>(i)].read(readPos);
            const float yPrevIL = left.yLine_[static_cast<size_t>(i)].read(readPos);
            const float yL = xPrevIL +
                             left.g_[static_cast<size_t>(i)] * (xL - yPrevIL);
            left.xLine_[static_cast<size_t>(i)].write(xL);
            left.yLine_[static_cast<size_t>(i)].write(yL);
            accL += yL;

            // R chain (the same sequence on the sibling instance).
            const float yPrevIm1R = right.yLine_[static_cast<size_t>(im1)].read(readPos);
            const float yPrevIp1R = right.yLine_[static_cast<size_t>(ip1)].read(readPos);
            float xR = 0.5f * (yPrevIm1R + yPrevIp1R);
            if (i == 0) xR += inR;
            const float xPrevIR = right.xLine_[static_cast<size_t>(i)].read(readPos);
            const float yPrevIR = right.yLine_[static_cast<size_t>(i)].read(readPos);
            const float yR = xPrevIR +
                             right.g_[static_cast<size_t>(i)] * (xR - yPrevIR);
            right.xLine_[static_cast<size_t>(i)].write(xR);
            right.yLine_[static_cast<size_t>(i)].write(yR);
            accR += yR;
        }
        outL = accL * (1.0f / LINES);
        outR = accR * (1.0f / LINES);
    }
    
    void prepare(double sampleRate)
    {
        generateGains(g_);
        // Build per-group 2-sine LFOs at rates spread 8-18 Hz.
        const float tp = kTwoPi;
        const float rateF = static_cast<float>(sampleRate);
        // Max wobble depth in samples: 4 @24k, 8 @48k.
        lfoMaxDepth_ = 4.0f * static_cast<float>(sampleRate / 24000.0);
        for (int g = 0; g < kLfoGroups; ++g)
        {
            const float hz = 8.0f + 10.0f * static_cast<float>(g)
                            / static_cast<float>(kLfoGroups - 1);
            lfoI0_[static_cast<size_t>(g)] = tp * hz / rateF;
            lfoI1_[static_cast<size_t>(g)] = tp * hz * 1.37f / rateF;
            lfoP0_[static_cast<size_t>(g)] = 0.0f;
            lfoP1_[static_cast<size_t>(g)] = 0.0f;
        }
        reset();
    }
    
    void reset()
    {
        for (auto& d : xLine_) d.clear();
        for (auto& d : yLine_) d.clear();
        for (int g = 0; g < kLfoGroups; ++g)
        {
            lfoP0_[static_cast<size_t>(g)] = 0.0f;
            lfoP1_[static_cast<size_t>(g)] = 0.0f;
        }
    }
    
private:
    static constexpr float kTwoPi = 6.28318530718f;
    
    // Small circular delay line (replaces the 1-sample xPrev_/yPrev_ states).
    // read(1) returns the value written in the previous sample, matching the
    // old 1-sample state exactly (bit-identical at lfoLevel_ == 0).
    struct LineDelay
    {
        std::array<float, kLineDelay> buf{};
        int w = 0;
        void write(float x) { buf[static_cast<size_t>(w)] = x; ++w; if (w >= kLineDelay) w = 0; }
        float read(int pos) const { int rp = w - pos; if (rp < 0) rp += kLineDelay; return buf[static_cast<size_t>(rp)]; }
        void clear() { std::fill(buf.begin(), buf.end(), 0.0f); w = 0; }
    };
    
    std::array<float, LINES> g_{};      // per-line allpass coefficients
    std::array<LineDelay, LINES> xLine_{};  // x state per line (16-sample delay)
    std::array<LineDelay, LINES> yLine_{};  // y state per line (16-sample delay)
    
    // Per-group 2-sine LFOs (8 groups, one per 8-line block).
    float lfoP0_[kLfoGroups] = {0};
    float lfoP1_[kLfoGroups] = {0};
    float lfoI0_[kLfoGroups] = {0};
    float lfoI1_[kLfoGroups] = {0};
    float lfoMaxDepth_ = 4.0f;   // max wobble in samples (4 @24k, 8 @48k)
    float lfoLevel_ = 0.0f;      // 0 = off (bit-identical), 1 = full
};

//------------------------------------------------------------------------
// tone3000: HallTank - the modulated Dattorro figure-eight tank, the real
// "Hall" mode (mode 5) diffusion stage. Ported from the in-house
// Dattorro tank to the engine's 24/48 kHz internal rate and float state
// (self-contained: its own random-walk + multi-sine LFOs and the Catmull-Rom
// read, no external DSP dependency).
//
// Topology kept from the source: two cross-coupled (figure-8) tanks; each is
// a modulated allpass (ap1) -> delay1 -> a 12-AP density cascade -> a static
// allpass (ap2) -> delay2. The left tank's output feeds the right tank's
// input and vice versa (the figure-8). Every main delay's read tap is
// wandered by an INDEPENDENT random-walk LFO, and the four delay LFOs run at
// per-line rate offsets in the 0.86-1.15 x spread (the Ocean pattern) so the
// lines never move as one "single chorus". On top, a very slow, shallow
// multi-sine "mode-smear" LFO on the tank delays gives the 480L-style tail
// movement. The output is a 7-tap signed stereo sum read from the interior
// of both tanks (natural L/R decorrelation).
//
// level-0 gate: when the caller's hallTankLevel is 0 this stage is neither
// updated nor read (bit-identity); its LFOs only advance inside process(),
// which is only called when hallTankLevel > 0.
//------------------------------------------------------------------------
class HallTank
{
public:
    static constexpr int kNumDensityAPs = 12;
    static constexpr int kNumOutputTaps = 7;

    void prepare(double sampleRate) { rate_ = sampleRate; prepared_ = true; build(); }
    void reset() { clear(); }

    // One internal-rate sample: PER-CHANNEL input (audit C1), stereo 7-tap
    // output. The left tank takes inL and the right tank inR (the figure-8
    // cross-feed between the tanks is unchanged), so the tank body follows
    // the input image instead of re-mono-ing the late sum. A mono input
    // (inL == inR content) keeps both tanks fed identically apart from the
    // caller's 1-sample pre-delay offset between the channels.
    void process(float inL, float inR, float& outL, float& outR)
    {
        if (!prepared_) { outL = 0.0f; outR = 0.0f; return; }

        // tone3000: user-driven modulation LFO (a 2nd additive layer on the 6
        // read taps; the internal random-walk + smear LFOs stay untouched).
        // Advance the shared phase ONCE per sample here (processTank runs
        // twice, once per tank, and both read the same value). depth 0 ->
        // userLfo_ = +0.0f -> x + 0.0f == x (bit-identical).
        if (userLfoRate_ > 0.0f) {
            userLfoPhase_ += userLfoRate_ / static_cast<float>(rate_);
            userLfoPhase_ -= std::floor(userLfoPhase_);
        }
        userLfo_ = (userLfoDepth_ > 0.0f)
            ? std::sin(userLfoPhase_ * 6.283185307179586f) * userLfoDepth_
            : 0.0f;

        // tone3000: save the other tank's cross-feed BEFORE this sample's
        // tanks overwrite their states (the figure-8 one-sample hand-off).
        const float rCross = R_.crossState;
        const float lCross = L_.crossState;

        processTank(L_, inL, rCross);
        processTank(R_, inR, lCross);

        // 7-tap signed stereo sum read from both tanks' interiors.
        float outLo = 0.0f;
        for (int t = 0; t < kNumOutputTaps; ++t)
            outLo += readTap(kLTap[t]) * kLTap[t].sign;
        float outRo = 0.0f;
        for (int t = 0; t < kNumOutputTaps; ++t)
            outRo += readTap(kRTap[t]) * kRTap[t].sign;

        // Normalize the 7-tap sum (1/7) + the mode's level scale so the tank
        // mixes into the comb body at a comparable level (Hall = combs + tank).
        const float scale = (1.0f / kNumOutputTaps) * levelScale_;
        outL = std::max(-4.0f, std::min(4.0f, outLo * scale));
        outR = std::max(-4.0f, std::min(4.0f, outRo * scale));
    }

    // tone3000: mode-internal level scale (the tank is mode-driven, not a
    // knob); 1.0 = the 1/7 7-tap average. Re-derived at the given rate.
    void setLevelScale(float s) { levelScale_ = std::max(0.0f, s); }

    // tone3000: per-tank figure-8 loop gain (mode-driven, not a knob). 1.0 is
    // the stock (unit-magnitude allpass + delay) loop = INFINITE sustain; a
    // value < 1 gives the mode its T60. The wrapper sets it per mode from
    // Mode.tankLoopGain (0 for the non-tank modes, whose tank is gated off). The
    // full figure-8 loop gain is loopGain_^2 (two tanks); clamped to [0, 1].
    void setLoopGain(float g) { loopGain_ = std::max(0.0f, std::min(1.0f, g)); }

    // tone3000 (modal-plate fix): per-mode delay scale (1.0 = stock / bit-
    // identical). Scales all the tank's delays (ap1, d1, d2, ap2, ap2b, and
    // the 12 density APs) by the given factor. < 1 shortens the loop period
    // so the tank's residual echo reads as reverb colouration rather than a
    // discrete delay. The buffer sizes were allocated for the unscaled
    // (larger) delays, so a scale < 1 always fits. Called by the wrapper per
    // mode from Mode.tankDelayScale.
    void setDelayScale(float s)
    {
        delayScale_ = std::max(0.05f, std::min(1.0f, s));
        if (prepared_) applyDelays();
    }

    // tone3000: user-driven modulation LFO (a 2nd additive layer on the 6
    // read taps; the internal random-walk + smear LFOs stay on). rate in Hz
    // (0 = off), depth 0..1 scaled to a max 30-sample peak (the internal
    // walk+smear already use 4.5 samples; 4.5 + 55 < kModHeadroom 64).
    // depth 0 -> +0.0f added to the taps (bit-identical).
    void setModulation(double rateHz, float depth)
    {
        userLfoRate_ = static_cast<float>(rateHz > 0.0 ? rateHz : 0.0);
        // tone3000: 55-sample peak (was 30) -- the tank read taps are long
        // (100-190 ms), so 30 smp was an inaudible wobble; 55 smp ~ 1.15 ms
        // @48k is clearly present. Capped by kModHeadroom (64) read slack.
        // depth 0 -> 0 (bit-identical).
        userLfoDepth_ = static_cast<float>(
            std::max(0.0, std::min(1.0, static_cast<double>(depth)))) * 55.0f;
    }

    // tone3000 (modal-beep ablation): test-only hooks (header-only, thread-local,
    // default = production values). The ablation test overrides these to isolate
    // the beep source; production code never sets them.
    inline static thread_local float tLfoDepthScale = 1.0f;
    inline static thread_local float tAp2Gain = 0.50f;
    inline static thread_local float tSmearDepthScale = 1.0f;
    inline static thread_local float tRateSpread = 1.0f;
    inline static thread_local float tAp2bGain = 0.50f;

private:
    static constexpr double kBaseSampleRate = 44100.0;
    static constexpr float kSafetyClip = 4.0f;

    // Catmull-Rom (cubic Hermite) fractional read with modulo wrap (matches
    // this file's size-based circular-buffer convention, not bitmasks).
    static int wrapIdx(int idx, int size)
    {
        int r = idx % size;
        if (r < 0) r += size;
        return r;
    }
    static float cubic(const float* b, int size, int idx, float f)
    {
        const float y0 = b[wrapIdx(idx - 1, size)];
        const float y1 = b[wrapIdx(idx, size)];
        const float y2 = b[wrapIdx(idx + 1, size)];
        const float y3 = b[wrapIdx(idx + 2, size)];
        const float c0 = y1;
        const float c1 = 0.5f * (y2 - y0);
        const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
        const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        return ((c3 * f + c2) * f + c1) * f + c0;
    }
    static int nextPow2(int v)
    {
        if (v <= 1) return 1;
        unsigned u = static_cast<unsigned>(v - 1);
        u |= u >> 1; u |= u >> 2; u |= u >> 4; u |= u >> 8; u |= u >> 16;
        return static_cast<int>(u + 1);
    }

    // Smoothed-step random-walk wander (bounded to +/-depth); the ported
    // Dattorro/DspUtils RandomWalkLFO (xorshift32 + smoothstep).
    struct RandLfo
    {
        void prepare(float sr, std::uint32_t seed) { rate_ = sr; state_ = seed ? seed : 0xC0FFEEu; cur_ = prev_ = tgt_ = 0.0f; ph_ = 0; setRate(1.0f); }
        void setRate(float hz) { period_ = std::max(1, static_cast<int>(rate_ / std::max(hz, 0.001f))); }
        void setDepth(float d) { depth_ = std::max(0.0f, d); }
        float next()
        {
            if (ph_ >= period_) { ph_ = 0; prev_ = cur_; tgt_ = rand() * depth_; }
            const float t = static_cast<float>(ph_) / static_cast<float>(period_);
            const float s = t * t * (3.0f - 2.0f * t);
            cur_ = prev_ + (tgt_ - prev_) * s;
            ++ph_;
            return cur_;
        }
    private:
        // Numerical-Recipes LCG (the same PRNG this file's FdnDiffuser g-table
        // uses): 24-bit fraction mapped to [-1, +1). Deterministic, decorrelated.
        float rand() {
            state_ = state_ * 1664525u + 1013904223u;
            const float u = static_cast<float>(state_ % 100000u) / 100000.0f;  // [0,1)
            return 2.0f * u - 1.0f;  // [-1,1)
        }
        float rate_ = 44100.0f, cur_ = 0, prev_ = 0, tgt_ = 0, depth_ = 0;
        int ph_ = 0, period_ = 1000;
        std::uint32_t state_ = 0xC0FFEEu;
    };

    // Two incommensurate summed sines (continuous quasi-periodic); the
    // ported DspUtils MultiSineLFO. depth 0 -> returns 0 (bit-null).
    struct SmearLfo
    {
        void prepare(float sr, std::uint32_t seed) { rate_ = sr; const float tp = 6.28318530718f; p0_ = static_cast<float>(seed & 0xFFFFu) * (1.0f / 65536.0f) * tp; p1_ = static_cast<float>((seed >> 16) & 0xFFFFu) * (1.0f / 65536.0f) * tp; setRate(1.0f); }
        void setRate(float hz) { const float tp = 6.28318530718f; const float f = std::max(hz, 0.001f); i0_ = tp * f / rate_; i1_ = tp * f * 1.37f / rate_; }
        void setDepth(float d) { depth_ = std::max(0.0f, d); }
        float next() { const float tp = 6.28318530718f; p0_ += i0_; if (p0_ >= tp) p0_ -= tp; p1_ += i1_; if (p1_ >= tp) p1_ -= tp; if (depth_ == 0.0f) return 0.0f; return depth_ * 0.5f * (std::sin(p0_) + std::sin(p1_)); }
    private:
        float rate_ = 44100.0f, p0_ = 0, p1_ = 0, i0_ = 0, i1_ = 0, depth_ = 0;
    };

    // Circular delay line (size-based wrap) with a Catmull-Rom fractional read.
    struct Delay
    {
        std::vector<float> buf;
        int w = 0, delay = 1;
        void alloc(int n) { buf.assign(static_cast<size_t>(std::max(2, n)), 0.0f); w = 0; }
        void setDelay(int d) { delay = std::max(1, d); }
        void write(float x) { buf[static_cast<size_t>(w)] = x; ++w; if (w >= static_cast<int>(buf.size())) w = 0; }
        float readInterp(float d) const
        {
            const float rp = static_cast<float>(w) - d;
            const int idx = static_cast<int>(std::floor(rp));
            return cubic(buf.data(), static_cast<int>(buf.size()), idx, rp - static_cast<float>(idx));
        }
        void clear() { std::fill(buf.begin(), buf.end(), 0.0f); w = 0; }
    };

    // Static (non-modulated) Schroeder allpass: y = x + g*d; buf = x - g*y.
    struct Ap
    {
        std::vector<float> buf;
        int w = 0, delay = 1;
        void alloc(int n) { buf.assign(static_cast<size_t>(std::max(2, n)), 0.0f); w = 0; }
        void setDelay(int d) { delay = std::max(1, d); }
        float process(float x, float g)
        {
            int rp = w - delay;
            if (rp < 0) rp += static_cast<int>(buf.size());
            const float vd = buf[static_cast<size_t>(rp)];
            const float vn = x + g * vd;
            buf[static_cast<size_t>(w)] = vn;
            ++w;
            if (w >= static_cast<int>(buf.size())) w = 0;
            return vd - g * vn;
        }
        void clear() { std::fill(buf.begin(), buf.end(), 0.0f); w = 0; }
    };

    struct Tank
    {
        Delay ap1, d1, d2;
        Ap density[kNumDensityAPs];
        Ap ap2;
        Ap ap2b;  // tone3000 (modal-beep fix): 2nd short AP for extra diffusion
        RandLfo ap1Lfo, d1Lfo, d2Lfo;
        SmearLfo d1Smear, d2Smear;
        float ap1Delay = 0, d1Delay = 0, d2Delay = 0;
        float crossState = 0.0f;
    };

    Tank L_, R_;
    double rate_ = 24000.0;
    bool prepared_ = false;
    float levelScale_ = 1.0f;
    float loopGain_ = 1.0f;  // tone3000: per-tank figure-8 loop gain (< 1 = decay)
    float delayScale_ = 1.0f; // tone3000 (modal-plate fix): per-mode tank delay scale (1.0 = stock)

    // tone3000: user-driven modulation LFO (a 2nd additive layer on the 6
    // read taps; the internal random-walk + smear LFOs are untouched). A
    // single shared sine LFO (one phase) applied to all taps; the internal
    // per-tap LFOs already de-correlate. depth 0 -> +0.0f (bit-identical).
    float userLfoPhase_ = 0.0f;
    float userLfoRate_ = 0.0f;    // Hz (0 = off)
    float userLfoDepth_ = 0.0f;   // samples (0 = bypass)
    float userLfo_ = 0.0f;        // per-sample value, advanced in process()

    // 7-tap output spec: {bufferIndex, positionFrac, sign}. bufferIndex maps to
    // 0=L.d1, 1=L.d2, 2=L.ap2, 3=R.d1, 4=R.d2, 5=R.ap2 (the Dattorro tables).
    struct Tap { int bufferIndex; float positionFrac; float sign; };
    static constexpr Tap kLTap[kNumOutputTaps] = {
        {3, 0.120f,  1.0f}, {3, 0.675f,  1.0f}, {5, 0.480f, -1.0f},
        {0, 0.450f,  1.0f}, {1, 0.540f, -1.0f}, {2, 0.210f, -1.0f},
        {4, 0.310f, -1.0f},
    };
    static constexpr Tap kRTap[kNumOutputTaps] = {
        {0, 0.140f,  1.0f}, {0, 0.710f,  1.0f}, {2, 0.520f, -1.0f},
        {3, 0.410f,  1.0f}, {4, 0.580f, -1.0f}, {5, 0.240f, -1.0f},
        {1, 0.350f, -1.0f},
    };

    // Hall-scale base delays at 44100 Hz (the Dattorro tank's hall bases).
    static constexpr int kLAp1 = 709,  kLD1 = 4507, kLAp2 = 1871, kLD2 = 3769;
    static constexpr int kRAp1 = 953,  kRD1 = 4219, kRAp2 = 2749, kRD2 = 3299;
    static constexpr int kLDens[kNumDensityAPs] =
        {307, 421, 577, 661, 743, 827, 907, 991, 1063, 1151, 1229, 1303};
    static constexpr int kRDens[kNumDensityAPs] =
        {337, 461, 541, 691, 769, 883, 937, 1009, 1091, 1171, 1249, 1321};
    static constexpr int kModHeadroom = 64;   // LFO + smear read-excursion slack

    static int toSamples(int base44k, double rate) {
        return std::max(1, static_cast<int>(std::lround(base44k * rate / kBaseSampleRate)));
    }

    void build()
    {
        const double r = rate_;
        auto mkTank = [&](Tank& tk, int ap1b, int d1b, int ap2b, int d2b, const int dens[kNumDensityAPs])
        {
            tk.ap1.alloc(toSamples(ap1b, r) + kModHeadroom);
            tk.ap1Delay = toSamples(ap1b, r);
            tk.d1.alloc(toSamples(d1b, r) + kModHeadroom);
            tk.d1Delay = toSamples(d1b, r);
            tk.ap2.alloc(toSamples(ap2b, r) + 8);
            tk.ap2.setDelay(toSamples(ap2b, r));
            // tone3000 (modal-beep fix): 2nd short AP (~150 samples @44k base)
            // for extra diffusion between ap2 and d2. Breaks up the 55.6 ms
            // (18 Hz) compound standing wave in the tail.
            tk.ap2b.alloc(toSamples(150, r) + 8);
            tk.ap2b.setDelay(toSamples(150, r));
            tk.d2.alloc(toSamples(d2b, r) + kModHeadroom);
            tk.d2Delay = toSamples(d2b, r);
            for (int i = 0; i < kNumDensityAPs; ++i)
            {
                tk.density[i].alloc(toSamples(dens[i], r) + 8);
                tk.density[i].setDelay(toSamples(dens[i], r));
            }
        };
        mkTank(L_, kLAp1, kLD1, kLAp2, kLD2, kLDens);
        mkTank(R_, kRAp1, kRD1, kRAp2, kRD2, kRDens);

        // tone3000: per-line random-walk LFOs on the four main delay read taps
        // (a) with the Ocean 0.86-1.15 x RATE-SPREAD so the lines never move as
        // one chorus, and (b) a very slow + shallow multi-sine mode-smear on the
        // tank delays (the 480L tail-movement character).
        const float lfoRate = 12.0f;  // tone3000: 0.7->12.0 Hz (plate-tame
        const float lfoDepth = 2.5f * tLfoDepthScale;
        const float smearRate = 0.06f;
        // tone3000 (modal-beep fix 2026-12-02): smear depth 5.0->2.0. The 5.0
        // sample smear at 0.06 Hz pumped the 55.6 ms (18 Hz) compound peak in
        // the tail autocorrelation; 2.0 keeps the slow tail-movement character
        // without the discrete periodicity (ablation: smear=0 drops the 55.6 ms
        // peak 1.0 dB, smear=2.0 is the level-safe compromise).
        const float smearDepth = 2.0f * tSmearDepthScale;
        // tone3000 (modal-beep ablation): tRateSpread scales the deviation from
        // 1.0, so spread=2.0 maps 1.15→1.30, 0.86→0.72 (wider de-correlation).
        const float lOff[4] = {1.0f + (1.15f - 1.0f) * tRateSpread,
                               1.0f + (0.86f - 1.0f) * tRateSpread,
                               1.0f + (1.03f - 1.0f) * tRateSpread,
                               1.0f + (0.94f - 1.0f) * tRateSpread};
        const float rOff[4] = {1.0f + (0.97f - 1.0f) * tRateSpread,
                               1.0f + (1.15f - 1.0f) * tRateSpread,
                               1.0f + (0.88f - 1.0f) * tRateSpread,
                               1.0f + (1.09f - 1.0f) * tRateSpread};

        L_.ap1Lfo.prepare(static_cast<float>(r), 0x12345678u); L_.ap1Lfo.setRate(lfoRate); L_.ap1Lfo.setDepth(lfoDepth);
        R_.ap1Lfo.prepare(static_cast<float>(r), 0x87654321u); R_.ap1Lfo.setRate(lfoRate); R_.ap1Lfo.setDepth(lfoDepth);

        L_.d1Lfo.prepare(static_cast<float>(r), 0x12345678u ^ 0xA5A5A5A5u); L_.d1Lfo.setRate(lfoRate * lOff[0]); L_.d1Lfo.setDepth(lfoDepth);
        L_.d2Lfo.prepare(static_cast<float>(r), 0x12345678u ^ 0x5A5A5A5Au); L_.d2Lfo.setRate(lfoRate * lOff[1]); L_.d2Lfo.setDepth(lfoDepth);
        R_.d1Lfo.prepare(static_cast<float>(r), 0x87654321u ^ 0xA5A5A5A5u); R_.d1Lfo.setRate(lfoRate * rOff[2]); R_.d1Lfo.setDepth(lfoDepth);
        R_.d2Lfo.prepare(static_cast<float>(r), 0x87654321u ^ 0x5A5A5A5Au); R_.d2Lfo.setRate(lfoRate * rOff[3]); R_.d2Lfo.setDepth(lfoDepth);

        L_.d1Smear.prepare(static_cast<float>(r), 0x12345678u ^ 0xDEADBEEFu); L_.d1Smear.setRate(smearRate); L_.d1Smear.setDepth(smearDepth);
        L_.d2Smear.prepare(static_cast<float>(r), 0x12345678u ^ 0xBEEFDEADu); L_.d2Smear.setRate(smearRate * 1.11f); L_.d2Smear.setDepth(smearDepth);
        R_.d1Smear.prepare(static_cast<float>(r), 0x87654321u ^ 0xDEADBEEFu); R_.d1Smear.setRate(smearRate * 0.93f); R_.d1Smear.setDepth(smearDepth);
        R_.d2Smear.prepare(static_cast<float>(r), 0x87654321u ^ 0xBEEFDEADu); R_.d2Smear.setRate(smearRate * 1.04f); R_.d2Smear.setDepth(smearDepth);

        // tone3000 (modal-plate fix): re-apply with the current scale so a
        // pre-prepare setDelayScale() call is honored.
        applyDelays();
    }

    // tone3000 (modal-plate fix): re-derive all delay values from the base
    // constants with the current scale. Called at the end of build() and by
    // setDelayScale(). At scale 1.0 the values are identical to the unscaled
    // build() path (bit-identity).
    void applyDelays()
    {
        const double r = rate_;
        auto scaleTank = [&](Tank& tk, int ap1b, int d1b, int ap2b, int d2b,
                             const int dens[kNumDensityAPs])
        {
            tk.ap1Delay = std::max(1, static_cast<int>(std::lround(toSamples(ap1b, r) * delayScale_)));
            tk.d1Delay = std::max(1, static_cast<int>(std::lround(toSamples(d1b, r) * delayScale_)));
            tk.ap2.setDelay(std::max(1, static_cast<int>(std::lround(toSamples(ap2b, r) * delayScale_))));
            tk.ap2b.setDelay(std::max(1, static_cast<int>(std::lround(toSamples(150, r) * delayScale_))));
            tk.d2Delay = std::max(1, static_cast<int>(std::lround(toSamples(d2b, r) * delayScale_)));
            for (int i = 0; i < kNumDensityAPs; ++i)
                tk.density[i].setDelay(std::max(1, static_cast<int>(std::lround(toSamples(dens[i], r) * delayScale_))));
        };
        scaleTank(L_, kLAp1, kLD1, kLAp2, kLD2, kLDens);
        scaleTank(R_, kRAp1, kRD1, kRAp2, kRD2, kRDens);
    }

    void clear()
    {
        auto clearTank = [](Tank& tk) {
            tk.ap1.clear(); tk.d1.clear(); tk.ap2.clear(); tk.ap2b.clear(); tk.d2.clear();
            for (int i = 0; i < kNumDensityAPs; ++i) tk.density[i].clear();
            tk.crossState = 0.0f;
        };
        clearTank(L_);
        clearTank(R_);
        userLfoPhase_ = 0.0f;
        userLfo_ = 0.0f;
    }

    // One tank pass: this channel's input + the other tank's cross-feed,
    // out = crossState.
    void processTank(Tank& tk, float channelIn, float otherCross)
    {
        const float tankIn = channelIn + otherCross;

        // Modulated allpass (ap1): read tap wandered by the ap1 random-walk LFO.
        const float ap1Read = std::max(1.0f, tk.ap1Delay + tk.ap1Lfo.next() + userLfo_);
        const float ap1D = tk.ap1.readInterp(ap1Read);
        const float ap1In = tankIn + 0.70f * ap1D;
        tk.ap1.write(ap1In);
        float ap1Out = ap1D - 0.70f * ap1In;

        // Delay1: random-walk mode-break + slow multi-sine mode-smear on the read.
        const float d1Read = std::max(1.0f, tk.d1Delay + tk.d1Lfo.next() + tk.d1Smear.next() + userLfo_);
        const float d1Out = tk.d1.readInterp(d1Read);
        tk.d1.write(ap1Out);

        // 12-AP density cascade (echo density x ~8 per pass).
        float dense = d1Out;
        for (int i = 0; i < kNumDensityAPs; ++i)
            dense = tk.density[i].process(dense, 0.55f);

        // Static allpass (ap2) + 2nd short AP (ap2b) + delay2 (wandered read).
        const float ap2Out = tk.ap2.process(dense, tAp2Gain);
        // tone3000 (modal-beep fix): extra diffusion stage.
        const float ap2bOut = tk.ap2b.process(ap2Out, tAp2bGain);
        const float d2Read = std::max(1.0f, tk.d2Delay + tk.d2Lfo.next() + tk.d2Smear.next() + userLfo_);
        const float d2Out = tk.d2.readInterp(d2Read);
        tk.d2.write(ap2bOut);

        // Cross-feed: the tank's end feeds the other tank's input (the figure-8).
        // tone3000: loopGain_ < 1 is the per-tank decay. The figure-8 loop of
        // unit-magnitude allpasses + delays had gain EXACTLY 1.0 -> infinite
        // sustain (the "massive sustain" bug); scaling the cross-feed by
        // loopGain_ (per mode, see the Mode.tankLoopGain field) gives each mode
        // its target T60. The LFO depths above are bounded so the worst-case
        // moving-tap constructive interference stays below the headroom below 1.
        tk.crossState = std::max(-kSafetyClip, std::min(kSafetyClip, d2Out * loopGain_));
    }

    // Resolve an output tap to a sample read from the tank interiors.
    float readTap(const Tap& tap) const
    {
        const Delay* dl = nullptr;
        float total = 0.0f;
        switch (tap.bufferIndex)
        {
            case 0: dl = &L_.d1; total = L_.d1Delay; break;
            case 1: dl = &L_.d2; total = L_.d2Delay; break;
            case 3: dl = &R_.d1; total = R_.d1Delay; break;
            case 4: dl = &R_.d2; total = R_.d2Delay; break;
            case 2:
            {
                const Ap& a = L_.ap2;
                int off = std::max(1, static_cast<int>(tap.positionFrac * a.delay));
                int rp = a.w - off;
                if (rp < 0) rp += static_cast<int>(a.buf.size());
                return a.buf[static_cast<size_t>(rp)];
            }
            case 5:
            {
                const Ap& a = R_.ap2;
                int off = std::max(1, static_cast<int>(tap.positionFrac * a.delay));
                int rp = a.w - off;
                if (rp < 0) rp += static_cast<int>(a.buf.size());
                return a.buf[static_cast<size_t>(rp)];
            }
            default: return 0.0f;
        }
        return dl->readInterp(std::max(1.0f, tap.positionFrac * total));
    }

};

//------------------------------------------------------------------------
// tone3000: SpringStage - 80s digital-spring reverb (RackReverb mode 6
// "Spring"). Ported from the in-house SpringReverb
// (plugin/src/effects/springreverb/SpringReverb.cpp) as a rack-ified
// skeleton: same topology (cross-coupled coils, density comb, curved AP
// chain, 1-pole damping, tanh drive, DC-blocked feedback) but running
// inside the 24k/48k TPDF rack chain with stage-internal coloration
// (250 Hz HP, 4.5 kHz LP, +4 dB peaking mid @1.7 kHz -- separate from
// the dark knob's 6 kHz floor which stays for the comb body).
//
// Fixed params (the user's reference recipe from the house spring):
// Size 70%, Resonance 69%, Damp 41%, Couple 32%, Spread 44%, Pitch 40%,
// Coils 22%, Stages 0%, ModRate 0%, ModDepth 0%.
//
// The parameter-derivation math (feedback/xCouple mappings, spread fan,
// normalization, density combs, the randomized allpass curve) is SHARED with
// the standalone SpringReverb via t3k::spring (SpringTankMath.h); this stage
// keeps its own policy around it: the float recipe constants below, the
// 44.1 kHz base rate, the deterministic LCG draw source, the integer-delay
// process loop, and the stage-internal coloration / level scale.
//
// level-0 gate: when the caller's springLevel is 0 this stage is neither
// updated nor read (bit-identity).
//------------------------------------------------------------------------
class SpringStage
{
public:
    // Topology limits shared with the standalone SpringReverb (t3k::spring).
    static constexpr int kMaxCoils = t3k::spring::kMaxCoils;
    static constexpr int kMaxStages = t3k::spring::kMaxStages;

    void prepare(double sampleRate);
    void reset();
    void process(float monoIn, float& outL, float& outR);

    // tone3000: user-driven modulation LFO on the spring loop delay (the
    // previously always-off kModRate/kModDepth path becomes user-driven).
    // rate in real Hz (0 = off), depth 0..1 scaled to 5% of the base delay
    // (additive). Re-derives coil.targetDepth so a runtime depth change takes
    // effect without a prepare(). depth 0 -> targetDepth 0 -> bit-identical.
    void setModulation(double rateHz, float depth)
    {
        lfoRate_ = static_cast<float>(rateHz > 0.0 ? rateHz : 0.0);
        lfoDepth_ = static_cast<float>(
            std::max(0.0, std::min(1.0, static_cast<double>(depth)))) * 0.05f;
        if (prepared_)
        {
            const int safe = std::min(activeCoils_, kMaxCoils);
            for (int c = 0; c < safe; ++c)
                coils_[static_cast<size_t>(c)].targetDepth =
                    t3k::spring::modDepthSamples(baseDelaySamp_, lfoDepth_, pitchScale_);
        }
    }

private:
    // The house spring's sample rate (its delays are in samples at 44.1 kHz;
    // the engine converts to its internal rate in prepare).
    static constexpr double kBaseRate = 44100.0;
    // Per-sample tank constants + capacity recipe numbers, shared with the
    // standalone SpringReverb (t3k::spring); the doubles are exact decimals,
    // so the float casts reproduce the original literals bit-identically.
    static constexpr float kDensityCoef = static_cast<float>(t3k::spring::kDensitySmearCoef);
    static constexpr float kDriveAmount = static_cast<float>(t3k::spring::kTankDriveAmount);
    static constexpr float kDcBlockCoef = static_cast<float>(t3k::spring::kDcBlockCoef);
    static constexpr float kInputDrive = static_cast<float>(t3k::spring::kInputDrive);
    // Denominated at 44.1 kHz (this stage's recipe base rate); scaled to the
    // engine's rate in prepare.
    static constexpr int kDelayCapacity44k = t3k::spring::kDelayCapacity;  // house spring's cap
    static constexpr int kDensityMax44k = t3k::spring::kDensityMaxSamples;

    // Simple circular delay line (engine-style, integer delay).
    struct Delay
    {
        std::vector<float> buf;
        int w = 0, delay = 1;
        void alloc(int n) { buf.assign(static_cast<size_t>(std::max(2, n)), 0.0f); w = 0; }
        void setDelay(int d) { delay = std::max(1, std::min(d, static_cast<int>(buf.size()) - 1)); }
        void write(float x) { buf[static_cast<size_t>(w)] = x; if (++w >= static_cast<int>(buf.size())) w = 0; }
        float read() const { int r = w - delay; if (r < 0) r += static_cast<int>(buf.size()); return buf[static_cast<size_t>(r)]; }
        void clear() { std::fill(buf.begin(), buf.end(), 0.0f); w = 0; }
    };

    // Feedforward allpass (1-sample, 1 float state) -- the house spring's
    // transposed direct-form-II allpass: H(z) = (z^-1 - a) / (1 - a*z^-1).
    struct Allpass
    {
        float mem = 0.0f;
        float process(float in, float a)
        {
            const float out = mem - a * in;
            mem = in + a * out;
            return out;
        }
        void clear() { mem = 0.0f; }
    };

    // One spring coil: delay -> density comb -> AP cascade -> 1-pole LP ->
    // tanh drive.
    struct Coil
    {
        Delay delay;
        Delay densityDelay;
        std::array<Allpass, kMaxStages> allpasses{};
        std::array<float, kMaxStages> coeffs{};
        float lfoPhase = 0.0f;
        float dampingMem = 0.0f;
        float hpMem = 0.0f;
        float lastOut = 0.0f;
        float targetDelay = 0.0f;
        float targetDepth = 0.0f;
        float dampingCoeff = 0.0f;
        int numStages = 1;

        void clear()
        {
            delay.clear();
            densityDelay.clear();
            for (auto& a : allpasses) a.clear();
            lfoPhase = dampingMem = hpMem = lastOut = 0.0f;
        }
    };

    std::array<Coil, kMaxCoils> coils_{};

    // Stage-internal coloration (separate from the dark knob's 6 kHz floor).
    OnePoleFilter hp250_;
    OnePoleFilter lp4500_;
    // +4 dB peaking mid @ 1.7 kHz (biquad, direct form II transposed).
    // Coefficients computed in buildColoration() at the current rate.
    float eqB0_ = 1.0f, eqB1_ = 0.0f, eqB2_ = 0.0f;
    float eqA1_ = 0.0f, eqA2_ = 0.0f;
    float eqX1L_ = 0.0f, eqX2L_ = 0.0f, eqY1L_ = 0.0f, eqY2L_ = 0.0f;
    float eqX1R_ = 0.0f, eqX2R_ = 0.0f, eqY1R_ = 0.0f, eqY2R_ = 0.0f;

    // Derived params (from the user's reference recipe, computed in prepare).
    int activeCoils_ = 2;
    int stages_ = 1;
    float baseDelaySamp_ = 0.0f;
    float pitchScale_ = 1.0f;
    float feedback_ = 0.0f;
    float xCouple_ = 0.0f;
    float normFactor_ = 1.0f;
    float lfoRate_ = 0.0f;
    float lfoDepth_ = 0.0f;

    double rate_ = 24000.0;
    bool prepared_ = false;

    // tone3000: mode-internal level scale (the spring is mode-driven, not a
    // knob); 0.15 brings the spring output in line with the comb-body modes
    // (the spring's 2-coil normalization + lateLevel 1.0 is ~6.4 dB hotter
    // than the 4..12 comb wet-trimmed body).
    float levelScale_ = 0.15f;

    // Deterministic LCG (Numerical Recipes, same as FdnDiffuser's g-table).
    static float lcgNext(uint32_t& s)
    {
        s = s * 1664525u + 1013904223u;
        return static_cast<float>(s >> 9) / static_cast<float>(1u << 23);
    }

    void buildCoeffs();
    void buildColoration();
};

//------------------------------------------------------------------------
// tone3000: LowMidFill - a single gentle low-mid PEAKING biquad (RBJ form,
// direct-form-II transposed) centred at 250 Hz, Q 0.7, with gain = 6*level
// dB (level 0..1 -> 0..+6 dB). This closes the systematic 125-500 Hz tail
// dip the base-thread IR residuals found in most of the seven base modes
// (research/ir-refs/residuals-base.md): a Q 0.7 peak at 250 Hz has a -3 dB
// bandwidth of ~f0/Q ~= 357 Hz, so it lifts the 125-500 Hz region without
// touching the 1 k-2 k upper-mid. Per-channel so L/R stay decorrelated.
//
// Coefficients (RBJ peaking EQ, per the in-tree SpringStage colouration
// convention), with A = 10^(gainDb/20) = 10^(0.3*level), Q = 0.7:
//     w0 = 2*pi*250/sampleRate,  alpha = sin(w0)/(2*Q)   (both rate-constant)
//     b0 = 1+alpha*A  b1 = -2*cos(w0)  b2 = 1-alpha*A
//     a0 = 1+alpha/A  a1 = -2*cos(w0)  a2 = 1-alpha/A    (normalise by a0)
// alpha and cos(w0) are cached in prepare() (they depend only on the rate);
// A and the five coefficients are re-derived per sample from the gliding
// level, so a mode morph crossfades the fill smoothly.
//
// level-0 gate: the CALLER gates on level > 0 (bit-identity). A peaking EQ at
// 0 dB gain is the identity transfer function, but the recursive biquad
// arithmetic still rounds per sample, so it is NOT bit-identical to the
// bypassed path -- hence the caller skips process() entirely at level 0 and
// the filter states never advance (mirrors every other gated stage).
//------------------------------------------------------------------------
class LowMidFill
{
public:
    LowMidFill() { reset(); }

    // Cache the rate-constant alpha and cos(w0) for the current internal rate
    // and clear the filter state. Called from ReverbBuffer::prepare() and on
    // a 24k<->48k rate switch.
    void prepare(double sampleRate)
    {
        const double w0 = 2.0 * 3.14159265358979323846 * 250.0 / sampleRate;
        w0Cos_ = static_cast<float>(std::cos(w0));
        alpha_ = static_cast<float>(std::sin(w0) / (2.0 * kQ));
        reset();
    }

    // One sample through the +6*level dB peaking stage. Caller gates level > 0.
    float process(float in, float level)
    {
        const float A = static_cast<float>(std::pow(10.0, 0.3 * static_cast<double>(level)));
        const float b0 = 1.0f + alpha_ * A;
        const float b1 = -2.0f * w0Cos_;
        const float b2 = 1.0f - alpha_ * A;
        const float a0 = 1.0f + alpha_ / A;
        const float a1 = -2.0f * w0Cos_;
        const float a2 = 1.0f - alpha_ / A;
        const float B0 = b0 / a0, B1 = b1 / a0, B2 = b2 / a0;
        const float A1 = a1 / a0, A2 = a2 / a0;
        const float y = B0 * in + B1 * x1_ + B2 * x2_ - A1 * y1_ - A2 * y2_;
        x2_ = x1_; x1_ = in;
        y2_ = y1_; y1_ = y;
        return y;
    }

    void reset() { x1_ = x2_ = y1_ = y2_ = 0.0f; }

private:
    static constexpr float kQ = 0.7f;
    float alpha_ = 0.0f;    // sin(w0)/(2Q), rate-constant
    float w0Cos_ = 0.0f;    // cos(w0), rate-constant
    float x1_ = 0.0f, x2_ = 0.0f, y1_ = 0.0f, y2_ = 0.0f;
};

//------------------------------------------------------------------------
// ReverbBuffer - Stereo reverb using the proven resampling
//------------------------------------------------------------------------
class ReverbBuffer
{
public:
    ReverbBuffer();
    ~ReverbBuffer();
    
    // tone3000 (audit A6): maxDecaySeconds no longer feeds the comb-bank
    // sizing (the banks are envelope-sized in the .cpp from the engine's own
    // worst-case comb delay formulas); the parameter is kept for API
    // compatibility.
    void prepare(double sampleRate, float maxDecaySeconds);
    
    // tone3000 (audit A6): the allocated comb delay-bank capacity in samples
    // (test seam: the engine's worst-case requested comb delay must fit).
    int combCapacitySamples() const { return maxDelaySamples; }
    
    // tone3000: inLoopHpCoef = the in-loop low-end damping 1-pole HP
    // coefficient (the caller applies the ~20 Hz DC floor); wetTrim = the
    // per-comb-count wet-bus scale (sqrt(8/numCombs) from the wrapper).
    // Both are targets of the per-sample morph glide, like the other
    // continuous values.
    void processStereo(float* leftIn, float* leftOut,
                       float* rightIn, float* rightOut,
                       int numSamples,
                       float preDelayMs,
                       float hfDampHz,
                       int numCombs,
                       float feedback,
                       float allpassFeedback,
                       int earlyPattern,
                       int earlyStyle,
                       float earlyLevel,
                       float lateLevel,
                       float baseDelayMs,
                       float inLoopHpCoef,
                       float wetTrim,
                       float fdnLevel,
                       float shimmerLevel,
                       float hallTankLevel,
                       float springLevel,
                       float fillLevel);
    
    // --- tone3000 parameters (all bit-identical to the stock engine at the
    // --- documented defaults; see the file header). 
    
    // A/D bit depth: idx 0..3 -> 256/4096/65536/16777216 quantization levels
    // (1 = 12-bit = the stock LEVELS = 4096 default).
    void setBitDepth(int idx);
    
    // Dither floor blend 0..1: 1 = pure TPDF (the stock path), 0 = OFF --
    // generates no dither at all (user spec: "the noise when off must not
    // generate noise"; gated in the quantizer, pin
    // RackReverb.NoiseKnobOffGeneratesNoNoise). Between: TPDF<->one-pole
    // shaped blend. Mirrors WetDelayBuffer's noise parameter (its 0 is also
    // gated to silence -- the same NoiseKnobOffGeneratesNoNoise ruling).
    void setNoise(float n);
    
    // Switch the internal line rate (24000.0 or 48000.0). Re-arms the
    // anti-alias / reconstruction filters at the new rate's cutoff and clears
    // the comb/allpass/pre-delay state (the stored samples are in the previous
    // rate's time units). prepare() sizes everything for the 48 kHz worst
    // case, so the switch never reallocates.
    void setInternalRate(double rate);
    
    // Re-arm the output high-pass / low-pass filters (default: 80 Hz /
    // 6.1 kHz at the internal rate).
    void setOutputFilters(double hpHz, double lpHz);

    // tone3000: set the HallTank figure-8 per-tank loop gain (the modulated-tank
    // decay). 1.0 = the stock unit-magnitude loop (infinite sustain); a value <
    // 1 gives the tank modes their T60. Called by the wrapper per mode from
    // Mode.tankLoopGain. No-op for the non-tank modes (hallTankLevel = 0 gates
    // the tank off), so it is safe to call unconditionally.
    void setTankLoopGain(float g) { hallTank_.setLoopGain(g); }
    
    // tone3000 (modal-plate fix): per-mode HallTank delay scale. 1.0 = stock
    // (bit-identical). < 1 shortens the tank's loop period so the residual
    // echo reads as colouration, not a discrete delay. Called by the wrapper
    // per mode from Mode.tankDelayScale.
    void setTankDelayScale(float s) { hallTank_.setDelayScale(s); }
    
    // tone3000 (Hall family uniqueness pass A): per-mode L/R comb delay spread
    // scale. Multiplies the base 0.25 ms spread; 1.0 = the stock path
    // (bit-identical). Applied in setupCombs().
    void setStereoSpread(float s) { stereoSpread_ = std::max(0.0f, s); }
    
    // tone3000 (Hall family uniqueness pass A): FDN tap-LFO wobble level
    // (0 = off / bit-identical, 1 = full). Passed through to both FDN rings.
    void setFdnLfoLevel(float s) { fdnL_.setLfoLevel(s); fdnR_.setLfoLevel(s); }
    
    // tone3000 (Hall/Plate uniqueness pass B): per-mode comb-feedback PEQ (a
    // peaking biquad in every comb's feedback path). gainDb == 0 -> bypassed
    // exactly (bit-identical; the biquad states never advance). hz/q/gainDb are
    // the same for all 12 combs (L and R); called per mode by the wrapper from
    // Mode.combPeakHz/Q/Db.
    void setCombPeak(float hz, float q, float gainDb)
    {
        combPeakHz_ = hz; combPeakQ_ = q; combPeakDb_ = gainDb;
        rebuildCombPeak();
    }
    
    // tone3000 (Hall/Plate uniqueness pass B): per-mode comb gain taper end
    // (a linear output-gain ramp 1.0 -> end across the comb bank). 1.0 = flat
    // (every comb gains 1.0; x * 1.0f == x -> bit-identical). Called per mode
    // by the wrapper from Mode.combTaper.
    void setCombTaper(float end) { combTaperEnd_ = std::max(0.0f, std::min(1.0f, end)); }
    
    // tone3000 (Hall/Plate uniqueness pass B): per-mode post-tank high-shelf
    // (a high-shelf biquad on the HallTank output only). gainDb == 0 -> bypassed
    // exactly (bit-identical). Called per mode by the wrapper from
    // Mode.tankHfShelfHz/Db.
    void setTankHfShelf(float freqHz, float gainDb)
    {
        hfShelfHz_ = freqHz; hfShelfDb_ = gainDb;
        rebuildHfShelf();
    }
    
    // tone3000 (audit C3): per-tap early darkening slope handed to
    // EarlyReflectionBuffer::setTaps (tap i coef = 0.95 - slope*i, clamped
    // [0.05, 0.99]). 0.05 = the historical fixed ramp (bit-identical).
    // Called per mode by the wrapper from Mode.earlyTapSlope; the next
    // processStereo block picks it up (setupEarlyReflections runs per block,
    // like the discrete earlyPattern snap).
    void setEarlyTapSlope(float slope) { earlyTapSlope_ = std::max(0.0f, std::min(0.5f, slope)); }

    // tone3000 (wetness restore 2026-12-10): earlyFeedMono_ rows restore the
    // trusted C2-era mono-sourced early feed. The C3 (58c333d4) per-channel
    // feed dropped the UNCORRELATED body -8.6 dB (mirror input is unaffected:
    // combInL == monoIn exactly there) and de-glued Rich Plate's crest
    // 9.83 -> 13.23 -- the user-heard "dry" residue. false = C3 per-channel
    // (bit-identical); true = both early stages read monoIn (bit-identical to
    // the 2f001941 render). Called per mode by the wrapper (Rich Plate 16,
    // plus Chamber 2 / Ambient 4 from the 2026-12-10 "ok do it" measurement
    // extension); the next processStereo block picks it up.
    void setEarlyFeedMono(bool mono) { earlyFeedMono_ = mono; }
    
    // Input drive as a linear gain, applied before the anti-alias stage
    // (1.0f = the stock unity path).
    void setDrive(float linGain);
    
    // Sine-LFO comb read-tap modulation: rate in Hz, depth 0..1 scaled to a
    // max +/-8 sample peak at 24 kHz (16 at 48 kHz). Per-comb phase offset
    // c*2pi/N (N = active comb count) and a pi/2 L/R channel offset. depth 0
    // = off (bit-identical).
    void setCombModulation(double rateHz, float depth);

    // tone3000: user-driven modulation LFO on the HallTank read taps (a 2nd
    // additive layer; the internal random-walk + smear LFOs stay on). rate in
    // Hz (0 = off), depth 0..1 -> max 30-sample peak. depth 0 = bit-identical.
    void setTankModulation(double rateHz, float depth)
    {
        hallTank_.setModulation(rateHz, depth);
    }

    // tone3000: user-driven modulation LFO on the spring loop delay. rate in
    // Hz (0 = off), depth 0..1 -> 5% of the base delay. depth 0 = bit-identical.
    void setSpringModulation(double rateHz, float depth)
    {
        springStage_.setModulation(rateHz, depth);
    }

    // tone3000: test seam -- re-seed the dither RNG so two fresh engines
    // render deterministically identical output (the production path keeps
    // the random_device-constructed stream; no parameter calls this).
    void setDitherSeed(unsigned seed) { rng.seed(seed); }
    
    void reset();
    
private:
    static constexpr double kDefaultInternalRate = 24000.0;
    static constexpr double kMaxInternalRate = 48000.0;
    static constexpr double kAntiAliasFreq24 = 10000.0;
    static constexpr double kAntiAliasFreq48 = 19000.0;
    // tone3000 (audit Wave E): corner target for the hi-fi steep AA/reconstruct
    // cascade (clamped per-rate inside HiFiSteepLP::arm).
    static constexpr double kHiFiSteepFc = 24000.0;
    static constexpr int MAX_COMBS = 12;
    static constexpr int MAX_ALLPASSES = 4;
    static constexpr float CROSSTALK = 0.01f;
    
    CombFilter combsL[MAX_COMBS];
    CombFilter combsR[MAX_COMBS];
    AllpassFilter allpassL[MAX_ALLPASSES];
    AllpassFilter allpassR[MAX_ALLPASSES];
    DelayLine preDelayL;
    DelayLine preDelayR;
    // tone3000 (audit C1): previous-sample state of the per-channel near-Nyquist
    // safety average on the comb/tank feed (see processStereo).
    float combInLPrev_ = 0.0f;
    float combInRPrev_ = 0.0f;
    // tone3000 (fix S1): one-pole |input| envelopes for the gated mono
    // re-injection (see processStereo). Their min/max ratio is the gate: 0 on
    // a silent channel (per-channel feed, bit-identical to audit C1), ~1 on
    // balanced material (mono re-injection: both banks share the correlated
    // component; see processStereo).
    float gateEnvL_ = 0.0f;
    float gateEnvR_ = 0.0f;
    float monoInPrev_ = 0.0f;  // tone3000 (fix S1): monoIn delayed one sample
                               // -- the R-line-aligned tank re-injection source
                               // (== combInR bitwise on mirror input).
    // tone3000 (audit C2): per-comb damping exponent cache -- r_c =
    // (D_min/D_c)^p depends only on the INTEGER base-sample count and comb
    // count, so the ratios are recomputed only when those change; the
    // per-block cost is then one fastExp2 per comb. See processStereo.
    float combDampRatioCache_[MAX_COMBS] = {0.0f};
    int cachedRatioBaseSamp_ = -1;
    int cachedRatioNumCombs_ = -1;
    // tone3000 (audit C2): final per-comb damping coefficients, recomputed
    // ONLY when their exact inputs change (dampFloor bits / baseSamp /
    // numCombs) -- in steady state (parameter glides locked) this skips the
    // math entirely; the hot comb loop just loads combDampPre_[c].
    float combDampPre_[MAX_COMBS] = {0.0f};
    float cachedDampFloor_ = 0.0f;  // 0.0f never matches (range [0.02,0.98])
    // tone3000 (CPU): setDelay bit-equality caches. DelayLine::setDelay and
    // CombFilter::setDelay are pure integer setters (delayLength = clamp(d)),
    // and every read on those paths is integer-indexed (no interpolation), so
    // a recomputation whose inputs are bit-equal can be skipped: same inputs
    // => same delayLength => same integer read positions => bit-identical.
    // Each key covers EVERY input of the per-sample setDelay call; buffer
    // sizes change only via prepare(), which ends in reset() -- reset()
    // forces recompute with sentinels that never match. See processStereo.
    // Pre-delay (curPreMs glides per sample via morphCur_[0]):
    float cachedPreDelayMs_ = -1.0f;    // curPreMs; glide stays in its
                                        // non-negative target range
    double cachedPreDelayRate_ = -1.0;  // internalRate_
    int cachedPreDelayMaxSamp_ = -1;    // preDelayMaxSamp
    // Comb bank (baseSamp/lfoPeak glide per sample via morphCur_[6];
    // lfoPhase_ advances ONCE per processStereo call, after the sample loop):
    int cachedDelayBaseSamp_ = -1;      // baseSamp >= 10 (std::max floor)
    int cachedDelayNumCombs_ = -1;
    int cachedDelaySpread_ = -1;        // spreadSamp_ >= 1
    bool cachedDelayLfoOn_ = false;
    float cachedDelayLfoPeak_ = -1.0f;  // lfoPeak >= 0
    float cachedDelayLfoPhase_ = -1.0f; // lfoPhase_ is wrapped to [0,1)
    EarlyReflectionBuffer earlyReflections;
    // tone3000: image-source early taps (earlyStyle = 1, the Room mode):
    // 5 discrete taps with fixed delays/gains/pan, gated so earlyStyle = 0
    // never writes or reads this stage (bit-identical legacy path).
    EarlyReflectionBuffer earlyImageTaps;
    
    // tone3000: 64-line FDN diffusion (Cathedral, fdnLevel per mode).
    // Per-channel so the L/R late feeds decorrelate through independent
    // rings; gated so fdnLevel == 0 neither updates nor reads them.
    FdnDiffuser fdnL_;
    FdnDiffuser fdnR_;
    
    // tone3000: modulated Dattorro figure-eight tank (Hall mode, mode 5),
    // hallTankLevel per mode. Per-channel-agnostic: internally mono in ->
    // stereo 7-tap out; gated so hallTankLevel == 0 neither updates nor reads
    // it (its LFOs only advance inside process()).
    HallTank hallTank_;
    
    // tone3000: digital-spring reverb stage (Spring mode, mode 6),
    // springLevel per mode. Gated so springLevel == 0 neither updates nor
    // reads it (bit-identity).
    SpringStage springStage_;

    // tone3000: low-mid fill stage (CD Plate tuned mode, mode 7), a gentle
    // +6*fillLevel dB peaking @ 250 Hz on the wet late sum. fillLevel per
    // mode. Gated so fillLevel == 0 neither updates nor reads it (bit-identity).
    LowMidFill lowMidFillL_;
    LowMidFill lowMidFillR_;
    
    // tone3000: "shimmer" long-feedback tail (Ambient, shimmerLevel per
    // mode): a 6th feedback delay line (~90 ms, fb 0.6) whose delay is
    // wobbled by a 0.1 Hz LFO (+/-4 samples @24k) so the re-injected tail
    // detunes. Gated so shimmerLevel == 0 neither writes nor reads the
    // lines; the LFO phase accumulator itself always runs (documented in
    // processStereo), mirroring the comb-modulation LFO.
    // tone3000 (audit C1): per-channel lines -- the L line is fed by lateL,
    // the R line by lateR (shared delay + LFO phase), so the detuned tail
    // follows the input image instead of re-mono-ing the late sum. Identical
    // feeds (mono input) keep both lines driven by the same content
    // (sonically the old single-line render, modulo the comb banks' 1-sample
    // input offset).
    DelayLine shimmerLineL_, shimmerLineR_;
    float shimmerLfoPhase_ = 0.0f;  // 0..1, 0.1 Hz at the internal rate
    
    LinearResampler downsamplerL;
    LinearResampler downsamplerR;
    LinearResampler upsamplerL;
    LinearResampler upsamplerR;
    
    OnePoleFilter antiAliasL;
    OnePoleFilter antiAliasR;
    OnePoleFilter reconstructL;
    OnePoleFilter reconstructR;
    // tone3000 (audit Wave E): 24 dB/oct AA + reconstruct cascade for the
    // hi-fi branch. Active only when internalRate_ > 32000 (hi-fi) AND
    // hostSampleRate > 48000 -- the only regime where the host<->internal
    // resampling folds ultrasonic content into the audible band. Every
    // other path (vintage 24k internal, host <= 48k) keeps the one-pole
    // filters above, bit-identically.
    HiFiSteepLP hiFiAAL, hiFiAAR, hiFiReconL, hiFiReconR;
    OnePoleFilter lowPassL;
    OnePoleFilter lowPassR;
    OnePoleFilter highPassL;
    OnePoleFilter highPassR;
    // tone3000: matched-dither low-pass (per channel). The TPDF/shaped dither
    // is added to the output AFTER the signal low-pass (dark), so the dark knob
    // has no effect on the floor's spectral shape -- the "noisy below 9 kHz"
    // bug (the 12-bit floor stays full-spectrum as you darken, so it stands
    // out against the darkened tail). This 1-pole LPF, armed at the SAME cutoff
    // as lowPassL/R (setOutputFilters), low-passes the dither itself to track
    // the dark cutoff, so the floor's high end drops as you darken and tracks
    // the tail's darkening. At dark = 12 kHz the cutoff = Nyquist (24 kHz
    // internal) -> no cut, so the vintage character is preserved at high dark.
    // Deterministic (stateful 1-pole on the seeded dither), so the bit-identity
    // A/B tests (two same-seed renders) stay sample-identical.
    OnePoleFilter ditherLpL;
    OnePoleFilter ditherLpR;
    
    std::vector<float> tempDownL;
    std::vector<float> tempDownR;
    std::vector<float> tempInternalL;   // Reverb input (from downsample)
    std::vector<float> tempInternalR;
    std::vector<float> tempOutL;        // Reverb output (to upsample)
    std::vector<float> tempOutR;
    
    std::mt19937 rng;
    std::uniform_real_distribution<float> dist;
    
    double hostSampleRate;
    int maxDelaySamples;
    
    // --- tone3000 parameter state (stock defaults) ---
    double internalRate_ = kDefaultInternalRate;
    int quantLevels_ = 4096;   // 12-bit = the stock LEVELS
    float noise_ = 1.0f;       // 1 = pure TPDF = the stock dither
    float lpL_ = 0.0f;         // shaped-dither one-pole states (per channel)
    float lpR_ = 0.0f;
    float driveGain_ = 1.0f;   // unity = the stock input path

    // --- tone3000: input DC-block (per channel, before the pre-delay) ---
    float dcPrevL_ = 0.0f, dcPrevR_ = 0.0f;   // x[n-1]
    float dcStateL_ = 0.0f, dcStateR_ = 0.0f;  // y[n-1]

    // --- tone3000: per-mode morph (one-pole glide, per internal sample) ---
    // The fourteen engine-driving values glide from morphCur_ to the per-call
    // targets in morphTgt_: [0] preDelayMs, [1] dampCoef (the derived form
    // of hfDampHz), [2] feedback, [3] allpassFb, [4] earlyLevel, [5]
    // lateLevel, [6] baseDelayMs, [7] in-loop low-end damping coef, [8]
    // wet trim, [9] fdnLevel (Cathedral FDN mix), [10] shimmerLevel
    // (Ambient shimmer-tail mix), [11] hallTankLevel (Hall modulated-tank
    // mix), [12] springLevel (Spring digital-spring mix), [13] fillLevel
    // (CD Plate low-mid fill). Discrete values (numCombs, earlyPattern) snap
    // immediately.
    float morphCur_[14] = {0};
    float morphTgt_[14] = {0};
    bool morphPrimed_ = false;  // first call after prepare/reset snaps
    float morphCoef_ = 0.00025f;

    // --- tone3000: comb delay structure (modulation + L/R spread) ---
    int combOffsetSamp_[MAX_COMBS] = {0};  // per-comb prime-term offset
    int spreadSamp_ = 1;                   // R-bank lag (~0.25 ms: 6 @24k / 12 @48k)
    float stereoSpread_ = 1.0f;            // tone3000: per-mode L/R spread scale (1.0 = stock)
    // tone3000 (Hall/Plate uniqueness pass B): per-mode spectral levers.
    float combPeakHz_ = 0.0f;   // post-comb PEQ centre (0 = no PEQ)
    float combPeakQ_ = 1.0f;
    float combPeakDb_ = 0.0f;   // 0 = bypass (bit-identical)
    float combTaperEnd_ = 1.0f; // 1.0 = flat (bit-identical)
    float hfShelfHz_ = 0.0f;    // post-tank HF shelf corner (0 = no shelf)
    float hfShelfDb_ = 0.0f;    // 0 = bypass (bit-identical)
    float earlyTapSlope_ = 0.05f; // tone3000 (audit C3): early tap LPF slope (0.05 = stock ramp)
    bool earlyFeedMono_ = false;  // tone3000 (wetness restore 2026-12-10): mono-sourced early feed (Rich Plate 16); false = C3 per-channel (bit-identical)
    // Post-comb PEQ biquad (shared coefficients, per-channel state). Applied
    // to the summed comb output -- a feedforward colouration, NOT in the comb
    // feedback path (a boost there pushes the loop gain > 1 at fb ~0.78 and
    // destabilises the comb: the pluck's ~3.2 kHz 4th harmonic excites a
    // runaway 3 kHz resonance). gainDb == 0 -> peqOn_ = false (bypass).
    float peqB0_ = 1.0f, peqB1_ = 0.0f, peqB2_ = 0.0f;
    float peqA1_ = 0.0f, peqA2_ = 0.0f;
    float peqLX1_ = 0.0f, peqLX2_ = 0.0f, peqLY1_ = 0.0f, peqLY2_ = 0.0f;
    float peqRX1_ = 0.0f, peqRX2_ = 0.0f, peqRY1_ = 0.0f, peqRY2_ = 0.0f;
    bool peqOn_ = false;        // false = bypass (bit-identical)
    // Post-tank HF shelf biquad (shared coefficients, per-channel state).
    float shelfB0_ = 1.0f, shelfB1_ = 0.0f, shelfB2_ = 0.0f;
    float shelfA1_ = 0.0f, shelfA2_ = 0.0f;
    float shelfLX1_ = 0.0f, shelfLX2_ = 0.0f, shelfLY1_ = 0.0f, shelfLY2_ = 0.0f;
    float shelfRX1_ = 0.0f, shelfRX2_ = 0.0f, shelfRY1_ = 0.0f, shelfRY2_ = 0.0f;
    bool shelfOn_ = false;      // false = bypass (bit-identical)
    float lfoPhase_ = 0.0f;
    float lfoRate_ = 0.0f;      // Hz
    float lfoDepth_ = 0.0f;     // 0..1; 0 = off (bit-identical)

    double antiAliasCutoff() const {
        return (internalRate_ > 32000.0) ? kAntiAliasFreq48 : kAntiAliasFreq24;
    }
    
    void setupCombs(int numCombs);
    void setupAllpasses();
    void setupEarlyReflections(int pattern);
    // tone3000: arm the image-source early taps (Room mode).
    void setupImageTaps();
    // tone3000 (Hall/Plate uniqueness pass B): re-derive the per-mode spectral
    // biquad coefficients at the current internal rate. Called by the setters
    // and re-armed on a 24k<->48k rate switch (prepare/setInternalRate).
    void rebuildCombPeak();
    void rebuildHfShelf();
    
    int msToSamples(float ms) const { return static_cast<int>(ms * internalRate_ / 1000.0); }
};

//------------------------------------------------------------------------
} // namespace wetverbbuf