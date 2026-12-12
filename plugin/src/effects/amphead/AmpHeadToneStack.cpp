#include "AmpHeadToneStack.h"
#include <cmath>
#include <cstring>
#include "AmpHeadAmpCircuits.h"
#include "AmpHeadCircuitMasks.h"
#include "AmpHeadStaticCircuits.h"

namespace {
// Bilinear-transform an s-domain transfer function (ascending powers of s)
// into z-domain coefficients for a direct-form-II transposed IIR.
// num/den have n entries (order n-1). Output: b[0..n-1], a[0..n-1] with
// a[0] == 1, in descending powers of z (coefficient of z^0 first).
template <int MaxN>
void bilinearToIir(const double* num, const double* den, int n, double sampleRate,
                   double* b, double* a) {
  const double w = 2.0 * sampleRate;  // s = w (z-1)/(z+1)
  // poly[k] = coefficients of (z-1)^k (z+1)^(n-1-k), ascending powers of z.
  double poly[MaxN][MaxN]{};
  for (int k = 0; k < n; ++k) {
    // Start from (z+1)^(n-1), then replace factors by (z-1) k times.
    // Compute directly: (z-1)^k (z+1)^(n-1-k) via convolution.
    double acc[MaxN]{};
    acc[0] = 1.0;  // polynomial 1
    int deg = 0;
    // Multiply by (z+1) (n-1-k) times.
    for (int i = 0; i < n - 1 - k; ++i) {
      for (int j = deg + 1; j >= 1; --j)
        acc[j] = acc[j - 1] + acc[j];
      acc[0] = acc[0];  // (z+1): c0' = c0, cj' = c_{j-1} + cj
      ++deg;
    }
    // Multiply by (z-1) k times.
    for (int i = 0; i < k; ++i) {
      for (int j = deg + 1; j >= 1; --j)
        acc[j] = acc[j - 1] - acc[j];
      acc[0] = -acc[0];
      ++deg;
    }
    for (int j = 0; j <= deg; ++j)
      poly[k][j] = acc[j];
  }
  // N(z) = sum_k num[k] w^k (z-1)^k (z+1)^(n-1-k), ascending powers of z.
  double nPoly[MaxN]{};
  double dPoly[MaxN]{};
  double wPow = 1.0;
  for (int k = 0; k < n; ++k) {
    for (int j = 0; j < n; ++j) {
      nPoly[j] += num[k] * wPow * poly[k][j];
      dPoly[j] += den[k] * wPow * poly[k][j];
    }
    wPow *= w;
  }
  // Convert to descending powers of z (z^0 first) and normalize by a0.
  const double a0 = dPoly[n - 1];  // coefficient of z^(n-1)
  for (int m = 0; m < n; ++m) {
    b[m] = nPoly[n - 1 - m] / a0;
    a[m] = dPoly[n - 1 - m] / a0;
  }
}

// Multiply two ascending-power polynomials (nA and nB coeffs -> nA+nB-1).
void polyMul(const double* A, int nA, const double* B, int nB, double* out) {
  std::fill(out, out + nA + nB - 1, 0.0);
  for (int i = 0; i < nA; ++i)
    for (int j = 0; j < nB; ++j)
      out[i + j] += A[i] * B[j];
}

// --- Common-factor cancellation for the ratio polynomials (s-domain) ------
//
// E(s) = [N_cur·D_noon]/[D_cur·N_noon] is formed as raw polynomial products.
// When the cur and noon models share a factor — typically s itself (a DC
// pole/zero pair: both products then have a zero constant term) — the ratio
// carries an exactly-cancelling pole/zero pair. The bilinear transform maps
// that pair to z~+1, and in finite precision the pair SPLITS: the residual
// pole can land slightly OUTSIDE the unit circle (measured: |p|~1.00003 at
// 0 Hz for the Dumble rock model, mid=0). longImpulseStable cannot see it
// (the pair's residue is ~1e-6, so the impulse stays tiny), but a real
// signal pumps the internal integrator of the DF-II realization: measured
// 1.5e5x at 1 kHz within one second, growing ~1.00003 per sample.
//
// Only the EXACT common factors of s are stripped here: common leading zeros
// (a shared factor of s, i.e. a pole/zero pair at s=0) and common trailing
// zeros (a shared factor at s=∞, i.e. a pole/zero pair at s=∞). "Exact" means
// bitwise == 0.0, NOT "small relative to the largest coefficient": these
// polynomials' coefficients span ~16 orders of magnitude (exact closed-form
// R·C scaling), so a coefficient that is 1e-12 of the max still dominates
// |E(jω)| at audio frequencies once the bilinear warp is applied. Measured
// with a relative (1e-9·max) test: it stripped the top s⁴/s⁵ terms of the
// ftmb treble ratio product and flattened its +9 dB HF rise, and at ftmb
// bass-min positions it stripped den's genuine HF roll-off pole (num top
// exactly 0, den top 2.8e-4 — not a common factor). Only == 0.0 separates a
// true common factor from a genuinely small coefficient. Approximate
// root-matching (Durand-Kerner + tolerance) was tried and rejected: on these
// ill-conditioned order-11..13 products it mis-fires and over-cancels factors
// that are not actually common, killing the ftmb/ftb mid and treble filters.
// The residual near-cancelling pairs that are NOT exact s-factors are caught
// downstream by schurCohnStableZ (a pole outside the unit circle), which
// routes the knob to the stable raw fallback.
//
// Both strips matter: the bilinear transform maps s=0 → z=+1 and s=∞ → z=-1,
// so an unstripped common factor leaves a pole exactly on the unit circle
// (D_z(-1) = den[n-1]·w^{n-1}·(-2)^{n-1}). longImpulseStable is blind to it
// (residue ~1e-6) and Schur-Cogn's |λ|→1 test then flips by a few ulps
// between adjacent knob positions — the 5d8/dmbr raw fallback died
// non-deterministically. Stripping the EXACT common factor removes the
// spurious marginal pole while keeping the genuine (strictly-LHP) poles.
//
// Polynomials are ascending powers: p[0] + p[1]·s + ... + p[n-1]·s^(n-1).

static int stripCommonSpowerS(double* num, double* den, int n) {
  // Leading: shared factor of s (pole/zero pair at s=0 → z=+1).
  for (;;) {
    double sn = 0.0, sd = 0.0;
    for (int i = 0; i < n; ++i) {
      sn = std::max(sn, std::abs(num[i]));
      sd = std::max(sd, std::abs(den[i]));
    }
    if (sn <= 0.0 || sd <= 0.0) break;
    if (num[0] == 0.0 && den[0] == 0.0) {
      for (int i = 0; i + 1 < n; ++i) {
        num[i] = num[i + 1];
        den[i] = den[i + 1];
      }
      --n;
    } else {
      break;
    }
  }
  // Trailing: shared factor at s=∞ (pole/zero pair at s=∞ → z=-1). Both top
  // coefficients EXACTLY 0 means the true degree is lower; dropping n is
  // enough (bilinearToIir reads indices 0..n-1 only). Only the COMMON case is
  // trimmed — a lone trailing zero in den (or num) is a genuine HF roll-off
  // pole/zero and must survive; a relative test would strip it (see above).
  for (;;) {
    double sn = 0.0, sd = 0.0;
    for (int i = 0; i < n; ++i) {
      sn = std::max(sn, std::abs(num[i]));
      sd = std::max(sd, std::abs(den[i]));
    }
    if (sn <= 0.0 || sd <= 0.0) break;
    if (num[n - 1] == 0.0 && den[n - 1] == 0.0) {
      --n;
    } else {
      break;
    }
  }
  return n;
}

// Schur-Cohn stability test: all roots of P(z) = c[0]·z^n + c[1]·z^{n-1} +
// ... + c[n] inside the unit circle, for c[0] > 0. Algebraic (no
// root-finding), so it is immune to the Durand-Kerner convergence failures
// the older pole-checker hit on these order-4..15 denominators. This is the
// pole-location test the impulse test lacks: a near-cancelling pole/zero
// pair (residue ~1e-6) leaves the impulse tiny even when the pole sits just
// outside the unit circle — exactly the z~+1 residual integrator the s^k
// strip prevents, or any RHP-zero-derived ratio pole. Each deflation step:
// Q(z) = [P(z) - λP*(z)]/z with λ = c[n]/c[0]; P is stable iff |λ| < 1 and
// Q is stable. A pole at 1.00003 is resolved comfortably in double precision
// (the 1-λ² deflation floor is ~6e-5, i.e. ~1e-12 error amplification).
// Message thread only.
static bool schurCohnStableZ(const double* c, int n) {
  double a[16];
  std::copy(c, c + n + 1, a);
  int deg = n;
  while (deg >= 0) {
    const double lead = a[0];
    if (lead <= 0.0)
      return false;
    if (deg == 0)
      return true;
    const double lam = a[deg] / lead;
    if (std::abs(lam) >= 1.0)
      return false;
    const double scale = lead - lam * a[deg];  // lead·(1-λ²) > 0
    double q[16];
    for (int k = 0; k < deg; ++k)
      q[k] = (a[k] - lam * a[deg - k]) / scale;
    std::copy(q, q + deg, a);  // in-place would corrupt a[deg-k] reads
    --deg;
  }
  return true;
}

// Definitive stability check: run a 20000-sample impulse through the IIR and
// look at how it ends, not at its peak. A stable filter's impulse response
// peaks and then DECAYS toward 0 by the end of the window; a slowly-diverging
// filter (pole just outside the unit circle) is still at or near its peak at
// the end. So the discriminator is the tail: require the last 500 samples to
// have decayed to < 50% of the overall peak. Divergence (|y| > 1e17) is caught
// outright. A flat "peak < 1000" cap was the wrong test: it over-rejected
// bounded resonant filters (eser's raw path peaks at ~2600) while a slow
// instability and a resonant stable filter can share the same peak magnitude —
// only the tail tells them apart. Measured across all 29 circuits: stable
// filters end at tail/peak <= 0.15, unstable ones at ~1.0, so 0.5 sits in a
// wide safe gap. A few 10^5 MACs, on the message thread only.
static bool longImpulseStable(const double* b, const double* a, int n) {
  if (n <= 0)
    return true;
  double d[16] = {};
  double peak = 0.0;
  double tail = 0.0;  // peak magnitude in the last 500 samples
  const int N = 20000;
  const int tailStart = N - 500;
  for (int i = 0; i < N; ++i) {
    const double x = (i == 0) ? 1.0 : 0.0;
    double w = x;
    for (int k = 1; k < n; ++k)
      w -= a[k] * d[k - 1];
    double y = b[0] * w;
    for (int k = 1; k < n; ++k)
      y += b[k] * d[k - 1];
    for (int k = n - 1; k >= 1; --k)
      d[k] = d[k - 1];
    d[0] = w;
    if (!std::isfinite(y) || std::abs(y) > 1e17)
      return false;  // diverged
    const double ay = std::abs(y);
    if (ay > peak)
      peak = ay;
    if (i >= tailStart && ay > tail)
      tail = ay;
  }
  if (peak < 1e-9)
    return true;  // trivially zero-gain
  return tail < 0.5 * peak;
}

// Sustained-excitation stability check. longImpulseStable is residue-weighted
// and blind to the rounding-error pumping of a near-cancelling pole/zero
// pair: the cancellation happens at the OUTPUT, not in the state, so the
// internal DF-II state carries the huge uncancelled mode, amplifies each
// sample's rounding error, and the error feeds back through the
// ill-conditioned recursion. Measured: dmbr at all-max (1,1,1) — impulse
// tail/peak 0.0149 (gate passes) — sustained 1 kHz diverges +6.7% at 8k
// samples (exactly the OneKLevelConstantAcrossKnobs failure value), +16% at
// 32k, unbounded (4e9x by 490k); bht5 (0,0.5,0.25): +1.1% at 8k -> +13% at
// 32k. The old 1e-9-relative strip masked this class by truncating the
// ill-conditioned top terms (and destroying genuine HF response — see
// stripCommonSpowerS); with the exact strip the hazard is real and must be
// gated. This check runs a 1 kHz sine through the realized filter (the same
// double DF-II recursion process() uses) and rejects when the settled level
// exceeds the frequency-response prediction by >3%. Grid-validated over 4875
// circuit x pot positions (39 circuits x 5^3 at 48 kHz): rejects exactly the
// 2 divergent positions above (x1.073, x1.034); every healthy gate-passing
// filter peaks at <= x1.011. 16384 samples — the same message-thread budget
// class as the 20000-sample impulse gate; the deviation path re-runs it only
// when the cached quantized verdict goes stale.
static bool sustainedStable(const double* b, const double* a, int n,
                            double sampleRate) {
  const int order = n - 1;
  if (order <= 0)
    return true;  // no state: cannot diverge
  const double w0 = 2.0 * M_PI * 1000.0 / sampleRate;
  // |H(1 kHz)| prediction — the same coefficient evaluation unityAnchorScale uses.
  double reN = 0.0, imN = 0.0, reD = 0.0, imD = 0.0;
  for (int k = 0; k < n; ++k) {
    const double c = std::cos(w0 * k);
    const double s = std::sin(w0 * k);
    reN += b[k] * c;
    imN -= b[k] * s;
    reD += a[k] * c;
    imD -= a[k] * s;
  }
  const double pred = std::hypot(reN, imN) / std::hypot(reD, imD);
  if (!std::isfinite(pred) || pred <= 1e-12)
    return true;  // degenerate prediction (e.g. a 1 kHz notch): nothing to compare
  double d[16] = {};  // kMaxOrder-sized delay line (order <= kMaxOrder - 1)
  double peak = 0.0;
  const int N = 16384;
  const int tailStart = N - 1024;
  for (int i = 0; i < N; ++i) {
    const double x = std::sin(w0 * i);
    double w = x;
    for (int k = 1; k <= order; ++k)
      w -= a[k] * d[k - 1];
    double y = b[0] * w;
    for (int k = 1; k <= order; ++k)
      y += b[k] * d[k - 1];
    for (int k = order - 1; k >= 1; --k)
      d[k] = d[k - 1];
    d[0] = w;
    if (!std::isfinite(y) || std::abs(y) > 1e17)
      return false;  // diverged
    if (i >= tailStart)
      peak = std::max(peak, std::abs(y));
  }
  return peak <= 1.03 * pred;
}

// Unity-gain anchor: the scale factor that pins |H(1 kHz)| = 1 for an IIR
// with coefficients b/a (n of each, a[0] == 1). The pot positions of the
// amp-head models carry a large ABSOLUTE level swing on top of their tone
// shape (the pot's voltage-divider gain moves with it): in the
// relative-to-noon ratio E(s) = H_cur/H_noon that leak shows up as the 1 kHz
// (and therefore overall) level moving with the knob — e.g. the bass pot
// read "cut the lows, boost everything else, get louder" one way and "boost
// the lows, everything else and the overall level get quieter" the other.
// Multiplying b by 1/|H(1 kHz)| removes exactly that level term; the shape
// (the actual measured curve relative to the 1 kHz anchor) is untouched, and a
// numerator-only scale cannot move a pole, so the stability gate result
// computed before the scale stays valid. At noon E == 1, |H(1 kHz)| == 1,
// so the anchor is a no-op there.
static double unityAnchorScale(const double* b, const double* a, int n, double sampleRate) {
  const double w0 = 2.0 * M_PI * 1000.0 / sampleRate;
  double reN = 0.0, imN = 0.0, reD = 0.0, imD = 0.0;
  for (int k = 0; k < n; ++k) {
    const double c = std::cos(w0 * k);
    const double s = std::sin(w0 * k);
    reN += b[k] * c;
    imN -= b[k] * s;  // z^-k = e^{-j w0 k}
    reD += a[k] * c;
    imD -= a[k] * s;
  }
  const double g = std::hypot(reN, imN) / std::hypot(reD, imD);
  return (std::isfinite(g) && g > 1e-12) ? 1.0 / g : 1.0;
}

// Weak-knob boost table: the pots that move the response by only
// ~0.06-0.33 dB across the full 0..10 sweep (near-dead to the ear). K is the
// target amplification of that knob's contribution (1x -> Kx). K was chosen so
// the knob's max move reaches a "noticeable" level comparable to the healthy
// pots (treble ~2.5 dB, mid ~4 dB): K = target / measured-max-move. See the
// FullSweepPerFrequency analysis (test/src/amphead_tone_report.cpp).
//
// RECALIBRATED after the exact-strip fix. The old measurements (0.06-2.4 dB)
// were taken against the SQUASHED ratio responses — the relative-strip defect
// truncated the top terms of every circuit's ratio product and flattened the
// HF movement (see stripCommonSpowerS). With the true responses restored the
// "near-dead" premise is false for every former entry. Post-fix main-filter
// moves (sweep 0..10 step 0.25, max |E| dB vs noon over 40/250/1k/4k/12k,
// module-faithful path incl. the sustained gate):
//   dc30 treb 1.92 dB — still below the 2.5 dB target: KEEP, K = 2.5/1.92.
//   Already >= target, boost unnecessary, entries dropped: hwtt treb 9.64,
//   dmbr mid 5.97, fpjr 19.00, 5d8 23.04, b45 7.83, bpex 4.84, mars 5.56,
//   bgn 5.03, vox 11.91, ad15 treb 9.39 / mid 6.43, bone 20.02, neve 16.70,
//   bnch 10.53. The knobs now apply their restored true response.
//   Dormant, entries dropped: dmbj treb/mid and 5e3b/5e3n treb — their ratio
//   diverges at EVERY position (impulse gate fails -> raw fallback), so the
//   deviation gate can never pass and the K values were dead code.
// Why the stale entries had to go: they over-amplified 2-7x past target
// (dc30 treb composite reached +20.6 dB @ 12k vs the documented ~2.5 dB
// intent), and the knob-pop bursts tracked the stale gains — dc30/hwtt/neve
// popped 1.64-2.32x as the deviation filter's zero-state charging transient
// was multiplied by (K-1) = 40.7/19.8/2.0. With the recalibrated table those
// bursts are main-filter-only (0.85-1.18x, under the 1.5x cap).
struct WeakKnobBoost {
  const char* id;
  int band;  // 0 bass, 1 mid, 2 treble
  double k;
};
static const WeakKnobBoost kWeakKnobBoosts[] = {
    {"dc30", 2, 2.5 / 1.92},  // treble  1.92 dB -> ~2.5 dB (post-fix measure)
};
static_assert(sizeof(kWeakKnobBoosts) / sizeof(kWeakKnobBoosts[0]) <=
                  AmpHeadToneStack::kWeakKnobGateCacheRows,
              "weak-knob gate cache must have one row per kWeakKnobBoosts "
              "entry");

// Compute the weak-knob DEVIATION filter D_k = E_k - 1, where E_k is the
// relative-to-noon ratio with only `band` at `pos` (others at 0.5). The
// deviation is taken in the Z-DOMAIN from E_k's IIR coefficients:
// D_k = E_k - 1 = (b_Ek - a_Ek) / a_Ek. Its denominator is a_Ek (identical to
// E_k's), so D_k has E_k's poles and is stable exactly where E_k is stable.
// (Taking the deviation in the s-domain instead — (N_k·D_noon - D_k·N_noon)/
// (D_k·N_noon) — introduces common factors of s (E(0)=E(∞)=1) that
// stripCommonSpowerS removes from the denominator, changing the pole set to an
// unstable one for some circuits, e.g. 5e3b/5e3n treble.)
// Returns false if computeCircuit fails or (when gateStability) E_k is
// unstable; on success writes b/a (n coeffs, a[0] == 1) and sets nOut.
// gateStability == false skips the E_k impulse/Schur-Cohn gate — the caller
// then reuses a cached verdict for a nearby (quantized) knob position; the
// deviation coefficients themselves are still computed at the EXACT position.
static bool computeDeviationIir(const char* id, int band, double pos,
                                double sampleRate, double* b, double* a,
                                int& nOut, bool gateStability = true) {
  const int MO = AmpHeadToneStack::kMaxOrder;
  CircCoeffs hk, noon;
  double p[3] = {0.5, 0.5, 0.5};
  p[band] = pos;
  if (!computeCircuit(id, p[0], p[1], p[2], hk))
    return false;
  if (!computeCircuit(id, 0.5, 0.5, 0.5, noon))
    return false;
  auto normalize = [](double* c, int n) {
    double m = 0.0;
    for (int i = 0; i < n; ++i)
      m = std::max(m, std::abs(c[i]));
    if (m > 0.0 && m != 1.0)
      for (int i = 0; i < n; ++i)
        c[i] /= m;
  };
  normalize(hk.num, hk.n);
  normalize(hk.den, hk.n);
  normalize(noon.num, noon.n);
  normalize(noon.den, noon.n);
  // E_k = H_k/H_noon = (N_k·D_noon)/(D_k·N_noon), as an IIR filter.
  double numE[2 * MO]{};
  double denE[2 * MO]{};
  polyMul(hk.num, hk.n, noon.den, noon.n, numE);
  polyMul(hk.den, hk.n, noon.num, noon.n, denE);
  const int nE = stripCommonSpowerS(numE, denE, 2 * hk.n - 1);
  double bE[MO]{};
  double aE[MO]{};
  bilinearToIir<MO>(numE, denE, nE, sampleRate, bE, aE);
  std::fill(bE + nE, bE + MO, 0.0);
  std::fill(aE + nE, aE + MO, 0.0);
  // Pin the 1 kHz level to unity (same anchor the main filter applies) so the
  // deviation is exactly 0 at 1 kHz and the "knobs move tone, not level"
  // property is preserved. A numerator-only scale cannot move a pole.
  const double anchor = unityAnchorScale(bE, aE, nE, sampleRate);
  for (int i = 0; i < nE; ++i)
    bE[i] *= anchor;
  // E_k must be stable (the deviation inherits its poles). Skipped when the
  // caller holds a fresh-enough cached verdict (see setupWeakKnobDeviations):
  // the caller's gate on the final D_k coefficients covers the same
  // stability question at the exact position. The sustained-excitation vote
  // belongs on E_k, not on D_k: D_k carries a 1 kHz notch that forces
  // D_k(1 kHz) == 0 exactly, so a 1 kHz sustained probe of D_k is vacuous,
  // while E_k is anchored to |E_k(1 kHz)| == 1 and the probe is meaningful.
  if (gateStability &&
      (!longImpulseStable(bE, aE, nE) || !schurCohnStableZ(aE, nE - 1) ||
       !sustainedStable(bE, aE, nE, sampleRate)))
    return false;
  // D_k = (bE - aE)/aE.
  double bD[MO]{};
  double aD[MO]{};
  for (int i = 0; i < nE; ++i)
    bD[i] = bE[i] - aE[i];
  std::copy(aE, aE + MO, aD);
  // Cascade a narrow 1 kHz notch so D_k(1 kHz) == 0 EXACTLY (complex). The
  // magnitude anchor pins |E_k(1 kHz)| = 1 but not its phase, leaving
  // D_k(1 kHz) = e^{j phi} - 1 ~= j*phi; the (K-1) boost gain then leaks that
  // residual into the 1 kHz level (the "anchor not holding" failure). The notch
  // (numerator zero at e^{+/- j w0}) forces D_k(1 kHz) = 0 while staying ~1
  // everywhere else (r close to 1). Adds 2 to the order.
  const double w0 = 2.0 * M_PI * 1000.0 / sampleRate;
  const double c = std::cos(w0);
  const double r = 0.99;
  const double bN[3] = {1.0, -2.0 * c, 1.0};
  const double aN[3] = {1.0, -2.0 * r * c, r * r};
  double bNotch[2 * MO]{};
  double aNotch[2 * MO]{};
  polyMul(bD, nE, bN, 3, bNotch);
  polyMul(aD, nE, aN, 3, aNotch);
  const int nN = nE + 2;
  // The notch cascade must fit the caller's kMaxOrder-sized b/a buffers; an
  // order-17 output would overflow them. Today the widest circuit (dmbj,
  // nE = 14) lands exactly at kMaxOrder, but the guard keeps any future
  // higher-order circuit from corrupting memory: a false return makes
  // setupWeakKnobDeviations() skip this deviation filter (graceful
  // degradation to the non-deviation path), never a partial write.
  if (nN > MO) {
    jassert(nN <= MO);
    return false;
  }
  for (int i = 0; i < nN; ++i) {
    b[i] = bNotch[i];
    a[i] = aNotch[i];
  }
  nOut = nN;
  return true;
}
}  // namespace

