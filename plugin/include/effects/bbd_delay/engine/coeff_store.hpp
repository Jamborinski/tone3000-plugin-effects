#pragma once
// Coefficient store: engine constants + runtime-built tables for the BBD
// delay engine. All tables are built once in prepare() and never modified
// during process(). Header-only inline.

#include <cmath>
#include <cstdint>
#include <array>
#include <algorithm>

namespace bbd {

// ---------------------------------------------------------------------------
// Engine constants
// ---------------------------------------------------------------------------

// Base FIR prototype (256 doubles), derived from the BBD cell behaviour.
// Used ONLY to
// derive the write-allpass stage gains (AllpassCoeffs); the 64-tap read FIR
// is a proper windowed-sinc fractional-delay pair (FirCoeffs), not this lobe.
// Sign alternates in 64-element blocks: block0 (0-63) negative,
// block1 (64-127) positive, block2 (128-191) negative, block3 (192-255)
// positive.
inline constexpr double kFirPrototype[256] = {
  0.0, -1.5259e-05, -1.5259e-05, -1.5259e-05, -1.5259e-05, -1.5259e-05, -1.5259e-05, -3.0518e-05,
  -3.0518e-05, -3.0518e-05, -3.0518e-05, -4.5776e-05, -4.5776e-05, -6.1035e-05, -6.1035e-05, -7.6294e-05,
  -7.6294e-05, -9.1553e-05, -0.000106812, -0.000106812, -0.00012207, -0.000137329, -0.000152588, -0.000167847,
  -0.000198364, -0.000213623, -0.000244141, -0.000259399, -0.000289917, -0.000320435, -0.000366211, -0.000396729,
  -0.000442505, -0.000473022, -0.000534058, -0.000579834, -0.00062561, -0.000686646, -0.000747681, -0.000808716,
  -0.00088501, -0.000961304, -0.001037598, -0.001113892, -0.001205444, -0.001296997, -0.00138855, -0.001480103,
  -0.001586914, -0.001693726, -0.001785278, -0.001907349, -0.00201416, -0.002120972, -0.002243042, -0.002349854,
  -0.002456665, -0.002578735, -0.002685547, -0.002792358, -0.00289917, -0.002990723, -0.003082275, -0.003173828,
  -0.003250122, -0.003326416, -0.003387451, -0.003326416, -0.003463745, -0.003479004, -0.003479004, -0.003463745,
  -0.003417969, -0.003372192, -0.00328064, -0.003173828, -0.003051758, -0.002883911, -0.002700806, -0.002487183,
  -0.002227783, -0.001937866, -0.001617432, -0.001266479, -0.000869751, -0.000442505, 3.0518e-05, 0.000549316,
  0.001098633, 0.001693726, 0.002334595, 0.003005981, 0.003723145, 0.004486084, 0.0052948, 0.006118774,
  0.007003784, 0.007919312, 0.008865356, 0.009841919, 0.010848999, 0.011886597, 0.012939453, 0.014022827,
  0.01512146, 0.016235352, 0.017349243, 0.018463135, 0.019577026, 0.020690918, 0.021789551, 0.022857666,
  0.023910522, 0.024932861, 0.025909424, 0.02684021, 0.02772522, 0.028533936, 0.029281616, 0.029937744,
  0.030532837, 0.031005859, 0.031387329, 0.031661987, 0.031814575, 0.031845093, 0.031738281, 0.031478882,
  0.031082153, 0.030517578, 0.029785156, 0.028884888, 0.027801514, 0.026535034, 0.025085449, 0.023422241,
  0.021575928, 0.01953125, 0.01725769, 0.014801025, 0.012115479, 0.009231567, 0.006134033, 0.002822876,
  -0.000686646, -0.004394531, -0.00831604, -0.012420654, -0.016708374, -0.021179199, -0.025817871, -0.030609131,
  -0.035552979, -0.040634155, -0.045837402, -0.051132202, -0.056533813, -0.06199646, -0.067520142, -0.073059082,
  -0.07862854, -0.084182739, -0.089706421, -0.095169067, -0.100540161, -0.105819702, -0.110946655, -0.115921021,
  -0.120697021, -0.125259399, -0.129562378, -0.133590698, -0.137298584, -0.140670776, -0.143676758, -0.146255493,
  -0.148422241, -0.150115967, -0.151306152, -0.15196228, -0.152069092, -0.151596069, -0.150497437, -0.148773193,
  -0.146362305, -0.143264771, -0.139450073, -0.134887695, -0.129577637, -0.123474121, -0.116577148, -0.108856201,
  -0.100311279, -0.090927124, -0.080688477, -0.069595337, -0.057617187, -0.044784546, -0.031082153, -0.01651001,
  -0.001068115, 0.015228271, 0.03237915, 0.050354004, 0.069168091, 0.088775635, 0.109161377, 0.130310059,
  0.152206421, 0.174789429, 0.198059082, 0.221984863, 0.246505737, 0.271591187, 0.297210693, 0.323318481,
  0.349868774, 0.376800537, 0.404083252, 0.431655884, 0.459472656, 0.487472534, 0.515609741, 0.543823242,
  0.572036743, 0.600219727, 0.628295898, 0.656219482, 0.683914185, 0.71131897, 0.738372803, 0.765029907,
  0.791213989, 0.816864014, 0.841949463, 0.866363525, 0.890090942, 0.91305542, 0.935195923, 0.956481934,
  0.976852417, 0.996246338, 1.01461792, 1.031936646, 1.048156738, 1.063217163, 1.07711792, 1.089782715,
  1.101211548, 1.111373901, 1.120223999, 1.127746582, 1.133926392, 1.138763428, 1.142211914, 1.144287109
};

// Mod-LUT per-row scale factors (27 doubles). Rows 0-16 are a decreasing-
// magnitude sequence; rows 17-26 form two symmetric groups.
inline constexpr double kModLutScale[27] = {
  0.0,
  -0.6666666666666666,
  0.6666666666666666,
  0.2857142857142857,
  0.13333333333333333,
  0.06451612903225806,
  0.031746031746031744,
  0.015748031496062992,
  0.00784313725490196,
  0.003913894324853229,
  0.0019550342130987292,
  0.0009770395701025891,
  0.0004884004884004884,
  0.00024417043096081065,
  0.00012207776353537203,
  6.103701895199438e-05,
  3.0518043793392844e-05,
  -0.8,
  -0.4,
  0.4,
  0.8,
  -0.8888888888888888,
  -0.4444444444444444,
  -0.2222222222222222,
  0.2222222222222222,
  0.4444444444444444,
  0.8888888888888888
};

// LFSR tap-walker index tables.
inline constexpr uint8_t kLutTables[3][9] = {
  { 0x01, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },  // size=3: [1, 0, 2]
  { 0x11, 0x12, 0x00, 0x13, 0x14, 0x00, 0x00, 0x00, 0x00 },  // size=5: [17, 18, 0, 19, 20]
  { 0x15, 0x01, 0x16, 0x17, 0x00, 0x18, 0x19, 0x02, 0x1a }   // size=9: [21, 1, 22, 23, 0, 24, 25, 2, 26]
};
inline constexpr int kLutTableSizes[3] = { 3, 5, 9 };

// ---------------------------------------------------------------------------
// Dimensions
// ---------------------------------------------------------------------------
inline constexpr int kDelayLineSize = 2176;     // 0x880
inline constexpr int kAllpassWindow = 32;       // 32-sample allpass window
inline constexpr int kAllpassStages = 5;        // 5 allpass stages
inline constexpr int kFirTaps = 64;             // 64-tap fractional-delay FIR
inline constexpr int kModLutRows = 27;          // 27 rows
inline constexpr int kModLutCols = 64;          // 64 columns
inline constexpr int kBiquadBankSize = 16;      // 16 biquad filters
inline constexpr int kModLutEntries = 32;       // 32-entry mod LUT (mode 0/1)

// ---------------------------------------------------------------------------
// Runtime-built tables (populated by buildAll())
// ---------------------------------------------------------------------------

// The 27×64 modulation LUT. Built from kModLutScale:
//   LUT[r][c] = (float)(pow(2.0, (3.0 - c)/3.0) * kModLutScale[r])  for c=0..62
//   LUT[r][63] = 0.0f
struct ModLut {
  float data[kModLutRows][kModLutCols]{};

