// The Opto output stage's transfer (the generated curve of MultiCompOptoOutputStage.hpp) evaluated one sample at a
// time or four at once. Every form performs the same IEEE single-precision operations in the same order (separate
// multiply and add, no fusion; the plugin builds with -ffp-contract=off), so a sample's value does not depend on
// which form computed it. Against optoOutputStageCurve() the only difference is asinh, taken here from its series
// below |y| = 0.25 (relative error under 2e-8) and from ln(|y| + sqrt(y^2 + 1)) above it, with ln from the
// exponent and the atanh series of the mantissa (absolute error under 7e-10): within a few float ulps of the
// library's (CPU-parity campaign, 2026-10-21).
#pragma once

#include "MultiCompOptoOutputStage.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#if defined(__aarch64__)
#include <arm_neon.h>
#elif defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace studiocomp::optocurve
{
// The generated samples with the curve's end values repeated on either side: the four samples around position p
// are kPadded[i .. i + 3] for i = floor(p), the reads optoOutputStageCurve()'s clamped at() makes.
inline constexpr std::array<float, kOptoOutputStageCurve.size() + 3> kPadded = [] {
    std::array<float, kOptoOutputStageCurve.size() + 3> padded{};
    const int last = kOptoOutputStageLast;
    for (int k = 0; k < static_cast<int>(padded.size()); ++k)
        padded[static_cast<size_t>(k)] = kOptoOutputStageCurve[static_cast<size_t>(std::clamp(k - 1, 0, last))];
    return padded;
}();

inline constexpr float kInverseX0 = 1.0f / kOptoOutputStageX0;
inline constexpr float kLn2 = 0.693147181f;
// asinh(y) = y - y^3 / 6 + 3 y^5 / 40 - 15 y^7 / 336 + 105 y^9 / 3456 - ...
inline constexpr float kA3 = -0.166666667f, kA5 = 0.075f, kA7 = -0.0446428571f, kA9 = 0.0303819444f;
// ln m = 2 atanh t, t = (m - 1) / (m + 1): 2 (t + t^3 / 3 + t^5 / 5 + t^7 / 7 + t^9 / 9)
inline constexpr float kT3 = 0.333333333f, kT5 = 0.2f, kT7 = 0.142857143f, kT9 = 0.111111111f;

inline float asinhPart(float y) noexcept
{
    if (!(y == y)) return y;   // NaN stays NaN, so curve() lands it on node 0
    const float a = y < 0.0f ? -y : y;
    float r;
    if (a < 0.25f)
    {
        const float a2 = a * a;
        r = a + a * a2 * (kA3 + a2 * (kA5 + a2 * (kA7 + a2 * kA9)));
    }
    else
    {
        const float v = a + std::sqrt(a * a + 1.0f);
        std::uint32_t bits;
        std::memcpy(&bits, &v, sizeof bits);
        int exponent = static_cast<int>((bits >> 23) & 0xffu) - 127;
        bits = (bits & 0x007fffffu) | 0x3f800000u;
        float m;
        std::memcpy(&m, &bits, sizeof m);
        if (m > 1.41421356f)
        {
            m = m * 0.5f;
            exponent = exponent + 1;
        }
        const float t = (m - 1.0f) / (m + 1.0f);
        const float t2 = t * t;
        r = static_cast<float>(exponent) * kLn2 + 2.0f * (t + t * t2 * (kT3 + t2 * (kT5 + t2 * (kT7 + t2 * kT9))));
    }
    return y < 0.0f ? -r : r;
}

// The output stage's transfer for one sample.
inline float curve(float x) noexcept
{
    constexpr int last = kOptoOutputStageLast;
    const float s = asinhPart(x * kInverseX0);
    // NaN fails the comparison and lands on a finite node, as in optoOutputStageCurve().
    const float raw = (s + kOptoOutputStageSMax) / kOptoOutputStageStep;
    const float position = raw > 0.0f ? (raw < static_cast<float>(last) ? raw : static_cast<float>(last)) : 0.0f;
    const int i = std::min(static_cast<int>(position), last - 1);
    const float t = position - static_cast<float>(i);
    const float* c = kPadded.data() + i;
    const float t2 = t * t, t3 = t2 * t;
    return c[0] * (-0.5f * t3 + t2 - 0.5f * t)
         + c[1] * (1.5f * t3 - 2.5f * t2 + 1.0f)
         + c[2] * (-1.5f * t3 + 2.0f * t2 + 0.5f * t)
         + c[3] * (0.5f * t3 - 0.5f * t2);
}

// curve() for four samples (out[k] = curve(x[k])).
#if defined(__SSE2__) && !defined(__aarch64__)
// Per-lane bitwise selects for the SSE2 curve4 arm (NEON's vbsl): the mask words are the all-ones / zero
// results of cmpps/cmpgt/cmpeq; the and/andnot/or form keeps the reference's operand order and stays NaN/±0
// safe (the WAVE 4 lane policy; SSE4.1 blend instructions are banned for that reason).
inline __m128 selF(__m128i mask, __m128 a, __m128 b) noexcept
{
    return _mm_or_ps(_mm_and_ps(_mm_castsi128_ps(mask), a), _mm_andnot_ps(_mm_castsi128_ps(mask), b));
}
inline __m128i selI(__m128i mask, __m128i a, __m128i b) noexcept
{
    return _mm_or_si128(_mm_and_si128(mask, a), _mm_andnot_si128(mask, b));
}
#endif

inline void curve4(const float* x, float* out) noexcept
{
#if defined(__aarch64__)
    const float32x4_t y = vmulq_f32(vld1q_f32(x), vdupq_n_f32(kInverseX0));
    const uint32x4_t negative = vcltq_f32(y, vdupq_n_f32(0.0f));
    const float32x4_t a = vbslq_f32(negative, vnegq_f32(y), y);
    // Series, |a| < 0.25
    const float32x4_t a2 = vmulq_f32(a, a);
    float32x4_t series = vaddq_f32(vdupq_n_f32(kA7), vmulq_f32(a2, vdupq_n_f32(kA9)));
    series = vaddq_f32(vdupq_n_f32(kA5), vmulq_f32(a2, series));
    series = vaddq_f32(vdupq_n_f32(kA3), vmulq_f32(a2, series));
    series = vaddq_f32(a, vmulq_f32(vmulq_f32(a, a2), series));
    // ln(a + sqrt(a^2 + 1)), |a| >= 0.25
    const float32x4_t v = vaddq_f32(a, vsqrtq_f32(vaddq_f32(a2, vdupq_n_f32(1.0f))));
    const uint32x4_t bits = vreinterpretq_u32_f32(v);
    int32x4_t exponent = vsubq_s32(vreinterpretq_s32_u32(vandq_u32(vshrq_n_u32(bits, 23), vdupq_n_u32(0xffu))),
                                   vdupq_n_s32(127));
    float32x4_t m = vreinterpretq_f32_u32(vorrq_u32(vandq_u32(bits, vdupq_n_u32(0x007fffffu)), vdupq_n_u32(0x3f800000u)));
    const uint32x4_t high = vcgtq_f32(m, vdupq_n_f32(1.41421356f));
    m = vbslq_f32(high, vmulq_f32(m, vdupq_n_f32(0.5f)), m);
    exponent = vbslq_s32(high, vaddq_s32(exponent, vdupq_n_s32(1)), exponent);
    const float32x4_t t = vdivq_f32(vsubq_f32(m, vdupq_n_f32(1.0f)), vaddq_f32(m, vdupq_n_f32(1.0f)));
    const float32x4_t t2 = vmulq_f32(t, t);
    float32x4_t odd = vaddq_f32(vdupq_n_f32(kT7), vmulq_f32(t2, vdupq_n_f32(kT9)));
    odd = vaddq_f32(vdupq_n_f32(kT5), vmulq_f32(t2, odd));
    odd = vaddq_f32(vdupq_n_f32(kT3), vmulq_f32(t2, odd));
    odd = vaddq_f32(t, vmulq_f32(vmulq_f32(t, t2), odd));
    const float32x4_t logarithm = vaddq_f32(vmulq_f32(vcvtq_f32_s32(exponent), vdupq_n_f32(kLn2)),
                                            vmulq_f32(vdupq_n_f32(2.0f), odd));
    const float32x4_t r = vbslq_f32(vcltq_f32(a, vdupq_n_f32(0.25f)), series, logarithm);
    // NaN stays NaN (asinhPart), so the spline below lands it on node 0
    const float32x4_t s = vbslq_f32(vceqq_f32(y, y), vbslq_f32(negative, vnegq_f32(r), r), y);
    // The spline
    constexpr int last = kOptoOutputStageLast;
    const float32x4_t raw = vdivq_f32(vaddq_f32(s, vdupq_n_f32(kOptoOutputStageSMax)), vdupq_n_f32(kOptoOutputStageStep));
    const float32x4_t lastF = vdupq_n_f32(static_cast<float>(last));
    const float32x4_t position = vbslq_f32(vcgtq_f32(raw, vdupq_n_f32(0.0f)),
                                           vbslq_f32(vcltq_f32(raw, lastF), raw, lastF), vdupq_n_f32(0.0f));
    const int32x4_t index = vminq_s32(vcvtq_s32_f32(position), vdupq_n_s32(last - 1));
    const float32x4_t tt = vsubq_f32(position, vcvtq_f32_s32(index));
    const float32x4_t r0 = vld1q_f32(kPadded.data() + vgetq_lane_s32(index, 0));
    const float32x4_t r1 = vld1q_f32(kPadded.data() + vgetq_lane_s32(index, 1));
    const float32x4_t r2 = vld1q_f32(kPadded.data() + vgetq_lane_s32(index, 2));
    const float32x4_t r3 = vld1q_f32(kPadded.data() + vgetq_lane_s32(index, 3));
    // Transpose: c[j] = {r0[j], r1[j], r2[j], r3[j]}
    const float32x4_t lo01 = vzip1q_f32(r0, r1), hi01 = vzip2q_f32(r0, r1);
    const float32x4_t lo23 = vzip1q_f32(r2, r3), hi23 = vzip2q_f32(r2, r3);
    const float32x4_t c0 = vreinterpretq_f32_f64(vzip1q_f64(vreinterpretq_f64_f32(lo01), vreinterpretq_f64_f32(lo23)));
    const float32x4_t c1 = vreinterpretq_f32_f64(vzip2q_f64(vreinterpretq_f64_f32(lo01), vreinterpretq_f64_f32(lo23)));
    const float32x4_t c2 = vreinterpretq_f32_f64(vzip1q_f64(vreinterpretq_f64_f32(hi01), vreinterpretq_f64_f32(hi23)));
    const float32x4_t c3 = vreinterpretq_f32_f64(vzip2q_f64(vreinterpretq_f64_f32(hi01), vreinterpretq_f64_f32(hi23)));
    const float32x4_t t2s = vmulq_f32(tt, tt), t3s = vmulq_f32(t2s, tt);
    const float32x4_t half = vdupq_n_f32(0.5f);
    const float32x4_t w0 = vsubq_f32(vaddq_f32(vmulq_f32(vdupq_n_f32(-0.5f), t3s), t2s), vmulq_f32(half, tt));
    const float32x4_t w1 = vaddq_f32(vsubq_f32(vmulq_f32(vdupq_n_f32(1.5f), t3s), vmulq_f32(vdupq_n_f32(2.5f), t2s)),
                                     vdupq_n_f32(1.0f));
    const float32x4_t w2 = vaddq_f32(vaddq_f32(vmulq_f32(vdupq_n_f32(-1.5f), t3s), vmulq_f32(vdupq_n_f32(2.0f), t2s)),
                                     vmulq_f32(half, tt));
    const float32x4_t w3 = vsubq_f32(vmulq_f32(half, t3s), vmulq_f32(half, t2s));
    float32x4_t y4 = vaddq_f32(vmulq_f32(c0, w0), vmulq_f32(c1, w1));
    y4 = vaddq_f32(y4, vmulq_f32(c2, w2));
    y4 = vaddq_f32(y4, vmulq_f32(c3, w3));
    vst1q_f32(out, y4);
#elif defined(__SSE2__)
    // The x86 counterpart of the NEON body above: the same per-lane IEEE operations in the same order
    // (SSE2 has no fused multiply-add), the nine branches as per-lane mask selects (selF/selI above),
    // and the four coefficient loads + transpose in the NEON form's shape.
    const __m128 y = _mm_mul_ps(_mm_loadu_ps(x), _mm_set1_ps(kInverseX0));
    const __m128i negative = _mm_castps_si128(_mm_cmplt_ps(y, _mm_setzero_ps()));
    const __m128i signBit = _mm_set1_epi32(static_cast<int>(0x80000000u));
    const __m128 a = selF(negative, _mm_xor_ps(y, _mm_castsi128_ps(signBit)), y);   // |y|, sign-flip like vnegq
    // Series, |a| < 0.25
    const __m128 a2 = _mm_mul_ps(a, a);
    __m128 series = _mm_add_ps(_mm_set1_ps(kA7), _mm_mul_ps(a2, _mm_set1_ps(kA9)));
    series = _mm_add_ps(_mm_set1_ps(kA5), _mm_mul_ps(a2, series));
    series = _mm_add_ps(_mm_set1_ps(kA3), _mm_mul_ps(a2, series));
    series = _mm_add_ps(a, _mm_mul_ps(_mm_mul_ps(a, a2), series));
    // ln(a + sqrt(a^2 + 1)), |a| >= 0.25
    const __m128 v = _mm_add_ps(a, _mm_sqrt_ps(_mm_add_ps(a2, _mm_set1_ps(1.0f))));
    const __m128i bits = _mm_castps_si128(v);
    __m128i exponent = _mm_sub_epi32(_mm_and_si128(_mm_srli_epi32(bits, 23), _mm_set1_epi32(0xff)),
                                     _mm_set1_epi32(127));
    __m128 m = _mm_castsi128_ps(_mm_or_si128(_mm_and_si128(bits, _mm_set1_epi32(0x007fffff)),
                                             _mm_set1_epi32(0x3f800000)));
    const __m128i high = _mm_castps_si128(_mm_cmpgt_ps(m, _mm_set1_ps(1.41421356f)));
    m = selF(high, _mm_mul_ps(m, _mm_set1_ps(0.5f)), m);
    exponent = selI(high, _mm_add_epi32(exponent, _mm_set1_epi32(1)), exponent);
    const __m128 t = _mm_div_ps(_mm_sub_ps(m, _mm_set1_ps(1.0f)), _mm_add_ps(m, _mm_set1_ps(1.0f)));
    const __m128 t2 = _mm_mul_ps(t, t);
    __m128 odd = _mm_add_ps(_mm_set1_ps(kT7), _mm_mul_ps(t2, _mm_set1_ps(kT9)));
    odd = _mm_add_ps(_mm_set1_ps(kT5), _mm_mul_ps(t2, odd));
    odd = _mm_add_ps(_mm_set1_ps(kT3), _mm_mul_ps(t2, odd));
    odd = _mm_add_ps(t, _mm_mul_ps(_mm_mul_ps(t, t2), odd));
    const __m128 logarithm =
        _mm_add_ps(_mm_mul_ps(_mm_cvtepi32_ps(exponent), _mm_set1_ps(kLn2)),
                   _mm_mul_ps(_mm_set1_ps(2.0f), odd));
    const __m128 r = selF(_mm_castps_si128(_mm_cmplt_ps(a, _mm_set1_ps(0.25f))), series, logarithm);
    // NaN stays NaN (asinhPart), so the spline below lands it on node 0
    const __m128 s = selF(_mm_castps_si128(_mm_cmpeq_ps(y, y)),
                          selF(negative, _mm_xor_ps(r, _mm_castsi128_ps(signBit)), r), y);
    // The spline
    constexpr int last = kOptoOutputStageLast;
    const __m128 raw =
        _mm_div_ps(_mm_add_ps(s, _mm_set1_ps(kOptoOutputStageSMax)), _mm_set1_ps(kOptoOutputStageStep));
    const __m128 lastF = _mm_set1_ps(static_cast<float>(last));
    const __m128 position = selF(_mm_castps_si128(_mm_cmpgt_ps(raw, _mm_setzero_ps())),
                                 selF(_mm_castps_si128(_mm_cmplt_ps(raw, lastF)), raw, lastF),
                                 _mm_setzero_ps());
    // float -> int the way the scalar's static_cast<int>(position) does (toward zero; position is
    // clamped to [0, last] above, so truncation == floor): cvtps_epi32 rounds by MXCSR (default
    // nearest-even), so round first and subtract one lane where the rounded value overshot the
    // input. (The NEON arm's vcvtq_s32_f32 rounds by FPCR the same way -- on non-integral
    // positions the two forms' index can differ by one; this arm follows the scalar reference.)
    const __m128i rounded = _mm_cvtps_epi32(position);
    const __m128i overshoot =
        _mm_and_si128(_mm_castps_si128(_mm_cmplt_ps(position, _mm_cvtepi32_ps(rounded))),
                      _mm_set1_epi32(1));
    const __m128i positionI = _mm_sub_epi32(rounded, overshoot);
    const __m128i lastMinus1 = _mm_set1_epi32(last - 1);
    // std::min(position, last - 1) as a mask select (the lane policy's vmin form: (b < a) ? b : a).
    const __m128i index = selI(_mm_cmplt_epi32(lastMinus1, positionI), lastMinus1, positionI);
    const __m128 tt = _mm_sub_ps(position, _mm_cvtepi32_ps(index));
    const __m128 r0 = _mm_loadu_ps(kPadded.data() + _mm_cvtsi128_si32(index));
    const __m128 r1 =
        _mm_loadu_ps(kPadded.data() + _mm_cvtsi128_si32(_mm_shuffle_epi32(index, _MM_SHUFFLE(1, 1, 1, 1))));
    const __m128 r2 =
        _mm_loadu_ps(kPadded.data() + _mm_cvtsi128_si32(_mm_shuffle_epi32(index, _MM_SHUFFLE(2, 2, 2, 2))));
    const __m128 r3 =
        _mm_loadu_ps(kPadded.data() + _mm_cvtsi128_si32(_mm_shuffle_epi32(index, _MM_SHUFFLE(3, 3, 3, 3))));
    // Transpose: c[j] = {r0[j], r1[j], r2[j], r3[j]} (the NEON zip form's result).
    const __m128 u0 = _mm_unpacklo_ps(r0, r1), u1 = _mm_unpackhi_ps(r0, r1);
    const __m128 u2 = _mm_unpacklo_ps(r2, r3), u3 = _mm_unpackhi_ps(r2, r3);
    const __m128 c0 = _mm_shuffle_ps(u0, u2, _MM_SHUFFLE(1, 0, 1, 0));
    const __m128 c1 = _mm_shuffle_ps(u0, u2, _MM_SHUFFLE(3, 2, 3, 2));
    const __m128 c2 = _mm_shuffle_ps(u1, u3, _MM_SHUFFLE(1, 0, 1, 0));
    const __m128 c3 = _mm_shuffle_ps(u1, u3, _MM_SHUFFLE(3, 2, 3, 2));
    const __m128 t2s = _mm_mul_ps(tt, tt), t3s = _mm_mul_ps(t2s, tt);
    const __m128 half = _mm_set1_ps(0.5f);
    const __m128 w0 =
        _mm_sub_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(-0.5f), t3s), t2s), _mm_mul_ps(half, tt));
    const __m128 w1 = _mm_add_ps(
        _mm_sub_ps(_mm_mul_ps(_mm_set1_ps(1.5f), t3s), _mm_mul_ps(_mm_set1_ps(2.5f), t2s)),
        _mm_set1_ps(1.0f));
    const __m128 w2 = _mm_add_ps(
        _mm_add_ps(_mm_mul_ps(_mm_set1_ps(-1.5f), t3s), _mm_mul_ps(_mm_set1_ps(2.0f), t2s)),
        _mm_mul_ps(half, tt));
    const __m128 w3 = _mm_sub_ps(_mm_mul_ps(half, t3s), _mm_mul_ps(half, t2s));
    __m128 y4 = _mm_add_ps(_mm_mul_ps(c0, w0), _mm_mul_ps(c1, w1));
    y4 = _mm_add_ps(y4, _mm_mul_ps(c2, w2));
    y4 = _mm_add_ps(y4, _mm_mul_ps(c3, w3));
    _mm_storeu_ps(out, y4);
#else
    for (int k = 0; k < 4; ++k) out[k] = curve(x[k]);
#endif
}

// The curve as the stage oversampler takes it: one sample, or four.
struct OutputCurve
{
    float operator()(float x) const noexcept { return curve(x); }
    static void four(const float* x, float* out) noexcept { curve4(x, out); }
};
} // namespace studiocomp::optocurve