// The tone-stack library: "Generic" (the plain 3-band EQ) first, then the 35
// actual amp-head circuits. Order is the dropdown order. New entries are
// APPENDED (never inserted) so existing presets' style indices stay valid.
const std::vector<AmpHeadToneStack::ToneStack>&
AmpHeadToneStack::allToneStacks() {
  static const std::vector<ToneStack> list{{
      {"generic", "Generic"},
      // Blackface-era TMB circuits
      {"ftmb", "BF TMB"},
      {"ftb", "BF TB"},
      {"prn", "BF PRN"},
      // Modern-era circuits
      {"fpjr", "Pro J"},
      // Standalone single-channel circuits
      {"6g7", "Blond"},
      {"brwn", "Brownface"},
      // Tweed-era circuits
      {"5f6a", "TWD BMAN"},
      {"5e3b", "TWD DLX (Bright)"},
      {"5e3n", "TWD DLX (Normal)"},
      {"5e2", "TWD PRN"},
      {"5f2a", "TWD PRN2"},
      {"eser", "TWD Era"},
      {"5d8", "TWD WP"},
      // Custom high-gain stacks
      {"dmbj", "D Jazz"},
      {"dmbr", "D Rock"},
      // British high-gain
      {"b45", "Brit 45"},
      {"bpex", "Brit Plexi"},
      {"mars", "Brit 800"},
      // German high-gain
      {"bgn", "Bogged OD"},
      // Boutique bass circuits
      {"mig60", "RUS-60"},
      {"mig100h", "RUS-100H"},
      // Chime-style circuits
      {"vox", "VX Chime"},
      {"dc30", "Peerless 30"},
      // High-headroom transistor
      {"hwtt", "HW DR"},
      {"hwcp", "HW CP"},
      // Vintage English transistor
      {"ad15", "Tangy 15"},
      // High-gain
      {"slo", "Super Hi-Gain"},
      {"rect", "Rec Hi-Gain"},
      {"p50", "Pea50 Hi-Gain"},
      // Bass
      {"aria", "JP Bass"},
      {"svt", "Amped Bass"},
      // Other
      {"tilt", "Tilt"},
      {"bone", "Seesaw"},
      {"bnch", "Bell"},
      {"neve", "Console 73"},
  }};
  return list;
}