  void build() {
    for (int r = 0; r < kModLutRows; ++r) {
      const double scale = kModLutScale[r];
      for (int c = 0; c < 63; ++c) {
        data[r][c] = static_cast<float>(std::pow(2.0, (3.0 - static_cast<double>(c)) / 3.0) * scale);
      }
      data[r][63] = 0.0f;
    }
  }
};

// The 5 allpass stage coefficients, derived from the FIR prototype.
//
// Design: a 5-stage cascaded allpass used for analog-style coloration on
// the write path. Stage gains follow the shape of the prototype's
// interpolation lobe: the lobe (prototype[192..255]) is sampled at five
// evenly spaced points, each sample is normalized by the lobe peak
// (prototype[255]), clamped to [0,1] (the lobe's small negative lead-in
// carries no coloration weight), and linearly mapped onto the target
// stage-gain range [0.3, 0.7]. The result is five distinct, stable
// (|c| <= 0.7 < 1) 1st-order allpass stages with real frequency
// coloration. Signs follow the prototype's 64-element block pattern
// (blocks 0-1 negative, 2-3 positive, block 4 negative).
struct AllpassCoeffs {
  float c[kAllpassStages]{};

  void build() {
    constexpr double kLobePeak = kFirPrototype[255];
    // Sign pattern: 64-element blocks alternate -, +, -, +, -.
    // Stage i covers prototype[i*32 .. i*32+31]; block index = i/2.
    for (int i = 0; i < kAllpassStages; ++i) {
      // Evenly spaced samples across the lobe: 192, 207, 223, 239, 255.
      const int sampleIdx = 192 + (i * (kFirTaps - 1)) / (kAllpassStages - 1);
      const double m = kFirPrototype[sampleIdx] / kLobePeak;
      const float t = static_cast<float>(std::min(1.0, std::max(0.0, m)));
      const float gain = 0.3f + 0.4f * t;
      const int block = (i * 32) / 64;
      const float sign = (block % 2 == 0) ? -1.0f : 1.0f;
      c[i] = sign * gain;
    }
  }
};

// Ideal full-band fractional-delay kernel sample sinc(n - c).
inline double fdKernelSample(int n, double c) {
  const double x = static_cast<double>(n) - c;
  if (std::abs(x) < 1e-12)
    return 1.0;
  const double px = M_PI * x;
  return std::sin(px) / px;
}

// The 64-tap FIR fractional-delay coefficients (P1): a proper windowed-sinc
// fractional-delay PAIR replacing the old read lobe (which was a steep
// lowpass: -12.3 dB @1 kHz, -30 dB @8 kHz -- the root cause of the
// -30 dB/repeat echo darkness).
//
// Each set is an ideal full-band delay kernel sinc(n - c) Hann-windowed over
// the 64-tap support: magnitude ~1 (near-0 dB) with linear phase across the
// audio band, not a lowpass. Centers: set0 at 31.5, set1 at 30.5 -- one
// sample apart, so the DelayKernel's (1-frac)·set0 + frac·set1 blend tracks a
// net read delay of intPart + 0.5 + frac samples (kCenteringOffset absorbs
// the integer part; the +0.5 residual is causal, no look-ahead). The blend
// factor's known linear-interpolation droop (cos(w/2) at frac=0.5, i.e.
// -3 dB worst case at 12 kHz) is inside the P1 targets (first-echo 12 kHz vs
// 500 Hz tilt >= -10 dB, per-repeat HF-vs-LF differential >= -5 dB).
// Both sets are normalized to unity DC gain, so the blend is unity-DC too
// (ReadPathUnityGain).
struct FirCoeffs {
  float set0[kFirTaps]{};
  float set1[kFirTaps]{};

