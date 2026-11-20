#include "AmpHeadToneStack.h"
#include <cmath>
#include "AmpHeadAmpCircuits.h"
#include "AmpHeadCircuitMasks.h"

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

// Definitive IIR stability test: all poles (roots of the denominator a, with
// a[0] = 1) strictly inside the unit circle. The old 400-sample impulse test
// was a FALSE NEGATIVE for the higher-order relative-to-noon ratios (dmbr,
// dmbj, 5d8): a pole at radius 1.001 grows as 1.001^n and is invisible in 400
// samples, so the guard passed filters that diverge to 1e25+ (the "loud
// noise"). Durand-Kerner (Weierstrass) finds all n roots simultaneously.
struct Cplx {
  double re, im;
};
static Cplx cMul(const Cplx& p, const Cplx& q) {
  return {p.re * q.re - p.im * q.im, p.re * q.im + p.im * q.re};
}
static void durandKerner(const double* a, int n, Cplx* r) {
  // P(z) = a[0] z^n + a[1] z^(n-1) + ... + a[n] (n+1 coeffs, degree n, n
  // roots). Horner's method.
  auto P = [&](const Cplx& z) {
    Cplx acc{a[0], 0.0};
    for (int k = 1; k <= n; ++k)
      acc = {acc.re * z.re - acc.im * z.im + a[k], acc.re * z.im + acc.im * z.re};
    return acc;
  };
  for (int i = 0; i < n; ++i) {  // initial guesses: scaled roots of unity
    const double ang = 2.0 * 3.14159265358979323846 * i / n;
    r[i] = {0.9 * std::cos(ang), 0.9 * std::sin(ang)};
  }
  for (int iter = 0; iter < 500; ++iter) {
    double maxDelta = 0.0;
    for (int i = 0; i < n; ++i) {
      const Cplx num = P(r[i]);
      Cplx den{1.0, 0.0};
      for (int j = 0; j < n; ++j)
        if (j != i)
          den = cMul(den, {r[i].re - r[j].re, r[i].im - r[j].im});
      const double m2 = den.re * den.re + den.im * den.im;
      if (m2 < 1e-300)
        continue;  // coincident roots; skip this root this step
      const double dRe = (num.re * den.re + num.im * den.im) / m2;
      const double dIm = (num.im * den.re - num.re * den.im) / m2;
      r[i].re -= dRe;
      r[i].im -= dIm;
      maxDelta = std::max(maxDelta, std::abs(dRe) + std::abs(dIm));
    }
    if (maxDelta < 1e-13)
      break;
  }
}
// Jury stability test: O(n^2), always definitive. Checks that all roots of
// P(z) = a[0]z^n + a[1]z^(n-1) + ... + a[n] are strictly inside the unit circle.
static bool juryStable(const double* a, int n) {
  if (n <= 0)
    return true;
  if (n == 1)
    return std::abs(a[1]) < std::abs(a[0]);
  // a[] is in ASCENDING powers: a[0] + a[1]z + ... + a[n]z^n.
  // The Jury test works on descending powers, so we reverse internally.
  double d[16];
  for (int k = 0; k <= n; ++k)
    d[k] = a[n - k];
  // P(1) > 0 and (-1)^n P(-1) > 0 (using descending d[])
  double p1 = 0.0, pm1 = 0.0;
  for (int k = 0; k <= n; ++k) {
    p1 += d[k];
    pm1 += (k % 2 == 0) ? d[k] : -d[k];
  }
  if (p1 <= 0.0) return false;
  if (n % 2 == 0 ? pm1 <= 0.0 : pm1 >= 0.0) return false;
  if (std::abs(d[n]) >= std::abs(d[0])) return false;
  // Build the Jury table from d[] (descending).
  double row[2][16];
  for (int k = 0; k <= n; ++k) row[0][k] = d[k];
  for (int k = 0; k <= n; ++k) row[1][k] = d[n - k];
  int r = 0;
  for (int m = n; m >= 2; --m) {
    double* cur = row[r];
    double* nxt = row[r ^ 1];
    double denom = cur[0];
    if (std::abs(denom) < 1e-30) return false;
    for (int k = 0; k < m; ++k)
      nxt[k] = (cur[0] * nxt[k] - cur[k] * nxt[0]) / denom;
    r ^= 1;
    if (nxt[0] <= 0.0) return false;
  }
  return true;
}
// True (definitive) stability: every pole strictly inside the unit circle.
static bool polesInsideUnitCircle(const double* a, int n) {
  if (n <= 0)
    return true;
  // Primary: Jury test (O(n^2), always definitive, no convergence issues).
  if (juryStable(a, n))
    return true;
  // Fallback: Durand-Kerner (catches edge cases the Jury test might miss
  // due to numerical precision in the table construction).
  Cplx r[16];
  durandKerner(a, n, r);
  // Q(z) = a[0]z^n + ... + a[n] (the same polynomial the root-finder uses).
  auto Q = [&](const Cplx& z) -> Cplx {
    Cplx acc{a[0], 0.0};
    for (int k = 1; k <= n; ++k)
      acc = {acc.re * z.re - acc.im * z.im + a[k], acc.re * z.im + acc.im * z.re};
    return acc;
  };
    const double scale = 1e-4 * (1.0 + std::abs(a[0]) + std::abs(a[n]));
  for (int i = 0; i < n; ++i) {
    if (!std::isfinite(r[i].re) || !std::isfinite(r[i].im))
      return false;  // root-finder diverged -> fail safe
    const double mag2 = r[i].re * r[i].re + r[i].im * r[i].im;
    if (mag2 >= 1.0001)
      return false;  // a pole on/outside the unit circle = unstable
    const Cplx res = Q(r[i]);
    const double resMag = std::sqrt(res.re * res.re + res.im * res.im);
    if (resMag > scale)
      return false;  // residual check: converged to a wrong root -> fail safe
  }
  return true;
}