const AmpHeadToneStack::ToneStack& AmpHeadToneStack::toneStack(int index) {
  const auto& list = allToneStacks();
  if (index < 0 || index >= (int)list.size())
    index = 0;
  return list[static_cast<size_t>(index)];
}

int AmpHeadToneStack::activeBands(int index) {
  if (isGeneric(index))
    return 7;  // the plain 3-band EQ uses all three
  const char* id = toneStack(index).id;
  // AUTO-GENERATED masks from the tone-stack model controls (tools/gen_amp_circuits.py).
  for (const auto& cm : t3k::amphead::kCircuitMasks)
    if (!std::strcmp(id, cm.id))
      return cm.mask;
  return 7;  // fallback: all three
}

void AmpHeadToneStack::prepare(double newSampleRate) {
  sampleRate = newSampleRate > 0.0 ? newSampleRate : 48000.0;
  // Stability verdicts are sample-rate dependent (bilinear-transformed poles):
  // drop the weak-knob gate cache so every verdict is remade at the new rate.
  for (auto& v : weakKnobGateVerdicts)
    v = WeakKnobGateVerdict{};
  update();
  updateStatic();
  // Snap the generic biquad coefficients to their targets (no 5 ms ramp-from-
  // flat on startup); subsequent knob moves smooth per-sample in process().
  for (int i = 0; i < kNumBands; ++i)
    bands[static_cast<size_t>(i)] = bandTarget[static_cast<size_t>(i)];
  // Same snap for the static cascade (no ramp-from-stale on startup).
  for (int i = 0; i < kNumBands; ++i)
    staticLive[static_cast<size_t>(i)] = staticTarget[static_cast<size_t>(i)];
  resetState();
}