  void build() {
    constexpr double kCenter0 = 31.5;
    constexpr double kCenter1 = 30.5;
    double raw0[kFirTaps], raw1[kFirTaps];
    double sum0 = 0.0, sum1 = 0.0;
    for (int i = 0; i < kFirTaps; ++i) {
      const double w = 0.5 - 0.5 * std::cos(2.0 * M_PI * static_cast<double>(i) /
                                            static_cast<double>(kFirTaps - 1));
      raw0[i] = fdKernelSample(i, kCenter0) * w;
      raw1[i] = fdKernelSample(i, kCenter1) * w;
      sum0 += raw0[i];
      sum1 += raw1[i];
    }
    // Normalize to unity DC gain (divide by tap sum).
    const double inv0 = 1.0 / sum0;
    const double inv1 = 1.0 / sum1;
    for (int i = 0; i < kFirTaps; ++i) {
      set0[i] = static_cast<float>(raw0[i] * inv0);
      set1[i] = static_cast<float>(raw1[i] * inv1);
    }
  }
};

// The 16-entry monotonic lowpass damper bank for the feedback Tone control
// (P3). Tone = brightness (house semantics, aligned with Help.cpp and the
// P20 tone test): index 0 (tone 0) = 400 Hz -- dark, damped repeats; index
// 15 (tone 1) = 12 kHz -- bright. The cutoff sweeps geometrically, so every
// step is ~0.6 dB and the bank is STRICTLY MONOTONIC -- this replaces the old
// tan-based RHP-zero bank, which folded w0 >= 90° via w0 = |π - w0| into 7
// distinct filters behind 16 indices and put every pole at z = -a1 (a +17.7 dB
// resonance at 23 kHz: fixing the read FIR without fixing this bank unleashed
// a 2.29x loop gain at Nyquist -> runaway).
//
// Design (RBJ biquad lowpass, Q = 1/sqrt(2) Butterworth -- no passband peak):
//   fc_i = 400 · (12000/400)^(i/15) Hz
//   w0 = 2π·fc_i/sampleRate;  α = sin(w0)/(2Q)
//   b0 = b2 = (1-cos w0)/2,  b1 = 1-cos w0
//   a0 = 1+α,  a1 = -2·cos w0,  a2 = 1-α   (all normalized by a0)
// Every entry is unconditionally stable with |H| <= 1 everywhere and an exact
// null at Nyquist (b0 - b1 + b2 = 0), so the feedback loop cannot resonate at
// the top of the band at any Tone.
struct BiquadBankCoeffs {
  struct Biquad {
    float b0 = 0, b1 = 0, b2 = 0;
    float a1 = 0, a2 = 0;
  };
  Biquad bank[kBiquadBankSize]{};