// Definitive stability check: a 20000-sample impulse through the IIR stays bounded
// (< 1000). Catches poles outside the unit circle up to radius ~1.0003 (the practical
// "loud noise" instabilities). Used when the pole-location pre-check reports unstable,
// since the Durand-Kerner root-find can fail to converge on some coefficient sets and
// false-report a stable filter as unstable. A few 10^5 MACs, on the message thread only.
static bool longImpulseStable(const double* b, const double* a, int n) {
  if (n <= 0)
    return true;
  double d[16] = {};
  double peak = 0.0;
  for (int i = 0; i < 20000; ++i) {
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
    peak = std::max(peak, std::abs(y));
  }
  return peak < 1000.0;
}
}  // namespace

// The tone-stack library: "Generic" (the plain 3-band EQ) first, then the 29
// actual amp-head circuits. Order is the dropdown order.
const std::vector<AmpHeadToneStack::ToneStack>&
AmpHeadToneStack::allToneStacks() {
  static const std::vector<ToneStack> list{{
      {"generic", "Generic"},
      // American clean (TMB / TB tone-control layouts)
      {"ftmb", "BF TMB"},
      {"ftb", "BF TB"},
      {"6g7", "Blond"},
      // Vintage tweed / brownface era
      {"brwn", "Brownface"},
      {"5f6a", "TWD BMAN"},
      {"5e3b", "TWD DLX (Bright)"},
      {"5e3n", "TWD DLX (Normal)"},
      {"5d8", "TWD WP"},
      {"5e2", "TWD PRN"},
      {"5f2a", "TWD PRN2"},
      {"eser", "TWD Era"},
      {"fpjr", "Pro J"},
      // British heads
      {"mars", "Plexi"},
      {"vox", "VX Chime"},
      {"hwtt", "HW DR"},
      {"hwcp", "HW CP"},
      // Boutique
      {"dmbj", "D Jazz"},
      {"dmbr", "D Rock"},
      {"aria", "JP Bass"},
      {"mig60", "RUS-60"},
      {"mig100h", "RUS-100H"},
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
  update();
  resetState();
}

bool AmpHeadToneStack::setBandGain(int band, float value0to10) {
  if (band < 0 || band >= kNumBands)
    return false;
  gains[static_cast<size_t>(band)] = juce::jlimit(0.0f, 10.0f, value0to10);
  update();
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
  const bool wasCircuit = !isGeneric(styleIndex) && iirOrder > 0;
  styleIndex = idx;
  const bool nowCircuit = !isGeneric(styleIndex);
  if (wasCircuit && nowCircuit) {
    // Circuit -> circuit: crossfade old->new over ~20 ms. Capture the old
    // filter + its live delay-line state BEFORE update() overwrites the
    // coefficients; the new filter starts from a zeroed line and ramps up. The
    // blended output is continuous (no click) and the gain transition is
    // smooth (no volume leap).
    std::copy(bCoeffs, bCoeffs + kMaxOrder, oldB);
    std::copy(aCoeffs, aCoeffs + kMaxOrder, oldA);
    std::copy(&wd[0][0], &wd[0][0] + 2 * kMaxOrder, &oldWd[0][0]);
    oldOrder = iirOrder;
    update();
    std::fill(std::begin(wd[0]), std::end(wd[1]), 0.0);  // new filter starts fresh
    fading = true;
    fadePos = 0.0;
    const double fadeSamples = 0.020 * sampleRate;  // ~20 ms
    fadeRate = fadeSamples > 0.0 ? 1.0 / fadeSamples : 1.0;
  } else {
    // Generic <-> circuit: the two paths have different structures (biquad vs
    // IIR), so a simple reset (a small, brief click) is the honest option.
    update();
    resetState();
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

void AmpHeadToneStack::resetState() {
  for (auto& f : bands)
    f.resetState();
  std::fill(std::begin(wd[0]), std::end(wd[1]), 0.0);
  std::fill(std::begin(oldWd[0]), std::end(oldWd[1]), 0.0);
  fading = false;
  fadePos = 1.0;
}

void AmpHeadToneStack::update() {
  if (isGeneric(styleIndex))
    updateGeneric();
  else
    updateCircuit();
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
  for (int i = 0; i < kNumBands; ++i) {
    const float v = gains[static_cast<size_t>(i)];
    const double gainDb = (v - 5.0f) / 5.0f * cfg[i].gainDb;
    amphead::makeRbj(cfg[i].type, cfg[i].freq, gainDb, cfg[i].q, sampleRate,
                     bands[static_cast<size_t>(i)]);
    const bool active = std::abs(static_cast<float>(gainDb)) >= 0.05f;
    bandActive[static_cast<size_t>(i)] = active;
    anyBandActive = anyBandActive || active;
  }
}

void AmpHeadToneStack::updateCircuit() {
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
  const int nE = 2 * cur.n - 1;
  bilinearToIir<kMaxOrder>(numE, denE, nE, sampleRate, bCoeffs, aCoeffs);
  if (juryStable(aCoeffs, nE)) {
    iirOrder = nE;
    return;
  }
  if (polesInsideUnitCircle(aCoeffs, nE) && longImpulseStable(bCoeffs, aCoeffs, nE)) {
    iirOrder = nE;
    return;
  }
  // Ratio unstable: fall back to the raw circuit response (stable per
  // Routh-Hurwitz). The noon response will have the amp's natural voice
  // instead of flat, but the knobs work.
  bilinearToIir<kMaxOrder>(cur.num, cur.den, cur.n, sampleRate, bCoeffs, aCoeffs);
  iirOrder = (juryStable(aCoeffs, cur.n) ||
              (polesInsideUnitCircle(aCoeffs, cur.n) && longImpulseStable(bCoeffs, aCoeffs, cur.n)))
                ? cur.n
                : 0;
}

void AmpHeadToneStack::process(juce::AudioBuffer<float>& buffer) {
  const int numSamples = buffer.getNumSamples();
  const int numChannels = juce::jmin(buffer.getNumChannels(), 2);

  if (isGeneric(styleIndex)) {
    for (int b = 0; b < kNumBands; ++b) {
      if (!bandActive[static_cast<size_t>(b)])
        continue;
      auto& f = bands[static_cast<size_t>(b)];
      for (int ch = 0; ch < numChannels; ++ch) {
        auto* data = buffer.getWritePointer(ch);
        for (int i = 0; i < numSamples; ++i)
          data[i] = f.processSample(data[i], ch);
      }
    }
    return;
  }

  // Circuit IIR: direct-form-II delay line. When a style crossfade is in
  // progress, the old IIR (own state) and the new IIR run in parallel and the
  // outputs are blended old->new; the fade advances once per sample.
  const int order = iirOrder;
  if (order <= 0)
    return;
  const double* b = bCoeffs;
  const double* a = aCoeffs;
  const bool doFade = fading && oldOrder > 0;
  for (int i = 0; i < numSamples; ++i) {
    const double t = doFade ? fadePos : 1.0;
    for (int ch = 0; ch < numChannels; ++ch) {
      auto* data = buffer.getWritePointer(ch);
      double* d = wd[static_cast<size_t>(ch)];
      const double x = data[i];
      // New filter.
      double wNow = x;
      for (int k = 1; k <= order; ++k)
        wNow -= a[k] * d[static_cast<size_t>(k - 1)];
      double yNew = b[0] * wNow;
      for (int k = 1; k <= order; ++k)
        yNew += b[k] * d[static_cast<size_t>(k - 1)];
      for (int k = order - 1; k >= 1; --k)
        d[static_cast<size_t>(k)] = d[static_cast<size_t>(k - 1)];
      d[0] = wNow;
      if (doFade) {
        // Old filter, with its own live state.
        double* od = oldWd[static_cast<size_t>(ch)];
        double wOld = x;
        for (int k = 1; k <= oldOrder; ++k)
          wOld -= oldA[k] * od[static_cast<size_t>(k - 1)];
        double yOld = oldB[0] * wOld;
        for (int k = 1; k <= oldOrder; ++k)
          yOld += oldB[k] * od[static_cast<size_t>(k - 1)];
        for (int k = oldOrder - 1; k >= 1; --k)
          od[static_cast<size_t>(k)] = od[static_cast<size_t>(k - 1)];
        od[0] = wOld;
        data[i] = static_cast<float>(yOld * (1.0 - t) + yNew * t);
      } else {
        data[i] = static_cast<float>(yNew);
      }
    }
    if (doFade) {
      fadePos += fadeRate;
      if (fadePos >= 1.0) {
        fadePos = 1.0;
        fading = false;
      }
    }
  }
}

juce::ValueTree AmpHeadToneStack::toValueTree() const {
  juce::ValueTree tree("AmpHeadToneStack");
  tree.setProperty("style", styleIndex, nullptr);
  tree.setProperty("pre", pre, nullptr);
  tree.setProperty("enabled", enabled, nullptr);
  for (int i = 0; i < kNumBands; ++i)
    tree.setProperty("gain" + juce::String(i), static_cast<double>(gains[static_cast<size_t>(i)]), nullptr);
  return tree;
}

void AmpHeadToneStack::restoreFromValueTree(const juce::ValueTree& tree) {
  styleIndex = 0;
  pre = false;
  enabled = true;
  for (int i = 0; i < kNumBands; ++i)
    gains[static_cast<size_t>(i)] = 5.0f;
  if (tree.isValid()) {
    styleIndex = static_cast<int>(tree.getProperty("style", 0));
    pre = static_cast<bool>(tree.getProperty("pre", false));
    enabled = static_cast<bool>(tree.getProperty("enabled", true));
    for (int i = 0; i < kNumBands; ++i)
      gains[static_cast<size_t>(i)] =
          static_cast<float>(tree.getProperty("gain" + juce::String(i), 5.0));
  }
  update();
  resetState();
}