void AmpHeadToneStack::startCircuitCrossfade() {
  // Circuit -> circuit parameter change: crossfade old->new over ~20 ms.
  // Capture the old filter + its live delay-line state BEFORE update()
  // overwrites the coefficients; the new filter starts from a zeroed line and
  // ramps up. The blended output is continuous (no click) and the gain
  // transition is smooth (no volume leap).
  std::copy(bCoeffs, bCoeffs + kMaxOrder, oldB);
  std::copy(aCoeffs, aCoeffs + kMaxOrder, oldA);
  std::copy(&wd[0][0], &wd[0][0] + 2 * kMaxOrder, &oldWd[0][0]);
  oldOrder = iirOrder;
  // Capture the old weak-knob deviation filters (coeffs + live state) too, so
  // the whole system (main + deviations) crossfades as a unit.
  oldNumDev = numDev;
  for (int k = 0; k < numDev; ++k) {
    std::copy(devB[k], devB[k] + kMaxOrder, oldDevB[k]);
    std::copy(devA[k], devA[k] + kMaxOrder, oldDevA[k]);
    // The two channels of band k are NOT contiguous in [2][kMaxWeakKnobs][
    // kMaxOrder] layout (except the last band), so copy each channel.
    std::copy(devWd[0][k], devWd[0][k] + kMaxOrder, oldDevWd[0][k]);
    std::copy(devWd[1][k], devWd[1][k] + kMaxOrder, oldDevWd[1][k]);
    oldDevOrder[k] = devOrder[k];
    oldDevGain[k] = devGain[k];
  }
  update();
  std::fill(std::begin(wd[0]), std::end(wd[1]), 0.0);  // new filter starts fresh
  for (int k = 0; k < kMaxWeakKnobs; ++k) {
    std::fill(devWd[0][k], devWd[0][k] + kMaxOrder, 0.0);
    std::fill(devWd[1][k], devWd[1][k] + kMaxOrder, 0.0);
  }
  fading = true;
  fadePos = 0.0;
  const double fadeSamples = 0.020 * sampleRate;  // ~20 ms
  fadeRate = fadeSamples > 0.0 ? 1.0 / fadeSamples : 1.0;
}

bool AmpHeadToneStack::setBandGain(int band, float value0to10) {
  if (band < 0 || band >= kNumBands)
    return false;
  gains[static_cast<size_t>(band)] = juce::jlimit(0.0f, 10.0f, value0to10);
  // Circuit IIR path: a hard coefficient swap under the running DF-II delay
  // line pumps the slow pole into an audible pop (measured ~10x broadband /
  // ~2x at 1 kHz on the worst circuits). Crossfade old->new instead (the
  // state-carry is preserved inside the old filter, the new one ramps up).
  // Static voicing: the reduced bands are low-order biquads — retarget them
  // and let process()'s per-sample coefficient lerp smooth the move (the
  // same anti-pop mechanism the generic path uses; a hard swap is never
  // needed). Generic biquad path: a plain update() is fine.
  if (!isGeneric(styleIndex)) {
    if (staticVoicing)
      updateStatic();
    else
      startCircuitCrossfade();
  } else {
    update();
  }
  return true;
}

float AmpHeadToneStack::getBandGain(int band) const {
  if (band < 0 || band >= kNumBands)
    return 5.0f;
  return gains[static_cast<size_t>(band)];
}