  // fc sweep endpoints (Hz) and the Butterworth Q -- the P3 constants.
  static constexpr double kFcMinHz = 400.0;
  static constexpr double kFcMaxHz = 12000.0;
  static constexpr double kQ = 0.7071067811865476;  // 1/sqrt(2)

  void build(double sampleRate = 48000.0) {
    for (int i = 0; i < kBiquadBankSize; ++i) {
      const double t = static_cast<double>(i) / static_cast<double>(kBiquadBankSize - 1);
      const double fc = kFcMinHz * std::pow(kFcMaxHz / kFcMinHz, t);
      const double w0 = 2.0 * M_PI * fc / sampleRate;
      const double cw = std::cos(w0);
      const double sw = std::sin(w0);
      const double alpha = sw / (2.0 * kQ);
      const double a0 = 1.0 + alpha;
      const double b = (1.0 - cw) / 2.0;
      bank[i].b0 = static_cast<float>(b / a0);
      bank[i].b1 = static_cast<float>((2.0 * b) / a0);
      bank[i].b2 = static_cast<float>(b / a0);
      bank[i].a1 = static_cast<float>((-2.0 * cw) / a0);
      bank[i].a2 = static_cast<float>((1.0 - alpha) / a0);
    }
  }
};

// ---------------------------------------------------------------------------
// Aggregate: all runtime tables in one struct for easy allocation
// ---------------------------------------------------------------------------
struct CoeffStore {
  ModLut modLut;
  AllpassCoeffs allpass;
  FirCoeffs fir;
  BiquadBankCoeffs biquadBank;

  // sampleRate only feeds the Tone bank's Hz-to-coefficient mapping; the
  // default keeps standalone/unit callers source-compatible.
  void buildAll(double sampleRate = 48000.0) {
    modLut.build();
    allpass.build();
    fir.build();
    biquadBank.build(sampleRate);
  }
};

}  // namespace bbd
