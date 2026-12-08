// FastWaveTables.h — per-sample table-driven substitutes for std::sin /
// std::tanh on the modelled effects' LFO and saturation paths (Tier-B CPU
// pass, 2026-12). Lane-1 targets: TapeEcho wow/flutter LFOs + hum bed + tape
// saturation, SpringReverb coil LFO + tank saturation, Tremolo sine shape.
// (Lane 2 owns plugin/include/ReverbFastMath.h — namespace t3k::fastmath;
// this header is deliberately a separate namespace/mechanism so the lanes
// stay independent.)
//
// Bar for every entry: max abs error <= ~1e-5 against double libm over the
// real input domains, pinned by test/src/fast_wave_tables_tests.cpp.
// Measured maxima (dense grids, float eval):
//   sinPhase: 1.19e-6 over phase [0,1)   (2048-pt table, linear interp)
//   tanhSat:  1.47e-6 over x in [-8,8]   (2048 intervals, linear, odd symmetry)
//             + 2.25e-7 clamp tail (1 - tanh(8))
// Substitutions that missed the bar were reverted; do not widen a domain
// here without re-measuring.
#pragma once

#include <array>
#include <cmath>

namespace t3k::fastwave {

// ---- sin (phase domain) ------------------------------------------------------
// 2048-point sine wavetable over one cycle with linear interpolation and
// periodic wrap. Phase is in [0,1) cycles — every call site floor-wraps its
// accumulator (TapeEcho lfoPhase_/humPhase_, SpringReverb SpringLine::
// lfoPhase, Tremolo's `if (ph >= 1) ph -= 1`), and the mask below keeps
// out-of-domain values in bounds (values are then approximate, never OOB).
// phase * 2048 is an exact power-of-two scale, so the only error is the
// linear chord error of the table: <= 1.19e-6 vs std::sin (measured; a
// 1024-pt table measured 4.7e-6, a 512-pt table 1.9e-5 — 2048 is the
// smallest power of two with >= 8x margin under the 1e-5 bar).

inline constexpr int kSinTableBits = 11;
inline constexpr int kSinTableSize = 1 << kSinTableBits;

inline const std::array<float, kSinTableSize> kSinTable = [] {
  std::array<float, kSinTableSize> t{};
  for (int i = 0; i < kSinTableSize; ++i)
    t[static_cast<size_t>(i)] =
        static_cast<float>(std::sin(2.0 * 3.14159265358979323846 *
                                    static_cast<double>(i) /
                                    static_cast<double>(kSinTableSize)));
  return t;
}();

// sin(2*pi*phase) for phase in [0,1) cycles. Trunc-toward-zero index +
// fractional part; `f` is exact for the in-domain range (x < 2048).
inline float sinPhase(float phase) noexcept {
  const float x = phase * static_cast<float>(kSinTableSize);
  const int i = static_cast<int>(x);
  const float f = x - static_cast<float>(i);
  const int j = i & (kSinTableSize - 1);  // periodic wrap (no-op in domain)
  const float a = kSinTable[static_cast<size_t>(j)];
  const float b =
      kSinTable[static_cast<size_t>((j + 1) & (kSinTableSize - 1))];
  return a + f * (b - a);
}

// ---- tanh ---------------------------------------------------------------------
// 2048-interval table over [0, 8] (tanh(8) = 1 - 2.25e-7) with linear
// interpolation, odd symmetry via sign restore, and |x| >= 8 clamped to
// +-1 (clamp error <= 1 - tanh(8) = 2.25e-7). Measured max abs error vs
// std::tanh: 1.47e-6 over [-8, 8]. A single polynomial over [-8,8] is not
// viable at this bar (the tanh poles at +-i*pi/2 force ~deg-60 Chebyshev
// for 1e-5); lane 2's piecewise double Horner/exp2 form (ReverbFastMath.h)
// meets the bar too but carries a ~45-cycle serial double chain — the table
// is 2 L1 loads + 1 FMA and has in-repo precedent (ConvolutionReverb's
// clipApply LUT). NaN passes through unchanged (keeps the downstream
// isfinite guards working); +-inf maps to +-1 like libm.

inline constexpr float kTanhClampX = 8.0f;
inline constexpr int kTanhTableIntervals = 2048;
// Index scale = kTanhTableIntervals / kTanhClampX = 256 (exact in binary).
inline constexpr float kTanhIndexScale = 256.0f;

inline const std::array<float, kTanhTableIntervals + 1> kTanhTable = [] {
  std::array<float, kTanhTableIntervals + 1> t{};
  for (int i = 0; i <= kTanhTableIntervals; ++i)
    t[static_cast<size_t>(i)] =
        static_cast<float>(std::tanh(static_cast<double>(kTanhClampX) *
                                     static_cast<double>(i) /
                                     static_cast<double>(kTanhTableIntervals)));
  return t;
}();

inline float tanhSat(float x) noexcept {
  const float ax = std::fabs(x);
  if (!(ax < kTanhClampX))  // true for |x| >= 8 AND for NaN
    return (ax == ax) ? std::copysign(1.0f, x) : x;  // +-1 (incl. inf); NaN through
  const float idx = ax * kTanhIndexScale;  // [0, 2048)
  const int i = static_cast<int>(idx);     // [0, 2047]
  const float f = idx - static_cast<float>(i);
  const float a = kTanhTable[static_cast<size_t>(i)];
  const float b = kTanhTable[static_cast<size_t>(i) + 1];
  return std::copysign(a + f * (b - a), x);
}

}  // namespace t3k::fastwave