void AmpHeadToneStack::setStyle(int styleIndexIn) {
  int idx = styleIndexIn < 0 ? 0 : (styleIndexIn >= kNumStyles ? kNumStyles - 1 : styleIndexIn);
  if (idx == styleIndex)
    return;
  // A dry RAW-at-noon circuit (iirOrder == 0) counts as a circuit here too:
  // switching out of it crossfades passthrough -> new filter instead of
  // hard-resetting under a zero-state charging transient.
  const bool wasCircuit = !isGeneric(styleIndex);
  styleIndex = idx;
  const bool nowCircuit = !isGeneric(styleIndex);
  if (wasCircuit && nowCircuit) {
    if (staticVoicing) {
      // Static voicing: retarget the reduced bands for the new circuit; the
      // per-sample coefficient lerp in process() smooths the switch (the
      // same mechanism as knob moves). The DF-II coefficients go stale but
      // are not running — the next Static->Fitted switch recomputes them.
      updateStatic();
    } else {
      startCircuitCrossfade();
    }
  } else {
    // Generic <-> circuit: the two paths have different structures (biquad vs
    // IIR), so a simple reset (a small, brief click) is the honest option.
    update();
    resetState();
    if (staticVoicing && nowCircuit) {
      // Fresh entry into static voicing: snap the cascade to its targets
      // (no ramp-from-stale) with zeroed state, like prepare()/restore().
      updateStatic();
      for (int i = 0; i < kNumBands; ++i)
        staticLive[static_cast<size_t>(i)] = staticTarget[static_cast<size_t>(i)];
    }
  }
}

void AmpHeadToneStack::setPre(bool shouldBePre) {
  if (pre != shouldBePre)
    resetState();
  pre = shouldBePre;
}

void AmpHeadToneStack::setEnabled(bool shouldBeEnabled) {
  if (!enabled && shouldBeEnabled)
    resetState();
  enabled = shouldBeEnabled;
}

void AmpHeadToneStack::setStaticVoicing(bool shouldBeStatic) {
  if (staticVoicing == shouldBeStatic)
    return;
  staticVoicing = shouldBeStatic;
  if (isGeneric(styleIndex))
    return;  // Generic ignores the voicing mode (the toggle is hidden there);
             // the flag rides along for when a circuit style is selected.
  if (shouldBeStatic) {
    // Fitted -> Static: the static cascade enters from zeroed state with the
    // current knobs' targets; the DF-II keeps its live state as the exiting
    // side of the mode crossfade.
    updateStatic();
    for (int i = 0; i < kNumBands; ++i) {
      staticLive[static_cast<size_t>(i)] = staticTarget[static_cast<size_t>(i)];
      staticLive[static_cast<size_t>(i)].resetState();
    }
  } else {
    // Static -> Fitted: the DF-II enters from a zeroed line with freshly
    // recomputed coefficients; the static cascade keeps its live state. Any
    // knob crossfade in flight is subsumed (the entering DF-II starts clean).
    update();
    std::fill(std::begin(wd[0]), std::end(wd[1]), 0.0);
    for (int k = 0; k < kMaxWeakKnobs; ++k) {
      std::fill(devWd[0][k], devWd[0][k] + kMaxOrder, 0.0);
      std::fill(devWd[1][k], devWd[1][k] + kMaxOrder, 0.0);
    }
    fading = false;
    fadePos = 1.0;
  }
  modeFadeToStatic = shouldBeStatic;
  modeFadePos = 0.0;
  modeFading = true;
  const double fadeSamples = 0.020 * sampleRate;  // ~20 ms, same as the circuit crossfade
  modeFadeRate = fadeSamples > 0.0 ? 1.0 / fadeSamples : 1.0;
}

void AmpHeadToneStack::resetState() {
  for (auto& f : bands)
    f.resetState();
  std::fill(std::begin(wd[0]), std::end(wd[1]), 0.0);
  std::fill(std::begin(oldWd[0]), std::end(oldWd[1]), 0.0);
  for (int k = 0; k < kMaxWeakKnobs; ++k) {
    std::fill(devWd[0][k], devWd[0][k] + kMaxOrder, 0.0);
    std::fill(devWd[1][k], devWd[1][k] + kMaxOrder, 0.0);
    std::fill(oldDevWd[0][k], oldDevWd[0][k] + kMaxOrder, 0.0);
    std::fill(oldDevWd[1][k], oldDevWd[1][k] + kMaxOrder, 0.0);
  }
  fading = false;
  fadePos = 1.0;
  // Static voicing: zero the cascade state and cancel any mode crossfade
  // (prepare/restore/enable paths start every engine clean).
  for (auto& f : staticLive)
    f.resetState();
  modeFading = false;
  modeFadePos = 1.0;
}

void AmpHeadToneStack::update() {
  if (isGeneric(styleIndex))
    updateGeneric();
  else {
    updateCircuit();
    setupWeakKnobDeviations();
  }
}

void AmpHeadToneStack::updateGeneric() {
  // Neutral 3-band EQ: the plain tone control the regular NAM block loads.
  static const struct {
    amphead::RbjType type;
    double freq, q, gainDb;
  } cfg[kNumBands] = {
      {amphead::RbjType::LowShelf, 100.0, 0.8, 9.0},
      {amphead::RbjType::Bell, 1000.0, 1.0, 10.0},
      {amphead::RbjType::HighShelf, 3500.0, 0.8, 10.0},
  };
  anyBandActive = false;
  // Per-sample lerp factor for a ~5 ms coefficient-smoothing time constant
  // (anti-pop; see bandTarget). Sample-rate independent.
  coefLerp = 1.0f - static_cast<float>(std::exp(-1.0 / (0.005 * sampleRate)));
  for (int i = 0; i < kNumBands; ++i) {
    const float v = gains[static_cast<size_t>(i)];
    const double gainDb = (v - 5.0f) / 5.0f * cfg[i].gainDb;
    // Compute the TARGET coefficients; process() smooths bands[] toward these.
    amphead::makeRbj(cfg[i].type, cfg[i].freq, gainDb, cfg[i].q, sampleRate,
                     bandTarget[static_cast<size_t>(i)]);
    const bool active = std::abs(static_cast<float>(gainDb)) >= 0.05f;
    bandActive[static_cast<size_t>(i)] = active;
    anyBandActive = anyBandActive || active;
  }
}

namespace {
// Map a static-table type code (0 LowShelf, 1 Bell, 2 HighShelf — see
// AmpHeadStaticCircuits.h) to the runtime RBJ enum.
amphead::RbjType staticRbjType(uint8_t t) {
  switch (t) {
    case 0:
      return amphead::RbjType::LowShelf;
    case 2:
      return amphead::RbjType::HighShelf;
    default:
      return amphead::RbjType::Bell;
  }
}

// The static band row for a circuit id, or nullptr when the id has no static
// voicing. The AmpHeadStaticTableTest rollout guards catch table/dropdown
// drift at build time.
const t3k::amphead::StaticBandRow* findStaticRow(const char* id) {
  for (const auto& row : t3k::amphead::kStaticBands)
    if (std::strcmp(row.id, id) == 0)
      return &row;
  return nullptr;
}
}  // namespace

void AmpHeadToneStack::updateStatic() {
  if (isGeneric(styleIndex))
    return;  // Generic is already the neutral generalized engine.
  const auto* row = findStaticRow(toneStack(styleIndex).id);
  if (row == nullptr)
    return;
  // Same ~5 ms coefficient-smoothing time constant as the generic path
  // (anti-pop; the static branch lerps toward these targets per-sample).
  coefLerp =
      1.0f - static_cast<float>(std::exp(-1.0 / (0.005 * sampleRate)));
  for (int i = 0; i < kNumBands; ++i) {
    const float v = gains[static_cast<size_t>(i)];
    // Asymmetric pot law: below noon the band gain interpolates 0 ->
    // downGainDb, above noon 0 -> upGainDb; both sides pass through 0 at
    // noon (v = 5), so noon transparency stays exact by construction. The
    // per-side gains come from the reduction's separate least-squares fits
    // against each extreme's actual anchored movement (the movements are
    // asymmetric — the 1 kHz anchor redistributes level, and the old
    // symmetric +/-G law was minimax-limited against them).
    const double gainDb = (v >= 5.0f) ? (v - 5.0f) / 5.0f * row->upGainDb[i]
                                      : (5.0f - v) / 5.0f * row->downGainDb[i];
    amphead::makeRbj(staticRbjType(row->type[i]), row->freqHz[i], gainDb,
                     row->q[i], sampleRate,
                     staticTarget[static_cast<size_t>(i)]);
    // Same activity threshold as the generic path (a <0.05 dB band is
    // inaudible; skipping it keeps the all-noon position an exact passthrough).
    staticBandActive[static_cast<size_t>(i)] =
        std::abs(static_cast<float>(gainDb)) >= 0.05f;
  }
}

void AmpHeadToneStack::updateCircuit() {
  // NOTE on delay-line state: this function only recomputes the IIR
  // coefficients. The caller owns the state transition. On a knob move the
  // caller is startCircuitCrossfade() (via setBandGain), which captures the
  // old filter + its live delay-line state, calls this to compute the new
  // coefficients, then zeros the new filter's line and runs a ~20 ms
  // old->new crossfade in process(). That keeps the output continuous (no
  // pop) without a hard reset (no ~200 ms tonal dip): a raw coefficient swap
  // under a loaded DF-II line pumps the slow pole into an audible burst
  // (measured ~10x broadband / ~2x at 1 kHz on the worst circuits). The
  // prepare()/restore paths call this directly and resetState() afterwards.
  const ToneStack& ts = toneStack(styleIndex);
  const double pos[kNumBands] = {
      gains[0] / 10.0, gains[1] / 10.0, gains[2] / 10.0};
  CircCoeffs cur, noon;
  if (!computeCircuit(ts.id, pos[0], pos[1], pos[2], cur) ||
      !computeCircuit(ts.id, 0.5, 0.5, 0.5, noon)) {
    iirOrder = 0;
    return;
  }
  // Normalize the s-domain polynomials: the tone-stack model produces coefficients
  // with a huge dynamic range (1e-5 to 1e12) which breaks the root-finder.
  // Scaling N and D by the same constant doesn't change H(s) = N/D.
  auto normalize = [](double* c, int n) {
    double maxAbs = 0.0;
    for (int i = 0; i < n; ++i)
      maxAbs = std::max(maxAbs, std::abs(c[i]));
    if (maxAbs > 0.0 && maxAbs != 1.0) {
      for (int i = 0; i < n; ++i)
        c[i] /= maxAbs;
    }
  };
  normalize(cur.num, cur.n);
  normalize(cur.den, cur.n);
  normalize(noon.num, noon.n);
  normalize(noon.den, noon.n);
  // Relative-to-noon EQ: E(s) = H_cur(s)/H_noon(s) = [N_cur·D_noon]/[D_cur·N_noon].
  // At noon E == 1 (flat, no EQ); moving a knob applies the deviation from the
  // amp's noon voice. The polynomial normalization (above) prevents the
  // high-dynamic-range coefficients from breaking the root-finder.
  double numE[2 * kMaxOrder]{};
  double denE[2 * kMaxOrder]{};
  polyMul(cur.num, cur.n, noon.den, noon.n, numE);
  polyMul(cur.den, cur.n, noon.num, noon.n, denE);
  // Strip exact common factors of s from the ratio (see stripCommonSpowerS):
  // a shared s^k (DC pole/zero pair) leaves a near-cancelling pair at z~+1
  // whose residual pole can land slightly outside the unit circle — invisible
  // to the impulse gate, but pumped to 1.5e5x within a second under a real
  // signal (Dumble rock, mid=0); a shared s=∞ factor leaves one at z=-1 and
  // flips Schur-Cogn by ulps (5d8/dmbr raw fallback). The strips are exact:
  // E(s) is unchanged.
  const int nE = stripCommonSpowerS(numE, denE, 2 * cur.n - 1);
  bilinearToIir<kMaxOrder>(numE, denE, nE, sampleRate, bCoeffs, aCoeffs);
  // bilinearToIir writes nE coefficients (an (nE-1)-order filter) but leaves
  // aCoeffs[nE..] untouched. Clear them so a later lower-order fallback (or
  // process(), which indexes a[1..iirOrder]) can never read a stale value from
  // this higher-order transform.
  std::fill(bCoeffs + nE, bCoeffs + kMaxOrder, 0.0);
  std::fill(aCoeffs + nE, aCoeffs + kMaxOrder, 0.0);
  // Stability gate: the definitive test is longImpulseStable (a 20000-sample
  // impulse that detects divergence and bounds the peak). The algebraic
  // pre-tests are NOT reliable here and must not veto the impulse result:
  //   - juryStable() reverses its input, but bilinearToIir emits DESCENDING
  //     powers, so it tests the reciprocal polynomial and false-negatives
  //     every stable high-order filter.
  //   - polesInsideUnitCircle() falls back to Durand-Kerner, which fails to
  //     converge on these order-4..15 denominators (residual blows past the
  //     1e-4 scale) and rejects stable filters.
  // Gating longImpulseStable behind them (the old `juryStable || (poles &&
  // impulse)` form) silently dropped 5e3b/5e3n/eser/dmbj/dmbr to iirOrder=0
  // (dry passthrough -> dead knobs) and left 5d8/hwtt/brwn alive only at some
  // pot positions. The impulse test alone is correct: it passes the stable
  // raw filters (bounded peak) and rejects the truly-unstable ratios (RHP
  // poles diverge past 1e17 well within 20000 samples). Runs on the message
  // thread only, so the 20000-sample cost is not on the audio path.
  // juryStableZ is added as a SECOND, independent gate: the impulse test is
  // residue-weighted and is blind to a near-cancelling pole/zero pair whose
  // pole sits just outside the unit circle (the z~+1 residual integrator,
  // |p|~1.00003: impulse stays ~1e-6, a real signal grows 1.00003/sample).
  // the algebraic Schur-Cohn test sees the pole location directly. A failed
  // vote routes the knob to the raw fallback below (stable per Routh-Hurwitz),
  // never to a dead passthrough.
  const bool impR = longImpulseStable(bCoeffs, aCoeffs, nE);
  const bool scR = schurCohnStableZ(aCoeffs, nE - 1);
  // Sustained-excitation vote (see sustainedStable): the impulse gate cannot
  // see the rounding-error pumping of near-cancelling pairs; a failed vote
  // routes the knob to the raw fallback below like an unstable ratio.
  const bool susR =
      impR && scR && sustainedStable(bCoeffs, aCoeffs, nE, sampleRate);
  if (susR) {
    // Pin the 1 kHz level to unity so the knobs move tone, not overall
    // level (see unityAnchorScale).
    const double anchor = unityAnchorScale(bCoeffs, aCoeffs, nE, sampleRate);
    for (int m = 0; m < nE; ++m)
      bCoeffs[m] *= anchor;
    iirOrder = nE - 1;  // nE coeffs = (nE-1)-order; process() reads a[1..iirOrder]
    return;
  }
  // RAW dry-at-noon (user-delegated decision ① of the 8-item tonestack
  // list, 2026-12-08; noon rule spec spc-1796764095628-60081): when the
  // ratio is rejected AND every pot sits in the noon quantization bin —
  // the SAME kWeakKnobGateQuant binning the weak-knob stability gate uses,
  // not a second noon definition — the raw fallback below would process
  // noon through the 1 kHz-anchored H_noon. That response is NOT the
  // identity (measured noon coloration 1.09-2.53x on 5e3b/5e3n/eser/dmbj),
  // violating the rule that at noon the controls must not affect the model
  // at all. Go dry instead: iirOrder = 0 → process() passes the buffer
  // through untouched, output == input exactly — the same transparency
  // class as the ratio path's identity at noon on the clean stacks.
  // Engage/disengage when a pot crosses the noon boundary is pop-safe:
  // setBandGain/setStyle crossfade out of the dry state (oldOrder == 0 →
  // the old side of the blend is the passthrough), and process() runs the
  // smoothstep old->new blend in both directions. Off-noon positions are
  // UNAFFECTED: the raw fallback still applies there exactly as before.
  const int noonQuant =
      juce::roundToInt(0.5f * static_cast<float>(kWeakKnobGateQuant));
  bool allNoon = true;
  for (int b = 0; b < kNumBands; ++b) {
    const double potPos = gains[static_cast<size_t>(b)] / 10.0;
    if (juce::roundToInt(static_cast<float>(potPos * kWeakKnobGateQuant)) !=
        noonQuant) {
      allNoon = false;
      break;
    }
  }
  if (allNoon) {
    iirOrder = 0;  // dry passthrough: output == input, noon stays flat
    return;
  }
  // Ratio unstable: fall back to the raw circuit response (stable per
  // Routh-Hurwitz). The noon response will have the amp's natural voice
  // instead of flat, but the knobs work.
  //
  // The raw model carries the SAME structural hazard as the ratio: some
  // circuits (5d8/dmbr) have a pole-zero pair exactly at s=∞ (both top
  // coefficients zero), which the bilinear transform maps to a pole on the
  // unit circle at z=-1. longImpulseStable is blind to it (residue ~0) and
  // Schur-Cogn's |λ|→1 test then flips by a few ulps between adjacent knob
  // positions, so the knob dies non-deterministically. Strip the exact common
  // factors first (the raw response is unchanged) so the transform sees only
  // the genuine, strictly-LHP poles.
  double rNum[kMaxOrder], rDen[kMaxOrder];
  std::copy(cur.num, cur.num + cur.n, rNum);
  std::copy(cur.den, cur.den + cur.n, rDen);
  const int nR = stripCommonSpowerS(rNum, rDen, cur.n);
  bilinearToIir<kMaxOrder>(rNum, rDen, nR, sampleRate, bCoeffs, aCoeffs);
  std::fill(bCoeffs + nR, bCoeffs + kMaxOrder, 0.0);
  std::fill(aCoeffs + nR, aCoeffs + kMaxOrder, 0.0);
  // Same unity anchor on the raw path: its absolute level (the amp's voice
  // gain) must not swing with the knobs either.
  const double anchorRaw = unityAnchorScale(bCoeffs, aCoeffs, nR, sampleRate);
  for (int m = 0; m < nR; ++m)
    bCoeffs[m] *= anchorRaw;
  const bool impF = longImpulseStable(bCoeffs, aCoeffs, nR);
  const bool scF = schurCohnStableZ(aCoeffs, nR - 1);
  iirOrder = (impF && scF) ? nR - 1 : 0;
}

void AmpHeadToneStack::setupWeakKnobDeviations() {
  numDev = 0;
  if (iirOrder <= 0)
    return;  // dead main filter: no response to amplify
  const ToneStack& ts = toneStack(styleIndex);
  // Tick-cost guard: setBandGain fires on EVERY knob tick and the stability
  // gates (a 20000-sample impulse + Schur-Cohn deflation, per deviation)
  // dominate it. The stability verdict varies smoothly with pot position, so
  // it is cached per table row and re-made only when the band's quantized
  // position (1/64 of travel) changes. The coefficients are ALWAYS computed
  // at the exact position, so the released knob equals the exact position —
  // no audible stepping; only the safety-net verdict can be one bin stale,
  // and a stale verdict can at most mis-gate a filter whose poles moved by
  // less than 1/64 of the pot travel since the verdict was made.
  int row = 0;
  for (const auto& wk : kWeakKnobBoosts) {
    const int thisRow = row++;
    if (std::strcmp(ts.id, wk.id) != 0)
      continue;
    if (numDev >= kMaxWeakKnobs)
      break;
    const double pos = gains[static_cast<size_t>(wk.band)] / 10.0;
    const int quantPos =
        juce::roundToInt(static_cast<float>(pos * kWeakKnobGateQuant));
    auto& verdict = weakKnobGateVerdicts[static_cast<size_t>(thisRow)];
    const bool verdictFresh = verdict.quantPos == quantPos;
    double b[kMaxOrder]{};
    double a[kMaxOrder]{};
    int n = 0;
    if (!computeDeviationIir(ts.id, wk.band, pos, sampleRate, b, a, n,
                             /*gateStability=*/!verdictFresh))
      continue;
    // Gate the deviation filter (it shares E_k's poles, so it is stable where
    // E_k is; the gate is a safety net). Re-run only when the quantized
    // position changed; otherwise reuse the cached verdict for this row.
    bool stable;
    if (verdictFresh) {
      stable = verdict.stable;
    } else {
      stable = longImpulseStable(b, a, n) && schurCohnStableZ(a, n - 1);
      verdict.quantPos = quantPos;
      verdict.stable = stable;
    }
    if (!stable)
      continue;
    std::copy(b, b + kMaxOrder, devB[numDev]);
    std::copy(a, a + kMaxOrder, devA[numDev]);
    devOrder[numDev] = n - 1;
    devGain[numDev] = wk.k - 1.0;
    ++numDev;
  }
}

void AmpHeadToneStack::process(juce::AudioBuffer<float>& buffer) {
  const int numSamples = buffer.getNumSamples();
  const int numChannels = juce::jmin(buffer.getNumChannels(), 2);

  if (isGeneric(styleIndex)) {
    // Anti-pop: smooth the biquad coefficients toward their targets per-sample
    // (a hard swap under a loaded TDF2 state pumps a transient, ~3.2x on the
    // 1 kHz bell when maxing mid). Then apply the active biquads in series.
    for (int ch = 0; ch < numChannels; ++ch) {
      auto* data = buffer.getWritePointer(ch);
      for (int i = 0; i < numSamples; ++i) {
        for (int b = 0; b < kNumBands; ++b) {
          auto& f = bands[static_cast<size_t>(b)];
          auto& t = bandTarget[static_cast<size_t>(b)];
          // Audit W2-5: the exact-snap lerp (the static path's law) -- the raw
          // per-sample lerp stalls a few ulps short of the target and the
          // DC-null filters' cancellation leaks (AmpHeadBiquad.h contract).
          amphead::lerpCoefs(f, t, coefLerp, amphead::kCoefSnapEps);
        }
        float x = data[i];
        for (int b = 0; b < kNumBands; ++b)
          if (bandActive[static_cast<size_t>(b)])
            x = bands[static_cast<size_t>(b)].processSample(x, ch);
        data[i] = x;
      }
    }
    return;
  }

  // Circuit IIR: direct-form-II delay line. The system is the main ratio
  // filter PLUS (for weak knobs) one deviation filter each, summed with a
  // gain. When a style/knob crossfade is in progress, the old system (own
  // state) and the new system run in parallel and the outputs are blended
  // old->new; the fade advances once per sample.
  const int order = iirOrder;
  const double* b = bCoeffs;
  const double* a = aCoeffs;
  // Run one DF-II filter on x, updating its delay line d in place, and return
  // the output sample.
  auto runIir = [](double* d, int ord, const double* bb, const double* aa,
                   double x) -> double {
    double w = x;
    for (int k = 1; k <= ord; ++k)
      w -= aa[k] * d[static_cast<size_t>(k - 1)];
    double y = bb[0] * w;
    for (int k = 1; k <= ord; ++k)
      y += bb[k] * d[static_cast<size_t>(k - 1)];
    for (int k = ord - 1; k >= 1; --k)
      d[static_cast<size_t>(k)] = d[static_cast<size_t>(k - 1)];
    d[0] = w;
    return y;
  };
  // One sample of the FITTED system: main ratio + weak-knob deviation
  // filters, or the passthrough when the new side is dry (order == 0 —
  // disengage into RAW dry-at-noon). When a knob crossfade is in flight, the
  // old system (own live state; itself possibly dry — oldOrder == 0, output
  // then the passthrough x) runs in parallel and the outputs blend old->new
  // with tBlend. Shared by the circuit branch and the Fitted<->Static mode
  // crossfade, where the DF-II is one of the two engines.
  auto runFitted = [&](double x, int ch, double tBlend) -> double {
    double yNew = x;
    if (order > 0) {
      yNew = runIir(wd[static_cast<size_t>(ch)], order, b, a, x);
      for (int k = 0; k < numDev; ++k)
        yNew += devGain[k] *
                runIir(devWd[static_cast<size_t>(ch)][k], devOrder[k], devB[k],
                       devA[k], x);
    }
    if (!fading)
      return yNew;
    double yOld = x;
    if (oldOrder > 0) {
      yOld = runIir(oldWd[static_cast<size_t>(ch)], oldOrder, oldB, oldA, x);
      for (int k = 0; k < oldNumDev; ++k)
        yOld += oldDevGain[k] *
                runIir(oldDevWd[static_cast<size_t>(ch)][k], oldDevOrder[k],
                       oldDevB[k], oldDevA[k], x);
    }
    return yOld * (1.0 - tBlend) + yNew * tBlend;
  };
  // One sample of the STATIC system: the reduced band cascade (per-channel
  // state lives inside the Biquads); inactive bands are skipped, so the
  // all-noon position is exact passthrough.
  auto runStatic = [&](double x, int ch) -> double {
    double y = x;
    for (int band = 0; band < kNumBands; ++band)
      if (staticBandActive[static_cast<size_t>(band)])
        y = staticLive[static_cast<size_t>(band)].processSample(
            static_cast<float>(y), ch);
    return y;
  };
  // Anti-pop coefficient smoothing for the static cascade: once per sample
  // (both channels share the coefficients), same ~5 ms time constant and
  // exact-snap lerp as the mechanism the generic path uses.
  auto lerpStaticCoefs = [&]() {
    for (int band = 0; band < kNumBands; ++band)
      amphead::lerpCoefs(staticLive[static_cast<size_t>(band)],
                         staticTarget[static_cast<size_t>(band)], coefLerp,
                         amphead::kCoefSnapEps);
  };

  if (!staticVoicing) {
    // Fitted circuit path.
    // Dry passthrough with no crossfade in progress (RAW dry-at-noon, or a
    // dead filter): the buffer goes out untouched — output == input exactly.
    if (order <= 0 && !fading)
      return;
    const bool doFade = fading;
    for (int i = 0; i < numSamples; ++i) {
      // Shaped crossfade: smoothstep instead of a linear ramp (zero slope at
      // both ends; endpoints map to endpoints, so the non-fade path and the
      // settled steady state are unchanged). Measured reason: aria bass-max
      // applies a +26 dB anchor filter (its model carries a genuine -26 dB
      // notch at 1 kHz that the unity anchor re-pins); the zero-state charging
      // transient peaks 5.33x inside the first 5 ms and a linear blend at
      // t=0.243 exposed 1.78x of steady state (pop cap 1.5x). Smoothstep
      // halves the early blend (t=0.151 at that sample) -> 1.32x, at the same
      // 20 ms duration — no added latency, output stays continuous.
      const double tLin = doFade ? fadePos : 1.0;
      const double t = tLin * tLin * (3.0 - 2.0 * tLin);
      for (int ch = 0; ch < numChannels; ++ch) {
        auto* data = buffer.getWritePointer(ch);
        data[i] = static_cast<float>(runFitted(data[i], ch, t));
      }
      if (doFade) {
        fadePos += fadeRate;
        if (fadePos >= 1.0) {
          fadePos = 1.0;
          fading = false;
        }
      }
    }
    return;
  }

  if (!modeFading) {
    // Static voicing: per-sample coefficient smoothing + the series cascade.
    for (int i = 0; i < numSamples; ++i) {
      lerpStaticCoefs();
      for (int ch = 0; ch < numChannels; ++ch) {
        auto* data = buffer.getWritePointer(ch);
        data[i] = static_cast<float>(runStatic(data[i], ch));
      }
    }
    return;
  }

  // Fitted<->Static mode crossfade: both engines run — the entering one
  // started from zeroed state in setStaticVoicing (it ramps up from
  // silence), the exiting one keeps its live state — and the outputs blend
  // with the same smoothstep shape (t weights the ENTERING side). A knob-move
  // circuit crossfade may be in flight at the same time; the two blends
  // compose (runFitted handles the inner one).
  const bool toStatic = modeFadeToStatic;
  for (int i = 0; i < numSamples; ++i) {
    const double tLin = modeFadePos;
    const double t = tLin * tLin * (3.0 - 2.0 * tLin);
    lerpStaticCoefs();
    const double knobLin = fading ? fadePos : 1.0;
    const double tKnob = knobLin * knobLin * (3.0 - 2.0 * knobLin);
    for (int ch = 0; ch < numChannels; ++ch) {
      auto* data = buffer.getWritePointer(ch);
      const double x = data[i];
      const double yFit = runFitted(x, ch, tKnob);
      const double ySt = runStatic(x, ch);
      data[i] = static_cast<float>(toStatic ? yFit * (1.0 - t) + ySt * t
                                            : ySt * (1.0 - t) + yFit * t);
    }
    if (fading) {
      fadePos += fadeRate;
      if (fadePos >= 1.0) {
        fadePos = 1.0;
        fading = false;
      }
    }
    modeFadePos += modeFadeRate;
    if (modeFadePos >= 1.0) {
      modeFadePos = 1.0;
      modeFading = false;
    }
  }
}

juce::ValueTree AmpHeadToneStack::toValueTree() const {
  juce::ValueTree tree("AmpHeadToneStack");
  tree.setProperty("style", styleIndex, nullptr);
  tree.setProperty("pre", pre, nullptr);
  tree.setProperty("enabled", enabled, nullptr);
  tree.setProperty("static", staticVoicing, nullptr);
  for (int i = 0; i < kNumBands; ++i)
    tree.setProperty("gain" + juce::String(i), static_cast<double>(gains[static_cast<size_t>(i)]), nullptr);
  return tree;
}

void AmpHeadToneStack::restoreFromValueTree(const juce::ValueTree& tree) {
  styleIndex = 0;
  pre = false;
  enabled = true;
  staticVoicing = false;  // absent state = Fitted (preset migration)
  for (int i = 0; i < kNumBands; ++i)
    gains[static_cast<size_t>(i)] = 5.0f;
  if (tree.isValid()) {
    // Audit W2-5: hostile/corrupt-preset guard. The live setters clamp every
    // value they accept (setBandGain [0,10], setStyle [0, kNumStyles-1]);
    // restore used to write the fields RAW, so a corrupt preset could land
    // out-of-range or non-finite style/gain values the knobs can never
    // produce (the audit measured a +142 dB shelf that way). A value is
    // accepted only when finite and inside the legal range; anything else
    // falls back to the missing-key default above.
    const double styleRaw = tree.getProperty("style", 0.0);
    if (std::isfinite(styleRaw)) {
      if (styleRaw < 0.0)
        styleIndex = 0;
      else if (styleRaw >= static_cast<double>(kNumStyles))
        styleIndex = kNumStyles - 1;
      else
        styleIndex = static_cast<int>(styleRaw);
    }
    pre = static_cast<bool>(tree.getProperty("pre", false));
    enabled = static_cast<bool>(tree.getProperty("enabled", true));
    staticVoicing = static_cast<bool>(tree.getProperty("static", false));
    for (int i = 0; i < kNumBands; ++i) {
      const float g =
          static_cast<float>(tree.getProperty("gain" + juce::String(i), 5.0));
      gains[static_cast<size_t>(i)] =
          std::isfinite(g) ? juce::jlimit(0.0f, 10.0f, g) : 5.0f;
    }
  }
  update();
  updateStatic();
  // Snap the generic biquad coefficients to their targets (preset load); knob
  // moves afterwards smooth per-sample in process().
  for (int i = 0; i < kNumBands; ++i)
    bands[static_cast<size_t>(i)] = bandTarget[static_cast<size_t>(i)];
  // Same snap for the static cascade.
  for (int i = 0; i < kNumBands; ++i)
    staticLive[static_cast<size_t>(i)] = staticTarget[static_cast<size_t>(i)];
  resetState();
}

// Audit W2-5 (test seam): live bands first, then target bands, band-major
// [b0,b1,b2,a1,a2]. See the header comment.
std::vector<float> AmpHeadToneStack::copyGenericCoefsForTesting() const {
  std::vector<float> out;
  out.reserve(static_cast<size_t>(kNumBands) * 10);
  for (int pass = 0; pass < 2; ++pass) {
    for (int i = 0; i < kNumBands; ++i) {
      const amphead::Biquad& b =
          pass == 0 ? bands[static_cast<size_t>(i)]
                    : bandTarget[static_cast<size_t>(i)];
      out.push_back(b.b0);
      out.push_back(b.b1);
      out.push_back(b.b2);
      out.push_back(b.a1);
      out.push_back(b.a2);
    }
  }
  return out;
}
